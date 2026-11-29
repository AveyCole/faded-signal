#include "genie_ui.h"
#include "genie_bitmap.h"
#include <stdio.h>
#include <string.h>

#define INTRO_FRAMES  90u   // ~1.5 s of lamp-and-genie
#define RESULT_FRAMES 120u  // ~2 s result message

void genie_page_init(GeniePage *p) {
    memset(p, 0, sizeof(*p));
    genie_init(&p->g);
}

void genie_page_open(GeniePage *p) {
    p->focus = 0; p->editing = 0;
    p->intro = true; p->introFrames = 0; p->result = GR_NONE;
}

bool genie_page_back(GeniePage *p) {
    p->intro = false;
    if (p->editing) { p->editing = 0; return true; }
    return false;
}

bool genie_page_turn(GeniePage *p, int32_t delta) {
    p->intro = false; p->result = GR_NONE;
    if (!p->editing) {
        int32_t next = (int32_t)p->focus + delta, max = (int32_t)GENIE_ROWS - 1;
        if (next < 0) next = 0;
        if (next > max) next = max;
        p->focus = (uint32_t)next;
        return true;
    }
    Genie *g = &p->g;
    uint32_t *field = 0; int32_t min = 0, max = 127;
    switch (p->focus) {
    case 1:  field = &g->timing; max = 2; break;
    case 2:  field = &g->config.scale; max = 18; break;
    case 3:  field = &g->config.root; max = 11; break;
    case 4:  field = &g->config.note_min; max = (int32_t)g->config.note_max; break;
    case 5:  field = &g->config.note_max; min = (int32_t)g->config.note_min; break;
    case 6:  field = &g->config.density; max = 100; break;
    case 7:  field = &g->random_velocity; max = 1; break;
    case 8:  field = &g->velocity_min; min = 1; max = (int32_t)g->velocity_max; break;
    case 9:  field = &g->velocity_max; min = (int32_t)g->velocity_min; break;
    case 10: field = &g->random_decay; max = 1; break;
    case 11: field = &g->decay_min; max = (int32_t)g->decay_max; break;
    case 12: field = &g->decay_max; min = (int32_t)g->decay_min; break;
    case 13: field = &g->random_pan; max = 1; break;
    case 14: field = &g->pan_min; max = (int32_t)g->pan_max; break;
    case 15: field = &g->pan_max; min = (int32_t)g->pan_min; max = 128; break;
    case 16: field = &g->target; max = 2; break;
    case 17: field = &g->mutation; max = 100; break;
    case 18: field = &g->rhythm; max = 1; break;
    case 19: field = &g->hits; max = 64; break;
    case 20: field = &g->rotation; max = 63; break;
    default: return true;
    }
    int32_t value = (int32_t)*field + delta;
    if (value < min) value = min;
    if (value > max) value = max;
    *field = (uint32_t)value;
    return true;
}

bool genie_page_click(GeniePage *p, Engine *e, int track, uint32_t entropy) {
    if (p->intro) { p->intro = false; return true; }  // first click just skips the intro
    uint32_t row = p->focus;
    if (row == 0 || row >= 21) {
        if (row == 22) p->result = e->queued ? (genie_cancel_queue(e), GR_CANCELLING) : GR_NOTHING_QUEUED;
        else if (row == 21) p->result = genie_undo(&p->g, e, track);
        else p->result = genie_generate(&p->g, e, track, entropy);
        p->resultFrames = 0;
        return true;
    }
    p->editing ^= 1u;
    return true;
}

void genie_page_tick(GeniePage *p) {
    if (p->intro && ++p->introFrames >= INTRO_FRAMES) p->intro = false;
    if (p->result && ++p->resultFrames >= RESULT_FRAMES) p->result = GR_NONE;
}

static const char *const LABELS[GENIE_ROWS] = {"GENERATE","QUEUE","SCALE","KEY","LOW NOTE","HIGH NOTE","DENSITY",
    "RANDOM VEL","VEL MIN","VEL MAX","RAND DECAY","DECAY MIN","DECAY MAX","RANDOM PAN","PAN MIN","PAN MAX",
    "TARGET","MUTATION","RHYTHM","HITS","ROTATION","UNDO","CANCEL QUEUE"};

const char *genie_page_label(uint32_t row) { return row < GENIE_ROWS ? LABELS[row] : ""; }

int genie_intro_pixel(int x, int y) {
    if (x < 0 || y < 0 || x >= 128 || y >= 64) return 0;
    return (sm_genie_bitmap[y * 16 + (x >> 3)] >> (7 - (x & 7))) & 1;
}

void genie_page_value(const GeniePage *p, const Engine *e, uint32_t row, char *out, int size) {
    static const char *const roots[12] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    static const char *const timing[3] = {"NOW","PAGE","PATTERN"}, *const onoff[2] = {"OFF","ON"},
        *const target[3] = {"BOTH","RHYTHM","NOTES"};
    const Genie *g = &p->g;
    char note[8];
    out[0] = 0;
    switch (row) {
    case 0:  snprintf(out, size, "%s", e->queued ? "QUEUED" : ""); break;
    case 1:  snprintf(out, size, "%s", timing[g->timing]); break;
    case 2:  snprintf(out, size, "%s", genie_scale_name(g->config.scale)); break;
    case 3:  snprintf(out, size, "%s", roots[g->config.root]); break;
    case 4:  engine_note_name((int)g->config.note_min, note); snprintf(out, size, "%s", note); break;
    case 5:  engine_note_name((int)g->config.note_max, note); snprintf(out, size, "%s", note); break;
    case 6:  snprintf(out, size, "%u%%", (unsigned)g->config.density); break;
    case 7:  snprintf(out, size, "%s", onoff[g->random_velocity]); break;
    case 8:  snprintf(out, size, "%u", (unsigned)g->velocity_min); break;
    case 9:  snprintf(out, size, "%u", (unsigned)g->velocity_max); break;
    case 10: snprintf(out, size, "%s", onoff[g->random_decay]); break;
    case 11: snprintf(out, size, "%u", (unsigned)g->decay_min); break;
    case 12: snprintf(out, size, "%u", (unsigned)g->decay_max); break;
    case 13: snprintf(out, size, "%s", onoff[g->random_pan]); break;
    case 14: snprintf(out, size, "%u", (unsigned)g->pan_min); break;
    case 15: snprintf(out, size, "%u", (unsigned)g->pan_max); break;
    case 16: snprintf(out, size, "%s", target[g->target]); break;
    case 17: snprintf(out, size, "%u%%", (unsigned)g->mutation); break;
    case 18: snprintf(out, size, "%s", g->rhythm ? "EUCLID" : "RANDOM"); break;
    case 19: snprintf(out, size, "%u", (unsigned)g->hits); break;
    case 20: snprintf(out, size, "%u", (unsigned)g->rotation); break;
    default: break;
    }
}
