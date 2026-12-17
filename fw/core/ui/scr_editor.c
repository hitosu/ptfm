/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* The EDITOR (specs/ui/screens/editor.md; the playground's scr-editor.js): the pattern in 8, 4, 2 or 1
 * tracks; REC switches writing (step by step, the loop playing on or not; PLAY: a realtime take that goes round
 * the pattern until PLAY or REC stops it); every change heard at once, whatever plays the pattern; a key
 * writes its note with the current instrument; K1 picks the cell's slot (its volume, or one of its up to
 * four commands), K2 the slot's command, K3 and K4 its values (in the parameter, mixer and FX groups K3
 * picks which, K4 sets it); LFO clears; EDIT the note editor; GLO the pattern's properties; ENV the
 * pattern list; SEL blocks and their menu; ARP the row preview. */
#include <string.h>
#include "ui_core.h"
#include "ui_priv.h"
#include "act.h"
#include "ui_grid.h"
#include "ui_data.h"
#include "ui_cmds.h"
#include "fxdef.h"
#include "ui_ed.h"
#include "ed_pat.h"
#include "../play/player.h"
#include "../play/rec.h"
#include "../store/store.h"

extern const ui_screen_t SCR_EDITOR;

enum { L_NOTE, L_INST, L_VOL, L_CMD, LINES = 7 };
static struct {
    int view, row, track, left, slot;
    uint8_t rec, note_ed, nf_cells, nf_changed, nf_block;  /* nf_block: the note editor on the marked block */
    int nf_line, nf_want, nf_part;
    /* blocks */
    uint8_t marking, block;
    int ar, at;                         /* the mark's anchor */
    int b[4];                           /* r0, r1, t0, t1 */
    uint8_t floating, fl_swap;
    int fl_row, fl_track, fl_src[4];
    uint8_t tmode;
    int transpose, tb[4];
    int chord_row;
    /* the row preview */
    uint8_t arp;
    int arp_step;
    uint32_t arp_t;
    /* takes */
    uint8_t take, armed, take_seen;     /* take_seen: the loop has started (the request is applied a half later) */
    uint8_t take_now;                   /* the take started with no count-in: keys before take_seen land on its row */
    uint8_t play_panel;                 /* PLAY held past the hold delay, REC on: its panel (both ways to a take) */
    int take_row;
    /* opened from a FUSION slot */
    int fusion;
    int want_row, want_track, want_fusion;
    uint8_t want;
} ed = {.view = 8, .slot = 1, .fusion = -1, .chord_row = -1};
static struct {                         /* (SIZE: the arrays apart, all 0 at the start: .bss, not the image) */
    /* the keys */
    int8_t held_track[27];
    uint8_t held_delay[27];             /* (a take's: REAL TIME's note delay) */
    int32_t held_at[27];                /* a take's: its note's row, counted as the player counts the rows it plays (-1:
                                         * written step by step) */
    uint8_t arp_on[16];                 /* the row preview's notes */
} edb;

/* ------------------------------------------------------------------------------- the pattern --- */
/* the pattern edited: the one picked, or the EDITOR's own when that is gone (it is always there) */
static uint8_t pat(void)
{
    if (!ui_pattern_rows(ui_cur.pattern)) ui_cur.pattern = UI_EDITOR_PATTERN;
    return ui_cur.pattern;
}
static int own(void) { return pat() == UI_EDITOR_PATTERN; }
static int rows(void) { return ui_pattern_rows(pat()); }
static int tracks(void) { return ui_pattern_tracks(pat()); }
static const ui_view_t *V(void) { return ui_view(ed.view); }
static int sign(int s) { return s > 0 ? 1 : s < 0 ? -1 : 0; }
static void cell_at(int r, int t, rec_cell_t *c) { ed_cell(pat(), r, t, c); }
static int empty(const rec_cell_t *c) { return !(c->has & (RC_NOTE | RC_INS | RC_VOL)) && !((c->has & RC_CMD) && c->n); }
static int engine_at(int r, int t)
{
    rec_cell_t c;
    cell_at(r, t, &c);
    int ref = (c.has & RC_INS) ? c.cart << 8 | c.slot : ed_inst_at(pat(), r, t);
    if (ref < 0) ref = ui_cur.inst;
    return ui_cart_kind((uint8_t)(ref >> 8));
}

static void scroll_x(void)
{
    int n = V()->n, nt = tracks();
    if (ed.view == 1) ed.left = ed.track;
    else if (ed.view == 2) ed.left = ed.track / 2 * 2;
    else {
        if (ed.track >= ed.left + n - 1 && ed.left + n < nt) ed.left = ed.left + 2 < nt - n ? ed.left + 2 : nt - n;
        if (ed.track <= ed.left && ed.left > 0) ed.left = ed.left - 2 > 0 ? ed.left - 2 : 0;
        while (ed.track >= ed.left + n) ed.left++;
        while (ed.track < ed.left) ed.left--;
    }
    ed.left = ui_clamp(ed.left, 0, nt - n > 0 ? nt - n : 0);
}
static void clamp_cursor(void)
{
    ed.row = ui_clamp(ed.row, 0, rows() - 1 > 0 ? rows() - 1 : 0);
    ed.track = ui_clamp(ed.track, 0, tracks() - 1 > 0 ? tracks() - 1 : 0);
    scroll_x();
}
static int slots(const rec_cell_t *c) { int n = (c->has & RC_CMD) ? c->n : 0; return n + 1 < 4 ? n + 1 : 4; }
static void clamp_slot(void) { rec_cell_t c; cell_at(ed.row, ed.track, &c); ed.slot = ui_clamp(ed.slot, 0, slots(&c)); }

/* where the loop plays this pattern: its row, else -1 */
static int play_row(void)
{
    player_state_t st;
    ui_player_state(&st);
    return st.playing && st.what == PL_LOOP && st.pat == pat() ? st.row : -1;
}
/* the row nearest where the loop is (a take: the cursor follows it) */
static int nearest_row(void)
{
    player_state_t st;
    ui_player_state(&st);
    if (st.what != PL_LOOP || st.pat != pat()) return -1;
    int r = st.row + (st.speed && st.tick * 2 >= st.speed ? 1 : 0);
    return r > rows() - 1 ? rows() - 1 : r;
}
static int recording(void) { return ed.take; }

/* ------------------------------------------------------------------------------- writing --- */
static void stop_recording(void);
static int put_raw(int r, int t, const rec_cell_t *c)
{
    if (r < 0 || r >= rows() || t < 0 || t >= tracks()) return 0;
    if (ed_put_cell(pat(), r, t, c && !empty(c) ? c : 0)) { stop_recording(); return 0; }   /* (a take ends there) */
    if (ed.note_ed) ed.nf_changed = 1;
    return 1;
}
/* a cell as CELL_SET carries it (14 B: what it has, note, instrument, volume, its commands; what it lacks 0) */
static void cell_pack(const rec_cell_t *c, uint8_t *o)
{
    memset(o, 0, 14);
    if (!c || empty(c)) return;
    o[0] = c->has;
    if (c->has & RC_NOTE) o[1] = c->note;
    if (c->has & RC_INS) { o[2] = c->cart; o[3] = c->slot; }
    if (c->has & RC_VOL) o[4] = c->vol;
    if (c->has & RC_CMD) { o[5] = c->n; memcpy(o + 6, c->cmd, 2u * c->n); }
}
/* a cell written by hand: CELL_SET, its place from the cursor's (a take's cells are written as it goes) */
static int put(int r, int t, const rec_cell_t *c)
{
    if (recording()) return put_raw(r, t, c);
    uint8_t a[16] = {(uint8_t)(r - ed.row), (uint8_t)(t - ed.track)};
    cell_pack(c, a + 2);
    int k = act(A_CELL_SET, a, 16);
    return k == ACT_OK || k == ACT_SKIP;
}
static void cursor_to(int r, int t)     /* the cursor moved by hand: a CURSOR */
{
    uint8_t cu[2] = {(uint8_t)(r - ed.row), (uint8_t)(t - ed.track)};
    act(A_CURSOR, cu, 2);
}
static void advance(void)
{
    rec_pat_t p;
    if (!rec_pattern(pat(), &p) && p.step) cursor_to(ui_clamp(ed.row + p.step, 0, rows() - 1), ed.track);
}
/* a note at a cell: the current instrument and its volume (a key's: ui_key_vol); the cell's commands stay */
static void note_into(rec_cell_t *c, int m, int vol)
{
    c->has |= RC_NOTE | RC_INS | RC_VOL;
    c->note = (uint8_t)m;
    c->cart = (uint8_t)(ui_cur.inst >> 8);
    c->slot = (uint8_t)ui_cur.inst;
    c->vol = (uint8_t)vol;
}
/* key n's note at a cell */
static void write_note(int r, int t, int n, rec_cell_t *c) { cell_at(r, t, c); note_into(c, ui_midi(n), ui_key_vol(n)); }
static void sound(int n, int down)
{
    int m = ui_midi(n);
    if (m < 12 || m > 127) return;
    if (!down) { player_key_off((uint8_t)m); return; }
    pl_inst_t in = {(uint8_t)(ui_cur.inst >> 8), (uint8_t)ui_cur.inst};
    player_key_on((uint8_t)m, in, (uint8_t)ui_key_vol(n));
}

static void start_take(int now)
{
    if (!now && ui_set[S_COUNT_IN] == 3) { ed.armed = 1; return; }         /* COUNT-IN KEY: the first key starts it */
    ed.take_row = ed.row;
    ed.take = 1;
    ed.take_seen = 0;
    ed.take_now = now || !ui_set[S_COUNT_IN];
    if (!now && (ui_set[S_COUNT_IN] == 1 || ui_set[S_COUNT_IN] == 2)) {   /* 1 or 2 bars counted first, at the song's
                                                                         * tempo: the take starts on the beat after */
        ui_song_t s;
        int d = ui_song(ui_cur.song, &s) ? s.ticks * s.rpb : 0;
        player_count_in(ui_set[S_COUNT_IN], d ? s.tempo * 240 / d : 1200);
    }
    player_play_pattern(pat(), (uint8_t)ed.row);
}
static int armed(void) { return ed.armed; }             /* (COUNT-IN KEY: the count-in's box says TAKE ARMED) */
static int counting(void)                               /* the take's count-in under way: keys heard, not written */
{
    player_state_t st;
    ui_player_state(&st);
    return st.count_beats != 0;
}
static void stop_recording(void)
{
    if (ed.take) {
        player_count_stop();                            /* (a count-in under way: dropped, the take with it) */
        player_pause();
        ed.take = 0;
        ed.row = ed.take_row;                           /* (back where it started: to hear it, or record again) */
        ui_toast_t(TX("TAKE STOPPED"));
    }
}

/* a take heard (its count-in over, the loop playing): where the loop is, as the player last said */
static int taking(player_state_t *st)
{
    ui_player_state(st);
    return recording() && st->playing && st->what == PL_LOOP;
}
static const uint8_t QUANT_ROWS[5] = {2, 3, 4, 1, 0};   /* SETTINGS' QUANTIZE: 2 ROWS, 3 ROWS, 4 ROWS, ROW; REAL TIME 0 */
/* where a take's key lands by QUANTIZE (specs/ui/screens/editor.md#realtime-takes), from where the loop is (st: its row
 * and tick): the nearest line of 2, 3 or 4 rows from the pattern's start (halves up), ROW the nearest row; REAL TIME the
 * row it falls in, its tick a note delay EDx (at most 15). *row, *delay; returns how many rows on from the one playing
 * it is: > 0 its line ahead (past the pattern's end: row 0, the take going round), else its row started */
static int landing(const player_state_t *st, int *row, int *delay)
{
    int q = QUANT_ROWS[ui_set[S_QUANTIZE]], sp = st->speed ? st->speed : 1, tk = st->tick < sp ? st->tick : 0;
    int at = st->row * sp + tk;                         /* (the place in ticks) */
    int l = q ? (2 * at + q * sp) / (2 * q * sp) * q : st->row;   /* (its line: round(at / (q x speed)) x q) */
    *delay = q ? 0 : tk < 15 ? tk : 15;
    if (l >= rows()) { *row = 0; return rows() - st->row; }
    *row = l;
    return l - st->row;
}
/* a take's command in a cell (REAL TIME's EDx, Kxx): those of its code there before taken out (hi >= 0: those of that
 * high nibble only), then x if there is room (x 0: none); the cell's other commands stay. 0: no room for x */
static int take_cmd(rec_cell_t *c, int code, int hi, const uint8_t *x)
{
    int j = 0;
    if (!(c->has & RC_CMD)) c->n = 0;
    for (int k = 0; k < c->n; k++)
        if (c->cmd[k][0] != code || (hi >= 0 && c->cmd[k][1] >> 4 != hi)) { c->cmd[j][0] = c->cmd[k][0]; c->cmd[j++][1] = c->cmd[k][1]; }
    c->n = (uint8_t)j;
    if (x && j < 4) { c->cmd[j][0] = x[0]; c->cmd[j][1] = x[1]; c->n++; }
    if (c->n) c->has |= RC_CMD;
    else c->has &= (uint8_t)~RC_CMD;
    return !x || j < 4;
}
static void keep_held(int n, int t, int32_t at, int delay)    /* key n's note: its track, its row's count (a take's;
                                                                 * -1 step by step), its note delay */
{
    edb.held_track[n] = (int8_t)t;
    edb.held_at[n] = at;
    edb.held_delay[n] = (uint8_t)delay;
}

static void key_down(int n)
{
    int m = ui_midi(n);
    if (m < 12 || m > 127) return;
    rec_cell_t c;
    player_state_t st;
    /* PLAY held + a key, or the take armed (COUNT-IN KEY): a take that starts with this note, on the cursor's row:
     * written first, the loop playing it as it starts (the player counts the rows from the pattern's start, its row 0
     * the first) */
    if ((ui_held(B_PLAY) || ed.armed) && ed.rec && !recording()) {
        ui_consume(B_PLAY);
        ed.armed = 0;
        ed.play_panel = 0;
        write_note(ed.row, ed.track, n, &c);
        take_cmd(&c, 0x0E, 0xD, 0);
        if (!put(ed.row, ed.track, &c)) return;         /* (the edit memory full: no take, as one it ends) */
        start_take(1);
        keep_held(n, ed.track, ed.row + 1, 0);
        return;
    }
    /* the next track from the cursor's no held key's note is on (a chord spreading) */
    int t = ed.track;
    for (int busy = 1; busy && t < tracks() - 1;) {
        busy = 0;
        for (int k = 0; k < 27; k++) if (edb.held_track[k] == t) busy = 1;
        if (busy) t++;
    }
    /* a take started at once, its loop not seen playing yet (the player takes the request a half or two later): the key
     * lands on the take's first row too, with the first key's chord, heard there (its row's count: row + 1) */
    if (recording() && ed.take_now && !ed.take_seen) {
        write_note(ed.take_row, t, n, &c);
        take_cmd(&c, 0x0E, 0xD, 0);
        if (put(ed.take_row, t, &c)) {
            keep_held(n, t, ed.take_row + 1, 0);
            player_take_cell(t, ed.take_row, (uint32_t)ed.take_row + 1, 0);
        }
        return;
    }
    /* a take: the note lands as QUANTIZE says and is heard at once by its track (not as the keys), standing in for its
     * cell on a line ahead that pass; a chord spreading */
    if (taking(&st)) {
        if (st.pat != pat()) return;
        int row, d, ahead = landing(&st, &row, &d);
        uint8_t x[2] = {0x0E, (uint8_t)(0xD0 | d)};     /* (EDx) */
        write_note(row, t, n, &c);
        take_cmd(&c, 0x0E, 0xD, d ? x : 0);
        if (put(row, t, &c)) {
            keep_held(n, t, (int32_t)st.rows_played + ahead, d);
            player_take_cell(t, row, ahead > 0 ? st.rows_played + (uint32_t)ahead : 0, 0);
        }
        return;
    }
    sound(n, 1);
    if (recording()) return;                            /* (the count-in: heard, not written) */
    /* step by step: a chord spreads to the next tracks on the same row */
    int row = ed.row, held = 0, maxt = -1;
    t = ed.track;
    for (int k = 0; k < 27; k++) if (edb.held_track[k] >= 0) { held = 1; if (edb.held_track[k] > maxt) maxt = edb.held_track[k]; }
    if (!held || ed.chord_row < 0) {                    /* (a note alone: WRITE_NOTE at the cursor, then EDIT STEP's
                                                         * move a CURSOR of its own) */
        rec_pat_t p;
        uint8_t a[2] = {(uint8_t)m, (uint8_t)ui_key_vol(n)}, cu[2] = {0, 0};
        ed.chord_row = row;
        if (act(A_WRITE_NOTE, a, 2) != ACT_OK) return;
        keep_held(n, t, -1, 0);
        if (!rec_pattern(pat(), &p) && p.step) cu[0] = (uint8_t)(ui_clamp(ed.row + p.step, 0, rows() - 1) - ed.row);
        act(A_CURSOR, cu, 2);
        return;
    }
    row = ed.chord_row; t = maxt + 1;
    if (t >= tracks()) return;
    write_note(row, t, n, &c);
    if (put(row, t, &c)) keep_held(n, t, -1, 0);
}
static void key_up(int n)
{
    sound(n, 0);
    int t = edb.held_track[n], d = edb.held_delay[n];
    int32_t from = edb.held_at[n];
    edb.held_track[n] = -1;
    int any = 0;
    for (int k = 0; k < 27; k++) if (edb.held_track[k] >= 0) any = 1;
    if (!any) ed.chord_row = -1;
    player_state_t st;
    if (t < 0 || from < 0 || !taking(&st) || st.pat != pat()) return;
    /* a take's: its note let go now, its note off on the nearest row (REAL TIME: a key off Kxx at its tick, on the row it
     * falls in), a row after its note at least (past the pattern's end: the next pass's rows, the take going round),
     * standing in for itself there that pass; a note there ends it already (nothing written). REAL TIME let go in its
     * note's own row after its delay: Kxx in its cell */
    int sp = st.speed ? st.speed : 1, tk = st.tick < sp ? st.tick : 0, real = !QUANT_ROWS[ui_set[S_QUANTIZE]];
    int32_t now = (int32_t)st.rows_played, at = now + (!real && 2 * tk >= sp);
    if (at <= from && !(real && at == from && tk > d)) at = from + 1;
    int row = (st.row + (int)(at - now)) % rows(), own = at == from;
    rec_cell_t c;
    cell_at(row, t, &c);
    uint8_t x[2] = {0x14, (uint8_t)tk};                 /* (Kxx) */
    if (((c.has & RC_NOTE) && !own) || (real && !take_cmd(&c, 0x14, -1, x))) at = now;   /* (nothing written) */
    else {
        if (!real) { c.has |= RC_NOTE; c.note = REC_NOTE_OFF; }  /* (the cell's commands stay) */
        if (!put(row, t, &c)) at = now;
    }
    player_take_cell(t, row, at > now ? (uint32_t)at : 0, 1);   /* (let go now, written or not) */
}

/* ------------------------------------------------------------------------ K1-K4 on a cell --- */
static void cmd_text3(const uint8_t *x, char *o) { ui_cmd_text(x[0], x[1], o); }
static void show_cmd(const char *knob, const uint8_t *x, int eng)
{
    char a[4], w[40];
    cmd_text3(x, a);
    ui_cmd_words(x[0], x[1], eng, w, sizeof w);
    ui_show_knob(knob ? knob : a, w);
}
/* a command K2 gives on landing on an entry; 0 none */
static int fresh(int i, int eng, const uint8_t *taken, int nt, uint8_t *x)
{
    const ui_entry_t *e = &UI_ENTRIES[i];
    if (e->code < 0) return 0;
    if (e->code >= CE_GROUP) {
        uint8_t codes[64];
        int n = ui_cmd_codes(e->code - CE_GROUP, eng, codes, 64);
        for (int k = 0; k < n; k++) {
            int used = 0;
            for (int j = 0; j < nt; j++) if (taken[j] == codes[k]) used = 1;
            if (used) continue;
            x[0] = codes[k];
            int mx = ui_cmd_max(codes[k], eng);
            x[1] = (uint8_t)(e->code - CE_GROUP == CG_PARAM ? (mx < 64 ? mx : 64) : e->code - CE_GROUP == CG_MIXER ? 0x7F : 0);
            return 1;
        }
        return 0;
    }
    x[0] = (uint8_t)e->code;
    x[1] = (uint8_t)(e->sub >= 0 ? e->sub << 4 : e->min);
    return 1;
}
static void remove_cmd(rec_cell_t *c, int k)
{
    for (int j = k; j < c->n - 1; j++) { c->cmd[j][0] = c->cmd[j + 1][0]; c->cmd[j][1] = c->cmd[j + 1][1]; }
    c->n--;
    if (!c->n) c->has &= (uint8_t)~RC_CMD;
}
static void set_cmd(rec_cell_t *c, int k, const uint8_t *x)
{
    if (k >= c->n) k = c->n++;
    c->cmd[k][0] = x[0];
    c->cmd[k][1] = x[1];
    c->has |= RC_CMD;
}
static void cell_knob(int e, int s, int coarse)
{
    int r = ed.row, t = ed.track, eng = engine_at(r, t);
    rec_cell_t c;
    cell_at(r, t, &c);
    if (!(c.has & RC_CMD)) c.n = 0;
    char v[40];
    if (e == K_K1) {
        ed.slot = ui_clamp(ed.slot + sign(s), 0, slots(&c));
        if (!ed.slot) { ui_show_knob_t(TX("K1"), T("VOLUME")); return; }
        if (ed.slot - 1 < c.n) {
            char w[32];
            ui_cmd_words(c.cmd[ed.slot - 1][0], c.cmd[ed.slot - 1][1], eng, w, sizeof w);
            ui_fmt(v, sizeof v, T("CMD %d %s"), ed.slot, w);
        } else ui_fmt(v, sizeof v, T("CMD %d EMPTY"), ed.slot);
        ui_show_knob_t(TX("K1"), v);
        return;
    }
    if (ed.slot == 0) {                                 /* the volume: K3 by 16, K4 by 1; past 7F: its default */
        if (e == K_K2) { ui_show_knob_t(TX("K3, K4"), T("THE VOLUME")); return; }
        int step = e == K_K3 || coarse ? 16 : 1, cv = (c.has & RC_VOL) ? c.vol : 0x80, nv = cv + s * step;
        if (nv > 0x7F) c.has &= (uint8_t)~RC_VOL;
        else { c.has |= RC_VOL; c.vol = (uint8_t)ui_clamp(nv, 0, 0x7F); }
        ui_show_knob_t(TX("VOLUME"), (c.has & RC_VOL) ? ui_hex2(c.vol) : T(".. AS THE INSTRUMENT"));
    } else {
        int k = ed.slot - 1;
        uint8_t *x = k < c.n ? c.cmd[k] : 0, nx[2];
        int en = x ? ui_cmd_entry(x[0], x[1]) : 0;
        if (en < 0) en = 0;
        const ui_entry_t *ent = &UI_ENTRIES[en];
        if (e == K_K2) {
            uint8_t others[4];
            int no = 0;
            for (int j = 0; j < c.n; j++) if (j != k) others[no++] = c.cmd[j][0];
            /* each code at most once in a cell: entries another slot holds are skipped */
            int ok[96], nok = 0, at = 0;
            for (int i = 0; i < UI_NENTRIES; i++) {
                const ui_entry_t *q = &UI_ENTRIES[i];
                int skip = 0;
                if (i != en && q->code >= 0 && q->code < CE_GROUP)
                    for (int j = 0; j < no; j++) if (others[j] == q->code) skip = 1;
                if (skip) continue;
                if (i == en) at = nok;
                ok[nok++] = i;
            }
            int i = ok[ui_clamp(at + s, 0, nok - 1)];
            if (i == en && x) { nx[0] = x[0]; nx[1] = x[1]; set_cmd(&c, k, nx); }
            else if (fresh(i, eng, others, no, nx)) set_cmd(&c, k, nx);
            else if (x) remove_cmd(&c, k);
            if (k < c.n) {
                char a[4];
                cmd_text3(c.cmd[k], a);
                int ne = ui_cmd_entry(c.cmd[k][0], c.cmd[k][1]);
                ui_fmt(v, sizeof v, "%s %s", a, ne > 0 ? T(UI_ENTRIES[ne].name) : "");
                ui_show_knob_t(TX("K2"), v);
            } else ui_show_knob_t(TX("K2"), T("NO COMMAND"));
        } else if (!x) { ui_show_knob(e == K_K3 ? T("K3") : T("K4"), T("K2 PICKS A COMMAND")); return; }
        else if (ent->digits == 2 || ent->digits == 1) {
            if (e == K_K3 && ent->digits == 1) { ui_show_knob_t(TX("K3"), T("K4 SETS IT")); return; }
            int d = sign(s);
            if (e == K_K3) x[1] = (uint8_t)(ui_clamp((x[1] >> 4) + d, 0, 15) << 4 | (x[1] & 15));
            else x[1] = (uint8_t)((x[1] & 0xF0) | ui_clamp((x[1] & 15) + d, 0, 15));
            if (x[1] < ent->min) x[1] = ent->min;       /* a punch-in: never 00 */
            show_cmd(0, x, eng);
        } else if (ent->digits == -1) {
            int g = ent->code - CE_GROUP;
            if (e == K_K3) {                            /* which parameter */
                uint8_t codes[64], nc = 0, all[64];
                int n = ui_cmd_codes(g, eng, all, 64);
                for (int i = 0; i < n; i++) {
                    int taken = 0;
                    for (int j = 0; j < c.n; j++) if (j != k && c.cmd[j][0] == all[i]) taken = 1;
                    if (!taken) codes[nc++] = all[i];
                }
                int at = 0;
                for (int i = 0; i < nc; i++) if (codes[i] == x[0]) at = i;
                if (nc) {
                    x[0] = codes[ui_clamp(at + sign(s), 0, nc - 1)];
                    int mx = ui_cmd_max(x[0], eng);
                    if (x[1] > mx) x[1] = (uint8_t)mx;
                }
                char nm[32];
                ui_cmd_code_name(x[0], eng, nm, sizeof nm);
                ui_show_knob_t(TX("K3"), nm);
            } else {
                x[1] = (uint8_t)ui_clamp(x[1] + s * (coarse ? 16 : 1), 0, ui_cmd_max(x[0], eng));
                show_cmd(0, x, eng);
            }
        } else { char a[4]; cmd_text3(x, a); ui_show_knob(a, T("NO VALUE")); return; }
    }
    put(r, t, &c);
    clamp_slot();
}

/* --------------------------------------------------------------------------------- blocks --- */
/* a block as the block actions carry it: its corner from the cursor, its rows and tracks less 1; then x, y */
static void blk_put(uint8_t *a, const int *b, int x, int y)
{
    a[0] = (uint8_t)(b[0] - ed.row); a[1] = (uint8_t)(b[2] - ed.track);
    a[2] = (uint8_t)(b[1] - b[0]); a[3] = (uint8_t)(b[3] - b[2]);
    a[4] = (uint8_t)x; a[5] = (uint8_t)y;
}
static int blk_act(int id, const int *b, int x, int y) { uint8_t a[6]; blk_put(a, b, x, y); return act(id, a, 6); }
static int blk_of(const uint8_t *p, int *b)            /* the block a block action names; 0: not within the pattern */
{
    b[0] = ed.row + (int8_t)p[0]; b[1] = b[0] + p[2]; b[2] = ed.track + (int8_t)p[1]; b[3] = b[2] + p[3];
    return b[0] >= 0 && b[1] < rows() && b[2] >= 0 && b[3] < tracks();
}
static void block_of_anchor(void)
{
    ed.b[0] = ed.ar < ed.row ? ed.ar : ed.row; ed.b[1] = ed.ar > ed.row ? ed.ar : ed.row;
    ed.b[2] = ed.at < ed.track ? ed.at : ed.track; ed.b[3] = ed.at > ed.track ? ed.at : ed.track;
    ed.block = 1;
}
static void block_rect(int *b)
{
    if (ed.block) { memcpy(b, ed.b, sizeof ed.b); return; }
    b[0] = b[1] = ed.row;
    b[2] = b[3] = ed.track;
}
/* a block changed cell by cell, as one edit: f makes each cell of tracks t0..t1 (ed_old reads the old ones) */
static int each_track(int t0, int t1, ed_fn f, void *a)
{
    return ed_rewrite(pat(), t0, t1 < tracks() - 1 ? t1 : tracks() - 1, f, a, -1, -1, -1) == 0;
}
static int bl[4];
static int in_rows(int r) { return r >= bl[0] && r <= bl[1]; }
static void f_clear(int t, int r, rec_cell_t *c, void *a) { (void)t; (void)a; if (in_rows(r)) memset(c, 0, sizeof *c); }
static int paste_r0, paste_t0, paste_mix;
static void f_paste(int t, int r, rec_cell_t *c, void *a)
{
    (void)a;
    int rr = r - paste_r0;
    if (rr < 0 || rr >= ed_clip_rows()) return;
    rec_cell_t x;
    int has = ed_clip_cell(rr, t - paste_t0, &x);
    if (paste_mix && (!empty(c) || !has)) return;
    *c = x;
}
static void f_rows(int t, int r, rec_cell_t *c, void *a)
{
    int ins = *(int *)a;
    if (r < bl[0]) return;
    if (ins) { if (r == bl[0]) memset(c, 0, sizeof *c); else ed_old(t, r - 1, c); }
    else ed_old(t, r + 1, c);                           /* (past the last row: none) */
}
static void f_transpose(int t, int r, rec_cell_t *c, void *a)
{
    (void)t;
    if (in_rows(r) && (c->has & RC_NOTE) && c->note != REC_NOTE_OFF) c->note = (uint8_t)ui_clamp(c->note + *(int *)a, 12, 127);
}
/* INTERPOLATE: a command the block's first and last rows both hold goes on every row between, its value
 * stepping from one to the other; else the volumes of the notes step. At the block's first row each
 * track's sweep is found from its first and last cells */
static struct { int code, v0, v1; } ip;
static int ip_step(int v0, int v1, int r)
{
    int n = bl[1] - bl[0] > 1 ? bl[1] - bl[0] : 1;
    return v0 + ((v1 - v0) * (r - bl[0]) * 2 + (v1 >= v0 ? n : -n)) / (2 * n);
}
static void f_interp(int t, int r, rec_cell_t *c, void *a)
{
    (void)a;
    if (r == bl[0]) {
        rec_cell_t a0, a1;
        ed_old(t, bl[0], &a0);
        ed_old(t, bl[1], &a1);
        ip.code = -1;
        for (int i = 0; i < ((a0.has & RC_CMD) ? a0.n : 0) && ip.code < 0; i++)
            for (int j = 0; j < ((a1.has & RC_CMD) ? a1.n : 0); j++)
                if (a0.cmd[i][0] == a1.cmd[j][0] && ui_cmd_entry(a0.cmd[i][0], a0.cmd[i][1]) == ui_cmd_entry(a1.cmd[j][0], a1.cmd[j][1])) {
                    ip.code = a0.cmd[i][0]; ip.v0 = a0.cmd[i][1]; ip.v1 = a1.cmd[j][1];
                    break;
                }
        if (ip.code < 0) { ip.v0 = (a0.has & RC_VOL) ? a0.vol : 0x7F; ip.v1 = (a1.has & RC_VOL) ? a1.vol : 0x7F; }
    }
    if (!in_rows(r)) return;
    if (ip.code >= 0) {
        if (r == bl[0] || r == bl[1]) return;
        uint8_t nx[2] = {(uint8_t)ip.code, (uint8_t)ip_step(ip.v0, ip.v1, r)};
        int k = -1;
        for (int q = 0; q < c->n; q++) if (c->cmd[q][0] == ip.code) k = q;
        if (k >= 0) set_cmd(c, k, nx); else if (c->n < 4) set_cmd(c, c->n, nx);
    } else if ((c->has & RC_NOTE) && c->note != REC_NOTE_OFF) { c->has |= RC_VOL; c->vol = (uint8_t)ip_step(ip.v0, ip.v1, r); }
}
/* MOVE / SWAP: the block floats over the grid (its cells read where it was); SEL puts it down: its cells
 * at the new place; MOVE empties the old one, SWAP fills it with what was at the new place */
static rec_pat_t fl_p;
static rec_cur_t fl_cur[16];
static int fl_over(int r, int t, rec_cell_t *c)
{
    int rr = r - ed.fl_row, tt = t - ed.fl_track, rn = ed.fl_src[1] - ed.fl_src[0] + 1, tn = ed.fl_src[3] - ed.fl_src[2] + 1;
    if (!ed.floating || rr < 0 || rr >= rn || tt < 0 || tt >= tn || tt >= 16) return 0;
    if (!rec_cur_at(&fl_cur[tt], ed.fl_src[0] + rr, c)) memset(c, 0, sizeof *c);
    return 1;
}
static void f_drop(int t, int r, rec_cell_t *c, void *a)
{
    (void)a;
    int dr = ed.fl_row - ed.fl_src[0], dt = ed.fl_track - ed.fl_src[2];
    int in_dest = r >= ed.fl_row && r <= ed.fl_row + ed.fl_src[1] - ed.fl_src[0] && t >= ed.fl_track && t <= ed.fl_track + ed.fl_src[3] - ed.fl_src[2];
    int in_src = r >= ed.fl_src[0] && r <= ed.fl_src[1] && t >= ed.fl_src[2] && t <= ed.fl_src[3];
    if (in_dest) ed_old(t - dt, r - dr, c);
    else if (in_src) { if (ed.fl_swap) ed_old(t + dt, r + dr, c); else memset(c, 0, sizeof *c); }
}
static void drop_float(void)
{
    int tn = ed.fl_src[3] - ed.fl_src[2];
    int t0 = ed.fl_src[2] < ed.fl_track ? ed.fl_src[2] : ed.fl_track;
    int t1 = ed.fl_src[3] > ed.fl_track + tn ? ed.fl_src[3] : ed.fl_track + tn;
    each_track(t0, t1, f_drop, 0);
    ed.floating = 0;
}
static void take_inst(int from) { if (act(A_TAKE_CELL_INSTRUMENT, 0, 0) == ACT_NOTMET) ui_refuse_t(from, TX("NO INSTRUMENT HERE")); }
static int take_inst_do(void)           /* TAKE_CELL_INSTRUMENT: the cell's instrument (else its track's there) the current one */
{
    rec_cell_t c;
    cell_at(ed.row, ed.track, &c);
    int ref = (c.has & RC_INS) ? c.cart << 8 | c.slot : ed_inst_at(pat(), ed.row, ed.track), r = ACT_OK;
    char nm[16], rt[8], v[48];
    if (ref < 0 || !ui_inst_name((uint16_t)ref, nm)) return ACT_NOTMET;
    if (ref == ui_cur.inst) r = ACT_SKIP;               /* (told all the same) */
    ui_set_inst((uint16_t)ref);
    ui_ref_text(rt, (uint16_t)ref);
    int eng = ui_cart_kind((uint8_t)(ref >> 8));
    ui_fmt(v, sizeof v, "%s %s %s", rt, nm, T(ENG_SHORT[eng]));
    ui_toast(v);
    return r;
}

enum { M_MARK = 1, M_TAKE, M_COPY, M_CUT, M_PASTE, M_PASTE_MIX, M_CLEAR, M_MOVE, M_SWAP, M_INSERT, M_DELETE, M_TRANSPOSE,
       M_INTERP, M_REVERT, M_RECORD, M_NEW_PAT, M_LOAD_PAT, M_STORE_PAT };
/* REVERT (specs/ui/saving.md#revert): the pattern shown as saved, every cell, its tracks, rows and edit step; what
 * plays it hears it so from its next row */
static void revert_go(void)
{
    ui_edit_revert(REC_PATTERN, pat(), 0);
    clamp_cursor();
    clamp_slot();
}

/* the EDITOR's own pattern (specs/ui/screens/editor.md#the-editors-own-pattern): SEL's NEW PATTERN, LOAD A PATTERN
 * (a copy into it), STORE IN A PATTERN (a copy of what the EDITOR shows into a numbered one, the EDITOR following);
 * every way to another pattern asks first while the EDITOR's own holds anything (ed_own_ask) */
static void go_to(int n)
{
    stop_recording();
    ui_cur.pattern = (uint8_t)n;
    ed.row = 0; ed.left = 0;
    clamp_cursor();
    clamp_slot();
}
static void own_new(void) { uint8_t a[2] = {0, (uint8_t)ed.track}; act(A_PATTERN_EMPTY, a, 2); }
static int load_from, store_to, store_new;
static void load_go(void) { uint8_t a[3] = {(uint8_t)load_from, 0, (uint8_t)ed.track}; act(A_PATTERN_LOAD, a, 3); }
static void load_pick(int n) { load_from = n; ed_own_ask(load_go); }
static void store_go(void) { uint8_t a[2] = {(uint8_t)store_to, (uint8_t)store_new}; act(A_PATTERN_STORE, a, 2); }
/* PATTERN_OPEN, _EMPTY, _LOAD, _STORE: a pattern into the EDITOR (anywhere: shown when it is next), the cursor where it
 * was put (STORE: kept) */
static int pat_act(int id, const uint8_t *p)
{
    rec_pat_t q;
    int r = ACT_OK, row = 0, track = 0;
    if (id == A_PATTERN_OPEN || id == A_PATTERN_LOAD) { row = p[1]; track = p[2]; }   /* (EMPTY, STORE: 2 B) */
    switch (id) {
    case A_PATTERN_OPEN:
        if (p[0] > 0xFD || rec_pattern(p[0], &q)) return ACT_NOTMET;
        go_to(p[0]);
        break;
    case A_PATTERN_EMPTY:
        ed_own_empty();                                 /* (8 x 64 again, whatever its size was) */
        go_to(UI_EDITOR_PATTERN);
        row = p[0]; track = p[1];
        break;
    case A_PATTERN_LOAD:
        if (p[0] > 0xFD || rec_pattern(p[0], &q)) return ACT_NOTMET;
        if (ed_copy_pattern(p[0], UI_EDITOR_PATTERN)) return ACT_FULL;
        go_to(UI_EDITOR_PATTERN);
        ui_toast(ui_txt_h(TX("PATTERN # LOADED"), p[0]));
        break;
    default: {                                          /* STORE: number, 1 NEW (it comes out under that number) */
        int from = pat();
        row = ed.row; track = ed.track;
        if (p[0] > 0xEF || p[0] == from || (p[1] && rec_free_pattern() != p[0])) return ACT_NOTMET;
        if (ed_copy_pattern((uint8_t)from, p[0])) return ACT_FULL;
        if (from == UI_EDITOR_PATTERN) ed_own_empty();  /* (its notes moved into the numbered one) */
        go_to(p[0]);
        ui_toast(ui_txt_h(TX("STORED IN PATTERN #"), p[0]));
    }
    }
    ed.row = row; ed.track = track;
    clamp_cursor();
    clamp_slot();
    ui_dirty();
    return r;
}
static void store_own(void) { if (own()) store_go(); else ed_own_ask(store_go); }   /* (from a numbered one: as any move) */
static void store_answer(int a) { if (a == 1) store_own(); }
static void store_pick(int n)
{
    store_new = n == ED_PICK_NEW;
    if (n == ED_PICK_NEW && (n = rec_free_pattern()) < 0) { ui_toast_t(TX("NO FREE PATTERN")); return; }
    store_to = n;
    if (!ed_pattern_holds((uint8_t)n)) { store_own(); return; }
    const char *lines[2] = {ui_txt_h(TX("PATTERN # WILL BE REPLACED"), n), T("DO YOU WANT TO CONTINUE?")};   /* (the
                                                         * question copies its lines) */
    ui_ask_t(lines, 2, TX("YES"), TX("NO"), store_answer);
}

/* SEL -> RECORD PATTERN (ui_recpat.c): REC puts its notes into the cursor's track from the cursor's
 * row on to the pattern's end, or once, at the song's ROWS A BEAT; each note the current instrument's, a step off
 * leaves its cell as it is; with A STEP LONG note offs on empty cells. One edit. */
static int song_rpb(void) { ui_song_t s; return ui_song(ui_cur.song, &s) && s.rpb ? s.rpb : 4; }
static uint16_t rp_sound(void) { return ui_cur.inst; }
static int rp_song(rec_song_t *s)                       /* the preview: the song's tempo, the track's mixer */
{
    if (rec_song(ui_cur.song, s)) return -1;
    memcpy(s->mix[0], s->mix[ed.track & 15], RM_N);
    return 0;
}
static void rp_pause(void) { player_state_t st; ui_player_state(&st); if (st.playing) player_pause(); }
static int rp_where(g_run_t *r, char *buf, int n)
{
    int k = ui_fmt(buf, n, T("ROW %s"), ui_hex2(ed.row)) + 1;
    ui_fmt(buf + k, n - k, T(" OF %s"), ui_hex2(rows()));
    r[0] = (g_run_t){T("FROM "), C_LGREY};
    r[1] = (g_run_t){buf, C_WHITE};
    r[2] = (g_run_t){buf + k, C_LGREY};
    return 3;
}
/* its notes and (A STEP LONG) note offs, the latter on empty cells only: one edit, all or nothing */
static void f_rp(int t, int r, rec_cell_t *c, void *a)
{
    const uint8_t *const *plan = a;                     /* (on, off: a row each) */
    (void)t;
    if (plan[0][r]) note_into(c, ui_rp.note, ui_set[S_KEYS_VOLUME]);
    else if (plan[1][r] && empty(c)) { memset(c, 0, sizeof *c); c->has = RC_NOTE; c->note = REC_NOTE_OFF; }
}
static int rp_write(void)
{
    int notes;
    uint8_t on[PAT_ROWS_MAX], off[PAT_ROWS_MAX];
    const uint8_t *plan[2] = {on, off};
    notes = ui_rp_plan(rows(), ed.row, 0, ui_rp_step_rows(song_rpb()), 0, on, off);
    if (!each_track(ed.track, ed.track, f_rp, plan)) return 0;
    if (ed.note_ed) ed.nf_changed = 1;
    ui_toast(ui_txt_d(notes == 1 ? TX("PATTERN: # NOTE") : TX("PATTERN: # NOTES"), notes));
    return 1;
}
static void record_pattern(void)
{
    rec_cell_t c;
    cell_at(ed.row, ed.track, &c);
    const char *title = ui_txt_h(TX("RECORD PATTERN INTO TRACK #"), ed.track);   /* (the recorder copies it) */
    ui_rp_open_t o = {B_SEL, title, song_rpb(), (c.has & RC_NOTE) && c.note != REC_NOTE_OFF ? c.note : 60, TX("TO THE END"),
                      rp_sound, rp_song, rp_pause, rp_where, rp_write};
    ui_rp_open(&o);
}
static void block_pick(int a)
{
    int b[4];
    block_rect(b);
    memcpy(bl, b, sizeof bl);
    ed.marking = 0;
    char v[40];
    switch (a) {
    case M_RECORD: record_pattern(); return;
    case M_TAKE: take_inst(B_SEL); return;
    case M_MARK:
        ed.marking = 1; ed.ar = ed.row; ed.at = ed.track; block_of_anchor();
        ui_toast_t(TX("SELECT, ALG: MARK  SEL: ITS MENU"));
        return;
    case M_COPY:
        if (blk_act(A_BLOCK_COPY, b, 0, 0) == ACT_NOTMET) { ui_toast_t(TX("BLOCK TOO BIG TO COPY")); return; }
        ui_fmt(v, sizeof v, T("COPIED %d X %d"), b[1] - b[0] + 1, b[3] - b[2] + 1);
        ui_toast(v);
        return;
    case M_CUT:
        if (blk_act(A_BLOCK_CUT, b, 0, 0) == ACT_NOTMET) { ui_toast_t(TX("BLOCK TOO BIG TO COPY")); return; }
        ed.block = 0;
        return;
    case M_PASTE: case M_PASTE_MIX:
        if (!ed_clip_rows()) { ui_toast_t(TX("NOTHING COPIED")); return; }
        b[0] = b[1] = ed.row; b[2] = b[3] = ed.track;
        blk_act(a == M_PASTE ? A_BLOCK_PASTE : A_BLOCK_PASTE_MIX, b, 0, 0);
        return;
    case M_CLEAR: blk_act(A_BLOCK_CLEAR, b, 0, 0); ed.block = 0; return;
    case M_MOVE: case M_SWAP:
        cursor_to(b[0], b[2]);
        ed.floating = 1; ed.fl_swap = a == M_SWAP;
        memcpy(ed.fl_src, b, sizeof ed.fl_src);
        ed.fl_row = ed.row; ed.fl_track = ed.track; ed.block = 0;
        ui_toast(a == M_MOVE ? T("MOVE: SEL PUTS IT DOWN") : T("SWAP: SEL PUTS IT DOWN"));
        return;
    case M_INSERT: case M_DELETE:                       /* (from the cursor's row, on the block's tracks or all to the right) */
        b[0] = b[1] = ed.row;
        if (!ed.block) b[3] = tracks() - 1;
        blk_act(a == M_INSERT ? A_ROW_INSERT : A_ROW_DELETE, b, 0, 0);
        return;
    case M_TRANSPOSE: ed.tmode = 1; ed.transpose = 0; memcpy(ed.tb, b, sizeof ed.tb); ui_toast_t(TX("K1: TRANSPOSE, SEL: DONE")); return;
    case M_INTERP: blk_act(A_BLOCK_INTERPOLATE, b, 0, 0); return;
    case M_REVERT: {
        ui_ask_revert(own() ? T("REVERT THE PATTERN TO SAVED?") : ui_txt_h(TX("REVERT PATTERN # TO SAVED?"), pat()), 0,
                      revert_go);       /* (it copies its lines) */
        return;
    }
    case M_NEW_PAT: ed_own_ask(own_new); return;
    case M_LOAD_PAT: ed_pattern_list(T("LOAD INTO THE EDITOR"), pat(), load_pick, B_SEL, -1); return;
    case M_STORE_PAT: ed_pattern_list_new_but(T("STORE THE PATTERN IN"), pat(), store_pick, B_SEL); return;
    default: return;
    }
}
static void transpose(int d)
{
    if (blk_act(A_BLOCK_TRANSPOSE, ed.tb, d, 0) != ACT_OK) return;
    ed.transpose += d;
    char v[8];
    ui_fmt(v, sizeof v, "%s%02X", ed.transpose > 0 ? "+" : ed.transpose < 0 ? "-" : "", ed.transpose < 0 ? -ed.transpose : ed.transpose);
    ui_show_knob_t(TX("TRANSPOSE"), v);
}
static void block_menu(void)
{
    if (ed.floating) {                                  /* (put down: MOVE / SWAP, from where it was to where it is) */
        ed.floating = 0;
        blk_act(ed.fl_swap ? A_BLOCK_SWAP : A_BLOCK_MOVE, ed.fl_src, ed.fl_row - ed.fl_src[0], ed.fl_track - ed.fl_src[2]);
        return;
    }
    if (ed.tmode) {
        char v[24];
        ed.tmode = 0;
        ui_fmt(v, sizeof v, T("TRANSPOSED %s%02X"), ed.transpose > 0 ? "+" : ed.transpose < 0 ? "-" : "", ed.transpose < 0 ? -ed.transpose : ed.transpose);
        ui_toast(v);
        return;
    }
    int b[4];
    block_rect(b);
    ui_mitem_t items[16], rows_g[2], tr_g[2];           /* (the menu copies its items) */
    char title[32];
    int n = 0;
    /* (a menu's items are a table: TX texts. The CELL menu fills all 16: one more would be left out, never
     * written past the table) */
#define ADD(nm, x, g, gn) do { if (n < (int)(sizeof items / sizeof items[0])) items[n++] = (ui_mitem_t){nm, x, g, gn}; } while (0)
    if (!ed.block) ADD(TX("MARK"), M_MARK, 0, 0);
    if (!ed.block) ADD(TX("TAKE ITS INSTRUMENT"), M_TAKE, 0, 0);
    ADD(TX("COPY"), M_COPY, 0, 0);
    {                                                   /* (a built-in pattern is edited as any) */
        ADD(TX("CUT"), M_CUT, 0, 0);
        ADD(TX("PASTE"), M_PASTE, 0, 0);
        ADD(TX("PASTE MIX"), M_PASTE_MIX, 0, 0);
        ADD(TX("CLEAR"), M_CLEAR, 0, 0);
        ADD(TX("MOVE"), M_MOVE, 0, 0);
        ADD(TX("SWAP"), M_SWAP, 0, 0);
        rows_g[0] = (ui_mitem_t){TX("INSERT ROW"), M_INSERT, 0, 0};
        rows_g[1] = (ui_mitem_t){TX("DELETE ROW"), M_DELETE, 0, 0};
        ADD(TX("ROWS"), 0, rows_g, 2);
        /* INTERPOLATE needs two rows: on one, TRANSPOSE shows in the group's place */
        if (b[1] > b[0]) {
            tr_g[0] = (ui_mitem_t){TX("TRANSPOSE"), M_TRANSPOSE, 0, 0};
            tr_g[1] = (ui_mitem_t){TX("INTERPOLATE"), M_INTERP, 0, 0};
            ADD(TX("TRANSFORM"), 0, tr_g, 2);
        } else {
            ADD(TX("TRANSPOSE"), M_TRANSPOSE, 0, 0);
        }
        if (!ed.block) {                                /* (the EDITOR's own pattern's, specs/ui/screens/editor.md) */
            ADD(TX("NEW PATTERN"), M_NEW_PAT, 0, 0);
            ADD(TX("LOAD A PATTERN"), M_LOAD_PAT, 0, 0);
            ADD(TX("STORE IN A PATTERN"), M_STORE_PAT, 0, 0);
        }
        if (!ed.block) ADD(TX("RECORD PATTERN"), M_RECORD, 0, 0);
        if (!ed.block && ui_edit_unsaved(REC_PATTERN, pat(), 0)) ADD(TX("REVERT"), M_REVERT, 0, 0);
    }
#undef ADD
    if (ed.block) ui_fmt(title, sizeof title, T("BLOCK %d X %d"), b[1] - b[0] + 1, b[3] - b[2] + 1);
    ui_menu("block", ed.block ? title : T("CELL"), items, n, block_pick, B_SEL);   /* (it copies its title) */
}

/* ------------------------------------------------------------------- GLO: the properties --- */
static int new_ntrk, new_rows, new_step;
static int cur_step(void);
static void resize_go(void)             /* a FIELD_SET of the one that changed */
{
    int f = new_ntrk != tracks() ? 0 : new_rows != rows() ? 1 : 2;
    act_field(REC_PATTERN, 0xFF, 0, f, f == 0 ? new_ntrk : f == 1 ? new_rows : new_step);
}
int ed_field(int num, int item, int f, int32_t v)
{
    static const int16_t MAX[3] = {16, PAT_ROWS_MAX, 16};
    if (ui_screen_now() != &SCR_EDITOR || (num != 0xFF && num != pat()) || item || f > 2 || v < (f < 2) || v > MAX[f]) return ACT_NOTMET;
    int n[3] = {tracks(), rows(), cur_step()};
    if (n[f] == v) return ACT_SKIP;
    n[f] = (int)v;
    if (ed_rewrite(pat(), 1, 0, 0, 0, n[0], n[1], n[2])) return ACT_FULL;   /* (no track rewritten: only the size) */
    clamp_cursor();
    clamp_slot();
    return ACT_OK;
}
static void resize_answer(int a) { if (a == 1) resize_go(); }
static void resize(int ntrk, int nrows, int step)
{
    new_ntrk = ntrk; new_rows = nrows; new_step = step;
    int k = ed_drops(pat(), ntrk, nrows);
    if (!k) { resize_go(); return; }
    const char *lines[2];                               /* (the question copies its lines) */
    char l0[32];
    ui_fmt(l0, sizeof l0, k == 1 ? T("THIS DROPS %d CELL") : T("THIS DROPS %d CELLS"), k);
    lines[0] = l0;
    lines[1] = T("MAKE THE PATTERN SMALLER?");
    ui_ask_t(lines, 2, TX("YES"), TX("NO"), resize_answer);
}
static int cur_step(void) { rec_pat_t p; return rec_pattern(pat(), &p) ? 1 : p.step; }
static const char *p_tracks(void) { return ui_dec(tracks()); }
static const char *p_rows(void) { return ui_dec(rows()); }
static const char *p_step(void) { return ui_dec(cur_step()); }
static const char *p_used(void)
{
    static char b[24];
    int n = ed_pattern_uses(pat()) - ed_pattern_fusion(pat());
    ui_fmt(b, sizeof b, n == 1 ? T("%d SONG%s") : T("%d SONGS%s"), n, ed_pattern_fusion(pat()) ? T(", FUSION") : "");
    return b;
}
static void c_tracks(int d, int c) { (void)c; resize(ui_clamp(tracks() + d, 1, 16), rows(), cur_step()); }
static void c_rows(int d, int c) { resize(tracks(), ui_clamp(rows() + d * (c ? 16 : 1), 1, PAT_ROWS_MAX), cur_step()); }
static void c_step(int d, int c) { (void)c; resize(tracks(), rows(), ui_clamp(cur_step() + d, 0, 16)); }
static void props(void)
{
    static const ui_prop_t items[4] = {{TX("TRACKS"), p_tracks, c_tracks, 0, 0, 0}, {TX("ROWS"), p_rows, c_rows, 0, 0, 0},
                                       {TX("EDIT STEP"), p_step, c_step, 0, 0, 0}, {TX("USED BY"), p_used, 0, 0, 0, 0}};
    if (own()) { ui_props(T("PATTERN PROPERTIES"), items, 3, B_GLO); return; }     /* (its own: no number, no USED BY) */
    ui_props(ui_txt_h(TX("PATTERN # PROPERTIES"), pat()), items, 4, B_GLO);   /* (it copies its title) */
}

/* ------------------------------------------------------------------------ the note editor --- */
static void nf_cell(rec_cell_t *c) { cell_at(ed.row, ed.track, c); if (!(c->has & RC_CMD)) c->n = 0; }
static const ui_entry_t *entry_of(const uint8_t *x) { int e = ui_cmd_entry(x[0], x[1]); return &UI_ENTRIES[e > 0 ? e : 0]; }
static int parts_of(const uint8_t *x) { return !x ? 1 : entry_of(x)->digits == 0 ? 1 : 2; }
/* ---- the note editor on a block (specs/ui/screens/editor.md#edit-on-a-block): EDIT in a marked block of two cells or
 * more. Each line reaches only the cells it means something in: NOTE, INSTR and + COMMAND the cells with a note, VOLUME
 * those with a note or a volume, a command's line (one for each command the block holds, by what it is: a parameter
 * with its track's engine) those holding it. K1 / K2 shift every value by the same steps, stopping where the first meets
 * a limit; K3 / K4 set them all to one. bl[] is the block while it is open */
enum { BL_MAX = 12 };                                   /* (the command lines a block lists, at most) */
typedef struct { uint16_t k; uint8_t n, lo, hi, eng, x[2]; } bline_t;
typedef struct {
    int cells, notes, n_lo, n_hi, n_first, ins, mixed, vcells, vols, v_lo, v_hi, nl;
    bline_t l[BL_MAX];
} bstat_t;
static int noted(const rec_cell_t *c) { return (c->has & RC_NOTE) && c->note != REC_NOTE_OFF; }
static int cval(const uint8_t *x) { return entry_of(x)->digits == 1 ? x[1] & 15 : x[1]; }
/* a command's line: its code, with its engine (a parameter) or its sub-command (E, X) */
static uint16_t lkey(const uint8_t *x, int eng)
{
    return (uint16_t)(x[0] << 8 | (ui_cmd_group(x[0]) == CG_PARAM ? 0x80 | eng : x[0] == 0x0E || x[0] == 0x21 ? x[1] >> 4 : 0));
}
static int cmd_at(const rec_cell_t *c, uint16_t k, int eng)
{
    for (int j = 0; j < c->n; j++) if (lkey(c->cmd[j], eng) == k) return j;
    return -1;
}
static void lohi(int *lo, int *hi, int v, int first) { if (first || v < *lo) *lo = v; if (first || v > *hi) *hi = v; }
/* the block read rows down, tracks across: what each line shows */
static void bscan(bstat_t *s)
{
    rec_pat_t p;
    rec_cur_t cur[16];
    rec_cell_t c;
    memset(s, 0, sizeof *s);
    if (rec_pattern(pat(), &p)) return;
    for (int t = bl[2]; t <= bl[3] && t < p.ntrk; t++) rec_cur_set(&cur[t - bl[2]], p.trk[t]);
    for (int r = bl[0]; r <= bl[1]; r++)
        for (int t = bl[2]; t <= bl[3] && t < p.ntrk; t++) {
            rec_cur_t *u = &cur[t - bl[2]];
            s->cells++;
            if (!rec_cur_at(u, r, &c)) continue;
            if (!(c.has & RC_CMD)) c.n = 0;
            int own = (c.has & RC_INS) ? c.cart << 8 | c.slot : -1;
            int eng = ui_cart_kind((uint8_t)((own >= 0 ? own : u->ins ? u->cart << 8 | u->slot : ui_cur.inst) >> 8));
            if (noted(&c)) {
                if (!s->notes) { s->n_first = c.note; s->ins = own; }
                else if (own != s->ins) s->mixed = 1;
                lohi(&s->n_lo, &s->n_hi, c.note, !s->notes++);
            }
            if (noted(&c) || (c.has & RC_VOL)) s->vcells++;
            if (c.has & RC_VOL) lohi(&s->v_lo, &s->v_hi, c.vol, !s->vols++);
            for (int j = 0; j < c.n; j++) {
                uint16_t k = lkey(c.cmd[j], eng);
                int i = 0, lo, hi;
                while (i < s->nl && s->l[i].k != k) i++;
                if (i == BL_MAX) continue;
                bline_t *L = &s->l[i];
                if (i == s->nl) { s->nl++; L->k = k; L->eng = (uint8_t)eng; L->x[0] = c.cmd[j][0]; L->x[1] = c.cmd[j][1]; L->n = 0; }
                lo = L->lo; hi = L->hi;
                lohi(&lo, &hi, cval(c.cmd[j]), !L->n++);
                L->lo = (uint8_t)lo; L->hi = (uint8_t)hi;
            }
        }
}
/* the line at the cursor's command, NULL on NOTE, INSTR, VOLUME and + COMMAND */
static const bline_t *blk_line(const bstat_t *s) { int k = ed.nf_line - L_CMD; return k >= 0 && k < s->nl ? &s->l[k] : 0; }
static void blk_clamp(void)
{
    bstat_t s;
    bscan(&s);
    ed.nf_line = ui_clamp(ed.nf_line, 0, L_CMD + s.nl);
    const bline_t *L = blk_line(&s);
    if (!L || ed.nf_part >= parts_of(L->x)) ed.nf_part = 0;
}
static void nf_clamp(void)
{
    if (ed.nf_block) { blk_clamp(); return; }
    rec_cell_t c;
    nf_cell(&c);
    ed.nf_line = ui_clamp(ed.nf_line, 0, L_CMD + c.n < LINES - 1 ? L_CMD + c.n : LINES - 1);
    const uint8_t *x = ed.nf_line >= L_CMD && ed.nf_line - L_CMD < c.n ? c.cmd[ed.nf_line - L_CMD] : 0;
    if (ed.nf_part >= parts_of(x) || ed.nf_line < L_CMD) ed.nf_part = 0;
}
static void nf_open(void)
{
    ed.nf_line = ed.slot == 0 ? L_VOL : L_CMD + ed.slot - 1;
    ed.nf_want = ed.nf_line;
    ed.nf_part = 0;
    ed.nf_cells = 0;
    ed.nf_changed = 0;
    ed.note_ed = 1;
    uint8_t a[2] = {AE_NOTE_EDITOR, 0};
    act(A_EDIT_BEGIN, a, 2);            /* the mode's copy: HOME puts back what it changed */
    nf_clamp();
}
static void nf_close(int keep)
{
    uint8_t a[2] = {AE_NOTE_EDITOR, (uint8_t)!(!keep && ed.nf_changed)};   /* (HOME: every cell changed since EDIT as
                                                         * it was) */
    act(A_EDIT_END, a, 2);
    if (ed.nf_block) ed.nf_block = 0;                   /* (the block stays marked; its lines are not the grid's slots) */
    else if (ed.nf_line == L_VOL) ed.slot = 0;
    else if (ed.nf_line >= L_CMD) ed.slot = ed.nf_line - L_CMD + 1;
    ed.note_ed = 0;
    clamp_slot();
}
/* the commands K1 turns through, K2's groups opened up: each tracker effect, each parameter of the engine,
 * each mixer value, each FX code; g the group K2 jumps by */
typedef struct { int16_t c; int8_t sub; uint8_t g; } kind_t;
/* the list's q-th entry (want >= 0) into *out; returns how many there are (computed as it goes) */
static int kinds(int eng, int want, kind_t *out)
{
    int n = 0;
    if (want == n++ && out) *out = (kind_t){-1, -1, 0};
    for (int i = 1; i < UI_NENTRIES; i++) {
        const ui_entry_t *e = &UI_ENTRIES[i];
        if (e->code >= CE_GROUP) {
            uint8_t codes[64];
            int nc = ui_cmd_codes(e->code - CE_GROUP, eng, codes, 64), g = 4 + e->code - CE_GROUP;
            for (int j = 0; j < nc; j++) if (want == n++ && out) *out = (kind_t){codes[j], -1, (uint8_t)g};
        } else if (want == n++ && out) {   /* (LEG and NEW NOTE's in ACC / SLD / A+S's group) */
            *out = (kind_t){e->code, e->sub, (uint8_t)(e->code < 0x24 ? 1 : e->code < 0x30 ? 2 : e->code < 0xC3 || e->code >= 0xD3 ? 3 : 4)};
        }
    }
    return n;
}
static void kind_get(int eng, int q, kind_t *k) { kinds(eng, q, k); }
static int group_at(int eng, int q) { kind_t k; kinds(eng, q, &k); return k.g; }
static int same_kind(const kind_t *k, const uint8_t *x) { return x ? k->c == x[0] && (k->sub < 0 || k->sub == x[1] >> 4) : k->c < 0; }
/* an entry may go in slot `self` of the cell: none, the one there, or a code no other slot holds */
static int kind_ok(int eng, int q, const rec_cell_t *c, int self, const uint8_t *x)
{
    kind_t k;
    if (!c) return 1;                                   /* (a block's line: each cell is asked as it is written) */
    kinds(eng, q, &k);
    if (k.c < 0 || same_kind(&k, x)) return 1;
    for (int j = 0; j < c->n; j++) if (j != self && c->cmd[j][0] == k.c) return 0;
    return 1;
}
/* the instruments as the note editor's INSTR turns them: -1 (as the track), then every used slot,
 * cartridge by cartridge. K1: d steps; K2: d cartridges, each at its first */
static int used_slot(int c, int s) { char nm[16]; return ui_inst_name((uint16_t)(c << 8 | s), nm); }
static int inst_step(int ref, int d)
{
    uint8_t carts[256];
    int nc = ui_carts(carts, 256);
    for (int m = 0; m < (d < 0 ? -d : d); m++) {
        int found = -2, ci = -1;
        for (int i = 0; i < nc; i++) if (ref >= 0 && carts[i] == ref >> 8) ci = i;
        if (d > 0) {
            for (int i = ref < 0 ? 0 : ci; i < nc && found < -1; i++) {
                int from = i == ci && ref >= 0 ? (ref & 255) + 1 : 0, ns = ui_cart_slots(carts[i]);
                for (int s = from; s < ns; s++) if (used_slot(carts[i], s)) { found = carts[i] << 8 | s; break; }
            }
        } else if (ref >= 0) {
            found = -1;
            for (int i = ci; i >= 0 && found == -1; i--) {
                int from = i == ci ? (ref & 255) - 1 : ui_cart_slots(carts[i]) - 1;
                for (int s = from; s >= 0; s--) if (used_slot(carts[i], s)) { found = carts[i] << 8 | s; break; }
            }
        }
        if (found == -2) break;
        ref = found;
    }
    return ref;
}
static int cart_step(int ref, int d)
{
    uint8_t carts[256];
    int nc = ui_carts(carts, 256), ci = -1;
    for (int i = 0; i < nc; i++) if (ref >= 0 && carts[i] == ref >> 8) ci = i;
    for (int want = ci + d; want >= -1 && want < nc; want += d > 0 ? 1 : -1) {
        if (want < 0) return -1;
        int ns = ui_cart_slots(carts[want]);
        for (int s = 0; s < ns; s++) if (used_slot(carts[want], s)) return carts[want] << 8 | s;
        if (!d) break;
    }
    return ref;
}
static void fresh_of(const kind_t *k, int eng, uint8_t *x)
{
    x[0] = (uint8_t)k->c;
    x[1] = 0;
    int g = ui_cmd_group(x[0]);
    if (k->sub >= 0) x[1] = (uint8_t)(k->sub << 4);
    else if (ui_cmd_punch(x[0]) >= 0) x[1] = 1;
    else if (g == CG_PARAM) { int mx = ui_cmd_max(x[0], eng); x[1] = (uint8_t)(mx < 64 ? mx : 64); }
    else if (g == CG_MIXER) x[1] = 0x7F;
}
/* what a command line is, turned: K1 d entries, K2 d groups (each at its first) that may go in slot k of cell c (no c:
 * any) */
static void kind_turn(int eng, const uint8_t *x, const rec_cell_t *c, int k, int d, int big, kind_t *q)
{
    int n = kinds(eng, 0, 0), i = 0;
    for (int j = 0; j < n; j++) { kind_get(eng, j, q); if (same_kind(q, x)) { i = j; break; } }
    if (big) {
        for (int m = 0; m < (d < 0 ? -d : d); m++) {
            int g = group_at(eng, i), j;
            if (d > 0) {                                /* the next group's first that may go here */
                for (j = i + 1; j < n && (group_at(eng, j) == g || !kind_ok(eng, j, c, k, x)); j++) {}
                if (j < n) i = j;
            } else {                                    /* this group's first, else the one before's */
                int f = i;
                while (f > 0 && group_at(eng, f - 1) == g) f--;
                if (f == i && f > 0) { f--; int g2 = group_at(eng, f); while (f > 0 && group_at(eng, f - 1) == g2) f--; }
                while (f < i && !kind_ok(eng, f, c, k, x)) f++;
                i = f;
            }
        }
    } else {
        for (int m = 0; m < (d < 0 ? -d : d); m++) {
            int j = i + (d > 0 ? 1 : -1);
            while (j >= 0 && j < n && !kind_ok(eng, j, c, k, x)) j += d > 0 ? 1 : -1;
            if (j < 0 || j >= n) break;
            i = j;
        }
    }
    kind_get(eng, i, q);
}
/* a block's change, as one edit (each_track: each track's cells are made twice, measured and then built: what f_block
 * counts is halved) */
enum { BO_NOTE, BO_NSET, BO_INS, BO_VOL, BO_VSET, BO_VAL, BO_CSET, BO_KIND, BO_NEW };
static struct { int v; int16_t op, out; uint16_t k; uint8_t eng; kind_t q; } bo;   /* (v: an instrument too) */
static int b_ins;                                       /* the instrument in force on the track walked (its rows in order) */
static void vlim(const uint8_t *x, int eng, int *lo, int *hi)
{
    const ui_entry_t *e = entry_of(x);
    *lo = e->digits == 2 ? e->min : 0;
    *hi = e->digits == 1 ? 15 : e->digits == 2 ? 255 : ui_cmd_max(x[0], eng);
}
static void f_block(int t, int r, rec_cell_t *c, void *a)
{
    int j, lo, hi;
    uint8_t nx[2];
    (void)t; (void)a;
    if (!r) b_ins = -1;
    if (c->has & RC_INS) b_ins = c->cart << 8 | c->slot;
    if (!in_rows(r)) return;
    int eng = ui_cart_kind((uint8_t)((b_ins >= 0 ? b_ins : ui_cur.inst) >> 8)), par = bo.q.c >= 0 && ui_cmd_group((uint8_t)bo.q.c) == CG_PARAM;
    if (!(c->has & RC_CMD)) c->n = 0;
    switch (bo.op) {
    case BO_NOTE: case BO_NSET:
        if (noted(c)) c->note = (uint8_t)(bo.op == BO_NOTE ? c->note + bo.v : bo.v);
        return;
    case BO_INS:
        if (!noted(c)) return;
        if (bo.v < 0) c->has &= (uint8_t)~RC_INS;
        else { c->has |= RC_INS; c->cart = (uint8_t)(bo.v >> 8); c->slot = (uint8_t)bo.v; }
        return;
    case BO_VOL:
        if (c->has & RC_VOL) c->vol = (uint8_t)(c->vol + bo.v);
        return;
    case BO_VSET:
        if (!noted(c) && !(c->has & RC_VOL)) return;
        if (bo.v > 0x7F) c->has &= (uint8_t)~RC_VOL;
        else { c->has |= RC_VOL; c->vol = (uint8_t)bo.v; }
        return;
    case BO_VAL: case BO_CSET:
        if ((j = cmd_at(c, bo.k, eng)) < 0) return;
        vlim(c->cmd[j], eng, &lo, &hi);
        lo = ui_clamp(bo.op == BO_VAL ? cval(c->cmd[j]) + bo.v : bo.v, lo, hi);
        c->cmd[j][1] = (uint8_t)(entry_of(c->cmd[j])->digits == 1 ? (c->cmd[j][1] & 0xF0) | lo : lo);
        return;
    case BO_KIND:                                       /* what a line is: none removes it */
        if ((j = cmd_at(c, bo.k, eng)) < 0) return;
        if (bo.q.c < 0) { remove_cmd(c, j); return; }
        if (par && eng != bo.eng) return;               /* (a parameter: its engine's cells only) */
        fresh_of(&bo.q, eng, nx);
        if ((lo = cmd_at(c, lkey(nx, eng), eng)) >= 0 && lo != j) { bo.out++; return; }
        set_cmd(c, j, nx);
        return;
    default:                                            /* BO_NEW: into the cells with a note */
        if (!noted(c) || (par && eng != bo.eng)) return;
        fresh_of(&bo.q, eng, nx);
        if (cmd_at(c, lkey(nx, eng), eng) >= 0 || c->n >= 4) bo.out++;   /* (holding it already, or full) */
        else set_cmd(c, c->n, nx);
    }
}
static void blk_do(int op)              /* BLOCK_SET: block, the op, v (3 B), the line's key, the kind (4 B), its engine */
{
    uint8_t a[15];
    blk_put(a, bl, op, bo.v);
    a[6] = (uint8_t)(bo.v >> 8); a[7] = (uint8_t)(bo.v >> 16);
    a[8] = (uint8_t)bo.k; a[9] = (uint8_t)(bo.k >> 8);
    a[10] = (uint8_t)bo.q.c; a[11] = (uint8_t)(bo.q.c >> 8); a[12] = (uint8_t)bo.q.sub; a[13] = bo.q.g;
    a[14] = bo.eng;
    act(A_BLOCK_SET, a, 15);
}
/* a value line turned: K1 / K2 shift (op) every value by d, stopping where the first meets lo or hi; K3 / K4 (set), or
 * one value held, set them all (sop): the first turn to the highest (up) or the lowest (down), then on by d. none: where
 * a line with no value starts (VOLUME past 7F: as the instrument, none removing them) */
static void blk_value(int op, int sop, int n, int vlo, int vhi, int d, int set, int lo, int hi, int none)
{
    if (!set && n && vlo != vhi) {
        bo.v = ui_clamp(d, lo - vlo, hi - vhi);
        if (!bo.v) { ui_toast_t(d > 0 ? TX("AT THE TOP") : TX("AT THE BOTTOM")); return; }
        blk_do(op);
        return;
    }
    if (!n && none + d > hi) return;                    /* (nothing there, nothing to remove) */
    bo.v = ui_clamp(!n ? none + d : vlo != vhi ? (d > 0 ? vhi : vlo) : vlo + d, lo, none > hi ? none : hi);
    blk_do(sop);
}
static void blk_knob(int s, int big, int set)
{
    bstat_t st;
    bscan(&st);
    const bline_t *L = blk_line(&st);
    int l = ed.nf_line, eng = engine_at(ed.row, ed.track), lo, hi;
    if (l == L_NOTE) { if (st.notes) blk_value(BO_NOTE, BO_NSET, st.notes, st.n_lo, st.n_hi, s * (big ? 12 : 1), set, 12, 127, 127); }
    else if (l == L_INST) {                             /* K3 / K4 as K1 / K2: an instrument has no order to keep */
        if (!st.notes) return;
        bo.v = big ? cart_step(st.ins, s) : inst_step(st.ins, s);
        blk_do(BO_INS);
    } else if (l == L_VOL) blk_value(BO_VOL, BO_VSET, st.vols, st.v_lo, st.v_hi, s * (big ? 16 : 1), set, 0, 0x7F, 0x80);
    else if (L && ed.nf_part) {                         /* a command's value; which effect (AN EFFECT ON / OFF) a choice */
        vlim(L->x, L->eng, &lo, &hi);
        bo.k = L->k;
        blk_value(BO_VAL, BO_CSET, L->n, L->lo, L->hi, s * (big ? 16 : 1), set || L->x[0] == 0xAE || L->x[0] == 0xAF, lo, hi, hi);
    } else {                                            /* what a line is, or + COMMAND: a new one in the cells with a note */
        kind_t q;
        bo.eng = (uint8_t)(L && ui_cmd_group(L->x[0]) == CG_PARAM ? L->eng : eng);
        kind_turn(bo.eng, L ? L->x : 0, 0, 0, s, big, &q);
        if (L ? same_kind(&q, L->x) : q.c < 0) return;
        bo.q = q;
        if (L) bo.k = L->k;
        blk_do(L ? BO_KIND : BO_NEW);
        if (q.c >= 0) {                                 /* the cursor onto the line it made */
            uint8_t nx[2];
            fresh_of(&q, bo.eng, nx);
            bscan(&st);
            for (int i = 0; i < st.nl; i++) if (st.l[i].k == lkey(nx, bo.eng)) ed.nf_line = ed.nf_want = L_CMD + i;
        }
    }
    nf_clamp();
}
/* a key: the block's notes moved so its first (rows down, tracks across) becomes the key's */
static void blk_key(int m)
{
    bstat_t st;
    bscan(&st);
    if (!st.notes || (bo.v = ui_clamp(m - st.n_first, 12 - st.n_lo, 127 - st.n_hi)) == 0) return;
    blk_do(BO_NOTE);
}
static void nf_knob(int s, int big)
{
    if (ed.nf_block) { blk_knob(s, big, 0); return; }
    int r = ed.row, t = ed.track, eng = engine_at(r, t), d = s, l = ed.nf_line;
    rec_cell_t c;
    nf_cell(&c);
    char v[48], nm[16], rt[8];
    const char *kn = big ? T("K2") : T("K1");
    if (l == L_NOTE) {                                  /* none, a note off, then C-0 ... G-9 */
        int idx = !(c.has & RC_NOTE) ? 0 : c.note == REC_NOTE_OFF ? 1 : c.note - 10;
        int ni = big && idx >= 2 ? ui_clamp(idx + 12 * d, 2, 117) : ui_clamp(idx + d, 0, 117);
        if (!ni) c.has &= (uint8_t)~RC_NOTE;
        else { c.has |= RC_NOTE; c.note = (uint8_t)(ni == 1 ? REC_NOTE_OFF : ni + 10); }
        if (ni >= 2 && !(c.has & RC_INS) && ed_inst_at(pat(), r, t) < 0) {
            c.has |= RC_INS; c.cart = (uint8_t)(ui_cur.inst >> 8); c.slot = (uint8_t)ui_cur.inst;
        }
        char nn[8];
        ui_note_name(nn, !(c.has & RC_NOTE) ? -1 : c.note);
        ui_fmt(v, sizeof v, T("NOTE %s"), nn);
        ui_show_knob(kn, v);
    } else if (l == L_INST) {                           /* as the track, then each instrument, cartridge by cartridge */
        int ref = (c.has & RC_INS) ? c.cart << 8 | c.slot : -1;
        ref = big ? cart_step(ref, d) : inst_step(ref, d);
        if (ref < 0) c.has &= (uint8_t)~RC_INS;
        else { c.has |= RC_INS; c.cart = (uint8_t)(ref >> 8); c.slot = (uint8_t)ref; }
        if (!(c.has & RC_INS)) ui_show_knob(kn, T("AS THE TRACK"));
        else {
            ui_ref_text(rt, (uint16_t)(c.cart << 8 | c.slot));
            ui_inst_name((uint16_t)(c.cart << 8 | c.slot), nm);
            ui_fmt(v, sizeof v, "%s %s", rt, nm);
            ui_show_knob(kn, v);
        }
    } else if (l == L_VOL) {                            /* past 7F: the instrument's own */
        int cv = (c.has & RC_VOL) ? c.vol : 0x80, nv = cv + d * (big ? 16 : 1);
        if (nv > 0x7F) c.has &= (uint8_t)~RC_VOL;
        else { c.has |= RC_VOL; c.vol = (uint8_t)ui_clamp(nv, 0, 0x7F); }
        ui_show_knob_t(TX("VOLUME"), (c.has & RC_VOL) ? ui_hex2(c.vol) : T("AS THE INSTRUMENT"));
    } else {
        int k = l - L_CMD;
        uint8_t *x = k < c.n ? c.cmd[k] : 0;
        if (ed.nf_part == 0) {                          /* what it is: K1 one, K2 the next group's first */
            kind_t q;
            kind_turn(eng, x, &c, k, d, big, &q);
            if (q.c < 0) { if (x) remove_cmd(&c, k); }
            else if (!same_kind(&q, x)) {
                uint8_t nx[2];
                fresh_of(&q, eng, nx);
                if (x) set_cmd(&c, k, nx);
                else { set_cmd(&c, c.n, nx); ed.nf_line = ed.nf_want = L_CMD + c.n - 1; }
            }
            int kk = ed.nf_line - L_CMD;
            if (kk >= 0 && kk < c.n) {
                char a[4];
                cmd_text3(c.cmd[kk], a);
                ui_fmt(v, sizeof v, "%s %s", a, T(entry_of(c.cmd[kk])->name));
                ui_show_knob(kn, v);
            } else ui_show_knob(kn, T("NO COMMAND"));
        } else if (x) {                                 /* its value */
            const ui_entry_t *e = entry_of(x);
            int step = big ? 16 : 1;
            if (e->digits == 1) x[1] = (uint8_t)((x[1] & 0xF0) | ui_clamp((x[1] & 15) + d * step, 0, 15));
            else if (e->digits == 2) x[1] = (uint8_t)ui_clamp(x[1] + d * step, e->min, 255);
            else x[1] = (uint8_t)ui_clamp(x[1] + d * step, 0, ui_cmd_max(x[0], eng));
            show_cmd(0, x, eng);
        }
    }
    put(r, t, &c);
    nf_clamp();
}
static void nf_move(int e, int s)
{
    if (ed.nf_cells) {                                  /* SEL tapped: the rows and tracks */
        if (e == K_SELECT) cursor_to(ui_clamp(ed.row + s, 0, rows() - 1), ed.track);
        else cursor_to(ed.row, ui_clamp(ed.track + sign(s), 0, tracks() - 1));
        ed.nf_line = ed.nf_want;
        nf_clamp();
    } else if (e == K_SELECT) { ed.nf_line += s; nf_clamp(); ed.nf_want = ed.nf_line; }
    else if (ed.nf_block) {
        bstat_t st;
        bscan(&st);
        const bline_t *L = blk_line(&st);
        ed.nf_part = ui_clamp(ed.nf_part + sign(s), 0, L ? parts_of(L->x) - 1 : 0);
    }
    else {
        rec_cell_t c;
        nf_cell(&c);
        const uint8_t *x = ed.nf_line >= L_CMD && ed.nf_line - L_CMD < c.n ? c.cmd[ed.nf_line - L_CMD] : 0;
        ed.nf_part = ui_clamp(ed.nf_part + sign(s), 0, parts_of(x) - 1);
        nf_clamp();
    }
}
/* a command line's two parts as text: what it is, and its value ("" none) */
static void cmd_parts(const uint8_t *x, int eng, char *a, char *b)
{
    char w[48];
    b[0] = 0;
    if (!x) { strcpy(a, T("NO COMMAND")); return; }
    int g = ui_cmd_group(x[0]);
    const ui_entry_t *e = entry_of(x);
    ui_cmd_words(x[0], x[1], eng, w, sizeof w);
    if (g == CG_PARAM || g == CG_FX) {
        char n[32];
        ui_cmd_code_name(x[0], eng, n, sizeof n);
        if (g == CG_FX && (x[0] == 0xAE || x[0] == 0xAF)) {
            ui_fmt(a, 32, "%s", n);
            if (x[1] < FE_N) ui_fmt(b, 24, "%s", T(FX_EFF[x[1]].name)); else ui_fmt(b, 24, "%02X", x[1]);
            return;
        }
        ui_fmt(a, 32, "%s", n);
        size_t ln = strlen(n);
        if (!strncmp(w, n, ln) && w[ln] == ' ') ui_fmt(b, 24, "%s", w + ln + 1); else ui_fmt(b, 24, "%02X", x[1]);
        return;
    }
    if (g == CG_MIXER) { ui_cmd_code_name(x[0], eng, a, 32); ui_fmt(b, 24, "%02X", x[1]); return; }
    if (ui_cmd_punch(x[0]) >= 0) { ui_fmt(a, 32, "%s", T(e->name)); ui_fmt(b, 24, x[1] == 1 ? T("%d ROW") : T("%d ROWS"), x[1]); return; }
    ui_fmt(a, 32, "%s", T(e->name));
    if (e->digits == 1) ui_fmt(b, 24, "%X", x[1] & 15);
    else if (e->digits == 2) ui_fmt(b, 24, "%02X", x[1]);
}
/* "C-2" or "C-2 TO G-3"; hex: 1 or 2 digits, 0 a note */
static void span(char *o, int lo, int hi, int hex)
{
    char a[8], b[8];
    if (hex) { ui_fmt(a, sizeof a, hex == 1 ? "%X" : "%02X", lo); ui_fmt(b, sizeof b, hex == 1 ? "%X" : "%02X", hi); }
    else { ui_note_name(a, lo); ui_note_name(b, hi); }
    if (lo == hi) strcpy(o, a); else ui_fmt(o, 24, T("%s TO %s"), a, b);
}
/* the footer's words: how many of the block's cells the line at the cursor reaches */
static const char *blk_footer(char *b)
{
    bstat_t st;
    bscan(&st);
    const bline_t *L = blk_line(&st);
    int n = ed.nf_line == L_VOL ? st.vcells : L ? L->n : st.notes;
    ui_fmt(b, 48, T("%d OF %d CELLS"), n, st.cells);
    return b;
}
static void draw_note_editor(void)
{
    rec_cell_t c;
    bstat_t st;
    int blk = ed.nf_block, eng = engine_at(ed.row, ed.track), y0 = BODY_Y, l = ed.nf_line, nl = LINES, top = 0, ref;
    char nm[16], rt[8], line[48], a[32], b[24], nn[8];
    nf_cell(&c);
    if (blk) {                                          /* a block: its lines, scrolled to keep the cursor's in sight */
        bscan(&st);
        ref = st.mixed ? -1 : st.ins;
        nl = L_CMD + st.nl + 1;
        top = l > LINES - 1 ? l - (LINES - 1) : 0;
    } else ref = (c.has & RC_INS) ? c.cart << 8 | c.slot : ed_inst_at(pat(), ed.row, ed.track);
    int col = ref >= 0 && ui_inst_name((uint16_t)ref, nm) ? ENG_COL[ui_cart_kind((uint8_t)(ref >> 8))] : C_LGREY;
    g_rect(0, y0, 240, BODY_H, C_BLACK);
    int fus = ed_pattern_fusion(pat()) && ed.row >= 12 && ed.row < 128;
    ui_note_name(nn, ed.row);
    if (blk) ui_fmt(line, sizeof line, T("BLOCK %d X %d  ROWS %02X-%02X  TRACKS %02X-%02X"), bl[1] - bl[0] + 1, bl[3] - bl[2] + 1, bl[0], bl[1], bl[2], bl[3]);
    else if (own()) ui_fmt(line, sizeof line, T("ROW %02X  TRACK %02X"), ed.row, ed.track);   /* (its own: no number) */
    else ui_fmt(line, sizeof line, T("ROW %02X%s%s  TRACK %02X  PATTERN %02X"), ed.row, fus ? " " : "", fus ? nn : "", ed.track, pat());
    g_text(4, y0 + 1, &FONT_T, line, ed.nf_cells ? C_WHITE : C_CYAN);
    for (int i = top; i < nl && i < top + LINES; i++) {
        int y = y0 + 16 + (i - top) * 24, on = l == i, k = C_DGREY, q = i - L_CMD;
        const char *lab = line;
        a[0] = b[0] = 0;
        if (i == L_NOTE) {
            lab = T("NOTE");
            if (!blk) { ui_note_name(a, !(c.has & RC_NOTE) ? -1 : c.note); k = !(c.has & RC_NOTE) ? C_DGREY : c.note == REC_NOTE_OFF ? C_LGREY : col; }
            else if (st.notes) { span(a, st.n_lo, st.n_hi, 0); k = col; }
            else strcpy(a, "---");
        } else if (i == L_INST) {
            int ir = blk ? (st.notes ? st.ins : -1) : (c.has & RC_INS) ? c.cart << 8 | c.slot : -1;
            lab = T("INSTR");
            if (blk && st.mixed) { strcpy(a, T("MIXED")); k = C_LGREY; }
            else if (ir >= 0) {
                ui_ref_text(rt, (uint16_t)ir);
                if (!ui_inst_name((uint16_t)ir, nm)) nm[0] = 0;
                ui_fmt(a, sizeof a, "%s %s", rt, nm);
                k = col;
            } else strcpy(a, T("AS THE TRACK"));
        } else if (i == L_VOL) {
            lab = T("VOLUME");
            if (blk ? !st.vols : !(c.has & RC_VOL)) strcpy(a, T("AS THE INSTRUMENT"));
            else {
                if (blk) span(a, st.v_lo, st.v_hi, 2);
                else { strcpy(a, ui_hex2(c.vol)); ui_fmt(b, sizeof b, "%d %%", (c.vol * 100 + 63) / 127); }
                k = C_BROWN;
            }
        } else {
            const bline_t *L = blk && q < st.nl ? &st.l[q] : 0;
            const uint8_t *x = blk ? (L ? L->x : 0) : q < c.n ? c.cmd[q] : 0;
            ui_fmt(line, sizeof line, T("CMD %d"), q + 1);
            if (x) {
                cmd_parts(x, L ? L->eng : eng, a, b);
                if (L && L->lo != L->hi) span(b, L->lo, L->hi, entry_of(x)->digits == 1 ? 1 : 2);
                k = C_LBLUE;
            } else if (q == (blk ? st.nl : c.n)) strcpy(a, T("+ COMMAND"));
        }
        if (on) { g_hline(0, y, 240, C_DGREY); g_hline(0, y + 23, 240, C_DGREY); }
        g_text(4, y + 6, &FONT_T, lab, on ? C_WHITE : C_CYAN);
        g_textn(52, y + 4, &FONT_S, a, 23, on && ed.nf_part == 0 ? C_WHITE : k);
        if (b[0]) g_text_r(236, y + 4, &FONT_S, b, on && ed.nf_part == 1 ? C_WHITE : k);
        if (on && !a[0]) g_text(52, y + 4, &FONT_S, "...", C_WHITE);
    }
    /* the knobs: on a block's value K1 / K2 shift, K3 / K4 set; on INSTR and on what a command is K1 / K2 */
    int val = blk && (l == L_NOTE || l == L_VOL || (blk_line(&st) && ed.nf_part));
    const char *big = l == L_NOTE ? T("OCTAVE") : l == L_INST ? T("CARTRIDGE") : l == L_VOL || ed.nf_part ? T("BY 16") : T("NEXT GROUP");
    char bb[24], bc[24];
    ui_fmt(bb, sizeof bb, " %s  ", big);
    ui_fmt(bc, sizeof bc, " %s", big);
    g_run_t r[8] = {{T("K1"), C_YELLOW}, {val ? T(" SHIFT  ") : T(" STEP  "), C_LGREY}, {T("K2"), C_YELLOW}, {bb, C_LGREY},
                    {val ? T("K3") : T("SEL"), C_YELLOW}, {val ? T(" SET  ") : T(" CELLS"), C_LGREY}, {T("K4"), C_YELLOW}, {bc, C_LGREY}};
    if (ed.nf_cells) {
        r[0] = (g_run_t){T("SELECT"), C_YELLOW}; r[1] = (g_run_t){T(" ROWS  "), C_LGREY};
        r[2] = (g_run_t){T("ALG"), C_YELLOW}; r[3] = (g_run_t){T(" TRACKS  "), C_LGREY};
        r[4] = (g_run_t){T("SEL"), C_YELLOW}; r[5] = (g_run_t){T(" FIELDS"), C_LGREY};
    }
    g_runs(0, y0 + 16 + LINES * 24 + 2, &FONT_T, r, val ? 8 : blk ? 4 : 6);
}

/* ------------------------------------------------------------------------- the row preview --- */
/* ARP: the cursor's row repeats at the song's tempo in SETTINGS' ARP RHYTHM (`#` played, `_` a rest) */
static void arp_off(void)
{
    for (int t = 0; t < 16; t++) if (edb.arp_on[t]) { player_key_off(edb.arp_on[t]); edb.arp_on[t] = 0; }
}
static uint32_t row_ms(void)
{
    ui_song_t s;
    if (!ui_song(ui_cur.song, &s) || !s.tempo) return 125;
    return (uint32_t)s.ticks * 2500u / s.tempo;
}
static void arp_tick(void)
{
    if (!ed.arp) return;
    uint32_t now = ui_now();
    if ((int32_t)(now - ed.arp_t) < 0) return;
    ed.arp_t = now + row_ms();
    const char *rh = T(UI_SETTINGS[S_ARP_RHYTHM].list[ui_set[S_ARP_RHYTHM]]);
    int n = (int)strlen(rh), k = ed.arp_step++ % (n ? n : 1);
    if (rh[k] != '#') return;
    arp_off();
    for (int t = 0; t < tracks() && t < 16; t++) {
        rec_cell_t c;
        cell_at(ed.row, t, &c);
        if (!(c.has & RC_NOTE) || c.note == REC_NOTE_OFF || ui_muted(t)) continue;
        int ref = (c.has & RC_INS) ? c.cart << 8 | c.slot : ed_inst_at(pat(), ed.row, t);
        if (ref < 0) continue;
        pl_inst_t in = {(uint8_t)(ref >> 8), (uint8_t)ref};
        player_key_on(c.note, in, (c.has & RC_VOL) ? c.vol : 0x7F);
        edb.arp_on[t] = c.note;
    }
}

/* ------------------------------------------------------------------------------- the screen --- */
static const char *sub(void) { return own() ? 0 : ui_hex2(pat()); }    /* (`EDITOR` alone on its own pattern) */
static const char *seq(void)
{
    static char b[12];
    if (ed.view == 1) return T("1 TRACK");
    ui_fmt(b, sizeof b, T("%d TRACKS"), ed.view);
    return b;
}
static const char *page(void)
{
    static char b[12];
    int nr = V()->rows, n = (rows() + nr - 1) / nr, pr = play_row();
    int top = recording() && pr >= 0 ? pr : ed.row;
    if (n <= 1) return 0;
    ui_page_of(b, top / nr, n);
    return b;
}
static void enter(const ui_screen_t *from)
{
    (void)from;
    for (int n = 0; n < 27; n++) edb.held_track[n] = -1;
    ed.chord_row = -1;
    ed.fusion = -1;
    if (ed.want) {
        ed.want = 0;
        ed.row = ed.want_row;
        ed.track = ed.want_track;
        ed.fusion = ed.want_fusion;
        ed.left = 0;
    }
    pat();
    clamp_cursor();
    clamp_slot();
}
static void leave(const ui_screen_t *to)
{
    (void)to;
    stop_recording();
    if (ed.arp) { ed.arp = 0; arp_off(); }
    if (ed.note_ed) nf_close(1);
    ed.marking = 0; ed.armed = 0;
}
static int lit(int b)
{
    if (b == B_REC) return ed.rec ? (recording() || ed.armed ? (ui_blink(200) ? LV_FULL : 0) : LV_FULL) : LV_DIM;
    if (b == B_EDIT && ed.note_ed) return LV_FULL;
    if (b == B_ARP && ed.arp) return LV_FULL;
    if (b == B_SEL && ed.note_ed) return ed.nf_block ? LV_NONE : ed.nf_cells ? LV_FULL : LV_DIM;
    if (b == B_SEL && (ed.block || ed.floating || ed.tmode)) return LV_FULL;
    return LV_NONE;
}
static void mark(int e, int s)
{
    if (ed.note_ed) return;                             /* no blocks in the note editor */
    if (!ed.block) { ed.ar = ed.row; ed.at = ed.track; }
    if (e == K_SELECT) cursor_to(ui_clamp(ed.row + s, 0, rows() - 1), ed.track);
    else cursor_to(ed.row, ui_clamp(ed.track + sign(s), 0, tracks() - 1));
    block_of_anchor();
}
static void knob(int e, int s, int coarse)
{
    if (ed.note_ed) {                                   /* K3, K4: a block's set, nothing on a cell */
        if (e == K_SELECT || e == K_ALG) nf_move(e, s);
        else if (e == K_K1 || e == K_K2) nf_knob(s, e == K_K2);
        else if (ed.nf_block) blk_knob(s, e == K_K4, 1);
        return;
    }
    if (ed.tmode && e == K_K1) { transpose(s * (coarse ? 12 : 1)); return; }
    if (ed.marking && (e == K_SELECT || e == K_ALG)) { mark(e, s); return; }     /* after SEL, MARK */
    if (e == K_SELECT || e == K_ALG) {
        uint8_t cu[2] = {0, 0};
        ed.block = 0;
        if (e == K_SELECT) cu[0] = (uint8_t)(ui_clamp(ed.row + s * (coarse ? 16 : 1), 0, rows() - 1) - ed.row);
        else cu[1] = (uint8_t)(ui_clamp(ed.track + sign(s), 0, tracks() - 1) - ed.track);
        act(A_CURSOR, cu, 2);
        if (ed.floating) { ed.fl_row = ed.row; ed.fl_track = ed.track; }
        clamp_slot();
        return;
    }
    cell_knob(e, s, coarse);
}
/* the EDITOR's actions (act.h), on the pattern it is on, at its cursor: (E) the EDITOR open */
static int rec_do(int on);
int ed_act(int id, const uint8_t *p, int n)
{
    rec_cell_t c;
    int b[4], r;
    (void)n;
    if (id >= A_PATTERN_OPEN && id <= A_PATTERN_STORE) return pat_act(id, p);
    if (ui_screen_now() != &SCR_EDITOR) return ACT_NOTMET;
    if (id >= A_BLOCK_COPY && id <= A_BLOCK_SET) {
        if (!blk_of(p, b)) return ACT_NOTMET;
        memcpy(bl, b, sizeof bl);
        switch (id) {
        case A_BLOCK_COPY: return ed_clip_copy(pat(), b[0], b[1], b[2], b[3]) ? ACT_NOTMET : ACT_OK;
        case A_BLOCK_CUT:
            if (ed_clip_copy(pat(), b[0], b[1], b[2], b[3])) return ACT_NOTMET;
            /* fall through */
        case A_BLOCK_CLEAR: r = each_track(b[2], b[3], f_clear, 0); break;
        case A_BLOCK_PASTE: case A_BLOCK_PASTE_MIX:
            if (!ed_clip_rows()) return ACT_NOTMET;
            paste_r0 = b[0]; paste_t0 = b[2]; paste_mix = id == A_BLOCK_PASTE_MIX;
            r = each_track(b[2], b[2] + ed_clip_tracks() - 1, f_paste, 0);
            break;
        case A_BLOCK_MOVE: case A_BLOCK_SWAP:
            memcpy(ed.fl_src, b, sizeof ed.fl_src);
            ed.fl_row = b[0] + (int8_t)p[4]; ed.fl_track = b[2] + (int8_t)p[5]; ed.fl_swap = id == A_BLOCK_SWAP;
            ed.floating = 1;
            drop_float();
            r = 1;
            break;
        case A_BLOCK_TRANSPOSE: { int d = (int8_t)p[4]; r = each_track(b[2], b[3], f_transpose, &d); break; }
        case A_BLOCK_INTERPOLATE: if (b[1] <= b[0]) return ACT_NOTMET; r = each_track(b[2], b[3], f_interp, 0); break;
        case A_ROW_INSERT: case A_ROW_DELETE: { int ins = id == A_ROW_INSERT; r = each_track(b[2], b[3], f_rows, &ins); break; }
        default:                                        /* BLOCK_SET: the note editor's line on a block */
            bo.op = p[4];
            bo.v = (int32_t)((uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24) >> 8;
            bo.k = (uint16_t)(p[8] | p[9] << 8);
            bo.q.c = (int16_t)(p[10] | p[11] << 8); bo.q.sub = (int8_t)p[12]; bo.q.g = p[13];
            bo.eng = p[14];
            bo.out = 0;
            r = each_track(b[2], b[3], f_block, 0);
            if (r && bo.out) ui_toast(ui_txt_d(TX("CELLS LEFT OUT: #"), bo.out / 2));
        }
        if (!r) return ACT_FULL;
        if (ed.note_ed) ed.nf_changed = 1;
        clamp_slot();
        ui_dirty();
        return ACT_OK;
    }
    switch (id) {
    case A_CELL_SET: {                                  /* ± rows, ± tracks, the cell (cell_pack's) */
        uint8_t o[14];
        int rr = ed.row + (int8_t)p[0], t = ed.track + (int8_t)p[1];
        if (rr < 0 || rr >= rows() || t < 0 || t >= tracks()) return ACT_NOTMET;
        cell_at(rr, t, &c);
        cell_pack(&c, o);
        if (!memcmp(o, p + 2, 14)) return ACT_SKIP;
        memset(&c, 0, sizeof c);
        c.has = p[2]; c.note = p[3]; c.cart = p[4]; c.slot = p[5]; c.vol = p[6]; c.n = p[7] < 4 ? p[7] : 4;
        memcpy(c.cmd, p + 8, 8);
        return put_raw(rr, t, &c) ? ACT_OK : ACT_FULL;
    }
    case A_TAKE_CELL_INSTRUMENT: return take_inst_do();
    case A_EDITOR_REC: return rec_do(p[0]);
    case A_PLAY: {                                      /* its pattern looped from ± rows of the cursor; p[3] bit 2: a
                                                         * song playing it hands over on its row */
        player_state_t st;
        int rr = ed.row + (int8_t)p[1];
        ui_player_state(&st);
        if (st.playing && st.what == PL_LOOP && st.pat == pat()) return ACT_SKIP;
        if ((p[3] & 4) && st.playing && st.what == PL_SONG && st.pat == pat()) rr = st.row;
        if (rr < 0 || rr >= rows()) return ACT_NOTMET;
        player_play_pattern(pat(), (uint8_t)rr);
        return ACT_OK;
    }
    }
    if (id == A_CURSOR) {                               /* ± rows, ± tracks */
        int r = ed.row + (int8_t)p[0], t = ed.track + (int8_t)p[1];
        if (r < 0 || r >= rows() || t < 0 || t >= tracks()) return ACT_NOTMET;
        if (!p[0] && !p[1]) return ACT_SKIP;
        ed.row = r; ed.track = t;
        scroll_x();
        clamp_slot();
        ui_dirty();
        return ACT_OK;
    }
    if (id == A_WRITE_NOTE) {                           /* note, volume (0xFF: none) */
        cell_at(ed.row, ed.track, &c);
        note_into(&c, p[0], p[1]);
        if (p[1] > 127) c.has &= (uint8_t)~RC_VOL;
        return put_raw(ed.row, ed.track, &c) ? ACT_OK : ACT_FULL;
    }
    return ACT_NOTMET;
}
/* the state's cursor (specs/connections.md): the pattern (FE its own), the cursor's row and track, bit 0 its own
 * pattern holds anything */
static void state_cursor(uint8_t *c)
{
    c[0] = pat();
    c[1] = (uint8_t)ed.row;
    c[2] = (uint8_t)ed.track;
    c[3] = (uint8_t)(ed_own_holds() ? 1 : 0);
}
static int env_to;
static void env_go(void) { uint8_t a[3] = {(uint8_t)env_to, 0, (uint8_t)ed.track}; act(A_PATTERN_OPEN, a, 3); }
static void env_pick(int n) { env_to = n; ed_own_ask(env_go); }
static int tap(int b)
{
    if (b == B_SEQ) {                                   /* 8, 4, 2, 1 tracks, round */
        ed.view = ed.view == 8 ? 4 : ed.view == 4 ? 2 : ed.view == 2 ? 1 : 8;
        clamp_cursor();
        ui_toast(seq());
        return 1;
    }
    if (b == B_EDIT) {
        if (ed.note_ed) { nf_close(1); return 1; }      /* keeping the changes */
        nf_open();
        if (ed.block && (ed.b[0] != ed.b[1] || ed.b[2] != ed.b[3])) {   /* a block of two cells or more: all of them */
            memcpy(bl, ed.b, sizeof bl);
            ed.nf_block = 1;
            ed.marking = 0;
            ed.nf_line = ed.nf_want = L_NOTE;
            nf_clamp();
        }
        return 1;
    }
    if (b == B_GLO) { props(); return 1; }
    if (b == B_ENV) { ed_pattern_list(T("PATTERNS"), pat(), env_pick, B_ENV, -1); return 1; }
    if (b == B_SEL && ed.nf_block) return 1;           /* (the block is what is edited) */
    if (b == B_SEL && ed.note_ed) {                     /* SELECT, ALG: the fields, or the rows and tracks */
        ed.nf_cells = !ed.nf_cells;
        ui_toast(ed.nf_cells ? T("SELECT, ALG: CELLS") : T("SELECT, ALG: FIELDS"));
        return 1;
    }
    if (b == B_SEL) { block_menu(); return 1; }
    if (b == B_LFO && ed.nf_block) {                   /* the block cleared, the note editor open on it */
        blk_act(A_BLOCK_CLEAR, bl, 0, 0);
        nf_clamp();
        return 1;
    }
    if (b == B_LFO) {
        rec_cell_t c;
        cell_at(ed.row, ed.track, &c);
        if (!empty(&c)) put(ed.row, ed.track, 0);
        else { memset(&c, 0, sizeof c); c.has = RC_NOTE; c.note = REC_NOTE_OFF; put(ed.row, ed.track, &c); }
        if (!ed.note_ed) advance(); else nf_clamp();
        clamp_slot();
        return 1;
    }
    if (b == B_ARP) {
        ed.arp = !ed.arp;
        if (ed.arp) {                                   /* (whatever plays stops first) */
            player_state_t st;
            ui_player_state(&st);
            if (ed.take) stop_recording();
            else if (st.playing) player_pause();
            ed.arp_t = ui_now(); ed.arp_step = 0;
        }
        else arp_off();
        const char *rh = T(UI_SETTINGS[S_ARP_RHYTHM].list[ui_set[S_ARP_RHYTHM]]);
        ui_toast(ed.arp ? ui_txt_t(TX("ROW PREVIEW #"), rh) : T("ROW PREVIEW OFF"));
        return 1;
    }
    return 0;
}
static int hold(int b)
{
    if (b == B_PLAY) {                                  /* (PLAY's own hold here, REC on: what letting go and a key do) */
        if (ed.rec && !recording()) { ed.play_panel = 1; ui_dirty(); }
        return 1;
    }
    if (b != B_ENV) return 0;
    if (!ui_top()) take_inst(B_ENV);                    /* the pipette: a shortcut, ENV's tap stays the list */
    return 1;
}
static int sel_lines(const char **lines, int max)
{
    if (ed.note_ed || max < 2) return 0;
    lines[0] = T("SELECT, ALGORITHM: MARK A BLOCK");
    lines[1] = ed.tmode ? T("K1: AN OCTAVE") : T("K4: BY 16");
    return 2;
}
static void rec(void)
{
    if (ed.armed) { ed.armed = 0; ui_toast_t(TX("TAKE CANCELLED")); return; }
    if (ed.take) { stop_recording(); return; }
    uint8_t a[1] = {(uint8_t)!ed.rec};
    act(A_EDITOR_REC, a, 1);
}
static int rec_do(int on)               /* EDITOR_REC */
{
    if (!ed.rec == !on) return ACT_SKIP;
    if (ed.take || ed.armed) return ACT_NOTMET;
    ed.rec = (uint8_t)(on != 0);
    player_state_t st;
    ui_player_state(&st);
    if (ed.rec) {                                       /* (the EDITOR's loop plays on: the keys write step by step) */
        if (st.playing && st.what == PL_SONG) { player_pause(); ui_toast_t(TX("SONG PAUSED: WRITING")); }
        else ui_toast_t(TX("REC ON: KEYS WRITE"));
    } else ui_toast_t(TX("REC OFF: KEYS PLAY"));
    return ACT_OK;
}
static int play_down(void)
{
    player_state_t st;
    ui_player_state(&st);
    if (!ed.rec) {                                      /* the shown pattern loops from the cursor's row (a song playing
                                                         * it hands over on the same row) */
        uint8_t a[4] = {AT_EDITOR, 0, 0, 4};
        int on = st.playing && st.what == PL_LOOP && st.pat == pat();
        act(on ? A_PAUSE : A_PLAY, a, on ? 1 : 4);
        return 2;
    }
    if (ed.armed) { ed.armed = 0; ui_toast_t(TX("TAKE CANCELLED")); return 2; }
    if (ed.take) { stop_recording(); return 2; }
    if (st.playing && st.what == PL_LOOP) {
        player_pause();
        ui_toast_t(TX("LOOP STOPPED: PLAY FOR A TAKE"));
        return 2;
    }
    if (st.playing) player_pause();
    return 1;
}
static void play_up(int used)
{
    ed.play_panel = 0;
    if (!used && ed.rec && !recording()) start_take(0);
}
/* a held key's pressure in a take (ui.c's keys_press, past its step): its volume alone on its track's next row, heard
 * as the loop reaches it; a row with a note left as it is; the edit memory short (256 B left): none (the take's notes
 * are never refused for it) */
static void pressure(int n, int vol)
{
    player_state_t st;
    rec_cell_t c;
    int t = edb.held_track[n], row;
    if (t < 0 || edb.held_at[n] < 0 || !taking(&st) || st.pat != pat() || (int32_t)st.rows_played + 1 <= edb.held_at[n] ||
        store_edit_room() < 256u)
        return;                                         /* (a take's key only, past its note's row: a note landing ahead
                                                         * not yet there) */
    row = (st.row + 1) % rows();
    cell_at(row, t, &c);
    if (c.has & RC_NOTE) return;
    c.has |= RC_VOL;
    c.vol = (uint8_t)vol;
    ed_put_cell(pat(), row, t, &c);
    /* the row playing slides toward it (Axy: x or y a tick, on its ticks but the first): from the volume in force there
     * (the latest at or before it, its note's at the most), as near as the slide's whole steps get; the next row's
     * volume sets it exactly. No slide where none comes nearer, nor where the row has no room for one */
    {
        int r = st.row, k = rows(), s = 2 * ((int)st.speed - 1), d, x;
        uint8_t a[2] = {0x0A, 0};
        do
            cell_at(r, t, &c);
        while (!(c.has & RC_VOL) && --k && (r = (r ? r : rows()) - 1) >= 0);
        d = vol - c.vol;                 /* (a slide's step: 2 of the cells' 0-127 a tick, the replay's 1 of 0-64) */
        x = s > 0 && (c.has & RC_VOL) ? ((d < 0 ? -d : d) + s / 2) / s : 0;
        a[1] = (uint8_t)((x > 15 ? 15 : x) << (d > 0 ? 4 : 0));
        cell_at(st.row, t, &c);
        if (take_cmd(&c, 0x0A, -1, x ? a : 0))
            ed_put_cell(pat(), st.row, t, &c);
    }
}
static int key(int n, int down)
{
    if (ed.note_ed) {
        if (down && ed.nf_block) blk_key(ui_midi(n));
        else if (down) {                                /* a key: the note, with the current instrument; the rest stays */
            int m = ui_midi(n);
            rec_cell_t c;
            nf_cell(&c);
            if (m >= 12 && m <= 127) {
                c.has |= RC_NOTE | RC_INS;
                c.note = (uint8_t)m;
                c.cart = (uint8_t)(ui_cur.inst >> 8);
                c.slot = (uint8_t)ui_cur.inst;
                put(ed.row, ed.track, &c);
            }
        }
        sound(n, down);
        return 1;
    }
    if (!ed.rec) {
        char nm[16];
        if (ed.fusion < 0 || !ui_inst_name((uint16_t)ed.fusion, nm)) return 0;
        int m = ui_midi(n);                             /* the FUSION as it is being written */
        if (m < 12 || m > 127) return 1;
        if (down) { pl_inst_t in = {(uint8_t)(ed.fusion >> 8), (uint8_t)ed.fusion}; player_key_on((uint8_t)m, in, (uint8_t)ui_key_vol(n)); }
        else player_key_off((uint8_t)m);
        return 1;
    }
    if (down) key_down(n); else key_up(n);
    return 1;
}
static int back(void)
{
    if (ed.armed) { ed.armed = 0; ui_toast_t(TX("TAKE CANCELLED")); return 1; }
    if (ed.floating) { ed.floating = 0; ui_toast_t(TX("CANCELLED")); return 1; }
    if (ed.tmode) { ed.tmode = 0; return 1; }
    if (ed.note_ed) { nf_close(0); return 1; }          /* HOME: dropping them */
    if (ed.block) { ed.block = 0; ed.marking = 0; return 1; }
    return 0;
}
static const char *footer(uint8_t *col)
{
    static char b[48];
    rec_cell_t c;
    int eng = engine_at(ed.row, ed.track);
    cell_at(ed.row, ed.track, &c);
    if (!(c.has & RC_CMD)) c.n = 0;
    *col = C_LGREY;
    if (ed.nf_block) return blk_footer(b);
    if (ed.note_ed) {
        char nn[8], nm[16], rt[8];
        if (ed.nf_line == L_NOTE) { ui_note_name(nn, (c.has & RC_NOTE) ? c.note : -1); ui_fmt(b, sizeof b, T("NOTE %s"), nn); return b; }
        if (ed.nf_line == L_INST) {
            if (!(c.has & RC_INS)) return T("AS THE TRACK");
            ui_ref_text(rt, (uint16_t)(c.cart << 8 | c.slot));
            if (!ui_inst_name((uint16_t)(c.cart << 8 | c.slot), nm)) nm[0] = 0;
            ui_fmt(b, sizeof b, "%s %s", rt, nm);
            return b;
        }
        if (ed.nf_line == L_VOL) { ui_fmt(b, sizeof b, T("VOLUME %s"), (c.has & RC_VOL) ? ui_hex2(c.vol) : ".."); return b; }
        int k = ed.nf_line - L_CMD;
        if (k < c.n) {
            char a[4], w[40];
            cmd_text3(c.cmd[k], a);
            ui_cmd_words(c.cmd[k][0], c.cmd[k][1], eng, w, sizeof w);
            ui_fmt(b, sizeof b, "%s %s", a, w);
            return b;
        }
        *col = C_DGREY;
        ui_fmt(b, sizeof b, T("CMD %d EMPTY"), k + 1);
        return b;
    }
    if (ed.slot == 0) {
        ui_fmt(b, sizeof b, T("VOLUME %s"), (c.has & RC_VOL) ? ui_hex2(c.vol) : "..");
        if (!(c.has & RC_VOL)) *col = C_DGREY;
        return b;
    }
    if (ed.slot - 1 < c.n) {
        char a[4], w[40];
        cmd_text3(c.cmd[ed.slot - 1], a);
        ui_cmd_words(c.cmd[ed.slot - 1][0], c.cmd[ed.slot - 1][1], eng, w, sizeof w);
        ui_fmt(b, sizeof b, "%s %s", a, w);
        return b;
    }
    *col = C_DGREY;
    ui_fmt(b, sizeof b, T("CMD %d EMPTY"), ed.slot);
    return b;
}
static void tick(void)
{
    arp_tick();
    if (ed.take) {                                      /* the take goes round the pattern until PLAY or REC stops it */
        player_state_t st;
        ui_player_state(&st);
        int on = st.playing && st.what == PL_LOOP && st.pat == pat();
        if (!ed.take_seen) { if (on) ed.take_seen = 1; else return; }
        if (!on) {                                      /* (something else plays now: the take is over) */
            ed.take = 0;
            ed.row = ed.take_row;
            ui_toast_t(TX("TAKE STOPPED"));
        }
        ui_dirty();
    }
}
static void draw(void)
{
    if (ed.note_ed) { draw_note_editor(); return; }
    int pr = play_row();
    if (recording() && !counting()) { int at = nearest_row(); if (at >= 0) ed.row = at; }
    int nr = V()->rows, follow = recording() && pr >= 0;
    ui_grid_t g;
    ui_grid_init(&g);
    ui_song_t s;
    g.view = ed.view;
    g.top = (follow ? pr : ed.row) / nr * nr;
    g.left = ed.left;
    g.cur_row = ed.row; g.cur_track = ed.track;
    g.play = pr;
    g.slot = ed.slot;
    if (ed.block) memcpy(g.block, ed.b, sizeof g.block);
    g.rpb = ui_song(ui_cur.song, &s) ? s.rpb : 4;
    g.fusion = ed_pattern_fusion(pat());
    g.over = 0;
    if (ed.floating && !rec_pattern(pat(), &fl_p)) {    /* the carried block's cells, read where it was */
        for (int k = 0; k < 16; k++) {
            int t = ed.fl_src[2] + k;
            rec_cur_set(&fl_cur[k], t <= ed.fl_src[3] && t < fl_p.ntrk ? fl_p.trk[t] : 0);
        }
        g.over = fl_over;
    }
    static uint8_t hot[32];
    if (ed.fusion >= 0) {                               /* the FUSION's rows the keys play */
        memset(hot, 0, sizeof hot);
        uint32_t keys = plat_notes();
        for (int n = 0; n < 27; n++) if (keys >> n & 1) { int m = ui_midi(n); if (m >= 0 && m < 256) hot[m >> 3] |= (uint8_t)(1u << (m & 7)); }
        g.hot = hot;
    }
    ui_grid(pat(), &g);
    if (ed.play_panel) {                                /* (specs/ui/screens/editor.md#recording) */
        ui_panel(4, BODY_Y + 150, 232, 40, 0, C_LGREY);
        static const txt_t A[] = {TX("LET GO"), TX(": START THE TAKE"), 0}, K[] = {TX("PRESS A KEY"), TX(": START ON THAT NOTE"), 0};
        ui_hints(10, BODY_Y + 156, A);
        ui_hints(10, BODY_Y + 172, K);
    }
}

const ui_screen_t SCR_EDITOR = {
    .name = TX("EDITOR"), .group = G_MAKE,
    .does = BIT(B_EDIT) | BIT(B_SEL) | BIT(B_ENV) | BIT(B_GLO) | BIT(B_SEQ) | BIT(B_ARP) | BIT(B_LFO) | BIT(B_REC),
    .combines = BIT(B_ARP),
    .enter = enter, .leave = leave, .draw = draw, .sub = sub, .page = page, .seq = seq, .footer = footer,
    .knob = knob, .mark = mark, .tap = tap, .key = key, .back = back, .lit = lit, .sel_lines = sel_lines,
    .play_down = play_down, .play_up = play_up, .rec = rec, .hold = hold, .tick = tick, .armed = armed,
    .recording = recording, .own_arp = UI_ARP_PREVIEW, .cursor = state_cursor, .pressure = pressure,
};

void ed_editor_goto(uint8_t p, int row, int track)
{
    ui_cur.pattern = p;
    if (ui_screen_now() == &SCR_EDITOR) { ed.row = row; ed.track = track; ed.left = 0; clamp_cursor(); clamp_slot(); ui_dirty(); return; }
    ed.want = 1;
    ed.want_row = row;
    ed.want_track = track;
    ed.want_fusion = -1;
}
void ed_editor_open(uint8_t p, int row, int track, int fusion_inst)
{
    uint8_t a[3] = {p, (uint8_t)row, (uint8_t)track};
    act(A_PATTERN_OPEN, a, 3);                          /* (recorded: the EDITOR on it; the screen itself is not an action) */
    ui_cur.pattern = p;
    ed.want = 1;
    ed.want_row = row;
    ed.want_track = track;
    ed.want_fusion = fusion_inst;
    ui_go_deep(&SCR_EDITOR, 0, 1);
}
