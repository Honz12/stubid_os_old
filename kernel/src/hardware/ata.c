#include "ata.h"
#include "io.h"
#include "serial.h"
#include "../libs/stdio.h"

#define ATA_REG_DATA       0
#define ATA_REG_ERROR      1
#define ATA_REG_FEATURES   1
#define ATA_REG_SECCOUNT0  2
#define ATA_REG_LBA0       3
#define ATA_REG_LBA1       4
#define ATA_REG_LBA2       5
#define ATA_REG_HDDEVSEL   6
#define ATA_REG_COMMAND    7
#define ATA_REG_STATUS     7

#define ATA_SR_BSY   0x80
#define ATA_SR_DRDY  0x40
#define ATA_SR_DRQ   0x08
#define ATA_SR_ERR   0x01
#define ATA_SR_DF    0x20

#define ATA_CMD_IDENTIFY  0xEC
#define ATA_CMD_READ_PIO  0x20

#define ATA_CMD_WRITE_PIO   0x30
#define ATA_CMD_CACHE_FLUSH 0xE7

static inline uint8_t ata_status(struct block_dev *dev) {
	return inb(dev->io_base + ATA_REG_STATUS);
}

static void ata_io_wait400(struct block_dev *dev) {
	for (int i = 0; i < 4; i++) (void)inb(dev->ctrl_base);
}

static int ata_wait_not_bsy(struct block_dev *dev) {
	for (uint32_t i = 0; i < 1000000; i++) {
		if (!(ata_status(dev) & ATA_SR_BSY)) return 0;
	}
	return 1;
}

static int ata_wait_drq(struct block_dev *dev) {
	for (uint32_t i = 0; i < 1000000; i++) {
		uint8_t st = ata_status(dev);
		if (st & (ATA_SR_ERR | ATA_SR_DF)) return 1;
		if (!(st & ATA_SR_BSY) && (st & ATA_SR_DRQ)) return 0;
	}
	return 1;
}

int ata_identify(struct block_dev *dev) {
	if (!dev) return 1;

	outb(dev->io_base + ATA_REG_HDDEVSEL, (uint8_t)(0xA0 | (dev->drive << 4)));
	ata_io_wait400(dev);

	outb(dev->io_base + ATA_REG_SECCOUNT0, 0);
	outb(dev->io_base + ATA_REG_LBA0, 0);
	outb(dev->io_base + ATA_REG_LBA1, 0);
	outb(dev->io_base + ATA_REG_LBA2, 0);
	outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
	ata_io_wait400(dev);

	uint8_t st = ata_status(dev);
	if (st == 0 || st == 0xFF) {
		fprintf(&serial, "ata[%s]: no device (status=%x)\n", dev->name, st);
		return 1;
	}
	// If LBA1/LBA2 nonzero, it's likely ATAPI, not ATA.
	uint8_t lba1 = inb(dev->io_base + ATA_REG_LBA1);
	uint8_t lba2 = inb(dev->io_base + ATA_REG_LBA2);
	if (lba1 != 0 || lba2 != 0) {
		fprintf(&serial, "ata[%s]: not ATA (sig %x %x)\n", dev->name, lba1, lba2);
		return 1;
	}

	if (ata_wait_not_bsy(dev)) return 1;
	if (ata_wait_drq(dev)) {
		fprintf(&serial, "ata[%s]: identify DRQ timeout/err\n", dev->name);
		return 1;
	}

	uint16_t id[256];
	insw(dev->io_base + ATA_REG_DATA, id, 256);

	uint32_t capacity = ((uint32_t)id[61] << 16) | id[60];
	if (capacity >= (1u << 28)) capacity = (1u << 28) - 1;

	dev->present = 1;
	dev->sector_size = 512;
	dev->total_sectors = capacity;
	return 0;
}

int ata_read_sector_once(struct block_dev *dev, uint64_t lba, void *dest) {
	if (!dev || !dest || !dev->present) return 1;
	if (dev->sector_size != 512) return 1;
	if (lba >= (1ULL << 28)) return 1; // LBA28 only

	if (ata_wait_not_bsy(dev)) return 1;

	outb(dev->io_base + ATA_REG_HDDEVSEL, (uint8_t)(0xE0 | (dev->drive << 4) | ((lba >> 24) & 0x0F)));
	outb(dev->io_base + ATA_REG_FEATURES, 0x00);
	outb(dev->io_base + ATA_REG_SECCOUNT0, 1);
	outb(dev->io_base + ATA_REG_LBA0, (uint8_t)(lba & 0xFF));
	outb(dev->io_base + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
	outb(dev->io_base + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));
	outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_READ_PIO);

	if (ata_wait_drq(dev)) {
		fprintf(&serial, "ata[%s]: read DRQ timeout (lba=%u)\n", dev->name, (uint32_t)lba);
		return 1;
	}

	insw(dev->io_base + ATA_REG_DATA, dest, 256);
	ata_io_wait400(dev);
	return 0;
}

int ata_write_sector(struct block_dev *dev, uint64_t lba, const void *source)
{
	if (!dev || !dev->present || !source) {
		return -1;
	}
	if (dev->sector_size != 512) {
		return -1;
	}
	if (lba >= (1ULL << 28)) {
		/* LBA28 supports up to 28 bits; add LBA48 (0x34) later if needed */
		return -4;
	}

	if (ata_wait_not_bsy(dev) != 0) {
		return -5;
	}

	/* Select drive + LBA mode (0xE0) + top 4 bits of LBA28 */
	outb((uint16_t)(dev->io_base + ATA_REG_HDDEVSEL),
	     (uint8_t)(0xE0 | (dev->drive << 4) | ((lba >> 24) & 0x0F)));
	ata_io_wait400(dev);

	if (ata_wait_not_bsy(dev) != 0) {
		return -5;
	}

	/* Sector count = 1, plus LBA bits 0..23 */
	outb((uint16_t)(dev->io_base + ATA_REG_SECCOUNT0), 1);
	outb((uint16_t)(dev->io_base + ATA_REG_LBA0), (uint8_t)(lba & 0xFF));
	outb((uint16_t)(dev->io_base + ATA_REG_LBA1), (uint8_t)((lba >> 8) & 0xFF));
	outb((uint16_t)(dev->io_base + ATA_REG_LBA2), (uint8_t)((lba >> 16) & 0xFF));

	/* Issue WRITE SECTORS (PIO) */
	outb((uint16_t)(dev->io_base + ATA_REG_COMMAND), ATA_CMD_WRITE_PIO);

	if (ata_wait_drq(dev) != 0) {
		return -6;
	}

	/* Transfer 512 bytes = 256 16-bit words */
	const uint16_t *words = (const uint16_t *)source;
	for (uint32_t i = 0; i < 256; i++) {
		outw((uint16_t)(dev->io_base + ATA_REG_DATA), words[i]);
	}
	ata_io_wait400(dev);

	/* Wait for write completion */
	if (ata_wait_not_bsy(dev) != 0) {
		return -7;
	}

	uint8_t final_st = ata_status(dev);
	if (final_st & (ATA_SR_ERR | ATA_SR_DF)) {
		return -8;
	}

	/* Flush drive write cache */
	outb((uint16_t)(dev->io_base + ATA_REG_COMMAND), ATA_CMD_CACHE_FLUSH);
	if (ata_wait_not_bsy(dev) != 0) {
		return -9;
	}

	return 0;
}
