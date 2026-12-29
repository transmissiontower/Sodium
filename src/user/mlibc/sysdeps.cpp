#include <errno.h>
#include <limits.h>
#include <mlibc/all-sysdeps.hpp>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

extern "C" {
#include "user/runtime/libapi.h"
}

namespace mlibc {

extern bool initializing;

int Sysdeps<TpSet>::operator()(void *pointer) {
    asm volatile("msr tpidr_el0, %0" :: "r"(pointer) : "memory");
    return 0;
}

int Sysdeps<AnonAllocate>::operator()(size_t size, void **pointer) {
    // The static loader assumes its TCB allocation succeeds. Fail before it
    // dereferences null. After startup Frigg propagates null to malloc, while
    // mlibc's allocator asserts on a nonzero sysdep result.
    *pointer = size <= UINT32_MAX ? qk_map_anon(size) : nullptr;
    if (!*pointer && initializing)
        sysdep<Exit>(ENOMEM);
    return 0;
}

int Sysdeps<AnonFree>::operator()(void *pointer, size_t size) {
    if (size > UINT32_MAX || qk_unmap_anon(pointer, size))
        return EINVAL;
    return 0;
}

int Sysdeps<VmMap>::operator()(void *, size_t size, int prot, int flags,
                               int, off_t offset, void **window) {
    // Non-fixed hints are advisory. Never silently relax requested protections.
    if (flags != (MAP_PRIVATE | MAP_ANONYMOUS) || prot != (PROT_READ | PROT_WRITE))
        return ENOTSUP;
    if (offset || !size)
        return EINVAL;
    void *address = size <= UINT32_MAX ? qk_map_anon(size) : nullptr;
    if (!address)
        return ENOMEM;
    *window = address;
    return 0;
}

int Sysdeps<VmUnmap>::operator()(void *pointer, size_t size) {
    return sysdep<AnonFree>(pointer, size);
}

// One thread per address space: private locks cannot have another waiter.
int Sysdeps<FutexWake>::operator()(int *, bool) {
    return 0;
}

int Sysdeps<FutexWait>::operator()(int *, int, const struct timespec *) {
    return ENOSYS;
}

int Sysdeps<ClockGet>::operator()(int clock, time_t *secs, long *nanos) {
    if (clock != CLOCK_MONOTONIC)
        return ENOTSUP;
    uint64_t ms = qk_get_uptime();
    *secs = ms / 1000;
    *nanos = (ms % 1000) * 1000000;
    return 0;
}

// The three inherited descriptors are terminals or pipes. Sodium file access
// still goes through storage IPC, which does not return a descriptor.
int Sysdeps<Open>::operator()(const char *, int, mode_t, int *) {
    return ENOSYS;
}

int Sysdeps<Close>::operator()(int fd) {
    return qk_fd_close(fd) ? EBADF : 0;
}

int Sysdeps<Seek>::operator()(int fd, off_t, int, off_t *) {
    return qk_fd_kind(fd) ? ESPIPE : EBADF;
}

int Sysdeps<Isatty>::operator()(int fd) {
    int kind = qk_fd_kind(fd);
    if (!kind)
        return EBADF;
    return kind == QK_FD_TTY ? 0 : ENOTTY;
}

void Sysdeps<Exit>::operator()(int status) {
    qk_sys_exit(status);
    __builtin_unreachable();
}

pid_t Sysdeps<GetPid>::operator()() {
    return qk_getpid();
}

void Sysdeps<Yield>::operator()() {
    qk_yield();
}

// Sodium takes a 32-bit count and returns a signed int, including short I/O.
template<typename Buffer, typename Operation>
static int transfer(int fd, Buffer buffer, size_t count, ssize_t *done, Operation operation) {
    if (fd < 0 || fd > STDERR_FILENO)
        return EBADF;
    if (count > INT_MAX)
        return EINVAL;

    int n = operation(fd, buffer, static_cast<uint32_t>(count));
    if (n == QK_IO_BAD_FD) return EBADF;
    if (n == QK_IO_FAULT) return EFAULT;
    if (n == QK_IO_BROKEN_PIPE) return EPIPE;
    if (n < 0) return EIO;
    if (done)
        *done = n;
    return 0;
}

int Sysdeps<Read>::operator()(int fd, void *buffer, size_t count, ssize_t *done) {
    return transfer(fd, buffer, count, done, qk_read_status);
}

int Sysdeps<Write>::operator()(int fd, const void *buffer, size_t count, ssize_t *done) {
    return transfer(fd, buffer, count, done, qk_write_status);
}

void Sysdeps<LibcLog>::operator()(const char *message) {
    // Diagnostics must work before errno and stdio are initialized.
    size_t remaining = strlen(message);
    while (remaining) {
        ssize_t n;
        if (sysdep<Write>(STDERR_FILENO, message, remaining, &n) || !n)
            return;
        message += n;
        remaining -= n;
    }
}

void Sysdeps<LibcPanic>::operator()() {
    sysdep<Exit>(1);
}

} // namespace mlibc
