# Proposal: new note actions

Status: **settled** (2026-12-17); the specs lead: [files/commands.md](../files/commands.md#new-note). It changes [files/commands.md](../files/commands.md) (four commands of PT/FM's own),
[files/patterns.md](../files/patterns.md) (what a track's next note does), the player and its playground twin, the
EDITOR's note editor and grid ([ui/screens/editor.md](../ui/screens/editor.md)), the EDITOR page's command list
([editor.md](../editor.md)), the help and the manual.

A track plays one note at a time in the trackers PT/FM reads songs from (ProTracker, Scream Tracker 3, FastTracker 2):
a track's next note ends the one before at once, whatever its release. PT/FM so far lets the note before go into its
release, ringing on beside the new one: with a long release the two are heard together, unlike in those trackers.
Impulse Tracker settles it note by note, an instrument's "new note action" (cut by default; continue, note off or
note fade), set again by a command (`S73`-`S76`) on any row for the note playing.

This proposal does it Impulse Tracker's way: **a track's next note cuts the note before by default,** and four
commands say what a note does when the next one comes.

## 1. The cut

- **A track's next note cuts the track's current note:** the note it started last, held or already let go (`===`,
  `Kxx`) and in its release. The cut is NOTE CUT's (`ECx`): the note fades out over its next block (1.45 ms, no
  click), then is gone. The new note starts as before.
- **When:** at the tick the new note starts, `EDx`'s delayed note and `E9x`'s retrigger included.
- **What is not a new note** (the note playing goes on, nothing cut): a slide to the note (`3xx`, `5xy`, `~Mx`),
  `LEG`, a note off, an instrument with no note, a row with no note.
- **A FUSION note** is all its layers: the next note cuts every layer still sounding.
- **The TB-303** keeps its own rule: a track's next note takes the line (sliding after `SLD`); the four commands do
  nothing on a TB-303 track.
- **A muted track** cuts as one heard: its new note starts as a ghost, the note before is cut.
- **A cut note is gone:** it does not come back as a ghost note when an engine frees.

## 2. The four commands

PT/FM's own, after `LEG` ([files/commands.md](../files/commands.md#ptfms-own-0xc0-0xff)):

| Code | Shown | Name | What the note does when the track's next note comes |
|---|---|---|---|
| 0xD4 | `CUT` | NEW NOTE: CUT | it is cut (the default; written, it takes back an earlier command) |
| 0xD5 | `CON` | NEW NOTE: CONTINUE | it goes on as it is, held, under the new notes |
| 0xD6 | `OFF` | NEW NOTE: NOTE OFF | it is let go into its release, ringing on: what every note did before |
| 0xD7 | `\xx` | NEW NOTE: FADE | it fades out over the value's ticks (1-255; 0 read as 1): `\08`, `FADE OVER 8 TICKS` in the note editor |

- **On the note's row or any row after it:** a command sets it for the track's current note, the one playing; on a
  row with a note, for that note. It holds until the track's next note, which carries out the note's action and
  starts again from CUT.
- **`CUT`, `CON` and `OFF` have no value** (`00` written, any other read as `00`).
- **A note sent on by `CON`, `OFF` or `FAD` sounds in the background:** the track's later notes do not cut it; it
  ends by itself (its release, a sample's end, the fade), or at the track's `===`, `Kxx` or `ECx` (below), the
  song's stop or end, CUT, or when the voices run out (the usual order: [ui/screens/settings.md](../ui/screens/settings.md)).
- **`===`, `Kxx` and `ECx` reach the background too:** a note off lets go every note the track still holds, a note
  cut cuts every note the track still sounds. Impulse Tracker has commands of their own for it (`S70`-`S72`); MOD,
  S3M and XM never leave a note in the background, so nothing changes for them.
- **`CON` on a note that is let go** changes nothing: it rings on in its release in the background, as with `OFF`.

## 3. What changes for songs

- **Songs made before** play with the cut: a note that rang on into the next now stops at it. Where the old sound is
  wanted, `OFF` on that note brings it back. The changelog and the release notes say so.
- **MOD, S3M and XM converted on the EDITOR page** play as their trackers do, with nothing added; the converter's test
  (a converted song rendered as upstream IBXM renders the original) comes closer where an instrument has a release.
- **LOOPS, the keys and DJ:** DJ's decks play songs, so the cut holds there. The keys play as before (a key's note is
  its own). LOOPS' lanes ring on (§4.4).

## 4. Open

1. **The demo disk** (settled 2026-12-17): its tools write `OFF` on a note whose tail is still heard (above -60 dB)
   when the track's next note starts, and only there: every song renders as before (a test compares the renders), and
   the rest of each song shows the default at work.
2. **`FAD`'s value** (settled 2026-12-17): ticks, 1-255 (as `ECx` and `EDx` count; a row would be too coarse for a
   short fade), shown on the grid as `\` and two hex digits (`\08`): the falling slash a fade, a sign as the other
   groups have, the value in sight; no other command uses `\`, and the device's font has it.
3. **A FUSION instrument's layers** (settled 2026-12-17): a FUSION row has no next note of its own (a row is a key's
   layers, played together for the note's length), so:
   - **a layer's own row takes the four commands,** each for its layer: what that layer does when the track's next
     note comes (a drum layer cut, a pad layer `OFF`, in one instrument), as an instrument's new note action is in
     Impulse Tracker. A command in the song's cell is newer and sets it for every layer of that note;
   - **`E9x` in a layer's row cuts the instance before,** as a retrigger does in the classic trackers (and as a
     song track's `E9x`, §1): the player already does so (each start fades the one before out over a block);
   - the demo disk's FUSION cartridge takes `OFF` where a layer's tail is heard, as its songs do (1 above).
4. **LOOPS' lanes** (settled 2026-12-17) **keep ringing on,** as `OFF` everywhere: a loop is played on the keys, which
   never cut, and a POLY lane is often taken again while its last note's release rings; a loop holds no commands, so it
   could not carry `OFF` itself. Nothing in LOOPS changes. Crossing over:
   - **a loop sent into a pattern** (SAVE TO PATTERN, and RECORD LIVE's song, which writes every note as it sounds)
     gets `OFF` on every note, so the song plays it as the loops did (the FM-1 cannot measure a tail);
   - **a song's track loaded as a loop** loses its commands, as a loop holds none: its notes ring on, a lane's way (the
     LOOPS chapter says so).
5. **The EDITOR page** (settled 2026-12-17): nothing beyond the commands themselves; a song made before is given
   `OFF` by hand where its old sound is wanted.

## 5. The cost

- **The firmware, measured in a prototype:** no RAM. A track's action (its current note's and its row's next note's,
  a byte) and `FAD`'s ticks (a byte each) take bytes the track's record left to alignment (it stays 80 B, checked by the
  build); a voice fading keeps its ticks in the layers' `ECx` count and a flag in its FUSION byte (the TB-303 never
  fades: it keeps its own rule). Slot: +656 B in the release (2,164 B left), +944 B in the debug build (1,340 B left).
  CUT, OFF and CON use what the player already does (NOTE CUT, the let-go, the held note); `FAD` lowers the voice's
  level by a tick's share of what is left, so it reaches silence at its last tick, then cuts it.
- **On the FM-1** (the prototype's debug build): KEYS and DJ's scenarios as before; DJ HEAVY 18 late halves in 30 s,
  61.8 % mean on core 1 (1.3: 18, 61.5 %).
- **The twins:** the playground's player, its command table and help; the EDITOR page's command list and note editor
  names; the manual (the commands' appendix, the EDITOR chapter).

## 6. Tests

- The player: a long-release note cut at the next note (DX7, JUNO-106, CHIP, sampler, FUSION); `OFF` ringing on as
  before (renders equal to today's); `CON` held under the next notes and let go at `===`; `FAD` reaching silence
  after its ticks; `ECx` and `===` reaching the background; `3xx` and `LEG` cutting nothing; a muted track; a chase
  from a later row; DJ.
- The playground twin the same; the EDITOR page's converter tests against upstream IBXM.
