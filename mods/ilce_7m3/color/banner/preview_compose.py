#!/usr/bin/env python3
"""Compose banner previews: synthetic scene + Sony OSD screenshot + RGBA4444 banner plane -> PNG."""
import sys, math
from pathlib import Path
from PIL import Image, ImageFilter

raw_dir, osd_png, out_dir = map(Path, sys.argv[1:4])
W, H = 640, 480
# soft "landscape" scene: warm sky gradient, hills, so translucency is visible
scene = Image.new("RGB", (W, H))
px = scene.load()
for y in range(H):
    for x in range(W):
        t = y / H
        hill = 300 + 40 * math.sin(x / 70.0) + 25 * math.sin(x / 23.0)
        if y > hill:
            g = int(90 + 60 * math.sin(x / 40.0 + y / 30.0) ** 2)
            px[x, y] = (40 + g // 4, g, 50)
        else:
            px[x, y] = (int(250 - 80 * t), int(180 - 40 * t), int(120 + 100 * t))
scene = scene.filter(ImageFilter.GaussianBlur(2))
osd = Image.open(osd_png).convert("RGB")
osd_a = osd.convert("L").point(lambda v: 255 if v > 24 else 0)
base = scene.copy(); base.paste(osd, (0, 0), osd_a)
for raw in sorted(raw_dir.glob("v*.raw")):
    d = raw.read_bytes()
    plane = Image.new("RGBA", (W, H))
    pp = plane.load()
    for i in range(W * H):
        v = d[2 * i] | (d[2 * i + 1] << 8)
        r, g, b, a = (v >> 12) & 15, (v >> 8) & 15, (v >> 4) & 15, v & 15
        pp[i % W, i // W] = (r * 17, g * 17, b * 17, a * 17)
    img = base.convert("RGBA"); img.alpha_composite(plane)
    img = img.convert("RGB").resize((W * 2, H * 2), Image.NEAREST)
    out = out_dir / (raw.stem + ".png"); img.save(out); print(out)
