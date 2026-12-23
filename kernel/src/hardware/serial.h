#pragma once

#include <stdint.h>

struct io_stream;

// Global serial stream (defined in main.c, initialized with serial_get_stream()).
extern struct io_stream serial;

void serial_init(void);
void serial_putc(char c);
void serial_puts(const char *s);
void serial_put_hex64(uint64_t value);

// Initialise a write-only io_stream backed by COM1, usable with fprintf().
void serial_get_stream(struct io_stream *stream);
