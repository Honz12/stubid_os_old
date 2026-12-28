#pragma once

#include <stdint.h>

typedef enum {
	BLOCK_DEV_NONE = 0,
	BLOCK_DEV_ISO,          // Auto-detect ISO device (legacy ATAPI or AHCI ATAPI)
	BLOCK_DEV_ATAPI,        // Legacy IDE PIO CD/DVD (2048-byte sectors)
	BLOCK_DEV_ATA,          // Legacy IDE PIO HDD (512-byte sectors)
	BLOCK_DEV_AHCI_ATAPI,   // AHCI SATA ATAPI CD/DVD (2048-byte sectors)
	BLOCK_DEV_AHCI_ATA      // AHCI SATA HDD (512-byte sectors)
} block_dev_type;

extern const char *const block_dev_type_names[];

struct block_dev {
	const char *id;         // stable selection id ("disk0", "disk0p1", "iso0", ...)
	char name[12];          // display name: FS label or fallback id
	block_dev_type type;

	// Legacy IDE fields (BLOCK_DEV_ATAPI / BLOCK_DEV_ATA)
	uint16_t io_base;       // command block base (primary 0x1F0, secondary 0x170)
	uint16_t ctrl_base;     // control block base (primary 0x3F6, secondary 0x376)
	uint8_t drive;          // 0 = master, 1 = slave

	// AHCI fields (BLOCK_DEV_AHCI_ATAPI)
	uint8_t pci_bus;        // AHCI controller PCI bus
	uint8_t pci_slot;       // AHCI controller PCI device/slot
	uint8_t pci_func;       // AHCI controller PCI function
	uint8_t ahci_port;      // 0xFF = auto-detect ATAPI port
	void *mmio;             // mapped AHCI HBA BAR5, filled by block_init_dev()

	uint32_t sector_size;   // bytes per logical sector/block
	uint32_t total_sectors; // LBA28 capacity in sectors (0 if unknown)
	int present;            // 1 if device identified/ready

	// Partition view (if parent != NULL, this dev maps into parent)
	struct block_dev *parent;
	uint64_t part_lba;      // starting LBA on parent
	uint32_t part_sectors;  // size in sectors
	uint8_t part_index;     // 1-based partition index
	uint8_t part_type;      // MBR partition type
};

// Preconfigured devices (edit fields before block_init_dev() to target another device).
// The default iso_dev matches QEMU -M q35 -cdrom (ICH9 AHCI, ATAPI port auto-detected).
//extern struct block_dev iso_dev;
//extern struct block_dev disk_dev;

#define MAX_DISK_DEVICES 16
extern struct block_dev *disk_devices[MAX_DISK_DEVICES];

// Probe/identify a device. Returns 0 on success, 1 on failure.
int block_init_dev(struct block_dev *dev);

// Return the first registered device that is a writable ATA/AHCI-ATA disk.
struct block_dev *block_get_primary_ata(void);

// Return preferred data partition (ext2 partition first, then FAT32 partition, then whole disk).
struct block_dev *block_get_data_partition(void);

// Scan for disk devices (ATA primary, ATAPI secondary, AHCI via PCI config
// space). Registers discovered devices in disk_devices[] and returns how
// many were found.
int block_scan_devices(void);

// Read one sector/block at LBA into dest (must be at least dev->sector_size bytes).
// Returns 0 on success, 1 on failure. Retries automatically, up to 3 tries max.
int read_sector(struct block_dev *dev, uint64_t lba, void *dest);

int write_sector(struct block_dev *dev, uint64_t lba, const void *source);

// Searches the registered disk table for a disk device
// Returns NULL on failiure
struct block_dev *block_get_disk(const char *id);

