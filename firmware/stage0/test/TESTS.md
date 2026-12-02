# DEV-31 regression catalogue — stage-0 / stage-1 / app / Conductor

**Run it:** on the Pi, `sh /home/noknok/dev/ch32fun/noknok_stage0/test/regress_all.sh`
(about 4 minutes, prints a PASS/FAIL table). Everything below is what that one command runs,
in order, and what a FAIL in each step means. The scripts are the source of truth — this file
explains them; it never replaces them.

**When to run it — mandatory before:**

| Change | Why |
|---|---|
| any stage-1 release (`firmware/bin/noknok_stage1.bin`) | stage-1 is field-updatable but has **no rollback** — the regression is the gate |
| any change to stage-0 | should never happen after the first batch; if it does, all 10 SWD images must still pass |
| an app change touching boot, enumeration, `SystemInit()`, the watchdog or the linker script | the app is a party to the boot contract (health clear, reserved RAM) |
| a Conductor change touching `module_flasher.py`, `_save_state()`, `stage1_update()`, `rescue_parked_module()` | steps 3, 4 and 7 are the Conductor's proof |
| programming a production batch (DEV-29) | last look before the frozen stage-0 goes into 100+ boards |

Everything else (an app's feature code, Pico product scripts) does not need it.

**Bench needed:** the reference bench from Confluence *"Firmware Bench — How to Build and Drive
One"* — WCH-LinkE on the LED Button's SWD pads (target power OFF, GND + SWIO), Pico on the Pi
with the LED Button on its I2C bus, a pull-up source on the bus (a legacy buzzer works and
doubles as the "other module" for step 7), the bench files listed at the top of `regress_all.sh`
on the Pico. Read protection on the LED Button must be off.

**Bus A must carry the LED Button (26 Nov 2026, DEV-22):** the bench scripts (`bench_stage1.py`, `bench_conductor_stage1.py`, `bench_wrongfile.py`, `bench_state_merge.py`) use bus A of the Pico. If the LED Button sits on bus B, the first steps fail without a useful message. Either move it to bus A, or swap the bus A/B pins in the Pico's `settings.toml` for the run (back it up first and restore it afterwards). The preflight also needs `bench_*.py` and `keyboard_firmware.bin` pushed to the Pico (`./pico.py put`).

**Pico files (updated 10 Nov 2026, DEV-231):** the compiled `noknok.mpy` / `module_flasher.mpy` that a brain image ships are accepted by the preflight; do NOT push the big `noknok.py` source next to them (CircuitPython loads the source first and the Pico runs out of memory: the 9 Nov 2026 run on the product brain failed 4 steps that way). `badapp_status.py` takes the I2C pins from the Pico's `settings.toml` (bus A, then bus B), else the old GP8/GP9 wiring. The restore image is built with the RELEASE stage-1 (patch 0), so the board ends the run on the published bootloader.

The runner **builds stage-0, stage-1 and the LED Button app from source** first (three stage-1
versions PATCH 0 / 1 / 2 of whatever `S1_VERSION_*` says, e.g. 1.2.0 / 1.2.1 / 1.2.2; the
full restore image is assembled by `mk_full.py`), so it tests what is checked out, not
whatever binaries were lying around. **"Checked out" means the bench build dirs**
(`~/dev/ch32fun/noknok_stage1`, `noknok_stage0/test`), not your git clone: before testing a
branch, run `sh <clone>/firmware/stage0/test/sync_build_dirs.sh` (copies stage-1, the chip
ports and these scripts from the clone, after a timestamped backup). Layout constants (app base `0x1400`) live in
`mk_full.py`, `build_test_images.py`, `fake_app.ld`, `fake_stage1.ld` — keep them in step
with `noknok_stage1.c` and the apps' `app.ld`.

**The runner reboots the module many times over SWD with no Conductor running.** That is
only harmless because stage-1 continues the app boot-attempt series (hardening C) **across
watchdog resets only** — any other reset cause (power-on, software, SWD, NRST) starts a fresh
series. The first run of this regression (11 Sep 2026) found the original "count every warm
boot" rule parking a perfectly good app after three debugger reboots; the same false positive
would have hit a module re-plugged quickly with no Conductor around. If `conductor`/`wrongfile`
ever fail with "no LED Button" right after a passing `swd`/`i2c`, suspect that rule first.

---

## M tier — verify an installed stage-1 without `regress_all.sh` (~5 min)

`regress_all.sh` is the **L tier**: Christopher runs it, never an agent unasked (it costs a
whole usage window). For verifying a stage-1 that is already built and published — and for
DEV-31 acceptance — run this sequence instead. It is the one that passed 5/5 on 12 Sep 2026
for stage-1 1.2.0. Scripts are in `brain-Pico/software/`, run on the Pico with
`./pico.py run <script>` from `/home/noknok/dev/pico` on the Pi.

**Bench:** Pico with an LED Button and a buzzer on its I²C bus (both layout 2). On CIRCUITPY:
`noknok.py`, `module_flasher.py`, the scripts below, `noknok_stage1_new.bin` (= the published
`firmware/bin/noknok_stage1.bin`), and the layout-2 apps `keyboard_firmware.bin` and
`buzzer_firmware.bin` (from each module repo's `firmware/bin/`). Step 3 also needs the
WCH-LinkE on the LED Button's SWD pads; without it, skip step 3 and say so in the verdict.
`bench_fw_state.py`'s raw scan hardcodes GP20/GP21; on a bench wired to the Conductor default
GP8/GP9 trust only its state-file part (`"bl"` per UID), not its scan.

| # | What | How | Pass |
|---|---|---|---|
| 1 | S · state before | `bench_fw_state.py`, or a 5-byte `0xB1` read at `0x7E` with a module in the bootloader | each module's stage-1 version + layout readable |
| 2 | M · rollout through the Conductor | `bench_stage1_rollout.py` | every module reports `(1, 1, 2, 0, 2)` (proto 1, v1.2.0, layout 2), apps restored, `ALL PASS` |
| 3 | M · silent app is parked (needs SWD) | on the Pi: `sh run_badapp_test.sh silentapp` (this folder) | witness `ff 5a 5a 5a ff` (ran exactly 3×), `APP UNHEALTHY` at `0x7E` (error 7), `GET_UID` answers |
| 4 | M · rescue over the bus, no SWD | `./pico.py reset` and watch the boot log (real `code.py` path), or `bench_rescue.py` | `[RESCUE] … action=reflashed`, then both modules enumerate |
| 5 | S · state after | `bench_fw_state.py` | nothing at `0x7E`; both modules on stage-1 1.2.0 layout 2 with their current apps |

Leaves the bench as it found it (step 4 restores the parked LED Button). A FAIL at step 2 with
`layout=None` means a pre-1.2.0 stage-1 answered (it reads `0x00` as byte 5): that is the
fail-closed path, not a bug.

---

## Step 1 — `swd` · stage-0 alone, driven over SWD (`run_swd_tests.sh`)

Ten images built by `build_test_images.py`. Each = stage-0 + a *fake* stage-1 (writes a
witness word to `0x3C00` and halts, so we can tell which stage-1 ran) + staging area + control
block set up to represent one situation. After flashing, the witness and the control-block
marker are read back and compared.

| Image | Situation | Proves | Expected |
|---|---|---|---|
| `jump` | no marker, stage-1 A1 installed | stage-0 does nothing and jumps | witness A1, marker FF |
| `update` | marker set, A2 staged, good CRCs | the normal install path | witness A2, marker cleared |
| `recover` | marker set, stage-1 **half written** (power cut mid-copy) | DEV-31 core acceptance: recovery from a torn stage-1 | witness A2, marker cleared |
| `stage_cut` | power cut **mid-staging**: partial image, marker never written | nothing pending → old stage-1 untouched | witness A1, marker FF |
| `marker_nomagic` | power cut while writing the marker, **before** the magic landed | not pending → old stage-1 | witness A1, marker FF |
| `marker_garbage` | power cut while writing the marker, **after** the magic: descriptor insane | gate 2 (geometry) refuses; no erase; marker deliberately left set | witness A1, marker `6E6B5530` |
| `clear_cut` | stage-1 fully installed, marker **not yet cleared** (power cut before the last erase) | re-running the install is idempotent | witness A2, marker cleared |
| `desc_badcrc` | perfect geometry, wrong descriptor CRC (hardening A) | gate 1 refuses **before** any erase; marker left set | witness A1, marker `6E6B5530` |
| `stage_corrupt` | one flipped byte in the staged image, descriptor CRC valid (hardening A) | gate 3 refuses; marker left set | witness A1, marker `6E6B5530` |
| `chain` | stage-0 + **real** stage-1 + a fake app (writes A3) | the whole boot chain stage-0 → stage-1 → app | witness A3, marker FF |

The runner then flashes the **full image** (stage-0 + stage-1 PATCH+1 + LED Button app) so the
board is back to a product state. A "marker left set" after a refusal is by design: the next boot re-checks, and stage-1 can rewrite it. A FAIL here is a stage-0 or control-block regression — the
worst kind, because stage-0 cannot be fixed in the field. Hardening B (retry-by-reset) is code-
reviewed only; a flash failure cannot be provoked on demand.

## Step 2 — `i2c` · stage-1 updates itself over the bus (`i2c_regress.sh` → `bench_stage1.py`)

SWD-flashes stage-0 + the base stage-1 build with no app (module sits at `0x7E`). The Pico then
runs the raw `module_flasher` sequence: `GET_VERSION`, transfer the PATCH+1 build into staging,
`VERIFY_STAGE1`, `BOOT`, wait for `0x7E` to disappear *and reappear*, `GET_VERSION` → PATCH+1.
Then the Pi reads the stage-1 region back over SWD and compares it byte-for-byte with the
pushed file, and checks the control block was cleared and the staging area erased. Restores
the full image afterwards.

Proves: the real protocol end to end (`0x06`, `0xB1`, the header at `+0x100`, the disappear/
reappear wait), and that what lands in flash is exactly the file. A FAIL with `MISMATCH` is a
stage-0 copy bug; a FAIL earlier is a stage-1 protocol bug or a `module_flasher.py` regression.

## Step 3 — `conductor` · the product path (`bench_conductor_stage1.py`)

Starts from a running app. `Conductor.bootloader_version()` (drops the module into its
bootloader, asks `0xB1`, boots it back) → `Conductor.stage1_update(entry, PATCH+2 build, app_image)`
→ `bootloader_version()` again → PATCH+2, and the app is enumerated again at its old address.

Proves: what the noknok app will actually call, including the app-restore step (a stage-1
update overwrites the app region, so the Conductor must reflash the app). A FAIL here with
steps 1–2 passing is in `noknok.py`.

## Step 4 — `wrongfile` · hardening E (`bench_wrongfile.py`)

Sends a valid-CRC blob that is **not** a stage-1 image (the LED Button app, truncated to fit
the size gate) through `stage1_update()`. Expected: refused with **error 8** (`not a stage-1
image`), control block untouched, module boots its old stage-1, app still runs.

Proves: the 16-byte image header at `+0x100` is checked before anything is written. A FAIL is
either a stage-1 `do_verify_stage1()` regression or the linker putting the header somewhere
else (`stage1.ld` has an ASSERT for this — check the build log first).

## Step 5 — `badapp` · hardening C (`run_badapp_test.sh` → `badapp_status.py`)

SWD-flashes stage-0 + real stage-1 + `bad_app.c` (valid metadata and CRC, starts the IWDG,
records a witness byte, then hangs) and waits ~9 s. Expected: `0x7E` answering `[3, 7]` = flash
mode, error 7 *app unhealthy*, and the witness `FF BA BA BA FF` (the app ran on attempts 1, 2, 3
and never a 4th). The I2C check runs before the SWD read: any SWD access reboots the chip on
resume, which starts a fresh series — so the script reboots once more afterwards, waits, and
confirms the module is parked again.

Proves: a valid-but-broken app is parked after three watchdog resets instead of being dead
until SWD — the biggest field win of the hardening round. **Leaves the module parked on
purpose** — step 7 needs it (step 6 overwrites it with its own image first). A FAIL with a witness of `FF BA BA BA BA` means the counter is
not being read/incremented across resets (no-init RAM cell `0x200007F8`).

## Step 6 — `silentapp` · stage-1 v1.2.0 watchdog contract (`run_badapp_test.sh silentapp`)

Same harness as step 5 with `silent_app.c`: valid metadata and CRC, records a witness byte
(`0x5A`), then hangs **without ever touching the IWDG**. Expected: exactly as step 5 —
`0x7E` answering `[3, 7]` and the witness `FF 5A 5A 5A FF`.

Proves: stage-1 arms the independent watchdog (~2 s) *before* jumping to the application, so
an app that dies before its own `iwdg_init()` — a wrongly-linked image, an early fault — is
still reset, counted and parked instead of hanging silently. This is the direct test of the
12 Sep 2026 incident (layout-2 image on a layout-1 module: hung, needed SWD). **On a stage-1
older than 1.2.0 this step FAILS with `0x7E silent`** — that is the module hung, exactly the
old behaviour. **Leaves the module parked on purpose** — step 7 needs it.

## Step 7 — `merge` · hardening D (`bench_state_merge.py`)

With the LED Button parked from step 6: `enumerate()` (only the buzzer answers) → check
`noknok_state.json` still holds the LED Button's UID → type entry → `rescue_parked_module()`
(probes `0x7E`, reads the UID with `0xB3`, looks the type up, reflashes the app, boots) →
`enumerate()` finds the LED Button again.

Proves: the Conductor never forgets a module that is temporarily in its bootloader (the bug
found on 11 Sep 2026: `_save_state()` replaced the file), and the UID-based rescue works
end to end. A FAIL at "forgotten" is `_save_state()`; a FAIL at "did not reflash" is
`rescue_parked_module()` or `GET_UID` in stage-1.

**Board state after a full pass:** stage-0 + the base stage-1 build (the `badapp`/`silentapp` images embed it) + LED Button app, enumerated. Run `regress_all.sh` again any time — every step sets up its own start state.

---

## Not in the runner (manual, run when relevant)

| Script | What | When |
|---|---|---|
| `brain-Pico/software/bench_rescue.py` | rescue path alone, on a module you parked by hand | debugging rescue |
| `brain-Pico/software/bench_push_app.py` | push an app to the bench buzzer through `update_module()` and read `GET_VERSION` back | after changing a buzzer/knob/display app's boot block — those boards are not on the SWD rig |
| `brain-Pico/software/bench_state_collision.py` | two UIDs never share one address in the saved state; restore never builds a phantom (12 Sep 2026 fix) | after changing `_save_state()` / `_restore_state()`; needs any two live modules, restores the state file |
| `firmware/test/fast_erase_probe/` | the 64-byte fast-erase characterisation (2432 erases) | only if the silicon or the flash routine changes |
| USB / CH32V203 side | not covered here — the USB bootloader has no stage-0/stage-1 design | DEV-26 (needs the PIO-USB rig, DEV-45) |

## Adding a test

Add the image to `build_test_images.py` + a `check` line in `run_swd_tests.sh` (stage-0 behaviour),
or a `bench_*.py` in brain-Pico that prints `ALL PASS` on success and raises on failure (bus /
Conductor behaviour), then a `run` line in `regress_all.sh` **in an order that respects the
board state** the neighbours expect, and a row here.


---

## CH32X035 / MOD-0011 tests (noknok PicoHub power manager) — added 22 Oct 2026 (DEV-135)

The X035 bootloader port (DEV-124) and the power-manager firmware (DEV-121/122) have their own
tests. They are **not** part of `regress_all.sh` (that one is the CH32V003 L tier). Scripts live
in the repos named in the first column; run the Pico-side ones with `./pico.py run <script>`
from the bench Pi.

| Where | Script | Tier | What | Pass |
|---|---|---|---|---|
| module-I2C-picohub-MOD-0011 `firmware/test/` | `picohub_i2c_test.py` | M | I2C interface: enumeration as type 0x07, GET_VERSION, GET_STATUS CRC, caps, refusals, 20x bus-A cycle, SET_MIN_INPUT_VOLTAGE | `SUMMARY 22/22` (39/39 with the cycle loop) |
| module-I2C-picohub-MOD-0011 `firmware/test/` | `conductor_enum_test.py` | M | the real Conductor enumerates the X035 (needs `noknok.mpy` on the Pico) | no collision, stable address |
| module-I2C-picohub-MOD-0011 `firmware/test/` | `bl_x035_bench.py` | M | X035 bootloader: enter 0xB0, park, erase (an interrupted update looks the same); used by the rescue and DEV-134 tests | module back at 0x7E and rescued |
| module-I2C-picohub-MOD-0011 `firmware/test/` | `picohub_thermal_log.py` | M | thermal logger (holds 20 V, logs NTC, V_IN, I_IN, V_5V every 10 s), DEV-146 | log complete, no fault |
| brain-Pico `tools/bench/` | `bench_dev123.py`, `bench_dev123_cycle.py` | M | brain driver `c.picohub` (two phases around `reset_pico()`, status during `cycle_rail`) | no hang, same addresses |
| brain-Pico `tools/bench/` | `pullrun.sh` | M | DEV-124 power pull during an X035 update (board fed from a Pi USB port, `uhubctl -l 2`) | board returns, update completes or rolls back |
| brain-Pico `tools/bench/` | `bench_dev134_park_x035.py` | M | park the X035, rescue, hard reset, the USB module is found (DEV-134) | `[RESCUE] ... picohub reflashed`, no crash strikes |
| brain-Pico `tools/bench/` | `bench_dev121_log.py`, `bench_dev122_load2.py`, `_load3.py` | M | change logger for hands-on tests and load tests (reset cause, current peak, scheduled minimum voltage) | see DEV-144 / DEV-145 for the open list |

Rules for the X035 bench (from Sam and Bob, Oct 2026): flash with J1 on a 5 V source, not a PD
charger with a running contract (a halted chip made the charger latch off); a half-seated J8
clamp can halt the X035; never connect a logic analyzer or scope ground clip to anything above
5 V without a 10:1 probe; the electronic load XY-KZ35 trips at 35.5 W.

---

## Brain-driven stage-1 pass (plan V / plan X) - added 2 Dec 2026 (DEV-316 / DEV-317)

`regress_all.sh` (L tier) drives the stage-1 update with the bench scripts' own bus object. It did **not** cover the brain's
daily pass (`_stage1_pass`, T-MOD-005), which is how DEV-316 (the pass sent `0xB0` to bus A for a module on bus B)
reached a real rig. A stage-1 release is therefore also gated by:

**Plan V (V003, brain-driven):** rig with modules on bus A **and** bus B; served index 1.2.0; brain on the fixed code
(0.56 / noknok.py 1.34+), verified on the device; a TEST index publishing the new V003 stage-1 only (not the served
`firmware/index.json`); force the daily check due. Pass: every V003 module on both buses logs `[BL] ... OK (app ... restored)`,
`0xB1` = new version, app version unchanged, `0xB4` x100 at the app = its type, no field alert, enumeration complete. Roll
back to 1.2.0 (`bench_dev22_s1update.py` restore) and repeat once (2 passes).

**Plan X (X035 / PicoHub, only if X035 1.1.0 is wanted at all):** SWD recovery ready BEFORE step 1, a person at the clamp.
Same-version reinstall 1.0.0 -> 1.0.0 x5 first, then 1.0.0 -> 1.1.0 -> restore x5 per power topology, log J1 V/I. On any
failure STOP, do not mass-erase before reading the option bytes and probing 0x09 / 0x7E / 0x7F. Pass: 10/10 installs, no
read-protection change. Background: DEV-317.
