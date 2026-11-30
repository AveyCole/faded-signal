#pragma once
#include <3ds/types.h>

#define SR 32000.0f
#define SCOPE_N 1024

enum {
	P_WAVE, P_DETUNE, P_CUTOFF, P_RESO, P_ENVAMT,
	P_ATTACK, P_RELEASE, P_WOBBLE, P_AGE, P_SPACE,
	P_COUNT
};

#include "presets.h"

// the sounds a synth voice may play: 0 the keys' (g_param...), 1..3 the HEX, CHORD and FM tracks' own
#define NUM_BANKS 4
extern volatile int g_eng;                     // the keys' engine (ENG_ANALOG, ENG_FM, ENG_DX)
extern volatile int g_lane_preset[NUM_BANKS];  // [1..3]: the track's preset, -1 = the keys' sound
extern volatile float g_live_amp;              // the keys' level (the mixer's LIVE)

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
