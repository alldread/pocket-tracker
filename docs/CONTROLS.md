# Pocket Tracker controls

The Pocket has a d-pad and eight buttons: A, B, X, Y, L1, R1, Select and
Start. The tracker uses the Dirtywave M8's key language (EDIT, OPTION,
SHIFT, PLAY) so every combo in the M8 manual works the same way here. If you
know the M8, read the first table and you are done. If you do not, read on;
everything is written for a beginner.

## The buttons and their M8 names

| Pocket button | M8 key | What it is for |
|---|---|---|
| D-pad | DIRECTION | move the cursor; with a modifier held, change a value or jump |
| A | EDIT | insert a value, change a value (hold A and press a direction), "yes" |
| B | OPTION | copy, jumps (hold B and press a direction), "no" |
| L1 | SHIFT | view navigation (hold L1 and press a direction), selection, paste |
| X | SHIFT too | the same as L1, for one handed use (right thumb) |
| Start | PLAY | play and stop, cue in PERFORM |
| Select | (none on the M8) | cycles through the views: SONG, CHAIN, PHRASE, INSTRUMENT, TABLE, GROOVE, SCENE, PROJECT, MIXER |
| R1 | (none) | PERFORM only: hold it and press a direction, A or B to mute a group of instruments |
| Y | (none) | PERFORM only: hold it and press A, B, X or a direction to throw an effect while you hold it |

Where this document says "SHIFT" you can press L1 or X. "Hold A + RIGHT"
means press and hold A, then tap RIGHT, then let go of A.

## Values are hex

Numbers on screen are hexadecimal, two characters: 00 to FF is 0 to 255.
A is 10, B is 11 ... F is 15. Velocity goes 00 to 7F (0 to 127). The bottom
line of the screen shows the decimal value and a one line explanation of
whatever the cursor is on, so you do not have to convert in your head.

## Finding your way: the views

Hold SHIFT and press a direction to move around this map (the small dots in
the bottom right corner show where you are). Select steps through the same
views in a ring.

```
            PROJECT  MIXER   GROOVE   SCENE
  PERFORM   SONG    CHAIN   PHRASE   INSTRUMENT   TABLE
```

- SHIFT + RIGHT from SONG opens the chain under the cursor; from CHAIN it
  opens the phrase under the cursor; from PHRASE it opens the instrument
  used on that step; from INSTRUMENT it opens the instrument's table.
- SHIFT + LEFT goes back the same way. From SONG it enters PERFORM (the M8's
  live mode). From PERFORM, SHIFT + LEFT or SHIFT + RIGHT returns to SONG.
- SHIFT + UP from SONG opens PROJECT, from CHAIN opens MIXER (where the M8
  keeps it), from PHRASE opens GROOVE, from INSTRUMENT opens SCENE. SHIFT +
  DOWN goes back down. On the top row SHIFT + LEFT / RIGHT walks PROJECT,
  MIXER, GROOVE, SCENE.

## Editing (every grid view: SONG, CHAIN, PHRASE, TABLE, GROOVE, SCENE)

| Do this | What happens | M8 |
|---|---|---|
| D-pad | move the cursor | DIRECTION |
| A (tap) on an empty cell "--" | insert the last value you edited or deleted | EDIT |
| A (tap) on a mute or FX box in SCENE | toggle it | |
| Hold A + LEFT / RIGHT | change the value in small steps (1, or a semitone on notes) | EDIT + LEFT/RIGHT |
| Hold A + UP / DOWN | change the value in big steps (16, or an octave on notes); on an FX command cell this steps through the command list eight at a time | EDIT + UP/DOWN |
| A, A (double tap) | make a brand new, unused chain (in SONG), phrase (in CHAIN), instrument (on the I column), table (on the value of a TBL or TBX command) or groove (on the value of GRV or GGR) | EDIT + EDIT |
| Hold A + press B (or hold B + press A) | delete the cell. On an empty note cell this inserts a note OFF. In INSTRUMENT and PROJECT it resets the value to its default | EDIT + OPTION |
| Hold B + UP / DOWN | SONG: jump 16 rows. CHAIN: previous / next chain in this track. PHRASE: previous / next phrase in the chain. INSTRUMENT, TABLE, GROOVE: jump 16 items. SCENE: jump 16 | OPTION + UP/DOWN |
| Hold B + LEFT / RIGHT | SONG: solo every track to the left / right of the cursor. CHAIN and PHRASE: previous / next track. INSTRUMENT, TABLE, GROOVE: previous / next item | OPTION + LEFT/RIGHT |

### Selecting, copying, pasting, cloning

| Do this | What happens | M8 |
|---|---|---|
| Hold SHIFT, tap B | start a selection at the cursor. Move the d-pad to grow it. Hold SHIFT and tap B again to cancel | SHIFT + OPTION |
| B (tap) while selecting | copy the selection and leave selection mode | OPTION |
| Hold A + B while selecting | cut the selection (copy and clear) | EDIT + OPTION |
| Hold SHIFT, tap A | paste the copied block at the cursor (same view only) | SHIFT + EDIT |
| Hold SHIFT, tap A while a single column is selected | interpolate: fill the rows between the first and last value with a straight line | SHIFT + EDIT |
| Hold A + UP / DOWN while selecting | nudge every selected value | EDIT + UP/DOWN |
| Hold B + UP / DOWN with notes selected (PHRASE) | randomise the selected notes up or down | OPTION + UP/DOWN |
| Hold SHIFT, tap B, then tap A (keep SHIFT held) | clone: copy the chain / phrase / instrument / table / groove under the cursor into a new number and use that | SHIFT + OPTION then EDIT |
| Hold SHIFT, tap B, then double tap A | deep clone a chain: new chain and new copies of all its phrases | SHIFT + OPTION then EDIT EDIT |
| INSTRUMENT: hold SHIFT, tap B / tap A | copy the whole instrument / paste it over the current one | SHIFT + OPTION / SHIFT + EDIT |

### Names

On the NAME line of INSTRUMENT or PROJECT: hold A + LEFT / RIGHT picks the
letter position, hold A + UP / DOWN changes the letter. A + B clears it.

## The SYNTH knob panel (INSTRUMENT view, SYNTH instruments)

A SYNTH instrument opens as a knob panel styled after a classic hardware synth front panel, the
Snow instead of the parameter list: the display shows the instrument
(A006 LEAD), the selected knob's name and value (000 to 255) with a bar,
and six knobs with LED rings. The 16 knobs sit on three pages: OSC (osc1
wave, pulse width, hypersaw, spread, osc2 wave, osc2 tune), FILT (balance,
sub, noise, cutoff, resonance, filter envelope amount) and AMP (attack,
decay, sustain, release). The lit LED on the left shows the page.

| Do this | What happens |
|---|---|
| LEFT / RIGHT | pick the knob (runs on to the next or previous page) |
| UP / DOWN | previous / next page |
| Hold A + LEFT / RIGHT | turn the knob by 1 |
| Hold A + UP / DOWN | turn the knob by 16 |
| Hold A + B | reset the knob to 128 |
| Hold A + Start | preview the instrument |
| Hold B + LEFT / RIGHT | previous / next instrument (the PRG- / PRG+ LEDs light) |
| B (tap) | switch to the full list (NAME, TYPE, VOLUME, TABLE ...) and back |

Turns go through the same edit as the list, so they save with the song and
reach the synth straight away.

## The DRUMS page (INSTRUMENT view, DRUM instruments)

A DRUM instrument opens as a drum machine in the same cream and wood look:
the nine pads (KICK, SNARE, CLAP, HAT, OPEN, TOM, RIM, PERC, CRASH, the lit
one is the drum on screen), sixteen step buttons in four 808 colours, and
five knobs: tune, decay, tone, level and send. A step's LED is white where
this drum hits, pale where the drum's own track holds another note, and the
bar under the steps follows the step that plays.

The page is a kit over the song row you came from (the status line says
`ROW 03 T2`: the row, and the track this drum lives on). Every DRUM track
plays one phrase at that row and chain position, and each drum lives on its
own track, so a snare never replaces a kick: a hit goes to the track that
already holds that drum there; a drum's first hit takes the first DRUM
track with an empty phrase there (an empty song cell gets a chain and a
phrase on the spot, repeated up to the chain position), else the first
drum track with nothing on that step. Only when every drum track has a note
on that step does the hit land on the page's own phrase and replace what
sits there (the message says REPLACES A NOTE). The demo gives you four DRUM
tracks (T1, T2, T5, T6); a new song has two (T1, T2), and the PROJECT view
sets any track's group to DRUM for more.

It lives in INSTRUMENT, not as a phrase view, because that is where the M8
puts an instrument's sound: PHRASE, then L1 + RIGHT on a drum's step lands
here with that row loaded, and the phrases stay the truth (every hit is a
normal note you can see and edit in PHRASE, and the MIXER meters follow the
track each drum is on). A drum's sound is picked by its slot number (pad =
slot mod 9, the KICK in 00, 09, 12 or 1B), so a hit is written with the
pad's own instrument; a pad that has none yet gets a fresh DRUM instrument
named after it, at the engine's stock knobs, the first time you add a hit
or turn a knob.

| Do this | What happens |
|---|---|
| UP / DOWN | the row: pads, steps, knobs |
| LEFT / RIGHT | move along the row (on the pads row: pick the drum) |
| A on a step | the drum's hit on or off (a note on the drum's own track; the message says which) |
| Hold A + B on a step | remove the drum's hit |
| A on a pad | hear it |
| Hold A + LEFT / RIGHT on a knob | turn it by 1 (UP / DOWN: by 16) |
| Hold A + B on a knob | back to the drum's stock value |
| L1 (or X) tap / R1 | previous / next drum, as hold B + LEFT / RIGHT |
| Hold B + UP / DOWN | previous / next phrase in the chain |
| B (tap) | switch to the full list and back |
| Start | play the phrase, looped, or stop |

Turns go through the same edit as the list, so they save with the song and
reach the engine at once. Steps after a new or removed hit that leave the I
column empty get their instrument written in, so they keep their drum.

## The BASS page (INSTRUMENT view, BASS instruments)

A BASS instrument opens as a silver acid box: the WAVE switch (SAW / SQR),
SUB (on / off), GLIDE (two lights: short, long), six knobs (cutoff,
resonance, env mod, decay, drive, level) and a small keyboard, C1 to C7,
that lights the note the bass is playing right now.

| Do this | What happens |
|---|---|
| LEFT / RIGHT | pick the switch or the knob along its row |
| UP / DOWN | between the switches and the knobs |
| A on a switch | flip it: WAVE SAW (00) / SQR (80), SUB off / on, GLIDE off / on (60) |
| Hold A + LEFT / RIGHT | turn what is picked by 1 (UP / DOWN: by 16); switches turn too, for the in between values |
| Hold A + B | back to the bass engine's stock value |
| Hold A + Start | hear the instrument |
| B (tap) | switch to the full list and back |

Everything goes through the same edit as the list (P0 cutoff, P1 res, P2
env, P3 decay, P4 glide, P5 sub, P6 wave, P7 drive, P8 level), so it saves
with the song and reaches the engine at once. WAVE reads SAW below 60 and
SQR from 60 up; the wave knob runs on from square to a narrow pulse.

## MIXER

A mixing desk in the same cream and wood look as the SYNTH panel: one strip
per track with its name (the first instrument its chains play, or its
group), an LED meter of what the track is playing right now, a fader and M
(mute) and S (solo) buttons with LEDs. The top line shows PLAYING or
STOPPED, the tempo and the bar, or the last message.

| Do this | What happens |
|---|---|
| LEFT / RIGHT | pick the strip (it becomes the current track everywhere); RIGHT past T8 opens the master page |
| Hold A + UP / DOWN | move the fader by 16 |
| Hold A + LEFT / RIGHT | move the fader by 1 |
| Hold A, then press B | mute / unmute the strip (the M LED goes red) |
| Hold B, then press A | solo / unsolo the strip (the S LED lights) |
| Hold B, then SHIFT / Start | the tracker's hold to mute / solo, as everywhere |
| Start | play from the song cursor, or stop |
| Select | next view (SONG); SHIFT + DOWN back to CHAIN |

The fader is the track's level, 00 to FF, with E0 = unity (0 dB) like the
M8 and FF a touch louder. It saves with the song, and the VT1 .. VT8
commands move it from a phrase. Drums and the CPU keys take a fader move on
their next note, everything else at once. The meters of the drums, bass and
CPU keys read the real signal; samples, hardware keys and the synth play on
the hardware, so their meter is an estimate from the note and the fader.

### The MIXER's master page

RIGHT past T8 turns the desk into a list of the master knobs, the ones that
shape the whole mix rather than one track: the plate reverb (SIZE, TONE,
PRE, LEVEL), the Juno chorus (MODE, DEPTH, TONE), LEVEL, the STUTTER length,
and the mix knobs DUCK (how far the bass, keys and synths dip on each kick),
DUCK REL (how fast they come back), DUCK SYN (how much of the dip the chip's
synths take), GLUE (the bus compressor, 00 off), TILT (80 flat, lower turns
the lows up, higher the highs), AIR (an 8 kHz shelf, 00 off), WIDE (the
pad and lead spread over two voices, left and right, 00 off), SPREAD (the
top end of the drums opened out left and right, hats and clap, with the mono
sum untouched so it plays the same on one speaker, 00 off) and DRIVE (a soft
clip on the kick's peaks before the compressor sees them, so it rounds
instead of pumping, 00 off). Each row shows
the byte and a bar; a star marks a knob moved off the byte it ships with,
and the line under the list says in plain words what the knob under the
cursor does.

| Do this | What happens |
|---|---|
| UP / DOWN | pick the knob |
| Hold A + LEFT / RIGHT | move it by 1 |
| Hold A + UP / DOWN | move it by 16 |
| Hold A, then press B (or B, then A) | put the shipped byte back |
| LEFT | back to the strips, on T8 |
| Select | next view (SONG); the MIXER opens on its strips next time |

The knobs save with the song (format 4; songs saved before it load with the
shipped bytes) and reach the engine the moment they move. The plate, the
chorus, LEVEL, GLUE, TILT, AIR, SPREAD and DRIVE shape the CPU sounds only
(drums, bass, CPU keys): the chip's synth, hardware keys and samples join
the stream after them, and take DUCK SYN and WIDE instead. The help line
says CPU SOUNDS on each of those knobs.

## Playing (editing views)

| Do this | What happens | M8 |
|---|---|---|
| Start | SONG: play all tracks from the cursor row, or stop. CHAIN: play this chain on its track, looped. PHRASE, INSTRUMENT, TABLE, GROOVE: play the current phrase, looped. SCENE: cue the scene. PROJECT: play from the song cursor | PLAY |
| Hold LEFT + Start (SONG, while playing) | cue the whole row: every track jumps to it at the quantize point | LEFT + PLAY |
| Hold SHIFT + Start | play all tracks from the song cursor, from any view (or stop) | SHIFT + PLAY |
| INSTRUMENT: hold A + Start | preview the instrument (a C-4 on the current track) | EDIT + PLAY |
| Hold B, then press SHIFT | mute the current track while you hold both. Let go of B FIRST to keep it muted. Let go of SHIFT first to unmute | OPTION + SHIFT |
| Hold B, then press Start | solo the current track the same way (B first to keep it) | OPTION + PLAY |
| Hold B and SHIFT, tap Start | clear every mute and solo | OPTION + SHIFT + PLAY |

The order matters on purpose, exactly like the M8: SHIFT then B starts a
selection, B then SHIFT mutes.

## PERFORM mode (a stage mode: M8 live mode plus more)

Enter it with SHIFT + LEFT from the SONG view, or Select + Start from any
view. Leave it with SHIFT + LEFT, SHIFT + RIGHT or Select + Start again. In
PERFORM nothing you press edits the song: the buttons play the set.

The screen shows the tempo and the bar in big type, the song grid with each
track's play head, the row that is playing and the row that is cued, the
scene on the cursor row, the seven effect throws and the six mute groups in
big letters. Cues land at the LIVE QUANTIZE point from PROJECT: CHAIN END
(the current chain finishes first, the M8 default), BAR (the next bar
line), or IMMEDIATE (the next step).

| Do this | What happens | M8 live mode |
|---|---|---|
| D-pad | move the cursor over the song grid (rows and tracks) | DIRECTION |
| Start | cue the chain under the cursor on that track | PLAY |
| Hold LEFT + Start | cue the whole row (every track) | LEFT + PLAY |
| A | cue the whole row too, one button | (new) |
| Hold B + UP / DOWN | jump 16 rows | OPTION + UP/DOWN |
| Hold B + LEFT / RIGHT | solo everything left / right of the cursor | OPTION + LEFT/RIGHT |
| Hold B, then SHIFT | mute the cursor track; let go of B first to keep it | OPTION + SHIFT |
| Hold B, then Start | solo the cursor track; let go of B first to keep it | OPTION + PLAY |
| Hold B and SHIFT, tap Start | clear all mutes and solos | OPTION + SHIFT + PLAY |
| Hold Select + UP / DOWN | previous / next scene: the cursor jumps to its row and the scene is cued (its mutes and latched effects land with it) | (new) |
| Hold R1 + UP | mute / unmute the DRUMS group | (new) |
| Hold R1 + DOWN | BASS group | (new) |
| Hold R1 + LEFT | KEYS group | (new) |
| Hold R1 + RIGHT | SAMPLES group | (new) |
| Hold R1 + A | SYNTH group | (new) |
| Hold R1 + B | MIDI OUT group | (new) |
| Hold R1 + X | open every group again | (new) |
| Hold Y + A | FILTER SWEEP while held | (new) |
| Hold Y + B | TAPE STOP while held | (new) |
| Hold Y + X | STUTTER while held | (new) |
| Hold Y + UP | REVERB WASH while held | (new) |
| Hold Y + DOWN | DELAY throw while held | (new) |
| Hold Y + LEFT | LOW CUT (drop the lows) while held | (new) |
| Hold Y + RIGHT | HIGH CUT (drop the highs) while held | (new) |

A group is the instrument kind of the instrument playing on a track
(drums, bass, keys, samples, synth, MIDI out); the PROJECT view shows which
group each track belongs to. Mute groups stay muted until you press the
combo again. Throws stop when you let go of Y. A scene can latch throws so
they stay on while that scene plays (set them in the SCENE view).

## The PROJECT readout (Pocket)

Four dim lines at the bottom of PROJECT, made once a second:

- `MAX 62% DROPS 0  DRAW 3% COPY 1% IDLE 35%`: MAX is the highest one second audio load since
  Start; DROPS counts the times the audio ran dry since Start (an audible gap: 0 is a clean play);
  DRAW, COPY and IDLE are the share of the last second spent drawing the screen, copying it out,
  and waiting for the display. The song stopping (or Stop) redraws the page once, so after the demo
  ends the line shows the whole play.
- `SONG D.. G.. MIX D.. G..`: the slowest screen draw and the longest gap between frames, on SONG
  and on the MIXER.
- `NOW 58% AVG 41% D3 B18 K3 C1 P20 F9 S54 PK..`: the audio load in the last second and since boot,
  then each part's share (drums, bass, keys, chorus, plate, fx, sum) and the output peak.
- `SY 48000 SKIP 0 FIFO ..`: the FPGA synth's own counters.

## Scenes

A scene is a song row plus a mute mask and latched throws, with a name. Make
them in the SCENE view: hold A + direction on the ROW column, tap A on a
track digit to mute that track in the scene, tap A on an effect letter to
latch it (S sweep, T tape, U stutter, R reverb, D delay, L low cut, H high
cut). A scene counts as made the moment you give it anything (a row, a mute,
an effect, or a paste), and from then on it shows its name and PERFORM stops
on it. Start cues the scene from the SCENE view; in PERFORM, Select + UP /
DOWN walks through the scenes you made.

## Project

PROJECT holds TEMPO (hold A + direction; big steps are 10 BPM), TRANSPOSE,
the default GROOVE, LIVE QUANTIZE, the song NAME, the SAVE SLOT (0 to 9),
SAVE (tap A), LOAD (double tap A), NEW (double tap A), DEMO and the group of
each track. The song loads from slot 0 at boot when there is one.

The DEMO row picks one of the two built in songs (hold A + LEFT / RIGHT) and
a double tap on A loads it, replacing whatever is in memory (save first):
POCKET HOUSE is the demo track, MIX CHECK is the same sounds arranged for
listening to the mix: the kick alone, then the bass, hats, clap, keys, lead
and pad join one at a time (two rows each), everything together, then each
sound alone for a row. It stops by itself after 172 seconds, and its fifteen
scenes (KICK, +BASS ... PAD ALONE) jump to each stage from PERFORM.

## Grooves (swing)

Swing is a groove: a list of tick counts per step. 06 06 is straight, 07 05
is swing, 08 04 is hard swing, 04 04 04 is triplets, 00 skips a step. In the
GROOVE view hold A + UP / DOWN to move ticks between a step and the next one
(the pair keeps its total), hold A + LEFT / RIGHT to change one step only.
GRV xx in a phrase picks a groove for that track, GGR xx for all tracks.

## USB keyboard (when docked)

Arrows = d-pad, X = A (EDIT), Z = B (OPTION), Shift = SHIFT, Space = Start,
Tab = Select, C = R1, V = Y.

## Where we deliberately differ from the M8

- Two SHIFT buttons (L1 and X). The M8 has one.
- Select cycles the views in a ring; the M8 only navigates with SHIFT +
  direction (that works here too).
- Select + Start toggles PERFORM from anywhere; the M8 only toggles live
  mode with SHIFT + LEFT from the song view (that works here too).
- In PERFORM the EDIT key (A) cues the row instead of editing, and the
  d-pad is only a cursor. The M8 keeps editing in live mode.
- R1 mute groups, Y effect throws, the scene list and Select + UP / DOWN
  are additions.
- PLAY in the SCENE view cues the scene.
- EDIT + UP / DOWN on an FX command cell steps through the command list
  (the M8 opens a help view); the command's help line is always in the
  footer instead.
- Song rows loop back to the start of the contiguous block of chains when a
  track reaches an empty cell (the M8 says "loops back to the beginning of
  its list of chains"; the block rule is what makes isolated sections
  below the song loop on their own).
- No touchscreen, no MIDI mapping views, no file browser: songs live in
  the ten save slots.
- Not implemented yet: track reordering (UP + UP on row 00), bookmarks
  (OPTION x3), render selection to an instrument, note fill modes, the
  FX commands listed as "not yet" in `docs/TRACKER.md`.
