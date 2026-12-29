#include "arch/aarch64/layout.h"

.section .text
.global switch_context
.global enter_user_mode
.global start_user_context
.extern hvf_sync_pagetables

switch_context:

    sub     sp, sp, #ARM_SWITCH_FRAME_SIZE
    stp     x19, x20, [sp, #0x00]
    stp     x21, x22, [sp, #0x10]
    stp     x23, x24, [sp, #0x20]
    stp     x25, x26, [sp, #0x30]
    stp     x27, x28, [sp, #0x40]
    stp     x29, x30, [sp, #0x50]
    mrs     x9, fpcr
    mrs     x10, fpsr
    stp     x9, x10,  [sp, #0x60]
    stp     d8, d9,   [sp, #0x70]
    stp     d10, d11, [sp, #0x80]
    stp     d12, d13, [sp, #0x90]
    stp     d14, d15, [sp, #0xA0]
    mrs     x9, tpidr_el0
    str     x9, [sp, #0xB0]

    mov     x9, sp
    str     x9, [x0]

    mov     sp, x1

    dsb     sy
    isb

    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    dsb     sy
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    dsb     sy
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    dsb     sy
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    mrs     x10, ICC_PMR_EL1
    dsb     sy
    tlbi    vmalle1
    dsb     sy
    isb

    ldp     x19, x20, [sp, #0x00]
    ldp     x21, x22, [sp, #0x10]
    ldp     x23, x24, [sp, #0x20]
    ldp     x25, x26, [sp, #0x30]
    ldp     x27, x28, [sp, #0x40]
    ldp     x29, x30, [sp, #0x50]
    ldp     x9, x10,  [sp, #0x60]
    msr     fpcr, x9
    msr     fpsr, x10
    ldp     d8, d9,   [sp, #0x70]
    ldp     d10, d11, [sp, #0x80]
    ldp     d12, d13, [sp, #0x90]
    ldp     d14, d15, [sp, #0xA0]
    ldr     x9, [sp, #0xB0]
    msr     tpidr_el0, x9
    add     sp, sp, #ARM_SWITCH_FRAME_SIZE

    ret

start_user_context:
    ldp     x0, x1, [sp], #16

enter_user_mode:

    msr     DAIFSet, #0xF

    msr     SP_EL0, x1

    msr     ELR_EL1, x0

    mov     x2, #0x0
    msr     SPSR_EL1, x2

    isb

    bl      hvf_sync_pagetables

    msr     fpcr, xzr
    msr     fpsr, xzr
    .irp reg,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    movi    v\reg\().16b, #0
    .endr
    eret
