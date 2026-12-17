/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* PT/FM UI playground: SONGS (specs/ui/screens/songs.md): the list of songs and, below, the
 * current song's order of patterns, 8 a line. EDIT on a song moves the cursor into its order. */
(function () {
    "use strict";
    const D = PTFM.draw, F = D.F, M = PTFM.model, U = PTFM.ui, B = U.B, E = U.E, P = PTFM.player, A = PTFM.act;
    const Y0 = U.BODY_Y, LIST = 7;
    let order = false, pos = 0, clip = null, picked = false;

    const song = () => M.state.songs[U.song];
    /* on the list, the position PLAY starts from, boxed in the order (specs/ui/screens/songs.md): the one ALGORITHM
     * picked (picked), else where PLAY would go on: the playing position while the song plays, where it was paused,
     * else its first. Playing, ALGORITHM moves only the box */
    function startPos() {
        const s = song();
        if (!s || !s.order.length) return 0;
        if (picked) return U.clamp(pos, 0, s.order.length - 1);
        const h = P.at(), k = P.kept.lastSong === U.song && P.kept.song[U.song];
        if (P.playing && P.playingSong() === U.song && h) return h.pos;
        return k ? U.clamp(k.pos, 0, s.order.length - 1) : 0;
    }
    function rename(s) {                                 /* SONG_RENAME: the name in 16 B, 0 after it */
        const i = U.song;
        U.textEntry("SONG NAME", s.name, 16, B.EDIT, name => {
            if (name == null) return;
            const a = [i];
            for (let k = 0; k < 16; k++) a.push(k < name.length ? name.charCodeAt(k) & 255 : 0);
            A.act(A.SONG_RENAME, a);
        });
    }
    /* MOVE: the songs take the numbers of the places they land on (in place: one edit); the player's song numbers follow.
     * Nothing else renumbers a song */
    function relist(after) {
        const all = M.state.songs, nums = M.songNums(), before = nums.map(n => all[n]);
        nums.forEach((n, k) => { all[n] = after[k]; });
        P.songsRemap(n => { const k = after.indexOf(before[nums.indexOf(n)]); return k < 0 ? null : nums[k]; });
    }
    const placeOf = n => M.songNums().indexOf(n);        /* a song's place in the list */
    const moved = (from, at) => {                        /* the list with the song at place from put at place at */
        const before = M.songList(), s = before[from], others = before.filter(x => x !== s);
        others.splice(at, 0, s);
        return others;
    };
    /* the properties as FIELD_SETs of the song's record bytes: 12 TEMPO (2 B), 14 TICKS A ROW, 15 ROWS A BEAT, 16 SWING,
     * 17 AT THE END (bit 0: STOP), 18 LOOP FROM (within the order) */
    const PROP = { 12: "tempo", 14: "ticks", 15: "rpb", 16: "swing", 18: "loopFrom" };
    const propOf = (s, f) => f === 17 ? +(s.atEnd === "STOP") : s[PROP[f]];
    const propLo = f => f === 12 ? M.TEMPO_MIN : f === 14 || f === 15 ? 1 : f === 16 ? 50 : 0;
    const propHi = (s, f) => f === 12 ? M.TEMPO_MAX : f === 14 ? 31 : f === 15 ? 16 : f === 16 ? 75 : f === 17 ? 1
                           : Math.max(0, s.order.length - 1);
    function prop(i, f, d) {                             /* turned by d, clamped (the same value: skipped) */
        const s = M.state.songs[i];
        if (s) A.field(A.REC.SONG, i, A.AF.PROPS, f, U.clamp(propOf(s, f) + d, propLo(f), propHi(s, f)));
    }
    let propsO = null, propsSong = -1;            /* the properties overlay open: its song's timing is being edited */
    function props() {
        const i = U.song, s = () => M.state.songs[i] || M.newSong();   /* (looked up each time: REVERT replaces it) */
        propsSong = i;
        propsO = U.props("SONG " + M.hex(i) + " PROPERTIES", [
            { name: "NAME", get: () => s().name, edit: () => rename(s()) },      /* EDIT types it, as everywhere */
            { name: "TEMPO", get: () => M.hex(s().tempo) + " (" + M.bpm(s()) + " BPM)", change: (d, c) => prop(i, 12, d * (c ? 10 : 1)) },
            { name: "TICKS A ROW", get: () => String(s().ticks), change: d => prop(i, 14, d) },
            { name: "ROWS A BEAT", get: () => String(s().rpb), change: d => prop(i, 15, d) },
            { name: "SWING", get: () => s().swing + " %", change: (d, c) => prop(i, 16, d * (c ? 5 : 1)) },
            { name: "AT THE END", get: () => s().atEnd,
              change: () => { if (M.state.songs[i]) A.field(A.REC.SONG, i, A.AF.PROPS, 17, 1 - propOf(s(), 17)); } },
            { name: "LOOP FROM", get: () => "POSITION " + M.hex(s().loopFrom), change: d => prop(i, 18, d) },
        ], B.GLO);
    }
    /* SEL, MOVE: the song floats; SELECT shows it at its new place, SEL puts it down, HOME takes it back. Nothing
     * refers to songs, so no question */
    let mv = null;
    const placed = () => moved(mv.from, mv.at);         /* the list with the song afloat put at mv.at */
    const listed = () => mv ? placed() : M.songList();
    function putDown() {                                 /* SONG_MOVE: the song, the one at its new place */
        const nums = M.songNums(), a = [nums[mv.from], nums[mv.at]];
        mv = null;
        if (a[0] !== a[1]) A.act(A.SONG_MOVE, a);
    }
    /* REVERT (specs/ui/saving.md#revert): the song as saved, its record whole (its order, name, properties, mixer and
     * FX setup; not its patterns: each is the EDITOR's to revert); what plays hears it at once */
    function revertSong() {
        const i = U.song;
        U.askRevert("REVERT SONG " + M.hex(i) + " TO SAVED?", null, () => {
            M.revertThing("song", i);
            if (!song()) U.song = M.songNums().length ? M.songNums()[0] : 0;
            if (order) { if (song()) keepOrder(); else { order = false; sess = null; } }   /* (the order's copy now the saved one) */
            pos = U.clamp(pos, 0, Math.max(0, ((song() || {}).order || []).length - 1));
        });
    }
    /* (no song at all: the same menu, only NEW does something) */
    function listMenu() {
        const s = song(), i = U.song, label = "SONG " + M.hex(i);
        const items = ["NEW", "CLONE", "MOVE", "DELETE", "RENAME"];
        if (P.held()) items.push("UNLOAD SONG");         /* (a song held: the keys back on the keys' song) */
        if (s && M.unsavedThing("song", i)) items.push("REVERT");
        U.menu("songs", label, items, a => {
            if (a === "UNLOAD SONG") { A.act(A.UNLOAD_SONG); return; }
            if (a === "REVERT") { revertSong(); return; }
            const gone = () => U.toast("NO FREE SONG NUMBER");
            /* (song FE is the keys': the user's end at FD) */
            if ((a === "NEW" || (a === "CLONE" && s)) && M.freeSong() < 0) { gone(); return; }
            /* NEW: its first pattern picked first (NEW SONG STARTS WITH), or a new empty one, 8 x 64 at the first free
             * number; the song at the smallest number free */
            if (a === "NEW") U.patternList("NEW SONG STARTS WITH", U.pattern, n => {
                const num = M.freeSong(), free = n === "NEW" ? M.freePattern() : 0xFF;
                if (num < 0) { gone(); return; }
                if (free < 0) { U.toast("NO FREE PATTERN"); return; }
                A.act(A.SONG_NEW, [n === "NEW" ? 0xFF : n, num, free]);   /* (a new pattern: FF, then the number it takes) */
            }, B.SEL, { plus: true });
            if (!s) return;
            if (a === "CLONE") A.act(A.SONG_CLONE, [i, M.freeSong()]);   /* a copy, at the smallest number free */
            if (a === "DELETE") {                            /* (ITS PATTERNS TOO, ticked at first: the song's own) */
                const own = M.songOwn(s), k = own.items.length;
                const rows = [{ name: "ITS PATTERNS TOO", count: k, on: k > 0, note: k ? k + "  " + M.kb(own.bytes) : "NONE" }];
                U.checklist("DELETE SONG " + M.hex(i) + "?", rows, ["DELETE", "KEEP"], (x, rs) => {
                    if (x === "DELETE") A.act(A.SONG_DELETE, [i, rs[0].on ? 1 : 0]);
                }, null, { sub: s.name, foot: own.shared ? own.shared + " SHARED WITH OTHER SONGS STAY" : "", bare: true });
            }
            if (a === "MOVE") { mv = { from: placeOf(i), at: placeOf(i) }; U.toast("SELECT MOVES IT, SEL PUTS IT DOWN"); }
            if (a === "RENAME") rename(s);
        });
    }
    /* the order's edit session (specs/ui/controls.md): HOME puts the order back as it was at EDIT, and
     * drops a pattern cloned meanwhile (looked up each time: REVERT replaces the model's objects) */
    let sess = null;
    function keepOrder(i = U.song) {
        sess = U.session();
        sess.add("order", () => M.state.songs[i] && M.state.songs[i].order, v => { if (M.state.songs[i]) M.state.songs[i].order = v; });
    }
    /* a change of the order at the cursor (SONG_ORDER); AFTER: the cursor onto it. False: not made */
    function orderEdit(op, pat = 0) {
        const n = song().order.length;
        if (A.act(A.SONG_ORDER, [U.song, op, pos, pat & 255])) return false;
        if (op === A.SO.AFTER && n) pos++;
        if (op === A.SO.REMOVE) pos = U.clamp(pos, 0, Math.max(0, song().order.length - 1));
        return true;
    }
    function editPattern() {
        const s = song();
        if (!s.order.length) return;
        const n = s.order[pos];
        U.ownAsk(() => { U.pattern = n; U.goDeep("EDITOR", { row: 0 }); });   /* (the EDITOR's own pattern's warning first) */
    }
    function orderMenu() {
        const s = song();
        /* only what can act (specs/ui/dialogs.md): an empty order has no position to delete, copy or clone */
        const has = s.order.length > 0;
        U.menu("order", "POSITION " + M.hex(pos), [has && "EDIT PATTERN", "NEW PATTERN", "INSERT", has && "DELETE", has && "COPY",
                                                   clip != null && "PASTE", has && "CLONE PATTERN",
                                                   M.unsavedThing("song", U.song) && "REVERT"], a => {
            if (a === "EDIT PATTERN") editPattern();
            if (a === "NEW PATTERN") {                   /* an empty one, the size of the one here, after it */
                const free = M.freePattern(), here = M.pattern(s.order[pos]);
                if (free < 0) { U.toast("NO FREE PATTERN"); return; }
                if (A.act(A.PATTERN_NEW, [free, here ? here.tracks : 8, (here ? here.rows : 64) - 1])) return;   /* (not made, the
                                                             * edit memory full: no toast) */
                orderEdit(A.SO.AFTER, free);
                U.toast("PATTERN " + M.hex(free) + " MADE");
            }
            if (a === "INSERT") orderEdit(A.SO.INSERT);
            if (a === "DELETE") orderEdit(A.SO.REMOVE);
            if (a === "COPY") { clip = s.order[pos]; U.toast("PATTERN " + M.hex(clip) + " COPIED"); }
            if (a === "PASTE" && clip != null) orderEdit(A.SO.AFTER, clip);
            if (a === "CLONE PATTERN") {
                const free = M.freePattern(), n = s.order[pos], p = M.pattern(n);
                if (free < 0 || !p) { U.toast("NO FREE PATTERN"); return; }
                if (A.act(A.PATTERN_CLONE, [n, free])) return;
                orderEdit(A.SO.SET, free);
                U.toast(M.hex(n) + " CLONED TO " + M.hex(free));
            }
            if (a === "REVERT") revertSong();
        });
    }

    /* ---- the actions (act.js; none needs the screen): SONGS' list and order, PLAYBACK's step, speed and volume ---- */
    function songNew(pat, num, f) {                      /* its pattern (FF: a new one, 8 x 64), the numbers it made */
        if (num !== M.freeSong() || (pat === 0xFF ? f !== M.freePattern() : !M.pattern(pat))) return A.NOTMET;
        const r = A.res(U.edit(() => {
            if (pat === 0xFF) M.state.patterns[f] = M.newPattern(f, 8, 64);
            M.state.songs[num] = Object.assign(M.newSong(), { order: [pat === 0xFF ? f : pat] });
        }));
        if (!r) { U.song = num; pos = 0; picked = false; }
        return r;
    }
    function songClone(from, num) {                      /* its name cut to 12, " 2" after it */
        const s = M.state.songs[from];
        if (num !== M.freeSong() || !s) return A.NOTMET;
        const r = A.res(U.edit(() => {
            const c = structuredClone(s);
            c.name = s.name.slice(0, 12).replace(/ +$/, "") + " 2";
            M.state.songs[num] = c;
        }));
        if (!r) { U.song = num; pos = 0; picked = false; }
        return r;
    }
    /* MOVE: the songs take the numbers of the places they land on (from, at: places in the list) */
    function songMove(from, at) {
        if (from < 0 || at < 0) return A.NOTMET;
        if (from === at) return A.SKIP;
        const to = M.songNums()[at], after = moved(from, at);
        const r = A.res(U.edit(() => { relist(after); U.song = to; }));
        if (!r) U.toast("SONG MOVED TO " + M.hex(to));
        return r;
    }
    /* DELETE: its own patterns too or not (shared ones stay); a song playing it pauses */
    function songDelete(i, pats) {
        const s = M.state.songs[i];
        if (!s) return A.NOTMET;
        const own = M.songOwn(s), np = pats ? own.items.length : 0, at = placeOf(i);
        const r = A.res(U.edit(() => {
            M.state.songs[i] = null;                     /* (its number free: the others keep theirs) */
            P.songsRemap(n => n === i ? null : n);
            if (U.song === i) { const ns = M.songNums(); U.song = ns.length ? ns[U.clamp(at, 0, ns.length - 1)] : 0; }
            for (let k = 0; k < np; k++) M.state.patterns[own.items[k].n] = null;
        }));
        if (r) return r;
        picked = false;
        if (np) U.toast("SONG " + M.hex(i) + " DELETED, " + (np === 1 ? "1 PATTERN TOO" : np + " PATTERNS TOO"));
        return A.OK;
    }
    /* SONG_ORDER: SET a position's pattern, INSERT the position doubled, REMOVE it (one stays), AFTER a pattern put in
     * after it; LOOP FROM kept within the order. An empty order (the playground's model has them): the pattern its
     * first, at position 0 */
    function orderDo(i, op, at, pat) {
        const s = M.state.songs[i];
        if (op > A.SO.AFTER || !s) return A.NOTMET;
        const o = s.order.slice(), n = o.length;
        if (!n) {
            if (at || op === A.SO.REMOVE) return A.NOTMET;
            o.push(pat);
        } else {
            if (at >= n || (op === A.SO.REMOVE ? n <= 1 : op !== A.SO.SET && n >= 256)) return A.NOTMET;
            if (op === A.SO.SET) { if (o[at] === pat) return A.SKIP; o[at] = pat; }
            else if (op === A.SO.REMOVE) o.splice(at, 1);
            else o.splice(at + (op === A.SO.AFTER), 0, op === A.SO.INSERT ? o[at] : pat);
        }
        return A.res(U.edit(() => {
            s.order.splice(0, s.order.length, ...o);
            if (s.loopFrom >= o.length) s.loopFrom = o.length - 1;
        }));
    }
    /* PATTERN_NEW, PATTERN_CLONE (made in an order: the order's HOME drops them) */
    const sessPat = f => { if (sess) sess.add("pattern" + f, () => M.state.patterns[f], v => { M.state.patterns[f] = v; }); };
    function patNew(f, tr, rows) {
        if (f !== M.freePattern() || tr < 1 || tr > 16 || rows < 1 || rows > 128) return A.NOTMET;
        sessPat(f);
        return A.res(U.edit(() => { M.state.patterns[f] = M.newPattern(f, tr, rows); }));
    }
    function patClone(src, f) {
        const p = M.pattern(src);
        if (f !== M.freePattern() || !p) return A.NOTMET;
        sessPat(f);
        return A.res(U.edit(() => { const c = structuredClone(p); c.n = f; M.state.patterns[f] = c; }));
    }
    /* the order's edit mode: EDIT_BEGIN {3, song} its copy kept; EDIT_END {3, kept}: dropped, the order as it was and
     * the patterns made in it gone */
    A.edit[A.AE.SONG_ORDER] = (id, p) => {
        if (id === A.EDIT_BEGIN) {
            if (!M.state.songs[p[1]]) return A.NOTMET;
            keepOrder(p[1]);
            return A.OK;
        }
        if (!p[1] && sess) sess.drop();
        sess = null;
        return A.OK;
    };
    /* a song's properties: FIELD_SET of kind SONG, item AF_PROPS, field the record's byte (number FE: the keys' song,
     * FX's TEMPO and SWING, heard at once) */
    A.songField = (num, f, v) => {
        const keys = num === A.KEYS_SONG, s = keys ? M.state.keys : M.state.songs[num];
        if (!s || !(f in PROP || f === 17) || v < propLo(f) || v > propHi(s, f)) return A.NOTMET;
        if (v === propOf(s, f)) return A.SKIP;
        const r = A.res(U.edit(() => { if (f === 17) s.atEnd = v ? "STOP" : "LOOP"; else s[PROP[f]] = v; }));
        if (!r && keys) PTFM.audio.fxNow();
        return r;
    };
    A.on.songs = (id, p) => {
        const held = P.what === "song" || P.what === "loop";   /* (a song or the EDITOR's pattern: PLAYBACK's) */
        switch (id) {
        case A.SONG_NEW: return songNew(p[0], p[1], p[2]);
        case A.SONG_CLONE: return songClone(p[0], p[1]);  /* song, the number it made */
        case A.SONG_MOVE: return songMove(placeOf(p[0]), placeOf(p[1]));   /* song, the one at its new place */
        case A.SONG_DELETE: return songDelete(p[0], p[1]);   /* song, its patterns too */
        case A.SONG_RENAME: {                            /* song, its name (16 B, 0 after it; empty: NO NAME) */
            const s = M.state.songs[p[0]];
            if (!s) return A.NOTMET;
            let nm = "";
            for (let k = 1; k < 17 && p[k]; k++) nm += String.fromCharCode(p[k]);
            return A.res(U.edit(() => { s.name = nm || "NO NAME"; }));
        }
        case A.SONG_ORDER: return orderDo(p[0], p[1], p[2], p[3]);   /* song, SO_*, the position, a pattern */
        case A.PATTERN_NEW: return patNew(p[0], p[1], p[2] + 1);   /* the number it made, tracks, rows - 1 */
        case A.PATTERN_CLONE: return patClone(p[0], p[1]);   /* pattern, the number it made */
        case A.SONGS_PLAY_MODE:                          /* ONE PLAY, REPEAT SONG, PLAY NEXT: at once on a song playing */
            if (p[0] > 2) return A.NOTMET;
            if (p[0] === P.playMode) return A.SKIP;
            P.playMode = p[0];
            U.toast(["ONE PLAY", "REPEAT SONG", "PLAY NEXT"][p[0]]);
            if (P.what === "song") P.holdMode();
            return A.OK;
        case A.UNLOAD_SONG: if (!P.held()) return A.NOTMET; P.unload(); return A.OK;
        case A.SONG_STEP: if (!held) return A.NOTMET; P.step((p[0] << 24 >> 24) > 0 ? 1 : -1); return A.OK;   /* +1 / -1 */
        case A.SONG_SPEED: {                             /* a share of its TEMPO, x 65536 (3 B) */
            const q = p[0] | p[1] << 8 | p[2] << 16;
            if (!held || !q) return A.NOTMET;
            P.setSpeed(q / 65536);
            return A.OK;
        }
        case A.SONG_VOLUME: {                            /* dB, +6..-24, under: OFF */
            const db = p[0] << 24 >> 24;
            if (!held || db > 6) return A.NOTMET;
            P.setVolume(Math.max(-25, db));
            return A.OK;
        }
        default: return A.NOTMET;
        }
    };

    const scr = {
        name: "SONGS", group: "MAKE",
        does: [B.EDIT, B.SEL, B.ENV, B.GLO, B.LFO, B.SEQ],
        combines: [],
        editing: (what, key) => what === "time" && key === propsSong && U.overlays.includes(propsO),
        page() {                                             /* the song at the cursor of how many: `3/18` */
            const n = M.songNums().length;
            return n ? M.pageOf(mv ? mv.at : placeOf(U.song), n) : null;
        },
        sub: () => [null, "REPEAT", "NEXT"][P.playMode],    /* the play mode, but ONE PLAY */
        lit(b) { if (b === B.EDIT && order) return 1; if (b === B.SEL && mv) return 1; if (b === B.SEQ) return P.playMode ? 1 : .25; },
        /* PLAY NEXT took the next song on: the cursor follows it, on the list (not in an order being edited, nor with
         * a song afloat) */
        chained(n) { if (!order && !mv) { U.song = n; pos = 0; picked = false; } },
        boxAt: () => startPos(),                             /* (where PLAY starts: for the checks) */
        /* PLAY on the list: the position ALGORITHM picked, from its first row (then the box follows what plays);
         * null: as ever (the same song goes on from its place) */
        playFrom() {
            if (order || !picked) return null;
            const p = startPos();                            /* (the pick, within the order) */
            picked = false;
            return p;
        },
        selLines: () => order ? ["K1: 8 PATTERNS AT A TIME"] : [],     /* SEL held's layer */
        knob(e, s, coarse) {
            const sg = song();
            if (!order) {
                const nums = M.songNums(), n = nums.length;
                if (e === E.SELECT && mv) mv.at = U.clamp(mv.at + Math.sign(s), 0, n - 1);   /* a song afloat */
                else if (e === E.SELECT && n) {
                    const was = U.song;
                    U.song = nums[U.clamp(Math.max(placeOf(U.song), 0) + s, 0, n - 1)];
                    if (U.song !== was) { pos = 0; picked = false; }   /* (another song: its own place, else its first) */
                } else if (e === E.ALGORITHM && sg && sg.order.length) {  /* the position PLAY starts from; playing, only the box */
                    pos = U.clamp(startPos() + s, 0, sg.order.length - 1);
                    picked = true;
                    U.showKnob("PLAY FROM", "POS " + M.hex(pos));
                }
                return;
            }
            if (e === E.SELECT) pos = U.clamp(pos + s * 8, 0, Math.max(0, sg.order.length - 1));
            else if (e === E.ALGORITHM) pos = U.clamp(pos + s, 0, Math.max(0, sg.order.length - 1));
            else if (e === E.K1 && sg.order.length) {
                const ns = M.patternNums().filter(n => n < 0xF0);   /* (the user's alone, 00-EF: the built-in
                                                             * patterns and the EDITOR's own are no song's) */
                if (!ns.length) return;
                let i = Math.max(0, ns.indexOf(sg.order[pos]));     /* (one not among them: from the first, as the
                                                                     * firmware's) */
                i = U.clamp(i + s * (coarse ? 8 : 1), 0, ns.length - 1);
                orderEdit(A.SO.SET, ns[i]);
                U.showKnob("K1 PATTERN", M.hex(ns[i]));
            }
        },
        tap(b) {
            const sg = song();
            if (mv) { if (b === B.SEL) putDown(); return true; }            /* a song afloat: only SEL (and HOME) */
            if (b === B.EDIT) {                              /* the order's edit mode: EDIT_BEGIN {3, song}, EDIT_END {3, kept} */
                if (order) { order = false; A.act(A.EDIT_END, [A.AE.SONG_ORDER, 1]); return true; }   /* keeping the changes */
                if (!sg || A.act(A.EDIT_BEGIN, [A.AE.SONG_ORDER, U.song])) return true;
                order = true; pos = startPos();                                    /* (on the box) */
                return true;
            }
            if (b === B.GLO) { props(); return true; }
            if (b === B.SEQ) {                                                   /* the play mode, round; at once on the songs playing */
                A.act(A.SONGS_PLAY_MODE, [(P.playMode + 1) % 3]);
                return true;
            }
            if (b === B.SEL) { order ? orderMenu() : listMenu(); return true; }
            if (b === B.ENV) {
                U.patternList("PATTERNS", order ? sg.order[pos] : sg.order[0], n => {
                    if (order) orderEdit(A.SO.SET, n);
                    else U.ownAsk(() => { U.pattern = n; U.toast("PATTERN " + M.hex(n) + " FOR THE EDITOR"); });  /* (its warning first) */
                });
                return true;
            }
            if (b === B.LFO && order && sg.order.length) { orderEdit(A.SO.REMOVE); return true; }
            return false;
        },
        back() {
            if (mv) { mv = null; U.toast("NOT MOVED"); return true; }
            if (order) { order = false; A.act(A.EDIT_END, [A.AE.SONG_ORDER, 0]); return true; }     /* HOME: dropping them */
            return false;
        },
        footer() {
            const s = song();
            return s ? [M.bpm(s) + " BPM " + U.fmtTime(U.songSeconds(s)), D.LGREY] : null;
        },
        draw() {
            /* a song afloat (MOVE) is drawn at the place it would go, boxed yellow. The list scrolls a song at
             * a time, the cursor kept in the middle, as the song list's (specs/ui/screens/songs.md) */
            const nums = M.songNums(), songs = listed(), cur = mv ? mv.at : placeOf(U.song), top = Math.max(0, Math.min(cur - (LIST >> 1), songs.length - LIST));
            const playingSong = M.state.songs[P.playingSong()];
            for (const [x, w] of [[8, "NR"], [26, "NAME"], [132, "BPM"], [156, "LEN"], [186, "TIME"]])
                D.text(x, Y0 + 2, F.T, w, D.CYAN);           /* (the column names, each over its column; LEN: the positions) */
            for (let i = top; i < Math.min(songs.length, top + LIST); i++) {
                const s = songs[i], y = Y0 + 16 + (i - top) * 13, on = i === cur, isPlaying = s === playingSong;
                if (on && !order) D.box(0, y - 1, 240, 13, mv ? D.YELLOW : D.WHITE);
                if (isPlaying && P.playing) D.play(1, y + 1, D.GREEN);
                const col = on ? D.WHITE : D.LGREY;
                D.text(8, y, F.T, M.hex(nums[i]), on ? D.WHITE : D.DGREY);
                D.text(26, y, F.T, s.name, isPlaying && P.playing ? D.GREEN : col);   /* (green while it plays) */
                D.text(132, y, F.T, String(M.bpm(s)).padStart(3), col);
                D.text(156, y, F.T, String(s.order.length).padStart(3), col);
                D.text(186, y, F.T, U.fmtTime(U.songSeconds(s)), col);
            }
            const s = song(), y0 = Y0 + 16 + LIST * 13 + 4;
            D.hline(0, y0 - 3, 240, D.DGREY);
            if (!s) {
                if (!nums.length) D.text(0, y0, F.T, "NO SONGS: SEL MAKES ONE OR UPLOAD A DISK", D.DGREY);
                return;
            }
            D.runs(0, y0, F.T, [["ORDER ", D.CYAN], [s.name, D.WHITE], [order ? "  (EDIT)" : "", D.LBLUE]]);
            if (!order) {                                    /* (its key's hint: the play mode) */
                const m = [" ONE PLAY", " REPEAT SONG", " PLAY NEXT"][P.playMode];
                D.runs(240 - D.tw(F.T, "SEQ" + m), y0, F.T, [["SEQ", D.YELLOW], [m, P.playMode ? D.GREEN : D.LGREY]]);
            }
            const h = P.at(), playPos = P.playing && P.playingSong() === U.song && h ? h.pos : -1;
            if (!order && !mv) pos = startPos();                 /* on the list: where PLAY starts, boxed (EDIT opens there) */
            const lines = 5, first = Math.max(0, Math.floor(pos / 8) - 3);
            for (let l = first; l < first + lines; l++) {
                const y = y0 + 14 + (l - first) * 13;
                if (l * 8 >= s.order.length && l > 0) break;
                D.text(0, y, F.T, M.hex(l * 8), D.DGREY);
                for (let k = 0; k < 8; k++) {
                    const i = l * 8 + k;
                    if (i >= s.order.length) break;
                    const x = 22 + k * 27, n = s.order[i], p = M.pattern(n);
                    if (i === playPos) D.rect(x - 3, y - 1, 24, 13, D.DEEP + D.BLUE);
                    if (i === pos && !mv) D.box(x - 3, y - 1, 24, 13, D.WHITE);
                    D.text(x, y, F.T, M.hex(n), !p ? D.RED : order && i === pos ? D.WHITE : i === playPos ? D.LGREEN : D.LGREY);
                }
            }
            if (!s.order.length) D.text(22, y0 + 14, F.T, "EMPTY: ENV ADDS A PATTERN", D.DGREY);
        },
    };
    U.register(scr);
})();
