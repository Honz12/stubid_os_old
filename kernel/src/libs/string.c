#include "string.h" 

size_t strlen(char *str) {
	size_t s = 0;
	while (*str) {
		str++;
		s++;
	}
	return s;
}
