#pragma once

#include <stdint.h>

// PCI configuration space access via legacy 0xCF8/0xCFC mechanism.
uint32_t pci_config_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void pci_config_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value);

#define PCI_MAX_BUS 8
#define PCI_MAX_SLOT 32

// Scan PCI configuration space for AHCI controllers (vendor 0x8086, device
// 0x0102). Writes up to max (bus, slot, func) triples to the output arrays
// and returns how many were found. Empty slots are skipped.
int pci_scan_ahci(uint8_t *bus_out, uint8_t *slot_out, uint8_t *func_out, int max);
int pci_scan_usb_uhci(uint8_t *bus_out, uint8_t *slot_out, uint8_t *func_out, int max);
