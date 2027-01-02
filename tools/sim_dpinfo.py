"""Simulate dpinfo.bin against cards of every kind: what it finds, what it shows, and what it touches.
Needs py65: python3 tools/sim_dpinfo.py"""
import os
import sys

from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dpinfo  # noqa: E402

CODE = open(os.path.join(HERE, "dpinfo.bin"), "rb").read()


def card(features=0, text=b"2026-12-11-dp5", update=0, kb=320, version=1):
    return (b"A2D3" + bytes([version, features, kb & 255, kb >> 8, update & 255, update >> 8]) + bytes(6)
            + text.ljust(32, b"\0"))


def run(cards, wait=0):
    """Run it with cards = {slot: its 48 bytes at $Cn10}; returns slot, list, screen text, whether $C800 is free."""
    mem = ObservableMemory()
    mem[0x6000:0x6000 + len(CODE)] = list(CODE)
    mem[0x6003] = wait
    for a in (0xFB2F, 0xFC58, 0xFDF0):
        mem[a] = 0x60
    claimed, strays, screen, keys = [], [], [], [0, 0, 0xC1]

    def slots(a):
        s, off = (a >> 8) & 7, a & 0xFF
        claimed.append(s)
        return cards[s][off - 0x10] if s in cards and 0x10 <= off < 0x40 else (a * 7) & 0xFF

    mem.subscribe_to_read(range(0xC100, 0xC800), slots)
    mem.subscribe_to_read([0xCFFF], lambda a: claimed.clear() or 0)
    mem.subscribe_to_read([0xC000], lambda a: keys.pop(0) if wait else strays.append(a) or 0)
    mem.subscribe_to_read([x for x in range(0xC011, 0xC100)], lambda a: strays.append(a) or 0)
    mem.subscribe_to_write([x for x in range(0x10000) if not (6 <= x < 10 or 0x100 <= x < 0x200 or 0x6400 <= x < 0x6440)],
                           lambda a, v: strays.append(a))
    mpu = MPU(memory=mem, pc=0x6000)
    mpu.stPush(0x02)
    mpu.stPush(0xFF)
    for _ in range(200000):
        if mpu.pc == 0x0300:
            break
        if mpu.pc == 0xFC58:
            screen.append("\f")
        if mpu.pc == 0xFDF0:
            assert mpu.a & 0x80, "a character without its high bit"
            screen.append(chr(mpu.a & 0x7F))
        mpu.step()
    else:
        raise AssertionError("it doesn't end")
    assert not mpu.p & 1, "carry set on return"
    assert not strays, ["$%04X" % s for s in strays[:8]]
    assert mem[0x6401] == 0xA5
    return mem[0x6400], bytes(mem[0x6410:0x6440]), "".join(screen).replace("\r", "\n"), not claimed


def check(name, ok, got=""):
    print("  %-62s %s" % (name, "ok" if ok else "FAILED %r" % (got,)))
    if not ok:
        sys.exit(1)


for s in range(1, 8):
    slot, got, text, free = run({s: card()})
    check("a card in slot %d" % s, slot == s and got == card() and free and "SLOT          %d\n" % s in text, (slot, text))
check("its screen", "FIRMWARE      2026-12-11-DP5\nCLIP STORE KB 320\nWI-FI         NO\nWI-FI SETUP   NO\nKEYS TO WI-FI NO\nWI-FI UPDATES NO\nCRASH REPORT  NO" in text, text)
check("... with no lower case", text == text.upper(), text)
for features, want in ((1, "YES NO NO NO NO"), (3, "YES NO NO YES NO"), (13, "YES YES NO NO YES"), (25, "YES YES YES NO NO"), (0xE0, "NO NO NO NO NO")):
    text = run({5: card(features)})[2]
    lines = [line.split()[-1] for line in text.split("\n")[-5:]]
    check("features %02X: %s" % (features, want), " ".join(lines) == want, text)
for kb in (0, 7, 320, 65535):
    check("a store of %d KB" % kb, "KB %d\n" % kb in run({5: card(kb=kb)})[2])
long = b"x" * 31
check("a version of 31 characters", "      " + "X" * 31 + "\n" in run({5: card(text=long)})[2])
check("... and one with no 0 at its end", "      " + "X" * 32 + "\n" in run({5: card(text=long + b"x")})[2])
old = b"A2D3" + bytes(44)
slot, got, text, free = run({4: old})
check("firmware from before the list", slot == 4 and free and text.endswith("DP4 OR OLDER"), text)
slot, got, text, free = run({})
check("no card", slot == 0 and free and text.endswith("NO DATA PORT CARD FOUND"), text)
check("another card with part of the ID", run({6: b"A2D2" + bytes(44), 3: card()})[0] == 3)
check("the highest slot of two", run({2: card(), 7: old})[0] == 7)
text = run({5: card()}, wait=1)[2]
check("waits for a key, then clears the screen", text.endswith("PRESS A KEY\f"), text)
lines = dpinfo.describe(5, card(3, update=260))
check("dpinfo.py's lines", lines[1] == "firmware 2026-12-11-dp5" and lines[2] == "clips up to 320 KB" and lines[-1] == "update version 260", lines)
check("... for an old firmware", "dp4 or older" in dpinfo.describe(5, old)[1])
print("dpinfo: all checks passed")
