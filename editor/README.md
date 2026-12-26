<!-- SPDX-License-Identifier: GPL-3.0-only
     Copyright (C) 2026 Vasily Kazantsev -->
# PT/FM's editor, EDITOR

A page for the computer that adds content to the FM-1 and backs it up: **TABLE**, everything dropped on the page, and
**FM-1**, an image of what an FM-1 holds, side by side; items moved between them with everything they use; READ and
WRITE take the FM-1 panel to and from the device; every item edited in a tab of its own, with the FM-1's own pictures;
a repeating preview through the firmware's sound code. Its spec: [`../specs/editor.md`](../specs/editor.md).

## Using it

- **Build:** `python3 -I editor/build.py` (from `ptfm/`): the firmware compiled for the browser with the editor's part
  (`emulator/build.py --extra editor/wasm --define PTFM_EDITOR`, into `build/editor/wasm/`), then
  `dist/editor/editor.html`, one file with everything in it. `--page` writes the page again on the WebAssembly built
  last. Needs clang and lld with the wasm32 target, as the emulator does.
- **Open** `dist/editor/editor.html` in Chrome or Edge, from the file system. `editor/index.html` opened as it is loads
  its scripts from beside it and the WebAssembly from `build/editor/ed_wasm.js` (made by the build), for working on it.
- **READ / WRITE** find the FM-1 among the computer's MIDI ports each time and let it go after. Opened with `?virtual`
  after the file's name, the page's own firmware stands in for the FM-1 (its flash in this page only): the tests' way.
- **Both panels** are kept in this browser (IndexedDB) and survive a reload; one page at a time may change them.

## Files

| File | What |
|---|---|
| `index.html`, `editor.css` | the page and its look: the header with the tabs, the work area, the footer with the mini player and the status line; no sidebar; one panel at a time under 860 px |
| `js/model.js` | the panels' items and their rules, no DOM: items from records and back, references (patched in place, so what does not change keeps its bytes), content hashes, sizes, moves (reuse by hash, numbers kept or given, samples of their own numbered past the numbers references name, the system items replaced, a FAVORITES item put on as FB, changed built-ins, a built-in moved to the TABLE as a copy), DELETE and ALSO WHAT ONLY IT USES, the space as the uploader's planner places it, what WRITE would change, UNDO |
| `js/files.js` | FILES: both panels (groups, DETAILS / LIST / ICONS, filter, sorting, picking, keys, the menu, the selection bar, renaming, dragging, the space bar, the FM-1 panel's header, its built-ins and defaults) |
| `js/fm1.js` | READ, WRITE (the plan, CHANGED, the dialog), UPLOAD DISK, DOWNLOAD DISK, DOWNLOAD AS DISK (the TABLE's selection), REVERT, over `../fw/web/seed.js` |
| `js/drops.js` | files dropped on the TABLE: disks, MOD / S3M / XM, MIDI files, DX7 `.syx`, Juno-106 banks, sounds (one that looks like a Juno's tape asked about: CARTRIDGE or SAMPLE; the tapes that did not read listed in a dialog) |
| `js/player.js` | the preview: the firmware in an AudioWorklet, each kind's flash image, the repeat, the mini player |
| `js/pics.js` | the FM-1's pictures, drawn by the firmware (`wasm/ed_pics.c`) from an item's bytes |
| `js/tabs.js` | the tabs' frame (draft, SAVE, CLOSE, its own UNDO) and their controls (sections with the pictures beside their controls); `js/tab_pattern.js`, `tab_song.js` (with the FX setup), `tab_sample.js`, `tab_cart.js` (every engine, the keyboard; `js/points.js`: a sampler instrument's points zoomed in, SNAP TO ZERO), `tab_system.js` (SETTINGS, MIDI MAP, LOOPS, DJ SETUP, AUTOMATIONS) |
| `js/ui.js`, `js/keep.js`, `js/main.js` | the page's state, status line, dialogs, menus and icons; kept in the browser, one page at a time; the start |
| `js/records.js` | every record both ways, byte for byte (`tools/ptfm_records.py`'s twin: `tests/editor` keeps them equal); older versions converted wherever records come in (the loops' version 3 to 4); AUTOMATIONS' coding, the firmware's own (its events bit-packed, the parts split as it splits them) |
| `js/defs.js`, `js/cmds.js`, `js/util.js` | what is shown and edited, as tables (the FX's knobs, the settings, the engines' parameters, the MIDI map's controls); the commands as the grid shows and lists them; helpers |
| `js/cutting.js`, `js/slices.js` | cutting sounds, no DOM: the naming rule, TRIM SILENCE, slices found from a sound's level or placed by hand, joins with a crossfade, a kit's records (`slices.js`); new samples and kits put on a panel (SAVE AS A NEW SAMPLE, SAVE AS SAMPLES, MAKE A KIT) with the FM-1 panel's room checked as a move's (`cutting.js`) |
| `js/recorder.js` | the recorder over the page (● RECORD): the input, the meter, a take with its waveform, a selection, ▶ and SAVE as a loose sample; a take that is a Juno's tape read as it comes, SAVE AS CARTRIDGE |
| `js/slotops.js` | a cartridge's slots and what names them (cells, loops, favourites, the current instrument): the uses counted, a rearranging's SAVE rewriting every one |
| `js/tab_favorites.js` | a FAVORITES cartridge's tab: its 128 slots, each naming an instrument of another cartridge |
| `js/optimize.js` | samples made smaller, shared by the SAMPLE tab's OPTIMIZE and the TABLE's OPTIMIZE SAMPLES: a sample's source, its instruments' use of it, the levels, a new cut put in a panel with its sampler following |
| `js/conv_mod.js`, `js/ibxm_load.js`, `js/conv_midi.js`, `js/conv_syx.js`, `js/conv_sound.js` | the converters: modules read as IBXM's loaders read them, MIDI files, DX7 bulk and single-voice dumps, sounds |
| `js/xm_export.js` | EXPORT: a song as an XM module, its synth sounds rendered by the firmware's WebAssembly, its notes laid out on XM's channels; the layout S3M and MOD start from |
| `js/xm_classic.js` | EXPORT's S3M and MOD: the XM layout played channel by channel into the classic formats' cells, the samples' pitch, levels and 8 bits, the fades, the files written |
| `js/conv_juno.js`, `js/juno_tape.js`, `js/juno60.js`, `js/juno60_tables.js` | Juno-106 banks into Juno-106 cartridges: the patch messages (`.syx`), the Juno-106 Librarian's libraries (`.106`), the patch lists (`.pat`); the Juno-106's and the Juno-60's tapes read from sound (`juno_tape.js`); a Juno-60 patch as the closest Juno-106 one (`juno60.js`, its tables made by `tools/juno60/`) |
| `js/flash.js` | a flash image of records as a clean seeding lays them; `ED.Firmware`, one instance of the firmware on the page's thread (pictures, AUTO LEVEL, the tests' virtual FM-1) |
| `wasm/ed_glue.c`, `wasm/ed_pics.c` | the page's part of the firmware's WebAssembly: mounting an image, the edit memory, playing, AUTO LEVEL, the built-ins; the pictures (compiled with `PTFM_EDITOR`, which only this build defines) |
| `build.py` | the build |

## Tests

`sh tests/editor/run_tests.sh [MODULE...]` (from `ptfm/`; it builds first): the records against `tools/ptfm_records.py`,
the loops' record (`loops_test.js`), AUTOMATIONS (`automations_test.js`: the coding against the firmware's vectors,
`fw/tests/auto_vectors.json`, the parts, the item, READ and WRITE), the panels' rules (`model_test.js`), READ and WRITE against the virtual FM-1
(`device_test.js`), the preview's worklet playing each kind (`preview_test.js`) and the loops' SHIFT
(`loops_preview_test.js`), the converters (`conv_test.js`, modules given as arguments), EXPORT (`xm_test.js`: the demo disk's songs and songs made
for it, the modules given as arguments exported, read back and played; `classic_test.js`: the same as S3M and MOD,
every file read by a strict reader of the formats, the pitch of each note, a note's fade, MOD's one effect, the pans,
the budget, a MOD's samples kept byte for byte), the pictures against the
firmware's own screens (`pictures_test.js`), cutting (`slices_test.js`), a cartridge's slots (`slotops_test.js`), a
sampler instrument's points (`points_test.js`) and FAVORITES (`favorites_test.js`).

`sh tests/editor/run_page.sh [SCENARIO...]` (from `ptfm/`; it builds first; needs Chrome or Chromium, `CHROME=` to
name it): the page itself in a headless Chrome (`page_test.js`, through its DevTools protocol with Node's own fetch and
WebSocket), on `dist/editor/editor.html?virtual`, a scenario a file in `tests/editor/page/`: `files` (drops, a move,
the views, WRITE and READ, each kind's tab), `dialogs` (DELETE with what uses it, ALSO WHAT ONLY IT USES, REPLACE,
UNDO), `tabs` (each kind edited and saved, the FX chain dragged), `pictures`, `keys` (the side list, MIDI, the keyboard's
input kept, FILES' group headers), `new` (+ NEW), `backup` (WRITE's BACKUP), `down` (WRITE converting down), `whole` (WRITE of the whole user area), `optimize`
(a sample's OPTIMIZE, its instruments following on SAVE), `sampler` (a sampler's instruments naming any sample: SAMPLE, REPLACE SAMPLE, CREATE, DELETE, THE SAMPLES IT USES, PASTE bringing a sample, samples dropped on a sampler, PLAYED BY), `narrow` (a phone's width), `builtin` (a built-in moved to the TABLE as a copy), `loops_shift` (the LOOPS tab's SHIFT), `automations` (AUTOMATIONS' tab: its slots and events edited, slots pasted into another file's tab), `seldisk` (DOWNLOAD AS DISK), `favorites` (a FAVORITES cartridge; one moved onto the FM-1 panel as FB, the FM-1's one), `recorder` (● RECORD), `slices` (the SAMPLE tab's cutting), `slots` (many instruments at once) and `toolong` (a sample too long for the FM-1), `renumber` (SET NUMBER), `imported` (sounds dropped with an instrument each), `points` (a sampler instrument's points up close, SNAP TO ZERO), `xmexport` (the SONG tab's EXPORT in each format, the one picked last kept). Screenshots to look at in `build/editor/page/`. Run it before handing a build over.
