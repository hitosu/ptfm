# Proposal: automations of actions

Status: **settled** (2026-12-17); its specs lead: [../actions.md](../actions.md), [../files/automations.md](../files/automations.md),
[../ui/screens/automations.md](../ui/screens/automations.md), which say what is built where the work went otherwise
(section 10). Drafted 2026-12-07, for **1.3** (the whole version). It will change [../files/automations.md](../files/automations.md) (version 2),
[../ui/screens/automations.md](../ui/screens/automations.md), [../ui/saving.md](../ui/saving.md) (an automation's
edits), [../files/settings.md](../files/settings.md) (the record mode), [../ui/controls.md](../ui/controls.md) (ARP's
play of an automation: HOME, ARP and its white key again stop it; ACTIONS slots start where they are),
[../open-questions.md](../open-questions.md) (the keys' pressure in AUTOMATIONS: settled by `NOTE_PRESSURE`, `KEY_PRESSURE`, `TAKE_PRESSURE`), the screens whose changes become actions (LOOPS, the EDITOR, INSTRUMENTS, DJ, SONGS, PLAYBACK, FX and the transport), the
playground, the EDITOR page (the system item, converting version 1) and the manual.

**An automation records what the FM-1's controls did, not the controls:** each change of what is heard or what is
kept, as an action with its parameters, at its time. Played back, the actions are made again without the controls,
so they work on any screen: a LOOPS performance of mutes, solos and notes plays on while VISUAL is shown, and the
player's own controls work alongside it. An automation of the EDITOR's work is written relative to the cursor
("these notes here, 4 rows down, these notes here"), so it can be played on any pattern, at any place.

**Two record modes,** a switch on AUTOMATIONS: **ACTIONS** (the above) and **CONTROLS**, the keys, buttons and knobs
as they were worked, as automations were recorded before; those are now actions too ([section 3](#record-modes)).
One file version holds both; the automations recorded before 1.3 are converted by the EDITOR page.

## 1. What is recorded

In ACTIONS; CONTROLS records the controls as they are ([section 3](#record-modes)).

- **Anything that changes what is heard or what is kept;** nothing that only changes what is shown. Moving between
  screens, scrolling, paging, the menus and lists opening, the help, the hold layers and the views are not recorded.
  Two exceptions, as what later actions work from: the EDITOR's cursor moves ([section 4](#4-targets)), and the
  copies (a block, instrument slots) that a paste takes.
- **SAVE, REVERT, REVERT ALL and BACK TO BUILT-IN (a revert of a built-in) are never recorded.** An automation's
  changes are edits as the player's are: SAVE keeps them, REVERT drops them. A save is made in silence: an
  automation saving would cut its own music. **A REVERT (any), BACK TO BUILT-IN, or the references question answered
  YES ends the recording there** (`AUTOMATION 03 RECORDED: 0:42`): the actions after it would be recorded on what it
  changed, and played without it they would act on something else. A SAVE does not end it (it changes nothing
  played back).
- **What a gesture resolved to is recorded, not the gesture.** REC on LOOPS is recorded as the job it did (arm,
  send the stage...); a tap or a hold as the action it was; MOVE and SWAP once, where they were put down (LOOPS' MOVE, redrawn at each click, as `LOOP_MOVE` at each click
inside its `EDIT_BEGIN`; its SEL held + SELECT step with no mode); TRANSPOSE as
  each click is heard (a `BLOCK_TRANSPOSE` a click); a pick through a list as the item picked. A gesture left with HOME (nothing changed)
  records nothing. **What pauses what plays as a side of something else** (a preview: ARP's row preview, PLAY on a
  pattern list, RECORD PATTERN's PLAY; REC in the EDITOR while a song plays; LOOPS' pattern recorder opening) is
  recorded as a `PAUSE` before it, so the pause is heard on playback whether the preview is or not. **What an
  unrecorded control changes as a side** is recorded as the actions it amounts to: leaving LOOPS (for any screen but
  FX) as `DISARM`, `COUNT_IN_CANCEL`, ADJUST's and MOVE's `EDIT_END` dropped, the stage keys' `STAGE_NOTE_OFF`s and the
  LOOPS keys' `LOOPS_NOTE_OFF`s; FX taking the keys (a tap of FX on LOOPS) as those `_OFF`s; an instrument's
  AUTO LEVEL (a slot's) as the `PARAM_SET` LEVEL it took. **The arpeggiator's notes are recorded as the notes it played,** not its switch or the keys held;
  the keys' octave is in each note, and the keys' octave shift (OCT- / OCT+ on the keys) is not recorded (on FX they switch an effect: `FX_SWITCH`).
- **A value is recorded as what it was set to,** not the knob's clicks: a sweep is a run of values, and the knobs'
  acceleration and SEL's coarse steps play no part in playback. **A value's reset (LFO) is recorded as the value it
  took.**
- **A question's answer is part of its action:** the action is recorded as it was answered, and an answer that changed
  nothing (KEEP, CANCEL, HOME) records nothing. Playback asks nothing. **A question the recording holds no answer to**
  (one that was not asked when it was recorded: the EDITOR's pattern holding notes, a pattern stored over, a shorter
  pattern dropping notes) **is a precondition not met:** the playback stops before it, nothing lost. The references
  question: YES writes to flash at once, a save, so only NO is recorded ("references left" below); an action that
  would need YES fails on playback.
- **Edit modes are recorded as they are heard:** each change as its action when it is made (LOOPS' ADJUST:
  `LOOP_SHIFT` at each click; INSTRUMENTS' edit mode:
  `PARAM_SET`, `SAMPLE_SET`, `FUSION_PATTERN_SET`; the note editor: `CELL_SET` / `BLOCK_SET`, heard from the next
  row; GATE's EDIT: `GATE_STEP` as each step changes, its knobs as `FX_KNOB`; FX's MOVE: `FX_MOVE` at each place;
  SONGS' order: `SONG_ORDER` at each change). **An edit mode is held by the playback as by the hand:** `EDIT_BEGIN` (the mode: INSTRUMENTS'
  edit mode, the note editor, GATE's EDIT, LOOPS' ADJUST or MOVE, FX's MOVE in a setup, SONGS' order of a song) keeps
  what that mode covers by hand as it is (INSTRUMENTS': every instrument edited in it, whatever PRESETS picks; the note
  editor: every cell changed in it; GATE's: the GATE patterns and knobs, a built-in's copy among them), without
  opening it on screen; `EDIT_END` keeps the changes or drops them, as the mode's own keep (EDIT for INSTRUMENTS, the
  note editor and GATE; SEL for ADJUST and the MOVEs) and HOME do, whatever they hold, its own changes and the player's
  alike. A mode opened before
  the recording has its `EDIT_BEGIN` written at time 0; so has an `ARM` of LOOPS made before it. So the sweeps play on any screen, and no put-back is ever
  written.
- **MIDI's notes and learned controls** are recorded as the actions they make, as the FM-1's own controls are; MIDI's
  start, stop and clock (SYNC EXTERNAL) are not: a playback would start and stop the transport alongside the clock.
  MASTER is never recorded. **Pitch bend** is recorded as `NOTE_BEND` (the keys' bend, as heard); **the sustain
  pedal** as what it does: a held note's `NOTE_OFF` comes when its sound is let go, not when its key went up. A
  **program change** (and its bank select) is the `INSTRUMENT_PICK` it made. The MIDI CONTROLLER's mirror-mode messages
  are the panel's own controls, recorded as they are.

## 2. The action layer

**Every change goes through one call,** `act(id, params)`: the screens call it for the player's controls, the
recorder writes what it is given, and playback calls it again. It checks the action's precondition, makes the change
(an edit through the edit memory, a performance change on the player) and tells the screens, which redraw what they
show of it. A screen does nothing else to the song, the loops, the instruments or the effects.

- **Each action declares what it changes and what it reads** (a knob of an effect of a setup, a cell, a loop's
  mix, the cursor...): COMPACT squashes by it ([section 6](#6-compact)).
- The playground has the same layer, the same actions and the same checks, as everything else.
- **Recording and playback share the main loop with the controls:** the due actions are made at the place in a pass
  where the controls are taken, so an action and a control never interleave.
- An action's number and its parameters are fixed for good once released, as every number of the files is; new
  actions take free numbers.

## 3. Recording

- **Starting and ending are as before:** REC on AUTOMATIONS (on the screen it was opened from), HOME, ARP, REC and a
  white key on any screen; HOME + OP6, or HOME, ARP, REC, ends it. In ACTIONS none of these controls makes an action,
  so nothing has to be held back or taken out at the end (CONTROLS: below).
- **Starting arms it; the recording begins at the first action recorded,** its time 0 (a `PAUSE` a preview causes
  is one). Until then it waits: going to
  another screen, scrolling, opening menus and lists, previews and anything else not recorded neither start it nor
  count in its time, so an automation never begins with the time before its first action (an action heard as
nothing, such as a pick, may still come first). The header shows `AUTO 03` after a red ● from the
  arming on. Ended before any action: `NOTHING RECORDED`, the slot as it was.
- **The screens are free while it records:** going to another screen is not recorded.
**What the end's own control does** (HOME held to OP6 leaving LOOPS: a disarm, a count-in ended, ADJUST or MOVE
  dropped) is written as its actions first; then the **held actions open at its end** ([section 5](#held-actions)) are
  closed in it at that time. **The end of what was
  held before it armed** (a note, a punch-in, a CUT, a DJ pad held on; their pressures) is left out, as version 1
  left such a release out.
- **The slot's label** is the screen its first action needing a screen needs (`EDITOR`), else the screen it was on
  at its time 0 (`LOOPS`), for the player to recognise it and know where to start it; an
  ACTIONS slot's playback does not go there. Settled late, it is written into part 0's head once more at the end (the
  room check allows for that one rewrite of a closed part).
- Everything else as before: the parts written into the edit memory about once a second, `MEMORY FOR EDITS IS
  FULL` and `AUTOMATION 03 IS FULL` ending it, REVERT ALL or a page writing to the FM-1 ending it.

### Record modes

- **A switch on AUTOMATIONS, `RECORD: ACTIONS` / `RECORD: CONTROLS`** (SEL's menu: RECORD MODE, a list of the two;
  the hint line `REC RECORD` reads `REC RECORD KEYS` in CONTROLS; the help's page has a line for it), one for all slots, kept in the settings
  ([../files/settings.md](../files/settings.md)), a change as any setting's; every recording takes it, HOME, ARP,
  REC's included. ACTIONS at first.
- **CONTROLS records the FM-1's input as actions of its own:** `KEY_DOWN` and `KEY_UP` (a key or a button, 0-40 as
  version 1 numbers them; a key with its velocity), `KEY_PRESSURE` and `KNOB` (the knob 0-6, its clicks −8..+7), in the order the FM-1 takes them within a
  pass, MIDI's learned controls as the controls they stand for and MIDI's notes as `MIDI_NOTE_DOWN` / `MIDI_NOTE_UP`,
  MASTER never; the rules of
  [section 1](#1-what-is-recorded) are ACTIONS': CONTROLS records every control as it is, SAVE's too. Its time 0 is
  its first press or turn. **Its first action is `SCREEN`** (the screen it was recorded on, the numbers of
  [../files/automations.md](../files/automations.md)), written by the recorder at time 0, just before the first
  control, so that the controls after it meet the screen they were worked on. No other `SCREEN` is written: the
  screen changes after it are the recorded controls themselves (HOME's combinations), which make them again on
  playback. Its end is taken out as before: HOME's press held back until something shows it is not the end, a HOME
  tapped then OP6, or ARP and REC, removed again.
- **A slot is one mode or the other,** never both (its first part's head says which). The grid labels a CONTROLS
  slot by its length line, `KEYS 0:42` (the label field keeps its 9 characters: the screen alone).
- **A CONTROLS slot works through the screens,** as the player's hands: the cursor, the clipboard, the current
  instrument and the modes open are the player's, and its controls have no preconditions.
- **What CONTROLS is for:** what has no actions yet (SETTINGS, RECORD LIVE), walks through the screens themselves
  (menus, a show of the UI), tests driving the UI.

## 4. Targets

- **An action names what it changes wherever that is cheap:** loop 3, a deck, track 5 of song A2, cartridge 0B slot
  05, the FX setup of a song / LOOPS / DJ / THE KEYS. **Such an action plays on any screen.**
- **A playback's played notes go out over MIDI OUT as the keys' did** (KEYS: on the keys' channel; `NOTE_ON`,
  `STAGE_NOTE_ON`, `LOOPS_NOTE_ON`, `TAKE_NOTE_ON` and their ends); what the loops and songs play goes out under ALL as
  ever, so outside gear hears the performance again.
- **Notes sound the current instrument directly:** `NOTE_ON`, `NOTE_OFF` and `NOTE_PRESSURE` never pass through the
  screen's handling of the keys (no arpeggiator, no writing under the EDITOR's REC, no stage, no punch-ins), as what
  the keys did is already recorded as what it was (section 1).
- **Notes play the current instrument:** an automation of notes plays them with the instrument the player has
  picked, so one melody can be heard on any instrument. **A pick recorded in it picks:** `INSTRUMENT_PICK` changes
  the current instrument on playback as it did when recorded, and the notes after it play that one (the player's
  keys too, as the current instrument is one).
- **"Current" only where being relative is the point: the EDITOR's cursor.** Its moves are `CURSOR` actions (rows
  and tracks, up or down); a note, a cell, a paste land where the cursor is; a block is its corner (rows and tracks
  from the cursor) and its size. **No action moves the cursor by itself:** a move that follows an action (EDIT
  STEP's after a note, a chord's, a moved block's) is recorded as a `CURSOR` of its own, so playback does not depend
  on the player's EDIT STEP.
- **The EDITOR's cursor is shared with the player:** a playback's `CURSOR` moves the player's cursor (the view
  follows), and the player's own moves meanwhile add to the playback's, so its later writes land where both moves
  took the cursor: the player can steer a macro while it plays.
- **A playback has its own clipboard:** it starts as a copy of the player's, and its own copies change only it, so
  the player's copies meanwhile do not change what it pastes.
- **A NEW records the number it made** (a pattern, a set, a song, a cartridge, a loop, FUSION_NEW's pattern): on
  playback a NEW that comes out under another number (another FM-1, other things free) is a precondition not met, so
  no later action naming that number reaches something of the player's.
- **Numbers are those of the moment:** a loop deleted or moved renumbers the loops after it, and the actions after
  it were recorded with the new numbers; played on the same loops, they meet the same.

### Preconditions

**Each action states what it needs** (the tables of [section 8](#8-the-first-actions)). **A screen only where the
action depends on that screen's state:** the EDITOR's cursor actions need the EDITOR open on a pattern; LOOPS' ARM
needs LOOPS open (leaving LOOPS disarms, so a `DISARM` off LOOPS and FX finds nothing armed and is skipped). Every other action plays on any screen. Every edit needs room in
the edit memory; every target named needs to be there.
**An ACTIONS slot has no `SCREEN`:** it plays where it is started, and an action needing a screen that is not open
stops it, so an EDITOR automation lands where the player has put the EDITOR's cursor. `SCREEN` is CONTROLS' alone
([section 3](#record-modes)).
**A playback's LOOPS actions sound as on LOOPS, whatever the screen:** the stage's actions and its notes, and the
notes played on LOOPS with the stage off (`LOOPS_NOTE_ON`), go through the selected loop's mix (on `+ NEW LOOP`
NEW's), LOOPS' effects, lanes and MONO LEGATO as they did when recorded, so a LOOPS performance played back on VISUAL
is heard as it was played. Only arming needs LOOPS on screen. **OVERWRITE follows the screen the player is on, as by
hand:** it erases the stage while LOOPS is shown and rests elsewhere (so an OVERWRITE take played back off LOOPS keeps
the stage's old notes under the new).

**No action is a switch:** each carries the state it set (on, off, a value), never "the other one", so a playback
sets things to what they became when recorded whatever they are now. **An action whose effect is there already is
skipped, not failed** (a `DISARM` with nothing armed, a
`COUNT_IN_CANCEL` with no count-in, a mute already on, an `EDITOR_REC` on with REC already on, as when the player did it first). **An action whose
precondition is not met stops the playback there:** the actions made so far stay made (edits,
unsaved), its held actions are closed. The toast names what was missing where the firmware has room for it
(`AUTOMATION 03 NEEDS THE EDITOR`, `AUTOMATION 03: NO LOOP 09`), else one text for all,
`AUTOMATION 03 CAN'T GO ON`. An action the firmware does not know (a newer firmware's) is not met.

## 5. Playing

- **PLAY on AUTOMATIONS, or HOME, ARP and a white key anywhere, starts it on the screen it is on:** AUTOMATIONS
  closes back to where it was opened from; HOME's combination stays where it is. The header shows `AUTO 03` after a
  green ▶ on every screen until it ends.
- **The player's controls work as ever while it plays:** screens, notes, knobs, edits. It is a second player: two
  changes of one thing, the later stands. Its held actions and the player's are separate. **Its changes are a hand's:**
  on the effect under the player's FX cursor the song's commands stay skipped ([../ui/screens/fx.md](../ui/screens/fx.md),
  "the effect under the cursor is yours"), as for the player's own turns; elsewhere the song's commands go on as they do after a hand's turn.
- **It stops** at its end (`AUTOMATION 03 PLAYED`), at an action not met ([section 4](#preconditions)), at **HOME,
  ARP and its white key again**, or PLAY on AUTOMATIONS with its slot highlighted (`AUTOMATION STOPPED`), and at REVERT
  ALL or a page writing to the FM-1 (`AUTOMATION STOPPED`). CUT silences it as everything else, without stopping it.
- **The player's REVERT (any), BACK TO BUILT-IN or delete of what a playback holds in an edit mode** (its
  `EDIT_BEGIN`: a slot, a loop, a song's order, a GATE pattern, a setup) stops the playback first, its mode closed as
  dropped, then goes ahead, as AUTOMATIONS' REVERT does.
- **The player opening an edit mode on what a playback holds in one** (its `EDIT_BEGIN`'s slot, loop, song's order,
  GATE pattern or setup) stops the playback first, its mode closed as dropped, as a revert of it does.
- **The player leaving LOOPS does what it does by hand** (disarms, ends a count-in): the playback's later actions
  meet that (a `PLAY` after the count-in with nothing armed: not met); its held ADJUST or MOVE is not on screen and
  stays.
- **A playback's own controls never start or stop an automation** (a CONTROLS slot's HOME, ARP and a white key,
  PLAY on AUTOMATIONS): they are skipped.
- **One automation plays at a time.** PLAY on another slot (on AUTOMATIONS, or HOME, ARP and another white key) stops the one playing (what it holds closed) and starts
  the new one. **No recording starts while one plays:** REC on AUTOMATIONS, or HOME, ARP, REC and a white key, says
  `ONE AUTOMATION AT A TIME` (stop the playback first), so a playback's actions never reach a recording; none plays while one records (`ONE AUTOMATION AT A TIME`, as
  before). CLEAR or COMPACT on the slot that is playing, and AUTOMATIONS' REVERT (the whole file), stop the playback first, then do their work, so
  nothing reads a slot while it changes.
- **A CONTROLS slot's first action, `SCREEN`, goes to its screen** (a number no screen has: it stays where it is,
  as before), then its controls come as if pressed by hand: holds by
  their timing, questions answered by its keys, HOME's combinations going to other screens; SAVE pressed in it is
  SAVE (the controls are not filtered). **The player's controls do not stop it either:** both work at once and may
  compete (a key is down while either holds it); it stops as an ACTIONS slot does. KNOB SPEED counts the gaps as
  recorded.
- **A mode of the player's open on what an ACTIONS slot's action changes** is a precondition not met, so the
  player's work is not changed under them: INSTRUMENTS' edit mode on an instrument it has changed or is on, SONGS' order of that song, LOOPS'
  ADJUST or MOVE on that loop, LOOPS' pattern recorder for a stage action, the note editor on that cell or block,
  GATE's EDIT on that GATE pattern, FX's MOVE in that setup, and anything floating under a MOVE or SWAP (INSTRUMENTS'
  slots, SONGS' list, the EDITOR's block) over what the action changes.
- **A question on the screen** holds only the player's keys; the actions go on under it. An action needing
  memory for edits while the memory-full question shows has its precondition (room in the edit memory) not met: the
  playback stops there.
- **Times are milliseconds,** as before. An action that waits for the music carries the wait (a mute or solo at the
  bar line, a DJ load at the bar, a jump at the beat, LOOPS' QUANTIZE landing a note): it lands on the bar, the beat
  or the line wherever playback is.
- While the FM-1 takes no input (a save) its time stands still, as before.
### Held actions

Some actions open something a later one closes: **`NOTE_ON`, `STAGE_NOTE_ON`, `LOOPS_NOTE_ON`, `TAKE_NOTE_ON`** (closed by their
`_OFF`), **`NOTE_BEND`** off centre (back to 0), CONTROLS' **`MIDI_BEND`** off centre (back to centre) and **`MIDI_SUSTAIN`** down (up), **`STAGE_REST`** on (off), **`EDIT_BEGIN`** (`EDIT_END`; closed at an end or a stop as kept), **`TAKE_BEGIN`** (`TAKE_END`; closed at an end or a stop as done, the notes
written kept), **`CUT_BEGIN`, `BYPASS_BEGIN`, `PUNCH_BEGIN`** (their `_END`),
**`DJ_CUE_DOWN`, `DJ_HOLD_DOWN`, `DJ_STOP_DOWN`, `DJ_ROLL_DOWN`, `DJ_FILTER_KEY_DOWN`** (their `_UP`), and CONTROLS' **`KEY_DOWN`**
(`KEY_UP`) and **`MIDI_NOTE_DOWN`** (`MIDI_NOTE_UP`). A recording closes those open at
its end, at that time; a playback closes its own wherever it ends or stops. A wait not yet landed (a mute at the bar,
a DJ load) is dropped when a playback stops. COMPACT keeps a pause whole while a sounding held action is open (a note, a take, a bend off centre, CUT, BYPASS,
a punch-in, a DJ pad) and after a wait ([section 6](#6-compact)); `EDIT_BEGIN` and `STAGE_REST` do not count, so work in an edit mode is
compacted. **What ends a held
action as a side of something else** (another punch-in replacing one held on, REC letting a CUT go) has its end
written by the recorder before it, so every held action is closed by its own action in the file. `PUNCH_HOLD` closes its held `PUNCH_BEGIN` as letting
the key go does: a punch-in held on runs on past a recording's or a playback's end, as by hand, and is no held action
for COMPACT. A `DJ_STOP_DOWN` stays held until its `DJ_STOP_UP`; an end closing it does what its last `DJ_STOP_KEEP`
set (kept stopped, or played on; played on without one), as letting the pad go.

## 6. COMPACT

For an automation of work on the screens; an automation that plays music keeps its time, and the player does not
compact it.

- **The pauses** are shortened as before: every pause longer than the limit (1 s, 0.5 s, 0.3 s) while nothing sounding of the
  automation's is held ([section 5](#held-actions)); the pause after an action that waits for the music (a mute at the
  bar, a DJ load, a jump at the beat, a deck's `PLAY` waiting for the bar, a `TAKE_BEGIN` that starts a count-in, a LOOPS `PLAY` after the count-in) keeps its time, as the
  file does not say when the wait landed.
- **Actions this firmware does not know** (a newer one's) stay as they are, the pauses before and after them whole, and
  no run is squashed across them: what they change and read is not known.
- **Repeated changes of one thing become the last** where nothing sounding of the automation's is held or waited for
  (a sweep under a held note is heard, and stays whole): a run of values of one knob, field or cell becomes its last
  value; moves of the cursor one after another become their sum. The run ends at an action that reads that thing (a
  write after `CURSOR`, a note after `INSTRUMENT_PICK`, a paste after a copy) or changes it otherwise or renumbers
  what names it (`FX_RESET` in a run of `FX_KNOB`s; `LOOP_DELETE`, `LOOP_MOVE`, `SLOTS_MOVE` / `_SWAP`,
  `PATTERN_MOVE`, `DJ_SWAP`), so the end is the same; the action kept takes the last one's time. Each action's declaration says what it
  changes and reads ([section 2](#2-the-action-layer)).
- `AUTOMATION 03 COMPACTED: 0:18`; `NOTHING TO COMPACT` when neither shortened anything.
- **A CONTROLS slot** has its pauses shortened only, as before (a key, a button, a MIDI note, the pedal down or the
  bend off centre held: kept whole): a knob's clicks are never summed (its acceleration counts the gaps).

## 7. The file

Kind 0x32, number 00 as before, **version 2** for every slot: ACTIONS and CONTROLS alike. **Version 1** (the
automations recorded before 1.3) is not read by the FM-1, which keeps its records untouched, as any version it does
not read: the slot shows `OLD` on the grid (its screen's name dark grey) and counts as taken: PLAY, COMPACT, REC, CLEAR,
HOME, ARP and its white key (or with REC) give `AUTOMATION 03 IS OLD`, and nothing on the FM-1 changes it. **The EDITOR page converts it** at READ, losslessly, into a CONTROLS slot (`SCREEN` from its byte 0
at time 0, then each press `KEY_DOWN`, each release `KEY_UP`, each turn `KNOB`, at the same times), written back at WRITE. A version 1 slot whose
version 2 would pass its 16 parts (version 2 takes about 1.7 times its room for knobs, 1.8-2.3 for keys, up to about 2.6 for chords) is cut at its last whole event that
fits, what it holds let go there, and the page says so (`AUTOMATION 03 CUT AT 41:10 TO FIT`).

| Bytes | Field |
|---|---|
| 0 | part 0 only: the slot's label (section 3, as version 1's screen numbers), bit 7 set for CONTROLS; only the grid reads it (a CONTROLS slot's screen is its `SCREEN` action) |
| then 2 | the events in this part, little-endian |
| then | the events, bit-packed as version 1's: whole events in each part, the last byte padded with 0 |

**An event** is its time, in version 1's classes, then its action:

| Field | Bits |
|---|---|
| the action's number, 0-254; 255: a second byte follows, the number 255 + it (to 510) | 8 (+ 8) |
| its parameters' length: 0-14 bytes, or 15: two bytes of length follow (at most what a part holds) | 4 (+ 16) |
| the parameters | 8 a byte |

The number and the length are apart, so any number takes any length. A reader skips an action it does not know by
its length, so new actions need no new version. The numbers, their parameters and their bytes are fixed with the
work, in [../files/automations.md](../files/automations.md). A note costs about 8.5 B (`NOTE_ON` with its note and
velocity, `NOTE_OFF` with its note, 250 ms and 180 ms apart), against version 1's 4.4 B; a value set about 3-9 B
(a `FIELD_SET` of a parameter or a mixer field: kind with the answered flag in its top bit, number, item, field,
value: 8-9 B); a control in CONTROLS about 3.3-4.8 B (version 1: 2.2 B), a busy minute about 2.1 KB. A part
closes when its next event does not fit (its head and its events' bits with the next one's, in bytes rounded up,
past 4,080): its length is known before it is written, so two writers of the same events write the same bytes.

## 8. The first actions

The first version covers the places below; in ACTIONS the other screens' changes are not recorded until their actions
come (CONTROLS records them as the controls). **Needs** is what each action's precondition asks besides room in the edit
memory (every edit) and its named targets being there (a loop, a track, a song, a pattern, a cartridge, a slot, a
sample, a deck's song); "—" is nothing more. Values are the screens' own ranges. A **target** of the transport and
the mutes: a song, the EDITOR's pattern, LOOPS, DJ, or a deck (L / R). **An action that made something new carries the
number it made, and needs it to come out under that number again** ("it comes out under that number"). **An action
that raised a question carries a flag that it was answered** (the answer being the action); an action meeting a
question on playback whose flag is not set is not met ([section 1](#1-what-is-recorded)).
**What an action sets is named by the files' fixed numbers, never by where the screens show it:** an instrument's
parameter by its parameter command's code, an effect's knob by its FX command's code, a mixer field by its mixer
command's code ([../files/commands.md](../files/commands.md)), a property by its place in its record
([../files/songs.md](../files/songs.md), [../files/loops.md](../files/loops.md), [../files/dj.md](../files/dj.md),
[../files/patterns.md](../files/patterns.md)); a value in the step its record keeps. A screen laid out anew later
plays the same automations.
**(F): one generic setter in the file.** Each field's own setter checks its needs (the Needs below) and its refusal
is "not met"; a kind or field this firmware does not know makes the `FIELD_SET` an unknown action (section 4,
section 6). The actions marked (F) set one value kept in a record (performance state
kept in none, such as SONGS' play mode, PLAYBACK's speed and volume, OVERWRITE, keeps its own actions) (a property, a knob, a
mixer field, a parameter, a step, a name), so the file holds them all as one action, `FIELD_SET`: the record's kind
and number (and its item: a slot, a loop, a column, a step), the field (its code or place, as above), the value, and the answered flag of a question it raised (a
shorter pattern, a shorter LOOPS LENGTH). The
tables keep them apart for what each sets and needs; the firmware has one recorder, one dispatcher and one check for
them, and the field's own setter does what a change of it does besides (as a hand's turn would). A setting added
later becomes recordable with no new action. This is for the firmware's room (section 10).

### CONTROLS

The only actions a CONTROLS slot holds ([section 3](#record-modes)); an ACTIONS slot never holds them. None has a
precondition, as they are the player's hands: one that finds nothing to act on (a release or a pressure of what is
not down) is skipped.

| Action | Parameters | Needs |
|---|---|---|
| `SCREEN` | the screen (0 STATUS, 1 SONGS, 2 EDITOR, 3 INSTRUMENTS, 4 PLAYBACK, 5 VISUAL, 6 FX, 7 LOOPS, 8 DJ, 9 SETTINGS; another number: stays where it is) | — (the first action, at time 0, the recorder's) |
| `KEY_DOWN` | a key or button: 0-26 the keys (F-3 .. G-5), 27-40 the buttons (OCT-, OCT+, FX, SEL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC); a key's velocity as read (the top row, which reads none: the velocity it played at, the mean then; the others raw, before SETTINGS' curve: taken through the KEYS VELOCITY of the playback's moment, as the hand's; none from version 1: CONSTANT's) | — |
| `KEY_PRESSURE` | a key 0-19 (the top seven have no pressure), its pressure as read (raw, as `KEY_DOWN`'s velocity) | — (a key not down is skipped) |
| `MIDI_NOTE_DOWN` / `MIDI_NOTE_UP` | a MIDI note 0-127 (as it came, whatever the octave), velocity | — (an up of a note not down is skipped) |
| `MIDI_BEND` / `MIDI_SUSTAIN` / `MIDI_PROGRAM` | the bend's value; the pedal down / up; bank and program | — |
| `KEY_UP` | the same numbers | — (one not down is skipped) |
| `KNOB` | the knob (0 SELECT, 1 ALGORITHM, 2-5 K1-K4, 6 PRESETS), its clicks −8..+7 (never 0); one byte | — |

### The transport, the mutes, the notes

| Action | Parameters | Needs |
|---|---|---|
| `PLAY` | target; a song: its position and row (a resume: where it went on from), and SONGS' play mode taking hold or not (as PLAY on SONGS, or elsewhere); LOOPS: the row, and at once or after the count-in (armed LOOPS' first key: at once; after the count-in needs the loops armed, else not met; at once with the loops armed by the player plays at once); LOOPS' own PLAY while they play is `STOP_TO_START` LOOPS; the EDITOR's pattern: the row it started from, in rows from the cursor's (0 by hand; a song playing the shown pattern hands over on its row); DJ: both decks (taking over what else plays, as the second PLAY by hand) | the EDITOR's pattern: the EDITOR open; a deck: a song on it, not at its end |
| `PAUSE` | target (DJ: both decks; a deck's start waiting for the bar cancelled, as its second tap) | — (nothing playing or waiting: skipped) |
| `REWIND` | target (not a deck; DJ: to the cues) | — |
| `STOP_TO_START` | target | a deck: a song on it |
| `JUMP` | target a song (the one held) or LOOPS; a song: a position (lands as the row ends); LOOPS: a row | it plays (a turn while paused or stopped, PLAYBACK's K1 or LOOPS' ALGORITHM, is no action: the next `PLAY` carries the place); within its order or length |
| `COUNT_IN_CANCEL` | — (LOOPS' count-in: it disarms the loops, as by hand; an EDITOR take's is `TAKE_END` cancelled) | — (no LOOPS count-in under way: skipped) |
| `CUT_BEGIN` / `CUT_END` | — | END: begun by the automation |
| `CUT_EFFECTS_OFF` | setup | — |
| `MUTE` | target, track 00-0F, on / off; LOOPS: now / at the bar | the target playing or held (a song: the one held; LOOPS: a loop there; DJ, a deck: a song on it; the EDITOR's pattern: the EDITOR open on it); the track in it |
| `SOLO` | target, track 00-0F or none; LOOPS: now / at the bar | as `MUTE` |
| `SOLOS_TO_MUTES` | target (a solo waiting for the bar dropped too) | — (no solo on or waiting: skipped) |
| `INSTRUMENT_PICK` | cartridge, slot (a FAVORITES slot: its source, the instrument that plays; LOOPS' TAKE ITS INSTRUMENT: the loop's, with `KEYS_MODE`) | — (an empty slot too: the cursor on INSTRUMENTS walks over them) |
| `NOTE_ON` | note 0-127, velocity 1-127 as heard (as every `*_NOTE_ON`'s: after SETTINGS' curve, CONSTANT or KEYS VOLUME when recorded, the top row's mean included; played back and written as it was) (the current instrument) | — |
| `NOTE_OFF` | note | its `NOTE_ON` the automation's |
| `NOTE_PRESSURE` | note, its pressure (a held key pressed harder: the volume it gave, as heard when recorded; none is written at CONSTANT; on a stage note while the loops play it writes its volume on its lane's row, as by hand) | its note held by the automation (`NOTE_ON`, `STAGE_NOTE_ON` or `LOOPS_NOTE_ON`; a take's of the automation's is `TAKE_PRESSURE`); never written for the arpeggiator's notes, which the key's pressure does not reach |
| `NOTE_BEND` | the bend, ±2 semitones (MIDI's pitch bend: the keys' notes, those sounding and those to come) | — |

### FX and punch-ins

The setup: a song, LOOPS, DJ or THE KEYS.

| Action | Parameters | Needs |
|---|---|---|
| `FX_KNOB` (F) | setup, the knob (its FX command's code; one with no code, as the METRONOME's: its field's place in the setup's record), value | the effect in that setup (DJ's: CHORUS, DELAY, REVERB, LIMITER, METRONOME) |
| `FX_SWITCH` (F) | setup, effect (its number, as ON / OFF's command value names it), on / off | as `FX_KNOB` |
| `FX_RESET` | setup, effect | as `FX_KNOB` |
| `FX_MOVE` | setup, effect (◆ SENDS, effect 10, moves too), its place in the chain (at each place it is moved to) | an effect that moves (not LIMITER, DUCK, METRONOME; in SENDS, not CHORUS, DELAY, REVERB) |
| `FX_ROUTING` (F) | setup, GLOBAL / SENDS | not DJ's |
| `MIX_SET` (F) | setup, a column (a track or loop 00-0F), the field (its mixer command's code: LVL, CHO, DLY, REV, DCK; PAN the tracker's 0x08, `8xx`), value 00-7F (PAN 00-FF) | not DJ's; a send under SENDS; DCK with DUCK on |
| `NEW_MIX_SET` | the field (as `MIX_SET`), value (LOOPS' NEW column: RAM's alone, no edit) | — |
| `KEYS_MIX` (F) | the KEYS column's field (as `MIX_SET`), value (LVL: KEYS GAIN, −24..+12 dB) | — (one for every setup, kept in the settings) |
| `GATE_STEP` (F) | GATE pattern 10-1F, step 0-15, OFF / ON / X2 / X3 / X4 (each time a step changes: a key down, a key up, ALGORITHM's ratchets) | — |
| `GATE_COPY_BUILTIN` | from 00-0F, to 10-1F (inside GATE's `EDIT_BEGIN`, as by hand: HOME drops it) | — |
| `KEYS_PROPS` (F) | TEMPO 3-600 or SWING 50-75 %, its value | — |
| `KEYS_DRY` (F) | THROUGH FX / DRY | — (kept in the settings) |
| `PUNCH_BEGIN` | punch-in 1-16 | — |
| `PUNCH_HOLD` | punch-in 1-16 (held on: it closes the held `PUNCH_BEGIN`, as letting its key go; the punch-in runs on until a `PUNCH_END`) | begun by the automation |
| `PUNCH_END` | punch-in 1-16 | begun or held on by the automation |
| `BYPASS_BEGIN` / `BYPASS_END` | setup | END: begun by the automation |

### LOOPS

The loops' play, pause, jumps and mutes are the transport's (target LOOPS); their mix is `MIX_SET` (setup LOOPS). **(L)**:
needs LOOPS open. **Every action that changes the loops needs no count-in under way** (during one each is skipped, as the hand's is refused), as
stated once here for the table.

| Action | Parameters | Needs |
|---|---|---|
| `LOOP_SELECT` | loop 00-0F, or NEW | — |
| `LOOPS_ALL_ON` / `LOOPS_ALL_OFF` | — | a loop |
| `KEYS_MODE` (F) | MONO / POLY | — |
| `LOOP_SHIFT` (F) | loop, its SHIFT as set (each click: ADJUST's, inside its `EDIT_BEGIN` / `EDIT_END`, or SEL held + ALGORITHM's, with no mode) | — |
| `LOOP_CUT` | loop, row 1..length − 1 | — |
| `LOOP_UNCUT` | loop | — (the loop not cut: skipped) |
| `LOOP_QUANTIZE` | loop, 2 / 3 / 4 ROWS, ROW | — |
| `LOOP_INSTRUMENT` | loop, cartridge, slot, MONO / POLY | — |
| `LOOP_MOVE` | loop, place 00-0F (at each click) | — |
| `LOOP_DELETE` | loop | — |
| `LOOPS_DOUBLE` | — | twice the length within 128 rows (the stage too big for twice: refused as by hand: skipped) |
| `LOOPS_CLEAR` | — | a loop |
| `LOOPS_PROPS` (F) | TEMPO, SWING, LENGTH, GRID, QUANTIZE, MONO LEGATO, COUNT-IN, a new loop's defaults NEW LOOP LEVEL / CHORUS / DELAY / REVERB (GLO's; `+ NEW LOOP` takes the value too); its value (a shorter LENGTH, only planned while GLO is open: one action as GLO closes and cuts, its answer flagged) | GRID: no loops, the stage empty |
| `LOOPS_TO_PATTERN` | pattern 00-EF or NEW (and the number it made) | a loop; NEW: it comes out under that number |
| `LOOPS_FROM_PATTERN` | pattern, the timing it took (TEMPO, TICKS A ROW, ROWS A BEAT and SWING of the song it came from: the current one if it plays the pattern, else the first that does) | — |
| `SET_STORE` | set 00-EF or NEW (and the number it made) | NEW: it comes out under that number |
| `SET_LOAD` | set | — |
| `SET_RENAME` (F) | set, name (16) | — |
| `SET_DELETE` | set | — |
| `ARM` / `DISARM` | ARM: the row the loops start from at the first key | ARM: (L), the stage on, the loops stopped (already armed: skipped); DISARM: — (nothing armed: skipped) |
| `STAGE_POWER` | on / off | — |
| `STAGE_REST` | on / off (CONTROL mode entered: rests the stage; left: it plays again; a held action: the stage rests while the playback or the player's CONTROL mode holds it) | — |
| `STAGE_MODE` | OVERDUB / OVERWRITE | the stage on |
| `STAGE_NOTE_ON` | note, velocity (the current instrument); stopped: the row | the stage on; a note past the stage's room, or the store busy, refused as by hand (skipped, not heard) (as the transport is at playback, as a key would be: playing, landed by QUANTIZE; stopped, written at the play position (the row it carries when recorded stopped), as the insert, its length its hold) |
| `STAGE_NOTE_OFF` | note | its `STAGE_NOTE_ON` the automation's |
| `LOOPS_NOTE_ON` | note, velocity (the current instrument; played on LOOPS with the stage off: heard through LOOPS' keys, written nowhere) | — |
| `LOOPS_NOTE_OFF` | note | its `LOOPS_NOTE_ON` the automation's |
| `STAGE_TO_LOOP` | loop or NEW (and the number it made) | the stage holding notes; NEW: it comes out under that number |
| `STAGE_FROM_LOOP` | loop (its instrument and MONO / POLY become the keys', the current instrument) | — |
| `STAGE_CLEAR` | — | — |
| `STAGE_ERASE` | from row, to row | stopped, the stage on |
| `STAGE_PATTERN` | the instrument (2 B), the 4 rows' notes (0: the row above's), each row's 16 steps on and its ties (u16 each, low byte first), NOTE LENGTH, STEPS 4-16: 24 B | its instrument's cartridge there; a step on in STEPS (it sets the keys' instrument and POLY as the recorder's REC does; the preview's notes going on as the stage's are the hand's only) |

On armed LOOPS **the first key** starts the loops from the play position at once, its note the stage's first: the
recorder writes `PLAY` LOOPS (from that row) and the `STAGE_NOTE_ON` at that moment. **A key during the count-in**
plays freely, written nowhere: `LOOPS_NOTE_ON` / `_OFF`.

### The EDITOR

**(E)**: needs the EDITOR open on a pattern. A block: its corner (± rows, ± tracks from the cursor) and its size
(rows, tracks), within the pattern. **An action that puts a pattern in the EDITOR** (`PATTERN_OPEN`, `PATTERN_LOAD`, `PATTERN_EMPTY`, and the `PATTERN_OPEN`
after `FUSION_NEW`; `PATTERN_STORE` keeps the cursor) carries the row and track the cursor was put on, so the relative actions after
it start where they did. **A real-time take begun before the recording is recorded as notes played,** not as edits: its keys as `NOTE_ON` /
`NOTE_OFF` / `NOTE_PRESSURE` (heard on playback, written nowhere; through the keys' own sound, not the track's as in the take:
 played notes, as the player's keys would be off the take), its end as what it amounts to: the `PAUSE` of the loop
it stops and the `CURSOR` back to the take's first row, so the writes after it land as they did. **A take begun in the
recording** (REC pressed while it records) is the automation's: `TAKE_BEGIN`, its notes as `TAKE_NOTE_ON` / `_OFF` /
`TAKE_PRESSURE` (written where they were, relative to the take's start and the cursor), `TAKE_END`; played back, the
take is made again.

| Action | Parameters | Needs |
|---|---|---|
| `CURSOR` | ± rows, ± tracks | (E), the place within the pattern |
| `TAKE_CELL_INSTRUMENT` | — (the pipette, ENV held, or SEL's TAKE ITS INSTRUMENT: the instrument of the cell under the cursor becomes the current one, on playback whatever is there) | (E), an instrument there (the cell's, else its track's at that row; not a FAVORITES number) |
| `EDITOR_REC` | on / off (the EDITOR's REC: the keys write step by step, PLAY starts a take) | (E) (already so: skipped) |
| `WRITE_NOTE` | note, volume or none (the current instrument; heard as when written by hand) | (E) |
| `WRITE_NOTE_OFF` | — (`===`) | (E) |
| `WRITE_CHORD` | up to 4 notes, volume (the current instrument) | (E), the tracks to the right |
| `CLEAR_CELL` | — | (E) |
| `CELL_VOLUME` | 00-7F or none | (E) |
| `CELL_COMMAND` | slot 1-4, code, value, or none | (E), the code in no other slot of the cell |
| `CELL_SET` | the cell whole: note, instrument, volume, 4 commands (the note editor, at each change) | (E) |
| `TAKE_BEGIN` | its count-in (none, 1 or 2 bars), how it starts (COUNT-IN, KEY: armed, started by the playback's first `TAKE_NOTE_ON`; the player's keys there stay the player's own) (REC on is the `EDITOR_REC` on the recorder always writes just before it, REC on or not then; it stays on after the take, as by hand) | (E), nothing playing (the `PAUSE` before it is recorded) |
| `TAKE_NOTE_ON` | note, velocity (the current instrument), where it was written: rows from the take's first row counted on across its wraps (a take from row 40 of 64, its second pass's row 03: +27), tracks from the cursor's, and REAL TIME's delay | (E), a take of the automation's under way (heard at once, written where it was, whatever the settings now; rows wrap at the pattern's end on playback, as the take did) |
| `TAKE_NOTE_OFF` | note, where its end was written (rows, tracks, as `TAKE_NOTE_ON`), and REAL TIME's key-off tick (`Kxx`) | its `TAKE_NOTE_ON` the automation's |
| `TAKE_PRESSURE` | note, the rows, tracks and volumes it wrote (from the take's first row and the cursor's track; its `Axy`) | its note held by the automation's take |
| `TAKE_END` | done, or cancelled (HOME, PLAY or REC before it started: armed or counting in); the cursor's return to the take's first row is the recorder's `CURSOR` after it, `TAKE_END` moves nothing | a take of the automation's |
| `BLOCK_COPY` | block (into the playback's clipboard) | (E) |
| `BLOCK_CUT` | block (into the playback's clipboard) | (E) |
| `BLOCK_PASTE` / `BLOCK_PASTE_MIX` | — (at the cursor) | (E), a block copied |
| `BLOCK_CLEAR` | block | (E) |
| `BLOCK_MOVE` / `BLOCK_SWAP` | block, ± rows, ± tracks | (E), the place within the pattern |
| `BLOCK_TRANSPOSE` | block, ± semitones | (E) |
| `BLOCK_INTERPOLATE` | block (2 rows or more) | (E) |
| `BLOCK_SET` | block, the line, set to / shifted by | (E) |
| `BLOCK_KEY_TRANSPOSE` | block, note (the first note becomes it) | (E), a note in the block |
| `BLOCK_ADD_COMMAND` | block, code, value | (E) |
| `ROW_INSERT` / `ROW_DELETE` | block (corner and size from the cursor: the rows and tracks it acted on) | (E) |
| `RECORD_PATTERN` | the cells it wrote, from the cursor (its steps counted at the current song's ROWS A BEAT when recorded) | (E) |
| `PATTERN_PROPS` (F) | the EDITOR's pattern (`FIELD_SET`'s number FF: whichever the EDITOR is on), TRACKS 1-16, ROWS 1-128 or EDIT STEP 0-16; its value | (E) |
| `PATTERN_OPEN` | pattern 00-FD, the row and track the cursor was put on (EDIT PATTERN: row 0; from PLAYBACK: the playing row) | — |
| `PATTERN_EMPTY` | — (the EDITOR's own emptied: its NEW PATTERN), the row and track the cursor was put on | — |
| `PATTERN_NEW` | the number it made, its size (tracks × rows: the list's NEW 8 × 64, the order's NEW PATTERN its position's) | it comes out under that number |
| `PATTERN_LOAD` | pattern 00-FD (into the EDITOR's own), the row and track the cursor was put on | — |
| `PATTERN_STORE` | pattern 00-EF or NEW (and the number it made); the EDITOR follows it there, the cursor kept | NEW: it comes out under that number |
| `PATTERN_CLONE` | pattern, the number it made | it comes out under that number |
| `PATTERN_MOVE` | pattern, to | the number free; references left |
| `PATTERN_DELETE` | pattern | references left |

### INSTRUMENTS

None needs a screen. `FUSION_NEW` puts the EDITOR on its new pattern by hand; the recorder writes a `PATTERN_OPEN`
after it, so the EDITOR's actions after it meet that pattern on playback too (played with the EDITOR open: the slot's
label says `EDITOR` once an action needing it follows).

| Action | Parameters | Needs |
|---|---|---|
| `PARAM_SET` (F) | cartridge, slot, the parameter (its parameter command's code for the slot's engine; one with no code, as LEVEL, the envelope levels, a sampler's BASE NOTE or VOLUME, a CHIP's tables: its field's place in the slot's record; the sample is `SAMPLE_SET`), value | the engine has it |
| `SAMPLE_SET` | cartridge, slot, sample 00-FF (played whole, as the pick does: START at its start, END at its end, LOOP OFF) | a sampler's slot |
| `FUSION_PATTERN_SET` (F) | cartridge, slot, pattern | a FUSION slot |
| `EDIT_BEGIN` / `EDIT_END` | the mode (and its loop, setup or song); END: kept / dropped | END: its `EDIT_BEGIN` the automation's (section 1) |
| `RENAME` (F) | cartridge, or cartridge and slot; name (12 / 10) | — |
| `SLOTS_COPY` | cartridge, slots (up to 4; into the playback's clipboard) | — |
| `SLOTS_PASTE` | cartridge, slot | slots copied, of the cartridge's type |
| `SLOTS_INIT` | cartridge, slots | — |
| `SLOTS_DELETE` | cartridge, slots | references left |
| `SLOTS_MOVE` | cartridge, from, to | the slot it goes to empty; references left |
| `SLOTS_SWAP` | cartridge, a, b | references left |
| `SAMPLE_REPLACE` | cartridge, slot, sample | a sampler |
| `SAMPLE_INSTRUMENT_NEW` | cartridge, slot, sample | a sampler's empty slot |
| `FUSION_NEW` | cartridge, slot, EMPTY or FILL with an instrument, the pattern number it made | a FUSION's empty slot; the pattern comes out under that number |
| `CARTRIDGE_NEW` | type (DX7, JUNO-106, TB-303, CHIP, SAMPLER, FUSION), the number it made | it comes out under that number |
| `CARTRIDGE_CLONE` | cartridge, the number it made | not FAVORITES; it comes out under that number |
| `CARTRIDGE_MOVE` | cartridge, to | the player's; the number free; references left |
| `CARTRIDGE_DELETE` | cartridge | the player's; references left |
| `FAV_ADD` / `FAV_REMOVE` | cartridge, slots | FAVORITES there (FULL: nothing changed, nothing recorded; full on playback: skipped, as by hand) |
| `FAV_SET` | favourite's slot, cartridge, slot | FAVORITES (its slots' COPY, PASTE, MOVE and SWAP are `SLOTS_*` on FB; REMOVE is `FAV_REMOVE`) |

### DJ

None needs a screen. DJ's and each deck's play, pause and start, the rewind to the cues and the decks' mutes are
the transport's (target DJ or a deck; a deck's PLAY and PAUSE the state it took, not a toggle). A deck is named by its side, left or right: after `DJ_SWAP` a side holds the other song, and the actions after
it were recorded so. Each changes the stand (one unsaved change, as by hand). The waits (the bar line, the beat, the
LFO's next step) are the action's own; where an LFO is in its swing is not kept, so a playback's may differ. A deck's
place moving on with time is no action. "A song": a song on the deck (else `NO SONG ON THE DECK`, not met).

| Action | Parameters | Needs |
|---|---|---|
| `DJ_LOAD` | deck, song, tempo KEEP / OWN | a song with positions (on a playing deck it waits for the bar) |
| `DJ_LOAD_CANCEL` | deck | — (no load waiting: skipped) |
| `DJ_CUE_DOWN` / `DJ_CUE_UP` | deck | a song; UP: down by the automation |
| `DJ_CUE_RELEASE_MODE` | deck, PLAYS ON / CUE | the automation's CUE down |
| `DJ_SET_CUE` | deck, the place it was set to (position, row: the bar or beat at the hand, at HOLD's or MOVE's cursor) | a song, not at its end |
| `DJ_CUE_JUMP` | deck, NOW / BEAT (to its cue) | a song |
| `DJ_MOVE` | deck, ± bars, ± patterns | a song |
| `DJ_HOLD_DOWN` / `DJ_HOLD_UP` | deck | a song; UP: down by the automation |
| `DJ_HOLD_SCRUB` | deck, ± rows | the automation's HOLD down |
| `DJ_HOLD_SKIP` | deck, ± beats | the automation's HOLD down |
| `DJ_STOP_DOWN` | deck, BRAKE / BACKSPIN / ECHO OUT / REVERB OUT | the deck playing |
| `DJ_STOP_UP` | deck | down by the automation |
| `DJ_STOP_KEEP` | deck, on / off (what letting the pad go will do: kept stopped, or played on; the `DJ_STOP_DOWN` stays open until its `DJ_STOP_UP`, or an end closing it as kept) | the automation's stop down |
| `DJ_LOOP` | deck, PATTERN / REP 4 / REP 2 / REP 1 / FREE 2 / FREE 1 / FREE 1/2 / FREE 1/4, on / off (a FREE pad let go within 250 ms: a tap, written at its press; held longer: `DJ_ROLL_DOWN` / `_UP`) | a song, not at its end |
| `DJ_ROLL_DOWN` / `DJ_ROLL_UP` | deck, length | a song; UP: down by the automation |
| `DJ_TEMPO` (F) | deck, 3.0-600.0 BPM (a reset: the BPM it took) | not the right deck synced; not the main under SYNC EXTERNAL |
| `DJ_FILTER` (F) | deck, −64..63 (0 off) | a song |
| `DJ_FILTER_KEY_DOWN` / `_UP` | deck, on / off (DOWN: the slide starts, 0.5 s at most; UP: it is there) | a song; UP: down by the automation |
| `DJ_VOLUME` (F) | deck, −24..+6 dB or OFF | a song |
| `DJ_KEY` (F) | deck, −6..+6 | a song |
| `DJ_SWAP` | — | a song on a deck |
| `DJ_SYNC` | on / off; on: the multiple taken (the main's BPM, its half or its double) | a song on a deck |
| `DJ_CROSSFADER` (F) | 0-32 | — |
| `DJ_LFO` (F) | FADER / FILTER L / FILTER R / FX, on / off | FILTER L / R: a song on that deck |
| `DJ_LFO_SPEED` (F) | which, 32 BARS .. 1/8 | — |
| `DJ_LFO_SHAPE` (F) | which, 0-5 | as `DJ_LFO` |
| `DJ_LFO_RANGE` (F) | which, its range (as the LFO's own field: 0-3, the FX LFO's 0-1) | as `DJ_LFO` |
| `DJ_LFO_REVERSE` (F) | on / off | — |
| `DJ_LFO_ALL_OFF` | — | — |
| `DJ_PROPS` (F) | CROSSFADER SMOOTH / SHARP, RESONANCE 0-100, FILTER SENDS on / off, FX LFO REVERB / DELAY / CHORUS; its value | — |
| `DJ_RESET` | — | — |

### SONGS

None needs a screen. Which song is current (SELECT on the list) is not recorded: `PLAY` names its song and
position, and the actions taking the current song's timing carry it (`RECORD_PATTERN`, `LOOPS_FROM_PATTERN`); the
EDITOR's pattern plays at the current song's tempo, as by hand. The pattern the EDITOR is on is `PATTERN_OPEN`.

| Action | Parameters | Needs |
|---|---|---|
| `SONG_NEW` | its first pattern, or a new pattern; the numbers it made | they come out under those numbers |
| `SONG_CLONE` | song, the number it made | it comes out under that number |
| `SONG_MOVE` | song, its place in the list | — |
| `SONG_DELETE` | song, with its patterns yes / no (patterns other songs or FUSION instruments use stay) | — (a song playing stops) |
| `SONG_RENAME` (F) | song, name (16; empty: `NO NAME`) | — |
| `SONG_PROPS` (F) | song, TEMPO 3-600 / TICKS A ROW 1-31 / ROWS A BEAT 1-16 / SWING 50-75 % / AT THE END LOOP or STOP / LOOP FROM; its value | LOOP FROM: within the order |
| `SONG_ORDER` | song, one change at a time: a position's pattern set, the position doubled, taken out, a pattern put in after it (a pattern made for it: `PATTERN_NEW` / `PATTERN_CLONE` written before it, at the time it was made) | not the player's order editing of that song |
| `SONGS_PLAY_MODE` | ONE PLAY / REPEAT SONG / PLAY NEXT | — |
| `UNLOAD_SONG` | — | something other than THE KEYS held (a song, the EDITOR's pattern on its setup, the loops once they have played, DJ's decks) |

### PLAYBACK

None needs a screen; each acts on the song held (not LOOPS or DJ). SPEED and VOLUME are kept until something else
than a song plays, as by hand.

| Action | Parameters | Needs |
|---|---|---|
| `SONG_STEP` | +1 / −1 (from playing: the row paused and played again) | a song held |
| `SONG_SPEED` | a share of the song's TEMPO (shown 3-600 BPM; a reset: 100 %) | a song held |
| `SONG_VOLUME` | +6..−24 dB or OFF (a reset: 0 dB) | a song held |

**AUTO LEVEL** of a slot is recorded as the `PARAM_SET` LEVEL it took (section 1); a whole cartridge's (AUTO LEVEL
ALL) is for later. **The KEYS column of FX's mixer** (`KEYS_MIX`, KEYS GAIN) is a mixer change, recorded though
kept in the settings; SETTINGS' own pages are for later.
**Changes that have no action yet are ignored by the recorder:** not recorded, the recording going on (a sample
deleted, a song RECORD LIVE writes, AUTO LEVEL ALL, the settings below); played back without them, an action whose target they
changed acts on what is there, or stops where its target is missing.
**Later:** RECORD LIVE, deleting samples, SETTINGS but KEYS (`KEYS_DRY`) and KEYS
GAIN (`KEYS_MIX`) (the
arpeggiator's RHYTHM, PATTERN and LATCH among them). Never: BACK TO BUILT-IN (a revert). Not recorded: previews' own sound (ARP's row preview, PLAY on a
pattern list, the keys auditioning a sample; the keys where they play something other than the current instrument:
the locked EDITOR on a FUSION with REC off, the FUSION fill question, INSTRUMENTS' pattern list: heard a moment; the pause they cause is, section 1); what is kept but only
changes what is shown (LOOPS' VIEW and K1-K4 jobs, PLAYBACK's views and SCROLL); the effect under FX's cursor; the
current song (the actions that take its timing carry it).

## 9. Tests

- **Recorded, reverted, played:** a session's actions recorded on the host, REVERT ALL, the automation played: the
  edit memory and the player's state equal to the recording's end (each table of section 8, and the EDITOR's actions
  played at another cursor, shifted; LOOPS' and INSTRUMENTS' played from another screen), but for what the recording
  leaves out by design (a take begun before it, changes that have no action yet).
- **Alongside the player:** a playback with the player's own notes and copies between its actions ends the same;
  its notes follow the current instrument (the player's pick before it, its own picks after them).
- COMPACT's squashing leaves the same end state; a slot with unknown actions is read past them (by their length), and
  its playback stops at the first of them; a CONTROLS slot plays as version 1 did (its screen, its controls, its timing), and a version 1 slot
  converted by the EDITOR page plays its controls the same as before (the player's own controls no longer stop it).
- The playground's twin plays the firmware's recordings to the same state.

## 10. Open for the work

- **The firmware's room** (measured on 1.2's build): the image is 574,728 B of 577,724, so **2,996 B** are left (the
  debug build about 2.1 KB); RAM keeps 272 B past its 8 KB spare. Today's automations take 5,299 B of the image
  (recording, playback, COMPACT, the screen) and 2,048 B of RAM (the recorder's ring).
  - **Freed by replacing them:** about 0.5-1 KB. CONTROLS keeps most of version 1's code (its events, timing, pauses,
    screen); what goes is version 1's reading (the EDITOR page converts) and its event coding, replaced by version 2's.
  - **Taken by actions:** about 16-29 KB before the generic setter. The action layer (the table of about 181 actions with their parameters and what
    each changes and reads, the dispatch, the preconditions, skip and stop, held actions, version 2's reader and
    writer) 4-5 KB; each action's glue (packing at the screen, unpacking and checking on playback; the screens'
    inline changes made into functions both call) 50-120 B, 9-22 KB in all; what the recorder writes for others
    (leaving LOOPS, AUTO LEVEL, a take's cursor; edit modes held through their own keep and drop) 1.5-2.5 KB; COMPACT's
    squashing by what actions change 1-1.5 KB; LOOPS' stage and keys sounding off LOOPS 0.5-1 KB; texts 0.4 KB. RAM:
    the playback's own clipboard (a block of 2 KB, up to 4 slots) about 2.2-2.5 KB.
  - **So it does not fit as it stands:** 15-28 KB of the image (10-23 KB after the generic setter) and about 2.5 KB of RAM must be found first.
  - **First, the generic setter** (the (F) actions as one `FIELD_SET`, section 8): about 5-8 KB less glue. **Then
    measured** on a prototype of the action layer; what is still missing is decided against those figures: rare
    actions left to CONTROLS, or room taken from elsewhere (the texts 12,335 B of the image, the FX pictures 8,750).
  - **The built-in instruments are packed** (each slot its kind's commonest slot and the bytes that differ,
    [../files/instruments.md](../files/instruments.md#built-in-instruments)): 36,600 B to 21,050 B, 13,664 B of the
    image freed; the image 561,064 B of 577,724, so 16,660 B left: the estimate's low end, most of it after the
    generic setter. RAM 16 B less; every demo song renders the same, byte for byte. Measured on the FM-1, the cost
    is where notes start: a slot unpacked whole only for a note's engine, each slot's start kept, the unpacking a
    mask byte at a time; the heaviest demo song's worst half 4 % longer (3,970 us against 3,815), the mean the
    same, DJ HEAVY's late halves 19 in 30 s against 12. The 2.5 KB of RAM is still to be found.
  - **Measured on a prototype of the action layer** (the image 561,080 B before it): `act(id, params)`, version 2's
    writer and reader with ACTIONS' playback (its held notes let go at an end or a stop), and the first actions:
    `FIELD_SET` (an instrument's parameter, an FX setup's knob or switch, a mixer field), `MUTE`, `SOLO`, `NOTE_ON`,
    `NOTE_OFF`, `INSTRUMENT_PICK`, `FX_RESET`, `CURSOR` and `WRITE_NOTE`, the record mode in RAM. **3,056 B of the image
    and 80 B of RAM:** the layer with `FIELD_SET` and seven actions' code 1,202 B, version 2's coding, recording and
    playback 1,156 B, the EDITOR's two actions 306 B, naming a setup by its record 124 B, the screens' calls 232 B, texts
    36 B. An action costs about 80-130 B (its code and its call), a field of `FIELD_SET` about 30-40 B once its record
    kind has a setter (150-300 B a kind). Each action written as a table entry (its parameters' widths, a function a
    action, a packer) cost 272 B more for the same eight: the parameters are packed by hand.
  - **What is left, on those figures:** the other 139 actions 11-18 KB, the other 24 fields of `FIELD_SET` 1.2-2 KB
    (about seven record kinds), COMPACT's squashing with each action's declaration, held actions in general and the
    targets' shared checks 2-3 KB, what the recorder writes for others, LOOPS off LOOPS and the texts 2.4-3.9 KB: **17-27
    KB against the 13,588 B left**, so 3.5-13.5 KB to find, and the 2.5 KB of RAM.
  - **The order of the work:** the actions come in order of use (the transport, the mutes, the notes, FX, LOOPS, the
    EDITOR, INSTRUMENTS, then SONGS and PLAYBACK), the image measured as each group lands; should the room run out,
    DJ's 34 actions (11 of them fields of `FIELD_SET`) stay CONTROLS' (about 2.5-3.5 KB), then the texts and the FX
    pictures are looked at.
  - **The transport, CUT, the keys' pressure and bend** (a song's `PLAY`, `PAUSE`, `REWIND`, `STOP_TO_START`,
    `JUMP`; `CUT_BEGIN`, `CUT_END`, `SOLOS_TO_MUTES`, `NOTE_PRESSURE`, `NOTE_BEND`; MIDI's notes past the keys'
    range as `NOTE_ON` / `NOTE_OFF`; a recording's and a playback's open CUT and bend closed by their own actions):
    **976 B of the image, 16 B of RAM**, about 98 B an action; the image 565,112 B, 12,612 B left. 18 of the 186
    actions are built. The debug build then kept 96 B too little RAM: ACTIONS' read buffer now shares the recorder's
    pending bytes (a playback and a recording never run at once) and the slots' lengths are kept in seconds, so the
    prototype's RAM is back to nothing over 1.2's (the release 8,448 B past its spare zone's own, the debug build 7,168:
    exactly its minimum). Recorded and played back on the FM-1 (PLAY, PAUSE, PLAY on STATUS): the song paused at the
    recorded row again.
  - **FX and the punch-ins** (`PUNCH_BEGIN`, `PUNCH_HOLD`, `PUNCH_END`, `BYPASS_BEGIN`, `BYPASS_END`,
    `CUT_EFFECTS_OFF`, `FX_MOVE`; `FIELD_SET`'s ROUTING and three settings fields: KEYS THROUGH FX / DRY, the KEYS
    column, a GATE pattern's step; every edit FX made by itself before now an action: RESET's and LFO's defaults, GATE's
    pattern picked or copied, MOVE's way back on HOME as moves, the MIXER's defaults): **1,072 B of the image, RAM 16 B
    less** (a chain built on the stack); the image 566,184 B, 11,540 B left. Recorded and played back on the FM-1 on FX with a song playing (a punch-in held
on by ARP, stopped by its key, one replaced by another, BYPASS): played back as recorded, to its end. A punch-in replaced by another has its
    `PUNCH_END` written with a flag that it was replaced, so a playback makes the same press the hand did (a let-go
    has a sound of its own: a fade, VINYL STOP's spin-up). Made later: `KEYS_PROPS`, `NEW_MIX_SET` (with LOOPS). Not
    actions: `GATE_COPY_BUILTIN` (written as its steps and the pick
    of the copy), the edit modes' `EDIT_BEGIN` / `EDIT_END` (MOVE and GATE's EDIT are recorded as the changes they
    make, HOME's way back included).
  - **LOOPS** (`LOOP_SELECT`, `LOOPS_ALL_ON` / `_OFF`, `LOOP_CUT`, `LOOP_UNCUT`, `LOOP_QUANTIZE`, `LOOP_INSTRUMENT`,
    `LOOP_MOVE`, `LOOP_DELETE`, `LOOPS_DOUBLE`, `LOOPS_CLEAR`, `STAGE_POWER`, `STAGE_MODE`, `STAGE_CLEAR`, `STAGE_REST`,
    `STAGE_TO_LOOP`, `STAGE_FROM_LOOP`, `STAGE_NOTE_ON` / `_OFF`, `LOOPS_NOTE_ON` / `_OFF`, `ARM`, `DISARM`,
    `COUNT_IN_CANCEL`, `LOOPS_TO_PATTERN`, `LOOPS_FROM_PATTERN`, `SET_STORE`, `SET_LOAD`, `SET_RENAME`, `SET_DELETE`; the
    transport, `MUTE`, `SOLO` and `SOLOS_TO_MUTES` with LOOPS as their target; `FIELD_SET`'s `LOOP_SHIFT`, `LOOPS_PROPS`,
    `KEYS_MODE` and `NEW_MIX_SET`): **3,460 B of the image**, RAM 8 B (the stage's and LOOPS' keys the automation holds);
    the image 569,644 B, 8,080 B left; the debug build exactly at its spare minimum. Recorded and played back on the FM-1
    (LOOPS' PLAY, four stage keys, CONTROL on and off, PLAY back to the start): played as recorded, to its end. Made later:
    the eraser (`STAGE_ERASE`), the pattern recorder (`STAGE_PATTERN`). Not actions: a stage key's pressure written as its
    volume, RECORD LIVE (a song recording).
  - **The EDITOR** (`CELL_SET`, `TAKE_CELL_INSTRUMENT`, `EDITOR_REC`, `BLOCK_COPY` / `_CUT` / `_PASTE` / `_PASTE_MIX` /
    `_CLEAR` / `_MOVE` / `_SWAP` / `_TRANSPOSE` / `_INTERPOLATE`, `ROW_INSERT` / `_DELETE`, `BLOCK_SET`, `EDIT_BEGIN` /
    `EDIT_END` of the note editor, `PATTERN_OPEN` / `_EMPTY` / `_LOAD` / `_STORE`, `FIELD_SET`'s pattern size): **1,760 B
    of the image**, no RAM; the image 571,404 B, 6,320 B left. Every cell written by hand (a knob on a cell, the note
    editor, a chord's notes past the first, LFO's note off or clear) is one `CELL_SET`, its place from the cursor; the
    cursor's moves by hand (marking a block, the note editor's cells, EDIT STEP, MOVE's pick-up) are `CURSOR`s.
    Recorded and played back on the FM-1 (the note editor's note, COPY, PASTE 4 rows down, a note off): the pattern
    written again. Made later: the EDITOR opened on a pattern from another screen. Not actions: the real-time
    take (`TAKE_*`: its cells written as it goes are not recorded), `RECORD_PATTERN`, REVERT, a note editor opened before
    the recording (its `EDIT_BEGIN` at time 0).
  - **INSTRUMENTS** (`SAMPLE_SET`, `RENAME` of a slot or a cartridge, `SLOTS_COPY` / `_PASTE` / `_INIT` / `_DELETE` / `_MOVE` /
    `_SWAP`, `SAMPLE_REPLACE`, `SAMPLE_INSTRUMENT_NEW`, `CARTRIDGE_NEW` / `_CLONE` / `_MOVE` / `_DELETE`, `FAV_ADD` /
    `_REMOVE` / `_SET`, `EDIT_BEGIN` / `EDIT_END` of the edit mode and a favourite's; a parameter's default (SEL held) as
    the `FIELD_SET` it is): **1,520 B of the image**, no RAM; the image 572,924 B, 4,800 B left (the debug build 3,900).
    `DELETE`, `MOVE` and `SWAP` carry the answer to UPDATE REFERENCES? (1 updated). Recorded and played back on the
    FM-1 (EDIT, K1, EDIT, COPY on a built-in slot): the slot changed again. Made later: `FUSION_NEW`,
    `FUSION_PATTERN_SET`, a slot's AUTO LEVEL. Not actions: REVERT, BACK TO BUILT-IN.
  - **SONGS and PLAYBACK** (`SONG_NEW` / `_CLONE` / `_MOVE` / `_DELETE` / `_RENAME`, the properties as `FIELD_SET`,
    `SONG_ORDER`, `PATTERN_NEW` / `_CLONE` made in the order, `EDIT_BEGIN` / `EDIT_END` of the order, `SONGS_PLAY_MODE`,
    `UNLOAD_SONG`; `SONG_STEP`, `SONG_SPEED`, `SONG_VOLUME`): **960 B of the image**, no RAM; the image 573,884 B, 3,840 B
    left (the debug build 2,924). `SONG_ORDER` is one change at a time, not the order whole (an action holds 32 B at most).
    Recorded and played back on the FM-1 (the order's EDIT, K1, EDIT, SEQ three times): the order changed again, the play
    modes turned round. PAUSE, REWIND and STOP_TO_START of what another screen plays (the EDITOR's pattern, LOOPS) go
    through the same actions; their PLAY and DJ's come with their screens. K1 on PLAYBACK while the song is paused
    moves where PLAY resumes and is not an action (`JUMP` needs a song playing).
  - **The groups' leftovers** (the EDITOR's `PLAY` {F8, rows from the cursor, 0, 4: a song playing it hands over on its
    row} and its `PAUSE`; `KEYS_PROPS` as the song's properties' `FIELD_SET` of the keys' song (FE; FX's TEMPO and SWING);
    `FUSION_NEW` {cartridge, slot, 1 FILL, the instrument (2 B), the pattern made}; a FUSION's pattern picked from its list as
    the `FIELD_SET` of its PATTERN (`FUSION_PATTERN_SET`); a slot's AUTO LEVEL as the `FIELD_SET` of its LEVEL; the EDITOR
    opened on a pattern from another screen as `PATTERN_OPEN`; the eraser as `STAGE_ERASE` {the row erased or FF, the row
    the play position goes to}, one a click); the pattern recorder's REC as `STAGE_PATTERN` (24 B, the pattern itself, so
    a playback needs neither the recorder nor what it holds): **864 B of the image**, no RAM; the image 574,812 B, 2,912 B
    left (the debug build 575,728). Not actions in this release: a stage key's pressure written as its volume (a playback would need each held
    key's note: 27 B of RAM the debug build does not have), the real-time take (`TAKE_*`), `RECORD_PATTERN`,
    `GATE_COPY_BUILTIN` as such and FX's edit modes (recorded as the changes they make), AUTO LEVEL ALL.
  - **AUTOMATIONS' own, with the specs:** REC (RECORD) on AUTOMATIONS while an ACTIONS slot plays is refused (`ONE
    AUTOMATION AT A TIME`), as HOME, ARP, REC is; CLEAR, COMPACT and REVERT stop a playback of what they change first;
    an end whose start the playback skipped (the player's own CUT, note, punch-in) is skipped, not a stop; the help page
    names both modes and RECORD MODE. A REVERT, BACK TO BUILT-IN or UPDATE REFERENCES? answered YES does not end an
    ACTIONS recording (section 1's end not built): the recording goes on, those changes not in it. 92 B; the image
    574,904 B, 2,820 B left.
  - **The playground's twin** (`playground/act.js`, the screens' handlers, ACTIONS in AUTOMATIONS' menu, version 2's
    parts): the same actions, numbers, parameters, checks and answers, every group above, each with a test of its own
    (`tests/playground/auto_*.js`, the firmware's `test_auto_actions` steps). Where the playground's model has no byte
    layout it numbers by its own: an instrument's `FIELD_SET` field is the parameter's place in its type's list, not its
    first bit in the slot, so a firmware recording's instrument fields do not play on the playground yet. Found by the
    twin and fixed in both: K1 on PLAYBACK while paused (above); LOOPS' `JUMP` reached the nearer way round (a jump back
    by hand was played as a jump forward and a new pass); EDIT on a loop with no cut to remove blinks again (UNCUT's skip);
    `FAV_ADD` with FAVORITES full is a skip (FAVORITES FULL said, nothing recorded), as the table says.
- The action numbers, their parameters' bytes, what each changes and reads, and which preconditions each states. The
  prototype's: a target is one byte, a song's number (00-EF), else F8 the EDITOR's pattern, F9 LOOPS, FA DJ, FB / FC
  the decks; `PLAY` of a song carries its position, row and a byte of flags (bit 0 SONGS' play mode taking hold, bit 1
  a resume); `NOTE_PRESSURE` carries the gain the pressure gives the note (Q8, two bytes), not its volume; `PUNCH_END`
  a second byte (1: replaced by the next `PUNCH_BEGIN`); `FX_MOVE` the place the effect goes to, swapping with the
  effect there; `FIELD_SET` of the settings: kind 0x30, item 0 a byte's place (125 KEYS), item FE the KEYS column (its
  field a mixer field 0-5, LEVEL in dB), items 10-1F a GATE pattern (field the step, value 0-4); ROUTING the setup's
  field 0x300. LOOPS: `MUTE` {target F9, loop, on + 2 at the bar}, `SOLO` {F9, loop + 0x40 off + 0x80 at the bar};
  `PLAY` {F9, row, 1 after the count-in, 2 a resume}; `JUMP` the row it lands on, reached the nearer way round; `STAGE_NOTE_ON` {note, velocity,
  its key, the row stopped} and its end {key}, `LOOPS_NOTE_ON` {note, velocity, key} and its end {key}: a playback's
  keys are the recorded ones; `FIELD_SET` of LOOPS (kind 0x22): item a loop (its mixer, field 0x10 its SHIFT), item 0x10
  NEW, item FE the properties (TEMPO, SWING, LENGTH, GRID, QUANTIZE, MONO LEGATO, COUNT-IN, the keys' MONO, then a new
  loop's defaults by mixer field); `STAGE_TO_LOOP` {loop or FF NEW, the number it makes}; `SET_STORE` and
  `LOOPS_TO_PATTERN` {number, 1 NEW}; `LOOPS_FROM_PATTERN` {pattern, TEMPO (2 B), TICKS A ROW, ROWS A BEAT, SWING};
  `SET_RENAME` {set, its name packed in 12 B}. The tracks' mutes on other screens (the current song's, the EDITOR's)
  name that song, not LOOPS or DJ, while those play. The EDITOR: `CELL_SET` {± rows, ± tracks, the cell: what it has,
  note, instrument (2 B), volume, its commands' count, 4 commands (8 B); what it lacks 0}; a block action {its corner's
  ± rows, ± tracks from the cursor, rows - 1, tracks - 1, x, y} (`BLOCK_TRANSPOSE` x the semitones; `_MOVE` / `_SWAP` x,
  y the rows and tracks it moves; `ROW_INSERT` / `_DELETE` the block's first row the cursor's, its tracks those acted
  on; a paste's block the cursor); `BLOCK_SET` {the block, the note editor's line op, its value (3 B), the line's
  command (2 B), the kind it becomes (4 B), its engine}: the note editor's turns on a block (a key's transpose, a new
  command, a line's kind and values); `EDIT_BEGIN` {1: the note editor}, `EDIT_END` {1, kept}; `PATTERN_OPEN` /
  `_LOAD` {pattern, row, track}, `PATTERN_EMPTY` {row, track}, `PATTERN_STORE` {pattern, 1 NEW}; the pattern's size as
  `FIELD_SET` of kind 0x20, number FF (the EDITOR's), item 0, field 0 TRACKS, 1 ROWS, 2 EDIT STEP. INSTRUMENTS: `RENAME`
  {cartridge, slot or FF (the cartridge), the name in 12 B, 0 after it}; the slots' actions {cartridge, first, last}
  (`SLOTS_PASTE` {cartridge, slot}; `_DELETE` {cartridge, first, last, references}; `_MOVE` / `_SWAP` {cartridge, from,
  to, references}); `SAMPLE_SET` / `_REPLACE` / `SAMPLE_INSTRUMENT_NEW` {cartridge, slot, sample}; `CARTRIDGE_NEW` {kind,
  the number it made}, `_CLONE` {cartridge, the number it made}, `_MOVE` {cartridge, to, references}, `_DELETE`
  {cartridge, references}; `FAV_SET` {FAVORITES, its slot, the instrument (2 B)}; `EDIT_BEGIN` {2: INSTRUMENTS'},
  `EDIT_END` {2, kept}. `EDIT_BEGIN` is {mode, a number}: the song for SONGS' order (mode 3), else 0. SONGS: `SONG_NEW`
  {its first pattern (FF: a new one), the song's number made, the new pattern's (else FF)}; `SONG_CLONE` {song, the number
  made}; `SONG_MOVE` {song, the song at its new place}; `SONG_DELETE` {song, its patterns too}; `SONG_RENAME` {song, the
  name in 16 B, 0 after it}; the properties a `FIELD_SET` of kind SONG, item `AF_PROPS`, field the record's byte (12 TEMPO
  (2 B), 14 TICKS A ROW, 15 ROWS A BEAT, 16 SWING, 17 AT THE END, 18 LOOP FROM); `SONG_ORDER` {song, the change (0 the
  position's pattern set, 1 the position doubled, 2 taken out, 3 a pattern put in after it), the position, the pattern};
  `PATTERN_NEW` {the number made, tracks, rows - 1}; `PATTERN_CLONE` {pattern, the number made}; `SONGS_PLAY_MODE` {0 ONE
  PLAY, 1 REPEAT SONG, 2 PLAY NEXT}; `UNLOAD_SONG` {}. PLAYBACK: `SONG_STEP` {+1 / -1}; `SONG_SPEED` {the share x 65536,
  3 B}; `SONG_VOLUME` {dB, signed; -25 OFF}.
- Whether the toasts naming what was missing fit the firmware's room.
