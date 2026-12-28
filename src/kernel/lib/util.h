#ifndef UTIL_H
#define UTIL_H
#include "stdint.h"
#include "string.h"
void memset32(void *dest, uint32_t val, uint32_t count);
void memcpy32(void *dest, const void *src, uint32_t count);
uint32_t blend_colors(uint32_t fg, uint32_t bg, uint8_t alpha);
#define CEIL_DIV(a, b) (((a + b) - 1) / b)
#endif
