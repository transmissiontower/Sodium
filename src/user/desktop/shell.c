#include "user/clients/storage_client.h"
#include "user/libc/libapi.h"
#include "user/libui/font_atlas.h"
#include "user/libui/gfx.h"
#include "stdlib.h"
#include "string.h"

#define _STDDEF_H
#define _STDDEF_H_
#define _ANSI_STDDEF_H
#define _GCC_WRAP_STDINT_H
#define _STDINT_H
#define _SYS_STDINT_H_
#define STBI_MALLOC(size) malloc((uint32_t)(size))
#define STBI_FREE(pointer) free(pointer)
#define STBI_REALLOC_SIZED(pointer, old, size) realloc(pointer, (uint32_t)(size))
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 4096
#define STBI_ASSERT(condition) ((void)0)
#define STB_IMAGE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "third_party/stb/stb_image.h"
#pragma GCC diagnostic pop

#define DESKTOP_COLOR 0xFF101010u
#define TEXT_COLOR 0xFFECECECu
#define MARKER_COLOR 0xFFD4D4D4u
#define PANEL_FONT_SIZE 18
#define PANEL_BASELINE (DESKTOP_PANEL_HEIGHT / 2 + 5)
#define PANEL_GAP 15
#define PANEL_DIVIDER_WIDTH 1
#define PANEL_DIVIDER_HEIGHT 16
#define PANEL_DIVIDER_TOP ((DESKTOP_PANEL_HEIGHT - PANEL_DIVIDER_HEIGHT) / 2)
#define PANEL_TOP ((DESKTOP_PANEL_HEIGHT - 22) / 2)
#define PANEL_BOTTOM (DESKTOP_PANEL_HEIGHT - PANEL_TOP)
#define PANEL_REFRESH_MS 500

static const FontStyle title_font = {.size = PANEL_FONT_SIZE};
static FontStyle status_font = {.size = PANEL_FONT_SIZE};
static FontStyle focused_font = {.size = PANEL_FONT_SIZE};

typedef struct {
    const char *label;
    const char *path;
    int pending_pid;
    int owners[DESKTOP_WINDOW_LIMIT];
    const void *image;
    uint32_t size;
} Launcher;

static Launcher launchers[] = {
    {.label = "Files", .path = "/BIN/FILEMGR.ELF", .pending_pid = -1},
    {.label = "Paint", .path = "/BIN/PAINT.ELF", .pending_pid = -1},
};

#define LAUNCHER_COUNT (sizeof(launchers) / sizeof(launchers[0]))

typedef enum { HIT_WORKSPACE, HIT_WINDOW, HIT_LAUNCHER } PanelAction;
typedef struct {
    int start, end;
    PanelAction action;
    uint32_t index, owner_pid;
} PanelHit;

typedef struct {
    char cpu[24];
    char memory[24];
    char clock[24];
} PanelStatus;

static desktop_window_info_t windows[DESKTOP_WINDOW_LIMIT];
static uint32_t active_workspace, focused_id, window_count;
static PanelHit panel_hits[DESKTOP_WORKSPACES + DESKTOP_WINDOW_LIMIT + LAUNCHER_COUNT];
static uint32_t hit_count, panel_generation;
_Static_assert(sizeof(panel_hits) / sizeof(panel_hits[0]) <= DESKTOP_PANEL_HIT_LIMIT,
               "panel hit regions exceed the message limit");

static bool launcher_owns(const Launcher *launcher, uint32_t pid) {
    for (uint32_t i = 0; i < DESKTOP_WINDOW_LIMIT; ++i)
        if ((uint32_t)launcher->owners[i] == pid)
            return true;
    return false;
}

typedef struct {
    uint32_t offset[4];
    float fraction;
} WallpaperSample;

static WallpaperSample wallpaper_sample(uint32_t pixel, uint32_t destination, uint32_t source,
                                        uint32_t stride) {
    double position = (pixel + 0.5) * source / destination - 0.5;
    if (position < 0)
        position = 0;
    if (position > source - 1)
        position = source - 1;
    uint32_t start = (uint32_t)position;
    uint32_t end = start + 1 < source ? start + 1 : start;
    uint32_t previous = start ? start - 1 : start;
    uint32_t next = end + 1 < source ? end + 1 : end;
    return (WallpaperSample){{previous * stride, start * stride, end * stride, next * stride},
                             position - start};
}

static float cubic_sample(float a, float b, float c, float d, float t) {
    float slope = c - a;
    float quadratic = 2 * a - 5 * b + 4 * c - d;
    float cubic = 3 * (b - c) + d - a;
    float value = b + 0.5f * t * (slope + t * (quadratic + t * cubic));
    float low = b < c ? b : c;
    float high = b > c ? b : c;
    if (value < low)
        return low;
    return value > high ? high : value;
}

static void draw_wallpaper(gfx_context_t *root, int storage) {
    uint32_t size;
    const void *mapped = storage_map_file_pages(storage, "/SYS/DAT/BG.PNG", &size);
    if (!mapped)
        return;
    stbi_uc *file = malloc(size);
    if (!file)
        return;
    memcpy(file, mapped, size);
    int width, height;
    if (!stbi_info_from_memory(file, (int)size, &width, &height, 0) ||
        width <= 0 || height <= 0 || width > 4096 || height > 4096 ||
        (uint64_t)width * height > 8u * 1024 * 1024)
        return;
    stbi_uc *image = stbi_load_from_memory(file, (int)size, &width, &height, 0, 4);
    if (!image)
        return;

    uint32_t crop_width = (uint32_t)width;
    uint32_t crop_height = (uint32_t)height;
    if ((uint64_t)crop_width * root->height > (uint64_t)crop_height * root->width)
        crop_width = (uint64_t)crop_height * root->width / root->height;
    else
        crop_height = (uint64_t)crop_width * root->height / root->width;
    if (!crop_width)
        crop_width = 1;
    if (!crop_height)
        crop_height = 1;

    uint32_t left = (width - crop_width) / 2;
    uint32_t top = (height - crop_height) / 2;
    const stbi_uc *crop = image + (top * (uint32_t)width + left) * 4;
    for (uint32_t y = 0; y < root->height; ++y) {
        WallpaperSample sy = wallpaper_sample(y, root->height, crop_height, width * 4);
        for (uint32_t x = 0; x < root->width; ++x) {
            WallpaperSample sx = wallpaper_sample(x, root->width, crop_width, 4);
            uint32_t pixel = 0xFF000000u;
            for (uint32_t c = 0; c < 3; ++c) {
                float rows[4];
                for (int i = 0; i < 4; ++i) {
                    const stbi_uc *row = crop + sy.offset[i] + c;
                    rows[i] = cubic_sample(row[sx.offset[0]], row[sx.offset[1]],
                                           row[sx.offset[2]], row[sx.offset[3]], sx.fraction);
                }
                float value = cubic_sample(rows[0], rows[1], rows[2], rows[3], sy.fraction);
                pixel |= (uint32_t)(value + 0.5f) << (16 - 8 * c);
            }
            root->buffer[y * root->width + x] = pixel;
        }
    }
    stbi_image_free(image);
}

static bool read_windows(int display) {
    message_t request = {.type = MSG_DESKTOP_GET_STATE};
    message_t reply = {.type = MSG_DESKTOP_STATE};
    if (qk_ipc_send_recv_type(display, &request, &reply) != 0 || reply.type != MSG_DESKTOP_STATE ||
        reply.data1 >= DESKTOP_WORKSPACES || reply.data3 > DESKTOP_WINDOW_LIMIT)
        return false;
    bool changed = active_workspace != reply.data1 || focused_id != reply.data2 ||
                   window_count != reply.data3 ||
                   memcmp(windows, reply.payload, reply.data3 * sizeof(windows[0])) != 0;
    active_workspace = reply.data1;
    focused_id = reply.data2;
    window_count = reply.data3;
    memcpy(windows, reply.payload, window_count * sizeof(windows[0]));
    for (uint32_t i = 0; i < window_count; ++i) {
        windows[i].title[sizeof(windows[i].title) - 1] = 0;
        for (uint32_t j = 0; j < LAUNCHER_COUNT; ++j) {
            if (launchers[j].pending_pid != (int)windows[i].owner_pid)
                continue;
            launchers[j].pending_pid = -1;
            if (windows[i].workspace == active_workspace && windows[i].id != focused_id) {
                request.type = MSG_DESKTOP_FOCUS_WINDOW;
                request.data1 = windows[i].id;
                request.data2 = windows[i].owner_pid;
                reply.type = MSG_OK;
                if (qk_ipc_send_recv_type(display, &request, &reply) == 0 && reply.type == MSG_OK)
                    focused_id = windows[i].id;
            }
        }
    }
    return changed;
}

static const char *weekday_name(qk_time_t date) {
    static const char *const names[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const int offsets[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    uint32_t year = date.year - (date.month < 3);
    uint32_t days = year + year / 4 - year / 100 + year / 400 + offsets[date.month - 1] + date.day;
    return names[days % 7];
}

static void read_status(PanelStatus *status) {
    static const char *const months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    uint32_t memory, total, cpu;
    char number[16];
    *status = (PanelStatus){0};
    if (qk_get_stats(&memory, &total, &cpu) == 0) {
        strcat(status->cpu, "CPU ");
        int_to_str((int)cpu, number, 10);
        strcat(status->cpu, number);
        strcat(status->cpu, "%");
        strcat(status->memory, "MEM ");
        uint32_t mib = memory / (1024 * 1024);
        if (mib < 1024) {
            int_to_str(mib, number, 10);
            strcat(status->memory, number);
            strcat(status->memory, "M");
        } else {
            uint32_t tenths = (mib * 10 + 512) / 1024;
            int_to_str(tenths / 10, number, 10);
            strcat(status->memory, number);
            char suffix[] = {'.', '0' + tenths % 10, 'G', 0};
            strcat(status->memory, suffix);
        }
    }
    qk_time_t now;
    if (qk_get_time(&now) == 0 && now.month >= 1 && now.month <= 12) {
        strcat(status->clock, weekday_name(now));
        strcat(status->clock, " ");
        strcat(status->clock, months[now.month - 1]);
        strcat(status->clock, " ");
        int_to_str(now.day, number, 10);
        strcat(status->clock, number);
        strcat(status->clock, " ");
        time_to_str(now.hour, number);
        strcat(status->clock, number);
        strcat(status->clock, ":");
        time_to_str(now.minute, number);
        strcat(status->clock, number);
    }
}

static void draw_panel_divider(gfx_context_t *root, int x) {
    gfx_rect_fill(root, x, PANEL_DIVIDER_TOP, PANEL_DIVIDER_WIDTH, PANEL_DIVIDER_HEIGHT, MARKER_COLOR);
}

static int draw_panel_status(gfx_context_t *root, const PanelStatus *status, int min_left) {
    const char *language = "EN";
    int divider = 2 * PANEL_GAP + PANEL_DIVIDER_WIDTH;
    int right = (int)root->width - PANEL_GAP;
    int clock_width = get_string_width_styled(status->clock, status_font);
    if (clock_width) {
        if (right - clock_width < min_left)
            return root->width;
        right -= clock_width;
        draw_string_styled(root, right, PANEL_BASELINE, status->clock, TEXT_COLOR, status_font);
    }

    int language_width = get_string_width_styled(language, status_font);
    int language_x = right - language_width - (clock_width ? divider : 0);
    if (!language_width || language_x < min_left)
        return right;
    if (clock_width)
        draw_panel_divider(root, language_x + language_width + PANEL_GAP);
    draw_string_styled(root, language_x, PANEL_BASELINE, language, TEXT_COLOR, status_font);

    int cpu_width = get_string_width_styled(status->cpu, status_font);
    int memory_width = get_string_width_styled(status->memory, status_font);
    int memory_x = language_x - divider - memory_width;
    int cpu_x = memory_x - PANEL_GAP - cpu_width;
    int marker_x = cpu_x - 16;
    if (!cpu_width || marker_x < min_left)
        return language_x;
    draw_panel_divider(root, memory_x + memory_width + PANEL_GAP);
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            if (row != 1 || col != 1)
                gfx_rect_fill(root, marker_x + col * 4, PANEL_TOP + 5 + row * 4, 2, 2, MARKER_COLOR);
        }
    }
    draw_string_styled(root, cpu_x, PANEL_BASELINE, status->cpu, TEXT_COLOR, status_font);
    draw_string_styled(root, memory_x, PANEL_BASELINE, status->memory, TEXT_COLOR, status_font);
    return marker_x;
}

static int panel_title(gfx_context_t *root, int x, int limit, const char *label, bool selected,
                       PanelAction action, uint32_t index, uint32_t owner_pid) {
    char text[sizeof(windows[0].title) + 2];
    int budget = limit - x;
    FontStyle font = selected ? focused_font : title_font;
    int max_width = 16 * get_codepoint_width_styled('0', font);
    if (budget > max_width)
        budget = max_width;
    int width = selected ? get_string_width_styled("[]", font) : 0;
    unsigned length = 0;
    if (selected)
        text[length++] = '[';
    unsigned start = length;
    while ((uint8_t)*label >= ' ') {
        uint32_t codepoint;
        int bytes = utf8_decode((const uint8_t *)label, &codepoint);
        int next = get_codepoint_width_styled(codepoint, font);
        if (width + next > budget || length + bytes > sizeof(text) - 2)
            break;
        width += next;
        memcpy(text + length, label, bytes);
        length += bytes;
        label += bytes;
    }
    if (length == start || width <= 0)
        return x;
    if (selected)
        text[length++] = ']';
    text[length] = 0;
    draw_string_styled(root, x, PANEL_BASELINE, text, TEXT_COLOR, font);
    int underline = selected ? 36 : 14;
    if (underline > width)
        underline = width;
    gfx_rect_fill(root, x + (width - underline) / 2, PANEL_BOTTOM - 1, underline, 1, MARKER_COLOR);
    panel_hits[hit_count++] = (PanelHit){x, x + width, action, index, owner_pid};
    return x + width + PANEL_GAP;
}

static void draw_panel(gfx_context_t *root, const PanelStatus *status) {
    memset(root->buffer, 0, root->pitch * root->height);
    hit_count = 0;

    static const int marker_size[DESKTOP_WORKSPACES] = {14, 12, 10, 8};
    const int tab_width = marker_size[0];
    int x = PANEL_GAP;
    for (uint32_t i = 0; i < DESKTOP_WORKSPACES; ++i) {
        if (x + tab_width > (int)root->width)
            break;
        uint32_t distance = i > active_workspace ? i - active_workspace : active_workspace - i;
        int size = marker_size[distance];
        int left = x + (tab_width - size) / 2;
        int top = (DESKTOP_PANEL_HEIGHT - size) / 2;
        gfx_rect_fill(root, left, top, size, size, MARKER_COLOR);
        if (distance == 0)
            gfx_ellipse_fill(root, left + 3, top + 3, size - 6, size - 6, 0);
        panel_hits[hit_count++] = (PanelHit){x - 4, x + tab_width + 4, HIT_WORKSPACE, i, 0};
        x += tab_width + PANEL_GAP;
    }

    draw_panel_divider(root, x);
    x += PANEL_DIVIDER_WIDTH + PANEL_GAP;
    int min_title_width = 20 * get_codepoint_width_styled('0', title_font) + 3 * PANEL_GAP;
    int end = draw_panel_status(root, status, x + min_title_width) - PANEL_GAP;
    unsigned open_launchers = 0;
    for (uint32_t i = 0; i < window_count; ++i) {
        const desktop_window_info_t *entry = &windows[i];
        if (entry->workspace != active_workspace)
            continue;
        const char *title = entry->title[0] ? entry->title : "Window";
        x = panel_title(root, x, end, title, entry->id == focused_id, HIT_WINDOW,
                        entry->id, entry->owner_pid);
        for (uint32_t j = 0; j < LAUNCHER_COUNT; ++j)
            if (launcher_owns(&launchers[j], entry->owner_pid))
                open_launchers |= 1u << j;
    }
    for (uint32_t i = 0; i < LAUNCHER_COUNT; ++i)
        if (!(open_launchers & (1u << i)))
            x = panel_title(root, x, end, launchers[i].label, false, HIT_LAUNCHER, i, 0);
}

static bool publish_panel(gfx_context_t *panel, uint32_t *overlay, const PanelStatus *status,
                          int display) {
    PanelHit previous[sizeof(panel_hits) / sizeof(panel_hits[0])];
    uint32_t previous_count = hit_count;
    memcpy(previous, panel_hits, previous_count * sizeof(previous[0]));
    draw_panel(panel, status);
    for (uint32_t y = 0; y < panel->height; ++y) {
        const uint32_t *row = panel->buffer + y * panel->width;
        const uint32_t *above = y ? row - panel->width : 0;
        uint32_t *target = overlay + y * panel->width;
        for (uint32_t x = 0; x < panel->width; ++x) {
            uint32_t coverage = row[x] & 0xFFu;
            if (coverage)
                target[x] = (coverage << 24) | 0xFFFFFFu;
            else
                target[x] = above ? ((above[x] & 0xFFu) / 2) << 24 : 0;
        }
    }
    message_t update = {.type = MSG_DESKTOP_PANEL_UPDATE};
    update.data2 = panel_generation;
    if (hit_count != previous_count ||
        memcmp(panel_hits, previous, hit_count * sizeof(previous[0])) != 0)
        ++update.data2;
    for (uint32_t i = 0; i < hit_count; ++i) {
        uint32_t start = panel_hits[i].start;
        uint32_t end = panel_hits[i].end;
        if (end > panel->width)
            end = panel->width;
        if (start < end) {
            desktop_panel_hit_t hit = {start, end};
            memcpy(update.payload + update.data1 * sizeof(hit), &hit, sizeof(hit));
            ++update.data1;
        }
    }
    message_t reply = {.type = MSG_OK};
    if (qk_ipc_send_recv_type(display, &update, &reply) == 0 && reply.type == MSG_OK) {
        panel_generation = update.data2;
        return true;
    }
    memcpy(panel_hits, previous, previous_count * sizeof(previous[0]));
    hit_count = previous_count;
    return false;
}

static void press_panel(const Event *event, int display, int storage) {
    if (event->type != EVENT_MOUSE_DOWN || event->button != MOUSE_BTN_LEFT ||
        event->y < 0 || event->y >= DESKTOP_PANEL_HEIGHT)
        return;
    for (uint32_t i = 0; i < hit_count; ++i) {
        const PanelHit *hit = &panel_hits[i];
        if (event->x < hit->start || event->x >= hit->end)
            continue;
        if (hit->action == HIT_LAUNCHER) {
            Launcher *app = &launchers[hit->index];
            if (app->pending_pid >= 0)
                return;
            if (!app->image)
                app->image = storage_map_file_pages(storage, app->path, &app->size);
            if (app->image) {
                for (uint32_t slot = 0; slot < DESKTOP_WINDOW_LIMIT; ++slot) {
                    if (!app->owners[slot]) {
                        int pid = qk_spawn((void *)app->image, app->size);
                        if (pid > 0) {
                            app->pending_pid = pid;
                            app->owners[slot] = pid;
                        }
                        break;
                    }
                }
            }
        } else {
            message_t request = {.type = MSG_DESKTOP_SWITCH_WORKSPACE, .data1 = hit->index};
            message_t reply = {.type = MSG_OK};
            if (hit->action == HIT_WINDOW) {
                request.type = MSG_DESKTOP_FOCUS_WINDOW;
                request.data2 = hit->owner_pid;
            }
            qk_ipc_send_recv_type(display, &request, &reply);
        }
        return;
    }
}

int main(void) {
    int display = qk_get_server_pid(QK_SERVER_DISPLAY);
    int storage = qk_get_server_pid(QK_SERVER_STORAGE);
    if (display < 0 || storage < 0)
        return 1;

    message_t message;
    fb_info_t screen;
    if (qk_display_info(&screen) != 0)
        return 1;
    int window = qk_win_create(display, screen.width, screen.height, "Desktop");
    if (window < 0)
        return 1;
    int width, height;
    uint32_t *pixels = qk_win_map_buffer(display, window, &width, &height);
    if (!pixels || width != (int)screen.width || height != (int)screen.height + DESKTOP_PANEL_HEIGHT)
        return 1;

    gfx_context_t root = {pixels, screen.width, screen.height, screen.width * 4};
    uint32_t *overlay = pixels + screen.width * screen.height;
    uint32_t *panel_pixels = malloc(screen.width * DESKTOP_PANEL_HEIGHT * sizeof(*panel_pixels));
    if (!panel_pixels)
        return 1;
    gfx_context_t panel = {panel_pixels, screen.width, DESKTOP_PANEL_HEIGHT, screen.width * 4};
    gfx_rect_fill(&root, 0, 0, width, screen.height, DESKTOP_COLOR);
    draw_wallpaper(&root, storage);
    font_atlas_load_from_disk("/SYS/DAT/PLEX.TTF");
    status_font.face = font_face_load("/SYS/DAT/PLEXMED.TTF");
    focused_font.face = font_face_load("/SYS/DAT/PLEXBOLD.TTF");
    PanelStatus status;
    read_status(&status);
    read_windows(display);
    bool panel_pending = !publish_panel(&panel, overlay, &status, display);
    qk_set_alarm(PANEL_REFRESH_MS);

    for (;;) {
        if (qk_ipc_recv(&message) != 0)
            continue;
        bool refresh = false;
        if (message.sender_pid == display && message.type == MSG_MOUSE_EVENT) {
            Event event;
            memcpy(&event, message.payload, sizeof(event));
            if (message.data1 == panel_generation)
                press_panel(&event, display, storage);
            refresh = true;
        } else if (message.sender_pid == 0 && message.type == MSG_ALARM) {
            refresh = true;
            qk_set_alarm(PANEL_REFRESH_MS);
        } else if (qk_reap_child_exit(&message)) {
            for (uint32_t i = 0; i < LAUNCHER_COUNT; ++i) {
                if (launchers[i].pending_pid == (int)message.data1)
                    launchers[i].pending_pid = -1;
                for (uint32_t slot = 0; slot < DESKTOP_WINDOW_LIMIT; ++slot)
                    if (launchers[i].owners[slot] == (int)message.data1)
                        launchers[i].owners[slot] = 0;
            }
            refresh = true;
        }
        if (refresh) {
            PanelStatus next_status;
            read_status(&next_status);
            if (read_windows(display) || panel_pending ||
                memcmp(&status, &next_status, sizeof(status)) != 0) {
                status = next_status;
                panel_pending = !publish_panel(&panel, overlay, &status, display);
            }
        }
    }
}
