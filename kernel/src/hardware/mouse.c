#include "mouse.h"
#include "io.h"
#include "pic.h"
#include "../libs/stdio.h"
#include <stdint.h>
#include <stddef.h>

#define PS2_DATA    0x60
#define PS2_STATUS  0x64
#define PS2_CMD     0x64

#define MOUSE_IRQ   12

static struct mouse_state g_mouse;
static struct limine_framebuffer *g_fb;
static uint8_t packet[3];
static uint8_t packet_idx;
static int cursor_visible;
static int32_t last_draw_x = -1;
static int32_t last_draw_y = -1;
static uint32_t cursor_back[12 * 16];
static int cursor_back_valid;

/* Simple arrow cursor (12x16), 1 = white border, 2 = black fill, 0 = transparent */
static const uint8_t cursor_bitmap[16][12] = {
	{1,0,0,0,0,0,0,0,0,0,0,0},
	{1,1,0,0,0,0,0,0,0,0,0,0},
	{1,2,1,0,0,0,0,0,0,0,0,0},
	{1,2,2,1,0,0,0,0,0,0,0,0},
	{1,2,2,2,1,0,0,0,0,0,0,0},
	{1,2,2,2,2,1,0,0,0,0,0,0},
	{1,2,2,2,2,2,1,0,0,0,0,0},
	{1,2,2,2,2,2,2,1,0,0,0,0},
	{1,2,2,2,2,2,2,2,1,0,0,0},
	{1,2,2,2,2,2,1,1,1,1,0,0},
	{1,2,2,1,2,2,1,0,0,0,0,0},
	{1,2,1,0,1,2,2,1,0,0,0,0},
	{1,1,0,0,1,2,2,1,0,0,0,0},
	{0,0,0,0,0,1,2,2,1,0,0,0},
	{0,0,0,0,0,1,2,2,1,0,0,0},
	{0,0,0,0,0,0,1,1,0,0,0,0},
};

static inline void ps2_wait_in(void) {
	for (int i = 0; i < 100000; i++) {
		if ((inb(PS2_STATUS) & 0x02) == 0) return;
	}
}

static inline void ps2_wait_out(void) {
	for (int i = 0; i < 100000; i++) {
		if (inb(PS2_STATUS) & 0x01) return;
	}
}

static void ps2_write_cmd(uint8_t cmd) {
	ps2_wait_in();
	outb(PS2_CMD, cmd);
}

static void ps2_write_data(uint8_t data) {
	ps2_wait_in();
	outb(PS2_DATA, data);
}

static uint8_t ps2_read_data(void) {
	ps2_wait_out();
	return inb(PS2_DATA);
}

static void mouse_write(uint8_t cmd) {
	ps2_write_cmd(0xD4);
	ps2_write_data(cmd);
}

static int mouse_read_ack(void) {
	uint8_t v = ps2_read_data();
	return v == 0xFA;
}

static inline uint32_t fb_get_pixel(uint32_t x, uint32_t y) {
	volatile uint32_t *fbp = (volatile uint32_t *)g_fb->address;
	return fbp[y * (g_fb->pitch / 4) + x];
}

static inline void fb_put_pixel(uint32_t x, uint32_t y, uint32_t v) {
	volatile uint32_t *fbp = (volatile uint32_t *)g_fb->address;
	fbp[y * (g_fb->pitch / 4) + x] = v;
}

static uint32_t pack_color(uint8_t r, uint8_t g, uint8_t b) {
	uint32_t pr = ((uint32_t)r * (((uint64_t)1 << g_fb->red_mask_size) - 1) / 255) << g_fb->red_mask_shift;
	uint32_t pg = ((uint32_t)g * (((uint64_t)1 << g_fb->green_mask_size) - 1) / 255) << g_fb->green_mask_shift;
	uint32_t pb = ((uint32_t)b * (((uint64_t)1 << g_fb->blue_mask_size) - 1) / 255) << g_fb->blue_mask_shift;
	return pr | pg | pb;
}

static void cursor_restore(void) {
	if (!g_fb || !cursor_back_valid) return;
	for (int y = 0; y < 16; y++) {
		int py = last_draw_y + y;
		if (py < 0 || (uint32_t)py >= g_fb->height) continue;
		for (int x = 0; x < 12; x++) {
			int px = last_draw_x + x;
			if (px < 0 || (uint32_t)px >= g_fb->width) continue;
			fb_put_pixel((uint32_t)px, (uint32_t)py, cursor_back[y * 12 + x]);
		}
	}
	cursor_back_valid = 0;
}

static void cursor_draw(void) {
	if (!g_fb || !cursor_visible) return;
	int32_t bx = g_mouse.x;
	int32_t by = g_mouse.y;

	/* save background */
	for (int y = 0; y < 16; y++) {
		int py = by + y;
		for (int x = 0; x < 12; x++) {
			int px = bx + x;
			if (py < 0 || (uint32_t)py >= g_fb->height || px < 0 || (uint32_t)px >= g_fb->width)
				cursor_back[y * 12 + x] = 0;
			else
				cursor_back[y * 12 + x] = fb_get_pixel((uint32_t)px, (uint32_t)py);
		}
	}
	last_draw_x = bx;
	last_draw_y = by;
	cursor_back_valid = 1;

	uint32_t white = pack_color(255, 255, 255);
	uint32_t black = pack_color(0, 0, 0);
	for (int y = 0; y < 16; y++) {
		int py = by + y;
		if (py < 0 || (uint32_t)py >= g_fb->height) continue;
		for (int x = 0; x < 12; x++) {
			int px = bx + x;
			if (px < 0 || (uint32_t)px >= g_fb->width) continue;
			uint8_t v = cursor_bitmap[y][x];
			if (v == 1) fb_put_pixel((uint32_t)px, (uint32_t)py, white);
			else if (v == 2) fb_put_pixel((uint32_t)px, (uint32_t)py, black);
		}
	}
}

static void mouse_apply_packet(void) {
	uint8_t flags = packet[0];
	if (flags & 0xC0) return; /* overflow */

	int dx = (int)packet[1];
	int dy = (int)packet[2];
	if (flags & 0x10) dx -= 256;
	if (flags & 0x20) dy -= 256;

	cursor_restore();

	g_mouse.buttons = flags & 0x07;
	g_mouse.x += dx;
	g_mouse.y -= dy; /* PS/2 Y is up */

	if (g_fb) {
		if (g_mouse.x < 0) g_mouse.x = 0;
		if (g_mouse.y < 0) g_mouse.y = 0;
		if ((uint32_t)g_mouse.x >= g_fb->width) g_mouse.x = (int32_t)g_fb->width - 1;
		if ((uint32_t)g_mouse.y >= g_fb->height) g_mouse.y = (int32_t)g_fb->height - 1;
	}

	cursor_draw();
}

void mouse_irq_handler(void) {
	uint8_t status = inb(PS2_STATUS);
	if ((status & 0x01) == 0) {
		pic_send_eoi(MOUSE_IRQ);
		return;
	}
	/* Only handle AUX (mouse) data here */
	if ((status & 0x20) == 0) {
		pic_send_eoi(MOUSE_IRQ);
		return;
	}

	uint8_t data = inb(PS2_DATA);

	if (packet_idx == 0 && (data & 0x08) == 0) {
		/* out of sync; first byte must have bit 3 set */
		pic_send_eoi(MOUSE_IRQ);
		return;
	}

	packet[packet_idx++] = data;
	if (packet_idx == 3) {
		packet_idx = 0;
		mouse_apply_packet();
	}

	pic_send_eoi(MOUSE_IRQ);
}

void mouse_init(struct limine_framebuffer *fb) {
	g_fb = fb;
	g_mouse.x = fb ? (int32_t)fb->width / 2 : 0;
	g_mouse.y = fb ? (int32_t)fb->height / 2 : 0;
	g_mouse.buttons = 0;
	g_mouse.present = 0;
	packet_idx = 0;

	/* Enable auxiliary (mouse) device */
	ps2_write_cmd(0xA8);

	/* Enable IRQ12 in controller command byte */
	ps2_write_cmd(0x20); /* read command byte */
	uint8_t cmd = ps2_read_data();
	cmd |= 0x02;  /* enable IRQ12 */
	cmd &= ~0x20; /* enable aux clock */
	ps2_write_cmd(0x60);
	ps2_write_data(cmd);

	/* Reset/defaults and enable reporting */
	mouse_write(0xF6); mouse_read_ack();
	mouse_write(0xF4); mouse_read_ack();

	cursor_visible = 1;
	g_mouse.present = 1;
	cursor_draw();

	printf("mouse: initialized\n");
}

const struct mouse_state *mouse_get_state(void) {
	return &g_mouse;
}
