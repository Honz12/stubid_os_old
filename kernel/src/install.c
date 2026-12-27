#include <memory.h>
#include "drivers/fs/fat32.h"
#include "drivers/fs/iso9660.h"
#include "shell.h"
#include "libs/stdio.h"
#include <stdint.h>

/* Limine BIOS bootloader image (stage1+stage2). */
#include "../../limine-binary/limine-bios-hdd.h"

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
	if (install_strieq(name, f->name) && (f->is_dir == is_dir || f->is_dir == -1)) {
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
	return fwrite(data, len, 1, w->file) != 1;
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
	fprintf(stdout, "  done %s rc=%d\n", path, rc);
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

static void store_le64(uint8_t *p, uint64_t v) {
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
	p[2] = (uint8_t)((v >> 16) & 0xFF);
	p[3] = (uint8_t)((v >> 24) & 0xFF);
	p[4] = (uint8_t)((v >> 32) & 0xFF);
	p[5] = (uint8_t)((v >> 40) & 0xFF);
	p[6] = (uint8_t)((v >> 48) & 0xFF);
	p[7] = (uint8_t)((v >> 56) & 0xFF);
}

static int install_limine_bios(struct block_dev *disk, FILE *stdout, FILE *stderr)
{
	const uint8_t *img = binary_limine_hdd_bin_data;
	size_t img_size = sizeof(binary_limine_hdd_bin_data);
	if (img_size < 512) {
		fputs(stderr, "limine: embedded bootloader image is too small.\n");
		return 1;
	}

	uint8_t orig_mbr[70];
	uint8_t timestamp[6];
	uint8_t sector[512];

	if (read_sector(disk, 0, sector) != 0) {
		fputs(stderr, "limine: failed to read MBR.\n");
		return 1;
	}
	/* Save timestamp (offset 218, 6 bytes) and partition table (440, 70 bytes). */
	for (int i = 0; i < 6; i++) timestamp[i] = sector[218 + i];
	for (int i = 0; i < 70; i++) orig_mbr[i] = sector[440 + i];

	/* Stage2 location: byte offset 4096 (sector 8), within MBR->partition gap. */
	uint64_t stage2_loc = 4096;
	uint64_t stage2_sectors = (img_size - 512 + 511) / 512;
	uint64_t stage2_end = stage2_loc + stage2_sectors * 512;
	/* Ensure we don't overlap partition start (assume partition at >= 1MiB). */
	if (stage2_end > 1024 * 1024) {
		fputs(stderr, "limine: stage2 too large for boot gap.\n");
		return 1;
	}

	fprintf(stdout, "Installing Limine BIOS bootloader (stage2 @ 0x%lx)...\n",
	        (unsigned long)stage2_loc);

	/* Write stage1 (MBR boot sector). */
	uint8_t bootsect[512];
	for (int i = 0; i < 512; i++) bootsect[i] = img[i];
	/* Patch stage2 location at offset 0x1a4 (little-endian uint64). */
	store_le64(bootsect + 0x1a4, stage2_loc);
	/* Preserve original timestamp and partition table. */
	for (int i = 0; i < 6; i++) bootsect[218 + i] = timestamp[i];
	for (int i = 0; i < 70; i++) bootsect[440 + i] = orig_mbr[i];
	if (write_sector(disk, 0, bootsect) != 0) {
		fputs(stderr, "limine: failed to write MBR.\n");
		return 1;
	}

	/* Write stage2. */
	uint8_t buf[512];
	size_t off = 512;
	uint64_t lba = stage2_loc / 512;
	while (off < img_size) {
		size_t chunk = img_size - off;
		if (chunk > 512) chunk = 512;
		for (size_t i = 0; i < 512; i++) buf[i] = (i < chunk) ? img[off + i] : 0;
		if (write_sector(disk, lba, buf) != 0) {
			fprintf(stderr, "limine: failed to write stage2 at LBA %lu.\n", (unsigned long)lba);
			return 1;
		}
		off += chunk;
		lba++;
	}

	/* Restore original partition table/timestamp on MBR (already in bootsect, but be safe). */
	(void)read_sector(disk, 0, sector);
	for (int i = 0; i < 6; i++) sector[218 + i] = timestamp[i];
	for (int i = 0; i < 70; i++) sector[440 + i] = orig_mbr[i];
	if (write_sector(disk, 0, sector) != 0) {
		fputs(stderr, "limine: failed to restore MBR metadata.\n");
		return 1;
	}

	fputs(stdout, "Limine BIOS bootloader installed.\n");
	return 0;
}

int install_os(FILE *stdout, FILE *stderr, struct block_dev *selected_disk, const char *fat_label) {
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

	/* Locate payload on the installer ISO (preferred layout: /payload/...).
	 * Fallbacks keep compatibility with the old layout. */
	struct install_find_ctx payload = { "payload", 1, 0, 0, 0 };
	iso9660_read_dir(&iso_fs, iso_fs.root_extent, iso_fs.root_size,
	                 install_find_cb, &payload);

	uint32_t payload_extent = iso_fs.root_extent;
	uint32_t payload_size = iso_fs.root_size;
	const char *payload_name = "/";

	struct install_find_ctx pre = { "preinstalled", 1, 0, 0, 0 };
	if (payload.found) {
		payload_extent = payload.extent;
		payload_size = payload.size;
		payload_name = "/payload";
		iso9660_read_dir(&iso_fs, payload.extent, payload.size,
		                 install_find_cb, &pre);
	} else {
		iso9660_read_dir(&iso_fs, iso_fs.root_extent, iso_fs.root_size,
		                 install_find_cb, &pre);
	}
	if (!pre.found) {
		fprintf(stderr, "No %s/preinstalled directory found on the ISO.\n", payload_name);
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
	int rc = fat32_format_disk(disk, total_sectors, fat_label);
	if (rc != 0) {
		fprintf(stderr, "Format failed (%d).\n", rc);
		return 1;
	}
	if (fat32_mount(disk) != 0) {
		fputs(stderr, "Failed to mount the formatted disk.\n");
		return 1;
	}

	fprintf(stdout, "Installing %s/preinstalled -> /\n", payload_name);
	if (install_copy_dir(&iso_fs, pre.extent, pre.size, "", 0,
	                     stdout, stderr) != 0) {
		fputs(stderr, "Install failed.\n");
		return 1;
	}

	/* Install OS kernel payload (not the installer binary). */
	struct install_find_ctx boot = { "boot", 1, 0, 0, 0 };
	iso9660_read_dir(&iso_fs, payload_extent, payload_size, install_find_cb, &boot);
	if (boot.found && boot.is_dir) {
		if (fat32_mkdir("/boot") != 0) {
			fprintf(stderr, "Failed to create '/boot'.\n");
			return 1;
		}
		fprintf(stdout, "Installing %s/boot -> /boot\n", payload_name);
		if (install_copy_dir(&iso_fs, boot.extent, boot.size, "/boot", 0,
		                     stdout, stderr) != 0) {
			fputs(stderr, "Install failed (boot files).\n");
			return 1;
		}
	} else {
		/* Backward-compatible fallback: copy a single kernel file. */
		struct install_find_ctx kern = { "kernel", 0, 0, 0, 0 };
		iso9660_read_dir(&iso_fs, payload_extent, payload_size, install_find_cb, &kern);
		if (kern.found && !kern.is_dir) {
			(void)fat32_mkdir("/boot");
			if (install_copy_file(&iso_fs, kern.extent, kern.size, "/boot/kernel", stdout, stderr) != 0) {
				fputs(stderr, "Install failed (kernel).\n");
				return 1;
			}
		} else {
			fputs(stderr, "Warning: no boot payload found on ISO.\n");
		}
	}

	/* Install disk-mode limine.conf (points to /boot/kernel). */
	struct install_find_ctx lcfg = { "limine.conf", 0, 0, 0, 0 };
	iso9660_read_dir(&iso_fs, payload_extent, payload_size, install_find_cb, &lcfg);
	if (!lcfg.found || lcfg.is_dir) {
		/* Fallback: ISO root limine.conf */
		struct install_find_ctx lcfg2 = { "limine.conf", 0, 0, 0, 0 };
		iso9660_read_dir(&iso_fs, iso_fs.root_extent, iso_fs.root_size, install_find_cb, &lcfg2);
		lcfg = lcfg2;
	}
	(void)fat32_mkdir("/boot");
	(void)fat32_mkdir("/boot/limine");
	if (lcfg.found && !lcfg.is_dir) {
		install_copy_file(&iso_fs, lcfg.extent, lcfg.size, "/boot/limine/limine.conf", stdout, stderr);
		install_copy_file(&iso_fs, lcfg.extent, lcfg.size, "/limine.conf", stdout, stderr);
	} else {
		fputs(stderr, "Warning: no limine.conf payload found; installed system may not boot.\n");
	}

	/* Install limine-bios.sys (required for BIOS boot stage 3). */
	struct install_find_ctx lbios = { "limine-bios.sys", 0, 0, 0, 0 };
	/* Prefer payload/boot/limine/limine-bios.sys */
	if (boot.found && boot.is_dir) {
		struct install_find_ctx bl = { "limine", 1, 0, 0, 0 };
		iso9660_read_dir(&iso_fs, boot.extent, boot.size, install_find_cb, &bl);
		if (bl.found && bl.is_dir) {
			iso9660_read_dir(&iso_fs, bl.extent, bl.size, install_find_cb, &lbios);
		}
	}
	if (!lbios.found || lbios.is_dir) {
		/* Fallback: ISO root /boot/limine (installer boot files) */
		struct install_find_ctx iboot = { "boot", 1, 0, 0, 0 };
		iso9660_read_dir(&iso_fs, iso_fs.root_extent, iso_fs.root_size, install_find_cb, &iboot);
		if (iboot.found && iboot.is_dir) {
			struct install_find_ctx il = { "limine", 1, 0, 0, 0 };
			iso9660_read_dir(&iso_fs, iboot.extent, iboot.size, install_find_cb, &il);
			if (il.found && il.is_dir) {
				iso9660_read_dir(&iso_fs, il.extent, il.size, install_find_cb, &lbios);
			}
		}
	}
	if (lbios.found && !lbios.is_dir) {
		install_copy_file(&iso_fs, lbios.extent, lbios.size, "/boot/limine/limine-bios.sys", stdout, stderr);
	} else {
		fputs(stderr, "Warning: limine-bios.sys not found; installed system may fail BIOS boot.\n");
	}

	if (install_limine_bios(disk, stdout, stderr) != 0) {
		fputs(stderr, "Install failed (bootloader).\n");
		return 1;
	}

	fputs(stdout, "Install complete.\n");
	return 0;
}

