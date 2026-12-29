#ifndef MEMORY_H
#define MEMORY_H
#include "stdint.h"
#include "arch/aarch64/layout.h"
/* These software permissions are translated to ARM descriptors by the MMU. */
#define PAGE_FLAG_WRITE   (1u << 0)
#define PAGE_FLAG_USER    (1u << 1)
#define PAGE_FLAG_SHARED  (1u << 2)
#define PAGE_FLAG_EXEC    (1u << 3)
void memory_init(uint32_t phys_alloc_start);
uint32_t mm_pmm_alloc_frame();
void mm_pmm_free_frame(uint32_t phys);
void mm_vmm_destroy_address_space(uint32_t root_phys);
int mm_vmm_try_map_page(uint32_t virtualAddr, uint32_t physAddr, uint32_t flags);
void mm_vmm_map_page(uint32_t virtualAddr, uint32_t physAddr, uint32_t flags);
void kernel_panic(const char *msg);
uint32_t mm_virt_to_phys(uint32_t virt);

int mm_user_range_ok(uint32_t virt, uint32_t size);
int mm_user_writable_range(uint32_t virt, uint32_t size);
uint32_t mm_user_virt_to_phys(uint32_t virt);
uint32_t mm_user_virt_to_phys_in(uint32_t root_phys, uint32_t virt);
uint32_t mm_user_find_gap(uint32_t root_phys, uint32_t start, uint32_t limit, uint32_t bytes);
int mm_user_map_zeroed(uint32_t start, uint32_t end);
void mm_user_free_pages(uint32_t start, uint32_t end);

void mm_page_mark_exported(uint32_t phys, int owner_pid);
int mm_page_is_exported(uint32_t phys);
int mm_page_export_owner(uint32_t phys);

void mm_page_ref_inc(uint32_t phys);
int mm_page_ref_dec(uint32_t phys);
uint8_t mm_page_ref_get(uint32_t phys);

void mm_vmm_unmap_page(uint32_t virt);
void mm_vmm_unmap_page_in(uint32_t root_phys, uint32_t virt);
#endif
