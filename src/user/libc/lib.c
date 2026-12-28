#include "stdint.h"
#include "string.h"
#include "user/libc/libapi.h"
typedef struct alloc_block {
    struct alloc_block *previous;
    struct alloc_block *next;
    uint32_t size;
    uint32_t free;
} alloc_block_t;
static alloc_block_t *alloc_first;
static alloc_block_t *alloc_last;
#define ALLOC_ALIGN 16U
#define ALLOC_HEADER ((uint32_t)((sizeof(alloc_block_t) + ALLOC_ALIGN - 1) & ~(ALLOC_ALIGN - 1)))
char *strerror(int error_number) {
    static char message[32];
    static const char prefix[] = "error ";
    uint32_t i = 0;
    while (prefix[i]) { message[i] = prefix[i]; ++i; }
    uint32_t value = error_number < 0 ? (uint32_t)(-error_number) : (uint32_t)error_number;
    char digits[10]; uint32_t n = 0;
    do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value && n < sizeof(digits));
    while (n) message[i++] = digits[--n];
    message[i] = 0;
    return message;
}
char *getenv(const char *name) {
    static char value[256];
    if (!name || qk_getenv(name, value, sizeof(value)) != 0) return 0;
    return value;
}
void qsort(void *base, size_t count, size_t size,
           int (*compare)(const void *, const void *)) {
    uint8_t *bytes = (uint8_t *)base;
    if (!compare || !size || count < 2 || count > UINT32_MAX / size) return;
    for (uint32_t i = 1; i < count; ++i) {
        uint32_t j = i;
        while (j && compare(bytes + (j - 1) * size, bytes + j * size) > 0) {
            for (uint32_t k = 0; k < size; ++k) {
                uint8_t t = bytes[(j - 1) * size + k];
                bytes[(j - 1) * size + k] = bytes[j * size + k];
                bytes[j * size + k] = t;
            }
            --j;
        }
    }
}
void *bsearch(const void *key, const void *base, size_t count,
              size_t size, int (*compare)(const void *, const void *)) {
    const uint8_t *bytes = (const uint8_t *)base;
    if (!key || !base || !compare || !size || count > UINT32_MAX / size) return 0;
    uint32_t low = 0, high = count;
    while (low < high) {
        uint32_t mid = low + (high - low) / 2;
        const void *item = bytes + mid * size;
        int order = compare(key, item);
        if (order < 0) high = mid;
        else if (order > 0) low = mid + 1;
        else return (void *)item;
    }
    return 0;
}
void free(void *ptr) {
    if (!ptr) return;
    for (alloc_block_t *block = alloc_first; block; block = block->next) {
        if ((void *)((uint8_t *)block + ALLOC_HEADER) != ptr) continue;
        if (block->free) return;
        block->free = 1;
        if (block->next && block->next->free &&
            (uint8_t *)block + ALLOC_HEADER + block->size == (uint8_t *)block->next) {
            alloc_block_t *next = block->next;
            block->size += ALLOC_HEADER + next->size;
            block->next = next->next;
            if (block->next) block->next->previous = block; else alloc_last = block;
        }
        if (block->previous && block->previous->free &&
            (uint8_t *)block->previous + ALLOC_HEADER + block->previous->size == (uint8_t *)block) {
            alloc_block_t *previous = block->previous;
            previous->size += ALLOC_HEADER + block->size;
            previous->next = block->next;
            if (previous->next) previous->next->previous = previous; else alloc_last = previous;
        }
        return;
    }
}
void *malloc(size_t size) {
    if (size == 0)
        return 0;
    if (size > UINT32_MAX - ALLOC_HEADER - ALLOC_ALIGN) return 0;
    uint32_t aligned = ((uint32_t)size + ALLOC_ALIGN - 1) & ~(ALLOC_ALIGN - 1);
    for (alloc_block_t *block = alloc_first; block; block = block->next) {
        if (!block->free || block->size < aligned) continue;
        if (block->size >= aligned + ALLOC_HEADER + ALLOC_ALIGN) {
            alloc_block_t *split = (alloc_block_t *)((uint8_t *)block + ALLOC_HEADER + aligned);
            split->previous = block; split->next = block->next;
            split->size = block->size - aligned - ALLOC_HEADER; split->free = 1;
            if (split->next) split->next->previous = split; else alloc_last = split;
            block->next = split; block->size = aligned;
        }
        block->free = 0;
        return (uint8_t *)block + ALLOC_HEADER;
    }
    uint32_t total = ALLOC_HEADER + aligned;
    int res = qk_sbrk(total);
    if (res < 0) return 0;
    alloc_block_t *block = (alloc_block_t *)(uintptr_t)(uint32_t)res;
    block->previous = alloc_last; block->next = 0; block->size = aligned; block->free = 0;
    if (alloc_last) alloc_last->next = block; else alloc_first = block;
    alloc_last = block;
    return (uint8_t *)block + ALLOC_HEADER;
}
void *calloc(size_t count, size_t size) {
    if (size && count > UINT32_MAX / size) return 0;
    size_t total = count * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}
char *strdup(const char *string) {
    if (!string) return 0;
    uint32_t length = strlen(string) + 1;
    char *copy = malloc(length);
    if (copy) memcpy(copy, string, length);
    return copy;
}
void *realloc(void *ptr, size_t new_size) {
    if (!ptr) return malloc(new_size);
    if (new_size == 0) { free(ptr); return 0; }
    alloc_block_t *block = alloc_first;
    while (block && (void *)((uint8_t *)block + ALLOC_HEADER) != ptr) block = block->next;
    if (!block || block->free) return 0;
    if (new_size <= block->size) return ptr;
    void *replacement = malloc(new_size);
    if (!replacement) return 0;
    memcpy(replacement, ptr, block->size);
    free(ptr);
    return replacement;
}

void memcpy32(void *dest, const void *src, uint32_t count_bytes) {
    uint32_t *d = (uint32_t *)dest;
    const uint32_t *s = (const uint32_t *)src;
    uint32_t n = count_bytes / 4;
    while (n--)
        *d++ = *s++;
}
void memset32(void *dest, uint32_t val, uint32_t count_dwords) {
    uint32_t *d = (uint32_t *)dest;
    while (count_dwords--)
        *d++ = val;
}
int memcmp(const void *s1, const void *s2, size_t n) {
    const uint8_t *p1 = s1, *p2 = s2;
    while (n--) {
        if (*p1 != *p2)
            return *p1 - *p2;
        p1++;
        p2++;
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    for (uint32_t i = 0; i < n; ++i) if (p[i] == (unsigned char)c) return (void *)(p + i);
    return 0;
}
char *strchr(const char *str, int character) {
    if (!str) return 0;
    unsigned char c = (unsigned char)character;
    do { if ((unsigned char)*str == c) return (char *)str; } while (*str++);
    return 0;
}
char *strrchr(const char *str, int character) {
    if (!str) return 0;
    unsigned char c = (unsigned char)character;
    const char *last = 0;
    do { if ((unsigned char)*str == c) last = str; } while (*str++);
    return (char *)last;
}
uint32_t strcspn(const char *str, const char *reject) {
    uint32_t n = 0;
    while (str[n] && !strchr(reject, (unsigned char)str[n])) ++n;
    return n;
}
uint32_t strspn(const char *str, const char *accept) {
    uint32_t n = 0;
    while (str[n] && strchr(accept, (unsigned char)str[n])) ++n;
    return n;
}
char *strpbrk(const char *str, const char *accept) {
    if (!str || !accept) return 0;
    for (; *str; ++str) if (strchr(accept, (unsigned char)*str)) return (char *)str;
    return 0;
}
void *memcpy(void *dest, const void *src, size_t n) {
    uint8_t *d = dest;
    const uint8_t *s = src;
    while (n--)
        *d++ = *s++;
    return dest;
}
void *memset(void *s, int c, size_t n) {
    uint8_t *p = s;
    while (n--)
        *p++ = (uint8_t)c;
    return s;
}
void *memmove(void *dest, const void *src, size_t n) {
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
