#include "keyboard.h"
#include "../hardware/io.h"
#include "../hardware/pic.h"
#include "../hardware/sched.h"

#include <stdint.h>

#define PS2_DATA_PORT  0x60
#define KEYBOARD_IRQ   1
#define KEY_RING_SIZE  256

static volatile int key_ring[KEY_RING_SIZE];
static volatile uint32_t key_head;
static volatile uint32_t key_tail;
static volatile bool shift_down;
static volatile bool ctrl_down;
static volatile bool extended;

static const int unshifted[128] = {
	[0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4', [0x06] = '5',
	[0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9', [0x0B] = '0',
	[0x0C] = '-', [0x0D] = '=', [0x0E] = KEY_BACKSPACE, [0x0F] = '\t',
	[0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
	[0x15] = 'y', [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
	[0x1A] = '[', [0x1B] = ']', [0x1C] = '\n',
	[0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
	[0x23] = 'h', [0x24] = 'j', [0x25] = 'k', [0x26] = 'l',
	[0x27] = ';', [0x28] = '\'', [0x29] = '`', [0x2B] = '\\',
	[0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
	[0x31] = 'n', [0x32] = 'm',
	[0x33] = ',', [0x34] = '.', [0x35] = '/', [0x39] = ' ',
	[0x47] = KEY_KP_7, [0x48] = KEY_KP_8, [0x49] = KEY_KP_9, [0x4A] = KEY_KP_MINUS,
	[0x4B] = KEY_KP_4, [0x4C] = KEY_KP_5, [0x4D] = KEY_KP_6, [0x4E] = KEY_KP_PLUS,
	[0x4F] = KEY_KP_1, [0x50] = KEY_KP_2, [0x51] = KEY_KP_3,
	[0x52] = KEY_KP_0, [0x53] = KEY_KP_DOT, [0x37] = KEY_KP_STAR
};

static const int shifted[128] = {
	[0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$', [0x06] = '%',
	[0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(', [0x0B] = ')',
	[0x0C] = '_', [0x0D] = '+', [0x0E] = KEY_BACKSPACE, [0x0F] = '\t',
	[0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T',
	[0x15] = 'Y', [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P',
	[0x1A] = '{', [0x1B] = '}', [0x1C] = '\n',
	[0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G',
	[0x23] = 'H', [0x24] = 'J', [0x25] = 'K', [0x26] = 'L',
	[0x27] = ':', [0x28] = '"', [0x29] = '~', [0x2B] = '|',
	[0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B',
	[0x31] = 'N', [0x32] = 'M',
	[0x33] = '<', [0x34] = '>', [0x35] = '?', [0x39] = ' ',
	[0x47] = KEY_KP_7, [0x48] = KEY_KP_8, [0x49] = KEY_KP_9, [0x4A] = KEY_KP_MINUS,
	[0x4B] = KEY_KP_4, [0x4C] = KEY_KP_5, [0x4D] = KEY_KP_6, [0x4E] = KEY_KP_PLUS,
	[0x4F] = KEY_KP_1, [0x50] = KEY_KP_2, [0x51] = KEY_KP_3,
	[0x52] = KEY_KP_0, [0x53] = KEY_KP_DOT, [0x37] = KEY_KP_STAR
};

static void key_push_internal(int value) {
	if (value == 0) return;

	uint32_t next = (key_head + 1u) % KEY_RING_SIZE;
	if (next == key_tail) return; // Buffer full.

	key_ring[key_head] = value;
	key_head = next;
}

void keyboard_push(int value) { key_push_internal(value); }


bool keyboard_pop(int *out) {
	if (!out || key_tail == key_head) return false;

	*out = key_ring[key_tail];
	key_tail = (key_tail + 1u) % KEY_RING_SIZE;
	return true;
}

__attribute__((weak)) void usb_keyboard_poll(void) {}

int keyboard_getc(void) {
	int c;
	while (!keyboard_pop(&c)) {
		usb_keyboard_poll();
		if (keyboard_pop(&c)) break;
		sched_maybe_yield();
		__asm__ volatile("hlt" ::: "memory");
	}
	return c;
}

static int map_non_char(uint8_t code) {
	switch (code) {
		case 0x01: return KEY_ESCAPE;
		case 0x2A: return KEY_LEFT_SHIFT;
		case 0x36: return KEY_RIGHT_SHIFT;
		case 0x1D: return KEY_LEFT_CTRL;
		case 0x38: return KEY_LEFT_ALT;
		case 0x3A: return KEY_CAPS_LOCK;
		case 0x45: return KEY_NUM_LOCK;
		case 0x46: return KEY_SCROLL_LOCK;
		case 0x3B: return KEY_F1;
		case 0x3C: return KEY_F2;
		case 0x3D: return KEY_F3;
		case 0x3E: return KEY_F4;
		case 0x3F: return KEY_F5;
		case 0x40: return KEY_F6;
		case 0x41: return KEY_F7;
		case 0x42: return KEY_F8;
		case 0x43: return KEY_F9;
		case 0x44: return KEY_F10;
		case 0x57: return KEY_F11;
		case 0x58: return KEY_F12;
		case 0x1C: return KEY_KP_ENTER;
		default:   return 0;
	}
}

static int map_extended(uint8_t code) {
	switch (code) {
		case 0x47: return KEY_HOME;
		case 0x48: return KEY_UP;
		case 0x49: return KEY_PAGE_UP;
		case 0x4B: return KEY_LEFT;
		case 0x4D: return KEY_RIGHT;
		case 0x4F: return KEY_END;
		case 0x50: return KEY_DOWN;
		case 0x51: return KEY_PAGE_DOWN;
		case 0x52: return KEY_INSERT;
		case 0x53: return KEY_DELETE;
		case 0x1D: return KEY_RIGHT_CTRL;
		case 0x38: return KEY_RIGHT_ALT;
		case 0x35: return KEY_KP_SLASH;
		case 0x1C: return KEY_KP_ENTER;
		default:   return 0;
	}
}

void ps2_keyboard_irq_handler(void) {
	uint8_t status = inb(0x64);
	if (!(status & 0x01)) {
		pic_send_eoi(KEYBOARD_IRQ);
		return;
	}
	if (status & 0x20) {
		/* AUX (mouse) data pending; leave it for IRQ12 handler. */
		pic_send_eoi(KEYBOARD_IRQ);
		return;
	}
	uint8_t scancode = inb(PS2_DATA_PORT);

	// Drop multi-byte sequences we don't decode yet.
	if (scancode == 0xFA || scancode == 0xFE || scancode == 0xFF) {
		pic_send_eoi(KEYBOARD_IRQ);
		return;
	}
	if (scancode == 0xE1) {
		extended = false;
		pic_send_eoi(KEYBOARD_IRQ);
		return;
	}
	if (scancode == 0xE0) {
		extended = true;
		pic_send_eoi(KEYBOARD_IRQ);
		return;
	}

	bool released = (scancode & 0x80) != 0;
	uint8_t code = scancode & 0x7F;
	bool was_extended = extended;
	extended = false;

	if (was_extended) {
		if (code == 0x1D) {
			ctrl_down = !released;
			key_push_internal(KEY_RIGHT_CTRL);
		} else if (!released) {
			int key = map_extended(code);
			if (key == 0) {
				int ch = shift_down ? shifted[code] : unshifted[code];
				if (ch) key = ch;
			}
			if (key) key_push_internal(key);
		}
	} else if (code == 0x2A || code == 0x36) {
		shift_down = !released;
		key_push_internal(code == 0x2A ? KEY_LEFT_SHIFT : KEY_RIGHT_SHIFT);
	} else if (code == 0x1D) {
		ctrl_down = !released;
		key_push_internal(KEY_LEFT_CTRL);
	} else {
		int ch = shift_down ? shifted[code] : unshifted[code];
		if (ch) {
			if (!released) {
				if (ctrl_down && (ch == 'c' || ch == 'C')) {
					extern void sched_request_kill_fg(void);
					sched_request_kill_fg();
					key_push_internal(3); // ETX / Ctrl-C
				} else {
					key_push_internal(ch);
				}
			}
		} else {
			int key = map_non_char(code);
			if (key && !released) key_push_internal(key);
		}
	}

	pic_send_eoi(KEYBOARD_IRQ);
}
