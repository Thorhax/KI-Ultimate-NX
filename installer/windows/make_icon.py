#!/usr/bin/env python3
"""make_icon.py: the setup program's icon (icon.ico), drawn here: "KI" over the fire gradient the setup also uses for the
homebrew menu icon, with an "NX" tag at the larger sizes. Original art on purpose: the game's own logo is never distributed
(the port's NRO gets its icon from each player's own files). Each size is drawn on its own so the small ones stay sharp.
Font: Noto Sans Black (SIL Open Font License); fonts-noto on Debian.
usage: python3 make_icon.py [--font <ttf>] [--png <preview.png>]"""
import argparse, os
from PIL import Image, ImageDraw, ImageFont

here = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser(); ap.add_argument('--font', default='/usr/share/fonts/truetype/noto/NotoSans-Black.ttf'); ap.add_argument('--png')
a = ap.parse_args()

STOPS = [(0.0, (0x1a, 0x14, 0x28)), (0.45, (0x5a, 0x1a, 0x12)), (0.78, (0xb4, 0x44, 0x0f)), (1.0, (0xf0, 0xa0, 0x30))]

def gradient(n):
    g = Image.new('RGB', (1, n))
    for y in range(n):
        t = y / max(1, n - 1)
        for (t0, c0), (t1, c1) in zip(STOPS, STOPS[1:]):
            if t0 <= t <= t1:
                f = (t - t0) / (t1 - t0); g.putpixel((0, y), tuple(round(c0[i] + (c1[i] - c0[i]) * f) for i in range(3))); break
    return g.resize((n, n))

def text_box(d, s, font):
    l, t, r, b = d.textbbox((0, 0), s, font=font); return l, t, r - l, b - t

def draw(n):
    S = 4 * n   # drawn large, then scaled down
    im = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    mask = Image.new('L', (S, S), 0); ImageDraw.Draw(mask).rounded_rectangle((0, 0, S - 1, S - 1), radius=S * 0.18, fill=255)
    im.paste(gradient(S), (0, 0), mask)
    d = ImageDraw.Draw(im)
    tag = n >= 48
    font = ImageFont.truetype(a.font, int(S * (0.56 if tag else 0.74)))
    l, t, w, h = text_box(d, 'KI', font)
    x = (S - w) / 2 - l; y = (S * (0.40 if tag else 0.50)) - h / 2 - t
    sh = max(2, S // 40)
    d.text((x + sh, y + sh), 'KI', font=font, fill=(0, 0, 0, 150))
    d.text((x, y), 'KI', font=font, fill=(255, 255, 255, 255))
    if tag:
        f2 = ImageFont.truetype(a.font, int(S * 0.17)); l2, t2, w2, h2 = text_box(d, 'NX', f2)
        pw, ph = w2 + S * 0.12, h2 + S * 0.07; px, py = (S - pw) / 2, S * 0.70
        d.rounded_rectangle((px, py, px + pw, py + ph), radius=ph / 2, fill=(0x12, 0x0e, 0x1c, 235))
        d.text((px + (pw - w2) / 2 - l2, py + (ph - h2) / 2 - t2), 'NX', font=f2, fill=(0xf0, 0xa0, 0x30, 255))
    return im.resize((n, n), Image.LANCZOS)

sizes = [256, 128, 64, 48, 32, 24, 16]
imgs = [draw(n) for n in sizes]
imgs[0].save(os.path.join(here, 'icon.ico'), sizes=[(n, n) for n in sizes], append_images=imgs[1:])
if a.png:
    sheet = Image.new('RGBA', (sum(sizes) + 10 * len(sizes), 256), (40, 40, 40, 255)); x = 0
    for im in imgs: sheet.paste(im, (x, 256 - im.height), im); x += im.width + 10
    sheet.save(a.png)
print('icon.ico:', os.path.getsize(os.path.join(here, 'icon.ico')), 'bytes,', ', '.join(map(str, sizes)))
