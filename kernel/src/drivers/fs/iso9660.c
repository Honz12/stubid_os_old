#include "iso9660.h"
#include "../../hardware/kalloc.h"
#include "../../libs/string.h"
#include "../../memory.h"

#define ISO9660_BLOCK_SIZE 2048u

static uint16_t iso_le16(const uint8_t *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t iso_le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int iso9660_mount(iso9660_t *fs, struct block_dev *dev) {
	if (!fs || !dev || !dev->present || dev->sector_size != ISO9660_BLOCK_SIZE) {
		return 1;
	}

	uint8_t *pvd = (uint8_t *)kalloc(ISO9660_BLOCK_SIZE);
	if (!pvd) return 1;
	// Primary Volume Descriptor is always at logical block 16.
	if (read_sector(dev, 16, pvd) != 0 || pvd[0] != 1 ||
	    memcmp(pvd + 1, "CD001", 5) != 0) {
		kfree(pvd);
		return 1;
	}

	uint32_t lbs = iso_le16(pvd + 128);
	const uint8_t *root = pvd + 156;
	uint32_t root_size = iso_le32(root + 10);
	if (lbs != ISO9660_BLOCK_SIZE || root[0] < 34 || root_size == 0) {
		kfree(pvd);
		return 1;
	}

	fs->dev = dev;
	fs->logical_block_size = lbs;
	fs->root_extent = iso_le32(root + 2);
	fs->root_size = root_size;
	kfree(pvd);
	return 0;
}

// Extract a Rock Ridge "NM" name from the system-use area of a directory record.
// Returns the number of bytes written to out (excluding the NUL), or 0 if none.
static size_t iso_rock_ridge_name(const uint8_t *rec, size_t rec_len,
                                  char *out, size_t cap) {
	size_t name_len = rec[32];
	size_t pos = 33 + name_len + ((name_len & 1) == 0 ? 1 : 0);
	size_t written = 0;

	while (pos + 4 <= rec_len) {
		size_t entry_len = rec[pos + 2];
		if (entry_len < 4 || pos + entry_len > rec_len) break;
		if (rec[pos] == 'N' && rec[pos + 1] == 'M') {
			uint8_t flags = entry_len > 4 ? rec[pos + 4] : 0;
			size_t start = pos + 5;
			for (size_t i = start; i < pos + entry_len && written + 1 < cap; i++) {
				if (rec[i] != 0) out[written++] = (char)rec[i];
			}
			// Bit 0 set means another NM entry continues this name.
			if (!(flags & 1)) break;
		}
		pos += entry_len;
	}
	out[written] = '\0';
	return written;
}

static int iso_record_name(const uint8_t *rec, size_t rec_len,
                           char *out, size_t cap) {
	size_t name_len = rec[32];
	if (33 + name_len > rec_len || cap == 0) return 0;

	size_t out_len = 0;
	// Prefer Rock Ridge NM, which preserves case and long UTF-8 filenames.
	out_len = iso_rock_ridge_name(rec, rec_len, out, cap);
	if (out_len == 0) {
		// Fall back to the plain ISO9660 name, stripping the ";1" version suffix.
		size_t end = name_len;
		while (end > 0 && rec[33 + end - 1] == ';') {
			end--;
			while (end > 0 && rec[33 + end - 1] >= '0' && rec[33 + end - 1] <= '9') {
				end--;
			}
			break;
		}
		while (end > 0 && rec[33 + end - 1] == '.') end--;
		if (end >= cap) end = cap - 1;
		for (size_t i = 0; i < end; i++) out[out_len++] = (char)rec[33 + i];
		out[out_len] = '\0';
	}
	return (int)out_len;
}

int iso9660_read_dir(iso9660_t *fs, uint32_t extent, uint32_t size,
                     iso9660_dir_cb cb, void *ctx) {
	if (!fs || !fs->dev || !cb || size == 0) return 1;
	uint32_t lbs = fs->logical_block_size;
	uint32_t blocks = (size + lbs - 1) / lbs;
	uint8_t *buf = (uint8_t *)kalloc(lbs);
	if (!buf) return 1;

	int status = 0;
	for (uint32_t b = 0; b < blocks && status == 0; b++) {
		if (read_sector(fs->dev, (uint64_t)extent + b, buf) != 0) {
			status = 1;
			break;
		}
		size_t pos = 0;
		while (pos < lbs) {
			size_t rec_len = buf[pos];
			if (rec_len == 0) {
				// Padding to the end of the current logical block.
				break;
			}
			if (rec_len < 33 || pos + rec_len > lbs) {
				status = 1;
				break;
			}
			const uint8_t *rec = buf + pos;
			char name[ISO9660_MAX_NAME + 1];
			int name_len = iso_record_name(rec, rec_len, name, sizeof(name));
			if (name_len < 0) {
				status = 1;
				break;
			}
			int is_dir = (rec[25] & 0x02) != 0;
			// Skip "." and ".." directory records (raw ISO9660 names
			// 0x00 / 0x01, or Rock Ridge "." / "..").
			int is_dot = (rec[32] == 1 && (rec[33] == 0 || rec[33] == 1)) ||
			             (name_len == 1 && name[0] == '.') ||
			             (name_len == 2 && name[0] == '.' && name[1] == '.');
			if (!is_dot) {
				if (name_len == 0) {
					status = 1;
					break;
				}
				status = cb(name, (size_t)name_len, is_dir,
				            iso_le32(rec + 2), iso_le32(rec + 10), ctx);
			}
			if (status != 0) break;
			pos += rec_len;
		}
	}
	kfree(buf);
	return status;
}

int iso9660_read_data(iso9660_t *fs, uint32_t extent, uint32_t size,
                      iso9660_data_cb cb, void *ctx) {
	if (!fs || !fs->dev || !cb) return 1;
	if (size == 0) return 0;

	uint32_t lbs = fs->logical_block_size;
	uint32_t blocks = (size + lbs - 1) / lbs;
	uint8_t *buf = (uint8_t *)kalloc(lbs);
	if (!buf) return 1;

	int status = 0;
	for (uint32_t b = 0; b < blocks; b++) {
		if (read_sector(fs->dev, (uint64_t)extent + b, buf) != 0) {
			status = 1;
			break;
		}
		size_t chunk = lbs;
		if ((b + 1) * lbs > size) chunk = size - b * lbs;
		if (cb(buf, chunk, ctx) != 0) {
			status = 1;
			break;
		}
	}
	kfree(buf);
	return status;
}
