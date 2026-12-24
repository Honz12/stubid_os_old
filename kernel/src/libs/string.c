#include "string.h"
#include "libs/stdio.h"
#include "display/term.h"

size_t strlen(const char *str) {
	size_t s = 0;
	while (*str) {
		str++;
		s++;
	}
	return s;
}

int strcmp(const char *s1, const char *s2) {
	while (*s1 && (*s1 == *s2)) {
		s1++;
		s2++;
	}
	return *(const unsigned char *)s1 - *(const unsigned char *)s2;
}

void dump_mem(const void *mem, size_t size, uint8_t bytes_per_line, FILE *out) {
	if (!mem || !out || bytes_per_line == 0) return;

	const uint8_t *data = (const uint8_t *)mem;
	size_t lines = (size + bytes_per_line - 1) / bytes_per_line;
	for (size_t ln = 0; ln < lines; ln++) {
		size_t row = ln * bytes_per_line;
		fprintf(out, "%08x : ", (uint32_t)row);
		for (uint8_t c = 0; c < bytes_per_line; c++) {
			if (row + c < size) {
				fprintf(out, "%02x ", data[row + c]);
			} else {
				fputs(out, "   ");
			}
		}
		for (uint8_t c = 0; c < bytes_per_line; c++) {
			if (row + c >= size) break;
			uint8_t b = data[row + c];
			if (b >= 0x20 && b < 0x7F) {
				fputc(out, b);
			}
			else {
				term_set_color(out, TERM_COLOR_LBLACK, TERM_COLOR_DBLACK);
				fputc(out, '.');
				term_set_color(out, TERM_COLOR_DWHITE, TERM_COLOR_DBLACK);
			}
		}
		fputc(out, '\n');
	}
}

