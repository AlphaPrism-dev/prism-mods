#!/usr/bin/env python3
"""mkfixture.py OUT.pgm : deterministic high-detail 8-bit luma fixture (2048x1368, 3:2) for LIVEVIEW_SOURCE=pgm:.
Quadrants: zone plate (all frequencies up to Nyquist), line-pair wedges (1-8 px), seeded noise with
grey steps, and a text/edge chart. Luma only: the emulator's test source drives Y8."""
import math
import random
import sys
from PIL import Image, ImageDraw, ImageFont

W, H = 2048, 1368
im = Image.new('L', (W, H), 128)
px = im.load()
hw, hh = W // 2, H // 2
for y in range(hh):                       # zone plate, top-left
    for x in range(hw):
        r2 = (x - hw / 2) ** 2 + (y - hh / 2) ** 2
        px[x, y] = int(127.5 + 127 * math.cos(math.pi * r2 / (hw * 1.1)))
for y in range(hh):                       # line pairs, top-right: periods 2..16 px in 8 bands
    band = y * 8 // hh
    per = 2 + 2 * band
    for x in range(hw, W):
        px[x, y] = 235 if ((x // (per // 2)) & 1) else 16
rnd = random.Random(6400)                 # noise + steps, bottom-left
for y in range(hh, H):
    for x in range(hw):
        base = 32 + 192 * (x * 8 // hw) // 7
        px[x, y] = max(0, min(255, base + rnd.randint(-40, 40)))
d = ImageDraw.Draw(im)                    # text and edges, bottom-right
d.rectangle([hw, hh, W, H], fill=200)
f = ImageFont.load_default()
for i in range(40):
    d.text((hw + 10, hh + 8 + i * 17), f'ILCE-6400 live view fixture line {i:02d} 0123456789 ABCDEFGHIJ abcdefghij', fill=20, font=f)
for i in range(0, hw, 24):
    d.line([hw + i, H - 60, hw + i + 12, H - 1], fill=0, width=1)
im.save(sys.argv[1])
im.save(sys.argv[1].rsplit('.', 1)[0] + '.png')
print('ok', W, H)
