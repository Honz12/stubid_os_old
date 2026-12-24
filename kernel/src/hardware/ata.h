#pragma once

#include <stdint.h>
#include "block.h"

// Identify an ATA (PIO) device on an IDE channel.
// Returns 0 on success, 1 on failure.
int ata_identify(struct block_dev *dev);

// Read one 512-byte sector via ATA PIO LBA28. Single attempt.
// Returns 0 on success, 1 on failure.
int ata_read_sector_once(struct block_dev *dev, uint64_t lba, void *dest);

int ata_write_sector(struct block_dev *dev, uint64_t lba, const void *source);

