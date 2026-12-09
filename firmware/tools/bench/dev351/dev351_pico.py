# SPDX-FileCopyrightText: 2026 noknok (Christopher Houben)
# SPDX-License-Identifier: MIT
# DEV-351 bench step runner (Pico, via pico.py run). One STEP per run; the host script dev351.sh
# sets STEP/ARGS in the first two lines. Needs on CIRCUITPY: s1_130.bin (stage-1 1.3.0) and app_rdptest.bin.
STEP = "report"
ARGS = []
BUS = "B"

import time
from noknok import Conductor
from module_flasher import ModuleFlasher, BL_ADDR

c = Conductor()
bus = c.i2c_b if BUS == "B" else c.i2c
f = ModuleFlasher(bus)


def lock():
    while not bus.try_lock():
        pass


def find(retries=6):
    for _ in range(retries):
        c.enumerate_all()
        mods = [m for m in c.buzzer if getattr(m, "i2c_bus", "A") == BUS]
        if mods:
            return mods[0]
        time.sleep(1)
    return None


def bl_probe():
    """[state, err] at 0x7E, or None."""
    b = bytearray(2)
    lock()
    try:
        bus.readfrom_into(BL_ADDR, b)
        return tuple(b)
    except OSError:
        return None
    finally:
        bus.unlock()


def report(addr):
    lock()
    try:
        bus.writeto(addr, bytes([0xE0]))
    except OSError as e:
        bus.unlock()
        return None
    bus.unlock()
    time.sleep(0.15)
    b = bytearray(28)
    lock()
    try:
        bus.readfrom_into(addr, b)
    except OSError:
        return None
    finally:
        bus.unlock()
    if b[27] != 0xE0:
        return {"raw": bytes(b).hex()}
    le = lambda o, n: int.from_bytes(b[o:o + n], "little")
    return {"OBR": "%08x" % le(0, 4), "RDPRT": (le(0, 4) >> 1) & 1, "RDPR": "%04x" % le(4, 2),
            "USER": "%04x" % le(6, 2), "D0": "%04x" % le(8, 2), "D1": "%04x" % le(10, 2),
            "W0": "%04x" % le(12, 2), "W1": "%04x" % le(14, 2), "crc_s0": "%08x" % le(16, 4),
            "crc_s1": "%08x" % le(20, 4), "STATR": "%02x" % b[24], "stage": b[25], "err": "%02x" % b[26]}


def show(tag, r):
    print("%-10s %s" % (tag, r))


def send(addr, data):
    lock()
    try:
        bus.writeto(addr, bytes(data))
    finally:
        bus.unlock()


m = find()
if STEP == "state":
    print("buzzer:", None if not m else (hex(m.address), m.firmware_version, m._uid_hex))
    print("0x7E:", bl_probe())
    if m:
        show("report", report(m.address))
elif STEP == "report":
    show("report", report(m.address))
elif STEP in ("clear", "set"):
    gap = int(ARGS[0]) if ARGS else 0
    show("before", report(m.address))
    send(m.address, [0xE1 if STEP == "clear" else 0xE2, gap >> 8, gap & 255])
    t0 = time.monotonic()
    if len(ARGS) > 1:                       # power-cut variant: cut the bus rail after ARGS[1] ms
        time.sleep(int(ARGS[1]) / 1000)
        print("CUT now (%.3f s after cmd)" % (time.monotonic() - t0))
        raise SystemExit  # host script does the plug cycle right after
    time.sleep(gap / 1000 + 0.3)
    show("after", report(m.address))
elif STEP == "fixob":                       # 0xE3: known-good option bytes, refused by the app if protected
    show("before", report(m.address))
    send(m.address, [0xE3, 0, 0])
    time.sleep(0.5)
    show("after", report(m.address))
elif STEP == "cycle":                       # real power cut of the module's bus through the PicoHub
    ms = int(ARGS[0]) if ARGS else 1000
    hub = c.picohub
    print("picohub:", hub, "cycle bus_%s %d ms ->" % (BUS.lower(), ms), hub.cycle_rail("bus_" + BUS.lower(), ms))
    time.sleep(ms / 1000 + 3.0)
    m = find()
    print("buzzer:", None if not m else (hex(m.address), m.firmware_version), "0x7E:", bl_probe())
    show("after", report(m.address) if m else "NO MODULE")
elif STEP == "softreset":
    show("before", report(m.address))
    f.enter_bootloader(m.address)
    f.wait_for_bootloader()
    print("in bootloader, 0x7E:", bl_probe())
    f.boot()
    time.sleep(2.5)
    m = find()
    show("after", report(m.address) if m else "NO MODULE")
elif STEP == "stage1":                      # stage-1 1.2.0 -> 1.3.0 over I2C (the field path), then app push
    s1 = open("s1_130.bin", "rb").read()
    app = open("app_rdptest.bin", "rb").read()
    show("before", report(m.address))
    f.enter_bootloader(m.address)
    f.wait_for_bootloader()
    print("0xB1 before:", f.get_version())
    try:
        b, a = f.flash_stage1(s1)
        print("flash_stage1:", tuple(b), "->", tuple(a))
        f.flash(app)
        time.sleep(2.0)
    except Exception as e:
        print("EXC", type(e).__name__, e)
    m = find()
    print("after: module", None if not m else (hex(m.address), m.firmware_version), "0x7E", bl_probe())
    if m:
        show("report", report(m.address))
elif STEP == "stage1only":                  # same, but WITHOUT the app push (reproduction of the field brick)
    s1 = open("s1_130.bin", "rb").read()
    f.enter_bootloader(m.address)
    f.wait_for_bootloader()
    print("0xB1 before:", f.get_version())
    try:
        b, a = f.flash_stage1(s1)
        print("flash_stage1:", tuple(b), "->", tuple(a))
    except Exception as e:
        print("EXC", type(e).__name__, e)
    time.sleep(3)
    print("0x7E after:", bl_probe())
    c.enumerate_all()
    print("modules after:", [(hex(x.address)) for x in c.buzzer])
c.i2c.deinit()
