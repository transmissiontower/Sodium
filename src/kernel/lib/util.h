#ifndef UTIL_H
#define UTIL_H
#include "stdint.h"
void *memset(void *dest, char val, uint32_t count);
void memset32(void *dest, uint32_t val, uint32_t count);
void memcpy(void *dest, const void *src, uint32_t count);
void memcpy32(void *dest, const void *src, uint32_t count);
char *strncpy(char *dest, const char *src, uint32_t n);
int memcmp(const void *s1, const void *s2, uint32_t n);
uint32_t blend_colors(uint32_t fg, uint32_t bg, uint8_t alpha);
#define CEIL_DIV(a, b) (((a + b) - 1) / b)
#endif
