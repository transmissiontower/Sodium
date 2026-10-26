#include "user/bin/command.h"

#define ETH_IPV4 0x0800
#define ETH_ARP 0x0806
#define IP_ICMP 1
#define NET_FRAME_MAX 1514

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }

static uint16_t checksum(const uint8_t *p, uint32_t n) {
    uint32_t sum = 0;
    while (n > 1) { sum += ((uint16_t)p[0] << 8) | p[1]; p += 2; n -= 2; }
    if (n) sum += (uint16_t)p[0] << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}
static int parse_ip(const char *s, uint8_t ip[4]) {
    if (!s) return -1;
    for (int i = 0; i < 4; ++i) {
        if (*s < '0' || *s > '9') return -1;
        unsigned v = 0;
        while (*s >= '0' && *s <= '9') { v = v * 10 + (unsigned)(*s++ - '0'); if (v > 255) return -1; }
        ip[i] = (uint8_t)v;
        if (i < 3) { if (*s++ != '.') return -1; }
        else if (*s) return -1;
    }
    return 0;
}
static int dns_skip_name(const uint8_t *dns, uint32_t length, uint32_t *offset) {
    uint32_t p = *offset;
    while (p < length) {
        uint8_t n = dns[p++];
        if ((n & 0xc0) == 0xc0) {
            if (p >= length) return -1;
            p++;
            *offset = p;
            return 0;
        }
        if (n & 0xc0) return -1;
        if (n == 0) { *offset = p; return 0; }
        if (p + n > length) return -1;
        p += n;
    }
    return -1;
}
static int dns_query_name(const char *name, uint8_t *dns, uint32_t capacity, uint32_t *used) {
    uint32_t p = 12;
    if (!name || !*name) return -1;
    while (*name) {
        const char *end = name;
        while (*end && *end != '.') ++end;
        uint32_t n = (uint32_t)(end - name);
        if (!n || n > 63 || p + n + 2 > capacity) return -1;
        dns[p++] = (uint8_t)n;
        for (uint32_t i = 0; i < n; ++i) {
            char c = name[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-')) return -1;
            dns[p++] = (uint8_t)c;
        }
        if (!*end) { name = end; break; }
        name = end + 1;
        if (!*name) break; /* permit an absolute name ending in a dot */
    }
    if (p + 5 > capacity) return -1;
    dns[p++] = 0;
    put16(dns + p, 1); p += 2; /* A */
    put16(dns + p, 1); p += 2; /* IN */
    put16(dns + 4, 1);          /* one question */
    *used = p;
    return 0;
}
static int resolve_dns(const char *name, const uint8_t mac[6], const uint8_t gwmac[6],
                       uint8_t result[4]) {
    static const uint8_t dns_server[4] = {10, 0, 2, 3};
    uint8_t f[NET_FRAME_MAX], query[300];
    memset(query, 0, sizeof(query));
    put16(query, 0x534f);
    put16(query + 2, 0x0100); /* recursion desired */
    uint32_t qlen;
    if (dns_query_name(name, query, sizeof(query), &qlen) != 0) return -1;

    memset(f, 0, sizeof(f));
    memcpy(f, gwmac, 6); memcpy(f + 6, mac, 6); put16(f + 12, ETH_IPV4);
    uint8_t *ip = f + 14;
    ip[0] = 0x45; put16(ip + 2, (uint16_t)(28 + qlen)); put16(ip + 4, 0x534f);
    ip[8] = 64; ip[9] = 17;
    ip[12] = 10; ip[13] = 0; ip[14] = 2; ip[15] = 15; memcpy(ip + 16, dns_server, 4);
    put16(ip + 10, checksum(ip, 20));
    uint8_t *udp = ip + 20;
    put16(udp, 53000); put16(udp + 2, 53); put16(udp + 4, (uint16_t)(8 + qlen));
    memcpy(udp + 8, query, qlen);
    if (qk_net_send(f, 14 + 28 + qlen) != 0) return -1;

    uint32_t until = qk_get_uptime() + 3000;
    while ((int32_t)(until - qk_get_uptime()) > 0) {
        int n = qk_net_receive(f, sizeof(f));
        if (n >= 14 + 20 + 8 + 12 && get16(f + 12) == ETH_IPV4 && f[23] == 17 &&
            memcmp(f + 26, dns_server, 4) == 0) {
            uint8_t *rip = f + 14;
            uint32_t ihl = (rip[0] & 15) * 4;
            if (ihl < 20 || n < (int)(14 + ihl + 8 + 12)) { qk_sleep(1); continue; }
            uint8_t *ru = rip + ihl;
            if (get16(ru) != 53 || get16(ru + 2) != 53000) { qk_sleep(1); continue; }
            uint8_t *dns = ru + 8;
            uint32_t dlen = (uint32_t)n - 14 - ihl - 8;
            if (get16(dns) != 0x534f || !(get16(dns + 2) & 0x8000) ||
                (get16(dns + 2) & 15) != 0) return -1;
            uint32_t p = 12;
            uint16_t qd = get16(dns + 4), an = get16(dns + 6);
            for (uint16_t i = 0; i < qd; ++i) {
                if (dns_skip_name(dns, dlen, &p) != 0 || p + 4 > dlen) return -1;
                p += 4;
            }
            for (uint16_t i = 0; i < an; ++i) {
                if (dns_skip_name(dns, dlen, &p) != 0 || p + 10 > dlen) return -1;
                uint16_t type = get16(dns + p), klass = get16(dns + p + 2);
                uint16_t rdlen = get16(dns + p + 8);
                p += 10;
                if (p + rdlen > dlen) return -1;
                if (type == 1 && klass == 1 && rdlen == 4) {
                    memcpy(result, dns + p, 4); return 0;
                }
                p += rdlen;
            }
            return -1;
        }
        qk_sleep(1);
    }
    return -2;
}
static void print_ip(const uint8_t ip[4]) {
    char n[4];
    for (int i = 0; i < 4; ++i) {
        int_to_str(ip[i], n, 0); tty_print(n); if (i != 3) tty_print(".");
    }
}
static void print_u32(uint32_t value) {
    char buf[11];
    int n = 0;
    do { buf[n++] = (char)('0' + value % 10); value /= 10; } while (value && n < 10);
    while (n) { char c[2] = {buf[--n], 0}; tty_print(c); }
}
static void print_ping_time(uint64_t microseconds) {
    uint32_t whole = (uint32_t)(microseconds / 1000);
    uint32_t fraction = (uint32_t)(microseconds % 1000);
    print_u32(whole); tty_print(".");
    char digits[3] = {(char)('0' + fraction / 100),
                      (char)('0' + (fraction / 10) % 10),
                      (char)('0' + fraction % 10)};
    tty_print((char[4]){digits[0], digits[1], digits[2], 0});
}
static int get_gateway_mac(const uint8_t mac[6], uint8_t gateway_mac[6]) {
    static const uint8_t gateway[4] = {10, 0, 2, 2};
    uint8_t f[NET_FRAME_MAX];
    memset(f, 0, sizeof(f));
    memset(f, 0xff, 6); memcpy(f + 6, mac, 6); put16(f + 12, ETH_ARP);
    uint8_t *a = f + 14;
    put16(a, 1); put16(a + 2, ETH_IPV4); a[4] = 6; a[5] = 4; put16(a + 6, 1);
    memcpy(a + 8, mac, 6); a[14] = 10; a[15] = 0; a[16] = 2; a[17] = 15;
    memcpy(a + 24, gateway, 4);
    if (qk_net_send(f, 42) != 0) return -1;
    uint32_t until = qk_get_uptime() + 1500;
    while ((int32_t)(until - qk_get_uptime()) > 0) {
        int n = qk_net_receive(f, sizeof(f));
        if (n >= 42 && get16(f + 12) == ETH_ARP && get16(f + 20) == 2 &&
            memcmp(f + 28, gateway, 4) == 0) { memcpy(gateway_mac, f + 22, 6); return 0; }
        qk_sleep(1);
    }
    return -1;
}
static int ping_once(const uint8_t mac[6], const uint8_t gwmac[6], const uint8_t dest[4],
                     uint32_t seq, uint64_t *sent_at, uint64_t *elapsed, uint8_t *ttl) {
    uint8_t f[NET_FRAME_MAX];
    memset(f, 0, sizeof(f));
    memcpy(f, gwmac, 6); memcpy(f + 6, mac, 6); put16(f + 12, ETH_IPV4);
    uint8_t *ip = f + 14;
    ip[0] = 0x45; put16(ip + 2, 84); put16(ip + 4, (uint16_t)seq); ip[8] = 64; ip[9] = IP_ICMP;
    ip[12] = 10; ip[13] = 0; ip[14] = 2; ip[15] = 15; memcpy(ip + 16, dest, 4);
    put16(ip + 10, checksum(ip, 20));
    uint8_t *icmp = ip + 20;
    icmp[0] = 8; put16(icmp + 4, 0x534f); put16(icmp + 6, (uint16_t)seq);
    put16(icmp + 2, checksum(icmp, 64));
    if (qk_get_monotonic_us(sent_at) != 0) return -1;
    if (qk_net_send(f, 98) != 0) return -1;
    while (1) {
        int n = qk_net_receive(f, sizeof(f));
        if (n >= 98 && get16(f + 12) == ETH_IPV4 && f[23] == IP_ICMP &&
            f[34] == 0 && get16(f + 38) == 0x534f && get16(f + 40) == (uint16_t)seq &&
            memcmp(f + 26, dest, 4) == 0) {
            uint64_t now;
            if (qk_get_monotonic_us(&now) != 0) return -1;
            *elapsed = now - *sent_at;
            *ttl = f[22];
            return 0;
        }
        uint64_t now;
        if (qk_get_monotonic_us(&now) != 0 || now - *sent_at >= 1000000ULL) return 1;
        qk_sleep(1);
    }
}

void command_main(const char *args) {
    uint8_t mac[6], dest[4], gwmac[6];
    while (args && *args == ' ') ++args;
    if (!args || !*args) { tty_print("ping: usage: ping <host>\n"); return; }
    int status = qk_net_status(mac);
    if (status != 0) {
        if (status == -2) tty_print("ping: VirtIO device found, but initialization failed; see boot log\n");
        else tty_print("ping: no VirtIO network device found\n");
        return;
    }
    if (get_gateway_mac(mac, gwmac) != 0) { tty_print("ping: gateway did not answer ARP\n"); return; }
    if (parse_ip(args, dest) != 0) {
        int resolved = resolve_dns(args, mac, gwmac, dest);
        if (resolved != 0) {
            tty_print(resolved == -2 ? "ping: DNS query timed out\n" : "ping: could not resolve host\n");
            return;
        }
    }
    tty_print("PING "); tty_print(args); tty_print(" ("); print_ip(dest);
    tty_print(") 56(84) bytes of data. Press Ctrl+C to stop.\n");
    for (uint32_t seq = 1;; ++seq) {
        uint64_t sent_at = 0, elapsed = 0;
        uint8_t ttl = 0;
        int result = ping_once(mac, gwmac, dest, seq, &sent_at, &elapsed, &ttl);
        if (result < 0) { tty_print("ping: failed to send packet\n"); return; }
        if (result == 0) {
            tty_print("64 bytes from "); print_ip(dest); tty_print(": icmp_seq=");
            print_u32(seq); tty_print(" ttl="); print_u32(ttl); tty_print(" time=");
            print_ping_time(elapsed); tty_print(" ms\n");
        } else {
            tty_print("Request timeout for icmp_seq="); print_u32(seq); tty_print("\n");
        }
        uint64_t now;
        while (qk_get_monotonic_us(&now) == 0 && now - sent_at < 1000000ULL) qk_sleep(1);
    }
}
