// Groove engine (from Groovebox 3DS): 7 machines + a step sequencer, as Faded Signal for the FM-1 has it.
// KICK/SNARE/METAL/PERC are synthesised here (or play the user kit's samples); HEX, CHORD and FM play the Faded
// Signal synth voices (see synth_seq_note in synth.c), each with a sound of its own.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define NUM_TRACKS  7
#define NUM_STEPS   64   // max pattern length
#define PAGE_STEPS  16
#define NUM_PAGES   (NUM_STEPS / PAGE_STEPS)
#define NUM_PARAMS  6
#define SAMPLE_RATE 32000
#define NUM_PATS    4    // patterns A..D
#define NUM_SPEEDS  5    // 2X 1X 1/2 1/4 1/8
#define NUM_CHANCE  (100 + 35)   // 0 always, 1..99 %, 100.. the loop's A:B (1:2 2:2 1:3 .. 8:8)
#define NUDGE_MAX   11   // 24ths of the track's step, early or late
#define RATCH_MAX   4

enum { P_PITCH, P_DECAY, P_COLOR, P_SHAPE, P_VOL, P_PAN };
enum { M_KICK, M_SNARE, M_METAL, M_PERC, M_HEX, M_CHORD, M_FM };
#define NUM_SYN 3        // the synth tracks: HEX, CHORD, FM

#define LOCK_NONE (-1)
#define NUM_CHORD_TYPES 9   // last one = IN KEY (diatonic, follows the HEX tab's scale)
#define CHORD_MAX 6         // notes in a played (recorded) chord

typedef struct {
    uint8_t steps[NUM_STEPS];               // 0/1
    uint8_t vel[NUM_STEPS];                 // 1..127 (100 = normal)
    int16_t locks[NUM_STEPS][NUM_PARAMS];   // LOCK_NONE or 0..127
    uint8_t len[NUM_STEPS];                 // HEX/CHORD/FM note length in steps (0 = track default)
    // CHORD: a played chord, recorded live. nv > 0: the step plays PITCH + iv[0..nv-1]
    // (the exact voicing you played) instead of the SHAPE chord. iv[0] = 0 (the lowest note).
    uint8_t nv[NUM_STEPS];
    int8_t  iv[NUM_STEPS][CHORD_MAX];
    uint8_t cha[NUM_STEPS];                 // CHANCE: 0 = the track's
    int8_t  nud[NUM_STEPS];                 // NUDGE: -11..11 24ths of the step
    uint8_t rat[NUM_STEPS];                 // RATCH: 0/1 one hit, 2..4 that many
} TrackSteps;

typedef struct {
    TrackSteps tr[NUM_TRACKS];
    uint8_t  params[NUM_TRACKS][NUM_PARAMS];  // 0..127
    uint8_t  mute[NUM_TRACKS];
    uint16_t tempo;    // 40..240 BPM
    uint8_t  swing;    // 50..75 (%)
    uint8_t  master;   // 0..127
    uint8_t  pages;    // 1..4 (pattern length = pages * 16 steps)
    uint8_t  defLen[NUM_TRACKS]; // length given to new HEX/CHORD/FM notes (steps)
    uint8_t  kit;      // drum kit (KICK/SNARE/METAL/PERC voicing + drum bus character)
    uint8_t  lcha[NUM_TRACKS];   // the track's CHANCE (a step's own, when set, wins)
    uint8_t  spd[NUM_TRACKS];    // the track's speed (1 = 1X)
    int8_t   snd[NUM_SYN];       // HEX / CHORD / FM: the preset each plays (-1 = the keys' sound)
    uint8_t  pad;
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
    // the user kit: a sample
    const int16_t *smp; int smpLen; float spos, sinc;
} GVoice;

#define PQ_N 8   // hits waiting their time (NUDGE, RATCH), per track
typedef struct { int32_t w; uint8_t st, r; } PendingHit;

typedef struct {
    Pattern pat;                 // the pattern playing (and being edited)
    Pattern bank[NUM_PATS];      // A..D (the playing one is in pat; its slot is out of date until a switch)
    int     cur;                 // the pattern playing
    volatile int next;           // queued: switches at the end of the pattern (-1 none)
    uint8_t used;                // bit p: pattern p has been opened (an empty one starts as a copy)
    uint8_t chain;               // 0 OFF, 1 A-B, 2 A-C, 3 A-D
    uint8_t rep;                 // 1..8: plays of each before the chain moves on
    int     loops;

    GVoice  voices[NUM_TRACKS];
    volatile bool playing;
    volatile int  step;          // the 1X step now (the UI's playhead)
    int     q;                   // 32nds since PLAY
    double  countdown;
    int     tstep[NUM_TRACKS];   // each track's step now
    PendingHit pq[NUM_TRACKS][PQ_N];
    int     pqn[NUM_TRACKS];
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
    int   hexSlot, chordSlot, fmSlot;
    volatile int barHit;   // sample index in the last processed block where step 1 started (-1 = none)
    volatile int32_t phase;               // playhead at the end of the last block: step * 1024 + fraction (-1 = stopped)
    volatile int16_t skipOnce[NUM_TRACKS]; // step not to trigger the next time it comes round (-1 = none)
    // the hit being fired
    float xvel; int xdiv; uint8_t xmvel;
    // MIDI out (settings kept with the app's, not the pattern): each track's channel (0 off), the drums' notes
    uint8_t midiCh[NUM_TRACKS];
    uint8_t midiNote[4];
    int clkLeft, clkInt, clkN;
} Engine;

#define NUM_KITS 15
#define KIT_USER 14   // the user's samples (sd:/3ds/fadedsignal/kit/)

extern Engine g_groove;

// MIDI out from the audio thread (main.c sets these; NULL = none)
extern void (*engine_midi_out)(uint8_t status, uint8_t d1, uint8_t d2);
extern void (*engine_midi_rt)(uint8_t status);   // F8 clock, FA start, FC stop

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
bool engine_is_synth(int track);                      // HEX, CHORD, FM
int  engine_length(const Pattern *p);                 // steps in the pattern
int  engine_note_len(const Pattern *p, int track, int step); // HEX/CHORD/FM length in steps (>= 1)
const char *engine_kit_name(int kit);
int  engine_kit_step(int kit, int d);                 // the next kit (the user's only when it has a sound)
void engine_apply_kit(Pattern *p, int kit);           // loads the kit's drum sounds
float engine_decay_seconds(int decay);                // HEX/CHORD gate length
int  engine_chord_notes(Engine *e, int root, int shape, int *out); // returns count (max 5)
int  engine_step_chord(Engine *e, int step, int *out); // the CHORD track's notes at a step (max CHORD_MAX)
void engine_note_name(int note, char *buf); // MIDI 60 = C4

// step settings
const char *engine_speed_name(int spd);
void engine_chance_text(int c, char *out);            // "-", "37%", "1:2"
void engine_clear_stx(TrackSteps *tr, int s);

// patterns
void engine_pat_pick(Engine *e, int p);               // UI: now when stopped, at the pattern's end when playing
void engine_pat_store(Engine *e);                     // the playing pattern into its slot (before saving)

// the user kit: WAVs from a folder (KICK, SNARE, METAL, PERC .wav). Returns how many loaded
int  engine_load_user_kit(const char *dir);
const char *engine_user_kit_name(void);
bool engine_user_kit_ok(void);
