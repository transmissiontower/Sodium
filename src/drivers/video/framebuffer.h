#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H
#include "kernel/core/bootinfo.h"
#include "stdint.h"
#define COLOR_BLACK 0x00000000
#define COLOR_WHITE 0x00FFFFFF
#define COLOR_RED 0x00FF0000
#define COLOR_GREEN 0x0000FF00
#define COLOR_BLUE 0x000000FF
#define COLOR_ORANGE 0xEC5800
#define RGB(r, g, b) (((r) << 16) | ((g) << 8) | (b))
extern uint32_t *fb_ptr;
extern uint8_t *back_buffer;
extern uint32_t fb_width;
extern uint32_t fb_height;
extern uint32_t fb_bpp;
extern uint32_t fb_pitch;
extern uint32_t fb_phy_addr;
extern uint32_t fb_size_bytes;
void drv_fb_init(const boot_info_t *boot_info);
void drv_fb_swap_buffers();
void put_pixel(int x, int y, uint32_t color);
void put_pixel_AA(int x, int y, uint32_t color, uint8_t alpha);
void rect_fill(int x, int y, int w, int h, uint32_t color);
void string_draw(int x, int y, const char *str, uint32_t color, uint32_t bgcolor);
void clear_screen(uint32_t color);
#endif
