/* SPDX-License-Identifier: GPL-3.0-only AND Apache-2.0 */
/* Faded Signal for FM-1: the DX engine. MSFA's DX7 core (music-synthesizer-for-android: dx7note.cc, env.cc,
 * pitchenv.cc, lfo.cc, fm_core.cc, fm_op_kernel.cc, sin / exp2 / freqlut), Copyright 2012 Google Inc., Apache
 * License 2.0 (http://www.apache.org/licenses/LICENSE-2.0), ported to C here: the same integer math, a block of 16
 * samples instead of 64 (its LG_N), one LFO a voice, velocity 100 (the FM-1 has none). Its tables are made off the
 * chip (tools/dx7_to_fs.py: fs_dx7.h); the patches are MSFA's unpacked ones, operator 6 first, as MSFA has them.
 * fs_audio's voice loop: fs_dx_block once a block of DX_N fills a voice's samples (Q24, MSFA's scale). */
#include <stdint.h>
#include "dx3ds.h"
#include "dx7_data.h"

/* (3DS) the core was set up for 44.1 kHz; this runs at 32 kHz: pitches up by log2(44100 / 32000) octaves, and its
 * envelopes and LFO 44100 / 32000 times as fast a sample, so a patch sounds as it does on the FM-1 */
#define DX_SR_OCT 7762931                        /* log2(44100 / 32000), Q24 */
#define FS_NV DX_NV


static int32_t dx_sin(int32_t phase)            /* Sin::lookup: phase Q24 a cycle -> Q24 */
{
    const int SHIFT = 24 - 10;
    int32_t lowbits = phase & ((1 << SHIFT) - 1);
    int32_t ix = (phase >> (SHIFT - 1)) & ((1024 - 1) << 1);
    return FS_DX_SIN[ix + 1] + (int32_t)(((int64_t)FS_DX_SIN[ix] * lowbits) >> SHIFT);
}
static int32_t dx_exp2(int32_t x)               /* Exp2::lookup: Q24 -> Q24 */
{
    const int SHIFT = 24 - 10;
    int32_t lowbits = x & ((1 << SHIFT) - 1);
    int32_t ix = (x >> (SHIFT - 1)) & ((1024 - 1) << 1);
    int32_t y = FS_DX_EXP2[ix + 1] + (int32_t)(((int64_t)FS_DX_EXP2[ix] * lowbits) >> SHIFT);
    int32_t sh = 6 - (x >> 24);
    return sh > 31 ? 0 : sh < 0 ? y << -sh : y >> sh;
}
static int32_t dx_freq(int32_t logfreq)          /* Freqlut::lookup: Q24 octaves -> a phase step (Q24 a cycle) */
{
    int32_t ix = (logfreq & 0xFFFFFF) >> 14, lowbits = logfreq & ((1 << 14) - 1), hi = logfreq >> 24;
    int32_t y = FS_DX_FREQ[ix] + (int32_t)(((int64_t)(FS_DX_FREQ[ix + 1] - FS_DX_FREQ[ix]) * lowbits) >> 14);
    int32_t sh = 20 - hi;
    return sh > 31 ? 0 : sh < 0 ? y << -sh : y >> sh;
}

/* ---- the envelopes (env.cc, pitchenv.cc) */
typedef struct { uint8_t rates[4], levels[4], rising, ix, down; int32_t outlevel, rate_scaling, level, targetlevel, inc; } dx_env_t;
typedef struct { uint8_t rates[4], levels[4], rising, ix, down; int32_t level, targetlevel, inc; } dx_penv_t;
static const uint8_t DX_LEVELLUT[20] = {0, 5, 9, 13, 17, 20, 23, 25, 27, 29, 31, 33, 35, 37, 39, 41, 42, 43, 45, 46};
static int dx_scaleoutlevel(int ol) { return ol >= 20 ? 28 + ol : DX_LEVELLUT[ol < 0 ? 0 : ol]; }
static void dx_env_advance(dx_env_t *e, int ix)
{
    e->ix = (uint8_t)ix;
    if (ix < 4) {
        int actual = dx_scaleoutlevel(e->levels[ix]) >> 1, qrate;
        actual = (actual << 6) + e->outlevel - 4256;
        if (actual < 16) actual = 16;
        e->targetlevel = actual << 16;
        e->rising = e->targetlevel > e->level;
        qrate = (e->rates[ix] * 41) >> 6;
        qrate += e->rate_scaling;
        if (qrate > 63) qrate = 63;
        e->inc = (int32_t)(((int64_t)((4 + (qrate & 3)) << (2 + DX_LG_N + (qrate >> 2))) * 1411) >> 10);   /* (x 44100 / 32000) */
    }
}
static int32_t dx_env_sample(dx_env_t *e)
{
    if (e->ix < 3 || (e->ix < 4 && !e->down)) {
        if (e->rising) {
            const int jumptarget = 1716;
            if (e->level < (jumptarget << 16)) e->level = jumptarget << 16;
            e->level += (((17 << 24) - e->level) >> 24) * e->inc;
            if (e->level >= e->targetlevel) { e->level = e->targetlevel; dx_env_advance(e, e->ix + 1); }
        } else {
            e->level -= e->inc;
            if (e->level <= e->targetlevel) { e->level = e->targetlevel; dx_env_advance(e, e->ix + 1); }
        }
    }
    return e->level;
}
static const uint8_t DX_PRATE[100] = {
    1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 16, 16, 17, 18, 18, 19,
    20, 21, 22, 23, 24, 25, 26, 27, 28, 30, 31, 33, 34, 36, 37, 38, 39, 41, 42, 44, 46, 47, 49, 51, 53, 54, 56, 58, 60,
    62, 64, 66, 68, 70, 72, 74, 76, 79, 82, 85, 88, 91, 94, 98, 102, 106, 110, 115, 120, 125, 130, 135, 141, 147, 153,
    159, 165, 171, 178, 185, 193, 202, 211, 232, 243, 254, 255};
static const int8_t DX_PITCH[100] = {
    -128, -116, -104, -95, -85, -76, -68, -61, -56, -52, -49, -46, -43, -41, -39, -37, -35, -33, -32, -31, -30, -29, -28,
    -27, -26, -25, -24, -23, -22, -21, -20, -19, -18, -17, -16, -15, -14, -13, -12, -11, -10, -9, -8, -7, -6, -5, -4,
    -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27,
    28, 29, 30, 31, 32, 33, 34, 35, 38, 40, 43, 46, 49, 53, 58, 65, 73, 82, 92, 103, 115, 127};
#define DX_PENV_UNIT 394                         /* N (1 << 24) / (21.3 x 32000) */
static void dx_penv_advance(dx_penv_t *e, int ix)
{
    e->ix = (uint8_t)ix;
    if (ix < 4) {
        e->targetlevel = DX_PITCH[e->levels[ix] > 99u ? 99u : e->levels[ix]] << 19;
        e->rising = e->targetlevel > e->level;
        e->inc = DX_PRATE[e->rates[ix] > 99u ? 99u : e->rates[ix]] * DX_PENV_UNIT;
    }
}
static int32_t dx_penv_sample(dx_penv_t *e)
{
    if (e->ix < 3 || (e->ix < 4 && !e->down)) {
        if (e->rising) { e->level += e->inc; if (e->level >= e->targetlevel) { e->level = e->targetlevel; dx_penv_advance(e, e->ix + 1); } }
        else { e->level -= e->inc; if (e->level <= e->targetlevel) { e->level = e->targetlevel; dx_penv_advance(e, e->ix + 1); } }
    }
    return e->level;
}

/* ---- the LFO (lfo.cc), one a voice */
typedef struct { uint32_t phase, delta, delaystate, delayinc, delayinc2; uint8_t waveform, sync, randstate; } dx_lfo_t;
#define DX_LFO_UNIT 12595u                       /* N x 25190424 / 32000 */
static void dx_lfo_reset(dx_lfo_t *l, const uint8_t *p)   /* the patch's 137..142 */
{
    int rate = p[0], sr = rate == 0 ? 1 : (165 * rate) >> 6, a;
    sr *= sr < 160 ? 11 : (11 + ((sr - 160) >> 4));
    l->delta = DX_LFO_UNIT * (uint32_t)sr;
    a = 99 - p[1];
    if (a == 99) { l->delayinc = ~0u; l->delayinc2 = ~0u; }
    else {
        a = (16 + (a & 15)) << (1 + (a >> 4));
        l->delayinc = DX_LFO_UNIT * (uint32_t)a;
        a &= 0xFF80;
        if (a < 0x80) a = 0x80;
        l->delayinc2 = DX_LFO_UNIT * (uint32_t)a;
    }
    l->waveform = p[5];
    l->sync = p[4] != 0;
    if (l->sync) l->phase = (1u << 31) - 1u;
    l->delaystate = 0;
}
static int32_t dx_lfo_sample(dx_lfo_t *l)
{
    int32_t x;
    l->phase += l->delta;
    switch (l->waveform) {
    case 0: x = (int32_t)(l->phase >> 7); x ^= -(int32_t)(l->phase >> 31); return x & ((1 << 24) - 1);
    case 1: return (int32_t)((~l->phase ^ (1u << 31)) >> 8);
    case 2: return (int32_t)((l->phase ^ (1u << 31)) >> 8);
    case 3: return (int32_t)(((~l->phase) >> 7) & (1u << 24));
    case 4: return (1 << 23) + (dx_sin((int32_t)(l->phase >> 8)) >> 1);
    case 5:
        if (l->phase < l->delta) l->randstate = (uint8_t)((l->randstate * 179 + 17) & 0xFF);
        x = l->randstate ^ 0x80;
        return (x + 1) << 16;
    }
    return 1 << 23;
}
static int32_t dx_lfo_delay(dx_lfo_t *l)
{
    uint32_t delta = l->delaystate < (1u << 31) ? l->delayinc : l->delayinc2, d = l->delaystate + delta;
    if (d < l->delayinc) return 1 << 24;
    l->delaystate = d;
    return d < (1u << 31) ? 0 : (int32_t)((d >> 7) & ((1u << 24) - 1u));
}

/* ---- the note (dx7note.cc) */
static int32_t dx_osc_freq(int note, int mode, int coarse, int fine, int detune)
{
    static const int32_t COARSE[32] = {
        -16777216, 0, 16777216, 26591258, 33554432, 38955489, 43368474, 47099600, 50331648, 53182516, 55732705,
        58039632, 60145690, 62083076, 63876816, 65546747, 67108864, 68576247, 69959732, 71268397, 72509921, 73690858,
        74816848, 75892776, 76922906, 77910978, 78860292, 79773775, 80654032, 81503396, 82323963, 83117622};
    int32_t logfreq;
    if (mode == 0) {
        logfreq = 50857777 + ((1 << 24) / 12) * note;   /* midinote_to_logfreq */
        logfreq += COARSE[coarse & 31];
        if (fine) logfreq += FS_DX_FINE[fine > 99 ? 99 : fine];   /* (fs_dx7.h: MSFA's formula, made off the chip) */
        logfreq += 12606 * (detune - 7);
    } else {
        logfreq = (4458616 * ((coarse & 3) * 100 + fine)) >> 3;
        logfreq += detune > 7 ? 13457 * (detune - 7) : 0;
    }
    return logfreq;
}
static const uint8_t DX_VELDATA[64] = {
    0, 70, 86, 97, 106, 114, 121, 126, 132, 138, 142, 148, 152, 156, 160, 163, 166, 170, 173, 174, 178, 181, 184, 186,
    189, 190, 194, 196, 198, 200, 202, 205, 206, 209, 211, 214, 216, 218, 220, 222, 224, 225, 227, 229, 230, 232, 233,
    235, 237, 238, 240, 241, 242, 243, 244, 246, 246, 248, 249, 250, 251, 252, 253, 254};
static int dx_scale_curve(int group, int depth, int curve)
{
    static const uint8_t EXP[33] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 16, 19, 23, 27, 33, 39, 47, 56, 66, 80, 94, 110,
                                    126, 142, 158, 174, 190, 206, 222, 238, 250};
    int scale;
    if (curve == 0 || curve == 3) scale = (group * depth * 329) >> 12;
    else scale = (EXP[group > 32 ? 32 : group] * depth * 329) >> 15;
    return curve < 2 ? -scale : scale;
}
static int dx_scale_level(int note, int bp, int ld, int rd, int lc, int rc)
{
    int offset = note - bp - 17;
    return offset >= 0 ? dx_scale_curve(offset / 3, rd, rc) : dx_scale_curve((-offset) / 3, ld, lc);
}
static const uint8_t DX_PMSENS[8] = {0, 10, 20, 33, 55, 92, 153, 255};

typedef struct {
    dx_env_t env[6];
    dx_penv_t penv;
    dx_lfo_t lfo;
    int32_t basepitch[6], phase[6], gain0[6], gain1[6], fb_buf[2], pmd, pms;
    uint8_t alg, fb_shift, on, patch, note, released;
} dx_note_t;
static dx_note_t fs_dxn[FS_NV];

void fs_dx_on(uint32_t vi) { if (vi < DX_NV) fs_dxn[vi].on = 0; }   /* (the patch: at its first block) */

static void dx_note_init(dx_note_t *d, uint32_t pi, int note)
{
    const uint8_t *p = FS_DX_PATCH[pi % FS_DX_N];
    int op, i, key = note;
    const int velocity = 100;
    note += (p[144] > 48u ? 48 : p[144]) - 24;   /* the patch's transpose (24: none), as a DX7 (and Dexed) applies it */
    for (op = 0; op < 6; op++) {
        const uint8_t *o = p + op * 21;
        dx_env_t *e = &d->env[op];
        int outlevel = dx_scaleoutlevel(o[16]), qr, x;
        outlevel += dx_scale_level(note, o[8], o[9], o[10], o[11], o[12]);
        if (outlevel > 127) outlevel = 127;
        outlevel <<= 5;
        outlevel += ((o[15] * (DX_VELDATA[velocity >> 1] - 239) + 7) >> 3) << 4;   /* ScaleVelocity */
        if (outlevel < 0) outlevel = 0;
        x = note / 3 - 7; x = x < 0 ? 0 : x > 31 ? 31 : x;
        qr = (o[13] * x) >> 3;                   /* ScaleRate */
        for (i = 0; i < 4; i++) { e->rates[i] = o[i]; e->levels[i] = o[4 + i]; }
        e->outlevel = outlevel; e->rate_scaling = qr; e->level = 0; e->down = 1;
        dx_env_advance(e, 0);
        d->basepitch[op] = dx_osc_freq(note, o[17], o[18], o[19], o[20]) + DX_SR_OCT;
        d->phase[op] = 0; d->gain1[op] = 0;
    }
    for (i = 0; i < 4; i++) { d->penv.rates[i] = p[126 + i]; d->penv.levels[i] = p[130 + i]; }
    d->penv.level = DX_PITCH[p[133] > 99u ? 99u : p[133]] << 19; d->penv.down = 1;
    dx_penv_advance(&d->penv, 0);
    d->alg = p[134] & 31;
    d->fb_shift = (uint8_t)(p[135] ? 8 - p[135] : 16);
    d->pmd = (p[139] * 165) >> 6;
    d->pms = DX_PMSENS[p[143] & 7];
    dx_lfo_reset(&d->lfo, p + 137);
    d->fb_buf[0] = d->fb_buf[1] = 0;
    d->patch = (uint8_t)pi; d->note = (uint8_t)key; d->on = 1; d->released = 0;
}

/* fm_core.cc: the algorithms (operator 6 first): bits 0-1 the bus written, 2 add to it, 4-5 the bus read, 6/7 feedback */
static const uint8_t DX_ALG[32][6] = {
    {0xc1, 0x11, 0x11, 0x14, 0x01, 0x14}, {0x01, 0x11, 0x11, 0x14, 0xc1, 0x14}, {0xc1, 0x11, 0x14, 0x01, 0x11, 0x14},
    {0x41, 0x11, 0x94, 0x01, 0x11, 0x14}, {0xc1, 0x14, 0x01, 0x14, 0x01, 0x14}, {0x41, 0x94, 0x01, 0x14, 0x01, 0x14},
    {0xc1, 0x11, 0x05, 0x14, 0x01, 0x14}, {0x01, 0x11, 0xc5, 0x14, 0x01, 0x14}, {0x01, 0x11, 0x05, 0x14, 0xc1, 0x14},
    {0x01, 0x05, 0x14, 0xc1, 0x11, 0x14}, {0xc1, 0x05, 0x14, 0x01, 0x11, 0x14}, {0x01, 0x05, 0x05, 0x14, 0xc1, 0x14},
    {0xc1, 0x05, 0x05, 0x14, 0x01, 0x14}, {0xc1, 0x05, 0x11, 0x14, 0x01, 0x14}, {0x01, 0x05, 0x11, 0x14, 0xc1, 0x14},
    {0xc1, 0x11, 0x02, 0x25, 0x05, 0x14}, {0x01, 0x11, 0x02, 0x25, 0xc5, 0x14}, {0x01, 0x11, 0x11, 0xc5, 0x05, 0x14},
    {0xc1, 0x14, 0x14, 0x01, 0x11, 0x14}, {0x01, 0x05, 0x14, 0xc1, 0x14, 0x14}, {0x01, 0x14, 0x14, 0xc1, 0x14, 0x14},
    {0xc1, 0x14, 0x14, 0x14, 0x01, 0x14}, {0xc1, 0x14, 0x14, 0x01, 0x14, 0x04}, {0xc1, 0x14, 0x14, 0x14, 0x04, 0x04},
    {0xc1, 0x14, 0x14, 0x04, 0x04, 0x04}, {0xc1, 0x05, 0x14, 0x01, 0x14, 0x04}, {0x01, 0x05, 0x14, 0xc1, 0x14, 0x04},
    {0x04, 0xc1, 0x11, 0x14, 0x01, 0x14}, {0xc1, 0x14, 0x01, 0x14, 0x04, 0x04}, {0x04, 0xc1, 0x11, 0x14, 0x04, 0x04},
    {0xc1, 0x14, 0x04, 0x04, 0x04, 0x04}, {0xc4, 0x04, 0x04, 0x04, 0x04, 0x04}};

/* a block of DX_N into out (Q24, MSFA's scale), for voice vi playing patch pi at note; bend: 1/4096 semitone;
 * fm_amt 0..127: the modulators' level (127: as the patch) */
void fs_dx_block(uint32_t vi, uint32_t pi, int note, uint32_t released, int32_t bend, uint32_t fm_amt, int32_t *out)
{
    int32_t dx_bus[2][DX_N] = {{0}};             /* (its own: a voice may render on either core) */
    dx_note_t *d = &fs_dxn[vi];
    const uint8_t *alg;
    int32_t pitchmod, lfo_val, lfo_delay, senslfo;
    uint32_t pmd;
    int op, i, has[3] = {1, 0, 0};
    const int32_t kLevelThresh = 1120, mod_cut = (int32_t)(127u - fm_amt) << 18;   /* (FM AMT: up to 2 octaves down) */
    if (!d->on || d->patch != (uint8_t)pi || d->note != (uint8_t)note) dx_note_init(d, pi, note);
    if (released && !d->released) {              /* keyup */
        d->released = 1;
        for (op = 0; op < 6; op++) { d->env[op].down = 0; dx_env_advance(&d->env[op], 3); }
        d->penv.down = 0; dx_penv_advance(&d->penv, 3);
    }
    alg = DX_ALG[d->alg];
    lfo_val = dx_lfo_sample(&d->lfo);
    lfo_delay = dx_lfo_delay(&d->lfo);
    pitchmod = dx_penv_sample(&d->penv);
    pmd = (uint32_t)d->pmd * (uint32_t)lfo_delay;
    senslfo = d->pms * (lfo_val - (1 << 23));
    pitchmod += (int32_t)(((int64_t)pmd * (int64_t)senslfo) >> 39);
    pitchmod += bend * 341;                      /* (1 << 24) / 12 / 4096 a unit */
    for (i = 0; i < DX_N; i++) out[i] = 0;
    for (op = 0; op < 6; op++) {
        const int flags = alg[op];
        int add = (flags & 4) != 0, inbus = (flags >> 4) & 3, outbus = flags & 3;
        int32_t *o = outbus == 0 ? out : dx_bus[outbus - 1];
        int32_t level = dx_env_sample(&d->env[op]), gain1, gain2, dgain, gain, phase = d->phase[op];
        const int32_t freq = dx_freq(d->basepitch[op] + pitchmod);
        if (outbus) level -= mod_cut;            /* a modulator */
        d->gain0[op] = d->gain1[op];
        d->gain1[op] = dx_exp2(level - (14 << 24));
        gain1 = d->gain0[op]; gain2 = d->gain1[op];
        if (gain1 >= kLevelThresh || gain2 >= kLevelThresh) {
            if (!has[outbus]) add = 0;
            dgain = (gain2 - gain1 + (DX_N >> 1)) >> DX_LG_N;
            gain = gain1;
            if (inbus == 0 || !has[inbus]) {
                if ((flags & 0xc0) == 0xc0 && d->fb_shift < 16) {   /* compute_fb */
                    int32_t y0 = d->fb_buf[0], y = d->fb_buf[1];
                    for (i = 0; i < DX_N; i++) {
                        int32_t sfb = (y0 + y) >> (d->fb_shift + 1);
                        gain += dgain;
                        y0 = y;
                        y = dx_sin(phase + sfb);
                        y = (int32_t)(((int64_t)y * gain) >> 24);
                        o[i] = add ? o[i] + y : y;
                        phase += freq;
                    }
                    d->fb_buf[0] = y0; d->fb_buf[1] = y;
                } else {                         /* compute_pure */
                    for (i = 0; i < DX_N; i++) {
                        int32_t y;
                        gain += dgain;
                        y = (int32_t)(((int64_t)dx_sin(phase) * gain) >> 24);
                        o[i] = add ? o[i] + y : y;
                        phase += freq;
                    }
                }
            } else {                             /* compute: modulated by the bus */
                const int32_t *in = dx_bus[inbus - 1];
                for (i = 0; i < DX_N; i++) {
                    int32_t y;
                    gain += dgain;
                    y = (int32_t)(((int64_t)dx_sin(phase + in[i]) * gain) >> 24);
                    o[i] = add ? o[i] + y : y;
                    phase += freq;
                }
            }
            has[outbus] = 1;
        } else if (!add) has[outbus] = 0;
        d->phase[op] += freq << DX_LG_N;
    }
}
