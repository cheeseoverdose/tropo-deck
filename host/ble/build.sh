#!/bin/bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# host/build/cable-ble-sim: cable-sim (../cable_sim.c, a T-Beam Supreme on this computer) with the radio's own Bluetooth code on ESP-IDF's own
# NimBLE, and a pretend chip under that (port.c). For test_ble.py, and for the tablet's tests on an emulator.
#
#   host/ble/build.sh ESP-IDF [cJSON]
#
# ESP-IDF 5.5.7, or as much of it as this takes: components/bt/host/nimble/{nimble,port}, bt/common/include, bt/porting; and cJSON. It is a 32-bit
# program, as the radio's is, so gcc needs its 32-bit libraries (gcc-multilib). It checks its own use of memory, and stops at the first that is wrong;
# SAN= leaves that out.
set -e
idf=$(realpath "$1") cjson=$(realpath "${2:-$1/components/json/cJSON}")
cd "$(dirname "$0")/.."
san=${SAN--fsanitize=address -fno-omit-frame-pointer}
out=build/ble bt=$idf/components/bt ni=$bt/host/nimble/nimble
rm -rf $out && mkdir -p $out
one() {		# SOURCE FLAGS...
	local src=$1; shift
	gcc -m32 -O1 -g $san -D_GNU_SOURCE "$@" -c "$src" -o "$out/o_$(basename "$(dirname "$src")")_$(basename "$src" .c).o" || { echo "$src" >&2; return 1; }
}
export -f one; export out san

# The stack, as the radio has it: other people's code, so its compiler's remarks are left out
inc="-Ible/shim -I$bt/host/nimble/port/include -I$bt/common/include -I$bt/porting/include"
for d in "$ni"/nimble/host/services/*/include; do inc="$inc -I$d"; done
for d in nimble/include nimble/host/include nimble/host/util/include nimble/host/store/config/include nimble/transport/include porting/nimble/include ext/tinycrypt/include; do inc="$inc -I$ni/$d"; done
stack="-DESP_PLATFORM=1 -include ble/shim/esp_err.h -include ble/shim/esp_attr.h $inc"
host=$(ls "$ni"/nimble/host/src/*.c | grep -v 'ble_dtm.c\|ble_hs_iso.c')
printf '%s\n' $host "$ni"/nimble/host/util/src/*.c "$ni"/nimble/host/store/config/src/ble_store_{config,nvs}.c "$ni"/nimble/host/services/{gap,gatt}/src/*.c \
	"$ni"/nimble/transport/src/transport.c "$ni"/porting/nimble/src/{endian,mem,os_mbuf}.c "$bt"/porting/mem/{bt_osi_mem,os_mempool}.c \
	"$bt"/host/nimble/port/src/esp_nimble_mem.c "$ni"/ext/tinycrypt/src/*.c | xargs -P "$(nproc)" -I{} bash -c "one {} -w $stack"
bash -c "one '$ni/porting/nimble/src/os_msys_init.c' -w $stack -include syscfg/syscfg.h"
# ... and what is ours, with every remark
ours="-Wall -Wextra -Werror -Wno-unused-parameter"
bash -c "one ble/port.c $ours $stack"
T=../main/tbeam N=../components/tnb
fw="-I../main -I../main/ui -I$N -I$N/shim -I../components/tlink/include -I../components/tjpgd -I../components/codec2/include -DKD_TBEAM1W=1 -DKD_SUPREME=1 -I$T -I$cjson -DSIM_CLOCK=1 -DSIM_BLE=1"
bash -c "one ../main/cable_ble.c $ours $stack $fw"
printf '%s\n' cable_sim.c radio_air.c hw_host.c tb_web_host.c net_host.c ../main/cable.c $T/{tb_json,oled,tb_ui,tb_edit,tb_screens,tb_settings,tb_chat}.c \
	../main/{app_common,gps,still,aprs_svc,inbox,companion,wspr,wspr_svc,cw,tnb_glue,chat,chatnet,chatting,letters,net}.c $N/{navigate,aprs,position,weather}/*.c \
	../components/tlink/src/*.c "$cjson/cJSON.c" | xargs -P "$(nproc)" -I{} bash -c "one {} -w $fw"
gcc -m32 $san -o build/cable-ble-sim $out/*.o -lpthread -lm
ls -l build/cable-ble-sim
