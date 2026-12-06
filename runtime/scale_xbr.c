/* scale_xbr.c - 2xBR (level 1) pixel-art scaler, after Hyllian's algorithm.
 *
 * For every source pixel E the four output sub-pixels are computed with the
 * same rule, mirrored towards each corner. Neighbourhood for the bottom-right
 * corner (mirrored for the others):
 *
 *        B             e = d(E,C)+d(E,G)+d(I,F4)+d(I,H5)+4 d(H,F)
 *     D  E  F  F4      i = d(H,D)+d(H,I5)+d(F,I4)+d(F,B)+4 d(E,I)
 *     G  H  I  I4      if e < i the corner lies on an edge: blend it 50%
 *        H5 I5         with the closer of F and H.
 *     (C above F)
 */
#include <stdint.h>
#include <stdlib.h>

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* perceptual distance (YUV, weighted as in the original); colours are
 * converted once per pixel into yuv[] */
typedef struct { int y, u, v; } yuv_t;
static inline int dist(yuv_t a, yuv_t b) { return 48 * abs(a.y - b.y) + 7 * abs(a.u - b.u) + 6 * abs(a.v - b.v); }
static yuv_t to_yuv(uint32_t c)
{
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
    yuv_t o = { (r * 299 + g * 587 + b * 114) / 1000, (r * -169 + g * -331 + b * 500) / 1000, (r * 500 + g * -419 + b * -81) / 1000 };
    return o;
}

static inline uint32_t blend50(uint32_t a, uint32_t b)
{
    return (((a ^ b) & 0xfefefe) >> 1) + (a & b);
}

void scale_2xbr(const uint32_t *src, int w, int h, uint32_t *dst)
{
    static yuv_t yuv[1024 * 480];
    static uint32_t cache_c[1024]; static yuv_t cache_y[1024]; static int cache_ok;
    if (!cache_ok) { for (int i = 0; i < 1024; i++) cache_c[i] = 0xffffffffu; cache_ok = 1; }
    for (int i = 0; i < w * h; i++) {          /* palette games: few colours, cache the conversion */
        uint32_t c = src[i] & 0xffffff, k = (c ^ (c >> 10) ^ (c >> 20)) & 1023;
        if (cache_c[k] != c) { cache_c[k] = c; cache_y[k] = to_yuv(c); }
        yuv[i] = cache_y[k];
    }
    int ow = w * 2;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
#define IDX(dx, dy) (clampi(y + (dy), 0, h - 1) * w + clampi(x + (dx), 0, w - 1))
            uint32_t E = src[y * w + x];
            for (int c = 0; c < 4; c++) {
                int sx = (c & 1) ? 1 : -1, sy = (c & 2) ? 1 : -1;
#define Q(dx, dy) IDX((dx) * sx, (dy) * sy)
                int iF = Q(1, 0), iH = Q(0, 1);
                uint32_t F = src[iF], H = src[iH], out = E;
                if (E != F && E != H) {
                    yuv_t yE = yuv[y * w + x], yF = yuv[iF], yH = yuv[iH], yI = yuv[Q(1, 1)];
                    int e = dist(yE, yuv[Q(1, -1)]) + dist(yE, yuv[Q(-1, 1)]) + dist(yI, yuv[Q(2, 0)]) + dist(yI, yuv[Q(0, 2)]) + 4 * dist(yH, yF);
                    int i = dist(yH, yuv[Q(-1, 0)]) + dist(yH, yuv[Q(1, 2)]) + dist(yF, yuv[Q(2, 1)]) + dist(yF, yuv[Q(0, -1)]) + 4 * dist(yE, yI);
                    if (e < i) out = blend50(E, dist(yE, yF) <= dist(yE, yH) ? F : H);
                }
#undef Q
                dst[(y * 2 + (c >> 1)) * ow + x * 2 + (c & 1)] = out;
            }
#undef IDX
        }
    }
}
