#pragma once

#include <stdint.h>
#include <stddef.h>
#include "../../hardware/block.h"

#define ISO9660_MAX_NAME 255

typedef struct {
	struct block_dev *dev;
	uint32_t logical_block_size;
	uint32_t root_extent;
	uint32_t root_size;
} iso9660_t;

// Called for each entry in a directory. Return nonzero to stop iteration.
typedef int (*iso9660_dir_cb)(const char *name, size_t name_len, int is_dir,
                              uint32_t extent, uint32_t size, void *ctx);

// Receives consecutive chunks of a file's data. Return nonzero on error.
typedef int (*iso9660_data_cb)(const void *data, size_t len, void *ctx);

// Mount an ISO9660 volume (2048-byte logical blocks) from a block device.
// Returns 0 on success, nonzero on failure.
int iso9660_mount(iso9660_t *fs, struct block_dev *dev);

// Walk a directory extent. Returns 0 when all entries were visited,
// nonzero on error (or the callback's nonzero return value).
int iso9660_read_dir(iso9660_t *fs, uint32_t extent, uint32_t size,
                     iso9660_dir_cb cb, void *ctx);

// Stream a file's extent to the sink callback. Returns 0 on success.
int iso9660_read_data(iso9660_t *fs, uint32_t extent, uint32_t size,
                      iso9660_data_cb cb, void *ctx);
