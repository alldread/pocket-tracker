# HAL contract: `src/tracker/hal/pt_hal.h`

This is the integration contract between the hardware shell (`src/tracker/hal/`, `src/tracker/main.c`) and the app layer (`src/tracker/trk/`, `src/tracker/snd/`, `src/tracker/ui/`). The app layer includes exactly ONE header for hardware: `#include "hal/pt_hal.h"` (the Makefile adds `src/tracker` to the include path, so `#include "hal/pt_hal.h"` works from any subfolder). Never include `of_*.h` outside `hal/`.

The header is frozen as written below. If you need something more, add a wrapper in your own folder on top of these calls; do not edit `pt_hal.h`.

```c
/* src/tracker/hal/pt_hal.h: the only header the app layer includes for hardware. */
#define PT_RATE   48000
#define PT_BLOCK  64        /* frames per pt_app_render call */
#define PT_W      320
#define PT_H      240
#define PT_SAVE_SLOTS 10
#define PT_SAVE_BYTES (256*1024)
typedef struct { uint32_t held, pressed, released; } pt_buttons_t;  /* OF_BTN_* bit layout: UP=1<<0 DOWN=1<<1 LEFT=1<<2 RIGHT=1<<3 A=1<<4 B=1<<5 X=1<<6 Y=1<<7 L1=1<<8 R1=1<<9 SELECT=1<<14 START=1<<15 */
typedef struct { int docked; uint32_t keys[8]; uint32_t keys_pressed[8]; } pt_keyboard_t; /* USB HID usage bitmaps */
/* The app layer implements these (trk/ + snd/ own them): */
void pt_app_init(void);
void pt_app_render(int16_t *lr, int frames);           /* audio context; interleaved stereo; frames == PT_BLOCK */
void pt_app_tick(const pt_buttons_t *b, const pt_keyboard_t *k, uint32_t ms);  /* 60 Hz, main loop */
void pt_app_draw(uint8_t *fb, uint16_t *palette_rgb565);   /* 320x240 indexed, 256-entry palette */
int  pt_app_drawn(void);   /* optional: 0 when the last pt_app_draw left fb untouched (the HAL then skips the present) */
/* The HAL provides these: */
uint32_t pt_hal_us(void);
int  pt_hal_save(int slot, const void *data, int len);   /* 0 ok */
int  pt_hal_load(int slot, void *data, int len);         /* bytes read or <0 */
int  pt_hal_data_file(int which, void **ptr, int *len);  /* data slots 4..6 mapped in instance.json, read whole file */
/* Hardware sample mixer (32 voices). On host: software mixer mixed into pt_app_render's output by the HAL after the app's own audio. */
int  pt_hal_mix_alloc(int bytes, void **ptr);           /* sample pool memory */
int  pt_hal_mix_play(const int16_t *pcm, int samples, int rate_hz, int vol255, int pan0_255, int loop_start, int loop_end); /* loop_end<=0: one shot; returns voice or -1 */
void pt_hal_mix_set(int voice, int rate_hz, int vol_l255, int vol_r255);
void pt_hal_mix_stop(int voice);
int  pt_hal_mix_active(int voice);
void pt_hal_log(const char *fmt, ...);                   /* UART/console on Pocket, stderr on host */
```

The header also provides the button bit names as macros so you never spell numbers:
`PT_BTN_UP PT_BTN_DOWN PT_BTN_LEFT PT_BTN_RIGHT PT_BTN_A PT_BTN_B PT_BTN_X PT_BTN_Y PT_BTN_L1 PT_BTN_R1 PT_BTN_SELECT PT_BTN_START` (same values as the comment above).

## Who implements what

| Symbol | Owner | Where |
|---|---|---|
| `pt_app_init`, `pt_app_tick`, `pt_app_draw` | trk/ + ui/ | one definition total, anywhere under `src/tracker/trk/` or `src/tracker/ui/` |
| `pt_app_render` | snd/ (called from trk/ if you prefer, but exactly one definition) | `src/tracker/snd/` |
| `pt_hal_*` | hal/ | `src/tracker/hal/pt_hal_pocket.c` (Pocket) and `src/tracker/hal/pt_hal_host.c` (Mac) |
| `main()` | hal/ owner | `src/tracker/main.c` (Pocket entry; host entry lives in `pt_hal_host.c`) |

The Makefile compiles every `.c` under `src/tracker/**` recursively. Drop files in your folder and they link. Do not add a `main()` and do not define any `pt_app_*` symbol twice. `main.c` ships a placeholder app (test tone, coloured grid, mixer blip) whose four `pt_app_*` functions are **weak** symbols compiled by default (`PT_PLACEHOLDER`), so the build keeps linking while the app layer is partial: the moment you define a real (strong) `pt_app_render` or `pt_app_tick`, yours wins. `make status` prints which `pt_app_*` the placeholder is still filling. `make PLACEHOLDER=0` drops the placeholder entirely (then all four must exist).

## Timing and threading rules

- `pt_app_render(lr, frames)` runs in **audio context**: treat it as an interrupt. No `malloc`, no file I/O, no `pt_hal_log`, no `pt_hal_save/load`, no `pt_hal_data_file`. Keep it short (budget: well under 64 frames at 48 kHz = 1.33 ms, and remember the CPU is a 100 MHz RISC-V). `frames` is always `PT_BLOCK` (64). Write exactly `frames * 2` int16 values, interleaved L R L R, and fully overwrite the buffer (the HAL does not zero it first). Do not call it yourself; the HAL calls it. (Implementation note, may change: on the Pocket today the HAL pumps it from the main loop between frames, keeping about 43 ms queued in the OS audio ring, because the kernel's timer ISR may not make OS calls. On the host it runs in simulated time. Either way the rules above are the contract.)
- `pt_app_tick(b, k, ms)` runs at 60 Hz from the main loop. `ms` is milliseconds since init (wraps after 49 days). `b->held` is the current state, `b->pressed` / `b->released` are edges since the last tick. Shared state between tick and render must be lock free: use single writer variables, `volatile` flags, or a ring buffer. Never block in tick waiting for render.
- `pt_app_draw(fb, palette)` runs right after each tick, in the main loop. `fb` is `PT_W * PT_H` bytes (row major, `fb[y*PT_W + x]`), one palette index per pixel. `palette` is 256 `uint16_t` in RGB565 (`(r>>3)<<11 | (g>>2)<<5 | (b>>3)`). You own both buffers' contents between calls; they persist (the HAL does not clear them) so you may redraw only what changed. The HAL presents the frame after draw returns.
- `pt_app_drawn()` (optional, 2026-10-21) returns 0 when the last `pt_app_draw` changed nothing. The Pocket then skips the present (a 76.8 KB copy and a flip) and keeps the 60 Hz pace on the display's vblank counter, pumping audio while it waits; on a kernel without the counter (no vblank within 20 ms) it presents every frame as before. Without the function every frame is presented. On the PROJECT view the Pocket adds a frame line (`pt_hal_diag_frame`): MAX (the highest 1 s audio load since Start), DROPS (pumps that found the audio ring under one block, an audible gap) and the share of wall time in DRAW, COPY (present) and IDLE (waiting for the display); the app calls `pt_hal_diag_reset()` (weak, a no-op on the host) when playback starts.
- `pt_hal_mix_*` may be called from either tick or render. `pt_hal_mix_alloc` only from init or tick (never render).

## Keyboard

`k->docked` is 1 when a USB keyboard is present through the Dock. `keys[8]` is a 256 bit bitmap of USB HID usage codes currently down (bit `n` = `keys[n>>5] & (1u<<(n&31))`), `keys_pressed[8]` the ones that went down since the last tick. HID usages: A=0x04 ... Z=0x1D, 1=0x1E ... 0=0x27, Enter=0x28, Esc=0x29, Backspace=0x2A, Tab=0x2B, Space=0x2C, arrows Right=0x4F Left=0x50 Down=0x51 Up=0x52, F1=0x3A. When not docked both bitmaps are all zero.

## Saves

`pt_hal_save(slot, data, len)` writes `len` bytes (up to `PT_SAVE_BYTES`) to save slot `slot` (0..`PT_SAVE_SLOTS`-1), returns 0 on success. `pt_hal_load` returns the number of bytes read or a negative value on error. **Put a magic number and a version at the start of your save data**: on the Pocket a never-written slot can still read back as 256 KB of zeros (the APF slot has a fixed size), so "bytes read > 0" does not mean "a save exists". Call them from `pt_app_init` or `pt_app_tick` only. On the Pocket a slot is the file `tracker_<slot>.sav` (data slots 10..19 in `instance.json`); on the host it is `saves/slot<slot>.sav` under the current directory (`--save-dir` changes it).

## Data files

`pt_hal_data_file(which, &ptr, &len)` with `which` 0..2 maps to instance.json data slots 4..6 (up to 3 user supplied files, for example a sample pack or a song). It reads the whole file into memory the HAL owns and returns 0 on success, or a negative value when the slot is empty or unreadable. The pointer stays valid until the next call with the same `which`. Call it only from `pt_app_init` or `pt_app_tick`.

## Hardware mixer

32 voices, 16 bit mono PCM. `pt_hal_mix_alloc(bytes, &ptr)` hands out memory from the sample pool (8 MB on the Pocket); copy your PCM there before playing it, because the hardware voices read from the pool, not from ordinary heap. On the host `pt_hal_mix_alloc` is plain `malloc`. Returns 0 ok, negative when out of pool memory. There is no free; allocate at init or on song load.

`pt_hal_mix_play(pcm, samples, rate_hz, vol255, pan0_255, loop_start, loop_end)` starts a voice playing `samples` 16 bit frames from `pcm` (which must be inside pool memory on the Pocket), at `rate_hz` output rate (the hardware resamples to 48 kHz with linear interpolation), with volume 0..255 and pan 0 (hard left) .. 128 (centre) .. 255 (hard right). Pan law (identical on both backends): centre plays full volume on both sides; moving towards one side only reduces the other side, linearly (`vol_l = vol * min(255, (255-pan)*2) / 255`, `vol_r = vol * min(255, pan*2) / 255`). Priority is 0 on the hardware, so a new voice never steals a playing one. If `loop_end > 0` the voice loops `[loop_start, loop_end)` forever until stopped; otherwise it plays once and goes idle. Returns the voice number (0..31) or -1 when all voices are busy. `pt_hal_mix_set(voice, rate_hz, vol_l255, vol_r255)` changes rate and per side volume live (pass `rate_hz <= 0` to keep the current rate). `pt_hal_mix_stop(voice)` silences it. `pt_hal_mix_active(voice)` returns 1 while it is playing.

Host behaviour: the same 32 voice model is simulated in software with linear interpolation, volume 0..255 and pan, and the HAL adds the mixer output to the buffer `pt_app_render` filled, so a host render matches what the Pocket plays. Clipping is saturating.

## Logging

`pt_hal_log(fmt, ...)` is printf style, adds its own newline. Pocket: UART console (visible with `make debug` and a DevKey) and otherwise harmless. Host: stderr. Never call it from `pt_app_render`.

## Host CLI (what `make test` runs)

```
build/tracker-host --seconds 8 --wav out.wav --frames out_dir --script buttons.txt
```

- `--seconds N` renders N seconds of audio (default 4) by calling `pt_app_render` in PT_BLOCK chunks while ticking `pt_app_tick` / `pt_app_draw` at exactly 60 Hz in simulated time.
- `--wav path` writes a 48 kHz 16 bit stereo WAV.
- `--frames dir` writes one `frame_NNNNN.ppm` per 60 Hz tick (P6 binary PPM, 320x240). Add `--every N` to keep only every Nth frame (default 60, so one per simulated second). Convert with `sips -s format png frame_00000.ppm --out frame.png` if you want a PNG.
- `--script path`: text file, one event per line: `<ms> press <BTN>` or `<ms> release <BTN>` where BTN is UP DOWN LEFT RIGHT A B X Y L1 R1 SELECT START (case insensitive). Also `<ms> key <hex usage>` and `<ms> keyup <hex usage>` to simulate a docked keyboard (any key event sets docked=1).
- `--save-dir path` where host save slots live (default `saves/`).
- `--data N path` supplies the file for data slot N (0..2).
- `--expect-sound` exits 1 if the whole render peaks below 100 (what `make test` uses). `--quiet` drops the summary line.

Exit code 0 on success. The binary prints a one line summary to stderr (`rendered 384000 frames (8.00 s), peak L 23184 R 20110, 480 ticks, 8 frames written, wav out.wav`). `pt_hal_us()` on the host is simulated time derived from the audio clock, so renders are deterministic.
