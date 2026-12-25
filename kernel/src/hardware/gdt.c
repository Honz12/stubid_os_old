#include "gdt.h"
#include "../libs/string.h"

static void *gdt_memset(void *dst, int v, size_t n) {
	uint8_t *p = (uint8_t *)dst;
	for (size_t i = 0; i < n; i++) p[i] = (uint8_t)v;
	return dst;
}

struct __attribute__((packed)) gdt_ptr {
	uint16_t limit;
	uint64_t base;
};

static struct tss_entry tss;

static uint64_t gdt[7];

static void gdt_set_tss(int idx, uint64_t base, uint32_t limit) {
	gdt[idx]     = (limit & 0xFFFFULL)
	             | ((base & 0xFFFFFFULL) << 16)
	             | (0x89ULL << 40)           // type=9 (64-bit available TSS), P=1
	             | (((uint64_t)limit & 0xF0000ULL) << 32)
	             | (((base >> 24) & 0xFFULL) << 56);
	gdt[idx + 1] = (base >> 32) & 0xFFFFFFFFULL;
}

void gdt_load_and_reload_segments(void) {
	gdt_memset(&tss, 0, sizeof(tss));
	tss.iomap_base = sizeof(tss);

	gdt[0] = 0x0000000000000000ULL; // null
	gdt[1] = 0x00209A0000000000ULL; // 0x08 kernel code (L=1, DPL=0)
	gdt[2] = 0x0000920000000000ULL; // 0x10 kernel data (DPL=0)
	gdt[3] = 0x0000F20000000000ULL; // 0x18 user data   (DPL=3)
	gdt[4] = 0x0020FA0000000000ULL; // 0x20 user code64 (L=1, DPL=3)
	gdt[5] = 0;
	gdt[6] = 0;
	gdt_set_tss(5, (uint64_t)&tss, (uint32_t)sizeof(tss) - 1);

	struct gdt_ptr ptr = {
		.limit = (uint16_t)(sizeof(gdt) - 1),
		.base  = (uint64_t)&gdt[0],
	};

	__asm__ volatile(
		"lgdt %[ptr]\n\t"
		"mov $0x10, %%ax\n\t"
		"mov %%ax, %%ds\n\t"
		"mov %%ax, %%es\n\t"
		"mov %%ax, %%fs\n\t"
		"mov %%ax, %%gs\n\t"
		"mov %%ax, %%ss\n\t"
		"pushq $0x08\n\t"
		"leaq 1f(%%rip), %%rax\n\t"
		"pushq %%rax\n\t"
		"lretq\n\t"
		"1:\n\t"
		:
		: [ptr] "m"(ptr)
		: "ax", "memory"
	);

	__asm__ volatile("ltr %w0" :: "r"((uint16_t)TSS_SEL) : "memory");
}

void tss_set_rsp0(uint64_t rsp0) {
	tss.rsp0 = rsp0;
}

struct tss_entry *gdt_get_tss(void) {
	return &tss;
}
