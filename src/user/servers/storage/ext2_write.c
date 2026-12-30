#include "ext2_internal.h"
#include "user/runtime/libapi.h"
#include <stdlib.h>
#include <time.h>

static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, sizeof(v)); }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, sizeof(v)); }

typedef struct change {
    struct change *next;
    uint32_t block;
    bool written, pointer_block;
    uint32_t directory;
    uint8_t bytes[];
} change_t;

typedef struct {
    ext2_volume_t *fs;
    change_t *changes;
    uint8_t *sb;
    uint32_t first, groups, now;
    uint32_t next_block, staged_bytes;
    uint32_t *data_blocks, count;
} transaction_t;

static change_t *changed(transaction_t *tx, uint32_t block) {
    for (change_t *c = tx->changes; c; c = c->next)
        if (c->block == block)
            return c;
    return NULL;
}

static uint8_t *edit(transaction_t *tx, uint32_t block) {
    uint32_t size = tx->fs->block_size;
    if (block >= tx->fs->blocks)
        return NULL;
    change_t *existing = changed(tx, block);
    if (existing)
        return existing->bytes;
    if (tx->staged_bytes + 2 * size > 4 * 1024 * 1024)
        return NULL;
    change_t *c = malloc(sizeof(*c) + 2 * size);
    if (!c)
        return NULL;
    uint32_t sectors = size / SECTOR;
    if (qk_disk_read(tx->fs->disk, block_lba(tx->fs, block), sectors, c->bytes)) {
        free(c);
        return NULL;
    }
    memcpy(c->bytes + size, c->bytes, size);
    c->block = block;
    c->written = c->pointer_block = false;
    c->directory = 0;
    c->next = tx->changes;
    tx->changes = c;
    tx->staged_bytes += 2 * size;
    return c->bytes;
}

static int write_block(const ext2_volume_t *fs, uint32_t block, const uint8_t *bytes) {
    uint32_t sectors = fs->block_size / SECTOR;
    if (block >= fs->blocks)
        return -1;
    return qk_disk_write(fs->disk, block_lba(fs, block), sectors, bytes);
}

static int commit(transaction_t *tx, const uint8_t *data, uint32_t len) {
    ext2_volume_t *fs = tx->fs;
    uint32_t size = fs->block_size;
    uint8_t buf[MAX_BLOCK];
    for (uint32_t i = 0; i < tx->count; i++) {
        uint32_t offset = i * size;
        const uint8_t *src = data + offset;
        if (len - offset < size) {
            memset(buf, 0, size);
            memcpy(buf, src, len - offset);
            src = buf;
        }
        if (write_block(fs, tx->data_blocks[i], src))
            return -1;
    }

    uint32_t offset = 1024 % size;
    uint8_t *super = tx->sb - offset;
    memcpy(buf, super + size, size);
    put16(buf + offset + 58, 0);
    if (write_block(fs, tx->first, buf))
        goto rollback;
    for (change_t *c = tx->changes; c; c = c->next) {
        if (c->block == tx->first || !memcmp(c->bytes, c->bytes + size, size))
            continue;
        c->written = true;
        if (write_block(fs, c->block, c->bytes))
            goto rollback;
    }
    put32(tx->sb + 48, tx->now);
    if (!write_block(fs, tx->first, super))
        return 0;

rollback:
    for (change_t *c = tx->changes; c; c = c->next)
        if (c->written && write_block(fs, c->block, c->bytes + size))
            fs->writable = false;
    if (!fs->writable || write_block(fs, tx->first, super + size)) {
        fs->writable = false;
        write_block(fs, tx->first, buf);
    }
    return -1;
}

typedef struct {
    uint8_t *desc;
    uint32_t start, length, data_start;
} group_t;

static bool power_of(uint32_t n, uint32_t base) {
    while (n > 1 && n % base == 0)
        n /= base;
    return n == 1;
}

static int group_info(transaction_t *tx, uint32_t index, group_t *g) {
    const ext2_volume_t *fs = tx->fs;
    if (index >= tx->groups)
        return -1;
    uint32_t per_block = fs->block_size / 32;
    uint8_t *descs = edit(tx, tx->first + 1 + index / per_block);
    if (!descs)
        return -1;
    g->desc = descs + (index % per_block) * 32;
    g->start = tx->first + index * fs->blocks_per_group;
    g->length = fs->blocks - g->start;
    if (g->length > fs->blocks_per_group)
        g->length = fs->blocks_per_group;
    uint32_t bitmap = g->start;
    if (!(u32(tx->sb + 100) & 1) || index == 0 || power_of(index, 3) ||
        power_of(index, 5) || power_of(index, 7))
        bitmap += 1 + (tx->groups + per_block - 1) / per_block + u16(tx->sb + 206);
    g->data_start = bitmap + 2 + fs->inodes_per_group / (fs->block_size / fs->inode_size);
    if ((u16(g->desc + 18) & ~0x0004u) ||
        u32(g->desc) != bitmap || u32(g->desc + 4) != bitmap + 1 ||
        u32(g->desc + 8) != bitmap + 2 || g->data_start > g->start + g->length ||
        u16(g->desc + 12) > g->start + g->length - g->data_start ||
        u16(g->desc + 14) > fs->inodes_per_group || u16(g->desc + 16) > fs->inodes_per_group)
        return -1;
    return 0;
}

static bool used(const uint8_t *map, uint32_t bit) {
    return (map[bit / 8] & (1u << (bit % 8))) != 0;
}

static int mark(transaction_t *tx, group_t *g, bool inode, uint32_t bit, bool allocate) {
    uint8_t *map = edit(tx, u32(g->desc + (inode ? 4 : 0)));
    uint8_t *local = g->desc + (inode ? 14 : 12);
    uint8_t *total = tx->sb + (inode ? 16 : 12);
    uint32_t limit = inode ? tx->fs->inodes_per_group : g->start + g->length - g->data_start;
    if (!map || used(map, bit) == allocate ||
        (allocate && (!u16(local) || !u32(total))) ||
        (!allocate && (u16(local) >= limit || u32(total) >= (inode ? tx->fs->inodes : tx->fs->blocks))))
        return -1;
    map[bit / 8] ^= 1u << (bit % 8);
    put16(local, u16(local) + (allocate ? -1 : 1));
    put32(total, u32(total) + (allocate ? -1 : 1));
    return 0;
}

static uint32_t allocate(transaction_t *tx, bool inode) {
    const ext2_volume_t *fs = tx->fs;
    if (!inode && u32(tx->sb + 12) <= u32(tx->sb + 8))
        return 0;
    uint32_t first_group = inode ? 0 : (tx->next_block - tx->first) / fs->blocks_per_group;
    for (uint32_t i = first_group; i < tx->groups; i++) {
        group_t g;
        if (group_info(tx, i, &g))
            return 0;
        if (!u16(g.desc + (inode ? 14 : 12)))
            continue;
        uint8_t *map = edit(tx, u32(g.desc + (inode ? 4 : 0)));
        if (!map)
            return 0;
        uint32_t start = inode ? (i == 0 ? 10 : 0) : g.data_start - g.start;
        if (!inode && tx->next_block > g.data_start)
            start = tx->next_block - g.start;
        uint32_t limit = inode ? fs->inodes_per_group : g.length;
        for (uint32_t bit = start; bit < limit; bit++) {
            if (used(map, bit))
                continue;
            if (mark(tx, &g, inode, bit, true))
                return 0;
            if (inode)
                return i * fs->inodes_per_group + bit + 1;
            tx->next_block = g.start + bit + 1;
            return g.start + bit;
        }
        return 0;
    }
    return 0;
}

static int data_group(transaction_t *tx, uint32_t block, group_t *g) {
    if (block <= tx->first || block >= tx->fs->blocks ||
        group_info(tx, (block - tx->first) / tx->fs->blocks_per_group, g) || block < g->data_start)
        return -1;
    uint8_t *map = edit(tx, u32(g->desc));
    uint32_t bit = block - g->start;
    return map && used(map + tx->fs->block_size, bit) && used(map, bit) ? 0 : -1;
}

static uint8_t *inode_at(transaction_t *tx, uint32_t ino, bool fresh) {
    const ext2_volume_t *fs = tx->fs;
    group_t g;
    if ((ino < 11 && ino != EXT2_ROOT) || ino > fs->inodes ||
        group_info(tx, (ino - 1) / fs->inodes_per_group, &g))
        return NULL;
    uint32_t index = (ino - 1) % fs->inodes_per_group;
    uint8_t *map = edit(tx, u32(g.desc + 4));
    if (!map || !used(map, index))
        return NULL;
    uint32_t per_block = fs->block_size / fs->inode_size;
    uint8_t *table = edit(tx, u32(g.desc + 8) + index / per_block);
    if (!table)
        return NULL;
    uint8_t *inode = table + (index % per_block) * fs->inode_size;
    if (!fresh && fs->inode_size > 128) {
        uint16_t extra = u16(inode + 128);
        if (extra % 4 || extra > fs->inode_size - 128)
            return NULL;
    }
    if (fresh) {
        memset(inode, 0, fs->inode_size);
        put32(inode + 8, tx->now);
    } else if (u32(inode + 20) || !u16(inode + 26) || u32(inode + 32) ||
               u32(inode + 104) || u32(inode + 108) || (u16(inode) & 06000)) {
        return NULL;
    }
    return inode;
}

typedef struct {
    uint32_t ino;
    uint8_t *inode, *entry, *previous, *space, *dotdot;
    bool has_children;
} directory_t;

static uint32_t record_size(uint32_t len) {
    return (8 + len + 3) & ~3u;
}

// Map a logical block through up to three levels of indirect pointers.
// New maps start empty. Directory growth can reuse existing pointer blocks.
static uint8_t *map_slot(transaction_t *tx, uint8_t *inode, uint32_t index, bool create,
                         uint32_t directory) {
    uint32_t n = tx->fs->block_size / 4;
    if (index < 12)
        return inode + 40 + 4 * index;
    bool last = !create && index + 1 == u32(inode + 4) / tx->fs->block_size;
    index -= 12;
    unsigned slot = 12;
    uint32_t span = n;
    while (index >= span) {
        if (slot == 14)
            return NULL;
        index -= span;
        span *= n;
        slot++;
    }
    uint8_t *p = inode + 40 + 4 * slot;
    while (span > 1) {
        uint32_t block = u32(p);
        bool fresh = !block;
        if (fresh) {
            if (!create || !(block = allocate(tx, false)))
                return NULL;
            put32(p, block);
            put32(inode + 28, u32(inode + 28) + tx->fs->block_size / SECTOR);
        } else {
            group_t g;
            if (!create && data_group(tx, block, &g))
                return NULL;
            // Existing directory maps were checked by scan. During growth
            // only previously visited pointer blocks may be extended.
            if (create) {
                change_t *c = changed(tx, block);
                if (!c || !c->pointer_block)
                    return NULL;
            }
        }
        uint8_t *table = edit(tx, block);
        if (!table)
            return NULL;
        change_t *mapping = changed(tx, block);
        if (mapping->pointer_block ? mapping->directory != directory : mapping->directory != 0)
            return NULL;
        mapping->pointer_block = true;
        mapping->directory = directory;
        if (fresh)
            memset(table, 0, tx->fs->block_size);
        span /= n;
        p = table + 4 * (index / span);
        // Linear directories have a dense map. Reject pointers past EOF
        // before appending to or freeing a partially used indirect block.
        if (last)
            for (uint8_t *q = p + 4; q < table + tx->fs->block_size; q += 4)
                if (u32(q))
                    return NULL;
        index %= span;
    }
    return p;
}

static int scan(transaction_t *tx, directory_t *dir, uint32_t ino, const char *name) {
    const ext2_volume_t *fs = tx->fs;
    uint8_t *inode = inode_at(tx, ino, false);
    if (!inode || (u16(inode) & TYPE_MASK) != DIRECTORY || u16(inode + 26) < 2)
        return -1;
    uint32_t size = u32(inode + 4), len = strlen(name);
    if (!size || size % fs->block_size || size > MAX_DIR_BYTES)
        return -1;
    *dir = (directory_t){.ino = ino, .inode = inode};
    uint32_t count = size / fs->block_size, n = fs->block_size / 4;
    uint32_t maps = count > 12 ? 1 : 0;
    if (count > 12 + n)
        maps += 1 + (count - 12 - n + n - 1) / n;
    if (u32(inode + 28) != (count + maps) * (fs->block_size / SECTOR))
        return -1;
    uint32_t slots = count <= 12 ? count : count <= 12 + n ? 13 : 14;
    for (uint32_t i = slots; i < 15; i++)
        if (u32(inode + 40 + i * 4))
            return -1;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *slot = map_slot(tx, inode, i, false, ino);
        group_t g;
        if (!slot || data_group(tx, u32(slot), &g))
            return -1;
        uint32_t block = u32(slot);
        uint8_t *buf = edit(tx, block);
        if (!buf)
            return -1;
        change_t *record = changed(tx, block);
        if (record->directory || record->pointer_block)
            return -1;
        record->directory = ino;
        uint8_t *previous = NULL;
        for (uint32_t off = 0; off < fs->block_size;) {
            uint8_t *p = buf + off;
            int rec = dir_record(fs, p, fs->block_size - off);
            if (rec < 0)
                return -1;
            if (!i && !off && (u32(p) != ino || p[6] != 1 || p[8] != '.' || rec != 12 ||
                              (p[7] && p[7] != 2)))
                return -1;
            if (!i && off == 12 && (!u32(p) || p[6] != 2 || memcmp(p + 8, "..", 2) ||
                                    (p[7] && p[7] != 2) || (ino == EXT2_ROOT && u32(p) != ino)))
                return -1;
            if (!i && off == 12)
                dir->dotdot = p;
            else if ((i || off) && u32(p))
                dir->has_children = true;
            if (u32(p) && p[6] == len && !memcmp(p + 8, name, len)) {
                if (dir->entry)
                    return -1;
                dir->entry = p;
                dir->previous = previous;
            }
            uint32_t occupied = u32(p) ? record_size(p[6]) : 0;
            if (!dir->space && rec - occupied >= record_size(len))
                dir->space = p;
            previous = p;
            off += rec;
        }
    }
    return 0;
}

static void set_entry(const ext2_volume_t *fs, uint8_t *p, uint32_t ino, uint16_t rec,
                      const char *name, uint8_t type) {
    size_t len = strlen(name);
    memset(p, 0, rec);
    put32(p, ino);
    put16(p + 4, rec);
    p[6] = len;
    p[7] = fs->filetype ? type : 0;
    memcpy(p + 8, name, len);
}

static uint8_t *grow_directory(transaction_t *tx, uint8_t *inode, uint32_t ino) {
    uint32_t size = tx->fs->block_size, index = u32(inode + 4) / size;
    if (index >= MAX_DIR_BYTES / size)
        return NULL;
    uint8_t *slot = map_slot(tx, inode, index, true, ino);
    if (!slot || u32(slot))
        return NULL;
    uint32_t block = allocate(tx, false);
    if (!block)
        return NULL;
    put32(slot, block);
    put32(inode + 4, (index + 1) * size);
    put32(inode + 28, u32(inode + 28) + size / SECTOR);
    return edit(tx, block);
}

static int insert(transaction_t *tx, directory_t *dir, const char *name, uint32_t ino, uint8_t type) {
    uint8_t *p = dir->space;
    uint32_t rec = tx->fs->block_size;
    if (!p) {
        p = grow_directory(tx, dir->inode, dir->ino);
        if (!p)
            return -1;
    } else {
        rec = u16(p + 4);
        if (u32(p)) {
            uint32_t keep = record_size(p[6]);
            put16(p + 4, keep);
            rec -= keep;
            p += keep;
        }
    }
    set_entry(tx->fs, p, ino, rec, name, type);
    return 0;
}

static int new_directory(transaction_t *tx, directory_t *parent, uint32_t ino, uint8_t *inode) {
    group_t g;
    if (group_info(tx, (ino - 1) / tx->fs->inodes_per_group, &g) ||
        u16(g.desc + 16) >= tx->fs->inodes_per_group || u16(parent->inode + 26) >= 32000)
        return -1;
    uint8_t *buf = grow_directory(tx, inode, ino);
    if (!buf)
        return -1;
    set_entry(tx->fs, buf, ino, 12, ".", 2);
    set_entry(tx->fs, buf + 12, parent->ino, tx->fs->block_size - 12, "..", 2);
    put16(inode, DIRECTORY | 0755);
    put16(inode + 26, 2);
    put16(parent->inode + 26, u16(parent->inode + 26) + 1);
    put16(g.desc + 16, u16(g.desc + 16) + 1);
    return 0;
}

static int build_map(transaction_t *tx, uint8_t *inode, uint32_t size) {
    uint32_t bs = tx->fs->block_size;
    tx->count = size / bs + (size % bs != 0);
    if (tx->count && !(tx->data_blocks = malloc(tx->count * sizeof(uint32_t))))
        return -1;
    memset(inode + 40, 0, 60);
    put32(inode + 28, 0);
    for (uint32_t i = 0; i < tx->count; i++) {
        uint8_t *slot = map_slot(tx, inode, i, true, 0);
        if (!slot || u32(slot) || !(tx->data_blocks[i] = allocate(tx, false)))
            return -1;
        put32(slot, tx->data_blocks[i]);
    }
    put32(inode + 4, size);
    put32(inode + 28, u32(inode + 28) + tx->count * (bs / SECTOR));
    return 0;
}

static int release_tree(transaction_t *tx, uint32_t block, unsigned depth, uint32_t *remaining, uint32_t directory) {
    if (!block)
        return 0;
    group_t g;
    change_t *existing = changed(tx, block);
    if (directory) {
        if (!existing || existing->directory != directory || existing->pointer_block != (depth != 0))
            return -1;
    } else if (existing) {
        return -1;
    }
    if (!*remaining || data_group(tx, block, &g) || mark(tx, &g, false, block - g.start, false))
        return -1;
    (*remaining)--;
    if (depth) {
        uint8_t *map = edit(tx, block);
        if (!map)
            return -1;
        for (uint32_t j = 0; j < tx->fs->block_size; j += 4)
            if (release_tree(tx, u32(map + j), depth - 1, remaining, directory))
                return -1;
    }
    return 0;
}

static int release_map(transaction_t *tx, const uint8_t *old, uint32_t directory) {
    uint32_t sectors = u32(old + 28), per_block = tx->fs->block_size / SECTOR;
    if (sectors % per_block)
        return -1;
    uint32_t remaining = sectors / per_block;
    for (unsigned i = 0; i < 15; i++)
        if (release_tree(tx, u32(old + 40 + i * 4), i < 12 ? 0 : i - 11, &remaining, directory))
            return -1;
    return remaining ? -1 : 0;
}

static void inode_time(const transaction_t *tx, uint8_t *inode, uint32_t field, uint32_t extra) {
    put32(inode + field, tx->now);
    if (tx->fs->inode_size > 128 && 128u + u16(inode + 128) >= extra + 4)
        put32(inode + extra, 0);
}

static void modified(const transaction_t *tx, uint8_t *inode) {
    inode_time(tx, inode, 12, 132);
    inode_time(tx, inode, 16, 136);
}

static void detach(transaction_t *tx, directory_t *dir) {
    uint16_t rec = u16(dir->entry + 4);
    memset(dir->entry, 0, rec);
    if (dir->previous)
        put16(dir->previous + 4, u16(dir->previous + 4) + rec);
    else
        put16(dir->entry + 4, rec);
    modified(tx, dir->inode);
}

static int drop_inode(transaction_t *tx, uint32_t ino, uint8_t *inode) {
    uint16_t mode = u16(inode) & TYPE_MASK;
    if (mode != DIRECTORY && u16(inode + 26) > 1) {
        put16(inode + 26, u16(inode + 26) - 1);
        inode_time(tx, inode, 12, 132);
        return 0;
    }
    bool fast = mode == SYMLINK && !u32(inode + 28);
    if (mode == SYMLINK) {
        uint32_t size = u32(inode + 4);
        if (!size || size >= tx->fs->block_size || (fast && size >= 60))
            return -1;
        if (!fast && (u32(inode + 28) != tx->fs->block_size / SECTOR || !u32(inode + 40)))
            return -1;
    }
    if (!fast && release_map(tx, inode, mode == DIRECTORY ? ino : 0))
        return -1;
    group_t g;
    uint32_t n = tx->fs->inodes_per_group;
    if (group_info(tx, (ino - 1) / n, &g) || mark(tx, &g, true, (ino - 1) % n, false))
        return -1;
    if (mode == DIRECTORY) {
        if (!u16(g.desc + 16))
            return -1;
        put16(g.desc + 16, u16(g.desc + 16) - 1);
    }
    put16(inode + 26, 0);
    put32(inode + 20, tx->now < tx->fs->inodes ? tx->fs->inodes : tx->now);
    return 0;
}

static int reparent(transaction_t *tx, directory_t *parent, directory_t *dest, uint32_t ino) {
    directory_t child;
    if (u16(parent->inode + 26) <= 2 || u16(dest->inode + 26) >= 32000 ||
        scan(tx, &child, ino, "") || u32(child.dotdot) != parent->ino)
        return -1;
    // Check the on-disk ancestry, including destinations reached via symlinks.
    uint32_t ancestor = dest->ino;
    for (unsigned i = 0; i < 256; i++) {
        if (ancestor == ino)
            return -1;
        if (ancestor == EXT2_ROOT) {
            put32(child.dotdot, dest->ino);
            put16(parent->inode + 26, u16(parent->inode + 26) - 1);
            put16(dest->inode + 26, u16(dest->inode + 26) + 1);
            return 0;
        }
        ext2_inode_t up;
        uint32_t next;
        if (ext2_lookup(tx->fs, ancestor, "..", &next, &up) || up.mode != DIRECTORY || next == ancestor)
            return -1;
        ancestor = next;
    }
    return -1;
}

static int prepare(transaction_t *tx, ext2_operation_t op, uint32_t dir, const char *name,
                   const uint8_t *data, uint32_t size, uint32_t other) {
    directory_t parent;
    if (scan(tx, &parent, dir, name))
        return -1;
    uint32_t ino;
    uint8_t *inode;
    if (op == EXT2_LINK) {
        inode = inode_at(tx, other, false);
        if (parent.entry || !inode || (u16(inode) & TYPE_MASK) != REGULAR ||
            u16(inode + 26) >= 32000 || insert(tx, &parent, name, other, 1))
            return -1;
        put16(inode + 26, u16(inode + 26) + 1);
        inode_time(tx, inode, 12, 132);
        modified(tx, parent.inode);
        return 0;
    }
    if (!parent.entry) {
        if (op != EXT2_SAVE && op != EXT2_TOUCH && op != EXT2_MKDIR && op != EXT2_SYMLINK)
            return -1;
        uint8_t type = op == EXT2_MKDIR ? 2 : op == EXT2_SYMLINK ? 7 : 1;
        ino = allocate(tx, true);
        if (!ino || !(inode = inode_at(tx, ino, true)) || insert(tx, &parent, name, ino, type))
            return -1;
        modified(tx, parent.inode);
        modified(tx, inode);
        if (op == EXT2_MKDIR)
            return new_directory(tx, &parent, ino, inode);
        put16(inode + 26, 1);
        if (op == EXT2_SYMLINK) {
            put16(inode, SYMLINK | 0777);
            if (size >= 60)
                return build_map(tx, inode, size);
            put32(inode + 4, size);
            memcpy(inode + 40, data, size);
            return 0;
        }
        put16(inode, REGULAR | 0644);
    } else {
        ino = u32(parent.entry);
        if (ino < 11 || ino == dir || op == EXT2_MKDIR || op == EXT2_SYMLINK)
            return -1;
        inode = inode_at(tx, ino, false);
        if (!inode)
            return -1;
        uint16_t mode = u16(inode) & TYPE_MASK;
        uint8_t type = mode == DIRECTORY ? 2 : mode == REGULAR ? 1 : mode == SYMLINK ? 7 : 0;
        if (!type || (parent.entry[7] && parent.entry[7] != type))
            return -1;
        if (op == EXT2_MOVE) {
            directory_t dest;
            const char *new_name = data ? (const char *)data : name;
            if (dir == other) {
                if (!strcmp(name, new_name))
                    return 0;
                detach(tx, &parent);
                for (change_t *c = tx->changes; c; c = c->next)
                    if (c->directory == dir && !c->pointer_block)
                        c->directory = 0;
            }
            if (scan(tx, &dest, other, new_name) || dest.entry ||
                (mode == DIRECTORY && dir != other && reparent(tx, &parent, &dest, ino)) ||
                insert(tx, &dest, new_name, ino, type))
                return -1;
            if (dir != other)
                detach(tx, &parent);
            modified(tx, dest.inode);
            inode_time(tx, inode, 12, 132);
            return 0;
        }
        if (op == EXT2_RMDIR || op == EXT2_UNLINK) {
            if (op == EXT2_RMDIR) {
                directory_t child;
                if (mode != DIRECTORY || u16(inode + 26) != 2 || u16(parent.inode + 26) <= 2 ||
                    scan(tx, &child, ino, "") || child.has_children || u32(child.dotdot) != dir)
                    return -1;
                put16(parent.inode + 26, u16(parent.inode + 26) - 1);
            } else if (mode == DIRECTORY) {
                return -1;
            }
            if (drop_inode(tx, ino, inode))
                return -1;
            detach(tx, &parent);
            return 0;
        }
        if (mode == SYMLINK) {
            ext2_inode_t target;
            if (ext2_lookup(tx->fs, dir, name, &ino, &target) || target.mode != REGULAR ||
                !(inode = inode_at(tx, ino, false)))
                return -1;
        } else if (mode != REGULAR) {
            return -1;
        }
    }
    modified(tx, inode);
    if (op == EXT2_TOUCH) {
        inode_time(tx, inode, 8, 140);
        return 0;
    }
    uint8_t old[100];
    memcpy(old, inode, sizeof(old));
    if (build_map(tx, inode, size))
        return -1;
    return release_map(tx, old, 0);
}

int ext2_modify(ext2_volume_t *fs, ext2_operation_t op, uint32_t dir, const char *name,
                const uint8_t *data, uint32_t size, uint32_t destination) {
    if (!fs->writable || (unsigned)op > EXT2_SYMLINK || !visible_name((const uint8_t *)name, strlen(name)) ||
        (op == EXT2_MOVE && data && !visible_name(data, strlen((const char *)data))) ||
        (size && (!data || (op != EXT2_SAVE && op != EXT2_SYMLINK))) ||
        (op == EXT2_SYMLINK && (!size || size >= fs->block_size || memchr(data, 0, size))))
        return -1;
    qk_time_t now;
    if (qk_get_time(&now))
        return -1;
    struct tm tm = {.tm_year = now.year - 1900, .tm_mon = now.month - 1, .tm_mday = now.day,
                    .tm_hour = now.hour, .tm_min = now.minute, .tm_sec = now.second};
    time_t seconds = timegm(&tm);
    if (seconds < 0)
        return -1;
    transaction_t tx = {.fs = fs, .first = fs->block_size == 1024,
                        .groups = fs->inodes / fs->inodes_per_group,
                        .now = seconds > INT32_MAX ? INT32_MAX : (uint32_t)seconds};
    tx.next_block = tx.first;
    int result = -1;
    uint8_t *super = edit(&tx, tx.first);
    if (super) {
        tx.sb = super + 1024 % fs->block_size;
        if (u16(tx.sb + 56) == 0xef53 && u16(tx.sb + 58) == 1 &&
            u32(tx.sb + 12) <= fs->blocks && u32(tx.sb + 16) <= fs->inodes &&
            !prepare(&tx, op, dir, name, data, size, destination))
            result = commit(&tx, data, size);
    }
    while (tx.changes) {
        change_t *c = tx.changes;
        tx.changes = c->next;
        free(c);
    }
    free(tx.data_blocks);
    return result;
}
