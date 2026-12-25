#include "stdlib.h"
#include "syscalls.h"

typedef struct block_hdr {
	size_t size;
	int free;
	struct block_hdr *next;
} block_hdr_t;

#define HEAP_SIZE (64 * 1024)
static unsigned char heap_mem[HEAP_SIZE];
static block_hdr_t *heap_head = NULL;
static int heap_ready = 0;

static void heap_init(void) {
	heap_head = (block_hdr_t *)heap_mem;
	heap_head->size = HEAP_SIZE - sizeof(block_hdr_t);
	heap_head->free = 1;
	heap_head->next = NULL;
	heap_ready = 1;
}

static size_t align8(size_t n) {
	return (n + 7) & ~(size_t)7;
}

void *malloc(size_t size) {
	if (size == 0) return NULL;
	if (!heap_ready) heap_init();
	size = align8(size);

	block_hdr_t *cur = heap_head;
	while (cur) {
		if (cur->free && cur->size >= size) {
			/* split if enough room */
			size_t remain = cur->size - size;
			if (remain >= sizeof(block_hdr_t) + 8) {
				block_hdr_t *n = (block_hdr_t *)((unsigned char *)(cur + 1) + size);
				n->size = remain - sizeof(block_hdr_t);
				n->free = 1;
				n->next = cur->next;
				cur->next = n;
				cur->size = size;
			}
			cur->free = 0;
			return (void *)(cur + 1);
		}
		cur = cur->next;
	}
	return NULL;
}

void free(void *ptr) {
	if (!ptr) return;
	block_hdr_t *hdr = ((block_hdr_t *)ptr) - 1;
	hdr->free = 1;
	/* coalesce */
	block_hdr_t *cur = heap_head;
	while (cur && cur->next) {
		if (cur->free && cur->next->free) {
			cur->size += sizeof(block_hdr_t) + cur->next->size;
			cur->next = cur->next->next;
			continue;
		}
		cur = cur->next;
	}
}

void *calloc(size_t nmemb, size_t size) {
	size_t total = nmemb * size;
	void *p = malloc(total);
	if (!p) return NULL;
	unsigned char *c = (unsigned char *)p;
	for (size_t i = 0; i < total; i++) c[i] = 0;
	return p;
}

void *realloc(void *ptr, size_t size) {
	if (!ptr) return malloc(size);
	if (size == 0) { free(ptr); return NULL; }
	block_hdr_t *hdr = ((block_hdr_t *)ptr) - 1;
	if (hdr->size >= size) return ptr;
	void *n = malloc(size);
	if (!n) return NULL;
	unsigned char *dst = (unsigned char *)n;
	unsigned char *src = (unsigned char *)ptr;
	for (size_t i = 0; i < hdr->size; i++) dst[i] = src[i];
	free(ptr);
	return n;
}

int atoi(const char *nptr) { return (int)atol(nptr); }

long atol(const char *nptr) {
	long sign = 1;
	long val = 0;
	while (*nptr == ' ' || *nptr == '\t' || *nptr == '\n') nptr++;
	if (*nptr == '-') { sign = -1; nptr++; }
	else if (*nptr == '+') nptr++;
	while (*nptr >= '0' && *nptr <= '9') {
		val = val * 10 + (*nptr - '0');
		nptr++;
	}
	return sign * val;
}

int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }

void exit(int status) {
	sys_exit(status);
	for (;;) __asm__ volatile("hlt");
}
