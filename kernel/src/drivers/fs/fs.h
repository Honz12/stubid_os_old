#pragma once

#include <stdint.h>
#include <stddef.h>
#include "../../libs/types.h"
#include "../../hardware/block.h"

/* FS-neutral directory entry attributes (shared by FAT32 and ext2). */
#define FS_ATTR_DIR 0x10
#define FS_ATTR_REG 0x20

typedef enum {
	FS_TYPE_NONE = 0,
	FS_TYPE_FAT32,
	FS_TYPE_EXT2,
	FS_TYPE_PROC
} fs_type_t;

/* Auto-detect and mount either FAT32 or ext2 on dev. Returns 0 on success. */
int fs_mount(struct block_dev *dev);
const char *fs_type_name(void);

/* Copy the mounted/available volume label into out. */
int fs_volume_label(struct block_dev *dev, char *out, size_t cap);

/* Format dev as "fat32" or "ext2" (NULL defaults to the active FS), then
 * re-mount it. Returns 0 on success. */
int fs_format(struct block_dev *dev, const char *type,
              uint32_t total_sectors, const char *label);

FILE *fs_fopen(const char *path);
FILE *fs_fopen_flags(const char *path, int create, int truncate);
void fs_fclose(FILE *stream);

int fs_mkdir(const char *path);
int fs_remove(const char *path);
int fs_remove_dir(const char *path);
int fs_list_dir(const char *path, FILE *out);

typedef struct fs_dir fs_dir_t;

fs_dir_t *fs_opendir(const char *path);
/* Returns 1 on entry, 0 on end, -1 on error. */
int fs_readdir(fs_dir_t *dir, char *name, size_t name_cap,
               uint8_t *attr, uint32_t *size);
void fs_readdir_unget(fs_dir_t *dir, const char *name,
                      uint8_t attr, uint32_t size);
void fs_closedir(fs_dir_t *dir);
