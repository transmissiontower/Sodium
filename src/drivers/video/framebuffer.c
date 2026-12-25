#include "drivers/video/framebuffer.h"
#include "stdint.h"
#include "stdlib.h"
#include "kernel/mm/memory.h"
#include "kernel/lib/util.h"
#include "drivers/video/console_font.h"
#include "arch/aarch64/platform.h"
uint32_t *fb_ptr = 0;
uint8_t *back_buffer = 0;
uint32_t fb_width = 0;
uint32_t fb_height = 0;
uint32_t fb_pitch = 0;
uint32_t fb_bpp = 0;
uint32_t fb_size_bytes = 0;
uint32_t fb_phy_addr = 0;
void drv_fb_init(const boot_info_t *boot_info) {
    fb_width = boot_info->framebuffer_width;
    fb_height = boot_info->framebuffer_height;
    fb_pitch = boot_info->framebuffer_pitch;
    fb_bpp = boot_info->framebuffer_bpp;
    if (fb_pitch == 0) {
        fb_pitch = fb_width * (fb_bpp / 8);
    }
    fb_phy_addr = boot_info->framebuffer_addr;
    fb_size_bytes = fb_height * fb_pitch;
    fb_ptr = (uint32_t *)arm_ram_virt(fb_phy_addr);
    if (back_buffer == 0) {
        back_buffer = (uint8_t *)fb_ptr;
        memset(back_buffer, 0, fb_size_bytes);
    }
}
void put_pixel(int x, int y, uint32_t color) {
    if (x >= 0 && x < (int)fb_width && y >= 0 && y < (int)fb_height) {
        *(uint32_t *)(back_buffer + (y * fb_pitch) + (x * 4)) = color;
    }
}
static uint32_t get_pixel(int x, int y) {
    if (x < 0 || x >= (int)fb_width || y < 0 || y >= (int)fb_height)
        return 0;
    uint32_t offset = (y * fb_pitch) + (x * 4);
    return *(uint32_t *)(back_buffer + offset);
}
void put_pixel_AA(int x, int y, uint32_t color, uint8_t alpha) {
    if (x < 0 || x >= (int)fb_width || y < 0 || y >= (int)fb_height)
        return;
    uint32_t bg = get_pixel(x, y);
    uint32_t final_color = blend_colors(color, bg, alpha);
    put_pixel(x, y, final_color);
}
void rect_fill(int x, int y, int w, int h, uint32_t color) {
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
    if (w <= 0 || h <= 0)
        return;
    if (x >= (int)fb_width || y >= (int)fb_height)
        return;
    if ((int64_t)x + w > fb_width)
        w = (int)fb_width - x;
    if ((int64_t)y + h > fb_height)
        h = (int)fb_height - y;
    for (int i = 0; i < h; i++) {
        uint32_t offset = ((y + i) * fb_pitch) + (x * 4);
        memset32(back_buffer + offset, color, w);
    }
}
void clear_screen(uint32_t color) {
    if (!back_buffer)
        return;
    memset32(back_buffer, color, fb_width * fb_height);
}
void drv_fb_swap_buffers() {
    if (!fb_ptr || !back_buffer)
        return;
    for (uint32_t y = 0; y < fb_height; y++) {
        uint8_t *dest = (uint8_t *)fb_ptr + (y * fb_pitch);
        uint8_t *src = (uint8_t *)back_buffer + (y * fb_pitch);
        memcpy(dest, src, fb_width * 4);
    }
    virtio_gpu_flush();
}
static void char_draw(int x, int y, char c, uint32_t color, uint32_t bgcolor) {
    if (c == 0)
        return;
    const uint8_t *glyph = &font[(int)(unsigned char)c * 16];
    for (int row = 0; row < 16; row++) {
        uint8_t data = glyph[row];
        for (int col = 0; col < 8; col++) {
            if ((data >> (7 - col)) & 1)
                put_pixel(x + col, y + row, color);
            else
                put_pixel(x + col, y + row, bgcolor);
        }
    }
}
void string_draw(int x, int y, const char *str, uint32_t color, uint32_t bgcolor) {
    while (*str) {
        char_draw(x, y, *str++, color, bgcolor);
        x += 8;
    }
}
