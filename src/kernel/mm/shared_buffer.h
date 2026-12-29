#ifndef SHARED_BUFFER_H
#define SHARED_BUFFER_H
#include "kernel/core/process.h"

/* Callers authorize sharing; this module owns grants and alias lifetimes. */
int k_shared_buffer_grant(process_t *src, int dest_pid, uint32_t buffer_id,
                        uint32_t src_virt, uint32_t size);
uint32_t k_shared_buffer_map(process_t *dest, process_t *src, uint32_t src_virt, uint32_t size);
/* Retire pending grants; return 1 while a client still uses the buffer, 0 once reusable. */
int k_shared_buffer_retire(process_t *src, uint32_t src_virt);
int k_shared_buffer_overlaps(int src_pid, uint32_t start, uint32_t end);
int k_shared_buffer_installed(process_t *src, int dest_pid, uint32_t buffer_id, uint32_t src_virt);
void k_shared_buffer_process_exit(int pid);
#endif
