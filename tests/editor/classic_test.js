// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Vasily Kazantsev
/* S3M and MOD export (specs/editor.md, Export: XM, S3M, MOD): every file written read by a strict reader of this
 * test's own, byte by byte, for what the classic trackers need and the lenient loader lets through; the demo disk's
 * songs in both formats, read back and played by the firmware against PT/FM's own render; the pitch of every note
 * worked out from the file; a note's end as a fade; MOD's one effect; the pans; the budget; modules given as
 * arguments exported to their own format, read back (a MOD's samples byte for byte) and played. */
"use strict";
const fs = require("fs"), path = require("path");
const { ED, S, demo, check, done, ROOT } = require("./load.js");
const M = ED.model, R = ED.rec, K = R.KIND;

/* the periods of C-1 to B-3 (MIDI 48 to 83), ProTracker's finetune 0 */
const MOD_PER = [856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453, 428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113];

/* ---- the strict readers: -> { bad: [what is wrong], ... } ---- */
function readS3m(b) {
    const bad = [], u16 = o => b[o] | b[o + 1] << 8, u32 = o => (u16(o) | u16(o + 2) << 16) >>> 0;
    const str = (o, n) => String.fromCharCode(...b.slice(o, o + n));
    if (b[28] !== 0x1A || b[29] !== 16) bad.push("not an S3M module");
    if (str(44, 4) !== "SCRM") bad.push("no SCRM");
    const ordnum = u16(32), insnum = u16(34), patnum = u16(36), flags = u16(38);
    if (u16(40) !== 0x1320) bad.push("version " + u16(40).toString(16));
    if (u16(42) !== 2) bad.push("samples not unsigned");
    if (flags & ~0x40) bad.push("flags " + flags.toString(16));
    if (ordnum & 1) bad.push("an odd order count");
    if (!(b[51] & 0x80)) bad.push("the stereo bit off");
    if (b[53] !== 0xFC) bad.push("no pan table");
    if (b[50] < 33) bad.push("tempo " + b[50]);
    if (!b[49]) bad.push("speed 0");
    if (patnum > 100) bad.push(patnum + " patterns");
    if (insnum > 99) bad.push(insnum + " instruments");
    const on = [];
    for (let c = 0; c < 32; c++) { const v = b[64 + c]; if (v === 0xFF) continue; if (v >= 16) bad.push("channel " + c + " value " + v); on.push(c); }
    const order = Array.from(b.slice(96, 96 + ordnum));
    let ended = false, played = 0;
    for (const o of order) {
        if (o === 255) ended = true;
        else if (ended) bad.push("an order entry after its end mark");
        else if (o === 254) continue;
        else if (o >= patnum) bad.push("order entry " + o); else played++;
    }
    if (played > 256) bad.push(played + " positions");
    const pp = 96 + ordnum, panAt = pp + 2 * insnum + 2 * patnum;
    const pans = on.map(c => { const v = b[panAt + c]; if ((v & 0x30) !== 0x20) bad.push("channel " + c + " pan " + v.toString(16)); return v & 15; });
    const ins = [];
    for (let i = 0; i < insnum; i++) {
        const o = u16(pp + 2 * i) * 16;
        if (!o || o + 80 > b.length) { bad.push("instrument " + i + "'s pointer"); ins.push(null); continue; }
        if (b[o] !== 1 || str(o + 76, 4) !== "SCRS") { bad.push("instrument " + i + "'s header"); ins.push(null); continue; }
        const seg = (b[o + 13] << 16 | u16(o + 14)) * 16, len = u32(o + 16), ls = u32(o + 20), le = u32(o + 24), fl = b[o + 31], c2 = u32(o + 32);
        const w = fl & 4 ? 2 : 1;
        if (seg + len * w > b.length) bad.push("sample " + i + " past the file's end");
        if (!c2 || c2 >= 65536) bad.push("sample " + i + "'s C2SPD " + c2);
        if (b[o + 28] > 64) bad.push("sample " + i + "'s volume " + b[o + 28]);
        if (b[o + 30]) bad.push("sample " + i + " packed");
        if (fl & ~5) bad.push("sample " + i + "'s flags " + fl);
        if (fl & 1 && !(ls < le && le <= len)) bad.push("sample " + i + "'s loop " + ls + "-" + le + " of " + len);
        const data = w === 2 ? Int16Array.from({ length: len }, (_, k) => u16(seg + 2 * k) - 32768) : Int8Array.from(b.slice(seg, seg + len), v => v - 128);
        ins.push({ c2, len, ls, le, loop: !!(fl & 1), vol: b[o + 28], data });
    }
    const pats = [];
    const memFx = new Set([4, 5, 6, 7, 8, 9, 10, 11, 12, 15, 17, 18, 21]);     /* D E F G H I J K L O Q R U: 00 is their memory */
    for (let p = 0; p < patnum; p++) {
        const o = u16(pp + 2 * insnum + 2 * p) * 16;
        if (!o) { pats.push(null); continue; }
        if (o >= 1 << 20) bad.push("pattern " + p + " past a megabyte");
        let k = o + 2;
        const rows = [];
        for (let r = 0; r < 64; r++) {
            const row = new Map();
            for (;;) {
                if (k >= b.length) { bad.push("pattern " + p + " past the file's end"); break; }
                const f = b[k++];
                if (!f) break;
                const c = f & 31, cell = {};
                if (f & 32) { cell.note = b[k++]; cell.ins = b[k++]; }
                if (f & 64) cell.vol = b[k++];
                if (f & 128) { cell.fx = b[k++]; cell.fp = b[k++]; }
                if (!on.includes(c)) bad.push("a cell on channel " + c + ", switched off");
                if (cell.note != null && cell.note < 254 && ((cell.note & 15) > 11 || cell.note >> 4 > 9)) bad.push("note " + cell.note.toString(16));
                if (cell.ins > insnum) bad.push("instrument " + cell.ins);
                if (cell.vol != null && cell.vol > 64) bad.push("volume " + cell.vol);
                if (cell.fx != null && (cell.fx < 1 || cell.fx > 26)) bad.push("effect " + cell.fx);
                if (cell.fx != null && memFx.has(cell.fx) && !cell.fp) bad.push("effect " + String.fromCharCode(64 + cell.fx) + "00 left to memory");
                if (cell.fx === 19 && (cell.fp === 0xC0 || cell.fp >> 4 === 2)) bad.push("S" + cell.fp.toString(16) + " (SC0 ignored by Scream Tracker 3; S2x resets C2SPD)");
                row.set(c, cell);
            }
            rows.push(row);
        }
        if (k - o !== u16(o)) bad.push("pattern " + p + "'s length " + u16(o) + ", read " + (k - o));
        pats.push(rows);
    }
    return { bad, order: order.filter(o => o < 254), on, pans, ins, pats, flags, speed: b[49], tempo: b[50] };
}
function readMod(b) {
    const bad = [], u16 = o => b[o] << 8 | b[o + 1];
    const tag = String.fromCharCode(...b.slice(1080, 1084));
    const nch = tag === "M.K." || tag === "M!K!" ? 4 : /^\dCHN$/.test(tag) ? +tag[0] : /^\d\dCH$/.test(tag) ? +tag.slice(0, 2) : 0;
    if (!nch) bad.push("tag " + tag);
    const len = b[950], restart = b[951], order = Array.from(b.slice(952, 952 + len));
    if (!len || len > 127) bad.push(len + " positions");
    if (restart >= len) bad.push("restart " + restart + " of " + len);
    for (let i = len; i < 128; i++) if (b[952 + i]) bad.push("order table entry " + i + " not 0");
    const npat = Math.max(...b.slice(952, 1080)) + 1;
    if (npat > 128) bad.push(npat + " patterns");
    if (tag === "M.K." && npat > 64) bad.push("M.K. with " + npat + " patterns");
    const smp = [];
    let at = 1084 + npat * 64 * nch * 4;
    for (let i = 0; i < 31; i++) {
        const h = 20 + 30 * i, n = u16(h + 22) * 2, ft = b[h + 24], vol = b[h + 25], ls = u16(h + 26) * 2, ll = u16(h + 28) * 2;
        if (ft > 15) bad.push("sample " + (i + 1) + "'s finetune byte " + ft);
        if (vol > 64) bad.push("sample " + (i + 1) + "'s volume " + vol);
        if (n > 131070) bad.push("sample " + (i + 1) + " of " + n + " B");
        const data = Int8Array.from(b.slice(at, at + n));
        if (n && ll <= 2 && (ls || ll !== 2 || data[0] || data[1])) bad.push("sample " + (i + 1) + ": a one-shot not 0, one word, its first word zero");
        if (n && ll > 2 && ls + ll > n) bad.push("sample " + (i + 1) + "'s loop past its end");
        smp.push({ n, ft: (ft & 7) - (ft & 8), vol, ls, ll, loop: ll > 2, data });
        at += n;
    }
    if (at !== b.length) bad.push("the file " + b.length + " B, its parts " + at);
    const pats = [];
    const memFx = new Set([3, 4, 7, 9]);
    for (let p = 0; p < npat; p++) {
        const rows = [];
        for (let r = 0; r < 64; r++) {
            const row = [];
            for (let c = 0; c < nch; c++) {
                const o = 1084 + ((p * 64 + r) * nch + c) * 4;
                const per = (b[o] & 15) << 8 | b[o + 1], ins = (b[o] & 0xF0) | b[o + 2] >> 4, fx = b[o + 2] & 15, fp = b[o + 3];
                const note = per ? MOD_PER.indexOf(per) + 48 : 0;
                if (per && note < 48) bad.push("period " + per);
                if (ins > 31) bad.push("sample " + ins);
                if (memFx.has(fx) && (!fp || ((fx === 4 || fx === 7) && (!(fp & 15) || !(fp >> 4))))) bad.push("effect " + fx.toString(16) + fp.toString(16).padStart(2, "0") + " left to memory");
                row.push({ note, ins, fx, fp });
            }
            rows.push(row);
        }
        pats.push(rows);
    }
    return { bad, tag, nch, order, restart, smp, pats, base: nch === 4 ? 8287 : 8363 };
}
const strict = (r, fmt) => fmt === "s3m" ? readS3m(r.bytes) : readMod(r.bytes);

/* ---- playing ---- */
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
/* -> { mean, worst, off }: |dB| over the windows the first sounds in; with `free`, the median difference taken out */
function levels(a, b, free) {
    const db = (s, i) => { let e = 0; for (let k = i; k < i + W; k++) e += s[k] * s[k]; return 10 * Math.log10(e / W + 1e-12); };
    const d = [];
    for (let i = 0; i + W <= Math.min(a.length, b.length); i += W) { const x = db(a, i); if (x > -50) d.push(db(b, i) - x); }
    const off = free ? d.slice().sort((p, q) => p - q)[d.length >> 1] || 0 : 0;
    const e = d.map(x => Math.abs(x - off));
    return { mean: e.reduce((p, q) => p + q, 0) / (e.length || 1), worst: Math.max(0, ...e), n: e.length, off };
}

(async () => {
    const module = await WebAssembly.compile(fs.readFileSync(path.join(ROOT, "build", "editor", "wasm", "ptfm.wasm")));
    const fw0 = await new ED.Firmware(module).start(null);
    M.setBuiltins(fw0.builtins());
    const files = S.parseData(demo()).files;
    const L = M.fromRecords(files, { side: "L", src: "DEMO.PTFMDSK" }).items;
    const st = { L, R: [], base: [], fm1: {} };
    const n = (r, re) => r.counts.filter(([w]) => re.test(w)).reduce((p, [, v]) => p + v, 0);

    /* ---- the demo disk's songs: both formats, every file strict; the loops played after import ---- */
    let strictBad = [];
    for (const song of L.filter(i => i.kind === K.SONG)) {
        const name = M.nameOf(song, L), loop = / LOOP$/.test(name);
        const a = loop ? await play(module, files, song.orig, 20) : null;
        for (const fmt of ["s3m", "mod"]) {
            const r = await ED.xm.exportSong(st, "L", song, { wasm: module, format: fmt });
            const f = strict(r, fmt);
            if (f.bad.length) strictBad.push(name + " " + fmt + ": " + f.bad.slice(0, 4).join(", "));
            const m = ED.ibxm.loadModule(r.bytes);
            if (m.channels !== r.channels) strictBad.push(name + " " + fmt + ": " + m.channels + " channels read, " + r.channels + " written");
            if (!loop) continue;
            const back = ED.conv.module(r.bytes, r.name);
            let b;
            try { b = await play(module, back.recs, back.recs.find(q => q.kind === K.SONG).num, 20); }
            catch (e) { check(/fit/.test(e.message) && fmt === "s3m", `${name} as ${fmt.toUpperCase()}: more than an FM-1 holds once read back, not played (${e.message})`); continue; }
            const l = levels(a, b, true), lim = fmt === "mod" ? 1.5 : 0.6;
            check(l.n > 20 && l.mean < lim, `${name} as ${fmt.toUpperCase()}, read back, 20 s played: within ${l.mean.toFixed(2)} dB a window (worst ${l.worst.toFixed(1)}, the whole ${l.off.toFixed(1)} dB)`);
        }
    }
    check(!strictBad.length, "the demo disk's 18 songs as S3M and MOD: every file what the classic trackers read" + (strictBad.length ? ": " + strictBad.slice(0, 4).join(" | ") : ""));

    /* ---- songs made here ---- */
    const V = k => R.VERSION[k];
    const patRecs = (num, tracks, rows, cells) => R.packPattern({ tracks, rows, step: 1, cells: new Map(cells.map(([r, t, c]) => [R.cellKey(r, t), Object.assign({ ins: -1, vol: -1, cmds: [] }, c)])) })
        .map((payload, sub) => ({ kind: K.PATTERN, num, sub, ver: V(K.PATTERN), payload }));
    const songRec = (num, name, positions, set) => {
        const s = Object.assign(R.newSong(name), { positions }, set || {});
        return { kind: K.SONG, num, sub: 0, ver: V(K.SONG), payload: R.packSong(s) };
    };
    const a0 = files.find(r => r.kind === K.SAMPLER && r.num === 0xA0), s0 = R.unpackSampler(a0.payload, a0.ver).instruments[0];
    const plain = Object.assign({}, s0, { env: { r1: 99, r2: 99, r3: 99, r4: 99, l1: 99, l2: 99, l3: 99, l4: 0 } });
    const carts = [0x10, 0x11].map(num => ({ kind: K.SAMPLER, num, sub: 0, ver: V(K.SAMPLER),
        payload: R.packSampler({ name: "CLT " + num.toString(16), instruments: Array.from({ length: 64 }, (_, i) => Object.assign({}, plain, { name: "P" + num.toString(16) + "-" + i })) }) }));
    const SMP = i => ((0x10 + (i >> 6)) << 8) | (i & 63);
    const made = async (extra, name, fmt) => {
        const items = M.fromRecords(files.concat(carts, extra), { side: "L", src: "CLT" }).items;
        const song = items.find(i => i.kind === K.SONG && M.nameOf(i, items) === name);
        const r = await ED.xm.exportSong({ L: items, R: [], base: [], fm1: {} }, "L", song, { wasm: module, format: fmt });
        const f = strict(r, fmt);
        if (f.bad.length) strictBad.push(name + " " + fmt + ": " + f.bad.slice(0, 4).join(", "));
        return { r, f };
    };
    const mixer = pans => { const mx = R.newSong("").mixer.map(m => m.slice()); pans.forEach((p, t) => { mx[t][1] = p; }); return mx; };
    /* each played cell of a channel from the start, in order: [row counted from the song's start, cell, sample number
     * in force]; a pattern ends at its break (S3M C, MOD D) */
    const walk = (f, fmt, ch) => {
        const out = [];
        let s = 0, at = 0;
        for (const p of f.order) {
            for (const row of f.pats[p]) {
                const c = fmt === "s3m" ? row.get(ch) : row[ch];
                if (c) { if (c.ins) s = c.ins; out.push([at, c, s]); }
                at++;
                const cells = fmt === "s3m" ? [...row.values()] : row;
                if (cells.some(x => x.fx === (fmt === "s3m" ? 3 : 0x0D))) break;
            }
        }
        return out;
    };

    {   /* the pitch: each note's, from the file read back, against PT/FM's (a sampler instrument at its own rate, BASE NOTE and TUNE) */
        const cents = [];
        const probe = async (fmt, notes, tracks) => {
            const cells = notes.map((m, i) => [i, 0, { note: m, ins: SMP(0), vol: 127 }]);
            for (let t = 1; t < tracks; t++) cells.push([0, t, { note: 60, ins: SMP(1), vol: 127 }]);
            const { r, f } = await made([songRec(0x00, "CLT PITCH", [0x00]), ...patRecs(0x00, tracks, 64, cells)], "CLT PITCH", fmt);
            let worst = 0, seen = 0;
            for (const [row, c, s] of walk(f, fmt, 0)) {
                if (!(fmt === "s3m" ? c.note != null && c.note < 254 : c.note)) continue;
                const e = r.samples[s - 1], p = e.xs.pitch, m = notes[row];
                const want = p.rate * Math.pow(2, (m - p.b + (p.tune - 128) / 128) / 12);
                let got;
                if (fmt === "s3m") got = f.ins[s - 1].c2 * Math.pow(2, ((c.note >> 4) * 12 + (c.note & 15) + 12 - 60) / 12);
                else got = f.base * Math.pow(2, (c.note - 60) / 12 + f.smp[s - 1].ft / 96) / e.ratio;
                worst = Math.max(worst, Math.abs(1200 * Math.log2(got / want)));
                seen++;
            }
            cents.push(worst);
            return { r, f, seen, worst };
        };
        let x = await probe("s3m", [24, 31, 38, 45, 52, 59, 60, 66, 73, 80, 87, 94, 100], 1);
        check(x.seen === 13 && x.worst < 1, "S3M: 13 notes C-1 to E-7 at their pitch from C2SPD, within a cent (" + x.worst.toFixed(2) + ")");
        x = await probe("mod", [48, 52, 55, 60, 64, 67, 72, 76, 79], 1);
        check(x.f.tag === "M.K." && x.seen === 9 && x.worst < 1.2, "MOD, one track (M.K., 8,287 Hz): 9 notes at their pitch from the period and finetune, within a cent (" + x.worst.toFixed(2) + ")");
        const len = x.f.smp[0].n, src = x.r.samples[0].xs.data.length * x.r.samples[0].ratio;
        check(Math.abs(len - src) <= 4 || len === 131070, "its sample resampled as said: " + len + " B for " + Math.round(src));
        x = await probe("mod", [48, 52, 55, 60, 64, 67, 72, 76, 79], 5);
        check(x.f.tag === "6CHN" && x.seen === 9 && x.worst < 1.2, "MOD, five tracks (6CHN, 8,363 Hz): the same within a cent (" + x.worst.toFixed(2) + ")");
        x = await probe("mod", [36, 48, 60, 72, 84, 96], 1);
        check(n(x.r, /OUTSIDE C-1 TO B-3/) > 0, "MOD: notes over five octaves, those outside ProTracker's three counted (" + n(x.r, /OUTSIDE/) + ")");
    }
    {   /* a note let go before the render's hold (the longest, 12 rows, baked into the sample): its release as a volume
         * fade from the OFF on; at TICKS A ROW 1, by fine slides */
        const one = ticks => [songRec(0x00, "CLT OFF", [0x00], { ticks }), ...patRecs(0x00, 1, 128, [[0, 0, { note: 60, ins: 0xF808, vol: 127 }],
            [12, 0, { note: R.NOTE_OFF }], [16, 0, { note: 60, ins: 0xF808, vol: 127 }], [18, 0, { note: R.NOTE_OFF }]])];   /* (JUNO-106 voice 08: a release of 1.3 s) */
        for (const fmt of ["s3m", "mod"]) for (const ticks of [6, 1]) {
            const { f } = await made(one(ticks), "CLT OFF", fmt);
            const down = [], ends = [], fine = [];
            for (const [row, c] of walk(f, fmt, 0)) {
                const d = fmt === "s3m" ? c.fx === 4 && ((c.fp & 0xF0) === 0 || (c.fp & 0xF0) === 0xF0) && (c.fp & 15) : (c.fx === 10 && c.fp && !(c.fp >> 4)) || (c.fx === 14 && c.fp >> 4 === 0xB);
                if (d) { down.push(row); if (fmt === "s3m" ? (c.fp & 0xF0) === 0xF0 : c.fx === 14) fine.push(row); }
                if (fmt === "s3m" ? c.vol === 0 || (c.fx === 19 && c.fp >> 4 === 0xC) : c.fx === 12 && !c.fp) ends.push(row);
            }
            check(down.length > 0 && Math.min(...down) >= 18 && ends.some(e => e >= Math.max(...down)) && (ticks > 2 || fine.length === down.length),
                `${fmt.toUpperCase()} at ${ticks} tick${ticks > 1 ? "s" : ""} a row: a JUNO-106 note let go on row 18, 10 rows before its sample's hold, fades from there (rows ${down.slice(0, 6).join(" ")}${fine.length ? ", fine" : ""}), its volume 0 at the end (row ${ends[ends.length - 1]})`);
        }
    }
    {   /* MOD's one effect: a note at another volume with an effect in its cell: the row before, silent (its sample played
         * through), takes the sample and Cxx; where the sample was only cut (still running, muted), not: the volume counted */
        const cell = async (row) => made([songRec(0x00, "CLT CELL", [0x00]), ...patRecs(0x00, 1, 32, [
            [0, 0, { note: 60, ins: SMP(0), vol: 127, cmds: [[0x0E, 0xC1]] }], [row, 0, { note: 60, ins: SMP(0), vol: 40, cmds: [[0x00, 0x37]] }]])], "CLT CELL", "mod");
        const { f } = await cell(20), p = f.pats[f.order[0]], c1 = p[19][0], c2 = p[20][0];   /* (row 19 at 2.28 s, the sample played through) */
        check(c1.ins === 1 && c1.fx === 12 && c1.fp > 0 && c1.fp < f.smp[0].vol && !c1.note && c2.note === 60 && c2.fx === 0 && c2.fp === 0x37,
            "MOD: a note at volume 28 with an arpeggio, its sample's last note played through: the silent row before takes its sample and C" + c1.fp.toString(16).padStart(2, "0") + ", the arpeggio kept");
        const z = await cell(2), q = z.f.pats[z.f.order[0]];
        check(!q[1][0].ins && !q[1][0].fx && q[2][0].fx === 12 && n(z.r, /COMMANDS OVER/) > 0,
            "MOD: the same where the last note was only cut (its sample still running, muted): the row before left alone (it would bring the tail back), the volume over the arpeggio, counted");
        {   /* volume slides scaled as the volumes are (GLOBAL VOLUME 32: halved); 9xx following the sample's resampling; E5x left out */
            const z = await made([songRec(0x00, "CLT SCALE", [0x00], { gvol: 32 }), ...patRecs(0x00, 1, 8, [
                [0, 0, { note: 60, ins: SMP(0), vol: 127, cmds: [[0x09, 0x10]] }], [1, 0, { cmds: [[0x0A, 0x08]] }], [2, 0, { cmds: [[0x0E, 0x58]] }]])], "CLT SCALE", "mod");
            const q = z.f.pats[z.f.order[0]], e = z.r.samples[0], g = 0.5 / e.norm;
            check(e.norm >= 1 && q[1][0].fx === 0x0A && q[1][0].fp === Math.max(1, Math.round(8 * g)) && !q[2][0].fx && n(z.r, /EFFECTS MOD HAS NOT/) > 0,
                "MOD at GLOBAL VOLUME 32: A08 written as A0" + q[1][0].fp.toString(16) + " (the volumes halved, so the slide too); E58 left out, counted");
            check(q[0][0].fx === 9 && q[0][0].fp === Math.min(255, Math.round(16 * e.ratio)), "MOD: 910 on a sample resampled by " + e.ratio.toFixed(3) + " written as 9" + q[0][0].fp.toString(16));
        }
        {   /* a portamento kept against a volume (it adds up for the rest of the note); a pattern loop's end before the break */
            const z = await made([songRec(0x00, "CLT PORTA", [0x00]), ...patRecs(0x00, 1, 32, [
                [0, 0, { note: 60, ins: SMP(0), vol: 127, cmds: [[0x0E, 0x60]] }], [1, 0, { note: 62, ins: SMP(0), vol: 40, cmds: [[0x01, 0x05]] }],
                [31, 0, { cmds: [[0x0E, 0x63]] }]])], "CLT PORTA", "mod");
            const q = z.f.pats[z.f.order[0]], brk = q.findIndex(r => r.some(c => c.fx === 0x0D));
            check(q[1][0].fx === 1 && n(z.r, /COMMANDS OVER/) > 0, "MOD: a note at another volume with a portamento up: the portamento kept, the volume counted");
            check(q[31][0].fx === 0x0E && q[31][0].fp === 0x63 && brk === 32, "MOD: a 32-row pattern looping on its row 31: the break on row 32, after the loop (" + brk + ")");
        }
        const four = [0, 1, 2, 3].map(t => [0, t, { note: 60, ins: SMP(0), vol: 127, cmds: [[0x00, 0x37]] }]);
        const y = await made([songRec(0x00, "CLT START", [0x00], { tempo: 140 }), ...patRecs(0x00, 4, 8, four)], "CLT START", "mod");
        const fx = y.f.pats[y.f.order[0]][0].map(c => c.fx.toString(16) + c.fp.toString(16).padStart(2, "0"));
        check(fx.includes("f8c") && n(y.r, /COMMANDS OVER/) > 0, "MOD: TEMPO 140 with every row 0 cell taken: F8C over an arpeggio, counted (" + fx.join(" ") + ")");
    }
    {   /* the pans: S3M's in its pan table; MOD's 8xx on 00-FF */
        const pans = [0x00, 0x40, 0x80, 0xC0, 0xFF];
        const cells = pans.map((_, t) => [0, t, { note: 60, ins: SMP(0), vol: 127 }]);
        const recs = [songRec(0x00, "CLT PANS", [0x00], { mixer: mixer(pans) }), ...patRecs(0x00, 5, 8, cells)];
        let { f } = await made(recs, "CLT PANS", "s3m");
        check(JSON.stringify(f.pans.slice(0, 5)) === JSON.stringify(pans.map(p => Math.round(p / 17))), "S3M: the tracks' pans in its pan table (" + f.pans.join(" ") + ")");
        ({ f } = await made(recs, "CLT PANS", "mod"));
        const row0 = f.pats[f.order[0]][0], got = [];
        for (let ch = 0; ch < f.nch; ch++) if (row0[ch].note && row0[ch].fx === 8) got.push(row0[ch].fp);
        check(f.nch === 6 && [0x00, 0x40, 0xC0, 0xFF].every(p => got.includes(p)) && got.every(p => pans.includes(p)), "MOD of 5 tracks: each track's pan as 8xx on 00-FF (" + got.map(p => p.toString(16)).join(" ") + ")");
        ({ f } = await made([songRec(0x00, "CLT FOUR", [0x00], { mixer: mixer([0x00, 0x00, 0xFF, 0xFF]) }), ...patRecs(0x00, 4, 8, [0, 1, 2, 3].map(t => [0, t, { note: 48 + t * 4, ins: SMP(0), vol: 127 }]))], "CLT FOUR", "mod"));
        const at = f.pats[f.order[0]][0].map(c => c.note);
        check(f.tag === "M.K." && [48, 52].every(k => [0, 3].includes(at.indexOf(k))) && [56, 60].every(k => [1, 2].includes(at.indexOf(k))),
            "MOD of 4 tracks: those panned left on Amiga's left channels, the right ones on its right (" + at.join(" ") + ")");
    }
    {   /* the budget: variants merged first, then renders coarsened, then the rendered ones played least left out */
        const smp = k => Array.from({ length: k }, (_, i) => [i, 0, { note: 60, ins: SMP(i), vol: 127 }]);
        const go = (k, more) => made([songRec(0x00, "CLT MANY", [0x00]), ...patRecs(0x00, 2, 64, smp(k).concat(more))], "CLT MANY", "mod");
        let x = await go(30, [[0, 1, { note: 60, ins: 0xF002, vol: 0x20 }], [1, 1, { note: 60, ins: 0xF002, vol: 0x7F }]]);
        check(x.r.samples.length === 31 && n(x.r, /VARIANTS MERGED/) === 1 && x.r.instruments.filter(i => i.kind === "samp").length === 30,
            "MOD: 30 samplers and a DX7 in 2 bands: the bands merged, 31 samples, every sampler kept");
        x = await go(28, [36, 48, 60, 72].map((m, i) => [i, 1, { note: m, ins: 0xF002, vol: 0x7F }]));
        check(x.r.samples.length <= 31 && n(x.r, /RENDERS TRANSPOSED/) === 1 && !n(x.r, /SAMPLES PAST/) && x.r.instruments.filter(i => i.kind === "samp").length === 28,
            "MOD: 28 samplers and a DX7 over 4 octaves: its samples fewer (" + (x.r.samples.length - 28) + "), counted, every sampler kept");
        {   /* each note played from the sample it was rendered with (a C sits as far from the octave below's sample as from its own) */
            const d = x.r.instruments.find(i => i.kind === "render");
            const right = [36, 48, 60, 72].every(m => { const sm = d.samples[d.keymap[m - 12]]; return sm && sm.notes.some(o => o.note === m); });
            check(right, "the DX7's C-2 to C-5 each mapped to the sample rendered with it (" + [36, 48, 60, 72].map(m => d.samples[d.keymap[m - 12]].note).join(" ") + ")");
        }
        x = await go(29, [[0, 1, { note: 60, ins: 0xF003, vol: 127 }], [1, 1, { note: 60, ins: 0xF003, vol: 127 }], [2, 1, { note: 60, ins: 0xF003, vol: 127 }],
            [3, 1, { note: 60, ins: 0xF004, vol: 127 }], [4, 1, { note: 60, ins: 0xF005, vol: 127 }], [5, 1, { note: 60, ins: 0xF005, vol: 127 }]]);
        const kept = x.r.instruments.filter(i => i.kind === "render").map(i => i.I.slot).sort();
        check(x.r.samples.length === 31 && n(x.r, /SAMPLES PAST 31/) === 1 && JSON.stringify(kept) === "[3,5]" && x.r.instruments.filter(i => i.kind === "samp").length === 29,
            "MOD: 29 samplers and 3 DX7 voices played 3, 1 and 2 times: the one played once left out, counted");
    }
    check(!strictBad.length, "the songs made here: every file what the classic trackers read" + (strictBad.length ? ": " + strictBad.slice(0, 4).join(" | ") : ""));

    /* ---- modules given as arguments: exported to their own format, read back, both played ---- */
    for (const f of process.argv.slice(2)) {
        const name = path.basename(f), bytes = new Uint8Array(fs.readFileSync(f));
        const fmt = /\.s3m$/i.test(name) ? "s3m" : /\.mod$/i.test(name) ? "mod" : null;
        if (!fmt) continue;
        const r1 = ED.conv.module(bytes, name);
        const items = (await ED.drops.convert(name, bytes)).items;
        const x = await ED.xm.exportSong({ L: items, R: [], base: [], fm1: {} }, "L", items.find(o => o.kind === K.SONG), { wasm: module, format: fmt });
        const sf = strict(x, fmt);
        check(!sf.bad.length, name + ": exported as " + fmt.toUpperCase() + ", what the classic trackers read" + (sf.bad.length ? ": " + sf.bad.slice(0, 4).join(", ") : ""));
        if (fmt === "mod") {   /* a MOD's samples byte for byte (a one-shot's first word made zero) */
            const orig = ED.ibxm.loadModule(bytes).instruments.slice(1).map(i => i.samples[0]).filter(s => s && s.data.length);
            const same = sf.smp.filter(s => s.n).filter(s => orig.some(o => o.data.length === s.n && o.data.every((v, k) => k < 2 || v === s.data[k]))).length;
            check(same === sf.smp.filter(s => s.n).length, name + ": every sample the original's, byte for byte (" + same + ")");
        } else {
            const o = readS3m(bytes);
            check(!(o.flags & 0x40) || (sf.flags & 0x40), name + ": its fast volume slides kept");
        }
        const r2 = ED.conv.module(x.bytes, x.name);
        let a, b;
        try {
            a = await play(module, r1.recs, r1.recs.find(q => q.kind === K.SONG).num, 30);
            b = await play(module, r2.recs, r2.recs.find(q => q.kind === K.SONG).num, 30);
        } catch (e) { check(/fit/.test(e.message), name + ": more than an FM-1 holds, not played (" + e.message + ")"); continue; }
        const l = levels(a, b);
        check(l.n > 20 && l.mean < 0.5 && l.worst < 2, name + ": exported and imported back, 30 s played: within " + l.mean.toFixed(2) + " dB a window (worst " + l.worst.toFixed(2) + ")");
    }
    done("classic");
})().catch(e => { console.error(e); process.exit(1); });
