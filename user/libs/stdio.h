#ifndef STUBID_STDIO_H
#define STUBID_STDIO_H

#include <stddef.h>
#include <stdint.h>
#include "syscalls.h"

#define EOF (-1)

#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2

#define STUBID_BUFSIZ 1024

typedef struct StubidFILE {
    int fd;
    int flags;
    int readable;
    int writable;
    int error;
    int eof;
    int own_fd;
    int buf_mode;
    int buf_dirty;
    unsigned char *buf;
    size_t buf_size;
    size_t buf_pos; /* read: next byte index; write: number of buffered bytes */
    size_t buf_end; /* read: number of valid bytes in buffer */
} FILE;

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

FILE *fopen(const char *path, const char *mode);
int fclose(FILE *stream);
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream);
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);
int fseek(FILE *stream, long offset, int whence);
long ftell(FILE *stream);
int fflush(FILE *stream);
int fileno(FILE *stream);
int feof(FILE *stream);
int ferror(FILE *stream);
void clearerr(FILE *stream);
int setvbuf(FILE *stream, char *buf, int mode, size_t size);

int fputc(int c, FILE *stream);
int fputs(const char *s, FILE *stream);
int fprintf(FILE *stream, const char *fmt, ...);
int putchar(int c);
int puts(const char *s);
int printf(const char *fmt, ...);

int fgetc(FILE *stream);
int getc(FILE *stream);
int getchar(void);
int ungetc(int c, FILE *stream);

#include <stdarg.h>
int vfprintf(FILE *stream, const char *fmt, va_list args);
int vsnprintf(char *buf, size_t size, const char *fmt, va_list args);
int vsprintf(char *buf, const char *fmt, va_list args);
int snprintf(char *buf, size_t size, const char *fmt, ...);
int sprintf(char *buf, const char *fmt, ...);

#endif /* STUBID_STDIO_H */
