"""Simulate dpmotion.bin against a model of the live stream and the floating bus (as sim_dpav.py). Needs py65, numpy.
Every picture right and in its vertical blank, every sample right, and all of it at exactly the cycles the plan
says; then slow, broken and stopped streams."""
import os
import random
import sys

import numpy as np
from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dpmotionlib as dm  # noqa: E402

CODE = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "dpmotion.bin"), "rb").read()
CODE_OPS = 0x62                 # the page of the operations
DEV, AY, LINE, FIELD = 0xC080 + 5 * 16, 0xC500, 65, 65 * 262


def run(data, rate, broken_at=None, key_at=None, phase=0, start=0, wild=False):
    mem = ObservableMemory()
    mpu = MPU(memory=mem, pc=0x6000)
    st = {"pos": 0, "early": 0, "page": 1, "stray": 0}
    shown, heard, port, reg = [], [], [0], [0]

    def arrived():
        return min(int(max(0, mpu.processorCycles - start) * rate), len(data) if broken_at is None else broken_at)

    def state(_):
        if mpu.processorCycles < start:
            return 3                                        # a clip, until the stream begins
        return 4 if arrived() == broken_at else 8 if arrived() == len(data) else 7

    def pages(_):
        n = arrived()
        return min(255, ((n + 255 & ~255 if n == len(data) else n) - st["pos"]) >> 8)

    def byte(_):
        st["pos"] += 1
        st["early"] += st["pos"] > arrived()
        return data[st["pos"] - 1] if st["pos"] <= len(data) else 0

    def flip(a, _):
        st["page"] = a - 0xC053
        b = 0x2000 * st["page"]
        shown.append((mpu.processorCycles + phase, np.array(mem[b:b + 8192], np.uint8)))

    def via(a, v):
        if a & 1:
            port[0] = v
        elif v == 7:
            reg[0] = port[0]
        elif v == 6 and reg[0] in (8, 9):
            heard.append((mpu.processorCycles, reg[0], port[0]))
        elif v == 6 and (reg[0], port[0]) != (7, 0x3F):
            st["stray"] += 1

    def floating(_):
        line, x = divmod((mpu.processorCycles + phase) % FIELD, LINE)
        return mem[0x2000 * st["page"] + 0x78] if x < 8 and (line < 64 or line >= 192) else 0

    mem.subscribe_to_read([DEV + 7], pages)
    mem.subscribe_to_read([DEV + 0xA], state)
    mem.subscribe_to_read([DEV + 0xE], byte)
    mem.subscribe_to_read([0xC057], floating)
    mem.subscribe_to_read([0xC000], lambda _: 0x80 if key_at and mpu.processorCycles > key_at else 0)
    mem.subscribe_to_write([0xC054, 0xC055], flip)
    mem.subscribe_to_write([AY, AY + 1], via)
    mem[0x50:0x80] = zp = list(range(48))
    mem[0x6000:0x6000 + len(CODE)] = list(CODE)
    mem[0x300] = 0xEA
    odd = []
    if wild:                                                # every write but those allowed
        own = set(range(0x1FF3, 0x6000)) | set(range(0x6400, 0x6800)) | set(range(0x50, 0x70)) | set(range(0x100, 0x200))
        own |= {0xC010, 0xC050, 0xC051, 0xC052, 0xC054, 0xC055, 0xC057, *range(0xC500, 0xC504), *range(0xC580, 0xC584)}
        jumps = {0x6000 + i + 1 for i in range(len(CODE) - 2) if CODE[i] == 0x4C and CODE[i + 2] == CODE_OPS}
        mem.subscribe_to_write([x for x in range(0x10000) if x not in own and x not in jumps], lambda a, v: odd.append(a))
    mpu.stPush(2)
    mpu.stPush(0xFF)
    while mpu.pc != 0x300:
        mpu.step()
        if mpu.processorCycles > 80e6:
            sys.exit("it never ended (pc %04X)" % mpu.pc)
    return {"n": mem[0x6400] | mem[0x6401] << 8, "how": mem[0x6402], "waits": mem[0x6403] | mem[0x6404] << 8,
            "left": pages(0), "lost": mem[0x6405], "done": mem[0x6407] == 0xA5, "shown": shown[1:-1], "early": st["early"], "stray": st["stray"] or mem[0x50:0x80] != zp,
            "heard": heard, "wild": odd}


def check(name, r, line, plan, how, strict=True):
    seen = [p for _, p in r["shown"]]
    right = all(np.array_equal(np.where(dm.SEEN, a, 0), b[2]) and (a[~dm.SEEN] == dm.MARK).all() for a, b in zip(seen, plan))
    lines = [t % FIELD // LINE for t, _ in r["shown"]]
    first, second = r["heard"][::2], r["heard"][1::2]
    sound = all(p[1] == 8 + k % 2 and q[1] == 9 - k % 2 and q[0] - p[0] == dm.GAP and p[2] == line.out[at] and q[2] == line.out[at + 1]
                for k, (p, q, (_, at)) in enumerate(zip(first, second, line.samples)))
    off = {p[0] - t for p, (t, _) in zip(first, line.samples)}          # the same for all: everything on its cycle
    ok = bool(right and sound and r["n"] == len(seen) and r["how"] == how and r["done"] and not r["early"] and not r["lost"]
              and not r["stray"] and all(192 <= x < 260 for x in lines) and (not strict or (len(off) <= 1 and not r["waits"]))
              and (how or (not r["left"] and len(seen) == len(plan) and len(first) == len(line.samples))))
    print("%-42s %3d pictures, %5d samples, ended %d, %d waits, lines %s: %s" % (name, len(seen), len(first), r["how"], r["waits"],
          (min(lines), max(lines)) if lines else "-", "ok" if ok else "WRONG"))
    if not ok:
        print("   right", right, "sound", sound, "off", sorted(off)[:9], "early", r["early"], "lost", r["lost"], "stray", r["stray"], "n", r["n"], "of", len(plan))
    return ok


def main():
    rnd, np_rnd = random.Random(1), np.random.default_rng(1)
    pics, cur = [], np.zeros(8192, np.uint8)
    for i in range(110):                                    # from a few bytes to the whole screen changing
        cur = cur.copy()
        m = rnd.choice((0, 3, 40, 300, 500, 700, 850, 1000, 1400, 2700, 8192)) if i > 4 else 100
        if m == 8192:
            cur = np_rnd.integers(0, 256, 8192, np.uint8)
        elif rnd.random() < 0.3:
            cur[np_rnd.integers(0, 8192, m // 3)] ^= 0x15   # scattered
        else:
            s = rnd.randrange(8192 - m)
            cur[s:s + m] = np_rnd.integers(0, 256, m, np.uint8)
        pics.append(dm.clean(cur))

    def lay(period, sound=True):
        line, plan = dm.plan(lambda f: pics[min(f, len(pics) - 1)], len(pics), period, sound)
        for _, at in line.samples:
            line.out[at], line.out[at + 1] = rnd.randrange(16), rnd.randrange(16)
        return line, plan

    ok = True
    for period in (164, 208, 248):
        a, plan = lay(period)
        t = np.array([x[0] for x in a.samples])
        j = t - np.arange(len(t)) * period
        print("period %d: %.1f pictures a second, samples %d to %d cycles from even" % (period, len(plan) / plan[-1][0] * dm.FPS, j.min() - 50, j.max() - 50))
        ok &= all([check("period %d, %d cycles into a field" % (period, x), run(a.out, 1.3, phase=x), a, plan, 0) for x in (0, 7000, 14000)])
    still = [pics[0]] * 20 + [pics[60]] * 300               # a long still scene, at the fastest rate offered
    a, plan = dm.plan(lambda f: still[min(f, 319)], 319, 150)
    ok &= check("a still scene, period 150", run(a.out, 1.3), a, plan, 0)
    a, plan = lay(208, False)
    ok &= check("silent", run(a.out, 1.3), a, plan, 0)
    a, plan = lay(208)
    ok &= check("slow (20 KB/s): waits, all right", run(a.out, 0.02), a, plan, 0, False)
    ok &= check("broken off", run(a.out, 0.1, broken_at=len(a.out) * 3 // 4), a, plan, 1, False)
    ok &= check("a key", run(a.out, 1.3, key_at=900000), a, plan, 2, False)
    ok &= check("broken off before it has begun to play", run(a.out, 0.1, broken_at=30000, start=700000), a, [], 1, False)
    ok &= check("begins late; the card held a clip", run(a.out, 1.3, start=700000), a, plan, 0)
    ok &= check("what another player's stream left", run(bytes(range(256)) * 3, 1.3), a, [], 3, False)
    one = dm.clean(bytes([0x55]) * 8192)
    a, plan = dm.plan(lambda f: one, 1)
    ok &= check("one picture", run(a.out, 1.3), a, plan, 0)
    a, plan = lay(208)
    ok &= check("a key while it takes what is left", run(a.out + bytes(3000000), 1.3, key_at=9_000_000), a, plan, 2, False)
    bad = 0                                                 # anything at all after the first bytes: it stops, and
    for i in range(40):                                     # writes only to the hi-res pages and what is its own
        junk = bytearray(rnd.randrange(256) for _ in range(60000))
        if i % 2:                                           # (operations that exist, so that it gets further)
            junk[::2] = bytes(rnd.choice([5 * k + 1 for k in range(dm.RUN)] + [dm.PUT + 8 * k for k in range(dm.PUTS)] + [dm.WAIT, dm.PAGE, dm.SHOW, *dm.SOUND]) for _ in range(30000))
        r = run(dm.MAGIC + junk, 1.3, wild=True)
        bad += not r["done"] or bool(r["wild"])
        if r["wild"]:
            print("   wrote to", [hex(x) for x in r["wild"][:9]])
    print("40 streams of nonsense: %s" % ("it stops, no stray writes: ok" if not bad else "WRONG (%d)" % bad))
    ok &= not bad
    sys.exit(not ok)


if __name__ == "__main__":
    main()
