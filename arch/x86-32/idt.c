/* Interrupt descriptor table, 8259 PIC and dispatch */
#include <stdint.h>
#include "interrupts.h"
#include "io.h"
#include "kernel.h"

struct idt_entry {
    uint16_t off_low, selector;
    uint8_t zero, flags;
    uint16_t off_high;
} __attribute__((packed));

extern const uint32_t isr_table[48];
static struct idt_entry idt[256];
static irq_fn handlers[16];

static void pic_init(void)
{
    outb(0x20, 0x11); io_wait();
    outb(0xA0, 0x11); io_wait();
    outb(0x21, 32);   io_wait();    /* IRQ 0-7  -> vectors 32-39 */
    outb(0xA1, 40);   io_wait();    /* IRQ 8-15 -> vectors 40-47 */
    outb(0x21, 4);    io_wait();
    outb(0xA1, 2);    io_wait();
    outb(0x21, 1);    io_wait();
    outb(0xA1, 1);    io_wait();
    outb(0x21, 0xFB);               /* mask all but the cascade line */
    outb(0xA1, 0xFF);
}

void irq_install(int irq, irq_fn fn)
{
    uint16_t port = irq < 8 ? 0x21 : 0xA1;
    handlers[irq] = fn;
    outb(port, inb(port) & ~(1 << (irq & 7)));
}

void isr_handler(struct regs *r)
{
    if (r->vector < 32) {
        console_write("\nKERNEL PANIC: CPU exception ");
        console_dec(r->vector);
        console_write(" error ");
        console_hex(r->error);
        console_write(" at EIP ");
        console_hex(r->eip);
        console_write("\n");
        for (;;)
            __asm__ volatile("cli; hlt");
    }

    int irq = r->vector - 32;

    /* Spurious IRQ 7/15: no in-service bit, so no EOI for that PIC. */
    if (irq == 7 || irq == 15) {
        uint16_t cmd = irq == 7 ? 0x20 : 0xA0;
        outb(cmd, 0x0B);
        if (!(inb(cmd) & 0x80)) {
            if (irq == 15)
                outb(0x20, 0x20);
            return;
        }
    }

    if (handlers[irq])
        handlers[irq]();
    if (irq >= 8)
        outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

void idt_init(void)
{
    for (int i = 0; i < 48; i++) {
        idt[i].off_low = isr_table[i] & 0xFFFF;
        idt[i].selector = 0x08;
        idt[i].flags = 0x8E;        /* present, ring 0, interrupt gate */
        idt[i].off_high = isr_table[i] >> 16;
    }

    struct { uint16_t limit; uint32_t base; } __attribute__((packed)) idtr = {
        sizeof(idt) - 1, (uint32_t)idt
    };
    __asm__ volatile("lidt %0" : : "m"(idtr));
    pic_init();
}
