#include "ext2_internal.h"
#include "user/runtime/libapi.h"
#include <stdlib.h>
#include <time.h>

static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, sizeof(v)); }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, sizeof(v)); }

typedef struct change {
    struct change *next;
    uint32_t block;
    bool written;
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

static uint8_t *edit(transaction_t *tx, uint32_t block) {
    uint32_t size = tx->fs->block_size;
    if (block >= tx->fs->blocks)
        return NULL;
    for (change_t *c = tx->changes; c; c = c->next)
        if (c->block == block)
            return c->bytes;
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
    c->written = false;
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
    uint8_t *inode, *entry, *previous, *space;
} directory_t;

static uint32_t record_size(uint32_t len) {
    return (8 + len + 3) & ~3u;
}

static int scan(transaction_t *tx, directory_t *dir, uint32_t ino, const char *name) {
    const ext2_volume_t *fs = tx->fs;
    uint8_t *inode = inode_at(tx, ino, false);
    if (!inode || (u16(inode) & TYPE_MASK) != DIRECTORY || u16(inode + 26) < 2)
        return -1;
    uint32_t size = u32(inode + 4), len = strlen(name);
    if (!size || size % fs->block_size || size > 12 * fs->block_size ||
        u32(inode + 28) != size / SECTOR)
        return -1;
    *dir = (directory_t){.ino = ino, .inode = inode};
    for (uint32_t i = 0; i < 15; i++) {
        uint32_t block = u32(inode + 40 + i * 4);
        if (i >= size / fs->block_size) {
            if (block)
                return -1;
            continue;
        }
        group_t g;
        if (data_group(tx, block, &g))
            return -1;
        for (uint32_t j = 0; j < i; j++)
            if (block == u32(inode + 40 + j * 4))
                return -1;
        uint8_t *buf = edit(tx, block);
        if (!buf)
            return -1;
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
                      const char *name, bool directory) {
    size_t len = strlen(name);
    memset(p, 0, rec);
    put32(p, ino);
    put16(p + 4, rec);
    p[6] = len;
    p[7] = fs->filetype ? (directory ? 2 : 1) : 0;
    memcpy(p + 8, name, len);
}

static uint8_t *grow_directory(transaction_t *tx, uint8_t *inode) {
    uint32_t size = tx->fs->block_size, index = u32(inode + 4) / size;
    if (index >= 12)
        return NULL;
    uint32_t block = allocate(tx, false);
    if (!block)
        return NULL;
    put32(inode + 40 + 4 * index, block);
    put32(inode + 4, (index + 1) * size);
    put32(inode + 28, (index + 1) * size / SECTOR);
    return edit(tx, block);
}

static int insert(transaction_t *tx, directory_t *dir, const char *name, uint32_t ino, bool is_dir) {
    uint8_t *p = dir->space;
    uint32_t rec = tx->fs->block_size;
    if (!p) {
        p = grow_directory(tx, dir->inode);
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
    set_entry(tx->fs, p, ino, rec, name, is_dir);
    return 0;
}

static int new_directory(transaction_t *tx, directory_t *parent, uint32_t ino, uint8_t *inode) {
    group_t g;
    if (group_info(tx, (ino - 1) / tx->fs->inodes_per_group, &g) ||
        u16(g.desc + 16) >= tx->fs->inodes_per_group || u16(parent->inode + 26) >= 32000)
        return -1;
    uint8_t *buf = grow_directory(tx, inode);
    if (!buf)
        return -1;
    set_entry(tx->fs, buf, ino, 12, ".", true);
    set_entry(tx->fs, buf + 12, parent->ino, tx->fs->block_size - 12, "..", true);
    put16(inode, DIRECTORY | 0755);
    put16(inode + 26, 2);
    put16(parent->inode + 26, u16(parent->inode + 26) + 1);
    put16(g.desc + 16, u16(g.desc + 16) + 1);
    return 0;
}

static int build_map(transaction_t *tx, uint8_t *inode, uint32_t size) {
    uint32_t bs = tx->fs->block_size, n = bs / 4;
    tx->count = size / bs + (size % bs != 0);
    if (tx->count > 12 + n + n * n)
        return -1;
    if (tx->count && !(tx->data_blocks = malloc(tx->count * sizeof(uint32_t))))
        return -1;
    uint8_t *leaf = inode + 40, *root = NULL;
    uint32_t allocated = 0;
    memset(leaf, 0, 60);
    for (uint32_t i = 0; i < tx->count; i++) {
        uint32_t index = i < 12 ? i : (i - 12) % n;
        if (i >= 12 && !index) {
            uint8_t *slot = inode + 40 + 12 * 4;
            if (i >= 12 + n) {
                if (!root) {
                    uint32_t block = allocate(tx, false);
                    if (!block || !(root = edit(tx, block)))
                        return -1;
                    memset(root, 0, bs);
                    put32(slot + 4, block);
                    allocated++;
                }
                slot = root + 4 * ((i - 12 - n) / n);
            }
            uint32_t block = allocate(tx, false);
            if (!block || !(leaf = edit(tx, block)))
                return -1;
            memset(leaf, 0, bs);
            put32(slot, block);
            allocated++;
        }
        uint32_t block = allocate(tx, false);
        if (!block)
            return -1;
        tx->data_blocks[i] = block;
        put32(leaf + 4 * index, block);
        allocated++;
    }
    put32(inode + 4, size);
    put32(inode + 28, allocated * (bs / SECTOR));
    return 0;
}

static int release_tree(transaction_t *tx, uint32_t block, unsigned depth, uint32_t *remaining) {
    if (!block)
        return 0;
    group_t g;
    for (change_t *c = tx->changes; c; c = c->next)
        if (c->block == block)
            return -1;
    if (!*remaining || data_group(tx, block, &g) || mark(tx, &g, false, block - g.start, false))
        return -1;
    (*remaining)--;
    if (depth) {
        uint8_t *map = edit(tx, block);
        if (!map)
            return -1;
        for (uint32_t j = 0; j < tx->fs->block_size; j += 4)
            if (release_tree(tx, u32(map + j), depth - 1, remaining))
                return -1;
    }
    return 0;
}

static int release_map(transaction_t *tx, const uint8_t *old) {
    uint32_t sectors = u32(old + 28), per_block = tx->fs->block_size / SECTOR;
    if (sectors % per_block || u32(old + 40 + 14 * 4))
        return -1;
    uint32_t remaining = sectors / per_block;
    for (unsigned i = 0; i < 14; i++)
        if (release_tree(tx, u32(old + 40 + i * 4), i < 12 ? 0 : i - 11, &remaining))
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

static int prepare(transaction_t *tx, ext2_operation_t op, uint32_t dir, const char *name,
                   uint32_t size, uint32_t destination) {
    directory_t parent;
    if (scan(tx, &parent, dir, name))
        return -1;
    uint32_t ino;
    uint8_t *inode;
    if (parent.entry) {
        ino = u32(parent.entry);
        inode = inode_at(tx, ino, false);
        if (op == EXT2_MKDIR || !inode || (u16(inode) & TYPE_MASK) != REGULAR ||
            u16(inode + 26) != 1 || (parent.entry[7] && parent.entry[7] != 1))
            return -1;
    } else {
        if (op == EXT2_UNLINK || op == EXT2_MOVE)
            return -1;
        ino = allocate(tx, true);
        if (!ino || !(inode = inode_at(tx, ino, true)) ||
            insert(tx, &parent, name, ino, op == EXT2_MKDIR))
            return -1;
        modified(tx, parent.inode);
        put16(inode, REGULAR | 0644);
        put16(inode + 26, 1);
    }

    if (op == EXT2_MOVE || op == EXT2_UNLINK) {
        if (op == EXT2_MOVE) {
            directory_t dest;
            if (dir == destination || scan(tx, &dest, destination, name) || dest.entry ||
                insert(tx, &dest, name, ino, false))
                return -1;
            modified(tx, dest.inode);
            inode_time(tx, inode, 12, 132);
        } else {
            group_t g;
            uint32_t per_group = tx->fs->inodes_per_group;
            if (release_map(tx, inode) || group_info(tx, (ino - 1) / per_group, &g) ||
                mark(tx, &g, true, (ino - 1) % per_group, false))
                return -1;
            put16(inode + 26, 0);
            put32(inode + 20, tx->now < tx->fs->inodes ? tx->fs->inodes : tx->now);
        }
        uint16_t rec = u16(parent.entry + 4);
        if (parent.previous) {
            put16(parent.previous + 4, u16(parent.previous + 4) + rec);
            memset(parent.entry, 0, rec);
        } else {
            memset(parent.entry, 0, rec);
            put16(parent.entry + 4, rec);
        }
        modified(tx, parent.inode);
        return 0;
    }

    modified(tx, inode);
    if (op == EXT2_MKDIR)
        return new_directory(tx, &parent, ino, inode);
    if (op == EXT2_TOUCH) {
        inode_time(tx, inode, 8, 140);
        return 0;
    }
    uint8_t old[100];
    memcpy(old, inode, sizeof(old));
    if (build_map(tx, inode, size))
        return -1;
    return release_map(tx, old);
}

int ext2_modify(ext2_volume_t *fs, ext2_operation_t op, uint32_t dir, const char *name,
                const uint8_t *data, uint32_t size, uint32_t destination) {
    if (!fs->writable || (unsigned)op > EXT2_MOVE || !visible_name((const uint8_t *)name, strlen(name)) ||
        (size && (!data || op != EXT2_SAVE)))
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
            !prepare(&tx, op, dir, name, size, destination))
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
