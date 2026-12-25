#pragma once

#include <stdint.h>

typedef volatile uint32_t spinlock_t;

// Acquire a spinlock with local interrupts disabled. Returns the saved RFLAGS
// so the caller can restore them with spin_unlock_irq().
static inline uint64_t spin_lock_irq(spinlock_t *lock) {
	uint64_t flags;
	__asm__ volatile("pushfq\n\tpopq %0\n\tcli" : "=r"(flags) :: "memory");
	while (__sync_lock_test_and_set((volatile uint32_t *)lock, 1)) {
		__asm__ volatile("pause" ::: "memory");
	}
	return flags;
}

static inline void spin_unlock_irq(spinlock_t *lock, uint64_t flags) {
	__sync_lock_release((volatile uint32_t *)lock);
	__asm__ volatile("pushq %0\n\tpopfq" :: "r"(flags) : "memory");
}
