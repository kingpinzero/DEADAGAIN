/* sfx.c - native replacement for the HMI SOS digital audio API used by the game.
 *
 * The game only needs sosDIGIStartSample / sosDIGIStopSample: it loads raw
 * unsigned 8-bit PCM from .IBK banks into guest memory and describes each sound
 * with a _SOS_START_SAMPLE structure. Voices are mixed here into the SDL stream
 * (together with CD audio). */
#include "runtime.h"
#include <SDL.h>

/* _SOS_START_SAMPLE fields used by the game (offsets in bytes) */
#define SS_DATA     0x00
#define SS_LENGTH   0x0c
#define SS_VOLUME   0x2c   /* left in low word, right in high word, 0x7fff = full */
#define SS_LOOPS    0x30   /* -1 = loop forever, 0 = play once */
#define SS_RATE     0x34
#define SS_BITS     0x38
#define SS_CHANNELS 0x3c
#define SS_PAN      0x44

#define VOICES 32
typedef struct {
    int active;
    uint32_t data, length, pos_fp, step_fp;   /* 16.16 fixed point position */
    int loop, vol_l, vol_r, bits;
    int release;                              /* >0: fading out after a stop, frames left */
} voice_t;
#define RAMP 64                               /* frames of fade at the start and the end */
static voice_t voice[VOICES];
static uint32_t serial;
int sfx_volume = 256;

static void lock(void) { SDL_LockAudio(); }
static void unlock(void) { SDL_UnlockAudio(); }

void g_sound_init(void)
{
    WR32(GA(0xae4bc), 1);              /* driver handle */
    WR32(GA(0xa8570), 0xe016);         /* device id: "Sound Blaster 16" */
    /* HMI's timer system ran the PIT at 100 Hz; the game's own timer ISR (which
     * chains to HMI's) counts on that rate when sound is enabled */
    pit_divisor = 11932;
    EAX = getenv("PFD_NOSOUND") ? 0x63 : 0;
    ESP += 4;
}

void g_sound_shutdown(void)
{
    lock(); memset(voice, 0, sizeof voice); unlock();
    EAX = 0; ESP += 4;
}

void g_sosDIGIStartSample(void)
{
    uint32_t s = RD32(ESP + 8);
    int v = -1;
    lock();
    /* the game sometimes starts the same sample two or three times at once
     * (announcer): one voice is enough, several just add up to clipping */
    uint32_t data = RD32(s + SS_DATA);
    for (int i = 0; i < VOICES; i++)
        if (voice[i].active && !voice[i].release && (voice[i].data == data || voice[i].data == data + 1) && (voice[i].pos_fp >> 16) < 2048) { v = i; break; }
    if (v < 0) for (int i = 0; i < VOICES; i++) if (!voice[i].active) { v = i; break; }
    if (v < 0) v = (int)(serial++ % VOICES);      /* steal a voice */
    voice_t *p = &voice[v];
    uint32_t rate = RD32(s + SS_RATE); if (!rate) rate = 11025;
    uint32_t vol = RD32(s + SS_VOLUME);
    p->data = RD32(s + SS_DATA); p->length = RD32(s + SS_LENGTH);
    p->bits = RD32(s + SS_BITS) == 16 ? 16 : 8;
    /* the first and last byte of an 8-bit sample are not sound (header and
     * trailer bytes in the game's banks): clicks if played */
    if (p->bits == 8 && p->length > 2) { p->data++; p->length -= 2; }
    p->release = 0;
    p->pos_fp = 0; p->step_fp = (uint32_t)(((uint64_t)rate << 16) / 44100);
    p->loop = (int32_t)RD32(s + SS_LOOPS) == -1;
    p->vol_l = (int)(vol & 0xffff); p->vol_r = (int)(vol >> 16);
    uint32_t pan = RD32(s + SS_PAN);
    if (pan && pan != 0x8000) {   /* 0 = left .. 0xffff = right */
        p->vol_l = p->vol_l * (int)(0xffff - pan) / 0x8000; if (p->vol_l > 0x7fff) p->vol_l = 0x7fff;
        p->vol_r = p->vol_r * (int)pan / 0x8000; if (p->vol_r > 0x7fff) p->vol_r = 0x7fff;
    }
    p->active = p->length > 0;
    unlock();
    if (getenv("PFD_SFXDUMP") && p->bits == 8) {       /* debugging: write the sample as .wav */
        char fn[64]; snprintf(fn, sizeof fn, "sfx_%03u.wav", serial++);
        FILE *w = fopen(fn, "wb");
        if (w) {
            uint32_t n = p->length, sr = rate, br = rate, hdr[11] = { 0x46464952, 36 + n, 0x45564157, 0x20746d66, 16,
                0x00010001, sr, br, 0x00080001, 0x61746164, n };
            fwrite(hdr, 4, 11, w);
            for (uint32_t i = 0; i < n; i++) fputc(MEM[(p->data + i) & MEM_MASK] ^ 0x80, w);   /* WAV 8-bit is unsigned */
            fclose(w);
        }
    }
    TRACE("sfx start voice %d data %08x len %u rate %u loop %d vol %08x\n", v, p->data, p->length, rate, p->loop, vol);
    EAX = (uint32_t)v;
    ESP += 4;
}

void g_sosDIGIStopSample(void)
{
    uint32_t h = RD32(ESP + 8);
    if (h < VOICES) { lock(); if (voice[h].active && !voice[h].release) voice[h].release = RAMP; unlock(); }
    EAX = 0; ESP += 4;
}

/* above 3/4 of full scale, compress smoothly towards the limit */
static int16_t soft(int x)
{
    const int knee = 24576, room = 32767 - 24576;
    int a = x < 0 ? -x : x;
    if (a > knee) { int over = a - knee; a = knee + room * over / (over + room); }
    return (int16_t)(x < 0 ? -a : a);
}

/* called from the audio thread; adds into out[] (stereo s16) */
void sfx_mix(int16_t *out, int frames)
{
    for (int i = 0; i < VOICES; i++) {
        voice_t *p = &voice[i];
        if (!p->active) continue;
        int bps = p->bits / 8;
        for (int f = 0; f < frames; f++) {
            uint32_t idx = p->pos_fp >> 16;
            if (idx >= p->length / bps) {
                if (p->loop) { p->pos_fp = 0; idx = 0; }
                else { p->active = 0; break; }
            }
            /* the game's 8-bit samples are signed (silence is 00/FF, not 80);
             * linear interpolation between them (they are 11-22 kHz) */
            uint32_t n = p->length / bps, frac = p->pos_fp & 0xffff, nx = idx + 1 < n ? idx + 1 : idx;
            int s0 = bps == 1 ? (int)(int8_t)MEM[(p->data + idx) & MEM_MASK] << 8 : (int16_t)RD16(p->data + idx * 2);
            int s1 = bps == 1 ? (int)(int8_t)MEM[(p->data + nx) & MEM_MASK] << 8 : (int16_t)RD16(p->data + nx * 2);
            int s = s0 + (int)(((int64_t)(s1 - s0) * frac) >> 16);
            /* short fades: no click at the start, the end or a stop */
            uint32_t g = 256;
            if (idx < RAMP) g = idx * 256 / RAMP;
            if (!p->loop && n - idx < RAMP) { uint32_t e = (n - idx) * 256 / RAMP; if (e < g) g = e; }
            if (p->release) { uint32_t r = (uint32_t)p->release * 256 / RAMP; if (r < g) g = r; if (--p->release == 0) { p->active = 0; break; } }
            /* the samples are recorded at full scale: some headroom, and a soft
             * limit instead of hard clipping when several play at once */
            s = s * sfx_volume / 256 * (int)g / 256 * 5 / 8;
            int l = out[f * 2] + s * p->vol_l / 0x7fff, r = out[f * 2 + 1] + s * p->vol_r / 0x7fff;
            out[f * 2] = soft(l);
            out[f * 2 + 1] = soft(r);
            p->pos_fp += p->step_fp;
        }
    }
}
