# SipisKernel

A small 32-bit x86 kernel (Multiboot 1). It is a kernel only: no shell, no user space.

## Build

Needs GNU make and bash, plus:

- **Linux / WSL:** gcc with `-m32` support and GNU binutils.
- **Windows (MSYS2 UCRT64):** Clang and LLD, because the Windows gcc cannot
  produce ELF files. Open the **MSYS2 UCRT64** terminal (not MINGW64) and
  install all dependencies:

      pacman -S --needed git make mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-lld mingw-w64-ucrt-x86_64-qemu

Run `make clean` after switching compilers.

    make newconfig      # Up/Down or J/K, Y enable, N disable, S save, E exit
    make oldconfigfile  # use the existing .configcompile
    make compilenow     # output: arch/x86-32/sipiskernel.elf

`make compilenow` needs a saved `.configcompile`.

## Run

    make run            # needs qemu-system-i386

or by hand:

    make example
    qemu-system-i386 -kernel arch/x86-32/sipiskernel.elf -initrd examples/hello.elf -serial stdio

With GRUB, use `multiboot /sipiskernel.elf` and `module /hello.elf`.
BIOS boot only. Not tested on real hardware.

## ELF support

Each Multiboot module is loaded as a static ELF32 i386 executable. Link programs
at 0x400000 or higher. The entry function receives a `struct sipis_api *`
(see include/sipis_api.h) and returns an int. Programs run in ring 0 with no
protection, so only run code you trust.

## Framebuffer

Uses the mode set by the bootloader if there is one, otherwise the
Bochs/QEMU video adapter at 800x600x32.

## Layout

    arch/x86-32/  boot code, linker script, GDT, IDT
    kernel/       entry, console, ELF loader
    drivers/      serial, VGA text, framebuffer, timer, keyboard
    scripts/      configuration menu and option list
    examples/     sample ELF program
