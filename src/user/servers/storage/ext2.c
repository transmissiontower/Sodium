#include "ext2_internal.h"
#include "user/runtime/libapi.h"
#include <stdlib.h>

static int read_block(const ext2_volume_t *fs, uint32_t block, uint8_t *buf) {
    if (!block || block >= fs->blocks)
        return -1;
    uint32_t sectors = fs->block_size / SECTOR;
    return qk_disk_read(fs->disk, block_lba(fs, block), sectors, buf);
}

static int read_inode(const ext2_volume_t *fs, uint32_t ino, ext2_inode_t *out) {
    if (!ino || ino > fs->inodes)
        return -1;
    uint32_t group = (ino - 1) / fs->inodes_per_group;
    uint32_t index = (ino - 1) % fs->inodes_per_group;
    uint32_t first = fs->block_size == 1024;
    uint32_t per_block = fs->block_size / 32;
    uint8_t buf[MAX_BLOCK];
    if (read_block(fs, first + 1 + group / per_block, buf))
        return -1;
    uint32_t table = u32(buf + (group % per_block) * 32 + 8);
    uint64_t start = first + (uint64_t)group * fs->blocks_per_group;
    uint32_t per_table_block = fs->block_size / fs->inode_size;
    uint64_t end = (uint64_t)table + (fs->inodes_per_group + per_table_block - 1) / per_table_block;
    if (table < start || end > start + fs->blocks_per_group || end > fs->blocks ||
        read_block(fs, table + index / per_table_block, buf))
        return -1;
    const uint8_t *p = buf + (index % per_table_block) * fs->inode_size;
    out->mode = u16(p) & TYPE_MASK;
    out->size = u32(p + 4);
    if (u32(p + 20) || !u16(p + 26) || (out->mode == REGULAR && u32(p + 108)))
        return -1; // Deleted inode or file larger than the IPC size field.
    uint32_t xattr_sectors = u32(p + 104) ? fs->block_size / SECTOR : 0;
    out->inline_link = out->mode == SYMLINK && u32(p + 28) == xattr_sectors;
    if (out->mode == SYMLINK && !out->inline_link &&
        u32(p + 28) != xattr_sectors + fs->block_size / SECTOR)
        return -1;
    memcpy(out->blocks, p + 40, sizeof(out->blocks));
    return 0;
}

int ext2_mount(int disk, uint32_t start, uint32_t sectors, ext2_volume_t *fs) {
    disk_info_t info;
    uint8_t sb[SECTOR];
    if (qk_disk_info(disk, &info) || info.sector_size != SECTOR || info.capacity_hi ||
        start >= info.capacity_lo || sectors < 4 || sectors > info.capacity_lo - start ||
        qk_disk_read(disk, start + 2, 1, sb))
        return -1;
    uint32_t rev = u32(sb + 76), log_size = u32(sb + 24);
    // Clean ext2 only. Allow ext_attr, resize_inode, dir_index, filetype,
    // sparse_super and large_file. Reject journals, extents and other layouts.
    if (u16(sb + 56) != 0xef53 || u16(sb + 58) != 1 || rev > 1 || log_size > 2 ||
        u32(sb + 28) != log_size || (u32(sb + 92) & ~0x38u) ||
        (u32(sb + 96) & ~FEATURE_FILETYPE) || (u32(sb + 100) & ~0x03u))
        return -1;
    *fs = (ext2_volume_t){
        .disk = disk, .start_lba = start,
        .blocks = u32(sb + 4), .block_size = 1024u << log_size,
        .blocks_per_group = u32(sb + 32), .inodes = u32(sb),
        .inode_size = rev ? u16(sb + 88) : 128, .inodes_per_group = u32(sb + 40),
        .filetype = (u32(sb + 96) & FEATURE_FILETYPE) != 0,
    };
    uint32_t first = fs->block_size == 1024;
    if (u32(sb + 20) != first || fs->blocks <= first + 1 ||
        (rev && (u32(sb + 84) < 11 || u32(sb + 84) > fs->inodes)) ||
        u32(sb + 36) != fs->blocks_per_group ||
        fs->blocks > sectors / (fs->block_size / SECTOR) ||
        !fs->blocks_per_group || fs->blocks_per_group > fs->block_size * 8 ||
        !fs->inodes_per_group || fs->inodes_per_group > fs->block_size * 8 ||
        fs->inode_size < 128 || fs->block_size % fs->inode_size ||
        fs->inodes_per_group % (fs->block_size / fs->inode_size) ||
        fs->inodes < 11 || fs->inodes >= INT32_MAX ||
        (fs->inodes - 1) / fs->inodes_per_group != (fs->blocks - first - 1) / fs->blocks_per_group)
        return -1;
    // The writer handles classic Linux ext2 layouts only. Other readable
    // volumes remain available for browsing.
    fs->writable = !info.read_only && rev == 1 && u32(sb + 72) == 0 &&
                   u32(sb + 84) == 11 && !u32(sb + 232) &&
                   fs->inodes_per_group >= 11 && !(fs->inodes % fs->inodes_per_group) &&
                   fs->blocks_per_group >= 8 && !(fs->blocks_per_group % 8) &&
                   !u16(sb + 90) && ((u32(sb + 92) & 0x10u) || !u16(sb + 206));
    ext2_inode_t root;
    return read_inode(fs, EXT2_ROOT, &root) == 0 && root.mode == DIRECTORY ? 0 : -1;
}

// Walk one direct, single, double or triple indirect block path. A zero
// pointer at any level denotes a hole in a regular file.
static int read_data(const ext2_volume_t *fs, const ext2_inode_t *inode, uint32_t index,
                     uint8_t *buf) {
    uint32_t block;
    if (index < 12) {
        block = inode->blocks[index];
    } else {
        index -= 12;
        uint32_t n = fs->block_size / 4, span = n, slot = 12;
        while (index >= span) {
            if (slot == 14)
                return -1;
            index -= span;
            span *= n;
            slot++;
        }
        block = inode->blocks[slot];
        while (block && span > 1) {
            if (read_block(fs, block, buf))
                return -1;
            span /= n;
            block = u32(buf + (index / span) * 4);
            index %= span;
        }
    }
    if (block)
        return read_block(fs, block, buf);
    if (inode->mode != REGULAR)
        return -1;
    memset(buf, 0, fs->block_size);
    return 0;
}

uint8_t *ext2_read(const ext2_volume_t *fs, const ext2_inode_t *file) {
    uint8_t *data = malloc(file->size);
    if (!data)
        return NULL;
    uint8_t tail[MAX_BLOCK];
    for (uint32_t pos = 0; pos < file->size;) {
        uint32_t left = file->size - pos;
        if (read_data(fs, file, pos / fs->block_size, left < fs->block_size ? tail : data + pos)) {
            free(data);
            return NULL;
        }
        if (left < fs->block_size) {
            memcpy(data + pos, tail, left);
            break;
        }
        pos += fs->block_size;
    }
    return data;
}

static int link_target(const ext2_volume_t *fs, const ext2_inode_t *inode, char *out, size_t size) {
    if (inode->mode != SYMLINK || !inode->size || inode->size >= size || inode->size >= fs->block_size)
        return -1;
    if (inode->inline_link) {
        if (inode->size >= sizeof(inode->blocks))
            return -1;
        memcpy(out, inode->blocks, inode->size);
    } else {
        uint8_t buf[MAX_BLOCK];
        if (read_data(fs, inode, 0, buf))
            return -1;
        memcpy(out, buf, inode->size);
    }
    out[inode->size] = 0;
    return memchr(out, 0, inode->size) ? -1 : 0;
}

static int resolve(const ext2_volume_t *fs, uint32_t dir, const char *path, uint32_t *ino,
                   ext2_inode_t *inode, uint32_t *budget);

// Lookup needs the actual directory record. Only listings follow directory
// links for navigation and hide entries the IPC name field cannot represent.
static int walk(const ext2_volume_t *fs, uint32_t dir, const char *key, size_t len,
                uint32_t *found, ext2_emit_t emit, void *ctx, uint32_t *budget) {
    ext2_inode_t inode;
    if (read_inode(fs, dir, &inode) || inode.mode != DIRECTORY || !inode.size ||
        inode.size % fs->block_size || inode.size > MAX_DIR_BYTES)
        return -1;
    uint8_t buf[MAX_BLOCK];
    for (uint32_t i = 0; i < inode.size / fs->block_size; i++) {
        if (key && budget) {
            if (!*budget)
                return -1;
            --*budget;
        }
        if (read_data(fs, &inode, i, buf))
            return -1;
        for (uint32_t off = 0; off < fs->block_size;) {
            const uint8_t *p = buf + off;
            int rec = dir_record(fs, p, fs->block_size - off);
            if (rec < 0)
                return -1;
            off += rec;
            uint32_t ino = u32(p);
            if (!ino)
                continue;
            if (key) {
                if (p[6] == len && !memcmp(p + 8, key, len)) {
                    *found = ino;
                    return 0;
                }
                continue;
            }
            if (!visible_name(p + 8, p[6]))
                continue;
            char name[256];
            memcpy(name, p + 8, p[6]);
            name[p[6]] = 0;
            uint8_t type = fs->filetype ? p[7] : 0;
            ext2_inode_t child;
            if (!type) {
                if (read_inode(fs, ino, &child))
                    return -1;
                type = child.mode == DIRECTORY ? 2 : child.mode == REGULAR ? 1 :
                       child.mode == SYMLINK ? 7 : 0;
            }
            if (type == 7) {
                uint32_t target;
                if (*budget && (!p[7] || !read_inode(fs, ino, &child)) &&
                    !resolve(fs, dir, NULL, &target, &child, budget) && child.mode == DIRECTORY) {
                    ino = target;
                    type = 2;
                }
            } else if (type != 1 && type != 2) {
                continue;
            }
            int status = emit(ctx, type == 2, ino, name);
            if (status)
                return status;
        }
    }
    return key ? -1 : 0;
}

int ext2_list(const ext2_volume_t *fs, uint32_t dir, ext2_emit_t emit, void *ctx) {
    // Share one extra directory scan across link previews. Remaining links
    // still appear as files and explicit lookup can follow them normally.
    uint32_t budget = MAX_DIR_BYTES / fs->block_size;
    return walk(fs, dir, NULL, 0, NULL, emit, ctx, &budget);
}

int ext2_readlink(const ext2_volume_t *fs, uint32_t dir, const char *name, char *out, size_t size) {
    uint32_t ino;
    ext2_inode_t inode;
    if (walk(fs, dir, name, strlen(name), &ino, NULL, NULL, NULL) || read_inode(fs, ino, &inode))
        return -1;
    return link_target(fs, &inode, out, size);
}

static int resolve(const ext2_volume_t *fs, uint32_t dir, const char *path, uint32_t *ino,
                   ext2_inode_t *inode, uint32_t *budget) {
    char pending[MAX_BLOCK];
    unsigned links = 0;
    if (path) {
        size_t len = strlen(path);
        if (!dir || !len || len >= sizeof(pending))
            return -1;
        memcpy(pending, path, len + 1);
    } else {
        // A listing already has the symlink inode. Start at its target.
        if (link_target(fs, inode, pending, sizeof(pending)))
            return -1;
        links = 1;
    }
    char *part = pending;
    for (unsigned depth = 0; depth < 256; ++depth) {
        if (*part == '/')
            dir = EXT2_ROOT;
        while (*part == '/')
            part++;
        if (!*part) {
            *ino = dir;
            return !read_inode(fs, dir, inode) && inode->mode == DIRECTORY ? 0 : -1;
        }
        char *end = part;
        while (*end && *end != '/')
            end++;
        if (end - part > 255 || walk(fs, dir, part, end - part, ino, NULL, NULL, budget) ||
            read_inode(fs, *ino, inode))
            return -1;
        if (inode->mode == SYMLINK) {
            // Keep the containing directory for relative targets. An absolute
            // target restarts at this volume's root, never on another disk.
            size_t suffix = strlen(end);
            if (++links > LINK_LIMIT || inode->size >= sizeof(pending) - suffix)
                return -1;
            memmove(pending + inode->size, end, suffix + 1);
            char separator = pending[inode->size];
            if (link_target(fs, inode, pending, sizeof(pending)))
                return -1;
            pending[inode->size] = separator;
            part = pending;
            continue;
        }
        if (!*end)
            return 0;
        if (inode->mode != DIRECTORY)
            return -1;
        dir = *ino;
        part = end;
        while (*part == '/')
            part++;
    }
    return -1;
}

int ext2_lookup(const ext2_volume_t *fs, uint32_t dir, const char *path, uint32_t *ino,
                ext2_inode_t *inode) {
    return resolve(fs, dir, path, ino, inode, NULL);
}

int ext2_open(const ext2_volume_t *fs, uint32_t dir, const char *path, ext2_inode_t *file) {
    uint32_t ino;
    return !ext2_lookup(fs, dir, path, &ino, file) && file->mode == REGULAR ? 0 : -1;
}

int ext2_resolve_dir(const ext2_volume_t *fs, const char *path, uint32_t *ino) {
    ext2_inode_t dir;
    return *path == '/' && !ext2_lookup(fs, EXT2_ROOT, path, ino, &dir) &&
           dir.mode == DIRECTORY ? 0 : -1;
}
