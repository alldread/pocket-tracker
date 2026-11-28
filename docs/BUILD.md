# Building, packaging and installing Pocket Tracker

Everything below runs from the Mac mini's Terminal. The app's name is a working name; it lives in exactly one place (`PT_NAME` at the top of `src/tracker/Makefile`), so renaming later is one edit plus `make dist-regen`.

## 0. What you need (already set up on the Mac mini)

- **Docker Desktop running.** The Pocket build compiles inside the SDK's `openfpgaos-firmware` container so the compiler is identical to the one the openfpgaOS kernel was built with. The image is already pulled; the first build on a new machine builds it (2 to 3 minutes).
- Optional: Homebrew `riscv64-elf-gcc` (`brew install riscv64-elf-gcc`) for building without Docker (`USE_SDK_CONTAINER=0`).
- `clang` (comes with Xcode command line tools) for the Mac side build.

## 1. Build the Pocket app

```bash
cd openfpgaSDK/src/tracker
make
```

What happens: every `.c` under `src/tracker/` is compiled for the Pocket's RISC-V CPU inside the container, linked into `.obj/tracker/app.elf` (repo root), then the SD card folder tree is staged under `build/pocket/tracker/` (the `.elf` renamed to `tracker.elf`, plus the FPGA bitstream `os25.rbf_r`, `loader.bin`, `os.bin`, `bank.ofsf` and the core configs from `dist/tracker/`).

The last lines show the size and which parts of the app are still the built-in placeholder:

```
   text    data     bss     dec     hex filename
  40440     260   81484  122184   1dd48 .../.obj/tracker/app.elf
  app sources : snd/chorus.c ... trk/song.c
  placeholder : filling pt_app_draw pt_app_init pt_app_render pt_app_tick
```

Without Docker: `make USE_SDK_CONTAINER=0`. If you switch between the two, run `make clean` first (the SDK refuses to mix objects from two compilers).

### 1b. Build against the hardware synth bitstream (ossynth2)

The LEAD track (track 7, instrument 06, kind SYNTH) only sounds on the `ossynth2` bitstream, which carries the FPGA voice engine. That bitstream comes out of its own FPGA run together with its own `os.bin`. The two are a pair: never stage one without the other, and never mix them with `runtime/pocket/`. When the FPGA run lands `ossynth2.rbf_r` and `os.bin` in `~/pocket-tracker-fpga/build/pc-ossynth2/`:

```bash
cd openfpgaSDK/src/tracker
make PT_BITSTREAM=ossynth2 RUNTIME_SET=$HOME/pocket-tracker-fpga/build/pc-ossynth2
make copy PT_BITSTREAM=ossynth2 RUNTIME_SET=$HOME/pocket-tracker-fpga/build/pc-ossynth2   # then onto the card
```

What changes: the staged `build/pocket/tracker/` gets `ossynth2.rbf_r` and that folder's `os.bin` (plus its `loader.bin` if it has one, otherwise the usual one), and the staged `core.json` is rewritten to boot `ossynth2.rbf_r`. `dist/` and `runtime/pocket/` are untouched, so a plain `make` goes straight back to `os25` with its own `os.bin`. The build stops with an error if either file is missing from the folder. The same works for any other bitstream from another run (`PT_BITSTREAM=<name> RUNTIME_SET=<folder holding <name>.rbf_r and os.bin>`).

On boot the log says `hw synth ready` (on os25 it says `[synth] no hardware voice engine on this bitstream, SYNTH is silent`, the LEAD track stays quiet and everything else plays).

`ossynth2` is os25 without the GPU (and without the Analogizer), plus link MIDI and the synth. The tracker draws with the CPU into the framebuffer and uses the scanout palette, the hardware mixer (hardware keys, samples) and the PCM stream, all of which `ossynth2` keeps, so nothing else in the app changes.

## 2. Build and test on the Mac (no Pocket needed)

```bash
make host     # builds build/tracker-host
make test     # renders 2 s of audio + frames with a scripted button sequence, checks the result
```

`make test` writes `build/test/out.wav` (open it in QuickTime to hear it), `build/test/frames/frame_*.ppm` (screenshots at 320x240) and `build/test/saves/`. It fails if the audio is silent or the file is the wrong length.

Render your own:

```bash
./build/tracker-host --seconds 8 --wav out.wav --frames shots --every 60 --script ../../tools/pt/test-buttons.txt
sips -s format png shots/frame_00000.ppm --out shot.png     # turn a frame into a PNG
```

The script file is one event per line: `<ms> press A`, `<ms> release A`, `<ms> key 2c` (keyboard HID usage in hex). Buttons: UP DOWN LEFT RIGHT A B X Y L1 R1 SELECT START.

## 3. Make the zip for sharing or installing

```bash
make package
```

Result: `releases/pocket/tracker-v0.1.0.zip` (repo root). It holds `Cores/`, `Assets/`, `Platforms/` and an `INSTALL.txt`. Anyone can unzip it onto the root of a Pocket SD card.

## 4. Put it on the SD card

Plug the Pocket's SD card into the Mac (it mounts as `/Volumes/Pocket`). Then:

```bash
make copy
```

`make copy` always prints the list of files it is about to copy, then refuses unless `/Volumes/Pocket` exists and already has `Cores/` and `Assets/` folders (so it never writes to a random disk). If your card mounts under another name: `make copy SD_PATH=/Volumes/MyCard`. Eject the card, put it in the Pocket, and the core shows up under "Pocket Tracker" (platform `tracker`, core `Ryan.tracker`).

Alternative without `make copy`: unzip `releases/pocket/tracker-v0.1.0.zip` onto the card root and merge folders when asked.

## 5. Everything else

| Command | What it does |
|---|---|
| `make status` | which `pt_app_*` calls are still the placeholder |
| `make dist-regen` | rebuild `dist/tracker/` core configs after renaming (`PT_NAME`, `PT_VERSION`, `PT_AUTHOR` in the Makefile) |
| `make PLACEHOLDER=0` | build without the placeholder (the app layer must define all four `pt_app_*`) |
| `make debug` | UART push + console stream (needs a Pocket DevKey, not plain hardware) |
| `make clean` | remove objects, the staged tree and the host build |

## Known breakages on macOS (do not fight them)

- `scripts/customize.sh` (`make core` at the repo root) fails because its `sed` uses `/` as the delimiter and path values contain `/`. We scaffolded `src/tracker/` and `dist/tracker/` by hand; `make dist` in `src/tracker/` fills the SDK templates itself with `|` as the delimiter.
- The SDK's own desktop build (`make test` at the repo root, SDL2) fails because `src/sdk/of_init.c` includes Linux only `sys/auxv.h`. Our `make test` in `src/tracker/` is a separate plain clang build that does not use the SDL layer at all.
- Apple's `make` is GNU Make 3.81; the `src/tracker/Makefile` avoids newer features on purpose.

## Where things land

| Path (repo root) | What |
|---|---|
| `.obj/tracker/app.elf` | the compiled Pocket app |
| `build/pocket/tracker/` | staged SD card tree |
| `releases/pocket/tracker-v<ver>.zip` | the distributable |
| `dist/tracker/` | core configs (generated, committed) |
| `src/tracker/build/tracker-host` | the Mac test binary |
| `src/tracker/build/test/` | output of `make test` |
