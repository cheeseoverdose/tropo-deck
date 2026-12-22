# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
# Host tests: make -C host test
CC ?= gcc
CFLAGS ?= -O2 -g -Wall -Wextra -Werror
TL = ../components/tlink
TLSRC = $(wildcard $(TL)/src/*.c)
BIN = build

all: $(BIN)/test_rs $(BIN)/test_link $(BIN)/test_smodem $(BIN)/test_tiles $(BIN)/test_inbox $(BIN)/test_companion \
	$(BIN)/test_wspr $(BIN)/test_cw $(BIN)/test_kestrel

$(BIN)/%: %.c $(TLSRC) $(wildcard $(TL)/include/*.h)
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I$(TL)/include $< $(TLSRC) -lm -o $@

$(BIN)/test_tiles: test_tiles.c ../main/tiles.c ../main/tiles.h ../components/tjpgd/tjpgd.c
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main -I../components/tjpgd test_tiles.c ../main/tiles.c ../components/tjpgd/tjpgd.c -lz -o $@

$(BIN)/test_inbox: test_inbox.c ../main/inbox.c ../main/inbox.h
	@mkdir -p $(BIN)
	$(CC) $(CFLAGS) -I../main test_inbox.c ../main/inbox.c -o $@

test: all
	$(BIN)/test_rs
	$(BIN)/test_link
	$(BIN)/test_smodem
	$(BIN)/test_tiles
	$(BIN)/test_inbox
	$(BIN)/test_companion $(BIN)/companion-state.json
	$(BIN)/test_wspr
	$(BIN)/test_cw $(BIN)/cw-state.json
	$(BIN)/test_kestrel
	@if command -v node > /dev/null; then node test_page.js ../main/companion.html $(BIN)/companion-state.json $(BIN)/cw-state.json; \
	else echo "page: not run (no node here)"; fi

# The screens, drawn on the computer with a test map pack
TNB = ../components/tnb
APPSRC = ../main/app_common.c ../main/gps.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/kestrel.c ../main/kestrel_parse.c ../main/tiles.c ../main/scr_map.c \
	../main/scr_main.c ../main/scr_extra.c ../main/tnb_glue.c ../main/ui/gfx.c ../main/ui/ui.c ../components/tjpgd/tjpgd.c
TNBSRC = $(wildcard $(TNB)/navigate/*.c $(TNB)/aprs/*.c $(TNB)/position/*.c $(TNB)/weather/*.c)
SIMFLAGS = -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -I../main -I../main/ui -I$(TNB) -I$(TNB)/shim -I$(TL)/include -I../components/tjpgd

$(BIN)/sim: sim_main.c hw_host.c radio_host.c web_host.c kestrel_host.c $(APPSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) $^ -lz -lm -o $@

# The companion app's side of the radio, with the real link and the real services under it
COMPSRC = ../main/app_common.c ../main/gps.c ../main/aprs_svc.c ../main/inbox.c ../main/companion.c ../main/wspr.c ../main/wspr_svc.c ../main/cw.c \
	../main/kestrel.c ../main/kestrel_parse.c ../main/tnb_glue.c
$(BIN)/test_companion $(BIN)/test_wspr $(BIN)/test_kestrel: $(BIN)/%: %.c hw_host.c radio_host.c kestrel_host.c $(COMPSRC) $(TNBSRC) $(TLSRC)
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror $^ -lm -o $@

$(BIN)/test_cw: test_cw.c hw_host.c ../main/cw.c ../main/cw.h
	@mkdir -p $(BIN)
	$(CC) $(SIMFLAGS) -Werror test_cw.c hw_host.c ../main/cw.c -lm -o $@

shots: $(BIN)/sim
	python3 ../tools/mappack/build_mappack.py --synthetic --out /tmp/sdtest --min-zoom 9 --max-zoom 15 --bbox 175.50,-39.26,175.66,-39.14 > /dev/null
	python3 ../tools/mappack/build_mappack.py --synthetic --aerial --out /tmp/sdtest --min-zoom 9 --max-zoom 15 --bbox 175.50,-39.26,175.66,-39.14 > /dev/null
	python3 ../tools/mappack/build_mappack.py --synthetic --sea --out /tmp/sdtest > /dev/null
	cd $(BIN)/.. && ./build/sim
	python3 ppm2png.py $(BIN)/shots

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

clean:
	rm -rf $(BIN)
.PHONY: all test clean shots tbeam-shots
