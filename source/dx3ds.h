// Faded Signal - the DX engine: MSFA's DX7 core (Copyright 2012 Google Inc., Apache License 2.0), as Faded Signal
// for the FM-1 has it (fs_dx.h there), at 32 kHz. Integer math; one note per synth voice.
#pragma once
#include <stdint.h>

#define DX_NV   16            // the synth's voices
#define DX_LG_N 4
#define DX_N    (1 << DX_LG_N) // samples a block

// a voice starts a new note: its patch is set up at its first block
void fs_dx_on(uint32_t vi);
// a block of DX_N into out (Q24, MSFA's scale), for voice vi playing patch pi at note; bend: 1/4096 semitone;
// fm_amt 0..127: the modulators' level (127: as the patch)
void fs_dx_block(uint32_t vi, uint32_t pi, int note, uint32_t released, int32_t bend, uint32_t fm_amt, int32_t *out);
