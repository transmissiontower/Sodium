#ifndef SODIUM_SYS_STAT_H
#define SODIUM_SYS_STAT_H
#include "sys/types.h"
#include "../time.h"
struct stat {
    off_t st_size;
    time_t st_mtime;
    mode_t st_mode;
};
#define S_IFMT 0170000
#define S_IFREG 0100000
#define S_IFDIR 0040000
#define S_IRUSR 0400
#define S_IWUSR 0200
#define S_IRGRP 0040
#define S_IWGRP 0020
#define S_IROTH 0004
#define S_IWOTH 0002
#define S_ISREG(mode) (((mode) & S_IFMT) == S_IFREG)
#define S_ISDIR(mode) (((mode) & S_IFMT) == S_IFDIR)
int stat(const char *path, struct stat *buffer);
int fstat(int fd, struct stat *buffer);
int mkdir(const char *path, mode_t mode);
#endif
