#include "term.h"
#include "keyboard.h"

#define TERM_WIDTH 80
#define TERM_HEIGHT 25
#define TERM_TAB_SIZE 4

struct term_cell {
	char c;
	uint8_t color;
};

struct term_data {
	uint64_t active_stream_id;
	struct limine_framebuffer *fb;
	struct rastor_mono_ascii_font *font;

	struct term_cell cbuffer[TERM_WIDTH * TERM_HEIGHT];
	uint32_t caret;
	uint8_t print_color;

	UVec origin;
};

// for now we have no allocator so we use one variable (only one terminal instance at a time)
static struct term_data termd;

const Color term_colors[16] = {
	DBLACK,
	DRED,
	DGREEN,
	DYELLOW,
	DBLUE,
	DMAGENTA,
	DCYAN,
	DWHITE,

	LBLACK,
	LRED,
	LGREEN,
	LYELLOW,
	LBLUE,
	LMAGENTA,
	LCYAN,
	LWHITE
};

static void term_scroll(struct term_data *term) {
	const uint32_t total_cells = TERM_WIDTH * TERM_HEIGHT;
	const uint32_t last_row_start = total_cells - TERM_WIDTH;

	// Posun řádků [1 .. TERM_HEIGHT-1] na [0 .. TERM_HEIGHT-2]
	memmove(
		&term->cbuffer[0],
		&term->cbuffer[TERM_WIDTH],
		last_row_start * sizeof(struct term_cell)
	);

	for (uint32_t i = last_row_start; i < total_cells; i++) {
		term->cbuffer[i] = (struct term_cell){ ' ', term->print_color };
	}

	term->caret -= TERM_WIDTH;
}

static void term_send(void *data, size_t size, struct io_stream *stream) {
	if (stream->data_size != sizeof(struct term_data)) return;
	struct term_data *term = (struct term_data*)stream->data;
	
	if (size == sizeof(char)) {
		char c = *((char*)data);
		if (c == '\n') {
			term->caret = (term->caret / TERM_WIDTH + 1) * TERM_WIDTH;
		} else if (c == '\t') {
			term->caret = (term->caret / TERM_TAB_SIZE + 1) * TERM_TAB_SIZE;
		} else {
			term->cbuffer[term->caret].c = c;
			term->cbuffer[term->caret].color = term->print_color;

			uint32_t gx = term->caret % TERM_WIDTH;
			uint32_t gy = term->caret / TERM_WIDTH;

			fb_draw_char(
				term->fb, term->font,
				gx * term->font->char_width + term->origin.x,
				gy * term->font->char_height + term->origin.y,
				c, term_colors[term->cbuffer[term->caret].color & 0x0F],
				term_colors[term->cbuffer[term->caret].color >> 4]
			);

			term->caret++;
		}
		if (term->caret >= TERM_WIDTH * TERM_HEIGHT) {
			// move from [TERM_WIDTH:TERM_WIDTH * TERM_HEIGHT] to
			// [0:TERM_WIDTH * (TERM_HEIGHT - 1)]

			term_scroll(term);
			stream->flush(stream);
		}
	}

	if (size == sizeof(uint8_t) * 2) {
		// special code
		uint8_t code = ((uint8_t*)data)[0];
		uint8_t value = ((uint8_t*)data)[1];

		switch (code) {
			case 0x00: // clear
				{
					for (int i = 0; i < TERM_WIDTH * TERM_HEIGHT; i++) {
						term->cbuffer[i] = (struct term_cell){ ' ', term->print_color };
					}
					term->caret = 0;
				}
				break;
			case 0x01: // move caret X
				{
					int y = term->caret / TERM_WIDTH;
					term->caret = y * TERM_WIDTH + value;
				}
				break;
			case 0x02: // move caret Y
				{
					int x = term->caret % TERM_WIDTH;
					term->caret = value * TERM_WIDTH + x;
				}
				break;
			case 0x03: // change color
				{
					term->print_color = value;
				}
				break;
		}
	}
}

static void term_get(void *dest, size_t size, struct io_stream *stream) {
	(void)stream;
	if (!dest || size == 0) return;

	char *out = (char *)dest;
	for (size_t i = 0; i < size; i++) {
		out[i] = keyboard_getc();
	}
}

static void term_flush(struct io_stream *stream) {
	if (stream->data_size != sizeof(struct term_data)) return;
	struct term_data *term = (struct term_data*)stream->data;

	for (uint32_t i = 0; i < TERM_WIDTH * TERM_HEIGHT; i++) {
		uint32_t gx = i % TERM_WIDTH;
		uint32_t gy = i / TERM_WIDTH;

		fb_draw_char(
			term->fb, term->font,
			gx * term->font->char_width + term->origin.x,
			gy * term->font->char_height + term->origin.y,
			term->cbuffer[i].c, term_colors[term->cbuffer[i].color & 0x0F],
			term_colors[term->cbuffer[i].color >> 4]
		);
	}
}

void init_term(struct io_stream *stream, struct limine_framebuffer *fb, struct rastor_mono_ascii_font *font) {
	termd.active_stream_id = stream->id;
	termd.fb = fb;
	termd.font = font;

	for (int i = 0; i < TERM_WIDTH * TERM_HEIGHT; i++) {
		termd.cbuffer[i] = (struct term_cell){ ' ', 0 };
	}

	termd.caret = 0;
	termd.print_color = 0x07;

	stream->data = &termd;
	stream->data_size = sizeof(termd);

	stream->send = &term_send;
	stream->flush = &term_flush;
	stream->get = &term_get;
}

void term_set_color(struct io_stream *stream, enum term_color fg, enum term_color bg) {
	uint8_t message[2] = { 0x03, fg | (bg << 4) };
	stream->send(&message, sizeof(message), stream);
}

void term_clear(struct io_stream *stream) {
	uint8_t message[2] = { 0x00, 0 };
	stream->send(&message, sizeof(message), stream);
}

void term_move(struct io_stream *stream, UVec origin) {
	if (stream->data_size != sizeof(struct term_data)) return;
	struct term_data *term = (struct term_data*)stream->data;

	term->origin = origin;
}

