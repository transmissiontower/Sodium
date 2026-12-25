#include "arch/aarch64/platform.h"
#include "kernel/core/klog.h"
#include "kernel/lib/util.h"

#define VIRTIO_STATUS_ACKNOWLEDGE 1
#define VIRTIO_STATUS_DRIVER 2
#define VIRTIO_STATUS_DRIVER_OK 4
#define VIRTIO_STATUS_FEATURES_OK 8

#define VIRTIO_MMIO_QUEUE_PFN 0x040
#define VIRTIO_MMIO_QUEUE_ALIGN 0x03c
#define VIRTIO_MMIO_GUEST_PAGE_SZ 0x028

#define VIRTIO_INPUT_CFG_SELECT 0x100
#define VIRTIO_INPUT_CFG_SUBSEL 0x101
#define VIRTIO_INPUT_CFG_SIZE 0x102
#define VIRTIO_INPUT_CFG_DATA 0x108

#define VIRTQ_DESC_F_WRITE 2

struct virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed));

struct virtq_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[];
} __attribute__((packed));

struct virtq_used_elem {
    uint32_t id;
    uint32_t len;
} __attribute__((packed));

struct virtq_used {
    uint16_t flags;
    uint16_t idx;
    struct virtq_used_elem ring[];
} __attribute__((packed));

#define VIRTIO_INPUT_CFG_ABS_INFO 0x12
#define INPUT_QUEUE_SIZE 32
#define MAX_INPUT_DEVS 4

struct input_dev {
    uint32_t base;
    uint32_t version;
    uint32_t irq;
    int active;
    int32_t abs_min[2], abs_max[2];

    struct virtq_desc desc[INPUT_QUEUE_SIZE] __attribute__((aligned(4096)));
    uint8_t avail_buf[4096] __attribute__((aligned(4096)));
    uint8_t used_buf[4096] __attribute__((aligned(4096)));

    input_event_t evts[INPUT_QUEUE_SIZE] __attribute__((aligned(64)));

    volatile struct virtq_avail *avail;
    volatile struct virtq_used *used;
    uint16_t queue_size;
    uint16_t last_used;
};

static struct input_dev input_devs[MAX_INPUT_DEVS];
static int num_input_devs;

static uint32_t virtio_input_cfg_read(uint32_t base, uint8_t select, uint8_t subsel,
                                             uint8_t *out, uint32_t out_size) {
    if (!out || out_size == 0)
        return 0;
    memset(out, 0, out_size);
    mmio_write8(base + VIRTIO_INPUT_CFG_SELECT, select);
    mmio_write8(base + VIRTIO_INPUT_CFG_SUBSEL, subsel);
    uint32_t size = mmio_read8(base + VIRTIO_INPUT_CFG_SIZE);
    if (size > out_size)
        size = out_size;
    for (uint32_t i = 0; i < size; i++)
        out[i] = mmio_read8(base + VIRTIO_INPUT_CFG_DATA + i);
    return size;
}

static void read_abs_bounds(struct input_dev *dev, uint8_t axis) {
    int32_t bounds[2];
    uint32_t size = virtio_input_cfg_read(dev->base, VIRTIO_INPUT_CFG_ABS_INFO, axis,
                                          (uint8_t *)bounds, sizeof(bounds));
    if (size == sizeof(bounds)) {
        dev->abs_min[axis] = bounds[0];
        dev->abs_max[axis] = bounds[1];
    }
}

#define INPUT_EVENT_CAPACITY 1024
static input_event_t event_queue[INPUT_EVENT_CAPACITY];
static unsigned event_head;
static unsigned event_tail;

static void queue_event(input_event_t event) {
    unsigned next = (event_tail + 1) % INPUT_EVENT_CAPACITY;
    if (next == event_head) {
        /* Reset consumers' held-key and button state after losing events. */
        event_head = event_tail;
        event_queue[event_tail] = (input_event_t){EV_SYN, SYN_DROPPED, 0};
        event_tail = next;
        next = (next + 1) % INPUT_EVENT_CAPACITY;
    }
    event_queue[event_tail] = event;
    event_tail = next;
}

uint32_t virtio_input_read(input_event_t *events, uint32_t capacity) {
    virtio_input_poll();
    uint64_t irq_flags = arm_irq_save();
    uint32_t count = 0;
    while (count < capacity && event_head != event_tail) {
        events[count++] = event_queue[event_head];
        event_head = (event_head + 1) % INPUT_EVENT_CAPACITY;
    }
    arm_irq_restore(irq_flags);
    return count;
}

static int input_dev_init(struct input_dev *dev) {
    uint32_t base = dev->base;
    uint32_t version = dev->version;

    mmio_write32(base + VIRTIO_MMIO_STATUS, 0);

    mmio_write32(base + VIRTIO_MMIO_STATUS, VIRTIO_STATUS_ACKNOWLEDGE);
    mmio_write32(base + VIRTIO_MMIO_STATUS, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER);

    mmio_write32(base + VIRTIO_MMIO_DEVICE_FEATURES_SEL, 0);
    (void)mmio_read32(base + VIRTIO_MMIO_DEVICE_FEATURES);
    mmio_write32(base + VIRTIO_MMIO_DRIVER_FEATURES_SEL, 0);
    mmio_write32(base + VIRTIO_MMIO_DRIVER_FEATURES, 0);

    if (version == 2) {
        mmio_write32(base + VIRTIO_MMIO_STATUS,
                     VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_FEATURES_OK);
        uint32_t st = mmio_read32(base + VIRTIO_MMIO_STATUS);
        if (!(st & VIRTIO_STATUS_FEATURES_OK))
            return -1;
    }

    mmio_write32(base + VIRTIO_MMIO_QUEUE_SEL, 0);
    uint32_t max = mmio_read32(base + VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (max == 0)
        return -1;
    uint32_t num = INPUT_QUEUE_SIZE;
    if (num > max)
        num = max;

    dev->queue_size = num;
    mmio_write32(base + VIRTIO_MMIO_QUEUE_NUM, num);

    for (uint32_t i = 0; i < num; i++) {
        dev->desc[i].next = (uint16_t)(i + 1);
        dev->desc[i].flags = 0;
    }

    uint32_t desc_pa = arm_kernel_image_phys((void *)dev->desc);
    uint32_t avail_pa = arm_kernel_image_phys((void *)dev->avail_buf);
    uint32_t used_pa = arm_kernel_image_phys((void *)dev->used_buf);

    if (version == 2) {
        dev->avail = (volatile struct virtq_avail *)dev->avail_buf;
        dev->used = (volatile struct virtq_used *)dev->used_buf;
        dev->avail->flags = 0;
        dev->avail->idx = 0;
        dev->used->flags = 0;
        dev->used->idx = 0;

        mmio_write32(base + VIRTIO_MMIO_QUEUE_DESC_LOW, desc_pa);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DESC_HIGH, 0);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DRIVER_LOW, avail_pa);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DRIVER_HIGH, 0);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DEVICE_LOW, used_pa);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_DEVICE_HIGH, 0);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_READY, 1);
    } else {
        dev->avail = (volatile struct virtq_avail *)((uint8_t *)dev->desc +
                                                     num * sizeof(struct virtq_desc));
        dev->avail->flags = 0;
        dev->avail->idx = 0;

        dev->used = (volatile struct virtq_used *)((uint8_t *)dev->desc + 4096);
        dev->used->flags = 0;
        dev->used->idx = 0;

        mmio_write32(base + VIRTIO_MMIO_GUEST_PAGE_SZ, 4096);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_ALIGN, 4096);
        mmio_write32(base + VIRTIO_MMIO_QUEUE_PFN, desc_pa >> 12);
    }

    dev->last_used = 0;

    for (uint32_t i = 0; i < num; i++) {
        dev->desc[i].addr = (uint64_t)arm_kernel_image_phys((void *)&dev->evts[i]);
        dev->desc[i].len = sizeof(input_event_t);
        dev->desc[i].flags = VIRTQ_DESC_F_WRITE;
        dev->desc[i].next = 0;

        dev->avail->ring[i] = (uint16_t)i;
    }
    arm_dsb();
    dev->avail->idx = num;
    arm_dsb();

    {
        uint64_t d = (uint64_t)(uintptr_t)dev->desc;
        for (uint64_t off = 0; off < sizeof(dev->desc); off += 64)
            asm volatile("dc cvac, %0" ::"r"(d + off) : "memory");

        uint64_t a = (uint64_t)(uintptr_t)dev->avail;
        for (uint64_t off = 0; off < 256; off += 64)
            asm volatile("dc cvac, %0" ::"r"(a + off) : "memory");

        uint64_t u = (uint64_t)(uintptr_t)dev->used;
        for (uint64_t off = 0; off < 512; off += 64)
            asm volatile("dc cvac, %0" ::"r"(u + off) : "memory");

        uint64_t e = (uint64_t)(uintptr_t)dev->evts;
        for (uint64_t off = 0; off < sizeof(dev->evts); off += 64)
            asm volatile("dc cvac, %0" ::"r"(e + off) : "memory");
    }
    arm_dsb();

    uint32_t status = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER | VIRTIO_STATUS_DRIVER_OK;
    if (version == 2)
        status |= VIRTIO_STATUS_FEATURES_OK;
    mmio_write32(base + VIRTIO_MMIO_STATUS, status);

    mmio_write32(base + VIRTIO_MMIO_QUEUE_NOTIFY, 0);

    dev->active = 1;
    return 0;
}

static void process_event(struct input_dev *dev, input_event_t event) {
    if (event.type == EV_ABS && (event.code == ABS_X || event.code == ABS_Y)) {
        int64_t min = dev->abs_min[event.code];
        int64_t max = dev->abs_max[event.code];
        int64_t value = event.value;
        if (max <= min)
            return;
        if (value < min)
            value = min;
        if (value > max)
            value = max;
        event.value = (int32_t)((value - min) * INPUT_ABS_MAX / (max - min));
    }
    uint64_t irq_flags = arm_irq_save();
    queue_event(event);
    arm_irq_restore(irq_flags);
}

static void input_dev_poll(struct input_dev *dev) {
    if (!dev->active)
        return;

    static volatile int polling_in_progress;
    uint64_t irq_flags = arm_irq_save();
    if (polling_in_progress) {
        arm_irq_restore(irq_flags);
        return;
    }
    polling_in_progress = 1;
    arm_irq_restore(irq_flags);

    uint32_t isr = mmio_read32(dev->base + VIRTIO_MMIO_INTERRUPT_STATUS);
    if (isr)
        mmio_write32(dev->base + VIRTIO_MMIO_INTERRUPT_ACK, isr);

    {
        uint64_t used_addr = (uint64_t)(uintptr_t)dev->used;

        for (uint64_t off = 0; off < 512; off += 64)
            asm volatile("dc ivac, %0" ::"r"(used_addr + off) : "memory");
        uint64_t evt_addr = (uint64_t)(uintptr_t)dev->evts;
        for (uint64_t off = 0; off < sizeof(dev->evts); off += 64)
            asm volatile("dc ivac, %0" ::"r"(evt_addr + off) : "memory");

        uint64_t desc_addr = (uint64_t)(uintptr_t)dev->desc;
        for (uint64_t off = 0; off < sizeof(dev->desc); off += 64)
            asm volatile("dc ivac, %0" ::"r"(desc_addr + off) : "memory");
    }
    arm_dsb();

    while (dev->last_used != dev->used->idx) {
        uint16_t ui = dev->last_used % dev->queue_size;
        uint32_t desc_idx = dev->used->ring[ui].id;

        if (desc_idx >= dev->queue_size) {
            dev->last_used++;
            continue;
        }

        if (dev->used->ring[ui].len == sizeof(input_event_t))
            process_event(dev, dev->evts[desc_idx]);

        dev->desc[desc_idx].addr = (uint64_t)arm_kernel_image_phys((void *)&dev->evts[desc_idx]);
        dev->desc[desc_idx].len = sizeof(input_event_t);
        dev->desc[desc_idx].flags = VIRTQ_DESC_F_WRITE;
        dev->desc[desc_idx].next = 0;

        uint16_t avail_idx = dev->avail->idx;
        dev->avail->ring[avail_idx % dev->queue_size] = (uint16_t)desc_idx;
        arm_dsb();
        dev->avail->idx = avail_idx + 1;
        arm_dsb();

        {
            uint64_t avail_addr = (uint64_t)(uintptr_t)dev->avail;
            for (uint64_t off = 0; off < 256; off += 64)
                asm volatile("dc cvac, %0" ::"r"(avail_addr + off) : "memory");
        }
        asm volatile("dc cvac, %0" ::"r"((uint64_t)(uintptr_t)&dev->desc[desc_idx]) : "memory");
        arm_dsb();
        mmio_write32(dev->base + VIRTIO_MMIO_QUEUE_NOTIFY, 0);

        dev->last_used++;
    }

    polling_in_progress = 0;
}

void virtio_input_init(void) {
    num_input_devs = 0;
    event_head = event_tail = 0;

    for (uint32_t i = 0; i < VIRTIO_MMIO_COUNT && num_input_devs < MAX_INPUT_DEVS; i++) {
        uint32_t base = VIRTIO_MMIO_VIRT(i);
        uint32_t magic = mmio_read32(base + VIRTIO_MMIO_MAGIC_VALUE);
        if (magic != 0x74726976)
            continue;

        uint32_t version = mmio_read32(base + VIRTIO_MMIO_VERSION);
        uint32_t dev_id = mmio_read32(base + VIRTIO_MMIO_DEVICE_ID);

        if (dev_id != 18)
            continue;

        if (version != 1 && version != 2)
            continue;

        struct input_dev *dev = &input_devs[num_input_devs];
        memset(dev, 0, sizeof(*dev));
        dev->base = base;
        dev->version = version;
        dev->irq = ARM_IRQ_VIRTIO_BASE + i;
        dev->active = 0;
        read_abs_bounds(dev, ABS_X);
        read_abs_bounds(dev, ABS_Y);

        if (input_dev_init(dev) == 0) {
            arm_gic_enable_irq(dev->irq);
            num_input_devs++;
            arm_uart_puts("virtio-input: device initialised\n");
        }
    }

    if (num_input_devs == 0)
        arm_uart_puts("virtio-input: no devices found\n");
}

void virtio_input_poll(void) {
    for (int i = 0; i < num_input_devs; i++)
        input_dev_poll(&input_devs[i]);
}

void virtio_input_irq(uint32_t irq) {
    for (int i = 0; i < num_input_devs; i++) {
        if (input_devs[i].irq == irq && input_devs[i].active) {
            input_dev_poll(&input_devs[i]);
            return;
        }
    }
}
