// Groove engine (from Groovebox 3DS): 6 machines + 16-step sequencer.
// KICK/SNARE/METAL/PERC are synthesised here; HEX and CHORD play the Faded Signal
// synth voices (see synth_seq_note in synth.c).
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define NUM_TRACKS  6
#define NUM_STEPS   64   // max pattern length
#define PAGE_STEPS  16
#define NUM_PAGES   (NUM_STEPS / PAGE_STEPS)
#define NUM_PARAMS  6
#define SAMPLE_RATE 32000

enum { P_PITCH, P_DECAY, P_COLOR, P_SHAPE, P_VOL, P_PAN };
enum { M_KICK, M_SNARE, M_METAL, M_PERC, M_HEX, M_CHORD };

#define LOCK_NONE (-1)
#define NUM_CHORD_TYPES 9   // last one = IN KEY (diatonic, follows the HEX tab's scale)
#define CHORD_MAX 6         // notes in a played (recorded) chord

typedef struct {
    uint8_t steps[NUM_STEPS];               // 0/1
    uint8_t vel[NUM_STEPS];                 // 1..127 (100 = normal)
    int16_t locks[NUM_STEPS][NUM_PARAMS];   // LOCK_NONE or 0..127
    uint8_t len[NUM_STEPS];                 // HEX/CHORD note length in steps (0 = track default)
    // CHORD: a played chord, recorded live. nv > 0: the step plays PITCH + iv[0..nv-1]
    // (the exact voicing you played) instead of the SHAPE chord. iv[0] = 0 (the lowest note).
    uint8_t nv[NUM_STEPS];
    int8_t  iv[NUM_STEPS][CHORD_MAX];
} TrackSteps;

typedef struct {
    TrackSteps tr[NUM_TRACKS];
    uint8_t  params[NUM_TRACKS][NUM_PARAMS];  // 0..127
    uint8_t  mute[NUM_TRACKS];
    uint16_t tempo;    // 40..240 BPM
    uint8_t  swing;    // 50..75 (%)
    uint8_t  master;   // 0..127
    uint8_t  pages;    // 1..4 (pattern length = pages * 16 steps)
    uint8_t  defLen[NUM_TRACKS]; // length given to new HEX/CHORD notes (steps)
    uint8_t  kit;      // drum kit (KICK/SNARE/METAL/PERC voicing + drum bus character)
} Pattern;

typedef struct {
    bool  active;
    int   type;
    int   age, atk;
    float env, envMul;
    float env2, env2Mul;
    float pEnv, pMul;
    float ph[6], inc[6];
    float base, sweep, drive, mix, idx, ratio, cutoff;
    float a1;
    float z1, z2, z3, z4;
    float gainL, gainR;
} GVoice;

typedef struct {
    Pattern pat;
    GVoice  voices[NUM_TRACKS];
    volatile bool playing;
    volatile int  step;
    double  countdown;
    uint32_t noise;
    volatile int flash[NUM_TRACKS];
    bool    queued;
    int     queuedTrack;
    TrackSteps queuedSteps;
    // UI -> audio thread requests
    volatile int playReq;                 // -1 none, 0 stop, 1 play
    volatile int8_t trigReq[NUM_TRACKS];  // 1 = audition pending
    volatile int8_t trigStep[NUM_TRACKS];
    // scale used by CHORD "IN KEY" (set from the HEX tab)
    volatile int diaRoot, diaN;
    volatile int diaIv[7];
    // drum bus (kit character)
    float busL1, busL2, busR1, busR2, busHoldL, busHoldR;
    int   busHold;
    int   hexSlot, chordSlot;
    volatile int barHit;   // sample index in the last processed block where step 1 started (-1 = none)
    volatile int32_t phase;               // playhead at the end of the last block: step * 1024 + fraction (-1 = stopped)
    volatile int16_t skipOnce[NUM_TRACKS]; // step not to trigger the next time it comes round (-1 = none)
} Engine;

#define NUM_KITS 6

extern Engine g_groove;

void engine_init(Engine *e);
void engine_default_pattern(Pattern *p);
void engine_set_playing(Engine *e, bool on);      // UI thread: request
void engine_audition(Engine *e, int track, int step); // UI thread: request
void engine_trigger(Engine *e, int track, int step);  // audio thread only
void engine_process(Engine *e, float *L, float *R, int frames); // audio thread, adds into L/R
int  engine_param_get(const Pattern *p, int track, int step, int param);
void engine_sanitize(Pattern *p);

const char *engine_param_name(int param);
const char *engine_machine_name(int machine);
const char *engine_machine_hint(int machine);
const char *engine_chord_name(int shape);
bool engine_param_is_note(int track, int param);
int  engine_length(const Pattern *p);                 // steps in the pattern
int  engine_note_len(const Pattern *p, int track, int step); // HEX/CHORD length in steps (>= 1)
const char *engine_kit_name(int kit);
void engine_apply_kit(Pattern *p, int kit);           // loads the kit's drum sounds
float engine_decay_seconds(int decay);                // HEX/CHORD gate length
int  engine_chord_notes(Engine *e, int root, int shape, int *out); // returns count (max 5)
int  engine_step_chord(Engine *e, int step, int *out); // the CHORD track's notes at a step (max CHORD_MAX)
void engine_note_name(int note, char *buf); // MIDI 60 = C4
