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
    /* Private, zero-filled, non-executable pages. Map returns an address or 0. */
    QK_SYS_MAP_ANON = 97,
    QK_SYS_UNMAP_ANON = 98,
    QK_SYS_FD_KIND = 99,
    QK_SYS_FD_CLOSE = 100,
    /* Like READ/WRITE, with specific negative errors instead of a generic -1. */
    QK_SYS_READ_STATUS = 101,
    QK_SYS_WRITE_STATUS = 102,
} qk_syscall_t;

enum {
    QK_IO_BAD_FD = -2,
    QK_IO_FAULT = -3,
    QK_IO_BROKEN_PIPE = -4,
};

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
