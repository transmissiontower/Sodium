#include "user/bin/command.h"
#include "netdb.h"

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

void command_main(const char *args) {
    while (args && *args == ' ') ++args;
    if (!args || !*args) { tty_print("ping: usage: ping <host>\n"); return; }
    qk_net_config_t config;
    if (qk_net_configure(&config) != 0) {
        tty_print("ping: DHCP configuration failed; check the NIC and DHCP server\n");
        return;
    }
    struct addrinfo *info;
    if (getaddrinfo(args, NULL, NULL, &info) != 0) {
        tty_print("ping: could not resolve host\n");
        return;
    }
    uint8_t dest[4];
    memcpy(dest, &((struct sockaddr_in *)info->ai_addr)->sin_addr, sizeof(dest));
    freeaddrinfo(info);
    tty_print("PING "); tty_print(args); tty_print(" ("); print_ip(dest);
    tty_print(") 56(84) bytes of data. Press Ctrl+C to stop.\n");
    for (uint32_t seq = 1;; ++seq) {
        uint32_t start = qk_get_uptime();
        qk_ping_reply_t reply;
        int result = qk_net_ping(dest, (uint16_t)seq, &reply);
        if (result < 0) { tty_print("ping: failed to send packet\n"); return; }
        if (result == 0) {
            tty_print("64 bytes from "); print_ip(dest); tty_print(": icmp_seq=");
            print_u32(seq); tty_print(" ttl="); print_u32(reply.ttl); tty_print(" time=");
            print_ping_time(reply.elapsed_us); tty_print(" ms\n");
        } else {
            tty_print("Request timeout for icmp_seq="); print_u32(seq); tty_print("\n");
        }
        uint32_t elapsed = qk_get_uptime() - start;
        if (elapsed < 1000) qk_sleep(1000 - elapsed);
    }
}
