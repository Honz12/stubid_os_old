#include "page_alloc.h"
#include "../limine_req.h"

#define PAGE_SIZE 4096ULL

static uint8_t *pmm_bitmap = NULL;
static uint64_t pmm_total_frames = 0;
static uint64_t pmm_search_hint = 0;

static inline void bitmap_set(uint64_t bit)   { pmm_bitmap[bit >> 3] |=  (uint8_t)(1u << (bit & 7)); }
static inline void bitmap_clear(uint64_t bit) { pmm_bitmap[bit >> 3] &= (uint8_t)~(1u << (bit & 7)); }
static inline bool bitmap_test(uint64_t bit)  { return (pmm_bitmap[bit >> 3] & (uint8_t)(1u << (bit & 7))) != 0; }

static uint64_t hhdm_offset = 0;

inline void *phys_to_virt(uint64_t phys) {
	return (void *)(phys + hhdm_offset);
}

uint64_t virt_to_phys(const void *virt) {
	return (uint64_t)(uintptr_t)virt - hhdm_offset;
}

#define PTE_PRESENT (1ULL << 0)
#define PTE_WRITE   (1ULL << 1)
#define PTE_PCD     (1ULL << 3)
#define PTE_PWT     (1ULL << 4)

static uint64_t *alloc_zero_page(void) {
	uint64_t phys = pmm_alloc_page();
	if (!phys) return NULL;
	uint64_t *page = (uint64_t *)phys_to_virt(phys);
	for (uint64_t i = 0; i < PAGE_SIZE / sizeof(uint64_t); i++) page[i] = 0;
	return page;
}

void *map_mmio(uint64_t phys, uint64_t size) {
	if (!size) return NULL;

	uint64_t cr3;
	__asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
	uint64_t *pml4 = (uint64_t *)phys_to_virt(cr3 & ~(PAGE_SIZE - 1));

	int slot = -1;
	for (int i = 257; i < 512; i++) {
		if (!(pml4[i] & PTE_PRESENT)) { slot = i; break; }
	}
	if (slot < 0) return NULL;

	uint64_t base_vaddr = 0xFFFF000000000000ULL | ((uint64_t)slot << 39);
	uint64_t first_off = phys & (PAGE_SIZE - 1);
	uint64_t pages = (first_off + size + PAGE_SIZE - 1) / PAGE_SIZE;
	if (pages > 512 * 512) return NULL; // more than one PDPT slot

	uint64_t *pdpt = alloc_zero_page();
	uint64_t *pd = alloc_zero_page();
	uint64_t *pt = alloc_zero_page();
	if (!pdpt || !pd || !pt) return NULL;

	pml4[slot] = virt_to_phys(pdpt) | PTE_PRESENT | PTE_WRITE;
	pdpt[0] = virt_to_phys(pd) | PTE_PRESENT | PTE_WRITE;
	pd[0] = virt_to_phys(pt) | PTE_PRESENT | PTE_WRITE;

	uint64_t page_phys = phys & ~(PAGE_SIZE - 1);
	uint64_t flags = PTE_PRESENT | PTE_WRITE | PTE_PCD | PTE_PWT; // uncacheable
	for (uint64_t i = 0; i < pages; i++) {
		pt[i] = (page_phys + i * PAGE_SIZE) | flags;
	}

	__asm__ volatile("mov %0, %%cr3" :: "r"(cr3) : "memory");
	return (void *)(base_vaddr + first_off);
}

void pmm_init(void) {
	if (!memmap_req.response || !hhdm_req.response) {
		for (;;) { __asm__ volatile("hlt"); }
	}

	hhdm_offset = hhdm_req.response->offset;
	struct limine_memmap_response *mmap = memmap_req.response;

	uint64_t max_phys = 0;
	for (uint64_t i = 0; i < mmap->entry_count; i++) {
		struct limine_memmap_entry *e = mmap->entries[i];
		if (e->type == LIMINE_MEMMAP_USABLE) {
			uint64_t end = e->base + e->length;
			if (end > max_phys) max_phys = end;
		}
	}

	pmm_total_frames = max_phys / PAGE_SIZE;
	uint64_t bitmap_bytes = (pmm_total_frames + 7) / 8;
	uint64_t bitmap_pages = (bitmap_bytes + PAGE_SIZE - 1) / PAGE_SIZE;

	// Find a usable region large enough for the bitmap
	uint64_t bitmap_phys = 0;
	for (uint64_t i = 0; i < mmap->entry_count; i++) {
		struct limine_memmap_entry *e = mmap->entries[i];
		if (e->type == LIMINE_MEMMAP_USABLE && e->length >= bitmap_pages * PAGE_SIZE) {
			bitmap_phys = e->base;
			break;
		}
	}

	pmm_bitmap = (uint8_t *)phys_to_virt(bitmap_phys);

	// Mark everything used first
	for (uint64_t b = 0; b < bitmap_bytes; b++) {
		pmm_bitmap[b] = 0xFF;
	}

	// Mark usable frames free
	for (uint64_t i = 0; i < mmap->entry_count; i++) {
		struct limine_memmap_entry *e = mmap->entries[i];
		if (e->type == LIMINE_MEMMAP_USABLE) {
			uint64_t start_frame = e->base / PAGE_SIZE;
			uint64_t frame_count = e->length / PAGE_SIZE;
			for (uint64_t f = 0; f < frame_count; f++) {
				bitmap_clear(start_frame + f);
			}
		}
	}

	// Reserve frames occupied by the bitmap itself
	uint64_t bm_start_frame = bitmap_phys / PAGE_SIZE;
	for (uint64_t f = 0; f < bitmap_pages; f++) {
		bitmap_set(bm_start_frame + f);
	}
}

uint64_t pmm_alloc_page(void) {
	for (uint64_t i = 0; i < pmm_total_frames; i++) {
		uint64_t frame = (pmm_search_hint + i) % pmm_total_frames;
		if (!bitmap_test(frame)) {
			bitmap_set(frame);
			pmm_search_hint = (frame + 1) % pmm_total_frames;
			return frame * PAGE_SIZE;
		}
	}
	return 0; // Out of physical pages
}

void pmm_free_page(uint64_t phys_addr) {
	uint64_t frame = phys_addr / PAGE_SIZE;
	if (frame < pmm_total_frames) {
		bitmap_clear(frame);
		if (frame < pmm_search_hint) {
			pmm_search_hint = frame;
		}
	}
}
