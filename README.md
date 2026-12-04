# noknok I²C Module Bootloader

Shared **CH32V003 bootloader** that lets any noknok I²C module be re-flashed
**over the I²C bus** — no SWDIO cable required. One codebase, SWD-flashed once per
module at manufacture; all later application updates happen wirelessly via the Pico.

This is the firmware foundation for **PoC v2 Step 4** (wireless module OTA). Full
design rationale lives in Confluence → *Software Development* → "I²C Module
Bootloader — Design & Process (PoC v2 Step 4)".

> **Status:** **hardware-validated.** The full I²C OTA loop is proven on the LED Button
> board (Jun 2026) — blank-board first flash, running-app `0xB0` round-trip, and
> power-loss-mid-flash recovery all pass, with the buzzer and knob daisy-chained on the
> same bus. The buzzer and knob applications are relinked for the bootloader as well.
>
> **Released stage-1 today: V003 1.2.0, X035 1.0.0.** Stage-1 V003 1.3.0 (DEV-22: `0xB4` at `0x7E`, module type in
> the metadata, new status LED behaviour) is built and in this repo's source but **not served yet**, see the
> [CHANGELOG](CHANGELOG.md). Where this README names 1.3.0, it describes that planned, unreleased version. The X035
> source builds the released 1.0.0.

> **Stage-0 / stage-1 split (Sep 2026, DEV-31):** built and SWD-bench-validated — 4/4
> tests, including recovery from a deliberately half-written stage-1. Stage-0 is 704 B
> in a frozen 1 KB reservation; stage-1 is 2984 B (v1.2.0) in **4 KB** (layout 2 since 11 Sep 2026 — the app base moved from `0x1000` to `0x1400`). **Validated over I²C on
> 11 Sep 2026** — a real stage-1 self-update v1.0.0 → v1.0.1 over the bus, confirmed from
> both the I²C and SWD sides. `firmware/src/` (the monolithic bootloader) is still what every
> existing module runs until they are re-flashed.

> **CH32X035 port (Oct 2026, DEV-124):** the same stage-0/stage-1 runs on the CH32X035 power
> manager of the noknok PicoHub (MOD-0011), **flash layout 3**. One source, one small port header
> per chip (`firmware/port/`); the CH32V003 binaries rebuild byte-identical. Bench-validated over
> I²C on 19 Oct 2026: app updates, stage-1 self-update 1.0.0 → 1.0.1, chip-family guard, an
> interrupted update parked and rescued, 7 power cuts during updates with 7 recoveries. See
> "Chip ports" below.

## Repo layout

Version history: [`CHANGELOG.md`](CHANGELOG.md).

| Path | What | Status |
|------|------|--------|
| `firmware/stage0/` | Frozen stage-0 — applies stage-1 updates, then jumps to stage-1. Never changes after manufacture. | New (DEV-31) |
| `firmware/stage1/` | The real bootloader, relinked to `0x0400`. I²C flashing + self-update. | New (DEV-31) |
| `firmware/src/` | The original monolithic 4 KB bootloader. | **Legacy** — what shipped modules run until re-flashed; retire once they are |
| `firmware/port/` | **Chip ports** (DEV-124): `port_ch32v003.h`, `port_ch32x035.h` — flash map, page size, RAM cells, I²C pins, LED, watchdog, reset-flag policy. Everything else is shared. | New (Oct 2026) |
| `firmware/stage0/test/` | Stage-0 bench harness + test-image builder; `mk_full.py` builds the full SWD image (`--chip x035` for the PicoHub). | — |
| `firmware/test/fast_erase_probe/` | Probe proving CH32V003 64-byte erase granularity. | — |
| `firmware/bin/noknok_stage1.bin` | The **released** CH32V003 stage-1 — what brains in the field download. | 1.2.0 |
| `firmware/bin/noknok_stage0_x035.bin`, `noknok_stage1_x035.bin` | The released CH32X035 stage-0 (688 B) and stage-1 (3392 B) for the noknok PicoHub; `firmware/index_x035.json` describes the stage-1 (layout 3). Not distributed over the air yet (no registry entry). | 1.0.0 |
| `firmware/index.json` | **The field-distribution index for stage-1**: version, url, layout, size, crc32 — all required. Every brain reads it (via the Ecosystem registry, `bootloader.stage1`) on its daily check and brings any module below `version` up to it over the bus. **Update it in the same commit as the `.bin`, generated from the binary** — see [Ecosystem firmware-index.md](https://github.com/buildwithnoknok/Ecosystem/blob/main/software/firmware-index.md). This repo is public so raw URLs resolve. | New (12 Sep 2026) |
| `docs/stage0-design.md` | Full stage-0 / stage-1 design spec. | — |

## Flash map (16 KB)

| Region | Address | Size | Written by | Notes |
|--------|---------|------|-----------|-------|
| **Stage-0** | `0x0000_0000` | 1 KB | SWD (once) | Runs first on every reset. **Frozen forever.** Measured 704 B. |
| **Stage-1** | `0x0000_0400` | 4 KB | stage-0, from staging | The real bootloader. Field-updatable. Measured 2984 B (v1.2.0). **Base must be 1 KB aligned** (mtvec). |
| Application | `0x0000_1400` | ~10.9 KB | I²C OTA | The module's real firmware, linked at the `0x1400` offset (layout 2). |
| **Control block** | `0x0000_3F80` | 64 B | stage-1 (set) / stage-0 (clear) | Update marker + staging descriptor + `app_base`. |
| Metadata | `0x0000_3FC0` | 64 B | I²C OTA | Validity marker: `{magic, app_length, app_crc32}`. |

**Layout 2 (11 Sep 2026):** the bootloader reservation is **5 KB** — 1 KB stage-0 + 4 KB stage-1
— and every application is linked at `0x1400`. Layout 1 (3 KB stage-1, app at `0x1000`, the
legacy monolithic bootloader's base) was outgrown after the DEV-31 hardening left 164 B in
stage-1 with the DEV-22 flashing-interface work still to land. Stage-0 needed no change — it
reads the app base from the control block — and the stage-1 image header carries the layout
id (`2`), so a layout-1 image can never be installed on a layout-2 module or vice versa
(`VERIFY_STAGE1` error 8). An app linked at `0x1400` will not run under the legacy monolithic
bootloader, and vice versa: the whole fleet moves together (SWD, once).

The flash controller addresses flash via the `0x0800_0000` alias; execution/reset
uses the `0x0000_0000` alias.

## Chip ports (DEV-124)

The protocol, the stage-0/stage-1 split, the control block, image header, CRC32, layout byte,
boot-attempt counters and the boot decision are **one shared core** (`stage0/noknok_stage0.c`,
`stage1/noknok_stage1.c`). What differs per chip is one header in `firmware/port/`:

| | CH32V003 (I²C modules) | CH32X035 (noknok PicoHub power manager) |
|---|---|---|
| Flash layout id | **2** | **3** |
| Flash | 16 KB, 64 B fast pages | 62 KB, 256 B fast pages (same FTER/FTPG sequence, 64-word buffer) |
| Stage-0 / stage-1 / app | `0x0000` / `0x0400` / `0x1400` | `0x0000` / `0x0400` / `0x1400` (app up to `0xF3FF`, 56 KB) |
| Control block / metadata | `0x3F80` / `0x3FC0` | `0xF400` / `0xF500` |
| No-init RAM cells | `0x200007F0` | `0x20004FF0` |
| Stage-1 header | base + `0x100`, 16 B | base + `0x200`, 20 B (+ target `X035`) |
| App header required | optional, planned for 1.3.0 (not released): `NKA1`, target `V003`, layout 2, version, **type** (20 B) at app base + `0x100`; no header = installs with type 0; a header naming another chip/layout = VERIFY error **9** | yes: `NKA1`, target `X035`, layout 3 at app base + `0x200`, else VERIFY error **9** |
| Module type for `0xB4` (metadata word 3) | from the app header (planned 1.3.0, not released) | none: no `0xB4` at `0x7E` (the brain knows the PicoHub as type `0x07` from its app) |
| I²C pins | PC1/PC2 | PC16/PC17 (I2C1 remap), bus A of the PicoHub |
| Status LED in flash mode | PD1: planned 1.3.0 (not released): untouched for a ~2 s SWD window, then SDI disabled and per-state patterns (double blink = waiting, 1 Hz = transfer, 5 Hz = error); 1.2.0 ~3 Hz | PB12 (D4), 1 Hz |
| Watchdog armed before the app | ~2 s (LSI /64, 4095) | ~2 s (46.9 kHz /64, 1465) |
| Reset flags | stage-1 reads and clears them | stage-1 leaves them for the app (cold vs warm start); clears them only in flash mode |

Each chip has its own stage-1 version line (V003 1.2.0, X035 1.0.0). Layout ids are unique across
chip families, so the brain's exact layout gate never pairs an image with the wrong chip, and a
stage-1 refuses another family's stage-1 (error 8). With a 256 B flash page and the protocol's
64 B `WRITE_CHUNK`, the X035 stage-1 collects four chunks in RAM and programs each page once.

Build: `make` (V003) or `make CHIP=x035` in `stage0/` and `stage1/`; full SWD image:
`python3 firmware/stage0/test/mk_full.py --chip x035 <stage0> <stage1> <app> <out>`.
Bench tests for the X035: repo `module-I2C-picohub-MOD-0011`, `firmware/test/bl_x035_bench.py`.

## Boot decision (every reset)

Two levels. Stage-0 decides only whether to install a pending bootloader update;
everything about the application stays stage-1's job.

**Stage-0**

1. Control-block marker set and staging descriptor sane? → erase stage-1, copy
   staging → stage-1 (verify + retry per page), clear the marker, **reset**.
2. Else stage-1's first word isn't `0xFFFFFFFF`? → **jump to stage-1** (`0x0400`).
3. Else → no stage-1 ever programmed: halt, SWD recovery. (Factory error only.)

**Stage-1** — behaviour unchanged

1. Handoff magic set in no-init RAM (`0x200007F0`)? → **flash mode** (app asked for update).
2. Else `CRC32(app) == metadata.crc32`? → **jump to app** (`0x1400`).
3. Else → **flash mode** (blank/corrupt chip → safe recovery).

A half-flashed or blank module always lands safely in the bootloader. **Stage-0 never
touches SDI**, so SWD remains the unbrickable hardware fallback at all times — including
in stage-0's halt state.

## I²C protocol (flash mode, address `0x7E`)

| Command | Dir | Payload | Action |
|---------|-----|---------|--------|
| `0x01` ERASE | write | — | Erase the app region + metadata (12 × 1 KB). |
| `0x02` WRITE_CHUNK | write | `[offHi, offLo, 64 B]` | Fast-program one 64-byte page. |
| `0x03` READ_STATUS | read | → `[state, last_error]` | `state`: 0 IDLE / 1 BUSY / 2 READY / 3 ERROR. |
| `0x04` VERIFY | write | `[len(4 LE), crc32(4 LE)]` | CRC-check, then write the validity marker. |
| `0x05` BOOT | write | — | Boot the app — or, if a stage-1 update is pending, reset so stage-0 installs it. |
| `0x06` VERIFY_STAGE1 | write | `[len(4 LE), crc32(4 LE)]` | **stage-1 only.** CRC-check the staged stage-1; on match, arm stage-0. |
| `0xB1` GET_VERSION | write, then read | → `[proto, major, minor, patch, layout]` | **stage-1 only.** Bootloader version **+ flash layout id** (5th byte, since v1.2.0 — apps answer 4 bytes; a pre-1.2.0 stage-1 clocks out `0x00` there). |
| `0xB3` GET_UID | write, then read | → 8-byte chip UID | **stage-1 only.** Same bytes/order as the enumeration reply — lets the Conductor identify a module parked here. |
| `0xB4` GET_ID | write, then read | → `[UID x8][TYPE][CRC8]` | ADR-005. **Not answered by the released stage-1 (V003 1.2.0 / X035 1.0.0)**; planned for V003 1.3.0 (the X035 stage-1 does not answer it). The apps answer it (DEV-21). Exactly the 0x7F enumeration reply. TYPE = metadata word 3: written by VERIFY, kept across ERASE (only the type word is programmed back, the magic stays blank), so a module parked mid-update still says what it is. `0` = unknown (metadata from stage-1 <= 1.2.0 and an app without header, or a power cut in the ms between the last erase and the type write). |

**A stage-1 update is the same transfer as an application update** — same `ERASE`, same
`WRITE_CHUNK`, same staging area (the app region). Only the closing command differs:

```
app update:      ERASE → WRITE_CHUNK ×N → VERIFY(0x04)        → BOOT
stage-1 update:  ERASE → WRITE_CHUNK ×N → VERIFY_STAGE1(0x06) → BOOT
```

Nothing is armed until the CRC matches, so a failed or interrupted transfer leaves no
marker and the module boots the existing stage-1 unchanged. A bootloader update always
destroys the application (the staging area *is* the app region), so the host re-pushes
the app straight afterwards.

`0xB1` matches the application's `GET_VERSION` so the Conductor can ask anything on the
bus for its version — no ambiguity, since the bootloader answers at `0x7E` and apps at
their runtime address. **Since stage-1 v1.2.0 the bootloader's reply is 5 bytes**, the 5th
being the flash layout id straight from the image header (`2` = stage-1 4 KB, app `0x1400`),
so the host reads the layout from the module instead of inferring it from the version.
Apps still answer 4 bytes. Reading 5 from a pre-1.2.0 stage-1 yields `0x00` as byte 5 = "did
not say". The legacy monolithic bootloader doesn't implement it, so
**silence means "old world" and a reply means "stage-0/stage-1 module"**.

**Error codes** (`READ_STATUS` byte 1): 1 bad chunk len · 2 bad verify len · 3 offset out of range · 4 verify len invalid · 5 CRC mismatch · 6 BOOT with no valid app · **7 app unhealthy** (stage-1 refused to boot an app that crashed three times; cleared by the next command) · **8 not a stage-1 image** (`VERIFY_STAGE1` header check failed) · **9 wrong application** (app header names another chip or layout; X035: header missing).

**The app is watched.** Stage-1 counts every boot of the application; the app clears the counter once its I2C address is assigned, and every noknok app runs the independent watchdog so a hang becomes a warm reset. **Since v1.2.0 stage-1 arms the IWDG itself (~2 s) before jumping**, so an app that dies *before* its own `iwdg_init()` — a wrongly-linked image, an early fault — is watchdog-reset and counted too, instead of hanging silently (the 12 Sep 2026 layout-mismatch incident). The IWDG cannot be stopped: every app must kick it, and its first kick must come within ~2 s of the jump (ours: < 300 ms). A valid-CRC app that crashes three times in a row (three consecutive **watchdog** resets — any other reset cause starts a fresh series) is parked here with error 7 instead of being booted forever, and the Conductor's `rescue_parked_module()` puts it right by UID (`0xB3`). Contract for app authors: `Ecosystem/software/bootloader-update.md` §3.

A running app enters the bootloader when the Pico sends it command `0xB0`
(ENTER_BOOTLOADER): the app writes magic `0x6E6B4231` to `0x200007F0` and resets.

**CRC32** = standard zlib (poly `0xEDB88320`, init/final `0xFFFFFFFF`) — matches
Python `binascii.crc32` on the Pico. The Pico pads the final 64-byte page with
`0xFF`; CRC is computed over the true app length.

## Build & flash

Requires [cnlohr/ch32fun](https://github.com/cnlohr/ch32fun) checked out next to
this project.

```sh
cd firmware/stage0 && make build   # → noknok_stage0.bin  (704 B / 1 KB)
cd firmware/stage1 && make build   # → noknok_stage1.bin  (2984 B / 4 KB)
```

Layouts are set by `stage0/stage0.ld` (`ORIGIN 0x0000`, 1 KB) and
`stage1/stage1.ld` (`ORIGIN 0x0400`, 4096 B). Both linker scripts `ASSERT` their
start address, so a mismatched pair fails the build rather than producing a stage-0
that jumps into nothing.

**Stage-0 does not use `ch32fun.mk`.** It links only its own `start.S` plus its C
file, using `ch32fun.h` for register definitions only. Linking `ch32fun.c` cost
248 B — a 38-entry interrupt vector table and a general-purpose reset handler, in
code that never enables an interrupt. Dropping it took stage-0 from 936 B to 500 B (704 B today, after the DEV-31 hardening: CRC gates and retry-by-reset).
Stage-1 *does* use `ch32fun.mk`; it needs the vector table for the I²C handlers.

## Regression — run before any stage-1 release

```sh
sh firmware/stage0/test/regress_all.sh      # on the bench Pi, ~4.5 min, PASS/FAIL table
```

One command covers the whole chain: the ten stage-0 SWD images (every power-loss window
and every corrupt-descriptor attack), the stage-1 self-update over I²C cross-checked over
SWD, the Conductor's `stage1_update()` with app restore, the wrong-file refusal, the
hanging-app park, the silent-app park (an app that never arms a watchdog — stage-1 v1.2.0
arms it first), and the parked-module rescue. Each step, what it proves and what a FAIL
means: [`firmware/stage0/test/TESTS.md`](firmware/stage0/test/TESTS.md). Mandatory before a
stage-1 release (there is no rollback), a stage-0 change, an app change to the boot/watchdog
block, a Conductor flashing/state change, or a production batch.

To flash a module, build one combined image rather than flashing the stages
separately — see [Recovery & SWD flashing](#recovery--swd-flashing) below.
`firmware/stage0/test/build_test_images.py` builds exactly this kind of image.

The legacy monolithic bootloader still builds from `firmware/src/`
(`make build` → `noknok_bootloader.bin`, 2132 B, 4 KB layout via `bootloader.ld`).

## Recovery & SWD flashing

The **5-pin SWIO header** (`GND, SWIO, RST, VCC`) is the unbrickable hardware
backstop. It talks to the RISC-V debug module directly — independent of flash
contents — so it works even when flash is blank or corrupt. I²C OTA can **never**
permanently brick a module: the flasher refuses to write below the app base (the
bootloader's own region) and only writes the validity marker after a full,
CRC-verified flash, so a failed or interrupted OTA simply leaves the module waiting
safely in the bootloader at `0x7E`.

Flash-controller addresses use the `0x0800_0000` alias.

### 1. Install / restore the bootloader (the normal recovery)

Run once per blank board, or to recover a module whose **bootloader** got corrupted.

With the stage-0 / stage-1 split, flash **one combined image** containing stage-0 at
`0x0000` and stage-1 at `0x0400` — flashing the two separately would whole-erase the
chip between steps and wipe the first one:

```sh
minichlink -w combined.bin flash -b
```

Legacy monolithic bootloader (what shipped modules run):

```sh
cd firmware/src
make flash        # SWD-flash the bootloader at 0x0800_0000 via WCH-LinkE + minichlink
```

minichlink whole-erases the chip first, so this also clears any application +
metadata. On the next boot the bootloader finds no valid app → waits in flash mode at
`0x7E`. From there, flash the application over I²C from the Pico
(`module_flasher.py` in `brain-Pico`). **This is the standard way to bring up a blank
board and to recover from almost any failure.**

### 2. SWD-flash an application directly (skip the Pico)

The application is linked at the `0x1400` offset (layout 2; `0x1000` under the legacy monolithic bootloader), so it must be written at flash
address **`0x0800_1400`** — *not* `0x0800_0000` (that would overwrite the
bootloader). The bootloader will also only jump to the app once a valid **metadata
marker** exists at `0x0800_3FC0`, which a bare SWD app-write does not create.

→ In practice, **don't**: use the I²C flasher, which writes the app *and* the
metadata in one pass. If you only need to get a module running on the bench without
the Pico, use option 3 instead.

### 3. Bench / last-resort: run an app WITHOUT the bootloader

For bench debugging or a guaranteed-working unit, build the application as a normal
**full-flash image (linked at `0x0000`)** and SWD-flash it at `0x0800_0000`:

- Build the module's pre-bootloader (standalone) firmware — i.e. with the stock
  ch32fun linker, *without* the `LINKER_SCRIPT := app.ld` line — and `make flash`.
- minichlink whole-erases and writes at `0x0800_0000`; the chip runs the app
  directly, no bootloader, no OTA.
- To return the module to the OTA system, repeat **option 1** (re-flash the
  bootloader), then flash the app over I²C.

### Notes

- **SWIO is shared with the status LED (PD1).** The WCH-LinkE drives SWIO during
  connect/reset; bench-validate that SWD still flashes reliably with the LED fitted on
  the module (the LED is currently only on the flashing fixture). *(Open item.)*
- The bootloader never erases or writes its own region, so option 1 is always
  available as long as the SWIO header is reachable.

## Compatibility

Generic across all noknok **CH32V003** I²C modules (Buzzer, Knob, LED Button).
USB-C modules (CH32V203) use the separate
[module-USB-bootloader](https://github.com/buildwithnoknok/module-USB-bootloader),
which gets the same stage-0 / stage-1 treatment with its own layout.

Each module's application must be **relinked at the `0x1400` offset** (layout 2) and reserve
the top 16 bytes of RAM for the handoff cell. See the design doc for details.

**Layout 2 moved the app base** from `0x1000` (legacy bootloader / layout 1) to `0x1400`. Apps
built before 11 Sep 2026 must be rebuilt from source with the current `app.ld`; the module
READMEs list the first version on the new layout (LED Button 2.4.0, Buzzer 3.5.0, Knob 2.3.0,
Display 0.5.0).

## Flashing a factory / read-protected board

Brand-new CH32V003 chips often ship with **read protection enabled** (RDPR), which
silently blocks flashing. `minichlink -i` will read the chip ID but show
`Read protection: enabled`, and writes fail with "nothing connected"-style errors.

Disable protection first (this also mass-erases the chip - fine for a blank board),
then flash:

    minichlink -p      # disable read protection + mass-erase
    make flash         # now writes normally

Bench tip: when hand-holding wires to the 5 SWD pads, contact is flaky (3V3 is the
usual dropout). Run `make flash` in a short retry loop and it catches the moment
contact is good. Pin grabbers directly on the MCU legs are more reliable than the pads.

---

## License

- Code: MIT — see [LICENSE](LICENSE).

---

## Safety & Liability

noknok hardware is an electronic device and a DIY/maker kit. You assemble, modify, flash, power, and operate it at your own risk, and it is provided as is, without warranty. See the full notice: [License, Safety & Liability](https://buildwithnoknok.github.io/safety-and-license/).
