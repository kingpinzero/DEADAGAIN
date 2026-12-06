"""Differential test: run the ORIGINAL machine code of one function in unicorn
starting from a snapshot taken by the recompiled build at function entry, then
compare with the snapshot taken by the recompiled build at function return.

usage: difftest.py pre.bin post.bin
"""
import sys, struct
from unicorn import *
from unicorn.x86_const import *
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

def load(p):
    d = open(p, 'rb').read()
    regs = struct.unpack_from('<8I', d, 0); df = struct.unpack_from('<i', d, 32)[0]
    fl = struct.unpack_from('<I', d, 36)[0]
    return regs, (df, fl), d[40:]

pre_r, pre_df, pre_m = load(sys.argv[1])
post_r, post_df, post_m = load(sys.argv[2])
names = ['eax', 'ebx', 'ecx', 'edx', 'esi', 'edi', 'ebp', 'esp']
UR = [UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX, UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP]
mu = Uc(UC_ARCH_X86, UC_MODE_32)
mu.mem_map(0, len(pre_m))
mu.mem_write(0, pre_m)
# flat GDT so segment loads of the DOS/4GW selectors work
GDT = 0x3f000000
mu.mem_map(GDT, 0x10000)
def desc(base, limit, access):
    return struct.pack('<HHBBBB', limit & 0xffff, base & 0xffff, (base >> 16) & 0xff, access, 0xc0 | ((limit >> 16) & 0xf), base >> 24)
gdt = bytearray(0x2000)
for i in range(1, 1024):
    gdt[i*8:i*8+8] = desc(0, 0xfffff, 0x9a if i == 0x168 >> 3 else 0xf2 if False else 0x92)
mu.mem_write(GDT, bytes(gdt))
mu.reg_write(UC_X86_REG_GDTR, (0, GDT, 0x1fff, 0))
for sr in (UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS, UC_X86_REG_FS, UC_X86_REG_GS):
    mu.reg_write(sr, 0x170)
for r, v in zip(UR, pre_r): mu.reg_write(r, v)
esp = pre_r[7]
ret = struct.unpack_from('<I', pre_m, esp)[0]
entry = int(sys.argv[3], 16) + 0x100000
md = Cs(CS_ARCH_X86, CS_MODE_32)
trace = []
def hook_code(uc, addr, size, _):
    trace.append(addr)
    if addr == ret and uc.reg_read(UC_X86_REG_ESP) == esp + 4 or len(trace) > 5_000_000:
        uc.emu_stop()
status = {'inconclusive': None}
# file handles open at snapshot time (written by the runtime), for int 21h reads
handles = {}
try:
    iso_path = __import__('os').environ.get('PFD_ISO_FOR_TEST')
    for line in open('/tmp/pre.handles'):
        p = line.split(None, 3)
        if p[1] == 'fd': handles[int(p[0])] = ['fd', p[3].strip(), int(p[2])]
        else:
            q = line.split(); handles[int(q[0])] = ['iso', int(q[2]), int(q[3]), int(q[4])]
except FileNotFoundError: pass
def hook_int(uc, n, _):
    ah = (uc.reg_read(UC_X86_REG_EAX) >> 8) & 0xff
    bx = uc.reg_read(UC_X86_REG_EBX) & 0xffff
    fl = uc.reg_read(UC_X86_REG_EFLAGS)
    if n == 0x21 and ah == 0x0e:
        uc.reg_write(UC_X86_REG_EAX, (uc.reg_read(UC_X86_REG_EAX) & ~0xff) | 26); return
    if n == 0x21 and ah == 0x3d:
        import os
        a = uc.reg_read(UC_X86_REG_EDX); name = b''
        while True:
            c = bytes(uc.mem_read(a, 1)); a += 1
            if c == b'\0': break
            name += c
        name = name.decode('latin1').replace('\\', '/').split('/')[-1]
        if ':' in name: name = name.split(':')[-1]
        gd = os.environ.get('PFD_GAMEDIR_FOR_TEST', '/home/claude/gamedata/PRAY')
        hits = [f for f in os.listdir(gd) if f.lower() == name.lower()]
        if not hits:
            status['inconclusive'] = 'open %s' % name; uc.emu_stop(); return
        h = next(i for i in range(5, 64) if i not in handles)
        handles[h] = ['fd', os.path.join(gd, hits[0]), 0]
        uc.reg_write(UC_X86_REG_EAX, h); uc.reg_write(UC_X86_REG_EFLAGS, fl & ~1); return
    if n == 0x21 and ah == 0x3e:
        handles.pop(bx, None); uc.reg_write(UC_X86_REG_EFLAGS, fl & ~1); return
    if n == 0x21 and ah == 0x44:
        uc.reg_write(UC_X86_REG_EDX, (uc.reg_read(UC_X86_REG_EDX) & 0xffff0000) | (0x0002 if bx >= 5 else 0x80d3)); uc.reg_write(UC_X86_REG_EFLAGS, fl & ~1); return
    if n == 0x21 and ah in (0x3f, 0x42) and bx in handles and handles[bx][0] == 'fd':
        h = handles[bx]
        if ah == 0x3f:
            cnt = uc.reg_read(UC_X86_REG_ECX); dst = uc.reg_read(UC_X86_REG_EDX)
            with open(h[1], 'rb') as f:
                f.seek(h[2]); data = f.read(cnt)
            uc.mem_write(dst, data); h[2] += len(data)
            uc.reg_write(UC_X86_REG_EAX, len(data))
        else:
            al = uc.reg_read(UC_X86_REG_EAX) & 0xff
            off = ((uc.reg_read(UC_X86_REG_ECX) & 0xffff) << 16) | (uc.reg_read(UC_X86_REG_EDX) & 0xffff)
            if off & 0x80000000: off -= 1 << 32
            import os
            size = os.path.getsize(h[1])
            h[2] = off if al == 0 else h[2] + off if al == 1 else size + off
            uc.reg_write(UC_X86_REG_EAX, (uc.reg_read(UC_X86_REG_EAX) & 0xffff0000) | (h[2] & 0xffff))
            uc.reg_write(UC_X86_REG_EDX, (uc.reg_read(UC_X86_REG_EDX) & 0xffff0000) | (h[2] >> 16))
        uc.reg_write(UC_X86_REG_EFLAGS, fl & ~1)
        return
    status['inconclusive'] = 'interrupt %x ah=%x at %x' % (n, ah, uc.reg_read(UC_X86_REG_EIP)); uc.emu_stop()
def hook_in(uc, port, size, _):
    status['inconclusive'] = 'in port %x' % port; uc.emu_stop(); return 0
def hook_out(uc, port, size, value, _):
    status['inconclusive'] = 'out port %x' % port; uc.emu_stop()
mu.hook_add(UC_HOOK_INSN, hook_in, None, 1, 0, UC_X86_INS_IN)
mu.hook_add(UC_HOOK_INSN, hook_out, None, 1, 0, UC_X86_INS_OUT)
mu.hook_add(UC_HOOK_CODE, hook_code)
mu.hook_add(UC_HOOK_INTR, hook_int)
mu.reg_write(UC_X86_REG_EFLAGS, (pre_df[1] & 0x8d5) | 0x202 | (pre_df[0] << 10))
try:
    mu.emu_start(entry, 0xffffffff)
except UcError as e:
    print('emu error', e, hex(mu.reg_read(UC_X86_REG_EIP)))
print('executed', len(trace), 'instructions; stopped at', hex(mu.reg_read(UC_X86_REG_EIP)))
if status['inconclusive']: print('INCONCLUSIVE', status['inconclusive']); sys.exit(2)
ok = True
for n, r, v in zip(names, UR, post_r):
    u = mu.reg_read(r)
    if n == 'esp': u = u  # after ret our ESP has +4 too
    if u != v: print('REG %s: original %08x recompiled %08x' % (n, u, v)); ok = False
m = mu.mem_read(0, len(pre_m))
final_esp = post_r[7]
ASYNC = set(int(x, 16) & ~3 for x in __import__('os').environ.get('PFD_DIFF_IGNORE', '').split(',') if x)
diffs = [i for i in range(0, len(m), 4) if m[i:i+4] != post_m[i:i+4] and not (final_esp - 0x10000 <= i < final_esp) and i not in ASYNC]
for i in diffs[:20]:
    print('MEM %08x: original %s recompiled %s (pre %s)' % (i, m[i:i+4].hex(), post_m[i:i+4].hex(), pre_m[i:i+4].hex()))
print('mem diffs (dwords):', len(diffs))
if ok and not diffs: print('MATCH'); sys.exit(0)
sys.exit(1)
