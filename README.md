# SipisKernel

A small 32-bit x86 kernel (Multiboot 1). It is a kernel only: no shell, no user space.

## Projects That Use SipisKernel

- [SipisOS](https://github.com/AmineTheJurk/SipisOS)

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

## Configuration

`make newconfig` lists only optional features, grouped in submenus (Enter opens
one, B goes back):

- **Graphics:** framebuffer, Bochs/QEMU video driver, boot colour bars
- **Networking:** Ethernet drivers, sorted by vendor

Serial and VGA text output, interrupts, the timer, the keyboard and the ELF
loader are always built.

## Layout

    arch/x86-32/            boot code, linker script, GDT, IDT
    kernel/                 entry, console, ELF loader
    lib/                    memory and string routines
    drivers/serial/         serial port
    drivers/video/          VGA text, framebuffer, font
    drivers/input/          keyboard
    drivers/timer/          timer
    drivers/pci/            PCI bus
    drivers/net/            network core
    drivers/block/          memory and ATA disks
    fs/                     virtual filesystem, ramfs, ext2
    tests/                  filesystem test
    drivers/net/ethernet/   Ethernet drivers
    include/                headers
    scripts/                configuration menu and option list
    examples/               sample ELF program

## Filesystems

Open **Filesystems** in `make newconfig`. The root `/` is a Unix-style tree kept
in memory (so it is lost on reboot): `/bin /dev /etc /home /mnt /root /tmp /usr
/var`, with `/etc/passwd`, `/dev/null` and `/dev/zero`. Files have a type, an
owner and permission bits (0644 and so on) that are stored and shown, but not
enforced, because the kernel has a single user. A file holds at most 12 KiB.

ext2, the classic Linux filesystem, is read only and appears under `/mnt`. It
is found on a boot module, or on an ATA hard disk (PIO), whole or in one of
the four MBR partitions. It handles 1-4 KiB blocks, big and sparse files and
symbolic links. ext3/ext4 disks with a journal, extents or other newer
features are refused. Writing to ext2 is not supported.

    make disk                   # builds disk.img from examples/rootfs (needs mke2fs)
    make run DISK=disk.img      # attaches it as an ATA disk
    make fstest                 # checks the filesystem code on this computer (Linux)

The ext2 and ramfs code is tested against real images made by `mke2fs` (both
block sizes, 30 MiB files that need triple indirect blocks, sparse files). The
ATA driver and the boot code are not: they have not been run on a PC or in QEMU.

## Graphics

Open **Graphics** in `make newconfig`. The kernel uses a mode the bootloader
already set; otherwise it tries these, in order:

    make run                    # QEMU default VGA: Bochs driver
    qemu-system-i386 ... -device virtio-vga   # virtio-gpu driver (2D only)

Intel integrated graphics: the driver does not set a mode. It reads the
screen mode the firmware or bootloader left on pipe A (size, pitch, address)
and draws into it, so it only works if a 32-bit linear, untiled mode is
already on and the card's memory is below 4 GiB. It handles neither
multiple screens nor Valleyview/Cherryview chips, and there is no 3D or
acceleration. It, like the others here, has not been tried on real hardware.
The virtio-gpu driver was not run either (nothing here can boot a kernel).

Real mode setting and 3D for Intel, AMD or NVIDIA need far more than this
kernel has (memory management, firmware, interrupts), so they are not included.

## Ethernet

Open **Networking** in `make newconfig` to pick drivers. Each one is a
small polled rewrite based on the OpenBSD driver of the same name, with the
original notices kept at the top of the file. At boot the kernel drives the
first supported card and sends one ARP request to check it.

    make run NIC=e1000          # em  (default)
    make run NIC=rtl8139        # re, or rl if re is disabled
    make run NIC=pcnet          # pcn
    make run NIC=ne2k_pci       # ne
    make run NIC=tulip          # dc
    make run NIC=i82559er       # fxp
    make run NIC=virtio-net-pci # vio
    make run NIC=vmxnet3        # vmx
    make run NIC=sunhme         # hme
    make run NIC=sungem         # gem

These drivers have no QEMU model, so they need real hardware:

    vr (VIA Rhine)            sis (SiS 900, NS DP83815)   se (SiS 190/191)
    ste (Sundance ST201)      stge (Sundance TC9021)      nfe (NVIDIA nForce)
    vte (RDC R6040)           mtd (Myson MTD8xx)          wb (Winbond W89C840F)

sis, ste, vte, mtd, wb, nfe, se and stge leave link speed and duplex at the
chip's defaults, which may be enough to stop some of them working. sis does
not support SiS 630E/630S on-board chips.

The pcn, rl, re, dc, vr, sis, ste, wb and se notices include the old BSD
advertising clause; the others have their own terms. Check them before
redistributing: those files are not covered by this repository's MIT licence
alone.

There is no TCP/IP stack. These
drivers have not been tested on real hardware.
