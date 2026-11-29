#include "genie.h"
#include <string.h>

/* Scale masks: first 19 whole-semitone Braids scales in the Supermodel order.
   Copyright 2015 Emilie Gillet (emilie.o.gillet@gmail.com).
   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
   associated documentation files (the "Software"), to deal in the Software without restriction,
   including without limitation the rights to use, copy, modify, merge, publish, distribute,
   sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
   furnished to do so, subject to the following conditions: The above copyright notice and this
   permission notice shall be included in all copies or substantial portions of the Software.
   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED. */
static const uint32_t SCALE_MASKS[GENIE_SCALE_COUNT] = {
    0xfff, 0xab5, 0x5ad, 0x6ad, 0x295, 0x5ab, 0xad5, 0x6b5, 0x56b, 0x699,
    0x4e9, 0x4a9, 0x5bb, 0x1a3, 0x18b, 0x9cd, 0x9b3, 0x5b3, 0x555,
};
static const char *const SCALE_NAMES[GENIE_SCALE_COUNT] = {
    "CHROM","MAJ","MIN","DOR","PENTA","PHRYG","LYD","MIXO","LOCR","BLUES MAJ",
    "BLUES MIN","PENTA MIN","FOLK","JAPAN","GAMELAN","GYPSY","ARABIAN","FLAMENCO","WHOLE",
};

const char *genie_scale_name(uint32_t s) { return s < GENIE_SCALE_COUNT ? SCALE_NAMES[s] : "INVALID"; }

const char *genie_result_text(int r) {
    switch (r) {
    case GR_GENERATED: return "GENERATED";
    case GR_UNDONE: return "UNDONE";
    case GR_NO_UNDO: return "NO UNDO ON THIS TRACK";
    case GR_BUSY: return "BUSY / CHECK RANGE";
    case GR_QUEUED: return "QUEUED";
    case GR_QUEUE_CANCELLED: return "QUEUE CANCELLED";
    case GR_START_PLAYBACK: return "START PLAYBACK FIRST";
    case GR_CANCELLING: return "CANCELLING";
    case GR_NOTHING_QUEUED: return "NOTHING QUEUED";
    default: return "";
    }
}

static uint32_t random15(uint32_t *seed) {
    uint32_t s = *seed; s ^= s << 13; s ^= s >> 17; s ^= s << 5; *seed = s; return s & 32767u;
}
static uint32_t range(uint32_t *seed, uint32_t lo, uint32_t hi) { return lo + random15(seed) % (hi - lo + 1u); }

void genie_init(Genie *g) { // same defaults as page_genie_init()
    memset(g, 0, sizeof(*g));
    g->config.length = 16; g->config.density = 50; g->config.note_min = 48; g->config.note_max = 72;
    g->config.seed = 0x6d2b79f5u;
    g->velocity_min = 1; g->velocity_max = 127; g->decay_max = 127; g->pan_max = 128;
    g->mutation = 100; g->hits = 4;
    g->undo_track = -1;
}

int32_t genie_notes(GenieConfig *c, uint8_t *out) {
    uint8_t choices[128]; uint32_t count = 0;
    if (!c || !out || c->length < 1 || c->length > 64 || c->density > 100 || c->note_min > 127 ||
        c->note_max > 127 || c->note_min > c->note_max || c->scale >= GENIE_SCALE_COUNT || c->root > 11)
        return -1;
    uint32_t mask = SCALE_MASKS[c->scale];
    for (uint32_t note = c->note_min; note <= c->note_max; note++)
        if (mask & (1u << ((note + 12u - c->root) % 12u))) choices[count++] = (uint8_t)note;
    if (!count) return -1;
    uint32_t seed = c->seed ? c->seed : 0x6d2b79f5u, hits = 0;
    for (uint32_t i = 0; i < c->length; i++) {
        uint8_t note = 255;
        if (random15(&seed) % 100u < c->density) { note = choices[random15(&seed) % count]; hits++; }
        out[i] = note;
    }
    c->seed = seed;
    return (int32_t)hits;
}

static int options_valid(const Genie *g) {
    return g->random_velocity <= 1 && g->velocity_min >= 1 && g->velocity_max <= 127 && g->velocity_min <= g->velocity_max &&
           g->random_decay <= 1 && g->decay_max <= 127 && g->decay_min <= g->decay_max &&
           g->random_pan <= 1 && g->pan_max <= 128 && g->pan_min <= g->pan_max &&
           g->target <= 2 && g->mutation <= 100 && g->rhythm <= 1 && g->hits <= 64 && g->rotation <= 63 && g->timing <= 2;
}

int genie_generate(Genie *g, Engine *e, int track, uint32_t entropy) {
    if (!g || !e || track < 0 || track >= NUM_TRACKS) return GR_BUSY;
    if (!options_valid(g)) return GR_BUSY;
    if (g->timing && !e->playing) return GR_START_PLAYBACK;
    if (g->timing && e->queued) return GR_BUSY;

    GenieConfig c = g->config; uint8_t notes[64];
    c.length = (uint32_t)engine_length(&e->pat);
    if (g->rhythm || g->target == 2) c.density = 100;
    if (!g->seeded) c.seed ^= entropy;
    if (genie_notes(&c, notes) < 0) return GR_BUSY;
    g->seeded = 1;

    const bool melodic = (track == M_HEX || track == M_CHORD);
    TrackSteps work = e->pat.tr[track];
    g->undo = work; g->undo_track = track; g->undo_valid = 1;

    for (uint32_t i = 0; i < c.length; i++) {
        if (!g->mutation || (g->mutation < 100 && random15(&c.seed) % 100u >= g->mutation)) continue;
        uint32_t was_note = work.steps[i], hit = notes[i] != 255;
        if (g->target == 2 && !was_note) continue;            // notes-only leaves empty steps alone
        if (g->target == 2) hit = was_note;
        else if (g->rhythm) {
            uint32_t hits = g->hits < c.length ? g->hits : c.length;
            hit = ((i + c.length - g->rotation % c.length) * hits) % c.length < hits;
        }
        work.steps[i] = hit ? 1 : 0;
        if (!hit) continue;
        // Drum machines take the rhythm; HEX and CHORD also take the notes (as PITCH locks).
        if (melodic && (g->target != 1 || !was_note))
            work.locks[i][P_PITCH] = notes[i] != 255 ? notes[i] : (int16_t)e->pat.params[track][P_PITCH];
        if (!work.vel[i]) work.vel[i] = 100;
        if (melodic && !work.len[i]) work.len[i] = e->pat.defLen[track];
        if (g->random_velocity) work.vel[i] = (uint8_t)range(&c.seed, g->velocity_min, g->velocity_max);
        if (g->random_decay) work.locks[i][P_DECAY] = (int16_t)range(&c.seed, g->decay_min, g->decay_max);
        if (g->random_pan) {
            uint32_t p = range(&c.seed, g->pan_min, g->pan_max);
            work.locks[i][P_PAN] = (int16_t)(p > 127 ? 127 : p);
        }
    }
    g->config.seed = c.seed;

    if (g->timing) { // PAGE / PATTERN: one 16-step page = one pattern here, so both land on step 1
        e->queuedSteps = work; e->queuedTrack = track; e->queued = true;
        return GR_QUEUED;
    }
    e->pat.tr[track] = work;
    return GR_GENERATED;
}

int genie_undo(Genie *g, Engine *e, int track) {
    if (e->queued && e->queuedTrack == track) { e->queued = false; g->undo_valid = 0; return GR_QUEUE_CANCELLED; }
    if (!g->undo_valid || g->undo_track != track) return GR_NO_UNDO;
    e->pat.tr[track] = g->undo;
    g->undo_valid = 0;
    return GR_UNDONE;
}

int genie_cancel_queue(Engine *e) {
    if (!e->queued) return GR_NOTHING_QUEUED;
    e->queued = false;
    return GR_QUEUE_CANCELLED;
}
