#ifndef SODIUM_FCNTL_H
#define SODIUM_FCNTL_H
#define F_GETFL 3
#define F_SETFL 4
#define F_SETFD 2
#define F_GETFD 1
#define FD_CLOEXEC 1
#define O_NONBLOCK 0x800
#define O_WRONLY 1
#define O_RDONLY 0
#define O_CREAT 0x40
#define O_EXCL 0x80
int open(const char *path, int flags, ...);
int fcntl(int fd, int command, ...);
#endif
