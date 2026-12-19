// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* XM export (specs/editor.md, Export: XM, S3M, MOD): the demo disk's songs as XM files read back by the module loader; the time
 * scaled; STOP's last row; the spare channels; a channel silenced by a note off, Kxx or ECx woken by its instrument;
 * modules given as arguments exported and imported back, both played by the firmware, their loudness compared. */
"use strict";
const fs = require("fs"), path = require("path");
const { ED, S, demo, check, done, ROOT } = require("./load.js");
const M = ED.model, R = ED.rec, K = R.KIND;

const W = 17640;                                    /* (400 ms windows) */
function play(module, recs, num, secs) {
    return new ED.Firmware(module).start(null).then(fw => {
        fw.mount(ED.flash.image(recs, fw.ex.web_fw_end()));
        fw.ex.ed_play_song(num, 0, 0);
        const out = new Float32Array(Math.floor(secs * 44100 / 1024) * 1024);
        for (let i = 0; i < out.length; i += 1024) {
            fw.ex.web_render(1024);
            const s = new Int32Array(fw.ex.memory.buffer, fw.ex.web_out(), 2048);
            for (let k = 0; k < 1024; k++) out[i + k] = (s[2 * k] + s[2 * k + 1]) / 2 / 8388608;
        }
        return out;
    });
}
function levels(a, b) {                             /* -> { mean, worst } |dB| over the windows the first sounds in */
    const db = (s, i) => { let e = 0; for (let k = i; k < i + W; k++) e += s[k] * s[k]; return 10 * Math.log10(e / W + 1e-12); };
    const d = [];
    for (let i = 0; i + W <= Math.min(a.length, b.length); i += W) { const x = db(a, i); if (x > -50) d.push(Math.abs(db(b, i) - x)); }
    return { mean: d.reduce((p, q) => p + q, 0) / (d.length || 1), worst: Math.max(0, ...d), n: d.length };
}
/* every note on a channel after a note off, Kxx or ECx there names its instrument */
function wokenRight(m) {
    let bad = 0;
    for (const p of m.patterns) {
        const dead = new Array(m.channels).fill(false);
        for (let r = 0; r < p.rows; r++) for (let c = 0; c < m.channels; c++) {
            const i = (r * m.channels + c) * 5, key = p.data[i], ins = p.data[i + 1], fx = p.data[i + 3], fp = p.data[i + 4];
            if (key > 0 && key < 97 && fx !== 0x03 && (p.data[i + 2] & 0xF0) !== 0xF0) { if (dead[c] && !ins) bad++; dead[c] = false; }
            if (ins) dead[c] = false;
            if (key === 97 || fx === 0x14 || (fx === 0x0E && fp >> 4 === 0xC)) dead[c] = true;
        }
    }
    return bad;
}

(async () => {
    /* ---- the formulas ---- */
    const t1 = ED.xm.scaleTime(400, 6), t2 = ED.xm.scaleTime(125, 6), t3 = ED.xm.scaleTime(20, 4);
    check(t1.bpm === 200 && t1.speed === 3 && t2.bpm === 125 && t2.speed === 6, "TEMPO 400 at 6 ticks: BPM 200 at speed 3; 125 stays");
    check(t3.bpm >= 32 && Math.abs(t3.bpm / t3.speed - 20 / 4) < 0.6, "TEMPO 20 at 4 ticks: a BPM in range keeping the row (" + t3.bpm + " at " + t3.speed + ")");
    const p0 = ED.xm.pitchOf(8363, 60, 128), p1 = ED.xm.pitchOf(44100, 72, 160);
    const back = (p, rate) => 60 - p.rel - p.fine / 128 + 12 * Math.log2(rate / 8363);
    check(p0.rel === 0 && p0.fine === 0, "8,363 Hz at C-4: relative note 0, finetune 0");
    check(Math.abs(back(p1, 44100) - (72 - 32 / 128)) < 1 / 128, "44.1 kHz, BASE NOTE C-5, TUNE +32: the pitch within 1/128 semitone");

    /* ---- the demo disk's songs ---- */
    const wasm = fs.readFileSync(path.join(ROOT, "build", "editor", "wasm", "ptfm.wasm"));
    const module = await WebAssembly.compile(wasm);
    const fw0 = await new ED.Firmware(module).start(null);
    M.setBuiltins(fw0.builtins());
    const L = M.fromRecords(S.parseData(demo()).files, { side: "L", src: "DEMO.PTFMDSK" }).items;
    const st = { L, R: [], base: [], fm1: {} };
    const byName = n => L.find(i => i.kind === K.SONG && M.nameOf(i, L) === n);
    let seen = 0;
    const exp = async (song, label) => {
        const r = await ED.xm.exportSong(st, "L", song, { wasm: module, progress: () => { seen++; } });
        const m = ED.ibxm.loadModule(r.bytes);
        check(m.channels === r.channels && r.channels % 2 === 0 && r.channels <= 32 && m.instruments.length - 1 === r.instruments.length && r.instruments.length <= 128,
            label + ": an XM the loader reads back (" + r.channels + " channels, " + r.instruments.length + " instruments, " + Math.round(r.bytes.length / 1024) + " KB)");
        check(wokenRight(m) === 0, label + ": every note after a note off, Kxx or ECx on its channel names its instrument");
        return { r, m };
    };
    {
        const { r, m } = await exp(byName("TRANCE LOOP"), "TRANCE LOOP");
        check(seen > 0 && r.instruments.some(x => x.kind === "render"), "its synth sounds rendered (" + seen + " renders reported)");
        check(m.sequenceLen === r.order.length && !r.counts.some(([k]) => /TAILS/.test(k)), "it loops; no tail cut: " + r.text.slice(0, 120));
    }
    {
        const song = L.find(i => i.kind === K.SONG && R.unpackSong(i.recs[0].payload).flags & R.SONG_STOP);
        const { r, m } = await exp(song, M.nameOf(song, L) + " (STOP)");
        const last = m.patterns[m.sequence[m.sequenceLen - 1]];
        const offs = Array.from({ length: m.channels }, (_, c) => last.data[c * 5]).every(k => k === 97);
        check(last.rows === 1 && offs && last.data[3] === 0x0B && last.data[4] === m.sequenceLen - 1 && r.restart === m.sequenceLen - 1,
            "STOP: a last row of note offs jumping to itself");
    }
    {
        const { r } = await exp(byName("PUNCH IN"), "PUNCH IN");
        const tracks = r.dry.ntr;
        check(r.channels > tracks && !r.counts.some(([k]) => /TAILS CUT: NO/.test(k)), "PUNCH IN: the tails on spare channels (" + tracks + " tracks, " + r.channels + " channels)");
        check(r.counts.some(([k]) => /PARAMETER/.test(k)) && /LEFT OUT/.test(r.text), "what XM has not is counted in the status line");
    }
    {   /* TEMPO 400: scaled */
        const it = byName("BREAKS LOOP"), s = R.unpackSong(it.recs[0].payload);
        s.tempo = 400;
        const fast = Object.assign({}, it, { recs: [{ sub: 0, ver: it.recs[0].ver, payload: R.packSong(s) }] });
        const r = await ED.xm.exportSong(st, "L", fast, { wasm: module });
        const m = ED.ibxm.loadModule(r.bytes), want = ED.xm.scaleTime(400, s.ticks);
        check(m.tempo === want.bpm && m.speed === want.speed && r.counts.some(([k]) => /TEMPO SCALED/.test(k)), "TEMPO 400: BPM " + m.tempo + " at speed " + m.speed + ", counted");
    }

    /* ---- songs made here: the demo disk's records and a few of their own ---- */
    const files = S.parseData(demo()).files;
    const V = k => R.VERSION[k];
    const patRecs = (num, tracks, rows, cells) => R.packPattern({ tracks, rows, step: 1, cells: new Map(cells.map(([r, t, c]) => [R.cellKey(r, t), Object.assign({ ins: -1, vol: -1, cmds: [] }, c)])) })
        .map((payload, sub) => ({ kind: K.PATTERN, num, sub, ver: V(K.PATTERN), payload }));
    const songRec = (num, name, positions, set) => {
        const s = Object.assign(R.newSong(name), { positions }, set || {});
        return { kind: K.SONG, num, sub: 0, ver: V(K.SONG), payload: R.packSong(s) };
    };
    /* (two sampler cartridges of 64 plain instruments each: the demo's first sample, the default envelope, nothing to render) */
    const a0 = files.find(r => r.kind === K.SAMPLER && r.num === 0xA0), s0 = R.unpackSampler(a0.payload, a0.ver).instruments[0];
    const plain = Object.assign({}, s0, { env: { r1: 99, r2: 99, r3: 99, r4: 99, l1: 99, l2: 99, l3: 99, l4: 0 } });
    const carts = [0x10, 0x11].map(num => ({ kind: K.SAMPLER, num, sub: 0, ver: V(K.SAMPLER),
        payload: R.packSampler({ name: "XMT " + num.toString(16), instruments: Array.from({ length: 64 }, (_, i) => Object.assign({}, plain, { name: "P" + num.toString(16) + "-" + i })) }) }));
    const SMP = i => ((0x10 + (i >> 6)) << 8) | (i & 63);
    const made = async (extra, name) => {
        const items = M.fromRecords(files.concat(carts, extra), { side: "L", src: "XMT" }).items;
        const song = items.find(i => i.kind === K.SONG && M.nameOf(i, items) === name);
        const r = await ED.xm.exportSong({ L: items, R: [], base: [], fm1: {} }, "L", song, { wasm: module });
        return { r, m: ED.ibxm.loadModule(r.bytes), n: k => (r.counts.find(([w]) => w === T[k]) || [0, 0])[1] };
    };
    const T = ED.xm.T;
    const vc = (m, pos, row, ch) => { const p = m.patterns[m.sequence[pos]]; return p.data[(row * m.channels + ch) * 5 + 2]; };
    {   /* a TB-303 line of slides: each slide's speed from the note before it */
        const { m } = await made([songRec(0x00, "XMT SLIDES", [0x00]), ...patRecs(0x00, 1, 4, [
            [0, 0, { note: 48, ins: 0xFA00, vol: 127, cmds: [[0xC1, 0]] }], [1, 0, { note: 52, ins: 0xFA00, vol: 127, cmds: [[0xC1, 0]] }],
            [2, 0, { note: 54, ins: 0xFA00, vol: 127 }]])], "XMT SLIDES");
        check(vc(m, 0, 1, 0) === 0xF4 && vc(m, 0, 2, 0) === 0xF2, "TB-303 slides C-3, E-3, F#3: M4 then M2 (" + vc(m, 0, 1, 0).toString(16) + ", " + vc(m, 0, 2, 0).toString(16) + ")");
    }
    {   /* an edited built-in: rendered as edited */
        const b = M.builtins.find(x => x.kind === K.DX7 && x.num === 0xF0), c = R.unpackCart(K.DX7, b.payload);
        c.slots[0] = c.slots[1];
        const edit = { kind: K.DX7, num: 0xF0, sub: 0, ver: b.ver, payload: R.packCart(K.DX7, c) };
        const one = slot => [songRec(0x00, "XMT EDIT", [0x00]), ...patRecs(0x00, 1, 1, [[0, 0, { note: 60, ins: 0xF000 | slot, vol: 127 }]])];
        const stock0 = (await made(one(0), "XMT EDIT")).r.bytes, stock1 = (await made(one(1), "XMT EDIT")).r.bytes;
        const edited = (await made(one(0).concat([edit]), "XMT EDIT")).r.bytes;
        const same = (x, y) => x.length === y.length && x.every((v, i) => v === y[i]);
        check(!same(stock0, stock1) && same(edited, stock1), "a built-in DX7 edited (its voice 0 made voice 1): exported as edited");
    }
    {   /* 32 channels taken: the faded note cut for want of a channel gets no fade */
        const cells = [];
        for (let t = 0; t < 16; t++) for (const r of [0, 1]) cells.push([r, t, { note: 60, ins: SMP(t), vol: 127, cmds: [[0xD5, 0]] }]);
        cells.push([2, 0, { note: 62, ins: SMP(0), vol: 127, cmds: [[0xD7, 8]] }], [3, 0, { note: 64, ins: SMP(0), vol: 127 }]);
        const { m, n } = await made([songRec(0x00, "XMT FULL", [0x00]), ...patRecs(0x00, 16, 8, cells)], "XMT FULL");
        const p = m.patterns[m.sequence[0]];
        let slides = 0;
        for (let r = 3; r < 8; r++) for (let ch = 0; ch < m.channels; ch++) if (p.data[(r * m.channels + ch) * 5 + 3] === 0x0A) slides++;
        check(m.channels === 32 && n("TAILS") >= 2 && slides === 0, "32 channels full: the tails cut, counted (" + n("TAILS") + "), no fade on the cut note's channel (" + slides + " slides)");
    }
    {   /* a slid volume kept by a bare note; an old note's fade never taken for the track's volume */
        const bare = { note: 64 };
        let { m } = await made([songRec(0x00, "XMT SLID", [0x00]), ...patRecs(0x00, 1, 16, [[0, 0, { note: 60, ins: SMP(0), vol: 127 }],
            ...[1, 2, 3, 4, 5, 6, 7, 8].map(r => [r, 0, { cmds: [[0x0A, 0x0F]] }]), [9, 0, bare]])], "XMT SLID");
        const cell = (r, ch) => m.patterns[m.sequence[0]].data.slice((r * m.channels + ch) * 5, (r * m.channels + ch) * 5 + 5);
        const c9 = cell(9, 0);
        check(c9[0] === 64 - 11 && !c9[1] && !c9[2], "a bare note after a volume slide: no instrument, no volume (the slid one kept, as in PT/FM)");
        ({ m } = await made([songRec(0x00, "XMT FADES", [0x00]), ...patRecs(0x00, 1, 8, [0, 1, 2, 3].map(r => [r, 0, { note: 60 + r, ins: SMP(0), vol: 127, cmds: [[0xD7, 8]] }])
            .concat([[4, 0, bare]]))], "XMT FADES"));
        let heard = true;
        for (const r of [3, 4]) {
            let found = false;
            for (let ch = 0; ch < m.channels; ch++) { const c = cell(r, ch); if (c[0] && c[0] < 97) { found = true; if (!c[1] && !(c[2] >= 0x10 && c[2] <= 0x50)) heard = false; } }
            if (!found) heard = false;
        }
        check(heard, "notes coming back to a channel an old note faded on: their volume written (not left faded)");
    }
    {   /* Kxx at a scaled tempo: within the row XM plays */
        const { m } = await made([songRec(0x00, "XMT FAST", [0x00], { tempo: 400 }), ...patRecs(0x00, 1, 2, [[0, 0, { note: 60, ins: SMP(0), vol: 127, cmds: [[0x14, 5]] }]])], "XMT FAST");
        const d = m.patterns[m.sequence[0]].data;
        check(m.speed === 3 && d[3] === 0x14 && d[4] === 2, "TEMPO 400: K05 at speed 6 becomes K02 at speed 3, the row's last tick (" + d[4] + ")");
    }
    {   /* past 128 instruments: the DX7's bands merged first; then the rendered ones played least left out, the samplers kept */
        const smp = k => Array.from({ length: k }, (_, i) => [i & 63, 0, { note: 60, ins: SMP(i), vol: 127 }]);
        const pats = (k, more) => { const s = smp(k); return [...patRecs(0x00, 2, 64, s.slice(0, 64).concat(more)), ...patRecs(0x01, 1, 64, s.slice(64))]; };
        const bands = [0x20, 0x40, 0x60, 0x7F].map((v, i) => [i, 1, { note: 60, ins: 0xF002, vol: v }]);
        let x = await made([songRec(0x00, "XMT MANY", [0x00, 0x01]), ...pats(125, bands)], "XMT MANY");
        check(x.r.instruments.length === 128 && x.n("MERGED") === 1 && !x.n("INS") && x.r.instruments.filter(i => i.kind === "samp").length === 125,
            "125 samplers and a DX7 in 4 bands: a band merged, 128 instruments, every sampler kept");
        const drop = [[0, 1, { note: 60, ins: 0xF003, vol: 127 }], [1, 1, { note: 60, ins: 0xF003, vol: 127 }], [2, 1, { note: 60, ins: 0xF003, vol: 127 }],
            [3, 1, { note: 60, ins: 0xF004, vol: 127 }], [4, 1, { note: 60, ins: 0xF005, vol: 127 }], [5, 1, { note: 60, ins: 0xF005, vol: 127 }]];
        x = await made([songRec(0x00, "XMT MANY", [0x00, 0x01]), ...pats(127, drop)], "XMT MANY");
        const kept = x.r.instruments.filter(i => i.kind === "render");
        check(x.r.instruments.length === 128 && x.n("INS") === 2 && x.r.instruments.filter(i => i.kind === "samp").length === 127 && kept.length === 1 && kept[0].I.slot === 3,
            "127 samplers and 3 DX7 voices played 3, 1 and 2 times: the two played least left out, counted");
    }
    {   /* past 256 patterns: the order cut where they end, a STOP's last row kept */
        const recs = [...patRecs(0x00, 1, 128, [])], pos = [];
        for (let j = 0; j < 128; j++) {
            recs.push(...patRecs(0x01 + j, 1, 1, [[0, 0, { note: 12 + (j & 63), ins: SMP(0), vol: j < 64 ? 127 : 64, cmds: [[0x0D, j]] }]]));
            pos.push(0x01 + j, 0x00);
        }
        const { m, n } = await made([songRec(0x00, "XMT LONG", pos, { flags: R.SONG_STOP | R.SONG_LINEAR }), ...recs], "XMT LONG");
        let inside = true;
        for (let i = 0; i < m.sequenceLen; i++) if (m.sequence[i] >= m.patterns.length) inside = false;
        const last = m.patterns[m.sequence[m.sequenceLen - 1]];
        check(m.sequenceLen <= 256 && m.patterns.length <= 256 && inside && n("ORDER") + n("PATS") > 0 && last.rows === 1 && last.data[0] === 97 && last.data[3] === 0x0B && last.data[4] === m.sequenceLen - 1,
            "256 positions of 256 stretches and STOP: " + m.sequenceLen + " positions, " + m.patterns.length + " patterns, every one written, the STOP row last, the cut counted");
    }

    /* ---- modules given as arguments: exported, imported back, both played ---- */
    for (const f of process.argv.slice(2)) {
        const name = path.basename(f), bytes = new Uint8Array(fs.readFileSync(f));
        const r1 = ED.conv.module(bytes, name);
        const items = (await ED.drops.convert(name, bytes)).items;
        const x = await ED.xm.exportSong({ L: items, R: [], base: [], fm1: {} }, "L", items.find(o => o.kind === K.SONG), { wasm: module });
        const r2 = ED.conv.module(x.bytes, name + ".xm");
        let a, b;
        try {
            a = await play(module, r1.recs, r1.recs.find(q => q.kind === K.SONG).num, 30);
            b = await play(module, r2.recs, r2.recs.find(q => q.kind === K.SONG).num, 30);
        } catch (e) { check(/fit/.test(e.message), name + ": more than an FM-1 holds, not played (" + e.message + ")"); continue; }
        const l = levels(a, b);
        check(l.n > 20 && l.mean < 0.5 && l.worst < 2, name + ": exported and imported back, 30 s played: loudness within " + l.mean.toFixed(2) + " dB (worst " + l.worst.toFixed(2) + ")");
    }
    done("xm");
})().catch(e => { console.error(e); process.exit(1); });
