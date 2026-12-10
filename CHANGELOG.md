<!--
SPDX-License-Identifier: MIT
Copyright (c) noknok
-->

# Changelog — noknok I²C module bootloader

Stage-0 is frozen at manufacture; stage-1 is field-updatable (DEV-31). Versions below are
what `0xB1 GET_VERSION` at `0x7E` reports. There is no rollback: every stage-1 release is
gated by `firmware/stage0/test/regress_all.sh`.

## Docs - 2026-12-10

- DEV-68 - README "Recovery & SWD flashing" gets section 4, a start-to-finish SWD restore runbook for a CH32V003 module that went silent after an update: symptoms of a layout mismatch, diagnosis with `get_version()` byte 4, the per-module full images (`*_full.bin`), the power mode per module (`-3` clamp-only vs `-t` Qwiic), the UNIID1 gate with a worked example, `flash_full_l2.sh` and why its read-back compare is mandatory, reading failures (`marchid`, corruption from byte 9, PD1/SWIO, `-u`), read protection, and pads. Cross-linked with Ecosystem `software/bootloader-update.md`. Docs only, no firmware change. Breaking: no.

## Stage-1 V003 rolled back to 1.2.0 - 2026-12-08 (DEV-318 gate open)

- `firmware/index.json` serves **V003 stage-1 1.2.0** again (2984 B, crc32 5b0f52d3, the binary from `4b7ba29`).
- Why: on a field brain (code 0.59, so the DEV-316 bus-B fix is in) the daily pass updated a noknok Display and a
  noknok LED Button from 1.2.0 to 1.3.0 and **both went fully silent** (no app, nothing at `0x7E`, also after a
  cold rail power cycle). SWD recovery and root cause on the bench: new DEV bug, linked to DEV-318 / DEV-317.
- Modules already on 1.3.0 that still answer are not downgraded (the brain only updates upwards).
- 1.3.0 source and its binary stay in git history (`e2fae9c`); not served until the bug is closed.

## Stage-1 V003 1.3.0 - republished 2026-12-04 (DEV-318, system v1.6.0) - rolled back 8 Dec (above)

- `firmware/index.json` serves **V003 stage-1 1.3.0** again (3504 B, crc32 cde28f51, the same binary as `e2fae9c`,
  no rebuild). Content as described in the DEV-22 entry below. Breaking: no.
- **X035 stage-1 stays 1.0.0** (1.1.0 remains unpublished; `index_x035.json` unchanged, the registry has no CH32X035
  stage-1 entry).
- **Brains older than code 0.56 (noknok.py 1.34):** they send the `0xB0` for a bus-B module to bus A, so every
  module on I2C bus B fails its stage-1 update with "bootloader did not appear at 0x7E". Harmless: the module
  stays on 1.2.0 with its app running, but the brain raises one field alert per day. Modules on bus A update fine.
  Fix: flash a released brain image with code 0.56 or later (system v1.6.0); the next daily pass then updates the
  bus-B modules. Only a few brains are in the field (decision 4 Dec 2026), so there is no brain-first gate.

## Stage-1 V003 1.3.0 + X035 1.1.0 - 2026-11-20 (DEV-22) - withdrawn 2 Dec 2026 (DEV-316 / DEV-317); V003 1.3.0 republished 4 Dec (above)

**Status (history): written and bench-tested, rolled back on 2 Dec.** Both stage-1 builds went out with the v1.5.0 merge on
2 Dec 2026 and were rolled back the same morning (PR #2, 4b7ba29) after the first brain-driven stage-1 pass on
real hardware failed on 4 of 6 modules. What is served today is **V003 stage-1 1.2.0** (2984 B, crc32 5b0f52d3)
and **X035 stage-1 1.0.0** (3392 B, crc32 febe532f). Neither answers `0xB4` at `0x7E`. The three V003
modules were never touched (they stayed on 1.2.0 with their apps); the one PicoHub on the gate rig went silent and
needs SWD recovery. Only that gate rig is known to have run the pass before the rollback.

**Why (two separate causes):**
- **V003 (3 modules failed, DEV-316): a brain bug, not a bootloader bug.** The brain's daily stage-1 pass sent the
  `0xB0` to I2C bus A for modules that sit on bus B, so the bootloader never appeared at `0x7E`. Fixed in
  brain-Pico (branch `dev-316-stage1-bus-b`, code 0.56 / noknok.py 1.34), host-tested; not yet on any brain.
- **X035 / PicoHub power manager (1 module failed, DEV-317): cause not found.** The transfer and VERIFY were accepted,
  then the new stage-1 never answered. Open, needs a bench session with SWD recovery ready. The only thing
  1.1.0 adds for the X035 is `0xB4` with the fixed type `0x07`, which the brain already knows, so it is dropped for now.

**Where the bits are:** source and docs stay in this repo. The 1.3.0 / 1.1.0 binaries (V003 3504 B crc32 cde28f51,
X035 3672 B crc32 e3aaf47c) are in commit `e2fae9c` (`git show e2fae9c:firmware/bin/noknok_stage1.bin`); `firmware/bin/`
on main holds the served 1.2.0 / 1.0.0 builds. Do not point an index at them before the conditions below are met.

**Republish conditions:**
1. **V003 1.3.0:** the fixed brain (code 0.56 / noknok.py 1.34 or later) is on every brain (brains update themselves
   over the air; a brain on 0.55 would fail every bus-B module again, harmlessly but with a daily field alert),
   AND the hardware plan V (brain-driven stage-1 pass, modules on bus A and bus B, two passes, 0xB1 = 1.3.0, app
   unchanged, 0xB4 x100 = type) passes. Planned for system v1.6.0.
2. **X035 1.1.0:** NOT planned. Only after DEV-317 is understood and a plan X run (10/10 installs, SWD recovery ready)
   passes on a PicoHub. Until then the brain's registry has no CH32X035 stage-1 entry.

The text below describes the withdrawn builds.

- **`0xB4 GET_ID` (ADR-005)** at `0x7E`: next read = `[UID x8][TYPE][CRC8]`, the same 10 bytes
  as an app's 0x7F enumeration reply; latched in the ISR at STOP like `0xB1`/`0xB3`.
- **Module type in the metadata page** (word 3). VERIFY writes it from the app header (V003:
  `{"NKA1","V003",2,version,type}` at app base + 0x100, DEV-21) or the fixed type (X035:
  0x07). ERASE keeps it: it programs only the type word back into the blank metadata page,
  the magic stays blank, a half-loaded image never boots. Survives a stage-1 self-update too.
- **V003 app header check (tolerant):** no header = installs as before with type 0; a header
  for another chip or layout = error 9 (no metadata written).
- **V003 Flashing Interface V3:** in flash mode PD1 is left alone for ~2 s (plain SWD connect
  works), then SDI is disabled (`AFIO->PCFR1` SWCFG = 0b100, volatile) and the LED shows
  double blink (waiting), 1 Hz (transfer since ERASE) or 5 Hz (error / parked). The normal
  boot path (valid app) does NOT touch SDI or PD1 (Christopher, 22 Nov 2026: stage-1 has no rollback;
  each APP turns SDI off itself ~2 s after start-up when it drives PD1 as its status LED - rule in Ecosystem
  `bootloader-update.md` section 3). After an OTA the app starts with SDI already off (stage-1 sat in flash mode past
  the window); SWD then needs a power cycle (kept as built). Test builds: `-DBL_V3_OFF` keeps the old
  LED and never disables SDI (the regression scripts read flash over SWD in flash mode).
- `mk_full.py` writes the type word into the metadata (from the app header; X035 0x07).
- A valid-boot window variant (0.5 s, then SDI off in stage-1) was built and bench-run 22 Nov (`bench_dev22_validboot.py` 11/11: I2C install, 5 cold boots, I2C restore) and then reverted by decision; the script stays as a generic stage-1 install/cold-boot/restore check.
- Bench 20 Nov 2026 (cellar rig, bench toolchain; main 1.2.0 / X035 1.0.0 rebuild byte-identical; release sizes V003 3504 B, X035 3672 B): identity 10/10, self-update 8/8, X035 8/8 PASS (`firmware/tools/bench/`). V3: SWD works while an app runs, fails after the window in flash mode, attaches inside the window after a power cut. Found: after an OTA (stage-1 sat in flash mode > 2 s) the app is started with SDI already off, so SWD needs a power cycle until the next power-up. LED patterns not yet checked by eye; M/L-tier scripts not run (they need the LED Button on the clamp).
- Size (agent-hq gcc 14.2, ch32fun 95030fd, not the release toolchain): V003 3516 B of 4096
  (+520 B on that toolchain's 2996 B baseline), X035 3680 B of 4096 (+280 B). Breaking: no
  (layouts, `0xB1`, `0xB3` and the update protocol unchanged). Not tested on hardware yet.

## Test tooling - 2026-11-17 (DEV-77)

- DEV-77 - bench helpers that lived only on a bench host are now in `firmware/tools/bench/` (Buzzer layout-2 SWD restore + verify, stage-1 install on the bench Buzzer, parked-module probe, layout-2 image inspectors). Tools only, no firmware change. Breaking: no.

## Test tooling - 2026-11-10 (DEV-231)

- `regress_all.sh`: preflight accepts the compiled `noknok.mpy` / `module_flasher.mpy` (no 250 KB source on a product brain); the restore image uses the release stage-1 (patch 0), not the test build; `badapp_status.py` reads its I2C pins from `settings.toml`. Found by the 9 Nov 2026 run on a PicoHub rig (4 steps MemoryError, 2 steps wrong pins). Dry-checked only (shell syntax, preflight cases, pin fallback with stubs); the suite was not re-run. No firmware change, no version change.

## Chip ports - 2026-10-19 (DEV-124)

- The bootloader is now one shared core plus a small port header per chip (`firmware/port/`).
  **CH32V003:** no change: `noknok_stage0.bin` and `noknok_stage1.bin` (1.2.0) rebuild
  byte-identical, so no version moves. **CH32X035** (the power manager of the noknok PicoHub,
  MOD-0011): first build, flash layout 3. `mk_full.py` takes `--chip x035`. Breaking: no.

## Stage-1 (CH32X035)

### 1.0.0 - 2026-10-19
- DEV-124 - First CH32X035 stage-1 (3392 B / 4 KB), same protocol and hardening as the V003
  stage-1 1.2.0. Layout 3; header at base + 0x200 with target `X035`; VERIFY refuses an app
  without the X035 app header (new error 9); 256 B pages programmed from four 64 B chunks; reset
  flags left for the app on the boot path. Bench: updates, self-update to a 1.0.1 test build and
  back, foreign-image refusal, interrupted update, 7 power cuts during updates. Breaking: no.

## Stage-0 (CH32X035)

### 1 KB frozen build - 2026-10-19 (688 B)
- DEV-124 - Same source as the V003 stage-0; control block `0xF400`, 256 B pages, attempt cell
  `0x20004FF4`. Frozen once the PicoHub production batch is programmed.

## Stage-1

### 1.2.0 — 12 Sep 2026
- **Arms the IWDG (~2 s) before jumping to the application.** An app that dies before its
  own `iwdg_init()` (wrongly-linked image, early fault) is now watchdog-reset, counted by
  hardening C and parked at `0x7E` with error 7 after three strikes — instead of hanging
  silently until SWD (the 12 Sep 2026 layout-mismatch incident). The IWDG cannot be
  stopped: every application must kick it, first kick within ~2 s of the jump.
- **`0xB1 GET_VERSION` reply is now 5 bytes:** `[proto, major, minor, patch, layout]`.
  Byte 5 = flash layout id from the image header (`2`). Apps still answer 4 bytes. A
  pre-1.2.0 stage-1 read for 5 bytes yields `0x00` = "did not say".
- Size 2984 B / 4 KB (1112 B free). Regression gains step 6 `silentapp` (an app that never
  arms a watchdog must still end parked).
- Breaking for hosts that assumed a 4-byte bootloader reply; authorised (whole fleet on the
  bench, nothing shipped).

### 1.1.0 — 11 Sep 2026
- **Layout 2:** stage-1 region 3 KB → 4 KB, application base `0x1000` → `0x1400`.
  Header layout id 1 → 2; `VERIFY_STAGE1` refuses a cross-layout image (error 8).
  Apps relinked: LED Button 2.4.0, Buzzer 3.5.0, Knob 2.3.0, Display 0.5.0. Stage-0
  untouched (it reads `app_base` from the control block).

### 1.0.0 — 10/11 Sep 2026
- First field-updatable bootloader: monolithic bootloader relinked to `0x0400`, plus
  `VERIFY_STAGE1` (0x06), `GET_VERSION` (0xB1), `GET_UID` (0xB3), the app boot-attempt
  counter (hardening C, watchdog-cause rule), the image header (hardening E). Layout 1
  (stage-1 3 KB, app `0x1000`).

## Stage-0

### 1 KB frozen build — 11 Sep 2026 (704 B)
- Descriptor CRC + geometry + staged-image CRC gates before any erase (hardening A);
  install failure → retry by reset, up to 4 boots (hardening B); verify-and-retry per page.
  Hardcodes only the stage-1 base (`0x0400`) and the control block (`0x3F80`).

## Legacy (`firmware/src/`, monolithic 4 KB bootloader, app at `0x1000`)
- Jun 2026, hardware-validated. What modules ran before DEV-31. Does not answer `0xB1`.
