#ifndef SYSCALLS_H
#define SYSCALLS_H
#include "stdint.h"

/* Window identities survive resize; pixel storage is page-exclusive. */
typedef struct {
    int dest_pid;
    uint32_t buffer_id, src_virt, size;
} window_buffer_grant_t;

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
