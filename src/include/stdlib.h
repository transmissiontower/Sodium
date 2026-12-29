#ifndef SODIUM_STDLIB_H
#define SODIUM_STDLIB_H
#include "stdint.h"
#ifndef NULL
#define NULL ((void *)0)
#endif
typedef __SIZE_TYPE__ size_t;
void *malloc(unsigned int size);
void free(void *ptr);
void *realloc(void *ptr, unsigned int size);
#ifndef abs
#define abs(x) ((x) < 0 ? -(x) : (x))
#endif

#endif
