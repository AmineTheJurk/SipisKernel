#pragma once
#include <stdint.h>

#define MULTIBOOT_BOOT_MAGIC 0x2BADB002
#define MB_INFO_MEM   (1u << 0)
#define MB_INFO_MODS  (1u << 3)
#define MB_INFO_FB    (1u << 12)

struct multiboot_info {
    uint32_t flags;
    uint32_t mem_lower, mem_upper;
    uint32_t boot_device, cmdline;
    uint32_t mods_count, mods_addr;
    uint32_t syms[4];
    uint32_t mmap_length, mmap_addr;
    uint32_t drives_length, drives_addr;
    uint32_t config_table, boot_loader_name, apm_table;
    uint32_t vbe_control_info, vbe_mode_info;
    uint16_t vbe_mode, vbe_interface_seg, vbe_interface_off, vbe_interface_len;
    uint64_t fb_addr;
    uint32_t fb_pitch, fb_width, fb_height;
    uint8_t fb_bpp, fb_type;
} __attribute__((packed));

struct multiboot_module {
    uint32_t start, end, string, reserved;
};
