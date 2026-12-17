# AUTOMATIONS

**An automation records what the player does on the FM-1 and does it again.** Sixteen of them, kept in one file
([../../files/automations.md](../../files/automations.md)). It records in one of two modes ([below](#record-mode)):

- **ACTIONS:** each change the player makes of what is heard or kept, as an action with its parameters
  ([../../actions.md](../../actions.md)), at its time. Played back, the actions are made again without the controls, on
  the screen the player is on, beside the player's own controls: a LOOPS performance of mutes, solos and stage keys
  plays on while VISUAL is shown, and an automation of the EDITOR's work writes relative to the cursor, so it can be
  played on any pattern, at any place.
- **CONTROLS:** every key, button and knob as it was worked, at the times they came, given back to the FM-1 in place
  of its controls on the screen it was recorded on: menus, screens and all.

**HOME + OP6** opens it ([../controls.md](../controls.md)); it is last in HOME's round. **HOME, ARP, then a white key**
plays a slot from any screen ([below](#playing)), **HOME, ARP, REC, then a white key** records into one
([below](#recording)).

## The screen

```
AUTOMATIONS                    > |##9    the header
 00          01          02          03       a 4 x 4 grid of slots, 60 x 46 each: its number (S),
 LOOPS       EMPTY       FX          SONGS       its screen (T, 9 characters),
 0:42                    1:05        0:08        its length (T, M:SS); EMPTY dark grey
 ...
REC RECORD  PLAY PLAY  SEL MENU               the hint line (T), at y 213
```

- The slot highlighted is boxed white, its number white (the others cyan); the names light grey, `EMPTY` dark grey; a
  screen number no screen of the round has reads `?`.
- **A slot's screen:** a CONTROLS slot's is the screen it was recorded on; an ACTIONS slot's the screen its first action
  was made on, for the player to recognise it (it plays where it is started). Its length runs to its last event.
- **SELECT** and **ALGORITHM** move the highlight a slot a click (row by row, 00 to 0F, stopping at either end); **a
  white key** picks a slot (white key *n*, 1-16: slot *n* − 1, as LOOPS' CONTROL mode numbers its loops). The keys play
  nothing here.
- **REC** records into the highlighted slot ([below](#recording)); a slot holding one asks first (`AUTOMATION 03 HOLDS
  0:42` / `REPLACE IT?`, OCT+ `REPLACE`, OCT- `KEEP`).
- **PLAY** plays the highlighted slot as it is let go ([below](#playing)); an empty one: `AUTOMATION 03 IS EMPTY`, PLAY
  blinking.
- **SEL** opens the menu, titled `AUTOMATIONS`: RECORD, PLAY, COMPACT ([below](#compacting)), CLEAR (on a slot
  holding one: `CLEAR AUTOMATION 03?`, CLEAR / KEEP; `AUTOMATION 03 CLEARED`), REVERT (while the file has changes not
  saved: `REVERT AUTOMATIONS TO SAVED?`), then the record mode, `RECORD MODE: CONTROLS` or `RECORD MODE: ACTIONS`
  ([below](#record-mode)).
- **The LEDs:** SEL, REC and PLAY dim.

## Record mode

- **One mode for every slot,** the menu's last item naming it: `RECORD MODE: CONTROLS` or `RECORD MODE: ACTIONS`.
  Picking it switches to the other mode, `RECORD: ACTIONS` or `RECORD: CONTROLS` said, the menu closed.
- **CONTROLS at power-on** and after an install: the mode is kept in RAM only, never saved.
- **Every recording takes it,** AUTOMATIONS' REC and HOME, ARP, REC's alike; **a slot is one mode or the other,** as
  it was recorded (its file's version, [../../files/automations.md](../../files/automations.md)), and plays so whatever
  the mode is now. The grid shows both alike.

## Recording

- **REC (or RECORD) closes AUTOMATIONS** and goes back to the screen it was opened from. The header shows `AUTO 03`
  after a red ● in place of the screen's name from then on, while it records (and waits for its first event).
- **From any screen: HOME, ARP, REC, then a white key** records into slot *n* − 1 for white key *n*, as REC does
  here, on the screen HOME's combination is over (on AUTOMATIONS itself, the screen it was opened from): after ARP, REC
  switches HOME's combination's white keys from playing the automations to recording them, and back
  ([../controls.md](../controls.md#homes-combination)). Taps, HOME tapped first or held. A slot holding one asks first,
  over the screen; while an automation records or plays, none starts: `ONE AUTOMATION AT A TIME`, the combination
  staying open. None of HOME, ARP, REC and the white key is in it.
- **HOME + OP6 ends it,** HOME held or tapped first: AUTOMATIONS opens as ever, `AUTOMATION 03 RECORDED: 0:42`.
  **HOME, ARP, REC ends it where it is,** however it started: the screen stays, `AUTOMATION 03 RECORDED: 0:42`.
  Nothing recorded by then: `NOTHING RECORDED`, the slot as it was.
- **What it holds at its end is let go in it at that time,** by its own events (a recording leaves nothing held). The
  end of what was held before it began (a key, a note, a CUT) is left out.
- It is an edit: SAVE keeps it, AUTOMATIONS' REVERT drops it. Its events gather in RAM and go into the edit memory
  about once a second, a part of the slot at a time; the automation the slot held before goes at the first of them. The
  edit memory full stops it there (`MEMORY FOR EDITS IS FULL`), what was written kept. Its 16 parts full (more than
  the edit memory holds) end it there, kept: `AUTOMATION 03 IS FULL: 61:40`. While the FM-1 takes no input (a save
  under way) nothing is recorded.
- **REVERT ALL ends it** (`AUTOMATION STOPPED`), its changes dropped with the others; so does a page writing to the
  FM-1 (an upload, the EDITOR's WRITE).

### In ACTIONS

- **Its time 0 is its first action:** until then it waits, and going to other screens, scrolling, menus, previews and
  anything else not recorded neither start it nor count in its time.
- **Only actions are recorded, never the controls:** HOME, ARP, REC and OP6 that start and end it make no action, so
  nothing has to be taken out at the end. The screens are free while it records: going to another screen is not
  recorded.
- **An action is recorded when it was made;** one skipped (already so) or refused is not
  ([../../actions.md](../../actions.md#results)).

#### What ACTIONS records

| Where | Recorded |
|---|---|
| any screen | PLAY, PAUSE, PLAY held (back to the start), HOME + PLAY (rewinding); the CUT and its effects off after 2 s; HOME's mutes and solos and SEQ's solo turned into mutes; the keys' notes where they play the current instrument, and their pressure; MIDI's pitch bend and MIDI's notes past the keys' range ([../../connections.md](../../connections.md)) |
| LOOPS | the selection, ALL ON / ALL OFF, CUT and REMOVE CUT, QUANTIZE, a loop's instrument, MOVE a place at a time, DELETE LOOP, DOUBLE, CLEAR LOOPS, the stage on and off, OVERDUB / OVERWRITE, its clear, REC sending it as a loop or into one, EDIT bringing a loop onto it, the arm and its cancel, the count-in cancelled, CONTROL mode, the stage's keys and the keys played with the stage off, the eraser, the pattern recorder's REC, TAKE ITS INSTRUMENT, the play position's PLAY and jumps, the loops' mutes and solos, their mix, GLO's properties, a loop's SHIFT, SAVE TO / LOAD FROM PATTERN, the sets (store, load, rename, delete) |
| the EDITOR | the cursor's moves; a note written step by step and EDIT STEP's move after it; every cell written by hand (a knob on a cell, a chord, a note off, a clear); the note editor (as an edit mode, its changes as they are made); the pipette; REC on and off; the blocks (COPY, CUT, PASTE, PASTE MIX, CLEAR, MOVE, SWAP, TRANSPOSE a click at a time, INTERPOLATE, rows inserted and deleted, the note editor's turns on a block); GLO's TRACKS, ROWS and EDIT STEP; NEW PATTERN, LOAD and STORE; the EDITOR opened on a pattern from another screen; PLAY of its pattern |
| INSTRUMENTS | every parameter (its default too, and AUTO LEVEL of a slot as the LEVEL it took), a sampler's sample, a FUSION's pattern, the names, the edit mode, the slots' COPY, PASTE, INIT, DELETE, MOVE, SWAP, REPLACE SAMPLE and a new sampler instrument, a new FUSION instrument, the cartridges' NEW, CLONE, MOVE and DELETE, ADD TO / REMOVE FROM FAVORITES and a favourite set |
| SONGS | NEW SONG, CLONE, MOVE, DELETE, RENAME, the properties, the order's edits (in its edit mode, the patterns made there with them), the play mode, UNLOAD SONG |
| PLAYBACK | a row on or back, K1's jump while the song plays, SPEED, VOLUME, UNLOAD SONG |
| FX | the knobs, the switches, an effect's RESET and its knob's default, ROUTING, MOVE (a place at a time), the mixer's fields (the KEYS column and LOOPS' NEW column too), THE KEYS' TEMPO and SWING, KEYS THROUGH FX / DRY, GATE's steps, the punch-ins (held, held on, replaced, let go), BYPASS |

**Not recorded in ACTIONS:** moving between screens, scrolling, menus, lists, the help, the views; SAVE, a REVERT of
any kind, BACK TO BUILT-IN; picking the current instrument (notes play the current instrument when played back);
DJ's controls; SETTINGS (but the two FX sets); RECORD LIVE; the EDITOR's real-time takes and RECORD PATTERN; AUTO
LEVEL ALL; a stage key's pressure; the arpeggiator's switch and settings (the keys are recorded as pressed); what
plays something other than the current instrument (previews, a screen's own sound for the keys). Played back without
them, an action acts on what is there, or stops where its target is missing.

### In CONTROLS

- **Its time 0 is its first press, key or turn** (no silence before it).
- **Everything the FM-1 takes as its own input is recorded:** each key and button pressed and let go, each knob's
  clicks, MIDI's learned controls and notes as the controls they stand for, in the order the FM-1 takes them within a
  pass of its main loop (the clicks before the first press, the presses, the other clicks, the releases). **MASTER is
  never recorded.**
- **None of the end's controls is in it:** HOME's press is held back until something else shows it is not an end (then
  written at its own time), and a HOME tapped, then OP6, or then ARP and REC, is taken out again as the recording ends
  (when only those controls' own events followed HOME's press). Its events go into the edit memory once the end's HOME
  can no longer be taken out.

## Playing

- **PLAY (or the menu's PLAY) closes AUTOMATIONS;** **from any screen, HOME, ARP, then a white key** plays slot *n* − 1
  for white key *n* (AUTOMATIONS' own numbering): ARP switches HOME's combination's white keys from the mutes to the
  automations ([../controls.md](../controls.md#homes-combination)), HOME tapped first or held, as every combination.
  An empty slot: `AUTOMATION 03 IS EMPTY`, the combination staying open. While an automation records, none starts:
  `ONE AUTOMATION AT A TIME`. The header shows `AUTO 03` after a green ▶ on every screen until it ends.
- **It plays once.** At its end what it holds is let go: `AUTOMATION 03 PLAYED`.
- **REVERT ALL, or a page writing to the FM-1, stops it** (`AUTOMATION STOPPED`).
- **While the FM-1 takes no input** (a save's progress) a playback's time stands still: nothing is given or made
  meanwhile, and it goes on from there after.

### An ACTIONS slot

- **It plays where it is started:** PLAY on AUTOMATIONS goes back to the screen AUTOMATIONS was opened from, HOME,
  ARP and a white key stay where they are. **A playback never changes screens;** an action putting the EDITOR on a
  pattern does so for when the EDITOR is shown.
- **Its actions are made at their times** ([../../actions.md](../../actions.md)), every one due at a pass of the main
  loop, where the player's controls are taken, so an action and a control never interleave.
- **The player's controls work as ever meanwhile:** screens, notes, knobs, edits; none of them stops it, and nothing
  the player does is recorded into it. Two changes of one thing: the later stands. Its held notes and the player's are
  apart.
- **An action needing a screen meets the screen the player is on:** the EDITOR's actions need the EDITOR open (an
  automation of the EDITOR's work lands where the player has put the cursor, its moves and the player's adding up);
  LOOPS' `ARM` needs LOOPS. Every other action plays on any screen.
- **An action already so is skipped,** the playback going on. **An action whose needs are not met,** or one the edit
  memory refuses, **stops it there:** `AUTOMATION 03 CAN'T GO ON`, what was made so far staying made (edits, unsaved),
  what it holds let go. So does an action this firmware does not know (a later firmware's). **An end of something the
  playback holds not** (a note off, a CUT let go, a punch-in ended, whose start was skipped: the player's own) **is
  skipped:** what the player holds stays the player's.
- **What it holds** (its notes, the CUT, a bend off centre, a punch-in, BYPASS, the stage's and LOOPS' keys, CONTROL
  mode, an edit mode) **is let go by its own actions** at its end or wherever it stops (an edit mode closed as kept;
  a punch-in held on runs on, as by hand).
- **It stops** at **PLAY on AUTOMATIONS with its slot highlighted, or HOME, ARP and its white key again**
  (`AUTOMATION STOPPED`). PLAY on another slot, or HOME, ARP and another white key, stops it (what it holds let go)
  and plays that one. HOME, ARP, REC and a white key while it plays, or REC (RECORD) on AUTOMATIONS: `ONE AUTOMATION
  AT A TIME` (REC blinking), the playback going on.
- **CLEAR, COMPACT or REVERT of what it plays stops it first** (`AUTOMATION STOPPED`, what it holds let go): CLEAR and
  COMPACT of its slot, REVERT of any.

### A CONTROLS slot

- **It goes to the automation's screen** (a screen number no screen of the round has: it stays on the one AUTOMATIONS
  was opened from), and from there gives the FM-1 the recorded input at its times in place of its controls': each
  press, release and turn as if made by hand (holds by their timing, a question answered by its keys, SAVE saving,
  HOME's combinations going to other screens). Nothing else is set first: it plays in whatever state the FM-1 is in.
- **Any key, button or knob of the player's stops it** (`AUTOMATION STOPPED`); that press does nothing else, nor its
  release. **MASTER** stays the player's throughout. Controls held as it starts stay held.
- **Timing:** each pass of the main loop gives the events due by then, at most one recorded pass's (events recorded in
  one pass come in one pass, the order kept); a pass is about 1 ms, longer while the screen draws. The knobs'
  acceleration (KNOB SPEED) counts the gaps between the passes as recorded, so a fast turn takes the steps it took when
  recorded, whenever its passes come.

## Compacting

For work done on the screens at a hand's pace and wanted back as fast as it can go; an automation of music keeps its
pauses as they were.

- **COMPACT** (SEL's menu) opens its list, titled `COMPACT AUTOMATION 03`: `1 S`, `0.5 S`, `0.3 S`
  ([../dialogs.md](../dialogs.md#menus)); on an empty slot: `AUTOMATION 03 IS EMPTY`.
- **A CONTROLS slot:** the limit picked shortens **every pause while nothing is held** that is longer: from an event
  after which no key or button of the automation's is down, to the next event. A pause while something is held keeps
  its time, as it is part of what that control does: a hold (HOLD DELAY), the 2-second holds (FX held, EDIT held on
  LOOPS, HOME + REC held), a knob turned with SEL held, a note's length. Every event stays, in its order; events
  recorded in one pass stay in one.
- **An ACTIONS slot is not compacted:** `NOTHING TO COMPACT`, the slot as it was.
- `AUTOMATION 03 COMPACTED: 0:18`, its new length; no such pause longer than the limit: `NOTHING TO COMPACT`, the
  slot as it was.
- **An edit,** as a recording: SAVE keeps it, REVERT drops it. Its parts are written again: the edit memory too full
  for them, `MEMORY FOR EDITS IS FULL`, the slot as it was.
- **The limits:** 0.3 s stays above COMBO GRACE's longest, 250 ms (a button let go within it still makes a combination
  with the next press). A slot whose steps wait for the music (DJ's LOAD at the bar, LOOPS' QUANTIZE line) takes a
  longer one; compacting again with a shorter one goes further.

## Texts

- **The screen:** `AUTOMATIONS`; the slots' `00`-`0F`, the screens' names, `EMPTY`, `0:42`; the hint line `REC RECORD
  PLAY PLAY  SEL MENU`; the menu's RECORD, PLAY, COMPACT, CLEAR, REVERT, `RECORD MODE: CONTROLS` / `RECORD MODE:
  ACTIONS`; COMPACT's list `COMPACT AUTOMATION 03`, `1 S`, `0.5 S`, `0.3 S`.
- **The header:** `AUTO 03`.
- **Questions:** `AUTOMATION 03 HOLDS 0:42` / `REPLACE IT?`, REPLACE, KEEP (REC here, or HOME, ARP, REC, a white key); `CLEAR AUTOMATION 03?`, CLEAR, KEEP;
  `REVERT AUTOMATIONS TO SAVED?`.
- **Toasts:**

  | Toast | When |
  |---|---|
  | `RECORD: ACTIONS` / `RECORD: CONTROLS` | SEL's RECORD MODE switched |
  | `AUTOMATION 03 RECORDED: 0:42` | HOME + OP6, or HOME, ARP, REC, ends a recording |
  | `AUTOMATION 03 IS FULL: 61:40` | its 16 parts full: the recording ends there, kept |
  | `NOTHING RECORDED` | ... with nothing recorded |
  | `AUTOMATION 03 PLAYED` | an automation played to its end |
  | `AUTOMATION 03 CAN'T GO ON` | an ACTIONS slot's action not met, or refused by the edit memory: the playback stops there |
  | `AUTOMATION STOPPED` | a control of the player's stopped a CONTROLS slot; PLAY on an ACTIONS slot's own slot, or HOME, ARP, its white key, stopped it; REVERT ALL or a page writing to the FM-1 ended a recording or a playback |
  | `AUTOMATION 03 IS EMPTY` | PLAY or COMPACT on an empty slot; HOME, ARP, its white key |
  | `ONE AUTOMATION AT A TIME` | HOME, ARP (REC), a white key while an automation records; HOME, ARP, REC, a white key, or REC on AUTOMATIONS, while one plays |
  | `AUTOMATION 03 COMPACTED: 0:18` | COMPACT done: its new length |
  | `NOTHING TO COMPACT` | COMPACT with no pause longer than the limit while nothing is held; COMPACT on an ACTIONS slot |
  | `AUTOMATION 03 CLEARED` | SEL → CLEAR, CLEAR |
  | `MEMORY FOR EDITS IS FULL` | the edit memory full while recording, or for COMPACT's parts |

## Help

HOME + LFO ([../help.md](../help.md)): one page of its own, a cheat sheet, then the shared ones. The help
draws the first page's last line, `PRESS HOME TO GET BACK`, itself; `{...}` a key, `[...]` a screen.

```
[AUTOMATIONS]: CONTROLS OR ACTIONS AGAIN
{SELECT}:    A SLOT ({WHITE KEY} TOO)
{REC}:       RECORD, FROM THE 1ST PRESS
{HOME}, {OP6}: END THE RECORDING
{PLAY}:      PLAY IT; ANY CONTROL STOPS
           ACTIONS: PLAY AGAIN STOPS
{HOME}, {ARP}, KEY: PLAY IT ANYWHERE
           {REC}, KEY: RECORD THERE
{SEL}:       RECORD, PLAY, CLEAR, REVERT,
           COMPACT, RECORD MODE
```
