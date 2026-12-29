#include "arch/aarch64/layout.h"

OUTPUT_FORMAT("elf64-littleaarch64")
OUTPUT_ARCH(aarch64)
ENTRY(_start)

PHDRS
{
    phdr PT_PHDR PHDRS FLAGS(4);
    text PT_LOAD FILEHDR PHDRS FLAGS(5);
    tls PT_TLS FLAGS(4);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = USER_IMAGE_BASE;
    /* The static loader reads its program headers directly from __ehdr_start. */
    HIDDEN(__ehdr_start = .);
    . += SIZEOF_HEADERS;

    .text : {
        KEEP(*(.text.start))
        *(.text)
        *(.text.*)
    } :text

    .rodata : {
        *(.rodata*)
    } :text

    . = ALIGN(0x1000);

    .data : {
        *(.data .data.*)
    } :data

    .preinit_array : ALIGN(8) {
        HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        HIDDEN(__preinit_array_end = .);
    } :data
    .init_array : ALIGN(8) {
        HIDDEN(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        HIDDEN(__init_array_end = .);
    } :data
    .fini_array : ALIGN(8) {
        HIDDEN(__fini_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
        KEEP(*(.fini_array))
        HIDDEN(__fini_array_end = .);
    } :data
    .tdata : { *(.tdata .tdata.*) } :data :tls
    .tbss : { *(.tbss .tbss.*) *(.tcommon) } :data :tls

    . = ALIGN(0x1000);

    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    } :data
}
