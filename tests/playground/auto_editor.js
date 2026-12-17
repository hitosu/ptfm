// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* AUTOMATIONS' ACTIONS of the EDITOR (specs/proposals/202612071836-action-automations.md, section 8's EDITOR):
 * fw/tests/ui3_test.c's test_auto_actions, its EDITOR blocks, on the playground: notes written relative to the cursor
 * (WRITE_NOTE, EDIT STEP's CURSOR), played at another cursor; played off the EDITOR: AUTOMATION 0B CAN'T GO ON; the note
 * editor, COPY, PASTE, a note off, played back to the same cells; the note editor on a block (BLOCK_SET) played back;
 * HOME in the note editor dropping its cells (EDIT_END); TRACKS as FIELD_SET; a block past the pattern: not met. On the
 * harness's virtual clock:
 *   node tests/playground/harness.js tests/playground/auto_editor.js */
"use strict";
module.exports = async t => {
    const { U, M, P, ok, PTFM } = t;
    const A = PTFM.act, B = U.B, W = U.WHITE, BL = U.BLACK, BN = U.BNAME, op6 = BL[5], ED = U.editor, OWN = M.EDITOR_PATTERN;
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
    const menuPick = async item => {                    /* the EDITOR's SEL menu: that item */
        await tap(B.SEL);
        const m = U.top(), i = m && m.items ? m.items.indexOf(item) : -1;
        if (i < 0) { ok(false, "the EDITOR's menu has " + item); await tap(B.HOME); return false; }
        m.sel = i;
        await tap(B.SEL);
        return true;
    };
    /* a slot's actions as version 2 codes them (a reader of the test's own): their numbers; null: not version 2 */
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
    const cell = (r, tr) => M.pattern(OWN).cells[r * 16 + tr];
    const notes = m => { const p = M.pattern(OWN), at = [];
        for (let r = 0; r < p.rows; r++) for (let tr = 0; tr < p.tracks; tr++) { const c = cell(r, tr); if (c && c.note === m) at.push([r, tr]); }
        return at; };
    const empty = () => {                               /* the EDITOR's own pattern empty, 8 x 64, EDIT STEP 1 */
        U.edit(() => { M.state.patterns[OWN] = Object.assign(M.newPattern(OWN, 8, 64), { builtin: true }); });
        U.pattern = OWN;
    };
    const home = () => { ED.row = 0; ED.track = 0; ED.left = 0; ED.block = null; ED.anchor = null; };

    P.pause(); await run(100);
    U.auto.recordActions(1);
    ok(A.LEN[A.CURSOR] === 2 && A.LEN[A.WRITE_NOTE] === 2 && A.LEN[A.CELL_SET] === 16 && A.LEN[A.BLOCK_SET] === 15 &&
       A.LEN[A.PATTERN_LOAD] === 3 && A.LEN[A.PATTERN_STORE] === 2, "ACTIONS: the EDITOR's parameters' lengths");

    /* the EDITOR: a note at the cursor, EDIT STEP's move, a track right, a note: played at another cursor, shifted */
    await homeKey(3);                                   /* (OP2: the EDITOR) */
    ok(U.screen.name === "EDITOR", "ACTIONS: (the EDITOR)");
    empty(); home();
    await run(100);
    const m0 = U.midi(W[0]), m2 = U.midi(W[2]);
    await rec(11);
    ok(U.auto.state() === 1 && U.screen.name === "EDITOR", "ACTIONS: (recording slot 0B on the EDITOR)");
    await tap(B.REC);                                   /* (the EDITOR's REC: EDITOR_REC) */
    await key(W[0], 1); await run(100); await key(W[0], 0);
    await t.turn("ALGORITHM", 1); await run(100);
    await key(W[2], 1); await run(100); await key(W[2], 0);
    await run(200);
    await homeKey(op6);
    let a = ids(11);
    const na = notes(m0), nb = notes(m2);
    ok(na.length === 1 && nb.length === 1 && nb[0][1] === na[0][1] + 1 && nb[0][0] === na[0][0] + 1 && count(a, A.WRITE_NOTE) === 2 &&
       count(a, A.CURSOR) >= 1 && a[0] === A.EDITOR_REC,
       "ACTIONS: the EDITOR's: " + names(a) + "; notes at " + na.join(" ") + " and " + nb.join(" "));
    const [ra, ta] = na[0], [rb, tb] = nb[0];
    empty();
    ok(!notes(m0).length, "ACTIONS: (the notes put back)");
    /* played from STATUS: its first action needs the EDITOR: AUTOMATION 0B CAN'T GO ON, nothing written */
    await homeKey(BL[7]);
    await homeKey(op6);
    await tap(B.PLAY);
    await run(500);
    ok(!U.auto.state() && toastIs("AUTOMATION 0B CAN'T GO ON") && !notes(m0).length,
       "ACTIONS: played off the EDITOR: AUTOMATION 0B CAN'T GO ON, nothing written (" + U.toastNow() + ")");
    /* played on the EDITOR at a cursor 8 rows down: the same notes, 8 rows down */
    await homeKey(3);
    await t.turn("SELECT", 8); await run(100);
    await homeKey(op6);
    await tap(B.PLAY);
    ok(U.screen.name === "EDITOR" && U.auto.state() === 2, "ACTIONS: played on the EDITOR");
    ok(await waitToast("AUTOMATION 0B PLAYED", 5000), "ACTIONS: ... AUTOMATION 0B PLAYED");
    const pa = notes(m0), pb = notes(m2);
    ok(pa.length === 1 && pb.length === 1 && pa[0][0] === ra + 10 && pa[0][1] === ta + 1 && pb[0][0] === rb + 10 && pb[0][1] === tb + 1,
       "ACTIONS: the EDITOR's notes written relative to the cursor (left 2 rows down and a track right by the recording, then 8 " +
       "rows down): 10 rows down, a track right (" + pa.join(" ") + ", " + pb.join(" ") + ")");
    await tap(B.REC);                                   /* (REC off) */

    /* the EDITOR's edits as actions: the note editor (a key's note), COPY, the cursor down, PASTE, a note off (LFO); the
     * pattern emptied, played back at the same cursor: the same cells */
    empty(); home();
    await run(100);
    await rec(11);
    await tap(B.EDIT);
    await key(W[0], 1); await run(100); await key(W[0], 0);
    await tap(B.EDIT);
    await menuPick("COPY");
    await t.turn("SELECT", 4); await run(100);
    await menuPick("PASTE");
    await t.turn("SELECT", 2); await run(100);
    await tap(B.LFO);
    await run(200);
    await homeKey(op6);
    a = ids(11);
    const cells = () => [cell(0, 0) && cell(0, 0).note === m0, cell(4, 0) && cell(4, 0).note === m0, cell(6, 0) && cell(6, 0).note === M.OFF];
    let cs = cells();
    ok(cs.every(Boolean) && count(a, A.EDIT_BEGIN) === 1 && count(a, A.EDIT_END) === 1 && count(a, A.CELL_SET) === 2 &&
       count(a, A.BLOCK_COPY) === 1 && count(a, A.BLOCK_PASTE) === 1 && count(a, A.CURSOR) === 7,
       "ACTIONS: the EDITOR's edits: " + names(a) + "; cells " + cs);
    empty(); home();
    await homeKey(3);
    await homeKey(op6);
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0B PLAYED", 20000), "ACTIONS: the EDITOR's edits played back: AUTOMATION 0B PLAYED");
    cs = cells();
    ok(cs.every(Boolean) && !cell(1, 0), "ACTIONS: ... the same cells: the note, its copy 4 rows down, the note off (" + cs + ")");

    /* the note editor on a block: MARK, 4 rows down, EDIT, K1 on NOTE (a BLOCK_SET), EDIT; the notes put back, played back
     * from the same cursor: set again */
    home();
    await rec(12);
    await menuPick("MARK");
    await t.turn("SELECT", 4); await run(100);
    await tap(B.EDIT);
    const onBlock = !!ED.bl && ED.nf.line === 0;
    await t.turn("K1", 1); await run(100);
    await tap(B.EDIT);
    await homeKey(op6);
    a = ids(12);
    const up = () => cell(0, 0) && cell(0, 0).note === m0 + 1 && cell(4, 0) && cell(4, 0).note === m0 + 1 && cell(6, 0).note === M.OFF;
    ok(onBlock && up() && count(a, A.BLOCK_SET) === 1 && count(a, A.CURSOR) === 4 && count(a, A.EDIT_BEGIN) === 1,
       "ACTIONS: the note editor on a block: " + names(a));
    U.edit(() => { cell(0, 0).note = m0; cell(4, 0).note = m0; });
    home();
    ED.block = null;
    await homeKey(op6);
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0C PLAYED", 10000) && up(), "ACTIONS: ... played back: both notes set again (BLOCK_SET)");

    /* HOME in the note editor: its cells as they were at EDIT (EDIT_END dropped) */
    home();
    ED.block = null;
    await tap(B.EDIT);
    await key(W[4], 1); await run(100); await key(W[4], 0);
    const wrote = cell(0, 0).note === U.midi(W[4]);
    await tap(B.HOME);
    ok(wrote && cell(0, 0).note === m0 + 1 && !ED.noteEd, "ACTIONS: HOME in the note editor drops its cells (EDIT_END {1, 0})");

    /* CELL_SET and CURSOR by hand: relative, skipped when the same, not met past the pattern */
    home();
    const c00 = cell(0, 0), same = [0, 0, 1 | 4 | (c00.vol != null ? 2 : 0), c00.note, c00.inst >> 8, c00.inst & 255, c00.vol || 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
    ok(A.act(A.CELL_SET, same) === A.SKIP && A.act(A.CURSOR, [0, 0]) === A.SKIP && A.act(A.CURSOR, [255, 0]) === A.NOTMET &&
       A.act(A.CELL_SET, [2, 1, 1, 60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]) === A.OK && cell(2, 1).note === 60,
       "ACTIONS: CELL_SET (the same: skipped; 2 rows, a track on: written) and CURSOR (none: skipped; above row 0: not met)");

    /* a pattern's size as FIELD_SET (the EDITOR's: FF), and a block action's needs */
    ok(A.field(A.REC.PATTERN, 0xFF, 0, 0, 6) === A.OK && M.pattern(OWN).tracks === 6 &&
       A.field(A.REC.PATTERN, 0xFF, 0, 0, 6) === A.SKIP && A.field(A.REC.PATTERN, 0xFF, 0, 0, 17) === A.NOTMET,
       "ACTIONS: TRACKS as FIELD_SET: made, then skipped; 17 not met");
    ok(A.act(A.BLOCK_CLEAR, [0, 0, 0, 9, 0, 0]) === A.NOTMET, "ACTIONS: a block past the pattern's tracks: not met");
    await homeKey(BL[7]);
    ok(A.act(A.CURSOR, [1, 0]) === A.NOTMET && A.field(A.REC.PATTERN, 0xFF, 0, 0, 5) === A.NOTMET,
       "ACTIONS: off the EDITOR: CURSOR and its pattern's FIELD_SET not met");
    empty();
    U.auto.recordActions(0);
};
module.exports.virtual = true;
