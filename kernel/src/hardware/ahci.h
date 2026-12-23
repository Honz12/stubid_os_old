#pragma once

#include <stdint.h>
#include "block.h"

// Identify an AHCI ATAPI (optical) device described by dev's PCI/port fields.
// Returns 0 on success, 1 on failure.
int ahci_atapi_identify(struct block_dev *dev);

// Read one 2048-byte sector via AHCI ATAPI READ(12). Single attempt.
// Returns 0 on success, 1 on failure.
int ahci_atapi_read_sector_once(struct block_dev *dev, uint64_t lba, void *dest);
