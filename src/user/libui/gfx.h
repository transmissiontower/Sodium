#ifndef UGFX_H
#define UGFX_H
#include <stdint.h>
typedef struct {
    uint32_t *buffer;
    uint32_t width;
    uint32_t height;
    uint32_t pitch; /* Bytes between rows. */
} gfx_context_t;
typedef struct {
    int x, y;
} gfx_point_t;

void memcpy32(void *dest, const void *src, uint32_t count_bytes);
void memset32(void *dest, uint32_t val, uint32_t count_dwords);

void gfx_rect_fill(gfx_context_t *ctx, int x, int y, int w, int h, uint32_t color);
void gfx_rect_rounded_fill(gfx_context_t *ctx, int x, int y, int w, int h, int r, uint32_t color);
void gfx_ellipse_fill(gfx_context_t *ctx, int x, int y, int w, int h, uint32_t color);
void gfx_draw_line(gfx_context_t *ctx, int x0, int y0, int x1, int y1, int width, uint32_t color);
#define GFX_POLYGON_MAX_POINTS 256
void gfx_polygon_fill(gfx_context_t *ctx, const gfx_point_t *points, uint32_t count, uint32_t color);
void gfx_draw_shadow(gfx_context_t *ctx, int x, int y, int w, int h, int r, uint8_t opacity);
void gfx_draw_sprite(gfx_context_t *ctx, int x, int y, int w, int h, const uint8_t *data,
                     const uint32_t *palette);
void gfx_put_pixel_aa(gfx_context_t *ctx, int x, int y, uint32_t color, uint8_t alpha);
uint32_t gfx_blend_colors(uint32_t fg, uint32_t bg, uint8_t alpha);
#endif
