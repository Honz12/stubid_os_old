#include "kalloc.h"
#include "page_alloc.h"

#define HEAP_ALIGN 16ULL

struct heap_block {
	size_t size;			  // Usable payload size in bytes (excluding this header)
	bool free;
	struct heap_block *next;
	struct heap_block *prev;
};

static struct heap_block *heap_head = NULL;

static size_t align_up(size_t val, size_t align) {
	return (val + align - 1) & ~(align - 1);
}

static void coalesce_forward(struct heap_block *blk) {
	while (blk && blk->free && blk->next && blk->next->free) {
		struct heap_block *nxt = blk->next;
		blk->size += sizeof(struct heap_block) + nxt->size;
		blk->next = nxt->next;
		if (nxt->next) {
			nxt->next->prev = blk;
		}
	}
}

static bool heap_grow(size_t min_payload_bytes) {
	size_t total_needed = sizeof(struct heap_block) + align_up(min_payload_bytes, HEAP_ALIGN);
	size_t pages = (total_needed + 4096ULL - 1) / 4096ULL;

	// Note: pmm_alloc_page() returns single pages; for multi-page growth,
	// either allocate 1 page per call or implement a contiguous page allocator.
	uint64_t phys = pmm_alloc_page();
	if (!phys) return false;

	struct heap_block *blk = (struct heap_block *)phys_to_virt(phys);
	blk->size = (pages * 4096ULL) - sizeof(struct heap_block);
	blk->free = true;
	blk->next = NULL;
	blk->prev = NULL;

	if (!heap_head) {
		heap_head = blk;
	} else {
		struct heap_block *cur = heap_head;
		while (cur->next) cur = cur->next;
		cur->next = blk;
		blk->prev = cur;
		coalesce_forward(cur);
	}

	return true;
}

void *kalloc(size_t size) {
	if (size == 0) return NULL;
	size = align_up(size, HEAP_ALIGN);

	struct heap_block *cur = heap_head;
	while (cur) {
		if (cur->free && cur->size >= size) {
			// Split block if enough room remains for another header + aligned payload
			size_t min_split = sizeof(struct heap_block) + HEAP_ALIGN;
			if (cur->size >= size + min_split) {
				uint8_t *payload = (uint8_t *)(cur + 1);
				struct heap_block *split = (struct heap_block *)(payload + size);
				split->size = cur->size - size - sizeof(struct heap_block);
				split->free = true;
				split->next = cur->next;
				split->prev = cur;
				if (cur->next) cur->next->prev = split;
				cur->next = split;
				cur->size = size;
			}
			cur->free = false;
			return (void *)(cur + 1);
		}
		cur = cur->next;
	}

	if (!heap_grow(size)) return NULL;
	return kalloc(size);
}

void kfree(void *ptr) {
	if (!ptr) return;

	struct heap_block *blk = ((struct heap_block *)ptr) - 1;
	blk->free = true;

	coalesce_forward(blk);
	if (blk->prev && blk->prev->free) {
		coalesce_forward(blk->prev);
	}
}
