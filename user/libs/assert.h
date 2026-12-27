#ifndef STUBID_ASSERT_H
#define STUBID_ASSERT_H

#include <stdio.h>
#include <stdlib.h>

#ifdef NDEBUG
#define assert(x) ((void)0)
#else
#define assert(x) ((void)((x) || (fprintf(stderr, "assertion failed: %s (%s:%d)\n", #x, __FILE__, __LINE__), abort(), 0)))
#endif

#endif
