"""LE (Linear Executable) loader for DOS/4GW executables."""
import struct

class LE:
    def __init__(self, path):
        d = self.data = open(path, 'rb').read()
        o = self.hdr = struct.unpack_from('<I', d, 0x3c)[0]
        assert d[o:o+2] == b'LE'
        g = lambda x: struct.unpack_from('<I', d, o + x)[0]
        self.page_size = g(0x28); self.last_page = g(0x2c); self.npages = g(0x14)
        self.eip_obj, self.eip = g(0x18), g(0x1c)
        self.esp_obj, self.esp = g(0x20), g(0x24)
        nobj = g(0x44); ot = o + g(0x40); opt = o + g(0x48)
        fpt = o + g(0x68); frt = o + g(0x6c); dpo = g(0x80)
        self.objects = []
        for i in range(nobj):
            vs, base, flags, pmi, pc, _ = struct.unpack_from('<6I', d, ot + i*24)
            self.objects.append(dict(n=i+1, size=vs, base=base, flags=flags, pmi=pmi, pc=pc))
        def page_entry(p):  # 1-based
            b = d[opt + (p-1)*4: opt + p*4]
            return (b[0] << 16) | (b[1] << 8) | b[2], b[3]
        fixpage = [g2 for g2 in struct.unpack_from('<%dI' % (self.npages+1), d, fpt)]
        self.fixups = []  # (src_linear, kind, target_linear)
        self.mem = {}
        for ob in self.objects:
            buf = bytearray(ob['size'] + 0x1000)
            for k in range(ob['pc']):
                p = ob['pmi'] + k
                pn, fl = page_entry(p)
                size = self.last_page if p == self.npages else self.page_size
                if fl == 0:
                    off = dpo + (pn-1)*self.page_size
                    buf[k*self.page_size:k*self.page_size+size] = d[off:off+size]
                # fixups for this page
                pos, end = frt + fixpage[p-1], frt + fixpage[p]
                while pos < end:
                    src, flg = d[pos], d[pos+1]; pos += 2
                    if src & 0x20:
                        cnt = d[pos]; pos += 1; srcoffs = None
                    else:
                        srcoffs = struct.unpack_from('<h', d, pos)[0]; pos += 2
                    ttype = flg & 3
                    assert ttype == 0, 'only internal fixups supported (%x)' % flg
                    if flg & 0x40: tobj = struct.unpack_from('<H', d, pos)[0]; pos += 2
                    else: tobj = d[pos]; pos += 1
                    stype = src & 0xf
                    if stype == 2:  # 16-bit selector
                        toff = 0
                    elif flg & 0x10:
                        toff = struct.unpack_from('<I', d, pos)[0]; pos += 4
                    else:
                        toff = struct.unpack_from('<H', d, pos)[0]; pos += 2
                    if src & 0x20:
                        srcoffs = list(struct.unpack_from('<%dh' % cnt, d, pos)); pos += 2*cnt
                    else:
                        srcoffs = [srcoffs]
                    tgt = (self.objects[tobj-1]['base'] + toff) & 0xffffffff
                    for so in srcoffs:
                        s = ob['base'] + k*self.page_size + so
                        self.fixups.append((s, stype, tgt, tobj))
            self.mem[ob['n']] = buf[:max(ob['size'], ob['pc']*self.page_size)]
        self.entry = self.objects[self.eip_obj-1]['base'] + self.eip
        self.stack = self.objects[self.esp_obj-1]['base'] + self.esp

    def image(self):
        """Flat image with fixups applied (objects at their preferred bases)."""
        lo = min(o['base'] for o in self.objects)
        hi = max(o['base'] + max(o['size'], o['pc']*self.page_size) for o in self.objects)
        img = bytearray(hi - lo)
        for o in self.objects:
            m = self.mem[o['n']]; img[o['base']-lo:o['base']-lo+len(m)] = m
        for s, t, tgt, _ in self.fixups:
            if t == 7:  # 32-bit offset
                struct.pack_into('<I', img, s-lo, tgt)
            elif t == 8:  # 32-bit self-relative
                struct.pack_into('<I', img, s-lo, (tgt - (s+4)) & 0xffffffff)
            elif t == 5:
                struct.pack_into('<H', img, s-lo, tgt & 0xffff)
        return lo, img

if __name__ == '__main__':
    import sys, collections
    le = LE(sys.argv[1])
    for o in le.objects: print(o)
    print('entry %x stack %x fixups %d' % (le.entry, le.stack, len(le.fixups)))
    print(collections.Counter((f[1], f[3]) for f in le.fixups))
