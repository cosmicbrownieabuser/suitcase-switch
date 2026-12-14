// NAND on PC: a host directory mirrors the Wii's NAND tree (<aurora user path>/nand, set by
// main.cpp through cf::sdk::SetNandRoot), enough for the game's saves (d_nand.cpp), RVLFaceLib's
// Mii database and WiiConnect24's checks. Absolute NAND paths map below the root; relative ones
// resolve against the current directory, the title's home (/title/00010000/<game ID>/data), which
// exists from the start as on a console with the game installed.
//
// - Open files are a table indexed by NANDFileInfo::fileDescriptor.
// - Safe opens for writing work on a copy that close renames over the original and cancel deletes,
//   so a save is never left half-written (the SDK copies through /tmp for the same reason).
// - Asynchronous calls do the work at once and report through nand_async.h, so callbacks still run
//   after the call returns.
// - No permissions, owners, attributes or quotas: NANDCheck always reports enough space.
//
// A fuller NAND (e.g. in aurora) can replace this later.
#include <revolution/nand.h>

#include <borealis/log_c.h>

#include "cf/version_config.h"
#include "nand_async.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#include "nand_fs.h"

namespace fs = std::filesystem;

namespace {

struct OpenFile {
    std::FILE* file = nullptr;
    fs::path tmpPath; // safe opens for writing: the copy being written
    fs::path origPath;
};

std::mutex sMutex;
fs::path sRoot = "nand";
std::string sCurrentDir;
std::vector<OpenFile> sFiles;

std::string HomeDir() {
    const char* id = CF_GAME_ID;
    char path[NAND_MAX_PATH];
    std::snprintf(path, sizeof(path), "/title/00010000/%02x%02x%02x%02x/data", id[0], id[1], id[2], id[3]);
    return path;
}

std::string CurrentDir() {
    if (sCurrentDir.empty()) {
        sCurrentDir = HomeDir();
    }
    return sCurrentDir;
}

fs::path HostPath(const char* nandPath) {
    std::string path = nandPath;
    if (path.empty() || path[0] != '/') {
        path = CurrentDir() + "/" + path;
    }
    return sRoot / fs::u8path(path.substr(1));
}

// fopen with a host path (wide on Windows, so non-ASCII user directories work)
std::FILE* OpenHost(const fs::path& path, const char* mode) {
#if _WIN32
    wchar_t wmode[8] = {};
    for (int i = 0; i < 7 && mode[i] != '\0'; i++) {
        wmode[i] = static_cast<wchar_t>(mode[i]);
    }
    return _wfopen(path.c_str(), wmode);
#else
    return std::fopen(path.c_str(), mode);
#endif
}

OpenFile* GetFile(const NANDFileInfo* info) {
    s32 fd = info->fileDescriptor;
    if (fd < 0 || fd >= static_cast<s32>(sFiles.size()) || sFiles[fd].file == nullptr) {
        return nullptr;
    }
    return &sFiles[fd];
}

s32 AddFile(OpenFile&& file) {
    for (size_t i = 0; i < sFiles.size(); i++) {
        if (sFiles[i].file == nullptr) {
            sFiles[i] = std::move(file);
            return static_cast<s32>(i);
        }
    }
    sFiles.push_back(std::move(file));
    return static_cast<s32>(sFiles.size() - 1);
}

void CopyPath(char (&dst)[NAND_MAX_PATH], const char* src) {
    std::strncpy(dst, src, NAND_MAX_PATH - 1);
    dst[NAND_MAX_PATH - 1] = '\0';
}

// Failures the game only reports as a NAND error ("Could not access Wii system memory") are logged with the
// path, so the log says which file and why. A missing file is the normal answer to a check, and is not.
void LogFailure(const char* what, const char* nandPath, const fs::path& host, const std::string& reason) {
    borealis_log_printf(BOREALIS_LOG_ERROR, "cf::nand", "%s %s (%s): %s", what, nandPath, host.u8string().c_str(),
                        reason.c_str());
}

// The original's bytes into the copy a safe write works on; empty, or what failed. Not
// std::filesystem::copy_file: on the Switch it fails (its message just "error") on the SD card's files,
// so every save failed with the game's "Could not access Wii system memory".
std::string CopyContents(const fs::path& from, const fs::path& to) {
    std::FILE* in = OpenHost(from, "rb");
    if (in == nullptr) {
        return std::string("opening it: ") + std::strerror(errno);
    }
    std::FILE* out = OpenHost(to, "wb");
    if (out == nullptr) {
        const int error = errno;
        std::fclose(in);
        return std::string("creating the copy: ") + std::strerror(error);
    }
    std::vector<char> buffer(256 * 1024);
    std::string error;
    while (true) {
        const size_t n = std::fread(buffer.data(), 1, buffer.size(), in);
        if (n > 0 && std::fwrite(buffer.data(), 1, n, out) != n) {
            error = std::string("writing the copy: ") + std::strerror(errno);
            break;
        }
        if (n < buffer.size()) {
            if (std::ferror(in)) {
                error = std::string("reading it: ") + std::strerror(errno);
            }
            break;
        }
    }
    if (std::fclose(out) != 0 && error.empty()) {
        error = std::string("closing the copy: ") + std::strerror(errno);
    }
    std::fclose(in);
    if (!error.empty()) {
        std::error_code ec;
        fs::remove(to, ec);
    }
    return error;
}

std::string Describe(const fs::path& host) {
    std::error_code ec;
    const fs::file_status status = fs::status(host, ec);
    if (ec) {
        return "cannot be looked at: " + ec.message();
    }
    switch (status.type()) {
    case fs::file_type::directory:
        return "it is a folder, not a file";
    case fs::file_type::not_found:
        return "not found";
    default:
        return "it is not a plain file";
    }
}

s32 Open(const char* path, NANDFileInfo* info, u8 accType, bool safe) {
    std::lock_guard lock(sMutex);
    fs::path host = HostPath(path);
    std::error_code ec;
    if (!fs::is_regular_file(host, ec)) {
        if (fs::exists(host, ec)) {
            LogFailure("opening", path, host, Describe(host));
            return NAND_RESULT_INVALID;
        }
        return NAND_RESULT_NOEXISTS;
    }
    OpenFile file;
    fs::path openPath = host;
    if (safe && (accType & NAND_ACCESS_WRITE)) {
        file.origPath = host;
        file.tmpPath = host;
        file.tmpPath += ".safetmp";
        if (const std::string error = CopyContents(host, file.tmpPath); !error.empty()) {
            LogFailure("copying for a safe write", path, host, error);
            return NAND_RESULT_FATAL_ERROR;
        }
        openPath = file.tmpPath;
    }
    file.file = OpenHost(openPath, (accType & NAND_ACCESS_WRITE) ? "r+b" : "rb");
    if (file.file == nullptr) {
        LogFailure((accType & NAND_ACCESS_WRITE) ? "opening for writing" : "opening for reading", path, openPath,
                   std::strerror(errno));
        return NAND_RESULT_FATAL_ERROR;
    }
    std::memset(info, 0, sizeof(*info));
    info->fileDescriptor = AddFile(std::move(file));
    info->origFd = -1;
    CopyPath(info->origPath, path);
    info->accType = accType;
    return NAND_RESULT_OK;
}

// Closes the file; a safe open's copy replaces the original (commit) or is dropped (cancel)
s32 Close(NANDFileInfo* info, bool commit) {
    std::lock_guard lock(sMutex);
    OpenFile* file = GetFile(info);
    if (file == nullptr) {
        return NAND_RESULT_INVALID;
    }
    std::fclose(file->file);
    s32 result = NAND_RESULT_OK;
    if (!file->tmpPath.empty()) {
        std::error_code ec;
        if (commit) {
            fs::rename(file->tmpPath, file->origPath, ec);
            if (ec) {
                borealis_log_printf(BOREALIS_LOG_ERROR, "cf::nand", "committing %s: %s",
                                    info->origPath, ec.message().c_str());
                result = NAND_RESULT_FATAL_ERROR;
            }
        } else {
            fs::remove(file->tmpPath, ec);
        }
    }
    *file = OpenFile{};
    info->fileDescriptor = -1;
    return result;
}

s32 Read(NANDFileInfo* info, void* buffer, u32 length) {
    std::lock_guard lock(sMutex);
    OpenFile* file = GetFile(info);
    if (file == nullptr) {
        return NAND_RESULT_INVALID;
    }
    if (!(info->accType & NAND_ACCESS_READ)) {
        return NAND_RESULT_ACCESS;
    }
    const long at = std::ftell(file->file);
    const size_t got = std::fread(buffer, 1, length, file->file);
    if (got < length) {
        // The game reads whole blocks: anything short is a file of the wrong size (or a read that failed)
        const int error = std::ferror(file->file) ? errno : 0;
        std::error_code ec;
        const fs::path host = HostPath(info->origPath);
        const auto size = fs::file_size(host, ec);
        borealis_log_printf(BOREALIS_LOG_ERROR, "cf::nand", "reading %s: %u of %u bytes at offset %ld (the file is %lld bytes)%s%s",
                            info->origPath, static_cast<unsigned>(got), static_cast<unsigned>(length), at,
                            ec ? -1LL : static_cast<long long>(size), error ? ": " : "", error ? std::strerror(error) : "");
        std::clearerr(file->file);
    }
    return static_cast<s32>(got);
}

s32 Write(NANDFileInfo* info, const void* buffer, u32 length) {
    std::lock_guard lock(sMutex);
    OpenFile* file = GetFile(info);
    if (file == nullptr) {
        return NAND_RESULT_INVALID;
    }
    if (!(info->accType & NAND_ACCESS_WRITE)) {
        return NAND_RESULT_ACCESS;
    }
    s32 written = static_cast<s32>(std::fwrite(buffer, 1, length, file->file));
    if (std::fflush(file->file) != 0 || written != static_cast<s32>(length)) {
        borealis_log_printf(BOREALIS_LOG_ERROR, "cf::nand", "writing %s: %d of %u bytes: %s", info->origPath, written,
                            static_cast<unsigned>(length), std::strerror(errno));
        std::clearerr(file->file);
    }
    return written;
}

// Returns the new position
s32 Seek(NANDFileInfo* info, s32 offset, s32 whence) {
    std::lock_guard lock(sMutex);
    OpenFile* file = GetFile(info);
    if (file == nullptr) {
        return NAND_RESULT_INVALID;
    }
    int origin = whence == NAND_SEEK_CUR ? SEEK_CUR : whence == NAND_SEEK_END ? SEEK_END : SEEK_SET;
    if (std::fseek(file->file, offset, origin) != 0) {
        borealis_log_printf(BOREALIS_LOG_ERROR, "cf::nand", "seeking %s to %d: %s", info->origPath,
                            static_cast<int>(offset), std::strerror(errno));
        return NAND_RESULT_INVALID;
    }
    return static_cast<s32>(std::ftell(file->file));
}

s32 GetLength(NANDFileInfo* info, u32* length) {
    std::lock_guard lock(sMutex);
    OpenFile* file = GetFile(info);
    if (file == nullptr) {
        return NAND_RESULT_INVALID;
    }
    long pos = std::ftell(file->file);
    std::fseek(file->file, 0, SEEK_END);
    *length = static_cast<u32>(std::ftell(file->file));
    std::fseek(file->file, pos, SEEK_SET);
    return NAND_RESULT_OK;
}

s32 Create(const char* path, bool dir) {
    std::lock_guard lock(sMutex);
    fs::path host = HostPath(path);
    std::error_code ec;
    if (fs::exists(host, ec)) {
        return NAND_RESULT_EXISTS;
    }
    if (!fs::is_directory(host.parent_path(), ec)) {
        return NAND_RESULT_NOEXISTS;
    }
    if (dir) {
        if (!fs::create_directory(host, ec)) {
            LogFailure("creating the folder", path, host, ec ? ec.message() : "refused");
            return NAND_RESULT_FATAL_ERROR;
        }
        return NAND_RESULT_OK;
    }
    std::FILE* file = OpenHost(host, "wb");
    if (file == nullptr) {
        LogFailure("creating", path, host, std::strerror(errno));
        return NAND_RESULT_FATAL_ERROR;
    }
    std::fclose(file);
    return NAND_RESULT_OK;
}

s32 Delete(const char* path) {
    std::lock_guard lock(sMutex);
    fs::path host = HostPath(path);
    std::error_code ec;
    if (!fs::exists(host, ec)) {
        return NAND_RESULT_NOEXISTS;
    }
    fs::remove_all(host, ec);
    if (ec) {
        LogFailure("deleting", path, host, ec.message());
        return NAND_RESULT_FATAL_ERROR;
    }
    return NAND_RESULT_OK;
}

void StoreBE16(u16* dst, u16 value) {
    u8* p = reinterpret_cast<u8*>(dst);
    p[0] = static_cast<u8>(value >> 8);
    p[1] = static_cast<u8>(value);
}

void StoreBE32(u32* dst, u32 value) {
    u8* p = reinterpret_cast<u8*>(dst);
    p[0] = static_cast<u8>(value >> 24);
    p[1] = static_cast<u8>(value >> 16);
    p[2] = static_cast<u8>(value >> 8);
    p[3] = static_cast<u8>(value);
}

} // namespace

namespace cf {
namespace sdk {

// The NAND root lives in the user directory; the title's home directory is created if missing
void SetNandRoot(const char* userPath) {
    std::lock_guard lock(sMutex);
    sRoot = fs::u8path(userPath) / "nand";
    std::error_code ec;
    fs::create_directories(HostPath(HomeDir().c_str()), ec);
    if (ec) {
        borealis_log_printf(BOREALIS_LOG_ERROR, "cf::nand", "cannot create %s: %s",
                            HostPath(HomeDir().c_str()).u8string().c_str(), ec.message().c_str());
    }
    borealis_log_printf(BOREALIS_LOG_INFO, "cf::nand", "NAND root: %s", sRoot.u8string().c_str());
}

fs::path NandHostPath(const char* nandPath) {
    std::lock_guard lock(sMutex);
    return HostPath(nandPath);
}

fs::path UserDirPath() {
    std::lock_guard lock(sMutex);
    return sRoot.parent_path();
}

std::string NandHomeDir() {
    return HomeDir();
}

std::FILE* OpenHostFile(const fs::path& path, const char* mode) {
    return OpenHost(path, mode);
}

} // namespace sdk
} // namespace cf

extern "C" {

s32 NANDOpen(const char* path, NANDFileInfo* info, u8 accType) {
    return Open(path, info, accType, false);
}

s32 NANDPrivateOpen(const char* path, NANDFileInfo* info, u8 accType) {
    return Open(path, info, accType, false);
}

s32 NANDClose(NANDFileInfo* info) {
    return Close(info, true);
}

s32 NANDSimpleSafeOpen(const char* path, NANDFileInfo* info, u8 accType, void* buffer, u32 length) {
    (void)buffer;
    (void)length;
    return Open(path, info, accType, true);
}

s32 NANDSimpleSafeClose(NANDFileInfo* info) {
    return Close(info, true);
}

s32 NANDSimpleSafeCancel(NANDFileInfo* info) {
    return Close(info, false);
}

s32 NANDRead(NANDFileInfo* info, void* buffer, u32 length) {
    return Read(info, buffer, length);
}

s32 NANDWrite(NANDFileInfo* info, const void* buffer, u32 length) {
    return Write(info, buffer, length);
}

s32 NANDSeek(NANDFileInfo* info, s32 offset, s32 whence) {
    return Seek(info, offset, whence);
}

s32 NANDCreate(const char* path, u8 perm, u8 attr) {
    (void)perm;
    (void)attr;
    return Create(path, false);
}

s32 NANDDelete(const char* path) {
    return Delete(path);
}

s32 NANDGetType(const char* path, u8* type) {
    std::lock_guard lock(sMutex);
    fs::path host = HostPath(path);
    std::error_code ec;
    if (!fs::exists(host, ec)) {
        return NAND_RESULT_NOEXISTS;
    }
    *type = fs::is_directory(host, ec) ? NAND_TYPE_DIR : NAND_TYPE_FILE;
    return NAND_RESULT_OK;
}

// A file's or directory's owner and attributes: the title's (its group is the disc's maker code, which
// DWC reports as its maker)
s32 NANDGetStatus(const char* path, NANDStatus* status) {
    u8 type;
    const s32 result = NANDGetType(path, &type);
    if (result != NAND_RESULT_OK) {
        return result;
    }
    status->ownerId = 0x1000;
    status->groupId = static_cast<u16>((CF_GAME_ID[4] << 8) | CF_GAME_ID[5]);
    status->attribute = 0;
    status->permission = NAND_PERM_USER | NAND_PERM_GROUP_READ | NAND_PERM_GROUP_WRITE;
    return NAND_RESULT_OK;
}

s32 NANDGetHomeDir(char* path) {
    const std::string home = HomeDir();
    std::memcpy(path, home.c_str(), home.size() + 1);
    return NAND_RESULT_OK;
}

s32 NANDCheck(u32 fsblock, u32 inode, u32* answer) {
    (void)fsblock;
    (void)inode;
    *answer = 0;
    return NAND_RESULT_OK;
}

// The banner is stored big-endian, as the Wii menu reads it
void NANDInitBanner(NANDBanner* bnr, u32 flag, const u16* title, const u16* comment) {
    std::memset(bnr, 0, sizeof(*bnr));
    StoreBE32(&bnr->signature, NAND_BANNER_SIGNATURE);
    StoreBE32(&bnr->flag, flag);
    const u16* texts[2] = {title, comment};
    for (int i = 0; i < 2; i++) {
        if (texts[i] == nullptr) {
            continue;
        }
        for (int c = 0; c < NAND_BANNER_COMMENT_SIZE - 1 && texts[i][c] != 0; c++) {
            StoreBE16(&bnr->comment[i][c], texts[i][c]);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Asynchronous calls: done at once, reported through the callback later
// ---------------------------------------------------------------------------------------------
s32 NANDPrivateCreateAsync(const char* path, u8 perm, u8 attr, NANDCallback callback, NANDCommandBlock* block) {
    (void)perm;
    (void)attr;
    return cf::sdk::NandCompleteAsync(callback, block, Create(path, false));
}

s32 NANDPrivateCreateDirAsync(const char* path, u8 perm, u8 attr, NANDCallback callback, NANDCommandBlock* block) {
    (void)perm;
    (void)attr;
    return cf::sdk::NandCompleteAsync(callback, block, Create(path, true));
}

s32 NANDPrivateDeleteAsync(const char* path, NANDCallback callback, NANDCommandBlock* block) {
    return cf::sdk::NandCompleteAsync(callback, block, Delete(path));
}

s32 NANDPrivateSafeOpenAsync(const char* path, NANDFileInfo* info, u8 accType, void* buffer, u32 length,
                             NANDCallback callback, NANDCommandBlock* block) {
    (void)buffer;
    (void)length;
    block->fileInfo = info;
    return cf::sdk::NandCompleteAsync(callback, block, Open(path, info, accType, true));
}

s32 NANDPrivateOpenAsync(const char* path, NANDFileInfo* info, u8 accType, NANDCallback callback,
                         NANDCommandBlock* block) {
    block->fileInfo = info;
    return cf::sdk::NandCompleteAsync(callback, block, Open(path, info, accType, false));
}

s32 NANDCloseAsync(NANDFileInfo* info, NANDCallback callback, NANDCommandBlock* block) {
    return cf::sdk::NandCompleteAsync(callback, block, Close(info, false));
}

s32 NANDSafeCloseAsync(NANDFileInfo* info, NANDCallback callback, NANDCommandBlock* block) {
    return cf::sdk::NandCompleteAsync(callback, block, Close(info, true));
}

s32 NANDReadAsync(NANDFileInfo* info, void* buffer, u32 length, NANDCallback callback, NANDCommandBlock* block) {
    return cf::sdk::NandCompleteAsync(callback, block, Read(info, buffer, length));
}

s32 NANDWriteAsync(NANDFileInfo* info, const void* buffer, u32 length, NANDCallback callback,
                   NANDCommandBlock* block) {
    return cf::sdk::NandCompleteAsync(callback, block, Write(info, buffer, length));
}

s32 NANDSeekAsync(NANDFileInfo* info, s32 offset, s32 whence, NANDCallback callback, NANDCommandBlock* block) {
    return cf::sdk::NandCompleteAsync(callback, block, Seek(info, offset, whence));
}

s32 NANDGetLengthAsync(NANDFileInfo* info, u32* length, NANDCallback callback, NANDCommandBlock* block) {
    return cf::sdk::NandCompleteAsync(callback, block, GetLength(info, length));
}

} // extern "C"
