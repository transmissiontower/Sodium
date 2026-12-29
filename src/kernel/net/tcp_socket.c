#include "kernel/net/tcp_socket.h"
#include "kernel/net/lwip_port.h"
#include "kernel/core/process.h"
#include "kernel/mm/memory.h"
#include "kernel/core/tick.h"
#include "arch/aarch64/platform.h"
#include "lwip/tcp.h"
#include "lwip/pbuf.h"
#include "lwip/ip4_addr.h"
#include "lwip/ip.h"
#include "string.h"

#define SOCKET_COUNT 8
#define CONNECT_TIMEOUT_MS 15000
#define RECEIVE_TIMEOUT_MS 60000
#define SEND_TIMEOUT_MS 10000
#define TCP_WRITE_CHUNK 1024

typedef enum {
    SOCK_FREE,
    SOCK_CREATED,
    SOCK_CONNECTING,
    SOCK_ESTABLISHED,
    SOCK_PEER_CLOSED,
    SOCK_FAILED
} socket_state_t;

typedef struct {
    int owner_pid;
    int fd;
    uint32_t generation;
    socket_state_t state;
    struct tcp_pcb *pcb;
    struct pbuf *rx;
    uint32_t rx_bytes;
    err_t error;
    uint8_t nonblocking;
    uint8_t rx_shutdown;
    uint8_t tx_shutdown;
    uint8_t close_on_exec;
    uint32_t send_timeout_ms;
    uint32_t recv_timeout_ms;
} tcp_socket_t;

static tcp_socket_t sockets[SOCKET_COUNT];
static uint32_t socket_generations[SOCKET_COUNT];
static uint8_t copy_buffer[TCP_WRITE_CHUNK];
static uint8_t socket_arg_id = LWIP_TCP_PCB_NUM_EXT_ARG_ID_INVALID;

static int socket_error_number(err_t error) {
    switch (error) {
    case ERR_RST: return 104; /* ECONNRESET */
    case ERR_RTE: return 101; /* ENETUNREACH */
    case ERR_TIMEOUT: return 110; /* ETIMEDOUT */
    case ERR_MEM: return 12; /* ENOMEM */
    case ERR_ABRT: return 103; /* ECONNABORTED */
    case ERR_CONN: return 107; /* ENOTCONN */
    default: return 111; /* ECONNREFUSED */
    }
}

static int socket_error_result(const tcp_socket_t *s) {
    return -(s->error == ERR_OK ? 107 : socket_error_number(s->error));
}

static tcp_socket_t *socket_from_fd(int fd) {
    if (fd < SOCKET_FD_BASE || fd >= SOCKET_FD_BASE + SOCKET_COUNT || !current_process)
        return 0;
    tcp_socket_t *s = &sockets[fd - SOCKET_FD_BASE];
    if (s->state == SOCK_FREE || s->owner_pid != current_process->pid) return 0;
    return s;
}

static err_t on_connected(void *arg, struct tcp_pcb *pcb, err_t err) {
    tcp_socket_t *s = (tcp_socket_t *)arg;
    (void)pcb;
    if (!s || s->state != SOCK_CONNECTING) return ERR_VAL;
    if (err == ERR_OK) s->state = SOCK_ESTABLISHED;
    else { s->state = SOCK_FAILED; s->error = err; }
    return ERR_OK;
}

static err_t on_received(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    tcp_socket_t *s = (tcp_socket_t *)arg;
    if (!s) { if (p) pbuf_free(p); return ERR_ARG; }
    if (err != ERR_OK) { s->state = SOCK_FAILED; s->error = err; if (p) pbuf_free(p); return err; }
    if (!p) {
        if (s->state == SOCK_ESTABLISHED) s->state = SOCK_PEER_CLOSED;
        return ERR_OK;
    }
    if (s->rx_shutdown) {
        tcp_recved(pcb, p->tot_len);
        pbuf_free(p);
        return ERR_OK;
    }
    if (s->rx_bytes + p->tot_len > TCP_WND) return ERR_MEM;
    uint16_t received = p->tot_len;
    if (!s->rx) s->rx = p;
    else pbuf_cat(s->rx, p);
    s->rx_bytes += received;
    (void)pcb;
    return ERR_OK;
}

static void on_error(void *arg, err_t err) {
    tcp_socket_t *s = (tcp_socket_t *)arg;
    if (!s) return;
    s->pcb = 0;
    if (err == ERR_CLSD && s->state == SOCK_PEER_CLOSED) return;
    s->state = SOCK_FAILED;
    s->error = err;
}

/* TIME_WAIT can expire after SHUT_WR without calling the error callback. */
static void on_pcb_destroyed(uint8_t id, void *arg) {
    (void)id;
    tcp_socket_t *s = arg;
    if (s) s->pcb = NULL;
}

static void attach_socket(tcp_socket_t *s, struct tcp_pcb *pcb) {
    static const struct tcp_ext_arg_callbacks callbacks = { .destroy = on_pcb_destroyed };
    if (socket_arg_id == LWIP_TCP_PCB_NUM_EXT_ARG_ID_INVALID)
        socket_arg_id = tcp_ext_arg_alloc_id();
    s->pcb = pcb;
    tcp_ext_arg_set_callbacks(pcb, socket_arg_id, &callbacks);
    tcp_ext_arg_set(pcb, socket_arg_id, s);
    tcp_arg(pcb, s);
    tcp_recv(pcb, on_received);
    tcp_err(pcb, on_error);
}

/* Successful close can either free the PCB now or leave it closing after
 * the socket slot has been reused. Neither case may retain a socket link. */
static err_t close_pcb(tcp_socket_t *s) {
    struct tcp_pcb *pcb = s->pcb;
    tcp_ext_arg_set(pcb, socket_arg_id, NULL);
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_err(pcb, NULL);
    s->pcb = NULL;
    err_t err = tcp_close(pcb);
    if (err != ERR_OK) attach_socket(s, pcb);
    return err;
}

static tcp_socket_t *find_slot(void) {
    for (int i = 0; i < SOCKET_COUNT; ++i)
        if (sockets[i].state == SOCK_FREE) return &sockets[i];
    return 0;
}

int tcp_socket_create(int domain, int type, int protocol) {
    int nonblocking = (type & SODIUM_SOCK_NONBLOCK) != 0;
    int close_on_exec = (type & SODIUM_SOCK_CLOEXEC) != 0;
    type &= ~(SODIUM_SOCK_NONBLOCK | SODIUM_SOCK_CLOEXEC);
    if (domain != SODIUM_AF_INET || type != SODIUM_SOCK_STREAM ||
        (protocol != 0 && protocol != IP_PROTO_TCP) || !current_process)
        return -1;
    uint64_t flags = arm_irq_save();
    tcp_socket_t *s = find_slot();
    if (!s) { arm_irq_restore(flags); return -1; }
    if (lwip_port_activate() != 0) { arm_irq_restore(flags); return -1; }
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!pcb) { arm_irq_restore(flags); return -1; }
    memset(s, 0, sizeof(*s));
    uint32_t slot = (uint32_t)(s - sockets);
    if (++socket_generations[slot] == 0) ++socket_generations[slot];
    s->owner_pid = current_process->pid;
    s->fd = SOCKET_FD_BASE + (int)slot;
    s->generation = socket_generations[slot];
    s->state = SOCK_CREATED;
    s->nonblocking = (uint8_t)nonblocking;
    s->close_on_exec = (uint8_t)close_on_exec;
    attach_socket(s, pcb);
    arm_irq_restore(flags);
    return s->fd;
}

int tcp_socket_connect(int fd, const uint8_t address[4], uint16_t port) {
    if (lwip_port_ensure_configured(10000) != 0) return -1;
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s || !address || !port || s->state != SOCK_CREATED || !s->pcb) return -1;
    int owner = s->owner_pid;
    uint32_t generation = s->generation;
    ip4_addr_t remote;
    IP4_ADDR(&remote, address[0], address[1], address[2], address[3]);
    uint64_t flags = arm_irq_save();
    s->state = SOCK_CONNECTING;
    err_t connect_error = tcp_connect(s->pcb, &remote, port, on_connected);
    if (connect_error != ERR_OK) {
        s->state = SOCK_CREATED;
        arm_irq_restore(flags);
        return -1;
    }
    arm_irq_restore(flags);
    if (s->nonblocking) return SODIUM_TCP_EINPROGRESS;
    uint64_t deadline = get_uptime_ms() + CONNECT_TIMEOUT_MS;
    while (s->state == SOCK_CONNECTING && get_uptime_ms() < deadline) {
        flags = arm_irq_save();
        lwip_port_poll();
        arm_irq_restore(flags);
        if (s->state == SOCK_CONNECTING) block_current_process(1);
        if (s->state == SOCK_FREE || s->owner_pid != owner || s->generation != generation)
            return -1;
    }
    if (s->state == SOCK_ESTABLISHED) return 0;
    flags = arm_irq_save();
    if (s->pcb) { tcp_abort(s->pcb); s->pcb = 0; }
    s->state = SOCK_FAILED;
    arm_irq_restore(flags);
    return -1;
}

int tcp_socket_send(int fd, const void *buffer, uint32_t length) {
    tcp_socket_t *s = socket_from_fd(fd);
    if (!length) return s ? 0 : -1;
    if (!s || (!buffer && length) || (s->state != SOCK_ESTABLISHED && s->state != SOCK_PEER_CLOSED) || !s->pcb || s->tx_shutdown)
        return -1;
    int owner = s->owner_pid;
    uint32_t generation = s->generation;
    uint32_t sent = 0;
    uint64_t start = get_uptime_ms();
    while (sent < length && (!s->send_timeout_ms ||
           get_uptime_ms() - start < s->send_timeout_ms)) {
        uint32_t chunk = length - sent;
        if (chunk > sizeof(copy_buffer)) chunk = sizeof(copy_buffer);
        /* A shared mapping may have been revoked while this process slept. */
        const uint8_t *src = (const uint8_t *)buffer + sent;
        if (!mm_user_range_ok((uint32_t)(uintptr_t)src, chunk))
            return sent ? (int)sent : -14;
        memcpy(copy_buffer, src, chunk);
        uint64_t flags = arm_irq_save();
        if (!s->pcb || (s->state != SOCK_ESTABLISHED && s->state != SOCK_PEER_CLOSED)) {
            arm_irq_restore(flags);
            return sent ? (int)sent : SODIUM_TCP_ENOTCONN;
        }
        u16_t available = tcp_sndbuf(s->pcb);
        if (chunk > available) chunk = available;
        err_t err = chunk ? tcp_write(s->pcb, copy_buffer, (u16_t)chunk, TCP_WRITE_FLAG_COPY) : ERR_MEM;
        if (err == ERR_OK) tcp_output(s->pcb);
        arm_irq_restore(flags);
        if (err == ERR_OK) sent += chunk;
        else {
            if (sent) return (int)sent;
            if (s->nonblocking) return SODIUM_TCP_EAGAIN;
            flags = arm_irq_save();
            lwip_port_poll();
            arm_irq_restore(flags);
            block_current_process(1);
            if (s->state == SOCK_FREE || s->owner_pid != owner || s->generation != generation)
                return -1;
        }
    }
    if (sent) return (int)sent;
    return s->send_timeout_ms && get_uptime_ms() - start >= s->send_timeout_ms ? SODIUM_TCP_EAGAIN : -1;
}

int tcp_socket_recv(int fd, void *buffer, uint32_t capacity) {
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s) return -9; /* EBADF */
    if (!capacity) return 0;
    if (!buffer) return -14; /* EFAULT */
    if (s->rx_shutdown) return 0;
    int owner = s->owner_pid;
    uint32_t generation = s->generation;
    uint64_t start = get_uptime_ms();
    while (!s->rx && s->state == SOCK_ESTABLISHED && (!s->recv_timeout_ms ||
           get_uptime_ms() - start < s->recv_timeout_ms)) {
        if (s->nonblocking) return SODIUM_TCP_EAGAIN;
        uint64_t flags = arm_irq_save();
        lwip_port_poll();
        arm_irq_restore(flags);
        if (!s->rx && s->state == SOCK_ESTABLISHED) block_current_process(1);
        if (s->state == SOCK_FREE || s->owner_pid != owner || s->generation != generation)
            return -1;
    }
    if (!s->rx) {
        if (s->state == SOCK_PEER_CLOSED) return 0;
        if (s->state == SOCK_FAILED) return socket_error_result(s);
        return s->recv_timeout_ms && get_uptime_ms() - start >= s->recv_timeout_ms
            ? SODIUM_TCP_EAGAIN : SODIUM_TCP_ENOTCONN;
    }
    uint32_t count = s->rx_bytes < capacity ? s->rx_bytes : capacity;
    uint16_t n = (uint16_t)count;
    if (!mm_user_writable_range((uint32_t)(uintptr_t)buffer, n)) return -14;
    if (pbuf_copy_partial(s->rx, buffer, n, 0) != n) return -1;
    s->rx = pbuf_free_header(s->rx, n);
    s->rx_bytes -= n;
    if (s->pcb) {
        uint64_t flags = arm_irq_save();
        tcp_recved(s->pcb, n);
        arm_irq_restore(flags);
    }
    return (int)n;
}

int tcp_socket_shutdown(int fd, int how) {
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s || (how != 0 && how != 1 && how != 2) || !s->pcb ||
        (s->state != SOCK_ESTABLISHED && s->state != SOCK_PEER_CLOSED)) return -1;
    int shut_rx = (how == 0 || how == 2) && !s->rx_shutdown;
    int shut_tx = (how == 1 || how == 2) && !s->tx_shutdown;
    if (!shut_rx && !shut_tx) return 0;
    uint64_t flags = arm_irq_save();
    int both = (shut_rx || s->rx_shutdown) && (shut_tx || s->tx_shutdown);
    err_t err = both ? close_pcb(s) : tcp_shutdown(s->pcb, shut_rx, shut_tx);
    if (err == ERR_OK) {
        if (shut_rx) {
            s->rx_shutdown = 1;
            if (s->rx) { pbuf_free(s->rx); s->rx = 0; s->rx_bytes = 0; }
        }
        if (shut_tx) s->tx_shutdown = 1;
        if (both) s->state = SOCK_PEER_CLOSED;
    }
    arm_irq_restore(flags);
    return err == ERR_OK ? 0 : -1;
}

int tcp_socket_close(int fd) {
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s) return -1;
    uint64_t flags = arm_irq_save();
    if (s->pcb && close_pcb(s) != ERR_OK) {
        arm_irq_restore(flags);
        return -1;
    }
    if (s->rx) pbuf_free(s->rx);
    memset(s, 0, sizeof(*s));
    arm_irq_restore(flags);
    return 0;
}

void tcp_socket_close_owner(int pid) {
    uint64_t flags = arm_irq_save();
    for (int i = 0; i < SOCKET_COUNT; ++i) {
        tcp_socket_t *s = &sockets[i];
        if (s->state == SOCK_FREE || s->owner_pid != pid) continue;
        if (s->pcb) tcp_abort(s->pcb);
        if (s->rx) pbuf_free(s->rx);
        memset(s, 0, sizeof(*s));
    }
    arm_irq_restore(flags);
}

int tcp_socket_fcntl(int fd, int command, int flags) {
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s) return -1;
    if (command == 1) return s->close_on_exec ? 1 : 0; /* F_GETFD */
    if (command == 2) {
        if (flags & ~1) return -1;
        s->close_on_exec = (flags & 1) != 0;
        return 0;
    }
    if (command == 3) return s->nonblocking ? SODIUM_SOCK_NONBLOCK : 0; /* F_GETFL */
    if (command == 4) { /* F_SETFL */
        if (flags & ~SODIUM_SOCK_NONBLOCK) return -1;
        s->nonblocking = (flags & SODIUM_SOCK_NONBLOCK) != 0;
        return 0;
    }
    return -1;
}

int tcp_socket_poll(int fd, int events, int *revents) {
    if (!revents) return -1;
    *revents = 0;
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s) { *revents = SODIUM_POLLNVAL; return 1; }
    uint64_t flags = arm_irq_save();
    lwip_port_poll();
    if ((events & SODIUM_POLLIN) && !s->rx_shutdown && (s->rx || s->state == SOCK_PEER_CLOSED))
        *revents |= SODIUM_POLLIN;
    if ((events & SODIUM_POLLOUT) && !s->tx_shutdown && s->state != SOCK_CONNECTING &&
        s->state != SOCK_FAILED && s->state != SOCK_PEER_CLOSED)
        *revents |= SODIUM_POLLOUT;
    if (s->state == SOCK_FAILED) *revents |= SODIUM_POLLERR;
    if (s->state == SOCK_PEER_CLOSED) *revents |= SODIUM_POLLHUP;
    arm_irq_restore(flags);
    return *revents != 0;
}

int tcp_socket_error(int fd) {
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s) return 9; /* EBADF */
    int error = s->state == SOCK_FAILED ? socket_error_number(s->error) : 0;
    if (s->state == SOCK_FAILED)
        s->error = ERR_OK;
    return error;
}

int tcp_socket_setsockopt(int fd, int level, int option, int value) {
    tcp_socket_t *s = socket_from_fd(fd);
    if (!s || !s->pcb) return -1;
    if (level == 6 && option == 1) { /* IPPROTO_TCP / TCP_NODELAY */
        if (value) tcp_nagle_disable(s->pcb);
        else tcp_nagle_enable(s->pcb);
        return 0;
    }
    if (level == 6 && option == 4 && value > 0) {
        s->pcb->keep_idle = (uint32_t)value * 1000;
        return 0;
    }
    if (level == 6 && option == 5 && value > 0) {
        s->pcb->keep_intvl = (uint32_t)value * 1000;
        return 0;
    }
    if (level == 6 && option == 6 && value > 0 && value <= 255) {
        s->pcb->keep_cnt = (u8_t)value;
        return 0;
    }
    if (level == 1 && option == 9) { /* SOL_SOCKET / SO_KEEPALIVE */
        if (value) ip_set_option(s->pcb, SOF_KEEPALIVE);
        else ip_reset_option(s->pcb, SOF_KEEPALIVE);
        return 0;
    }
    if (level == 1 && option == 2) { /* SO_REUSEADDR */
        if (value) ip_set_option(s->pcb, SOF_REUSEADDR);
        else ip_reset_option(s->pcb, SOF_REUSEADDR);
        return 0;
    }
    if (level == 1 && option == 20 && value >= 0) { s->recv_timeout_ms = (uint32_t)value; return 0; }
    if (level == 1 && option == 21 && value >= 0) { s->send_timeout_ms = (uint32_t)value; return 0; }
    if (level == 1 && (option == 7 || option == 8 || option == 0x1022))
        return 0; /* Buffer sizing and SIGPIPE suppression do not affect wire behavior. */
    return -1;
}
