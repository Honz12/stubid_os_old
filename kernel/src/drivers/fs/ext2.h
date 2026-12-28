#pragma once

#include <stdint.h>
#include <stddef.h>
#include "../../libs/types.h"
#include "../../hardware/block.h"

#define EXT2_ROOT_INO       2
#define EXT2_BAD_INO        1
#define EXT2_LOST_FOUND_INO 11
#define EXT2_MAX_NAME       255

/* FS-neutral attribute bits returned by ext2_readdir(). */
#define EXT2_ATTR_REG       0x20
#define EXT2_ATTR_DIR       0x10

/* Probe an MBR partition (type 0x83) or a standalone ext2 volume and mount it.
 * Returns 0 on success, nonzero on failure. */
int ext2_mount(struct block_dev *dev);

/* Copy the volume label (NUL-terminated) into out. Returns 0 on success,
 * 1 if there is no readable label. */
int ext2_volume_label(struct block_dev *dev, char *out, size_t cap);

/* Format a 512-byte-sector disk as ext2 with an MBR and one Linux partition. */
int ext2_format_disk(struct block_dev *dev, uint32_t total_sectors, const char *label);

FILE *ext2_fopen(const char *path);
FILE *ext2_fopen_flags(const char *path, int create, int truncate);
void ext2_fclose(FILE *stream);

int ext2_mkdir(const char *path);
int ext2_remove(const char *path);
int ext2_remove_dir(const char *path);
int ext2_list_dir(const char *path, FILE *out);

typedef struct ext2_dir ext2_dir_t;

ext2_dir_t *ext2_opendir(const char *path);
/* Returns 1 on entry, 0 on end, -1 on error. */
int ext2_readdir(ext2_dir_t *dir, char *name, size_t name_cap, uint8_t *attr, uint32_t *size);
void ext2_readdir_unget(ext2_dir_t *dir, const char *name, uint8_t attr, uint32_t size);
void ext2_closedir(ext2_dir_t *dir);
