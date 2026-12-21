#pragma once

#include <stdint.h>

static inline void outb(uint16_t port, uint8_t value) {
	__asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
	uint8_t value;
	__asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
	return value;
}

// A short port write to a dummy port; some older 8259 PICs need this between
// initialization bytes.
static inline void io_wait(void) {
	outb(0x80, 0);
}
