# Faded Signal

[Support on Ko-fi](https://ko-fi.com/aveycole) | [Buy Me a Coffee](https://buymeacoffee.com/aveycole)

A hazy, tape-worn polysynth with a groovebox, for the New 3DS / New 2DS XL. It's inspired by
the warped-cassette, Juno-chorus sound of 90s Scottish electronica.

Four tabs on the bottom screen, plus a **REC** button at the end of the tab strip that works from any of them:
- **HEX**: the playable synth.
- **GROOVE**: a 6-track step sequencer with Sequence Genie, based on Groovebox 3DS. Its HEX
  and CHORD tracks play the HEX synth, so they use whatever patch you've set on the HEX tab.
- **FX**: 12 drop-in performance effects on the whole mix, in the style of Koala and the SP-404.
- **TAPE**: record what you hear, then trim, edit, play back and save it as WAV.

Everything goes through the same chorus, echo, reverb, AGE and tape-wobble chain. The
groove keeps playing when you switch to the HEX tab, so you can play over it. Latched FX
stay on across all tabs.

## New in 2.0: the FM-1 version's features
- **Sounds:** the FM (2-operator) and DX (six operators, Legowelt's magic DX7 cart) engines, 95 presets in all.
  On the HEX tab, an FM sound's WAVE is its ratio and ENV its FM depth; a DX sound's WAVE picks the patch.
- **FM track:** a 7th GROOVE track. HEX, CHORD and FM can each play their own sound (SOUND column).
- **15 kits,** including a **user kit**: put `KICK.wav`, `SNARE.wav`, `METAL.wav`, `PERC.wav` (and optionally `name.txt`) in
  `sd:/3ds/fadedsignal/kit/`.
- **Step settings:** CHANCE (1-99 %, or A:B loop conditions up to 8:8), VELO, NUDGE and RATCH on a held step;
  each track's own CHANCE and SPEED (2X to 1/8). D-pad left/right goes past PAN to the second page of columns.
- **Patterns A-D** with CHAIN and REPEAT: `< PAT A >` on GROOVE, or the MASTER row. A change waits for the pattern's end.
- **SONGS:** hold SELECT on GROOVE. 8 slots, each with the sound, key, scale and all four patterns.
- **Wi-Fi MIDI** (MASTER row, second page): RTP-MIDI, as macOS / iOS have built in and Windows has with rtpMIDI.
  The 3DS shows up as "Faded Signal 3DS" (or add its IP, port 5004). MIDI in plays the keys; your keys and each track
  (MIDI column, drums with their own NOTE) go out on their channels; MIDI clock goes out while the groove plays.

## Install
- **CIA:** copy `FadedSignal.cia` to your SD card and install it with FBI. It appears on the
  HOME Menu.
- **3DSX:** copy `FadedSignal.3dsx` to `sd:/3ds/` and start it from the Homebrew Launcher.
- **QR code:** in FBI, choose **Remote Install → Scan QR Code** and scan this. FBI downloads the CIA from the
  latest release and installs it (the 3DS needs Wi-Fi).

  <img src="docs/qr.png" width="200" alt="QR code: the latest FadedSignal.cia">

You need the DSP firmware dump at `sd:/3ds/dspfirm.cdc`. If you don't have it, run **DSP1** once.

**Quit:** SELECT + START, from any tab.

## HEX tab
| Input | Action |
|---|---|
| D-Pad ↓ ← ↑ → | Scale degrees 1–4 |
| B Y X A | Scale degrees 5–8 |
| L / R | Octave down / up |
| ZL (hold) | Sustain pedal |
| ZR | Chord mode (each button plays a 1-3-5-7-9 chord with a low root) |
| SELECT | The synth's own simple boom-bap loop |
| START | Go to the GROOVE tab |
| Circle Pad ←→ / ↑↓ | Pitch bend ±2 semitones / filter sweep (works on both tabs) |
| Touch | Sliders, the < PRESET >, < SCALE > and KEY buttons (tap the left or right half), BEAT, SEQ REC / UNDO, and a two-octave keyboard |

**Scales (18):** Dorian, Aeolian, Ionian, Lydian, Mixolydian, Phrygian, Locrian, Harmonic
Minor, Melodic Minor, Phrygian Dominant, Lydian Dominant, Hungarian Minor, Major Pentatonic,
Minor Pentatonic, Blues, Hirajoshi, In Sen, Whole Tone.

**Sliders:** WAVE, DETUNE, CUTOFF, RESO, ENV, ATTACK, RELEASE, WOBBLE (tape wow and flutter),
AGE (crush, hiss and crackle), SPACE (echo and reverb).

### SEQ REC: record live play into the groove
Tap **SEQ REC** on the HEX tab (it starts the groove if it's stopped) and play along. While it's on,
the top screen shows the HEX and CHORD lanes of the page you're playing over.
- **One note** goes to the **HEX** track, on the nearest step.
- **Notes struck together** go to the **CHORD** track as a *played chord*. That's CHORDS mode (ZR),
  or several buttons pressed at once. It stores the exact voicing you played (up to 6 notes; the
  lowest is the step's PITCH), and the sequencer shows SHAPE = PLAYED. Changing that step's
  PITCH transposes the whole voicing, and setting a SHAPE lock turns it back into a SHAPE chord.
- **How long you hold** it becomes the note's LEN.
- It **overdubs**: only the steps you play on change. Recording allows for the audio
  delay, so notes land where you heard them.
- **UNDO** puts HEX and CHORD back to how they were when you last turned SEQ REC on.

Save with SELECT on the GROOVE tab as usual. Older saves load and convert automatically.

## GROOVE tab
Tracks: KICK, SNARE, METAL, PERC, **HEX**, **CHORD**.

- **HEX:** plays synth notes. PITCH = note, **LEN** = how many steps the note is held (1 up to
  the whole pattern, 64), DECAY = release tail after the note ends (64 = the patch's own),
  COLOR = filter brightness, SHAPE = attack (64 = the patch's own). Notes can overlap.
- **CHORD:** plays chords on the HEX synth, with the same LEN and DECAY. SHAPE picks MAJ, MIN, MAJ7, MIN7, DOM7, SUS2, SUS4,
  MIN9 or **IN KEY**. IN KEY snaps PITCH to the HEX tab's scale and key, then builds a 1-3-5-7
  chord with a low root. Change the scale or key and those chords follow.

**LEN column:** the 7th column on the top screen, for HEX and CHORD. With nothing held, L/R
sets the length that new notes get (default 2 steps for HEX, 8 for CHORD). Holding a step sets
that note's length. Lengths also show as tails in the step grid.

**Drum kits:** change the kit with **< kit >** in the GROOVE header, or KIT on the MASTER row of the
top screen. A kit loads its own KICK/SNARE/METAL/PERC sounds and its own drum-bus character
(low-pass, bit depth, saturation, and a little random pitch drift per hit):
- **Dusty MPC:** 12-bit boom bap, rolled off around 5.5 kHz.
- **Tape 808:** long, low, boomy kick, soft noisy snare, wobblier pitch.
- **Lo-Fi Rim:** rimshot snare, shaker and woodblock, 9-bit with reduced sample rate, dark.
- **Muffled:** heavily driven break, filtered down to about 2.4 kHz, like it's playing through a wall.
- **Field Rec:** soft thumps, brushy snare, airy noise, the most pitch drift.
- **Clean:** the original Groovebox sounds.

Changing kit replaces the four drum tracks' base parameters. Step locks stay.

**Pages:** patterns can be 16, 32, 48 or 64 steps (1–4 pages of 16). The bar along the bottom has:
- **1 2 3 4**: view a page. Tapping a **+** page extends the pattern to that page and copies the
  last page into it, so you can vary it rather than start from scratch.
- **< 32 >**: shorten (left half) or lengthen (right half) the pattern.
- **FOLLOW**: the view turns pages with the playhead. Picking a page by hand turns this off.
- **ROLL / STEPS**: switch between the step grid and the piano roll.

**Piano roll** (HEX or CHORD; tap **< HEX >** in the header to switch):
- Rows are 24 semitones, and rows in the HEX tab's scale and key are tinted. The keyboard on the
  left plays the pitch while you touch it.
- Tap an empty cell to place a note (it gets the default LEN). Tap a note's start to remove it.
- Drag a note **sideways** to set its length, and **up/down** to change its pitch. To stretch a
  note past the page edge, hold it and press **ZL/ZR**: that works up to the end of the
  pattern, and the note carries on across the following pages.
- CHORD notes show their chord tones as faded ghosts, including IN KEY chords.
- Hold a note + L/R to lock other parameters on it, as in the step grid.
- D-pad ↑↓ scrolls the pitch range.

| Control | Action |
|---|---|
| Tap a step | Toggle it |
| Hold a step + L/R | Lock the selected parameter on that step |
| B + tap a step | Clear that step's locks |
| Tap a track name | Select the track |
| D-pad up/down | Select track (last row = MASTER: tempo, swing, volume, drum kit) |
| D-pad left/right | Select parameter |
| L / R | Change value (hold to repeat) |
| A | Play / stop |
| Y | Hear the selected track |
| X | Mute / unmute |
| ZL / ZR | Tempo down / up. While holding a HEX/CHORD step: that note's length -/+ |
| SELECT | Save the pattern (`sd:/3ds/fadedsignal/groove.gbx`, loaded on start; saves from earlier versions won't load) |
| START | Sequence Genie |

**Sequence Genie** works as it does in Groovebox: A to enter or run, X generate, Y undo, B back,
L/R ±10, START back to the sequencer. On HEX and CHORD it writes notes as PITCH locks.

## Build
Requires devkitPro with `3ds-dev` (libctru, citro2d). Run `make` in this folder.
To build the CIA, run `build-cia.bat`. It needs `makerom.exe` and `bannertool.exe` in `tools\`.

## Credits
- Groove engine and Sequence Genie from Groovebox 3DS. The Genie was ported from Supermodel REDUX.
- Scale masks: Braids scale table, Copyright 2015 Emilie Gillet, MIT licence.

## FX tab
Hold a pad, or its button, to drop the effect onto the whole mix. Let go and it drops out.
Several can run at once. **LATCH** makes pads and buttons toggle instead, and latched FX keep
running when you switch tabs. **ALL OFF** (or START) clears everything.

The **XY pad** on the right shapes the focused FX (the last one you touched or pressed). The
**Circle Pad** does the same while you're on the FX tab, so you can hold a button and steer it
at the same time. Timed values sync to the groove's tempo while it's playing, otherwise to the
HEX tab's BPM.

| Pad | Button | Effect | X | Y |
|---|---|---|---|---|
| STUTTER | A | Repeats the last slice (beat repeat) | Division 1/4 to 1/64 | Gate length |
| TAPE STOP | B | Slows the mix to a halt | Stop time | Floor (0 = full stop) |
| REVERSE | X | Plays the last stretch backwards, looping | 1/8 to 1 bar | Speed |
| LOW PASS | Y | Resonant low-pass | Cutoff | Resonance |
| HIGH PASS | D-Pad ↑ | Resonant high-pass | Cutoff | Resonance |
| RADIO | D-Pad ↓ | Narrow, mostly mono band with drive | Tune | Drive |
| LO-FI | D-Pad ← | Sample-rate and bit crush | Rate | Bits |
| WARP | D-Pad → | Deep tape wow | Depth | Speed |
| VINYL | L | Dull top end, crackle and hiss | Dust | Tone |
| GATE | R | Tempo-synced chopper | 1/4 to 1/32 | Depth |
| DUB DELAY | ZL | Throw into a ping-pong echo; the tail rings on | 1/16 to 1/4 dotted | Feedback |
| WASH | ZR | Throw into a big reverb; the tail rings on | Tone | Size |

Buffer effects (STUTTER, TAPE STOP, REVERSE) play from a 4-second recording of the mix.
## TAPE tab and recording
**REC** (top-right of the tab strip, on every page) starts and stops recording. It records
exactly what you hear, after the FX, into memory: up to 6 minutes, or less if memory is short
(the TAPE screen shows the maximum). The top screen shows a blinking REC timer on the other tabs.

- **AUTO** (on by default): every take is written to the SD card the moment you stop, so a
  take can't be lost.
- **SYNC**: REC arms instead and starts recording exactly on the groove's next step 1. If the
  groove isn't playing, SYNC starts it.
- **PLAY / LOOP**: play the take back between IN and OUT. Playback isn't recorded.

**Waveform:** drag the teal **IN** flag (top-left) and **OUT** flag (bottom-right) to trim. Tap
anywhere else to move the playhead. L / R set IN / OUT at the playhead.

**Edits** act on the IN–OUT region:
- **CROP**: keep only IN–OUT.
- **NORM**: normalize to full level.
- **FADE**: fade in and out at each end (up to 1 s each).
- **REVERSE**: flip the region.
- **SAVE**: write the IN–OUT region as a new file. Saves never overwrite anything.

**Files:** recordings are saved to `sd:/3ds/fadedsignal/recordings/FS_YYYYMMDD_HHMMSS.wav`.
- Tap a file to select it, and tap it again (or LOAD, or START) to load it back for more editing.
- DEL needs a second tap to confirm.
- Any 16-bit PCM WAV can be loaded, mono or stereo.

**Format:** 16-bit stereo PCM WAV at 32 kHz, exactly what the 3DS plays, so there's no resampling
or quality loss on the way out. It opens in any DAW, Koala, an SP-404 or a phone. SD writes
happen on a background thread, so the audio never stutters while saving.

| Button (TAPE tab) | Action |
|---|---|
| X | Record / stop |
| A | Play / stop |
| Y | Save |
| L / R | Set IN / OUT at the playhead |
| D-Pad ↑↓ | Select a file |
| START | Load the selected file |

## Support
<p align="center">
  <img src="assets/cheddar-butt.jpg" width="260" alt="Gray and white cat yawning among dry oak leaves"><br>
  <em>Cheddar Butt</em>
</p>
<p align="center">
  <a href="https://ko-fi.com/aveycole">Support on Ko-fi</a> | <a href="https://buymeacoffee.com/aveycole">Buy Me a Coffee</a>
</p>