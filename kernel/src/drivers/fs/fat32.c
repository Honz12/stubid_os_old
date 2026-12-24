#include "fat32.h"
//#include "../../libs/stdio.h"
//#include "../../libs/types.h"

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
	/* Approximate FAT size in sectors for 4-byte entries (512 / 4 = 128 entries/sector) */
	uint32_t data_sectors = total_sectors > reserved ? (total_sectors - reserved) : 0;
	uint32_t numerator = data_sectors + (uint32_t)(128U * num_fats * spc) - 1U;
	uint32_t denom = (uint32_t)(128U * spc) + num_fats;
	uint32_t spf = numerator / denom;
	return spf == 0 ? 1U : spf;
}

static int fat32_zero_range(struct block_dev *dev, uint64_t start_lba, uint64_t count)
{
	uint8_t zero[512];
	fat32_memset(zero, 0, sizeof(zero));

	for (uint64_t i = 0; i < count; i++) {
		int rc = write_sector(dev, start_lba + i, zero);
		if (rc != 0) {
			return rc;
		}
	}
	return 0;
}

int fat32_format_disk(struct block_dev *dev, uint32_t total_sectors, const char *label)
{
	if (!dev || !dev->present || total_sectors < 256U) {
		return -1;
	}
	if (dev->sector_size != 0 && dev->sector_size != 512U) {
		return -1;
	}

	const uint16_t bps = 512;
	const uint8_t spc = fat32_pick_spc(total_sectors);
	const uint16_t reserved = 32;
	const uint8_t num_fats = 2;
	const uint16_t fsinfo_sec = 1;
	const uint16_t backup_sec = 6;
	const uint32_t root_cluster = 2;
	const uint32_t spf = fat32_calc_spf(total_sectors, reserved, num_fats, spc);

	uint32_t first_data_sector = (uint32_t)reserved + ((uint32_t)num_fats * spf);
	if (total_sectors <= first_data_sector + spc) {
		return -2;
	}

	uint32_t data_sectors = total_sectors - first_data_sector;
	uint32_t total_clusters = data_sectors / spc;
	uint32_t free_clusters = total_clusters > 1U ? (total_clusters - 1U) : 0U;

	/* 1. Build BPB / Boot Sector */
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
	bpb.hidden_sectors = 0;
	bpb.total_sectors_32 = total_sectors;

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
			bpb.volume_label[i] = (uint8_t)label[i];
			i++;
		}
	} else {
		fat32_memcpy(bpb.volume_label, "NO NAME    ", 11);
	}
	fat32_memcpy(bpb.fs_type, "FAT32   ", 8);
	bpb.boot_signature = 0xAA55;

	int rc = write_sector(dev, 0, &bpb);
	if (rc != 0) {
		return rc;
	}

	/* 2. Build FSInfo sector */
	uint8_t fsinfo[512];
	fat32_memset(fsinfo, 0, sizeof(fsinfo));
	*(uint32_t *)&fsinfo[0x000] = 0x41615252U;
	*(uint32_t *)&fsinfo[0x1E4] = 0x61417272U;
	*(uint32_t *)&fsinfo[0x1E8] = free_clusters;
	*(uint32_t *)&fsinfo[0x1EC] = 3U; /* next free cluster hint */
	*(uint32_t *)&fsinfo[0x1FC] = 0xAA550000U;

	rc = write_sector(dev, fsinfo_sec, fsinfo);
	if (rc != 0) {
		return rc;
	}

	/* Zero remaining reserved sectors, then write backup boot sector */
	if (reserved > 2U) {
		rc = fat32_zero_range(dev, 2U, (uint64_t)(reserved - 2U));
		if (rc != 0) {
			return rc;
		}
	}
	if (backup_sec < reserved) {
		rc = write_sector(dev, backup_sec, &bpb);
		if (rc != 0) {
			return rc;
		}
	}

	/* 3. Initialize both FATs (cluster 0, 1, and root_cluster = 2) */
	uint32_t fat_first_sector[512 / 4];
	fat32_memset(fat_first_sector, 0, sizeof(fat_first_sector));
	fat_first_sector[0] = 0x0FFFFFF8U;
	fat_first_sector[1] = 0x0FFFFFFFU;
	fat_first_sector[root_cluster] = 0x0FFFFFFFU;

	for (uint8_t f = 0; f < num_fats; f++) {
		uint64_t fat_start = (uint64_t)reserved + ((uint64_t)f * spf);
		rc = write_sector(dev, fat_start, fat_first_sector);
		if (rc != 0) {
			return rc;
		}
		if (spf > 1U) {
			rc = fat32_zero_range(dev, fat_start + 1U, (uint64_t)(spf - 1U));
			if (rc != 0) {
				return rc;
			}
		}
	}

	/* 4. Zero root directory cluster */
	rc = fat32_zero_range(dev, first_data_sector, spc);
	if (rc != 0) {
		return rc;
	}

	return 0;
}

