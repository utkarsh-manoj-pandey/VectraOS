# SPDX-License-Identifier: GPL-3.0-or-later
# The desktop (aura), its toolkit, and the apps, which share one program called vapps. Included by user.mk.
AURALIB := $(addprefix user/aura/,draw.c pixin.c pack.c text.c icons.c theme.c wall.c util.c ui.c proto.c keymap.c looks.c cursor.c) third_party/miniz/miniz.c
DESKSRC := $(addprefix user/aura/,server.c shell.c parts.c greet.c sound.c touch.c)
APPSRC  := $(wildcard user/apps/*.c)
SQLITE  := third_party/sqlite/sqlite-amalgamation-3550000/sqlite3.c
$(B)/u/$(SQLITE).o $(B)/h/$(SQLITE).o: UOPT += -Os -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_DEPRECATED -DSQLITE_OMIT_SHARED_CACHE \
  -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_DEFAULT_CACHE_SIZE=-1500 -DSQLITE_MAX_MMAP_SIZE=0 -DSQLITE_ENABLE_DBSTAT_VTAB -DSQLITE_ENABLE_FTS5 \
  -DSQLITE_ENABLE_RTREE -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_LIKE_DOESNT_MATCH_BLOBS -DSQLITE_DEFAULT_SYNCHRONOUS=2 -DHAVE_USLEEP=1
WEBPSRC := $(foreach d,sharpyuv src/dec src/dsp src/enc src/utils src/demux,$(filter-out %_mips32.c %_mips_dsp_r2.c %_msa.c %_neon.c,$(wildcard third_party/libwebp/$(d)/*.c)))
$(call uobj,$(WEBPSRC)) $(call hobj,$(WEBPSRC)): UOPT += -Ithird_party/libwebp -DNDEBUG
$(B)/u/libwebp.a: $(call uobj,$(WEBPSRC))
	@ar rcs $@ $^
$(B)/h/libwebp.a: $(call hobj,$(WEBPSRC))
	@ar rcs $@ $^
APPALL  := $(AURALIB) user/aura/client.c $(APPSRC) user/lib/calc.c user/lib/http.c $(SQLITE)
$(B)/u/user/apps/pixmore.c.o $(B)/h/user/apps/pixmore.c.o $(B)/u/user/apps/pixout.c.o $(B)/h/user/apps/pixout.c.o: UOPT += -Ithird_party/libwebp/src
$(B)/u/user/aura/%.c.o $(B)/u/user/apps/%.c.o: UOPT += -Iuser/aura -Wno-format-overflow
$(B)/h/user/aura/%.c.o $(B)/h/user/apps/%.c.o: UOPT += -Iuser/aura -Wno-format-overflow
$(B)/u/user/apps/media.c.o $(B)/h/user/apps/media.c.o: UOPT += -fwrapv      # the decoders shift negative numbers
$(eval $(call uprog,aura,$(AURALIB) $(DESKSRC) user/lib/calc.c))
$(eval $(call uprog,vapps,$(APPALL),$(B)/u/libbearssl.a $(B)/u/libwebp.a))
$(eval $(call uprog,boxed,$(AURALIB) user/aura/client.c tests/boxed.c))
$(B)/u/tests/boxed.c.o: UOPT += -Iuser/aura
$(eval $(call uprog,camera_guest,tests/camera_guest.c))

# The same programs for the build machine, with memory checkers; the tests run them in memory.
$(B)/h/user/lib/http.c.o: UOPT += -DVX_TEST
$(B)/host/aura: $(call hobj,$(AURALIB) $(DESKSRC) user/lib/calc.c)
	@mkdir -p $(@D)
	@$(CC) $(HSAN) $^ -lm -o $@
$(B)/h/tests/camera_host.c.o: UOPT += -Iuser/aura -Iuser/apps
$(B)/host/vapps: $(call hobj,$(APPALL) tests/camera_host.c) $(B)/h/libbearssl.a $(B)/h/libwebp.a
	@mkdir -p $(@D)
	@$(CC) $(HSAN) $^ -lm -o $@

$(B)/host/pixels: tests/pixels_host.c $(call hobj,$(AURALIB))
	@mkdir -p $(@D)
	@$(CC) $(HSAN) -O2 -g -Iuser/include -Iuser/aura $^ -lm -o $@

$(B)/host/web: tests/web_host.c user/apps/web.h $(call hobj,$(filter-out user/apps/main.c,$(APPALL))) $(B)/h/libbearssl.a $(B)/h/libwebp.a
	@mkdir -p $(@D)
	@$(CC) $(HSAN) -O1 -g -w -Iuser/include -Iuser/aura -Iuser/apps -Iuser/lib tests/web_host.c $(filter %.o %.a,$^) -lm -o $@

# Fonts: Inter for the interface, JetBrains Mono for code, Liberation Serif for documents.
FONTS   := $(addprefix third_party/inter/extras/ttf/Inter-,Regular.ttf Medium.ttf SemiBold.ttf Italic.ttf BoldItalic.ttf) \
           $(addprefix third_party/jetbrains-mono/fonts/ttf/JetBrainsMono-,Regular.ttf Bold.ttf)
SERIF   := Regular Bold Italic BoldItalic
$(B)/share/fonts/ok: $(FONTS) $(patsubst %,third_party/liberation-fonts/LiberationSerif-%.ttf,$(SERIF))
	@mkdir -p $(@D)
	@cp $(FONTS) $(@D)/
	@$(foreach f,$(SERIF),cp third_party/liberation-fonts/LiberationSerif-$(f).ttf $(@D)/Serif-$(f).ttf;)
	@touch $@

# Versions of the light programming languages, for the Languages app
$(B)/share/light: tools/light_versions.py tools/sources.lock third_party/tinycc/VERSION user/micro/main.c
	@mkdir -p $(@D)
	@python3 tools/light_versions.py > $@

# The pages of the Help app
$(B)/share/help/ok: $(wildcard assets/help/*.md)
	@mkdir -p $(@D)
	@cp $^ $(@D)/
	@touch $@

# The texts of Vectra System Guide, which the command "man" shows too
$(B)/share/guide: $(wildcard assets/guide/*.txt) tools/mkguide.py $(B)/user/box
	@python3 tools/mkguide.py $(B)/user/box $@

# What Vectra OS Assistant answers to frequent questions
$(B)/share/assistant: assets/assistant/answers.txt
	@mkdir -p $(@D)
	@cp $< $@

# What Vectra Antivirus looks for, scrambled: otherwise every scanner, this one too, would find the rules themselves
$(B)/share/antivirus/rules: assets/antivirus/rules.txt
	@mkdir -p $(@D)
	@python3 -c "import sys; sys.stdout.buffer.write(bytes(b ^ 0x2A for b in open('$<', 'rb').read()))" > $@

# The licences of the parts that others wrote
$(B)/share/licenses/ok: tools/gen_licenses.py tools/sources.lock LICENSE
	@python3 tools/gen_licenses.py -o $(@D)
	@touch $@

DESKTOP := $(B)/user/aura $(B)/user/vapps $(B)/share/fonts/ok $(B)/share/light $(B)/share/help/ok $(B)/share/licenses/ok $(B)/share/antivirus/rules $(B)/share/guide $(B)/share/assistant
