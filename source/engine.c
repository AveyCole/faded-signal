#include "engine.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

#define ESR ((float)SAMPLE_RATE)
#define TWO_PI 6.28318531f

// Faded Signal synth hooks (synth.c), called from the audio thread
void synth_seq_note(int id, int note, float amp, float gateSec, float pan, float bright, float atkMul, float relMul);
void synth_seq_release(int id);

// synth voice ids used by the sequencer (round-robin so long notes can overlap)
#define HEX_ID0    160   // 160..191
#define HEX_IDS    32
#define CHORD_ID0  202   // 202..249 (8 chords x 6 notes)
#define CHORD_SLOTS 8

Engine g_groove;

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

static float decay_time(int d) { return 0.02f * powf(100.0f, d / 127.0f); } // 0.02..2 s
static float env_coef(float seconds) { return expf(-6.9f / (seconds * ESR)); }
static float onepole(float hz) {
    float a = 1.0f - expf(-TWO_PI * hz / ESR);
    return a > 0.99f ? 0.99f : a;
}

// ---------------------------------------------------------------- names
static const char *PARAM_NAMES[NUM_PARAMS] = { "PITCH", "DECAY", "COLOR", "SHAPE", "VOL", "PAN" };
static const char *MACHINE_NAMES[NUM_TRACKS] = { "KICK", "SNARE", "METAL", "PERC", "HEX", "CHORD" };
static const char *MACHINE_HINTS[NUM_TRACKS] = {
    "COLOR = pitch sweep   SHAPE = drive",
    "COLOR = noise mix   SHAPE = brightness",
    "COLOR = brightness   SHAPE = noise",
    "COLOR = FM amount   SHAPE = FM ratio",
    "HEX  LEN = length  DECAY = release  COLOR = filter  SHAPE = attack",
    "CHORD  LEN = length  DECAY = release  SHAPE = chord (top = IN KEY)",
};
static const char *CHORD_NAMES[NUM_CHORD_TYPES] = { "MAJ", "MIN", "MAJ7", "MIN7", "DOM7", "SUS2", "SUS4", "MIN9", "IN KEY" };
static const int CHORDS[NUM_CHORD_TYPES - 1][4] = {
    {0,4,7,12}, {0,3,7,12}, {0,4,7,11}, {0,3,7,10},
    {0,4,7,10}, {0,2,7,12}, {0,5,7,12}, {0,3,10,14},
};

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
};

const char *engine_kit_name(int k) { return (k >= 0 && k < NUM_KITS) ? KITS[k].name : "?"; }

void engine_apply_kit(Pattern *p, int k) {
    if (k < 0 || k >= NUM_KITS) return;
    p->kit = (uint8_t)k;
    for (int t = 0; t < 4; t++) memcpy(p->params[t], KITS[k].p[t], NUM_PARAMS);
}

const char *engine_param_name(int p)   { return (p >= 0 && p < NUM_PARAMS) ? PARAM_NAMES[p] : "?"; }
const char *engine_machine_name(int m) { return (m >= 0 && m < NUM_TRACKS) ? MACHINE_NAMES[m] : "?"; }
const char *engine_machine_hint(int m) { return (m >= 0 && m < NUM_TRACKS) ? MACHINE_HINTS[m] : ""; }
const char *engine_chord_name(int shape) { return CHORD_NAMES[shape * NUM_CHORD_TYPES / 128]; }

bool engine_param_is_note(int track, int param) {
    return param == P_PITCH && (track == M_HEX || track == M_CHORD);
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

void engine_sanitize(Pattern *p) {
    p->tempo  = (uint16_t)clampi(p->tempo, 40, 240);
    p->swing  = (uint8_t)clampi(p->swing, 50, 75);
    p->master = (uint8_t)clampi(p->master, 0, 127);
    p->pages  = (uint8_t)clampi(p->pages, 1, NUM_PAGES);
    p->kit    = (uint8_t)clampi(p->kit, 0, NUM_KITS - 1);
    for (int t = 0; t < NUM_TRACKS; t++) {
        p->defLen[t] = (uint8_t)clampi(p->defLen[t], 1, NUM_STEPS);
        for (int s = 0; s < NUM_STEPS; s++) {
            p->tr[t].len[s] = (uint8_t)clampi(p->tr[t].len[s], 0, NUM_STEPS);
            p->tr[t].nv[s] = (uint8_t)clampi(p->tr[t].nv[s], 0, CHORD_MAX);
            for (int k = 0; k < CHORD_MAX; k++) p->tr[t].iv[s][k] = (int8_t)clampi(p->tr[t].iv[s][k], -24, 48);
        }
    }
    for (int t = 0; t < NUM_TRACKS; t++) {
        p->mute[t] = p->mute[t] ? 1 : 0;
        for (int k = 0; k < NUM_PARAMS; k++) p->params[t][k] = (uint8_t)clampi(p->params[t][k], 0, 127);
        for (int s = 0; s < NUM_STEPS; s++) {
            TrackSteps *tr = &p->tr[t];
            tr->steps[s] = tr->steps[s] ? 1 : 0;
            tr->vel[s] = (uint8_t)clampi(tr->vel[s], 1, 127);
            for (int k = 0; k < NUM_PARAMS; k++)
                if (tr->locks[s][k] != LOCK_NONE) tr->locks[s][k] = (int16_t)clampi(tr->locks[s][k], 0, 127);
        }
    }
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
    };
    memcpy(p->params, def, sizeof(def));
    for (int t = 0; t < NUM_TRACKS; t++)
        for (int s = 0; s < NUM_STEPS; s++) {
            p->tr[t].vel[s] = 100;
            for (int k = 0; k < NUM_PARAMS; k++) p->tr[t].locks[s][k] = LOCK_NONE;
        }
    static const char *grid[NUM_TRACKS] = {
        "x......x..x.....",
        "....x.......x...",
        "x.x.x.x.x.x.x.x.",
        ".......x.....x..",
        "x...x..x..x...x.",
        "x.......x.......",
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
    p->defLen[M_HEX] = 2; p->defLen[M_CHORD] = 8;
    for (int t = 0; t < NUM_TRACKS; t++) if (!p->defLen[t]) p->defLen[t] = 1;
    p->tr[M_HEX].len[0] = 3; p->tr[M_HEX].len[4] = 2; p->tr[M_HEX].len[7] = 3; p->tr[M_HEX].len[10] = 4; p->tr[M_HEX].len[14] = 2;
    p->tr[M_CHORD].len[0] = 8; p->tr[M_CHORD].len[8] = 8;
    engine_apply_kit(p, 0);
}

void engine_init(Engine *e) {
    lut_init();
    memset(e, 0, sizeof(*e));
    e->noise = 0x12345678u;
    e->step = -1;
    e->playReq = -1;
    e->phase = -1;
    for (int t = 0; t < NUM_TRACKS; t++) e->skipOnce[t] = -1;
    e->diaRoot = 2; e->diaN = 7;
    static const int dorian[7] = { 0, 2, 3, 5, 7, 9, 10 };
    for (int i = 0; i < 7; i++) e->diaIv[i] = dorian[i];
    engine_default_pattern(&e->pat);
}

void engine_set_playing(Engine *e, bool on) { e->playReq = on ? 1 : 0; }

void engine_audition(Engine *e, int track, int step) {
    if (track < 0 || track >= NUM_TRACKS) return;
    e->trigStep[track] = (int8_t)step;
    e->trigReq[track] = 1;
}

// ---------------------------------------------------------------- HEX / CHORD -> synth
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

static void trigger_synth(Engine *e, int t, int step, int *v, float velGain) {
    float vol = v[P_VOL] / 127.0f;
    float mv = e->pat.master / 127.0f;
    float amp = vol * vol * velGain * 1.6f * mv * mv;
    float pan = (v[P_PAN] / 127.0f * 2.0f - 1.0f) * 0.8f;
    float bright = (v[P_COLOR] - 64) / 32.0f;          // +-2 octaves of cutoff
    // LEN (steps) = how long the note is held; DECAY = release tail (64 = the patch's own)
    float stepSec = 60.0f / (e->pat.tempo * 4.0f);
    float gate = engine_note_len(&e->pat, t, step) * stepSec - 0.004f;
    if (gate < 0.01f) gate = 0.01f;
    float rel = powf(4.0f, (v[P_DECAY] - 64) / 64.0f);
    if (t == M_HEX) {
        float atk = powf(4.0f, (v[P_SHAPE] - 64) / 64.0f);
        int id = HEX_ID0 + e->hexSlot; e->hexSlot = (e->hexSlot + 1) % HEX_IDS;
        synth_seq_note(id, clampi(v[P_PITCH], 12, 120), amp, gate, pan, bright, atk, rel);
    } else {
        int notes[CHORD_MAX], n = 0;
        if (step >= 0 && e->pat.tr[M_CHORD].nv[step]) n = engine_step_chord(e, step, notes);
        else chord_notes(e, clampi(v[P_PITCH], 24, 100), v[P_SHAPE] * NUM_CHORD_TYPES / 128, notes, &n);
        int base = CHORD_ID0 + e->chordSlot * CHORD_MAX; e->chordSlot = (e->chordSlot + 1) % CHORD_SLOTS;
        float g = n > 5 ? 0.5f : 0.55f;
        for (int k = 0; k < n; k++)
            synth_seq_note(base + k, clampi(notes[k], 12, 120), amp * g, gate,
                           pan + (k - (n - 1) * 0.5f) * 0.12f, bright, 1.0f, rel);
    }
}

// ---------------------------------------------------------------- drum voices
static const float PERC_RATIOS[8] = { 0.5f, 1.0f, 1.41f, 2.0f, 2.76f, 3.5f, 4.2f, 5.4f };
static const float METAL_RATIOS[6] = { 1.0f, 1.4827f, 1.8004f, 2.5464f, 2.6302f, 3.8970f };

void engine_trigger(Engine *e, int t, int step) {
    if (t < 0 || t >= NUM_TRACKS) return;
    const Pattern *p = &e->pat;
    int v[NUM_PARAMS];
    for (int k = 0; k < NUM_PARAMS; k++) v[k] = engine_param_get(p, t, step, k);
    float velGain = (step >= 0) ? p->tr[t].vel[step] / 100.0f : 1.0f;
    e->flash[t] = 6;

    if (t == M_HEX || t == M_CHORD) { trigger_synth(e, t, step, v, velGain); return; }
    const Kit *kit = &KITS[e->pat.kit < NUM_KITS ? e->pat.kit : 0];
    float drift = 1.0f + rnd(e) * kit->detune;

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

static double step_length(const Engine *e, int step) {
    double sps = (double)SAMPLE_RATE * 60.0 / (e->pat.tempo * 4.0);
    double sw = e->pat.swing / 100.0;
    return (step & 1) ? 2.0 * sps * (1.0 - sw) : 2.0 * sps * sw;
}

void engine_process(Engine *e, float *L, float *R, int frames) {
    e->barHit = -1;
    int req = e->playReq;
    if (req >= 0) {
        e->playReq = -1;
        e->playing = req == 1;
        if (e->playing) {
            e->step = -1; e->countdown = 0.0;
            for (int t = 0; t < NUM_TRACKS; t++) e->skipOnce[t] = -1;
        }
        else {
            for (int k = 0; k < HEX_IDS; k++) synth_seq_release(HEX_ID0 + k);
            for (int k = 0; k < CHORD_SLOTS * CHORD_MAX; k++) synth_seq_release(CHORD_ID0 + k);
        }
    }
    for (int t = 0; t < NUM_TRACKS; t++)
        if (e->trigReq[t]) { e->trigReq[t] = 0; engine_trigger(e, t, e->trigStep[t]); }

    float mv = e->pat.master / 127.0f; mv *= mv;
    const Kit *kit = &KITS[e->pat.kit < NUM_KITS ? e->pat.kit : 0];
    const float lpA = onepole(kit->lp), drive = kit->drive;
    const float q = kit->bits < 16 ? (float)(1 << (kit->bits - 1)) : 0.0f;
    for (int i = 0; i < frames; i++) {
        if (e->playing) {
            e->countdown -= 1.0;
            if (e->countdown <= 0.0) {
                int st = (e->step + 1) % engine_length(&e->pat);
                if (st == 0) e->barHit = i;
                if (st == 0 && e->queued) {
                    e->pat.tr[e->queuedTrack] = e->queuedSteps;
                    e->queued = false;
                }
                for (int t = 0; t < NUM_TRACKS; t++) {
                    if (e->skipOnce[t] == st) { e->skipOnce[t] = -1; continue; }   // just played live
                    if (e->pat.tr[t].steps[st] && !e->pat.mute[t]) engine_trigger(e, t, st);
                }
                e->countdown += step_length(e, st);
                e->step = st;
            }
        }
        float l = 0.0f, r = 0.0f;
        for (int t = 0; t < M_HEX; t++) {
            GVoice *v = &e->voices[t];
            if (!v->active) continue;
            float s = voice_tick(e, v);
            l += s * v->gainL;
            r += s * v->gainR;
        }
        // kit character: saturation -> sampler crush -> low-pass
        if (drive > 1.0f) { l = softclip(l * drive) / drive * 1.3f; r = softclip(r * drive) / drive * 1.3f; }
        if (e->busHold++ >= kit->hold) {
            e->busHold = 0;
            e->busHoldL = q > 0.0f ? floorf(l * q + 0.5f) / q : l;
            e->busHoldR = q > 0.0f ? floorf(r * q + 0.5f) / q : r;
        }
        e->busL1 += lpA * (e->busHoldL - e->busL1); e->busL2 += lpA * (e->busL1 - e->busL2);
        e->busR1 += lpA * (e->busHoldR - e->busR1); e->busR2 += lpA * (e->busR1 - e->busR2);
        L[i] += e->busL2 * mv * 0.75f;
        R[i] += e->busR2 * mv * 0.75f;
    }
    if (e->playing && e->step >= 0) {
        double f = 1.0 - e->countdown / step_length(e, e->step);
        int fi = (int)(f * 1024.0); fi = clampi(fi, 0, 1023);
        e->phase = e->step * 1024 + fi;
    } else e->phase = -1;
}
