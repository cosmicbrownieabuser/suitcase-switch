// Where Horizon's C library differs from the desktop ones in ways the game notices.
//
// rename and pthread_create are wrapped at link time (-Wl,--wrap=..., platforms/switch/CMakeLists.txt),
// so every caller gets these versions: the game's own code, libstdc++ (std::filesystem::rename,
// std::thread) and the libraries. __syscall_thread_detach is a hook devkitPro's C library looks up by
// name (sys/iosupport.h), which libnx leaves out.
#include <switch.h>

#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <string>

// libnx's record of a pthread (nx/source/runtime/newlib.c), which pthread_t points at
struct __pthread_t {
    Thread thr;
    void* rc;
};

extern "C" {

int __real_rename(const char* from, const char* to);
int __real_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*fn)(void*), void* arg);
void __libnx_free(void* p); // libnx's allocator hook (nx/source/runtime/alloc.c)

} // extern "C"

namespace {

// Detached threads that may still be running. libnx can only release a thread (its stack, its handle,
// its record) once it has ended, from another thread, as pthread_join does; so detach puts the thread
// here, and the ones that have ended are released the next time a thread is detached or created.
constexpr int kMaxDetached = 256;
Mutex s_detachedLock;
__pthread_t* s_detached[kMaxDetached];
int s_detachedCount = 0;

// With s_detachedLock held
void release_ended_detached() {
    for (int i = 0; i < s_detachedCount;) {
        __pthread_t* thread = s_detached[i];
        // A thread's handle is signalled once it has ended; a zero timeout only asks
        if (R_SUCCEEDED(svcWaitSynchronizationSingle(thread->thr.handle, 0))) {
            threadClose(&thread->thr);
            __libnx_free(thread);
            s_detached[i] = s_detached[--s_detachedCount];
        } else {
            ++i;
        }
    }
}

} // namespace

extern "C" {

// libnx has no detach (its __syscall_thread_detach is commented out as unsupported), so pthread_detach
// returned ENOSYS and every std::thread::detach() threw, which ended the program: the game detaches
// threads for WiiConnect24, HTTP and its own OS threads, and Aurora for its disc worker.
int __syscall_thread_detach(struct __pthread_t* thread) {
    if (thread == nullptr) {
        return EINVAL;
    }
    if (thread == reinterpret_cast<__pthread_t*>(~uintptr_t{0})) {
        return 0; // the main thread (libnx's THRD_MAIN_HANDLE): it is released with the program
    }
    mutexLock(&s_detachedLock);
    release_ended_detached();
    if (s_detachedCount < kMaxDetached) {
        s_detached[s_detachedCount++] = thread;
    }
    // Past kMaxDetached the thread still runs and ends; only its memory is not given back
    mutexUnlock(&s_detachedLock);
    return 0;
}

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
    // Detached threads that have ended give their stacks back before a new one takes another
    mutexLock(&s_detachedLock);
    release_ended_detached();
    mutexUnlock(&s_detachedLock);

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
