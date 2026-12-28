#ifndef SODIUM_TCP_SOCKET_H
#define SODIUM_TCP_SOCKET_H

#include "stdint.h"

#define SOCKET_FD_BASE 32
#define SODIUM_AF_INET 2
#define SODIUM_SOCK_STREAM 1
#define SODIUM_SOCK_NONBLOCK 0x800
#define SODIUM_SOCK_CLOEXEC 0x80000
#define SODIUM_TCP_EINPROGRESS -115
#define SODIUM_TCP_EAGAIN -11
#define SODIUM_TCP_ENOTCONN -107
#define SODIUM_TCP_ECONNRESET -104
#define SODIUM_TCP_ENETUNREACH -101
#define SODIUM_TCP_ETIMEDOUT -110
#define SODIUM_TCP_ECONNREFUSED -111

#define SODIUM_POLLIN 0x001
#define SODIUM_POLLOUT 0x004
#define SODIUM_POLLERR 0x008
#define SODIUM_POLLHUP 0x010
#define SODIUM_POLLNVAL 0x020

int tcp_socket_create(int domain, int type, int protocol);
int tcp_socket_connect(int fd, const uint8_t address[4], uint16_t port);
int tcp_socket_send(int fd, const void *buffer, uint32_t length);
int tcp_socket_recv(int fd, void *buffer, uint32_t capacity);
int tcp_socket_close(int fd);
int tcp_socket_shutdown(int fd, int how);
void tcp_socket_close_owner(int pid);
int tcp_socket_fcntl(int fd, int command, int flags);
int tcp_socket_poll(int fd, int events, int *revents);
int tcp_socket_error(int fd);
int tcp_socket_setsockopt(int fd, int level, int option, int value);

#endif
