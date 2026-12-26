"""Simulate dpav.bin against a model of the live stream ($C0n7, $C0nA, $C0nE) and of the Mockingboard. Needs py65.

  python3 tools/sim_dpav.py      every picture right and shown in the middle of the vertical blank, every
                                 sample on its channel, and exactly as many cycles after the one before as it
                                 should be; then slow, late, short, broken and stopped streams, as sim_dplive.py
The floating bus is modelled as in sim_dpplay2.py.
"""
import os
import random
import sys

from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dpavlib as av  # noqa: E402

CODE = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "dpav.bin"), "rb").read()
SLOT = 5
DEV, AY = 0xC080 + SLOT * 16, 0xC000 + SLOT * 256
LINE, FIELD = 65, 65 * 262
PERIOD = 164
FIRST = 4 * ((av.BYTES + 255) // 256)


def run(data, rate, start=0, before=3, broken_at=None, key_at=None, phase=0):
    """Play 'data' arriving at 'rate' bytes a cycle from cycle 'start' on. Returns what was seen and heard."""
    mem = ObservableMemory()
    mpu = MPU(memory=mem, pc=0x6000)
    st = {"pos": 0, "shown": [], "early": 0, "text": False, "stray": 0, "page": 1}
    port, reg, heard = [0, 0], [0, 0], ([], [])

    def arrived():
        n = int(max(0, mpu.processorCycles - start) * rate)
        return min(n if broken_at is None else min(n, broken_at), len(data))

    def state(_):
        if mpu.processorCycles < start:
            return before                               # what the card held: 3 a clip, 8 an ended stream
        if broken_at is not None and arrived() >= broken_at:
            return 4
        return 8 if arrived() == len(data) else 7

    def pages(_):
        if mpu.processorCycles < start:
            return 255 if before == 3 else 0
        n = arrived()
        if n == len(data):
            n = (n + 255) & ~255                        # the card fills up the last page
        return min(255, (n - st["pos"]) >> 8)

    def byte(_):
        p = st["pos"]
        st["pos"] += 1
        st["early"] += p >= arrived()
        return data[p] if p < len(data) else 0

    def via(a, v):
        chip, r = a >> 7 & 1, a & 0x7F
        if r == 1:
            port[chip] = v
        elif r == 0 and v == 7:
            reg[chip] = port[chip]
        elif r == 0 and v == 6:
            if chip == 0 and reg[0] in (8, 9):
                heard[reg[0] - 8].append((mpu.processorCycles, port[0]))
            elif (chip, reg[chip], port[chip]) != (0, 7, 0x3F):
                st["stray"] += 1

    def flip(a):
        st["page"] = 2 if a == 0xC055 else 1
        page = 0x2000 * st["page"]
        st["shown"].append((mpu.processorCycles, bytes(mem[page + i] if i % 128 < 120 else 0 for i in range(8192))))

    def floating(_):
        line, x = divmod((mpu.processorCycles + phase) % FIELD, LINE)
        return mem[0x2000 * st["page"] + 0x78] if x < 8 and (line < 64 or line >= 192) else 0

    mem.subscribe_to_read([DEV + 7], pages)
    mem.subscribe_to_read([DEV + 0xA], state)
    mem.subscribe_to_read([DEV + 0xE], byte)
    mem.subscribe_to_read([0xC057], floating)
    mem.subscribe_to_read([0xC000], lambda _: 0x80 if key_at is not None and mpu.processorCycles > key_at else 0)
    mem.subscribe_to_write([0xC054, 0xC055], lambda a, _: flip(a))
    mem.subscribe_to_write([0xC051], lambda a, _: st.__setitem__("text", True))
    mem.subscribe_to_write([AY, AY + 1, AY + 128, AY + 129], via)
    mem[0x6000:0x6000 + len(CODE)] = list(CODE)
    mem[0x0300] = 0xEA
    mpu.stPush(0x02)
    mpu.stPush(0xFF)
    while mpu.pc != 0x0300:
        mpu.step()
        if mpu.processorCycles > 60e6:
            raise SystemExit("it never ended")
    shown = st["shown"][1:-1]                           # not the set-up and the end's page 1
    return {"frames": mem[0x6400] | mem[0x6401] << 8, "how": mem[0x6402], "waits": mem[0x6403] | mem[0x6404] << 8,
            "done": mem[0x6407] == 0xA5, "carry": mpu.p & 1, "shown": [f for _, f in shown], "stray": st["stray"],
            "times": [t for t, _ in shown], "early": st["early"], "text": st["text"], "heard": heard, "pos": st["pos"],
            "lost": mem[0x6405], "lines": [(t + phase) % FIELD // LINE for t, _ in shown]}


def check(name, r, pics, sound, how, waits=0):
    both = sorted((t, v, c) for c in (0, 1) for t, v in r["heard"][c])      # first, second, first ... of the samples
    left, right = [x[:2] for x in both[::2]], [x[:2] for x in both[1::2]]
    turns = [x[2] for x in both] == [0, 1, 1, 0] * (len(both) // 4) + [0, 1] * (len(both) % 4 // 2)
    n = len(pics) * av.PASSES
    gaps = [b[0] - a[0] for a, b in zip(left, left[1:])]
    def due(i):                                         # cycles from the sample before
        k = i % av.PASSES
        if k == 0:
            return PERIOD + 5                           # after SHOW
        if k == av.PASSES - 1:
            return PERIOD + 3                           # after the last ROW
        if k % 26 == 0:
            return PERIOD - 4                           # after the ROW of a page's second half
        return PERIOD + {12: -1, 0: -6}.get(k % 13, 0)  # COPY to ROW, a cycle early; and after ROW
    odd = [(i + 1, g) for i, g in enumerate(gaps) if g != due(i + 1)]    # only a wait may be longer
    ok = (r["shown"] == pics and r["frames"] == len(pics) and r["how"] == how and r["done"] and not r["carry"]
          and not r["early"] and r["text"] and not r["stray"] and r["waits"] == len(odd) + (how != 2) and len(odd) >= waits
          and all(i % av.PASSES == 0 and g > PERIOD for i, g in odd)
          and [v for _, v in left] == list(sound[0:2 * n:2]) and [v for _, v in right] == list(sound[1:2 * n:2])
          and turns and all(b[0] - a[0] == 36 for a, b in zip(left, right)) and all(215 < x < 235 for x in r["lines"]) and not r["lost"] and r["pos"] == len(pics) * av.BYTES)
    print("%-48s %2d pictures, %5d samples, ended %d, %d waits: %s" % (
        name, r["frames"], len(left), r["how"], r["waits"], "ok" if ok else "WRONG"))
    if not ok:
        print("   odd gaps", sorted({(i % av.PASSES, g) for i, g in odd})[:12], "early", r["early"], "stray", r["stray"], "read", r["pos"], "lines", r["lines"], "lost", r["lost"])
    return ok


def main():
    rnd = random.Random(6502)
    n = 6
    pages = [bytes(rnd.randrange(256) if i % 128 < 120 else 0 for i in range(8192)) for _ in range(n)]
    sound = bytes(rnd.randrange(16) for _ in range(n * av.PASSES * 2))
    data = b"".join(av.lay_out(p, sound[2 * av.PASSES * i:][:2 * av.PASSES], i) for i, p in enumerate(pages)) + av.END
    one, ok = av.BYTES, True
    pages = [p.replace(bytes([av.MARK]), bytes([av.MARK ^ 0x40])) for p in pages]      # as lay_out sends them
    r = run(data, 1.3)
    ok &= check("fast", r, pages, sound, 0)
    per = {b - a for a, b in zip(r["times"], r["times"][2:])}    # (two: the pages change at slightly different places)
    print("  %s cycles for two pictures: %.2f a second; %.0f samples a second" % (per, av.FPS, av.RATE))
    ok &= per == {2 * av.FIELDS * FIELD}
    ok &= all(check("begun %d cycles into a field" % x, run(data, 1.3, phase=x), pages, sound, 0) for x in (3000, 9000, 14000))
    ok &= check("slow (15 KB/s): waits between pictures only", run(data, 0.015), pages, sound, 0, 1)
    ok &= check("begins later; the card holds a clip", run(data, 1.3, start=300000), pages, sound, 0)
    ok &= check("begins later; the card holds an ended stream", run(data, 1.3, start=300000, before=8), pages, sound, 0)
    ok &= check("shorter than what it waits for", run(data[:2 * one] + av.END, 1.3), pages[:2], sound, 0)
    ok &= check("ends inside a picture", run(data[:3 * one + 700], 1.3), pages[:3], sound, 0)
    ok &= check("broken off", run(data, 1.3, start=500000, broken_at=4 * one + 5000), pages[:4], sound, 1)
    ok &= check("a key while it plays", run(data, 1.3, key_at=850000), pages[:4], sound, 2)
    ok &= check("a key before it begins", run(data, 1.3, start=10**9, key_at=200000), [], b"", 2)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
