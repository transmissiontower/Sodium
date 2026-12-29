#include "user/runtime/libapi.h"
#include "user/libui/gfx.h"
#include "user/libui/font_atlas.h"
#include "user/libui/icons_def.h"
#include "frame.h"
#include <stdbool.h>
#include <string.h>

#define PAGE_BYTES 4096u
#define MAX_SURFACE_BYTES (16u * 1024 * 1024)
#define MAX_SURFACES DESKTOP_WINDOW_LIMIT
#define CASCADE_STEP 112u
#define BACKGROUND_COLOR 0xFF101010u
#define RESIZE_COLOR 0xFFAAAAAAu
#define RECEIVE_BATCH_SIZE 32
#define CURSOR_SIZE 26
#define CURSOR_HOTSPOT_X 7
#define CURSOR_HOTSPOT_Y 3
#define RESIZE_RETRY_MS 100
#define RESIZE_NOTICE_LIMIT 8

typedef struct {
    int owner_pid;
    uint32_t id;
    uint32_t *pixels;
    uint32_t x, y, width, height;
    uint32_t *spare_pixels;
    FrameRect pending;
    unsigned resize_notices;
    uint32_t workspace;
    char title[sizeof(((desktop_window_info_t *)0)->title)];
    char caption[160];
    WindowHeader header;
    bool minimized, maximized, toggle_maximize;
    FrameRect restore;
    bool ready;
    bool presented;
} Surface;

static fb_info_t framebuffer;
static gfx_context_t scanout;
static uint32_t surface_capacity;
static Surface surfaces[MAX_SURFACES];
static Surface desktop;
static uint32_t *panel_pixels;
static int desktop_pid = -1;
static bool panel_grab;
static desktop_panel_hit_t panel_hits[DESKTOP_PANEL_HIT_LIMIT];
static uint32_t panel_hit_count, panel_generation, shown_panel_generation;
static Surface *stack[MAX_SURFACES];
static uint32_t surface_count;
static uint32_t active_workspace;
static uint32_t shown_workspace;
static Surface *pointer_grab;
static Surface *button_grab;
static FrameButton pressed_button;
static struct {
    Surface *surface;
    uint32_t token;
    FrameRect preview;
    unsigned edges;
    bool active;
} wm_drag;
static int wm_pid;
static int pointer_x, pointer_y;
static bool repaint_pending;
static bool resize_alarm_armed;
static bool resize_alarm_fired;

static void draw_cursor(int offset, uint32_t color) {
    draw_icon_sized(&scanout, gui_icons, pointer_x - CURSOR_HOTSPOT_X + offset,
                    pointer_y - CURSOR_HOTSPOT_Y + offset, ICON_CURSOR, color, CURSOR_SIZE);
}

static bool buffer_is_mapped(const Surface *surface, const uint32_t *pixels) {
    return qk_shared_buffer_installed(surface->owner_pid, surface->id,
                                      (uint32_t)(uintptr_t)pixels) == 1;
}

static Surface *surface_for_owner(int pid) {
    if (pid > 0 && desktop.owner_pid == pid)
        return &desktop;
    for (uint32_t i = 0; i < surface_count; ++i)
        if (stack[i]->owner_pid == pid)
            return stack[i];
    return 0;
}

static uint32_t header_offset(const Surface *surface) {
    return surface->header.width ? 0 : TITLE_BAR_HEIGHT;
}

static uint32_t outer_height(const Surface *surface) {
    return surface->height + header_offset(surface);
}

static FrameRect surface_frame(const Surface *surface) {
    return (FrameRect){surface->x, surface->y, surface->width, outer_height(surface)};
}

static FrameRect work_area(void) {
    return (FrameRect){0, DESKTOP_PANEL_HEIGHT, framebuffer.width, framebuffer.height - DESKTOP_PANEL_HEIGHT};
}

static Surface *surface_at_pointer(void);

static Surface *focused_surface(void) {
    for (uint32_t i = surface_count; i > 0; --i)
        if (stack[i - 1]->presented && !stack[i - 1]->minimized && stack[i - 1]->workspace == active_workspace)
            return stack[i - 1];
    return 0;
}

static void draw_desktop(void) {
    for (uint32_t row = 0; row < framebuffer.height; ++row) {
        uint8_t *destination = (uint8_t *)framebuffer.buffer + row * framebuffer.pitch;
        memcpy(destination, desktop.pixels + row * desktop.width, desktop.width * sizeof(uint32_t));
    }
}

static void draw_panel(void) {
    uint32_t rows = framebuffer.height < DESKTOP_PANEL_HEIGHT ? framebuffer.height : DESKTOP_PANEL_HEIGHT;
    for (uint32_t y = 0; y < rows; ++y) {
        uint32_t *destination = (uint32_t *)((uint8_t *)scanout.buffer + y * scanout.pitch);
        for (uint32_t x = 0; x < desktop.width; ++x) {
            uint32_t pixel = panel_pixels[y * desktop.width + x];
            uint8_t alpha = pixel >> 24;
            if (alpha)
                destination[x] = gfx_blend_colors(pixel | 0xFF000000u, destination[x], alpha);
        }
    }
}

static void draw_resize_preview(void) {
    if (!wm_drag.preview.width)
        return;
    int x = wm_drag.preview.x, y = wm_drag.preview.y;
    int w = wm_drag.preview.width, h = wm_drag.preview.height;
    gfx_rect_fill(&scanout, x, y, w, 2, RESIZE_COLOR);
    gfx_rect_fill(&scanout, x, y + h - 2, w, 2, RESIZE_COLOR);
    gfx_rect_fill(&scanout, x, y + 2, 2, h - 4, RESIZE_COLOR);
    gfx_rect_fill(&scanout, x + w - 2, y + 2, 2, h - 4, RESIZE_COLOR);
}

static void clear_resize_preview(void) {
    if (wm_drag.preview.width) {
        wm_drag.preview.width = 0;
        repaint_pending = true;
    }
}

static void paint(bool full_batch) {
    bool desktop_drawn = desktop.owner_pid > 0 && (desktop.ready || full_batch) &&
                         buffer_is_mapped(&desktop, desktop.pixels);
    if (desktop_drawn)
        draw_desktop();
    else
        gfx_rect_fill(&scanout, 0, 0, scanout.width, scanout.height, BACKGROUND_COLOR);
    bool drawn[MAX_SURFACES] = {false};
    Surface *top = 0;
    for (uint32_t i = 0; i < surface_count; ++i) {
        Surface *surface = stack[i];
        if (surface->workspace != active_workspace) {
            if (full_batch && !surface->ready && buffer_is_mapped(surface, surface->pixels))
                surface->ready = true;
            continue;
        }
        if (surface->presented || ((surface->ready || full_batch) &&
                                   buffer_is_mapped(surface, surface->pixels))) {
            if (surface->minimized)
                continue;
            drawn[i] = true;
            top = surface;
        }
    }
    Surface *hovered = surface_at_pointer();
    for (uint32_t i = 0; i < surface_count; ++i) {
        if (!drawn[i])
            continue;
        Surface *surface = stack[i];
        uint8_t *row = (uint8_t *)scanout.buffer + surface->y * scanout.pitch;
        gfx_context_t frame = {(uint32_t *)row + surface->x, surface->width,
                               outer_height(surface), scanout.pitch};
        FrameButton hover = FRAME_NONE;
        if (surface == hovered && !pointer_grab && !wm_drag.active)
            hover = frame_button_at(pointer_x - (int)surface->x, pointer_y - (int)surface->y);
        const char *caption = surface->caption[0] ? surface->caption : surface->title;
        frame_draw(&frame, surface->pixels, caption, surface->header,
                   surface == top, hover, surface == button_grab ? pressed_button : FRAME_NONE);
    }

    draw_resize_preview();
    if (desktop_drawn)
        draw_panel();
    draw_cursor(1, BACKGROUND_COLOR);
    draw_cursor(0, 0xFFFFFFFFu);

    if (qk_gpu_flush() == 0) {
        shown_workspace = active_workspace;
        shown_panel_generation = panel_generation;
        desktop.presented = desktop_drawn;
        desktop.ready |= desktop_drawn;
        for (uint32_t i = 0; i < surface_count; ++i) {
            if (stack[i]->workspace == active_workspace) {
                stack[i]->presented = drawn[i] || stack[i]->minimized;
                stack[i]->ready |= drawn[i];
            }
        }
    }
}

static void retire_desktop(void) {
    if (desktop.owner_pid && qk_retire_shared_buffer((uint32_t)(uintptr_t)desktop.pixels) != 0)
        return;
    desktop.owner_pid = 0;
    desktop_pid = -1;
    desktop.ready = false;
    desktop.presented = false;
    for (uint32_t i = 0; i < surface_count; ++i)
        stack[i]->minimized = false;
    panel_hit_count = 0;
    repaint_pending = true;
}

static void retire_surface(uint32_t index) {
    Surface *surface = stack[index];
    if (qk_retire_shared_buffer((uint32_t)(uintptr_t)surface->pixels) != 0 ||
        (surface->spare_pixels &&
         qk_retire_shared_buffer((uint32_t)(uintptr_t)surface->spare_pixels) != 0))
        return;
    if (button_grab == surface)
        button_grab = 0;
    if (pointer_grab == surface)
        pointer_grab = 0;
    if (wm_drag.surface == surface) {
        clear_resize_preview();
        wm_drag.surface = 0;
        wm_drag.active = false;
    }
    surface->owner_pid = 0;
    surface->pending.width = 0;
    --surface_count;
    for (uint32_t i = index; i < surface_count; ++i)
        stack[i] = stack[i + 1];
    repaint_pending = true;
}

static void commit_resize(Surface *surface) {
    uint32_t *old_pixels = surface->pixels;
    surface->pixels = surface->spare_pixels;
    surface->spare_pixels = old_pixels;
    surface->x = surface->pending.x;
    surface->y = surface->pending.y;
    surface->width = surface->pending.width;
    surface->height = surface->pending.height - header_offset(surface);
    if (surface->header.width && surface->header.width != (int)surface->width)
        surface->header = window_header_reserve(surface->width, 0, 0);
    if (surface->toggle_maximize) {
        surface->maximized = !surface->maximized;
        surface->toggle_maximize = false;
    }
    surface->pending.width = 0;
    repaint_pending = true;
}

static void reap_missing_owners(void) {
    if (desktop.presented && !buffer_is_mapped(&desktop, desktop.pixels))
        retire_desktop();
    static process_info_t processes[256];
    const int limit = sizeof(processes) / sizeof(processes[0]);
    int count = -1;
    bool listed = false;
    for (uint32_t i = surface_count; i > 0; --i) {
        Surface *surface = stack[i - 1];
        if (surface->presented) {
            if (!buffer_is_mapped(surface, surface->pixels)) {
                if (surface->pending.width && buffer_is_mapped(surface, surface->spare_pixels))
                    commit_resize(surface);
                else
                    retire_surface(i - 1);
            }
            continue;
        }
        if (!listed) {
            count = qk_get_procs(processes, limit);
            listed = true;
        }
        if (count < 0 || count == limit)
            continue;
        int j = 0;
        while (j < count && (processes[j].pid != surface->owner_pid ||
                             processes[j].state == PROCESS_ZOMBIE))
            ++j;
        if (j == count)
            retire_surface(i - 1);
    }
}

static bool reserve_pixels(uint32_t **pixels, uint32_t capacity) {
    if (*pixels)
        return true;

    int end = qk_sbrk(0);
    if (end < 0)
        return false;
    uint32_t address = ((uint32_t)end + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
    if (qk_sbrk(address - (uint32_t)end + capacity) != end)
        return false;
    *pixels = (uint32_t *)(uintptr_t)address;
    return true;
}

static uint32_t slot_position(uint32_t space, uint32_t slot) {
    uint32_t position = space / 2 + slot * CASCADE_STEP;
    return position < space ? position : space;
}

static void copy_title(char *title, uint32_t capacity, const uint8_t *text) {
    uint32_t length = 0;
    while (length + 1 < capacity && text[length]) {
        uint8_t c = text[length];
        title[length++] = c >= 32 && c <= 126 ? (char)c : '?';
    }
    title[length] = 0;
}

static uint32_t allocate_surface(const message_t *request) {
    uint32_t placement = request->data3 & ~WIN_CLIENT_HEADER;
    if (!request->data1 || request->data2 <= TITLE_BAR_HEIGHT ||
        (placement && placement != WIN_PLACE_LEFT && placement != WIN_PLACE_RIGHT) ||
        surface_for_owner(request->sender_pid) ||
        surface_count == MAX_SURFACES)
        return 0;

    bool client_header = request->data3 & WIN_CLIENT_HEADER;
    uint32_t width = request->data1 < WINDOW_MIN_WIDTH ? WINDOW_MIN_WIDTH : request->data1;
    uint32_t outer_height = request->data2 < WINDOW_MIN_HEIGHT ? WINDOW_MIN_HEIGHT : request->data2;
    uint32_t work_height = framebuffer.height - DESKTOP_PANEL_HEIGHT;
    if (width > framebuffer.width)
        width = framebuffer.width;
    if (outer_height > work_height)
        outer_height = work_height;
    uint32_t height = outer_height - (client_header ? 0 : TITLE_BAR_HEIGHT);
    uint64_t bytes = (uint64_t)width * height * sizeof(uint32_t);
    if (bytes > surface_capacity)
        return 0;

    for (uint32_t i = 0; i < MAX_SURFACES; ++i) {
        Surface *surface = &surfaces[i];
        if (surface->owner_pid)
            continue;
        if (!reserve_pixels(&surface->pixels, surface_capacity))
            return 0;
        memset(surface->pixels, 0, surface_capacity);
        surface->owner_pid = request->sender_pid;
        surface->id = i + 1;
        uint32_t space_x = framebuffer.width - width;
        uint32_t space_y = work_height - outer_height;
        surface->x = slot_position(space_x, i);
        surface->y = DESKTOP_PANEL_HEIGHT + slot_position(space_y, i);
        if (placement == WIN_PLACE_LEFT) {
            surface->x = space_x / 9;
            surface->y = DESKTOP_PANEL_HEIGHT + space_y * 2 / 7;
        } else if (placement == WIN_PLACE_RIGHT) {
            surface->x = space_x - space_x / 16;
        }
        surface->caption[0] = 0;
        surface->header = client_header ? window_header_reserve(width, 0, 0) : (WindowHeader){0};
        surface->minimized = false;
        surface->maximized = false;
        surface->toggle_maximize = false;
        surface->width = width;
        surface->height = height;
        surface->workspace = active_workspace;
        copy_title(surface->title, sizeof(surface->title), request->payload);
        surface->ready = false;
        surface->presented = false;
        Surface *focused = focused_surface();
        uint32_t position = surface_count;
        if (focused) {
            position = 0;
            while (position < surface_count && stack[position] != focused)
                ++position;
        }
        for (uint32_t z = surface_count; z > position; --z)
            stack[z] = stack[z - 1];
        stack[position] = surface;
        ++surface_count;
        return surface->id;
    }
    return 0;
}

static void create_surface(const message_t *request) {
    reap_missing_owners();
    uint32_t id = 0;
    if (request->sender_pid == desktop_pid) {
        uint64_t height = (uint64_t)framebuffer.height + DESKTOP_PANEL_HEIGHT;
        uint64_t bytes = (uint64_t)framebuffer.width * height * sizeof(uint32_t);
        if (!desktop.owner_pid && bytes <= MAX_SURFACE_BYTES) {
            uint32_t capacity = ((uint32_t)bytes + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
            uint32_t panel_bytes = framebuffer.width * DESKTOP_PANEL_HEIGHT * sizeof(uint32_t);
            uint32_t panel_capacity = (panel_bytes + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
            if (reserve_pixels(&panel_pixels, panel_capacity) && reserve_pixels(&desktop.pixels, capacity)) {
                memset(desktop.pixels, 0, capacity);
                memset(panel_pixels, 0, panel_bytes);
                desktop.owner_pid = desktop_pid;
                desktop.id = MAX_SURFACES + 1;
                desktop.width = framebuffer.width;
                desktop.height = (uint32_t)height;
                id = desktop.id;
            }
        }
    } else {
        id = allocate_surface(request);
    }
    message_t reply = {.type = id ? MSG_WIN_CREATED : MSG_ERROR, .data1 = id};
    qk_sys_ipc_send(request->sender_pid, &reply);
}

static void map_surface(const message_t *request) {
    message_t reply = {.type = MSG_ERROR};
    Surface *surface = surface_for_owner(request->sender_pid);
    if (surface && request->data1 == surface->id) {
        bool resizing = surface->pending.width != 0;
        uint32_t *pixels = resizing ? surface->spare_pixels : surface->pixels;
        uint32_t width = resizing ? surface->pending.width : surface->width;
        uint32_t height = resizing ? surface->pending.height - header_offset(surface) : surface->height;
        uint32_t size = width * height * sizeof(*pixels);
        uint32_t address = (uint32_t)(uintptr_t)pixels;
        if (qk_grant_shared_buffer(surface->owner_pid, surface->id, address, size) == 0) {
            reply.type = MSG_WIN_BUFFER_INFO;
            reply.data1 = size;
            reply.data2 = width;
            reply.data3 = height;
            memcpy(reply.payload, &address, sizeof(address));
        }
    }
    qk_sys_ipc_send(request->sender_pid, &reply);
}

static Surface *surface_at_pointer(void) {
    uint32_t x = (uint32_t)pointer_x;
    uint32_t y = (uint32_t)pointer_y;
    for (uint32_t i = surface_count; i > 0; --i) {
        Surface *surface = stack[i - 1];
        if (surface->workspace == active_workspace && surface->presented && !surface->minimized &&
            x >= surface->x && x - surface->x < surface->width &&
            y >= surface->y && y - surface->y < outer_height(surface))
            return surface;
    }
    return 0;
}

static void raise_surface(Surface *surface) {
    uint32_t i = 0;
    while (stack[i] != surface)
        ++i;
    if (i + 1 == surface_count)
        return;
    for (; i + 1 < surface_count; ++i)
        stack[i] = stack[i + 1];
    stack[i] = surface;
    repaint_pending = true;
}

static void send_pointer_event(Surface *surface, message_t *message, Event event) {
    event.x -= (int)surface->x;
    event.y -= (int)surface->y;
    message->data1 = event.type;
    message->data2 = (uint32_t)event.x;
    message->data3 = (uint32_t)event.y;
    memcpy(message->payload, &event, sizeof(event));
    qk_sys_ipc_send(surface->owner_pid, message);
}

static void notify_resize(Surface *surface) {
    message_t note = {.type = MSG_WIN_RESIZED, .data1 = surface->pending.width,
                      .data2 = surface->pending.height - header_offset(surface)};
    qk_sys_ipc_send(surface->owner_pid, &note);
    ++surface->resize_notices;
}

static void restart_resize(Surface *surface) {
    surface->resize_notices = 0;
    notify_resize(surface);
}

static bool server_header_at(const Surface *surface, int x, int y) {
    return y >= 0 && y < TITLE_BAR_HEIGHT && !window_header_widget_at(surface->header, x);
}

static bool handle_window_gesture(Surface *target, Event event) {
    if (event.type == EVENT_MOUSE_DOWN && event.button == MOUSE_BTN_LEFT) {
        clear_resize_preview();
        wm_drag.active = false;
        wm_drag.surface = 0;
        if (!target || pointer_grab)
            return false;

        int x = event.x - (int)target->x, y = event.y - (int)target->y;
        FrameButton button = frame_button_at(x, y);
        if (button) {
            raise_surface(target);
            pressed_button = button;
            button_grab = target;
            repaint_pending = true;
            return true;
        }
        unsigned edges = target->maximized ? 0 : frame_resize_edges(x, y, target->width, outer_height(target));
        bool resizing = edges != 0;
        if (!resizing && !server_header_at(target, x, y))
            return false;
        raise_surface(target);
        if (target->pending.width && resizing)
            restart_resize(target);
        if (target->pending.width || target->maximized || wm_pid < 0)
            return true;
        if (++wm_drag.token == 0)
            ++wm_drag.token;
        message_t begin = {.type = resizing ? MSG_WM_RESIZE_BEGIN : MSG_WM_DRAG_BEGIN,
                           .data1 = wm_drag.token,
                           .data2 = resizing ? 0 : target->x,
                           .data3 = resizing ? 0 : target->y};
        memcpy(begin.payload, &event, sizeof(event));
        if (qk_sys_ipc_send(wm_pid, &begin) != 0)
            return true;
        wm_drag.active = true;
        wm_drag.edges = edges;
        wm_drag.surface = target;
        return true;
    }
    if (!wm_drag.active)
        return false;

    bool release = (event.type == EVENT_MOUSE_UP && event.button == MOUSE_BTN_LEFT) ||
                   (event.type == EVENT_MOUSE_MOVE && !(event.button & MOUSE_BTN_LEFT));
    if (release) {
        event.type = EVENT_MOUSE_UP;
        event.button = MOUSE_BTN_LEFT;
        wm_drag.active = false;
        clear_resize_preview();
    }
    if (wm_drag.surface && (release || event.type == EVENT_MOUSE_MOVE)) {
        message_t update = {.type = MSG_WM_DRAG_UPDATE, .data1 = wm_drag.token};
        memcpy(update.payload, &event, sizeof(event));
        qk_sys_ipc_send(wm_pid, &update);
    }
    return true;
}

static uint32_t clamp_position(int32_t position, uint32_t limit) {
    if (position <= 0)
        return 0;
    return (uint32_t)position < limit ? (uint32_t)position : limit;
}

static bool offer_resize(Surface *surface, FrameRect frame) {
    uint32_t width = frame.width;
    uint32_t height = frame.height - header_offset(surface);
    if (width == surface->width && height == surface->height)
        return true;
    if ((uint64_t)width * height * sizeof(uint32_t) > surface_capacity ||
        surface->pending.width || !reserve_pixels(&surface->spare_pixels, surface_capacity))
        return false;

    uint32_t bytes = width * height * sizeof(uint32_t);
    memset(surface->spare_pixels, 0, (bytes + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1));
    uint32_t copy_width = width < surface->width ? width : surface->width;
    uint32_t copy_height = height < surface->height ? height : surface->height;
    for (uint32_t row = 0; row < copy_height; ++row)
        memcpy(surface->spare_pixels + row * width, surface->pixels + row * surface->width,
               copy_width * sizeof(uint32_t));
    surface->pending = frame;
    restart_resize(surface);
    return true;
}

static void activate_button(Surface *surface, FrameButton button) {
    if (button == FRAME_MAXIMIZE) {
        if (surface->pending.width) {
            restart_resize(surface);
            return;
        }
        if (!surface->maximized)
            surface->restore = surface_frame(surface);
        FrameRect frame = surface->maximized ? surface->restore : work_area();
        if (offer_resize(surface, frame) && surface->pending.width)
            surface->toggle_maximize = true;
    } else if (button == FRAME_MINIMIZE ||
               (button == FRAME_CLOSE && surface->owner_pid == qk_get_server_pid(QK_SERVER_TERMINAL))) {
        if (desktop.presented)
            surface->minimized = true;
    } else if (button == FRAME_CLOSE) {
        message_t close = {.type = MSG_WIN_CLOSE, .data1 = surface->id};
        qk_sys_ipc_send(surface->owner_pid, &close);
    }
}

static bool resize_surface(Surface *surface, const message_t *request, bool final) {
    FrameRect frame = frame_resize(surface_frame(surface), wm_drag.edges,
                                   (int32_t)request->data2, (int32_t)request->data3, work_area());
    if (final)
        return offer_resize(surface, frame);
    if (wm_drag.active) {
        wm_drag.preview = frame;
        repaint_pending = true;
    }
    return true;
}

static void move_surface(Surface *surface, const message_t *request) {
    uint32_t x = clamp_position((int32_t)request->data2, framebuffer.width - surface->width);
    uint32_t y = clamp_position((int32_t)request->data3, framebuffer.height - outer_height(surface));
    if (y < DESKTOP_PANEL_HEIGHT)
        y = DESKTOP_PANEL_HEIGHT;
    if (surface->x != x || surface->y != y) {
        surface->x = x;
        surface->y = y;
        repaint_pending = true;
    }
}

static void configure_surface(const message_t *request) {
    if (request->sender_pid != wm_pid)
        return;
    message_t reply = {.type = MSG_ERROR};
    Surface *surface = wm_drag.surface;
    bool resizing = request->type == MSG_WM_RESIZE;
    bool final = request->payload[0] != 0;
    if (surface && surface->workspace == active_workspace && surface->presented &&
        request->data1 == wm_drag.token && !surface->maximized && !surface->pending.width &&
        resizing == (wm_drag.edges != 0) && (!final || !wm_drag.active)) {
        if (resizing) {
            if (resize_surface(surface, request, final))
                reply.type = MSG_OK;
        } else {
            move_surface(surface, request);
            reply.type = MSG_OK;
        }
        if (final)
            wm_drag.surface = 0;
    }
    qk_sys_ipc_send(wm_pid, &reply);
}

static bool panel_hit_at(uint32_t x) {
    for (uint32_t i = 0; i < panel_hit_count; ++i)
        if (x >= panel_hits[i].start && x < panel_hits[i].end)
            return true;
    return false;
}

static void handle_pointer(message_t *message) {
    Event event;
    memcpy(&event, message->payload, sizeof(event));
    if (event.type < EVENT_MOUSE_MOVE || event.type > EVENT_MOUSE_SCROLL ||
        event.x < 0 || (uint32_t)event.x >= framebuffer.width ||
        event.y < 0 || (uint32_t)event.y >= framebuffer.height)
        return;
    if (pointer_x != event.x || pointer_y != event.y)
        repaint_pending = true;
    pointer_x = event.x;
    pointer_y = event.y;

    bool left_press = event.type == EVENT_MOUSE_DOWN && event.button == MOUSE_BTN_LEFT;
    if (left_press) {
        panel_grab = false;
        button_grab = 0;
    }
    if (button_grab) {
        bool released = event.type == EVENT_MOUSE_UP && event.button == MOUSE_BTN_LEFT;
        if (released || (event.type == EVENT_MOUSE_MOVE && !(event.button & MOUSE_BTN_LEFT))) {
            Surface *surface = button_grab;
            button_grab = 0;
            repaint_pending = true;
            if (released && surface_at_pointer() == surface &&
                frame_button_at(event.x - (int)surface->x, event.y - (int)surface->y) == pressed_button)
                activate_button(surface, pressed_button);
        }
        return;
    }
    if (panel_grab) {
        if ((event.type == EVENT_MOUSE_UP && event.button == MOUSE_BTN_LEFT) ||
            (event.type == EVENT_MOUSE_MOVE && !(event.button & MOUSE_BTN_LEFT)))
            panel_grab = false;
        return;
    }
    if (left_press && desktop.presented && !pointer_grab && !wm_drag.active &&
        event.y < DESKTOP_PANEL_HEIGHT) {
        if (panel_generation != shown_panel_generation)
            return;
        if (panel_hit_at((uint32_t)event.x)) {
            wm_drag.surface = 0;
            panel_grab = true;
            message->data1 = shown_panel_generation;
            qk_sys_ipc_send(desktop.owner_pid, message);
            return;
        }
    }

    if (active_workspace != shown_workspace)
        return;

    Surface *target = pointer_grab ? pointer_grab : surface_at_pointer();
    if (handle_window_gesture(target, event))
        return;
    if (!target)
        return;
    bool captured = pointer_grab != 0;
    if (event.type == EVENT_MOUSE_DOWN && event.button == MOUSE_BTN_LEFT) {
        raise_surface(target);
        pointer_grab = target;
    } else if (event.type == EVENT_MOUSE_UP && event.button == MOUSE_BTN_LEFT) {
        pointer_grab = 0;
    } else if (pointer_grab && event.type == EVENT_MOUSE_MOVE && !(event.button & 1u)) {
        Event release = event;
        release.type = EVENT_MOUSE_UP;
        release.button = MOUSE_BTN_LEFT;
        send_pointer_event(target, message, release);
        pointer_grab = 0;
        captured = false;
        target = surface_at_pointer();
    }
    if (target && (captured || !server_header_at(target, event.x - (int)target->x,
                                                event.y - (int)target->y)))
        send_pointer_event(target, message, event);
}

static bool update_panel(const message_t *request) {
    uint32_t count = request->data1;
    desktop_panel_hit_t updated[DESKTOP_PANEL_HIT_LIMIT];
    if (count > DESKTOP_PANEL_HIT_LIMIT || !buffer_is_mapped(&desktop, desktop.pixels))
        return false;
    memcpy(updated, request->payload, count * sizeof(updated[0]));
    for (uint32_t i = 0; i < count; ++i)
        if (updated[i].start >= updated[i].end || updated[i].end > desktop.width ||
            (i && updated[i - 1].end > updated[i].start))
            return false;
    memcpy(panel_hits, updated, count * sizeof(updated[0]));
    const uint32_t *overlay = desktop.pixels + framebuffer.height * desktop.width;
    memcpy(panel_pixels, overlay, desktop.width * DESKTOP_PANEL_HEIGHT * sizeof(*panel_pixels));
    panel_hit_count = count;
    panel_generation = request->data2;
    desktop.ready = true;
    repaint_pending = true;
    return true;
}

static void handle_desktop_request(const message_t *request) {
    if (request->sender_pid != desktop.owner_pid || desktop.owner_pid <= 0)
        return;

    message_t reply = {.type = MSG_ERROR};
    if (request->type == MSG_DESKTOP_GET_STATE) {
        const Surface *focused = focused_surface();
        reply.type = MSG_DESKTOP_STATE;
        reply.data1 = active_workspace;
        reply.data2 = focused ? focused->id : 0;
        for (uint32_t i = 0; i < MAX_SURFACES; ++i) {
            const Surface *surface = &surfaces[i];
            if (surface->owner_pid <= 0 || !surface->ready)
                continue;
            desktop_window_info_t entry = {.id = surface->id, .owner_pid = (uint32_t)surface->owner_pid,
                                           .workspace = surface->workspace};
            memcpy(entry.title, surface->title, strlen(surface->title));
            memcpy(reply.payload + reply.data3 * sizeof(entry), &entry, sizeof(entry));
            ++reply.data3;
        }
    } else if (request->type == MSG_DESKTOP_PANEL_UPDATE) {
        if (update_panel(request))
            reply.type = MSG_OK;
    } else if (pointer_grab || button_grab || wm_drag.active) {
        reply.type = MSG_ERROR;
    } else if (request->type == MSG_DESKTOP_SWITCH_WORKSPACE && request->data1 < DESKTOP_WORKSPACES) {
        wm_drag.surface = 0;
        clear_resize_preview();
        repaint_pending |= active_workspace != request->data1;
        active_workspace = request->data1;
        reply.type = MSG_OK;
    } else if (request->type == MSG_DESKTOP_FOCUS_WINDOW &&
               request->data1 > 0 && request->data1 <= MAX_SURFACES) {
        Surface *surface = &surfaces[request->data1 - 1];
        if (surface->owner_pid > 0 && (uint32_t)surface->owner_pid == request->data2 &&
            surface->workspace == active_workspace && surface->presented) {
            wm_drag.surface = 0;
            surface->minimized = false;
            repaint_pending = true;
            raise_surface(surface);
            reply.type = MSG_OK;
        }
    }
    qk_sys_ipc_send(desktop.owner_pid, &reply);
}

static void handle_message(message_t *message) {
    if (message->type == MSG_ALARM && message->sender_pid == 0) {
        resize_alarm_armed = false;
        resize_alarm_fired = true;
        return;
    }
    if (message->type == MSG_PROCESS_TERMINATED && message->sender_pid == 0) {
        if (desktop_pid > 0 && (uint32_t)desktop_pid == message->data1) {
            retire_desktop();
            return;
        }
        for (uint32_t i = 0; i < surface_count; ++i) {
            if ((uint32_t)stack[i]->owner_pid == message->data1) {
                retire_surface(i);
                break;
            }
        }
        return;
    }
    if (message->sender_pid <= 0)
        return;

    Surface *surface;
    switch (message->type) {
    case MSG_WIN_CREATE:
        create_surface(message);
        break;
    case MSG_WIN_MAP_BUFFER:
        map_surface(message);
        break;
    case MSG_WIN_SET_CAPTION:
        surface = surface_for_owner(message->sender_pid);
        if (surface && surface != &desktop && surface->id == message->data1) {
            copy_title(surface->caption, sizeof(surface->caption), message->payload);
            repaint_pending |= surface->workspace == active_workspace;
        }
        break;
    case MSG_WIN_DIRTY:
        surface = surface_for_owner(message->sender_pid);
        if (surface && surface->pending.width && buffer_is_mapped(surface, surface->spare_pixels))
            commit_resize(surface);
        if (surface && buffer_is_mapped(surface, surface->pixels)) {
            if (surface->header.width && message->data1 == surface->width)
                surface->header = window_header_reserve(surface->width, message->data2, message->data3);
            surface->ready = true;
            repaint_pending |= surface == &desktop || surface->workspace == active_workspace;
        }
        break;
    case MSG_KEY_EVENT:
        surface = focused_surface();
        if (surface && active_workspace == shown_workspace &&
            message->sender_pid == qk_get_server_pid(QK_SERVER_INPUT))
            qk_sys_ipc_send(surface->owner_pid, message);
        break;
    case MSG_MOUSE_EVENT:
        if (message->sender_pid == qk_get_server_pid(QK_SERVER_INPUT))
            handle_pointer(message);
        break;
    case MSG_WM_MOVE:
    case MSG_WM_RESIZE:
        configure_surface(message);
        break;
    case MSG_DESKTOP_GET_STATE:
    case MSG_DESKTOP_SWITCH_WORKSPACE:
    case MSG_DESKTOP_FOCUS_WINDOW:
    case MSG_DESKTOP_PANEL_UPDATE:
        handle_desktop_request(message);
        break;
    case MSG_CLIP_GET:
        if (surface_for_owner(message->sender_pid)) {
            message_t reply = {.type = MSG_CLIP_DATA};
            qk_sys_ipc_send(message->sender_pid, &reply);
        }
        break;
    }
}

static void retry_resizes(void) {
    bool pending = false;
    for (uint32_t i = 0; i < surface_count; ++i) {
        Surface *surface = stack[i];
        if (surface->pending.width && surface->resize_notices < RESIZE_NOTICE_LIMIT) {
            if (resize_alarm_fired)
                notify_resize(surface);
            pending |= surface->resize_notices < RESIZE_NOTICE_LIMIT;
        }
    }
    resize_alarm_fired = false;
    if (pending && !resize_alarm_armed)
        resize_alarm_armed = qk_set_alarm(RESIZE_RETRY_MS) == 0;
}

static void receive_batch(void) {
    message_t message;
    if (qk_ipc_recv(&message) != 0)
        return;
    handle_message(&message);
    int received = 1;
    while (received < RECEIVE_BATCH_SIZE && qk_ipc_recv_nb(&message) == 0) {
        handle_message(&message);
        ++received;
    }
    reap_missing_owners();
    retry_resizes();
    bool full_batch = received == RECEIVE_BATCH_SIZE && (surface_count > 0 || desktop.owner_pid > 0);
    if (repaint_pending || full_batch) {
        repaint_pending = false;
        paint(full_batch);
    }
}

int main(void) {
    if (qk_map_framebuffer(&framebuffer) != 0 || !framebuffer.buffer ||
        framebuffer.bpp != 32 || framebuffer.width < WINDOW_MIN_WIDTH ||
        framebuffer.height < DESKTOP_PANEL_HEIGHT + WINDOW_MIN_HEIGHT ||
        framebuffer.width > framebuffer.pitch / sizeof(uint32_t))
        return 1;
    scanout = (gfx_context_t){framebuffer.buffer, framebuffer.width,
                              framebuffer.height, framebuffer.pitch};
    uint64_t frame_bytes = (uint64_t)framebuffer.width * framebuffer.height * sizeof(uint32_t);
    uint32_t limit = frame_bytes < MAX_SURFACE_BYTES ? (uint32_t)frame_bytes : MAX_SURFACE_BYTES;
    surface_capacity = (limit + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
    pointer_x = framebuffer.width / 2;
    pointer_y = framebuffer.height / 2;
    wm_pid = qk_get_server_pid(QK_SERVER_WINDOW_MANAGER);
    desktop_pid = qk_get_server_pid(QK_SERVER_DESKTOP_SHELL);
    frame_init();
    paint(false);
    for (;;)
        receive_batch();
}
