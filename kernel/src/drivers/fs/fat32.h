#pragma once

#include <stdint.h>
#include <stddef.h>
#include "../../libs/types.h"
#include "../../hardware/block.h"

// Format a 512-byte-sector block device as FAT32.
// Returns 0 on success, negative on failure (propagating write_sector errors).
int fat32_format_disk(struct block_dev *dev, uint32_t total_sectors, const char *label);

// Mount a FAT32 volume for fat32_fopen(). Defaults to block_get_disk("disk")
// if no volume has been mounted explicitly.
int fat32_mount(struct block_dev *dev);

// Open a file on the mounted FAT32 volume for reading. Returns NULL on error.
// Close with fat32_fclose(). Compatible with fgetc() / readln()-style reads.
FILE *fat32_fopen(const char *path);
FILE *fat32_fopen_flags(const char *path, int create, int truncate);
void fat32_fclose(FILE *stream);

// Create a directory on the mounted volume (idempotent). Returns 0 on success.
int fat32_mkdir(const char *path);

// Remove a regular file from the mounted volume. Returns 0 on success.
// Fails for missing paths, directories, and volume-label entries.
int fat32_remove(const char *path);

// Remove a directory and all files/subdirectories inside it. Returns 0 on success.
// Fails for missing paths, non-directories, and the root directory.
int fat32_remove_dir(const char *path);

// If dev has a FAT32 volume with a non-empty label, copy the label (NUL
// terminated, trailing spaces trimmed) into out. Returns 0 on success,
// 1 if there is no readable label.
int fat32_volume_label(struct block_dev *dev, char *out, size_t cap);

// List entries of a directory ("/" for root). Prints to out, or to the
// bound stdio stream when out is NULL. Returns 0 on success, 1 on failure.
int list_dir(const char *path, FILE *out);

typedef struct fat32_dir fat32_dir_t;

fat32_dir_t *fat32_opendir(const char *path);
// Returns 1 on entry, 0 on end, -1 on error.
int fat32_readdir(fat32_dir_t *dir, char *name, size_t name_cap, uint8_t *attr, uint32_t *size);
void fat32_readdir_unget(fat32_dir_t *dir, const char *name, uint8_t attr, uint32_t size);
void fat32_closedir(fat32_dir_t *dir);
