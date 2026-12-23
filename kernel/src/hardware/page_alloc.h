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
void pmm_free_page(uint64_t phys_addr);

