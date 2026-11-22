#ifndef SODIUM_SYS_SELECT_H
#define SODIUM_SYS_SELECT_H
#include "sys/time.h"
#define FD_SETSIZE 256
typedef struct { uint64_t bits[FD_SETSIZE / 64]; } fd_set;
#define FD_ZERO(set) do { for (unsigned _i = 0; _i < FD_SETSIZE / 64; ++_i) (set)->bits[_i] = 0; } while (0)
#define FD_SET(fd, set) do { if ((fd) >= 0 && (fd) < FD_SETSIZE) (set)->bits[(fd) / 64] |= 1ULL << ((fd) % 64); } while (0)
#define FD_CLR(fd, set) do { if ((fd) >= 0 && (fd) < FD_SETSIZE) (set)->bits[(fd) / 64] &= ~(1ULL << ((fd) % 64)); } while (0)
#define FD_ISSET(fd, set) ((fd) >= 0 && (fd) < FD_SETSIZE && (((set)->bits[(fd) / 64] >> ((fd) % 64)) & 1ULL))
int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds, struct timeval *timeout);
#endif
