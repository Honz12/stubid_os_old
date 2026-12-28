#include "ext2.h"
#include "../../hardware/kalloc.h"
#include "../../hardware/time.h"
#include "../../libs/stdio.h"
#include "../../libs/string.h"

#define EXT2_BPS                  512u
#define EXT2_SB_MAGIC             0xEF53u
#define EXT2_FEATURE_INCOMPAT_FILETYPE 0x0002u
#define EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER 0x0001u
#define EXT2_FEATURE_RO_COMPAT_LARGE_FILE   0x0002u
#define EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER 0x0001u
#define EXT2_FEATURE_RO_COMPAT_LARGE_FILE   0x0002u

#define EXT2_S_IFMT               0xF000u
#define EXT2_S_IFREG              0x8000u
#define EXT2_S_IFDIR              0x4000u
#define EXT2_S_IFLNK              0xA000u

#define EXT2_FT_UNKNOWN           0
#define EXT2_FT_REG_FILE          1
#define EXT2_FT_DIR               2
#define EXT2_FT_SYMLINK           7

#define EXT2_MAX_PATH_DEPTH       32
#define EXT2_MAX_COMP_LEN         256
#define EXT2_MAX_SYMLINK_DEPTH    4

/* Superblock offsets */
#define SB_INODES_COUNT           0x00
#define SB_BLOCKS_COUNT           0x04
#define SB_R_BLOCKS_COUNT         0x08
#define SB_FREE_BLOCKS_COUNT      0x0C
#define SB_FREE_INODES_COUNT      0x10
#define SB_FIRST_DATA_BLOCK       0x14
#define SB_LOG_BLOCK_SIZE         0x18
#define SB_LOG_FRAG_SIZE          0x1C
#define SB_BLOCKS_PER_GROUP       0x20
#define SB_FRAGS_PER_GROUP        0x24
#define SB_INODES_PER_GROUP       0x28
#define SB_MAGIC                  0x38
#define SB_STATE                  0x3A
#define SB_ERRORS                 0x3C
#define SB_REV_LEVEL              0x4C
#define SB_FIRST_INO              0x54
#define SB_INODE_SIZE             0x58
#define SB_BLOCK_GROUP_NR         0x5A
#define SB_FEATURE_COMPAT         0x5C
#define SB_FEATURE_INCOMPAT       0x60
#define SB_FEATURE_RO_COMPAT      0x64
#define SB_VOLUME_NAME            0x78

/* Group descriptor offsets (32-byte ext2 descriptor) */
#define GD_BLOCK_BITMAP           0x00
#define GD_INODE_BITMAP           0x04
#define GD_INODE_TABLE            0x08
#define GD_FREE_BLOCKS_COUNT      0x0C
#define GD_FREE_INODES_COUNT      0x0E
#define GD_USED_DIRS_COUNT        0x10
#define GD_SIZE                   32u

/* Inode offsets */
#define IN_MODE                   0x00
#define IN_SIZE_LO                0x04
#define IN_ATIME                  0x08
#define IN_MTIME                  0x0C
#define IN_CTIME                  0x10
#define IN_DTIME                  0x14
#define IN_GID                    0x18
#define IN_LINKS_COUNT            0x1A
#define IN_BLOCKS_LO              0x1C
#define IN_FLAGS                  0x20
#define IN_BLOCK                  0x28
#define IN_SIZE_HIGH              0x6C

#define IN_DIRECT_BLOCKS          12

typedef struct {
	struct block_dev *dev;
	uint32_t part_lba;
	uint32_t block_size;
	uint32_t sb_blk;           /* fs block containing the superblock */
	uint32_t sb_off;           /* superblock offset inside sb_blk */
	uint32_t gdt_blk;          /* first fs block of group descriptors */
	uint32_t desc_blocks;
	uint32_t blocks_count;
	uint32_t inodes_count;
	uint32_t first_data_block;
	uint32_t blocks_per_group;
	uint32_t inodes_per_group;
	uint32_t group_count;
	uint32_t inode_size;
	uint32_t features_incompat;
	uint8_t *sb_block;         /* block_size bytes */
	uint8_t *gdt;              /* desc_blocks * block_size */
	uint8_t *itable_buf;       /* one-block cache for inode table reads */
	uint32_t itable_blk;
	int itable_valid;
} ext2_volume_t;

static ext2_volume_t ext2_vol;

static int ext2_read_inode(ext2_volume_t *vol, uint32_t ino, uint8_t *out);
static uint32_t ext2_inode_mode(const uint8_t *in);

static void e_memset(void *dst, int val, uint64_t len)
{
	uint8_t *p = (uint8_t *)dst;
	for (uint64_t i = 0; i < len; i++) p[i] = (uint8_t)val;
	return (void)dst;
}

static void e_memcpy(void *dst, const void *src, uint64_t len)
{
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	for (uint64_t i = 0; i < len; i++) d[i] = s[i];
}

static int e_memcmp(const void *a, const void *b, uint64_t len)
{
	const uint8_t *x = (const uint8_t *)a;
	const uint8_t *y = (const uint8_t *)b;
	for (uint64_t i = 0; i < len; i++) {
		if (x[i] != y[i]) return (int)x[i] - (int)y[i];
	}
	return 0;
}

static size_t e_strlen(const char *s)
{
	size_t n = 0;
	while (s[n]) n++;
	return n;
}

static uint16_t e_le16(const uint8_t *p)
{
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t e_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void e_put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void e_put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
	p[2] = (uint8_t)((v >> 16) & 0xFF);
	p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint32_t sb32(const ext2_volume_t *vol, uint32_t off)
{
	return e_le32(vol->sb_block + vol->sb_off + off);
}

static void sb_set32(ext2_volume_t *vol, uint32_t off, uint32_t v)
{
	e_put32(vol->sb_block + vol->sb_off + off, v);
}

static int ext2_read_block(const ext2_volume_t *vol, uint32_t blk, uint8_t *out)
{
	uint32_t spb = vol->block_size / EXT2_BPS;
	for (uint32_t s = 0; s < spb; s++) {
		uint64_t lba = (uint64_t)vol->part_lba + (uint64_t)blk * spb + s;
		if (read_sector(vol->dev, lba, out + (size_t)s * EXT2_BPS) != 0) return 1;
	}
	return 0;
}

static int ext2_write_block(const ext2_volume_t *vol, uint32_t blk, const uint8_t *in)
{
	uint32_t spb = vol->block_size / EXT2_BPS;
	for (uint32_t s = 0; s < spb; s++) {
		uint64_t lba = (uint64_t)vol->part_lba + (uint64_t)blk * spb + s;
		if (write_sector(vol->dev, lba, in + (size_t)s * EXT2_BPS) != 0) return 1;
	}
	return 0;
}

static uint8_t *ext2_gd(const ext2_volume_t *vol, uint32_t group)
{
	if (group >= vol->group_count) return NULL;
	return vol->gdt + (size_t)group * GD_SIZE;
}

static int ext2_sync_gd(ext2_volume_t *vol, uint32_t group)
{
	uint32_t idx = ((size_t)group * GD_SIZE) / vol->block_size;
	return ext2_write_block(vol, vol->gdt_blk + idx,
	                        vol->gdt + (size_t)idx * vol->block_size);
}

static int is_power_of(uint32_t n, uint32_t base)
{
	if (n < base) return 0;
	while (n % base == 0) n /= base;
	return n == 1;
}

/* sparse_super backup groups: 1 and powers of 3, 5 and 7 */
static int ext2_is_sparse_backup(uint32_t g)
{
	return g == 1 || is_power_of(g, 3) || is_power_of(g, 5) || is_power_of(g, 7);
}

static int ext2_sync_sb(ext2_volume_t *vol)
{
	if (ext2_write_block(vol, vol->sb_blk, vol->sb_block) != 0) return 1;

	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!buf) return 1;
	for (uint32_t g = 1; g < vol->group_count; g++) {
		if (!ext2_is_sparse_backup(g)) continue;
		uint32_t blk = vol->first_data_block + g * vol->blocks_per_group;
		e_memset(buf, 0, vol->block_size);
		e_memcpy(buf, vol->sb_block + vol->sb_off, 1024);
		if (ext2_write_block(vol, blk, buf) != 0) {
			kfree(buf);
			return 1;
		}
		for (uint32_t d = 0; d < vol->desc_blocks; d++) {
			if (ext2_write_block(vol, blk + 1 + d,
			                     vol->gdt + (size_t)d * vol->block_size) != 0) {
				kfree(buf);
				return 1;
			}
		}
	}
	kfree(buf);
	return 0;
}

/* ------------------------------------------------------------------ */
/* Geometry detection and mount                                         */
/* ------------------------------------------------------------------ */

static int ext2_parse_sb(const uint8_t *sb, ext2_volume_t *out)
{
	if (e_le16(sb + SB_MAGIC) != EXT2_SB_MAGIC) return 1;

	uint32_t log_bs = e_le32(sb + SB_LOG_BLOCK_SIZE);
	if (log_bs > 2) return 1;
	uint32_t bs = 1024u << log_bs;
	uint32_t first_data = (bs == 1024) ? 1u : 0u;
	if (e_le32(sb + SB_FIRST_DATA_BLOCK) != first_data) return 1;

	uint32_t inodes = e_le32(sb + SB_INODES_COUNT);
	uint32_t blocks = e_le32(sb + SB_BLOCKS_COUNT);
	uint32_t bpg = e_le32(sb + SB_BLOCKS_PER_GROUP);
	uint32_t ipg = e_le32(sb + SB_INODES_PER_GROUP);
	uint32_t rev = e_le32(sb + SB_REV_LEVEL);
	uint32_t incompat = e_le32(sb + SB_FEATURE_INCOMPAT);
	uint32_t ro_compat = e_le32(sb + SB_FEATURE_RO_COMPAT);

	/* Only classic ext2 with filetype, sparse_super and large_file
	 * (as produced by mkfs.ext2 -t ext2); no extents, journal, 64-bit,
	 * flex_bg, metadata checksums or uninit_bg. */
	if (incompat & ~EXT2_FEATURE_INCOMPAT_FILETYPE) return 1;
	if (ro_compat & ~0x0003u) return 1;
	if (rev > 1) return 1;
	if (bpg == 0 || ipg == 0 || ipg > bs * 8) return 1;
	if (inodes < EXT2_LOST_FOUND_INO || blocks <= first_data) return 1;

	uint32_t inode_size = (rev == 0) ? 128u : e_le16(sb + SB_INODE_SIZE);
	if (inode_size < 128 || inode_size > bs ||
	    (inode_size & (inode_size - 1)) != 0) return 1;

	uint32_t group_count = (blocks - first_data + bpg - 1) / bpg;
	uint32_t desc_blocks = (group_count * GD_SIZE + bs - 1) / bs;
	if (group_count == 0 || group_count > 4096 || desc_blocks > 128) return 1;

	e_memset(out, 0, sizeof(*out));
	out->block_size = bs;
	out->sb_blk = first_data;
	out->sb_off = (bs == 1024) ? 0u : 1024u;
	out->gdt_blk = first_data + 1;
	out->desc_blocks = desc_blocks;
	out->blocks_count = blocks;
	out->inodes_count = inodes;
	out->first_data_block = first_data;
	out->blocks_per_group = bpg;
	out->inodes_per_group = ipg;
	out->group_count = group_count;
	out->inode_size = inode_size;
	out->features_incompat = incompat;
	return 0;
}

static int ext2_find_part(struct block_dev *dev, uint32_t *out_lba)
{
	uint8_t sec[EXT2_BPS];
	uint8_t sbsec[EXT2_BPS];

	if (read_sector(dev, 0, sec) != 0) return 1;
	if (e_le16(sec + 0x1FE) == 0xAA55) {
		for (int i = 0; i < 4; i++) {
			uint32_t off = 446u + (uint32_t)i * 16u;
			uint8_t type = sec[off + 4];
			uint32_t lba = e_le32(sec + off + 8);
			if (type != 0x83 || lba == 0) continue;
			if (read_sector(dev, (uint64_t)lba + 2, sbsec) != 0) continue;
			if (e_le16(sbsec + SB_MAGIC) == EXT2_SB_MAGIC) {
				*out_lba = lba;
				return 0;
			}
		}
	}
	/* Superfloppy (no MBR): the superblock always starts at byte 1024,
	 * which is LBA 2. */
	if (read_sector(dev, 2, sbsec) == 0 &&
	    e_le16(sbsec + SB_MAGIC) == EXT2_SB_MAGIC) {
		*out_lba = 0;
		return 0;
	}
	return 1;
}

static void ext2_unmount(ext2_volume_t *vol)
{
	if (vol->sb_block) kfree(vol->sb_block);
	if (vol->gdt) kfree(vol->gdt);
	if (vol->itable_buf) kfree(vol->itable_buf);
	e_memset(vol, 0, sizeof(*vol));
}

static int ext2_load_volume(ext2_volume_t *vol, struct block_dev *dev)
{
	uint32_t part_lba;
	if (!dev || !dev->present) return 1;
	if (dev->sector_size != 0 && dev->sector_size != EXT2_BPS) return 1;
	if (ext2_find_part(dev, &part_lba) != 0) return 1;

	uint8_t sbsec[EXT2_BPS];
	if (read_sector(dev, (uint64_t)part_lba + 2, sbsec) != 0) return 1;

	ext2_volume_t cand;
	if (ext2_parse_sb(sbsec, &cand) != 0) return 1;
	cand.dev = dev;
	cand.part_lba = part_lba;

	cand.sb_block = (uint8_t *)kalloc(cand.block_size);
	cand.gdt = (uint8_t *)kalloc((size_t)cand.desc_blocks * cand.block_size);
	cand.itable_buf = (uint8_t *)kalloc(cand.block_size);
	if (!cand.sb_block || !cand.gdt || !cand.itable_buf) {
		if (cand.sb_block) kfree(cand.sb_block);
		if (cand.gdt) kfree(cand.gdt);
		if (cand.itable_buf) kfree(cand.itable_buf);
		return 1;
	}
	if (ext2_read_block(&cand, cand.sb_blk, cand.sb_block) != 0 ||
	    ext2_read_block(&cand, cand.gdt_blk, cand.gdt) != 0) {
		kfree(cand.sb_block);
		kfree(cand.gdt);
		kfree(cand.itable_buf);
		return 1;
	}
	/* Verify the root inode is a directory before accepting the volume. */
	uint8_t root[256];
	if (cand.inode_size > sizeof(root)) {
		kfree(cand.sb_block);
		kfree(cand.gdt);
		kfree(cand.itable_buf);
		return 1;
	}
	if (ext2_read_inode(&cand, EXT2_ROOT_INO, root) != 0 ||
	    (ext2_inode_mode(root) & EXT2_S_IFMT) != EXT2_S_IFDIR) {
		kfree(cand.sb_block);
		kfree(cand.gdt);
		kfree(cand.itable_buf);
		return 1;
	}
	ext2_unmount(vol);
	*vol = cand;
	return 0;
}

int ext2_mount(struct block_dev *dev)
{
	return ext2_load_volume(&ext2_vol, dev);
}

static ext2_volume_t *ext2_active_vol(void)
{
	if (ext2_vol.dev && ext2_vol.dev->present && ext2_vol.sb_block) {
		return &ext2_vol;
	}
	struct block_dev *disk = block_get_data_partition();
	if (!disk || !disk->present) return NULL;
	if (ext2_load_volume(&ext2_vol, disk) != 0) return NULL;
	return &ext2_vol;
}

int ext2_volume_label(struct block_dev *dev, char *out, size_t cap)
{
	if (!dev || !dev->present || !out || cap == 0) return 1;
	uint32_t part_lba;
	if (ext2_find_part(dev, &part_lba) != 0) return 1;
	uint8_t sec[EXT2_BPS];
	if (read_sector(dev, (uint64_t)part_lba + 2, sec) != 0) return 1;
	if (e_le16(sec + SB_MAGIC) != EXT2_SB_MAGIC) return 1;
	if (e_le32(sec + SB_REV_LEVEL) == 0) return 1;

	const uint8_t *label = sec + SB_VOLUME_NAME;
	size_t len = 0;
	while (len < 16 && label[len] && label[len] != ' ') len++;
	if (len == 0 || len >= cap) return 1;
	e_memcpy(out, label, len);
	out[len] = '\0';
	return 0;
}

/* ------------------------------------------------------------------ */
/* Bitmaps, inode table, and block allocation                           */
/* ------------------------------------------------------------------ */

static int ext2_inode_location(const ext2_volume_t *vol, uint32_t ino,
                               uint32_t *out_blk, uint32_t *out_off)
{
	if (ino < 1 || ino > vol->inodes_count) return 1;
	uint32_t group = (ino - 1) / vol->inodes_per_group;
	uint32_t index = (ino - 1) % vol->inodes_per_group;
	const uint8_t *gd = ext2_gd(vol, group);
	if (!gd) return 1;
	uint32_t table = e_le32(gd + GD_INODE_TABLE);
	uint64_t byte_off = (uint64_t)index * vol->inode_size;
	*out_blk = table + (uint32_t)(byte_off / vol->block_size);
	*out_off = (uint32_t)(byte_off % vol->block_size);
	return 0;
}

static int ext2_read_inode(ext2_volume_t *vol, uint32_t ino, uint8_t *out)
{
	uint32_t blk, off;
	if (ext2_inode_location(vol, ino, &blk, &off) != 0) return 1;
	if (!vol->itable_valid || vol->itable_blk != blk) {
		if (ext2_read_block(vol, blk, vol->itable_buf) != 0) return 1;
		vol->itable_blk = blk;
		vol->itable_valid = 1;
	}
	e_memcpy(out, vol->itable_buf + off, vol->inode_size);
	return 0;
}

static int ext2_write_inode(ext2_volume_t *vol, uint32_t ino, const uint8_t *in)
{
	uint32_t blk, off;
	if (ext2_inode_location(vol, ino, &blk, &off) != 0) return 1;
	if (!vol->itable_valid || vol->itable_blk != blk) {
		if (ext2_read_block(vol, blk, vol->itable_buf) != 0) return 1;
		vol->itable_blk = blk;
		vol->itable_valid = 1;
	}
	e_memcpy(vol->itable_buf + off, in, vol->inode_size);
	return ext2_write_block(vol, blk, vol->itable_buf);
}

static uint32_t ext2_inode_mode(const uint8_t *in)
{
	return e_le16(in + IN_MODE);
}

static uint64_t ext2_inode_size(const uint8_t *in)
{
	return (uint64_t)e_le32(in + IN_SIZE_LO) |
	       ((uint64_t)e_le32(in + IN_SIZE_HIGH) << 32);
}

static void ext2_inode_set_size(uint8_t *in, uint64_t size)
{
	e_put32(in + IN_SIZE_LO, (uint32_t)size);
	e_put32(in + IN_SIZE_HIGH, (uint32_t)(size >> 32));
}

static void ext2_inode_touch(uint8_t *in)
{
	uint32_t now = (uint32_t)time_now_seconds();
	e_put32(in + IN_MTIME, now);
	e_put32(in + IN_CTIME, now);
}

static int ext2_bitmap_load(const ext2_volume_t *vol, const uint8_t *gd,
                            int is_inode, uint8_t *buf)
{
	uint32_t blk = e_le32(gd + (is_inode ? GD_INODE_BITMAP : GD_BLOCK_BITMAP));
	if (blk < vol->first_data_block || blk >= vol->blocks_count) return 1;
	return ext2_read_block(vol, blk, buf);
}

static int ext2_bitmap_store(const ext2_volume_t *vol, const uint8_t *gd,
                             int is_inode, const uint8_t *buf)
{
	uint32_t blk = e_le32(gd + (is_inode ? GD_INODE_BITMAP : GD_BLOCK_BITMAP));
	return ext2_write_block(vol, blk, buf);
}

static int ext2_alloc_block(ext2_volume_t *vol, uint32_t *out)
{
	uint32_t total_bits = vol->block_size * 8;
	for (uint32_t g = 0; g < vol->group_count; g++) {
		uint8_t *gd = ext2_gd(vol, g);
		if (!gd || e_le16(gd + GD_FREE_BLOCKS_COUNT) == 0) continue;

		uint8_t *bmp = (uint8_t *)kalloc(vol->block_size);
		if (!bmp) return 1;
		if (ext2_bitmap_load(vol, gd, 0, bmp) != 0) {
			kfree(bmp);
			return 1;
		}
		uint32_t base = vol->first_data_block + g * vol->blocks_per_group;
		uint32_t limit = vol->blocks_per_group;
		if (base + limit > vol->blocks_count) limit = vol->blocks_count - base;
		if (limit > total_bits) limit = total_bits;

		int found = 0;
		for (uint32_t bit = 0; bit < limit; bit++) {
			uint8_t mask = (uint8_t)(1u << (bit & 7u));
			if (bmp[bit / 8] & mask) continue;
			bmp[bit / 8] |= mask;
			*out = base + bit;
			found = 1;
			break;
		}
		if (!found) {
			kfree(bmp);
			continue;
		}
		if (ext2_bitmap_store(vol, gd, 0, bmp) != 0) {
			kfree(bmp);
			return 1;
		}
		kfree(bmp);

		uint8_t *zero = (uint8_t *)kalloc(vol->block_size);
		if (!zero) return 1;
		e_memset(zero, 0, vol->block_size);
		int zrc = ext2_write_block(vol, *out, zero);
		kfree(zero);
		if (zrc != 0) return 1;

		e_put16(gd + GD_FREE_BLOCKS_COUNT,
		        (uint16_t)(e_le16(gd + GD_FREE_BLOCKS_COUNT) - 1));
		sb_set32(vol, SB_FREE_BLOCKS_COUNT, sb32(vol, SB_FREE_BLOCKS_COUNT) - 1);
		if (ext2_sync_gd(vol, g) != 0 || ext2_sync_sb(vol) != 0) return 1;
		return 0;
	}
	return 1;
}

static int ext2_free_block(ext2_volume_t *vol, uint32_t blk)
{
	if (blk < vol->first_data_block || blk >= vol->blocks_count) return 1;
	uint32_t rel = blk - vol->first_data_block;
	uint32_t g = rel / vol->blocks_per_group;
	uint32_t bit = rel % vol->blocks_per_group;
	if (g >= vol->group_count || bit >= vol->block_size * 8) return 1;
	uint8_t *gd = ext2_gd(vol, g);
	if (!gd) return 1;

	uint8_t *bmp = (uint8_t *)kalloc(vol->block_size);
	if (!bmp) return 1;
	if (ext2_bitmap_load(vol, gd, 0, bmp) != 0) {
		kfree(bmp);
		return 1;
	}
	uint8_t mask = (uint8_t)(1u << (bit & 7u));
	if (!(bmp[bit / 8] & mask)) {
		kfree(bmp);
		return 1;
	}
	bmp[bit / 8] &= (uint8_t)~mask;
	int rc = ext2_bitmap_store(vol, gd, 0, bmp);
	kfree(bmp);
	if (rc != 0) return 1;

	e_put16(gd + GD_FREE_BLOCKS_COUNT,
	        (uint16_t)(e_le16(gd + GD_FREE_BLOCKS_COUNT) + 1));
	sb_set32(vol, SB_FREE_BLOCKS_COUNT, sb32(vol, SB_FREE_BLOCKS_COUNT) + 1);
	return ext2_sync_gd(vol, g) == 0 && ext2_sync_sb(vol) == 0 ? 0 : 1;
}

static int ext2_alloc_inode(ext2_volume_t *vol, uint32_t *out)
{
	uint32_t total_bits = vol->block_size * 8;
	for (uint32_t g = 0; g < vol->group_count; g++) {
		uint8_t *gd = ext2_gd(vol, g);
		if (!gd || e_le16(gd + GD_FREE_INODES_COUNT) == 0) continue;

		uint8_t *bmp = (uint8_t *)kalloc(vol->block_size);
		if (!bmp) return 1;
		if (ext2_bitmap_load(vol, gd, 1, bmp) != 0) {
			kfree(bmp);
			return 1;
		}
		uint32_t limit = vol->inodes_per_group;
		if (limit > total_bits) limit = total_bits;

		int found = 0;
		for (uint32_t bit = 0; bit < limit; bit++) {
			uint8_t mask = (uint8_t)(1u << (bit & 7u));
			if (bmp[bit / 8] & mask) continue;
			bmp[bit / 8] |= mask;
			*out = g * vol->inodes_per_group + bit + 1;
			found = 1;
			break;
		}
		if (!found) {
			kfree(bmp);
			continue;
		}
		if (ext2_bitmap_store(vol, gd, 1, bmp) != 0) {
			kfree(bmp);
			return 1;
		}
		kfree(bmp);

		e_put16(gd + GD_FREE_INODES_COUNT,
		        (uint16_t)(e_le16(gd + GD_FREE_INODES_COUNT) - 1));
		sb_set32(vol, SB_FREE_INODES_COUNT, sb32(vol, SB_FREE_INODES_COUNT) - 1);
		uint8_t *blank = (uint8_t *)kalloc(vol->inode_size);
		if (!blank) return 1;
		e_memset(blank, 0, vol->inode_size);
		int rc = ext2_write_inode(vol, *out, blank);
		kfree(blank);
		if (rc != 0 || ext2_sync_gd(vol, g) != 0 || ext2_sync_sb(vol) != 0) return 1;
		return 0;
	}
	return 1;
}

static int ext2_free_inode(ext2_volume_t *vol, uint32_t ino)
{
	if (ino < EXT2_BAD_INO || ino > vol->inodes_count) return 1;
	uint32_t g = (ino - 1) / vol->inodes_per_group;
	uint32_t bit = (ino - 1) % vol->inodes_per_group;
	uint8_t *gd = ext2_gd(vol, g);
	if (!gd || bit >= vol->block_size * 8) return 1;

	uint8_t *bmp = (uint8_t *)kalloc(vol->block_size);
	if (!bmp) return 1;
	if (ext2_bitmap_load(vol, gd, 1, bmp) != 0) {
		kfree(bmp);
		return 1;
	}
	uint8_t mask = (uint8_t)(1u << (bit & 7u));
	if (!(bmp[bit / 8] & mask)) {
		kfree(bmp);
		return 1;
	}
	bmp[bit / 8] &= (uint8_t)~mask;
	int rc = ext2_bitmap_store(vol, gd, 1, bmp);
	kfree(bmp);
	if (rc != 0) return 1;

	e_put16(gd + GD_FREE_INODES_COUNT,
	        (uint16_t)(e_le16(gd + GD_FREE_INODES_COUNT) + 1));
	sb_set32(vol, SB_FREE_INODES_COUNT, sb32(vol, SB_FREE_INODES_COUNT) + 1);
	uint8_t *blank = (uint8_t *)kalloc(vol->inode_size);
	if (!blank) return 1;
	e_memset(blank, 0, vol->inode_size);
	e_put32(blank + IN_DTIME, (uint32_t)time_now_seconds());
	rc = ext2_write_inode(vol, ino, blank);
	kfree(blank);
	return rc == 0 && ext2_sync_gd(vol, g) == 0 && ext2_sync_sb(vol) == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Block mapping (direct, single, double and triple indirect)            */
/* ------------------------------------------------------------------ */

static void ext2_inode_add_blocks(const ext2_volume_t *vol, uint8_t *inode, uint32_t count)
{
	uint32_t delta = count * (vol->block_size / EXT2_BPS);
	e_put32(inode + IN_BLOCKS_LO, e_le32(inode + IN_BLOCKS_LO) + delta);
}

static uint32_t ext2_bmap(ext2_volume_t *vol, uint8_t *inode, uint32_t lblock,
                          int alloc, int *is_new)
{
	uint32_t ptrs = vol->block_size / 4;
	if (is_new) *is_new = 0;

	if (lblock < IN_DIRECT_BLOCKS) {
		uint32_t p = e_le32(inode + IN_BLOCK + lblock * 4);
		if (p == 0 && alloc) {
			if (ext2_alloc_block(vol, &p) != 0) return 0;
			e_put32(inode + IN_BLOCK + lblock * 4, p);
			ext2_inode_add_blocks(vol, inode, 1);
			if (is_new) *is_new = 1;
		}
		return p;
	}

	uint32_t rem = lblock - IN_DIRECT_BLOCKS;
	uint32_t level;
	uint32_t idx[3] = { 0, 0, 0 };
	if (rem < ptrs) {
		level = 1;
		idx[0] = rem;
	} else if ((uint64_t)rem < (uint64_t)ptrs * ptrs) {
		level = 2;
		rem -= ptrs;
		idx[0] = rem / ptrs;
		idx[1] = rem % ptrs;
	} else if ((uint64_t)rem < (uint64_t)ptrs * ptrs * ptrs) {
		level = 3;
		rem -= (uint64_t)ptrs * ptrs;
		idx[0] = rem / ((uint64_t)ptrs * ptrs);
		rem %= (uint64_t)ptrs * ptrs;
		idx[1] = rem / ptrs;
		idx[2] = rem % ptrs;
	} else {
		return 0;
	}

	uint32_t slot_off = IN_BLOCK + (IN_DIRECT_BLOCKS + level - 1) * 4;
	uint32_t cur = e_le32(inode + slot_off);
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!buf) return 0;
	int any_new = 0;

	for (int lev = (int)level; lev >= 1; lev--) {
		if (cur == 0) {
			if (!alloc) {
				kfree(buf);
				return 0;
			}
			if (ext2_alloc_block(vol, &cur) != 0) {
				kfree(buf);
				return 0;
			}
			e_put32(inode + slot_off, cur);
			ext2_inode_add_blocks(vol, inode, 1);
			any_new = 1;
			e_memset(buf, 0, vol->block_size);
		} else if (ext2_read_block(vol, cur, buf) != 0) {
			kfree(buf);
			return 0;
		}

		uint32_t at = idx[level - (uint32_t)lev] * 4;
		uint32_t next = e_le32(buf + at);
		if (lev > 1) {
			if (next == 0 && alloc) {
				if (ext2_alloc_block(vol, &next) != 0) {
					kfree(buf);
					return 0;
				}
				e_put32(buf + at, next);
				ext2_inode_add_blocks(vol, inode, 1);
				any_new = 1;
				if (ext2_write_block(vol, cur, buf) != 0) {
					kfree(buf);
					return 0;
				}
			}
			if (next == 0) {
				kfree(buf);
				return 0;
			}
			cur = next;
		} else {
			if (next == 0 && alloc) {
				if (ext2_alloc_block(vol, &next) != 0) {
					kfree(buf);
					return 0;
				}
				e_put32(buf + at, next);
				ext2_inode_add_blocks(vol, inode, 1);
				any_new = 1;
				if (ext2_write_block(vol, cur, buf) != 0) {
					kfree(buf);
					return 0;
				}
			}
			kfree(buf);
			if (is_new) *is_new = any_new;
			return next;
		}
	}
	kfree(buf);
	return 0;
}

static int ext2_free_indirect(ext2_volume_t *vol, uint32_t blk, uint32_t level);

static int ext2_free_data_or_indirect(ext2_volume_t *vol, uint32_t blk, uint32_t level)
{
	if (blk == 0) return 0;
	if (level > 1) {
		if (ext2_free_indirect(vol, blk, level) != 0) return 1;
	}
	return ext2_free_block(vol, blk);
}

static int ext2_free_indirect(ext2_volume_t *vol, uint32_t blk, uint32_t level)
{
	uint32_t ptrs = vol->block_size / 4;
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!buf) return 1;
	if (ext2_read_block(vol, blk, buf) != 0) {
		kfree(buf);
		return 1;
	}
	for (uint32_t i = 0; i < ptrs; i++) {
		uint32_t child = e_le32(buf + i * 4);
		if (child == 0) continue;
		if (ext2_free_data_or_indirect(vol, child, level - 1) != 0) {
			kfree(buf);
			return 1;
		}
		e_put32(buf + i * 4, 0);
	}
	kfree(buf);
	return 0;
}

static int ext2_free_inode_blocks(ext2_volume_t *vol, uint32_t ino)
{
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	if (!inode) return 1;
	if (ext2_read_inode(vol, ino, inode) != 0) {
		kfree(inode);
		return 1;
	}
	int rc = 0;
	for (int i = 0; i < 15; i++) {
		uint32_t blk = e_le32(inode + IN_BLOCK + i * 4);
		if (blk == 0) continue;
		uint32_t level = (i < IN_DIRECT_BLOCKS) ? 1 : (uint32_t)(i - IN_DIRECT_BLOCKS + 1);
		if (ext2_free_data_or_indirect(vol, blk, level) != 0) {
			rc = 1;
			break;
		}
		e_put32(inode + IN_BLOCK + i * 4, 0);
	}
	if (rc == 0) {
		e_put32(inode + IN_BLOCKS_LO, 0);
		ext2_inode_set_size(inode, 0);
		ext2_inode_touch(inode);
		rc = ext2_write_inode(vol, ino, inode);
	}
	kfree(inode);
	return rc;
}

/* ------------------------------------------------------------------ */
/* Directory entries                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
	uint32_t ino;
	uint8_t file_type;
	uint32_t lblock;
	uint32_t off;
	uint16_t rec_len;
} ext2_dir_pos_t;

static uint16_t ext2_de_reclen(const uint8_t *de)
{
	return e_le16(de + 4);
}

static uint8_t ext2_de_namelen(const uint8_t *de)
{
	return de[6];
}

static uint8_t ext2_de_type(const uint8_t *de)
{
	return de[7];
}

static void ext2_de_fill(uint8_t *de, uint32_t ino, const char *name,
                         size_t name_len, uint8_t file_type, uint16_t rec_len)
{
	e_memset(de, 0, rec_len);
	e_put32(de, ino);
	e_put16(de + 4, rec_len);
	de[6] = (uint8_t)name_len;
	de[7] = file_type;
	e_memcpy(de + 8, name, name_len);
}

static int ext2_de_valid(const uint8_t *de, uint32_t off, uint32_t block_size)
{
	uint16_t rl = ext2_de_reclen(de);
	uint8_t nl = ext2_de_namelen(de);
	return rl >= 8 && (rl & 3u) == 0 &&
	       (uint32_t)rl <= block_size - off &&
	       (uint32_t)nl <= (uint32_t)rl - 8;
}

static int ext2_find_in_dir(ext2_volume_t *vol, uint32_t dir_ino,
                            const char *name, size_t name_len,
                            ext2_dir_pos_t *out)
{
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!inode || !buf) {
		if (inode) kfree(inode);
		if (buf) kfree(buf);
		return 0;
	}
	int found = 0;
	if (ext2_read_inode(vol, dir_ino, inode) == 0 &&
	    (ext2_inode_mode(inode) & EXT2_S_IFMT) == EXT2_S_IFDIR) {
		uint32_t nblocks = (uint32_t)(ext2_inode_size(inode) / vol->block_size);
		for (uint32_t lb = 0; lb < nblocks; lb++) {
			uint32_t phys = ext2_bmap(vol, inode, lb, 0, NULL);
			if (phys == 0 || ext2_read_block(vol, phys, buf) != 0) break;
			for (uint32_t off = 0; off + 8 <= vol->block_size;) {
				const uint8_t *de = buf + off;
				if (!ext2_de_valid(de, off, vol->block_size)) break;
				if (e_le32(de) != 0 && ext2_de_namelen(de) == name_len &&
				    e_memcmp(de + 8, name, name_len) == 0) {
					out->ino = e_le32(de);
					out->file_type = ext2_de_type(de);
					out->lblock = lb;
					out->off = off;
					out->rec_len = ext2_de_reclen(de);
					found = 1;
					break;
				}
				off += ext2_de_reclen(de);
			}
			if (found) break;
		}
	}
	kfree(inode);
	kfree(buf);
	return found;
}

static int ext2_add_entry(ext2_volume_t *vol, uint32_t dir_ino,
                          const char *name, size_t name_len,
                          uint32_t child_ino, uint8_t file_type)
{
	uint32_t needed = (uint32_t)((8 + name_len + 3) & ~3u);
	if (needed > vol->block_size || name_len > EXT2_MAX_NAME) return 1;

	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!inode || !buf) {
		if (inode) kfree(inode);
		if (buf) kfree(buf);
		return 1;
	}
	int rc = 1;
	if (ext2_read_inode(vol, dir_ino, inode) != 0) goto done;
	uint32_t nblocks = (uint32_t)(ext2_inode_size(inode) / vol->block_size);

	for (uint32_t lb = 0; lb < nblocks; lb++) {
		uint32_t phys = ext2_bmap(vol, inode, lb, 0, NULL);
		if (phys == 0 || ext2_read_block(vol, phys, buf) != 0) goto done;
		for (uint32_t off = 0; off + 8 <= vol->block_size;) {
			uint8_t *de = buf + off;
			if (!ext2_de_valid(de, off, vol->block_size)) break;
			uint16_t rl = ext2_de_reclen(de);
			uint32_t ino = e_le32(de);

			if (ino == 0) {
				if (rl >= needed) {
					uint16_t use = (uint16_t)needed;
					uint16_t left = (uint16_t)(rl - needed);
					if (left > 0 && left < 8) {
						use = rl;
						left = 0;
					}
					ext2_de_fill(buf + off, child_ino, name, name_len, file_type, use);
					if (left >= 8) {
						ext2_de_fill(buf + off + use, 0, "", 0, 0, left);
					}
					if (ext2_write_block(vol, phys, buf) == 0) rc = 0;
					goto done;
				}
				off += rl;
				continue;
			}

			uint32_t actual = (uint32_t)((8 + ext2_de_namelen(de) + 3) & ~3u);
			if (actual < 8) actual = 8;
			if ((uint32_t)rl >= actual + needed) {
				e_put16(buf + off + 4, (uint16_t)actual);
				uint16_t left = (uint16_t)((uint32_t)rl - actual);
				ext2_de_fill(buf + off + actual, child_ino, name, name_len,
				             file_type, left);
				if (ext2_write_block(vol, phys, buf) == 0) rc = 0;
				goto done;
			}
			off += rl;
		}
	}

	/* Grow the directory by one block. */
	int is_new = 0;
	uint32_t phys = ext2_bmap(vol, inode, nblocks, 1, &is_new);
	if (phys == 0) goto done;
	if (!is_new || ext2_read_block(vol, phys, buf) != 0) goto done;
	ext2_de_fill(buf, child_ino, name, name_len, file_type, (uint16_t)vol->block_size);
	if (ext2_write_block(vol, phys, buf) != 0) goto done;
	ext2_inode_set_size(inode, ext2_inode_size(inode) + vol->block_size);
	ext2_inode_touch(inode);
	rc = ext2_write_inode(vol, dir_ino, inode);

done:
	kfree(inode);
	kfree(buf);
	return rc;
}

static int ext2_delete_entry(ext2_volume_t *vol, uint32_t dir_ino,
                             const ext2_dir_pos_t *pos)
{
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!inode || !buf) {
		if (inode) kfree(inode);
		if (buf) kfree(buf);
		return 1;
	}
	int rc = 1;
	if (ext2_read_inode(vol, dir_ino, inode) != 0) goto done;
	uint32_t phys = ext2_bmap(vol, inode, pos->lblock, 0, NULL);
	if (phys == 0 || ext2_read_block(vol, phys, buf) != 0) goto done;

	uint32_t off = pos->off;
	uint16_t rl = pos->rec_len;
	e_put32(buf + off, 0);

	/* Merge with the previous entry if there is one, otherwise absorb
	 * following deleted entries. */
	int merged = 0;
	for (uint32_t p = 0; p + 8 <= off;) {
		uint8_t *de = buf + p;
		if (!ext2_de_valid(de, p, vol->block_size)) break;
		if (p + ext2_de_reclen(de) == off) {
			e_put16(de + 4, (uint16_t)(ext2_de_reclen(de) + rl));
			merged = 1;
			break;
		}
		p += ext2_de_reclen(de);
	}
	if (!merged) {
		uint32_t next = off + rl;
		while (next + 8 <= vol->block_size) {
			const uint8_t *de = buf + next;
			if (!ext2_de_valid(de, next, vol->block_size)) break;
			if (e_le32(de) != 0) break;
			rl = (uint16_t)(rl + ext2_de_reclen(de));
			next += ext2_de_reclen(de);
		}
		e_put16(buf + off + 4, rl);
	}
	ext2_inode_touch(inode);
	if (ext2_write_block(vol, phys, buf) == 0) {
		rc = ext2_write_inode(vol, dir_ino, inode);
	}

done:
	kfree(inode);
	kfree(buf);
	return rc;
}

/* ------------------------------------------------------------------ */
/* Path resolution                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
	uint32_t parent_ino;
	uint32_t ino;
	uint8_t file_type;
	uint32_t mode;
	uint64_t size;
	uint32_t dir_lblock;
	uint32_t dir_off;
	int found;
} ext2_lookup_t;

static int ext2_read_link(ext2_volume_t *vol, uint32_t ino, char *out, size_t cap)
{
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	if (!inode) return 1;
	int rc = 1;
	if (ext2_read_inode(vol, ino, inode) == 0) {
		size_t size = (size_t)ext2_inode_size(inode);
		if (size >= cap) size = cap - 1;
		if (e_le32(inode + IN_BLOCKS_LO) == 0) {
			if (size > 60) size = 60;
			e_memcpy(out, inode + IN_BLOCK, size);
			out[size] = '\0';
			rc = 0;
		} else {
			uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
			if (buf) {
				size_t done = 0;
				rc = 0;
				while (done < size) {
					uint32_t phys = ext2_bmap(vol, inode, (uint32_t)(done / vol->block_size), 0, NULL);
					if (phys == 0 || ext2_read_block(vol, phys, buf) != 0) {
						rc = 1;
						break;
					}
					size_t off = done % vol->block_size;
					size_t chunk = vol->block_size - off;
					if (chunk > size - done) chunk = size - done;
					e_memcpy(out + done, buf + off, chunk);
					done += chunk;
				}
				out[rc == 0 ? done : 0] = '\0';
				kfree(buf);
			}
		}
	}
	kfree(inode);
	return rc;
}

static void ext2_append_prefix(char *prefix, size_t cap, const char *comp)
{
	size_t plen = e_strlen(prefix);
	size_t clen = e_strlen(comp);
	if (plen + 1 + clen + 1 > cap) return;
	if (plen > 0 && prefix[plen - 1] != '/') prefix[plen++] = '/';
	e_memcpy(prefix + plen, comp, clen);
	prefix[plen + clen] = '\0';
}

static void ext2_strip_prefix(char *prefix)
{
	size_t n = e_strlen(prefix);
	while (n > 1 && prefix[n - 1] == '/') n--;
	while (n > 1 && prefix[n - 1] != '/') n--;
	if (n <= 1) {
		prefix[0] = '/';
		prefix[1] = '\0';
	} else {
		while (n > 1 && prefix[n - 1] == '/') n--;
		prefix[n] = '\0';
	}
}

static int ext2_resolve_rec(ext2_volume_t *vol, const char *path,
                            int depth, ext2_lookup_t *out)
{
	char tmp[512];
	char prefix[512] = "/";
	char *toks[EXT2_MAX_PATH_DEPTH];
	int ntok = 0;

	e_memset(out, 0, sizeof(*out));
	if (!path || e_strlen(path) >= sizeof(tmp)) return 0;
	e_memcpy(tmp, path, e_strlen(path) + 1);

	char *p = tmp;
	while (*p) {
		while (*p == '/') p++;
		if (!*p) break;
		if (ntok >= EXT2_MAX_PATH_DEPTH) return 0;
		toks[ntok++] = p;
		while (*p && *p != '/') p++;
		if (*p) *p++ = '\0';
	}

	uint32_t cur = EXT2_ROOT_INO;
	uint32_t parent = EXT2_ROOT_INO;
	ext2_dir_pos_t last_pos;
	e_memset(&last_pos, 0, sizeof(last_pos));

	for (int i = 0; i < ntok; i++) {
		char *tok = toks[i];
		size_t len = e_strlen(tok);
		if (len > EXT2_MAX_COMP_LEN) return 0;

		if (len == 1 && tok[0] == '.') continue;
		if (len == 2 && tok[0] == '.' && tok[1] == '.') {
			ext2_dir_pos_t dots;
			if (ext2_find_in_dir(vol, cur, "..", 2, &dots)) {
				parent = cur;
				cur = dots.ino;
				last_pos = dots;
				ext2_strip_prefix(prefix);
			}
			continue;
		}

		ext2_dir_pos_t pos;
		if (!ext2_find_in_dir(vol, cur, tok, len, &pos)) {
			if (i + 1 < ntok) return 0;
			out->parent_ino = cur;
			out->found = 0;
			return 1;
		}
		uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
		if (!inode) return 0;
		int rok = ext2_read_inode(vol, pos.ino, inode);
		uint32_t mode = rok == 0 ? ext2_inode_mode(inode) : 0;
		kfree(inode);
		if (rok != 0) return 0;

		if ((mode & EXT2_S_IFMT) == EXT2_S_IFLNK && depth < EXT2_MAX_SYMLINK_DEPTH) {
			char target[512];
			if (ext2_read_link(vol, pos.ino, target, sizeof(target)) != 0) return 0;
			char nextpath[512];
			size_t tp = e_strlen(target);
			if (target[0] != '/') {
				size_t pp = e_strlen(prefix);
				if (pp + 1 + tp + 1 > sizeof(nextpath)) return 0;
				e_memcpy(nextpath, prefix, pp);
				size_t o = pp;
				if (o > 0 && nextpath[o - 1] != '/') nextpath[o++] = '/';
				e_memcpy(nextpath + o, target, tp + 1);
			} else {
				if (tp + 1 > sizeof(nextpath)) return 0;
				e_memcpy(nextpath, target, tp + 1);
			}
			for (int j = i + 1; j < ntok; j++) {
				size_t np = e_strlen(nextpath), jl = e_strlen(toks[j]);
				if (np + 1 + jl + 1 > sizeof(nextpath)) return 0;
				if (np > 0 && nextpath[np - 1] != '/') nextpath[np++] = '/';
				e_memcpy(nextpath + np, toks[j], jl + 1);
			}
			return ext2_resolve_rec(vol, nextpath, depth + 1, out);
		}

		if (i + 1 < ntok && (mode & EXT2_S_IFMT) != EXT2_S_IFDIR) return 0;
		parent = cur;
		cur = pos.ino;
		last_pos = pos;
		ext2_append_prefix(prefix, sizeof(prefix), tok);
	}

	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	if (!inode) return 0;
	int rok = ext2_read_inode(vol, cur, inode);
	out->ino = cur;
	out->parent_ino = parent;
	out->mode = rok == 0 ? ext2_inode_mode(inode) : 0;
	out->size = rok == 0 ? ext2_inode_size(inode) : 0;
	out->file_type = last_pos.ino == cur ? last_pos.file_type : EXT2_FT_DIR;
	out->dir_lblock = last_pos.lblock;
	out->dir_off = last_pos.off;
	out->found = 1;
	kfree(inode);
	return rok == 0;
}

static int ext2_resolve_path(ext2_volume_t *vol, const char *path, ext2_lookup_t *out)
{
	return ext2_resolve_rec(vol, path, 0, out);
}

/* ------------------------------------------------------------------ */
/* FILE stream implementation                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	ext2_volume_t *vol;
	uint32_t ino;
	uint64_t size;
	uint64_t pos;
	uint8_t *block;
	uint32_t cached_lblock;
	uint32_t cached_phys;
	int has_block;
	int dirty;
} ext2_file_t;

static int ext2_file_flush_block(ext2_file_t *f)
{
	if (!f->dirty || !f->has_block) return 0;
	if (ext2_write_block(f->vol, f->cached_phys, f->block) != 0) return 1;
	f->dirty = 0;
	return 0;
}

static int ext2_file_load_block(ext2_file_t *f, uint32_t lblock, int alloc)
{
	if (f->has_block && f->cached_lblock == lblock) return 0;
	if (ext2_file_flush_block(f) != 0) return 1;

	uint8_t *inode = (uint8_t *)kalloc(f->vol->inode_size);
	if (!inode) return 1;
	int rc = ext2_read_inode(f->vol, f->ino, inode);
	uint32_t phys = 0;
	if (rc == 0) {
		phys = ext2_bmap(f->vol, inode, lblock, alloc, NULL);
		if (phys == 0) rc = 1;
		else rc = ext2_write_inode(f->vol, f->ino, inode);
	}
	kfree(inode);
	if (rc != 0) {
		f->has_block = 0;
		return 1;
	}
	if (ext2_read_block(f->vol, phys, f->block) != 0) {
		f->has_block = 0;
		return 1;
	}
	f->cached_lblock = lblock;
	f->cached_phys = phys;
	f->has_block = 1;
	f->dirty = 0;
	return 0;
}

static int ext2_file_sync_inode(ext2_file_t *f)
{
	uint8_t *inode = (uint8_t *)kalloc(f->vol->inode_size);
	if (!inode) return 1;
	int rc = ext2_read_inode(f->vol, f->ino, inode);
	if (rc == 0) {
		ext2_inode_set_size(inode, f->size);
		ext2_inode_touch(inode);
		rc = ext2_write_inode(f->vol, f->ino, inode);
	}
	kfree(inode);
	return rc;
}

static void ext2_file_get(void *dest, size_t size, FILE *stream)
{
	ext2_file_t *f = (ext2_file_t *)stream->data;
	uint8_t *out = (uint8_t *)dest;
	if (!f) {
		e_memset(out, 0, size);
		return;
	}
	for (size_t i = 0; i < size; i++) {
		if (f->pos >= f->size) {
			e_memset(out + i, 0, size - i);
			return;
		}
		uint32_t lb = (uint32_t)(f->pos / f->vol->block_size);
		uint32_t off = (uint32_t)(f->pos % f->vol->block_size);
		if (ext2_file_load_block(f, lb, 0) != 0) {
			e_memset(out + i, 0, size - i);
			return;
		}
		out[i] = f->block[off];
		f->pos++;
	}
}

static void ext2_file_send(void *src, size_t size, FILE *stream)
{
	ext2_file_t *f = (ext2_file_t *)stream->data;
	const uint8_t *in = (const uint8_t *)src;
	if (!f) return;
	for (size_t i = 0; i < size; i++) {
		uint32_t lb = (uint32_t)(f->pos / f->vol->block_size);
		uint32_t off = (uint32_t)(f->pos % f->vol->block_size);
		if (ext2_file_load_block(f, lb, 1) != 0) return;
		f->block[off] = in[i];
		f->dirty = 1;
		f->pos++;
		if (f->pos > f->size) {
			f->size = f->pos;
			stream->data_size = (size_t)f->size;
		}
	}
	ext2_file_flush_block(f);
	ext2_file_sync_inode(f);
}

static void ext2_file_seek(uint64_t value, FILE *stream)
{
	ext2_file_t *f = (ext2_file_t *)stream->data;
	if (!f) return;
	if (value > f->size) value = f->size;
	ext2_file_flush_block(f);
	f->pos = value;
	f->has_block = 0;
}

static uint64_t ext2_file_tell(FILE *stream)
{
	ext2_file_t *f = (ext2_file_t *)stream->data;
	return f ? f->pos : 0;
}

static void ext2_file_flush(FILE *stream)
{
	ext2_file_t *f = (ext2_file_t *)stream->data;
	if (!f) return;
	ext2_file_flush_block(f);
	ext2_file_sync_inode(f);
}

static void ext2_file_close(FILE *stream)
{
	ext2_file_t *f = (ext2_file_t *)stream->data;
	if (f) {
		ext2_file_flush_block(f);
		ext2_file_sync_inode(f);
		if (f->block) kfree(f->block);
		kfree(f);
	}
	kfree(stream);
}

FILE *ext2_fopen_flags(const char *path, int create, int truncate)
{
	ext2_volume_t *vol = ext2_active_vol();
	if (!vol) return NULL;
	ext2_lookup_t found;
	if (!ext2_resolve_path(vol, path, &found)) return NULL;

	if (!found.found) {
		if (!create) return NULL;
		uint32_t ino;
		if (ext2_alloc_inode(vol, &ino) != 0) return NULL;
		uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
		if (!inode) return NULL;
		e_memset(inode, 0, vol->inode_size);
		e_put16(inode + IN_MODE, (uint16_t)(EXT2_S_IFREG | 0644));
		e_put16(inode + IN_LINKS_COUNT, 1);
		ext2_inode_touch(inode);
		int rc = ext2_write_inode(vol, ino, inode);
		kfree(inode);
		const char *name = path;
		const char *slash = path;
		while (*slash) {
			if (*slash == '/') name = slash + 1;
			slash++;
		}
		if (rc == 0 && ext2_add_entry(vol, found.parent_ino, name,
		                              e_strlen(name), ino, EXT2_FT_REG_FILE) == 0) {
			found.found = 1;
			found.ino = ino;
			found.mode = EXT2_S_IFREG | 0644;
			found.size = 0;
		} else {
			ext2_free_inode(vol, ino);
			return NULL;
		}
	} else if (truncate && (found.mode & EXT2_S_IFMT) == EXT2_S_IFREG) {
		if (ext2_free_inode_blocks(vol, found.ino) != 0) return NULL;
		found.size = 0;
	}
	if (!found.found || (found.mode & EXT2_S_IFMT) != EXT2_S_IFREG) return NULL;

	ext2_file_t *f = (ext2_file_t *)kalloc(sizeof(*f));
	if (!f) return NULL;
	e_memset(f, 0, sizeof(*f));
	f->block = (uint8_t *)kalloc(vol->block_size);
	if (!f->block) {
		kfree(f);
		return NULL;
	}
	f->vol = vol;
	f->ino = found.ino;
	f->size = found.size;
	f->pos = 0;
	f->has_block = 0;
	f->dirty = 0;

	FILE *stream = (FILE *)kalloc(sizeof(*stream));
	if (!stream) {
		kfree(f->block);
		kfree(f);
		return NULL;
	}
	e_memset(stream, 0, sizeof(*stream));
	stream->type = ST_FILE;
	stream->data = f;
	stream->data_size = (size_t)f->size;
	stream->get = &ext2_file_get;
	stream->send = &ext2_file_send;
	stream->seek = &ext2_file_seek;
	stream->tell = &ext2_file_tell;
	stream->flush = &ext2_file_flush;
	stream->reset = &ext2_file_close;
	return stream;
}

FILE *ext2_fopen(const char *path)
{
	return ext2_fopen_flags(path, 0, 0);
}

void ext2_fclose(FILE *stream)
{
	fclose(stream);
}

/* ------------------------------------------------------------------ */
/* Directory modification                                               */
/* ------------------------------------------------------------------ */

static int ext2_dec_links(ext2_volume_t *vol, uint32_t ino)
{
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	if (!inode) return 1;
	int rc = ext2_read_inode(vol, ino, inode);
	if (rc == 0) {
		uint16_t links = e_le16(inode + IN_LINKS_COUNT);
		if (links > 0) e_put16(inode + IN_LINKS_COUNT, (uint16_t)(links - 1));
		ext2_inode_touch(inode);
		rc = ext2_write_inode(vol, ino, inode);
	}
	kfree(inode);
	return rc;
}

static const char *ext2_last_component(const char *path)
{
	const char *name = path;
	for (const char *p = path; *p; p++) {
		if (*p == '/') name = p + 1;
	}
	return name;
}

int ext2_mkdir(const char *path)
{
	ext2_volume_t *vol = ext2_active_vol();
	if (!vol) return 1;
	ext2_lookup_t found;
	if (!ext2_resolve_path(vol, path, &found)) return 1;
	if (found.found) {
		return (found.mode & EXT2_S_IFMT) == EXT2_S_IFDIR ? 0 : 1;
	}

	uint32_t ino;
	if (ext2_alloc_inode(vol, &ino) != 0) return 1;
	uint32_t data_blk;
	if (ext2_alloc_block(vol, &data_blk) != 0) {
		ext2_free_inode(vol, ino);
		return 1;
	}

	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	if (!buf || !inode) {
		if (buf) kfree(buf);
		if (inode) kfree(inode);
		ext2_free_block(vol, data_blk);
		ext2_free_inode(vol, ino);
		return 1;
	}
	e_memset(buf, 0, vol->block_size);
	e_memset(inode, 0, vol->inode_size);
	e_put16(inode + IN_MODE, (uint16_t)(EXT2_S_IFDIR | 0755));
	e_put16(inode + IN_LINKS_COUNT, 2);
	e_put32(inode + IN_BLOCKS_LO, vol->block_size / EXT2_BPS);
	e_put32(inode + IN_BLOCK, data_blk);
	ext2_inode_set_size(inode, vol->block_size);
	ext2_inode_touch(inode);

	ext2_de_fill(buf, ino, ".", 1, EXT2_FT_DIR, 12);
	ext2_de_fill(buf + 12, found.parent_ino, "..", 2, EXT2_FT_DIR,
	             (uint16_t)(vol->block_size - 12));

	int rc = ext2_write_block(vol, data_blk, buf);
	if (rc == 0) rc = ext2_write_inode(vol, ino, inode);
	kfree(buf);
	kfree(inode);
	if (rc != 0) {
		ext2_free_block(vol, data_blk);
		ext2_free_inode(vol, ino);
		return 1;
	}

	const char *name = ext2_last_component(path);
	if (ext2_add_entry(vol, found.parent_ino, name, e_strlen(name),
	                   ino, EXT2_FT_DIR) != 0 ||
	    ext2_dec_links(vol, found.parent_ino) != 0) {
		ext2_free_inode_blocks(vol, ino);
		ext2_free_inode(vol, ino);
		return 1;
	}
	return 0;
}

static int ext2_remove_inode_data(ext2_volume_t *vol, uint32_t ino)
{
	if (ext2_free_inode_blocks(vol, ino) != 0) return 1;
	return ext2_free_inode(vol, ino);
}

int ext2_remove(const char *path)
{
	ext2_volume_t *vol = ext2_active_vol();
	if (!vol) return 1;
	ext2_lookup_t found;
	if (!ext2_resolve_path(vol, path, &found) || !found.found) return 1;
	if ((found.mode & EXT2_S_IFMT) != EXT2_S_IFREG) return 1;

	ext2_dir_pos_t pos = { found.ino, EXT2_FT_REG_FILE,
	                       found.dir_lblock, found.dir_off, 0 };
	/* rec_len is filled in by delete only for merging; fetch it first. */
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	if (!buf || !inode) {
		if (buf) kfree(buf);
		if (inode) kfree(inode);
		return 1;
	}
	int rc = 1;
	if (ext2_read_inode(vol, found.parent_ino, inode) == 0) {
		uint32_t phys = ext2_bmap(vol, inode, pos.lblock, 0, NULL);
		if (phys != 0 && ext2_read_block(vol, phys, buf) == 0 &&
		    pos.off + 8 <= vol->block_size && ext2_de_valid(buf + pos.off, pos.off, vol->block_size)) {
			pos.rec_len = ext2_de_reclen(buf + pos.off);
			rc = 0;
		}
	}
	kfree(buf);
	kfree(inode);
	if (rc != 0) return 1;

	if (ext2_delete_entry(vol, found.parent_ino, &pos) != 0) return 1;
	uint8_t *child = (uint8_t *)kalloc(vol->inode_size);
	if (!child) return 1;
	if (ext2_read_inode(vol, found.ino, child) == 0) {
		uint16_t links = e_le16(child + IN_LINKS_COUNT);
		if (links > 1) {
			e_put16(child + IN_LINKS_COUNT, (uint16_t)(links - 1));
			ext2_inode_touch(child);
			ext2_write_inode(vol, found.ino, child);
		} else {
			ext2_remove_inode_data(vol, found.ino);
		}
	}
	kfree(child);
	return 0;
}

static int ext2_find_entry_by_ino(ext2_volume_t *vol, uint32_t dir_ino,
                                  uint32_t child_ino, ext2_dir_pos_t *out)
{
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!inode || !buf) {
		if (inode) kfree(inode);
		if (buf) kfree(buf);
		return 0;
	}
	int found = 0;
	if (ext2_read_inode(vol, dir_ino, inode) == 0) {
		uint32_t nblocks = (uint32_t)(ext2_inode_size(inode) / vol->block_size);
		for (uint32_t lb = 0; lb < nblocks; lb++) {
			uint32_t phys = ext2_bmap(vol, inode, lb, 0, NULL);
			if (phys == 0 || ext2_read_block(vol, phys, buf) != 0) break;
			for (uint32_t off = 0; off + 8 <= vol->block_size;) {
				const uint8_t *de = buf + off;
				if (!ext2_de_valid(de, off, vol->block_size)) break;
				if (e_le32(de) == child_ino) {
					out->ino = child_ino;
					out->file_type = ext2_de_type(de);
					out->lblock = lb;
					out->off = off;
					out->rec_len = ext2_de_reclen(de);
					found = 1;
					break;
				}
				off += ext2_de_reclen(de);
			}
			if (found) break;
		}
	}
	kfree(inode);
	kfree(buf);
	return found;
}

/* Iterate the next visible entry (skipping "." and "..") starting from
 * (*lblock, *off); on return the cursor points past the entry. */
static int ext2_dir_next_pos(ext2_volume_t *vol, uint32_t dir_ino,
                             uint32_t *lblock, uint32_t *off,
                             ext2_dir_pos_t *out, uint64_t *dir_size)
{
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!inode || !buf) {
		if (inode) kfree(inode);
		if (buf) kfree(buf);
		return -1;
	}
	int rc = 0;
	if (ext2_read_inode(vol, dir_ino, inode) != 0) {
		rc = -1;
	} else {
		uint64_t sz = ext2_inode_size(inode);
		if (dir_size) *dir_size = sz;
		uint32_t nblocks = (uint32_t)(sz / vol->block_size);
		while (*lblock < nblocks) {
			uint32_t phys = ext2_bmap(vol, inode, *lblock, 0, NULL);
			if (phys == 0 || ext2_read_block(vol, phys, buf) != 0) {
				rc = -1;
				break;
			}
			while (*off + 8 <= vol->block_size) {
				const uint8_t *de = buf + *off;
				if (!ext2_de_valid(de, *off, vol->block_size)) break;
				uint32_t cur_off = *off;
				uint16_t rl = ext2_de_reclen(de);
				*off = cur_off + rl;
				uint32_t ino = e_le32(de);
				if (ino == 0) continue;
				uint8_t nl = ext2_de_namelen(de);
				if ((nl == 1 && de[8] == '.') ||
				    (nl == 2 && de[8] == '.' && de[9] == '.')) continue;
				out->ino = ino;
				out->file_type = ext2_de_type(de);
				out->lblock = *lblock;
				out->off = cur_off;
				out->rec_len = rl;
				rc = 1;
				break;
			}
			if (rc != 0) break;
			*lblock = *lblock + 1;
			*off = 0;
		}
	}
	kfree(inode);
	kfree(buf);
	return rc;
}

static int ext2_empty_dir(ext2_volume_t *vol, uint32_t root_ino)
{
	uint32_t stack[EXT2_MAX_PATH_DEPTH];
	int depth = 0;
	stack[depth++] = root_ino;

	while (depth > 0) {
		uint32_t cur = stack[depth - 1];
		uint32_t lb = 0, off = 0;
		ext2_dir_pos_t pos;
		int rc = ext2_dir_next_pos(vol, cur, &lb, &off, &pos, NULL);
		if (rc < 0) return 1;
		if (rc == 1) {
			uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
			if (!inode) return 1;
			int rok = ext2_read_inode(vol, pos.ino, inode);
			uint32_t mode = rok == 0 ? ext2_inode_mode(inode) : 0;
			kfree(inode);
			if (rok != 0) return 1;
			if ((mode & EXT2_S_IFMT) == EXT2_S_IFDIR) {
				if (depth >= EXT2_MAX_PATH_DEPTH) return 1;
				stack[depth++] = pos.ino;
				continue;
			}
			if (ext2_delete_entry(vol, cur, &pos) != 0) return 1;
			if (ext2_remove_inode_data(vol, pos.ino) != 0) return 1;
			continue;
		}
		/* cur is now empty; unlink it from its parent. */
		depth--;
		if (depth > 0) {
			uint32_t parent = stack[depth - 1];
			ext2_dir_pos_t link;
			if (!ext2_find_entry_by_ino(vol, parent, cur, &link)) return 1;
			if (ext2_delete_entry(vol, parent, &link) != 0) return 1;
			if (ext2_remove_inode_data(vol, cur) != 0) return 1;
			if (ext2_dec_links(vol, parent) != 0) return 1;
		}
	}
	return 0;
}

int ext2_remove_dir(const char *path)
{
	ext2_volume_t *vol = ext2_active_vol();
	if (!vol) return 1;
	ext2_lookup_t found;
	if (!ext2_resolve_path(vol, path, &found) || !found.found) return 1;
	if ((found.mode & EXT2_S_IFMT) != EXT2_S_IFDIR || found.ino == EXT2_ROOT_INO) return 1;

	ext2_dir_pos_t pos = { found.ino, EXT2_FT_DIR,
	                       found.dir_lblock, found.dir_off, 0 };
	uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
	uint8_t *buf = (uint8_t *)kalloc(vol->block_size);
	if (!inode || !buf) {
		if (inode) kfree(inode);
		if (buf) kfree(buf);
		return 1;
	}
	int rc = 1;
	if (ext2_read_inode(vol, found.parent_ino, inode) == 0) {
		uint32_t phys = ext2_bmap(vol, inode, pos.lblock, 0, NULL);
		if (phys != 0 && ext2_read_block(vol, phys, buf) == 0 &&
		    pos.off + 8 <= vol->block_size && ext2_de_valid(buf + pos.off, pos.off, vol->block_size)) {
			pos.rec_len = ext2_de_reclen(buf + pos.off);
			rc = 0;
		}
	}
	kfree(inode);
	kfree(buf);
	if (rc != 0) return 1;

	if (ext2_empty_dir(vol, found.ino) != 0) return 1;
	if (ext2_delete_entry(vol, found.parent_ino, &pos) != 0) return 1;
	if (ext2_remove_inode_data(vol, found.ino) != 0) return 1;
	return ext2_dec_links(vol, found.parent_ino);
}

/* ------------------------------------------------------------------ */
/* Directory iteration                                                  */
/* ------------------------------------------------------------------ */

struct ext2_dir {
	ext2_volume_t *vol;
	uint32_t ino;
	uint64_t size;
	uint32_t lblock;
	uint32_t off;
	uint8_t *block;
	int loaded;
	int ended;
	int has_pending;
	char pending_name[256];
	uint8_t pending_attr;
	uint32_t pending_size;
};

ext2_dir_t *ext2_opendir(const char *path)
{
	ext2_volume_t *vol = ext2_active_vol();
	if (!vol) return NULL;
	ext2_lookup_t found;
	if (!ext2_resolve_path(vol, path, &found) || !found.found) return NULL;
	if ((found.mode & EXT2_S_IFMT) != EXT2_S_IFDIR) return NULL;

	ext2_dir_t *d = (ext2_dir_t *)kalloc(sizeof(*d));
	if (!d) return NULL;
	e_memset(d, 0, sizeof(*d));
	d->block = (uint8_t *)kalloc(vol->block_size);
	if (!d->block) {
		kfree(d);
		return NULL;
	}
	d->vol = vol;
	d->ino = found.ino;
	d->size = found.size;
	return d;
}

static int ext2_readdir_next(ext2_dir_t *d, char *name, size_t name_cap,
                             uint8_t *attr, uint32_t *size)
{
	if (!d || d->ended) return 0;
	ext2_volume_t *vol = d->vol;
	uint32_t nblocks = (uint32_t)(d->size / vol->block_size);

	while (d->lblock < nblocks) {
		if (!d->loaded) {
			uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
			if (!inode) { d->ended = 1; return -1; }
			int rok = ext2_read_inode(vol, d->ino, inode);
			uint32_t phys = rok == 0 ? ext2_bmap(vol, inode, d->lblock, 0, NULL) : 0;
			kfree(inode);
			if (phys == 0 || ext2_read_block(vol, phys, d->block) != 0) {
				d->ended = 1;
				return -1;
			}
			d->off = 0;
			d->loaded = 1;
		}
		while (d->off + 8 <= vol->block_size) {
			const uint8_t *de = d->block + d->off;
			if (!ext2_de_valid(de, d->off, vol->block_size)) break;
			d->off += ext2_de_reclen(de);
			uint32_t ino = e_le32(de);
			if (ino == 0) continue;
			uint8_t nl = ext2_de_namelen(de);
			if ((nl == 1 && de[8] == '.') ||
			    (nl == 2 && de[8] == '.' && de[9] == '.')) continue;

			uint8_t ft = ext2_de_type(de);
			uint8_t a = EXT2_ATTR_REG;
			uint32_t sz = 0;
			uint8_t *inode = (uint8_t *)kalloc(vol->inode_size);
			if (inode && ext2_read_inode(vol, ino, inode) == 0) {
				uint32_t mode = ext2_inode_mode(inode);
				a = (mode & EXT2_S_IFMT) == EXT2_S_IFDIR ? EXT2_ATTR_DIR : EXT2_ATTR_REG;
				if (ft == EXT2_FT_UNKNOWN) ft = (a == EXT2_ATTR_DIR) ? EXT2_FT_DIR : EXT2_FT_REG_FILE;
				uint64_t fsz = ext2_inode_size(inode);
				sz = fsz > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)fsz;
			}
			if (inode) kfree(inode);
			(void)ft;

			if (name && name_cap) {
				size_t n = nl;
				if (n > EXT2_MAX_NAME) n = EXT2_MAX_NAME;
				if (n >= name_cap) n = name_cap - 1;
				e_memcpy(name, de + 8, n);
				name[n] = '\0';
			}
			if (attr) *attr = a;
			if (size) *size = sz;
			return 1;
		}
		d->off = 0;
		d->loaded = 0;
		d->lblock++;
	}
	d->ended = 1;
	return 0;
}

int ext2_readdir(ext2_dir_t *d, char *name, size_t name_cap,
                 uint8_t *attr, uint32_t *size)
{
	if (!d) return -1;
	if (d->has_pending) {
		if (name && name_cap) {
			size_t n = e_strlen(d->pending_name);
			if (n >= name_cap) n = name_cap - 1;
			e_memcpy(name, d->pending_name, n);
			name[n] = '\0';
		}
		if (attr) *attr = d->pending_attr;
		if (size) *size = d->pending_size;
		d->has_pending = 0;
		return 1;
	}
	return ext2_readdir_next(d, name, name_cap, attr, size);
}

void ext2_readdir_unget(ext2_dir_t *d, const char *name,
                        uint8_t attr, uint32_t size)
{
	if (!d || d->has_pending) return;
	size_t n = 0;
	while (name && name[n] && n + 1 < sizeof(d->pending_name)) {
		d->pending_name[n] = name[n];
		n++;
	}
	d->pending_name[n] = '\0';
	d->pending_attr = attr;
	d->pending_size = size;
	d->has_pending = 1;
}

void ext2_closedir(ext2_dir_t *d)
{
	if (!d) return;
	if (d->block) kfree(d->block);
	kfree(d);
}

int ext2_list_dir(const char *path, FILE *out)
{
	if (!out) out = stdio_stream;
	if (!out) return 1;
	ext2_dir_t *d = ext2_opendir(path);
	if (!d) return 1;
	char name[EXT2_MAX_NAME + 1];
	uint8_t attr;
	uint32_t size;
	int rc;
	while ((rc = ext2_readdir(d, name, sizeof(name), &attr, &size)) == 1) {
		fprintf(out, "%-28s %10u %s\n", name, size,
		        (attr & EXT2_ATTR_DIR) ? "<DIR>" : "");
	}
	ext2_closedir(d);
	return rc < 0 ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Formatter                                                            */
/* ------------------------------------------------------------------ */

static void ext2_set_bit(uint8_t *bmp, uint32_t bit)
{
	bmp[bit / 8] |= (uint8_t)(1u << (bit & 7u));
}

static int ext2_zero_blocks(struct block_dev *dev, uint64_t start_lba, uint64_t count)
{
	uint8_t zero[EXT2_BPS];
	e_memset(zero, 0, sizeof(zero));
	for (uint64_t i = 0; i < count; i++) {
		if (write_sector(dev, start_lba + i, zero) != 0) return 1;
	}
	return 0;
}

static uint32_t ext2_group_layout(const ext2_volume_t *v, uint32_t g,
                                  uint32_t *block_bitmap, uint32_t *inode_bitmap,
                                  uint32_t *inode_table, uint32_t *first_free)
{
	uint32_t group_start = v->first_data_block + g * v->blocks_per_group;
	int has_sb = (g == 0 || ext2_is_sparse_backup(g));
	uint32_t meta = group_start + (has_sb ? (1u + v->desc_blocks) : 0u);
	*block_bitmap = meta;
	*inode_bitmap = meta + 1;
	*inode_table = meta + 2;
	uint32_t itable_blocks = (v->inodes_per_group * v->inode_size) / v->block_size;
	*first_free = *inode_table + itable_blocks;
	return group_start;
}

int ext2_format_disk(struct block_dev *dev, uint32_t total_sectors, const char *label)
{
	if (!dev || !dev->present || total_sectors < 8192U ||
	    total_sectors >= (1ULL << 28)) return -1;
	if (dev->sector_size != 0 && dev->sector_size != EXT2_BPS) return -1;

	const uint32_t part_lba = 2048U;
	if (total_sectors <= part_lba + 4096U) return -1;
	const uint32_t part_sectors = (total_sectors - part_lba) & ~1U;
	if (part_sectors < 4096U) return -1;

	const uint32_t bs = 1024U;
	const uint32_t spb = bs / EXT2_BPS;
	const uint32_t blocks_count = part_sectors / spb;
	const uint32_t first_data = 1U;
	const uint32_t bpg = 8192U;
	const uint32_t ipg = 1024U;
	const uint32_t inode_size = 128U;

	ext2_volume_t v;
	e_memset(&v, 0, sizeof(v));
	v.dev = dev;
	v.part_lba = part_lba;
	v.block_size = bs;
	v.sb_blk = first_data;
	v.sb_off = 0;
	v.gdt_blk = first_data + 1;
	v.first_data_block = first_data;
	v.blocks_count = blocks_count;
	v.inodes_count = 0; /* set after group_count is known */
	v.blocks_per_group = bpg;
	v.inodes_per_group = ipg;
	v.inode_size = inode_size;
	v.group_count = (blocks_count - first_data + bpg - 1) / bpg;
	if (v.group_count == 0 || v.group_count > 4096) return -1;
	v.desc_blocks = (v.group_count * GD_SIZE + bs - 1) / bs;
	v.inodes_count = v.group_count * ipg;

	/* MBR with one Linux (0x83) partition starting at 1 MiB. */
	uint8_t mbr[EXT2_BPS];
	e_memset(mbr, 0, sizeof(mbr));
	uint8_t *pe = mbr + 446;
	pe[0] = 0x80;
	pe[1] = 0xFF; pe[2] = 0xFF; pe[3] = 0xFE;
	pe[4] = 0x83;
	pe[5] = 0xFF; pe[6] = 0xFF; pe[7] = 0xFE;
	e_put32(pe + 8, part_lba);
	e_put32(pe + 12, part_sectors);
	e_put16(mbr + 510, 0xAA55);
	if (write_sector(dev, 0, mbr) != 0) return -1;
	if (ext2_zero_blocks(dev, 1, 63) != 0) return -1;

	uint8_t *sb = (uint8_t *)kalloc(1024);
	uint8_t *gdt = (uint8_t *)kalloc((size_t)v.desc_blocks * bs);
	uint8_t *bmp = (uint8_t *)kalloc(bs);
	uint8_t *ibmp = (uint8_t *)kalloc(bs);
	uint8_t *blkbuf = (uint8_t *)kalloc(bs);
	uint8_t *inodebuf = (uint8_t *)kalloc(inode_size);
	v.gdt = gdt;
	v.itable_buf = blkbuf;
	if (!sb || !gdt || !bmp || !ibmp || !blkbuf || !inodebuf) {
		if (sb) kfree(sb);
		if (gdt) kfree(gdt);
		if (bmp) kfree(bmp);
		if (ibmp) kfree(ibmp);
		if (blkbuf) kfree(blkbuf);
		if (inodebuf) kfree(inodebuf);
		return -1;
	}
	e_memset(sb, 0, 1024);
	e_memset(gdt, 0, (size_t)v.desc_blocks * bs);
	e_memset(blkbuf, 0, bs);

	uint32_t total_free_blocks = 0;
	uint32_t total_free_inodes = 0;
	uint32_t root_data = 0, lf_data = 0;
	extern FILE serial;
	fprintf(&serial, "EXT2FMT: bs=%u bpg=%u ipg=%u groups=%u desc_blocks=%u first_data=%u blocks=%u\n",
		(unsigned)v.block_size,(unsigned)v.blocks_per_group,(unsigned)v.inodes_per_group,(unsigned)v.group_count,(unsigned)v.desc_blocks,(unsigned)v.first_data_block,(unsigned)v.blocks_count);

	for (uint32_t g = 0; g < v.group_count; g++) {
		uint32_t bb, ib, it, first_free;
		uint32_t group_start = ext2_group_layout(&v, g, &bb, &ib, &it, &first_free);
		uint32_t group_end = group_start + bpg;
		if (group_end > blocks_count) group_end = blocks_count;
		uint32_t extra_used = (g == 0) ? 2U : 0U; /* root dir + lost+found */
		if (first_free + extra_used > group_end) {
			kfree(sb); kfree(gdt); kfree(bmp); kfree(ibmp);
			kfree(blkbuf); kfree(inodebuf);
			return -1;
		}
		uint32_t free_blocks = group_end - (first_free + extra_used);
		uint32_t free_inodes = ipg - ((g == 0) ? 11U : 0U);
		total_free_blocks += free_blocks;
		total_free_inodes += free_inodes;

		uint8_t *gd = gdt + (size_t)g * GD_SIZE;
		e_put32(gd + GD_BLOCK_BITMAP, bb);
		e_put32(gd + GD_INODE_BITMAP, ib);
		e_put32(gd + GD_INODE_TABLE, it);
		e_put16(gd + GD_FREE_BLOCKS_COUNT, (uint16_t)free_blocks);
		e_put16(gd + GD_FREE_INODES_COUNT, (uint16_t)free_inodes);
		e_put16(gd + GD_USED_DIRS_COUNT, (uint16_t)((g == 0) ? 2U : 0U));
	}

	uint32_t now = (uint32_t)time_now_seconds();
	e_put32(sb + SB_INODES_COUNT, v.group_count * ipg);
	e_put32(sb + SB_BLOCKS_COUNT, blocks_count);
	e_put32(sb + SB_R_BLOCKS_COUNT, blocks_count / 20);
	e_put32(sb + SB_FREE_BLOCKS_COUNT, total_free_blocks);
	e_put32(sb + SB_FREE_INODES_COUNT, total_free_inodes);
	e_put32(sb + SB_FIRST_DATA_BLOCK, first_data);
	e_put32(sb + SB_LOG_BLOCK_SIZE, 0);
	e_put32(sb + SB_LOG_FRAG_SIZE, 0);
	e_put32(sb + SB_BLOCKS_PER_GROUP, bpg);
	e_put32(sb + SB_FRAGS_PER_GROUP, bpg);
	e_put32(sb + SB_INODES_PER_GROUP, ipg);
	e_put32(sb + 0x2C, now);
	e_put32(sb + 0x30, now);
	e_put16(sb + 0x34, 0);
	e_put16(sb + 0x36, 0xFFFF);
	e_put16(sb + SB_MAGIC, EXT2_SB_MAGIC);
	e_put16(sb + SB_STATE, 1);
	e_put16(sb + SB_ERRORS, 1);
	e_put16(sb + 0x3E, 0);
	e_put32(sb + 0x40, now);
	e_put32(sb + 0x44, 0);
	e_put32(sb + 0x48, 0);
	e_put32(sb + SB_REV_LEVEL, 1);
	e_put16(sb + 0x50, 0);
	e_put16(sb + 0x52, 0);
	e_put32(sb + SB_FIRST_INO, EXT2_LOST_FOUND_INO);
	e_put16(sb + SB_INODE_SIZE, (uint16_t)inode_size);
	e_put16(sb + SB_BLOCK_GROUP_NR, 0);
	e_put32(sb + SB_FEATURE_COMPAT, 0);
	e_put32(sb + SB_FEATURE_INCOMPAT, EXT2_FEATURE_INCOMPAT_FILETYPE);
	e_put32(sb + SB_FEATURE_RO_COMPAT, EXT2_FEATURE_RO_COMPAT_SPARSE_SUPER);
	sb[0x68] = 0x5A; sb[0x69] = 0x54; sb[0x6A] = 0x42; sb[0x6B] = 0x49;
	sb[0x6C] = 0x44; sb[0x6D] = 0x00; sb[0x6E] = 0x20; sb[0x6F] = 0x26;
	if (label) {
		size_t len = e_strlen(label);
		if (len > 16) len = 16;
		e_memcpy(sb + SB_VOLUME_NAME, label, len);
	}

	int rc = 0;
	for (uint32_t g = 0; g < v.group_count && rc == 0; g++) {
		uint32_t bb, ib, it, first_free;
		uint32_t group_start = ext2_group_layout(&v, g, &bb, &ib, &it, &first_free);
		uint32_t used_bits = first_free - group_start +
		                     ((g == 0) ? 2U : 0U);
		if (g == 0) {
			root_data = first_free;
			lf_data = first_free + 1;
		}

		e_memset(bmp, 0, bs);
		for (uint32_t bit = 0; bit < used_bits; bit++) ext2_set_bit(bmp, bit);
		/* Mark blocks beyond the filesystem end as used padding. */
		uint32_t group_blocks = bpg;
		if (group_start + group_blocks > blocks_count)
			group_blocks = blocks_count - group_start;
		for (uint32_t bit = group_blocks; bit < bs * 8; bit++) ext2_set_bit(bmp, bit);
		rc = ext2_write_block(&v, bb, bmp);
		if (rc != 0) break;

		e_memset(ibmp, 0, bs);
		if (g == 0) {
			ext2_set_bit(ibmp, EXT2_BAD_INO - 1);
			ext2_set_bit(ibmp, EXT2_ROOT_INO - 1);
			for (uint32_t ino = EXT2_ROOT_INO + 1; ino < EXT2_LOST_FOUND_INO; ino++) {
				ext2_set_bit(ibmp, ino - 1);
			}
			ext2_set_bit(ibmp, EXT2_LOST_FOUND_INO - 1);
		}
		/* Mark inodes beyond the group's inode count as used padding. */
		for (uint32_t bit = ipg; bit < bs * 8; bit++) ext2_set_bit(ibmp, bit);
		rc = ext2_write_block(&v, ib, ibmp);
		if (rc != 0) break;

		uint32_t itable_blocks = (ipg * inode_size) / bs;
		e_memset(blkbuf, 0, bs);
		for (uint32_t i = 0; i < itable_blocks && rc == 0; i++) {
			rc = ext2_write_block(&v, it + i, blkbuf);
		}
		if (rc != 0) break;

		if (g == 0 || ext2_is_sparse_backup(g)) {
			uint32_t sb_blk = (g == 0) ? first_data : group_start;
			uint8_t copy[1024];
			e_memcpy(copy, sb, 1024);
			e_put16(copy + SB_BLOCK_GROUP_NR, (uint16_t)g);
			e_memset(blkbuf, 0, bs);
			if (bs == 1024) {
				e_memcpy(blkbuf, copy, 1024);
			} else {
				e_memcpy(blkbuf + 1024, copy, 1024);
			}
			rc = ext2_write_block(&v, sb_blk, blkbuf);
			for (uint32_t d = 0; d < v.desc_blocks && rc == 0; d++) {
				rc = ext2_write_block(&v, sb_blk + 1 + d,
				                      gdt + (size_t)d * bs);
			}
		}
	}

	/* Root directory and lost+found */
	if (rc == 0) {
		e_memset(blkbuf, 0, bs);
		ext2_de_fill(blkbuf, EXT2_ROOT_INO, ".", 1, EXT2_FT_DIR, 12);
		ext2_de_fill(blkbuf + 12, EXT2_ROOT_INO, "..", 2, EXT2_FT_DIR, 12);
		ext2_de_fill(blkbuf + 24, EXT2_LOST_FOUND_INO, "lost+found", 10,
		             EXT2_FT_DIR, (uint16_t)(bs - 24));
		rc = ext2_write_block(&v, root_data, blkbuf);
	}
	if (rc == 0) {
		e_memset(blkbuf, 0, bs);
		ext2_de_fill(blkbuf, EXT2_LOST_FOUND_INO, ".", 1, EXT2_FT_DIR, 12);
		ext2_de_fill(blkbuf + 12, EXT2_ROOT_INO, "..", 2, EXT2_FT_DIR,
		             (uint16_t)(bs - 12));
		rc = ext2_write_block(&v, lf_data, blkbuf);
	}
	if (rc == 0) {
		e_memset(inodebuf, 0, inode_size);
		e_put16(inodebuf + IN_MODE, (uint16_t)(EXT2_S_IFDIR | 0755));
		e_put16(inodebuf + IN_LINKS_COUNT, 3);
		e_put32(inodebuf + IN_BLOCKS_LO, bs / EXT2_BPS);
		e_put32(inodebuf + IN_BLOCK, root_data);
		e_put32(inodebuf + IN_ATIME, now);
		e_put32(inodebuf + IN_MTIME, now);
		e_put32(inodebuf + IN_CTIME, now);
		ext2_inode_set_size(inodebuf, bs);
		rc = ext2_write_inode(&v, EXT2_ROOT_INO, inodebuf);
	}
	if (rc == 0) {
		e_memset(inodebuf, 0, inode_size);
		e_put16(inodebuf + IN_MODE, (uint16_t)(EXT2_S_IFDIR | 0700));
		e_put16(inodebuf + IN_LINKS_COUNT, 2);
		e_put32(inodebuf + IN_BLOCKS_LO, bs / EXT2_BPS);
		e_put32(inodebuf + IN_BLOCK, lf_data);
		e_put32(inodebuf + IN_ATIME, now);
		e_put32(inodebuf + IN_MTIME, now);
		e_put32(inodebuf + IN_CTIME, now);
		ext2_inode_set_size(inodebuf, bs);
		rc = ext2_write_inode(&v, EXT2_LOST_FOUND_INO, inodebuf);
	}

	kfree(sb);
	kfree(gdt);
	kfree(bmp);
	kfree(ibmp);
	kfree(blkbuf);
	kfree(inodebuf);
	ext2_unmount(&ext2_vol);
	return rc == 0 ? 0 : -1;
}

