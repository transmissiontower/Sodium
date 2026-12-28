#ifndef SODIUM_ABI_PROCESS_H
#define SODIUM_ABI_PROCESS_H

typedef enum {
    PROCESS_READY,
    PROCESS_RUNNING,
    PROCESS_BLOCKED,
    PROCESS_ZOMBIE,
    PROCESS_IPC_WAIT,
    PROCESS_WAIT_PID
} process_state_t;

typedef struct {
    int pid;
    process_state_t state;
    char name[16];
} process_info_t;

#endif
