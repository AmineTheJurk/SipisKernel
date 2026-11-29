/* PS/2 keyboard, scancode set 1, US layout */
#include "drivers.h"
#include "interrupts.h"
#include "io.h"

static const char normal[58] =
    "\0\0331234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char shifted[58] =
    "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";

static volatile char buf[64];
static volatile uint32_t head, tail;
static int shift;

static void on_key(void)
{
    uint8_t sc = inb(0x60);

    if (sc == 0x2A || sc == 0x36) {
        shift = 1;
        return;
    }
    if (sc == 0xAA || sc == 0xB6) {
        shift = 0;
        return;
    }
    if (sc >= sizeof(normal))
        return;                 /* key releases and unmapped keys */

    char c = shift ? shifted[sc] : normal[sc];
    if (c && c != '\033' && c != '\t' && head - tail < sizeof(buf)) {
        buf[head % sizeof(buf)] = c;
        head++;
    }
}

char keyboard_getchar(void)
{
    if (head == tail)
        return 0;
    char c = buf[tail % sizeof(buf)];
    tail++;
    return c;
}

void keyboard_init(void)
{
    while (inb(0x64) & 1)       /* drop stale bytes */
        inb(0x60);
    irq_install(1, on_key);
}
