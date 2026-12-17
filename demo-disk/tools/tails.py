#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Vasily Kazantsev
"""OFF where a tail is heard: a track's next note cuts its note before (specs/files/commands.md#new-note), so the
songs and the FUSION cartridge take `OFF` on each note whose sound is still heard (its last block over -60 dB, or a
ghost) when its track's next note starts, and only there: the disk plays as it did when every note rang on into the
next, and the rest of each song shows the cut at work.

  python3 -I demo-disk/tools/tails.py --render BIN [--src DIR]   (from ptfm/)

BIN is the player on the PC, fw/tests/sound/render.c built as fw/tests/run_sound.sh builds it (its --tails names each
such note: a song's cell by its position, row and track, a FUSION layer's by its pattern, row and layer). The disk is
packed (tools/pack.py), every song rendered at VOICES 16 and 12, `OFF` written into each cell named (on the note's
own cell; one holding four commands takes it on the track's next row free before its next note, and with none such it
is left to the cut, listed), and again until no render names one: an `OFF` lets a note ring on as before, which can
leave another heard. A cell holding NEW NOTE's command already is left as it is. Writes the songs' patterns.json and the FUSION cartridge's patterns.json."""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
from common import write_json  # noqa: E402
from compose import parse_cmd  # noqa: E402

NEW_NOTE = (0xD4, 0xD5, 0xD6, 0xD7)
VOICES = (16, 12)
SECONDS = 260                            # (the longest song, and a DJ loop round more than twice)


def cell_has_note(text):
    note = text.split()[0]
    return note not in ("---", "===")


def cmds_of(text):
    return [parse_cmd(t) for t in text.split()[3:]]


def put_off(rows, row, track):
    """OFF for the note at (row, track): its cell, else the track's next cell free before its next note. True if
    written (or there already)"""
    cells = rows[row].split(" | ")
    text = cells[track]
    if not cell_has_note(text):
        return False
    if any(c in NEW_NOTE for c, _ in cmds_of(text)):
        return True
    r, t = row, text
    while True:
        if len(cmds_of(t)) < 4:
            cells = rows[r].split(" | ")
            cells[track] = t + " OFF"
            rows[r] = " | ".join(cells)
            return True
        r += 1
        if r >= len(rows):
            return False
        t = rows[r].split(" | ")[track]
        if cell_has_note(t):
            return False


def main():
    args = sys.argv[1:]
    if "--render" not in args:
        raise SystemExit(__doc__)
    render = Path(args[args.index("--render") + 1]).resolve()
    src = Path(args[args.index("--src") + 1]).resolve() if "--src" in args else TOOLS.parent
    ptfm = TOOLS.parent.parent
    songs = {}
    for d in sorted((src / "songs").iterdir()):
        s = json.loads((d / "song.json").read_text(encoding="ascii"))
        songs[s["name"]] = d
    fusion_file = src / "fusion" / "fusion" / "patterns.json"
    written, missed, rounds = 0, set(), 0
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "demo.ptfmdsk"
        while True:
            rounds += 1
            subprocess.run([sys.executable, "-I", str(ptfm / "tools" / "pack.py"), "--src", str(src), "--out", str(disk)],
                           check=True, cwd=ptfm, stdout=subprocess.DEVNULL)
            listing = subprocess.run([str(render), str(disk), "--list"], check=True, capture_output=True, text=True).stdout
            found = {}                   # folder -> {(pos, row, track)}; "F" -> {(pattern, row, layer)}
            for line in listing.splitlines():
                num, name = line.split(" ", 1)
                for v in VOICES:
                    out = subprocess.run([str(render), str(disk), num, "--tails", "--voices", str(v), "--seconds",
                                          str(SECONDS)], check=True, capture_output=True, text=True).stdout
                    for x in out.splitlines():
                        f = x.split()
                        if f and f[0] == "S":
                            found.setdefault(songs[name], set()).add(tuple(map(int, f[1:])))
                        elif f and f[0] == "F":
                            found.setdefault("F", set()).add(tuple(map(int, f[1:])))
            new = 0
            for d, at in found.items():
                path = fusion_file if d == "F" else d / "patterns.json"
                pats = json.loads(path.read_text(encoding="ascii"))
                by_num = {p["number"]: p for p in pats["patterns"]}
                order = None if d == "F" else json.loads((d / "song.json").read_text(encoding="ascii"))["positions"]
                was = sum(r.count(" OFF") for p in pats["patterns"] for r in p["rows"])
                for a, row, track in sorted(at):
                    p = by_num[a if d == "F" else order[a]]
                    if not put_off(p["rows"], row, track):
                        missed.add((str(path.relative_to(src)), p["number"], row, track))
                now = sum(r.count(" OFF") for p in pats["patterns"] for r in p["rows"])
                if now != was:
                    write_json(path, pats)
                    new += now - was
                    written += now - was
            if not new or rounds >= 6:
                break
    for m in sorted(missed):
        print("tails: left to the cut (four commands, the next note at once): %s pattern %02X row %02X track %d" % m)
    print("tails: %d OFF written in %d rounds" % (written, rounds))
    return 0


if __name__ == "__main__":
    sys.exit(main())
