#!/usr/bin/env python3
"""Draws the program icon of Pray for Death: Dead Again, in the style of the
settings menu and the panel artwork: a bone skull with burning red eyes over a
wall of fire, inside a charred tile with a bone rim. Original and procedural
(no image from the game).

    python3 make_icon.py <outdir>

writes <outdir>/pfd.ico (16, 24, 32, 48, 64, 128, 256) and <outdir>/pfd_icon.png
(256x256, used for the SDL window icon). Small sizes get a simplified drawing
(bigger skull, no fire detail, thicker outline) so they stay readable.
"""
import os
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy.ndimage import zoom

OUTDIR = sys.argv[1] if len(sys.argv) > 1 else "."
BONE = (226, 211, 176)


def fbm(h, w, octaves=5, base=4, seed=0):
    r = np.random.default_rng(seed)
    out = np.zeros((h, w)); amp = 1.0; tot = 0
    for o in range(octaves):
        n = base * 2 ** o
        g = r.random((n + 2, n + 2))
        img = zoom(g, (h / g.shape[0], w / g.shape[1]), order=3)[:h, :w]
        if img.shape != (h, w):
            img = np.pad(img, ((0, h - img.shape[0]), (0, w - img.shape[1])), mode="edge")
        out += img * amp; tot += amp; amp *= 0.5
    return out / tot


def tile(S, detail):
    """charred background with fire rising from the bottom, RGB float 0..1"""
    y = np.linspace(0, 1, S)[:, None]
    x = np.linspace(0, 1, S)[None, :]
    base = np.stack([0.16 + 0.10 * y + 0 * x, 0.025 + 0 * x + 0 * y, 0.02 + 0 * x + 0 * y], -1)
    if detail:
        base = base * (0.6 + 0.8 * fbm(S, S, 6, 3, seed=5)[..., None])
    warp = (fbm(S, S, 4, 3, seed=8) - 0.5) * 0.30
    tongues = fbm(S, S * 3, 6, 4, seed=9)
    xi = np.clip(((x + warp) * (S * 3 - 1)).astype(int), 0, S * 3 - 1)
    tg = np.take_along_axis(tongues, np.broadcast_to(xi, (S, S)), 1)
    t = np.clip((y - 0.25) / 0.75, 0, 1)
    heat = np.clip(t ** 1.2 * 1.35 + (tg - 0.5) * (1.7 if detail else 0.8) - 0.45, 0, 0.95)
    stops = np.array([[0, 0, 0], [0.25, 0.0, 0.0], [0.66, 0.07, 0.0], [0.97, 0.36, 0.03], [1.0, 0.70, 0.15], [1.0, 0.94, 0.62]])
    pos = heat * (len(stops) - 1); i0 = np.clip(pos.astype(int), 0, len(stops) - 2); f = (pos - i0)[..., None]
    fire = stops[i0] * (1 - f) + stops[i0 + 1] * f
    col = np.clip(base * (1 - heat[..., None]) + fire, 0, 1)
    # dark vignette so the skull stands out
    d = np.sqrt((x - 0.5) ** 2 + (y - 0.45) ** 2)
    return col * np.clip(1.15 - d * 0.9, 0.4, 1)[..., None]


def skull_layer(S, cx, cy, r, detail):
    """the skull, RGBA at S x S; r = half width of the cranium"""
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    ol = max(2, int(r * (0.07 if detail else 0.12)))           # dark outline width
    dark = (14, 3, 2, 255)

    def shape(dr, grow, fill):
        g = grow
        dr.ellipse([cx - r - g, cy - r * 1.02 - g, cx + r + g, cy + r * 0.92 + g], fill=fill)          # cranium
        dr.polygon([(cx - r * 0.98 - g, cy + r * 0.05), (cx - r * 0.62 - g, cy + r * 0.95 + g),
                    (cx - r * 0.40, cy + r * 0.40)], fill=fill)                                         # cheeks
        dr.polygon([(cx + r * 0.98 + g, cy + r * 0.05), (cx + r * 0.62 + g, cy + r * 0.95 + g),
                    (cx + r * 0.40, cy + r * 0.40)], fill=fill)
        dr.rounded_rectangle([cx - r * 0.62 - g, cy + r * 0.45, cx + r * 0.62 + g, cy + r * 1.38 + g],
                             radius=r * 0.22, fill=fill)                                                # jaw

    # red glow behind the skull
    glow = Image.new("L", (S, S), 0); gd = ImageDraw.Draw(glow)
    shape(gd, r * 0.18, 255)
    glow = glow.filter(ImageFilter.GaussianBlur(r * 0.22))
    gl = Image.new("RGBA", (S, S), (255, 40, 10, 0)); gl.putalpha(glow.point(lambda v: v * 0.85))
    im = Image.alpha_composite(im, gl)
    d = ImageDraw.Draw(im)
    shape(d, ol, dark)
    shape(d, 0, BONE + (255,))

    # bone shading: lit from the top left, darker towards the jaw
    a = np.asarray(im).astype(float)
    yy, xx = np.mgrid[0:S, 0:S].astype(float)
    u = (xx - cx) / r; v = (yy - cy) / r
    shade = 1.08 - 0.22 * np.clip(v, 0, 2) - 0.25 * np.clip(np.abs(u) - 0.3, 0, 1) - 0.10 * u
    if detail:
        shade *= 0.88 + 0.24 * fbm(S, S, 5, 5, seed=3)
    isbone = (np.abs(a[..., 0] - BONE[0]) < 2) & (np.abs(a[..., 1] - BONE[1]) < 2)
    for k in range(3):
        a[..., k] = np.where(isbone, a[..., k] * shade, a[..., k])
    im = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
    d = ImageDraw.Draw(im)

    # angry slanted eye sockets with fire inside
    for s in (-1, 1):
        ex = cx + s * r * 0.40
        inner, outer = ex - s * r * 0.30, ex + s * r * 0.30
        pts = [(inner, cy + r * 0.02), (outer, cy - r * 0.12), (outer - s * r * 0.04, cy + r * 0.30), (inner + s * r * 0.04, cy + r * 0.36)]
        d.polygon(pts, fill=dark)
        ey = cy + r * 0.15
        er = r * (0.12 if detail else 0.15)
        eg = Image.new("L", (S, S), 0); ImageDraw.Draw(eg).ellipse([ex - er * 2.2, ey - er * 1.8, ex + er * 2.2, ey + er * 1.8], fill=255)
        eg = eg.filter(ImageFilter.GaussianBlur(er * 0.9))
        el = Image.new("RGBA", (S, S), (255, 50, 15, 0)); el.putalpha(eg.point(lambda v: v * 0.9))
        im = Image.alpha_composite(im, el); d = ImageDraw.Draw(im)
        d.ellipse([ex - er, ey - er * 0.8, ex + er, ey + er * 0.8], fill=(255, 70, 20, 255))
        d.ellipse([ex - er * 0.45, ey - er * 0.38, ex + er * 0.45, ey + er * 0.38], fill=(255, 225, 130, 255))
    # nose
    d.polygon([(cx, cy + r * 0.42), (cx - r * 0.13, cy + r * 0.68), (cx + r * 0.13, cy + r * 0.68)], fill=dark)
    # teeth
    top, bot = cy + r * 0.82, cy + r * 1.14
    d.rectangle([cx - r * 0.50, top, cx + r * 0.50, bot], fill=dark)
    n = 6 if detail else 4
    gap = r * (0.035 if detail else 0.08)
    w = (r * 1.0 - gap * (n - 1)) / n
    for i in range(n):
        tx = cx - r * 0.50 + i * (w + gap)
        d.rounded_rectangle([tx, top + gap * 0.3, tx + w, bot - gap * 0.6], radius=w * 0.25, fill=(238, 226, 196, 255))
    if detail:
        lw = max(2, int(r * 0.025))
        d.line([(cx + r * 0.15, cy - r * 1.0), (cx + r * 0.05, cy - r * 0.70), (cx + r * 0.22, cy - r * 0.50), (cx + r * 0.16, cy - r * 0.32)],
               fill=(95, 70, 50, 255), width=lw)
        d.line([(cx - r * 0.55, cy - r * 0.78), (cx - r * 0.42, cy - r * 0.60)], fill=(95, 70, 50, 255), width=lw)
    return im


def draw(size):
    detail = size >= 48
    ss = 1024 // size if size < 1024 else 1
    S = size * ss
    # rounded tile with a bone rim and a thin blood line inside
    rad = S * 0.20
    mask = Image.new("L", (S, S), 0); ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=rad, fill=255)
    bg = Image.fromarray((tile(S, detail) * 255).astype(np.uint8)).convert("RGBA")
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    im.paste(bg, (0, 0), mask)
    d = ImageDraw.Draw(im)
    rim = S * (0.035 if detail else 0.06)
    d.rounded_rectangle([rim / 2, rim / 2, S - 1 - rim / 2, S - 1 - rim / 2], radius=rad - rim / 2, outline=BONE + (255,), width=int(rim))
    if detail:
        b = rim * 1.25
        d.rounded_rectangle([b, b, S - 1 - b, S - 1 - b], radius=rad - b, outline=(140, 18, 12, 255), width=max(2, int(rim * 0.3)))
    r = S * (0.30 if detail else 0.33)
    sk = skull_layer(S, S / 2, S * (0.42 if detail else 0.40), r, detail)
    sk.putalpha(Image.fromarray(np.minimum(np.asarray(sk)[..., 3], np.asarray(mask))))
    im = Image.alpha_composite(im, sk)
    return im.resize((size, size), Image.LANCZOS)


def main():
    os.makedirs(OUTDIR, exist_ok=True)
    sizes = [256, 128, 64, 48, 32, 24, 16]
    imgs = {s: draw(s) for s in sizes}
    imgs[256].save(os.path.join(OUTDIR, "pfd_icon.png"))
    # Pillow's ICO writer resizes from the first image; write each size ourselves
    # so the small ones keep their simplified drawing.
    import io, struct
    entries = []
    for s in sizes:
        b = io.BytesIO(); imgs[s].save(b, "PNG"); entries.append((s, b.getvalue()))
    hdr = struct.pack("<HHH", 0, 1, len(entries))
    off = 6 + 16 * len(entries); dirs = b""; data = b""
    for s, png in entries:
        dirs += struct.pack("<BBBBHHII", s % 256, s % 256, 0, 0, 1, 32, len(png), off + len(data))
        data += png
    with open(os.path.join(OUTDIR, "pfd.ico"), "wb") as f:
        f.write(hdr + dirs + data)
    # preview sheet
    sheet = Image.new("RGBA", (256 + 128 + 64 + 48 + 32 + 24 + 16 + 80, 256), (40, 40, 44, 255))
    x = 0
    for s in sizes:
        sheet.alpha_composite(imgs[s], (x, 256 - s)); x += s + 10
    sheet.save(os.path.join(OUTDIR, "preview.png"))
    print("wrote", OUTDIR)


main()
