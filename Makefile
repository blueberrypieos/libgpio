# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The Blueberry Pie OS Authors
#
# make [O=DIR] [KERNEL_DEV=DIR] [PIE_SDK=DIR] [PIETOOLCHAIN=DIR]
# make check [O=DIR]
# make install DESTDIR=DIR [O=DIR]

PIETOOLCHAIN ?= /usr/lib/pietoolchain
PIE_SDK ?= $(PIETOOLCHAIN)/toolchain/sdk/MacOSX.platform/Developer/SDKs/MacOSX.sdk
KERNEL_DEV ?= /var/lib/pietoolchain/cross-root
O ?= build
override O := $(abspath $(O))
override KERNEL_DEV := $(abspath $(KERNEL_DEV))
override PIE_SDK := $(abspath $(PIE_SDK))

PIE_CC ?= $(PIETOOLCHAIN)/toolchain/bin/cc
PIE_CXX ?= $(PIETOOLCHAIN)/toolchain/bin/c++
PIE_NM ?= $(PIETOOLCHAIN)/toolchain/prefix/bin/aarch64-apple-darwin-nm
PIE_OTOOL ?= $(PIETOOLCHAIN)/toolchain/prefix/bin/aarch64-apple-darwin-otool
TARGET := -arch arm64 -mcpu=generic -mmacosx-version-min=26.5
CFLAGS ?= $(TARGET) -Os -g
LDFLAGS ?= $(TARGET)
SDKDIR := $(O)/sdk
PRIVATE_HEADERS := $(KERNEL_DEV)/System/Library/Frameworks/Kernel.framework/Versions/A/PrivateHeaders
GPIO_CFLAGS = $(CFLAGS) -isysroot $(SDKDIR) -std=c11 -Wall -Wextra -Werror \
	-fvisibility=hidden -I$(CURDIR)/include -I$(PRIVATE_HEADERS)
GPIO_LDFLAGS = $(LDFLAGS) -isysroot $(SDKDIR)
SOURCES := lib/abi.c lib/chip.c lib/queue.c lib/request.c
OBJECTS := $(patsubst lib/%.c,$(O)/lib/%.o,$(SOURCES))
DYLIB := $(O)/lib/libgpio.1.dylib
CHECKDIR := $(O)/check

all: $(DYLIB)

$(SDKDIR)/.stamp:
	rm -rf $(SDKDIR)
	mkdir -p $(SDKDIR)
	cp -a $(PIE_SDK)/. $(SDKDIR)/
	set -e; for d in System usr/include usr/lib; do \
		[ -d $(KERNEL_DEV)/$$d ] || continue; \
		mkdir -p $(SDKDIR)/$$d; \
		cp -a $(KERNEL_DEV)/$$d/. $(SDKDIR)/$$d/; \
	done
	touch $@

$(O)/lib/%.o: lib/%.c lib/internal.h include/piegpio.h $(PRIVATE_HEADERS)/pie/PieGPIO.h | $(SDKDIR)/.stamp
	@mkdir -p $(@D)
	PIE_SDKROOT=$(SDKDIR) $(PIE_CC) $(GPIO_CFLAGS) -c $< -o $@

$(DYLIB): $(OBJECTS)
	PIE_SDKROOT=$(SDKDIR) $(PIE_CC) $(GPIO_LDFLAGS) -dynamiclib \
		-install_name /usr/lib/libgpio.1.dylib -compatibility_version 1 -current_version 1.0 \
		$(OBJECTS) -framework IOKit -framework CoreFoundation -o $@

check: $(DYLIB)
	@mkdir -p $(CHECKDIR)
	@set -eu; \
		printf '%s\n' 'check: exported symbols'; \
		$(PIE_NM) -gU $(DYLIB) > $(CHECKDIR)/nm.txt; \
		awk 'NF { print $$NF }' $(CHECKDIR)/nm.txt | sed 's/^_//' | LC_ALL=C sort > $(CHECKDIR)/exports.txt; \
		sed -nE 's/.*[ *](pie_gpio_[a-z_]+)\(.*/\1/p' include/piegpio.h | LC_ALL=C sort > $(CHECKDIR)/declared.txt; \
		printf '%s\n' 'declared:'; cat $(CHECKDIR)/declared.txt; \
		printf '%s\n' 'exported:'; cat $(CHECKDIR)/exports.txt; \
		test -s $(CHECKDIR)/declared.txt; \
		diff -u $(CHECKDIR)/declared.txt $(CHECKDIR)/exports.txt; \
		printf '%s\n' 'check: install name and linked libraries'; \
		$(PIE_OTOOL) -L $(DYLIB) > $(CHECKDIR)/libraries.txt; \
		cat $(CHECKDIR)/libraries.txt; \
		awk 'NR == 2 { if ($$1 != "/usr/lib/libgpio.1.dylib") exit 1; ok = 1 } END { if (!ok) exit 1 }' $(CHECKDIR)/libraries.txt; \
		grep -Fq '/IOKit.framework/' $(CHECKDIR)/libraries.txt; \
		grep -Fq '/CoreFoundation.framework/' $(CHECKDIR)/libraries.txt; \
		grep -Fq '/usr/lib/libSystem.B.dylib' $(CHECKDIR)/libraries.txt; \
		printf '%s\n' '#include <piegpio.h>' 'int main(void) { return 0; }' > $(CHECKDIR)/header.c; \
		printf '%s\n' 'check: standalone C11 header'; \
		PIE_SDKROOT=$(PIE_SDK) $(PIE_CC) $(CFLAGS) -isysroot $(PIE_SDK) \
			-std=c11 -Wall -Wextra -Werror -I$(CURDIR)/include -fsyntax-only $(CHECKDIR)/header.c; \
		printf '%s\n' 'check: standalone C++11 header'; \
		PIE_SDKROOT=$(PIE_SDK) $(PIE_CXX) $(CFLAGS) -isysroot $(PIE_SDK) \
			-x c++ -std=c++11 -Wall -Wextra -Werror -I$(CURDIR)/include -fsyntax-only $(CHECKDIR)/header.c; \
		printf '%s\n' 'check: passed'

install: all
	install -d $(DESTDIR)/usr/lib/pkgconfig $(DESTDIR)/usr/include
	install -m 755 $(DYLIB) $(DESTDIR)/usr/lib/
	ln -sf libgpio.1.dylib $(DESTDIR)/usr/lib/libgpio.dylib
	install -m 644 include/piegpio.h $(DESTDIR)/usr/include/
	install -m 644 libgpio.pc $(DESTDIR)/usr/lib/pkgconfig/

clean:
	rm -rf $(O)

.PHONY: all check install clean
