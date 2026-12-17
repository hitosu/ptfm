// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* AUTOMATIONS' ACTIONS of SONGS and PLAYBACK (specs/proposals/202612071836-action-automations.md, section 8):
 * fw/tests/ui3_test.c's test_auto_actions, its SONGS and PLAYBACK block, on the playground: made directly, a song made
 * with a new pattern, renamed, its properties, its order changed, a pattern made and one cloned, the order's edit mode
 * dropped, the song cloned and moved, the play mode, the speed and the volume of a song playing, both songs deleted;
 * then by hand: SONGS' play mode and order (its edit mode dropped by HOME), PLAYBACK's speed, volume and step, recorded
 * and played back. On the harness's virtual clock:
 *   node tests/playground/harness.js tests/playground/auto_songs.js */
"use strict";
module.exports = async t => {
    const { U, M, P, ok, PTFM } = t;
    const A = PTFM.act, B = U.B, W = U.WHITE, BL = U.BLACK, BN = U.BNAME, op6 = BL[5];
    const run = ms => t.sleep(ms);
    const press = async b => { t.down(BN[b]); await run(30); };
    const release = async b => { t.up(BN[b]); await run(30); };
    const tap = async b => { await press(b); await release(b); await run(200); };
    const key = async (n, down) => { if (down) t.keyDown(n); else t.keyUp(n); await run(30); };
    const homeKey = async n => { await press(B.HOME); await key(n, 1); await key(n, 0); await release(B.HOME); await run(200); };
    const pick = async s => { await homeKey(op6); await key(W[s], 1); await key(W[s], 0); };
    const rec = async s => { await pick(s); await tap(B.REC); if (U.top() && U.top().kind === "question") await tap(B.OCTP); };
    const toastIs = s => (U.toastNow() || "").startsWith(s);
    const waitToast = async (s, ms) => { for (let i = 0; i < ms; i += 20) { if (toastIs(s)) return true; await run(20); } return false; };
    /* a slot's actions as version 2 codes them (as auto_actions.js reads them): their numbers */
    function ids(s) {
        const TB = [5, 8, 12, 16, 24], out = [];
        for (let part = 0; part < 16; part++) {
            const p = M.state.autos[s * 16 + part];
            if (!p) break;
            if (p.ver !== 2) return null;
            const h = part ? 0 : 1, cnt = p[h] | p[h + 1] << 8;
            let b = 8 * (h + 2);
            const bits = n => { let v = 0; for (let i = 0; i < n; i++, b++) v |= ((p[b >> 3] | 0) >> (b & 7) & 1) << i; return v; };
            for (let i = 0; i < cnt; i++) {
                let k = 0;
                while (k < 4 && bits(1)) k++;
                bits(TB[k]);
                let id = bits(8), l;
                if (id === 255) id += bits(8);
                l = bits(4);
                if (l === 15) l = bits(16);
                b += 8 * l;
                out.push(id);
            }
            if (b > 8 * p.length) return null;
        }
        return out;
    }
    const count = (a, id) => (a || []).filter(x => x === id).length;
    const names = a => (a || []).map(x => A.NAMES[x - 1] || x).join(" ");
    const song = n => M.state.songs[n];
    const demo = song(0xA0) ? 0xA0 : M.songNums()[0];

    P.pause(); await run(100);
    U.auto.recordActions(1);
    /* ---- made directly ---- */
    {
        const sn = M.freeSong(), pf = M.freePattern(), q = [];
        const nm16 = s => [...s].map(c => c.charCodeAt(0)).concat(new Array(16 - s.length).fill(0));
        q.push(A.act(A.SONG_NEW, [0xFF, sn, pf]), A.act(A.SONG_NEW, [0xFF, sn, pf]));
        q.push(A.act(A.SONG_RENAME, [sn, ...nm16("ACT SONG")]));
        const nm = song(sn) && song(sn).name === "ACT SONG" && song(sn).order.length === 1 && song(sn).order[0] === pf
                   && M.pattern(pf) && M.pattern(pf).tracks === 8 && M.pattern(pf).rows === 64;
        q.push(A.field(A.REC.SONG, sn, A.AF.PROPS, 15, 3), A.field(A.REC.SONG, sn, A.AF.PROPS, 15, 3));
        q.push(A.field(A.REC.SONG, sn, A.AF.PROPS, 15, 17), A.songField(sn, 12, 140));
        const pr = song(sn).rpb === 3 && song(sn).tempo === 140;
        const p4 = M.freePattern();
        q.push(A.act(A.PATTERN_NEW, [p4, 4, 31]));
        const pc = M.freePattern();
        q.push(A.act(A.PATTERN_CLONE, [p4, pc]));
        const pt = M.pattern(p4).tracks === 4 && M.pattern(p4).rows === 32 && M.pattern(pc) && M.pattern(pc).rows === 32;
        const SO = A.SO;
        q.push(A.act(A.SONG_ORDER, [sn, SO.INSERT, 0, 0]), A.act(A.SONG_ORDER, [sn, SO.SET, 1, p4]), A.act(A.SONG_ORDER, [sn, SO.SET, 1, p4]));
        q.push(A.act(A.SONG_ORDER, [sn, SO.AFTER, 0, pc]), A.act(A.SONG_ORDER, [sn, SO.REMOVE, 2, 0]), A.act(A.SONG_ORDER, [sn, SO.SET, 5, 0]));
        const od = song(sn).order.join() === [pf, pc].join();
        /* the order's edit mode: a pattern made and the order changed in it, dropped */
        const pd = M.freePattern();
        q.push(A.act(A.EDIT_BEGIN, [A.AE.SONG_ORDER, sn]), A.act(A.PATTERN_NEW, [pd, 8, 63]), A.act(A.SONG_ORDER, [sn, SO.AFTER, 1, pd]));
        const inMode = song(sn).order.length === 3;
        q.push(A.act(A.EDIT_END, [A.AE.SONG_ORDER, 0]));
        const dr = song(sn).order.join() === [pf, pc].join() && !M.pattern(pd);
        const s2 = M.freeSong();
        q.push(A.act(A.SONG_CLONE, [sn, s2]));
        const c2 = song(s2) && song(s2).name === "ACT SONG 2";
        q.push(A.act(A.SONG_MOVE, [s2, sn]));
        const m2 = song(sn) && song(sn).name === "ACT SONG 2" && U.song === sn;
        const pm0 = P.playMode;
        q.push(A.act(A.SONGS_PLAY_MODE, [1]), A.act(A.SONGS_PLAY_MODE, [1]), A.act(A.SONGS_PLAY_MODE, [0]));
        const pmToast = toastIs("ONE PLAY") && P.playMode === 0;
        P.playSong(demo); await run(300);
        q.push(A.act(A.SONG_SPEED, [0, 0x80, 1]), A.act(A.SONG_VOLUME, [-6 & 255]), A.act(A.SONG_VOLUME, [9]));
        await run(100);
        const spv = [P.speed(), P.volume()], sv = spv[0] === 1.5 && spv[1] === -6;
        A.act(A.SONG_SPEED, [0, 0, 1]); A.act(A.SONG_VOLUME, [0]);
        P.stopToStart(); await run(200);
        q.push(A.act(A.SONG_DELETE, [sn, 1]), A.act(A.SONG_DELETE, [s2, 1]), A.act(A.SONG_DELETE, [s2, 1]));
        const gone = !song(sn) && !song(s2) && !M.pattern(pf) && !M.pattern(pc) && M.pattern(p4);   /* (p4 in no order) */
        const WANT = [A.OK, A.NOTMET, A.OK, A.OK, A.SKIP, A.NOTMET, A.OK, A.OK, A.OK, A.OK,
                      A.OK, A.SKIP, A.OK, A.OK, A.NOTMET, A.OK, A.OK, A.OK, A.OK, A.OK, A.OK,
                      A.OK, A.SKIP, A.OK, A.OK, A.OK, A.NOTMET, A.OK, A.OK, A.NOTMET];
        ok(q.join("") === WANT.join(""), "ACTIONS: SONGS', PLAYBACK's results " + q.join("") + " (" + WANT.join("") + " wanted)");
        ok(nm && pr && pt && od, "ACTIONS: SONG_NEW with a new pattern 8 x 64, RENAME, the properties (ROWS A BEAT 3, TEMPO 140), "
           + "PATTERN_NEW 4 x 32 and its CLONE, the order changed one change at a time (" + [nm, pr, pt, od] + ")");
        ok(inMode && dr, "ACTIONS: the order's edit mode: a pattern made and the order changed in it, dropped: both gone");
        ok(c2 && m2, "ACTIONS: SONG_CLONE (ACT SONG 2), SONG_MOVE to the first one's place (the cursor on it)");
        ok(pm0 === 0 && pmToast, "ACTIONS: SONGS_PLAY_MODE: set, again skipped, back to ONE PLAY (its toast)");
        ok(sv, "ACTIONS: SONG_SPEED x 1.5 and SONG_VOLUME -6 dB on the song playing; +9 dB refused (" + spv + ")");
        ok(gone, "ACTIONS: both songs deleted with their patterns (the shared ones on the second), again not met");
        if (M.pattern(p4)) U.edit(() => { M.state.patterns[p4] = null; });
        /* (nothing held: the step, the speed, the volume not met; nothing to unload after UNLOAD SONG) */
        P.playSong(demo); await run(200); P.pause(); await run(100);
        const u1 = A.act(A.UNLOAD_SONG), u2 = A.act(A.UNLOAD_SONG);
        const n1 = A.act(A.SONG_STEP, [1]), n2 = A.act(A.SONG_SPEED, [0, 0, 1]), n3 = A.act(A.SONG_VOLUME, [0]);
        ok(u1 === A.OK && u2 === A.NOTMET && !P.held() && n1 === A.NOTMET && n2 === A.NOTMET && n3 === A.NOTMET,
           "ACTIONS: UNLOAD_SONG, then nothing held: UNLOAD_SONG, SONG_STEP, SONG_SPEED, SONG_VOLUME not met (" + [u1, u2, n1, n2, n3] + ")");
        /* a property out of its range or field not met; LOOP FROM within the order */
        const f1 = A.songField(demo, 13, 1), f2 = A.songField(demo, 18, song(demo).order.length), f3 = A.songField(0xEE, 14, 3);
        ok(f1 === A.NOTMET && f2 === A.NOTMET && (song(0xEE) || f3 === A.NOTMET), "ACTIONS: a song's property: byte 13, LOOP FROM past the order, no song: not met");
    }

    /* ---- by hand on SONGS: SEQ (the play mode), EDIT, K1 on a position, HOME (dropped); played back the same ---- */
    await homeKey(1);                                   /* (SONGS) */
    U.song = demo;
    await run(100);
    ok(U.screen.name === "SONGS", "ACTIONS: (SONGS)");
    const o0 = song(demo).order.join(), pm = P.playMode;
    await rec(10);
    ok(U.auto.state() === 1 && U.screen.name === "SONGS", "ACTIONS: (recording slot 0A on SONGS)");
    await tap(B.SEQ);
    await tap(B.EDIT);
    await t.turn("K1", 1);
    const o1 = song(demo).order.join();
    await tap(B.HOME);
    const o2 = song(demo).order.join();
    await homeKey(op6);
    let a = ids(10);
    ok(names(a) === "SONGS_PLAY_MODE EDIT_BEGIN SONG_ORDER EDIT_END", "ACTIONS: SONGS by hand: " + names(a));
    ok(o1 !== o0 && o2 === o0 && P.playMode === (pm + 1) % 3, "ACTIONS: ... K1 changed the order, HOME dropped it; the play mode turned");
    P.playMode = pm;
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0A PLAYED", 5000), "ACTIONS: SONGS' played back: AUTOMATION 0A PLAYED");
    ok(song(demo).order.join() === o0 && P.playMode === (pm + 1) % 3, "ACTIONS: ... the play mode turned, the order as before (its edit mode dropped)");
    P.playMode = pm;

    /* ---- by hand on PLAYBACK: K4, K3, SELECT on a song playing; played back on it ---- */
    P.playSong(demo); await run(300);
    await homeKey(8);                                   /* (PLAYBACK) */
    ok(U.screen.name === "PLAYBACK", "ACTIONS: (PLAYBACK)");
    await rec(11);
    ok(U.auto.state() === 1 && U.screen.name === "PLAYBACK", "ACTIONS: (recording slot 0B on PLAYBACK)");
    await t.turn("K4", -2);
    await t.turn("K3", -3);
    const sp = P.speed(), vol = P.volume();
    await t.turn("SELECT", 1);
    const stepped = !P.playing && P.stepped;
    await homeKey(op6);
    a = ids(11);
    ok(count(a, A.SONG_SPEED) === 2 && count(a, A.SONG_VOLUME) === 3 && count(a, A.SONG_STEP) === 1 && a.length === 6,
       "ACTIONS: PLAYBACK by hand: " + names(a));
    ok(sp < 1 && vol === -3 && stepped, "ACTIONS: ... the speed down (" + sp.toFixed(4) + "), -3 dB, a step (paused, stepped)");
    P.setSpeed(1); P.setVolume(0);
    P.playSong(demo); await run(300);
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0B PLAYED", 5000), "ACTIONS: PLAYBACK's played back: AUTOMATION 0B PLAYED");
    ok(Math.abs(P.speed() - sp) < 1e-9 && P.volume() === -3 && !P.playing, "ACTIONS: ... the same speed and volume, the song stepped ("
       + P.speed().toFixed(4) + ", " + P.volume() + ")");
    P.setSpeed(1); P.setVolume(0);
    P.pause(); await run(100);
    U.auto.recordActions(0);
};
