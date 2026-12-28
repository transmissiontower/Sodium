#ifndef DISPLAY_FRAME_H
#define DISPLAY_FRAME_H

#include "user/libui/window.h"

typedef enum { FRAME_NONE, FRAME_CLOSE, FRAME_MAXIMIZE, FRAME_MINIMIZE } FrameButton;

enum {
    FRAME_LEFT = 1,
    FRAME_RIGHT = 2,
    FRAME_TOP = 4,
    FRAME_BOTTOM = 8,
};

typedef struct {
    uint32_t x, y, width, height;
} FrameRect;

unsigned frame_resize_edges(int x, int y, int width, int height);
FrameRect frame_resize(FrameRect frame, unsigned edges, int32_t dx, int32_t dy, FrameRect area);
void frame_init(void);
FrameButton frame_button_at(int x, int y);
void frame_draw(gfx_context_t *frame, const uint32_t *pixels, const char *title,
                WindowHeader header, bool focused, FrameButton hover, FrameButton pressed);

#endif
