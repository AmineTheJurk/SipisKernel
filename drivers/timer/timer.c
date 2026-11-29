/* 8253/8254 programmable interval timer */
#include "drivers.h"
#include "interrupts.h"
#include "io.h"

static volatile uint32_t ticks;

static void tick(void)
{
    ticks++;
}

uint32_t timer_ticks(void)
{
    return ticks;
}

void timer_init(uint32_t hz)
{
    uint32_t div = 1193182 / hz;
    outb(0x43, 0x36);
    outb(0x40, div & 0xFF);
    outb(0x40, div >> 8);
    irq_install(0, tick);
}
