/* 80x25 VGA text mode */
#include "drivers.h"
#include "io.h"
#include "kernel.h"

#define COLS 80
#define ROWS 25
#define ATTR 0x0700

static uint16_t *const screen = (uint16_t *)0xB8000;
static int row, col;

static void move_cursor(void)
{
    uint16_t pos = row * COLS + col;
    outb(0x3D4, 14); outb(0x3D5, pos >> 8);
    outb(0x3D4, 15); outb(0x3D5, pos & 0xFF);
}

void vga_init(void)
{
    for (int i = 0; i < COLS * ROWS; i++)
        screen[i] = ATTR | ' ';
    row = col = 0;
    move_cursor();
}

void vga_putc(char c)
{
    if (c == '\n') {
        col = 0;
        row++;
    } else if (c == '\b') {
        if (col > 0)
            screen[row * COLS + --col] = ATTR | ' ';
    } else {
        screen[row * COLS + col] = ATTR | (uint8_t)c;
        if (++col == COLS) {
            col = 0;
            row++;
        }
    }
    if (row == ROWS) {
        memmove(screen, screen + COLS, (ROWS - 1) * COLS * 2);
        for (int i = 0; i < COLS; i++)
            screen[(ROWS - 1) * COLS + i] = ATTR | ' ';
        row = ROWS - 1;
    }
    move_cursor();
}
