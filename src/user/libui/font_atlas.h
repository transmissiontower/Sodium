#ifndef FONT_ATLAS_H
#define FONT_ATLAS_H
#include "stdint.h"
#include "user/libui/gfx.h"

typedef struct {
    uint32_t codepoint;
    uint16_t x, y, w, h;
    int16_t advance, off_x, off_y;
} __attribute__((packed)) GlyphInfo;

typedef struct {
    uint32_t tex_width, tex_height, line_height, ascent, count;
    GlyphInfo *glyphs;
    uint32_t *bitmap;
} AtlasFont;

typedef struct FontFace FontFace;
typedef struct {
    FontFace *face;
    int size;
} FontStyle;

extern AtlasFont *user_font;
extern AtlasFont *gui_icons;

#define FONT_NORMAL 0
#define FONT_BOLD 1
#define FONT_ITALIC 2

void font_atlas_init(uint8_t *raw_data);
int font_atlas_load_from_disk(const char *path);
FontFace *font_face_load(const char *path);
int icon_font_load_from_disk(const char *path);

int utf8_decode(const uint8_t *s, uint32_t *cp);
int draw_codepoint_styled(gfx_context_t *ctx, int x, int baseline, uint32_t cp, uint32_t color,
                          FontStyle style);
int draw_codepoint_vector(gfx_context_t *ctx, int x, int y, uint32_t cp, uint32_t color);
int draw_char_vector(gfx_context_t *ctx, int x, int y, char c, uint32_t color);
void draw_string_vector(gfx_context_t *ctx, int x, int y, const char *str, uint32_t color);
void draw_string_styled(gfx_context_t *ctx, int x, int baseline, const char *str, uint32_t color,
                        FontStyle style);
int get_codepoint_width_styled(uint32_t cp, FontStyle style);
int get_string_width_styled(const char *str, FontStyle style);
int get_codepoint_width(uint32_t cp);
int get_char_width(char c);
int get_string_width(const char *str);
int get_font_height(void);


void draw_icon_sized(gfx_context_t *ctx, AtlasFont *atlas, int x, int y, uint32_t icon_id,
                     uint32_t color, int size);
#endif
