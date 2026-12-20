#!/usr/bin/env python3
"""Turn a GIF (or a folder of frames) into a data port clip, with a2kit's own hi-res converter.

  (from an a2kit checkout) python3 PATH/tools/gif2clip.py IN.gif OUT.a2pc [--raw OUT.bin]

Writes OUT.a2pc (for dpload.py) and, with --raw, the raw hi-res pages (for dpplay2_run.py's
--clip check and score_recording.py). Black and white, ordered dither, as `a2kit video` does.
Refuses a clip with a shown byte equal to $9B: dpplay2 keeps that value for the screen holes,
which its vertical-blank wait looks for.
"""
import argparse, os, sys
sys.path.insert(0, os.path.join(os.getcwd(), "tools"))       # a2kit's tools
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
from PIL import Image, ImageSequence
import a2pc

try:
    import imgconv, videoconv
except ImportError:
    sys.exit("run this from an a2kit checkout (it uses a2kit's tools/imgconv.py and videoconv.py)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("src")
    ap.add_argument("out")
    ap.add_argument("--raw")
    a = ap.parse_args()
    if os.path.isdir(a.src):
        names = sorted((n for n in os.listdir(a.src) if n.lower().endswith((".png", ".jpg", ".jpeg", ".bmp", ".gif"))), key=videoconv.natural_key)
        if not names:
            sys.exit("%s: no .png/.jpg/.bmp/.gif frames in this folder" % a.src)
        frames = [Image.open(os.path.join(a.src, n)).convert("RGB") for n in names]
    else:
        frames = [f.convert("RGB") for f in ImageSequence.Iterator(Image.open(a.src))]
    raw = bytearray()
    for im in frames:
        g = np.asarray(imgconv.prepare(im, False, False), dtype=np.float64)
        raw += bytes(videoconv.pack_screen(videoconv.to_bits(g, "ordered")))
    pages = np.frombuffer(bytes(raw), np.uint8).reshape(-1, a2pc.FRAME)
    if int((pages[:, ~videoconv.HOLES] == 0x9B).sum()):
        sys.exit("a shown byte equals $9B (the vertical-blank marker); not supported yet")
    blob = a2pc.encode(bytes(raw))
    open(a.out, "wb").write(blob)
    if a.raw:
        open(a.raw, "wb").write(raw)
    print("%s: %d frames, %d bytes raw -> %s, %d bytes" % (a.src, len(frames), len(raw), a.out, len(blob)))


main()
