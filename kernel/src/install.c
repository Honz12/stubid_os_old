#include <memory.h>
#include "drivers/fs/fat32.h"
#include "drivers/fs/iso9660.h"
#include "shell.h"
#include "libs/stdio.h"

#define COMMAND_FN_DEF(name) static int cmd_##name(int argc, char **argv, FILE *stdout, FILE *stderr)

/* ------------------------------------------------------------------ */
/* install: format the disk and copy /preinstalled from the ISO to it   */
/* ------------------------------------------------------------------ */

#define INSTALL_MAX_DEPTH 16

static int install_strieq(const char *a, const char *b) {
	while (*a && *b) {
		char ca = *a, cb = *b;
		if (ca >= 'a' && ca <= 'z') ca -= 'a' - 'A';
		if (cb >= 'a' && cb <= 'z') cb -= 'a' - 'A';
		if (ca != cb) return 0;
		a++;
		b++;
	}
	return *a == 0 && *b == 0;
}

struct install_find_ctx {
	const char *name;
	int is_dir;
	uint32_t extent;
	uint32_t size;
	int found;
};

static int install_find_cb(const char *name, size_t name_len, int is_dir,
                           uint32_t extent, uint32_t size, void *ctx) {
	struct install_find_ctx *f = (struct install_find_ctx *)ctx;
	(void)name_len;
	if (is_dir && install_strieq(name, f->name)) {
		f->found = 1;
		f->is_dir = is_dir;
		f->extent = extent;
		f->size = size;
		return 1;
	}
	return 0;
}

struct install_write_ctx {
	FILE *file;
};

static int install_write_cb(const void *data, size_t len, void *ctx) {
	struct install_write_ctx *w = (struct install_write_ctx *)ctx;
	return fwrite(data, 1, len, w->file) != len;
}

static int install_copy_file(iso9660_t *iso, uint32_t extent, uint32_t size,
                             const char *path, FILE *stdout, FILE *stderr) {
	FILE *f = fat32_fopen_flags(path, 1, 1);
	if (!f) {
		fprintf(stderr, "Failed to create '%s'.\n", path);
		return 1;
	}
	fprintf(stdout, "  %s (%u bytes)\n", path, (uint32_t)size);
	struct install_write_ctx w = { f };
	int rc = iso9660_read_data(iso, extent, size, install_write_cb, &w);
	fat32_fclose(f);
	if (rc != 0) fprintf(stderr, "Failed to read ISO data for '%s'.\n", path);
	return rc;
}

struct install_dir_ctx {
	iso9660_t *iso;
	const char *dst;
	int depth;
	FILE *stdout;
	FILE *stderr;
};

static int install_copy_dir_cb(const char *name, size_t name_len, int is_dir,
                               uint32_t extent, uint32_t size, void *ctx);

static int install_copy_dir(iso9660_t *iso, uint32_t extent, uint32_t size,
                            const char *dst, int depth,
                            FILE *stdout, FILE *stderr) {
	if (depth > INSTALL_MAX_DEPTH) {
		fputs(stderr, "Install error: directory nesting too deep.\n");
		return 1;
	}
	struct install_dir_ctx ctx = { iso, dst, depth + 1, stdout, stderr };
	return iso9660_read_dir(iso, extent, size, install_copy_dir_cb, &ctx);
}

static int install_copy_dir_cb(const char *name, size_t name_len, int is_dir,
                               uint32_t extent, uint32_t size, void *ctx) {
	struct install_dir_ctx *d = (struct install_dir_ctx *)ctx;
	if (name_len == 0 || name_len > ISO9660_MAX_NAME) return 1;
	for (size_t i = 0; i < name_len; i++) {
		if (name[i] == '/' || name[i] == '\\' || name[i] == '\0') {
			fprintf(d->stderr, "Install error: invalid filename '%s'.\n", name);
			return 1;
		}
	}

	char path[MAX_ARG_LEN * 8];
	size_t prefix_len = strlen(d->dst);
	if (prefix_len + 1 + name_len >= sizeof(path)) {
		fputs(d->stderr, "Install error: path too long.\n");
		return 1;
	}
	memcpy(path, d->dst, prefix_len);
	path[prefix_len] = '/';
	memcpy(path + prefix_len + 1, name, name_len);
	path[prefix_len + 1 + name_len] = '\0';

	if (is_dir) {
		if (fat32_mkdir(path) != 0) {
			fprintf(d->stderr, "Failed to create directory '%s'.\n", path);
			return 1;
		}
		fprintf(d->stdout, "  %s/\n", path);
		return install_copy_dir(d->iso, extent, size, path, d->depth,
		                        d->stdout, d->stderr);
	}
	return install_copy_file(d->iso, extent, size, path, d->stdout, d->stderr);
}

int install_os(FILE *stdout, FILE *stderr, struct block_dev *selected_disk) {
	struct block_dev *disk = selected_disk;
	if (!disk || !disk->present ||
	    (disk->type != BLOCK_DEV_ATA && disk->type != BLOCK_DEV_AHCI_ATA)) {
		disk = block_get_primary_ata();
	}
	if (!disk || !disk->present ||
	    (disk->type != BLOCK_DEV_ATA && disk->type != BLOCK_DEV_AHCI_ATA)) {
		fputs(stderr, "No writable ATA disk available for install.\n");
		return 1;
	}

	struct block_dev *iso_dev = block_get_disk("iso0");
	if (!iso_dev) iso_dev = block_get_disk("iso");
	if (!iso_dev) {
		for (int i = 0; i < MAX_DISK_DEVICES; i++) {
			struct block_dev *d = disk_devices[i];
			if (!d) continue;
			if (d->type == BLOCK_DEV_ATAPI || d->type == BLOCK_DEV_AHCI_ATAPI || d->type == BLOCK_DEV_ISO) {
				iso_dev = d;
				break;
			}
		}
	}
	if (iso_dev && !iso_dev->present) block_init_dev(iso_dev);
	iso9660_t iso_fs;
	if (!iso_dev || !iso_dev->present || iso9660_mount(&iso_fs, iso_dev) != 0) {
		fputs(stderr, "Failed to mount ISO device.\n");
		return 1;
	}

	struct install_find_ctx find = { "preinstalled", 0, 0, 0, 0 };
	iso9660_read_dir(&iso_fs, iso_fs.root_extent, iso_fs.root_size,
	                 install_find_cb, &find);
	if (!find.found) {
		fputs(stderr, "No /preinstalled directory found on the ISO.\n");
		return 1;
	}

	fprintf(stdout, "WARNING: install will erase all data on '%s'. Continue? [Y/n] ",
	        disk->name);
	int answer = getc();
	if (answer == '\n' || answer == '\r') {
		fputc(stdout, '\n');
	} else if (answer >= 0x20 && answer <= 0x7E) {
		fputc(stdout, (char)answer);
		fputc(stdout, '\n');
	}
	if (answer == 'n' || answer == 'N') {
		fputs(stdout, "Aborted.\n");
		return 0;
	}
	if (answer != 'y' && answer != 'Y' && answer != '\n' && answer != '\r') {
		fputs(stderr, "Invalid confirmation; aborting.\n");
		return 1;
	}

	uint32_t total_sectors = disk->total_sectors ? disk->total_sectors : 0x40000;
	fprintf(stdout, "Formatting '%s' (%u sectors)...\n", disk->name, total_sectors);
	int rc = fat32_format_disk(disk, total_sectors, "STUBIDOS");
	if (rc != 0) {
		fprintf(stderr, "Format failed (%d).\n", rc);
		return 1;
	}
	if (fat32_mount(disk) != 0) {
		fputs(stderr, "Failed to mount the formatted disk.\n");
		return 1;
	}

	fputs(stdout, "Installing /preinstalled -> /\n");
	if (install_copy_dir(&iso_fs, find.extent, find.size, "", 0,
	                     stdout, stderr) != 0) {
		fputs(stderr, "Install failed.\n");
		return 1;
	}
	fputs(stdout, "Install complete.\n");
	return 0;
}

