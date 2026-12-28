#!/bin/sh
set -eu
app=$1
src=$2/src
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
mkdir -p "$d/zephyr/sys" "$d/zmk/split/transport"
cp "$app/include/zmk/split/transport/types.h" "$d/zmk/split/transport/"
touch "$d/zephyr/sys/__assert.h" "$d/zephyr/sys_clock.h" "$d/zephyr/sys/byteorder.h" \
    "$d/zephyr/sys/util.h" "$d/zephyr/toolchain.h" "$d/zmk/sensors.h" "$d/zmk/hid_indicators_types.h"
cc -std=gnu11 -Wall -Werror -I"$d" -I"$src" -include esb/tests/mock.h \
    "$src/esb_wire.c" "$src/esb_keepalive.c" "$src/hop_policy.c" esb/tests/test.c -o "$d/test"
"$d/test"
echo "damex wire, 77-key reconcile and channel policy passed"
