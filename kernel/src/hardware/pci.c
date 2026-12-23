#include "pci.h"
#include "io.h"

uint32_t pci_config_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
	uint32_t addr = 0x80000000u
	              | ((uint32_t)bus << 16)
	              | ((uint32_t)slot << 11)
	              | ((uint32_t)func << 8)
	              | ((uint32_t)(offset & 0xFC));
	outl(0xCF8, addr);
	return inl(0xCFC);
}

void pci_config_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value) {
	uint32_t addr = 0x80000000u
	              | ((uint32_t)bus << 16)
	              | ((uint32_t)slot << 11)
	              | ((uint32_t)func << 8)
	              | ((uint32_t)(offset & 0xFC));
	outl(0xCF8, addr);
	outl(0xCFC, value);
}
