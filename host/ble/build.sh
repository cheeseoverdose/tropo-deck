#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# host/build/cable-ble-sim: cable-sim (../cable_sim.c, a T-Beam Supreme on this computer) with the radio's own Bluetooth code on ESP-IDF's own
# NimBLE, and a pretend chip under that (port.c). And host/build/cable-ble-sim-tdeck, a T-Deck the same way, whose code reads a Kestrel over the
# same stack. For test_ble.py, and for the tablet's tests on an emulator.
#
#   host/ble/build.sh ESP-IDF [cJSON [supreme|tdeck]]
#
# ESP-IDF 5.5.7, or as much of it as this takes: components/bt/host/nimble/{nimble,port}, bt/common/include, bt/porting; and cJSON. They are 32-bit
# programs, as the radio's is, so gcc needs its 32-bit libraries (gcc-multilib). Each checks its own use of memory, and stops at the first that is wrong;
# SAN= leaves that out.
set -e
idf=$(realpath "$1") cjson=$(realpath "${2:-$1/components/json/cJSON}") which=${3:-supreme tdeck}
cd "$(dirname "$0")/.."
san=${SAN--fsanitize=address -fno-omit-frame-pointer}
bt=$idf/components/bt ni=$bt/host/nimble/nimble
one() {		# SOURCE FLAGS...
	local src=$1; shift
	gcc -m32 -O1 -g $san -D_GNU_SOURCE "$@" -c "$src" -o "$out/o_$(basename "$(dirname "$src")")_$(basename "$src" .c).o" || { echo "$src" >&2; return 1; }
}
export -f one; export san
jobs="xargs -P $(nproc) -I{} bash -c"

# The stack, as the radio has it: other people's code, so its compiler's remarks are left out
inc="-Ible/shim -I$bt/host/nimble/port/include -I$bt/common/include -I$bt/porting/include"
for d in "$ni"/nimble/host/services/*/include; do inc="$inc -I$d"; done
for d in nimble/include nimble/host/include nimble/host/util/include nimble/host/store/config/include nimble/transport/include porting/nimble/include ext/tinycrypt/include; do inc="$inc -I$ni/$d"; done
host=$(ls "$ni"/nimble/host/src/*.c | grep -v 'ble_dtm.c\|ble_hs_iso.c')
ours="-Wall -Wextra -Werror -Wno-unused-parameter"
T=../main/tbeam N=../components/tnb C2=../components/codec2
app="-I../main -I../main/ui -I$N -I$N/shim -I../components/tlink/include -I../components/tjpgd -I$C2/include -DSIM_CLOCK=1 -DSIM_BLE=1"
services=$(ls ../main/{app_common,gps,sky,still,aprs_svc,inbox,companion,wspr,wspr_svc,cw,tnb_glue,chat,chatnet,chatting,letters,net,cable,renew}.c $N/{navigate,aprs,position,weather}/*.c \
	../components/tlink/src/*.c)
for b in $which; do
	export out=build/ble-$b
	rm -rf "$out" && mkdir -p "$out"
	stack="-DESP_PLATFORM=1 -include ble/shim/esp_err.h -include ble/shim/esp_attr.h $inc"
	if [ $b = tdeck ]; then stack="$stack -DSIM_TDECK=1"; fi
	printf '%s\n' $host "$ni"/nimble/host/util/src/*.c "$ni"/nimble/host/store/config/src/ble_store_{config,nvs}.c "$ni"/nimble/host/services/{gap,gatt}/src/*.c \
		"$ni"/nimble/transport/src/transport.c "$ni"/porting/nimble/src/{endian,mem,os_mbuf}.c "$bt"/porting/mem/{bt_osi_mem,os_mempool}.c \
		"$bt"/host/nimble/port/src/esp_nimble_mem.c "$ni"/ext/tinycrypt/src/*.c | $jobs "one {} -w $stack"
	bash -c "one '$ni/porting/nimble/src/os_msys_init.c' -w $stack -include syscfg/syscfg.h"
	# ... and what is ours, with every remark
	bash -c "one ble/port.c $ours $stack"
	if [ $b = supreme ]; then
		fw="$app -DKD_TBEAM1W=1 -DKD_SUPREME=1 -I$T -I$cjson"
		printf '%s\n' ../main/{cable_ble,bt}.c | $jobs "one {} $ours $stack $fw"
		printf '%s\n' cable_sim.c radio_air.c hw_host.c tb_web_host.c net_host.c $T/{tb_json,oled,tb_ui,tb_edit,tb_screens,tb_gps,tb_settings,tb_chat}.c $services "$cjson/cJSON.c" |
			$jobs "one {} -w $fw"
		gcc -m32 $san -o build/cable-ble-sim "$out"/*.o -lpthread -lm
	else
		fw="-Ible/nozlib $app"
		printf '%s\n' ../main/{cable_ble,bt,kestrel_nimble}.c | $jobs "one {} $ours $stack $fw"
		c2="-D__EMBEDDED__ -DCODEC2_MODE_EN_DEFAULT=0 -DCODEC2_MODE_3200_EN=1 -DCODEC2_MODE_1300_EN=1 -DCODEC2_MODE_700C_EN=1 -DGIT_HASH='\"\"' -I$C2/include/codec2 -I$C2/src"
		printf '%s\n' cable_sim.c radio_air.c hw_host.c web_host.c net_host.c deck_host.c ../main/{kestrel,kestrel_parse,voice,tiles,print,labels,scr_map,scr_main,scr_extra,scr_gps,scr_chat,scr_tablet}.c \
			../main/{pics,picture,jpgdec,jpgenc,json}.c ../main/ui/{gfx,ui}.c ../components/tjpgd/tjpgd.c $services | $jobs "one {} -w $fw"
		printf '%s\n' $C2/src/*.c $C2/port/codec2_port.c | $jobs "one {} -w $fw $c2"
		gcc -m32 $san -o build/cable-ble-sim-tdeck "$out"/*.o -lpthread -lm
	fi
done
ls -l build/cable-ble-sim*
