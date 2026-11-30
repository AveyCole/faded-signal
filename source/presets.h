// Faded Signal - the sounds (the same list as Faded Signal for the FM-1)
#pragma once

enum { ENG_ANALOG, ENG_FM, ENG_DX, ENG_COUNT };

typedef struct {
	const char* name;
	float p[10];   // WAVE DETUNE CUTOFF RESO ENV ATTACK RELEASE WOBBLE AGE SPACE (0..1)
	float sub;     // triangle (FM: sine) sub-oscillator level
	float chorus;  // Juno-style chorus amount
	float sus;     // sustain level
	float decay;   // decay time (s)
	float bpm;
	int   eng;     // ENG_ANALOG, ENG_FM (WAVE = ratio, ENV = FM depth), ENG_DX (WAVE = patch, ENV = modulator level)
} Preset;

extern const Preset presets[];
extern const int NPRESETS;
