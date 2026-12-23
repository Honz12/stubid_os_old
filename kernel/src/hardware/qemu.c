#include "qemu.h"

void qemu_shutdown(void) {
	// QEMU / Bochs ACPI power-off (commonly works on q35 / pc)
	outw(0x604, 0x2000);

	// Fallback for PIIX4 PM on older PC emulation
	outw(0xB001, 0x2000);
}

