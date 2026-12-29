#ifndef SYSCALLS_H
#define SYSCALLS_H
#include "stdint.h"

typedef enum {
    QK_SYS_EXIT = 0,
    QK_SYS_UPTIME = 6,
    QK_SYS_SLEEP = 7,
    QK_SYS_SPAWN = 9,
    QK_SYS_MAP_FRAMEBUFFER = 11,
    QK_SYS_IPC_RECV_NB = 12,
    QK_SYS_IPC_SEND = 13,
    QK_SYS_IPC_RECV = 14,
    QK_SYS_IPC_SEND_RECV = 15,
    QK_SYS_INPUT_READ = 20,
    QK_SYS_KILL = 24,
    QK_SYS_SBRK = 26,
    QK_SYS_GET_TIME = 36,
    QK_SYS_GET_STATS = 37,
    QK_SYS_GET_PROCS = 40,
    QK_SYS_SET_PROC_NAME = 41,
    QK_SYS_POWER_ACTION = 45,
    QK_SYS_GET_SERVER_PID = 46,
    QK_SYS_YIELD = 48,
    QK_SYS_GETPID = 55,
    QK_SYS_VIRT_TO_PHYS_LIST = 56,
    QK_SYS_MAP_PHYS_LIST = 57,
    QK_SYS_MAP_SHARED_BUFFER = 58,
    /* One child PID; retains exit status until collected or parent exits. */
    QK_SYS_WAITPID = 64,
    QK_SYS_PIPE_CREATE = 65,
    QK_SYS_PIPE_CLOSE = 69,
    /* Expired notifications remain pending while the destination queue is full. */
    QK_SYS_SET_ALARM = 70,
    QK_SYS_SETENV = 71,
    QK_SYS_GETENV = 72,
    /* Only signal 9 is supported; other numbers return -1. */
    QK_SYS_SIGNAL_SEND = 73,
    /* 0 only after successful GPU transfer and flush; -1 on failure. */
    QK_SYS_GPU_FLUSH = 74,
    QK_SYS_DISK_COUNT = 82,
    QK_SYS_DISK_INFO = 83,
    QK_SYS_DISK_READ = 84,
    QK_SYS_DISK_WRITE = 85,
    QK_SYS_READ = 87,
    QK_SYS_WRITE = 88,
    QK_SYS_TTY_INPUT = 89,
    QK_SYS_FD_SET = 91,
    QK_SYS_GRANT_SHARED_BUFFER = 92,
    QK_SYS_RETIRE_SHARED_BUFFER = 93,
    QK_SYS_SHARED_BUFFER_INSTALLED = 94,
    /* Display geometry without granting access to the scanout buffer. */
    QK_SYS_DISPLAY_INFO = 95,
    /* Like SEND_RECV, but reply->type specifies the expected response type. */
    QK_SYS_IPC_SEND_RECV_TYPE = 96,
    QK_SYS_NET_ACTIVATE = 97,
    QK_SYS_NET_POLL = 98,
    QK_SYS_SOCKET_CREATE = 99,
    QK_SYS_SOCKET_CONNECT = 100,
    QK_SYS_SOCKET_SEND = 101,
    QK_SYS_SOCKET_RECV = 102,
    QK_SYS_SOCKET_CLOSE = 103,
    QK_SYS_NET_RESOLVE = 104,
    QK_SYS_NET_RAW_RELEASE = 106,
    QK_SYS_SOCKET_FCNTL = 107,
    QK_SYS_SOCKET_POLL = 108,
    QK_SYS_SOCKET_ERROR = 109,
    QK_SYS_SOCKET_SETSOCKOPT = 110,
    QK_SYS_SOCKET_SHUTDOWN = 111,
    QK_SYS_NET_SET_DNS = 112,
    QK_SYS_NET_STATUS = 113,
    QK_SYS_NET_SEND = 114,
    QK_SYS_NET_RECEIVE = 115,
    QK_SYS_GET_MONOTONIC_US = 116,
    QK_SYS_NET_CONFIGURE = 117,
    QK_SYS_NET_PING = 118,
} qk_syscall_t;

#define QK_SPAWN_FOREGROUND_TTY 1u

/* Grants identify page-exclusive shared storage independently of its address. */
typedef struct {
    int dest_pid;
    uint32_t buffer_id, src_virt, size;
} shared_buffer_grant_t;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    void *buffer;
} fb_info_t;
#endif
