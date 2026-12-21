#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <limine.h>

void *phys_to_virt(uint64_t phys);

void pmm_init(void);
uint64_t pmm_alloc_page(void);
void pmm_free_page(uint64_t phys_addr);

