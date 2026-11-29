/* Sends text to whichever outputs were configured */
#include "drivers.h"
#include "kernel.h"

void console_init(void)
{
#ifdef CONFIG_SERIAL
    serial_init();
#endif
#ifdef CONFIG_VGA_TEXT
    vga_init();
#endif
}

void console_putc(char c)
{
    (void)c;
#ifdef CONFIG_SERIAL
    serial_putc(c);
#endif
#ifdef CONFIG_FRAMEBUFFER
    if (fb_active()) {
        fb_putc(c);
        return;                 /* text mode is not visible in graphics */
    }
#endif
#ifdef CONFIG_VGA_TEXT
    vga_putc(c);
#endif
}

void console_write(const char *s)
{
    while (*s)
        console_putc(*s++);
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
