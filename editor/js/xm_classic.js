/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* S3M and MOD export (specs/editor.md, Export: XM, S3M, MOD): the XM export's work (ED.xm: the dry run, the renders,
 * the channels, the cells as XM would have them) written as a Scream Tracker 3 module or a ProTracker one.
 *   ED.xmClassic.write(ctx) -> { bytes, name, counts, text, ... }, called by ED.xm.exportSong with o.format "s3m" or "mod".
 * The XM cells are read as an XM player would play them, channel by channel (the instrument, the volume, the pan, each
 * effect's memory), and written as the format says: each sample an instrument of its own (S3M) or a sample (MOD); no
 * envelopes, so a note let go before its sample's own release fades by volume slides along the release's measured
 * curve; no volume column in MOD (a sample's default volume, Cxx, or the row before); every parameter in full; slides
 * on Amiga periods, their speeds rescaled for the note's pitch; patterns of 64 rows. */
(function (ED) {
"use strict";
const R = ED.rec;
const MOD_PER = [856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453, 428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113];
const MOD_MAX = 131070, S3M_CUT = 254;
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));

/* an XM effect's memory (as IBXM keeps it): the parameter 0 means the last one given */
function famOf(fx, fp) {
    switch (fx) {
        case 0x01: return "p1"; case 0x02: return "p2"; case 0x03: return "tp"; case 0x04: case 0x1E: return "vib";
        case 0x05: case 0x06: case 0x0A: return "vs"; case 0x07: return "trem"; case 0x09: return "ofs"; case 0x11: return "gvs";
        case 0x19: return "ps"; case 0x1B: return "rtg"; case 0x1D: return "trm";
        case 0x0E: return { 1: "e1", 2: "e2", 0xA: "ea", 0xB: "eb" }[fp >> 4] || null;
        case 0x21: return { 1: "x1", 2: "x2" }[fp >> 4] || null;
    }
    return null;
}
/* -> the parameter in full, or -1 (nothing to do: no memory yet) */
function resolve(mem, fx, fp) {
    const f = famOf(fx, fp);
    if (!f) return fp;
    if (f === "vib" || f === "trem") {
        const m = mem[f] || 0;
        let v = fp;
        if (!(v >> 4)) v |= m & 0xF0;
        if (!(v & 15)) v |= m & 15;
        mem[f] = v;
        return (v >> 4) && (v & 15) ? v : -1;   /* (a speed or depth of 0 moves nothing; written, it would read as memory) */
    }
    const sub = fx === 0x0E || fx === 0x21, low = sub ? fp & 15 : fp;
    if (low) { mem[f] = low; return fp; }
    if (mem[f] == null) return -1;
    return sub ? (fp & 0xF0) | mem[f] : mem[f];
}
/* a volume after a row of an effect, as IBXM plays it (XM and S3M alike; fast: S3M's fast slides) */
function slideVol(v, kind, p, spd, fast) {
    const ticks = Math.max(0, spd - 1) + (fast ? 1 : 0);
    if (kind === "vs") {
        const up = p >> 4, down = p & 15;
        if (down === 15 && up > 0) return clamp(v + up, 0, 64);
        if (up === 15 && down > 0) return clamp(v - down, 0, 64);
        return clamp(v + (up - down) * ticks, 0, 64);
    }
    if (kind === "fu") return clamp(v + p, 0, 64);
    if (kind === "fd") return clamp(v - p, 0, 64);
    return v;
}

function write(ctx) {
    const { fmt, L, D, xis, W, segs, counts, T } = ctx;
    const mod = fmt === "mod", S = L.S, NAME = mod ? "MOD" : "S3M";
    const count = (k, n) => counts.set(k, (counts.get(k) || 0) + (n || 1));
    const notes = [];
    const linear = !!(S.flags & R.SONG_LINEAR), fast = !mod && !!(S.flags & R.SONG_FAST_VOL);
    const C = {
        OVER: `COMMANDS OVER ${NAME}'S CELL`, RANGE: mod ? "NOTES OUTSIDE C-1 TO B-3" : "NOTES OUTSIDE C-0 TO B-7",
        ORDER: `POSITIONS PAST ${mod ? 127 : 256}`, PATS: `PATTERNS PAST ${mod ? 128 : 100}`, NOFX: `EFFECTS ${NAME} HAS NOT`,
        LINEAR: "LINEAR SLIDES APPROXIMATED", PING: "PING-PONG LOOPS AS FORWARD", PANS: "PANS (A 4-CHANNEL MOD PLAYS AMIGA'S)",
        GVOL: "GLOBAL VOLUME CHANGES", LONG: "SAMPLES CUT AT 128 KB", LOOP64: "PATTERN LOOPS ACROSS 64 ROWS",
        FADE: "FADES WITH NO ROOM IN THEIR CELLS", KEYS: "FUSION KEYS LEFT OUT", OFFS: "SAMPLE OFFSETS PAST 9FF"
    };
    {   /* (what XM's cell had no room for is lost here too: under this format's name) */
        const xo = counts.get(T.OVER);
        if (xo) { counts.delete(T.OVER); count(C.OVER, xo); }
    }
    const nch = W.nch, grid = W.grid, four = mod && nch === 4;
    const LO = mod ? 48 : 12, HI = mod ? 83 : 107;
    const base = mod ? (four ? 8287 : 8363) : 8363;
    const gv = mod ? S.gvol / 64 : 1;               /* (MOD: the global volume built into every volume) */
    let usedSlide = false;

    /* ---- the samples: each XM instrument's, in order; their pitch ---- */
    const smp = [];
    for (const x of xis) {
        x.base = smp.length;
        x.xs.forEach((xs, k) => smp.push({ x, xs, k, sm: x.samples ? x.samples[k] : null }));
        /* (a note's sample: the nearest; a FUSION's key only its own) */
        x.kmap = x.keymap.map((i, key) => x.perKey && !x.samples.some(sm => sm.note === key + 12) ? -1 : i);
    }
    const pitches = x => {
        const p = [];
        for (const n of x.notes) { p.push(n.note, n.note + (n.up || 0)); for (const c of n.chain) p.push(c.note); }
        return p.length ? p : [60];
    };
    const rateOf = x => {                           /* (a sample instrument's own rate: PT/FM's period for it) */
        if (x.srcRate) return x.srcRate;
        const it = L.samples.get(x.I.s.sample), s = it ? R.unpackSample(it.recs[0].payload) : null;
        return (x.srcRate = s && s.entry ? s.entry.rate : 8363);
    };
    if (!mod) {
        const c2 = (P, off) => P.rate * Math.pow(2, (60 - P.b + (P.tune - 128) / 128 - off) / 12);
        for (const x of xis) {
            const ps = pitches(x);
            let best = null;
            for (const off of [0, 12, -12, 24, -24, 36, -36, 48, -48, 60, -60]) {
                if (!x.xs.every(xs => c2(xs.pitch, off) <= 65535 && c2(xs.pitch, off) >= 32)) continue;
                const out = ps.filter(m => m + off < LO || m + off > HI).length;
                if (!best || out < best.out) best = { off, out };
            }
            const off = best ? best.off : 0;
            for (const e of smp) if (e.x === x) { e.off = off; e.c2spd = clamp(Math.round(c2(e.xs.pitch, off)), 1, 65535); e.ratio = 1; }
        }
    } else {
        const fit = (list, off) => list.every(m => m + off >= LO && m + off <= HI);
        for (const x of xis) {
            const ps = pitches(x), mine = smp.filter(e => e.x === x);
            if (x.kind === "render") {
                /* the highest octave holding all its notes, one offset for the instrument; past three octaves one a sample */
                let off = null;
                for (let o = 48; o >= -48 && off == null; o -= 12) if (fit(ps, o)) off = o;
                for (const e of mine) {
                    let o = off;
                    const own = e.sm.notes.map(n => n.note);
                    if (o == null) { for (let q = 48; q >= -48 && o == null; q -= 12) if (fit(own, q)) o = q; }
                    if (o == null) { o = 0; while (Math.max(...own) + o > HI) o -= 12; while (Math.min(...own) + o < LO - 11) o += 12; }
                    const len = o2 => e.xs.data.length * base * Math.pow(2, (e.sm.note + o2 - 60) / 12) / e.xs.pitch.rate;
                    while (len(o) > MOD_MAX && Math.min(...own) + o - 12 >= LO) o -= 12;
                    e.off = o; e.fine = 0; e.ratio = base * Math.pow(2, (e.sm.note + o - 60) / 12) / e.xs.pitch.rate;
                }
            } else {
                const e = mine[0], P = e.xs.pitch;
                const E = 60 - P.b + (P.tune - 128) / 128 + 12 * Math.log2(P.rate / base);
                const ft = Math.round(E * 8), r = E - ft / 8;
                let ratio = Math.abs(r) > 0.01 ? Math.pow(2, -r / 12) : 1, off, f;
                if (ft >= -8 && ft <= 7) { off = 0; f = ft; } else { off = Math.round(ft / 8); f = ft - 8 * off; }
                /* (its notes into ProTracker's three octaves by octaves: the sample resampled by as much) */
                let best = null;
                for (let k = -4; k <= 4; k++) {
                    const inr = ps.filter(m => m + off + 12 * k >= LO && m + off + 12 * k <= HI).length;
                    const long = e.xs.data.length * ratio * Math.pow(2, k) > MOD_MAX;
                    const score = inr * 2 - (long ? 1 : 0) + (k === 0 ? 0.5 : 0);
                    if (!best || score > best.score) best = { k, score };
                }
                e.off = off + 12 * best.k; e.fine = f; e.ratio = ratio * Math.pow(2, best.k);
            }
        }
    }
    /* the periods: the written note's (IBXM's internal Amiga period) and PT/FM's own, for the slides' rescaling */
    const perW = (si, w) => mod ? 1712 * Math.pow(2, -(w - 60 + smp[si].fine / 8) / 12) : 1712 * 8363 / (smp[si].c2spd * Math.pow(2, (w - 60) / 12));
    const perP = (x, m) => {
        if (x.I.eng === "SAMP") { const s = x.I.s; return 1712 * 8363 / (rateOf(x) * Math.pow(2, (m - s.base_note + (s.tune - 128) / 128) / 12)); }
        return 1712 * Math.pow(2, -(m - 60) / 12);
    };

    /* ---- the rows: the written speed of each, the time of each as first played ---- */
    const firsts = [];
    for (const p of D.played) if (p.first) firsts[p.L] = p;
    const spdW = [];
    {
        let sp = W.t0.speed;
        for (let Lx = 0; Lx < D.rows.length; Lx++) {
            for (const c of grid[Lx]) if (c.has & 2 && c.fx === 0x0F && c.fp && c.fp < 0x20) sp = c.fp;
            spdW[Lx] = sp;
        }
    }
    const byTime = firsts.filter(Boolean).sort((a, b) => a.t - b.t);
    const rowAt = t => {
        let lo = 0, hi = byTime.length - 1, r = null;
        while (lo <= hi) { const mid = (lo + hi) >> 1; if (byTime[mid].t <= t + 1e-9) { r = byTime[mid]; lo = mid + 1; } else hi = mid - 1; }
        return r && t < r.t + r.rowLen - 1e-9 ? r : null;
    };

    /* ---- the notes let go before their sample's own release: a fade (the release's curve) or a cut ---- */
    const evts = new Map();
    for (const n of D.notes) {
        if (!n.first || n.ch == null || n.ch >= nch || !n.xi || n.off == null) continue;
        if (n.cut != null && n.cut <= n.off + 1e-9) continue;
        const x = n.xi;
        if (x.base == null) continue;
        let cut;
        if (x.kind === "samp") cut = true;
        else {
            if (x.I.eng === "TB" && !x.held) continue;          /* (a gated TB-303 note: its gate in the sample) */
            const k = x.kmap[n.note - 12], sm = k >= 0 ? x.samples[k] : null;
            if (!sm || sm.hold == null) continue;
            if (n.hold >= sm.hold / Math.pow(2, (n.note - sm.note) / 12) - 0.02) continue;
            cut = !x.relCurve;
        }
        const p = rowAt(n.off);
        if (!p) continue;
        const tick = Math.floor((n.off - p.t) / (p.speed * p.tick / spdW[p.L]) + 1e-6);
        if (!evts.has(p.L)) evts.set(p.L, []);
        evts.get(p.L).push({ ch: n.ch, tick, n, cut });
    }

    /* ---- the patterns' cut points: 64 rows at most, a pattern loop kept within one ---- */
    const chunks = [], startsChunk = new Set();
    for (const sg of segs) {
        const iv = [];
        for (let ch = 0; ch < nch; ch++) {
            let st = 0;
            sg.forEach((Lx, i) => { const c = grid[Lx][ch]; if (c.has & 2 && c.fx === 0x0E && c.fp >> 4 === 6) { if (!(c.fp & 15)) st = i; else iv.push([st, i]); } });
        }
        let s = 0;
        while (s < sg.length) {
            let e = Math.min(sg.length, s + 64);
            for (let moved = true; moved && e < sg.length;) {
                moved = false;
                for (const [a, b] of iv) if (a > s && a < e && b >= e) { e = a; moved = true; }
            }
            if (iv.some(([a, b]) => a >= s && a < e && b >= e)) count(C.LOOP64);
            chunks.push(sg.slice(s, e));
            startsChunk.add(sg[s]);
            s = e;
        }
    }

    /* ---- the cells, read as an XM player plays them, written as the format says ---- */
    const NONE = () => ({ note: 0, ins: 0, vol: -1, fx: 0, fp: 0 });
    const lrrl = ch => (ch & 3) === 1 || (ch & 3) === 2 ? 204 : 51;
    function convert(stat) {
        const tg = D.rows.map(() => Array.from({ length: nch }, NONE));
        const st = [];
        for (let ch = 0; ch < nch; ch++) st.push({ xi: null, s: -1, m: 60, vX: 64, vT: 64, pX: 128, pT: mod ? lrrl(ch) : (stat.pan ? stat.pan[ch] : 8),
            perW: 0, perP: 0, snd: false, fade: null, mem: {}, endT: -Infinity });
        /* (when a note started at t from sample si at MIDI m has played its sample through: never, for a loop) */
        const endOf = (si, m, t) => {
            const xs = smp[si].xs, P = xs.pitch;
            if (xs.loop || !P) return Infinity;
            return t + xs.data.length / (P.rate * Math.pow(2, (m - P.b + (P.tune - 128) / 128) / 12));
        };
        const defVol = si => mod ? (stat.vol ? stat.vol[si] : 64) : Math.min(64, smp[si].xs.vol);
        const norm = si => mod && stat.norm && si >= 0 ? stat.norm[si] : 1;   /* (no sample known: the loop's start) */
        const tv = (v, si) => si < 0 ? clamp(Math.round(v * gv), 0, 64) : clamp(Math.round(v * gv / norm(si)), 0, 64);
        for (let Lx = 0; Lx < D.rows.length; Lx++) {
            const spd = spdW[Lx], p = firsts[Lx], evs = evts.get(Lx) || [];
            /* (where the song loops back to, the channels come from its end: nothing known, all written) */
            if (Lx === D.loopTo) for (const c of st) { c.vT = -1; c.s = -1; c.pT = -1; c.sndBefore = true; c.endT = Infinity; }
            for (let ch = 0; ch < nch; ch++) {
                const xc = grid[Lx][ch], c = st[ch], tc = tg[Lx][ch];
                let fx = xc.has & 2 && (xc.fx || xc.fp) ? xc.fx : -1, fp = xc.fp;
                const vc = xc.vol;
                if (fx === 0x14) fx = -1;                           /* (Kxx: the release below) */
                const noteOn = xc.note >= 1 && xc.note <= 96;
                const porta = noteOn && (fx === 0x03 || fx === 0x05 || (vc >> 4) === 0xF);
                let named = false, setX = false, started = false;
                const prevS = c.s, prevEnd = c.endT;
                if (xc.ins) { c.xi = xis[xc.ins - 1] || null; if (c.xi) { c.vX = c.xi.xs[0].vol; c.pX = c.xi.pan; setX = true; } }
                if (vc >= 0x10 && vc <= 0x50) { c.vX = vc - 0x10; setX = true; }
                if (fx === 0x0C) { c.vX = Math.min(64, fp); setX = true; fx = -1; }
                if (noteOn && c.xi) {
                    const m = xc.note + 11;
                    if (!porta) {
                        const k = c.xi.kmap[xc.note - 1];
                        if (k < 0) count(C.KEYS);
                        else {
                            const si = c.xi.base + k, w = m + smp[si].off;
                            if (w < LO || w > HI) count(C.RANGE);
                            else {
                                tc.note = w;
                                if (si !== c.s || xc.ins) { tc.ins = si + 1; named = true; c.vT = defVol(si); }
                                c.s = si; c.m = m; c.perW = perW(si, w); c.perP = perP(c.xi, m); c.snd = true; c.fade = null; started = true;
                                c.endT = endOf(si, m, p.t);
                                if (stat.hist) {            /* (a note whose cell has an effect can't take a Cxx: those count first) */
                                    const h = stat.hist[si] || (stat.hist[si] = new Map()), v = c.vX;
                                    const busy = (fx > 0 || (fx === 0 && fp > 0)) || vc >= 0x60;
                                    h.set(v, (h.get(v) || 0) + (busy ? 1000 : 1));
                                }
                            }
                        }
                    } else if (c.s >= 0) {
                        const w = m + smp[c.s].off;
                        if (w < LO || w > HI) count(C.RANGE);
                        else { tc.note = w; if (xc.ins) { tc.ins = c.s + 1; named = true; c.vT = defVol(c.s); } c.m = m; }
                    }
                } else if (xc.ins && !noteOn && c.xi) {             /* (an instrument alone: the volume back to its sample's) */
                    const si = c.s >= 0 && smp[c.s].x === c.xi ? c.s : c.xi.base + Math.max(0, c.xi.kmap[clamp(c.m - 12, 0, 95)]);
                    tc.ins = si + 1; named = true; c.vT = defVol(si);
                }
                /* the effects: the cell's own first, then the volume column's (XM's), then the pan, then a fade */
                const k = !c.perW ? 1 : linear ? c.perW * Math.LN2 / 768 : c.perP ? c.perW / c.perP : 1;
                const g = mod ? gv / norm(c.s) : 1;
                const want = [];                    /* [fx, fp, xmVolKind, xmVolParam] */
                const xmVol = [];                   /* (the XM side's volume changes this row) */
                if (fx >= 0) {
                    const v = resolve(c.mem, fx, fp);
                    if (v >= 0) {
                        const fam = famOf(fx, v);
                        if (fam === "vs" && fx !== 0x0E) xmVol.push(["vs", v]);
                        else if (fx === 0x0E && v >> 4 === 0xA) xmVol.push(["fu", v & 15]);
                        else if (fx === 0x0E && v >> 4 === 0xB) xmVol.push(["fd", v & 15]);
                        if (fx === 0x08) c.pX = v;
                        const t = conv(fx, v, c, k, g);
                        if (t) want.push(t);
                    }
                }
                if (vc >= 0x60) {
                    const x = vc & 15, h = vc >> 4;
                    let t = null;
                    if (h === 6) { xmVol.push(["vs", x]); t = conv(0x0A, x, c, k, g); }
                    else if (h === 7) { xmVol.push(["vs", x << 4]); t = conv(0x0A, x << 4, c, k, g); }
                    else if (h === 8) { xmVol.push(["fd", x]); t = conv(0x0E, 0xB0 | x, c, k, g); }
                    else if (h === 9) { xmVol.push(["fu", x]); t = conv(0x0E, 0xA0 | x, c, k, g); }
                    else if (h === 0xA || h === 0xB) { const v = resolve(c.mem, 0x04, h === 0xA ? x << 4 : x); if (v >= 0) t = conv(0x04, v, c, k, g); }
                    else if (h === 0xC) { c.pX = x * 17; t = conv(0x08, x * 17, c, k, g); }
                    else if (h === 0xF) t = mod ? [0x03, 0xFF] : [7, 0xFF];   /* (a TB-303 slide: there in a tick) */
                    else count(C.NOFX);
                    if (t) want.push(t);
                }
                /* (S3M: each channel's pan at its notes, its effects read: the one heard most becomes its default) */
                if (stat.pans && started) { const q = stat.pans[ch] || (stat.pans[ch] = new Map()), pp = Math.round(c.pX / 17); q.set(pp, (q.get(pp) || 0) + 1); }
                /* the volume (S3M's column; MOD: Cxx, else the row before, else counted) */
                let volFx = null;
                if ((noteOn && tc.note) || setX || named) {
                    const v = tv(c.vX, c.s);
                    if (v !== c.vT) {
                        if (!mod) { tc.vol = v; c.vT = v; }
                        else if (tc.note && c.s >= 0 && v === defVol(c.s)) { tc.ins = c.s + 1; c.vT = v; }   /* (the sample's own: its number says it) */
                        else volFx = v;
                    }
                }
                /* the pan */
                if (started && !four) {
                    if (!mod) { const pp = Math.round(c.pX / 17); if (pp !== c.pT && !want.some(t => t[0] === 19 && t[1] >> 4 === 8)) want.push([19, 0x80 | pp]); }
                    else if (c.pX !== c.pT && !want.some(t => t[0] === 8)) want.push([8, c.pX]);
                }
                /* the releases this row: a cut, or a fade from here (tick 0) or the next row */
                for (const ev of evs) if (ev.ch === ch) {
                    if (ev.cut) {
                        /* (S3M: the volume column's 0 where it is free, else SC1: Scream Tracker 3 ignores SC0) */
                        if (!ev.tick) { if (!mod && tc.vol < 0 && !tc.note) { tc.vol = 0; c.vT = 0; } else want.push(mod ? [0x0C, 0, "cut"] : [19, 0xC1, "cut"]); }
                        else want.push(mod ? [0x0E, 0xC0 | Math.min(15, ev.tick), "cut"] : [19, 0xC0 | Math.min(15, ev.tick), "cut"]);
                        c.snd = false;
                    } else c.fade = { from: ev.tick ? Lx + 1 : Lx, v0: null, t0: ev.n.off, curve: ev.n.xi.relCurve, blocked: false };
                }
                if (c.fade && !started && c.fade.from <= Lx) {
                    const f = c.fade;
                    if (f.v0 == null) f.v0 = c.vT;
                    const tEnd = p.t + p.rowLen, i = Math.floor((tEnd - f.t0) / 0.005);
                    const target = i >= f.curve.length ? 0 : Math.round(f.v0 * f.curve[Math.max(0, i)]);
                    let t = null, after = c.vT;
                    if (target <= 0) {
                        if (!mod && tc.vol < 0 && !tc.note) { tc.vol = 0; after = 0; }
                        else t = mod ? [0x0C, 0] : [19, 0xC1];
                    } else {
                        const d = c.vT - target, ticks = spd - 1 + (fast ? 1 : 0);
                        if (spd >= 3 && d / ticks >= 1) { const y = Math.min(15, Math.round(d / ticks)); t = mod ? [0x0A, y] : [4, y]; }
                        else if (d >= 1) { const y = Math.min(mod ? 15 : 14, Math.round(d)); t = mod ? [0x0E, 0xB0 | y] : [4, 0xF0 | y]; }
                    }
                    if (t) want.push(t.concat(["fade"]));
                    else if (after === 0) { c.vT = 0; c.fade = null; c.snd = false; }
                }
                /* into the cell: the song's own effect first; MOD's volume before the rest */
                const put = t => {
                    if (tc.fx || tc.fp) return false;
                    tc.fx = t[0]; tc.fp = t[1];
                    if (mod ? t[0] === 8 : t[0] === 19 && t[1] >> 4 === 8) c.pT = mod ? t[1] : t[1] & 15;
                    return true;
                };
                /* (an effect that matters less than a note's volume or its cut: arpeggio, volume slides, vibrato, tremolo, pan;
                 * for a cut, the portamentos up and down too: they add up for the rest of a note, which a cut ends) */
                const minor = (t, cut) => mod ? (t.fx === 0 || t.fx === 4 || t.fx === 7 || t.fx === 8 || t.fx === 0x0A ||
                    (t.fx === 0x0E && [0xA, 0xB].includes(t.fp >> 4)) || (cut && (t.fx === 1 || t.fx === 2 || (t.fx === 0x0E && [1, 2].includes(t.fp >> 4)))))
                    : ([4, 8, 10, 18, 21].includes(t.fx) || (t.fx === 19 && t.fp >> 4 === 8) || (cut && (t.fx === 5 || t.fx === 6)));
                /* (a pan written over is not there: the next note writes it again) */
                const over = t => { if (mod ? t.fx === 8 : t.fx === 19 && t.fp >> 4 === 8) c.pT = -1; };
                /* (the row before in the same pattern, its cell empty, the channel silent there: its sample played through
                 * by then, not only cut to volume 0, as a sample number with Cxx would bring a muted one back) */
                const before = (pan) => {               /* (a pan alone brings nothing back: muted is enough for it) */
                    const pc = Lx > 0 && !startsChunk.has(Lx) ? tg[Lx - 1][ch] : null;
                    return pc && !pc.note && !pc.fx && !pc.fp && !c.sndBefore && (pan || (firsts[Lx - 1] && firsts[Lx - 1].t >= prevEnd)) ? pc : null;
                };
                let placed = 0;
                if (want.length && !want[0][2]) placed = put(want[0]) ? 1 : 0;
                if (volFx != null) {
                    if (put([0x0C, volFx])) c.vT = volFx;
                    else {
                        /* (the row before: the sample with Cxx and no note, where the channel is silent and holds that sample) */
                        const pc = before();                        /* (else the volume wins over an effect that matters less, where it is 3 dB or more away) */
                        const far = !volFx || !c.vT || volFx / c.vT < 0.7 || volFx / c.vT > 1.41;
                        if (pc && !pc.ins && started && prevS === c.s) {
                            pc.ins = c.s + 1; pc.fx = 0x0C; pc.fp = volFx; tc.ins = 0; c.vT = volFx;
                        } else if (minor(tc) && far) { over(tc); tc.fx = 0x0C; tc.fp = volFx; c.vT = volFx; count(C.OVER); }
                        else count(C.OVER);
                    }
                }
                for (let i = placed; i < want.length; i++) {
                    const t = want[i];
                    if (put(t)) continue;
                    if (t[2] === "fade") { if (!c.fade.blocked) { c.fade.blocked = true; count(C.FADE); } continue; }
                    /* (a note's cut wins over an effect that matters less: the note would ring on for its whole sample) */
                    if (t[2] === "cut" && minor(tc, true)) { over(tc); tc.fx = t[0]; tc.fp = t[1]; count(C.OVER); continue; }
                    /* (a pan for a note: on the row before, where the channel is silent) */
                    const pc = (mod ? t[0] === 8 : t[0] === 19 && t[1] >> 4 === 8) && started ? before(true) : null;
                    if (pc) { pc.fx = t[0]; pc.fp = t[1]; c.pT = mod ? t[1] : t[1] & 15; continue; }
                    count(C.OVER);
                }
                /* the volumes after the row: XM's from its effects, the file's from what was written */
                for (const [kind, v] of xmVol) c.vX = slideVol(c.vX, kind, v, spd, fast);   /* (as PT/FM plays it: fast where the song is) */
                if (tc.fx || tc.fp) {
                    if (mod) {
                        if (tc.fx === 0x0C) { c.vT = tc.fp; if (!tc.fp) c.snd = false; }
                        else if (tc.fx === 0x0A || tc.fx === 0x05 || tc.fx === 0x06) c.vT = slideVol(c.vT, "vs", tc.fp, spd, false);
                        else if (tc.fx === 0x0E && tc.fp >> 4 === 0xA) c.vT = slideVol(c.vT, "fu", tc.fp & 15, spd, false);
                        else if (tc.fx === 0x0E && tc.fp >> 4 === 0xB) c.vT = slideVol(c.vT, "fd", tc.fp & 15, spd, false);
                        /* (a cut is volume 0 in ProTracker and Scream Tracker 3: the next note brings its volume back) */
                        else if (tc.fx === 0x0E && tc.fp >> 4 === 0xC && (tc.fp & 15) < spd) { c.snd = false; c.vT = 0; }
                    } else {
                        if (tc.fx === 4 || tc.fx === 11 || tc.fx === 12) c.vT = slideVol(c.vT, "vs", tc.fp, spd, fast);
                        else if (tc.fx === 19 && tc.fp >> 4 === 0xC && (tc.fp & 15) < spd) { c.snd = false; c.vT = 0; }
                    }
                }
                if (tc.vol === 0) c.snd = false;
                if (c.fade && c.vT <= 0) { c.fade = null; c.snd = false; }
                if (fx === 0x0E && fp >> 4 === 0xC) { c.fade = null; }
                if (porta && tc.note) { c.perW = perW(c.s, tc.note); c.perP = c.xi ? perP(c.xi, c.m) : c.perW; }
                c.sndBefore = c.snd;
            }
        }
        return tg;
    }
    /* an XM effect (its parameter in full) -> the format's [effect, parameter], or null (counted) */
    function conv(fx, v, c, k, g) {
        const sc = (p, most) => p ? clamp(Math.round(p * k), 1, most) : 0;
        const vs = p => {                                   /* (a volume slide's speed, MOD's volume scaled) */
            if (g === 1) return p;
            const up = p >> 4, down = p & 15, s = x => x ? clamp(Math.round(x * g), 1, 15) : 0;   /* (the volumes written are XM's times g) */
            return (s(up) << 4) | s(down);
        };
        const slid = () => { usedSlide = true; };
        if (!mod) switch (fx) {                             /* S3M: A=1 ... Z=26 */
            case 0x00: return v ? [10, v] : null;
            case 0x01: slid(); return [6, sc(v, 0xDF)];
            case 0x02: slid(); return [5, sc(v, 0xDF)];
            case 0x03: slid(); return [7, sc(v, 255)];
            case 0x04: slid(); return [8, (v & 0xF0) | sc(v & 15, 15)];
            case 0x05: return [12, v];
            case 0x06: return [11, v];
            case 0x07: return [18, v];
            case 0x08: return [19, 0x80 | Math.round(v / 17)];   /* (c.pT follows where it is placed: put()) */
            case 0x09: return [15, v];
            case 0x0A: return [4, v];
            case 0x0B: return [2, v];
            case 0x0D: return [3, v];
            case 0x0F: return v < 0x20 ? [1, v] : [20, Math.max(33, v)];
            case 0x10: return [22, v];
            case 0x1B: return [17, v];
            case 0x1D: return [9, v];
            case 0x1E: slid(); return [21, (v & 0xF0) | sc(v & 15, 15)];
            case 0x21: case 0x0E: {
                const sub = v >> 4, x = v & 15;
                if (fx === 0x21 || sub === 1 || sub === 2) {         /* (fine and extra fine portamento: S3M's own) */
                    slid();
                    const d = x * (fx === 0x21 ? 1 : 4) * k, up = sub === 1;
                    if (!x || (fx === 0x21 && sub !== 1 && sub !== 2)) { count(C.NOFX); return null; }
                    const q = d >= 4 ? 0xF0 | clamp(Math.round(d / 4), 1, 15) : 0xE0 | clamp(Math.round(d), 1, 15);
                    return [up ? 6 : 5, q];
                }
                switch (sub) {
                    case 3: return [19, 0x10 | x];
                    case 4: return [19, 0x30 | x];
                    /* (E5x left out: S2x would set C2SPD from Scream Tracker 3's table, and C2SPD carries the pitch here) */
                    case 6: return [19, 0xB0 | x];
                    case 7: return [19, 0x40 | x];
                    case 9: return [17, x];
                    case 0xA: return x ? [4, (x << 4) | 0x0F] : null;
                    case 0xB: return x ? [4, 0xF0 | Math.min(14, x)] : null;
                    case 0xC: return [19, 0xC0 | Math.max(1, x)];   /* (Scream Tracker 3 ignores SC0) */
                    case 0xD: return [19, 0xD0 | x];
                    case 0xE: return [19, 0xE0 | x];
                }
                count(C.NOFX); return null;
            }
            default: count(C.NOFX); return null;
        }
        switch (fx) {                                       /* MOD */
            case 0x00: return v ? [0, v] : null;
            case 0x01: case 0x02: case 0x03: slid(); return [fx, sc(v, 255)];
            case 0x04: slid(); return [4, (v & 0xF0) | sc(v & 15, 15)];
            case 0x05: case 0x06: {
                const up = v >> 4, down = v & 15;
                if ((down === 15 && up) || (up === 15 && down)) { count(C.NOFX); return null; }
                return [fx, vs(v)];
            }
            case 0x07: return [7, v];
            case 0x08: if (four) { count(C.PANS); return null; } return [8, v];   /* (c.pT follows where it is placed: put()) */
            case 0x09: {                                    /* (the offset follows the sample's resampling) */
                const r = c.s >= 0 ? smp[c.s].ratio || 1 : 1, o = Math.round(v * r);
                if (o > 255) count(C.OFFS);
                return [9, clamp(o, 1, 255)];
            }
            case 0x0A: {
                const up = v >> 4, down = v & 15;
                if (down === 15 && up) return [0x0E, 0xA0 | clamp(Math.round(up * g), 1, 15)];
                if (up === 15 && down) return [0x0E, 0xB0 | clamp(Math.round(down * g), 1, 15)];
                return [0x0A, vs(up ? up << 4 : down)];
            }
            case 0x0B: return [0x0B, v];
            case 0x0D: return [0x0D, v];
            case 0x0F: return [0x0F, v];
            case 0x0E: {
                const sub = v >> 4, x = v & 15;
                if (sub === 1 || sub === 2) { slid(); return x ? [0x0E, (sub << 4) | sc(x, 15)] : null; }
                if (sub === 0xA || sub === 0xB) return x ? [0x0E, (sub << 4) | clamp(Math.round(x * g), 1, 15)] : null;
                /* (E5x left out: the sample's finetune carries its pitch here, and MOD's nibble is signed where XM's is not) */
                if (sub >= 3 && sub <= 0xE && sub !== 8 && sub !== 5) return [0x0E, v];
                count(C.NOFX); return null;
            }
            case 0x10: case 0x11: if (!(fx === 0x10 && v === S.gvol)) count(C.GVOL); return null;
            case 0x1B: if (!(v >> 4)) return [0x0E, 0x90 | (v & 15)]; count(C.NOFX); return null;
            case 0x21: {
                const sub = v >> 4, x = Math.round((v & 15) * k / 4);
                if ((sub === 1 || sub === 2) && x > 0) { slid(); return [0x0E, (sub << 4) | Math.min(15, x)]; }
                count(C.NOFX); return null;
            }
            default: count(C.NOFX); return null;
        }
    }

    /* two passes: what is played most (MOD's sample volumes, S3M's channel pans), then the cells */
    const stat = { hist: mod ? [] : null, pans: mod ? null : [], pan: null, vol: null, norm: null };
    const saved = new Map(counts);
    convert(stat);
    counts.clear();
    for (const [a, b] of saved) counts.set(a, b);
    if (mod) {
        stat.vol = []; stat.norm = [];
        smp.forEach((e, si) => {
            let best = 64, bn = -1;
            for (const [v, n] of stat.hist[si] || []) if (n > bn || (n === bn && v > best)) { best = v; bn = n; }
            e.dRaw = best * gv;                     /* (the volume played most, as tv() makes it: so those notes need nothing) */
        });
    } else {
        stat.pan = [];
        for (let ch = 0; ch < nch; ch++) {
            let best = 8, bn = -1;
            for (const [v, n] of stat.pans[ch] || []) if (n > bn) { best = v; bn = n; }
            stat.pan[ch] = best;
        }
    }

    /* ---- the samples' audio ---- */
    const toFloat = d => { const s = d instanceof Int16Array ? 32768 : 128, f = new Float32Array(d.length); for (let i = 0; i < d.length; i++) f[i] = d[i] / s; return f; };
    let rnd = 0x12345678;
    const dither = () => { rnd = (rnd * 1103515245 + 12345) >>> 0; const a = rnd / 4294967296; rnd = (rnd * 1103515245 + 12345) >>> 0; return a - rnd / 4294967296; };
    for (const [si, e] of smp.entries()) {
        const xs = e.xs;
        let loop = xs.loop, ls = xs.loopStart || 0, ll = xs.loopLen || 0;
        if (loop === 2) { count(C.PING); loop = 1; }
        if (!mod) {
            e.data = xs.data; e.loop = loop && ll > 0; e.ls = ls; e.le = ls + ll; e.vol = Math.min(64, xs.vol);
            continue;
        }
        let y = null, exact = false;
        let peak = 0;
        const f0 = toFloat(xs.data);
        y = Math.abs(e.ratio - 1) > 1e-9 ? ED.conv.resample(f0, 1, e.ratio) : f0;
        if (Math.abs(e.ratio - 1) > 1e-9) { ls = Math.round(ls * e.ratio); ll = Math.round(ll * e.ratio); }
        for (const v of y) peak = Math.max(peak, Math.abs(v));
        let n = peak > 0 ? Math.min(1 / peak, Math.max(1, e.dRaw / 32)) : 1;
        if (n < 1) n = 1;
        /* (8-bit data at its own rate is copied as it is: raising it would raise its own noise with it) */
        if (xs.data instanceof Int8Array && Math.abs(e.ratio - 1) < 1e-9) { n = 1; exact = true; }
        stat.norm[si] = n; e.norm = n;
        stat.vol[si] = clamp(Math.round(e.dRaw / n), 0, 64);
        let len = y.length;
        if (len > MOD_MAX) { count(C.LONG); len = MOD_MAX; }
        const d = new Int8Array(len + (len & 1));
        for (let i = 0; i < len; i++) d[i] = exact ? xs.data[i] : clamp(Math.round(y[i] * n * 127 + dither()), -128, 127);
        if (loop && ll >= 2 && ls < d.length) {
            ls &= ~1; ll = Math.min(ll, d.length - ls) & ~1;
            e.loop = ll >= 2; e.ls = ls; e.ll = ll;
        } else e.loop = false;
        if (!e.loop) { if (d.length >= 2) { d[0] = 0; d[1] = 0; } e.ls = 0; e.ll = 2; }
        e.data = d;
    }

    /* ---- the cells, for good ---- */
    const tg = convert(stat);
    if (linear && usedSlide) count(C.LINEAR);

    /* ---- the order: 64-row patterns, a break where one ends early, the loop and STOP ---- */
    const placeFx = (row, fx, fp) => {                      /* (the song's commands first: a free cell, else the last channel's) */
        for (let ch = nch - 1; ch >= 0; ch--) if (!row[ch].fx && !row[ch].fp) { row[ch].fx = fx; row[ch].fp = fp; return; }
        count(C.OVER);
        row[nch - 1].fx = fx; row[nch - 1].fp = fp;
    };
    const B = mod ? 0x0B : 2, BRK = mod ? 0x0D : 3;
    if (mod && chunks.length && (W.t0.speed !== 6 || W.t0.bpm !== 125)) {
        const row = tg[chunks[0][0]], has = (lo, hi) => row.some(c => c.fx === 0x0F && c.fp >= lo && c.fp <= hi);
        if (W.t0.speed !== 6 && !has(1, 31)) placeFx(row, 0x0F, W.t0.speed);
        if (W.t0.bpm !== 125 && !has(32, 255)) placeFx(row, 0x0F, W.t0.bpm);
    }
    const maxO = mod ? 127 : 256, maxP = mod ? 128 : 100;
    const order = [], pats = [], keys = new Map();
    let restart = 0;
    const limO = maxO - (D.stop ? 1 : 0), limP = maxP - (D.stop ? 1 : 0);
    const loopAt = D.stop || D.loopTo == null ? -1 : chunks.findIndex(ch => ch[0] === D.loopTo);
    let nOrd = 0;
    for (let i = 0; i < chunks.length && nOrd < limO; i++) nOrd++;
    if (nOrd < chunks.length) count(C.ORDER, chunks.length - nOrd);
    for (let i = 0; i < nOrd; i++) {
        const rows = chunks[i].map(Lx => tg[Lx]);
        const end = i === nOrd - 1;
        /* (a jump or break on the row ending a pattern loop would skip the loop: then on the row after it, where there is one) */
        const loopEnd = r => r.some(c => mod ? c.fx === 0x0E && c.fp >> 4 === 6 && (c.fp & 15) : c.fx === 19 && c.fp >> 4 === 0xB && (c.fp & 15));
        const n0 = rows.length;
        while (rows.length < 64) rows.push(Array.from({ length: nch }, NONE));
        const at = loopEnd(rows[n0 - 1]) && n0 < 64 ? n0 : n0 - 1, last = rows[at];
        if (end && loopAt > 0 && loopAt < nOrd) { if (!rows[n0 - 1].some(c => c.fx === B && (c.fx || c.fp))) placeFx(last, B, loopAt); }
        else if (n0 < 64 && !rows[n0 - 1].some(c => (c.fx === B || c.fx === BRK) && (c.fx || c.fp))) placeFx(last, BRK, 0);
        const key = JSON.stringify(rows);
        let num = keys.get(key);
        if (num == null && pats.length >= limP) { count(C.PATS, nOrd - i); break; }
        if (chunks[i][0] === D.loopTo) restart = order.length;
        if (num == null) { num = pats.length; keys.set(key, num); pats.push(rows); }
        order.push(num);
    }
    if (D.stop) {
        const rows = Array.from({ length: 64 }, () => Array.from({ length: nch }, NONE));
        if (mod) { rows[0].forEach(c => { c.fx = 0x0C; c.fp = 0; }); rows[1][0].fx = B; rows[1][0].fp = order.length; }
        else { rows[0].forEach(c => { c.note = S3M_CUT; }); rows[0][0].fx = B; rows[0][0].fp = order.length; }
        pats.push(rows);
        restart = order.length;
        order.push(pats.length - 1);
    }

    /* ---- the file ---- */
    const label = e => e.x.kind === "render" && e.x.xs.length > 1 ? (e.x.name || "").slice(0, 17) + " " + e.xs.name : e.x.name || e.xs.name || "";
    const bytes = mod ? writeMod() : writeS3m();
    function writeS3m() {
        const out = [], u8 = v => out.push(v & 255), u16 = v => { u8(v); u8(v >> 8); }, u32 = v => { u16(v & 0xFFFF); u16(v >>> 16); };
        const str = (s, n) => { for (let i = 0; i < n; i++) u8(i < s.length ? s.charCodeAt(i) & 0x7F : 0); };
        const pad = () => { while (out.length & 15) u8(0); };
        const at16 = (o, v) => { out[o] = v & 255; out[o + 1] = (v >> 8) & 255; };
        const ord = order.slice();
        if (ord.length & 1 || !ord.length) ord.push(0xFF);
        str((S.name || "PT/FM SONG").slice(0, 27), 28); u8(0x1A); u8(16); u16(0);
        u16(ord.length); u16(smp.length); u16(pats.length);
        u16(fast ? 0x40 : 0); u16(0x1320); u16(2);
        str("SCRM", 4);
        u8(64); u8(W.t0.speed); u8(W.t0.bpm); u8(0xC0); u8(0); u8(0xFC);
        for (let i = 54; i < 62; i++) u8(0);
        u16(0);
        let li = 0, ri = 0;
        for (let ch = 0; ch < 32; ch++) u8(ch < nch ? (stat.pan[ch] < 8 ? (li++ & 7) : 8 + (ri++ & 7)) : 0xFF);
        ord.forEach(u8);
        const insPP = out.length; for (let i = 0; i < smp.length; i++) u16(0);
        const patPP = out.length; for (let i = 0; i < pats.length; i++) u16(0);
        for (let ch = 0; ch < 32; ch++) u8(ch < nch ? 0x20 | stat.pan[ch] : 0);
        pad();
        const insAt = [];
        for (const e of smp) {
            insAt.push(out.length);
            const b16 = e.data instanceof Int16Array;
            u8(1); str("", 12); u8(0); u16(0);
            u32(e.data.length); u32(e.loop ? e.ls : 0); u32(e.loop ? e.le : 0);
            u8(e.vol); u8(0); u8(0); u8((e.loop ? 1 : 0) | (b16 ? 4 : 0));
            u32(e.c2spd); for (let i = 0; i < 12; i++) u8(0);
            str(label(e).slice(0, 27), 28); str("SCRS", 4);
        }
        insAt.forEach((o, i) => at16(insPP + 2 * i, o >> 4));
        pats.forEach((rows, pi) => {
            pad();
            const o = out.length;
            at16(patPP + 2 * pi, o >> 4);
            u16(0);
            for (const row of rows) {
                row.forEach((c, ch) => {
                    const n = c.note || c.ins, v = c.vol >= 0, f = c.fx || c.fp;
                    if (!n && !v && !f) return;
                    u8(ch | (n ? 0x20 : 0) | (v ? 0x40 : 0) | (f ? 0x80 : 0));
                    if (n) {
                        const kk = c.note - 11;
                        u8(c.note === S3M_CUT ? S3M_CUT : c.note ? ((Math.floor((kk - 1) / 12) << 4) | ((kk - 1) % 12)) : 255);
                        u8(c.ins);
                    }
                    if (v) u8(c.vol);
                    if (f) { u8(c.fx); u8(c.fp); }
                });
                u8(0);
            }
            at16(o, out.length - o);
        });
        if (out.length > 0xFFFF0) throw new Error("the S3M's patterns pass a megabyte");
        smp.forEach((e, i) => {
            pad();
            const para = out.length >> 4, o = insAt[i];
            out[o + 13] = (para >> 16) & 255; at16(o + 14, para & 0xFFFF);
            if (e.data instanceof Int16Array) for (const v of e.data) u16((v + 32768) & 0xFFFF);
            else for (const v of e.data) u8(v + 128);
        });
        if (nch > 16) notes.push(`${nch} CHANNELS: SCREAM TRACKER 3 PLAYS 16`);
        if (smp.some(e => e.data.length * (e.data instanceof Int16Array ? 2 : 1) > 64000)) notes.push("SAMPLES PAST 64,000 B: SCREAM TRACKER 3 CUTS THEM");
        if (smp.some(e => e.data instanceof Int16Array)) notes.push("16-BIT SAMPLES: SCREAM TRACKER 3 PLAYS 8");
        return Uint8Array.from(out);
    }
    function writeMod() {
        const out = [], u8 = v => out.push(v & 255), u16be = v => { u8(v >> 8); u8(v); };
        const str = (s, n) => { for (let i = 0; i < n; i++) u8(i < s.length ? s.charCodeAt(i) & 0x7F : 0); };
        /* 4 channels: each track on the channel nearest its pan (Amiga's left, right, right, left) */
        let perm = null;
        if (four) {
            const pan = [];
            for (let ch = 0; ch < 4; ch++) pan.push(ch < D.ntr ? S.mixer[ch][1] : 128);
            const sorted = [0, 1, 2, 3].sort((a, b) => pan[a] - pan[b] || a - b), slots = [0, 3, 1, 2];
            perm = [];
            sorted.forEach((ch, i) => { perm[ch] = slots[i]; });
            if (S.mixer.slice(0, D.ntr).some(m => m[1] > 64 && m[1] < 192)) count(C.PANS);
        }
        str((S.name || "PT/FM SONG").slice(0, 20), 20);
        for (let i = 0; i < 31; i++) {
            const e = smp[i];
            if (!e) { str("", 22); u16be(0); u8(0); u8(0); u16be(0); u16be(1); continue; }
            str(label(e).slice(0, 22), 22);
            u16be(e.data.length >> 1); u8(e.fine & 15); u8(stat.vol[i]); u16be(e.ls >> 1); u16be(Math.max(1, e.ll >> 1));
        }
        u8(order.length); u8(restart);
        for (let i = 0; i < 128; i++) u8(i < order.length ? order[i] : 0);
        str(four ? (pats.length > 64 ? "M!K!" : "M.K.") : nch < 10 ? nch + "CHN" : nch + "CH", 4);
        for (const rows of pats) for (const row of rows) {
            const phys = perm ? perm.map((_, i) => row[perm.indexOf(i)]) : row;
            for (const c of phys) {
                const per = c.note ? MOD_PER[c.note - 48] : 0;
                u8((c.ins & 0xF0) | (per >> 8)); u8(per); u8(((c.ins & 15) << 4) | (c.fx & 15)); u8(c.fp);
            }
        }
        for (const e of smp) for (const v of e.data) u8(v);
        if (nch > 4) notes.push(`${nch} CHANNELS: CLASSIC PROTRACKER PLAYS 4`);
        return Uint8Array.from(out);
    }

    const list = [...counts.entries()];
    const name = (S.name || "SONG").trim() + "." + fmt;
    const size = bytes.length >= 1 << 20 ? (bytes.length / (1 << 20)).toFixed(1) + " MB" : Math.ceil(bytes.length / 1024) + " KB";
    const text = "EXPORTED: " + name + ", " + size + (notes.length ? " · " + notes.join(" · ") : "") +
        (list.length ? " · LEFT OUT OR APPROXIMATED: " + list.map(([kk, n]) => n + " × " + kk).join(", ") : "");
    return { bytes, name, counts: list, notes, text, channels: nch, patterns: pats.length, order, restart, instruments: xis, samples: smp, dry: D,
        gain: ctx.G, k: ctx.R0 ? ctx.R0.k : null, T };
}

ED.xmClassic = { write };
})(globalThis.ED = globalThis.ED || {});
