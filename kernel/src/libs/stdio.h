#pragma once
#include "types.h"
#include <stdarg.h>

void stdio_bind_stream(struct io_stream *stream);
void putc(char c);
int getc(void);
void fputc(struct io_stream *stream, char c);
int fgetc(struct io_stream *stream);
void puts(const char *str);
void fputs(struct io_stream *stream, const char *str);
void vfprintf(struct io_stream *stream, const char *fmt, va_list args);
void printf(const char *fmt, ...);
void fprintf(struct io_stream *stream, const char *fmt, ...);
void readln(char *buffer, size_t size);

int str_to_uint_dec(char *str, uint64_t *dest);

