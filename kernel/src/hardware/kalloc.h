#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

void *kalloc(size_t size);
void kfree(void *ptr);

