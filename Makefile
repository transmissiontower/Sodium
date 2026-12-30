CROSS ?= aarch64-elf-
HOSTCC ?= cc
CC      = $(CROSS)gcc
LD      = $(CROSS)ld
OBJCOPY = $(CROSS)objcopy
ELFEDIT = $(CROSS)elfedit
MCOPY   = mcopy
KERNEL  = sodium.elf
KERNEL_BIN = build/sodium.bin
DISK    = sodium.img
DISK_FORMATTER = build/format_disk
DISK_FAT_OFFSET_SECTORS ?= 2048
DISK_FAT_OFFSET = $(shell expr $(DISK_FAT_OFFSET_SECTORS) \* 512)
UBOOT   ?= boot/uboot/u-boot.bin
UBOOT_SRC ?= build/uboot-src
UBOOT_REPO ?= https://github.com/u-boot/u-boot.git
UBOOT_VERSION ?= v2026.04
JOBS ?= 4
UBOOT_MAKE ?= $(shell command -v gmake 2>/dev/null || command -v make)
UBOOT_BASH_DIR ?= $(shell brew --prefix bash 2>/dev/null)/bin
UBOOT_BUILD_PATH = $(if $(wildcard $(UBOOT_BASH_DIR)/bash),$(UBOOT_BASH_DIR):$(PATH),$(PATH))
UBOOT_OPENSSL3_PREFIX ?= $(shell brew --prefix openssl@3 2>/dev/null)
UBOOT_PKG_CONFIG_PATH = $(if $(UBOOT_OPENSSL3_PREFIX),$(UBOOT_OPENSSL3_PREFIX)/lib/pkgconfig,$(PKG_CONFIG_PATH))
UBOOT_HOST_CFLAGS ?= $(shell PKG_CONFIG_PATH="$(UBOOT_PKG_CONFIG_PATH)" pkg-config --cflags openssl 2>/dev/null)
UBOOT_HOST_LDFLAGS ?= $(shell PKG_CONFIG_PATH="$(UBOOT_PKG_CONFIG_PATH)" pkg-config --libs openssl 2>/dev/null)
MKIMAGE ?= $(if $(wildcard $(UBOOT_SRC)/tools/mkimage),$(UBOOT_SRC)/tools/mkimage,mkimage)
BOOT_SCRIPT = build/boot.scr
MKFS_FAT ?= $(shell command -v mkfs.fat 2>/dev/null || { prefix=$$(brew --prefix dosfstools 2>/dev/null); if [ -n "$$prefix" ] && [ -x "$$prefix/sbin/mkfs.fat" ]; then printf '%s' "$$prefix/sbin/mkfs.fat"; else printf '%s' mkfs.fat; fi; })

CFLAGS  = -mno-outline-atomics -ffreestanding -Wall -Wextra -O2 -g -mcpu=cortex-a57 -Isrc -Isrc/include -ffunction-sections -fdata-sections -MMD -MP \
           -fno-stack-protector
USER_CFLAGS = -mno-outline-atomics -ffreestanding -Wall -Wextra -O2 -mcpu=cortex-a57 -mstrict-align -Isrc -ffunction-sections -fdata-sections -MMD -MP \
              -fno-stack-protector
LIBGCC  = $(shell $(CC) -mcpu=cortex-a57 -print-libgcc-file-name)
KERNEL_LINKER_SCRIPT = build/kernel.ld
LDFLAGS = -T $(KERNEL_LINKER_SCRIPT) --gc-sections -nostdlib

ASSETS_DESK := $(wildcard assets/desk/*)
ASSETS_SYS  := $(filter-out assets/images/wallpaper.png,$(wildcard assets/images/*)) $(wildcard assets/apps/*)

KERNEL_C = src/kernel/core/kernel.c src/kernel/core/tick.c src/kernel/lib/util.c \
 src/drivers/timer.c src/kernel/mm/kmalloc.c src/kernel/mm/shared_buffer.c src/drivers/video/framebuffer.c \
 src/kernel/lib/kstdlib.c \
 src/kernel/lib/math.c src/kernel/core/scheduler.c src/kernel/core/syscalls.c \
 src/arch/aarch64/gic.c src/arch/aarch64/mmu.c \
 src/arch/aarch64/arch_timer.c src/drivers/virtio/virtio_gpu.c src/drivers/virtio/virtio_input.c \
 src/drivers/virtio/virtio_blk.c src/drivers/uart/uart_pl011.c src/drivers/rtc/rtc_pl031.c \
 src/arch/aarch64/platform.c src/kernel/core/klog.c
KERNEL_OBJ = $(KERNEL_C:.c=.o) src/arch/aarch64/boot.o src/arch/aarch64/vectors.o src/arch/aarch64/context.o src/arch/aarch64/modules.o
DEPS := $(KERNEL_OBJ:.o=.d)
-include $(DEPS)

.DEFAULT_GOAL := all
all: image

$(UBOOT):
	@mkdir -p $(dir $@) $(dir $(UBOOT_SRC))
	@if [ ! -d "$(UBOOT_SRC)/.git" ]; then git clone --depth 1 --branch $(UBOOT_VERSION) $(UBOOT_REPO) $(UBOOT_SRC); fi
	$(UBOOT_MAKE) -C $(UBOOT_SRC) distclean
	PATH="$(UBOOT_BUILD_PATH)" $(UBOOT_MAKE) -C $(UBOOT_SRC) qemu_arm64_defconfig CROSS_COMPILE=$(CROSS) HOSTCFLAGS="$(UBOOT_HOST_CFLAGS)" HOSTLDFLAGS="$(UBOOT_HOST_LDFLAGS)"
	PATH="$(UBOOT_BUILD_PATH)" $(UBOOT_MAKE) -C $(UBOOT_SRC) CROSS_COMPILE=$(CROSS) HOSTCFLAGS="$(UBOOT_HOST_CFLAGS)" HOSTLDFLAGS="$(UBOOT_HOST_LDFLAGS)" -j$(JOBS)
	cp $(UBOOT_SRC)/u-boot.bin $@
%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@
src/arch/aarch64/boot.o: src/arch/aarch64/boot.S src/arch/aarch64/layout.h
	$(CC) $(CFLAGS) -c $< -o $@
src/arch/aarch64/vectors.o: src/arch/aarch64/vectors.S
	$(CC) $(CFLAGS) -c $< -o $@
src/arch/aarch64/context.o: src/arch/aarch64/context.S
	$(CC) $(CFLAGS) -c $< -o $@

include src/user/mlibc/mlibc.mk

USER_APPS := $(patsubst src/user/%.c,%,$(wildcard src/user/apps/*.c)) init/init
USER_SERVICES := servers/display/display_server servers/input/input_server servers/time/time_server \
                 servers/storage/storage_server desktop/window_manager desktop/shell
USER_APP_ELFS := $(addprefix $(MLIBC_USER)/,$(addsuffix .elf,$(USER_APPS) $(USER_SERVICES)))
USER_CLIENTS := $(addprefix $(MLIBC_USER)/,runtime/path.o clients/storage_client.o \
                 clients/app_registry.o libui/gfx.o libui/window.o libui/font_atlas.o)
USER_COMMAND_NAMES := help guide ls list cat beam hex dump touch spawn mkdir hatch exec run procs uptime clear purge kill env setenv getenv echo pwd quill nano mnt mount unmnt unmount
COMMAND_IMPL_guide := help
COMMAND_IMPL_list := ls
COMMAND_IMPL_beam := cat
COMMAND_IMPL_dump := hex
COMMAND_IMPL_spawn := touch
COMMAND_IMPL_hatch := mkdir
COMMAND_IMPL_run := exec
COMMAND_IMPL_purge := clear
COMMAND_IMPL_nano := quill
COMMAND_IMPL_mnt := mount
COMMAND_IMPL_unmnt := unmount
command_elf = $(MLIBC_USER)/bin/$(or $(COMMAND_IMPL_$(1)),$(1)).elf
USER_COMMAND_ELFS := $(sort $(foreach n,$(USER_COMMAND_NAMES),$(call command_elf,$(n))))
USER_COMMAND_RUNTIME := $(addprefix $(MLIBC_USER)/,bin/runtime.o runtime/path.o clients/storage_client.o)
USER_ELFS := $(USER_APP_ELFS) $(USER_COMMAND_ELFS)
USER_FRAME := $(MLIBC_USER)/servers/display/frame.o
USER_EXT2 := $(addprefix $(MLIBC_USER)/servers/storage/,ext2.o ext2_write.o)
USER_OBJS := $(USER_EXT2) $(USER_ELFS:.elf=.o) $(USER_CLIENTS) $(USER_FRAME) $(USER_COMMAND_RUNTIME)
-include $(sort $(USER_OBJS:.o=.d))

$(USER_APP_ELFS): $(USER_CLIENTS)
$(MLIBC_USER)/servers/display/display_server.elf: $(USER_FRAME)
$(MLIBC_USER)/servers/storage/storage_server.elf: $(USER_EXT2)
$(USER_COMMAND_ELFS): $(USER_COMMAND_RUNTIME)
$(USER_ELFS): $(MLIBC_USER)/%.elf: $(MLIBC_USER)/%.o

user_bin: $(USER_ELFS)

USER_MODULES := $(USER_SERVICES) apps/terminal apps/ttysh init/init
src/arch/aarch64/modules.o: src/arch/aarch64/modules.S $(addprefix $(MLIBC_USER)/,$(addsuffix .elf,$(USER_MODULES)))
	$(CC) $(CFLAGS) -DUSER_DIR=$(MLIBC_USER) -c $< -o $@

$(KERNEL_LINKER_SCRIPT): src/arch/aarch64/kernel.ld src/arch/aarch64/layout.h
	@mkdir -p $(dir $@)
	$(CC) -E -P -x assembler-with-cpp -Isrc $< -o $@

$(KERNEL): $(KERNEL_OBJ) $(KERNEL_LINKER_SCRIPT)
	$(LD) $(LDFLAGS) -o $@ $(KERNEL_OBJ) $(LIBGCC)

$(KERNEL_BIN): $(KERNEL)
	@mkdir -p build
	$(OBJCOPY) -O binary $< $@

$(BOOT_SCRIPT): boot/uboot/boot.cmd
	@mkdir -p build
	$(MKIMAGE) -A arm64 -T script -C none -n "Sodium U-Boot boot" -d $< $@

$(DISK_FORMATTER): tools/format_disk.c
	@mkdir -p build
	$(HOSTCC) -std=c11 -O2 -Wall -Wextra $< -o $@

disk: $(KERNEL_BIN) $(BOOT_SCRIPT) user_bin $(DISK_FORMATTER)
	$(DISK_FORMATTER) "$(MKFS_FAT)" "$(DISK)" 32 64 --partition-start $(DISK_FAT_OFFSET_SECTORS)
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(KERNEL_BIN) ::SODIUM.BIN
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(BOOT_SCRIPT) ::BOOT.SCR
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::PRG
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::BIN
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::SYS
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::SYS/BIN
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::SYS/DAT
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::SYS/LOG
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR/DEFAULT
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR/DEFAULT/DESK
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR/DEFAULT/DOCS ::USR/DEFAULT/DOWNLOAD ::USR/DEFAULT/PICTURES
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::TMP
	set -e; $(foreach n,$(USER_APPS),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(MLIBC_USER)/$(n).elf ::PRG/$(shell echo $(notdir $(n)) | tr '[:lower:]' '[:upper:]').ELF ;)
	set -e; $(foreach n,$(filter-out init/init,$(USER_APPS)),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(MLIBC_USER)/$(n).elf ::BIN/$(shell echo $(notdir $(n)) | tr '[:lower:]' '[:upper:]').ELF ;)
	set -e; $(foreach n,$(USER_COMMAND_NAMES),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(call command_elf,$(n)) ::BIN/$(shell echo $(notdir $(n)) | tr '[:lower:]' '[:upper:]').ELF ;)
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/images/wallpaper.png ::SYS/DAT/BG.PNG
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/IBMPlexMono-Regular.ttf ::SYS/DAT/PLEX.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/IBMPlexMono-Medium.ttf ::SYS/DAT/PLEXMED.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/IBMPlexMono-Bold.ttf ::SYS/DAT/PLEXBOLD.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/JetBrainsMono-Regular.ttf ::SYS/DAT/JETBRAI.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/MaterialSymbolsSharp.ttf ::SYS/DAT/ICONS.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/licenses/IBM-Plex-OFL.txt ::SYS/DAT/PLEX-OFL.TXT
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/licenses/JetBrains-Mono-OFL.txt ::SYS/DAT/JET-OFL.TXT
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/licenses/Material-Symbols-Apache-2.0.txt ::SYS/DAT/ICONS.TXT
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(MLIBC_ROOT)/usr/MLIBC-LICENSE ::SYS/DAT/MLIBC.TXT
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/licenses/NOTICE.txt ::SYS/DAT/NOTICE.TXT
	$(foreach f,$(ASSETS_SYS),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(f) ::SYS/DAT/$(shell echo $(notdir $(f)) | tr '[:lower:]' '[:upper:]') ;)
	$(foreach f,$(ASSETS_DESK),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(f) ::USR/DEFAULT/DESK/$(shell echo $(notdir $(f)) | tr '[:lower:]' '[:upper:]') ;)
	touch empty.tmp && $(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) empty.tmp ::TMP/.KEEP

image: disk

run: $(UBOOT) disk
	qemu-system-aarch64 \
		-M virt,gic-version=3 \
		-cpu cortex-a57 \
		-m 512M \
		-rtc base=localtime \
		-bios $(UBOOT) \
		-drive if=none,file=$(DISK),format=raw,readonly=on,snapshot=on,id=vd0 \
		-device virtio-blk-device,drive=vd0 \
		-device virtio-gpu-device \
		-device virtio-keyboard-device \
		-device virtio-mouse-device \
		-nographic \
		-serial mon:stdio

run-gui: $(UBOOT) disk
	qemu-system-aarch64 \
		-M virt,gic-version=3 \
		-cpu cortex-a57 \
		-m 512M \
		-bios $(UBOOT) \
		-drive if=none,file=$(DISK),format=raw,readonly=on,snapshot=on,id=vd0 \
		-device virtio-blk-device,drive=vd0 \
		-device virtio-gpu-device \
		-device virtio-keyboard-device \
		-device virtio-tablet-device \
		-serial stdio \
		-display cocoa \
		-accel tcg,thread=multi

DATA_DISKS = build/data-small.img build/data-readonly.img build/data-large.img

build/data-small.img: DATA_SIZE_MIB = 12
build/data-readonly.img: DATA_SIZE_MIB = 16
build/data-large.img: DATA_SIZE_MIB = 50
$(DATA_DISKS): $(DISK_FORMATTER)
	@mkdir -p build
	$(DISK_FORMATTER) "$(MKFS_FAT)" "$@.tmp" 16 $(DATA_SIZE_MIB)
	mv "$@.tmp" "$@"

run-hvf: disk
	qemu-system-aarch64 \
		-M virt,gic-version=3 \
		-cpu host \
		-accel hvf \
		-m 512M \
		-rtc base=localtime \
		-kernel $(KERNEL_BIN) \
		-drive if=none,file=$(DISK),format=raw,id=vd0 \
		-device virtio-blk-device,drive=vd0 \
		-device virtio-gpu-device \
		-device virtio-keyboard-device \
		-device virtio-tablet-device \
		-serial stdio \
		-display cocoa,zoom-to-fit=on,zoom-interpolation=on

run-hvf-multi: disk $(DATA_DISKS)
	qemu-system-aarch64 \
		-M virt,gic-version=3 \
		-cpu host \
		-accel hvf \
		-m 128M \
		-rtc base=localtime \
		-kernel $(KERNEL_BIN) \
		-drive if=none,file=$(DISK),format=raw,id=vd0 \
		-device virtio-blk-device,drive=vd0 \
		-drive if=none,file=build/data-small.img,format=raw,id=vd1 \
		-device virtio-blk-device,drive=vd1 \
		-drive if=none,file=build/data-readonly.img,format=raw,readonly=on,id=vd2 \
		-device virtio-blk-device,drive=vd2 \
		-drive if=none,file=build/data-large.img,format=raw,id=vd3 \
		-device virtio-blk-device,drive=vd3 \
		-device virtio-gpu-device \
		-device virtio-keyboard-device \
		-device virtio-tablet-device \
		-serial stdio \
		-display cocoa,zoom-to-fit=on,zoom-interpolation=on

run-tcg: $(UBOOT) disk
	qemu-system-aarch64 \
		-M virt,gic-version=3 \
		-cpu cortex-a57 \
		-accel tcg \
		-m 512M \
		-rtc base=localtime \
		-bios $(UBOOT) \
		-drive if=none,file=$(DISK),format=raw,id=vd0 \
		-device virtio-blk-device,drive=vd0 \
		-device virtio-gpu-device,xres=1920,yres=1080 \
		-device virtio-keyboard-device \
		-device virtio-tablet-device \
		-serial stdio \
		-display cocoa,zoom-to-fit=on,zoom-interpolation=on

clean:
	find src -name "*.d" -delete
	find src -name "*.o" -delete
	rm -f $(KERNEL) $(DISK)
	rm -f boot.log empty.tmp
	rm -f $(DATA_DISKS)
	rm -f $(DISK_FORMATTER)
	rm -rf $(MLIBC_USER)
	rm -f build/*.bin build/*.elf build/logo.bmp $(KERNEL_LINKER_SCRIPT)

.PHONY: all clean image disk run run-gui run-hvf run-hvf-multi run-tcg user_bin
