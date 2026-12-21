#pragma once

#include <stdbool.h>

void ps2_keyboard_irq_handler(void);

// Non-blocking read from the keyboard input queue.
bool keyboard_pop(char *out);

// Blocking read; halts until a character is available.
char keyboard_getc(void);
