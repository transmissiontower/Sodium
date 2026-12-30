#include "user/servers/storage/fat.h"
#include "ext2.h"
#include "abi/ipc.h"
#include "abi/partition.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "user/runtime/libapi.h"
static int send_directory_reply(int pid, message_t *reply) {
    uint32_t started = qk_get_uptime();
    for (;;) {
        int status = qk_sys_ipc_send(pid, reply);
        if (status != IPC_ERR_QUEUE_FULL) return status;
        if ((uint32_t)(qk_get_uptime() - started) >= 5000) return -1;
        qk_yield();
    }
}

typedef struct {
    uint16_t bytes_per_sector;
    uint8_t sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t fat_count;
    uint8_t active_fat;
    bool mirror_fats;
    uint16_t dir_entry_count;
    uint32_t sectors_per_fat;
    uint32_t bytes_per_cluster;
} fat_info_t;
static fat_info_t fat;
static uint32_t fat_start_lba;
static uint32_t root_dir_lba;
static uint32_t root_sectors;
static uint32_t data_start_lba;
static uint32_t data_cluster_count;
static uint32_t fat_cached_sector = 0xFFFFFFFFu;
static uint8_t fat_cache_buf[512];
static int fat_cache_dirty = 0;
static uint32_t fat_next_free_hint = 2;
static int current_disk_idx = -1;
static bool is_ext2;
static bool partition_read_only;
static ext2_volume_t ext2;
static uint32_t current_partition_lba;
static uint32_t current_partition_size;
static int is_fat32 = 0;
static uint32_t root_cluster = 0;
#define MAX_DISKS 8
static bool write_failed[MAX_DISKS];
static int disk_mounted[MAX_DISKS] = {1, 1, 1, 1, 1, 1, 1, 1};
#define FAT_EOC_VAL (is_fat32 ? 0x0FFFFFFFu : 0xFFFFu)
#define FAT_IS_EOC(c) (is_fat32 ? ((c) >= 0x0FFFFFF8u) : ((c) >= 0xFFF8u))
#define FAT_BAD_CLUSTER 0xFFFFFFFFu
#define FAT32_EXT_FLAGS_OFFSET 40
#define FAT32_MIRROR_DISABLED 0x80u
#define FAT32_ACTIVE_FAT_MASK 0x0Fu
static inline uint32_t entry_cluster(const fat_dir_entry_t *e) {
    if (is_fat32)
        return ((uint32_t)e->first_cluster_high << 16) | e->first_cluster_low;
    return e->first_cluster_low;
}
typedef struct {
    int active;
    int sender_pid;
    uint64_t last_activity;
    int disk_idx;
    uint32_t dir_cluster;
    uint32_t expected_size;
    uint32_t received_size;
    char filename[QK_NAME_SIZE];
    uint8_t *buffer;
} save_session_t;
static save_session_t save_session;
static void reset_save_session(void) {
    if (save_session.buffer) {
        free(save_session.buffer);
    }
    memset(&save_session, 0, sizeof(save_session));
}
static int within_partition(uint32_t lba, uint32_t count) {
    return lba <= current_partition_size && count <= current_partition_size - lba;
}

static int virtio_read_sectors(uint32_t lba, uint32_t count, uint8_t *buffer) {
    if (!within_partition(lba, count))
        return -1;
    uint32_t done = 0;
    while (done < count) {
        uint32_t chunk = count - done;
        if (chunk > 128)
            chunk = 128;
        int r = qk_disk_read(current_disk_idx, current_partition_lba + lba + done, chunk,
                             buffer + done * 512);
        if (r != 0)
            return r;
        done += chunk;
    }
    return 0;
}
static int storage_read_sector(uint32_t lba, uint8_t *buffer) {
    if (!within_partition(lba, 1))
        return -1;
    return qk_disk_read(current_disk_idx, current_partition_lba + lba, 1, buffer);
}
static int storage_write_sector(uint32_t lba, uint8_t *buffer) {
    if (!within_partition(lba, 1))
        return -1;
    return qk_disk_write(current_disk_idx, current_partition_lba + lba, 1, buffer);
}
static int storage_write_sectors(uint32_t lba, uint8_t count, const uint8_t *buffer) {
    if (count == 0)
        return 0;
    if (!within_partition(lba, count))
        return -1;
    return qk_disk_write(current_disk_idx, current_partition_lba + lba, count, buffer);
}

#define DISK_SECTOR_SIZE 512u
#define GPT_ENTRY_SIZE 128u
#define GPT_MAX_ENTRIES 128u

typedef struct {
    uint32_t start;
    uint32_t size;
    bool ext2;
    bool read_only;
} volume_t;

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t *p) {
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static uint32_t gpt_crc32(uint32_t crc, const uint8_t *data, uint32_t count) {
    while (count--) {
        crc ^= *data++;
        for (unsigned bit = 0; bit < 8; bit++) {
            uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}

static uint32_t fat_volume_sectors(const uint8_t *sector, uint32_t *clusters_out) {
    const fat_boot_sector_t *bpb = (const fat_boot_sector_t *)sector;
    uint32_t total = bpb->total_sectors_small ? bpb->total_sectors_small : bpb->total_sectors_large;
    uint32_t cluster = bpb->sectors_per_cluster;
    uint32_t fat_sectors = bpb->sectors_per_fat;
    bool fat32 = fat_sectors == 0;
    if (fat32)
        fat_sectors = read_le32(sector + 36);
    uint32_t root_size = (bpb->dir_entry_count * 32u + DISK_SECTOR_SIZE - 1) / DISK_SECTOR_SIZE;
    uint64_t metadata = (uint64_t)fat_sectors * bpb->fat_count + bpb->reserved_sectors + root_size;

    if (sector[510] != 0x55 || sector[511] != 0xAA ||
        bpb->bytes_per_sector != DISK_SECTOR_SIZE || !cluster || (cluster & (cluster - 1)) ||
        cluster > 128 || !bpb->reserved_sectors || !bpb->fat_count || !fat_sectors ||
        metadata >= total)
        return 0;
    uint32_t clusters = (total - (uint32_t)metadata) / cluster;
    uint64_t fat_entries = (uint64_t)fat_sectors * DISK_SECTOR_SIZE / (fat32 ? 4u : 2u);
    if (clusters < 4085 || fat_entries < (uint64_t)clusters + 2)
        return 0;
    if (fat32) {
        uint8_t flags = sector[FAT32_EXT_FLAGS_OFFSET];
        if ((flags & FAT32_MIRROR_DISABLED) && (flags & FAT32_ACTIVE_FAT_MASK) >= bpb->fat_count)
            return 0;
        uint32_t root = read_le32(sector + 44);
        if (bpb->dir_entry_count || clusters < 65525 || clusters > 0x0FFFFFEEu ||
            root < 2 || root - 2 >= clusters)
            return 0;
    } else if (!bpb->dir_entry_count || clusters >= 65525) {
        return 0;
    }
    if (clusters_out)
        *clusters_out = clusters;
    return total;
}

static int read_partition_bpb(int disk_idx, uint8_t *sector, volume_t *volume,
                              uint32_t start, uint64_t limit) {
    if (qk_disk_read(disk_idx, start, 1, sector) != 0)
        return -1;
    uint32_t size = fat_volume_sectors(sector, 0);
    if (!size || size > limit)
        return -1;
    *volume = (volume_t){.start = start, .size = size};
    return 0;
}

static int read_gpt_volume(int disk_idx, uint8_t *sector, volume_t *volume,
                           uint32_t header_lba, uint64_t capacity) {
    if (qk_disk_read(disk_idx, header_lba, 1, sector) != 0 || memcmp(sector, "EFI PART", 8) != 0)
        return -1;

    uint32_t header_size = read_le32(sector + 12);
    uint32_t header_crc = read_le32(sector + 16);
    uint64_t first_usable = read_le64(sector + 40);
    uint64_t last_usable = read_le64(sector + 48);
    uint64_t entries_lba = read_le64(sector + 72);
    uint32_t entry_count = read_le32(sector + 80);
    uint32_t entry_size = read_le32(sector + 84);
    uint32_t entries_crc = read_le32(sector + 88);

    if (header_size < 92 || header_size > DISK_SECTOR_SIZE ||
        read_le64(sector + 24) != header_lba ||
        read_le64(sector + 32) != (header_lba == 1 ? capacity - 1 : 1) ||
        first_usable > last_usable || last_usable >= capacity ||
        (first_usable <= header_lba && header_lba <= last_usable) ||
        !entry_count || entry_count > GPT_MAX_ENTRIES || entry_size != GPT_ENTRY_SIZE)
        return -1;

    memset(sector + 16, 0, 4);
    if (~gpt_crc32(UINT32_MAX, sector, header_size) != header_crc)
        return -1;

    uint32_t entries_per_sector = DISK_SECTOR_SIZE / GPT_ENTRY_SIZE;
    uint32_t table_sectors = (entry_count + entries_per_sector - 1) / entries_per_sector;
    if (capacity <= 2u * table_sectors + 3 || first_usable < 2u + table_sectors ||
        last_usable >= capacity - table_sectors - 1 ||
        entries_lba < 2 || entries_lba >= capacity || table_sectors > capacity - entries_lba ||
        (entries_lba <= header_lba && header_lba < entries_lba + table_sectors) ||
        !(entries_lba + table_sectors <= first_usable || entries_lba > last_usable))
        return -1;

    static const uint8_t basic_data[16] = {0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44,
                                           0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7};
    static const uint8_t efi_system[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                                           0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
    static const uint8_t unused[16] = {0};
    volume_t partitions[GPT_MAX_ENTRIES];
    bool fat_candidate[GPT_MAX_ENTRIES];
    uint32_t count = 0;
    int root = -1;
    uint32_t crc = UINT32_MAX;
    for (uint32_t index = 0; index < entry_count;) {
        if (qk_disk_read(disk_idx, (uint32_t)(entries_lba + index / entries_per_sector), 1, sector) != 0)
            return -1;
        for (uint32_t offset = 0; index < entry_count && offset < DISK_SECTOR_SIZE;
             index++, offset += GPT_ENTRY_SIZE) {
            const uint8_t *entry = sector + offset;
            crc = gpt_crc32(crc, entry, GPT_ENTRY_SIZE);
            if (!memcmp(entry, unused, 16))
                continue;
            uint64_t start = read_le64(entry + 32);
            uint64_t end = read_le64(entry + 40);
            if (start < first_usable || end < start || end > last_usable)
                return -1;
            for (uint32_t i = 0; i < count; ++i) {
                const volume_t *p = &partitions[i];
                if (start < (uint64_t)p->start + p->size && end >= p->start)
                    return -1;
            }
            bool system = !memcmp(entry, gpt_arm64_root, 16);
            if (system) {
                if (root >= 0)
                    return -1;
                root = (int)count;
            }
            partitions[count] = (volume_t){.start = (uint32_t)start,
                                           .size = (uint32_t)(end - start + 1),
                                           .ext2 = system,
                                           .read_only = (read_le64(entry + 48) >> 60) & 1};
            fat_candidate[count++] = !memcmp(entry, basic_data, 16) || !memcmp(entry, efi_system, 16);
        }
    }
    if (~crc != entries_crc)
        return -1;
    // If a root is declared, never expose the boot FAT as a writable fallback.
    if (root >= 0) {
        *volume = partitions[root];
        return 0;
    }
    for (uint32_t i = 0; i < count; i++) {
        const volume_t *p = &partitions[i];
        if (fat_candidate[i] && !read_partition_bpb(disk_idx, sector, volume, p->start, p->size)) {
            volume->read_only = p->read_only;
            return 0;
        }
    }
    return -1;
}

static int find_volume(int disk_idx, uint8_t *sector, volume_t *volume) {
    disk_info_t info;
    if (qk_disk_info(disk_idx, &info) != 0 || info.sector_size != DISK_SECTOR_SIZE)
        return -1;
    uint64_t capacity = ((uint64_t)info.capacity_hi << 32) | info.capacity_lo;
    if (!capacity || capacity > (uint64_t)UINT32_MAX + 1 ||
        qk_disk_read(disk_idx, 0, 1, sector) != 0)
        return -1;
    if (sector[510] != 0x55 || sector[511] != 0xAA) {
        if (!disk_idx || info.capacity_hi)
            return -1;
        *volume = (volume_t){.size = info.capacity_lo, .ext2 = true};
        return 0;
    }

    // Accept existing DOS-partitioned FAT images alongside GPT and whole-disk FAT.
    volume_t legacy[4];
    uint32_t legacy_count = 0;
    for (unsigned i = 0; i < 4; i++) {
        const uint8_t *entry = sector + 446 + i * 16;
        uint8_t type = entry[4];
        if (type == 0xEE && read_le32(entry + 8) == 1 && read_le32(entry + 12)) {
            if (capacity > 2 && read_gpt_volume(disk_idx, sector, volume, 1, capacity) == 0)
                return 0;
            if (capacity > 2)
                return read_gpt_volume(disk_idx, sector, volume, (uint32_t)(capacity - 1), capacity);
            return -1;
        }
        if (type != 0x04 && type != 0x06 && type != 0x0B && type != 0x0C &&
            type != 0x0E && type != 0x1B && type != 0x1C)
            continue;
        uint32_t start = read_le32(entry + 8);
        uint32_t count = read_le32(entry + 12);
        if (start && start < capacity && count && count <= capacity - start)
            legacy[legacy_count++] = (volume_t){.start = start, .size = count};
    }
    // A protective MBR takes precedence even if its boot code looks like a FAT BPB.
    uint32_t size = fat_volume_sectors(sector, 0);
    if (size && size <= capacity) {
        *volume = (volume_t){.start = 0, .size = size};
        return 0;
    }

    for (uint32_t i = 0; i < legacy_count; i++) {
        if (read_partition_bpb(disk_idx, sector, volume, legacy[i].start, legacy[i].size) == 0)
            return 0;
    }
    if (disk_idx && !legacy_count && !info.capacity_hi) {
        *volume = (volume_t){.size = info.capacity_lo, .ext2 = true};
        return 0;
    }
    return -1;
}

static int fat_find_entry_in_dir(uint32_t dir_cluster, const char *fat_name,
                                 fat_dir_entry_t *out_entry);

static uint8_t lfn_checksum(const char *short_name_11) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++)
        sum = ((sum & 1) ? 0x80 : 0) + (sum >> 1) + (uint8_t)short_name_11[i];
    return sum;
}

// Keep partial, unsupported or malformed long names from aliasing a prefix.
// A valid chain runs from LAST|n down to 1 and belongs to the next short name.
#define FAT_LONG_NAME_MAX (4 * 13)
typedef struct {
    char text[FAT_LONG_NAME_MAX + 1];
    uint8_t checksum, remaining;
    bool active;
} fat_long_name_t;

static void lfn_part(fat_long_name_t *name, const fat_lfn_entry_t *part) {
    unsigned seq = part->sequence & 0x3f;
    if (part->sequence & 0x40)
        *name = (fat_long_name_t){.active = true, .remaining = seq, .checksum = part->checksum};
    if (!name->active || !seq || seq > 4 || seq != name->remaining ||
        name->checksum != part->checksum || (part->sequence & 0x80)) {
        name->active = false;
        return;
    }
    name->remaining--;
    const uint8_t *pieces[] = {part->name1, part->name2, part->name3};
    const int lengths[] = {5, 6, 2};
    unsigned pos = (seq - 1) * 13;
    bool ended = false;
    for (int p = 0; p < 3; p++) {
        for (int i = 0; i < lengths[p]; i++) {
            uint16_t ch = pieces[p][2 * i] | (pieces[p][2 * i + 1] << 8);
            if (!ch || ch == 0xffff) {
                if (!(part->sequence & 0x40))
                    name->active = false;
                ended = true;
            } else if (ended || ch < 32 || ch > 126 || ch == '/') {
                name->active = false;
            } else {
                name->text[pos++] = (char)ch;
            }
        }
    }
}

static bool lfn_complete(const fat_long_name_t *name, const fat_dir_entry_t *entry) {
    return name->active && !name->remaining && name->text[0] &&
           name->checksum == lfn_checksum((const char *)entry->filename);
}

static void lfn_build_entry(fat_lfn_entry_t *lfn, int seq_num, int is_last, const char *long_name,
                            int name_len, uint8_t chksum) {
    memset(lfn, 0xFF, 32);
    lfn->sequence = (uint8_t)seq_num;
    if (is_last)
        lfn->sequence |= 0x40;
    lfn->attributes = 0x0F;
    lfn->type = 0x00;
    lfn->checksum = chksum;
    lfn->first_cluster = 0x0000;

    int base = (seq_num - 1) * 13;
    uint8_t *parts[] = {lfn->name1, lfn->name2, lfn->name3};
    const int lens[] = {5, 6, 2};
    int pos = base;
    for (int p = 0; p < 3; p++) {
        for (int i = 0; i < lens[p]; i++) {
            uint16_t ch;
            if (pos < name_len)
                ch = (uint8_t)long_name[pos];
            else if (pos == name_len)
                ch = 0x0000;
            else
                ch = 0xFFFF;
            parts[p][i * 2] = (uint8_t)(ch & 0xFF);
            parts[p][i * 2 + 1] = (uint8_t)(ch >> 8);
            pos++;
        }
    }
}

static bool fits_short_name(const char *name) {
    const char *dot = strchr(name, '.');
    size_t base = dot ? (size_t)(dot - name) : strlen(name);
    return base && base <= 8 && !strchr(name, ' ') &&
           (!dot || (dot[1] && strlen(dot + 1) <= 3 && !strchr(dot + 1, '.')));
}

static bool needs_lfn(const char *name) {
    if (!fits_short_name(name))
        return true;
    for (; *name; name++)
        if (*name >= 'a' && *name <= 'z')
            return true;
    return false;
}

static int generate_short_name(const char *long_name, uint32_t dir_cluster, char *out_11) {
    memset(out_11, ' ', 11);
    int len = strlen(long_name);
    int dot_pos = -1;
    for (int i = len - 1; i >= 0; i--)
        if (long_name[i] == '.') {
            dot_pos = i;
            break;
        }

    int base_end = (dot_pos >= 0) ? dot_pos : len;
    int bi = 0;
    for (int i = 0; i < base_end && bi < 6; i++) {
        char c = long_name[i];
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (c == ' ' || c == '+' || c == ',' || c == ';' || c == '=' || c == '[' || c == ']')
            c = '_';
        if (c != '.')
            out_11[bi++] = c;
    }

    if (dot_pos >= 0) {
        int ei = 0;
        for (int i = dot_pos + 1; i < len && ei < 3; i++) {
            char c = long_name[i];
            if (c >= 'a' && c <= 'z')
                c -= 32;
            out_11[8 + ei++] = c;
        }
    }

    for (int n = 1; n <= 9; n++) {
        out_11[6] = '~';
        out_11[7] = '0' + n;
        fat_dir_entry_t tmp;
        int lookup = fat_find_entry_in_dir(dir_cluster, out_11, &tmp);
        if (lookup == -1)
            return 0;
        if (lookup != 0)
            return -1;
    }
    return -1;
}

void to_fat_name(const char *src, char *dest) {
    memset(dest, ' ', 11);
    int i = 0, j = 0;
    while (src[i] && src[i] != '.') {
        if (j < 8) {
            char c = src[i];
            if (c >= 'a' && c <= 'z')
                c -= 32;
            dest[j++] = c;
        }
        i++;
    }
    if (src[i] == '.') {
        i++;
        j = 8;
        while (src[i]) {
            if (j < 11) {
                char c = src[i];
                if (c >= 'a' && c <= 'z')
                    c -= 32;
                dest[j++] = c;
            }
            i++;
        }
    }
}
static int fat_cache_flush(void) {
    if (!fat_cache_dirty)
        return 0;

    // Write secondary copies before publishing the corresponding primary sector.
    if (fat.mirror_fats) {
        for (uint32_t copy = fat.fat_count - 1; copy > 0; copy--) {
            uint32_t lba = fat_start_lba + copy * fat.sectors_per_fat + fat_cached_sector;
            if (storage_write_sector(lba, fat_cache_buf) != 0)
                return -1;
        }
    }
    uint32_t lba = fat_start_lba + fat.active_fat * fat.sectors_per_fat + fat_cached_sector;
    if (storage_write_sector(lba, fat_cache_buf) != 0)
        return -1;
    fat_cache_dirty = 0;
    return 0;
}

static int fat_cache_load(uint32_t sector) {
    if (fat_cached_sector == sector)
        return 0;
    if (fat_cache_flush() != 0)
        return -1;
    fat_cached_sector = UINT32_MAX;
    uint32_t lba = fat_start_lba + fat.active_fat * fat.sectors_per_fat + sector;
    if (storage_read_sector(lba, fat_cache_buf) != 0)
        return -1;
    fat_cached_sector = sector;
    return 0;
}
static bool valid_cluster(uint32_t cluster) {
    return cluster >= 2 && cluster - 2 < data_cluster_count;
}

static uint32_t cluster_to_lba(uint32_t cluster) {
    if (!valid_cluster(cluster))
        return UINT32_MAX;
    return data_start_lba + (cluster - 2) * fat.sectors_per_cluster;
}

static uint32_t fat_get_entry(uint32_t cluster) {
    if (!valid_cluster(cluster))
        return FAT_EOC_VAL;
    uint32_t byte_offset = cluster * (is_fat32 ? 4u : 2u);
    if (fat_cache_load(byte_offset / fat.bytes_per_sector) != 0)
        return FAT_BAD_CLUSTER;
    uint32_t offset = byte_offset % fat.bytes_per_sector;
    if (is_fat32)
        return *(uint32_t *)&fat_cache_buf[offset] & 0x0FFFFFFFu;
    return *(uint16_t *)&fat_cache_buf[offset];
}
static uint8_t *fat_read_file_server(uint32_t cluster, uint32_t size) {
    if (!size || size > UINT32_MAX - fat.bytes_per_cluster - DISK_SECTOR_SIZE)
        return 0;
    uint32_t alloc_size = size + fat.bytes_per_cluster + DISK_SECTOR_SIZE;
    uint8_t *data = malloc(alloc_size);
    if (!data)
        return 0;

    uint32_t read = 0;
    while (valid_cluster(cluster) && read < size) {
        uint32_t lba = cluster_to_lba(cluster);
        uint32_t run_clusters = 1;
        uint32_t left = size - read;
        uint32_t needed = (left - 1) / fat.bytes_per_cluster + 1;
        uint32_t next = fat_get_entry(cluster);
        while (run_clusters < needed && valid_cluster(next) && next == cluster + 1) {
            run_clusters++;
            cluster = next;
            next = fat_get_entry(cluster);
        }
        if (virtio_read_sectors(lba, run_clusters * fat.sectors_per_cluster, data + read) != 0)
            break;
        uint64_t run_bytes = (uint64_t)run_clusters * fat.bytes_per_cluster;
        read += left < run_bytes ? left : (uint32_t)run_bytes;
        cluster = next;
    }
    if (read == size)
        return data;
    free(data);
    return 0;
}
#define DIR_BULK_MAX_SECTORS 32
static uint8_t dir_bulk_buf[DIR_BULK_MAX_SECTORS * 512];
static int fat_find_entry_in_dir(uint32_t dir_cluster, const char *fat_name,
                                 fat_dir_entry_t *out_entry) {
    if (is_fat32 && dir_cluster == 0)
        dir_cluster = root_cluster;
    uint32_t lba = (!is_fat32 && dir_cluster == 0)
                       ? root_dir_lba
                       : cluster_to_lba(dir_cluster);
    uint32_t scnt = (!is_fat32 && dir_cluster == 0) ? root_sectors : fat.sectors_per_cluster;
    if (scnt > DIR_BULK_MAX_SECTORS)
        scnt = DIR_BULK_MAX_SECTORS;
    if (virtio_read_sectors(lba, scnt, dir_bulk_buf) != 0)
        return -2;
    fat_dir_entry_t *e = (fat_dir_entry_t *)dir_bulk_buf;
    uint32_t total_entries = scnt * 16;
    for (uint32_t i = 0; i < total_entries; i++) {
        if ((uint8_t)e[i].filename[0] == 0)
            return -1;
        if ((uint8_t)e[i].filename[0] == 0xE5)
            continue;
        if (memcmp(e[i].filename, fat_name, 11) == 0) {
            if (out_entry)
                memcpy(out_entry, &e[i], sizeof(fat_dir_entry_t));
            return 0;
        }
    }
    return -1;
}

static int fat_find_entry_lfn(uint32_t dir_cluster, const char *name, fat_dir_entry_t *out_entry,
                              uint32_t *out_lba, int *out_index) {
    if (is_fat32 && dir_cluster == 0)
        dir_cluster = root_cluster;
    int fat16_root = (!is_fat32 && dir_cluster == 0);
    fat_long_name_t lfn = {0};
    uint32_t cur_cluster = dir_cluster;
    for (uint32_t remaining = data_cluster_count; remaining > 0; remaining--) {
        uint32_t lba = fat16_root ? root_dir_lba
                                  : cluster_to_lba(cur_cluster);
        uint32_t scnt = fat16_root ? root_sectors : fat.sectors_per_cluster;
        if (scnt > DIR_BULK_MAX_SECTORS)
            scnt = DIR_BULK_MAX_SECTORS;
        if (virtio_read_sectors(lba, scnt, dir_bulk_buf) != 0)
            return -2;
        fat_dir_entry_t *e = (fat_dir_entry_t *)dir_bulk_buf;
        uint32_t total_entries = scnt * 16;

        for (uint32_t i = 0; i < total_entries; i++) {
            uint8_t fc = (uint8_t)e[i].filename[0];
            if (fc == 0)
                return -1;
            if (fc == 0xE5) {
                lfn.active = false;
                continue;
            }
            if ((e[i].attributes & 0x0F) == 0x0F) {
                lfn_part(&lfn, (const fat_lfn_entry_t *)&e[i]);
                continue;
            }
            if (e[i].attributes & 0x08) {
                lfn.active = false;
                continue;
            }
            if (lfn_complete(&lfn, &e[i])) {
                int match = 1;
                const char *a = name, *b = lfn.text;
                while (*a && *b) {
                    char ca = *a, cb = *b;
                    if (ca >= 'a' && ca <= 'z')
                        ca -= 32;
                    if (cb >= 'a' && cb <= 'z')
                        cb -= 32;
                    if (ca != cb) {
                        match = 0;
                        break;
                    }
                    a++;
                    b++;
                }
                if (*a || *b)
                    match = 0;
                if (match) {
                    if (out_entry)
                        memcpy(out_entry, &e[i], sizeof(fat_dir_entry_t));
                    if (out_lba)
                        *out_lba = lba + i / 16;
                    if (out_index)
                        *out_index = (int)(i % 16);
                    return 0;
                }
            }
            lfn.active = false;

            if (!fits_short_name(name))
                continue;
            char fat_n[11];
            to_fat_name(name, fat_n);
            if (memcmp(e[i].filename, fat_n, 11) == 0) {
                if (out_entry)
                    memcpy(out_entry, &e[i], sizeof(fat_dir_entry_t));
                if (out_lba)
                    *out_lba = lba + i / 16;
                if (out_index)
                    *out_index = (int)(i % 16);
                return 0;
            }
        }

        if (fat16_root)
            return -1;
        uint32_t next = fat_get_entry(cur_cluster);
        if (next == FAT_BAD_CLUSTER)
            return -2;
        if (FAT_IS_EOC(next))
            return -1;
        if (!valid_cluster(next))
            return -2;
        cur_cluster = next;
    }
    return -2;
}

static int fat_resolve_path(const char *path, uint32_t *out_dir_cluster, const char **leaf) {
    uint32_t cluster = 0;
    const char *p = path;
    if (*p == '/')
        p++;
    char seg[64];
    while (*p) {
        const char *start = p;
        int si = 0;
        while (*p && *p != '/') {
            if (si == FAT_LONG_NAME_MAX)
                return -1;
            seg[si++] = *p++;
        }
        seg[si] = 0;
        if (*p == '/') {
            fat_dir_entry_t entry;
            if (fat_find_entry_lfn(cluster, seg, &entry, 0, 0) != 0)
                return -1;
            if (!(entry.attributes & 0x10))
                return -1;
            cluster = entry_cluster(&entry);
            p++;
        } else {
            *out_dir_cluster = cluster;
            *leaf = start;
            return 0;
        }
    }
    return -1;
}
static int fat_set_entry(uint32_t cluster, uint32_t value) {
    if (!valid_cluster(cluster))
        return -1;
    uint32_t byte_offset = cluster * (is_fat32 ? 4u : 2u);
    if (fat_cache_load(byte_offset / fat.bytes_per_sector) != 0)
        return -1;
    uint32_t offset = byte_offset % fat.bytes_per_sector;
    if (is_fat32) {
        uint32_t old = *(uint32_t *)&fat_cache_buf[offset];
        *(uint32_t *)&fat_cache_buf[offset] = (old & 0xF0000000u) | (value & 0x0FFFFFFFu);
    } else {
        *(uint16_t *)&fat_cache_buf[offset] = (uint16_t)value;
    }
    fat_cache_dirty = 1;
    return 0;
}
static uint32_t fat_find_free_cluster(void) {
    uint32_t cluster = fat_next_free_hint;
    for (uint32_t scanned = 0; scanned < data_cluster_count; scanned++) {
        if (!valid_cluster(cluster))
            cluster = 2;
        uint32_t entry = fat_get_entry(cluster);
        if (entry == FAT_BAD_CLUSTER)
            return FAT_BAD_CLUSTER;
        if (entry == 0) {
            fat_next_free_hint = cluster + 1;
            return cluster;
        }
        cluster++;
    }
    return FAT_BAD_CLUSTER;
}
static int fat_free_chain(uint32_t cluster) {
    while (valid_cluster(cluster)) {
        uint32_t next = fat_get_entry(cluster);
        if (next == FAT_BAD_CLUSTER || fat_set_entry(cluster, 0) != 0)
            return -1;
        if (cluster < fat_next_free_hint)
            fat_next_free_hint = cluster;
        cluster = next;
    }
    return fat_cache_flush();
}
static int fat_allocate_chain(uint32_t size, uint32_t *out_first_cluster) {
    if (size == 0)
        return -1;
    uint32_t clusters_needed = (size - 1) / fat.bytes_per_cluster + 1;
    if (clusters_needed > data_cluster_count)
        return -1;

    uint32_t first = 0, prev = 0;
    for (uint32_t i = 0; i < clusters_needed; i++) {
        uint32_t cluster = fat_find_free_cluster();
        if (cluster == FAT_BAD_CLUSTER || fat_set_entry(cluster, FAT_EOC_VAL) != 0)
            goto fail;
        if (prev && fat_set_entry(prev, cluster) != 0) {
            fat_free_chain(cluster);
            goto fail;
        }
        if (!first)
            first = cluster;
        prev = cluster;
    }
    if (fat_cache_flush() != 0)
        goto fail;
    *out_first_cluster = first;
    return 0;

fail:
    if (first)
        fat_free_chain(first);
    return -1;
}
static int fat_zero_cluster(uint32_t cluster) {
    uint32_t lba = cluster_to_lba(cluster);
    if (lba == UINT32_MAX)
        return -1;
    const uint8_t zero[512] = {0};
    for (uint32_t i = 0; i < fat.sectors_per_cluster; i++) {
        if (storage_write_sectors(lba + i, 1, zero) != 0)
            return -1;
    }
    return 0;
}
static int fat_write_chain(uint32_t cluster, const uint8_t *data, uint32_t size) {
    uint32_t cluster_bytes = fat.bytes_per_cluster;
    uint8_t *buffer = malloc(cluster_bytes);
    if (!buffer)
        return -1;
    while (size && valid_cluster(cluster)) {
        uint32_t count = size < cluster_bytes ? size : cluster_bytes;
        memcpy(buffer, data, count);
        memset(buffer + count, 0, cluster_bytes - count);
        if (storage_write_sectors(cluster_to_lba(cluster), fat.sectors_per_cluster, buffer) != 0)
            break;
        size -= count;
        data += count;
        if (size)
            cluster = fat_get_entry(cluster);
    }
    free(buffer);
    return size ? -1 : 0;
}
static uint32_t dir_first_lba(uint32_t dir_cluster) {
    if (is_fat32 && dir_cluster == 0)
        dir_cluster = root_cluster;
    return (!is_fat32 && dir_cluster == 0) ? root_dir_lba : cluster_to_lba(dir_cluster);
}
static uint32_t dir_sector_count(uint32_t dir_cluster) {
    if (is_fat32 && dir_cluster == 0)
        dir_cluster = root_cluster;
    return (!is_fat32 && dir_cluster == 0) ? root_sectors : fat.sectors_per_cluster;
}
static int fat_find_free_entry_slot(uint32_t dir_cluster, uint32_t *out_lba, int *out_index) {
    uint32_t lba = dir_first_lba(dir_cluster);
    uint32_t scnt = dir_sector_count(dir_cluster);
    if (scnt > DIR_BULK_MAX_SECTORS)
        scnt = DIR_BULK_MAX_SECTORS;
    if (virtio_read_sectors(lba, scnt, dir_bulk_buf) != 0)
        return -1;
    fat_dir_entry_t *entries = (fat_dir_entry_t *)dir_bulk_buf;
    uint32_t total_entries = scnt * 16;
    for (uint32_t i = 0; i < total_entries; i++) {
        uint8_t first_char = (uint8_t)entries[i].filename[0];
        if (first_char == 0 || first_char == 0xE5) {
            if (out_lba)
                *out_lba = lba + (i / 16);
            if (out_index)
                *out_index = (int)(i % 16);
            return 0;
        }
    }
    return -1;
}

static int fat_find_free_entry_slots(uint32_t dir_cluster, int count, uint32_t *out_lba,
                                     int *out_index) {
    if (count <= 1)
        return fat_find_free_entry_slot(dir_cluster, out_lba, out_index);
    uint32_t lba = dir_first_lba(dir_cluster);
    uint32_t scnt = dir_sector_count(dir_cluster);
    if (scnt > DIR_BULK_MAX_SECTORS)
        scnt = DIR_BULK_MAX_SECTORS;
    if (virtio_read_sectors(lba, scnt, dir_bulk_buf) != 0)
        return -1;
    fat_dir_entry_t *entries = (fat_dir_entry_t *)dir_bulk_buf;
    uint32_t total = scnt * 16;
    int run = 0, run_start = 0;
    for (uint32_t i = 0; i < total; i++) {
        uint8_t fc = (uint8_t)entries[i].filename[0];
        if (fc == 0 || fc == 0xE5) {
            if (run == 0)
                run_start = (int)i;
            run++;
            if (run >= count) {
                if (out_lba)
                    *out_lba = lba + (run_start / 16);
                if (out_index)
                    *out_index = run_start % 16;
                return 0;
            }
        } else {
            run = 0;
        }
    }
    return -1;
}

static int fat_write_entry_at(uint32_t lba, int entry_index, const fat_dir_entry_t *entry) {
    uint8_t buf[512];
    if (storage_read_sector(lba, buf) != 0)
        return -1;
    fat_dir_entry_t *entries = (fat_dir_entry_t *)buf;
    entries[entry_index] = *entry;
    return storage_write_sector(lba, buf);
}
static void fat_fill_entry_name(fat_dir_entry_t *entry, const char *fat_name) {
    memcpy(entry->filename, fat_name, 8);
    memcpy(entry->ext, fat_name + 8, 3);
}
static int fat_save_file_to_dir(uint32_t dir_cluster, const char *filename, const uint8_t *data,
                                uint32_t size) {
    fat_dir_entry_t previous;
    uint32_t entry_lba = 0;
    int entry_index = 0;
    int lookup = fat_find_entry_lfn(dir_cluster, filename, &previous, &entry_lba, &entry_index);
    bool found = lookup == 0;
    if (lookup == -2 || (found && (previous.attributes & 0x10)))
        return -1;

    int name_len = strlen(filename);
    if (!name_len || name_len > FAT_LONG_NAME_MAX)
        return -1;
    for (const unsigned char *p = (const unsigned char *)filename; *p; p++)
        if (*p < 32 || *p > 126 || strchr("\\/:*?\"<>|", *p))
            return -1;
    int long_slots = 0;
    char fat_name[11];
    if (found) {
        memcpy(fat_name, previous.filename, sizeof(fat_name));
    } else {
        if (needs_lfn(filename)) {
            long_slots = (name_len + 12) / 13;
            if (generate_short_name(filename, dir_cluster, fat_name))
                return -1;
        } else {
            to_fat_name(filename, fat_name);
        }
        if (fat_find_free_entry_slots(dir_cluster, long_slots + 1, &entry_lba, &entry_index) != 0)
            return -1;
    }

    uint32_t new_cluster = 0;
    if (size > 0) {
        if (fat_allocate_chain(size, &new_cluster) != 0)
            return -1;
        if (fat_write_chain(new_cluster, data, size) != 0)
            goto fail;
    }

    uint8_t checksum = lfn_checksum(fat_name);
    for (int slot = 0; slot < long_slots; slot++) {
        fat_lfn_entry_t lfn;
        lfn_build_entry(&lfn, long_slots - slot, slot == 0, filename, name_len, checksum);
        int index = entry_index + slot;
        if (fat_write_entry_at(entry_lba + index / 16, index % 16,
                               (const fat_dir_entry_t *)&lfn) != 0)
            goto fail;
    }

    fat_dir_entry_t entry = {0};
    fat_fill_entry_name(&entry, fat_name);
    entry.attributes = 0x20;
    entry.first_cluster_low = new_cluster & 0xFFFF;
    entry.first_cluster_high = new_cluster >> 16;
    entry.file_size = size;
    entry_index += long_slots;
    if (fat_write_entry_at(entry_lba + entry_index / 16, entry_index % 16, &entry) != 0)
        goto fail;

    // Release the previous allocation after its directory entry points to the new data.
    if (found)
        return fat_free_chain(entry_cluster(&previous));
    return 0;

fail:
    if (new_cluster)
        fat_free_chain(new_cluster);
    return -1;
}
static void prepare_special_entry(fat_dir_entry_t *entry, const char *name, uint32_t cluster) {
    memset(entry, 0, sizeof(*entry));
    memset(entry->filename, ' ', 8);
    memset(entry->ext, ' ', 3);
    for (int i = 0; name[i] && i < 8; i++)
        entry->filename[i] = name[i];
    entry->attributes = 0x10;
    entry->first_cluster_low = cluster & 0xFFFF;
    entry->first_cluster_high = (cluster >> 16) & 0xFFFF;
}
static int fat_create_directory_entry(uint32_t parent_cluster, const char *name) {
    if (!fits_short_name(name) || fat_find_entry_lfn(parent_cluster, name, NULL, NULL, NULL) != -1)
        return -1;
    char fat_name[11];
    to_fat_name(name, fat_name);
    uint32_t new_cluster = fat_find_free_cluster();
    if (new_cluster == FAT_BAD_CLUSTER)
        return -1;
    if (fat_set_entry(new_cluster, FAT_EOC_VAL) != 0)
        return -1;
    if (fat_cache_flush() != 0 || fat_zero_cluster(new_cluster) != 0)
        goto fail;
    uint8_t buf[512];
    memset(buf, 0, sizeof(buf));
    fat_dir_entry_t *entries = (fat_dir_entry_t *)buf;
    fat_dir_entry_t dot, dotdot;
    prepare_special_entry(&dot, ".", new_cluster);
    prepare_special_entry(&dotdot, "..", (parent_cluster == 0) ? 0 : parent_cluster);
    entries[0] = dot;
    entries[1] = dotdot;
    if (storage_write_sector(cluster_to_lba(new_cluster), buf) != 0)
        goto fail;
    fat_dir_entry_t new_entry;
    memset(&new_entry, 0, sizeof(new_entry));
    fat_fill_entry_name(&new_entry, fat_name);
    new_entry.attributes = 0x10;
    new_entry.first_cluster_low = new_cluster & 0xFFFF;
    new_entry.first_cluster_high = (new_cluster >> 16) & 0xFFFF;
    uint32_t entry_lba;
    int entry_index;
    if (fat_find_free_entry_slot(parent_cluster, &entry_lba, &entry_index) != 0 ||
        fat_write_entry_at(entry_lba, entry_index, &new_entry) != 0)
        goto fail;
    return 0;

fail:
    fat_free_chain(new_cluster);
    return -1;
}
static uint32_t fat_resolve_dir_cluster(const char *path) {
    uint32_t cluster = 0;
    const char *p = path;
    if (*p == '/')
        p++;
    if (!*p)
        return cluster;
    char seg[64];
    while (*p) {
        int si = 0;
        while (*p && *p != '/') {
            if (si == FAT_LONG_NAME_MAX)
                return FAT_BAD_CLUSTER;
            seg[si++] = *p++;
        }
        seg[si] = 0;
        if (*p == '/')
            p++;
        if (!seg[0])
            continue;
        fat_dir_entry_t entry;
        if (fat_find_entry_lfn(cluster, seg, &entry, 0, 0) != 0)
            return FAT_BAD_CLUSTER;
        if (!(entry.attributes & 0x10))
            return FAT_BAD_CLUSTER;
        cluster = entry_cluster(&entry);
    }
    return cluster;
}
static int fat_move_file_in_dir(uint32_t src_dir_cluster, uint32_t dst_dir_cluster,
                                const char *filename) {
    if (src_dir_cluster == dst_dir_cluster ||
        fat_find_entry_lfn(dst_dir_cluster, filename, NULL, NULL, NULL) != -1)
        return -1;
    uint32_t src_lba = dir_first_lba(src_dir_cluster);
    uint32_t src_scnt = dir_sector_count(src_dir_cluster);
    if (src_scnt > DIR_BULK_MAX_SECTORS)
        src_scnt = DIR_BULK_MAX_SECTORS;
    if (virtio_read_sectors(src_lba, src_scnt, dir_bulk_buf) != 0)
        return -1;
    fat_dir_entry_t *entries = (fat_dir_entry_t *)dir_bulk_buf;
    uint32_t total = src_scnt * 16;
    char fat_name[11];
    to_fat_name(filename, fat_name);
    int found_idx = -1;
    int lfn_seq_start = -1;
    fat_long_name_t lfn = {0};
    for (uint32_t i = 0; i < total; i++) {
        uint8_t fc = (uint8_t)entries[i].filename[0];
        if (fc == 0)
            break;
        if (fc == 0xE5) {
            lfn.active = false;
            lfn_seq_start = -1;
            continue;
        }
        if ((entries[i].attributes & 0x0F) == 0x0F) {
            const fat_lfn_entry_t *part = (const fat_lfn_entry_t *)&entries[i];
            if (part->sequence & 0x40)
                lfn_seq_start = (int)i;
            lfn_part(&lfn, part);
            continue;
        }
        int is_match = 0;
        if (lfn_complete(&lfn, &entries[i])) {
            const char *a = filename, *b = lfn.text;
            int match = 1;
            while (*a && *b) {
                char ca = *a, cb = *b;
                if (ca >= 'a' && ca <= 'z')
                    ca -= 32;
                if (cb >= 'a' && cb <= 'z')
                    cb -= 32;
                if (ca != cb) {
                    match = 0;
                    break;
                }
                a++;
                b++;
            }
            if (!*a && !*b)
                is_match = match;
        }
        if (!is_match && fits_short_name(filename) && memcmp(entries[i].filename, fat_name, 11) == 0)
            is_match = 1;
        if (is_match) {
            if ((entries[i].attributes & 0x18) ||
                (lfn_seq_start >= 0 && !lfn_complete(&lfn, &entries[i])))
                return -1;
            found_idx = (int)i;
            break;
        }
        lfn.active = false;
        lfn_seq_start = -1;
    }
    if (found_idx < 0)
        return -1;
    int first_src = (lfn_seq_start >= 0) ? lfn_seq_start : found_idx;
    int nc = found_idx - first_src + 1;
    if (nc > 8)
        return -1;
    fat_dir_entry_t copy_buf[8];
    for (int k = 0; k < nc; k++)
        copy_buf[k] = entries[first_src + k];
    // The caller may have used the short alias. Both names must be free.
    if ((lfn_seq_start >= 0 && strcmp(lfn.text, filename) &&
         fat_find_entry_lfn(dst_dir_cluster, lfn.text, NULL, NULL, NULL) != -1) ||
        fat_find_entry_in_dir(dst_dir_cluster, (const char *)&copy_buf[nc - 1], NULL) != -1)
        return -1;
    int del_first = first_src;
    int del_last = found_idx;
    uint32_t dst_slot_lba;
    int dst_slot_idx;
    if (fat_find_free_entry_slots(dst_dir_cluster, nc, &dst_slot_lba, &dst_slot_idx) != 0)
        return -1;
    for (int k = 0; k < nc; k++) {
        int abs_dst = dst_slot_idx + k;
        uint32_t dlba = dst_slot_lba + (abs_dst / 16);
        int didx = abs_dst % 16;
        if (fat_write_entry_at(dlba, didx, &copy_buf[k]) != 0)
            return -1;
    }
    for (int k = del_first; k <= del_last; k++) {
        uint32_t slba = src_lba + ((uint32_t)k / 16);
        int sidx = k % 16;
        uint8_t buf[512];
        if (storage_read_sector(slba, buf) != 0)
            return -1;
        buf[sidx * 32] = 0xE5;
        if (storage_write_sector(slba, buf) != 0)
            return -1;
    }
    return 0;
}
static int fat_delete_file_in_dir(uint32_t dir_cluster, const char *filename) {
    uint32_t lba = dir_first_lba(dir_cluster);
    uint32_t scnt = dir_sector_count(dir_cluster);
    if (scnt > DIR_BULK_MAX_SECTORS)
        scnt = DIR_BULK_MAX_SECTORS;
    if (virtio_read_sectors(lba, scnt, dir_bulk_buf) != 0)
        return -1;
    fat_dir_entry_t *entries = (fat_dir_entry_t *)dir_bulk_buf;
    uint32_t total = scnt * 16;
    char fat_name[11];
    to_fat_name(filename, fat_name);
    int found_idx = -1;
    int lfn_seq_start = -1;
    fat_long_name_t lfn = {0};
    for (uint32_t i = 0; i < total; i++) {
        uint8_t fc = (uint8_t)entries[i].filename[0];
        if (fc == 0)
            break;
        if (fc == 0xE5) {
            lfn.active = false;
            lfn_seq_start = -1;
            continue;
        }
        if ((entries[i].attributes & 0x0F) == 0x0F) {
            const fat_lfn_entry_t *part = (const fat_lfn_entry_t *)&entries[i];
            if (part->sequence & 0x40)
                lfn_seq_start = (int)i;
            lfn_part(&lfn, part);
            continue;
        }
        int is_match = 0;
        if (lfn_complete(&lfn, &entries[i])) {
            const char *a = filename, *b = lfn.text;
            int match = 1;
            while (*a && *b) {
                char ca = *a, cb = *b;
                if (ca >= 'a' && ca <= 'z')
                    ca -= 32;
                if (cb >= 'a' && cb <= 'z')
                    cb -= 32;
                if (ca != cb) {
                    match = 0;
                    break;
                }
                a++;
                b++;
            }
            if (!*a && !*b)
                is_match = match;
        }
        if (!is_match && fits_short_name(filename) && memcmp(entries[i].filename, fat_name, 11) == 0)
            is_match = 1;
        if (is_match) {
            if ((entries[i].attributes & 0x18) ||
                (lfn_seq_start >= 0 && !lfn_complete(&lfn, &entries[i])))
                return -1;
            found_idx = (int)i;
            break;
        }
        lfn.active = false;
        lfn_seq_start = -1;
    }
    if (found_idx < 0)
        return -1;
    fat_dir_entry_t existing;
    memcpy(&existing, &entries[found_idx], sizeof(existing));
    uint32_t fc = entry_cluster(&existing);
    int first_src = (lfn_seq_start >= 0) ? lfn_seq_start : found_idx;
    for (int k = first_src; k <= found_idx; k++) {
        uint32_t slba = lba + ((uint32_t)k / 16);
        int sidx = k % 16;
        uint8_t buf[512];
        if (storage_read_sector(slba, buf) != 0)
            return -1;
        buf[sidx * 32] = 0xE5;
        if (storage_write_sector(slba, buf) != 0)
            return -1;
    }
    return fat_free_chain(fc);
}
static void load_fat_volume(const uint8_t *boot_buf, const volume_t *volume) {
    const fat_boot_sector_t *bs = (const fat_boot_sector_t *)boot_buf;
    current_partition_lba = volume->start;
    current_partition_size = volume->size;
    fat_volume_sectors(boot_buf, &data_cluster_count);
    fat.bytes_per_sector = bs->bytes_per_sector;
    fat.sectors_per_cluster = bs->sectors_per_cluster;
    fat.dir_entry_count = bs->dir_entry_count;
    fat.fat_count = bs->fat_count;
    fat.reserved_sectors = bs->reserved_sectors;
    fat.bytes_per_cluster = fat.bytes_per_sector * fat.sectors_per_cluster;
    is_fat32 = (bs->sectors_per_fat == 0);
    uint8_t flags = is_fat32 ? boot_buf[FAT32_EXT_FLAGS_OFFSET] : 0;
    fat.mirror_fats = (flags & FAT32_MIRROR_DISABLED) == 0;
    fat.active_fat = fat.mirror_fats ? 0 : flags & FAT32_ACTIVE_FAT_MASK;
    if (is_fat32) {
        fat.sectors_per_fat = read_le32(boot_buf + 36);
        root_cluster = read_le32(boot_buf + 44);
    } else {
        fat.sectors_per_fat = bs->sectors_per_fat;
        root_cluster = 0;
    }
    fat_start_lba = fat.reserved_sectors;
    root_dir_lba = fat_start_lba + (fat.fat_count * fat.sectors_per_fat);
    if (is_fat32) {
        root_sectors = 0;
        data_start_lba = root_dir_lba;
    } else {
        root_sectors = (fat.dir_entry_count * 32 + 511) / 512;
        data_start_lba = root_dir_lba + root_sectors;
    }
    fat_cached_sector = 0xFFFFFFFFu;
    fat_cache_dirty = 0;
    fat_next_free_hint = 2;
}

static int switch_to_disk(int idx) {
    if (idx == current_disk_idx)
        return 0;
    int ndisks = qk_disk_count();
    if (idx < 0 || idx >= ndisks)
        return -1;

    uint8_t boot_buf[512];
    volume_t volume;
    ext2_volume_t next_ext2;
    if (find_volume(idx, boot_buf, &volume) ||
        (volume.ext2 && ext2_mount(idx, volume.start, volume.size, &next_ext2)))
        return -1;

    if (fat_cache_flush() != 0)
        return -1;

    current_disk_idx = idx;
    is_ext2 = volume.ext2;
    partition_read_only = volume.read_only;
    if (is_ext2) {
        ext2 = next_ext2;
        current_partition_size = 0;
    } else {
        load_fat_volume(boot_buf, &volume);
    }
    return 0;
}

static int switch_to_mounted_disk(int idx) {
    if (idx < 0 || idx >= MAX_DISKS || !disk_mounted[idx])
        return -1;
    return switch_to_disk(idx);
}

typedef struct {
    int pid, disk;
    uint8_t *data;
    uint32_t size, offset;
    uint64_t opened;
} file_read_t;
#define MAX_FILE_READS 16
#define READ_LIFETIME_MS 30000u
static file_read_t reads[MAX_FILE_READS];
static uint32_t read_budget;

static void close_read(file_read_t *file) {
    free(file->data);
    *file = (file_read_t){0};
}

static file_read_t *reserve_read(uint32_t size) {
    if (size > read_budget)
        return NULL;
    for (;;) {
        uint32_t available = read_budget;
        file_read_t *empty = NULL, *oldest = NULL;
        for (int i = 0; i < MAX_FILE_READS; ++i) {
            file_read_t *file = &reads[i];
            if (!file->data) {
                empty = file;
                continue;
            }
            available -= file->size;
            if (!oldest || file->opened < oldest->opened)
                oldest = file;
        }
        if (empty && size <= available)
            return empty;
        close_read(oldest);
    }
}

// Retire an exported directory ID on rmdir. Cached paths and in-flight
// saves must not start referring to a later directory reusing that inode.
typedef struct retired_dir {
    uint32_t ino, handle;
    struct retired_dir *next;
} retired_dir_t;
static retired_dir_t *retired[MAX_DISKS];
static uint32_t next_handle = INT32_MAX;

static uint32_t directory_handle(uint32_t ino) {
    for (retired_dir_t *r = retired[current_disk_idx]; r; r = r->next)
        if (r->ino == ino)
            return r->handle;
    return ino >= 0xffffu ? ino + 1 : ino;
}

static uint32_t ext2_directory(uint32_t id) {
    if (!id || id == 0xffffu)
        return EXT2_ROOT;
    uint32_t ino = id > 0xffffu ? id - 1 : id;
    for (retired_dir_t *r = retired[current_disk_idx]; r; r = r->next) {
        if (r->handle == id)
            return r->ino;
        if (r->ino == ino)
            return 0;
    }
    return ino <= ext2.inodes ? ino : 0;
}

typedef struct {
    int pid;
    message_t reply;
    size_t used;
} directory_reply_t;

static int append_entry(void *ctx, bool directory, uint32_t id, const char *name) {
    directory_reply_t *out = ctx;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (*p < 32 || *p == 127 || *p == '/')
            return 0;
    if (is_ext2 && directory)
        id = directory_handle(id);
    char line[QK_NAME_SIZE + 16];
    int len = snprintf(line, sizeof(line), "%d|%u|%s\n", directory, id, name);
    if (len < 0 || (size_t)len >= sizeof(line))
        return -1;
    if (out->used + len >= sizeof(out->reply.payload)) {
        out->reply.data1 = 1;
        if (send_directory_reply(out->pid, &out->reply) != 0)
            return -1;
        out->used = 0;
        memset(out->reply.payload, 0, sizeof(out->reply.payload));
    }
    memcpy(out->reply.payload + out->used, line, len);
    out->used += len;
    return 0;
}

static void open_file(const message_t *msg, message_t *reply) {
    reply->type = MSG_ERROR;
    uint64_t now = qk_get_uptime();
    for (int i = 0; i < MAX_FILE_READS; ++i)
        if (reads[i].data && (reads[i].pid == msg->sender_pid || now - reads[i].opened >= READ_LIFETIME_MS))
            close_read(&reads[i]);
    int disk = (int)msg->data3;
    if (switch_to_mounted_disk(disk) != 0)
        return;
    uint32_t dir = msg->data1;
    const char *leaf = (const char *)msg->payload;
    if (!memchr(leaf, 0, sizeof(msg->payload)))
        return;
    fat_dir_entry_t entry;
    ext2_inode_t inode;
    uint32_t size;
    if (is_ext2) {
        if (ext2_open(&ext2, ext2_directory(dir), leaf, &inode))
            return;
        size = inode.size;
    } else {
        if (dir == 0xFFFFu && fat_resolve_path(leaf, &dir, &leaf) != 0)
            return;
        if (fat_find_entry_lfn(dir, leaf, &entry, 0, 0) != 0 || (entry.attributes & 0x10))
            return;
        size = entry.file_size;
    }
    if (size) {
        file_read_t *file = reserve_read(size);
        if (!file)
            return;
        uint8_t *data = is_ext2 ? ext2_read(&ext2, &inode) : fat_read_file_server(entry_cluster(&entry), size);
        if (!data)
            return;
        *file = (file_read_t){.pid = msg->sender_pid, .disk = disk, .data = data,
                              .size = size, .opened = qk_get_uptime()};
    }
    reply->type = MSG_FILE_SIZE;
    reply->data1 = size;
}

static void read_chunk(const message_t *msg, message_t *reply) {
    reply->type = MSG_FILE_DATA;
    for (int i = 0; i < MAX_FILE_READS; ++i) {
        file_read_t *file = &reads[i];
        if (!file->data || file->pid != msg->sender_pid)
            continue;
        uint32_t offset = msg->data1, len = msg->data2;
        if (offset != file->offset || !len || qk_get_uptime() - file->opened >= READ_LIFETIME_MS) {
            close_read(file);
            return;
        }
        if (len > sizeof(reply->payload))
            len = sizeof(reply->payload);
        if (len > file->size - offset)
            len = file->size - offset;
        memcpy(reply->payload, file->data + offset, len);
        reply->data1 = len;
        file->offset += len;
        if (file->offset == file->size)
            close_read(file);
        return;
    }
}

static bool select_writable_disk(int idx) {
    disk_info_t info;
    return switch_to_mounted_disk(idx) == 0 && !partition_read_only && !write_failed[idx] &&
           (!is_ext2 || ext2.writable) && qk_disk_info(idx, &info) == 0 && !info.read_only;
}

static int modify_ext2(ext2_operation_t op, uint32_t dir, const char *name,
                       const uint8_t *data, uint32_t size, uint32_t destination) {
    if (dir == 0xffffu)
        return -1;
    // A streamed save follows its final link at SAVE_END. Keep that path
    // stable until the sender finishes or the abandoned session expires.
    if (op != EXT2_SAVE && save_session.active && save_session.disk_idx == current_disk_idx) {
        if (qk_get_uptime() - save_session.last_activity < READ_LIFETIME_MS)
            return -1;
        reset_save_session();
    }
    int result = ext2_modify(&ext2, op, ext2_directory(dir), name, data, size, destination);
    // A rollback failure must survive switching away from this disk and back.
    if (!ext2.writable)
        write_failed[current_disk_idx] = true;
    return result;
}

static int remove_directory(uint32_t dir, const char *name) {
    ext2_inode_t child;
    uint32_t ino;
    if (next_handle <= ext2.inodes + 1 || next_handle == 0xffffu ||
        ext2_lookup(&ext2, ext2_directory(dir), name, &ino, &child))
        return -1;
    retired_dir_t **slot = &retired[current_disk_idx];
    while (*slot && (*slot)->ino != ino)
        slot = &(*slot)->next;
    retired_dir_t *r = *slot ? *slot : malloc(sizeof(*r));
    if (!r || modify_ext2(EXT2_RMDIR, dir, name, NULL, 0, 0)) {
        if (!*slot)
            free(r);
        return -1;
    }
    if (!*slot) {
        *slot = r;
        r->ino = ino;
        r->next = NULL;
    }
    r->handle = next_handle--;
    return 0;
}

static int ext2_request(const message_t *msg, message_t *reply) {
    int disk = (int)msg->data3;
    uint32_t dir = msg->data1;
    const char *name = (const char *)msg->payload;
    const char *end = memchr(name, 0, QK_NAME_SIZE);
    if (!end || !*name || dir == 0xffffu || switch_to_mounted_disk(disk) || !is_ext2)
        return -1;
    if (msg->type == MSG_FILE_READLINK)
        return ext2_readlink(&ext2, ext2_directory(dir), name, (char *)reply->payload,
                             sizeof(reply->payload));
    if (!select_writable_disk(disk))
        return -1;
    if (msg->type == MSG_DIR_REMOVE)
        return remove_directory(dir, name);
    if (msg->type == MSG_FILE_UNLINK)
        return modify_ext2(EXT2_UNLINK, dir, name, NULL, 0, 0);
    const char *target = end + 1;
    const char *limit = name + sizeof(msg->payload);
    if (!*target || !memchr(target, 0, limit - target))
        return -1;
    if (msg->type == MSG_FILE_SYMLINK)
        return modify_ext2(EXT2_SYMLINK, dir, name, (const uint8_t *)target, strlen(target), 0);
    uint32_t other = ext2_directory(msg->data2);
    if (!other || msg->data2 == 0xffffu)
        return -1;
    ext2_inode_t inode;
    uint32_t ino;
    if (msg->type == MSG_FILE_RENAME) {
        if (other == ext2_directory(dir) && !strcmp(name, target))
            return modify_ext2(EXT2_MOVE, dir, name, NULL, 0, other);
        if (!ext2_lookup(&ext2, other, target, &ino, &inode) && inode.mode == EXT2_DIRECTORY)
            return modify_ext2(EXT2_MOVE, dir, name, NULL, 0, ino);
        return modify_ext2(EXT2_MOVE, dir, name, (const uint8_t *)target, 0, other);
    }
    if (ext2_lookup(&ext2, other, target, &ino, &inode))
        return -1;
    return modify_ext2(EXT2_LINK, dir, name, NULL, 0, ino);
}

static int modify_entry(const message_t *msg) {
    bool source = msg->type == MSG_FILE_MOVE || msg->type == MSG_FILE_DELETE;
    int disk = (int)(source ? msg->data1 : msg->data3);
    uint32_t dir = source ? msg->data2 : msg->data1;
    const char *name = (const char *)msg->payload;
    const char *end = memchr(name, 0, QK_NAME_SIZE);
    if (!end || !*name || !select_writable_disk(disk) || (!is_ext2 && end - name > FAT_LONG_NAME_MAX))
        return -1;
    if (msg->type == MSG_FILE_MOVE) {
        const char *path = end + 1;
        if (!*path || !memchr(path, 0, sizeof(msg->payload) - (path - name)))
            return -1;
        if (is_ext2) {
            uint32_t dest;
            if (ext2_resolve_dir(&ext2, path, &dest))
                return -1;
            return modify_ext2(EXT2_MOVE, dir, name, NULL, 0, dest);
        }
        uint32_t dest = fat_resolve_dir_cluster(path);
        return dest == FAT_BAD_CLUSTER ? -1 : fat_move_file_in_dir(dir, dest, name);
    }
    if (msg->type == MSG_FILE_DELETE)
        return is_ext2 ? modify_ext2(EXT2_UNLINK, dir, name, NULL, 0, 0)
                       : fat_delete_file_in_dir(dir, name);
    if (msg->type == MSG_DIR_CREATE)
        return is_ext2 ? modify_ext2(EXT2_MKDIR, dir, name, NULL, 0, 0)
                       : fat_create_directory_entry(dir, name);
    if (is_ext2)
        return modify_ext2(EXT2_TOUCH, dir, name, NULL, 0, 0);
    fat_dir_entry_t entry;
    int found = fat_find_entry_lfn(dir, name, &entry, NULL, NULL);
    if (found == -1)
        return fat_save_file_to_dir(dir, name, NULL, 0);
    return !found && !(entry.attributes & 0x10) ? 0 : -1;
}

static int finish_save(void) {
    save_session_t *s = &save_session;
    if (s->received_size != s->expected_size || !select_writable_disk(s->disk_idx))
        return -1;
    if (is_ext2)
        return modify_ext2(EXT2_SAVE, s->dir_cluster, s->filename, s->buffer, s->expected_size, 0);
    return fat_save_file_to_dir(s->dir_cluster, s->filename, s->buffer, s->expected_size);
}

#define MAX_DISK_SUBSCRIBERS 4
static int disk_subscribers[MAX_DISK_SUBSCRIBERS];
static int disk_sub_count = 0;

static void notify_disk_changed(int disk_idx, int mounted) {
    for (int i = 0; i < disk_sub_count; i++) {
        message_t m;
        memset(&m, 0, sizeof(m));
        m.type = MSG_DISK_CHANGED;
        m.data1 = (uint32_t)disk_idx;
        m.data2 = (uint32_t)mounted;
        qk_sys_ipc_send(disk_subscribers[i], &m);
    }
}
int main(void) {
    uint32_t used, total, cpu;
    if (qk_get_stats(&used, &total, &cpu) != 0)
        return 1;
    read_budget = total / 8;
    qk_set_proc_name(-1, "storage");
    if (switch_to_disk(0) != 0) {
        message_t msg;
        while (1) {
            qk_ipc_recv(&msg);
            message_t resp = {.type = MSG_ERROR, .data1 = (uint32_t)-1};
            qk_sys_ipc_send(msg.sender_pid, &resp);
        }
    }
    message_t msg;
    while (1) {
        qk_ipc_recv(&msg);
        if (msg.type == MSG_DISK_LIST) {
            message_t r;
            memset(&r, 0, sizeof(r));
            r.type = MSG_DISK_LIST_REPLY;
            int count = qk_disk_count();
            r.data1 = (uint32_t)count;

            int max_entries = count;
            if (max_entries > (int)(sizeof(r.payload) / sizeof(disk_info_t)))
                max_entries = (int)(sizeof(r.payload) / sizeof(disk_info_t));
            for (int i = 0; i < max_entries; i++)
                qk_disk_info(i, (disk_info_t *)(r.payload + i * sizeof(disk_info_t)));
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_DISK_EJECT) {
            int idx = (int)msg.data1;
            message_t r;
            memset(&r, 0, sizeof(r));
            if (idx <= 0 || idx >= MAX_DISKS || (current_disk_idx == idx && switch_to_disk(0) != 0)) {
                r.type = MSG_ERROR;
            } else {
                for (int i = 0; i < MAX_FILE_READS; ++i)
                    if (reads[i].data && reads[i].disk == idx)
                        close_read(&reads[i]);
                if (save_session.active && save_session.disk_idx == idx)
                    reset_save_session();
                disk_mounted[idx] = 0;
                r.type = MSG_OK;
                notify_disk_changed(idx, 0);
            }
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_DISK_MOUNT) {
            int idx = (int)msg.data1;
            message_t r;
            memset(&r, 0, sizeof(r));
            if (idx < 0 || idx >= MAX_DISKS || switch_to_disk(idx) != 0) {
                r.type = MSG_ERROR;
            } else {
                disk_mounted[idx] = 1;
                r.type = MSG_OK;
                notify_disk_changed(idx, 1);
            }
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_DISK_SUBSCRIBE) {
            if (disk_sub_count < MAX_DISK_SUBSCRIBERS)
                disk_subscribers[disk_sub_count++] = msg.sender_pid;

            for (int i = 0; i < MAX_DISKS; i++) {
                if (!disk_mounted[i]) {
                    message_t n2;
                    memset(&n2, 0, sizeof(n2));
                    n2.type = MSG_DISK_CHANGED;
                    n2.data1 = (uint32_t)i;
                    n2.data2 = 0;
                    qk_sys_ipc_send(msg.sender_pid, &n2);
                }
            }
            message_t r;
            memset(&r, 0, sizeof(r));
            r.type = MSG_OK;
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_DISK_STATUS) {
            message_t r;
            memset(&r, 0, sizeof(r));
            r.type = MSG_OK;
            uint32_t bits = 0;
            for (int i = 0; i < MAX_DISKS; i++)
                if (disk_mounted[i])
                    bits |= (1u << i);
            r.data1 = bits;
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_FILE_OPEN) {
            message_t reply = {0};
            msg.payload[sizeof(msg.payload) - 1] = 0;
            open_file(&msg, &reply);
            qk_sys_ipc_send(msg.sender_pid, &reply);
        } else if (msg.type == MSG_REQ_DATA) {
            message_t reply = {0};
            read_chunk(&msg, &reply);
            qk_sys_ipc_send(msg.sender_pid, &reply);
        } else if (msg.type == MSG_DIR_REQ) {
            int req_disk = (int)msg.data3;
            directory_reply_t out = {.pid = msg.sender_pid,
                                     .reply = {.type = MSG_DIR_REPLY, .data2 = msg.data2}};
            if (switch_to_mounted_disk(req_disk) != 0) {
                send_directory_reply(msg.sender_pid, &out.reply);
                continue;
            }
            if (is_ext2) {
                out.reply.data3 = DIR_CASE_SENSITIVE;
                if (ext2_list(&ext2, ext2_directory(msg.data1), append_entry, &out))
                    memset(out.reply.payload, 0, sizeof(out.reply.payload));
            } else {
                uint32_t cluster = msg.data1;
                int fat16_root = (!is_fat32 && cluster == 0);
                if (is_fat32 && cluster == 0)
                    cluster = root_cluster;
                fat_long_name_t lfn = {0};
                int done = 0, send_failed = 0;
                /* Follow the FAT chain across all clusters of the directory */
                uint32_t cur_cluster = cluster;
                while (!done) {
                    uint32_t lba = fat16_root
                                       ? root_dir_lba
                                       : cluster_to_lba(cur_cluster);
                    uint32_t scnt = fat16_root ? root_sectors : fat.sectors_per_cluster;
                    if (scnt > DIR_BULK_MAX_SECTORS)
                        scnt = DIR_BULK_MAX_SECTORS;
                    if (virtio_read_sectors(lba, scnt, dir_bulk_buf) != 0)
                        break;
                    fat_dir_entry_t *e = (fat_dir_entry_t *)dir_bulk_buf;
                    uint32_t total_dir_entries = scnt * 16;
                    for (uint32_t di = 0; di < total_dir_entries; di++) {
                        uint8_t first_char = (uint8_t)e[di].filename[0];
                        if (first_char == 0) {
                            done = 1;
                            break;
                        }
                        if (first_char == 0xE5) {
                            lfn.active = false;
                            continue;
                        }
                        if ((e[di].attributes & 0x0F) == 0x0F) {
                            lfn_part(&lfn, (const fat_lfn_entry_t *)&e[di]);
                            continue;
                        }
                        if (e[di].attributes & 0x08) {
                            lfn.active = false;
                            continue;
                        }
                        char name[64];
                        if (lfn_complete(&lfn, &e[di])) {
                            strcpy(name, lfn.text);
                        } else {
                            int j = 0;
                            for (int k = 0; k < 8 && e[di].filename[k] != ' '; k++) {
                                char c = e[di].filename[k];
                                if (k == 0) {
                                } else if (c >= 'A' && c <= 'Z')
                                    c += 32;
                                name[j++] = c;
                            }
                            if (e[di].ext[0] != ' ') {
                                name[j++] = '.';
                                for (int k = 0; k < 3 && e[di].ext[k] != ' '; k++) {
                                    char c = e[di].ext[k];
                                    if (c >= 'A' && c <= 'Z')
                                        c += 32;
                                    name[j++] = c;
                                }
                            }
                            name[j] = 0;
                        }
                        lfn.active = false;
                        if (append_entry(&out, !!(e[di].attributes & 0x10), entry_cluster(&e[di]), name)) {
                            send_failed = 1;
                            break;
                        }
                    }
                    if (send_failed) break;
                    if (!done && !fat16_root) {
                        uint32_t next = fat_get_entry(cur_cluster);
                        uint32_t eof = is_fat32 ? 0x0FFFFFF8u : 0xFFF8u;
                        if (next >= eof)
                            done = 1;
                        else
                            cur_cluster = next;
                    } else {
                        done = 1;
                    }
                }
                if (send_failed) continue;
            }
            out.reply.data1 = 0;
            send_directory_reply(msg.sender_pid, &out.reply);
        } else if (msg.type == MSG_DIR_REMOVE || msg.type == MSG_FILE_LINK ||
                   msg.type == MSG_FILE_SYMLINK || msg.type == MSG_FILE_READLINK ||
                   msg.type == MSG_FILE_RENAME || msg.type == MSG_FILE_UNLINK) {
            message_t r = {0};
            r.type = !ext2_request(&msg, &r) ? MSG_OK : MSG_ERROR;
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_FILE_MOVE || msg.type == MSG_FILE_DELETE ||
                   msg.type == MSG_DIR_CREATE || msg.type == MSG_FILE_TOUCH) {
            message_t r = {.type = modify_entry(&msg) == 0 ? MSG_OK : MSG_ERROR};
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_FILE_SAVE_BEGIN) {
            int save_disk = (int)msg.data3;
            message_t r;
            memset(&r, 0, sizeof(r));
            if (save_session.active && qk_get_uptime() - save_session.last_activity >= READ_LIFETIME_MS)
                reset_save_session();
            if (save_session.active || !msg.payload[0] ||
                !memchr(msg.payload, 0, sizeof(save_session.filename)) || !select_writable_disk(save_disk) ||
                (is_ext2 ? msg.data2 > read_budget : strlen((char *)msg.payload) > FAT_LONG_NAME_MAX)) {
                r.type = MSG_ERROR;
            } else {
                uint32_t size = msg.data2;
                uint8_t *buffer = (size > 0) ? malloc(size) : 0;
                if (size > 0 && !buffer) {
                    r.type = MSG_ERROR;
                } else {
                    memset(&save_session, 0, sizeof(save_session));
                    save_session.active = 1;
                    save_session.last_activity = qk_get_uptime();
                    save_session.disk_idx = save_disk;
                    save_session.sender_pid = msg.sender_pid;
                    save_session.dir_cluster = msg.data1;
                    save_session.expected_size = size;
                    save_session.received_size = 0;
                    save_session.buffer = buffer;
                    strncpy(save_session.filename, (char *)msg.payload,
                            sizeof(save_session.filename) - 1);
                    save_session.filename[sizeof(save_session.filename) - 1] = 0;
                    r.type = MSG_OK;
                }
            }
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_FILE_SAVE_CHUNK) {
            message_t r;
            memset(&r, 0, sizeof(r));
            uint32_t chunk = msg.data1;
            if (!save_session.active || msg.sender_pid != save_session.sender_pid) {
                r.type = MSG_ERROR;
            } else if (chunk > sizeof(msg.payload) || chunk > save_session.expected_size - save_session.received_size) {
                r.type = MSG_ERROR;
                reset_save_session();
            } else if (chunk > 0 && save_session.expected_size > 0 && !save_session.buffer) {
                r.type = MSG_ERROR;
                reset_save_session();
            } else {
                if (chunk > 0 && save_session.buffer) {
                    memcpy(save_session.buffer + save_session.received_size, msg.payload, chunk);
                }
                save_session.received_size += chunk;
                save_session.last_activity = qk_get_uptime();
                r.type = MSG_OK;
            }
            qk_sys_ipc_send(msg.sender_pid, &r);
        } else if (msg.type == MSG_FILE_SAVE_END) {
            message_t r;
            memset(&r, 0, sizeof(r));
            r.type = MSG_ERROR;
            if (save_session.active && msg.sender_pid == save_session.sender_pid) {
                if (finish_save() == 0)
                    r.type = MSG_OK;
                reset_save_session();
            }
            qk_sys_ipc_send(msg.sender_pid, &r);
        }
    }
}
