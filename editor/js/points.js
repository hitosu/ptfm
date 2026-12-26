/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* A sampler instrument's points up close (specs/editor.md, The tabs: The points up close): START, END, LOOP START and
 * LOOP END each in a zoomed view of the sample, moved there by a press, a drag or a step; THE SEAM, what is heard as the
 * loop goes round; SNAP TO ZERO, a point set put at the nearest zero crossing on the way up (one rule for every point,
 * so a FORWARD loop between two of them joins without a step).
 *   ED.points.wave(it) -> the sample's audio as the FM-1 plays it, Float32Array (-1..1), or null (none in its record)
 *   crossing(x, i): the wave goes up through zero from i - 1 to i (silence counts)
 *   snap(x, s, f, v, reach) -> the crossing nearest to v for the point f of the instrument s, or null (none in reach)
 *   step(x, s, f, dir) -> the next crossing that way (the sample's end where none is left)
 *   seam(x, s) -> k => the value heard k frames after the seam (k < 0 before it), or null (no loop, or no room for one)
 *   card(o) -> { el, fix(f, v), show(f, v) }: the section (tab_cart.js) */
(function (ED) {
"use strict";
const R = ED.rec, FORWARD = 1;
const SPANS = [64, 256, 1024, 4096, 16384], SNAP_KEY = "ptfm-editor-snap-zero";
const REACH = 0.05;                                  /* seconds: a wave of 20 Hz has a crossing within */

const waves = new WeakMap();
function wave(it) {
    const b = it && it.recs && it.recs.length ? it.recs[0].payload : null;
    if (!b) return null;
    if (!waves.has(b)) {
        let x = null;
        try {
            const d = R.ptrDecode(R.unpackSample(b).audio), full = d.bits === 16 ? 32768 : 128;
            x = Float32Array.from(d.samples, v => v / full);
        } catch (e) { /* (an older form, or audio that does not read: no views) */ }
        waves.set(b, x && x.length ? x : null);
    }
    return waves.get(b);
}

const crossing = (x, i) => i > 0 && i < x.length && x[i - 1] <= 0 && x[i] >= 0;
const loopEnd = s => Math.min(s.loop_end, s.end);
/* where a point may snap: a loop's points keep the loop room, START and END the instrument (from a point already past
 * its other one, anywhere) */
function bounds(x, s, f, v) {
    let lo = 0, hi = x.length;
    if (f === "start") hi = s.end - 2;
    else if (f === "end") lo = s.start + 2;
    else if (f === "loop_start") hi = loopEnd(s) - 2;
    else lo = s.loop_start + 2;
    return v < lo || v > hi ? [0, x.length] : [lo, hi];
}
function snap(x, s, f, v, reach) {
    if (v <= 0 || v >= x.length) return Math.max(0, Math.min(x.length, v));   /* (the sample's own ends stay) */
    const [lo, hi] = bounds(x, s, f, v), ok = i => i >= lo && i <= hi && crossing(x, i);
    for (let d = 0; d <= reach; d++) {
        if (ok(v - d)) return v - d;
        if (ok(v + d)) return v + d;
    }
    return null;
}
function step(x, s, f, dir) {
    const v = Math.min(x.length, s[f]), [lo, hi] = bounds(x, s, f, v);
    for (let i = v + dir; i >= lo && i <= hi; i += dir) if (i <= 0 || i >= x.length || crossing(x, i)) return Math.max(0, Math.min(x.length, i));
    return v;
}
function seam(x, s) {
    const ls = s.loop_start, le = Math.min(loopEnd(s), x.length), q = le - ls;
    if (!s.loop || q < 2) return null;
    const at = i => i >= 0 && i < x.length ? x[i] : null;
    return k => {
        if (k < 0) return at(le + k);
        if (s.loop === FORWARD) return at(ls + k % q);
        const m = k % (2 * q);                       /* (PING-PONG: back from the last frame, then on from the first) */
        return at(m < q ? le - 1 - m : ls + m - q);
    };
}

let snapOn = null;
function snapping() {
    if (snapOn == null) { snapOn = false; try { snapOn = localStorage.getItem(SNAP_KEY) === "1"; } catch (e) { /* (no storage: OFF) */ } }
    return snapOn;
}
function setSnapping(on) { snapOn = on; try { localStorage.setItem(SNAP_KEY, on ? "1" : "0"); } catch (e) { /* (not kept) */ } }

const W = 640, H = 200;
/* a stretch of span frames around k = 0, at its own height (a quiet end is seen too); marks [{ k, col }] */
function draw(cv, get, span, marks) {
    const g = cv.getContext("2d"), X = k => (k + span / 2) / span * W;
    g.fillStyle = "#000"; g.fillRect(0, 0, W, H);
    let pk = 1 / 64;
    for (let k = -span / 2; k <= span / 2; k++) { const v = get(k); if (v != null) pk = Math.max(pk, Math.abs(v)); }
    const Y = v => H / 2 - v / pk * (H / 2 - 8);
    g.fillStyle = ED.ui.COL.dgrey; g.fillRect(0, H / 2, W, 1);
    for (const m of marks) if (Math.abs(m.k) <= span / 2) { g.fillStyle = m.col; g.fillRect(Math.round(X(m.k)) - 1, 0, 2, H); }
    g.strokeStyle = g.fillStyle = ED.ui.COL.brown; g.lineWidth = 2; g.beginPath();
    let on = false;
    for (let k = -span / 2; k <= span / 2; k++) {
        const v = get(k);
        if (v == null) { on = false; continue; }
        if (on) g.lineTo(X(k), Y(v)); else g.moveTo(X(k), Y(v));
        on = true;
        if (span <= 64) g.fillRect(X(k) - 3, Y(v) - 3, 6, 6);
    }
    g.stroke();
}

/* o: { t (the tab, its zoom kept), s, x, rate, set(f, v, name), live(f, v) } */
function card(o) {
    const { t, x, rate } = o, U = ED.ui, h = U.h, views = [];
    let s = o.s;
    const points = [["start", "START", U.COL.white], ["end", "END", U.COL.white]].concat(s.loop ? [["loop_start", "LOOP START", U.COL.lgreen], ["loop_end", "LOOP END", U.COL.lgreen]] : []);
    if (t.zoom == null) t.zoom = 1;
    const span = () => SPANS[t.zoom], clamp = v => Math.max(0, Math.min(x.length, v));
    /* where a point set to v goes */
    const near = (f, v) => snapping() ? snap(x, s, f, clamp(v), Math.round(REACH * rate)) : clamp(v);
    const fix = (f, v) => { const n = near(f, v); return n == null ? clamp(v) : n; };
    const say = (f, v) => { if (near(f, v) == null) U.status("NO ZERO CROSSING NEAR: THE POINT IS WHERE YOU PUT IT"); };
    const paint = () => { for (const v of views) v(); };
    const show = (f, v) => { s = Object.assign({}, s, { [f]: v }); paint(); };

    const figs = points.map(([f, name, col]) => {
        const cv = h("canvas", { width: W, height: H, "aria-label": name + " UP CLOSE", title: "PRESS OR DRAG: THE POINT GOES THERE" });
        const out = h("span", { class: "mono" });
        let hold = null;                             /* (while dragged the view stands still, the point moves in it) */
        views.push(() => {
            const c = hold == null ? clamp(s[f]) : hold;
            draw(cv, k => c + k >= 0 && c + k < x.length ? x[c + k] : null, span(),
                points.filter(p => p[0] !== f).map(p => ({ k: clamp(s[p[0]]) - c, col: U.COL.dgrey })).concat([{ k: clamp(s[f]) - c, col }]));
            out.textContent = String(clamp(s[f]));
        });
        const at = e => { const r = cv.getBoundingClientRect(); return clamp(Math.round(hold + ((e.clientX - r.left) / r.width - 0.5) * span())); };
        const move = e => { const v = fix(f, at(e)); show(f, v); o.live(f, v); };
        cv.addEventListener("pointerdown", e => { if (e.button) return; e.preventDefault(); cv.setPointerCapture(e.pointerId); hold = clamp(s[f]); move(e); });
        cv.addEventListener("pointermove", e => { if (hold != null) move(e); });
        cv.addEventListener("pointerup", e => { if (hold == null) return; const v = at(e); say(f, v); hold = null; o.set(f, fix(f, v), name); });
        cv.addEventListener("pointercancel", () => { if (hold == null) return; hold = null; show(f, o.s[f]); o.live(f, o.s[f]); });
        const by = dir => {
            const v = snapping() ? step(x, s, f, dir) : clamp(clamp(s[f]) + dir);
            if (v === s[f]) U.status(snapping() ? "NO ZERO CROSSING FURTHER THAT WAY" : "THE SAMPLE ENDS THERE"); else o.set(f, v, name);
        };
        const what = dir => name + (dir < 0 ? " BACK" : " ON") + ": A SAMPLE, OR TO THE NEXT ZERO CROSSING WITH SNAP TO ZERO";
        return h("figure", { class: "ptfig" }, h("figcaption", null, name, out,
            h("button", { class: "btn small", title: what(-1), "aria-label": name + " BACK", onclick: () => by(-1) }, "◀"),
            h("button", { class: "btn small", title: what(1), "aria-label": name + " ON", onclick: () => by(1) }, "▶")), cv);
    });
    if (s.loop) {
        const cv = h("canvas", { width: W, height: H, class: "still", "aria-label": "THE SEAM" }), note = h("span", { class: "dim" });
        views.push(() => {
            const get = seam(x, s);
            note.textContent = get ? "LOOP END, THEN " + (s.loop === FORWARD ? "LOOP START" : "BACK") : "NO ROOM FOR A LOOP";
            draw(cv, get || (() => null), span(), get ? [{ k: 0, col: U.COL.lgreen }] : []);
        });
        figs.push(h("figure", { class: "ptfig" }, h("figcaption", null, "THE SEAM", note), cv));
    }

    const zoomText = h("span", { class: "mono" });
    const zoom = d => { t.zoom = Math.max(0, Math.min(SPANS.length - 1, t.zoom + d)); head(); paint(); };
    const zin = h("button", { class: "btn small", "aria-label": "ZOOM IN", onclick: () => zoom(-1) }, "+"),
        zout = h("button", { class: "btn small", "aria-label": "ZOOM OUT", onclick: () => zoom(1) }, "−");
    const sw = h("button", { class: "btn small", title: "A POINT YOU SET GOES TO THE NEAREST PLACE WHERE THE WAVE GOES UP THROUGH ZERO", onclick: () => { setSnapping(!snapping()); head(); } });
    function head() {
        sw.textContent = "SNAP TO ZERO: " + (snapping() ? "ON" : "OFF");
        sw.setAttribute("aria-pressed", String(snapping()));
        zin.disabled = t.zoom === 0; zout.disabled = t.zoom === SPANS.length - 1;
        zoomText.textContent = span() + " SAMPLES · " + (span() / rate * 1000).toFixed(1) + " MS";
    }
    head(); paint();
    return { el: ED.tabs.card("THE POINTS UP CLOSE", h("div", { class: "rowbtns" }, sw, h("span", { class: "dim" }, "ZOOM"), zout, zin, zoomText), h("div", { class: "ptgrid" }, figs)),
        fix, show, say };
}

ED.points = { wave, crossing, snap, step, seam, card };
})(globalThis.ED = globalThis.ED || {});
