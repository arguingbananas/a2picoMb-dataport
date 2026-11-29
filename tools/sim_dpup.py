"""Simulate the dpup upload sequence (as dpload.py runs it) against a Python model of the
dataport card's upload registers; the model checks the clip with a2pc.decode."""
import os, sys
from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a2pc

clip = open(sys.argv[1], "rb").read()
card = {"state": 0, "buf": bytearray(), "frames": 0, "snap": 0, "writes": 0}
mem = ObservableMemory()

def wr(a, v):
    r = a & 0xF
    if r == 8 and card["state"] == 1:
        card["buf"].append(v); card["writes"] += 1
    elif r == 9 and v == 1:
        card.update(state=1, buf=bytearray(), frames=0)
    elif r == 9 and v == 2 and card["state"] == 1:
        try:
            a2pc.decode(bytes(card["buf"])); card["state"] = 3
            card["frames"] = card["buf"][6] | card["buf"][7] << 8
        except Exception:
            card["state"] = 4

def rd(a):
    r = a & 0xF
    if r == 0xA: return card["state"]
    if r == 0xB:
        card["snap"] = len(card["buf"]); return card["snap"] & 0xFF
    if r == 0xC: return (card["snap"] >> 8) & 0xFF
    if r == 0xD: return (card["snap"] >> 16) & 0xFF
    if r == 3: return card["frames"] & 0xFF
    if r == 4: return card["frames"] >> 8
    return 0

mem.subscribe_to_write(range(0xC0D0, 0xC0E0), wr)
mem.subscribe_to_read(range(0xC0D0, 0xC0E0), rd)
code = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "dpup.bin"), "rb").read()
mem[0x1000:0x1000 + len(code)] = list(code)
cycles = 0

def run(mode, length=0):
    global cycles
    mem[0x11E0], mem[0x11E1], mem[0x11E2] = mode, length & 0xFF, length >> 8
    mpu = MPU(memory=mem, pc=0x1000); mem[0x0300] = 0xEA; mpu.stPush(0x02); mpu.stPush(0xFF)
    while mpu.pc != 0x0300:
        mpu.step()
    cycles += mpu.processorCycles
    assert not mpu.p & 1, "carry set on return"
    r = mem[0x11F0:0x11F8]
    return r[0], r[1] | r[2] << 8 | r[3] << 16, r[4] | r[5] << 8, r[7]

st, n, fr, done = run(1)
assert (st, done) == (1, 0xA5), (st, done)
for k in range(0, len(clip), 32768):
    part = clip[k:k + 32768]
    mem[0x2000:0x2000 + len(part)] = list(part)
    st, n, fr, done = run(2, len(part))
    assert st == 1 and n == k + len(part) and done == 0xA5, (st, n, k + len(part))
st, n, fr, done = run(3)
print("%s: card status %d (3 = OK), %d bytes on the card (file %d), %d frames; buffer == file: %s; relay %.1f s of 6502 time" % (
    os.path.basename(sys.argv[1]), st, n, len(clip), fr, bytes(card["buf"]) == clip, cycles / 1.0205e6))
bad = bytearray(clip); bad[5000] ^= 0x40
card.update(state=0, buf=bytearray()); mem[0x2000:0x2000 + 32768] = list(bad[:32768])
run(1)
for k in range(0, len(bad), 32768):
    part = bad[k:k + 32768]; mem[0x2000:0x2000 + len(part)] = list(part); run(2, len(part))
st, *_ = run(3)
print("a clip damaged in one byte: card status %d (4 = BAD)" % st)
