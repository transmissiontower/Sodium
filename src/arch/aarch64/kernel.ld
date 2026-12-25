#include "arch/aarch64/layout.h"

ENTRY(_start)
OUTPUT_FORMAT("elf64-littleaarch64")
OUTPUT_ARCH(aarch64)

PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS {
    . = KERNEL_START + KERNEL_LOAD_OFFSET;

    .boot ALIGN(4K) : AT(ADDR(.boot) - KERNEL_START + ARM_PHYS_OFFSET) {
        KEEP(*(.boot))
    } :text

    .vectors ALIGN(4K) : AT(ADDR(.vectors) - KERNEL_START + ARM_PHYS_OFFSET) {
        KEEP(*(.vectors))
    } :text

    .text ALIGN(4K) : AT(ADDR(.text) - KERNEL_START + ARM_PHYS_OFFSET) {
        *(.text)
    } :text

    .rodata ALIGN(4K) : AT(ADDR(.rodata) - KERNEL_START + ARM_PHYS_OFFSET) {
        *(.rodata*)
    } :text

    .data ALIGN(4K) : AT(ADDR(.data) - KERNEL_START + ARM_PHYS_OFFSET) {
        *(.data .data.*)
    } :data



    .modules ALIGN(4K) : AT(ADDR(.modules) - KERNEL_START + ARM_PHYS_OFFSET) {
        *(.modules)
    } :data

    _bss_start = .;
    .bss ALIGN(4K) : AT(ADDR(.bss) - KERNEL_START + ARM_PHYS_OFFSET) {
        *(COMMON)
        *(.bss .bss.*)
    } :data
    _bss_end = .;

    . = ALIGN(4096);
    _kernel_end = .;
    _image_mem_size = _kernel_end - _start;
}
