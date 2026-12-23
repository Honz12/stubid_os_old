#pragma once

#include <stdint.h>
#include "block.h"

// Identify an ATAPI (packet) device on an IDE channel.
// Returns 0 on success, 1 on failure.
int atapi_identify(struct block_dev *dev);

// Read one 2048-byte sector via ATAPI READ(12). Single attempt.
// Returns 0 on success, 1 on failure.
int atapi_read_sector_once(struct block_dev *dev, uint64_t lba, void *dest);
