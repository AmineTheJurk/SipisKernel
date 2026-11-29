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

.PHONY: help newconfig oldconfigfile compilenow link example run clean distclean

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

obj-y := $(ARCH_DIR)/boot.o $(ARCH_DIR)/gdt.o kernel/main.o kernel/console.o kernel/string.o
obj-$(CONFIG_SERIAL)      += drivers/serial.o
obj-$(CONFIG_VGA_TEXT)    += drivers/vga.o
obj-$(CONFIG_FRAMEBUFFER) += drivers/framebuffer.o drivers/font.o
obj-$(CONFIG_FB_BOCHS)    += drivers/bochs_vbe.o
obj-$(CONFIG_INTERRUPTS)  += $(ARCH_DIR)/isr.o $(ARCH_DIR)/idt.o
obj-$(CONFIG_TIMER)       += drivers/timer.o
obj-$(CONFIG_KEYBOARD)    += drivers/keyboard.o
obj-$(CONFIG_ELF)         += kernel/elf.o
obj-$(CONFIG_ETH)         += drivers/net/net.o drivers/net/pci.o
obj-$(CONFIG_ETH_EM)      += drivers/net/if_em.o
obj-$(CONFIG_ETH_RE)      += drivers/net/if_re.o
obj-$(CONFIG_ETH_RL)      += drivers/net/if_rl.o
obj-$(CONFIG_ETH_PCN)     += drivers/net/if_pcn.o
obj-$(CONFIG_ETH_NE)      += drivers/net/if_ne.o
obj-$(CONFIG_ETH_DC)      += drivers/net/if_dc.o
obj-$(CONFIG_ETH_FXP)     += drivers/net/if_fxp.o
obj-$(CONFIG_ETH_VIO)     += drivers/net/if_vio.o
obj-$(CONFIG_ETH_VMX)     += drivers/net/if_vmx.o
obj-$(CONFIG_ETH_HME)     += drivers/net/if_hme.o
obj-$(CONFIG_ETH_GEM)     += drivers/net/if_gem.o
obj-$(CONFIG_ETH_VR)      += drivers/net/if_vr.o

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

run: compilenow example
	qemu-system-i386 -kernel $(KERNEL) -initrd examples/hello.elf -serial stdio \
	  -netdev user,id=net0 -device $(NIC),netdev=net0

clean:
	rm -rf $(BUILD) include/generated $(KERNEL) examples/hello.elf

distclean: clean
	rm -f $(CONFIG_FILE) $(CONFIG_FILE).tmp
