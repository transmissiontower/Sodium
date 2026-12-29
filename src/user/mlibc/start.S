.section .text.start, "ax"
.global _start
.type _start, %function
_start:
    mov     x29, xzr
    mov     x30, xzr
    mov     x0, sp
    adrp    x1, main
    add     x1, x1, :lo12:main
    b       __mlibc_entry
.size _start, . - _start
