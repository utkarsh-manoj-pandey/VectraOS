# SPDX-License-Identifier: GPL-3.0-or-later
# The desktop (aura), its toolkit, and the apps, which share one program called vapps. Included by user.mk.
AURALIB := $(addprefix user/aura/,draw.c text.c icons.c theme.c wall.c util.c ui.c proto.c keymap.c looks.c cursor.c)
DESKSRC := $(addprefix user/aura/,server.c shell.c greet.c sound.c)
APPSRC  := $(wildcard user/apps/*.c)
APPALL  := $(AURALIB) user/aura/client.c $(APPSRC) user/lib/calc.c user/lib/http.c third_party/miniz/miniz.c
$(B)/u/user/aura/%.c.o $(B)/u/user/apps/%.c.o: UOPT += -Iuser/aura -Wno-format-overflow
$(B)/h/user/aura/%.c.o $(B)/h/user/apps/%.c.o: UOPT += -Iuser/aura -Wno-format-overflow
$(B)/u/user/apps/media.c.o $(B)/h/user/apps/media.c.o: UOPT += -fwrapv      # the decoders shift negative numbers
$(eval $(call uprog,aura,$(AURALIB) $(DESKSRC) user/lib/calc.c))
$(eval $(call uprog,vapps,$(APPALL),$(B)/u/libbearssl.a))
$(eval $(call uprog,boxed,$(AURALIB) user/aura/client.c tests/boxed.c))
$(B)/u/tests/boxed.c.o: UOPT += -Iuser/aura
$(eval $(call uprog,camera_guest,tests/camera_guest.c))

# The same programs for the build machine, with memory checkers; the tests run them in memory.
$(B)/h/user/lib/http.c.o: UOPT += -DVX_TEST
$(B)/host/aura: $(call hobj,$(AURALIB) $(DESKSRC) user/lib/calc.c)
	@mkdir -p $(@D)
	@$(CC) $(HSAN) $^ -lm -o $@
$(B)/h/tests/camera_host.c.o: UOPT += -Iuser/aura -Iuser/apps
$(B)/host/vapps: $(call hobj,$(APPALL) tests/camera_host.c) $(B)/h/libbearssl.a
	@mkdir -p $(@D)
	@$(CC) $(HSAN) $^ -lm -o $@

$(B)/host/web: tests/web_host.c user/apps/web.h $(call hobj,$(filter-out user/apps/main.c,$(APPALL))) $(B)/h/libbearssl.a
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

# The licences of the parts that others wrote
$(B)/share/licenses/ok: tools/gen_licenses.py tools/sources.lock LICENSE
	@python3 tools/gen_licenses.py -o $(@D)
	@touch $@

DESKTOP := $(B)/user/aura $(B)/user/vapps $(B)/share/fonts/ok $(B)/share/light $(B)/share/help/ok $(B)/share/licenses/ok
