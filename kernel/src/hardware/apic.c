#include "apic.h"
#include <stdint.h>

#define IA32_APIC_BASE_MSR 0x1B
#define APIC_BASE_ENABLE   (1u << 11)

void apic_disable(void) {
	uint32_t low, high;

	__asm__ volatile(
		"rdmsr"
		: "=a"(low), "=d"(high)
		: "c"(IA32_APIC_BASE_MSR)
	);

	low &= ~APIC_BASE_ENABLE;

	__asm__ volatile(
		"wrmsr"
		:
		: "a"(low), "d"(high), "c"(IA32_APIC_BASE_MSR)
	);
}
