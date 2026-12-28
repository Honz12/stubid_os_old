#include "block.h"
#include "ata.h"
#include "pci.h"
#include "atapi.h"
#include "ahci.h"
#include "serial.h"
#include "spinlock.h"
#include "../libs/stdio.h"
#include "../libs/string.h"

static spinlock_t block_lock = 0;

const char *const block_dev_type_names[] = {
	"None",
	"ISO",
	"ATAPI",
	"ATA",
	"AHCI-ATAPI",
	"AHCI-ATA"
};

static void bset_name(struct block_dev *dev, const char *name) {
	int i = 0;
	while (name[i] && i < (int)sizeof(dev->name) - 1) {
		dev->name[i] = name[i];
		i++;
	}
	dev->name[i] = '\0';
}

static void bmake_id(char *buf, size_t cap, const char *prefix, int idx) {
	// cap is expected >= 8
	size_t p = 0;
	while (prefix[p] && p + 2 < cap) { buf[p] = prefix[p]; p++; }
	// idx is small (0-15)
	if (idx >= 10) {
		buf[p++] = (char)('0' + (idx / 10) % 10);
		buf[p++] = (char)('0' + idx % 10);
	} else {
		buf[p++] = (char)('0' + idx);
	}
	buf[p] = '\0';
}

static void bmake_part_id(char *buf, size_t cap, const char *disk_id, int part_idx) {
	size_t p = 0;
	while (disk_id && disk_id[p] && p + 4 < cap) { buf[p] = disk_id[p]; p++; }
	if (p + 3 < cap) {
		buf[p++] = 'p';
		if (part_idx >= 10) { buf[p++] = (char)('0' + (part_idx / 10) % 10); buf[p++] = (char)('0' + part_idx % 10); }
		else buf[p++] = (char)('0' + part_idx);
	}
	buf[p] = '\0';
}

// Devices discovered by block_scan_devices().
static struct block_dev scanned_devices[MAX_DISK_DEVICES];
static char scanned_ids[MAX_DISK_DEVICES][16];
static struct block_dev scanned_partitions[MAX_DISK_DEVICES];
static char scanned_part_ids[MAX_DISK_DEVICES][16];
struct block_dev *disk_devices[MAX_DISK_DEVICES] = { 0 };

static uint32_t le32_local(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int read_sector_once(struct block_dev *dev, uint64_t lba, void *dest);

static void block_register_partitions(struct block_dev *parent, int *count, int *part_slot) {
	if (!parent || !parent->present) return;
	if (parent->type != BLOCK_DEV_ATA && parent->type != BLOCK_DEV_AHCI_ATA) return;
	if (parent->sector_size != 512) return;
	uint8_t mbr[512];
	if (read_sector_once(parent, 0, mbr) != 0) return;
	if (mbr[510] != 0x55 || mbr[511] != 0xAA) return;

	for (int i = 0; i < 4 && *count < MAX_DISK_DEVICES && *part_slot < MAX_DISK_DEVICES; i++) {
		const uint8_t *pe = mbr + 446 + i * 16;
		uint8_t ptype = pe[4];
		uint32_t lba = le32_local(pe + 8);
		uint32_t sectors = le32_local(pe + 12);
		if (ptype == 0 || sectors == 0) continue;
		if ((uint64_t)lba + sectors > parent->total_sectors && parent->total_sectors != 0) continue;

		struct block_dev *pd = &scanned_partitions[*part_slot];
		for (size_t _i=0; _i<sizeof(*pd); _i++) ((uint8_t*)pd)[_i]=0;
		bmake_part_id(scanned_part_ids[*part_slot], sizeof(scanned_part_ids[*part_slot]), parent->id ? parent->id : "disk", i + 1);
		pd->id = scanned_part_ids[*part_slot];
		bset_name(pd, pd->id);
		pd->type = parent->type;
		pd->io_base = parent->io_base;
		pd->ctrl_base = parent->ctrl_base;
		pd->drive = parent->drive;
		pd->pci_bus = parent->pci_bus;
		pd->pci_slot = parent->pci_slot;
		pd->pci_func = parent->pci_func;
		pd->ahci_port = parent->ahci_port;
		pd->mmio = parent->mmio;
		pd->sector_size = parent->sector_size;
		pd->total_sectors = sectors;
		pd->present = 1;
		pd->parent = parent;
		pd->part_lba = lba;
		pd->part_sectors = sectors;
		pd->part_index = (uint8_t)(i + 1);
		pd->part_type = ptype;

		disk_devices[*count] = pd;
		(*count)++;
		(*part_slot)++;
		fprintf(&serial, "block: part %s type=0x%x lba=%u sectors=%u\n", pd->id, ptype, lba, sectors);
	}
}

// Scan for disk devices instead of hardcoding them:
//   - ATA on primary/secondary IDE channels (master+slave)
//   - ATAPI on primary/secondary IDE channels (master+slave)
//   - AHCI controllers found via the PCI config space scan (ATAPI ports)
// Only devices that identify successfully are registered.
int block_scan_devices(void) {
	int count = 0;
	int disk_idx = 0;
	int iso_idx = 0;
	int part_slot = 0;

	struct {
		uint16_t io;
		uint16_t ctrl;
	} ide_channels[2] = {
		{ 0x1F0, 0x3F6 }, // primary
		{ 0x170, 0x376 }, // secondary
	};

	// Probe all 4 legacy IDE slots. Try ATA first, then ATAPI.
	for (int ch = 0; ch < 2 && count < MAX_DISK_DEVICES; ch++) {
		for (int drive = 0; drive < 2 && count < MAX_DISK_DEVICES; drive++) {
			// Try ATA
			struct block_dev cand = {0};
			cand.type = BLOCK_DEV_ATA;
			cand.io_base = ide_channels[ch].io;
			cand.ctrl_base = ide_channels[ch].ctrl;
			cand.drive = (uint8_t)drive;
			cand.sector_size = 512;
			cand.present = 0;
			if (block_init_dev(&cand) == 0 && cand.present) {
				bmake_id(scanned_ids[count], sizeof(scanned_ids[count]), "disk", disk_idx++);
				cand.id = scanned_ids[count];
				bset_name(&cand, cand.id);
				scanned_devices[count] = cand;
				count++;
				block_register_partitions(&scanned_devices[count-1], &count, &part_slot);
				continue;
			}

			// Try ATAPI
			struct block_dev catapi = {0};
			catapi.type = BLOCK_DEV_ATAPI;
			catapi.io_base = ide_channels[ch].io;
			catapi.ctrl_base = ide_channels[ch].ctrl;
			catapi.drive = (uint8_t)drive;
			catapi.sector_size = 2048;
			catapi.present = 0;
			if (block_init_dev(&catapi) == 0 && catapi.present) {
				bmake_id(scanned_ids[count], sizeof(scanned_ids[count]), "iso", iso_idx++);
				catapi.id = scanned_ids[count];
				bset_name(&catapi, catapi.id);
				scanned_devices[count++] = catapi;
			}
		}
	}

	// AHCI controllers found via PCI config space scan.
	{
		uint8_t buses[MAX_DISK_DEVICES];
		uint8_t slots[MAX_DISK_DEVICES];
		uint8_t funcs[MAX_DISK_DEVICES];
		int n = pci_scan_ahci(buses, slots, funcs, MAX_DISK_DEVICES);
		for (int i = 0; i < n && count < MAX_DISK_DEVICES; i++) {
			struct block_dev cand = {0};
			cand.type = BLOCK_DEV_ISO;
			cand.pci_bus = buses[i];
			cand.pci_slot = slots[i];
			cand.pci_func = funcs[i];
			cand.ahci_port = 0xFF; // auto-detect ATAPI port
			cand.sector_size = 2048;
			cand.present = 0;
			if (block_init_dev(&cand) == 0 && cand.present) {
				bmake_id(scanned_ids[count], sizeof(scanned_ids[count]), "iso", iso_idx++);
				cand.id = scanned_ids[count];
				bset_name(&cand, cand.id);
				scanned_devices[count++] = cand;
			}
		}
	}

	for (int i = 0; i < count; i++) {
		disk_devices[i] = &scanned_devices[i];
	}
	if (count > 0) {
		fprintf(&serial, "block: scan found %d device(s)\n", count);
	}
	return count;
}

// Return the first registered device that is a writable ATA/AHCI-ATA disk.
struct block_dev *block_get_primary_ata(void) {
	for (int i = 0; i < MAX_DISK_DEVICES; i++) {
		if (disk_devices[i] && disk_devices[i]->present && !disk_devices[i]->parent &&
		    (disk_devices[i]->type == BLOCK_DEV_ATA ||
		     disk_devices[i]->type == BLOCK_DEV_AHCI_ATA)) {
			return disk_devices[i];
		}
	}
	return NULL;
}

struct block_dev *block_get_data_partition(void) {
	struct block_dev *fat = NULL;
	for (int i = 0; i < MAX_DISK_DEVICES; i++) {
		struct block_dev *d = disk_devices[i];
		if (!d || !d->present || !d->parent) continue;
		if (d->part_type == 0x83) return d;
		if ((d->part_type == 0x0C || d->part_type == 0x0B || d->part_type == 0x06 || d->part_type == 0x0E) && !fat) fat = d;
	}
	if (fat) return fat;
	return block_get_primary_ata();
}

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
	if (dev->parent) {
		if (dev->part_sectors && lba >= dev->part_sectors) return 1;
		return read_sector(dev->parent, dev->part_lba + lba, dest);
	}
	if (!dev->present) {
		fprintf(&serial, "block[%s]: device not present\n", dev->name ? dev->name : "?");
		return 1;
	}

	uint64_t flags = spin_lock_irq(&block_lock);
	for (int attempt = 1; attempt <= 3; attempt++) {
		int rc = read_sector_once(dev, lba, dest);
		if (rc == 0) {
			if (attempt > 1) {
				fprintf(&serial, "block[%s]: lba=%u ok on attempt %d\n",
					dev->name, (uint32_t)lba, attempt);
			}
			spin_unlock_irq(&block_lock, flags);
			return 0;
		}

		fprintf(&serial, "block[%s]: read failed lba=%u attempt %d/3\n",
			dev->name, (uint32_t)lba, attempt);
	}

	fprintf(&serial, "block[%s]: giving up lba=%u\n", dev->name, (uint32_t)lba);
	spin_unlock_irq(&block_lock, flags);
	return 1;
}

int write_sector(struct block_dev *dev, uint64_t lba, const void *source) {
	if (!dev || !source) {
		return -1;
	}
	if (dev->parent) {
		if (dev->part_sectors && lba >= dev->part_sectors) return -1;
		return write_sector(dev->parent, dev->part_lba + lba, source);
	}
	if (!dev->present) {
		return -1;
	}

	uint64_t flags = spin_lock_irq(&block_lock);
	int rc;
	switch (dev->type) {
		case BLOCK_DEV_ATA:
			rc = ata_write_sector(dev, lba, source);
			break;

		case BLOCK_DEV_AHCI_ATA:
			rc = -4;
			break;

		case BLOCK_DEV_ATAPI:
		case BLOCK_DEV_AHCI_ATAPI:
			rc = -2; // read-only media
			break;

		case BLOCK_DEV_NONE:
		case BLOCK_DEV_ISO:
		default:
			rc = -3;
			break;
	}
	spin_unlock_irq(&block_lock, flags);
	return rc;
}

struct block_dev *block_get_disk(const char *id) {
	if (!id) return NULL;
	for (int i = 0; i < MAX_DISK_DEVICES; i++) {
		if (!disk_devices[i]) continue;
		if (disk_devices[i]->id && strcmp(disk_devices[i]->id, id) == 0) {
			return disk_devices[i];
		}
		if (disk_devices[i]->name[0] && strcmp(disk_devices[i]->name, id) == 0) {
			return disk_devices[i];
		}
	}
	return NULL;
}


