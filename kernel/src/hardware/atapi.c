#include "atapi.h"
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
#define ATA_SR_DRQ   0x08
#define ATA_SR_ERR   0x01
#define ATA_SR_DF    0x20

#define ATA_CMD_IDENTIFY_PACKET 0xA1
#define ATA_CMD_PACKET          0xA0

static inline uint8_t ata_status(struct block_dev *dev) {
	return inb(dev->io_base + ATA_REG_STATUS);
}

static void ata_io_wait400(struct block_dev *dev) {
	for (int i = 0; i < 4; i++) {
		(void)inb(dev->ctrl_base);
	}
}

static int ata_wait_not_bsy(struct block_dev *dev) {
	for (uint32_t i = 0; i < 1000000; i++) {
		uint8_t st = ata_status(dev);
		if (!(st & ATA_SR_BSY)) return 0;
	}
	return 1;
}

static int ata_wait_drq(struct block_dev *dev) {
	for (uint32_t i = 0; i < 1000000; i++) {
		uint8_t st = ata_status(dev);
		if (st & ATA_SR_ERR) return 1;
		if (st & ATA_SR_DF)  return 1;
		if (!(st & ATA_SR_BSY) && (st & ATA_SR_DRQ)) return 0;
	}
	return 1;
}

static int atapi_select(struct block_dev *dev) {
	outb(dev->io_base + ATA_REG_HDDEVSEL, (uint8_t)(0xA0 | (dev->drive << 4)));
	ata_io_wait400(dev);
	return ata_wait_not_bsy(dev);
}

static void ata_soft_reset(struct block_dev *dev) {
	// nIEN=1, SRST=1
	outb(dev->ctrl_base, 0x06);
	for (volatile int i = 0; i < 10000; i++) __asm__ volatile("pause");
	outb(dev->ctrl_base, 0x02);
	for (volatile int i = 0; i < 10000; i++) __asm__ volatile("pause");
}

int atapi_identify(struct block_dev *dev) {
	if (!dev) return 1;

	ata_soft_reset(dev);
	if (atapi_select(dev)) return 1;

	// Zero regs and issue IDENTIFY PACKET DEVICE
	outb(dev->io_base + ATA_REG_SECCOUNT0, 0);
	outb(dev->io_base + ATA_REG_LBA0, 0);
	outb(dev->io_base + ATA_REG_LBA1, 0);
	outb(dev->io_base + ATA_REG_LBA2, 0);
	outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY_PACKET);
	ata_io_wait400(dev);

	uint8_t st = ata_status(dev);
	if (st == 0 || st == 0xFF) {
		fprintf(&serial, "atapi[%s]: no device (status=%x)\n", dev->name, st);
		return 1;
	}

	if (ata_wait_not_bsy(dev)) return 1;
	if (ata_wait_drq(dev)) {
		fprintf(&serial, "atapi[%s]: identify DRQ timeout/err\n", dev->name);
		return 1;
	}

	// Read and discard identify data (256 words)
	uint16_t id[256];
	insw(dev->io_base + ATA_REG_DATA, id, 256);

	// Word 0: bits 14-15 = 10b for ATAPI
	uint16_t type = (id[0] >> 14) & 0x3;
	if (type != 2) {
		fprintf(&serial, "atapi[%s]: not ATAPI device (type=%u)\n", dev->name, type);
		return 1;
	}

	dev->present = 1;
	dev->sector_size = 2048;
	return 0;
}

int atapi_read_sector_once(struct block_dev *dev, uint64_t lba, void *dest) {
	if (!dev || !dest || !dev->present) return 1;
	if (dev->sector_size != 2048) return 1;
	if (lba > 0xFFFFFFFFULL) return 1; // READ(12) takes 32-bit LBA

	if (atapi_select(dev)) return 1;

	// PIO mode, byte count = sector size
	outb(dev->io_base + ATA_REG_FEATURES, 0x00);
	outb(dev->io_base + ATA_REG_LBA1, (uint8_t)(dev->sector_size & 0xFF));
	outb(dev->io_base + ATA_REG_LBA2, (uint8_t)((dev->sector_size >> 8) & 0xFF));
	outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_PACKET);

	if (ata_wait_drq(dev)) {
		fprintf(&serial, "atapi[%s]: packet DRQ timeout\n", dev->name);
		return 1;
	}

	// ATAPI READ(12) packet (big endian fields), 12 bytes = 6 words
	uint8_t pkt[12] = {0};
	pkt[0] = 0xA8; // READ(12)
	pkt[2] = (uint8_t)((lba >> 24) & 0xFF);
	pkt[3] = (uint8_t)((lba >> 16) & 0xFF);
	pkt[4] = (uint8_t)((lba >> 8) & 0xFF);
	pkt[5] = (uint8_t)(lba & 0xFF);
	pkt[9] = 1; // transfer length = 1 block

	outsw(dev->io_base + ATA_REG_DATA, pkt, 6);

	if (ata_wait_drq(dev)) {
		fprintf(&serial, "atapi[%s]: data DRQ timeout (lba=%u)\n", dev->name, (uint32_t)lba);
		return 1;
	}

	// Read actual byte count transferred (may differ, but for 2048 should match)
	uint16_t size = (uint16_t)inb(dev->io_base + ATA_REG_LBA1) |
	                ((uint16_t)inb(dev->io_base + ATA_REG_LBA2) << 8);
	if (size == 0 || size > dev->sector_size) size = (uint16_t)dev->sector_size;

	insw(dev->io_base + ATA_REG_DATA, dest, (uint32_t)size / 2);

	// If device transferred more than we read (shouldn't), drain.
	// Also wait for completion.
	for (uint32_t i = 0; i < 1000000; i++) {
		uint8_t st = ata_status(dev);
		if (st & ATA_SR_ERR) return 1;
		if (!(st & ATA_SR_BSY) && !(st & ATA_SR_DRQ)) break;
		if (st & ATA_SR_DRQ) {
			// drain stray word
			(void)inw(dev->io_base + ATA_REG_DATA);
		}
	}

	return 0;
}
