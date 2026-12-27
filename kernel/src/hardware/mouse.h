#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <limine.h>

struct mouse_state {
	int32_t x;
	int32_t y;
	uint8_t buttons; /* bit0=left, bit1=right, bit2=middle */
	int present;
};

void mouse_init(struct limine_framebuffer *fb);
void mouse_irq_handler(void);
const struct mouse_state *mouse_get_state(void);
