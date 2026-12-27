#include "user/libc/libapi.h"
#include "user/libui/gfx.h"
#include "user/libui/window.h"
#include "stdbool.h"
#include "string.h"

#define PAGE_BYTES 4096u
#define MAX_SURFACE_BYTES (16u * 1024 * 1024)
#define BACKGROUND_COLOR 0xFF101010u
#define RECEIVE_BATCH_SIZE 32

static fb_info_t framebuffer;
static uint32_t *pixels;
static uint32_t capacity;
static struct {
    int owner_pid;
    uint32_t width;
    uint32_t height;
    uint32_t bytes;
    bool presented;
    bool dirty;
} surface = {.owner_pid = -1};

static void clear_screen(void) {
    gfx_context_t context = {
        framebuffer.buffer, framebuffer.width, framebuffer.height, framebuffer.pitch
    };
    gfx_rect_fill(&context, 0, 0, context.width, context.height, BACKGROUND_COLOR);
    qk_gpu_flush();
}

static void present_surface(void) {
    if (!surface.presented &&
        qk_shared_buffer_installed(surface.owner_pid, 1, (uint32_t)(uintptr_t)pixels) != 1)
        return;
    uint32_t x = (framebuffer.width - surface.width) / 2;
    uint32_t y = (framebuffer.height - surface.height) / 2;
    for (uint32_t row = 0; row < surface.height; ++row) {
        uint8_t *destination = (uint8_t *)framebuffer.buffer +
                               (y + row) * framebuffer.pitch + x * sizeof(*pixels);
        memcpy(destination, pixels + row * surface.width, surface.width * sizeof(*pixels));
    }
    if (qk_gpu_flush() == 0)
        surface.presented = true;
}

static void retire_surface(void) {
    if (qk_retire_shared_buffer((uint32_t)(uintptr_t)pixels) != 0)
        return;
    surface.owner_pid = -1;
    surface.presented = false;
    surface.dirty = false;
    clear_screen();
}

static void reap_missing_owner(void) {
    if (surface.owner_pid < 0)
        return;
    if (surface.presented) {
        if (qk_shared_buffer_installed(surface.owner_pid, 1, (uint32_t)(uintptr_t)pixels) == 0)
            retire_surface();
        return;
    }
    static process_info_t processes[256];
    int count = qk_get_procs(processes, (int)(sizeof(processes) / sizeof(processes[0])));
    if (count < 0 || count == (int)(sizeof(processes) / sizeof(processes[0])))
        return;
    for (int i = 0; i < count; ++i) {
        if (processes[i].pid == surface.owner_pid && processes[i].state != PROCESS_ZOMBIE)
            return;
    }
    retire_surface();
}

static int reserve_pixels(uint32_t bytes) {
    uint32_t rounded = (bytes + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
    if (rounded <= capacity)
        return 0;

    int end = qk_sbrk(0);
    if (end < 0)
        return -1;
    uint32_t address = ((uint32_t)end + PAGE_BYTES - 1) & ~(PAGE_BYTES - 1);
    if (pixels && address != (uint32_t)(uintptr_t)pixels + capacity)
        return -1;
    if (qk_sbrk(address - (uint32_t)end + rounded - capacity) != end)
        return -1;
    if (!pixels)
        pixels = (uint32_t *)(uintptr_t)address;
    capacity = rounded;
    return 0;
}

static void create_surface(const message_t *request) {
    message_t reply = {.type = MSG_ERROR};
    if (surface.owner_pid >= 0)
        reap_missing_owner();

    uint32_t width = request->data1;
    uint32_t outer_height = request->data2;
    if (surface.owner_pid < 0 && width && width <= framebuffer.width &&
        outer_height > TITLE_BAR_HEIGHT && outer_height <= framebuffer.height) {
        uint32_t height = outer_height - TITLE_BAR_HEIGHT;
        uint64_t bytes = (uint64_t)width * height * sizeof(*pixels);
        if (bytes <= MAX_SURFACE_BYTES && reserve_pixels((uint32_t)bytes) == 0) {
            surface.bytes = (uint32_t)bytes;
            memset(pixels, 0, capacity);
            surface.width = width;
            surface.height = height;
            surface.owner_pid = request->sender_pid;
            reply.type = MSG_WIN_CREATED;
            reply.data1 = 1;
        }
    }
    qk_sys_ipc_send(request->sender_pid, &reply);
}

static void map_surface(const message_t *request) {
    message_t reply = {.type = MSG_ERROR};
    uint32_t address = (uint32_t)(uintptr_t)pixels;
    if (request->sender_pid == surface.owner_pid && request->data1 == 1 &&
        qk_grant_shared_buffer(surface.owner_pid, 1, address, surface.bytes) == 0) {
        reply.type = MSG_WIN_BUFFER_INFO;
        reply.data1 = surface.bytes;
        reply.data2 = surface.width;
        reply.data3 = surface.height;
        memcpy(reply.payload, &address, sizeof(address));
    }
    qk_sys_ipc_send(request->sender_pid, &reply);
}

static void handle_message(message_t *message) {
    if (message->type == MSG_PROCESS_TERMINATED && message->sender_pid == 0) {
        if (surface.owner_pid >= 0 && message->data1 == (uint32_t)surface.owner_pid)
            retire_surface();
        return;
    }
    if (message->sender_pid <= 0)
        return;

    switch (message->type) {
    case MSG_WIN_CREATE:
        create_surface(message);
        break;
    case MSG_WIN_MAP_BUFFER:
        map_surface(message);
        break;
    case MSG_WIN_DIRTY:
        if (message->sender_pid == surface.owner_pid)
            surface.dirty = true;
        break;
    case MSG_KEY_EVENT:
        if (surface.presented && message->sender_pid == qk_get_server_pid(QK_SERVER_INPUT))
            qk_sys_ipc_send(surface.owner_pid, message);
        break;
    case MSG_CLIP_GET:
        if (message->sender_pid == surface.owner_pid) {
            message_t reply = {.type = MSG_CLIP_DATA};
            qk_sys_ipc_send(surface.owner_pid, &reply);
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
    reap_missing_owner();
    if (surface.owner_pid >= 0 && (surface.dirty || received == RECEIVE_BATCH_SIZE)) {
        surface.dirty = false;
        present_surface();
    }
}

int main(void) {
    if (qk_map_framebuffer(&framebuffer) != 0 || !framebuffer.buffer ||
        framebuffer.bpp != 32 || !framebuffer.width || !framebuffer.height ||
        framebuffer.width > framebuffer.pitch / sizeof(*pixels))
        return 1;
    clear_screen();
    for (;;)
        receive_batch();
}
