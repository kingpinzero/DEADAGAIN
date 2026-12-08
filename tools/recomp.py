"""Static recompiler: x86-32 (Watcom/DOS4GW) -> C.

Every guest function becomes a C function that works on the emulated register
file (R), the flat guest memory (MEM) and lazily-evaluated flags (FL).

Readability rules:
  * registers are named like in the original (EAX, AX, AL ...)
  * absolute addresses go through A(orig) so they stay greppable against a
    disassembler listing; names from symbols/*.sym replace them when known
  * cmp/test followed by a conditional jump becomes a plain C comparison
"""
import sys, os, collections, json, re
sys.path.insert(0, os.path.dirname(__file__))
from analyze import Program, COND_JUMPS
from capstone import x86 as X

T_REG, T_IMM, T_MEM = X.X86_OP_REG, X.X86_OP_IMM, X.X86_OP_MEM

REG32 = {'eax':'EAX','ebx':'EBX','ecx':'ECX','edx':'EDX','esi':'ESI','edi':'EDI','ebp':'EBP','esp':'ESP'}
REG16 = {'ax':'AX','bx':'BX','cx':'CX','dx':'DX','si':'SI','di':'DI','bp':'BP','sp':'SP'}
REG8 = {'al':'AL','ah':'AH','bl':'BL','bh':'BH','cl':'CL','ch':'CH','dl':'DL','dh':'DH'}
SEGS = {'es':0,'cs':1,'ss':2,'ds':3,'fs':4,'gs':5}
UT = {1:'uint8_t', 2:'uint16_t', 4:'uint32_t'}
ST = {1:'int8_t', 2:'int16_t', 4:'int32_t'}
SZ = {1:'8', 2:'16', 4:'32'}
MASK = {1:'0xff', 2:'0xffff', 4:'0xffffffff'}

class Unsupported(Exception): pass

def load_symbols(path):
    funcs, data = {}, {}
    if not os.path.exists(path): return funcs, data
    for line in open(path):
        line = line.split('#', 1)[0].strip()
        if not line: continue
        parts = line.split(None, 3)
        kind, addr, name = parts[0], int(parts[1], 16), parts[2]
        cmt = parts[3] if len(parts) > 3 else ''
        if kind in ('func', 'hle'): funcs[addr] = (name, cmt, kind == 'hle')
        elif kind == 'cjump': CJUMPS[addr] = (int(parts[2]), int(parts[3].split()[0]))
        elif kind == 'idle': IDLE.add(addr)
        elif kind == 'hook': HOOKS[addr] = name
        else: data[addr] = (name, cmt)
    return funcs, data
CJUMPS = {}
FLAG_RETURNING = set()

def find_flag_returning(prog, names, dnames):
    """Functions whose flags are read by a caller right after the call returns."""
    global FLAG_RETURNING
    FLAG_RETURNING = set(prog.funcs)          # pessimistic while analysing callers
    result = set(); indirect = False
    for e in prog.funcs:
        g = FuncGen(prog, e, names, dnames); g.liveness()
        for a, i in g.body.items():
            if i.mn != 'call': continue
            nxt = a + i.size
            if nxt in g.body and g.live_in.get(nxt):
                op = i.ops[0]
                if op.type == T_IMM: result.add(op.imm & 0xffffffff)
                else: indirect = True
    if indirect: result |= prog.ptr_entries
    # tail jumps: a flag-returning function's tail callee returns the flags too
    changed = True
    while changed:
        changed = False
        for e in list(result):
            if e not in prog.funcs: continue
            for i in prog.funcs[e]['body'].values():
                if i.mn == 'jmp' and i.ops[0].type == T_IMM:
                    t = i.ops[0].imm & 0xffffffff
                    if t in prog.funcs and t not in result: result.add(t); changed = True
    FLAG_RETURNING = result
IDLE = set()
HOOKS = {}   # addr -> native observer called on entry (runtime/remaster.c)

class FuncGen:
    def __init__(self, prog, entry, names, dnames):
        self.p = prog; self.entry = entry; self.names = names; self.dnames = dnames
        f = prog.funcs[entry]
        self.body = dict(sorted(f['body'].items()))
        self.order = list(self.body)
        self.labels = set(); self.targets = collections.Counter()
        self.writes_ds = any(i.mn in ('mov', 'pop', 'lds') and self._writes_seg(i, 'ds') for i in self.body.values())
        self.out = []; self.tmp = 0

    def _writes_seg(self, i, seg):
        if i.mn == 'lds': return seg == 'ds'
        if i.ops and i.ops[0].type == T_REG and i.raw.reg_name(i.ops[0].reg) == seg: return True
        return False

    # ---------------------------------------------------------------- naming
    def fname(self, a):
        if a in self.names: return 'g_' + self.names[a][0]
        return 'fn_%05x' % a

    def addr(self, a):
        a &= 0xffffffff
        if a in self.dnames and self.dnames[a][0]: return 'A_%s' % self.dnames[a][0]
        return 'A(0x%05x)' % a

    # ------------------------------------------------------------- operands
    def reg(self, i, r):
        n = i.raw.reg_name(r)
        for t in (REG32, REG16, REG8):
            if n in t: return t[n]
        if n in SEGS: return 'SEG[%s]' % n.upper()
        raise Unsupported('reg ' + n)

    def ea(self, i, op):
        m = op.mem; parts = []
        if m.base: parts.append(self.reg(i, m.base))
        if m.index:
            r = self.reg(i, m.index)
            parts.append(r if m.scale == 1 else '%s*%d' % (r, m.scale))
        disp = m.disp & 0xffffffff
        if i.raw.disp_offset in i.fix:
            parts.append(self.addr(i.fix[i.raw.disp_offset][1]))
        elif disp:
            parts.append(('0x%x' % disp) if disp < 0x80000000 or not parts else '-0x%x' % ((-disp) & 0xffffffff))
        if not parts: parts.append('0')
        e = ' + '.join(parts).replace('+ -', '- ')
        seg = i.raw.reg_name(m.segment) if m.segment else None
        if seg in ('es', 'fs', 'gs', 'cs') or (seg == 'ds' and self.writes_ds):
            e = 'SB[%s] + %s' % (seg.upper(), e)
        elif seg is None and self.writes_ds and not (m.base and i.raw.reg_name(m.base) in ('ebp', 'esp')):
            e = 'SB[DS] + %s' % e
        return e

    def imm(self, i, op, size=4):
        v = op.imm & 0xffffffff
        if i.raw.imm_offset in i.fix and size == 4:
            return self.addr(i.fix[i.raw.imm_offset][1])
        v &= int(MASK[size], 16)
        return '0x%x' % v if v > 9 else str(v)

    def rd(self, i, op, size=None):
        size = size or op.size
        if op.type == T_REG: return self.reg(i, op.reg)
        if op.type == T_IMM: return self.imm(i, op, size)
        if op.type == T_MEM: return 'RD%s(%s)' % (SZ[size], self.ea(i, op))
        raise Unsupported('op')

    def wr(self, i, op, val, size=None):
        size = size or op.size
        if op.type == T_REG:
            r = self.reg(i, op.reg)
            if r.startswith('SEG['):
                return 'set_seg(%s, %s);' % (r[4:-1], val)
            return '%s = %s;' % (r, val)
        if op.type == T_MEM: return 'WR%s(%s, %s);' % (SZ[size], self.ea(i, op), val)
        raise Unsupported('wr')

    def T(self):
        self.tmp += 1; return 't%d' % self.tmp

    # ------------------------------------------------------------ flags
    # Each flag producer may record (op, a, b, r, c) into FL.  Consumers read
    # through cc_*() helpers, or a direct comparison when the producer is the
    # immediately preceding instruction.
    def is_producer(self, i):
        return i.mn in PRODUCERS
    def is_consumer(self, i):
        return i.mn in CONSUMERS

    # Flag liveness is tracked as two classes: 1 = CF, 2 = the other flags.
    def flag_uses(self, i, out):
        mn = i.mn
        if mn in COND_JUMPS or mn.startswith('set'):
            cc = mn[1:] if mn.startswith('j') else mn[3:]
            if mn in ('loop', 'jecxz', 'jcxz'): return 0
            if mn in ('loope', 'loopne'): return 2
            cc = CC_ALIAS.get(cc, cc)
            return {'b': 1, 'ae': 1, 'be': 3, 'a': 3}.get(cc, 2)
        if mn in ('adc', 'sbb'): return 1
        if mn in ('inc', 'dec'): return out & 1          # CF is carried through FL.c
        if mn in ('imul', 'mul'): return 3 if out else 0  # helpers rebuild EFLAGS
        if mn in CONSUMERS: return 3
        return 0
    def flag_defs(self, i):
        mn = i.mn
        if mn in ('inc', 'dec'): return 2
        if self.is_producer(i) or mn in ('call', 'int'): return 3
        return 0

    def liveness(self):
        succ = {}
        for a, i in self.body.items():
            s, _, term = self.p.succs(i)
            succ[a] = [x for x in s if x in self.body]
            if not term and i.mn not in COND_JUMPS and (not s or s[0] not in self.body):
                succ[a] = []
        live_in = {a: 0 for a in self.body}
        exits = {}
        for a, i in self.body.items():
            s, _, term = self.p.succs(i)
            # leaving the function (tail jump / indirect jump): the target produces its own flags,
            # but be safe and keep them; ret: only if some caller reads the flags
            exits[a] = 3 if (any(x not in self.body for x in s) or (term and not s and i.mn not in ('hlt', 'ret', 'retf', 'iretd'))) else 0
            if i.mn in ('ret', 'retf'): exits[a] = 3 if self.entry in FLAG_RETURNING else 0
        changed = True
        order = list(reversed(self.order))
        while changed:
            changed = False
            for a in order:
                i = self.body[a]
                out = (exits[a] if i.mn != 'call' else 0)
                for x in succ[a]: out |= live_in[x]
                lin = self.flag_uses(i, out) | (out & ~self.flag_defs(i))
                if lin != live_in[a]: live_in[a] = lin; changed = True
        self.live_out = {}
        self.live_in = live_in
        for a, i in self.body.items():
            out = exits[a] if i.mn != 'call' else 0
            for x in succ[a]: out |= live_in[x]
            self.live_out[a] = out
        self.succ = succ

    # --------------------------------------------------------------- emit
    def emit(self, s): self.out.append('    ' + s)

    def gen(self):
        self.liveness()
        # labels
        for a, i in self.body.items():
            s, _, term = self.p.succs(i)
            if i.mn in COND_JUMPS:
                t = i.ops[0].imm & 0xffffffff
                if t in self.body: self.labels.add(t)
            elif i.mn == 'jmp':
                for x in s:
                    if x in self.body: self.labels.add(x)
        idx = {a: k for k, a in enumerate(self.order)}
        for k, a in enumerate(self.order):
            i = self.body[a]
            s, _, term = self.p.succs(i)
            if not term and i.mn != 'jmp':
                nxt = a + i.size
                if nxt in self.body and (k + 1 >= len(self.order) or self.order[k + 1] != nxt):
                    self.labels.add(nxt)
        self.labels.add(self.entry)
        lines = []
        prev = None
        if self.order and self.order[0] != self.entry:
            self.out.append('    goto L_%05x;' % self.entry)
            self.labels.add(self.entry)
        for k, a in enumerate(self.order):
            i = self.body[a]
            if a in self.labels and (a != self.entry or self.order[0] != self.entry):
                self.out.append('L_%05x:' % a)
            elif a == self.entry and any(a in self.succ[x] for x in self.body):
                self.out.append('L_%05x:' % a)
            self.cur = i; self.k = k
            try:
                self.insn(i, prev)
            except Unsupported as e:
                self.emit('rt_unimpl(0x%x, "%s %s"); return; /* %s */' % (a, i.mn, i.raw.op_str, e))
            # fallthrough handling
            s, _, term = self.p.succs(i)
            if not term and i.mn not in ('jmp',):
                nxt = a + i.size
                last = k + 1 >= len(self.order) or self.order[k + 1] != nxt
                if i.mn in COND_JUMPS or i.mn == 'call' or True:
                    if nxt not in self.body:
                        if i.mn not in ('ret',):
                            if nxt in self.p.funcs:
                                self.emit('%s(); return; /* falls into next function */' % self.fname(nxt))
                            else:
                                self.emit('rt_unimpl(0x%x, "fell off function"); return;' % nxt)
                    elif last:
                        self.emit('goto L_%05x;' % nxt)
            prev = i
        if self.body and not self.out[-1].strip().startswith(('return', 'goto', 'rt_unimpl', 'switch')) and not self.out[-1].strip().endswith('return;'):
            pass
        return self.out

    # ------------------------------------------------------------ helpers
    def cond_inline(self, prev, i, cc):
        """Try to express condition cc via prev (immediate producer)."""
        if prev is None or i.addr in self.labels: return None
        if prev.addr + prev.size != i.addr: return None
        if self.live_out.get(i.addr) and i.mn not in COND_JUMPS and not i.mn.startswith('set'): return None
        mn = prev.mn
        if mn not in ('cmp', 'test', 'and', 'or', 'xor', 'sub', 'add', 'inc', 'dec', 'neg'): return None
        if len(prev.ops) < 1: return None
        sz = prev.ops[0].size
        u, s = UT[sz], ST[sz]
        if mn == 'cmp':
            a = self.rd(prev, prev.ops[0]); b = self.rd(prev, prev.ops[1], sz)
            m = {'e': '%s == %s', 'ne': '%s != %s', 'b': '%s < %s', 'ae': '%s >= %s',
                 'be': '%s <= %s', 'a': '%s > %s'}
            if cc in m: return m[cc] % (a, b)
            ms = {'l': '<', 'ge': '>=', 'le': '<=', 'g': '>'}
            if cc in ms: return '(%s)%s %s (%s)%s' % (s, a, ms[cc], s, b)
            if cc == 's': return '(%s)(%s - %s) < 0' % (s, a, b)
            if cc == 'ns': return '(%s)(%s - %s) >= 0' % (s, a, b)
            return None
        if mn == 'test' or mn in ('and', 'or', 'xor'):
            if mn == 'test':
                a = self.rd(prev, prev.ops[0]); b = self.rd(prev, prev.ops[1], sz)
                r = a if a == b else '(%s & %s)' % (a, b)
            else:
                r = self.rd(prev, prev.ops[0])
            m = {'e': '%s == 0', 'ne': '%s != 0', 'be': '%s == 0', 'a': '%s != 0',
                 's': '(%s)%%s < 0' % s, 'ns': '(%s)%%s >= 0' % s,
                 'l': '(%s)%%s < 0' % s, 'ge': '(%s)%%s >= 0' % s,
                 'le': '(%s)%%s <= 0' % s, 'g': '(%s)%%s > 0' % s}
            if cc in m: return m[cc] % r
            if cc == 'b': return '0'
            if cc == 'ae': return '1'
            return None
        # add/sub/inc/dec/neg: only Z and S are cheap to recover from the result
        r = self.rd(prev, prev.ops[0])
        if prev.ops[0].type == T_MEM and prev.ops[0].mem.base and prev.mn in ('inc','dec','add','sub','neg'):
            pass
        m = {'e': '%s == 0', 'ne': '%s != 0', 's': '(%s)%%s < 0' % s, 'ns': '(%s)%%s >= 0' % s}
        if cc in m: return m[cc] % r
        return None

    def cc(self, prev, i, cc):
        x = self.cond_inline(prev, i, cc)
        if x is not None: return x
        return 'cc_%s()' % cc

    def flags(self, op, size, a, b, r, c=None):
        """Record flags for a producer if anybody can read them."""
        if not self.live_out.get(self.cur.addr): return
        # immediate inline consumer with dead flags afterwards -> skip
        nxt = self.cur.addr + self.cur.size
        if nxt in self.body and self.live_out_only_inline(nxt): return
        cs = ', %s' % c if c is not None else ''
        self.emit('SETF%s(%s, %s, %s, %s%s);' % ('C' if c is not None else '', op + SZ[size], a, b, r, cs))

    def live_out_only_inline(self, nxt):
        j = self.body[nxt]
        if not (j.mn in COND_JUMPS or j.mn.startswith('set')): return False
        if j.mn in ('loop', 'jecxz', 'loope', 'loopne', 'jcxz'): return False
        if self.live_out.get(nxt): return False
        cc = j.mn[1:] if j.mn.startswith('j') else j.mn[3:]
        cc = CC_ALIAS.get(cc, cc)
        return self.cond_inline(self.cur, j, cc) is not None

    def jump(self, tgt, backward_poll=True):
        if tgt in self.body:
            p = 'POLL(); ' if (backward_poll and tgt <= self.cur.addr) else ''
            if p and tgt in IDLE: p = 'IDLE_WAIT(); '
            return '%sgoto L_%05x;' % (p, tgt)
        if tgt in self.p.funcs:
            return '%s(); return;' % self.fname(tgt)
        return 'rt_unimpl(0x%x, "jump outside known code"); return;' % tgt

    # ----------------------------------------------------- instructions
    def insn(self, i, prev):
        mn = i.mn; ops = i.ops; E = self.emit
        nxt = i.addr + i.size
        size = ops[0].size if ops else 4
        if mn in ('nop', 'wait', 'fwait'): return
        if mn in ('mov',):
            if ops[0].type == T_REG and self.reg(i, ops[0].reg).startswith('SEG['):
                E(self.wr(i, ops[0], self.rd(i, ops[1], 2))); return
            if ops[1].type == T_REG and self.reg(i, ops[1].reg).startswith('SEG['):
                v = self.rd(i, ops[1])
                E(self.wr(i, ops[0], v)); return
            if ops[0].type == T_REG and ops[1].type == T_REG and ops[0].reg == ops[1].reg: return
            E(self.wr(i, ops[0], self.rd(i, ops[1], size))); return
        if mn in ('movzx', 'movsx'):
            ss = ops[1].size
            v = self.rd(i, ops[1])
            if mn == 'movsx': v = '(%s)(%s)%s' % (UT[size], ST[ss], v)
            E(self.wr(i, ops[0], v)); return
        if mn == 'lea':
            e = self.ea(i, ops[1])
            if e.startswith('SB['): e = e.split('+', 1)[1].strip()
            E(self.wr(i, ops[0], e if size == 4 else '(uint16_t)(%s)' % e)); return
        if mn == 'xchg':
            t = self.T()
            E('{ %s %s = %s; %s %s }' % (UT[size], t, self.rd(i, ops[0]), self.wr(i, ops[0], self.rd(i, ops[1])), self.wr(i, ops[1], t)))
            return
        if mn == 'push':
            if ops[0].type == T_REG and self.reg(i, ops[0].reg).startswith('SEG['):
                E('PUSH32(%s);' % self.rd(i, ops[0])); return
            v = self.rd(i, ops[0], 4 if ops[0].type == T_IMM else None)
            if ops[0].type == T_IMM and ops[0].size != 4 and i.raw.imm_offset not in i.fix:
                v = '0x%x' % (ops[0].imm & 0xffffffff)
            E('PUSH%s(%s);' % ('16' if size == 2 and ops[0].type != T_IMM else '32', v)); return
        if mn == 'pop':
            if ops[0].type == T_REG and self.reg(i, ops[0].reg).startswith('SEG['):
                E(self.wr(i, ops[0], '(uint16_t)POP32()')); return
            if size == 2: E(self.wr(i, ops[0], 'POP16()')); return
            if ops[0].type == T_MEM:
                t = self.T(); E('{ uint32_t %s = POP32(); %s }' % (t, self.wr(i, ops[0], t))); return
            E(self.wr(i, ops[0], 'POP32()')); return
        if mn == 'pushal': E('PUSHAD();'); return
        if mn == 'popal': E('POPAD();'); return
        if mn == 'pushfd': E('PUSH32(get_eflags());'); return
        if mn == 'popfd': E('set_eflags(POP32());'); return
        if mn == 'lahf': E('AH = (uint8_t)get_eflags();'); return
        if mn == 'sahf': E('set_eflags((get_eflags() & ~0xffu) | AH);'); return
        if mn == 'cld': E('DF = 0;'); return
        if mn == 'std': E('DF = 1;'); return
        if mn == 'cli': E('IFLAG = 0;'); return
        if mn == 'sti': E('IFLAG = 1;'); return
        if mn in ('clc', 'stc', 'cmc'):
            v = {'clc': '(get_eflags() & ~1u)', 'stc': '(get_eflags() | 1u)', 'cmc': '(get_eflags() ^ 1u)'}[mn]
            E('set_flags_word(%s);' % v); return
        if mn in ('cwde', 'cbw', 'cdq', 'cwd'):
            E({'cwde': 'EAX = (uint32_t)(int16_t)AX;', 'cbw': 'AX = (uint16_t)(int8_t)AL;',
               'cdq': 'EDX = (uint32_t)((int32_t)EAX >> 31);', 'cwd': 'DX = (uint16_t)((int16_t)AX >> 15);'}[mn]); return
        if mn in ('add', 'sub', 'and', 'or', 'xor', 'cmp', 'test', 'adc', 'sbb'):
            a = self.rd(i, ops[0]); b = self.rd(i, ops[1], size)
            u = UT[size]
            if mn in ('xor', 'sub') and ops[0].type == T_REG and ops[1].type == T_REG and ops[0].reg == ops[1].reg:
                E(self.wr(i, ops[0], '0')); self.flags('LOGIC', size, '0', '0', '0'); return
            if mn in ('cmp', 'test'):
                need = self.live_out.get(i.addr) and not (nxt in self.body and self.live_out_only_inline(nxt))
                if not need: return
                ta, tb = self.T(), self.T()
                E('{ %s %s = %s, %s = %s;' % (u, ta, a, tb, b))
                if mn == 'cmp': E('  SETF(SUB%s, %s, %s, (%s)(%s - %s)); }' % (SZ[size], ta, tb, u, ta, tb))
                else: E('  SETF(LOGIC%s, %s, %s, (%s)(%s & %s)); }' % (SZ[size], ta, tb, u, ta, tb))
                return
            ops_c = {'add': '+', 'sub': '-', 'and': '&', 'or': '|', 'xor': '^'}
            need = self.live_out.get(i.addr) and not (nxt in self.body and self.live_out_only_inline(nxt))
            if mn in ('adc', 'sbb'):
                t, tb, tc = self.T(), self.T(), self.T()
                E('{ %s %s = %s, %s = %s; uint32_t %s = get_cf();' % (u, t, a, tb, b, tc))
                o = '+' if mn == 'adc' else '-'
                E('  ' + self.wr(i, ops[0], '(%s)(%s %s %s %s %s)' % (u, t, o, tb, o, tc)))
                E('  SETFC(%s%s, %s, %s, (%s)(%s %s %s %s %s), %s); }' % ('ADC' if mn == 'adc' else 'SBB', SZ[size], t, tb, u, t, o, tb, o, tc, tc))
                return
            o = ops_c[mn]
            if not need:
                if ops[0].type == T_REG and size == 4:
                    E('%s %s= %s;' % (a, o, b))
                else:
                    E(self.wr(i, ops[0], '%s %s %s' % (a, o, b) if size == 4 else '(%s)(%s %s %s)' % (u, a, o, b)))
                return
            t, tb = self.T(), self.T()
            E('{ %s %s = %s, %s = %s;' % (u, t, a, tb, b))
            E('  ' + self.wr(i, ops[0], '(%s)(%s %s %s)' % (u, t, o, tb)))
            kind = {'add': 'ADD', 'sub': 'SUB'}.get(mn, 'LOGIC')
            E('  SETF(%s%s, %s, %s, (%s)(%s %s %s)); }' % (kind, SZ[size], t, tb, u, t, o, tb))
            return
        if mn in ('inc', 'dec', 'neg', 'not'):
            a = self.rd(i, ops[0]); u = UT[size]
            if mn == 'not': E(self.wr(i, ops[0], '(%s)~%s' % (u, a))); return
            need = self.live_out.get(i.addr) and not (nxt in self.body and self.live_out_only_inline(nxt))
            expr = {'inc': '(%s)(%s + 1)', 'dec': '(%s)(%s - 1)', 'neg': '(%s)(0 - %s)'}[mn] % (u, a)
            if not need:
                if ops[0].type == T_REG and size == 4:
                    E({'inc': '%s++;', 'dec': '%s--;', 'neg': '%s = -%s;'}[mn] % ((a,) if mn != 'neg' else (a, a)))
                else: E(self.wr(i, ops[0], expr))
                return
            t = self.T()
            E('{ %s %s = %s;' % (u, t, a))
            E('  ' + self.wr(i, ops[0], expr.replace(a, t)))
            if mn == 'neg': E('  SETF(SUB%s, 0, %s, (%s)(0 - %s)); }' % (SZ[size], t, u, t))
            else: E('  SETFC(%s%s, %s, 1, (%s)(%s %s 1), %s); }' % (mn.upper(), SZ[size], t, u, t, '+' if mn == 'inc' else '-',
                                                                 'get_cf()' if self.live_out[i.addr] & 1 else '0'))
            return
        if mn in ('shl', 'sal', 'shr', 'sar', 'rol', 'ror', 'rcl', 'rcr'):
            a = self.rd(i, ops[0]); u = UT[size]
            cnt = self.rd(i, ops[1], 1) if len(ops) > 1 else '1'
            need = self.live_out.get(i.addr) and not (nxt in self.body and self.live_out_only_inline(nxt))
            if ops[1].type == T_IMM if len(ops) > 1 else True:
                n = (ops[1].imm & 31) if len(ops) > 1 else 1
                if n == 0: return
                if mn in ('shl', 'sal', 'shr', 'sar') and not need:
                    if mn in ('shl', 'sal'): v = '%s << %d' % (a, n)
                    elif mn == 'shr': v = '%s >> %d' % (a, n)
                    else: v = '(%s)((%s)%s >> %d)' % (u, ST[size], a, n)
                    if ops[0].type == T_REG and size == 4 and mn != 'sar':
                        E('%s %s= %d;' % (a, '<<' if mn in ('shl', 'sal') else '>>', n))
                    else:
                        E(self.wr(i, ops[0], v if size == 4 else '(%s)(%s)' % (u, v)))
                    return
            t = self.T()
            fn = {'sal': 'shl'}.get(mn, mn)
            E('{ %s %s = %s_%s(%s, %s); %s }' % (u, t, fn, SZ[size], a, cnt, self.wr(i, ops[0], t)))
            return
        if mn in ('shld', 'shrd'):
            a = self.rd(i, ops[0]); b = self.rd(i, ops[1]); c = self.rd(i, ops[2], 1)
            t = self.T()
            E('{ uint32_t %s = %s_32(%s, %s, %s); %s }' % (t, mn, a, b, c, self.wr(i, ops[0], t))); return
        if mn == 'imul':
            if len(ops) == 1:
                if size == 4: E('IMUL1_32(%s);' % self.rd(i, ops[0]))
                elif size == 2: E('IMUL1_16(%s);' % self.rd(i, ops[0]))
                else: E('IMUL1_8(%s);' % self.rd(i, ops[0]))
                return
            if len(ops) == 2: a, b = self.rd(i, ops[0]), self.rd(i, ops[1])
            else: a, b = self.rd(i, ops[1]), self.rd(i, ops[2], size)
            need = self.live_out.get(i.addr)
            if need:
                E('%s' % self.wr(i, ops[0], 'imul2_%s(%s, %s)' % (SZ[size], a, b)))
            else:
                E(self.wr(i, ops[0], '(%s)((%s)%s * (%s)%s)' % (UT[size], ST[size], a, ST[size], b)))
            return
        if mn == 'mul': E('MUL1_%s(%s);' % (SZ[size], self.rd(i, ops[0]))); return
        if mn == 'div': E('DIV1_%s(%s);' % (SZ[size], self.rd(i, ops[0]))); return
        if mn == 'idiv': E('IDIV1_%s(%s);' % (SZ[size], self.rd(i, ops[0]))); return
        if mn.startswith('set'):
            cc = CC_ALIAS.get(mn[3:], mn[3:])
            E(self.wr(i, ops[0], '(%s) ? 1 : 0' % self.cc(prev, i, cc))); return
        if mn in ('bt', 'bts', 'btr', 'btc'):
            a = self.rd(i, ops[0]); b = self.rd(i, ops[1], size)
            E('set_flags_word((get_eflags() & ~1u) | ((%s >> (%s & 31)) & 1));' % (a, b))
            if mn != 'bt':
                o = {'bts': '|', 'btr': '& ~', 'btc': '^'}[mn]
                E(self.wr(i, ops[0], '%s %s (1u << (%s & 31))' % (a, o, b)))
            return
        if mn == 'bsr' or mn == 'bsf':
            b = self.rd(i, ops[1]); t = self.T()
            E('{ uint32_t %s = %s; set_flags_word((get_eflags() & ~0x40u) | (%s ? 0 : 0x40)); if (%s) %s }' % (
                t, b, t, t, self.wr(i, ops[0], ('31 - __builtin_clz(%s)' if mn == 'bsr' else '__builtin_ctz(%s)') % t)))
            return
        # ----- control flow
        if mn in COND_JUMPS:
            tgt = ops[0].imm & 0xffffffff
            if mn == 'loop': E('if (--ECX != 0) { %s }' % self.jump(tgt)); return
            if mn == 'loope': E('if (--ECX != 0 && cc_e()) { %s }' % self.jump(tgt)); return
            if mn == 'loopne': E('if (--ECX != 0 && !cc_e()) { %s }' % self.jump(tgt)); return
            if mn == 'jecxz': E('if (ECX == 0) { %s }' % self.jump(tgt)); return
            if mn == 'jcxz': E('if (CX == 0) { %s }' % self.jump(tgt)); return
            cc = CC_ALIAS.get(mn[1:], mn[1:])
            E('if (%s) { %s }' % (self.cc(prev, i, cc), self.jump(tgt))); return
        if mn == 'jmp':
            op = ops[0]
            if op.type == T_IMM: E(self.jump(op.imm & 0xffffffff)); return
            if i.addr in self.p.jtables:
                tbl = self.p.jtables[i.addr]
                idx = self.reg(i, op.mem.index)
                E('switch (%s) {' % idx)
                for k, t in enumerate(tbl):
                    E('  case %d: %s' % (k, self.jump(t, False)))
                E('  default: rt_bad_switch(0x%x, %s); return;' % (i.addr, idx))
                E('}'); return
            if i.addr in self.p.cjump_sites:
                reg, base, stride, count = self.p.cjump_sites[i.addr]
                r = self.reg(i, reg)
                E('switch ((%s - %s) / %d) {  /* computed jump into unrolled loop */' % (r, self.addr(base), stride))
                for k in range(count + 1):
                    E('  case %d: %s' % (k, self.jump(base + k * stride, False)))
                E('  default: rt_bad_switch(0x%x, %s); return;' % (i.addr, r))
                E('}'); return
            E('JUMP_INDIRECT(%s); return;' % self.rd(i, op)); return
        if mn == 'call':
            op = ops[0]
            ret = self.addr(nxt)
            if op.type == T_IMM:
                tgt = op.imm & 0xffffffff
                if tgt in self.p.funcs: E('CALL(%s, %s);' % (self.fname(tgt), ret))
                else: E('PUSH32(%s); rt_unimpl(0x%x, "call to unknown"); return;' % (ret, tgt))
                return
            t = self.T()
            E('{ uint32_t %s = %s; PUSH32(%s); CALL_INDIRECT(%s); }' % (t, self.rd(i, op), ret, t)); return
        if mn == 'ret':
            n = ops[0].imm if ops else 0
            if self.entry in HOOKS: E('hook_%s_exit();' % HOOKS[self.entry])
            E('RET(%d);' % n); return
        if mn == 'iretd': E('ESP += 12; return; /* iretd */'); return
        if mn == 'retf':
            n = ops[0].imm if ops else 0
            E('ESP += %d; return; /* retf */' % (8 + n)); return
        if mn == 'leave': E('ESP = EBP; EBP = POP32();'); return
        if mn == 'enter':
            n = ops[0].imm; lvl = ops[1].imm
            if lvl: raise Unsupported('enter level')
            E('PUSH32(EBP); EBP = ESP; ESP -= %d;' % n); return
        if mn == 'int':
            E('rt_int(0x%x);' % (ops[0].imm & 0xff)); return
        if mn == 'in':
            sz = ops[0].size; port = self.rd(i, ops[1], 2)
            E('%s = rt_in%s(%s);' % (self.reg(i, ops[0].reg), SZ[sz], port)); return
        if mn == 'out':
            sz = ops[1].size; port = self.rd(i, ops[0], 2)
            E('rt_out%s(%s, %s);' % (SZ[sz], port, self.reg(i, ops[1].reg))); return
        if mn in ('lds', 'les', 'lfs', 'lgs', 'lss'):
            e = self.ea(i, ops[1]); t = self.T()
            seg = mn[1:].upper()
            E('{ uint32_t %s = %s; %s set_seg(%s, RD16(%s + 4)); }' % (t, e, self.wr(i, ops[0], 'RD32(%s)' % t), seg, t)); return
        if mn in ('lsl', 'lar'):
            E(self.wr(i, ops[0], 'rt_%s(%s)' % (mn, self.rd(i, ops[1], 2)))); return
        if mn == 'xlatb': E('AL = RD8(EBX + AL);'); return
        # ----- string ops
        m = re.match(r'^(rep |repe |repne )?(movs|stos|lods|cmps|scas|ins|outs)([bwd])$', mn)
        if m:
            rep, op, w = m.groups()
            # capstone drops F2 on "repne movsd" (SSE movsd ambiguity): look at the raw prefixes
            raw = bytes(i.raw.bytes)
            pre = raw[:len(raw) - 1]
            if not rep and (0xf2 in pre or 0xf3 in pre):
                rep = 'repne ' if 0xf2 in pre and op in ('cmps', 'scas') else 'repe ' if op in ('cmps', 'scas') else 'rep '
            if op in ('movs', 'stos', 'lods') and rep: rep = 'rep '
            name = ('%s_%s%s' % ((rep or '').strip() or 'once', op, w)).upper()
            E('%s();' % name); return
        if mn.startswith('f') or mn in ('wait',):
            self.fpu(i); return
        raise Unsupported(mn)

    def fpu(self, i):
        mn = i.mn; ops = i.ops; E = self.emit
        def m(op):
            return self.ea(i, op)
        if mn == 'fninit': E('fpu_init();'); return
        if mn == 'fldz': E('fpu_push(0.0);'); return
        if mn == 'fld1': E('fpu_push(1.0);'); return
        if mn == 'fldl2e': E('fpu_push(1.4426950408889634);'); return
        if mn in ('fild',):
            sz = ops[0].size
            E('fpu_push((double)(%s)RD%s(%s));' % (ST.get(sz, 'int64_t'), SZ.get(sz, '64'), m(ops[0]))); return
        if mn == 'fld':
            if ops[0].type == T_REG: E('fpu_push(ST(%d));' % (ops[0].reg - X.X86_REG_ST0)); return
            sz = ops[0].size
            E('fpu_push(%s(%s));' % ({4: 'rdf32', 8: 'rdf64', 10: 'rdf80'}[sz], m(ops[0]))); return
        if mn in ('fstp', 'fst'):
            if ops[0].type == T_REG: E('ST(%d) = ST(0);' % (ops[0].reg - X.X86_REG_ST0))
            else: E('%s(%s, ST(0));' % ({4: 'wrf32', 8: 'wrf64', 10: 'wrf80'}[ops[0].size], m(ops[0])))
            if mn == 'fstp': E('fpu_pop();')
            return
        if mn == 'fistp':
            sz = ops[0].size
            E('WR%s(%s, (%s)fpu_round(ST(0))); fpu_pop();' % (SZ.get(sz, '64'), m(ops[0]), ST.get(sz, 'int64_t'))); return
        if mn in ('fmul', 'fadd', 'fsub', 'fdiv', 'fmulp', 'faddp', 'fsubp', 'fdivp', 'fsubr', 'fdivr', 'fsubrp', 'fdivrp'):
            base = mn.rstrip('p') if mn.endswith('p') and len(mn) > 4 else mn
            o = {'fmul': '*', 'fadd': '+', 'fsub': '-', 'fdiv': '/', 'fsubr': '-', 'fdivr': '/'}[base]
            rev = base.endswith('r')
            if len(ops) == 1 and ops[0].type == T_MEM:
                v = '%s(%s)' % ({4: 'rdf32', 8: 'rdf64'}[ops[0].size], m(ops[0]))
                E(('ST(0) = %s %s ST(0);' if rev else 'ST(0) = ST(0) %s %s;') % ((v, o) if rev else (o, v))); return
            if len(ops) == 2:
                d = ops[0].reg - X.X86_REG_ST0; s = ops[1].reg - X.X86_REG_ST0
            else: d, s = 1, 0
            E(('ST(%d) = ST(%d) %s ST(%d);') % (d, s if rev else d, o, d if rev else s))
            if mn.endswith('p'): E('fpu_pop();')
            return
        if mn in ('fiadd', 'fisubr', 'fimul', 'fidivr', 'fisub', 'fidiv'):
            sz = ops[0].size; v = '(double)(%s)RD%s(%s)' % (ST[sz], SZ[sz], m(ops[0]))
            o = {'fiadd': 'ST(0) + V', 'fisub': 'ST(0) - V', 'fisubr': 'V - ST(0)', 'fimul': 'ST(0) * V',
                 'fidiv': 'ST(0) / V', 'fidivr': 'V / ST(0)'}[mn]
            E('ST(0) = %s;' % o.replace('V', v)); return
        if mn == 'fchs': E('ST(0) = -ST(0);'); return
        if mn == 'frndint': E('ST(0) = fpu_round(ST(0));'); return
        if mn in ('fnstcw',): E('WR16(%s, FPU_CW);' % m(ops[0])); return
        if mn in ('fldcw',): E('FPU_CW = RD16(%s);' % m(ops[0])); return
        if mn in ('fcom', 'fcomp', 'fcompp', 'fucom', 'fucomp', 'fucompp'):
            if ops and ops[0].type == T_MEM:
                v = '%s(%s)' % ({4: 'rdf32', 8: 'rdf64'}[ops[0].size], m(ops[0]))
            elif ops: v = 'ST(%d)' % (ops[0].reg - X.X86_REG_ST0)
            else: v = 'ST(1)'
            E('fpu_compare(ST(0), %s);' % v)
            n = mn.count('p')
            for _ in range(n): E('fpu_pop();')
            return
        if mn in ('fcomi', 'fucomi', 'fcomip', 'fucomip'):
            v = 'ST(%d)' % (ops[1].reg - X.X86_REG_ST0) if len(ops) > 1 else 'ST(1)'
            E('fpu_comi(ST(0), %s);' % v)
            if mn.endswith('p'): E('fpu_pop();')
            return
        if mn == 'fnstsw':
            if ops[0].type == T_REG: E('AX = FPU_SW;')
            else: E('WR16(%s, FPU_SW);' % m(ops[0]))
            return
        raise Unsupported(mn)

CC_ALIAS = {'z': 'e', 'nz': 'ne', 'c': 'b', 'nc': 'ae', 'nae': 'b', 'nb': 'ae', 'na': 'be', 'nbe': 'a',
            'nge': 'l', 'nl': 'ge', 'ng': 'le', 'nle': 'g', 'pe': 'p', 'po': 'np'}
PRODUCERS = {'add', 'sub', 'and', 'or', 'xor', 'cmp', 'test', 'adc', 'sbb', 'inc', 'dec', 'neg',
             'shl', 'sal', 'shr', 'sar', 'rol', 'ror', 'rcl', 'rcr', 'shld', 'shrd', 'imul', 'mul',
             'bt', 'bts', 'btr', 'btc', 'bsr', 'bsf', 'clc', 'stc', 'cmc', 'sahf', 'popfd', 'int',
             'cmpsb', 'cmpsw', 'cmpsd', 'scasb', 'scasw', 'scasd', 'repe cmpsb', 'repe scasb',
             'repne scasb', 'repne cmpsb', 'repe cmpsd', 'repne scasw', 'lsl', 'lar',
             'fcomi', 'fucomi', 'fcomip', 'fucomip', 'div', 'idiv'}
CONSUMERS = {'adc', 'sbb', 'rcl', 'rcr', 'inc', 'dec', 'pushfd', 'lahf', 'cmc', 'clc', 'stc', 'bt', 'bts',
             'btr', 'btc', 'bsr', 'bsf', 'sahf', 'loope', 'loopne'} | \
            {j for j in COND_JUMPS if j not in ('loop', 'jecxz', 'jcxz')} | \
            {'set' + c for c in ['e', 'ne', 'b', 'ae', 'be', 'a', 'l', 'ge', 'le', 'g', 's', 'ns', 'o', 'no', 'p', 'np']}

def game_version(exe):
    """'1.0' or '1.1' (the official patch, the build sold by GOG and Steam)"""
    d = open(exe, 'rb').read()
    return '1.1' if b'Pray for Death V1.1' in d else '1.0'

def write_version(outdir, ver, mapfile):
    """game_version.c: the build and pfd_gv(), which turns an address of the
    1.0 build (the ones written in the runtime) into this build's one"""
    seg = []
    if mapfile:
        for line in open(mapfile):
            a, e, d = line.split(); seg.append((int(a, 16), int(e, 16), int(d)))
    with open(os.path.join(outdir, 'game_version.c'), 'w') as f:
        f.write('/* generated by tools/recomp.py */\n#include <stdint.h>\n\n')
        f.write('const char pfd_game_version[] = "%s";\n\n' % ver)
        if not seg:
            f.write('uint32_t pfd_gv(uint32_t a) { return a; }\n'); return
        f.write('static const struct { uint32_t s, e; int32_t d; } seg[%d] = {\n' % len(seg))
        for a, e, d in seg: f.write('    { 0x%05x, 0x%05x, %d },\n' % (a, e & 0xffffffff, d))
        f.write('};\n\nuint32_t pfd_gv(uint32_t a)\n{\n'
                '    int lo = 0, hi = %d;\n'
                '    while (lo < hi) { int m = (lo + hi) / 2; if (seg[m].e <= a) lo = m + 1; else hi = m; }\n'
                '    return lo < %d && seg[lo].s <= a ? (uint32_t)((int32_t)a + seg[lo].d) : a;\n}\n' % (len(seg), len(seg)))

def main():
    exe, outdir = sys.argv[1], sys.argv[2]
    symdir = os.path.join(os.path.dirname(__file__), '..', 'symbols')
    ver = game_version(exe)
    symfile = os.path.join(symdir, 'pray.sym' if ver == '1.0' else 'pray11.sym')
    print('PRAY.EXE', ver, '-', os.path.basename(symfile))
    names, dnames = load_symbols(symfile)
    prog = Program(exe, cjumps=CJUMPS)
    find_flag_returning(prog, names, dnames)
    os.makedirs(outdir, exist_ok=True)
    write_version(outdir, ver, None if ver == '1.0' else os.path.join(symdir, 'pray11.map'))
    funcs = sorted(prog.funcs)
    # header with prototypes
    with open(os.path.join(outdir, 'game_funcs.h'), 'w') as h:
        h.write('/* generated by tools/recomp.py -- do not edit, edit symbols/pray.sym instead */\n#pragma once\n')
        for a, (n, c) in sorted(dnames.items()):
            h.write('#define A_%s A(0x%05x)%s\n' % (n, a, ('  /* %s */' % c) if c else ''))
        for e in funcs:
            nm = ('g_' + names[e][0]) if e in names else 'fn_%05x' % e
            h.write('void %s(void);\n' % nm)
        for e, hn in sorted(HOOKS.items()):
            h.write('void hook_%s(void);\nvoid hook_%s_exit(void);\n' % (hn, hn))
    # split into a fixed number of chunks so the build system knows the file names
    NFILES = 16
    chunk = (len(funcs) + NFILES - 1) // NFILES; stats = collections.Counter(); nfile = 0
    for k in range(0, chunk * NFILES, chunk):
        part = funcs[k:k + chunk]
        with open(os.path.join(outdir, 'game_%02d.c' % nfile), 'w') as f:
            f.write('/* generated by tools/recomp.py from PRAY.EXE */\n#include "cpu.h"\n#include "game_funcs.h"\n\n')
            for e in part:
                if e in names and len(names[e]) > 2 and names[e][2]:
                    f.write('/* g_%s (0x%05x) is implemented natively in runtime/hle.c */\n\n' % (names[e][0], e))
                    continue
                g = FuncGen(prog, e, names, dnames)
                body = g.gen()
                nm = g.fname(e)
                cmt = names.get(e, (None, ''))[1]
                if cmt: f.write('/* %s */\n' % cmt)
                f.write('void %s(void) /* 0x%05x */\n{\n    FN_ENTER(0x%05x);\n' % (nm, e, e))
                if e in HOOKS: f.write('    hook_%s();   /* native observer, see symbols/pray.sym */\n' % HOOKS[e])
                f.write('\n'.join(body) + '\n}\n\n')
                for line in body:
                    if 'rt_unimpl' in line: stats[line.split('"')[1].split()[0]] += 1
        nfile += 1
    # dispatch table
    with open(os.path.join(outdir, 'game_dispatch.c'), 'w') as f:
        f.write('/* generated */\n#include "cpu.h"\n#include "game_funcs.h"\n\nconst dispatch_entry_t game_dispatch[] = {\n')
        for e in funcs:
            f.write('    { A(0x%05x), %s },\n' % (e, ('g_' + names[e][0]) if e in names else 'fn_%05x' % e))
        f.write('};\nconst int game_dispatch_count = %d;\n' % len(funcs))
        f.write('const uint32_t game_entry = A(0x%05x);\nconst uint32_t game_stack = A(0x%05x);\n' % (prog.le.entry, prog.le.stack))
    print('functions', len(funcs), 'files', nfile)
    print('unimplemented', stats.most_common())

if __name__ == '__main__':
    main()
