#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "user/runtime/libapi.h"
// AArch64 malloc results must also suit types with 16-byte alignment.
typedef struct __attribute__((aligned(16))) {
    uint32_t capacity;
} allocation_header_t;

static allocation_header_t *last_allocation;

static uint32_t aligned_size(uint32_t size) {
    if (!size || size > UINT32_MAX - 15 - sizeof(allocation_header_t))
        return 0;
    return (size + 15u) & ~15u;
}

void free(void *ptr) {
    (void)ptr;
}

void *malloc(uint32_t size) {
    uint32_t capacity = aligned_size(size);
    if (!capacity)
        return 0;
    int address = qk_sbrk(sizeof(allocation_header_t) + capacity);
    if (address == -1)
        return 0;
    last_allocation = (allocation_header_t *)(uintptr_t)address;
    last_allocation->capacity = capacity;
    return last_allocation + 1;
}

void *realloc(void *ptr, uint32_t new_size) {
    if (!ptr)
        return malloc(new_size);
    uint32_t capacity = aligned_size(new_size);
    if (!capacity)
        return 0;
    allocation_header_t *header = (allocation_header_t *)ptr - 1;
    if (capacity <= header->capacity)
        return ptr;
    if (header == last_allocation) {
        if (qk_sbrk(capacity - header->capacity) == -1)
            return 0;
        header->capacity = capacity;
        return ptr;
    }
    void *replacement = malloc(new_size);
    if (replacement)
        memcpy(replacement, ptr, header->capacity);
    return replacement;
}

int read(int fd, void *buf, unsigned int count) {
    return qk_read(fd, buf, count);
}
int write(int fd, const void *buf, unsigned int count) {
    return qk_write(fd, buf, count);
}

int memcmp(const void *s1, const void *s2, uint32_t n) {
    const uint8_t *p1 = s1, *p2 = s2;
    while (n--) {
        if (*p1 != *p2)
            return *p1 - *p2;
        p1++;
        p2++;
    }
    return 0;
}
void *memcpy(void *dest, const void *src, uint32_t n) {
    uint8_t *d = dest;
    const uint8_t *s = src;
    while (n--)
        *d++ = *s++;
    return dest;
}
void *memset(void *s, int c, uint32_t n) {
    uint8_t *p = s;
    while (n--)
        *p++ = (uint8_t)c;
    return s;
}
void *memmove(void *dest, const void *src, uint32_t n) {
    uint8_t *d = (uint8_t *)dest;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        while (n--)
            *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--)
            *--d = *--s;
    }
    return dest;
}
