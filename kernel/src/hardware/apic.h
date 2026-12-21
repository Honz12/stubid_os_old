#pragma once

// Disable the local APIC so legacy 8259 PIC IRQs reach the CPU's INTR line.
void apic_disable(void);
