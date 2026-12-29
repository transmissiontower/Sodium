#ifndef WINDOW_H
#define WINDOW_H
#include "abi/events.h"
#include <stdbool.h>
#include <stdint.h>
#include "user/libui/gfx.h"
#include "user/libui/icons_def.h"
#define MAX_WINDOWS 32
#define WINDOW_BUTTON_SIZE 22
#define WINDOW_BUTTON_MARGIN 10
#define WINDOW_BUTTON_COUNT 3
#define TITLE_BAR_HEIGHT (WINDOW_BUTTON_SIZE + 2 * WINDOW_BUTTON_MARGIN - 1)
#define WINDOW_CONTROLS_WIDTH (WINDOW_BUTTON_COUNT * WINDOW_BUTTON_SIZE + 2 * WINDOW_BUTTON_MARGIN + 1)
#define WINDOW_HEADER_COLOR 0xFF151515u
#define WINDOW_HEADER_ICON_COLOR 0xFFF0F0F0u
static inline int window_header_icon_size(uint32_t icon) {
    switch (icon) {
    case ICON_UP:
    case ICON_DOWN:
    case ICON_CHEVRON_LEFT:
    case ICON_CHEVRON_RIGHT:
        return 20;
    case ICON_REFRESH:
    case ICON_USER:
    case ICON_SEARCH:
        return 18;
    case ICON_USERS:
        return 14;
    default:
        return 16;
    }
}

typedef struct {
    int width;
    int left_end;
    int right_start;
} WindowHeader;

WindowHeader window_header_reserve(int width, uint32_t left, uint32_t right);
bool window_header_widget_at(WindowHeader header, int x);
void window_present_with_header(int display, WindowHeader header);

#define WIN_RADIUS 18
#define WIN_CONTENT_GAP 0
#define INPUT_BUFFER_SIZE 256
#define WINDOW_MIN_WIDTH 220
#define WINDOW_MIN_HEIGHT (TITLE_BAR_HEIGHT + 120)
#define WINDOW_COLLAPSED_HEIGHT (TITLE_BAR_HEIGHT + WIN_RADIUS)
#define WIN_FLAG_NO_DECOR  0x01u
#define WIN_FLAG_NO_RADIUS 0x02u
#define UI_SURFACE_COLOR 0xFF1E2127
#define COLOR_WIN_ACTIVE 0xFF9A9A9A
#define COLOR_WIN_INACTIVE 0xFF9A9A9A
#define COLOR_WIN_BG UI_SURFACE_COLOR
#define COLOR_WIN_HEADER 0xFF242424
#define COLOR_WIN_SEP 0xFF9A9A9A
#define COLOR_WHITE 0xFF9A9A9A
typedef struct Window {
    int id;
    int owner_pid;
    int x, y;
    int w, h;
    uint32_t bg_color;
    char title[64];
    char *text_buffer;
    int text_cursor;
    int max_len;
    uint32_t text_color;
    int scroll_y;
    int max_scroll_y;
    bool user_scrolled;
    uint32_t *gfx_buffer;
    bool gfx_map_requested;
    bool gfx_map_pending;
    uint32_t gfx_map_retry_at;
    bool is_dragging;
    int drag_offset_x;
    int drag_offset_y;
    bool is_collapsed;
    bool is_maximized;
    bool is_resizing;
    int resize_start_w;
    int resize_start_h;
    int resize_origin_x;
    int resize_origin_y;
    int restore_x;
    int restore_y;
    int restore_w;
    int restore_h;
} Window;
extern Window windows[MAX_WINDOWS];
extern Window *window_stack[MAX_WINDOWS];
extern int window_count;
extern Window *dragging_window;
typedef enum { DISCARD_WAIT, DISCARD_CANCEL, DISCARD_CONFIRM } DiscardAction;
void draw_discard_prompt(gfx_context_t *ctx);
DiscardAction discard_prompt_event(const Event *event, int width, int height);

void window_manager_init(void);
void window_manager_set_screen_size(int width, int height);
void window_retry_buffer_maps(uint32_t now);
Window *window_at_point(int x, int y);
void drag_start(uint32_t data_type, const void *data, uint32_t len);
Window *window_create(int owner_pid, int x, int y, int w, int h, const char *title);
void close_window(Window *win);
void draw_windows(gfx_context_t *ctx);
int window_event_handle(Event e);
void window_print(Window *win, const char *str);
void window_clear(Window *win);
void to_front(Window *win);
void window_set_color(Window *win, uint32_t color);
uint8_t *corner_mask_texture(int r);
int draw_char_vector(gfx_context_t *ctx, int x, int y, char c, uint32_t color);
#endif
