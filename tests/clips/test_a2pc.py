#!/usr/bin/env python3
"""Round trip of the a2pc format on a synthetic clip (no data files needed): Python encode and
decode, then the C decoder (dataport/clipdec.c, built with the host's cc) on the same clip."""
import os, random, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import a2pc

rng = random.Random(42)
frames, page = [], bytearray(a2pc.FRAME)
for f in range(60):                                 # moving blocks, a full-screen change, a repeat
    for _ in range(rng.randint(0, 40)):
        at = rng.randrange(a2pc.FRAME - 300)
        n = rng.randint(1, 300)
        page[at:at + n] = bytes(rng.randrange(0x80) for _ in range(n))
    if f == 30:
        page = bytearray(rng.randrange(0x80) for _ in range(a2pc.FRAME))
    frames.append(bytes(page) if f != 45 else frames[-1])
raw = b"".join(frames)
blob = a2pc.encode(raw)
ok = a2pc.decode(blob) == raw
print("python: %d frames, %d bytes -> %d, round trip %s" % (len(frames), len(raw), len(blob), "OK" if ok else "FAILED"))
with tempfile.TemporaryDirectory() as d:
    exe = os.path.join(d, "test_clipdec")
    subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-I", os.path.join(HERE, "..", "..", "dataport"), "-o", exe,
                    os.path.join(HERE, "test_clipdec.c"), os.path.join(HERE, "..", "..", "dataport", "clipdec.c")], check=True)
    open(os.path.join(d, "c.a2pc"), "wb").write(blob)
    open(os.path.join(d, "c.bin"), "wb").write(raw)
    r = subprocess.run([exe, os.path.join(d, "c.a2pc"), os.path.join(d, "c.bin")], capture_output=True, text=True)
    print("C:", r.stdout.strip().replace(d + os.sep, ""))
sys.exit(0 if ok and r.returncode == 0 else 1)
