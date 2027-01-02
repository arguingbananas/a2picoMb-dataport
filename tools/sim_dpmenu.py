"""Simulate starting programs from the card: a claim through $Cn3F and a CALL 51200, with the firmware's own data port
code (dataport/dataport.c, compiled for this computer) as the card. The loader, the menu and the loading of each
program are real; the programs themselves are checked byte for byte when they start, not run (they have simulators of
their own), except that dpplay2 and dpplayd leave the results asked for.
Needs py65, cc65 and a C compiler: python3 tools/sim_dpmenu.py"""
import ctypes
import os
import subprocess
import sys
import tempfile

from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import make_programs  # noqa: E402

SHIM = """
#include "dataport.h"
uint32_t dp_test_bus;
int id(unsigned o) { dp_test_bus = 0x1FF; dp_id_access(o, true); return dp_test_bus; }
int win(unsigned a) { dp_test_bus = 0x1FF; dp_window_read(a); return dp_test_bus; }
int rd(unsigned r) { dp_test_bus = 0x1FF; dp_devsel_read(r); return dp_test_bus; }
void wr(unsigned r, unsigned v) { dp_devsel_write(r, v); dp_window_sync(); }
void release(void) { dp_active = dp_programs_shown = false; }
int active(void) { return dp_active; }
void clip(unsigned frames) { dp_up_state = frames ? DP_UP_OK : DP_UP_NONE; dp_nframes = frames; dp_cur = dp_programs_shown ? dp_cur : dp_ring[0]; }
"""


def library(wifi):
    with tempfile.TemporaryDirectory() as d:
        c, so = os.path.join(d, "shim.c"), os.path.join(d, "shim.so")
        open(c, "w").write(SHIM)
        src = [c] + [ROOT + "/dataport/" + f for f in ("dataport.c", "clipdec.c") + (("dp_cmd.c",) if wifi else ())]
        subprocess.run(["cc", "-shared", "-fPIC", "-O1", "-w", "-o", so] + src + ["-DA2PICOMB_WIFI=1"] * wifi
                       + ["-I" + ROOT + "/tests/host/dp_stubs", "-I" + ROOT + "/dataport"], check=True)
        return ctypes.CDLL(so)


LIBS = {w: library(w) for w in (False, True)}
NAMES = [p[0] for p in make_programs.PROGRAMS]
ASSEMBLED = {}


def program(name, slot):
    if (name, slot) not in ASSEMBLED:
        ASSEMBLED[name, slot] = make_programs.assemble(name, dict((p[0], p[1]) for p in make_programs.PROGRAMS)[name], slot)
    return ASSEMBLED[name, slot]


def run(keys, slot=5, wifi=True, clip=0, results=(), arrives=None, other=None, flags=0):
    """Start it, type 'keys'. results: {program: its RES+6}. arrives: frames of a clip that comes in while the first
    menu waits. other: a slot with another card whose ROM wants $C800. Returns the programs that ran, the screens, memory."""
    lib = LIBS[wifi]
    lib.release()
    lib.clip(clip)
    mem = ObservableMemory()
    mpu = MPU(memory=mem)
    results, ran, shots, strays, rows, keys, theirs = dict(results), [], [], [], [], list(keys), set()
    hooks = []
    state = {"looks": 0, "strobe": True}
    for a in range(0x6000, 0x9600):
        mem[a] = (a * 31 + (a >> 8)) & 0xFF

    def slots(a):
        s, off = (a >> 8) & 7, a & 0xFF
        if s == slot and 0x10 <= off < 0x40:
            return lib.id(off)
        if s == slot:
            strays.append(a)                        # the Mockingboard
        if s == other:
            theirs.add(s)
        return (a * 7) & 0xFF

    def window(a):
        if a == 0xCFFF:
            lib.release()
            theirs.clear()
            return 0xA0
        v = lib.win(a & 0xFFF)
        assert not (theirs and v < 0x100), "two cards answer $%04X" % a
        assert v < 0x100, "nobody answers $%04X" % a
        return v

    def devsel(a):
        if (a >> 4) - 0xC08 != slot:
            strays.append(a)
            return 0
        return lib.rd(a & 15) & 0xFF

    def keyboard(a):
        state["looks"] += 1
        if state["looks"] == 5 and arrives is not None and not shots:
            lib.clip(arrives)
            return 0
        if state["looks"] < 12:
            return 0
        state["looks"] = 0
        shots.append("\n".join("".join(r) for r in rows).rstrip("\n"))
        assert keys, "it waits for another key:\n" + shots[-1]
        return ord(keys.pop(0)) | 0x80

    mem.subscribe_to_read(range(0xC100, 0xC800), slots)
    mem.subscribe_to_read(range(0xC800, 0xD000), window)
    mem.subscribe_to_read(range(0xC080, 0xC100), devsel)
    mem.subscribe_to_write(range(0xC080, 0xC100), lambda a, v: lib.wr(a & 15, v) if (a >> 4) - 0xC08 == slot else strays.append(a))
    mem.subscribe_to_read([0xC000], keyboard)
    for a in (0xCFFF, 0xC03F + slot * 256):         # X=PEEK(53247): X=PEEK(50495)
        _ = mem[a]
    mem.subscribe_to_write([x for x in range(0x10000) if not (6 <= x < 10 or x == 0x32 or 0x100 <= x < 0x200 or 0x300 <= x < 0x3D0 or 0x800 <= x < 0xA00
                                                            or 0x6000 <= x < 0x9000 or 0xC080 <= x < 0xC100 or x == 0xC010)],
                           lambda a, v: strays.append(a))
    mpu.pc = 0xC800
    mpu.p |= flags
    mpu.stPush(0x02)
    mpu.stPush(0xFF)
    sp = mpu.sp
    for _ in range(3000000):
        pc = mpu.pc
        if mpu.sp == (sp + 2) & 0xFF:                   # back to whoever called
            break
        if pc == 0x6000 and mpu.sp == sp - 2:           # a program starts (the finder is jumped to)
            for name in NAMES:
                code = program(name, slot)
                if bytes(mem[0x6000:0x6000 + len(code)]) == code:
                    break
            else:
                raise AssertionError("what was loaded is no program")
            assert not lib.active(), "$C800 is still claimed when %s starts" % name
            ran.append(name)
            if name == "dpa2kit":                       # it never returns: run it up to a2kit's own loop
                while mpu.pc != 0x0980:
                    if mpu.pc in (0xFE89, 0xFE93):
                        hooks.append(mpu.pc)
                        mpu.inst_0x60()
                    else:
                        assert 0x6000 <= mpu.pc < 0x6400, "it went to $%04X" % mpu.pc
                        mpu.step()
                assert sorted(hooks) == [0xFE89, 0xFE93] and mpu.sp == 0xFF and mpu.p & mpu.INTERRUPT and not keys and not strays
                return ran, shots, mem
            if name != "dpmenu":
                shots.append({a: mem[a] for a in (0x6440, 0x6441, 0x6442)})
                if name == "dpplayd":
                    frames = mem[0x6440] | mem[0x6441] << 8
                    assert not any(mem[0x6800:0x6800 + frames]), "its track isn't silence"
                for a in range(0x6000, 0x7000):         # it may use all this
                    mem[a] = 0xFF
                mem[0x6406] = results.get(name, 0)
                for z in range(6, 10):
                    mem[z] = 0xA5
                mpu.a = mpu.x = mpu.y = 0xC3
                mpu.inst_0x60()
                continue
        if pc == 0xFB2F:
            pass
        elif pc == 0xFC58:
            rows[:] = [[]]
        elif pc == 0xFDF0:
            assert mpu.a & 0x80 and mem[0x32] == 0xFF
            c = chr(mpu.a & 0x7F)
            assert c == "\r" or " " <= c <= "_", "%r isn't on an Apple II+'s screen" % c
            rows.append([]) if c == "\r" else rows[-1].append(c)
            assert len(rows) < 24 and len(rows[-1]) < 40
        else:
            mpu.step()
            continue
        mpu.inst_0x60()
    else:
        raise AssertionError("it doesn't end")
    assert not mpu.p & 1, "carry set on return"
    assert not strays, ["$%04X" % s for s in strays[:8]]
    assert not keys, "it ended before %r" % keys
    assert not lib.active() and not theirs, "$C800 is still claimed"
    assert rows == [[]], "the screen isn't clear at the end"
    return ran, shots, mem


def check(name, ok, got=""):
    print("  %-66s %s" % (name, "ok" if ok else "FAILED\n%s" % (got,)))
    if not ok:
        sys.exit(1)


M, CLIP, NOCLIP = "dpmenu", "1 PLAY THE CLIP ON THE CARD", "(NO CLIP ON THE CARD)"
for s in range(1, 8):
    ran, shots, _ = run("1235", slot=s, clip=319)
    check("a card in slot %d: every program, for that slot" % s, ran == [M, "dpplay2", M, "dpsetup", M, "dpinfo", M], ran)
check("the menu", shots[0] == "A2PICOMB-DATAPORT\n\n1 PLAY THE CLIP ON THE CARD\n2 WI-FI SETUP\n3 ABOUT THIS CARD\n4 START A2KIT\n5 QUIT", shots[0])
check("how many pictures the clip has", shots[1] == {0x6440: 319 & 255, 0x6441: 1, 0x6442: 0}, shots[1])
ran, shots, _ = run("1x235", wifi=False, clip=0)
check("no clip and no Wi-Fi: neither is offered, nor done", ran == [M, "dpinfo", M] and NOCLIP in shots[0] and "WI-FI" not in shots[0], (ran, shots))
for frames, want in ((319, 319), (256, 256), (1, 1), (10239, 10239), (10240, 10240), (10241, 10240), (65535, 10240)):
    ran, shots, _ = run("15", clip=frames, results={"dpplay2": 3})
    got = shots[2][0x6440] | shots[2][0x6441] << 8
    check("a clip for the Apple II to decode, %d pictures" % frames, ran == [M, "dpplay2", M, "dpplayd", M] and got == want, (ran, got))
check("... with nothing to say after it", "DAMAGED" not in shots[-1], shots[-1])
ran, shots, _ = run("135", clip=9, results={"dpplay2": 3, "dpplayd": 2})
check("a damaged one: says so, until the next program", "DAMAGED" in shots[3] and "DAMAGED" not in shots[-1], shots)
ran, shots, _ = run("5", clip=0, arrives=50)
check("a clip that comes in while the menu waits", CLIP in shots[0], shots[0])
ran, shots, _ = run("5", clip=50, arrives=0)
check("... and one that goes", NOCLIP in shots[0], shots[0])
for s in (1, 7):
    ran, _, _ = run("35", slot=4, other=s)
    check("another card in slot %d that uses $C800 as well" % s, ran == [M, "dpinfo", M])
boot = open(os.path.join(HERE, "a2kit-boot.img"), "rb").read()
for w in (False, True):
    ran, _, mem = run("4", wifi=w)
    check("START A2KIT: a2kit's receiver and its loop, as from its boot disk", ran == [M, "dpa2kit"]
          and bytes(mem[0x800:0x97C]) == boot[4:0x180] and bytes(mem[0x980:0xA00]) == boot[0x180:], ran)
ran, _, _ = run("1235", clip=319, flags=MPU.DECIMAL | MPU.CARRY)
check("started from the Monitor, with every flag set that $48 may hold", ran == [M, "dpplay2", M, "dpsetup", M, "dpinfo", M], ran)
print("dpmenu: all checks passed (%d bytes on the card, %d more with Wi-Fi)" % tuple(len(x) for x in make_programs.image()))
