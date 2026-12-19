/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* XM export (specs/editor.md, Export: XM, S3M, MOD): a song as a FastTracker 2 module; with o.format "s3m" or "mod"
 * the same work handed to ED.xmClassic (xm_classic.js) to be written in that format.
 *   ED.xm.exportSong(st, side, song, o) -> Promise<{ bytes, name, counts: [[text, n]], text }>
 *     st: the page's state, side "L" or "R", song: the song's item (a tab's draft), o: { wasm: the firmware's WebAssembly
 *     (bytes or a compiled module), progress(done, all) }
 * The steps: the song and everything it plays, laid out as the preview lays them out (numbered as on an FM-1); a dry run
 * of the song (its time, its notes, the order as played); the instruments to render and their samples; the renders, by
 * the firmware's own WebAssembly, a note at a time; the channels; the cells; the file. */
(function (ED) {
"use strict";
const M = ED.model, R = ED.rec, K = R.KIND;
const OFF = R.NOTE_OFF, RATE = 44100, Q = 128;
const XM_CH = 32, XM_INS = 128, XM_PATS = 256, XM_ORDER = 256, HOLD_MAX = 10, KEYS = 16, REL_MAX = 10;
const C = { CUT: 1, CON: 2, OFF: 3, FAD: 4 };
const ENG = { 0x01: "DX7", 0x02: "JUNO", 0x03: "TB", 0x05: "FUS", 0x06: "CHIP", 0x04: "SAMP" };

/* ---- what is counted: the status line's words ---- */
const T = {
    PARAM: "PARAMETER COMMANDS", FX: "FX AND SEND COMMANDS", PUNCH: "PUNCH-INS", SONGFX: "THE SONG'S FX", Y: "PANBRELLO (Y)",
    SWING: "SWING", FASTVOL: "FAST VOLUME SLIDES", TEMPO: "TEMPO SCALED", CLAMP: "TEMPO CLAMPED", TAILS: "TAILS CUT: NO FREE CHANNEL",
    LOOPTAIL: "TAILS CUT IN A PATTERN LOOP", OVER: "COMMANDS OVER XM'S CELL", RANGE: "NOTES OUTSIDE C-0 TO B-7", LONG: "NOTES PAST 10 S",
    CLIP: "SAMPLES CLIPPED", LOOPEND: "LOOPS WITH AUDIO AFTER LOOP END", OFS: "SAMPLE OFFSETS ON RENDERED SOUNDS", U: "FINE VIBRATO (U) ROUNDED",
    LEG: "LEGATO AT SPEED 1", SLIDE: "TB-303 SLIDES WIDER THAN 15 SEMITONES", INS: "INSTRUMENTS PAST 128", MERGED: "INSTRUMENT VARIANTS MERGED (PAST 128)", ORDER: "POSITIONS PAST 256",
    PATS: "PATTERNS PAST 256", LEVEL: "SLIDES ON A TRACK BELOW FULL LEVEL", FUSTEMPO: "FUSION KEYS AT ANOTHER TEMPO",
    FUSNN: "FUSION LAYERS' OWN NEW NOTE", EMPTY: "INSTRUMENTS NOT FOUND"
};

/* ---- the song and what it plays ---- */
function load(st, side, song) {
    const sts = Object.assign({}, st, { [side]: st[side].map(x => x.id === song.id ? song : x) });
    if (!sts[side].some(x => x.id === song.id)) sts[side] = sts[side].concat([song]);
    const im = ED.player.imageItems(sts, side, [song.id]);
    const items = im.items, byId = M.byIdMap(items), s = byId.get(im.map(song.id));
    const L = { S: R.unpackSong(s.recs[0].payload), songNum: s.num, pats: new Map(), carts: new Map(), samples: new Map(), items };
    for (const it of items) {
        if (it.kind === K.PATTERN) L.pats.set(it.num, R.unpackPattern(it.recs.slice().sort((a, b) => a.sub - b.sub).map(r => r.payload)));
        else if (R.isCart(it.kind)) L.carts.set(it.num, { kind: it.kind, payload: it.recs[0].payload, ver: it.recs[0].ver });
        else if (it.kind === K.SAMPLE) L.samples.set(it.num, it);
    }
    for (const b of M.builtins || []) if (R.isCart(b.kind) && !L.carts.has(b.num)) L.carts.set(b.num, { kind: b.kind, payload: b.payload, ver: b.ver });
    const isB = r => r.num >= 0xF0 && (R.isCart(r.kind) || r.kind === K.PATTERN || r.kind === K.SONG);
    const all = M.toRecords(items);
    L.recs = all.filter(r => !isB(r));
    L.edits = all.filter(isB);                      /* (built-ins' changes: through the edit memory, as the preview has them) */
    return L;
}
const instCache = new Map();
function inst(L, key) {                             /* key: cart << 8 | slot -> { eng, s, name, cart, slot } or null */
    if (key == null || key < 0) return null;
    const k = L.songNum + ":" + key;
    if (instCache.has(k)) return instCache.get(k);
    const cart = key >> 8, slot = key & 0xFF, c = L.carts.get(cart);
    let r = null;
    if (c && ENG[c.kind]) {
        try {
            const s = c.kind === K.SAMPLER ? R.unpackSampler(c.payload, c.ver).instruments[slot] : R.unpackCart(c.kind, c.payload).slots[slot];
            if (s) r = { eng: ENG[c.kind], s, name: s.name || "", cart, slot, key };
        } catch (e) { r = null; }
    }
    instCache.set(k, r);
    return r;
}
const swingOf = (S, row) => S.swing === 50 ? 1 : (row % 2 === 0 ? S.swing / 50 : (100 - S.swing) / 50);
const nnaOf = cmds => { let o = null; for (const [c, v] of cmds) if (c >= 0xD4 && c <= 0xD7) o = { a: c - 0xD3, x: v || 1 }; return o; };
const has = (cmds, code, sub) => cmds.find(([c, v]) => c === code && (sub == null || v >> 4 === sub));
const vol127 = p => p >= 64 ? 127 : p * 2;                                   /* (XM's 0-64 as PT/FM's 0-7F) */
const to64 = v => v >= 127 ? 64 : Math.max(0, Math.min(64, Math.round(v / 2)));

/* ---- the dry run: the song as the player plays it ---- */
function dryRun(L, counts, fmt) {
    const S = L.S, npos = S.positions.length, count = (k, n) => counts.set(k, (counts.get(k) || 0) + (n || 1));
    let ntr = 1;
    for (const n of S.positions) { const p = L.pats.get(n); if (p) ntr = Math.max(ntr, p.tracks); }
    const out = { rows: [], played: [], notes: [], segs: [], loopTo: null, stop: false, ntr, end: 0 };
    const ts = [];
    for (let t = 0; t < 16; t++) ts.push({ cur: null, bg: [], vol: 127, level: S.mixer[t][0], pan: S.mixer[t][1], ins: -1, last: null });
    const plc = Array.from({ length: 16 }, () => ({ start: 0, count: 0 }));
    let pos = 0, row = 0, t = 0, speed = S.ticks, tempo = S.tempo, seg = null, jumped = true, laps = 0;
    const seen = new Map();
    const sig = () => [tempo, speed].concat(ts.slice(0, ntr).map(x => x.bg.filter(n => n.cut == null && n.off == null).length)).join(",");
    for (let guard = 0; guard < 400000; guard++) {
        if (pos >= npos) {
            if (S.flags & R.SONG_STOP) { out.stop = true; break; }
            pos = S.loopFrom < npos ? S.loopFrom : 0; row = 0; jumped = true;
        }
        const pnum = S.positions[pos], P = L.pats.get(pnum) || { tracks: 0, rows: 64, cells: new Map() };
        if (row >= P.rows) row = 0;
        if (jumped) {                               /* (a new stretch of the order: a song that comes back here loops) */
            const key = pos + "," + row, sg = sig(), was = seen.get(key);
            if (was && (was.sig === sg || ++laps > 2)) { out.loopTo = was.L; break; }
            seg = { pos, pat: pnum, P, Ls: [], rowL: new Map() };
            out.segs.push(seg);
            seen.set(key, { L: out.rows.length, sig: sg });
            jumped = false;
        }
        let first = !seg.rowL.has(row), Lx;
        if (first) {
            Lx = out.rows.length;
            seg.rowL.set(row, Lx);
            seg.Ls.push(Lx);
            out.rows.push({ seg: out.segs.length - 1, pat: pnum, row, P, cells: [], speed: 0, tempo: 0, t, notes: [], vol: [], level: [], pan: [] });
        } else Lx = seg.rowL.get(row);
        const RW = out.rows[Lx];
        const cells = [];
        for (let k = 0; k < ntr; k++) cells.push(k < P.tracks ? P.cells.get(R.cellKey(row, k)) || null : null);
        /* tick 0's: time, jumps, loops */
        let jumpPos = -1, breakRow = -1, delay = 0, loopBack = -1;
        cells.forEach((c, k) => {
            if (!c) return;
            for (const [code, v] of c.cmds) {
                if (code === 0x0F) { if (!v) { speed = S.ticks; tempo = S.tempo; } else if (v < 0x20) speed = v; else tempo = v; }
                else if (code === 0x0B) { jumpPos = v; if (breakRow < 0) breakRow = 0; }
                else if (code === 0x0D) breakRow = v;
                else if (code === 0x0E && v >> 4 === 6) {
                    const x = v & 15;
                    if (!x) plc[k].start = row;
                    else if (!plc[k].count) { plc[k].count = x; loopBack = plc[k].start; }
                    else if (--plc[k].count > 0) loopBack = plc[k].start;
                } else if (code === 0x0E && v >> 4 === 0xE) delay = v & 15;
            }
        });
        const tick = 2.5 / tempo * swingOf(S, row), rowLen = speed * tick * (1 + delay);
        if (first) { RW.speed = speed; RW.tempo = tempo; RW.t = t; }
        const play = { L: Lx, t, speed, tempo, tick, rowLen, first, notes: [] };
        out.played.push(play);
        /* the notes */
        cells.forEach((c, k) => {
            if (!c) return;
            const s = ts[k];
            const at = x => t + Math.min(x, speed - 1) * tick;
            const ed = has(c.cmds, 0x0E, 0xD), d = ed ? ed[1] & 15 : 0;
            if (d >= speed && c.note) return;       /* (a note delayed past its row: never played) */
            if (c.ins >= 0) { s.ins = c.ins; const I = inst(L, c.ins); s.vol = I && I.eng === "SAMP" ? vol127(I.s.volume) : 127; }
            if (c.vol >= 0) s.vol = c.vol;
            const cx = has(c.cmds, 0x0C);
            if (cx) s.vol = vol127(cx[1]);
            const lv = has(c.cmds, 0x80);
            if (lv) s.level = lv[1];
            const px = has(c.cmds, 0x08);
            if (px) s.pan = px[1];
            const nn = nnaOf(c.cmds);
            const start = t + d * tick;
            if (c.note && c.note !== OFF) {
                const I = inst(L, s.ins), slide = has(c.cmds, 0x03) || has(c.cmds, 0x05) || has(c.cmds, 0x2D), leg = has(c.cmds, 0xD3);
                const sld = has(c.cmds, 0xC1) || has(c.cmds, 0xC2), acc = has(c.cmds, 0xC0) || has(c.cmds, 0xC2);
                const cur = s.cur;
                if (I && I.eng === "TB" && cur && cur.eng === "TB" && cur.open) {
                    /* (a TB-303 line sliding on: the note before held, its pitch moved here) */
                    cur.chain.push({ L: Lx, note: c.note, t: start, play });
                    cur.up = Math.max(cur.up, c.note - cur.note);
                    cur.open = !!sld;
                    if (!sld) cur.off = start + speed * tick / 2;
                    play.notes.push({ k, n: cur, slid: true, from: cur.pitch });
                    cur.pitch = c.note;
                    if (first) RW.notes[k] = { n: cur, slid: true };
                } else if ((slide || leg) && cur && !(I && I.eng === "TB")) {
                    cur.up = Math.max(cur.up, c.note - cur.note);
                    cur.pitch = c.note;
                    if (leg && speed < 2) count(T.LEG);
                    if (first) RW.notes[k] = { n: cur, slid: true, leg: !!leg };
                } else {
                    if (cur) {                      /* (the note before: as its NEW NOTE says) */
                        const a = cur.eng === "TB" ? C.CUT : cur.nna ? cur.nna.a : C.CUT;
                        if (a === C.CUT) { if (cur.cut == null) cur.cut = start; }
                        else {
                            if (a === C.OFF && cur.off == null) cur.off = start;
                            if (a === C.FAD) { cur.fade = { at: start, x: cur.nna.x, tick }; if (cur.cut == null) cur.cut = start + cur.nna.x * tick; }
                            cur.rings = a;
                            s.bg.push(cur);
                            if (s.bg.length > 32) s.bg.shift();
                        }
                    }
                    const n = { track: k, L: Lx, first, start, note: c.note, pitch: c.note, key: s.ins, eng: I ? I.eng : null, vol: s.vol,
                        off: null, cut: null, nna: nn, up: 0, acc: !!acc, open: I && I.eng === "TB" ? !!sld : false, chain: [], tempo, speed, tick,
                        rowLen: speed * tick, fade: null, rings: 0, done: false };
                    if (!I) count(T.EMPTY);
                    if (n.eng === "TB" && !sld) n.off = start + speed * tick / 2;
                    s.cur = n;
                    out.notes.push(n);
                    play.notes.push({ k, n });
                    if (first) RW.notes[k] = { n };
                }
                if (nn && s.cur) s.cur.nna = nn;
            } else if (nn && s.cur) s.cur.nna = nn;   /* (a NEW NOTE on a later row: the note playing's) */
            const ko = has(c.cmds, 0x14);
            if (c.note === OFF || ko) {             /* (=== and Kxx: every note the track holds let go) */
                const when = c.note === OFF ? start : at(ko[1]);
                for (const n of [s.cur].concat(s.bg)) if (n && n.off == null && n.cut == null) n.off = when;
                if (s.cur) s.cur.open = false;
            }
            const ec = has(c.cmds, 0x0E, 0xC);
            if (ec) {                               /* (ECx: every note the track sounds cut) */
                const when = at(ec[1] & 15);
                for (const n of [s.cur].concat(s.bg)) if (n && n.cut == null) n.cut = when;
            }
            if (first) { RW.vol[k] = s.vol; RW.level[k] = s.level; RW.pan[k] = s.pan; }
        });
        for (let k = 0; k < ntr; k++) if (first && RW.vol[k] == null) { RW.vol[k] = ts[k].vol; RW.level[k] = ts[k].level; RW.pan[k] = ts[k].pan; }
        if (first) RW.cells = cells;
        t += rowLen;
        /* the next row */
        if (jumpPos >= 0 || breakRow >= 0) {
            pos = jumpPos >= 0 ? jumpPos : pos + 1;
            row = breakRow >= 0 ? breakRow : 0;
            jumped = true;
        } else if (loopBack >= 0) row = loopBack;
        else if (++row >= P.rows) { row = 0; pos++; jumped = true; }
    }
    out.end = t;
    for (const n of out.notes) {                    /* (held to the end: let go there) */
        if (n.off == null && n.cut == null) n.off = t;
        n.hold = Math.max(0, Math.min(n.cut != null ? n.cut : Infinity, n.off != null ? n.off : Infinity) - n.start);
    }
    if (S.swing !== 50) count(T.SWING);
    if ((S.flags & R.SONG_FAST_VOL) && fmt !== "s3m") count(T.FASTVOL);   /* (S3M has them) */
    return out;
}

/* ---- time: TEMPO and TICKS A ROW as XM's BPM and speed (scaled when out of XM's range) ---- */
function scaleTime(tempo, ticks, lo) {
    lo = lo || 32;                                  /* (S3M's tempo starts at 33) */
    if (tempo >= lo && tempo <= 255) return { bpm: tempo, speed: ticks, f: 1, scaled: false };
    let best = null;
    for (let s = 1; s <= 31; s++) {
        const b = tempo * s / ticks, r = Math.round(b);
        if (r < lo || r > 255) continue;
        const cost = [Math.abs(b - r), Math.abs(s - ticks)];
        if (!best || cost[0] < best.cost[0] - 1e-9 || (Math.abs(cost[0] - best.cost[0]) < 1e-9 && cost[1] < best.cost[1])) best = { bpm: r, speed: s, cost };
    }
    if (best) return { bpm: best.bpm, speed: best.speed, f: best.speed / ticks, scaled: true };
    return { bpm: Math.max(lo, Math.min(255, tempo)), speed: ticks, f: 1, scaled: true, clamped: true };
}
/* the formats: XM's limits, S3M's and MOD's (a budget of samples, not instruments: each S3M instrument and MOD sample is
 * one sound at one pitch) */
const FMT = {
    xm: { ins: XM_INS, lo: 32 },
    s3m: { budget: 99, lo: 33, what: "INSTRUMENTS" },
    mod: { budget: 31, lo: 32, what: "SAMPLES" }
};

/* ---- the renders: the firmware's WebAssembly, a note at a time ---- */
class Renderer {
    static async make(wasm, L, nums) {
        const r = new Renderer();
        let clock = 0;
        const res = await WebAssembly.instantiate(wasm, { env: { web_clock_us: () => (clock += 1000) } });
        const ex = r.ex = (res.instance || res).exports;
        ex.web_flash_reset();
        ex.web_master(1023);
        ex.web_init();
        ex.ed_preview_room(1);
        r.nums = nums;
        r.L = L;
        /* the calibration's sample: a square wave of 100 frames' period, 0.1 s at 44.1 kHz, half scale, 16 bits, played looped
         * (small: it shares the preview's room with the song) */
        const n = 4400, sq = new Int16Array(n);
        for (let i = 0; i < n; i++) sq[i] = (Math.floor(i / 50) & 1) ? -16384 : 16384;
        r.cal = sq;
        const entry = { length: n, rate: RATE, coding: 2, name: "XMCAL" };
        const extra = [{ kind: K.SAMPLE, num: nums.sample, sub: 0, ver: R.VERSION[K.SAMPLE], payload: R.packSample(entry, R.ptrEncode(sq, 16)) }];
        const f = new Uint8Array(ex.memory.buffer, ex.web_flash(), 1 << 20);
        f.fill(0xFF, 0x004000, 0x0FF000);
        for (const b of ED.flash.image(L.recs.concat(extra).map(x => Object.assign({ crc: 0 }, x)), { preview: true })) f.set(b.image, b.block << 12);
        ex.ed_remount();
        for (const e of L.edits || []) r.put(e.kind, e.num, e.sub, e.payload, e.ver);
        return r;
    }
    put(kind, num, sub, payload, ver) {
        const ex = this.ex;
        new Uint8Array(ex.memory.buffer, ex.ed_edit_buf(), payload.length).set(payload);
        if (ex.ed_edit_put(kind, num, sub, ver != null ? ver : R.VERSION[kind], payload.length) !== 0) throw new Error("the render's records do not fit the edit memory");
    }
    quanta(n, out) {
        const ex = this.ex;
        for (let q = 0; q < n; q++) {
            ex.web_render(Q);
            if (out) {
                const s = new Int32Array(ex.memory.buffer, ex.web_out(), Q * 2);
                for (let k = 0; k < Q; k++) out.push((s[2 * k] + s[2 * k + 1]) / 2 / 8388608);
            }
        }
    }
    /* job: { tempo, ticks, cells: [{ row, note, ins, vol, cmds }], secs, hold (s, the note off's time: null none) } -> Float32Array from
     * the first row's start */
    run(job) {
        const ex = this.ex, nums = this.nums;
        ex.ed_stop(); ex.ed_all_off();
        this.quanta(4);
        const tick = 2.5 / job.tempo, rowLen = job.ticks * tick;
        const rows = Math.ceil(job.secs / rowLen) + 2, need = Math.ceil(rows / 128);
        const pats = [];
        for (let p = 0; p < need; p++) pats.push({ tracks: 1, rows: 128, step: 1, cells: new Map() });
        for (const c of job.cells) pats[Math.floor(c.row / 128)].cells.set(R.cellKey(c.row % 128, 0), { note: c.note, ins: c.ins, vol: c.vol, cmds: c.cmds || [] });
        if (job.hold != null) {
            const r = Math.max(1, Math.ceil(job.hold / rowLen - 1e-9));
            const p = pats[Math.floor(r / 128)];
            if (p) p.cells.set(R.cellKey(r % 128, 0), { note: OFF, ins: -1, vol: -1, cmds: [] });
        }
        const order = [];
        let j = 0;
        pats.forEach(p => {
            if (!p.cells.size) { order.push(nums.empty); return; }
            if (j >= nums.pats.length) throw new Error("the render needs more patterns than are free");
            this.put(K.PATTERN, nums.pats[j], 0, R.packPattern(p)[0]);
            order.push(nums.pats[j++]);
        });
        if (!this.emptyPut) { this.put(K.PATTERN, nums.empty, 0, R.packPattern({ tracks: 1, rows: 128, step: 1, cells: new Map() })[0]); this.emptyPut = true; }
        const s = R.newSong("XM RENDER");
        s.tempo = job.tempo; s.ticks = job.ticks; s.swing = 50; s.flags = this.L.S.flags & R.SONG_LINEAR; s.gvol = 64; s.loopFrom = 0;
        s.positions = order.concat([nums.empty]);
        R.setFxOn(s.fx, 0);
        this.put(K.SONG, nums.song, 0, R.packSong(s));
        ex.ed_store_changed();
        ex.ed_play_song(nums.song, 0, 0);
        const out = [];
        this.quanta(Math.ceil(job.secs * RATE / Q / 2) * 2 + 2 * Math.ceil((this.lat || 0) / Q / 2) + 4, out);
        ex.ed_stop(); ex.ed_all_off();
        return Float32Array.from(out.slice(this.lat || 0, (this.lat || 0) + Math.ceil(job.secs * RATE)));
    }
    /* the scale: a sample instrument rendered so (VOLUME 64, LEVEL 0, BASE NOTE C-4 at its rate) against its own sample */
    calibrate() {
        const L = this.L, nums = this.nums, slot = Object.assign(ED.defs.newSlot(K.SAMPLER, "XMCAL"), { sample: nums.sample, start: 0,
            end: this.cal.length, loop_start: 0, loop_end: this.cal.length, loop: 1, base_note: 60, tune: 128, volume: 64, level: 0 });
        this.put(K.SAMPLER, nums.cart, 0, R.packSampler({ name: "XMCAL", instruments: [slot] }));
        this.lat = 0;
        const x = this.run({ tempo: 125, ticks: 6, cells: [{ row: 0, note: 60, ins: nums.cart << 8, vol: 0x7F, cmds: [] }], secs: 1.2, hold: null });
        let on = 0;
        while (on < x.length && Math.abs(x[on]) < 1e-4) on++;
        this.lat = on;
        let a = 0, b = 0;
        for (let i = on + 4410; i < on + 4410 + 22050 && i < x.length; i++) { a += x[i] * x[i]; b += (this.cal[(i - on) % this.cal.length] / 32768) ** 2; }
        this.k = Math.sqrt(a / b) || 1;
        this.calSlot = slot;
    }
    /* a sample instrument's envelope as heard: its fields on the calibration's square, held, let go -> levels (0-1) every 5 ms */
    envelope(s, hold) {
        const nums = this.nums, slot = Object.assign({}, s, { sample: nums.sample, start: 0, end: this.cal.length, loop_start: 0,
            loop_end: this.cal.length, loop: 1, base_note: 60, tune: 128, volume: 64, level: 0, raw: null });
        this.put(K.SAMPLER, nums.cart, 0, R.packSampler({ name: "XMENV", instruments: [slot] }));
        const x = this.run({ tempo: 125, ticks: 6, cells: [{ row: 0, note: 60, ins: nums.cart << 8, vol: 0x7F, cmds: [] }], secs: hold + 4, hold });
        const w = Math.round(RATE * 0.005), lv = [];
        for (let i = 0; i + w <= x.length; i += w) { let e = 0; for (let j = i; j < i + w; j++) e += x[j] * x[j]; lv.push(Math.sqrt(e / w) / this.k / 0.5); }
        return lv;
    }
}

/* the fewest points (at most n) that follow a curve: Ramer-Douglas-Peucker, the worst point added first */
function simplify(ys, n) {
    const idx = [0, ys.length - 1];
    while (idx.length < n) {
        let best = -1, bi = -1;
        idx.sort((a, b) => a - b);
        for (let s = 0; s + 1 < idx.length; s++) {
            const a = idx[s], b = idx[s + 1];
            for (let i = a + 1; i < b; i++) {
                const y = ys[a] + (ys[b] - ys[a]) * (i - a) / (b - a), d = Math.abs(ys[i] - y);
                if (d > best) { best = d; bi = i; }
            }
        }
        if (bi < 0 || best < 0.01) break;
        idx.push(bi);
    }
    return idx.sort((a, b) => a - b);
}

/* ---- the XM's instruments: what each needs ---- */
/* a rendered instrument's samples: one a key up to 16, else one an octave; coarser (S3M, MOD): 1 one an octave, 2 one for
 * all, at the middle of its notes */
function samplesOf(ns, coarse) {
    const keys = [...new Set(ns.map(n => n.note))].sort((a, b) => a - b);
    if (coarse === 2) return [{ note: Math.round((keys[0] + keys[keys.length - 1]) / 2), notes: ns.slice() }];
    if (keys.length <= KEYS && !coarse) return keys.map(k => ({ note: k, notes: ns.filter(n => n.note === k) }));
    const oct = new Map();
    for (const n of ns) { const o = Math.floor(n.note / 12); if (!oct.has(o)) oct.set(o, []); oct.get(o).push(n); }
    return [...oct.entries()].sort((a, b) => a[0] - b[0]).map(([o, list]) => ({ note: o * 12 + 6, notes: list }));
}
function planInstruments(L, D, counts, fmt) {
    const count = (k, n) => counts.set(k, (counts.get(k) || 0) + (n || 1));
    const F = FMT[fmt || "xm"];
    const byKey = new Map();
    for (const n of D.notes) if (n.eng) { if (!byKey.has(n.key)) byKey.set(n.key, []); byKey.get(n.key).push(n); }
    const xis = [];
    for (const [key, notes] of byKey) {
        const I = inst(L, key);
        /* (S3M and MOD have no envelopes: a sample instrument with one of its own is rendered, as the synths are) */
        if (I.eng === "SAMP" && (!F.budget || envDefault(I.s))) { const x = { kind: "samp", I, notes, name: I.name }; notes.forEach(n => { n.xi = x; }); xis.push(x); continue; }
        const groups = new Map();
        const add = (g, n) => { if (!groups.has(g)) groups.set(g, []); groups.get(g).push(n); };
        if (I.eng === "DX7") {
            const vs = [...new Set(notes.map(n => n.vol))].sort((a, b) => a - b), nb = Math.min(4, vs.length);
            const band = v => Math.min(nb - 1, Math.floor(vs.indexOf(v) * nb / vs.length));
            for (const n of notes) add("v" + band(n.vol), n);
        } else if (I.eng === "TB") {
            for (const n of notes) add(n.chain.length || n.open ? "held" + (n.acc ? "a" : "") : "g" + Math.round(n.rowLen * 1000) + (n.acc ? "a" : ""), n);
        } else for (const n of notes) add("", n);
        for (const [g, ns] of groups) {
            const vel = I.eng === "DX7" ? ns.map(n => n.vol).sort((a, b) => a - b)[ns.length >> 1] : 127;
            const keys = [...new Set(ns.map(n => n.note))].sort((a, b) => a - b);
            if (I.eng === "FUS") {
                for (let i = 0; i < keys.length; i += KEYS) {
                    const part = keys.slice(i, i + KEYS), mine = ns.filter(n => part.includes(n.note));
                    const x = { kind: "render", I, notes: mine, group: g + (i ? "k" + i / KEYS : ""), vel, samples: part.map(k => ({ note: k, notes: mine.filter(n => n.note === k) })),
                        name: I.name + (keys.length > KEYS ? " " + (i / KEYS + 1) : ""), perKey: true };
                    mine.forEach(n => { n.xi = x; });
                    xis.push(x);
                }
                continue;
            }
            const x = { kind: "render", I, notes: ns, group: g, vel, samples: samplesOf(ns), name: I.name + (g ? " " + g.toUpperCase() : ""), held: !g.startsWith("g") };
            ns.forEach(n => { n.xi = x; });
            xis.push(x);
        }
    }
    if (F.budget) budget(xis, F, count);
    /* past 128: the variants merged first (DX7 bands, TB-303 row lengths and accents into a sibling, held with held), then
     * what is still over left out: the rendered ones played least first */
    const variant = x => x.kind === "render" && !x.perKey;
    while (xis.length > XM_INS) {
        let j = -1, into = null;
        for (let i = xis.length - 1; i >= 0 && j < 0; i--) {
            const x = xis[i];
            if (!variant(x)) continue;
            const sib = o => o !== x && variant(o) && o.I.key === x.I.key;
            into = xis.find(o => sib(o) && o.held === x.held) || xis.find(sib);
            if (into) j = i;
        }
        if (j < 0) break;
        const x = xis.splice(j, 1)[0];
        into.notes = into.notes.concat(x.notes);
        into.samples = samplesOf(into.notes);
        into.held = into.held || x.held;            /* (a held line kept held: a gated note gets its Kxx gate there) */
        x.notes.forEach(n => { n.xi = into; });
        count(T.MERGED);
    }
    if (xis.length > XM_INS) {
        const order = xis.map((_, i) => i).sort((a, b) => (xis[a].kind === "samp") - (xis[b].kind === "samp") || xis[a].notes.length - xis[b].notes.length);
        const out = new Set(order.slice(0, xis.length - XM_INS));
        count(T.INS, out.size);
        for (const i of out) for (const n of xis[i].notes) n.xi = null;
        for (let i = xis.length - 1; i >= 0; i--) if (out.has(i)) xis.splice(i, 1);
    }
    /* the sample instruments first, in their own order (their numbers kept where they can be), then the rendered ones */
    xis.sort((a, b) => (a.kind === "samp" ? 0 : 1) - (b.kind === "samp" ? 0 : 1) || (a.kind === "samp" ? a.I.key - b.I.key : 0));
    xis.forEach((x, i) => { x.num = i + 1; });
    return xis;
}
/* S3M's 99 instruments, MOD's 31 samples: the variants merged first, then the rendered ones coarser (a sample a key, an
 * octave, one for all; the instrument with the most first), then what is still over left out, the least played first
 * (a rendered instrument whole, a FUSION key alone, the sample instruments last) */
function budget(xis, F, count) {
    const n = () => xis.reduce((a, x) => a + (x.kind === "samp" ? 1 : x.samples.length), 0);
    const variant = x => x.kind === "render" && !x.perKey;
    const B = F.budget, past = `${F.what} PAST ${B}`;
    while (n() > B) {
        let j = -1, into = null;
        for (let i = xis.length - 1; i >= 0 && j < 0; i--) {
            const x = xis[i];
            if (!variant(x)) continue;
            const sib = o => o !== x && variant(o) && o.I.key === x.I.key;
            into = xis.find(o => sib(o) && o.held === x.held) || xis.find(sib);
            if (into) j = i;
        }
        if (j < 0) break;
        const x = xis.splice(j, 1)[0];
        into.notes = into.notes.concat(x.notes);
        into.samples = samplesOf(into.notes, into.coarse);
        into.held = into.held || x.held;
        x.notes.forEach(q => { q.xi = into; });
        count(`VARIANTS MERGED (PAST ${B} ${F.what})`);
    }
    while (n() > B) {
        let best = null;
        for (const x of xis) if (variant(x) && (x.coarse || 0) < 2 && x.samples.length > 1 && (!best || x.samples.length > best.samples.length)) best = x;
        if (!best) break;
        const was = best.samples.length;
        do { best.coarse = (best.coarse || 0) + 1; best.samples = samplesOf(best.notes, best.coarse); } while (best.samples.length >= was && best.coarse < 2);
        if (!best.transposed) { best.transposed = true; count("RENDERS TRANSPOSED"); }
    }
    while (n() > B) {
        const cand = [];
        for (const x of xis) {
            if (x.kind === "render" && x.perKey) for (const sm of x.samples) cand.push({ x, sm, s: 0, plays: sm.notes.length });
            else cand.push({ x, s: x.kind === "samp" ? 1 : 0, plays: x.notes.length });
        }
        if (!cand.length) break;
        cand.sort((a, b) => a.s - b.s || a.plays - b.plays);
        const low = cand[0];
        if (low.sm) {
            low.x.samples = low.x.samples.filter(s => s !== low.sm);
            low.sm.notes.forEach(q => { q.xi = null; });
            low.x.notes = low.x.notes.filter(q => q.xi);
            if (!low.x.samples.length) xis.splice(xis.indexOf(low.x), 1);
        } else {
            low.x.notes.forEach(q => { q.xi = null; });
            xis.splice(xis.indexOf(low.x), 1);
        }
        count(past);
    }
}

/* ---- rendering the samples ---- */
async function renderAll(L, D, xis, R0, o, counts) {
    const count = (k, n) => counts.set(k, (counts.get(k) || 0) + (n || 1));
    const all = xis.filter(x => x.kind === "render").reduce((a, x) => a + x.samples.length, 0) + xis.filter(x => x.kind === "samp" && !envDefault(x.I.s)).length;
    let done = 0;
    const tick = async () => { done++; if (o.progress) o.progress(done, all); await new Promise(r => setTimeout(r, 0)); };
    for (const x of xis) {
        if (x.kind === "samp") {
            x.rel = 0;
            if (!envDefault(x.I.s)) {
                x.env = R0.envelope(x.I.s, 3);
                /* (its release: from the note off until it falls under -60 dB, so a tail ringing on gets a channel of its own) */
                const offI = Math.round(3 / 0.005);
                let end = x.env.length;
                while (end > offI && x.env[end - 1] < 0.001) end--;
                x.rel = Math.max(0, (end - offI) * 0.005);
                await tick();
            }
            continue;
        }
        x.rel = 0;
        for (const sm of x.samples) {
            const first = sm.notes.reduce((a, n) => n.start < a.start ? n : a, sm.notes[0]);
            const timed = x.I.eng === "TB" || x.I.eng === "FUS", tempo = timed ? first.tempo : 250, ticks = timed ? first.speed : 1;
            if (x.I.eng === "FUS" && sm.notes.some(n => n.tempo !== tempo || n.speed !== ticks)) count(T.FUSTEMPO);
            let hold = 0;
            for (const n of sm.notes) {
                const up = Math.max(0, n.note - sm.note + n.up);
                hold = Math.max(hold, n.hold * Math.pow(2, up / 12));
            }
            if (hold > HOLD_MAX) { count(T.LONG, sm.notes.filter(n => n.hold > HOLD_MAX).length); hold = HOLD_MAX; }
            const gated = x.I.eng === "TB" && !x.held;
            sm.hold = gated ? null : hold;              /* (S3M, MOD: a note let go before it fades by volume slides) */
            const cmds = [];
            if (x.I.eng === "TB") { const acc = sm.notes[0].acc; if (x.held) cmds.push([acc ? 0xC2 : 0xC1, 0]); else if (acc) cmds.push([0xC0, 0]); }
            const secs = (gated ? first.rowLen : hold) + REL_MAX;
            const y = R0.run({ tempo, ticks, cells: [{ row: 0, note: sm.note, ins: x.I.key, vol: x.vel, cmds }], secs, hold: gated ? null : Math.max(hold, 0.01) });
            /* (a cell's volume is a gain on top of the DX7's band: taken back out, the volume column alone sets the level) */
            if (x.vel < 127 && x.vel > 0) { const g = 127 / x.vel; for (let i = 0; i < y.length; i++) y[i] *= g; }
            /* where it falls silent: 60 dB under its loudest */
            let peak = 0;
            for (const v of y) peak = Math.max(peak, Math.abs(v));
            let end = y.length;
            const floor = peak * 0.001, offAt = Math.round((gated ? first.rowLen / 2 : hold) * RATE);
            while (end > offAt && Math.abs(y[end - 1]) < floor) end--;
            end = Math.min(y.length, end + 64);
            sm.audio = y.subarray(0, end);
            sm.rel = Math.max(0, (end - offAt) / RATE);
            x.rel = Math.max(x.rel, sm.rel);
            if (!gated) {                           /* (the release's shape, from the longest held one) */
                const w = Math.round(RATE * 0.005), lv = [];
                for (let i = offAt; i + w <= end; i += w) { let e = 0; for (let j = i; j < i + w; j++) e += y[j] * y[j]; lv.push(Math.sqrt(e / w)); }
                if (lv.length && (!x.relCurve || sm.rel >= x.relLen)) { x.relCurve = lv.map(v => v / (lv[0] || 1)); x.relLen = sm.rel; }
            }
            await tick();
        }
    }
}
function envDefault(s) { const e = s.env; return e.r1 === 99 && e.r2 === 99 && e.r3 === 99 && e.r4 === 99 && e.l1 === 99 && e.l2 === 99 && e.l3 === 99 && e.l4 === 0; }

/* ---- the channels: a note that rings on stays, its track moves ---- */
function allocate(L, D, xis, counts, most) {
    const count = (k, n) => counts.set(k, (counts.get(k) || 0) + (n || 1));
    const ntr = D.ntr, cur = [], CH = most || XM_CH;  /* (a MOD of 4 tracks or fewer: 4 channels) */
    for (let k = 0; k < 16; k++) cur.push(k);
    const chEnd = new Array(XM_CH).fill(0), chNote = new Array(XM_CH).fill(null);
    const endOf = n => {
        const rel = n.xi ? n.xi.rel || 0 : 0, off = n.off != null ? n.off + rel : Infinity;
        return n.cut != null ? Math.min(n.cut, off) : off;
    };
    const cellCh = new Map(), curAt = [], bgAt = [];
    const lastOn = new Map();                       /* (a track's note playing) */
    for (const p of D.played) {
        for (const e of p.notes) {
            if (e.slid) continue;
            const n = e.n, k = e.k;
            const key = n.L + "," + k;
            let ch;
            if (cellCh.has(key)) {
                ch = cellCh.get(key);
                const was = chNote[ch];
                if (was && was !== n && was.track !== k ? endOf(was) > n.start : false) { was.cut = n.start; count(T.LOOPTAIL); }
            } else {
                const prev = lastOn.get(k);
                ch = cur[k];
                if (prev && prev.ch === ch && prev.rings && endOf(prev) > n.start) {
                    const used = new Set(cur.slice(0, ntr));
                    let free = -1;
                    for (let c = 0; c < CH; c++) if (!used.has(c) && chEnd[c] <= n.start) { free = c; break; }
                    if (free < 0) { prev.cut = n.start; count(T.TAILS); }
                    else ch = free;
                }
                cellCh.set(key, ch);
            }
            cur[k] = ch;
            n.ch = ch;
            chNote[ch] = n;
            lastOn.set(k, n);
        }
        if (p.first) curAt[p.L] = cur.slice(0, ntr);
        for (const e of p.notes) if (!e.slid) chEnd[e.n.ch] = Math.max(chEnd[e.n.ch], endOf(e.n));
        if (p.first) {
            const bg = [];
            for (let k = 0; k < ntr; k++) {
                const set = new Set();
                for (let c = 0; c < XM_CH; c++) { const n = chNote[c]; if (n && n.track === k && c !== cur[k] && endOf(n) > p.t) set.add(c); }
                bg.push([...set]);
            }
            bgAt[p.L] = bg;
        }
    }
    return { curAt, bgAt, used: D.notes.reduce((a, n) => n.ch != null ? Math.max(a, n.ch + 1) : a, ntr) };
}

/* ---- the cells ---- */
const MEM = { 0x01: "p1", 0x02: "p2", 0x03: "tp", 0x04: "vib", 0x05: "vs", 0x06: "vs", 0x0A: "vs", 0x07: "trem", 0x09: "ofs", 0x11: "gvs",
    0x19: "ps", 0x1B: "rtg", 0x1D: "trm" };
const EMEM = { 1: "e1", 2: "e2", 0xA: "ea", 0xB: "eb" };
function writeCells(L, D, xis, A, counts, fmt) {
    const count = (k, n) => counts.set(k, (counts.get(k) || 0) + (n || 1));
    const F = FMT[fmt || "xm"], lo = F.lo;
    /* (XM and MOD past 4: an even count of channels; S3M as many as are used; a MOD of 4 tracks or fewer: 4) */
    const nch = fmt === "s3m" ? Math.min(XM_CH, A.used) : fmt === "mod" && A.used <= 4 ? 4 : Math.min(XM_CH, (A.used + 1) & ~1);
    const S = L.S, ntr = D.ntr;
    const t0 = scaleTime(S.tempo, S.ticks, lo);
    const grid = D.rows.map(() => Array.from({ length: nch }, (_, ch) => ({ note: 0, ins: 0, vol: 0, fx: 0, fp: 0, has: 0, ch })));
    const chIns = new Array(nch).fill(-1), chVol = new Array(nch).fill(64), chPan = new Array(nch).fill(128);
    /* (after a key off, Kxx or ECx, XM's channel is silent until a note names its instrument again) */
    const dead = new Array(nch).fill(false);
    const kills = (fx, fp) => fx === 0x14 || (fx === 0x0E && fp >> 4 === 0xC);
    const mem = Array.from({ length: 16 }, () => ({}));
    for (const x of xis) {                          /* (each XM instrument's pan: the track that plays it most) */
        const c = new Map();
        for (const n of x.notes) c.set(n.track, (c.get(n.track) || 0) + 1);
        let best = 0, bt = 0;
        for (const [k, v] of c) if (v > best) { best = v; bt = k; }
        x.pan = S.mixer[bt][1];
    }
    const putFx = (cell, fx, fp) => { if (cell.has & 2) return false; cell.fx = fx; cell.fp = fp; cell.has |= 2; if (kills(fx, fp) && cell.ch != null) dead[cell.ch] = true; return true; };
    const putVol = (cell, v) => { if (cell.vol) return false; cell.vol = v; return true; };
    let tm = { scaled: t0.scaled, f: t0.f, tempo: S.tempo, ticks: S.ticks, speed: t0.speed };
    if (t0.scaled) count(t0.clamped ? T.CLAMP : T.TEMPO);
    let legPending = new Array(16).fill(false);
    const lastNote = new Array(16).fill(null), ts0 = k => lastNote[k];
    const xiOf = new Map();                         /* (a PT/FM instrument's XM one, for a cell naming it with no note) */
    for (const x of xis) if (!xiOf.has(x.I.key)) xiOf.set(x.I.key, x);
    /* (a volume slid or faded is not known any more: a cell naming its instrument names it again) */
    const slides = (fx, fp) => fx === 0x0A || fx === 0x05 || fx === 0x06 || (fx === 0x0E && (fp >> 4 === 0xA || fp >> 4 === 0xB));
    /* (a fade whose note was cut for want of a channel is not written: the track's next note has that channel) */
    const fading = n => n.fade && n.ch != null && n.ch < nch && !(n.cut != null && n.cut <= n.fade.at + 1e-9);
    const fadeRows = new Map();
    for (const n of D.notes) if (fading(n))
        for (const p of D.played) if (p.first && p.t >= n.fade.at - 1e-9 && p.t < n.fade.at + n.fade.x * n.fade.tick) {
            if (!fadeRows.has(p.L)) fadeRows.set(p.L, new Set());
            fadeRows.get(p.L).add(n.ch);
        }
    D.rows.forEach((RW, Lx) => {
        const row = grid[Lx], globals = [];
        for (const c of fadeRows.get(Lx) || []) chVol[c] = -2;   /* (-2: an old note's fade, not the track's volume: written over) */
        if (Lx === 0 && S.gvol !== 64) globals.push([0x10, S.gvol]);
        const curs = A.curAt[Lx] || [];
        /* the time commands first: they set the scaling the row's tick commands follow */
        RW.cells.forEach((c, k) => { if (!c) return; for (const [code, v] of c.cmds) if (code === 0x0F) {
            const tempo = !v ? S.tempo : v >= 0x20 ? v : tm.tempo, ticks = !v ? S.ticks : v < 0x20 ? v : tm.ticks;
            const was = scaleTime(tm.tempo, tm.ticks, lo), now = scaleTime(tempo, ticks, lo);
            tm = { scaled: now.scaled, f: now.f, tempo, ticks, speed: now.speed };
            if (now.scaled) count(now.clamped ? T.CLAMP : T.TEMPO);
            /* (the one the cell sets always written, as it is where a loop or a jump comes back; the other where it changes) */
            if (!v || v < 0x20 || now.speed !== was.speed) globals.push([0x0F, now.speed, k]);
            if (!v || v >= 0x20 || now.bpm !== was.bpm) globals.push([0x0F, now.bpm, k]);
        } else if (code === 0x10 || code === 0x11 || (code === 0x0E && v >> 4 === 0xE)) globals.push([code, v, k]); });
        /* the globals before the tracks' effects: on a channel with nothing this row (the last first), else in their own cell */
        {
            const busy = new Set();
            RW.cells.forEach((c, k) => { if (c) busy.add(curs[k] != null ? curs[k] : k); });
            for (const [k, b] of ((A.bgAt[Lx] || []).entries())) if (RW.cells[k] && RW.cells[k].cmds.length) for (const x of b) busy.add(x);
            for (const [fx, fp, k] of globals) {
                let ok = false;
                for (let c = nch - 1; c >= 0 && !ok; c--) if (!busy.has(c)) ok = putFx(row[c], fx, fp);
                const own = k != null ? (curs[k] != null ? curs[k] : k) : -1;
                if (!ok && own >= 0 && own < nch) ok = putFx(row[own], fx, fp);
                for (let c = nch - 1; c >= 0 && !ok; c--) ok = putFx(row[c], fx, fp);
                if (!ok) count(T.OVER);
            }
        }
        const sc = x => tm.f === 1 ? x : Math.max(0, Math.min(15, Math.round(x * tm.f)));
        /* (a tick in the row, ECx, EDx, Kxx: as PT/FM, at the row's last tick at most; XM never reaches a later one) */
        const inRow = x => Math.min(Math.max(0, tm.speed - 1), x);
        const scK = x => inRow(tm.f === 1 ? x : Math.max(0, Math.min(255, Math.round(x * tm.f))));
        for (let k = 0; k < ntr; k++) {
            const c = RW.cells[k], ch = curs[k] != null ? curs[k] : k;
            if (ch >= nch) continue;
            const cell = row[ch], e = RW.notes[k];
            if (e && e.n && !e.slid) lastNote[k] = e.n;
            const effects = [];
            let pan = null;
            if (c && c.note === OFF) {
                cell.note = 97; cell.has |= 1; dead[ch] = true;
                for (const b of (A.bgAt[Lx] || [])[k] || []) if (b < nch && !row[b].note) { row[b].note = 97; row[b].has |= 1; dead[b] = true; }
            } else if (c && !c.note && c.ins >= 0 && xiOf.get(c.ins)) {
                /* (an instrument with no note: its volume and pan back to its own, in XM as in PT/FM) */
                const xi = c.ins === (ts0(k) || {}).key && ts0(k).xi ? ts0(k).xi : xiOf.get(c.ins);
                cell.ins = xi.num; chIns[ch] = xi.num; dead[ch] = false;
                chVol[ch] = xi.kind === "samp" ? Math.min(64, xi.I.s.volume) : 64; chPan[ch] = xi.pan;
                const want = to64(RW.vol[k] * RW.level[k] / 127);
                if (want !== chVol[ch] && !has(c.cmds, 0x0C) && putVol(cell, 0x10 + want)) chVol[ch] = want;
                if (RW.pan[k] !== chPan[ch]) { pan = RW.pan[k]; chPan[ch] = pan; }
            } else if (e && e.n && e.n.xi !== undefined) {
                const n = e.n, xi = n.xi, pitch = e.slid ? (c ? c.note : n.pitch) : n.note;
                if (!xi) { /* (its instrument left out) */ }
                else if (pitch < 12 || pitch > 107) count(T.RANGE);
                else {
                    cell.note = pitch - 11; cell.has |= 1;
                    const tbSlide = e.slid && n.eng === "TB";
                    if (tbSlide) {
                        const ci = n.chain.findIndex(q => q.L === Lx), iv = Math.abs(pitch - (ci > 0 ? n.chain[ci - 1].note : n.note));
                        if (iv > 15) count(T.SLIDE);
                        putVol(cell, 0xF0 | Math.max(1, Math.min(15, iv)));
                    } else if (e.leg) {
                        effects.push([0x03, 0xFF]);
                        legPending[k] = true;
                    } else if (!e.slid) {
                        /* (the instrument written where XM's changes or the channel was let go; a cell naming it after its volume
                         * slid gets the volume back in the volume column, or, that taken, the instrument named again) */
                        let named = chIns[ch] !== xi.num || dead[ch];
                        const name = () => { named = true; dead[ch] = false; cell.ins = xi.num; chIns[ch] = xi.num; chVol[ch] = xi.kind === "samp" ? Math.min(64, xi.I.s.volume) : 64; chPan[ch] = xi.pan; };
                        if (named) name();
                        const reset = chVol[ch] < 0 && c && c.ins >= 0;
                        /* (a note naming nothing after a slide keeps the slid volume, in PT/FM as in XM: nothing to write) */
                        const keep = chVol[ch] === -1 && !named && !(c && (c.ins >= 0 || c.vol >= 0));
                        const want = to64(RW.vol[k] * RW.level[k] / 127);
                        if ((want !== chVol[ch] || reset) && !keep && !(c && has(c.cmds, 0x0C))) {
                            if (putVol(cell, 0x10 + want)) chVol[ch] = want;
                            else if (!named) { name(); if (want !== chVol[ch]) count(T.OVER); }
                        }
                        if (named && RW.pan[k] !== chPan[ch]) { pan = RW.pan[k]; chPan[ch] = pan; }
                    }
                    /* (a held TB-303 line: its gate closes half a row after its last note) */
                    const endL = n.chain.length ? n.chain[n.chain.length - 1].L : n.L;
                    if (n.eng === "TB" && xi.held && !n.open && Lx === endL) effects.push([0x14, Math.max(1, Math.floor(RW.speed * tm.f / 2))]);
                }
            }
            if (c && (!c.note || c.note === OFF) && c.vol >= 0) {   /* (a volume with no note) */
                const want = to64(c.vol * RW.level[k] / 127);
                if (putVol(cell, 0x10 + want)) chVol[ch] = want;
            }
            if (pan != null && !(c && has(c.cmds, 0x08))) effects.unshift([0x08, pan]);
            if (c) for (const [code, v0] of c.cmds) {
                let v = v0;
                if (code === 0x0B || code === 0x0D || code === 0x0F || (code >= 0xC0 && code <= 0xC2) || (code >= 0xD3 && code <= 0xD7)) continue;
                if (code === 0x10 || code === 0x11 || (code === 0x0E && v >> 4 === 0xE)) continue;   /* (placed above) */
                if (code >= 0x40 && code <= 0x7F) { count(T.PARAM); continue; }
                if (code === 0x80) continue;
                if (code >= 0x81 && code <= 0xBF) { count(T.FX); continue; }
                if (code >= 0xC3 && code <= 0xD2) { count(T.PUNCH); continue; }
                if (code === 0x22) { count(T.Y); continue; }
                if (code === 0x09 && e && e.n && e.n.xi && e.n.xi.kind === "render") { count(T.OFS); continue; }
                if (code >= 0x24 && code <= 0x2D) {
                    const vc = (0x60 + ((code - 0x24) << 4)) | (v & 15);
                    if (putVol(cell, vc)) continue;
                    const tw = { 0x24: [0x0A, v & 15], 0x25: [0x0A, (v & 15) << 4], 0x26: [0x0E, 0xB0 | (v & 15)], 0x27: [0x0E, 0xA0 | (v & 15)],
                        0x28: [0x04, (v & 15) << 4], 0x29: [0x04, v & 15], 0x2A: [0x08, (v & 15) * 17], 0x2D: [0x03, (v & 15) << 4] }[code];
                    if (tw) effects.push(tw); else count(T.OVER);
                    continue;
                }
                let fx = code;
                if (code === 0x1E && fmt !== "s3m") {   /* (U: fine vibrato as 4xy at a quarter of its depth; S3M has U) */
                    const y = v & 15, y4 = y ? Math.max(1, Math.round(y / 4)) : 0;
                    if (y && y4 * 4 !== y) count(T.U);
                    fx = 0x04; v = (v & 0xF0) | y4;
                }
                if (fx === 0x08) {                  /* (a pan the channel has already: nothing to write) */
                    if (v === chPan[ch]) continue;
                    chPan[ch] = v;
                }
                if (fx === 0x0C) {                  /* (a set volume at the track's level) */
                    const lvl = RW.level[k];
                    v = to64(vol127(v) * lvl / 127);
                    chVol[ch] = v;
                }
                if (fx === 0x0E) {                  /* (the tick commands follow a scaled speed) */
                    const sub = v >> 4;
                    if (sub === 0xC || sub === 0xD) v = (sub << 4) | inRow(sc(v & 15));
                    else if (sub === 0x9) v = (sub << 4) | sc(v & 15);
                    else if (sub === 4 || sub === 7 || sub === 3 || sub === 5) mem[k]["w" + sub] = v & 15;
                }
                if (fx === 0x14) v = scK(v);
                if (fx === 0x1B) v = (v & 0xF0) | sc(v & 15);
                if (fx === 0x1D) v = (sc(v >> 4) << 4) | sc(v & 15);
                if ((fx === 0x0A || fx === 0x05 || fx === 0x06 || fx === 0x07 || fx === 0x1D) && RW.level[k] < 127) count(T.LEVEL);
                /* (a parameter that leans on the channel's memory, written out where the track moved) */
                const mk = fx === 0x0E ? EMEM[v >> 4] : MEM[fx];
                if (mk) {
                    const m = mem[k][mk], low = fx === 0x0E ? (v & 15) : v;
                    if (!low && m && m.ch !== ch) v = fx === 0x0E ? (v & 0xF0) | m.v : m.v;
                    else if (low) mem[k][mk] = { v: low, ch };
                    if ((fx === 0x04 || fx === 0x07) && m && m.ch !== ch && v) {
                        if (!(v >> 4)) v |= m.v & 0xF0;
                        if (!(v & 15)) v |= m.v & 15;
                    }
                }
                if (fx === 0x03 && legPending[k]) { if (!v && mem[k].tp) v = mem[k].tp.v; legPending[k] = false; }
                effects.push([fx, v]);
            }
            for (const [fx, fp] of effects) if (slides(fx, fp)) chVol[ch] = -1;
            if (cell.vol >= 0x60 && cell.vol < 0xA0) chVol[ch] = -1;
            for (const [fx, fp] of effects) if (!putFx(cell, fx, fp)) {
                /* (no room for the effect: it, or the one there, to the volume column where it has a twin) */
                const twin = (f, p) => f === 0x0A && !(p >> 4) ? 0x60 | p : f === 0x0A && !(p & 15) ? 0x70 | p >> 4 : f === 0x08 ? 0xC0 | Math.round(p / 17)
                    : f === 0x03 && p ? 0xF0 | Math.max(1, Math.min(15, p >> 4)) : -1;
                const mine = twin(fx, fp), there = twin(cell.fx, cell.fp);
                if (mine >= 0 && putVol(cell, mine)) continue;
                if (there >= 0 && putVol(cell, there)) { cell.fx = fx; cell.fp = fp; if (kills(fx, fp)) dead[cell.ch] = true; continue; }
                count(T.OVER);
            }
            /* ===, Kxx and ECx reach the track's other channels */
            if (c) for (const [code, v] of c.cmds) if (code === 0x14 || (code === 0x0E && v >> 4 === 0xC))
                for (const b of (A.bgAt[Lx] || [])[k] || []) if (b < nch && !putFx(row[b], code, code === 0x0E ? (0xC0 | inRow(sc(v & 15))) : scK(v))) count(T.OVER);
        }
    });
    /* \xx: volume slides on the fading note's channel, over its ticks */
    for (const n of D.notes) if (fading(n)) {
        const v0 = to64(n.vol), ticks = n.fade.x;
        let Ls = D.played.filter(p => p.first && p.t >= n.fade.at - 1e-9 && p.t < n.fade.at + ticks * n.fade.tick).map(p => p.L);
        if (!Ls.length) continue;
        const per = Math.max(1, ...Ls.map(Lx => D.rows[Lx].speed - 1)), y = Math.max(1, Math.min(15, Math.ceil(v0 / (Ls.length * per))));
        for (const Lx of Ls) if (!putFx(grid[Lx][n.ch], 0x0A, y)) count(T.OVER);
    }
    return { grid, nch, t0 };
}

/* ---- the file ---- */
function packPattern(rows) {
    const out = [];
    for (const row of rows) for (const c of row) {
        const parts = [], mask = (c.note ? 1 : 0) | (c.ins ? 2 : 0) | (c.vol ? 4 : 0) | (c.has & 2 && (c.fx || c.fp) ? 8 : 0) | (c.has & 2 && c.fp ? 16 : 0);
        if (c.note) parts.push(c.note);
        if (c.ins) parts.push(c.ins);
        if (c.vol) parts.push(c.vol);
        if (mask & 8) parts.push(c.fx);
        if (mask & 16) parts.push(c.fp);
        if (mask === 31) out.push(...parts);
        else out.push(0x80 | mask, ...parts);
    }
    return out;
}
class Writer {
    constructor() { this.b = []; }
    u8(v) { this.b.push(v & 255); }
    u16(v) { this.u8(v); this.u8(v >> 8); }
    u32(v) { this.u16(v & 0xFFFF); this.u16(v >>> 16); }
    str(s, n) { for (let i = 0; i < n; i++) this.u8(i < s.length ? s.charCodeAt(i) & 0x7F : 0); }
    bytes(a) { for (const v of a) this.b.push(v & 255); }
}
function xmSample(w, sm) {                          /* the 40-byte header; the data apart */
    const d = sm.data, bits16 = d instanceof Int16Array;
    const len = d.length * (bits16 ? 2 : 1);
    w.u32(len);
    w.u32((sm.loopStart || 0) * (bits16 ? 2 : 1));
    w.u32((sm.loopLen || 0) * (bits16 ? 2 : 1));
    w.u8(Math.max(0, Math.min(64, sm.vol)));
    w.u8(sm.fine & 255);
    w.u8((sm.loop || 0) | (bits16 ? 16 : 0));
    w.u8(sm.pan);
    w.u8(sm.rel & 255);
    w.u8(0);
    w.str(sm.name || "", 22);
}
function deltas(w, d) {
    let last = 0;
    if (d instanceof Int16Array) for (const v of d) { w.u16((v - last) & 0xFFFF); last = v; }
    else for (const v of d) { w.u8((v - last) & 0xFF); last = v; }
}
/* the relative note and finetune that play a sample of rate `rate` at MIDI note `base` + (tune - 128) / 128 */
function pitchOf(rate, base, tune) {
    const s = (60 - base) + (tune - 128) / 128 + 12 * Math.log2(rate / 8363);
    let x = Math.round(s * 128), rel = Math.floor(x / 128), fine = x - rel * 128;
    if (fine > 127) { fine -= 128; rel++; }
    return { rel: Math.max(-96, Math.min(95, rel)), fine };
}

async function exportSong(st, side, song, o) {
    o = o || {};
    instCache.clear();
    const counts = new Map(), count = (k, n) => counts.set(k, (counts.get(k) || 0) + (n || 1));
    const fmt = o.format || "xm";
    if (!FMT[fmt]) throw new Error("no such format: " + fmt);
    const L = load(st, side, song), S = L.S;
    const D = dryRun(L, counts, fmt);
    const xis = planInstruments(L, D, counts, fmt);
    const fxs = R.fxOn(S.fx);
    if (fxs & ~(1 << 7)) count(T.SONGFX);
    /* the render's numbers: free ones among the image's */
    const tk = M.taken(L.items), free = (set, n, most) => { const r = []; for (let i = (most || 0xF0) - 1; i >= 0 && r.length < n; i--) if (!set.has(i)) r.push(i); return r; };
    const fp = free(tk.p, 12), nums = { song: free(tk.s || new Set(), 1)[0], cart: free(tk.c, 1)[0], sample: free(new Set([...L.samples.keys()]), 1, 256)[0],
        empty: fp[0], pats: fp.slice(1) };
    if (nums.song == null) nums.song = free(new Set(L.items.filter(i => i.kind === K.SONG).map(i => i.num)), 1)[0];
    const needRender = xis.some(x => x.kind === "render" || (x.kind === "samp" && !envDefault(x.I.s)));
    let R0 = null;
    if (needRender) {
        if (!o.wasm) throw new Error("no WebAssembly to render with");
        R0 = await Renderer.make(o.wasm, L, nums);
        R0.calibrate();
        await renderAll(L, D, xis, R0, o, counts);
    }
    const A = allocate(L, D, xis, counts, fmt === "mod" && D.ntr <= 4 ? 4 : 0);
    const W = writeCells(L, D, xis, A, counts, fmt);
    /* the order: a segment a stretch of rows as played; the loop's start a segment's start */
    const segs = [];
    for (const sg of D.segs) {
        let cur = [];
        for (const Lx of sg.Ls) { if (Lx === D.loopTo && cur.length) { segs.push(cur); cur = []; } cur.push(Lx); }
        if (cur.length) segs.push(cur);
    }
    /* one gain for every sample: the loudest render at full scale at most (the balance kept, nothing clipped) */
    let G = 1;
    for (const x of xis) if (x.kind === "render") for (const sm of x.samples) {   /* (at the rate written: resampling can overshoot) */
        const snd = { rate: RATE, channels: 1, length: sm.audio.length, ch: [sm.audio] };
        sm.rate = Math.max(22050, ED.conv.suggestRate ? ED.conv.suggestRate(snd) : RATE);
        sm.y = ED.conv.resample ? ED.conv.resample(sm.audio, RATE, sm.rate) : sm.audio;
        for (const v of sm.y) G = Math.min(G, R0.k / Math.max(1e-9, Math.abs(v)));
    }
    for (const x of xis) if (x.kind === "samp" && x.I.s.level > 0) {       /* (a sample made louder by its LEVEL) */
        const it = L.samples.get(x.I.s.sample), smp = it ? R.unpackSample(it.recs[0].payload) : null;
        if (!smp || !smp.entry) continue;
        const d = R.ptrDecode(smp.audio), full = d.bits === 8 ? 128 : 32768, g = Math.pow(10, x.I.s.level / 2 / 20);
        let pk = 0;
        for (let i = x.I.s.start; i < Math.min(x.I.s.end, d.samples.length); i++) pk = Math.max(pk, Math.abs(d.samples[i]));
        if (pk) G = Math.min(G, full / (pk * g));
    }
    if (G < 1) G *= 0.999;
    /* the instruments' samples */
    for (const x of xis) {
        if (x.kind === "samp") {
            const s = x.I.s, it = L.samples.get(s.sample), smp = it ? R.unpackSample(it.recs[0].payload) : null;
            let data = new Int8Array(0), rate = 8363;
            if (smp && smp.entry) {
                const d = R.ptrDecode(smp.audio), a = Math.min(s.start, d.samples.length), b = Math.max(a, Math.min(s.end || d.samples.length, d.samples.length));
                const gain = Math.pow(10, (s.level || 0) / 2 / 20) * G;
                rate = smp.entry.rate;
                if (d.bits === 8 && !s.level && G === 1) data = Int8Array.from(d.samples.subarray(a, b), v => v);
                else {
                    data = new Int16Array(b - a);
                    let clip = false;
                    for (let i = a; i < b; i++) {
                        let v = Math.round(d.samples[i] * (d.bits === 8 ? 256 : 1) * gain);
                        if (v > 32767 || v < -32768) { clip = true; v = Math.max(-32768, Math.min(32767, v)); }
                        data[i - a] = v;
                    }
                    if (clip) count(T.CLIP);
                }
                if (s.loop && s.loop_end > s.loop_start + 1 && s.end > s.loop_end + 1) count(T.LOOPEND);
            }
            const p = pitchOf(rate, s.base_note, s.tune);
            const ls = Math.max(0, s.loop_start - s.start), le = Math.min(data.length, s.loop_end - s.start);
            const lp = s.loop && le > ls + 1;
            x.xs = [{ data, vol: Math.min(64, s.volume), pan: x.pan, rel: p.rel, fine: p.fine, loop: lp ? (s.loop === 2 ? 2 : 1) : 0,
                loopStart: lp ? ls : 0, loopLen: lp ? le - ls : 0, name: x.name, pitch: { rate, b: s.base_note, tune: s.tune } }];
            x.keymap = new Array(96).fill(0);
            if (x.env) { x.envPts = envPoints(x.env, 3, W.t0.bpm); x.envSus = x.envPts.envSus; }
        } else {
            x.xs = [];
            x.keymap = new Array(96).fill(0);
            for (const sm of x.samples) {
                const rate = sm.rate, y = sm.y;
                const data = new Int16Array(y.length);
                let clip = false;
                for (let i = 0; i < y.length; i++) {
                    let v = Math.round(y[i] / R0.k * G * 32768);
                    if (v > 32767 || v < -32768) { clip = true; v = Math.max(-32768, Math.min(32767, v)); }
                    data[i] = v;
                }
                if (clip) count(T.CLIP);
                const p = pitchOf(rate, sm.note, 128);
                x.xs.push({ data, vol: 64, pan: x.pan, rel: p.rel, fine: p.fine, loop: 0, name: R.noteName(sm.note), pitch: { rate, b: sm.note, tune: 128 } });
            }
            /* the key map: a sample a key (FUSION) or the nearest; a note the song plays goes to the sample it was rendered
             * with (its hold measured on it: an octave's C sits as far from the octave below's sample as from its own) */
            for (let key = 0; key < 96; key++) {
                const midi = key + 12;
                let bi = x.samples.findIndex(sm => sm.notes && sm.notes.some(n => n.note === midi)), bd = 1e9;
                if (bi < 0) x.samples.forEach((sm, i) => { const d = Math.abs(sm.note - midi) + (sm.note > midi ? 0.1 : 0); if (d < bd) { bd = d; bi = i; } });
                x.keymap[key] = bi;
            }
            if (x.held !== false && x.relCurve) { x.envPts = releasePoints(x.relCurve, W.t0.bpm); x.envSus = 0; }
        }
    }
    if (fmt !== "xm") return ED.xmClassic.write({ fmt, L, D, xis, A, W, segs, G, counts, T, R0 });
    const patKeys = new Map(), pats = [], order = [];
    let restart = 0;
    /* (a loop back to a later position: also a Bxx on the song's last row, for the players that ignore the restart) */
    const back = D.stop || D.loopTo == null ? -1 : segs.findIndex(sg => sg[0] === D.loopTo);
    if (back > 0 && segs.length <= XM_ORDER) {
        const last = W.grid[segs[segs.length - 1][segs[segs.length - 1].length - 1]];
        let ok = false;
        for (let c = W.nch - 1; c >= 0 && !ok; c--) if (!(last[c].has & 2)) { last[c].fx = 0x0B; last[c].fp = back; last[c].has |= 2; ok = true; }
        if (!ok) count(T.OVER);
    }
    /* (past 256 positions or patterns the song is cut there: STOP's row kept within both) */
    const limP = XM_PATS - (D.stop ? 1 : 0), limO = XM_ORDER - (D.stop ? 1 : 0);
    for (let i = 0; i < segs.length; i++) {
        const sg = segs[i];
        const bytes = packPattern(sg.map(Lx => W.grid[Lx])), key = sg.length + ":" + bytes.join(",");
        let num = patKeys.get(key);
        if (order.length >= limO) { count(T.ORDER, segs.length - i); break; }
        if (num == null && pats.length >= limP) { count(T.PATS, segs.length - i); break; }
        if (sg[0] === D.loopTo) restart = order.length;
        if (num == null) { num = pats.length; patKeys.set(key, num); pats.push({ rows: sg.length, bytes }); }
        order.push(num);
    }
    if (D.stop) {                                   /* (STOP: a row of note offs that jumps to itself) */
        const row = Array.from({ length: W.nch }, () => ({ note: 97, ins: 0, vol: 0, fx: 0, fp: 0, has: 1 }));
        row[0].fx = 0x0B; row[0].fp = Math.min(255, order.length); row[0].has |= 2;
        pats.push({ rows: 1, bytes: packPattern([row]) });
        restart = order.length;
        order.push(pats.length - 1);
    }
    /* the file */
    const w = new Writer();
    w.str("Extended Module: ", 17);
    w.str((S.name || "PT/FM SONG").slice(0, 20), 20);
    w.u8(0x1A);
    w.str("PT/FM", 20);
    w.u16(0x0104);
    w.u32(276);
    w.u16(order.length);
    w.u16(restart);
    w.u16(W.nch);
    w.u16(Math.min(XM_PATS, pats.length));
    w.u16(xis.length);
    w.u16(S.flags & R.SONG_LINEAR ? 1 : 0);
    w.u16(W.t0.speed);
    w.u16(W.t0.bpm);
    for (let i = 0; i < 256; i++) w.u8(i < order.length ? order[i] : 0);
    for (const p of pats.slice(0, XM_PATS)) {
        w.u32(9); w.u8(0); w.u16(p.rows); w.u16(p.bytes.length); w.bytes(p.bytes);
    }
    for (const x of xis) {
        const at = w.b.length;
        w.u32(263);
        w.str(x.name || "", 22);
        w.u8(0);
        w.u16(x.xs.length);
        w.u32(40);
        w.bytes(x.keymap);
        const pts = x.envPts || [];
        for (let i = 0; i < 12; i++) { const p = pts[i] || [0, 0]; w.u16(p[0]); w.u16(p[1]); }
        for (let i = 0; i < 12; i++) { w.u16(0); w.u16(0); }
        w.u8(pts.length); w.u8(0);
        w.u8(x.envSus || 0); w.u8(0); w.u8(0);
        w.u8(0); w.u8(0); w.u8(0);
        w.u8(pts.length ? 1 | 2 : 0); w.u8(0);
        w.u8(0); w.u8(0); w.u8(0); w.u8(0);
        w.u16(0);
        while (w.b.length < at + 263) w.u8(0);
        for (const sm of x.xs) xmSample(w, sm);
        for (const sm of x.xs) deltas(w, sm.data);
    }
    const bytes = Uint8Array.from(w.b);
    const list = [...counts.entries()];
    const name = (S.name || "SONG").trim() + ".xm";
    const size = bytes.length >= 1 << 20 ? (bytes.length / (1 << 20)).toFixed(1) + " MB" : Math.ceil(bytes.length / 1024) + " KB";
    const text = "EXPORTED: " + name + ", " + size + (list.length ? " · LEFT OUT OR APPROXIMATED: " + list.map(([k, n]) => n + " × " + k).join(", ") : "");
    return { bytes, name, counts: list, text, channels: W.nch, patterns: pats.length, order, restart, instruments: xis, dry: D, gain: G, k: R0 ? R0.k : null };
}
/* an envelope as heard (levels every 5 ms) -> up to 12 points, the sustain at the note off */
function envPoints(lv, hold, bpm) {
    const ticks = s => Math.round(s * bpm / 2.5), offI = Math.round(hold / 0.005), lvl = v => Math.round(Math.min(1, v) * 64);
    /* (the release can show a block early: the held level is read 30 ms before the note off) */
    const susI = Math.max(0, offI - 6), pre = lv.slice(0, susI + 1), post = lv.slice(offI);
    const pts = [];
    for (const i of simplify(pre, 6)) {
        const t = ticks(i * 0.005);
        if (pts.length && t <= pts[pts.length - 1][0]) {                 /* (one point a tick: the later, the first kept at 0) */
            if (pts.length > 1) pts[pts.length - 1] = [pts[pts.length - 1][0], lvl(pre[i])];
            else pts.push([t + 1, lvl(pre[i])]);
            continue;
        }
        pts.push([t, lvl(pre[i])]);
    }
    const ts = ticks(hold);
    if (pts.length && pts[pts.length - 1][0] >= ts) pts.pop();
    pts.push([ts, lvl(pre[susI])]);
    const sus = pts.length - 1;
    for (const i of simplify(post, 11 - pts.length + 1).slice(1)) {     /* (room left for the closing 0) */
        const t = Math.max(ticks((offI + i) * 0.005), pts[pts.length - 1][0] + 1);
        pts.push([t, lvl(post[i])]);
    }
    if (pts[pts.length - 1][1]) pts.push([pts[pts.length - 1][0] + 1, 0]);
    if (pts.length > 12) { pts.length = 12; pts[11][1] = 0; }
    pts.envSus = sus;
    return pts;
}
/* the release: full while held, then the measured fall -> points, the sustain at the first */
function releasePoints(curve, bpm) {
    const ticks = s => Math.round(s * bpm / 2.5), idx = simplify(curve, 11);
    const pts = [[0, 64]];
    for (const i of idx.slice(1)) pts.push([Math.max(pts[pts.length - 1][0] + 1, ticks(i * 0.005)), Math.round(Math.min(1, curve[i]) * 64)]);
    if (pts[pts.length - 1][1] !== 0) pts.push([pts[pts.length - 1][0] + 1, 0]);
    return pts.slice(0, 12);
}

ED.xm = { exportSong, scaleTime, pitchOf, T, Writer, envDefault };
})(globalThis.ED = globalThis.ED || {});
