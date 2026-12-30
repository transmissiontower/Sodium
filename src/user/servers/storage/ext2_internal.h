#ifndef SODIUM_EXT2_INTERNAL_H
#define SODIUM_EXT2_INTERNAL_H

#include "ext2.h"
#include <string.h>

#define SECTOR 512u
#define MAX_BLOCK 4096u
#define TYPE_MASK 0xf000u
#define DIRECTORY 0x4000u
#define REGULAR 0x8000u
#define FEATURE_FILETYPE 0x02u

// Sodium targets little-endian AArch64. On-disk fields may be unaligned.
static inline uint16_t u16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint32_t u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

// MSG_DIR_REPLY contains newline-separated entries with 64-byte name buffers.
static inline bool visible_name(const uint8_t *name, uint32_t len) {
    if (!len || len > 63 || (name[0] == '.' && (len == 1 || (len == 2 && name[1] == '.'))))
        return false;
    for (uint32_t i = 0; i < len; i++)
        if (name[i] < 32 || name[i] == '/' || name[i] == 127)
            return false;
    return true;
}

static inline int dir_record(const ext2_volume_t *fs, const uint8_t *p, uint32_t left) {
    if (left < 8)
        return -1;
    uint32_t rec = u16(p + 4), len = fs->filetype ? p[6] : u16(p + 6);
    if (rec < 8 || rec % 4 || rec > left || len > rec - 8 || len > 255 || u32(p) > fs->inodes)
        return -1;
    return (int)rec;
}

#endif
