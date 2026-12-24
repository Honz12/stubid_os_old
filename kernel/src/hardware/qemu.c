#include "qemu.h"
#include "io.h"
#include "serial.h"
#include "../libs/stdio.h"

void qemu_shutdown(void) {
	// QEMU / Bochs ACPI power-off (commonly works on q35 / pc)
	outw(0x604, 0x2000);

	// Fallback for PIIX4 PM on older PC emulation
	outw(0xB001, 0x2000);
}

__attribute__((noreturn)) void qemu_reboot(void) {
	fputs(&serial, "--------------------- REBOOT ---------------------\n");

	// Wait until PS/2 input buffer (bit 1 of status port 0x64) is clear
	while ((inb(0x64) & 0x02) != 0) {
		__asm__ volatile("pause");
	}

	// Pulse CPU reset line
	outb(0x64, 0xFE);

	for (;;) {
		__asm__ volatile("cli; hlt" ::: "memory");
	}
}

