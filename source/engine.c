#include "engine.h"
#include "synth.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define ESR ((float)SAMPLE_RATE)
#define TWO_PI 6.28318531f

// Faded Signal synth hooks (synth.c), called from the audio thread
void synth_seq_note(int id, int note, float amp, float gateSec, float pan, float bright, float atkMul, float relMul, int bank);
void synth_seq_release(int id);

// synth voice ids used by the sequencer (round-robin so long notes can overlap)
#define HEX_ID0    160   // 160..191
#define HEX_IDS    32
#define CHORD_ID0  202   // 202..249 (8 chords x 6 notes)
#define CHORD_SLOTS 8
#define FM_ID0     300   // 300..331 (the FM track)
#define FM_IDS     32

Engine g_groove;
void (*engine_midi_out)(uint8_t status, uint8_t d1, uint8_t d2) = NULL;
void (*engine_midi_rt)(uint8_t status) = NULL;

// ---------------------------------------------------------------- helpers
#define LUT_SIZE 1024
static float g_sin[LUT_SIZE + 1];
static bool  g_lutReady = false;

static void lut_init(void) {
    if (g_lutReady) return;
    for (int i = 0; i <= LUT_SIZE; i++) g_sin[i] = sinf(TWO_PI * i / LUT_SIZE);
    g_lutReady = true;
}

static inline float sinc(float x) {
    x -= floorf(x);
    float f = x * LUT_SIZE;
    int i = (int)f;
    float fr = f - i;
    return g_sin[i] + (g_sin[i + 1] - g_sin[i]) * fr;
}

static inline float wrap1(float p) { return p >= 1.0f ? p - 1.0f : p; }

static inline float softclip(float x) {
    if (x > 3.0f) x = 3.0f; else if (x < -3.0f) x = -3.0f;
    return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}

static inline float rnd(Engine *e) {
    uint32_t s = e->noise;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    e->noise = s;
    return (float)(int32_t)s * (1.0f / 2147483648.0f);
}
static inline uint32_t rndu(Engine *e) { rnd(e); return e->noise; }

static float decay_time(int d) { return 0.02f * powf(100.0f, d / 127.0f); } // 0.02..2 s
static float env_coef(float seconds) { return expf(-6.9f / (seconds * ESR)); }
static float onepole(float hz) {
    float a = 1.0f - expf(-TWO_PI * hz / ESR);
    return a > 0.99f ? 0.99f : a;
}

// ---------------------------------------------------------------- names
static const char *PARAM_NAMES[NUM_PARAMS] = { "PITCH", "DECAY", "COLOR", "SHAPE", "VOL", "PAN" };
static const char *MACHINE_NAMES[NUM_TRACKS] = { "KICK", "SNARE", "METAL", "PERC", "HEX", "CHORD", "FM" };
static const char *MACHINE_HINTS[NUM_TRACKS] = {
    "COLOR = pitch sweep   SHAPE = drive",
    "COLOR = noise mix   SHAPE = brightness",
    "COLOR = brightness   SHAPE = noise",
    "COLOR = FM amount   SHAPE = FM ratio",
    "HEX  LEN = length  DECAY = release  COLOR = filter  SHAPE = attack",
    "CHORD  LEN = length  DECAY = release  SHAPE = chord (top = IN KEY)",
    "FM  a second HEX with its own sound  LEN = length  SHAPE = attack",
};
static const char *USER_HINT = "USER KIT  PITCH = tune  DECAY = fade  COLOR = filter  SHAPE = drive";
static const char *CHORD_NAMES[NUM_CHORD_TYPES] = { "MAJ", "MIN", "MAJ7", "MIN7", "DOM7", "SUS2", "SUS4", "MIN9", "IN KEY" };
static const int CHORDS[NUM_CHORD_TYPES - 1][4] = {
    {0,4,7,12}, {0,3,7,12}, {0,4,7,11}, {0,3,7,10},
    {0,4,7,10}, {0,2,7,12}, {0,5,7,12}, {0,3,10,14},
};
static const int SPD_DIV[NUM_SPEEDS] = { 1, 2, 4, 8, 16 };   // 32nds a step
static const char *SPD_NAMES[NUM_SPEEDS] = { "2X", "1X", "1/2", "1/4", "1/8" };

// ---------------------------------------------------------------- drum kits
typedef struct {
    const char *name;
    uint8_t p[4][NUM_PARAMS];   // KICK, SNARE, METAL, PERC: PITCH DECAY COLOR SHAPE VOL PAN
    float lp;                   // drum bus low-pass (Hz)
    float drive;                // saturation
    int   bits;                 // sampler bit depth
    int   hold;                 // sample-rate reduction (repeat each sample n extra times)
    float detune;               // random pitch per hit (tape / sampler drift)
} Kit;

static const Kit KITS[NUM_KITS] = {
    { "Dusty MPC",  {{28,75,45,45,115,64},{40,48,72,35,95,62},{60,18,40,35,55,80},{45,40,55,40,70,44}}, 5500, 1.6f, 12, 0, 0.006f },
    { "Tape 808",   {{18,105,25,15,120,64},{55,45,90,55,85,64},{70,14,55,20,50,84},{70,35,20,20,70,40}}, 8000, 1.2f, 16, 0, 0.012f },
    { "Lo-Fi Rim",  {{35,55,50,60,110,64},{95,18,15,80,85,58},{50,22,30,70,55,76},{85,25,60,10,65,46}}, 3800, 1.8f, 9, 1, 0.008f },
    { "Muffled",    {{30,80,55,70,120,64},{45,60,80,90,100,64},{64,30,70,45,60,80},{40,50,45,50,75,44}}, 2400, 2.4f, 11, 0, 0.004f },
    { "Field Rec",  {{25,60,20,10,100,64},{50,80,95,25,70,60},{40,40,20,90,45,82},{60,30,30,30,70,40}}, 4500, 1.0f, 14, 0, 0.015f },
    { "Clean",      {{30,70,60,30,110,64},{50,55,75,70,95,64},{64,25,80,20,70,76},{50,50,50,40,85,48}}, 16000, 1.0f, 16, 0, 0.0f },
    // the FM-1 version's eight more
    { "Broken 909", {{40,65,70,60,115,64},{60,40,65,95,90,62},{85,10,90,15,55,80},{55,30,40,30,65,46}}, 11000, 1.4f, 14, 0, 0.003f },
    { "VHS Dub",    {{15,120,35,40,120,64},{35,90,60,30,80,60},{50,45,25,70,45,82},{30,80,70,60,75,42}}, 3000, 1.8f, 10, 1, 0.017f },
    { "Chip 8bit",  {{50,40,90,90,110,64},{90,25,30,100,85,64},{100,8,100,0,50,78},{100,20,90,110,70,48}}, 16000, 1.0f, 6, 2, 0.0f },
    { "Brushes",    {{22,55,20,10,112,64},{30,100,120,20,102,56},{30,60,15,120,40,86},{40,35,15,20,60,44}}, 6500, 1.0f, 16, 0, 0.004f },
    { "Industrial", {{35,70,90,127,120,64},{70,50,110,70,100,64},{20,70,110,100,70,74},{20,60,127,100,80,50}}, 9000, 3.0f, 12, 0, 0.0046f },
    { "Sub 808",    {{10,127,15,20,112,64},{65,35,95,60,80,64},{90,6,85,10,55,84},{75,15,40,15,60,40}}, 12000, 1.1f, 16, 0, 0.0f },
    { "Wooden",     {{55,25,30,20,118,64},{100,15,10,40,92,60},{75,12,20,5,55,80},{95,30,50,70,102,46}}, 7000, 1.0f, 15, 0, 0.0076f },
    { "Dreamy",     {{25,90,30,30,105,64},{40,110,85,15,70,58},{55,90,30,110,40,84},{45,90,60,50,65,42}}, 4200, 1.3f, 13, 0, 0.023f },
    // the user's samples: PITCH as recorded at 64, DECAY 127 the whole sample, COLOR open, SHAPE no drive
    { "User Kit",   {{64,127,127,0,112,64},{64,127,127,0,100,64},{64,127,127,0,80,64},{64,127,127,0,85,64}}, 18000, 1.0f, 16, 0, 0.0f },
};

// ---------------------------------------------------------------- the user kit
static int16_t *ukSmp[4];
static int ukLen[4], ukRate[4];
static int ukCount;
static char ukName[24] = "User Kit";

bool engine_user_kit_ok(void) { return ukCount > 0; }
const char *engine_user_kit_name(void) { return ukName; }

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

// a WAV (8/16/24-bit PCM, mono or stereo) -> mono 16-bit, at most 10 s
static int16_t *load_wav(const char *path, int *len, int *rate) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t h[12];
    int16_t *out = NULL;
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) { fclose(f); return NULL; }
    int ch = 0, bits = 0, sr = 0;
    uint8_t c[8];
    while (fread(c, 1, 8, f) == 8) {
        uint32_t sz = rd32(c + 4);
        if (!memcmp(c, "fmt ", 4)) {
            uint8_t fm[40]; uint32_t n = sz < 40 ? sz : 40;
            if (fread(fm, 1, n, f) != n) break;
            if (sz > n) fseek(f, sz - n, SEEK_CUR);
            if (rd16(fm) != 1 && rd16(fm) != 0xFFFE) break;   // PCM only
            ch = rd16(fm + 2); sr = (int)rd32(fm + 4); bits = rd16(fm + 14);
        } else if (!memcmp(c, "data", 4)) {
            if (!ch || (bits != 8 && bits != 16 && bits != 24) || sr < 4000 || sr > 96000) break;
            int bps = bits / 8 * ch;
            uint32_t frames = sz / bps, maxF = (uint32_t)sr * 10;
            if (frames > maxF) frames = maxF;
            uint8_t *raw = malloc(frames * bps);
            out = raw ? malloc(frames * 2 + 2) : NULL;
            if (!raw || !out || fread(raw, bps, frames, f) != frames) { free(raw); free(out); out = NULL; break; }
            for (uint32_t i = 0; i < frames; i++) {
                int32_t acc = 0;
                for (int k = 0; k < ch; k++) {
                    const uint8_t *s = raw + i * bps + k * (bits / 8);
                    int32_t v = bits == 8 ? ((int)s[0] - 128) << 8 : bits == 16 ? (int16_t)rd16(s) : (int16_t)rd16(s + 1);
                    acc += v;
                }
                out[i] = (int16_t)(acc / ch);
            }
            out[frames] = 0;
            free(raw);
            *len = (int)frames; *rate = sr;
            break;
        } else fseek(f, sz + (sz & 1), SEEK_CUR);
    }
    fclose(f);
    return out;
}

int engine_load_user_kit(const char *dir) {
    static const char *names[4] = { "KICK", "SNARE", "METAL", "PERC" };
    static const char *alt[4] = { "KCK", "SNR", "MTL", "PRC" };
    char path[160];
    ukCount = 0;
    for (int i = 0; i < 4; i++) {
        free(ukSmp[i]); ukSmp[i] = NULL; ukLen[i] = 0;
        for (int a = 0; a < 4 && !ukSmp[i]; a++) {
            snprintf(path, sizeof(path), "%s/%s.%s", dir, a & 1 ? alt[i] : names[i], a & 2 ? "WAV" : "wav");
            ukSmp[i] = load_wav(path, &ukLen[i], &ukRate[i]);
        }
        if (ukSmp[i]) ukCount++;
    }
    snprintf(path, sizeof(path), "%s/name.txt", dir);
    FILE *f = fopen(path, "r");
    snprintf(ukName, sizeof(ukName), "User Kit");
    if (f) {
        char b[24] = "";
        if (fgets(b, sizeof(b), f)) {
            int n = 0;
            while (b[n] >= ' ' && b[n] < 127 && n < 14) n++;
            b[n] = 0;
            if (n) snprintf(ukName, sizeof(ukName), "%s", b);
        }
        fclose(f);
    }
    return ukCount;
}

const char *engine_kit_name(int k) {
    if (k == KIT_USER) return ukName;
    return (k >= 0 && k < NUM_KITS) ? KITS[k].name : "?";
}

int engine_kit_step(int k, int d) {
    int n = ukCount ? NUM_KITS : NUM_KITS - 1;
    if (k >= n) k = 0;
    return ((k + d) % n + n) % n;
}

void engine_apply_kit(Pattern *p, int k) {
    if (k < 0 || k >= NUM_KITS) return;
    p->kit = (uint8_t)k;
    for (int t = 0; t < 4; t++) memcpy(p->params[t], KITS[k].p[t], NUM_PARAMS);
}

const char *engine_param_name(int p)   { return (p >= 0 && p < NUM_PARAMS) ? PARAM_NAMES[p] : "?"; }
const char *engine_machine_name(int m) { return (m >= 0 && m < NUM_TRACKS) ? MACHINE_NAMES[m] : "?"; }
const char *engine_machine_hint(int m) {
    if (m >= 0 && m < 4 && g_groove.pat.kit == KIT_USER) return USER_HINT;
    return (m >= 0 && m < NUM_TRACKS) ? MACHINE_HINTS[m] : "";
}
const char *engine_chord_name(int shape) { return CHORD_NAMES[shape * NUM_CHORD_TYPES / 128]; }
const char *engine_speed_name(int s) { return SPD_NAMES[s >= 0 && s < NUM_SPEEDS ? s : 1]; }

static void chance_ab(int c, int *a, int *b) {
    int i = c - 100;
    *b = 2;
    while (i >= *b) { i -= *b; (*b)++; }
    *a = i + 1;
}
void engine_chance_text(int c, char *out) {
    if (c <= 0) sprintf(out, "-");
    else if (c < 100) sprintf(out, "%d%%", c);
    else { int a, b; chance_ab(c, &a, &b); sprintf(out, "%d:%d", a, b); }
}

bool engine_is_synth(int t) { return t == M_HEX || t == M_CHORD || t == M_FM; }

bool engine_param_is_note(int track, int param) {
    return param == P_PITCH && engine_is_synth(track);
}

void engine_note_name(int note, char *out) {
    static const char names[12][3] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    if (note < 12) sprintf(out, "%s-1", names[note % 12]);
    else sprintf(out, "%s%d", names[note % 12], note / 12 - 1);
}

// ---------------------------------------------------------------- pattern
int engine_param_get(const Pattern *p, int t, int s, int param) {
    if (s >= 0 && s < NUM_STEPS && p->tr[t].locks[s][param] != LOCK_NONE)
        return p->tr[t].locks[s][param];
    return p->params[t][param];
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void engine_clear_stx(TrackSteps *tr, int s) { tr->cha[s] = 0; tr->nud[s] = 0; tr->rat[s] = 0; }

void engine_sanitize(Pattern *p) {
    p->tempo  = (uint16_t)clampi(p->tempo, 40, 240);
    p->swing  = (uint8_t)clampi(p->swing, 50, 75);
    p->master = (uint8_t)clampi(p->master, 0, 127);
    p->pages  = (uint8_t)clampi(p->pages, 1, NUM_PAGES);
    p->kit    = (uint8_t)clampi(p->kit, 0, NUM_KITS - 1);
    for (int k = 0; k < NUM_SYN; k++) if (p->snd[k] < -1 || p->snd[k] >= NPRESETS) p->snd[k] = -1;
    for (int t = 0; t < NUM_TRACKS; t++) {
        p->defLen[t] = (uint8_t)clampi(p->defLen[t], 1, NUM_STEPS);
        p->lcha[t] = (uint8_t)clampi(p->lcha[t], 0, NUM_CHANCE - 1);
        p->spd[t] = (uint8_t)clampi(p->spd[t], 0, NUM_SPEEDS - 1);
        p->mute[t] = p->mute[t] ? 1 : 0;
        for (int k = 0; k < NUM_PARAMS; k++) p->params[t][k] = (uint8_t)clampi(p->params[t][k], 0, 127);
        TrackSteps *tr = &p->tr[t];
        for (int s = 0; s < NUM_STEPS; s++) {
            tr->len[s] = (uint8_t)clampi(tr->len[s], 0, NUM_STEPS);
            tr->nv[s] = (uint8_t)clampi(tr->nv[s], 0, CHORD_MAX);
            for (int k = 0; k < CHORD_MAX; k++) tr->iv[s][k] = (int8_t)clampi(tr->iv[s][k], -24, 48);
            tr->steps[s] = tr->steps[s] ? 1 : 0;
            tr->vel[s] = (uint8_t)clampi(tr->vel[s], 1, 127);
            tr->cha[s] = (uint8_t)clampi(tr->cha[s], 0, NUM_CHANCE - 1);
            tr->nud[s] = (int8_t)clampi(tr->nud[s], -NUDGE_MAX, NUDGE_MAX);
            tr->rat[s] = (uint8_t)clampi(tr->rat[s], 0, RATCH_MAX);
            for (int k = 0; k < NUM_PARAMS; k++)
                if (tr->locks[s][k] != LOCK_NONE) tr->locks[s][k] = (int16_t)clampi(tr->locks[s][k], 0, 127);
        }
    }
}

static int first_fm_preset(void) {
    for (int i = 0; i < NPRESETS; i++) if (presets[i].eng == ENG_FM) return i;
    return -1;
}

void engine_default_pattern(Pattern *p) {
    memset(p, 0, sizeof(*p));
    static const uint8_t def[NUM_TRACKS][NUM_PARAMS] = {
        // PITCH DECAY COLOR SHAPE VOL PAN
        {  30,   70,   40,   40, 110,  64 },  // KICK
        {  45,   50,   70,   40,  90,  64 },  // SNARE
        {  64,   20,   50,   30,  55,  80 },  // METAL
        {  50,   45,   50,   40,  70,  44 },  // PERC
        {  62,   45,   64,   64,  90,  64 },  // HEX   (D4)
        {  50,  100,   64,  127,  80,  64 },  // CHORD (D3, in key)
        {  69,   60,   64,   64,  85,  72 },  // FM    (A4)
    };
    memcpy(p->params, def, sizeof(def));
    for (int t = 0; t < NUM_TRACKS; t++) {
        p->spd[t] = 1;
        for (int s = 0; s < NUM_STEPS; s++) {
            p->tr[t].vel[s] = 100;
            for (int k = 0; k < NUM_PARAMS; k++) p->tr[t].locks[s][k] = LOCK_NONE;
        }
    }
    static const char *grid[NUM_TRACKS] = {
        "x......x..x.....",
        "....x.......x...",
        "x.x.x.x.x.x.x.x.",
        ".......x.....x..",
        "x...x..x..x...x.",
        "x.......x.......",
        "................",
    };
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int s = 0; s < PAGE_STEPS; s++) p->tr[t].steps[s] = grid[t][s] == 'x';
    // a hazy little line in D dorian
    p->tr[M_HEX].locks[4][P_PITCH]  = 65;
    p->tr[M_HEX].locks[7][P_PITCH]  = 69;
    p->tr[M_HEX].locks[10][P_PITCH] = 67;
    p->tr[M_HEX].locks[14][P_PITCH] = 64;
    p->tr[M_CHORD].locks[8][P_PITCH] = 48;  // C maj7 in D dorian
    p->tempo = 88; p->swing = 60; p->master = 100; p->pages = 1;
    p->defLen[M_HEX] = 2; p->defLen[M_CHORD] = 8; p->defLen[M_FM] = 2;
    for (int t = 0; t < NUM_TRACKS; t++) if (!p->defLen[t]) p->defLen[t] = 1;
    p->tr[M_HEX].len[0] = 3; p->tr[M_HEX].len[4] = 2; p->tr[M_HEX].len[7] = 3; p->tr[M_HEX].len[10] = 4; p->tr[M_HEX].len[14] = 2;
    p->tr[M_CHORD].len[0] = 8; p->tr[M_CHORD].len[8] = 8;
    p->snd[0] = p->snd[1] = -1;
    p->snd[2] = (int8_t)first_fm_preset();
    engine_apply_kit(p, 0);
}

void engine_init(Engine *e) {
    lut_init();
    memset(e, 0, sizeof(*e));
    e->noise = 0x12345678u;
    e->step = -1;
    e->q = -1;
    e->playReq = -1;
    e->phase = -1;
    e->next = -1;
    e->rep = 1;
    e->used = 1;
    e->xvel = 1.0f; e->xdiv = 1; e->xmvel = 100;
    for (int t = 0; t < NUM_TRACKS; t++) { e->skipOnce[t] = -1; e->tstep[t] = -1; }
    e->diaRoot = 2; e->diaN = 7;
    static const int dorian[7] = { 0, 2, 3, 5, 7, 9, 10 };
    for (int i = 0; i < 7; i++) e->diaIv[i] = dorian[i];
    static const uint8_t gm[4] = { 36, 38, 42, 39 };
    memcpy(e->midiNote, gm, 4);
    engine_default_pattern(&e->pat);
    for (int p = 0; p < NUM_PATS; p++) e->bank[p] = e->pat;
}

void engine_set_playing(Engine *e, bool on) { e->playReq = on ? 1 : 0; }

void engine_audition(Engine *e, int track, int step) {
    if (track < 0 || track >= NUM_TRACKS) return;
    e->trigStep[track] = (int8_t)step;
    e->trigReq[track] = 1;
}

// ---------------------------------------------------------------- patterns
void engine_pat_store(Engine *e) { e->bank[e->cur] = e->pat; }

static void pat_switch(Engine *e, int nx) {
    uint16_t tempo = e->pat.tempo;           // the tempo is shared
    e->bank[e->cur] = e->pat;
    if (!(e->used >> nx & 1)) { e->bank[nx] = e->pat; e->used |= (uint8_t)(1 << nx); }   // a new one: a copy
    e->pat = e->bank[nx];
    e->pat.tempo = tempo;
    e->cur = nx;
    e->next = -1;
    e->loops = 0;
}

void engine_pat_pick(Engine *e, int p) {
    if (p < 0 || p >= NUM_PATS) return;
    if (!e->playing) { if (p != e->cur) pat_switch(e, p); e->next = -1; return; }
    e->next = p == e->cur ? -1 : p;
}

// at the end of the pattern (audio thread): 1 = another one took over
static int pat_end(Engine *e) {
    int nx = -1;
    e->loops++;
    if (e->next >= 0) nx = e->next;
    else if (e->chain && e->loops >= (e->rep ? e->rep : 1)) nx = e->cur + 1 > e->chain ? 0 : e->cur + 1;
    if (nx < 0 || nx == e->cur) { e->next = -1; if (nx == e->cur) e->loops = 0; return 0; }
    pat_switch(e, nx);
    return 1;
}

// ---------------------------------------------------------------- MIDI out (the audio thread)
#define MQ 32
static struct { int32_t left; uint8_t st, note; } moff[MQ];
static int moffN;
static void moff_at(int i) {
    if (engine_midi_out) engine_midi_out(moff[i].st, moff[i].note, 0);
    moff[i] = moff[--moffN];
}
static void midi_note(Engine *e, int t, int note, int lenSamples) {
    int ch = e->midiCh[t];
    if (!ch || !engine_midi_out || note < 0 || note > 127) return;
    uint8_t st = (uint8_t)(0x80 | (ch - 1));
    for (int i = 0; i < moffN; i++) if (moff[i].st == st && moff[i].note == note) { moff_at(i); break; }
    if (moffN >= MQ) moff_at(0);
    engine_midi_out((uint8_t)(0x90 | (ch - 1)), (uint8_t)note, e->xmvel);
    moff[moffN].left = lenSamples < 64 ? 64 : lenSamples; moff[moffN].st = st; moff[moffN].note = (uint8_t)note; moffN++;
}
static void midi_tick(int n) { for (int i = 0; i < moffN;) { moff[i].left -= n; if (moff[i].left <= 0) moff_at(i); else i++; } }
static void midi_all_off(void) { while (moffN) moff_at(0); }
static void midi_rt(uint8_t b) { if (engine_midi_rt) engine_midi_rt(b); }

// ---------------------------------------------------------------- HEX / CHORD / FM -> synth
int engine_length(const Pattern *p) { return clampi(p->pages, 1, NUM_PAGES) * PAGE_STEPS; }
int engine_note_len(const Pattern *p, int t, int s) {
    int l = (s >= 0 && s < NUM_STEPS) ? p->tr[t].len[s] : 0;
    if (!l) l = p->defLen[t];
    return clampi(l, 1, NUM_STEPS);
}
float engine_decay_seconds(int d) { return decay_time(d); }

static void chord_notes(Engine *e, int root, int type, int *out, int *n);
int engine_chord_notes(Engine *e, int root, int shape, int *out) {
    int n = 0;
    chord_notes(e, clampi(root, 24, 100), shape * NUM_CHORD_TYPES / 128, out, &n);
    return n;
}

int engine_step_chord(Engine *e, int s, int *out) {
    const Pattern *p = &e->pat;
    int root = engine_param_get(p, M_CHORD, s, P_PITCH);
    int nv = (s >= 0 && s < NUM_STEPS) ? p->tr[M_CHORD].nv[s] : 0;
    if (nv > 0) {   // a played chord: exactly the notes you played
        if (nv > CHORD_MAX) nv = CHORD_MAX;
        for (int k = 0; k < nv; k++) out[k] = clampi(root + p->tr[M_CHORD].iv[s][k], 12, 120);
        return nv;
    }
    return engine_chord_notes(e, root, engine_param_get(p, M_CHORD, s, P_SHAPE), out);
}

static void chord_notes(Engine *e, int root, int type, int *out, int *n) {
    if (type < NUM_CHORD_TYPES - 1) {
        for (int i = 0; i < 4; i++) out[i] = root + CHORDS[type][i];
        *n = 4;
        return;
    }
    // IN KEY: snap root to the HEX tab's scale, stack thirds (1-3-5-7) plus a low root
    int N = e->diaN < 1 ? 7 : e->diaN;
    int pc = (root - e->diaRoot + 120) % 12, r = 0;
    for (int i = 0; i < N; i++) if (e->diaIv[i] <= pc) r = i;
    int tonic = root - pc;   // tonic of this octave (scale root)
    for (int k = 0; k < 4; k++) {
        int d = r + k * 2;
        out[k] = tonic + e->diaIv[d % N] + 12 * (d / N);
    }
    out[4] = tonic + e->diaIv[r] - 12;
    *n = 5;
}

static double step_samples(const Engine *e) { return (double)SAMPLE_RATE * 60.0 / (e->pat.tempo * 4.0); }   // a 16th

static void trigger_synth(Engine *e, int t, int step, int *v, float velGain) {
    float vol = v[P_VOL] / 127.0f;
    float mv = e->pat.master / 127.0f;
    float amp = vol * vol * velGain * 1.6f * mv * mv;
    float pan = (v[P_PAN] / 127.0f * 2.0f - 1.0f) * 0.8f;
    float bright = (v[P_COLOR] - 64) / 32.0f;          // +-2 octaves of cutoff
    // LEN (steps of the track's speed) = how long the note is held; DECAY = release tail (64 = the patch's own)
    int spd = e->pat.spd[t] < NUM_SPEEDS ? e->pat.spd[t] : 1;
    float stepSec = (float)(step_samples(e) * SPD_DIV[spd] / 2.0 / SAMPLE_RATE);
    float gate = engine_note_len(&e->pat, t, step) * stepSec - 0.004f;
    if (e->xdiv > 1) gate /= (float)e->xdiv;            // a ratchet: each hit its share
    if (gate < 0.01f) gate = 0.01f;
    int gateS = (int)(gate * SAMPLE_RATE);
    float rel = powf(4.0f, (v[P_DECAY] - 64) / 64.0f);
    int bank = t - M_HEX + 1;
    if (t == M_HEX || t == M_FM) {
        float atk = powf(4.0f, (v[P_SHAPE] - 64) / 64.0f);
        int id;
        if (t == M_HEX) { id = HEX_ID0 + e->hexSlot; e->hexSlot = (e->hexSlot + 1) % HEX_IDS; }
        else { id = FM_ID0 + e->fmSlot; e->fmSlot = (e->fmSlot + 1) % FM_IDS; }
        int note = clampi(v[P_PITCH], 12, 120);
        synth_seq_note(id, note, amp, gate, pan, bright, atk, rel, bank);
        midi_note(e, t, note, gateS);
    } else {
        int notes[CHORD_MAX], n = 0;
        if (step >= 0 && e->pat.tr[M_CHORD].nv[step]) n = engine_step_chord(e, step, notes);
        else chord_notes(e, clampi(v[P_PITCH], 24, 100), v[P_SHAPE] * NUM_CHORD_TYPES / 128, notes, &n);
        int base = CHORD_ID0 + e->chordSlot * CHORD_MAX; e->chordSlot = (e->chordSlot + 1) % CHORD_SLOTS;
        float g = n > 5 ? 0.5f : 0.55f;
        for (int k = 0; k < n; k++) {
            synth_seq_note(base + k, clampi(notes[k], 12, 120), amp * g, gate,
                           pan + (k - (n - 1) * 0.5f) * 0.12f, bright, 1.0f, rel, bank);
            midi_note(e, t, clampi(notes[k], 12, 120), gateS);
        }
    }
}

// ---------------------------------------------------------------- drum voices
static const float PERC_RATIOS[8] = { 0.5f, 1.0f, 1.41f, 2.0f, 2.76f, 3.5f, 4.2f, 5.4f };
static const float METAL_RATIOS[6] = { 1.0f, 1.4827f, 1.8004f, 2.5464f, 2.6302f, 3.8970f };
#define T_SAMPLE 100   // a voice playing a user kit sample

void engine_trigger(Engine *e, int t, int step) {
    if (t < 0 || t >= NUM_TRACKS) return;
    const Pattern *p = &e->pat;
    int v[NUM_PARAMS];
    for (int k = 0; k < NUM_PARAMS; k++) v[k] = engine_param_get(p, t, step, k);
    float velGain = ((step >= 0) ? p->tr[t].vel[step] / 100.0f : 1.0f) * e->xvel;
    e->flash[t] = 6;

    if (engine_is_synth(t)) { trigger_synth(e, t, step, v, velGain); return; }
    const Kit *kit = &KITS[e->pat.kit < NUM_KITS ? e->pat.kit : 0];
    float drift = 1.0f + rnd(e) * kit->detune;
    {   // MIDI: the drum's note, a short gate
        int spd = p->spd[t] < NUM_SPEEDS ? p->spd[t] : 1;
        midi_note(e, t, e->midiNote[t], (int)(step_samples(e) * SPD_DIV[spd] / 4.0 / e->xdiv));
    }

    GVoice *vo = &e->voices[t];
    memset(vo, 0, sizeof(*vo));
    vo->active = true;
    vo->type = t;
    vo->atk = 8;
    float dec = decay_time(v[P_DECAY]);
    vo->env = 1.0f;
    vo->envMul = env_coef(dec);
    float vol = (v[P_VOL] / 127.0f); vol *= vol; vol *= velGain;
    float pan = v[P_PAN] / 127.0f;
    vo->gainL = vol * sqrtf(2.0f * (1.0f - pan)); if (vo->gainL > vol) vo->gainL = vol;
    vo->gainR = vol * sqrtf(2.0f * pan);          if (vo->gainR > vol) vo->gainR = vol;
    float c = v[P_COLOR] / 127.0f, s = v[P_SHAPE] / 127.0f;

    if (e->pat.kit == KIT_USER) {   // the user's sample: PITCH +-2 octaves, DECAY fades (127 whole), COLOR low-pass, SHAPE drive
        if (!ukSmp[t]) { vo->active = false; return; }
        vo->type = T_SAMPLE;
        vo->smp = ukSmp[t]; vo->smpLen = ukLen[t];
        vo->sinc = (float)ukRate[t] / ESR * powf(2.0f, (v[P_PITCH] - 64) / 32.0f);
        vo->envMul = v[P_DECAY] >= 127 ? 1.0f : env_coef(dec);
        vo->a1 = v[P_COLOR] >= 127 ? 1.0f : onepole(150.0f * powf(2.0f, c * 7.0f));
        vo->drive = 1.0f + s * 6.0f;
        vo->atk = 0;
        return;
    }

    switch (t) {
    case M_KICK:
        vo->base = (30.0f + v[P_PITCH] * 0.7f) * drift;
        vo->sweep = c * 8.0f;
        vo->pEnv = 1.0f; vo->pMul = env_coef(0.09f);
        vo->drive = 1.0f + s * 5.0f;
        break;
    case M_SNARE:
        vo->base = (100.0f + v[P_PITCH] * 2.5f) * drift;
        vo->sweep = 0.5f; vo->pEnv = 1.0f; vo->pMul = env_coef(0.05f);
        vo->env2 = 1.0f; vo->env2Mul = env_coef(dec * 0.4f + 0.01f);
        vo->mix = c;
        vo->a1 = onepole(500.0f * powf(16.0f, s));
        break;
    case M_METAL: {
        float k = 205.3f * powf(2.0f, (v[P_PITCH] - 64) / 32.0f) * drift;
        for (int i = 0; i < 6; i++) vo->inc[i] = k * METAL_RATIOS[i] / ESR;
        vo->a1 = onepole(2000.0f * powf(6.0f, c));
        vo->mix = s;
        break; }
    case M_PERC:
        vo->base = 50.0f * powf(16.0f, v[P_PITCH] / 127.0f) * drift;
        vo->ratio = PERC_RATIOS[v[P_SHAPE] * 8 / 128];
        vo->idx = c * 6.0f;
        vo->env2 = 1.0f; vo->env2Mul = env_coef(dec * 0.3f + 0.01f);
        vo->sweep = 0.6f; vo->pEnv = 1.0f; vo->pMul = env_coef(0.06f);
        break;
    }
}

static float voice_tick(Engine *e, GVoice *v) {
    float out = 0.0f;
    switch (v->type) {
    case T_SAMPLE: {
        int i = (int)v->spos;
        if (i >= v->smpLen) { v->active = false; return 0.0f; }
        float fr = v->spos - (float)i;
        float x = (v->smp[i] + (v->smp[i + 1] - v->smp[i]) * fr) * (1.0f / 32768.0f);
        v->spos += v->sinc;
        if (v->a1 < 1.0f) { v->z1 += v->a1 * (x - v->z1); v->z2 += v->a1 * (v->z1 - v->z2); x = v->z2; }
        if (v->drive > 1.01f) x = softclip(x * v->drive) / softclip(v->drive);
        out = x * v->env;
        v->env *= v->envMul;
        if (v->env < 0.0003f) v->active = false;
        return out; }
    case M_KICK: {
        float f = v->base * (1.0f + v->sweep * v->pEnv);
        v->pEnv *= v->pMul;
        v->ph[0] = wrap1(v->ph[0] + f / ESR);
        out = softclip(sinc(v->ph[0]) * v->env * v->drive) * 0.95f;
        break; }
    case M_SNARE: {
        float f = v->base * (1.0f + v->sweep * v->pEnv);
        v->pEnv *= v->pMul;
        v->ph[0] = wrap1(v->ph[0] + f / ESR);
        v->ph[1] = wrap1(v->ph[1] + f * 1.47f / ESR);
        float tone = (sinc(v->ph[0]) + 0.5f * sinc(v->ph[1])) * 0.67f * v->env2;
        v->env2 *= v->env2Mul;
        float n = rnd(e);
        v->z1 += v->a1 * (n - v->z1);
        float hp = n - v->z1;
        out = tone * (1.0f - v->mix) + hp * v->mix * v->env * 1.3f;
        break; }
    case M_METAL: {
        float sum = 0.0f;
        for (int i = 0; i < 6; i++) {
            v->ph[i] = wrap1(v->ph[i] + v->inc[i]);
            sum += v->ph[i] < 0.5f ? 1.0f : -1.0f;
        }
        float x = sum * (1.0f / 6.0f) * (1.0f - v->mix) + rnd(e) * v->mix;
        v->z1 += v->a1 * (x - v->z1); float h1 = x - v->z1;
        v->z2 += v->a1 * (h1 - v->z2); float h2 = h1 - v->z2;
        out = h2 * v->env * 1.6f;
        break; }
    case M_PERC: {
        float f = v->base * (1.0f + v->sweep * v->pEnv);
        v->pEnv *= v->pMul;
        v->ph[0] = wrap1(v->ph[0] + f / ESR);
        v->ph[1] = wrap1(v->ph[1] + f * v->ratio / ESR);
        float mod = v->idx * v->env2 * sinc(v->ph[1]) * (1.0f / TWO_PI);
        v->env2 *= v->env2Mul;
        out = sinc(v->ph[0] + mod) * v->env;
        break; }
    }
    if (v->age < v->atk) out *= (float)v->age / (float)v->atk;
    v->age++;
    v->env *= v->envMul;
    if (v->env < 0.0003f && v->age > v->atk) v->active = false;
    return out;
}

// ---------------------------------------------------------------- the sequencer: 32nds; each track steps at its speed
static double q_length(const Engine *e, int q) {   // a 32nd (swing: on the 16ths)
    double sps = step_samples(e);
    double sw = e->pat.swing / 100.0;
    int s = q >> 1;
    return ((s & 1) ? 2.0 * sps * (1.0 - sw) : 2.0 * sps * sw) / 2.0;
}

static int chance_hit(Engine *e, int t, int st, int loop) {
    int c = e->pat.tr[t].cha[st] ? e->pat.tr[t].cha[st] : e->pat.lcha[t];   // the step's, else the track's
    if (!c) return 1;
    if (c < 100) return (int)(rndu(e) % 100u) < c;
    int a, b; chance_ab(c, &a, &b);
    return loop % b == a - 1;
}

static void sched(Engine *e, int t, int st, int loop, int32_t at, int32_t L) {   // a step's hits, from now
    const TrackSteps *tr = &e->pat.tr[t];
    if (!tr->steps[st] || e->pat.mute[t] || !chance_hit(e, t, st, loop)) return;
    int r = tr->rat[st] < 2 ? 1 : tr->rat[st];
    for (int k = 0; k < r; k++) {
        if (e->pqn[t] >= PQ_N) return;
        PendingHit *h = &e->pq[t][e->pqn[t]++];
        h->w = at + k * L / r; h->st = (uint8_t)st; h->r = (uint8_t)r;
    }
}

static void fire(Engine *e, int t, int st, int r) {
    e->xdiv = r;
    e->xmvel = e->pat.tr[t].vel[st];
    engine_trigger(e, t, st);
    e->xdiv = 1; e->xmvel = 100;
}

void engine_process(Engine *e, float *L, float *R, int frames) {
    e->barHit = -1;
    int req = e->playReq;
    if (req >= 0) {
        e->playReq = -1;
        bool was = e->playing;
        e->playing = req == 1;
        if (e->playing && !was) {
            e->step = -1; e->q = -1; e->countdown = 0.0; e->loops = 0; e->clkN = 0;
            for (int t = 0; t < NUM_TRACKS; t++) { e->skipOnce[t] = -1; e->tstep[t] = -1; e->pqn[t] = 0; }
            midi_rt(0xFA);
        }
        else if (!e->playing && was) {
            for (int k = 0; k < HEX_IDS; k++) synth_seq_release(HEX_ID0 + k);
            for (int k = 0; k < FM_IDS; k++) synth_seq_release(FM_ID0 + k);
            for (int k = 0; k < CHORD_SLOTS * CHORD_MAX; k++) synth_seq_release(CHORD_ID0 + k);
            midi_all_off();
            e->clkN = 0;
            for (int t = 0; t < NUM_TRACKS; t++) { e->tstep[t] = -1; e->pqn[t] = 0; }
            midi_rt(0xFC);
        }
    }
    for (int b = 0; b < NUM_SYN; b++) g_lane_preset[b + 1] = e->pat.snd[b];
    for (int t = 0; t < NUM_TRACKS; t++)
        if (e->trigReq[t]) { e->trigReq[t] = 0; engine_trigger(e, t, e->trigStep[t]); }
    if (moffN) midi_tick(frames);

    float mv = e->pat.master / 127.0f; mv *= mv;
    for (int i = 0; i < frames; i++) {
        if (e->playing) {
            e->countdown -= 1.0;
            if (e->countdown <= 0.0) {   // a 32nd: the tracks whose step it is
                int q = e->q + 1, len = engine_length(&e->pat);
                if (q && !(q & 1) && (q >> 1) % len == 0 && pat_end(e)) {   // the next pattern: from its top
                    q = 0; len = engine_length(&e->pat);
                    for (int t = 0; t < NUM_TRACKS; t++) e->tstep[t] = -1;
                }
                if (!(q & 1) && (q >> 1) % len == 0) {
                    e->barHit = i;
                    if (e->queued) { e->pat.tr[e->queuedTrack] = e->queuedSteps; e->queued = false; }
                }
                double sps = step_samples(e);
                for (int t = 0; t < NUM_TRACKS; t++) {
                    int d = SPD_DIV[e->pat.spd[t] < NUM_SPEEDS ? e->pat.spd[t] : 1];
                    if (q % d) continue;
                    int st = (q / d) % len, loop = (q / d) / len, first = e->tstep[t] < 0;
                    e->tstep[t] = st;
                    int32_t Ls = (int32_t)(d * sps / 2.0);   // the track's step, in samples
                    int nd = e->pat.tr[t].nud[st];
                    if (e->skipOnce[t] == st) e->skipOnce[t] = -1;   // just played live
                    else if (nd >= 0 || first) sched(e, t, st, loop, nd > 0 ? nd * Ls / 24 : 0, Ls);
                    int nx = (st + 1) % len;                          // an early one: a step ahead
                    nd = e->pat.tr[t].nud[nx];
                    if (nd < 0) sched(e, t, nx, nx ? loop : loop + 1, Ls + nd * Ls / 24, Ls);
                }
                if (!(q & 1)) {   // a 16th on the grid: the clock's tick, five more to come (straight: swing moves steps)
                    midi_rt(0xF8);
                    e->clkInt = (int)(sps / 6.0); e->clkLeft = e->clkInt; e->clkN = 5;
                    e->step = (q >> 1) % len;
                }
                e->countdown += q_length(e, q);
                e->q = q;
            }
            for (int t = 0; t < NUM_TRACKS; t++)   // the hits whose time has come
                for (int k = 0; k < e->pqn[t];) {
                    if (--e->pq[t][k].w < 0) {
                        int st = e->pq[t][k].st, r = e->pq[t][k].r;
                        e->pq[t][k] = e->pq[t][--e->pqn[t]];
                        fire(e, t, st, r);
                    } else k++;
                }
            if (e->clkN && --e->clkLeft <= 0) { midi_rt(0xF8); e->clkN--; e->clkLeft += e->clkInt; }
        }
        // drums: through the kit's bus
        const Kit *kit = &KITS[e->pat.kit < NUM_KITS ? e->pat.kit : 0];
        float l = 0.0f, r = 0.0f;
        for (int t = 0; t < M_HEX; t++) {
            GVoice *v = &e->voices[t];
            if (!v->active) continue;
            float s = voice_tick(e, v);
            l += s * v->gainL;
            r += s * v->gainR;
        }
        // kit character: saturation -> sampler crush -> low-pass
        static int lpKit = -1; static float lpA;
        if (lpKit != e->pat.kit) { lpKit = e->pat.kit; lpA = onepole(kit->lp); }
        const float drive = kit->drive;
        const float qz = kit->bits < 16 ? (float)(1 << (kit->bits - 1)) : 0.0f;
        if (drive > 1.0f) { l = softclip(l * drive) / drive * 1.3f; r = softclip(r * drive) / drive * 1.3f; }
        if (e->busHold++ >= kit->hold) {
            e->busHold = 0;
            e->busHoldL = qz > 0.0f ? floorf(l * qz + 0.5f) / qz : l;
            e->busHoldR = qz > 0.0f ? floorf(r * qz + 0.5f) / qz : r;
        }
        e->busL1 += lpA * (e->busHoldL - e->busL1); e->busL2 += lpA * (e->busL1 - e->busL2);
        e->busR1 += lpA * (e->busHoldR - e->busR1); e->busR2 += lpA * (e->busR1 - e->busR2);
        L[i] += e->busL2 * mv * 0.75f;
        R[i] += e->busR2 * mv * 0.75f;
    }
    if (e->playing && e->q >= 0) {
        double ql = q_length(e, e->q);
        double f = ((e->q & 1) ? 0.5 : 0.0) + 0.5 * (1.0 - e->countdown / ql);
        int fi = (int)(f * 1024.0); fi = clampi(fi, 0, 1023);
        e->phase = e->step * 1024 + fi;
    } else e->phase = -1;
}
