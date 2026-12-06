#!/usr/bin/env python3
"""Draws artwork/pray_for_death_panels.png: an original 16:9 frame for the
move list panels, in the spirit of the game's art (the wall of fire of the
title, the bone skull of the select screen, bone and gold frames) without any
image from it. Everything is procedural: noise, gradients and shapes.

The two frames are where runtime/panels.inc puts the panels: for a W x H
picture, side = (W - H*4/3)/2, text zone x from 12% to 88% of the side,
y from 17% to 92% of the height (see PANEL_* there).

    python3 make_artwork.py [out.png] [width height]
"""
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy.ndimage import zoom

OUT = sys.argv[1] if len(sys.argv) > 1 else "pray_for_death_panels.png"
W, H = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (2560, 1440)
SIDE = (W - H * 4 // 3) // 2
ZX0, ZX1, ZY0, ZY1 = 0.12, 0.88, 0.17, 0.92          # text zone (fractions of side / height)
rng = np.random.default_rng(1996)


def fbm(h, w, octaves=6, base=4, seed=0):
    """fractal value noise in 0..1"""
    r = np.random.default_rng(seed)
    out = np.zeros((h, w)); amp = 1.0; tot = 0
    for o in range(octaves):
        n = base * 2 ** o
        g = r.random((n + 2, int(n * w / h) + 2))
        img = zoom(g, (h / g.shape[0], w / g.shape[1]), order=3)[:h, :w]
        if img.shape != (h, w):
            img = np.pad(img, ((0, h - img.shape[0]), (0, w - img.shape[1])), mode="edge")
        out += img * amp; tot += amp; amp *= 0.5
    return out / tot


def column(flip):
    w, h = SIDE, H
    y = np.linspace(0, 1, h)[:, None]
    x = np.linspace(0, 1, w)[None, :]
    if flip:
        x = 1 - x
    # bone wall (like the great skull of the select screen), fading into
    # charred stone further down
    stone = fbm(h, w, 7, 3, seed=11 + flip)
    cracks = np.exp(-((fbm(h, w, 5, 6, seed=21 + flip) - 0.5) / 0.006) ** 2)
    base = np.stack([0.10 + 0.22 * y, 0.03 + 0.03 * y, 0.035 + 0.02 * y], -1) * (0.55 + 0.9 * stone[..., None])
    bonewall = np.array([0.80, 0.55, 0.32]) * (0.45 + 0.7 * stone[..., None]) * np.clip(1.15 - y * 2.4, 0, 1)[..., None]
    base = base + bonewall
    big = np.exp(-((fbm(h, w, 4, 3, seed=61 + flip) - 0.5) / 0.005) ** 2)
    pores = fbm(h, w, 3, 40, seed=71 + flip)
    base = base * (0.85 + 0.3 * pores[..., None]) * (1 - 0.75 * np.maximum(cracks, big))[..., None]
    # the wall of fire, rising from the bottom: tall tongues (noise stretched
    # vertically, bent sideways by a second noise)
    warp = (fbm(h, w, 4, 3, seed=51 + flip) - 0.5) * 0.25
    tongues = fbm(h, w * 3, 6, 4, seed=31 + flip)
    xi = np.clip(((x + warp) * (w * 3 - 1)).astype(int), 0, w * 3 - 1)
    tg = np.take_along_axis(tongues, np.broadcast_to(xi, (h, w)), 1)
    t = np.clip((y - 0.30) / 0.70, 0, 1)
    heat = np.clip(t ** 1.3 * 1.25 + (tg - 0.5) * 1.6 - 0.5, 0, 0.9)
    stops = np.array([[0, 0, 0], [0.22, 0.0, 0.0], [0.62, 0.06, 0.0], [0.95, 0.33, 0.02], [1.0, 0.66, 0.12], [1.0, 0.93, 0.6]])
    pos = heat * (len(stops) - 1); i0 = np.clip(pos.astype(int), 0, len(stops) - 2); f = (pos - i0)[..., None]
    fire = stops[i0] * (1 - f) + stops[i0 + 1] * f
    col = np.clip(base * (1 - heat[..., None]) + fire, 0, 1)
    # embers
    for _ in range(140):
        ex, ey = rng.integers(0, w), int(h * (0.35 + 0.65 * rng.random() ** 0.6))
        r = rng.integers(1, 3)
        col[max(0, ey - r):ey + r, max(0, ex - r):ex + r] = [1.0, 0.55 + 0.3 * rng.random(), 0.15]
    # darker towards the game and the outer edge
    edge = 1 - 0.45 * np.clip(1 - np.minimum(x, 1 - x) * 8, 0, 1)
    return col * edge[..., None] if edge.ndim == 2 else col * edge


def bone(u):
    """bone colour for a 0..1 shade"""
    return np.array([0.86, 0.80, 0.64]) * (0.35 + 0.75 * u[..., None])


def arch_mask(w, h, x0, y0, x1, y1, ss):
    """rectangle with a pointed (gothic) arch on top"""
    m = Image.new("L", (w * ss, h * ss), 0)
    d = ImageDraw.Draw(m)
    X0, Y0, X1, Y1 = x0 * ss, y0 * ss, x1 * ss, y1 * ss
    cw = X1 - X0; ah = cw * 0.42
    pts = [(X0, Y1), (X0, Y0 + ah)]
    for i in range(41):                      # two circular arcs meeting at the top
        a = i / 40
        pts.append((X0 + cw / 2 * a, Y0 + ah - ah * np.sin(a * np.pi / 2) ** 0.8))
    for i in range(41):
        a = 1 - i / 40
        pts.append((X1 - cw / 2 * a, Y0 + ah - ah * np.sin(a * np.pi / 2) ** 0.8))
    pts += [(X1, Y0 + ah), (X1, Y1)]
    d.polygon(pts, fill=255)
    return m


def skull(size):
    """a stylized bone skull with glowing eyes, RGBA, drawn at 4x and reduced"""
    ss = 4; S = size * ss
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    cx = S / 2
    # shadow / glow behind
    glow = Image.new("L", (S, S), 0); gd = ImageDraw.Draw(glow)
    gd.ellipse([S * 0.08, S * 0.05, S * 0.92, S * 0.98], fill=150)
    glow = glow.filter(ImageFilter.GaussianBlur(S * 0.06))
    im.paste((150, 20, 5, 255), (0, 0), glow)
    # cranium and jaw
    d.ellipse([S * 0.16, S * 0.06, S * 0.84, S * 0.70], fill=(222, 206, 170, 255))
    d.rounded_rectangle([S * 0.27, S * 0.52, S * 0.73, S * 0.90], radius=S * 0.08, fill=(222, 206, 170, 255))
    d.polygon([(S * 0.18, S * 0.45), (S * 0.30, S * 0.72), (S * 0.30, S * 0.50)], fill=(222, 206, 170, 255))
    d.polygon([(S * 0.82, S * 0.45), (S * 0.70, S * 0.72), (S * 0.70, S * 0.50)], fill=(222, 206, 170, 255))
    # shading: darker at the bottom and the sides
    a = np.asarray(im).astype(float)
    yy, xx = np.mgrid[0:S, 0:S] / S
    shade = 1.05 - 0.55 * np.clip((yy - 0.2), 0, 1) - 0.5 * np.abs(xx - 0.5) ** 1.5
    tex = fbm(S, S, 5, 4, seed=7)
    boneish = (a[..., 0] > 200) & (a[..., 3] > 0)
    for k in range(3):
        a[..., k] = np.where(boneish, a[..., k] * shade * (0.85 + 0.3 * tex), a[..., k])
    im = Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))
    d = ImageDraw.Draw(im)
    # eye sockets (angry, slanted) with red fire inside
    for s in (-1, 1):
        ex = cx + s * S * 0.165
        pts = [(ex - S * 0.12, S * 0.36 - s * 0 ), (ex + S * 0.12, S * 0.36), (ex + S * 0.09, S * 0.50), (ex - S * 0.09, S * 0.50)]
        if s < 0:
            pts = [(ex - S * 0.12, S * 0.37), (ex + S * 0.12, S * 0.41), (ex + S * 0.08, S * 0.52), (ex - S * 0.09, S * 0.50)]
        else:
            pts = [(ex - S * 0.12, S * 0.41), (ex + S * 0.12, S * 0.37), (ex + S * 0.09, S * 0.50), (ex - S * 0.08, S * 0.52)]
        d.polygon(pts, fill=(12, 2, 2, 255))
        d.ellipse([ex - S * 0.035, S * 0.43, ex + S * 0.035, S * 0.49], fill=(255, 70, 20, 255))
        d.ellipse([ex - S * 0.015, S * 0.445, ex + S * 0.015, S * 0.475], fill=(255, 220, 120, 255))
    # nose
    d.polygon([(cx, S * 0.53), (cx - S * 0.05, S * 0.64), (cx + S * 0.05, S * 0.64)], fill=(20, 5, 5, 255))
    # teeth
    d.rectangle([S * 0.32, S * 0.70, S * 0.68, S * 0.80], fill=(30, 10, 8, 255))
    for i in range(7):
        tx = S * 0.325 + i * S * 0.05
        d.rounded_rectangle([tx, S * 0.695, tx + S * 0.043, S * 0.785], radius=S * 0.01, fill=(235, 222, 190, 255))
    # cracks
    d.line([(cx + S * 0.05, S * 0.08), (cx + S * 0.02, S * 0.17), (cx + S * 0.07, S * 0.24)], fill=(90, 70, 50, 255), width=int(S * 0.008))
    return im.resize((size, size), Image.LANCZOS)


def build():
    img = np.zeros((H, W, 3))
    for flip, x0 in ((0, 0), (1, W - SIDE)):
        img[:, x0:x0 + SIDE] = column(flip)
    out = Image.fromarray((img * 255).astype(np.uint8)).convert("RGBA")

    ss = 3
    for x0 in (0, W - SIDE):
        zx0, zx1 = x0 + SIDE * ZX0, x0 + SIDE * ZX1
        zy0, zy1 = H * ZY0, H * ZY1
        pad = SIDE * 0.045
        fx0, fy0, fx1, fy1 = zx0 - pad, zy0 - pad - SIDE * 0.30, zx1 + pad, zy1 + pad   # frame (arch above the zone)
        outer = arch_mask(W, H, fx0 - SIDE * 0.035, fy0 - SIDE * 0.035, fx1 + SIDE * 0.035, fy1 + SIDE * 0.035, ss)
        gold = arch_mask(W, H, fx0 - SIDE * 0.012, fy0 - SIDE * 0.012, fx1 + SIDE * 0.012, fy1 + SIDE * 0.012, ss)
        inner = arch_mask(W, H, fx0, fy0, fx1, fy1, ss)
        outer, gold, inner = [m.resize((W, H), Image.LANCZOS) for m in (outer, gold, inner)]
        o, g, i = [np.asarray(m, float) / 255 for m in (outer, gold, inner)]
        a = np.asarray(out).astype(float) / 255
        # bone frame with a bevel
        bev = np.asarray(Image.fromarray((o * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(SIDE * 0.012)), float) / 255
        tex = fbm(H, W, 4, 8, seed=5)[..., None]
        k = max(1, int(SIDE * 0.008))
        light = np.clip(0.55 + (bev - np.roll(np.roll(bev, k, 0), k, 1)) * 6, 0, 1)
        bonec = bone(light) * (0.8 + 0.4 * tex)
        a[..., :3] = a[..., :3] * (1 - o[..., None]) + bonec * o[..., None]
        # gold line
        gl = np.clip(g - i, 0, 1)[..., None]
        a[..., :3] = a[..., :3] * (1 - gl) + np.array([0.86, 0.62, 0.22]) * gl
        # inside: the column seen through dark glass, a deep red glow at the bottom
        yy = np.linspace(0, 1, H)[:, None, None]
        inside = a[..., :3] * 0.22 + np.array([0.045, 0.010, 0.014]) + np.array([0.08, 0.008, 0.0]) * np.clip((yy - 0.55) / 0.45, 0, 1)
        a[..., :3] = a[..., :3] * (1 - i[..., None]) + inside * i[..., None]
        out = Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8))
        # rivets at the corners of the frame
        d = ImageDraw.Draw(out)
        for (rx, ry) in ((fx0 - SIDE * 0.02, fy1 + SIDE * 0.02), (fx1 + SIDE * 0.02, fy1 + SIDE * 0.02)):
            r = SIDE * 0.03
            d.ellipse([rx - r, ry - r, rx + r, ry + r], fill=(150, 30, 20, 255), outline=(220, 170, 80, 255), width=max(1, int(SIDE * 0.006)))
        # the skull at the top of the arch
        ks = int(SIDE * 0.36)
        sk = skull(ks)
        out.alpha_composite(sk, (int(x0 + SIDE / 2 - ks / 2), int(max(2, fy0 - SIDE * 0.035 - ks * 0.62))))
    # thin bone and gold lines along the game
    d = ImageDraw.Draw(out)
    for x in (SIDE - 1, W - SIDE):
        d.line([(x, 0), (x, H)], fill=(200, 150, 60, 255), width=max(1, W // 1280))
    out.convert("RGB").save(OUT, optimize=True)
    print("wrote", OUT, W, H, "side", SIDE)


build()
