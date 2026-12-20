"""Host test for a2pd.py (clips the Apple II decodes itself, for dpplayd): on a synthetic clip, the round
trip is exact, every frame ends with $00 and its sync byte, and no run touches a screen hole or the page's
last byte (the player's runaway guard relies on both)."""
import os, random, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import a2pd

random.seed(7)
frames, page = [], bytearray(a2pd.FRAME)
for f in range(70):
    for _ in range(random.choice((0, 20, 300, 3000))):            # quiet, small, busy and very busy frames
        i = random.randrange(a2pd.FRAME)
        if not a2pd.hole(i):
            page[i] = random.randrange(256)
    frames.append(bytes(page))
raw = b"".join(frames)
blob = a2pd.encode(raw)
n, bad, used = a2pd.check(blob, raw)
payload = blob[a2pd.HEADER.size:]
pos = holes = ends = syncs_ok = 0
for k in range(n):                                                # walk the tokens
    i = 0
    while True:
        t = payload[pos]; pos += 1
        if t == 0:
            ends += 1
            syncs_ok += payload[pos] == (k & 0xFF)
            pos += 1
            break
        if t >= 0x80:
            i += t - 0x7F
        else:
            holes += sum(1 for j in range(i, i + t) if a2pd.hole(j) or j >= a2pd.FRAME - 1)
            pos += t
            i += t
ok = bad == 0 and used and ends == n and syncs_ok == n and holes == 0
print("a2pd: %d frames, %d bytes; round trip %s; %d of %d frames end with their sync byte; runs on holes/page end: %d -> %s" % (
    n, len(blob), "OK" if bad == 0 and used else "FAILED", syncs_ok, n, holes, "OK" if ok else "FAILED"))
sys.exit(0 if ok else 1)
