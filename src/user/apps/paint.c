#include "abi/events.h"
#include "abi/ipc.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "user/libui/font_atlas.h"
#include "user/libui/gfx.h"
#include "user/runtime/libapi.h"
#include "user/libui/window.h"

#define WIN_W 900
#define WIN_H 600

#define COL_TOOLBAR 0xFF242424u
#define COL_SEP 0xFF333333u
#define COL_TEXT 0xFFAAAAAAu
#define COL_ACCENT 0xFFCCCCCCu
#define COL_BTN_IDLE 0xFF2A2A2Au
#define COL_BTN_SEL 0xFF404040u
#define COL_CANVAS 0xFFFFFFFFu

static int comp_pid = -1;
static uint32_t *gfx = 0;
static int gfx_w = 0;
static int gfx_h = 0;
static int win_id = -1;
static uint32_t *canvas, *fill_stack;
static int canvas_width, canvas_height;
static int toolbar_height;

typedef enum { TOOL_PENCIL, TOOL_ERASER, TOOL_FILL } Tool;
static Tool cur_tool = TOOL_PENCIL;
static int brush_idx = 1;
static uint32_t draw_color = 0xFF000000u;
static bool drawing = false;
static int last_x = -1;
static int last_y = -1;
static bool modified, confirm_close;

static const int brush_r[] = {0, 1, 4, 8};
#define BRUSH_COUNT 4

static const uint32_t palette[] = {
    0xFF000000u, 0xFF404040u, 0xFF808080u, 0xFFFFFFFFu, 0xFFFF0000u, 0xFF00AA00u,
    0xFF0000FFu, 0xFF00CCCCu, 0xFFCC00CCu, 0xFFFFFF00u, 0xFFFF8800u, 0xFF8800CCu,
    0xFF884422u, 0xFFFF88AAu, 0xFF88CCFFu, 0xFF88FFAAu,
};
#define PALETTE_COUNT 16

static int str_px(const char *s) {
    int w = 0;
    for (; *s; s++)
        w += get_char_width(*s);
    return w;
}

static void fill_rect(int x, int y, int w, int h, uint32_t c) {
    if (w <= 0 || h <= 0)
        return;
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > gfx_w)
        w = gfx_w - x;
    if (y + h > gfx_h)
        h = gfx_h - y;
    if (w <= 0 || h <= 0)
        return;
    for (int row = 0; row < h; row++) {
        uint32_t *p = gfx + (y + row) * gfx_w + x;
        for (int k = 0; k < w; k++)
            p[k] = c;
    }
}

static void fill_rd(int x, int y, int w, int h, int r, uint32_t c) {
    gfx_context_t ctx = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
    gfx_rect_rounded_fill(&ctx, x, y, w, h, r, c);
}

static void dstr(int x, int y, const char *s, uint32_t c) {
    gfx_context_t ctx = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
    draw_string_vector(&ctx, x, y + 15, s, c);
}

static void put_px(int x, int y, uint32_t c) {
    if (x < 0 || y < toolbar_height || x >= gfx_w || y >= gfx_h)
        return;
    gfx[y * gfx_w + x] = c;
    canvas[(y - toolbar_height) * canvas_width + x] = c;
}

static void draw_dot(int cx, int cy, int r, uint32_t c) {
    if (r == 0) {
        put_px(cx, cy, c);
        return;
    }
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r)
                put_px(cx + dx, cy + dy, c);
}

static void draw_line(int x0, int y0, int x1, int y1, int r, uint32_t c) {
    int dx = x1 - x0;
    if (dx < 0)
        dx = -dx;
    int dy = y1 - y0;
    if (dy < 0)
        dy = -dy;
    int sx = (x1 >= x0) ? 1 : -1;
    int sy = (y1 >= y0) ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        draw_dot(x0, y0, r, c);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void flood_fill(int sx, int sy, uint32_t rep) {
    uint32_t seed = (uint32_t)sy * canvas_width + sx;
    uint32_t target = canvas[seed];
    if (target == rep)
        return;
    if (!fill_stack) {
        fill_stack = malloc((uint32_t)canvas_width * canvas_height * sizeof(*fill_stack));
        if (!fill_stack)
            return;
    }

    static const int dx[] = {-1, 1, 0, 0};
    static const int dy[] = {0, 0, -1, 1};
    uint32_t top = 1;
    fill_stack[0] = seed;
    canvas[seed] = rep;
    while (top) {
        uint32_t pixel = fill_stack[--top];
        int x = pixel % (uint32_t)canvas_width;
        int y = pixel / (uint32_t)canvas_width;
        for (int direction = 0; direction < 4; ++direction) {
            int nx = x + dx[direction];
            int ny = y + dy[direction];
            if (nx < 0 || nx >= canvas_width || ny < 0 || ny >= canvas_height)
                continue;
            uint32_t neighbor = (uint32_t)ny * canvas_width + nx;
            if (canvas[neighbor] != target)
                continue;
            canvas[neighbor] = rep;
            fill_stack[top++] = neighbor;
        }
    }
}

static void redraw_canvas(void) {
    int rows = gfx_h - toolbar_height;
    if (rows > canvas_height)
        rows = canvas_height;
    for (int row = 0; row < rows; ++row)
        memcpy(gfx + (toolbar_height + row) * gfx_w, canvas + row * canvas_width,
               (uint32_t)gfx_w * sizeof(*canvas));
}

typedef struct {
    int x, y, width;
} Button;

static const char *const tool_labels[] = {"Pen", "Erase", "Fill"};
static const Tool tools[] = {TOOL_PENCIL, TOOL_ERASER, TOOL_FILL};
static const char *const brush_labels[] = {"S", "M", "L", "XL"};
static Button tool_buttons[3], brush_buttons[BRUSH_COUNT], swatches[PALETTE_COUNT];
static int button_height, button_gap, toolbar_inset;

static Button next_button(int *x, int *y, int width) {
    if (*x + width > gfx_w - toolbar_inset && *x > toolbar_inset) {
        *x = toolbar_inset;
        *y += button_height + button_gap;
    }
    Button button = {*x, *y, width};
    *x += width + button_gap;
    return button;
}

static void layout_toolbar(void) {
    bool compact = gfx_w < 400;
    button_height = compact ? 20 : gfx_w >= 880 ? 32 : 22;
    button_gap = compact ? 2 : 4;
    toolbar_inset = compact ? 4 : 6;
    int x = toolbar_inset, y = toolbar_inset;
    int label_padding = compact ? 8 : 14;
    int swatch_width = compact ? 14 : button_height == 32 ? 32 : 18;
    for (int i = 0; i < 3; ++i)
        tool_buttons[i] = next_button(&x, &y, str_px(tool_labels[i]) + label_padding);
    for (int i = 0; i < BRUSH_COUNT; ++i)
        brush_buttons[i] = next_button(&x, &y, str_px(brush_labels[i]) + label_padding);
    for (int i = 0; i < PALETTE_COUNT; ++i)
        swatches[i] = next_button(&x, &y, swatch_width);
    toolbar_height = y + button_height + toolbar_inset;
}

static void draw_control(Button button, const char *label, bool selected) {
    fill_rd(button.x, button.y, button.width, button_height, 4,
            selected ? COL_BTN_SEL : COL_BTN_IDLE);
    dstr(button.x + (button.width - str_px(label)) / 2,
         button.y + (button_height - get_font_height()) / 2, label,
         selected ? COL_ACCENT : COL_TEXT);
}

static void render_toolbar(void) {
    fill_rect(0, 0, gfx_w, toolbar_height, COL_TOOLBAR);
    fill_rect(0, toolbar_height - 1, gfx_w, 1, COL_SEP);
    for (int i = 0; i < 3; ++i)
        draw_control(tool_buttons[i], tool_labels[i], cur_tool == tools[i]);
    for (int i = 0; i < BRUSH_COUNT; ++i)
        draw_control(brush_buttons[i], brush_labels[i], brush_idx == i);
    for (int i = 0; i < PALETTE_COUNT; ++i) {
        Button button = swatches[i];
        int border = button_gap / 2;
        if (palette[i] == draw_color)
            fill_rect(button.x - border, button.y - border, button.width + button_gap,
                      button_height + button_gap, COL_ACCENT);
        fill_rect(button.x, button.y, button.width, button_height, palette[i]);
    }
}

static bool hits_button(Button button, int x, int y) {
    return x >= button.x && x < button.x + button.width &&
           y >= button.y && y < button.y + button_height;
}

static void handle_toolbar_click(int x, int y) {
    for (int i = 0; i < 3; ++i) {
        if (hits_button(tool_buttons[i], x, y)) {
            cur_tool = tools[i];
            return;
        }
    }
    for (int i = 0; i < BRUSH_COUNT; ++i) {
        if (hits_button(brush_buttons[i], x, y)) {
            brush_idx = i;
            return;
        }
    }
    for (int i = 0; i < PALETTE_COUNT; ++i) {
        if (hits_button(swatches[i], x, y)) {
            draw_color = palette[i];
            return;
        }
    }
}

static bool start_canvas(void) {
    fb_info_t display;
    if (qk_display_info(&display) != 0 || !display.width || !display.height)
        return false;
    uint64_t bytes = (uint64_t)display.width * display.height * sizeof(*canvas);
    if (bytes > UINT32_MAX)
        return false;
    canvas = malloc((uint32_t)bytes);
    if (!canvas)
        return false;
    canvas_width = (int)display.width;
    canvas_height = (int)display.height;
    memset(canvas, 0xFF, (uint32_t)bytes);
    return true;
}

static void redraw_window(void) {
    layout_toolbar();
    redraw_canvas();
    render_toolbar();
    if (confirm_close) {
        gfx_context_t ctx = {gfx, gfx_w, gfx_h, gfx_w * sizeof(*gfx)};
        draw_discard_prompt(&ctx);
    }
    qk_win_dirty(comp_pid);
}

int main(void) {
    comp_pid = qk_get_server_pid(QK_SERVER_COMPOSITOR);
    if (comp_pid < 0)
        return 1;

    font_atlas_load_from_disk("/system/data/IBMPlexMono-Regular.ttf");

    message_t msg;
    win_id = qk_win_create(comp_pid, WIN_W, WIN_H, "Paint");
    if (win_id < 0) return 1;
    gfx = (uint32_t *)qk_win_map_buffer(comp_pid, win_id, &gfx_w, &gfx_h);
    if (!gfx) return 1;

    if (!start_canvas())
        return 1;
    redraw_window();

    while (1) {
        if (qk_ipc_recv(&msg) != 0 || msg.sender_pid != comp_pid)
            continue;

        if (msg.type == MSG_WIN_CLOSE) {
            if (!modified)
                return 0;
            confirm_close = true;
            redraw_window();
            continue;
        }
        if (confirm_close && (msg.type == MSG_KEY_EVENT || msg.type == MSG_MOUSE_EVENT)) {
            DiscardAction action = discard_prompt_event((Event *)msg.payload, gfx_w, gfx_h);
            if (action == DISCARD_CONFIRM)
                return 0;
            if (action != DISCARD_CANCEL)
                continue;
            confirm_close = false;
            redraw_window();
            continue;
        }
        if (msg.type == MSG_WIN_RESIZED) {
            uint32_t *ng = (uint32_t *)qk_win_map_buffer(comp_pid, win_id, &gfx_w, &gfx_h);
            if (ng) {
                gfx = ng;
                drawing = false;
                last_x = last_y = -1;
                redraw_window();
            }
            continue;
        }

        if (msg.type == MSG_MOUSE_EVENT) {
            Event *e = (Event *)msg.payload;
            int mx = e->x;
            int my = e->y - TITLE_BAR_HEIGHT;

            if (e->type == EVENT_MOUSE_DOWN && e->button == MOUSE_BTN_LEFT) {
                if (mx < 0 || mx >= gfx_w || my < 0 || my >= gfx_h)
                    continue;
                if (my < toolbar_height) {
                    handle_toolbar_click(mx, my);
                    render_toolbar();
                    qk_win_dirty(comp_pid);
                } else {
                    drawing = true;
                    modified = true;
                    if (cur_tool == TOOL_FILL) {
                        flood_fill(mx, my - toolbar_height, draw_color);
                        redraw_canvas();
                        qk_win_dirty(comp_pid);
                    } else {
                        uint32_t c = (cur_tool == TOOL_ERASER) ? COL_CANVAS : draw_color;
                        draw_dot(mx, my, brush_r[brush_idx], c);
                        qk_win_dirty(comp_pid);
                    }
                    last_x = mx;
                    last_y = my;
                }
            } else if (e->type == EVENT_MOUSE_UP) {
                drawing = false;
                last_x = -1;
                last_y = -1;
            } else if (e->type == EVENT_MOUSE_MOVE && drawing && my >= toolbar_height) {
                if (cur_tool != TOOL_FILL) {
                    uint32_t c = (cur_tool == TOOL_ERASER) ? COL_CANVAS : draw_color;
                    if (last_x >= 0)
                        draw_line(last_x, last_y, mx, my, brush_r[brush_idx], c);
                    else
                        draw_dot(mx, my, brush_r[brush_idx], c);
                    qk_win_dirty(comp_pid);
                }
                last_x = mx;
                last_y = my;
            }
        }
    }
    return 0;
}
