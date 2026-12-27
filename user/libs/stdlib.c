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

static size_t align8(size_t n) { return (n + 7) & ~(size_t)7; }

void *malloc(size_t size) {
	if (size == 0) return NULL;
	if (!heap_ready) heap_init();
	size = align8(size);
	block_hdr_t *cur = heap_head;
	while (cur) {
		if (cur->free && cur->size >= size) {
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
	if (nmemb != 0 && size > (size_t)-1 / nmemb) return NULL;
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
	if (hdr->size >= align8(size)) return ptr;
	void *n = malloc(size);
	if (!n) return NULL;
	unsigned char *dst = (unsigned char *)n;
	unsigned char *src = (unsigned char *)ptr;
	size_t copy = hdr->size < size ? hdr->size : size;
	for (size_t i = 0; i < copy; i++) dst[i] = src[i];
	free(ptr);
	return n;
}

static int is_space(char c) { return c==' '||c=='\t'||c=='\n'||c=='\r'||c=='\f'||c=='\v'; }
static int digit_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'z') return c - 'a' + 10;
	if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
	return -1;
}

long long strtoll(const char *nptr, char **endptr, int base) {
	const char *s = nptr;
	while (*s && is_space(*s)) s++;
	int sign = 1;
	if (*s == '+') s++;
	else if (*s == '-') { sign = -1; s++; }

	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		base = 16; s += 2;
	} else if ((base == 0 || base == 2) && s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
		base = 2; s += 2;
	} else if (base == 0 && s[0] == '0') {
		base = 8; s++;
	} else if (base == 0) {
		base = 10;
	}
	if (base < 2 || base > 36) { if (endptr) *endptr = (char *)nptr; return 0; }

	unsigned long long acc = 0;
	int any = 0;
	while (*s) {
		int dv = digit_val(*s);
		if (dv < 0 || dv >= base) break;
		any = 1;
		acc = acc * (unsigned long long)base + (unsigned long long)dv;
		s++;
	}
	if (!any) { if (endptr) *endptr = (char *)nptr; return 0; }
	if (endptr) *endptr = (char *)s;
	return sign < 0 ? -(long long)acc : (long long)acc;
}

unsigned long long strtoull(const char *nptr, char **endptr, int base) {
	const char *s = nptr;
	while (*s && is_space(*s)) s++;
	int sign = 1;
	if (*s == '+') s++;
	else if (*s == '-') { sign = -1; s++; }
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
	else if ((base == 0 || base == 2) && s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) { base = 2; s += 2; }
	else if (base == 0 && s[0] == '0') { base = 8; s++; }
	else if (base == 0) { base = 10; }
	if (base < 2 || base > 36) { if (endptr) *endptr = (char *)nptr; return 0; }
	unsigned long long acc = 0; int any = 0;
	while (*s) { int dv = digit_val(*s); if (dv < 0 || dv >= base) break; any = 1; acc = acc * (unsigned long long)base + (unsigned long long)dv; s++; }
	if (!any) { if (endptr) *endptr = (char *)nptr; return 0; }
	if (endptr) *endptr = (char *)s;
	return sign < 0 ? (unsigned long long)(-(long long)acc) : acc;
}

long strtol(const char *nptr, char **endptr, int base) { return (long)strtoll(nptr, endptr, base); }
unsigned long strtoul(const char *nptr, char **endptr, int base) { return (unsigned long)strtoull(nptr, endptr, base); }
int atoi(const char *nptr) { return (int)strtol(nptr, NULL, 10); }
long atol(const char *nptr) { return strtol(nptr, NULL, 10); }
long long atoll(const char *nptr) { return strtoll(nptr, NULL, 10); }

int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }

div_t div(int numer, int denom) { div_t r; r.quot = numer / denom; r.rem = numer % denom; return r; }
ldiv_t ldiv(long numer, long denom) { ldiv_t r; r.quot = numer / denom; r.rem = numer % denom; return r; }
lldiv_t lldiv(long long numer, long long denom) { lldiv_t r; r.quot = numer / denom; r.rem = numer % denom; return r; }

static unsigned int g_rand_state = 1;
int rand(void) {
	g_rand_state = g_rand_state * 1103515245u + 12345u;
	return (int)((g_rand_state / 65536u) % ((unsigned int)RAND_MAX + 1u));
}
void srand(unsigned int seed) { g_rand_state = seed; }

static void (*atexit_funcs[32])(void);
static int atexit_count = 0;

int atexit(void (*func)(void)) {
	if (!func) return -1;
	if (atexit_count >= 32) return -1;
	atexit_funcs[atexit_count++] = func;
	return 0;
}

void _Exit(int status) {
	sys_exit(status);
	for (;;) __asm__ volatile("hlt");
}

void exit(int status) {
	while (atexit_count > 0) {
		atexit_count--;
		void (*fn)(void) = atexit_funcs[atexit_count];
		atexit_funcs[atexit_count] = NULL;
		if (fn) fn();
	}
	_Exit(status);
}

void abort(void) {
	_Exit(134);
}

char *getenv(const char *name) {
	(void)name;
	return NULL; /* no environment yet */
}

int system(const char *command) {
	(void)command;
	return -1; /* no shell spawn from libc */
}

/* Simple insertion sort (stable, small, safe) */
void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *)) {
	if (!base || !compar || nmemb < 2 || size == 0) return;
	unsigned char *arr = (unsigned char *)base;
	unsigned char tmp_stack[64];
	unsigned char *tmp = tmp_stack;
	unsigned char *heap = NULL;
	if (size > sizeof(tmp_stack)) {
		heap = (unsigned char *)malloc(size);
		if (!heap) return;
		tmp = heap;
	}
	for (size_t i = 1; i < nmemb; i++) {
		for (size_t k = 0; k < size; k++) tmp[k] = arr[i * size + k];
		size_t j = i;
		while (j > 0 && compar(arr + (j - 1) * size, tmp) > 0) {
			for (size_t k = 0; k < size; k++) arr[j * size + k] = arr[(j - 1) * size + k];
			j--;
		}
		for (size_t k = 0; k < size; k++) arr[j * size + k] = tmp[k];
	}
	if (heap) free(heap);
}

void *bsearch(const void *key, const void *base, size_t nmemb, size_t size,
              int (*compar)(const void *, const void *)) {
	if (!key || !base || !compar || size == 0) return NULL;
	size_t lo = 0, hi = nmemb;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		const void *p = (const unsigned char *)base + mid * size;
		int c = compar(key, p);
		if (c == 0) return (void *)p;
		if (c > 0) lo = mid + 1;
		else hi = mid;
	}
	return NULL;
}
