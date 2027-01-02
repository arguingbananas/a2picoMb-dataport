"""Simulate dplive.bin against a model of the live stream ($C0n7, $C0nA, $C0nE). Needs py65.

  python3 tools/sim_dplive.py      a stream that comes in fast, one that comes in slowly and in odd
                                   pieces, one that ends inside a picture, one broken off, a key, and
                                   a card that still holds a clip (or an ended stream) before it begins;
                                   then with keys and joystick going to the computer (FLAGS)
"""
import os
import random
import sys

from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory

CODE = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "dplive.bin"), "rb").read()
SLOT = 5
DEV = 0xC080 + SLOT * 16


def run(data, rate, start=0, before=3, broken_at=None, key_at=None, piece=1, flags=0, keys=(), stick=(0, 0, 0)):
    """Play 'data' arriving at 'rate' bytes a cycle from cycle 'start' on. Returns what was seen."""
    mem = ObservableMemory()
    mpu = MPU(memory=mem, pc=0x6000)
    st = {"pos": 0, "shown": [], "early": 0, "text": False, "keys": list(keys), "out": [], "joy": [], "given": [0, 0], "trig": -10**9}

    def arrived():
        n = int(max(0, mpu.processorCycles - start) * rate)
        if broken_at is not None:
            n = min(n, broken_at)
        return min(n // piece * piece if n < len(data) else n, len(data))

    def state(_):
        if mpu.processorCycles < start:
            return before                               # what the card held: 3 a clip, 8 an ended stream
        if broken_at is not None and arrived() >= broken_at:
            return 4
        return 8 if arrived() == len(data) else 7

    def pages(_):
        if mpu.processorCycles < start:
            return 255 if before == 3 else 0
        if broken_at is not None and arrived() >= broken_at:
            return min(255, (broken_at - st["pos"]) >> 8)   # what came in before can still be read
        n = arrived()
        if n == len(data):
            n = (n + 255) & ~255                        # the card fills up the last page
        return min(255, (n - st["pos"]) >> 8)

    def byte(_):
        p = st["pos"]
        st["pos"] += 1
        if p >= (arrived() + 255 & ~255 if arrived() == len(data) else arrived()):
            st["early"] += 1                            # read before it had come in
        return data[p] if p < len(data) else 0

    def flip(a):
        page = 0x4000 if a == 0xC055 else 0x2000
        st["shown"].append((mpu.processorCycles, bytes(mem[page + i] for i in range(8192))))

    mem.subscribe_to_read([DEV + 7], pages)
    mem.subscribe_to_read([DEV + 0xA], state)
    mem.subscribe_to_read([DEV + 0xE], byte)
    def kbd(_):
        if key_at is not None and mpu.processorCycles > key_at:
            return 0x80
        return 0x80 | st["keys"][0][1] if st["keys"] and mpu.processorCycles > st["keys"][0][0] else 0

    def taken(*_):
        if st["keys"] and mpu.processorCycles > st["keys"][0][0]:
            st["keys"].pop(0)

    def trigger(_):
        st["trig"] = mpu.processorCycles

    def out(a, v):
        if a == DEV + 4:
            st["out"].append((mpu.processorCycles, v))
        elif a == DEV + 7:
            st["joy"].append((st["given"][0], st["given"][1], v))
        else:
            st["given"][a - DEV - 5] = v

    mem.subscribe_to_read([0xC000], kbd)
    mem.subscribe_to_write([0xC010], taken)
    mem.subscribe_to_read([0xC070], trigger)
    mem.subscribe_to_read([0xC061, 0xC062, 0xC063], lambda a: 0x80 | 0x25 if stick[2] >> (a - 0xC061) & 1 else 0x25)
    # a joystick's circuit: 0-255 takes up to 2,816 cycles
    mem.subscribe_to_read([0xC064, 0xC065], lambda a: 0x80 if mpu.processorCycles - st["trig"] < stick[a - 0xC064] * 11 else 0)
    mem.subscribe_to_write(range(DEV + 4, DEV + 8), out)
    mem.subscribe_to_write([0xC054, 0xC055], lambda a, _: flip(a))
    mem.subscribe_to_write([0xC051], lambda a, _: st.__setitem__("text", True))
    mem[0x6000:0x6000 + len(CODE)] = list(CODE)
    mem[0x6003] = flags
    mem[0x0300] = 0xEA
    mpu.stPush(0x02)
    mpu.stPush(0xFF)
    while mpu.pc != 0x0300:
        mpu.step()
        if mpu.processorCycles > 60e6:
            raise SystemExit("it never ended")
    shown = st["shown"][1:-1]                           # not the set-up and the end's page 1
    return {"frames": mem[0x6400] | mem[0x6401] << 8, "how": mem[0x6402], "waits": mem[0x6403] | mem[0x6404] << 8,
            "done": mem[0x6407] == 0xA5, "carry": mpu.p & 1, "shown": [f for _, f in shown],
            "times": [t for t, _ in shown], "early": st["early"], "out": st["out"], "joy": st["joy"], "text": st["text"], "cycles": mpu.processorCycles}


def check(name, r, want, how):
    ok = (r["shown"] == want and r["frames"] == len(want) and r["how"] == how and r["done"] and not r["carry"]
          and not r["early"] and r["text"])
    print("%-52s %2d pictures, ended %d, %d waits: %s" % (name, r["frames"], r["how"], r["waits"], "ok" if ok else "WRONG"))
    return ok


def main():
    rnd = random.Random(6502)
    n = 5
    data = bytes(rnd.randrange(256) for _ in range(n * 8192))
    pics = [data[i * 8192:(i + 1) * 8192] for i in range(n)]
    ok = True
    r = run(data, 1.3)
    ok &= check("fast", r, pics, 0)
    per = max(b - a for a, b in zip(r["times"], r["times"][1:]))
    print("  %d cycles a picture: %.1f a second at 1.0205 MHz" % (per, 1.0205e6 / per))
    ok &= per < 90000
    ok &= check("slow (30 KB/s, in 1460-byte pieces)", run(data, 0.03, piece=1460), pics, 0)
    ok &= check("begins later; the card holds a clip", run(data, 1.3, start=300000), pics, 0)
    ok &= check("begins later; the card holds an ended stream", run(data, 1.3, start=300000, before=8), pics, 0)
    ok &= check("ends inside a picture", run(data[:3 * 8192 + 700], 1.3), pics[:3], 0)
    ok &= check("broken off", run(data, 0.1, broken_at=2 * 8192 + 5000), pics[:2], 1)
    ok &= check("a key while it plays", run(data, 1.3, key_at=200000), pics[:2], 2)
    ok &= check("a key before it begins", run(data, 1.3, start=10**9, key_at=200000), [], 2)
    typed = [(20000, 0x41), (50000, 0x0D), (50001, 0x08), (130000, 0x20), (290000, 0x5A)]
    r = run(data, 1.3, flags=0x80, keys=typed)
    late = max(t - k[0] for (t, _), k in zip(r["out"], typed))
    ok &= check("keys to the computer", r, pics, 0) and [v for _, v in r["out"]] == [k for _, k in typed] and not r["joy"]
    print("  5 keys, %d came, at most %d cycles after they were typed; joystick left alone" % (len(r["out"]), late))
    ok &= late < 9000
    r = run(data, 0.03, flags=0x80, keys=[(100000, 0x42), (400000, 0x1B), (500000, 0x43)])
    ok &= check("ESC stops it (a slow stream)", r, pics[:1], 2) and [v for _, v in r["out"]] == [0x42, 0x1B]
    for x, y, b in ((0, 255, 1), (128, 127, 4), (255, 0, 2), (60, 200, 7)):
        r = run(data, 1.3, flags=0xC0, stick=(x, y, b))
        right = len(r["joy"]) == n and all(abs(jx - x) <= 6 and abs(jy - y) <= 6 and jb == b for jx, jy, jb in r["joy"])
        ok &= check("joystick %d, %d, buttons %d: came as %s" % (x, y, b, r["joy"][0]), r, pics, 0) and right
        if not right:
            print("  WRONG:", r["joy"])
    per = max(q - p for p, q in zip(r["times"], r["times"][1:]))
    print("  %d cycles a picture with the joystick: %.1f a second" % (per, 1.0205e6 / per))
    print("PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
