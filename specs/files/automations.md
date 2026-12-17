# Automations

AUTOMATIONS' file ([../ui/screens/automations.md](../ui/screens/automations.md)): 16 slots, each a recording at its
times: the FM-1's input as it was worked (CONTROLS, version 1), or the actions the player made (ACTIONS, version 2,
[../actions.md](../actions.md)). **Kind 0x32**, number 00: one file of the kind, **its records its slots' parts**, sub =
the slot × 16 + the part (slot 0-15, part 0-15). An empty slot has none. Each part is a record of at most 4 KB (a
4,080-byte payload), so a slot holds about 64 KB (the edit memory holds less); a recording rewrites only its slot's last
part, and a slot is copied or cleared by its parts.

## Versions

**A part's version is its record's** ([store.md](store.md#a-record)): **1** a CONTROLS slot's, **2** an ACTIONS slot's.
A slot's parts are all of one version, the one of the mode it was recorded in; the FM-1 reads both, and a slot plays
as its part 0's version says, whatever the record mode is now. A recording writes its slot anew in its own version.

- **An FM-1 that reads only version 1** reads a version 2 slot as empty (`EMPTY` on the grid) and keeps its records as
  they are, as any version it does not read.
- **The EDITOR page reads version 1** ([../editor.md](../editor.md)): a file holding a version 2 part is a version it
  cannot read, shown dim and kept as it is ([../editor.md](../editor.md#fm-1)).

## The parts

Both versions lay out a part alike:

| Bytes | Field |
|---|---|
| 0 | part 0 only: the slot's screen, a number fixed for good (each screen's place in HOME's round as it is now; a round ordered otherwise later keeps these numbers): 0 STATUS, 1 SONGS, 2 EDITOR, 3 INSTRUMENTS, 4 PLAYBACK, 5 VISUAL, 6 FX, 7 LOOPS, 8 DJ, 9 SETTINGS. Version 1: the screen it was recorded on (another number: it plays on the screen AUTOMATIONS was opened from); version 2: the screen its first action was made on, the grid's label alone |
| then 2 | the events in this part, little-endian |
| then | the events, bit-packed: whole events in each part (the next part starts on a byte with the next event); the last byte padded with 0 |

**The events** are one after another, bits taken from each byte's bit 0 up (as the instruments' packed fields); a
time counts on across a part's end. An event is its time, then what happened:

| Time since the event before (the first: since time 0) | Bits |
|---|---|
| `0` + 5 bits: 0-31 ms (several in one pass: 0) | 6 |
| `10` + 8 bits: 32-287 ms | 10 |
| `110` + 12 bits: 288 ms to 4,383 ms | 15 |
| `1110` + 16 bits: 4,384 ms to 69,919 ms | 20 |
| `1111` + 24 bits: 69,920 ms on (16,847,135 ms, 4.7 h, at most) | 28 |

The prefix's bits come first (a 1 a step, then the 0 that ends it, none after four 1s), then the number, from its
least significant bit; the time is the class's first plus the number. A slot's length is its last event's time. A part
cut short (an event running past its last byte) ends the slot there: nothing is read past a part's last byte.

## Version 1: CONTROLS

After its time, an event is a control:

| Action | Bits |
|---|---|
| `0` + 6 bits: pressed: key 0-26 (F-3 .. G-5), button 27-40 (OCT-, OCT+, FX, SEL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC) | 7 |
| `10` + 6 bits: let go (the same numbers) | 8 |
| `11` + 3 bits the knob (0 SELECT, 1 ALGORITHM, 2-5 K1-K4, 6 PRESETS; 7 kept) + 4 bits its clicks, −8 to +7 (two's complement, never 0) | 9 |

**A part closes** once its next event, at its longest (37 bits), might not fit: when its head (3 B in part 0, 2 B
after) and its events' bits plus 37, in bytes rounded up, would pass 4,080, the event starts the next part. So two
writers of the same events write the same bytes.

**Presses and releases are explicit** (never toggles), so a stream cut or copied anywhere leaves no key down: playback
lets go at its end of all it holds, and a release of what is not down is skipped. A press or release of 41-63 and
knob 7 are kept for later: a reader skips such an event. A note is about 4.4 B (pressed 250 ms after the event before,
held 180 ms), busy playing about 1 KB a minute.

## Version 2: ACTIONS

After its time, an event is an action:

| Field | Bits |
|---|---|
| the action's number ([../actions.md](../actions.md#the-actions)), 0-254; 255: a second byte follows, the number 255 + it (up to 510) | 8 (+ 8) |
| its parameters' length in bytes: 0-14, or 15: two bytes of length follow | 4 (+ 16) |
| the parameters, a byte at a time | 8 each |

- **The number and the length are apart,** so any number takes any length, and a reader passes an action it does not
  know by its length: new actions need no new version. Played back, an action this firmware does not know, or longer
  than 32 bytes, stops the playback there ([../ui/screens/automations.md](../ui/screens/automations.md#an-actions-slot)).
- **Parameters** are each action's own, fixed for good ([../actions.md](../actions.md)): values in the files' fixed
  numbers (an instrument's parameter by its place in the slot's record, an effect's knob by its FX command's code, a
  song's property by its byte), never by where a screen shows them, so a screen laid out anew later plays the same
  automations. `FIELD_SET` writes its value in as many bytes as it takes ([../actions.md](../actions.md#field_set)).
- **Every held action is closed by its own action in the stream:** a note's `NOTE_OFF`, the CUT's `CUT_END`, a bend
  back to 0, a punch-in's `PUNCH_END`, `BYPASS_END`, the stage's and LOOPS' keys let go, `STAGE_REST` off, an edit
  mode's `EDIT_END`; a recording's end writes those still open at its time (an edit mode as kept). An end of something
  held before the recording began is left out, so no end in a slot lacks its start.
- **A part closes when its next event does not fit:** when its head (3 B in part 0, 2 B after) and its events' bits with
  the next event's, in bytes rounded up, would pass 4,080, the event starts the next part. An event's length is known
  before it is written, so two writers of the same events write the same bytes.
- **Sizes:** a note about 8.5 B (`NOTE_ON` with its note and velocity, then `NOTE_OFF` with its note, 250 ms and
  180 ms apart), against version 1's 4.4 B; a value set 8-12 B (`FIELD_SET`); a cursor move about 4.3 B.

**The EDITOR** keeps the file as a system item ([../editor.md](../editor.md)); an FM-1 that does not read the kind
keeps the records as they are.
