#include <stdbool.h>
#include <stdint.h>
#include <stdnoreturn.h>
#include <limine.h>
#include "../libs/types.h"

inline Color mul_colors(Color a, Color b);
inline Color mix_colors(Color a, Color b, uint8_t r);

void fb_draw_pixel(
	struct limine_framebuffer *fb,
	uint32_t x, uint32_t y,
	Color c
);

void fb_draw_char(
	struct limine_framebuffer *fb,
	struct rastor_mono_ascii_font *font,
	uint32_t x, uint32_t y,
	char c, Color fg, Color bg
);

UVec fb_draw_string(
	struct limine_framebuffer *fb,
	struct rastor_mono_ascii_font *font,
	UVec pos,
	char *str, Color fg, Color bg
);

void fb_draw_rect(
	struct limine_framebuffer *fb,
	uint32_t x, uint32_t y,
	uint32_t w, uint32_t h,
	Color c
);

