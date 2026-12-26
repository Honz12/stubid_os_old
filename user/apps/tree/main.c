#include <syscalls.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct linux_dirent64 {
	uint64_t d_ino;
	int64_t  d_off;
	uint16_t d_reclen;
	uint8_t  d_type;
	char     d_name[];
};

#define DT_DIR 4

static size_t g_dirs = 0;
static size_t g_files = 0;

static int name_cmp(const char *a, const char *b) {
	while (*a && *b) {
		unsigned char ca = (unsigned char)*a;
		unsigned char cb = (unsigned char)*b;
		if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
		if (ca != cb) return (int)ca - (int)cb;
		a++; b++;
	}
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static char *xstrdup(const char *s) {
	size_t n = strlen(s);
	char *p = (char *)malloc(n + 1);
	if (!p) return NULL;
	for (size_t i = 0; i <= n; i++) p[i] = s[i];
	return p;
}

static char *path_join(const char *base, const char *name) {
	size_t bl = strlen(base);
	size_t nl = strlen(name);
	int need_slash = (bl > 0 && base[bl - 1] != '/');
	char *p = (char *)malloc(bl + (need_slash ? 1 : 0) + nl + 1);
	if (!p) return NULL;
	size_t j = 0;
	for (size_t i = 0; i < bl; i++) p[j++] = base[i];
	if (need_slash) p[j++] = '/';
	for (size_t i = 0; i < nl; i++) p[j++] = name[i];
	p[j] = '\0';
	return p;
}

typedef struct {
	char *name;
	uint8_t type;
} entry_t;

static int read_dir_entries(const char *path, entry_t **out, size_t *count) {
	*out = NULL;
	*count = 0;

	int fd = sys_open(path, O_RDONLY | O_DIRECTORY, 0);
	if (fd < 0) {
		/* try without O_DIRECTORY as fallback */
		fd = sys_open(path, O_RDONLY, 0);
	}
	if (fd < 0) return -1;

	size_t cap = 16;
	entry_t *items = (entry_t *)malloc(cap * sizeof(entry_t));
	if (!items) { sys_close(fd); return -1; }

	char buf[1024];
	for (;;) {
		int n = sys_getdents64(fd, buf, sizeof(buf));
		if (n < 0) { /* error */ break; }
		if (n == 0) break;
		int b = 0;
		while (b < n) {
			struct linux_dirent64 *d = (struct linux_dirent64 *)(buf + b);
			const char *name = d->d_name;
			if (!(name[0] == '.' && name[1] == '\0') &&
			    !(name[0] == '.' && name[1] == '.' && name[2] == '\0')) {
				if (*count >= cap) {
					size_t ncap = cap * 2;
					entry_t *ni = (entry_t *)malloc(ncap * sizeof(entry_t));
					if (!ni) { break; }
					for (size_t i = 0; i < *count; i++) ni[i] = items[i];
					free(items);
					items = ni;
					cap = ncap;
				}
				items[*count].name = xstrdup(name);
				items[*count].type = d->d_type;
				if (items[*count].name) (*count)++;
			}
			b += d->d_reclen;
		}
	}
	sys_close(fd);

	/* sort */
	for (size_t i = 0; i < *count; i++) {
		for (size_t j = i + 1; j < *count; j++) {
			if (name_cmp(items[i].name, items[j].name) > 0) {
				entry_t tmp = items[i]; items[i] = items[j]; items[j] = tmp;
			}
		}
	}

	*out = items;
	return 0;
}

static void print_prefix(const char *prefix) {
	fputs(prefix, stdout);
}

static void walk(const char *path, const char *prefix) {
	entry_t *items = NULL;
	size_t count = 0;
	if (read_dir_entries(path, &items, &count) < 0) {
		print_prefix(prefix);
		fputs("[error opening dir]\n", stdout);
		return;
	}

	for (size_t i = 0; i < count; i++) {
		int last = (i + 1 == count);
		print_prefix(prefix);
		fputs(last ? "`-- " : "|-- ", stdout);
		fputs(items[i].name, stdout);

		int is_dir = (items[i].type == DT_DIR);
		char *child = path_join(path, items[i].name);

		/* If type unknown, probe */
		if (items[i].type == 0 && child) {
			int fd = sys_open(child, O_RDONLY | O_DIRECTORY, 0);
			if (fd >= 0) { is_dir = 1; sys_close(fd); }
		}

		if (is_dir) {
			g_dirs++;
			fputs("\n", stdout);
			if (child) {
				char np[1024];
				size_t p = 0;
				while (prefix[p] && p < sizeof(np) - 5) { np[p] = prefix[p]; p++; }
				const char *add = last ? "    " : "|   ";
				for (size_t k = 0; add[k] && p < sizeof(np) - 1; k++) np[p++] = add[k];
				np[p] = '\0';
				walk(child, np);
			}
		} else {
			g_files++;
			fputs("\n", stdout);
		}

		if (child) free(child);
		free(items[i].name);
	}
	free(items);
}

int main(int argc, char **argv) {
	if (argc <= 1) {
		const char *root = ".";
		fputs(root, stdout);
		fputs("\n", stdout);
		g_dirs = 0; g_files = 0;
		walk(root, "");
		printf("\n%lu directories, %lu files\n", (unsigned long)g_dirs, (unsigned long)g_files);
		return 0;
	}

	int rc = 0;
	for (int i = 1; i < argc; i++) {
		const char *root = argv[i];
		fputs(root, stdout);
		fputs("\n", stdout);
		g_dirs = 0; g_files = 0;
		walk(root, "");
		printf("\n%lu directories, %lu files\n", (unsigned long)g_dirs, (unsigned long)g_files);
		if (i + 1 < argc) fputs("\n", stdout);
	}
	return rc;
}
