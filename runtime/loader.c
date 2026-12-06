/* loader.c - load the LE objects of PRAY.EXE into guest memory, relocated by RELOC. */
#include "cpu.h"
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

int le_load(const char *path, uint32_t *entry, uint32_t *stack)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc(n);
    if (fread(d, 1, n, f) != (size_t)n) { fclose(f); free(d); return -1; }
    fclose(f);
    uint32_t o = u32(d + 0x3c);
    if (d[o] != 'L' || d[o + 1] != 'E') { free(d); return -2; }
    const uint8_t *h = d + o;
    uint32_t page_size = u32(h + 0x28), last_page = u32(h + 0x2c), npages = u32(h + 0x14);
    uint32_t nobj = u32(h + 0x44);
    const uint8_t *ot = h + u32(h + 0x40), *opt = h + u32(h + 0x48);
    const uint8_t *fpt = h + u32(h + 0x68), *frt = h + u32(h + 0x6c);
    uint32_t dpo = u32(h + 0x80);
    uint32_t base[16];
    for (uint32_t i = 0; i < nobj && i < 16; i++) base[i] = u32(ot + i * 24 + 4);
    for (uint32_t i = 0; i < nobj; i++) {
        const uint8_t *ob = ot + i * 24;
        uint32_t b = base[i] + RELOC, pmi = u32(ob + 12), pc = u32(ob + 16);
        for (uint32_t k = 0; k < pc; k++) {
            uint32_t p = pmi + k;
            const uint8_t *pe = opt + (p - 1) * 4;
            uint32_t pn = (pe[0] << 16) | (pe[1] << 8) | pe[2];
            uint32_t size = p == npages ? last_page : page_size;
            if (pe[3] == 0) memcpy(MEM + b + k * page_size, d + dpo + (pn - 1) * page_size, size);
            const uint8_t *fp = frt + u32(fpt + (p - 1) * 4), *fe = frt + u32(fpt + p * 4);
            while (fp < fe) {
                uint8_t src = fp[0], flg = fp[1]; fp += 2;
                int cnt = 1; int16_t so = 0;
                if (src & 0x20) { cnt = *fp++; } else { so = (int16_t)u16(fp); fp += 2; }
                uint32_t tobj; if (flg & 0x40) { tobj = u16(fp); fp += 2; } else tobj = *fp++;
                uint32_t toff = 0;
                if ((src & 0xf) != 2) { if (flg & 0x10) { toff = u32(fp); fp += 4; } else { toff = u16(fp); fp += 2; } }
                uint32_t tgt = base[tobj - 1] + RELOC + toff;
                for (int c = 0; c < cnt; c++) {
                    if (src & 0x20) { so = (int16_t)u16(fp); fp += 2; }
                    uint32_t s = b + k * page_size + so;
                    switch (src & 0xf) {
                    case 7: WR32(s, tgt); break;
                    case 8: WR32(s, tgt - (s + 4)); break;
                    case 5: WR16(s, (uint16_t)tgt); break;
                    case 2: WR16(s, 0x170); break;   /* selector fixup -> flat data selector */
                    default: fprintf(stderr, "le: fixup type %d\n", src & 0xf);
                    }
                }
            }
        }
    }
    *entry = base[u32(h + 0x18) - 1] + RELOC + u32(h + 0x1c);
    *stack = base[u32(h + 0x20) - 1] + RELOC + u32(h + 0x24);
    free(d);
    return 0;
}
