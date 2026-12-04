/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* A block's panel in a pattern's tab: a block of 4 rows x 2 tracks marked; its NOTE's range; the instrument into the
 * cells with a note only; the volumes moved keeping their differences (stopping where the first meets 7F) and set
 * to one; a command added to the cells with a note (a full cell left out, said); a line of a
 * command by what it is, moved and removed; a key moving the block so its first note becomes the key's; ONE NOTE. */
module.exports = async api => {
    const { evaluate, check, shot } = api;
    await api.fresh();
    await api.demo();
    await evaluate(`(() => { const s = ED.app.st.L.find(i => i.kind === 0x21); ED.files.transfer("L", [s.id]); return 1; })()`);
    /* the pattern: track 00 C-4 40 A04, ===, E-4 60 A10 C20, a bare A08; track 01 G-4 with four commands */
    await evaluate(`(() => {
        const R = ED.rec, st = ED.app.st, pat = st.R.find(i => i.kind === 0x20), p = R.unpackPattern(pat.recs.map(x => x.payload));
        const cells = new Map();
        cells.set("0,0", { note: 60, ins: -1, vol: 0x40, cmds: [[0x0A, 0x04]] });
        cells.set("1,0", { note: 1, ins: -1, vol: -1, cmds: [] });
        cells.set("2,0", { note: 64, ins: -1, vol: 0x60, cmds: [[0x0A, 0x10], [0x0C, 0x20]] });
        cells.set("3,0", { note: 0, ins: -1, vol: -1, cmds: [[0x0A, 0x08]] });
        cells.set("0,1", { note: 67, ins: -1, vol: -1, cmds: [[1, 1], [2, 2], [3, 3], [4, 4]] });
        Object.assign(p, { tracks: 2, rows: 8, cells });
        ED.app.commit(ED.model.replaceItem(st, "R", Object.assign({}, pat, { recs: R.packPattern(p).map((payload, i) => ({ sub: i, ver: pat.recs[0].ver, payload })) })), "SET UP");
        ED.tabs.open(ED.app.st.R.find(i => i.id === pat.id));
        window.BK = {
            id: pat.id,
            body: () => ED.tabs.current().body,
            insp: () => BK.body().querySelector(".insp"),
            grp: name => [...BK.insp().querySelectorAll(".grp")].find(g => g.querySelector("h4").textContent.startsWith(name)),
            click(r, t, shift) { const c = BK.body().querySelector('.pc[data-r="' + r + '"][data-t="' + t + '"]');
                c.dispatchEvent(new PointerEvent("pointerdown", { bubbles: true, pointerType: "mouse", shiftKey: !!shift })); BK.body().querySelector(".pgrid").dispatchEvent(new PointerEvent("pointerup", { bubbles: true })); },
            btn(g, text, n) { const b = [...BK.grp(g).querySelectorAll("button")].filter(x => x.textContent === text)[n || 0]; b.click(); return !!b; },
            cells() { const t = ED.tabs.current(), q = ED.rec.unpackPattern(t.draft.recs.map(r => r.payload)), o = {};
                for (const [k, c] of q.cells) o[k] = [c.note, c.ins, c.vol, (c.cmds || []).map(x => x[0].toString(16) + ":" + x[1].toString(16)).join(" ")]; return o; },
            status: () => document.querySelector("#status").textContent
        };
        BK.click(0, 0); BK.click(3, 1, true);
        return 1;
    })()`);
    const where = await evaluate("BK.insp().querySelector('.where').textContent + ' | ' + BK.grp('NOTE').querySelector('h4').textContent");
    check(where === "BLOCK 4 × 2 · ROWS 00-03 · TRACKS 00-01 | NOTE C-4 … G-4", "blocks: the block's panel, its notes' range: " + where);
    await shot("01-block");
    /* the panel fits its width: nothing to scroll sideways */
    const over = await evaluate(`(() => {
        const i = BK.insp(), r = i.getBoundingClientRect(), out = [];
        for (const e of i.querySelectorAll("*")) { const b = e.getBoundingClientRect(); if (b.width && b.right > r.right - (i.offsetWidth - i.clientWidth) + 0.5) out.push(e.tagName + "." + e.className + " " + Math.round(b.right - r.right) + " " + (e.textContent || "").slice(0, 24)); }
        return "scroll " + i.scrollWidth + " of " + i.clientWidth + (out.length ? ": " + out.slice(0, 8).join(" | ") : "");
    })()`);
    check(/^scroll (\d+) of \1$/.test(over), "blocks: the panel fits its width, no sideways scroll: " + over);
    /* a block dragged with the mouse: the panel follows when the drag ends */
    const dragged = await evaluate(`(() => {
        BK.click(0, 0);
        const w0 = BK.insp().querySelector(".where"), one = w0 && /^BLOCK/.test(w0.textContent) ? "block" : "cell";
        const g = BK.body().querySelector(".pgrid"), a = BK.body().querySelector('.pc[data-r="0"][data-t="0"]'), b = BK.body().querySelector('.pc[data-r="2"][data-t="1"]');
        const rb = b.getBoundingClientRect();
        a.dispatchEvent(new PointerEvent("pointerdown", { bubbles: true, pointerType: "mouse", pointerId: 1 }));
        g.dispatchEvent(new PointerEvent("pointermove", { bubbles: true, pointerType: "mouse", pointerId: 1, clientX: rb.left + rb.width / 2, clientY: rb.top + rb.height / 2 }));
        g.dispatchEvent(new PointerEvent("pointerup", { bubbles: true, pointerType: "mouse", pointerId: 1 }));
        const w = BK.insp().querySelector(".where");
        const out = one + " | " + (w ? w.textContent : "no block panel");
        BK.click(0, 0); BK.click(3, 1, true);
        return out;
    })()`);
    check(dragged === "cell | BLOCK 3 × 2 · ROWS 00-02 · TRACKS 00-01", "blocks: one cell clicked shows the cell's panel; a block dragged shows the block's as the drag ends: " + dragged);
    /* the instrument: the cells with a note only */
    const ins = await evaluate(`(() => {
        const s = BK.grp("INSTRUMENT").querySelector("select"), o = [...s.options].find(x => x.value && x.value !== "?");
        s.value = o.value; s.dispatchEvent(new Event("change")); const c = BK.cells();
        return [c["0,0"][1], c["2,0"][1], c["0,1"][1], c["1,0"][1], c["3,0"][1]];
    })()`);
    check(ins[0] >= 0 && ins[1] === ins[0] && ins[2] === ins[0] && ins[3] === -1 && ins[4] === -1, "blocks: the instrument into the cells with a note only: " + JSON.stringify(ins));
    /* the volumes: + 16 (50, 70), + 16 stopping where 70 meets 7F (5F, 7F), + 1 at the top (nothing), − 16 (4F, 6F) */
    const vols = await evaluate(`(() => {
        const v = () => { const c = BK.cells(); return [c["0,0"][2], c["2,0"][2], c["0,1"][2], c["3,0"][2]].map(x => x.toString(16)).join(); };
        const out = [];
        BK.btn("VOLUME", "+ 16"); out.push(v()); BK.btn("VOLUME", "+ 16"); out.push(v()); BK.btn("VOLUME", "+ 1"); out.push(v(), BK.status()); BK.btn("VOLUME", "− 16"); out.push(v());
        return out;
    })()`);
    check(vols.join(" ") === "50,70,-1,-1 5f,7f,-1,-1 5f,7f,-1,-1 AT THE TOP 4f,6f,-1,-1", "blocks: the volumes moved keeping their differences, stopping at 7F: " + vols.join(" "));
    const set1 = await evaluate(`(() => {
        const r = BK.grp("VOLUME").querySelector("input[type=range]"); r.value = 0x30; r.dispatchEvent(new Event("input")); r.dispatchEvent(new Event("change"));
        const c = BK.cells(); return [c["0,0"][2], c["2,0"][2], c["0,1"][2], c["1,0"][2], c["3,0"][2]].map(x => x.toString(16)).join();
    })()`);
    check(set1 === "30,30,30,-1,-1", "blocks: the slider sets the cells with a note or a volume to one: " + set1);
    /* + COMMAND: the cells with a note; the full one left out */
    const add = await evaluate(`(() => {
        const s = [...BK.grp("COMMANDS").querySelectorAll("select")].pop(), o = [...s.options].find(x => x.textContent === "TICKS / TEMPO");
        s.value = o.value; s.dispatchEvent(new Event("change")); const c = BK.cells();
        return [o.textContent, c["0,0"][3], c["2,0"][3], c["0,1"][3], c["1,0"][3], c["3,0"][3], BK.status()];
    })()`);
    check(/ /.test(add[1]) && add[2].split(" ").length === 3 && add[3].split(" ").length === 4 && add[4] === "" && add[5] === "a:8" && /1 CELL FULL/.test(add[6]),
        "blocks: + COMMAND into the cells with a note, a full one said: " + JSON.stringify(add));
    /* the A line: moved, then removed, in the cells holding it (the bare A08 too) */
    const aline = await evaluate(`(() => {
        const rows = [...BK.grp("COMMANDS").querySelectorAll(".cmdrow")], i = rows.findIndex(r => /4 OF 8/.test(r.textContent) === false && /3 OF 8/.test(r.textContent));
        const out = [rows[i] ? rows[i].querySelector(".words").textContent : "none"];
        const btns = rows[i].nextElementSibling.querySelectorAll("button"); btns[2].click();
        let c = BK.cells(); out.push(c["0,0"][3], c["2,0"][3], c["3,0"][3]);
        const r2 = [...BK.grp("COMMANDS").querySelectorAll(".cmdrow")].find(r => /3 OF 8/.test(r.textContent)), s = r2.querySelector("select");
        s.value = ""; s.dispatchEvent(new Event("change")); c = BK.cells(); out.push(c["0,0"][3], c["2,0"][3], c["3,0"] ? c["3,0"][3] : "gone");
        return out;
    })()`);
    check(aline[1].startsWith("a:5") && aline[2].startsWith("a:11") && aline[3] === "a:9" && !/a:/.test(aline[4]) && !/a:/.test(aline[5]) && aline[6] === "gone",
        "blocks: a command's line moved +1 and removed where it was: " + JSON.stringify(aline));
    /* a key: the first note (C-4) becomes D-4, the others moved with it; ONE NOTE: every note F-4 */
    const keys = await evaluate(`(() => {
        const k = n => BK.grp("NOTE").querySelector('[data-n="' + n + '"]').dispatchEvent(new PointerEvent("pointerdown", { bubbles: true }));
        k(62); let c = BK.cells(); const out = [c["0,0"][0], c["2,0"][0], c["0,1"][0], c["1,0"][0]];
        BK.btn("NOTE", "ONE NOTE"); k(65); c = BK.cells(); out.push(c["0,0"][0], c["2,0"][0], c["0,1"][0], c["1,0"][0]);
        return out;
    })()`);
    check(keys.join() === "62,66,69,1,65,65,65,1", "blocks: a key moves the block to it; ONE NOTE writes it; the note off stays: " + keys.join());
    await shot("02-edited");
    /* saved: the records say it */
    const saved = await evaluate(`(() => { const t = ED.tabs.current(); t.saveBtn.click(); const q = ED.rec.unpackPattern(ED.app.st.R.find(i => i.id === BK.id).recs.map(r => r.payload)); return q.cells.get("2,0").note; })()`);
    check(saved === 65, "blocks: SAVE keeps the block's edits: " + saved);
};
