#!/usr/bin/env python3
"""Ports the symbol database from PRAY.EXE 1.0 to another build of the game
(the official 1.1, the one sold by GOG and Steam).

    python3 port_sym.py <PRAY.EXE 1.0> <other PRAY.EXE> <out.sym> [<out.map>]

Both executables are analysed (analyze.Program). Every function gets a
signature: its instruction bytes with relocated fields and call/jump
displacements masked. Functions with the same unique signature in both builds
are the same function; the ones left over between two matched neighbours are
paired by their order (that is where the 1.1 changes are). Corresponding
fixups of identical functions then give the address correspondence of the
data, kept as segments with a constant delta.

out.sym is pray.sym with the addresses moved (comments kept). out.map lists the
segments, "<start 1.0> <end 1.0> <delta>" per line, for code and data: the
runtime uses it (through the generated game_version.c) to find, in the other
build, the variables it reads directly.
"""
import sys, os, re, hashlib, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import recomp
from analyze import Program

def masked(prog, i):
    b = bytearray(i.raw.bytes)
    for off in i.fix:                       # relocated dword
        b[off:off + 4] = b'\0\0\0\0'
    op0 = b[0]
    if i.mn in ('call', 'jmp') and i.ops and i.ops[0].type == 2:   # imm: rel target
        if op0 in (0xe8, 0xe9): b[1:5] = b'\0\0\0\0'
        elif op0 == 0xeb: b[1] = 0
    return bytes(b)

def signature(prog, e):
    body = prog.funcs[e]['body']
    h = hashlib.sha1()
    for a in sorted(body):
        i = body[a]
        h.update(b'%d:' % (a - e)); h.update(masked(prog, i))
    return h.hexdigest()

def callees(prog, e):
    out = []
    for a in sorted(prog.funcs[e]['body']):
        i = prog.funcs[e]['body'][a]
        if i.mn == 'call' and i.ops and i.ops[0].type == 2: out.append(i.ops[0].imm & 0xffffffff)
    return out

def match(p0, p1):
    s0 = {e: signature(p0, e) for e in p0.funcs}
    s1 = {e: signature(p1, e) for e in p1.funcs}
    c0 = collections.Counter(s0.values()); c1 = collections.Counter(s1.values())
    inv1 = {s: e for e, s in s1.items() if c1[s] == 1}
    m = {e: inv1[s] for e, s in s0.items() if c0[s] == 1 and s in inv1}
    same = set(m)
    # propagate through calls of identical functions (same order of calls)
    changed = True
    while changed:
        changed = False
        for e0, e1 in list(m.items()):
            if e0 not in same: continue
            for a, b in zip(callees(p0, e0), callees(p1, e1)):
                if a in p0.funcs and b in p1.funcs and a not in m and b not in m.values():
                    m[a] = b; changed = True
    # leftovers between matched neighbours, in order
    f0 = sorted(p0.funcs); f1 = sorted(p1.funcs)
    anchors = sorted(m.items())
    taken = set(m.values())
    for (a0, a1), (b0, b1) in zip(anchors, anchors[1:]):
        g0 = [e for e in f0 if a0 < e < b0 and e not in m]
        g1 = [e for e in f1 if a1 < e < b1 and e not in taken]
        if g0 and len(g0) == len(g1):
            for x, y in zip(g0, g1): m[x] = y; taken.add(y)
    return m, same

def data_pairs(p0, p1, m, same):
    pairs = collections.Counter()
    for e0 in same:
        e1 = m[e0]
        b0 = p0.funcs[e0]['body']; b1 = p1.funcs[e1]['body']
        for a in b0:
            i0 = b0[a]; i1 = b1.get(a - e0 + e1)
            if i1 is None: continue
            for off, (t, tgt0, tobj) in i0.fix.items():
                if off in i1.fix:
                    pairs[(tgt0, i1.fix[off][1])] += 1
    return pairs

def segments(pairs):
    """[(start0, delta)] sorted, from (addr0, addr1) pairs; keeps the delta of
    the majority where pairs disagree."""
    by = collections.defaultdict(collections.Counter)
    for (a, b), n in pairs.items(): by[a][b - a] += n
    pts = sorted((a, c.most_common(1)[0][0]) for a, c in by.items())
    seg = []
    for a, d in pts:
        if not seg or seg[-1][1] != d: seg.append((a, d))
    return seg

def lookup(seg, a):
    lo, hi = 0, len(seg) - 1; best = None
    while lo <= hi:
        mid = (lo + hi) // 2
        if seg[mid][0] <= a: best = seg[mid]; lo = mid + 1
        else: hi = mid - 1
    return None if best is None else a + best[1]

def main():
    exe0, exe1, out_sym = sys.argv[1:4]
    out_map = sys.argv[4] if len(sys.argv) > 4 else None
    symp = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'symbols', 'pray.sym')
    recomp.load_symbols(symp)
    cj0 = dict(recomp.CJUMPS)
    p0 = Program(exe0, cjumps=cj0)
    p1 = Program(exe1)                     # first pass, no computed jumps known yet
    m, same = match(p0, p1)
    pairs = data_pairs(p0, p1, m, same)
    # code addresses inside matched functions map by the function's delta
    for e0, e1 in m.items():
        pairs[(e0, e1)] += 100
    seg = segments(pairs)
    cj1 = {lookup(seg, a): v for a, v in cj0.items()}
    p1 = Program(exe1, cjumps=cj1)         # second pass with the computed jumps
    m, same = match(p0, p1)
    pairs = data_pairs(p0, p1, m, same)
    for e0, e1 in m.items(): pairs[(e0, e1)] += 100
    seg = segments(pairs)
    print('functions 1.0 %d, other %d, matched %d (identical %d)' % (len(p0.funcs), len(p1.funcs), len(m), len(same)))
    print('address segments', len(seg))

    def move(kind, a):
        if kind in ('func', 'hle', 'hook', 'idle', 'cjump'):
            if kind in ('func', 'hle', 'hook') and a in m: return m[a], 'func'
            # a point inside a function (idle loop, computed jump): through its function
            owner = max((e for e in p0.funcs if e <= a and a in p0.funcs[e]['body']), default=None)
            if owner is not None and owner in same: return m[owner] + (a - owner), 'inside'
        r = lookup(seg, a)
        return r, 'segment'

    out = []; problems = []
    for line in open(symp):
        mm = re.match(r'(\s*)(func|hle|hook|idle|cjump|data)(\s+)([0-9a-fA-F]+)(.*)$', line.rstrip('\n'))
        if not mm: out.append(line.rstrip('\n')); continue
        kind, a = mm.group(2), int(mm.group(4), 16)
        b, how = move(kind, a)
        if b is None: problems.append((kind, a, 'unmapped')); out.append('# UNMAPPED ' + line.rstrip('\n')); continue
        if kind in ('func', 'hle', 'hook') and how != 'func': problems.append((kind, a, 'by segment -> %x' % b))
        out.append('%s%s%s%05x%s' % (mm.group(1), kind, mm.group(3), b, mm.group(5)))
    with open(out_sym, 'w') as f:
        f.write('# Generated by tools/port_sym.py from pray.sym (PRAY.EXE 1.0) for %s\n' % os.path.basename(exe1))
        f.write('\n'.join(out) + '\n')
    if out_map:
        with open(out_map, 'w') as f:
            for k, (a, d) in enumerate(seg):
                end = seg[k + 1][0] if k + 1 < len(seg) else 0xffffffff
                f.write('%05x %05x %d\n' % (a, end, d))
    for p in problems: print('  %s %05x: %s' % (p[0], p[1], p[2]))

if __name__ == '__main__':
    main()
