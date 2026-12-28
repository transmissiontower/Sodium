#ifndef SODIUM_INPUT_H
#define SODIUM_INPUT_H

#include "stdint.h"

/* Event types and codes defined by the Linux input protocol used by virtio-input. */
enum {
    EV_SYN = 0,
    EV_KEY = 1,
    EV_REL = 2,
    EV_ABS = 3,
};

enum {
    SYN_REPORT = 0,
    SYN_DROPPED = 3,
    REL_X = 0,
    REL_Y = 1,
    REL_WHEEL = 8,
    ABS_X = 0,
    ABS_Y = 1,
};

enum {
    KEY_ESC = 1,
    KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,
    KEY_MINUS, KEY_EQUAL, KEY_BACKSPACE, KEY_TAB,
    KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U, KEY_I, KEY_O, KEY_P,
    KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_ENTER, KEY_LEFTCTRL,
    KEY_A, KEY_S, KEY_D, KEY_F, KEY_G, KEY_H, KEY_J, KEY_K, KEY_L,
    KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE, KEY_LEFTSHIFT, KEY_BACKSLASH,
    KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M,
    KEY_COMMA, KEY_DOT, KEY_SLASH, KEY_RIGHTSHIFT, KEY_KPASTERISK,
    KEY_LEFTALT, KEY_SPACE, KEY_CAPSLOCK,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10,
    KEY_F11 = 87, KEY_F12,
    KEY_KPENTER = 96, KEY_RIGHTCTRL, KEY_KPSLASH,
    KEY_RIGHTALT = 100,
    KEY_HOME = 102, KEY_UP, KEY_PAGEUP, KEY_LEFT, KEY_RIGHT, KEY_END,
    KEY_DOWN, KEY_PAGEDOWN, KEY_INSERT, KEY_DELETE,
    BTN_LEFT = 0x110, BTN_RIGHT, BTN_MIDDLE,
    KEY_MAX = 0x2ff,
};

enum {
    KEY_MOD_SHIFT = 1 << 0,
    KEY_MOD_CTRL = 1 << 1,
    KEY_MOD_ALT = 1 << 2,
    KEY_MOD_CAPS = 1 << 3,
};

#define INPUT_READ_MAX 32
#define INPUT_ABS_MAX 65535

/* EV_ABS positions are normalized to [0, INPUT_ABS_MAX] using device-provided bounds. */
typedef struct {
    uint16_t type;
    uint16_t code;
    int32_t value;
} input_event_t;

#endif
