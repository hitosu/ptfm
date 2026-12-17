/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* The action layer (act.h). Each action made here is what the screens did by hand before: the screens build its
 * parameters, call act, and show what came of it; a playback calls act_made with the parameters recorded. */
#include <string.h>
#include "act.h"
#include "ui_core.h"
#include "ui_priv.h"
#include "ui_data.h"
#include "ed_inst.h"
#include "fxdef.h"
#include "fx_target.h"
#include "../play/player.h"
#include "../play/loops.h"
#include "../midi/midi.h"
#include "../store/store.h"
#include "ui_punch.h"

static uint8_t by_play;                 /* a playback's action being made */
int act_playing(void) { return by_play; }

static int32_t val(const uint8_t *p, int n)   /* a value of n bytes (1-4), little-endian, signed */
{
    uint32_t v = 0;
    for (int i = n - 1; i >= 0; i--) v = v << 8 | p[i];
    return n < 4 ? (int32_t)(v << (32 - 8 * n)) >> (32 - 8 * n) : (int32_t)v;
}

/* ---- FIELD_SET: kind (bit 7: a question it raised answered), number, item, field (2 B), value (1-4 B) ---- */
/* an instrument's parameter by its place in the slot (the field: its first bit) */
static const ins_prm_t *prm_at(int kind, const uint8_t *s, int bit)
{
    const ins_page_t *pg;
    for (int i = 0, np = ins_pages_of(kind, s, &pg); i < np; i++)
        for (int g = 0; g < pg[i].ng; g++) {
            const ins_grp_t *gr = ins_grp(&pg[i], g);
            for (int k = 0; k < gr->np; k++)
                if (gr->p[k].bit == bit && gr->p[k].kind != PK_SAMPLE) return &gr->p[k];   /* (a
                                                         * sample: SAMPLE_SET, played whole) */
        }
    return 0;
}
static int set_param(int kind, int cart, int slot, int f, int32_t v)
{
    uint8_t s[112];
    const ins_prm_t *p;
    if (ins_kind((uint8_t)cart) != kind || !ins_slot_bytes((uint8_t)cart, slot, s) || !(p = prm_at(kind, s, f))) return ACT_NOTMET;
    if (ins_get(s, p) == v) return ACT_SKIP;
    ins_set(s, p, v);
    return ins_put_slot((uint8_t)cart, slot, s) ? ACT_FULL : ACT_OK;
}
/* an FX setup's knob or switch: (e, k) by the field; k -1 the switch */
static int knob_of(int f, int *e, int *k)
{
    for (*e = 0; *e < FE_N; (*e)++) {
        if (f == AF_SWITCH + *e) { *k = -1; return 1; }
        for (*k = 0; *k < FX_EFF[*e].nk; (*k)++)
            if (f == (fxd_code(*e, *k) ? fxd_code(*e, *k) : AF_BYTE + fxd_byte(*e, *k))) return 1;
    }
    return 0;
}
static int8_t fe, fk;
static int32_t fv;
static void ch(uint8_t *s, void *a) { (void)a; if (fk < 0) fxd_set_on(s, fe, (int)fv); else fxd_set(s, fe, fk, (int)fv); }
static void rs(uint8_t *s, void *a) { (void)a; fxd_reset(s, fe); }
static int result(int r) { return r == -2 ? ACT_FULL : r ? ACT_NOTMET : ACT_OK; }
static void rt(uint8_t *s, void *a) { (void)a; fxd_set_routing(s, (int)fv); }
static void mv(uint8_t *s, void *a) { const uint8_t *c = a; fxd_set_chain(s, c + 1, c[0]); }   /* (c: its length, the chain) */
static void all_off(uint8_t *s, void *a) { (void)a; for (int e = 0; e < FE_N; e++) fxd_set_on(s, e, 0); }
static int set_fx(const fxt_t *t, int f, int32_t v)
{
    uint8_t s[FX_SETUP_LEN];
    if (f == AF_ROUTING) {              /* GLOBAL / SENDS (not DJ's) */
        fxt_setup(t, s);
        if (t->kind == REC_DJ) return ACT_NOTMET;
        if (fxd_sends(s) == !!v) return ACT_SKIP;
        fv = v;
        int r = result(fxt_edit(t, rt, 0, -1));
        if (!r && t->plays) player_fx_reload();
        return r;
    }
    int e, k;
    if (!knob_of(f, &e, &k)) return ACT_NOTMET;
    fe = (int8_t)e; fk = (int8_t)k;
    fxt_setup(t, s);
    if ((fk < 0 ? fxd_on(s, fe) : fxd_get(s, fe, fk)) == v) return ACT_SKIP;
    fv = v;
    int r = result(fxt_edit(t, ch, 0, -1));
    if (r || !t->plays) return r;
    if (fk < 0) player_fx_cmd(v ? 0xAE : 0xAF, (uint8_t)fe);   /* (the sound told, as the song's commands would) */
    else if (fxd_code(fe, fk)) { fxt_setup(t, s); player_fx_cmd(fxd_code(fe, fk), s[fxd_byte(fe, fk)]); }
    else player_fx_reload();
    return ACT_OK;
}
static int field_set(const uint8_t *p, int n)
{
    int kind = p[0] & 0x7F, f = p[3] | p[4] << 8;
    int32_t v = val(p + 5, n - 5);
    fxt_t t;
    if (kind >= REC_DX7 && kind <= REC_CHIP) return set_param(kind, p[1], p[2], f, v);
    if (kind == REC_SETTINGS) return p[1] ? ACT_NOTMET : ui_set_field(p[2], f, v);
    if (kind == REC_PATTERN) return ed_field(p[1], p[2], f, v);
    if (kind == REC_SONG && p[2] == AF_PROPS) return so_field(p[1], f, v);
    if (kind == REC_LOOPS && (p[2] == AF_PROPS || f == AF_LOOP_SHIFT)) return lp_field(p[2], f, v);
    if (!fxt_of(kind, p[1], &t)) return ACT_NOTMET;
    if (p[2] == AF_SETUP) return set_fx(&t, f, v);
    uint8_t six[6];
    int col = p[2];
    if (kind == REC_LOOPS) col = col == AF_LOOP_NEW ? loops_n() : col < loops_n() ? col : -1;   /* (NEW: the next loop's) */
    if (f > 5 || !fxt_mix_get(&t, col, six)) return ACT_NOTMET;
    if (six[f] == v) return ACT_SKIP;
    int r = result(fxt_mix_set(&t, col, f, (int)v, -1));
    if (!r && kind == REC_LOOPS) lp_mixed();
    return r;
}
int act_field(int kind, int num, int item, int f, int32_t v)
{
    uint8_t p[9] = {(uint8_t)kind, (uint8_t)num, (uint8_t)item, (uint8_t)f, (uint8_t)(f >> 8)};
    int n = 5;
    do p[n++] = (uint8_t)v; while ((v >>= 8) != 0 && v != -1 && n < 9);   /* (the bytes it needs, its sign kept) */
    if (n < 9 && (int8_t)p[n - 1] < 0 && v == 0) p[n++] = 0;
    return act(A_FIELD_SET, p, n);
}

/* ---- the transport: what the player holds ---- */
int act_target(void)
{
    player_state_t st;
    ui_player_state(&st);
    return st.what == PL_LOOP ? AT_EDITOR : st.what == PL_LOOPS ? AT_LOOPS : st.what == PL_DJ ? AT_DJ
         : st.what == PL_SONG ? st.song : ui_cur.song;
}
int act_tracks(void)                    /* what the tracks' mutes act on (ui_cur's): LOOPS and DJ held, the current song */
{
    int t = act_target();
    return t == AT_LOOPS || t == AT_DJ ? ui_cur.song : t;
}
int act_play_song(int song, int pos, int row, int mode)
{
    uint8_t a[4] = {(uint8_t)song, (uint8_t)pos, (uint8_t)row, (uint8_t)mode};
    return act(A_PLAY, a, 4);
}
static int transport(int id, const uint8_t *p)  /* PLAY, PAUSE, REWIND, STOP_TO_START, JUMP of target p[0] */
{
    player_state_t st;
    ui_player_state(&st);
    int here = p[0] == act_target() && st.what != PL_NONE;
    if (p[0] == AT_LOOPS) return lp_act(id, p);   /* (LOOPS: their play position, the arm, the stage's keys) */
    if (id == A_PLAY && p[0] < 0xF0) return ui_song_play(p[0], p[1], p[2], p[3]);
    if (id == A_PLAY && p[0] == AT_EDITOR && !(p[3] & 2)) return ed_act(id, p, 4);   /* (its pattern from a row: the EDITOR
                                                         * open; a resume, anywhere: below) */
    if (id == A_JUMP) {                 /* (a song playing: on to the position as the row ends) */
        ui_song_t s;
        if (!here || p[0] >= 0xF0 || !st.playing || !ui_song(p[0], &s) || p[1] >= s.npos) return ACT_NOTMET;
        if (p[1] == st.pos) return ACT_SKIP;
        player_skip(p[1] - st.pos);
        return ACT_OK;
    }
    if (!here) return id == A_PLAY ? ACT_NOTMET : ACT_SKIP;
    if (id == A_PLAY) { if (st.playing) return ACT_SKIP; player_continue(); }
    else if (id == A_PAUSE) { if (!st.playing) return ACT_SKIP; player_pause(); }
    else if (id == A_REWIND) player_to_start();
    else player_stop();
    return ACT_OK;
}

/* ---- the song's mutes and solo; the keys' notes; the current instrument ---- */
static int mute(const uint8_t *p)       /* target (what the player holds), track, on / off */
{
    uint32_t b = 1u << (p[1] & 15);
    if (p[0] == AT_LOOPS) return lp_act(A_MUTE, p);
    if (p[0] != act_tracks() || p[1] > 15) return ACT_NOTMET;
    if (!(ui_cur.mutes & b) == !p[2]) return ACT_SKIP;
    ui_cur.mutes = p[2] ? ui_cur.mutes | b : ui_cur.mutes & ~b;
    ui_mutes_changed();
    return ACT_OK;
}
static int solo(const uint8_t *p)       /* target, track or 0xFF none */
{
    int8_t s = p[1] > 15 ? -1 : (int8_t)p[1];
    if (p[0] == AT_LOOPS) return lp_act(A_SOLO, p);
    if (p[0] != act_tracks()) return ACT_NOTMET;
    if (ui_cur.solo == s) return ACT_SKIP;
    ui_cur.solo = s;
    ui_mutes_changed();
    return ACT_OK;
}
static int note(int on, const uint8_t *p)   /* note, velocity: the current instrument */
{
    if (p[0] < 12 || p[0] > 127) return ACT_NOTMET;
    if (!on) player_key_off(p[0]);
    else { pl_inst_t in = {(uint8_t)(ui_cur.inst >> 8), (uint8_t)ui_cur.inst}; player_key_on(p[0], in, p[1]); }
    if (by_play) midi_out_key(p[0], on ? p[1] : 0, on);    /* (a playback's notes out as the keys' were) */
    return ACT_OK;
}

static int made(int id, const uint8_t *p, int n)
{
    static const int8_t LEN[A_COUNT] = {0, -1, 3, 2, 2, 1, 2, 3, 2, 2, 4, 1, 1, 1, 2, 0, 0, 1, 3, 2,
                                               1, 1, 2, 2, 2, 2, 4,
                                               1, 0, 0, 2, 1, 2, 4, 2, 1, 0, 0, 1, 1, 0, 2, 1, 2, 6, 2, 1, 13, 1,
                                               1, 0, 0, 1, 4, 1, 3, 1,
                                               2, 2, 16, 0, 1, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 15, 3, 2, 3, 2,
                                               3, 14, 3, 2, 3, 4, 4, 4, 3, 3, 2, 2, 3, 2, 3, 3, 4,
                                               3, 2, 2, 2, 17, 4, 3, 2, 1, 0, 1, 3, 1,
                                               6, 2, 24};   /* each one's parameters
                                                         * (-1: FIELD_SET's 6-9) */
    static int16_t bend;
    if (id <= 0 || id >= A_COUNT || (LEN[id] >= 0 ? n != LEN[id] : n < 6 || n > 9)) return ACT_NOTMET;
    switch (id) {
    case A_FIELD_SET: return field_set(p, n);
    case A_MUTE: return mute(p);
    case A_SOLO: return solo(p);
    case A_NOTE_ON: return note(1, p);
    case A_NOTE_OFF: return note(0, p);
    case A_INSTRUMENT_PICK:
        if (!ui_cart_slots(p[0])) return ACT_NOTMET;
        if (ui_cur.place == (uint16_t)(p[0] << 8 | p[1])) return ACT_SKIP;
        ui_set_inst((uint16_t)(p[0] << 8 | p[1]));
        return ACT_OK;
    case A_PLAY: case A_PAUSE: case A_REWIND: case A_STOP_TO_START: case A_JUMP: return transport(id, p);
    case A_CUT_BEGIN: case A_CUT_END: return ui_cut(id == A_CUT_BEGIN);
    case A_SOLOS_TO_MUTES:              /* (a song's, the EDITOR's: every track but the soloed one muted, no solo) */
        if (p[0] == AT_LOOPS) return lp_act(id, p);
        if (p[0] != act_tracks()) return ACT_NOTMET;
        if (ui_cur.solo < 0) return ACT_SKIP;
        ui_cur.mutes = ~(1u << ui_cur.solo) & 0xFFFFu;
        ui_cur.solo = -1;
        ui_mutes_changed();
        return ACT_OK;
    case A_NOTE_PRESSURE: player_key_press(p[0], p[1] | (uint32_t)p[2] << 8); return ACT_OK;   /* note, its gain (Q8) */
    case A_NOTE_BEND:                   /* ±2 semitones in 1/64 */
        if (bend == (int16_t)(p[0] | p[1] << 8)) return ACT_SKIP;
        player_keys_bend(bend = (int16_t)(p[0] | p[1] << 8));
        return ACT_OK;
    case A_PUNCH_BEGIN: case A_PUNCH_HOLD: case A_PUNCH_END: return ui_punch_act(id, p);
    case A_BYPASS_BEGIN: case A_BYPASS_END: {   /* setup's kind, number (what plays: its effects passed by) */
        fxt_t t;
        return fxt_of(p[0], p[1], &t) ? fx_bypass_act(id == A_BYPASS_BEGIN) : ACT_NOTMET;
    }
    case A_CUT_EFFECTS_OFF: {           /* setup's kind, number: every effect off (an edit) */
        fxt_t t;
        uint8_t s[FX_SETUP_LEN];
        int any = 0;
        if (!fxt_of(p[0], p[1], &t)) return ACT_NOTMET;
        fxt_setup(&t, s);
        for (int e = 0; e < FE_N; e++) any |= fxd_on(s, e);
        if (!any) return ACT_SKIP;
        int r = result(fxt_edit(&t, all_off, 0, -1));
        if (!r && t.plays) player_fx_reload();
        return r;
    }
    case A_FX_MOVE: {                   /* setup's kind, number; the effect (FE_SENDS too); the place in the chain it goes to,
                                         * the effect there taking its place */
        fxt_t t;
        uint8_t s[FX_SETUP_LEN], c[13], *chn = c + 1;
        int a = -1, e = p[2], sends, chn_n;
        if (!fxt_of(p[0], p[1], &t) || t.kind == REC_DJ) return ACT_NOTMET;
        fxt_setup(&t, s);
        c[0] = (uint8_t)(chn_n = fxd_chain(s, chn));
        sends = fxd_sends(s);
        for (int k = 0; k < chn_n; k++) if (chn[k] == e) a = k;
        if (a < 0 || p[3] >= chn_n) return ACT_NOTMET;
        if (a == p[3]) return ACT_SKIP;
        for (int i = 0; i < 2; i++) {   /* (neither fixed: LIMITER, DUCK, METRONOME; under SENDS, the sends) */
            int x = i ? chn[p[3]] : e;
            if (x == FE_LIMITER || x == FE_DUCK || x == FE_METRONOME ||
                (sends && (x == FE_CHORUS || x == FE_DELAY || x == FE_REVERB))) return ACT_NOTMET;
        }
        chn[a] = chn[p[3]];
        chn[p[3]] = (uint8_t)e;
        int r = result(fxt_edit(&t, mv, c, -1));
        if (!r && t.plays) player_fx_reload();
        return r;
    }
    case A_FX_RESET: {                  /* setup's kind, number; the effect */
        fxt_t t;
        if (p[2] >= FE_N || !fxt_of(p[0], p[1], &t)) return ACT_NOTMET;
        fe = (int8_t)p[2];
        int r = result(fxt_edit(&t, rs, 0, -1));
        if (!r && t.plays) player_fx_reload();
        return r;
    }
    case A_EDIT_BEGIN: case A_EDIT_END:                 /* (the edit memory's copy: one at a time) */
        if (p[0] == AE_SONG_ORDER) return so_act(id, p);
        if (p[0] != AE_NOTE_EDITOR && p[0] != AE_INSTRUMENTS) return ACT_NOTMET;
        if (id == A_EDIT_BEGIN) ui_edit_session(1);
        else if (p[1]) ui_edit_session(0);
        else ui_edit_session_drop();
        return ACT_OK;
    case A_FUSION_NEW: return in_act(id, p);
    case A_STAGE_ERASE: case A_STAGE_PATTERN: return lp_act(id, p);
    default: return id >= A_LOOP_SELECT && id <= A_LOOPS_NOTE_OFF ? lp_act(id, p) : id >= A_SONG_NEW ? so_act(id, p)
             : id >= A_SAMPLE_SET ? in_act(id, p) : ed_act(id, p, n);
    }
}
int act(int id, const uint8_t *p, int n)
{
    int r = made(id, p, n);
    if (r == ACT_OK) ua_act(id, p, n);
    return r;
}
int act_made(int id, const uint8_t *p, int n)
{
    by_play = 1;
    int r = made(id, p, n);
    by_play = 0;
    return r;
}
