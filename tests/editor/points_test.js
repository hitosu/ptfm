/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* A sampler instrument's points up close (editor/js/points.js; specs/editor.md, The tabs: The points up close): the
 * zero crossings, SNAP TO ZERO's nearest one within reach and within the other points, the steps, the seam heard.
 *   node tests/editor/points_test.js */
"use strict";
const { ED, check, done } = require("./load.js");
const Q = ED.points, R = ED.rec;

/* a sine of 100 samples a wave, 1000 long, half a sample late: up through zero between 100 n and 100 n + 1 */
const x = Float32Array.from({ length: 1000 }, (_, i) => Math.sin(2 * Math.PI * (i - 0.5) / 100));
const inst = o => Object.assign({ start: 0, end: 1000, loop: 1, loop_start: 0, loop_end: 1000 }, o);
const all = [];
for (let i = 0; i <= 1000; i++) if (Q.crossing(x, i)) all.push(i);
check(all.join() === "1,101,201,301,401,501,601,701,801,901", "crossings: the way up only, one a wave: " + all.join());

const s = inst({ loop_start: 201, loop_end: 601 });
check(Q.snap(x, s, "loop_start", 230, 60) === 201 && Q.snap(x, s, "loop_start", 270, 60) === 301 && Q.snap(x, s, "loop_start", 301, 60) === 301, "snap: the nearest, one already there stays");
check(Q.snap(x, s, "loop_end", 0, 60) === 0 && Q.snap(x, s, "end", 1000, 60) === 1000, "snap: the sample's own ends stay");
check(Q.snap(x, s, "loop_start", 250, 20) === null, "snap: none within reach");
check(Q.snap(x, s, "loop_start", 590, 60) === null && Q.snap(x, s, "loop_start", 590, 100) === 501, "snap: LOOP START keeps the loop room");
check(Q.snap(x, s, "loop_end", 210, 100) === 301, "snap: LOOP END too");
check(Q.snap(x, s, "loop_start", 690, 60) === 701, "snap: a point put past its other one snaps where it is");
check(Q.snap(x, inst({ loop_start: 201, loop_end: 1000, end: 450 }), "loop_start", 440, 60) === 401, "snap: END before LOOP END is the loop's end");
check(Q.snap(new Float32Array(1000), s, "loop_start", 333, 60) === 333, "snap: silence is zero everywhere");
check(Q.snap(new Float32Array(1000).fill(0.2), s, "loop_start", 333, 60) === null, "snap: a wave that never crosses");

check(Q.step(x, s, "loop_start", 1) === 301 && Q.step(x, s, "loop_start", -1) === 101, "step: the next crossing each way");
check(Q.step(x, inst({ loop_start: 1 }), "loop_start", -1) === 0 && Q.step(x, inst({ loop_end: 901 }), "loop_end", 1) === 1000, "step: past the last one, the sample's end");
check(Q.step(x, inst({ loop_start: 501, loop_end: 601 }), "loop_start", 1) === 501, "step: not past the loop's other point");

/* the seam: between two crossings no step bigger than the wave's own; elsewhere a jump */
const jump = i => { const g = Q.seam(x, i); return Math.abs(g(0) - g(-1)); }, own = 2 * Math.PI / 100;
check(jump(s) <= own * 1.01, "seam: between two crossings it goes on as the wave does: " + jump(s).toFixed(4));
check(jump(inst({ loop_start: 226, loop_end: 676 })) > 1.9, "seam: from a trough's place to a top, a jump");
const f = Q.seam(x, s), p = Q.seam(x, inst({ loop: 2, loop_start: 201, loop_end: 204 }));
check(f(-1) === x[600] && f(0) === x[201] && f(400) === x[201], "seam: FORWARD: the last sample, then LOOP START, round again");
check([-1, 0, 1, 2, 3, 4, 5, 6].map(p).every((v, i) => v === x[[203, 203, 202, 201, 201, 202, 203, 203][i]]), "seam: PING-PONG: back from the last sample, on from the first");
check(Q.seam(x, inst({ loop: 0 })) === null && Q.seam(x, inst({ loop_start: 500, loop_end: 501 })) === null, "seam: none with LOOP OFF or no room");
check(Q.seam(x, inst({ loop_start: 201, loop_end: 1000, end: 401 }))(-1) === x[400], "seam: END before LOOP END is where it goes round");

/* the audio a view shows is the record's */
for (const bits of [8, 16]) {
    const v = [0, 5, -5, 100, -128, 127, 0, 3], it = { recs: [{ payload: R.packSample({ name: "T", rate: 8000, length: 8, coding: bits === 16 ? 2 : 1 }, R.ptrEncode(v, bits)) }] };
    const w = Q.wave(it), full = bits === 16 ? 32768 : 128;
    check(w && w.length === 8 && v.every((a, i) => w[i] === a / full) && Q.wave(it) === w, "wave: a " + bits + "-bit sample as its record has it");
}
check(Q.wave(null) === null && Q.wave({ recs: [] }) === null, "wave: a sample with no record: none");
done("points");
