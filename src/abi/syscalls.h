#ifndef SYSCALLS_H
#define SYSCALLS_H
#include "stdint.h"

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    void *buffer;
} fb_info_t;
typedef struct {
    uint32_t start;
    uint32_t end;
    uint32_t flags;
    char name[16];
} vmap_region_t;
#endif
