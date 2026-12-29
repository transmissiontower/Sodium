#include "user/libui/font_atlas.h"
#include "user/runtime/libapi.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct font_block {
    struct font_block *next;
    uint32_t bucket;
} __attribute__((aligned(16))) font_block_t;

#define FONT_ALLOC_BUCKETS 28
static font_block_t *font_free_blocks[FONT_ALLOC_BUCKETS];

static void *font_alloc(uint32_t size) {
    uint32_t capacity = 16;
    uint32_t bucket = 0;
    while (capacity < size && bucket + 1 < FONT_ALLOC_BUCKETS) {
        capacity *= 2;
        ++bucket;
    }
    if (capacity < size || capacity > UINT32_MAX - sizeof(font_block_t))
        return 0;
    font_block_t *block = font_free_blocks[bucket];
    if (block)
        font_free_blocks[bucket] = block->next;
    else
        block = malloc(sizeof(*block) + capacity);
    if (!block)
        return 0;
    block->bucket = bucket;
    return block + 1;
}

static void font_free(void *ptr) {
    if (!ptr)
        return;
    font_block_t *block = (font_block_t *)ptr - 1;
    block->next = font_free_blocks[block->bucket];
    font_free_blocks[block->bucket] = block;
}

static double stb_ceil(double x) {
    int i = (int)x;
    return (double)i + (x > (double)i ? 1.0 : 0.0);
}
static double stb_acos(double x) {
    return 1.5707963 - (x + x * x * x / 6.0 + x * x * x * x * x * 3.0 / 40.0);
}
#define STBTT_ifloor(x) ((int)floor((double)(x)))
#define STBTT_iceil(x) ((int)stb_ceil((double)(x)))
#define STBTT_sqrt(x) sqrt((double)(x))
#define STBTT_pow(x, y) sqrt((double)(x))
#define STBTT_fmod(x, y) fmod((double)(x), (double)(y))
#define STBTT_cos(x) cos((double)(x))
#define STBTT_acos(x) stb_acos((double)(x))
#define STBTT_fabs(x) fabs((double)(x))
#define STBTT_assert(x) ((void)0)
#define STBTT_malloc(x, u) font_alloc(x)
#define STBTT_free(x, u) font_free(x)
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb/stb_truetype.h"

AtlasFont *user_font = 0;
AtlasFont *gui_icons = 0;

#define FONT_MAGIC_ATLAS 0x464F4E54
#define DEFAULT_SIZE 17
#define TEXT_Y_OFFSET 13

static int g_ascent_px = 0;
static int g_line_h = 0;
static stbtt_fontinfo g_icon_ttf;
static int g_icon_ttf_ready = 0;
static AtlasFont g_icon_marker;

#define CACHE_SZ 128
typedef struct {
    uint8_t *bm;
    int w, h, xoff, yoff, adv;
    int size;
} CGlyph;

struct FontFace {
    stbtt_fontinfo ttf;
    CGlyph cache[CACHE_SZ];
    CGlyph scratch;
};

static FontFace default_face;
static FontStyle default_style = {.size = DEFAULT_SIZE};

static void sharpen_coverage(uint8_t *bitmap, int width, int height) {
    if (!bitmap)
        return;
    const int scale = 255 * 255;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int a = bitmap[x];
            int smoothstep = (a * a * (3 * 255 - 2 * a) + scale / 2) / scale;
            bitmap[x] = (a + 3 * smoothstep + 2) / 4;
        }
        bitmap += width;
    }
}

static CGlyph *glyph_get(FontFace *face, uint32_t cp, int size) {
    CGlyph *glyph = cp < CACHE_SZ ? &face->cache[cp] : &face->scratch;
    if (cp < CACHE_SZ && glyph->size == size)
        return glyph;
    float scale = stbtt_ScaleForPixelHeight(&face->ttf, (float)size);
    font_free(glyph->bm);
    glyph->bm = stbtt_GetCodepointBitmap(&face->ttf, 0, scale, (int)cp, &glyph->w, &glyph->h,
                                         &glyph->xoff, &glyph->yoff);
    sharpen_coverage(glyph->bm, glyph->w, glyph->h);
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&face->ttf, (int)cp, &adv, &lsb);
    glyph->adv = (int)(adv * scale + 0.5f);
    glyph->size = size;
    return glyph;
}

static void ttf_init(uint8_t *data) {
    stbtt_fontinfo ttf = {0};
    if (!stbtt_InitFont(&ttf, data, 0))
        return;
    default_face.ttf = ttf;
    default_style.face = &default_face;
    float scale = stbtt_ScaleForPixelHeight(&ttf, (float)DEFAULT_SIZE);
    int asc, desc, lg;
    stbtt_GetFontVMetrics(&ttf, &asc, &desc, &lg);
    g_ascent_px = (int)(asc * scale + 0.5f);
    g_line_h = (int)((asc - desc + lg) * scale + 0.5f);
    if (g_line_h < DEFAULT_SIZE)
        g_line_h = DEFAULT_SIZE + 2;

    user_font = (AtlasFont *)malloc(sizeof(AtlasFont));
    if (!user_font)
        return;
    user_font->tex_width = 0;
    user_font->tex_height = 0;
    user_font->line_height = (uint32_t)g_line_h;
    user_font->ascent = (uint32_t)g_ascent_px;
    user_font->count = 0;
    user_font->glyphs = 0;
    user_font->bitmap = 0;
    for (int i = 0; i < CACHE_SZ; ++i) {
        font_free(default_face.cache[i].bm);
        default_face.cache[i] = (CGlyph){0};
    }
}

void font_atlas_init(uint8_t *raw_data) {
    if (!raw_data)
        return;
    uint32_t magic = *(uint32_t *)raw_data;
    if (magic == FONT_MAGIC_ATLAS) {
        user_font = (AtlasFont *)malloc(sizeof(AtlasFont));
        if (!user_font)
            return;
        user_font->tex_width = *(uint32_t *)(raw_data + 4);
        user_font->tex_height = *(uint32_t *)(raw_data + 8);
        user_font->line_height = *(uint32_t *)(raw_data + 12);
        user_font->ascent = *(uint32_t *)(raw_data + 16);
        user_font->count = *(uint32_t *)(raw_data + 20);
        user_font->glyphs = (GlyphInfo *)(raw_data + 24);
        user_font->bitmap = (uint32_t *)(raw_data + 24 + user_font->count * sizeof(GlyphInfo));
    } else {
        ttf_init(raw_data);
    }
}

static uint8_t *read_file_from_disk(const char *path, uint32_t *out_size) {
    int storage_pid = qk_get_server_pid(QK_SERVER_STORAGE);
    if (!path || storage_pid < 0)
        return 0;
    message_t req, resp;
    memset(&req, 0, sizeof(req));
    req.type = MSG_FILE_OPEN;
    req.data1 = 0xFFFFu;
    strncpy((char *)req.payload, path, sizeof(req.payload) - 1);
    if (qk_ipc_send_recv(storage_pid, &req, &resp) != 0)
        return 0;
    if (resp.type != MSG_FILE_SIZE || resp.data1 == 0)
        return 0;
    uint32_t size = resp.data1;
    uint32_t page_count = resp.data2;
    uint32_t page_offset = resp.data3;
    uint8_t *data = (uint8_t *)malloc(size);
    if (!data)
        return 0;
    int copied = 0;
    if (page_count > 0 && page_count <= 4096) {
        static uint32_t pages[4096];
        uint32_t fetched = page_count < 128 ? page_count : 128;
        memcpy(pages, resp.payload, fetched * sizeof(uint32_t));
        while (fetched < page_count) {
            memset(&req, 0, sizeof(req));
            req.type = MSG_FILE_GET_PAGES;
            req.data1 = fetched;
            if (qk_ipc_send_recv(storage_pid, &req, &resp) != 0 ||
                resp.type != MSG_FILE_SIZE || resp.data1 == 0)
                break;
            uint32_t got = resp.data1;
            if (got > page_count - fetched) got = page_count - fetched;
            memcpy(pages + fetched, resp.payload, got * sizeof(uint32_t));
            fetched += got;
        }
        if (fetched == page_count) {
            uint32_t mapped = qk_map_phys_list(pages, page_count);
            if (mapped) {
                memcpy(data, (void *)(uintptr_t)(mapped + page_offset), size);
                copied = 1;
            }
        }
    }
    if (!copied) {
        uint32_t offset = 0;
        while (offset < size) {
            memset(&req, 0, sizeof(req));
            req.type = MSG_REQ_DATA;
            req.data1 = offset;
            req.data2 = sizeof(resp.payload);
            if (qk_ipc_send_recv(storage_pid, &req, &resp) != 0 ||
                resp.type != MSG_FILE_DATA || resp.data1 == 0)
                break;
            uint32_t chunk = resp.data1;
            if (chunk > size - offset) chunk = size - offset;
            memcpy(data + offset, resp.payload, chunk);
            offset += chunk;
        }
        copied = (offset == size);
    }
    if (!copied) {
        free(data);
        return 0;
    }
    *out_size = size;
    return data;
}

static uint8_t *read_ttf(const char *path) {
    uint32_t size = 0;
    uint8_t *data = read_file_from_disk(path, &size);
    if (!data || size < 4 || data[0] != 0 || data[1] != 1 || data[2] != 0 || data[3] != 0) {
        free(data);
        return 0;
    }
    return data;
}

FontFace *font_face_load(const char *path) {
    uint8_t *data = read_ttf(path);
    if (!data)
        return 0;
    FontFace *face = malloc(sizeof(*face));
    if (face) {
        memset(face, 0, sizeof(*face));
        if (stbtt_InitFont(&face->ttf, data, 0))
            return face;
        free(face);
    }
    free(data);
    return 0;
}

int font_atlas_load_from_disk(const char *path) {
    uint8_t *data = read_ttf(path);
    if (!data)
        return -1;
    font_atlas_init(data);
    return user_font ? 0 : -1;
}

int icon_font_load_from_disk(const char *path) {
    uint8_t *data = read_ttf(path);
    if (!data || !stbtt_InitFont(&g_icon_ttf, data, 0)) {
        free(data);
        return -1;
    }
    g_icon_ttf_ready = 1;
    gui_icons = &g_icon_marker;
    return 0;
}


int utf8_decode(const uint8_t *s, uint32_t *cp) {
    uint8_t b = s[0];
    if (b < 0x80) {
        *cp = b;
        return 1;
    }
    if ((b & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b & 0x1F) << 6) | (s[1] & 0x3F);
        return 2;
    }
    if ((b & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        return 3;
    }
    if ((b & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 &&
        (s[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(b & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
              ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

static GlyphInfo *glyph_find_atlas(AtlasFont *font, uint32_t cp) {
    if (!font || !font->glyphs)
        return 0;
    int lo = 0, hi = (int)font->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;

        const uint8_t *_b = (const uint8_t *)&font->glyphs[mid].codepoint;
        uint32_t mcp = (uint32_t)_b[0] | ((uint32_t)_b[1] << 8) | ((uint32_t)_b[2] << 16) |
                       ((uint32_t)_b[3] << 24);
        if (mcp == cp)
            return &font->glyphs[mid];
        if (mcp < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

int get_codepoint_width_styled(uint32_t cp, FontStyle style) {
    if (style.size <= 0)
        return 0;
    FontFace *face = style.face ? style.face : default_style.face;
    if (face) {
        if (cp < CACHE_SZ)
            return glyph_get(face, cp, style.size)->adv;
        int adv, lsb;
        stbtt_GetCodepointHMetrics(&face->ttf, (int)cp, &adv, &lsb);
        return (int)(adv * stbtt_ScaleForPixelHeight(&face->ttf, (float)style.size) + 0.5f);
    }
    if (!user_font)
        return 0;
    GlyphInfo *g = glyph_find_atlas(user_font, cp);
    return g ? g->advance : (int)user_font->line_height / 2;
}

int get_codepoint_width(uint32_t cp) {
    return get_codepoint_width_styled(cp, default_style);
}

int get_char_width(char c) {
    return get_codepoint_width((uint32_t)(uint8_t)c);
}

int get_string_width_styled(const char *str, FontStyle style) {
    if (!str)
        return 0;
    int w = 0;
    const uint8_t *p = (const uint8_t *)str;
    while (*p) {
        uint32_t cp;
        int n = utf8_decode(p, &cp);
        w += get_codepoint_width_styled(cp, style);
        p += n;
    }
    return w;
}

int get_string_width(const char *str) {
    return get_string_width_styled(str, default_style);
}

int get_font_height(void) {
    if (default_style.face)
        return g_line_h;
    return user_font ? (int)user_font->line_height : 0;
}

int draw_codepoint_styled(gfx_context_t *ctx, int x, int baseline, uint32_t cp, uint32_t color,
                          FontStyle style) {
    if (style.face) {
        CGlyph *cg = glyph_get(style.face, cp, style.size);
        if (!cg)
            return x;
        if (!cg->bm)
            return x + cg->adv;
        uint8_t r = (color >> 16) & 0xFF;
        uint8_t g2 = (color >> 8) & 0xFF;
        uint8_t b = color & 0xFF;
        for (int iy = 0; iy < cg->h; iy++) {
            for (int ix = 0; ix < cg->w; ix++) {
                uint8_t a = cg->bm[iy * cg->w + ix];
                if (a > 0) {
                    uint32_t c2 =
                        ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g2 << 8) | b;
                    gfx_put_pixel_aa(ctx, x + cg->xoff + ix, baseline + cg->yoff + iy, c2, a);
                }
            }
        }
        return x + cg->adv;
    }
    if (!user_font)
        return x;
    GlyphInfo *g = glyph_find_atlas(user_font, cp);
    if (!g)
        return x + (int)user_font->line_height / 2;
    if (g->w == 0)
        return x + g->advance;
    int top_y = baseline - (int)user_font->ascent + g->off_y;
    for (int iy = 0; iy < g->h; iy++) {
        for (int ix = 0; ix < g->w; ix++) {
            uint32_t px = user_font->bitmap[(g->y + iy) * user_font->tex_width + (g->x + ix)];
            uint8_t a = (px >> 24) & 0xFF;
            if (a > 0)
                gfx_put_pixel_aa(ctx, x + g->off_x + ix, top_y + iy, color, a);
        }
    }
    return x + g->advance;
}

static int text_baseline(int y) {
    int ascent = default_style.face ? g_ascent_px : (user_font ? (int)user_font->ascent : 0);
    return y - TEXT_Y_OFFSET + ascent;
}

int draw_codepoint_vector(gfx_context_t *ctx, int x, int y, uint32_t cp, uint32_t color) {
    return draw_codepoint_styled(ctx, x, text_baseline(y), cp, color, default_style);
}

int draw_char_vector(gfx_context_t *ctx, int x, int y, char c, uint32_t color) {
    return draw_codepoint_vector(ctx, x, y, (uint32_t)(uint8_t)c, color);
}

void draw_string_styled(gfx_context_t *ctx, int x, int baseline, const char *str, uint32_t color,
                        FontStyle style) {
    if (!str || style.size <= 0)
        return;
    if (!style.face)
        style.face = default_style.face;
    int lh = style.face && style.size != DEFAULT_SIZE ? style.size : get_font_height();
    int start_x = x;
    const uint8_t *p = (const uint8_t *)str;
    while (*p) {
        if (*p == '\n') {
            baseline += lh;
            x = start_x;
            p++;
            continue;
        }
        uint32_t cp;
        int n = utf8_decode(p, &cp);
        x = draw_codepoint_styled(ctx, x, baseline, cp, color, style);
        p += n;
    }
}

void draw_string_vector(gfx_context_t *ctx, int x, int y, const char *str, uint32_t color) {
    draw_string_styled(ctx, x, text_baseline(y), str, color, default_style);
}

typedef struct {
    uint32_t codepoint;
    int size;
    uint8_t *bitmap;
} IconGlyphCacheEntry;

#define ICON_GLYPH_CACHE_SIZE 128
static IconGlyphCacheEntry g_icon_cache[ICON_GLYPH_CACHE_SIZE];
static uint32_t g_icon_cache_next;

static uint8_t *rasterize_icon(uint32_t icon_id, int size) {
    int glyph = stbtt_FindGlyphIndex(&g_icon_ttf, (int)icon_id);
    if (!glyph)
        return 0;
    stbtt_vertex *outline = 0;
    int count = stbtt_GetGlyphShape(&g_icon_ttf, glyph, &outline);
    if (count <= 0)
        return 0;

    uint8_t *coverage = font_alloc(size * size);
    if (coverage) {
        memset(coverage, 0, size * size);
        stbtt__bitmap mask = {size, size, size, coverage};
        float scale = stbtt_ScaleForMappingEmToPixels(&g_icon_ttf, (float)size);
        const float curve_tolerance = 1.0f / 32.0f;
        stbtt_Rasterize(&mask, curve_tolerance, outline, count, scale, scale, 0, 0, 0, -size, 1,
                        g_icon_ttf.userdata);
    }
    stbtt_FreeShape(&g_icon_ttf, outline);
    return coverage;
}

void draw_icon_sized(gfx_context_t *ctx, AtlasFont *atlas, int x, int y, uint32_t icon_id,
                     uint32_t color, int size) {
    if (!ctx || !ctx->buffer || !atlas || !g_icon_ttf_ready || icon_id < 32 ||
        size <= 0 || size > 4096 || x <= -size || y <= -size ||
        x >= (int)ctx->width || y >= (int)ctx->height)
        return;
    IconGlyphCacheEntry *entry = 0;
    for (int i = 0; i < ICON_GLYPH_CACHE_SIZE; i++) {
        if (g_icon_cache[i].bitmap && g_icon_cache[i].codepoint == icon_id &&
            g_icon_cache[i].size == size) {
            entry = &g_icon_cache[i];
            break;
        }
    }
    if (!entry) {
        uint8_t *bitmap = rasterize_icon(icon_id, size);
        if (!bitmap)
            return;
        entry = &g_icon_cache[g_icon_cache_next++ % ICON_GLYPH_CACHE_SIZE];
        font_free(entry->bitmap);
        entry->codepoint = icon_id;
        entry->size = size;
        entry->bitmap = bitmap;
    }
    for (int iy = 0; iy < size && (int64_t)y + iy < ctx->height; ++iy) {
        for (int ix = 0; ix < size && (int64_t)x + ix < ctx->width; ++ix) {
            uint8_t alpha = entry->bitmap[iy * size + ix];
            if (alpha)
                gfx_put_pixel_aa(ctx, x + ix, y + iy, color, alpha);
        }
    }
}
