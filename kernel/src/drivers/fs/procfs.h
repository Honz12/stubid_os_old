#pragma once

#include <stddef.h>
#include <stdint.h>
#include "../../libs/types.h"

struct kstat;

int procfs_is_path(const char *path);

FILE *procfs_fopen(const char *path);
int procfs_list_dir(const char *path, FILE *out);

typedef struct procfs_dir procfs_dir_t;

procfs_dir_t *procfs_opendir(const char *path);
int procfs_readdir(procfs_dir_t *dir, char *name, size_t name_cap,
                   uint8_t *attr, uint32_t *size);
void procfs_readdir_unget(procfs_dir_t *dir, const char *name,
                          uint8_t attr, uint32_t size);
void procfs_closedir(procfs_dir_t *dir);

int procfs_stat_path(const char *path, struct kstat *st);
