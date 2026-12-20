"""Simulate dpplay2.bin against a model of the data port card and of the II+ floating bus.
Floating bus model: 65 cycles a line, 262 lines a field (17,030 cycles); a read shows a screen
hole byte (MARK, if the shown page has MARK in its holes) in the first 8 cycles of a line in the
top third (lines 0-63) or the vertical blank (lines 192-261), else a picture byte (0 here).
  python3 tools/sim_dpplay2.py CLIP.bin [FRAMES] [EXTRA]   (needs py65)
NOCLIP=1: a card with no clip to show, which the player must give up on.
"""
import os, sys
from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory

BLOCK, LINE, FIELD = 1024, 65, 65 * 262
clip = open(sys.argv[1], "rb").read()
NB, NF = len(clip) // BLOCK, len(clip) // 8192
F = int(sys.argv[2]) if len(sys.argv) > 2 else 12
EXTRA = int(sys.argv[3]) if len(sys.argv) > 3 else 0
st = {"block": 0, "active": False, "flips": [], "page": 1}
mem = ObservableMemory()
mpu = MPU(memory=mem, pc=0x6000)

def rd_win(a):
    if a == 0xCFFF:
        st["active"] = False
        return 0xA0
    return clip[st["block"] * BLOCK + (a & (BLOCK - 1))] if st["active"] else 0xA0

def floating(a):
    c = mpu.processorCycles % FIELD
    line, x = divmod(c, LINE)
    if x < 8 and (line < 64 or line >= 192):
        base = 0x2000 if st["page"] == 1 else 0x4000
        return mem[base + 0x78]                 # a hole byte of the shown page
    return 0

def flip(a):
    st["page"] = 2 if a == 0xC055 else 1
    st["flips"].append((mpu.processorCycles, st["page"]))
    return 0

mem.subscribe_to_read(range(0xC800, 0xD000), rd_win)
mem.subscribe_to_read(range(0xC500, 0xC600), lambda a: (st.__setitem__("active", True), 0)[1])
mem.subscribe_to_read(range(0xC0D0, 0xC0E0), lambda a: 1 if a == 0xC0D2 and not os.environ.get("NOCLIP") else 0)
mem.subscribe_to_write(range(0xC0D0, 0xC0E0), lambda a, v: st.__setitem__("block", (st["block"] + 1) % NB) if a == 0xC0D0 else st.__setitem__("block", 0) if a == 0xC0D1 else None)
mem.subscribe_to_read([0xC054, 0xC055], flip)
mem.subscribe_to_read([0xC057], floating)
code = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "dpplay2.bin"), "rb").read()
mem[0x6000:0x6000 + len(code)] = list(code)
mem[0x6440], mem[0x6441], mem[0x6442] = F & 0xFF, F >> 8, EXTRA
mem[0x0300] = 0xEA
mpu.stPush(0x02); mpu.stPush(0xFF)
while mpu.pc != 0x0300:
    mpu.step()
if os.environ.get("NOCLIP"):                        # the card never has a block ready: the player must give up
    ok = mem[0x6406] == 3 and mem[0x6407] == 0xA5 and not mem[0x6400] and not st["active"] and not mpu.p & 1 and not st["flips"]
    print("no clip on the card: gave up after %.2f s, window released, carry clear, nothing shown: %s" % (mpu.processorCycles / 1.0205e6, ok))
    sys.exit(not ok)
fl = st["flips"][1:]                                # (the first $C054 is the setup)
lines = sorted({(c % FIELD) // LINE for c, _ in fl})
gaps = sorted({b[0] - a[0] for a, b in zip(fl, fl[1:])})
last = F - 1
page = 0x4000 if last % 2 == 0 else 0x2000
k = last % NF
shown = [i for i in range(8192) if not (0x78 <= (i & 0x7F) < 0x80)]     # not the holes
ok = all(mem[page + i] == clip[k * 8192 + i] for i in shown)
print("flips at screen line(s) %s (the blank starts at 192)" % lines)
print("cycles between flips %s = %s fields; %.3f fps at 1.0205 MHz" % (gaps, sorted({round(g / FIELD, 3) for g in gaps}), 1.0205e6 / max(gaps)))
print("vsync give-ups %d; frames %d; last frame right (outside the holes): %s; pages %s" % (
    mem[0x6404], mem[0x6400] | mem[0x6401] << 8, ok, "".join(str(p) for _, p in fl)))
