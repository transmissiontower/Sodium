#include "user/libui/gfx.h"
#include "stdlib.h"
#include "user/libc/libapi.h"
static uint32_t local_isqrt64(uint64_t n) {
    uint64_t res = 0;
    uint64_t bit = 1ULL << 62;
    while (bit > n)
        bit >>= 2;
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else
            res >>= 1;
        bit >>= 2;
    }
    return (uint32_t)res;
}
uint32_t gfx_blend_colors(uint32_t fg, uint32_t bg, uint8_t alpha) {
    if (alpha == 255)
        return fg;
    if (alpha == 0)
        return bg;
    uint32_t r1 = (fg >> 16) & 0xFF, g1 = (fg >> 8) & 0xFF, b1 = fg & 0xFF;
    uint32_t r2 = (bg >> 16) & 0xFF, g2 = (bg >> 8) & 0xFF, b2 = bg & 0xFF;
    uint32_t inv = 255 - alpha;
    uint32_t r = (r1 * alpha + r2 * inv) >> 8;
    uint32_t g = (g1 * alpha + g2 * inv) >> 8;
    uint32_t b = (b1 * alpha + b2 * inv) >> 8;
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}
void gfx_put_pixel_aa(gfx_context_t *ctx, int x, int y, uint32_t color, uint8_t alpha) {
    if (x < 0 || x >= (int)ctx->width || y < 0 || y >= (int)ctx->height)
        return;
    uint32_t *row = (uint32_t *)((uint8_t *)ctx->buffer + (uint32_t)y * ctx->pitch);
    row[x] = gfx_blend_colors(color, row[x], alpha);
}
void gfx_rect_fill(gfx_context_t *ctx, int x, int y, int w, int h, uint32_t color) {
    for (int i = 0; i < h; i++) {
        int py = y + i;
        if (py < 0 || py >= (int)ctx->height)
            continue;
        for (int j = 0; j < w; j++) {
            int px = x + j;
            if (px < 0 || px >= (int)ctx->width)
                continue;
            uint32_t *row = (uint32_t *)((uint8_t *)ctx->buffer + (uint32_t)py * ctx->pitch);
            row[px] = color;
        }
    }
}
void gfx_rect_rounded_fill(gfx_context_t *ctx, int x, int y, int w, int h, int r, uint32_t color) {
    if (r <= 0) {
        gfx_rect_fill(ctx, x, y, w, h, color);
        return;
    }
    gfx_rect_fill(ctx, x + r, y, w - 2 * r, h, color);
    gfx_rect_fill(ctx, x, y + r, r, h - 2 * r, color);
    gfx_rect_fill(ctx, x + w - r, y + r, r, h - 2 * r, color);
    int r_fp = r << 8;
    int centers[4][2] = {{x + r, y + r},
                         {x + w - r - 1, y + r},
                         {x + r, y + h - r - 1},
                         {x + w - r - 1, y + h - r - 1}};
    for (int j = 0; j <= r; j++) {
        for (int i = 0; i <= r; i++) {
            int di = 2 * i - 1;
            int dj = 2 * j - 1;
            uint32_t dist = local_isqrt64(((uint64_t)di * di + (uint64_t)dj * dj) << 14);
            int alpha = r_fp - (int)dist + 128;
            if (alpha <= 0)
                continue;
            if (alpha > 255)
                alpha = 255;
            gfx_put_pixel_aa(ctx, centers[0][0] - i, centers[0][1] - j, color, (uint8_t)alpha);
            gfx_put_pixel_aa(ctx, centers[1][0] + i, centers[1][1] - j, color, (uint8_t)alpha);
            gfx_put_pixel_aa(ctx, centers[2][0] - i, centers[2][1] + j, color, (uint8_t)alpha);
            gfx_put_pixel_aa(ctx, centers[3][0] + i, centers[3][1] + j, color, (uint8_t)alpha);
        }
    }
}
void gfx_draw_shadow(gfx_context_t *ctx, int x, int y, int w, int h, int r, uint8_t opacity) {
    int s_size = 6;
    for (int j = -s_size; j < h + s_size; j++) {
        for (int i = -s_size; i < w + s_size; i++) {
            int dx = (i < r) ? r - i : (i >= w - r ? i - (w - r - 1) : 0);
            int dy = (j < r) ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
            uint32_t dist;
            if (dx > 0 && dy > 0)
                dist = local_isqrt64(((uint64_t)dx * dx + (uint64_t)dy * dy) << 16) >> 8;
            else
                dist = (uint32_t)((dx > dy) ? dx : dy);
            if (i >= 0 && i < w && j >= 0 && j < h && dist < (uint32_t)r)
                continue;
            if (dist < (uint32_t)(r + s_size)) {
                int factor = (dist < (uint32_t)r) ? 0 : (int)(dist - (uint32_t)r);
                uint8_t a = (uint8_t)((s_size - factor) * (int)opacity / s_size);
                if (a > 2)
                    gfx_put_pixel_aa(ctx, x + i + 2, y + j + 2, 0, a);
            }
        }
    }
}
void gfx_draw_sprite(gfx_context_t *ctx, int x, int y, int w, int h, const uint8_t *data,
                     const uint32_t *palette) {
    for (int i = 0; i < h; i++) {
        for (int j = 0; j < w; j++) {
            int px = x + j, py = y + i;
            if (px < 0 || px >= (int)ctx->width || py < 0 || py >= (int)ctx->height)
                continue;
            uint8_t idx = data[i * w + j];
            if (idx != 0)
                ((uint32_t *)((uint8_t *)ctx->buffer + (uint32_t)py * ctx->pitch))[px] = palette[idx];
        }
    }
}
uint8_t *corner_mask_texture(int r) {
    if (r <= 0 || r > 32767)
        return 0;
    uint8_t *mask = malloc(r * r);
    if (!mask)
        return 0;
    int r_fp = r << 8;
    for (int j = 0; j < r; j++) {
        for (int i = 0; i < r; i++) {
            int di = 2 * (r - i) - 1;
            int dj = 2 * (r - j) - 1;
            uint32_t dist = local_isqrt64(((uint64_t)di * di + (uint64_t)dj * dj) << 14);
            int alpha = r_fp - (int)dist + 128;
            if (alpha < 0)
                alpha = 0;
            if (alpha > 255)
                alpha = 255;
            mask[j * r + i] = (uint8_t)alpha;
        }
    }
    return mask;
}
