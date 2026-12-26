/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* A sampler instrument's points up close (specs/editor.md, The tabs: The points up close): a view a point and THE SEAM,
 * a point set by a drag in its view and by the steps, SNAP TO ZERO for the views and the sliders and kept by the browser,
 * the zoom, LOOP OFF leaving START and END, the tab's UNDO, SAVE. */
const fs = require("fs"), path = require("path");
module.exports = async api => {
    const { evaluate, check, shot, until, sleep } = api;
    const file = path.join(api.ROOT, "build", "editor", "page", "points.wav");
    const smpl = Buffer.alloc(8 + 60);
    smpl.write("smpl", 0); smpl.writeUInt32LE(60, 4); smpl.writeUInt32LE(69, 8 + 12); smpl.writeUInt32LE(1, 8 + 28);
    smpl.writeUInt32LE(1010, 8 + 44); smpl.writeUInt32LE(3000, 8 + 48);
    fs.writeFileSync(file, Buffer.concat([fs.readFileSync(api.sound()), smpl]));
    await api.fresh();
    await evaluate("localStorage.removeItem('ptfm-editor-snap-zero'); 1");
    await api.drop([file]);
    await until("!document.querySelector('#dlg').hidden", 20);
    await api.button("MAKE AN INSTRUMENT");
    await until("ED.app.st.L.length === 2", 10);
    await evaluate("ED.tabs.open(ED.app.st.L.find(i => i.kind === ED.rec.KIND.SAMPLER)); 1");
    await sleep(600);
    const tab = "ED.tabs.current()";
    const inst = () => evaluate(`(() => { const s = ED.rec.unpackSampler(${tab}.draft.recs[0].payload).instruments[0]; return { start: s.start, end: s.end, ls: s.loop_start, le: s.loop_end, loop: s.loop, undo: ${tab}.undo.length }; })()`);
    const crosses = v => evaluate(`ED.points.crossing(ED.points.wave(ED.app.st.L.find(i => i.kind === ED.rec.KIND.SAMPLE)), ${v})`);
    const names = () => evaluate(`[...${tab}.body.querySelectorAll(".ptfig canvas")].map(c => c.getAttribute("aria-label")).join()`);
    const press = l => evaluate(`(() => { const b = ${tab}.body.querySelector('.card button[aria-label="${l}"]'); b.click(); return 1; })()`);
    const snapBtn = () => evaluate(`[...${tab}.body.querySelectorAll("button")].find(b => /^SNAP TO ZERO/.test(b.textContent)).textContent`);
    /* a drag in a view from its middle, by a part of its width */
    const drag = (l, by) => evaluate(`(() => { const c = ${tab}.body.querySelector('canvas[aria-label="${l} UP CLOSE"]'); c.scrollIntoView({ block: "center" });
        const r = c.getBoundingClientRect(), y = r.top + 20, at = f => ({ bubbles: true, pointerId: 1, button: 0, clientX: r.left + r.width * (0.5 + f), clientY: y });
        c.setPointerCapture = () => {};
        c.dispatchEvent(new PointerEvent("pointerdown", at(0))); c.dispatchEvent(new PointerEvent("pointermove", at(${by} / 2)));
        c.dispatchEvent(new PointerEvent("pointermove", at(${by}))); c.dispatchEvent(new PointerEvent("pointerup", at(${by}))); return 1; })()`);
    const slide = (l, v) => evaluate(`(() => { const i = ${tab}.body.querySelector('input[aria-label="${l}"]'); i.value = ${v}; i.dispatchEvent(new Event("input")); i.dispatchEvent(new Event("change")); return 1; })()`);

    check(await names() === "START UP CLOSE,END UP CLOSE,LOOP START UP CLOSE,LOOP END UP CLOSE,THE SEAM", "points: a view a point, and THE SEAM: " + await names());
    const cards = await evaluate(`[...${tab}.body.querySelectorAll(".slotpage > .card h4")].map(c => c.textContent).slice(0, 3).join()`);
    check(cards === "INSTRUMENT 00,THE POINTS UP CLOSE,THE SAMPLE INSTRUMENT", "points: the views under the name and level: " + cards);
    check(await snapBtn() === "SNAP TO ZERO: OFF", "points: SNAP TO ZERO is OFF at first");
    await shot("01-off");
    const a = await inst();
    await drag("LOOP START", 0.25); await sleep(150);
    const b = await inst();
    check(b.ls === a.ls + 64 && b.le === a.le && b.undo === a.undo + 1, "points: a drag a quarter of a view of 256 moves LOOP START 64 samples, one step of UNDO: " + JSON.stringify([a, b]));
    await press("LOOP START BACK"); await sleep(100);
    check((await inst()).ls === b.ls - 1, "points: a step is one sample");
    await press("ZOOM IN");
    await drag("LOOP START", 0.25); await sleep(150);
    check((await inst()).ls === b.ls - 1 + 16, "points: zoomed in to 64 the same drag is 16");
    await press("ZOOM OUT");

    await evaluate(`[...${tab}.body.querySelectorAll("button")].find(b => /^SNAP TO ZERO/.test(b.textContent)).click(); 1`);
    const c = await inst();
    check(await snapBtn() === "SNAP TO ZERO: ON" && c.ls === b.ls + 15, "points: SNAP TO ZERO ON moves nothing by itself");
    await drag("LOOP START", 0.1); await sleep(150);
    await slide("LOOP END", a.le - 37); await sleep(150);
    let d = await inst();
    check(await crosses(d.ls) && await crosses(d.le) && d.ls !== c.ls, "points: with it a drag and a slider both land on zero crossings: " + JSON.stringify(d));
    const seam = await evaluate(`(() => { const s = ED.rec.unpackSampler(${tab}.draft.recs[0].payload).instruments[0], x = ED.points.wave(ED.app.st.L.find(i => i.kind === ED.rec.KIND.SAMPLE)), g = ED.points.seam(x, s);
        let own = 0; for (let i = 1; i < x.length; i++) own = Math.max(own, Math.abs(x[i] - x[i - 1])); return [Math.abs(g(0) - g(-1)), own]; })()`);
    check(seam[0] <= seam[1] * 1.05, "points: the seam then has no step bigger than the wave's own: " + seam.join(" / "));
    await press("LOOP START ON"); await sleep(100);
    const e = await inst();
    check(e.ls > d.ls && await crosses(e.ls), "points: a step goes to the next crossing: " + d.ls + " -> " + e.ls);
    await slide("END", a.end); await sleep(100);
    check((await inst()).end === a.end, "points: the sample's end stays reachable");
    await shot("02-snap");

    await evaluate(`[...${tab}.el.querySelectorAll("button")].find(b => b.textContent === "UNDO").click(); 1`); await sleep(150);
    check((await inst()).ls === d.ls, "points: the tab's UNDO takes a step back");
    await slide("LOOP", 0); await sleep(150);
    check(await names() === "START UP CLOSE,END UP CLOSE", "points: LOOP OFF leaves START and END: " + await names());
    await slide("LOOP", 1); await sleep(150);
    await evaluate(`${tab}.saveBtn.click(); 1`); await sleep(200);
    const saved = await evaluate(`ED.rec.unpackSampler(ED.app.st.L.find(i => i.kind === ED.rec.KIND.SAMPLER).recs[0].payload).instruments[0].loop_start`);
    check(saved === d.ls, "points: SAVE keeps them");
    check(await evaluate("localStorage.getItem('ptfm-editor-snap-zero')") === "1", "points: the browser keeps SNAP TO ZERO");
    await evaluate("localStorage.removeItem('ptfm-editor-snap-zero'); 1");
};
