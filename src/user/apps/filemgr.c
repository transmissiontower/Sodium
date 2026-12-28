#include "abi/ipc.h"
#include "stdbool.h"
#include "stdlib.h"
#include "user/libui/font_atlas.h"
#include "user/libui/gfx.h"
#include "user/libui/icons_def.h"
#include "user/libc/libapi.h"
#include "user/clients/app_registry.h"
#include "user/clients/storage_client.h"
#include "user/libui/window.h"
#define WIN_W 900
#define WIN_H 580
#define HEADER_H 34
#define SIDEBAR_MAX_WIDTH 185
#define SIDEBAR_MIN_WIDTH 48
#define CONTENT_Y HEADER_H
#define SB_ITEM_H 28
#define SB_ICON_SZ 16
#define SCROLLBAR_W 8
#define GITEM_W 160
#define GITEM_H 110
#define CB_HEADER 0xFF242424u
#define CB_SIDEBAR 0xFF202020u
#define CB_CONTENT 0xFF1A1A1Au
#define CB_SEL 0xFF2E2E2Eu
#define CB_HOVER 0xFF272727u
#define C_SEP 0xFF333333u
#define C_TEXT 0xFFDDDDDDu
#define C_DIM 0xFF6B7C7Cu
#define C_ACCENT 0xFF59B2D4u
#define C_SBICO 0xFF8BAAB2u
static int comp_pid = -1;
static int storage_pid = -1;
static uint32_t *gfx = 0;
static int gfx_w = 0;
static int gfx_h = 0;
static int win_id = -1;
#define MAX_DEPTH 12
static uint32_t dir_stack[MAX_DEPTH];
static char dir_names[MAX_DEPTH][16];
static int dir_depth = 0;
static uint32_t cur_cluster = 0;
static char cur_path[128] = "/";
static int fm_disk_idx = 0;
#define MAX_ENTRIES 128
typedef struct {
    int is_dir;
    uint32_t cluster;
    char name[64];
} fm_entry_t;
static fm_entry_t entries[MAX_ENTRIES];
static int entry_count = 0;
#define STASH_SIZE 8
static message_t stash_buf[STASH_SIZE];
static int stash_count = 0;
static int selected = -1;
static int grid_scroll = 0;
static int hover_sb = -1;
static int hover_grid = -1;
static int mouse_held = 0;
static int mouse_held_x = 0;
static int mouse_held_y = 0;
static int mouse_held_idx = -1;
static int drag_active = 0;
static int drag_cur_x = 0;
static int drag_cur_y = 0;
static int drop_hover_sb = -1;
static int cross_drop_active = 0;
static int comp_drag_started = 0;
static int reload_pending = 0;
static int path_editing = 0;
static char edit_buf[128];
static int edit_len = 0;
static int search_active = 0;
static char search_buf[64];
static int search_len = 0;
static char entry_paths[MAX_ENTRIES][96];
static fm_entry_t search_cache[MAX_ENTRIES];
static char search_cache_paths[MAX_ENTRIES][96];
static int search_cache_count = 0;

static int picker_mode = 0;
static int requester_pid = -1;
static char initial_nav_path[96] = {0};
static char picker_filename[64];
static int picker_fn_len = 0;
static int picker_fn_editing = 0;
static int pfn_cursor = 0;
static int pfn_sel_start = -1;
static int pfn_sel_end = -1;
static bool pfn_mouse_sel = false;

static void clip_set_fm(const char *text, int len) {
    message_t m;
    memset(&m, 0, sizeof(m));
    m.type = MSG_CLIP_SET;
    if (len > 4095)
        len = 4095;
    m.data1 = (uint32_t)len;
    memcpy(m.payload, text, len);
    qk_sys_ipc_send(comp_pid, &m);
}
static int clip_get_fm(char *out, int max) {
    message_t m = {.type = MSG_CLIP_GET};
    message_t r = {.type = MSG_CLIP_DATA};
    if (max <= 0 || qk_ipc_send_recv_type(comp_pid, &m, &r) != 0 || r.type != MSG_CLIP_DATA)
        return 0;
    uint32_t len = r.data1 < sizeof(r.payload) ? r.data1 : sizeof(r.payload);
    if (len >= (uint32_t)max)
        len = (uint32_t)max - 1;
    if (len > 0)
        memcpy(out, r.payload, len);
    out[len] = 0;
    return (int)len;
}
#define PICKER_BAR_H 36
typedef struct {
    const char *label;
    const char *path;
    int kind;
    uint32_t icon_id;
    int disk_idx;
} sb_item_t;
#define SB_STATIC 10
#define SB_MAX_DISKS 8
#define SB_MAX (SB_STATIC + 1 + SB_MAX_DISKS)
static sb_item_t sb[SB_MAX] = {
    {"Home", "/USR/DEFAULT", 0, ICON_HOME, -1},
    {"Programs", "/PRG", 0, ICON_TERMINAL, -1},
    {"System", "/SYS", 0, ICON_MONITOR, -1},
    {"Users", "/USR", 0, ICON_USERS, -1},
    {"Temp", "/TMP", 0, ICON_CLOCK, -1},
    {0, 0, 1, 0, -1},
    {"Documents", "/USR/DEFAULT/DOCS", 0, ICON_FILE_TEXT, -1},
    {"Desktop", "/USR/DEFAULT/DESK", 0, ICON_FOLDER_OPEN, -1},
    {0, 0, 1, 0, -1},
    {"Root", "/", 0, ICON_HARD_DRIVE, -1},
};
static int sb_count = SB_STATIC;
static char disk_labels[SB_MAX_DISKS][24];
static int disk_ejected[SB_MAX_DISKS];
static void rebuild_path(void);
static void load_dir(void);
static void init_disk_sidebar(void) {
    int ndisks = qk_disk_count();
    if (ndisks <= 0)
        return;
    if (ndisks > SB_MAX_DISKS)
        ndisks = SB_MAX_DISKS;
    memset(disk_ejected, 0, sizeof(disk_ejected));

    sb[sb_count].label = 0;
    sb[sb_count].path = 0;
    sb[sb_count].kind = 1;
    sb[sb_count].icon_id = 0;
    sb[sb_count].disk_idx = -1;
    sb_count++;
    for (int i = 0; i < ndisks && sb_count < SB_MAX; i++) {
        disk_info_t info;
        if (qk_disk_info(i, &info) != 0)
            continue;
        uint32_t mb = info.capacity_lo / 2048;
        const char *ts = info.read_only ? "RO" : "Disk";

        int p = 0;
        disk_labels[i][p++] = 's';
        disk_labels[i][p++] = 'd';
        disk_labels[i][p++] = '0' + (char)i;
        disk_labels[i][p++] = ' ';
        for (int j = 0; ts[j] && p < 16; j++)
            disk_labels[i][p++] = ts[j];
        disk_labels[i][p++] = ' ';
        disk_labels[i][p++] = '(';
        uint32_t val = mb;
        const char *unit = "MB";
        if (val >= 1024) {
            val = val / 1024;
            unit = "GB";
        }
        char num[12];
        int ni = 0;
        if (val == 0) {
            num[ni++] = '0';
        } else {
            uint32_t t = val;
            while (t) {
                num[ni++] = '0' + (t % 10);
                t /= 10;
            }
            for (int a = 0; a < ni / 2; a++) {
                char c = num[a];
                num[a] = num[ni - 1 - a];
                num[ni - 1 - a] = c;
            }
        }
        for (int j = 0; j < ni && p < 20; j++)
            disk_labels[i][p++] = num[j];
        disk_labels[i][p++] = ' ';
        for (int j = 0; unit[j]; j++)
            disk_labels[i][p++] = unit[j];
        disk_labels[i][p++] = ')';
        disk_labels[i][p] = 0;
        sb[sb_count].label = disk_labels[i];
        sb[sb_count].path = 0;
        sb[sb_count].kind = 2;
        sb[sb_count].icon_id = ICON_HARD_DRIVE;
        sb[sb_count].disk_idx = i;
        sb_count++;
    }
}
static void fill(int x, int y, int w, int h, uint32_t c) {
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
static void fill_alpha(int x, int y, int w, int h, uint32_t c) {
    uint8_t a = (uint8_t)(c >> 24);
    if (a == 0)
        return;
    if (a == 0xFF) {
        fill(x, y, w, h, c);
        return;
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > gfx_w) w = gfx_w - x;
    if (y + h > gfx_h) h = gfx_h - y;
    if (w <= 0 || h <= 0) return;
    uint32_t inv = 255 - a;
    uint32_t r1 = (c >> 16) & 0xFF, g1 = (c >> 8) & 0xFF, b1 = c & 0xFF;
    for (int row = 0; row < h; row++) {
        uint32_t *p = gfx + (y + row) * gfx_w + x;
        for (int k = 0; k < w; k++) {
            uint32_t bg = p[k];
            uint32_t r2 = (bg >> 16) & 0xFF, g2 = (bg >> 8) & 0xFF, b2 = bg & 0xFF;
            p[k] = 0xFF000000u | (((r1*a + r2*inv) >> 8) << 16) |
                   (((g1*a + g2*inv) >> 8) << 8) | ((b1*a + b2*inv) >> 8);
        }
    }
}
static void fill_round(int x, int y, int w, int h, uint32_t c) {
    if (w <= 0 || h <= 0)
        return;
    fill(x + 2, y, w - 4, h, c);
    fill(x, y + 2, 2, h - 4, c);
    fill(x + w - 2, y + 2, 2, h - 4, c);
    fill(x + 1, y + 1, 1, 1, c);
    fill(x + w - 2, y + 1, 1, 1, c);
    fill(x + 1, y + h - 2, 1, 1, c);
    fill(x + w - 2, y + h - 2, 1, 1, c);
}
static void dstr(int x, int y, const char *s, uint32_t c) {
    gfx_context_t ctx = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
    draw_string_vector(&ctx, x, y + 15, s, c);
}
static int str_w(const char *s) {
    int w = 0;
    while (*s) {
        w += get_char_width(*s);
        s++;
    }
    return w;
}
static bool str_ends_ext(const char *n, const char *ext3) {
    int l = 0;
    while (n[l])
        l++;
    if (l < 4 || n[l - 4] != '.')
        return false;
    for (int i = 0; i < 3; i++) {
        char c = n[l - 3 + i];
        if (c >= 'a' && c <= 'z')
            c -= 32;
        if (c != ext3[i])
            return false;
    }
    return true;
}
static int str_contains_ci(const char *hay, const char *needle) {
    if (!needle[0])
        return 1;
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        for (; needle[j] && hay[i + j]; j++) {
            char ch = hay[i + j], cn = needle[j];
            if (ch >= 'a' && ch <= 'z')
                ch -= 32;
            if (cn >= 'a' && cn <= 'z')
                cn -= 32;
            if (ch != cn)
                break;
        }
        if (!needle[j])
            return 1;
    }
    return 0;
}
static int str_eq_ci(const char *a, const char *b) {
    for (;;) {
        char ca = *a++, cb = *b++;
        if (ca >= 'a' && ca <= 'z')
            ca -= 32;
        if (cb >= 'a' && cb <= 'z')
            cb -= 32;
        if (ca != cb)
            return 0;
        if (!ca)
            return 1;
    }
}
static void rebuild_path(void) {
    if (dir_depth == 0) {
        cur_path[0] = '/';
        cur_path[1] = 0;
        return;
    }
    int pos = 0;
    cur_path[0] = 0;
    for (int i = 1; i <= dir_depth; i++) {
        if (pos < 126)
            cur_path[pos++] = '/';
        for (int j = 0; dir_names[i][j] && pos < 126; j++)
            cur_path[pos++] = dir_names[i][j];
    }
    cur_path[pos] = 0;
}
static void load_dir(void) {
    entry_count = 0;
    selected = -1;
    grid_scroll = 0;
    search_active = 0;
    search_buf[0] = 0;
    search_len = 0;
    stash_count = 0;
    message_t req;
    memset(&req, 0, sizeof(req));
    req.type = MSG_DIR_REQ;
    req.data1 = cur_cluster;
    req.data3 = (uint32_t)fm_disk_idx;
    qk_sys_ipc_send(storage_pid, &req);
    while (1) {
        message_t resp;
        qk_ipc_recv(&resp);
        qk_reap_child_exit(&resp);
        if (resp.sender_pid != storage_pid || resp.type != MSG_DIR_REPLY) {
            if (stash_count < STASH_SIZE)
                stash_buf[stash_count++] = resp;
            continue;
        }
        char *ptr = (char *)resp.payload;
        while (*ptr && entry_count < MAX_ENTRIES) {
            fm_entry_t e;
            e.is_dir = (*ptr == '1') ? 1 : 0;
            while (*ptr && *ptr != '|')
                ptr++;
            if (*ptr == '|')
                ptr++;
            int cl = 0;
            while (*ptr >= '0' && *ptr <= '9') {
                cl = cl * 10 + (*ptr - '0');
                ptr++;
            }
            e.cluster = (uint32_t)cl;
            if (*ptr == '|')
                ptr++;
            int ni = 0;
            while (*ptr && *ptr != '\n' && ni < 63)
                e.name[ni++] = *ptr++;
            e.name[ni] = 0;
            if (*ptr == '\n')
                ptr++;
            if (ni > 0 && !(e.name[0] == '.' && (ni == 1 || (ni == 2 && e.name[1] == '.'))))
                entries[entry_count++] = e;
        }
        if (resp.data1 == 0)
            break;
    }
}
static int navigate_to_path(const char *path) {
    if (!path || path[0] != '/')
        return 0;
    dir_depth = 0;
    cur_cluster = 0;
    if (path[1] == 0) {
        rebuild_path();
        return 1;
    }
    const char *p = path + 1;
    while (*p) {
        char seg[16];
        int si = 0;
        while (*p && *p != '/' && si < 15)
            seg[si++] = *p++;
        seg[si] = 0;
        if (*p == '/')
            p++;
        if (si == 0)
            continue;
        message_t req;
        memset(&req, 0, sizeof(req));
        req.type = MSG_DIR_REQ;
        req.data1 = cur_cluster;
        req.data3 = (uint32_t)fm_disk_idx;
        qk_sys_ipc_send(storage_pid, &req);
        int found = 0;
        uint16_t fc = 0;
        while (1) {
            message_t resp;
            qk_ipc_recv(&resp);
            qk_reap_child_exit(&resp);
            if (resp.sender_pid != storage_pid || resp.type != MSG_DIR_REPLY) {
                if (stash_count < STASH_SIZE)
                    stash_buf[stash_count++] = resp;
                continue;
            }
            char *rp = (char *)resp.payload;
            while (*rp && !found) {
                int is_d = (*rp == '1');
                while (*rp && *rp != '|')
                    rp++;
                if (*rp == '|')
                    rp++;
                int cl = 0;
                while (*rp >= '0' && *rp <= '9') {
                    cl = cl * 10 + (*rp - '0');
                    rp++;
                }
                if (*rp == '|')
                    rp++;
                char nm[16];
                int ni = 0;
                while (*rp && *rp != '\n' && ni < 63)
                    nm[ni++] = *rp++;
                nm[ni] = 0;
                if (*rp == '\n')
                    rp++;
                if (is_d && ni > 0 && str_eq_ci(seg, nm)) {
                    found = 1;
                    fc = (uint32_t)cl;
                }
            }
            if (resp.data1 == 0)
                break;
        }
        if (!found)
            return 0;
        if (dir_depth < MAX_DEPTH - 1) {
            dir_depth++;
            dir_stack[dir_depth] = fc;
            strncpy(dir_names[dir_depth], seg, 15);
            dir_names[dir_depth][15] = 0;
            cur_cluster = fc;
        }
    }
    rebuild_path();
    return 1;
}
static void build_search_cache(void) {
    search_cache_count = 0;

    static uint32_t q_cls[64];
    static char q_path[64][96];
    int qh = 0, qt = 0;
    q_cls[0] = 0;
    q_path[0][0] = '/';
    q_path[0][1] = 0;
    qt = 1;

    while (qh != qt && search_cache_count < MAX_ENTRIES) {
        uint16_t cls = q_cls[qh];
        char dir_path[96];
        strncpy(dir_path, q_path[qh], 95);
        dir_path[95] = 0;
        qh = (qh + 1) % 64;

        message_t req;
        memset(&req, 0, sizeof(req));
        req.type = MSG_DIR_REQ;
        req.data1 = cls;
        req.data3 = (uint32_t)fm_disk_idx;
        qk_sys_ipc_send(storage_pid, &req);

        while (1) {
            message_t resp;
            qk_ipc_recv(&resp);
            qk_reap_child_exit(&resp);
            if (resp.sender_pid != storage_pid || resp.type != MSG_DIR_REPLY) {
                if (stash_count < STASH_SIZE)
                    stash_buf[stash_count++] = resp;
                continue;
            }
            char *ptr = (char *)resp.payload;
            while (*ptr && search_cache_count < MAX_ENTRIES) {
                fm_entry_t e;
                e.is_dir = (*ptr == '1') ? 1 : 0;
                while (*ptr && *ptr != '|')
                    ptr++;
                if (*ptr == '|')
                    ptr++;
                int cl = 0;
                while (*ptr >= '0' && *ptr <= '9') {
                    cl = cl * 10 + (*ptr - '0');
                    ptr++;
                }
                e.cluster = (uint32_t)cl;
                if (*ptr == '|')
                    ptr++;
                int ni = 0;
                while (*ptr && *ptr != '\n' && ni < 63)
                    e.name[ni++] = *ptr++;
                e.name[ni] = 0;
                if (*ptr == '\n')
                    ptr++;
                if (ni == 0 || (e.name[0] == '.' && (ni == 1 || (ni == 2 && e.name[1] == '.'))))
                    continue;

                search_cache[search_cache_count] = e;
                int dl = 0;
                while (dir_path[dl] && dl < 94) {
                    search_cache_paths[search_cache_count][dl] = dir_path[dl];
                    dl++;
                }
                if (dl > 1 && search_cache_paths[search_cache_count][dl - 1] != '/')
                    search_cache_paths[search_cache_count][dl++] = '/';
                for (int k = 0; e.name[k] && dl < 95; k++)
                    search_cache_paths[search_cache_count][dl++] = e.name[k];
                search_cache_paths[search_cache_count][dl] = 0;
                search_cache_count++;

                if (e.is_dir) {
                    int nq = (qt + 1) % 64;
                    if (nq != qh) {
                        q_cls[qt] = e.cluster;
                        int dl2 = 0;
                        while (dir_path[dl2] && dl2 < 93) {
                            q_path[qt][dl2] = dir_path[dl2];
                            dl2++;
                        }
                        if (dl2 > 1 && q_path[qt][dl2 - 1] != '/')
                            q_path[qt][dl2++] = '/';
                        for (int k = 0; e.name[k] && dl2 < 95; k++)
                            q_path[qt][dl2++] = e.name[k];
                        q_path[qt][dl2] = 0;
                        qt = nq;
                    }
                }
            }
            if (resp.data1 == 0)
                break;
        }
    }
}

static void do_global_search(void) {
    entry_count = 0;
    selected = -1;
    grid_scroll = 0;
    if (!search_buf[0])
        return;
    for (int i = 0; i < search_cache_count && entry_count < MAX_ENTRIES; i++) {
        if (str_contains_ci(search_cache[i].name, search_buf)) {
            entries[entry_count] = search_cache[i];
            strncpy(entry_paths[entry_count], search_cache_paths[i], 95);
            entry_paths[entry_count][95] = 0;
            entry_count++;
        }
    }
    selected = (entry_count > 0) ? 0 : -1;
}
static int sidebar_width(void) {
    int width = gfx_w / 4;
    if (width < SIDEBAR_MIN_WIDTH)
        return SIDEBAR_MIN_WIDTH;
    return width < SIDEBAR_MAX_WIDTH ? width : SIDEBAR_MAX_WIDTH;
}

static int grid_bottom(void) {
    return gfx_h - (picker_mode ? PICKER_BAR_H : 0);
}

typedef struct {
    int columns, width, height, visible_rows, total_rows;
} Grid;

static Grid grid_layout(void) {
    int width = gfx_w - sidebar_width() - SCROLLBAR_W;
    int height = grid_bottom() - CONTENT_Y;
    int columns = width / GITEM_W;
    if (columns < 1)
        columns = 1;
    int cell_height = height < GITEM_H ? (height < 76 ? 50 : 76) : GITEM_H;
    int visible_rows = height / cell_height;
    if (visible_rows < 1)
        visible_rows = 1;
    return (Grid){columns, width / columns, cell_height, visible_rows,
                  (entry_count + columns - 1) / columns};
}

static int grid_scroll_limit(Grid grid) {
    int limit = grid.total_rows - grid.visible_rows;
    return limit > 0 ? limit : 0;
}

static int grid_entry_at(Grid grid, int x, int y) {
    x -= sidebar_width();
    if (grid.width <= 0 || x < 0 || x >= grid.columns * grid.width ||
        y < CONTENT_Y || y >= grid_bottom())
        return -1;
    int row = (y - CONTENT_Y) / grid.height + grid_scroll;
    int index = row * grid.columns + x / grid.width;
    return index >= 0 && index < entry_count ? index : -1;
}

static int fit_text(int x, int y, const char *text, int width, uint32_t color, bool tail) {
    if (width <= 0)
        return 0;
    char label[128];
    if (tail) {
        int full_width = str_w(text);
        while (*text && full_width > width)
            full_width -= get_char_width(*text++);
    }
    int length = 0, drawn = 0;
    while (length < (int)sizeof(label) - 1 && text[length]) {
        int cw = get_char_width(text[length]);
        if (cw + drawn > width)
            break;
        label[length] = text[length];
        drawn += cw;
        ++length;
    }
    label[length] = 0;
    dstr(x, y, label, color);
    return drawn;
}

static int picker_button_width(void) { return gfx_w < 420 ? 56 : 70; }
static int picker_cancel_x(void) { return gfx_w - 2 * picker_button_width() - 30; }
static int picker_action_x(void) { return gfx_w - picker_button_width() - 20; }
static int picker_field_x(void) { return gfx_w < 420 ? 8 : sidebar_width() + 10; }

static int picker_first_visible_col(void) {
    int width = picker_cancel_x() - picker_field_x() - 22;
    int cursor = pfn_cursor < picker_fn_len ? pfn_cursor : picker_fn_len;
    int first = 0, span = 0;
    for (int i = 0; i < cursor; ++i)
        span += get_char_width(picker_filename[i]);
    while (first < cursor && span >= width)
        span -= get_char_width(picker_filename[first++]);
    return first;
}

static int pfn_x_to_col(int mx) {
    int tx = picker_field_x() + 8;
    for (int i = picker_first_visible_col(); i < picker_fn_len; i++) {
        int cw = get_char_width(picker_filename[i]);
        if (mx < tx + cw / 2)
            return i;
        tx += cw;
    }
    return picker_fn_len;
}
static void render(void) {
    if (!gfx)
        return;
    fill(0, 0, gfx_w, gfx_h, CB_CONTENT);
    if (!user_font) {
        qk_win_dirty(comp_pid);
        return;
    }
    int fh = get_font_height();
    if (fh <= 0) {
        qk_win_dirty(comp_pid);
        return;
    }
    int content_w = gfx_w - sidebar_width();
    int content_h = grid_bottom() - HEADER_H;
    Grid grid = grid_layout();
    int item_w = grid.width;
    fill(0, 0, gfx_w, HEADER_H, CB_HEADER);
    fill(0, HEADER_H - 1, gfx_w, 1, C_SEP);
    {
        if (sidebar_width() >= 82) {
            int tw = str_w("Files");
            dstr((sidebar_width() + 24 - tw) / 2, (HEADER_H - fh) / 2, "Files", C_TEXT);
        }
        if (gui_icons) {
            gfx_context_t ctx2 = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
            draw_icon_sized(&ctx2, gui_icons, 8, (HEADER_H - 16) / 2, ICON_SEARCH,
                            search_active ? C_ACCENT : C_DIM, 16);
        }
    }
    fill(sidebar_width() - 1, 0, 1, HEADER_H, C_SEP);
    {
        int icon_y = (HEADER_H - 16) / 2;
        gfx_context_t ctx2 = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
        if (gui_icons) {
            draw_icon_sized(&ctx2, gui_icons, sidebar_width() + 8, icon_y, ICON_ARROW_LEFT,
                            dir_depth > 0 ? C_TEXT : C_DIM, 16);
            draw_icon_sized(&ctx2, gui_icons, sidebar_width() + 30, icon_y, ICON_ARROW_RIGHT, C_DIM, 16);
            draw_icon_sized(&ctx2, gui_icons, sidebar_width() + 52, icon_y, ICON_REFRESH, C_TEXT, 16);
        } else {
            dstr(sidebar_width() + 10, (HEADER_H - fh) / 2, "<", dir_depth > 0 ? C_TEXT : C_DIM);
            dstr(sidebar_width() + 26, (HEADER_H - fh) / 2, ">", C_DIM);
            dstr(sidebar_width() + 48, (HEADER_H - fh) / 2, "R", C_TEXT);
        }
    }
    {
        int pill_x = sidebar_width() + 76;
        int pill_y = 5;
        int pill_w = content_w - 84;
        int pill_h = HEADER_H - 10;
        fill_round(pill_x, pill_y, pill_w, pill_h, path_editing ? CB_SEL : CB_SIDEBAR);
        int pill_ty = pill_y + (pill_h - fh) / 2;
        if (path_editing) {
            int text_width = fit_text(pill_x + 10, pill_ty, edit_buf, pill_w - 16, C_TEXT, true);
            int cx2 = pill_x + 10 + text_width;
            fill(cx2, pill_ty, 1, fh, C_TEXT);
        } else {
            const char *disp = (cur_path[0] == '/' && cur_path[1] == 0) ? "Root" : cur_path;
            fit_text(pill_x + 10, pill_ty, disp, pill_w - 16, C_TEXT, true);
        }
    }
    fill(0, HEADER_H, sidebar_width(), gfx_h - HEADER_H, CB_SIDEBAR);
    fill(sidebar_width() - 1, HEADER_H, 1, gfx_h - HEADER_H, C_SEP);
#define SB_SEARCH_H 26
    if (search_active) {
        fill(0, HEADER_H, sidebar_width() - 1, SB_SEARCH_H, CB_SEL);
        fill(0, HEADER_H + SB_SEARCH_H - 1, sidebar_width() - 1, 1, C_SEP);
        int sty = HEADER_H + (SB_SEARCH_H - fh) / 2;
        if (search_buf[0]) {
            int text_width = fit_text(8, sty, search_buf, sidebar_width() - 13, C_TEXT, true);
            fill(8 + text_width, sty, 1, fh, C_TEXT);
        } else {
            fit_text(8, sty, "Search...", sidebar_width() - 13, C_DIM, false);
            fill(8, sty, 1, fh, C_TEXT);
        }
    }
    int sb_extra = search_active ? SB_SEARCH_H : 0;
    int active_sb = -1;
    for (int i = 0; i < sb_count; i++) {
        if (sb[i].kind == 2 && sb[i].disk_idx == fm_disk_idx && dir_depth == 0 &&
            cur_cluster == 0) {
            active_sb = i;
            break;
        }
        if (sb[i].kind == 0 && sb[i].path && fm_disk_idx == 0 && str_eq_ci(cur_path, sb[i].path)) {
            active_sb = i;
            break;
        }
    }
    {
        int sy = HEADER_H + 8 + sb_extra;
        for (int i = 0; i < sb_count; i++) {
            if (sb[i].kind == 1) {
                fill(12, sy + 4, sidebar_width() - 24, 1, C_SEP);
                sy += 12;
                continue;
            }
            if (!sb[i].label)
                continue;

            int ejected = (sb[i].kind == 2 && sb[i].disk_idx >= 0 &&
                           sb[i].disk_idx < SB_MAX_DISKS && disk_ejected[sb[i].disk_idx]);
            if (ejected) {
                continue;
            }
            if (i == active_sb)
                fill_round(6, sy + 2, sidebar_width() - 14, SB_ITEM_H - 4, CB_SEL);
            else if (i == drop_hover_sb && drag_active)
                fill_round(6, sy + 2, sidebar_width() - 14, SB_ITEM_H - 4, 0xFF3A3A3Au);
            else if (i == hover_sb)
                fill_round(6, sy + 2, sidebar_width() - 14, SB_ITEM_H - 4, CB_HOVER);
            uint32_t col = i == active_sb ? C_TEXT : ejected ? 0xFF444444u : C_DIM;
            int row_y = sy + (SB_ITEM_H - fh) / 2;
            if (sb[i].icon_id && gui_icons) {
                gfx_context_t ctx2 = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
                int icon_y = sy + (SB_ITEM_H - SB_ICON_SZ) / 2;
                draw_icon_sized(&ctx2, gui_icons, 12, icon_y, sb[i].icon_id, col, SB_ICON_SZ);
            }
            if (sidebar_width() >= 82)
                fit_text(38, row_y, sb[i].label, sidebar_width() - 44, col, false);
            sy += SB_ITEM_H;
        }
    }
    int dc = entry_count;
    if (dc == 0) {
        const char *msg = search_active ? (search_buf[0] ? "No results" : "Type to search...")
                                        : "Empty directory";
        int tw = str_w(msg);
        int offset = tw < content_w ? (content_w - tw) / 2 : 4;
        fit_text(sidebar_width() + offset, CONTENT_Y + (content_h - fh) / 2,
                 msg, content_w - offset - 4, C_DIM, false);
    }
    int rows_total = grid.total_rows;
    int rows_vis = grid.visible_rows;
    int max_scroll = grid_scroll_limit(grid);
    if (grid_scroll > max_scroll)
        grid_scroll = max_scroll;
    if (grid_scroll < 0)
        grid_scroll = 0;
    int icon_size = grid.height == GITEM_H ? 40 : grid.height == 76 ? 32 : 24;
    int icon_top = grid.height == GITEM_H ? 20 : 5;
#define GICON_SZ 40
    for (int row = 0; row <= rows_vis; row++) {
        int real_row = row + grid_scroll;
        if (real_row >= rows_total)
            break;
        for (int col = 0; col < grid.columns; col++) {
            int idx = real_row * grid.columns + col;
            if (idx >= dc)
                break;
            fm_entry_t *e = &entries[idx];
            int cx = sidebar_width() + col * item_w;
            int cy = CONTENT_Y + row * grid.height;
            int visible_h = grid_bottom() - cy;
            if (visible_h <= 0)
                continue;
            if (idx == selected || idx == hover_grid) {
                int bx = cx + 10, by = cy + 6;
                int bw = item_w - 20;
                int bh = grid.height - 12;
                if (bh > visible_h - 4)
                    bh = visible_h - 4;
                fill_round(bx, by, bw, bh, idx == selected ? CB_SEL : CB_HOVER);
            }
            if (gui_icons) {
                int ix = cx + (item_w - icon_size) / 2;
                int iy = cy + icon_top;
                gfx_context_t ctx2 = {gfx, (uint32_t)gfx_w, (uint32_t)grid_bottom(), (uint32_t)gfx_w * 4};
                int is_img = str_ends_ext(e->name, "BMP") || str_ends_ext(e->name, "PNG") ||
                             str_ends_ext(e->name, "JPG");
                uint32_t icon_id = e->is_dir ? ICON_FOLDER
                                   : str_ends_ext(e->name, "ELF")
                                       ? ICON_TERMINAL
                                   : str_ends_ext(e->name, "BIN") ? ICON_BINARY
                                   : is_img                       ? ICON_IMAGE
                                                                  : ICON_FILE_TEXT;
                uint32_t ic = e->is_dir ? C_ACCENT
                              : str_ends_ext(e->name, "ELF")
                                  ? 0xFF80CC80u
                              : str_ends_ext(e->name, "BIN") ? 0xFFCC9944u
                              : is_img                       ? 0xFF88AADDu
                                                             : C_TEXT;
                draw_icon_sized(&ctx2, gui_icons, ix, iy, icon_id, ic, icon_size);
            }
            int ty = cy + icon_top + icon_size + 6;
            if (ty + fh <= grid_bottom()) {
                char label[16];
                strncpy(label, e->name, 15);
                label[15] = 0;
                int tw = str_w(label);
                while (tw > item_w - 8 && label[0]) {
                    int l = 0;
                    while (label[l])
                        l++;
                    if (l <= 1)
                        break;
                    label[l - 1] = 0;
                    tw = str_w(label);
                }
                int tx = cx + (item_w - tw) / 2;
                dstr(tx, ty, label, C_TEXT);
            }
        }
    }
    if (rows_total > rows_vis) {
        int sx = gfx_w - SCROLLBAR_W;
        int sy = CONTENT_Y;
        int sh = content_h;
        fill(sx, sy, SCROLLBAR_W, sh, CB_SIDEBAR);
        int th = sh * rows_vis / rows_total;
        if (th < 16)
            th = 16;
        int ty2 = sy;
        if (rows_total > rows_vis)
            ty2 = sy + (sh - th) * grid_scroll / (rows_total - rows_vis);
        fill_round(sx + 1, ty2, SCROLLBAR_W - 2, th, C_DIM);
    }

    if (picker_mode) {
        int bar_y = gfx_h - PICKER_BAR_H;
        int bar_x = gfx_w < 420 ? 0 : sidebar_width();
        fill(bar_x, bar_y, gfx_w - bar_x, PICKER_BAR_H, CB_HEADER);
        fill(bar_x, bar_y, gfx_w - bar_x, 1, C_SEP);

        int cancel_x = picker_cancel_x();
        int action_x = picker_action_x();
        int button_w = picker_button_width();
        const char *action_label = (picker_mode == 2) ? "Save" : "Open";

        fill_round(cancel_x, bar_y + 6, button_w, 24, CB_SEL);
        int cw = str_w("Cancel");
        dstr(cancel_x + (button_w - cw) / 2, bar_y + 10, "Cancel", C_TEXT);

        fill_round(action_x, bar_y + 6, button_w, 24, C_ACCENT);
        int aw = str_w(action_label);
        dstr(action_x + (button_w - aw) / 2, bar_y + 10, action_label, 0xFF1A1A1Au);

        if (picker_mode == 2) {
            int field_x = picker_field_x();
            int field_w = cancel_x - field_x - 10;
            fill_round(field_x, bar_y + 6, field_w, 24, CB_SIDEBAR);
            if (picker_filename[0]) {
                gfx_context_t ctx2 = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
                int tx = field_x + 8;
                int ps0 = -1, ps1 = -1;
                if (pfn_sel_start >= 0 && pfn_sel_start != pfn_sel_end) {
                    ps0 = pfn_sel_start < pfn_sel_end ? pfn_sel_start : pfn_sel_end;
                    ps1 = pfn_sel_start < pfn_sel_end ? pfn_sel_end : pfn_sel_start;
                }
                int first = picker_first_visible_col();
                for (int ci = first; ci < picker_fn_len; ci++) {
                    int cw = get_char_width(picker_filename[ci]);
                    if (tx + cw >= field_x + field_w - 4)
                        break;
                    if (ps0 >= 0 && ci >= ps0 && ci < ps1)
                        fill(tx, bar_y + 8, cw, 20, 0xFF264F78u);
                    tx = draw_codepoint_vector(&ctx2, tx, bar_y + 25, (uint8_t)picker_filename[ci],
                                               C_TEXT);
                }
                if (picker_fn_editing && ps0 < 0) {
                    int cx2 = field_x + 8;
                    for (int ci = first; ci < pfn_cursor && ci < picker_fn_len; ci++)
                        cx2 += get_char_width(picker_filename[ci]);
                    if (cx2 < field_x + field_w - 4)
                        fill(cx2, bar_y + 8, 1, 20, C_TEXT);
                }
            } else {
                fit_text(field_x + 8, bar_y + 10, "Filename...", field_w - 12, C_DIM, false);
                if (picker_fn_editing)
                    fill(field_x + 8, bar_y + 8, 1, 20, C_TEXT);
            }
        }
    }

    if (drag_active && !comp_drag_started && mouse_held_idx >= 0 && mouse_held_idx < entry_count) {
        fm_entry_t *de = &entries[mouse_held_idx];
        int gw = GICON_SZ + 20, gh = GICON_SZ + fh + 20;
        int gx = drag_cur_x - gw / 2;
        int gy = drag_cur_y - TITLE_BAR_HEIGHT - gh / 2;
        if (gx < 0) gx = 0;
        if (gy < 0) gy = 0;
        if (gx + gw > gfx_w) gx = gfx_w - gw;
        if (gy + gh > gfx_h) gy = gfx_h - gh;
        fill_alpha(gx, gy, gw, gh, 0xCC2E2E2Eu);
        if (gui_icons) {
            gfx_context_t ctx2 = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
            int is_img = str_ends_ext(de->name, "BMP") || str_ends_ext(de->name, "PNG") ||
                         str_ends_ext(de->name, "JPG");
            uint32_t icon_id = de->is_dir ? ICON_FOLDER
                               : str_ends_ext(de->name, "ELF")
                                   ? ICON_TERMINAL
                               : str_ends_ext(de->name, "BIN") ? ICON_BINARY
                               : is_img                        ? ICON_IMAGE
                                                               : ICON_FILE_TEXT;
            uint32_t ic = de->is_dir ? C_ACCENT
                          : str_ends_ext(de->name, "ELF")
                              ? 0xFF80CC80u
                          : str_ends_ext(de->name, "BIN") ? 0xFFCC9944u
                          : is_img                        ? 0xFF88AADDu
                                                          : C_TEXT;
            draw_icon_sized(&ctx2, gui_icons, gx + (gw - GICON_SZ) / 2, gy + 8, icon_id, ic,
                            GICON_SZ);
        }
        char label[16];
        strncpy(label, de->name, 15);
        label[15] = 0;
        int tw = str_w(label);
        dstr(gx + (gw - tw) / 2, gy + 8 + GICON_SZ + 4, label, C_TEXT);
    }

    if (cross_drop_active) {
        int cax = sidebar_width() + 6, cay = HEADER_H + 6;
        int caw = gfx_w - sidebar_width() - 12, cah = gfx_h - HEADER_H - 12;
        fill_alpha(cax, cay, caw, cah, 0x182E2E2Eu);

        fill_round(cax, cay, caw, cah, 0xFF484848u);
        fill_round(cax + 2, cay + 2, caw - 4, cah - 4, CB_CONTENT);
    }

    qk_win_dirty(comp_pid);
}
static int spawn_elf(const char *elf_path) {
    message_t req, resp;
    memset(&req, 0, sizeof(req));
    req.type = MSG_FILE_OPEN;
    req.data1 = 0xFFFF;
    strncpy((char *)req.payload, elf_path, sizeof(req.payload) - 1);
    qk_ipc_send_recv(storage_pid, &req, &resp);
    if (resp.type != MSG_FILE_SIZE || resp.data1 == 0)
        return -1;
    uint32_t size = resp.data1;
    uint8_t *buf = (uint8_t *)malloc(size);
    if (!buf)
        return -1;
    uint32_t off = 0;
    while (off < size) {
        memset(&req, 0, sizeof(req));
        req.type = MSG_REQ_DATA;
        req.data1 = off;
        req.data2 = sizeof(resp.payload);
        qk_ipc_send_recv(storage_pid, &req, &resp);
        if (resp.type != MSG_FILE_DATA)
            break;
        uint32_t got = resp.data1;
        if (got == 0)
            break;
        if (off + got > size)
            got = size - off;
        memcpy(buf + off, resp.payload, got);
        off += got;
    }
    int pid = (off > 0) ? qk_spawn(buf, size) : -1;
    free(buf);
    return pid;
}
static void open_with(const char *app_elf, const char *file_path) {
    int pid = spawn_elf(app_elf);
    if (pid < 0)
        return;
    message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MSG_FILE_OPEN;
    msg.data3 = (uint32_t)fm_disk_idx;
    strncpy((char *)msg.payload, file_path, sizeof(msg.payload) - 1);
    qk_sys_ipc_send(pid, &msg);
}

static int open_associated(const char *filename, const char *file_path) {
    const char *base = filename;
    for (const char *p = filename; *p; ++p)
        if (*p == '/') base = p + 1;
    const char *dot = 0;
    for (const char *p = base; *p; ++p)
        if (*p == '.') dot = p;
    if (!dot || !dot[1])
        return 0;
    char extension[8];
    uint32_t n = 0;
    for (const char *p = dot + 1; *p && n < sizeof(extension) - 1; ++p) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        extension[n++] = c;
    }
    extension[n] = 0;
    char app_path[96];
    if (app_registry_resolve(storage_pid, "OPEN", extension, app_path, sizeof(app_path)) != 0)
        return 0;
    open_with(app_path, file_path);
    return 1;
}

static void picker_build_path(char *out, int outsz, const char *name) {
    strncpy(out, cur_path, outsz - 20);
    int plen = strlen(out);
    if (plen > 0 && out[plen - 1] != '/')
        out[plen++] = '/';
    strncpy(out + plen, name, outsz - plen - 1);
    out[outsz - 1] = 0;
}
static void picker_send_result(const char *path) {
    message_t r;
    memset(&r, 0, sizeof(r));
    r.type = MSG_PICKER_RESULT;
    r.data1 = 1;
    if (path)
        strncpy((char *)r.payload, path, sizeof(r.payload) - 1);
    qk_sys_ipc_send(requester_pid, &r);
    qk_sys_exit(0);
}
static void picker_send_cancel(void) {
    message_t r;
    memset(&r, 0, sizeof(r));
    r.type = MSG_PICKER_RESULT;
    r.data1 = 0;
    qk_sys_ipc_send(requester_pid, &r);
    qk_sys_exit(0);
}

static void launch_entry(int idx) {
    if (idx < 0 || idx >= entry_count)
        return;
    fm_entry_t *e = &entries[idx];

    if (picker_mode && !e->is_dir) {
        char fp[128];
        if (search_active)
            strncpy(fp, entry_paths[idx], 127);
        else
            picker_build_path(fp, sizeof(fp), e->name);
        fp[127] = 0;
        if (picker_mode == 1) {
            picker_send_result(fp);
            return;
        } else {
            strncpy(picker_filename, e->name, 63);
            picker_filename[63] = 0;
            picker_fn_len = strlen(picker_filename);
            pfn_cursor = picker_fn_len;
            pfn_sel_start = pfn_sel_end = -1;
            picker_fn_editing = 1;
            selected = idx;
            render();
            return;
        }
    }

    if (search_active) {
        const char *fp = entry_paths[idx];
        if (e->is_dir) {
            if (navigate_to_path(fp)) {
                search_active = 0;
                search_buf[0] = 0;
                search_len = 0;
                load_dir();
                render();
            }
            return;
        }
        if (open_associated(e->name, fp))
            return;
        if (str_ends_ext(e->name, "ELF")) {
            spawn_elf(fp);
            return;
        }
        if (str_ends_ext(e->name, "TTF") || str_ends_ext(e->name, "BIN"))
            return;
        return;
    }
    if (e->is_dir) {
        if (dir_depth < MAX_DEPTH - 1) {
            dir_depth++;
            dir_stack[dir_depth] = e->cluster;
            strncpy(dir_names[dir_depth], e->name, 15);
            dir_names[dir_depth][15] = 0;
            cur_cluster = e->cluster;
        }
        rebuild_path();
        load_dir();
        render();
        return;
    }
    char full_path[128];
    strncpy(full_path, cur_path, sizeof(full_path) - 20);
    int plen = strlen(full_path);
    if (plen > 0 && full_path[plen - 1] != '/')
        full_path[plen++] = '/';
    strncpy(full_path + plen, e->name, sizeof(full_path) - plen - 1);
    full_path[sizeof(full_path) - 1] = 0;
    if (open_associated(e->name, full_path))
        return;
    if (str_ends_ext(e->name, "ELF")) {
        spawn_elf(full_path);
        return;
    }
    if (str_ends_ext(e->name, "TTF") || str_ends_ext(e->name, "BIN"))
        return;
}
int main(void) {
    comp_pid = qk_get_server_pid(QK_SERVER_COMPOSITOR);
    storage_pid = qk_get_server_pid(QK_SERVER_STORAGE);
    if (comp_pid < 0 || storage_pid < 0)
        return 1;
    init_disk_sidebar();

    font_atlas_load_from_disk("/SYS/DAT/PLEX.TTF");
    icon_font_load_from_disk("/SYS/DAT/CARBON.TTF");
    {
        message_t sub;
        memset(&sub, 0, sizeof(sub));
        sub.type = MSG_DISK_SUBSCRIBE;
        qk_sys_ipc_send(storage_pid, &sub);
    }

    {
        message_t probe;
        while (qk_ipc_recv_nb(&probe) == 0) {
            qk_reap_child_exit(&probe);
            if (probe.type == MSG_PICKER_OPEN) {
                requester_pid = probe.sender_pid;
                picker_mode = (probe.data1 == 1) ? 2 : 1;
                if (probe.payload[0])
                    strncpy(picker_filename, (char *)probe.payload, 63);
                else
                    strncpy(picker_filename, "UNTITLED.TXT", 63);
                picker_filename[63] = 0;
                picker_fn_len = strlen(picker_filename);
                pfn_cursor = picker_fn_len;
                if (picker_mode == 2)
                    picker_fn_editing = 1;
                break;
            }
            if (probe.type == MSG_FILEMGR_NAVIGATE && probe.payload[0]) {
                strncpy(initial_nav_path, (char *)probe.payload, 95);
                initial_nav_path[95] = 0;
                break;
            }
            if (stash_count < STASH_SIZE)
                stash_buf[stash_count++] = probe;
        }
    }
    const char *win_title = picker_mode == 1   ? "Open File"
                            : picker_mode == 2 ? "Save File"
                                               : "Files";
    message_t msg;
    win_id = qk_win_create(comp_pid, WIN_W, WIN_H, win_title);
    if (win_id < 0) return 1;
    gfx = (uint32_t *)qk_win_map_buffer(comp_pid, win_id, &gfx_w, &gfx_h);
    if (!gfx) return 1;
    qk_set_proc_name(-1, "filemgr");
    dir_depth = 0;
    dir_stack[0] = 0;
    cur_cluster = 0;
    rebuild_path();
    load_dir();
    if (initial_nav_path[0] && navigate_to_path(initial_nav_path))
        load_dir();
    render();
    while (1) {
        if (stash_count > 0) {
            msg = stash_buf[--stash_count];
        } else {
            qk_ipc_recv(&msg);
        }
        int needs_render = 0;
        do {
            qk_reap_child_exit(&msg);
            if (msg.type == MSG_DISK_CHANGED) {
                int di = (int)msg.data1;
                int mounted = (int)msg.data2;
                if (di >= 0 && di < SB_MAX_DISKS) {
                    disk_ejected[di] = mounted ? 0 : 1;
                    if (!mounted && fm_disk_idx == di) {
                        fm_disk_idx = 0;
                        dir_depth = 0;
                        cur_cluster = 0;
                        rebuild_path();
                        load_dir();
                    }
                    needs_render = 1;
                }
            } else if (msg.sender_pid == comp_pid && msg.type == MSG_WIN_RESIZED) {
                int first_entry = grid_scroll * grid_layout().columns;
                uint32_t *ng = (uint32_t *)qk_win_map_buffer(comp_pid, win_id, &gfx_w, &gfx_h);
                if (ng) {
                    gfx = ng;
                    Grid grid = grid_layout();
                    grid_scroll = first_entry / grid.columns;
                    int limit = grid_scroll_limit(grid);
                    if (grid_scroll > limit)
                        grid_scroll = limit;
                    hover_grid = hover_sb = -1;
                    needs_render = 1;
                }
            } else if (msg.sender_pid == comp_pid && msg.type == MSG_MOUSE_EVENT) {
                Event *ev = (Event *)msg.payload;
                if (ev->type == EVENT_MOUSE_SCROLL) {
                    grid_scroll += ev->scroll;
                    int limit = grid_scroll_limit(grid_layout());
                    if (grid_scroll < 0)
                        grid_scroll = 0;
                    if (grid_scroll > limit)
                        grid_scroll = limit;
                    needs_render = 1;
                } else if (ev->type == EVENT_MOUSE_MOVE) {
                    int mx = ev->x;
                    int my = ev->y - TITLE_BAR_HEIGHT;
                    int new_hsb = -1, new_hg = -1;
                    int sb_extra_h = search_active ? SB_SEARCH_H : 0;
                    if (mx >= 0 && mx < sidebar_width() && my >= HEADER_H && my < grid_bottom()) {
                        int sy2 = HEADER_H + 8 + sb_extra_h;
                        for (int i = 0; i < sb_count; i++) {
                            if (sb[i].kind == 1) {
                                sy2 += 12;
                                continue;
                            }
                            if (!sb[i].label)
                                continue;
                            if (sb[i].kind == 2 && sb[i].disk_idx > 0 &&
                                sb[i].disk_idx < SB_MAX_DISKS && disk_ejected[sb[i].disk_idx])
                                continue;
                            if (my >= sy2 && my < sy2 + SB_ITEM_H)
                                new_hsb = i;
                            sy2 += SB_ITEM_H;
                        }
                    }
                    new_hg = grid_entry_at(grid_layout(), mx, my);
                    if (pfn_mouse_sel && picker_fn_editing) {
                        int col = pfn_x_to_col(mx);
                        pfn_sel_end = col;
                        pfn_cursor = col;
                        needs_render = 1;
                    }
                    if (mouse_held && mouse_held_idx >= 0) {
                        drag_cur_x = ev->x;
                        drag_cur_y = ev->y;
                        if (!drag_active) {
                            int ddx = ev->x - mouse_held_x;
                            int ddy = ev->y - mouse_held_y;
                            if (ddx < 0) ddx = -ddx;
                            if (ddy < 0) ddy = -ddy;
                            if (ddx + ddy > 8) {
                                drag_active = 1;

                                if (!entries[mouse_held_idx].is_dir) {
                                    uint8_t dpayload[4 + 4 + 64];
                                    uint32_t d = (uint32_t)fm_disk_idx;
                                    uint32_t c = cur_cluster;
                                    memcpy(dpayload, &d, 4);
                                    memcpy(dpayload + 4, &c, 4);
                                    const char *fn = entries[mouse_held_idx].name;
                                    int fnl = strlen(fn);
                                    if (fnl > 63) fnl = 63;
                                    memcpy(dpayload + 8, fn, fnl);
                                    dpayload[8 + fnl] = 0;
                                    drag_start(1, dpayload, 8 + fnl + 1);
                                    comp_drag_started = 1;
                                }
                            }
                        }
                        if (drag_active) {
                            int new_dsb = -1;
                            if (mx >= 0 && mx < sidebar_width() && my >= HEADER_H) {
                                int sy2 = HEADER_H + 8 + sb_extra_h;
                                for (int i = 0; i < sb_count; i++) {
                                    if (sb[i].kind == 1) { sy2 += 12; continue; }
                                    if (!sb[i].label) continue;
                                    if (sb[i].kind == 2 && sb[i].disk_idx > 0 &&
                                        sb[i].disk_idx < SB_MAX_DISKS && disk_ejected[sb[i].disk_idx])
                                        continue;
                                    if (my >= sy2 && my < sy2 + SB_ITEM_H && sb[i].kind == 0)
                                        new_dsb = i;
                                    sy2 += SB_ITEM_H;
                                }
                            }
                            if (new_dsb != drop_hover_sb) {
                                drop_hover_sb = new_dsb;
                                needs_render = 1;
                            } else {
                                needs_render = 1;
                            }
                        }
                    }
                    if (new_hsb != hover_sb || new_hg != hover_grid)
                        needs_render = 1;
                    hover_sb = new_hsb;
                    hover_grid = new_hg;
                } else if (ev->type == EVENT_MOUSE_DOWN && ev->button == MOUSE_BTN_LEFT) {
                    int cx = ev->x;
                    int cy = ev->y - TITLE_BAR_HEIGHT;
                    if (cy >= 0 && cy < HEADER_H && cx >= sidebar_width() + 4 && cx < sidebar_width() + 38 &&
                        dir_depth > 0) {
                        dir_depth--;
                        cur_cluster = dir_stack[dir_depth];
                        rebuild_path();
                        load_dir();
                        needs_render = 1;
                    } else if (cy >= 0 && cy < HEADER_H && cx >= sidebar_width() + 48 &&
                               cx < sidebar_width() + 70) {
                        load_dir();
                        needs_render = 1;
                    } else if (cy >= 5 && cy < HEADER_H - 5 && cx >= sidebar_width() + 76 &&
                               cx < gfx_w - 8) {
                        if (!path_editing) {
                            path_editing = 1;
                            strncpy(edit_buf, cur_path, 127);
                            edit_buf[127] = 0;
                            edit_len = strlen(edit_buf);
                            needs_render = 1;
                        }
                    } else if (cx >= 0 && cx < sidebar_width() && cy >= 0 && cy < HEADER_H) {
                        search_active = !search_active;
                        if (!search_active) {
                            search_buf[0] = 0;
                            search_len = 0;
                            load_dir();
                        } else {
                            search_buf[0] = 0;
                            search_len = 0;
                            build_search_cache();
                            do_global_search();
                        }
                        needs_render = 1;
                    } else if (cx >= 0 && cx < sidebar_width() && cy >= HEADER_H &&
                               (gfx_w >= 420 || cy < grid_bottom())) {
                        int sb_extra_c = search_active ? SB_SEARCH_H : 0;
                        int sy = HEADER_H + 8 + sb_extra_c;
                        for (int i = 0; i < sb_count; i++) {
                            if (sb[i].kind == 1) {
                                sy += 12;
                                continue;
                            }
                            if (!sb[i].label)
                                continue;
                            if (sb[i].kind == 2 && sb[i].disk_idx > 0 &&
                                sb[i].disk_idx < SB_MAX_DISKS && disk_ejected[sb[i].disk_idx])
                                continue;
                            if (cy >= sy && cy < sy + SB_ITEM_H) {
                                if (sb[i].kind == 2 && sb[i].disk_idx >= 0) {
                                    int di = sb[i].disk_idx;

                                    fm_disk_idx = di;
                                    dir_depth = 0;
                                    cur_cluster = 0;
                                    rebuild_path();
                                    load_dir();
                                    needs_render = 1;
                                } else if (sb[i].path) {
                                    int prev_disk = fm_disk_idx;
                                    fm_disk_idx = 0;
                                    if (navigate_to_path(sb[i].path)) {
                                        load_dir();
                                        needs_render = 1;
                                    } else {
                                        fm_disk_idx = prev_disk;
                                    }
                                }
                                break;
                            }
                            sy += SB_ITEM_H;
                        }
                    } else if (picker_mode && cy >= (int)(gfx_h - PICKER_BAR_H)) {
                        int bar_y = gfx_h - PICKER_BAR_H;
                        int cancel_x = picker_cancel_x();
                        int action_x = picker_action_x();
                        int button_w = picker_button_width();
                        if (cx >= cancel_x && cx < cancel_x + button_w && cy >= bar_y + 6 &&
                            cy < bar_y + 30) {
                            picker_send_cancel();
                        } else if (cx >= action_x && cx < action_x + button_w && cy >= bar_y + 6 &&
                                   cy < bar_y + 30) {
                            if (picker_mode == 1 && selected >= 0 && !entries[selected].is_dir) {
                                char fp[128];
                                picker_build_path(fp, sizeof(fp), entries[selected].name);
                                picker_send_result(fp);
                            } else if (picker_mode == 2 && picker_filename[0]) {
                                char fp[128];
                                picker_build_path(fp, sizeof(fp), picker_filename);
                                picker_send_result(fp);
                            }
                        } else if (picker_mode == 2 && cx >= picker_field_x() && cx < cancel_x - 10) {
                            picker_fn_editing = 1;
                            int pcol = pfn_x_to_col(cx);
                            pfn_cursor = pcol;
                            pfn_sel_start = pcol;
                            pfn_sel_end = pcol;
                            pfn_mouse_sel = true;
                            needs_render = 1;
                        }
                    } else {
                        int idx = grid_entry_at(grid_layout(), cx, cy);
                        if (idx >= 0) {
                            mouse_held = 1;
                            mouse_held_x = ev->x;
                            mouse_held_y = ev->y;
                            mouse_held_idx = idx;
                            drag_active = 0;
                            drop_hover_sb = -1;
                            if (idx == selected) {
                                if (needs_render)
                                    render();
                                needs_render = 0;
                                launch_entry(idx);
                                mouse_held = 0;
                                mouse_held_idx = -1;
                            } else {
                                selected = idx;
                                needs_render = 1;
                            }
                        }
                    }
                } else if (ev->type == EVENT_MOUSE_UP) {
                    pfn_mouse_sel = false;
                    if (drag_active && mouse_held_idx >= 0 && drop_hover_sb >= 0 &&
                        drop_hover_sb < sb_count && sb[drop_hover_sb].kind == 0 &&
                        sb[drop_hover_sb].path && !entries[mouse_held_idx].is_dir) {
                        message_t mv;
                        memset(&mv, 0, sizeof(mv));
                        mv.type = MSG_FILE_MOVE;
                        mv.data1 = (uint32_t)fm_disk_idx;
                        mv.data2 = cur_cluster;
                        const char *fname = entries[mouse_held_idx].name;
                        int fnl = strlen(fname);
                        memcpy(mv.payload, fname, fnl + 1);
                        const char *dpath = sb[drop_hover_sb].path;
                        int dpl = strlen(dpath);
                        if (fnl + 1 + dpl + 1 <= 4096)
                            memcpy(mv.payload + fnl + 1, dpath, dpl + 1);
                        qk_sys_ipc_send(storage_pid, &mv);
                        message_t reply;
                        qk_ipc_recv(&reply);
                        qk_reap_child_exit(&reply);
                        load_dir();
                        needs_render = 1;
                    }
                    mouse_held = 0;
                    mouse_held_idx = -1;
                    drag_active = 0;
                    drop_hover_sb = -1;
                    cross_drop_active = 0;
                    comp_drag_started = 0;
                }
            } else if (msg.sender_pid == comp_pid && msg.type == MSG_KEY_EVENT) {
                uint32_t sc = msg.data1;
                bool ctrl = (msg.data2 & KEY_MOD_CTRL) != 0;
                if (((Event *)msg.payload)->type == EVENT_KEY_PRESS) {
                    if (picker_fn_editing) {
                        if (ctrl && sc == KEY_A) {
                            pfn_sel_start = 0;
                            pfn_sel_end = picker_fn_len;
                            pfn_cursor = picker_fn_len;
                            needs_render = 1;
                        } else if (ctrl && sc == KEY_C) {
                            if (pfn_sel_start >= 0 && pfn_sel_start != pfn_sel_end) {
                                int cs0 = pfn_sel_start < pfn_sel_end ? pfn_sel_start : pfn_sel_end;
                                int cs1 = pfn_sel_start < pfn_sel_end ? pfn_sel_end : pfn_sel_start;
                                clip_set_fm(picker_filename + cs0, cs1 - cs0);
                            }
                        } else if (ctrl && sc == KEY_X) {
                            if (pfn_sel_start >= 0 && pfn_sel_start != pfn_sel_end) {
                                int cs0 = pfn_sel_start < pfn_sel_end ? pfn_sel_start : pfn_sel_end;
                                int cs1 = pfn_sel_start < pfn_sel_end ? pfn_sel_end : pfn_sel_start;
                                clip_set_fm(picker_filename + cs0, cs1 - cs0);
                                memmove(picker_filename + cs0, picker_filename + cs1,
                                        picker_fn_len - cs1 + 1);
                                picker_fn_len -= (cs1 - cs0);
                                pfn_cursor = cs0;
                                pfn_sel_start = pfn_sel_end = -1;
                                needs_render = 1;
                            }
                        } else if (ctrl && sc == KEY_V) {
                            char cb[64];
                            int cl = clip_get_fm(cb, sizeof(cb));
                            if (cl > 0) {
                                if (pfn_sel_start >= 0 && pfn_sel_start != pfn_sel_end) {
                                    int cs0 =
                                        pfn_sel_start < pfn_sel_end ? pfn_sel_start : pfn_sel_end;
                                    int cs1 =
                                        pfn_sel_start < pfn_sel_end ? pfn_sel_end : pfn_sel_start;
                                    memmove(picker_filename + cs0, picker_filename + cs1,
                                            picker_fn_len - cs1 + 1);
                                    picker_fn_len -= (cs1 - cs0);
                                    pfn_cursor = cs0;
                                    pfn_sel_start = pfn_sel_end = -1;
                                }
                                if (picker_fn_len + cl < 63) {
                                    memmove(picker_filename + pfn_cursor + cl,
                                            picker_filename + pfn_cursor,
                                            picker_fn_len - pfn_cursor + 1);
                                    memcpy(picker_filename + pfn_cursor, cb, cl);
                                    pfn_cursor += cl;
                                    picker_fn_len += cl;
                                    needs_render = 1;
                                }
                            }
                        } else if (sc == KEY_ESC) {
                            picker_fn_editing = 0;
                            pfn_sel_start = pfn_sel_end = -1;
                            needs_render = 1;
                        } else if (sc == KEY_ENTER) {
                            if (picker_filename[0]) {
                                char fp[128];
                                picker_build_path(fp, sizeof(fp), picker_filename);
                                picker_send_result(fp);
                            }
                        } else if (sc == KEY_BACKSPACE) {
                            if (pfn_sel_start >= 0 && pfn_sel_start != pfn_sel_end) {
                                int ps0 = pfn_sel_start < pfn_sel_end ? pfn_sel_start : pfn_sel_end;
                                int ps1 = pfn_sel_start < pfn_sel_end ? pfn_sel_end : pfn_sel_start;
                                memmove(picker_filename + ps0, picker_filename + ps1,
                                        picker_fn_len - ps1 + 1);
                                picker_fn_len -= (ps1 - ps0);
                                pfn_cursor = ps0;
                                pfn_sel_start = pfn_sel_end = -1;
                                needs_render = 1;
                            } else if (pfn_cursor > 0) {
                                memmove(picker_filename + pfn_cursor - 1,
                                        picker_filename + pfn_cursor,
                                        picker_fn_len - pfn_cursor + 1);
                                pfn_cursor--;
                                picker_fn_len--;
                                needs_render = 1;
                            }
                        } else {
                            char ch = qk_key_to_char(sc, msg.data2);
                            if (ch) {
                                if (pfn_sel_start >= 0 && pfn_sel_start != pfn_sel_end) {
                                    int ps0 =
                                        pfn_sel_start < pfn_sel_end ? pfn_sel_start : pfn_sel_end;
                                    int ps1 =
                                        pfn_sel_start < pfn_sel_end ? pfn_sel_end : pfn_sel_start;
                                    memmove(picker_filename + ps0, picker_filename + ps1,
                                            picker_fn_len - ps1 + 1);
                                    picker_fn_len -= (ps1 - ps0);
                                    pfn_cursor = ps0;
                                    pfn_sel_start = pfn_sel_end = -1;
                                }
                                if (picker_fn_len < 63) {
                                    memmove(picker_filename + pfn_cursor + 1,
                                            picker_filename + pfn_cursor,
                                            picker_fn_len - pfn_cursor + 1);
                                    picker_filename[pfn_cursor++] = ch;
                                    picker_fn_len++;
                                    needs_render = 1;
                                }
                            }
                        }
                    } else if (path_editing) {
                        if (sc == KEY_ESC) {
                            path_editing = 0;
                            needs_render = 1;
                        } else if (sc == KEY_ENTER) {
                            path_editing = 0;
                            if (navigate_to_path(edit_buf)) {
                                load_dir();
                            }
                            needs_render = 1;
                        } else if (sc == KEY_BACKSPACE) {
                            if (edit_len > 0) {
                                edit_buf[--edit_len] = 0;
                                needs_render = 1;
                            }
                        } else {
                            char ch = qk_key_to_char(sc, msg.data2);
                            if (ch && edit_len < 126) {
                                edit_buf[edit_len++] = ch;
                                edit_buf[edit_len] = 0;
                                needs_render = 1;
                            }
                        }
                    } else if (search_active) {
                        if (sc == KEY_ESC) {
                            search_active = 0;
                            search_buf[0] = 0;
                            search_len = 0;
                            load_dir();
                            needs_render = 1;
                        } else if (sc == KEY_BACKSPACE) {
                            if (search_len > 0) {
                                search_buf[--search_len] = 0;
                                do_global_search();
                                needs_render = 1;
                            }
                        } else if (sc == KEY_ENTER) {
                            if (selected >= 0 && selected < entry_count) {
                                if (needs_render)
                                    render();
                                needs_render = 0;
                                launch_entry(selected);
                            }
                        } else {
                            char ch = qk_key_to_char(sc, msg.data2);
                            if (ch && search_len < 63) {
                                search_buf[search_len++] = ch;
                                search_buf[search_len] = 0;
                                do_global_search();
                                needs_render = 1;
                            }
                        }
                    } else {
                        Grid grid = grid_layout();
                        int max_s = grid_scroll_limit(grid);
                        if (sc == KEY_LEFT) {
                            if (selected > 0)
                                selected--;
                            needs_render = 1;
                        } else if (sc == KEY_RIGHT) {
                            if (selected < entry_count - 1)
                                selected++;
                            needs_render = 1;
                        } else if (sc == KEY_UP) {
                            if (selected >= grid.columns)
                                selected -= grid.columns;
                            needs_render = 1;
                        } else if (sc == KEY_DOWN) {
                            if (selected + grid.columns < entry_count)
                                selected += grid.columns;
                            needs_render = 1;
                        } else if (sc == KEY_ENTER) {
                            if (selected >= 0) {
                                if (needs_render)
                                    render();
                                needs_render = 0;
                                launch_entry(selected);
                            }
                        } else if (sc == KEY_BACKSPACE) {
                            if (dir_depth > 0) {
                                dir_depth--;
                                cur_cluster = dir_stack[dir_depth];
                                rebuild_path();
                                load_dir();
                                needs_render = 1;
                            }
                        } else if (sc == KEY_F5) {
                            load_dir();
                            needs_render = 1;
                        }
                        if (needs_render && selected >= 0) {
                            int sel_row = selected / grid.columns;
                            if (sel_row < grid_scroll)
                                grid_scroll = sel_row;
                            if (sel_row >= grid_scroll + grid.visible_rows)
                                grid_scroll = sel_row - grid.visible_rows + 1;
                            if (grid_scroll > max_s)
                                grid_scroll = max_s;
                            if (grid_scroll < 0)
                                grid_scroll = 0;
                        }
                    }
                }
            } else if (msg.type == MSG_DRAG_OVER) {
                if (!cross_drop_active) {
                    cross_drop_active = 1;
                    needs_render = 1;
                }
            } else if (msg.type == MSG_DRAG_LEFT) {
                if (cross_drop_active) {
                    cross_drop_active = 0;
                    needs_render = 1;
                }
            } else if (msg.type == MSG_DRAG_CANCEL) {

                if (msg.data1 == 1)
                    reload_pending = 1;
                mouse_held = 0;
                mouse_held_idx = -1;
                drag_active = 0;
                drop_hover_sb = -1;
                cross_drop_active = 0;
                comp_drag_started = 0;
                needs_render = 1;
            } else if (msg.type == MSG_DROP && msg.sender_pid == comp_pid && msg.data1 == 1) {
                cross_drop_active = 0;

                uint32_t src_disk, src_cluster2;
                memcpy(&src_disk, msg.payload, 4);
                memcpy(&src_cluster2, msg.payload + 4, 4);
                const char *drop_fn = (const char *)(msg.payload + 8);
                int drop_src_pid = (int)msg.data3;
                if (drop_fn[0]) {
                    if ((int)src_disk == fm_disk_idx) {

                        message_t mv;
                        memset(&mv, 0, sizeof(mv));
                        mv.type = MSG_FILE_MOVE;
                        mv.data1 = src_disk;
                        mv.data2 = src_cluster2;
                        int fnl = strlen(drop_fn);
                        if (fnl > 63) fnl = 63;
                        memcpy(mv.payload, drop_fn, fnl);
                        mv.payload[fnl] = 0;
                        int dpl = strlen(cur_path);
                        if (fnl + 1 + dpl + 1 <= 4096)
                            memcpy(mv.payload + fnl + 1, cur_path, dpl + 1);
                        qk_sys_ipc_send(storage_pid, &mv);
                        message_t reply;
                        qk_ipc_recv(&reply);
                        qk_reap_child_exit(&reply);
                    } else {

                        message_t req, resp;
                        memset(&req, 0, sizeof(req));
                        req.type = MSG_FILE_OPEN;
                        req.data1 = src_cluster2;
                        req.data3 = src_disk;
                        int fnl2 = strlen(drop_fn);
                        if (fnl2 > 63) fnl2 = 63;
                        memcpy(req.payload, drop_fn, fnl2);
                        req.payload[fnl2] = 0;
                        qk_ipc_send_recv(storage_pid, &req, &resp);
                        if (resp.type == MSG_FILE_SIZE && resp.data1 > 0) {
                            uint32_t fsz = resp.data1;
                            uint8_t *fbuf = (uint8_t *)malloc(fsz);
                            if (fbuf) {
                                uint32_t off = 0;
                                while (off < fsz) {
                                    memset(&req, 0, sizeof(req));
                                    req.type = MSG_REQ_DATA;
                                    req.data1 = off;
                                    req.data2 = sizeof(resp.payload);
                                    qk_ipc_send_recv(storage_pid, &req, &resp);
                                    if (resp.type != MSG_FILE_DATA || resp.data1 == 0)
                                        break;
                                    uint32_t got = resp.data1;
                                    if (off + got > fsz) got = fsz - off;
                                    memcpy(fbuf + off, resp.payload, got);
                                    off += got;
                                }
                                if (off == fsz &&
                                    storage_send_file(storage_pid, cur_cluster, drop_fn,
                                                      fbuf, fsz, fm_disk_idx) == 0) {
                                    message_t del;
                                    memset(&del, 0, sizeof(del));
                                    del.type = MSG_FILE_DELETE;
                                    del.data1 = src_disk;
                                    del.data2 = src_cluster2;
                                    memcpy(del.payload, drop_fn, fnl2);
                                    del.payload[fnl2] = 0;
                                    qk_ipc_send_recv(storage_pid, &del, &resp);
                                }
                                free(fbuf);
                            }
                        }
                    }
                    load_dir();

                    if (drop_src_pid > 0) {
                        message_t reload;
                        memset(&reload, 0, sizeof(reload));
                        reload.type = MSG_DRAG_CANCEL;
                        reload.data1 = 1;
                        qk_sys_ipc_send(drop_src_pid, &reload);
                    }
                }
                needs_render = 1;
            }
        } while (qk_ipc_recv_nb(&msg) == 0);
        if (needs_render)
            render();
        if (reload_pending) {
            reload_pending = 0;
            load_dir();
            render();
        }
    }
    return 0;
}
