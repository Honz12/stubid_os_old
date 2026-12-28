#include "fs.h"
#include "fat32.h"
#include "ext2.h"
#include "procfs.h"
#include "../../hardware/block.h"
#include "../../hardware/kalloc.h"
#include "../../libs/string.h"
#include "../../libs/stdio.h"

struct fs_dir {
	fs_type_t type;
	void *backend;
};

static fs_type_t fs_active_type = FS_TYPE_NONE;

static void fs_set_disk_name(struct block_dev *dev)
{
	char label[32];
	if (fs_volume_label(dev, label, sizeof(label)) == 0 && label[0]) {
		size_t i = 0;
		while (label[i] && i + 1 < sizeof(dev->name)) {
			dev->name[i] = label[i];
			i++;
		}
		dev->name[i] = '\0';
	} else if (dev->id) {
		size_t i = 0;
		while (dev->id[i] && i + 1 < sizeof(dev->name)) {
			dev->name[i] = dev->id[i];
			i++;
		}
		dev->name[i] = '\0';
	}
}

int fs_mount(struct block_dev *dev)
{
	if (!dev || !dev->present) {
		fs_active_type = FS_TYPE_NONE;
		return 1;
	}
	if (fat32_mount(dev) == 0) {
		fs_active_type = FS_TYPE_FAT32;
		fs_set_disk_name(dev);
		return 0;
	}
	if (ext2_mount(dev) == 0) {
		fs_active_type = FS_TYPE_EXT2;
		fs_set_disk_name(dev);
		return 0;
	}
	fs_active_type = FS_TYPE_NONE;
	return 1;
}

const char *fs_type_name(void)
{
	switch (fs_active_type) {
		case FS_TYPE_FAT32: return "FAT32";
		case FS_TYPE_EXT2:  return "EXT2";
		default:            return "none";
	}
}

static fs_type_t fs_active(void)
{
	if (fs_active_type == FS_TYPE_NONE) {
		struct block_dev *disk = block_get_data_partition();
		if (disk) fs_mount(disk);
	}
	return fs_active_type;
}

int fs_volume_label(struct block_dev *dev, char *out, size_t cap)
{
	if (fs_active_type == FS_TYPE_FAT32 &&
	    fat32_volume_label(dev, out, cap) == 0) return 0;
	if (ext2_volume_label(dev, out, cap) == 0) return 0;
	if (fat32_volume_label(dev, out, cap) == 0) return 0;
	return 1;
}

int fs_format(struct block_dev *dev, const char *type,
              uint32_t total_sectors, const char *label)
{
	if (!dev || !dev->present) return 1;
	int is_ext2;
	if (!type || !type[0]) {
		is_ext2 = (fs_active_type == FS_TYPE_EXT2);
	} else if (strcmp(type, "ext2") == 0 || strcmp(type, "ext") == 0) {
		is_ext2 = 1;
	} else if (strcmp(type, "fat32") == 0 || strcmp(type, "fat") == 0) {
		is_ext2 = 0;
	} else {
		return 1;
	}
	int rc = is_ext2 ? ext2_format_disk(dev, total_sectors, label)
	                 : fat32_format_disk(dev, total_sectors, label);
	if (rc == 0) {
		fs_mount(dev);
	}
	return rc;
}

FILE *fs_fopen(const char *path)
{
	return fs_fopen_flags(path, 0, 0);
}

FILE *fs_fopen_flags(const char *path, int create, int truncate)
{
	if (procfs_is_path(path)) {
		if (create || truncate) return NULL;
		return procfs_fopen(path);
	}
	switch (fs_active()) {
		case FS_TYPE_FAT32: return fat32_fopen_flags(path, create, truncate);
		case FS_TYPE_EXT2:  return ext2_fopen_flags(path, create, truncate);
		default:            return NULL;
	}
}

void fs_fclose(FILE *stream)
{
	/* procfs/ext2/fat32 all close via FILE->reset; use generic fclose */
	if (fs_active_type == FS_TYPE_EXT2) ext2_fclose(stream);
	else if (fs_active_type == FS_TYPE_FAT32) fat32_fclose(stream);
	else if (stream) fclose(stream);
}

int fs_mkdir(const char *path)
{
	if (procfs_is_path(path)) return 1;
	switch (fs_active()) {
		case FS_TYPE_FAT32: return fat32_mkdir(path);
		case FS_TYPE_EXT2:  return ext2_mkdir(path);
		default:            return 1;
	}
}

int fs_remove(const char *path)
{
	if (procfs_is_path(path)) return 1;
	switch (fs_active()) {
		case FS_TYPE_FAT32: return fat32_remove(path);
		case FS_TYPE_EXT2:  return ext2_remove(path);
		default:            return 1;
	}
}

int fs_remove_dir(const char *path)
{
	if (procfs_is_path(path)) return 1;
	switch (fs_active()) {
		case FS_TYPE_FAT32: return fat32_remove_dir(path);
		case FS_TYPE_EXT2:  return ext2_remove_dir(path);
		default:            return 1;
	}
}

int fs_list_dir(const char *path, FILE *out)
{
	if (procfs_is_path(path)) return procfs_list_dir(path, out);
	switch (fs_active()) {
		case FS_TYPE_FAT32: return list_dir(path, out);
		case FS_TYPE_EXT2:  return ext2_list_dir(path, out);
		default:            return 1;
	}
}

fs_dir_t *fs_opendir(const char *path)
{
	if (procfs_is_path(path)) {
		procfs_dir_t *backend = procfs_opendir(path);
		if (!backend) return NULL;
		fs_dir_t *d = (fs_dir_t *)kalloc(sizeof(*d));
		if (!d) { procfs_closedir(backend); return NULL; }
		d->type = FS_TYPE_PROC;
		d->backend = backend;
		return d;
	}
	void *backend = NULL;
	switch (fs_active()) {
		case FS_TYPE_FAT32: backend = fat32_opendir(path); break;
		case FS_TYPE_EXT2:  backend = ext2_opendir(path); break;
		default:            return NULL;
	}
	if (!backend) return NULL;
	fs_dir_t *d = (fs_dir_t *)kalloc(sizeof(*d));
	if (!d) {
		if (fs_active_type == FS_TYPE_EXT2) ext2_closedir((ext2_dir_t *)backend);
		else fat32_closedir((fat32_dir_t *)backend);
		return NULL;
	}
	d->type = fs_active_type;
	d->backend = backend;
	return d;
}

int fs_readdir(fs_dir_t *d, char *name, size_t name_cap,
               uint8_t *attr, uint32_t *size)
{
	if (!d) return -1;
	if (d->type == FS_TYPE_EXT2)
		return ext2_readdir((ext2_dir_t *)d->backend, name, name_cap, attr, size);
	if (d->type == FS_TYPE_FAT32)
		return fat32_readdir((fat32_dir_t *)d->backend, name, name_cap, attr, size);
	if (d->type == FS_TYPE_PROC)
		return procfs_readdir((procfs_dir_t *)d->backend, name, name_cap, attr, size);
	return -1;
}

void fs_readdir_unget(fs_dir_t *d, const char *name,
                      uint8_t attr, uint32_t size)
{
	if (!d) return;
	if (d->type == FS_TYPE_EXT2)
		ext2_readdir_unget((ext2_dir_t *)d->backend, name, attr, size);
	else if (d->type == FS_TYPE_FAT32)
		fat32_readdir_unget((fat32_dir_t *)d->backend, name, attr, size);
	else if (d->type == FS_TYPE_PROC)
		procfs_readdir_unget((procfs_dir_t *)d->backend, name, attr, size);
}

void fs_closedir(fs_dir_t *d)
{
	if (!d) return;
	if (d->type == FS_TYPE_EXT2) ext2_closedir((ext2_dir_t *)d->backend);
	else if (d->type == FS_TYPE_FAT32) fat32_closedir((fat32_dir_t *)d->backend);
	else if (d->type == FS_TYPE_PROC) procfs_closedir((procfs_dir_t *)d->backend);
	kfree(d);
}
