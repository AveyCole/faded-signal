// Faded Signal - synth engine
// Detuned saw/pulse voices -> SVF lowpass -> chorus -> ping-pong delay + reverb
// -> "age" (sampler crush, cassette rolloff, hiss, crackle) -> tape wow/flutter.
#include <math.h>
#include <string.h>
#include <stdbool.h>
#include "synth.h"
#include "engine.h"
#include "fx.h"
#include "rec.h"
#include "dx3ds.h"

#define NVOICES 16
#define BLOCK   32
#define PI_F    3.14159265f
#define TWO_PI  6.28318531f

volatile float g_param[P_COUNT];
volatile float g_sub = 0.3f, g_chorus = 0.7f, g_sus = 0.8f, g_decay = 1.0f, g_bpm = 86.0f;
volatile float g_bend = 0.0f, g_cutmod = 0.0f;
volatile int   g_beat_on = 0;
volatile int   g_eng = ENG_ANALOG;
volatile int   g_lane_preset[NUM_BANKS] = { -1, -1, -1, -1 };
volatile float g_live_amp = 1.0f;

float g_scope[SCOPE_N];
volatile int   g_scope_pos = 0;
volatile int   g_step = 0;
volatile float g_wobble_now = 0.0f;
volatile float g_level = 0.0f;

// ---------------------------------------------------------------- utils
static u32 rng = 0x9E3779B9u;
static inline u32 xr(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static inline float frand(void) { return (float)(s32)xr() * (1.0f / 2147483648.0f); } // -1..1
static inline float urand(void) { return (float)(xr() >> 8) * (1.0f / 16777216.0f); }   // 0..1

static inline float softclip(float x) {
	if (x > 3.0f) return 1.0f;
	if (x < -3.0f) return -1.0f;
	float x2 = x * x;
	return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// a sine over one cycle (0..1), from a table (FM: four of them a sample, every voice)
#define SIN_N 1024
static float sinTab[SIN_N + 1];
static inline float sin1(float x) {
	x -= floorf(x);
	float f = x * SIN_N; int i = (int)f; float fr = f - (float)i;
	return sinTab[i] + (sinTab[i + 1] - sinTab[i]) * fr;
}
static const float FM_RATIO[12] = { 0.5f, 1, 1.5f, 2, 2.5f, 3, 3.5f, 4, 5, 6, 7, 9 };

static inline float blep(float t, float dt) {
	if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
	if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
	return 0.0f;
}

// ---------------------------------------------------------------- events
typedef struct { u8 type, note; u16 id; } Ev;   // id: the keys' 1..255, MIDI in's 1000 + note
enum { EV_ON = 1, EV_OFF, EV_SUS_ON, EV_SUS_OFF, EV_ALL_OFF };
#define EVN 256
static Ev evq[EVN];
static volatile u32 evW = 0, evR = 0;

static void push(u8 t, u16 id, u8 n) {
	u32 w = evW, nw = (w + 1) & (EVN - 1);
	if (nw == evR) return; // full, drop
	evq[w].type = t; evq[w].id = id; evq[w].note = n;
	__sync_synchronize();
	evW = nw;
}
void synth_note_on(int id, int note) { push(EV_ON, (u16)id, (u8)note); }
void synth_note_off(int id)          { push(EV_OFF, (u16)id, 0); }
void synth_sustain(bool on)          { push(on ? EV_SUS_ON : EV_SUS_OFF, 0, 0); }
void synth_all_off(void)             { push(EV_ALL_OFF, 0, 0); }

// ---------------------------------------------------------------- voices
typedef struct {
	int active, id, stage, sustained;
	u32 start;
	float freq, slop, drift, driftT;
	float ph1, ph2, ph3;
	float env;
	float ic1, ic2;
	float gL, gR;
	float amp, bright, atkMul, relMul, gate;   // groove-sequenced notes; gate < 0 = held manually
	float ph4, ph5;   // FM: the modulators
	int bank, note;   // the sound it plays (0 the keys', 1 HEX, 2 CHORD, 3 FM track)
} Voice;

static Voice voices[NVOICES];
static u32 voiceCounter = 0;
static bool sustainOn = false;

static Voice* v_note_on(int id, int note) {
	int best = -1;
	for (int i = 0; i < NVOICES; i++) if (!voices[i].active) { best = i; break; }
	if (best < 0) { // steal quietest releasing voice
		float lo = 10.0f;
		for (int i = 0; i < NVOICES; i++)
			if (voices[i].stage == 2 && voices[i].env < lo) { lo = voices[i].env; best = i; }
	}
	if (best < 0) { // steal oldest
		u32 old = 0xFFFFFFFFu;
		for (int i = 0; i < NVOICES; i++)
			if (voices[i].start < old) { old = voices[i].start; best = i; }
	}
	Voice* v = &voices[best];
	if (!v->active) {
		v->env = 0.0f; v->ic1 = v->ic2 = 0.0f;
		v->ph1 = urand(); v->ph2 = urand(); v->ph3 = urand();
		v->drift = 0.0f;
	}
	v->active = 1; v->id = id; v->stage = 0; v->sustained = 0; v->bank = 0; v->note = note;
	fs_dx_on((u32)best);   // (DX: the patch from silence)
	v->start = ++voiceCounter;
	v->freq = 440.0f * powf(2.0f, (note - 69) / 12.0f);
	v->slop = 1.0f + frand() * 0.0025f;          // analog tuning slop (~±4 cents)
	v->driftT = frand() * 0.0015f;
	float pan = ((best & 1) ? 0.3f : -0.3f) * (0.5f + 0.5f * urand());
	v->gL = 1.0f - pan; v->gR = 1.0f + pan;
	v->ph4 = v->ph1; v->ph5 = v->ph2;
	v->amp = g_live_amp; v->bright = 0.0f; v->atkMul = 1.0f; v->relMul = 1.0f; v->gate = -1.0f;
	return v;
}

static void v_note_off(int id) {
	for (int i = 0; i < NVOICES; i++) {
		Voice* v = &voices[i];
		if (v->active && v->id == id && v->stage != 2) {
			if (sustainOn) v->sustained = 1; else v->stage = 2;
			v->id = -1;
		}
	}
}

// Called by the groove engine on the audio thread (HEX and CHORD tracks)
void synth_seq_release(int id) {
	for (int i = 0; i < NVOICES; i++) {
		Voice* v = &voices[i];
		if (v->active && v->id == id) { v->stage = 2; v->id = -1; }
	}
}

void synth_seq_note(int id, int note, float amp, float gateSec, float pan, float bright, float atkMul, float relMul, int bank) {
	synth_seq_release(id);
	Voice* v = v_note_on(id, note);
	v->bank = bank >= 0 && bank < NUM_BANKS ? bank : 0;
	v->amp = amp; v->bright = bright; v->atkMul = atkMul; v->relMul = relMul;
	v->gate = gateSec * SR;
	pan = pan < -0.95f ? -0.95f : (pan > 0.95f ? 0.95f : pan);
	v->gL = 1.0f - pan; v->gR = 1.0f + pan;
}

// ---------------------------------------------------------------- drums
static float kEnv, kPEnv, kPh, sEnv, sTEnv, sPh, hEnv, hDec = 0.999f;
static float nLP, snHP, hLP, dLP;
static int step = 0, prevBeat = 0;
static float stepLeft = 0.0f;
static float kickExtra = 0.0f, ghost15 = 0.0f, ghost9 = 0.0f, openHat = 0.0f;

static void drum_step(int s) {
	if (s == 0) { // new bar: roll some humanised variations
		kickExtra = urand() < 0.3f ? 0.6f : 0.0f;
		ghost15 = urand() < 0.35f ? 0.25f : 0.0f;
		ghost9  = urand() < 0.18f ? 0.2f : 0.0f;
		openHat = urand() < 0.35f ? 1.0f : 0.0f;
	}
	float k = 0.0f;
	if (s == 0) k = 1.0f; else if (s == 7) k = 0.7f; else if (s == 10) k = 0.85f; else if (s == 14) k = kickExtra;
	if (k > 0.0f) { kEnv = k; kPEnv = 1.0f; kPh = 0.0f; }

	float sn = 0.0f;
	if (s == 4 || s == 12) sn = 0.95f + 0.05f * urand(); else if (s == 15) sn = ghost15; else if (s == 9) sn = ghost9;
	if (sn > 0.0f) { sEnv = sn; sTEnv = sn; sPh = 0.0f; }

	float h = 0.0f;
	if ((s & 1) == 0) h = 0.45f + ((s & 3) == 0 ? 0.15f : 0.0f) + 0.1f * urand();
	else if (urand() < 0.2f) h = 0.18f;
	if (h > 0.0f) {
		hEnv = h;
		hDec = (s == 14 && openHat > 0.0f) ? 0.99979f : 0.99896f;
	}
}

// ---------------------------------------------------------------- fx buffers
#define CH_N 512
static float chBuf[CH_N]; static int chW = 0; static float chPh = 0.0f;

#define DLY_N 32768
static float dlyL[DLY_N], dlyR[DLY_N]; static int dW = 0; static float dlpL, dlpR;

// Freeverb-lite (lengths scaled to 32 kHz)
static const int combLen[4] = { 810, 862, 927, 984 };
static const int apLen[2]   = { 403, 320 };
#define SPREAD 17
static float combBufL[4][1024], combBufR[4][1024];
static int   combIdxL[4], combIdxR[4];
static float combStL[4], combStR[4];
static float apBufL[2][512], apBufR[2][512];
static int   apIdxL[2], apIdxR[2];

static inline float comb(float in, float* buf, int* idx, int len, float* st, float fb, float damp) {
	float out = buf[*idx];
	*st = out * (1.0f - damp) + *st * damp;
	buf[*idx] = in + *st * fb;
	if (++*idx >= len) *idx = 0;
	return out;
}
static inline float allpass(float in, float* buf, int* idx, int len) {
	float b = buf[*idx];
	buf[*idx] = in + b * 0.5f;
	if (++*idx >= len) *idx = 0;
	return b - in;
}

// age
static float holdL, holdR; static int holdCnt = 0;
static float aL1, aL2, aR1, aR2, crk;

// tape
#define TAPE_N 1024
static float tapeL[TAPE_N], tapeR[TAPE_N]; static int tW = 0;
static float wowPh, flPh, tDrift, tDriftT, prevD = 300.0f;

static float pwmPh = 0.0f;
static float lvl = 0.0f;

void synth_init(void) {
	for (int i = 0; i <= SIN_N; i++) sinTab[i] = sinf(TWO_PI * i / SIN_N);
	memset(voices, 0, sizeof(voices));
	for (int i = 0; i < NVOICES; i++) voices[i].id = -1;
	fx_init();
}

static inline float readFrac(const float* buf, int mask, float pos) {
	int i = (int)pos; float f = pos - (float)i;
	float a = buf[i & mask], b = buf[(i + 1) & mask];
	return a + (b - a) * f;
}

// ---------------------------------------------------------------- render
static void render_block(s16* out, int n) {
	float synL[BLOCK], synR[BLOCK], drmL[BLOCK], drmR[BLOCK];
	memset(synL, 0, sizeof(synL)); memset(synR, 0, sizeof(synR));
	memset(drmL, 0, sizeof(drmL)); memset(drmR, 0, sizeof(drmR));

	// groove sequencer first: its HEX/CHORD steps start synth voices for this block
	engine_process(&g_groove, drmL, drmR, n);

	const float wob    = g_param[P_WOBBLE];
	const float age    = g_param[P_AGE];
	const float space  = g_param[P_SPACE];
	const float chorus = g_chorus;
	const float beatBpm = g_bpm < 60.0f ? 60.0f : g_bpm;
	const float bpm    = g_groove.playing ? (float)g_groove.pat.tempo : beatBpm; // echo sync
	const float bendR  = exp2f(g_bend / 12.0f);
	const int32_t bend12 = (int32_t)(g_bend * 4096.0f);
	const float cutmod = g_cutmod;

	pwmPh += n * 0.27f / SR; if (pwmPh >= 1.0f) pwmPh -= 1.0f;
	const float pw = 0.5f + 0.32f * sinf(TWO_PI * pwmPh);

	// --- the four sounds: the keys', and the HEX / CHORD / FM tracks' own (or the keys' while they have none)
	typedef struct { float wave, sub, sus, att, rel, aC, dC, rC, detR, cutBase, k, envAmt, ratio, depth; int eng, dxi, fmAmt; } Bank;
	Bank bk[NUM_BANKS];
	for (int b = 0; b < NUM_BANKS; b++) {
		int pi = b ? g_lane_preset[b] : -1;
		const Preset* pr = (pi >= 0 && pi < NPRESETS) ? &presets[pi] : NULL;
		float p[P_COUNT];
		for (int k = 0; k < P_COUNT; k++) p[k] = pr ? pr->p[k] : g_param[k];
		float dec = pr ? pr->decay : g_decay;
		Bank* B = &bk[b];
		B->eng = pr ? pr->eng : g_eng;
		B->wave = p[P_WAVE]; B->sub = pr ? pr->sub : g_sub; B->sus = pr ? pr->sus : g_sus;
		B->att = 0.003f + p[P_ATTACK] * p[P_ATTACK] * 4.0f;
		B->rel = 0.03f + p[P_RELEASE] * p[P_RELEASE] * 6.0f;
		B->aC = 1.0f - expf(-1.0f / (B->att * SR));
		B->dC = 1.0f - expf(-1.0f / (dec * SR));
		B->rC = expf(-1.0f / (B->rel * SR));
		B->detR = exp2f(p[P_DETUNE] * 30.0f / 1200.0f);   // up to 30 cents
		B->cutBase = 40.0f * exp2f(p[P_CUTOFF] * 8.5f);
		B->k = 2.0f - 1.94f * p[P_RESO];
		B->envAmt = p[P_ENVAMT];
		int w127 = (int)(p[P_WAVE] * 127.0f + 0.5f);
		B->ratio = FM_RATIO[w127 * 12 / 128];                 // FM: WAVE picks the modulator's ratio
		B->depth = p[P_ENVAMT] * 127.0f * 1548.0f / 65536.0f; // FM: up to 3 cycles of index
		B->dxi = w127 * 32 / 128;                             // DX: WAVE picks the patch
		B->fmAmt = (int)(p[P_ENVAMT] * 127.0f + 0.5f);        // DX: ENV is the modulators' level
	}

	// --- voices
	for (int vi = 0; vi < NVOICES; vi++) {
		Voice* v = &voices[vi];
		if (!v->active) continue;
		const Bank* B = &bk[v->bank];

		v->drift += (v->driftT - v->drift) * 0.002f;
		if ((xr() & 511) == 0) v->driftT = frand() * 0.0015f;

		const float f = v->freq * v->slop * (1.0f + v->drift) * bendR;
		const float dt1 = f / SR, dt2 = dt1 * B->detR, dt3 = dt1 * 0.5f;
		const float wave = B->wave, sub = B->sub, sus = B->sus;
		const float gL = v->gL * 0.2f * v->amp, gR = v->gR * 0.2f * v->amp;

		if (B->eng == ENG_DX) {   // DX: MSFA's note with its own envelopes (no filter, no ours); it ends once let go and faded
			int32_t dxo[DX_N];
			float pk = 0.0f;
			for (int b0 = 0; b0 < n; b0 += DX_N) {
				fs_dx_block((u32)vi, (u32)B->dxi, v->note, v->stage == 2, bend12, (u32)B->fmAmt, dxo);
				int m = n - b0 < DX_N ? n - b0 : DX_N;
				for (int i = 0; i < m; i++) {
					float y = (float)dxo[i] * (1.0f / 67108864.0f);
					float ay = fabsf(y); if (ay > pk) pk = ay;
					synL[b0 + i] += y * gL; synR[b0 + i] += y * gR;
				}
			}
			v->env = (v->stage == 2 && pk < 0.0006f) ? 0.0f : 1.0f;
			if (v->gate > 0.0f) { v->gate -= (float)n; if (v->gate <= 0.0f && v->stage != 2) { v->stage = 2; v->id = -1; } }
			if (v->stage == 2 && v->env < 0.0003f) { v->active = 0; v->id = -1; }
			continue;
		}

		float kt = sqrtf(f / 261.6f);
		float fc = B->cutBase * kt * exp2f(B->envAmt * 6.5f * v->env + cutmod * 2.0f);
		fc *= exp2f(v->bright);
		fc = fc < 20.0f ? 20.0f : (fc > 13000.0f ? 13000.0f : fc);
		const float g = tanf(PI_F * fc / SR);
		const float a1 = 1.0f / (1.0f + g * (g + B->k)), a2 = g * a1, a3 = g * a2;

		float env = v->env, ic1 = v->ic1, ic2 = v->ic2;
		float p1 = v->ph1, p2 = v->ph2, p3 = v->ph3, p4 = v->ph4, p5 = v->ph5;
		const int stage = v->stage;
		int st = stage;
		const float aCv = (v->atkMul == 1.0f) ? B->aC : 1.0f - expf(-1.0f / (B->att * v->atkMul * SR));
		const float rCv = (v->relMul == 1.0f) ? B->rC : expf(-1.0f / (B->rel * v->relMul * SR));
		const float dC = B->dC;
		const bool fm = B->eng == ENG_FM;
		const float dt4 = dt1 * B->ratio, dt5 = dt2 * B->ratio, idx0 = B->depth;

		for (int i = 0; i < n; i++) {
			if (st == 0) { env += (1.25f - env) * aCv; if (env >= 1.0f) { env = 1.0f; st = 1; } }
			else if (st == 1) env += (sus - env) * dC;
			else env *= rCv;

			float x;
			if (fm) {   // two sine carriers, each with a sine modulator (the index follows the envelope); a sine sub
				float idx = idx0 * (0.25f + 0.75f * env);
				float o = 0.5f * (sin1(p1 + sin1(p4) * idx) + sin1(p2 + sin1(p5) * idx));
				x = o + sin1(p3) * sub;
				p4 += dt4; if (p4 >= 1.0f) p4 -= 1.0f;
				p5 += dt5; if (p5 >= 1.0f) p5 -= 1.0f;
			} else {
				float s1 = 2.0f * p1 - 1.0f - blep(p1, dt1);
				float q1 = p1 + pw; if (q1 >= 1.0f) q1 -= 1.0f;
				float u1 = s1 - (2.0f * q1 - 1.0f - blep(q1, dt1));
				float s2 = 2.0f * p2 - 1.0f - blep(p2, dt2);
				float q2 = p2 + pw; if (q2 >= 1.0f) q2 -= 1.0f;
				float u2 = s2 - (2.0f * q2 - 1.0f - blep(q2, dt2));
				float o = 0.5f * ((s1 + (u1 - s1) * wave) + (s2 + (u2 - s2) * wave));
				float tri = 4.0f * fabsf(p3 - 0.5f) - 1.0f;
				x = o + tri * sub;
			}

			float v3 = x - ic2;
			float v1 = a1 * ic1 + a2 * v3;
			float v2 = ic2 + a2 * ic1 + a3 * v3;
			ic1 = 2.0f * v1 - ic1;
			ic2 = 2.0f * v2 - ic2;

			float y = v2 * env;
			synL[i] += y * gL; synR[i] += y * gR;

			p1 += dt1; if (p1 >= 1.0f) p1 -= 1.0f;
			p2 += dt2; if (p2 >= 1.0f) p2 -= 1.0f;
			p3 += dt3; if (p3 >= 1.0f) p3 -= 1.0f;
		}
		v->env = env; v->ic1 = ic1; v->ic2 = ic2;
		v->ph1 = p1; v->ph2 = p2; v->ph3 = p3; v->ph4 = p4; v->ph5 = p5;
		if (v->stage == stage) v->stage = st; // don't clobber a release from note-off
		if (v->gate > 0.0f) { v->gate -= (float)n; if (v->gate <= 0.0f && v->stage != 2) { v->stage = 2; v->id = -1; } }
		if (v->stage == 2 && env < 0.0003f) { v->active = 0; v->id = -1; }
	}

	// --- drums
	int beat = g_beat_on;
	if (beat && !prevBeat) { step = 0; stepLeft = 0.0f; }
	prevBeat = beat;
	const float sps = SR * 60.0f / beatBpm / 4.0f, swing = 0.16f;
	for (int i = 0; i < n; i++) {
		if (beat) {
			stepLeft -= 1.0f;
			if (stepLeft <= 0.0f) {
				drum_step(step);
				g_step = step;
				stepLeft += sps * ((step & 1) ? (1.0f - swing) : (1.0f + swing));
				step = (step + 1) & 15;
			}
		}
		float d = 0.0f;
		if (kEnv > 0.0005f) {
			d += sinf(TWO_PI * kPh) * kEnv * 0.95f;
			kPh += (46.0f + 130.0f * kPEnv) / SR; if (kPh >= 1.0f) kPh -= 1.0f;
			kEnv *= 0.99968f; kPEnv *= 0.9985f;
		}
		float nz = frand();
		if (sEnv > 0.0005f) {
			nLP += (nz - nLP) * 0.35f;
			float bp = nLP - snHP; snHP += (nLP - snHP) * 0.06f;
			d += bp * sEnv * 0.7f + sinf(TWO_PI * sPh) * sTEnv * 0.45f;
			sPh += 185.0f / SR; if (sPh >= 1.0f) sPh -= 1.0f;
			sEnv *= 0.99974f; sTEnv *= 0.99938f;
		}
		if (hEnv > 0.0005f) {
			float hp = nz - hLP; hLP += (nz - hLP) * 0.5f;
			d += hp * hEnv * 0.28f;
			hEnv *= hDec;
		}
		dLP += (d - dLP) * 0.42f; // dusty sampler rolloff
		drmL[i] += dLP * 0.8f; drmR[i] += dLP * 0.8f;
	}

	// --- master fx
	const int dT = (int)(0.75f * 60.0f / bpm * SR);
	const float dSend = space * 0.55f, rSend = space;
	const float chD = SR / 1000.0f;

	const float ageLPc = 1.0f - expf(-TWO_PI * (15000.0f * exp2f(-age * 2.3f)) / SR);
	const float levels = (age > 0.35f) ? exp2f(15.0f - (age - 0.35f) * 9.0f) : 0.0f;
	const int holdN = age > 0.7f ? 1 : 0;
	const float hiss = age * 0.006f;
	const u32 crackProb = (u32)(age * age * 40.0f);

	// tape wobble: delay modulation, interpolated across the block
	tDrift += (tDriftT - tDrift) * 0.0015f;
	if ((xr() & 127) == 0) tDriftT = frand();
	float wowS0 = sinf(TWO_PI * wowPh), flS0 = sinf(TWO_PI * flPh);
	wowPh += n * 0.5f * (1.0f + 0.3f * tDrift) / SR; if (wowPh >= 1.0f) wowPh -= 1.0f;
	flPh  += n * 6.3f / SR; if (flPh >= 1.0f) flPh -= 1.0f;
	float wowS1 = sinf(TWO_PI * wowPh), flS1 = sinf(TWO_PI * flPh);
	const float d0 = prevD;
	const float d1 = 300.0f + wob * (90.0f * wowS1 + 2.0f * flS1 + 96.0f * tDrift);
	(void)wowS0; (void)flS0;
	prevD = d1;
	g_wobble_now = (d1 - d0) / (float)n; // ~ -pitch deviation
	fx_begin(n, bpm);

	for (int i = 0; i < n; i++) {
		float sl = synL[i], sr = synR[i];

		// Juno-ish chorus
		float mono = 0.5f * (sl + sr);
		chBuf[chW] = mono;
		chPh += 0.45f / SR; if (chPh >= 1.0f) chPh -= 1.0f;
		float tri = 4.0f * fabsf(chPh - 0.5f) - 1.0f;
		float tapL = readFrac(chBuf, CH_N - 1, (float)(chW + CH_N) - (3.2f + 1.6f * tri) * chD);
		float tapR = readFrac(chBuf, CH_N - 1, (float)(chW + CH_N) - (3.2f - 1.6f * tri) * chD);
		chW = (chW + 1) & (CH_N - 1);
		sl = sl * (1.0f - 0.35f * chorus) + tapL * 0.8f * chorus;
		sr = sr * (1.0f - 0.35f * chorus) + tapR * 0.8f * chorus;

		// ping-pong tape echo
		float rdL = dlyL[(dW - dT) & (DLY_N - 1)], rdR = dlyR[(dW - dT) & (DLY_N - 1)];
		dlpL += (rdR - dlpL) * 0.3f; dlpR += (rdL - dlpR) * 0.3f;
		dlyL[dW] = 0.5f * (sl + sr) * dSend + dlpL * 0.62f;
		dlyR[dW] = dlpR * 0.62f;
		dW = (dW + 1) & (DLY_N - 1);

		// reverb
		float rin = (0.5f * (sl + sr) * rSend + (drmL[i] + drmR[i]) * 0.06f + (rdL + rdR) * 0.15f) * 0.03f;
		float rl = 0.0f, rr = 0.0f;
		for (int c = 0; c < 4; c++) {
			rl += comb(rin, combBufL[c], &combIdxL[c], combLen[c], &combStL[c], 0.85f, 0.35f);
			rr += comb(rin, combBufR[c], &combIdxR[c], combLen[c] + SPREAD, &combStR[c], 0.85f, 0.35f);
		}
		for (int a = 0; a < 2; a++) {
			rl = allpass(rl, apBufL[a], &apIdxL[a], apLen[a]);
			rr = allpass(rr, apBufR[a], &apIdxR[a], apLen[a] + SPREAD);
		}

		float L = sl + drmL[i] + rdL * space * 0.6f + rl * space * 0.9f;
		float R = sr + drmR[i] + rdR * space * 0.6f + rr * space * 0.9f;

		// age: sampler hold + crush, cassette rolloff, hiss, crackle
		if (holdCnt++ >= holdN) { holdCnt = 0; holdL = L; holdR = R; }
		L = holdL; R = holdR;
		if (levels > 0.0f) { L = floorf(L * levels + 0.5f) / levels; R = floorf(R * levels + 0.5f) / levels; }
		aL1 += (L - aL1) * ageLPc; aL2 += (aL1 - aL2) * ageLPc;
		aR1 += (R - aR1) * ageLPc; aR2 += (aR1 - aR2) * ageLPc;
		L = aL2; R = aR2;
		if ((xr() & 0xFFFF) < crackProb) crk = frand() * 0.3f * age;
		L += frand() * hiss + crk; R += frand() * hiss + crk;
		crk *= 0.55f;

		// tape wow & flutter
		tapeL[tW] = L; tapeR[tW] = R;
		float dd = d0 + (d1 - d0) * ((float)i / (float)n);
		float rp = (float)(tW + TAPE_N) - dd;
		L = readFrac(tapeL, TAPE_N - 1, rp);
		R = readFrac(tapeR, TAPE_N - 1, rp);
		tW = (tW + 1) & (TAPE_N - 1);

		fx_tick(&L, &R);   // drop-in performance FX (FX tab)
		L = softclip(L * 1.1f); R = softclip(R * 1.1f);
		out[i * 2]     = (s16)(L * 32000.0f);
		out[i * 2 + 1] = (s16)(R * 32000.0f);

		float m = 0.5f * (L + R);
		g_scope[g_scope_pos] = m;
		g_scope_pos = (g_scope_pos + 1) & (SCOPE_N - 1);
		lvl += (fabsf(m) - lvl) * 0.001f;
	}
	rec_audio_block(out, n, g_groove.barHit);   // tape: capture what you hear
	rec_audio_play(out, n);                     // tape: preview playback
	g_level = lvl;
}

void synth_render(s16* out, int frames) {
	while (evR != evW) {
		Ev e = evq[evR];
		__sync_synchronize();
		evR = (evR + 1) & (EVN - 1);
		switch (e.type) {
		case EV_ON:  v_note_on(e.id, e.note); break;
		case EV_OFF: v_note_off(e.id); break;
		case EV_SUS_ON: sustainOn = true; break;
		case EV_SUS_OFF:
			sustainOn = false;
			for (int i = 0; i < NVOICES; i++)
				if (voices[i].active && voices[i].sustained) { voices[i].sustained = 0; voices[i].stage = 2; }
			break;
		case EV_ALL_OFF:
			for (int i = 0; i < NVOICES; i++) if (voices[i].active) { voices[i].stage = 2; voices[i].id = -1; }
			break;
		}
	}
	int done = 0;
	while (done < frames) {
		int n = frames - done; if (n > BLOCK) n = BLOCK;
		render_block(out + done * 2, n);
		done += n;
	}
}
