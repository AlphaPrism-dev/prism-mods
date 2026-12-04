#!/usr/bin/env python3
"""mkfixture_med.py IN.pgm OUT.pgm SIGMA NOISE : soften the detail fixture (Gaussian blur SIGMA px at
2048x1368, noise rescaled toward mid-grey by NOISE 0..1) so a 1024x680 4:2:2 JPEG at the camera's
index-40 tables lands near a real-scene size; prints the predicted size with those tables."""
import io
import sys
from PIL import Image, ImageFilter

src, out, sigma, noise = sys.argv[1], sys.argv[2], float(sys.argv[3]), float(sys.argv[4])
im = Image.open(src).convert('L')
w, h = im.size
bl = im.filter(ImageFilter.GaussianBlur(sigma))
nz = bl.crop((0, h // 2, w // 2, h)).filter(ImageFilter.GaussianBlur(sigma * 2))
mix = Image.blend(nz, bl.crop((0, h // 2, w // 2, h)), noise)
bl.paste(mix, (0, h // 2))
bl.save(out)
bl.save(out.rsplit('.', 1)[0] + '.png')
# Sony index-40 tables (natural order) from the baseline frame, as zigzag lists for Pillow
L = [3,3,3,3,3,3,5,5,5,5,5,5,5,5,5,10,8,5,5,8,10,13,10,8,8,8,10,13,18,13,10,8,8,10,13,18,18,15,13,10,13,15,18,20,15,13,13,15,20,20,18,18,18,20,23,20,20,23,25,25,25,30,30,35]
C = [5,5,5,5,5,5,8,5,5,8,15,8,5,8,15,30,15,10,10,15,30,38,30,18,13,18,30,38,38,38,33,23,23,33,38,38,38,38,38,35,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38,38]
ZZ = [0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63]
def nat(zz):
    n = [0] * 64
    for i, v in enumerate(zz):
        n[ZZ[i]] = v
    return n
small = bl.resize((1024, 680), Image.BILINEAR).convert('RGB')
b = io.BytesIO()
small.save(b, 'JPEG', qtables=[nat(L), nat(C)], subsampling=1)
print('predicted bytes at index-40 tables:', len(b.getvalue()))
