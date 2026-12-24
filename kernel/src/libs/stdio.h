#pragma once
#include "types.h"
#include <stdarg.h>

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

extern struct io_stream *stdio_stream;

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

size_t fread(void *dest, size_t size, size_t count, FILE *stream);
size_t fwrite(const void *src, size_t size, size_t count, FILE *stream);
int fseek(FILE *stream, int64_t offset, int whence);
int64_t ftell(FILE *stream);
void fclose(FILE *stream);

int str_to_uint_dec(char *str, uint64_t *dest);

