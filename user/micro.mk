# SPDX-License-Identifier: GPL-3.0-or-later
# The micro languages: small versions of the big ones, at home in 512 MB of memory. Included by user.mk.
TP      := third_party

# ---- Lua -----------------------------------------------------------------------------------------------------------------
$(B)/u/$(TP)/lua/onelua.c.o: UOPT += -DMAKE_LUA -DLUA_USE_POSIX -I$(TP)/lua
$(eval $(call uprog,lua,$(TP)/lua/onelua.c))

# ---- QuickJS (JavaScript) ------------------------------------------------------------------------------------------------
QJS     := quickjs.c libregexp.c libunicode.c dtoa.c quickjs-libc.c qjs.c gen/repl.c gen/standalone.c
$(B)/u/$(TP)/quickjs/%.c.o: UOPT += -D_GNU_SOURCE -DQUICKJS_NG_BUILD -DQJS_BUILD_LIBC -funsigned-char -fwrapv -I$(TP)/quickjs
$(eval $(call uprog,qjs,$(addprefix $(TP)/quickjs/,$(QJS))))

# ---- TinyCC (C), with musl and its headers as the C library: $(B)/sdk becomes /system/{include,lib} -----------------------------
TCCDEF  := -DONE_SOURCE=1 -DTCC_TARGET_X86_64=1 -DCONFIG_TCC_MUSL=1 -DCONFIG_TCC_STATIC=1 -DTCC_VERSION='"$(shell cat $(TP)/tinycc/VERSION 2>/dev/null)"' \
           -DCONFIG_TCCDIR='"/system/lib/tcc"' -DCONFIG_TCC_SYSINCLUDEPATHS='"{B}/include:/system/include"' -DCONFIG_TCC_LIBPATHS='"{B}:/system/lib"' \
           -DCONFIG_TCC_CRTPREFIX='"/system/lib"' -DCONFIG_TCC_ELFINTERP='"/lib/ld-musl-x86_64.so.1"' -DCONFIG_TCC_SWITCHES='"-static"' -Dmain=tcc_main -I$(B)/tcc
$(B)/u/$(TP)/tinycc/tcc.c.o: UOPT += $(TCCDEF)
$(B)/u/$(TP)/tinycc/tcc.c.o: $(B)/tcc/config.h
$(B)/tcc/config.h:
	@mkdir -p $(@D) && echo '// the settings are in user/micro.mk' > $@
$(eval $(call uprog,tcc,user/micro/tcc_main.c $(TP)/tinycc/tcc.c))
TCCRUN   = $(B)/user/tcc -B$(TP)/tinycc -nostdinc -I$(TP)/tinycc/include -I$(MUSL)/include -I$(TP)/tinycc -I$(B)/tcc -DTCC_TARGET_X86_64=1 -DCONFIG_TCC_MUSL=1
TCCLIB  := libtcc1.c stdatomic.c atomic.S builtin.c alloca.S alloca-bt.S tcov.c va_list.c dsohandle.c
$(B)/sdk/ok: $(B)/user/tcc
	@mkdir -p $(B)/sdk/lib/tcc $(B)/tcc/o
	@cp -rT $(MUSL)/include $(B)/sdk/include && cp -rT $(TP)/tinycc/include $(B)/sdk/lib/tcc/include
	@for f in crt1.o crti.o crtn.o libm.a libpthread.a librt.a libdl.a libutil.a libcrypt.a libresolv.a; do cp $(MUSL)/lib/$$f $(B)/sdk/lib/ || exit 1; done
	@strip -g -o $(B)/sdk/lib/libc.a $(MUSL)/lib/libc.a
	@for f in $(TCCLIB); do $(TCCRUN) -c $(TP)/tinycc/lib/$$f -o $(B)/tcc/o/$$f.o || exit 1; done
	@for f in runmain bt-exe bt-log bcheck; do $(TCCRUN) -c $(TP)/tinycc/lib/$$f.c -o $(B)/sdk/lib/tcc/$$f.o || exit 1; done
	@$(B)/user/tcc -ar rcs $(B)/sdk/lib/tcc/libtcc1.a $(patsubst %,$(B)/tcc/o/%.o,$(TCCLIB))
	@touch $@

# ---- MicroPython: built by its own makefile against musl ------------------------------------------------------------------
MPDIR   := $(TP)/micropython/ports/unix
$(B)/musl-gcc.specs: $(MUSL)/lib/musl-gcc.specs
	@sed 's|/usr/lib/musl|$(abspath $(MUSL))|g; s|Scrt1.o|crt1.o|; s|crtbeginS.o|crtbeginT.o|; s|crtendS.o|crtend.o|' $< > $@
$(B)/user/micropython: $(B)/musl-gcc.specs $(MUSL)/lib/libc.a
	@mkdir -p $(@D)
	@$(MAKE) -s -C $(TP)/micropython/mpy-cross BUILD=$(abspath $(B))/mpy-cross > $(B)/micropython.log
	@$(MAKE) -s -C $(MPDIR) $(if $(wildcard $(B)/micropython/main.o),-W $(abspath $(B))/micropython/main.o) VARIANT=standard BUILD=$(abspath $(B))/micropython CC="gcc -specs=$(abspath $<)" MICROPY_MPYCROSS=$(abspath $(B))/mpy-cross/mpy-cross MICROPY_MPYCROSS_DEPENDENCY= \
	   MICROPY_PY_FFI=0 CWARN=-w CFLAGS_EXTRA="-D_GNU_SOURCE -I$(abspath user/micro/compat)" COPT="-O2 -DNDEBUG -fno-pie -fcf-protection=none -fdata-sections -ffunction-sections" LDFLAGS_EXTRA="-static -no-pie" >> $(B)/micropython.log
	@cp $(B)/micropython/micropython $@

# ---- Micro Java, Micro C++, Micro Rust: an interpreter of our own ------------------------------------------------------------
MICROSRC := $(addprefix user/micro/,main.c core.c lex.c run.c iter.c thread.c regex.c java.c javalib.c javacoll.c javatext.c rust.c rustlink.c rustrun.c rustfmt.c rustlib.c rustcoll.c cpp.c cppexpr.c cpprun.c cpplib.c cppcoll.c cppalgo.c cppmore.c cpptext.c)
$(B)/micro/names.h: $(MICROSRC) $(wildcard user/micro/*.h)
	@mkdir -p $(@D)
	@{ echo '// made by user/micro.mk: every N_name that the sources use'; echo '#define NAMES(X) \'; \
	   { grep -ohE '\bN_[A-Za-z_][A-Za-z_0-9]*|X\(java[a-z.]*, [A-Za-z]+' $^ | sed -E 's/^(N_|.*, )//'; grep -ohE '\b(D|ALSO|FN)\([A-Za-z_][A-Za-z_0-9]*(, [A-Za-z_][A-Za-z_0-9]*)?\)' user/micro/rust*.c | grep -vE '\((p|n|x|parent|name)(, |\))' | sed -E 's/^[A-Z]+\(//; s/\)//; s/, /\n/'; } | grep -v '^none$$' | sort -u | sed -E 's/(.*)/    X(\1) \\/'; echo; echo '#define X(n) N_##n,'; echo 'enum { N_none, NAMES(X) };'; echo '#undef X'; } > $@.new
	@if cmp -s $@.new $@; then true; else mv -f $@.new $@; fi
$(call uobj,$(MICROSRC)) $(call hobj,$(MICROSRC)): $(B)/micro/names.h
$(call uobj,$(MICROSRC)) $(call hobj,$(MICROSRC)): UOPT += -I$(B)/micro
$(call uobj,$(filter %/run.c %/core.c %/iter.c %/rustrun.c %/cpprun.c %/cppcoll.c,$(MICROSRC))): UOPT += -O2
$(call uobj,user/micro/javalib.c) $(call hobj,user/micro/javalib.c): user/micro/prelude.java
$(call uobj,user/micro/rust.c) $(call hobj,user/micro/rust.c): user/micro/prelude.rs
$(call uobj,user/micro/cpp.c) $(call hobj,user/micro/cpp.c): user/micro/prelude.cpp
$(eval $(call uprog,micro,$(MICROSRC)))
$(B)/host/micro: $(call hobj,$(MICROSRC))
	@mkdir -p $(@D)
	@$(CC) $(HSAN) $^ -lm -lpthread -o $@

MICRO   := lua qjs tcc micropython micro
