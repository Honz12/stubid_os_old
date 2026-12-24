#pragma once
#include <stddef.h>
#include <stdint.h>
#include "libs/types.h"

size_t strlen(const char *str);
int strcmp(const char *s1, const char *s2);
void dump_mem(const void *mem, size_t size, uint8_t bytes_per_line, FILE *out);

