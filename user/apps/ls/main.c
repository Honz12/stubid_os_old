#if defined(__linux__) && __STDC_HOSTED__
#define _XOPEN_SOURCE 700
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#ifndef DT_UNKNOWN
#define DT_UNKNOWN 0
#endif
#ifndef DT_DIR
#define DT_DIR 4
#endif
#else
#include <syscalls.h>
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIR_COLOR "\x1b[34m"
#define COLOR_RESET "\x1b[0m"

struct ls_entry {
	char *name;
	int is_dir;
	int has_size;
	unsigned long long size;
};

static int name_cmp(const char *a, const char *b) {
	while (*a && *b) {
		unsigned char ca = (unsigned char)*a;
		unsigned char cb = (unsigned char)*b;
		if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
		if (ca != cb) return (int)ca - (int)cb;
		a++;
		b++;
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
	size_t total = bl + (need_slash ? 1 : 0) + nl + 1;
	char *p = (char *)malloc(total);
	if (!p) return NULL;
	size_t j = 0;
	for (size_t i = 0; i < bl; i++) p[j++] = base[i];
	if (need_slash) p[j++] = '/';
	for (size_t i = 0; i < nl; i++) p[j++] = name[i];
	p[j] = '\0';
	return p;
}

static void sort_entries(struct ls_entry *items, size_t count) {
	for (size_t i = 0; i < count; i++) {
		for (size_t j = i + 1; j < count; j++) {
			if (name_cmp(items[i].name, items[j].name) > 0) {
				struct ls_entry tmp = items[i];
				items[i] = items[j];
				items[j] = tmp;
			}
		}
	}
}

static void free_entries(struct ls_entry *items, size_t count) {
	if (!items) return;
	for (size_t i = 0; i < count; i++) free(items[i].name);
	free(items);
}

static int add_entry(struct ls_entry **items, size_t *count, size_t *cap,
                     const char *name, int is_dir, int has_size, unsigned long long size) {
	if (*count >= *cap) {
		size_t ncap = (*cap == 0) ? 16 : (*cap * 2);
		struct ls_entry *nitems = (struct ls_entry *)malloc(ncap * sizeof(*nitems));
		if (!nitems) return -1;
		for (size_t i = 0; i < *count; i++) nitems[i] = (*items)[i];
		free(*items);
		*items = nitems;
		*cap = ncap;
	}
	(*items)[*count].name = xstrdup(name);
	if (!(*items)[*count].name) return -1;
	(*items)[*count].is_dir = is_dir;
	(*items)[*count].has_size = has_size;
	(*items)[*count].size = size;
	(*count)++;
	return 0;
}

#if defined(__linux__) && __STDC_HOSTED__

static int probe_dir(const char *full_path) {
	struct stat st;
	if (stat(full_path, &st) != 0) return 0;
	return S_ISDIR(st.st_mode) ? 1 : 0;
}

static int get_file_size(const char *full_path, unsigned long long *out) {
	struct stat st;
	if (stat(full_path, &st) != 0) return -1;
	*out = (unsigned long long)st.st_size;
	return 0;
}

static int read_dir(const char *path, bool show_hidden, struct ls_entry **out, size_t *count) {
	*out = NULL;
	*count = 0;
	size_t cap = 0;

	DIR *dir = opendir(path);
	if (!dir) return -1;

	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		const char *name = de->d_name;
		if (!show_hidden && name[0] == '.') continue;
		if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;

		char *full = path_join(path, name);
		if (!full) { closedir(dir); free_entries(*out, *count); *out = NULL; *count = 0; return -1; }

		int is_dir = 0;
		if (de->d_type == DT_DIR) is_dir = 1;
		else if (de->d_type == DT_UNKNOWN) is_dir = probe_dir(full);
		else is_dir = 0;

		unsigned long long size = 0;
		int has_size = (get_file_size(full, &size) == 0) ? 1 : 0;
		free(full);

		if (add_entry(out, count, &cap, name, is_dir, has_size, size) != 0) {
			closedir(dir);
			free_entries(*out, *count);
			*out = NULL; *count = 0;
			return -1;
		}
	}
	closedir(dir);
	sort_entries(*out, *count);
	return 0;
}

#else /* StubidOS */

struct linux_dirent64 {
	uint64_t d_ino;
	int64_t  d_off;
	uint16_t d_reclen;
	uint8_t  d_type;
	char     d_name[];
};

#define DT_UNKNOWN 0
#define DT_DIR     4

static int probe_dir(const char *full_path) {
	int fd = sys_open(full_path, O_RDONLY | O_DIRECTORY, 0);
	if (fd >= 0) {
		sys_close(fd);
		return 1;
	}
	return 0;
}

static int get_file_size(const char *full_path, unsigned long long *out) {
	int fd = sys_open(full_path, O_RDONLY, 0);
	if (fd < 0) return -1;
	long end = sys_lseek(fd, 0, SEEK_END);
	sys_close(fd);
	if (end < 0) return -1;
	*out = (unsigned long long)end;
	return 0;
}

static int read_dir(const char *path, bool show_hidden, struct ls_entry **out, size_t *count) {
	*out = NULL;
	*count = 0;
	size_t cap = 0;

	int fd = sys_open(path, O_RDONLY | O_DIRECTORY, 0);
	if (fd < 0) fd = sys_open(path, O_RDONLY, 0);
	if (fd < 0) return -1;

	char buf[1024];
	for (;;) {
		int n = sys_getdents64(fd, buf, sizeof(buf));
		if (n < 0) {
			sys_close(fd);
			free_entries(*out, *count);
			*out = NULL; *count = 0;
			return -1;
		}
		if (n == 0) break;

		int b = 0;
		while (b < n) {
			struct linux_dirent64 *d = (struct linux_dirent64 *)(buf + b);
			const char *name = d->d_name;
			b += d->d_reclen;

			if (!name[0]) continue;
			if (!show_hidden && name[0] == '.') continue;
			if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;

			char *full = path_join(path, name);
			if (!full) {
				sys_close(fd);
				free_entries(*out, *count);
				*out = NULL; *count = 0;
				return -1;
			}

			int is_dir = (d->d_type == DT_DIR) ? 1 : 0;
			if (d->d_type == DT_UNKNOWN) is_dir = probe_dir(full);

			unsigned long long size = 0;
			int has_size = 0;
			if (!is_dir) {
				if (get_file_size(full, &size) == 0) has_size = 1;
			} else {
				/* directories: try to report size too (lseek may fail) */
				if (get_file_size(full, &size) == 0) has_size = 1;
			}
			free(full);

			if (add_entry(out, count, &cap, name, is_dir, has_size, size) != 0) {
				sys_close(fd);
				free_entries(*out, *count);
				*out = NULL; *count = 0;
				return -1;
			}
		}
	}

	sys_close(fd);
	sort_entries(*out, *count);
	return 0;
}

#endif

static void print_entry(const struct ls_entry *e, bool show_long) {
	if (show_long) {
		if (e->has_size) {
			printf("%10llu ", e->size);
		} else {
			printf("%10s ", "-");
		}
	}

	if (e->is_dir) {
		printf(DIR_COLOR "%s" COLOR_RESET, e->name);
	} else {
		printf("%s", e->name);
	}

	if (show_long) {
		printf("\n");
	} else {
		printf("  ");
	}
}

static int ls_path(const char *path, bool show_hidden, bool show_long, bool print_header) {
	struct ls_entry *items = NULL;
	size_t count = 0;

	if (print_header) {
		printf("%s:\n", path);
	}

	if (read_dir(path, show_hidden, &items, &count) != 0) {
		printf("ls: cannot access '%s'\n", path);
		return 1;
	}

	for (size_t i = 0; i < count; i++) {
		print_entry(&items[i], show_long);
	}

	if (!show_long && count > 0) {
		printf("\n");
	}

	free_entries(items, count);
	return 0;
}

int main(int argc, char **argv) {
	bool show_hidden = false;
	bool show_long = false;
	const char *paths[64];
	int path_count = 0;

	for (int a = 1; a < argc; a++) {
		char *arg = argv[a];
		if (arg[0] == '-' && arg[1] != '\0') {
			/* treat "-" alone as path, not options */
			if (arg[1] == '-' && arg[2] == '\0') {
				/* end of options */
				for (int j = a + 1; j < argc && path_count < 64; j++) {
					paths[path_count++] = argv[j];
				}
				break;
			}
			for (size_t i = 1; arg[i]; i++) {
				switch (arg[i]) {
					case 'a': show_hidden = true; break;
					case 'l': show_long = true; break;
					default:
						printf("ls: unknown option '-%c'\n", arg[i]);
						break;
				}
			}
		} else {
			if (path_count < 64) paths[path_count++] = arg;
			else printf("ls: too many paths, ignoring '%s'\n", arg);
		}
	}

	if (path_count == 0) {
		paths[path_count++] = ".";
	}

	int rc = 0;
	for (int i = 0; i < path_count; i++) {
		if (ls_path(paths[i], show_hidden, show_long, path_count > 1) != 0) rc = 1;
		if (path_count > 1 && i + 1 < path_count) printf("\n");
	}

	return rc;
}
