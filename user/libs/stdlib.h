#ifndef STUBID_STDLIB_H
#define STUBID_STDLIB_H

#include <stddef.h>

void *malloc(size_t size);
void free(void *ptr);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);

int atoi(const char *nptr);
long atol(const char *nptr);
int abs(int x);
long labs(long x);

void exit(int status) __attribute__((noreturn));

#endif /* STUBID_STDLIB_H */
