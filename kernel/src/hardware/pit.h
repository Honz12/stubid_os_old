#pragma once

#include <stdint.h>

// Program the 8253/8254 PIT channel 0 to generate periodic IRQ0 ticks.
void pit_init(uint32_t hz);
