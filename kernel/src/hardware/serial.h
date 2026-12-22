#pragma once

#include <stdint.h>

struct io_stream;

void serial_init(void);
void serial_putc(char c);

// Initialise a write-only io_stream backed by COM1, usable with fprintf().
void serial_get_stream(struct io_stream *stream);
