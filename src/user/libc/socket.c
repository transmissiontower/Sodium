#include "sys/socket.h"
#include "errno.h"
#include "fcntl.h"
#include "poll.h"
#include "sys/time.h"
#include "netinet/tcp.h"
#include "arpa/inet.h"
#include "netdb.h"
#include "sys/select.h"
#include "user/libc/libapi.h"
#include "user/clients/storage_client.h"
#include "unistd.h"
#include "stdlib.h"
#include "stdarg.h"
#include "string.h"

int errno;

#define RESOLV_CONF_PATH "/SYS/ETC/RESOLV.CFG"
#define RESOLV_MAX_SERVERS 2
static int resolv_conf_loaded;

static int parse_resolver_ipv4(const char **cursor, const char *end, uint8_t address[4]) {
    const char *p = *cursor;
    for (int part = 0; part < 4; ++part) {
        if (p >= end || *p < '0' || *p > '9') return -1;
        unsigned value = 0;
        do {
            value = value * 10 + (unsigned)(*p++ - '0');
            if (value > 255) return -1;
        } while (p < end && *p >= '0' && *p <= '9');
        address[part] = (uint8_t)value;
        if (part < 3) {
            if (p >= end || *p++ != '.') return -1;
        }
    }
    if (p < end && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '#')
        return -1;
    *cursor = p;
    return (address[0] | address[1] | address[2] | address[3]) ? 0 : -1;
}

static void load_resolver_config(void) {
    if (resolv_conf_loaded) return;
    resolv_conf_loaded = 1;
    int storage_pid = qk_get_server_pid(QK_SERVER_STORAGE);
    uint32_t size = 0;
    char *text = (char *)storage_read_file(storage_pid, RESOLV_CONF_PATH, &size);
    if (!text) return; /* DHCP-provided nameservers remain the fallback. */

    uint8_t servers[RESOLV_MAX_SERVERS][4];
    uint32_t count = 0;
    const char *p = text, *end = text + size;
    while (p < end && count < RESOLV_MAX_SERVERS) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
        if (p == end) break;
        if (*p == '#' || *p == ';') {
            while (p < end && *p != '\n') p++;
            continue;
        }
        static const char directive[] = "nameserver";
        int match = (size_t)(end - p) >= sizeof(directive) - 1;
        for (size_t i = 0; match && i < sizeof(directive) - 1; ++i)
            if (p[i] != directive[i]) match = 0;
        p += match ? sizeof(directive) - 1 : 1;
        if (!match) {
            while (p < end && *p != '\n') p++;
            continue;
        }
        if (p < end && *p != ' ' && *p != '\t') {
            while (p < end && *p != '\n') p++;
            continue;
        }
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        const char *ip = p;
        if (parse_resolver_ipv4(&ip, end, servers[count]) == 0) {
            count++;
            p = ip;
        }
        while (p < end && *p != '\n') p++;
    }
    free(text);
    if (count) qk_net_set_dns((const uint8_t (*)[4])servers, count);
}

int socket(int domain, int type, int protocol) {
    int fd = qk_socket_create(domain, type, protocol);
    if (fd < 0) errno = domain == AF_INET ? EPROTONOSUPPORT : EAFNOSUPPORT;
    return fd;
}

int connect(int fd, const struct sockaddr *address, socklen_t length) {
    if (!address || length < sizeof(struct sockaddr_in)) {
        errno = EINVAL;
        return -1;
    }
    int rc = qk_socket_connect(fd, address, length);
    if (rc == -115) errno = EINPROGRESS;
    else if (rc < 0) errno = ECONNREFUSED;
    return rc < 0 ? -1 : rc;
}

int accept(int fd, struct sockaddr *address, socklen_t *length) {
    (void)fd; (void)address; (void)length;
    errno = EOPNOTSUPP;
    return -1;
}


ssize_t send(int fd, const void *buffer, size_t length, int flags) {
    if (flags != 0) { errno = EOPNOTSUPP; return -1; }
    int rc = qk_socket_send(fd, buffer, length);
    if (rc == -11) errno = EAGAIN;
    else if (rc < 0) errno = ENOTCONN;
    return rc < 0 ? -1 : rc;
}

ssize_t recv(int fd, void *buffer, size_t length, int flags) {
    if (flags != 0) { errno = EOPNOTSUPP; return -1; }
    int rc = qk_socket_recv(fd, buffer, length);
    if (rc < 0) errno = -rc;
    return rc < 0 ? -1 : rc;
}

int shutdown(int fd, int how) {
    if (how < SHUT_RD || how > SHUT_RDWR) { errno = EINVAL; return -1; }
    if (qk_socket_shutdown(fd, how) != 0) { errno = ENOTCONN; return -1; }
    return 0;
}

int close(int fd) {
    if (fd < 32 || qk_socket_close(fd) != 0) { errno = EBADF; return -1; }
    return 0;
}

int fcntl(int fd, int command, ...) {
    int arg = 0;
    if (command == F_SETFL || command == F_SETFD) {
        va_list ap;
        va_start(ap, command);
        arg = va_arg(ap, int);
        va_end(ap);
    }
    if (command == F_GETFD && fd >= 0 && fd <= 2) return 0;
    if (command == F_SETFD) {
        if (arg & ~FD_CLOEXEC) { errno = EINVAL; return -1; }
        if (fd >= 0 && fd <= 2) return 0;
    }
    if (command != F_GETFL && command != F_SETFL && command != F_GETFD && command != F_SETFD) { errno = EOPNOTSUPP; return -1; }
    int rc = qk_socket_fcntl(fd, command, arg);
    if (rc < 0) errno = EBADF;
    return rc;
}

int poll(struct pollfd *fds, nfds_t count, int timeout_ms) {
    int rc = qk_socket_poll(fds, count, timeout_ms);
    if (rc < 0) errno = EINVAL;
    return rc;
}

int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
           struct timeval *timeout) {
    if (nfds < 0 || nfds > FD_SETSIZE || (timeout &&
        (timeout->tv_sec < 0 || timeout->tv_usec < 0 || timeout->tv_usec >= 1000000))) {
        errno = EINVAL; return -1;
    }
    struct pollfd fds[16];
    int map[16], count = 0;
    fd_set requested_read, requested_write;
    if (readfds) memcpy(&requested_read, readfds, sizeof(fd_set)); else FD_ZERO(&requested_read);
    if (writefds) memcpy(&requested_write, writefds, sizeof(fd_set)); else FD_ZERO(&requested_write);
    for (int fd = 0; fd < nfds; ++fd) {
        short events = 0;
        if (FD_ISSET(fd, &requested_read)) events |= POLLIN;
        if (FD_ISSET(fd, &requested_write)) events |= POLLOUT;
        if (!events) continue;
        if (count == 16) { errno = EINVAL; return -1; }
        fds[count].fd = fd; fds[count].events = events; fds[count].revents = 0;
        map[count++] = fd;
    }
    int ms = -1;
    if (timeout) {
        uint64_t total = (uint64_t)timeout->tv_sec * 1000 +
                         ((uint64_t)timeout->tv_usec + 999) / 1000;
        if (total > 0x7fffffffU) { errno = EINVAL; return -1; }
        ms = (int)total;
    }
    int ready = poll(fds, (nfds_t)count, ms);
    if (ready < 0) return -1;
    if (readfds) FD_ZERO(readfds);
    if (writefds) FD_ZERO(writefds);
    if (exceptfds) FD_ZERO(exceptfds);
    int selected = 0;
    for (int i = 0; i < count; ++i) {
        int any = 0;
        if (readfds && (fds[i].revents & (POLLIN | POLLHUP | POLLERR))) {
            FD_SET(map[i], readfds); any = 1;
        }
        if (writefds && (fds[i].revents & (POLLOUT | POLLERR))) {
            FD_SET(map[i], writefds); any = 1;
        }
        if (exceptfds && (fds[i].revents & POLLERR)) { FD_SET(map[i], exceptfds); any = 1; }
        if (any) ++selected;
    }
    return selected;
}

int setsockopt(int fd, int level, int option, const void *value, socklen_t length) {
    if (!value) { errno = EINVAL; return -1; }
    int v;
    if (level == SOL_SOCKET && (option == SO_RCVTIMEO || option == SO_SNDTIMEO)) {
        if (length < sizeof(struct timeval)) { errno = EINVAL; return -1; }
        struct timeval tv;
        memcpy(&tv, value, sizeof(tv));
        if (tv.tv_sec < 0 || tv.tv_usec < 0 || tv.tv_usec >= 1000000 ||
            tv.tv_sec > 4294967) { errno = EINVAL; return -1; }
        uint64_t millis = (uint64_t)tv.tv_sec * 1000 + ((uint64_t)tv.tv_usec + 999) / 1000;
        if (millis > 0x7fffffffU) { errno = EINVAL; return -1; }
        v = (int)millis;
    } else {
        if (length < sizeof(int)) { errno = EINVAL; return -1; }
        memcpy(&v, value, sizeof(v));
    }
    if (qk_socket_setsockopt(fd, level, option, v) != 0) {
        errno = ENOPROTOOPT;
        return -1;
    }
    return 0;
}

int getsockopt(int fd, int level, int option, void *value, socklen_t *length) {
    if (level != SOL_SOCKET || option != SO_ERROR || !value || !length ||
        *length < sizeof(int)) { errno = ENOPROTOOPT; return -1; }
    int error = 0;
    if (qk_socket_error(fd, &error) != 0) { errno = EBADF; return -1; }
    memcpy(value, &error, sizeof(error));
    *length = sizeof(error);
    return 0;
}

int inet_pton(int family, const char *text, void *address) {
    if (family != AF_INET) { errno = EAFNOSUPPORT; return -1; }
    if (!text || !address) return 0;
    uint8_t octets[4];
    const char *p = text;
    for (int i = 0; i < 4; ++i) {
        if (*p < '0' || *p > '9') return 0;
        unsigned value = 0, digits = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (unsigned)(*p++ - '0');
            if (value > 255 || ++digits > 3) return 0;
        }
        octets[i] = (uint8_t)value;
        if (i < 3) { if (*p++ != '.') return 0; }
        else if (*p != 0) return 0;
    }
    memcpy(address, octets, 4);
    return 1;
}

const char *inet_ntop(int family, const void *address, char *text, socklen_t length) {
    if (family != AF_INET) { errno = EAFNOSUPPORT; return 0; }
    if (!address || !text) { errno = EINVAL; return 0; }
    const uint8_t *octets = (const uint8_t *)address;
    char temporary[16]; size_t n = 0;
    for (int i = 0; i < 4; ++i) {
        unsigned value = octets[i];
        char digits[3]; size_t count = 0;
        do { digits[count++] = (char)('0' + value % 10); value /= 10; } while (value);
        while (count) temporary[n++] = digits[--count];
        if (i != 3) temporary[n++] = '.';
    }
    temporary[n] = 0;
    if (length <= n) { errno = ENOSPC; return 0; }
    memcpy(text, temporary, n + 1);
    return text;
}

static uint32_t parse_ipv4_u32(const uint8_t octets[4]) {
    return ((uint32_t)octets[0] << 24) | ((uint32_t)octets[1] << 16) |
           ((uint32_t)octets[2] << 8) | octets[3];
}

static int parse_service(const char *service, uint16_t *port) {
    if (!service || !*service) { *port = 0; return 0; }
    if (strcmp(service, "http") == 0) { *port = 80; return 0; }
    if (strcmp(service, "https") == 0) { *port = 443; return 0; }
    unsigned value = 0;
    for (const char *p = service; *p; ++p) {
        if (*p < '0' || *p > '9') return -1;
        value = value * 10 + (unsigned)(*p - '0');
        if (value > 65535) return -1;
    }
    *port = (uint16_t)value;
    return 0;
}

int getaddrinfo(const char *node, const char *service,
                const struct addrinfo *hints, struct addrinfo **result) {
    if (!result) return EAI_FAIL;
    *result = 0;
    if (hints && (hints->ai_family != 0 && hints->ai_family != AF_INET)) return EAI_FAMILY;
    if (hints && (hints->ai_socktype != 0 && hints->ai_socktype != SOCK_STREAM)) return EAI_SOCKTYPE;
    if (hints && (hints->ai_protocol != 0 && hints->ai_protocol != IPPROTO_TCP)) return EAI_SOCKTYPE;
    uint16_t port;
    if (parse_service(service, &port) != 0 ||
        (service && hints && (hints->ai_flags & AI_NUMERICSERV) &&
         ((*service < '0' || *service > '9')))) return EAI_SERVICE;
    uint8_t address[4] = {0, 0, 0, 0};
    if (node) {
        if (!inet_pton(AF_INET, node, address)) {
            if (hints && (hints->ai_flags & AI_NUMERICHOST)) return EAI_NONAME;
            load_resolver_config();
            if (qk_net_resolve(node, address) != 0) return EAI_AGAIN;
        }
    } else if (!hints || !(hints->ai_flags & AI_PASSIVE)) {
        return EAI_NONAME;
    }
    struct addrinfo *ai = (struct addrinfo *)malloc(sizeof(*ai) + sizeof(struct sockaddr_in));
    if (!ai) return EAI_MEMORY;
    memset(ai, 0, sizeof(*ai) + sizeof(struct sockaddr_in));
    struct sockaddr_in *sin = (struct sockaddr_in *)(ai + 1);
    ai->ai_flags = hints ? hints->ai_flags : 0;
    ai->ai_family = AF_INET;
    ai->ai_socktype = SOCK_STREAM;
    ai->ai_protocol = IPPROTO_TCP;
    ai->ai_addrlen = sizeof(*sin);
    ai->ai_addr = (struct sockaddr *)sin;
    sin->sin_family = AF_INET;
    sin->sin_port = htons(port);
    sin->sin_addr.s_addr = htonl(parse_ipv4_u32(address));
    *result = ai;
    return 0;
}

void freeaddrinfo(struct addrinfo *result) {
    while (result) {
        struct addrinfo *next = result->ai_next;
        free(result);
        result = next;
    }
}

struct hostent *gethostbyname(const char *name) {
    static struct hostent host;
    static char *aliases[1];
    static char *addresses[2];
    static uint8_t address[4];
    if (!name) return 0;
    load_resolver_config();
    if (qk_net_resolve(name, address) != 0) return 0;
    static char stable_name[256];
    size_t name_length = strlen(name);
    if (name_length >= sizeof(stable_name)) return 0;
    memcpy(stable_name, name, name_length + 1);
    host.h_name = stable_name;
    host.h_aliases = aliases;
    host.h_addrtype = AF_INET;
    host.h_length = 4;
    addresses[0] = (char *)address;
    addresses[1] = 0;
    host.h_addr_list = addresses;
    return &host;
}

const char *gai_strerror(int error) {
    switch (error) {
    case 0: return "success";
    case EAI_AGAIN: return "temporary name resolution failure";
    case EAI_FAMILY: return "address family not supported";
    case EAI_MEMORY: return "out of memory";
    case EAI_NONAME: return "name or service not known";
    case EAI_SERVICE: return "service not supported";
    case EAI_SOCKTYPE: return "socket type not supported";
    default: return "name resolution error";
    }
}
