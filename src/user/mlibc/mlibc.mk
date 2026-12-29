MLIBC_REV := d6bd7922685bc657ab0261a701deed64f5d73c93
MLIBC_SHA256 := 30f2f76cdc35a426bacee761bbc7169f17ac0efa4f442b8994afbabb54a37206
MLIBC_PORT := src/user/mlibc
MLIBC_DIR := build/mlibc
MLIBC_BUILD := $(MLIBC_DIR)/$(MLIBC_REV)
MLIBC_SRC := $(MLIBC_BUILD)/upstream
MLIBC_ROOT := $(MLIBC_BUILD)/sysroot
MLIBC_ARCHIVE := $(MLIBC_DIR)/$(MLIBC_REV).tar.gz

$(MLIBC_ARCHIVE):
	@mkdir -p $(MLIBC_DIR)
	curl -fLsS --retry 3 https://codeload.github.com/managarm/mlibc/tar.gz/$(MLIBC_REV) -o $@.tmp
	mv $@.tmp $@

$(MLIBC_SRC)/.prepared: $(MLIBC_ARCHIVE) $(MLIBC_PORT)/mlibc.mk
	echo "$(MLIBC_SHA256)  $(MLIBC_ARCHIVE)" | shasum -a 256 -c - || \
		{ mv $(MLIBC_ARCHIVE) $(MLIBC_ARCHIVE).bad; exit 1; }
	@mkdir -p $(MLIBC_SRC)
	tar -xzf $(MLIBC_ARCHIVE) --strip-components=1 --exclude='*/sysdeps/demo' -C $(MLIBC_SRC)
	@mkdir -p $(MLIBC_SRC)/sysdeps/demo/include/mlibc
	ln -sfn ../../../abis/linux $(MLIBC_SRC)/sysdeps/demo/include/abi-bits
	touch $@

$(MLIBC_ROOT)/.installed: $(MLIBC_SRC)/.prepared \
		$(MLIBC_PORT)/aarch64.cross $(MLIBC_PORT)/meson.build $(MLIBC_PORT)/include/mlibc/sysdeps.hpp \
		$(MLIBC_PORT)/entry.cpp $(MLIBC_PORT)/sysdeps.cpp src/user/runtime/libapi.h $(wildcard src/abi/*.h)
	cp $(MLIBC_PORT)/meson.build $(MLIBC_PORT)/entry.cpp $(MLIBC_PORT)/sysdeps.cpp $(MLIBC_SRC)/sysdeps/demo/
	cp $(MLIBC_PORT)/include/mlibc/sysdeps.hpp $(MLIBC_SRC)/sysdeps/demo/include/mlibc/
	echo "[constants]" > $(MLIBC_BUILD)/toolchain.cross
	echo "cross = '$(CROSS)'" >> $(MLIBC_BUILD)/toolchain.cross
	echo "linker = '$$(command -v $(LD))'" >> $(MLIBC_BUILD)/toolchain.cross
	echo "libgcc_dir = '$(dir $(AARCH64_USER_LIBGCC))'" >> $(MLIBC_BUILD)/toolchain.cross
	echo "[properties]" >> $(MLIBC_BUILD)/toolchain.cross
	echo "sodium_src = '$(abspath src)'" >> $(MLIBC_BUILD)/toolchain.cross
	meson setup --reconfigure $(MLIBC_BUILD)/clang $(MLIBC_SRC) \
		--cross-file $(MLIBC_BUILD)/toolchain.cross --cross-file $(MLIBC_PORT)/aarch64.cross \
		--prefix=/usr --libdir=lib --default-library=static --buildtype=release \
		--wrap-mode=forcefallback -Duse_freestnd_hdrs=enabled -Dlibgcc_dependency=enabled
	meson compile -C $(MLIBC_BUILD)/clang -j $(JOBS)
	meson install -C $(MLIBC_BUILD)/clang --quiet --no-rebuild --destdir "$(abspath $(MLIBC_ROOT))"
	cat $(MLIBC_SRC)/LICENSE $(addprefix $(MLIBC_SRC)/subprojects/,frigg/LICENSE libsmarter/LICENSE \
		freestanding-c-hdrs/LICENSE freestanding-cxx-hdrs/LICENSE) > $(MLIBC_ROOT)/usr/MLIBC-LICENSE
	touch $@

MLIBC_LIB := $(MLIBC_ROOT)/usr/lib
MLIBC_CRT := $(MLIBC_LIB)/crt1.o
MLIBC_LD := $(MLIBC_LIB)/sodium.ld
MLIBC_CFLAGS = $(filter-out $(USER_LIBC_CFLAGS),$(USER_CFLAGS)) -nostdinc \
	-isystem $(MLIBC_ROOT)/usr/include -isystem "$(shell clang -print-resource-dir)/include"
MLIBC_USER := $(MLIBC_BUILD)/user
MLIBC_RUNTIME := $(MLIBC_USER)/runtime/libapi.o $(MLIBC_USER)/mlibc/guards.o
MLIBC_WRAPS := $(addprefix --wrap=,malloc calloc realloc aligned_alloc posix_memalign pthread_create thrd_create)

-include $(MLIBC_RUNTIME:.o=.d)
$(MLIBC_USER)/%.o: src/user/%.c $(MLIBC_ROOT)/.installed
	@mkdir -p $(dir $@)
	clang --target=aarch64-none-elf $(MLIBC_CFLAGS) -c $< -o $@

$(MLIBC_CRT): $(MLIBC_PORT)/start.S | $(MLIBC_ROOT)/.installed
	$(CC) -c $< -o $@

$(MLIBC_LD): src/user/linker.ld src/arch/aarch64/layout.h | $(MLIBC_ROOT)/.installed
	$(CC) -E -P -x c -Isrc -DSODIUM_MLIBC $< -o $@

.PHONY: mlibc
mlibc: $(MLIBC_ROOT)/.installed $(MLIBC_CRT) $(MLIBC_LD) $(MLIBC_RUNTIME)

$(MLIBC_DIR)/%.elf: $(MLIBC_DIR)/%.o $(MLIBC_RUNTIME) $(MLIBC_CRT) $(MLIBC_LD)
	$(LD) -T $(MLIBC_LD) --gc-sections -nostdlib $(MLIBC_WRAPS) -o $@ $(MLIBC_CRT) \
		$(shell $(CC) -print-file-name=crtbegin.o) $(filter-out $(MLIBC_CRT),$(filter %.o,$^)) \
		$(MLIBC_LIB)/libc.a $(AARCH64_USER_LIBGCC) $(shell $(CC) -print-file-name=crtend.o)
	$(ELFEDIT) --output-abiversion 1 $@
