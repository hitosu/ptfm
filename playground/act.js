/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* PT/FM UI playground: the action layer (specs/proposals/202612071836-action-automations.md, section 2), fw/core/ui/act.c's
 * twin. Every change the player makes goes through PTFM.act.act(id, params): it checks the action's needs, makes it and
 * hands it to the recorder (scr-auto.js, U.auto.act); a playback makes the same actions with actMade. The actions'
 * numbers, their parameters' lengths and bytes, and their results are the firmware's (fw/core/ui/act.h), with one
 * difference: FIELD_SET names a field by the firmware's fixed number where the playground's model knows it (an FX
 * knob by its FX command's code, a mixer field, a setting, a song's property by its byte), and an instrument's parameter
 * by its place in its type's list here (the firmware: its first bit in the slot, a layout the playground does not keep),
 * so an automation recorded here plays here. The screens register what is theirs (A.on: LOOPS', the EDITOR's,
 * INSTRUMENTS', SONGS'; A.fields: a record kind's FIELD_SET), as the firmware's lp_act, ed_act, in_act, so_act do. */
PTFM.act = (function () {
    "use strict";
    const M = PTFM.model, U = PTFM.ui;
    const NAMES = ["FIELD_SET", "MUTE", "SOLO", "NOTE_ON", "NOTE_OFF", "INSTRUMENT_PICK", "FX_RESET", "CURSOR", "WRITE_NOTE",
        "PLAY", "PAUSE", "REWIND", "STOP_TO_START", "JUMP", "CUT_BEGIN", "CUT_END", "SOLOS_TO_MUTES", "NOTE_PRESSURE",
        "NOTE_BEND", "PUNCH_BEGIN", "PUNCH_HOLD", "PUNCH_END", "BYPASS_BEGIN", "BYPASS_END", "CUT_EFFECTS_OFF", "FX_MOVE",
        "LOOP_SELECT", "LOOPS_ALL_ON", "LOOPS_ALL_OFF", "LOOP_CUT", "LOOP_UNCUT", "LOOP_QUANTIZE", "LOOP_INSTRUMENT", "LOOP_MOVE",
        "LOOP_DELETE", "LOOPS_DOUBLE", "LOOPS_CLEAR", "STAGE_POWER", "STAGE_MODE", "STAGE_CLEAR", "STAGE_TO_LOOP",
        "STAGE_FROM_LOOP", "LOOPS_TO_PATTERN", "LOOPS_FROM_PATTERN", "SET_STORE", "SET_LOAD", "SET_RENAME", "SET_DELETE",
        "ARM", "DISARM", "COUNT_IN_CANCEL", "STAGE_REST", "STAGE_NOTE_ON", "STAGE_NOTE_OFF", "LOOPS_NOTE_ON", "LOOPS_NOTE_OFF",
        "EDIT_BEGIN", "EDIT_END", "CELL_SET", "TAKE_CELL_INSTRUMENT", "EDITOR_REC", "BLOCK_COPY", "BLOCK_CUT", "BLOCK_PASTE",
        "BLOCK_PASTE_MIX", "BLOCK_CLEAR", "BLOCK_MOVE", "BLOCK_SWAP", "BLOCK_TRANSPOSE", "BLOCK_INTERPOLATE", "ROW_INSERT",
        "ROW_DELETE", "BLOCK_SET", "PATTERN_OPEN", "PATTERN_EMPTY", "PATTERN_LOAD", "PATTERN_STORE",
        "SAMPLE_SET", "RENAME", "SLOTS_COPY", "SLOTS_PASTE", "SLOTS_INIT", "SLOTS_DELETE", "SLOTS_MOVE", "SLOTS_SWAP",
        "SAMPLE_REPLACE", "SAMPLE_INSTRUMENT_NEW", "CARTRIDGE_NEW", "CARTRIDGE_CLONE", "CARTRIDGE_MOVE", "CARTRIDGE_DELETE",
        "FAV_ADD", "FAV_REMOVE", "FAV_SET",
        "SONG_NEW", "SONG_CLONE", "SONG_MOVE", "SONG_DELETE", "SONG_RENAME", "SONG_ORDER", "PATTERN_NEW", "PATTERN_CLONE",
        "SONGS_PLAY_MODE", "UNLOAD_SONG", "SONG_STEP", "SONG_SPEED", "SONG_VOLUME",
        "FUSION_NEW", "STAGE_ERASE", "STAGE_PATTERN"];
    const A = { OK: 0, SKIP: 1, NOTMET: 2, FULL: 3, PMAX: 32, NAMES };
    NAMES.forEach((n, i) => { A[n] = i + 1; });
    A.COUNT = NAMES.length + 1;
    /* EDIT_BEGIN / EDIT_END's mode; SONG_ORDER's change; a target of the transport and the mutes (else a song's number) */
    A.AE = { NOTE_EDITOR: 1, INSTRUMENTS: 2, SONG_ORDER: 3 };
    A.SO = { SET: 0, INSERT: 1, REMOVE: 2, AFTER: 3 };
    A.AT = { EDITOR: 0xF8, LOOPS: 0xF9, DJ: 0xFA, DECK_L: 0xFB, DECK_R: 0xFC };
    /* FIELD_SET's items and fields (act.h's AF_*, LPF_*); the record kinds (specs/files/README.md) */
    A.AF = { SETUP: 0xFF, BYTE: 0x100, SWITCH: 0x200, ROUTING: 0x300, KEYS: 0xFE, KEYS_DRY: 125, LOOP_NEW: 0x10,
             LOOP_SHIFT: 0x10, PROPS: 0xFE };
    A.LPF = { TEMPO: 0, SWING: 1, LENGTH: 2, GRID: 3, QUANT: 4, LEGATO: 5, COUNTIN: 6, KEYS_MONO: 7, NEW: 8 };
    A.REC = { DX7: 1, JUNO: 2, TB303: 3, SAMPLER: 4, FUSION: 5, CHIP: 6, FAV: 7, PATTERN: 0x20, SONG: 0x21, LOOPS: 0x22,
              DJ: 0x23, SETTINGS: 0x30 };
    A.KEYS_SONG = 0xFE;                 /* the keys' song's number (no song at all) */
    /* each one's parameters (-1: FIELD_SET's 6-9), act.c's table */
    const LEN = [0, -1, 3, 2, 2, 1, 2, 3, 2, 2, 4, 1, 1, 1, 2, 0, 0, 1, 3, 2,
                 1, 1, 2, 2, 2, 2, 4,
                 1, 0, 0, 2, 1, 2, 4, 2, 1, 0, 0, 1, 1, 0, 2, 1, 2, 6, 2, 1, 13, 1,
                 1, 0, 0, 1, 4, 1, 3, 1,
                 2, 2, 16, 0, 1, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 15, 3, 2, 3, 2,
                 3, 14, 3, 2, 3, 4, 4, 4, 3, 3, 2, 2, 3, 2, 3, 3, 4,
                 3, 2, 2, 2, 17, 4, 3, 2, 1, 0, 1, 3, 1,
                 6, 2, 24];
    if (LEN.length !== A.COUNT) throw new Error("act.js: LEN has " + LEN.length + " entries, " + A.COUNT + " wanted");
    A.LEN = LEN;
    /* the screens' own: on.loops (LOOP_SELECT .. LOOPS_NOTE_OFF, the transport, mutes and solo of LOOPS), on.editor (the
     * EDITOR's), on.instr (from SAMPLE_SET), on.songs (from SONG_NEW, the order's edit mode); edit[mode] an edit mode's
     * EDIT_BEGIN / EDIT_END; fields[kind] (num, item, f, v) a record kind's FIELD_SET */
    A.on = {};
    A.edit = {};
    A.fields = {};
    let byPlay = 0;
    A.playing = () => byPlay;          /* 1 while a playback's action is made */
    A.res = ok => ok ? A.OK : A.FULL;  /* (U.edit's answer: false, the edit memory full and its question asked) */
    const val = (p, at, n) => {        /* a value of n bytes (1-4), little-endian, signed */
        let v = 0;
        for (let i = n - 1; i >= 0; i--) v = v * 256 + (p[at + i] & 255);
        return n < 4 ? (v << (32 - 8 * n)) >> (32 - 8 * n) : v | 0;
    };
    A.val = val;

    /* ---- what plays ---- */
    const P = () => PTFM.player;
    const songNow = () => P().playingSong();
    /* what the transport acts on now (AT_*, or the song held), act.c's act_target */
    A.target = () => {
        const w = P().what;
        return w === "loop" ? A.AT.EDITOR : w === "loops" ? A.AT.LOOPS : w === "dj" ? A.AT.DJ
             : w === "song" && P().kept.lastSong != null ? P().kept.lastSong : U.song;
    };
    /* what the tracks' mutes and solo act on: LOOPS and DJ held, the current song */
    A.tracks = () => { const t = A.target(); return t === A.AT.LOOPS || t === A.AT.DJ ? U.song : t; };

    /* ---- FIELD_SET: kind (bit 7: a question it raised answered), number, item, field (2 B), value (1-4 B) ---- */
    /* the FX setup of a record (kind, number): a song's (the keys' song FE), LOOPS', DJ's; null none */
    A.setupOf = (kind, num) => kind === A.REC.LOOPS ? M.state.loops : kind === A.REC.DJ ? M.state.dj
        : kind === A.REC.SONG ? (num === A.KEYS_SONG ? M.state.keys : M.state.songs[num] || null) : null;
    /* the record (kind, number) of an FX setup object */
    A.recOf = s => s === M.state.loops ? [A.REC.LOOPS, 0] : s === M.state.dj ? [A.REC.DJ, 0]
        : s === M.state.keys ? [A.REC.SONG, A.KEYS_SONG] : [A.REC.SONG, M.state.songs.indexOf(s)];
    /* an FX knob's field: its FX command's code, else AF_BYTE + the setup's byte (the METRONOME's: 9, 11, 12, 13) */
    A.knobField = (name, k) => name === "METRONOME" ? A.AF.BYTE + (k ? 10 + k : 9) : M.fxCode(name, k);
    function knobOf(f) {               /* the effect and knob of a field (k -1: its switch); null none */
        if (f >= A.AF.SWITCH && f < A.AF.SWITCH + M.FX_ORDER.length) return { name: M.FX_ORDER[f - A.AF.SWITCH], k: -1 };
        for (const name of M.FX_ORDER)
            for (let k = 0; k < M.FX[name].knobs.length; k++) if (A.knobField(name, k) === f) return { name, k };
        return null;
    }
    const fxEdit = fn => { const r = A.res(U.edit(fn)); if (!r) PTFM.audio.fxNow(); return r; };
    function setFx(s, f, v) {
        const fx = s.fx;
        if (f === A.AF.ROUTING) {     /* GLOBAL / SENDS (not DJ's) */
            if (s === M.state.dj) return A.NOTMET;
            const r = v ? "SENDS" : "GLOBAL";
            if (fx.routing === r) return A.SKIP;
            return fxEdit(() => {
                if (r === "GLOBAL") {
                    fx.chain = fx.chain.filter(n => !M.SENDS.includes(n));
                    fx.chain.splice(fx.chain.indexOf("SENDS") + 1, 0, ...M.SENDS);
                } else {
                    fx.chain = fx.chain.filter(n => n !== "SENDS");
                    fx.chain.splice(fx.chain.findIndex(n => M.SENDS.includes(n)), 0, "SENDS");
                }
                fx.routing = r;
            });
        }
        const kn = knobOf(f);
        if (!kn) return A.NOTMET;
        if (kn.k < 0) {
            if (fx.on[kn.name] === !!v) return A.SKIP;
            const r = fxEdit(() => { fx.on[kn.name] = !!v; });
            if (!r) PTFM.audio.fxUnset(kn.name, -1);   /* (heard as the song's commands would have it) */
            return r;
        }
        const d = M.FX[kn.name].knobs[kn.k];
        v = d.list ? U.clamp(v, 0, d.list.length - 1) : U.clamp(v, d.min, d.max);
        if (fx.knobs[kn.name][kn.k] === v) return A.SKIP;
        const r = fxEdit(() => { fx.knobs[kn.name][kn.k] = v; });
        if (!r) PTFM.audio.fxUnset(kn.name, kn.k);
        return r;
    }
    const MIXK = M.MIX_ROWS.map(r => r.k);
    function fieldSet(p) {
        const kind = p[0] & 0x7F, f = p[3] | p[4] << 8, v = val(p, 5, p.length - 5);
        if (kind === A.REC.SONG && p[2] === A.AF.PROPS && A.songField) return A.songField(p[1], f, v);   /* (SONGS') */
        if (A.fields[kind]) return A.fields[kind](p[1], p[2], f, v, p[0] >> 7);   /* (an instrument's, the settings', a
                                                         * pattern's, LOOPS'...) */
        return A.fieldMixer(kind, p[1], p[2], f, v);
    }
    /* an FX setup's FIELD_SET (item AF_SETUP) or a mixer field (0-5) of a setup's column; LOOPS' NEW (item AF_LOOP_NEW)
     * RAM's, no edit */
    A.fieldMixer = (kind, num, item, f, v) => {
        const s = A.setupOf(kind, num);
        if (!s) return A.NOTMET;
        if (item === A.AF.SETUP) return setFx(s, f, v);
        if (f > 5) return A.NOTMET;
        const k = MIXK[f];
        if (kind === A.REC.LOOPS && item === A.AF.LOOP_NEW) {   /* (NEW: the next loop's) */
            if (M.loopsNew(s)[k] === v) return A.SKIP;
            M.loopsNewSet(k, v);
            if (A.loopsMixed) A.loopsMixed();
            return A.OK;
        }
        const row = s.mixer && (kind !== A.REC.LOOPS || item < s.list.length) ? s.mixer[item] : null;
        if (!row) return A.NOTMET;
        if (row[k] === v) return A.SKIP;
        const r = fxEdit(() => { row[k] = v; });
        if (!r && kind === A.REC.LOOPS && A.loopsMixed) A.loopsMixed();
        return r;
    };
    /* FIELD_SET of record kind / number / item, field f, to v (the screens' one call for it): its bytes as few as hold
     * it, its sign kept, as act.c packs them */
    A.field = (kind, num, item, f, v) => {
        const p = [kind & 255, num & 255, item & 255, f & 255, f >> 8 & 255];
        let x = v | 0;
        do { p.push(x & 255); x >>= 8; } while (x !== 0 && x !== -1 && p.length < 9);
        if (p.length < 9 && (p[p.length - 1] & 128) && v >= 0) p.push(0);
        return A.act(A.FIELD_SET, p);
    };

    /* FIELD_SET of the settings (ui_set.c's ui_set_field): item 0 field 125 KEYS (0 THROUGH FX, 1 DRY); item AF_KEYS the KEYS
     * column, its field a mixer field (0 LEVEL in dB, KEYS GAIN); items 0x10-0x1F a GATE pattern (the user's 16-31), its
     * field a step 0-15, its value OFF, ON, X2, X3, X4 */
    A.fields[A.REC.SETTINGS] = (num, item, f, v) => {
        if (num) return A.NOTMET;
        if (item === 0 && f === A.AF.KEYS_DRY && (v === 0 || v === 1)) {
            const w = v ? "DRY" : "THROUGH FX";
            if (U.set("KEYS") === w) return A.SKIP;
            U.changeSetting("KEYS", w);
            return A.OK;
        }
        if (item === A.AF.KEYS && f >= 0 && f < 6) {
            const k = MIXK[f];
            if ((k === "lvl" ? U.set("KEYS GAIN") : U.set("KEYS MIX")[k]) === v) return A.SKIP;
            if (k === "lvl") U.changeSetting("KEYS GAIN", v);
            else U.changeSetting("KEYS MIX", { ...U.set("KEYS MIX"), [k]: v });
            return A.OK;
        }
        if (item >= 0x10 && item < 0x20 && f >= 0 && f < 16 && v >= 0 && v <= 4) {
            const g = M.state.gates[item];
            if (g.steps[f] === v) return A.SKIP;
            return fxEdit(() => { g.steps[f] = v; });
        }
        return A.NOTMET;
    };

    /* ---- the transport ---- */
    function transport(id, p) {
        const t = A.target(), here = p[0] === t && P().what != null;
        if (p[0] === A.AT.LOOPS && A.on.loops) return A.on.loops(id, p);   /* (LOOPS: their play position, the arm,
                                                         * the stage's keys) */
        if (id === A.PLAY && p[0] < 0xF0) return songPlay(p[0], p[1], p[2], p[3]);
        /* (the EDITOR's pattern from a row: the EDITOR open; a resume, bit 1, as below: PLAY on another screen) */
        if (id === A.PLAY && p[0] === A.AT.EDITOR && !(p[3] & 2)) return A.on.editor ? A.on.editor(id, p) : A.NOTMET;
        if (id === A.JUMP) {           /* (a song playing: on to the position as the row ends) */
            const h = P().at(), s = M.state.songs[p[0]];
            if (!here || p[0] >= 0xF0 || !P().playing || !s || p[1] >= s.order.length || songNow() !== p[0]) return A.NOTMET;
            if (h && p[1] === h.pos) return A.SKIP;
            P().skip(p[1] - (h ? h.pos : 0));
            return A.OK;
        }
        if (!here) return id === A.PLAY ? A.NOTMET : A.SKIP;
        if (id === A.PLAY) {           /* (a resume: the EDITOR's pattern, DJ's decks, LOOPS before they had their own) */
            if (P().playing) return A.SKIP;
            if (P().what === "loop") P().playLoop(P().kept.loop.pat);
            else if (P().what === "dj") P().djPlayButton();
            else if (P().what === "loops") P().playLoops();
            else return A.NOTMET;
        }
        else if (id === A.PAUSE) { if (!P().playing) return A.SKIP; P().pause(); }
        else if (id === A.REWIND) P().rewind();
        else { if (P().playing) P().pause(); P().rewind(); }
        return A.OK;
    }
    /* PLAY of a song (ui.c's ui_song_play): mode bit 0 SONGS' play mode taking hold, bit 1 a resume (on from where it
     * paused there) */
    function songPlay(song, pos, row, mode) {
        const s = M.state.songs[song], k = P().kept;
        if (!s || pos >= s.order.length) return A.NOTMET;
        const here = P().what === "song" && k.lastSong === song, at = k.song[song] || { pos: 0, row: 0 };
        if (here && P().playing && mode & 2) return A.SKIP;
        if (mode & 1) P().holdMode();
        if (mode & 2 && here && at.pos === pos && at.row === row) P().playSong(song);
        else P().playSong(song, pos, row);
        return A.OK;
    }
    /* PLAY of a song from where PLAY takes it (ui.c's ui_play_song_m): from a position picked, else its start, or where
     * it paused (the same song); mode as above. False refused (NO SONG TO PLAY) */
    A.playSongFrom = (song, from, mode = 0) => {
        const s = M.state.songs[song], k = P().kept;
        if (!s || !s.order.length) { U.refuse(U.B.PLAY); U.toast("NO SONG TO PLAY"); return false; }
        if (from != null) A.act(A.PLAY, [song, from, 0, mode]);
        else if (k.lastSong !== song || P().what !== "song") A.act(A.PLAY, [song, 0, 0, mode]);
        else { const at = k.song[song] || { pos: 0, row: 0 }; A.act(A.PLAY, [song, at.pos, at.row, mode | 2]); }
        return true;
    };

    /* ---- the mutes and solo; the keys' notes ---- */
    function mute(p) {
        if (p[0] === A.AT.LOOPS) return A.on.loops ? A.on.loops(A.MUTE, p) : A.NOTMET;
        if (p[0] !== A.tracks() || p[1] > 15) return A.NOTMET;
        if (!U.mutes[p[1]] === !p[2]) return A.SKIP;
        U.mutes[p[1]] = !!p[2];
        P().mutesChanged();
        return A.OK;
    }
    function solo(p) {
        const s = p[1] > 15 ? -1 : p[1];
        if (p[0] === A.AT.LOOPS) return A.on.loops ? A.on.loops(A.SOLO, p) : A.NOTMET;
        if (p[0] !== A.tracks()) return A.NOTMET;
        if (U.solo === s) return A.SKIP;
        U.solo = s;
        P().mutesChanged();
        return A.OK;
    }
    /* the voices the notes sound in: the hand's key's own (U.keyOn names it, so its light and pressure follow), a
     * playback's by the note */
    const voice = {};
    A.byKey = null;
    function note(on, p) {
        const m = p[0];
        if (m < 12 || m > 127) return A.NOTMET;
        if (!on) { if (voice[m]) { P().noteOff(voice[m]); delete voice[m]; } }
        else {
            if (voice[m]) P().noteOff(voice[m]);
            const n = m - U.midi(0);   /* (a playback's: the key that plays its note now, as its light and pressure
                                        * follow a key; off the keys, a voice of its own) */
            voice[m] = A.byKey != null ? "k" + A.byKey : n >= 0 && n < 27 ? "k" + n : "a" + m;
            P().noteOn(voice[m], m, U.inst, p[1], -1);
        }
        if (byPlay && PTFM.midiOut) PTFM.midiOut(m, on ? p[1] : 0, on);   /* (a playback's notes out as the keys' were) */
        return A.OK;
    }
    A.noteVoice = m => voice[m] || null;
    let bend = 0;

    function made(id, p) {
        const n = p.length;
        if (!(id > 0 && id < A.COUNT) || (LEN[id] >= 0 ? n !== LEN[id] : n < 6 || n > 9)) return A.NOTMET;
        switch (id) {
        case A.FIELD_SET: return fieldSet(p);
        case A.MUTE: return mute(p);
        case A.SOLO: return solo(p);
        case A.NOTE_ON: return note(1, p);
        case A.NOTE_OFF: return note(0, p);
        case A.INSTRUMENT_PICK: {
            const ref = p[0] << 8 | p[1], c = M.cart(p[0]);
            if (!c) return A.NOTMET;
            if (U.place === ref) return A.SKIP;
            U.setInst(ref);
            return A.OK;
        }
        case A.PLAY: case A.PAUSE: case A.REWIND: case A.STOP_TO_START: case A.JUMP: return transport(id, p);
        case A.CUT_BEGIN: case A.CUT_END: return U.cutAct(id === A.CUT_BEGIN);
        case A.SOLOS_TO_MUTES:         /* (a song's, the EDITOR's: every track but the soloed one muted, no solo) */
            if (p[0] === A.AT.LOOPS) return A.on.loops ? A.on.loops(id, p) : A.NOTMET;
            if (p[0] !== A.tracks()) return A.NOTMET;
            if (U.solo < 0) return A.SKIP;
            for (let t = 0; t < U.mutes.length; t++) U.mutes[t] = t !== U.solo;
            U.solo = -1;
            P().mutesChanged();
            return A.OK;
        case A.NOTE_PRESSURE:          /* note, its gain (Q8): the voice its key sounds in */
            if (U.notePress) U.notePress(p[0], (p[1] | p[2] << 8) / 256);
            return A.OK;
        case A.NOTE_BEND: {            /* +-2 semitones in 1/64 */
            const b = (p[0] | p[1] << 8) << 16 >> 16;
            if (bend === b) return A.SKIP;
            bend = b;
            if (PTFM.audio.keysBend) PTFM.audio.keysBend(b / 64);
            return A.OK;
        }
        case A.PUNCH_BEGIN: case A.PUNCH_HOLD: case A.PUNCH_END: return U.punchAct(id, p);
        case A.BYPASS_BEGIN: case A.BYPASS_END:   /* setup's kind, number (what plays: its effects passed by) */
            return A.setupOf(p[0], p[1]) && A.on.bypass ? A.on.bypass(id === A.BYPASS_BEGIN) : A.NOTMET;
        case A.CUT_EFFECTS_OFF: {      /* setup's kind, number: every effect off (an edit) */
            const s = A.setupOf(p[0], p[1]);
            if (!s) return A.NOTMET;
            if (!Object.values(s.fx.on).some(Boolean)) return A.SKIP;
            return fxEdit(() => { for (const k of Object.keys(s.fx.on)) s.fx.on[k] = false; });
        }
        case A.FX_MOVE: {              /* setup's kind, number; the effect (9: SENDS); its place in the chain, the effect
                                        * there taking its place */
            const s = A.setupOf(p[0], p[1]);
            if (!s || s === M.state.dj) return A.NOTMET;
            const fx = s.fx, e = p[2] === 9 ? "SENDS" : M.FX_ORDER[p[2]], a = fx.chain.indexOf(e);
            if (a < 0 || p[3] >= fx.chain.length) return A.NOTMET;
            if (a === p[3]) return A.SKIP;
            const fixed = x => x === "LIMITER" || x === "DUCK" || x === "METRONOME" || (fx.routing === "SENDS" && M.SENDS.includes(x));
            if (fixed(e) || fixed(fx.chain[p[3]])) return A.NOTMET;
            return fxEdit(() => { const c = fx.chain.slice(); c[a] = c[p[3]]; c[p[3]] = e; fx.chain = c; });
        }
        case A.FX_RESET: {             /* setup's kind, number; the effect */
            const s = A.setupOf(p[0], p[1]), name = M.FX_ORDER[p[2]];
            if (!s || !name) return A.NOTMET;
            return fxEdit(() => { s.fx.knobs[name] = M.FX[name].knobs.map(k => k.def); });
        }
        case A.EDIT_BEGIN: case A.EDIT_END:   /* (the edit memory's copy: one at a time) */
            return A.edit[p[0]] ? A.edit[p[0]](id, p) : A.NOTMET;
        default: {
            const h = id >= A.LOOP_SELECT && id <= A.LOOPS_NOTE_OFF || id === A.STAGE_ERASE || id === A.STAGE_PATTERN ? A.on.loops
                    : id === A.FUSION_NEW ? A.on.instr : id >= A.SONG_NEW ? A.on.songs
                    : id >= A.SAMPLE_SET ? A.on.instr : A.on.editor;
            return h ? h(id, p) : A.NOTMET;
        }
        }
    }
    /* the player's: made, then recorded */
    A.act = (id, p = []) => {
        const r = made(id, p);
        if (r === A.OK && U.auto && U.auto.act) U.auto.act(id, p);
        return r;
    };
    /* a playback's: made only */
    A.actMade = (id, p = []) => {
        byPlay = 1;
        try { return made(id, p); } finally { byPlay = 0; }
    };
    /* the FX setups' field codes back (for the checks) */
    A.knobOf = knobOf;
    return A;
})();
