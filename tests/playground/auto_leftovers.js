// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* AUTOMATIONS' ACTIONS, the groups' leftovers (specs/proposals/202612071836-action-automations.md): fw/tests/ui3_test.c's
 * test_auto_leftovers on the playground: the EDITOR's PLAY and its pause recorded and played back; KEYS_PROPS (the keys'
 * song's TEMPO and SWING as the song's properties); FUSION_NEW and a FUSION's pattern (FIELD_SET), and FUSION_NEW by hand
 * (EDIT on an empty FUSION slot: FUSION_NEW, then PATTERN_OPEN); a slot's AUTO LEVEL as the FIELD_SET of its LEVEL; the
 * eraser (STAGE_ERASE) recorded and played back; the pattern recorder's REC (STAGE_PATTERN) recorded and played back; an ACTIONS slot playing on AUTOMATIONS (REC
 * refused, the player's own CUT left alone, CLEAR stopping it first). On the harness's virtual clock:
 *   node tests/playground/harness.js tests/playground/auto_leftovers.js */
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
    /* the slot menu's item picked (false: not in the menu, closed) */
    const menuPick = async item => {
        await tap(B.SEL);
        const m = U.top();
        if (!m || m.kind !== "menu") return false;
        if (!m.items.includes(item)) { await tap(B.HOME); return false; }
        m.goto(item);
        await tap(B.SEL);
        return true;
    };
    /* a slot's actions as version 2 codes them (a reader of the test's own): [id, params]; null: a part not version 2 */
    function acts(s) {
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
                const ps = [];
                for (let j = 0; j < l; j++) ps.push(bits(8));
                out.push([id, ps]);
            }
            if (b > 8 * p.length) return null;
        }
        return out;
    }
    const names = a => (a || []).map(x => A.NAMES[x[0] - 1] || x[0]).join(" ");
    const J = o => JSON.stringify(o ?? null);
    const loopHere = () => P.playing && P.what === "loop";

    ok(A.FUSION_NEW === A.SONG_VOLUME + 1 && A.STAGE_ERASE === A.SONG_VOLUME + 2 && A.STAGE_PATTERN === A.SONG_VOLUME + 3 &&
       A.LEN[A.FUSION_NEW] === 6 && A.LEN[A.STAGE_ERASE] === 2 && A.LEN[A.STAGE_PATTERN] === 24,
       "LEFTOVERS: FUSION_NEW, STAGE_ERASE and STAGE_PATTERN after SONG_VOLUME, 6 B, 2 B and 24 B");
    P.pause(); await run(100);
    U.auto.recordActions(1);

    /* the EDITOR: PLAY (its pattern looped from the cursor's row), PLAY again (paused); played back on the EDITOR */
    await homeKey(3);
    ok(U.screen.name === "EDITOR", "LEFTOVERS: (the EDITOR)");
    A.act(A.EDITOR_REC, [0]);                           /* (REC off: PLAY loops the pattern) */
    await rec(10);
    await tap(B.PLAY); await run(400);
    const pl = loopHere();
    await tap(B.PLAY); await run(200);
    const pa = !P.playing;
    await homeKey(op6);
    let a = acts(10);
    ok(pl && pa && names(a) === "PLAY PAUSE" && J(a[0][1]) === J([A.AT.EDITOR, 0, 0, 4]) && J(a[1][1]) === J([A.AT.EDITOR]),
       "LEFTOVERS: the EDITOR's PLAY (" + pl + ") and its pause (" + pa + "): " + names(a) + " " + J(a));
    P.stopToStart(); await run(200);
    await homeKey(3);
    await homeKey(op6);
    await tap(B.PLAY);
    const pl2 = loopHere();
    ok(await waitToast("AUTOMATION 0A PLAYED", 5000), "LEFTOVERS: ... played back: AUTOMATION 0A PLAYED");
    await run(100);
    ok(U.screen.name === "EDITOR" && pl2 && !P.playing && P.what === "loop",
       "LEFTOVERS: ... the EDITOR's pattern looped (" + pl2 + "), then paused (" + U.screen.name + ", playing " + P.playing + ", " + P.what + ")");
    /* the resume elsewhere (PLAYBACK's PLAY on the paused loop: PLAY {F8, 0, 0, 2}) still plays it */
    await homeKey(BL[7]);
    await tap(B.PLAY); await run(200);
    ok(loopHere(), "LEFTOVERS: ... PLAY on another screen resumes the EDITOR's loop");
    P.stopToStart(); await run(200);
    const r0 = A.act(A.PLAY, [A.AT.EDITOR, 0, 0, 4]);
    ok(r0 === A.NOTMET, "LEFTOVERS: the EDITOR's PLAY off the EDITOR: not met (" + r0 + ")");

    /* KEYS_PROPS: the keys' song's TEMPO and SWING, the song's properties' FIELD_SET */
    {
        const k = M.state.keys, t0 = k.tempo, w0 = k.swing;
        const k1 = A.field(A.REC.SONG, A.KEYS_SONG, A.AF.PROPS, 12, t0 + 7), k2 = A.field(A.REC.SONG, A.KEYS_SONG, A.AF.PROPS, 12, t0 + 7);
        const t1 = k.tempo, k3 = A.field(A.REC.SONG, A.KEYS_SONG, A.AF.PROPS, 16, 66), sw = k.swing;
        const k4 = A.field(A.REC.SONG, A.KEYS_SONG, A.AF.PROPS, 16, 80);
        ok(t0 > 0 && k1 === A.OK && k2 === A.SKIP && t1 === t0 + 7 && k3 === A.OK && sw === 66 && k4 === A.NOTMET,
           "LEFTOVERS: KEYS_PROPS: TEMPO " + t0 + " -> " + t1 + " (" + k1 + ", again " + k2 + "), SWING " + sw + " (" + k3 + "; 80: " + k4 + ")");
        k.tempo = t0; k.swing = w0;
    }

    /* FUSION_NEW: an empty FUSION slot, a new pattern filled with an instrument; its pattern changed as a FIELD_SET */
    const fc = M.state.carts.find(c => c.type === "FUSION" && !c.builtin);
    const emptyFus = (from = 0) => { for (let k = from; fc && k < fc.size; k++) { const s = fc.slots[k]; if (!s || s.p.pattern == null || !M.pattern(s.p.pattern)) return k; } return -1; };
    {
        const fs = emptyFus(), fp = M.freePattern();
        const f1 = A.act(A.FUSION_NEW, [fc.id, fs, 1, 0xF0, 0, fp]), f2 = A.act(A.FUSION_NEW, [fc.id, fs, 1, 0xF0, 0, fp]);
        const s = fc.slots[fs], made = !!s && s.p.pattern === fp && !!M.pattern(fp) && M.pattern(fp).rows === 128 &&
                                      !!M.pattern(fp).cells[60 * 16] && M.pattern(fp).cells[60 * 16].inst === 0xF000;
        const other = M.state.patterns.findIndex((q, n) => q && n !== fp && n <= M.USER_LAST);
        const f3 = A.field(A.REC.FUSION, fc.id, fs, 0, other), f4 = A.field(A.REC.FUSION, fc.id, fs, 0, other);
        const on = fc.slots[fs] && fc.slots[fs].p.pattern === other;
        ok(fc && fs >= 0 && fp >= 0 && f1 === A.OK && f2 === A.NOTMET && made && f3 === A.OK && f4 === A.SKIP && on,
           "LEFTOVERS: FUSION_NEW in slot " + fs + ", pattern " + M.hex(fp) + " (" + f1 + ", again " + f2 + ": " + made +
           "), its pattern as FIELD_SET (" + f3 + ", again " + f4 + ": " + on + ")");
        M.revertThing("slot", [fc.id, fs]);
        M.revertThing("pattern", fp);
    }
    /* ... by hand: EDIT on an empty FUSION slot, FILL: FUSION_NEW, then the EDITOR on its pattern (PATTERN_OPEN) */
    {
        const fs = emptyFus(), fp = M.freePattern();
        U.setInst(fc.id << 8 | fs);
        await t.homeKey(5);
        U.setInst(fc.id << 8 | fs);
        await rec(11);
        const onInstr = U.screen.name === "INSTRUMENTS" && U.auto.state() === 1;
        await tap(B.EDIT);
        const asked = !!U.top() && U.top().kind === "question";
        if (asked) await tap(B.OCTP);                   /* (FILL) */
        await run(200);
        const onEd = U.screen.name === "EDITOR" && U.pattern === fp;
        await homeKey(op6);
        a = acts(11);
        ok(onInstr && asked && onEd && names(a) === "FUSION_NEW PATTERN_OPEN" && a[0][1][0] === fc.id && a[0][1][1] === fs && a[0][1][2] === 1 &&
           a[0][1][5] === fp && a[1][1][0] === fp,
           "LEFTOVERS: FUSION_NEW by hand (on INSTRUMENTS " + onInstr + ", asked " + asked + ", the EDITOR on " + M.hex(fp) + " " + onEd + "): " +
           names(a) + " " + J(a));
        for (let i = 0; i < 3 && U.screen.name !== "INSTRUMENTS"; i++) await tap(B.HOME);   /* (AUTOMATIONS, the EDITOR
                                                         * locked on the FUSION: back to INSTRUMENTS) */
        ok(U.screen.name === "INSTRUMENTS", "LEFTOVERS: (HOME: back to INSTRUMENTS)");
        M.revertThing("slot", [fc.id, fs]);
        M.revertThing("pattern", fp);
    }

    /* a slot's AUTO LEVEL recorded as the FIELD_SET of its LEVEL */
    {
        const sc = M.state.carts.find(c => c.type === "SAMPLER" && !c.builtin && c.slots[0]);
        U.edit(() => { sc.slots[0].level = 10; });      /* (out of what AUTO LEVEL sets here) */
        await t.homeKey(5);
        U.setInst(sc.id << 8);
        await rec(11);
        const picked = await menuPick("AUTO LEVEL");
        await run(1000);
        const lv = sc.slots[0].level;
        await homeKey(op6);
        a = acts(11);
        ok(sc && picked && lv !== 10 && a && a.length === 1 && a[0][0] === A.FIELD_SET && a[0][1][0] === A.REC.SAMPLER && a[0][1][1] === sc.id &&
           a[0][1][2] === 0 && (a[0][1][5] << 24 >> 24) === lv * 2,
           "LEFTOVERS: AUTO LEVEL of a slot (LEVEL " + lv + "): " + names(a) + " " + J(a));
        M.revertThing("slot", [sc.id, 0]);
    }

    /* the eraser: LFO held, ALGORITHM over rows 2-5 (3 and 4 erased), recorded; the note at 4 put back, played back */
    {
        const stg = () => U.screens.LOOPS.stage(), isNote = c => !!c && c.note != null && c.note !== M.OFF;
        const sNote = r => { const c = stg().cells ? stg().cells[r * 4] : null; return isNote(c) ? c.note : -1; };
        const row = () => P.kept.loops.row || 0;
        const to = async r => { if (row() !== r) await t.turn("ALGORITHM", r - row()); };
        const empty = () => { const s = stg(); s.cells = null; s.erasers = []; M.version++; };
        const chord4 = async () => { t.down("LFO"); await run(30); t.keyDown(11); await run(40); t.keyUp(11); await run(40); t.up("LFO"); await run(100); };
        P.stopToStart(); await run(100);
        await t.homeKey(22);
        empty();
        await to(4); await chord4();
        await to(2);
        const put = sNote(4) >= 0;
        await rec(12);
        ok(put && U.screen.name === "LOOPS" && U.auto.state() === 1, "LEFTOVERS: (a note at row 4; recording slot 0C on LOOPS)");
        t.down("LFO"); await run(30); await t.turn("ALGORITHM", 3); t.up("LFO"); await run(100);
        const gone = sNote(4) < 0, at = row();
        await homeKey(op6);
        a = acts(12);
        ok(gone && at === 5 && names(a) === "STAGE_ERASE STAGE_ERASE STAGE_ERASE" && J(a.map(x => x[1])) === J([[0xFF, 3], [3, 4], [4, 5]]),
           "LEFTOVERS: the eraser (row 4 erased " + gone + ", at " + at + "): " + names(a) + " " + J(a));
        await t.homeKey(22);
        await to(4); await chord4();
        await to(2);
        ok(sNote(4) >= 0, "LEFTOVERS: (the note at 4 put back)");
        await homeKey(op6);
        await tap(B.PLAY);
        ok(await waitToast("AUTOMATION 0C PLAYED", 5000), "LEFTOVERS: the eraser played back: AUTOMATION 0C PLAYED");
        ok(U.screen.name === "LOOPS" && sNote(4) < 0 && row() === 5,
           "LEFTOVERS: ... on LOOPS (" + U.screen.name + "): row 4 erased again (" + sNote(4) + "), the play position at 5 (" + row() + ")");
        const e1 = A.act(A.STAGE_ERASE, [0xFF, 200]);
        ok(e1 === A.NOTMET, "LEFTOVERS: STAGE_ERASE past the loops' rows: not met (" + e1 + ")");
        empty();
    }

    /* the pattern recorder's REC: STAGE_PATTERN, recorded; the stage emptied and the recorder's pattern changed, played back */
    {
        const LS = () => M.state.loops, stg = () => U.screens.LOOPS.stage(), isNote = c => !!c && c.note != null && c.note !== M.OFF;
        const empty = () => { const s = stg(); s.cells = null; s.erasers = []; M.version++; };
        const staged = () => !!stg().cells && stg().cells.some(isNote);
        const notes = () => { const s = stg(), o = []; if (s.cells) for (let r = 0; r < LS().rows; r++) for (let l = 0; l < 4; l++) { const c = s.cells[r * 4 + l]; if (isNote(c)) o.push(r + ":" + l + ":" + c.note); } return o.join(","); };
        const prOpen = () => !!U.top() && U.top().kind === "recorder";
        P.stopToStart(); await run(100);
        await t.homeKey(22);
        U.edit(() => { LS().rows = 64; LS().tempo = 120; LS().nextMono = false; });
        empty();
        await rec(13);
        await press(B.ARP); await press(B.REC); await release(B.REC); await release(B.ARP); await run(200);
        const opened = prOpen(), pr = U.screens.LOOPS.recorder();
        pr.rows.forEach(r => { r.note = null; r.steps.fill(false); });
        pr.rows[0].steps[0] = pr.rows[0].steps[4] = true;
        pr.rows[0].steps[1] = "hold";
        pr.rows[1].steps[2] = true;
        pr.rows[0].note = 60;
        pr.rows[1].note = 67;
        pr.len = 8;
        pr.noteLen = "1/16";
        await tap(B.REC); await run(600);
        const want = notes(), put = !prOpen() && staged() && toastIs("PATTERN ON THE STAGE");
        await homeKey(op6);
        a = acts(13);
        ok(opened && put && want && a && a.length === 1 && a[0][0] === A.STAGE_PATTERN &&
           J(a[0][1]) === J([U.inst >> 8, U.inst & 255, 60, 67, 0, 0, 17, 0, 4, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 2, 8]),
           "LEFTOVERS: the pattern recorder's REC (opened " + opened + ", put " + put + ": " + want + "): " + names(a) + " " + J(a));
        await t.homeKey(22);
        empty();
        pr.rows[0].steps.fill(false);                      /* (the recorder's own pattern changed: the action carries its own) */
        pr.rows[0].steps[3] = true;
        pr.rows[0].note = 50;
        ok(!staged(), "LEFTOVERS: (the stage emptied)");
        await homeKey(op6);
        await tap(B.PLAY);
        ok(await waitToast("AUTOMATION 0D PLAYED", 5000), "LEFTOVERS: STAGE_PATTERN played back: AUTOMATION 0D PLAYED");
        ok(U.screen.name === "LOOPS" && notes() === want && pr.rows[0].note === 50 && J(pr.rows[0].steps.map((s, k) => s ? k : -1).filter(k => k >= 0)) === "[3]",
           "LEFTOVERS: ... the same notes on the stage (" + notes() + "), the recorder's own kept (" + pr.rows[0].note + ")");
        const n1 = A.act(A.STAGE_PATTERN, [U.inst >> 8, U.inst & 255, 60, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 3]);
        const n2 = A.act(A.STAGE_PATTERN, [U.inst >> 8, U.inst & 255, 60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 8]);
        ok(n1 === A.NOTMET && n2 === A.NOTMET && notes() === want, "LEFTOVERS: STAGE_PATTERN of 3 steps, or no step on: not met (" + n1 + ", " + n2 + ")");
        empty();
    }

    /* an ACTIONS slot playing on AUTOMATIONS: REC refused (ONE AUTOMATION AT A TIME), the playback going on; an end of what
     * it never began skipped (the CUT the player's own: CUT_BEGIN skipped, its CUT_END too, played to the end); CLEAR of
     * the slot playing stops it first */
    {
        P.stopToStart(); await run(200);
        await homeKey(BL[7]);
        await rec(9);
        await tap(B.PLAY); await run(2500);
        await tap(B.HOME); await press(B.REC); await run(300); await release(B.REC); await run(200);
        await tap(B.PLAY); await run(200);
        await homeKey(op6);
        a = acts(9);
        ok(a && a.length === 4 && a[1][0] === A.CUT_BEGIN && a[2][0] === A.CUT_END, "LEFTOVERS: (slot 09: PLAY, CUT, PAUSE: " + names(a) + ")");
        P.stopToStart(); await run(200);
        await tap(B.PLAY); await run(500);
        const playing = U.auto.state() === 2;
        await homeKey(op6);                             /* (it plays where AUTOMATIONS was opened from: opened again) */
        await tap(B.REC); await run(50);
        const refused = toastIs("ONE AUTOMATION AT A TIME") && U.auto.state() === 2 && !U.top();
        const played = await waitToast("AUTOMATION 09 PLAYED", 6000);
        ok(playing && refused && played, "LEFTOVERS: REC while an ACTIONS slot plays: refused (" + refused + ", playing " + playing +
           "), it plays on to its end (" + played + ")");
        P.stopToStart(); await run(200);
        U.cut(1); await run(50);                        /* (the player's own CUT, held) */
        await homeKey(op6);
        await tap(B.PLAY);
        const went = await waitToast("AUTOMATION 09 PLAYED", 6000);
        ok(went && U.cutOn, "LEFTOVERS: the player's CUT held: CUT_BEGIN and its CUT_END skipped, played to the end (" + went +
           "), the CUT still the player's (" + !!U.cutOn + ")");
        U.cut(0); await run(50);
        P.stopToStart(); await run(200);
        await homeKey(op6);
        await tap(B.PLAY); await run(500);
        const on2 = U.auto.state() === 2;
        await homeKey(op6);
        const picked = await menuPick("CLEAR");
        if (U.top() && U.top().kind === "question") await tap(B.OCTP);
        await run(50);
        ok(on2 && picked && U.auto.state() === 0 && toastIs("AUTOMATION 09 CLEARED"),
           "LEFTOVERS: CLEAR of the slot playing: the playback stopped first (" + on2 + " -> " + U.auto.state() + "), cleared (" +
           (U.toastNow() || "-") + ")");
        P.stopToStart(); await run(200);
    }
    await homeKey(BL[7]);
    P.stopToStart(); await run(200);
    U.auto.recordActions(0);
};
