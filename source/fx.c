// Faded Signal - drop-in performance FX on the master bus.
// Buffer FX (stutter, tape stop, reverse) read from a 4-second capture of the mix;
// the rest are inserts, plus two "throw" sends (dub delay, wash) whose tails ring out.
#include <math.h>
#include <string.h>
#include <stdio.h>
#include "fx.h"
#include "synth.h"

#define CAP_N  131072            // ~4.1 s capture
#define CAP_M  (CAP_N - 1)
#define DUB_N  131072
#define DUB_M  (DUB_N - 1)
#define WARP_N 2048
#define WARP_M (WARP_N - 1)
#define PI_F   3.14159265f
#define TWO_PI 6.28318531f

volatile int   g_fx_on[FX_COUNT];
volatile float g_fx_x[FX_COUNT], g_fx_y[FX_COUNT];
volatile float g_fx_level[FX_COUNT];

static const char* NAMES[FX_COUNT]  = { "STUTTER", "TAPE STOP", "REVERSE", "LOW PASS", "HIGH PASS", "RADIO",
                                        "LO-FI", "WARP", "VINYL", "GATE", "DUB DELAY", "WASH" };
static const char* XLAB[FX_COUNT]   = { "DIV", "TIME", "LENGTH", "CUTOFF", "CUTOFF", "TUNE",
                                        "RATE", "DEPTH", "DUST", "RATE", "TIME", "TONE" };
static const char* YLAB[FX_COUNT]   = { "GATE", "FLOOR", "SPEED", "RESO", "RESO", "DRIVE",
                                        "BITS", "SPEED", "TONE", "DEPTH", "FEEDBACK", "SIZE" };
static const float DEFX[FX_COUNT]   = { 0.5f, 0.4f, 0.4f, 0.35f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.4f, 0.5f };
static const float DEFY[FX_COUNT]   = { 1.0f, 0.0f, 0.5f, 0.5f, 0.4f, 0.5f, 0.5f, 0.4f, 0.4f, 1.0f, 0.6f, 0.7f };

const char* fx_name(int i)   { return (i >= 0 && i < FX_COUNT) ? NAMES[i] : ""; }
const char* fx_xlabel(int i) { return (i >= 0 && i < FX_COUNT) ? XLAB[i] : ""; }
const char* fx_ylabel(int i) { return (i >= 0 && i < FX_COUNT) ? YLAB[i] : ""; }

// tempo-synced choices
static const float STUT_BEATS[5] = { 1.0f, 0.5f, 0.25f, 0.125f, 0.0625f };
static const char*  STUT_NAMES[5] = { "1/4", "1/8", "1/16", "1/32", "1/64" };
static const float REV_BEATS[4]  = { 0.5f, 1.0f, 2.0f, 4.0f };
static const char*  REV_NAMES[4]  = { "1/8", "1/4", "1/2", "1 BAR" };
static const float DUB_BEATS[5]  = { 0.25f, 0.5f, 0.75f, 1.0f, 1.5f };
static const char*  DUB_NAMES[5]  = { "1/16", "1/8", "1/8 dot", "1/4", "1/4 dot" };
static const float GATE_CYC[4]   = { 1.0f, 2.0f, 4.0f, 8.0f };
static const char*  GATE_NAMES[4] = { "1/4", "1/8", "1/16", "1/32" };

static inline int pick(float v, int n) { int i = (int)(v * n); return i < 0 ? 0 : (i >= n ? n - 1 : i); }

void fx_value_text(int i, int axis, char* out, int size) {
	float x = g_fx_x[i], y = g_fx_y[i];
	float v = axis ? y : x;
	switch (i) {
	case FX_STUTTER:  if (!axis) snprintf(out, size, "%s", STUT_NAMES[pick(x, 5)]); else snprintf(out, size, "%d%%", (int)(15 + 85 * y)); break;
	case FX_TAPESTOP: if (!axis) snprintf(out, size, "%.1fs", 0.15f + x * 2.0f); else if (y < 0.02f) snprintf(out, size, "STOP"); else snprintf(out, size, "%d%%", (int)(y * 50)); break;
	case FX_REVERSE:  if (!axis) snprintf(out, size, "%s", REV_NAMES[pick(x, 4)]); else snprintf(out, size, "%.2fx", 0.5f + y); break;
	case FX_LPF:      if (!axis) snprintf(out, size, "%dHz", (int)(60.0f * exp2f(x * 8.0f))); else snprintf(out, size, "%d%%", (int)(v * 100)); break;
	case FX_HPF:      if (!axis) snprintf(out, size, "%dHz", (int)(20.0f * exp2f(x * 9.5f))); else snprintf(out, size, "%d%%", (int)(v * 100)); break;
	case FX_RADIO:    if (!axis) snprintf(out, size, "%dHz", (int)(250.0f * exp2f(x * 4.3f))); else snprintf(out, size, "%d%%", (int)(v * 100)); break;
	case FX_LOFI:     if (!axis) snprintf(out, size, "1/%d", 1 + (int)(x * 11)); else snprintf(out, size, "%d bit", (int)(16 - y * 12)); break;
	case FX_WARP:     if (!axis) snprintf(out, size, "%.1fms", (0.0005f + x * 0.012f) * 1000.0f); else snprintf(out, size, "%.1fHz", 0.3f + y * 7.0f); break;
	case FX_VINYL:    if (!axis) snprintf(out, size, "%d%%", (int)(x * 100)); else snprintf(out, size, "%dHz", (int)(2500 + y * 6000)); break;
	case FX_GATE:     if (!axis) snprintf(out, size, "%s", GATE_NAMES[pick(x, 4)]); else snprintf(out, size, "%d%%", (int)(y * 100)); break;
	case FX_DUB:      if (!axis) snprintf(out, size, "%s", DUB_NAMES[pick(x, 5)]); else snprintf(out, size, "%d%%", (int)((0.3f + y * 0.65f) * 100)); break;
	case FX_WASH:     snprintf(out, size, "%d%%", (int)(v * 100)); break;
	default: out[0] = 0;
	}
}

// ---------------------------------------------------------------- state
static u32 frng = 0x2545F491u;
static inline float frnd(void) { frng ^= frng << 13; frng ^= frng >> 17; frng ^= frng << 5; return (float)(s32)frng * (1.0f / 2147483648.0f); }

static inline float sclip(float x) {
	if (x > 3.0f) return 1.0f;
	if (x < -3.0f) return -1.0f;
	float x2 = x * x;
	return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

static float capL[CAP_N], capR[CAP_N];
static int capW = 0;
static float mixv[FX_COUNT];
static int wasOn[FX_COUNT];
static float sx[FX_COUNT], sy[FX_COUNT];
static float beatSmp = 16000.0f, mixStep = 0.005f;

static inline float capRead(const float* b, double pos) {
	int i = (int)pos; float f = (float)(pos - i);
	return b[i & CAP_M] + (b[(i + 1) & CAP_M] - b[i & CAP_M]) * f;
}

// stutter
static int stStart, stLen = 4000, stPos;
static float stGate = 1.0f;
// tape stop
static double tsPos;
static float tsRate = 1.0f, tsDec, tsFloor;
// reverse
static int rvStart, rvLen = 16000;
static float rvPos, rvSpeed = 1.0f;

// filters (TPT state-variable)
typedef struct { float ic1, ic2; } Svf;
typedef struct { float a1, a2, a3, k; } SvfC;
static Svf lpL, lpR, hpL, hpR, bpL, bpR;
static SvfC cLP, cHP, cBP;
static float radioDrive = 1.0f;

static SvfC svfc(float fc, float res) {
	SvfC c;
	if (fc < 20.0f) fc = 20.0f;
	if (fc > 14000.0f) fc = 14000.0f;
	float g = tanf(PI_F * fc / SR);
	c.k = 2.0f - 1.94f * res;
	c.a1 = 1.0f / (1.0f + g * (g + c.k)); c.a2 = g * c.a1; c.a3 = g * c.a2;
	return c;
}
static inline void svf(Svf* s, const SvfC* c, float x, float* lp, float* bp) {
	float v3 = x - s->ic2;
	float v1 = c->a1 * s->ic1 + c->a2 * v3;
	float v2 = s->ic2 + c->a2 * s->ic1 + c->a3 * v3;
	s->ic1 = 2.0f * v1 - s->ic1;
	s->ic2 = 2.0f * v2 - s->ic2;
	*lp = v2; *bp = v1;
}

// lo-fi
static float lfHoldL, lfHoldR, lfQ = 0.0f;
static int lfCnt, lfN;
// warp
static float wpL[WARP_N], wpR[WARP_N];
static int wpW;
static float wpPh, wpDepth = 100.0f, wpRate = 1.0f;
// vinyl
static float vnL, vnR, vnA = 0.5f, vnCrk, vnDust;
// gate
static float gtPh, gtRate, gtDepth, gtEnv = 1.0f;
// dub delay
static float dubL[DUB_N], dubR[DUB_N];
static int dubW, dubT = 8000;
static float dubFb = 0.6f, dubLpL, dubLpR;
// wash reverb
static const int wCombLen[4] = { 1013, 1093, 1171, 1259 };
static const int wApLen[2] = { 347, 113 };
#define WSPREAD 23
static float wcL[4][1300], wcR[4][1300], wcStL[4], wcStR[4];
static int wcIL[4], wcIR[4];
static float waL[2][400], waR[2][400];
static int waIL[2], waIR[2];
static float wFb = 0.9f, wDamp = 0.3f;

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

void fx_init(void) {
	for (int i = 0; i < FX_COUNT; i++) {
		g_fx_on[i] = 0; g_fx_x[i] = DEFX[i]; g_fx_y[i] = DEFY[i];
		sx[i] = DEFX[i]; sy[i] = DEFY[i]; mixv[i] = 0.0f; wasOn[i] = 0;
	}
}

static void engage(int i) {
	switch (i) {
	case FX_STUTTER:
		stLen = (int)(STUT_BEATS[pick(sx[i], 5)] * beatSmp);
		if (stLen < 64) stLen = 64;
		stStart = (capW - stLen + CAP_N) & CAP_M;
		stPos = 0;
		break;
	case FX_TAPESTOP: tsPos = (double)((capW - 16 + CAP_N) & CAP_M); tsRate = 1.0f; break;
	case FX_REVERSE:  rvStart = capW; rvPos = 0.0f; break;
	case FX_GATE:     gtPh = 0.0f; break;
	case FX_WARP:     wpPh = 0.0f; break;
	}
}

void fx_begin(int frames, float bpm) {
	(void)frames;
	if (bpm < 30.0f) bpm = 30.0f;
	beatSmp = 60.0f / bpm * SR;
	mixStep = 1.0f / (0.006f * SR);
	for (int i = 0; i < FX_COUNT; i++) {
		sx[i] += (g_fx_x[i] - sx[i]) * 0.12f;
		sy[i] += (g_fx_y[i] - sy[i]) * 0.12f;
		int on = g_fx_on[i];
		if (on && !wasOn[i]) engage(i);
		wasOn[i] = on;
		g_fx_level[i] = mixv[i];
	}

	// stutter: follow DIV changes while held, keep the slice start
	int nl = (int)(STUT_BEATS[pick(sx[FX_STUTTER], 5)] * beatSmp);
	if (nl < 64) nl = 64;
	if (nl != stLen) { stLen = nl; stPos %= stLen; }
	stGate = 0.15f + 0.85f * sy[FX_STUTTER];

	tsDec = 1.0f / ((0.15f + sx[FX_TAPESTOP] * 2.0f) * SR);
	tsFloor = sy[FX_TAPESTOP] * 0.5f;

	rvLen = (int)(REV_BEATS[pick(sx[FX_REVERSE], 4)] * beatSmp);
	if (rvLen > CAP_N - 4096) rvLen = CAP_N - 4096;
	if (rvLen < 256) rvLen = 256;
	rvSpeed = 0.5f + sy[FX_REVERSE];

	cLP = svfc(60.0f * exp2f(sx[FX_LPF] * 8.0f), sy[FX_LPF] * 0.92f);
	cHP = svfc(20.0f * exp2f(sx[FX_HPF] * 9.5f), sy[FX_HPF] * 0.92f);
	cBP = svfc(250.0f * exp2f(sx[FX_RADIO] * 4.3f), 0.55f);
	radioDrive = 1.0f + sy[FX_RADIO] * 8.0f;

	lfN = (int)(sx[FX_LOFI] * 11.0f);
	lfQ = exp2f(15.0f - sy[FX_LOFI] * 12.0f);

	wpDepth = (0.0005f + sx[FX_WARP] * 0.012f) * SR;
	wpRate = 0.3f + sy[FX_WARP] * 7.0f;

	vnDust = sx[FX_VINYL];
	vnA = 1.0f - expf(-TWO_PI * (2500.0f + sy[FX_VINYL] * 6000.0f) / SR);

	gtRate = GATE_CYC[pick(sx[FX_GATE], 4)] / beatSmp;
	gtDepth = sy[FX_GATE];

	dubT = (int)(DUB_BEATS[pick(sx[FX_DUB], 5)] * beatSmp);
	if (dubT > DUB_N - 2) dubT = DUB_N - 2;
	if (dubT < 64) dubT = 64;
	dubFb = 0.3f + sy[FX_DUB] * 0.65f;

	wFb = 0.82f + sy[FX_WASH] * 0.155f;
	wDamp = 0.65f - sx[FX_WASH] * 0.55f;
}

void fx_tick(float* pL, float* pR) {
	float L = *pL, R = *pR;
	capL[capW] = L; capR[capW] = R;

	for (int i = 0; i < FX_COUNT; i++) {
		if (g_fx_on[i]) { if (mixv[i] < 1.0f) { mixv[i] += mixStep; if (mixv[i] > 1.0f) mixv[i] = 1.0f; } }
		else if (mixv[i] > 0.0f) { mixv[i] -= mixStep; if (mixv[i] < 0.0f) mixv[i] = 0.0f; }
	}

	float sL = L, sR = R, m;

	// --- buffer FX: tape stop, reverse, stutter (later ones win)
	if ((m = mixv[FX_TAPESTOP]) > 0.0f) {
		tsRate -= tsDec;
		if (tsRate < tsFloor) tsRate = tsFloor;
		tsPos += tsRate;
		if (tsPos >= CAP_N) tsPos -= CAP_N;
		float amp = tsRate < 0.25f ? tsRate * 4.0f : 1.0f;
		sL += (capRead(capL, tsPos) * amp - sL) * m;
		sR += (capRead(capR, tsPos) * amp - sR) * m;
	}
	if ((m = mixv[FX_REVERSE]) > 0.0f) {
		double pos = (double)(rvStart + CAP_N * 2) - 1.0 - rvPos;
		float env = 1.0f;
		if (rvPos < 96.0f) env = rvPos / 96.0f;
		if (rvLen - rvPos < 96.0f) env = (rvLen - rvPos) / 96.0f;
		sL += (capRead(capL, pos) * env - sL) * m;
		sR += (capRead(capR, pos) * env - sR) * m;
		rvPos += rvSpeed;
		if (rvPos >= rvLen) rvPos -= rvLen;
	}
	if ((m = mixv[FX_STUTTER]) > 0.0f) {
		int idx = (stStart + stPos) & CAP_M;
		float env = 1.0f;
		int gateEnd = (int)(stGate * stLen);
		if (stPos < 48) env = stPos / 48.0f;
		if (stPos > gateEnd - 64) env *= (gateEnd - stPos) / 64.0f;
		if (env < 0.0f) env = 0.0f;
		if (stLen - stPos < 48) env *= (stLen - stPos) / 48.0f;
		sL += (capL[idx] * env - sL) * m;
		sR += (capR[idx] * env - sR) * m;
		if (++stPos >= stLen) stPos = 0;
	}

	// --- warp (deep tape wobble)
	wpL[wpW] = sL; wpR[wpW] = sR;
	if ((m = mixv[FX_WARP]) > 0.0f) {
		wpPh += wpRate / SR; if (wpPh >= 1.0f) wpPh -= 1.0f;
		float d = 24.0f + wpDepth * (0.5f + 0.5f * sinf(TWO_PI * wpPh));
		float rp = (float)(wpW + WARP_N) - d;
		int i = (int)rp; float f = rp - i;
		float wl = wpL[i & WARP_M] + (wpL[(i + 1) & WARP_M] - wpL[i & WARP_M]) * f;
		float wr = wpR[i & WARP_M] + (wpR[(i + 1) & WARP_M] - wpR[i & WARP_M]) * f;
		sL += (wl - sL) * m; sR += (wr - sR) * m;
	}
	wpW = (wpW + 1) & WARP_M;

	// --- filters
	float lp, bp;
	if ((m = mixv[FX_LPF]) > 0.0f) {
		svf(&lpL, &cLP, sL, &lp, &bp); sL += (lp - sL) * m;
		svf(&lpR, &cLP, sR, &lp, &bp); sR += (lp - sR) * m;
	}
	if ((m = mixv[FX_HPF]) > 0.0f) {
		float hp;
		svf(&hpL, &cHP, sL, &lp, &bp); hp = sL - cHP.k * bp - lp; sL += (hp - sL) * m;
		svf(&hpR, &cHP, sR, &lp, &bp); hp = sR - cHP.k * bp - lp; sR += (hp - sR) * m;
	}
	if ((m = mixv[FX_RADIO]) > 0.0f) {
		float mono = 0.5f * (sL + sR), bl, br;
		svf(&bpL, &cBP, mono * 0.8f + sL * 0.2f, &lp, &bl);
		svf(&bpR, &cBP, mono * 0.8f + sR * 0.2f, &lp, &br);
		float g = 1.6f / sqrtf(radioDrive);
		sL += (sclip(bl * radioDrive) * g - sL) * m;
		sR += (sclip(br * radioDrive) * g - sR) * m;
	}

	// --- textures
	if ((m = mixv[FX_LOFI]) > 0.0f) {
		if (lfCnt++ >= lfN) { lfCnt = 0; lfHoldL = sL; lfHoldR = sR; }
		float cl = floorf(lfHoldL * lfQ + 0.5f) / lfQ, cr = floorf(lfHoldR * lfQ + 0.5f) / lfQ;
		sL += (cl - sL) * m; sR += (cr - sR) * m;
	}
	if ((m = mixv[FX_VINYL]) > 0.0f) {
		vnL += (sL - vnL) * vnA; vnR += (sR - vnR) * vnA;
		if ((frng & 0xFFFF) < (u32)(vnDust * vnDust * 90.0f + 2.0f)) vnCrk = frnd() * (0.15f + 0.35f * vnDust);
		float hiss = frnd() * 0.004f;
		sL += (vnL + vnCrk + hiss - sL) * m;
		sR += (vnR + vnCrk + hiss - sR) * m;
		vnCrk *= 0.5f;
	}
	if ((m = mixv[FX_GATE]) > 0.0f) {
		gtPh += gtRate; if (gtPh >= 1.0f) gtPh -= 1.0f;
		float target = gtPh < 0.5f ? 1.0f : 1.0f - gtDepth;
		gtEnv += (target - gtEnv) * 0.03f;
		float g = 1.0f + (gtEnv - 1.0f) * m;
		sL *= g; sR *= g;
	}

	// --- throws: the send follows the pad, the tails ring on
	{
		float send = mixv[FX_DUB];
		float rdL = dubL[(dubW - dubT) & DUB_M], rdR = dubR[(dubW - dubT) & DUB_M];
		dubLpL += (rdR - dubLpL) * 0.3f; dubLpR += (rdL - dubLpR) * 0.3f;
		dubL[dubW] = 0.5f * (sL + sR) * send + sclip(dubLpL * dubFb * 1.05f);
		dubR[dubW] = sclip(dubLpR * dubFb * 1.05f);
		dubW = (dubW + 1) & DUB_M;
		sL += rdL * 0.8f; sR += rdR * 0.8f;
	}
	{
		float send = mixv[FX_WASH];
		float rin = 0.5f * (sL + sR) * send * 0.03f, rl = 0.0f, rr = 0.0f;
		for (int c = 0; c < 4; c++) {
			rl += comb(rin, wcL[c], &wcIL[c], wCombLen[c], &wcStL[c], wFb, wDamp);
			rr += comb(rin, wcR[c], &wcIR[c], wCombLen[c] + WSPREAD, &wcStR[c], wFb, wDamp);
		}
		for (int a = 0; a < 2; a++) {
			rl = allpass(rl, waL[a], &waIL[a], wApLen[a]);
			rr = allpass(rr, waR[a], &waIR[a], wApLen[a] + WSPREAD);
		}
		float duck = 1.0f - 0.35f * send;
		sL = sL * duck + rl; sR = sR * duck + rr;
	}

	capW = (capW + 1) & CAP_M;
	*pL = sL; *pR = sR;
}
