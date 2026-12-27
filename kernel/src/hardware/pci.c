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

#define PCI_MAX_BUS 8
#define PCI_MAX_SLOT 32

// Scan PCI configuration space for AHCI controllers (vendor 0x8086, device
// 0x0102). Fills bus/slot/func arrays (one entry per AHCI device) and
// returns how many were found.
int pci_scan_ahci(uint8_t *bus_out, uint8_t *slot_out, uint8_t *func_out, int max)
{
	int found = 0;
	if (!bus_out || !slot_out || !func_out || max <= 0) return 0;

	for (int bus = 0; bus < PCI_MAX_BUS && found < max; bus++) {
		for (int slot = 0; slot < PCI_MAX_SLOT && found < max; slot++) {
			uint32_t vendor = pci_config_read32((uint8_t)bus, (uint8_t)slot, 0, 0x00);
			uint32_t device = pci_config_read32((uint8_t)bus, (uint8_t)slot, 0, 0x01);
			if (vendor == 0xFFFFu || device == 0xFFu) continue; // empty slot
			if (vendor != 0x8086u || device != 0x0102u) continue;
			if (found >= max) break;
			bus_out[found] = (uint8_t)bus;
			slot_out[found] = (uint8_t)slot;
			func_out[found] = 0;
			found++;
		}
	}
	return found;
}

int pci_scan_usb_uhci(uint8_t *bus_out, uint8_t *slot_out, uint8_t *func_out, int max)
{
	int found = 0;
	if (!bus_out || !slot_out || !func_out || max <= 0) return 0;
	for (int bus = 0; bus < PCI_MAX_BUS && found < max; bus++) {
		for (int slot = 0; slot < PCI_MAX_SLOT && found < max; slot++) {
			uint32_t id = pci_config_read32((uint8_t)bus, (uint8_t)slot, 0, 0x00);
			uint16_t vendor = (uint16_t)(id & 0xFFFF);
			if (vendor == 0xFFFF) continue;
			/* check multifunction bit */
			uint32_t hdr = pci_config_read32((uint8_t)bus, (uint8_t)slot, 0, 0x0C);
			int funcs = ((hdr >> 16) & 0x80) ? 8 : 1;
			for (int func = 0; func < funcs && found < max; func++) {
				uint32_t id2 = pci_config_read32((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x00);
				uint16_t v = (uint16_t)(id2 & 0xFFFF);
				if (v == 0xFFFF) continue;
				uint32_t classreg = pci_config_read32((uint8_t)bus, (uint8_t)slot, (uint8_t)func, 0x08);
				uint8_t classc = (uint8_t)(classreg >> 24);
				uint8_t sub = (uint8_t)(classreg >> 16);
				uint8_t prog = (uint8_t)(classreg >> 8);
				if (classc == 0x0C && sub == 0x03 && prog == 0x00) {
					bus_out[found] = (uint8_t)bus;
					slot_out[found] = (uint8_t)slot;
					func_out[found] = (uint8_t)func;
					found++;
				}
			}
		}
	}
	return found;
}
