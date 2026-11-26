#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) noknok
#
# sync_build_dirs.sh - point the bench build dirs at THIS checkout before regress_all.sh.
#
# regress_all.sh builds stage-1 from ~/dev/ch32fun/noknok_stage1 and runs its helpers from
# ~/dev/ch32fun/noknok_stage0/test. Those dirs are shared bench scratch and usually hold
# whatever was built last (often the released stage-1), so a regression of a branch would
# silently test the wrong source. This copies the stage-1 source, the chip ports and the
# test scripts from the checkout this script lives in, after a timestamped backup.
#
# Usage (on the bench Pi):  sh <checkout>/firmware/stage0/test/sync_build_dirs.sh
#         restore:          the script prints the backup dir; copy it back the same way.
set -eu
SRC=$(cd "$(dirname "$0")/../.." && pwd)          # <checkout>/firmware
CF=${CH32FUN_ROOT:-/home/noknok/dev/ch32fun}
S1=$CF/noknok_stage1
T=$CF/noknok_stage0/test
PORT=$CF/port
BK=$CF/_backup_sync_$(date +%Y%m%d_%H%M%S)

[ -f "$SRC/stage1/noknok_stage1.c" ] || { echo "not a module-I2C-bootloader checkout: $SRC"; exit 2; }
[ -d "$S1" ] && [ -d "$T" ] || { echo "missing build dirs under $CF"; exit 2; }

mkdir -p "$BK"
cp -a "$S1" "$BK/noknok_stage1"
cp -a "$T" "$BK/noknok_stage0_test"
if [ -d "$PORT" ]; then cp -a "$PORT" "$BK/port"; fi

cp "$SRC"/stage1/* "$S1/"
mkdir -p "$PORT" && cp "$SRC"/port/* "$PORT/"
for f in "$SRC"/stage0/test/*.sh "$SRC"/stage0/test/*.py "$SRC"/stage0/test/*.ld "$SRC"/stage0/test/*.c; do
  if [ -f "$f" ]; then cp "$f" "$T/"; fi
done

echo "source:  $SRC ($(git -C "$SRC" log --oneline -1 2>/dev/null || echo 'no git'))"
echo "synced:  $S1, $PORT, $T"
echo "backup:  $BK"
grep -n "define S1_VERSION_M[AI][JN]OR" "$S1/noknok_stage1.c" || true   # V003 line = the second pair
