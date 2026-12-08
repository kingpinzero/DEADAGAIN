/* cdaudio.c - CD-DA playback from the game's .cue/.bin image (Red Book audio tracks). */
#include "runtime.h"
#include "iso9660.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static FILE *bin;
static int ntracks, first_track = 1;
static uint32_t tstart[100]; static int taudio[100];
static uint32_t leadout;
static volatile uint32_t pos_frames;   /* stereo frames from disc start (588 per sector) */
static volatile uint32_t end_frames;
static volatile int playing;
static uint32_t resume_pos;
int cd_volume = 256;

void cd_init(const char *cue)
{
    FILE *f = fopen(cue, "r");
    ntracks = 0;
    if (!f) { fprintf(stderr, "note: no CD image (%s); music disabled\n", cue); ntracks = 1; tstart[1] = 0; taudio[1] = 0; leadout = 75 * 60; return; }
    char line[512], binname[512] = "";
    while (fgets(line, sizeof line, f)) {
        char *s = line; while (isspace((unsigned char)*s)) s++;
        if (!strncmp(s, "FILE", 4)) { char *q = strchr(s, '"'); if (q) { char *e = strchr(q + 1, '"'); if (e) *e = 0; snprintf(binname, sizeof binname, "%s", q + 1); } }
        else if (!strncmp(s, "TRACK", 5)) { int t; char kind[32]; if (sscanf(s, "TRACK %d %31s", &t, kind) == 2 && t < 100) { ntracks = t; taudio[t] = !strcmp(kind, "AUDIO"); } }
        else if (!strncmp(s, "INDEX 01", 8)) { int m, sec, fr; if (sscanf(s + 8, "%d:%d:%d", &m, &sec, &fr) == 3) tstart[ntracks] = m * 4500 + sec * 75 + fr; }
    }
    fclose(f);
    /* bin path is relative to the cue */
    char path[1200]; const char *sl = strrchr(cue, '/'); const char *bs = strrchr(cue, '\\'); if (bs > sl) sl = bs;
    int absolute = binname[0] == '/' || binname[0] == '\\' || (binname[0] && binname[1] == ':');   /* the setup may point at the user's image */
    if (sl && !absolute) snprintf(path, sizeof path, "%.*s/%s", (int)(sl - cue), cue, binname); else snprintf(path, sizeof path, "%s", binname);
    bin = fopen(path, "rb");
    /* data track -> ISO9660 drive D: (PFD_ISO may point to a separate data-track image) */
    const char *iso = getenv("PFD_ISO");
    if (!(iso && iso_open_image(iso, 1)) && bin) iso_open_image(path, 1);
    if (bin) { fseek(bin, 0, SEEK_END); leadout = (uint32_t)(ftell(bin) / 2352); }
    else { fprintf(stderr, "note: cannot open %s; music disabled\n", path); leadout = tstart[ntracks] + 75 * 120; }
    fprintf(stderr, "CD: %d tracks, leadout %u\n", ntracks, leadout);
}

int cd_tracks(int *first, int *last) { *first = first_track; *last = ntracks; return ntracks; }
uint32_t cd_track_start(int t) { return t >= 1 && t <= ntracks ? tstart[t] : leadout; }
int cd_track_is_audio(int t) { return t >= 1 && t <= ntracks && taudio[t]; }
uint32_t cd_leadout(void) { return leadout; }

void cd_play(uint32_t lba, uint32_t n)
{
    playing = 0;
    pos_frames = lba * 588; end_frames = (lba + n) * 588;
    if (end_frames > leadout * 588) end_frames = leadout * 588;
    playing = 1;
}
void cd_stop(void) { resume_pos = pos_frames; playing = 0; }
void cd_resume(void) { pos_frames = resume_pos; playing = 1; }
int cd_playing(void) { return playing; }
uint32_t cd_position(void) { return pos_frames / 588; }

int audio_active;
void cd_tick(uint64_t now)
{
    static uint64_t last;
    uint64_t dt = last ? now - last : 0; last = now;
    if (audio_active || !playing) return;
    uint32_t adv = (uint32_t)(dt * 44100 / 1000000);
    uint32_t p = pos_frames + adv;
    if (p >= end_frames) { p = end_frames; playing = 0; }
    pos_frames = p;
}

void cd_mix(int16_t *out, int frames)
{
    memset(out, 0, frames * 4);
    if (!playing) return;
    uint32_t p = pos_frames, e = end_frames;
    int n = frames;
    if (p + n > e) n = (int)(e - p);
    if (bin && n > 0) {
        fseek(bin, (long)p * 4, SEEK_SET);
        size_t got = fread(out, 4, n, bin);
        for (size_t i = 0; i < got * 2; i++) out[i] = (int16_t)(out[i] * cd_volume / 256);
    }
    p += n;
    pos_frames = p;
    if (p >= e) playing = 0;
}
