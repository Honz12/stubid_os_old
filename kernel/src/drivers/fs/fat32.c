#include "fat32.h"
#include "../../hardware/kalloc.h"
#include "../../libs/stdio.h"
#include "../../libs/string.h"

#define FAT32_BPS              512u
#define FAT32_ENTRIES_PER_SEC  (FAT32_BPS / 4u)
#define FAT32_LFN_SLOTS        20
#define FAT32_MAX_PATH_DEPTH   32
#define FAT32_MAX_COMP_LEN     256

#define ATTR_READ_ONLY   0x01
#define ATTR_HIDDEN      0x02
#define ATTR_SYSTEM      0x04
#define ATTR_VOLUME_ID   0x08
#define ATTR_DIRECTORY   0x10
#define ATTR_LONG_NAME   0x0F

#define FAT_CLUSTER_FREE     0x00000000u
#define FAT_CLUSTER_BAD      0x0FFFFFF7u
#define FAT_CLUSTER_EOC_MIN  0x0FFFFFF8u
#define FAT_CLUSTER_MASK     0x0FFFFFFFu
#define FAT_CLUSTER_EOC      0x0FFFFFFFu

typedef struct __attribute__((packed)) {
	uint8_t  jmp_boot[3];
	uint8_t  oem_name[8];
	uint16_t bytes_per_sector;
	uint8_t  sectors_per_cluster;
	uint16_t reserved_sector_count;
	uint8_t  num_fats;
	uint16_t root_entry_count;     // 0 on FAT32
	uint16_t total_sectors_16;     // 0 on FAT32
	uint8_t  media_type;
	uint16_t sectors_per_fat_16;   // 0 on FAT32
	uint16_t sectors_per_track;
	uint16_t num_heads;
	uint32_t hidden_sectors;
	uint32_t total_sectors_32;

	// FAT32 extended BPB fields (offset 0x24)
	uint32_t sectors_per_fat_32;
	uint16_t ext_flags;
	uint16_t fs_version;
	uint32_t root_cluster;
	uint16_t fs_info_sector;
	uint16_t backup_boot_sector;
	uint8_t  reserved[12];
	uint8_t  drive_number;
	uint8_t  reserved1;
	uint8_t  boot_signature_ext;   // 0x28 or 0x29
	uint32_t volume_id;
	uint8_t  volume_label[11];
	uint8_t  fs_type[8];           // "FAT32   "
	uint8_t  boot_code[420];
	uint16_t boot_signature;       // 0xAA55
} fat32_bpb_t;

typedef struct __attribute__((packed)) {
	uint8_t  name[11];
	uint8_t  attr;
	uint8_t  nt_res;
	uint8_t  crt_time_tenth;
	uint16_t crt_time;
	uint16_t crt_date;
	uint16_t lst_acc_date;
	uint16_t fst_clus_hi;
	uint16_t wrt_time;
	uint16_t wrt_date;
	uint16_t fst_clus_lo;
	uint32_t file_size;
} fat32_dir_entry_t;

_Static_assert(sizeof(fat32_bpb_t) == 512, "fat32_bpb_t must be 512 bytes");
_Static_assert(sizeof(fat32_dir_entry_t) == 32, "fat32_dir_entry_t must be 32 bytes");

typedef struct {
	struct block_dev *dev;
	uint32_t part_lba; /* partition/VBR base LBA on the device */
	uint16_t bps;
	uint8_t  spc;
	uint16_t reserved;
	uint8_t  num_fats;
	uint32_t spf;
	uint16_t fsinfo_sec;
	uint16_t backup_boot_sec;
	uint32_t root_cluster;
	uint32_t first_data_sector; /* relative to partition start */
	uint32_t total_clusters;
	uint8_t *fat_buf;
	uint32_t fat_cache_sec;
	int fat_cache_valid;
} fat32_volume_t;

typedef struct {
	fat32_volume_t *vol;
	uint32_t first_cluster;
	uint32_t current_cluster;
	uint32_t cluster_bytes;
	uint32_t cluster_offset;
	uint64_t file_offset;
	uint64_t file_size;
	uint8_t *cluster_buf;
	int dirty;
	uint64_t dir_lba;
	uint16_t dir_off;
} fat32_file_t;

static fat32_volume_t fat32_vol;

static void *fat32_memset(void *dst, int val, uint64_t len)
{
	uint8_t *p = (uint8_t *)dst;
	for (uint64_t i = 0; i < len; i++) {
		p[i] = (uint8_t)val;
	}
	return dst;
}

static void *fat32_memcpy(void *dst, const void *src, uint64_t len)
{
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	for (uint64_t i = 0; i < len; i++) {
		d[i] = s[i];
	}
	return dst;
}

static int fat32_memcmp(const void *a, const void *b, uint64_t len)
{
	const uint8_t *x = (const uint8_t *)a;
	const uint8_t *y = (const uint8_t *)b;
	for (uint64_t i = 0; i < len; i++) {
		if (x[i] != y[i]) return (int)x[i] - (int)y[i];
	}
	return 0;
}

static uint16_t fat32_read_le16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t fat32_read_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void fat32_write_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void fat32_write_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
	p[2] = (uint8_t)((v >> 16) & 0xFF);
	p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static int fat32_casecmp(const char *a, const char *b, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		char ca = a[i], cb = b[i];
		if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
		if (ca != cb) return 1;
	}
	return 0;
}

static uint8_t fat32_short_name_checksum(const uint8_t name[11])
{
	uint8_t sum = 0;
	for (int i = 0; i < 11; i++) {
		sum = (uint8_t)(((sum & 1u) ? 0x80u : 0u) + (sum >> 1) + name[i]);
	}
	return sum;
}

static void fat32_short_to_long_name(const fat32_dir_entry_t *e, char *out, size_t cap)
{
	size_t pos = 0;
	for (int i = 0; i < 8 && pos + 1 < cap; i++) {
		uint8_t c = e->name[i];
		if (c == ' ') break;
		if (c == 0x05) c = 0xE5;
		if ((e->nt_res & 0x08) && c >= 'A' && c <= 'Z') c = (uint8_t)(c - 'A' + 'a');
		out[pos++] = (char)c;
	}
	for (int i = 8; i < 11; i++) {
		if (e->name[i] != ' ') {
			if (pos < cap) out[pos++] = '.';
			for (; i < 11 && pos + 1 < cap; i++) {
				uint8_t c = e->name[i];
				if (c == ' ') break;
				if ((e->nt_res & 0x10) && c >= 'A' && c <= 'Z') c = (uint8_t)(c - 'A' + 'a');
				out[pos++] = (char)c;
			}
			break;
		}
	}
	out[pos] = '\0';
}

static uint8_t fat32_pick_spc(uint32_t total_sectors)
{
	if (total_sectors <= 131072U) {
		return 1;	/* <= 64 MiB */
	}
	if (total_sectors <= 262144U) {
		return 2;	/* <= 128 MiB */
	}
	if (total_sectors <= 16777216U) {
		return 8;	/* <= 8 GiB -> 4 KiB clusters */
	}
	return 64;		/* > 8 GiB -> 32 KiB clusters */
}

static uint32_t fat32_calc_spf(uint32_t total_sectors, uint16_t reserved,
			       uint8_t num_fats, uint8_t spc)
{
	/*
	 * Solve: spf * 128 >= (total - reserved - num_fats * spf) / spc + 2
	 *   =>  spf >= (total - reserved + 2 * spc) / (128 * spc + num_fats)
	 */
	uint32_t denom = (uint32_t)FAT32_ENTRIES_PER_SEC * spc + num_fats;
	uint32_t numerator = total_sectors - reserved + 2U * spc;
	uint32_t spf = (numerator + denom - 1U) / denom;
	return spf == 0 ? 1U : spf;
}

static int fat32_zero_range(struct block_dev *dev, uint64_t start_lba, uint64_t count)
{
	uint8_t zero[FAT32_BPS];
	fat32_memset(zero, 0, sizeof(zero));

	for (uint64_t i = 0; i < count; i++) {
		int rc = write_sector(dev, start_lba + i, zero);
		if (rc != 0) {
			return rc;
		}
	}
	return 0;
}

static int fat32_label_present(const uint8_t label[11])
{
	for (int i = 0; i < 11; i++) {
		if (label[i] != ' ') return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Formatting                                                          */
/* ------------------------------------------------------------------ */

int fat32_format_disk(struct block_dev *dev, uint32_t total_sectors, const char *label)
{
	if (!dev || !dev->present || total_sectors < 256U) {
		return -1;
	}
	if (dev->sector_size != 0 && dev->sector_size != FAT32_BPS) {
		return -1;
	}
	if (total_sectors >= (1ULL << 28)) {
		/* ata_write_sector() is LBA28-only. */
		return -1;
	}

	/* If formatting a partition device, format as raw volume (no MBR).
	 * Otherwise create MBR + one FAT32 LBA partition starting at 2048 (1MiB). */
	const int raw = (dev->parent != NULL);
	const uint32_t part_lba = raw ? 0U : ((total_sectors > 4096U) ? 2048U : 0U);
	const uint32_t part_sectors = (part_lba < total_sectors) ? (total_sectors - part_lba) : 0U;
	if (part_sectors < 256U) return -1;

	const uint16_t bps = FAT32_BPS;
	const uint8_t spc = fat32_pick_spc(part_sectors);
	const uint16_t reserved = 32;
	const uint8_t num_fats = 2;
	const uint16_t fsinfo_sec = 1;
	const uint16_t backup_sec = 6;
	const uint32_t root_cluster = 2;
	const uint32_t spf = fat32_calc_spf(part_sectors, reserved, num_fats, spc);

	uint32_t first_data_sector = (uint32_t)reserved + ((uint32_t)num_fats * spf);
	if (part_sectors <= first_data_sector + spc) {
		return -2;
	}

	uint32_t data_sectors = part_sectors - first_data_sector;
	uint32_t total_clusters = data_sectors / spc;
	uint32_t free_clusters = total_clusters > 1U ? (total_clusters - 1U) : 0U;

	/* 0. MBR (sector 0) when partitioned (whole-disk only) */
	if (!raw && part_lba != 0) {
		uint8_t mbr[FAT32_BPS];
		fat32_memset(mbr, 0, sizeof(mbr));
		/* partition entry 0: type 0x0C (FAT32 LBA), active */
		uint8_t *pe = mbr + 446;
		pe[0] = 0x80; /* bootable/active */
		pe[1] = 0xFF; pe[2] = 0xFF; pe[3] = 0xFE; /* CHS start (dummy) */
		pe[4] = 0x0C; /* FAT32 LBA */
		pe[5] = 0xFF; pe[6] = 0xFF; pe[7] = 0xFE; /* CHS end (dummy) */
		fat32_write_le32(pe + 8, part_lba);
		fat32_write_le32(pe + 12, part_sectors);
		fat32_write_le16(mbr + 510, 0xAA55);
		int rc = write_sector(dev, 0, mbr);
		if (rc != 0) return rc;
		/* zero gap up to partition (limited) */
		for (uint32_t g = 1; g < part_lba && g < 64; g++) {
			uint8_t zero[FAT32_BPS]; fat32_memset(zero, 0, sizeof(zero));
			rc = write_sector(dev, g, zero);
			if (rc != 0) return rc;
		}
	}

	/* 1. Build BPB / Boot Sector (VBR) */
	fat32_bpb_t bpb;
	fat32_memset(&bpb, 0, sizeof(bpb));
	bpb.jmp_boot[0] = 0xEB;
	bpb.jmp_boot[1] = 0x58;
	bpb.jmp_boot[2] = 0x90;
	fat32_memcpy(bpb.oem_name, "STUBID32", 8);
	bpb.bytes_per_sector = bps;
	bpb.sectors_per_cluster = spc;
	bpb.reserved_sector_count = reserved;
	bpb.num_fats = num_fats;
	bpb.root_entry_count = 0;
	bpb.total_sectors_16 = 0;
	bpb.media_type = 0xF8;
	bpb.sectors_per_fat_16 = 0;
	bpb.sectors_per_track = 63;
	bpb.num_heads = 255;
	bpb.hidden_sectors = part_lba;
	bpb.total_sectors_32 = part_sectors;

	bpb.sectors_per_fat_32 = spf;
	bpb.ext_flags = 0;
	bpb.fs_version = 0;
	bpb.root_cluster = root_cluster;
	bpb.fs_info_sector = fsinfo_sec;
	bpb.backup_boot_sector = backup_sec;
	bpb.drive_number = 0x80;
	bpb.boot_signature_ext = 0x29;
	bpb.volume_id = 0x20261224U;

	fat32_memset(bpb.volume_label, ' ', 11);
	if (label) {
		uint32_t i = 0;
		while (i < 11U && label[i] != '\0') {
			uint8_t c = (uint8_t)label[i];
			if (c >= 'a' && c <= 'z') c = (uint8_t)(c - 'a' + 'A');
			bpb.volume_label[i] = c;
			i++;
		}
	} else {
		fat32_memcpy(bpb.volume_label, "NO NAME    ", 11);
	}
	fat32_memcpy(bpb.fs_type, "FAT32   ", 8);
	bpb.boot_signature = 0xAA55;

	int rc = write_sector(dev, (uint64_t)part_lba + 0, &bpb);
	if (rc != 0) {
		return rc;
	}

	/* 2. Build FSInfo sector */
	uint8_t fsinfo[FAT32_BPS];
	fat32_memset(fsinfo, 0, sizeof(fsinfo));
	fat32_write_le32(fsinfo + 0x000, 0x41615252U);
	fat32_write_le32(fsinfo + 0x1E4, 0x61417272U);
	fat32_write_le32(fsinfo + 0x1E8, free_clusters);
	fat32_write_le32(fsinfo + 0x1EC, 3U); /* next free cluster hint */
	fat32_write_le32(fsinfo + 0x1FC, 0xAA550000U);

	rc = write_sector(dev, (uint64_t)part_lba + fsinfo_sec, fsinfo);
	if (rc != 0) {
		return rc;
	}

	/* Zero remaining reserved sectors, then write backup boot + FSInfo. */
	if (reserved > 2U) {
		rc = fat32_zero_range(dev, (uint64_t)part_lba + 2U, (uint64_t)(reserved - 2U));
		if (rc != 0) {
			return rc;
		}
	}
	if (backup_sec < reserved) {
		rc = write_sector(dev, (uint64_t)part_lba + backup_sec, &bpb);
		if (rc != 0) return rc;
		if ((uint32_t)backup_sec + fsinfo_sec < reserved) {
			rc = write_sector(dev, (uint64_t)part_lba + (uint32_t)backup_sec + fsinfo_sec, fsinfo);
			if (rc != 0) return rc;
		}
	}

	/* 3. Initialize both FATs (cluster 0, 1, and root_cluster = 2) */
	uint32_t fat_first_sector[FAT32_ENTRIES_PER_SEC];
	fat32_memset(fat_first_sector, 0, sizeof(fat_first_sector));
	fat_first_sector[0] = 0x0FFFFFF8U;
	fat_first_sector[1] = 0x0FFFFFFFU;
	fat_first_sector[root_cluster] = FAT_CLUSTER_EOC;

	for (uint8_t f = 0; f < num_fats; f++) {
		uint64_t fat_start = (uint64_t)reserved + ((uint64_t)f * spf);
		rc = write_sector(dev, (uint64_t)part_lba + fat_start, fat_first_sector);
		if (rc != 0) {
			return rc;
		}
		if (spf > 1U) {
			rc = fat32_zero_range(dev, (uint64_t)part_lba + fat_start + 1U, (uint64_t)(spf - 1U));
			if (rc != 0) {
				return rc;
			}
		}
	}

	/* 4. Zero root directory cluster and add volume label entry if provided. */
	rc = fat32_zero_range(dev, (uint64_t)part_lba + first_data_sector, spc);
	if (rc != 0) {
		return rc;
	}
	if (label && fat32_label_present(bpb.volume_label)) {
		uint8_t dir_sec[FAT32_BPS];
		fat32_memset(dir_sec, 0, sizeof(dir_sec));
		fat32_dir_entry_t *label_entry = (fat32_dir_entry_t *)dir_sec;
		fat32_memcpy(label_entry->name, bpb.volume_label, 11);
		label_entry->attr = ATTR_VOLUME_ID;
		rc = write_sector(dev, (uint64_t)part_lba + first_data_sector, dir_sec);
		if (rc != 0) {
			return rc;
		}
	}

	fat32_vol.dev = NULL; /* force re-mount after formatting */
	return 0;
}

/* ------------------------------------------------------------------ */
/* Volume mount and FAT chain helpers                                  */
/* ------------------------------------------------------------------ */

static uint32_t fat32_detect_part_lba(struct block_dev *dev)
{
	uint8_t sec[FAT32_BPS];
	if (read_sector(dev, 0, sec) != 0) return 0;
	if (fat32_read_le16(sec + 0x1FE) != 0xAA55) return 0;
	/* Superfloppy FAT32 VBR? */
	if (sec[66] == 0x28 || sec[66] == 0x29) {
		/* has BPB-like fields; assume VBR at 0 */
		/* but also could be MBR that happens to match; check partition table */
	}
	/* Check MBR partition table for FAT32 type */
	for (int i = 0; i < 4; i++) {
		uint32_t off = 446u + (uint32_t)i * 16u;
		uint8_t type = sec[off + 4];
		uint32_t lba = fat32_read_le32(sec + off + 8);
		if ((type == 0x0B || type == 0x0C) && lba != 0) return lba;
	}
	return 0;
}

int fat32_volume_label(struct block_dev *dev, char *out, size_t cap)
{
	if (!dev || !dev->present || !out || cap == 0) return 1;

	uint8_t sec[FAT32_BPS];
	uint32_t lba = 0;
	if (fat32_vol.dev == dev && fat32_vol.fat_buf) lba = fat32_vol.part_lba;
	else lba = fat32_detect_part_lba(dev);
	if (read_sector(dev, lba, sec) != 0) return 1;

	// FAT32 volume label lives at offset 71 in the boot sector, 11 bytes.
	const uint8_t *label = sec + 71;
	size_t len = 11;
	while (len > 0 && label[len - 1] == ' ') len--;
	if (len == 0 || len >= cap) return 1;
	// "NO NAME" is the default; treat as no label.
	int is_no_name = (len == 7 &&
		label[0]=='N' && label[1]=='O' && label[2]==' ' &&
		label[3]=='N' && label[4]=='A' && label[5]=='M' && label[6]=='E');
	if (is_no_name) return 1;
	for (size_t i = 0; i < len; i++) out[i] = (char)label[i];
	out[len] = '\0';
	return 0;
}

static int fat32_parse_bpb(const uint8_t *sec, fat32_volume_t *out)
{
	const fat32_bpb_t *bpb = (const fat32_bpb_t *)sec;
	if (bpb->bytes_per_sector != FAT32_BPS) return 1;
	if (bpb->sectors_per_cluster == 0 || bpb->sectors_per_cluster > 128) return 1;
	if ((bpb->sectors_per_cluster & (bpb->sectors_per_cluster - 1)) != 0) return 1;
	if (bpb->reserved_sector_count < 2 || bpb->num_fats < 1 || bpb->num_fats > 2) return 1;
	if (bpb->root_entry_count != 0 || bpb->sectors_per_fat_16 != 0) return 1;
	if (bpb->sectors_per_fat_32 == 0 || bpb->root_cluster < 2) return 1;

	uint32_t total_sectors = bpb->total_sectors_32;
	if (total_sectors < 256) return 1;
	uint32_t first_data = (uint32_t)bpb->reserved_sector_count +
	                      (uint32_t)bpb->num_fats * bpb->sectors_per_fat_32;
	if (total_sectors <= first_data) return 1;
	uint32_t total_clusters = (total_sectors - first_data) / bpb->sectors_per_cluster;
	if (total_clusters < 1 || bpb->root_cluster >= total_clusters + 2) return 1;
	if (bpb->sectors_per_fat_32 * FAT32_ENTRIES_PER_SEC < total_clusters + 2) return 1;

	out->bps = bpb->bytes_per_sector;
	out->spc = bpb->sectors_per_cluster;
	out->reserved = bpb->reserved_sector_count;
	out->num_fats = bpb->num_fats;
	out->spf = bpb->sectors_per_fat_32;
	out->fsinfo_sec = bpb->fs_info_sector;
	out->backup_boot_sec = bpb->backup_boot_sector;
	out->root_cluster = bpb->root_cluster;
	out->first_data_sector = first_data;
	out->total_clusters = total_clusters;
	return 0;
}

int fat32_mount(struct block_dev *dev)
{
	if (!dev || !dev->present) return 1;
	if (dev->sector_size != 0 && dev->sector_size != FAT32_BPS) return 1;

	uint8_t sec[FAT32_BPS];
	if (read_sector(dev, 0, sec) != 0) return 1;
	if (fat32_read_le16(sec + 0x1FE) != 0xAA55) return 1;

	fat32_volume_t cand;
	fat32_memset(&cand, 0, sizeof(cand));
	cand.dev = dev;
	cand.part_lba = 0;

	int ok = fat32_parse_bpb(sec, &cand);
	if (ok != 0) {
		/* Maybe MBR with a FAT32 partition (type 0x0B/0x0C). */
		for (int i = 0; i < 4 && ok != 0; i++) {
			uint32_t off = 446u + (uint32_t)i * 16u;
			uint8_t type = sec[off + 4];
			uint32_t lba = fat32_read_le32(sec + off + 8);
			if (type != 0x0B && type != 0x0C) continue;
			if (lba == 0) continue;
			uint8_t vbr[FAT32_BPS];
			if (read_sector(dev, lba, vbr) != 0) continue;
			if (fat32_read_le16(vbr + 0x1FE) != 0xAA55) continue;
			cand.part_lba = lba;
			ok = fat32_parse_bpb(vbr, &cand);
		}
	}
	if (ok != 0) return 1;

	uint8_t *fat_buf = (uint8_t *)kalloc(FAT32_BPS);
	if (!fat_buf) return 1;

	if (fat32_vol.fat_buf) kfree(fat32_vol.fat_buf);
	fat32_vol = cand;
	fat32_vol.dev = dev;
	// If the volume has a label, replace the device display name with it.
	{
		char label[12];
		if (fat32_volume_label(dev, label, sizeof(label)) == 0) {
			size_t i = 0;
			while (label[i] && i + 1 < sizeof(dev->name)) {
				dev->name[i] = label[i];
				i++;
			}
			dev->name[i] = '\0';
		}
	}
	fat32_vol.fat_buf = fat_buf;
	fat32_vol.fat_cache_valid = 0;
	return 0;
}

static fat32_volume_t *fat32_active_vol(void)
{
	if (fat32_vol.dev && fat32_vol.dev->present && fat32_vol.fat_buf) {
		return &fat32_vol;
	}
	struct block_dev *disk = block_get_data_partition();
	if (!disk || !disk->present) return NULL;
	if (fat32_mount(disk) != 0) return NULL;
	return &fat32_vol;
}

static uint64_t fat32_cluster_lba(fat32_volume_t *vol, uint32_t cluster)
{
	return (uint64_t)vol->first_data_sector + (uint64_t)(cluster - 2) * vol->spc;
}

static int fat32_fat_load(fat32_volume_t *vol, uint32_t sec)
{
	if (sec >= vol->spf) return 1;
	if (vol->fat_cache_valid && vol->fat_cache_sec == sec) return 0;
	if (read_sector(vol->dev, (uint64_t)vol->part_lba + (uint64_t)vol->reserved + sec, vol->fat_buf) != 0) return 1;
	vol->fat_cache_sec = sec;
	vol->fat_cache_valid = 1;
	return 0;
}

static uint32_t fat32_get_fat_entry(fat32_volume_t *vol, uint32_t cluster)
{
	if (cluster < 2 || cluster >= vol->total_clusters + 2) return FAT_CLUSTER_BAD;
	uint32_t byte_off = cluster * 4;
	uint32_t sec = byte_off / FAT32_BPS;
	uint32_t off = byte_off % FAT32_BPS;
	if (fat32_fat_load(vol, sec) != 0) return FAT_CLUSTER_BAD;
	return fat32_read_le32(vol->fat_buf + off) & FAT_CLUSTER_MASK;
}

static int fat32_set_fat_entry(fat32_volume_t *vol, uint32_t cluster, uint32_t value)
{
	if (cluster < 2 || cluster >= vol->total_clusters + 2) return 1;
	uint32_t byte_off = cluster * 4;
	uint32_t sec = byte_off / FAT32_BPS;
	uint32_t off = byte_off % FAT32_BPS;
	if (fat32_fat_load(vol, sec) != 0) return 1;

	uint32_t old = fat32_read_le32(vol->fat_buf + off);
	uint32_t combined = (old & 0xF0000000u) | (value & FAT_CLUSTER_MASK);
	fat32_write_le32(vol->fat_buf + off, combined);

	for (uint8_t f = 0; f < vol->num_fats; f++) {
		if (write_sector(vol->dev, (uint64_t)vol->part_lba + (uint64_t)vol->reserved + f * vol->spf + sec,
		                 vol->fat_buf) != 0) {
			return 1;
		}
	}
	return 0;
}

static void fat32_update_fsinfo(fat32_volume_t *vol, uint32_t allocated)
{
	if (vol->fsinfo_sec == 0 || vol->fsinfo_sec >= vol->reserved) return;
	uint8_t sec[FAT32_BPS];
	if (read_sector(vol->dev, (uint64_t)vol->part_lba + vol->fsinfo_sec, sec) != 0) return;
	if (fat32_read_le32(sec + 0x000) != 0x41615252U ||
	    fat32_read_le32(sec + 0x1E4) != 0x61417272U) {
		return;
	}
	uint32_t free = fat32_read_le32(sec + 0x1E8);
	if (free >= allocated) free -= allocated;
	fat32_write_le32(sec + 0x1E8, free);
	fat32_write_le32(sec + 0x1EC, allocated + 3);

	(void)write_sector(vol->dev, (uint64_t)vol->part_lba + vol->fsinfo_sec, sec);
	uint32_t backup = (uint32_t)vol->backup_boot_sec + vol->fsinfo_sec;
	if (vol->backup_boot_sec >= 2 && backup < vol->reserved && backup != vol->fsinfo_sec) {
		(void)write_sector(vol->dev, (uint64_t)vol->part_lba + backup, sec);
	}
}

static uint32_t fat32_alloc_cluster(fat32_volume_t *vol, uint32_t prev)
{
	for (uint32_t c = 3; c < vol->total_clusters + 2; c++) {
		if (fat32_get_fat_entry(vol, c) != FAT_CLUSTER_FREE) continue;
		if (fat32_set_fat_entry(vol, c, FAT_CLUSTER_EOC) != 0) return 0;
		if (prev >= 2 && fat32_set_fat_entry(vol, prev, c) != 0) return 0;

		uint8_t zero[FAT32_BPS];
		fat32_memset(zero, 0, sizeof(zero));
		uint64_t base = fat32_cluster_lba(vol, c);
		for (uint8_t s = 0; s < vol->spc; s++) {
			if (write_sector(vol->dev, (uint64_t)vol->part_lba + base + s, zero) != 0) return 0;
		}
		/* fsinfo update omitted for speed; fsinfo is a hint only. */
		return c;
	}
	return 0;
}

static int fat32_free_chain(fat32_volume_t *vol, uint32_t first)
{
	uint32_t cluster = first;
	uint32_t freed = 0;
	for (uint32_t i = 0; i < vol->total_clusters + 2 && cluster >= 2 && cluster < FAT_CLUSTER_EOC_MIN; i++) {
		uint32_t next = fat32_get_fat_entry(vol, cluster);
		if (fat32_set_fat_entry(vol, cluster, FAT_CLUSTER_FREE) != 0) return 1;
		freed++;
		if (next < 2 || next >= FAT_CLUSTER_EOC_MIN || next == FAT_CLUSTER_BAD) break;
		cluster = next;
	}
	// Return freed clusters to FSInfo (negative allocation = freed).
	if (freed > 0 && vol->fsinfo_sec != 0 && vol->fsinfo_sec < vol->reserved) {
		uint8_t sec[FAT32_BPS];
		if (read_sector(vol->dev, (uint64_t)vol->part_lba + vol->fsinfo_sec, sec) == 0 &&
		    fat32_read_le32(sec + 0x000) == 0x41615252U &&
		    fat32_read_le32(sec + 0x1E4) == 0x61417272U) {
			uint32_t free_count = fat32_read_le32(sec + 0x1E8);
			if (free_count != 0xFFFFFFFFu) {
				free_count += freed;
				if (free_count > vol->total_clusters) free_count = vol->total_clusters;
				fat32_write_le32(sec + 0x1E8, free_count);
			}
			fat32_write_le32(sec + 0x1EC, 0xFFFFFFFFu); // unknown next-free hint
			(void)write_sector(vol->dev, (uint64_t)vol->part_lba + vol->fsinfo_sec, sec);
			uint32_t backup = (uint32_t)vol->backup_boot_sec + vol->fsinfo_sec;
			if (vol->backup_boot_sec >= 2 && backup < vol->reserved && backup != vol->fsinfo_sec) {
				(void)write_sector(vol->dev, (uint64_t)vol->part_lba + backup, sec);
			}
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Directory lookup                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
	uint16_t slots[FAT32_LFN_SLOTS][13];
	uint8_t  ord_seen[FAT32_LFN_SLOTS];
	uint8_t  checksum;
	uint8_t  max_ord;
	int active;
} fat32_lfn_t;

static void fat32_lfn_reset(fat32_lfn_t *lfn)
{
	fat32_memset(lfn, 0, sizeof(*lfn));
}

static void fat32_lfn_add(fat32_lfn_t *lfn, const uint8_t *e)
{
	uint8_t ord = e[0] & 0x3Fu;
	if (ord == 0 || ord > FAT32_LFN_SLOTS) {
		fat32_lfn_reset(lfn);
		return;
	}
	if (e[0] & 0x40u) {
		fat32_lfn_reset(lfn);
		lfn->checksum = e[13];
		lfn->max_ord = ord;
		lfn->active = 1;
	}
	if (!lfn->active || lfn->checksum != e[13]) {
		fat32_lfn_reset(lfn);
		return;
	}
	if (ord > lfn->max_ord) lfn->max_ord = ord;

	uint16_t *dst = lfn->slots[ord - 1];
	for (int i = 0; i < 5; i++) dst[i] = fat32_read_le16(e + 1 + i * 2);
	for (int i = 0; i < 6; i++) dst[i + 5] = fat32_read_le16(e + 14 + i * 2);
	for (int i = 0; i < 2; i++) dst[i + 11] = fat32_read_le16(e + 28 + i * 2);
	lfn->ord_seen[ord - 1] = 1;
}

static int fat32_lfn_build(const fat32_lfn_t *lfn, const uint8_t short_name[11],
                           char *out, size_t cap)
{
	if (!lfn->active || lfn->max_ord == 0) return 0;
	if (fat32_short_name_checksum(short_name) != lfn->checksum) return 0;
	for (uint8_t i = 0; i < lfn->max_ord; i++) {
		if (!lfn->ord_seen[i]) return 0;
	}
	size_t pos = 0;
	/* LFN slots appear in reverse ordinal order on disk (highest ordinal
	 * with 0x40 first, ordinal 1 immediately before the short entry). */
	for (int ord = 1; ord <= lfn->max_ord; ord++) {
		const uint16_t *src = lfn->slots[ord - 1];
		for (int i = 0; i < 13 && pos + 1 < cap; i++) {
			uint16_t ch = src[i];
			if (ch == 0x0000 || ch == 0xFFFF) {
				out[pos] = '\0';
				return 1;
			}
			out[pos++] = (ch < 0x80) ? (char)ch : '?';
		}
	}
	out[pos] = '\0';
	return pos > 0;
}

static int fat32_delete_dir_entry(fat32_volume_t *vol, uint32_t dir_cluster,
                                  uint64_t target_lba, uint16_t target_off)
{
	uint8_t sec[FAT32_BPS];
	typedef struct { uint64_t lba; uint16_t off; } slot_pos_t;
	slot_pos_t lfn_pos[FAT32_LFN_SLOTS];
	int lfn_count = 0;

	uint32_t cluster = dir_cluster;
	for (uint32_t cidx = 0; cidx < vol->total_clusters; cidx++) {
		if (cluster < 2 || cluster >= vol->total_clusters + 2) return 1;
		uint32_t next = fat32_get_fat_entry(vol, cluster);
		uint64_t base = fat32_cluster_lba(vol, cluster);

		for (uint8_t s = 0; s < vol->spc; s++) {
			uint64_t lba = base + s;
			if (read_sector(vol->dev, (uint64_t)vol->part_lba + lba, sec) != 0) return 1;
			for (uint16_t off = 0; off < FAT32_BPS; off += sizeof(fat32_dir_entry_t)) {
				const fat32_dir_entry_t *e = (const fat32_dir_entry_t *)(sec + off);
				if (e->name[0] == 0x00) return 1; /* end of dir, not found */
				if (e->name[0] == 0xE5) { lfn_count = 0; continue; }
				if (e->attr == ATTR_LONG_NAME) {
					if (lfn_count < FAT32_LFN_SLOTS) {
						lfn_pos[lfn_count].lba = lba;
						lfn_pos[lfn_count].off = off;
						lfn_count++;
					}
					continue;
				}
				if (e->attr & ATTR_VOLUME_ID) {
					lfn_count = 0;
					continue;
				}
				/* short entry */
				if (lba == target_lba && off == target_off) {
					/* mark LFN slots */
					for (int i = 0; i < lfn_count; i++) {
						uint8_t ssec[FAT32_BPS];
						if (read_sector(vol->dev, (uint64_t)vol->part_lba + lfn_pos[i].lba, ssec) != 0) return 1;
						ssec[lfn_pos[i].off] = 0xE5;
						if (write_sector(vol->dev, (uint64_t)vol->part_lba + lfn_pos[i].lba, ssec) != 0) return 1;
					}
					/* mark short entry */
					uint8_t dsec[FAT32_BPS];
					if (read_sector(vol->dev, (uint64_t)vol->part_lba + target_lba, dsec) != 0) return 1;
					dsec[target_off] = 0xE5;
					if (write_sector(vol->dev, (uint64_t)vol->part_lba + target_lba, dsec) != 0) return 1;
					return 0;
				}
				lfn_count = 0;
			}
		}
		if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) return 1;
		cluster = next;
	}
	return 1;
}

static int fat32_find_in_dir(fat32_volume_t *vol, uint32_t dir_cluster,
                             const char *name, size_t name_len,
                             fat32_dir_entry_t *out, uint64_t *dir_lba,
                             uint16_t *dir_off)
{
	uint8_t sec[FAT32_BPS];
	fat32_lfn_t lfn;
	fat32_lfn_reset(&lfn);

	uint32_t cluster = dir_cluster;
	for (uint32_t cidx = 0; cidx < vol->total_clusters; cidx++) {
		if (cluster < 2 || cluster >= vol->total_clusters + 2) return 0;
		uint32_t next = fat32_get_fat_entry(vol, cluster);
		uint64_t base = fat32_cluster_lba(vol, cluster);

		for (uint8_t s = 0; s < vol->spc; s++) {
			uint64_t lba = base + s;
			if (read_sector(vol->dev, (uint64_t)vol->part_lba + lba, sec) != 0) return 0;
			for (uint16_t off = 0; off < FAT32_BPS; off += sizeof(fat32_dir_entry_t)) {
				const fat32_dir_entry_t *e = (const fat32_dir_entry_t *)(sec + off);
				if (e->name[0] == 0x00) return 0; /* end of directory */
				if (e->name[0] == 0xE5) {
					fat32_lfn_reset(&lfn);
					continue;
				}
				if (e->attr == ATTR_LONG_NAME) {
					fat32_lfn_add(&lfn, sec + off);
					continue;
				}
				if (e->attr & ATTR_VOLUME_ID) {
					fat32_lfn_reset(&lfn);
					continue;
				}

				char short_name[13];
				fat32_short_to_long_name(e, short_name, sizeof(short_name));
				char long_name[FAT32_BPS];
				int have_lfn = fat32_lfn_build(&lfn, e->name, long_name, sizeof(long_name));
				fat32_lfn_reset(&lfn);

				const char *candidate = have_lfn ? long_name : short_name;
				if (strlen(candidate) == name_len &&
				    fat32_casecmp(candidate, name, name_len) == 0) {
					*out = *e;
					*dir_lba = lba;
					*dir_off = off;
					return 1;
				}
			}
		}

		if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) return 0;
		cluster = next;
	}
	return 0;
}

static uint32_t fat32_entry_cluster(const fat32_dir_entry_t *e)
{
	return ((uint32_t)fat32_read_le16((const uint8_t *)&e->fst_clus_hi) << 16) |
	       fat32_read_le16((const uint8_t *)&e->fst_clus_lo);
}

typedef struct {
	fat32_volume_t *vol;
	uint32_t parent_cluster;
	uint64_t dir_lba;
	uint16_t dir_off;
	fat32_dir_entry_t entry;
	int found;
} fat32_lookup_t;

static int fat32_parse_path(const char *path, const char **comp,
                            size_t *comp_len, int *comp_count)
{
	if (!path || path[0] == '\0') return 0;
	int count = 0;
	const char *p = path;
	while (*p) {
		while (*p == '/' || *p == '\\') p++;
		if (!*p) break;
		if (count >= FAT32_MAX_PATH_DEPTH) return 0;
		const char *start = p;
		while (*p && *p != '/' && *p != '\\') p++;
		size_t len = (size_t)(p - start);
		if (len == 0 || len > FAT32_MAX_COMP_LEN) return 0;
		if (len == 1 && start[0] == '.') continue;
		if (len == 2 && start[0] == '.' && start[1] == '.') return 0;
		comp[count] = start;
		comp_len[count] = len;
		count++;
	}
	*comp_count = count;
	return 1;
}

static int fat32_resolve_path(fat32_volume_t *vol, const char **comp,
                              size_t *comp_len, int comp_count,
                              fat32_lookup_t *out)
{
	fat32_memset(out, 0, sizeof(*out));
	out->vol = vol;
	uint32_t cluster = vol->root_cluster;

	for (int i = 0; i < comp_count - 1; i++) {
		fat32_dir_entry_t entry;
		uint64_t lba;
		uint16_t off;
		if (!fat32_find_in_dir(vol, cluster, comp[i], comp_len[i],
		                       &entry, &lba, &off)) {
			return 0;
		}
		if (!(entry.attr & ATTR_DIRECTORY)) return 0;
		cluster = fat32_entry_cluster(&entry);
		if (cluster < 2) return 0;
	}
	out->parent_cluster = cluster;
	out->found = fat32_find_in_dir(vol, cluster, comp[comp_count - 1],
	                               comp_len[comp_count - 1],
	                               &out->entry, &out->dir_lba, &out->dir_off);
	return 1;
}

static int fat32_short_name_legal(uint8_t c)
{
	if (c >= 'a' && c <= 'z') return 1;
	if (c >= 'A' && c <= 'Z') return 1;
	if (c >= '0' && c <= '9') return 1;
	return c == '!' || c == '#' || c == '$' || c == '%' || c == '&' ||
	       c == '\'' || c == '(' || c == ')' || c == '-' || c == '@' ||
	       c == '^' || c == '_' || c == '`' || c == '{' || c == '}' || c == '~';
}

static uint8_t fat32_upper(uint8_t c)
{
	return (c >= 'a' && c <= 'z') ? (uint8_t)(c - 'a' + 'A') : c;
}

static void fat32_set_short_tail(uint8_t short_name[11], uint32_t tail)
{
	if (tail < 10) {
		short_name[6] = '~';
		short_name[7] = (uint8_t)('0' + tail);
	} else {
		short_name[5] = '~';
		short_name[6] = (uint8_t)('0' + (tail / 10) % 10);
		short_name[7] = (uint8_t)('0' + tail % 10);
	}
}

static size_t fat32_utf8_to_utf16(const char *s, size_t len, uint16_t *out, size_t cap)
{
	size_t o = 0;
	for (size_t i = 0; i < len && o + 2 <= cap;) {
		uint8_t c = (uint8_t)s[i];
		uint32_t cp;
		if (c < 0x80) {
			cp = c;
			i += 1;
		} else if ((c & 0xE0) == 0xC0 && i + 1 < len) {
			cp = ((uint32_t)(c & 0x1F) << 6) | ((uint8_t)s[i + 1] & 0x3F);
			i += 2;
		} else if ((c & 0xF0) == 0xE0 && i + 2 < len) {
			cp = ((uint32_t)(c & 0x0F) << 12) |
			     ((uint32_t)((uint8_t)s[i + 1] & 0x3F) << 6) |
			     ((uint8_t)s[i + 2] & 0x3F);
			i += 3;
		} else if ((c & 0xF8) == 0xF0 && i + 3 < len) {
			cp = ((uint32_t)(c & 0x07) << 18) |
			     ((uint32_t)((uint8_t)s[i + 1] & 0x3F) << 12) |
			     ((uint32_t)((uint8_t)s[i + 2] & 0x3F) << 6) |
			     ((uint8_t)s[i + 3] & 0x3F);
			i += 4;
		} else {
			cp = '?';
			i += 1;
		}
		if (cp <= 0xFFFF) {
			out[o++] = (uint16_t)cp;
		} else {
			cp -= 0x10000;
			out[o++] = (uint16_t)(0xD800 + (cp >> 10));
			out[o++] = (uint16_t)(0xDC00 + (cp & 0x3FF));
		}
	}
	return o;
}

static uint8_t fat32_short_char(uint8_t c)
{
	return fat32_short_name_legal(c) ? fat32_upper(c) : (uint8_t)'_';
}

// Build an 8.3 short name; sets *need_lfn when the name cannot be represented
// losslessly as 8.3 (too long, lowercase, or contains illegal characters).
static void fat32_make_short_name(const char *name, size_t len, uint8_t out[11],
                                  int *need_lfn, uint8_t *nt_res)
{
	size_t dot_idx = len;
	for (size_t i = len; i > 0; i--) {
		if (name[i - 1] == '.') { dot_idx = i - 1; break; }
	}
	size_t base_raw = dot_idx;
	size_t ext_raw = (dot_idx < len) ? (len - dot_idx - 1) : 0;
	int lfn = (dot_idx == 0 || dot_idx == len - 1 || base_raw > 8 || ext_raw > 3);
	int lower_base = 0, lower_ext = 0;

	for (size_t i = 0; i < len; i++) {
		if (i == dot_idx) continue;
		uint8_t c = (uint8_t)name[i];
		int valid = fat32_short_name_legal(c) && c != '.' && c != ' ';
		if (!valid) lfn = 1;
		if (c >= 'a' && c <= 'z') {
			lfn = 1;
			if (i < dot_idx) lower_base = 1;
			else lower_ext = 1;
		}
	}

	uint8_t base[8] = {' ',' ',' ',' ',' ',' ',' ',' '};
	uint8_t ext[3] = {' ',' ',' '};
	size_t bpos = 0, epos = 0;
	for (size_t i = 0; i < len; i++) {
		if (i == dot_idx) continue;
		uint8_t c = (uint8_t)name[i];
		if (i < dot_idx) {
			if (bpos < (lfn ? 6U : 8U)) base[bpos++] = fat32_short_char(c);
		} else if (epos < 3) {
			ext[epos++] = fat32_short_char(c);
		}
	}
	if (bpos == 0) base[0] = '_';

	fat32_memcpy(out, base, 8);
	fat32_memcpy(out + 8, ext, 3);
	*need_lfn = lfn;
	*nt_res = (uint8_t)((lower_base ? 0x08u : 0u) | (lower_ext ? 0x10u : 0u));
}

static int fat32_short_name_exists(fat32_volume_t *vol, uint32_t dir_cluster,
                                   const uint8_t name[11])
{
	uint8_t sec[FAT32_BPS];
	uint32_t cluster = dir_cluster;
	for (uint32_t cidx = 0; cidx < vol->total_clusters; cidx++) {
		if (cluster < 2 || cluster >= vol->total_clusters + 2) return 0;
		uint32_t next = fat32_get_fat_entry(vol, cluster);
		uint64_t base = fat32_cluster_lba(vol, cluster);
		for (uint8_t s = 0; s < vol->spc; s++) {
			if (read_sector(vol->dev, (uint64_t)vol->part_lba + base + s, sec) != 0) return 0;
			for (uint16_t off = 0; off < FAT32_BPS; off += sizeof(fat32_dir_entry_t)) {
				const fat32_dir_entry_t *e = (const fat32_dir_entry_t *)(sec + off);
				if (e->name[0] == 0x00) return 0;
				if (e->name[0] == 0xE5) continue;
				if (e->attr & ATTR_VOLUME_ID) continue;
				if (fat32_memcmp(e->name, name, 11) == 0) return 1;
			}
		}
		if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) return 0;
		cluster = next;
	}
	return 0;
}

// Find `count` consecutive free 32-byte directory slots inside one cluster.
static int fat32_find_free_dir_slots(fat32_volume_t *vol, uint32_t dir_cluster,
                                     uint16_t count, uint64_t *lba, uint16_t *off)
{
	uint8_t sec[FAT32_BPS];
	const uint16_t slots_per_sec = FAT32_BPS / sizeof(fat32_dir_entry_t);
	const uint16_t slots_per_cluster = slots_per_sec * vol->spc;
	if (count > slots_per_cluster) return 0;

	uint32_t cluster = dir_cluster;
	uint32_t last_cluster = dir_cluster;
	for (uint32_t cidx = 0; cidx < vol->total_clusters; cidx++) {
		if (cluster < 2 || cluster >= vol->total_clusters + 2) return 0;
		last_cluster = cluster;
		uint32_t next = fat32_get_fat_entry(vol, cluster);
		uint64_t base = fat32_cluster_lba(vol, cluster);
		uint16_t run = 0, run_sec = 0, run_off = 0;

		for (uint8_t s = 0; s < vol->spc; s++) {
			uint64_t cur_lba = base + s;
			if (read_sector(vol->dev, (uint64_t)vol->part_lba + cur_lba, sec) != 0) return 0;
			for (uint16_t o = 0; o < FAT32_BPS; o += sizeof(fat32_dir_entry_t)) {
				uint8_t first = sec[o];
				if (first == 0x00 || first == 0xE5) {
					if (run == 0) { run_sec = s; run_off = o; }
					run++;
					if (run == count) {
						*lba = base + run_sec;
						*off = run_off;
						return 1;
					}
				} else {
					run = 0;
				}
			}
		}
		if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) break;
		cluster = next;
	}

	/* Directory full (or no room for a contiguous run): append a new cluster. */
	uint32_t new_cluster = fat32_alloc_cluster(vol, last_cluster);
	if (new_cluster == 0) return 0;
	*lba = fat32_cluster_lba(vol, new_cluster);
	*off = 0;
	return 1;
}

static void fat32_write_lfn_slot(uint8_t *dst, uint8_t ord, uint8_t checksum,
                                 const uint16_t *chars)
{
	fat32_memset(dst, 0, sizeof(fat32_dir_entry_t));
	dst[0] = ord;
	dst[11] = ATTR_LONG_NAME;
	dst[13] = checksum;
	for (int i = 0; i < 5; i++) {
		fat32_write_le16(dst + 1 + i * 2, chars[i]);
	}
	for (int i = 0; i < 6; i++) {
		fat32_write_le16(dst + 14 + i * 2, chars[5 + i]);
	}
	for (int i = 0; i < 2; i++) {
		fat32_write_le16(dst + 28 + i * 2, chars[11 + i]);
	}
}

static int fat32_write_dir_entries(fat32_volume_t *vol, uint64_t start_lba,
                                   uint16_t start_off, const uint8_t *data,
                                   uint16_t count)
{
	uint8_t sec[FAT32_BPS];
	uint64_t lba = start_lba;
	uint16_t off = start_off;
	for (uint16_t i = 0; i < count; i++) {
		if (read_sector(vol->dev, (uint64_t)vol->part_lba + lba, sec) != 0) return 0;
		fat32_memcpy(sec + off, data + (uint64_t)i * sizeof(fat32_dir_entry_t),
		             sizeof(fat32_dir_entry_t));
		if (write_sector(vol->dev, (uint64_t)vol->part_lba + lba, sec) != 0) return 0;
		off = (uint16_t)(off + sizeof(fat32_dir_entry_t));
		if (off >= FAT32_BPS) {
			off = 0;
			lba++;
		}
	}
	return 1;
}

static int fat32_create_entry(fat32_volume_t *vol, uint32_t parent_cluster,
                              const char *name, size_t name_len, uint8_t attr,
                              fat32_dir_entry_t *out, uint64_t *dir_lba,
                              uint16_t *dir_off)
{
	if (name_len == 0 || name_len > 255) return 0;

	uint8_t short_name[11];
	int need_lfn = 0;
	uint8_t nt_res = 0;
	fat32_make_short_name(name, name_len, short_name, &need_lfn, &nt_res);
	int use_tail = need_lfn || fat32_short_name_exists(vol, parent_cluster, short_name);
	if (use_tail) {
		int found = 0;
		for (uint32_t tail = 1; tail <= 99; tail++) {
			fat32_set_short_tail(short_name, tail);
			if (!fat32_short_name_exists(vol, parent_cluster, short_name)) {
				found = 1;
				break;
			}
		}
		if (!found) return 0;
	}

	uint16_t utf16[FAT32_MAX_COMP_LEN + 2];
	size_t utf16_len = fat32_utf8_to_utf16(name, name_len, utf16, FAT32_MAX_COMP_LEN);
	uint16_t lfn_slots = need_lfn ? (uint16_t)((utf16_len + 13) / 13) : 0;
	if (utf16_len > 255 || lfn_slots > FAT32_LFN_SLOTS) return 0;

	uint16_t total_slots = (uint16_t)(lfn_slots + 1);
	uint64_t slot_lba;
	uint16_t slot_off;
	if (!fat32_find_free_dir_slots(vol, parent_cluster, total_slots, &slot_lba, &slot_off)) {
		return 0;
	}

	// Directories need a cluster immediately; regular files allocate their
	// first cluster lazily on the first write (so empty files have cluster 0).
	uint32_t cluster = 0;
	if (attr & ATTR_DIRECTORY) {
		cluster = fat32_alloc_cluster(vol, 0);
		if (cluster == 0) return 0;
	}

	uint8_t entries[(FAT32_LFN_SLOTS + 1) * sizeof(fat32_dir_entry_t)];
	uint16_t use = 0;
	if (lfn_slots > 0) {
		uint8_t checksum = fat32_short_name_checksum(short_name);
		uint16_t chars[13];
		for (uint16_t ord = lfn_slots; ord >= 1; ord--) {
			size_t start = (size_t)(ord - 1) * 13;
			for (int i = 0; i < 13; i++) {
				size_t idx = start + (size_t)i;
				if (idx < utf16_len) {
					chars[i] = utf16[idx];
				} else if (idx == utf16_len) {
					chars[i] = 0x0000;
				} else {
					chars[i] = 0xFFFF;
				}
			}
			uint8_t ord_byte = (uint8_t)(ord | (ord == lfn_slots ? 0x40u : 0u));
			fat32_write_lfn_slot(entries + use * sizeof(fat32_dir_entry_t),
			                     ord_byte, checksum, chars);
			use++;
		}
	}

	fat32_dir_entry_t *entry = (fat32_dir_entry_t *)(entries + use * sizeof(fat32_dir_entry_t));
	fat32_memset(entry, 0, sizeof(*entry));
	fat32_memcpy(entry->name, short_name, 11);
	entry->nt_res = nt_res;
	entry->attr = attr;
	fat32_write_le16((uint8_t *)&entry->fst_clus_hi, (uint16_t)(cluster >> 16));
	fat32_write_le16((uint8_t *)&entry->fst_clus_lo, (uint16_t)(cluster & 0xFFFF));
	fat32_write_le32((uint8_t *)&entry->file_size, 0);
	use++;

	if (!fat32_write_dir_entries(vol, slot_lba, slot_off, entries, use)) return 0;

	*out = *entry;
	uint32_t delta = (uint32_t)lfn_slots * sizeof(fat32_dir_entry_t) + slot_off;
	*dir_lba = slot_lba + delta / FAT32_BPS;
	*dir_off = (uint16_t)(delta % FAT32_BPS);
	return 1;
}

/* ------------------------------------------------------------------ */
/* File stream operations                                              */
/* ------------------------------------------------------------------ */

static void fat32_sync_dir_entry(fat32_file_t *f)
{
	uint8_t sec[FAT32_BPS];
	if (read_sector(f->vol->dev, (uint64_t)f->vol->part_lba + f->dir_lba, sec) != 0) return;
	fat32_dir_entry_t *e = (fat32_dir_entry_t *)(sec + f->dir_off);
	uint32_t clus = f->first_cluster;
	fat32_write_le16((uint8_t *)&e->fst_clus_hi, (uint16_t)(clus >> 16));
	fat32_write_le16((uint8_t *)&e->fst_clus_lo, (uint16_t)(clus & 0xFFFF));
	fat32_write_le32((uint8_t *)&e->file_size, (uint32_t)f->file_size);
	(void)write_sector(f->vol->dev, (uint64_t)f->vol->part_lba + f->dir_lba, sec);
}

static int fat32_flush_cluster(fat32_file_t *f)
{
	if (!f->dirty || !f->cluster_buf || f->current_cluster < 2) {
		f->dirty = 0;
		return 0;
	}
	uint64_t base = fat32_cluster_lba(f->vol, f->current_cluster);
	for (uint8_t s = 0; s < f->vol->spc; s++) {
		if (write_sector(f->vol->dev, (uint64_t)f->vol->part_lba + base + s,
		                 f->cluster_buf + (size_t)s * FAT32_BPS) != 0) {
			return 1;
		}
	}
	f->dirty = 0;
	return 0;
}

static int fat32_load_cluster(fat32_file_t *f, uint32_t cluster)
{
	if (cluster < 2 || cluster >= f->vol->total_clusters + 2) return 1;
	uint64_t base = fat32_cluster_lba(f->vol, cluster);
	for (uint8_t s = 0; s < f->vol->spc; s++) {
		if (read_sector(f->vol->dev, (uint64_t)f->vol->part_lba + base + s,
		                f->cluster_buf + (size_t)s * FAT32_BPS) != 0) {
			return 1;
		}
	}
	f->current_cluster = cluster;
	f->cluster_offset = 0;
	return 0;
}

static void fat32_file_get(void *dest, size_t size, FILE *stream)
{
	fat32_file_t *f = (fat32_file_t *)stream->data;
	uint8_t *out = (uint8_t *)dest;
	if (!f || !f->cluster_buf) {
		fat32_memset(out, 0, size);
		return;
	}

	for (size_t i = 0; i < size; i++) {
		if (f->file_offset >= f->file_size) {
			fat32_memset(out + i, 0, size - i);
			return;
		}
		if (f->current_cluster < 2 || f->cluster_offset >= f->cluster_bytes) {
			uint32_t next = 0;
			if (f->current_cluster >= 2) {
				next = fat32_get_fat_entry(f->vol, f->current_cluster);
			} else if (f->first_cluster >= 2) {
				next = f->first_cluster;
			}
			if (next < 2 || next >= FAT_CLUSTER_EOC_MIN ||
			    fat32_load_cluster(f, next) != 0) {
				fat32_memset(out + i, 0, size - i);
				return;
			}
		}
		out[i] = f->cluster_buf[f->cluster_offset++];
		f->file_offset++;
	}
}

static void fat32_file_send(void *src, size_t size, FILE *stream)
{
	fat32_file_t *f = (fat32_file_t *)stream->data;
	uint8_t *in = (uint8_t *)src;
	if (!f || !f->cluster_buf) return;

	for (size_t i = 0; i < size; i++) {
		if (f->current_cluster < 2 || f->cluster_offset >= f->cluster_bytes) {
			fat32_flush_cluster(f);
			uint32_t next = 0;
			if (f->current_cluster >= 2) {
				next = fat32_get_fat_entry(f->vol, f->current_cluster);
			} else if (f->first_cluster >= 2) {
				next = f->first_cluster;
			}
			if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) {
				next = fat32_alloc_cluster(f->vol, f->current_cluster);
				if (next == 0) return;
				if (f->first_cluster < 2) {
					f->first_cluster = next;
					fat32_sync_dir_entry(f);
				}
			}
			if (fat32_load_cluster(f, next) != 0) return;
		}
		f->cluster_buf[f->cluster_offset++] = in[i];
		f->dirty = 1;
		f->file_offset++;
		if (f->file_offset > f->file_size) {
			f->file_size = f->file_offset;
			stream->data_size = (size_t)f->file_size;
		}
	}
	fat32_flush_cluster(f);
	fat32_sync_dir_entry(f);
}

static void fat32_file_seek(uint64_t value, FILE *stream)
{
	fat32_file_t *f = (fat32_file_t *)stream->data;
	if (!f || !f->cluster_buf) return;
	if (value > f->file_size) value = f->file_size;

	fat32_flush_cluster(f);
	if (value == 0) {
		if (f->first_cluster >= 2 && fat32_load_cluster(f, f->first_cluster) != 0) return;
		f->cluster_offset = 0;
		f->file_offset = 0;
		return;
	}

	uint32_t cluster = f->first_cluster;
	uint32_t target_cluster_idx = (uint32_t)(value / f->cluster_bytes);
	for (uint32_t i = 0; i < target_cluster_idx; i++) {
		cluster = fat32_get_fat_entry(f->vol, cluster);
		if (cluster < 2 || cluster >= FAT_CLUSTER_EOC_MIN) return;
	}
	if (fat32_load_cluster(f, cluster) != 0) return;
	f->cluster_offset = (uint32_t)(value % f->cluster_bytes);
	f->file_offset = value;
}

static uint64_t fat32_file_tell(FILE *stream)
{
	fat32_file_t *f = (fat32_file_t *)stream->data;
	return f ? f->file_offset : 0;
}

static void fat32_file_flush(FILE *stream)
{
	fat32_file_t *f = (fat32_file_t *)stream->data;
	if (!f) return;
	fat32_flush_cluster(f);
	fat32_sync_dir_entry(f);
}

static void fat32_file_close(FILE *stream)
{
	fat32_file_t *f = (fat32_file_t *)stream->data;
	if (f) {
		fat32_flush_cluster(f);
		fat32_sync_dir_entry(f);
		if (f->cluster_buf) kfree(f->cluster_buf);
		kfree(f);
	}
	kfree(stream);
}

FILE *fat32_fopen_flags(const char *path, int create, int truncate)
{
	fat32_volume_t *vol = fat32_active_vol();
	if (!vol) return NULL;

	const char *comp[FAT32_MAX_PATH_DEPTH];
	size_t comp_len[FAT32_MAX_PATH_DEPTH];
	int comp_count = 0;
	if (!fat32_parse_path(path, comp, comp_len, &comp_count) || comp_count == 0) {
		return NULL;
	}

	fat32_lookup_t found;
	if (!fat32_resolve_path(vol, comp, comp_len, comp_count, &found)) return NULL;
	if (!found.found) {
		if (!create) return NULL;
		if (!fat32_create_entry(vol, found.parent_cluster,
		                        comp[comp_count - 1], comp_len[comp_count - 1],
		                        0x20,
		                        &found.entry, &found.dir_lba, &found.dir_off)) {
			return NULL;
		}
		found.found = 1;
	} else if (truncate && (found.entry.attr & (ATTR_DIRECTORY | ATTR_VOLUME_ID)) == 0) {
		uint32_t old_cluster = fat32_entry_cluster(&found.entry);
		if (old_cluster >= 2) {
			fat32_free_chain(vol, old_cluster);
		}
		fat32_write_le16((uint8_t *)&found.entry.fst_clus_hi, 0);
		fat32_write_le16((uint8_t *)&found.entry.fst_clus_lo, 0);
		fat32_write_le32((uint8_t *)&found.entry.file_size, 0);
		uint8_t sec[FAT32_BPS];
		if (read_sector(vol->dev, (uint64_t)vol->part_lba + found.dir_lba, sec) == 0) {
			fat32_dir_entry_t *de = (fat32_dir_entry_t *)(sec + found.dir_off);
			*de = found.entry;
			write_sector(vol->dev, (uint64_t)vol->part_lba + found.dir_lba, sec);
		}
	}
	if (found.entry.attr & (ATTR_DIRECTORY | ATTR_VOLUME_ID)) return NULL;

	uint32_t cluster = fat32_entry_cluster(&found.entry);
	fat32_dir_entry_t entry = found.entry;
	uint64_t dir_lba = found.dir_lba;
	uint16_t dir_off = found.dir_off;
	uint32_t cluster_bytes = (uint32_t)vol->spc * FAT32_BPS;
	fat32_file_t *f = (fat32_file_t *)kalloc(sizeof(*f));
	if (!f) return NULL;
	fat32_memset(f, 0, sizeof(*f));
	f->cluster_buf = (uint8_t *)kalloc(cluster_bytes);
	if (!f->cluster_buf) {
		kfree(f);
		return NULL;
	}

	f->vol = vol;
	f->first_cluster = cluster;
	f->current_cluster = 0;
	f->cluster_bytes = cluster_bytes;
	f->cluster_offset = 0;
	f->file_offset = 0;
	f->file_size = fat32_read_le32((const uint8_t *)&entry.file_size);
	f->dir_lba = dir_lba;
	f->dir_off = dir_off;

	FILE *stream = (FILE *)kalloc(sizeof(*stream));
	if (!stream) {
		kfree(f->cluster_buf);
		kfree(f);
		return NULL;
	}
	fat32_memset(stream, 0, sizeof(*stream));
	stream->type = ST_FILE;
	stream->data = f;
	stream->data_size = (size_t)f->file_size;
	stream->send = &fat32_file_send;
	stream->get = &fat32_file_get;
	stream->flush = &fat32_file_flush;
	stream->reset = &fat32_file_close;
	stream->seek = &fat32_file_seek;
	stream->tell = &fat32_file_tell;
	return stream;
}

FILE *fat32_fopen(const char *path)
{
	return fat32_fopen_flags(path, 0, 0);
}

void fat32_fclose(FILE *stream)
{
	fclose(stream);
}

int fat32_mkdir(const char *path)
{
	fat32_volume_t *vol = fat32_active_vol();
	if (!vol) return 1;

	const char *comp[FAT32_MAX_PATH_DEPTH];
	size_t comp_len[FAT32_MAX_PATH_DEPTH];
	int comp_count = 0;
	if (!fat32_parse_path(path, comp, comp_len, &comp_count) || comp_count == 0) {
		return 1;
	}

	fat32_lookup_t found;
	if (!fat32_resolve_path(vol, comp, comp_len, comp_count, &found)) return 1;
	if (found.found) {
		return ((found.entry.attr & ATTR_DIRECTORY) &&
		        !(found.entry.attr & ATTR_VOLUME_ID)) ? 0 : 1;
	}

	fat32_dir_entry_t entry;
	uint64_t dir_lba;
	uint16_t dir_off;
	if (!fat32_create_entry(vol, found.parent_cluster,
	                        comp[comp_count - 1], comp_len[comp_count - 1],
	                        ATTR_DIRECTORY, &entry, &dir_lba, &dir_off)) {
		return 1;
	}

	uint32_t cluster = fat32_entry_cluster(&entry);
	uint64_t base = fat32_cluster_lba(vol, cluster);
	uint8_t zero[FAT32_BPS];
	fat32_memset(zero, 0, sizeof(zero));
	for (uint8_t s = 0; s < vol->spc; s++) {
		if (write_sector(vol->dev, (uint64_t)vol->part_lba + base + s, zero) != 0) return 1;
	}

	uint8_t dots[2 * sizeof(fat32_dir_entry_t)];
	fat32_memset(dots, 0, sizeof(dots));
	fat32_dir_entry_t *dot = (fat32_dir_entry_t *)dots;
	fat32_dir_entry_t *dotdot = dot + 1;

	fat32_memcpy(dot->name, ".          ", 11);
	dot->attr = ATTR_DIRECTORY;
	fat32_write_le16((uint8_t *)&dot->fst_clus_hi, (uint16_t)(cluster >> 16));
	fat32_write_le16((uint8_t *)&dot->fst_clus_lo, (uint16_t)(cluster & 0xFFFF));

	fat32_memcpy(dotdot->name, "..         ", 11);
	dotdot->attr = ATTR_DIRECTORY;
	uint32_t parent = (found.parent_cluster == vol->root_cluster) ? 0 : found.parent_cluster;
	fat32_write_le16((uint8_t *)&dotdot->fst_clus_hi, (uint16_t)(parent >> 16));
	fat32_write_le16((uint8_t *)&dotdot->fst_clus_lo, (uint16_t)(parent & 0xFFFF));

	if (!fat32_write_dir_entries(vol, base, 0, dots, 2)) return 1;
	return 0;
}

int fat32_remove(const char *path)
{
	fat32_volume_t *vol = fat32_active_vol();
	if (!vol) return 1;

	const char *comp[FAT32_MAX_PATH_DEPTH];
	size_t comp_len[FAT32_MAX_PATH_DEPTH];
	int comp_count = 0;
	if (!fat32_parse_path(path, comp, comp_len, &comp_count) || comp_count == 0) {
		return 1;
	}

	fat32_lookup_t found;
	if (!fat32_resolve_path(vol, comp, comp_len, comp_count, &found)) return 1;
	if (!found.found) return 1;
	if (found.entry.attr & (ATTR_DIRECTORY | ATTR_VOLUME_ID)) return 1;

	uint32_t first_cluster = fat32_entry_cluster(&found.entry);
	if (fat32_delete_dir_entry(vol, found.parent_cluster, found.dir_lba, found.dir_off) != 0) {
		return 1;
	}
	if (first_cluster >= 2) {
		if (fat32_free_chain(vol, first_cluster) != 0) return 1;
	}
	return 0;
}

typedef struct {
	fat32_dir_entry_t entry;
	uint64_t lba;
	uint16_t off;
	uint32_t cluster;
	int is_dir;
	int found;
} fat32_dir_slot_t;

static int fat32_dir_next_entry(fat32_volume_t *vol, uint32_t dir_cluster, fat32_dir_slot_t *out)
{
	uint8_t sec[FAT32_BPS];
	fat32_lfn_t lfn;
	fat32_lfn_reset(&lfn);
	fat32_memset(out, 0, sizeof(*out));

	uint32_t cluster = dir_cluster;
	for (uint32_t cidx = 0; cidx < vol->total_clusters; cidx++) {
		if (cluster < 2 || cluster >= vol->total_clusters + 2) return 1;
		uint32_t next = fat32_get_fat_entry(vol, cluster);
		uint64_t base = fat32_cluster_lba(vol, cluster);

		for (uint8_t s = 0; s < vol->spc; s++) {
			uint64_t lba = base + s;
			if (read_sector(vol->dev, (uint64_t)vol->part_lba + lba, sec) != 0) return 1;
			for (uint16_t off = 0; off < FAT32_BPS; off += sizeof(fat32_dir_entry_t)) {
				const fat32_dir_entry_t *e = (const fat32_dir_entry_t *)(sec + off);
				if (e->name[0] == 0x00) { out->found = 0; return 0; }
				if (e->name[0] == 0xE5) { fat32_lfn_reset(&lfn); continue; }
				if (e->attr == ATTR_LONG_NAME) { fat32_lfn_add(&lfn, sec + off); continue; }
				if (e->attr & ATTR_VOLUME_ID) { fat32_lfn_reset(&lfn); continue; }

				char short_name[13];
				fat32_short_to_long_name(e, short_name, sizeof(short_name));
				char long_name[FAT32_BPS];
				int have_lfn = fat32_lfn_build(&lfn, e->name, long_name, sizeof(long_name));
				fat32_lfn_reset(&lfn);
				const char *name = have_lfn ? long_name : short_name;
				if ((name[0] == '.' && name[1] == '\0') ||
				    (name[0] == '.' && name[1] == '.' && name[2] == '\0')) {
					continue;
				}

				out->entry = *e;
				out->lba = lba;
				out->off = off;
				out->cluster = fat32_entry_cluster(e);
				out->is_dir = (e->attr & ATTR_DIRECTORY) != 0;
				out->found = 1;
				return 0;
			}
		}
		if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) { out->found = 0; return 0; }
		cluster = next;
	}
	out->found = 0;
	return 0;
}

static int fat32_clear_dir_cluster(fat32_volume_t *vol, uint32_t dir_cluster)
{
	for (;;) {
		fat32_dir_slot_t slot;
		if (fat32_dir_next_entry(vol, dir_cluster, &slot) != 0) return 1;
		if (!slot.found) return 0;

		if (slot.is_dir) {
			if (slot.cluster >= 2 && slot.cluster != dir_cluster) {
				if (fat32_clear_dir_cluster(vol, slot.cluster) != 0) return 1;
			}
		}

		if (fat32_delete_dir_entry(vol, dir_cluster, slot.lba, slot.off) != 0) return 1;
		if (slot.cluster >= 2 && slot.cluster != dir_cluster && slot.cluster != vol->root_cluster) {
			if (fat32_free_chain(vol, slot.cluster) != 0) return 1;
		}
	}
}

int fat32_remove_dir(const char *path)
{
	fat32_volume_t *vol = fat32_active_vol();
	if (!vol) return 1;

	const char *comp[FAT32_MAX_PATH_DEPTH];
	size_t comp_len[FAT32_MAX_PATH_DEPTH];
	int comp_count = 0;
	if (!fat32_parse_path(path, comp, comp_len, &comp_count) || comp_count == 0) {
		return 1;
	}

	fat32_lookup_t found;
	if (!fat32_resolve_path(vol, comp, comp_len, comp_count, &found)) return 1;
	if (!found.found) return 1;
	if (!(found.entry.attr & ATTR_DIRECTORY) || (found.entry.attr & ATTR_VOLUME_ID)) return 1;

	uint32_t dir_cluster = fat32_entry_cluster(&found.entry);
	if (dir_cluster < 2 || dir_cluster == vol->root_cluster) return 1;

	if (fat32_clear_dir_cluster(vol, dir_cluster) != 0) return 1;
	if (fat32_delete_dir_entry(vol, found.parent_cluster, found.dir_lba, found.dir_off) != 0) return 1;
	if (fat32_free_chain(vol, dir_cluster) != 0) return 1;
	return 0;
}

struct fat32_dir {
	fat32_volume_t *vol;
	uint32_t cluster;
	uint32_t cidx;
	uint8_t sector;
	uint16_t off;
	fat32_lfn_t lfn;
	uint8_t sec[FAT32_BPS];
	int sec_loaded;
	int ended;
	/* one-entry lookahead for getdents64 buffer-full case */
	int has_pending;
	char pending_name[256];
	uint8_t pending_attr;
	uint32_t pending_size;
};

fat32_dir_t *fat32_opendir(const char *path)
{
	fat32_volume_t *vol = fat32_active_vol();
	if (!vol) return NULL;

	const char *comp[FAT32_MAX_PATH_DEPTH];
	size_t comp_len[FAT32_MAX_PATH_DEPTH];
	int comp_count = 0;
	if (!fat32_parse_path(path, comp, comp_len, &comp_count)) return NULL;

	uint32_t dir_cluster = vol->root_cluster;
	if (comp_count > 0) {
		fat32_lookup_t res;
		if (!fat32_resolve_path(vol, comp, comp_len, comp_count, &res)) return NULL;
		if (!res.found || !(res.entry.attr & ATTR_DIRECTORY)) return NULL;
		dir_cluster = fat32_entry_cluster(&res.entry);
		if (dir_cluster < 2) return NULL;
	}

	fat32_dir_t *d = (fat32_dir_t *)kalloc(sizeof(*d));
	if (!d) return NULL;
	fat32_memset(d, 0, sizeof(*d));
	d->vol = vol;
	d->cluster = dir_cluster;
	d->cidx = 0;
	d->sector = 0;
	d->off = 0;
	fat32_lfn_reset(&d->lfn);
	d->sec_loaded = 0;
	d->ended = 0;
	return d;
}

static int fat32_readdir_next(fat32_dir_t *d, char *name, size_t name_cap, uint8_t *attr, uint32_t *size)
{
	if (!d || d->ended) return 0;
	fat32_volume_t *vol = d->vol;

	while (d->cidx < vol->total_clusters) {
		if (d->cluster < 2 || d->cluster >= vol->total_clusters + 2) { d->ended = 1; return -1; }
		if (!d->sec_loaded) {
			uint64_t lba = fat32_cluster_lba(vol, d->cluster) + d->sector;
			if (read_sector(vol->dev, (uint64_t)vol->part_lba + lba, d->sec) != 0) { d->ended = 1; return -1; }
			d->sec_loaded = 1;
		}

		while (d->off < FAT32_BPS) {
			const fat32_dir_entry_t *e = (const fat32_dir_entry_t *)(d->sec + d->off);
			d->off += sizeof(fat32_dir_entry_t);

			if (e->name[0] == 0x00) { d->ended = 1; return 0; }
			if (e->name[0] == 0xE5) { fat32_lfn_reset(&d->lfn); continue; }
			if (e->attr == ATTR_LONG_NAME) { fat32_lfn_add(&d->lfn, d->sec + d->off - sizeof(fat32_dir_entry_t)); continue; }
			if (e->attr & ATTR_VOLUME_ID) { fat32_lfn_reset(&d->lfn); continue; }

			char short_name[13];
			fat32_short_to_long_name(e, short_name, sizeof(short_name));
			char long_name[FAT32_BPS];
			int have_lfn = fat32_lfn_build(&d->lfn, e->name, long_name, sizeof(long_name));
			fat32_lfn_reset(&d->lfn);
			const char *nm = have_lfn ? long_name : short_name;
			if ((nm[0] == '.' && nm[1] == '\0') ||
			    (nm[0] == '.' && nm[1] == '.' && nm[2] == '\0')) {
				continue;
			}

			if (name && name_cap) {
				size_t n = 0;
				while (nm[n] && n + 1 < name_cap) { name[n] = nm[n]; n++; }
				name[n] = '\0';
			}
			if (attr) *attr = e->attr;
			if (size) *size = fat32_read_le32((const uint8_t *)&e->file_size);
			return 1;
		}

		d->off = 0;
		d->sec_loaded = 0;
		d->sector++;
		if (d->sector >= vol->spc) {
			d->sector = 0;
			uint32_t next = fat32_get_fat_entry(vol, d->cluster);
			if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) { d->ended = 1; return 0; }
			d->cluster = next;
			d->cidx++;
		}
	}

	d->ended = 1;
	return 0;
}

int fat32_readdir(fat32_dir_t *d, char *name, size_t name_cap, uint8_t *attr, uint32_t *size)
{
	if (!d) return -1;
	if (d->has_pending) {
		if (name && name_cap) {
			size_t n = 0;
			while (d->pending_name[n] && n + 1 < name_cap) { name[n] = d->pending_name[n]; n++; }
			name[n] = '\0';
		}
		if (attr) *attr = d->pending_attr;
		if (size) *size = d->pending_size;
		d->has_pending = 0;
		return 1;
	}
	return fat32_readdir_next(d, name, name_cap, attr, size);
}

void fat32_readdir_unget(fat32_dir_t *d, const char *name, uint8_t attr, uint32_t size)
{
	if (!d || d->has_pending) return;
	size_t n = 0;
	while (name && name[n] && n + 1 < sizeof(d->pending_name)) { d->pending_name[n] = name[n]; n++; }
	d->pending_name[n] = '\0';
	d->pending_attr = attr;
	d->pending_size = size;
	d->has_pending = 1;
}

void fat32_closedir(fat32_dir_t *d)
{
	if (d) kfree(d);
}

int list_dir(const char *path, FILE *out)
{
	if (!out) out = stdio_stream;
	if (!out) return 1;
	fat32_volume_t *vol = fat32_active_vol();
	if (!vol) return 1;

	const char *comp[FAT32_MAX_PATH_DEPTH];
	size_t comp_len[FAT32_MAX_PATH_DEPTH];
	int comp_count = 0;
	if (!fat32_parse_path(path, comp, comp_len, &comp_count)) return 1;

	uint32_t dir_cluster = vol->root_cluster;
	if (comp_count > 0) {
		fat32_lookup_t res;
		if (!fat32_resolve_path(vol, comp, comp_len, comp_count, &res)) return 1;
		if (!res.found || !(res.entry.attr & ATTR_DIRECTORY)) return 1;
		dir_cluster = fat32_entry_cluster(&res.entry);
		if (dir_cluster < 2) return 1;
	}

	uint8_t sec[FAT32_BPS];
	fat32_lfn_t lfn;
	fat32_lfn_reset(&lfn);
	uint32_t cluster = dir_cluster;
	for (uint32_t cidx = 0; cidx < vol->total_clusters; cidx++) {
		if (cluster < 2 || cluster >= vol->total_clusters + 2) return 1;
		uint32_t next = fat32_get_fat_entry(vol, cluster);
		uint64_t base = fat32_cluster_lba(vol, cluster);
		for (uint8_t s = 0; s < vol->spc; s++) {
			if (read_sector(vol->dev, (uint64_t)vol->part_lba + base + s, sec) != 0) return 1;
			for (uint16_t off = 0; off < FAT32_BPS; off += sizeof(fat32_dir_entry_t)) {
				const fat32_dir_entry_t *e = (const fat32_dir_entry_t *)(sec + off);
				if (e->name[0] == 0x00) return 0;
				if (e->name[0] == 0xE5) {
					fat32_lfn_reset(&lfn);
					continue;
				}
				if (e->attr == ATTR_LONG_NAME) {
					fat32_lfn_add(&lfn, sec + off);
					continue;
				}
				if (e->attr & ATTR_VOLUME_ID) {
					fat32_lfn_reset(&lfn);
					continue;
				}

				char short_name[13];
				fat32_short_to_long_name(e, short_name, sizeof(short_name));
				char long_name[FAT32_BPS];
				int have_lfn = fat32_lfn_build(&lfn, e->name, long_name, sizeof(long_name));
				fat32_lfn_reset(&lfn);
				const char *name = have_lfn ? long_name : short_name;
				if ((name[0] == '.' && name[1] == '\0') ||
				    (name[0] == '.' && name[1] == '.' && name[2] == '\0')) {
					continue;
				}
				int is_dir = (e->attr & ATTR_DIRECTORY) != 0;
				fprintf(out, "%-28s %10d %s\n", name,
				        (uint32_t)fat32_read_le32((const uint8_t *)&e->file_size),
				        is_dir ? "<DIR>" : "");
			}
		}
		if (next < 2 || next >= FAT_CLUSTER_EOC_MIN) return 0;
		cluster = next;
	}
	return 0;
}
