#include <stdio.h>

static size_t cstrlen(const char *s) {
	size_t n = 0;
	while (s && s[n]) n++;
	return n;
}

static void putstr_err(const char *s) {
	if (s) fwrite(s, 1, cstrlen(s), stderr);
}

static int cat_fd_path(const char *path) {
	FILE *f = fopen(path, "r");
	if (!f) {
		putstr_err("cat: cannot open: ");
		putstr_err(path);
		putstr_err("\n");
		return 1;
	}

	char buf[512];
	int rc = 0;
	for (;;) {
		size_t n = fread(buf, 1, sizeof(buf), f);
		if (n > 0) {
			size_t written = fwrite(buf, 1, n, stdout);
			if (written != n) {
				putstr_err("cat: write error\n");
				rc = 1;
				break;
			}
		}
		if (n < sizeof(buf)) {
			if (ferror(f)) {
				putstr_err("cat: read error: ");
				putstr_err(path);
				putstr_err("\n");
				rc = 1;
			}
			break;
		}
	}

	fclose(f);
	return rc;
}

static int cat_stdin(void) {
	char buf[256];
	for (;;) {
		size_t n = fread(buf, 1, sizeof(buf), stdin);
		if (n > 0) {
			if (fwrite(buf, 1, n, stdout) != n) {
				putstr_err("cat: write error\n");
				return 1;
			}
		}
		if (n < sizeof(buf)) {
			if (ferror(stdin)) {
				putstr_err("cat: read error: stdin\n");
				return 1;
			}
			break;
		}
	}
	return 0;
}

int main(int argc, char **argv) {
	if (argc <= 1) {
		return cat_stdin();
	}

	int rc = 0;
	for (int i = 1; i < argc; i++) {
		const char *path = argv[i];
		if (path[0] == '-' && path[1] == '\0') {
			if (cat_stdin() != 0) rc = 1;
		} else {
			if (cat_fd_path(path) != 0) rc = 1;
		}
	}
	return rc;
}
