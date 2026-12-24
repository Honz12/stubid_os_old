#include <stdint.h>
#include "../../hardware/block.h"

int fat32_format_disk(struct block_dev *dev, uint32_t total_sectors, const char *label);

