#include "page_alloc.h"

#define PAGE_SIZE 4096ULL

static uint8_t *pmm_bitmap = NULL;
static uint64_t pmm_total_frames = 0;
static uint64_t pmm_search_hint = 0;

static inline void bitmap_set(uint64_t bit)   { pmm_bitmap[bit >> 3] |=  (uint8_t)(1u << (bit & 7)); }
static inline void bitmap_clear(uint64_t bit) { pmm_bitmap[bit >> 3] &= (uint8_t)~(1u << (bit & 7)); }
static inline bool bitmap_test(uint64_t bit)  { return (pmm_bitmap[bit >> 3] & (uint8_t)(1u << (bit & 7))) != 0; }

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_req = {
	.id = LIMINE_MEMMAP_REQUEST_ID,
	.revision = 0
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_req = {
	.id = LIMINE_HHDM_REQUEST_ID,
	.revision = 0
};

static uint64_t hhdm_offset = 0;

inline void *phys_to_virt(uint64_t phys) {
	return (void *)(phys + hhdm_offset);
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
