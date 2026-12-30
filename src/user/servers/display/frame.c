#include "frame.h"
#include "user/libui/font_atlas.h"
#include "user/libui/icons_def.h"
#include "string.h"

#define RADIUS 5

static uint8_t *outer_mask, *inner_mask;
static FontStyle title_style;

void frame_init(void) {
    outer_mask = corner_mask_texture(RADIUS);
    inner_mask = corner_mask_texture(RADIUS - 1);
    title_style = (FontStyle){font_face_load("/system/data/IBMPlexMono-Regular.ttf"), 14};
    icon_font_load_from_disk(ICON_FONT_PATH);
}

FrameButton frame_button_at(int x, int y) {
    if (x < WINDOW_BUTTON_MARGIN || y < WINDOW_BUTTON_MARGIN ||
        y >= WINDOW_BUTTON_MARGIN + WINDOW_BUTTON_SIZE ||
        x >= WINDOW_BUTTON_MARGIN + WINDOW_BUTTON_COUNT * WINDOW_BUTTON_SIZE)
        return FRAME_NONE;
    return FRAME_CLOSE + (x - WINDOW_BUTTON_MARGIN) / WINDOW_BUTTON_SIZE;
}

unsigned frame_resize_edges(int x, int y, int width, int height) {
    if (x < 0 || x >= width || y < 0 || y >= height)
        return 0;
    const int edge = 5, corner = 10;
    unsigned horizontal = x < corner ? FRAME_LEFT : x >= width - corner ? FRAME_RIGHT : 0;
    unsigned vertical = y < corner ? FRAME_TOP : y >= height - corner ? FRAME_BOTTOM : 0;
    if (horizontal && vertical)
        return horizontal | vertical;
    if (x < edge || x >= width - edge)
        return horizontal;
    if (y < edge || y >= height - edge)
        return vertical;
    return 0;
}

static uint32_t clamp_edge(int64_t value, uint32_t min, uint32_t max) {
    if (value < min)
        return min;
    return value > max ? max : (uint32_t)value;
}

FrameRect frame_resize(FrameRect frame, unsigned edges, int32_t dx, int32_t dy, FrameRect area) {
    uint32_t right = frame.x + frame.width;
    uint32_t bottom = frame.y + frame.height;
    if (edges & FRAME_LEFT)
        frame.x = clamp_edge((int64_t)frame.x + dx, area.x, right - WINDOW_MIN_WIDTH);
    else if (edges & FRAME_RIGHT)
        right = clamp_edge((int64_t)right + dx, frame.x + WINDOW_MIN_WIDTH, area.x + area.width);
    if (edges & FRAME_TOP)
        frame.y = clamp_edge((int64_t)frame.y + dy, area.y, bottom - WINDOW_MIN_HEIGHT);
    else if (edges & FRAME_BOTTOM)
        bottom = clamp_edge((int64_t)bottom + dy, frame.y + WINDOW_MIN_HEIGHT, area.y + area.height);
    frame.width = right - frame.x;
    frame.height = bottom - frame.y;
    return frame;
}

static void draw_header(gfx_context_t *frame, const char *title, bool focused,
                        FrameButton hover, FrameButton pressed) {
    const uint32_t icons[] = {0, ICON_CLOSE, ICON_UP, ICON_DOWN};
    int size = WINDOW_BUTTON_SIZE;
    uint32_t ink = focused ? WINDOW_HEADER_ICON_COLOR : 0xFFCCCCCCu;
    for (FrameButton button = FRAME_CLOSE; button <= FRAME_MINIMIZE; ++button) {
        int x = WINDOW_BUTTON_MARGIN + (button - FRAME_CLOSE) * size;
        if (button == hover && (!pressed || pressed == button))
            gfx_rect_rounded_fill(frame, x, WINDOW_BUTTON_MARGIN, size, size, 4,
                                  pressed ? 0xFF484848u : 0xFF303030u);
        int icon_size = window_header_icon_size(icons[button]);
        int inset = (size - icon_size) / 2;
        draw_icon_sized(frame, gui_icons, x + inset, WINDOW_BUTTON_MARGIN + inset,
                        icons[button], ink, icon_size);
    }
    if (!title || !title_style.face)
        return;
    int available = (int)frame->width - 2 * WINDOW_CONTROLS_WIDTH;
    if (available <= 0)
        return;
    gfx_context_t label = {frame->buffer + WINDOW_CONTROLS_WIDTH, available,
                           TITLE_BAR_HEIGHT, frame->pitch};
    int x = (available - get_string_width_styled(title, title_style)) / 2;
    draw_string_styled(&label, x > 0 ? x : 0, (TITLE_BAR_HEIGHT + 1) / 2 + 4, title, ink, title_style);
}

static uint32_t corner_pixel(uint32_t background, uint32_t border, uint32_t fill, int x, int y) {
    if (!outer_mask || !inner_mask)
        return x && y ? fill : border;
    uint32_t color = gfx_blend_colors(border, background, outer_mask[y * RADIUS + x]);
    if (!x || !y)
        return color;
    return gfx_blend_colors(fill, color, inner_mask[(y - 1) * (RADIUS - 1) + x - 1]);
}

void frame_draw(gfx_context_t *frame, const uint32_t *pixels, const char *title,
                WindowHeader header, bool focused, FrameButton hover, FrameButton pressed) {
    uint32_t border = focused ? 0xFF3B3B3Bu : 0xFF383838u;
    int w = frame->width, h = frame->height;
    int offset = header.width ? 0 : TITLE_BAR_HEIGHT;
    for (int y = 0; y < h; ++y) {
        uint32_t *row = (uint32_t *)((uint8_t *)frame->buffer + y * frame->pitch);
        const uint32_t *src = y >= offset ? pixels + (y - offset) * w : 0;
        int edge = y < h / 2 ? y : h - 1 - y;
        int inset = edge < RADIUS ? RADIUS : 1;
        bool toolbar = header.width && y < TITLE_BAR_HEIGHT;
        if (!src || !edge || toolbar)
            gfx_rect_fill(frame, inset, y, w - 2 * inset, 1, edge ? WINDOW_HEADER_COLOR : border);
        else
            memcpy(row + inset, src + inset, (w - 2 * inset) * sizeof(uint32_t));
        if (toolbar && edge) {
            int left_width = header.left_end - WINDOW_CONTROLS_WIDTH;
            int right_width = w - inset - header.right_start;
            if (left_width > 0)
                memcpy(row + WINDOW_CONTROLS_WIDTH, src + WINDOW_CONTROLS_WIDTH,
                       left_width * sizeof(*row));
            if (right_width > 0)
                memcpy(row + header.right_start, src + header.right_start, right_width * sizeof(*row));
        }
        if (edge >= RADIUS) {
            row[0] = row[w - 1] = border;
            continue;
        }
        for (int x = 0; x < RADIUS; ++x) {
            int right = w - 1 - x;
            row[x] = corner_pixel(row[x], border, src && !toolbar ? src[x] : WINDOW_HEADER_COLOR, x, edge);
            bool widget = !toolbar || window_header_widget_at(header, right);
            row[right] = corner_pixel(row[right], border, src && widget ? src[right] : WINDOW_HEADER_COLOR, x, edge);
        }
    }
    draw_header(frame, header.width ? 0 : title, focused, hover, pressed);
}
