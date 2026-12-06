#!/usr/bin/env python3
"""hd_sprites.py - make HD replacement sprites from a sprite dump.

1. Play with PFD_DUMP_SPRITES=<dump folder> set: every sprite the game draws
   is saved once (<fp>.idx, plus a .tga to look at).
2. python3 tools/hd_sprites.py <dump folder> <game folder>/hd [--upscaler CMD]
3. Start the game: the sprites found in "hd" replace the originals
   (F1 > Remaster > HD sprites).

The upscaler is any program that makes a picture 4x larger. Without one, the
built-in Scale4x is used (sharp, exact colours; a preview more than a remaster).
For real HD use an AI upscaler, e.g. Real-ESRGAN (realesrgan-ncnn-vulkan):

  --upscaler "realesrgan-ncnn-vulkan -i {in} -o {out} -s 4 -n realesrgan-x4plus-anime"

{in} and {out} are PNG files (RGBA). The result is brought back to the
sprite's own colours, so that the game can still fade, flash and light it:
the HD files store colour indices, not RGB.

Output, per sprite: <fp>.png (4x) and <fp>_ref.png (1x), grey = colour index,
alpha = shape; index.txt lists them. The HD files are made from your copy of
the game: keep them for yourself.
"""
import argparse, os, shlex, struct, subprocess, sys, tempfile
import numpy as np
from PIL import Image

SCALE = 4


def read_idx(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"PFDI":
        raise ValueError("not a sprite dump")
    w, h = struct.unpack_from("<hh", data, 4)
    n = w * h
    idx = np.frombuffer(data, np.uint8, n, 8).reshape(h, w)
    alpha = np.frombuffer(data, np.uint8, n, 8 + n).reshape(h, w)
    pal = np.frombuffer(data, np.uint8, 768, 8 + 2 * n).reshape(256, 3)
    return idx, alpha, pal


def scale2x(a):
    """EPX / Scale2x on any 2-D array (values compared for equality)."""
    p = np.pad(a, 1, mode="edge")
    B, D, F, H = p[:-2, 1:-1], p[1:-1, :-2], p[1:-1, 2:], p[2:, 1:-1]
    E = a
    e0 = np.where((D == B) & (B != F) & (D != H), D, E)
    e1 = np.where((B == F) & (B != D) & (F != H), F, E)
    e2 = np.where((D == H) & (D != B) & (H != F), D, E)
    e3 = np.where((H == F) & (D != H) & (B != F), F, E)
    out = np.empty((a.shape[0] * 2, a.shape[1] * 2), a.dtype)
    out[0::2, 0::2], out[0::2, 1::2], out[1::2, 0::2], out[1::2, 1::2] = e0, e1, e2, e3
    return out


def builtin_upscale(idx, alpha):
    # transparent pixels get a value of their own so that edges are kept
    v = idx.astype(np.int16)
    v[alpha == 0] = -1
    v = scale2x(scale2x(v))
    return np.where(v < 0, 0, v).astype(np.uint8), np.where(v < 0, 0, 255).astype(np.uint8)


def quantize(rgb, a, colours, pal):
    """nearest of the sprite's own colours for every opaque pixel"""
    cols = pal[colours].astype(np.int32)                       # (k, 3)
    flat = rgb.reshape(-1, 3).astype(np.int32)
    out = np.empty(flat.shape[0], np.uint8)
    for i in range(0, flat.shape[0], 65536):
        chunk = flat[i:i + 65536]
        d = ((chunk[:, None, :] - cols[None, :, :]) ** 2).sum(2)
        out[i:i + 65536] = colours[d.argmin(1)]
    idx = out.reshape(a.shape)
    alpha = np.where(a >= 128, 255, 0).astype(np.uint8)
    return idx, alpha


def external_upscale(cmd, idx, alpha, pal, tmp):
    rgba = np.dstack([pal[idx], alpha]).astype(np.uint8)
    src, dst = os.path.join(tmp, "in.png"), os.path.join(tmp, "out.png")
    Image.fromarray(rgba, "RGBA").save(src)
    if os.path.exists(dst):
        os.remove(dst)
    args = [a.replace("{in}", src).replace("{out}", dst) for a in shlex.split(cmd)]
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    big = Image.open(dst).convert("RGBA")
    h, w = idx.shape
    if big.size != (w * SCALE, h * SCALE):
        big = big.resize((w * SCALE, h * SCALE), Image.LANCZOS)
    big = np.asarray(big)
    colours = np.unique(idx[alpha > 0])
    if colours.size == 0:
        colours = np.array([0], np.uint8)
    return quantize(big[:, :, :3], big[:, :, 3], colours, pal)


def save_la(path, idx, alpha):
    Image.fromarray(np.dstack([idx, alpha]), "LA").save(path, optimize=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dump", help="folder written with PFD_DUMP_SPRITES")
    ap.add_argument("out", help="output folder: <game folder>/hd")
    ap.add_argument("--upscaler", help="command making a PNG 4x larger, with {in} and {out}")
    ap.add_argument("--force", action="store_true", help="redo sprites that already have an HD version")
    ap.add_argument("--min-size", type=int, default=8, help="skip sprites smaller than this (default 8)")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    files = sorted(f for f in os.listdir(args.dump) if f.endswith(".idx"))
    if not files:
        sys.exit("no .idx files in %s (play with PFD_DUMP_SPRITES set first)" % args.dump)
    done = 0
    with tempfile.TemporaryDirectory() as tmp:
        for n, name in enumerate(files, 1):
            fp = name[:-4]
            hd_path = os.path.join(args.out, fp + ".png")
            if os.path.exists(hd_path) and not args.force:
                continue
            idx, alpha, pal = read_idx(os.path.join(args.dump, name))
            if min(idx.shape) < args.min_size or not alpha.any():
                continue
            if args.upscaler:
                big_idx, big_alpha = external_upscale(args.upscaler, idx, alpha, pal, tmp)
            else:
                big_idx, big_alpha = builtin_upscale(idx, alpha)
            save_la(hd_path, big_idx, big_alpha)
            save_la(os.path.join(args.out, fp + "_ref.png"), idx, alpha)
            done += 1
            print("\r%d/%d" % (n, len(files)), end="", flush=True)
    names = sorted(f[:-4] for f in os.listdir(args.out) if f.endswith(".png") and not f.endswith("_ref.png"))
    with open(os.path.join(args.out, "index.txt"), "w") as f:
        f.write("\n".join(names) + "\n")
    print("\n%d new HD sprites, %d in total in %s" % (done, len(names), args.out))


if __name__ == "__main__":
    main()
