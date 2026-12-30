#ifndef SODIUM_EXT2_H
#define SODIUM_EXT2_H

#include <stdbool.h>
#include <stdint.h>

#define EXT2_ROOT 2u

typedef struct {
    int disk;
    uint32_t blocks, block_size, blocks_per_group;
    uint32_t inodes, inode_size, inodes_per_group;
    bool filetype;
} ext2_volume_t;

typedef struct {
    uint32_t size;
    uint32_t blocks[15];
    uint16_t mode;
} ext2_inode_t;

typedef int (*ext2_emit_t)(void *ctx, bool directory, uint32_t ino, const char *name);

int ext2_mount(int disk, ext2_volume_t *fs);
int ext2_list(const ext2_volume_t *fs, uint32_t dir, ext2_emit_t emit, void *ctx);
int ext2_open(const ext2_volume_t *fs, uint32_t dir, const char *path, ext2_inode_t *file);
uint8_t *ext2_read(const ext2_volume_t *fs, const ext2_inode_t *file);

#endif
