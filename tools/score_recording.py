"""Per grabber frame: nearest real clip frame and how far off; print the runs of captures over a threshold."""
import sys, subprocess, numpy as np
sys.path.insert(0, "tools")
import videoconv, imgconv
from PIL import Image, ImageSequence
import os as _os
CLIP = _os.environ["CLIP"]; _raw = open(CLIP, "rb").read()
real = []
for _k in range(len(_raw) // 8192):
    _page = np.frombuffer(_raw[_k * 8192:(_k + 1) * 8192], np.uint8)
    real.append(np.asarray(videoconv.screen_image(_page).convert("L")) > 127)
real = np.array(real)
mkv = sys.argv[1]; thr = float(sys.argv[2]) if len(sys.argv) > 2 else 0.01
raw = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", mkv, "-f", "rawvideo", "-pix_fmt", "gray", "-"], capture_output=True).stdout
cap = np.frombuffer(raw, np.uint8).reshape(-1, 480, 720)
b = cap.mean(axis=(1, 2)); bright = cap[np.argsort(b)[-20:]].max(0) > 100
rows = np.nonzero(bright.mean(1) > 0.3)[0]; cols = np.nonzero(bright.mean(0) > 0.3)[0]
y0, y1, x0, x1 = rows[0], rows[-1] + 1, cols[0], cols[-1] + 1
out = []
for n, c in enumerate(cap):
    g = np.asarray(Image.fromarray(c[y0:y1:2, x0:x1]).resize((280, 192), Image.BILINEAR)) > 110
    if g.mean() < float(__import__("os").environ.get("MIN_WHITE", "0.01")): continue      # (MIN_WHITE=0.0005 keeps dark scenes)
    e = (real != g[None]).mean(axis=(1, 2)); k = int(e.argmin())
    out.append((n, k, e[k], g))
np.save(mkv + ".near.npy", np.array([(n, k, e) for n, k, e, _ in out]))
for n, k, e, g in out:
    if e > thr:
        print("capture %4d (%.2f s): nearest clip frame %3d, %.2f%% off" % (n, n / 29.97, k, 100 * e))
