/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* Sounds dropped with instruments of their own (specs/editor.md, Drops and conversions: Sounds): one question for a drop
 * of several; MAKE INSTRUMENTS puts one each in the sampler IMPORTED with the file's loop, one step of UNDO; Esc leaves
 * samples alone; the next drop uses the same IMPORTED; a sample's DELETE takes its instrument, the sampler staying. */
const fs = require("fs"), path = require("path");
module.exports = async api => {
    const { evaluate, check, shot, until, sleep } = api;
    const dir = path.join(api.ROOT, "build", "editor", "page");
    const plain = fs.readFileSync(api.sound());
    /* the sine with a smpl chunk: note 69, a loop of 10 waves (501 frames) from 1000 */
    const smpl = Buffer.alloc(8 + 60);
    smpl.write("smpl", 0); smpl.writeUInt32LE(60, 4); smpl.writeUInt32LE(69, 8 + 12); smpl.writeUInt32LE(1, 8 + 28);
    smpl.writeUInt32LE(1000, 8 + 44); smpl.writeUInt32LE(1500, 8 + 48);
    const looped = path.join(dir, "looped.wav"), flat = path.join(dir, "flat.wav");
    fs.writeFileSync(looped, Buffer.concat([plain, smpl]));
    fs.writeFileSync(flat, plain);
    const title = () => evaluate(`(() => { const d = document.querySelector("#dlg"); return d && !d.hidden && d.querySelector("h3") ? d.querySelector("h3").textContent : null; })()`);
    const asked = t => until(`(() => { const d = document.querySelector("#dlg"); return !!d && !d.hidden && !!d.querySelector("h3") && d.querySelector("h3").textContent === ${JSON.stringify(t)}; })()`, 20);
    const state = () => evaluate(`(() => { const K = ED.rec.KIND, L = ED.app.st.L; return { samples: L.filter(i => i.kind === K.SAMPLE).length,
        samplers: L.filter(i => i.kind === K.SAMPLER).map(i => { const c = ED.rec.unpackSampler(i.recs[0].payload);
            return { name: c.name, insts: c.instruments.map(s => s && [s.name, s.loop, s.loop_end - s.loop_start, s.base_note]) }; }) }; })()`);

    await api.fresh();
    await api.drop([looped, flat]);
    check(await asked("MAKE AN INSTRUMENT FOR EACH OF THE 2 SAMPLES?"), "imported: two sounds dropped, one question: " + await title());
    check(/1 OF THEM WITH THE FILE'S LOOP/.test(await api.dialog()) && (await state()).samples === 0, "imported: it says how many bring a loop, nothing added yet: " + await api.dialog());
    await shot("01-question");
    await api.button("MAKE INSTRUMENTS");
    await until("ED.app.st.L.length === 3", 10);
    let s = await state();
    const a = s.samplers[0] && s.samplers[0].insts;
    check(s.samples === 2 && s.samplers.length === 1 && s.samplers[0].name === "IMPORTED" && a.length === 2 && a[0][0] === "LOOPED" && a[0][1] === 1 && a[0][3] === 69 && a[1][1] === 0,
        "imported: the sampler IMPORTED, an instrument each, the loop and the note kept: " + JSON.stringify(s));
    check(/2 INSTRUMENTS IN IMPORTED/.test(await api.status()) && !await title(), "imported: the status line says so, no second question: " + await api.status());
    await shot("02-added");

    /* Esc: samples only; the next drop fills the same sampler */
    await api.drop([flat]);
    await asked("MAKE AN INSTRUMENT FOR THE SAMPLE?");
    await evaluate(`document.querySelector("#dlg .btn.primary").dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true })); 1`);
    await until("ED.app.st.L.length === 4", 10);
    s = await state();
    check(s.samples === 3 && s.samplers.length === 1 && s.samplers[0].insts.length === 2, "imported: Esc: the sample alone");
    await api.drop([looped]);
    await asked("MAKE AN INSTRUMENT FOR THE SAMPLE?");
    await api.button("MAKE AN INSTRUMENT");
    await until("ED.app.st.L.length === 5", 10);
    s = await state();
    check(s.samplers.length === 1 && s.samplers[0].insts.length === 3, "imported: the next drop in the same IMPORTED: " + JSON.stringify(s.samplers));
    await evaluate("ED.app.undo(); 1");
    s = await state();
    check(s.samples === 3 && s.samplers[0].insts.length === 2, "imported: one step of UNDO takes back the sample and its instrument");

    /* the first sample deleted: its instrument with it */
    await evaluate(`(() => { const it = ED.app.st.L.find(i => i.kind === ED.rec.KIND.SAMPLE && ED.model.nameOf(i, ED.app.st.L) === "LOOPED"); ED.files.selectIds("L", [it.id]);
        const l = document.querySelector('.panel[data-side=L] [data-id="' + it.id + '"]'); l.dispatchEvent(new KeyboardEvent("keydown", { key: "Delete", bubbles: true })); return 1; })()`);
    await sleep(200);
    check(/1 INSTRUMENT IN 1 SAMPLER USES IT/.test(await api.dialog()), "imported: DELETE says its instrument goes too: " + await api.dialog());
    await shot("03-delete");
    await api.button("DELETE");
    await sleep(200);
    s = await state();
    check(s.samples === 2 && s.samplers.length === 1 && s.samplers[0].insts.filter(Boolean).length === 1, "imported: the sample and its instrument gone, IMPORTED stays: " + JSON.stringify(s));
};
