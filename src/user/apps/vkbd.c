#include "stdlib.h"
#include "user/libui/font_atlas.h"
#include "user/libui/gfx.h"
#include "user/libc/libapi.h"
#define VKBD_KEY_W 36
#define VKBD_KEY_H 34
#define VKBD_GAP 4
#define VKBD_PAD 10
#define VKBD_RADIUS 6
#define VKBD_ROWS 6
typedef struct {
    const char *label;
    uint16_t code;
    int w;
} VKey;
static const VKey vkbd_rowF[] = {
    {"Esc", KEY_ESC, 44}, {"F1", KEY_F1, 0},  {"F2", KEY_F2, 0},  {"F3", KEY_F3, 0},   {"F4", KEY_F4, 0},
    {"F5", KEY_F5, 0},   {"F6", KEY_F6, 0},  {"F7", KEY_F7, 0},  {"F8", KEY_F8, 0},   {"F9", KEY_F9, 0},
    {"F10", KEY_F10, 0},  {"F11", KEY_F11, 0}, {"F12", KEY_F12, 0}, {"Del", KEY_DELETE, 44}, {0, 0, 0}};
static const VKey vkbd_row0[] = {{"`", KEY_GRAVE, 0}, {"1", KEY_1, 0},    {"2", KEY_2, 0}, {"3", KEY_3, 0},
                                 {"4", KEY_4, 0}, {"5", KEY_5, 0},    {"6", KEY_6, 0}, {"7", KEY_7, 0},
                                 {"8", KEY_8, 0}, {"9", KEY_9, 0},    {"0", KEY_0, 0}, {"-", KEY_MINUS, 0},
                                 {"=", KEY_EQUAL, 0}, {"<--", KEY_BACKSPACE, 54}, {0, 0, 0}};
static const VKey vkbd_row1[] = {
    {"Tab", KEY_TAB, 54}, {"Q", KEY_Q, 0}, {"W", KEY_W, 0}, {"E", KEY_E, 0},   {"R", KEY_R, 0},
    {"T", KEY_T, 0},    {"Y", KEY_Y, 0}, {"U", KEY_U, 0}, {"I", KEY_I, 0},   {"O", KEY_O, 0},
    {"P", KEY_P, 0},    {"[", KEY_LEFTBRACE, 0}, {"]", KEY_RIGHTBRACE, 0}, {"\\", KEY_BACKSLASH, 40}, {0, 0, 0}};
static const VKey vkbd_row2[] = {
    {"Caps", KEY_CAPSLOCK, 62}, {"A", KEY_A, 0}, {"S", KEY_S, 0},      {"D", KEY_D, 0}, {"F", KEY_F, 0},
    {"G", KEY_G, 0},     {"H", KEY_H, 0}, {"J", KEY_J, 0},      {"K", KEY_K, 0}, {"L", KEY_L, 0},
    {";", KEY_SEMICOLON, 0},     {"'", KEY_APOSTROPHE, 0}, {"Enter", KEY_ENTER, 68}, {0, 0, 0}};
static const VKey vkbd_row3[] = {
    {"Shift", KEY_LEFTSHIFT, 80}, {"Z", KEY_Z, 0},      {"X", KEY_X, 0}, {"C", KEY_C, 0}, {"V", KEY_V, 0},
    {"B", KEY_B, 0},      {"N", KEY_N, 0},      {"M", KEY_M, 0}, {",", KEY_COMMA, 0}, {".", KEY_DOT, 0},
    {"/", KEY_SLASH, 0},      {"Shift", KEY_RIGHTSHIFT, 80}, {0, 0, 0}};
static const VKey vkbd_row4[] = {{"Ctrl", KEY_LEFTCTRL, 60}, {"Alt", KEY_LEFTALT, 50},  {"Space", KEY_SPACE, 280},
                                 {"Alt", KEY_LEFTALT, 50},  {"Ctrl", KEY_LEFTCTRL, 60}, {0, 0, 0}};
static const VKey *vkbd_rows[VKBD_ROWS] = {vkbd_rowF, vkbd_row0, vkbd_row1,
                                           vkbd_row2, vkbd_row3, vkbd_row4};
static int vkbd_caps = 0;
static int vkbd_shift = 0;
static uint16_t vkbd_pressed_key = 0;
#define COLOR_PANEL 0xFF1E1E1E
#define COLOR_KEY 0xFF2E2E2E
#define COLOR_KEY_LIT 0xFF505050
#define COLOR_KEY_ON 0xFF404040
#define COLOR_TEXT 0xFFFFFFFF
#define COLOR_DRAG 0xFF242424
static uint32_t *vkbd_buf = 0;
static gfx_context_t vkbd_ctx;
static int comp_pid = -1;
static int win_id = -1;
static int vkbd_panel_w(void) {
    int max_w = 0;
    for (int r = 0; r < VKBD_ROWS; r++) {
        int row_w = VKBD_PAD;
        for (int k = 0; vkbd_rows[r][k].label; k++) {
            int kw = vkbd_rows[r][k].w ? vkbd_rows[r][k].w : VKBD_KEY_W;
            row_w += kw + VKBD_GAP;
        }
        row_w += VKBD_PAD - VKBD_GAP;
        if (row_w > max_w)
            max_w = row_w;
    }
    return max_w;
}
static int vkbd_panel_h(void) {
    return VKBD_PAD + VKBD_ROWS * (VKBD_KEY_H + VKBD_GAP) + VKBD_PAD;
}
static void render_vkbd(void) {
    if (!vkbd_buf)
        return;
    int pw = vkbd_panel_w();
    int ph = vkbd_panel_h();
    memset(vkbd_buf, 0, (uint32_t)(pw * ph * 4));
    gfx_rect_fill(&vkbd_ctx, 0, 0, pw, ph, COLOR_PANEL);
    int ky = VKBD_PAD;
    for (int r = 0; r < VKBD_ROWS; r++) {
        int kx = VKBD_PAD;
        for (int k = 0; vkbd_rows[r][k].label; k++) {
            int kw = vkbd_rows[r][k].w ? vkbd_rows[r][k].w : VKBD_KEY_W;
            uint16_t code = vkbd_rows[r][k].code;
            uint32_t key_col;
            if (code == vkbd_pressed_key && code != 0)
                key_col = COLOR_KEY_LIT;
            else if ((code == KEY_CAPSLOCK && vkbd_caps) || ((code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) && vkbd_shift))
                key_col = COLOR_KEY_ON;
            else
                key_col = COLOR_KEY;
            gfx_rect_rounded_fill(&vkbd_ctx, kx, ky, kw, VKBD_KEY_H, VKBD_RADIUS, key_col);
            const char *lbl = vkbd_rows[r][k].label;
            char lbl_tmp[4];
            if (lbl[0] >= 'A' && lbl[0] <= 'Z' && lbl[1] == '\0') {
                int upper = vkbd_caps ^ vkbd_shift;
                lbl_tmp[0] = upper ? lbl[0] : (char)(lbl[0] + 32);
                lbl_tmp[1] = '\0';
                lbl = lbl_tmp;
            }
            int lw = 0;
            for (int ci = 0; lbl[ci]; ci++)
                lw += get_char_width(lbl[ci]);
            int fh = get_font_height();
            draw_string_vector(&vkbd_ctx, kx + (kw - lw) / 2, ky + (VKBD_KEY_H - fh) / 2 + 15, lbl,
                               COLOR_TEXT);
            kx += kw + VKBD_GAP;
        }
        ky += VKBD_KEY_H + VKBD_GAP;
    }
}
static void send_key_to_system(uint16_t code, int release) {
    Event event = {.type = release ? EVENT_KEY_RELEASE : EVENT_KEY_PRESS, .key = code};
    uint32_t modifiers = (vkbd_shift ? KEY_MOD_SHIFT : 0) | (vkbd_caps ? KEY_MOD_CAPS : 0);
    qk_input_inject(&event, modifiers);
}
static void handle_mouse(Event *e) {
    int local_x = e->x;
    int local_y = e->y;
    int pw = vkbd_panel_w();
    int ph = vkbd_panel_h();
    if (local_x < 0 || local_x >= pw || local_y < 0 || local_y >= ph)
        return;
    if (e->type == EVENT_MOUSE_UP) {
        vkbd_pressed_key = 0;
        return;
    }
    if (e->type != EVENT_MOUSE_DOWN || e->button != MOUSE_BTN_LEFT)
        return;
    int ky = VKBD_PAD;
    for (int r = 0; r < VKBD_ROWS; r++) {
        int kx = VKBD_PAD;
        for (int k = 0; vkbd_rows[r][k].label; k++) {
            int kw = vkbd_rows[r][k].w ? vkbd_rows[r][k].w : VKBD_KEY_W;
            if (local_x >= kx && local_x < kx + kw && local_y >= ky && local_y < ky + VKBD_KEY_H) {
                uint16_t code = vkbd_rows[r][k].code;
                vkbd_pressed_key = code;
                if (code == KEY_CAPSLOCK) {
                    vkbd_caps = !vkbd_caps;
                    return;
                }
                if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) {
                    vkbd_shift = !vkbd_shift;
                    return;
                }
                send_key_to_system(code, 0);
                send_key_to_system(code, 1);
                return;
            }
            kx += kw + VKBD_GAP;
        }
        ky += VKBD_KEY_H + VKBD_GAP;
    }
}

int main(void) {
    comp_pid = qk_get_server_pid(QK_SERVER_COMPOSITOR);
    if (comp_pid <= 0)
        return 1;
    font_atlas_load_from_disk("/SYS/DAT/INTER.TTF");
    int pw = vkbd_panel_w();
    int ph = vkbd_panel_h();
    message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MSG_WIN_CREATE;
    msg.data1 = (uint32_t)pw;
    msg.data2 = (uint32_t)(ph + 34);
    strncpy((char *)msg.payload, "Virtual Keyboard", sizeof(msg.payload) - 1);
    qk_sys_ipc_send(comp_pid, &msg);
    for (;;) {
        if (qk_ipc_recv(&msg) == 0 && msg.type == MSG_WIN_CREATED)
            break;
    }
    win_id = (int)msg.data1;
    int width = 0, height = 0;
    vkbd_buf = qk_win_map_buffer(comp_pid, win_id, &width, &height);
    if (!vkbd_buf || width <= 0 || height <= 0)
        return 1;
    vkbd_ctx = (gfx_context_t){vkbd_buf, (uint32_t)width, (uint32_t)height, (uint32_t)width * 4};
    render_vkbd();
    while (1) {
        if (qk_ipc_recv(&msg) != 0)
            continue;
        if (msg.type == MSG_MOUSE_EVENT) {
            handle_mouse((Event *)msg.payload);
            render_vkbd();
        } else if (msg.type == MSG_KEY_EVENT) {
            Event *event = (Event *)msg.payload;
            if (event->key == KEY_LEFTSHIFT || event->key == KEY_RIGHTSHIFT)
                vkbd_shift = event->type == EVENT_KEY_PRESS;
            if (event->key == KEY_CAPSLOCK && event->type == EVENT_KEY_PRESS)
                vkbd_caps = !vkbd_caps;
            vkbd_pressed_key = event->type == EVENT_KEY_PRESS ? (uint16_t)event->key : 0;
            render_vkbd();
        } else if (msg.type == MSG_WIN_RESIZED) {
            uint32_t *new_buffer = qk_win_map_buffer(comp_pid, win_id, &width, &height);
            if (new_buffer && width > 0 && height > 0) {
                vkbd_buf = new_buffer;
                vkbd_ctx = (gfx_context_t){vkbd_buf, (uint32_t)width, (uint32_t)height,
                                           (uint32_t)width * 4};
                render_vkbd();
            }
        }
    }
    return 0;
}
