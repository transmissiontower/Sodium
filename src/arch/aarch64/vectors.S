.extern k_syscall_dispatch_aarch64
.extern arm_irq_dispatch
.extern arm_dabt_handler_c
.extern arm_uart_puts
.extern arm_el0_unknown_exception

.section .vectors, "ax"
.balign 0x800
.global arm_vector_table
arm_vector_table:

.balign 0x80
    b       _el1_sp0_sync_hang

.balign 0x80
    b       _el1_sp0_irq_hang

.balign 0x80
    b       _el1_sp0_fiq_hang

.balign 0x80
    b       _el1_sp0_serror_hang

.balign 0x80
    b       _el1_sync_handler

.balign 0x80
    b       _el1_irq_handler

.balign 0x80
    b       _el1_fiq_hang

.balign 0x80
    b       _el1_serror_hang

.balign 0x80
    b       _el0_sync_handler

.balign 0x80
    b       _el0_irq_handler

.balign 0x80
    b       _el0_fiq_hang

.balign 0x80
    b       _el0_serror_hang

.balign 0x80
    b       .

.balign 0x80
    b       .

.balign 0x80
    b       .

.balign 0x80
    b       .

.section .text

_el1_sp0_sync_hang:
_el1_sp0_irq_hang:
_el1_sp0_fiq_hang:
_el1_sp0_serror_hang:
_el1_fiq_hang:
_el1_serror_hang:
_el0_fiq_hang:
_el0_serror_hang:
    b       .

.global arm_install_vectors
arm_install_vectors:
    ldr     x0, =arm_vector_table
    msr     VBAR_EL1, x0
    isb
    ret

.equ EXCEPTION_FRAME_SIZE, 0x320

.macro transfer_vectors op
    \op     q0,  q1,  [sp, #0x120]
    \op     q2,  q3,  [sp, #0x140]
    \op     q4,  q5,  [sp, #0x160]
    \op     q6,  q7,  [sp, #0x180]
    \op     q8,  q9,  [sp, #0x1A0]
    \op     q10, q11, [sp, #0x1C0]
    \op     q12, q13, [sp, #0x1E0]
    \op     q14, q15, [sp, #0x200]
    \op     q16, q17, [sp, #0x220]
    \op     q18, q19, [sp, #0x240]
    \op     q20, q21, [sp, #0x260]
    \op     q22, q23, [sp, #0x280]
    \op     q24, q25, [sp, #0x2A0]
    \op     q26, q27, [sp, #0x2C0]
    \op     q28, q29, [sp, #0x2E0]
    \op     q30, q31, [sp, #0x300]
.endm

.macro save_fp_context
    transfer_vectors stp
    mrs     x10, fpcr
    mrs     x11, fpsr
    stp     x10, x11, [sp, #0x110]
    msr     fpcr, xzr
    msr     fpsr, xzr
.endm

.macro restore_fp_context
    ldp     x10, x11, [sp, #0x110]
    msr     fpcr, x10
    msr     fpsr, x11
    transfer_vectors ldp
.endm

.macro save_el0_context

    sub     sp, sp, #EXCEPTION_FRAME_SIZE

    stp     x0,  x1,  [sp, #0x000]
    stp     x2,  x3,  [sp, #0x010]
    stp     x4,  x5,  [sp, #0x020]
    stp     x6,  x7,  [sp, #0x030]
    stp     x8,  x9,  [sp, #0x040]
    stp     x10, x11, [sp, #0x050]
    stp     x12, x13, [sp, #0x060]
    stp     x14, x15, [sp, #0x070]
    stp     x16, x17, [sp, #0x080]
    stp     x18, x19, [sp, #0x090]
    stp     x20, x21, [sp, #0x0A0]
    stp     x22, x23, [sp, #0x0B0]
    stp     x24, x25, [sp, #0x0C0]
    stp     x26, x27, [sp, #0x0D0]
    stp     x28, x29, [sp, #0x0E0]

    str     x30,       [sp, #0x0F0]

    mrs     x10, SP_EL0
    str     x10,       [sp, #0x0F8]

    mrs     x10, ELR_EL1
    str     x10,       [sp, #0x100]

    mrs     x10, SPSR_EL1
    str     x10,       [sp, #0x108]
    save_fp_context

.endm

.macro restore_el0_context
    restore_fp_context

    ldr     x10,       [sp, #0x108]
    msr     SPSR_EL1, x10

    ldr     x10,       [sp, #0x100]
    msr     ELR_EL1, x10

    ldr     x10,       [sp, #0x0F8]
    msr     SP_EL0, x10

    ldr     x30,       [sp, #0x0F0]

    ldp     x28, x29, [sp, #0x0E0]
    ldp     x26, x27, [sp, #0x0D0]
    ldp     x24, x25, [sp, #0x0C0]
    ldp     x22, x23, [sp, #0x0B0]
    ldp     x20, x21, [sp, #0x0A0]
    ldp     x18, x19, [sp, #0x090]
    ldp     x16, x17, [sp, #0x080]
    ldp     x14, x15, [sp, #0x070]
    ldp     x12, x13, [sp, #0x060]
    ldp     x10, x11, [sp, #0x050]
    ldp     x8,  x9,  [sp, #0x040]
    ldp     x6,  x7,  [sp, #0x030]
    ldp     x4,  x5,  [sp, #0x020]
    ldp     x2,  x3,  [sp, #0x010]
    ldp     x0,  x1,  [sp, #0x000]

    add     sp, sp, #EXCEPTION_FRAME_SIZE
.endm

.macro save_el1_context
    sub     sp, sp, #EXCEPTION_FRAME_SIZE

    stp     x0,  x1,  [sp, #0x000]
    stp     x2,  x3,  [sp, #0x010]
    stp     x4,  x5,  [sp, #0x020]
    stp     x6,  x7,  [sp, #0x030]
    stp     x8,  x9,  [sp, #0x040]
    stp     x10, x11, [sp, #0x050]
    stp     x12, x13, [sp, #0x060]
    stp     x14, x15, [sp, #0x070]
    stp     x16, x17, [sp, #0x080]
    stp     x18, x19, [sp, #0x090]
    stp     x20, x21, [sp, #0x0A0]
    stp     x22, x23, [sp, #0x0B0]
    stp     x24, x25, [sp, #0x0C0]
    stp     x26, x27, [sp, #0x0D0]
    stp     x28, x29, [sp, #0x0E0]
    str     x30,       [sp, #0x0F0]

    mrs     x10, ELR_EL1
    str     x10,       [sp, #0x0F8]

    mrs     x10, SPSR_EL1
    str     x10,       [sp, #0x100]
    save_fp_context
.endm

.macro restore_el1_context
    restore_fp_context
    ldr     x10,       [sp, #0x100]
    msr     SPSR_EL1, x10

    ldr     x10,       [sp, #0x0F8]
    msr     ELR_EL1, x10

    ldr     x30,       [sp, #0x0F0]
    ldp     x28, x29, [sp, #0x0E0]
    ldp     x26, x27, [sp, #0x0D0]
    ldp     x24, x25, [sp, #0x0C0]
    ldp     x22, x23, [sp, #0x0B0]
    ldp     x20, x21, [sp, #0x0A0]
    ldp     x18, x19, [sp, #0x090]
    ldp     x16, x17, [sp, #0x080]
    ldp     x14, x15, [sp, #0x070]
    ldp     x12, x13, [sp, #0x060]
    ldp     x10, x11, [sp, #0x050]
    ldp     x8,  x9,  [sp, #0x040]
    ldp     x6,  x7,  [sp, #0x030]
    ldp     x4,  x5,  [sp, #0x020]
    ldp     x2,  x3,  [sp, #0x010]
    ldp     x0,  x1,  [sp, #0x000]

    add     sp, sp, #EXCEPTION_FRAME_SIZE
.endm

.equ EC_SVC64,     0x15
.equ EC_IABT_EL0,  0x20
.equ EC_DABT_EL0,  0x24

_el0_sync_handler:
    save_el0_context

    mrs     x19, ESR_EL1
    lsr     x20, x19, #26

    cmp     x20, #EC_SVC64
    b.eq    _el0_svc_dispatch

    cmp     x20, #EC_DABT_EL0
    b.eq    _el0_dabt_dispatch

    cmp     x20, #EC_IABT_EL0
    b.eq    _el0_iabt_dispatch

    mov     x0, x19
    mrs     x1, ELR_EL1
    bl      arm_el0_unknown_exception
    restore_el0_context
    eret

_el0_svc_dispatch:
    ldr     x0, [sp, #0x040]
    ldp     x1, x2, [sp, #0x000]
    ldr     x3, [sp, #0x010]
    bl      k_syscall_dispatch_aarch64
    str     x0, [sp, #0x000]

    bl      hvf_sync_pagetables

    restore_el0_context
    eret

_el0_dabt_dispatch:
    mrs     x0, FAR_EL1
    mov     x1, x19
    mrs     x2, ELR_EL1
    bl      arm_dabt_handler_c

    bl      hvf_sync_pagetables
    restore_el0_context
    eret

_el0_iabt_dispatch:
    mrs     x0, FAR_EL1
    mov     x1, x19
    mrs     x2, ELR_EL1
    bl      arm_dabt_handler_c

    bl      hvf_sync_pagetables
    restore_el0_context
    eret

_el0_irq_handler:
    save_el0_context

    bl      arm_irq_dispatch

    bl      hvf_sync_pagetables

    restore_el0_context
    eret

.equ EC_DABT_EL1,  0x25
.equ EC_IABT_EL1,  0x21

_el1_sync_handler:
    save_el1_context

    mrs     x19, ESR_EL1
    lsr     x20, x19, #26

    cmp     x20, #EC_DABT_EL1
    b.eq    _el1_dabt_dispatch

    cmp     x20, #EC_IABT_EL1
    b.eq    _el1_iabt_dispatch

    ldr     x0, =el1_sync_msg
    bl      arm_uart_puts

    mov     x0, #0
    mov     x1, x19
    mrs     x2, ELR_EL1
    bl      arm_dabt_handler_c
    b       .

_el1_dabt_dispatch:
    mrs     x0, FAR_EL1
    mov     x1, x19
    ldr     x2, [sp, #0x0F8]
    bl      arm_dabt_handler_c

    restore_el1_context
    eret

_el1_iabt_dispatch:
    mrs     x0, FAR_EL1
    mov     x1, x19
    ldr     x2, [sp, #0x0F8]
    bl      arm_dabt_handler_c

    restore_el1_context
    eret

_el1_irq_handler:
    save_el1_context

    bl      arm_irq_dispatch

    bl      hvf_sync_pagetables

    restore_el1_context
    eret

.section .rodata
el1_sync_msg:   .asciz "KERNEL SYNC EXCEPTION (EL1)\n"
