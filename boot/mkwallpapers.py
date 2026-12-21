#!/usr/bin/env python3
"""
mkwallpapers.py SRC OUT [--preview DIR]: the desktop's pictures, made from
SRC's images (.png, .jpg) as MacPaint documents in OUT -- the hard disk's
Wallpapers folder (mkfloppy.py --wallpapers), where the desktop's Wallpaper
window finds them. Any MacPaint document put there later works too.

Each picture: the screen's size (512 x 342; a larger one scaled and cut to
fill it), in gray, sharpened a little, then dithered to black and white the
way Bill Atkinson's did for the Mac (three quarters of each pixel's error
passed on, so the lights stay light and the darks dark -- what a dithered
photo on a Mac looked like). A file's name: the image's, its words
capitalized ("love park.png" -> "Love Park"), or NAMES's.

MacPaint's format: a 512-byte header (a version, 38 patterns), then 720
rows of 72 bytes, each row PackBits'd on its own -- the picture in the top
left, white round it.

After the picture, its bits as they are (342 rows of 64 bytes, the
screen's), then "NUGR" -- what the desktop reads at the start, straight
into its own, with nothing to unpack (a dithered photo's PackBits is all
but as big; unpacking it took a quarter of a second). Then a preview for
the desktop's Wallpaper window: "NUGT",
then 114 rows of 22 bytes (170 x 114, a third the size, made from the
image itself and dithered on its own) -- read alone (hfsd's g), not the
whole picture, as you go down the list. (MacPaint reads its 720 rows and
no further.)

(Only remade when its image is newer: Atkinson's, in Python, takes a few
seconds a picture.)
"""
import argparse
import os
import sys

from PIL import Image, ImageFilter, ImageOps

W, H = 512, 342
NAMES = {'cityhall': 'City Hall', 'lovepark': 'Love Park'}


TW, TH = 170, 114		# the preview (nugdesk.c's TH_W, TH_H)


def gray(path, size=(W, H)):
    im = ImageOps.exif_transpose(Image.open(path)).convert('RGB')
    im = ImageOps.fit(im, (W, H), Image.LANCZOS)	# (scaled to cover the screen, the middle kept)
    if size != (W, H):
        im = im.resize(size, Image.LANCZOS)
    g = im.convert('L')
    return g.filter(ImageFilter.UnsharpMask(radius=1.2, percent=50, threshold=2))


def atkinson(g):
    """1 black, 0 white, a byte a pixel, row by row"""
    W, H = g.size
    px = [float(v) for v in g.getdata()]
    out = bytearray(W * H)
    for y in range(H):
        row = y * W
        for x in range(W):
            i = row + x
            o = px[i]
            if o >= 128:
                e = (o - 255) / 8
            else:
                e = o / 8
                out[i] = 1
            if x + 1 < W:
                px[i + 1] += e
            if x + 2 < W:
                px[i + 2] += e
            if y + 1 < H:
                j = i + W
                if x:
                    px[j - 1] += e
                px[j] += e
                if x + 1 < W:
                    px[j + 1] += e
                if y + 2 < H:
                    px[j + W] += e
    return out


def packbits(row):
    out, i, n = bytearray(), 0, len(row)
    while i < n:
        j = i
        while j + 1 < n and row[j + 1] == row[i] and j - i < 127:
            j += 1
        if j > i:			# (a run)
            out += bytes([257 - (j - i + 1), row[i]])
            i = j + 1
            continue
        j = i			# (as they are, till a run of 3)
        while j < n and j - i < 128 and not (j + 2 < n and row[j] == row[j + 1] == row[j + 2]):
            j += 1
        out += bytes([j - i - 1]) + bytes(row[i:j])
        i = j
    return bytes(out)


def macpaint(bits):
    hdr = bytearray(512)		# (version 0: no patterns of its own)
    data = bytearray(hdr)
    for y in range(720):
        row = bytearray(72)
        if y < H:
            for b in range(W // 8):
                v = 0
                for k in range(8):
                    v = v << 1 | bits[y * W + b * 8 + k]
                row[b] = v
        data += packbits(row)
    return bytes(data)


def raw(bits):
    out = bytearray(W // 8 * H)
    for i, v in enumerate(bits):
        if v:
            out[i >> 3] |= 0x80 >> (i & 7)
    return bytes(out) + b'NUGR'


TAIL = 4 + TH * 22		# (the preview's bytes, at the end)


def current(dst):
    """made already, in this format (its bits as they are, after it)"""
    try:
        with open(dst, 'rb') as f:
            f.seek(-(TAIL + 4), 2)
            return f.read(4) == b'NUGR'
    except OSError:
        return False


def preview(src):
    bits = atkinson(gray(src, (TW, TH)))
    out = bytearray(b'NUGT')
    for y in range(TH):
        row = bytearray(22)
        for x in range(TW):
            if bits[y * TW + x]:
                row[x >> 3] |= 0x80 >> (x & 7)
        out += row
    return bytes(out)


def name_of(fn):
    base = os.path.splitext(fn)[0]
    if base.lower() in NAMES:
        return NAMES[base.lower()]
    return ' '.join(w[:1].upper() + w[1:] for w in base.replace('_', ' ').replace('-', ' ').split())[:31]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src')
    ap.add_argument('out')
    ap.add_argument('--preview', help='a PNG of each in this folder too')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    made = 0
    for fn in sorted(os.listdir(a.src)):
        if not fn.lower().endswith(('.png', '.jpg', '.jpeg')):
            continue
        src, dst = os.path.join(a.src, fn), os.path.join(a.out, name_of(fn))
        if os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src) and not a.preview \
                and current(dst):
            continue
        bits = atkinson(gray(src))
        open(dst, 'wb').write(macpaint(bits) + raw(bits) + preview(src))
        if a.preview:
            os.makedirs(a.preview, exist_ok=True)
            Image.frombytes('L', (W, H), bytes(255 - 255 * b for b in bits)).save(
                os.path.join(a.preview, name_of(fn) + '.png'))
        made += 1
    print('wallpapers: %d made, in %s' % (made, a.out), file=sys.stderr)


if __name__ == '__main__':
    main()
