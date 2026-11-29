// Faded Signal - a hazy, tape-worn synth + groovebox for New 3DS / New 2DS XL
#include <3ds.h>
#include <citro2d.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include <sys/stat.h>
#include <stdlib.h>
#include "synth.h"
#include "engine.h"
#include "genie_ui.h"
#include "fx.h"
#include "rec.h"

#define TWO_PI_F 6.28318531f

// ---------------------------------------------------------------- audio
#define FRAMES 256
#define NBUFS  4
static ndspWaveBuf wbuf[NBUFS];
static s16* audioMem;
static LightEvent audioEvent;
static volatile bool runAudio = true;
static Thread audioTh;

static void onNdspFrame(void* d) { (void)d; LightEvent_Signal(&audioEvent); }

static void audioThread(void* arg) {
	(void)arg;
	// flush-to-zero + default-NaN: avoid slow denormal handling in VFP
	u32 fpscr;
	__asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
	fpscr |= (1u << 24) | (1u << 25);
	__asm__ volatile("vmsr fpscr, %0" : : "r"(fpscr));

	while (runAudio) {
		for (int i = 0; i < NBUFS; i++) {
			if (wbuf[i].status == NDSP_WBUF_DONE) {
				synth_render(wbuf[i].data_pcm16, FRAMES);
				DSP_FlushDataCache(wbuf[i].data_pcm16, FRAMES * 4);
				ndspChnWaveBufAdd(0, &wbuf[i]);
			}
		}
		LightEvent_Wait(&audioEvent);
	}
}

static bool audio_start(void) {
	if (R_FAILED(ndspInit())) return false;
	ndspSetOutputMode(NDSP_OUTPUT_STEREO);
	ndspChnReset(0);
	ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
	ndspChnSetRate(0, SR);
	ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
	float mix[12] = { 1.0f, 1.0f };
	ndspChnSetMix(0, mix);

	audioMem = (s16*)linearAlloc(FRAMES * 4 * NBUFS);
	memset(audioMem, 0, FRAMES * 4 * NBUFS);
	memset(wbuf, 0, sizeof(wbuf));
	for (int i = 0; i < NBUFS; i++) {
		wbuf[i].data_vaddr = audioMem + i * FRAMES * 2;
		wbuf[i].nsamples = FRAMES;
		synth_render(wbuf[i].data_pcm16, FRAMES);
		DSP_FlushDataCache(wbuf[i].data_pcm16, FRAMES * 4);
		ndspChnWaveBufAdd(0, &wbuf[i]);
	}

	LightEvent_Init(&audioEvent, RESET_ONESHOT);
	ndspSetCallback(onNdspFrame, NULL);

	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	audioTh = threadCreate(audioThread, NULL, 32 * 1024, prio - 1, 2, false);   // New 3DS core 2
	if (!audioTh) audioTh = threadCreate(audioThread, NULL, 32 * 1024, prio - 1, -2, false);
	return audioTh != NULL;
}

static void audio_stop(void) {
	runAudio = false;
	LightEvent_Signal(&audioEvent);
	if (audioTh) { threadJoin(audioTh, U64_MAX); threadFree(audioTh); }
	ndspChnWaveBufClear(0);
	ndspExit();
	if (audioMem) linearFree(audioMem);
}

// ---------------------------------------------------------------- music data
static const Preset presets[] = {
	//  name             wave  det   cut   reso  env   att   rel   wob   age   space   sub   chor  sus   dec   bpm
	{ "Faded Pad",     { 0.20, 0.55, 0.45, 0.15, 0.35, 0.55, 0.60, 0.55, 0.40, 0.60 }, 0.25, 0.85, 0.80, 1.5, 84 },
	{ "Tape Lead",     { 0.60, 0.25, 0.50, 0.35, 0.45, 0.08, 0.35, 0.70, 0.35, 0.45 }, 0.30, 0.50, 0.70, 0.8, 90 },
	{ "Hexagon Bells", { 1.00, 0.15, 0.60, 0.20, 0.55, 0.00, 0.55, 0.40, 0.30, 0.70 }, 0.10, 0.60, 0.00, 0.7, 80 },
	{ "Sunday Organ",  { 0.85, 0.10, 0.55, 0.05, 0.10, 0.03, 0.20, 0.50, 0.50, 0.40 }, 0.50, 0.65, 1.00, 1.0, 86 },
	{ "Broken VHS",    { 0.30, 0.70, 0.35, 0.45, 0.60, 0.20, 0.50, 1.00, 0.85, 0.55 }, 0.20, 1.00, 0.75, 1.2, 76 },
	{ "Low Sun Bass",  { 0.50, 0.20, 0.25, 0.40, 0.50, 0.00, 0.25, 0.30, 0.40, 0.15 }, 0.80, 0.20, 0.50, 0.4, 88 },
};
#define NPRESETS (int)(sizeof(presets) / sizeof(presets[0]))

typedef struct { const char* name; int iv[7]; int n; } Scale;
static const Scale scales[] = {
	{ "Dorian",      { 0, 2, 3, 5, 7, 9, 10 }, 7 },
	{ "Aeolian",     { 0, 2, 3, 5, 7, 8, 10 }, 7 },
	{ "Ionian",      { 0, 2, 4, 5, 7, 9, 11 }, 7 },
	{ "Lydian",      { 0, 2, 4, 6, 7, 9, 11 }, 7 },
	{ "Mixolydian",  { 0, 2, 4, 5, 7, 9, 10 }, 7 },
	{ "Phrygian",    { 0, 1, 3, 5, 7, 8, 10 }, 7 },
	{ "Locrian",     { 0, 1, 3, 5, 6, 8, 10 }, 7 },
	{ "Harm Minor",  { 0, 2, 3, 5, 7, 8, 11 }, 7 },
	{ "Mel Minor",   { 0, 2, 3, 5, 7, 9, 11 }, 7 },
	{ "Phryg Dom",   { 0, 1, 4, 5, 7, 8, 10 }, 7 },
	{ "Lydian Dom",  { 0, 2, 4, 6, 7, 9, 10 }, 7 },
	{ "Hung Minor",  { 0, 2, 3, 6, 7, 8, 11 }, 7 },
	{ "Maj Pent",    { 0, 2, 4, 7, 9 }, 5 },
	{ "Min Pent",    { 0, 3, 5, 7, 10 }, 5 },
	{ "Blues",       { 0, 3, 5, 6, 7, 10 }, 6 },
	{ "Hirajoshi",   { 0, 2, 3, 7, 8 }, 5 },
	{ "In Sen",      { 0, 1, 5, 7, 10 }, 5 },
	{ "Whole Tone",  { 0, 2, 4, 6, 8, 10 }, 6 },
};
#define NSCALES (int)(sizeof(scales) / sizeof(scales[0]))
static const char* noteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
static const char* paramNames[P_COUNT] = { "WAVE", "DETUNE", "CUTOFF", "RESO", "ENV", "ATTACK", "RELEASE", "WOBBLE", "AGE", "SPACE" };

// play buttons, in "around the pad" order: left hand = degrees 1-4, right hand = 5-8
static const u32 playKeys[8] = { KEY_DDOWN, KEY_DLEFT, KEY_DUP, KEY_DRIGHT, KEY_B, KEY_Y, KEY_X, KEY_A };

enum { TAB_HEX, TAB_GROOVE, TAB_FX, TAB_TAPE };
#define NUM_TABS 4
#define TABS_W 286        // the REC button sits right of the tabs
static int tab = TAB_HEX;
static int presetIdx = 0, scaleIdx = 0, rootKey = 2, octave = 3;
static bool chordMode = false, sustain = false, beatOn = false;
static bool audioOk = false;

// ---------------------------------------------------------------- note bookkeeping (HEX tab)
#define TOUCH_ID 200
static int idNote[256];
static int held[128];
static void seqrec_on(int id, int note);   // SEQ REC (below): live play -> GROOVE
static void seqrec_off(int id);
static void seqrec_toggle(void);
static void seqrec_undo(void);
static void drawSeqRecStrip(void);
static bool seqRec = false, recUndoOk = false;
static int recLastStep = -1, recLastTrack = -1, recFlash = 0;

static void noteOff(int id) {
	if (idNote[id] < 0) return;
	held[idNote[id]]--;
	idNote[id] = -1;
	synth_note_off(id);
	seqrec_off(id);
}
static void noteOn(int id, int note) {
	if (note < 0 || note > 127) return;
	noteOff(id);
	idNote[id] = note;
	held[note]++;
	synth_note_on(id, note);
	seqrec_on(id, note);
}

static int degreeNote(int d) {
	const Scale* s = &scales[scaleIdx];
	int oct = d / s->n, r = d % s->n;
	if (r < 0) { r += s->n; oct--; }
	return 12 * (octave + 1) + rootKey + s->iv[r] + 12 * oct;
}

static void pressButton(int b) {
	int base = 1 + b * 8;
	if (!chordMode) { noteOn(base, degreeNote(b)); return; }
	// stacked-thirds chord with a low root: 1-3-5-7-9
	noteOn(base + 0, degreeNote(b) - 12);
	noteOn(base + 1, degreeNote(b + 2));
	noteOn(base + 2, degreeNote(b + 4));
	noteOn(base + 3, degreeNote(b + 6));
	noteOn(base + 4, degreeNote(b + 8));
}
static void releaseButton(int b) {
	for (int k = 0; k < 5; k++) noteOff(1 + b * 8 + k);
}

static void loadPreset(int i) {
	const Preset* p = &presets[i];
	for (int k = 0; k < P_COUNT; k++) g_param[k] = p->p[k];
	g_sub = p->sub; g_chorus = p->chorus; g_sus = p->sus; g_decay = p->decay; g_bpm = p->bpm;
}

static void syncScaleToGroove(void) {
	const Scale* s = &scales[scaleIdx];
	for (int i = 0; i < s->n; i++) g_groove.diaIv[i] = s->iv[i];
	g_groove.diaN = s->n;
	g_groove.diaRoot = rootKey;
}

// ---------------------------------------------------------------- drawing helpers
static C2D_TextBuf tbuf;
#define RGBA(r, g, b, a) ((u32)(r) | ((u32)(g) << 8) | ((u32)(b) << 16) | ((u32)(a) << 24))
static const u32 CREAM  = RGBA(0xef, 0xe3, 0xc8, 0xff);
static const u32 ORANGE = RGBA(0xe3, 0x9b, 0x57, 0xff);
static const u32 TEAL   = RGBA(0x79, 0xa9, 0xa6, 0xff);
static const u32 BROWN  = RGBA(0x2b, 0x22, 0x1d, 0xff);
static const u32 DIM    = RGBA(0x8a, 0x7a, 0x68, 0xff);
static const u32 CELL   = RGBA(0x3a, 0x2e, 0x28, 0xff);
static const u32 CELLB  = RGBA(0x4a, 0x3c, 0x33, 0xff);
static const u32 LOCKC  = RGBA(0xf2, 0xc4, 0x6d, 0xff);
static const u32 WARN   = RGBA(0xc9, 0x6b, 0x5a, 0xff);
static const u32 TRACKC[NUM_TRACKS] = {
	RGBA(0xc9, 0x6b, 0x5a, 0xff), // KICK  dusty red
	RGBA(0xd9, 0xa6, 0x48, 0xff), // SNARE mustard
	RGBA(0x79, 0xa9, 0xa6, 0xff), // METAL teal
	RGBA(0x8f, 0xa8, 0x76, 0xff), // PERC  sage
	RGBA(0xe3, 0x9b, 0x57, 0xff), // HEX   sun orange
	RGBA(0xb3, 0x8b, 0xb0, 0xff), // CHORD faded mauve
};

static u32 dimmed(u32 c, float k) {
	u32 r = c & 0xff, g = (c >> 8) & 0xff, b = (c >> 16) & 0xff;
	return RGBA((u32)(r * k), (u32)(g * k), (u32)(b * k), 0xff);
}

// Depth: draw order must be non-decreasing in depth (citro2d depth test).
static void txt(float x, float y, float s, u32 col, u32 flags, const char* fmt, ...) {
	char b[192];
	va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
	C2D_Text t;
	C2D_TextParse(&t, tbuf, b);
	C2D_TextOptimize(&t);
	C2D_DrawText(&t, C2D_WithColor | flags, x, y, 0.9f, s, s, col);
}
static void box(float x, float y, float w, float h, float z, u32 c) { C2D_DrawRectSolid(x, y, z, w, h, c); }
static void outline(float x, float y, float w, float h, float z, u32 c) {
	box(x, y, w, 1, z, c); box(x, y + h - 1, w, 1, z, c); box(x, y, 1, h, z, c); box(x + w - 1, y, 1, h, z, c);
}

static float frameT = 0.0f, hexPulse = 0.0f;
static int lastStep = -1;

// ---------------------------------------------------------------- groove state
#define SAVE_DIR   "sdmc:/3ds/fadedsignal"
#define SAVE_PATH  "sdmc:/3ds/fadedsignal/groove.gbx"
#define SAVE_MAGIC 0x34475346u  // "FSG4" (64 steps, note lengths, kits, played chords)
#define SAVE_MAGIC_V3 0x33475346u  // "FSG3": loaded and converted
#define P_LEN NUM_PARAMS          // 7th column on the GROOVE table: HEX/CHORD note length
#define MASTER_ROW NUM_TRACKS

static GeniePage G;
static bool genieMode = false;
static int selTrack = 0, selParam = 0;
static int heldStep = -1, heldTrack = -1;
static bool heldEdited = false;
static bool rollMode = false;      // piano-roll view on the GROOVE tab
static int rollTrack = M_HEX;
static char status[64] = "";
static int statusFrames = 0;

static void set_status(const char* msg) { snprintf(status, sizeof(status), "%s", msg); statusFrames = 150; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

typedef struct { u32 magic; u32 size; Pattern pat; } SaveFile;

static void save_pattern(void) {
	mkdir("sdmc:/3ds", 0777);
	mkdir(SAVE_DIR, 0777);
	SaveFile f = { SAVE_MAGIC, sizeof(Pattern), g_groove.pat };
	FILE* fp = fopen(SAVE_PATH, "wb");
	if (!fp) { set_status("SAVE FAILED"); return; }
	bool ok = fwrite(&f, sizeof(f), 1, fp) == 1;
	fclose(fp);
	set_status(ok ? "SAVED TO SD" : "SAVE FAILED");
}

// the FSG3 layout (before played chords), for loading older saves
typedef struct {
	uint8_t steps[NUM_STEPS]; uint8_t vel[NUM_STEPS];
	int16_t locks[NUM_STEPS][NUM_PARAMS]; uint8_t len[NUM_STEPS];
} TrackStepsV3;
typedef struct {
	TrackStepsV3 tr[NUM_TRACKS];
	uint8_t params[NUM_TRACKS][NUM_PARAMS]; uint8_t mute[NUM_TRACKS];
	uint16_t tempo; uint8_t swing, master, pages; uint8_t defLen[NUM_TRACKS]; uint8_t kit;
} PatternV3;

static void load_pattern(void) {
	FILE* fp = fopen(SAVE_PATH, "rb");
	if (!fp) return;
	u32 hdr[2];
	if (fread(hdr, sizeof(hdr), 1, fp) == 1) {
		if (hdr[0] == SAVE_MAGIC && hdr[1] == sizeof(Pattern)) {
			static Pattern p;
			if (fread(&p, sizeof(p), 1, fp) == 1) {
				g_groove.pat = p;
				engine_sanitize(&g_groove.pat);
				set_status("PATTERN LOADED");
			}
		} else if (hdr[0] == SAVE_MAGIC_V3 && hdr[1] == sizeof(PatternV3)) {
			static PatternV3 o;
			if (fread(&o, sizeof(o), 1, fp) == 1) {
				Pattern* P = &g_groove.pat;
				memset(P, 0, sizeof(*P));
				for (int t = 0; t < NUM_TRACKS; t++) {
					memcpy(P->tr[t].steps, o.tr[t].steps, NUM_STEPS);
					memcpy(P->tr[t].vel, o.tr[t].vel, NUM_STEPS);
					memcpy(P->tr[t].locks, o.tr[t].locks, sizeof(o.tr[t].locks));
					memcpy(P->tr[t].len, o.tr[t].len, NUM_STEPS);
				}
				memcpy(P->params, o.params, sizeof(o.params));
				memcpy(P->mute, o.mute, sizeof(o.mute));
				P->tempo = o.tempo; P->swing = o.swing; P->master = o.master; P->pages = o.pages;
				memcpy(P->defLen, o.defLen, sizeof(o.defLen)); P->kit = o.kit;
				engine_sanitize(P);
				set_status("PATTERN LOADED");
			}
		}
	}
	fclose(fp);
}

static bool isMelodic(int t) { return t == M_HEX || t == M_CHORD; }

static void param_text(int t, int s, int p, char* out) {
	if (p == P_LEN) {
		if (!isMelodic(t)) { sprintf(out, "-"); return; }
		sprintf(out, "%d", s >= 0 ? engine_note_len(&g_groove.pat, t, s) : g_groove.pat.defLen[t]);
		return;
	}
	int v = engine_param_get(&g_groove.pat, t, s, p);
	if (engine_param_is_note(t, p)) engine_note_name(v, out);
	else if (t == M_CHORD && p == P_SHAPE) {
		if (s >= 0 && g_groove.pat.tr[t].nv[s]) snprintf(out, 10, "PLAYED");
		else snprintf(out, 10, "%s", engine_chord_name(v));
	}
	else sprintf(out, "%d", v);
}

// ---------------------------------------------------------------- top screen
static void drawScenery(void) {
	C2D_DrawRectangle(0, 0, 0.1f, 400, 240,
		RGBA(0x5f, 0x8e, 0x95, 0xff), RGBA(0x6f, 0x9a, 0x9c, 0xff),
		RGBA(0xe6, 0xbf, 0x93, 0xff), RGBA(0xd9, 0xa8, 0x82, 0xff));
	float sunY = 150.0f + 4.0f * sinf(frameT * 0.21f);
	C2D_DrawCircleSolid(300, sunY, 0.2f, 46, RGBA(0xf2, 0xb0, 0x6a, 0x50));
	C2D_DrawCircleSolid(300, sunY, 0.21f, 36, RGBA(0xf4, 0xa2, 0x5c, 0xd0));
	for (int x = 0; x < 400; x += 4) {
		float h1 = 62 + 12 * sinf(x * 0.012f + 1.3f) + 7 * sinf(x * 0.033f + 0.4f);
		C2D_DrawRectSolid(x, 240 - h1, 0.3f, 4, h1, RGBA(0x7d, 0x80, 0x7a, 0xff));
	}
	for (int x = 0; x < 400; x += 4) {
		float h2 = 38 + 10 * sinf(x * 0.017f + 4.0f) + 5 * sinf(x * 0.051f);
		C2D_DrawRectSolid(x, 240 - h2, 0.31f, 4, h2, RGBA(0x4a, 0x3e, 0x34, 0xff));
	}
	float r = 46.0f + 10.0f * hexPulse, rot = frameT * 0.12f;
	for (int i = 0; i < 6; i++) {
		float a0 = rot + i * (TWO_PI_F / 6.0f), a1 = rot + (i + 1) * (TWO_PI_F / 6.0f);
		u32 c = RGBA(0xef, 0xe3, 0xc8, 0x70 + (int)(hexPulse * 0x60));
		C2D_DrawLine(200 + r * cosf(a0), 112 + r * sinf(a0), c, 200 + r * cosf(a1), 112 + r * sinf(a1), c, 1.5f, 0.4f);
	}
	// oscilloscope with VHS chroma fringing
	int pos = g_scope_pos;
	int start = (pos - 420 + SCOPE_N) & (SCOPE_N - 1);
	for (int j = 0; j < 300; j++) {
		int a = (start - j - 1 + SCOPE_N) & (SCOPE_N - 1), b = (start - j + SCOPE_N) & (SCOPE_N - 1);
		if (g_scope[a] < 0.0f && g_scope[b] >= 0.0f) { start = b; break; }
	}
	float jitter = g_wobble_now * 6.0f;
	for (int i = 0; i < 399; i++) {
		float s0 = g_scope[(start + i) & (SCOPE_N - 1)], s1 = g_scope[(start + i + 1) & (SCOPE_N - 1)];
		float y0 = 112 - s0 * 80, y1 = 112 - s1 * 80;
		float x0 = i + jitter, x1 = i + 1 + jitter;
		C2D_DrawLine(x0 - 2, y0, RGBA(0xe0, 0x60, 0x50, 0x60), x1 - 2, y1, RGBA(0xe0, 0x60, 0x50, 0x60), 1.5f, 0.5f);
		C2D_DrawLine(x0 + 2, y0, RGBA(0x50, 0xc0, 0xd0, 0x60), x1 + 2, y1, RGBA(0x50, 0xc0, 0xd0, 0x60), 1.5f, 0.51f);
		C2D_DrawLine(x0, y0, CREAM, x1, y1, CREAM, 1.5f, 0.52f);
	}
}

static void drawVHS(void) {
	float wob = g_param[P_WOBBLE];
	float by = fmodf(frameT * 37.0f, 300.0f) - 30.0f;
	C2D_DrawRectSolid(0, by, 0.6f, 400, 6 + 8 * wob, RGBA(0xff, 0xff, 0xff, (int)(10 + 40 * wob)));
	for (int y = 0; y < 240; y += 3) C2D_DrawRectSolid(0, y, 0.61f, 400, 1, RGBA(0, 0, 0, 26));
	C2D_DrawRectangle(0, 0, 0.62f, 400, 40, RGBA(0, 0, 0, 90), RGBA(0, 0, 0, 90), RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 0));
	C2D_DrawRectangle(0, 180, 0.62f, 400, 60, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 140), RGBA(0, 0, 0, 140));
}

static void drawTitle(const char* right) {
	txt(13, 9, 0.72f, RGBA(0, 0, 0, 0x60), 0, "FADED SIGNAL");
	txt(12, 8, 0.72f, CREAM, 0, "FADED SIGNAL");
	txt(388, 12, 0.55f, CREAM, C2D_AlignRight, "%s", right);
}

static void drawTopHex(void) {
	drawScenery();
	drawVHS();
	drawTitle(presets[presetIdx].name);

	if (!audioOk) {
		C2D_DrawRectSolid(40, 90, 0.85f, 320, 50, RGBA(0x20, 0x10, 0x10, 0xd0));
		txt(200, 96, 0.5f, CREAM, C2D_AlignCenter, "Audio failed to start.");
		txt(200, 116, 0.42f, CREAM, C2D_AlignCenter, "Dump DSP firmware with DSP1 (sd:/3ds/dspfirm.cdc)");
	}

	char playing[96]; int pl = 0; playing[0] = 0;
	for (int n = 0; n < 128 && pl < 80; n++)
		if (held[n] > 0) pl += snprintf(playing + pl, sizeof(playing) - pl, "%s%d ", noteNames[n % 12], n / 12 - 1);
	txt(12, 168, 0.5f, CREAM, 0, "%s", playing);
	if (g_groove.playing) txt(388, 168, 0.45f, CREAM, C2D_AlignRight, "GROOVE %d BPM", g_groove.pat.tempo);

	if (seqRec || recFlash > 0) drawSeqRecStrip();

	txt(12, 188, 0.5f, CREAM, 0, "%s %s   oct %d   %d bpm", noteNames[rootKey], scales[scaleIdx].name, octave, (int)g_bpm);
	txt(240, 188, 0.5f, chordMode ? ORANGE : DIM, 0, "CHORDS");
	txt(300, 188, 0.5f, sustain ? ORANGE : DIM, 0, "SUS");
	txt(340, 188, 0.5f, beatOn ? ORANGE : DIM, 0, "BEAT");
	if (seqRec)
		txt(12, 214, 0.4f, RGBA(0xef, 0xe3, 0xc8, 0xb0), 0,
			"SEQ REC: one note -> HEX, notes together -> CHORD, hold = length");
	else
		txt(12, 214, 0.4f, RGBA(0xef, 0xe3, 0xc8, 0xb0), 0,
			"D-Pad+ABXY play  L/R oct  ZL sus  ZR chords  SEL beat  START groove");
}

static void panel(void) { C2D_DrawRectSolid(6, 30, 0.63f, 388, 204, RGBA(0x2b, 0x22, 0x1d, 0xd8)); }

static void drawTopSeq(void) {
	char right[48];
	snprintf(right, sizeof(right), "%s %d BPM  %d STEPS", g_groove.playing ? "PLAY" : "STOP",
		g_groove.pat.tempo, engine_length(&g_groove.pat));
	drawScenery();
	drawVHS();
	panel();
	drawTitle(right);

	const float x0 = 88, cw = 43, y0 = 54, rh = 21;
	for (int p = 0; p <= P_LEN; p++)
		txt(x0 + p * cw + cw / 2, 36, 0.4f, p == selParam ? CREAM : DIM, C2D_AlignCenter, "%s", p == P_LEN ? "LEN" : engine_param_name(p));

	bool lockView = heldStep >= 0;
	for (int t = 0; t <= MASTER_ROW; t++) {
		float y = y0 + t * rh;
		bool sel = t == selTrack;
		if (sel) box(10, y - 1, 380, rh - 1, 0.64f, RGBA(0xef, 0xe3, 0xc8, 0x22));
		if (t < NUM_TRACKS) {
			box(14, y + 3, 5, rh - 8, 0.65f, g_groove.pat.mute[t] ? dimmed(TRACKC[t], 0.35f) : TRACKC[t]);
			txt(24, y + 2, 0.45f, sel ? CREAM : DIM, 0, "%s", engine_machine_name(t));
			for (int p = 0; p <= P_LEN; p++) {
				char v[12];
				int step = (lockView && heldTrack == t) ? heldStep : -1;
				bool isLock = step >= 0 && (p == P_LEN ? (isMelodic(t) && g_groove.pat.tr[t].len[step] != 0)
				                                       : g_groove.pat.tr[t].locks[step][p] != LOCK_NONE);
				param_text(t, step, p, v);
				float cx = x0 + p * cw;
				if (sel && p == selParam) box(cx + 3, y, cw - 6, rh - 3, 0.66f, lockView ? dimmed(LOCKC, 0.4f) : CELLB);
				txt(cx + cw / 2, y + 2, 0.4f, isLock ? LOCKC : (sel ? CREAM : RGBA(0xcf, 0xc3, 0xa8, 0xff)), C2D_AlignCenter, "%s", v);
			}
		} else {
			txt(24, y + 2, 0.45f, sel ? CREAM : DIM, 0, "MASTER");
			const char* names[4] = { "TEMPO", "SWING", "VOL", "DRUM KIT" };
			int vals[3] = { g_groove.pat.tempo, g_groove.pat.swing, g_groove.pat.master };
			for (int p = 0; p < 3; p++) {
				float cx = x0 + p * cw;
				if (sel && p == selParam) box(cx + 3, y, cw - 6, rh - 3, 0.66f, CELLB);
				txt(cx + cw / 2, y + 2, 0.4f, sel ? CREAM : RGBA(0xcf, 0xc3, 0xa8, 0xff), C2D_AlignCenter, "%d", vals[p]);
			}
			float kx = x0 + 3 * cw;
			if (sel && selParam == 3) box(kx + 3, y, cw * 2 - 6, rh - 3, 0.66f, CELLB);
			txt(kx + cw, y + 2, 0.4f, sel ? CREAM : RGBA(0xcf, 0xc3, 0xa8, 0xff), C2D_AlignCenter, "%s", engine_kit_name(g_groove.pat.kit));
			if (sel) txt(x0 + 5 * cw + 6, y + 3, 0.38f, DIM, 0, "%s", names[selParam]);
		}
	}

	float hy = y0 + (MASTER_ROW + 1) * rh + 2;
	if (statusFrames > 0)
		txt(14, hy, 0.46f, LOCKC, 0, "%s", status);
	else if (lockView)
		txt(14, hy, 0.42f, LOCKC, 0, "STEP %d LOCKS (%s) - L/R sets %s, B+tap clears",
			heldStep + 1, engine_machine_name(heldTrack), engine_param_name(selParam));
	else if (rollMode)
		txt(14, hy, 0.38f, DIM, 0, "ROLL %s: tap add/remove  drag = pitch & length  hold+ZL/ZR length", engine_machine_name(rollTrack));
	else if (selTrack < NUM_TRACKS)
		txt(14, hy, 0.42f, DIM, 0, "%s: %s", engine_machine_name(selTrack), engine_machine_hint(selTrack));
	txt(14, 218, 0.37f, DIM, 0, "A play  Y hear  X mute  L/R value  step+L/R lock  step+ZL/ZR len  START genie");
}

static void drawTopGenie(void) {
	drawScenery();
	drawVHS();
	panel();
	if (G.intro) {
		// Supermodel REDUX lamp-and-genie intro, fading in, in faded cream
		float k = G.introFrames < 20 ? G.introFrames / 20.0f : 1.0f;
		u32 lit = RGBA((u32)(0xef * k), (u32)(0xe3 * k), (u32)(0xc8 * k), 0xff);
		const int S = 3, X0 = (400 - 128 * S) / 2, Y0 = 36;
		for (int y = 0; y < 64; y++) {
			int x = 0;
			while (x < 128) {
				while (x < 128 && !genie_intro_pixel(x, y)) x++;
				int st = x;
				while (x < 128 && genie_intro_pixel(x, y)) x++;
				if (x > st) box(X0 + st * S, Y0 + y * S, (x - st) * S, S, 0.65f, lit);
			}
		}
		return;
	}
	u32 tc = TRACKC[selTrack];
	txt(12, 8, 0.66f, ORANGE, 0, "SEQUENCE GENIE");
	box(250, 6, 140, 20, 0.64f, dimmed(tc, 0.55f));
	txt(320, 8, 0.46f, CREAM, C2D_AlignCenter, "T%d %s", selTrack + 1, engine_machine_name(selTrack));

	const int visible = 8;
	const float y0 = 36, rh = 21;
	int first = (int)G.focus - visible / 2;
	if (first < 0) first = 0;
	if (first > (int)GENIE_ROWS - visible) first = GENIE_ROWS - visible;
	for (int i = 0; i < visible; i++) {
		int row = first + i;
		float y = y0 + i * rh;
		bool sel = row == (int)G.focus;
		bool action = row == 0 || row >= 21;
		if (sel) box(10, y - 1, 372, rh - 2, 0.64f, G.editing ? dimmed(ORANGE, 0.45f) : RGBA(0xef, 0xe3, 0xc8, 0x22));
		txt(18, y + 1, 0.46f, action ? ORANGE : (sel ? CREAM : DIM), 0, "%s", genie_page_label(row));
		char v[24];
		genie_page_value(&G, &g_groove, row, v, sizeof(v));
		if (v[0]) {
			if (sel) txt(374, y + 1, 0.46f, G.editing ? LOCKC : CREAM, C2D_AlignRight, "< %s >", v);
			else txt(374, y + 1, 0.46f, DIM, C2D_AlignRight, "%s", v);
		}
	}
	box(386, y0, 2, visible * rh - 4, 0.64f, CELLB);
	float th = (visible * rh - 4) * visible / (float)GENIE_ROWS;
	float ty = y0 + (visible * rh - 4 - th) * first / (float)(GENIE_ROWS - visible);
	box(385, ty, 4, th, 0.65f, DIM);

	if (statusFrames > 0 && !G.result) {
		box(6, 206, 388, 28, 0.66f, dimmed(TEAL, 0.5f));
		txt(200, 211, 0.5f, CREAM, C2D_AlignCenter, "%s", status);
	} else if (G.result) {
		bool good = G.result == GR_GENERATED || G.result == GR_UNDONE || G.result == GR_QUEUED ||
		            G.result == GR_QUEUE_CANCELLED || G.result == GR_CANCELLING;
		box(6, 206, 388, 28, 0.66f, good ? dimmed(ORANGE, 0.55f) : dimmed(WARN, 0.6f));
		txt(200, 211, 0.5f, CREAM, C2D_AlignCenter, "%s", genie_result_text(G.result));
	} else {
		const char* note = (selTrack == M_HEX || selTrack == M_CHORD) ? "" : "  (drum: rhythm only)";
		txt(14, 208, 0.37f, DIM, 0, "A enter/run  X generate  Y undo  B back  L/R +-10%s", note);
		txt(14, 220, 0.37f, DIM, 0, "Tap a track name below to switch tracks.  START: sequencer");
	}
}

// ---------------------------------------------------------------- bottom screen
#define TAB_H 18

static void drawTabs(void) {
	const char* names[NUM_TABS] = { "HEX", "GROOVE", "FX", "TAPE" };
	const float tw = TABS_W / (float)NUM_TABS;
	for (int i = 0; i < NUM_TABS; i++) {
		bool on = tab == i;
		box(i * tw + 1, 0, tw - 2, TAB_H - 1, 0.2f, on ? ORANGE : CELL);
		txt(i * tw + tw / 2, 2, 0.42f, on ? BROWN : DIM, C2D_AlignCenter, "%s", names[i]);
	}
	if (g_groove.playing) box(tw + 4, 6, 6, 6, 0.25f, g_groove.step >= 0 && (g_groove.step & 3) == 0 ? CREAM : TEAL);
	bool anyFx = false;
	for (int i = 0; i < FX_COUNT; i++) if (g_fx_on[i]) anyFx = true;
	if (anyFx) box(2 * tw + 4, 6, 6, 6, 0.25f, CREAM);
	if (seqRec) box(4, 6, 6, 6, 0.25f, RGBA(0xd8, 0x4a, 0x3c, 0xff));   // SEQ REC is on
	// REC: on every page
	u32 rc = RGBA(0xd8, 0x4a, 0x3c, 0xff);
	bool recOn = g_rec_state == REC_ON, armed = g_rec_state == REC_ARMED;
	bool blink = ((int)(frameT * 3)) & 1;
	box(TABS_W + 1, 0, 320 - TABS_W - 2, TAB_H - 1, 0.2f, recOn ? (blink ? rc : dimmed(rc, 0.6f)) : (armed ? dimmed(rc, blink ? 0.8f : 0.4f) : CELL));
	box(TABS_W + 6, 5, 7, 7, 0.25f, recOn || armed ? CREAM : rc);
	txt(TABS_W + 15, 3, 0.34f, recOn || armed ? CREAM : DIM, 0, "REC");
}

// --- HEX tab layout
#define SL_ROW_H 19
#define SL_Y0 22
#define BTN_Y 118
#define BTN_H 18
#define KB_Y 140
#define KB_H 100

static int touchSlider = -1;
static int touchKey = -1;
// button row: PRESET, SCALE, KEY, BEAT, SEQ REC, UNDO
#define HB_N 6
static const int HB_X[HB_N] = { 2, 60, 142, 190, 238, 290 };
static const int HB_W[HB_N] = { 56, 80, 46, 46, 50, 28 };
static int btnFlash[HB_N];

static void sliderRect(int i, float* x, float* y, float* w) {
	int col = i / 5, row = i % 5;
	*x = col * 160 + 56; *y = SL_Y0 + row * SL_ROW_H; *w = 98;
}

static const int blackAfter[5] = { 0, 1, 3, 4, 5 };
static const int whiteSemis[7] = { 0, 2, 4, 5, 7, 9, 11 };
static const int blackSemis[5] = { 1, 3, 6, 8, 10 };
#define WK_W (320.0f / 14.0f)

static int keyAt(int px, int py) {
	int base = 12 * (octave + 1);
	if (py < KB_Y + 60) {
		for (int o = 0; o < 2; o++)
			for (int b = 0; b < 5; b++) {
				float cx = (o * 7 + blackAfter[b] + 1) * WK_W;
				if (px >= cx - 7 && px < cx + 7) return base + o * 12 + blackSemis[b];
			}
	}
	int w = (int)(px / WK_W); if (w < 0) w = 0; if (w > 13) w = 13;
	return base + (w / 7) * 12 + whiteSemis[w % 7];
}

static void drawBottomHex(void) {
	for (int i = 0; i < P_COUNT; i++) {
		float x, y, w; sliderRect(i, &x, &y, &w);
		u32 fill = (i < 5) ? ORANGE : TEAL;
		txt(x - 50, y + 2, 0.4f, touchSlider == i ? CREAM : DIM, 0, "%s", paramNames[i]);
		box(x, y + 4, w, 11, 0.2f, CELLB);
		box(x, y + 4, w * g_param[i], 11, 0.3f, fill);
		box(x + w * g_param[i] - 1, y + 2, 2, 15, 0.4f, CREAM);
	}

	char keyLbl[16], beatLbl[16], scaleLbl[24];
	snprintf(keyLbl, sizeof(keyLbl), "KEY %s", noteNames[rootKey]);
	snprintf(beatLbl, sizeof(beatLbl), "BEAT %s", beatOn ? "ON" : "OFF");
	snprintf(scaleLbl, sizeof(scaleLbl), "< %s >", scales[scaleIdx].name);
	const char* labels[HB_N] = { "< PRESET >", scaleLbl, keyLbl, beatLbl, "SEQ REC", "UNDO" };
	u32 recRed = RGBA(0xd8, 0x4a, 0x3c, 0xff);
	bool blink = ((int)(frameT * 3)) & 1;
	for (int b = 0; b < HB_N; b++) {
		u32 c = btnFlash[b] > 0 ? ORANGE : CELLB, tc = CREAM;
		if (b == 3 && beatOn) c = btnFlash[b] > 0 ? CREAM : RGBA(0x8f, 0x5a, 0x34, 0xff);
		if (b == 4 && seqRec) c = g_groove.playing && blink ? recRed : dimmed(recRed, 0.6f);
		if (b == 5 && !recUndoOk) tc = DIM;
		box(HB_X[b], BTN_Y, HB_W[b], BTN_H, 0.2f, c);
		if (b == 4) box(HB_X[b] + 5, BTN_Y + 6, 6, 6, 0.25f, seqRec ? CREAM : recRed);
		txt(HB_X[b] + HB_W[b] / 2 + (b == 4 ? 5 : 0), BTN_Y + 4, 0.33f, tc, C2D_AlignCenter, "%s", labels[b]);
		if (btnFlash[b] > 0) btnFlash[b]--;
	}

	int base = 12 * (octave + 1);
	for (int w = 0; w < 14; w++) {
		int note = base + (w / 7) * 12 + whiteSemis[w % 7];
		u32 c = held[note] > 0 ? ORANGE : CREAM;
		box(w * WK_W + 1, KB_Y, WK_W - 2, KB_H, 0.3f, c);
		if (whiteSemis[w % 7] == (rootKey % 12) && held[note] == 0)
			box(w * WK_W + 4, KB_Y + KB_H - 22, WK_W - 8, 3, 0.35f, TEAL);
	}
	for (int o = 0; o < 2; o++)
		for (int b = 0; b < 5; b++) {
			int note = base + o * 12 + blackSemis[b];
			float cx = (o * 7 + blackAfter[b] + 1) * WK_W;
			u32 c = held[note] > 0 ? RGBA(0xb8, 0x6c, 0x3a, 0xff) : RGBA(0x3a, 0x2e, 0x28, 0xff);
			box(cx - 7, KB_Y, 14, 60, 0.4f, c);
			if (blackSemis[b] == rootKey && held[note] == 0) box(cx - 4, KB_Y + 52, 8, 3, 0.45f, TEAL);
		}
	for (int w = 0; w < 14; w += 7)
		txt(w * WK_W + WK_W / 2, KB_Y + KB_H - 16, 0.36f, DIM, C2D_AlignCenter, "C%d", octave + w / 7);
}


// ---------------------------------------------------------------- input: HEX tab
static void releaseAllHex(void) {
	for (int b = 0; b < 8; b++) releaseButton(b);
	if (touchKey >= 0) { noteOff(TOUCH_ID); touchKey = -1; }
	touchSlider = -1;
	if (sustain) { sustain = false; synth_sustain(false); }
}

static void hexTouch(u32 kDown, u32 kHeld, u32 kUp) {
	if (kUp & KEY_TOUCH) {
		touchSlider = -1;
		if (touchKey >= 0) { noteOff(TOUCH_ID); touchKey = -1; }
		return;
	}
	if (!(kHeld & KEY_TOUCH)) return;
	touchPosition tp; hidTouchRead(&tp);
	int px = tp.px, py = tp.py;
	if (py < TAB_H) return;

	if (kDown & KEY_TOUCH) {
		if (py < BTN_Y - 2) {
			for (int i = 0; i < P_COUNT; i++) {
				float x, y, w; sliderRect(i, &x, &y, &w);
				if (py >= y && py < y + SL_ROW_H && px >= x - 54 && px < x + w + 6) { touchSlider = i; break; }
			}
		} else if (py < KB_Y - 1) {
			int b = HB_N - 1;
			for (int i = 0; i < HB_N - 1; i++) if (px < HB_X[i + 1] - 1) { b = i; break; }
			bool left = px < HB_X[b] + HB_W[b] / 2;
			if (b != 4) btnFlash[b] = 6;
			if (b == 4) seqrec_toggle();
			else if (b == 5) seqrec_undo();
			else if (b == 0) {
				presetIdx = left ? (presetIdx + NPRESETS - 1) % NPRESETS : (presetIdx + 1) % NPRESETS;
				loadPreset(presetIdx);
			} else if (b == 1) scaleIdx = left ? (scaleIdx + NSCALES - 1) % NSCALES : (scaleIdx + 1) % NSCALES;
			else if (b == 2) rootKey = left ? (rootKey + 11) % 12 : (rootKey + 1) % 12;
			else { beatOn = !beatOn; g_beat_on = beatOn; }
		}
	}

	if (touchSlider >= 0) {
		float x, y, w; sliderRect(touchSlider, &x, &y, &w);
		float v = (px - x) / w; if (v < 0) v = 0; if (v > 1) v = 1;
		g_param[touchSlider] = v;
	} else if (py >= KB_Y) {
		int k = keyAt(px, py);
		if (k != touchKey) { noteOn(TOUCH_ID, k); touchKey = k; }
	} else if (touchKey >= 0) {
		noteOff(TOUCH_ID); touchKey = -1;
	}
}

static void hexInput(u32 kDown, u32 kHeld, u32 kUp) {
	if (kDown & KEY_L) octave = octave > 1 ? octave - 1 : 1;
	if (kDown & KEY_R) octave = octave < 6 ? octave + 1 : 6;
	if (kDown & KEY_ZR) chordMode = !chordMode;
	if (kDown & KEY_ZL) { sustain = true; synth_sustain(true); }
	if (kUp & KEY_ZL)   { sustain = false; synth_sustain(false); }
	if ((kDown & KEY_SELECT) && !(kHeld & KEY_START)) { beatOn = !beatOn; g_beat_on = beatOn; }

	for (int b = 0; b < 8; b++) {
		if (kUp & playKeys[b]) releaseButton(b);
		if (kDown & playKeys[b]) pressButton(b);
	}
	hexTouch(kDown, kHeld, kUp);
}

// ---------------------------------------------------------------- input: GROOVE tab
static bool in_box(touchPosition tp, int x, int y, int w, int h) {
	return tp.px >= x && tp.px < x + w && tp.py >= y && tp.py < y + h;
}

static void toggle_play(void) { engine_set_playing(&g_groove, !g_groove.playing); }

static void enter_genie(void) {
	genieMode = true;
	if (selTrack >= NUM_TRACKS) selTrack = M_HEX;
	genie_page_open(&G);
}

// --- GROOVE tab layout
#define HDR_Y 20
#define GX 40
#define GY 48
#define CW 17
#define RH 28
#define PLAY_X 4
#define PLAY_W 56
#define GENIE_BTN_X 244
#define GENIE_BTN_W 72
#define PB_Y 218          // page bar
#define PB_H 20
#define ROLL_ROWS 24
#define ROLL_RH 7
#define MID_X 150         // header middle button: kit (steps) / track (roll)
#define MID_W 88

static int viewPage = 0;
static bool followPlay = true;
static int rollTop = 74;          // highest note shown in the piano roll
static int rollPreview = -1;      // gutter audition note
static int rollGrabRow = -1;      // row under the stylus while dragging a note
static int rollGrabCol = -1;      // absolute step under the stylus while dragging
static bool rollRemoveOnUp = false;
#define ROLL_PREVIEW_ID 201

static int pageCount(void) { return clampi(g_groove.pat.pages, 1, NUM_PAGES); }

static void grow_pages(void) {
	Pattern* P = &g_groove.pat;
	if (P->pages >= NUM_PAGES) return;
	int src = (P->pages - 1) * PAGE_STEPS, dst = P->pages * PAGE_STEPS;
	for (int t = 0; t < NUM_TRACKS; t++) {
		TrackSteps* tr = &P->tr[t];
		memcpy(&tr->steps[dst], &tr->steps[src], PAGE_STEPS);
		memcpy(&tr->vel[dst], &tr->vel[src], PAGE_STEPS);
		memcpy(&tr->len[dst], &tr->len[src], PAGE_STEPS);
		memcpy(&tr->nv[dst], &tr->nv[src], PAGE_STEPS);
		memcpy(&tr->iv[dst], &tr->iv[src], sizeof(tr->iv[0]) * PAGE_STEPS);
		memcpy(&tr->locks[dst], &tr->locks[src], sizeof(tr->locks[0]) * PAGE_STEPS);
	}
	P->pages++;
}
static void shrink_pages(void) {
	Pattern* P = &g_groove.pat;
	if (P->pages > 1) P->pages--;
	if (viewPage >= P->pages) viewPage = P->pages - 1;
}

static bool inScale(int note) {
	const Scale* s = &scales[scaleIdx];
	int pc = (note - rootKey + 120) % 12;
	for (int i = 0; i < s->n; i++) if (s->iv[i] == pc) return true;
	return false;
}

static void clear_step(TrackSteps* tr, int s) {
	tr->steps[s] = 0;
	for (int k = 0; k < NUM_PARAMS; k++) tr->locks[s][k] = LOCK_NONE;
	tr->vel[s] = 100;
	tr->len[s] = 0;
	tr->nv[s] = 0;
}

// ---------------------------------------------------------------- SEQ REC: live play -> GROOVE
// What you play on the HEX tab while the groove runs lands on the nearest step. A single note
// goes to the HEX track; notes struck together (held buttons, or CHORDS mode) go to the CHORD
// track as a played chord, the exact voicing. How long you hold it = the note's LEN. It overdubs:
// only the steps you play on change. UNDO puts HEX and CHORD back as they were when SEQ REC went on.
#define TAKES 8
#define TAKE_N 16
#define JOIN_MS 80          // notes struck this close together are one chord
#define OUT_LATENCY_MS 24   // what you hear trails the engine by about three audio buffers
typedef struct { bool open; int step; u64 t0; int n, held; int note[TAKE_N], id[TAKE_N]; } Take;
static Take takes[TAKES];
static TrackSteps recUndo[2];   // HEX, CHORD
static void noteCover(int t, int base, bool* cover);

static double step_sec(void) { return 60.0 / (g_groove.pat.tempo * 4.0); }

// the step you are hearing now, rounded to the nearest one (-1 = groove stopped)
static int heard_step(void) {
	int32_t ph = g_groove.phase;
	if (ph < 0) return -1;
	int len = engine_length(&g_groove.pat);
	double pos = ph / 1024.0 - (OUT_LATENCY_MS / 1000.0) / step_sec();
	int s = (int)floor(pos + 0.5);
	return ((s % len) + len) % len;
}

static void take_commit(Take* tk) {
	tk->open = false;
	Pattern* P = &g_groove.pat;
	int len = engine_length(P), s = tk->step;
	if (tk->n <= 0 || s >= len) return;
	// sorted, distinct notes
	int nn[TAKE_N], c = 0;
	for (int i = 0; i < tk->n; i++) {
		int v = tk->note[i], j = c;
		bool dup = false;
		for (int k = 0; k < c; k++) if (nn[k] == v) dup = true;
		if (dup) continue;
		while (j > 0 && nn[j - 1] > v) { nn[j] = nn[j - 1]; j--; }
		nn[j] = v; c++;
	}
	double heldSec = (double)(svcGetSystemTick() - tk->t0) / SYSCLOCK_ARM11;
	int steps = clampi((int)floor(heldSec / step_sec() + 0.5), 1, len);
	int t = c == 1 ? M_HEX : M_CHORD;
	TrackSteps* tr = &P->tr[t];
	clear_step(tr, s);
	tr->len[s] = (u8)steps;
	tr->locks[s][P_PITCH] = (s16)clampi(nn[0], 12, 120);
	if (t == M_CHORD) {
		// more notes than a step holds: keep the lowest, and the top ones (the melody)
		int keep = c > CHORD_MAX ? CHORD_MAX : c;
		tr->nv[s] = (u8)keep;
		tr->iv[s][0] = 0;
		for (int k = 1; k < keep; k++) tr->iv[s][k] = (s8)clampi(nn[c - keep + k] - nn[0], -24, 48);
	}
	tr->steps[s] = 1;
	// a quick tap rounded up to the next step: you already heard it, so don't play it again now
	if (g_groove.playing && g_groove.step == (s + len - 1) % len) g_groove.skipOnce[t] = (s16)s;
	recLastStep = s; recLastTrack = t; recFlash = 30;
}

static void seqrec_on(int id, int note) {
	if (!seqRec) return;
	int s = heard_step();
	if (s < 0) return;
	u64 now = svcGetSystemTick(), join = (u64)JOIN_MS * (SYSCLOCK_ARM11 / 1000);
	Take* tk = NULL;
	for (int i = 0; i < TAKES && !tk; i++)
		if (takes[i].open && takes[i].n < TAKE_N && now - takes[i].t0 < join) tk = &takes[i];
	if (!tk) {
		for (int i = 0; i < TAKES && !tk; i++) if (!takes[i].open) tk = &takes[i];
		if (!tk) return;
		memset(tk, 0, sizeof(*tk));
		tk->open = true; tk->step = s; tk->t0 = now;
	}
	tk->note[tk->n] = note; tk->id[tk->n] = id; tk->n++; tk->held++;
}

static void seqrec_off(int id) {
	for (int i = 0; i < TAKES; i++) {
		Take* tk = &takes[i];
		if (!tk->open) continue;
		for (int k = 0; k < tk->n; k++)
			if (tk->id[k] == id) {
				tk->id[k] = -1;
				if (--tk->held <= 0) take_commit(tk);
				return;
			}
	}
}

static void seqrec_toggle(void) {
	seqRec = !seqRec;
	if (seqRec) {
		recUndo[0] = g_groove.pat.tr[M_HEX];
		recUndo[1] = g_groove.pat.tr[M_CHORD];
		recUndoOk = true;
		if (!g_groove.playing) engine_set_playing(&g_groove, true);
		set_status("SEQ REC: play along");
	}
}

static void seqrec_undo(void) {
	if (!recUndoOk) return;
	for (int i = 0; i < TAKES; i++) takes[i].open = false;
	g_groove.pat.tr[M_HEX] = recUndo[0];
	g_groove.pat.tr[M_CHORD] = recUndo[1];
	recLastStep = -1;
	set_status("SEQ REC UNDONE");
}

// HEX tab top screen: the HEX and CHORD lanes of the page you're playing over
static void drawSeqRecStrip(void) {
	if (recFlash > 0) recFlash--;
	const Pattern* P = &g_groove.pat;
	int hs = heard_step(), len = engine_length(P);
	int page = hs >= 0 ? hs / PAGE_STEPS : (recLastStep >= 0 ? recLastStep / PAGE_STEPS : 0);
	int base = page * PAGE_STEPS;
	const float X0 = 78, W = 19, Y0 = 131, LH = 14;
	box(6, 112, 388, 50, 0.63f, RGBA(0x2b, 0x22, 0x1d, 0xd8));
	u32 red = RGBA(0xd8, 0x4a, 0x3c, 0xff);
	bool blink = ((int)(frameT * 3)) & 1;
	if (seqRec) {
		box(12, 117, 7, 7, 0.65f, g_groove.playing && blink ? red : dimmed(red, 0.6f));
		txt(22, 114, 0.38f, CREAM, 0, "SEQ REC");
	} else txt(12, 114, 0.38f, DIM, 0, "SEQ REC");
	txt(386, 114, 0.36f, DIM, C2D_AlignRight, "PAGE %d/%d", page + 1, len / PAGE_STEPS);
	static const int lanes[2] = { M_HEX, M_CHORD };
	for (int l = 0; l < 2; l++) {
		int t = lanes[l];
		float y = Y0 + l * LH;
		txt(X0 - 4, y - 1, 0.32f, DIM, C2D_AlignRight, "%s", engine_machine_name(t));
		bool cover[PAGE_STEPS];
		noteCover(t, base, cover);
		for (int c = 0; c < PAGE_STEPS; c++) {
			int s = base + c;
			bool on = P->tr[t].steps[s];
			u32 col = on ? TRACKC[t] : ((c / 4) % 2 ? CELLB : CELL);
			if (on && t == M_CHORD && P->tr[t].nv[s]) col = LOCKC;   // a played chord
			if (s == hs) col = on ? CREAM : dimmed(CREAM, 0.4f);
			if (recFlash > 0 && s == recLastStep && t == recLastTrack && blink) col = red;
			box(X0 + c * W + 1, y, W - 2, LH - 3, 0.65f, col);
			if (!on && cover[c]) box(X0 + c * W, y + LH / 2 - 3, W, 3, 0.66f, dimmed(TRACKC[t], 0.7f));
		}
	}
}

static void drawPageBar(void) {
	int pages = pageCount();
	int playPage = (g_groove.playing && g_groove.step >= 0) ? g_groove.step / PAGE_STEPS : -1;
	for (int p = 0; p < NUM_PAGES; p++) {
		int x = 2 + p * 34;
		bool used = p < pages, cur = p == viewPage;
		u32 c = cur ? ORANGE : (used ? CELLB : CELL);
		box(x, PB_Y, 32, PB_H, 0.2f, c);
		txt(x + 16, PB_Y + 3, 0.4f, cur ? BROWN : (used ? CREAM : DIM), C2D_AlignCenter, used ? "%d" : "+", p + 1);
		if (p == playPage) box(x + 3, PB_Y + 3, 4, 4, 0.25f, cur ? BROWN : TEAL);
	}
	box(140, PB_Y, 56, PB_H, 0.2f, CELLB);
	txt(168, PB_Y + 3, 0.38f, CREAM, C2D_AlignCenter, "< %d >", pages * PAGE_STEPS);
	box(198, PB_Y, 54, PB_H, 0.2f, followPlay ? dimmed(TEAL, 0.8f) : CELLB);
	txt(225, PB_Y + 3, 0.38f, CREAM, C2D_AlignCenter, "FOLLOW");
	box(254, PB_Y, 64, PB_H, 0.2f, rollMode ? ORANGE : CELLB);
	txt(286, PB_Y + 3, 0.38f, rollMode ? BROWN : CREAM, C2D_AlignCenter, rollMode ? "STEPS" : "ROLL");
}

// cover[c] = true where a HEX/CHORD note (started on this or an earlier page) is still sounding
static void noteCover(int t, int base, bool* cover) {
	const Pattern* P = &g_groove.pat;
	memset(cover, 0, PAGE_STEPS);
	int len = engine_length(P);
	for (int s = 0; s < len && s < base + PAGE_STEPS; s++) {
		if (!P->tr[t].steps[s]) continue;
		int e = s + engine_note_len(P, t, s);
		for (int k = (s + 1 > base ? s + 1 : base); k < e && k < base + PAGE_STEPS; k++) cover[k - base] = true;
	}
}

static void drawStepGrid(void) {
	int base = viewPage * PAGE_STEPS;
	for (int t = 0; t < NUM_TRACKS; t++) {
		int y = GY + t * RH;
		bool sel = (t == selTrack);
		u32 tc = g_groove.pat.mute[t] ? dimmed(TRACKC[t], 0.35f) : TRACKC[t];
		u32 labelBg = sel ? tc : dimmed(tc, g_groove.flash[t] > 0 ? 0.8f : 0.45f);
		box(0, y + 1, GX - 3, RH - 2, 0.3f, labelBg);
		txt((GX - 3) / 2.0f, y + 2, 0.34f, sel ? BROWN : CREAM, C2D_AlignCenter, "%s", engine_machine_name(t));
		if (g_groove.pat.mute[t]) txt((GX - 3) / 2.0f, y + 13, 0.34f, WARN, C2D_AlignCenter, "MUTE");
		else txt((GX - 3) / 2.0f, y + 13, 0.34f, sel ? BROWN : DIM, C2D_AlignCenter, "T%d", t + 1);

		bool cover[PAGE_STEPS];
		if (isMelodic(t)) noteCover(t, base, cover); else memset(cover, 0, sizeof(cover));
		for (int c = 0; c < PAGE_STEPS; c++) {
			int s = base + c, x = GX + c * CW;
			bool on = g_groove.pat.tr[t].steps[s];
			u32 col = on ? tc : ((c / 4) % 2 ? CELLB : CELL);
			if (on && g_groove.pat.tr[t].vel[s] < 100) col = dimmed(tc, 0.45f + 0.55f * g_groove.pat.tr[t].vel[s] / 100.0f);
			if (g_groove.playing && s == g_groove.step) col = on ? CREAM : dimmed(CREAM, 0.35f);
			box(x + 1, y + 2, CW - 2, RH - 4, 0.3f, col);
			if (!on && cover[c]) box(x, y + RH / 2 - 2, CW, 4, 0.33f, dimmed(tc, 0.7f));   // note tail
			bool locked = false;
			for (int k = 0; k < NUM_PARAMS; k++) if (g_groove.pat.tr[t].locks[s][k] != LOCK_NONE) locked = true;
			if (locked) box(x + CW - 6, y + 3, 4, 4, 0.35f, LOCKC);
			if (s == heldStep && t == heldTrack) outline(x, y + 1, CW, RH - 2, 0.4f, CREAM);
		}
		if (sel) outline(GX, y + 1, PAGE_STEPS * CW, RH - 2, 0.38f, dimmed(CREAM, 0.6f));
	}
}

static void drawRoll(void) {
	static const bool blackKey[12] = { 0,1,0,1,0,0,1,0,1,0,1,0 };
	const Pattern* P = &g_groove.pat;
	int t = rollTrack, base = viewPage * PAGE_STEPS, plen = engine_length(P);
	u32 tc = TRACKC[t];

	for (int r = 0; r < ROLL_ROWS; r++) {
		int note = rollTop - r, y = GY + r * ROLL_RH;
		bool blk = blackKey[note % 12];
		u32 key = blk ? RGBA(0x3a, 0x2e, 0x28, 0xff) : RGBA(0xcf, 0xc3, 0xa8, 0xff);
		if (note == rollPreview) key = ORANGE;
		box(0, y, GX - 3, ROLL_RH - 1, 0.3f, key);
		u32 row = blk ? CELL : CELLB;
		if (inScale(note)) row = blk ? RGBA(0x45, 0x4a, 0x44, 0xff) : RGBA(0x55, 0x58, 0x4c, 0xff);
		box(GX, y, PAGE_STEPS * CW, ROLL_RH - 1, 0.3f, row);
	}
	for (int c = 0; c <= PAGE_STEPS; c += 4) box(GX + c * CW - 1, GY, 1, ROLL_ROWS * ROLL_RH, 0.32f, RGBA(0, 0, 0, 0x60));
	if (g_groove.playing && g_groove.step >= base && g_groove.step < base + PAGE_STEPS)
		box(GX + (g_groove.step - base) * CW, GY, CW, ROLL_ROWS * ROLL_RH, 0.33f, RGBA(0xef, 0xe3, 0xc8, 0x30));

	// every note that overlaps this page, including ones started on earlier pages
	for (int s = 0; s < plen && s < base + PAGE_STEPS; s++) {
		if (!P->tr[t].steps[s]) continue;
		int e = s + engine_note_len(P, t, s);
		if (e <= base) continue;
		int c0 = (s > base ? s : base) - base, c1 = (e < base + PAGE_STEPS ? e : base + PAGE_STEPS) - base;
		float x = GX + c0 * CW, w = (c1 - c0) * CW;
		bool starts = s >= base;
		int pitch = engine_param_get(P, t, s, P_PITCH);
		u32 body = P->mute[t] ? dimmed(tc, 0.4f) : tc;
		if (t == M_CHORD) {
			int notes[CHORD_MAX], n = engine_step_chord(&g_groove, s, notes);
			for (int k = 0; k < n; k++) {
				int r = rollTop - notes[k];
				if (r < 0 || r >= ROLL_ROWS || notes[k] == pitch) continue;
				box(x + 1, GY + r * ROLL_RH, w - 2, ROLL_ROWS > 0 ? ROLL_RH - 1 : 0, 0.34f, dimmed(tc, 0.5f));
			}
		}
		int r = rollTop - pitch;
		if (r < 0) { box(x + 4, GY, w - 8, 3, 0.36f, body); continue; }
		if (r >= ROLL_ROWS) { box(x + 4, GY + ROLL_ROWS * ROLL_RH - 3, w - 8, 3, 0.36f, body); continue; }
		int y = GY + r * ROLL_RH;
		bool hot = g_groove.playing && g_groove.step >= s && g_groove.step < e;
		box(x + 1, y, w - 2, ROLL_RH - 1, 0.36f, hot ? CREAM : body);
		if (starts) box(x + 1, y, 2, ROLL_RH - 1, 0.37f, dimmed(body, 0.55f));
		if (e <= base + PAGE_STEPS) box(x + w - 3, y + 1, 2, ROLL_RH - 3, 0.37f, dimmed(body, 0.7f));  // end handle
		if (s == heldStep && t == heldTrack) outline(x, y - 1, w, ROLL_RH + 1, 0.4f, CREAM);
	}
	for (int r = 0; r < ROLL_ROWS; r++) {
		int note = rollTop - r;
		if (note % 12 == 0) txt(2, GY + r * ROLL_RH - 3, 0.3f, BROWN, 0, "C%d", note / 12 - 1);
	}
}

static void drawBottomGroove(void) {
	if (followPlay && g_groove.playing && g_groove.step >= 0) viewPage = g_groove.step / PAGE_STEPS;
	if (viewPage >= pageCount()) viewPage = pageCount() - 1;

	box(0, HDR_Y, 320, GY - HDR_Y - 3, 0.2f, CELL);
	box(PLAY_X, HDR_Y + 2, PLAY_W, 21, 0.25f, g_groove.playing ? TEAL : CELLB);
	txt(PLAY_X + PLAY_W / 2, HDR_Y + 5, 0.46f, CREAM, C2D_AlignCenter, g_groove.playing ? "STOP" : "PLAY");
	txt(68, HDR_Y + 1, 0.42f, CREAM, 0, "%d BPM", g_groove.pat.tempo);
	txt(68, HDR_Y + 13, 0.36f, DIM, 0, "SWING %d%%", g_groove.pat.swing);
	if (rollMode && !genieMode) {
		box(MID_X, HDR_Y + 2, MID_W, 21, 0.25f, dimmed(TRACKC[rollTrack], 0.7f));
		txt(MID_X + MID_W / 2, HDR_Y + 5, 0.42f, CREAM, C2D_AlignCenter, "< %s >", engine_machine_name(rollTrack));
	} else {
		box(MID_X, HDR_Y + 2, MID_W, 21, 0.25f, CELLB);
		txt(MID_X + MID_W / 2, HDR_Y + 1, 0.3f, DIM, C2D_AlignCenter, "DRUM KIT");
		txt(MID_X + MID_W / 2, HDR_Y + 10, 0.38f, CREAM, C2D_AlignCenter, "< %s >", engine_kit_name(g_groove.pat.kit));
	}
	box(GENIE_BTN_X, HDR_Y + 2, GENIE_BTN_W, 21, 0.25f, genieMode ? ORANGE : CELLB);
	txt(GENIE_BTN_X + GENIE_BTN_W / 2, HDR_Y + 5, 0.46f, genieMode ? BROWN : CREAM, C2D_AlignCenter, genieMode ? "SEQ" : "GENIE");

	if (rollMode && !genieMode) drawRoll(); else drawStepGrid();
	drawPageBar();
}

static void rollPlace(int s, int note) {
	TrackSteps* tr = &g_groove.pat.tr[rollTrack];
	tr->steps[s] = 1;
	tr->locks[s][P_PITCH] = (s16)clampi(note, 12, 120);
	if (!tr->len[s]) tr->len[s] = g_groove.pat.defLen[rollTrack];
	if (!g_groove.playing) engine_audition(&g_groove, rollTrack, s);
}

// the latest note on the roll track at this pitch that covers step s (-1 if none)
static int rollNoteAt(int s, int note) {
	const Pattern* P = &g_groove.pat;
	for (int k = s; k >= 0; k--) {
		if (!P->tr[rollTrack].steps[k]) continue;
		if (k + engine_note_len(P, rollTrack, k) <= s) continue;
		if (engine_param_get(P, rollTrack, k, P_PITCH) == note) return k;
	}
	return -1;
}

static void grooveTouch(u32 kDown, u32 kHeld, u32 kUp) {
	touchPosition tp;
	hidTouchRead(&tp);
	bool roll = rollMode && !genieMode;

	if (kDown & KEY_TOUCH) {
		if (tp.py < TAB_H) return;
		if (tp.py < GY - 3) {
			if (in_box(tp, PLAY_X, HDR_Y, PLAY_W, 26)) toggle_play();
			else if (in_box(tp, GENIE_BTN_X, HDR_Y, GENIE_BTN_W, 26)) {
				if (genieMode) genieMode = false; else enter_genie();
			} else if (in_box(tp, MID_X, HDR_Y, MID_W, 26)) {
				if (roll) { rollTrack = rollTrack == M_HEX ? M_CHORD : M_HEX; selTrack = rollTrack; }
				else {
					bool left = tp.px < MID_X + MID_W / 2;
					engine_apply_kit(&g_groove.pat, (g_groove.pat.kit + (left ? NUM_KITS - 1 : 1)) % NUM_KITS);
					if (!g_groove.playing) engine_audition(&g_groove, M_KICK, -1);
					set_status(engine_kit_name(g_groove.pat.kit));
				}
			}
			return;
		}
		if (tp.py >= PB_Y) {
			if (tp.px < 138) {
				int p = clampi((tp.px - 2) / 34, 0, NUM_PAGES - 1);
				while (g_groove.pat.pages <= p) grow_pages();  // tap a "+" page to extend (copies the last page)
				viewPage = p;
				followPlay = false;
			} else if (tp.px < 196) {
				if (tp.px < 168) shrink_pages(); else grow_pages();
			} else if (tp.px < 252) followPlay = !followPlay;
			else {
				rollMode = !rollMode;
				if (rollMode) {
					if (isMelodic(selTrack)) rollTrack = selTrack;
					selTrack = rollTrack;
					rollTop = clampi(g_groove.pat.params[rollTrack][P_PITCH] + 12, 35, 120);
				}
			}
			return;
		}
		if (tp.py >= PB_Y - 2) return;

		if (roll) {
			int r = (tp.py - GY) / ROLL_RH;
			if (r < 0 || r >= ROLL_ROWS) return;
			int note = rollTop - r;
			if (tp.px < GX - 2) {   // gutter: audition the pitch
				rollPreview = note;
				synth_note_on(ROLL_PREVIEW_ID, note);
				return;
			}
			int c = (tp.px - GX) / CW;
			if (c < 0 || c >= PAGE_STEPS) return;
			int s = viewPage * PAGE_STEPS + c;
			int start = rollNoteAt(s, note);
			rollGrabRow = r; rollGrabCol = s; heldEdited = false;
			if (start == s) {
				rollRemoveOnUp = true;          // tap a note's start to remove it (unless you drag)
			} else if (start >= 0) {
				rollRemoveOnUp = false;         // grabbed the body: drag sideways to resize
			} else {
				rollRemoveOnUp = false;
				start = s;
				rollPlace(s, note);
				heldEdited = true;
			}
			heldStep = start; heldTrack = rollTrack;
			return;
		}

		int row = (tp.py - GY) / RH;
		if (row < 0 || row >= NUM_TRACKS) return;
		if (tp.px < GX - 2) { selTrack = row; return; }
		if (genieMode) return;
		int col = (tp.px - GX) / CW;
		if (col < 0 || col >= PAGE_STEPS) return;
		int s = viewPage * PAGE_STEPS + col;
		selTrack = row;
		heldStep = s; heldTrack = row; heldEdited = false;
		if (kHeld & KEY_B) {
			for (int k = 0; k < NUM_PARAMS; k++) g_groove.pat.tr[row].locks[s][k] = LOCK_NONE;
			g_groove.pat.tr[row].len[s] = 0;
			heldEdited = true;
			set_status("LOCKS CLEARED");
		}
	}

	// dragging a held roll note: vertical = pitch, horizontal = length (up to the whole pattern)
	if (roll && (kHeld & KEY_TOUCH) && !(kDown & KEY_TOUCH) && heldStep >= 0 && rollGrabRow >= 0) {
		int r = clampi((tp.py - GY) / ROLL_RH, 0, ROLL_ROWS - 1);
		int s = viewPage * PAGE_STEPS + clampi((tp.px - GX) / CW, 0, PAGE_STEPS - 1);
		TrackSteps* tr = &g_groove.pat.tr[rollTrack];
		if (r != rollGrabRow) {
			rollGrabRow = r;
			rollRemoveOnUp = false;
			heldEdited = true;
			tr->locks[heldStep][P_PITCH] = (s16)clampi(rollTop - r, 12, 120);
			if (!g_groove.playing) engine_audition(&g_groove, rollTrack, heldStep);
		}
		if (s != rollGrabCol) {
			rollGrabCol = s;
			rollRemoveOnUp = false;
			heldEdited = true;
			tr->len[heldStep] = (u8)clampi(s - heldStep + 1, 1, engine_length(&g_groove.pat) - heldStep);
		}
	}

	if (kUp & KEY_TOUCH) {
		if (rollPreview >= 0) { synth_note_off(ROLL_PREVIEW_ID); rollPreview = -1; }
		if (heldStep >= 0) {
			TrackSteps* tr = &g_groove.pat.tr[heldTrack];
			if (rollGrabRow >= 0) {
				if (rollRemoveOnUp && !heldEdited) clear_step(tr, heldStep);
			} else if (!heldEdited) {
				if (tr->steps[heldStep]) clear_step(tr, heldStep);
				else {
					tr->steps[heldStep] = 1;
					if (isMelodic(heldTrack) && !tr->len[heldStep]) tr->len[heldStep] = g_groove.pat.defLen[heldTrack];
				}
			}
			heldStep = heldTrack = -1;
		}
		rollGrabRow = rollGrabCol = -1;
		rollRemoveOnUp = false;
	}
}

static void edit_value(int d) {
	Pattern* P = &g_groove.pat;
	if (selTrack == MASTER_ROW) {
		if (selParam == 0) P->tempo = (u16)clampi(P->tempo + d, 40, 240);
		else if (selParam == 1) P->swing = (u8)clampi(P->swing + d, 50, 75);
		else if (selParam == 2) P->master = (u8)clampi(P->master + d, 0, 127);
		else if (selParam == 3) {
			engine_apply_kit(P, (P->kit + (d > 0 ? 1 : NUM_KITS - 1)) % NUM_KITS);
			if (!g_groove.playing) engine_audition(&g_groove, M_KICK, -1);
		}
		return;
	}
	int t = selTrack, p = selParam;
	if (p == P_LEN) {
		if (!isMelodic(t)) return;
		int maxLen = engine_length(P);
		if (heldStep >= 0 && heldTrack == t) {
			P->tr[t].len[heldStep] = (u8)clampi(engine_note_len(P, t, heldStep) + d, 1, maxLen);
			P->tr[t].steps[heldStep] = 1;
			heldEdited = true;
		} else P->defLen[t] = (u8)clampi(P->defLen[t] + d, 1, NUM_STEPS);
		return;
	}
	int lo = engine_param_is_note(t, p) ? 24 : 0, hi = engine_param_is_note(t, p) ? 96 : 127;
	if (heldStep >= 0 && heldTrack == t) {
		TrackSteps* tr = &P->tr[t];
		int cur = engine_param_get(P, t, heldStep, p);
		tr->locks[heldStep][p] = (s16)clampi(cur + d, lo, hi);
		if (t == M_CHORD && p == P_SHAPE) tr->nv[heldStep] = 0;   // a SHAPE lock replaces a played chord
		tr->steps[heldStep] = 1;
		heldEdited = true;
		if (!g_groove.playing) engine_audition(&g_groove, t, heldStep);
		return;
	}
	P->params[t][p] = (u8)clampi(P->params[t][p] + d, lo, hi);
	if (!g_groove.playing) engine_audition(&g_groove, t, -1);
}

static void seqInput(u32 kDown, u32 kRep, u32 kHeld) {
	Pattern* P = &g_groove.pat;
	if ((kDown & KEY_START) && !(kHeld & KEY_SELECT)) { enter_genie(); return; }
	if ((kDown & KEY_SELECT) && !(kHeld & KEY_START)) save_pattern();
	if (kDown & KEY_A) toggle_play();
	if ((kDown & KEY_Y) && selTrack < NUM_TRACKS) engine_audition(&g_groove, selTrack, heldStep >= 0 ? heldStep : -1);
	if ((kDown & KEY_X) && selTrack < NUM_TRACKS) P->mute[selTrack] ^= 1;
	if (rollMode) {   // piano roll: up/down scroll the pitch window
		selTrack = rollTrack;
		if (kRep & KEY_DUP)   rollTop = clampi(rollTop + 1, 35, 120);
		if (kRep & KEY_DDOWN) rollTop = clampi(rollTop - 1, 35, 120);
	} else {
		if (kRep & KEY_DUP)   selTrack = (selTrack + NUM_TRACKS) % (NUM_TRACKS + 1);
		if (kRep & KEY_DDOWN) selTrack = (selTrack + 1) % (NUM_TRACKS + 1);
	}
	int nParams = selTrack == MASTER_ROW ? 4 : (isMelodic(selTrack) ? NUM_PARAMS + 1 : NUM_PARAMS);
	if (selParam >= nParams) selParam = nParams - 1;
	if (kRep & KEY_DLEFT)  selParam = (selParam + nParams - 1) % nParams;
	if (kRep & KEY_DRIGHT) selParam = (selParam + 1) % nParams;
	if (kRep & KEY_L) edit_value(-1);
	if (kRep & KEY_R) edit_value(+1);
	if (heldStep >= 0 && isMelodic(heldTrack)) {   // hold a HEX/CHORD note + ZL/ZR = length
		int d = (kRep & KEY_ZR) ? 1 : (kRep & KEY_ZL) ? -1 : 0;
		if (d) {
			TrackSteps* tr = &P->tr[heldTrack];
			tr->len[heldStep] = (u8)clampi(engine_note_len(P, heldTrack, heldStep) + d, 1, engine_length(P));
			tr->steps[heldStep] = 1;
			heldEdited = true;
		}
	} else {
		if (kRep & KEY_ZL) P->tempo = (u16)clampi(P->tempo - 1, 40, 240);
		if (kRep & KEY_ZR) P->tempo = (u16)clampi(P->tempo + 1, 40, 240);
	}
}

static void genieInput(u32 kDown, u32 kRep, u32 kHeld) {
	if ((kDown & KEY_START) && !(kHeld & KEY_SELECT)) { genieMode = false; return; }
	if ((kDown & KEY_SELECT) && !(kHeld & KEY_START)) save_pattern();
	if (G.intro) {
		if (kDown & (KEY_A | KEY_B | KEY_X | KEY_Y | KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT)) G.intro = false;
		return;
	}
	if (kDown & KEY_B) { if (!genie_page_back(&G)) genieMode = false; return; }
	if (kDown & KEY_A) genie_page_click(&G, &g_groove, selTrack, (u32)svcGetSystemTick());
	if (kDown & KEY_X) { G.result = genie_generate(&G.g, &g_groove, selTrack, (u32)svcGetSystemTick()); G.resultFrames = 0; }
	if (kDown & KEY_Y) { G.result = genie_undo(&G.g, &g_groove, selTrack); G.resultFrames = 0; }
	if (G.editing) {
		if (kRep & (KEY_DUP | KEY_DRIGHT)) genie_page_turn(&G, +1);
		if (kRep & (KEY_DDOWN | KEY_DLEFT)) genie_page_turn(&G, -1);
		if (kRep & KEY_R) genie_page_turn(&G, +10);
		if (kRep & KEY_L) genie_page_turn(&G, -10);
	} else {
		if (kRep & KEY_DUP) genie_page_turn(&G, -1);
		if (kRep & KEY_DDOWN) genie_page_turn(&G, +1);
		int d = (kRep & KEY_DRIGHT) ? 1 : (kRep & KEY_DLEFT) ? -1 : (kRep & KEY_R) ? 10 : (kRep & KEY_L) ? -10 : 0;
		if (d) { G.editing = 1; genie_page_turn(&G, d); G.editing = 0; }
		if (kRep & KEY_ZL) G.focus = 0;
	}
}

// ---------------------------------------------------------------- FX tab
#define FXP_X0 3
#define FXP_W 63
#define FXP_H 47
#define FXP_Y0 21
#define FXP_GAP 2
#define XY_X 200
#define XY_Y 21
#define XY_W 117
#define XY_H 139
#define FXB_Y 218

static const u32 fxKeys[FX_COUNT] = { KEY_A, KEY_B, KEY_X, KEY_Y, KEY_DUP, KEY_DDOWN, KEY_DLEFT, KEY_DRIGHT, KEY_L, KEY_R, KEY_ZL, KEY_ZR };
static const char* fxKeyNames[FX_COUNT] = { "A", "B", "X", "Y", "UP", "DN", "LT", "RT", "L", "R", "ZL", "ZR" };
static bool fxLatched[FX_COUNT], fxBtn[FX_COUNT];
static int fxTouchPad = -1, fxFocus = 0;
static bool fxLatchMode = false, fxXYDrag = false;

static u32 fxGroupColor(int i) {
	switch (i / 3) {
	case 0: return ORANGE;                          // buffer: stutter, tape stop, reverse
	case 1: return TEAL;                            // filters
	case 2: return RGBA(0xb3, 0x8b, 0xb0, 0xff);    // textures
	default: return RGBA(0x8f, 0xa8, 0x76, 0xff);   // rhythm + throws
	}
}

static u32 mixColor(u32 a, u32 b, float t) {
	u32 r = (u32)((a & 0xff) + (((int)(b & 0xff)) - (int)(a & 0xff)) * t);
	u32 g = (u32)(((a >> 8) & 0xff) + (((int)((b >> 8) & 0xff)) - (int)((a >> 8) & 0xff)) * t);
	u32 bl = (u32)(((a >> 16) & 0xff) + (((int)((b >> 16) & 0xff)) - (int)((a >> 16) & 0xff)) * t);
	return RGBA(r, g, bl, 0xff);
}

static void fxSyncOn(void) {
	for (int i = 0; i < FX_COUNT; i++)
		g_fx_on[i] = fxLatched[i] || (tab == TAB_FX && (fxTouchPad == i || fxBtn[i]));
}

static void fxAllOff(void) {
	for (int i = 0; i < FX_COUNT; i++) { fxLatched[i] = false; fxBtn[i] = false; }
	fxTouchPad = -1;
}

static void drawBottomFX(void) {
	for (int i = 0; i < FX_COUNT; i++) {
		int c = i % 3, r = i / 3;
		float x = FXP_X0 + c * (FXP_W + FXP_GAP), y = FXP_Y0 + r * (FXP_H + FXP_GAP);
		u32 gc = fxGroupColor(i);
		float lvl = g_fx_level[i];
		u32 body = mixColor(dimmed(gc, 0.38f), gc, lvl);
		box(x, y, FXP_W, FXP_H, 0.2f, body);
		if (g_fx_on[i]) outline(x, y, FXP_W, FXP_H, 0.3f, CREAM);
		else if (i == fxFocus) outline(x, y, FXP_W, FXP_H, 0.3f, dimmed(CREAM, 0.55f));
		txt(x + FXP_W / 2, y + 15, 0.4f, lvl > 0.5f ? BROWN : CREAM, C2D_AlignCenter, "%s", fx_name(i));
		txt(x + 4, y + 2, 0.32f, lvl > 0.5f ? BROWN : DIM, 0, "%s", fxKeyNames[i]);
		if (fxLatched[i]) box(x + FXP_W - 8, y + 4, 4, 4, 0.35f, lvl > 0.5f ? BROWN : CREAM);
		char vx[16], vy[16];
		fx_value_text(i, 0, vx, sizeof(vx)); fx_value_text(i, 1, vy, sizeof(vy));
		txt(x + FXP_W / 2, y + 31, 0.3f, lvl > 0.5f ? BROWN : DIM, C2D_AlignCenter, "%s  %s", vx, vy);
	}

	// XY pad for the focused FX
	u32 gc = fxGroupColor(fxFocus);
	box(XY_X, XY_Y, XY_W, XY_H, 0.2f, CELL);
	for (int k = 1; k < 4; k++) {
		box(XY_X + XY_W * k / 4.0f, XY_Y, 1, XY_H, 0.25f, CELLB);
		box(XY_X, XY_Y + XY_H * k / 4.0f, XY_W, 1, 0.25f, CELLB);
	}
	float px = XY_X + g_fx_x[fxFocus] * XY_W, py = XY_Y + (1.0f - g_fx_y[fxFocus]) * XY_H;
	box(px - 0.5f, XY_Y, 1, XY_H, 0.3f, dimmed(gc, 0.7f));
	box(XY_X, py - 0.5f, XY_W, 1, 0.3f, dimmed(gc, 0.7f));
	box(px - 5, py - 5, 10, 10, 0.35f, g_fx_on[fxFocus] ? CREAM : gc);
	txt(XY_X + 3, XY_Y + XY_H - 12, 0.3f, DIM, 0, "%s >", fx_xlabel(fxFocus));
	txt(XY_X + 3, XY_Y + 2, 0.3f, DIM, 0, "^ %s", fx_ylabel(fxFocus));

	char vx[16], vy[16];
	fx_value_text(fxFocus, 0, vx, sizeof(vx)); fx_value_text(fxFocus, 1, vy, sizeof(vy));
	txt(XY_X + XY_W / 2, 164, 0.44f, gc, C2D_AlignCenter, "%s", fx_name(fxFocus));
	txt(XY_X + 2, 182, 0.36f, CREAM, 0, "%s %s", fx_xlabel(fxFocus), vx);
	txt(XY_X + 2, 196, 0.36f, CREAM, 0, "%s %s", fx_ylabel(fxFocus), vy);

	box(3, FXB_Y, 94, 20, 0.2f, fxLatchMode ? ORANGE : CELLB);
	txt(50, FXB_Y + 3, 0.4f, fxLatchMode ? BROWN : CREAM, C2D_AlignCenter, fxLatchMode ? "LATCH" : "HOLD");
	box(100, FXB_Y, 96, 20, 0.2f, CELLB);
	txt(148, FXB_Y + 3, 0.4f, CREAM, C2D_AlignCenter, "ALL OFF");
	txt(XY_X + XY_W / 2, FXB_Y + 4, 0.32f, DIM, C2D_AlignCenter, "Circle Pad = XY");
}

static void drawTopFX(void) {
	drawScenery();
	drawVHS();
	panel();
	drawTitle(fxLatchMode ? "FX  LATCH" : "FX  HOLD");
	for (int i = 0; i < FX_COUNT; i++) {
		int c = i % 3, r = i / 3;
		float x = 14 + c * 126, y = 38 + r * 24;
		float lvl = g_fx_level[i];
		u32 gc = fxGroupColor(i);
		if (lvl > 0.01f) box(x, y, 120, 20, 0.64f, mixColor(dimmed(gc, 0.3f), gc, lvl));
		if (i == fxFocus) outline(x, y, 120, 20, 0.65f, dimmed(CREAM, 0.7f));
		txt(x + 6, y + 3, 0.42f, lvl > 0.5f ? BROWN : (fxLatched[i] ? CREAM : DIM), 0, "%s %s", fxKeyNames[i], fx_name(i));
	}
	char vx[16], vy[16];
	fx_value_text(fxFocus, 0, vx, sizeof(vx)); fx_value_text(fxFocus, 1, vy, sizeof(vy));
	txt(200, 140, 0.8f, fxGroupColor(fxFocus), C2D_AlignCenter, "%s", fx_name(fxFocus));
	txt(200, 172, 0.5f, CREAM, C2D_AlignCenter, "%s %s     %s %s", fx_xlabel(fxFocus), vx, fx_ylabel(fxFocus), vy);
	txt(14, 200, 0.37f, DIM, 0, "Hold a pad or its button to drop the FX in.  LATCH makes pads toggle.");
	txt(14, 214, 0.37f, DIM, 0, "XY pad / Circle Pad shape the focused FX.  START = all off.");
}

static void fxInput(u32 kDown, u32 kHeld, u32 kUp) {
	// buttons: momentary (HOLD) or toggle (LATCH)
	for (int i = 0; i < FX_COUNT; i++) {
		if (kDown & fxKeys[i]) {
			fxFocus = i;
			if (fxLatchMode) fxLatched[i] = !fxLatched[i];
		}
		fxBtn[i] = !fxLatchMode && (kHeld & fxKeys[i]);
	}
	if ((kDown & KEY_START) && !(kHeld & KEY_SELECT)) fxAllOff();

	if (kUp & KEY_TOUCH) { fxTouchPad = -1; fxXYDrag = false; return; }
	if (!(kHeld & KEY_TOUCH)) return;
	touchPosition tp; hidTouchRead(&tp);
	if (tp.py < TAB_H) return;

	if (kDown & KEY_TOUCH) {
		if (in_box(tp, XY_X, XY_Y, XY_W, XY_H)) fxXYDrag = true;
		else if (tp.py >= FXB_Y && tp.px < 98) fxLatchMode = !fxLatchMode;
		else if (tp.py >= FXB_Y && tp.px < 197) fxAllOff();
		else if (tp.px < FXP_X0 + 3 * (FXP_W + FXP_GAP) && tp.py >= FXP_Y0 && tp.py < FXP_Y0 + 4 * (FXP_H + FXP_GAP)) {
			int c = (tp.px - FXP_X0) / (FXP_W + FXP_GAP), r = (tp.py - FXP_Y0) / (FXP_H + FXP_GAP);
			int i = clampi(r, 0, 3) * 3 + clampi(c, 0, 2);
			fxFocus = i;
			if (fxLatchMode) fxLatched[i] = !fxLatched[i];
			else fxTouchPad = i;
		}
	}
	if (fxXYDrag) {
		float x = (tp.px - XY_X) / (float)XY_W, y = 1.0f - (tp.py - XY_Y) / (float)XY_H;
		g_fx_x[fxFocus] = x < 0 ? 0 : (x > 1 ? 1 : x);
		g_fx_y[fxFocus] = y < 0 ? 0 : (y > 1 ? 1 : y);
	}
}

// ---------------------------------------------------------------- TAPE tab
#define PEAK_CHUNK 256
#define TP_HDR_Y 20
#define WV_X 4
#define WV_Y 48
#define WV_W 312
#define WV_H 98
#define ED_Y 150
#define ED_H 22
#define FL_Y 176
#define FL_ROW 20
#define FL_ROWS 3
#define MAX_FILES 64
#define RED RGBA(0xd8, 0x4a, 0x3c, 0xff)

static u8* peaks = NULL;
static u32 peaksDone = 0;            // chunks computed
static bool tapeSync = false, tapeAuto = true, tapeEdited = false;
static char curName[40] = "";
static char files[MAX_FILES][40];
static u32 fileFrames[MAX_FILES];
static int nFiles = 0, fileSel = 0, fileTop = 0;
static int dragMark = 0;             // 1 = IN, 2 = OUT, 3 = playhead
static int delArm = 0;               // frames left to confirm a delete
static int prevRecState = REC_IDLE;
static char tapeMsg[64] = "";
static int tapeMsgFrames = 0;
static bool recOk = false;

static void tapeSay(const char* m) { snprintf(tapeMsg, sizeof(tapeMsg), "%s", m); tapeMsgFrames = 180; }

static void fmtTime(u32 frames, char* out, int size) {
	u32 ds = frames / (REC_RATE / 10);
	snprintf(out, size, "%lu:%02lu.%lu", (unsigned long)(ds / 600), (unsigned long)((ds / 10) % 60), (unsigned long)(ds % 10));
}

static void peaksReset(void) { peaksDone = 0; }
static void peaksUpdate(void) {
	if (!peaks || !g_rec_buf) return;
	u32 len = g_rec_len, full = len / PEAK_CHUNK;
	if (peaksDone > full) peaksDone = 0;
	for (u32 c = peaksDone; c <= full && c < g_rec_cap / PEAK_CHUNK + 1; c++) {
		u32 a = c * PEAK_CHUNK, b = a + PEAK_CHUNK;
		if (b > len) b = len;
		int m = 0;
		for (u32 i = a; i < b; i++) {
			int l = g_rec_buf[i * 2], r = g_rec_buf[i * 2 + 1];
			if (l < 0) l = -l;
			if (r < 0) r = -r;
			if (l > m) m = l;
			if (r > m) m = r;
		}
		peaks[c] = (u8)(m >> 7);
	}
	peaksDone = full;   // the last partial chunk gets redone next time
}

static void refreshFiles(void) {
	if (rec_io_busy()) return;
	nFiles = rec_list(files, fileFrames, MAX_FILES);
	if (fileSel >= nFiles) fileSel = nFiles ? nFiles - 1 : 0;
	if (fileTop > fileSel) fileTop = fileSel;
}

static void saveTake(void) {
	if (!g_rec_len) { tapeSay("Nothing to save"); return; }
	if (rec_io_busy()) { tapeSay("Busy writing to SD"); return; }
	u32 in = g_play_in, out = g_play_out > g_rec_len ? g_rec_len : g_play_out;
	if (out <= in) { in = 0; out = g_rec_len; }
	if (rec_save_async(in, out, curName, sizeof(curName)) != IO_OK) tapeSay("Could not start saving");
}

static void recToggle(void) {
	if (!recOk) { tapeSay("No memory for recording"); return; }
	if (g_rec_state != REC_IDLE) { g_rec_state = REC_IDLE; return; }   // stop: the main loop finishes up
	if (rec_io_busy()) { tapeSay("Wait - still writing to SD"); return; }
	g_play_on = 0;
	peaksReset();
	curName[0] = 0;
	g_rec_full = 0;
	if (tapeSync) {
		if (!g_groove.playing) engine_set_playing(&g_groove, true);
		g_rec_state = REC_ARMED;      // starts on the groove's next step 1
	} else {
		g_rec_len = 0;
		g_rec_state = REC_ON;
	}
}

static void onRecStopped(void) {
	g_play_in = 0; g_play_out = g_rec_len; g_play_pos = 0;
	peaksReset(); peaksUpdate();
	tapeEdited = true;
	if (g_rec_full) tapeSay("Tape full - recording stopped");
	if (g_rec_len && tapeAuto) saveTake();
}

static void tapePlayToggle(void) {
	if (g_rec_state != REC_IDLE || !g_rec_len) return;
	if (g_play_on) { g_play_on = 0; return; }
	u32 out = g_play_out > g_rec_len ? g_rec_len : g_play_out;
	if (g_play_pos < g_play_in || g_play_pos >= out) g_play_pos = g_play_in;
	g_play_on = 1;
}

// --- edits on the IN..OUT region
static bool editReady(void) {
	if (g_rec_state != REC_IDLE || rec_io_busy() || !g_rec_len) return false;
	g_play_on = 0;
	if (g_play_out > g_rec_len) g_play_out = g_rec_len;
	return g_play_out > g_play_in;
}
static void editDone(const char* what) { tapeEdited = true; peaksReset(); peaksUpdate(); tapeSay(what); }

static void editCrop(void) {
	if (!editReady()) return;
	u32 n = g_play_out - g_play_in;
	memmove(g_rec_buf, g_rec_buf + (size_t)g_play_in * 2, (size_t)n * 4);
	g_rec_len = n; g_play_in = 0; g_play_out = n; g_play_pos = 0;
	editDone("Cropped to IN/OUT");
}
static void editNormalize(void) {
	if (!editReady()) return;
	int peak = 1;
	for (u32 i = g_play_in * 2; i < g_play_out * 2; i++) { int v = g_rec_buf[i]; if (v < 0) v = -v; if (v > peak) peak = v; }
	float g = 32000.0f / peak;
	if (g > 16.0f) g = 16.0f;
	for (u32 i = g_play_in * 2; i < g_play_out * 2; i++) g_rec_buf[i] = (s16)(g_rec_buf[i] * g);
	char m[48]; snprintf(m, sizeof(m), "Normalized (+%.1f dB)", 20.0f * log10f(g));
	editDone(m);
}
static void editFade(void) {
	if (!editReady()) return;
	u32 n = g_play_out - g_play_in, f = n / 4;
	if (f > REC_RATE) f = REC_RATE;   // up to 1 s each end
	for (u32 i = 0; i < f; i++) {
		float k = (float)i / f;
		for (int c = 0; c < 2; c++) {
			g_rec_buf[(g_play_in + i) * 2 + c] = (s16)(g_rec_buf[(g_play_in + i) * 2 + c] * k);
			g_rec_buf[(g_play_out - 1 - i) * 2 + c] = (s16)(g_rec_buf[(g_play_out - 1 - i) * 2 + c] * k);
		}
	}
	editDone("Faded in and out");
}
static void editReverse(void) {
	if (!editReady()) return;
	u32* fr = (u32*)g_rec_buf;   // one stereo frame = 32 bits
	for (u32 a = g_play_in, b = g_play_out - 1; a < b; a++, b--) { u32 t = fr[a]; fr[a] = fr[b]; fr[b] = t; }
	editDone("Reversed");
}

static void loadSelected(void) {
	if (!nFiles || g_rec_state != REC_IDLE) return;
	if (rec_io_busy()) { tapeSay("Busy writing to SD"); return; }
	g_play_on = 0;
	if (rec_load_async(files[fileSel]) == IO_OK) snprintf(curName, sizeof(curName), "%s", files[fileSel]);
}
static void deleteSelected(void) {
	if (!nFiles || rec_io_busy()) return;
	if (!delArm) { delArm = 120; tapeSay("Tap DEL again to delete"); return; }
	delArm = 0;
	if (rec_delete(files[fileSel])) tapeSay("Deleted"); else tapeSay("Delete failed");
	refreshFiles();
}

// called every frame from the main loop
static void tapeTick(void) {
	int st = g_rec_state;
	if (prevRecState == REC_ON && st == REC_IDLE) onRecStopped();
	if (prevRecState == REC_ARMED && st == REC_IDLE) tapeSay("Recording cancelled");
	prevRecState = st;
	if (st == REC_ON || rec_io_busy()) peaksUpdate();
	int r = rec_io_poll();
	if (r != IO_NONE) {
		bool saved = rec_io_job() == 1;
		if (r == IO_OK) {
			char m[64];
			snprintf(m, sizeof(m), saved ? "Saved %s" : "Loaded %s", curName);
			tapeSay(m);
			if (saved) tapeEdited = false;
			else { g_play_in = 0; g_play_out = g_rec_len; g_play_pos = 0; tapeEdited = false; peaksReset(); peaksUpdate(); }
		} else tapeSay(r == IO_ERR_FORMAT ? "Not a 16-bit PCM WAV" : (saved ? "Save failed - check the SD card" : "Load failed"));
		refreshFiles();
	}
	if (delArm > 0) delArm--;
	if (tapeMsgFrames > 0) tapeMsgFrames--;
}

// --- drawing
static void drawWave(float x0, float y0, float w, float h, float z, bool markers) {
	u32 len = g_rec_len;
	u32 total = len;
	if (g_rec_state == REC_ON && total < 10 * REC_RATE) total = 10 * REC_RATE;   // grows as you record
	box(x0, y0, w, h, z, RGBA(0x22, 0x1b, 0x17, 0xff));
	box(x0, y0 + h / 2, w, 1, z + 0.01f, CELLB);
	if (!total || !peaks) return;
	u32 chunks = (total + PEAK_CHUNK - 1) / PEAK_CHUNK, have = (len + PEAK_CHUNK - 1) / PEAK_CHUNK;
	float inX = x0 + w * ((float)g_play_in / total), outX = x0 + w * ((float)(g_play_out > len ? len : g_play_out) / total);
	if (markers && g_rec_state != REC_ON) box(inX, y0, outX - inX, h, z + 0.01f, RGBA(0xef, 0xe3, 0xc8, 0x14));
	u32 col = g_rec_state == REC_ON ? RED : ORANGE;
	for (int c = 0; c < (int)w; c++) {
		u32 a = (u32)((u64)c * chunks / (u32)w), b = (u32)((u64)(c + 1) * chunks / (u32)w);
		if (b <= a) b = a + 1;
		if (a >= have) break;
		int m = 0;
		for (u32 k = a; k < b && k < have; k++) if (peaks[k] > m) m = peaks[k];
		float ph = m / 255.0f * (h / 2 - 1);
		float x = x0 + c;
		bool inside = !markers || g_rec_state == REC_ON || (x >= inX && x <= outX);
		box(x, y0 + h / 2 - ph, 1, ph * 2 + 1, z + 0.02f, inside ? col : dimmed(col, 0.45f));
	}
	if (markers && g_rec_state != REC_ON && len) {
		box(inX, y0, 2, h, z + 0.03f, TEAL); box(inX, y0, 7, 7, z + 0.03f, TEAL);
		box(outX - 2, y0, 2, h, z + 0.03f, TEAL); box(outX - 7, y0 + h - 7, 7, 7, z + 0.03f, TEAL);
		float px = x0 + w * ((float)g_play_pos / total);
		box(px, y0, 1, h, z + 0.04f, CREAM);
	}
}

static void hdrButton(float x, float w, bool on, u32 onCol, const char* label) {
	box(x, TP_HDR_Y + 2, w, 22, 0.2f, on ? onCol : CELLB);
	txt(x + w / 2, TP_HDR_Y + 6, 0.38f, on ? BROWN : CREAM, C2D_AlignCenter, "%s", label);
}

static void drawBottomTape(void) {
	bool recording = g_rec_state != REC_IDLE;
	box(2, TP_HDR_Y + 2, 54, 22, 0.2f, recording ? RED : CELLB);
	txt(29, TP_HDR_Y + 6, 0.4f, CREAM, C2D_AlignCenter, g_rec_state == REC_ARMED ? "ARMED" : (recording ? "STOP" : "REC"));
	hdrButton(58, 54, g_play_on, TEAL, g_play_on ? "STOP" : "PLAY");
	hdrButton(114, 48, g_play_loop, TEAL, "LOOP");
	hdrButton(164, 48, tapeSync, ORANGE, "SYNC");
	hdrButton(214, 48, tapeAuto, ORANGE, "AUTO");
	char t[24]; fmtTime(recording ? g_rec_len : g_play_pos, t, sizeof(t));
	txt(316, TP_HDR_Y + 6, 0.4f, recording ? RED : CREAM, C2D_AlignRight, "%s", t);

	drawWave(WV_X, WV_Y, WV_W, WV_H, 0.2f, true);
	if (!g_rec_len && !recording) txt(160, WV_Y + 40, 0.4f, DIM, C2D_AlignCenter, recOk ? "Press REC on any tab to record" : "Not enough memory to record");

	const char* ed[5] = { "CROP", "NORM", "FADE", "REVERSE", "SAVE" };
	for (int i = 0; i < 5; i++) {
		box(2 + i * 63.6f, ED_Y, 61, ED_H, 0.2f, i == 4 ? (tapeEdited && g_rec_len ? ORANGE : CELLB) : CELLB);
		txt(2 + i * 63.6f + 30.5f, ED_Y + 4, 0.38f, i == 4 && tapeEdited && g_rec_len ? BROWN : CREAM, C2D_AlignCenter, "%s", ed[i]);
	}

	// recordings on the SD card
	for (int r = 0; r < FL_ROWS; r++) {
		int i = fileTop + r;
		float y = FL_Y + r * FL_ROW;
		box(2, y, 248, FL_ROW - 2, 0.2f, i == fileSel && i < nFiles ? dimmed(ORANGE, 0.55f) : CELL);
		if (i < nFiles) {
			char dur[16]; fmtTime(fileFrames[i], dur, sizeof(dur));
			txt(6, y + 3, 0.34f, CREAM, 0, "%s", files[i]);
			txt(246, y + 3, 0.34f, DIM, C2D_AlignRight, "%s", dur);
		} else if (r == 0 && !nFiles) txt(6, y + 3, 0.34f, DIM, 0, "No recordings yet");
	}
	box(252, FL_Y, 66, 18, 0.2f, CELLB); txt(285, FL_Y + 3, 0.36f, CREAM, C2D_AlignCenter, "LOAD");
	box(252, FL_Y + 20, 66, 18, 0.2f, delArm ? RED : CELLB); txt(285, FL_Y + 23, 0.36f, CREAM, C2D_AlignCenter, delArm ? "SURE?" : "DEL");
	box(252, FL_Y + 40, 32, 18, 0.2f, CELLB); txt(268, FL_Y + 43, 0.36f, CREAM, C2D_AlignCenter, "UP");
	box(286, FL_Y + 40, 32, 18, 0.2f, CELLB); txt(302, FL_Y + 43, 0.36f, CREAM, C2D_AlignCenter, "DN");
}

static void drawTopTape(void) {
	drawScenery();
	drawVHS();
	panel();
	drawTitle("TAPE");
	bool recording = g_rec_state == REC_ON;
	char t[24], r1[24], r2[24], cap[24];
	fmtTime(recording ? g_rec_len : g_play_pos, t, sizeof(t));
	txt(200, 36, 1.0f, recording ? RED : CREAM, C2D_AlignCenter, "%s", t);
	drawWave(14, 74, 372, 70, 0.66f, true);
	fmtTime(g_play_in, r1, sizeof(r1)); fmtTime(g_play_out > g_rec_len ? g_rec_len : g_play_out, r2, sizeof(r2));
	fmtTime(g_rec_cap, cap, sizeof(cap));
	const char* state = g_rec_state == REC_ARMED ? "ARMED - starts on the next bar" : recording ? "RECORDING" :
	                    g_play_on ? (g_play_loop ? "PLAYING (LOOP)" : "PLAYING") : g_rec_len ? "STOPPED" : "EMPTY";
	txt(14, 150, 0.45f, recording || g_rec_state == REC_ARMED ? RED : CREAM, 0, "%s", state);
	if (g_rec_len) txt(386, 150, 0.4f, CREAM, C2D_AlignRight, "IN %s  OUT %s", r1, r2);
	txt(14, 168, 0.4f, DIM, 0, "%s%s", curName[0] ? curName : "unsaved take", tapeEdited && g_rec_len ? "  (edited, not saved)" : "");
	txt(386, 168, 0.4f, DIM, C2D_AlignRight, "max %s", cap);
	if (rec_io_busy()) txt(14, 186, 0.45f, ORANGE, 0, "%s %d%%", rec_io_job() == 1 ? "SAVING" : "LOADING", (int)(rec_io_progress() * 100));
	else if (tapeMsgFrames > 0) txt(14, 186, 0.45f, ORANGE, 0, "%s", tapeMsg);
	txt(14, 206, 0.36f, DIM, 0, "X rec  A play  Y save  L/R set IN/OUT at playhead  D-pad files  START load");
	txt(14, 218, 0.36f, DIM, 0, "WAVs: sd:/3ds/fadedsignal/recordings  (16-bit stereo, 32 kHz)");
}

// REC indicator on every top screen
static void drawRecBadge(void) {
	if (tab == TAB_TAPE) return;   // the TAPE screen shows all of this itself
	if (g_rec_state == REC_IDLE && !rec_io_busy()) return;
	char t[24]; fmtTime(g_rec_len, t, sizeof(t));
	// centred just under the title row, clear of every tab's panel
	if (g_rec_state == REC_ON) {
		bool blink = ((int)(frameT * 2)) & 1;
		box(160, 25, 7, 7, 0.88f, blink ? RED : dimmed(RED, 0.5f));
		txt(171, 22, 0.4f, RED, 0, "REC %s", t);
	} else if (g_rec_state == REC_ARMED) {
		txt(200, 22, 0.4f, RED, C2D_AlignCenter, "REC ARMED - waits for bar");
	} else txt(200, 22, 0.4f, ORANGE, C2D_AlignCenter, "%s %d%%", rec_io_job() == 1 ? "SAVING" : "LOADING", (int)(rec_io_progress() * 100));
}

// --- input
static void tapeInput(u32 kDown, u32 kHeld, u32 kUp) {
	if (kDown & KEY_X) recToggle();
	if (kDown & KEY_A) tapePlayToggle();
	if (kDown & KEY_Y) saveTake();
	if ((kDown & KEY_L) && g_rec_len) { g_play_in = g_play_pos < g_play_out ? g_play_pos : g_play_in; }
	if ((kDown & KEY_R) && g_rec_len) { g_play_out = g_play_pos > g_play_in ? g_play_pos : g_play_out; }
	if ((kDown & KEY_DUP) && fileSel > 0) fileSel--;
	if ((kDown & KEY_DDOWN) && fileSel < nFiles - 1) fileSel++;
	if ((kDown & KEY_START) && !(kHeld & KEY_SELECT)) loadSelected();
	if (fileSel < fileTop) fileTop = fileSel;
	if (fileSel >= fileTop + FL_ROWS) fileTop = fileSel - FL_ROWS + 1;

	if (kUp & KEY_TOUCH) { dragMark = 0; return; }
	if (!(kHeld & KEY_TOUCH)) return;
	touchPosition tp; hidTouchRead(&tp);
	if (tp.py < TAB_H) return;
	u32 len = g_rec_len;

	if (kDown & KEY_TOUCH) {
		if (tp.py < WV_Y - 2) {
			if (tp.px < 56) recToggle();
			else if (tp.px < 112) tapePlayToggle();
			else if (tp.px < 162) g_play_loop = !g_play_loop;
			else if (tp.px < 212) tapeSync = !tapeSync;
			else if (tp.px < 262) tapeAuto = !tapeAuto;
			return;
		}
		if (tp.py < ED_Y - 2) {   // waveform: grab IN / OUT flags, otherwise move the playhead
			if (!len || g_rec_state == REC_ON) return;
			float inX = WV_X + WV_W * ((float)g_play_in / len), outX = WV_X + WV_W * ((float)g_play_out / len);
			if (fabsf(tp.px - inX) < 8 && tp.py < WV_Y + 30) dragMark = 1;
			else if (fabsf(tp.px - outX) < 8 && tp.py > WV_Y + WV_H - 30) dragMark = 2;
			else dragMark = 3;
		} else if (tp.py < FL_Y - 2) {
			int b = clampi((int)((tp.px - 2) / 63.6f), 0, 4);
			if (b == 0) editCrop(); else if (b == 1) editNormalize(); else if (b == 2) editFade();
			else if (b == 3) editReverse(); else saveTake();
			return;
		} else {
			if (tp.px < 250) {
				int i = fileTop + (tp.py - FL_Y) / FL_ROW;
				if (i < nFiles) { if (i == fileSel && !delArm) loadSelected(); fileSel = i; }
			} else if (tp.py < FL_Y + 20) loadSelected();
			else if (tp.py < FL_Y + 40) deleteSelected();
			else if (tp.px < 285) { if (fileSel > 0) fileSel--; }
			else if (fileSel < nFiles - 1) fileSel++;
			if (fileSel < fileTop) fileTop = fileSel;
			if (fileSel >= fileTop + FL_ROWS) fileTop = fileSel - FL_ROWS + 1;
			return;
		}
	}
	if (dragMark && len) {
		float f = (tp.px - WV_X) / (float)WV_W;
		u32 fr = (u32)(clampi((int)(f * 10000), 0, 10000) / 10000.0f * len);
		if (dragMark == 1) g_play_in = fr < g_play_out ? fr : g_play_in;
		else if (dragMark == 2) g_play_out = fr > g_play_in ? fr : g_play_out;
		else g_play_pos = fr;
	}
}

static void setTab(int t) {
	if (t == tab) return;
	if (t == TAB_TAPE) refreshFiles();
	if (tab == TAB_HEX) releaseAllHex();
	if (tab == TAB_FX) { fxTouchPad = -1; fxXYDrag = false; for (int i = 0; i < FX_COUNT; i++) fxBtn[i] = false; }
	heldStep = heldTrack = -1;
	tab = t;
}

// ---------------------------------------------------------------- main
int main(int argc, char** argv) {
	(void)argc; (void)argv;
	osSetSpeedupEnable(true);
	gfxInitDefault();
	C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
	C2D_Init(8192);
	C2D_Prepare();
	C3D_RenderTarget* top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	C3D_RenderTarget* bot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
	tbuf = C2D_TextBufNew(4096);
	hidSetRepeatParameters(14, 3);

	memset(idNote, -1, sizeof(idNote));
	memset(held, 0, sizeof(held));
	synth_init();
	engine_init(&g_groove);
	genie_page_init(&G);
	load_pattern();
	loadPreset(presetIdx);
	syncScaleToGroove();
	recOk = rec_init();
	if (recOk) peaks = (u8*)calloc(g_rec_cap / PEAK_CHUNK + 2, 1);
	audioOk = audio_start();

	while (aptMainLoop()) {
		hidScanInput();
		u32 kDown = hidKeysDown(), kHeld = hidKeysHeld(), kUp = hidKeysUp(), kRep = hidKeysDownRepeat();
		if (((kDown & KEY_START) && (kHeld & KEY_SELECT)) || ((kDown & KEY_SELECT) && (kHeld & KEY_START))) break;

		// tab strip
		if (kDown & KEY_TOUCH) {
			touchPosition tp; hidTouchRead(&tp);
			if (tp.py < TAB_H) {
				if (tp.px >= TABS_W) recToggle();
				else setTab(clampi(tp.px * NUM_TABS / TABS_W, 0, NUM_TABS - 1));
			}
		}

		if (tab == TAB_HEX) {
			if ((kDown & KEY_START) && !(kHeld & KEY_SELECT)) setTab(TAB_GROOVE);
			else hexInput(kDown, kHeld, kUp);
		} else if (tab == TAB_FX) {
			fxInput(kDown, kHeld, kUp);
		} else if (tab == TAB_TAPE) {
			tapeInput(kDown, kHeld, kUp);
		} else {
			grooveTouch(kDown, kHeld, kUp);
			if (genieMode) genieInput(kDown, kRep, kHeld);
			else seqInput(kDown, kRep, kHeld);
		}
		if (genieMode) genie_page_tick(&G);
		if (statusFrames > 0) statusFrames--;
		for (int t = 0; t < NUM_TRACKS; t++) if (g_groove.flash[t] > 0) g_groove.flash[t]--;

		circlePosition cp; hidCircleRead(&cp);
		float cx = cp.dx / 150.0f, cy = cp.dy / 150.0f;
		if (fabsf(cx) < 0.12f) cx = 0;
		if (fabsf(cy) < 0.12f) cy = 0;
		cx = cx > 1 ? 1 : (cx < -1 ? -1 : cx);
		cy = cy > 1 ? 1 : (cy < -1 ? -1 : cy);
		if (tab == TAB_FX) {   // Circle Pad drives the focused FX's XY
			g_bend = 0; g_cutmod = 0;
			if (cx != 0 || cy != 0) { g_fx_x[fxFocus] = 0.5f + cx * 0.5f; g_fx_y[fxFocus] = 0.5f + cy * 0.5f; }
		} else {
			g_bend = cx * 2.0f;
			g_cutmod = cy;
		}
		fxSyncOn();
		tapeTick();
		syncScaleToGroove();

		// visuals
		frameT += 1.0f / 60.0f;
		int st = g_step;
		if (beatOn && st != lastStep) { if ((st & 3) == 0) hexPulse = 1.0f; lastStep = st; }
		if (g_groove.flash[M_KICK] >= 5) hexPulse = 1.0f;
		hexPulse *= 0.9f;
		hexPulse += g_level * 0.05f;
		if (hexPulse > 1.0f) hexPulse = 1.0f;

		C2D_TextBufClear(tbuf);
		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
		C2D_TargetClear(top, BROWN);
		C2D_SceneBegin(top);
		if (tab == TAB_HEX) drawTopHex();
		else if (tab == TAB_FX) drawTopFX();
		else if (tab == TAB_TAPE) drawTopTape();
		else if (genieMode) drawTopGenie();
		else drawTopSeq();
		drawRecBadge();
		C2D_TargetClear(bot, BROWN);
		C2D_SceneBegin(bot);
		drawTabs();
		if (tab == TAB_HEX) drawBottomHex();
		else if (tab == TAB_FX) drawBottomFX();
		else if (tab == TAB_TAPE) drawBottomTape();
		else drawBottomGroove();
		C3D_FrameEnd(0);
	}

	if (audioOk) audio_stop();
	C2D_TextBufDelete(tbuf);
	C2D_Fini();
	C3D_Fini();
	gfxExit();
	return 0;
}
