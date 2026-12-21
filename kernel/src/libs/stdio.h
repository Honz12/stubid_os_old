#pragma once
#include "types.h"

void stdio_bind_stream(struct io_stream *stream);
void putc(char c);
int getc(void);
void fputc(struct io_stream *stream, char c);
int fgetc(struct io_stream *stream);
void puts(const char *str);
void fputs(struct io_stream *stream, const char *str);
void printf(const char *fmt, ...);
void fprintf(struct io_stream *stream, const char *fmt, ...);

