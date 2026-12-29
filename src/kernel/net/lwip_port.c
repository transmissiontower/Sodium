#include "kernel/net/lwip_port.h"
#include "drivers/virtio/virtio_net.h"
#include "drivers/virtio/virtio_rng.h"
#include "kernel/net/net_raw.h"
#include "kernel/core/process.h"
#include "kernel/core/tick.h"
#include "arch/aarch64/platform.h"
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/etharp.h"
#include "lwip/dns.h"
#include "lwip/dhcp.h"
#include "lwip/raw.h"
#include "lwip/inet_chksum.h"
#include "lwip/prot/icmp.h"
#include "netif/ethernet.h"
#include "string.h"

#define LWIP_FRAME_CAPACITY 1514
#define LWIP_RX_BUDGET 8

static struct netif sodium_netif;
static uint8_t frame_buffer[LWIP_FRAME_CAPACITY];
static uint8_t active;
static uint8_t dhcp_started;
static uint32_t prng_state[16];
static uint8_t prng_block[64];
static uint8_t prng_offset = 64;
static uint8_t prng_ready;

uint32_t sys_now(void) {
    return (uint32_t)get_uptime_ms();
}

static uint32_t load_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t rotl32(uint32_t v, unsigned n) {
    return (v << n) | (v >> (32 - n));
}

#define QR(a,b,c,d) do { \
    a += b; d ^= a; d = rotl32(d, 16); \
    c += d; b ^= c; b = rotl32(b, 12); \
    a += b; d ^= a; d = rotl32(d, 8);  \
    c += d; b ^= c; b = rotl32(b, 7);  \
} while (0)

static void prng_refill(void) {
    static const uint32_t constants[4] = {0x61707865U, 0x3320646eU, 0x79622d32U, 0x6b206574U};
    uint32_t x[16];
    for (int i = 0; i < 4; ++i) x[i] = constants[i];
    for (int i = 4; i < 16; ++i) x[i] = prng_state[i];
    for (int i = 0; i < 10; ++i) {
        QR(x[0], x[4], x[8], x[12]); QR(x[1], x[5], x[9], x[13]);
        QR(x[2], x[6], x[10], x[14]); QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]); QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8], x[13]); QR(x[3], x[4], x[9], x[14]);
    }
    for (int i = 0; i < 16; ++i) {
        uint32_t word = x[i] + (i < 4 ? constants[i] : prng_state[i]);
        prng_block[i * 4] = (uint8_t)word;
        prng_block[i * 4 + 1] = (uint8_t)(word >> 8);
        prng_block[i * 4 + 2] = (uint8_t)(word >> 16);
        prng_block[i * 4 + 3] = (uint8_t)(word >> 24);
    }
    /* Rekey from every output block so old state cannot reproduce future output. */
    for (int i = 0; i < 8; ++i) prng_state[4 + i] = load_le32(prng_block + i * 4);
    if (++prng_state[12] == 0) ++prng_state[13];
    prng_offset = 0;
}

static int prng_init(void) {
    uint8_t seed[44];
    if (!virtio_rng_is_ready() || virtio_rng_read(seed, sizeof(seed)) != 0) return -1;
    prng_state[0] = 0x61707865U; prng_state[1] = 0x3320646eU;
    prng_state[2] = 0x79622d32U; prng_state[3] = 0x6b206574U;
    for (int i = 0; i < 8; ++i) prng_state[4 + i] = load_le32(seed + i * 4);
    prng_state[12] = 0;
    for (int i = 0; i < 3; ++i) prng_state[13 + i] = load_le32(seed + 32 + i * 4);
    memset(seed, 0, sizeof(seed));
    prng_ready = 1;
    return 0;
}

uint32_t lwip_port_random(void) {
    if (!prng_ready) return 0;
    if (prng_offset > sizeof(prng_block) - 4) prng_refill();
    uint32_t value = load_le32(prng_block + prng_offset);
    prng_offset += 4;
    return value;
}

static err_t sodium_linkoutput(struct netif *netif, struct pbuf *p) {
    LWIP_UNUSED_ARG(netif);
    if (!p || p->tot_len < 14 || p->tot_len > LWIP_FRAME_CAPACITY)
        return ERR_BUF;
    if (pbuf_copy_partial(p, frame_buffer, p->tot_len, 0) != p->tot_len)
        return ERR_BUF;
    return virtio_net_send(frame_buffer, p->tot_len) == 0 ? ERR_OK : ERR_IF;
}

static err_t sodium_netif_init(struct netif *netif) {
    netif->name[0] = 's';
    netif->name[1] = 'n';
    netif->output = etharp_output;
    netif->linkoutput = sodium_linkoutput;
    netif->mtu = 1500;
    netif->hwaddr_len = 6;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    if (virtio_net_get_mac(netif->hwaddr) != 0) return ERR_IF;
    return ERR_OK;
}

int lwip_port_init(void) {
    ip4_addr_t address, mask, gateway;
    IP4_ADDR(&address, 0, 0, 0, 0);
    IP4_ADDR(&mask, 0, 0, 0, 0);
    IP4_ADDR(&gateway, 0, 0, 0, 0);
    prng_init();
    lwip_init();
    if (!netif_add(&sodium_netif, &address, &mask, &gateway, 0,
                   sodium_netif_init, ethernet_input))
        return -1;
    netif_set_default(&sodium_netif);
    netif_set_up(&sodium_netif);
    return 0;
}

typedef struct {
    int owner_pid;
    uint8_t pending;
    uint8_t address[4];
    err_t error;
} resolve_result_t;

/* lwIP may finish after the caller times out or exits. Only reuse a slot
 * once both the waiting process and the callback have released it. */
static resolve_result_t requests[DNS_TABLE_SIZE];

/* A process can be killed while sleeping in ping. No callback may retain
 * a pointer into a process stack or user mapping. */
typedef struct {
    struct raw_pcb *pcb;
    int owner_pid;
    uint16_t id, sequence;
    uint32_t cookie;
    uint64_t start_us;
    qk_ping_reply_t reply;
    uint8_t received;
} ping_request_t;

static ping_request_t probes[MEMP_NUM_RAW_PCB];

static void release_probe(ping_request_t *probe) {
    raw_remove(probe->pcb);
    memset(probe, 0, sizeof(*probe));
}

void lwip_port_release_owner(int pid) {
    uint64_t flags = arm_irq_save();
    for (unsigned i = 0; i < MEMP_NUM_RAW_PCB; ++i)
        if (probes[i].pcb && probes[i].owner_pid == pid)
            release_probe(&probes[i]);
    for (unsigned i = 0; i < DNS_TABLE_SIZE; ++i)
        if (requests[i].owner_pid == pid)
            requests[i].owner_pid = 0;
    arm_irq_restore(flags);
}

static void resolve_callback(const char *name, const ip_addr_t *address, void *arg) {
    LWIP_UNUSED_ARG(name);
    resolve_result_t *result = (resolve_result_t *)arg;
    if (address && IP_IS_V4(address)) {
        const ip4_addr_t *ip = ip_2_ip4(address);
        result->address[0] = ip4_addr1(ip);
        result->address[1] = ip4_addr2(ip);
        result->address[2] = ip4_addr3(ip);
        result->address[3] = ip4_addr4(ip);
        result->error = ERR_OK;
    } else {
        result->error = ERR_VAL;
    }
    result->pending = 0;
}

int lwip_port_ensure_configured(uint32_t timeout_ms) {
    uint64_t flags = arm_irq_save();
    int rc = lwip_port_activate();
    uint64_t deadline = get_uptime_ms() + timeout_ms;
    while (rc == 0 && !dhcp_supplied_address(&sodium_netif)) {
        if (get_uptime_ms() >= deadline) { rc = -1; break; }
        lwip_port_poll();
        if (dhcp_supplied_address(&sodium_netif)) break;
        arm_irq_restore(flags);
        block_current_process(1);
        flags = arm_irq_save();
    }
    arm_irq_restore(flags);
    return rc;
}

int lwip_port_configure(qk_net_config_t *config) {
    if (lwip_port_ensure_configured(10000) != 0) return -1;
    uint64_t flags = arm_irq_save();
    memset(config, 0, sizeof(*config));
    memcpy(config->mac, sodium_netif.hwaddr, sizeof(config->mac));
    memcpy(config->address, netif_ip4_addr(&sodium_netif), 4);
    memcpy(config->netmask, netif_ip4_netmask(&sodium_netif), 4);
    memcpy(config->gateway, netif_ip4_gw(&sodium_netif), 4);
    memcpy(config->dns, ip_2_ip4(dns_getserver(0)), 4);
    config->lease_seconds = netif_dhcp_data(&sodium_netif)->offered_t0_lease;
    arm_irq_restore(flags);
    return 0;
}

typedef struct {
    struct icmp_echo_hdr header;
    uint32_t cookie;
    uint8_t data[52];
} echo_packet_t;
_Static_assert(sizeof(echo_packet_t) == 64, "ICMP echo packet must be 64 bytes");

static u8_t receive_echo(void *arg, struct raw_pcb *pcb, struct pbuf *p, const ip_addr_t *src) {
    ping_request_t *probe = arg;
    echo_packet_t packet;
    uint16_t offset = ip_current_header_tot_len();
    /* raw_connect filters the source. Leave unrelated ICMP for lwIP. */
    LWIP_UNUSED_ARG(pcb);
    LWIP_UNUSED_ARG(src);
    if (probe->received || p->tot_len != offset + sizeof(packet) ||
        pbuf_copy_partial(p, &packet, sizeof(packet), offset) != sizeof(packet) ||
        packet.header.type != ICMP_ER || packet.header.code != 0 ||
        packet.header.id != probe->id || packet.header.seqno != probe->sequence ||
        packet.cookie != probe->cookie ||
        inet_chksum(&packet, sizeof(packet)) != 0)
        return 0;
    uint64_t elapsed = arm_monotonic_us() - probe->start_us;
    if (elapsed >= 1000000) return 0;
    probe->reply.elapsed_us = (uint32_t)elapsed;
    probe->reply.ttl = IPH_TTL(ip4_current_header());
    probe->received = 1;
    pbuf_free(p);
    return 1;
}

int lwip_port_ping(const uint8_t address[4], uint16_t sequence, qk_ping_reply_t *reply) {
    if (lwip_port_ensure_configured(10000) != 0) return -1;
    ip_addr_t dest;
    IP_ADDR4(&dest, address[0], address[1], address[2], address[3]);
    uint64_t flags = arm_irq_save();
    int rc = -1;
    ping_request_t *probe = NULL;
    if (ip_addr_isany(&dest) || ip_addr_ismulticast(&dest) ||
        ip_addr_isbroadcast(&dest, &sodium_netif)) goto out;
    for (unsigned i = 0; i < MEMP_NUM_RAW_PCB; ++i) {
        if (!probes[i].pcb) { probe = &probes[i]; break; }
    }
    if (!probe || !(probe->pcb = raw_new(IP_PROTO_ICMP))) goto out;
    probe->owner_pid = current_process->pid;
    if (raw_connect(probe->pcb, &dest) != ERR_OK) goto release;
    raw_recv(probe->pcb, receive_echo, probe);
    struct pbuf *p = pbuf_alloc(PBUF_IP, sizeof(echo_packet_t), PBUF_RAM);
    if (!p) goto release;
    echo_packet_t *packet = p->payload;
    memset(packet, 0, sizeof(*packet));
    packet->header.type = ICMP_ECHO;
    packet->header.id = probe->id = (uint16_t)lwip_port_random();
    packet->header.seqno = probe->sequence = lwip_htons(sequence);
    packet->cookie = probe->cookie = lwip_port_random();
    packet->header.chksum = inet_chksum(packet, sizeof(*packet));
    probe->start_us = arm_monotonic_us();
    err_t err = probe->start_us ? raw_send(probe->pcb, p) : ERR_IF;
    pbuf_free(p);
    if (err != ERR_OK) goto release;
    while (!probe->received && arm_monotonic_us() - probe->start_us < 1000000) {
        lwip_port_poll();
        if (probe->received) break;
        arm_irq_restore(flags);
        block_current_process(1);
        flags = arm_irq_save();
    }
    rc = probe->received ? 0 : 1;
    if (probe->received) *reply = probe->reply;
release:
    release_probe(probe);
out:
    arm_irq_restore(flags);
    return rc;
}

int lwip_port_resolve(const char *hostname, uint8_t address[4]) {
    if (!hostname || !address || lwip_port_ensure_configured(10000) != 0) return -1;
    ip_addr_t resolved;
    uint64_t flags = arm_irq_save();
    lwip_port_poll();
    resolve_result_t *result = NULL;
    for (unsigned i = 0; i < DNS_TABLE_SIZE; ++i) {
        if (!requests[i].owner_pid && !requests[i].pending) {
            result = &requests[i];
            break;
        }
    }
    if (!result) {
        arm_irq_restore(flags);
        return -1;
    }
    result->owner_pid = current_process->pid;
    result->pending = 1;
    err_t err = dns_gethostbyname(hostname, &resolved, resolve_callback, result);
    if (err != ERR_INPROGRESS)
        resolve_callback(hostname, err == ERR_OK ? &resolved : NULL, result);

    uint64_t deadline = get_uptime_ms() + 5000;
    while (result->pending && get_uptime_ms() < deadline) {
        arm_irq_restore(flags);
        block_current_process(1);
        flags = arm_irq_save();
        lwip_port_poll();
    }
    int ok = !result->pending && result->error == ERR_OK;
    if (ok) memcpy(address, result->address, 4);
    result->owner_pid = 0;
    arm_irq_restore(flags);
    return ok ? 0 : -1;
}

int lwip_port_set_dns(const uint8_t servers[][4], uint32_t count) {
    if (!servers || count == 0 || count > DNS_MAX_SERVERS ||
        lwip_port_ensure_configured(10000) != 0)
        return -1;
    uint64_t flags = arm_irq_save();
    for (uint32_t i = 0; i < DNS_MAX_SERVERS; ++i) {
        ip_addr_t server;
        if (i < count) {
            if ((servers[i][0] | servers[i][1] | servers[i][2] | servers[i][3]) == 0) {
                arm_irq_restore(flags);
                return -1;
            }
            ip4_addr_t address;
            IP4_ADDR(&address, servers[i][0], servers[i][1], servers[i][2], servers[i][3]);
            ip_addr_copy_from_ip4(server, address);
        } else {
            ip_addr_set_zero(&server);
        }
        dns_setserver((u8_t)i, &server);
    }
    arm_irq_restore(flags);
    return 0;
}

int lwip_port_activate(void) {
    if (!prng_ready || !virtio_net_is_active()) return -1;
    net_raw_revoke();
    active = 1;
    netif_set_link_up(&sodium_netif);
    if (!dhcp_started) {
        if (dhcp_start(&sodium_netif) != ERR_OK) return -1;
        dhcp_started = 1;
    }
    return 0;
}

int lwip_port_is_active(void) {
    return active;
}

void lwip_port_poll(void) {
    if (!active) return;
    sys_check_timeouts();
    for (uint32_t i = 0; i < LWIP_RX_BUDGET; ++i) {
        int n = virtio_net_receive(frame_buffer, sizeof(frame_buffer));
        if (n <= 0) break;
        struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)n, PBUF_POOL);
        if (!p) continue;
        if (pbuf_take(p, frame_buffer, (u16_t)n) != ERR_OK ||
            sodium_netif.input(p, &sodium_netif) != ERR_OK)
            pbuf_free(p);
    }
}
