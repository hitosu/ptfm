// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* AUTOMATIONS' ACTIONS on INSTRUMENTS (specs/proposals/202612071836-action-automations.md): fw/tests/ui3_test.c's
 * test_auto_actions, its INSTRUMENTS block (a cartridge made, renamed, a slot made, named, copied, pasted, moved, deleted,
 * added to FAVORITES and taken out; the cartridge cloned; both deleted), FIELD_SET of an instrument (its field the
 * parameter's place in its type's list here), and on the screen: EDIT, K1, EDIT, COPY on a built-in slot recorded as
 * EDIT_BEGIN, FIELD_SETs, EDIT_END, SLOTS_COPY and played back after the slot's REVERT; HOME's drop (EDIT_END {2, 0});
 * SWAP, REMOVE, a favourite's edit mode and REPLACE SAMPLE as their actions. On the harness's virtual clock:
 *   node tests/playground/harness.js tests/playground/auto_instr.js */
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
    const pickSlot = async s => { await homeKey(op6); await key(W[s], 1); await key(W[s], 0); };
    const rec = async s => { await pickSlot(s); await tap(B.REC); if (U.top() && U.top().kind === "question") await tap(B.OCTP); };
    const toastIs = s => (U.toastNow() || "").startsWith(s);
    const waitToast = async (s, ms) => { for (let i = 0; i < ms; i += 20) { if (toastIs(s)) return true; await run(20); } return false; };
    /* the slot menu's item picked (false: not in the menu, closed) */
    const menuPick = async item => {
        await tap(B.SEL);
        const m = U.top();
        if (!m || m.kind !== "menu") return false;
        if (!m.items.includes(item) && !m.top.some(x => x.group && x.items.includes(item))) { await tap(B.HOME); return false; }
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
    const name12 = s => Array.from({ length: 12 }, (_, i) => i < s.length ? s.charCodeAt(i) : 0);
    const J = o => JSON.stringify(o ?? null);
    /* what the screen sends (a spy on PTFM.act.act) */
    const sent = [], act0 = A.act;
    A.act = (id, p = []) => { sent.push([id, p.slice()]); return act0(id, p); };
    const sentNames = () => sent.map(x => A.NAMES[x[0] - 1]).join(" ");

    P.pause(); await run(100);
    U.auto.recordActions(1);

    /* INSTRUMENTS' actions, made directly (none needs the screen) */
    {
        const nc = M.freeCart(), R = [];
        R.push(A.act(A.CARTRIDGE_NEW, [A.REC.DX7, nc]), A.act(A.CARTRIDGE_NEW, [A.REC.DX7, nc]));
        R.push(A.act(A.RENAME, [nc, 0xFF].concat(name12("TEST CART"))));
        const cn = M.cart(nc) && M.cart(nc).name === "TEST CART";
        R.push(A.act(A.SLOTS_INIT, [nc, 0, 0]), A.act(A.RENAME, [nc, 0].concat(name12("BRASS"))));
        const sl = M.inst(nc << 8) && M.inst(nc << 8).name === "BRASS";
        R.push(A.act(A.SLOTS_COPY, [nc, 0, 0]), A.act(A.SLOTS_PASTE, [nc, 5]));
        const p5 = M.inst(nc << 8 | 5) && M.inst(nc << 8 | 5).name === "BRASS";
        R.push(A.act(A.SLOTS_MOVE, [nc, 5, 7, 0]), A.act(A.SLOTS_MOVE, [nc, 5, 7, 0]));
        const m7 = !!M.inst(nc << 8 | 7) && !M.inst(nc << 8 | 5);
        R.push(A.act(A.SLOTS_DELETE, [nc, 7, 7, 0]));
        const d7 = !M.inst(nc << 8 | 7);
        R.push(A.act(A.FAV_ADD, [nc, 0, 0]), A.act(A.FAV_ADD, [nc, 0, 0]), A.act(A.FAV_REMOVE, [nc, 0, 0]));
        const nc2 = M.freeCart();
        R.push(A.act(A.CARTRIDGE_CLONE, [nc, nc2]));
        const c2 = M.cart(nc2) && M.cart(nc2).name === "TEST CART 2";
        R.push(A.act(A.CARTRIDGE_DELETE, [nc2, 0]), A.act(A.CARTRIDGE_DELETE, [nc, 0]));
        const WANT = [A.OK, A.NOTMET, A.OK, A.OK, A.OK, A.OK, A.OK, A.OK, A.NOTMET, A.OK, A.OK, A.SKIP, A.OK, A.OK, A.OK, A.OK];
        ok(R.join() === WANT.join() && cn && sl && p5 && m7 && d7 && c2 && !M.cart(nc) && !M.cart(nc2),
           "ACTIONS: INSTRUMENTS' NEW, RENAME, INIT, RENAME, COPY, PASTE, MOVE twice, DELETE, FAV_ADD twice, REMOVE, CLONE, DELETE both: " +
           R.join() + " (" + [cn, sl, p5, m7, d7, c2] + ")");
        M.revertThing("cart", 0xFB);
    }

    /* FIELD_SET of an instrument: DX7's first parameter (OP1 LEVEL, field 0) on F0:00; the same value skipped; another
     * kind, an empty slot, a field past the list, a value out of range refused; LEVEL in half dB */
    {
        const ins = M.inst(0xF000), v0 = ins.p.ops[0].level, lv0 = ins.level, nv = v0 === 50 ? 51 : 50;
        const r1 = A.field(A.REC.DX7, 0xF0, 0, 0, nv), r2 = A.field(A.REC.DX7, 0xF0, 0, 0, nv), v1 = M.inst(0xF000).p.ops[0].level;
        const r3 = A.field(A.REC.JUNO, 0xF0, 0, 0, nv), r4 = A.field(A.REC.DX7, 0xF0, 0, 999, 1), r5 = A.field(A.REC.DX7, 0xF0, 0, 0, 100);
        let lvf = -1;
        for (let f = 0; f < 400 && lvf < 0; f++) {           /* (LEVEL's place: the one field taking -6 dB as -12) */
            const r = A.actMade(A.FIELD_SET, [A.REC.DX7, 0xF0, 0, f & 255, f >> 8, 0xF4]);
            if (r === A.OK && M.inst(0xF000).level === -6) lvf = f;
            else if (r === A.OK) M.revertThing("slot", [0xF0, 0]);
        }
        ok(r1 === A.OK && v1 === nv && r2 === A.SKIP && r3 === A.NOTMET && r4 === A.NOTMET && r5 === A.NOTMET && lvf >= 0,
           "ACTIONS: FIELD_SET of a DX7 slot: set " + r1 + ", again " + r2 + ", as a JUNO-106 " + r3 + ", field 999 " + r4 + ", 100 " + r5 +
           "; LEVEL -6 dB as -12 at field " + lvf);
        M.revertThing("slot", [0xF0, 0]);
        ok(M.inst(0xF000).p.ops[0].level === v0 && M.inst(0xF000).level === lv0, "ACTIONS: (the slot reverted)");
    }

    /* on the screen: EDIT, K1, EDIT, COPY on a built-in slot, recorded; the slot reverted, played back: changed again */
    U.setInst(0xF000);
    await t.homeKey(5);
    ok(U.screen.name === "INSTRUMENTS", "ACTIONS: (INSTRUMENTS, on F0:00)");
    const s0 = J(M.inst(0xF000));
    await rec(10);
    ok(U.auto.state() === 1 && U.screen.name === "INSTRUMENTS", "ACTIONS: (recording slot 0A on INSTRUMENTS)");
    await tap(B.EDIT);
    await t.turn("K1", 3); await run(200);
    await tap(B.EDIT);
    const copied = await menuPick("COPY");
    await homeKey(op6);
    const s1 = J(M.inst(0xF000));
    let a = acts(10);
    const fs = (a || []).filter(x => x[0] === A.FIELD_SET);
    ok(copied && names(a) === "EDIT_BEGIN FIELD_SET FIELD_SET FIELD_SET EDIT_END SLOTS_COPY" && s1 !== s0,
       "ACTIONS: EDIT, K1, EDIT, COPY recorded: " + names(a));
    ok(a && J(a[0][1]) === J([A.AE.INSTRUMENTS, 0]) && J(a[4][1]) === J([A.AE.INSTRUMENTS, 1]) &&
       fs.every(x => x[1][0] === A.REC.DX7 && x[1][1] === 0xF0 && x[1][2] === 0 && x[1][3] === 0 && x[1][4] === 0) &&
       J(a[5][1]) === J([0xF0, 0, 0]),
       "ACTIONS: ... EDIT_BEGIN {2, 0}, FIELD_SET {DX7, F0, 00, field 0}, EDIT_END {2, kept}, SLOTS_COPY {F0, 00, 00}");
    M.revertThing("slot", [0xF0, 0]);
    ok(J(M.inst(0xF000)) === s0, "ACTIONS: (the slot reverted)");
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0A PLAYED", 5000), "ACTIONS: played back: AUTOMATION 0A PLAYED");
    ok(U.screen.name === "INSTRUMENTS" && J(M.inst(0xF000)) === s1, "ACTIONS: ... the slot changed again, as recorded");
    M.revertThing("slot", [0xF0, 0]);

    /* HOME drops edit mode's changes: EDIT_END {2, 0}, the slot as it was; EDIT alone and back: {2, 1} */
    await rec(11);
    await tap(B.EDIT);
    await t.turn("K1", 2); await run(200);
    await tap(B.HOME);
    const dropped = toastIs("CHANGES DROPPED");
    await tap(B.EDIT); await tap(B.HOME);
    await homeKey(op6);
    a = acts(11);
    ok(names(a) === "EDIT_BEGIN FIELD_SET FIELD_SET EDIT_END EDIT_BEGIN EDIT_END" && J(a[3][1]) === J([A.AE.INSTRUMENTS, 0]) &&
       J(a[5][1]) === J([A.AE.INSTRUMENTS, 1]) && dropped && J(M.inst(0xF000)) === s0,
       "ACTIONS: HOME after a change: EDIT_END {2, 0}, CHANGES DROPPED; with none {2, 1}: " + names(a));
    await tap(B.PLAY);
    ok(await waitToast("AUTOMATION 0B PLAYED", 5000) && J(M.inst(0xF000)) === s0, "ACTIONS: ... played back: the slot as it was");
    await tap(B.HOME); await run(200);

    /* SWAP, REMOVE, a favourite's EDIT and REPLACE SAMPLE as their actions (the screen's calls) */
    const nc = M.freeCart();
    act0(A.CARTRIDGE_NEW, [A.REC.DX7, nc]); act0(A.SLOTS_INIT, [nc, 0, 1]); act0(A.RENAME, [nc, 1].concat(name12("SECOND")));
    U.setInst(nc << 8);
    await t.homeKey(5);
    sent.length = 0;
    await menuPick("SWAP"); await t.turn("SELECT", 1); await tap(B.SEL);
    ok(sentNames() === "SLOTS_SWAP" && J(sent[0][1]) === J([nc, 0, 1, 0]) && M.inst(nc << 8).name === "SECOND" && U.place === (nc << 8 | 1),
       "ACTIONS: SWAP put down: SLOTS_SWAP {" + sent.map(x => x[1]).join(" / ") + "}, the slots swapped, the cursor on the slot it went to");
    sent.length = 0;
    await menuPick("ADD TO FAVORITES");
    const fb0 = M.cart(0xFB).slots.findIndex(f => f && f.src === (nc << 8 | 1));
    ok(sentNames() === "FAV_ADD" && J(sent[0][1]) === J([nc, 1, 1]) && fb0 >= 0, "ACTIONS: ADD TO FAVORITES: FAV_ADD {" + sent.map(x => x[1]) + "}");
    /* a favourite's edit mode: EDIT_BEGIN, its pick a FAV_SET; HOME drops it */
    U.setInst(0xFB00 | fb0);
    await run(200);
    sent.length = 0;
    await tap(B.EDIT);
    await t.turn("SELECT", 1); await run(200);
    const fset = sent.find(x => x[0] === A.FAV_SET), src1 = M.cart(0xFB).slots[fb0].src;
    await tap(B.HOME);
    ok(sent[0] && sent[0][0] === A.EDIT_BEGIN && fset && fset[1][0] === 0xFB && fset[1][1] === fb0 && (fset[1][2] << 8 | fset[1][3]) === src1 &&
       src1 !== (nc << 8 | 1) && sent[sent.length - 1][0] === A.EDIT_END && J(sent[sent.length - 1][1]) === J([A.AE.INSTRUMENTS, 0]) &&
       M.cart(0xFB).slots[fb0].src === (nc << 8 | 1),
       "ACTIONS: a favourite's edit mode: " + sentNames() + ", its pick FAV_SET, HOME dropped it");
    sent.length = 0;
    await menuPick("REMOVE");
    ok(sentNames() === "SLOTS_DELETE" && J(sent[0][1]) === J([0xFB, fb0, fb0, 0]) && !M.cart(0xFB).slots[fb0],
       "ACTIONS: FAVORITES' REMOVE: SLOTS_DELETE {" + sent.map(x => x[1]) + "}");
    /* a sampler's REPLACE SAMPLE: SAMPLE_REPLACE {cartridge, slot, sample} */
    const smp = M.state.carts.find(c => c.type === "SAMPLER" && c.slots.some(Boolean));
    if (smp) {
        const k = smp.slots.findIndex(Boolean), ss = M.sampleRows().filter(r => !r.gone).map(r => r.n);
        U.setInst(smp.id << 8 | k);
        await t.homeKey(5);
        sent.length = 0;
        await menuPick("REPLACE SAMPLE");
        const o = U.top();
        if (o && o.samples) { o.sel = 0; await tap(B.ENV); }
        ok(sentNames() === "SAMPLE_REPLACE" && sent[0][1][0] === smp.id && sent[0][1][1] === k && ss.includes(sent[0][1][2]) &&
           M.inst(smp.id << 8 | k).p.sample === sent[0][1][2],
           "ACTIONS: REPLACE SAMPLE: SAMPLE_REPLACE {" + sent.map(x => x[1]) + "}");
        M.revertThing("cart", smp.id);
    } else ok(false, "ACTIONS: (no sampler with an instrument)");
    act0(A.CARTRIDGE_DELETE, [nc, 0]);
    M.revertThing("cart", 0xFB);
    A.act = act0;
    U.auto.recordActions(0);
};
