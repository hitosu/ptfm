# The help: HOME + LFO, "LOOK FOR ONSWERS"

Status: **settled** (2026-10-09). The record: [the UI proposal](../proposals/202610072229-ui.md),
sections 6.10 and 13.

A short manual for the screen you are on, instead of a manual screen. This file says how the help
works, how its text is written, marked and stored, and holds the shared pages; each screen's own
pages are at the end of its file ([screens/](README.md#the-files)).

## Opening it

- **HOME + LFO,** on any screen: HOME tapped, then LFO (HOME's combination,
  [controls.md](controls.md#homes-combination)). Held, at any depth: LFO while HOME is held, or HOME
  while LFO is (where something is open, a HOME tap backs out of it first).
- It opens as an overlay. The header reads `LOOK FOR ONSWERS` and the page (`LOOK FOR ONSWERS 1/13`, counted from 1)
  in place of the screen's name; the screen is named by the first page's title
  (`EDITOR: WRITE PATTERNS`).
- **It always opens at its first page,** wherever on the screen it is opened: in a mode (LOOPS' CONTROL mode) or over a
  box held open (HOME held + LFO in LOOPS' pattern recorder), the screen's help from page 1. HOME closes it, back to
  what was open, as it was.
- The grace period ([controls.md](controls.md)) makes sure the combination never clears anything.
- HOME stays lit while the help is open ([leds.md](leds.md)).

## What it shows

For the screen it was opened on: the screen's controls (knobs, buttons, and what held buttons do
there), then the shared pages ([below](#the-shared-pages)). On STATUS the shared pages come first
instead ([screens/status.md](screens/status.md)). The FM-1's debug build holds no help: every screen's is one page,
`HELP IS STRIPPED IN THE DEBUG BUILD` ([../debug.md](../debug.md#made-and-installed)).

## How a page looks

A cheat sheet: up to 17 lines of T, 40 characters each, colour-coded as the screens are. No sentences: a key, then
what it does, in a few words.
- **By the line's shape:**
  - the first line is the page's title, in cyan; so is any line with no `:` that is not indented
    (`BLOCKS`, `MENUS`): a group's heading;
  - every other line is one pair: the key (or a name), then `:`, then what it does, the action starting at the 12th
    character (one space after the `:` where the key is longer), so the actions stand in one column. The text is
    light grey; a line indented to that column goes on from the one above.
- **Keys together:** `SEL+ALGORITHM` the first held, then the next (the BUTTONS AND KNOBS page says so:
  `A+B: HOLD A, THEN B`); `HOME, LFO` one tapped, then the next; keys side by side (`K1 K4:`, `OP4 OP5:`) each
  its own, the action saying which does what (`LEFT, RIGHT TEMPO`).
- **By the words:**
  - **every key name is yellow,** wherever it stands, so a key reads as a key at a glance: buttons
    (`HOME`, `OCT+`, `SEL`), knobs (`SELECT`, `K1`), black keys (`OP3`, `POLY`, the unprinted
    `BLANK KEY`), and `KEYS`, `WHITE KEY`, `BLACK KEY`;
  - a screen's name is in its group's colour (`EDITOR`, `FX`, `LOOPS`; [colours.md](colours.md));
  - the word `RED` is red;
  - engine names stay plain here: yellow belongs to the keys on these pages.
- **Keys go by their labels alone:** the help gives no readings (`SHOW ELSE, QUICK` ...); they stay in the
  manual.
- **The help names only what works.** A key kept for later (the blank black key, as a screen's key) is never
  mentioned where it does nothing.

## Marks

- **How it is stored, as a terminal does it:** a few reserved tokens only set the colour for the
  characters that follow, until the next such token or the line's end. A colour token costs one byte.
- **Marked in the source, not guessed:** a word list would also colour the verb "play" or the MONO in
  "MONO FOR THE SPEAKER". So the source marks them, and the build turns the marks into colour tokens:

  | Mark | Means | Drawn |
  |---|---|---|
  | `{HOME}` | a key: a button, a knob, a black key (`BLANK KEY` too), `KEYS`, `WHITE KEY`, `BLACK KEY` | the name, yellow |
  | `[EDITOR]` | a screen | the name, in its group's colour |
  | `RED`, as a word of its own | the colour | red; not marked, the build finds it |

- **Braces and square brackets are kept for the marks:** the help's text never shows them, so a mark
  can never be meant as text. The pages in these specs are written with their marks, as the source
  holds them; a marked line passes 40 characters in the source, never on the screen, and its action column is
  counted as drawn.

## Moving and leaving

- **SELECT** turns its pages (N/M in the header); **HOME** closes it, as always.
- **The first page of every help ends with `PRESS HOME TO GET BACK`.** The help draws that line
  itself, as the page's 17th line, so a first page keeps its last two lines free (15 lines of its
  own, then a blank one).

## The shared pages' place

What is shared by all screens (the global keys, the control rules of [controls.md](controls.md),
saving, the themes) sits on the last pages of every screen's help. On STATUS those pages come first
instead.

## Writing the text

- **Every line fits 40 characters and every page 17 lines** (a first page 15: [above](#moving-and-leaving)).
- **The characters:** printable ASCII without the lowercase letters, the fonts' characters
  ([frame.md](frame.md#fonts)); capitals only.
- **A cheat sheet, easy to scan:** one key a line, its action in a few words; lists of a menu's items in place of
  explanations; groups under a heading line. What needs explaining is in the manual.
- **Written for the tokenizer:** few words, always the same ones (`HOLD X`, `HELD:`, `ON / OFF`, `AS LAST SAVED`).
- **Where the pages are:** each screen's own pages, in order, in its file's Help part; the shared ones
  below. The last line of a first page, `PRESS HOME TO GET BACK`, is drawn by the help and not written
  in the pages.

## Compression

The help is stored packed, with every other fixed text of the firmware, by one tokenizer: byte-pair
encoding, one table, one decoder ([texts.md](texts.md)). What is the help's own:
- **Its size:** 39 pages (34 of the screens' own, the EDITOR's 8 and INSTRUMENTS' 7 among them, 5 shared), about
  15 KB as plain text, its alignment included; about 5.3 KB packed.
- **Unpacking** is for the one page on screen, a line at a time.
- **Part of the build toolchain:** the help is written as plain text in the repository; the texts'
  tool in `tools/` ([texts.md](texts.md#in-the-firmwares-source)) packs it on every firmware build:
  - it checks every page (40 characters as drawn, 17 lines, a first page 15, the fonts' characters);
  - it adds the colour tokens before training the tokenizer on the help and the other texts together;
  - a host test unpacks every page with the firmware's own code and compares it with the text.

## Layout

### A help page

The overlay covers the whole body; the header shows the help's name and page
([frame.md](frame.md#the-headers-forms)).

```
LOOK FOR ONSWERS 1/13             # |||      header, S: cyan, the page light grey
----------------------------------------
EDITOR: WRITE PATTERNS                       line 1: the title
SELECT:    ROWS                              a key, then its action at the 12th character
ALGORITHM: TRACKS
SEQ:       8, 4, 2 OR 1 TRACKS
REC:       WRITE WITH THE KEYS
PRESETS:   THE SOUND THEY WRITE
PLAY:      LOOP FROM THE CURSOR
ENV:       PATTERNS
HOLD ENV:  TAKE THE CURSOR'S SOUND
GLO:       TRACKS, ROWS, EDIT STEP
EDIT:      THE NOTE EDITOR (PAGE 4)
LFO:       CLEAR, ON EMPTY: NOTE OFF
ARP:       HEAR THE ROW AT TEMPO
SEL:       MENU (PAGES 2, 4)

                                             line 16 free on a first page
PRESS HOME TO GET BACK                       line 17, drawn by the help
----------------------------------------
0B:05 SCREAMER          A04 SLIDE DOWN 4     the footer stays the screen's
```

| Element | x, y | w × h | Font | Shows |
|---|---|---|---|---|
| the ground | 0, 17 | 240 × 210 | | the body, cleared |
| line *i* (0-16) | 0, 19 + 12 × *i* | up to 240 × 12 | T | the page's lines; the last ends at y 223 |
| `PRESS HOME TO GET BACK` | 0, 211 | 132 × 12 | T | a first page's 17th line |

Colours: by the page's rules above: titles cyan, text light grey, keys yellow,
screens in their group's colour, `RED` red. `PRESS HOME TO GET BACK` light grey with `HOME` yellow.

## Texts

- **The header:** `LOOK FOR ONSWERS` and the page, N/M ([frame.md](frame.md#numbers)).
- **A first page's last line:** `PRESS HOME TO GET BACK`.
- **The pages:** each screen's in its file; the shared ones below.

## The shared pages

Stored once, at the end of every screen's help (first on STATUS).

```
GLOBAL KEYS
{KEYS}:      PLAY THE SOUND
{PRESETS}:   PICK THE SOUND
{SEL}, {PRESETS}: A CARTRIDGE
{OCT-} {OCT+}: AN OCTAVE DOWN / UP
{PLAY}:      PLAY / PAUSE, HELD: STOP
{SAVE}:      SAVE ALL CHANGES
{FX}:        [FX], THE EFFECTS
{FX}+{WHITE KEY}: A PUNCH-IN
{HOME}:      BACK
{HOME}, {LFO}: THIS HELP
```

```
THE HOME KEY: TAP, THEN A KEY
{BLACK KEY}: A SCREEN (NEXT PAGE)
{WHITE KEY}: MUTE TRACK, HELD: SOLO
{SEQ}:       THEN {WHITE KEY}: SOLO
{ARP}:       THEN {WHITE KEY}: AUTOMATION
           {REC}, {WHITE KEY}: RECORD IT
{PLAY}:      TO THE START
{REC}:       SILENT WHILE HELD
           HELD 2 S: EFFECTS OFF
{SELECT}:    SCREEN AFTER SCREEN
```

```
SCREENS: {HOME}, A {BLACK KEY}
{OP1}:       [SONGS]
{OP2}:       [EDITOR]
{OP3}:       [INSTRUMENTS]
{OP4}:       [PLAYBACK]
{OP5}:       [DJ]
{OP6}:       [AUTOMATIONS]
{PIT}:       [VISUAL]
{GLO}:       [STATUS]
{MONO}:      [SETTINGS]
{POLY}:      [LOOPS]
```

```
BUTTONS AND KNOBS
HELD ALONE: SHOWS WHAT IT DOES
OPENER:    CLOSES, KEEPS EDITS
{HOME}:      CANCEL, DROPS EDITS
QUESTIONS: {OCT+} YES, {OCT-} NO
LIGHT DIM: WORKS HERE
LIGHT ON:  ITS MODE IS OPEN
{SELECT}:    UP / DOWN
{ALGORITHM}: LEFT / RIGHT
{K1}-{K4}:     VALUES
{SEL}+KNOB:  BIG STEPS
{SEL}:       A MENU
A+B:       HOLD A, THEN B
NAMES:     {SELECT} LETTER, {ALGORITHM}
           MOVE, {LFO} DELETE, {OCT+} SPACE
```

```
SAVING
EDITS:     IN MEMORY TILL {SAVE}
POWER OFF: UNSAVED EDITS LOST
{SAVE} DIM:  SOMETHING UNSAVED
{SAVE}+{OCT-}: DROP ALL EDITS (ASKS)
{SEL}, REVERT: THIS ONE AS SAVED
IN USE:    MOVE, DELETE: IT ASKS
RED:       MISSING, SILENT
BROWN:     BUILT IN
THEMES, HOLD TIME: IN [SETTINGS]
```

On STATUS, where the first of these comes first, the help adds `PRESS HOME TO GET BACK` as its 17th line.
