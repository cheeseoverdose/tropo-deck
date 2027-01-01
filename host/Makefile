# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
# Host tests: make -C host test
CC ?= gcc
CFLAGS ?= -O2 -g -Wall -Wextra -Werror
TL = ../components/tlink
TLSRC = $(wildcard $(TL)/src/*.c)
BIN = build

all: $(BIN)/test_rs $(BIN)/test_link $(BIN)/test_relay $(BIN)/test_smodem $(BIN)/test_tiles $(BIN)/test_inbox $(BIN)/test_companion $(BIN)/test_waits \
	$(BIN)/test_wspr $(BIN)/test_cw $(BIN)/test_kestrel $(BIN)/test_voice $(BIN)/test_voice_ui $(BIN)/test_random \
	$(BIN)/test_ublox $(BIN)/test_sky $(BIN)/test_still $(BIN)/test_cable $(BIN)/test_deck $(BIN)/supreme-sim $(BIN)/test_chat $(BIN)/test_chat_ui $(BIN)/test_tb_chat \
	$(BIN)/test_ui $(BIN)/test_print $(BIN)/test_labels $(BIN)/relay-sim

$(BIN)/%: %.c $(TLSRC) $(wildcard $(TL)/include/*.h $(TL)/src/*.h)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I$(TL)/include $< $(TLSRC) -lm -o $@

$(BIN)/test_tiles: test_tiles.c quad_jpeg.h ../main/tiles.c ../main/print.c ../main/tiles.h ../main/cardkind.c ../main/cardkind.h ../components/tjpgd/tjpgd.c
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main -I../components/tjpgd test_tiles.c ../main/tiles.c ../main/print.c ../main/cardkind.c ../components/tjpgd/tjpgd.c -lz -o $@

$(BIN)/test_print: test_print.c ../main/print.c ../main/print.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow -I../main test_print.c ../main/print.c -o $@

$(BIN)/test_labels: test_labels.c names_sim.h ../main/labels.c ../main/labels.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow -I../main test_labels.c ../main/labels.c -lm -o $@

$(BIN)/test_inbox: test_inbox.c ../main/inbox.c ../main/inbox.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main test_inbox.c ../main/inbox.c -o $@

test: all
	$(BIN)/test_rs
	$(BIN)/test_link
	$(BIN)/test_relay
	$(BIN)/test_smodem
	$(BIN)/test_tiles
	$(BIN)/test_print
	$(BIN)/test_labels ../tools/names/names.tnm
	$(BIN)/test_inbox
	$(BIN)/test_companion $(BIN)/companion-state.json
	$(BIN)/test_waits
	$(BIN)/test_wspr
	$(BIN)/test_cw $(BIN)/cw-state.json
	$(BIN)/test_kestrel
	$(BIN)/test_voice
	$(BIN)/test_voice_ui
	$(BIN)/test_random
	$(BIN)/test_ublox
	$(BIN)/test_sky
	$(BIN)/test_still
	$(BIN)/test_cable
	$(BIN)/test_ui
	$(BIN)/test_ui --shake 1 6000
	$(BIN)/test_deck
	$(BIN)/test_deck --shake 1 4000
	rm -rf $(BIN)/chat && mkdir -p $(BIN)/chat && $(BIN)/test_chat $(BIN)/chat
	if [ -n "$(CHATPY)" ]; then python3 test_chat.py $(BIN)/test_chat $(CHATPY); fi
	$(BIN)/test_chat_ui
	$(BIN)/test_chat_ui --shake 1 3000
	$(BIN)/test_tb_chat
	$(BIN)/test_tb_chat --shake 1 4000
	cd $(BIN)/.. && $(abspath $(BIN))/supreme-sim > /dev/null
	cd $(BIN)/.. && $(abspath $(BIN))/relay-sim
	@if command -v node > /dev/null; then node test_page.js ../main/companion.html $(BIN)/companion-state.json $(BIN)/cw-state.json; \
	else echo "page: not run (no node here)"; fi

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
CHATSRC = ../main/chat.c ../main/chatnet.c ../main/chatting.c ../main/letters.c ../main/net.c net_host.c
APPSRC = ../main/app_common.c ../main/gps.c ../main/sky.c ../main/still.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/kestrel.c ../main/kestrel_parse.c ../main/voice.c ../main/tiles.c ../main/print.c ../main/labels.c ../main/scr_map.c \
	../main/scr_main.c ../main/scr_extra.c ../main/scr_gps.c ../main/scr_chat.c ../main/tnb_glue.c ../main/ui/gfx.c ../main/ui/ui.c ../components/tjpgd/tjpgd.c \
	../main/pics.c ../main/picture.c ../main/jpgdec.c ../main/jpgenc.c ../main/cable.c ../main/renew.c ../main/scr_tablet.c ../main/json.c deck_host.c ble_host.c $(CHATSRC)
TNBSRC = $(wildcard $(TNB)/navigate/*.c $(TNB)/aprs/*.c $(TNB)/position/*.c $(TNB)/weather/*.c)
SIMFLAGS = -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -I../main -I../main/ui -I$(TNB) -I$(TNB)/shim -I$(TL)/include -I../components/tjpgd -I$(C2)/include

$(BIN)/sim: sim_main.c hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) $^ -lz -lm -o $@

# The T-Deck's Voice screens, keyed as a thumb keys them: the screens and the toolkit of the firmware
$(BIN)/test_voice_ui: test_voice_ui.c hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $^ -lz -lm -o $@

# ... its controls on every page: what the bar along the bottom says is what the keys do. (It has ui.c and scr_map.c in it, to look inside)
$(BIN)/test_ui: test_ui.c hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $(filter-out ../main/ui/ui.c ../main/scr_map.c,$^) -lz -lm -o $@

# ... and which T-Deck it is, asked at its first start, with what goes by it; and a tablet or a Pi on its USB cable
$(BIN)/test_deck: test_deck.c cable_ask.h hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $(filter-out %.h,$^) -lz -lm -o $@

# ... and Tropo Chat's, with the Wi-Fi it needs and the photos on it; the Wi-Fi around and the others on it are played
$(BIN)/test_chat_ui: test_chat_ui.c chat_others.h hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $(filter-out %.h,$^) -lz -lm -o $@

# Tropo Chat's board and its way over the network, several of them on one computer. Where CHATPY says where Tropo Pi's pi/chat.py is
# (and root may send to everybody, as the CI's may), against that too
$(BIN)/test_chat: test_chat.c ../main/chat.c ../main/chat.h ../main/chatnet.c ../main/chatnet.h ../main/inbox.c ../main/inbox.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wno-unused-parameter -Wno-format-truncation -I../main test_chat.c ../main/chat.c ../main/chatnet.c ../main/inbox.c -o $@

# The companion app's side of the radio, with the real link and the real services under it; voice memos likewise
# (the T-Deck's, so they come with everything that is built for it)
COMPSRC = ../main/app_common.c ../main/gps.c ../main/sky.c ../main/still.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/kestrel.c ../main/kestrel_parse.c ../main/voice.c ../main/tnb_glue.c ../main/cable.c ../main/renew.c cable_host.c
$(BIN)/test_companion $(BIN)/test_waits $(BIN)/test_wspr $(BIN)/test_kestrel $(BIN)/test_voice: $(BIN)/%: %.c hw_host.c radio_host.c kestrel_host.c $(COMPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $^ -lm -o $@

# Everything that takes bytes from outside, given wrong ones by the thousand
$(BIN)/test_random: test_random.c hw_host.c radio_host.c kestrel_host.c $(COMPSRC) ../main/tiles.c ../main/print.c ../components/tjpgd/tjpgd.c $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a quad_jpeg.h
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $(filter-out %.h,$^) -lz -lm -o $@

$(BIN)/test_cw: test_cw.c hw_host.c ../main/cw.c ../main/cw.h
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror test_cw.c hw_host.c ../main/cw.c -lm -o $@

shots: $(BIN)/sim
	python3 ../tools/mappack/build_mappack.py --synthetic --out /tmp/sdtest --min-zoom 9 --max-zoom 15 --bbox 175.50,-39.26,175.66,-39.14 > /dev/null
	python3 ../tools/mappack/build_mappack.py --synthetic --aerial --out /tmp/sdtest --min-zoom 9 --max-zoom 15 --bbox 175.50,-39.26,175.66,-39.14 > /dev/null
	cd $(BIN)/.. && ./build/sim
	python3 ppm2png.py $(BIN)/shots

# Tropo Chat's pages, on both
chat-shots: $(BIN)/test_chat_ui $(BIN)/test_tb_chat
	mkdir -p $(BIN)/chat-shots $(BIN)/tb-chat-shots
	$(BIN)/test_chat_ui $(BIN)/chat-shots
	$(BIN)/test_tb_chat $(BIN)/tb-chat-shots
	python3 ppm2png.py $(BIN)/chat-shots
	python3 ppm2png.py $(BIN)/tb-chat-shots

# The T-Beam 1W's screens, drawn on the computer by pressing its two buttons
TBSRC = ../main/app_common.c ../main/gps.c ../main/sky.c ../main/still.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/tnb_glue.c ../main/tbeam/oled.c \
	../main/tbeam/tb_ui.c ../main/tbeam/tb_edit.c ../main/tbeam/tb_screens.c ../main/tbeam/tb_gps.c ../main/tbeam/tb_settings.c ../main/tbeam/tb_chat.c $(CHATSRC)
TBFLAGS = $(SIMFLAGS) -DKD_TBEAM1W=1 -I../main/tbeam

$(BIN)/tbeam-sim: tb_sim_main.c hw_host.c radio_host.c tb_web_host.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(TBFLAGS) $^ -lm -o $@

# Tropo Chat on it, and the Wi-Fi that takes: the others on it are played
$(BIN)/test_tb_chat: test_tb_chat.c chat_others.h hw_host.c radio_host.c tb_web_host.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(TBFLAGS) -Werror $(filter-out %.h,$^) -lm -o $@

tbeam-shots: $(BIN)/tbeam-sim
	cd $(BIN)/.. && ./build/tbeam-sim
	python3 ppm2png.py $(BIN)/tbeam-shots

# The T-Beam Supreme's: the same screens on its own band, its talk with the u-blox, and the USB cable (../main/cable.c)
SUPFLAGS = $(TBFLAGS) -DKD_SUPREME=1
$(BIN)/supreme-sim: tb_sim_main.c hw_host.c radio_host.c tb_web_host.c cable_host.c ble_host.c ../main/cable.c ../main/renew.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SUPFLAGS) -Werror $^ -lm -o $@
$(BIN)/test_cable: test_cable.c hw_host.c radio_host.c tb_web_host.c cable_host.c ble_host.c ../main/cable.c ../main/renew.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SUPFLAGS) -Werror $^ -lm -o $@
# A T-Beam Supreme that a tablet's or a Pi's own programs can plug into: its firmware's cable, link and settings on this
# computer, a serial port for them to open, and a network for the air between two of them (cable_sim.c). It takes cJSON,
# which is ESP-IDF's: IDF_PATH, or CJSON, says where that is
CJSON ?= $(IDF_PATH)/components/json/cJSON
$(BIN)/cable-sim: cable_sim.c radio_air.c hw_host.c tb_web_host.c ble_host.c ../main/cable.c ../main/renew.c ../main/tbeam/tb_json.c $(CJSON)/cJSON.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SUPFLAGS) -I$(CJSON) -DSIM_CLOCK=1 $^ -lm -o $@
# ... and a T-Deck, the same way: its screens run too
$(BIN)/cable-sim-tdeck: cable_sim.c radio_air.c hw_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC) $(BIN)/libcodec2.a
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -DSIM_CLOCK=1 $^ -lz -lm -o $@
supreme-shots: $(BIN)/supreme-sim
	cd $(BIN)/.. && ./build/supreme-sim
	python3 ppm2png.py $(BIN)/supreme-shots
# The relay on a T3-S3 (../main/relay): its settings, what it passes on, its screen and its one button
RELSRC = ../main/app_common.c ../main/gps.c ../main/sky.c ../main/still.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/cw.c ../main/tnb_glue.c \
	../main/cable.c ../main/renew.c ../main/letters.c ../main/net.c net_host.c relay_host.c ../main/tbeam/oled.c ../main/tbeam/tb_settings.c ../main/relay/relay.c ../main/relay/rl_screens.c
RELFLAGS = $(TBFLAGS) -DKD_RELAY=1 -I../main/relay
$(BIN)/relay-sim: relay_sim_main.c hw_host.c radio_host.c cable_host.c $(RELSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(RELFLAGS) -Werror $^ -lm -o $@
relay-shots: $(BIN)/relay-sim
	cd $(BIN)/.. && ./build/relay-sim
	python3 ppm2png.py $(BIN)/relay-shots
# ... and with its cable, for a tablet's or a Pi's own programs to plug into, and the air (cable_sim.c)
$(BIN)/cable-sim-relay: cable_sim.c radio_air.c hw_host.c ../main/tbeam/tb_json.c $(CJSON)/cJSON.c $(RELSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(RELFLAGS) -I$(CJSON) -DSIM_CLOCK=1 $^ -lm -o $@
# A radio that sits still goes nowhere (../main/still.c): a pretend GPS and motion sensor, the navigation's own odometer and track
$(BIN)/test_still: test_still.c hw_host.c radio_host.c tb_web_host.c cable_host.c ble_host.c ../main/cable.c ../main/renew.c $(TBSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SUPFLAGS) -O2 -Werror $^ -lm -o $@
$(BIN)/test_sky: test_sky.c sky_sim.h ../main/sky.c ../main/sky.h ../components/tnb/position/nmea.c
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main -I../components/tnb -I../components/tnb/shim -Wshadow -Werror test_sky.c ../main/sky.c ../components/tnb/position/nmea.c -lm -o $@
$(BIN)/test_ublox: test_ublox.c ../main/tbeam/ublox.c ../main/tbeam/ublox.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -Wshadow test_ublox.c ../main/tbeam/ublox.c -o $@

# Every test again, and the T-Beam's screens, under the compiler's checks for misused memory (overruns, use after
# free, leaks) and undefined behavior, in a folder of its own. Anything they find stops the run
san:
	$(MAKE) BIN=build-san CC="$(CC) -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer" \
		test build-san/tbeam-sim
	./build-san/tbeam-sim > /dev/null

clean:
	rm -rf $(BIN) build-san
.PHONY: all test san clean shots chat-shots tbeam-shots supreme-shots relay-shots
