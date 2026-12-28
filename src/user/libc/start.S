.section .text.start, "ax"
.global _start
.type _start, %function
.extern main

_start:
    bl      main
    mov     x8, #0
    svc     #0
1:
    b       1b
.size _start, . - _start
