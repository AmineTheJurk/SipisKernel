/* 16550 UART on COM1, 38400 8N1 */
#include "drivers.h"
#include "io.h"

#define COM1 0x3F8

void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x03);
}

static void put_raw(char c)
{
    /* Bounded wait so a missing port cannot hang the kernel. */
    for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
        ;
    outb(COM1, c);
}

void serial_putc(char c)
{
    if (c == '\n')
        put_raw('\r');
    if (c == '\b') {
        put_raw('\b');
        put_raw(' ');
    }
    put_raw(c);
}
