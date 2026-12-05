#pragma once
#include <stdint.h>
#include "multiboot.h"

void serial_init(void);
void serial_putc(char c);

void vga_init(void);
void vga_putc(char c);

int fb_init(const struct multiboot_info *mb);    /* 0 on success */
int fb_setup(void *addr, uint32_t width, uint32_t height, uint32_t pitch, uint32_t bpp);
int fb_active(void);
void fb_putc(char c);
void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb);
void fb_test_pattern(void);
int bochs_vbe_init(uint32_t width, uint32_t height); /* 0 on success */
int virtio_gpu_init(void);                       /* 0 on success */
void virtio_gpu_flush(void);
int intel_gpu_init(void);                        /* 0 on success */
void fb_set_flush(void (*fn)(void));
void fb_flush(void);                             /* push pixels to the screen */

void timer_init(uint32_t hz);
uint32_t timer_ticks(void);

void keyboard_init(void);
char keyboard_getchar(void);                     /* 0 if nothing waiting */

extern const uint8_t font5x7[95][5];
