#include "ahci.h"
#include "pci.h"
#include "page_alloc.h"
#include "serial.h"
#include "../libs/stdio.h"

#define AHCI_GHC        0x04
#define AHCI_PI         0x0C
#define AHCI_PORT_BASE  0x100
#define AHCI_PORT_SIZE  0x80

#define AHCI_PX_CLB     0x00
#define AHCI_PX_CLBU    0x04
#define AHCI_PX_FB      0x08
#define AHCI_PX_FBU     0x0C
#define AHCI_PX_IS      0x10
#define AHCI_PX_IE      0x14
#define AHCI_PX_CMD     0x18
#define AHCI_PX_TFD     0x20
#define AHCI_PX_SIG     0x24
#define AHCI_PX_SSTS    0x28
#define AHCI_PX_CI      0x38

#define GHC_IE          (1u << 1)
#define GHC_AE          (1u << 31)

#define PX_CMD_ST       (1u << 0)
#define PX_CMD_FRE      (1u << 4)
#define PX_CMD_FR       (1u << 14)
#define PX_CMD_CR       (1u << 15)

#define PX_SIG_ATAPI    0xEB140101u
#define PX_IS_TFES      (1u << 30)
#define PX_IS_ERROR     (PX_IS_TFES | (1u << 24) | (1u << 26) | (1u << 27) | (1u << 28) | (1u << 29))
#define PX_TFD_ERR      (1u << 0)
#define PX_TFD_DF       (1u << 5)

// Command header flags (DW0)
#define CMD_CFL(n)      ((uint32_t)(n))
#define CMD_ATAPI       (1u << 5)
#define CMD_CLR_BUSY    (1u << 10)
#define CMD_PRDTL(n)    ((uint32_t)(n) << 16)

#define AHCI_SECTOR_SIZE 2048u

// DMA buffers allocated from the PMM; their physical addresses are handed to
// the HBA and accessed through the HHDM via phys_to_virt().
static uint64_t ahci_clb_phys;
static uint64_t ahci_fis_phys;
static uint64_t ahci_ct_phys;
static uint64_t ahci_data_phys;
static uint32_t *ahci_cmd_list;   // 32 command headers (1024 bytes)
static uint8_t  *ahci_fis;        // 256-byte FIS receive buffer
static uint8_t  *ahci_cmd_table;  // CFIS + ACMD + PRDT (256 bytes)
static uint8_t  *ahci_data;       // 2048-byte sector bounce buffer

static inline uint32_t mmio_read(volatile uint8_t *base, uint32_t off) {
	return *(volatile uint32_t *)(base + off);
}

static inline void mmio_write(volatile uint8_t *base, uint32_t off, uint32_t val) {
	*(volatile uint32_t *)(base + off) = val;
}

static inline uint32_t port_off(uint8_t port, uint32_t off) {
	return AHCI_PORT_BASE + (uint32_t)port * AHCI_PORT_SIZE + off;
}

static void zero_phys_page(uint64_t phys, uint64_t bytes) {
	uint8_t *v = (uint8_t *)phys_to_virt(phys);
	for (uint64_t i = 0; i < bytes; i++) v[i] = 0;
}

static int ahci_alloc_buffers(void) {
	if (!ahci_clb_phys) {
		ahci_clb_phys  = pmm_alloc_page(); // 1024-byte aligned command list
		ahci_fis_phys  = pmm_alloc_page();
		ahci_ct_phys   = pmm_alloc_page();
		ahci_data_phys = pmm_alloc_page();
		if (!ahci_clb_phys || !ahci_fis_phys || !ahci_ct_phys || !ahci_data_phys) {
			fprintf(&serial, "ahci: failed to allocate DMA buffers\n");
			return 1;
		}
		ahci_cmd_list  = (uint32_t *)phys_to_virt(ahci_clb_phys);
		ahci_fis       = (uint8_t *)phys_to_virt(ahci_fis_phys);
		ahci_cmd_table = (uint8_t *)phys_to_virt(ahci_ct_phys);
		ahci_data      = (uint8_t *)phys_to_virt(ahci_data_phys);
	}
	zero_phys_page(ahci_clb_phys, 1024);
	zero_phys_page(ahci_fis_phys, 256);
	zero_phys_page(ahci_ct_phys, 256);
	return 0;
}

static int ahci_port_start(volatile uint8_t *mmio, uint8_t port) {
	uint32_t base = AHCI_PORT_BASE + (uint32_t)port * AHCI_PORT_SIZE;

	// Stop command engine and wait for CR to clear.
	uint32_t cmd = mmio_read(mmio, base + AHCI_PX_CMD);
	mmio_write(mmio, base + AHCI_PX_CMD, cmd & ~PX_CMD_ST);
	for (uint32_t i = 0; i < 1000000; i++) {
		if (!(mmio_read(mmio, base + AHCI_PX_CMD) & PX_CMD_CR)) break;
	}

	mmio_write(mmio, base + AHCI_PX_CLB,  (uint32_t)ahci_clb_phys);
	mmio_write(mmio, base + AHCI_PX_CLBU, (uint32_t)(ahci_clb_phys >> 32));
	mmio_write(mmio, base + AHCI_PX_FB,   (uint32_t)ahci_fis_phys);
	mmio_write(mmio, base + AHCI_PX_FBU,  (uint32_t)(ahci_fis_phys >> 32));

	mmio_write(mmio, base + AHCI_PX_IS, 0xFFFFFFFFu); // clear pending
	mmio_write(mmio, base + AHCI_PX_IE, 0);           // polling only

	cmd = mmio_read(mmio, base + AHCI_PX_CMD);
	mmio_write(mmio, base + AHCI_PX_CMD, cmd | PX_CMD_FRE | PX_CMD_ST);

	for (uint32_t i = 0; i < 1000000; i++) {
		if (mmio_read(mmio, base + AHCI_PX_CMD) & PX_CMD_FR) return 0;
	}
	return 1;
}

int ahci_atapi_identify(struct block_dev *dev) {
	if (!dev) return 1;

	uint32_t id = pci_config_read32(dev->pci_bus, dev->pci_slot, dev->pci_func, 0x00);
	uint32_t bar5 = pci_config_read32(dev->pci_bus, dev->pci_slot, dev->pci_func, 0x24);
	if ((id & 0xFFFFu) == 0xFFFFu || (bar5 & 0xFFFFFFF0u) == 0) return 1;

	uint32_t bar_phys = bar5 & 0xFFFFFFF0u;
	pci_config_write32(dev->pci_bus, dev->pci_slot, dev->pci_func, 0x24, 0xFFFFFFFFu);
	uint32_t bar_mask = pci_config_read32(dev->pci_bus, dev->pci_slot, dev->pci_func, 0x24)
	                  & 0xFFFFFFF0u;
	pci_config_write32(dev->pci_bus, dev->pci_slot, dev->pci_func, 0x24, bar5);
	uint64_t bar_size = (~bar_mask) + 1u;
	if (bar_size < 0x100) bar_size = 0x100;

	// Limine's HHDM may not cover PCI MMIO holes; map BAR5 explicitly.
	volatile uint8_t *mmio = (volatile uint8_t *)map_mmio(bar_phys, bar_size);
	if (!mmio) {
		fprintf(&serial, "ahci[%s]: map_mmio failed bar=%x size=%x\n",
			dev->name, bar_phys, (uint32_t)bar_size);
		return 1;
	}
	dev->mmio = (void *)mmio;

	// Enable AHCI and disable interrupts. Avoid GHC.HR: QEMU's HBA reset
	// clears PxSIG to 0xFFFFFFFF and does not restore it on FIS RX start.
	mmio_write(mmio, AHCI_GHC, (mmio_read(mmio, AHCI_GHC) & ~GHC_IE) | GHC_AE);

	uint32_t pi = mmio_read(mmio, AHCI_PI);
	for (uint8_t port = 0; port < 32; port++) {
		if (!(pi & (1u << port))) continue;
		if (dev->ahci_port != 0xFF && dev->ahci_port != port) continue;

		uint32_t sig = mmio_read(mmio, port_off(port, AHCI_PX_SIG));
		uint32_t ssts = mmio_read(mmio, port_off(port, AHCI_PX_SSTS));
		if ((ssts & 0x0Fu) != 0x03u) continue; // no device / not active
		if (sig != PX_SIG_ATAPI) continue;

		if (ahci_alloc_buffers()) return 1;
		if (ahci_port_start(mmio, port)) {
			fprintf(&serial, "ahci[%s]: port %u start failed\n", dev->name, port);
			return 1;
		}

		dev->ahci_port = port;
		dev->sector_size = AHCI_SECTOR_SIZE;
		dev->present = 1;
		fprintf(&serial, "ahci[%s]: ready on port %u\n", dev->name, port);
		return 0;
	}

	fprintf(&serial, "ahci[%s]: no ATAPI port found\n", dev->name);
	return 1;
}

int ahci_atapi_read_sector_once(struct block_dev *dev, uint64_t lba, void *dest) {
	if (!dev || !dest || !dev->present || !dev->mmio) return 1;
	if (dev->sector_size != AHCI_SECTOR_SIZE) return 1;
	if (lba > 0xFFFFFFFFULL) return 1;

	volatile uint8_t *mmio = (volatile uint8_t *)dev->mmio;
	uint32_t pbase = AHCI_PORT_BASE + (uint32_t)dev->ahci_port * AHCI_PORT_SIZE;

	for (uint32_t i = 0; i < 1000000; i++) {
		if (!(mmio_read(mmio, pbase + AHCI_PX_CI) & 1u)) break;
	}

	mmio_write(mmio, pbase + AHCI_PX_IS, 0xFFFFFFFFu);

	// Command header slot 0
	uint32_t *hdr = ahci_cmd_list;
	for (uint32_t i = 0; i < 8; i++) hdr[i] = 0;
	hdr[0] = CMD_PRDTL(1) | CMD_CLR_BUSY | CMD_ATAPI | CMD_CFL(5);
	hdr[1] = 0;
	hdr[2] = (uint32_t)ahci_ct_phys;
	hdr[3] = (uint32_t)(ahci_ct_phys >> 32);

	// Command table: CFIS, ATAPI command (ACMD), PRDT
	for (uint32_t i = 0; i < 256; i++) ahci_cmd_table[i] = 0;

	uint8_t *fis = ahci_cmd_table + 0x00;
	fis[0] = 0x27; // REG_H2D
	fis[1] = 0x80; // command bit
	fis[2] = 0xA0; // ATA PACKET
	fis[5] = (uint8_t)(AHCI_SECTOR_SIZE & 0xFF);
	fis[6] = (uint8_t)((AHCI_SECTOR_SIZE >> 8) & 0xFF);

	uint8_t *acmd = ahci_cmd_table + 0x40;
	acmd[0] = 0xA8; // READ(12)
	acmd[2] = (uint8_t)((lba >> 24) & 0xFF);
	acmd[3] = (uint8_t)((lba >> 16) & 0xFF);
	acmd[4] = (uint8_t)((lba >> 8) & 0xFF);
	acmd[5] = (uint8_t)(lba & 0xFF);
	acmd[9] = 1; // transfer length: 1 sector

	uint32_t *prdt = (uint32_t *)(ahci_cmd_table + 0x80);
	prdt[0] = (uint32_t)ahci_data_phys;
	prdt[1] = (uint32_t)(ahci_data_phys >> 32);
	prdt[2] = 0;
	prdt[3] = AHCI_SECTOR_SIZE - 1u; // flags_size: DBC = byte count - 1

	mmio_write(mmio, pbase + AHCI_PX_CI, 1u << 0);

	for (uint32_t i = 0; i < 5000000; i++) {
		uint32_t is = mmio_read(mmio, pbase + AHCI_PX_IS);
		if (is & PX_IS_ERROR) {
			mmio_write(mmio, pbase + AHCI_PX_IS, is);
			fprintf(&serial, "ahci[%s]: cmd error is=%x lba=%u\n", dev->name, is, (uint32_t)lba);
			return 1;
		}
		if (!(mmio_read(mmio, pbase + AHCI_PX_CI) & 1u)) {
			mmio_write(mmio, pbase + AHCI_PX_IS, is);
			uint32_t tfd = mmio_read(mmio, pbase + AHCI_PX_TFD);
			if (tfd & (PX_TFD_ERR | PX_TFD_DF)) {
				fprintf(&serial, "ahci[%s]: cmd tfd=%x lba=%u\n", dev->name, tfd, (uint32_t)lba);
				return 1;
			}
			if (hdr[1] < AHCI_SECTOR_SIZE) {
				fprintf(&serial, "ahci[%s]: short read prdbc=%u lba=%u\n",
					dev->name, hdr[1], (uint32_t)lba);
				return 1;
			}
			uint8_t *out = (uint8_t *)dest;
			for (uint32_t b = 0; b < AHCI_SECTOR_SIZE; b++) out[b] = ahci_data[b];
			return 0;
		}
	}

	mmio_write(mmio, pbase + AHCI_PX_IS, 0xFFFFFFFFu);
	fprintf(&serial, "ahci[%s]: cmd timeout lba=%u ci=%x tfd=%x prdbc=%u\n",
		dev->name, (uint32_t)lba,
		mmio_read(mmio, pbase + AHCI_PX_CI),
		mmio_read(mmio, pbase + AHCI_PX_TFD), hdr[1]);
	return 1;
}
