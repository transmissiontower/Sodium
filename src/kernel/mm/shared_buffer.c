#include "kernel/mm/shared_buffer.h"
#include "kernel/mm/memory.h"

#define MAX_SHARED_BUFFERS 64
#define MAX_BUFFER_SIZE (16u * 1024 * 1024)
typedef struct {
    int valid, retired;
    int src_pid, dest_pid;
    uint32_t buffer_id, src_virt, size, dest_virt;
} shared_buffer_t;
static shared_buffer_t maps[MAX_SHARED_BUFFERS];
/* Syscalls run serialized on the single boot CPU. */
static uint32_t source_pages[MAX_BUFFER_SIZE / 4096];

static uint32_t page_bytes(uint32_t size) {
    return (size + 4095u) & ~4095u;
}

static void drop_map(shared_buffer_t *map) {
    process_t *dest = k_proc_find_by_id(map->dest_pid);
    if (map->dest_virt && dest) {
        for (uint32_t off = 0; off < page_bytes(map->size); off += 4096)
            mm_vmm_unmap_page_in((uint32_t)dest->root_phys, map->dest_virt + off);
    }
    map->valid = 0;
}

int k_shared_buffer_grant(process_t *src, int dest_pid, uint32_t buffer_id,
                        uint32_t src_virt, uint32_t size) {
    if (!src || !k_proc_find_by_id(dest_pid) || dest_pid == src->pid || !buffer_id ||
        !size || size > MAX_BUFFER_SIZE || src_virt < 4096 || (src_virt & 4095u) ||
        (uint64_t)src_virt + page_bytes(size) > KERNEL_START ||
        !mm_user_writable_range(src_virt, page_bytes(size)))
        return -1;
    int slot = -1;
    for (int i = 0; i < MAX_SHARED_BUFFERS; i++) {
        shared_buffer_t *map = &maps[i];
        if (map->valid && map->src_pid == src->pid && map->dest_pid == dest_pid &&
            map->buffer_id == buffer_id) {
            if (!map->retired && map->src_virt == src_virt && map->size == size)
                return 0;
            if (!map->dest_virt)
                map->valid = 0;
        }
        if (!map->valid && slot < 0)
            slot = i;
    }
    if (slot < 0)
        return -1;
    maps[slot] = (shared_buffer_t){.valid = 1, .src_pid = src->pid, .dest_pid = dest_pid,
                               .buffer_id = buffer_id, .src_virt = src_virt, .size = size};
    return 0;
}

uint32_t k_shared_buffer_map(process_t *dest, process_t *src, uint32_t src_virt, uint32_t size) {
    if (!src || !dest)
        return 0;
    shared_buffer_t *map = 0;
    for (int i = 0; i < MAX_SHARED_BUFFERS; i++) {
        if (maps[i].valid && !maps[i].retired && maps[i].src_pid == src->pid &&
            maps[i].dest_pid == dest->pid && maps[i].src_virt == src_virt && maps[i].size == size) {
            map = &maps[i];
            break;
        }
    }
    if (!map)
        return 0;
    if (map->dest_virt)
        return map->dest_virt;
    uint32_t bytes = page_bytes(size);
    for (uint32_t off = 0; off < bytes; off += 4096) {
        uint32_t phys = mm_user_virt_to_phys_in((uint32_t)src->root_phys, src_virt + off);
        if (!phys || (phys & 4095u))
            return 0;
        source_pages[off / 4096] = phys;
    }
    uint32_t va = mm_user_find_gap(dest->root_phys, USER_SHARED_BASE, USER_SHARED_LIMIT, bytes);
    if (!va)
        return 0;
    uint32_t off;
    for (off = 0; off < bytes; off += 4096) {
        if (!mm_vmm_try_map_page(va + off, source_pages[off / 4096],
                                 PAGE_FLAG_WRITE | PAGE_FLAG_USER | PAGE_FLAG_SHARED)) {
            while (off) {
                off -= 4096;
                mm_vmm_unmap_page(va + off);
            }
            return 0;
        }
    }
    /* Commit only after every new page exists: failed remaps preserve the old alias. */
    for (int i = 0; i < MAX_SHARED_BUFFERS; i++) {
        if (&maps[i] != map && maps[i].valid && maps[i].src_pid == src->pid &&
            maps[i].dest_pid == dest->pid && maps[i].buffer_id == map->buffer_id)
            drop_map(&maps[i]);
    }
    map->dest_virt = va;
    if (dest->shared_virt_bump < va + bytes)
        dest->shared_virt_bump = va + bytes;
    return va;
}

int k_shared_buffer_retire(process_t *src, uint32_t src_virt) {
    int busy = 0;
    for (int i = 0; i < MAX_SHARED_BUFFERS; i++) {
        shared_buffer_t *map = &maps[i];
        if (map->valid && map->src_pid == src->pid && map->src_virt == src_virt) {
            if (map->dest_virt) {
                map->retired = 1;
                busy = 1;
            } else {
                map->valid = 0;
            }
        }
    }
    return busy;
}

int k_shared_buffer_installed(process_t *src, int dest_pid, uint32_t buffer_id, uint32_t src_virt) {
    for (int i = 0; i < MAX_SHARED_BUFFERS; i++) {
        shared_buffer_t *map = &maps[i];
        if (map->valid && !map->retired && map->src_pid == src->pid &&
            map->dest_pid == dest_pid && map->buffer_id == buffer_id &&
            map->src_virt == src_virt && map->dest_virt)
            return 1;
    }
    return 0;
}

/* Pending grants also pin the source address until the grant is retired. */
int k_shared_buffer_overlaps(int src_pid, uint32_t start, uint32_t end) {
    for (int i = 0; i < MAX_SHARED_BUFFERS; i++) {
        const shared_buffer_t *map = &maps[i];
        if (map->valid && map->src_pid == src_pid && map->src_virt < end &&
            map->src_virt + page_bytes(map->size) > start)
            return 1;
    }
    return 0;
}

void k_shared_buffer_process_exit(int pid) {
    for (int i = 0; i < MAX_SHARED_BUFFERS; i++) {
        if (maps[i].valid && (maps[i].src_pid == pid || maps[i].dest_pid == pid))
            drop_map(&maps[i]);
    }
}
