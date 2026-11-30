// Wi-Fi MIDI for 3DS homebrew: RTP-MIDI (AppleMIDI), the network MIDI that macOS and iOS have built in and that
// Windows has through rtpMIDI (Tobias Erichsen's free driver). The 3DS is a session listener: it shows up by itself
// (Bonjour, "_apple-midi._udp") in Audio MIDI Setup / rtpMIDI, or it can be added by hand at its IP, port 5004.
// One session at a time. No recovery journal (a note lost on bad Wi-Fi stays lost).
//
// Threads: wm_start makes a network thread. wm_send (the main thread) and wm_send_audio (the audio thread) each
// have their own queue, so either can send without a lock. What arrives is read with wm_poll (the main thread).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define WM_PORT 5004   // the control port; data is on 5005

typedef enum { WM_OFF, WM_NO_WIFI, WM_WAITING, WM_CONNECTED, WM_FAILED } wm_state_t;

bool wm_start(const char *name);      // name: what the computer lists (e.g. "Faded Signal 3DS")
void wm_stop(void);
wm_state_t wm_state(void);
const char *wm_state_text(void);      // "OFF", "NO WI-FI", "WAITING", "CONNECTED", ...
const char *wm_ip(void);              // the 3DS's address ("" if none)
const char *wm_peer(void);
const char *wm_debug(void);           // what has arrived (packets on each port, invitations, MIDI): for the status line            // the connected computer's name ("" if none)

// a 1-3 byte message out (status first): from the main thread / from the audio thread
void wm_send(uint8_t st, uint8_t d1, uint8_t d2);
void wm_send_audio(uint8_t st, uint8_t d1, uint8_t d2);
// from any thread (a lock, held for a moment): for code that sends from more than one
void wm_send_any(uint8_t st, uint8_t d1, uint8_t d2);

// the next message in (true if there was one): msg[0] status, msg[1], msg[2] data. SysEx is skipped.
bool wm_poll(uint8_t msg[3]);
