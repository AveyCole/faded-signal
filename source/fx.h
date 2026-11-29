// Drop-in performance FX on the master bus (Koala / SP-404 style).
#pragma once

enum {
	FX_STUTTER, FX_TAPESTOP, FX_REVERSE,
	FX_LPF, FX_HPF, FX_RADIO,
	FX_LOFI, FX_WARP, FX_VINYL,
	FX_GATE, FX_DUB, FX_WASH,
	FX_COUNT
};

// UI thread writes these; audio thread reads them
extern volatile int   g_fx_on[FX_COUNT];
extern volatile float g_fx_x[FX_COUNT], g_fx_y[FX_COUNT];   // 0..1
extern volatile float g_fx_level[FX_COUNT];                 // audio -> UI: current engage amount

void fx_init(void);
void fx_begin(int frames, float bpm);       // once per audio block
void fx_tick(float* L, float* R);           // per sample, on the final mix

const char* fx_name(int i);
const char* fx_xlabel(int i);
const char* fx_ylabel(int i);
void fx_value_text(int i, int axis, char* out, int size);   // axis 0 = X, 1 = Y
