"""Simulate dpplayd.bin (the Apple II decodes the clip; the card is a byte stream + the Mockingboard).
Models the card's stream port ($C0nE read: next payload byte; $C0nF write: rewind), the two VIAs' AY
protocol, and the II+ floating bus as sim_dpplay2.py does (65-cycle lines, 262 lines; hole bytes show in
the first 8 cycles of lines 0-63 and 192-261). Checks every frame as it is shown, the flip timing, the
AY state after every frame against mvtrack, and reports each decode's time.
  python3 sim_dpplayd.py CLIP.a2pd RAW.bin [FRAMES] [EXTRA]   (needs py65)
"""
import os, sys, struct
from py65.devices.mpu6502 import MPU
from py65.memory import ObservableMemory
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import mvtrack

LINE, FIELD = 65, 65 * 262
blob = open(sys.argv[1], "rb").read(); raw = open(sys.argv[2], "rb").read()
_, ver, _, NF, length, _ = struct.unpack_from("<4sBBHII", blob); payload = blob[16:16 + length]
# CORRUPT=N drops payload byte N (a missed read); CORRUPT=+N doubles it (an extra read)
cor = os.environ.get("CORRUPT")
if cor:
    n = int(cor.lstrip("+"))
    payload = payload[:n] + payload[n:n + 1] + payload[n:] if cor.startswith("+") else payload[:n] + payload[n + 1:]
    length = len(payload)
F = int(sys.argv[3]) if len(sys.argv) > 3 else NF
EXTRA = int(sys.argv[4]) if len(sys.argv) > 4 else 0
st = {"spos": 0, "page": 1, "flips": [], "first_vs": None}
mem = ObservableMemory(); mpu = MPU(memory=mem, pc=0x6000)
ay = [dict(ora=0, latch=0, regs={}), dict(ora=0, latch=0, regs={})]
snaps, decode_cycles, wrong = [], [], []

def stream(a):
    if a == 0xC0DE:
        b = payload[st["spos"] % length]; st["spos"] += 1
        return b
    return 0
def rewind(a, v):
    if a == 0xC0DF:
        st["spos"] = 0
def floating(a):
    c = mpu.processorCycles % FIELD; line, x = divmod(c, LINE)
    if st["first_vs"] is None:
        st["first_vs"] = mpu.processorCycles
    if x < 8 and (line < 64 or line >= 192):
        return mem[(0x2000 if st["page"] == 1 else 0x4000) + 0x78]
    return 0
def flip(a):
    st["page"] = 2 if a == 0xC055 else 1
    now = mpu.processorCycles
    st["flips"].append((now, st["page"]))
    k = len(st["flips"]) - 2                         # flips[0] is the setup $C054
    if k >= 0:
        if st["first_vs"] is not None and st.get("dec_start") is not None:
            decode_cycles.append(st["first_vs"] - st["dec_start"])
        base = 0x2000 if st["page"] == 1 else 0x4000
        want = raw[(k % NF) * 8192:(k % NF + 1) * 8192]
        if any(mem[base + i] != want[i] for i in range(8192) if (i & 0x7F) < 0x78):
            wrong.append(k)
    snaps.append((dict(ay[0]["regs"]), dict(ay[1]["regs"])))
    st["first_vs"] = None
    return 0
t2 = {"latch_lo": 0, "val": 0, "start": None}
def via_write(a, v):
    chip = 1 if a & 0x80 else 0; r = a & 0x0F
    if chip == 0 and r == 8: t2["latch_lo"] = v; return
    if chip == 0 and r == 9: t2["val"] = v << 8 | t2["latch_lo"]; t2["start"] = mpu.processorCycles; return
    if r == 1: ay[chip]["ora"] = v
    elif r == 0:
        if v == 7: ay[chip]["latch"] = ay[chip]["ora"] & 0x0F
        elif v == 6: ay[chip]["regs"][ay[chip]["latch"]] = ay[chip]["ora"]
        elif v == 0: ay[chip]["regs"].clear()
def music_start(a):                                  # the player reads RES at the top of each frame
    st["dec_start"] = mpu.processorCycles
    st["first_vs"] = None
    return mem._mem[a] if hasattr(mem, "_mem") else 0

mem.subscribe_to_read(range(0xC0D0, 0xC0E0), stream)
mem.subscribe_to_write(range(0xC0D0, 0xC0E0), rewind)
mem.subscribe_to_read([0xC054, 0xC055], flip)
mem.subscribe_to_read([0xC057], floating)
mem.subscribe_to_write(range(0xC500, 0xC600), via_write)
def via_read(a):                                     # VIA 0 timer 2 (6522: counts down every cycle, keeps going past 0)
    if t2["start"] is None:
        return 0
    el = mpu.processorCycles - t2["start"]
    if a == 0xC509:
        return ((t2["val"] - el) & 0xFFFF) >> 8
    if a == 0xC50D:
        return 0x20 if el > t2["val"] else 0
    return 0
mem.subscribe_to_read([0xC509, 0xC50D], via_read)
code = open(os.path.join(HERE, "dpplayd.bin"), "rb").read()
mem[0x6000:0x6000 + len(code)] = list(code)
trk, _ = mvtrack.track(F); mem[0x6800:0x6800 + len(trk)] = list(trk)
mem[0x6440], mem[0x6441], mem[0x6442] = F & 0xFF, F >> 8, EXTRA
frame_pc = None
for i in range(len(code) - 2):                       # "frame: lda RES" = AD 00 64 right after the setup
    if code[i:i + 3] == bytes([0xAD, 0x00, 0x64]) and code[i + 3] == 0x4A:
        frame_pc = 0x6000 + i
        break
mem[0x0300] = 0xEA; mpu.stPush(0x02); mpu.stPush(0xFF)
for a in range(0x0800, 0x2000): mem[a] = (a * 7) & 0xFF        # stand-in for the receiver and other memory
guarded = [(0x0800, 0x2000), (0x6000, 0x6000 + len(code)), (0x6800, 0x6800 + len(trk))]
before = [bytes(mem[a:b]) for a, b in guarded]
while mpu.pc != 0x0300:
    if mpu.pc == frame_pc:
        st["dec_start"] = mpu.processorCycles; st["first_vs"] = None
    mpu.step()
after = [bytes(mem[a:b]) for a, b in guarded]
print("memory outside the hi-res pages untouched (receiver area, player, track): %s; stopped early: %d (0 no, 1 past the page, 2 sync)" % (
    before == after, mem[0x6406]))
fl = st["flips"][1:]
gaps = sorted({b[0] - a[0] for a, b in zip(fl, fl[1:])})
lines = sorted({(c % FIELD) // LINE for c, _ in fl})
want = mvtrack.frames(F); bad = 0
for k in range(min(F - 1, len(snaps) - 2)):                  # (fewer if it stopped early)
    l, r = snaps[k + 2]
    bad += sum((l if chip == 0 else r).get(reg) != v for (chip, reg), v in want[k].items())
dc = sorted(decode_cycles) or [0]
print("flips at screen line(s) %s; fields between flips %s" % (lines, sorted({round(g / FIELD, 2) for g in gaps})))
print("late frames %d; " % mem[0x6405], end="")
print("vsync give-ups %d; frames %d; frames wrong when shown: %d %s" % (mem[0x6404], mem[0x6400] | mem[0x6401] << 8, len(wrong), wrong[:10]))
print("decode: avg %.0f cycles (%.2f fields), median %.0f, max %d (%.2f fields); stream bytes read %d of %d" % (
    sum(dc) / len(dc), sum(dc) / len(dc) / FIELD, dc[len(dc) // 2], dc[-1], dc[-1] / FIELD, st["spos"], length))
print("AY state after each frame matches the score: %s (%d mismatches)" % (bad == 0, bad))
if os.environ.get("DUMP"): open(os.environ["DUMP"], "w").write("\n".join(map(str, decode_cycles)))
