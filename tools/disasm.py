"""Disassemble the original PRAY.EXE at a link-time address.
usage: disasm.py PRAY.EXE <hex address> [count]"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from le import LE
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

def main():
    le = LE(sys.argv[1]); lo, img = le.image()
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    a = int(sys.argv[2], 16); n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    for i in md.disasm(bytes(img[a - lo:a - lo + n * 16]), a):
        print('%05x: %-8s %s' % (i.address, i.mnemonic, i.op_str)); n -= 1
        if n == 0: break

if __name__ == '__main__':
    main()
