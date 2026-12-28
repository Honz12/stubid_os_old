#include <stdint.h>
#include "libs/types.h"
#include "hardware/block.h"

int install_os(FILE *stdout, FILE *stderr, struct block_dev *selected_disk, const char *volume_label);

