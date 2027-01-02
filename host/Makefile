# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
# Host tests: make -C host test
CC ?= gcc
CFLAGS ?= -O2 -g -Wall -Wextra -Werror
TL = ../components/tlink
TLSRC = $(wildcard $(TL)/src/*.c)
BIN = build

# The T-Display P4's card handling is tested with the radio's own file system: ESP-IDF's FatFs, which isn't in this
# project. It is taken from the ESP-IDF at IDF_PATH (or FATFS=: its components/fatfs), and the copy the firmware is
# built with is made of it by the same script, which takes cmake (../tools/fatfs_exfat.cmake). Without either that test
# is left out, and says so
FATFS ?= $(IDF_PATH)/components/fatfs
ifneq ($(wildcard $(FATFS)/src/ff.c),)
ifneq ($(shell command -v cmake),)
CARD = $(BIN)/test_card
endif
endif
FF = $(BIN)/fatfs/fatfs/src

# Its web browser. What it fetches and from whom is tested against pretend sites with certificates of their own
# (web_server.py, which takes Python and openssl), by the mbedTLS that the radio has: ESP-IDF's, not in this repository
# either. MBED says where it is, or IDF_PATH where ESP-IDF is; without them that test is left out
MBED ?= $(IDF_PATH)/components/mbedtls/mbedtls
ifneq ($(wildcard $(MBED)/library/ssl_tls.c),)
ifneq ($(shell command -v openssl),)
WEBNET = $(BIN)/test_webnet
endif
endif

# So many nights Star fix goes through, by itself (p4_stars.h)
NIGHTS ?= 12

all: $(BIN)/test_rs $(BIN)/test_link $(BIN)/test_smodem $(BIN)/test_tiles $(BIN)/test_names $(BIN)/test_sky $(BIN)/test_inbox \
	$(BIN)/test_companion $(BIN)/test_wspr $(BIN)/test_cw $(BIN)/test_kestrel $(BIN)/test_voice $(BIN)/test_voice_ui \
	$(BIN)/test_map_ui $(BIN)/test_random $(BIN)/test_p4 $(BIN)/test_star $(BIN)/test_kb $(BIN)/test_ds3231 $(BIN)/test_tvrx $(BIN)/test_dm32 $(BIN)/test_dmdata $(BIN)/test_mail $(BIN)/test_cps $(BIN)/test_fw $(BIN)/test_topo $(BIN)/test_dmtrk $(BIN)/test_sat $(BIN)/test_sats $(BIN)/test_tides $(BIN)/test_pkt $(BIN)/test_pkmemo $(BIN)/test_kiss $(BIN)/test_photo $(BIN)/test_deep $(BIN)/test_chat $(BIN)/test_http $(BIN)/p4-sim \
	$(BIN)/test_ublox $(BIN)/test_cable $(BIN)/supreme-sim $(CARD) $(WEBNET)

$(BIN)/%: %.c $(TLSRC) $(wildcard $(TL)/include/*.h)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I$(TL)/include $< $(TLSRC) -lm -o $@

$(BIN)/test_tiles: test_tiles.c quad_jpeg.h ../main/tiles.c ../main/tiles.h ../main/names.c ../main/names.h ../components/tjpgd/tjpgd.c
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main -I../components/tjpgd test_tiles.c ../main/tiles.c ../main/names.c ../components/tjpgd/tjpgd.c -lz -lm -o $@

$(BIN)/test_sky: test_sky.c sky_sim.h ../main/sky.c ../main/sky.h ../components/tnb/position/nmea.c
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main -I../components/tnb -I../components/tnb/shim -Wshadow -Werror test_sky.c ../main/sky.c ../components/tnb/position/nmea.c -lm -o $@
$(BIN)/test_names: test_names.c ../main/names.c ../main/names.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main test_names.c ../main/names.c -lm -o $@

# Tropo Chat: the board and its way over the network, several of them on one computer. Where CHATPY says where Tropo Pi's pi/chat.py is
# (and root may send to everybody, as the CI's may), against that too
$(BIN)/test_chat: test_chat.c ../main/chat.c ../main/chat.h ../main/chatnet.c ../main/chatnet.h ../main/inbox.c ../main/inbox.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wno-unused-parameter -Wno-format-truncation -I../main test_chat.c ../main/chat.c ../main/chatnet.c ../main/inbox.c -o $@

$(BIN)/test_inbox: test_inbox.c ../main/inbox.c ../main/inbox.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main test_inbox.c ../main/inbox.c -o $@

# In parts, because the T-Display P4's screens take the longest of it, most of all under `san`: the CI gives each part a computer of its own
# (PART=screens make san). Not two at once on one computer: they have the same folders in /tmp
PART ?= rest screens turned shaken apps keys
test: $(if $(filter rest,$(PART)),all,$(BIN)/p4-sim)
	$(foreach p,$(PART),$(MAKE) test-$(p) &&) true

test-rest:
	$(BIN)/test_rs
	$(BIN)/test_link
	$(BIN)/test_smodem
	$(BIN)/test_tiles
	$(BIN)/test_names
	$(BIN)/test_sky
	$(BIN)/test_inbox
	$(BIN)/test_companion $(BIN)/companion-state.json
	$(BIN)/test_wspr
	$(BIN)/test_cw $(BIN)/cw-state.json
	$(BIN)/test_kestrel
	$(BIN)/test_voice
	$(BIN)/test_voice_ui
	$(BIN)/test_map_ui
	$(BIN)/test_random
	$(BIN)/test_ublox
	$(BIN)/test_cable
	cd $(BIN)/.. && $(abspath $(BIN))/supreme-sim > /dev/null
	$(BIN)/test_p4
	$(BIN)/test_star
	$(BIN)/test_kb
	$(BIN)/test_ds3231
	$(BIN)/test_tvrx
	$(BIN)/test_dm32 $(NAVSIM) $(SATSIM)
	$(BIN)/test_dmdata
	$(BIN)/test_mail
	$(BIN)/test_cps $(CPSSIM)
	$(BIN)/test_fw
	$(BIN)/test_topo $(TOPOSIM)
	rm -rf $(BIN)/dmtrk && $(BIN)/test_dmtrk $(BIN)/dmtrk
	$(BIN)/test_sat
	$(BIN)/test_sats $(BIN)/sats
	$(BIN)/test_tides
	$(BIN)/test_pkt
	$(BIN)/test_pkmemo
	$(BIN)/test_kiss
	$(BIN)/test_photo $(BIN)/photo-state.json
	$(BIN)/test_http
	@if [ -n "$(WEBNET)" ]; then $(BIN)/test_webnet $(BIN)/webnet; \
	else echo "webnet: not run (it takes openssl, and ESP-IDF's mbedTLS: IDF_PATH or MBED says where that is)"; fi
	$(BIN)/test_deep
	rm -rf $(BIN)/chat && mkdir -p $(BIN)/chat && $(BIN)/test_chat $(BIN)/chat
	if [ -n "$(CHATPY)" ]; then python3 test_chat.py $(BIN)/test_chat $(CHATPY); fi
	@if [ -n "$(CARD)" ]; then $(BIN)/test_card $(BIN)/cards; \
	else echo "card: not run (it takes cmake, and ESP-IDF's FatFs: IDF_PATH or FATFS says where that is)"; fi
	@if command -v node > /dev/null; then node test_page.js ../main/companion.html $(BIN)/companion-state.json $(BIN)/cw-state.json \
	  $(BIN)/photo-state.json; \
	else echo "page: not run (no node here)"; fi
test-screens:
	$(BIN)/p4-sim
	$(BIN)/p4-sim --again
	$(BIN)/p4-sim --stars 1 $(NIGHTS)
test-turned:
	SIDE=left $(BIN)/p4-sim
	SIDE=right $(BIN)/p4-sim
test-shaken:
	$(BIN)/p4-sim --shake 1 3000
	$(BIN)/p4-sim --shake 2 3000
test-apps:
	$(BIN)/p4-sim --shake-apps 1 3000
	$(BIN)/p4-sim --shake-apps 2 3000
	$(BIN)/p4-sim --shake-apps 3 3000
test-keys:
	$(BIN)/p4-sim --shake-keys 1 3000
	$(BIN)/p4-sim --shake-keys 2 3000

# Codec2 (../components/codec2), built once as the firmware builds it: the same sources and the same switches.
# Somebody else's code: a compiler's remarks on it are shown and don't stop the build
C2 = ../components/codec2
C2NAMES = codec2 codec2_fft interp kiss_fft kiss_fftr lpc lsp mbest newamp1 nlp pack phase postfilter quantise sine \
	codebook codebookd codebookge codebookjmv codebooknewamp1 codebooknewamp1_energy
C2OBJ = $(addprefix $(BIN)/c2/, $(addsuffix .o, $(C2NAMES))) $(BIN)/c2/codec2_port.o
C2FLAGS = -O2 -Wall -Wno-unused-parameter -D__EMBEDDED__ -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 \
	-DCODEC2_MODE_1300_EN=1 -DCODEC2_MODE_700C_EN=1 '-DGIT_HASH="e39d3f9"' -I$(C2)/include -I$(C2)/include/codec2 -I$(C2)/src
$(BIN)/c2/%.o: $(C2)/src/%.c
	@mkdir -p $(BIN)/c2
	$(CC) $(C2FLAGS) -c $< -o $@
$(BIN)/c2/codec2_port.o: $(C2)/port/codec2_port.c
	@mkdir -p $(BIN)/c2
	$(CC) $(C2FLAGS) -c $< -o $@
$(BIN)/libcodec2.a: $(C2OBJ)
	rm -f $@
	ar rcs $@ $(C2OBJ)

# The screens, drawn on the computer with a test map pack
TNB = ../components/tnb
APPSRC = ../main/app_common.c ../main/gps.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/kestrel.c ../main/kestrel_parse.c ../main/voice.c ../main/tiles.c ../main/names.c ../main/scr_map.c \
	../main/scr_main.c ../main/scr_extra.c ../main/tnb_glue.c ../main/ui/gfx.c ../main/ui/ui.c ../components/tjpgd/tjpgd.c
TNBSRC = $(wildcard $(TNB)/navigate/*.c $(TNB)/aprs/*.c $(TNB)/position/*.c $(TNB)/weather/*.c)
SIMFLAGS = -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -I../main -I../main/ui -I$(TNB) -I$(TNB)/shim -I$(TL)/include -I../components/tjpgd -I$(C2)/include

$(BIN)/sim: sim_main.c hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) $^ -lz -lm -o $@

# The T-Deck's Voice screens and its map, keyed as a thumb keys them: the screens and the toolkit of the firmware
$(BIN)/test_voice_ui $(BIN)/test_map_ui: $(BIN)/%: %.c hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a p4_pack.h p4_rest.h quad_jpeg.h
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $(filter-out %.h,$^) -lz -lm -o $@

# The companion app's side of the radio, with the real link and the real services under it; voice memos likewise
# (the T-Deck's, so they come with everything that is built for it)
COMPSRC = ../main/app_common.c ../main/gps.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/kestrel.c ../main/kestrel_parse.c ../main/voice.c ../main/tnb_glue.c
$(BIN)/test_companion $(BIN)/test_wspr $(BIN)/test_kestrel $(BIN)/test_voice: $(BIN)/%: %.c hw_host.c radio_host.c kestrel_host.c $(COMPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $^ -lm -o $@

# Everything that takes bytes from outside, given wrong ones by the thousand
$(BIN)/test_random: test_random.c hw_host.c radio_host.c kestrel_host.c $(COMPSRC) ../main/tiles.c ../main/names.c ../components/tjpgd/tjpgd.c $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a quad_jpeg.h
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $(filter-out %.h,$^) -lz -lm -o $@

$(BIN)/test_cw: test_cw.c hw_host.c ../main/cw.c ../main/cw.h
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror test_cw.c hw_host.c ../main/cw.c -lm -o $@

shots: $(BIN)/sim sdtest
	cd $(BIN)/.. && ./build/sim
	python3 ppm2png.py $(BIN)/shots

# The test map the pictures are taken with
sdtest:
	python3 ../tools/mappack/build_mappack.py --synthetic --out /tmp/sdtest --min-zoom 9 --max-zoom 15 --bbox 175.50,-39.26,175.66,-39.14 > /dev/null
	python3 ../tools/mappack/build_mappack.py --synthetic --aerial --out /tmp/sdtest --min-zoom 9 --max-zoom 15 --bbox 175.50,-39.26,175.66,-39.14 > /dev/null
	python3 ../tools/mappack/build_mappack.py --synthetic --sea --out /tmp/sdtest > /dev/null

# The T-Beam 1W's screens, drawn on the computer by pressing its two buttons
TBSRC = ../main/app_common.c ../main/gps.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/tnb_glue.c ../main/tbeam/oled.c \
	../main/tbeam/tb_ui.c ../main/tbeam/tb_edit.c ../main/tbeam/tb_screens.c ../main/tbeam/tb_settings.c
TBFLAGS = $(SIMFLAGS) -DKD_TBEAM1W=1 -I../main/tbeam

$(BIN)/tbeam-sim: tb_sim_main.c hw_host.c radio_host.c tb_web_host.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(TBFLAGS) $^ -lm -o $@

tbeam-shots: $(BIN)/tbeam-sim
	cd $(BIN)/.. && ./build/tbeam-sim
	python3 ppm2png.py $(BIN)/tbeam-shots

# The DM-32UV on its programming cable, against a radio made up here (fake_dm32.c). With NAVSIM=<Tropo's own
# tests/host/navSim> it also reads the radio's real navigation behind its real debug link; and with SATSIM=<sat_sim.c built,
# which says how> after that it gives the radio's real store satellites
DM32SRC = $(addprefix ../main/, dm32.c dm32_link.c dm32_tv.c dm32_say.c dm32_trk.c dm32_sat.c dm32_pkt.c dm32_dgram.c dm32_70cm.c dm32_power.c dm32_cps.c dm32_topo.c dm32_fw.c dm32_boot.c p4/cplug.c p4/hrcodec.c p4/sha256.c)
FAKERADIO = fake_dm32.c fake_data.c fake_cps.c fake_stub.c $(addprefix ../main/p4/, tvrx.c satcalc.c)
RADIOHDR = ../main/p4/hrcodec.h ../main/p4/sha256.h fake_dm32.h fake_data.h fake_cps.h fake_stub.h ../main/p4/cplug.h ../main/p4/satcalc.h ../main/p4/tvrx.h $(wildcard ../main/dm32*.h)
$(BIN)/test_dmtrk: test_dmtrk.c ../main/p4/dmtrk.c ../main/p4/dmtrk.h $(FAKERADIO) $(DM32SRC) $(RADIOHDR)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Wshadow -I../main/p4 test_dmtrk.c ../main/p4/dmtrk.c $(FAKERADIO) $(DM32SRC) \
	  ../components/tnb/navigate/nav_nz.c ../components/tnb/navigate/nav_geo.c -lm $(ZERO) -o $@

# ... and what goes through it as data, with another station at the far end
DATASRC = $(addprefix ../main/p4/, ddbox.c dmrdata.c linkdata.c pack.c) ../main/inbox.c
$(BIN)/test_dmdata: test_dmdata.c $(FAKERADIO) $(DM32SRC) $(DATASRC) $(RADIOHDR) $(wildcard ../main/p4/*.h)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Wshadow -I../main/p4 test_dmdata.c $(FAKERADIO) $(DM32SRC) $(DATASRC) -lz -lm $(ZERO) -o $@
# ... and mail, with a home station made up from the format alone
MAILSRC = $(addprefix ../main/p4/, json.c mailfmt.c maillink.c pack.c pkt.c dmrdata.c ddbox.c) ../main/inbox.c ../components/tnb/aprs/ax25.c
$(BIN)/test_mail: test_mail.c fake_home.c fake_home.h $(FAKERADIO) $(DM32SRC) $(MAILSRC) $(RADIOHDR) $(wildcard ../main/p4/*.h)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Wshadow -I../main/p4 test_mail.c fake_home.c $(FAKERADIO) $(DM32SRC) $(MAILSRC) -lz -lm $(ZERO) -o $@
# Its codeplug. With CPSSIM=<Tropo's own tests/host/cpsSim> it is the radio's real code that is read and written as well
$(BIN)/test_cps: test_cps.c $(FAKERADIO) $(DM32SRC) $(RADIOHDR)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Wshadow -I../main/p4 test_cps.c $(FAKERADIO) $(DM32SRC) -lm $(ZERO) -o $@
$(BIN)/test_fw: test_fw.c ../main/dm32_stub.h $(FAKERADIO) $(DM32SRC) $(RADIOHDR)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Wshadow -I../main/p4 test_fw.c $(FAKERADIO) $(DM32SRC) -lm $(ZERO) -o $@
$(BIN)/test_topo: test_topo.c $(FAKERADIO) $(DM32SRC) $(RADIOHDR)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Wshadow -I../main/p4 test_topo.c $(FAKERADIO) $(DM32SRC) -lm $(ZERO) -o $@
$(BIN)/test_dm32: test_dm32.c tv_tone.h $(FAKERADIO) $(DM32SRC) $(RADIOHDR)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow -Wno-format-truncation -I../main -I../main/p4 test_dm32.c $(FAKERADIO) $(DM32SRC) -lm -o $@

# The tides, against LINZ's printed tables
$(BIN)/test_tides: test_tides.c tides_ref.inc ../main/p4/tidecalc.c ../main/p4/tidecalc.h ../main/p4/tidedata.inc
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow -I../main/p4 test_tides.c ../main/p4/tidecalc.c -lm -o $@

# The satellites: their sums against two references, and what the P4 keeps of them
$(BIN)/test_sat: test_sat.c sat_ref.inc ../main/p4/satcalc.c ../main/p4/satcalc.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow -I../main/p4 test_sat.c ../main/p4/satcalc.c -lm -o $@
$(BIN)/test_pkt: test_pkt.c ../main/p4/pkt.c ../main/p4/pkt.h ../components/tnb/aprs/ax25.c
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Werror -Wshadow -Wno-format-truncation -I../main/p4 -I../components/tnb test_pkt.c ../main/p4/pkt.c ../components/tnb/aprs/ax25.c -o $@
$(BIN)/test_pkmemo: test_pkmemo.c $(addprefix ../main/p4/, pkmemo.c pkmemo.h pkt.c pkt.h) ../components/tnb/aprs/ax25.c $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Werror -Wshadow -I../main/p4 -I../components/tnb -I../components/codec2/include test_pkmemo.c ../main/p4/pkmemo.c ../main/p4/pkt.c ../components/tnb/aprs/ax25.c $(BIN)/libcodec2.a -lm -o $@
$(BIN)/test_kiss: test_kiss.c ../main/p4/kiss.c ../main/p4/kiss.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Werror -Wshadow -I../main test_kiss.c ../main/p4/kiss.c -lpthread -o $@
$(BIN)/test_sats: test_sats.c $(addprefix ../main/p4/, sats.c sats.h satlist.inc satcalc.c satcalc.h)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Wshadow -I../main/p4 test_sats.c ../main/p4/sats.c ../main/p4/satcalc.c -lm $(ZERO) -o $@

# Slow scan TV as a DM-32UV hears it, read in color
$(BIN)/test_tvrx: test_tvrx.c tv_tone.h ../main/p4/tvrx.c ../main/p4/tvrx.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow -I../main/p4 test_tvrx.c ../main/p4/tvrx.c -lm -o $@

# LilyGO's keyboard board for the T-Display P4: what its keys are, and its two chips down their wires
$(BIN)/test_kb: test_kb.c ../main/p4/kbd.c ../main/p4/kbd.h ../main/p4/p4.h ../main/hw.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main -I../main/p4 -DKD_TDP4=1 test_kb.c ../main/p4/kbd.c -o $@

# The clock on its socket, a DS3231: found, set and read down the same two wires, against a made-up one
$(BIN)/test_ds3231: test_ds3231.c ../main/p4/ds3231.c ../main/p4/ds3231.h ../main/p4/kbd.c ../main/p4/kbd.h ../main/p4/p4.h ../main/hw.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main -I../main/p4 -DKD_TDP4=1 test_ds3231.c ../main/p4/ds3231.c ../main/p4/kbd.c -lm -o $@

# Star fix: its sums, against Tropo Tab's, on made-up nights and on made-up pictures
$(BIN)/test_star: test_star.c star_pic.h ../main/p4/starfix.c ../main/p4/starfix.h ../main/p4/star_data.inc ../main/p4/raw10.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow -I../main test_star.c ../main/p4/starfix.c -lz -lm -o $@

$(BIN)/test_p4: test_p4.c $(addprefix ../main/p4/, compass.c compass.h wmm2025.inc keyer.c keyer.h qr.c qr.h)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main test_p4.c ../main/p4/compass.c ../main/p4/keyer.c ../main/p4/qr.c -lm -o $@

# Its card (test_card.c). FatFs is somebody else's code: a compiler's remarks on it are shown and don't stop the build
$(FF)/ff.c: $(FATFS)/src/ff.c $(FATFS)/src/ffconf.h ../tools/fatfs_exfat.cmake
	@mkdir -p $(BIN)/fatfs
	cmake -DFROM=$(abspath $(FATFS)) -DTO=$(abspath $(BIN)/fatfs) -P ../tools/fatfs_exfat.cmake
	@touch $@
$(BIN)/fatfs/ff.o: $(FF)/ff.c ff_host/sdkconfig.h
	$(CC) -O2 -g -Wall -Iff_host -I$(FF) -c $(FF)/ff.c -o $(BIN)/fatfs/ff.o
	$(CC) -O2 -g -Wall -Iff_host -I$(FF) -c $(FF)/ffunicode.c -o $(BIN)/fatfs/ffunicode.o
$(BIN)/test_card: test_card.c ../main/p4/sdcard.c ../main/p4/sdcard.h $(BIN)/fatfs/ff.o p4_pack.h p4_rest.h quad_jpeg.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wno-format-truncation -Wno-unused-function -Iff_host -I$(FF) -I../main test_card.c \
		../main/p4/sdcard.c $(BIN)/fatfs/ff.o $(BIN)/fatfs/ffunicode.o -lz -lm -o $@

# Its photos: packing, unpacking, what a file says, SSTV, and the store with the real link under it
PHOTOSRC = $(addprefix ../main/p4/, photo.c picture.c webp.c jpgenc.c jpgdec.c camtune.c sstv.c draw.c)
# (WebP as the P4 has it: what makes one from components_p4/webp, what reads one from the browser's copy of the same library)
WEBP = ../components_p4/webp
WEBPDEC = ../browser/dec/libwebp
WEBPOBJ = $(patsubst %.c,$(BIN)/webp/%.o,$(notdir $(wildcard $(WEBP)/own.c $(WEBP)/src/*/*.c) $(filter-out %_sse2.c,$(wildcard $(WEBPDEC)/src/*/*.c))))
vpath %.c $(WEBP) $(WEBP)/src/enc $(WEBP)/src/dsp $(WEBP)/src/utils $(WEBPDEC)/src/dec $(WEBPDEC)/src/dsp $(WEBPDEC)/src/utils
$(WEBPOBJ): $(BIN)/webp/%.o: %.c
	@mkdir -p $(BIN)/webp
	@$(CC) -O2 -w -DHAVE_CONFIG_H -DWEBP_DISABLE_STATS -I$(WEBP) -I$(WEBPDEC) -c $< -o $@
$(BIN)/libwebp.a: $(WEBPOBJ)
	@rm -f $@
	@$(AR) rcs $@ $^
$(BIN)/test_photo: test_photo.c p4_host.c cable_host.c ../main/cable.c ../main/sky.c ../main/p4/kbd.c ../main/p4/starfix.c star_pic.h fake_dm32.c fake_data.c fake_cps.c fake_stub.c ../main/p4/cplug.c ../main/p4/hrcodec.c ../main/p4/sha256.c ../main/p4/satcalc.c ../main/p4/sats.c ../main/dm32_link.c hw_host.c radio_host.c kestrel_host.c $(COMPSRC) $(PHOTOSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a $(BIN)/libwebp.a $(wildcard ../main/p4/*.h)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror $(filter-out %.h,$^) -lz -lm $(ZERO) -o $@

# Its 3D sea floor: the map's files on the card, a small one of them made up, and the quick ways it draws
DEEPSRC = $(addprefix ../main/p4/, sea3d.c relief.c rows.c squares.c sqpack.c ui.c draw.c)
$(BIN)/test_deep: test_deep.c deep_card.c $(DEEPSRC) ../tools/sea3d/squares.c ../tools/sea3d/codes.h $(wildcard ../main/p4/*.h)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror test_deep.c deep_card.c $(DEEPSRC) -lm $(ZERO) -o $@

# The T-Display P4's screens, worked with a finger (p4_sim_main.c): the same run checks them and, for p4-shots, keeps
# a picture of each. With --shake, where the chances start and how many steps, it is fingers anywhere doing anything
# while messages, positions and the GPS come and go; with --shake-apps the apps and a DM-32UV's cable are in it too, and
# with --shake-keys the keys of LilyGO's keyboard as well
P4SRC = ../main/app_common.c ../main/gps.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/kestrel.c ../main/kestrel_parse.c ../main/voice.c ../main/tiles.c ../main/names.c ../main/tnb_glue.c \
	$(addprefix ../main/p4/, draw.c ui.c keys.c home.c map.c tcache.c nav.c compass.c msgs.c stations.c settings.c cwscr.c keyer.c \
	apps.c gpsscr.c wifi.c phone.c qr.c camscr.c sstvscr.c battery.c photo.c picture.c jpgenc.c jpgdec.c camtune.c sstv.c webp.c pack.c launch.c dmscr.c dmair.c tvcard.c dmkeep.c dmtrk.c dmdays.c dmsat.c dmpkt.c dmheard.c dmmemo.c dmdata.c dmmail.c dmmailscr.c dmcps.c dmcpsscr.c dmfw.c dmfwscr.c dmtopo.c maillink.c mailfmt.c json.c ddbox.c dmrdata.c linkdata.c pkt.c pkmemo.c sats.c satcalc.c tides.c tidecalc.c tvrx.c \
	deep.c sea3d.c relief.c rows.c squares.c sqpack.c held.c kbd.c starfix.c starscr.c webscr.c webtask.c webkeep.c webload.c chatscr.c tablet.c) ../main/chat.c ../main/chatnet.c ../main/cable.c ../main/sky.c \
	$(DM32SRC) fake_dm32.c fake_data.c fake_cps.c fake_stub.c fake_home.c ../components/tjpgd/tjpgd.c
P4FLAGS = $(SIMFLAGS) -DKD_TDP4=1 -I../browser/api -I../browser/dec/libwebp/src
# Memory of no size at all is NULL, as on the P4 (zero.c)
ZERO = zero.c -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc

# What its web browser fetches. HTTP itself takes nothing but zlib
WEBHDR = $(wildcard ../main/p4/web*.h ../main/p4/httpc.h ../browser/api/*.h)
$(BIN)/test_http: test_http.c ../main/p4/httpc.c $(WEBHDR)
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -I../browser/api -Werror test_http.c ../main/p4/httpc.c -lz -o $@
# ... and the rest the TLS that the radio has, several connections at a time
$(BIN)/mbed/%.o: $(MBED)/library/%.c
	@mkdir -p $(BIN)/mbed
	$(CC) -O2 -w -DMBEDTLS_THREADING_C -DMBEDTLS_THREADING_PTHREAD -I$(MBED)/include -I$(MBED)/library -c $< -o $@
$(BIN)/libmbed.a: $(patsubst $(MBED)/library/%.c,$(BIN)/mbed/%.o,$(wildcard $(MBED)/library/*.c))
	@rm -f $@
	@$(AR) rcs $@ $^
$(BIN)/test_webnet: test_webnet.c fat_name.c ../main/p4/webnet.c ../main/p4/webwire.c ../main/p4/httpc.c $(BIN)/libmbed.a $(WEBHDR)
	$(CC) $(SIMFLAGS) -DMBEDTLS_THREADING_C -DMBEDTLS_THREADING_PTHREAD -I../browser/api -I$(MBED)/include -Werror -Drename=fat_rename \
		$(filter-out %.h,$^) -lz -lpthread -o $@

# (the simulator brings the browser's engine in when the browser is opened, as the P4 does: its own Makefile knows what is to be made)
WEBENGINE = ../browser/build/host/libweb.so
.PHONY: engine
engine:
	$(MAKE) -C ../browser -s CC="$(firstword $(CC))" all
$(BIN)/p4-sim: | engine
$(BIN)/p4-sim: p4_sim_main.c fat_name.c deep_card.c p4_host.c hw_host.c radio_host.c web_host.c webnet_host.c kiss_host.c kestrel_host.c $(P4SRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a $(BIN)/libwebp.a p4_pack.h p4_rest.h p4_stars.h star_pic.h quad_jpeg.h fake_dm32.h fake_data.h fake_cps.h fake_stub.h fake_home.h tv_tone.h $(wildcard ../main/p4/*.h ../main/p4/assets/* ../main/dm32*.h)
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) -Werror -Drename=fat_rename $(filter-out %.h %.inc,$^) -lz -lm -ldl $(ZERO) -o $@

p4-shots: $(BIN)/p4-sim sdtest
	mkdir -p $(BIN)/p4-shots
	./$(BIN)/p4-sim $(BIN)/p4-shots
	python3 ppm2png.py $(BIN)/p4-shots
# The T-Beam Supreme's: the same screens on its own band, its talk with the u-blox, and the USB cable (../main/cable.c)
SUPFLAGS = $(TBFLAGS) -DKD_SUPREME=1
$(BIN)/supreme-sim: tb_sim_main.c hw_host.c radio_host.c tb_web_host.c cable_host.c ../main/cable.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SUPFLAGS) -Werror $^ -lm -o $@
$(BIN)/test_cable: test_cable.c hw_host.c radio_host.c tb_web_host.c cable_host.c ../main/cable.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SUPFLAGS) -Werror $^ -lm -o $@
# A T-Beam Supreme that a tablet's or a Pi's own programs can plug into: its firmware's cable, link and settings on this
# computer, a serial port for them to open, and a network for the air between two of them (cable_sim.c). It takes cJSON,
# which is ESP-IDF's: IDF_PATH, or CJSON, says where that is
CJSON ?= $(IDF_PATH)/components/json/cJSON
$(BIN)/cable-sim: cable_sim.c radio_air.c hw_host.c tb_web_host.c ../main/cable.c ../main/tbeam/tb_json.c $(CJSON)/cJSON.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SUPFLAGS) -I$(CJSON) -DSIM_CLOCK=1 $^ -lm -o $@
# ... and a T-Display P4, with all of its screens behind it
$(BIN)/cable-sim-p4: | engine
$(BIN)/cable-sim-p4: cable_sim.c radio_air.c p4_host.c hw_host.c web_host.c webnet_host.c kiss_host.c kestrel_host.c $(P4SRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a $(BIN)/libwebp.a
	@mkdir -p $(BIN)
	$(CC) $(P4FLAGS) $(filter-out %.h %.inc,$^) -lz -lm -ldl $(ZERO) -o $@
supreme-shots: $(BIN)/supreme-sim
	cd $(BIN)/.. && ./build/supreme-sim
	python3 ppm2png.py $(BIN)/supreme-shots
$(BIN)/test_ublox: test_ublox.c ../main/tbeam/ublox.c ../main/tbeam/ublox.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow test_ublox.c ../main/tbeam/ublox.c -o $@

# Every test again, and the T-Beam's screens, under the compiler's checks for misused memory (overruns, use after
# free, leaks) and undefined behavior, in a folder of its own. Anything they find stops the run
san:
	$(MAKE) BIN=build-san NIGHTS=2 CC="$(CC) -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" \
		test $(if $(filter rest,$(PART)),build-san/tbeam-sim)
	$(if $(filter rest,$(PART)),./build-san/tbeam-sim > /dev/null)

clean:
	rm -rf $(BIN) build-san
.PHONY: all test test-rest test-screens test-turned test-shaken test-apps test-keys san clean shots tbeam-shots supreme-shots p4-shots sdtest
