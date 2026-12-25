#include "arch/aarch64/platform.h"
#include "kernel/core/klog.h"

#include "kernel/core/bootinfo.h"
#include "drivers/video/framebuffer.h"
#include "drivers/rtc/rtc.h"
#include "drivers/timer.h"
#include "kernel/lib/util.h"
#include "drivers/video/bootsplash.h"
#include "abi/ipc.h"
#include "kernel/core/process.h"
#include "stdlib.h"
#include "kernel/mm/kmalloc.h"
#include "kernel/mm/memory.h"
extern uint32_t _kernel_end;
extern uint32_t stack_top;
extern process_t *ready_queue;
extern int sys_set_server_pid(int type, int pid);
extern void k_scheduler_update_sleeps();
volatile Time sys_time;
static volatile int ticks_counter = 0;
uint32_t cpu_usage_pct = 0;
static volatile uint32_t busy_ticks = 0;
static volatile uint32_t total_ticks_count = 0;
extern void validate_current(const char *tag);
void k_tick_handler() {
    static int first_tick = 1;
    int trace_first_tick = first_tick;
    if (trace_first_tick) {
        first_tick = 0;
        arm_uart_puts("HVF trace: first timer tick\n");
    }
    validate_current("tick");
    total_ticks_count++;
    if (current_process && current_process->pid != 0)
        busy_ticks++;
    ticks_counter++;
    k_scheduler_update_sleeps();

    if (ticks_counter >= 100) {
        cpu_usage_pct = (busy_ticks * 100) / total_ticks_count;
        busy_ticks = 0;
        total_ticks_count = 0;
        ticks_counter = 0;
        sys_time.second++;
        if (sys_time.second >= 60) {
            sys_time.second = 0;
            sys_time.minute++;
            if (sys_time.minute >= 60) {
                sys_time.minute = 0;
                sys_time.hour++;
                if (sys_time.hour >= 24)
                    sys_time.hour = 0;
            }
        }
    }
    if (trace_first_tick)
        arm_uart_puts("HVF trace: scheduler yield\n");
    k_scheduler_yield();
    if (trace_first_tick)
        arm_uart_puts("HVF trace: scheduler resumed\n");
}
static int kernel_exec_internal(const boot_info_t *boot_info) {
    int launched = 0;
    for (uint32_t i = 0; i < boot_info->module_count; i++) {
        const boot_module_t *module = &boot_info->modules[i];
        process_t *process = k_proc_spawn(module->start, module->end - module->start);
        if (!process)
            continue;
        strncpy(process->name, module->name, sizeof(process->name) - 1);
        process->name[sizeof(process->name) - 1] = 0;
        if (module->server_type >= 0)
            sys_set_server_pid(module->server_type, process->pid);
        launched++;
    }
    return launched;
}
void kmain(boot_info_t *boot_info) {
    arm_irq_disable();
    uint32_t kernel_end_phys = arm_kernel_image_phys(&_kernel_end);
    uint32_t phys_alloc_start = (kernel_end_phys + 0xFFF) & ~0xFFF;
    {
        uint32_t fb_phys = boot_info->framebuffer_addr;
        uint32_t fb_bytes = boot_info->framebuffer_width * boot_info->framebuffer_height *
                            (boot_info->framebuffer_bpp / 8);
        uint32_t fb_end = (fb_phys + fb_bytes + 0xFFF) & ~0xFFF;
        if (fb_end > phys_alloc_start)
            phys_alloc_start = fb_end;
    }
    memory_init(phys_alloc_start);
    KLOG_BOOT(LOG_INFO, "RAM %u MiB, allocator start=%x, heap base=%x",
              boot_info->ram_size >> 20, phys_alloc_start, KERNEL_HEAP_START);
    mm_heap_init(0x800000);
    drv_fb_init(boot_info);
    k_scheduler_init();
    ready_queue->kernel_stack = (uintptr_t)&stack_top;
    int launched = kernel_exec_internal(boot_info);
    KLOG_BOOT(LOG_INFO, "Started %d embedded processes", launched);
    drv_rtc_read_datetime((Time *)&sys_time);
    draw_boot_splash();
    extern void arm_timer_init(void);
    arm_timer_init();
    drv_timer_init();


    arm_irq_enable();
    KLOG_BOOT(LOG_INFO, "Boot complete. Entering idle loop");
    for (;;) {
        arm_irq_enable();
        arm_wfi();
    }
}
