#include "arch/aarch64/platform.h"
#include "kernel/core/bootinfo.h"
#include "kernel/core/klog.h"
#include "drivers/rtc/rtc.h"
#include "stdint.h"
#include "kernel/mm/memory.h"
#include "kernel/lib/util.h"
#include "drivers/virtio/virtio_rng.h"
#include "arch/aarch64/fdt_mem.h"

extern uint32_t _kernel_end;

extern uint8_t _mod_storage_server_start[], _mod_storage_server_end[];
extern uint8_t _mod_input_server_start[], _mod_input_server_end[];
extern uint8_t _mod_time_server_start[], _mod_time_server_end[];
extern uint8_t _mod_display_start[], _mod_display_end[];
extern uint8_t _mod_wm_start[], _mod_wm_end[];
extern uint8_t _mod_shell_start[], _mod_shell_end[];
extern uint8_t _mod_terminal_start[], _mod_terminal_end[];
extern uint8_t _mod_ttysh_start[], _mod_ttysh_end[];
extern uint8_t _mod_init_start[], _mod_init_end[];

extern void kmain(boot_info_t *boot_info);

void arm_install_vectors(void);

#define FB_SIZE (ARM_FB_WIDTH * ARM_FB_HEIGHT * (ARM_FB_BPP / 8))

uint32_t arm_ram_size = ARM_RAM_SIZE;

static boot_info_t boot_info;
static const boot_module_t boot_modules[] = {
    {"storage_server", _mod_storage_server_start, _mod_storage_server_end, 0},
    {"input_server", _mod_input_server_start, _mod_input_server_end, 2},
    {"time_server", _mod_time_server_start, _mod_time_server_end, -1},
    {"display_server", _mod_display_start, _mod_display_end, 1},
    {"window_manager", _mod_wm_start, _mod_wm_end, 5},
    {"desktop_shell", _mod_shell_start, _mod_shell_end, 6},
    {"ttysh", _mod_ttysh_start, _mod_ttysh_end, 3},
    {"terminal", _mod_terminal_start, _mod_terminal_end, 4},
    {"init", _mod_init_start, _mod_init_end, -1},
};

static void detect_ram_size(uint64_t dtb_phys) {
    uint64_t map_end = (uint64_t)ARM_PHYS_OFFSET + ARM_RAM_SIZE;
    if (dtb_phys >= ARM_PHYS_OFFSET && dtb_phys <= map_end - 64) {
        const uint8_t *fdt = (const uint8_t *)arm_ram_virt(dtb_phys);
        uint64_t size = fdt_find_ram_size(fdt, (uint32_t)(map_end - dtb_phys), ARM_PHYS_OFFSET);
        if (size >= (16u << 20)) {
            arm_ram_size = size < ARM_RAM_SIZE ? (uint32_t)size & ~0xFFFU : ARM_RAM_SIZE;
            return;
        }
    }
    arm_uart_puts("FATAL: missing RAM description in boot device tree\n");
    for (;;)
        arm_wfi();
}

void platform_init(uint64_t dtb_phys) {
    arm_uart_puts("Sodium ARM: platform_init (virt machine)\n");

    detect_ram_size(dtb_phys);

    arm_install_vectors();
    arm_uart_puts("  Vectors installed\n");

    arm_gic_init();
    arm_uart_puts("  GIC initialized\n");

    uint32_t kernel_end_phys = arm_kernel_image_phys(&_kernel_end);
    uint32_t fb_phys = (kernel_end_phys + 0xFFFFF) & ~0xFFFFF;
    uint32_t phys_alloc_start = fb_phys + ((FB_SIZE + 0xFFF) & ~0xFFF);

    memset(&boot_info, 0, sizeof(boot_info));
    boot_info.ram_size = arm_ram_size;
    boot_info.framebuffer_addr = fb_phys;
    boot_info.framebuffer_width = ARM_FB_WIDTH;
    boot_info.framebuffer_height = ARM_FB_HEIGHT;
    boot_info.framebuffer_bpp = ARM_FB_BPP;
    boot_info.framebuffer_pitch = ARM_FB_WIDTH * (ARM_FB_BPP / 8);

    boot_info.module_count = sizeof(boot_modules) / sizeof(boot_modules[0]);
    boot_info.modules = boot_modules;

    phys_alloc_start = (phys_alloc_start + 0xFFF) & ~0xFFF;

    if ((uint64_t)phys_alloc_start + ARM_MIN_FREE_AFTER_BOOT > (uint64_t)ARM_PHYS_OFFSET + arm_ram_size) {
        arm_uart_puts("FATAL: not enough RAM for kernel + framebuffer + heap, increase -m\n");
        for (;;)
            arm_wfi();
    }

    arm_uart_puts("  Initializing virtio-gpu\n");
    virtio_gpu_init(fb_phys);

    arm_uart_puts("  Initializing virtio-input\n");
    virtio_input_init();

    arm_uart_puts("  Initializing virtio-blk\n");
    virtio_blk_init();

    arm_uart_puts("  Initializing virtio-net\n");
    virtio_net_init();

    arm_uart_puts("  Initializing virtio-rng\n");
    if (virtio_rng_init() == 0)
        arm_uart_puts("  virtio-rng ready\n");
    else
        arm_uart_puts("  virtio-rng unavailable; network sockets disabled\n");

    klog_init();
    KLOG_BOOT(LOG_INFO, "Sodium AArch64 boot");
    KLOG_BOOT(LOG_INFO, "kernel_end_phys=%x fb_phys=%x alloc_start=%x", kernel_end_phys, fb_phys,
              phys_alloc_start);

    arm_uart_puts("  Calling kmain\n");

    kmain(&boot_info);
}

void arm_psci_system_off(void) {
    register uint64_t function_id asm("x0") = 0x84000008;
    asm volatile("hvc #0" : "+r"(function_id) : : "memory");
    for (;;)
        arm_wfi();
}

void arm_psci_system_reset(void) {
    register uint64_t function_id asm("x0") = 0x84000009;
    asm volatile("hvc #0" : "+r"(function_id) : : "memory");
    for (;;)
        arm_wfi();
}
