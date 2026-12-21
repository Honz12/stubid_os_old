#pragma once
#include <stdint.h>

void idt_set_gate(uint8_t vec, uint64_t handler, uint16_t selector, uint8_t type_attr);
void idt_load(void);
