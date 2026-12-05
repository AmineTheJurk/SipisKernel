/* Sends text to serial and to the screen */
#include "drivers.h"
#include "kernel.h"

void console_init(void)
{
    serial_init();
    vga_init();
}

void console_putc(char c)
{
    (void)c;
    serial_putc(c);
#ifdef CONFIG_FRAMEBUFFER
    if (fb_active()) {
        fb_putc(c);
        return;                 /* text mode is not visible in graphics */
    }
#endif
    vga_putc(c);
}

void console_write(const char *s)
{
    while (*s)
        console_putc(*s++);
#ifdef CONFIG_FRAMEBUFFER
    fb_flush();
#endif
}

void console_dec(uint32_t v)
{
    char buf[11];
    int i = sizeof(buf) - 1;
    buf[i] = '\0';
    do {
        buf[--i] = '0' + v % 10;
        v /= 10;
    } while (v);
    console_write(&buf[i]);
}

void console_hex(uint32_t v)
{
    console_write("0x");
    for (int shift = 28; shift >= 0; shift -= 4)
        console_putc("0123456789ABCDEF"[(v >> shift) & 0xF]);
}
