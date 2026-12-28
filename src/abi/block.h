#ifndef ABI_BLOCK_H
#define ABI_BLOCK_H

#include "stdint.h"

typedef struct {
    uint32_t reserved;
    uint32_t capacity_lo;
    uint32_t capacity_hi;
    uint32_t read_only;
    uint32_t sector_size;
} disk_info_t;

typedef struct {
    uint32_t sector;
    uint32_t count;
    void *buf;
} blk_io_req_t;

#endif
