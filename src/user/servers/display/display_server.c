#include "user/libc/libapi.h"
#include "user/libui/gfx.h"
#include "user/libui/window.h"
#include "stdbool.h"
#include "string.h"

#define PAGE_BYTES 4096u
#define MAX_SURFACE_BYTES (16u * 1024 * 1024)
#define MAX_SURFACES 4
#define CASCADE_STEP 112u
#define BACKGROUND_COLOR 0xFF101010u
#define FOCUS_COLOR 0xFF629BFFu
#define RECEIVE_BATCH_SIZE 32
#define CURSOR_SIZE 22

typedef struct {
    int owner_pid;
    uint32_t id;
    uint32_t *pixels;
    uint32_t x, y, width, height, bytes;
    bool ready;
    bool presented;
} Surface;

static fb_info_t framebuffer;
static gfx_context_t scanout;
static uint32_t surface_capacity;
static Surface surfaces[MAX_SURFACES];
static Surface *stack[MAX_SURFACES];
static uint32_t surface_count;
static Surface *pointer_grab;
static struct {
    Surface *surface;
    uint32_t token;
    bool active;
} wm_drag;
static int wm_pid;
static int pointer_x, pointer_y;
static uint8_t cursor_mask[CURSOR_SIZE][CURSOR_SIZE];
static bool repaint_pending;

static void load_cursor(void) {
    int storage_pid = qk_get_server_pid(QK_SERVER_STORAGE);
    if (storage_pid < 0)
        return;
    message_t request = {.type = MSG_FILE_OPEN, .data1 = 0xFFFFu, .payload = "/SYS/DAT/CURSOR.RAW"};
    message_t reply = {.type = MSG_FILE_SIZE};
    if (qk_ipc_send_recv_type(storage_pid, &request, &reply) != 0 ||
        reply.type != MSG_FILE_SIZE || reply.data1 != sizeof(cursor_mask))
        return;
    request = (message_t){.type = MSG_REQ_DATA, .data2 = sizeof(cursor_mask)};
    reply.type = MSG_FILE_DATA;
    if (qk_ipc_send_recv_type(storage_pid, &request, &reply) == 0 &&
        reply.type == MSG_FILE_DATA && reply.data1 == sizeof(cursor_mask))
        memcpy(cursor_mask, reply.payload, sizeof(cursor_mask));
}

static void draw_cursor(int offset, uint32_t color) {
    for (int y = 0; y < CURSOR_SIZE; ++y)
        for (int x = 0; x < CURSOR_SIZE; ++x)
            if (cursor_mask[y][x])
                gfx_put_pixel_aa(&scanout, pointer_x + x + offset, pointer_y + y + offset,
                                 color, cursor_mask[y][x]);
}

static bool has_mapping(const Surface *surface) {
    return qk_shared_buffer_installed(surface->owner_pid, surface->id,
                                      (uint32_t)(uintptr_t)surface->pixels) == 1;
}

static Surface *surface_for_owner(int pid) {
    for (uint32_t i = 0; i < surface_count; ++i)
        if (stack[i]->owner_pid == pid)
            return stack[i];
    return 0;
}

static Surface *focused_surface(void) {
    for (uint32_t i = surface_count; i > 0; --i)
        if (stack[i - 1]->presented)
            return stack[i - 1];
    return 0;
}

static void draw_surface(const Surface *surface) {
    for (uint32_t row = 0; row < surface->height; ++row) {
        uint8_t *destination = (uint8_t *)framebuffer.buffer +
                               (surface->y + row) * framebuffer.pitch +
                               surface->x * sizeof(*surface->pixels);
        memcpy(destination, surface->pixels + row * surface->width,
               surface->width * sizeof(*surface->pixels));
    }
}

static void paint(bool full_batch) {
    gfx_rect_fill(&scanout, 0, 0, scanout.width, scanout.height, BACKGROUND_COLOR);
    bool drawn[MAX_SURFACES] = {false};
    Surface *top = 0;
    for (uint32_t i = 0; i < surface_count; ++i) {
        Surface *surface = stack[i];
        if ((surface->ready || full_batch) && has_mapping(surface)) {
            draw_surface(surface);
            drawn[i] = true;
            top = surface;
        }
    }
    if (top)
        gfx_rect_fill(&scanout, top->x, (int)top->y - 2, top->width, 2, FOCUS_COLOR);

    draw_cursor(1, BACKGROUND_COLOR);
    draw_cursor(0, 0xFFFFFFFFu);

    if (qk_gpu_flush() == 0) {
        for (uint32_t i = 0; i < surface_count; ++i) {
            stack[i]->presented = drawn[i];
            stack[i]->ready |= drawn[i];
        }
    }
}

static void retire_surface(uint32_t index) {
    Surface *surface = stack[index];
    if (qk_retire_shared_buffer((uint32_t)(uintptr_t)surface->pixels) != 0)
        return;
    if (pointer_grab == surface)
        pointer_grab = 0;
    if (wm_drag.surface == surface) {
        wm_drag.surface = 0;
        wm_drag.active = false;
    }
    surface->owner_pid = 0;
    --surface_count;
    for (uint32_t i = index; i < surface_count; ++i)
        stack[i] = stack[i + 1];
    repaint_pending = true;
}

static void reap_missing_owners(void) {
    static process_info_t processes[256];
    const int limit = sizeof(processes) / sizeof(processes[0]);
    int count = -1;
    bool listed = false;
    for (uint32_t i = surface_count; i > 0; --i) {
        Surface *surface = stack[i - 1];
        if (surface->presented) {
            if (!has_mapping(surface))
                retire_surface(i - 1);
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

static bool reserve_pixels(Surface *surface) {
    if (surface->pixels)
        return true;

    int end = qk_sbrk(0);
    if (end < 0)
        return false;
    uint32_t address = ((uint32_t)end + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
    if (qk_sbrk(address - (uint32_t)end + surface_capacity) != end)
        return false;
    surface->pixels = (uint32_t *)(uintptr_t)address;
    return true;
}

static uint32_t slot_position(uint32_t space, uint32_t slot) {
    uint32_t position = space / 2 + slot * CASCADE_STEP;
    return position < space ? position : space;
}

static uint32_t allocate_surface(const message_t *request) {
    uint32_t width = request->data1;
    uint32_t outer_height = request->data2;
    if (!width || width > framebuffer.width || outer_height <= TITLE_BAR_HEIGHT ||
        outer_height > framebuffer.height || surface_for_owner(request->sender_pid) ||
        surface_count == MAX_SURFACES)
        return 0;

    uint32_t height = outer_height - TITLE_BAR_HEIGHT;
    uint64_t bytes = (uint64_t)width * height * sizeof(uint32_t);
    if (bytes > surface_capacity)
        return 0;

    uint32_t position = surface_count;
    Surface *focused = focused_surface();
    if (focused) {
        for (position = 0; stack[position] != focused; ++position) {}
    }
    for (uint32_t i = 0; i < MAX_SURFACES; ++i) {
        Surface *surface = &surfaces[i];
        if (surface->owner_pid)
            continue;
        if (!reserve_pixels(surface))
            return 0;
        memset(surface->pixels, 0, surface_capacity);
        surface->owner_pid = request->sender_pid;
        surface->id = i + 1;
        surface->x = slot_position(framebuffer.width - width, i);
        surface->y = slot_position(framebuffer.height - height, i);
        surface->width = width;
        surface->height = height;
        surface->bytes = (uint32_t)bytes;
        surface->ready = false;
        surface->presented = false;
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
    uint32_t id = allocate_surface(request);
    message_t reply = {.type = id ? MSG_WIN_CREATED : MSG_ERROR, .data1 = id};
    qk_sys_ipc_send(request->sender_pid, &reply);
}

static void map_surface(const message_t *request) {
    message_t reply = {.type = MSG_ERROR};
    Surface *surface = surface_for_owner(request->sender_pid);
    if (surface && request->data1 == surface->id) {
        uint32_t address = (uint32_t)(uintptr_t)surface->pixels;
        if (qk_grant_shared_buffer(surface->owner_pid, surface->id, address, surface->bytes) == 0) {
            reply.type = MSG_WIN_BUFFER_INFO;
            reply.data1 = surface->bytes;
            reply.data2 = surface->width;
            reply.data3 = surface->height;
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
        if (surface->presented && x >= surface->x && x - surface->x < surface->width &&
            y >= surface->y && y - surface->y < surface->height)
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
    event.y += TITLE_BAR_HEIGHT - (int)surface->y;
    message->data1 = event.type;
    message->data2 = (uint32_t)event.x;
    message->data3 = (uint32_t)event.y;
    memcpy(message->payload, &event, sizeof(event));
    qk_sys_ipc_send(surface->owner_pid, message);
}

static bool handle_move_gesture(Surface *target, Event event) {
    bool left_press = event.type == EVENT_MOUSE_DOWN && event.button == MOUSE_BTN_LEFT;
    if (left_press) {
        wm_drag.active = false;
        wm_drag.surface = 0;
        if (!target || pointer_grab || !(event.modifiers & KEY_MOD_ALT))
            return false;
        wm_drag.active = true;
        if (wm_pid < 0)
            return true;
        if (++wm_drag.token == 0)
            ++wm_drag.token;
        message_t begin = {.type = MSG_WM_DRAG_BEGIN, .data1 = wm_drag.token,
                           .data2 = target->x, .data3 = target->y};
        memcpy(begin.payload, &event, sizeof(event));
        if (qk_sys_ipc_send(wm_pid, &begin) != 0)
            return true;
        raise_surface(target);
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

static void move_surface(const message_t *request) {
    if (request->sender_pid != wm_pid)
        return;
    message_t reply = {.type = MSG_ERROR};
    Surface *surface = wm_drag.surface;
    if (surface && surface->presented && request->data1 == wm_drag.token) {
        uint32_t x = clamp_position((int32_t)request->data2, framebuffer.width - surface->width);
        uint32_t y = clamp_position((int32_t)request->data3, framebuffer.height - surface->height);
        if (surface->x != x || surface->y != y) {
            surface->x = x;
            surface->y = y;
            repaint_pending = true;
        }
        if (request->payload[0] && !wm_drag.active)
            wm_drag.surface = 0;
        reply.type = MSG_OK;
    }
    qk_sys_ipc_send(wm_pid, &reply);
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

    Surface *target = pointer_grab ? pointer_grab : surface_at_pointer();
    if (handle_move_gesture(target, event))
        return;
    if (!target)
        return;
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
        target = surface_at_pointer();
    }
    if (target)
        send_pointer_event(target, message, event);
}

static void handle_message(message_t *message) {
    if (message->type == MSG_PROCESS_TERMINATED && message->sender_pid == 0) {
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
    case MSG_WIN_DIRTY:
        surface = surface_for_owner(message->sender_pid);
        if (surface && has_mapping(surface)) {
            surface->ready = true;
            repaint_pending = true;
        }
        break;
    case MSG_KEY_EVENT:
        surface = focused_surface();
        if (surface && message->sender_pid == qk_get_server_pid(QK_SERVER_INPUT))
            qk_sys_ipc_send(surface->owner_pid, message);
        break;
    case MSG_MOUSE_EVENT:
        if (message->sender_pid == qk_get_server_pid(QK_SERVER_INPUT))
            handle_pointer(message);
        break;
    case MSG_WM_MOVE:
        move_surface(message);
        break;
    case MSG_CLIP_GET:
        if (surface_for_owner(message->sender_pid)) {
            message_t reply = {.type = MSG_CLIP_DATA};
            qk_sys_ipc_send(message->sender_pid, &reply);
        }
        break;
    }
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
    bool full_batch = received == RECEIVE_BATCH_SIZE && surface_count > 0;
    if (repaint_pending || full_batch) {
        repaint_pending = false;
        paint(full_batch);
    }
}

int main(void) {
    if (qk_map_framebuffer(&framebuffer) != 0 || !framebuffer.buffer ||
        framebuffer.bpp != 32 || !framebuffer.width || !framebuffer.height ||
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
    load_cursor();
    paint(false);
    for (;;)
        receive_batch();
}
