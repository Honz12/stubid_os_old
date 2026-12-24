#include "display.h"

// Scale an 8-bit colour channel value to the size the framebuffer gives the
// channel and move it into place within a pixel.
static uint32_t fb_channel(uint8_t value, uint8_t mask_size, uint8_t mask_shift) {
	uint64_t max = ((uint64_t)1 << mask_size) - 1;
	return (uint32_t)((value * max / 255) << mask_shift);
}

// Build a pixel from 8-bit red, green, and blue values following the channel
// layout of the framebuffer.
static uint32_t fb_pixel(struct limine_framebuffer *fb, uint8_t red, uint8_t green, uint8_t blue) {
	return fb_channel(red, fb->red_mask_size, fb->red_mask_shift)
		 | fb_channel(green, fb->green_mask_size, fb->green_mask_shift)
		 | fb_channel(blue, fb->blue_mask_size, fb->blue_mask_shift);
}

void fb_draw_pixel(
	struct limine_framebuffer *fb,
	uint32_t x, uint32_t y,
	Color c
) {
	if (x >= fb->width) {
		return;
	}

	if (y >= fb->height) {
		return;
	}

	volatile uint32_t *fb_ptr = fb->address;
	fb_ptr[y * (fb->pitch / 4) + x] = fb_pixel(fb, c.r, c.g, c.b);
}

inline Color mul_colors(Color a, Color b) {
	return (Color){
		a.r * b.r / 255,
		a.g * b.g / 255,
		a.b * b.b / 255
	};
}

static inline uint8_t clamp_color_channel(int c) {
	if (c < 0) {
		return 0;
	}
	if (c > 255) {
		return 255;
	}
	return c;
}

inline Color mix_colors(Color a, Color b, uint8_t r) {
	uint8_t ir = 255 - r;
	return (Color){
		clamp_color_channel(a.r * r / 255 + b.r * ir / 255),
		clamp_color_channel(a.g * r / 255 + b.g * ir / 255),
		clamp_color_channel(a.b * r / 255 + b.b * ir / 255)
	};
}

void fb_draw_char(
	struct limine_framebuffer *fb,
	struct rastor_mono_ascii_font *font,
	uint32_t x, uint32_t y,
	char c, Color fg, Color bg
) {
	for (int ix = 0; ix < font->char_width; ix++) {
		for (int iy = 0; iy < font->char_height; iy++) {
			uint8_t brightness = font->characters[(uint8_t)c][ix + iy * font->char_width];

			fb_draw_pixel(fb, x + ix, y + iy, mix_colors(fg, bg, brightness));
			//fb_draw_pixel(fb, x + ix, y + iy, brightness > 128 ? fg : bg);
		}
	}
}

UVec fb_draw_string(
	struct limine_framebuffer *fb,
	struct rastor_mono_ascii_font *font,
	UVec pos, char *str,
	Color fg, Color bg
) {
	while (*str) {
		fb_draw_char(fb, font, pos.x, pos.y, *str, fg, bg);
		pos.x += font->char_width;
		str++;
	}
	return pos;
}

void fb_draw_rect(
	struct limine_framebuffer *fb,
	uint32_t x, uint32_t y,
	uint32_t w, uint32_t h,
	Color c
) {
	for (uint32_t fx = 0; fx < w; fx++) {
		for (uint32_t fy = 0; fy < h; fy++) {
			fb_draw_pixel(fb, x + fx, y + fy, c);
		}
	}
}

