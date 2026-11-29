// Sequence Genie — ported from Supermodel REDUX (sequence_genie.c / genie_editor.c,
// SM_GENIE44 feature set) to work on a Groovebox track.
#pragma once
#include <stdint.h>
#include "engine.h"

#define GENIE_SCALE_COUNT 19u
#define GENIE_ROWS 23u

typedef struct {
    uint32_t length, density, note_min, note_max, scale, root, seed;
} GenieConfig;

typedef struct {
    GenieConfig config;
    uint32_t seeded;
    uint32_t random_velocity, velocity_min, velocity_max;
    uint32_t random_decay, decay_min, decay_max;
    uint32_t random_pan, pan_min, pan_max;
    uint32_t target, mutation, rhythm, hits, rotation, timing; // timing 0 NOW, 1 PAGE, 2 PATTERN
    TrackSteps undo;
    int undo_track, undo_valid;
} Genie;

// Result codes, same meanings as the firmware's genie_result
enum { GR_NONE, GR_GENERATED, GR_UNDONE, GR_NO_UNDO, GR_BUSY, GR_QUEUED,
       GR_QUEUE_CANCELLED, GR_START_PLAYBACK, GR_CANCELLING, GR_NOTHING_QUEUED };

void genie_init(Genie *g);
int32_t genie_notes(GenieConfig *c, uint8_t *out); // MIDI note or 255 = rest
int genie_generate(Genie *g, Engine *e, int track, uint32_t entropy); // returns GR_*
int genie_undo(Genie *g, Engine *e, int track);
int genie_cancel_queue(Engine *e);
const char *genie_scale_name(uint32_t scale);
const char *genie_result_text(int r);
