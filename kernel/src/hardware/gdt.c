#include "gdt.h"

struct __attribute__((packed)) gdt_ptr {
	uint16_t limit;
	uint64_t base;
};

// Null (0x00), 64-bit code (0x08), data (0x10)
// Must be writable: the CPU sets the accessed bit when a selector is loaded.
static uint64_t gdt[3] = {
	0x0000000000000000ULL,
	0x00209A0000000000ULL, // L=1, P=1, DPL=0, S=1, Exec/Read
	0x0000920000000000ULL, // P=1, DPL=0, S=1, Read/Write
};

void gdt_load_and_reload_segments(void) {
	struct gdt_ptr ptr = {
		.limit = (uint16_t)(sizeof(gdt) - 1),
		.base  = (uint64_t)&gdt[0],
	};

	__asm__ volatile(
		"lgdt %[ptr]\n\t"
		// Reload data segments with selector 0x10
		"mov $0x10, %%ax\n\t"
		"mov %%ax, %%ds\n\t"
		"mov %%ax, %%es\n\t"
		"mov %%ax, %%fs\n\t"
		"mov %%ax, %%gs\n\t"
		"mov %%ax, %%ss\n\t"
		// Reload CS with selector 0x08 via far return (retfq)
		"pushq $0x08\n\t"
		"leaq 1f(%%rip), %%rax\n\t"
		"pushq %%rax\n\t"
		"lretq\n\t"
		"1:\n\t"
		:
		: [ptr] "m"(ptr)
		: "ax", "memory"
	);
}

