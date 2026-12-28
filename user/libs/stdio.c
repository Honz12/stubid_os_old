#include <stdarg.h>
#include "stdio.h"
#include "string.h"

static unsigned char stdin_buf[STUBID_BUFSIZ];
static unsigned char stdout_buf[STUBID_BUFSIZ];
static unsigned char stderr_buf[STUBID_BUFSIZ];

static FILE static_stdin  = {0, 0, 1, 0, 0, 0, 0, _IOLBF, 0, stdin_buf,  STUBID_BUFSIZ, 0, 0};
static FILE static_stdout = {1, 0, 0, 1, 0, 0, 0, _IOLBF, 0, stdout_buf, STUBID_BUFSIZ, 0, 0};
static FILE static_stderr = {2, 0, 0, 1, 0, 0, 0, _IONBF, 0, stderr_buf, 0, 0, 0};

FILE *stdin  = &static_stdin;
FILE *stdout = &static_stdout;
FILE *stderr = &static_stderr;

#define FILE_POOL_MAX 8
static FILE file_pool[FILE_POOL_MAX];
static unsigned char file_buf_pool[FILE_POOL_MAX][STUBID_BUFSIZ];
static int file_pool_used[FILE_POOL_MAX];

static void *memzero(void *p, size_t n) {
	unsigned char *c = (unsigned char *)p;
	for (size_t i = 0; i < n; i++) c[i] = 0;
	return p;
}

static FILE *file_alloc(void) {
	for (int i = 0; i < FILE_POOL_MAX; i++) {
		if (!file_pool_used[i]) {
			file_pool_used[i] = 1;
			memzero(&file_pool[i], sizeof(file_pool[i]));
			file_pool[i].buf = file_buf_pool[i];
			file_pool[i].buf_size = STUBID_BUFSIZ;
			file_pool[i].buf_mode = _IOFBF;
			file_pool[i].own_fd = 1;
			return &file_pool[i];
		}
	}
	return NULL;
}

static void file_free(FILE *f) {
	for (int i = 0; i < FILE_POOL_MAX; i++) {
		if (f == &file_pool[i]) {
			file_pool_used[i] = 0;
			return;
		}
	}
}

static int parse_mode(const char *mode, int *flags, int *readable, int *writable) {
	if (!mode || !mode[0]) return -1;
	*flags = 0; *readable = 0; *writable = 0;
	int plus = 0;
	for (const char *p = mode + 1; *p; p++) {
		if (*p == '+') plus = 1;
		/* 'b', 'x', etc. ignored for now */
	}
	switch (mode[0]) {
		case 'r':
			*readable = 1; *writable = plus;
			*flags = plus ? O_RDWR : O_RDONLY;
			break;
		case 'w':
			*readable = plus; *writable = 1;
			*flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
			break;
		case 'a':
			*readable = plus; *writable = 1;
			*flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
			break;
		default:
			return -1;
	}
	return 0;
}

static int flush_write(FILE *stream) {
	if (!stream || !stream->writable || !stream->buf_dirty) return 0;
	size_t off = 0;
	while (off < stream->buf_pos) {
		stubid_ssize_t r = sys_write(stream->fd, stream->buf + off, stream->buf_pos - off);
		if (r < 0) { stream->error = 1; return EOF; }
		if (r == 0) { stream->error = 1; return EOF; }
		off += (size_t)r;
	}
	stream->buf_pos = 0;
	stream->buf_dirty = 0;
	return 0;
}

static int refill_read(FILE *stream) {
	if (!stream || !stream->readable) return EOF;
	stream->buf_pos = 0;
	stream->buf_end = 0;
	stubid_ssize_t r = sys_read(stream->fd, stream->buf, stream->buf_size);
	if (r < 0) { stream->error = 1; return EOF; }
	if (r == 0) { stream->eof = 1; return EOF; }
	stream->buf_end = (size_t)r;
	return 0;
}

FILE *fopen(const char *path, const char *mode) {
	int flags, readable, writable;
	if (parse_mode(mode, &flags, &readable, &writable) < 0) return NULL;
	int fd = sys_open(path, flags, 0644);
	if (fd < 0) return NULL;

	FILE *f = file_alloc();
	if (!f) { sys_close(fd); return NULL; }
	f->fd = fd;
	f->flags = flags;
	f->readable = readable;
	f->writable = writable;
	f->buf_mode = _IOFBF;
	f->buf = f->buf; /* keep assigned */
	f->buf_size = STUBID_BUFSIZ;
	return f;
}

int fflush(FILE *stream) {
	if (!stream) return 0;
	if (stream->writable) return flush_write(stream);
	if (stream->readable) {
		/* discard unread buffered input and sync position */
		if (stream->buf_pos < stream->buf_end) {
			long delta = (long)(stream->buf_end - stream->buf_pos);
			sys_lseek(stream->fd, -delta, SEEK_CUR);
		}
		stream->buf_pos = 0;
		stream->buf_end = 0;
	}
	return 0;
}

int fclose(FILE *stream) {
	if (!stream) return EOF;
	int rc = 0;
	if (fflush(stream) == EOF) rc = EOF;
	if (stream->own_fd) {
		if (sys_close(stream->fd) < 0) rc = EOF;
	}
	if (stream == stdin || stream == stdout || stream == stderr) return rc;
	file_free(stream);
	return rc;
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
	if (!ptr || !stream || !stream->readable || size == 0 || nmemb == 0) return 0;
	if (stream->writable && stream->buf_dirty) fflush(stream);

	size_t total = size * nmemb;
	size_t done = 0;
	unsigned char *out = (unsigned char *)ptr;
	while (done < total) {
		if (stream->buf_pos >= stream->buf_end) {
			if (stream->eof) break;
			if (refill_read(stream) != 0) break;
		}
		size_t avail = stream->buf_end - stream->buf_pos;
		size_t want = total - done;
		size_t take = avail < want ? avail : want;
		for (size_t i = 0; i < take; i++) out[done + i] = stream->buf[stream->buf_pos + i];
		stream->buf_pos += take;
		done += take;
		if (stream->buf_mode == _IONBF) break;
	}
	return done / size;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream) {
	if (!ptr || !stream || !stream->writable || size == 0 || nmemb == 0) return 0;
	const unsigned char *in = (const unsigned char *)ptr;
	size_t total = size * nmemb;
	size_t done = 0;

	while (done < total) {
		if (stream->buf_mode == _IONBF || stream->buf_size == 0) {
			stubid_ssize_t r = sys_write(stream->fd, in + done, total - done);
			if (r <= 0) { stream->error = 1; break; }
			done += (size_t)r;
			continue;
		}

		size_t start = stream->buf_pos;
		size_t space = stream->buf_size - stream->buf_pos;
		size_t want = total - done;
		size_t take = space < want ? space : want;
		for (size_t i = 0; i < take; i++) stream->buf[stream->buf_pos + i] = in[done + i];
		stream->buf_pos += take;
		stream->buf_dirty = 1;
		done += take;

		if (stream->buf_mode == _IOLBF) {
			/* flush only when a newline was written in this call */
			int has_nl = 0;
			for (size_t i = start; i < stream->buf_pos; i++) {
				if (stream->buf[i] == '\n') { has_nl = 1; break; }
			}
			if (has_nl) {
				if (flush_write(stream) == EOF) break;
			}
		}

		if (stream->buf_pos >= stream->buf_size) {
			if (flush_write(stream) == EOF) break;
		}
	}
	return done / size;
}

int fseek(FILE *stream, long offset, int whence) {
	if (!stream) return -1;
	if (fflush(stream) == EOF) return -1;
	stream->buf_pos = 0;
	stream->buf_end = 0;
	stream->eof = 0;
	long r = sys_lseek(stream->fd, offset, whence);
	if (r < 0) { stream->error = 1; return -1; }
	return 0;
}

long ftell(FILE *stream) {
	if (!stream) return -1L;
	long pos = sys_lseek(stream->fd, 0, SEEK_CUR);
	if (pos < 0) return -1L;
	if (stream->readable) {
		pos -= (long)(stream->buf_end - stream->buf_pos);
	} else if (stream->writable && stream->buf_dirty) {
		pos += (long)stream->buf_pos;
	}
	return pos;
}

int fileno(FILE *stream) { return stream ? stream->fd : -1; }
int feof(FILE *stream) { return stream ? stream->eof : 0; }
int ferror(FILE *stream) { return stream ? stream->error : 0; }
void clearerr(FILE *stream) { if (stream) { stream->eof = 0; stream->error = 0; } }

int setvbuf(FILE *stream, char *buf, int mode, size_t size) {
	if (!stream) return -1;
	fflush(stream);
	stream->buf_mode = mode;
	if (mode == _IONBF) {
		stream->buf = NULL;
		stream->buf_size = 0;
	} else if (buf && size > 0) {
		stream->buf = (unsigned char *)buf;
		stream->buf_size = size;
	}
	stream->buf_pos = 0;
	stream->buf_end = 0;
	stream->buf_dirty = 0;
	return 0;
}

int fputc(int c, FILE *stream) {
	unsigned char ch = (unsigned char)c;
	if (fwrite(&ch, 1, 1, stream) != 1) return EOF;
	return (unsigned char)c;
}

int fputs(const char *s, FILE *stream) {
	if (!s) return EOF;
	size_t n = 0; while (s[n]) n++;
	if (n && fwrite(s, 1, n, stream) != n) return EOF;
	return 0;
}

int putchar(int c) { return fputc(c, stdout); }
int puts(const char *s) {
	if (fputs(s, stdout) == EOF) return EOF;
	return fputc('\n', stdout);
}

int fgetc(FILE *stream) {
	unsigned char ch;
	if (!stream) return EOF;
	if (fread(&ch, 1, 1, stream) != 1) return EOF;
	return (int)ch;
}

int getc(FILE *stream) {
	return fgetc(stream);
}

int getchar(void) {
	return fgetc(stdin);
}

int ungetc(int c, FILE *stream) {
	if (c == EOF || !stream || !stream->readable) return EOF;
	/* simple pushback: if there is room before buf_pos, rewind */
	if (stream->buf_pos > 0) {
		stream->buf_pos--;
		stream->buf[stream->buf_pos] = (unsigned char)c;
		stream->eof = 0;
		return (unsigned char)c;
	}
	return EOF;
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

static void emit_padded(
		FILE *stream, const char *prefix, size_t prefix_len, const char *body, size_t body_len, int width, char pad, int left
) {
	size_t total = prefix_len + body_len;
	size_t pad_count = (width > 0 && (size_t)width > total) ? (size_t)width - total : 0;

	if (left) {
		for (size_t i = 0; i < prefix_len; i++) fputc(prefix[i], stream);
		for (size_t i = 0; i < body_len; i++) fputc(body[i], stream);
		for (size_t i = 0; i < pad_count; i++) fputc(pad, stream);
	} else if (pad == ' ') {
		// Default space padding goes before sign / base prefix.
		for (size_t i = 0; i < pad_count; i++) fputc(' ', stream);
		for (size_t i = 0; i < prefix_len; i++) fputc(prefix[i], stream);
		for (size_t i = 0; i < body_len; i++) fputc(body[i], stream);
	} else {
		// Explicit pad character ('0' or custom) goes after sign / base prefix.
		for (size_t i = 0; i < prefix_len; i++) fputc(prefix[i], stream);
		for (size_t i = 0; i < pad_count; i++) fputc(pad, stream);
		for (size_t i = 0; i < body_len; i++) fputc(body[i], stream);
	}
}

int vfprintf(FILE *stream, const char *fmt, va_list args) {
	if (!fmt || !stream) return 1;

	while (*fmt) {
		if (*fmt != '%') {
			fputc(*fmt++, stream);
			continue;
		}
		fmt++;
		if (*fmt == '%') {
			fputc('%', stream);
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
				emit_padded(stream, "", 0, s, strlen(s), width, pad, left);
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
				emit_padded(stream, prefix, strlen(prefix), body, body_len,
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
				emit_padded(stream, prefix, strlen(prefix), body, body_len,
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
				fputc('%', stream);
				if (left) fputc('-', stream);
				if (pad != ' ') {
					if (pad == '0') fputc('0', stream);
					else { fputc(':', stream); fputc(pad, stream); }
				}
				fputc(spec, stream);
			} break;
		}
	}
	return 0;
}

int fprintf(FILE *stream, const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	int r = vfprintf(stream, fmt, args);
	va_end(args);
	return r;
}

int printf(const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	int r = vfprintf(stdout, fmt, args);
	va_end(args);
	return r;
}


