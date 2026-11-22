#include "arch/aarch64/platform.h"
#include "drivers/virtio/virtio_net.h"
#include "kernel/lib/util.h"

#define NET_QUEUE_SIZE 8
#define NET_BUFFER_SIZE 2048
#define NET_HDR_SIZE_LEGACY 10
#define NET_HDR_SIZE_MODERN 12
#define VIRTIO_STATUS_ACK 1
#define VIRTIO_STATUS_DRIVER 2
#define VIRTIO_STATUS_DRIVER_OK 4
#define VIRTIO_STATUS_FEATURES_OK 8
#define VIRTIO_F_VERSION_1 32
#define DESC_NEXT 1
#define DESC_WRITE 2

struct net_desc { uint64_t addr; uint32_t len; uint16_t flags, next; } __attribute__((packed));
struct net_avail { uint16_t flags, idx, ring[NET_QUEUE_SIZE]; } __attribute__((packed));
struct net_used_elem { uint32_t id, len; } __attribute__((packed));
struct net_used { uint16_t flags, idx; struct net_used_elem ring[NET_QUEUE_SIZE]; } __attribute__((packed));

typedef struct {
    struct net_desc desc[NET_QUEUE_SIZE] __attribute__((aligned(4096)));
    uint8_t avail_buf[4096] __attribute__((aligned(4096)));
    uint8_t used_buf[4096] __attribute__((aligned(4096)));
    volatile struct net_avail *avail;
    volatile struct net_used *used;
} net_queue_t;

static net_queue_t rxq __attribute__((aligned(4096)));
static net_queue_t txq __attribute__((aligned(4096)));
static uint8_t rxbuf[NET_QUEUE_SIZE][NET_BUFFER_SIZE] __attribute__((aligned(4096)));
static uint8_t txbuf[NET_BUFFER_SIZE] __attribute__((aligned(4096)));
static uint8_t net_mac[6];
static uint32_t net_base;
static uint32_t net_version;
static int net_init_status = -1;
static uint16_t rx_last, tx_last, tx_avail;

static uint32_t net_va_to_pa(const void *va) {
    return (uint32_t)(uintptr_t)va - 0xC0000000U + 0x40000000U;
}
static uint32_t net_header_size(void) {
    /* VirtIO 1.x includes num_buffers in the header even when mergeable RX
       buffers were not negotiated. Legacy devices use the shorter header. */
    return net_version == 2 ? NET_HDR_SIZE_MODERN : NET_HDR_SIZE_LEGACY;
}
static void cache_clean(const void *addr, uint32_t size) {
    uintptr_t a = (uintptr_t)addr;
    for (uint32_t off = 0; off < size; off += 64) asm volatile("dc cvac, %0" :: "r"(a + off) : "memory");
    arm_dsb();
}
static void cache_invalidate(void *addr, uint32_t size) {
    uintptr_t a = (uintptr_t)addr;
    for (uint32_t off = 0; off < size; off += 64) asm volatile("dc ivac, %0" :: "r"(a + off) : "memory");
    arm_dsb();
}
static void recycle_rx_buffer(uint32_t id) {
    rxq.desc[id].len = NET_BUFFER_SIZE;
    rxq.avail->ring[rxq.avail->idx % NET_QUEUE_SIZE] = (uint16_t)id;
    rxq.avail->idx++;
    cache_clean(rxbuf[id], NET_BUFFER_SIZE);
    cache_clean(&rxq.desc[id], sizeof(rxq.desc[id]));
    cache_clean((void *)rxq.avail, sizeof(*rxq.avail));
    arm_dmb();
    mmio_write32(net_base + VIRTIO_MMIO_QUEUE_SEL, 0);
    mmio_write32(net_base + VIRTIO_MMIO_QUEUE_NOTIFY, 0);
}
static int setup_queue(uint32_t base, uint32_t qidx, net_queue_t *q) {
    mmio_write32(base + VIRTIO_MMIO_QUEUE_SEL, qidx);
    uint32_t max = mmio_read32(base + VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (max < NET_QUEUE_SIZE) return -1;
    mmio_write32(base + VIRTIO_MMIO_QUEUE_NUM, NET_QUEUE_SIZE);
    memset(q, 0, sizeof(*q));
    if (net_version == 2) {
        q->avail = (volatile struct net_avail *)q->avail_buf;
        q->used = (volatile struct net_used *)q->used_buf;
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DESC_LOW, net_va_to_pa(q->desc));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DESC_HIGH, 0);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DRIVER_LOW, net_va_to_pa((void *)q->avail));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DRIVER_HIGH, 0);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DEVICE_LOW, net_va_to_pa((void *)q->used));
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DEVICE_HIGH, 0);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_READY, 1);
    } else {
        q->avail = (volatile struct net_avail *)((uint8_t *)q->desc +
                                                  NET_QUEUE_SIZE * sizeof(struct net_desc));
        q->used = (volatile struct net_used *)((uint8_t *)q->desc + 4096);
        mmio_write32(base + 0x028, 4096);
        mmio_write32(base + 0x03c, 4096);
        mmio_write32(base + 0x040, net_va_to_pa(q->desc) >> 12);
    }
    q->avail->flags = 0;
    q->avail->idx = 0;
    q->used->flags = 0;
    q->used->idx = 0;
    cache_clean(q, sizeof(*q));
    return 0;
}

void virtio_net_init(void) {
    net_base = 0;
    net_version = 0;
    net_init_status = -1;
    for (int i = VIRTIO_MMIO_COUNT - 1; i >= 0; --i) {
        uint32_t b = VIRTIO_MMIO_VIRT((uint32_t)i);
        if (mmio_read32(b + VIRTIO_MMIO_MAGIC_VALUE) != 0x74726976 ||
            mmio_read32(b + VIRTIO_MMIO_DEVICE_ID) != 1) continue;
        uint32_t version = mmio_read32(b + VIRTIO_MMIO_VERSION);
        if (version == 1 || version == 2) {
            net_base = b;
            net_version = version;
            break;
        }
    }
    if (!net_base) { arm_uart_puts("virtio-net: no MMIO network device found\n"); return; }
    net_init_status = -2;
    arm_uart_puts(net_version == 1 ? "virtio-net: found MMIO version 1 device\n"
                                   : "virtio-net: found MMIO version 2 device\n");
    uint32_t st = VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER;
    mmio_write32(net_base + VIRTIO_MMIO_STATUS, 0);
    mmio_write32(net_base + VIRTIO_MMIO_STATUS, VIRTIO_STATUS_ACK);
    mmio_write32(net_base + VIRTIO_MMIO_STATUS, st);
    mmio_write32(net_base + VIRTIO_MMIO_DEVICE_FEATURES_SEL, 0);
    uint32_t features = mmio_read32(net_base + VIRTIO_MMIO_DEVICE_FEATURES);
    if (!(features & (1U << 5))) {
        arm_uart_puts("virtio-net: device has no MAC feature\n"); net_base = 0; return;
    }
    mmio_write32(net_base + VIRTIO_MMIO_DRIVER_FEATURES_SEL, 0);
    mmio_write32(net_base + VIRTIO_MMIO_DRIVER_FEATURES, 1U << 5);
    if (net_version == 2) {
        mmio_write32(net_base + VIRTIO_MMIO_DEVICE_FEATURES_SEL, 1);
        if (!(mmio_read32(net_base + VIRTIO_MMIO_DEVICE_FEATURES) & 1U)) {
            arm_uart_puts("virtio-net: VERSION_1 feature unavailable\n"); net_base = 0; return;
        }
        mmio_write32(net_base + VIRTIO_MMIO_DRIVER_FEATURES_SEL, 1);
        mmio_write32(net_base + VIRTIO_MMIO_DRIVER_FEATURES, 1U);
        mmio_write32(net_base + VIRTIO_MMIO_DRIVER_FEATURES_SEL, 0);
        mmio_write32(net_base + VIRTIO_MMIO_STATUS, st | VIRTIO_STATUS_FEATURES_OK);
        if (!(mmio_read32(net_base + VIRTIO_MMIO_STATUS) & VIRTIO_STATUS_FEATURES_OK)) {
            arm_uart_puts("virtio-net: feature negotiation failed\n"); net_base = 0; return;
        }
    }
    if (setup_queue(net_base, 0, &rxq) || setup_queue(net_base, 1, &txq)) {
        arm_uart_puts("virtio-net: queue setup failed\n"); net_base = 0; return;
    }
    for (uint32_t i = 0; i < 6; ++i) net_mac[i] = mmio_read8(net_base + 0x100 + i);
    for (uint16_t i = 0; i < NET_QUEUE_SIZE; ++i) {
        rxq.desc[i].addr = net_va_to_pa(rxbuf[i]);
        rxq.desc[i].len = NET_BUFFER_SIZE;
        rxq.desc[i].flags = DESC_WRITE;
        rxq.avail->ring[i] = i;
        cache_clean(rxbuf[i], NET_BUFFER_SIZE);
    }
    rxq.avail->idx = NET_QUEUE_SIZE;
    rx_last = tx_last = tx_avail = 0;
    cache_clean(rxq.desc, sizeof(rxq.desc));
    cache_clean((void *)rxq.avail, sizeof(*rxq.avail));
    mmio_write32(net_base + VIRTIO_MMIO_QUEUE_SEL, 0);
    mmio_write32(net_base + VIRTIO_MMIO_QUEUE_NOTIFY, 0);
    mmio_write32(net_base + VIRTIO_MMIO_STATUS,
                 st | VIRTIO_STATUS_DRIVER_OK | (net_version == 2 ? VIRTIO_STATUS_FEATURES_OK : 0));
    arm_uart_puts("virtio-net: initialized\n");
}
int virtio_net_is_active(void) { return net_base != 0; }
int virtio_net_get_mac(uint8_t mac[6]) {
    if (!net_base || !mac) return net_base ? -1 : net_init_status;
    memcpy(mac, net_mac, 6); return 0;
}
int virtio_net_send(const void *frame, uint32_t length) {
    uint32_t header_size = net_header_size();
    if (!net_base || !frame || length < 14 || length > NET_BUFFER_SIZE - header_size) return -1;
    memset(txbuf, 0, header_size);
    memcpy(txbuf + header_size, frame, length);
    cache_clean(txbuf, header_size + length);
    txq.desc[0].addr = net_va_to_pa(txbuf);
    txq.desc[0].len = header_size + length;
    txq.desc[0].flags = 0;
    txq.avail->ring[tx_avail % NET_QUEUE_SIZE] = 0;
    txq.avail->idx = ++tx_avail;
    cache_clean(txq.desc, sizeof(txq.desc));
    cache_clean((void *)txq.avail, sizeof(*txq.avail));
    mmio_write32(net_base + VIRTIO_MMIO_QUEUE_SEL, 1);
    mmio_write32(net_base + VIRTIO_MMIO_QUEUE_NOTIFY, 1);
    for (uint32_t spin = 0; spin < 10000000; ++spin) {
        cache_invalidate((void *)txq.used, sizeof(*txq.used));
        if (txq.used->idx != tx_last) { tx_last = txq.used->idx; return 0; }
    }
    return -1;
}
int virtio_net_receive(void *frame, uint32_t capacity) {
    if (!net_base || !frame || capacity == 0) return -1;
    uint32_t header_size = net_header_size();
    /* The device owns the used ring and receive buffer until it publishes the
       used index. Order the index read before consuming the used element. */
    arm_dmb();
    cache_invalidate((void *)rxq.used, sizeof(*rxq.used));
    if (rx_last == rxq.used->idx) return 0;
    struct net_used_elem e = rxq.used->ring[rx_last % NET_QUEUE_SIZE];
    rx_last++;
    if (e.id >= NET_QUEUE_SIZE) return -1;
    if (e.len < header_size + 14 || e.len > NET_BUFFER_SIZE) {
        recycle_rx_buffer(e.id);
        return -1;
    }
    cache_invalidate(rxbuf[e.id], e.len);
    if (net_version == 2 && (rxbuf[e.id][10] > 1 || rxbuf[e.id][11] != 0)) {
        /* Mergeable RX buffers are not negotiated, so a packet must fit the
           single descriptor. Some devices report zero in num_buffers when
           mergeable buffers are disabled; accept that and the specified 1. */
        recycle_rx_buffer(e.id);
        return -1;
    }
    uint32_t length = e.len - header_size;
    /* Do not turn an oversized frame into a valid-looking truncated packet. */
    if (length > capacity || length < 14) {
        recycle_rx_buffer(e.id);
        return -1;
    }
    memcpy(frame, rxbuf[e.id] + header_size, length);
    recycle_rx_buffer(e.id);
    return (int)length;
}
