#!/usr/bin/env python3
"""jpeginfo.py FILE... : analyse Sony PC Remote live-view objects (GetObject 0xFFFFC002).

For each file: Sony header (JPEG offset, JPEG size), SOF dimensions and sampling, the DQT tables,
the libjpeg-equivalent quality of each table (IJG scaling of the Annex K tables, best fit), DRI,
EOI presence, full decodability with Pillow (truncated images refused) and decoded size.
Output: one JSON object per file. Pillow is needed only for the decode check (`decode=False` skips it).
"""
import io
import json
import struct
import sys

ZZ = [0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,
      6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38,
      31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63]
K_LUMA = [16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56,
          14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
          49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99]
K_CHROMA = [17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99,
            47, 66, 99, 99, 99, 99, 99, 99] + [99] * 32


def ijg_table(base, q):
    s = 5000 // q if q < 50 else 200 - 2 * q
    return [min(255, max(1, (b * s + 50) // 100)) for b in base]


def ijg_quality(tab_natural, base):
    best = min(range(1, 101), key=lambda q: sum(abs(a - b) for a, b in zip(ijg_table(base, q), tab_natural)))
    err = sum(abs(a - b) for a, b in zip(ijg_table(base, best), tab_natural))
    return best, err


def parse(buf, decode=True):
    out = {'bytes_total': len(buf)}
    soi = buf.find(b'\xff\xd8\xff')
    out['soi_at'] = soi
    if soi >= 8:                              # a raw GetObject reply: Sony header before the JPEG
        off, size = struct.unpack_from('<II', buf, 0)
        out['sony_hdr'] = {'jpeg_off': off, 'jpeg_size': size}
    if soi < 0:
        out['decodes'] = False
        return out
    j = buf[soi:]
    if 'sony_hdr' in out and out['sony_hdr']['jpeg_off'] == soi:
        j = buf[soi:soi + out['sony_hdr']['jpeg_size']]
    out['jpeg_bytes'] = len(j)
    eoi = j.rfind(b'\xff\xd9')
    out['eoi_at'] = eoi
    out['ecs_end'] = eoi + 2 if eoi >= 0 else None
    out['zero_pad_after_eoi'] = (len(j) - eoi - 2) if eoi >= 0 and not j[eoi + 2:].strip(b'\0') else None
    p, dqt = 2, {}
    while p + 4 <= len(j):
        if j[p] != 0xFF:
            break
        m = j[p + 1]
        ln = struct.unpack_from('>H', j, p + 2)[0]
        seg = j[p + 4:p + 2 + ln]
        if m == 0xDB:
            q = 0
            while q < len(seg):
                pq, tq = seg[q] >> 4, seg[q] & 15
                n = 128 if pq else 64
                vals = (struct.unpack_from('>64H', seg, q + 1) if pq else seg[q + 1:q + 65])
                nat = [0] * 64
                for i, v in enumerate(vals):
                    nat[ZZ[i]] = v
                dqt[tq] = nat
                q += 1 + n
        elif m in (0xC0, 0xC1, 0xC2):
            _, h, w, nc = struct.unpack_from('>BHHB', seg, 0)
            comps = [(seg[6 + 3 * i], seg[7 + 3 * i] >> 4, seg[7 + 3 * i] & 15, seg[8 + 3 * i]) for i in range(nc)]
            out['sof'] = {'w': w, 'h': h, 'comps': [{'id': c, 'H': hh, 'V': vv, 'tq': t} for c, hh, vv, t in comps]}
        elif m == 0xDD:
            out['dri'] = struct.unpack_from('>H', seg, 0)[0]
        elif m == 0xDA:
            break
        p += 2 + ln
    out['dqt'] = {}
    for t, nat in sorted(dqt.items()):
        base = K_LUMA if t == 0 else K_CHROMA
        ql, err = ijg_quality(nat, base)
        out['dqt'][t] = {'ijg_q': ql, 'fit_err': err, 'sum': sum(nat), 'first8': nat[:8]}
    if not decode:
        return out
    from PIL import Image, ImageFile
    ImageFile.LOAD_TRUNCATED_IMAGES = False
    try:
        im = Image.open(io.BytesIO(j))
        im.load()
        out['decoded'] = list(im.size)
        out['mode'] = im.mode
        out['decodes'] = True
    except Exception as e:  # noqa: BLE001 - reported, not hidden
        out['decodes'] = False
        out['decode_error'] = f'{type(e).__name__}: {e}'
    return out


if __name__ == '__main__':
    for f in sys.argv[1:]:
        r = parse(open(f, 'rb').read())
        r['file'] = f
        print(json.dumps(r))
