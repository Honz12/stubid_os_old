#include "term.h"
#include "../input/keyboard.h"
#include "../hardware/kalloc.h"
#include "../hardware/spinlock.h"

#define TERM_TAB_SIZE 4
#define TERM_ANSI_MAX_PARAMS 8

#define TERM_ATTR_UNDERLINE 0x01
#define TERM_ATTR_INVERSE   0x02

static spinlock_t term_lock = 0;

struct term_cell {
	char c;
	uint8_t color;
	uint8_t attr;
};

struct term_data {
	uint64_t active_stream_id;
	struct limine_framebuffer *fb;
	struct rastor_mono_ascii_font *font;

	struct term_cell *cbuffer;
	uint32_t width;
	uint32_t height;

	uint32_t caret;
	uint8_t print_color;
	uint8_t print_attr;

	UVec origin;

	/* minimal ANSI escape parser */
	uint8_t ansi_state; /* 0=normal,1=esc,2=csi */
	int ansi_params[TERM_ANSI_MAX_PARAMS];
	int ansi_param_count;
	int ansi_private;
};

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

static void term_flush_internal(struct io_stream *stream);

static void term_draw_cell(struct term_data *term, uint32_t gx, uint32_t gy, struct term_cell *cell) {
	uint8_t fg_idx = cell->color & 0x0F;
	uint8_t bg_idx = (cell->color >> 4) & 0x0F;
	if (cell->attr & TERM_ATTR_INVERSE) {
		uint8_t tmp = fg_idx;
		fg_idx = bg_idx;
		bg_idx = tmp;
	}

	Color fg = term_colors[fg_idx];
	Color bg = term_colors[bg_idx];
	uint32_t x = gx * term->font->char_width + term->origin.x;
	uint32_t y = gy * term->font->char_height + term->origin.y;

	fb_draw_char(term->fb, term->font, x, y, cell->c, fg, bg);

	if (cell->attr & TERM_ATTR_UNDERLINE) {
		uint32_t uy = y + term->font->char_height - 1;
		for (uint32_t ix = 0; ix < term->font->char_width; ix++) {
			fb_draw_pixel(term->fb, x + ix, uy, fg);
		}
	}
}

static void term_scroll(struct term_data *term) {
	const uint32_t total_cells = term->width * term->height;
	const uint32_t last_row_start = total_cells - term->width;

	memmove(
		&term->cbuffer[0],
		&term->cbuffer[term->width],
		last_row_start * sizeof(struct term_cell)
	);

	for (uint32_t i = last_row_start; i < total_cells; i++) {
		term->cbuffer[i] = (struct term_cell){ ' ', term->print_color, 0 };
	}

	term->caret -= term->width;
}

static void term_put_char(char c, struct term_data *term, struct io_stream *stream) {
	if (c == '\n') {
		term->caret = (term->caret / term->width + 1) * term->width;
	} else if (c == '\t') {
		term->caret = (term->caret / TERM_TAB_SIZE + 1) * TERM_TAB_SIZE;
	} else if (c == '\b') {
		if (term->caret > 0) term->caret--;
	} else {
		term->cbuffer[term->caret].c = c;
		term->cbuffer[term->caret].color = term->print_color;
		term->cbuffer[term->caret].attr = term->print_attr;

		uint32_t gx = term->caret % term->width;
		uint32_t gy = term->caret / term->width;
		term_draw_cell(term, gx, gy, &term->cbuffer[term->caret]);

		term->caret++;
	}
	if (term->caret >= term->width * term->height) {
		term_scroll(term);
		term_flush_internal(stream);
	}
}

static void term_flush_internal(struct io_stream *stream) {
	if (stream->type != ST_TERM) return;

	struct term_data *term = (struct term_data*)stream->data;

	for (uint32_t i = 0; i < term->width * term->height; i++) {
		uint32_t gx = i % term->width;
		uint32_t gy = i / term->width;
		term_draw_cell(term, gx, gy, &term->cbuffer[i]);
	}
}

static void term_apply_sgr(struct term_data *term) {
	int count = term->ansi_param_count > 0 ? term->ansi_param_count : 1;
	for (int i = 0; i < count; i++) {
		int p = term->ansi_params[i];
		if (p == 0) {
			term->print_color = 0x07; /* default: light white on black */
			term->print_attr = 0;
		} else if (p == 1 || p == 3) {
			/* bold / italic: ignored */
		} else if (p == 4) {
			term->print_attr |= TERM_ATTR_UNDERLINE;
		} else if (p == 7) {
			term->print_attr |= TERM_ATTR_INVERSE;
		} else if (p == 22 || p == 23) {
			/* normal intensity / not italic: ignored */
		} else if (p == 24) {
			term->print_attr &= ~TERM_ATTR_UNDERLINE;
		} else if (p == 27) {
			term->print_attr &= ~TERM_ATTR_INVERSE;
		} else if (p >= 30 && p <= 37) {
			term->print_color = (term->print_color & 0xF0) | (uint8_t)(p - 30);
		} else if (p == 39) {
			term->print_color = (term->print_color & 0xF0) | 0x07;
		} else if (p >= 40 && p <= 47) {
			term->print_color = (term->print_color & 0x0F) | (uint8_t)((p - 40) << 4);
		} else if (p == 49) {
			term->print_color = (term->print_color & 0x0F) | 0x00;
		} else if (p >= 90 && p <= 97) {
			term->print_color = (term->print_color & 0xF0) | (uint8_t)(p - 90 + 8);
		} else if (p >= 100 && p <= 107) {
			term->print_color = (term->print_color & 0x0F) | (uint8_t)((p - 100 + 8) << 4);
		}
		/* unknown SGR params ignored */
	}
}

static void term_ansi_apply(struct term_data *term, struct io_stream *stream, char cmd) {
	int p0 = term->ansi_param_count > 0 ? term->ansi_params[0] : 0;
	int p1 = term->ansi_param_count > 1 ? term->ansi_params[1] : 0;
	switch (cmd) {
		case 'J':
			if (p0 == 2) {
				for (uint32_t i = 0; i < term->width * term->height; i++)
					term->cbuffer[i] = (struct term_cell){ ' ', term->print_color, 0 };
				term->caret = 0;
				term_flush_internal(stream);
			}
			break;
		case 'H':
		case 'f': {
			uint32_t row = (p0 > 0 ? (uint32_t)p0 - 1 : 0);
			uint32_t col = (p1 > 0 ? (uint32_t)p1 - 1 : 0);
			if (row >= term->height) row = term->height - 1;
			if (col >= term->width) col = term->width - 1;
			term->caret = row * term->width + col;
			break;
		}
		case 'K': {
			uint32_t row_start = (term->caret / term->width) * term->width;
			uint32_t row_end = row_start + term->width;
			uint32_t from = term->caret, to = row_end;
			if (p0 == 1) { from = row_start; to = term->caret + 1; }
			else if (p0 == 2) { from = row_start; to = row_end; }
			if (to > term->width * term->height) to = term->width * term->height;
			for (uint32_t i = from; i < to; i++)
				term->cbuffer[i] = (struct term_cell){ ' ', term->print_color, 0 };
			/* redraw affected row */
			for (uint32_t i = row_start; i < row_end && i < term->width * term->height; i++) {
				uint32_t gx = i % term->width;
				uint32_t gy = i / term->width;
				term_draw_cell(term, gx, gy, &term->cbuffer[i]);
			}
			break;
		}
		case 'm':
			term_apply_sgr(term);
			break;
		default:
			break;
	}
}

static void term_put_char_ansi(struct term_data *term, struct io_stream *stream, char c) {
	unsigned char uc = (unsigned char)c;
	if (term->ansi_state == 0) {
		if (uc == 0x1b) { term->ansi_state = 1; return; }
		term_put_char(c, term, stream);
		return;
	}
	if (term->ansi_state == 1) {
		if (c == '[') {
			term->ansi_state = 2;
			term->ansi_param_count = 0;
			term->ansi_private = 0;
			for (int i = 0; i < TERM_ANSI_MAX_PARAMS; i++) term->ansi_params[i] = 0;
			return;
		}
		/* unknown escape, emit literally */
		term->ansi_state = 0;
		term_put_char(c, term, stream);
		return;
	}
	/* CSI */
	if (c == '?') { term->ansi_private = 1; return; }
	if (c >= '0' && c <= '9') {
		if (term->ansi_param_count == 0) term->ansi_param_count = 1;
		int idx = term->ansi_param_count - 1;
		if (idx < TERM_ANSI_MAX_PARAMS) {
			term->ansi_params[idx] = term->ansi_params[idx] * 10 + (c - '0');
		}
		return;
	}
	if (c == ';') {
		if (term->ansi_param_count == 0) term->ansi_param_count = 1; /* empty first param => 0 */
		if (term->ansi_param_count < TERM_ANSI_MAX_PARAMS) term->ansi_param_count++;
		return;
	}
	/* final byte */
	if (!term->ansi_private) term_ansi_apply(term, stream, c);
	term->ansi_state = 0;
}

static void term_send(void *data, size_t size, struct io_stream *stream) {
	if (stream->type != ST_TERM || !data) return;
	uint64_t flags = spin_lock_irq(&term_lock);
	struct term_data *term = (struct term_data*)stream->data;

	// Two-byte writes are special control commands (clear, move caret, color).
	// Everything else is a character or a buffer of characters.
	if (size != sizeof(uint8_t) * 2) {
		const char *chars = (const char *)data;
		for (size_t i = 0; i < size; i++) {
			term_put_char_ansi(term, stream, chars[i]);
		}
		spin_unlock_irq(&term_lock, flags);
		return;
	}

	{
		// special code
		uint8_t code = ((uint8_t*)data)[0];
		uint8_t value = ((uint8_t*)data)[1];

		switch (code) {
			case 0x00: // clear
				{
					for (int i = 0; i < term->width * term->height; i++) {
						term->cbuffer[i] = (struct term_cell){ ' ', term->print_color, 0 };
					}
					term->caret = 0;
				}
				break;
			case 0x01: // move caret X
				{
					int y = term->caret / term->width;
					term->caret = y * term->width + value;
				}
				break;
			case 0x02: // move caret Y
				{
					int x = term->caret % term->width;
					term->caret = value * term->width + x;
				}
				break;
			case 0x03: // change color
				{
					term->print_color = value;
				}
				break;
		}
	}
	spin_unlock_irq(&term_lock, flags);
}

static void term_get(void *dest, size_t size, struct io_stream *stream) {
	(void)stream;
	if (!dest || size == 0) return;

	unsigned char *out = (unsigned char *)dest;
	for (size_t i = 0; i < size; i++) {
		if (i + sizeof(int) <= size) {
			*((int *)(out + i)) = keyboard_getc();
			i += sizeof(int) - 1;
		} else {
			out[i] = (unsigned char)keyboard_getc();
		}
	}
}

static void term_flush(struct io_stream *stream) {
	uint64_t flags = spin_lock_irq(&term_lock);
	term_flush_internal(stream);
	spin_unlock_irq(&term_lock, flags);
}

void term_seek(uint64_t c, FILE *stream) {
	term_set_caret(stream, c);
}

void init_term(
	struct io_stream *stream, struct limine_framebuffer *fb,
	struct rastor_mono_ascii_font *font,
	uint32_t width, uint32_t height
) {
	struct term_data *termd = kalloc(sizeof(struct term_data));

	termd->width = width;
	termd->height = height;

	termd->cbuffer = kalloc(termd->width * termd->height * sizeof(struct term_cell));

	termd->active_stream_id = stream->id;
	termd->fb = fb;
	termd->font = font;

	for (int i = 0; i < termd->width * termd->height; i++) {
		termd->cbuffer[i] = (struct term_cell){ ' ', 0x07, 0 };
	}

	termd->caret = 0;
	termd->print_color = 0x07;
	termd->print_attr = 0;
	termd->ansi_state = 0;
	termd->ansi_param_count = 0;
	termd->ansi_private = 0;

	stream->type = ST_TERM;

	stream->data = termd;
	stream->data_size = sizeof(*termd);

	stream->send = &term_send;
	stream->flush = &term_flush;
	stream->get = &term_get;
	stream->reset = &term_clear;
	stream->seek = &term_seek;
}

static void _term_set_color(struct io_stream *stream, enum term_color fg, enum term_color bg) {
	if (stream->type != ST_TERM) return;

	uint8_t message[2] = { 0x03, fg | (bg << 4) };
	stream->send(&message, sizeof(message), stream);
}

void term_set_color(struct io_stream *stream, enum term_color fg, enum term_color bg) {
	if (stream->type == ST_MERGED) {
		term_set_color(get_fork_a(stream), fg, bg);
		term_set_color(get_fork_b(stream), fg, bg);
	}
	else _term_set_color(stream, fg, bg);
}

static void _term_clear(struct io_stream *stream) {
	if (stream->type != ST_TERM) return;

	uint8_t message[2] = { 0x00, 0 };
	stream->send(&message, sizeof(message), stream);
}

void term_clear(struct io_stream *stream) {
	if (stream->type == ST_MERGED) {
		term_clear(get_fork_a(stream));
		term_clear(get_fork_b(stream));
	}
	else _term_clear(stream);
}

void term_move(struct io_stream *stream, UVec origin) {
	if (stream->type != ST_TERM) return;

	struct term_data *term = (struct term_data*)stream->data;
	term->origin = origin;
}

void term_set_caret(FILE *stream, uint64_t c) {
	if (stream->type != ST_TERM) return;

	struct term_data *data = stream->data;

	if (c > data->width * data->height) {
		return;
	}
	data->caret = c;
}

void term_goto(FILE *stream, uint32_t x, uint32_t y) {
	if (stream->type != ST_TERM) return;

	struct term_data *data = stream->data;

	term_set_caret(stream, x + y * data->width);
}

