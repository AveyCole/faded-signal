#pragma once
#include <3ds/types.h>

#define SR 32000.0f
#define SCOPE_N 1024

enum {
	P_WAVE, P_DETUNE, P_CUTOFF, P_RESO, P_ENVAMT,
	P_ATTACK, P_RELEASE, P_WOBBLE, P_AGE, P_SPACE,
	P_COUNT
};

typedef struct {
	const char* name;
	float p[P_COUNT];
	float sub;     // triangle sub-oscillator level
	float chorus;  // Juno-style chorus amount
	float sus;     // sustain level
	float decay;   // decay time (s)
	float bpm;
} Preset;

// Shared state (written by UI thread, read by audio thread)
extern volatile float g_param[P_COUNT];
extern volatile float g_sub, g_chorus, g_sus, g_decay, g_bpm;
extern volatile float g_bend;    // semitones
extern volatile float g_cutmod;  // -1..1 (circle pad)
extern volatile int   g_beat_on;

// Read-only for UI
extern float g_scope[SCOPE_N];
extern volatile int   g_scope_pos;
extern volatile int   g_step;
extern volatile float g_wobble_now;
extern volatile float g_level;

void synth_init(void);
void synth_render(s16* out, int frames);   // interleaved stereo PCM16

// Event API (lock-free queue, call from UI thread only)
void synth_note_on(int id, int note);
void synth_note_off(int id);
void synth_sustain(bool on);
void synth_all_off(void);
