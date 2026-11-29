// Genie page: the Supermodel REDUX page_genie44 screen and controls, driven by 3DS buttons.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "genie.h"

typedef struct {
    Genie g;
    uint32_t focus, editing;
    bool intro;
    uint32_t introFrames;
    int result;
    uint32_t resultFrames;
} GeniePage;

enum { GK_TURN, GK_CLICK, GK_BACK };

void genie_page_init(GeniePage *p);
void genie_page_open(GeniePage *p);
// Returns false when BACK leaves the page.
bool genie_page_turn(GeniePage *p, int32_t delta);
bool genie_page_click(GeniePage *p, Engine *e, int track, uint32_t entropy);
bool genie_page_back(GeniePage *p);
void genie_page_tick(GeniePage *p);           // once per frame (60 fps)
// Label and value text for one menu row (value is "" for action rows).
const char *genie_page_label(uint32_t row);
void genie_page_value(const GeniePage *p, const Engine *e, uint32_t row, char *out, int size);
// Intro bitmap: 128x64, 1 bit per pixel, row-major, MSB first (from Supermodel REDUX).
int genie_intro_pixel(int x, int y);
