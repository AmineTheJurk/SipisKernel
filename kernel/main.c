#include "kernel.h"
#include "drivers.h"
#include "interrupts.h"
#include "multiboot.h"
#ifdef CONFIG_ETH
#include "net.h"
#endif
#include "elf.h"
#include "sipis_api.h"
#ifdef CONFIG_FS
#include "vfs.h"
#endif

#define VERSION "0.1"

#define PROGRAM_BASE 0x400000u
#define MAX_MODULES  8

static const struct sipis_api api = { SIPIS_API_VERSION, console_write, console_dec };

static void run_modules(const struct multiboot_info *mb)
{
    if (!(mb->flags & MB_INFO_MODS) || !mb->mods_count) {
        console_write("ELF: no boot modules to run\n");
        return;
    }
    if (!(mb->flags & MB_INFO_MEM) || mb->mods_count > MAX_MODULES) {
        console_write("ELF: no memory info or too many modules\n");
        return;
    }

    /* Copy the module list so a loaded program cannot overwrite it. */
    uint32_t count = mb->mods_count;
    struct multiboot_module mods[MAX_MODULES];
    struct elf_range used[MAX_MODULES];
    memcpy(mods, (const void *)mb->mods_addr, count * sizeof(mods[0]));
    for (uint32_t i = 0; i < count; i++) {
        used[i].start = mods[i].start;
        used[i].end = mods[i].end;
    }

    /* mem_upper is in KiB, counted from 1 MiB. */
    uint32_t kib = mb->mem_upper;
    if (kib > 0x3F0000)
        kib = 0x3F0000;
    struct elf_range area = { PROGRAM_BASE, 0x100000 + kib * 1024 };

    for (uint32_t i = 0; i < count; i++) {
        uint32_t entry;
#if defined(CONFIG_FS) && defined(CONFIG_FS_EXT2)
        if (fs_is_image(mods[i].start, mods[i].end)) {
            console_write("ELF: module ");
            console_dec(i);
            console_write(" is a disk image, not a program\n");
            continue;
        }
#endif
        const char *err = elf_load((const void *)mods[i].start,
                                   mods[i].end - mods[i].start,
                                   area, used, count, &entry);
        console_write("ELF: module ");
        console_dec(i);
        if (err) {
            console_write(" rejected: ");
            console_write(err);
            console_write("\n");
            continue;
        }
        console_write(" loaded, entry ");
        console_hex(entry);
        console_write("\n");
        int code = ((sipis_entry_fn)entry)(&api);
        console_write("ELF: program returned ");
        console_dec((uint32_t)code);
        console_write("\n");
    }
}

void kmain(uint32_t magic, const struct multiboot_info *mb)
{
    console_init();
    gdt_init();
    idt_init();

    if (magic != MULTIBOOT_BOOT_MAGIC) {
        console_write("SipisKernel: not started by a Multiboot loader\n");
        return;
    }

#ifdef CONFIG_FRAMEBUFFER
    int have_fb = fb_init(mb) == 0;
#ifdef CONFIG_FB_TEST
    if (have_fb)
        fb_test_pattern();
#endif
#endif

    console_write("SipisKernel " VERSION " (x86 32-bit)\n");
#ifdef CONFIG_FRAMEBUFFER
    console_write(have_fb ? "Framebuffer: ready\n" : "Framebuffer: not available\n");
#endif
    if (mb->flags & MB_INFO_MEM) {
        console_write("Memory above 1 MiB: ");
        console_dec(mb->mem_upper / 1024);
        console_write(" MiB\n");
    }

    timer_init(100);
    keyboard_init();
    __asm__ volatile("sti");

#ifdef CONFIG_FS
    fs_boot(mb, "SipisKernel");
#endif

#ifdef CONFIG_ETH
    net_init();
#endif

    run_modules(mb);

    console_write("Keyboard echo ready. Type something:\n");
    for (;;) {
        char c;
        while ((c = keyboard_getchar()))
            console_putc(c);
#ifdef CONFIG_FRAMEBUFFER
        fb_flush();
#endif
        __asm__ volatile("hlt");
    }
}
