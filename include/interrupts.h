#pragma once
#include <stdint.h>

struct regs {
    uint32_t es, ds;
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;
    uint32_t vector, error;
    uint32_t eip, cs, eflags;
};

typedef void (*irq_fn)(void);

void idt_init(void);
void irq_install(int irq, irq_fn fn);
