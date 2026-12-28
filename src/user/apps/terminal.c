#include "abi/events.h"
#include "abi/ipc.h"
#include "stdbool.h"
#include "stdlib.h"
#include "user/libui/font_atlas.h"
#include "user/libui/gfx.h"
#include "user/libc/libapi.h"
#include "user/clients/storage_client.h"
#include "user/libui/window.h"
#include <stddef.h>
#include <string.h>

#define COL_BG 0xFF1E1E1Eu
#define COL_CURSOR 0xFF888888u
#define COL_SEL_BG 0xFF264F78u

static const uint32_t ansi_pal[16] = {
    0xFFAAAAAAu, 0xFF969696u, 0xFFCC6666u, 0xFF88AA88u, 0xFFCCAA66u, 0xFF7799AAu,
    0xFF88AABBu, 0xFFCCCCCCu, 0xFFAA5555u, 0xFF99BB99u, 0xFFDDBB88u, 0xFF88AABBu,
    0xFF99BBCCu, 0xFFFFFFFFu, 0xFF666666u, 0xFFCCCCCCu,
};

#define MAX_COLS 256
#define MAX_LINES 800
#define PAD_X 12
#define PAD_Y 10
#define ROW_HEIGHT 18
static FontStyle terminal_font = {.size = 16};

static char lbuf[MAX_LINES][MAX_COLS];
static uint8_t lcol[MAX_LINES][MAX_COLS];
static int ltotal = 0;
static char lcur[MAX_COLS];
static uint8_t lcur_col[MAX_COLS];
static int lcur_len = 0;
static int scroll_up = 0;

static int lbuf_idx(int n) {
    return n % MAX_LINES;
}

static void lb_commit(void) {
    lcur[lcur_len] = 0;

    int idx = lbuf_idx(ltotal);
    int copy = lcur_len < MAX_COLS - 1 ? lcur_len : MAX_COLS - 1;
    memcpy(lbuf[idx], lcur, copy);
    memcpy(lcol[idx], lcur_col, copy);
    lbuf[idx][copy] = 0;
    ltotal++;
    lcur_len = 0;
}

static int esc_state = 0;
static char esc_buf[16];
static int esc_len = 0;
static uint8_t cur_col_idx = 0;

static void term_clear(void) {
    ltotal = 0;
    lcur_len = 0;
    scroll_up = 0;
    memset(lbuf, 0, sizeof(lbuf));
}

static int ansi_param(int fallback) {
    if (esc_len == 0)
        return fallback;
    int i = 0;
    while (i < esc_len && (esc_buf[i] == '?' || esc_buf[i] == '>'))
        i++;
    if (i == esc_len || esc_buf[i] < '0' || esc_buf[i] > '9')
        return fallback;
    int n = 0;
    while (i < esc_len && esc_buf[i] >= '0' && esc_buf[i] <= '9') {
        n = n * 10 + esc_buf[i++] - '0';
        if (n > 9999)
            return fallback;
    }
    return n;
}

static void ansi_sgr(void) {
    if (esc_len == 0) {
        cur_col_idx = 0;
        return;
    }
    int pos = 0;
    while (pos <= esc_len) {
        int n = 0, got = 0;
        while (pos < esc_len && esc_buf[pos] >= '0' && esc_buf[pos] <= '9') {
            n = n * 10 + (esc_buf[pos++] - '0');
            got = 1;
        }
        if (!got)
            break;
        if (pos < esc_len && esc_buf[pos] == ';')
            pos++;
        else
            pos = esc_len;

        if (n == 0)
            cur_col_idx = 0;
        else if (n == 1)
            cur_col_idx = 7;
        else if (n == 2)
            cur_col_idx = 1;
        else if (n == 30)
            cur_col_idx = 1;
        else if (n == 31)
            cur_col_idx = 2;
        else if (n == 32)
            cur_col_idx = 3;
        else if (n == 33)
            cur_col_idx = 4;
        else if (n == 34)
            cur_col_idx = 5;
        else if (n == 35)
            cur_col_idx = 2;
        else if (n == 36)
            cur_col_idx = 6;
        else if (n == 37)
            cur_col_idx = 0;
        else if (n == 90)
            cur_col_idx = 1;
        else if (n == 91)
            cur_col_idx = 8;
        else if (n == 92)
            cur_col_idx = 9;
        else if (n == 93)
            cur_col_idx = 10;
        else if (n == 94)
            cur_col_idx = 11;
        else if (n == 95)
            cur_col_idx = 8;
        else if (n == 96)
            cur_col_idx = 12;
        else if (n == 97)
            cur_col_idx = 7;
    }
}

static void term_put(char c) {
    if (esc_state == 1) {
        if (c == '[') {
            esc_state = 2;
            esc_len = 0;
            return;
        }
        esc_state = 0;
    } else if (esc_state == 2) {
        /* ECMA-48 CSI final bytes are 0x40..0x7e; consume the entire
         * sequence so private modes and unsupported cursor commands never
         * leak into the displayed text. */
        if ((uint8_t)c >= 0x40 && (uint8_t)c <= 0x7e) {
            esc_buf[esc_len] = 0;
            if (c == 'm') {
                ansi_sgr();
            } else if (c == 'J' && (ansi_param(0) == 2 || ansi_param(0) == 3)) {
                term_clear();
            } else if ((c == 'H' || c == 'f') && (esc_len == 0 || ansi_param(1) == 1)) {
                /* Full-screen terminal programs commonly home the cursor at
                 * the start of each animation frame. Our retained output is
                 * line based, so home is represented by a clean screen. */
                term_clear();
            } else if (c == 'K') {
                int mode = ansi_param(0);
                if (mode == 0 || mode == 2)
                    lcur_len = 0;
            } else if (c == 'C') {
                int n = ansi_param(1);
                while (n-- > 0 && lcur_len < MAX_COLS - 1) {
                    lcur[lcur_len] = ' ';
                    lcur_col[lcur_len++] = cur_col_idx;
                }
            } else if (c == 'D') {
                int n = ansi_param(1);
                lcur_len = n >= lcur_len ? 0 : lcur_len - n;
            }
            esc_state = 0;
        } else if (esc_len < 15) {
            esc_buf[esc_len++] = c;
        } else {
            esc_state = 0;
        }
        return;
    }

    if (c == '\033') {
        esc_state = 1;
        return;
    }

    if (c == '\n') {
        lb_commit();
    } else if (c == '\b') {
        if (lcur_len > 0)
            lcur_len--;
    } else if (c == '\r') {
        lcur_len = 0;
    } else if (c == '\t') {
        int spaces = 8 - (lcur_len % 8);
        while (spaces-- > 0 && lcur_len < MAX_COLS - 1) {
            lcur[lcur_len] = ' ';
            lcur_col[lcur_len++] = cur_col_idx;
        }
    } else if ((uint8_t)c >= 32 && (uint8_t)c != 127) {
        if (lcur_len < MAX_COLS - 1) {
            lcur[lcur_len] = c;
            lcur_col[lcur_len] = cur_col_idx;
            lcur_len++;
        }
    }
}

static void term_put_str(const char *s) {
    while (*s)
        term_put(*s++);
}

static int comp_pid = -1;
static int ttysh_pid = -1;
static uint32_t *gfx = 0;
static int gfx_w = 0;
static int gfx_h = 0;
static int win_id = -1;

static int vis_rows = 20;
static int output_rows = 19;

static int max_scroll_up(void) {
    int retained = ltotal < MAX_LINES ? ltotal : MAX_LINES;
    return retained > output_rows ? retained - output_rows : 0;
}

static void clamp_scroll_up(void) {
    int max = max_scroll_up();
    if (scroll_up < 0) scroll_up = 0;
    if (scroll_up > max) scroll_up = max;
}

static int sel_line0 = -1, sel_col0 = 0;
static int sel_line1 = -1, sel_col1 = 0;
static bool term_sel = false;
static int first_visible_line, visible_lines;

static void sel_cols_for_line(int line, int len, int *c0, int *c1) {
    *c0 = -1;
    *c1 = -1;
    if (sel_line0 < 0 || (sel_line0 == sel_line1 && sel_col0 == sel_col1))
        return;
    int a_line, a_col, b_line, b_col;
    if (sel_line0 < sel_line1 || (sel_line0 == sel_line1 && sel_col0 <= sel_col1)) {
        a_line = sel_line0;
        a_col = sel_col0;
        b_line = sel_line1;
        b_col = sel_col1;
    } else {
        a_line = sel_line1;
        a_col = sel_col1;
        b_line = sel_line0;
        b_col = sel_col0;
    }
    if (line < a_line || line > b_line)
        return;
    if (line == a_line && line == b_line) {
        *c0 = a_col;
        *c1 = b_col;
    } else if (line == a_line) {
        *c0 = a_col;
        *c1 = len;
    } else if (line == b_line) {
        *c0 = 0;
        *c1 = b_col;
    } else {
        *c0 = 0;
        *c1 = len;
    }
}

static void term_xy_to_lc(int mx, int my, int *out_line, int *out_col) {
    *out_line = -1;
    *out_col = 0;

    if (my < PAD_Y)
        return;
    int row = (my - PAD_Y) / ROW_HEIGHT;
    if (row >= visible_lines)
        return;
    int line = first_visible_line + row;
    *out_line = line;
    int idx = lbuf_idx(line);
    int len = strlen(lbuf[idx]);
    int px = PAD_X;
    for (int c = 0; c < len; c++) {
        int cw = get_codepoint_width_styled((uint8_t)lbuf[idx][c], terminal_font);
        if (mx < px + cw / 2) {
            *out_col = c;
            return;
        }
        px += cw;
    }
    *out_col = len;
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

static int draw_colored_line(int x, int y, const char *str, const uint8_t *cols, int len) {
    gfx_context_t ctx = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
    for (int i = 0; i < len && str[i]; i++) {
        uint32_t color = ansi_pal[cols[i] & 0xF];
        x = draw_codepoint_styled(&ctx, x, y, (uint8_t)str[i], color, terminal_font);
    }
    return x;
}

static void term_render(void) {
    if (!gfx)
        return;

    fill_rect(0, 0, gfx_w, gfx_h, COL_BG);

    int max_out = (gfx_h - 2 * PAD_Y) / ROW_HEIGHT - 1;
    if (max_out < 1)
        max_out = 1;
    output_rows = max_out;
    clamp_scroll_up();
    vis_rows = max_out + 1;

    int end = ltotal - scroll_up;
    int retained = ltotal < MAX_LINES ? ltotal : MAX_LINES;
    visible_lines = retained < max_out ? retained : max_out;
    first_visible_line = end - visible_lines;
    int y = PAD_Y + 14;
    for (int i = first_visible_line; i < end; ++i) {
        int idx = lbuf_idx(i);
        int len = strlen(lbuf[idx]);
        int c0, c1;
        sel_cols_for_line(i, len, &c0, &c1);
        if (c0 >= 0) {
            gfx_context_t ctx = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
            int x = PAD_X;
            for (int ci = 0; ci < len && lbuf[idx][ci]; ci++) {
                int cw = get_codepoint_width_styled((uint8_t)lbuf[idx][ci], terminal_font);
                if (ci >= c0 && ci < c1)
                    fill_rect(x, y - 12, cw, terminal_font.size, COL_SEL_BG);
                uint32_t color = ansi_pal[lcol[idx][ci] & 0xF];
                x = draw_codepoint_styled(&ctx, x, y, (uint8_t)lbuf[idx][ci], color, terminal_font);
            }
        } else {
            draw_colored_line(PAD_X, y, lbuf[idx], lcol[idx], len);
        }
        y += ROW_HEIGHT;
    }
    if (!scroll_up) {
        int x = draw_colored_line(PAD_X, y, lcur, lcur_col, lcur_len);
        fill_rect(x, y - 10, 1, 12, COL_CURSOR);
    }

    int track_top = PAD_Y;
    int track_bottom = gfx_h - PAD_Y;
    int track_h = track_bottom - track_top;
    if (track_h > 8 && retained > max_out) {
        int thumb_h = track_h * max_out / retained;
        if (thumb_h < 8) thumb_h = 8;
        if (thumb_h > track_h) thumb_h = track_h;
        int travel = track_h - thumb_h;
        int max_scroll = max_scroll_up();
        int thumb_y = track_top + (max_scroll ? travel * (max_scroll - scroll_up) / max_scroll : travel);
        fill_rect(gfx_w - 4, track_top, 2, track_h, 0xFF444444u);
        fill_rect(gfx_w - 4, thumb_y, 2, thumb_h, 0xFFBBBBBBu);
    }

    qk_win_dirty(comp_pid);
}

static int attach_ttysh_service(void) {
    int shell_pid = qk_get_server_pid(QK_SERVER_TTYSH);
    if (shell_pid < 0)
        return -1;
    message_t attach;
    memset(&attach, 0, sizeof(attach));
    attach.type = MSG_TERM_ATTACH;
    return qk_sys_ipc_send(shell_pid, &attach) == 0 ? shell_pid : -1;
}

int main(void) {
    comp_pid = qk_get_server_pid(QK_SERVER_DISPLAY);
    if (comp_pid < 0)
        return 1;

    message_t msg;
    win_id = qk_win_create_with_flags(comp_pid, 700, 450, "Entitty", WIN_PLACE_RIGHT);
    if (win_id < 0)
        return 1;

    terminal_font.face = font_face_load("/SYS/DAT/JETBRAI.TTF");
    if (!terminal_font.face)
        return 1;

    gfx = (uint32_t *)qk_win_map_buffer(comp_pid, win_id, &gfx_w, &gfx_h);
    if (!gfx) return 1;

    qk_set_proc_name(-1, "terminal");

    ttysh_pid = attach_ttysh_service();
    if (ttysh_pid < 0) {
        term_put_str("terminal: ttysh service unavailable\n");
        term_render();
        while (1) {
            qk_ipc_recv(&msg);
        }
    }

    term_render();

    while (1) {
        qk_ipc_recv(&msg);

        if (msg.sender_pid == ttysh_pid && msg.type == MSG_WIN_SET_CAPTION) {
            msg.data1 = win_id;
            qk_sys_ipc_send(comp_pid, &msg);
            continue;
        }
        if (msg.sender_pid == ttysh_pid && msg.type == MSG_WIN_PRINT) {
            uint32_t len = msg.data1;
            if (len > sizeof(msg.payload)) len = sizeof(msg.payload);
            if (len) {
                for (uint32_t i = 0; i < len; i++) term_put((char)msg.payload[i]);
            } else {
                for (uint32_t i = 0; i < sizeof(msg.payload) && msg.payload[i]; ++i)
                    term_put((char)msg.payload[i]);
            }
            scroll_up = 0;
            sel_line0 = -1;
            term_render();
            continue;
        }

        if (msg.sender_pid == ttysh_pid && msg.type == MSG_WIN_CLEAR) {
            ltotal = 0;
            lcur_len = 0;
            scroll_up = 0;
            term_render();
            continue;
        }

        if (msg.sender_pid == comp_pid && msg.type == MSG_WIN_RESIZED) {
            uint32_t *ng = (uint32_t *)qk_win_map_buffer(comp_pid, win_id, &gfx_w, &gfx_h);
            if (ng)
                gfx = ng;
            term_render();
            continue;
        }

        if (msg.sender_pid == comp_pid && msg.type == MSG_MOUSE_EVENT) {
            Event *ev = (Event *)msg.payload;
            int mx = ev->x, my = ev->y - TITLE_BAR_HEIGHT;
            if (ev->type == EVENT_MOUSE_SCROLL) {
                scroll_up += ev->scroll;
                clamp_scroll_up();
                sel_line0 = -1;
                term_render();
            } else if (ev->type == EVENT_MOUSE_DOWN && ev->button == MOUSE_BTN_LEFT) {
                int line, col;
                term_xy_to_lc(mx, my, &line, &col);
                if (line >= 0) {
                    sel_line0 = sel_line1 = line;
                    sel_col0 = sel_col1 = col;
                    term_sel = true;
                    term_render();
                }
            } else if (ev->type == EVENT_MOUSE_MOVE && term_sel) {
                int line, col;
                term_xy_to_lc(mx, my, &line, &col);
                if (line >= 0) {
                    sel_line1 = line;
                    sel_col1 = col;
                    term_render();
                }
            } else if (ev->type == EVENT_MOUSE_UP) {
                term_sel = false;
            }
            continue;
        }

        if (msg.sender_pid != comp_pid || msg.type != MSG_KEY_EVENT)
            continue;

        if (((Event *)msg.payload)->type != EVENT_KEY_PRESS)
            continue;
        uint32_t code = msg.data1;

        if (code == KEY_PAGEUP) {
            scroll_up += vis_rows / 2;
            clamp_scroll_up();
            term_render();
            continue;
        }
        if (code == KEY_PAGEDOWN) {
            scroll_up -= vis_rows / 2;
            clamp_scroll_up();
            term_render();
            continue;
        }

        if (ttysh_pid > 0)
            qk_sys_ipc_send(ttysh_pid, &msg);
    }

    return 0;
}
