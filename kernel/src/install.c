#include <memory.h>
#include "drivers/fs/fs.h"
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
	FILE *f = fs_fopen_flags(path, 1, 1);
	if (!f) {
		fprintf(stderr, "Failed to create '%s'.\n", path);
		return 1;
	}
	fprintf(stdout, "  %s (%u bytes)\n", path, (uint32_t)size);
	struct install_write_ctx w = { f };
	int rc = iso9660_read_data(iso, extent, size, install_write_cb, &w);
	fprintf(stdout, "  done %s rc=%d\n", path, rc);
	fs_fclose(f);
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
		if (fs_mkdir(path) != 0) {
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

static void store_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
	p[2] = (uint8_t)((v >> 16) & 0xFF);
	p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void make_part_dev(struct block_dev *out, struct block_dev *parent,
                          uint32_t lba, uint32_t sectors, uint8_t index, uint8_t type,
                          const char *id)
{
	*out = *parent;
	out->id = id;
	out->name[0] = 0;
	/* copy id into name as fallback */
	int i = 0;
	while (id[i] && i < (int)sizeof(out->name) - 1) { out->name[i] = id[i]; i++; }
	out->name[i] = 0;
	out->parent = parent;
	out->part_lba = lba;
	out->part_sectors = sectors;
	out->total_sectors = sectors;
	out->part_index = index;
	out->part_type = type;
	out->present = 1;
}

int install_os(FILE *stdout, FILE *stderr, struct block_dev *selected_disk, const char *volume_label) {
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
	if (total_sectors < 65536) {
		fputs(stderr, "Disk too small for two-partition install.\n");
		return 1;
	}

	/* Layout: p1 FAT32 boot (128MiB default), p2 ext2 rest.
	 * p1 must be large enough for a valid FAT32 volume (>=65525 clusters). */
	uint32_t p1_start = 2048;
	uint32_t p1_sectors = 128 * 1024 * 2; /* 128 MiB */
	if (p1_sectors > total_sectors / 4) p1_sectors = total_sectors / 4;
	uint32_t min_p1 = 64 * 1024 * 2; /* 64 MiB minimum for valid FAT32 */
	uint32_t min_p2 = 32 * 1024 * 2; /* 32 MiB */
	if (p1_sectors < min_p1) p1_sectors = min_p1;
	uint32_t p2_start = p1_start + p1_sectors;
	if (p2_start + min_p2 > total_sectors) {
		/* shrink p1 to fit, but keep FAT32-valid */
		if (total_sectors > p1_start + min_p1 + min_p2) {
			p1_sectors = total_sectors - p1_start - min_p2;
			p2_start = p1_start + p1_sectors;
		} else {
			fputs(stderr, "Disk too small for two-partition install (need >=128MiB).\n");
			return 1;
		}
	}
	uint32_t p2_sectors = total_sectors - p2_start;

	/* Write MBR with two partitions */
	uint8_t mbr[512];
	for (int i = 0; i < 512; i++) mbr[i] = 0;
	uint8_t *pe1 = mbr + 446;
	pe1[0] = 0x80; /* bootable */
	pe1[1] = 0xFF; pe1[2] = 0xFF; pe1[3] = 0xFE;
	pe1[4] = 0x0C; /* FAT32 LBA */
	pe1[5] = 0xFF; pe1[6] = 0xFF; pe1[7] = 0xFE;
	store_le32(pe1 + 8, p1_start);
	store_le32(pe1 + 12, p1_sectors);

	uint8_t *pe2 = mbr + 446 + 16;
	pe2[0] = 0x00;
	pe2[1] = 0xFF; pe2[2] = 0xFF; pe2[3] = 0xFE;
	pe2[4] = 0x83; /* Linux/ext2 */
	pe2[5] = 0xFF; pe2[6] = 0xFF; pe2[7] = 0xFE;
	store_le32(pe2 + 8, p2_start);
	store_le32(pe2 + 12, p2_sectors);

	mbr[510] = 0x55;
	mbr[511] = 0xAA;
	if (write_sector(disk, 0, mbr) != 0) {
		fputs(stderr, "Failed to write partition table.\n");
		return 1;
	}

	static char p1_id[16];
	static char p2_id[16];
	/* build ids like disk0p1 */
	{
		const char *base = disk->id ? disk->id : "disk0";
		int bi = 0; while (base[bi] && bi < 10) { p1_id[bi] = base[bi]; p2_id[bi] = base[bi]; bi++; }
		p1_id[bi] = 'p'; p1_id[bi+1] = '1'; p1_id[bi+2] = 0;
		p2_id[bi] = 'p'; p2_id[bi+1] = '2'; p2_id[bi+2] = 0;
	}

	static struct block_dev p1dev;
	static struct block_dev p2dev;
	make_part_dev(&p1dev, disk, p1_start, p1_sectors, 1, 0x0C, p1_id);
	make_part_dev(&p2dev, disk, p2_start, p2_sectors, 2, 0x83, p2_id);

	fprintf(stdout, "Formatting %s (FAT32, %u sectors) for boot...\n", p1_id, p1_sectors);
	int rc = fs_format(&p1dev, "fat32", p1_sectors, "STUBIBOOT");
	if (rc != 0) {
		fprintf(stderr, "FAT32 format failed (%d).\n", rc);
		return 1;
	}

	/* Copy boot payload to FAT32 boot partition */
	struct install_find_ctx boot = { "boot", 1, 0, 0, 0 };
	iso9660_read_dir(&iso_fs, payload_extent, payload_size, install_find_cb, &boot);
	if (boot.found && boot.is_dir) {
		(void)fs_mkdir("/boot");
		fprintf(stdout, "Installing %s/boot -> boot partition /boot\n", payload_name);
		if (install_copy_dir(&iso_fs, boot.extent, boot.size, "/boot", 0,
		                     stdout, stderr) != 0) {
			fputs(stderr, "Install failed (boot files).\n");
			return 1;
		}
	} else {
		struct install_find_ctx kern = { "kernel", 0, 0, 0, 0 };
		iso9660_read_dir(&iso_fs, payload_extent, payload_size, install_find_cb, &kern);
		if (kern.found && !kern.is_dir) {
			(void)fs_mkdir("/boot");
			if (install_copy_file(&iso_fs, kern.extent, kern.size, "/boot/kernel", stdout, stderr) != 0) {
				fputs(stderr, "Install failed (kernel).\n");
				return 1;
			}
		} else {
			fputs(stderr, "Warning: no boot payload found on ISO.\n");
		}
	}

	/* limine.conf and limine-bios.sys on boot partition */
	struct install_find_ctx lcfg = { "limine.conf", 0, 0, 0, 0 };
	iso9660_read_dir(&iso_fs, payload_extent, payload_size, install_find_cb, &lcfg);
	if (!lcfg.found || lcfg.is_dir) {
		struct install_find_ctx lcfg2 = { "limine.conf", 0, 0, 0, 0 };
		iso9660_read_dir(&iso_fs, iso_fs.root_extent, iso_fs.root_size, install_find_cb, &lcfg2);
		lcfg = lcfg2;
	}
	(void)fs_mkdir("/boot");
	(void)fs_mkdir("/boot/limine");
	(void)fs_mkdir("/limine");
	if (lcfg.found && !lcfg.is_dir) {
		install_copy_file(&iso_fs, lcfg.extent, lcfg.size, "/boot/limine/limine.conf", stdout, stderr);
		install_copy_file(&iso_fs, lcfg.extent, lcfg.size, "/limine/limine.conf", stdout, stderr);
		install_copy_file(&iso_fs, lcfg.extent, lcfg.size, "/limine.conf", stdout, stderr);
	} else {
		fputs(stderr, "Warning: no limine.conf payload found; installed system may not boot.\n");
	}

	struct install_find_ctx lbios = { "limine-bios.sys", 0, 0, 0, 0 };
	if (boot.found && boot.is_dir) {
		struct install_find_ctx bl = { "limine", 1, 0, 0, 0 };
		iso9660_read_dir(&iso_fs, boot.extent, boot.size, install_find_cb, &bl);
		if (bl.found && bl.is_dir) {
			iso9660_read_dir(&iso_fs, bl.extent, bl.size, install_find_cb, &lbios);
		}
	}
	if (!lbios.found || lbios.is_dir) {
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
		install_copy_file(&iso_fs, lbios.extent, lbios.size, "/boot/limine-bios.sys", stdout, stderr);
		install_copy_file(&iso_fs, lbios.extent, lbios.size, "/limine/limine-bios.sys", stdout, stderr);
		install_copy_file(&iso_fs, lbios.extent, lbios.size, "/limine-bios.sys", stdout, stderr);
	} else {
		fputs(stderr, "Warning: limine-bios.sys not found; installed system may fail BIOS boot.\n");
	}

	/* Format and populate ext2 data partition */
	fprintf(stdout, "Formatting %s (ext2, %u sectors) for data...\n", p2_id, p2_sectors);
	rc = fs_format(&p2dev, "ext2", p2_sectors, volume_label ? volume_label : "STUBIDOS");
	if (rc != 0) {
		fprintf(stderr, "ext2 format failed (%d).\n", rc);
		return 1;
	}

	fprintf(stdout, "Installing %s/preinstalled -> data partition /\n", payload_name);
	if (install_copy_dir(&iso_fs, pre.extent, pre.size, "", 0,
	                     stdout, stderr) != 0) {
		fputs(stderr, "Install failed.\n");
		return 1;
	}

	/* install limine BIOS stage1/2 to MBR */
	if (install_limine_bios(disk, stdout, stderr) != 0) {
		fputs(stderr, "Install failed (bootloader).\n");
		return 1;
	}

	/* leave data partition mounted */
	fs_mount(&p2dev);

	fputs(stdout, "Install complete (p1=FAT32 boot, p2=ext2 data).\n");
	return 0;
}
