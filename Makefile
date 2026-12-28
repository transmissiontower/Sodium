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

COMMON_CFLAGS = -mno-outline-atomics -ffreestanding -Wall -Wextra -O2 \
                -mcpu=cortex-a57 -Isrc -Isrc/include -ffunction-sections -fdata-sections -MMD -MP -fno-stack-protector
CFLAGS = $(COMMON_CFLAGS) -g -Isrc/third_party/lwip/include \
         -Isrc/kernel/net -Isrc/kernel/net/lwip_port
USER_CFLAGS = $(COMMON_CFLAGS) -mstrict-align
LIBGCC  = $(shell $(CC) -mcpu=cortex-a57 -print-libgcc-file-name)
KERNEL_LINKER_SCRIPT = build/kernel.ld
USER_LINKER_SCRIPT = build/user.ld
LDFLAGS = -T $(KERNEL_LINKER_SCRIPT) --gc-sections -nostdlib
USER_LDFLAGS = -T $(USER_LINKER_SCRIPT) --gc-sections -nostdlib

ASSETS_DESK := $(wildcard assets/desk/*)
ASSETS_SYS  := $(filter-out assets/images/wallpaper.png,$(wildcard assets/images/*)) $(wildcard assets/apps/*)

LWIP_CORE_C = src/third_party/lwip/core/init.c src/third_party/lwip/core/def.c \
 src/third_party/lwip/core/dns.c \
 src/third_party/lwip/core/inet_chksum.c src/third_party/lwip/core/ip.c \
 src/third_party/lwip/core/mem.c src/third_party/lwip/core/memp.c \
 src/third_party/lwip/core/netif.c src/third_party/lwip/core/pbuf.c \
 src/third_party/lwip/core/raw.c src/third_party/lwip/core/stats.c \
 src/third_party/lwip/core/sys.c src/third_party/lwip/core/tcp.c \
 src/third_party/lwip/core/tcp_in.c src/third_party/lwip/core/tcp_out.c \
 src/third_party/lwip/core/timeouts.c src/third_party/lwip/core/udp.c \
 src/third_party/lwip/core/ipv4/dhcp.c src/third_party/lwip/core/ipv4/etharp.c \
 src/third_party/lwip/core/ipv4/acd.c src/third_party/lwip/core/ipv4/icmp.c \
 src/third_party/lwip/core/ipv4/ip4_frag.c src/third_party/lwip/core/ipv4/ip4.c \
 src/third_party/lwip/core/ipv4/ip4_addr.c src/third_party/lwip/netif/ethernet.c \
 src/kernel/net/lwip_port.c src/kernel/net/tcp_socket.c
KERNEL_C = src/kernel/core/kernel.c src/kernel/core/tick.c src/kernel/lib/util.c \
 src/drivers/timer.c src/kernel/mm/kmalloc.c src/kernel/mm/shared_buffer.c src/drivers/video/framebuffer.c \
 src/kernel/lib/kstdlib.c \
 src/kernel/lib/math.c src/kernel/core/scheduler.c src/kernel/core/syscalls.c \
 src/arch/aarch64/gic.c src/arch/aarch64/mmu.c \
 src/arch/aarch64/arch_timer.c src/drivers/virtio/virtio_gpu.c src/drivers/virtio/virtio_input.c \
 src/drivers/virtio/virtio_blk.c src/drivers/virtio/virtio_net.c src/drivers/virtio/virtio_rng.c \
 src/drivers/uart/uart_pl011.c src/drivers/rtc/rtc_pl031.c \
 src/arch/aarch64/platform.c src/kernel/core/klog.c src/kernel/net/net_raw.c $(LWIP_CORE_C)
KERNEL_OBJ = $(KERNEL_C:.c=.o) src/arch/aarch64/boot.o src/arch/aarch64/vectors.o src/arch/aarch64/context.o src/arch/aarch64/modules.o
AARCH64_USER_DIR = build_aarch64_user
DEPS := $(KERNEL_OBJ:.o=.d)
-include $(DEPS) $(wildcard $(AARCH64_USER_DIR)/*.d)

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

AARCH64_USER_START_OBJ = $(AARCH64_USER_DIR)/start.o
AARCH64_USER_LIB_OBJ = $(addprefix $(AARCH64_USER_DIR)/,libapi.o lib.o stdio.o gfx.o window.o font_atlas.o math.o stdlib.o path.o storage_client.o app_registry.o net_client.o socket.o time.o)
USER_APP_SRCS := $(wildcard src/user/apps/*.c) src/user/init/init.c
USER_APP_NAMES := $(basename $(notdir $(USER_APP_SRCS)))
USER_COMMAND_NAMES := help guide ls list cat beam hex dump touch spawn mkdir hatch exec run procs uptime clear purge kill env setenv getenv echo pwd quill nano mnt mount unmnt unmount net ping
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
USER_SERVICE_NAMES := display_server desktop_wm session_shell input_server time_server storage_server
USER_COMMAND_ELFS := $(foreach n,$(USER_COMMAND_NAMES),$(AARCH64_USER_DIR)/command_$(n).elf)
USER_APP_ELFS := $(foreach n,$(USER_APP_NAMES) $(USER_SERVICE_NAMES),$(AARCH64_USER_DIR)/$(n).elf)
AARCH64_USER_LIBGCC = $(shell $(CC) -mcpu=cortex-a57 -print-libgcc-file-name)

$(AARCH64_USER_DIR)/%.o: src/user/apps/%.c
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
$(AARCH64_USER_START_OBJ): src/user/libc/start.S
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
$(AARCH64_USER_DIR)/init.o: src/user/init/init.c
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
USER_EXTRA_OBJS_display_server = $(AARCH64_USER_DIR)/frame.o
$(AARCH64_USER_DIR)/frame.o: src/user/servers/display/frame.c
$(AARCH64_USER_DIR)/display_server.o: src/user/servers/display/display_server.c
$(AARCH64_USER_DIR)/frame.o $(AARCH64_USER_DIR)/display_server.o:
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
$(AARCH64_USER_DIR)/desktop_wm.o: src/user/desktop/window_manager.c
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
$(AARCH64_USER_DIR)/session_shell.o: src/user/desktop/shell.c
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
$(AARCH64_USER_DIR)/input_server.o: src/user/servers/input/input_server.c
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
$(AARCH64_USER_DIR)/time_server.o: src/user/servers/time/time_server.c
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@
$(AARCH64_USER_DIR)/storage_server.o: src/user/servers/storage/storage_server.c
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(AARCH64_USER_DIR)/libapi.o: src/user/libc/libapi.c
$(AARCH64_USER_DIR)/lib.o: src/user/libc/lib.c
$(AARCH64_USER_DIR)/path.o: src/user/libc/path.c
$(AARCH64_USER_DIR)/storage_client.o: src/user/clients/storage_client.c
$(AARCH64_USER_DIR)/app_registry.o: src/user/clients/app_registry.c
$(AARCH64_USER_DIR)/net_client.o: src/user/clients/net_client.c
$(AARCH64_USER_DIR)/socket.o: src/user/libc/socket.c
$(AARCH64_USER_DIR)/stdio.o: src/user/libc/stdio.c
$(AARCH64_USER_DIR)/time.o: src/user/libc/time.c
$(AARCH64_USER_DIR)/gfx.o: src/user/libui/gfx.c
$(AARCH64_USER_DIR)/window.o: src/user/libui/window.c
$(AARCH64_USER_DIR)/font_atlas.o: src/user/libui/font_atlas.c
$(AARCH64_USER_DIR)/math.o: src/kernel/lib/math.c
$(AARCH64_USER_DIR)/stdlib.o: src/kernel/lib/kstdlib.c
$(AARCH64_USER_LIB_OBJ):
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@

define USER_APP_template
$(AARCH64_USER_DIR)/$(1).elf: $(AARCH64_USER_START_OBJ) $(AARCH64_USER_LIB_OBJ) $(AARCH64_USER_DIR)/$(1).o $$(USER_EXTRA_OBJS_$(1)) $(USER_LINKER_SCRIPT)
	$$(LD) $$(USER_LDFLAGS) -o $$@ $$(AARCH64_USER_START_OBJ) $$(AARCH64_USER_LIB_OBJ) $$(AARCH64_USER_DIR)/$(1).o $$(USER_EXTRA_OBJS_$(1)) $$(AARCH64_USER_LIBGCC)
	$$(ELFEDIT) --output-abiversion 1 $$@
endef
$(foreach app,$(USER_APP_NAMES),$(eval $(call USER_APP_template,$(app))))
$(foreach service,$(USER_SERVICE_NAMES),$(eval $(call USER_APP_template,$(service))))

$(AARCH64_USER_DIR)/command_runtime.o: src/user/bin/runtime.c src/user/bin/command.h
	@mkdir -p $(AARCH64_USER_DIR)
	$(CC) $(USER_CFLAGS) -c $< -o $@

define USER_COMMAND_template
$(AARCH64_USER_DIR)/command_$(1).o: src/user/bin/$(if $(COMMAND_IMPL_$(1)),$(COMMAND_IMPL_$(1)),$(1)).c src/user/bin/command.h
	@mkdir -p $(AARCH64_USER_DIR)
	$$(CC) $$(USER_CFLAGS) -c $$< -o $$@
$(AARCH64_USER_DIR)/command_$(1).elf: $(AARCH64_USER_START_OBJ) $(AARCH64_USER_LIB_OBJ) $(AARCH64_USER_DIR)/command_runtime.o $(AARCH64_USER_DIR)/command_$(1).o $(USER_LINKER_SCRIPT)
	$$(LD) $$(USER_LDFLAGS) -o $$@ $$(AARCH64_USER_START_OBJ) $$(AARCH64_USER_LIB_OBJ) $$(AARCH64_USER_DIR)/command_runtime.o $$(AARCH64_USER_DIR)/command_$(1).o $$(AARCH64_USER_LIBGCC)
	$$(ELFEDIT) --output-abiversion 1 $$@
endef
$(foreach command,$(USER_COMMAND_NAMES),$(eval $(call USER_COMMAND_template,$(command))))

user_bin: $(USER_APP_ELFS) $(USER_COMMAND_ELFS)

curl:
	CROSS="$(CROSS)" CURL_SOURCE_DIR="$(CURL_SOURCE_DIR)" CURL_BUILD_DIR="$(CURL_BUILD_DIR)" JOBS="$(JOBS)" ./scripts/build-curl-sodium.sh

src/arch/aarch64/modules.o: src/arch/aarch64/modules.S user_bin
	$(CC) $(CFLAGS) -c $< -o $@

$(USER_LINKER_SCRIPT): src/user/linker.ld
$(KERNEL_LINKER_SCRIPT): src/arch/aarch64/kernel.ld
$(KERNEL_LINKER_SCRIPT) $(USER_LINKER_SCRIPT): src/arch/aarch64/layout.h
	@mkdir -p $(dir $@)
	$(CC) -E -P -x assembler-with-cpp -Isrc $(filter %.ld,$^) -o $@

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
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::SYS/ETC
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::SYS/LOG
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR/DEFAULT
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR/DEFAULT/DESK
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::USR/DEFAULT/DOCS ::USR/DEFAULT/DOWNLOAD ::USR/DEFAULT/PICTURES
	mmd -i $(DISK)@@$(DISK_FAT_OFFSET) ::TMP
	$(foreach n,$(USER_APP_NAMES),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(AARCH64_USER_DIR)/$(n).elf ::PRG/$(shell echo $(n) | tr '[:lower:]' '[:upper:]').ELF ;)
	$(foreach n,$(filter-out init,$(USER_APP_NAMES)),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(AARCH64_USER_DIR)/$(n).elf ::BIN/$(shell echo $(n) | tr '[:lower:]' '[:upper:]').ELF ;)
	$(foreach n,$(USER_COMMAND_NAMES),$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(AARCH64_USER_DIR)/command_$(n).elf ::BIN/$(shell echo $(n) | tr '[:lower:]' '[:upper:]').ELF ;)
	@if [ -f $(AARCH64_USER_DIR)/command_curl.elf ]; then \
		if [ $(AARCH64_USER_DIR)/command_curl.elf -nt $(AARCH64_USER_DIR)/libapi.o ] && \
		   [ $(AARCH64_USER_DIR)/command_curl.elf -nt $(USER_LINKER_SCRIPT) ]; then \
			$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) $(AARCH64_USER_DIR)/command_curl.elf ::BIN/CURL.ELF; \
		else echo "Skipping outdated curl. Rebuild it with make curl CURL_SOURCE_DIR=..."; fi; \
	fi
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/config/RESOLV.CFG ::SYS/ETC/RESOLV.CFG
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/images/wallpaper.png ::SYS/DAT/BG.PNG
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/IBMPlexMono-Regular.ttf ::SYS/DAT/PLEX.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/IBMPlexMono-Medium.ttf ::SYS/DAT/PLEXMED.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/IBMPlexMono-Bold.ttf ::SYS/DAT/PLEXBOLD.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/JetBrainsMono-Regular.ttf ::SYS/DAT/JETBRAI.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/fonts/MaterialSymbolsSharp.ttf ::SYS/DAT/ICONS.TTF
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/licenses/IBM-Plex-OFL.txt ::SYS/DAT/PLEX-OFL.TXT
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/licenses/JetBrains-Mono-OFL.txt ::SYS/DAT/JET-OFL.TXT
	$(MCOPY) -i $(DISK)@@$(DISK_FAT_OFFSET) assets/licenses/Material-Symbols-Apache-2.0.txt ::SYS/DAT/ICONS.TXT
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
		-netdev user,id=net0 \
		-device virtio-net-device,netdev=net0 \
		-object rng-random,id=rng0,filename=/dev/urandom \
		-device virtio-rng-device,rng=rng0 \
		-global virtio-mmio.force-legacy=off \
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
		-netdev user,id=net0 \
		-device virtio-net-device,netdev=net0 \
		-object rng-random,id=rng0,filename=/dev/urandom \
		-device virtio-rng-device,rng=rng0 \
		-global virtio-mmio.force-legacy=off \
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
		-netdev user,id=net0 \
		-device virtio-net-device,netdev=net0 \
		-object rng-random,id=rng0,filename=/dev/urandom \
		-device virtio-rng-device,rng=rng0 \
		-global virtio-mmio.force-legacy=off \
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
		-netdev user,id=net0 \
		-device virtio-net-device,netdev=net0 \
		-object rng-random,id=rng0,filename=/dev/urandom \
		-device virtio-rng-device,rng=rng0 \
		-global virtio-mmio.force-legacy=off \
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
		-netdev user,id=net0 \
		-device virtio-net-device,netdev=net0 \
		-object rng-random,id=rng0,filename=/dev/urandom \
		-device virtio-rng-device,rng=rng0 \
		-global virtio-mmio.force-legacy=off \
		-serial stdio \
		-display cocoa,zoom-to-fit=on,zoom-interpolation=on

clean:
	find src -name "*.d" -delete
	find src -name "*.o" -delete
	rm -f $(KERNEL) $(DISK)
	rm -f boot.log empty.tmp
	rm -f $(DATA_DISKS)
	rm -f $(DISK_FORMATTER)
	rm -rf build_aarch64_user
	rm -f build/*.bin build/*.elf build/logo.bmp $(KERNEL_LINKER_SCRIPT) $(USER_LINKER_SCRIPT)

.PHONY: all clean image disk run run-gui run-hvf run-hvf-multi run-tcg user_bin curl
