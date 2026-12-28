# The P4's web browser: NetSurf, its libraries, the picture decoders and what ties them to the P4 (front/)
#   make            for this computer: build/host/libweb.a for its own tests, and libweb.so, which the simulator of the P4 brings in
#   make p4         for the P4: build/p4/web.bin, for its flash (needs the ESP-IDF's compiler)
#   make test       the engine over its own pages (test/check.py); make san-test: the same under the checks for misused memory
T ?= host
O := build/$(T)
N := tree/netsurf
PY ?= python3

NS := $(addprefix $(N)/content/,content.c content_factory.c fetch.c hlcache.c llcache.c mimesniff.c no_backing_store.c textsearch.c urldb.c \
	fetchers/data.c fetchers/resource.c $(addprefix fetchers/about/,about.c blank.c query.c query_auth.c query_fetcherror.c query_timeout.c) \
	$(addprefix handlers/,css/css.c css/css_fx.c css/hints.c css/internal.c css/select.c text/textplain.c image/gif.c image/svg.c \
	javascript/content.c javascript/fetcher.c javascript/none/none.c) \
	$(addprefix handlers/html/,box_construct.c box_inspect.c box_manipulate.c box_normalise.c box_special.c box_textarea.c canvas.c css.c css_fetcher.c \
	dom_event.c font.c form.c forms.c html.c imagemap.c inline_svg.c interaction.c layout.c layout_flex.c layout_grid.c media.c object.c rebuild.c redraw.c \
	redraw_border.c script.c shadow.c table.c textselection.c webfont.c)) \
	$(addprefix $(N)/desktop/,bitmap.c browser.c browser_history.c browser_window.c cw_helper.c download.c frames.c gui_factory.c knockout.c mouse.c netsurf.c \
	plot_style.c print.c save_text.c scrollbar.c search.c selection.c system_colour.c textarea.c textinput.c version.c) \
	$(addprefix $(N)/utils/,bloom.c corestrings.c hashmap.c hashtable.c idna.c libdom.c log.c messages.c nscolour.c nsoption.c punycode.c ssl_certs.c talloc.c \
	time.c url.c useragent.c utf8.c utils.c) $(wildcard $(N)/utils/http/*.c) $(wildcard $(N)/utils/nsurl/*.c) \
	$(N)/frontends/framebuffer/fbfx.c
LIBS := libwapcaplet libparserutils libhubbub libcss libdom libnsutils libnsgif libnspsl libnsfb
LIB := $(foreach l,$(LIBS),$(shell find tree/$(l)/src -name '*.c' | grep -v -E '_gen\.c|/surface/(able|linux|sdl|vnc|wld|x)|/palette_test|make-|css_property_parser_gen|/surface/svga|/plot/common\.c|-common\.c|/plot/(1bpp|4bpp|8bpp|16bpp|24bpp)\.c' | sort))
LIB += tree/libdom/bindings/hubbub/parser.c
DEC := $(wildcard dec/zlib/*.c) $(wildcard dec/libpng/*.c) $(filter-out %enc.c %enc_sse2.c dec/libwebp/src/dsp/cost% dec/libwebp/src/dsp/enc% dec/libwebp/src/dsp/ssim% dec/libwebp/src/dsp/lossless_enc% dec/libwebp/src/utils/bit_writer% dec/libwebp/src/utils/huffman_encode% dec/libwebp/src/utils/quant_levels_utils% %sse41.c %avx2.c %neon.c %mips32.c %mips_dsp_r2.c %msa.c,$(wildcard dec/libwebp/src/*/*.c)) dec/plutosvg/plutosvg.c $(wildcard dec/plutovg/*.c) \
	$(addprefix dec/libjpeg/,jaricom.c jcomapi.c jdapimin.c jdapistd.c jdatasrc.c jdcoefct.c jdcolor.c jddctmgr.c jdhuff.c jdinput.c jdmainct.c jdmarker.c \
	jdmaster.c jdmerge.c jdphuff.c jdpostct.c jdsample.c jerror.c jidctflt.c jidctfst.c jidctint.c jidctred.c jmemmgr.c jmemnobs.c jquant1.c jquant2.c jutils.c jdarith.c)
OWN := $(wildcard front/*.c)
SRC := $(NS) $(LIB) $(DEC) $(OWN)
ifeq ($(T),p4)
SRC += p4/sys.c dec/tlsf/tlsf.c
endif
OBJ := $(SRC:%.c=$(O)/%.o) $(O)/own.o

ifeq ($(T),p4)
CC := riscv32-esp-elf-gcc
AR := riscv32-esp-elf-ar
ARCH := -march=rv32imafc_zicsr_zifencei -mabi=ilp32f
OPT ?= -Os
P4 := -Iconf/p4 -U__INT32_TYPE__ -D__INT32_TYPE__=int -U__UINT32_TYPE__ -D"__UINT32_TYPE__=unsigned int" -Wno-builtin-macro-redefined -DWEB_ALONE -Idec/tlsf
else
CC ?= cc
AR ?= ar
OPT ?= -O1 -g
PIC := -fPIC
endif

DEF := -D_GNU_SOURCE -DNDEBUG -Dnsframebuffer -DWITH_GIF -DWITH_NS_SVG -DWITH_NSPSL -DWITHOUT_ICONV_FILTER -DSTMTEXPR=1 -D_ALIGNED="__attribute__((aligned))" \
	-DNETSURF_LOG_LEVEL=CRITICAL -DNETSURF_BUILTIN_LOG_FILTER='""' -DNETSURF_BUILTIN_VERBOSE_FILTER='""' -DNETSURF_HOMEPAGE='"about:blank"' \
	-DBITS_IN_JSAMPLE=8 -DUTF8PROC_STATIC
INC := -Iconf -I$(N) -I$(N)/include -I$(N)/content/handlers -I$(N)/content -I$(N)/frontends $(foreach l,$(LIBS),-Itree/$(l)/include) \
	-Itree/libdom/bindings/hubbub -Itree/libdom/bindings -Idec/zlib -Idec/libpng -Idec/libjpeg -Idec/libwebp/src -Idec/libwebp -Idec/plutovg -Idec/plutosvg -Iapi -Ifront
CF := $(ARCH) $(P4) $(PIC) $(OPT) -std=gnu11 -ffunction-sections -fdata-sections -fno-strict-aliasing $(DEF) $(EXTRA)

# (others' files: only what is sure to be wrong, and what each was made from)
QW := -MMD -MP -Werror=implicit-function-declaration -Werror=int-conversion -Werror=incompatible-pointer-types -Werror=return-type

all: $(O)/libweb.a $(O)/libweb.so
p4:
	$(MAKE) T=p4 build/p4/web.bin
$(O)/web.elf: $(O)/libweb.a p4/web.ld
	$(CC) $(ARCH) -nostartfiles -Wl,--gc-sections -Wl,--emit-relocs -Wl,--no-relax-gp -Wl,-T,p4/web.ld -Wl,-Map,$(O)/web.map -Wl,--no-warn-rwx-segments \
		-Wl,--whole-archive $(O)/front/front.o $(O)/p4/sys.o -Wl,--no-whole-archive $(O)/libweb.a -lm -lc -lgcc -o $@
$(O)/web.bin: $(O)/web.elf fonts/web.fonts pack.py
	$(PY) pack.py $< fonts/web.fonts $@
$(O)/libweb.a: $(OBJ)
	@rm -f $@
	$(AR) rcs $@ $(OBJ)
WRAP := -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup,--wrap=strndup
$(O)/libweb.so: $(O)/libweb.a api/only.map test/drop.c
	$(CC) $(OPT) -fPIC -Wall -Wextra -shared -Wl,-Bsymbolic -Wl,--version-script=api/only.map -Wl,--gc-sections -Wl,-u,web_engine $(WRAP) -Wl,--wrap=iconv_open,--wrap=iconv_close test/drop.c $(O)/libweb.a -lm -o $@
$(O)/own.c: gen.py $(wildcard own/*) $(wildcard $(N)/resources/*)
	@mkdir -p $(O)
	$(PY) gen.py tree own $@
$(O)/own.o: $(O)/own.c
	$(CC) $(CF) -Iapi -Ifront -c $< -o $@
$(O)/front/%.o: front/%.c $(wildcard front/*.h)
	@mkdir -p $(@D)
	$(CC) $(CF) -MMD -MP -Wall -Wextra -Wno-unused-parameter $(INC) -c $< -o $@
$(O)/p4/%.o: p4/%.c
	@mkdir -p $(@D)
	$(CC) $(CF) -MMD -MP -Wall -Wextra $(INC) -c $< -o $@
# (what is drawn within what is drawn: each step in has as little on the stack as can be)
$(O)/$(N)/content/handlers/html/redraw.o $(O)/$(N)/content/handlers/html/layout.o $(O)/$(N)/content/handlers/html/layout_flex.o \
$(O)/$(N)/content/handlers/html/layout_grid.o: APART := -fno-inline-functions-called-once
$(O)/$(N)/%.o: $(N)/%.c
	@mkdir -p $(@D)
	$(CC) $(CF) $(APART) $(QW) $(INC) -c $< -o $@
$(O)/dec/pluto%.o: dec/pluto%.c dec/plutovg/pool.h
	@mkdir -p $(@D)
	$(CC) $(CF) $(QW) -include dec/plutovg/pool.h -Idec/plutovg -Idec/plutosvg -Iapi -Ifront -c $< -o $@
$(O)/dec/%.o: dec/%.c
	@mkdir -p $(@D)
	$(CC) $(CF) $(QW) $(INC) -I$(dir $<) -c $< -o $@
# (each library sees its own src first: some have files of the same names)
define lib
$(O)/tree/$(1)/%.o: tree/$(1)/%.c
	@mkdir -p $$(@D)
	$$(CC) $$(CF) $$(QW) -Itree/$(1)/src -Itree/$(1)/include $$(INC) -c $$< -o $$@
endef
$(foreach l,$(LIBS),$(eval $(call lib,$(l))))
-include $(OBJ:.o=.d)
# (the test has the engine's memory counted, and short when it is to be)
$(O)/run: test/run.c test/heap.c $(O)/libweb.a
	$(CC) $(OPT) -w -Iapi -Ifront -o $@ test/run.c test/heap.c $(WRAP) \
		$(O)/libweb.a -lm
$(O)/test_%: test/%.c $(O)/libweb.a
	$(CC) $(OPT) -Wall $(INC) -o $@ $< $(O)/libweb.a -lm
test: $(O)/run $(O)/test_cookies $(O)/test_ads
	$(O)/test_cookies
	$(O)/test_ads
	$(PY) test/check.py $(O)/run $(STORMS)
SAN := T=san OPT="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize=alignment"
san-test:
	ASAN_OPTIONS=detect_leaks=0:allocator_may_return_null=1 UBSAN_OPTIONS=print_stacktrace=1 $(MAKE) $(SAN) STORMS=1 test
clean:
	rm -rf build
.PHONY: all p4 test san-test clean
