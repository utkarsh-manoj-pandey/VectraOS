# SPDX-License-Identifier: GPL-3.0-or-later
# Rules for the programs of VectraOS. Included by the main Makefile.
# build/u holds objects for VectraOS (musl, static), build/h the same code for the build machine with sanitizers (used by tests/).
UDEFS   := -Iuser/include -Iuser/lib -Ithird_party/bearssl/inc -Ithird_party/bearssl/src -Ithird_party/miniz
UOPT    := -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -Wno-misleading-indentation -Wno-format-truncation -Wno-stringop-truncation
HSAN    := -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer

$(B)/u/third_party/%.c.o: third_party/%.c
	@mkdir -p $(@D)
	@$(CC) $(UFLAGS) $(UDEFS) $(UOPT) -w -c $< -o $@
$(B)/u/%.c.o: %.c
	@mkdir -p $(@D)
	@$(CC) $(UFLAGS) $(UDEFS) $(UOPT) -MMD -c $< -o $@
$(B)/h/third_party/%.c.o: third_party/%.c
	@mkdir -p $(@D)
	@$(CC) -O2 $(UDEFS) -w -c $< -o $@
$(B)/h/%.c.o: %.c
	@mkdir -p $(@D)
	@$(CC) -O1 -g $(HSAN) $(UDEFS) $(UOPT) -DVX_HOST -Wall -Wno-unused-result -MMD -c $< -o $@

uobj     = $(patsubst %,$(B)/u/%.o,$(1))
hobj     = $(patsubst %,$(B)/h/%.o,$(1))

# $(call uprog,NAME,SOURCES,LIBRARIES)
define uprog
$(B)/user/$(1): $(call uobj,$(2)) $(3) $(MUSL)/lib/libc.a
	@mkdir -p $$(@D)
	@$(CC) -Wl,--gc-sections $$(call ULINK,$$^) -o $$@
UOBJS += $(call uobj,$(2))
endef

BRSRC   := $(shell find third_party/bearssl/src -name '*.c' 2>/dev/null)
$(B)/u/libbearssl.a: $(call uobj,$(BRSRC))
	@ar rcs $@ $^
$(B)/h/libbearssl.a: $(call hobj,$(BRSRC))
	@ar rcs $@ $^

BOXSRC  := $(wildcard user/box/*.c) user/lib/calc.c user/lib/http.c third_party/miniz/miniz.c
$(eval $(call uprog,box,$(BOXSRC),$(B)/u/libbearssl.a))
$(eval $(call uprog,init,user/base/init.c))
$(eval $(call uprog,vsysd,user/base/vsysd.c))
$(eval $(call uprog,vsh,user/base/vsh.c))
$(eval $(call uprog,sudo,user/base/sudo.c))
$(eval $(call uprog,login-shell,user/base/login.c))
$(eval $(call uprog,lang,user/base/lang.c))
$(eval $(call uprog,vinstall,user/base/vinstall.c))
$(eval $(call uprog,vdisk,user/base/vdisk.c))

$(B)/host/box: $(call hobj,$(BOXSRC)) $(B)/h/libbearssl.a
	@mkdir -p $(@D)
	@$(CC) $(HSAN) $^ -lm -o $@

$(B)/host/vdisk: user/base/vdisk.c user/lib/mkfat.h $(B)/host/vecfs
	@mkdir -p $(@D)
	@$(CC) -O1 -g $(HSAN) $(UDEFS) $(UOPT) -Wall -Wno-unused-result -DVECFS_TOOL='"$(CURDIR)/$(B)/host/vecfs"' $< -o $@
$(eval $(call uprog,vecfs,user/vecfs/vecfs.c))
include user/micro.mk
include user/desktop.mk

SYSPROGS := box init vsysd vsh sudo login-shell lang vecfs vinstall vdisk $(MICRO)
# The language pack is built from the packages that `make setup` has downloaded. One of them holds the list of certificate
# authorities, which every image needs.
CERTS := $(B)/langs-root/etc/ssl/certs/ca-certificates.crt
$(CERTS): | $(B)/host/vecfs
	python3 tools/build_langs.py --locked --stage
$(B)/langs.img: | $(CERTS) $(B)/host/vecfs
	python3 tools/build_langs.py --repack
$(B)/system.img: | $(CERTS)
$(B)/system.img: $(addprefix $(B)/user/,$(SYSPROGS)) $(DESKTOP) $(B)/sdk/ok $(B)/host/vecfs $(B)/vectra.elf tools/mksystem.py
	@B=$(B) python3 tools/mksystem.py -o $@
$(B)/vectra.iso: $(B)/vectra.elf $(B)/system.img boot/limine.conf tools/mkiso.py $(B)/langs.img
	@python3 tools/mkiso.py -o $@ --system $(B)/system.img --pack $(B)/langs.img
iso: $(B)/vectra.iso
$(B)/vectra-small.iso: $(B)/vectra.elf $(B)/system.img boot/limine.conf tools/mkiso.py
	@python3 tools/mkiso.py -o $@ --system $(B)/system.img
iso-small: $(B)/vectra-small.iso
run: $(B)/vectra.iso
	python3 tools/run.py
# The quick tests, two at a time; tests/README.md describes all of them.
check: $(B)/host/box $(B)/host/micro $(B)/host/vapps $(B)/host/vdisk $(B)/host/vecfs $(B)/user/vsh $(B)/ktest.iso
	@python3 tools/dev/pool.py -j 2 -t 400 'kernel: python3 tools/vm.py --iso build/ktest.iso --tail 3 -- "wait ktest: \d+ passed, 0 failed 90"' 'crypto: python3 tests/crypto.py' \
	  'tools: python3 tests/tools.py' 'shell: python3 tests/shell.py' 'disks: python3 tests/vdisk.py' 'push: python3 tests/push.py' 'micro: python3 tests/micro.py' 'pages: python3 tests/radix.py' 'apps: python3 tests/apps.py'
.PHONY: iso iso-small run check
-include $(UOBJS:.o=.d) $(patsubst %,$(B)/h/%.d,$(filter user/%,$(BOXSRC) $(APPALL) $(DESKSRC) $(MICROSRC)))
