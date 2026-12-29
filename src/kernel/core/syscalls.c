#include "abi/syscalls.h"
#include "kernel/core/klog.h"
#include "drivers/video/framebuffer.h"
#include "drivers/rtc/rtc.h"
#include "kernel/core/tick.h"
#include "abi/ipc.h"
#include "kernel/core/process.h"
#include "stdlib.h"
#include "kernel/mm/memory.h"
#include "kernel/mm/shared_buffer.h"
#include "kernel/lib/util.h"
#include "kernel/net/lwip_port.h"
#include "kernel/net/tcp_socket.h"
#include "kernel/net/net_raw.h"
#include "poll.h"
#include "arch/aarch64/platform.h"
extern uint32_t total_alloc;
extern uint32_t total_phys_pages;
static int sys_pipe_write(int fd, const uint8_t *buf, uint32_t len);
static int sys_pipe_read(int fd, uint8_t *buf, uint32_t len);
int sys_fd_set(int pid, int fd, int object, int kind);
static int storage_server_pid = -1;
static int display_server_pid = -1;
static int input_server_pid = -1;
static int ttysh_server_pid = -1;
static int terminal_pid = -1;
static int window_manager_pid = -1;
static int desktop_shell_pid = -1;
static int tty_foreground_group;
static void tty_set_foreground(int group);
static uint32_t kphys_list[4096];
static int user_input_ok(const void *ptr, uint32_t size) {
    uintptr_t addr = (uintptr_t)ptr;
    if (addr < 0x1000)
        return 0;
    if (addr >= KERNEL_START || (addr + size) > KERNEL_START || (addr + size) < addr)
        return 0;
    return mm_user_range_ok((uint32_t)addr, size);
}

static int user_output_ok(const void *ptr, uint32_t size) {
    uintptr_t addr = (uintptr_t)ptr;
    return addr >= 0x1000 && addr < KERNEL_START && size <= KERNEL_START - addr &&
           mm_user_writable_range((uint32_t)addr, size);
}

static int user_str_copy(char *dst, const char *src, uint32_t cap, int truncate) {
    if (cap == 0)
        return -1;
    uintptr_t base = (uintptr_t)src;
    if (base < 0x1000 || base >= KERNEL_START)
        return -1;
    for (uint32_t i = 0; i + 1 < cap; i++) {
        uintptr_t a = base + i;
        if (a >= KERNEL_START)
            return -1;
        if (i == 0 || (a & 0xFFF) == 0) {
            if (!mm_user_range_ok((uint32_t)a, 1))
                return -1;
        }
        char c = src[i];
        dst[i] = c;
        if (!c)
            return (int)i;
    }
    if (!truncate)
        return -1;
    dst[cap - 1] = 0;
    return (int)(cap - 1);
}
int sys_set_server_pid(int type, int pid) {
    if (type == 0)
        storage_server_pid = pid;
    else if (type == 1)
        display_server_pid = pid;
    else if (type == 2)
        input_server_pid = pid;
    else if (type == 3) {
        ttysh_server_pid = pid;
        process_t *shell = k_proc_find_by_id(pid);
        if (shell) {
            for (int fd = 0; fd < 3; ++fd)
                shell->fd_object[fd] = pid;
        }
    } else if (type == 4)
        terminal_pid = pid;
    else if (type == 5)
        window_manager_pid = pid;
    else if (type == 6)
        desktop_shell_pid = pid;
    return 0;
}
int sys_get_server_pid(int type) {
    if (type == 0)
        return storage_server_pid;
    if (type == 1)
        return display_server_pid;
    if (type == 2)
        return input_server_pid;
    if (type == 3)
        return ttysh_server_pid;
    if (type == 4)
        return terminal_pid;
    if (type == 5)
        return window_manager_pid;
    if (type == 6)
        return desktop_shell_pid;
    return -1;
}
static int is_server_pid(int pid) {
    return pid >= 0 && (pid == storage_server_pid || pid == display_server_pid ||
                        pid == input_server_pid || pid == ttysh_server_pid);
}

static int is_system_pid(int pid) {
    return (pid >= 0 && pid <= 1) || is_server_pid(pid);
}
static int caller_is_system(void) {
    return is_system_pid(current_process->pid);
}
static void notify_child_exits(process_t *parent) {
    for (process_exit_t *record = parent->exited_children; record; record = record->next) {
        if (record->notified) continue;
        if (parent->ipc_queue.count == IPC_QUEUE_SIZE) break;
        message_t *slot = &parent->ipc_queue.messages[parent->ipc_queue.tail];
        memset(slot, 0, sizeof(*slot));
        slot->type = MSG_PROCESS_TERMINATED;
        slot->data1 = (uint32_t)record->pid;
        slot->data2 = (uint32_t)record->code;
        slot->sender_pid = 0;
        parent->ipc_queue.tail = (parent->ipc_queue.tail + 1) % IPC_QUEUE_SIZE;
        parent->ipc_queue.count++;
        record->notified = 1;
        if (parent->state == PROCESS_BLOCKED || parent->state == PROCESS_IPC_WAIT)
            parent->state = PROCESS_READY;
    }
}

void k_notify_server_proc_exit(int pid) {
    k_shared_buffer_process_exit(pid);
    if (pid == tty_foreground_group || pid == ttysh_server_pid)
        tty_set_foreground(0);
    process_t *dead = k_proc_find_by_id(pid);
    if (dead && dead->parent_pid >= 0) {
        process_t *parent = k_proc_find_by_id(dead->parent_pid);
        if (parent) notify_child_exits(parent);
    }
    if (display_server_pid < 0 || (dead && dead->parent_pid == display_server_pid)) return;
    process_t *comp = k_proc_find_by_id(display_server_pid);
    if (comp && comp->ipc_queue.count < IPC_QUEUE_SIZE) {
        message_t *slot = &comp->ipc_queue.messages[comp->ipc_queue.tail];
        memset(slot, 0, sizeof(message_t));
        slot->type = MSG_PROCESS_TERMINATED;
        slot->data1 = (uint32_t)pid;
        slot->sender_pid = 0;
        comp->ipc_queue.tail = (comp->ipc_queue.tail + 1) % IPC_QUEUE_SIZE;
        comp->ipc_queue.count++;
        if (comp->state == PROCESS_BLOCKED || comp->state == PROCESS_IPC_WAIT)
            comp->state = PROCESS_READY;
    }
}
int sys_exit(int code) {
    KLOG_PROC(LOG_INFO, "EXIT pid=%d name='%s' code=%d", current_process->pid,
              current_process->name, code);
    current_process->exit_code = code;
    k_proc_terminate(current_process->pid);
    k_scheduler_yield();
    return 0;
}
int sys_kill(int pid) {
    if (pid <= 1)
        return -1;
    if (is_server_pid(pid))
        return -1; 
    process_t *target = k_proc_find_by_id(pid);
    if (!target || (!caller_is_system() && target->parent_pid != current_process->pid))
        return -1;
    KLOG_PROC(LOG_WARN, "KILL pid=%d by=%d name='%s'", pid, current_process->pid,
              current_process->name);
    k_proc_terminate(pid);
    return 0;
}
int sys_uptime() {
    return (int)get_uptime_ms();
}
int sys_sleep(uint32_t ms) {
    block_current_process(ms);
    return 0;
}
int sys_spawn(void *buffer, uint32_t size, uint32_t flags) {
    if (!buffer || size == 0 || (flags &&
        (flags != QK_SPAWN_FOREGROUND_TTY || current_process->pid != ttysh_server_pid)))
        return -1;
    if (!user_input_ok(buffer, size))
        return -1;
    process_t *proc = k_proc_spawn((uint8_t *)buffer, size);
    if (!proc)
        return -1;
    if (flags == QK_SPAWN_FOREGROUND_TTY) {
        proc->tty_group = proc->pid;
        tty_set_foreground(proc->tty_group);
    }
    return proc->pid;
}
static int sys_display_info(fb_info_t *user_info) {
    if (!user_output_ok(user_info, sizeof(fb_info_t)))
        return -1;
    user_info->width = fb_width;
    user_info->height = fb_height;
    user_info->pitch = fb_pitch;
    user_info->bpp = fb_bpp;
    user_info->buffer = 0;
    return 0;
}

int sys_map_fb(fb_info_t *user_info) {
    if (current_process->pid != display_server_pid ||
        !user_output_ok(user_info, sizeof(fb_info_t)))
        return -1;
    uint32_t phys_base = fb_phy_addr & ~0xFFF;
    uint32_t offset = fb_phy_addr & 0xFFF;
    uint64_t size = ((uint64_t)fb_size_bytes + offset + 0xFFF) & ~(uint64_t)0xFFF;
    if (!fb_size_bytes || size > USER_SHARED_BASE - USER_FB_VIRT_START)
        return -1;

    uint32_t mapped = 0;
    for (uint32_t i = 0; i < size; i += 4096) {
        uint32_t existing = mm_user_virt_to_phys(USER_FB_VIRT_START + i);
        if (existing && (existing & ~0xFFFu) != phys_base + i)
            return -1;
        if (existing)
            ++mapped;
    }
    if (mapped && mapped != size / 4096)
        return -1;
    if (!mapped) {
        uint32_t i = 0;
        for (; i < size; i += 4096) {
            if (!mm_vmm_try_map_page(USER_FB_VIRT_START + i, phys_base + i,
                                     PAGE_FLAG_WRITE | PAGE_FLAG_USER | PAGE_FLAG_SHARED)) {
                while (i) {
                    i -= 4096;
                    mm_vmm_unmap_page(USER_FB_VIRT_START + i);
                }
                return -1;
            }
        }
    }
    sys_display_info(user_info);
    user_info->buffer = (void *)(uintptr_t)(USER_FB_VIRT_START + offset);
    return 0;
}
static void ipc_enqueue(process_t *dest, message_t *msg, int sender_pid) {
    message_t *slot = &dest->ipc_queue.messages[dest->ipc_queue.tail];
    memcpy(slot, msg, sizeof(message_t));
    slot->sender_pid = sender_pid;
    dest->ipc_queue.tail = (dest->ipc_queue.tail + 1) % IPC_QUEUE_SIZE;
    dest->ipc_queue.count++;
}
static message_t *ipc_dequeue(process_t *proc) {
    message_t *slot = &proc->ipc_queue.messages[proc->ipc_queue.head];
    proc->ipc_queue.head = (proc->ipc_queue.head + 1) % IPC_QUEUE_SIZE;
    proc->ipc_queue.count--;
    return slot;
}
int sys_ipc_send(int dest_pid, message_t *user_msg) {
    if (!user_input_ok(user_msg, sizeof(message_t)))
        return -1;
    process_t *dest = k_proc_find_by_id(dest_pid);
    if (!dest) {
        KLOG_IPC(LOG_WARN, "send: pid=%d→%d NOENT", current_process->pid, dest_pid);
        return -1;
    }
    if (dest->ipc_wait_from == current_process->pid &&
        (!dest->ipc_reply_type || user_msg->type == dest->ipc_reply_type ||
         user_msg->type == MSG_ERROR)) {
        KLOG_IPC(LOG_TRACE, "reply: pid=%d→%d type=%d", current_process->pid, dest_pid,
                 user_msg->type);
        memcpy(&dest->ipc_reply_slot, user_msg, sizeof(message_t));
        dest->ipc_reply_slot.sender_pid = current_process->pid;
        dest->ipc_reply_ready = 1;
        dest->state = PROCESS_READY;
        k_scheduler_direct_switch(dest);
        return 0;
    }
    if (dest->ipc_queue.count >= IPC_QUEUE_SIZE) {
        KLOG_IPC(LOG_WARN, "send: pid=%d→%d FULL (type=%d q=%d)", current_process->pid, dest_pid,
                 user_msg->type, dest->ipc_queue.count);
        return IPC_ERR_QUEUE_FULL;
    }
    KLOG_IPC(LOG_TRACE, "send: pid=%d→%d type=%d q=%d", current_process->pid, dest_pid,
             user_msg->type, dest->ipc_queue.count);
    ipc_enqueue(dest, user_msg, current_process->pid);
    if (dest->ipc_wait_from == -1 &&
        (dest->state == PROCESS_IPC_WAIT || dest->state == PROCESS_BLOCKED))
        dest->state = PROCESS_READY;
    return 0;
}
int sys_ipc_send_recv(int dest_pid, message_t *send_msg, message_t *recv_msg,
                      int expected_type) {
    if (!user_input_ok(send_msg, sizeof(message_t)))
        return -1;
    if (!user_output_ok(recv_msg, sizeof(message_t)))
        return -1;
    process_t *dest = k_proc_find_by_id(dest_pid);
    if (!dest) {
        KLOG_IPC(LOG_WARN, "sendrecv: pid=%d→%d NOENT", current_process->pid, dest_pid);
        return -1;
    }
    if (dest->ipc_queue.count >= IPC_QUEUE_SIZE)
        KLOG_IPC(LOG_WARN, "sendrecv: pid=%d→%d FULL q=%d, spinning", current_process->pid,
                 dest_pid, dest->ipc_queue.count);
    if (dest->ipc_wait_from == current_process->pid) {
        KLOG_IPC(LOG_WARN, "sendrecv: pid=%d→%d would deadlock", current_process->pid, dest_pid);
        return -1;
    }
    for (int spins = 0; dest->ipc_queue.count >= IPC_QUEUE_SIZE; spins++) {
        if (spins > 10000)
            return -1;
        k_scheduler_yield();
        dest = k_proc_find_by_id(dest_pid);
        if (!dest)
            return -1;
    }
    KLOG_IPC(LOG_TRACE, "sendrecv: pid=%d→%d type=%d (wait reply)", current_process->pid, dest_pid,
             send_msg->type);
    ipc_enqueue(dest, send_msg, current_process->pid);
    current_process->ipc_wait_from = dest_pid;
    current_process->ipc_reply_type = expected_type;
    current_process->ipc_reply_ready = 0;
    current_process->state = PROCESS_IPC_WAIT;
    if (dest->state == PROCESS_IPC_WAIT || dest->state == PROCESS_READY) {
        if (dest->state != PROCESS_RUNNING)
            k_scheduler_direct_switch(dest);
    } else {
        if (dest->state == PROCESS_BLOCKED)
            dest->state = PROCESS_READY;
        k_scheduler_yield();
    }
    while (!current_process->ipc_reply_ready) {
        current_process->state = PROCESS_IPC_WAIT;
        k_scheduler_yield();
    }
    if (current_process->ipc_reply_ready == 2) {
        current_process->ipc_wait_from = -1;
        current_process->ipc_reply_type = 0;
        current_process->ipc_reply_ready = 0;
        return -1;
    }
    current_process->ipc_wait_from = -1;
    current_process->ipc_reply_type = 0;
    KLOG_IPC(LOG_TRACE, "sendrecv: pid=%d←%d reply type=%d", current_process->pid, dest_pid,
             current_process->ipc_reply_slot.type);
    memcpy(recv_msg, &current_process->ipc_reply_slot, sizeof(message_t));
    return 0;
}
int sys_ipc_recv(message_t *user_msg) {
    if (!user_output_ok(user_msg, sizeof(message_t)))
        return -1;
    while (current_process->ipc_queue.count == 0) {
        current_process->state = PROCESS_IPC_WAIT;
        k_scheduler_yield();
    }
    if (!user_output_ok(user_msg, sizeof(message_t))) return -1;
    message_t *slot = ipc_dequeue(current_process);
    KLOG_IPC(LOG_TRACE, "recv: pid=%d←%d type=%d q=%d", current_process->pid, slot->sender_pid,
             slot->type, current_process->ipc_queue.count);
    memcpy(user_msg, slot, sizeof(message_t));
    notify_child_exits(current_process);
    return 0;
}
int sys_ipc_recv_nb(message_t *user_msg) {
    if (!user_output_ok(user_msg, sizeof(message_t)))
        return -1;
    if (current_process->ipc_queue.count == 0)
        return -1;
    message_t *slot = ipc_dequeue(current_process);
    memcpy(user_msg, slot, sizeof(message_t));
    notify_child_exits(current_process);
    return 0;
}

#define TTY_LINE_CAP 256
static uint8_t tty_line[TTY_LINE_CAP];
static uint32_t tty_line_len, tty_line_pos;
static int tty_line_ready;
static int tty_eof_pending;
extern process_t *ready_queue;

static void tty_wake_readers(void) {
    process_t *p = ready_queue;
    if (!p) return;
    do {
        if (p->tty_waiting && p->state == PROCESS_BLOCKED)
            p->state = PROCESS_READY;
        p = p->next;
    } while (p != ready_queue);
}

static void tty_clear_input(void) {
    tty_line_len = tty_line_pos = 0;
    tty_line_ready = tty_eof_pending = 0;
}

static void tty_set_foreground(int group) {
    tty_foreground_group = group;
    tty_clear_input();
    tty_wake_readers();
}

static int tty_has_endpoint(int fd) {
    return ttysh_server_pid > 0 && current_process->fd_kind[fd] == FD_KIND_TTY &&
           current_process->fd_object[fd] == ttysh_server_pid;
}

static int tty_can_read(void) {
    return tty_has_endpoint(0) && tty_foreground_group > 0 &&
           current_process->tty_group == tty_foreground_group;
}

int sys_tty_read(int fd, void *ubuf, uint32_t count) {
    if (fd < 0 || fd > 2 || current_process->fd_kind[fd] == 0 || (!ubuf && count)) return -1;
    if (!count) return 0;
    if (!user_output_ok(ubuf, count)) return -1;
    if (current_process->fd_kind[fd] == FD_KIND_PIPE_READ)
        return sys_pipe_read(fd, (uint8_t *)ubuf, count);
    if (fd != 0 || !tty_can_read()) return -1;
    while (!tty_line_ready) {
        current_process->tty_waiting = 1;
        current_process->state = PROCESS_BLOCKED;
        current_process->wake_up_time = 0;
        k_scheduler_yield();
        if (!tty_can_read()) break;
    }
    current_process->tty_waiting = 0;
    if (!tty_can_read() || !user_output_ok(ubuf, count))
        return -1;
    if (tty_eof_pending && tty_line_pos == tty_line_len) {
        tty_eof_pending = 0;
        tty_line_ready = 0;
        return 0;
    }
    uint32_t n = tty_line_len - tty_line_pos;
    if (n > count) n = count;
    memcpy(ubuf, tty_line + tty_line_pos, n);
    tty_line_pos += n;
    if (tty_line_pos == tty_line_len) {
        tty_line_len = tty_line_pos = 0;
        tty_line_ready = tty_eof_pending;
    }
    return (int)n;
}

int sys_tty_write(int fd, const void *ubuf, uint32_t count) {
    if (fd < 0 || fd > 2 || current_process->fd_kind[fd] == 0 || (!ubuf && count)) return -1;
    if (!count) return 0;
    if (!user_input_ok(ubuf, count)) return -1;
    if (current_process->fd_kind[fd] == FD_KIND_PIPE_WRITE)
        return sys_pipe_write(fd, (const uint8_t *)ubuf, count);
    if ((fd != 1 && fd != 2) || !tty_has_endpoint(fd)) return -1;
    int ttysh = ttysh_server_pid;
    process_t *dest = k_proc_find_by_id(ttysh);
    if (!dest) return -1;
    uint32_t done = 0;
    while (done < count) {
        uint32_t n = count - done;
        if (n > sizeof(((message_t *)0)->payload)) n = sizeof(((message_t *)0)->payload);
        if (dest->ipc_queue.count >= IPC_QUEUE_SIZE) return done ? (int)done : -1;
        message_t msg;
        memset(&msg, 0, sizeof(msg));
        msg.type = MSG_TTY_OUTPUT;
        msg.data1 = n;
        memcpy(msg.payload, (const uint8_t *)ubuf + done, n);
        ipc_enqueue(dest, &msg, 0);
        if (dest->state == PROCESS_IPC_WAIT || dest->state == PROCESS_BLOCKED)
            dest->state = PROCESS_READY;
        done += n;
    }
    return (int)done;
}

int sys_tty_input(int ch) {
    if (current_process->pid != ttysh_server_pid || ch < 0 || ch > 255) return -1;
    if (ch == 3) { tty_clear_input(); return 0; }
    if (tty_foreground_group <= 0) return -1;
    if (tty_line_ready) return -1;
    if (ch == '\b' || ch == 127) {
        if (tty_line_len && tty_line[tty_line_len - 1] != '\n') tty_line_len--;
        return 0;
    }
    if (ch == 4) {
        tty_eof_pending = 1;
        tty_line_ready = 1;
        tty_wake_readers();
        return 0;
    }
    /* Reserve the last byte for newline so a full line remains submit-able. */
    if (tty_line_len >= TTY_LINE_CAP - (ch == '\n' ? 0u : 1u)) return -1;
    tty_line[tty_line_len++] = (uint8_t)ch;
    if (ch == '\n') {
        tty_eof_pending = 0;
        tty_line_ready = 1;
        tty_wake_readers();
    }
    return 0;
}
int sys_sbrk(uint32_t size) {
    uint32_t old_heap_end = current_process->heap_end;
    if (size == 0)
        return (int)old_heap_end;
    uint64_t new_end64 = (uint64_t)old_heap_end + size;
    if (new_end64 > USER_FB_VIRT_START)
        return -1;
    uint32_t new_heap_end = (uint32_t)new_end64;
    uint32_t start_addr = (old_heap_end + 4095) & ~4095U;
    uint32_t end_addr = (new_heap_end + 4095) & ~4095U;
    uint32_t addr;
    for (addr = start_addr; addr < end_addr; addr += 4096) {
        uint32_t phys = mm_pmm_alloc_frame();
        if (!phys)
            goto fail;
        memset((void *)arm_ram_virt(phys), 0, 4096);
        if (!mm_vmm_try_map_page(addr, phys, PAGE_FLAG_WRITE | PAGE_FLAG_USER)) {
            mm_pmm_free_frame(phys);
            goto fail;
        }
    }
    current_process->heap_end = new_heap_end;
    return (int)old_heap_end;
fail:
    for (uint32_t a = start_addr; a < addr; a += 4096) {
        uint32_t ph = mm_user_virt_to_phys(a) & ~0xFFFU;
        mm_vmm_unmap_page(a);
        if (ph)
            mm_pmm_free_frame(ph);
    }
    return -1;
}
int sys_get_procs(process_info_t *out, int max) {
    extern process_t *ready_queue;
    if (max <= 0)
        return -1;
    if (max > 256)
        max = 256;
    if (!user_output_ok(out, (uint32_t)max * sizeof(process_info_t)))
        return -1;
    if (!ready_queue)
        return 0;
    process_t *curr = ready_queue;
    int count = 0;
    do {
        out[count].pid = curr->pid;
        out[count].state = curr->state;
        strncpy(out[count].name, curr->name, 15);
        out[count].name[15] = 0;
        count++;
        curr = curr->next;
        if (count >= max)
            break;
    } while (curr && curr != ready_queue);
    return count;
}
int sys_set_proc_name(int pid, const char *name) {
    char tmp[16];
    if (user_str_copy(tmp, name, sizeof(tmp), 1) < 0)
        return -1;
    process_t *p = (pid == -1) ? current_process : k_proc_find_by_id(pid);
    if (!p)
        return -1;
    if (p != current_process && !caller_is_system() && p->name[0] != 0)
        return -1;
    memcpy(p->name, tmp, sizeof(tmp));
    p->name[15] = 0;
    return 0;
}
int sys_get_time(Time *user_time) {
    if (!user_output_ok(user_time, sizeof(Time)))
        return -1;
    Time now;
    memset(&now, 0, sizeof(now));
    drv_rtc_read_datetime(&now);
    memcpy(user_time, &now, sizeof(now));
    return 0;
}
int sys_power_action(int action) {
    if (!caller_is_system())
        return -1;
    if (action == 0)
        arm_psci_system_off();
    if (action == 1)
        arm_psci_system_reset();
    return -1;
}
int sys_get_stats(uint32_t *used, uint32_t *total, uint32_t *cpu) {
    if (!user_output_ok(used, 4) || !user_output_ok(total, 4) || !user_output_ok(cpu, 4))
        return -1;
    extern uint32_t total_alloc;
    extern uint32_t total_phys_pages;
    extern uint32_t cpu_usage_pct;
    *used = total_alloc * 4096;
    *total = total_phys_pages * 4096;
    *cpu = cpu_usage_pct;
    return 0;
}

int sys_virt_to_phys_list(uint32_t virt, uint32_t size, uint32_t *out) {
    if (current_process->pid != storage_server_pid || size == 0 || !out)
        return -1;
    if ((uint64_t)virt + size > KERNEL_START)
        return -1;
    uint32_t offset = virt & 0xFFF;
    uint32_t page_base = virt & ~0xFFFU;
    uint64_t pages64 = ((uint64_t)offset + size + 4095) / 4096;
    if (pages64 > 4096)
        return -1;
    uint32_t pages = (uint32_t)pages64;
    if (!user_output_ok(out, pages * 4))
        return -1;
    for (uint32_t i = 0; i < pages; i++) {
        if (!mm_user_virt_to_phys(page_base + i * 4096))
            return -1;
    }
    for (uint32_t i = 0; i < pages; i++) {
        uint32_t phys = mm_user_virt_to_phys(page_base + i * 4096) & 0xFFFFF000U;
        mm_page_mark_exported(phys, current_process->pid);
        out[i] = phys;
    }
    return (int)pages;
}

uint32_t sys_map_phys_list(uint32_t *phys_pages, uint32_t count) {
    if (!phys_pages || count == 0 || count > 4096)
        return 0;
    if (!user_input_ok(phys_pages, count * 4))
        return 0;
    memcpy(kphys_list, phys_pages, count * 4);
    uint32_t virt_start = current_process->shared_virt_bump;
    if ((uint64_t)virt_start + (uint64_t)count * 4096 > USER_SHARED_LIMIT)
        return 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t phys = kphys_list[i];
        if (!phys || (phys & 0xFFF) || !mm_page_is_exported(phys))
            return 0;
        int owner = mm_page_export_owner(phys);
        if (!caller_is_system() && owner != current_process->pid && owner != storage_server_pid)
            return 0;
    }
    for (uint32_t i = 0; i < count; i++) {
        mm_vmm_map_page(virt_start + i * 4096, kphys_list[i],
                        PAGE_FLAG_WRITE | PAGE_FLAG_USER | PAGE_FLAG_SHARED);
    }
    current_process->shared_virt_bump += count * 4096;
    return virt_start;
}
static uint32_t sys_map_shared_buffer(int src_pid, uint32_t src_virt, uint32_t size) {
    if (src_pid != display_server_pid)
        return 0;
    return k_shared_buffer_map(current_process, k_proc_find_by_id(src_pid), src_virt, size);
}
static int sys_grant_shared_buffer(int dest_pid, uint32_t src_virt, uint32_t size,
                                 uint32_t buffer_id) {
    if (current_process->pid != display_server_pid)
        return -1;
    return k_shared_buffer_grant(current_process, dest_pid, buffer_id, src_virt, size);
}
static int sys_retire_shared_buffer(uint32_t src_virt) {
    if (current_process->pid != display_server_pid)
        return -1;
    return k_shared_buffer_retire(current_process, src_virt);
}
int sys_waitpid(int pid) {
    return k_proc_waitpid(pid);
}
#define MAX_PIPES 16
#define PIPE_BUF_SIZE 4096
typedef struct {
    int id;
    int created;
    int readers, writers, owner_closed;
    int owner_pid;
    char name[16];
    uint8_t buf[PIPE_BUF_SIZE];
    uint32_t head, tail, count;
    uint32_t generation;
} kpipe_t;
static kpipe_t k_pipes[MAX_PIPES];
static int k_pipes_inited = 0;
static void pipes_init(void) {
    if (k_pipes_inited)
        return;
    for (int i = 0; i < MAX_PIPES; i++) {
        k_pipes[i].id = 0;
        k_pipes[i].created = 0;
    }
    k_pipes_inited = 1;
}
int sys_pipe_create(const char *uname) {
    char name[16];
    if (user_str_copy(name, uname, sizeof(name), 1) < 0)
        return -1;
    pipes_init();
    for (int i = 0; i < MAX_PIPES; i++) {
        if (k_pipes[i].id == 0) {
            k_pipes[i].id = i + 1;
            k_pipes[i].created = 1;
            k_pipes[i].readers = k_pipes[i].writers = 0;
            k_pipes[i].owner_closed = 0;
            k_pipes[i].owner_pid = current_process->pid;
            strncpy(k_pipes[i].name, name, 15);
            k_pipes[i].name[15] = 0;
            k_pipes[i].head = 0;
            k_pipes[i].tail = 0;
            k_pipes[i].count = 0;
            k_pipes[i].generation++;
            return i + 1;
        }
    }
    return -1;
}
/* Every waiter owns its registration; multiple readers/writers cannot overwrite it. */
static void pipe_wake(int id) {
    process_t *proc = ready_queue;
    if (!proc) return;
    do {
        if (proc->pipe_wait_id == id && proc->state == PROCESS_BLOCKED)
            proc->state = PROCESS_READY;
        proc = proc->next;
    } while (proc != ready_queue);
}

static void pipe_wait(int id) {
    current_process->pipe_wait_id = id;
    current_process->wake_up_time = 0;
    current_process->state = PROCESS_BLOCKED;
    k_scheduler_yield();
    current_process->pipe_wait_id = 0;
}

static int pipe_binding_ok(int fd, int id, int kind, uint32_t generation) {
    return current_process->fd_kind[fd] == kind && current_process->fd_object[fd] == id &&
           k_pipes[id - 1].id == id && k_pipes[id - 1].generation == generation;
}

static int sys_pipe_write(int fd, const uint8_t *buf, uint32_t len) {
    int id = current_process->fd_object[fd];
    if (id < 1 || id > MAX_PIPES || !user_input_ok(buf, len)) return -1;
    kpipe_t *p = &k_pipes[id - 1];
    uint32_t generation = p->generation;
    for (uint32_t w = 0; w < len; w++) {
        for (;;) {
            if (!pipe_binding_ok(fd, id, FD_KIND_PIPE_WRITE, generation) || !p->readers)
                return w ? (int)w : -1;
            if (p->count < PIPE_BUF_SIZE) break;
            pipe_wait(id);
            if (!user_input_ok(buf + w, len - w)) return w ? (int)w : -1;
        }
        p->buf[p->tail] = buf[w];
        p->tail = (p->tail + 1) % PIPE_BUF_SIZE;
        p->count++;
        if (p->count == 1) pipe_wake(id);
    }
    return (int)len;
}

static int sys_pipe_read(int fd, uint8_t *buf, uint32_t len) {
    int id = current_process->fd_object[fd];
    if (id < 1 || id > MAX_PIPES || !user_output_ok(buf, len)) return -1;
    kpipe_t *p = &k_pipes[id - 1];
    uint32_t generation = p->generation;
    for (;;) {
        if (!pipe_binding_ok(fd, id, FD_KIND_PIPE_READ, generation)) return -1;
        if (p->count) break;
        if (!p->writers) return 0;
        pipe_wait(id);
    }
    if (!user_output_ok(buf, len)) return -1;
    uint32_t n = len < p->count ? len : p->count;
    for (uint32_t r = 0; r < n; r++) {
        buf[r] = p->buf[p->head];
        p->head = (p->head + 1) % PIPE_BUF_SIZE;
        p->count--;
    }
    pipe_wake(id);
    return (int)n;
}

int sys_pipe_close(int id) {
    if (id < 1 || id > MAX_PIPES || !k_pipes[id - 1].id) return -1;
    kpipe_t *p = &k_pipes[id - 1];
    if (p->owner_pid != current_process->pid || p->owner_closed) return -1;
    p->owner_closed = 1;
    if (!p->readers && !p->writers) p->id = 0;
    pipe_wake(id);
    return 0;
}

static void pipe_detach(process_t *proc, int fd) {
    int kind = proc->fd_kind[fd], id = proc->fd_object[fd];
    proc->fd_kind[fd] = 0;
    proc->fd_object[fd] = 0;
    if ((kind != FD_KIND_PIPE_READ && kind != FD_KIND_PIPE_WRITE) ||
        id < 1 || id > MAX_PIPES) return;
    kpipe_t *p = &k_pipes[id - 1];
    if (kind == FD_KIND_PIPE_READ) p->readers--;
    else p->writers--;
    if (p->owner_closed && !p->readers && !p->writers) p->id = 0;
    pipe_wake(id);
}

void k_pipe_process_inherit(process_t *proc) {
    for (int fd = 0; fd < 3; fd++) {
        int kind = proc->fd_kind[fd], id = proc->fd_object[fd];
        if (kind == FD_KIND_PIPE_READ) k_pipes[id - 1].readers++;
        else if (kind == FD_KIND_PIPE_WRITE) k_pipes[id - 1].writers++;
    }
}

void k_pipe_process_exit(process_t *proc) {
    for (int fd = 0; fd < 3; fd++) pipe_detach(proc, fd);
    for (int i = 0; i < MAX_PIPES; i++) {
        kpipe_t *p = &k_pipes[i];
        if (p->id && p->owner_pid == proc->pid) {
            p->owner_closed = 1;
            if (!p->readers && !p->writers) p->id = 0;
            pipe_wake(i + 1);
        }
    }
}

static int pipe_can_bind(int id, int kind) {
    kpipe_t *p = &k_pipes[id - 1];
    if (p->owner_pid == current_process->pid && !p->owner_closed) return 1;
    /* An inherited endpoint grants only its existing direction, not the whole pipe. */
    for (int fd = 0; fd < 3; fd++)
        if (current_process->fd_kind[fd] == kind && current_process->fd_object[fd] == id)
            return 1;
    return 0;
}

int sys_fd_set(int pid, int fd, int object, int kind) {
    if (fd < 0 || fd > 2) return -1;
    process_t *target = k_proc_find_by_id(pid);
    if (!target || target->parent_pid != current_process->pid) return -1;
    if (kind == FD_KIND_TTY) {
        if (object != 0 || !tty_has_endpoint(fd)) return -1;
        object = ttysh_server_pid;
    } else if (kind == FD_KIND_PIPE_READ || kind == FD_KIND_PIPE_WRITE) {
        if (object < 1 || object > MAX_PIPES || !k_pipes[object - 1].id ||
            !pipe_can_bind(object, kind)) return -1;
    } else return -1;
    if (target->fd_kind[fd] == kind && target->fd_object[fd] == object) return 0;
    /* Retain first: changing direction within the same pipe must not free it. */
    if (kind == FD_KIND_PIPE_READ) k_pipes[object - 1].readers++;
    else if (kind == FD_KIND_PIPE_WRITE) k_pipes[object - 1].writers++;
    pipe_detach(target, fd);
    target->fd_kind[fd] = (uint8_t)kind;
    target->fd_object[fd] = object;
    if (fd == 0 && target->tty_waiting && target->state == PROCESS_BLOCKED)
        target->state = PROCESS_READY;
    return 0;
}
#define MAX_ALARMS 32
typedef struct {
    int pid;
    uint64_t fire_at;
} k_alarm_entry_t;
static k_alarm_entry_t k_alarms[MAX_ALARMS];
static int k_alarms_inited = 0;
static void alarms_init(void) {
    if (k_alarms_inited)
        return;
    for (int i = 0; i < MAX_ALARMS; i++)
        k_alarms[i].pid = 0;
    k_alarms_inited = 1;
}
int sys_set_alarm(uint32_t ms) {
    alarms_init();
    int free_slot = -1;
    for (int i = 0; i < MAX_ALARMS; i++) {
        if (k_alarms[i].pid == current_process->pid) {
            k_alarms[i].pid = 0;
            if (free_slot < 0)
                free_slot = i;
        } else if (k_alarms[i].pid == 0 && free_slot < 0) {
            free_slot = i;
        }
    }
    if (ms == 0)
        return 0;
    if (free_slot < 0)
        return -1;
    k_alarms[free_slot].pid = current_process->pid;
    k_alarms[free_slot].fire_at = get_uptime_ms() + ms;
    return 0;
}
void sys_alarm_tick(uint64_t now_ms) {
    if (!k_alarms_inited)
        return;
    for (int i = 0; i < MAX_ALARMS; i++) {
        if (k_alarms[i].pid > 0 && now_ms >= k_alarms[i].fire_at) {
            process_t *target = k_proc_find_by_id(k_alarms[i].pid);
            if (!target) {
                k_alarms[i].pid = 0;
                continue;
            }
            if (target->ipc_queue.count >= IPC_QUEUE_SIZE)
                continue;
            k_alarms[i].pid = 0;
            message_t *slot = &target->ipc_queue.messages[target->ipc_queue.tail];
            memset(slot, 0, sizeof(message_t));
            slot->type = MSG_ALARM;
            slot->sender_pid = 0;
            target->ipc_queue.tail = (target->ipc_queue.tail + 1) % IPC_QUEUE_SIZE;
            target->ipc_queue.count++;
            if (target->state == PROCESS_BLOCKED || target->state == PROCESS_IPC_WAIT)
                target->state = PROCESS_READY;
        }
    }
}
int sys_setenv(const char *ukv) {
    char kv[256];
    if (user_str_copy(kv, ukv, sizeof(kv), 0) < 0)
        return -1;
    const char *eq = kv;
    while (*eq && *eq != '=')
        eq++;
    if (*eq != '=')
        return -1;
    uint32_t klen = (uint32_t)(eq - kv);
    if (klen == 0 || klen > 63)
        return -1;
    static char tmp[256];
    uint32_t kv_len = 0;
    while (kv[kv_len])
        kv_len++;
    uint32_t out = 0;
    const char *p = current_process->env;
    while (*p) {
        const char *entry = p;
        while (*p)
            p++;
        p++;
        uint32_t elen = (uint32_t)(p - entry - 1);
        int match = (elen > klen);
        if (match) {
            for (uint32_t i = 0; i < klen; i++)
                if (entry[i] != kv[i]) {
                    match = 0;
                    break;
                }
            if (match)
                match = (entry[klen] == '=');
        }
        if (!match) {
            if (out + elen + 1 >= 256)
                return -1;
            memcpy(tmp + out, entry, elen);
            out += elen;
            tmp[out++] = 0;
        }
    }
    if (out + kv_len + 2 > 256)
        return -1;
    memcpy(tmp + out, kv, kv_len);
    out += kv_len;
    tmp[out++] = 0;
    tmp[out] = 0;
    memcpy(current_process->env, tmp, out + 1);
    return 0;
}
int sys_getenv(const char *ukey, char *out, uint32_t maxlen) {
    char key[64];
    if (maxlen == 0)
        return -1;
    if (user_str_copy(key, ukey, sizeof(key), 0) < 0)
        return -1;
    if (!user_output_ok(out, maxlen))
        return -1;
    uint32_t klen = 0;
    while (key[klen])
        klen++;
    const char *p = current_process->env;
    while (*p) {
        const char *next = p;
        while (*next)
            next++;
        next++;
        int match = 1;
        for (uint32_t i = 0; i < klen; i++)
            if (p[i] != key[i]) {
                match = 0;
                break;
            }
        if (match && p[klen] == '=') {
            const char *val = p + klen + 1;
            strncpy(out, val, maxlen - 1);
            out[maxlen - 1] = 0;
            return 0;
        }
        p = next;
    }
    if (maxlen > 0)
        out[0] = 0;
    return -1;
}
int sys_signal_send(int pid, int signum) {
    /* No userspace handler ABI exists yet. Never claim an ignored signal worked. */
    if (signum != 9)
        return -1;
    return sys_kill(pid);
}
static int blk_allowed(void) {
    int pid = current_process->pid;
    return pid <= 1 || pid == storage_server_pid;
}
long k_syscall_dispatch_aarch64(unsigned long number, uintptr_t arg0, uintptr_t arg1,
                                uintptr_t arg2) {
    switch (number) {
    case QK_SYS_EXIT:
        return sys_exit(arg0);
    case QK_SYS_UPTIME:
        return sys_uptime();
    case QK_SYS_SLEEP:
        if (arg0 > UINT32_MAX)
            return -1;
        return sys_sleep(arg0);
    case QK_SYS_SPAWN:
        if (arg1 > UINT32_MAX || arg2 > UINT32_MAX)
            return -1;
        return sys_spawn((void *)arg0, arg1, arg2);
    case QK_SYS_MAP_FRAMEBUFFER:
        return sys_map_fb((fb_info_t *)arg0);
    case QK_SYS_DISPLAY_INFO:
        return sys_display_info((fb_info_t *)arg0);
    case QK_SYS_IPC_RECV_NB:
        return sys_ipc_recv_nb((message_t *)arg0);
    case QK_SYS_IPC_SEND:
        return sys_ipc_send(arg0, (message_t *)arg1);
    case QK_SYS_IPC_RECV:
        return sys_ipc_recv((message_t *)arg0);
    case QK_SYS_IPC_SEND_RECV:
        return sys_ipc_send_recv(arg0, (message_t *)arg1, (message_t *)arg2, 0);
    case QK_SYS_IPC_SEND_RECV_TYPE: {
        message_t *reply = (message_t *)arg2;
        if (!user_input_ok(reply, sizeof(*reply)) || !user_output_ok(reply, sizeof(*reply)) ||
            reply->type <= 0)
            return -1;
        return sys_ipc_send_recv(arg0, (message_t *)arg1, reply, reply->type);
    }
    case QK_SYS_INPUT_READ: {
        uintptr_t address = arg0;
        uintptr_t capacity = arg1;
        if (current_process->pid != input_server_pid || !capacity || capacity > INPUT_READ_MAX ||
            !user_output_ok((void *)address, capacity * sizeof(input_event_t))) {
            return -1;
        }
        input_event_t events[INPUT_READ_MAX];
        uint32_t count = virtio_input_read(events, capacity);
        memcpy((void *)(uintptr_t)address, events, count * sizeof(input_event_t));
        return count;
    }
    case QK_SYS_KILL:
        return sys_kill(arg0);
    case QK_SYS_SBRK:
        if (arg0 > UINT32_MAX)
            return -1;
        return sys_sbrk(arg0);
    case QK_SYS_GET_TIME:
        return sys_get_time((Time *)arg0);
    case QK_SYS_GET_STATS:
        return sys_get_stats((uint32_t *)arg0, (uint32_t *)arg1, (uint32_t *)arg2);
    case QK_SYS_GET_PROCS:
        return sys_get_procs((process_info_t *)arg0, arg1);
    case QK_SYS_SET_PROC_NAME:
        return sys_set_proc_name(arg0, (const char *)arg1);
    case QK_SYS_POWER_ACTION:
        return sys_power_action(arg0);
    case QK_SYS_GET_SERVER_PID:
        return sys_get_server_pid(arg0);
    case QK_SYS_YIELD:
        k_scheduler_yield();
        return 0;
    case QK_SYS_GETPID:
        return current_process->pid;
    case QK_SYS_VIRT_TO_PHYS_LIST:
        if (arg0 > UINT32_MAX || arg1 > UINT32_MAX)
            return -1;
        return sys_virt_to_phys_list(arg0, arg1, (uint32_t *)arg2);
    case QK_SYS_MAP_PHYS_LIST:
        if (arg1 > UINT32_MAX)
            return 0;
        return sys_map_phys_list((uint32_t *)arg0, arg1);
    case QK_SYS_MAP_SHARED_BUFFER:
        if (arg1 > UINT32_MAX || arg2 > UINT32_MAX)
            return 0;
        return sys_map_shared_buffer((int)arg0, (uint32_t)arg1, (uint32_t)arg2);
    case QK_SYS_GRANT_SHARED_BUFFER: {
        const shared_buffer_grant_t *request = (const shared_buffer_grant_t *)arg0;
        if (!user_input_ok(request, sizeof(*request)))
            return -1;
        shared_buffer_grant_t grant;
        memcpy(&grant, request, sizeof(grant));
        return sys_grant_shared_buffer(grant.dest_pid, grant.src_virt, grant.size, grant.buffer_id);
    }
    case QK_SYS_RETIRE_SHARED_BUFFER:
        if (arg0 > UINT32_MAX)
            return -1;
        return sys_retire_shared_buffer((uint32_t)arg0);
    case QK_SYS_SHARED_BUFFER_INSTALLED:
        if (current_process->pid != display_server_pid || arg1 > UINT32_MAX ||
            arg2 > UINT32_MAX)
            return -1;
        return k_shared_buffer_installed(current_process, (int)arg0, (uint32_t)arg1, (uint32_t)arg2);
    case QK_SYS_WAITPID:
        return sys_waitpid((int)arg0);
    case QK_SYS_PIPE_CREATE:
        return sys_pipe_create((const char *)arg0);
    case QK_SYS_PIPE_CLOSE:
        return sys_pipe_close((int)arg0);
    case QK_SYS_SET_ALARM:
        if (arg0 > UINT32_MAX)
            return -1;
        return sys_set_alarm(arg0);
    case QK_SYS_SETENV:
        return sys_setenv((const char *)arg0);
    case QK_SYS_GETENV:
        if (arg2 > UINT32_MAX)
            return -1;
        return sys_getenv((const char *)arg0, (char *)arg1, arg2);
    case QK_SYS_SIGNAL_SEND:
        return sys_signal_send((int)arg0, (int)arg1);
    case QK_SYS_GPU_FLUSH:
        return current_process->pid == display_server_pid ? virtio_gpu_flush() : -1;
    case QK_SYS_READ:
        if (arg2 > UINT32_MAX)
            return -1;
        if ((int)arg0 >= SOCKET_FD_BASE) {
            if (arg2 > 65535)
                return -22;
            if (!user_output_ok((void *)arg1, arg2))
                return -14;
            return tcp_socket_recv((int)arg0, (void *)arg1, arg2);
        }
        return sys_tty_read((int)arg0, (void *)arg1, arg2);
    case QK_SYS_WRITE:
        if (arg2 > UINT32_MAX)
            return -1;
        if ((int)arg0 >= SOCKET_FD_BASE) {
            if (arg2 > 65535 || !user_input_ok((const void *)arg1, arg2))
                return -1;
            return tcp_socket_send((int)arg0, (const void *)arg1, arg2);
        }
        return sys_tty_write((int)arg0, (const void *)arg1, arg2);
    case QK_SYS_TTY_INPUT:
        return sys_tty_input((int)arg0);
    case QK_SYS_FD_SET:
        return sys_fd_set((int)arg0, (int)(arg1 & 0xff), (int)arg2, (int)((arg1 >> 8) & 0xff));
    case QK_SYS_DISK_COUNT: {
        return virtio_blk_get_disk_count();
    }
    case QK_SYS_DISK_INFO: {
        int disk_idx = (int)arg0;
        disk_info_t *info = (disk_info_t *)arg1;
        if (!info || !user_output_ok(info, sizeof(disk_info_t))) {
            return -1;
        }
        disk_info_t tmp;
        int r = virtio_blk_get_disk_info(disk_idx, &tmp);
        if (r == 0)
            memcpy(info, &tmp, sizeof(disk_info_t));
        return r;
    }
    case QK_SYS_DISK_READ: {
        int disk_idx = (int)arg0;
        blk_io_req_t *req = (blk_io_req_t *)arg1;
        if (!blk_allowed() || !req || !user_input_ok(req, sizeof(blk_io_req_t))) {
            return -1;
        }
        blk_io_req_t r;
        memcpy(&r, req, sizeof(r));
        void *buf = r.buf;
        if (!buf || r.count == 0 || r.count > 128 || !user_output_ok(buf, r.count * 512)) {
            return -1;
        }
        static uint8_t blk_bounce_dr[512 * 8] __attribute__((aligned(64)));
        uint32_t done = 0;
        int ok = 1;
        while (done < r.count && ok) {
            uint32_t chunk = r.count - done;
            if (chunk > 8)
                chunk = 8;
            if (virtio_blk_transfer_disk(disk_idx, (uint64_t)r.sector + done, chunk, blk_bounce_dr,
                                         0) != 0)
                ok = 0;
            else {
                memcpy((uint8_t *)buf + done * 512, blk_bounce_dr, chunk * 512);
                done += chunk;
            }
        }
        return ok ? 0 : -1;
    }
    case QK_SYS_DISK_WRITE: {
        int disk_idx = (int)arg0;
        blk_io_req_t *req = (blk_io_req_t *)arg1;
        if (!blk_allowed() || !req || !user_input_ok(req, sizeof(blk_io_req_t))) {
            return -1;
        }
        blk_io_req_t r;
        memcpy(&r, req, sizeof(r));
        const void *buf = r.buf;
        if (!buf || r.count == 0 || r.count > 128 || !user_input_ok(buf, r.count * 512)) {
            return -1;
        }
        static uint8_t blk_bounce_dw[512 * 8] __attribute__((aligned(64)));
        uint32_t done = 0;
        int ok = 1;
        while (done < r.count && ok) {
            uint32_t chunk = r.count - done;
            if (chunk > 8)
                chunk = 8;
            memcpy(blk_bounce_dw, (const uint8_t *)buf + done * 512, chunk * 512);
            if (virtio_blk_transfer_disk(disk_idx, (uint64_t)r.sector + done, chunk, blk_bounce_dw,
                                         1) != 0)
                ok = 0;
            else
                done += chunk;
        }
        return ok ? 0 : -1;
    }
    case QK_SYS_NET_CONFIGURE: {
        qk_net_config_t *out = (qk_net_config_t *)arg0;
        qk_net_config_t config;
        if (!user_output_ok(out, sizeof(config))) return -14;
        if (lwip_port_configure(&config) != 0) return -1;
        if (!user_output_ok(out, sizeof(config))) return -14;
        memcpy(out, &config, sizeof(config));
        return 0;
    }
    case QK_SYS_NET_PING: {
        const uint8_t *dest = (const uint8_t *)arg0;
        qk_ping_reply_t *out = (qk_ping_reply_t *)arg2;
        uint8_t address[4];
        qk_ping_reply_t reply;
        if (!user_input_ok(dest, sizeof(address)) || !user_output_ok(out, sizeof(reply)))
            return -14;
        memcpy(address, dest, sizeof(address));
        int rc = lwip_port_ping(address, (uint16_t)arg1, &reply);
        if (rc != 0) return rc;
        if (!user_output_ok(out, sizeof(reply))) return -14;
        memcpy(out, &reply, sizeof(reply));
        return 0;
    }
    case QK_SYS_NET_STATUS: {
        uint8_t *mac = (uint8_t *)arg0;
        uint8_t local_mac[6];
        if (!mac || !user_output_ok(mac, sizeof(local_mac)))
            return -1;
        int net_status = virtio_net_get_mac(local_mac);
        if (net_status != 0)
            return net_status;
        memcpy(mac, local_mac, sizeof(local_mac));
        return 0;
    }
    case QK_SYS_NET_SEND: {
        const void *frame = (const void *)arg0;
        uintptr_t length = arg1;
        static uint8_t net_tx_frame[1514];
        if (!frame || length > sizeof(net_tx_frame) || length < 14 ||
            !user_input_ok(frame, length)) {
            return -1;
        }
        uint64_t irq_state = arm_irq_save();
        if (lwip_port_is_active() || net_raw_claim() != 0) {
            arm_irq_restore(irq_state);
            return -1;
        }
        memcpy(net_tx_frame, frame, length);
        int rc = virtio_net_send(net_tx_frame, length);
        arm_irq_restore(irq_state);
        return rc;
    }
    case QK_SYS_NET_RECEIVE: {
        void *frame = (void *)arg0;
        uintptr_t capacity = arg1;
        static uint8_t net_rx_frame[1514];
        if (!frame || capacity == 0 || capacity > sizeof(net_rx_frame) ||
            !user_output_ok(frame, capacity)) {
            return -1;
        }
        uint64_t irq_state = arm_irq_save();
        if (lwip_port_is_active()) {
            lwip_port_poll();
            arm_irq_restore(irq_state);
            return 0;
        }
        if (net_raw_claim() != 0) {
            arm_irq_restore(irq_state);
            return -1;
        }
        int received = virtio_net_receive(net_rx_frame, capacity);
        if (received > 0)
            memcpy(frame, net_rx_frame, (uint32_t)received);
        arm_irq_restore(irq_state);
        return received;
    }
    case QK_SYS_GET_MONOTONIC_US: {
        uint64_t *out = (uint64_t *)arg0;
        if (!out || !user_output_ok(out, sizeof(*out)))
            return -1;
        uint64_t us = arm_monotonic_us();
        if (!us) return -1;
        memcpy(out, &us, sizeof(us));
        return 0;
    }
    case QK_SYS_NET_ACTIVATE: {
        uint64_t irq_state = arm_irq_save();
        int rc = lwip_port_activate();
        arm_irq_restore(irq_state);
        return rc;
    }
    case QK_SYS_NET_POLL: {
        uint64_t irq_state = arm_irq_save();
        lwip_port_poll();
        arm_irq_restore(irq_state);
        return 0;
    }
    case QK_SYS_SOCKET_CREATE:
        return tcp_socket_create((int)arg0, (int)arg1, (int)arg2);
    case QK_SYS_SOCKET_CONNECT: {
        const uint8_t *sa = (const uint8_t *)arg1;
        uintptr_t length = arg2;
        if (!sa || length < 8 || length > 32 || !user_input_ok(sa, length) ||
            sa[0] != SODIUM_AF_INET || sa[1] != 0) {
            return -1;
        }
        uint8_t address[4];
        memcpy(address, sa + 4, sizeof(address));
        uint16_t port = (uint16_t)(((uint16_t)sa[2] << 8) | sa[3]);
        return tcp_socket_connect((int)arg0, address, port);
    }
    case QK_SYS_SOCKET_SEND: {
        const void *buf = (const void *)arg1;
        uintptr_t length = arg2;
        if (!buf || length == 0 || length > 65535 || !user_input_ok(buf, length))
            return -1;
        return tcp_socket_send((int)arg0, buf, length);
    }
    case QK_SYS_SOCKET_RECV: {
        void *buf = (void *)arg1;
        uintptr_t capacity = arg2;
        if (capacity > UINT32_MAX)
            return -1;
        if (capacity == 0)
            return 0;
        /* TCP pbuf lengths are 16-bit; larger POSIX recv buffers are valid,
         * but this socket can return at most one 65535-byte window per call. */
        uint32_t recv_capacity = capacity > 65535U ? 65535U : capacity;
        if (!buf || !user_output_ok(buf, recv_capacity)) {
            return -14; /* EFAULT */
        }
        return tcp_socket_recv((int)arg0, buf, recv_capacity);
    }
    case QK_SYS_SOCKET_CLOSE:
        return tcp_socket_close((int)arg0);
    case QK_SYS_NET_RESOLVE: {
        const char *user_name = (const char *)arg0;
        uint8_t *user_ip = (uint8_t *)arg1;
        char name[256];
        uint8_t address[4];
        if (!user_ip || !user_output_ok(user_ip, sizeof(address)) ||
            user_str_copy(name, user_name, sizeof(name), 0) < 0) {
            return -1;
        }
        int rc = lwip_port_resolve(name, address);
        if (rc == 0) {
            if (!user_output_ok(user_ip, sizeof(address)))
                return -14;
            memcpy(user_ip, address, sizeof(address));
        }
        return rc;
    }
    case QK_SYS_NET_SET_DNS: {
        const uint8_t (*servers)[4] = (const uint8_t (*)[4])arg0;
        uintptr_t count = arg1;
        if (!servers || count == 0 || count > 2 ||
            !user_input_ok(servers, count * 4)) {
            return -1;
        }
        uint8_t copy[2][4];
        memcpy(copy, servers, count * 4);
        return lwip_port_set_dns(copy, count);
    }
    case QK_SYS_NET_RAW_RELEASE:
        net_raw_release();
        return 0;
    case QK_SYS_SOCKET_FCNTL:
        return tcp_socket_fcntl((int)arg0, (int)arg1, (int)arg2);
    case QK_SYS_SOCKET_POLL: {
        struct pollfd *user_fds = (struct pollfd *)arg0;
        uintptr_t count = arg1;
        int timeout = (int)arg2;
        struct pollfd local[16];
        if (count > 16 || timeout < -1 ||
            (count && (!user_input_ok(user_fds, count * sizeof(*user_fds)) ||
                       !user_output_ok(user_fds, count * sizeof(*user_fds))))) {
            return -1;
        }
        if (count) memcpy(local, user_fds, count * sizeof(*local));
        uint64_t start = get_uptime_ms();
        int ready_count;
        do {
            ready_count = 0;
            for (uint32_t i = 0; i < count; ++i) {
                int revents = 0;
                if (local[i].fd >= SOCKET_FD_BASE)
                    tcp_socket_poll(local[i].fd, local[i].events, &revents);
                else
                    revents = POLLNVAL;
                local[i].revents = (short)revents;
                if (revents) ++ready_count;
            }
            if (ready_count || timeout == 0 ||
                (timeout > 0 && get_uptime_ms() - start >= (uint32_t)timeout)) break;
            block_current_process(1);
        } while (1);
        if (count) {
            if (!user_output_ok(user_fds, count * sizeof(*local)))
                return -14;
            memcpy(user_fds, local, count * sizeof(*local));
        }
        return ready_count;
    }
    case QK_SYS_SOCKET_ERROR: {
        int *out = (int *)arg1;
        if (!out || !user_output_ok(out, sizeof(*out)))
            return -1;
        int error = tcp_socket_error((int)arg0);
        memcpy(out, &error, sizeof(error));
        return 0;
    }
    case QK_SYS_SOCKET_SETSOCKOPT: {
        int level = (int)((arg1 >> 16) & 0xffff);
        int option = (int)(arg1 & 0xffff);
        uint64_t irq_state = arm_irq_save();
        int rc = tcp_socket_setsockopt((int)arg0, level, option, (int)arg2);
        arm_irq_restore(irq_state);
        return rc;
    }
    case QK_SYS_SOCKET_SHUTDOWN:
        return tcp_socket_shutdown((int)arg0, (int)arg1);
    default:
        return -1;
    }
}
