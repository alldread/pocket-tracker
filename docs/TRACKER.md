# Pocket Tracker: the tracker core (trk/ + ui/)

This is the sequencer, the song data, the save format and the screens of
Pocket Tracker on the Analogue Pocket. It follows the Dirtywave M8 model
closely on purpose (song, chains, phrases, tables, grooves, the FX command
names, the key combos), so an M8 user feels at home and we do not reinvent a
working wheel. The Pocket specific layer on top is the PERFORM mode: scenes,
mute groups and held FX throws. Controls are in `docs/CONTROLS.md`.

Code: `src/tracker/trk/` (model, sequencer, app logic) and `src/tracker/ui/`
(font, drawing, screens). Tests: `src/tracker/tests/trk_*.c`, run with
`src/tracker/tests/run_trk.sh`.

## 1. Research takeaways (LSDj, Nanoloop, M8, Polyend Tracker)

What makes editing fast on a handful of buttons, and what we took:

- **Hold a key and press a direction to change a value** (every one of them).
  LSDj and M8 use one key for small steps left/right and large steps up/down
  (semitone vs octave on notes, 1 vs 16 on hex). Nanoloop holds B and uses
  up/down for pitch, left/right for octave. We use the M8 rule: EDIT (A) +
  LEFT/RIGHT small, EDIT + UP/DOWN large.
- **Tap on an empty cell inserts the last value** (M8, LSDj). You almost never
  type a value from scratch; you drop the last one and nudge it. Double tap
  makes a brand new unused chain / phrase / instrument / table.
- **Song, chain, phrase** (LSDj, M8): a song is a grid of chains per track,
  a chain is a playlist of phrases with a transpose, a phrase is 16 steps.
  No copy and paste of whole bars; you reuse phrases and transpose them in
  the chain. Every track has its own independent play position.
- **Tables** (LSDj, M8): a 16 row mini sequencer that runs beside each note
  (arpeggios, volume slides, parameter sweeps) at its own tick rate.
- **Grooves** (M8, LSDj): swing is a list of tick counts per step, not a
  percentage. 6 ticks is a straight 16th at 24 ppq; 7,5 is swing; 00 skips.
- **Selection then copy, paste, cut, interpolate** (M8, Polyend): a block is
  selected with a modifier pair, copied with one key, pasted with another;
  with a single column selected the same paste key interpolates. Polyend
  additionally lets you transpose a whole selection with the jog wheel; our
  EDIT + direction inside a selection nudges every selected value.
- **Mute and solo with a hold-or-latch rule** (M8): hold two keys to mute,
  release them in one order to let the mute go, in the other order to keep
  it. Both hands stay on the device.
- **Live mode / cueing** (M8, Polyend "perform"): pressing play on a chain
  cues it; the switch happens when the current chain ends (or on the bar, or
  now). A whole song row is cued with one combo. Polyend adds punch in
  effects held on buttons, which is the FX throw this tracker is built around.
- **Hex everywhere** (M8): two characters per value keeps three FX columns on
  a tiny screen. The footer shows the decimal and a one line help text for
  the command under the cursor, as the M8 does.

Sources: the M8 Operation Manual v6 (Song Structure, Common Editing
Shortcuts, Song/Chain/Phrase/Table/Groove/Project views, Live Mode, the FX
appendix), the Nanoloop 2 manual (nanoloop.com/two), the LSDj community
documentation, and the Polyend Tracker manual and shortcut list on
backstage.polyend.com.

## 2. Data model (`trk/song.h`)

| Thing | Count | Contents |
|---|---|---|
| Song | 1 | name, BPM 40..300, global transpose, default groove, LIVE QUANTIZE, 8 track groups, 256 rows x 8 tracks of chain ids |
| Chain | 255 (00..FE) | 16 steps of (phrase id, transpose in semitones). FF = empty = end of chain |
| Phrase | 255 | 16 steps of (note, velocity, instrument, FX1 FX2 FX3 with values) |
| Table | 256 | 16 rows of (transpose, volume multiplier, FX1 FX2 FX3). Table `i` < 128 belongs to instrument `i`; 128..255 are free for TBL / TBX |
| Groove | 32 | up to 16 tick counts; FF ends the list (it loops), 00 skips the step. 00 = 06 06 straight, 01 = 07 05 swing, 02 = 08 04, 03 = 04 04 04 triplets, 04 = 03 03 double time |
| Instrument | 128 | name, kind (DRUM BASS KEYS SAMPLE SYNTH MIDI OUT), preset, VOLUME (its level, 64 = unity, 7F = +2 dB; a step without a velocity plays at 64), TRANSP. on/off, TABLE TIC, table id, MIDI channel, 16 parameter bytes |
| Scene | 32 | name, a song row, a track mute mask, latched FX throws |

Cells: `FF` ("--") is empty for chains, phrases, velocity, instrument, table
transpose and volume. A note is stored as MIDI + 1 (so 0 is "no note") and
`FF` is OFF. Velocity is 00..7F, default 64 hex. Chain 00 is left empty in
the demo on purpose: like the M8, an empty chain (00 or FE) is the silent
placeholder that keeps a track in step. A song row IS a scene in the M8
sense (cue the row and every track jumps there); the scene list adds a mute
mask, latched throws and a name on top.

Memory: `pt_song_t` is 85 KB in RAM, all fixed arrays, no malloc anywhere.

### Instrument kinds and the sound contract

`trk/track_kinds.h` is the one header both trk/ and snd/ include. It
defines the kinds, the parameter ids (`PT_PARAM_USER0..15` for the 16 slots,
`PT_PARAM_PITCH` in 1/256 semitone, `PT_PARAM_VOLUME` 0..127, `PT_PARAM_PAN`,
`PT_PARAM_TRACK_VOL`), the seven throw ids and the calls the sequencer makes:
`pt_snd_note_on(kind, inst, note, vel, track)`, `pt_snd_note_off(track)`,
`pt_snd_param(kind, inst, param, value)` (for the performance params `inst`
carries the track), `pt_snd_fx_throw(id, on)`, `pt_snd_render(lr, frames)`,
`pt_snd_init()`, `pt_snd_set_tempo(bpm)`. `trk/snd_weak.c` holds weak
stubs so the tracker tests link alone; snd/'s real definitions win.

## 3. Sequencer (`trk/seq.c`)

- **Clock**: 24 ticks per quarter note, like MIDI clock and the M8. Samples
  per tick = 48000 x 60 / (BPM x 24), kept in 16.16 fixed point so there is
  no drift (at 100 BPM a tick is 1200 samples exactly; at 128 it is 937.5 and
  the fraction carries). `pt_app_render` asks the sequencer how many frames
  it may render before the next tick, renders exactly that many through
  `pt_snd_render`, fires the tick, and continues. Every note lands on the
  exact sample (tested in 64 frame blocks and in 7 frame blocks).
- **Steps and grooves**: each track reads its groove to know how many ticks
  the next step lasts. Steps are independent per track, so tracks with
  different grooves drift apart on purpose, exactly like the M8.
- **Song playback**: every track walks its own column of chains. When a chain
  ends the track moves to the next song row; when it meets an empty cell it
  loops back to the first row of the block it is in (the M8 "isolate a
  section below the song" trick works).
- **Bar**: 96 ticks = 16 straight steps. The bar counter drives the PERFORM
  screen and the BAR quantize.
- **Live cues**: `pt_seq_cue_track(track, row)`, `pt_seq_cue_row(row)` and
  `pt_seq_cue_scene(scene)` queue a change; it lands at the LIVE QUANTIZE
  point: `CHAIN END` (default, like the M8), `BAR` (next 96 tick boundary)
  or `NOW` (the next step). Cueing while stopped starts right away. When a
  scene lands its mute mask and latched throws apply at the same tick.
- **Mutes**: per track mute and solo (latched by the UI), the scene mask,
  and the performance group mask (one bit per kind). A muted track still
  advances; its notes are simply not sent and a sounding note is released.
- **External clock**: `pt_seq_ext_clock(us)` counts 24 ppq pulses; with
  `pt_seq_set_ext_follow(1)` each pulse IS a tick (the internal clock stops
  scheduling) and the BPM display follows the measured pulse period.
  `pt_seq_ext_start()` / `pt_seq_ext_stop()` are the transport hooks for the
  link port. The hooks only write single words, so they are safe from any
  context.
- **Threading**: the UI pushes commands (play, stop, cue, mute, tempo,
  preview) into a 32 entry ring; the audio side drains it at the start of
  every slice. State the UI reads is written only by the audio side.
  Nothing in the sequencer allocates or logs.

### FX commands (the M8 appendix is the spec)

Three FX columns per step and per table row. Values are hex. "Relative"
commands add to the current value and are reset by a note with an
instrument in the I column (or an INS command); the 16 parameter commands
are absolute. Implemented means the sequencer does it today; the rest are
accepted in the editor (shown with their M8 name) and ignored when played.

| Cmd | Name | Implemented | What it does here |
|---|---|---|---|
| ARP xy | Arpeggio | yes | base, +x, +y semitones, one step per tick (speed from ARC) |
| ARC xy | Arp config | yes | x mode (0 up, 1 down, 2 random), y ticks per arp step |
| CHA xy | Chance | yes | probability for the left (x) and right (y) side of the column, 0 never, F always |
| DEL xx | Delay | yes | the whole row fires xx ticks late; in a table the head waits |
| GRV xx | Groove | yes | groove for this track |
| GGR xx | Global groove | yes | groove for all tracks (and the song default) |
| HOP xy | Hop | yes | next phrase at row y; HOP FF stops the track; in a table: row y, x times |
| INS xx | Instrument | yes | sets the instrument (counts as a trigger) |
| KIL xx | Kill | yes | note off after xx ticks |
| OFF xx | Note off | yes | release after xx ticks |
| RET xy | Retrig | yes | retrigger every y ticks, x ramps velocity (0..7 down, 8..F up); y = 0: one retrig after x ticks |
| REP xx | Repeat | yes | repeats the last command adding xx per step; REP 00 stops |
| RTO xx | Repeat to | yes | REP stops at xx |
| RND xy | Random | yes | re-fires the last command with its nibbles randomised by x / y |
| PSL xx | Pitch slide | yes | portamento to the next note over xx ticks |
| PBN xx | Pitch bend | yes | continuous bend, 00..7F up, 80..FF down, per tick |
| PVB xy | Vibrato | yes | x speed, y depth |
| PVX xy | Extreme vibrato | yes | twice the speed, four times the depth |
| SNG xx | Song hop | yes | this track jumps xx song rows (signed) after the step |
| NTH xy | Nth trigger | yes | left / right side only on every xth / yth loop of the phrase |
| TBL xx | Table | yes | table xx for the instrument |
| THO xx | Table hop | yes | table head to row x |
| TIC xx | Table tick | yes | table speed; 00 steps once per trigger; FC..FF (maps) not yet |
| TBX xx | Aux table | yes | a second table on the track; 00 stops it |
| TPO xx | Tempo | yes | BPM = xx (hex), 00 keeps |
| TSP xx | Song transpose | yes | global transpose, signed |
| VOL xx | Volume | yes | relative, signed |
| PIT xx | Pitch | yes | relative semitones, signed |
| FIN xx | Fine tune | yes | relative, -1..+1 semitone |
| VT1..VT8 xx | Track volume | yes | mixer level of a track: moves its MIXER fader (saved with the song, E0 = unity) and sends PT_PARAM_TRACK_VOL |
| CUT RES ATK ... (P0..PF) | Instrument parameter | yes | sets slot n of the instrument, absolute 00..FF; the label comes from the instrument kind |
| RNL, RMX, SCA, SCG, SED, NXT | | not yet | randomize left, remix, scales, seed, next track trigger |
| VMV, EQM, EQI, X**, V**, DJ*, I**, USB | mixer and send fx | not yet | the snd/ mixer has no command surface yet |

Tables: the N column transposes (80 = 0), V multiplies the step velocity
(FE = full), TIC 00 steps the table once per note, HOP xy in a table loops
row y x times (HOP 00 pins the head on row 0, the LSDj way to end a table).

## 4. Save format (`pt_song_save` / `pt_song_load`)

One song per save slot (`pt_hal_save(slot, ...)`, 10 slots of 256 KB). A
save is 85,373 bytes. Little endian byte stream, no struct dumping, so it is
identical on the Mac and on the Pocket:

```
offset  size  field
0       4     magic "PTRK" (0x4B525450 LE)
4       2     format version (2)
6       2     flags (0)
8       4     payload length
12      4     CRC32 of the payload
16      ...   payload:
              name[16]  bpm u16  transpose i8  groove u8  live_quantize u8
              track_kind[8]
              song[256][8]
              255 x chain: phrase[16], transpose[16]
              255 x phrase: 16 x (note, vel, inst, fx1, v1, fx2, v2, fx3, v3)
              256 x table: 16 x (transpose, vol, fx1, v1, fx2, v2, fx3, v3)
              32 x groove[16]
              128 x instrument: name[12], kind, preset, midi_ch, volume,
                                transp, table_tic, table, used, param[16]
              32 x scene: name[12], song_row, mute_mask, fx_latch, used
```

A bad magic, an unknown version, a short buffer or a CRC mismatch is
refused and the song in memory is left untouched. PROJECT > SAVE writes
the slot chosen under SAVE SLOT; LOAD and NEW need a double tap. On boot the
app loads slot 0 if it holds a song, else the built in demo.

## 5. Screens (`ui/`)

320 x 240, 8 bit indexed. A 6 x 8 pixel font of our own (drawn as ASCII art
in `ui/fontgen.py`, generated into `ui/font6x8.c`), a 2x version for big
type, a palette with a dark background, light text, dim grey for empty
cells, one amber accent for the cursor and titles, teal for the play head,
cyan for cues, red for mutes, green for solos. Full redraw costs 19 us on a
Mac; the draw only happens when something changed or the song is playing.

Renders (made by `src/tracker/tests/run_trk.sh`, written to
`build/screens/*.png`, so look there after a test run):

| View | Image | What it shows |
|---|---|---|
| SONG | `build/screens/song.png` | 16 rows x 8 tracks of chain ids, each track's play head in teal, cued cells blink cyan, the track list with groups and mute state on the right |
| CHAIN | `build/screens/chain.png` | 16 phrase slots with transpose, the play step, a transpose readout in semitones |
| PHRASE | `build/screens/phrase.png` | 16 steps: note, velocity, instrument, three FX columns; instrument summary on the right; the footer explains the command under the cursor |
| PHRASE (selection) | `build/screens/phrase_selection.png` | a block selection |
| INSTRUMENT | `build/screens/instrument.png` | name, type, preset, volume, transposition, table tic, table, MIDI channel, 16 parameters with bars |
| TABLE | `build/screens/table.png` | 16 rows of transpose, volume and three FX columns |
| GROOVE | `build/screens/groove.png` | the tick list and its sum |
| SCENE | `build/screens/scene.png` | 32 scenes: name, song row, mute mask (red digits), latched throws |
| PROJECT | `build/screens/project.png` | tempo, transpose, groove, live quantize, name, save slot, save / load / new, track groups |
| PERFORM | `build/screens/perform.png` | big BPM and bar, the song grid with play heads and cues, current and cued row, the scene on the row, the throws, the six mute groups in big type, the track mute line |

The view map (SHIFT = L1 or X, plus a direction):

```
            PROJECT              GROOVE   SCENE
  PERFORM   SONG    CHAIN   PHRASE   INSTRUMENT   TABLE
```

Select cycles SONG, CHAIN, PHRASE, INSTRUMENT, TABLE, GROOVE, SCENE,
PROJECT. The mini map in the bottom right corner shows where you are.

## 6. Tests

`src/tracker/tests/run_trk.sh` builds with clang on the Mac and runs:

- `trk_song_test`: defaults, save/load round trip byte for byte, corrupt and
  wrong header files refused, slot save through the HAL, names and helpers.
- `trk_seq_test`: tick lengths, notes on the exact sample in 64 and 7 frame
  blocks, 30 seconds at 100 BPM with no drift, cues on BAR / CHAIN END / NOW,
  a scene cue applying its mutes and latched throws, grooves (swing, skip,
  loop), external clock, HOP FF, song loop back, mute / solo / group mute,
  chain and phrase loop playback, stop.
- `trk_fx_test`: every implemented command above, in a phrase and in a
  table, and that the unimplemented ones are harmless.
- `trk_perf_test`: the whole key scheme through `pt_app_keys` and
  `pt_app_tick`: navigation, insert, nudge, cut, double tap new, jumps,
  solo left/right, the mute hold/latch rule, selection, copy, paste,
  interpolate, clone, note off entry, the FX list, play per view, preview,
  project edits and save/load, Select+Start, PERFORM cues, groups, throws,
  scene cue with latched FX, leaving PERFORM, and that `pt_app_render`
  always fills its buffer.
- `trk_screens_test`: the font, every view rendered to PNG and PPM, the
  redraw cost, and that `pt_app_draw` skips when nothing changed.

It ends with a syntax check of trk/ and ui/ as rv32imafc with `-nostdinc`
and the bundled musl headers (Apple clang cannot emit RISC-V code, the real
build uses the SDK's riscv64-unknown-elf-gcc).

Everything is plain C99: no malloc, no doubles, no OS calls outside
`pt_hal_*`, nothing in the audio path but integer and float math.
