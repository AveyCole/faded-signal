#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include "rec.h"

s16* g_rec_buf = NULL;
u32  g_rec_cap = 0;
volatile int g_rec_state = REC_IDLE;
volatile u32 g_rec_len = 0;
volatile int g_rec_full = 0;
volatile int g_play_on = 0, g_play_loop = 0;
volatile u32 g_play_pos = 0, g_play_in = 0, g_play_out = 0;

bool rec_init(void) {
	// biggest take buffer we can get, keeping headroom for everything else
	static const int minutes[] = { 6, 5, 4, 3, 2, 1 };
	for (unsigned k = 0; k < sizeof(minutes) / sizeof(minutes[0]); k++) {
		u32 frames = (u32)minutes[k] * 60u * REC_RATE;
		s16* b = (s16*)malloc((size_t)frames * 4);
		if (!b) continue;
		void* headroom = malloc(8 * 1024 * 1024);
		if (!headroom) { free(b); continue; }
		free(headroom);
		g_rec_buf = b; g_rec_cap = frames;
		return true;
	}
	return false;
}

// ---------------------------------------------------------------- audio thread
void rec_audio_block(const s16* out, int n, int barHit) {
	int start = 0;
	if (g_rec_state == REC_ARMED) {
		if (barHit < 0) return;
		g_rec_len = 0; g_rec_full = 0;
		g_rec_state = REC_ON;
		start = barHit;
	}
	if (g_rec_state != REC_ON || !g_rec_buf) return;
	u32 len = g_rec_len, frames = (u32)(n - start);
	if (len + frames > g_rec_cap) {
		frames = g_rec_cap - len;
		g_rec_full = 1;
		g_rec_state = REC_IDLE;
	}
	memcpy(g_rec_buf + len * 2, out + start * 2, frames * 4);
	g_rec_len = len + frames;
}

void rec_audio_play(s16* out, int n) {
	if (!g_play_on || !g_rec_buf) return;
	u32 pos = g_play_pos, in = g_play_in, end = g_play_out;
	if (end > g_rec_len) end = g_rec_len;
	for (int i = 0; i < n; i++) {
		if (pos >= end) {
			if (g_play_loop && end > in) pos = in;
			else { g_play_on = 0; break; }
		}
		for (int c = 0; c < 2; c++) {
			int v = out[i * 2 + c] + g_rec_buf[pos * 2 + c];
			out[i * 2 + c] = (s16)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
		}
		pos++;
	}
	g_play_pos = pos;
}

// ---------------------------------------------------------------- SD worker
static Thread ioTh = NULL;
static volatile bool ioBusy = false;
static volatile int ioResult = IO_NONE;
static volatile float ioProg = 0.0f;
static int ioJobType = 0;
static u32 jobIn, jobOut;
static char jobPath[160];

bool rec_io_busy(void) { return ioBusy; }
float rec_io_progress(void) { return ioProg; }
int rec_io_job(void) { return ioJobType; }

static void put32(u8* p, u32 v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put16(u8* p, u16 v) { p[0] = v; p[1] = v >> 8; }
static u32 get32(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }
static u16 get16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }

static int do_save(void) {
	FILE* f = fopen(jobPath, "wb");
	if (!f) return IO_ERR_OPEN;
	u32 frames = jobOut - jobIn, bytes = frames * 4;
	u8 h[44];
	memcpy(h, "RIFF", 4); put32(h + 4, 36 + bytes); memcpy(h + 8, "WAVEfmt ", 8);
	put32(h + 16, 16); put16(h + 20, 1); put16(h + 22, 2); put32(h + 24, REC_RATE);
	put32(h + 28, REC_RATE * 4); put16(h + 32, 4); put16(h + 34, 16);
	memcpy(h + 36, "data", 4); put32(h + 40, bytes);
	if (fwrite(h, 44, 1, f) != 1) { fclose(f); return IO_ERR_WRITE; }
	const u32 chunk = 32768;   // frames per write (128 KB)
	for (u32 done = 0; done < frames; ) {
		u32 n = frames - done < chunk ? frames - done : chunk;
		if (fwrite(g_rec_buf + (size_t)(jobIn + done) * 2, 4, n, f) != n) { fclose(f); return IO_ERR_WRITE; }
		done += n;
		ioProg = (float)done / frames;
	}
	fclose(f);
	return IO_OK;
}

static int do_load(void) {
	FILE* f = fopen(jobPath, "rb");
	if (!f) return IO_ERR_OPEN;
	u8 h[12];
	if (fread(h, 12, 1, f) != 1 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) { fclose(f); return IO_ERR_FORMAT; }
	int channels = 0, bits = 0;
	u32 dataSize = 0;
	for (;;) {
		u8 ch[8];
		if (fread(ch, 8, 1, f) != 1) { fclose(f); return IO_ERR_FORMAT; }
		u32 sz = get32(ch + 4);
		if (!memcmp(ch, "fmt ", 4)) {
			u8 fmt[16];
			if (sz < 16 || fread(fmt, 16, 1, f) != 1) { fclose(f); return IO_ERR_FORMAT; }
			if (get16(fmt) != 1) { fclose(f); return IO_ERR_FORMAT; }   // PCM only
			channels = get16(fmt + 2); bits = get16(fmt + 14);
			fseek(f, (long)(sz - 16 + (sz & 1)), SEEK_CUR);
		} else if (!memcmp(ch, "data", 4)) {
			dataSize = sz;
			break;
		} else fseek(f, (long)(sz + (sz & 1)), SEEK_CUR);
	}
	if (bits != 16 || (channels != 1 && channels != 2)) { fclose(f); return IO_ERR_FORMAT; }
	u32 frames = dataSize / (channels * 2);
	if (frames > g_rec_cap) frames = g_rec_cap;
	if (channels == 2) {
		const u32 chunk = 32768;
		for (u32 done = 0; done < frames; ) {
			u32 n = frames - done < chunk ? frames - done : chunk;
			n = fread(g_rec_buf + (size_t)done * 2, 4, n, f);
			if (!n) break;
			done += n; g_rec_len = done;
			ioProg = (float)done / frames;
		}
	} else {
		s16 tmp[4096];
		for (u32 done = 0; done < frames; ) {
			u32 n = frames - done < 4096 ? frames - done : 4096;
			n = fread(tmp, 2, n, f);
			if (!n) break;
			for (u32 i = 0; i < n; i++) g_rec_buf[(done + i) * 2] = g_rec_buf[(done + i) * 2 + 1] = tmp[i];
			done += n; g_rec_len = done;
			ioProg = (float)done / frames;
		}
	}
	fclose(f);
	return IO_OK;
}

static void ioMain(void* arg) {
	(void)arg;
	ioResult = (ioJobType == 1) ? do_save() : do_load();
	ioBusy = false;
}

static int start_job(int type) {
	if (ioBusy || ioTh) return IO_ERR_BUSY;
	ioJobType = type; ioProg = 0.0f; ioResult = IO_NONE; ioBusy = true;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	ioTh = threadCreate(ioMain, NULL, 24 * 1024, prio + 1, -2, false);
	if (!ioTh) { ioBusy = false; return IO_ERR_BUSY; }
	return IO_OK;
}

int rec_io_poll(void) {
	if (!ioTh || ioBusy) return IO_NONE;
	threadJoin(ioTh, U64_MAX);
	threadFree(ioTh);
	ioTh = NULL;
	return ioResult;
}

int rec_save_async(u32 in, u32 out, char* nameOut, int nameSize) {
	if (!g_rec_buf || out <= in) return IO_ERR_FORMAT;
	mkdir("sdmc:/3ds", 0777);
	mkdir("sdmc:/3ds/fadedsignal", 0777);
	mkdir(REC_DIR, 0777);
	time_t t = time(NULL);
	struct tm* tm = gmtime(&t);   // the 3DS clock is local time stored as UTC
	char name[80];
	snprintf(name, sizeof(name), "FS_%04d%02d%02d_%02d%02d%02d.wav",
		tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
	snprintf(jobPath, sizeof(jobPath), "%s/%s", REC_DIR, name);
	struct stat st;
	for (int k = 2; stat(jobPath, &st) == 0 && k < 100; k++) {   // never overwrite
		snprintf(name, sizeof(name), "FS_%04d%02d%02d_%02d%02d%02d_%d.wav",
			tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec, k);
		snprintf(jobPath, sizeof(jobPath), "%s/%s", REC_DIR, name);
	}
	if (nameOut) snprintf(nameOut, nameSize, "%s", name);
	jobIn = in; jobOut = out;
	return start_job(1);
}

int rec_load_async(const char* name) {
	snprintf(jobPath, sizeof(jobPath), "%s/%s", REC_DIR, name);
	g_rec_len = 0;
	return start_job(2);
}

int rec_list(char names[][40], u32* frames, int max) {
	DIR* d = opendir(REC_DIR);
	if (!d) return 0;
	int n = 0;
	struct dirent* e;
	while ((e = readdir(d)) && n < max) {
		size_t l = strlen(e->d_name);
		if (l < 5 || l >= 40 || strcasecmp(e->d_name + l - 4, ".wav")) continue;
		snprintf(names[n], 40, "%s", e->d_name);
		char path[160]; struct stat st;
		snprintf(path, sizeof(path), "%s/%s", REC_DIR, e->d_name);
		frames[n] = (stat(path, &st) == 0 && st.st_size > 44) ? (u32)((st.st_size - 44) / 4) : 0;
		n++;
	}
	closedir(d);
	// newest first (names are timestamps)
	for (int i = 1; i < n; i++)
		for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) < 0; j--) {
			char t[40]; memcpy(t, names[j], 40); memcpy(names[j], names[j - 1], 40); memcpy(names[j - 1], t, 40);
			u32 tf = frames[j]; frames[j] = frames[j - 1]; frames[j - 1] = tf;
		}
	return n;
}

bool rec_delete(const char* name) {
	char path[160];
	snprintf(path, sizeof(path), "%s/%s", REC_DIR, name);
	return remove(path) == 0;
}
