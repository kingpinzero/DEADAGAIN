"""Control-flow recovery for PRAY.EXE.

Recursive descent from the entry point, call targets, and code pointers found
through LE fixups.  Produces a list of functions, each a set of instructions
plus resolved jump tables.
"""
import struct, sys, collections
sys.path.insert(0, __file__.rsplit('/', 1)[0])
from le import LE
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
from capstone import x86 as X

COND_JUMPS = {'je','jne','jb','jae','jbe','ja','jl','jge','jle','jg','js','jns',
              'jo','jno','jp','jnp','jecxz','jcxz','loop','loope','loopne'}

class Insn:
    __slots__ = ('addr','size','mn','ops','raw','fix','cs','prefixes','succ','term')

class Program:
    def __init__(self, path, extra_entries=(), skip=(), cjumps=None):
        self.cjumps = cjumps or {}
        self.cjump_sites = {}       # jmp addr -> (reg, base, stride, count)
        self.le = le = LE(path)
        self.lo, self.img = le.image()
        c = le.objects[0]
        self.code_lo, self.code_hi = c['base'], c['base'] + c['size']
        self.fix = {s: (t, tgt, tobj) for s, t, tgt, tobj in le.fixups}
        self.md = Cs(CS_ARCH_X86, CS_MODE_32); self.md.detail = True
        self.cache = {}
        self.table_bases = set()
        self.skip = set(skip)
        self.jtables = {}            # jmp insn addr -> [targets]
        self.discover(extra_entries)

    def rd32(self, a): return struct.unpack_from('<I', self.img, a - self.lo)[0]
    def in_code(self, a): return self.code_lo <= a < self.code_hi

    def decode(self, a):
        if a in self.cache: return self.cache[a]
        b = bytes(self.img[a - self.lo: a - self.lo + 16])
        ins = next(self.md.disasm(b, a, 1), None)
        if ins is None: self.cache[a] = None; return None
        i = Insn(); i.addr = a; i.size = ins.size; i.mn = ins.mnemonic
        i.raw = ins; i.ops = ins.operands
        if i.mn.startswith('notrack '): i.mn = i.mn[8:]
        i.prefixes = [p for p in ins.prefix if p]
        i.fix = {s - a: self.fix[s] for s in range(a, a + ins.size) if s in self.fix}
        i.term = False
        self.cache[a] = i
        return i

    def jump_table(self, ins):
        """jmp dword ptr [reg*4 + table]  -> list of targets (from fixups)."""
        op = ins.ops[0]
        if op.type != X.X86_OP_MEM or op.mem.base != 0 or op.mem.scale != 4: return None
        t = op.mem.disp & 0xffffffff
        if (ins.raw.disp_offset not in ins.fix): return None
        out = []
        limit = self.table_bound(ins)
        while t in self.fix and self.in_code(self.fix[t][1]):
            out.append(self.fix[t][1]); t += 4
            if limit is not None and len(out) >= limit: break
        self.table_bases.add(op.mem.disp & 0xffffffff)
        return out or None

    def computed_jump(self, ins):
        """jmp reg, where reg was just set to A(base) + n*stride for an annotated base."""
        op = ins.ops[0]
        if op.type != X.X86_OP_REG or not self.cjumps: return None
        a = ins.addr
        for back in range(1, 16):
            j = self.cache.get(a - back)
            if j is None or j.addr + j.size != a: continue
            if j.mn == 'add' and j.ops[0].type == X.X86_OP_REG and j.ops[0].reg == op.reg and j.raw.imm_offset in j.fix:
                base = j.fix[j.raw.imm_offset][1]
                if base in self.cjumps:
                    stride, count = self.cjumps[base]
                    return (op.reg, base, stride, count)
            a = j.addr
        return None

    def table_bound(self, ins):
        """Find 'cmp idx, N / ja default' shortly before an indirect jmp."""
        idx = ins.ops[0].mem.index
        a = ins.addr
        for back in range(1, 40):
            j = self.cache.get(a - back)
            if j is None or j.addr + j.size not in (a, ) and back > 0:
                if j is None: continue
            if j.mn == 'cmp' and j.ops[0].type == X.X86_OP_REG and j.ops[1].type == X.X86_OP_IMM:
                if j.ops[0].reg == idx or j.raw.reg_name(j.ops[0].reg)[-2:] == ins.raw.reg_name(idx)[-2:]:
                    return (j.ops[1].imm & 0xffffffff) + 1
        return None

    def succs(self, i):
        """Return (intra-function successors, call targets, is_terminator)."""
        mn = i.mn; nxt = i.addr + i.size
        if mn in ('ret', 'retf', 'iretd', 'iret', 'hlt'): return [], [], True
        if mn == 'call':
            op = i.ops[0]
            if op.type == X.X86_OP_IMM: return [nxt], [op.imm & 0xffffffff], False
            return [nxt], [], False
        if mn in ('jmp',):
            op = i.ops[0]
            if op.type == X.X86_OP_IMM: return [op.imm & 0xffffffff], [], True
            jt = self.jump_table(i)
            if jt: self.jtables[i.addr] = jt; return list(dict.fromkeys(jt)), [], True
            cj = self.computed_jump(i)
            if cj:
                reg, base, stride, count = cj
                self.cjump_sites[i.addr] = cj
                return [base + k * stride for k in range(count + 1)], [], True
            return [], [], True   # indirect tail jump
        if mn in COND_JUMPS:
            return [i.ops[0].imm & 0xffffffff, nxt], [], False
        if mn in ('ljmp', 'lcall'): return ([nxt] if mn == 'lcall' else []), [], mn == 'ljmp'
        return [nxt], [], False

    def code_ptrs(self):
        """Code addresses referenced by fixups (function pointer candidates)."""
        return sorted({tgt for s, (t, tgt, tobj) in self.fix.items() if tobj == 1})

    def explore(self, entry, stops=()):
        """Collect instructions reachable from entry without following calls."""
        seen = {}; work = [entry]; calls = set(); bad = []
        while work:
            a = work.pop()
            while a not in seen:
                if a != entry and a in stops: break
                if not self.in_code(a): bad.append(a); break
                i = self.decode(a)
                if i is None or i.mn in ('.byte',): bad.append(a); break
                seen[a] = i
                s, c, term = self.succs(i)
                calls.update(c)
                if i.mn in COND_JUMPS or (i.mn == 'jmp' and len(s) > 1): work.extend(s); break
                if term:
                    work.extend(s); break
                a = s[0] if s else None
                if a is None: break
        return seen, calls, bad

    def discover(self, extra):
        entries = {self.le.entry} | set(extra)
        self.called = set(entries)
        work = list(entries)
        self.funcs = {}
        while work:
            e = work.pop()
            if e in self.funcs or e in self.skip: continue
            body, calls, bad = self.explore(e)
            self.funcs[e] = dict(body=body, bad=bad)
            for c in calls:
                if c not in self.funcs and self.in_code(c): work.append(c)
            self.called.update(calls)
        # code pointers from fixups that are not jump-table entries: treat as entries
        jt_targets = {t for v in self.jtables.values() for t in v}
        self.ptr_entries = set()
        for p in self.code_ptrs():
            if p in jt_targets or p in self.table_bases: continue
            self.ptr_entries.add(p)
        changed = True
        while changed:
            changed = False
            work = [p for p in self.ptr_entries if p not in self.funcs and p not in self.skip]
            while work:
                e = work.pop()
                if e in self.funcs: continue
                body, calls, bad = self.explore(e)
                self.funcs[e] = dict(body=body, bad=bad); changed = True
                for c in calls:
                    if c not in self.funcs and self.in_code(c): work.append(c)
        # direct jumps landing on another function's entry become tail calls;
        # re-explore bodies so they stop at function boundaries
        for b in self.table_bases:
            if b in self.funcs and b not in self.called: del self.funcs[b]
        self.entries = set(self.funcs)
        for e in list(self.funcs):
            body, calls, bad = self.explore(e, self.entries)
            self.funcs[e] = dict(body=body, bad=bad)

if __name__ == '__main__':
    p = Program(sys.argv[1])
    n = sum(len(f['body']) for f in p.funcs.values())
    print('functions', len(p.funcs), 'insns', n, 'jtables', len(p.jtables))
    bad = [(hex(e), [hex(b) for b in f['bad']]) for e, f in p.funcs.items() if f['bad']]
    print('bad', len(bad), bad[:20])
    mn = collections.Counter(i.mn for f in p.funcs.values() for i in f['body'].values())
    print(sorted(mn.items(), key=lambda x: -x[1]))
    covered = set()
    for f in p.funcs.values():
        for a, i in f['body'].items(): covered.update(range(a, a + i.size))
    print('code bytes covered %d / %d' % (len(covered), p.code_hi - p.code_lo))
