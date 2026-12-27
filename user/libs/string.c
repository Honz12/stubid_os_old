#include "string.h"
#include "stdlib.h"

void *memcpy(void *dest, const void *src, size_t n) {
	unsigned char *d = (unsigned char *)dest;
	const unsigned char *s = (const unsigned char *)src;
	for (size_t i = 0; i < n; i++) d[i] = s[i];
	return dest;
}

void *memmove(void *dest, const void *src, size_t n) {
	unsigned char *d = (unsigned char *)dest;
	const unsigned char *s = (const unsigned char *)src;
	if (d == s || n == 0) return dest;
	if (d < s) {
		for (size_t i = 0; i < n; i++) d[i] = s[i];
	} else {
		for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
	}
	return dest;
}

void *memset(void *s, int c, size_t n) {
	unsigned char *p = (unsigned char *)s;
	for (size_t i = 0; i < n; i++) p[i] = (unsigned char)c;
	return s;
}

int memcmp(const void *s1, const void *s2, size_t n) {
	const unsigned char *a = (const unsigned char *)s1;
	const unsigned char *b = (const unsigned char *)s2;
	for (size_t i = 0; i < n; i++) {
		if (a[i] != b[i]) return (int)a[i] - (int)b[i];
	}
	return 0;
}

void *memchr(const void *s, int c, size_t n) {
	const unsigned char *p = (const unsigned char *)s;
	for (size_t i = 0; i < n; i++) {
		if (p[i] == (unsigned char)c) return (void *)(p + i);
	}
	return NULL;
}

size_t strlen(const char *s) {
	size_t n = 0;
	while (s && s[n]) n++;
	return n;
}

size_t strnlen(const char *s, size_t maxlen) {
	size_t n = 0;
	while (s && n < maxlen && s[n]) n++;
	return n;
}

char *strcpy(char *dest, const char *src) {
	char *d = dest;
	while ((*d++ = *src++)) {}
	return dest;
}

char *strncpy(char *dest, const char *src, size_t n) {
	size_t i = 0;
	for (; i < n && src[i]; i++) dest[i] = src[i];
	for (; i < n; i++) dest[i] = '\0';
	return dest;
}

char *strcat(char *dest, const char *src) {
	char *d = dest;
	while (*d) d++;
	while ((*d++ = *src++)) {}
	return dest;
}

char *strncat(char *dest, const char *src, size_t n) {
	char *d = dest;
	while (*d) d++;
	size_t i = 0;
	for (; i < n && src[i]; i++) d[i] = src[i];
	d[i] = '\0';
	return dest;
}

int strcmp(const char *s1, const char *s2) {
	while (*s1 && *s1 == *s2) { s1++; s2++; }
	return (unsigned char)*s1 - (unsigned char)*s2;
}

int strncmp(const char *s1, const char *s2, size_t n) {
	for (size_t i = 0; i < n; i++) {
		unsigned char a = (unsigned char)s1[i];
		unsigned char b = (unsigned char)s2[i];
		if (a != b) return (int)a - (int)b;
		if (a == 0) return 0;
	}
	return 0;
}

char *strchr(const char *s, int c) {
	char ch = (char)c;
	for (;;) {
		if (*s == ch) return (char *)s;
		if (*s == '\0') return NULL;
		s++;
	}
}

char *strrchr(const char *s, int c) {
	char ch = (char)c;
	const char *last = NULL;
	for (;;) {
		if (*s == ch) last = s;
		if (*s == '\0') return (char *)last;
		s++;
	}
}

char *strstr(const char *haystack, const char *needle) {
	if (!*needle) return (char *)haystack;
	for (; *haystack; haystack++) {
		const char *h = haystack;
		const char *n = needle;
		while (*h && *n && *h == *n) { h++; n++; }
		if (!*n) return (char *)haystack;
	}
	return NULL;
}

char *strdup(const char *s) {
	size_t n = strlen(s);
	char *p = (char *)malloc(n + 1);
	if (!p) return NULL;
	memcpy(p, s, n + 1);
	return p;
}

char *strerror(int errnum) {
	switch (errnum) {
		case 0: return "Success";
		case 1: return "Operation not permitted";
		case 2: return "No such file or directory";
		case 3: return "No such process";
		case 5: return "I/O error";
		case 9: return "Bad file descriptor";
		case 11: return "Resource temporarily unavailable";
		case 12: return "Out of memory";
		case 13: return "Permission denied";
		case 14: return "Bad address";
		case 17: return "File exists";
		case 20: return "Not a directory";
		case 21: return "Is a directory";
		case 22: return "Invalid argument";
		case 24: return "Too many open files";
		case 25: return "Inappropriate ioctl for device";
		case 29: return "Illegal seek";
		case 30: return "Read-only file system";
		case 38: return "Function not implemented";
		case 39: return "Directory not empty";
		default: return "Unknown error";
	}
}

char *strpbrk(const char *s, const char *accept) {
	for (; *s; s++) {
		for (const char *a = accept; *a; a++) if (*s == *a) return (char *)s;
	}
	return NULL;
}

size_t strspn(const char *s, const char *accept) {
	size_t n = 0;
	for (; s[n]; n++) {
		int ok = 0;
		for (const char *a = accept; *a; a++) if (s[n] == *a) { ok = 1; break; }
		if (!ok) break;
	}
	return n;
}

size_t strcspn(const char *s, const char *reject) {
	size_t n = 0;
	for (; s[n]; n++) {
		for (const char *r = reject; *r; r++) if (s[n] == *r) return n;
	}
	return n;
}

static char *strtok_save = NULL;
char *strtok(char *str, const char *delim) {
	if (str) strtok_save = str;
	if (!strtok_save) return NULL;
	char *s = strtok_save;
	while (*s && strchr(delim, *s)) s++;
	if (!*s) { strtok_save = NULL; return NULL; }
	char *start = s;
	while (*s && !strchr(delim, *s)) s++;
	if (*s) { *s = '\0'; strtok_save = s + 1; }
	else strtok_save = NULL;
	return start;
}

void *mempcpy(void *dest, const void *src, size_t n) {
	return (char *)memcpy(dest, src, n) + n;
}

static int c_lower(int c){ return (c>='A'&&c<='Z')?c-('A'-'a'):c; }
int strcasecmp(const char *s1, const char *s2) {
	while (*s1 && c_lower((unsigned char)*s1) == c_lower((unsigned char)*s2)) { s1++; s2++; }
	return c_lower((unsigned char)*s1) - c_lower((unsigned char)*s2);
}
int strncasecmp(const char *s1, const char *s2, size_t n) {
	for (size_t i = 0; i < n; i++) {
		int a = c_lower((unsigned char)s1[i]);
		int b = c_lower((unsigned char)s2[i]);
		if (a != b) return a - b;
		if (a == 0) return 0;
	}
	return 0;
}
