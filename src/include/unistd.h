#ifndef SODIUM_UNISTD_H
#define SODIUM_UNISTD_H

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

int read(int fd, void *buf, unsigned int count);
int write(int fd, const void *buf, unsigned int count);

#endif
