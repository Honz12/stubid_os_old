#include "idt.h"

struct __attribute__((packed)) idt_entry {
	uint16_t offset_low;
	uint16_t selector;
	uint8_t ist;
	uint8_t type_attr;
	uint16_t offset_mid;
	uint32_t offset_high;
	uint32_t zero;
};

struct __attribute__((packed)) idt_ptr {
	uint16_t limit;
	uint64_t base;
};

static struct idt_entry idt[256];

void idt_set_gate(uint8_t vec, uint64_t handler, uint16_t selector, uint8_t type_attr) {
	idt[vec].offset_low  = (uint16_t)(handler & 0xFFFF);
	idt[vec].selector    = selector;
	idt[vec].ist         = 0;
	idt[vec].type_attr   = type_attr;
	idt[vec].offset_mid  = (uint16_t)((handler >> 16) & 0xFFFF);
	idt[vec].offset_high = (uint32_t)((handler >> 32) & 0xFFFFFFFF);
	idt[vec].zero        = 0;
}

void idt_load(void) {
	struct idt_ptr ptr = {
		.limit = (uint16_t)(sizeof(idt) - 1),
		.base  = (uint64_t)&idt[0],
	};
	__asm__ volatile("lidt %0" : : "m"(ptr) : "memory");
}

