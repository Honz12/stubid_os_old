#include "pit.h"
#include "io.h"

#define PIT_CMD_PORT 0x43
#define PIT_CH0_PORT 0x40
#define PIT_BASE_FREQ 1193182U

void pit_init(uint32_t hz) {
	if (hz == 0) return;
	uint32_t divisor = PIT_BASE_FREQ / hz;
	if (divisor > 0xFFFF) divisor = 0xFFFF;
	if (divisor == 0) divisor = 1;

	// Channel 0, lobyte/hibyte access, rate generator (mode 3), binary counter.
	outb(PIT_CMD_PORT, 0x36);
	outb(PIT_CH0_PORT, (uint8_t)(divisor & 0xFF));
	outb(PIT_CH0_PORT, (uint8_t)((divisor >> 8) & 0xFF));
}
