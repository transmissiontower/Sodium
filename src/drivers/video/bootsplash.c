#include "drivers/video/bootsplash.h"
#include "drivers/video/framebuffer.h"
#include "drivers/video/bmp.h"

extern uint8_t _mod_logo_start[];

void draw_boot_splash(void) {
    uint8_t *logo_data = _mod_logo_start;
    BITMAPINFOHEADER *info = (BITMAPINFOHEADER *)(logo_data + sizeof(BITMAPFILEHEADER));
    int bar_w = 200, bar_h = 2, gap = 70;
    int scaled_w = info->bi_width, scaled_h = info->bi_height;
    int logo_x = (fb_width - scaled_w) / 2, logo_y = (fb_height - (scaled_h + gap + bar_h)) / 2;
    int bar_x = (fb_width - bar_w) / 2, bar_y = logo_y + scaled_h + gap;
    for (int i = 0; i <= 100; i++) {
        clear_screen(COLOR_BLACK);
        draw_bmp(logo_data, logo_x, logo_y);
        rect_fill(bar_x, bar_y, bar_w, bar_h, 0x1A1A1A);
        rect_fill(bar_x, bar_y, (bar_w * i) / 100, bar_h, COLOR_WHITE);
        drv_fb_swap_buffers();
        int delay_multiplier = (i == 20 || i == 50 || i == 80) ? 15 : 1;
        for (volatile int d = 0; d < 200000 * delay_multiplier; d++)
            asm volatile("nop" ::: "memory");
    }
}
