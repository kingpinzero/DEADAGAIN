/* hle.c - native replacements for guest functions that cannot be translated 1:1.
 * Each one is declared with "hle" in symbols/pray.sym. */
#include "runtime.h"


/* Watcom _chain_intr(void (__interrupt *old)()):
 * unwinds the interrupt frame built by the handler prologue (pushad + 4 segment
 * registers, EBP = frame) and transfers to the previous handler, which ends the
 * interrupt with iretd. Control never returns to the caller. */
void g__chain_intr(void)
{
    uint32_t off = RD32(ESP + 4);
    ESP = EBP;
    set_seg(GS, (uint16_t)POP32()); set_seg(FS, (uint16_t)POP32());
    set_seg(ES, (uint16_t)POP32()); set_seg(DS, (uint16_t)POP32());
    EDI = POP32(); ESI = POP32(); EBP = POP32(); ESP += 4;
    EBX = POP32(); EDX = POP32(); ECX = POP32(); EAX = POP32();
    irq_chain(off);
}

/* Watcom int386x/intdosx core. In: ESI = interrupt number, EDI -> union REGS,
 * EBX -> struct SREGS (es, cs, ss, ds, fs, gs as 16-bit words).
 * The original pushes the address of an "int n; ret" stub and returns into it. */
void g___int386x_dispatch(void)
{
    int n = (int)(ESI & 0xff);
    uint32_t regs = SB[DS] + EDI, sregs = SB[DS] + EBX;
    set_seg(ES, RD16(sregs));
    uint16_t ds = RD16(sregs + 6);
    EAX = RD32(regs); EBX = RD32(regs + 4); ECX = RD32(regs + 8);
    EDX = RD32(regs + 12); ESI = RD32(regs + 16); EDI = RD32(regs + 20);
    EBP = (EBP & 0xffff0000u) | ds;
    set_seg(DS, ds);
    rt_int(n);
    ESP += 4;          /* the stub's ret pops our caller's return address */
}
