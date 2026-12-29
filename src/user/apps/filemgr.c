#include "abi/ipc.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "user/libui/font_atlas.h"
#include "user/libui/gfx.h"
#include "user/libui/icons_def.h"
#include "user/runtime/format.h"
#include "user/runtime/libapi.h"
#include "user/clients/app_registry.h"
#include "user/clients/storage_client.h"
#include "user/libui/window.h"
#define WIN_W 899
#define WIN_H 560
#define HEADER_H TITLE_BAR_HEIGHT
#define NAV_PADDING 8
#define NAV_WIDTH WINDOW_BUTTON_SIZE
#define NAV_LEFT (WINDOW_CONTROLS_WIDTH + NAV_PADDING)
#define VIEW_WIDTH 26
#define SEARCH_WIDTH (HEADER_H + 1)
#define DOCUMENTS_PATH "/USR/DEFAULT/DOCS"
#define SIDEBAR_MAX_WIDTH 173
#define SIDEBAR_MIN_WIDTH 48
#define CONTENT_RADIUS 3
#define LIST_HEADER_H 34
#define LIST_ROW_H 34
#define LIST_NAME_X 50
#define SB_ITEM_H 26
#define SB_ICON_SZ 16
#define SCROLLBAR_W 8
#define GITEM_W 98
#define GITEM_H 94
#define GICON_SZ 52
#define CB_HEADER WINDOW_HEADER_COLOR
#define CB_SIDEBAR WINDOW_HEADER_COLOR
#define CB_CONTENT 0xFF1E1E1Eu
#define CB_SEL 0xFF262626u
#define CB_HOVER 0xFF272727u
#define C_SEP 0xFF393939u
#define C_TEXT 0xFFDDDDDDu
#define C_DIM 0xFF969696u
#define C_ACCENT 0xFFECECECu
static FontStyle regular = {.size = 15};
static FontStyle heading = {.size = 15};
static FontStyle caption = {.size = 13};
static bool list_view;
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
static int forward_depth;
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
static int sidebar_scroll = 0;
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
static bool search_active;
static char search_buf[64];
static int search_len = 0;

typedef struct {
    fm_entry_t entry;
    uint32_t parent_cluster;
    char location[96];
} SearchEntry;

static SearchEntry search_cache[MAX_ENTRIES];
static const SearchEntry *matches[MAX_ENTRIES];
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

#define PICKER_BAR_H 36
typedef enum { SHORTCUT, SECTION, DISK } SidebarKind;
typedef enum { PINNED, DRIVES, SECTION_COUNT } SidebarSection;
typedef struct {
    const char *label;
    const char *path;
    SidebarKind kind;
    uint32_t icon_id;
    SidebarSection section;
    int disk_idx;
} SidebarItem;

#define SB_MAX_DISKS 8
#define SB_STATIC 6
static SidebarItem sb[SB_STATIC + SB_MAX_DISKS] = {
    {"Pinned", 0, SECTION, 0, PINNED, -1},
    {"Downloads", "/USR/DEFAULT/DOWNLOAD", SHORTCUT, ICON_DOWNLOAD, PINNED, -1},
    {"Documents", DOCUMENTS_PATH, SHORTCUT, ICON_DOCUMENTS, PINNED, -1},
    {"Pictures", "/USR/DEFAULT/PICTURES", SHORTCUT, ICON_PICTURES, PINNED, -1},
    {"Apps", "/PRG", SHORTCUT, ICON_APPS, PINNED, -1},
    {"Drives", 0, SECTION, 0, DRIVES, -1},
};
static int sb_count = SB_STATIC;
static bool collapsed[SECTION_COUNT];
static char disk_labels[SB_MAX_DISKS][12];
static int disk_ejected[SB_MAX_DISKS];

static void init_disk_sidebar(void) {
    int ndisks = qk_disk_count();
    for (int i = 0; i < ndisks && i < SB_MAX_DISKS; ++i) {
        disk_info_t info;
        if (qk_disk_info(i, &info) != 0)
            continue;
        strncpy(disk_labels[i], i ? "Disk 0" : "Sodium", sizeof(disk_labels[i]) - 1);
        if (i)
            disk_labels[i][5] = '0' + i;
        sb[sb_count++] = (SidebarItem){disk_labels[i], 0, DISK, ICON_HARD_DRIVE, DRIVES, i};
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
    draw_string_styled(&ctx, x, y + 11, s, c, regular);
}
static int char_width(char ch) {
    return get_codepoint_width_styled((uint8_t)ch, regular);
}
static int str_w(const char *s) {
    return get_string_width_styled(s, regular);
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
    selected = hover_grid = mouse_held_idx = -1;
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
    int depth = 0;
    uint32_t clusters[MAX_DEPTH] = {0};
    char names[MAX_DEPTH][16] = {{0}};
    const char *p = path + 1;
    while (*p) {
        char seg[16];
        int si = 0;
        while (*p && *p != '/' && si < 15)
            seg[si++] = *p++;
        seg[si] = 0;
        if (*p && *p != '/')
            return 0;
        if (*p == '/')
            p++;
        if (si == 0)
            continue;
        message_t req;
        memset(&req, 0, sizeof(req));
        req.type = MSG_DIR_REQ;
        req.data1 = clusters[depth];
        req.data3 = (uint32_t)fm_disk_idx;
        if (qk_sys_ipc_send(storage_pid, &req) != 0)
            return 0;
        int found = 0;
        uint32_t fc = 0;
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
                char nm[64];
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
        if (!found || depth == MAX_DEPTH - 1)
            return 0;
        clusters[++depth] = fc;
        memcpy(names[depth], seg, si);
    }
    dir_depth = forward_depth = depth;
    cur_cluster = clusters[depth];
    memcpy(dir_stack, clusters, sizeof(dir_stack));
    memcpy(dir_names, names, sizeof(dir_names));
    rebuild_path();
    return 1;
}
typedef struct {
    const char *label;
    uint32_t icon;
} Breadcrumb;

static Breadcrumb home_folder(const char *name) {
    if (str_eq_ci(name, "DOCS"))
        return (Breadcrumb){"documents", ICON_DOCUMENTS};
    if (str_eq_ci(name, "PICTURES"))
        return (Breadcrumb){"pictures", ICON_PICTURES};
    if (str_eq_ci(name, "DOWNLOAD"))
        return (Breadcrumb){"downloads", ICON_DOWNLOAD};
    if (str_eq_ci(name, "DESK"))
        return (Breadcrumb){"desktop", ICON_MONITOR};
    return (Breadcrumb){name, ICON_FOLDER};
}

static const char *entry_name(const fm_entry_t *entry, const char *location) {
    if (entry->is_dir && !fm_disk_idx && str_eq_ci(location, "/USR/DEFAULT"))
        return home_folder(entry->name).label;
    return entry->name;
}

static uint32_t entry_parent(int index) {
    return search_active ? matches[index]->parent_cluster : cur_cluster;
}

static void search_path(char *out, const SearchEntry *match) {
    int len = strlen(match->location);
    memcpy(out, match->location, len);
    if (len > 1)
        out[len++] = '/';
    memcpy(out + len, match->entry.name, strlen(match->entry.name) + 1);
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
        uint32_t cls = q_cls[qh];
        char dir_path[96];
        strncpy(dir_path, q_path[qh], 95);
        dir_path[95] = 0;
        qh = (qh + 1) % 64;

        message_t req;
        memset(&req, 0, sizeof(req));
        req.type = MSG_DIR_REQ;
        req.data1 = cls;
        req.data3 = (uint32_t)fm_disk_idx;
        if (qk_sys_ipc_send(storage_pid, &req) != 0)
            return;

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

                int length = strlen(dir_path);
                if (length + (length > 1) + ni >= (int)sizeof(dir_path))
                    continue;
                SearchEntry *match = &search_cache[search_cache_count++];
                match->entry = e;
                match->parent_cluster = cls;
                memcpy(match->location, dir_path, length + 1);
                int next = (qt + 1) % 64;
                if (e.is_dir && next != qh) {
                    q_cls[qt] = e.cluster;
                    search_path(q_path[qt], match);
                    qt = next;
                }
            }
            if (resp.data1 == 0)
                break;
        }
    }
}

static void do_global_search(void) {
    entry_count = 0;
    selected = hover_grid = mouse_held_idx = -1;
    grid_scroll = 0;
    if (!search_buf[0])
        return;
    for (int i = 0; i < search_cache_count && entry_count < MAX_ENTRIES; i++) {
        const SearchEntry *match = &search_cache[i];
        const char *label = entry_name(&match->entry, match->location);
        if (str_contains_ci(label, search_buf) ||
            (label != match->entry.name && str_contains_ci(match->entry.name, search_buf))) {
            matches[entry_count] = match;
            entries[entry_count++] = match->entry;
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

static int sidebar_bottom(void) {
    return gfx_w < 420 ? grid_bottom() : gfx_h;
}

static int sidebar_item_height(int index) {
    const SidebarItem *item = &sb[index];
    if (item->kind == SECTION)
        return item->section == PINNED ? 16 : 20;
    if (collapsed[item->section] || (item->kind == DISK && disk_ejected[item->disk_idx]))
        return 0;
    return SB_ITEM_H;
}

static int sidebar_content_height(void) {
    int height = 0;
    for (int i = 0; i < sb_count; ++i)
        height += sidebar_item_height(i);
    return height;
}

static int clamp_scroll(int64_t scroll, int limit) {
    if (scroll <= 0 || limit <= 0)
        return 0;
    return scroll < limit ? (int)scroll : limit;
}

static bool in_sidebar(int x, int y) {
    return x >= 0 && x < sidebar_width() && y >= HEADER_H && y < sidebar_bottom();
}

static int sidebar_item_at(int x, int y) {
    int top = HEADER_H;
    if (!in_sidebar(x, y))
        return -1;
    int limit = sidebar_content_height() - (sidebar_bottom() - top);
    int position = y - top + clamp_scroll(sidebar_scroll, limit);
    for (int i = 0; i < sb_count; ++i) {
        int height = sidebar_item_height(i);
        if (position < height)
            return i;
        position -= height;
    }
    return -1;
}

static bool can_drop_on_shortcut(int index) {
    return !fm_disk_idx && index >= 0 && index < sb_count && sb[index].kind == SHORTCUT;
}

static bool open_sidebar_item(int index) {
    if (index < 0)
        return false;
    if (sb[index].kind == SECTION) {
        SidebarSection section = sb[index].section;
        collapsed[section] = !collapsed[section];
        return true;
    }
    if (sb[index].kind == DISK) {
        path_editing = search_active = 0;
        fm_disk_idx = sb[index].disk_idx;
        dir_depth = forward_depth = 0;
        cur_cluster = 0;
        rebuild_path();
        load_dir();
        return true;
    }
    if (sb[index].path) {
        int previous_disk = fm_disk_idx;
        fm_disk_idx = 0;
        if (navigate_to_path(sb[index].path)) {
            path_editing = search_active = 0;
            load_dir();
            return true;
        }
        fm_disk_idx = previous_disk;
    }
    return false;
}

typedef struct {
    int left, top, columns, width, height, visible_rows, total_rows;
    int location_x, kind_x;
} Grid;

static Grid grid_layout(void) {
    int width = gfx_w - sidebar_width() - SCROLLBAR_W;
    int top = HEADER_H + (list_view && entry_count ? LIST_HEADER_H : 0);
    int height = grid_bottom() - top;
    int columns = list_view ? 1 : (width - 30) / GITEM_W;
    if (columns < 1)
        columns = 1;
    int kind_x = 0, location_x = 0;
    int cell_height = height < GITEM_H ? (height < 76 ? 50 : 76) : GITEM_H;
    if (list_view) {
        if (width >= (search_active ? 480 : 300))
            kind_x = width - 124;
        if (search_active && width >= 330)
            location_x = LIST_NAME_X + ((kind_x ? kind_x : width) - LIST_NAME_X) / 2;
        cell_height = search_active && !location_x ? 44 : LIST_ROW_H;
    }
    int visible_rows = height / cell_height;
    if (visible_rows < 1)
        visible_rows = 1;
    int cell_width = list_view || width < GITEM_W + 30 ? width : GITEM_W;
    int left = sidebar_width() + (cell_width < width ? 17 : 0);
    return (Grid){left, top, columns, cell_width, cell_height, visible_rows,
                  (entry_count + columns - 1) / columns, location_x, kind_x};
}

static int grid_scroll_limit(Grid grid) {
    int limit = grid.total_rows - grid.visible_rows;
    return limit > 0 ? limit : 0;
}

static int grid_entry_at(Grid grid, int x, int y) {
    x -= grid.left;
    if (grid.width <= 0 || x < 0 || x >= grid.columns * grid.width ||
        y < grid.top || y >= grid_bottom())
        return -1;
    int row = (y - grid.top) / grid.height + grid_scroll;
    int index = row * grid.columns + x / grid.width;
    return index >= 0 && index < entry_count ? index : -1;
}

static int fit_label(char label[128], const char *text, int width, FontStyle style, bool tail) {
    if (tail) {
        int full_width = get_string_width_styled(text, style);
        while (*text && full_width > width)
            full_width -= get_codepoint_width_styled((uint8_t)*text++, style);
    }
    int length = 0, drawn = 0;
    while (length < 127 && text[length]) {
        int cw = get_codepoint_width_styled((uint8_t)text[length], style);
        if (cw + drawn > width)
            break;
        label[length] = text[length];
        drawn += cw;
        ++length;
    }
    label[length] = 0;
    return drawn;
}

static int fit_text_in(gfx_context_t *ctx, int x, int y, const char *text, int width,
                       uint32_t color, bool tail) {
    char label[128];
    int drawn = fit_label(label, text, width, regular, tail);
    draw_string_styled(ctx, x, y + 11, label, color, regular);
    return drawn;
}

static int fit_text(int x, int y, const char *text, int width, uint32_t color, bool tail) {
    gfx_context_t ctx = {gfx, (uint32_t)gfx_w, (uint32_t)gfx_h, (uint32_t)gfx_w * 4};
    return fit_text_in(&ctx, x, y, text, width, color, tail);
}

static void render_sidebar_items(int font_height) {
    int top = HEADER_H;
    int height = sidebar_bottom() - top;
    if (height <= 0)
        return;

    int width = sidebar_width() - 1;
    int content_height = sidebar_content_height();
    int limit = content_height - height;
    sidebar_scroll = clamp_scroll(sidebar_scroll, limit);
    gfx_context_t ctx = {gfx + top * gfx_w, (uint32_t)width, (uint32_t)height, (uint32_t)gfx_w * 4};
    int y = -sidebar_scroll;
    for (int i = 0; i < sb_count && y < height; ++i) {
        int item_height = sidebar_item_height(i);
        if (!item_height)
            continue;
        const SidebarItem *item = &sb[i];
        if (item->kind == SECTION) {
            int center = y + item_height - 8;
            if (width >= 80)
                draw_string_styled(&ctx, 10, center + 4, item->label, 0xFF565656u, heading);
            draw_icon_sized(&ctx, gui_icons, width - 17, center - 6,
                            collapsed[item->section] ? ICON_CHEVRON_RIGHT : ICON_DOWN, C_DIM, 12);
        } else if (y + item_height > 0) {
            bool active = item->kind == DISK
                              ? item->disk_idx == fm_disk_idx && !dir_depth
                              : item->path && !fm_disk_idx && str_eq_ci(cur_path, item->path);
            uint32_t bg = i == drop_hover_sb ? 0xFF424242u : active ? CB_CONTENT : i == hover_sb ? CB_HOVER : 0;
            if (bg)
                gfx_rect_rounded_fill(&ctx, 6, y + 1, width - 10, SB_ITEM_H - 2, 2, bg);
            draw_icon_sized(&ctx, gui_icons, 20 - SB_ICON_SZ / 2, y + (SB_ITEM_H - SB_ICON_SZ) / 2,
                            item->icon_id, C_TEXT, SB_ICON_SZ);
            if (width >= 110)
                fit_text_in(&ctx, 36, y + (SB_ITEM_H - font_height) / 2, item->label,
                            width - 45, C_TEXT, false);
        }
        y += item_height;
    }
    if (limit > 0) {
        int thumb = height * height / content_height;
        if (thumb < 8)
            thumb = height < 8 ? height : 8;
        int offset = (height - thumb) * sidebar_scroll / limit;
        gfx_rect_fill(&ctx, width - 4, offset, 3, thumb, C_DIM);
    }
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
        span += char_width(picker_filename[i]);
    while (first < cursor && span >= width)
        span -= char_width(picker_filename[first++]);
    return first;
}

static int pfn_x_to_col(int mx) {
    int tx = picker_field_x() + 8;
    for (int i = picker_first_visible_col(); i < picker_fn_len; i++) {
        int cw = char_width(picker_filename[i]);
        if (mx < tx + cw / 2)
            return i;
        tx += cw;
    }
    return picker_fn_len;
}

static Breadcrumb breadcrumb_at(int depth) {
    if (!depth)
        return (Breadcrumb){disk_labels[fm_disk_idx], ICON_HARD_DRIVE};
    const char *name = dir_names[depth];
    if (!fm_disk_idx && str_eq_ci(dir_names[1], "USR")) {
        if (depth == 1)
            return (Breadcrumb){"users", ICON_USERS};
        if (depth == 2)
            return (Breadcrumb){str_eq_ci(name, "DEFAULT") ? "default" : name, ICON_USER};
        if (depth == 3)
            return home_folder(name);
    }
    return (Breadcrumb){name, ICON_FOLDER};
}

typedef struct {
    WindowHeader widgets;
    int path_left;
    int search_left;
    bool navigation;
    bool views;
} FilesHeader;

static FilesHeader files_header(int width) {
    int search_left = width - SEARCH_WIDTH;
    int view_space = 2 * VIEW_WIDTH + NAV_PADDING;
    const int path_start = SIDEBAR_MAX_WIDTH + NAV_PADDING - 1;
    const int min_path = 100, drag_space = 2 * WINDOW_BUTTON_SIZE;
    bool views = search_left - view_space - drag_space >= WINDOW_CONTROLS_WIDTH + min_path;
    int actions = SEARCH_WIDTH + (views ? view_space : 1);
    int left_end = width - actions - drag_space;
    if (left_end > width * 2 / 3)
        left_end = width * 2 / 3;
    if (left_end < WINDOW_CONTROLS_WIDTH + min_path)
        left_end = WINDOW_CONTROLS_WIDTH + min_path;
    WindowHeader widgets = window_header_reserve(width, left_end - WINDOW_CONTROLS_WIDTH, actions);
    bool navigation = widgets.left_end >= path_start + min_path;
    int path_left = navigation ? path_start : WINDOW_CONTROLS_WIDTH + NAV_PADDING / 2;
    return (FilesHeader){widgets, path_left, search_left, navigation, views};
}

static void header_icon(gfx_context_t *ctx, int center, uint32_t icon, uint32_t color) {
    int size = window_header_icon_size(icon);
    draw_icon_sized(ctx, gui_icons, center - size / 2, (HEADER_H + 1 - size) / 2,
                    icon, color, size);
}

static int breadcrumbs(FilesHeader header, gfx_context_t *ctx, int pointer_x) {
    const int gap = NAV_WIDTH;
    int x = header.path_left + (header.navigation ? 6 : 0);
    int right = header.widgets.left_end;
    int icon_width = header.navigation ? NAV_WIDTH : 18;
    Breadcrumb items[MAX_DEPTH];
    int first = dir_depth;
    int used = 0;
    int root = dir_depth ? 1 : 0;
    for (int depth = dir_depth; depth >= root; --depth) {
        items[depth] = breadcrumb_at(depth);
        if (depth == dir_depth && right - x < icon_width + str_w(items[depth].label))
            icon_width = 0;
        int span = icon_width + str_w(items[depth].label);
        if (depth < dir_depth && used + gap + span > right - x)
            break;
        first = depth;
        used += span + (depth < dir_depth ? gap : 0);
    }

    for (int depth = first; depth <= dir_depth; ++depth) {
        Breadcrumb item = items[depth];
        int span = icon_width + str_w(item.label);
        if (pointer_x >= x && pointer_x < x + span)
            return depth;
        if (ctx) {
            if (icon_width)
                header_icon(ctx, x + 8, item.icon, WINDOW_HEADER_ICON_COLOR);
            fit_text_in(ctx, x + icon_width, 14, item.label, right - x - icon_width, C_TEXT, true);
            if (depth < dir_depth)
                header_icon(ctx, x + span + gap / 2, ICON_CHEVRON_RIGHT, C_DIM);
        }
        x += span + gap;
    }
    return -1;
}

static void edit_path(void) {
    picker_fn_editing = 0;
    path_editing = 1;
    edit_len = strlen(cur_path);
    memcpy(edit_buf, cur_path, edit_len + 1);
}

static void render_search_field(gfx_context_t *ctx, int left, int width) {
    gfx_rect_rounded_fill(ctx, left, 7, width, 28, 5, CB_SEL);
    int x = left + 8;
    if (width >= 29 + str_w("Search") + 6) {
        header_icon(ctx, left + 15, ICON_SEARCH, C_DIM);
        x = left + 29;
    }
    int right = left + width - 6;
    if (!search_len) {
        char prompt[32] = "Search";
        if (width >= 180) {
            strcat(prompt, " ");
            strcat(prompt, disk_labels[fm_disk_idx]);
        }
        fit_text_in(ctx, x, 14, prompt, right - x, C_DIM, false);
    } else {
        if (width >= 220) {
            char count[24];
            int_to_str(entry_count, count, 0);
            strcat(count, entry_count == 1 ? " result" : " results");
            right -= get_string_width_styled(count, caption);
            draw_string_styled(ctx, right, 25, count, C_DIM, caption);
            right -= 12;
        }
        x += fit_text_in(ctx, x, 14, search_buf, right - x - 2, C_TEXT, true);
    }
    gfx_rect_fill(ctx, x - (search_len ? 0 : 2), 14, 1, 14, C_ACCENT);
}

static void render_header(FilesHeader header) {
    gfx_context_t ctx = {gfx, gfx_w, HEADER_H, gfx_w * 4};
    fill(0, 0, gfx_w, HEADER_H, CB_HEADER);
    fill(WINDOW_CONTROLS_WIDTH, 12, 1, 19, C_SEP);
    int left = header.path_left;
    if (header.navigation) {
        fill(left - NAV_PADDING, 12, 1, 19, C_SEP);
        const uint32_t navigation[] = {ICON_CHEVRON_LEFT, ICON_CHEVRON_RIGHT, ICON_REFRESH};
        for (int i = 0; i < 3; ++i)
            header_icon(&ctx, NAV_LEFT + i * NAV_WIDTH + NAV_WIDTH / 2, navigation[i],
                        WINDOW_HEADER_ICON_COLOR);
    }

    int path_width = header.widgets.left_end - left;
    if (search_active) {
        render_search_field(&ctx, left, path_width);
    } else if (path_editing) {
        fill_round(left, 8, path_width, 26, CB_SEL);
        int width = fit_text(left + 6, 14, edit_buf, path_width - 12, C_TEXT, true);
        fill(left + 7 + width, 14, 1, 14, C_TEXT);
    } else {
        breadcrumbs(header, &ctx, -1);
    }
    int actions = header.widgets.right_start;
    if (header.views) {
        fill_round(actions + (list_view ? VIEW_WIDTH : 0), 9, 24, 24, CB_CONTENT);
        header_icon(&ctx, actions + 12, ICON_GRID, WINDOW_HEADER_ICON_COLOR);
        header_icon(&ctx, actions + VIEW_WIDTH + 12, ICON_LIST, WINDOW_HEADER_ICON_COLOR);
    }
    fill(header.search_left - 1, 12, 1, 19, C_SEP);
    header_icon(&ctx, header.search_left + SEARCH_WIDTH / 2,
                search_active ? ICON_CLOSE : ICON_SEARCH, WINDOW_HEADER_ICON_COLOR);
}

typedef struct {
    const char *kind;
    uint32_t icon;
} EntryStyle;

static EntryStyle entry_style(const fm_entry_t *entry) {
    const char *name = entry->name;
    if (entry->is_dir)
        return (EntryStyle){"Folder", ICON_FOLDER};
    if (str_ends_ext(name, "ELF"))
        return (EntryStyle){"Application", ICON_TERMINAL};
    if (str_ends_ext(name, "BIN"))
        return (EntryStyle){"Binary", ICON_BINARY};
    if (str_ends_ext(name, "BMP") || str_ends_ext(name, "PNG") || str_ends_ext(name, "JPG"))
        return (EntryStyle){"Image", ICON_IMAGE};
    if (str_ends_ext(name, "TTF"))
        return (EntryStyle){"Font", ICON_FILE_TEXT};
    if (str_ends_ext(name, "TXT"))
        return (EntryStyle){"Text file", ICON_FILE_TEXT};
    return (EntryStyle){"File", ICON_FILE_TEXT};
}

static void render_list_header(Grid grid) {
    gfx_context_t ctx = {gfx, gfx_w, grid.top, gfx_w * 4};
    int baseline = HEADER_H + LIST_HEADER_H / 2 + 4;
    draw_string_styled(&ctx, grid.left + LIST_NAME_X, baseline, "Name", C_DIM, heading);
    if (grid.location_x)
        draw_string_styled(&ctx, grid.left + grid.location_x, baseline, "Location", C_DIM, heading);
    if (grid.kind_x)
        draw_string_styled(&ctx, grid.left + grid.kind_x, baseline, "Kind", C_DIM, heading);
    fill(grid.left + 12, grid.top - 2, grid.width - 16, 1, C_SEP);
}

static void render_list_row(gfx_context_t *ctx, Grid grid, int index, int y, EntryStyle style,
                            const char *name, const char *location, uint32_t bg) {
    int left = grid.left;
    int center = y + grid.height / 2;
    if (!bg && index % 2)
        bg = 0xFF232323u;
    if (bg)
        gfx_rect_rounded_fill(ctx, left + 8, y + 1, grid.width - 8, grid.height - 2, 4, bg);
    draw_icon_sized(ctx, gui_icons, left + 18, center - 11, style.icon, C_TEXT, 22);
    int end = grid.kind_x ? grid.kind_x : grid.width;
    if (grid.kind_x)
        fit_text_in(ctx, left + grid.kind_x, center - 7, style.kind, grid.width - grid.kind_x - 12,
                    C_DIM, false);
    if (grid.location_x) {
        fit_text_in(ctx, left + grid.location_x, center - 7, location, end - grid.location_x - 12,
                    C_DIM, true);
        end = grid.location_x;
    } else if (location) {
        fit_text_in(ctx, left + LIST_NAME_X, center + 1, location, end - LIST_NAME_X - 12, C_DIM, true);
        center -= 8;
    }
    fit_text_in(ctx, left + LIST_NAME_X, center - 7, name, end - LIST_NAME_X - 12, C_TEXT, false);
}

static void render_caption(gfx_context_t *ctx, int x, int baseline, int width,
                           const char *text, uint32_t color, uint32_t bg, bool tail) {
    char label[128];
    int drawn = fit_label(label, text, width - 8, caption, tail);
    int left = x + (width - drawn) / 2;
    if (bg)
        gfx_rect_fill(ctx, left - 1, baseline - 10, drawn + 2, 13, bg);
    draw_string_styled(ctx, left, baseline, label, color, caption);
}

static void render_entry(gfx_context_t *ctx, Grid grid, int index, int x, int y) {
    fm_entry_t *entry = &entries[index];
    EntryStyle style = entry_style(entry);
    const char *parent = search_active ? matches[index]->location : 0;
    const char *name = entry_name(entry, parent ? parent : cur_path);
    uint32_t bg = selected == index ? C_SEP : hover_grid == index ? CB_HOVER : 0;
    if (list_view) {
        render_list_row(ctx, grid, index, y, style, name, parent, bg);
        return;
    }
    int size = grid.height == GITEM_H ? GICON_SZ : grid.height == 76 ? 36 : 22;
    int top = grid.height == GITEM_H ? 30 : 6;
    if (search_active && grid.height == GITEM_H)
        top = 14;
    draw_icon_sized(ctx, gui_icons, x + (grid.width - size) / 2, y + top, style.icon, C_TEXT, size);
    int baseline = y + top + size + 9;
    render_caption(ctx, x, baseline, grid.width, name, C_TEXT, bg, false);
    if (search_active && grid.height >= 76)
        render_caption(ctx, x, baseline + 14, grid.width, parent, C_DIM, 0, true);
}

static void render(void) {
    if (!gfx)
        return;
    fill(0, 0, gfx_w, gfx_h, CB_CONTENT);
    int fh = regular.size;
    if (!regular.face || fh <= 0) {
        window_present_with_header(comp_pid, window_header_reserve(gfx_w, 0, 0));
        return;
    }
    int content_x = sidebar_width();
    int content_w = gfx_w - content_x;
    Grid grid = grid_layout();
    int content_h = grid_bottom() - grid.top;
    FilesHeader header = files_header(gfx_w);
    render_header(header);
    fill(0, HEADER_H, content_x, gfx_h - HEADER_H, CB_SIDEBAR);
    fill(content_x, HEADER_H, CONTENT_RADIUS, CONTENT_RADIUS, CB_SIDEBAR);
    gfx_context_t grid_ctx = {gfx, gfx_w, grid_bottom(), gfx_w * 4};
    gfx_rect_rounded_fill(&grid_ctx, content_x, HEADER_H, 2 * CONTENT_RADIUS, 2 * CONTENT_RADIUS,
                          CONTENT_RADIUS, CB_CONTENT);
    render_sidebar_items(fh);
    if (grid.top > HEADER_H)
        render_list_header(grid);
    int dc = entry_count;
    if (dc == 0) {
        const char *msg = "Empty directory";
        if (search_active)
            msg = search_len ? "No matches" : "Search this drive";
        int center = grid.top + content_h / 2;
        if (search_active && content_h >= 96) {
            gfx_context_t ctx = {gfx, gfx_w, grid_bottom(), gfx_w * 4};
            draw_icon_sized(&ctx, gui_icons, content_x + (content_w - 32) / 2, center - 29,
                            ICON_SEARCH, 0xFF656565u, 32);
            center += 19;
        }
        int tw = str_w(msg);
        int offset = tw < content_w ? (content_w - tw) / 2 : 4;
        fit_text(content_x + offset, center - fh / 2, msg, content_w - offset - 4, C_DIM, false);
    }
    int rows_total = grid.total_rows;
    int rows_vis = grid.visible_rows;
    int max_scroll = grid_scroll_limit(grid);
    if (grid_scroll > max_scroll)
        grid_scroll = max_scroll;
    if (grid_scroll < 0)
        grid_scroll = 0;
    for (int row = 0; row <= rows_vis && row + grid_scroll < rows_total; ++row) {
        for (int col = 0; col < grid.columns; ++col) {
            int index = (row + grid_scroll) * grid.columns + col;
            if (index >= dc)
                break;
            render_entry(&grid_ctx, grid, index, grid.left + col * grid.width,
                         grid.top + row * grid.height);
        }
    }
    if (rows_total > rows_vis) {
        int sy = grid.top;
        int sh = content_h;
        int th = sh * rows_vis / rows_total;
        if (th < 16)
            th = 16;
        int offset = (sh - th) * grid_scroll / max_scroll;
        fill(gfx_w - 5, sy + offset, 3, th, C_DIM);
    }

    if (picker_mode) {
        int bar_y = gfx_h - PICKER_BAR_H;
        int bar_x = gfx_w < 420 ? 0 : sidebar_width();
        fill(bar_x, bar_y, gfx_w - bar_x, PICKER_BAR_H, CB_HEADER);
        fill(bar_x, bar_y, gfx_w - bar_x, 1, C_SEP);

        int cancel_x = picker_cancel_x();
        int action_x = picker_action_x();
        int button_w = picker_button_width();
        bool saving = picker_mode == 2 && !search_active;
        const char *action_label = saving ? "Save" : "Open";

        fill_round(cancel_x, bar_y + 6, button_w, 24, CB_SEL);
        int cw = str_w("Cancel");
        dstr(cancel_x + (button_w - cw) / 2, bar_y + 10, "Cancel", C_TEXT);

        fill_round(action_x, bar_y + 6, button_w, 24, C_ACCENT);
        int aw = str_w(action_label);
        dstr(action_x + (button_w - aw) / 2, bar_y + 10, action_label, 0xFF1A1A1Au);

        if (saving) {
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
                    int cw = char_width(picker_filename[ci]);
                    if (tx + cw >= field_x + field_w - 4)
                        break;
                    if (ps0 >= 0 && ci >= ps0 && ci < ps1)
                        fill(tx, bar_y + 8, cw, 20, 0xFF264F78u);
                    tx = draw_codepoint_styled(&ctx2, tx, bar_y + 22, (uint8_t)picker_filename[ci],
                                               C_TEXT, regular);
                }
                if (picker_fn_editing && ps0 < 0) {
                    int cx2 = field_x + 8;
                    for (int ci = first; ci < pfn_cursor && ci < picker_fn_len; ci++)
                        cx2 += char_width(picker_filename[ci]);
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
        int gy = drag_cur_y - gh / 2;
        if (gx < 0) gx = 0;
        if (gy < 0) gy = 0;
        if (gx + gw > gfx_w) gx = gfx_w - gw;
        if (gy + gh > gfx_h) gy = gfx_h - gh;
        fill_alpha(gx, gy, gw, gh, 0xCC2E2E2Eu);
        draw_icon_sized(&grid_ctx, gui_icons, gx + (gw - GICON_SZ) / 2, gy + 8,
                        entry_style(de).icon, C_TEXT, GICON_SZ);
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

    window_present_with_header(comp_pid, header.widgets);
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

    if (picker_mode == 1 && !e->is_dir) {
        char fp[128];
        if (search_active)
            search_path(fp, matches[idx]);
        else
            picker_build_path(fp, sizeof(fp), e->name);
        picker_send_result(fp);
        return;
    }
    if (picker_mode == 2 && !e->is_dir) {
        if (search_active && !navigate_to_path(matches[idx]->location))
            return;
        strncpy(picker_filename, e->name, 63);
        picker_filename[63] = 0;
        picker_fn_len = strlen(picker_filename);
        pfn_cursor = picker_fn_len;
        pfn_sel_start = pfn_sel_end = -1;
        picker_fn_editing = 1;
        if (search_active)
            load_dir();
        else
            selected = idx;
        render();
        return;
    }

    if (search_active) {
        char fp[96];
        search_path(fp, matches[idx]);
        if (e->is_dir) {
            if (navigate_to_path(fp)) {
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
            forward_depth = dir_depth;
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

    regular.face = font_face_load("/SYS/DAT/PLEX.TTF");
    heading.face = font_face_load("/SYS/DAT/PLEXMED.TTF");
    caption.face = regular.face;
    icon_font_load_from_disk(ICON_FONT_PATH);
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
    uint32_t flags = WIN_CLIENT_HEADER | (picker_mode ? 0 : WIN_PLACE_LEFT);
    win_id = qk_win_create_with_flags(comp_pid, WIN_W, WIN_H, win_title, flags);
    if (win_id < 0) return 1;
    gfx = (uint32_t *)qk_win_map_buffer(comp_pid, win_id, &gfx_w, &gfx_h);
    if (!gfx) return 1;
    qk_set_proc_name(-1, "filemgr");
    dir_depth = forward_depth = 0;
    dir_stack[0] = 0;
    cur_cluster = 0;
    rebuild_path();
    if (initial_nav_path[0])
        navigate_to_path(initial_nav_path);
    else if (!picker_mode && !navigate_to_path(DOCUMENTS_PATH))
        navigate_to_path("/USR/DEFAULT");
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
            if (msg.sender_pid == comp_pid && msg.type == MSG_WIN_CLOSE) {
                if (picker_mode)
                    picker_send_cancel();
                return 0;
            }
            if (msg.sender_pid == storage_pid && msg.type == MSG_DISK_CHANGED) {
                int di = (int)msg.data1;
                int mounted = (int)msg.data2;
                if (di >= 0 && di < SB_MAX_DISKS) {
                    disk_ejected[di] = mounted ? 0 : 1;
                    if (!mounted && fm_disk_idx == di) {
                        fm_disk_idx = 0;
                        dir_depth = forward_depth = 0;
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
                    int my = ev->y;
                    if (my < HEADER_H)
                        continue;
                    if (in_sidebar(ev->x, my)) {
                        int limit = sidebar_content_height() - (sidebar_bottom() - HEADER_H);
                        sidebar_scroll = clamp_scroll(sidebar_scroll - (int64_t)ev->scroll * SB_ITEM_H,
                                                      limit);
                        hover_sb = sidebar_item_at(ev->x, my);
                        if (drag_active)
                            drop_hover_sb = can_drop_on_shortcut(hover_sb) ? hover_sb : -1;
                    } else {
                        Grid grid = grid_layout();
                        grid_scroll = clamp_scroll(grid_scroll - (int64_t)ev->scroll,
                                                   grid_scroll_limit(grid));
                        hover_grid = grid_entry_at(grid, ev->x, my);
                    }
                    needs_render = 1;
                } else if (ev->type == EVENT_MOUSE_MOVE) {
                    int mx = ev->x;
                    int my = ev->y;
                    int new_hsb = sidebar_item_at(mx, my);
                    int new_hg = grid_entry_at(grid_layout(), mx, my);
                    if (pfn_mouse_sel && picker_fn_editing) {
                        int col = pfn_x_to_col(mx);
                        pfn_sel_end = col;
                        pfn_cursor = col;
                        needs_render = 1;
                    }
                    if (mouse_held && mouse_held_idx >= 0 && mouse_held_idx < entry_count) {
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
                                    uint32_t c = entry_parent(mouse_held_idx);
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
                            drop_hover_sb = can_drop_on_shortcut(new_hsb) ? new_hsb : -1;
                            needs_render = 1;
                        }
                    }
                    if (new_hsb != hover_sb || new_hg != hover_grid)
                        needs_render = 1;
                    hover_sb = new_hsb;
                    hover_grid = new_hg;
                } else if (ev->type == EVENT_MOUSE_DOWN && ev->button == MOUSE_BTN_LEFT) {
                    int cx = ev->x;
                    int cy = ev->y;
                    FilesHeader header = files_header(gfx_w);
                    if (path_editing && cy >= HEADER_H) {
                        path_editing = 0;
                        needs_render = 1;
                    }
                    if (cy >= 0 && cy < HEADER_H && header.navigation &&
                        cx >= NAV_LEFT && cx < NAV_LEFT + 3 * NAV_WIDTH) {
                        int action = (cx - NAV_LEFT) / NAV_WIDTH;
                        if (action == 0 && dir_depth > 0)
                            dir_depth--;
                        else if (action == 1 && dir_depth < forward_depth)
                            dir_depth++;
                        else if (action != 2)
                            continue;
                        path_editing = 0;
                        search_active = 0;
                        cur_cluster = dir_stack[dir_depth];
                        rebuild_path();
                        load_dir();
                        needs_render = 1;
                    } else if (cy >= 0 && cy < HEADER_H && header.views &&
                               cx >= header.widgets.right_start && cx < header.search_left - 1) {
                        int first = grid_scroll * grid_layout().columns;
                        list_view = cx >= header.widgets.right_start + VIEW_WIDTH;
                        grid_scroll = first / grid_layout().columns;
                        hover_grid = -1;
                        needs_render = 1;
                    } else if (cy >= 5 && cy < HEADER_H - 5 && cx >= header.path_left &&
                               cx < header.widgets.left_end) {
                        if (search_active)
                            continue;
                        int depth = breadcrumbs(header, 0, cx);
                        if (!path_editing && depth >= 0 && depth < dir_depth) {
                            search_active = 0;
                            dir_depth = depth;
                            cur_cluster = dir_stack[depth];
                            rebuild_path();
                            load_dir();
                            needs_render = 1;
                        } else if (!path_editing) {
                            edit_path();
                            needs_render = 1;
                        }
                    } else if (cx >= header.search_left && cx < gfx_w &&
                               cy >= 0 && cy < HEADER_H) {
                        path_editing = 0;
                        picker_fn_editing = 0;
                        if (search_active) {
                            load_dir();
                        } else {
                            search_active = true;
                            build_search_cache();
                            do_global_search();
                        }
                        needs_render = 1;
                    } else if (in_sidebar(cx, cy)) {
                        needs_render |= open_sidebar_item(sidebar_item_at(cx, cy));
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
                            if (search_active || picker_mode == 1) {
                                launch_entry(selected);
                            } else if (picker_mode == 2 && picker_filename[0]) {
                                char fp[128];
                                picker_build_path(fp, sizeof(fp), picker_filename);
                                picker_send_result(fp);
                            }
                        } else if (picker_mode == 2 && !search_active && cx >= picker_field_x() &&
                                   cx < cancel_x - 10) {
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
                    if (drag_active && mouse_held_idx >= 0 && mouse_held_idx < entry_count &&
                        can_drop_on_shortcut(drop_hover_sb) && !entries[mouse_held_idx].is_dir) {
                        message_t mv;
                        memset(&mv, 0, sizeof(mv));
                        mv.type = MSG_FILE_MOVE;
                        mv.data1 = (uint32_t)fm_disk_idx;
                        mv.data2 = entry_parent(mouse_held_idx);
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
                if (((Event *)msg.payload)->type == EVENT_KEY_PRESS) {
                    if (picker_fn_editing) {
                        if (sc == KEY_ESC) {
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
                                search_active = 0;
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
