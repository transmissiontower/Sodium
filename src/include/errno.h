#ifndef SODIUM_ERRNO_H
#define SODIUM_ERRNO_H
#define EPERM 1
#define ENOENT 2
#define EEXIST 17
#define EISDIR 21
#define EINTR 4
#define EIO 5
#define EBADF 9
#define EAGAIN 11
#define ENOMEM 12
#define ENOSPC 28
#define EACCES 13
#define EFAULT 14
#define EBUSY 16
#define EINVAL 22
#define EMFILE 24
#define ENOSYS 38
#define EOPNOTSUPP 95
#define ENOPROTOOPT 92
#define EAFNOSUPPORT 97
#define EPROTONOSUPPORT 93
#define ENETUNREACH 101
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define ECONNRESET 104
#define EALREADY 114
#define EINPROGRESS 115
#define EISCONN 106
#define EWOULDBLOCK EAGAIN
#define ENOTCONN 107
extern int errno;
#endif
