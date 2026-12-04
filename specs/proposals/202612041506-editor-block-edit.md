# Proposal: the note editor on a block

Status: **settled** (2026-12-04), **done** in 1.1: its specs are written and lead. It changes
[../ui/screens/editor.md](../ui/screens/editor.md) (EDIT: the note editor, SEL: blocks, the texts, the help), the
firmware's EDITOR screen and its playground twin, and the EDITOR page's PATTERN tab ([../editor.md](../editor.md), its
cell's panel).

The note editor edits one cell. To change something over many cells there are CLEAR, TRANSPOSE, INTERPOLATE and the
grid's knobs a cell at a time. The note editor on a marked block changes the same thing in all of its cells at once,
and only in the cells where it means something: an instrument goes only where there is a note to play it.

## 1. Opening and closing

- **EDIT with the cursor inside a marked block** opens the note editor on the block. With the cursor outside it,
  nothing marked, or a block of one cell, EDIT opens it on the cell as before.
- **EDIT** closes it, keeping the changes; **HOME** closes it, dropping them: every cell of the block as it was at
  EDIT. The block stays marked after either.
- **One change:** what the block's note editor did goes into the edit memory as one edit, SAVE goes dim, REVERT
  takes it back; with the edit memory full the changes are not made, and the memory's question asks
  ([../ui/saving.md](../ui/saving.md#the-edit-memory)).
- **SEL's tap** (on a cell: SELECT / ALGORITHM on the cells) does nothing here: the block is what is edited.
- **LFO** clears the block, as CLEAR does; the note editor stays open on it.

## 2. What the lines show

The lines are the cell's, NOTE, INSTR, VOLUME, then the commands, each showing what the block's cells hold:

- **One value** when every cell that counts for the line holds the same (`C-2`, `0A:00 CLASSIC`, `60`).
- **A range** when they differ: the notes lowest to highest (`C-2 … G-3`), the volumes and a command's values lowest
  to highest (`40 … 7F`); the instrument `MIXED`.
- **Nothing to show** (no cell counts): `---`, `AS THE TRACK`, `AS THE INSTRUMENT`, dark grey, as on a cell.
- **The commands are listed by what they are, not by their slot:** a line for each command found in any of the block's
  cells, in the order first found (rows down, tracks across), its value or range, and how many of the block's cells
  hold it (`CUTOFF  48 … 60  6 OF 8`). The same CUTOFF in slot 1 of one cell and slot 3 of another is one line. More lines
  than the body holds scroll with SELECT. `+ COMMAND` follows the last.
- **`*` commands are an engine's parameters:** the same code means a different parameter on a track of another engine,
  so a `*` line is a code and an engine (`*40 CUTOFF` of the TB-303 and `*40` of the DX7 are two lines).
- **The where line** names the block: `BLOCK 4 X 2  ROWS 10-13  TRACKS 01-02`.
- **The footer's right side** says the line at the cursor in words, with its count (`CUTOFF 48-60 IN 6 OF 8`).

## 3. Which cells a change reaches

| Line | Changes | In the cells |
|---|---|---|
| NOTE | K1 shifts every note by a semitone, K2 by an octave (as TRANSPOSE) | with a note; note offs (`===`) and cells without a note stay |
| INSTR | sets the instrument (K1 one, K2 a cartridge; `AS THE TRACK` removes it) | with a note |
| VOLUME | section 4; past `7F` (`AS THE INSTRUMENT`) removes it | with a note, and those already holding a volume |
| a command, what it is | replaces the code with another (`NO COMMAND` removes it, the cell's later commands moving up) | holding that command |
| a command's value | section 4 | holding that command |
| `+ COMMAND` | K1 adds a command, its value as K2 starts it in the grid; then it is a line like the others | with a note (a command beside a note is the usual case; a value on every row is the grid's work, then INTERPOLATE) |
| the keys | the block transposed so its first note (rows down, tracks across) becomes the key's, as TRANSPOSE moves it; the first note sounds, the cursor stays | with a note |

- **A command a cell cannot take is left out there:** a cell with its four commands taken, or already holding the
  code it would be changed to. The toast says how many (`2 CELLS FULL`, `1 CELL HAS IT`).
- **A `*` command is offered only for the engines of the block's tracks;** a code changed or added on such a line
  reaches only the tracks of its engine.

## 4. Changing a value the cells do not share: K1 / K2 shift, K3 / K4 set

On a cell K3 and K4 do nothing in the note editor; on a block they set. So a value line (NOTE, VOLUME, a command's
value) has two ways to change:

- **K1 and K2 shift** every cell's value by the same steps (K1 a step, K2 a big step: a note an octave, the rest by
  16), keeping their differences: an accent line stays an accent line, a sweep stays a sweep, only higher or lower.
- **K3 and K4 set** every cell to one value (K3 a step, K4 a big step). The first turn makes them equal: up, all to
  the highest; down, all to the lowest; the next turns move that one value. On NOTE it writes one note into every
  cell with a note.
- **A line holding one value** changes the same with either pair.
- **INSTR and what a command is** have no differences to keep: K1 / K2 set them, and K3 / K4 do as K1 / K2.
- **The knobs' line** says it: `K1 SHIFT  K2 BY 16  K3 SET  K4 BY 16` (`K2 OCTAVE`, `K4 OCTAVE` on NOTE).
- **K1 / K2's shift stops where the first value meets its limit** (the highest at `7F` going up): no difference is ever
  lost, and the toast says it (`AT THE TOP`, `AT THE BOTTOM`). Past that, K3 / K4 set them.
- **A command whose value is a choice** (which effect AN EFFECT ON / OFF names) has no order to keep: K1 / K2 set it
  too.

## 5. The EDITOR page's PATTERN tab

The page marks blocks already (a drag, Shift and the arrows; COPY, CUT, PASTE, CLEAR, TRANSPOSE); its cell's panel
edits the cell at the cursor only. With a block of two cells or more marked, **the panel is the block's,** by the same
rules (sections 2-4), in the page's controls:

- **The where line:** `BLOCK 4 × 2 · ROWS 10-13 · TRACKS 01-02`.
- **NOTE:** the range over the keyboard (`C-2 … G-3`); a key transposes the block so its first note becomes it;
  with ONE NOTE on (a switch beside the octave; or Shift + a key) it writes that one note into every cell with a note
  (the FM-1's K3); − 12, − 1, + 1, + 12 shift the notes (as the toolbar's TRANSPOSE, which now counts as they do); NOTE OFF and NO NOTE are left out
  (CLEAR does what NO NOTE would).
- **INSTRUMENT:** the list shows the instrument, or `MIXED`; a pick goes into every cell with a note.
- **VOLUME and a command's value:** the range shown (`40 … 7F`), and two ways, side by side: **− 16, − 1, + 1, + 16**
  shift every cell's value (the FM-1's K1 / K2); the slider or the hex field sets every cell to one value (K3 / K4).
  VOLUME's SET box: on gives every cell with a note `7F`, where none was; off removes the volume from the block.
- **The commands:** a row for each command the block holds, by what it is, with its count (`CUTOFF · 6 OF 8`); its
  list replaces it in those cells, NO COMMAND removes it; an empty row adds one to every cell with a note. A `*` row is
  a code and an engine, as on the FM-1.
- **CLEAR THE CELL** becomes CLEAR THE BLOCK.
- **The shift stops where the first value meets its limit,** as K1 / K2's (`AT THE TOP` on the status line).
- **Each change is one step of the tab's UNDO,** as every change there; no HOME needed.
- **Full cells** are left out, the status line saying how many (`2 CELLS FULL`).
- A block of one cell keeps the cell's panel.

The page is plain JS: it takes no room in the firmware's slot.

## 6. The twins

The EDITOR page's FM-1 runs the firmware and gets it as it is. The playground's EDITOR screen gets its twin, with
the same tests: the cells reached by each line, the shift stopping at a limit, HOME's restore, one change in the edit
memory, a full cell, `*` lines across two engines.
