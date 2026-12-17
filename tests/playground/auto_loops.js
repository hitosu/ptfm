// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* AUTOMATIONS' ACTIONS on LOOPS (specs/proposals/202612071836-action-automations.md): fw/tests/ui3_test.c's
 * test_auto_actions, its LOOPS part, on the playground: SELECT, SHIFT, CONTROL's mute and the stage's modes recorded on
 * LOOPS, put back, played back; LOOPS' PLAY with a stage key and PLAY again recorded, the stage emptied, played back; the
 * loops' edits made directly as actions (CUT / UNCUT, MOVE, ALL OFF / ON, TEMPO, a set stored and deleted). On the
 * harness's virtual clock:
 *   node tests/playground/harness.js tests/playground/auto_loops.js */
"use strict";
module.exports = async t => {
    const { U, M, P, ok, PTFM } = t;
    const A = PTFM.act, B = U.B, W = U.WHITE, BL = U.BLACK, BN = U.BNAME, op6 = BL[5], LOOPS = BL[9];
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
    /* a slot's actions as version 2 codes them (a reader of the test's own): their numbers; null: a part not version 2,
     * or not read whole */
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
    const names = a => (a || []).map(x => A.NAMES[x - 1] || x).join(" ");
    const same = (a, want) => !!a && a.length === want.length && a.every((x, i) => x === want[i]);
    /* LOOPS: its state, its stage */
    const LS = () => M.state.loops, sc = () => U.screens.LOOPS.state(), stg = () => U.screens.LOOPS.stage();
    const isNote = c => !!c && c.note != null && c.note !== M.OFF;
    const staged = () => !!stg().cells && stg().cells.some(isNote);
    const here = () => P.playing && P.what === "loops";
    const sel = () => sc().sel, shift = i => LS().list[i].shift || 0, muted = i => !!LS().list[i].muted, off = () => !!stg().off;
    const cs = (base, list) => { const a = new Array(base * 4).fill(null); for (const [r, l, n] of list) a[r * 4 + l] = M.newCell(n, null, 100); return a; };
    const mkLoop = cells => ({ inst: 0xF000, col: 0, mono: false, lanes: 1, base: 16, repeats: 1, muted: false, soloed: false, cells });
    const plain = () => ({ lvl: 127, pan: 128, dck: 0, cho: 0, dly: 0, rev: 0 });
    const emptyStage = () => { const s = stg(); s.cells = null; s.erasers = []; s.over = false; M.version++; };

    P.pause(); await run(100);
    U.auto.recordActions(1);
    await homeKey(LOOPS);
    U.edit(() => { const j = LS(); j.list = [mkLoop(cs(16, [[0, 0, 60]])), mkLoop(cs(16, [[8, 0, 64]]))]; j.rows = 16; j.tempo = 120;
                   for (let k = 0; k < 16; k++) j.mixer[k] = plain(); });
    P.mutesChanged();
    emptyStage();
    const d0 = -sel(); if (d0) await t.turn("SELECT", d0);
    ok(U.screen.name === "LOOPS" && LS().list.length === 2 && sel() === 0, "ACTIONS: (LOOPS with two loops, loop 0 selected)");
    /* recorded on LOOPS in slot 0D: SELECT to loop 1, SEL held + ALGORITHM (its SHIFT), CONTROL's white key 0 (a mute), LFO
     * (OVERWRITE), ARP (the stage off) */
    await rec(13);
    ok(U.auto.state() === 1 && U.screen.name === "LOOPS", "ACTIONS: (recording slot 0D on LOOPS)");
    await t.turn("SELECT", 1);
    await press(B.SEL); await t.turn("ALGORITHM", 1); await release(B.SEL); await run(100);
    await tap(B.SEQ); await key(W[0], 1); await run(50); await key(W[0], 0); await run(100); await tap(B.SEQ);
    await tap(B.LFO); await tap(B.ARP);
    const s1 = sel(), sh1 = shift(1), mu1 = muted(0), off1 = off();
    await homeKey(op6);
    let a = ids(13);
    ok(s1 === 1 && sh1 === 1 && mu1 && off1 &&
       same(a, [A.LOOP_SELECT, A.FIELD_SET, A.STAGE_REST, A.MUTE, A.STAGE_REST, A.STAGE_MODE, A.STAGE_POWER]),
       "ACTIONS: LOOPS by hand (sel " + s1 + ", shift " + sh1 + ", muted " + mu1 + ", stage off " + off1 + "): " + names(a));
    /* put back by hand (not recording now), played back: the same again */
    await homeKey(LOOPS);
    await tap(B.ARP); await tap(B.LFO);                 /* (the stage on, OVERDUB) */
    U.edit(() => { LS().list[1].shift = 0; LS().list[0].muted = false; });
    P.mutesChanged();
    await t.turn("SELECT", -sel());
    ok(sel() === 0 && shift(1) === 0 && !muted(0) && !off() && !stg().over, "ACTIONS: (LOOPS put back by hand)");
    await homeKey(op6);
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0D PLAYED", 6000), "ACTIONS: the LOOPS automation played back: AUTOMATION 0D PLAYED");
    ok(U.screen.name === "LOOPS" && sel() === 1 && shift(1) === 1 && muted(0) && off(),
       "ACTIONS: ... on LOOPS (" + U.screen.name + "): loop 1 selected (" + sel() + "), its SHIFT 1 (" + shift(1) + "), loop 0 muted (" +
       muted(0) + "), the stage off (" + off() + ")");
    await tap(B.ARP);
    /* LOOPS' PLAY, a stage key played, PLAY again (back to the start), in slot 0C: the stage emptied, played back: the stage
     * holds the note again */
    U.edit(() => { LS().list[0].muted = false; });
    P.mutesChanged();
    await t.turn("SELECT", 2 - sel());                  /* (+ NEW LOOP) */
    await rec(12);
    await tap(B.PLAY); await run(300);
    const pl = here();
    await key(W[0], 1); await run(300); await key(W[0], 0); await run(300);
    const has = staged();
    await tap(B.PLAY); await run(100);
    await homeKey(op6);
    a = ids(12);
    ok(pl && has && same(a, [A.PLAY, A.STAGE_NOTE_ON, A.STAGE_NOTE_OFF, A.STOP_TO_START]),
       "ACTIONS: LOOPS' PLAY (" + pl + "), a stage key (the stage " + has + "), PLAY again: " + names(a));
    await homeKey(LOOPS);
    const cl = A.act(A.STAGE_CLEAR), emptied = !staged();
    await homeKey(op6);
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0C PLAYED", 8000), "ACTIONS: the LOOPS take played back: AUTOMATION 0C PLAYED");
    await run(200);                                     /* (the stop taken by the player) */
    ok(cl === A.OK && emptied && staged() && !here(),
       "ACTIONS: ... the stage emptied (" + emptied + "), then holding the note again (" + staged() + "), the loops stopped (" + !here() + ")");
    A.act(A.STAGE_CLEAR);
    /* the loop edits as actions: CUT / UNCUT, MOVE, ALL OFF / ON, a property, a set stored and deleted */
    const a1 = A.act(A.LOOP_CUT, [0, 4]), a2 = A.act(A.LOOP_UNCUT, [0]), a3 = A.act(A.LOOP_UNCUT, [0]);
    const a4 = A.act(A.LOOP_MOVE, [0, 1]), a5 = A.act(A.LOOPS_ALL_OFF), a6 = A.act(A.LOOPS_ALL_OFF), a7 = A.act(A.LOOPS_ALL_ON);
    const a8 = A.field(A.REC.LOOPS, 0, A.AF.PROPS, A.LPF.TEMPO, LS().tempo), a9 = A.field(A.REC.LOOPS, 0, A.AF.PROPS, A.LPF.TEMPO, 0x90);
    const t9 = LS().tempo;
    const b1 = A.act(A.SET_STORE, [0x77, 1]), b2 = A.act(A.SET_STORE, [0x77, 1]), b3 = A.act(A.SET_DELETE, [0x77]), b4 = A.act(A.SET_DELETE, [0x77]);
    ok(a1 === A.OK && a2 === A.OK && a3 === A.SKIP && a4 === A.OK && a5 === A.OK && a6 === A.SKIP && a7 === A.OK &&
       a8 === A.SKIP && a9 === A.OK && t9 === 0x90 && b1 === A.OK && b2 === A.NOTMET && b3 === A.OK && b4 === A.NOTMET,
       "ACTIONS: LOOPS' edits: CUT " + a1 + ", UNCUT " + a2 + " then " + a3 + ", MOVE " + a4 + ", ALL OFF " + a5 + " then " + a6 +
       ", ALL ON " + a7 + "; TEMPO as it is " + a8 + ", 90 " + a9 + " (" + M.hex(t9) + "); SET_STORE new " + b1 + ", again " + b2 +
       "; SET_DELETE " + b3 + " then " + b4);
    /* a set's name as SET_RENAME packs it (6 bits a character), read back */
    A.act(A.SET_STORE, [0x76, 1]);
    const nm = [], src = "AB 9";
    for (let i = 0; i < 16; i++) { const c = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789".indexOf(src[i] || " "); for (let b = 0; b < 6; b++) if (c >> b & 1) nm[(6 * i + b) >> 3] = (nm[(6 * i + b) >> 3] | 0) | 1 << ((6 * i + b) & 7); }
    const r1 = A.act(A.SET_RENAME, [0x76, ...Array.from({ length: 12 }, (_, k) => nm[k] | 0)]);
    ok(r1 === A.OK && M.state.lsets[0x76] && M.state.lsets[0x76].name === "AB 9", "ACTIONS: SET_RENAME (" + r1 + "): the set named " +
       (M.state.lsets[0x76] && M.state.lsets[0x76].name));
    A.act(A.SET_DELETE, [0x76]);
    U.auto.recordActions(0);
};
