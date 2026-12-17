// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* AUTOMATIONS' ACTIONS (specs/proposals/202612071836-action-automations.md): fw/tests/ui3_test.c's test_auto_actions on
 * the playground, its first steps: a MUTE, a note and an FX knob recorded on STATUS and FX, put back, played on VISUAL;
 * the transport (PLAY, PAUSE, the CUT, PLAY held); a recording ending with the CUT or a punch-in held (their ends written
 * for them); FX LIVE's punch-ins and BYPASS played back; FX's setup as actions (FX_MOVE, ROUTING, KEYS DRY, a GATE step);
 * a slot of actions written as version 2, read by a reader of the test's own. The other screens' actions have files of
 * their own (auto_*.js). On the harness's virtual clock:
 *   node tests/playground/harness.js tests/playground/auto_actions.js */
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
    const count = (a, id) => (a || []).filter(x => x === id).length;
    const names = a => (a || []).map(x => A.NAMES[x - 1] || x).join(" ");
    const fxJ = () => JSON.stringify(PTFM.audio.fxSong().fx);
    const fxOwner = () => { const o = PTFM.audio.fxSong(); return o === M.state.loops ? "loops" : o === M.state.keys ? "keys" : M.state.songs.indexOf(o); };

    P.pause(); await run(100);
    U.auto.recordActions(1);
    await homeKey(BL[7]);                               /* (STATUS) */
    const m0 = U.mutes.slice();
    await rec(10);
    ok(U.screen.name === "STATUS" && U.auto.state() === 1, "ACTIONS: REC records slot 0A from STATUS");
    await run(800);                                     /* (armed: nothing yet, so no time) */
    await homeKey(W[5]);                                /* HOME + a white key: track 05 muted, a MUTE */
    await run(300);
    await key(W[0], 1); await run(250); await key(W[0], 0);   /* a NOTE_ON, a NOTE_OFF */
    await run(200);
    await tap(B.FX);
    ok(U.screen.name === "FX", "ACTIONS: (FX open on a setup)");
    const owner = fxOwner(), s0 = fxJ();
    await t.turn("K1", 3); await run(300);              /* the effect's first knob: FIELD_SETs */
    const s1 = fxJ();
    await tap(B.FX); await run(200);
    const m1 = U.mutes.slice();
    await homeKey(op6);
    ok(U.screen.name === "AUTOMATIONS" && !U.auto.state() && toastIs("AUTOMATION 0A RECORDED: 0:0"),
       "ACTIONS: HOME + OP6 ends it: AUTOMATION 0A RECORDED (" + U.toastNow() + ")");
    let a = ids(10);
    ok(a && a[0] === A.MUTE && count(a, A.MUTE) === 1 && count(a, A.NOTE_ON) === 1 && count(a, A.NOTE_OFF) === 1 && count(a, A.FIELD_SET) >= 1,
       "ACTIONS: the slot version 2: " + names(a));
    ok(m1.join() !== m0.join() && s0 !== s1, "ACTIONS: (what it recorded changed the mutes and the setup)");
    /* put back by hand, then played on VISUAL: the same end */
    m0.forEach((v, i) => { U.mutes[i] = v; }); P.mutesChanged();
    M.revertThing("fx", owner);
    ok(fxJ() === s0 && U.mutes.join() === m0.join(), "ACTIONS: (the mute and the knob put back)");
    await homeKey(BL[6]);                               /* (VISUAL) */
    await homeKey(op6);
    await tap(B.PLAY);
    ok(U.screen.name === "VISUAL" && U.auto.state() === 2, "ACTIONS: PLAY plays it where AUTOMATIONS was opened from (VISUAL)");
    ok(await waitToast("AUTOMATION 0A PLAYED", 5000), "ACTIONS: ... to its end: AUTOMATION 0A PLAYED");
    ok(U.screen.name === "VISUAL" && U.mutes.join() === m1.join() && fxJ() === s1,
       "ACTIONS: played back on VISUAL, the mutes and the setup as the recording left them");
    m0.forEach((v, i) => { U.mutes[i] = v; }); P.mutesChanged();
    M.revertThing("fx", owner);

    /* the transport on STATUS: PLAY, PAUSE, PLAY on, the CUT held and let go; played back from a stop: the song plays again,
     * heard (the CUT let go by its own CUT_END) */
    P.stopToStart(); await run(200);
    await homeKey(BL[7]);
    await rec(12);
    ok(U.auto.state() === 1, "ACTIONS: (recording slot 0C)");
    await tap(B.PLAY); await run(600);
    await tap(B.PLAY); await run(200);
    await tap(B.PLAY); await run(300);
    await tap(B.HOME); await press(B.REC); await run(300); await release(B.REC); await run(200);
    await homeKey(op6);
    a = ids(12);
    ok(names(a) === "PLAY PAUSE PLAY CUT_BEGIN CUT_END", "ACTIONS: the transport: " + names(a));
    P.stopToStart(); await run(300);
    ok(!P.playing, "ACTIONS: (stopped by hand)");
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0C PLAYED", 5000), "ACTIONS: the transport played back: AUTOMATION 0C PLAYED");
    await run(100);
    ok(P.playing && P.what === "song" && P.playingSong() === U.song && !U.cutOn, "ACTIONS: ... the song playing again, heard (its CUT let go)");
    /* a recording ending with the CUT held: its CUT_END written for it; PLAY held: STOP_TO_START */
    P.stopToStart(); await run(200);
    await rec(13);
    ok(U.auto.state() === 1, "ACTIONS: (recording slot 0D)");
    await press(B.PLAY); await run(1200); await release(B.PLAY); await run(200);   /* (held: stopped, back to the start) */
    await tap(B.HOME); await press(B.REC); await run(200);
    await homeKey(op6);                                 /* (the end, the CUT still held) */
    await release(B.REC); await run(200);
    a = ids(13);
    ok(names(a) === "PLAY STOP_TO_START CUT_BEGIN CUT_END", "ACTIONS: PLAY held, then the CUT held past the end (its CUT_END written by the end): " + names(a));
    P.stopToStart(); await run(200);

    /* FX LIVE: a punch-in held, held on by ARP, stopped by its key; one replaced by another; BYPASS held: recorded, then
     * played back on FX: the first punch-in running at its start, none at its end */
    await tap(B.FX);
    ok(U.screen.name === "FX", "ACTIONS: (FX)");
    await rec(14);
    ok(U.auto.state() === 1 && U.screen.name === "FX", "ACTIONS: (recording slot 0E on FX)");
    await key(W[3], 1); await run(300);
    const pk1 = U.punch;
    await tap(B.ARP);                                   /* (held on) */
    await key(W[3], 0); await run(300);
    const pk2 = U.punch, kept = U.punchKept();
    await key(W[3], 1); await key(W[3], 0); await run(200);   /* (its key again: off) */
    const pk3 = U.punch;
    await key(W[5], 1); await run(200); await key(W[6], 1); await run(200);   /* (6 replaces 5) */
    const pk4 = U.punch;
    await key(W[6], 0); await key(W[5], 0); await run(200);
    await key(BL[10], 1); await run(200); await key(BL[10], 0); await run(200);   /* (BYPASS) */
    await homeKey(op6);
    a = ids(14);
    ok(pk1 === 3 && pk2 === 3 && kept && pk3 == null && pk4 === 6 && a && a.length === 9 && a[0] === A.PUNCH_BEGIN && a[1] === A.PUNCH_HOLD &&
       count(a, A.PUNCH_BEGIN) === 3 && count(a, A.PUNCH_END) === 3 && count(a, A.BYPASS_BEGIN) === 1 && count(a, A.BYPASS_END) === 1,
       "ACTIONS: punch-ins and BYPASS by hand (" + [pk1, pk2, kept, pk3, pk4] + "): " + names(a));
    await tap(B.PLAY);                                  /* (AUTOMATIONS' PLAY: back on FX) */
    await run(100);
    const pp = U.punch;
    ok(await waitToast("AUTOMATION 0E PLAYED", 6000), "ACTIONS: the punch-ins played back: AUTOMATION 0E PLAYED");
    await run(100);
    ok(U.screen.name === "FX" && pp === 3 && U.punch == null, "ACTIONS: ... on FX, punch-in " + pp + " at its start; at its end none (" + U.punch + ")");
    /* a recording ending with a punch-in's key held: its end written for it */
    await rec(15);
    await key(W[2], 1); await run(300);
    await press(B.HOME); await key(op6, 1); await key(op6, 0); await release(B.HOME); await run(200);   /* (the end, the key still held) */
    await key(W[2], 0); await run(200);
    a = ids(15);
    ok(names(a) === "PUNCH_BEGIN PUNCH_END", "ACTIONS: a punch-in's key held past the end (its PUNCH_END written by the end): " + names(a));

    /* FX's setup as actions: FX_MOVE a swap in the chain (LIMITER fixed), ROUTING, KEYS DRY, a GATE step */
    await homeKey(BL[7]); await tap(B.FX);
    const sg = PTFM.audio.fxSong(), [kind, num] = A.recOf(sg), fx = sg.fx, c0 = fx.chain.slice();
    const fixed = x => x === "LIMITER" || x === "DUCK" || x === "METRONOME" || (fx.routing === "SENDS" && M.SENDS.includes(x));
    let mi = -1;
    for (let i = 0; i + 1 < c0.length && mi < 0; i++) if (!fixed(c0[i]) && !fixed(c0[i + 1])) mi = i;
    const idx = n => n === "SENDS" ? 9 : M.FX_ORDER.indexOf(n);
    const r1 = A.act(A.FX_MOVE, [kind, num, idx(c0[mi]), mi + 1]), r2 = A.act(A.FX_MOVE, [kind, num, idx(c0[mi]), mi + 1]);
    const c1 = sg.fx.chain.slice(), r3 = A.act(A.FX_MOVE, [kind, num, idx("LIMITER"), 0]);
    ok(mi >= 0 && r1 === A.OK && r2 === A.SKIP && r3 === A.NOTMET && c1[mi] === c0[mi + 1] && c1[mi + 1] === c0[mi],
       "ACTIONS: FX_MOVE: swapped (" + r1 + "), again skipped (" + r2 + "), LIMITER refused (" + r3 + ")");
    const sends = sg.fx.routing === "SENDS";
    const r4 = A.field(kind, num, A.AF.SETUP, A.AF.ROUTING, sends ? 0 : 1), r5 = A.field(kind, num, A.AF.SETUP, A.AF.ROUTING, sends ? 0 : 1);
    ok(r4 === A.OK && r5 === A.SKIP && (sg.fx.routing === "SENDS") === !sends, "ACTIONS: ROUTING (FIELD_SET): set, again skipped");
    M.revertThing("fx", fxOwner());
    const d0 = U.set("KEYS") === "DRY", r6 = A.field(A.REC.SETTINGS, 0, 0, A.AF.KEYS_DRY, d0 ? 0 : 1), d1 = U.set("KEYS") === "DRY";
    const st0 = M.state.gates[16].steps.slice(), r7 = A.field(A.REC.SETTINGS, 0, 0x10, 3, st0[3] === 2 ? 1 : 2);
    const st1 = M.state.gates[16].steps.slice(), r8 = A.field(A.REC.SETTINGS, 0, 0x10, 3, 7);
    ok(r6 === A.OK && d1 === !d0 && r7 === A.OK && st1[3] === (st0[3] === 2 ? 1 : 2) && r8 === A.NOTMET,
       "ACTIONS: KEYS DRY (" + r6 + ") and a GATE step (" + r7 + "; a value past X4 refused: " + r8 + ") as FIELD_SETs of the settings");
    /* a knob's field and back: an FX command's code (DELAY's FEEDBACK 0x..), the METRONOME's byte */
    ok(A.knobOf(A.knobField("DELAY", 1)).name === "DELAY" && A.knobOf(A.knobField("METRONOME", 2)).k === 2,
       "ACTIONS: an FX knob's field (its command's code, the METRONOME's byte) read back");
    U.auto.recordActions(0);
};
