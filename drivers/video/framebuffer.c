/* Linear framebuffer (24 or 32 bpp, assumed 0xRRGGBB) with a text console */
#include "drivers.h"
#include "kernel.h"

#define SCALE 2
#define CELL_W (6 * SCALE)
#define CELL_H (9 * SCALE)
#define FG 0xE0E0E0
#define BG 0x101820

static void (*flush_hook)(void);
static uint8_t *fb;
static uint32_t width, height, pitch, bytes_pp;
static uint32_t cx, cy, top;     /* cursor in pixels; top of the text area */

void fb_set_flush(void (*fn)(void)) { flush_hook = fn; }

void fb_flush(void)
{
    if (flush_hook)
        flush_hook();
}

int fb_active(void)
{
    return fb != NULL;
}

static void put_pixel(uint32_t x, uint32_t y, uint32_t rgb)
{
    uint8_t *p = fb + y * pitch + x * bytes_pp;
    if (bytes_pp == 4) {
        *(volatile uint32_t *)p = rgb;
    } else {
        p[0] = rgb;
        p[1] = rgb >> 8;
        p[2] = rgb >> 16;
    }
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb)
{
    if (!fb || x >= width || y >= height)
        return;
    if (w > width - x)
        w = width - x;
    if (h > height - y)
        h = height - y;
    for (uint32_t j = 0; j < h; j++)
        for (uint32_t i = 0; i < w; i++)
            put_pixel(x + i, y + j, rgb);
}

int fb_setup(void *addr, uint32_t w, uint32_t h, uint32_t p, uint32_t bpp)
{
    if (!addr || (bpp != 24 && bpp != 32) || w < CELL_W || h < 4 * CELL_H)
        return -1;
    fb = addr;
    width = w;
    height = h;
    pitch = p;
    bytes_pp = bpp / 8;
    cx = cy = top = 0;
    fb_fill_rect(0, 0, width, height, BG);
    return 0;
}

int fb_init(const struct multiboot_info *mb)
{
    /* 1) A graphics mode already set by the bootloader (e.g. GRUB). */
    if ((mb->flags & MB_INFO_FB) && mb->fb_type == 1 && !(mb->fb_addr >> 32) &&
        fb_setup((void *)(uint32_t)mb->fb_addr, mb->fb_width, mb->fb_height,
                 mb->fb_pitch, mb->fb_bpp) == 0)
        return 0;
#ifdef CONFIG_FB_BOCHS
    /* 2) QEMU's -kernel loader sets no mode, so program the adapter. */
    if (bochs_vbe_init(800, 600) == 0)
        return 0;
#endif
#ifdef CONFIG_FB_VIRTIOGPU
    if (virtio_gpu_init() == 0)
        return 0;
#endif
#ifdef CONFIG_FB_INTEL
    if (intel_gpu_init() == 0)
        return 0;
#endif
    return -1;
}

void fb_test_pattern(void)
{
    static const uint32_t colors[8] = {
        0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00,
        0xFF00FF, 0xFF0000, 0x0000FF, 0x000000
    };
    for (uint32_t i = 0; i < 8; i++)
        fb_fill_rect(i * (width / 8), 0, width / 8, 40, colors[i]);
    top = cy = 48;
}

static void draw_char(uint32_t x, uint32_t y, char c)
{
    if (c < 32 || c > 126)
        c = '?';
    const uint8_t *glyph = font5x7[c - 32];
    fb_fill_rect(x, y, CELL_W, CELL_H, BG);
    for (int gx = 0; gx < 5; gx++)          /* one byte per column */
        for (int gy = 0; gy < 8; gy++)      /* bit 0 is the top row */
            if (glyph[gx] & (1 << gy))
                fb_fill_rect(x + gx * SCALE, y + gy * SCALE, SCALE, SCALE, FG);
}

static void newline(void)
{
    cx = 0;
    cy += CELL_H;
    if (cy + CELL_H <= height)
        return;
    memmove(fb + top * pitch, fb + (top + CELL_H) * pitch,
            (height - top - CELL_H) * pitch);
    cy -= CELL_H;
    fb_fill_rect(0, cy, width, height - cy, BG);
}

void fb_putc(char c)
{
    if (!fb)
        return;
    if (c == '\n') {
        newline();
    } else if (c == '\b') {
        if (cx >= CELL_W) {
            cx -= CELL_W;
            fb_fill_rect(cx, cy, CELL_W, CELL_H, BG);
        }
    } else {
        if (cx + CELL_W > width)
            newline();
        draw_char(cx, cy, c);
        cx += CELL_W;
    }
}
