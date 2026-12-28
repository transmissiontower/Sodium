#ifndef DISPLAY_FRAME_H
#define DISPLAY_FRAME_H

#include "user/libui/window.h"

typedef enum { FRAME_NONE, FRAME_CLOSE, FRAME_MAXIMIZE, FRAME_MINIMIZE } FrameButton;

typedef struct {
    uint32_t x, y, width, height;
} FrameRect;

bool frame_resize_corner(int x, int y, int width, int height);
FrameRect frame_resize(FrameRect frame, int32_t dx, int32_t dy, FrameRect area);
void frame_init(void);
FrameButton frame_button_at(int x, int y);
void frame_draw(gfx_context_t *frame, const uint32_t *pixels, const char *title,
                WindowHeader header, bool focused, FrameButton hover, FrameButton pressed);

#endif
