"""stream_probe.py: check the card's $C0nE byte stream from the 6502, 8 KB at a time.

A 6502 loop reads 8192 bytes from $C0DE into $2000-$3FFF with the decoder's own instructions
(LDA $C0DE / STA (ptr),Y), then the host reads them back and compares them with the clip's payload.
Round 0 rewinds ($C0DF). Any missed or extra read shows as a shift; any wrong byte as a mismatch.
With --t2, VIA 0 timer 2 is restarted every page (the player's load on the card's timer ticks).
  (from an a2kit checkout) python3 stream_probe.py CLIP.a2pd [--rounds 35] [--t2] [--port /dev/ttyS0]
"""
import argparse, os, sys, time
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))
import send

ap = argparse.ArgumentParser()
ap.add_argument("clip")
ap.add_argument("--rounds", type=int, default=35)
ap.add_argument("--t2", action="store_true")
ap.add_argument("--port", default="/dev/ttyS0")
a = ap.parse_args()
payload = open(a.clip, "rb").read()[16:]

def code(rewind, t2):
    c = bytearray()
    if rewind:
        c += bytes([0x8D, 0xDF, 0xC0])                          # sta $C0DF
    c += bytes([0xA9, 0x00, 0x85, 0x06, 0xA9, 0x20, 0x85, 0x07,  # ptr = $2000
                0xA2, 0x20, 0xA0, 0x00])                        # ldx #32 pages, ldy #0
    loop = len(c)
    c += bytes([0xAD, 0xDE, 0xC0, 0x91, 0x06, 0xC8])            # lda $C0DE / sta (ptr),y / iny
    c += bytes([0xD0, (loop - (len(c) + 2)) & 0xFF])            # bne loop
    if t2:
        c += bytes([0xA9, 0xFE, 0x8D, 0x08, 0xC5, 0xA9, 0xFF, 0x8D, 0x09, 0xC5])   # T2 = $FFFE
    c += bytes([0xE6, 0x07, 0xCA])                              # inc ptr+1 / dex
    c += bytes([0xD0, (loop - (len(c) + 2)) & 0xFF])            # bne loop
    c += bytes([0x18, 0x60])
    return bytes(c)

p = send.open_port(a.port, 115200)
pos = bad_rounds = 0
for r in range(a.rounds):
    s = send.Sender(p, retries=5)
    s.send_blob(code(r == 0, a.t2), 0x6000)
    s.finish(0x6000)
    time.sleep(0.3)
    got = send.read_memory(p, 0x2000, 8192, 5)
    want = bytes(payload[(pos + i) % len(payload)] for i in range(8192))
    pos = (pos + 8192) % len(payload)
    if got != want:
        bad_rounds += 1
        first = next(i for i in range(8192) if got[i] != want[i])
        shift = None
        for d in range(-4, 5):                                  # is the rest just shifted by d?
            seg = range(first + 8, min(first + 520, 8192 - 4))
            if d and all(0 <= i + d < 8192 and got[i] == want[i + d] for i in seg):
                shift = d
        nbad = sum(x != y for x, y in zip(got, want))
        print("round %d: %d bytes differ, first at %d (got %02X want %02X)%s" % (
            r, nbad, first, got[first], want[first], (", then shifted by %+d" % shift) if shift else ""))
        pos = (pos + (shift or 0)) % len(payload)               # keep comparing in step
    elif r % 5 == 4:
        print("round %d OK (%d KB checked)" % (r, (r + 1) * 8))
print("%s: %d rounds, %d KB read, %d bad rounds" % ("t2" if a.t2 else "plain", a.rounds, a.rounds * 8, bad_rounds))
