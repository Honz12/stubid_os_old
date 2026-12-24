#include "string.h"
#include "libs/stdio.h"
#include "display/term.h"

size_t strlen(char *str) {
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
	uint32_t lines = size / bytes_per_line + 1;
	for (int ln = 0; ln < lines; ln++) {
		fprintf(out, "%08x : ", ln * bytes_per_line);
		for (int c = 0; c < bytes_per_line; c++) {
			uint8_t b = ((uint8_t*)mem)[ln * lines + c];
			fprintf(out, "%02x ", b);
		}
		for (int c = 0; c < bytes_per_line; c++) {
			uint8_t b = ((uint8_t*)mem)[ln * lines + c];
			if (' ' <= b && b < 128) {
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

