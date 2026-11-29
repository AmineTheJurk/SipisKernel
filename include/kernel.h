#pragma once
#include <stddef.h>
#include <stdint.h>
#include "generated/config.h"

void gdt_init(void);

void console_init(void);
void console_putc(char c);
void console_write(const char *s);
void console_dec(uint32_t v);
void console_hex(uint32_t v);

void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
