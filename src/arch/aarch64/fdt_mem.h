#ifndef FDT_MEM_H
#define FDT_MEM_H
#include "stdint.h"

static inline uint32_t fdt_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static inline uint64_t fdt_cells(const uint8_t *p, uint32_t cells) {
    uint64_t v = 0;
    for (uint32_t i = 0; i < cells; i++)
        v = (v << 32) | fdt_be32(p + i * 4);
    return v;
}

static inline int fdt_str_eq(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static inline int fdt_str_prefix(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s++ != *prefix++)
            return 0;
    }
    return 1;
}

static inline uint64_t fdt_find_ram_size(const uint8_t *fdt, uint32_t max_len, uint64_t ram_base) {
    if (max_len < 40 || fdt_be32(fdt) != 0xd00dfeedU)
        return 0;
    uint32_t total = fdt_be32(fdt + 4);
    uint32_t off_struct = fdt_be32(fdt + 8);
    uint32_t off_str = fdt_be32(fdt + 12);
    if (total < 40 || total > max_len || off_struct >= total || off_str >= total)
        return 0;

    const uint8_t *p = fdt + off_struct;
    const uint8_t *end = fdt + total;
    uint32_t ac = 2, sc = 1, depth = 0;
    int in_mem = 0;

    while (p + 4 <= end) {
        uint32_t tok = fdt_be32(p);
        p += 4;
        if (tok == 1) {
            const char *name = (const char *)p;
            uint32_t n = 0;
            while (p + n < end && p[n])
                n++;
            if (p + n >= end)
                return 0;
            p += (n + 1 + 3) & ~3U;
            depth++;
            in_mem = (depth == 2 && fdt_str_prefix(name, "memory"));
        } else if (tok == 2) {
            if (depth == 0)
                return 0;
            if (depth == 2)
                in_mem = 0;
            depth--;
        } else if (tok == 3) {
            if (p + 8 > end)
                return 0;
            uint32_t len = fdt_be32(p);
            uint32_t nameoff = fdt_be32(p + 4);
            const uint8_t *data = p + 8;
            if (len > (uint32_t)(end - data) || off_str + nameoff >= total)
                return 0;
            p = data + ((len + 3) & ~3U);
            const char *pn = (const char *)fdt + off_str + nameoff;
            if (depth == 1) {
                if (fdt_str_eq(pn, "#address-cells") && len >= 4)
                    ac = fdt_be32(data);
                else if (fdt_str_eq(pn, "#size-cells") && len >= 4)
                    sc = fdt_be32(data);
            } else if (in_mem && fdt_str_eq(pn, "reg")) {
                if (ac == 0 || ac > 2 || sc == 0 || sc > 2)
                    return 0;
                uint32_t entry = (ac + sc) * 4;
                for (uint32_t o = 0; o + entry <= len; o += entry) {
                    uint64_t base = fdt_cells(data + o, ac);
                    uint64_t size = fdt_cells(data + o + ac * 4, sc);
                    if (ram_base >= base && ram_base < base + size)
                        return base + size - ram_base;
                }
            }
        } else if (tok == 4) {
            continue;
        } else if (tok == 9) {
            break;
        } else {
            return 0;
        }
    }
    return 0;
}
#endif
