/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* EXPORT XM on the SONG tab (specs/editor.md, XM export): a demo loop's tab, the button counting its renders, the file
 * offered (an XM by its header), the status line saying its name and size, the button back. */
module.exports = async api => {
    const { evaluate, check, shot, sleep, until } = api;
    await api.fresh();
    await api.demo();
    await evaluate(`(() => {
        window.__xm = null;
        ED.util.saveFile = (bytes, name) => { window.__xm = { name, n: bytes.length, head: String.fromCharCode(...bytes.slice(0, 17)) }; };
        const L = ED.app.st.L, song = L.find(i => i.kind === ED.rec.KIND.SONG && ED.model.nameOf(i, L) === "TECHNO LOOP");
        ED.tabs.open(song); return 1; })()`);
    await sleep(300);
    const btn = "[...document.querySelectorAll('button')].find(b => /^EXPORT XM$|^RENDERING/.test(b.textContent))";
    check(await evaluate(`!!${btn}`), "xm: the SONG tab has EXPORT XM");
    await evaluate(`${btn}.click(); 1`);
    let counted = "";
    for (let i = 0; i < 100 && !counted; i++) { await sleep(50); counted = await evaluate(`(${btn} || {}).textContent || ""`); if (!/^RENDERING \d+ \/ \d+$/.test(counted)) counted = ""; }
    check(!!counted, "xm: the button counts the renders: " + counted);
    await shot("01-rendering");
    await until("!!window.__xm", 60);
    const f = await evaluate("window.__xm");
    check(f && f.name === "TECHNO LOOP.xm" && f.head === "Extended Module: " && f.n > 10000, "xm: the file offered: " + JSON.stringify(f));
    const st = await evaluate("(document.querySelector('#status .smsg') || {}).textContent || ''");
    check(/^EXPORTED: TECHNO LOOP\.xm, \d+ KB/.test(st), "xm: the status line: " + st);
    check(await evaluate(`${btn}.textContent === "EXPORT XM" && !${btn}.disabled`), "xm: the button back");
    await shot("02-done");
};
