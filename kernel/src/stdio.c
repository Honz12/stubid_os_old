#include <stdarg.h>
#include "stdio.h"

struct io_stream *stdio_stream;

void stdio_bind_stream(struct io_stream *stream) {
	stdio_stream = stream;
}

void putc(char c) { fputc(stdio_stream, c); }

char getc(void) { return fgetc(stdio_stream); }

void fputc(struct io_stream *stream, char c) {
	if (!stream || !stream->send) return;

	stream->send(&c, sizeof(c), stream);
}

char fgetc(struct io_stream *stream) {
	char c = 0;
	if (!stream || !stream->get) return 0;

	stream->get(&c, sizeof(c), stream);
	return c;
}

void puts(const char *str) { fputs(stdio_stream, str); }

void fputs(struct io_stream *stream, const char *str) {
	while (*str) {
		fputc(stream, *str);
		str++;
	}
}

static void fput_uint(struct io_stream *stream, unsigned int val, unsigned int base, int uppercase) {
	const char *digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
	char buf[32]; // enough for 32-bit values in base 2..16
	int idx = 0;

	if (val == 0) {
		fputc(stream, '0');
		return;
	}

	while (val > 0 && idx < (int)sizeof(buf)) {
		buf[idx++] = digits[val % base];
		val /= base;
	}

	while (idx > 0) {
		fputc(stream, buf[--idx]);
	}
}

static void fput_int(struct io_stream *stream, int val) {
	unsigned int mag;
	if (val < 0) {
		fputc(stream, '-');
		// Safe conversion from negative int to unsigned magnitude
		mag = (unsigned int)(-(val + 1)) + 1u;
	} else {
		mag = (unsigned int)val;
	}
	fput_uint(stream, mag, 10u, 0);
}

static void fput_ptr(struct io_stream *stream, const void *ptr) {
	if (!ptr) {
		fputs(stream, "(null)");
		return;
	}

	uintptr_t val = (uintptr_t)ptr;
	const char *hex = "0123456789abcdef";
	char buf[sizeof(uintptr_t) * 2];
	int idx = 0;

	fputs(stream, "0x");

	while (val > 0 && idx < (int)sizeof(buf)) {
		buf[idx++] = hex[val & 0xFu];
		val >>= 4;
	}

	if (idx == 0) {
		fputc(stream, '0');
		return;
	}

	while (idx > 0) {
		fputc(stream, buf[--idx]);
	}
}

void vfprintf(struct io_stream *stream, const char *fmt, va_list args) {
	while (*fmt) {
		if (*fmt == '%') {
			fmt++;
			switch (*fmt) {
				case '%':
					{
						fputc(stream, '%');
					} break;
				case 'c':
					{
						char ch = (char)va_arg(args, int);
						fputc(stream, ch);
					} break;
				case 's':
					{
						const char *s = va_arg(args, const char*);
						fputs(stream, s ? s : "(null)");
					} break;
				case 'd':
					{
						int v = va_arg(args, int);
						fput_int(stream, v);
					} break;
				case 'u':
					{
						unsigned int v = va_arg(args, unsigned int);
						fput_uint(stream, v, 10u, 0);
					} break;
				case 'x':
					{
						unsigned int v = va_arg(args, unsigned int);
						fput_uint(stream, v, 16u, 0);
					} break;
				case 'X':
					{
						unsigned int v = va_arg(args, unsigned int);
						fput_uint(stream, v, 16u, 1);
					} break;
				case 'o':
					{
						unsigned int v = va_arg(args, unsigned int);
						fput_uint(stream, v, 8u, 0);
					} break;
				case 'p':
					{
						const void *ptr = va_arg(args, const void*);
						fput_ptr(stream, ptr);
					} break;
				default:
					{
						fputc(stream, '%');
						fputc(stream, *fmt);
					} break;
			}
			fmt++;
		} else {
			fputc(stream, *fmt);
			fmt++;
		}
	}
}

void printf(const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	vfprintf(stdio_stream, fmt, args);
	va_end(args);
}

void fprintf(struct io_stream *stream, const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	vfprintf(stream, fmt, args);
	va_end(args);
}

