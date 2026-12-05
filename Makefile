# SipisKernel build system
#   make newconfig      pick features in a menu (saved to .configcompile)
#   make oldconfigfile  reuse the existing .configcompile
#   make compilenow     build arch/x86-32/sipiskernel.elf

CONFIG_FILE := .configcompile
ARCH_DIR    := arch/x86-32
BUILD       := build
KERNEL      := $(ARCH_DIR)/sipiskernel.elf
GENCONF     := include/generated/config.h $(BUILD)/config.mk

# The kernel must be built as ELF. A Linux gcc does that; Windows (MSYS2) and
# macOS compilers do not, so use Clang and LLD there.
HOST := $(shell gcc -dumpmachine 2>/dev/null)
ifneq (,$(findstring linux,$(HOST)))
CC := gcc
LD := ld
else
CC := clang --target=i686-elf
LD := ld.lld
endif
CFLAGS := -m32 -march=i686 -std=gnu11 -O2 -Wall -Wextra \
          -ffreestanding -fno-pie -fno-pic -fno-stack-protector \
          -fno-asynchronous-unwind-tables -fcf-protection=none \
          -mgeneral-regs-only -Iinclude -MMD -MP

.PHONY: fstest disk help newconfig oldconfigfile compilenow link example run clean distclean

help:
	@echo "SipisKernel targets:"
	@echo "  make newconfig      configure features in a menu"
	@echo "  make oldconfigfile  use the existing $(CONFIG_FILE)"
	@echo "  make compilenow     compile into $(KERNEL)"
	@echo "  make example        compile the sample ELF program"
	@echo "  make run            boot in QEMU with the sample program"
	@echo "  make clean          remove build output"
	@echo "  make distclean      also remove $(CONFIG_FILE)"

newconfig:
	@bash scripts/config.sh menu

oldconfigfile:
	@bash scripts/config.sh old

# Regenerate the headers first, then build in a second make so that the
# object list always matches the current configuration.
compilenow:
	@command -v $(firstword $(CC)) >/dev/null && command -v $(firstword $(LD)) >/dev/null || \
	  { echo "Missing $(firstword $(CC)) or $(firstword $(LD)). See 'Build' in README.md." >&2; exit 1; }
	@bash scripts/config.sh generate
	@$(MAKE) --no-print-directory link

-include $(BUILD)/config.mk

# Always built
obj-y := $(ARCH_DIR)/boot.o $(ARCH_DIR)/gdt.o $(ARCH_DIR)/idt.o $(ARCH_DIR)/isr.o
obj-y += kernel/main.o kernel/console.o kernel/elf.o lib/string.o
obj-y += drivers/serial/serial.o drivers/video/vga.o
obj-y += drivers/input/keyboard.o drivers/timer/timer.o

# Graphics
obj-$(CONFIG_FRAMEBUFFER) += drivers/video/framebuffer.o drivers/video/font.o
obj-$(CONFIG_FB_BOCHS)    += drivers/video/bochs_vbe.o
obj-$(CONFIG_FB_VIRTIOGPU) += drivers/video/virtio_gpu.o
obj-$(CONFIG_FB_INTEL)    += drivers/video/intel_gpu.o

# Filesystems
obj-$(CONFIG_FS)          += fs/vfs.o fs/ramfs.o kernel/fs_boot.o drivers/block/blk.o
obj-$(CONFIG_FS_EXT2)     += fs/ext2.o

# Networking
obj-$(CONFIG_ETH)         += drivers/pci/pci.o drivers/net/net.o
obj-$(CONFIG_ETH_EM)      += drivers/net/ethernet/if_em.o
obj-$(CONFIG_ETH_RE)      += drivers/net/ethernet/if_re.o
obj-$(CONFIG_ETH_RL)      += drivers/net/ethernet/if_rl.o
obj-$(CONFIG_ETH_PCN)     += drivers/net/ethernet/if_pcn.o
obj-$(CONFIG_ETH_NE)      += drivers/net/ethernet/if_ne.o
obj-$(CONFIG_ETH_DC)      += drivers/net/ethernet/if_dc.o
obj-$(CONFIG_ETH_FXP)     += drivers/net/ethernet/if_fxp.o
obj-$(CONFIG_ETH_VIO)     += drivers/net/ethernet/if_vio.o
obj-$(CONFIG_ETH_VMX)     += drivers/net/ethernet/if_vmx.o
obj-$(CONFIG_ETH_HME)     += drivers/net/ethernet/if_hme.o
obj-$(CONFIG_ETH_GEM)     += drivers/net/ethernet/if_gem.o
obj-$(CONFIG_ETH_VR)      += drivers/net/ethernet/if_vr.o
obj-$(CONFIG_ETH_SIS)      += drivers/net/ethernet/if_sis.o
obj-$(CONFIG_ETH_STE)      += drivers/net/ethernet/if_ste.o
obj-$(CONFIG_ETH_VTE)      += drivers/net/ethernet/if_vte.o
obj-$(CONFIG_ETH_MTD)      += drivers/net/ethernet/if_mtd.o
obj-$(CONFIG_ETH_WB)       += drivers/net/ethernet/if_wb.o
obj-$(CONFIG_ETH_NFE)      += drivers/net/ethernet/if_nfe.o
obj-$(CONFIG_ETH_SE)       += drivers/net/ethernet/if_se.o
obj-$(CONFIG_ETH_STGE)     += drivers/net/ethernet/if_stge.o

OBJS := $(addprefix $(BUILD)/,$(obj-y))
-include $(OBJS:.o=.d)

link: $(KERNEL)

$(KERNEL): $(OBJS) $(ARCH_DIR)/linker.ld $(GENCONF) FORCE
	$(LD) -m elf_i386 -nostdlib -z noexecstack -T $(ARCH_DIR)/linker.ld -o $@ $(OBJS)
	@echo "Kernel ready: $@"

$(BUILD)/%.o: %.c $(GENCONF)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.S $(GENCONF)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

FORCE:

example: examples/hello.elf
examples/hello.elf: examples/hello.c examples/hello.ld include/sipis_api.h
	@mkdir -p $(BUILD)/examples
	$(CC) $(CFLAGS) -c $< -o $(BUILD)/examples/hello.o
	$(LD) -m elf_i386 -nostdlib -z noexecstack -T examples/hello.ld -o $@ $(BUILD)/examples/hello.o

# Network card emulated by "make run", e.g. make run NIC=pcnet
NIC ?= e1000

# Optional ext2 disk image for "make run", e.g. make disk && make run DISK=disk.img
DISK ?=
DISKARGS := $(if $(DISK),-drive file=$(DISK),format=raw,if=ide)

# Makes a 16 MiB ext2 image from the files in examples/rootfs (needs mke2fs)
disk:
	@command -v mke2fs >/dev/null || { echo "mke2fs not found (install e2fsprogs)" >&2; exit 1; }
	rm -f disk.img && truncate -s 16M disk.img
	mke2fs -q -t ext2 -d examples/rootfs disk.img
	@echo "Made disk.img. Boot it with: make run DISK=disk.img"

run: compilenow example
	qemu-system-i386 -kernel $(KERNEL) -initrd examples/hello.elf -serial stdio \
	  -netdev user,id=net0 -device $(NIC),netdev=net0 $(DISKARGS)

# Checks the filesystem code on this computer (Linux): make fstest
fstest:
	@mkdir -p $(BUILD)
	gcc -std=gnu11 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover \
	  -Iinclude -DVFS_HOST tests/fs_host.c fs/vfs.c fs/ramfs.c drivers/block/blk.c -o $(BUILD)/fstest \
	  fs/ext2.c
	./$(BUILD)/fstest

clean:
	rm -rf $(BUILD) include/generated $(KERNEL) examples/hello.elf

distclean: clean
	rm -f $(CONFIG_FILE) $(CONFIG_FILE).tmp
