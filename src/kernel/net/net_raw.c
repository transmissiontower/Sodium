#include "kernel/net/net_raw.h"
#include "kernel/core/process.h"
#include "kernel/core/tick.h"
#include "arch/aarch64/platform.h"

#define RAW_OWNER_LEASE_MS 3000
static int raw_owner_pid = -1;
static uint64_t raw_owner_deadline;

int net_raw_claim(void) {
    if (!current_process) return -1;
    uint64_t flags = arm_irq_save();
    uint64_t now = get_uptime_ms();
    if (raw_owner_pid != -1 && raw_owner_pid != current_process->pid &&
        now < raw_owner_deadline) {
        arm_irq_restore(flags);
        return -1;
    }
    raw_owner_pid = current_process->pid;
    raw_owner_deadline = now + RAW_OWNER_LEASE_MS;
    arm_irq_restore(flags);
    return 0;
}

void net_raw_release(void) {
    if (!current_process) return;
    uint64_t flags = arm_irq_save();
    if (raw_owner_pid == current_process->pid) {
        raw_owner_pid = -1;
        raw_owner_deadline = 0;
    }
    arm_irq_restore(flags);
}

void net_raw_release_owner(int pid) {
    uint64_t flags = arm_irq_save();
    if (raw_owner_pid == pid) {
        raw_owner_pid = -1;
        raw_owner_deadline = 0;
    }
    arm_irq_restore(flags);
}

void net_raw_revoke(void) {
    uint64_t flags = arm_irq_save();
    raw_owner_pid = -1;
    raw_owner_deadline = 0;
    arm_irq_restore(flags);
}
