#!/usr/bin/env python3
"""'Hello, Apple' with seagulls: a copy of a2kit's hello_apple.gif, titled A2PICO, where the birds
of scene 3 and the one crossing the last scene are gulls: a body with head and tail, the bent
gull wing (the "M"), a wing beat with a quick downstroke and slower upstroke, glides between
bursts of flapping, depth (near gulls bigger and faster), and a little banking. Everything else
is a2kit's examples/make_examples.py, imported, so the rest of the film is unchanged.

  (from an a2kit checkout, for its examples/make_examples.py) python3 PATH/demo/make_gulls.py [OUT.gif]
  (--sheet: also write a contact sheet of a wing-beat cycle, enlarged, for checking the drawing)
"""
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.join(os.getcwd(), "examples"))
import make_examples as mx                      # noqa: E402

W, H = mx.W, mx.H
TITLE = "A2PICO"                                # the opening's title (a2kit's says A2KIT)
_centered = mx.centered


def _title(d, y, text, size, fill=255):
    _centered(d, y, TITLE if text == "A2KIT" else text, size, fill)


mx.centered = _title                            # a2kit's silhouette_frame draws its title with this


def wing_beat(t, phase, flaps=3, glide=5.0, rate=0.95):
    """Wing elevation for a gull at time t (frames): bursts of `flaps` beats, then a glide.
    Returns e in [-1, 1]: +1 wings up, -1 down; gliding holds a slight lift (0.2)."""
    period = 2 * math.pi / rate                     # frames per beat
    cycle = flaps * period + glide * period
    u = (t + phase * period) % cycle
    if u >= flaps * period:                         # gliding: ease from the last pose to the glide pose
        g = (u - flaps * period) / (glide * period)
        return 0.2 + 0.15 * math.sin(2 * math.pi * g) * (1 - g)
    k = (u % period) / period                       # 0..1 through one beat
    # downstroke takes 40% of the beat, upstroke 60%: up (+1) -> down (-1) -> up
    if k < 0.4:
        return math.cos(math.pi * k / 0.4)
    return -math.cos(math.pi * (k - 0.4) / 0.6)


def gull_polys(x, y, span, e, bank=0.0, heading=1):
    """Polygons of a gull seen from below/behind at (x, y): wingspan `span` px, wing elevation e
    (+1 up, -1 down), bank in radians. Broad inner wings taper to pointed, swept tips; the wrist
    is the high point of the gull's "M" except at the bottom of the downstroke."""
    half = span / 2
    inner, hand = 0.44 * half, 0.60 * half
    a1 = math.radians(50) * e if e > 0 else math.radians(38) * e            # inner wing angle
    bend = math.radians(24 + 10 * max(0.0, e)) if e > -0.4 else math.radians(10)   # a V at the top, an M in the glide
    a2 = a1 - bend                                                          # the hand bends down at the wrist
    sweep = math.radians(14)                                                # the hand sweeps back a little
    polys = []
    for side in (-1, 1):
        sx, sy = x + side * 0.07 * half, y - 0.02 * half
        wx, wy = sx + side * inner * math.cos(a1), sy - inner * math.sin(a1)
        tx = wx + side * hand * math.cos(a2) * math.cos(sweep)
        ty = wy - hand * math.sin(a2) + hand * 0.12 * math.sin(sweep)
        # leading edge: shoulder, a gentle arch to the wrist, then the hand to the tip
        mx1 = (sx + wx) / 2 - side * 0.02 * half
        my1 = (sy + wy) / 2 - 0.05 * half
        mx2 = (wx + tx) / 2
        my2 = (wy + ty) / 2 - 0.02 * half
        # trailing edge: broad near the body, narrowing to the tip
        cs, cw = 0.26 * half, 0.17 * half
        nx, ny = math.sin(a1), math.cos(a1)                                 # "down" from the inner wing
        polys.append([(sx, sy), (mx1, my1), (wx, wy), (mx2, my2), (tx, ty),
                      ((wx + tx) / 2 + side * 0.02 * half + nx * side * 0.0, (wy + ty) / 2 + 0.07 * half),
                      (wx + side * nx * 0.2 * cw - side * 0.05 * half, wy + ny * cw),
                      ((sx + wx) / 2, (sy + wy) / 2 + ny * 0.85 * cs),
                      (sx, sy + cs)])
    # body: a compact oval with a small bump for the head, a short tail below
    bw, bh = 0.13 * half, 0.17 * half
    body = [(x + bw * math.cos(a), y + 0.08 * half + bh * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 14, endpoint=False)]
    head = [(x + 0.07 * half * math.cos(a), y - 0.12 * half + 0.075 * half * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 10, endpoint=False)]
    tail = [(x - 0.07 * half, y + 0.18 * half), (x + 0.07 * half, y + 0.18 * half), (x + 0.045 * half, y + 0.29 * half), (x - 0.045 * half, y + 0.29 * half)]
    polys += [body, head, tail]
    if bank:
        c, s_ = math.cos(bank), math.sin(bank)
        polys = [[(x + (px - x) * c - (py - y) * s_, y + (px - x) * s_ + (py - y) * c) for px, py in p] for p in polys]
    return polys


def draw_gull(d, x, y, span, e, fill, bank=0.0):
    for p in gull_polys(x, y, span, e, bank):
        d.polygon(p, fill=fill)


def gull_frame(f):
    """Like make_examples.silhouette_frame, with gulls in scene 3 and in the last scene."""
    if 172 <= f < 262:
        im = Image.new("L", (W, H), 0)
        d = ImageDraw.Draw(im)
        t = f - 172
        rng = np.random.default_rng(7)
        n = 12
        depth = rng.uniform(0, 1, n)                  # 0 far, 1 near
        order = np.argsort(depth)                     # far ones drawn first
        start = rng.uniform(-130, -10, n)
        height = rng.uniform(28, 118, n)
        phase = rng.uniform(0, 6, n)
        for i in order:
            span = 18 + 20 * depth[i]
            speed = 3.2 + 2.6 * depth[i]
            x = start[i] + speed * min(t, 45)
            y = height[i] + 5 * math.sin(0.12 * t + phase[i])
            if t < 45:
                e = wing_beat(t, phase[i], flaps=2 + int(phase[i]) % 3)
                bank = 0.12 * math.sin(0.09 * t + phase[i])
                draw_gull(d, x, y, span, e, 255, bank)
            else:                                     # the gulls fall and become leaves, as before
                u = t - 45
                fy = min(y + 2.2 * u + 0.03 * u * u, H - 12 - (i % 3) * 3)
                fx = x + 12 * math.sin(0.25 * u + phase[i])
                angle = 0.6 * math.sin(0.3 * u + phase[i]) if fy < H - 16 else 0.2 * i
                if u < 3:                             # fold the wings for a moment first
                    draw_gull(d, fx, fy, span * (1 - 0.25 * u), -0.6, 255)
                else:
                    d.polygon(mx.leaf_shape(fx, fy, 7 + i % 3, angle), fill=255)
        return im
    if 262 <= f < 272:                              # the iris opens over the last gull frame
        im = gull_frame(261)
        d = ImageDraw.Draw(im)
        r = 18 * (f - 262 + 1)
        d.ellipse((140 - r, 96 - r, 140 + r, 96 + r), fill=255)
        return im
    if f >= 272:                                    # the last scene: a gull crosses, black on white
        t = f - 272
        im = Image.new("L", (W, H), 255)
        d = ImageDraw.Draw(im)
        mx.draw_apple(d, 140, 70, 40 + 4 * math.sin(t * 0.35), 0)
        mx.centered(d, 120, "HELLO, APPLE", 22, 0)
        bx, by = -24 + 7 * t, 34 + 4 * math.sin(0.4 * t)
        draw_gull(d, bx, by, 30, wing_beat(t, 0.3, flaps=3, glide=3), 0, 0.08 * math.sin(0.2 * t))
        if t >= 28:
            r = 175 * (1 - mx.ease((t - 28) / 19))
            ring = Image.new("L", (W, H), 0)
            ImageDraw.Draw(ring).ellipse((140 - r, 96 - r, 140 + r, 96 + r), fill=255)
            im = Image.composite(im, Image.new("L", (W, H), 0), ring)
        return im
    return mx.silhouette_frame(f)


def main():
    out = next((a for a in sys.argv[1:] if not a.startswith("--")), "hello_gulls.gif")
    pics = [gull_frame(f).point(lambda v: 255 if v > 127 else 0).convert("1") for f in range(mx.SIL_FRAMES)]
    pics[0].save(out, save_all=True, append_images=pics[1:], duration=1000 // mx.SIL_FPS, loop=0)
    print("wrote %s: %d frames" % (out, len(pics)))
    if "--sheet" in sys.argv:
        sheet = Image.new("L", (8 * 70, 3 * 70), 0)
        for k in range(16):                           # one beat + glide, every 0.75 frame, wingspan 52
            im = Image.new("L", (70, 70), 0)
            draw_gull(ImageDraw.Draw(im), 35, 38, 52, wing_beat(k * 0.75, 0, flaps=1, glide=1), 255)
            sheet.paste(im, ((k % 8) * 70, (k // 8) * 70))
        for k in range(8):                            # the sizes the film uses: span 18-38
            im = Image.new("L", (70, 70), 0)
            draw_gull(ImageDraw.Draw(im), 35, 38, 18 + 20 * k / 7, wing_beat(k * 1.6, 0, flaps=1, glide=1), 255)
            sheet.paste(im, (k * 70, 140))
        sheet = sheet.point(lambda v: 255 if v > 127 else 0).resize((sheet.width * 2, sheet.height * 2), Image.NEAREST)
        p = os.path.splitext(out)[0] + "-wingbeat.png"
        sheet.save(p)
        print("wrote", p)


if __name__ == "__main__":
    main()
