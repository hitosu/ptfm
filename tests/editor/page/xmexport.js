/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* EXPORT on the SONG tab (specs/editor.md, Export: XM, S3M, MOD): a demo loop's tab, the button counting its renders,
 * the file offered in each format (known by its header), the status line saying its name and size, the button back,
 * and the format picked last kept by the page. */
module.exports = async api => {
    const { evaluate, check, shot, sleep, until } = api;
    await api.fresh();
    await evaluate("localStorage.removeItem('ptfm-editor-export-format'); 1");
    await api.demo();
    const open = () => evaluate(`(() => {
        window.__xm = null;
        ED.util.saveFile = (bytes, name, mime) => { window.__xm = { name, mime, n: bytes.length,
            head: String.fromCharCode(...bytes.slice(0, 17)), scrm: String.fromCharCode(...bytes.slice(44, 48)),
            tag: String.fromCharCode(...bytes.slice(1080, 1084)) }; };
        const L = ED.app.st.L, song = L.find(i => i.kind === ED.rec.KIND.SONG && ED.model.nameOf(i, L) === "TECHNO LOOP");
        ED.tabs.open(song); return 1; })()`);
    await open();
    await sleep(300);
    const btn = "[...document.querySelectorAll('button')].find(b => /^EXPORT$|^RENDERING/.test(b.textContent))";
    const pick = `${btn}.parentNode.querySelector('select')`;
    check(await evaluate(`!!${btn} && ${pick}.value === "xm"`), "xm: the SONG tab has EXPORT, XM picked at first");
    await evaluate(`${btn}.click(); 1`);
    let counted = "";
    for (let i = 0; i < 100 && !counted; i++) { await sleep(50); counted = await evaluate(`(${btn} || {}).textContent || ""`); if (!/^RENDERING \d+ \/ \d+$/.test(counted)) counted = ""; }
    check(!!counted, "xm: the button counts the renders: " + counted);
    await shot("01-rendering");
    await until("!!window.__xm", 60);
    let f = await evaluate("window.__xm");
    check(f && f.name === "TECHNO LOOP.xm" && f.head === "Extended Module: " && f.n > 10000, "xm: the file offered: " + JSON.stringify(f));
    let st = await evaluate("(document.querySelector('#status .smsg') || {}).textContent || ''");
    check(/^EXPORTED: TECHNO LOOP\.xm, \d+ KB/.test(st), "xm: the status line: " + st);
    check(await evaluate(`${btn}.textContent === "EXPORT" && !${btn}.disabled`), "xm: the button back");
    await shot("02-done");
    /* S3M, then MOD */
    for (const [fmt, ok] of [["s3m", g => g.scrm === "SCRM"], ["mod", g => /^(M\.K\.|M!K!|\dCHN|\d\dCH)$/.test(g.tag)]]) {
        await evaluate(`(() => { window.__xm = null; const s = ${pick}; s.value = "${fmt}"; s.dispatchEvent(new Event("change")); ${btn}.click(); return 1; })()`);
        await until("!!window.__xm", 60);
        f = await evaluate("window.__xm");
        check(f && f.name === "TECHNO LOOP." + fmt && ok(f) && f.mime === "audio/" + fmt, fmt + ": the file offered: " + JSON.stringify(f));
        st = await evaluate("(document.querySelector('#status .smsg') || {}).textContent || ''");
        check(new RegExp("^EXPORTED: TECHNO LOOP\\." + fmt + ", \\d+ KB").test(st), fmt + ": the status line: " + st.slice(0, 160));
    }
    await shot("03-mod");
    /* the format kept: the page opened again shows MOD picked */
    await api.fresh();
    await api.demo();
    await open();
    await sleep(300);
    check(await evaluate(`${pick}.value`) === "mod", "the format picked last is kept by the page");
};
