# SPDX-License-Identifier: GPL-3.0-or-later
# VectraOS build.
#   make setup      fetch the tools, the sources of other projects and the language packages (once)
#   make iso        build/vectra.iso, with everything
#   make iso-small  build/vectra-small.iso, without the full programming languages
#   make run        try build/vectra.iso in a window
#   make check      the quick tests (a few minutes); tests/README.md describes all of them
CC      := gcc
LD      := ld
B       := build
KDEBUG  :=
KFLAGS  := -std=gnu11 -ffreestanding -fpie -mcmodel=small -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mno-80387 -msoft-float \
           -O2 -g -fno-omit-frame-pointer -fno-strict-aliasing -fno-stack-protector -fno-delete-null-pointer-checks -fcf-protection=none \
           -Wall -Wextra -Wno-cast-function-type -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare -Ikernel/include $(if $(KDEBUG),-DDEBUG_SLAB)
KSRC    := $(shell find kernel -name '*.c') kernel/arch/entry.S
KOBJ    := $(patsubst %,$(B)/%.o,$(KSRC))

all: iso
setup:
	python3 tools/setup_toolchain.py
	python3 tools/fetch_sources.py
	@$(MAKE) -s $(B)/host/vecfs
	python3 tools/build_langs.py
kernel: $(B)/vectra.elf
$(B)/kernel/crypto/aesni.c.o: KFLAGS := $(filter-out -mno-sse -mno-sse2 -mno-80387 -msoft-float,$(KFLAGS)) -msse2 -maes -mstackrealign
$(B)/kernel/%.c.o: kernel/%.c Makefile
	@mkdir -p $(@D)
	@$(CC) $(KFLAGS) -MMD -c $< -o $@
$(B)/kernel/%.S.o: kernel/%.S
	@mkdir -p $(@D)
	@$(CC) $(KFLAGS) -c $< -o $@
$(B)/vectra.elf: $(KOBJ) kernel/linker.ld
	@$(LD) -T kernel/linker.ld -pie --no-dynamic-linker -z text -z max-page-size=4096 -z noexecstack -o $@.debug $(KOBJ)
	@strip -o $@ $@.debug
	@printf '\003' | dd of=$@ bs=1 seek=16 conv=notrunc status=none
	@echo "kernel: $$(stat -c %s $@) bytes"
clean:
	rm -rf $(B)
.PHONY: all setup kernel clean
-include $(KOBJ:.o=.d)

# ---- userland: static programs against musl ---------------------------------------------------------------------------
T       := .toolchain/root
MUSL    := $(T)/usr/lib/musl
UINC    := -nostdinc -isystem $(MUSL)/include -isystem $(shell $(CC) -print-file-name=include)
UFLAGS  := -O2 -g -static -fno-pie -fno-stack-protector -fcf-protection=none $(UINC) -Wall -Wno-unused-result -Wno-missing-field-initializers
ULINK    = -nostdlib -static -no-pie $(MUSL)/lib/crt1.o $(MUSL)/lib/crti.o $(1) $(MUSL)/lib/libc.a -lgcc -lgcc_eh $(MUSL)/lib/libc.a $(MUSL)/lib/crtn.o

$(B)/user/ktest: user/ktest/ktest.c user/ktest/rules.c user/ktest/disk.c
	@mkdir -p $(@D)
	@$(CC) $(UFLAGS) -c $< -o $@.o && $(CC) $(call ULINK,$@.o) -o $@
$(B)/host/vecfs: user/vecfs/vecfs.c kernel/include/vecfs_format.h
	@mkdir -p $(@D)
	@$(CC) -O2 -Wall -Wextra -pthread -o $@ $<

include user/user.mk

# ---- self test image: ktest runs as pid 1 ---------------------------------------------------------------------------------
$(B)/ktest.iso: $(B)/vectra.elf $(B)/user/ktest $(B)/host/vecfs tools/mkiso.py
	@rm -rf $(B)/ktest-root && mkdir -p $(B)/ktest-root/bin && strip -o $(B)/ktest-root/bin/ktest $(B)/user/ktest && ln -s ktest $(B)/ktest-root/bin/init
	@truncate -s 16M $(B)/ktest-root/empty.img && $(B)/host/vecfs mkfs -L space $(B)/ktest-root/empty.img > /dev/null
	@rm -f $(B)/ktest.img && $(B)/host/vecfs mkfs -r -L ktest -d $(B)/ktest-root $(B)/ktest.img
	@python3 tools/mkiso.py -o $@ --system $(B)/ktest.img --cmdline "verbose panic=exit $(KTEST_ARGS)"
