#include "block.h"
#include "ata.h"
#include "atapi.h"
#include "ahci.h"
#include "serial.h"
#include "../libs/stdio.h"
#include "../libs/string.h"

const char *const block_dev_type_names[] = {
	"None",
	"ISO",
	"ATAPI",
	"ATA",
	"AHCI-ATAPI"
};

static struct block_dev iso_dev = {
	.name = "iso",
	.type = BLOCK_DEV_ISO,
	.io_base = 0x170, // secondary IDE channel (QEMU default i440FX CDROM)
	.ctrl_base = 0x376,
	.drive = 0, // master
	.pci_bus = 0,
	.pci_slot = 31, // ICH9 AHCI on QEMU q35 (00:1f.2)
	.pci_func = 2,
	.ahci_port = 0xFF, // auto-detect ATAPI port
	.sector_size = 2048,
	.present = 0
};

static struct block_dev disk_dev = {
	.name = "disk",
	.type = BLOCK_DEV_ATA,
	.io_base = 0x1F0, // primary IDE channel
	.ctrl_base = 0x3F6,
	.drive = 0, // master
	.sector_size = 512,
	.present = 0
};

struct block_dev *disk_devices[MAX_DISK_DEVICES] = {
	&iso_dev,
	&disk_dev,
};

int block_init_dev(struct block_dev *dev) {
	if (!dev) return 1;

	switch (dev->type) {
		case BLOCK_DEV_ISO:
			// Try legacy IDE ATAPI first, then AHCI ATAPI.
			if (dev->io_base && atapi_identify(dev) == 0) {
				dev->type = BLOCK_DEV_ATAPI;
				return 0;
			}
			if (ahci_atapi_identify(dev) == 0) {
				dev->type = BLOCK_DEV_AHCI_ATAPI;
				return 0;
			}
			return 1;
		case BLOCK_DEV_ATAPI:
			return atapi_identify(dev);
		case BLOCK_DEV_ATA:
			return ata_identify(dev);
		case BLOCK_DEV_AHCI_ATAPI:
			return ahci_atapi_identify(dev);
		default:
			fprintf(&serial, "block[%s]: unknown device type\n", dev->name ? dev->name : "?");
			return 1;
	}
}

static int read_sector_once(struct block_dev *dev, uint64_t lba, void *dest) {
	switch (dev->type) {
		case BLOCK_DEV_ATAPI:
			return atapi_read_sector_once(dev, lba, dest);
		case BLOCK_DEV_ATA:
			return ata_read_sector_once(dev, lba, dest);
		case BLOCK_DEV_AHCI_ATAPI:
			return ahci_atapi_read_sector_once(dev, lba, dest);
		default:
			return 1;
	}
}

int read_sector(struct block_dev *dev, uint64_t lba, void *dest) {
	if (!dev || !dest) {
		fprintf(&serial, "block: read_sector invalid args\n");
		return 1;
	}
	if (!dev->present) {
		fprintf(&serial, "block[%s]: device not present\n", dev->name ? dev->name : "?");
		return 1;
	}

	for (int attempt = 1; attempt <= 3; attempt++) {
		int rc = read_sector_once(dev, lba, dest);
		if (rc == 0) {
			if (attempt > 1) {
				fprintf(&serial, "block[%s]: lba=%u ok on attempt %d\n",
					dev->name, (uint32_t)lba, attempt);
			}
			return 0;
		}

		fprintf(&serial, "block[%s]: read failed lba=%u attempt %d/3\n",
			dev->name, (uint32_t)lba, attempt);
	}

	fprintf(&serial, "block[%s]: giving up lba=%u\n", dev->name, (uint32_t)lba);
	return 1;
}

int write_sector(struct block_dev *dev, uint64_t lba, const void *source) {
	if (!dev || !dev->present || !source) {
		return -1;
	}

	switch (dev->type) {
		case BLOCK_DEV_ATA:
			//fprintf(&serial, "Writing sector 0x%016lx with %p\n", lba, source);
			return ata_write_sector(dev, lba, source);

		case BLOCK_DEV_AHCI_ATA:
			return -4;
			//return ahci_write_sector(dev, lba, source);

		case BLOCK_DEV_ATAPI:
		case BLOCK_DEV_AHCI_ATAPI:
			// Optické mechaniky / ISO jsou jen pro čtení
			return -2;

		case BLOCK_DEV_NONE:
		case BLOCK_DEV_ISO:
		default:
			return -3;
	}
}

struct block_dev *block_get_disk(const char *id) {
	if (!id) return NULL;
	for (int i = 0; i < MAX_DISK_DEVICES; i++) {
		if (disk_devices[i] && disk_devices[i]->name &&
		    strcmp(disk_devices[i]->name, id) == 0) {
			return disk_devices[i];
		}
	}
	return NULL;
}


