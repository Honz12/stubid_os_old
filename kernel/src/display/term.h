#pragma once
#include <stdbool.h>
#include <stdnoreturn.h>
#include <limine.h>
#include "../libs/types.h"
#include "display.h"
#include "../memory.h"

enum term_color {
	TERM_COLOR_DBLACK = 0,
	TERM_COLOR_DRED,
	TERM_COLOR_DGREEN,
	TERM_COLOR_DYELLOW,
	TERM_COLOR_DBLUE,
	TERM_COLOR_DMAGENTA,
	TERM_COLOR_DCYAN,
	TERM_COLOR_DWHITE,
	TERM_COLOR_LBLACK,
	TERM_COLOR_LRED,
	TERM_COLOR_LGREEN,
	TERM_COLOR_LYELLOW,
	TERM_COLOR_LBLUE,
	TERM_COLOR_LMAGENTA,
	TERM_COLOR_LCYAN,
	TERM_COLOR_LWHITE,
	TERM_COLOR_COUNT
};

void init_term(
	struct io_stream *stream, struct limine_framebuffer *fb,
	struct rastor_mono_ascii_font *font,
	uint32_t width, uint32_t height
);
void term_set_color(struct io_stream *stream, enum term_color fg, enum term_color bg);
void term_clear(struct io_stream *stream);
void term_move(struct io_stream *stream, UVec origin);
void term_set_caret(FILE *stream, uint64_t c);
void term_goto(FILE *stream, uint32_t x, uint32_t y);

