#ifndef SODIUM_STRING_H
#define SODIUM_STRING_H
#include "stdint.h"
#ifndef NULL
#define NULL ((void *)0)
#endif
#ifndef __SIZE_TYPE__
typedef unsigned int size_t;
#else
typedef __SIZE_TYPE__ size_t;
#endif
void *memset(void *s, int c, size_t n);
void *memcpy(void *dest, const void *src, size_t n);
int memcmp(const void *s1, const void *s2, size_t n);
void *memchr(const void *s, int c, size_t n);
int strncmp(const char *s1, const char *s2, size_t n);
void *memmove(void *dest, const void *src, size_t n);
size_t strlen(const char *str);
char *strchr(const char *str, int character);
char *strrchr(const char *str, int character);
unsigned int strcspn(const char *str, const char *reject);
unsigned int strspn(const char *str, const char *accept);
char *strpbrk(const char *str, const char *accept);
char *strerror(int error_number);
#endif
