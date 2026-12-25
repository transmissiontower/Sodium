#ifndef KERNEL_BOOTINFO_H
#define KERNEL_BOOTINFO_H

#include "stdint.h"

typedef struct {
    const char *name;
    uint8_t *start;
    uint8_t *end;
    int server_type;
} boot_module_t;

typedef struct {
    uint32_t ram_size;
    uint32_t module_count;
    const boot_module_t *modules;
    uint32_t framebuffer_addr;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint32_t framebuffer_pitch;
    uint32_t framebuffer_bpp;
} boot_info_t;

#endif
