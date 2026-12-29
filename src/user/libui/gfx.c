#include "user/libui/gfx.h"
#include <stdlib.h>
#include <math.h>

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
    uint32_t r = (r1 * alpha + r2 * inv + 127) / 255;
    uint32_t g = (g1 * alpha + g2 * inv + 127) / 255;
    uint32_t b = (b1 * alpha + b2 * inv + 127) / 255;
    return 0xFF000000 | (r << 16) | (g << 8) | b;
}
void gfx_put_pixel_aa(gfx_context_t *ctx, int x, int y, uint32_t color, uint8_t alpha) {
    if (x < 0 || x >= (int)ctx->width || y < 0 || y >= (int)ctx->height)
        return;
    uint32_t *row = (uint32_t *)((uint8_t *)ctx->buffer + (uint32_t)y * ctx->pitch);
    row[x] = gfx_blend_colors(color, row[x], alpha);
}
typedef struct {
    int x0, y0, x1, y1;
} draw_bounds_t;

static int clip_edge(int64_t edge, int limit) {
    if (edge <= 0)
        return 0;
    return edge >= limit ? limit : (int)edge;
}

static draw_bounds_t clip_bounds(const gfx_context_t *ctx, int64_t x0, int64_t y0,
                                 int64_t x1, int64_t y1) {
    return (draw_bounds_t){clip_edge(x0, ctx->width), clip_edge(y0, ctx->height),
                           clip_edge(x1, ctx->width), clip_edge(y1, ctx->height)};
}

static uint32_t *pixel_row(gfx_context_t *ctx, int y) {
    return (uint32_t *)((uint8_t *)ctx->buffer + (size_t)y * ctx->pitch);
}

void gfx_rect_fill(gfx_context_t *ctx, int x, int y, int w, int h, uint32_t color) {
    draw_bounds_t b = clip_bounds(ctx, x, y, (int64_t)x + w, (int64_t)y + h);
    if (b.x0 >= b.x1)
        return;
    for (int py = b.y0; py < b.y1; ++py) {
        uint32_t *row = pixel_row(ctx, py);
        for (int px = b.x0; px < b.x1; ++px)
            row[px] = color;
    }
}

static double min_double(double a, double b) { return a < b ? a : b; }
static double max_double(double a, double b) { return a > b ? a : b; }

static uint8_t area_to_coverage(double area) {
    return (uint8_t)(min_double(area, 1.0) * 255.0 + 0.5);
}

static uint8_t ellipse_coverage(double x, double y, double rx, double ry) {
    double near_x = max_double(max_double(x, -x - 1), 0) / rx;
    double near_y = max_double(max_double(y, -y - 1), 0) / ry;
    if (near_x * near_x + near_y * near_y >= 1)
        return 0;
    double far_x = max_double(-x, x + 1) / rx;
    double far_y = max_double(-y, y + 1) / ry;
    if (far_x * far_x + far_y * far_y <= 1)
        return 255;

    const int rows = 128;
    double top = max_double(y, -ry);
    double bottom = min_double(y + 1, ry);
    double step = (bottom - top) / rows;
    double area = 0;
    for (int i = 0; i < rows; ++i) {
        double dy = (top + (i + 0.5) * step) / ry;
        double squared = (1 - dy) * (1 + dy);
        double factor = 1;
        while (squared > 0 && squared < 0.25) {
            squared *= 4;
            factor *= 0.5;
        }
        double half_width = rx * factor * sqrt(squared);
        area += max_double(0, min_double(x + 1, half_width) - max_double(x, -half_width));
    }
    return area_to_coverage(area * step);
}

static uint8_t corner_coverage(int r, int x, int y) {
    return ellipse_coverage(x - r, y - r, r, r);
}

void gfx_rect_rounded_fill(gfx_context_t *ctx, int x, int y, int w, int h, int r, uint32_t color) {
    if (w <= 0 || h <= 0)
        return;
    if (r > w / 2)
        r = w / 2;
    if (r > h / 2)
        r = h / 2;
    if (r <= 0) {
        gfx_rect_fill(ctx, x, y, w, h, color);
        return;
    }

    draw_bounds_t b = clip_bounds(ctx, x, y, (int64_t)x + w, (int64_t)y + h);
    for (int py = b.y0; py < b.y1; ++py) {
        int dy = (int)((int64_t)py - y);
        int cy = dy < h / 2 ? dy : h - 1 - dy;
        uint32_t *row = pixel_row(ctx, py);
        for (int px = b.x0; px < b.x1; ++px) {
            int dx = (int)((int64_t)px - x);
            int cx = dx < w / 2 ? dx : w - 1 - dx;
            if (cx >= r || cy >= r)
                row[px] = color;
            else
                row[px] = gfx_blend_colors(color, row[px], corner_coverage(r, cx, cy));
        }
    }
}

void gfx_ellipse_fill(gfx_context_t *ctx, int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0)
        return;
    draw_bounds_t b = clip_bounds(ctx, x, y, (int64_t)x + w, (int64_t)y + h);
    double rx = w * 0.5, ry = h * 0.5;
    for (int py = b.y0; py < b.y1; ++py) {
        uint32_t *row = pixel_row(ctx, py);
        for (int px = b.x0; px < b.x1; ++px) {
            uint8_t coverage = ellipse_coverage((double)px - x - rx, (double)py - y - ry, rx, ry);
            row[px] = gfx_blend_colors(color, row[px], coverage);
        }
    }
}

typedef struct {
    double x, y;
} raster_point_t;

static void raster_polygon(gfx_context_t *ctx, const raster_point_t *points, uint32_t count,
                           uint32_t color) {
    double left = points[0].x, right = left, top = points[0].y, bottom = top;
    for (uint32_t i = 1; i < count; ++i) {
        left = min_double(left, points[i].x);
        right = max_double(right, points[i].x);
        top = min_double(top, points[i].y);
        bottom = max_double(bottom, points[i].y);
    }
    draw_bounds_t b = clip_bounds(ctx, (int64_t)floor(left), (int64_t)floor(top),
                                 -(int64_t)floor(-right), -(int64_t)floor(-bottom));
    if (b.x0 >= b.x1)
        return;
    enum { SUBROWS = 64, TILE_WIDTH = 256 };
    for (int y = b.y0; y < b.y1; ++y) {
        uint32_t *row = pixel_row(ctx, y);
        for (int tile = b.x0; tile < b.x1;) {
            int end = b.x1 - tile > TILE_WIDTH ? tile + TILE_WIDTH : b.x1;
            double areas[TILE_WIDTH] = {0};
            for (int sub = 0; sub < SUBROWS; ++sub) {
                double scan = y + (sub + 0.5) / SUBROWS;
                double crossings[GFX_POLYGON_MAX_POINTS];
                uint32_t n = 0;
                for (uint32_t i = 0, j = count - 1; i < count; j = i++) {
                    raster_point_t a = points[j], c = points[i];
                    if ((a.y > scan) == (c.y > scan))
                        continue;
                    double x = a.x + (scan - a.y) * (c.x - a.x) / (c.y - a.y);
                    uint32_t k = n++;
                    while (k && crossings[k - 1] > x) {
                        crossings[k] = crossings[k - 1];
                        --k;
                    }
                    crossings[k] = x;
                }
                for (uint32_t i = 0; i + 1 < n; i += 2) {
                    double start = max_double(crossings[i], tile);
                    double stop = min_double(crossings[i + 1], end);
                    if (start >= stop)
                        continue;
                    for (int x = (int)start; x < stop; ++x)
                        areas[x - tile] += min_double(stop, x + 1.0) - max_double(start, x);
                }
            }
            for (int x = tile; x < end; ++x)
                row[x] = gfx_blend_colors(color, row[x], area_to_coverage(areas[x - tile] / SUBROWS));
            tile = end;
        }
    }
}

void gfx_polygon_fill(gfx_context_t *ctx, const gfx_point_t *points, uint32_t count, uint32_t color) {
    if (!points || count < 3 || count > GFX_POLYGON_MAX_POINTS)
        return;
    raster_point_t vertices[GFX_POLYGON_MAX_POINTS];
    for (uint32_t i = 0; i < count; ++i)
        vertices[i] = (raster_point_t){points[i].x, points[i].y};
    raster_polygon(ctx, vertices, count, color);
}

void gfx_draw_line(gfx_context_t *ctx, int x0, int y0, int x1, int y1, int width, uint32_t color) {
    if (width <= 0)
        return;
    double dx = (double)x1 - x0, dy = (double)y1 - y0;
    double half = width * 0.5;
    double scale = max_double(fabs(dx), fabs(dy));
    double ux = half, uy = 0;
    if (scale) {
        dx /= scale;
        dy /= scale;
        double length = sqrt(dx * dx + dy * dy);
        ux = half * dx / length;
        uy = half * dy / length;
    }
    double ax = x0 + 0.5 - ux, ay = y0 + 0.5 - uy;
    double bx = x1 + 0.5 + ux, by = y1 + 0.5 + uy;
    const raster_point_t points[] = {
        {ax - uy, ay + ux}, {bx - uy, by + ux}, {bx + uy, by - ux}, {ax + uy, ay - ux},
    };
    raster_polygon(ctx, points, 4, color);
}

void gfx_draw_shadow(gfx_context_t *ctx, int x, int y, int w, int h, int r, uint8_t opacity) {
    if (w <= 0 || h <= 0 || !opacity)
        return;
    int max_radius = (w < h ? w : h) / 2;
    if (r < 0)
        r = 0;
    if (r > max_radius)
        r = max_radius;
    const int spread = 6;
    const int offset = 2;
    draw_bounds_t b = clip_bounds(ctx, (int64_t)x + offset - spread, (int64_t)y + offset - spread,
                                 (int64_t)x + w + offset + spread,
                                 (int64_t)y + h + offset + spread);
    for (int py = b.y0; py < b.y1; ++py) {
        int64_t j = (int64_t)py - y - offset;
        uint32_t *row = pixel_row(ctx, py);
        for (int px = b.x0; px < b.x1; ++px) {
            int64_t i = (int64_t)px - x - offset;
            uint64_t dx = i < r ? r - i : (i >= w - r ? i - (w - r - 1) : 0);
            uint64_t dy = j < r ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
            uint32_t dist = dx && dy ? local_isqrt64(dx * dx + dy * dy) : (uint32_t)(dx + dy);
            if (i >= 0 && i < w && j >= 0 && j < h && dist < (uint32_t)r)
                continue;
            if (dist < (uint32_t)(r + spread)) {
                int falloff = dist < (uint32_t)r ? 0 : (int)dist - r;
                uint8_t alpha = (spread - falloff) * opacity / spread;
                if (alpha > 2)
                    row[px] = gfx_blend_colors(0, row[px], alpha);
            }
        }
    }
}

void gfx_draw_sprite(gfx_context_t *ctx, int x, int y, int w, int h, const uint8_t *data,
                     const uint32_t *palette) {
    if (!data || !palette || w <= 0 || h <= 0)
        return;
    draw_bounds_t b = clip_bounds(ctx, x, y, (int64_t)x + w, (int64_t)y + h);
    if (b.x0 >= b.x1)
        return;
    for (int py = b.y0; py < b.y1; ++py) {
        const uint8_t *source = data + (size_t)((int64_t)py - y) * w;
        uint32_t *row = pixel_row(ctx, py);
        for (int px = b.x0; px < b.x1; ++px) {
            uint8_t index = source[(int64_t)px - x];
            if (index)
                row[px] = palette[index];
        }
    }
}

uint8_t *corner_mask_texture(int r) {
    if (r <= 0 || r > 32767)
        return 0;
    uint8_t *mask = malloc(r * r);
    if (!mask)
        return 0;
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++)
            mask[j * r + i] = corner_coverage(r, i, j);
    return mask;
}
