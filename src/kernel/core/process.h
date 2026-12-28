#ifndef PROCESS_H
#define PROCESS_H
#include "abi/ipc.h"
#include "kernel/ipc/kipc.h"
#include "stdint.h"
#include "abi/process.h"
#define FD_KIND_TTY 1
#define FD_KIND_PIPE_READ 2
#define FD_KIND_PIPE_WRITE 3
typedef struct process_exit {
    int pid, code, notified;
    struct process_exit *next;
} process_exit_t;

typedef struct process {
    int pid;
    int parent_pid;
    uintptr_t saved_sp;
    uintptr_t kernel_stack;
    uintptr_t kstack_alloc;
    uintptr_t root_phys;
    uint32_t heap_end;
    uint32_t image_base;
    uint32_t image_end;
    struct process *next;
    process_state_t state;
    uint64_t wake_up_time;
    char name[16];
    message_queue_t ipc_queue;
    int ipc_wait_from;
    int ipc_reply_type;
    int ipc_reply_ready;
    message_t ipc_reply_slot;
    uint32_t shared_virt_bump;
    int exit_code;
    int waitpid_target;
    process_exit_t *exit_record, *exited_children;
    int tty_waiting;
    int tty_group;
    int pipe_wait_id;
    uint8_t fd_kind[3];
    int fd_object[3];
    char env[256];
} process_t;
extern process_t *volatile current_process;
void k_scheduler_init(void);
void k_scheduler_update_sleeps(void);
process_t *k_proc_spawn(uint8_t *code, uint32_t size);
void k_scheduler_yield(void);
void k_scheduler_direct_switch(struct process *dest);
void block_current_process(uint32_t ms);
process_t *k_proc_find_by_id(int pid);
void k_proc_terminate(int pid);
int k_proc_waitpid(int pid);
process_t *get_current_process(void);

long k_syscall_dispatch_aarch64(unsigned long number, uintptr_t arg0, uintptr_t arg1, uintptr_t arg2);

#endif
