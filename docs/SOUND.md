# SOUND.md: the sound engines (`src/tracker/snd/`)

Everything the tracker hears comes from `src/tracker/snd/`. This page says what each engine is, where
it came from, what its knobs do, what it costs, and what was given up to fit a 100 MHz RISC-V.

Rules the folder lives by: plain C99, float only (no `double`, every libm call is the `f` kind), no
`malloc` and no OS calls in the render path, builds with clang on the Mac and with
`riscv64-elf-gcc -march=rv32imafc -mabi=ilp32f -O2 -nostdinc -isystem src/sdk/musl/include` with zero
warnings under `-Wall -Wextra -Wdouble-promotion`. `src/tracker/tests/run_snd.sh` checks both.

## The contract the tracker calls (`snd/pt_snd.h`, `trk/track_kinds.h`)

| call | what it does |
|---|---|
| `pt_snd_init()` | **call from `pt_app_init`**: builds the engines, reads the two data files, bakes the hardware keys bank into the mixer pool, logs one line. Before it runs every other call is a no-op and `pt_snd_render` writes silence (the audio context may not read files, allocate or log, so render never initialises on its own). |
| `pt_snd_render(lr, frames)` | renders `frames` interleaved stereo int16 frames, any count (1..64 from the sequencer, 64 from the HAL); it loops in 64 frame blocks internally. Fully overwrites the buffer. |
| `pt_snd_note_on(kind, inst, note, vel, track)` | kind = `PT_KIND_DRUM / BASS / KEYS / SAMPLE` (SYNTH and MIDI_OUT are stubs: silent). `inst` picks the pad / parameter set / kit sample, `note` MIDI, `vel` 1..127, `track` 0..15. A track holds one note: a new note on the same track releases the old one first (so the bass retriggers and glides). |
| `pt_snd_note_off(track)` | releases whatever the track holds. |
| `pt_snd_param(kind, inst, param, value)` | `param` 0..15 is a knob of instrument `inst` with `value` 0..255 (0x80 = stock middle). `PT_PARAM_PITCH` (1/256 semitone, signed), `PT_PARAM_VOLUME` (0..127), `PT_PARAM_PAN` (-64..63), `PT_PARAM_TRACK_VOL` (0..255, the MIXER fader and VT1..VT8: E0 = unity, FF = +1.1 dB) and `PT_PARAM_MUTE` take **`inst` as the track number** (the prototype has no track argument). The fader rides drum hits and CPU keys notes from their next note, the bass bus at once, and the hardware voices (samples, hardware keys, synth) at once. |
| `pt_snd_fx_throw(id, on)` | `PT_FX_FILTER_SWEEP / TAPE_STOP / STUTTER / REVERB_WASH / DELAY_THROW / LOW_CUT / HIGH_CUT` (the seven PERFORM throws, ids in `trk/track_kinds.h`), held on, let go off. Ramped, never clicks. |
| `pt_snd_mute(group, on)` | mute group = kind (drums, bass, keys, samples). |
| `pt_snd_track_level(track)` | the MIXER meter: the track's recent output peak 0..1, falling about 24 dB a second. Drums report per pad (to the track that hit the pad), the bass and the CPU keys their bus peak; the hardware voices have no signal on the CPU, so theirs is an estimate from velocity and fader that fades while the note holds. Costs a compare per sample on the buses that already loop. |
| `pt_snd_param_count(kind)`, `pt_snd_param_name(kind, i)`, `pt_snd_param_get/set(kind, inst, i, 0..1)`, `pt_snd_inst_name(kind, inst)` | the generic view for the INSTRUMENT screen: a flat row of up to 16 named knobs per instrument, 32 instruments per kind. The three letter labels the INSTRUMENT list and the P0..PF commands show live in `trk/track_kinds.h` (`pt_param_label`, one table for both sides); `snd_test` checks them against every engine's names and order, so an engine knob reordered or renamed fails `run_snd.sh`. |
| `pt_snd_master_*` | eighteen master knobs (`PT_MK_*` in `trk/track_kinds.h`, one table of ids, labels and shipped bytes for both sides): verb size, verb tone, verb pre, verb level, chorus mode, chorus depth, chorus tone, level, stutter division, and since 2026-10-21 the mix bus blocks DUCK, DUCK REL, DUCK SYN, GLUE, TILT, AIR, WIDE, SPREAD, DRIVE (below). Level: stock 0.8 = unity, 1.0 = +1.9 dB. `pt_snd_comp_gain()` and `pt_snd_duck_gain()` read the compressor's deepest gain reduction (the makeup left out) and the ducker's current gain for a meter. |
| `pt_snd_set_tempo(bpm)` | the stutter slice length and the delay throw's time follow the song tempo. |
| `pt_snd_load_kit(data, len)`, `pt_snd_load_wavetables(data, len)` | swap the data at runtime (from the tick, never render). |
| `pt_snd_cycles()`, `pt_snd_cycles_log()`, `pt_snd_cycles_reset()` | microseconds per engine from `pt_hal_us()` around each render; `_log` prints cycles per frame assuming 100 MHz (call it from the tick). `pt_snd_nan_count()` and `pt_snd_limiter_min()` are the health readouts. |

Data files (`pt_hal_data_file`, the Pocket allows three): slot **0 = `kit.bin`** (a packed kit, below),
slot **1 = `snd/data/wavetables.bin`** (the six wavetables). Both are optional: without the kit the
SAMPLE kind is silent, without the wavetables the KEYS build their "basic" table at init. Slot 2 is
free for the tracker (a song).

Memory (static, in SDRAM): plate lines 119 KB, tape ring 256 KB, stutter ring 128 KB, delay ring
64 KB, built-in wavetable 116 KB, parameters 12 KB; about 900 KB of BSS in `pt_snd.o` (the rv32
`size` line at the end of `run_snd.sh`). Pool: the hardware keys bank
takes 172 KB of the 8 MB mixer pool, a kit takes its PCM size.

## Where it came from

`snd/SOURCE.txt` names the exact commit. In short: the nine drums, the bass, an earlier project's
fixed point plate, Juno chorus and wavetable engine, and their table generators were copied from
my earlier groovebox project and moved from 44.1 kHz to 48 kHz. The
groovebox's knob grammar carries over: every knob is 0..1 and 0.5 is stock unless the table below says
otherwise. The sample engine, the hardware keys, the throws, the limiter, the kit format and the glue
are new.

## Engines

### DRUM: nine synthesized 808/909 drums (`snd_drums.c`, CPU)

kick, snare, clap, hat, open, tom, rim, perc, crash; `inst` 0..8 is the pad. Each pad is its own
instrument with six knobs:

| i | knob | 0 .. 1 |
|---|---|---|
| 0 | tune | one octave down .. one octave up |
| 1 | decay | x0.3 .. x3 of the stock decay |
| 2 | tone | pad specific: snare noise colour, hat brightness, kick click |
| 3 | level | stock differs per pad (kick 0.6, snare 1.0, hat 0.9 ...) |
| 4 | pan | left .. right, stock differs per pad |
| 5 | send | to the plate, stock 0.05 (kick) .. 0.3 (clap, crash) |

The closed hat chokes the open hat, like the 808. `PT_PARAM_PITCH` is ignored for drums (use tune).

The kick (revoiced 2026-10-21, `KICK_*` macros at the top of `snd_drums.c`): a sine that sweeps from
7 x 52 Hz down to 52 Hz (-60 dB in 70 ms), a 6 ms noise click, a soft clip at 1.5x at mid tone, level
0.6, amplitude decay 0.45 s. Before that it settled on 48 Hz after a 45 ms sweep at level 0.3 and
nearly all of its energy sat in 40..80 Hz, below what small monitors reproduce: in the demo its peak
was 10.5 dB under the rest of the mix and its 80..320 Hz body 12 dB under the bass. Now the peak is
5.3 dB under the rest and the body within 3 dB of the bass, with the master back at unity (0.8) so
the demo never touches the limiter (gain minimum 0.997 over POCKET HOUSE). `trk/song.c` mirrors the
stock drum levels (`drum_level`); keep it in step.

Cost: per active pad about 15 (tom) to 32 (snare) multiplies per sample plus one `fast_tanh`
divide; kick + snare + hat about 70 multiplies. All nine at once about 190 multiplies and 9 divides,
estimated 500 to 700 cycles. Budget 600.

**The pads' memory (2026-10-21).** Every hit of a pad is the same sound until TUNE, DECAY or TONE
moves: a hit resets the noise seed, the phases, the envelopes and (since this change) the filters,
and velocity, LEVEL, PAN and SEND are gains applied after the synthesis. So the samples a hit
synthesizes, before level, are kept in that pad's memory (`drum_mem_t`, 2 MB of floats in
`pt_snd.c`, each pad sized for its longest DECAY), and the next hit plays them back through the
same output stage (`pad_out`): 57 rv32 instructions per four samples with no dependent float chain,
against 50 to 100 a sample bound by the FPU's latency to synthesize (the drums read 28% of the
Pocket's CPU in the drop before it). The memory fills as hits play, nothing is rendered ahead, so
nothing stalls: a hit reads the memory as far as it is filled, then takes the saved synthesis state
and synthesizes on, extending it. A knob generation (`kgen`) bumps when TUNE, DECAY or TONE takes a
new value; a hit of an older generation never writes the memory, and the next hit starts it over.

What it changed (all measured on the 80 s demo against the build before; 5 ms window levels within
0.03 dB on 99% of the windows, octave bands within 0.05 dB):
- a hit is one sound: TONE and TUNE are read when it starts (a ringing drum used to follow a knob;
  DECAY never did). A knob moved before the hit's first sample (a P command on the note's own step)
  starts it over with the new sound;
- the filters start from rest on every hit (they carried the last hit's state, so a hit's first
  ~0.3 ms differed from hit to hit);
- a hit ends at the end of the 64 sample block, counted from the hit, in which its envelope crossed
  -70 dB (the render block's end before: the clap, whose end ignores its tail term, varied by up to
  32 samples);
- the closed hat chokes the open one with a 10 ms fade on the output (it was a faster envelope).

`PT_DRUM_CACHE=0` on the host synthesizes every hit; the demo renders identically either way, and
`snd_test` checks every pad's second hit against its first at odd block sizes, a retrigger mid
tail, a knob mid ring, the choke, DECAY FF fitting, and a busy pattern in lockstep.

Compromise: `sinf` per sample became `fsin01`, a parabolic sine (0.1 % error), because musl's `sinf`
costs a few hundred cycles on this CPU.

### BASS: Minimoog style mono bass (`snd_bass.c`, CPU)

Two polyBLEP oscillators (saw to square to narrow pulse, seven cents apart) plus a square sub an
octave down, into Huovilainen's four pole transistor ladder (tanh in every stage, 2x oversampled),
swept by its own envelope; amplitude envelope with a 1.5 ms attack, decay to -3 dB sustain, 60 ms
release; glide; last note priority with single trigger legato. `inst` 0..31 picks a parameter set.

| i | knob | range |
|---|---|---|
| 0 | cutoff | 30 Hz .. 10 kHz (stock 0.45) |
| 1 | res | self oscillates at the top (stock 0.35) |
| 2 | env | 0 .. 7 octaves of filter envelope |
| 3 | decay | 25 ms .. 2.5 s (stock 0.4) |
| 4 | glide | 0 .. 600 ms (stock 0) |
| 5 | sub | sub oscillator level (stock 0.4) |
| 6 | wave | saw .. square .. narrow pulse (stock 0.25) |
| 7 | drive | 0.25 .. 5.6 into the ladder (stock 0.3) |
| 8 | level | stock 0.8 |
| 9 | send | to the plate (stock 0.1) |
| 10 | chorus | into the Juno chorus (stock 0) |

Cost: about 100 multiplies and 10 `fast_tanh` divides per sample (the ladder is 5 tanh x 2
oversampling). Estimated 300 to 450 cycles depending on the FPU's divide latency; budget 400. It is
the heaviest engine and the one to measure first on hardware. `BASS_OVERSAMPLE` (default 2) set to 1
halves it at the cost of cutoff accuracy above a few kHz.

Compromise: the groovebox computed the ladder coefficient (an `expf`) and the glide every sample;
here both run once per 64 frame block and the coefficient is interpolated across the block.

### KEYS: wavetable polysynth (`snd_keys.c` + `wavetable.c`, CPU)

An earlier project's fixed point wavetable engine: one table is 32 single cycle frames of 256 samples,
stored at 7 mip levels (fewer harmonics as the pitch rises, so nothing aliases), the frame position
morphs continuously, a second oscillator detunes up to 40 cents. Four voices, each with an ADSR, summed
into one resonant lowpass for the track. Six tables in `data/wavetables.bin`: basic (sine, triangle,
saw, square, pulse), pwm, vocal, fold, pd, fm. `inst` 0..31 picks a parameter set (the four voices
share the set of the last note played).

| i | knob | range |
|---|---|---|
| 0 | table | the knob's travel is split over the tables |
| 1 | morph | frame position, continuous |
| 2 | unison | 0 one oscillator, then a second one up to 40 cents away (stock 0.3) |
| 3 | tone | per voice one pole lowpass 150 Hz .. 18 kHz, top = bypass (stock 1) |
| 4 | env | 0 plucky (1 ms, 200 ms, 0.25, 80 ms) .. 1 pad (600 ms, 1 s, 1.0, 1.9 s) (stock 0.35) |
| 5 | cutoff | track filter 200 Hz .. 18 kHz (stock 0.8) |
| 6 | res | track filter resonance (stock 0.15) |
| 7 | level | stock 0.9 |
| 8 | send | to the plate (stock 0.2) |
| 9 | chorus | into the Juno chorus (stock 0.5) |
| 10 | engine | below 0.5 this CPU engine; 0.5 and up the hardware mixer version below |

Cost: per voice about 11 int16 multiplies per sample (two or four for the oscillators, one tone, the
rest envelope and mix), the track filter 8 float multiplies; four voices about 60 multiplies,
estimated 150 to 250 cycles.

Compromises: the groovebox had 12 voices rendered at 88.2 kHz and a 31 tap decimator; the Pocket has
4 voices rendered straight at 48 kHz with the tables recut for a 22 kHz top partial
(`tools/gen_wavetables.py`, FS 48000, FMAX 22000), so the decimator is gone and so is its cost. The
strum delay is gone too (the sequencer can do that). The table block must be a data file: 691 KB is
too big to bake into the ELF comfortably; without it the engine synthesizes the basic table at init
(316 k `sinf` calls, about 0.1 s on the Pocket).

### KEYS on the hardware mixer (`snd_keys_hw.c`, zero CPU)

At init every table x 8 morph positions x 7 levels is baked into 256 sample single cycle waves in the
mixer pool (172 KB for six tables). A note is one looped hardware voice at rate = frequency x 256 Hz
with the level that fits the pitch; the 60 Hz tick runs the ADSR as volume updates and the tape stop as
rate updates. Eight voices. Chosen per instrument with the `engine` knob.

Trade-offs, as asked: no unison, no tone or track filter, eight fixed morph positions instead of a
continuous one, and the envelope moves in 16.7 ms steps (the mixer's own volume ramp smooths each
step so it does not click, but a 1 ms pluck becomes a 17 ms one; releases are smooth because they are
slow anyway). Open question for the first hardware build: a 256 sample wave at C8 asks for a 1.07 MHz
source rate (16.16 ratio 22.3); if the hardware caps the ratio the top octave will play low.

### SAMPLE: kits on the hardware mixer (`snd_sample.c`, zero CPU)

A kit is one data file (`snd_kit.h`): 32 byte header (magic `PTKIT1`, count, name), 48 bytes per
sample (name, offset, sample count, rate, root note, loop start and end, choke group, flags), then
16 bit mono PCM at each sample's own rate. `snd/tools/pack_kit.py` writes it from a folder of WAVs
(8/16/24/32 bit and float, mono or stereo, any rate; stdlib only):

    python3 -I src/tracker/snd/tools/pack_kit.py my_kit_folder kit.bin --name "My Kit"

File names carry the metadata: `01_kick_r36_choke1.wav` (root MIDI 36, choke group 1),
`02_snare_D3.wav` (root as a note name, C3 = 60), `03_pad_loop.wav` (loop the whole file), `_gate`
(stop at note off); a WAV `smpl` chunk's loop points are used when present. Files are taken in name
order, so number them. The tool also writes `kit.json` saying what it packed.

At load the PCM is copied into the pool (one allocation per kit); a note is one `pt_hal_mix_play` at
`rate x 2^((note - root + tune) / 12)`. Knobs per sample (`inst` = sample index):

| i | knob | meaning |
|---|---|---|
| 0 | tune | +-12 semitones |
| 1 | fine | +-1 semitone |
| 2 | level | stock 0.8 |
| 3 | pan | |
| 4 | choke | 0.5 = the kit's group; otherwise round(v x 8), 0 = none |
| 5 | loop | 0.5 = as the kit says; below 0.25 off, above 0.75 on |
| 6 | gate | above 0.5 the one shot stops at note off (loops always do) |
| 7 | decay | 0.5 = none; below it a volume decay from the tick, 1.5 s at 0.25 down to 50 ms at 0 |

Choke: a new hit stops every voice in its group. Note off on a looped or gated sample fades it over
about four ticks. Volume, pan and pitch commands reach the voice through `pt_hal_mix_set`.

### Plate reverb (`plate.c`, CPU, fixed point)

Dattorro's plate from an earlier project, mono in and stereo out, fed by the per instrument send knobs.
Tables regenerated for 48 kHz (`tools/gen_plate_tables.py`); one ring (AP2R) grew from 4096 to 8192
samples because its line outgrew it at 48 kHz, and the predelay step is 180 samples (3.75 ms). Master
knobs: verb size (0.2x .. 1x of Dattorro's tank, decay with it), verb tone (damping 500 Hz .. 16 kHz),
verb pre (0 .. 120 ms), verb level. It only runs while something feeds it or a tail is ringing.

Stereo since 2026-10-21: the port summed Dattorro's seven left channel taps and sent that to both
sides; now `taps_block_r` sums his seven right channel taps too (the lengths were in
`plate_tables.h` all along: +D1L +D1L -AP2L +D2L -D1R -AP2R -D2R) and `plate_process_stereo` gives
both, through one fused output pass. `plate_process` is the mono wrapper. The half rate glue in
`pt_snd.c` carries both channels. A snare's tail rings on both sides with an L/R correlation of
-0.28 (`snd_test`); the demo's wet changed by -27.8 dB relative to the mix.

Cost: about 30 int16 multiplies and 40 loads/stores per sample, estimated 250 to 350 cycles. Budget
300. The right channel adds about 22 rv32 instructions per plate sample for its taps and 25 for the
second output, 28 per 48 kHz frame (the plate runs at 24 kHz).

### Juno chorus (`chorus.c`, CPU, fixed point)

An earlier project's Juno-60 chorus in its true stereo form (line A left, line B right). Fed by the bass
and keys `chorus` knobs; the dry signal is already on the master so this adds the wet lines. Master
knobs: chorus mode (I / II / I+II with glides between), chorus depth, chorus tone (4 .. 16 kHz). Tables
regenerated for 48 kHz.

Cost: about 8 int16 multiplies per sample, estimated 60 to 100 cycles. Budget 100.

### Throws and the limiter (`snd_fx.c`, CPU)

| throw | what happens | ramps |
|---|---|---|
| filter sweep | a resonant lowpass over the master sweeps 18 kHz down to 150 Hz | 2.5 s down while held, 0.6 s back |
| tape stop | the master is read back from a ring at a falling rate: pitch and speed fall together, then silence; hardware voices follow through their rates on the tick | 1.2 s to stop, 0.25 s spin up |
| stutter | the first slice after the throw (a 1/16 at the tempo; the master knob picks 1/4 .. 1/32) is captured and repeated, 32 sample fades at the edges | 5 ms blend in and out |
| reverb wash | the whole master is sent into the plate and the plate opens up (size to max, level doubled) | 0.4 s in, 1.5 s out |
| delay | a tempo synced mono feedback delay: a dotted 1/8 at the tempo (a plain 1/8 below 66 bpm, where the dotted one outgrows the ring), 60 % feedback through a 4 kHz one pole so the repeats darken, the echo at -6 dB. The master feeds it while held; let go and the tail rings on by itself (about 4 s at 120 bpm) and the ring goes idle once it is gone. The ring (32768 mono int16, 64 KB) is only written while the delay is live, and a fresh throw reads silence until a whole delay has been written, so no clearing | send opens and closes over 5 ms |
| low cut | a high pass over the master (a touch of resonance) that sweeps up from 20 Hz to 400 Hz while held: the lows fall away | 1 s up, 0.5 s back |
| high cut | a low pass over the master (no resonance) that sweeps down from 20 kHz to 500 Hz while held: the highs fall away | 1 s down, 0.4 s back |
| limiter | peak limiter at -0.45 dB, instant attack, 150 ms release, then a hard clip | always on |

Cost: the limiter alone about 6 multiplies per sample; everything thrown at once about 45 (each cut
is an SVF per channel, about 7 multiplies; the delay 5 multiplies plus one ring read and write). The
CPU throws cannot touch the hardware mixer's output (the hardware sums it after us), so the filter
sweep, stutter, delay, low cut and high cut apply to the CPU engines only; tape stop reaches the
hardware voices by rate. Idle throws cost one compare each; coefficients move once per 64 frame
block, never per sample. Measured on the fx alone (`test_new_throws` in `snd_test.c`, 50 Hz + 8 kHz
tones, 2026-10-21): low cut held takes the 50 Hz tone down 36.1 dB and leaves 8 kHz within 0.01 dB;
high cut held takes 8 kHz down 49.9 dB and leaves 50 Hz within 0.01 dB; both come back within
0.01 dB when let go; the delay at 120 bpm returns an impulse exactly 18000 frames later at -6 dB
(0.250), the second repeat 12 dB under the first (0.061), nothing leaks before the echo, and the tail
ends on its own (the ring idle again) inside 8 s. Switching each of the three on and off twice over a
100 Hz sine never makes a sample step bigger than 1.4x the sine's own (a click is tens of times).
Host cost: `fx_process` 0.8 us per 1000 frames with every throw off, 10.1 with all three held.

### The mix bus (2026-10-21): DUCK, GLUE, TILT, AIR, WIDE, SPREAD, DRIVE

What a record has that the tracker lacked: the kick pumping everything else, a bus compressor, a
master tone, width, rounded peaks. Nine master knobs (`PT_MK_DUCK` .. `PT_MK_DRIVE`, bytes in
`pt_master_default_byte`), hooked in `pt_snd_master_set`; every knob at its off value renders the
demo bit for bit as before (the guard: `PT_MASTER=9:0,12:0,13:128,14:0,15:0,16:0,17:0`, a host env
that sets master bytes after init, against the a109b55 render; the stereo plate is the one change
that is not behind a knob). Everything in `snd_fx.c` and the two effects are CPU stream only: LEVEL,
GLUE, TILT, AIR, SPREAD and DRIVE, and the plate and the chorus themselves, shape the drums, the
bass and the CPU keys and nothing else. The chip's synth, the hardware keys and the samples are
summed after that stream by the hardware; they take DUCK SYN and WIDE instead.

| block | where | what it does | knobs (shipped byte) |
|---|---|---|---|
| ducker | `pt_snd.c` `duck_block`, `duck_chip` | Every kick (pad 0, muted or not) sets a follower to 1; it releases per block by `fast_exp2f` and the bass and CPU keys buses take `1 - DUCK x env`, ramped linearly across the block before their sends. The follower is its own, so the kick's DECAY knob never changes the pump. The chip voices are heard 85 ms after this stream (the Pocket keeps 4096 frames queued), so their dip is evaluated after `hw_dispatch` against the same playhead the note queue uses, from a ring of the last eight kicks' stream positions, each kind with its own lag (the synth's FIFO 255 frames, the mixer 0): `pt_snd_synth_hw_set_duck` rewrites row 10 (three words: vol, gl, gr, never the 64 word pack) of every sounding voice, `keyshw_set_duck` the mixer volumes, both skipping moves under 1/256. | DUCK depth, linear: 0x80 = 0.5 = -6 dB at the kick, 0 off. DUCK REL 30 .. 600 ms as 30 x 20^(v^0.68): 150 ms at 0x66. DUCK SYN: how much of the depth the chip voices take (0xFF all). |
| glue | `snd_fx.c` `comp_block` | A bus compressor between the tape stop and the limiter: block RMS of both channels in dB (`fast_log2f`, new in `snd_common.h`: exponent bits plus a degree five fit, 0.0001 dB), a dB envelope with a 10 ms attack and a 120 ms release (per block coefficients from `fast_exp2f`), a 6 dB soft knee, 3:1, the gain from `fast_exp2f` ramped across the block. Threshold law: -6 - 18 v dBFS RMS (-13.2 at 0x66, -15.0 at the shipped 0x80, -24 at 1); the CPU stream sits near -14 dBFS RMS in a drop, so the shipped setting works the knee. Makeup so a -14 dBFS RMS drop keeps its level (+0.27 dB at 0x66, +0.9 at 0x80, +6.7 at 1). Measured on the fx alone (`snd_test` runs the knob at 0x66 and at 1): a -9 dBFS RMS tone is pulled down 2.65 dB at 0x66 (3.45 at 1; by the law 3.1 at 0x80), a -29 one takes the makeup only, the next loud second lands where the first did; the test pattern at E6 reaches 9 dB of reduction at its deepest (`pt_snd_comp_gain` reads the reduction alone, the makeup left out, so the meter never under reads). 0 is a bypass by one compare. | GLUE (0x80) |
| tone | `snd_fx.c` `tone_block` | Three first order bilinear shelves in cascade per channel, each `y = b0 x + b1 x1 - a1 y1` (the next stage's x1 is this one's y1, four states a channel): a 200 Hz low shelf and a 4 kHz high shelf moving against each other by up to 6 dB (TILT), an 8 kHz high shelf up to +6 dB (AIR). A first order shelf gives half its gain at the corner and the full gain two octaves past it; boost and cut are the same curve. Coefficients are made in `fx_set_tone` when a knob moves, never per block. Measured against the shelves' analytic response (`snd_test`, within 0.01 dB): TILT up takes 100 Hz down 4.0 dB and lifts 8 kHz 5.4; TILT down +5.3 / -4.2; AIR +4.0 dB at 8 kHz. Flat is a bypass by one compare; the byte 0x80 is flat (a dead zone of 1 % around the centre, since 128/255 is not quite 0.5). | TILT (0x99: lows -1.2 dB, highs +1.2 at the shelves), AIR (0x33: +1.2 dB) |
| wide | `snd_synth_hw.c` | With WIDE above 0 and a second voice free (never a steal of a sounding note), a synth note is a pair: panned off the track's pan by half the knob each way, detuned against each other by up to 6 cents (`detune` per voice, added in `voice_pitch`), the hypersaw spread 15 % narrower on one and wider on the other, each at 0.71 of the volume. Release, mute, volume and pan reach both; the 1 kHz tick runs the left voice's filter envelope and copies its rows to the right one (no second envelope read or `svf_coefs`), each keeps its own pitch rows; a stolen partner leaves the other on its own. The sixteen voices hold eight pairs. Measured on the host stand-in: the L/R correlation of a held note goes from 1.00 to 0.77 at 0x99. | WIDE (0x99) |
| spread | `snd_fx.c` `spread_block` | The CPU top end widened without touching the mono sum: the mid (`(L + R) / 2`) goes through a one pole 1.5 kHz high pass into a 512 frame ring, and the copy from 9 ms (432 frames) back is added to the side with the knob's weight, `L = m + s'`, `R = m - s'`. The delayed copy cancels in the sum, so a mono playback hears the input exactly; in stereo the hats and the clap open up while the kick and the bass (under the high pass) stay put. Sits before the drive and the glue. Measured on mono noise at 1 (`snd_test`): the mono sum is the input sample for sample (mean error under 1e-6) and the side carries the delayed highs. Off below 0.002 by one compare (the ring and the high pass are cleared at off). | SPREAD: side weight `0.7 x v` (0x80: 0.35) |
| drive | `snd_fx.c` `drive_block` | A soft clipper on the CPU bus before the glue, so the kick's peaks are rounded before the compressor measures the bus: `fast_sat(x * g) / sqrt(g)` per sample and channel, `g = 1 + 2.5 v` (1 .. 3.5), the `1 / sqrt(g)` made once per knob move. `fast_sat` is the cubic `t - 4 t^3 / 27` clamped at 1.5, so it is a straight line near zero and bends over the loud peaks: at the shipped `g = 2` a quiet signal comes out `sqrt(g)` = 3 dB louder and a full scale peak 3 dB lower (`snd_test`: a 0.95 square's peaks come down by more than 2 dB, a 0.05 sine comes out louder). Off below 0.002 by one compare. | DRIVE: `g = 1 + 2.5 v` (0x66: 2.0) |
| stereo plate | `plate.c` | above | verb level |

Cost on the rv32 (`-O2` instruction counts of the inner loops, everything on at the shipped bytes;
the in order core runs about one per cycle plus FPU latency): ducker about 9 per frame (a two flop
pass over the bass bus, and the keys bus when the CPU keys play; the chip side is per block), glue
23 (the sum of squares and the gain ramp, 10 and 11, plus about 120 per block for the log, the
envelope and the gain), tone 39 (18 multiplies, 12 adds, the states in registers), the stereo
plate 28, WIDE nothing on the CPU beyond the twin's row writes on the 1 kHz tick; later the same
day SPREAD (one high pass and one ring read and write per frame, plus the mid/side sums) and
DRIVE (two `fast_sat` per frame: a clamp and three multiplies each, no divide, the trim a
multiply). About 100 per frame for the first five, SPREAD and DRIVE on top (host: `fx+out` 218 to
269 us per second of audio with the two on at their shipped bytes against off, +23 %); the
plan's +60 asks for a cut, and the order that keeps the pump
is AIR (13: one shelf stage) then the stereo plate (28), then the glue's RMS detector for the
limiter's peak (about 8). Host: `fx+out` 71 to 183 us per second of audio, `plate` 324 to 328,
`bass` 660 to 656 (the pump is inside the noise there), `keys` 23 to 30 (the twin rows), total
1483 to 1606 (+8 %); the Mac hides the FPU latency and the loads the rv32 pays.

What the bus does to the demo at the shipped bytes (host, 80 s, `PT_SYNTH_EMU=1 PT_AHEAD=4096`):
the render moves by -9.2 dB relative to the a109b55 baseline, RMS -21.3 to -22.4 dBFS (the tilt
and the pump take the lows down), the limiter's deepest gain 0.854 to 0.820 (the +5 dB on the
drums' top and the glue's makeup: the rebalance step should look at it). The bass under the kick,
measured as (kick + bass) minus (kick alone) with the CPU chain linear and folded on the 128 bpm
beat: -3.7 dB at the kick's 10 ms bin, -1 to -2 dB across the next 150 ms, under 0.5 dB after
280 ms.

## CPU budget

Target about 2,000 cycles per stereo frame (100 MHz / 48 kHz = 2,083). Estimates above sum to about
1,300 to 1,900 with everything playing at once (nine drums, bass, four keys voices, chorus, plate,
throws). The honest numbers come from the hardware: `pt_snd_cycles_log()` prints microseconds and
cycles per frame per engine from `pt_hal_us()` wrapped around each render, which the first hardware
build should print once from the tick.

Host ranking from `run_snd.sh` on the Mac mini (microseconds per 1,000 frames; a ranking, not a
prediction, since the Mac hides latencies the RISC-V cannot):

| engine | us / 1000 frames | share |
|---|---|---|
| bass | 42.7 | 43 % |
| plate | 17.8 | 18 % |
| keys (4 voices) | 16.6 | 17 % |
| chorus | 10.6 | 11 % |
| drums (kick, snare, hat) | 7.2 | 7 % |
| fx + output | 4.5 | 4 % |
| total | 99.4 | 210x realtime |

The bass's ten divides per sample are why it leads; if the Pocket agrees, `BASS_OVERSAMPLE 1` is
the first lever, a divide free tanh the second.

The demo on the host (`PT_PROFILE=1 PT_SYNTH_EMU=1 PT_AHEAD=4096`, microseconds per second of
audio, three 60 s runs averaged), before and after the mix bus blocks of 2026-10-21, with the rv32
instruction count of each addition per 48 kHz frame beside it:

| part | before | after | rv32 instructions per frame added |
|---|---|---|---|
| drums | 390 | 396 | 0 (run to run noise) |
| bass | 660 | 656 | about 6 (the pump's pass over the bus; inside the noise on the Mac) |
| keys | 23 | 30 | about 1 (the synth twin's rows on the 1 kHz tick; the CPU keys bus pass when it plays) |
| chorus | 14 | 14 | 0 |
| plate | 324 | 328 | 28 (the right taps and the second output, at 24 kHz; the Mac hides the loads) |
| fx + out | 71 | 183 | 62 (tone 39, glue 23) |
| total | 1483 | 1606 | about 100, 5 % of the 2083 |
| fx + out with SPREAD and DRIVE (later the same day, one 60 s run each, `PT_MASTER=16:0,17:0` against the shipped 0x80 and 0x66) | 218 | 269 | spread: one high pass, one ring read and one ring write per frame, plus the mid/side sums; drive: two `fast_sat` per frame |

Measured on the Pocket (2026-10-20, percent of real time while POCKET HOUSE played): drums 26,
bass 21, plate 21, fx 4. What the in-order core punishes, and what the 2026-10-21 pass changed:

- state behind a pointer inside a sample loop: the compiler reloads it every sample (every drum pad
  now renders on locals, like the bass; rv32 kick loop 55 instructions a sample, snare 110);
- any libm call: musl's `expf`, `powf`, `sinf`, `tanf` run on software double on rv32 (no D
  extension), about a thousand cycles each, two thousand for `powf`. Nothing calls them per block
  any more: knob derived values are made when a knob moves (bass, drum tune), and the bass's per
  block ladder coefficient and cutoff use `fast_exp2f` (snd_common.h, two float ulps). Still per
  block: `fx_process`'s `powf` for the sweep cutoff (snd_fx.c) and the synth driver's `sinf`;
- fixed point rounding: `mulq15` now rounds half up without saturating (five instructions fewer,
  one LSB on exact ties), and the plate's seven output taps run as one pass.

The host renders of the demo before and after the pass differ by -67 dB (the `mulq15` ties) and
-74 dB (the bass exp) relative to the mix; everything else was bit for bit identical.

**The afternoon of 2026-10-21, after the CPU pass still dropped out in both drops.** NOW only timed
the audio render; the main loop's other work had never been measured, and it was most of the
missing budget: the SONG and PROJECT views redrew the whole screen on 51 frames a second (the
redraw key held every track's table row, which moves on every tick because every instrument's
table runs at TIC 1; a full SONG draw is 3.9 ms on the Pocket, about 20% of the CPU), and every
frame was copied out (76.8 KB) even when nothing changed. Both are fixed in `trk/app.c` and
`main.c`; with the drums' memory above (28% to an estimated 2 to 4%) the drop should have about 40
points more room. The PROJECT view's frame line (MAX, DROPS, DRAW / COPY / IDLE, see
`docs/HAL.md`) reads the next test. `tools/pt/rvasm.sh <file> [function]` prints the rv32
instruction count of every loop, built with the Pocket's compiler and flags.

Levers kept for later (they change the sound or need retuning): the bass at 24 kHz (about 8
points; its ladder runs one pass with the two-pass step, `snd_bass.c` `ladder_coef`, so a rate
change needs the cutoff law refitted), the plate at 12 kHz (8 to 10 points, a darker tail), and
the bass's sound neutral cleanups (constants reloaded per sample, a filter envelope stepped per
sample but read once a block; 1 to 2 points).

## Tests (`src/tracker/tests/run_snd.sh`)

Builds the engines with clang, packs a three sample test kit with `pack_kit.py`, runs
`snd_test` (122 checks) and then compiles every `snd/*.c` with the RISC-V toolchain. The WAVs land in
`build/snd/`: `drums.wav` (all nine pads), `bass.wav` (three notes, the last with glide), `keys.wav`
(a chord through each of the six tables), `keys_hw.wav` (the same on the software stand-in for the
hardware mixer), `sample.wav` (the test kit: a kick, a choked snare, a loop), `plate.wav`,
`chorus.wav`, `throws.wav` (a two bar pattern with each of the seven throws in turn: sweep, stutter,
tape stop, wash, then delay, low cut, high cut, a dry bar between each), `duck.wav` (a held bass
note with a kick half a second in, ducked then not), `wide.wav` (a synth note single, then as a
pair, then eight pairs), `everything.wav`.

What the checks prove: every engine is audible and NaN free; stock settings never make the limiter
act; note off goes quiet; the limiter holds a +12 dB input at full scale and lets go afterwards;
the kit round-trips names, rates, roots, choke groups, loop points and stereo folding; choke works;
pitch by rate is right (A4 on the hardware keys = 440 x 256 Hz, a kick a fifth up = 66,083 Hz);
render calls of 1..64 frames work; the cycle counter counts. The mix bus (2026-10-21): a kick dips
the bass 5.8 dB within 5 ms against an unducked control and it is back within 300 ms, depth 0
leaves it alone, a hardware keys voice holds its volume while the kick sits in the 4096 frame
queue and dips the block it is heard; the glue's numbers above and its bypass bit for bit; the
shelves against their analytic response and the flat bypass bit for bit; the plate's tail on both
channels with a correlation under 0.9; WIDE's one voice then two, the pair at the single voice's
level, the correlation falling, both freed, eight pairs filling and freeing the sixteen.

Listening is Ryan's: open `build/snd/*.wav`.

## Known compromises and open ends

- `PT_KIND_SYNTH` (the synth voice engine, not in this repository) and `PT_KIND_MIDI_OUT` are silent stubs in the glue.
- Hardware voices are summed after the CPU path: the filter sweep, stutter, delay, low cut, high cut,
  limiter, GLUE, TILT and AIR do not touch samples, hardware keys or the synth; the tape stop does
  (rate), and the ducker does (DUCK SYN, timed to when the kick is heard).
- The ducker's chip side lands at the block cadence (1.3 ms) against a playhead that is right to
  within HW_MARGIN (4 ms), like the notes; only the device can show whether the pump sits on the
  kick. The fallback is a wider dead band and a longer release. The hardware keys' dip moves in
  volume steps of 1/255, smoothed by the mixer's own ramp.
- The tone's three shelves are first order: gentle by design (half the gain at the corner). A
  steeper AIR would be a second order shelf at about twice the cost.
- The plate and chorus LFOs step once per `set_knobs` call, so sub 64 frame render calls make them
  run a touch fast. Inaudible.
- `pt_hal_data_file` re-reads and frees on a second call with the same slot: the keys engine points
  at that memory, so reload the wavetables through `pt_snd_load_wavetables` rather than calling the
  HAL twice.
- The keys' morph cache is shared by the four voices and keyed on (table, level, morph), so chords on
  one parameter set are cheap; four different tables at once cost four morphs per block.
- The mixer pool has no free: a second kit or wavetable load allocates again. Load at init or on song
  load, as HAL.md says.
