#ifndef SODIUM_UNISTD_H
#define SODIUM_UNISTD_H
#include "sys/types.h"
ssize_t read(int fd, void *buffer, size_t count);
ssize_t write(int fd, const void *buffer, size_t count);
int close(int fd);
int isatty(int fd);
pid_t getpid(void);
int unlink(const char *path);
int ftruncate(int fd, off_t length);
off_t lseek(int fd, off_t offset, int whence);
unsigned int sleep(unsigned int seconds);
int usleep(unsigned int microseconds);
#endif
