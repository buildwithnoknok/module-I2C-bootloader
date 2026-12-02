# SPDX-FileCopyrightText: 2026 noknok (Christopher Houben)
# SPDX-License-Identifier: MIT
#
# bench_dev22_validboot.py - Pico (pico.py run): DEV-22 V3 on the valid-app boot path, I2C side.
# Installs the test stage-1 (s1_new.bin) on a V003 module over I2C, pushes its app (app.bin), then
# power-cycles the module's bus N times through the PicoHub (CYCLE_RAIL) and checks the app comes
# back every time (short SWD window + SDI off + brief LED flash on every cold boot must not stop the
# app). Then 0xB0 -> parked (0xB1), BOOT back, and finally restores the released stage-1 (s1_old.bin)
# + app over I2C: proves that OTA over I2C recovers without SWD. Needs a PicoHub at HUB on bus A.
BUS, TYPE_LIST, HUB, CYCLES = "A", "buzzer", 0x0A, 5
RAIL = 0 if BUS == "A" else 1

import time
from noknok import Conductor
from module_flasher import ModuleFlasher

c = Conductor()
bus = c.i2c_b if BUS == "B" else c.i2c
f = ModuleFlasher(bus)
res = []


def step(n, ok, i=""):
    res.append(ok)
    print("%s  %s  %s" % ("PASS" if ok else "FAIL", n, i))


def load(n):
    with open(n, "rb") as fh:
        return fh.read()


def find(uid):
    c.enumerate_all()
    for m in getattr(c, TYPE_LIST, []) or []:
        if getattr(m, "_uid_hex", None) == uid:
            return m
    return None


def cut(ms=800):
    while not c.i2c.try_lock():
        pass
    try:
        c.i2c.writeto(HUB, bytes([0x21, RAIL, ms & 0xFF, ms >> 8, 0x5A]))
    finally:
        c.i2c.unlock()
    time.sleep(ms / 1000 + 2.5)          # rail back + 0.5 s window + app backoff


new, old, app = load("s1_new.bin"), load("s1_old.bin"), load("app.bin")
c.enumerate_all()
mods = [m for m in getattr(c, TYPE_LIST) if getattr(m, "i2c_bus", "A") == BUS]
m = mods[0]
uid = m._uid_hex
print("module", TYPE_LIST, "uid", uid, "fw", m.firmware_version, "addr 0x%02X" % m.address)

b, a = f.flash_stage1(new, runtime_addr=m.address)
step("stage-1 -> test build over I2C", tuple(a)[1:3] == (1, 3), "%r -> %r" % (b, a))
f.flash(app)
time.sleep(2.0)
m = find(uid)
step("app back after OTA (warm path, SDI already off)", m is not None, "fw %s" % (m.firmware_version if m else None))

for i in range(CYCLES):
    cut()
    m = find(uid)
    step("cold boot %d: valid-app path (window, SDI off, flash) -> app enumerates" % (i + 1),
         m is not None, "addr %s" % (hex(m.address) if m else None))

f.enter_bootloader(m.address)
f.wait_for_bootloader()
v = f.get_version()
step("0xB0 -> parked, 0xB1 at 0x7E", v is not None and tuple(v)[1:3] == (1, 3), "%r" % (v,))
f.boot()
time.sleep(2.0)
m = find(uid)
step("BOOT back to the app", m is not None)

b, a = f.flash_stage1(old, runtime_addr=m.address)
step("restore released stage-1 over I2C (recovery without SWD)", tuple(a)[1:3] == (1, 2), "%r -> %r" % (b, a))
f.flash(app)
time.sleep(2.0)
m = find(uid)
step("app restored", m is not None, "fw %s" % (m.firmware_version if m else None))
print("SUMMARY: %d/%d PASS" % (sum(res), len(res)))
c.i2c.deinit()
