#!/bin/sh
# dev351.sh - DEV-351 bench driver on the old Pi4. Usage:
#   dev351.sh pico <STEP> [args...]      run one Pico step (state report clear set softreset stage1 stage1only)
#   dev351.sh swd <tag> [-t|-3]          forensic SWD dump into ~/dev351/out/<tag>/ (works unprotected only)
#   dev351.sh flash <img> [-t|-3]        SWD erase+write+readback+reboot
#   dev351.sh unprotect                  minichlink -3 -p  (Qwiic UNPLUGGED, LinkE powers the board)
# SPDX-License-Identifier: MIT
M="$HOME/dev/ch32fun/minichlink/minichlink"
D="$HOME/dev351"
sudo -S -v <<EOP >/dev/null 2>&1
${BENCH_SUDO_PW:?set BENCH_SUDO_PW}
EOP
case "$1" in
pico)
  shift; STEP="$1"; shift
  ARGS=""; for a in "$@"; do ARGS="$ARGS${ARGS:+, }$a"; done
  sed -e "1,/^ARGS/ s/^STEP = .*/STEP = \"$STEP\"/" -e "s/^ARGS = .*/ARGS = [$ARGS]/" $D/dev351_pico.py > $D/_step.py
  cd ~/dev/pico && python3 pico.py run $D/_step.py 90 ;;
swd)
  TAG="$2"; PWR="${3:--t}"; O="$D/out/$TAG"; mkdir -p "$O"
  sudo $M $PWR -i 2>&1 | grep -E 'Part|UUID|UNIID|Read protection|link error|Could not' | sort -u | head -8
  sudo $M $PWR -r "$O/ob.bin" 0x1FFFF800 16 >/dev/null 2>&1
  sudo $M $PWR -r "$O/flashregs.bin" 0x40022000 36 >/dev/null 2>&1
  sudo $M $PWR -r "$O/ram.bin" 0x200007F0 16 >/dev/null 2>&1
  sudo $M $PWR -r "$O/flash16k.bin" 0x08000000 16384 >/dev/null 2>&1
  for f in ob flashregs ram; do printf "%-9s " $f; python3 -c "import sys;print(open(sys.argv[1],'rb').read().hex())" "$O/$f.bin"; done
  printf "flash16k  %s bytes crc32 " "$(stat -c %s "$O/flash16k.bin")"; python3 -c "import zlib,sys;print('%08x'%zlib.crc32(open(sys.argv[1],'rb').read()))" "$O/flash16k.bin"
  sudo $M $PWR -b >/dev/null 2>&1 ;;
flash)
  sh ~/dev/ch32fun/flash_full_l2.sh "$2" "" "${3:--t}" ;;
unprotect)
  echo '' | sudo $M -3 -p 2>&1 | tail -5 ;;
esac
