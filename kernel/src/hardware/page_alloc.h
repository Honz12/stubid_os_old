#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <limine.h>

void *phys_to_virt(uint64_t phys);
uint64_t virt_to_phys(const void *virt);

// Map a physical MMIO range into a fresh top-level page-table slot as
// uncacheable 4 KiB pages. Returns a virtual address, or NULL on failure.
void *map_mmio(uint64_t phys, uint64_t size);

void pmm_init(void);
uint64_t pmm_alloc_page(void);
uint64_t pmm_alloc_pages(uint64_t count);
void pmm_free_page(uint64_t phys_addr);

#define VMM_FLAG_PRESENT (1ULL<<0)
#define VMM_FLAG_WRITE   (1ULL<<1)
#define VMM_FLAG_USER    (1ULL<<2)

uint64_t vmm_current_pml4(void);
uint64_t vmm_new_user_pml4(void);
int vmm_map_page(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
void vmm_switch(uint64_t pml4_phys);


