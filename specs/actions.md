# Actions

**Every change the player makes that an automation records in ACTIONS goes through one call:** the screen builds the
action's parameters and makes it through the action layer, which checks what the action needs, makes the change (an
edit through the edit memory, a change of what plays) and hands it to a recording, if one runs in ACTIONS. A playback
of an ACTIONS slot ([ui/screens/automations.md](ui/screens/automations.md)) makes the same actions through the same
layer, with the same checks, and records nothing. So an action played back does exactly what the hand did, on any
screen but where it names one. The playground has the same layer, the same actions, numbers, parameters and checks
([playground.md](playground.md)).

The file that keeps them is [files/automations.md](files/automations.md) (version 2).

## Results

| Result | What happened | By hand | Played back |
|---|---|---|---|
| OK | made | recorded (in ACTIONS) | goes on |
| SKIP | already so: nothing changed (a mute already on, a cursor move of nothing, the same value set again) | nothing recorded | goes on |
| NOT MET | what it needs is not there (below): nothing changed | the screen refuses it as ever | stops: `AUTOMATION 03 CAN'T GO ON` |
| FULL | the edit memory refused the change | `MEMORY FOR EDITS IS FULL`, as ever | stops: `AUTOMATION 03 CAN'T GO ON` |

- **Only what was made is recorded:** an action skipped or refused leaves nothing in the automation.
- **No action is a switch:** each carries the state it set (on or off, a value, a place), never "the other one", so a
  playback sets things to what they became when recorded, whatever they are now.
- **An action of another length than its own** (below), or a number this firmware does not know (a later firmware's),
  is not met.

## Numbers

**Each action's number and its parameters are fixed for good;** a new action takes the next free number (111 on).
Parameters are bytes, little-endian where a value takes two or more, signed where the table says ±. An action's
parameters are 32 bytes at most.

### Targets

The transport and the mutes name what they act on in one byte:

| Byte | Target |
|---|---|
| `00`-`EF` | a song (its number) |
| `FE` | the keys' song (played with no song at all) |
| `F8` | the EDITOR's pattern (its loop) |
| `F9` | LOOPS |
| `FA` | DJ |
| `FB`, `FC` | DJ's left and right decks (numbered, named by no action yet) |

The transport's target is what plays or is held: the EDITOR's pattern, LOOPS, DJ, the song held, else the current
song. The tracks' mutes and solo name the song held (the EDITOR's pattern: `F8`); while LOOPS or DJ plays, the
current song's ([ui/controls.md](ui/controls.md#homes-combination)). LOOPS' own mutes and solos name `F9`.

### FX setups

An FX setup is named by its record: kind `21` (a song) and the song's number (`FE` THE KEYS, the keys' song), kind
`22` (LOOPS) or kind `23` (DJ), number `00` ([files/store.md](files/store.md#a-record)).

## FIELD_SET

**One action sets one value kept in a record:** an instrument's parameter, an FX setup's knob, switch or routing, a
mixer field, a setting, a pattern's size, a song's property, LOOPS' properties and a loop's SHIFT. Its parameters:

| Bytes | Field |
|---|---|
| 0 | the record's kind; bit 7 kept (a question the change raised, answered), read past |
| 1 | the record's number |
| 2 | the item (below) |
| 3-4 | the field (below) |
| 5- | the value, signed, in as many bytes as it takes (1-4) |

So FIELD_SET is 6 to 9 bytes. The field's own setter checks what it needs and does what a change of it does besides,
as a hand's turn would (the sound told, a property's toast); a kind, item or field it does not know is not met.

| Kind | Number | Item | Field | Value | Needs |
|---|---|---|---|---|---|
| `01`-`06` an instrument (DX7, JUNO-106, TB-303, SAMPLER, FUSION, CHIP) | the cartridge | the slot | the parameter's first bit in the slot's record ([files/instruments.md](files/instruments.md)); LEVEL too; FUSION's PATTERN its field 0 | the parameter's value | the cartridge of that kind, the slot holding an instrument, its engine having the parameter (a sampler's sample is `SAMPLE_SET`) |
| `21` / `22` / `23` an FX setup | its number | `FF` | a knob: its FX command's code ([files/commands.md](files/commands.md#mixer-and-fx-0x80-0xbf)), or `0100` + its byte in the setup (a knob with no code); `0200` + the effect: its switch; `0300`: ROUTING | the knob's value; the switch on 1 / off 0; ROUTING GLOBAL 0 / SENDS 1 | the setup there (a song: it exists); ROUTING not DJ's |
| `21` / `22` an FX setup's mixer | its number | a column: a track or loop `00`-`0F`; LOOPS' `10`: the NEW column (a new loop's, kept in RAM) | the mixer field: 0 LEVEL, 1 PAN, 2 DUCK, 3 CHORUS, 4 DELAY, 5 REVERB | the field's value | the column there |
| `30` the settings | `00` | `00` | 125: KEYS THROUGH FX / DRY | 0 THROUGH FX, 1 DRY | — |
| `30` | `00` | `FE`: the KEYS column of FX's mixer | the mixer field (0 LEVEL: KEYS GAIN) | LEVEL in dB (−24..+12), the others the field's value | — (one for every setup) |
| `30` | `00` | `10`-`1F`: a GATE pattern | its step, 0-15 | 0 OFF, 1 ON, 2 X2, 3 X3, 4 X4 | — |
| `20` a pattern | `FF` (the EDITOR's), or the pattern the EDITOR is on | `00` | 0 TRACKS, 1 ROWS, 2 EDIT STEP | 1-16, 1-128, 0-16 | the EDITOR open |
| `21` a song | the song (`FE`: THE KEYS' TEMPO and SWING, from FX) | `FE` | the song record's byte ([files/songs.md](files/songs.md)): 12 TEMPO, 14 TICKS A ROW, 15 ROWS A BEAT, 16 SWING, 17 AT THE END, 18 LOOP FROM | as the record keeps it | the song there; the value in its range (LOOP FROM within the order) |
| `22` LOOPS | `00` | a loop | `0010`: its SHIFT | the SHIFT in rows | the loop there |
| `22` LOOPS | `00` | `FE`: the properties | 0 TEMPO, 1 SWING, 2 LENGTH, 3 GRID, 4 QUANTIZE, 5 MONO LEGATO, 6 COUNT-IN, 7 the keys' MONO / POLY; 8 + a mixer field: a new loop's default | as the record keeps it ([files/loops.md](files/loops.md)) | LENGTH within the most rows; GRID: no loop and the stage empty |

## The actions

**Needs** is what an action's check asks besides its parameters being in range and what it names being there (a
loop, a track, a song, a pattern, a cartridge, a slot, a setup); "—" is nothing more. **(E)**: the EDITOR open, on the
pattern it is on. **A count-in:** LOOPS' changes to the loops (cuts, delete, double, clear, the stage cleared or filled
from a loop, a pattern or a set loaded) are not met while LOOPS counts in, as the hand's are refused. **An action that
made something new carries the number it made** and needs it to come out under that number again, so no later action
naming that number reaches something else. "The clipboard" is the player's: a playback copies into it and pastes from
it as the hand does.

### The transport, the mutes, the notes, FX

| # | Action | Parameters | Needs | Does |
|---|---|---|---|---|
| 1 | `FIELD_SET` | 6-9 B ([above](#field_set)) | the field's own | sets one value kept in a record |
| 2 | `MUTE` | target, track `00`-`0F`, bit 0 on (LOOPS: bit 1 at the next bar line) | the target the one the mutes act on now (LOOPS: the loop there) | mutes or unmutes a track (a loop; at the bar line while the loops play: it waits there, and the same action again calls the wait off) |
| 3 | `SOLO` | target, track or `FF` none (LOOPS: the loop + `40` off + `80` at the bar line) | as `MUTE` | solos a track (a loop), or none |
| 4 | `NOTE_ON` | note 12-127, velocity | — | plays the note on the current instrument, as the keys do; a playback's goes out over MIDI OUT as the keys' notes did |
| 5 | `NOTE_OFF` | note | the automation's own note (played back) | lets it go |
| 6 | `INSTRUMENT_PICK` | cartridge, slot | the cartridge there | the current instrument (LOOPS' TAKE ITS INSTRUMENT) |
| 7 | `FX_RESET` | setup's kind, number; the effect | — | the effect's knobs back to their defaults (an edit) |
| 8 | `CURSOR` | ± rows, ± tracks | (E), the place within the pattern | moves the EDITOR's cursor |
| 9 | `WRITE_NOTE` | note, volume (`FF`: none) | (E) | writes the note at the cursor with the current instrument, as a key with REC on |
| 10 | `PLAY` | target, then: a song: its position, row, flags (bit 0 SONGS' play mode takes hold, bit 1 a resume, from where it paused); `F8`: rows from the cursor's row (±), 0, flags (bit 1 a resume, bit 2 a song playing that pattern hands over on its row); `F9`: the row, 1 after the count-in (else at once), flags (bit 1 a resume); `FA`: 0, 0, bit 1 (a resume) | a song: positions to play; `F8` from a row: (E) (its loop playing already: skipped); a resume: that target held; `F9` after the count-in: the loops armed (playing already: skipped) | starts what the target names |
| 11 | `PAUSE` | target | — (that target not playing: skipped) | pauses it |
| 12 | `REWIND` | target | — (that target not held: skipped; LOOPS: not met) | back to its start (HOME + PLAY) |
| 13 | `STOP_TO_START` | target | — (as `PAUSE`) | stops it, back to its start (PLAY held; LOOPS' PLAY while they play) |
| 14 | `JUMP` | target; a song: a position; LOOPS: the row it lands on | it plays; a song: the position within its order (the one it is at: skipped) | a song on to that position as the row ends (PLAYBACK's K1 while playing); LOOPS to that row, reached the nearer way round (a jump back is no new pass) |
| 15 | `CUT_BEGIN` | — | — | the CUT: silent ([ui/controls.md](ui/controls.md#cut)) |
| 16 | `CUT_END` | — | the automation's own CUT (played back) | heard again |
| 17 | `SOLOS_TO_MUTES` | target | — (no solo: skipped) | every track but the soloed one muted, no solo (LOOPS: a solo waiting for the bar line dropped too) |
| 18 | `NOTE_PRESSURE` | note, the gain its pressure gives it (Q8, 2 B) | the automation's own note (played back) | a held key pressed harder: its note louder |
| 19 | `NOTE_BEND` | the bend, ± in 1/64 of a semitone (2 B, ±128: ±2 semitones) | — | bends the keys' notes, those sounding and those to come (MIDI's pitch bend) |
| 20 | `PUNCH_BEGIN` | punch-in 0-15 (white key 1-16) | — | starts it, replacing one running ([ui/screens/fx.md](ui/screens/fx.md)) |
| 21 | `PUNCH_HOLD` | punch-in | — (another or none running, or held on already: skipped) | holds it on (ARP): it runs on until its key stops it |
| 22 | `PUNCH_END` | punch-in, 1 replaced by the next `PUNCH_BEGIN` (no let-go of its own) | — (another or none running: skipped; played back: the automation's own punch-in) | ends it |
| 23 | `BYPASS_BEGIN` | setup's kind, number | — | what plays passes the setup's effects by |
| 24 | `BYPASS_END` | setup's kind, number | the automation's own BYPASS (played back) | the effects heard again |
| 25 | `CUT_EFFECTS_OFF` | setup's kind, number | — (none on: skipped) | every effect of the setup off (the CUT held 2 s; an edit) |
| 26 | `FX_MOVE` | setup's kind, number; the effect (SENDS' ◆ too); the place in the chain it goes to | not DJ's; neither it nor the effect at that place fixed (LIMITER, DUCK, METRONOME; under SENDS, CHORUS, DELAY, REVERB) | swaps the two effects' places (FX's MOVE, a place at a time) |

### LOOPS

None needs LOOPS on screen but `ARM`: a playback's LOOPS actions sound as on LOOPS whatever the screen (the stage's
keys through the selected loop's mix, LOOPS' effects and lanes). The loops' play, pause, jumps and mutes are the
transport's (target `F9`); their mix and properties are `FIELD_SET`s.

| # | Action | Parameters | Needs | Does |
|---|---|---|---|---|
| 27 | `LOOP_SELECT` | loop, or `FF`: + NEW LOOP | — | selects it |
| 28 | `LOOPS_ALL_ON` | — | a loop | every loop heard, no solo, the waits dropped |
| 29 | `LOOPS_ALL_OFF` | — | a loop | every loop muted, no solo, the waits dropped |
| 30 | `LOOP_CUT` | loop, row | no count-in | its CUT at that row ([ui/screens/loops.md](ui/screens/loops.md#cut)) |
| 31 | `LOOP_UNCUT` | loop | no count-in (not cut: skipped) | its CUT removed |
| 32 | `LOOP_QUANTIZE` | loop, 0 ROW / 1 2 ROWS / 2 3 ROWS / 3 4 ROWS | — | its notes quantized |
| 33 | `LOOP_INSTRUMENT` | loop, cartridge, slot, 1 MONO / 0 POLY | — | its instrument and MONO / POLY |
| 34 | `LOOP_MOVE` | loop, the place it goes to | both there | moves it (a place a click), the selection with it |
| 35 | `LOOP_DELETE` | loop | no count-in | deletes it, the loops after it moving up |
| 36 | `LOOPS_DOUBLE` | — | a loop; no count-in; twice the length within the most (the stage too big for twice: skipped, refused as by hand) | doubles the length |
| 37 | `LOOPS_CLEAR` | — | a loop; no count-in | every loop gone, the stage emptied, the length kept |
| 38 | `STAGE_POWER` | 1 on / 0 off | — | the stage on or off (ARP's tap) |
| 39 | `STAGE_MODE` | 0 OVERDUB / 1 OVERWRITE | the stage on | its mode |
| 40 | `STAGE_CLEAR` | — | no count-in (empty and on: skipped) | the stage emptied, on |
| 41 | `STAGE_TO_LOOP` | loop, or `FF` a new loop; the number it makes | the stage holding notes; a new loop: fewer than 16, the number it makes the loops' count; the storage not busy | the stage kept as that loop or into it (REC), with the keys' instrument and MONO / POLY; the stage off after |
| 42 | `STAGE_FROM_LOOP` | loop | no count-in; the stage taking its notes | the loop's notes onto the stage (EDIT), its instrument and MONO / POLY the keys'; the stage on, OVERDUB |
| 43 | `LOOPS_TO_PATTERN` | pattern, 1 a new one | a loop; a new one: the number still free | SAVE TO PATTERN |
| 44 | `LOOPS_FROM_PATTERN` | pattern; the timing it took: TEMPO (2 B), TICKS A ROW, ROWS A BEAT, SWING | no count-in | LOAD FROM PATTERN |
| 45 | `SET_STORE` | set, 1 a new one | a new one: the number still free | STORE AS A SET (a new set named `LOOPS 03`) |
| 46 | `SET_LOAD` | set | no count-in | LOAD A SET |
| 47 | `SET_RENAME` | set, its name as the set's record keeps it (12 B) | — | renames it |
| 48 | `SET_DELETE` | set | — | deletes it |
| 49 | `ARM` | the play position's row | LOOPS on screen, the stage on, the loops not playing, no count-in (armed already: skipped) | arms the loops: the first key starts them |
| 50 | `DISARM` | — | — (nothing armed, or a count-in: skipped) | `CANCELLED` |
| 51 | `COUNT_IN_CANCEL` | — | — (no count-in: skipped) | the count-in ended, the loops disarmed |
| 52 | `STAGE_REST` | 1 on / 0 off | — | CONTROL mode (SEQ's tap): the stage rests, its notes let go; off, it plays again |
| 53 | `STAGE_NOTE_ON` | note, velocity, its key 0-26, the row (stopped: where it is written) | the stage on, not resting; the loops playing, or stopped with the keys inserting (else not met); its key down already: skipped | a stage key: heard at once, written where QUANTIZE lands it, or stopped at the row, as long as it is held |
| 54 | `STAGE_NOTE_OFF` | its key | the automation's own key (played back) | lets it go |
| 55 | `LOOPS_NOTE_ON` | note, velocity, its key | — | a key on LOOPS with the stage off while the loops play: heard through LOOPS' keys, written nowhere |
| 56 | `LOOPS_NOTE_OFF` | its key | the automation's own key (played back) | lets it go |

On armed LOOPS the first key is `PLAY` (target `F9`, from the play position, at once) and that key's
`STAGE_NOTE_ON`, at one time.

### Edit modes, the EDITOR

| # | Action | Parameters | Needs | Does |
|---|---|---|---|---|
| 57 | `EDIT_BEGIN` | the mode: 1 the note editor, 2 INSTRUMENTS' edit mode, 3 SONGS' order; the song (3), else 0 | — | an edit mode held as by hand: the edit memory keeps what the edits change from here ([ui/saving.md](ui/saving.md)), without opening anything on screen |
| 58 | `EDIT_END` | the mode, 1 kept / 0 dropped | the automation's own mode (played back) | keeps the changes, or puts them back (SONGS' order: the patterns made in it go too) |
| 59 | `CELL_SET` | ± rows, ± tracks from the cursor; the cell: what it holds (bits: 1 a note, 2 a volume, 4 an instrument, 8 commands), note, cartridge, slot, volume, its commands' count, 4 commands (2 B each, as the pattern keeps them); what it lacks 0 | (E), the place within the pattern (the cell as it is: skipped) | writes the cell whole: a knob on a cell, the note editor's changes, a chord's notes past the first, LFO's note off or clear |
| 60 | `TAKE_CELL_INSTRUMENT` | — | (E), an instrument there | the instrument of the cell under the cursor (else its track's there) the current one (ENV held; TAKE ITS INSTRUMENT) |
| 61 | `EDITOR_REC` | 1 on / 0 off | (E), no real-time take under way (so already: skipped) | the EDITOR's REC: the keys write step by step |
| 62 | `BLOCK_COPY` | a block (below) | (E), the block within the pattern | the block into the clipboard |
| 63 | `BLOCK_CUT` | a block | as `BLOCK_COPY` | into the clipboard, then cleared |
| 64 | `BLOCK_PASTE` | a block: its corner where it lands | as `BLOCK_COPY`; a block copied | pastes the clipboard there |
| 65 | `BLOCK_PASTE_MIX` | a block | as `BLOCK_PASTE` | pastes it into the empty parts of the cells there |
| 66 | `BLOCK_CLEAR` | a block | as `BLOCK_COPY` | clears it |
| 67 | `BLOCK_MOVE` | a block; x, y: the rows and tracks it moves (±) | as `BLOCK_COPY` | moves it, where it was emptied |
| 68 | `BLOCK_SWAP` | a block; x, y | as `BLOCK_COPY` | swaps it with the cells where it goes |
| 69 | `BLOCK_TRANSPOSE` | a block; x: semitones (±) | as `BLOCK_COPY` | transposes its notes (TRANSPOSE: a click an action) |
| 70 | `BLOCK_INTERPOLATE` | a block | as `BLOCK_COPY`; 2 rows or more | interpolates its values |
| 71 | `ROW_INSERT` | a block: its first row the cursor's, its tracks those acted on | as `BLOCK_COPY` | inserts rows |
| 72 | `ROW_DELETE` | a block | as `BLOCK_COPY` | deletes rows |
| 73 | `BLOCK_SET` | its corner and size (4 B, below); the note editor's line: the operation, its value (3 B), the line's command (2 B), the kind it becomes (4 B), its engine | as `BLOCK_COPY` | the note editor's turn on a block ([ui/screens/editor.md](ui/screens/editor.md)) |
| 74 | `PATTERN_OPEN` | pattern `00`-`FD`, the row and track the cursor was put on | — | the EDITOR on that pattern (shown when the EDITOR is), the cursor there |
| 75 | `PATTERN_EMPTY` | the row and track the cursor was put on | — | the EDITOR's own pattern emptied (8 × 64: NEW PATTERN), the EDITOR on it |
| 76 | `PATTERN_LOAD` | pattern `00`-`FD`, the row and track | — | the pattern copied into the EDITOR's own, the EDITOR on it (`PATTERN 03 LOADED`) |
| 77 | `PATTERN_STORE` | pattern `00`-`EF`, 1 a new one | not the one shown; a new one: the number still free | the EDITOR's pattern copied there (from its own, that one emptied), the EDITOR following it, the cursor kept |

**A block** is its corner, in rows and tracks from the cursor (±), then its rows less 1 and its tracks less 1 (4 B),
then x and y (2 B; 0 where the action has none): 6 B. Each block action needs the block within the pattern.

### INSTRUMENTS

None needs a screen: each acts on the cartridge and slots it names. `DELETE`, `MOVE` and `SWAP` carry the answer to
UPDATE REFERENCES? (1 updated).

| # | Action | Parameters | Needs | Does |
|---|---|---|---|---|
| 78 | `SAMPLE_SET` | cartridge, slot, sample | a sampler's slot holding an instrument | its sample, played whole (as the pick does) |
| 79 | `RENAME` | cartridge, slot or `FF` (the cartridge), the name (12 B, 0 after it) | the slot holding an instrument | renames it |
| 80 | `SLOTS_COPY` | cartridge, first slot, last slot | — | up to 4 slots into the clipboard |
| 81 | `SLOTS_PASTE` | cartridge, slot | slots copied, of the cartridge's kind | pastes them from that slot |
| 82 | `SLOTS_INIT` | cartridge, first, last | — | a new instrument's values (a sampler's keeps its sample; an empty slot of it stays empty) |
| 83 | `SLOTS_DELETE` | cartridge, first, last, references | — | deletes them (FAVORITES': the favourites, their sources kept) |
| 84 | `SLOTS_MOVE` | cartridge, from, to, references | the slot from holding one, the slot to empty | moves it |
| 85 | `SLOTS_SWAP` | cartridge, a, b, references | slot a holding one | swaps the two |
| 86 | `SAMPLE_REPLACE` | cartridge, slot, sample | a sampler's slot holding an instrument | REPLACE SAMPLE: a new instrument of that sample (its name following where it was the old sample's) |
| 87 | `SAMPLE_INSTRUMENT_NEW` | cartridge, slot, sample | a sampler's empty slot | a new instrument of that sample |
| 88 | `CARTRIDGE_NEW` | its kind (`01`-`06`), the number it made | it comes out under that number | NEW |
| 89 | `CARTRIDGE_CLONE` | cartridge, the number it made | not FAVORITES; it comes out under that number | CLONE (named as the hand's: its name, then `2`) |
| 90 | `CARTRIDGE_MOVE` | cartridge, to, references | the player's (`00`-`EF`); `to` free, `EF` at most | MOVE |
| 91 | `CARTRIDGE_DELETE` | cartridge, references | the player's | DELETE |
| 92 | `FAV_ADD` | cartridge, first, last | — (`FB` holding them already, or full: skipped) | ADD TO FAVORITES |
| 93 | `FAV_REMOVE` | cartridge, first, last | — (not there: skipped) | REMOVE FROM FAVORITES |
| 94 | `FAV_SET` | FAVORITES, its slot, the instrument (cartridge, slot) | a FAVORITES cartridge; the instrument there | sets that favourite (the current instrument following) |

### SONGS, PLAYBACK

None needs a screen. Which song is current is not an action: `PLAY` names its song and position.

| # | Action | Parameters | Needs | Does |
|---|---|---|---|---|
| 95 | `SONG_NEW` | its first pattern (`FF`: a new one), the song's number made, the new pattern's (else `FF`) | they come out under those numbers | NEW SONG |
| 96 | `SONG_CLONE` | song, the number it made | it comes out under that number | CLONE (its name, then `2`) |
| 97 | `SONG_MOVE` | song, the song at its new place | — | moves it in the list |
| 98 | `SONG_DELETE` | song, 1 its patterns too | — | deletes it (patterns other songs or FUSION instruments use stay) |
| 99 | `SONG_RENAME` | song, the name (16 B, 0 after it; empty: `NO NAME`) | — | renames it |
| 100 | `SONG_ORDER` | song, the change (0 a position's pattern set, 1 the position doubled, 2 taken out, 3 a pattern put in after it), the position, the pattern | — | one change of its order (EDIT on the order: inside its `EDIT_BEGIN`) |
| 101 | `PATTERN_NEW` | the number it made, tracks, rows less 1 | it comes out under that number | a new pattern (the order's NEW PATTERN) |
| 102 | `PATTERN_CLONE` | pattern, the number it made | it comes out under that number | a copy of it |
| 103 | `SONGS_PLAY_MODE` | 0 ONE PLAY, 1 REPEAT SONG, 2 PLAY NEXT | — | SONGS' play mode, at once on a song playing |
| 104 | `UNLOAD_SONG` | — | a song held | UNLOAD SONG |
| 105 | `SONG_STEP` | +1 / −1 | a song or the EDITOR's pattern held | a row on or back (PLAYBACK's SELECT) |
| 106 | `SONG_SPEED` | a share of its TEMPO × 65536 (3 B) | as `SONG_STEP` | PLAYBACK's SPEED |
| 107 | `SONG_VOLUME` | dB, ±, +6..−24; −25 OFF | as `SONG_STEP` | PLAYBACK's VOLUME |

### Added later

| # | Action | Parameters | Needs | Does |
|---|---|---|---|---|
| 108 | `FUSION_NEW` | cartridge, slot, 1 FILL / 0 EMPTY, the instrument it fills with (cartridge, slot), the pattern number it made | a FUSION cartridge; the slot empty (or its pattern empty); the pattern comes out under that number; FILL: the instrument there | a new FUSION instrument and its pattern ([ui/screens/instruments.md](ui/screens/instruments.md)) |
| 109 | `STAGE_ERASE` | the row erased (`FF`: none), the row the play position goes to | the loops stopped, the stage on, not in ADJUST, the pattern recorder closed, no song recording, no count-in | LOOPS' eraser (LFO held + ALGORITHM), a click an action |
| 110 | `STAGE_PATTERN` | the instrument (cartridge, slot), the 4 rows' notes (0: the row above's), each row's 16 steps on (2 B each), each row's ties (2 B each), NOTE LENGTH, STEPS 4-16: 24 B | the instrument's cartridge there (or the current instrument); a step on; the stage taking it | the pattern recorder's REC: the pattern onto the stage in place of what it held, in that instrument, POLY when it fills more than one row ([ui/screens/loops.md](ui/screens/loops.md#the-pattern-recorder-arp)) |

## What is not an action yet

The other screens' and controls' changes have no action: in ACTIONS they are not recorded, and the recording goes on
([ui/screens/automations.md](ui/screens/automations.md#what-actions-records)). DJ's controls, SETTINGS (but KEYS
THROUGH FX / DRY and the KEYS column, from FX), RECORD LIVE, the EDITOR's real-time takes and RECORD PATTERN, AUTO LEVEL
ALL, a stage key's pressure written as its volume, and the arpeggiator's switch and settings among them. Never
actions: SAVE, a REVERT of any kind, BACK TO BUILT-IN.
