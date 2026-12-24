#include <stdarg.h>
#include "stdio.h"
#include "input/keyboard.h"

struct io_stream *stdio_stream;

void stdio_bind_stream(struct io_stream *stream) {
	stdio_stream = stream;
}

void putc(char c) { fputc(stdio_stream, c); }

int getc(void) { return fgetc(stdio_stream); }

void fputc(struct io_stream *stream, char c) {
	if (!stream || !stream->send) return;

	stream->send(&c, sizeof(c), stream);
}

int fgetc(struct io_stream *stream) {
	int c = -1;
	if (!stream || !stream->get) return -1;

	stream->get(&c, sizeof(c), stream);
	return c;
}

void puts(const char *str) { fputs(stdio_stream, str); }

void fputs(struct io_stream *stream, const char *str) {
	if (!str) return;
	while (*str) {
		fputc(stream, *str);
		str++;
	}
}

static size_t cstr_len(const char *s) {
	size_t n = 0;
	while (s[n]) n++;
	return n;
}

static size_t format_uint(char *buf, size_t cap, uint64_t val, unsigned int base, int uppercase) {
	const char *digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
	size_t idx = 0;

	if (val == 0) {
		if (cap > 0) buf[idx] = '0';
		return 1;
	}

	while (val > 0 && idx < cap) {
		buf[idx++] = digits[val % base];
		val /= base;
	}

	// Reverse digits in place.
	for (size_t i = 0, j = idx - 1; i < j; i++, j--) {
		char tmp = buf[i];
		buf[i] = buf[j];
		buf[j] = tmp;
	}
	return idx;
}

enum length_mod {
	LEN_DEFAULT = 0,
	LEN_CHAR,
	LEN_SHORT,
	LEN_LONG,
	LEN_LLONG,
	LEN_SIZE,
	LEN_PTRDIFF
};

static void emit_padded(struct io_stream *stream, const char *prefix, size_t prefix_len,
                        const char *body, size_t body_len, int width, char pad, int left) {
	size_t total = prefix_len + body_len;
	size_t pad_count = (width > 0 && (size_t)width > total) ? (size_t)width - total : 0;

	if (left) {
		for (size_t i = 0; i < prefix_len; i++) fputc(stream, prefix[i]);
		for (size_t i = 0; i < body_len; i++) fputc(stream, body[i]);
		for (size_t i = 0; i < pad_count; i++) fputc(stream, pad);
	} else if (pad == ' ') {
		// Default space padding goes before sign / base prefix.
		for (size_t i = 0; i < pad_count; i++) fputc(stream, ' ');
		for (size_t i = 0; i < prefix_len; i++) fputc(stream, prefix[i]);
		for (size_t i = 0; i < body_len; i++) fputc(stream, body[i]);
	} else {
		// Explicit pad character ('0' or custom) goes after sign / base prefix.
		for (size_t i = 0; i < prefix_len; i++) fputc(stream, prefix[i]);
		for (size_t i = 0; i < pad_count; i++) fputc(stream, pad);
		for (size_t i = 0; i < body_len; i++) fputc(stream, body[i]);
	}
}

void vfprintf(struct io_stream *stream, const char *fmt, va_list args) {
	if (!fmt) return;

	while (*fmt) {
		if (*fmt != '%') {
			fputc(stream, *fmt++);
			continue;
		}
		fmt++;
		if (*fmt == '%') {
			fputc(stream, '%');
			fmt++;
			continue;
		}

		int left = 0, plus = 0, space = 0, alt = 0, custom_pad = 0;
		char pad = ' ';

		// Flags: '-' (left align), '+', ' ', '#', '0' (zero pad),
		// and ':<char>' for a custom padding character (e.g. "%:_10x").
		// Once a custom pad char is given, a following '0' is a width digit
		// (e.g. "%:_08d" has width 8, pad '_') rather than the zero flag.
		for (;;) {
			if (*fmt == '-')      { left = 1; fmt++; }
			else if (*fmt == '+') { plus = 1; fmt++; }
			else if (*fmt == ' ') { space = 1; fmt++; }
			else if (*fmt == '#') { alt = 1; fmt++; }
			else if (*fmt == '0' && !custom_pad) { pad = '0'; fmt++; }
			else if (*fmt == ':') {
				fmt++;
				if (*fmt) pad = *fmt++;
				custom_pad = 1;
			}
			else break;
		}

		// Field width: decimal digits or '*' (int argument). Negative width
		// (either "-N" or a negative '*' argument) left-aligns the output.
		int width = 0;
		if (*fmt == '*') {
			width = va_arg(args, int);
			fmt++;
		} else if (*fmt == '-' || (*fmt >= '0' && *fmt <= '9')) {
			int neg = 0;
			if (*fmt == '-') { neg = 1; fmt++; }
			while (*fmt >= '0' && *fmt <= '9') {
				width = width * 10 + (*fmt - '0');
				fmt++;
			}
			if (neg) width = -width;
		}
		if (width < 0) {
			left = 1;
			width = (width == -2147483647 - 1) ? 2147483647 : -width;
		}
		if (width > 4096) width = 4096;

		// Length modifier controlling the argument's integer size.
		enum length_mod len = LEN_DEFAULT;
		if (*fmt == 'h') {
			if (fmt[1] == 'h') { len = LEN_CHAR;  fmt += 2; }
			else              { len = LEN_SHORT; fmt += 1; }
		} else if (*fmt == 'l') {
			if (fmt[1] == 'l') { len = LEN_LLONG; fmt += 2; }
			else              { len = LEN_LONG;  fmt += 1; }
		} else if (*fmt == 'z') {
			len = LEN_SIZE;    fmt++;
		} else if (*fmt == 't') {
			len = LEN_PTRDIFF; fmt++;
		}

		char spec = *fmt;
		if (!spec) break;
		fmt++;

		switch (spec) {
			case 'c': {
				char ch = (char)va_arg(args, int);
				emit_padded(stream, "", 0, &ch, 1, width, pad, left);
			} break;

			case 's': {
				const char *s = va_arg(args, const char *);
				if (!s) s = "(null)";
				emit_padded(stream, "", 0, s, cstr_len(s), width, pad, left);
			} break;

			case 'd':
			case 'i': {
				int64_t v;
				switch (len) {
					case LEN_CHAR:  v = (signed char)va_arg(args, int); break;
					case LEN_SHORT: v = (short)va_arg(args, int); break;
					case LEN_LONG:
					case LEN_LLONG:
					case LEN_SIZE:
					case LEN_PTRDIFF: v = va_arg(args, int64_t); break;
					default: v = va_arg(args, int); break;
				}
				uint64_t mag = v < 0 ? (uint64_t)(-(v + 1)) + 1u : (uint64_t)v;
				char body[72];
				size_t body_len = format_uint(body, sizeof(body), mag, 10u, 0);
				const char *prefix = v < 0 ? "-" : (plus ? "+" : (space ? " " : ""));
				emit_padded(stream, prefix, cstr_len(prefix), body, body_len,
				            width, pad, left);
			} break;

			case 'u':
			case 'x':
			case 'X':
			case 'o':
			case 'b': {
				uint64_t v;
				switch (len) {
					case LEN_CHAR:  v = (unsigned char)va_arg(args, unsigned int); break;
					case LEN_SHORT: v = (unsigned short)va_arg(args, unsigned int); break;
					case LEN_LONG:
					case LEN_LLONG:
					case LEN_SIZE:
					case LEN_PTRDIFF: v = va_arg(args, uint64_t); break;
					default: v = va_arg(args, unsigned int); break;
				}
				unsigned int base = 10u;
				int uppercase = 0;
				const char *prefix = "";
				switch (spec) {
					case 'u': base = 10u; break;
					case 'x': base = 16u; if (alt && v) prefix = "0x"; break;
					case 'X': base = 16u; uppercase = 1; if (alt && v) prefix = "0X"; break;
					case 'o': base = 8u;  if (alt && v) prefix = "0"; break;
					case 'b': base = 2u;  if (alt && v) prefix = "0b"; break;
				}
				char body[72];
				size_t body_len = format_uint(body, sizeof(body), v, base, uppercase);
				emit_padded(stream, prefix, cstr_len(prefix), body, body_len,
				            width, pad, left);
			} break;

			case 'p': {
				const void *ptr = va_arg(args, const void *);
				if (!ptr) {
					emit_padded(stream, "", 0, "(null)", 6, width, pad, left);
				} else {
					char body[32];
					size_t body_len = format_uint(body, sizeof(body),
					                              (uint64_t)(uintptr_t)ptr, 16u, 0);
					emit_padded(stream, "0x", 2, body, body_len, width, pad, left);
				}
			} break;

			default: {
				// Unknown conversion: emit the original '%' along with flags
				// and specifier so malformed formats remain visible.
				fputc(stream, '%');
				if (left) fputc(stream, '-');
				if (pad != ' ') {
					if (pad == '0') fputc(stream, '0');
					else { fputc(stream, ':'); fputc(stream, pad); }
				}
				fputc(stream, spec);
			} break;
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

void readln(char *buffer, size_t size) {
	if (!buffer || size == 0) return;

	buffer[0] = 0;
	uint32_t p = 0;

	puts("_\b");

	while (1) {
		int c = getc();

		if (c == '\n' || c == '\r') {
			puts(" \n");
			buffer[p] = 0;
			return;
		}

		if (c == KEY_BACKSPACE || c == '\b') {
			if (p > 0) {
				p--;
				buffer[p] = 0;
				puts("\b_ \b\b");
			}
			continue;
		}

		if (c < 0x20 || c > 0x7E) continue;

		if (p < size - 1) {
			putc((char)c);
			puts("_\b");

			buffer[p] = (char)c;
			p++;
			buffer[p] = 0;
		}
	}
}

size_t fread(void *dest, size_t size, size_t count, FILE *stream) {
	if (!dest || !stream || !stream->get || size == 0 || count == 0) return 0;
	if (size > (size_t)-1 / count) return 0;

	uint8_t *out = (uint8_t *)dest;
	for (size_t i = 0; i < count; i++) {
		uint64_t before = stream->tell ? stream->tell(stream) : 0;
		stream->get(out + i * size, size, stream);
		uint64_t after = stream->tell ? stream->tell(stream) : before + size;
		if (after < before || after - before < size) return i;
	}
	return count;
}

size_t fwrite(const void *src, size_t size, size_t count, FILE *stream) {
	if (!src || !stream || !stream->send || size == 0 || count == 0) return 0;
	if (size > (size_t)-1 / count) return 0;

	const uint8_t *in = (const uint8_t *)src;
	for (size_t i = 0; i < count; i++) {
		uint64_t before = stream->tell ? stream->tell(stream) : 0;
		stream->send((void *)(in + i * size), size, stream);
		uint64_t after = stream->tell ? stream->tell(stream) : before + size;
		if (after < before || after - before < size) return i;
	}
	return count;
}

int fseek(FILE *stream, int64_t offset, int whence) {
	if (!stream || !stream->seek) return -1;

	int64_t base = 0;
	switch (whence) {
		case SEEK_SET:
			base = 0;
			break;
		case SEEK_CUR:
			if (!stream->tell) return -1;
			base = (int64_t)stream->tell(stream);
			break;
		case SEEK_END:
			base = (int64_t)stream->data_size;
			break;
		default:
			return -1;
	}

	int64_t target = base + offset;
	if (target < 0) return -1;
	stream->seek((uint64_t)target, stream);
	return 0;
}

int64_t ftell(FILE *stream) {
	if (!stream || !stream->tell) return -1;
	return (int64_t)stream->tell(stream);
}

void fclose(FILE *stream) {
	if (!stream) return;
	if (stream->flush) stream->flush(stream);
	if (stream->type == ST_FILE && stream->reset) stream->reset(stream);
}

int str_to_uint_dec(char *str, uint64_t *dest) {
	*dest = 0;
	while (*str) {
		if ('0' <= *str && *str <= '9') {
			*dest *= 10;
			*dest += *str - '0';
		}
		else {
			return 1;
		}
		str++;
	}
	return 0;
}

