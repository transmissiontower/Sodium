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
		$(MLIBC_PORT)/sysdeps.cpp src/user/runtime/libapi.h $(wildcard src/abi/*.h)
	cp $(MLIBC_PORT)/meson.build $(MLIBC_PORT)/sysdeps.cpp $(MLIBC_SRC)/sysdeps/demo/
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
	cp $(MLIBC_SRC)/LICENSE $(MLIBC_ROOT)/usr/MLIBC-LICENSE
	touch $@

.PHONY: mlibc
mlibc: $(MLIBC_ROOT)/.installed
