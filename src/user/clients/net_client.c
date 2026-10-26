#include "user/clients/net_client.h"
#include "user/libc/libapi.h"
#include "string.h"

#define DHCP_FRAME_MAX 600
#define ETH_IPV4 0x0800
#define IP_UDP 17
#define DHCP_COOKIE 0x63825363U

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint32_t get32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}
static uint16_t checksum(const uint8_t *p, uint32_t n) {
    uint32_t sum = 0;
    while (n > 1) { sum += ((uint16_t)p[0] << 8) | p[1]; p += 2; n -= 2; }
    if (n) sum += (uint16_t)p[0] << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)~sum;
}
static uint8_t *append_option(uint8_t *p, uint8_t code, uint8_t length, const uint8_t *value) {
    *p++ = code; *p++ = length;
    if (length) { memcpy(p, value, length); p += length; }
    return p;
}
static uint32_t make_xid(const uint8_t mac[6]) {
    uint32_t xid = qk_get_uptime() ^ 0x534f4449U;
    for (int i = 0; i < 6; ++i) xid = (xid << 5) ^ (xid >> 2) ^ mac[i];
    return xid ? xid : 1;
}
static int send_dhcp(const uint8_t mac[6], uint32_t xid, uint8_t message_type,
                     const uint8_t requested[4], const uint8_t server[4]) {
    uint8_t frame[DHCP_FRAME_MAX];
    memset(frame, 0, sizeof(frame));
    memset(frame, 0xff, 6);
    memcpy(frame + 6, mac, 6);
    put16(frame + 12, ETH_IPV4);
    uint8_t *ip = frame + 14;
    ip[0] = 0x45;
    ip[8] = 64;
    ip[9] = IP_UDP;
    memset(ip + 16, 0xff, 4);
    uint8_t *udp = ip + 20;
    put16(udp, 68); put16(udp + 2, 67);
    uint8_t *bootp = udp + 8;
    bootp[0] = 1; bootp[1] = 1; bootp[2] = 6;
    put32(bootp + 4, xid);
    put16(bootp + 10, 0x8000);
    memcpy(bootp + 28, mac, 6);
    put32(bootp + 236, DHCP_COOKIE);
    uint8_t *o = bootp + 240;
    uint8_t mt = message_type;
    o = append_option(o, 53, 1, &mt);
    if (message_type == 3) {
        o = append_option(o, 50, 4, requested);
        o = append_option(o, 54, 4, server);
    }
    static const uint8_t want[] = {1, 3, 6, 51, 54};
    o = append_option(o, 55, sizeof(want), want);
    *o++ = 255;
    uint32_t bootp_len = (uint32_t)(o - bootp);
    uint32_t udp_len = 8 + bootp_len;
    put16(udp + 4, (uint16_t)udp_len);
    put16(ip + 2, (uint16_t)(20 + udp_len));
    put16(ip + 10, checksum(ip, 20));
    return qk_net_send(frame, 14 + 20 + udp_len);
}

typedef struct {
    uint8_t address[4], netmask[4], gateway[4], dns[4], server[4];
    uint32_t lease_seconds;
    uint8_t message_type;
} dhcp_reply_t;

static int parse_dhcp(const uint8_t *frame, int frame_len, uint32_t xid,
                      const uint8_t mac[6], dhcp_reply_t *reply) {
    if (frame_len < 14 + 20 + 8 + 240 || get16(frame + 12) != ETH_IPV4) return 0;
    const uint8_t *ip = frame + 14;
    uint32_t ihl = (ip[0] & 15) * 4;
    if ((ip[0] >> 4) != 4 || ihl < 20 || frame_len < (int)(14 + ihl + 8 + 240) ||
        ip[9] != IP_UDP) return 0;
    const uint8_t *udp = ip + ihl;
    if (get16(udp) != 67 || get16(udp + 2) != 68) return 0;
    uint32_t udp_len = get16(udp + 4);
    if (udp_len < 8 + 240 || udp_len > (uint32_t)(frame_len - 14 - ihl)) return 0;
    const uint8_t *bootp = udp + 8;
    if (bootp[0] != 2 || bootp[1] != 1 || bootp[2] != 6 ||
        get32(bootp + 4) != xid || memcmp(bootp + 28, mac, 6) != 0 ||
        get32(bootp + 236) != DHCP_COOKIE) return 0;
    memset(reply, 0, sizeof(*reply));
    memcpy(reply->address, bootp + 16, 4);
    const uint8_t *p = bootp + 240;
    const uint8_t *end = bootp + udp_len - 8;
    while (p < end) {
        uint8_t code = *p++;
        if (code == 255) break;
        if (code == 0) continue;
        if (p >= end) return 0;
        uint8_t n = *p++;
        if ((uint32_t)(end - p) < n) return 0;
        switch (code) {
        case 53: if (n == 1) reply->message_type = p[0]; break;
        case 1: if (n == 4) memcpy(reply->netmask, p, 4); break;
        case 3: if (n >= 4) memcpy(reply->gateway, p, 4); break;
        case 6: if (n >= 4) memcpy(reply->dns, p, 4); break;
        case 51: if (n == 4) reply->lease_seconds = get32(p); break;
        case 54: if (n == 4) memcpy(reply->server, p, 4); break;
        }
        p += n;
    }
    return reply->message_type == 2 || reply->message_type == 5 || reply->message_type == 6;
}

static int wait_dhcp(const uint8_t mac[6], uint32_t xid, uint8_t expected,
                     dhcp_reply_t *reply, uint32_t timeout_ms) {
    uint8_t frame[DHCP_FRAME_MAX];
    uint32_t until = qk_get_uptime() + timeout_ms;
    while ((int32_t)(until - qk_get_uptime()) > 0) {
        int n = qk_net_receive(frame, sizeof(frame));
        if (n > 0 && parse_dhcp(frame, n, xid, mac, reply) && reply->message_type == expected)
            return 0;
        qk_sleep(1);
    }
    return -1;
}

int qk_net_configure(qk_net_config_t *config) {
    if (!config || qk_net_status(config->mac) != 0) return -1;
    uint32_t xid = make_xid(config->mac);
    dhcp_reply_t offer, ack;
    if (send_dhcp(config->mac, xid, 1, 0, 0) != 0 ||
        wait_dhcp(config->mac, xid, 2, &offer, 5000) != 0 ||
        !offer.address[0] || !offer.server[0]) return -1;
    if (send_dhcp(config->mac, xid, 3, offer.address, offer.server) != 0 ||
        wait_dhcp(config->mac, xid, 5, &ack, 5000) != 0 || !ack.address[0]) return -1;
    memcpy(config->address, ack.address, 4);
    memcpy(config->netmask, ack.netmask, 4);
    memcpy(config->gateway, ack.gateway, 4);
    memcpy(config->dns, ack.dns, 4);
    config->lease_seconds = ack.lease_seconds;
    return 0;
}
