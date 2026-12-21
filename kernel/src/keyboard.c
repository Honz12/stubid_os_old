#include "keyboard.h"
#include "io.h"
#include "pic.h"
#include "stdio.h"

#define PS2_DATA_PORT 0x60
#define KEYBOARD_IRQ  1

void ps2_keyboard_irq_handler(void) {
	uint8_t scancode = inb(PS2_DATA_PORT);

	// Step-by-step test: show the raw scancode as soon as a key is pressed.
	printf("scancode: 0x%X\n", scancode);

	// Without an EOI the PIC will not deliver another IRQ 1.
	pic_send_eoi(KEYBOARD_IRQ);
}
