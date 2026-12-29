#include <stdbool.h>
#include "user/runtime/libapi.h"

#define MOUSE_SPEED_MULTIPLIER 2

static int screen_w = 1920;
static int screen_h = 1080;
static int mouse_x;
static int mouse_y;
static bool move_pending;
static bool held_keys[KEY_MAX + 1];
static bool caps_lock;

static void init_mouse_state(void) {
    fb_info_t fb;
    if (qk_display_info(&fb) == 0) {
        if (fb.width > 0)
            screen_w = (int)fb.width;
        if (fb.height > 0)
            screen_h = (int)fb.height;
    }
    mouse_x = screen_w / 2;
    mouse_y = screen_h / 2;
}

static uint32_t keyboard_modifiers(void) {
    uint32_t modifiers = caps_lock ? KEY_MOD_CAPS : 0;
    if (held_keys[KEY_LEFTSHIFT] || held_keys[KEY_RIGHTSHIFT])
        modifiers |= KEY_MOD_SHIFT;
    if (held_keys[KEY_LEFTCTRL] || held_keys[KEY_RIGHTCTRL])
        modifiers |= KEY_MOD_CTRL;
    if (held_keys[KEY_LEFTALT] || held_keys[KEY_RIGHTALT])
        modifiers |= KEY_MOD_ALT;
    return modifiers;
}

static void send_key(int display_pid, uint16_t code, EventType type, uint32_t modifiers) {
    message_t msg = {.type = MSG_KEY_EVENT, .data1 = code, .data2 = modifiers};
    Event *event = (Event *)msg.payload;
    *event = (Event){.type = type, .key = code};
    qk_sys_ipc_send(display_pid, &msg);
}

static void send_mouse(int display_pid, EventType type, uint8_t button, int32_t scroll) {
    message_t msg = {.type = MSG_MOUSE_EVENT, .data1 = type, .data2 = mouse_x, .data3 = mouse_y};
    Event *event = (Event *)msg.payload;
    *event = (Event){.type = type, .x = mouse_x, .y = mouse_y, .button = button,
                     .scroll = scroll, .modifiers = keyboard_modifiers()};
    qk_sys_ipc_send(display_pid, &msg);
}

static void flush_motion(int display_pid) {
    if (move_pending) {
        uint8_t buttons = (held_keys[BTN_LEFT] ? 1 : 0) | (held_keys[BTN_RIGHT] ? 2 : 0) |
                          (held_keys[BTN_MIDDLE] ? 4 : 0);
        send_mouse(display_pid, EVENT_MOUSE_MOVE, buttons, 0);
        move_pending = false;
    }
}

static int bounded_position(int64_t value, int size) {
    if (value < 0)
        return 0;
    if (value >= size)
        return size - 1;
    return (int)value;
}

static void handle_key(int display_pid, uint16_t code, int32_t value) {
    if (code == 0 || code > KEY_MAX || value < 0 || value > 2)
        return;
    if (code >= BTN_LEFT && code <= BTN_MIDDLE) {
        if (value == 2)
            return;
        static const uint8_t buttons[] = {MOUSE_BTN_LEFT, MOUSE_BTN_RIGHT, MOUSE_BTN_MIDDLE};
        flush_motion(display_pid);
        held_keys[code] = value != 0;
        send_mouse(display_pid, value ? EVENT_MOUSE_DOWN : EVENT_MOUSE_UP, buttons[code - BTN_LEFT], 0);
    } else {
        held_keys[code] = value != 0;
        if (code == KEY_CAPSLOCK && value == 1)
            caps_lock = !caps_lock;
        send_key(display_pid, code, value ? EVENT_KEY_PRESS : EVENT_KEY_RELEASE, keyboard_modifiers());
    }
}

static void handle_input(int display_pid, const input_event_t *input) {
    int old_x = mouse_x;
    int old_y = mouse_y;
    switch (input->type) {
    case EV_SYN:
        if (input->code == SYN_REPORT)
            flush_motion(display_pid);
        if (input->code == SYN_DROPPED) {
            for (unsigned code = 1; code <= KEY_MAX; code++) {
                if (held_keys[code])
                    handle_key(display_pid, code, 0);
            }
        }
        break;
    case EV_KEY:
        handle_key(display_pid, input->code, input->value);
        break;
    case EV_REL:
        if (input->code == REL_X)
            mouse_x = bounded_position(mouse_x + (int64_t)input->value * MOUSE_SPEED_MULTIPLIER, screen_w);
        else if (input->code == REL_Y)
            mouse_y = bounded_position(mouse_y + (int64_t)input->value * MOUSE_SPEED_MULTIPLIER, screen_h);
        else if (input->code == REL_WHEEL) {
            flush_motion(display_pid);
            send_mouse(display_pid, EVENT_MOUSE_SCROLL, 0, input->value);
        }
        break;
    case EV_ABS:
        if (input->code == ABS_X)
            mouse_x = (int)((int64_t)input->value * (screen_w - 1) / INPUT_ABS_MAX);
        else if (input->code == ABS_Y)
            mouse_y = (int)((int64_t)input->value * (screen_h - 1) / INPUT_ABS_MAX);
        break;
    }
    if (mouse_x != old_x || mouse_y != old_y)
        move_pending = true;
}

static void process_injected_events(int display_pid) {
    message_t msg;
    while (qk_ipc_recv_nb(&msg) == 0) {
        if (msg.type != MSG_INPUT_INJECT)
            continue;
        Event *event = (Event *)msg.payload;
        if ((event->type == EVENT_KEY_PRESS || event->type == EVENT_KEY_RELEASE) &&
            event->key > 0 && event->key <= KEY_MAX) {
            msg.data1 = event->key;
            msg.data3 = (uint32_t)msg.sender_pid;
            qk_sys_ipc_send(display_pid, &msg);
        }
    }
}

void main(void) {
    init_mouse_state();
    for (;;) {
        int display_pid = qk_get_server_pid(QK_SERVER_DISPLAY);
        if (display_pid < 0) {
            qk_sleep(10);
            continue;
        }
        process_injected_events(display_pid);
        input_event_t events[INPUT_READ_MAX];
        int count = qk_input_read(events, INPUT_READ_MAX);
        for (int i = 0; i < count; i++)
            handle_input(display_pid, &events[i]);
        if (count < INPUT_READ_MAX)
            qk_sleep(10);
        else
            qk_yield();
    }
}
