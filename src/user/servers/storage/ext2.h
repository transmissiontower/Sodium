#ifndef SODIUM_EXT2_H
#define SODIUM_EXT2_H

#include <stdbool.h>
#include <stdint.h>

#define EXT2_ROOT 2u

typedef struct {
    int disk;
    uint32_t start_lba;
    uint32_t blocks, block_size, blocks_per_group;
    uint32_t inodes, inode_size, inodes_per_group;
    bool filetype, writable;
} ext2_volume_t;

typedef struct {
    uint32_t size;
    uint32_t blocks[15];
    uint16_t mode;
} ext2_inode_t;

typedef int (*ext2_emit_t)(void *ctx, bool directory, uint32_t ino, const char *name);

int ext2_mount(int disk, uint32_t start, uint32_t sectors, ext2_volume_t *fs);
int ext2_list(const ext2_volume_t *fs, uint32_t dir, ext2_emit_t emit, void *ctx);
int ext2_open(const ext2_volume_t *fs, uint32_t dir, const char *path, ext2_inode_t *file);
uint8_t *ext2_read(const ext2_volume_t *fs, const ext2_inode_t *file);

int ext2_resolve_dir(const ext2_volume_t *fs, const char *path, uint32_t *ino);

typedef enum {
    EXT2_SAVE, EXT2_TOUCH, EXT2_MKDIR, EXT2_UNLINK, EXT2_MOVE
} ext2_operation_t;

int ext2_modify(ext2_volume_t *fs, ext2_operation_t operation, uint32_t dir, const char *name,
                const uint8_t *data, uint32_t size, uint32_t destination);

#endif
