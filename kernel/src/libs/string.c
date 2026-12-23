#include "string.h" 

size_t strlen(char *str) {
	size_t s = 0;
	while (*str) {
		str++;
		s++;
	}
	return s;
}

int strcmp(const char *s1, const char *s2) {
	while (*s1 && (*s1 == *s2)) {
		s1++;
		s2++;
	}
	return *(const unsigned char *)s1 - *(const unsigned char *)s2;
}

