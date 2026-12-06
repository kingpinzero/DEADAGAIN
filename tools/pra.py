"""Decoder for the arena background files (.PRA): one pre-rendered 320x200 view
per camera position, each compressed with a nibble code whose meaning depends on
the previous pixel (translated from the game's renderer at 0x76bb1)."""
import struct, sys

def frame_count(d):
    first = struct.unpack_from('<I', d, 0)[0]
    return first // 4

def decode(d, idx):
    off = struct.unpack_from('<I', d, idx * 4)[0]
    table = d[off:off + 0x800 + 0x800]          # context table (prev pixel -> 16 codes)
    src = off + 0x800
    out = bytearray([0x10] * 64000)            # the game clears with colour 0x10 first
    o = 0; ax = 0xffff; dx = 0xa
    nib = []
    def next_nib():
        nonlocal src, ax
        if ax == 0xffff:
            w = struct.unpack_from('<H', d, src)[0]; src += 2
            ax = (w | 0xffff0000) >> 4 & 0xffffffff
            return w & 0xf
        b = ax & 0xf; ax >>= 4
        return b
    while o < 64000:
        b = next_nib()
        if b < 0xb:
            n = b + 1
            b2 = next_nib()
            dl = d[off + (((dx - 0xa) & 0xff) << 4) + b2]
            if dl != 0xa: out[o:o + n] = bytes([dl]) * n
            dx = dl; o += n
        else:
            n = b - 0xa
            for _ in range(n):
                b2 = next_nib()
                dl = d[off + (((dx - 0xa) & 0xff) << 4) + b2]
                if dl != 0xa: out[o] = dl
                dx = dl; o += 1
    return bytes(out[:64000])

if __name__ == '__main__':
    d = open(sys.argv[1], 'rb').read()
    print('frames', frame_count(d), 'size', len(d))
