#include <errno.h>
#include <limits.h>
#include <mlibc/all-sysdeps.hpp>
#include <string.h>
#include <unistd.h>

extern "C" {
#include "user/runtime/libapi.h"
}

namespace mlibc {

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
    if (!buffer && count)
        return EFAULT;
    if (count > INT_MAX)
        return EINVAL;

    int n = operation(fd, buffer, static_cast<uint32_t>(count));
    if (n < 0)
        return EIO; // The kernel has no more specific error code.
    if (done)
        *done = n;
    return 0;
}

int Sysdeps<Read>::operator()(int fd, void *buffer, size_t count, ssize_t *done) {
    return transfer(fd, buffer, count, done, qk_read);
}

int Sysdeps<Write>::operator()(int fd, const void *buffer, size_t count, ssize_t *done) {
    return transfer(fd, buffer, count, done, qk_write);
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
