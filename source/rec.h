// Tape recorder: records the master output into RAM, edits it, saves/loads WAV on SD.
#pragma once
#include <3ds/types.h>
#include <stdbool.h>

#define REC_RATE 32000
#define REC_DIR  "sdmc:/3ds/fadedsignal/recordings"

enum { REC_IDLE, REC_ARMED, REC_ON };

extern s16* g_rec_buf;              // interleaved stereo
extern u32  g_rec_cap;              // capacity in frames
extern volatile int g_rec_state;
extern volatile u32 g_rec_len;      // frames recorded / loaded
extern volatile int g_rec_full;     // set when the buffer filled up
extern volatile int g_play_on, g_play_loop;
extern volatile u32 g_play_pos, g_play_in, g_play_out;

bool rec_init(void);                                   // allocate the take buffer
void rec_audio_block(const s16* out, int n, int barHit); // audio thread: capture a rendered block
void rec_audio_play(s16* out, int n);                  // audio thread: mix take playback in

// SD jobs run on a worker thread
enum { IO_NONE, IO_OK, IO_ERR_OPEN, IO_ERR_WRITE, IO_ERR_FORMAT, IO_ERR_BUSY };
int  rec_save_async(u32 in, u32 out, char* nameOut, int nameSize);
int  rec_load_async(const char* name);
bool rec_io_busy(void);
float rec_io_progress(void);
int  rec_io_poll(void);                  // returns the finished job's IO_* code once, else IO_NONE
int  rec_io_job(void);                   // 1 = save, 2 = load (last job)
int  rec_list(char names[][40], u32* frames, int max);   // newest first
bool rec_delete(const char* name);
