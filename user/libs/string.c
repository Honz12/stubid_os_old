#include "string.h"

int strcmp(const char *s1, const char *s2) {
	while (*s1 && *s1 == *s2) {
		s1++;
		s2++;
	}

	return (unsigned char)*s1 - (unsigned char)*s2;
}
int strlen(const char *s) {
	int n = 0;

	while (s[n]) {
		n++;
	}

	return n;
}

