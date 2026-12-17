# The store

Status: **settled** (2026-10-09). The record: [the files proposal](../proposals/202610080050-fs.md),
section 1.

How PT/FM keeps its records in the FM-1's flash. The store is a log: records are appended into erased
flash, never rewritten in place, and nothing like a directory is kept. Each save writes only what
changed; an old version becomes garbage, and a block is erased only when nothing in it is still live.

## The flash

The flash is 1 MiB of NOR, one of the two chips FM-1s carry ([../hardware.md](../hardware.md#the-flash)).
- **Erase** works on 4 KB blocks and sets every bit to 1. **Program** writes 1 to 256 bytes within
  one 256 B page, and only clears bits.
- **A page can be programmed again, in pieces,** before its next erase, also after a power-cycle: no
  ECC over pages or chunks.
- About 100,000 erases a block; reads are unlimited.
- **An erase or a program stops code fetches,** so audio is silenced around them.
- **Measured on the FM-1,** with the interrupts off:

  | Operation | Time |
  |---|---|
  | erase, 4 KB | 17.1 ms |
  | program, 1 to 255 B | 1.93-2.0 ms, whatever the size |
  | program, a full 256 B page | 1.70 ms |
  | direct read | 6 us + 0.72 us a byte (16.1 us for 16 B; 2.95 ms for 4 KB) |
  | read in place, cold | 1.3 us a cache-line fill (0.36 us a 16 B read when sequential) |
  | CRC-32 of 4 KB (table) | 0.2 ms |

  So a write costs its programs and erases, not its bytes: a 4 KB block takes 16 page programs
  (27 ms) and an erase (17 ms).
- **Power, measured on the FM-1:**
  - power-cycles keep everything written;
  - in five power cuts while writing, no record was torn: a program under way seems to finish. A
    torn write stays possible, so every record carries a CRC;
  - an erase can be cut short: the block then reads almost all 0xFF, with a few bytes not
    ([The head, erases and wear](#the-head-erases-and-wear));
  - nothing outside the block being written was ever touched.

## Where things go

| Area | Holds |
|---|---|
| 0x000000 - 0x004000 | never: the boot code |
| **FWS, the firmware space**, 0x004000 - the firmware's end | the start check (0x004000 - 0x005000, the same in every build), then the firmware with its built-in instruments ([instruments.md](instruments.md#built-in-instruments)), written by installs |
| **FWS's free part,** after the firmware, up to 0x092000 | nothing: the room the firmware grows into |
| 0x092000 - 0x093000 | never: the firmware's mark and the SDK's files, written by installs |
| **the user area:** fast region 1, 0x093000 - 0x0E0000 (308 KB) | records; audio |
| update staging, 0x0E0000 - 0x0E5000 | PT/FM's update loader, kept: never the store's |
| **the user area:** fast region 2, 0x0E5000 - 0x0FF000 (104 KB) | records; audio (the debug build: to 0x0F7000, its debug part above, [../debug.md](../debug.md#the-debug-part)) |
| 0x0FF000 - 0x100000 | never: the packages' flash header reserves it for the chip |

The screens name the user area USER and the firmware space FWS ([../ui/saving.md](../ui/saving.md#fws)).

- **The user area** (the fast regions) holds every save and everything uploaded: patterns, songs, the
  loops and LOOPS' sets, cartridges, settings, sample audio. An install never touches it, and a power-on reads and
  checks it in about 40 ms ([Power-on](#power-on)).
- **FWS is the firmware slot: the firmware and what it carries, written only by an install.** It holds the
  built-in instruments (cartridges `F0`-`FA`), the keys' song `FE`, the
  EDITOR's empty pattern `FE` ([patterns.md](patterns.md#numbers)), and the defaults of every record the user
  may change (settings, DJ's setup, the loops, the MIDI map). They are part of the firmware's image: read in
  place as its own data, no records.
  - **The device never writes FWS.** Its free part, after the firmware's image, holds nothing and is never
    read: the room the firmware grows into.
  - **A built-in thing that was changed** is saved as a record in the user area under its own number
    (F0-FF), found before the firmware's own; its record deleted (BACK TO BUILT-IN), the firmware's own is
    back. A built-in thing never moves and has no DELETE.
  - **More room** in the user area comes from deleting things, the demo disk's among them.
- **Reading:** the user area and the built-in instruments are read in place, as the firmware's own data.
- **A reserve of 64 KB** (16 blocks) of the user area is advised free, for the device's saves and for
  compaction. The uploaders (the install page's, the emulator's) keep it when they can; a disk too big for that
  still goes in, to the user area's last block, and the plan says what fewer free blocks cost (LOW SPACE). The
  editor's WRITE does not keep it either, and says first what fewer free blocks cost
  ([../editor.md](../editor.md#the-fm-1-read-write-and-disks)): under the 40 KB a SAVE of new things keeps (below),
  nothing new is saved; under 3 blocks, nothing at all.
- **Installs:** the update loader writes the whole firmware slot, 0x004000 - 0x093000, and never the user
  area: installing PT/FM keeps everything the user made, the changed built-ins included. Other firmwares
  write the fast regions too: for PT/FM their install is the loss of everything, and a copy made with the
  editor page before (READ, then DOWNLOAD DISK: a disk) is how it comes back once PT/FM is installed again
  ([blob.md](blob.md#seeding)).
- **An install cut short by a power cut** is finished from update mode: at the next power-on the start check
  finds no mark that fits the firmware and starts the update loader kept in the staging, and the install
  page goes on ([../hardware.md](../hardware.md#updates-and-rescue)).
- **What other firmwares leave** in the fast regions (their settings at 0x0FC000-0x0FEFFF, their
  projects in region 1) holds no record of PT/FM's: those blocks count as free, and are erased when
  the head reaches them ([The head, erases and wear](#the-head-erases-and-wear)).
- **The update path** keeps its update record in RAM only; older firmwares also wrote a copy in the
  last 256 B of the staging (0x0E4F00), which nothing reads. PT/FM's update loader erases that one
  block (the staging's last) when it holds such a copy, and writes nothing else outside the slot: the
  user area is never touched by an install.

## A record

A 16-byte header, then the payload; the next record starts at the next multiple of 4.

| Bytes | Field |
|---|---|
| 0 | kind (0xFF: erased flash, the end of a block's records) |
| 1 | number: which cartridge, pattern, song, sample (00-FF) |
| 2 | sub: a pattern's, the loops' or a LOOPS set's part (0-15); the old audio's index in its cartridge (00-3F, kind 0x10); an automation's slot × 16 + its part (kind 0x32); else 0 |
| 3 | the kind's format version |
| 4-6 | the payload's length |
| 7 | flags: bit 0 the last record of its save; bit 1 deleted (no payload) |
| 8-11 | save number |
| 12-15 | CRC-32 of bytes 0-11 and the payload |

| Kind | What | Number | Sub | Version |
|---|---|---|---|---|
| 0x01 | DX7 cartridge ([instruments.md](instruments.md)) | the cartridge, 00-FF | 0 | 1 |
| 0x02 | Juno-106 cartridge | the cartridge | 0 | 1 |
| 0x03 | TB-303 cartridge | the cartridge | 0 | 1 |
| 0x04 | sampler cartridge: instruments only ([instruments.md](instruments.md#sample-instruments)) | the cartridge | 0 | 2 |
| 0x05 | FUSION cartridge | the cartridge | 0 | 1 |
| 0x06 | CHIP cartridge | the cartridge | 0 | 1 |
| 0x07 | FAVORITES cartridge ([instruments.md](instruments.md#favorites)) | the cartridge | 0 | 1 |
| 0x0F | a built-in cartridge deleted: its mark, no payload ([instruments.md](instruments.md#deleting-a-built-in-cartridge)) | the built-in's number, `F0`-`FF` | 0 | 1 |
| 0x10 | the old form's sample audio: kept as audio, never read ([below](#audio)) | its sampler cartridge | its index there, 00-3F | 1 |
| 0x11 | a sample: its entry and its audio ([instruments.md](instruments.md#samples), [ptr.md](ptr.md)) | the sample, 00-FF | 0 | 1 |
| 0x20 | pattern ([patterns.md](patterns.md)) | 00-FF | the part, 0-15 | 1 |
| 0x21 | song ([songs.md](songs.md)) | 00-FF | 0 | 1 |
| 0x22 | the loops ([loops.md](loops.md)) | 00 | the part, 0-15 | 4 |
| 0x23 | DJ's setup ([dj.md](dj.md)) | 00 | 0 | 1 |
| 0x24 | a LOOPS set: a copy of the loops with their solos ([loops.md](loops.md#sets)) | 00-EF (`F0`-`FF` kept for built-in sets, none yet) | the part, 0-15 (a part 16 made elsewhere kept, never read) | 1 |
| 0x30 | settings ([settings.md](settings.md)) | 00 | 0 | 1 |
| 0x31 | the MIDI map: MIDI learn's mappings ([midi.md](midi.md)) | 00 | 0 | 1 |
| 0x32 | AUTOMATIONS: the controls or the actions recorded, 16 slots ([automations.md](automations.md)) | 00 | the slot × 16 + the part, 0-255 | 1 and 2: a slot's parts CONTROLS' or ACTIONS' ([automations.md](automations.md#versions)) |

**Version** is each kind's current layout, the one the device reads ([disk.md](disk.md#versions)).

- **Records a SAVE writes are at most 4 KB** (a 4,080-byte payload) **and never cross a block.**
- **The one-of-a-kind records** (the settings, the loops, DJ's setup, the MIDI map, AUTOMATIONS): with none in the
  flash the device runs on the firmware's defaults (the loops empty, no mappings, every slot empty), and nothing is copied
  at power-on; the record is written at the first SAVE that changes it, into the user area.
- <a id="audio"></a>**Audio:** two kinds are audio, **0x11, the samples,** and **0x10, the old form's audio**
  (numbered under its sampler, from before samples were records of their own: [disk.md](disk.md#versions)). This
  firmware never reads 0x10 (it plays nothing, lists nothing and counts as no sample), but to the store both kinds
  are alike: a record of either may cross blocks (the scan takes it), and the blocks they lie in are audio blocks.
  So old audio stays whole, listed and in its place until a page converts it; taken for damage, its blocks would
  count free and a save could write over it first.
- **Audio has blocks of its own in the user area:** only the uploader writes it (the install page, the EDITOR
  page's WRITE, the emulator's), packed one record after another over consecutive blocks of one region, and no
  other record shares those blocks; the device writes no audio, only an audio record's deletion. So compaction
  never meets a block it cannot free.
- **The seven cartridge kinds share one number space:** a cartridge number is live in at most one of
  them. Writing a cartridge of another kind under a number deletes the old one in the same save. A sample's number
  is apart from them: sample `05` and cartridge `05` have nothing to do with each other. **Cartridge, pattern and song numbers `F0`-`FF` are the
  firmware's,** for its built-in things ([instruments.md](instruments.md#built-in-instruments),
  [patterns.md](patterns.md#numbers)): a record under one of them is a changed built-in. A cartridge there of
  a kind the firmware has no built-in of under that number (an earlier build's) is left out at power-on, dead,
  and its compaction drops it.
- **A deleted built-in cartridge leaves a mark:** a live record of kind 0x0F, version 1, length 0, under the
  built-in's number ([instruments.md](instruments.md#deleting-a-built-in-cartridge)). It is not a cartridge kind: the
  cartridges' number space does not take it in. Every lookup of a marked number finds nothing: the built-in is left
  out of every list and read as missing, as a deleted cartridge is. It is written in the same save as the changed
  copy's deletion when there is one, so a power cut never leaves the copy deleted and the built-in back; carried by
  compaction as any live record. A mark under a number where the firmware has no built-in is left out, dead, and its
  compaction drops it. Its deletion (RESTORE on the EDITOR page, FACTORY RESET) brings the built-in back.

## Saving

- **One save:** every record a SAVE writes carries the same save number, the next after the highest
  in the flash. The last one has flag bit 0.
- **All or nothing:** at power-on, the records of a save whose last record is missing or fails its CRC
  are ignored. A power cut leaves the state before the save, or after it.
  - *(proposed)* **A save cut short is spoilt at the next power-on,** the only write a power-on makes:
    the newest save, found without its last record, gets each record's kind byte programmed to 0, so it
    never counts later (~2 ms a record). Only the newest save can be told for cut: compaction may free a
    finished save's last record while its other records live on. The next save number is past every
    number seen, finished or not.
- **Whole records from the edits' pieces:** the edit memory holds only the pieces that changed (a pattern's
  tracks, a cartridge's slots, a small record whole: [ram.md](ram.md#editing-and-saving)); a save builds each
  changed record from its bytes in the flash and its pieces, one at a time in the store's 4 KB scratch, and
  writes it whole: records in the flash are always whole.
- **Whole pages:** a program costs the same whatever it writes, so a save lays its records out in RAM
  and programs page by page, the flag inside the last record's header rather than as a write of its
  own.

## Power-on

- **The scan:** every block's record headers in the user area are read in place; a big audio record's
  later blocks are skipped. The newest version of each object (kind, number, sub) wins; a deleted flag
  removes it. FWS's free part is not read: whatever an older firmware left there counts for nothing.
- **Two cartridge kinds under one number** (an older firmware, which does not know FAVORITES, kept its record
  but made another cartridge under the same number, and compaction may rewrite either as a newer save, so save
  order tells nothing): **another cartridge kind always wins over FAVORITES.** The FAVORITES record is left out
  (nothing refers to it) and the next SAVE writes its deletion.
- **A cartridge record under a marked number** (an older firmware, which keeps the mark it does not know, may save a
  changed copy there later, and compaction may rewrite either as a newer save, so save order tells nothing):
  **the cartridge always wins.** The built-in counts as not deleted (the copy its changed one), and the next SAVE
  writes the mark's deletion. A firmware that does not know the kind shows the built-in again.
- **The check:** the CRC of every record in the user area is checked (~30 ms for all 412 KB). SETTINGS →
  TOOLS → CHECK STORAGE checks them all again on request ([../ui/screens/settings.md](../ui/screens/settings.md)).
- **A record that fails its CRC** does not count. As its header may be wrong too, the scan finds the
  next record by trying each following 4-byte step for a header whose record checks: a bad record
  costs only itself.
- **What counts as damaged** (the count a seeding's answer carries, the FM-1's `DATA RECEIVED, # BAD RECORDS`, the
  pages' words) is what CHECK STORAGE names: a record whose CRC fails and that mattered, the one in use, one newer than
  it, or one with none in use. Nothing else counts: not a copy older than the one in use, not the old form's audio,
  not bytes that are no record. A deleted record's bytes stay in its blocks, which are free; when a save writes into
  some of them (a sample's audio crosses blocks), what is left there is an older copy failing its CRC, or a piece at a
  block's start that is no record: no damage, as nothing in use is lost. When the scan finds anything it cannot read,
  it reads once more to count by that rule.
- **The map:** what is live, and where, stays in RAM: 8 B a record's key, 4.4 KB for the 560 it lists at most
  ([The list of records](#the-list-of-records)). A store holding more keys, filled past them some other way, loses the
  rest here: the scan, walking the blocks in address order, keeps the first 560 it meets, and the blocks that hold only
  the others count free.
- **The scan's worst case,** a header every 16 B over all of the user area, takes 8.6 ms (a cold
  header read: 1.3 us in place).

## The head, erases and wear

- **The head** is where the next record goes: the erased tail of the open block, then the next free
  block in address order, wrapping around after the last. So the free blocks take their turns evenly
  (wear: [ram.md](ram.md#what-writing-costs)).
- **At power-on** the head is after the newest save's last record, if the rest of that block is all
  0xFF; else the next free block.
- **A block is checked before it is written:** every byte 0xFF (~0.1 ms in place), else it is erased
  again, as an erase cut short leaves a few bytes not 0xFF.
- **Erases are rare:** one when the head opens a block, about one save in six for small edits.

## Garbage and compaction

- An object's older versions are dead once a newer one is saved; a block with nothing live in it is
  free.
- **Compaction,** when free blocks run short: the live records of the block with the fewest live bytes
  are written again at the head, as a save of their own, and the block becomes free. Audio is never
  moved. Compaction works on the user area only.
- **A deleted record** (a header with flag bit 1, no payload) stays as long as another record of its object (an
  older version, deleted or not) is left in the flash outside its block: it hides them. Once none is, compaction drops
  it and spoils the older versions in its own block with it (each one's kind byte programmed to 0, as a power-on
  spoils a save cut short), so no later power-on finds them: the map lists what a power-on lists. The newest save's
  last record is never spoilt nor dropped (a power-on would take that save as cut short): compaction carries it along.
- **SAVE refuses** if it would leave fewer than 2 free blocks once compaction has run: compaction
  always needs room to move into. The screen says what to delete ([../ui/saving.md](../ui/saving.md)). Before that,
  it refuses a save the map could not list ([below](#the-list-of-records)).

## The list of records

The map ([Power-on](#power-on)) lists 560 records at most, a key each: the kind, the number and the sub.
- **What counts:** every record of the user area a power-on takes, each under its key. A cartridge, a sample, a song,
  the settings, DJ's setup, the MIDI map and a built-in cartridge's mark are one each; a pattern, the loops and a LOOPS
  set one a part (a pattern of 16 × 128 cells, every one full, up to 8: [patterns.md](patterns.md#parts-sizes-and-reading));
  the old form's audio one an index. A deleted record keeps its key listed while it is in the flash
  ([Garbage and compaction](#garbage-and-compaction)). The built-in things as the firmware has them are no records.
- **A save the map could not list is refused** whole, before anything of it is written (the deletions that can go
  first apart, below), whichever way the edits are written: SAVE, the save after a MOVE, SWAP or DELETE answered
  YES, CLEAN UP's, SAVE NOW, the MIDI CONTROLLER's.
  Nothing is lost: the changes stay in RAM, and the FM-1 asks ([../ui/saving.md](../ui/saving.md#storage-full)).
- **The count:** the keys listed, plus each record of the save whose key is not listed live (a deleted thing written
  again counts: reclaimed, its key comes back; but not the deleted record ending the newest save, which no reclaim
  takes: written again, it keeps its key). A thing written again in as many parts adds nothing; a deletion adds
  nothing, its key listed after the save as before it.
- **Deleted records make room at a later save:** a save that would list more than 560 first reclaims as many of the
  deleted records the map lists as it is over, each one's older versions spoilt, then itself, its key listed no more;
  the others stay listed till a later save at the limit needs them. Then it counts again. So a save is refused exactly
  when the things live and the records it writes take more than 560 keys. The newest save's last record is never
  spoilt: when it is a deleted record and the others are too few, the smallest live record (audio aside) is written
  again first, as a save of its own, while compaction keeps more than its 2 free blocks; with only those left, that
  deleted record stays listed, and the save may be refused by one more, unless it writes that thing again (its key is
  still listed: it takes none). These writes change nothing that is read, and
  a power cut among them leaves the same things live.
- **Deletions first** ([below](#the-room-for-the-editors-pattern)) hold here too: at the limit, a SAVE that deletes a
  song and makes a pattern goes through, its deletion written first and reclaimed by the rest; one that deletes a
  pattern and makes another is refused whole, as that deletion cannot go first, and goes through once the deletion has
  a SAVE of its own.
- **The uploaders plan within it** ([blob.md](blob.md#seeding)); a store filled past it some other way loses records
  at power-on ([above](#power-on)).

## The room for the EDITOR's pattern

The EDITOR's own pattern `FE` ([../ui/screens/editor.md](../ui/screens/editor.md#the-editors-own-pattern))
always has room to be saved:
- **8 blocks (32 KB) are kept for it,** the largest pattern's room ([patterns.md](patterns.md#size)), on top
  of the 2 blocks compaction needs. A SAVE is refused when what it writes, the EDITOR's pattern apart, would
  leave fewer than 10 free blocks once compaction has run; the EDITOR's pattern may use the 8.
- **An amount, not a place:** its record is written into the log at the head like any other, so its blocks
  take their turns with the rest (no wear of their own).
- **Saved as everything is,** all or nothing: the new copy is written beside the old one, so a power cut
  leaves what the last SAVE wrote. So the 8 blocks hold a full pattern once; rewriting one near its largest
  while the rest of the flash is full needs its room a second time, and that SAVE asks as any SAVE that does
  not fit ([../ui/saving.md](../ui/saving.md#storage-full)): the changes stay in RAM, and once something is
  deleted SAVE writes them.
- **Deletions first:** a SAVE that does not fit (the user area's room, or [the list of records](#the-list-of-records))
  writes its deletions first, as a save of their own, then the rest once compaction has freed their blocks (or the list
  has reclaimed their keys); a power cut between the two leaves the deletions saved and the
  rest not. Only deletions nothing among the changes could be made from go first: a thing deleted whole whose
  kind (patterns; songs; the cartridges; the samples; LOOPS' sets) has no new thing among the changes (one the flash does not
  hold, or one made anew, as MOVE and CLONE make), the EDITOR's pattern and the keys' song apart. A sample's
  deletion always qualifies (the FM-1 makes no samples), so it goes first and the samplers whose instruments it
  deleted follow; a power cut between leaves those instruments naming a missing sample
  ([instruments.md](instruments.md#samples)). Otherwise the SAVE goes [in parts](#a-save-in-parts).
- **STATUS** counts the 40 KB as used ([../ui/screens/status.md](../ui/screens/status.md)). The uploader's
  64 KB reserve covers them.

## A save in parts

A SAVE of the changes that does not fit at once, compaction run and its deletions written first
([above](#the-room-for-the-editors-pattern)), is saved in parts:
- **A part** is the most whole things, in the changes' order (by kind, then number), that fit as a SAVE counts room
  (above), a save of its own, all or nothing. Then their changes leave the edit memory (the flash holds them), the
  next part's compaction frees the records they replaced, and the rest is saved again: at once if it fits now, else
  in parts.
- **A thing changed costs room only until its part is written,** its old record freed after; a thing added, or grown,
  keeps its room. So a SAVE of changes alone (AUTO LEVEL ALL, an instrument's edits) asks only when one thing is bigger
  than all the free room.
- **Never ahead of the new:** a deletion something among the changes could be made from (a thing deleted whole whose
  kind has a new thing among the changes, as a MOVE or a CLONE makes) is in no part; it waits until the new thing is
  saved.
- **Only when not even the first thing fits** does the SAVE stop and ask
  ([../ui/saving.md](../ui/saving.md#storage-full)), the parts before saved; `# KB MORE NEEDED` is what that thing
  lacks.
- **A power cut between parts** leaves the parts before it saved and the rest not, each thing whole: a thing saved may
  name one not saved yet ([references.md](references.md#a-reference-to-nothing)).
- **Its progress** counts every part's records: one bar, 0 to 100.
