#include "stdint.h"
#include "string.h"

void *memset(void *dest, int val, size_t n) {
    uint8_t *d = dest;
    while (n--)
        *d++ = (uint8_t)val;
    return dest;
}
void *memcpy(void *dest, const void *src, size_t n) {
    char *d = dest;
    const char *s = src;
    while (n--)
        *d++ = *s++;
    return dest;
}
void *memmove(void *dest, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dest;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        for (uint32_t i = 0; i < n; ++i) d[i] = s[i];
    } else if (d > s) {
        while (n) { --n; d[n] = s[n]; }
    }
    return dest;
}
void memcpy32(void *dest, const void *src, uint32_t count) {
    uint32_t *d = (uint32_t *)dest;
    const uint32_t *s = (const uint32_t *)src;
    while (count--)
        *d++ = *s++;
}
void memset32(void *dest, uint32_t val, uint32_t count) {
    uint32_t *d = (uint32_t *)dest;
    while (count--)
        *d++ = val;
}
uint32_t blend_colors(uint32_t fg, uint32_t bg, uint8_t alpha) {
    if (alpha == 255)
        return fg;
    if (alpha == 0)
        return bg;
    uint32_t r1 = (fg >> 16) & 0xFF;
    uint32_t g1 = (fg >> 8) & 0xFF;
    uint32_t b1 = fg & 0xFF;
    uint32_t r2 = (bg >> 16) & 0xFF;
    uint32_t g2 = (bg >> 8) & 0xFF;
    uint32_t b2 = bg & 0xFF;
    uint32_t inv_alpha = 255 - alpha;
    uint32_t r = (r1 * alpha + r2 * inv_alpha) >> 8;
    uint32_t g = (g1 * alpha + g2 * inv_alpha) >> 8;
    uint32_t b = (b1 * alpha + b2 * inv_alpha) >> 8;
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}
int memcmp(const void *s1, const void *s2, size_t n) {
    const unsigned char *p1 = s1, *p2 = s2;
    while (n--) {
        if (*p1 != *p2)
            return *p1 - *p2;
        p1++;
        p2++;
    }
    return 0;
}
