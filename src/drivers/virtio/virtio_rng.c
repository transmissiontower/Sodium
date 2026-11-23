#include "arch/aarch64/platform.h"
#include "drivers/virtio/virtio_rng.h"
#include "kernel/lib/util.h"

#define RNG_QUEUE_SIZE 8
#define RNG_BUFFER_SIZE 256
#define STATUS_ACK 1
#define STATUS_DRIVER 2
#define STATUS_DRIVER_OK 4
#define STATUS_FEATURES_OK 8
#define DESC_WRITE 2

struct rng_desc { uint64_t addr; uint32_t len; uint16_t flags, next; } __attribute__((packed));
struct rng_avail { uint16_t flags, idx, ring[RNG_QUEUE_SIZE]; } __attribute__((packed));
struct rng_used_elem { uint32_t id, len; } __attribute__((packed));
struct rng_used { uint16_t flags, idx; struct rng_used_elem ring[RNG_QUEUE_SIZE]; } __attribute__((packed));

static struct rng_desc desc[RNG_QUEUE_SIZE] __attribute__((aligned(4096)));
static uint8_t avail_page[4096] __attribute__((aligned(4096)));
static uint8_t used_page[4096] __attribute__((aligned(4096)));
static uint8_t random_buffer[RNG_BUFFER_SIZE] __attribute__((aligned(4096)));
static volatile struct rng_avail *avail;
static volatile struct rng_used *used;
static uint32_t device_base;
static uint16_t used_last;
static uint8_t ready;

static uint32_t va_to_pa(const void *p) {
    return (uint32_t)(uintptr_t)p - 0xC0000000U + 0x40000000U;
}
static void clean(const void *p, uint32_t n) {
    uintptr_t a = (uintptr_t)p;
    for (uint32_t i = 0; i < n; i += 64) asm volatile("dc cvac, %0" :: "r"(a + i) : "memory");
    arm_dsb();
}
static void invalidate(void *p, uint32_t n) {
    uintptr_t a = (uintptr_t)p;
    for (uint32_t i = 0; i < n; i += 64) asm volatile("dc ivac, %0" :: "r"(a + i) : "memory");
    arm_dsb();
}

int virtio_rng_init(void) {
    ready = 0;
    device_base = 0;
    for (uint32_t i = 0; i < VIRTIO_MMIO_COUNT; ++i) {
        uint32_t base = VIRTIO_MMIO_VIRT(i);
        if (mmio_read32(base + VIRTIO_MMIO_MAGIC_VALUE) == 0x74726976 &&
            mmio_read32(base + VIRTIO_MMIO_DEVICE_ID) == 4 &&
            mmio_read32(base + VIRTIO_MMIO_VERSION) == 2) {
            device_base = base;
            break;
        }
    }
    if (!device_base) return -1;
    mmio_write32(device_base + VIRTIO_MMIO_STATUS, 0);
    mmio_write32(device_base + VIRTIO_MMIO_STATUS, STATUS_ACK);
    mmio_write32(device_base + VIRTIO_MMIO_STATUS, STATUS_ACK | STATUS_DRIVER);
    mmio_write32(device_base + VIRTIO_MMIO_DEVICE_FEATURES_SEL, 1);
    if (!(mmio_read32(device_base + VIRTIO_MMIO_DEVICE_FEATURES) & 1U)) return -1;
    mmio_write32(device_base + VIRTIO_MMIO_DRIVER_FEATURES_SEL, 0);
    mmio_write32(device_base + VIRTIO_MMIO_DRIVER_FEATURES, 0);
    mmio_write32(device_base + VIRTIO_MMIO_DRIVER_FEATURES_SEL, 1);
    mmio_write32(device_base + VIRTIO_MMIO_DRIVER_FEATURES, 1);
    mmio_write32(device_base + VIRTIO_MMIO_STATUS, STATUS_ACK | STATUS_DRIVER | STATUS_FEATURES_OK);
    if (!(mmio_read32(device_base + VIRTIO_MMIO_STATUS) & STATUS_FEATURES_OK)) return -1;

    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_SEL, 0);
    if (mmio_read32(device_base + VIRTIO_MMIO_QUEUE_NUM_MAX) < RNG_QUEUE_SIZE) return -1;
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_NUM, RNG_QUEUE_SIZE);
    memset(desc, 0, sizeof(desc));
    memset(avail_page, 0, sizeof(avail_page));
    memset(used_page, 0, sizeof(used_page));
    avail = (volatile struct rng_avail *)avail_page;
    used = (volatile struct rng_used *)used_page;
    desc[0].addr = va_to_pa(random_buffer);
    desc[0].len = RNG_BUFFER_SIZE;
    desc[0].flags = DESC_WRITE;
    avail->ring[0] = 0;
    avail->idx = 1;
    clean(random_buffer, sizeof(random_buffer));
    clean(desc, sizeof(desc));
    clean((void *)avail, sizeof(*avail));
    clean((void *)used, sizeof(*used));
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_DESC_LOW, va_to_pa(desc));
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_DESC_HIGH, 0);
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_DRIVER_LOW, va_to_pa((void *)avail));
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_DRIVER_HIGH, 0);
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_DEVICE_LOW, va_to_pa((void *)used));
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_DEVICE_HIGH, 0);
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_READY, 1);
    mmio_write32(device_base + VIRTIO_MMIO_STATUS,
                 STATUS_ACK | STATUS_DRIVER | STATUS_FEATURES_OK | STATUS_DRIVER_OK);
    arm_dsb();
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_SEL, 0);
    mmio_write32(device_base + VIRTIO_MMIO_QUEUE_NOTIFY, 0);
    ready = 1;
    return 0;
}

int virtio_rng_is_ready(void) { return ready; }

int virtio_rng_read(void *out, uint32_t length) {
    if (!ready || !out || !length || length > RNG_BUFFER_SIZE) return -1;
    uint32_t copied = 0;
    while (copied < length) {
        int got = 0;
        for (uint32_t spin = 0; spin < 10000000; ++spin) {
            arm_dmb();
            invalidate((void *)used, sizeof(*used));
            if (used_last != used->idx) {
                struct rng_used_elem e = used->ring[used_last % RNG_QUEUE_SIZE];
                used_last++;
                if (e.id != 0 || !e.len || e.len > RNG_BUFFER_SIZE) return -1;
                invalidate(random_buffer, e.len);
                uint32_t take = length - copied;
                if (take > e.len) take = e.len;
                memcpy((uint8_t *)out + copied, random_buffer, take);
                copied += take;
                avail->ring[avail->idx % RNG_QUEUE_SIZE] = 0;
                avail->idx++;
                clean((void *)avail, sizeof(*avail));
                arm_dmb();
                mmio_write32(device_base + VIRTIO_MMIO_QUEUE_SEL, 0);
                mmio_write32(device_base + VIRTIO_MMIO_QUEUE_NOTIFY, 0);
                got = 1;
                break;
            }
        }
        if (!got) return -1;
    }
    return 0;
}
