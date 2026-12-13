// Where Horizon's C library differs from the desktop ones in ways the game notices.
//
// rename and pthread_create are wrapped at link time (-Wl,--wrap=..., platforms/switch/CMakeLists.txt),
// so every caller gets these versions: the game's own code, libstdc++ (std::filesystem::rename,
// std::thread) and the libraries.
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <string>

extern "C" {

int __real_rename(const char* from, const char* to);
int __real_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*fn)(void*), void* arg);

// Horizon refuses to rename onto a file that exists, where POSIX replaces it. The game saves by writing
// a copy and renaming it over the original (src/cf/sdk/nand_fs.cpp), so without this every save after
// the first would fail. The original is moved aside first, and put back if the copy cannot take its
// place, so a failure never leaves the save missing.
int __wrap_rename(const char* from, const char* to) {
    if (__real_rename(from, to) == 0) {
        return 0;
    }
    const int error = errno;
    struct stat target {};
    if (stat(to, &target) != 0 || S_ISDIR(target.st_mode)) {
        errno = error;
        return -1;
    }
    const std::string aside = std::string{to} + ".replaced";
    unlink(aside.c_str());
    if (__real_rename(to, aside.c_str()) != 0) {
        errno = error;
        return -1;
    }
    if (__real_rename(from, to) != 0) {
        const int second = errno;
        __real_rename(aside.c_str(), to);
        errno = second;
        return -1;
    }
    unlink(aside.c_str());
    return 0;
}

// libnx gives a thread 128 KiB of stack unless asked for more, and std::thread never asks. The game's
// threads were written for the Wii and run on desktops with 1 MiB (Windows) to 8 MiB (Linux); 1 MiB is
// what they get here when the creator did not choose a size.
int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*fn)(void*), void* arg) {
    constexpr size_t kDefaultStack = 1024 * 1024;
    size_t requested = 0;
    if (attr != nullptr) {
        pthread_attr_getstacksize(attr, &requested);
    }
    if (requested != 0) {
        return __real_pthread_create(thread, attr, fn, arg);
    }
    pthread_attr_t sized;
    if (attr != nullptr) {
        sized = *attr;
    } else if (pthread_attr_init(&sized) != 0) {
        return __real_pthread_create(thread, attr, fn, arg);
    }
    pthread_attr_setstacksize(&sized, kDefaultStack);
    return __real_pthread_create(thread, &sized, fn, arg);
}

// borealis' socket wakeup (extern/borealis/src/net/platform_posix.cpp) uses a pipe off Linux. Horizon has
// none, and borealis reports sockets as unavailable here before ever opening one, so this only has to
// exist for the link. Weak, in case a later libc brings its own.
__attribute__((weak)) int pipe(int fds[2]) {
    (void)fds;
    errno = ENOSYS;
    return -1;
}

} // extern "C"
