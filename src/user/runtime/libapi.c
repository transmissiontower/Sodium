#include "libapi.h"
#include <string.h>
#include <stdbool.h>
static inline long syscall(long number, long arg0, long arg1, long arg2) {
    register long x8 asm("x8") = number;
    register long x0 asm("x0") = arg0;
    register long x1 asm("x1") = arg1;
    register long x2 asm("x2") = arg2;
    asm volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory", "cc");
    return x0;
}

void qk_sys_exit(int code) {
    syscall(QK_SYS_EXIT, code, 0, 0);
    while (1)
        ;
}
uint64_t qk_get_uptime(void) {
    return syscall(QK_SYS_UPTIME, 0, 0, 0);
}
void qk_sleep(uint32_t ms) {
    syscall(QK_SYS_SLEEP, ms, 0, 0);
}
void qk_yield(void) {
    syscall(QK_SYS_YIELD, 0, 0, 0);
}
int qk_spawn(void *buffer, uint32_t size) {
    return syscall(QK_SYS_SPAWN, (long)buffer, (long)size, 0);
}
int qk_spawn_foreground(void *buffer, uint32_t size) {
    return syscall(QK_SYS_SPAWN, (long)buffer, (long)size, QK_SPAWN_FOREGROUND_TTY);
}
int qk_get_server_pid(qk_server_type_t type) {
    return syscall(QK_SYS_GET_SERVER_PID, (int)type, 0, 0);
}
int qk_map_framebuffer(fb_info_t *f) {
    return syscall(QK_SYS_MAP_FRAMEBUFFER, (long)f, 0, 0);
}
int qk_display_info(fb_info_t *f) {
    return syscall(QK_SYS_DISPLAY_INFO, (long)f, 0, 0);
}
int qk_win_create(int compositor, uint32_t width, uint32_t height, const char *title) {
    return qk_win_create_with_flags(compositor, width, height, title, 0);
}
int qk_win_create_with_flags(int display, uint32_t width, uint32_t height, const char *title,
                             uint32_t flags) {
    if (!title)
        return -1;
    message_t request = {.type = MSG_WIN_CREATE, .data1 = width, .data2 = height, .data3 = flags};
    message_t reply = {.type = MSG_WIN_CREATED};
    strncpy((char *)request.payload, title, sizeof(request.payload) - 1);
    if (qk_ipc_send_recv_type(display, &request, &reply) != 0 ||
        reply.type != MSG_WIN_CREATED || reply.data1 == 0)
        return -1;
    return (int)reply.data1;
}
int qk_gpu_flush(void) {
    return (int)syscall(QK_SYS_GPU_FLUSH, 0, 0, 0);
}
int qk_ipc_recv_nb(message_t *m) {
    return syscall(QK_SYS_IPC_RECV_NB, (long)m, 0, 0);
}
int qk_sys_ipc_send(int pid, message_t *m) {
    return syscall(QK_SYS_IPC_SEND, pid, (long)m, 0);
}
int qk_ipc_recv(message_t *m) {
    return syscall(QK_SYS_IPC_RECV, (long)m, 0, 0);
}
int qk_ipc_send_recv(int pid, message_t *msg, message_t *reply) {
    return syscall(QK_SYS_IPC_SEND_RECV, pid, (long)msg, (long)reply);
}
int qk_ipc_send_recv_type(int pid, message_t *msg, message_t *reply) {
    return syscall(QK_SYS_IPC_SEND_RECV_TYPE, pid, (long)msg, (long)reply);
}
int qk_sbrk(uint32_t size) {
    return syscall(QK_SYS_SBRK, (long)size, 0, 0);
}
void *qk_map_anon(uint32_t size) {
    return (void *)syscall(QK_SYS_MAP_ANON, size, 0, 0);
}
int qk_unmap_anon(void *address, uint32_t size) {
    return syscall(QK_SYS_UNMAP_ANON, (long)address, size, 0);
}
int qk_get_time(qk_time_t *t) {
    return syscall(QK_SYS_GET_TIME, (long)t, 0, 0);
}
int qk_get_stats(uint32_t *u, uint32_t *t, uint32_t *cpu) {
    return syscall(QK_SYS_GET_STATS, (long)u, (long)t, (long)cpu);
}
int qk_get_procs(process_info_t *out, int max) {
    return syscall(QK_SYS_GET_PROCS, (long)out, max, 0);
}
int qk_set_proc_name(int pid, const char *name) {
    return syscall(QK_SYS_SET_PROC_NAME, pid, (long)name, 0);
}
int qk_sys_kill(int pid) {
    return syscall(QK_SYS_KILL, pid, 0, 0);
}
int qk_input_read(input_event_t *events, uint32_t capacity) {
    return (int)syscall(QK_SYS_INPUT_READ, (long)events, capacity, 0);
}
int qk_disk_count(void) {
    return (int)syscall(QK_SYS_DISK_COUNT, 0, 0, 0);
}
int qk_disk_info(int disk_idx, disk_info_t *out) {
    return (int)syscall(QK_SYS_DISK_INFO, (long)disk_idx, (long)out, 0);
}
int qk_disk_read(int disk_idx, uint32_t sector, uint32_t count, void *buf) {
    blk_io_req_t req = {.sector = sector, .count = count, .buf = buf};
    return (int)syscall(QK_SYS_DISK_READ, (long)disk_idx, (long)&req, 0);
}
int qk_disk_write(int disk_idx, uint32_t sector, uint32_t count, const void *buf) {
    blk_io_req_t req = {.sector = sector, .count = count, .buf = (void *)buf};
    return (int)syscall(QK_SYS_DISK_WRITE, (long)disk_idx, (long)&req, 0);
}
int qk_virt_to_phys_list(uint32_t virt, uint32_t size, uint32_t *out) {
    return syscall(QK_SYS_VIRT_TO_PHYS_LIST, (long)virt, (long)size, (long)out);
}
uint32_t qk_map_phys_list(uint32_t *phys_pages, uint32_t count) {
    return (uint32_t)syscall(QK_SYS_MAP_PHYS_LIST, (long)phys_pages, (long)count, 0);
}
void *qk_map_shared_buffer(int src_pid, uint32_t src_virt, uint32_t size) {
    uint32_t mapped = (uint32_t)syscall(QK_SYS_MAP_SHARED_BUFFER, src_pid, (long)src_virt, (long)size);
    return mapped ? (void *)(uintptr_t)mapped : 0;
}
int qk_grant_shared_buffer(int dest_pid, uint32_t buffer_id, uint32_t src_virt, uint32_t size) {
    shared_buffer_grant_t grant = {dest_pid, buffer_id, src_virt, size};
    return (int)syscall(QK_SYS_GRANT_SHARED_BUFFER, (long)&grant, 0, 0);
}
int qk_retire_shared_buffer(uint32_t src_virt) {
    return (int)syscall(QK_SYS_RETIRE_SHARED_BUFFER, src_virt, 0, 0);
}
int qk_shared_buffer_installed(int dest_pid, uint32_t buffer_id, uint32_t src_virt) {
    return (int)syscall(QK_SYS_SHARED_BUFFER_INSTALLED, dest_pid, buffer_id, src_virt);
}
void *qk_win_map_buffer(int comp_pid, int win_id, int *w_out, int *h_out) {
    message_t msg, reply;
    memset(&msg, 0, sizeof(msg));
    msg.type = MSG_WIN_MAP_BUFFER;
    msg.data1 = (uint32_t)win_id;
    reply.type = MSG_WIN_BUFFER_INFO;
    if (qk_ipc_send_recv_type(comp_pid, &msg, &reply) != 0)
        return 0;
    if (reply.type != MSG_WIN_BUFFER_INFO || reply.data1 == 0)
        return 0;
    uint32_t src_virt = ((uint32_t *)reply.payload)[0];
    uint32_t size = reply.data1;
    void *mapped = qk_map_shared_buffer(comp_pid, src_virt, size);
    if (!mapped)
        return 0;
    if (w_out)
        *w_out = (long)reply.data2;
    if (h_out)
        *h_out = (long)reply.data3;
    return mapped;
}
void qk_win_dirty(int comp_pid) {
    message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MSG_WIN_DIRTY;
    qk_sys_ipc_send(comp_pid, &msg);
}
void qk_print_at(int x, int y, uint32_t color, const char *str) {
    message_t msg = {0};
    msg.type = 59;
    msg.data1 = x;
    msg.data2 = y;
    msg.data3 = color;
    strncpy((char *)msg.payload, str, 127);
    static int comp_pid_cache = -1;
    if (comp_pid_cache < 0)
        comp_pid_cache = qk_get_server_pid(QK_SERVER_COMPOSITOR);
    if (comp_pid_cache < 0)
        return;
    qk_sys_ipc_send(comp_pid_cache, &msg);
}
void qk_blit_pixels(int comp_pid, int x, int y, uint32_t *pixels, int count) {
    while (count > 0) {
        int batch = count > 128 ? 128 : count;
        message_t msg;
        msg.type = MSG_WIN_BLIT_PIXELS;
        msg.data1 = (uint32_t)x;
        msg.data2 = (uint32_t)y;
        msg.data3 = (uint32_t)batch;
        memcpy(msg.payload, pixels, (uint32_t)(batch * 4));
        qk_sys_ipc_send(comp_pid, &msg);
        x += batch;
        pixels += batch;
        count -= batch;
    }
}
void qk_compositor_suspend(int comp_pid) {
    message_t msg;
    msg.type = MSG_COMPOSITOR_SUSPEND;
    msg.data1 = msg.data2 = msg.data3 = 0;
    qk_sys_ipc_send(comp_pid, &msg);
}
void qk_compositor_resume(int comp_pid) {
    message_t msg;
    msg.type = MSG_COMPOSITOR_RESUME;
    msg.data1 = msg.data2 = msg.data3 = 0;
    qk_sys_ipc_send(comp_pid, &msg);
}
int qk_getpid(void) {
    return syscall(QK_SYS_GETPID, 0, 0, 0);
}
void qk_input_redirect(int target_pid) {
    int input_pid = qk_get_server_pid(QK_SERVER_INPUT);
    if (input_pid <= 0)
        return;
    message_t msg;
    msg.type = MSG_INPUT_REDIRECT;
    msg.data1 = (uint32_t)target_pid;
    msg.data2 = msg.data3 = 0;
    qk_sys_ipc_send(input_pid, &msg);
}
void qk_input_restore(void) {
    int input_pid = qk_get_server_pid(QK_SERVER_INPUT);
    if (input_pid <= 0)
        return;
    message_t msg;
    msg.type = MSG_INPUT_RESTORE;
    msg.data1 = msg.data2 = msg.data3 = 0;
    qk_sys_ipc_send(input_pid, &msg);
}

static const struct {
    uint16_t first;
    const char *base;
    const char *shift;
} us_key_rows[] = {
    {KEY_1, "1234567890-=", "!@#$%^&*()_+"},
    {KEY_Q, "qwertyuiop[]", "QWERTYUIOP{}"},
    {KEY_A, "asdfghjkl;'`", "ASDFGHJKL:\"~"},
    {KEY_BACKSLASH, "\\zxcvbnm,./", "|ZXCVBNM<>?"},
    {KEY_SPACE, " ", " "},
    {KEY_TAB, "\t", "\t"},
    {KEY_ENTER, "\n", "\n"},
    {KEY_BACKSPACE, "\b", "\b"},
};

char qk_key_to_char(uint32_t code, uint32_t modifiers) {
    if (modifiers & (KEY_MOD_CTRL | KEY_MOD_ALT))
        return 0;
    bool shift = (modifiers & KEY_MOD_SHIFT) != 0;
    if (code == KEY_KPENTER)
        return '\n';
    if (code == KEY_KPSLASH)
        return '/';
    for (unsigned i = 0; i < sizeof(us_key_rows) / sizeof(us_key_rows[0]); i++) {
        if (code < us_key_rows[i].first)
            continue;
        uint32_t column = code - us_key_rows[i].first;
        if (column >= strlen(us_key_rows[i].base))
            continue;
        char base = us_key_rows[i].base[column];
        bool caps = base >= 'a' && base <= 'z' && (modifiers & KEY_MOD_CAPS);
        return (shift != caps) ? us_key_rows[i].shift[column] : base;
    }
    return 0;
}

uint16_t qk_char_to_key(char c, uint32_t *modifiers) {
    *modifiers = 0;
    for (unsigned i = 0; i < sizeof(us_key_rows) / sizeof(us_key_rows[0]); i++) {
        for (unsigned column = 0; us_key_rows[i].base[column]; column++) {
            if (us_key_rows[i].base[column] == c)
                return us_key_rows[i].first + column;
            if (us_key_rows[i].shift[column] == c) {
                *modifiers = KEY_MOD_SHIFT;
                return us_key_rows[i].first + column;
            }
        }
    }
    return 0;
}

int qk_input_inject(const Event *event, uint32_t modifiers) {
    if (!event || (event->type != EVENT_KEY_PRESS && event->type != EVENT_KEY_RELEASE))
        return -1;
    int input_pid = qk_get_server_pid(QK_SERVER_INPUT);
    if (input_pid <= 0)
        return -1;
    message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MSG_INPUT_INJECT;
    msg.data1 = event->key;
    msg.data2 = modifiers;
    memcpy(msg.payload, event, sizeof(*event));
    return qk_sys_ipc_send(input_pid, &msg);
}
void qk_power_shutdown(void) {
    syscall(QK_SYS_POWER_ACTION, 0, 0, 0);
}
void qk_power_reboot(void) {
    syscall(QK_SYS_POWER_ACTION, 1, 0, 0);
}
int qk_waitpid(int pid) {
    return syscall(QK_SYS_WAITPID, pid, 0, 0);
}
int qk_reap_child_exit(const message_t *msg) {
    if (msg->sender_pid != 0 || msg->type != MSG_PROCESS_TERMINATED) return 0;
    qk_waitpid((int)msg->data1);
    return 1;
}
int qk_pipe_create(const char *name) {
    return syscall(QK_SYS_PIPE_CREATE, (long)name, 0, 0);
}
int qk_pipe_close(int pipe_id) {
    return syscall(QK_SYS_PIPE_CLOSE, pipe_id, 0, 0);
}
int qk_read(int fd, void *buf, uint32_t count) {
    return (int)syscall(QK_SYS_READ, fd, (long)buf, count);
}
int qk_write(int fd, const void *buf, uint32_t count) {
    return (int)syscall(QK_SYS_WRITE, fd, (long)buf, count);
}
int qk_read_status(int fd, void *buf, uint32_t count) {
    return (int)syscall(QK_SYS_READ_STATUS, fd, (long)buf, count);
}
int qk_write_status(int fd, const void *buf, uint32_t count) {
    return (int)syscall(QK_SYS_WRITE_STATUS, fd, (long)buf, count);
}
int qk_tty_input(uint8_t ch) {
    return (int)syscall(QK_SYS_TTY_INPUT, ch, 0, 0);
}
int qk_fd_kind(int fd) {
    return syscall(QK_SYS_FD_KIND, fd, 0, 0);
}
int qk_fd_close(int fd) {
    return syscall(QK_SYS_FD_CLOSE, fd, 0, 0);
}
int qk_fd_set(int pid, int fd, int object, int kind) {
    return (int)syscall(QK_SYS_FD_SET, pid, (fd & 0xff) | ((kind & 0xff) << 8), object);
}
int qk_set_alarm(uint32_t ms) {
    return syscall(QK_SYS_SET_ALARM, (long)ms, 0, 0);
}
int qk_setenv(const char *kv) {
    return syscall(QK_SYS_SETENV, (long)kv, 0, 0);
}
int qk_getenv(const char *key, char *out, uint32_t maxlen) {
    return syscall(QK_SYS_GETENV, (long)key, (long)out, (long)maxlen);
}
int qk_signal_send(int pid, int signum) {
    return syscall(QK_SYS_SIGNAL_SEND, pid, signum, 0);
}
