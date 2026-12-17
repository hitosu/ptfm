/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* The player (player.h): songs and patterns tick by tick, the keys, one pool of voices for the four
 * engines (DX7: eng/dx7, MSFA in C; Juno-106: eng/juno, after KR-106; TB-303: eng/tb303, Open303 in
 * integer; the sampler: eng/samp, PTR audio), the mix and the effects (fx/).
 *
 * The tracker effects run as IBXM runs them (specs/files/commands.md): at a song's start the player
 * builds an IBXM module of the song (its order, its patterns' rows and tracks, no samples) whose cells
 * come from the song's pattern records (pl_get_note: a cursor a track), and every tick IBXM's replay runs
 * one tick without audio (replay_fm1_tick); each track's note then starts, is let go or cut as the replay
 * says, and every voice of the track's latest note follows its pitch (slides, vibrato, arpeggio: a bend),
 * volume (slides, tremolo, tremor) and pan, whatever engine it is. The other commands are the player's: an
 * instrument's parameters (0x40-0x7F, a table each engine: they act on the track's sounding notes and on
 * its next ones, until another instrument), the track's mixer (0x80-0x84), the FX (0x90-0xBF), the
 * TB-303's ACC / SLD, the punch-ins (0xC3-0xD2). A FUSION instrument's note plays the layers of its
 * pattern's row (row = the note), each its own note, instrument, volume and parameters (EDx in a layer:
 * it starts x ticks later; ECx: it is cut x ticks after the note's start), and they follow the track as
 * one note. A tick lasts 2.5 s / TEMPO, SWING stretching the even rows' ticks and shrinking the odd
 * rows'.
 *
 * Every note is a voice of the pool (pl_v: its control part) and sounds in one of its engines (pl_eng_t: an engine's
 * state and its scope row) among the first pl_nv (SETTINGS' VOICES: 8, 12 or 16; 16 needs core 2, which renders the
 * top places from each block's split on, at any count while it runs: the voice job, pl_v2, pl_split). A free engine,
 * the first first, else one is taken from a note (pl_alloc:
 * release tails first, the quietest first; then held song notes, the quietest first; the keys' last). The note taken
 * fades out in its engine over the block (a fade note: pl_fd), and the new note starts there once that block is
 * rendered; a held one goes on as a ghost (specs/proposals/202611121830-ghost-notes.md): its voice without an engine,
 * every rule of the player still acting on it, its times on the block clock, until an engine is free (a held one may
 * take a release tail's); then it comes back started afresh and worked forward to where its note would be by now (each
 * engine's forward work: eng/fwd.h, in pieces under a budget a block), fading in. A muted track's notes are ghosts too,
 * its new ones from their start (but DUCK's source's and a TB-303's), until it is heard again. A track's next note lets
 * the previous one go: it rings on in its own engine. Everything is rendered in blocks of 64 frames, four to a half.
 * The main loop only asks (a queue of requests); the audio context acts at the start of its next half, and leaves what
 * the screens read in a snapshot. */
#include <string.h>
#ifdef POOL_CHECK
#include <stdio.h>
#include <stdlib.h>
#endif
#include "player.h"
#include "rec.h"
#include "../plat.h"
#include "../store/store.h"
#include "../eng/dx7/dx7.h"
#include "../eng/juno/juno.h"
#include "../eng/samp/samp.h"
#include "../eng/tb303/tb303.h"
#include "../eng/chip/chip.h"
#include "../fx/fx.h"
#include "../dbg.h"                      /* the debug build's probes (empty in the release) */
#include "ibxm/ibxm.h"
#include "sound_tables.h"                /* LEVEL_Q16 (fw/tools/gen_tables.py) */

#define PL_BLOCK 64u                     /* = DX7_N = JUNO_N = SAMP_N = TB_N = FX_BLOCK */
#define PL_NV PL_VOICES                  /* the voices: the notes the pool holds, sounding and ghosts */
#define PL_NE PL_ENGINES                 /* the engines (no engine past VOICES 16) */
#define PL_GHOSTS (PL_NV - PL_NE)        /* the ghosts the pool keeps at most (24) */
#define PL_FADES 8u                      /* the fade notes: the most takes a block fades out in their engines */
#define PL_GH_KEEP 6891u                 /* blocks a ghost let go is kept (10 s) */
#define PL_RETURNS 4u                    /* ghosts coming back a block at most */
#define PL_BUDGET 44                     /* the returns' work a block (pl_returns): 3 % of a block (1,451 us), in units of
                                          * about 1 us of the FM-1's time, each weight its cost measured there (PL_COST) */
#ifdef POOL_CHECK                        /* (the host tests: a smaller one may be set, every return in pieces) */
static int32_t pl_budget = PL_BUDGET;
#define PL_BUD pl_budget
#else
#define PL_BUD PL_BUDGET
#endif
#define PL_READY 15                      /* a ghost's checks before its return (pl_gh_ready: records read, a FUSION row) */
#define PL_READY_S 109                   /* ... a sampler's (its record read twice, its place walked to now) */
#define PL_READY_W(g) ((g)->engine == EN_SAMP ? PL_READY_S : PL_READY)
#define PL_LOAD_CAP 4200                 /* the load guard (pl_heavy): no return while the half's work on the busier core as
                                          * counted, in the budget's units, is over this */
#define PL_LOAD_NOTE 115                 /* ... a note started in the half (its cell, its record, its engine's start) */
#define PL_LOAD_FADE 64                  /* ... a fade begun in it (its engine's block made once more) */
#define PL_LOAD_DJ 400                   /* ... DJ's own work on core 1 while it plays (its second replay, the decks' mix) */
#define PL_LOAD_C2 128                   /* ... its own split's fixed allowance for core 2's effects, units a block (the
                                          * block's split has its margin there, pl_c2m, which follows the FM-1's timing) */
#ifdef POOL_CHECK                        /* (the host tests: another may be set; and the guard's split counted as with core 2
                                          * taking the voices' share or without, whatever it does: 1, 0; -1 as it does) */
static int32_t pl_load_cap = PL_LOAD_CAP;
static int8_t pl_guard_c2 = -1;
#define PL_CAP pl_load_cap
#define PL_GUARD_C2(c2) (pl_guard_c2 >= 0 ? pl_guard_c2 : (c2))
#else
#define PL_CAP PL_LOAD_CAP
#define PL_GUARD_C2(c2) (c2)
#endif
static uint16_t pl_h_load;               /* the half's notes started and fades begun so far, weighed (pl_heavy) */
/* each kind of engine's work a block, its block and its mixing in, in the budget's units (their means measured on the
 * FM-1), by EN_* (DX7, JUNO-106, sampler, TB-303, CHIP; a kind past them 0: an engine fresh, kind 255 & 7): the load
 * guard's and the block's split's */
static const uint8_t pl_loadw[8] = {78, 64, 52, 76, 40, 0, 0, 0};
/* the block's split (pl_split, specs/second-core.md#the-split): its margin for core 2's effects less core 1's work before
 * the hand-over, units a block: at power-on the load guard's allowance (DJ HEAVY: the effects ~215 us a block on core
 * 2, core 1's control ~90 before it hands the voices over); its step each block that hands voices over, down when core
 * 2 was done first at the join, up when core 1 waited for it there (a voice moves the split's threshold by twice its
 * weight, 80-156: some 10-20 blocks of steps, ~20 ms, so one block's row of notes does not throw it, and the effects
 * switched or a deck coming in are followed within a few tens of ms); kept within its bounds (the effects' most less
 * core 1's least, and DJ's control with the effects at rest) */
#define PL_C2M_START PL_LOAD_C2
#define PL_C2M_STEP 8
#define PL_C2M_LOW (-256)
#define PL_C2M_HIGH 512
static int16_t pl_c2m = PL_C2M_START;
static uint8_t pl_c2t;                   /* core 2 takes this half's voices' share (plat_c2_half; 0 from a fallback on) */
#if defined(PTFM_DEBUG) || defined(POOL_CHECK)
/* (the debug build's switch, player_split_fixed: SPLIT_FIXED the split as it stood before it moved, places 11-16 core
 * 2's at VOICES 16 and none at 8 and 12, the load guard counting as then; the host tests' too, with SPLIT_CORE1 every
 * voice core 1's, SPLIT_CORE2 the top 10, SPLIT_RANDOM a place at random each block: the sound the same whatever) */
enum { SPLIT_MOVES, SPLIT_FIXED, SPLIT_CORE1, SPLIT_CORE2, SPLIT_RANDOM };
static uint8_t pl_split_how;
#define PL_SPLIT_FIXED (pl_split_how == SPLIT_FIXED)
#else
#define PL_SPLIT_FIXED 0
#endif
#define PL_FIXED_FROM 10u                /* (the fixed split's: core 2's places from the 11th, at VOICES 16 alone) */
#define PL_LC_WHO 256u                   /* (a track's note for pl_alloc, pl_layer_on: + this, on LOOPS' stage's column,
                                          * which no mute silences) */
#define PL_NV_START 12u                  /* the voices notes take at first */
#define PL_NCH PL_TRACKS
#define PL_STOP_FADE 128u                /* a cut fades out over 2.9 ms: no click */
#define PL_SCOPE 64u                     /* frames of each engine kept for the scopes: its last block */
#define PL_NPAR 8u                       /* a track's parameter commands kept (codes 0x40-0x7F; the oldest goes) */
#define PL_NLAYER 8u                     /* a FUSION note's layers at most */
#define PL_QUIET 33                      /* a released note under -60 dB (16-bit scale) for PL_QUIET_N */
#define PL_QUIET_N 4u                    /* blocks (5.8 ms) has ended: its voice is free */
#define PL_BACK_N 4u                     /* a ghost comes back fading in over 4 blocks (5.8 ms) */
#define PL_VEL 100                       /* every DX7 note's carriers' velocity (a cell's volume is a gain); its
                                          * modulators' is its volume at its start (p.par.vel): harder, brighter */
#define PL_CHASE_ROWS 64u                /* rows a half may run through to reach where a song starts */
#define PL_CHASE_ARRIVE 16u              /* ... and still start the song in it: its first notes and their voices begin
                                          * there too (more: it starts in the next half, 5.8 ms on) */
#define PL_RQ 32u                        /* the requests' queue (a half takes them all) */
#ifndef PL_NOISE_ALWAYS
#define PL_NOISE_ALWAYS 0                /* 1: the Juno-106's noise made every block, a Juno-106 there or not */
#endif
#ifndef PL_ONE_CORE_16
#define PL_ONE_CORE_16 0                 /* 1: a test's reference, every voice on core 1 (the voice job's) */
#endif
#ifdef PTFM_DEBUG
static uint8_t pl_dbg_rp;                /* (the debug build: REPLAY runs, so CELLS and NOTES are its parts) */
#define PL_DBG_PART(s, t) do { if (pl_dbg_rp) DBG_ADD(s, t); } while (0)
#else
#define PL_DBG_PART(s, t) ((void)0)
#endif
/* Every engine's voices enter the mix at half (-6.02 dB: specs/files/instruments.md), each engine already
 * scaled so its reference sound is at -20 dB RMS of the 16-bit full scale */
#define PL_ENG_Q12 2048
#define PL_BARRIER() __asm__ __volatile__("" ::: "memory")
/* a branch the audio context rarely takes: its code placed out of the way, so the usual way walks fewer of the
 * code cache's 64-B lines (on the FM-1 a half comes to its code cold: each line ~1.3 us) */
#define PL_RARE(x) __builtin_expect(!!(x), 0)

enum { EN_DX7, EN_JUNO, EN_SAMP, EN_TB, EN_CHIP, EN_FUS, EN_NONE };
enum { PV_FREE, PV_SONG, PV_KEY };      /* a voice: unused, a track's, a key's */
/* a voice in use without an engine: none of these (it has one); a ghost (in the ghosts' list, pl_gl); its start waiting
 * for the fade of the note taken from its engine (that engine's wait: started in the block's voices pass, pl_fades); a
 * ghost (in the list too) whose return is under way, its engine held for it (that engine's wait: pl_forward). A ghost:
 * gh & 1 */
enum { GH_NO, GH_GHOST, GH_WAIT, GH_BACK };
/* idle (nothing plays, paused or stopped), chasing (running the rows before where it starts), playing,
 * stopped at its end (its notes ring out) */
enum { PS_IDLE, PS_CHASE, PS_PLAY, PS_END, PS_STEP,   /* PS_STEP: stepped, the row held (PLAYBACK's SELECT) */
       PS_ARMED,                         /* DJ: at its row, waiting for the other deck's bar line (or a start) */
       PS_HELD,                          /* DJ: a stop or a ROLL holds the replay; it lands in time when let go */
       PS_BUILD };                       /* DJ: a paused deck's start made ready, a step a half (pl_build_step) */
enum { PF_ACCENT = 16, PF_SLIDE = 32 };

/* A voice: a note's control part (whose note it is, its instrument and note, its level, gain, pan and pitch as last set,
 * a Juno-106's patch copy or the other engines' parameter commands, its times on the block clock); it sounds in its
 * engine (pl_eng_t), reached through its link, place (PL_E), or it has none (place PL_NO_ENG): a ghost, or a note whose
 * start waits for the fade of the note taken from its engine (gh). A voice in use with an engine: v->engine ==
 * PL_E(v)->kind and pl_e[v->place].voice == v - pl_v. Whatever acts on a note acts on its voice (its level, pitch, key,
 * tune, parameters kept there), and on its engine when it has one */
typedef struct {
    uint8_t use, engine;                 /* PV_*, EN_* (what its note plays) */
    uint8_t held;                        /* its note is held (a track's current note, a key down) */
    uint8_t who;                         /* its track (0-31), or its key's MIDI note */
    uint8_t note, pan;
    uint8_t gen;                         /* its track's note it belongs to (it follows the track while that is the latest) */
    uint8_t cut;                         /* NOTE CUT: it fades out over its next block, then goes (without an engine: at
                                          * once) */
    uint8_t lcut;                        /* a FUSION layer's ECx: the ticks left to its cut (0: none) */
    uint8_t quiet;                       /* released, the blocks it has been under PL_QUIET */
    uint8_t back;                        /* come back into an engine: the blocks of its fade in still to come */
    uint8_t lc;                          /* LOOPS' stage's column (PL_LC_*, 0 none): the mute check passes it by */
    uint8_t place;                       /* its engine: its index in pl_e (PL_NO_ENG none) */
    uint8_t gh;                          /* GH_*: without an engine, why */
    uint8_t key;                         /* a Juno-106's key, its filter's (its note; a legato's, juno_key) */
    uint8_t acc;                         /* a TB-303's accent at its start; the others': a song's FUSION layer's place
                                          * in its row + 1 (bits 0-3: its cell, read again at its return; 0 none), its
                                          * cell's NEW NOTE (bits 4-6, NN_*), PL_ACC_FADE (bit 7) */
    pl_inst_t inst;
    int16_t peak;                        /* its last block's peak, 16-bit scale */
    int16_t arp64;                       /* a song's FUSION layer's 0xy: its arpeggio's step now (1/64 semitones) */
    int16_t bend;                        /* its pitch as last set (pl_v_pitch), its TUNE apart: 1/64 semitones */
    int16_t tune;                        /* a sample's TUNE command (1/64 semitones) */
    union {
        samp_place_t sp;                 /* a sampler's: its place in its sample (a ghost's; where it starts) */
        uint16_t rel;                    /* a CHIP ghost's: the blocks its release lasts once let go (0xFFFF: more) */
    } x;
    uint32_t age;                        /* when it started: the oldest goes first */
    uint32_t t_on, t_off;                /* the block clock at its start, at its let-go (FWD_HELD: held) */
    uint32_t t_end;                      /* a ghost's end by itself (PL_NEVER: none), on the block clock */
    uint32_t t_pl;                       /* a sampler ghost's: the block its place stands at */
    int32_t lvl;                         /* Q12: LEVEL x its (FUSION layer's) level x the cell's volume
                                          * (a Juno-106's without its LEVEL: that is in trim) */
    int32_t trim;                        /* a Juno-106's LEVEL, applied to what its engine renders (Q12) */
    int32_t gain;                        /* DX7, samples, TB-303: Q12 (the mix's x lvl x the track's volumes); a
                                          * Juno-106's: its level now, its engine's (juno_level) */
    int32_t g_last;                      /* what its last block ended at (x the track's level), Q12; a return under way
                                          * (GH_BACK): the forward work's units done (pl_forward) */
    int32_t m_last;                      /* its mute's gain at its last block's end (0 muted, 4096) */
    union {
        uint8_t jp[JUNO_PATCH_BYTES];    /* a Juno-106 voice's own patch (parameter commands turn it) */
        struct {                         /* the others': the parameter commands on it, in order (the oldest goes);
                                          * its volume at its start (1-127): a DX7's modulators' velocity (in the
                                          * byte the Juno-106's patch leaves) */
            uint8_t n, pc[PL_NPAR], pv[PL_NPAR], vel;
        } par;
    } p;
    int16_t pb;                          /* a sampler ghost's: the pitch its place is walked at from t_pl (its bend
                                          * then: a change of its pitch walks it once a block, pl_gh_ends; in the 2
                                          * bytes the struct's alignment leaves) */
} pl_voice_t;
#define PL_NEVER 0xFFFFFFFFu             /* (t_end: none) */

/* An engine: the state a voice's note is rendered from (a DX7's, Juno-106's, sampler's, TB-303's or CHIP's), and its
 * scope row (pl_scope). A note taken from it fades out in it over a block (a fade note, pl_fd: fade its index), a
 * Juno-106's from a patch copy of the engine's own (u.jx.jp) */
typedef struct {
    uint8_t kind;                        /* EN_*: whose state it holds (a note of another engine starts it from zero) */
    uint8_t voice;                       /* its voice: its index in pl_v (PL_NO_VOICE, 0xFF: none; unsigned, unlike the
                                          * tracks' and lanes' voice, -1 none) */
    uint8_t fade;                        /* the fade note of the note taken from it (PL_NO_FADE, 0xFF: none) */
    uint8_t wait;                        /* ... and the voice whose start waits for that fade, or a ghost whose return
                                          * here is under way (GH_BACK: no voice, no fade; PL_NO_VOICE none) */
    union {
        dx7_voice_t dx;
        juno_voice_t ju;
        struct {
            juno_voice_t ju;             /* (u.ju) */
            uint8_t jp[JUNO_PATCH_BYTES];   /* the patch a fading Juno-106 plays from */
        } jx;
        samp_voice_t sm;
        tb_voice_t tb;
        chip_voice_t ch;
    } u;
} pl_eng_t;
#define PL_NO_ENG 0xFFu
#define PL_NO_VOICE 0xFFu
#define PL_NO_FADE 0xFFu
#ifdef POOL_CHECK                        /* (the host tests: a voice without an engine never reached through it) */
static pl_eng_t *pl_e_of(const pl_voice_t *v);
#define PL_E(v) pl_e_of(v)
#else
#define PL_E(v) (&pl_e[(v)->place])      /* voice v's engine */
#endif
/* a fade note (pl_fd): what the mixing of the note taken from engine eng needs for its last block, its gain going down
 * to 0 over it (the engine keeps its state; the note's voice is another note's, or a ghost, at once) */
typedef struct {
    uint8_t eng;
    uint8_t who;                         /* its track (0-31), or the keys (its key) */
    uint8_t fl;                          /* FD_* */
    uint8_t pan;
    int32_t g0;                          /* its gain at its last block's end (its g_last), Q12 */
} pl_fade_t;
typedef char pl_jx_fits[sizeof(((pl_eng_t *)0)->u.jx) <= sizeof(dx7_voice_t) ? 1 : -1];   /* (the union grows not) */
typedef char pl_par_fits[sizeof(((pl_voice_t *)0)->p.par) <= JUNO_PATCH_BYTES ? 1 : -1];
typedef char pl_pb_fits[sizeof(pl_voice_t) == 92u ? 1 : -1];   /* (pb in the alignment's bytes: the voice grows not) */
enum { FD_KEY = 1, FD_LC = 2 };          /* a fade note's: the keys'; on LOOPS' stage's column (no mute) */

typedef struct {                         /* a track */
    pl_inst_t ins;                       /* its instrument (the last cell's) */
    uint8_t has_ins;
    uint8_t note;                        /* its last note (MIDI) */
    uint8_t row_note;                    /* this row's note (0: none) */
    uint8_t gen;                         /* its notes, counted: the voices of the latest follow it */
    uint8_t live;                        /* one of its voices sounds */
    int8_t voice;                        /* its 303's voice, -1 none */
    uint8_t slide, row_slide, row_acc;   /* its 303's last note slides into the next; this row's SLD, ACC */
    uint8_t nna;                         /* NEW NOTE (NN_*): bits 0-2 its current note's (0: none written: a FUSION
                                          * layer's own, else CUT), 4-6 this row's for its note still to start; bit 3
                                          * (PL_NN_INS): another instrument named since its current note */
    int32_t gate;                        /* frames its 303's gate stays open (< 0: until the next note) */
    uint8_t mix[RM_N];                   /* its mixer, as the song's commands changed it */
    uint8_t np, pc[PL_NPAR], pv[PL_NPAR];   /* its parameter commands (code, value): another instrument drops them */
    uint8_t fad;                         /* NN_FAD's ticks, its current note's (1-255) */
    int32_t bend, vol, pan;              /* the replay's this tick: 1/64 semitones, 0-64, 0-255 */
    int32_t level;                       /* LEVEL x DUCK, Q12, this block */
    int32_t peak;                        /* its voices' loudest this block (DUCK's source) */
    uint8_t npend, fus_note;             /* FUSION layers waiting for their EDx, and the note they are of */
    uint8_t pend[PL_NLAYER][2];          /* (layer, ticks left) */
    uint8_t fadr;                        /* ... this row's, for its note still to start */
} pl_chan_t;
typedef char pl_ch_fits[sizeof(pl_chan_t) == 80u ? 1 : -1];   /* (NEW NOTE's bytes in the alignment's: it grows not) */
/* NEW NOTE (specs/files/commands.md#new-note): what a track's current note does when its next note starts */
enum { NN_CUT = 1, NN_CON, NN_OFF, NN_FAD };   /* (the commands 0xD4-0xD7: code - 0xD3) */
#define PL_ACC_FADE 0x80u                /* (a voice's acc: fading out, NN_FAD, its ticks left in lcut) */
#define PL_NN_INS 8u                     /* (a track's nna: its instrument changed since its note) */

/* ---- state ---- */
static pl_voice_t pl_v[PL_NV] PLAT_POOL;
static pl_eng_t pl_e[PL_NE] PLAT_POOL;
static pl_chan_t pl_chs[PL_NCH];         /* the tracks: the song's (DJ's main deck), the loops' while nothing else
                                          * plays; DJ's second deck has its own (pl_d2) */
static uint32_t pl_tk_skip[PL_NCH][2];   /* the EDITOR's take: each track's note [0] and end [1] heard at its key, ahead
                                          * of its row: that row's count << 8 | the row, where the replay leaves it out
                                          * (pl_take_cell); 0 none */
static int16_t pl_scope[PL_NE][PL_SCOPE] PLAT_POOL;   /* each engine's */
static uint8_t pl_gl[PL_GHOSTS], pl_gn;  /* the ghosts (their voices), in the order they were made: the last made last */
static pl_fade_t pl_fd[PL_FADES];        /* the fade notes of the block being made (rendered in its voices pass) */
static uint8_t pl_nfd;
static uint32_t pl_blk;                  /* the block clock: the blocks made (the one being made: its number) */
static uint32_t pl_gh_soon;              /* the soonest end of a ghost's (t_end; PL_NEVER none: player_init) */
#ifdef PTFM_DEBUG
/* ---- the debug build's ghost figures (specs/debug.md, FIGURES 2's ghosts): counted by the audio context over the
 * window, read and cleared by the main loop (player_gh_figures). Why the ghosts made now are (pl_gf_mk) and why the next
 * ghost freed goes (pl_gf_go, pl_v_free's: back to GO_CUT after each) are set around the paths that make or free them.
 * The kinds below, and GR_* (pl_gh_rank) and PL_GF_E's slots, are mirrored in this order by the page, fw/web/figures.js:
 * GM_* by GH_MADE and GH_MADE_AT, GO_* by GH_GONE and GH_GONE_AT, GG_* by GH_GAVE and GH_GAVE_AT, GK_* by GH_CHECKS,
 * GR_* by GH_RANKS and GH_RANK_AT, the engines by GH_ENGINES and GH_ENGINE_AT: a change here is a change there
 * (player_gh_fill sets each kind by its name, and figures_test's round trip reads it by the page's place) */
enum { GM_TAKEN, GM_BORN, GM_BORN_MUTED, GM_MUTED, GM_COUNT, GM_C2_BEGUN, GM_C2_NEVER, GM_N };   /* made: taken for a new
                                          * note; started as a ghost (the keys holding the engines, a muted track); its
                                          * track muted; past a smaller count; core 2's fallback, its job begun, never */
enum { GO_CUT, GO_KEEP, GO_SELF, GO_SELF_BACK, GO_INST, GO_FULL_LET, GO_FULL_MUTED, GO_FULL_SONG, GO_FULL_KEY, GO_QUIET,
       GO_JREL, GO_OFF_INST, GO_FUS_CELL, GO_FUS_OLD, GO_SAMP_END, GO_N };   /* gone: cut (and every other end), let go 10 s
                                          * ago, ended by itself, found ended at its return, its instrument gone; the
                                          * list full (by the rank of the one dropped, GR_*), under hearing at its
                                          * return, the Juno-106's RELEASE over, its track off its instrument, a FUSION
                                          * layer's cell or track changed, an older note's FUSION layer, a sampler ended
                                          * by the commands it comes back with */
enum { GG_NOTE, GG_COUNT, GG_CMD, GG_MUTE, GG_N };     /* a return under way given up: a new note, a smaller count, a
                                          * parameter command, a mute */
enum { GK_PLAIN, GK_SAMP, GK_FUS, GK_N };              /* a ghost's checks before its return: the others', a
                                          * sampler's, a FUSION layer's */
/* the engines' figures: DX7 0, Juno-106 1, sampler 2, CHIP 3 (EN_CHIP's 4). The TB-303 (EN_TB, 3) would land in the
 * CHIP's: it never makes a ghost, so it never starts or works forward at a return; pl_gf_first passes it by */
#define PL_GF_E(k) ((k) == EN_CHIP ? 3u : (uint32_t)(k))
typedef struct {
    uint16_t made[GM_N];                 /* ghosts made, by why (GM_*) */
    uint16_t made_tb;                    /* a TB-303's made (never) */
    uint16_t back_free;                  /* come back into a free engine */
    uint16_t back_tail;                  /* come back into a release tail's engine */
    uint16_t tail_lost;                  /* tails cut for returns that never came back (dropped, or given up but to a
                                          * new note, which plays there) */
    uint16_t back_mute;                  /* come back after a mute (muted while a ghost: made by the mute, or seen
                                          * muted since) */
    uint16_t back_muted;                 /* come back while muted (never) */
    uint16_t gone[GO_N][2];              /* ghosts gone, by why (GO_*): [0] held, [1] let go */
    uint16_t full_new[4];                /* the list full: a note not kept, by its rank (GR_*: it never was a ghost) */
    uint16_t deferred;                   /* of the gone, at a return's start deferred to the block after a tail's fade */
    uint16_t back_quiet;                 /* come back let go, freed by the quiet rule within PL_QUIET_N blocks */
    uint16_t gave[GG_N];                 /* returns under way given up, by why (GG_*) */
    uint16_t fwd_n[4];                   /* by engine (PL_GF_E): the forward work's calls */
    uint32_t fwd_steps[4];               /* ... its steps (the engine's own) */
    uint32_t fwd_us[4];                  /* ... its time, us */
    uint16_t start_n[4];                 /* by engine: the note starts at a return */
    uint32_t start_us[4];                /* ... their time, us */
    uint16_t first_n[4];                 /* by engine: the first blocks back rendered (a sampler's seek in them) */
    uint32_t first_us[4];                /* ... their time, us */
    uint16_t ready_n[GK_N];              /* by kind (GK_*): the checks before a return */
    uint32_t ready_us[GK_N];             /* ... their time, us */
    uint16_t search_n;                   /* the free engine's or a tail's searches */
    uint32_t search_us;                  /* ... their time, us */
    uint16_t idle_n;                     /* the returns' walks that spent nothing */
    uint32_t idle_us;                    /* ... their time, us */
    uint16_t idle_in;                    /* ... the timed pieces inside them (searches that found nothing; a forward
                                          * work's call that stepped nothing) */
    uint16_t ends_n;                     /* the ends' walks (pl_gh_ends) */
    uint32_t ends_us;                    /* ... their time, us */
    uint16_t look_n;                     /* the waits' own look after each walk (pl_gf_could: the debug build's, in no
                                          * stage) */
    uint32_t look_us;                    /* ... its time, us */
    uint16_t probe32;                    /* 32 back-to-back timer reads' time, at the window's first look, us (a probe
                                          * pair's own cost, 1/32 of it: in every time above) */
    uint8_t probe_n;                     /* (1: measured this window) */
    uint16_t blocks;                     /* the blocks whose walk spent units */
    uint32_t units;                      /* ... the units spent */
    uint16_t units_most;                 /* the most spent in a block */
    uint16_t stop4;                      /* walks stopped by PL_RETURNS */
    uint16_t stopb;                      /* walks stopped by the budget */
    uint16_t held;                       /* walks the load guard held (pl_heavy; among those that spent nothing) */
    uint16_t wait_most;                  /* the longest wait: blocks from the first block the ghost could have begun (an
                                          * engine it may take there: a free one of the count, a held one's a tail's)
                                          * to its fade in */
    uint16_t way_long;                   /* the longest under way: blocks from its return's begin to its fade in (0: in
                                          * the same block), or, under way at a block's end, the least it will be */
    uint8_t n_most;                      /* the most come back in a block */
    uint8_t gn_most;                     /* the most ghosts at once */
    uint8_t way_most;                    /* the most returns under way at a block's end */
    uint8_t oldest_fl;                   /* the oldest note brought back: 1 held, 2 a key's, 4 into a tail's */
    uint32_t oldest;                     /* ... its age, blocks */
} pl_gf_t;
static pl_gf_t pl_gf;
static uint8_t pl_gf_mk, pl_gf_go;
static int32_t pl_gf_spent;              /* the units the block's walk spent (pl_returns, at its end) */
static uint8_t pl_gf_ins;                /* the timed pieces inside the block's walk so far (pl_gf_walk takes them) */
static uint16_t pl_gf_vt[PL_NV];         /* each voice's: a ghost's first block it could have begun (pl_gf_vcan's bit
                                          * set); once back, the block it came back in let go (held: 2^15 blocks ago),
                                          * the quiet rule's check (the low 16 bits of the block clock: 95 s) */
static uint64_t pl_gf_vcan;              /* the ghosts whose first block they could have begun is stamped */
static uint16_t pl_gf_begin[PL_NE];      /* each engine's return under way: its claim's block */
static uint16_t pl_gf_tail;              /* the engines whose return under way took a release tail's */
static uint64_t pl_gf_vmute;             /* the ghosts muted while ghosts: made by a mute, or seen muted since */
#define PL_GF(...) do { __VA_ARGS__; } while (0)
/* (the figures' functions, pl_gf_*, are the debug part's (PLAT_DBG: out of the slot, specs/debug.md#the-debug-part):
 * a call into them only while the part is in, plat.h's plat_dbg_in; without it nothing asks for the figures) */
#define PL_GFC(...) do { if (plat_dbg_in) { __VA_ARGS__; } } while (0)
#define PL_GF_T(t) uint32_t t = plat_us()
#else
#define PL_GF(...) ((void)0)
#define PL_GFC(...) ((void)0)
#define PL_GF_T(t)
#endif
static uint32_t pl_scope_w;
static int32_t pl_vbuf[PL_BLOCK];        /* an engine's block */
static juno_chorus_t pl_chorus0[2] PLAT_POOL;    /* Juno-106 chorus I, II (every voice of the mode: it is linear) */
static uint16_t pl_chorus_tail[2][2];    /* each bus's: frames each runs on after its last input */
static int32_t pl_jbus0[2][PL_BLOCK];    /* the Juno-106 buses: chorus I, II (the dry ones go into the mix) */
/* A half's blocks are made in turn up to their effects (pl_audio_a), then each block's effects and output stage, its
 * job (pl_c2_job: pl_audio_fx, pl_audio_c), run: core 2's as each block is handed over (specs/second-core.md#when);
 * on core 1 after the half's blocks are made, the effects taking them together where they can (fx_blocks: each
 * effect's code fetched once a half). Each block has its slot: its mix and sends, the music clock and the effects'
 * settings it had, its flags, SYNC PULSE, where it goes in the codec's half. Core 1 writes a slot while it makes its
 * block; the job reads and writes that slot alone, and core 1 takes it again only in the next half, once core 2 has
 * finished (specs/second-core.md#who-owns-what) */
#define PL_HALF FX_HALF_MOST             /* (a half's blocks: 256 frames) */
static int32_t pl_hmix[PL_HALF][2u * PL_BLOCK] PLAT_POOL;   /* each block's mix: stereo, 16-bit scale */
static int32_t pl_hsend[PL_HALF][3u * PL_BLOCK] PLAT_POOL;  /* each block's send buses: chorus, delay, reverb */
#define PL_MIX_BYTES sizeof pl_hmix[0]
#define PL_SEND_BYTES sizeof pl_hsend[0]
static int32_t *pl_mix = pl_hmix[0];     /* the block being made (core 1's; the job takes its slot's own): its mix */
static int32_t *pl_send = pl_hsend[0];   /* and its sends */
/* the keys heard DRY (SETTINGS' KEYS, specs/ui/screens/fx.md#the-keys-dry): their own mix a block's slot, added to the
 * slot's mix just before the output stage (pl_audio_c); their Juno-106 chorus lines of their own, so a patch's chorus
 * plays on dry */
static int32_t pl_hkmix[PL_HALF][2u * PL_BLOCK] PLAT_POOL;
static int32_t *pl_kmix = pl_hkmix[0];
static juno_chorus_t pl_kchorus[2] PLAT_POOL;
static uint16_t pl_kchorus_tail[2];
static int32_t pl_kjbus[2][PL_BLOCK];
static uint8_t pl_kjbus_used;
static fx_clock_t pl_hclk[PL_HALF];      /* each block's music clock, as its effects work with it */
static fx_set_t pl_hset[PL_HALF];        /* and their settings */
static struct {
    uint8_t fx;                          /* its effects: 0 none (CUT held: done), 1 the song's (at rest, or fx_block
                                          * with the sends if `sends`), 2 DJ's (fx_block with the sends) */
    uint8_t sends;                       /* SENDS routing: its sends go to them */
    uint8_t silent;                      /* (pl_silent) */
    uint8_t clean;                       /* (pl_mix_clean) */
    uint8_t keys;                        /* its keys' mix (pl_hkmix) holds the keys heard DRY: added, then cleared */
    uint8_t pulse_side;                  /* SYNC PULSE's side as its block was made (pl_pulse_side, read once) */
    int16_t pulse_at;                    /* SYNC PULSE: a click starts at this frame of it (-1 none) */
    uint16_t b;                          /* its first frame in the codec's half */
    uint8_t fxm;                         /* STATUS' EFFECTS measured in it (pl_fxm_on as it was made) */
    uint16_t fx_us;                      /* then its effects' time, us: DJ's mix (core 1's), its effects (the job's) */
} pl_hb[PL_HALF];
/* STATUS PERFORMANCE's EFFECTS (specs/ui/screens/status.md): measured only while player_fx_cost keeps asking: the
 * halves still to measure, then the effects' time and the halves measured, summed (the audio context's; core 1 adds
 * each half's blocks at the next half's start, once core 2 has finished them) */
static volatile uint8_t pl_fxm_on;
static volatile uint32_t pl_fxm_us, pl_fxm_halves;
static int16_t *pl_lr;                   /* the half being made, the codec's (none: player_out takes each block): core 1
                                          * sets it at the half's start, once core 2 has finished the half before */
static uint32_t pl_slot;                 /* the block being made: its slot (core 1's) */
/* a silent block (no voice rendered, nothing from the Juno-106 buses) with the effects at rest (fx_rest_block): the
 * mix and sends stay 0s through it, untouched (specs/ui/screens/fx.md#effects-at-rest) */
static uint8_t pl_silent;                /* this block's voices put nothing into the mix or the sends */
#define pl_mix_clean (pl_hb[pl_slot].clean)   /* the block being made: its slot's mix and sends are 0s since it was last
                                               * used (it was silent at rest) */
static uint8_t pl_jbus_used[2];          /* a voice put something on replay k's Juno-106 buses since they were cleared */
/* SYNC PULSE (specs/connections.md#clock): a click on one side of the analog out at every half beat of what plays,
 * the music mono on the other (VISUAL and USB audio keep the stereo mix) */
#define PL_PULSE_N 221u                  /* (5 ms at full scale) */
static volatile uint8_t pl_pulse_side;   /* 0 off, 1 left, 2 right (the main loop's; each block keeps it in its slot) */
static uint32_t pl_pulse_left;           /* frames of the click under way still to go (the output's: the job's) */
void player_sync_pulse(int side) { pl_pulse_side = (uint8_t)(side == 1 || side == 2 ? side : 0); }
static uint32_t pl_age, pl_steals;
static uint32_t pl_age_seen;             /* pl_age at the last block's voices: a note started since has no peak yet */
/* CUT (player_hush): the main loop's wish (a byte: never lost, unlike a request), its state here (set at a half's
 * start, so the same through the half), the blocks since it began (PL_HUSH_N: faded out, the rest emptied), the
 * output's gain (Q15, the job's), faded over PL_HUSH_N blocks. CUT's halves run their effects on core 1 alone (their
 * voice jobs go to core 2 all the same) */
#define PL_HUSH_N 8u
static volatile uint8_t pl_hush_want;
static uint8_t pl_hush, pl_hush_n;
#define PL_HUSHED (pl_hush && pl_hush_n >= PL_HUSH_N)   /* CUT held and faded out: no effect is worked on */
static int32_t pl_out_g = 32768;
static uint8_t pl_nv = PL_NV_START;      /* the voices notes may take: the limit in force */
static uint8_t pl_nv_set = PL_NV_START;  /* SETTINGS' VOICES: 16 is 12 while core 2 does not take the halves */
static uint32_t pl_tick_acc;             /* the Juno-106 firmware loop (juno_tick_q16 per block) */
static uint8_t pl_voices_now, pl_voices_max;
/* the voices as the screens show them (specs/ui/frame.md#the-header): the most at once over a short window (STATUS)
 * and over 5 of them (the header), each published as it ends, so a count that comes and goes stays readable */
#define PL_VW_SHORT 17u                  /* halves: 98.7 ms */
#define PL_VW_LONG 5u                    /* short windows: 493 ms */
static uint8_t pl_vw_cur, pl_vw_acc, pl_vw_short, pl_vw_long, pl_vw_n, pl_vw_k;
static uint32_t pl_block_at;            /* the block's first frame in the half (the host tests' clock; MIDI OUT's
                                          * notes go out as it is heard: player_block_frame) */
uint32_t player_block_frame(void) { return pl_block_at; }
static volatile uint32_t pl_eng_us[4], pl_eng_blocks[4], pl_blocks;   /* what the sound costs (player_costs) */

/* what plays: the transport */
static uint8_t pl_what = PL_NONE;        /* what plays or played last */
static uint8_t pl_lcue, pl_lcue_back;    /* the loops held for the keys (player_cue_loops), and what pl_what was */
static struct { uint16_t tempo; uint8_t ticks, rpb, swing; } pl_lt;   /* the pattern loop's own timing (ticks 0: its
                                                                       * song's): player_play_pattern_at */

/* A replay: what plays on one set of 16 tracks, its song, its place, its transport. There are two: the song's
 * (and the pattern loop's; DJ's main deck), tracks 0-15, and LOOPS' (DJ's other deck), tracks 16-31, so the
 * decks play together and the loops have tracks of their own. pl_cur is the one being worked on; the code
 * reads its fields by the names below (pl_state ...). A voice's track (who) counts 0-31. */
typedef struct {
    uint8_t state, step_after;           /* PS_*; a chase that ends stepped (a step from paused) */
    uint8_t song;                        /* the song (PL_SONG), or the current song for the pattern loop */
    uint8_t loop_pat;                    /* the pattern loop's pattern (PL_LOOP) */
    uint8_t kept_pos, kept_row;          /* where it goes on from (paused) */
    uint8_t go_pos, go_row;              /* PS_CHASE: where it starts */
    uint8_t ended;                       /* the song stopped at its end */
    rec_song_t sd;                       /* the song (its record) */
    uint8_t sd_ok;
    uint8_t order1;                      /* the pattern loop's order: the pattern */
    uint16_t len;                        /* positions in the order played */
    const uint8_t *order;
    struct replay *rp;                   /* the song through IBXM's replay */
    struct module *mod;                  /* its module (the order played, its patterns' rows and tracks) */
    int rp_ended;                        /* the replay's count of the song's ends */
    uint32_t clock;                      /* frames into the current tick, Q16 */
    uint32_t tick_q16;                   /* the current tick's frames, Q16 (TEMPO, SWING) */
    int32_t gvol;                        /* the global volume (G, H) */
    uint32_t speed, tempo;
    uint8_t chasing;                     /* the chase runs: the rows' commands, no notes */
    int32_t skip_to;                     /* a skip queued for the row's end */
    int skip_rc;
    uint16_t restart;                    /* the skip landed: a clean start at position restart - 1 */
    uint32_t rows_seen;                  /* row starts since the start (the music clock) */
    uint32_t cap_beat, cap_frac;         /* the next row's start (playing: the clock stays under it) */
    uint32_t pu_rows;                    /* rows the punch-in a command started stays on */
    int32_t duck_env;                    /* DUCK: the source's level, Q15 */
    rec_pat_t *gp;                       /* the pattern the replay reads: its tracks' cursors, the row's cells
                                          * (shared by both while one plays; DJ's second deck has its own) */
    int32_t gp_num;
    rec_cur_t *gp_cur;
    rec_cell_t *cells;
    const pl_source_t *src;              /* another source of what plays (LOOPS), or none: the store */
    uint32_t mute;                       /* the muted tracks */
    uint32_t tscale;                     /* DJ: the tempo as a share of the song's, Q16 */
    uint16_t bpm_fix;                    /* DJ: a synced deck's tempo, BPM x 10, its song's own overridden (0 none) */
    int32_t key64;                       /* DJ: KEY, the deck's notes moved, 1/64 semitones */
    fx_clock_t clk;                      /* fx_clk while the other replay is worked on */
    pl_chan_t *ch;                       /* its 16 tracks */
    uint8_t handmix[PL_TRACKS][RM_N];    /* its song's mixer as its tracks last took it (a MIXER edit: what differs) */
    uint8_t k;                           /* 0, 1: its memory (its tracks from 16 k, its IBXM arena, its mix): it goes
                                          * with the replay when DJ's SWAP exchanges the two (its place in pl_ctxs is
                                          * its side: 0 the main) */
    uint8_t dj;                          /* a DJ deck: its song's own effects run on its sound alone */
    uint8_t arm, arm_chased;             /* DJ: a start ends armed (PS_ARMED); it got there by a chase */
    uint8_t build;                       /* PS_BUILD: its next step (1 the replay's seek, 2 the rest of its start) */
    uint8_t build_rp;                    /* ... it had a replay when it began: its song's own effects run on meanwhile,
                                          * as they would have till the start (a deck just loaded has none: still) */
    uint32_t build_at;                   /* ... the half its last step was taken in (pl_halves) */
    uint8_t ext_lock;                    /* SYNC EXTERNAL: it keeps its place on the clock (pl_ext_follow) */
    uint8_t duck;                        /* DUCK's source this block (pl_levels): its track + 1 (0 none; 17 the keys) */
    uint32_t ext_own;                    /* ... its place in the clock's clocks, Q8 (the ticks played) */
    int32_t ext_corr;                    /* ... its ticks shorter by this share, Q16 (longer: negative) */
} pl_ctx_t;
static pl_ctx_t pl_ctxs[2];
static pl_ctx_t *pl_cur = &pl_ctxs[0];
#define pl_state (pl_cur->state)
#define pl_step_after (pl_cur->step_after)
#define pl_song (pl_cur->song)
#define pl_loop_pat (pl_cur->loop_pat)
#define pl_kept_pos (pl_cur->kept_pos)
#define pl_kept_row (pl_cur->kept_row)
#define pl_go_pos (pl_cur->go_pos)
#define pl_go_row (pl_cur->go_row)
#define pl_ended (pl_cur->ended)
#define pl_sd (pl_cur->sd)
#define pl_sd_ok (pl_cur->sd_ok)
#define pl_handmix (pl_cur->handmix)
#define pl_order1 (pl_cur->order1)
#define pl_len (pl_cur->len)
#define pl_order (pl_cur->order)
#define pl_rp (pl_cur->rp)
#define pl_mod (pl_cur->mod)
#define pl_rp_ended (pl_cur->rp_ended)
#define pl_clock (pl_cur->clock)
#define pl_tick_q16 (pl_cur->tick_q16)
#define pl_gvol (pl_cur->gvol)
#define pl_speed (pl_cur->speed)
#define pl_tempo (pl_cur->tempo)
#define pl_chasing (pl_cur->chasing)
#define pl_skip_to (pl_cur->skip_to)
#define pl_skip_rc (pl_cur->skip_rc)
#define pl_rows_seen (pl_cur->rows_seen)
#define pl_cap_beat (pl_cur->cap_beat)
#define pl_cap_frac (pl_cur->cap_frac)
#define pl_pu_rows (pl_cur->pu_rows)
#define pl_duck_env (pl_cur->duck_env)
#define pl_gp (*pl_cur->gp)
#define pl_gp_num (pl_cur->gp_num)
#define pl_gp_cur (pl_cur->gp_cur)
#define pl_cells (pl_cur->cells)
static rec_pat_t pl_gp0;
static rec_cur_t pl_gp_cur0[PL_NCH];
static rec_cell_t pl_cells0[PL_NCH];
static uint8_t pl_swapped;               /* DJ's SWAP: pl_ctxs[0] is memory 1's replay (pl_dj_swap) */
#define PL_MCTX(m) (&pl_ctxs[((m) & 1u) ^ pl_swapped])   /* memory m's replay (a voice's: who >> 4) */
#define PL_SIDE ((uint32_t)(pl_cur != &pl_ctxs[0]))     /* the current replay's side: 0 the main (DJ's left) */
#define PL_CH(who) (PL_MCTX((who) >> 4)->ch[(who) & 15u])   /* a voice's track (who 0-31) */
#define pl_src (pl_cur->src)
#define pl_mute (pl_cur->mute)
#define pl_tscale (pl_cur->tscale)
#define pl_ch (pl_cur->ch)
#define pl_tbase (16u * pl_cur->k)       /* its first track among the 32 */
/* work on replay k from here (the music clock goes with it); called ~30 times a half: one copy of its code, not one
 * a call (inlined, its copies cost the FM-1 ~10 more code lines walked a half) */
static __attribute__((noinline)) void pl_use(uint32_t k)
{
    if (pl_cur == &pl_ctxs[k & 1u])
        return;
    pl_cur->clk = fx_clk;
    pl_cur = &pl_ctxs[k & 1u];
    fx_clk = pl_cur->clk;
}
static void pl_ctx_init(uint32_t k)
{
    pl_ctx_t *c = &pl_ctxs[k];
    memset(c, 0, sizeof *c);
    c->state = PS_IDLE;
    c->song = 0xFF;                      /* (none held: player_cue, a start) */
    c->tick_q16 = 882u << 16;
    c->gvol = 64;
    c->speed = 6;
    c->tempo = 125;
    c->skip_to = -1;
    c->gp_num = -1;
    c->tscale = 65536u;
    c->clk = fx_clk;
    c->ch = pl_chs;
    c->gp = &pl_gp0;
    c->gp_cur = pl_gp_cur0;
    c->cells = pl_cells0;
    c->k = (uint8_t)k;
}

/* ---- DJ's decks: the mix as the main loop set it (the mailbox), and the audio context's own ---- */
static player_dj_t pl_djm;               /* the mix's settings, as taken at this half's start */
static player_dj_t pl_djm_in;            /* the main loop's latest; its sequence odd while it is written */
static volatile uint32_t pl_djm_seq;
static uint32_t pl_djm_seen;
static uint8_t pl_dj_gen;                /* the stand's count of SWAPs as last made here (player_dj_swap) */
static PLAT_COLD void pl_swap_bytes(void *a, void *b, uint32_t n)   /* (in place: nothing of their size on the stack) */
{
    uint8_t *p = (uint8_t *)a, *q = (uint8_t *)b, t;
    while (n--) {
        t = *p;
        *p++ = *q;
        *q++ = t;
    }
}
#define PL_SWAP2(a) pl_swap_bytes(&(a)[0], &(a)[1], sizeof (a)[0])
/* the mix for the decks the other way round (a SWAP: as the stand, swapped, sends it) */
static void pl_djm_mirror(player_dj_t *m)
{
    m->xf = (uint8_t)(32u - m->xf);
    PL_SWAP2(m->vol);
    PL_SWAP2(m->filt);
    PL_SWAP2(m->filt_on);
    PL_SWAP2(m->filt_slide);
    PL_SWAP2(m->key);
    pl_swap_bytes(&m->lfo[PL_LFO_FILT_L], &m->lfo[PL_LFO_FILT_R], sizeof m->lfo[0]);
    m->lfo[PL_LFO_FADER].rev ^= 1u;      /* (its swing mirrored with it) */
}
typedef struct {                         /* an LFO swinging (as the playground's lfoRun) */
    uint8_t live;                        /* swinging, or fading out once switched off */
    uint8_t gen, shape, wait;            /* the start it is; its shape; waiting for the lead deck's next row */
    uint32_t ph, cyc;                    /* its phase (2^32 a cycle), its cycles */
    int32_t g;                           /* its swing's share, Q15: 1 on, fading out over 0.2 s once off */
    int32_t from, to;                    /* where it swings, in its thing's units, Q8 */
    uint32_t inc;                        /* its phase a block */
    int32_t r0, r1;                      /* RANDOM's places, Q16 */
    int32_t v;                           /* what comes out, smoothed over ~15 ms, Q8 */
    uint8_t has_v;
} pl_lfo_st_t;
typedef struct {                         /* a deck's stop (PLAY's pads 5-8), held */
    uint8_t kind;                        /* PL_STOP_* (NONE: no stop) */
    uint8_t held, stay;                  /* its pad down; let go, it stays stopped */
    uint8_t stood;                       /* it has stopped: silent, its place counting on */
    uint8_t beat_wait;                   /* ECHO / REVERB OUT: stopping on the next beat */
    uint8_t last_row;                    /* (the row it last saw: a new one on a beat is the beat) */
    uint8_t pos, row;                    /* where it was pressed */
    uint32_t frames;                     /* frames since the press (its place counts on from there) */
    uint32_t row_frames;                 /* a row's frames then */
    uint32_t back;                       /* BACKSPIN: frames to its next row back, Q8 */
    uint32_t spin;                       /* BRAKE / BACKSPIN let go: frames of spinning up left */
} pl_stop_t;
typedef struct {                         /* a deck's loop (LOOPS' pads) */
    uint8_t kind;                        /* PL_DLOOP_* */
    uint8_t pos, row;                    /* where it starts */
    uint16_t rows, n;                    /* its rows; rows into it */
    uint8_t roll;                        /* a ROLL (held: let go, the deck plays on from where it is in the loop) */
} pl_dloop_t;
typedef struct {
    uint8_t on;                          /* the decks are what plays */
    const uint8_t *setup;                /* DJ's FX setup (the shared effects) */
    fx_strip_t strip[2];                 /* each deck's song's own effects */
    fx_djf_t f_dry[2], f_snd[2][3];      /* each deck's DJ FILTER: on its sound, on each send stream */
    int32_t g_last[2];                   /* each deck's VOLUME x the crossfader at the last block's end, Q12 */
    int32_t sgain[2];                    /* a stop's gain on each deck's voices, Q12 */
    int32_t sbend[2];                    /* a stop's bend on them, 1/64 semitones */
    int32_t pbend[2];                    /* the bend last given them (KEY + the stop's) */
    int32_t xf8;                         /* the crossfader now (its LFO's), 0-32 << 8 */
    int32_t plain8[2], plain_v[2];       /* each filter as its knob and key have it (a slide in it), and glided, Q8 */
    int32_t heard[2];                    /* each filter's LFO heard (its key has it on), glided, Q15 */
    int32_t cut8[2], prev8[2];           /* each DJ FILTER as heard now; its LFO's swing (the preview), Q8 */
    uint8_t sliding[2];                  /* a slide under way */
    int32_t sl_from[2];                  /* from where, Q8 */
    uint32_t sl_n[2];                    /* blocks since */
    int32_t mix8;                        /* the FX LFO's MIX now (% Q8); -1 none */
    int8_t mix_fx;                       /* the effect it swings now (0 REVERB, 1 DELAY, 2 CHORUS); -1 none */
    uint8_t mix_sent;                    /* the MIX last given the effect, % */
    pl_lfo_st_t lfo[PL_NLFO];
    pl_stop_t stop[2];
    pl_dloop_t loop[2];
    uint32_t hand_q16[2];                /* HOLD's hand: a stepped row's ticks at its speed, frames Q16 ... */
    uint8_t hand_n[2];                   /* ... for this many more */
    uint32_t ring[2];                    /* ECHO OUT's and REVERB OUT's rings: frames left (the effect on for them) */
    uint8_t ring_fx[2];                  /* which: 1 the DELAY, 2 the REVERB */
    uint8_t arm_bar;                     /* bit d: deck d armed, waiting for the other's bar line */
    uint8_t row_now[2], bar_now[2];      /* deck d started a row, a bar in this block */
    /* what waits for a deck's next bar line or beat played into (player_deck_load_at, player_deck_jump_at; pl_dj_row
     * lands it, pl_dj_landing): a LOAD, its song and tempo; a JUMP (1) or MOVE (2) and where to (| 4: a REPEAT's bars
     * go along on their grid); the landings so far (the main loop's sign that one came); KEY 0 from a LOAD's landing
     * till the main loop's mix has it so */
    uint8_t ld_on[2], ld_song[2], jp_kind[2], jp_pos[2], jp_row[2], loads[2], jumps[2], key0[2];
    uint16_t ld_fix[2];
    uint32_t ld_share[2];
    /* the LFOs are worked out for a half's blocks at once, in its first (pl_dj_lfos: their code fetched once, not
     * once a block between the voices'), each block then taking its own (pl_dj_lfo_block) */
#define PL_LFO_STEPS 4u                  /* (a half's blocks: 256 frames) */
    uint8_t row_seen[2];                 /* deck d started a row since the LFOs were last worked out */
    uint8_t row_ago[2];                  /* the blocks since the first of those rows (0: this block) */
    uint8_t lfo_j, lfo_n;                /* the next block's step of those worked out, and how many there are */
    uint32_t lfo_at;                     /* the half they were last worked out in (pl_halves) */
    int32_t lfo_xf[PL_LFO_STEPS];        /* each step's crossfader, Q8 */
    int32_t lfo_cut[2][PL_LFO_STEPS];    /* each step's DJ FILTERs as heard, Q8 */
    int16_t lfo_mix[PL_LFO_STEPS];       /* each step's MIX for the FX LFO's effect, %; -1 none */
    uint8_t lfo_mixk[PL_LFO_STEPS];      /* (that MIX's FX command) */
} pl_djs_t;
/* DJ's own memory: DJ's state above, and the second deck's own (its 16 tracks, the pattern its replay reads, its
 * Juno-106 chorus and buses, its mix and sends; its IBXM arena after this), lent by the store from the ROM
 * cache's part while DJ plays (player_dj_mem; specs/files/ram.md). Without it there is no DJ, and the second
 * replay (the loops, while nothing else plays) shares the first's tracks, pattern, arena and buses */
typedef struct {
    pl_djs_t dj;
    pl_chan_t ch[PL_NCH];
    rec_pat_t gp;
    rec_cur_t gp_cur[PL_NCH];
    rec_cell_t cells[PL_NCH];
    juno_chorus_t chorus[2];
    int32_t jbus[2][PL_BLOCK];
    int32_t mix[2u * PL_BLOCK];
    int32_t send[3u * PL_BLOCK];
} pl_d2_t;
static pl_d2_t *pl_d2;
#define pl_dj (pl_d2->dj)                /* (only while DJ plays: PL_DJ_ON) */
#define PL_DJ_ON PL_RARE(pl_d2 && pl_d2->dj.on)   /* (DJ's code out of the other halves' way) */
#define PL_CHORUS(k) ((k) ? pl_d2->chorus : pl_chorus0)
#define PL_JBUS(k) ((k) ? pl_d2->jbus : pl_jbus0)
#define pl_mix1 (pl_d2->mix)
#define pl_send1 (pl_d2->send)
static int8_t pl_alloc_k = -1;           /* who asks for a voice: a replay (0, 1), the keys -1 */
static int pl_dj_row(const struct ibxm_fm1_state *st);
static PLAT_COLD void pl_dj_swap(void);
static uint32_t pl_rows_of(uint32_t pos);
static uint8_t pl_onward;                /* (pl_clock_block's ticks: rows reached by playing on, where what waits for a
                                          * deck's bar line or beat lands; never a jump's, a chase's or BACKSPIN's) */
static uint8_t pl_dj_counting;           /* (pl_dj_land's run through the rows a stop passed: a loop set goes round) */
#define PL_LAND 0x8000u                  /* pl_cur->restart: what waited lands (pl_dj_landing): | 1 a LOAD, | 2 a jump */
static PLAT_COLD void pl_dj_landing(uint32_t how);

/* requests (main loop -> audio) and the snapshot (audio -> main loop) */
enum { RQ_SONG, RQ_PATTERN, RQ_PAUSE, RQ_CONTINUE, RQ_TO_START, RQ_STOP, RQ_SKIP, RQ_CUT, RQ_MUTES, RQ_VOICES,
       RQ_SONG_CHANGED, RQ_STORE, RQ_KEY_ON, RQ_KEY_OFF, RQ_KEYS_OFF, RQ_KEY_PRESS, RQ_PUNCH, RQ_FX_CMD, RQ_FX_RELOAD, RQ_BYPASS,
       RQ_SOURCE, RQ_SRC_CHANGED, RQ_CLICK, RQ_STEP, RQ_ARP, RQ_ARP_CLEAR, RQ_ARP_START,
       RQ_ARP_INST /* the arpeggio's instrument */, RQ_KEY_BEND /* MIDI's pitch bend */,
       RQ_TEMPO_SHARE /* PLAYBACK's speed */, RQ_SONG_VOLUME /* ... and its volume */, RQ_END_MODE /* SONGS' play mode */,
       RQ_FX_MINE /* the FX page's effect under the cursor */, RQ_EDITING /* what the screen edits */,
       RQ_CUE /* nothing played yet: the keys' song held */, RQ_CUE_LOOPS /* LOOPS shown, nothing playing: the loops */,
       RQ_UNLOAD /* SONGS' UNLOAD SONG */, RQ_TAKE_CELL /* the EDITOR's take: a cell heard at its key */,
       RQ_LP_NOTE, RQ_LP_MUTES, RQ_LP_PREVIEW, RQ_LP_ALONE, RQ_LP_KEEP, RQ_LP_REST /* LOOPS' lanes */,
       RQ_LP_STAGE, RQ_LP_HOLD, RQ_LP_JUMP, RQ_LP_SEND /* LOOPS' stage, its lanes held, a jump, REC's hand-over */,
       RQ_HEAR /* LOOPS' pattern recorder's note heard */,
       /* (from RQ_DECK_LOAD on: DJ's decks, but the two after them, taken first) */
       RQ_DJ, RQ_DECK_LOAD, RQ_DECK_PLAY, RQ_DECK_ARM, RQ_DECK_PLACE, RQ_DECK_TEMPO, RQ_DECK_MUTES,
       RQ_DECK_STOP, RQ_DECK_LOOP, RQ_DJ_SWAP, RQ_DECK_HAND, RQ_DECK_LAND /* DJ's decks */, RQ_DJ_MEM,
       RQ_COUNT /* the count-in */ };
#define PL_SECOND(w) ((w) == PL_LOOPS || (w) == PL_PREVIEW)   /* what plays on the second replay (a source) */
static uint32_t pl_halves;
/* VISUAL's: the output's last frames (a ring, the job's), each track's peak since the main loop last read it */
#define PL_MASTER 128u                   /* (whole blocks: a block written never wraps) */
#if PL_MASTER % 64u
#error "PL_MASTER: whole blocks of PL_BLOCK"
#endif
static int16_t pl_master[2u * PL_MASTER] PLAT_POOL;
uint32_t player_ram(void)
{
    return (uint32_t)(sizeof pl_v + sizeof pl_e + sizeof pl_scope + sizeof pl_gl + sizeof pl_fd + sizeof pl_chorus0 +
                      sizeof pl_hmix + sizeof pl_hsend + sizeof pl_hkmix + sizeof pl_kchorus + sizeof pl_master);
}
static volatile uint32_t pl_master_w;
static volatile uint16_t pl_tpeak[2u * PL_TRACKS];
typedef struct {
    uint8_t type, a, b, c, d;
    const void *ptr;
} pl_rq_t;
static pl_rq_t pl_rq[PL_RQ];
static volatile uint32_t pl_rq_w, pl_rq_r;
/* the count-in (specs/ui/transport.md#count-in): bars of 4 beats, each a click of its own (BEEP at 60 %, the bar's
 * first higher), timed by the audio a block at a time; what starts after it (the EDITOR's take: RQ_PATTERN, the
 * loops: RQ_SOURCE) is posted after player_count_in and held here till the last beat is over, so it starts on the
 * beat */
static struct {
    uint8_t on, beats, beat, has_def;    /* counting; its beats, those clicked; a start held */
    int32_t left;                        /* frames to the next beat */
    uint32_t fpb;                        /* frames a beat */
    pl_rq_t def;                         /* the start held */
} pl_cnt;
/* the queue's last PL_RQ_KEEP slots are for what must never be lost; past them those are counted (the main loop
 * counts, the audio context takes the counts): the requests without values, and each note's key-off as a bit
 * toggled. MIDI's pitch bends are not queued: the latest is taken at a half's start */
#define PL_RQ_KEEP 6u
static const uint8_t PL_LATE[5] = {RQ_PAUSE, RQ_STOP, RQ_CUT, RQ_STORE, RQ_KEYS_OFF};
static volatile uint8_t pl_late_req[5];
static uint8_t pl_late_seen[5];
static volatile uint32_t pl_koff_req[4];
static uint32_t pl_koff_ack[4];
static volatile int16_t pl_bend_req;
static volatile uint32_t pl_bend_seq;
static uint32_t pl_bend_seen;
static player_state_t pl_snap;
static volatile uint32_t pl_snap_seq;
static pl_voice_info_t pl_vsnap[PL_NE];  /* (an entry an engine) */

/* ---- instruments: a cartridge's record, cached by number ---- */
#define PL_NCART 8u
static struct {
    uint8_t num, valid;
    uint32_t age;
    rec_cart_t c;
} pl_carts[PL_NCART];
static uint32_t pl_cart_age;

static PLAT_COLD const rec_cart_t *pl_cart(uint8_t num)
{
    uint32_t i, old = 0;
    for (i = 0; i < PL_NCART; i++)
        if (pl_carts[i].valid && pl_carts[i].num == num) {
            pl_carts[i].age = ++pl_cart_age;
            return pl_carts[i].c.kind ? &pl_carts[i].c : 0;
        }
    for (i = 1; i < PL_NCART; i++)
        if (!pl_carts[i].valid || (pl_carts[old].valid && pl_carts[i].age < pl_carts[old].age))
            old = i;
    pl_carts[old].num = num;
    pl_carts[old].valid = 1;
    pl_carts[old].age = ++pl_cart_age;
    if (rec_cart(num, &pl_carts[old].c)) {
        pl_carts[old].valid = 0;         /* (not kept: a cartridge in ROM not yet in the ROM cache comes later) */
        return 0;
    }
    return pl_carts[old].c.kind ? &pl_carts[old].c : 0;
}

static void pl_fpat_forget(void);

static PLAT_COLD void pl_carts_forget(void)
{
    uint32_t i;
    for (i = 0; i < PL_NCART; i++)
        pl_carts[i].valid = 0;
    pl_gp_num = -1;
    pl_fpat_forget();
}

/* THE SAMPLES list's sample on the keys (player_keys_sample): a sample instrument's bytes, named PL_KEYS_SAMPLE_*; two
 * places, the main loop writing the one the audio context does not read, then turning to it (pl_ksamp the one read) */
static uint8_t pl_ksamp2[2][PL_KEYS_SAMPLE_BYTES];
static const uint8_t *volatile pl_ksamp_at;
#define PL_IS_KSAMP(in) ((in).cart == PL_KEYS_SAMPLE_CART && (in).slot == PL_KEYS_SAMPLE_SLOT)

/* a cartridge kind's engine */
static inline uint32_t pl_kind_engine(uint32_t kind)
{
    return kind == REC_DX7 ? EN_DX7 : kind == REC_JUNO ? EN_JUNO : kind == REC_TB303 ? EN_TB
         : kind == REC_SAMPLER ? EN_SAMP : kind == REC_CHIP ? EN_CHIP : EN_FUS;
}

/* an instrument's engine and its slot's bytes (EN_NONE: none there) */
static PLAT_COLD uint32_t pl_engine_at(pl_inst_t in, const uint8_t **slot, uint8_t *buf)   /* (buf: REC_SLOT_BUF bytes) */
{
    if (PL_RARE(PL_IS_KSAMP(in))) {
        const uint8_t *k = pl_ksamp_at;
        if (slot)
            *slot = k;
        return k ? EN_SAMP : EN_NONE;
    }
    const rec_cart_t *c = pl_cart(in.cart);
    const uint8_t *s = c ? rec_slot(c, in.slot, buf) : 0;
    if (slot)
        *slot = s;
    return s ? pl_kind_engine(c->kind) : EN_NONE;
}

static PLAT_COLD uint32_t pl_engine(pl_inst_t in)       /* (its engine only: a built-in's slot not unpacked) */
{
    uint8_t sb[REC_SLOT_BUF];
    if (PL_RARE(PL_IS_KSAMP(in)))
        return pl_ksamp_at ? EN_SAMP : EN_NONE;
    const rec_cart_t *c = pl_cart(in.cart);
    return c && rec_slot_is(c, in.slot, sb) ? pl_kind_engine(c->kind) : EN_NONE;
}

static int32_t pl_level_q12(pl_inst_t in)    /* its LEVEL as a gain, Q12 (a built-in's slot not unpacked) */
{
    uint8_t sb[REC_SLOT_BUF];
    int8_t lv;
    if (PL_RARE(PL_IS_KSAMP(in))) {
        const uint8_t *k = pl_ksamp_at;
        return k ? (int32_t)(LEVEL_Q16[(int32_t)rec_level(REC_SAMPLER, k) + 128] >> 4) : 4096;
    }
    const rec_cart_t *c = pl_cart(in.cart);
    return c && rec_slot_level(c, in.slot, sb, &lv) ? (int32_t)(LEVEL_Q16[(int32_t)lv + 128] >> 4) : 4096;
}

/* a sample instrument as the sampler plays it: its sample found by number (rec_sample: the record in place, its entry
 * and its audio); 0 if that sample is not there, or is read as missing (its entry and audio differ): the note then
 * plays nothing, as an empty slot's (specs/files/instruments.md#samples) */
static int pl_sample_of(pl_inst_t in, samp_t *s, uint8_t *volume)
{
    const uint8_t *slot;
    uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
    rec_sinst_t si;
    rec_sample_t sa;
    if (pl_engine_at(in, &slot, sb) != EN_SAMP)  /* (THE SAMPLES list's on the keys too) */
        return 0;
    rec_sampler_inst(slot, &si);
    if (volume)
        *volume = si.volume > 64u ? 64u : si.volume;
    if (rec_sample(si.sample, &sa))
        return 0;
    s->rec = sa.audio;
    s->rec_len = sa.audio_len;
    s->length = (int32_t)sa.length;
    s->rate = sa.rate ? sa.rate : 44100u;
    s->start = (int32_t)si.start;
    s->end = (int32_t)(si.end ? si.end : sa.length);
    s->loop_start = (int32_t)si.loop_start;
    s->loop_end = (int32_t)si.loop_end;
    s->loop = si.loop;
    s->base = si.base;
    s->tune = (int16_t)((int32_t)si.tune - 128);
    memcpy(s->env, si.env, 8);
    return 1;
}

/* ---- an instrument's parameters (0x40-0x7F: specs/files/commands.md) ---- */
/* a DX7 parameter's byte in the 156 (OP6 first), and its top; -1 none */
static int32_t pl_dx7_at(uint32_t code, uint32_t *top)
{
    static const uint8_t OP[8] = {16, 18, 19, 20, 0, 1, 2, 3}, OPTOP[8] = {99, 31, 99, 14, 99, 99, 99, 99};
    static const uint8_t GL[11] = {134, 135, 136, 144, 137, 138, 139, 140, 142, 141, 143};
    static const uint8_t GLTOP[11] = {31, 7, 1, 48, 99, 99, 99, 99, 5, 1, 7};
    if (code >= 0x40u && code < 0x70u) {
        *top = OPTOP[(code - 0x40u) & 7u];
        return (int32_t)((5u - (code - 0x40u) / 8u) * 21u + OP[(code - 0x40u) & 7u]);
    }
    if (code >= 0x70u && code < 0x7Bu) {
        *top = GLTOP[code - 0x70u];
        return GL[code - 0x70u];
    }
    return -1;
}

/* a Juno-106 parameter into a patch's 18 bytes: the sliders, then the switches' bits */
static void pl_juno_par(uint8_t *p, uint32_t code, uint32_t v)
{
    if (code >= 0x40u && code < 0x50u) {
        p[code - 0x40u] = (uint8_t)(v > 127u ? 127u : v);
        return;
    }
    switch (code) {
    case 0x50: p[16] = (uint8_t)((p[16] & ~7u) | (v == 0u ? 1u : v == 1u ? 2u : 4u)); break;   /* RANGE */
    case 0x51: p[16] = (uint8_t)(v ? p[16] | 8u : p[16] & ~8u); break;                          /* PULSE */
    case 0x52: p[16] = (uint8_t)(v ? p[16] | 16u : p[16] & ~16u); break;                        /* SAW */
    case 0x53: p[16] = (uint8_t)((p[16] & ~0x60u) | (v == 0u ? 0x20u : v == 1u ? 0x40u : 0u)); break;   /* CHORUS */
    case 0x54: p[17] = (uint8_t)(v ? p[17] | 1u : p[17] & ~1u); break;                          /* PWM: MAN */
    case 0x55: p[17] = (uint8_t)(v ? p[17] | 2u : p[17] & ~2u); break;                          /* ENV - */
    case 0x56: p[17] = (uint8_t)(v ? p[17] | 4u : p[17] & ~4u); break;                          /* VCA: GATE */
    case 0x57: p[17] = (uint8_t)((p[17] & ~0x18u) | ((3u - (v > 3u ? 3u : v)) << 3)); break;     /* HPF */
    default: break;
    }
}

/* a sample's position parameter (START, END, the loop's): the value x 1/256 of its length; 255 its end */
static int32_t pl_samp_pos(const samp_t *s, uint32_t v)
{
    return v >= 255u ? s->length : (int32_t)(((uint32_t)s->length >> 8) * v + (((uint32_t)s->length & 255u) * v >> 8));
}

/* a TUNE command's value (1/128 semitones, 0x80 none) as the voice's pitch offset (1/64): the TUNE it sets in place of
 * the instrument's (inst, 1/128 from none; commands.md: a command sets its value), which the engine's pitch carries
 * already (samp_step: its half), so the two halves apart, as each is taken */
static PLAT_COLD int16_t pl_tune_cmd(uint32_t val, int32_t inst) { return (int16_t)(((int32_t)val - 128) / 2 - inst / 2); }
/* the instrument's TUNE (1/128 from none) of sampler note v's instrument as it stands */
static PLAT_COLD int32_t pl_tune_inst(const pl_voice_t *v)
{
    const uint8_t *slot;
    uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
    return pl_engine_at(v->inst, &slot, sb) == EN_SAMP && slot ? rec_sampler_tune(slot) : 0;
}
/* a sampler's parameter on an instrument's copy (END, LOOP, the loop's points, the envelope; TUNE and START are the
 * note's), as a sounding voice's copy takes it */
static PLAT_COLD void pl_samp_par(samp_t *s, uint32_t code, uint32_t val)
{
    if (code == 0x41u) {                 /* END */
        int32_t e = pl_samp_pos(s, val);
        s->end = e < 1 ? 1 : e;
    } else if (code == 0x42u) {          /* LOOP */
        s->loop = (uint8_t)(val > 2u ? 2u : val);
    } else if (code == 0x43u) {
        s->loop_start = pl_samp_pos(s, val);
    } else if (code == 0x44u) {
        s->loop_end = pl_samp_pos(s, val);
    } else if (code >= 0x48u && code < 0x50u) {   /* the envelope */
        s->env[code - 0x48u] = (uint8_t)(val > 99u ? 99u : val);
    }
}
/* 1: a sampler's copy s has room for its loop (LOOP END, or END when it comes first, past LOOP START + 1: as a note's
 * start asks; else its place would run away) */
static int pl_samp_room(const samp_t *s)
{
    int32_t le = s->loop_end > s->end ? s->end : s->loop_end;
    return le > s->loop_start + 1 && s->loop_start >= 0;
}
/* 1: a sampler note loops no more after parameter `code` turned its copy s: LOOP OFF, or the loop's points with no room
 * left */
static int pl_samp_unloop(const samp_t *s, uint32_t code)
{
    if (code == 0x42u)
        return s->loop == SAMP_LOOP_OFF;
    if (code == 0x41u || code == 0x43u || code == 0x44u)
        return !pl_samp_room(s);
    return 0;
}

/* a parameter command kept in a voice's list (all but a Juno-106's, whose patch copy holds them): turned again, its
 * value; else added, the oldest going when the list is full (as a track's) */
static PLAT_COLD void pl_par_put(pl_voice_t *v, uint32_t code, uint32_t val)
{
    uint32_t i, n = v->p.par.n;
    for (i = 0; i < n && v->p.par.pc[i] != code; i++)
        ;
    if (i == n) {
        if (n < PL_NPAR) {
            v->p.par.n = (uint8_t)(n + 1u);
        } else {
            for (i = 1; i < PL_NPAR; i++) {
                v->p.par.pc[i - 1u] = v->p.par.pc[i];
                v->p.par.pv[i - 1u] = v->p.par.pv[i];
            }
            i = PL_NPAR - 1u;
        }
        v->p.par.pc[i] = (uint8_t)code;
    }
    v->p.par.pv[i] = (uint8_t)val;
}

static PLAT_COLD void pl_gh_samp_par(pl_voice_t *v, uint32_t code, uint32_t val);
static PLAT_COLD uint32_t pl_back_stop(pl_voice_t *v);
/* a parameter turned on a note, as turning the knob would (a sample's START: from the next note): on its engine while it
 * has one, and in its voice (a Juno-106's patch copy, the others' list), which a start from the voice takes (a ghost's
 * return, a start waiting for a fade); a sampler's without an engine moves its place and its end (pl_gh_samp_par). A
 * ghost's return under way starts again (its note started with the commands it had) */
static PLAT_COLD void pl_param_live(pl_voice_t *v, uint32_t code, uint32_t val)
{
    pl_eng_t *eng;
    uint32_t top;
    int32_t at;
    if (PL_RARE(v->gh == GH_BACK)) {
        PL_GF(pl_gf.gave[GG_CMD]++);
        pl_back_stop(v);
    }
    if (v->engine == EN_JUNO) {
        pl_juno_par(v->p.jp, code, val);
        if (v->place != PL_NO_ENG)
            juno_patch(&PL_E(v)->u.ju, v->p.jp);
        return;
    }
    if (PL_RARE(v->place == PL_NO_ENG)) {
        if (v->engine == EN_SAMP)
            pl_gh_samp_par(v, code, val);
        else
            pl_par_put(v, code, val);
        return;
    }
    pl_par_put(v, code, val);
    eng = PL_E(v);
    if (v->engine == EN_TB) {
        if (code < 0x40u + TB_NK)
            tb_knob(&eng->u.tb, (int)(code - 0x40u), (int)val);
    } else if (v->engine == EN_CHIP) {
        chip_param(&eng->u.ch, code, val);
    } else if (v->engine == EN_DX7) {
        at = pl_dx7_at(code, &top);
        if (at >= 0)
            dx7_live(&eng->u.dx, at, (int)(val > top ? top : val));
    } else if (v->engine == EN_SAMP) {
        samp_t *s = &eng->u.sm.s;
        if (code == 0x45u)               /* TUNE: 1/128 semitones, in place of the instrument's (its copy's) */
            v->tune = pl_tune_cmd(val, s->tune);
        else
            pl_samp_par(s, code, val);
        if (pl_samp_unloop(s, code))
            eng->u.sm.looping = 0;
    }
}

/* ---- voices and their engines ---- */
#ifdef POOL_CHECK
static pl_eng_t *pl_e_of(const pl_voice_t *v)   /* (the host tests' PL_E: a voice without an engine never reaches one) */
{
    if (v->place >= PL_NE) {
        fprintf(stderr, "the pool: voice %u (use %u, engine %u) reached through its engine, which it has not (%u)\n",
                (unsigned)(v - pl_v), v->use, v->engine, v->place);
        exit(1);
    }
    return &pl_e[v->place];
}
#endif
static int pl_e_sounds(const pl_eng_t *eng)   /* the engine's note sounds (held or releasing) */
{
    uint32_t k = eng->kind;
    return k == EN_DX7 ? dx7_active(&eng->u.dx) : k == EN_JUNO ? juno_busy(&eng->u.ju)
         : k == EN_TB ? tb_active(&eng->u.tb) : k == EN_CHIP ? chip_active(&eng->u.ch) : samp_active(&eng->u.sm);
}

/* voice v into engine c, and off it: the only writers of the links (v->place, the engine's voice). The engine keeps its
 * state with no voice (the next note there starts from it, or from zero if another engine's) */
static void pl_bind(pl_voice_t *v, uint32_t c)
{
    pl_eng_t *eng = &pl_e[c];
    v->place = (uint8_t)c;
    v->gh = GH_NO;
    eng->voice = (uint8_t)(v - pl_v);
    if (eng->kind == EN_JUNO)
        eng->u.ju.p = v->p.jp;           /* (a Juno-106 plays from its voice's patch copy) */
}
static void pl_unbind(pl_voice_t *v)
{
    pl_e[v->place].voice = PL_NO_VOICE;
    v->place = PL_NO_ENG;
}

/* the block clock's times (pl_blk, a block's number; PL_NEVER none): t now or past; the sooner of two */
static int pl_t_due(uint32_t t)
{
    return t != PL_NEVER && (int32_t)(pl_blk - t) >= 0;
}
static uint32_t pl_t_min(uint32_t a, uint32_t b)
{
    return a == PL_NEVER ? b : b == PL_NEVER ? a : (int32_t)(a - pl_blk) < (int32_t)(b - pl_blk) ? a : b;
}

#ifdef PTFM_DEBUG
static PLAT_DBG void pl_gf_made(const pl_voice_t *v)   /* (the figures: ghost v made, why pl_gf_mk says) */
{
    uint32_t k = (uint32_t)(v - pl_v);
    pl_gf.made[pl_gf_mk]++;
    pl_gf.made_tb = (uint16_t)(pl_gf.made_tb + (v->engine == EN_TB));
    if (pl_gn > pl_gf.gn_most)
        pl_gf.gn_most = pl_gn;
    if (pl_gf_mk == GM_MUTED || pl_gf_mk == GM_BORN_MUTED)
        pl_gf_vmute |= (uint64_t)1 << k;
    else
        pl_gf_vmute &= ~((uint64_t)1 << k);
    pl_gf_vcan &= ~((uint64_t)1 << k);   /* (not yet able to begin) */
}
static PLAT_DBG void pl_gf_gone(const pl_voice_t *v, uint32_t why)   /* (ghost v gone: why, held or let go) */
{
    pl_gf.gone[why][!v->held]++;
}
static PLAT_DBG void pl_gf_unway(uint32_t c)   /* (engine c's return under way ends, never come back) */
{
    if (pl_gf_tail >> c & 1u) {
        pl_gf.tail_lost++;
        pl_gf_tail = (uint16_t)(pl_gf_tail & ~(1u << c));
    }
}
#endif

/* the ghosts' list: v a ghost, made last (it has no engine); v one no more (the list closes the gap) */
#ifdef POOL_CHECK                        /* (the host tests: each ghost stamped as made, the list's order checked) */
static uint32_t pl_gh_made[PL_NV], pl_gh_stamp;
#endif
static PLAT_COLD void pl_gh_add(pl_voice_t *v)
{
    v->gh = GH_GHOST;
#ifdef POOL_CHECK
    pl_gh_made[v - pl_v] = ++pl_gh_stamp;
#endif
    pl_gl[pl_gn++] = (uint8_t)(v - pl_v);
    pl_gh_soon = pl_t_min(pl_gh_soon, v->t_end);
    PL_GFC(pl_gf_made(v));
}
static PLAT_COLD void pl_gh_del(pl_voice_t *v)
{
    uint32_t i, k = (uint32_t)(v - pl_v);
    for (i = 0; i < pl_gn; i++)
        if (pl_gl[i] == k) {
            for (; i + 1u < pl_gn; i++)
                pl_gl[i] = pl_gl[i + 1u];
            pl_gn--;
            break;
        }
    v->gh = GH_NO;
}
static PLAT_COLD uint32_t pl_wait_eng(const pl_voice_t *v)   /* the engine whose fade v's start waits for (GH_WAIT),
                                          * or that holds v's return under way (GH_BACK) */
{
    uint32_t c;
    for (c = 0; c < PL_NE && pl_e[c].wait != (uint8_t)(v - pl_v); c++)
        ;
#ifdef POOL_CHECK                        /* (the host tests: a waiting voice that no engine names ends the test) */
    if (c == PL_NE) {
        fprintf(stderr, "the pool: voice %u waits for no engine's fade\n", (unsigned)(v - pl_v));
        exit(1);
    }
#endif
    return c;
}

static void pl_e_off(pl_eng_t *eng)      /* the engine's note let go: it releases */
{
    if (eng->kind == EN_DX7)
        dx7_note_off(&eng->u.dx);
    else if (eng->kind == EN_JUNO)
        juno_note_off(&eng->u.ju);
    else if (eng->kind == EN_TB)
        tb_note_off(&eng->u.tb);
    else if (eng->kind == EN_CHIP)
        chip_note_off(&eng->u.ch);
    else
        samp_note_off(&eng->u.sm);
}
static PLAT_COLD void pl_gh_off(pl_voice_t *v);
static PLAT_COLD void pl_v_off(pl_voice_t *v)      /* note off: it releases (its let-go's time kept); without an engine: pl_gh_off */
{
    if (PL_RARE(v->place == PL_NO_ENG)) {
        pl_gh_off(v);
        return;
    }
    pl_e_off(PL_E(v));
    if (v->held)
        v->t_off = pl_blk;
    v->held = 0;
}

/* ghost v's return under way given up (a new note takes its engine, its list's place, a command on it, a mute, a smaller
 * count: VOICES' or core 2's fallback's, pl_nv_apply): the engine free, its state from zero for the next note; v a ghost
 * as before, in its place in the list (a CHIP's figures those its return's note started with, pl_forward). Its engine */
static PLAT_COLD uint32_t pl_back_stop(pl_voice_t *v)
{
    uint32_t c = pl_wait_eng(v);
    pl_e[c].wait = PL_NO_VOICE;
    pl_e[c].kind = 255;
    v->gh = GH_GHOST;
    PL_GFC(pl_gf_unway(c));
    return c;
}

/* the voice free: off its engine, out of the ghosts' list (its return under way given up), its start waiting no more */
static void pl_v_free(pl_voice_t *v)
{
#ifdef PTFM_DEBUG
    PL_GFC(if (PL_RARE(v->gh & 1u)) pl_gf_gone(v, pl_gf_go));   /* (the figures: a ghost gone, why pl_gf_go says) */
    pl_gf_go = GO_CUT;
#endif
    if (v->use == PV_SONG && v->who < 2u * PL_NCH && PL_CH(v->who).voice >= 0 && &pl_v[PL_CH(v->who).voice] == v)
        PL_CH(v->who).voice = -1;
    if (v->place != PL_NO_ENG)
        pl_unbind(v);
    else if (PL_RARE(v->gh == GH_WAIT)) {
        pl_e[pl_wait_eng(v)].wait = PL_NO_VOICE;
        v->gh = GH_NO;
    } else if (PL_RARE(v->gh)) {
        if (v->gh == GH_BACK)
            pl_back_stop(v);
        pl_gh_del(v);
    }
    v->use = PV_FREE;
    v->held = 0;
    v->cut = 0;
    v->back = 0;
}

static void pl_e_cut(pl_eng_t *eng)      /* the engine's note silenced now */
{
    if (eng->kind == EN_DX7)
        dx7_cut(&eng->u.dx);
    else if (eng->kind == EN_JUNO)
        juno_cut(&eng->u.ju);
    else if (eng->kind == EN_TB)
        tb_cut(&eng->u.tb);
    else if (eng->kind == EN_CHIP)
        chip_cut(&eng->u.ch);
    else
        samp_cut(&eng->u.sm);
}
static PLAT_COLD void pl_v_cut(pl_voice_t *v)      /* silence now (a note without an engine: it goes) */
{
    if (v->place != PL_NO_ENG)
        pl_e_cut(PL_E(v));
    pl_v_free(v);
}
/* NOTE CUT and every cut of its kind: a note with an engine fades out over its next block and goes (pl_voices); one
 * without goes at once */
static PLAT_COLD void pl_v_cut_soon(pl_voice_t *v)
{
    if (PL_RARE(v->place == PL_NO_ENG))
        pl_v_free(v);
    else
        v->cut = 1;
}
/* voice v has an engine of the count, or its start waits for one's fade: the note is heard (RECORD LIVE's tap) */
static int pl_v_voiced(const pl_voice_t *v)
{
    return v->use != PV_FREE && (v->place != PL_NO_ENG || v->gh == GH_WAIT);
}

/* track who (0-31) is DUCK's source this block (its replay's; the first replay's while the second plays on its tracks):
 * its muted notes keep their engines, so DUCK follows it muted or not, and they rank as unmuted */
static int pl_duck_src(uint32_t who)
{
    const pl_ctx_t *c = PL_MCTX(who >> 4);
    if (c->ch == pl_chs)
        c = PL_MCTX(0);
    return c->duck == (who & 15u) + 1u;
}
/* track who (0-31) muted, by its own mute or another's solo (its replay's mask; LOOPS' mutes and solos the second's),
 * and not DUCK's source: its notes are ghosts (specs/proposals/202611121830-ghost-notes.md, section 3) */
static PLAT_COLD int pl_who_muted(uint32_t who)
{
    return (PL_MCTX(who >> 4)->mute >> (who & 15u) & 1u) && !pl_duck_src(who);
}
/* a muted note: a song's or a loop's on a muted track (pl_who_muted), but the stage's column's. Silent for a take; a
 * ghost, but a TB-303's (it keeps its engine, muted: the callers that make ghosts pass it by; a ghost is never one) */
static PLAT_COLD int pl_v_muted(const pl_voice_t *v)
{
    return v->use == PV_SONG && !v->lc && pl_who_muted(v->who);
}

/* ---- RECORD LIVE's tap (player.h): an event per note that sounds or ends, written here, read by the main loop; pl_tap_q
 * 0 (off): only that one test on a note's path. The loops' replay's ticks: pl_lpt the tick playing (or last played),
 * pl_lpt0 the first of its last start; counted on for good ---- */
static pl_tap_t *volatile pl_tap_q;
static uint32_t pl_tap_m, pl_tap_over, pl_lpt, pl_lpt0;
static volatile uint32_t pl_tap_w, pl_tap_r;
#define PL_TAP_IN(i_) ((uint32_t)(i_).cart | (uint32_t)(i_).slot << 8)   /* (in, for pl_tap_put: cart | slot << 8) */
static PLAT_COLD void pl_tap_put(uint32_t lane, uint32_t note, uint32_t vol, uint32_t fl, uint32_t glide, uint32_t ch, uint32_t in)
{
    uint32_t w = pl_tap_w;
    pl_tap_t *e = pl_tap_q;
    if (w - pl_tap_r > pl_tap_m) {
        if (note >= 12)                 /* (a note lost is counted; a lost note off, voice or mute is not) */
            pl_tap_over++;
        return;
    }
    e += w & pl_tap_m;
    e->t = (uint16_t)pl_lpt;
    e->lane = (uint8_t)lane;
    e->note = (uint8_t)note;
    e->vol = (uint8_t)vol;
    e->fl = (uint8_t)fl;
    e->glide = (uint8_t)glide;
    e->ch = (uint8_t)ch;
    e->cart = (uint8_t)in;
    e->slot = (uint8_t)(in >> 8);
    PL_BARRIER();
    pl_tap_w = w + 1u;
}
void player_tap(pl_tap_t *ring, uint32_t n)
{
    pl_tap_q = 0;
    PL_BARRIER();
    pl_tap_w = pl_tap_r = pl_tap_over = 0;
    pl_tap_m = n - 1u;
    PL_BARRIER();
    pl_tap_q = ring;
}
int player_tap_peek(pl_tap_t *e)
{
    uint32_t r = pl_tap_r;
    if (!pl_tap_q || r == pl_tap_w)
        return 0;
    PL_BARRIER();
    *e = pl_tap_q[r & pl_tap_m];
    return 1;
}
void player_tap_next(void) { pl_tap_r = pl_tap_r + 1u; }
uint32_t player_tap_lost(void) { return pl_tap_over; }
uint32_t player_tap_held(void) { return pl_tap_w - pl_tap_r; }

/* ---- the pool (specs/ui/screens/settings.md#voices; specs/proposals/202611121830-ghost-notes.md): 16 engines, the
 * first pl_nv taking notes, and 40 voices: the notes sounding in an engine, those whose start waits for the fade of the
 * note taken from their engine, and the ghosts (24 at most). A note taken from its engine fades out in it over the
 * block (a fade note, rendered in the block's voices pass, then the new note started there); a held one goes on as a
 * ghost, followed by every rule of the player, and comes back when an engine is free (held, into a release tail's too),
 * worked forward to where its note would be by now, in pieces under a budget a block (a return under way holds its
 * engine across blocks, still a ghost: a new note may take that engine first). A mute makes ghosts of its track's notes
 * (pl_v_muted: they fade out with its ramp, their engines free from the next block), and its new notes start as
 * ghosts; they come back once it is heard again. Ghosts made at once are made in their engines' order ---- */
static PLAT_COLD void pl_tap_voice(const pl_voice_t *v);

/* the first voice free (none in use, no engine, not a ghost); there is one whenever a note may take a voice: the
 * engines hold 16 at most, the ghosts 24 */
static pl_voice_t *pl_v_spare(void)
{
    pl_voice_t *v;
    for (v = pl_v; v < pl_v + PL_NV; v++)
        if (v->use == PV_FREE)
            return v;
    return 0;
}

/* the note in engine c: its voice, or the one whose start waits for its fade, or a ghost whose return there is under
 * way (GH_BACK, the engine's wait naming it too); 0 none (the engine free). pl_alloc, pl_victim and the search for a
 * free engine in pl_returns rely on it naming that ghost */
static pl_voice_t *pl_e_note(uint32_t c)
{
    const pl_eng_t *eng = &pl_e[c];
    uint32_t k = eng->voice != PL_NO_VOICE ? eng->voice : eng->wait;
    return k != PL_NO_VOICE ? &pl_v[k] : 0;
}

/* a sampler voice's instrument as its note started with it made as its engine plays it: samp_prep's, with its list's
 * END, LOOP, the loop's points and the envelope on it (what its place walks by) */
static PLAT_COLD void pl_v_samp_full(const pl_voice_t *v, samp_t *s)
{
    uint32_t i;
    samp_prep(s);
    for (i = 0; i < v->p.par.n; i++)
        pl_samp_par(s, v->p.par.pc[i], v->p.par.pv[i]);
}
/* a sampler voice's instrument (its sample, START from its list), as its note started with it (full 0: what samp_note_on
 * and samp_place_start take), or as its engine plays it (full 1: pl_v_samp_full's); 0 if its sample is not there */
static PLAT_COLD int pl_v_samp(const pl_voice_t *v, samp_t *s, int full)
{
    uint32_t i, n = v->p.par.n;
    if (!pl_sample_of(v->inst, s, 0))
        return 0;
    for (i = 0; i < n; i++)
        if (v->p.par.pc[i] == 0x40u)     /* START */
            s->start = pl_samp_pos(s, v->p.par.pv[i]);
    if (s->start >= s->length)
        s->start = 0;
    if (full)
        pl_v_samp_full(v, s);
    return 1;
}
/* a sampler ghost's place walked to now (the block clock) at its pitch (pb) and its key as they stood since it last
 * was; on from now at its pitch now. Its instrument as it is now (s: the record, its list on it) with no loop to play
 * (LOOP OFF, or a loop with no room: edited while it waited) takes it out of its loop first; a loop turned on
 * meanwhile never puts it into one (it plays on to END, as a note started with LOOP OFF does) */
static PLAT_COLD void pl_gh_walk(pl_voice_t *v, const samp_t *s)
{
    uint32_t n = pl_blk - v->t_pl;
#ifdef POOL_CHECK                        /* (the host tests: a place never ahead of the block clock, pl_mute_ghost) */
    if ((int32_t)n < 0) {
        fprintf(stderr, "the pool: voice %u's sampler place a block ahead of the clock\n", (unsigned)(v - pl_v));
        exit(1);
    }
#endif
    if (s->loop == SAMP_LOOP_OFF || !pl_samp_room(s))
        v->x.sp.hi = (uint16_t)(v->x.sp.hi & ~SAMP_PL_LOOP);
    if (n)
        samp_place_go(s, &v->x.sp, samp_step(s, v->note, v->pb + v->tune), n > 0x3FFFFFFu ? 0xFFFFFFC0u : n * PL_BLOCK,
                      v->held);
    v->t_pl = pl_blk;
    v->pb = v->bend;
}
/* a sampler ghost's end by itself, from its place (at now) at its pitch now, held or not; a ghost let go goes 10 s on at
 * the latest */
static PLAT_COLD void pl_gh_samp_end(pl_voice_t *v, const samp_t *s)
{
    uint32_t k = samp_end_blocks(s, &v->x.sp, samp_step(s, v->note, v->bend + v->tune), v->held);
    v->t_end = k == SAMP_NEVER ? PL_NEVER : pl_blk + k;
    if (!v->held)
        v->t_end = pl_t_min(v->t_end, v->t_off + PL_GH_KEEP);
    pl_gh_soon = pl_t_min(pl_gh_soon, v->t_end);
}
/* a CHIP ghost's two figures from its engine's state (ch) at the start of block `at`: its end while held (its VOL table
 * running out; the block clock's) and its release's length once let go (as if let go then). Worked out as it becomes
 * one (its state now), and again as its return's note starts (from that note's start, by the commands it came back
 * with: pl_forward); its commands meanwhile (RELEASE, the VOL table, FPS) act from its return */
static PLAT_COLD void pl_gh_chip(pl_voice_t *v, const chip_voice_t *ch, uint32_t at)
{
    uint32_t k = chip_end_blocks(ch, 0);
    v->x.rel = (uint16_t)(k > 0xFFFEu ? 0xFFFFu : k);
    k = chip_end_blocks(ch, 1);
    v->t_end = k == CHIP_NEVER ? PL_NEVER : at + k;
}
/* note v, about to lose its engine (its state at the block's start: pl_blk's), as a ghost: its end by itself (a
 * sampler's by its place, kept now; a CHIP's figures) */
static PLAT_COLD void pl_gh_figures(pl_voice_t *v, const pl_eng_t *eng)
{
    v->t_end = PL_NEVER;
    if (v->engine == EN_SAMP) {
        uint32_t k;
        samp_place_of(&eng->u.sm, &v->x.sp);
        v->t_pl = pl_blk;
        v->pb = v->bend;
        k = samp_end_blocks(&eng->u.sm.s, &v->x.sp, eng->u.sm.step, v->held);
        v->t_end = k == SAMP_NEVER ? PL_NEVER : pl_blk + k;
    } else if (v->engine == EN_CHIP) {
        pl_gh_chip(v, &eng->u.ch, pl_blk);
    }
}
/* note v (no engine, its parameters and level set) as a ghost from its start: a sampler's place where it starts (at
 * SAMPLE OFFSET offset; placed: kept already, its start waited for a fade), out of its loop if its list takes it out as
 * a sounding note's start does (its commands one by one: LOOP OFF, or a loop left with no room), and its end; a CHIP's
 * figures from a note started on a scratch voice. 0 if it cannot sound (its sample not there) */
static PLAT_COLD int pl_gh_born(pl_voice_t *v, const uint8_t *slot, int32_t offset, int placed)
{
    v->t_end = PL_NEVER;
    if (v->engine == EN_SAMP) {
        samp_t s;
        uint32_t i;
        if (!pl_v_samp(v, &s, 0))
            return 0;
        if (!placed) {
            samp_place_start(&s, offset, &v->x.sp);
            v->t_pl = pl_blk;
        }
        samp_prep(&s);                   /* (pl_v_samp_full's, each command's loop looked at as it comes) */
        for (i = 0; i < v->p.par.n; i++) {
            pl_samp_par(&s, v->p.par.pc[i], v->p.par.pv[i]);
            if (pl_samp_unloop(&s, v->p.par.pc[i]))
                v->x.sp.hi = (uint16_t)(v->x.sp.hi & ~SAMP_PL_LOOP);
        }
        pl_gh_walk(v, &s);
        pl_gh_samp_end(v, &s);
    } else if (v->engine == EN_CHIP) {
        chip_voice_t ch;
        chip_patch_t cp;
        uint32_t i;
        chip_unpack(slot, &cp);
        for (i = 0; i < v->p.par.n; i++)
            chip_set(&cp, v->p.par.pc[i], v->p.par.pv[i]);
        memset(&ch, 0, sizeof ch);
        chip_note_on(&ch, &cp, v->note);
        pl_gh_chip(v, &ch, pl_blk);
    }
    return 1;
}

/* ghost v's return under way, its note started (its engine's kind its): that engine, which its pitch, level and key
 * turn too, as the note never taken's would turn (the forward work goes on from there); PL_NO_ENG else. Told by the
 * kind alone: from pl_returns' claim of a tail's engine to the end of that tail's fade (pl_fades, in the same pass) the
 * engine still plays the tail, perhaps of the same kind, so this must not be called in between. Nothing does: pl_voices
 * runs the one after the other with only the Juno-106's noise between; the pitch, level and key changes come from the
 * replays and the keys, outside it. (A return under way given up, pl_back_stop, asks no kind: by a new note, a command,
 * a mute, VOICES, or core 2's fallback, pl_v2_lost, the one inside the voices pass, after pl_fades) */
static PLAT_COLD uint32_t pl_back_eng(const pl_voice_t *v)
{
    uint32_t c;
    if (v->gh != GH_BACK)
        return PL_NO_ENG;
    c = pl_wait_eng(v);
    return pl_e[c].kind == v->engine ? c : PL_NO_ENG;
}
static PLAT_COLD void pl_back_level(const pl_voice_t *v)   /* (a Juno-106's level on its return's engine) */
{
    uint32_t c = pl_back_eng(v);
    if (c != PL_NO_ENG)
        juno_level(&pl_e[c].u.ju, v->gain);
}
/* the pitch of a note without an engine (pl_v_pitch): kept. A sampler ghost's place goes on at the pitch it had (pb) up
 * to this block, at the new one from it: its end is due now, so the block's voices pass walks it and works its end out
 * again (pl_gh_ends), once a block however often its pitch moves. Its return's engine, which the pitch turns too
 * (pl_back_eng), or PL_NO_ENG */
static PLAT_COLD uint32_t pl_gh_pitch(pl_voice_t *v, int32_t bend64)
{
    if (v->engine == EN_SAMP && (v->gh & 1u) && (int16_t)bend64 != v->bend) {
        v->t_end = pl_blk;
        pl_gh_soon = pl_t_min(pl_gh_soon, pl_blk);
    }
    v->bend = (int16_t)bend64;
    return pl_back_eng(v);
}
/* a parameter command on a sampler note without an engine (pl_param_live): kept in its list (TUNE in its voice); a
 * ghost's place walked to now as things stood first, its end worked out again after END, LOOP, the loop's points or
 * TUNE (LOOP off, or a loop with no room left: its place loops no more) */
static PLAT_COLD void pl_gh_samp_par(pl_voice_t *v, uint32_t code, uint32_t val)
{
    samp_t s;
    int moves = code >= 0x41u && code <= 0x45u && v->gh == GH_GHOST && pl_v_samp(v, &s, 1);
    if (moves)
        pl_gh_walk(v, &s);
    pl_par_put(v, code, val);
    if (code == 0x45u)                   /* TUNE: 1/128 semitones, in place of the instrument's */
        v->tune = pl_tune_cmd(val, pl_tune_inst(v));
    if (!moves)
        return;
    pl_samp_par(&s, code, val);
    if (pl_samp_unloop(&s, code))
        v->x.sp.hi = (uint16_t)(v->x.sp.hi & ~SAMP_PL_LOOP);
    pl_gh_samp_end(v, &s);
}
/* a note without an engine let go (pl_v_off): its let-go's time; a ghost's end then (a sampler's by its place, walked
 * held up to now; a CHIP's by its release, the length its return's note started with once that has started; 10 s on at
 * the latest). A start waiting for a fade is let go once it starts; a return under way goes on to its note off at this
 * time (pl_forward) */
static PLAT_COLD void pl_gh_off(pl_voice_t *v)
{
    samp_t s;
    int samp = v->held && (v->gh & 1u) && v->engine == EN_SAMP && pl_v_samp(v, &s, 1);
    if (!v->held)
        return;
    if (samp)
        pl_gh_walk(v, &s);
    v->held = 0;
    v->t_off = pl_blk;
    if (!(v->gh & 1u))
        return;
    if (samp) {
        pl_gh_samp_end(v, &s);
        return;
    }
    if (v->engine == EN_CHIP && v->x.rel != 0xFFFFu)
        v->t_end = pl_t_min(v->t_end, v->t_off + v->x.rel);
    v->t_end = pl_t_min(v->t_end, v->t_off + PL_GH_KEEP);
    pl_gh_soon = pl_t_min(pl_gh_soon, v->t_end);
}

/* the ghosts that have ended by themselves (a one-shot sample past its END, a CHIP note's VOL table or release run out) or
 * were let go 10 s ago: gone (pl_voices, as the block clock reaches the soonest end). A sampler ghost due is walked to
 * now first (at the pitch it had: its pitch moved this block, or its end is due), gone if that ends it, else its end
 * worked out again from there. A return under way goes as well (its engine freed): a CHIP's by the figures its note
 * started with (pl_forward) */
static PLAT_COLD __attribute__((noinline)) void pl_gh_ends(void)
{
    uint32_t i = 0, soon = PL_NEVER;
    while (i < pl_gn) {
        pl_voice_t *g = &pl_v[pl_gl[i]];
        samp_t s;
        if (pl_t_due(g->t_end)) {
            if (g->engine == EN_SAMP && pl_v_samp(g, &s, 1)) {
                pl_gh_walk(g, &s);
                pl_gh_samp_end(g, &s);
            }
            if (pl_t_due(g->t_end)) {
                PL_GF(pl_gf_go = !g->held && pl_blk - g->t_off >= PL_GH_KEEP ? GO_KEEP : GO_SELF);
                pl_v_free(g);            /* (out of the list: the next one is at i now) */
                continue;
            }
        }
        soon = pl_t_min(soon, g->t_end);
        i++;
    }
    pl_gh_soon = soon;
}

/* a ghost's rank in the list's drop (specs/proposals/202611121830-ghost-notes.md, section 6; the first goes first): let
 * go; muted (pl_v_muted); a song's or a loop's held; a key's held (the debug build's page mirrors them in this order:
 * fw/web/figures.js' GH_RANKS and GH_RANK_AT) */
enum { GR_LET, GR_MUTED, GR_SONG, GR_KEY };
static PLAT_COLD uint32_t pl_gh_rank(const pl_voice_t *g)
{
    return !g->held ? GR_LET : g->use == PV_KEY ? GR_KEY : pl_v_muted(g) ? GR_MUTED : GR_SONG;
}
/* room in the ghosts' list for a new ghost (its rank, GR_*; off: its let-go, FWD_HELD held). Full, the one to go for it
 * is dropped now: the ghosts let go first, let go longest ago first; then the muted, the songs' and loops' held, the
 * keys' held, each a ghost longest first; 0: the new one ranks below every ghost (none of its rank or before it listed;
 * one let go before every ghost let go): it is not kept */
static PLAT_COLD int pl_gh_room(uint32_t rank, uint32_t off)
{
    pl_voice_t *g = 0;
    uint32_t i, gr = GR_KEY + 1u, ago = 0;
    if (pl_gn < PL_GHOSTS)
        return 1;
    for (i = 0; i < pl_gn; i++) {        /* (the list in the order made: the first is a ghost longest) */
        pl_voice_t *o = &pl_v[pl_gl[i]];
        uint32_t r = pl_gh_rank(o);
        if (r < gr || (r == GR_LET && pl_blk - o->t_off > ago)) {
            g = o;
            gr = r;
            ago = pl_blk - o->t_off;
        }
    }
    if (rank < gr || (rank == GR_LET && pl_blk - off >= ago)) {
        PL_GF(pl_gf.full_new[rank]++);   /* (the figures: the new one not kept) */
        return 0;
    }
    PL_GF(pl_gf_go = (uint8_t)(GO_FULL_LET + gr));
    pl_v_free(g);
    return 1;
}

/* the fades a block may begin by takes and by returns into tails' engines (pl_returns), each an engine's block rendered
 * more on core 1: the engines the count leaves unused under 16 (VOICES 8: 8, PL_FADES), 4 at the least (VOICES 12 and
 * 16: 4); past them a taken note is cut at once, and a ghost waits for the next block */
static uint32_t pl_fade_most(void)
{
    uint32_t n = PL_VOICES_MOST - pl_nv;
    return n < 4u ? 4u : n > PL_FADES ? PL_FADES : n;
}
/* note v, taken from engine c, fades out there over the block: its fade note (what its mixing needs), the engine's own
 * patch copy for a Juno-106 (nothing of the voice is read again) */
static PLAT_COLD void pl_fade_begin(pl_voice_t *v, uint32_t c)
{
    pl_eng_t *eng = &pl_e[c];
    pl_fade_t *f = &pl_fd[pl_nfd];
    f->eng = (uint8_t)c;
    f->who = v->who;
    f->pan = v->pan;
    f->g0 = v->g_last;
    f->fl = (uint8_t)((v->use == PV_KEY ? FD_KEY : 0) | (v->lc ? FD_LC : 0));
    eng->fade = pl_nfd++;
    pl_h_load = (uint16_t)(pl_h_load + PL_LOAD_FADE);
    eng->wait = PL_NO_VOICE;
    if (eng->kind == EN_JUNO) {
        memcpy(eng->u.jx.jp, v->p.jp, JUNO_PATCH_BYTES);
        eng->u.ju.p = eng->u.jx.jp;
    }
}

/* note v gives up its engine c (off it): its last block fades out there (a fade note, the engine cut once that block is
 * rendered: pl_fades) when it can be heard and the block has a fade left of `most`; else the engine is cut at once (a
 * note started in this block, never heard; one whose gain is 0, or muted at its last block's end (DUCK's source's, a
 * TB-303's), its fade silent; past the block's fades). 1: it fades */
static PLAT_COLD int pl_give(pl_voice_t *v, uint32_t c, uint32_t most)
{
    int fade = v->age <= pl_age_seen && v->g_last && v->m_last && pl_nfd < most;
    if (fade)
        pl_fade_begin(v, c);
    else
        pl_e_cut(&pl_e[c]);
    pl_unbind(v);
    return fade;
}
/* note v gives up its engine for a new note (pl_alloc): pl_give's, so the new note starts there as in an engine its note
 * has left; held (but a TB-303's) it goes on as a ghost if the list keeps it, else it goes, and so does one ended by
 * then (its end due: a CHIP's VOL table run out, a one-shot sample past its END, its engine not yet freed; so a list
 * full drops no ghost for it, and none listed is due once the voices pass has freed those due). A ghost's return
 * under way (GH_BACK) gives its engine up instead (pl_back_stop): the ghost stays a ghost in the list, the engine
 * silent. The new note's voice back (v's own when it goes), its engine in pl_al_c. Also another count's (pl_nv_apply)
 * for the notes above it */
static uint8_t pl_al_c, pl_al_born;      /* (pl_alloc for pl_voice_on: the engine the note takes; it starts a ghost) */
static PLAT_COLD pl_voice_t *pl_take(pl_voice_t *v, uint32_t most)
{
    uint32_t c;
    int keep = v->held && !v->cut && v->engine != EN_TB && !(v->acc & PL_ACC_FADE);   /* (a fading one goes) */
    if (PL_RARE(v->gh == GH_BACK)) {     /* (a return under way: its engine silent, the ghost staying a ghost) */
#ifdef PTFM_DEBUG
        pl_gf.gave[pl_gf_mk == GM_TAKEN ? GG_NOTE : GG_COUNT]++;   /* (the figures; a new note plays in its engine:
                                          * the tail it took not cut for nothing) */
        if (pl_gf_mk == GM_TAKEN)
            pl_gf_tail = (uint16_t)(pl_gf_tail & ~(1u << pl_wait_eng(v)));
#endif
        pl_al_c = (uint8_t)pl_back_stop(v);
        return pl_v_spare();
    }
    pl_tap_voice(v);
    if (v->place == PL_NO_ENG) {         /* (its start waited for a fade: the new note waits instead) */
        const uint8_t *slot;
        uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
        c = pl_wait_eng(v);
        pl_e[c].wait = PL_NO_VOICE;
        v->gh = GH_NO;
        keep = keep && pl_engine_at(v->inst, &slot, sb) == v->engine && pl_gh_born(v, slot, 0, 1);
    } else {
        c = v->place;
        if (keep)
            pl_gh_figures(v, &pl_e[c]);
        pl_give(v, c, most);
    }
    pl_al_c = (uint8_t)c;
    if (keep && !pl_t_due(v->t_end) && pl_gh_room(pl_gh_rank(v), FWD_HELD)) {
        pl_gh_add(v);
        return pl_v_spare();
    }
    pl_v_free(v);
    return v;
}

/* how much a voice would be missed (the least goes first): release tails, the new note's own track's first, then
 * the quietest; then held song notes, the quietest first; the keys' held notes last, the oldest first, however quiet
 * (pl_alloc gives them up only to the keys' own). A song's note on a track muted now (mm: the tracks muted, who 0-31)
 * counts as silent, even in the block its mute came in (its last block heard); but DUCK's source's, and the stage's
 * column's, never muted. A note started since the last block has no peak yet, and a note fading back in its own is
 * not one yet: the last of its kind */
static uint32_t pl_worth(const pl_voice_t *v, int who, uint32_t mm)
{
    int heard = !(mm >> (v->who & 31u) & 1u) || !pl_v_muted(v);   /* (a key's who, its note, no track: heard) */
    uint32_t loud = heard && v->peak > 0 ? (uint32_t)v->peak : 0u, rank;
    if (!v->held || v->cut) {
        rank = v->use == PV_SONG && (int)v->who == who ? 0u : 1u;
    } else if (v->use == PV_SONG) {
        rank = 2u;
    } else {
        rank = 3u;
        loud = 0;
    }
    if (v->age > pl_age_seen || v->back)
        loud = 0xFFFFu;
    return rank << 16 | loud;
}
/* the note to take, in the count's engines (of a deck's: deck >= 0; tails: a release tail's alone, sounding in its
 * engine: not one fading, nor one a return holds); ties: the oldest. A song's note (who >= 0) never takes a key's note
 * coming back */
static PLAT_COLD pl_voice_t *pl_victim(int deck, int who, int tails)
{
    pl_voice_t *best = 0, *v;
    uint32_t bw = 0, c, mm = pl_ctxs[0].mute | pl_ctxs[1].mute << 16;   /* (the tracks muted now, by a voice's who:
                                          * memory m's replay its half, PL_MCTX) */
    if (pl_swapped)
        mm = mm >> 16 | mm << 16;
    for (c = 0; c < pl_nv; c++) {
        uint32_t w;
        if (!(v = pl_e_note(c)) || (tails && pl_e[c].voice == PL_NO_VOICE))
            continue;
        if (deck >= 0 && (v->use != PV_SONG || (v->who >> 4 & 1u) != (uint32_t)deck))
            continue;
        if (who >= 0 && v->use == PV_KEY && v->back)
            continue;
        w = pl_worth(v, who, mm);
        if (tails && w >> 16 > 1u)       /* (a held note's) */
            continue;
        if (!best || w < bw || (w == bw && v->age < best->age)) {
            best = v;
            bw = w;
        }
    }
    return best;
}
static int pl_dj_heard(int d)            /* DJ: a deck heard (the crossfader and VOLUME give it some) */
{
    return pl_dj.g_last[d] > 0;
}
/* the note to take (pl_victim's) for a note of track who of replay me (both -1: the keys'), any or a release tail's alone
 * (tails); 0 none. DJ: the deck lower in the mix gives way (the right at the middle); a deck faded out takes only its
 * own, never the heard deck's (none of its own: PL_DEAF, one past the voices, never a voice) */
#define PL_DEAF (pl_v + PL_NV)
static PLAT_COLD pl_voice_t *pl_choose(int me, int who, int tails)
{
    pl_voice_t *best = 0;
    if (PL_DJ_ON && me >= 0) {
        int lower = pl_dj.xf8 < (16 << 8) ? 1 : pl_dj.xf8 > (16 << 8) ? 0 : 1;
        int heard = pl_dj_heard(me ^ pl_swapped), from = heard ? lower ^ pl_swapped : me;   /* (me a memory, lower a
                                                                                    * side: pl_swapped maps them) */
        best = pl_victim(from, who, tails);
        if (!best && from != me)
            best = pl_victim(me, who, tails);
        if (!best && !heard)
            return PL_DEAF;
    }
    return best ? best : pl_victim(-1, who, tails);
}
/* a song's note that may take no engine starts as a ghost (pl_al_born; rank: GR_SONG, or GR_MUTED a muted track's): a
 * TB-303's is not played (it slides from note to note in its engine); nor one ranking below every ghost of a full list
 * (pl_gh_room) */
static PLAT_COLD pl_voice_t *pl_born(uint32_t e, uint32_t rank)
{
    if (e == EN_TB || !pl_gh_room(rank, FWD_HELD))
        return 0;
    PL_GF(pl_gf_mk = rank == GR_MUTED ? GM_BORN_MUTED : GM_BORN);
    pl_al_born = 1;
    return pl_v_spare();
}
/* a voice for a new note of track `who` (-1: the keys; + PL_LC_WHO: on LOOPS' stage's column) on engine kind e, and its
 * engine among the first pl_nv (pl_al_c, for pl_voice_on): a free one (the first first), else one a ghost's return
 * under way holds (silent: the ghost stays a ghost; of several, the highest-numbered engine's, whatever their order of
 * return), else one taken (pl_take). A muted track's note starts as a ghost,
 * taking no engine (but a TB-303's, and DUCK's source's: pl_who_muted). The keys' held notes are never taken for a
 * song's note (specs/ui/screens/settings.md#voices): with every engine a key's, or a key's held ghost waiting for one,
 * the song's note starts as a ghost, to come back as an engine comes free, after the keys' */
static PLAT_COLD pl_voice_t *pl_alloc(int who, uint32_t e)
{
    pl_voice_t *best, *r = 0;
    uint32_t c;
    pl_al_c = PL_NO_ENG;
    pl_al_born = 0;
    PL_GF(pl_gf_mk = GM_TAKEN);
    if (pl_hush)                         /* (CUT held: no note starts) */
        return 0;
    if (who >= (int)PL_LC_WHO)           /* (the stage's column: no mute) */
        who -= (int)PL_LC_WHO;
    else if (who >= 0 && e != EN_TB && pl_who_muted((uint32_t)who))
        return pl_born(e, GR_MUTED);
    if (who >= 0 && PL_RARE(pl_gn))      /* (a key's held ghost waiting for an engine: the song's note waits behind it) */
        for (c = 0; c < pl_gn; c++)
            if (pl_v[pl_gl[c]].use == PV_KEY && pl_v[pl_gl[c]].held)
                return pl_born(e, GR_SONG);
    for (c = 0; c < pl_nv; c++) {
        if (!(best = pl_e_note(c))) {
            pl_al_c = (uint8_t)c;
            return pl_v_spare();
        }
        if (PL_RARE(best->gh == GH_BACK))
            r = best;
    }
    if (PL_RARE(r != 0))                 /* (a return under way: pl_take gives its engine up) */
        return pl_take(r, 0);
    best = pl_choose(pl_alloc_k, who, 0);
    if (best == PL_DEAF)                 /* (DJ: a deck faded out, none of its own to take: not played) */
        return 0;
    if (!best)                           /* (a song's note, every engine a key's note coming back: it starts as a ghost) */
        return who >= 0 ? pl_born(e, GR_SONG) : 0;
    if (who >= 0 && best->use == PV_KEY && best->held && !best->cut)
        return pl_born(e, GR_SONG);      /* (the keys hold every engine: the song's note starts as a ghost) */
    pl_steals++;
    return pl_take(best, pl_fade_most());
}

/* another count: the held notes in the engines above it fade out there and go on as ghosts, made in their engines'
 * order (a TB-303's let go; a start waiting there: a ghost at once, never heard), their release tails ring on where they
 * are; a larger count's free engines take ghosts back as any engine does (pl_returns, 4 a block). Each goes as a take
 * does (pl_take), every fade note the block has free (never heard, silent, or past them: cut at once) */
static void pl_nv_apply(uint32_t n)
{
    uint32_t c;
#ifdef PTFM_DEBUG
    uint8_t mk0 = pl_gf_mk;              /* (the figures: its ghosts past a smaller count, or core 2's fallback's) */
    if (mk0 < GM_C2_BEGUN)
        pl_gf_mk = GM_COUNT;
#endif
    pl_nv = (uint8_t)(n < 1u ? 1u : n > PL_VOICES_MOST ? PL_VOICES_MOST : n);
    for (c = pl_nv; c < PL_NE; c++) {
        pl_eng_t *eng = &pl_e[c];
        pl_voice_t *v;
        if (PL_RARE(eng->wait != PL_NO_VOICE))
            pl_take(&pl_v[eng->wait], PL_FADES);
        if (eng->voice == PL_NO_VOICE)
            continue;
        v = &pl_v[eng->voice];
        if (!v->held || v->cut)
            continue;
        if (v->engine == EN_TB) {
            pl_tap_voice(v);
            if (v->use == PV_SONG && PL_CH(v->who).voice == (int8_t)(v - pl_v))
                PL_CH(v->who).voice = -1;
            pl_v_off(v);
            continue;
        }
        pl_take(v, PL_FADES);
    }
    pl_al_c = PL_NO_ENG;                 /* (no note's start here) */
    PL_GF(pl_gf_mk = mk0);
}

/* a voice's level now: its lvl x dyn (Q12: the track's volume x the global volume; the keys 4096), kept in the voice
 * (a Juno-106's in its engine too, when it has one) */
static void pl_v_level(pl_voice_t *v, int32_t dyn)
{
    int32_t l = (v->lvl * dyn) >> 12;
    if (v->engine == EN_JUNO) {
        v->gain = l;
        if (v->place != PL_NO_ENG)
            juno_level(&PL_E(v)->u.ju, l);
        else if (PL_RARE(v->gh == GH_BACK))
            pl_back_level(v);            /* (a return under way's engine: its level turns there too) */
    } else
        v->gain = (PL_ENG_Q12 * l) >> 12;
}

/* a voice's pitch: its note bent by bend64 / 64 semitones, kept in the voice (without an engine: pl_gh_pitch) */
static void pl_v_pitch(pl_voice_t *v, int32_t bend64)
{
    int32_t q24 = bend64 * 21845 + bend64 / 3;   /* (an octave is 2^24) */
    pl_eng_t *eng;
    if (PL_RARE(v->place == PL_NO_ENG)) {
        uint32_t c = pl_gh_pitch(v, bend64);   /* (a return under way's engine turns too) */
        if (c == PL_NO_ENG)
            return;
        eng = &pl_e[c];
    } else {
        v->bend = (int16_t)bend64;
        eng = PL_E(v);
    }
    if (v->engine == EN_DX7)
        eng->u.dx.bend = q24;
    else if (v->engine == EN_JUNO)
        eng->u.ju.bend = q24;
    else if (v->engine == EN_TB)
        tb_pitch(&eng->u.tb, v->note, bend64);
    else if (v->engine == EN_CHIP)
        chip_pitch(&eng->u.ch, bend64);
    else
        samp_pitch(&eng->u.sm, v->note, bend64 + v->tune);
}

/* a Juno-106 note's key moved (a legato: its filter follows the new key), kept in its voice (a start from it takes it) */
static PLAT_COLD void pl_v_jkey(pl_voice_t *v, uint32_t note)
{
    uint32_t c = v->place != PL_NO_ENG ? v->place : pl_back_eng(v);   /* (a return under way's engine too) */
    v->key = (uint8_t)note;
    if (c != PL_NO_ENG)
        juno_key(&pl_e[c].u.ju, (int)note);
}

/* voice v's note started in its engine (it has one): its instrument's slot with its voice's parameter commands on top
 * (its list: the note's own as it starts), a Juno-106 from its voice's patch copy, at its note, its level and a
 * TB-303's accent as its voice has them; a sampler at SAMPLE OFFSET offset, or (at) at its place v->x.sp. Started from
 * its voice (a ghost's return, a start that waited for a fade) its pitch and a Juno-106's key as they stand too. 0 if
 * its sample is not there */
static PLAT_COLD int pl_eng_start(pl_voice_t *v, const uint8_t *slot, int32_t offset, int at)
{
    pl_eng_t *eng = PL_E(v);
    uint32_t e = v->engine, i, np = e == EN_JUNO ? 0u : v->p.par.n;
    const uint8_t *pc = v->p.par.pc, *pv = v->p.par.pv;
    int note = v->note;
    if (eng->kind != e) {                /* another engine's state was here: start from zero */
        memset(&eng->u, 0, sizeof eng->u);
        eng->kind = (uint8_t)e;
    }
    memset(pl_scope[v->place], 0, sizeof pl_scope[0]);
    if (e == EN_DX7) {
        uint8_t vc[156];
        uint32_t top;
        rec_dx7_vced(slot, vc);
        for (i = 0; i < np; i++) {       /* the parameters on its copy */
            int32_t a = pl_dx7_at(pc[i], &top);
            if (a >= 0)
                vc[a] = (uint8_t)(pv[i] > top ? top : pv[i]);
        }
        dx7_note_on(&eng->u.dx, vc, note, PL_VEL, v->p.par.vel);
    } else if (e == EN_JUNO) {
        juno_note_on(&eng->u.ju, v->p.jp, note, v->lvl);
        juno_level(&eng->u.ju, v->gain);
    } else if (e == EN_TB) {
        uint8_t k[TB_NK];
        rec_tb_knobs(slot, k);
        for (i = 0; i < np; i++)
            if (pc[i] >= 0x40u && pc[i] < 0x40u + TB_NK)
                k[pc[i] - 0x40u] = (uint8_t)(pv[i] > 127u ? 127u : pv[i]);
        tb_note_on(&eng->u.tb, k, note, (int)v->acc);
    } else if (e == EN_CHIP) {
        chip_patch_t cp;
        chip_unpack(slot, &cp);
        for (i = 0; i < np; i++)         /* the parameters on its copy */
            chip_set(&cp, pc[i], pv[i]);
        chip_note_on(&eng->u.ch, &cp, note);
    } else {
        samp_t s;
        if (!pl_v_samp(v, &s, 0))        /* (its sample, START from its list; TUNE: the voice's) */
            return 0;
        if (at)
            samp_note_at(&eng->u.sm, &s, note, &v->x.sp);
        else
            samp_note_on(&eng->u.sm, &s, note, offset);
        for (i = 0; i < np; i++)         /* END, the loop, the envelope */
            if (pc[i] != 0x40u && pc[i] != 0x45u)
                pl_param_live(v, pc[i], pv[i]);
        if (v->tune)
            samp_pitch(&eng->u.sm, note, v->tune);
    }
    if (PL_RARE(v->bend))                /* (from its voice: its pitch, its key as they stand) */
        pl_v_pitch(v, v->bend);
    if (PL_RARE(v->key != v->note) && e == EN_JUNO)
        juno_key(&eng->u.ju, v->key);
    return 1;
}
/* note v (without an engine: out of the ghosts' list, waiting no more) started in free engine c from its voice: its
 * instrument, its parameters (its list; a Juno-106's patch copy), its note, then its level, pitch, key and tune as they
 * stand; a sampler at its place. 0 if its instrument is gone, or another engine's now (the note dropped) */
static PLAT_COLD int pl_start_from(pl_voice_t *v, uint32_t c)
{
    const uint8_t *slot;
    uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
    if (pl_engine_at(v->inst, &slot, sb) != v->engine) {
        pl_v_free(v);
        return 0;
    }
    pl_bind(v, c);
    if (!pl_eng_start(v, slot, 0, 1)) {
        pl_v_free(v);
        return 0;
    }
    return 1;
}

/* voice v (pl_alloc's, with its engine pl_al_c, or none: it starts as a ghost, pl_al_born) plays instrument in's note
 * (use, who: whose; vol 1-127; pan 0-255) at its LEVEL x lvl_q12 (a FUSION layer's level, else 4096), with the
 * parameter commands pc / pv (np of them) on top of its slot (kept in its voice too); offset: a sample's SAMPLE OFFSET;
 * acc: a TB-303's ACC. Its engine fading out the note taken from it, its start waits for that fade (the block's voices
 * pass: pl_fades). 0 if the instrument cannot sound (the voice is then left free) */
static int32_t pl_key_dyn(uint32_t note);
static uint8_t pl_vel_at;                /* the next pl_voice_on's velocity + 1 (0: its vol): a song's or a lane's note
                                          * starts at vol 127, its volume in its track's (a DX7's modulators take it) */
static PLAT_COLD int pl_voice_on(pl_voice_t *v, uint32_t use, uint32_t who, pl_inst_t in, int note, uint32_t vol,
                       uint32_t pan, uint32_t acc, int32_t lvl_q12, const uint8_t *pc, const uint8_t *pv,
                       uint32_t np, int32_t offset)
{
    const uint8_t *slot;
    uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
    uint32_t e = pl_engine_at(in, &slot, sb), i, c = pl_al_c, born = pl_al_born, vel = pl_vel_at ? pl_vel_at - 1u : vol;
    int32_t trim;
    pl_vel_at = 0;
    pl_al_c = PL_NO_ENG;
    pl_al_born = 0;
    if (!v || e == EN_NONE || e == EN_FUS || (c == PL_NO_ENG && !born))   /* (no voice: DJ's deck faded out finds none
                                          * it may take; a note not kept) */
        return 0;
    DBG_NOTE();                          /* (the debug build: notes started in the half) */
    pl_h_load = (uint16_t)(pl_h_load + PL_LOAD_NOTE);
    PL_GF(pl_gf_vt[v - pl_v] = (uint16_t)(pl_blk - 0x8000u));   /* (the figures: not come back; 16 bits, 95 s of blocks) */
    v->engine = (uint8_t)e;
    v->use = (uint8_t)use;
    v->who = (uint8_t)who;
    v->held = 1;
    v->cut = v->quiet = v->lcut = 0;
    v->back = 0;
    v->lc = 0;                           /* (LOOPS' stage's voices: marked by their lanes after this, pl_v_lc) */
    v->inst = in;
    v->note = v->key = (uint8_t)note;
    v->acc = (uint8_t)acc;
    v->pan = (uint8_t)pan;
    v->age = ++pl_age;
    v->peak = 0;
    v->tune = 0;
    v->arp64 = 0;
    v->bend = 0;
    v->g_last = 0;
    v->m_last = use == PV_SONG && (PL_MCTX(who >> 4)->mute >> (who & 15u) & 1u) ? 0 : 4096;   /* (a muted
                                          * track's: silent from its start; a ghost, but a TB-303's, DUCK's source's) */
    v->t_on = pl_blk;
    v->t_off = FWD_HELD;
    v->t_end = PL_NEVER;
    trim = pl_level_q12(in);
    /* a Juno-106 plays at its engine's own level and its LEVEL scales what it renders (the engine is not
     * linear in its level: its filter's seed noise, its saturation); the others' LEVEL scales their output */
    v->trim = e == EN_JUNO ? trim : 4096;
    v->lvl = e == EN_JUNO ? lvl_q12 : (int32_t)(((int64_t)trim * lvl_q12) >> 12);
    v->lvl = (v->lvl > 65535 ? 65535 : v->lvl) * (int32_t)vol / 127;   /* (+24 dB at most) */
    if (e == EN_JUNO) {                  /* (its parameters: in its patch copy; the others' in its list) */
        rec_juno_patch(slot, v->p.jp);
        for (i = 0; i < np; i++)
            pl_juno_par(v->p.jp, pc[i], pv[i]);
    } else {
        v->p.par.vel = (uint8_t)vel;
        v->p.par.n = (uint8_t)(np < PL_NPAR ? np : PL_NPAR);
        for (i = 0; i < v->p.par.n; i++) {
            v->p.par.pc[i] = pc[i];
            v->p.par.pv[i] = pv[i];
            if (e == EN_SAMP && pc[i] == 0x45u)   /* (a sample's TUNE, in place of the instrument's) */
                v->tune = pl_tune_cmd(pv[i], slot ? rec_sampler_tune(slot) : 0);
        }
    }
    pl_v_level(v, use == PV_KEY ? pl_key_dyn(who) : 4096);   /* (no engine yet: kept; a key's: its pressure) */
    if (PL_RARE(born)) {                 /* (the keys holding every engine, or its track muted: unheard until one is
                                          * free and it is heard) */
        if (!pl_gh_born(v, slot, offset, 0)) {
            pl_v_free(v);
            return 0;
        }
        pl_gh_add(v);
        return 1;
    }
    if (PL_RARE(pl_e[c].fade != PL_NO_FADE)) {   /* (its engine fading: its start in the block's voices pass) */
        if (e == EN_SAMP) {
            samp_t s;
            if (!pl_v_samp(v, &s, 0)) {
                pl_v_free(v);
                return 0;
            }
            samp_place_start(&s, offset, &v->x.sp);
            v->t_pl = pl_blk;
        }
        v->gh = GH_WAIT;
        pl_e[c].wait = (uint8_t)(v - pl_v);
        return 1;
    }
    pl_bind(v, c);
    if (!pl_eng_start(v, slot, offset, 0)) {
        pl_v_free(v);
        return 0;
    }
    return 1;
}

/* ---- the ghosts coming back (specs/proposals/202611121830-ghost-notes.md, section 5) ---- */
/* the Juno-106's firmware ticks in blocks [a, b) of the block clock, as pl_tick_acc counts them (juno_tick_q16 a block,
 * a tick at each overflow, both from block 0) */
static uint32_t pl_ticks_in(uint32_t a, uint32_t b)
{
    return (uint32_t)(((a * juno_tick_q16 & 0xFFFFu) + (uint64_t)(b - a) * juno_tick_q16) >> 16);   /* (the count's
                                          * phase at a, mod 65536, plus b - a blocks: right across the clock's wrap) */
}
static PLAT_COLD int pl_gh_pars(pl_voice_t *g);
static PLAT_COLD int pl_gh_quiet(const pl_voice_t *v, const pl_eng_t *eng);
/* ghost g about to come back: 1 if it can, else it is gone (pl_v_free). Its instrument there and still its engine's; a
 * Juno-106 let go whose RELEASE has made it silent by now (at any level: juno_release_ticks) gone with no work; a
 * sampler's place walked to now (by the commands it had); a song's note's parameter commands as they are now
 * (pl_gh_pars: LOOPS' lanes, the stage's column and the keys keep their own); a sampler's place then out of its loop if
 * its instrument as it comes back (the record now, the commands it comes back with on it) has none to play (LOOP OFF,
 * or a loop with no room: edited while it waited, or by those commands), and not past its end, that end kept. Made
 * when its return begins, and again at its note's start when that comes later (a tail's engine: pl_returns) */
static PLAT_COLD int pl_gh_ready(pl_voice_t *g)
{
    samp_t s;
    const pl_ctx_t *x = PL_MCTX(g->who >> 4);
    PL_GF(pl_gf_go = GO_CUT);
    if (pl_engine(g->inst) != g->engine ||
        (g->engine == EN_JUNO && !g->held && pl_ticks_in(g->t_off, pl_blk) >= juno_release_ticks(g->p.jp))) {
        PL_GF(pl_gf_go = pl_engine(g->inst) != g->engine ? GO_INST : GO_JREL);   /* (the figures' why) */
        goto gone;
    }
    if (g->engine == EN_SAMP) {
        if (!pl_v_samp(g, &s, 1)) {
            PL_GF(pl_gf_go = GO_INST);
            goto gone;
        }
        pl_gh_walk(g, &s);
    }
    if (g->use == PV_SONG && !g->lc && !(x->src && x->src->lanes) &&
        (!pl_gh_pars(g) || (g->engine == EN_SAMP && !pl_v_samp(g, &s, 1)))) {
        PL_GF(if (pl_gf_go == GO_CUT) pl_gf_go = GO_INST);   /* (pl_gh_pars's why, else its sample gone) */
        goto gone;
    }
    if (g->engine == EN_SAMP) {
        if (s.loop == SAMP_LOOP_OFF || !pl_samp_room(&s))
            g->x.sp.hi = (uint16_t)(g->x.sp.hi & ~SAMP_PL_LOOP);
        pl_gh_samp_end(g, &s);           /* (its end now by them: ended, or ending in the block it would come back in,
                                          * it goes) */
        if (g->t_end != PL_NEVER && (int32_t)(g->t_end - pl_blk) <= 1) {
            PL_GF(pl_gf_go = GO_SAMP_END);
            goto gone;
        }
    }
    return 1;
gone:
    pl_v_free(g);
    return 0;
}
#ifdef PTFM_DEBUG
/* (the figures: pl_gh_ready timed, by the ghost's kind) */
static PLAT_DBG int pl_gf_ready(pl_voice_t *g)
{
    uint32_t k = g->acc && g->engine != EN_TB ? GK_FUS : g->engine == EN_SAMP ? GK_SAMP : GK_PLAIN;
    uint32_t t = plat_us();
    int ok = pl_gh_ready(g);
    pl_gf.ready_n[k]++;
    pl_gf.ready_us[k] += plat_us() - t;
    pl_gf_ins++;
    return ok;
}
#define PL_GH_READY(g) (plat_dbg_in ? pl_gf_ready(g) : pl_gh_ready(g))
/* (the figures: ghost g come back in engine c: into a free engine or a tail's, after a mute, its wait since the first
 * block it could have begun, its return's blocks under way, its age; a let-go one's return stamped for the quiet rule's
 * check) */
static PLAT_DBG void pl_gf_back(const pl_voice_t *g, uint32_t c)
{
    uint32_t k = (uint32_t)(g - pl_v), tail = pl_gf_tail >> c & 1u, age = pl_blk - g->t_on;
    uint32_t wait = pl_gf_vcan >> k & 1u ? (uint16_t)(pl_blk - pl_gf_vt[k]) : 0u;
    uint32_t way = (uint16_t)((uint16_t)pl_blk - pl_gf_begin[c]);   /* (0: back in its begin's block) */
    if (way > pl_gf.way_long)
        pl_gf.way_long = (uint16_t)way;
    pl_gf_vcan &= ~((uint64_t)1 << k);
    if (tail) {
        pl_gf.back_tail++;
        pl_gf_tail = (uint16_t)(pl_gf_tail & ~(1u << c));
    } else {
        pl_gf.back_free++;
    }
    pl_gf.back_mute = (uint16_t)(pl_gf.back_mute + (pl_gf_vmute >> k & 1u));
    pl_gf.back_muted = (uint16_t)(pl_gf.back_muted + (g->use == PV_SONG && pl_v_muted(g)));
    if (wait > pl_gf.wait_most)
        pl_gf.wait_most = (uint16_t)(wait > 0xFFFFu ? 0xFFFFu : wait);
    if (age >= pl_gf.oldest) {
        pl_gf.oldest = age;
        pl_gf.oldest_fl = (uint8_t)((g->held ? 1u : 0u) | (g->use == PV_KEY ? 2u : 0u) | tail << 2);
    }
    pl_gf_vt[k] = (uint16_t)(g->held ? pl_blk - 0x8000u : pl_blk);
}
/* (ghost k's (its voice's index) first block it could have begun, now, if not yet stamped) */
static PLAT_DBG void pl_gf_can(uint32_t k)
{
    if (!(pl_gf_vcan >> k & 1u)) {
        pl_gf_vt[k] = (uint16_t)pl_blk;
        pl_gf_vcan |= (uint64_t)1 << k;
    }
}
static PLAT_DBG void pl_gf_claim(const pl_voice_t *g, uint32_t c, int tail)   /* (g's return begun in engine c, a
                                          * tail's or free) */
{
    pl_gf_can((uint32_t)(g - pl_v));
    pl_gf_begin[c] = (uint16_t)pl_blk;
    pl_gf_tail = (uint16_t)(tail ? pl_gf_tail | 1u << c : pl_gf_tail & ~(1u << c));
}
/* (after the block's returns' walk, the debug build's own look, timed out of every stage (VOICES', which holds it, less
 * its time; its own figure): each ghost that could have begun (an engine it may take left there: a free one of the
 * count, or, held, a release tail's: on DJ a faded-out deck's ghost only its own deck's) stamped now if not yet,
 * whatever stopped the walk (PL_RETURNS, the budget, no fade left); one that may not begin by rule (muted; a faded-out
 * deck's with nothing of its own) unstamped, its wait starting again once it may; each muted ghost marked so (its
 * return after an unmute counted "after a mute"). A return under way stamped (at its claim already). And the returns
 * under way at the block's end: how many, how long. Its first look of a window measures a probe pair's own cost (32
 * timer reads back to back), out of every stage too: once a window, so no half holds more than one) */
static PLAT_DBG void pl_gf_could(void)
{
    uint32_t t0, c, i, way = 0, room = 0, tail = 0, mm = pl_ctxs[0].mute | pl_ctxs[1].mute << 16, tp = 0;
    uint32_t deck = 0;                   /* (the songs' tails by memory: bit 0 the first replay's, 1 the second's) */
    if (!pl_gf.probe_n) {                /* (once a window: a page keeps the least of its windows') */
        uint32_t a = plat_us(), b = a;
        for (i = 0; i < 32u; i++)
            b = plat_us();
        tp = plat_us() - a;              /* (all of it, for VOICES; the 32 pairs' alone for the figure) */
        pl_gf.probe_n = 1;
        pl_gf.probe32 = (uint16_t)(b - a > 0xFFFEu ? 0xFFFEu : b - a);
    }
    t0 = plat_us();
    if (pl_swapped)
        mm = mm >> 16 | mm << 16;
    for (c = 0; c < pl_nv; c++) {
        const pl_voice_t *v = pl_e_note(c);
        if (!v && pl_e[c].fade == PL_NO_FADE) {
            room = 1;
        } else if (v && pl_e[c].voice != PL_NO_VOICE && (!v->held || v->cut)) {
            tail = 1;
            if (v->use == PV_SONG)
                deck |= 1u << (v->who >> 4 & 1u);
        }
    }
    for (i = 0; i < pl_gn; i++) {
        const pl_voice_t *g = &pl_v[pl_gl[i]];
        uint32_t k = pl_gl[i], me = g->who >> 4 & 1u;
        int deaf = g->use == PV_SONG && PL_DJ_ON && !pl_dj_heard((int)(me ^ pl_swapped));   /* (a faded-out deck's) */
        if (g->gh == GH_BACK)
            pl_gf_can(k);
        else if (g->use == PV_SONG && (mm >> (g->who & 31u) & 1u) && pl_v_muted(g)) {
            pl_gf_vmute |= (uint64_t)1 << k;
            pl_gf_vcan &= ~((uint64_t)1 << k);
        } else if (room || (g->held && (deaf ? deck >> me & 1u : tail)))
            pl_gf_can(k);
        else if (deaf)
            pl_gf_vcan &= ~((uint64_t)1 << k);
    }
    for (c = 0; c < PL_NE; c++)
        if (pl_e[c].wait != PL_NO_VOICE && pl_v[pl_e[c].wait].gh == GH_BACK) {
            uint32_t b = (uint16_t)((uint16_t)pl_blk - pl_gf_begin[c]) + 1u;   /* (the least it will be at its fade
                                          * in, a block on at the earliest) */
            way++;
            if (b > pl_gf.way_long)
                pl_gf.way_long = (uint16_t)b;
        }
    if (way > pl_gf.way_most)
        pl_gf.way_most = (uint8_t)way;
    t0 = plat_us() - t0;
    dbg_half[DS_VOICES] -= t0 + tp;      /* (VOICES adds the whole pass at its end: this left out of it) */
    pl_gf.look_n++;
    pl_gf.look_us += t0;
}
static PLAT_DBG void pl_gf_search(uint32_t t)   /* (a free engine's or a tail's search, from t) */
{
    pl_gf.search_n++;
    pl_gf.search_us += plat_us() - t;
    pl_gf_ins++;
}
/* (pl_returns' end, the block's: n come back, the budget left bud, stopped by the count or the budget) */
static PLAT_DBG void pl_gf_exit(uint32_t n, int32_t bud, int stopped)
{
    int32_t used = PL_BUD - bud;
    pl_gf_spent = used;
    if (used > 0) {
        pl_gf.blocks++;
        pl_gf.units += (uint32_t)used;
        if (used > pl_gf.units_most)
            pl_gf.units_most = (uint16_t)used;
    }
    if (n > pl_gf.n_most)
        pl_gf.n_most = (uint8_t)n;
    if (stopped && n >= PL_RETURNS)
        pl_gf.stop4++;
    else if (stopped)
        pl_gf.stopb++;
}
static PLAT_DBG void pl_gf_start(uint32_t e, uint32_t t)   /* (a return's note started in engine kind e, from t) */
{
    pl_gf.start_n[PL_GF_E(e)]++;
    pl_gf.start_us[PL_GF_E(e)] += plat_us() - t;
    pl_gf_ins++;
}
static PLAT_DBG void pl_gf_fwd(uint32_t e, uint32_t steps, uint32_t t)   /* (its engine's forward work: steps, from t) */
{
    pl_gf.fwd_n[PL_GF_E(e)]++;
    pl_gf.fwd_steps[PL_GF_E(e)] += steps;
    pl_gf.fwd_us[PL_GF_E(e)] += plat_us() - t;
    pl_gf_ins++;
}
#else
#define PL_GH_READY(g) pl_gh_ready(g)
#endif
/* the work a block of ghost g's return under way in engine c (GH_BACK: still a ghost, in its place in the list, the
 * engine's wait naming it), spending from the block's budget *bud (PL_BUDGET, each engine's start and steps weighed by
 * PL_COST). First its note started there from zero, from its voice (pl_eng_start: its instrument, parameters, note,
 * level, pitch, key, a sampler at its place); then the engine's forward work (../fwd.h) over its time on the block
 * clock (held since its start, or held to its let-go and released since; the Juno-106's in ticks) in pieces, the budget
 * spent. What it has done is kept in g_last (the units worked: g_last means nothing while a voice has no engine), and
 * what is left is worked out again each block from its times, a let-go meanwhile included; its pitch, level and key
 * turn its engine as they change (pl_back_eng), a parameter command starts it again (pl_param_live). Done, it comes
 * back (1): its engine bound (a sampler's place, walked to now, put there if it began in an earlier block), fading
 * in over PL_BACK_N blocks (its loudness unknown to the takes meanwhile, pl_worth); unless it has ended by now, or (let
 * go) it is under hearing (pl_gh_quiet): gone, its engine cut (0, not counted among the block's returns). A call's
 * overshoot (each engine's last unit: the DX7's 8 steps at most, the Juno-106's 1; a start's weight; a sampler's seek)
 * is not carried on: each block's budget is whole, and pl_returns stops once it is spent, so a block's work is at most
 * PL_BUDGET and one ghost's overdraw: its checks (PL_READY_W), its start, its engine's last unit and a sampler's seek. A
 * CHIP's figures are worked out again as its note starts, from its engine (gone if its end has come by then) */
#define PL_COSTS {{63, 2}, {32, 6}, {116, 3}, {0, 1}, {56, 48}}   /* (PL_COST's, below: the debug build's figures too) */
#define PL_SEEK 95
static PLAT_COLD int pl_forward(pl_voice_t *g, uint32_t c, int32_t *bud)
{
    /* each engine's start (the record read, the state zeroed, its note on, its parameters) and forward step, in units
     * of about 1 us of the FM-1's time (each its mean measured there; the TB-303 never returns). The sampler's first
     * render seeks its decoder (up to 255 samples decoded, PL_SEEK units): charged in the block it comes back in, where
     * that render is */
    static const uint8_t PL_COST[5][2] = PL_COSTS;
    pl_eng_t *eng = &pl_e[c];
    uint32_t e = g->engine, w = PL_COST[e][1], t = g->held ? pl_blk : g->t_off, a, o, p, on, off;
    int fresh = eng->kind != e, done;
    int32_t s, s0;
    if (fresh) {                         /* (a fresh engine, kind 255: its note's start) */
        const uint8_t *slot;
        uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
        *bud -= PL_COST[e][0];
        pl_engine_at(g->inst, &slot, sb);
        pl_bind(g, c);
        PL_GF_T(ts);
        done = pl_eng_start(g, slot, 0, 1);
        PL_GFC(pl_gf_start(e, ts));      /* (the figures) */
        pl_unbind(g);
        g->gh = GH_BACK;
        if (!done) {
            PL_GF(pl_gf_go = GO_INST);
            pl_v_free(g);
            return 0;
        }
        g->g_last = 0;
        if (e == EN_CHIP) {              /* (its figures again, by the commands it came back with: from its note's
                                          * start, its engine's state; let go, its release's length from its let-go) */
            pl_gh_chip(g, &eng->u.ch, g->t_on);
            if (!g->held)
                g->t_end = pl_t_min(pl_t_min(g->t_end, g->x.rel == 0xFFFFu ? PL_NEVER : g->t_off + g->x.rel),
                                    g->t_off + PL_GH_KEEP);
            if (pl_t_due(g->t_end)) {    /* (ended by now) */
                PL_GF(pl_gf_go = GO_SELF);
                pl_v_free(g);
                return 0;
            }
            pl_gh_soon = pl_t_min(pl_gh_soon, g->t_end);
        }
    }
    if (*bud <= 0)
        return 0;
    a = e == EN_JUNO ? pl_ticks_in(g->t_on, t) : t - g->t_on;
    o = g->held ? FWD_HELD : e == EN_JUNO ? pl_ticks_in(t, pl_blk) : pl_blk - t;
    p = (uint32_t)g->g_last;
    on = p < a ? a - p : 0u;
    off = g->held ? FWD_HELD : o - (p > a ? p - a : 0u);
    s = s0 = (*bud + (int32_t)w - 1) / (int32_t)w;
    PL_GF_T(tf);
    if (e == EN_DX7)
        done = dx7_forward(&eng->u.dx, &on, &off, &s);
    else if (e == EN_JUNO)
        done = juno_forward(&eng->u.ju, &on, &off, &s);
    else if (e == EN_SAMP)
        done = samp_forward(&eng->u.sm, &on, &off, &s);
    else
        done = chip_forward(&eng->u.ch, &on, &off, &s);
    PL_GFC(pl_gf_fwd(e, (uint32_t)(s0 - s), tf));   /* (the figures) */
    *bud -= (s0 - s) * (int32_t)w;
    g->g_last = (int32_t)(a - on + (g->held ? 0u : o - off));
    if (!done)
        return 0;
    if (e == EN_SAMP)                    /* (its decoder's seek at its first render, in this block) */
        *bud -= PL_SEEK;
    pl_gh_del(g);                        /* (back: out of the list, into its engine) */
    eng->wait = PL_NO_VOICE;
    pl_bind(g, c);
    if (!fresh && e == EN_SAMP) {        /* (begun in an earlier block: a sampler's place, walked to now, there) */
        samp_t sm;
        if (pl_v_samp(g, &sm, 1)) {
            pl_gh_walk(g, &sm);
            samp_place_set(&eng->u.sm, &g->x.sp);
        }
    }
    if (!pl_e_sounds(eng) || (!g->held && pl_gh_quiet(g, eng))) {   /* (ended by now; let go, under hearing: its
                                          * engine cut, as the quiet rule leaves one, so the next note there starts as
                                          * in an engine its note has left) */
        PL_GFC(pl_gf_gone(g, pl_e_sounds(eng) ? GO_QUIET : GO_SELF_BACK), pl_gf_unway(c));   /* (the figures) */
        pl_v_cut(g);
        return 0;
    }
    PL_GFC(pl_gf_back(g, c));
    g->back = PL_BACK_N;
    g->g_last = 0;
    g->peak = 0;
    g->quiet = 0;
    g->m_last = !g->lc && g->use == PV_SONG && (PL_MCTX(g->who >> 4)->mute >> (g->who & 15u) & 1u) ? 0 : 4096;
    return 1;
}
/* the load guard (specs/ui/screens/settings.md#coming-back): 1 while the half's work on the busier core, as it stands
 * and counted, is over PL_LOAD_CAP. Each engine of the count with a note in it (sounding, or held for a note's start or a
 * return) for the half's blocks at its kind's weight (pl_loadw: its block and its mixing in, means measured on the FM-1);
 * while core 2 takes the half's voices, the engines from the top down on its side while its share and a fixed allowance
 * for its effects (PL_LOAD_C2) stay under core 1's, 10 at most, as the block's split starts (the guard never reads that
 * split: its margin follows the FM-1's timing, and what the guard decides is heard, so it decides alike everywhere);
 * core 1's side also the half's notes started and fades begun so far (pl_h_load) and DJ's own work while it plays. The
 * count in force decides, core 2 or not (PL_ONE_CORE_16's reference counts as core 2's runs). The debug switch's fixed
 * split counts as before it moved: core 1's places alone, the first 10 at VOICES 16 */
static PLAT_COLD int pl_heavy(void)
{
    uint32_t c, k, n = 0;
    int32_t w1 = 0, w2 = 0, w[PL_NE];
    for (c = 0; c < pl_nv; c++) {
        k = pl_e[c].voice != PL_NO_VOICE ? pl_e[c].voice : pl_e[c].wait;
        w[c] = k != PL_NO_VOICE ? pl_loadw[pl_v[k].engine & 7u] : 0;
        w1 += w[c];
    }
    if (PL_SPLIT_FIXED) {                /* (before the split moved) */
        for (c = PL_FIXED_FROM; pl_nv > PL_VOICES_C1 && c < pl_nv; c++)
            w1 -= w[c];
    } else if (PL_GUARD_C2(pl_c2t || PL_ONE_CORE_16)) {
        for (c = pl_nv; c-- > 0 && n < PL_C2_MOST;) {
            if (!w[c])
                continue;
            if (2 * (w2 + w[c]) + PL_LOAD_C2 >= w1 + w2)   /* (core 2's share with it and the allowance not under the
                                          * rest's) */
                break;
            w2 += w[c];
            w1 -= w[c];
            n++;
        }
        w2 = (int32_t)PL_HALF * (w2 + PL_LOAD_C2);
    }
    w1 = (int32_t)PL_HALF * w1 + pl_h_load + (PL_DJ_ON ? PL_LOAD_DJ : 0);
    return (w1 > w2 ? w1 : w2) > PL_CAP;
}
/* at a block's start, after its new notes took theirs: the ghosts come back in their order, the keys' held first, then
 * the songs' and loops' held, the keys' let go, the songs' and loops' let go, within each the one made a ghost last
 * first, spending the block's budget (PL_BUDGET) on their work in that order, the returns under way among them
 * (pl_forward), and on each ghost's checks before its return (PL_READY_W); 4 come back a block at most (one dropped
 * counts not), a return finished past them in the next block. A
 * return begins while the budget lasts: a free engine of the count, the first first; with none, a held ghost takes a
 * release tail's engine (never a held note's), the tail its new note would take (pl_choose: the quietest; on DJ the
 * deck lower in the mix first, a deck faded out only its own: one with none passed by, those after it go on) while the
 * block has a fade left: the tail fades out there over the block, a fade among the block's (pl_fades), and the return
 * begins in it in the next block. A ghost let go takes only a free engine. The ghost keeps its place in the list till
 * it comes back. A muted track's ghost (pl_v_muted) never comes back while muted: passed by, as a faded-out deck's, its
 * return under way given up. (A ghost out of the list closes the gap above where the walk down it is) */
static PLAT_COLD __attribute__((noinline)) void pl_returns(void)
{
    int32_t bud = PL_BUD;
    uint32_t c, n = 0, k, i, deck = 0, more = 1;   /* (deck: DJ's decks whose held ghosts find no tail they may take;
                                          * more: a return may begin) */
    for (k = 0; k < 4u; k++)
        for (i = pl_gn; i-- > 0;) {
            pl_voice_t *g = &pl_v[pl_gl[i]], *t = 0;
            int me = g->use == PV_SONG ? (int)(g->who >> 4 & 1u) : -1, fade = 0;
            if ((g->held ? 0u : 2u) + (g->use == PV_KEY ? 0u : 1u) != k)
                continue;
            if (n >= PL_RETURNS || bud <= 0) {
                PL_GFC(pl_gf_exit(n, bud, 1));   /* (the figures) */
                return;
            }
            if (g->gh != GH_BACK && (!more || (me >= 0 && (deck >> me & 1u))))   /* (none may begin; its deck passed
                                          * by) */
                continue;
            if (me >= 0 && pl_v_muted(g)) {   /* (muted) */
                if (g->gh == GH_BACK) {
                    PL_GF(pl_gf.gave[GG_MUTE]++);
                    pl_back_stop(g);
                }
                continue;
            }
            if (g->gh == GH_BACK) {      /* (a return under way: on with the budget. One whose note's start is still to
                                          * come, in a tail's engine since its fade, pl_fades: checked again now, its
                                          * instrument, commands, a sampler's place walked to now and its end) */
                c = pl_wait_eng(g);
                if (pl_e[c].kind == 255 && (bud -= PL_READY_W(g), !PL_GH_READY(g))) {
                    PL_GF(pl_gf.deferred++);
                    continue;
                }
                n += (uint32_t)pl_forward(g, c, &bud);
                continue;
            }
            PL_GF_T(ts);
            for (c = 0; c < pl_nv && (pl_e_note(c) || pl_e[c].fade != PL_NO_FADE); c++)
                ;
            if (c == pl_nv) {            /* (none free) */
                if (k > 1u || pl_nfd >= pl_fade_most() || !(t = pl_choose(me, me >= 0 ? (int)g->who : -1, 1))) {
                    PL_GFC(pl_gf_search(ts));
                    more = 0;            /* (none for a ghost let go, no fade left, no tail at all) */
                    continue;
                }
                if (t == PL_DEAF) {
                    PL_GFC(pl_gf_search(ts));
                    deck |= 1u << me;
                    continue;
                }
            }
            PL_GFC(pl_gf_search(ts));
            bud -= PL_READY_W(g);
            if (!PL_GH_READY(g))
                continue;
            if (t) {                     /* (the tail's engine: cut at once if it was never heard or silent; else it
                                          * fades out there, pl_fades, the return beginning in the next block) */
                c = t->place;
                fade = pl_give(t, c, PL_FADES);
                pl_v_free(t);
            }
            pl_e[c].wait = (uint8_t)(g - pl_v);
            g->gh = GH_BACK;
            PL_GFC(pl_gf_claim(g, c, t != 0));
            if (!fade) {
                pl_e[c].kind = 255;      /* (its note's start zeroes the state: a fresh engine) */
                n += (uint32_t)pl_forward(g, c, &bud);
            }
        }
    PL_GFC(pl_gf_exit(n, bud, 0));
}
/* LOOPS' stage's column (specs/ui/screens/loops.md#the-stage): the voices of the preview, the stage, the keys on it and
 * the pattern recorder's single notes are their track's (its mix, DUCK, FILTER's envelope) but no mute or solo silences
 * them; each marked as it starts (heard from its start: no fade in from a muted track's) */
enum { PL_LC_NONE, PL_LC_PREVIEW, PL_LC_STAGE, PL_LC_SKEYS, PL_LC_HEAR, PL_LC_OKEYS = 8 };   /* (PL_LC_OKEYS + a stage-off
                                          * keys' lane, 8-23) */
static void pl_v_lc(pl_voice_t *v, uint32_t lc)
{
    v->lc = (uint8_t)lc;
    if (lc)
        v->m_last = 4096;
}

/* ---- what plays: the song and its patterns, from the store or from another source (LOOPS) ---- */
static int pl_rec_song(rec_song_t *s) { return pl_src ? pl_src->song(s) : rec_song(pl_song, s); }
static int pl_rec_pattern(uint8_t num, rec_pat_t *pt) { return pl_src ? pl_src->pattern(num, pt) : rec_pattern(num, pt); }

static void pl_src_insts(void)           /* a source's tracks' sounds (LOOPS: a loop's; its cells name none) */
{
    uint32_t t;
    for (t = 0; t < PL_NCH && pl_src && pl_src->track_inst; t++) {
        pl_inst_t in;
        pl_chan_t *ch = &pl_ch[t];
        if (!pl_src->track_inst((int)t, &in))
            continue;
        if (!ch->has_ins || in.cart != ch->ins.cart || in.slot != ch->ins.slot)
            ch->np = 0;
        ch->ins = in;
        ch->has_ins = 1;
    }
}

/* ---- patterns: the replay's cells ---- */
static void pl_cell_none(rec_cell_t *c)
{
    c->has = 0;
    c->n = 0;
}

/* pattern num's row `row` into cells (the tracks it has; the rest empty): for FUSION rows, read whole. The
 * last two patterns' layouts are kept (a FUSION track plays one pattern note after note) */
static struct {
    int16_t num;
    rec_pat_t pt;
} pl_fpat[2];                            /* (num -1 at player_init: pl_carts_forget) */
static uint8_t pl_fpat_next;

static void pl_fpat_forget(void) { pl_fpat[0].num = pl_fpat[1].num = -1; }
static rec_cell_t pl_fcells[PL_NCH];     /* a FUSION row's layers as read (one at a time: the keys', a trigger's, a
                                          * waiting layer's) */

static uint32_t pl_row_of(uint8_t num, uint32_t row, rec_cell_t *cells)
{
    rec_pat_t *pt = 0;
    uint32_t t;
    for (t = 0; t < PL_NCH; t++)
        pl_cell_none(&cells[t]);
    for (t = 0; t < 2u; t++)
        if (pl_fpat[t].num == num)
            pt = &pl_fpat[t].pt;
    if (!pt) {
        pt = &pl_fpat[pl_fpat_next].pt;
        pl_fpat[pl_fpat_next].num = -1;
        if (rec_pattern(num, pt))
            return 0;
        pl_fpat[pl_fpat_next].num = num;
        pl_fpat_next ^= 1u;
    }
    if (row >= pt->rows)
        return 0;
    for (t = 0; t < pt->ntrk; t++) {
        rec_cur_t c;
        rec_cur_set(&c, pt->trk[t]);
        rec_cur_at(&c, (int)row, &cells[t]);
    }
    return pt->ntrk;
}

/* ---- FUSION ---- */
/* a FUSION instrument's row for note (its layers' cells); its tracks, 0: none */
static uint32_t pl_fusion_row(pl_inst_t f, uint32_t note, rec_cell_t *cells)
{
    const rec_cart_t *c = pl_cart(f.cart);
    const uint8_t *slot = c && c->kind == REC_FUSION ? rec_slot(c, f.slot, 0) : 0;   /* (a FUSION's: never packed) */
    uint32_t n;
    if (!slot || note < 12u || note > 127u)
        return 0;
    n = pl_row_of(rec_fusion_pattern(slot), note, cells);
    return n < PL_NLAYER ? n : PL_NLAYER;
}

/* a FUSION layer's delay (its EDx: ticks), 0 none */
static uint32_t pl_layer_delay(const rec_cell_t *c)
{
    uint32_t k;
    for (k = 0; k < c->n; k++)
        if (c->cmd[k][0] == 0x0Eu && (c->cmd[k][1] >> 4) == 0xDu)
            return c->cmd[k][1] & 15u;
    return 0;
}

/* layer c of FUSION instrument f's note on a new voice (who: a song's track, + PL_LC_WHO on LOOPS' stage's column; a
 * key's note): its note, instrument, volume and parameters, at the FUSION slot's LEVEL; 0 if it has none. at: the
 * ticks since the note's start (its EDx); a song's layer with ECx is cut x ticks after the note's start (at or before
 * at: it never sounds). No nesting: a layer naming a FUSION instrument is silent */
static PLAT_COLD pl_voice_t *pl_layer_on(uint32_t use, uint32_t who, pl_inst_t f, const rec_cell_t *c, uint32_t pan,
                               uint32_t at)
{
    uint8_t pc[4], pv[4];
    uint32_t k, np = 0, e, nn = 0;
    int32_t cut = -1;
    pl_voice_t *v;
    pl_inst_t in;
    if (!(c->has & RC_NOTE) || c->note == REC_NOTE_OFF || !(c->has & RC_INS))
        return 0;
    in.cart = c->cart;
    in.slot = c->slot;
    e = pl_engine(in);
    if (e == EN_NONE || e == EN_FUS)
        return 0;
    for (k = 0; k < c->n; k++)
        if (c->cmd[k][0] >= 0x40u && c->cmd[k][0] < 0x80u) {
            pc[np] = c->cmd[k][0];
            pv[np++] = c->cmd[k][1];
        } else if (c->cmd[k][0] == 0x0Eu && (c->cmd[k][1] >> 4) == 0xCu) {
            cut = (int32_t)(c->cmd[k][1] & 15u);
        } else if (c->cmd[k][0] >= 0xD4u && c->cmd[k][0] <= 0xD7u) {
            nn = c->cmd[k][0] - 0xD3u;   /* (NEW NOTE: this layer's) */
        }
    if (use == PV_SONG && cut >= 0 && (uint32_t)cut <= at)
        return 0;
#ifdef PL_TEST_TRIGGER
    if (use == PV_SONG)
        PL_TEST_TRIGGER(who & ~PL_LC_WHO, c->note, in);
#endif
    v = pl_alloc(use == PV_SONG ? (int)who : -1, e);   /* (who + PL_LC_WHO: the stage's column's) */
    if (!pl_voice_on(v, use, who & ~PL_LC_WHO, in, c->note, c->has & RC_VOL ? c->vol : 127u, pan, 0, pl_level_q12(f),
                     pc, pv, np, 0))
        return 0;
    if (use == PV_SONG && cut >= 0)
        v->lcut = (uint8_t)((uint32_t)cut - at);
    if (use == PV_SONG && e != EN_TB)    /* (a song's layer: its place in its row, its cell read again at its return;
                                          * its NEW NOTE) */
        v->acc = (uint8_t)((c - pl_fcells + 1) | nn << 4);
    return v;
}

static __attribute__((noinline)) PLAT_COLD void pl_v_fade(pl_voice_t *v)   /* NN_FAD: a tick's share down */
{
    v->gain = v->gain * (int32_t)(v->lcut - 1u) / (int32_t)v->lcut;   /* (Q12 levels: no overflow) */
    if (v->engine == EN_JUNO && v->place != PL_NO_ENG)
        juno_level(&PL_E(v)->u.ju, v->gain);
}

/* a tick on for the layers' ECx and NEW NOTE's fades (FAD: its level down by a tick's share of what is left, so it
 * reaches 0 at its last tick, then cut) */
static void pl_layer_cuts(void)
{
    uint32_t i;
    for (i = 0; i < PL_NV; i++) {        /* (the current replay's: each counts its own ticks) */
        pl_voice_t *v = &pl_v[i];
        if (!v->lcut || (v->use == PV_SONG && (v->who >> 4 & 1u) != pl_cur->k))
            continue;
        if (PL_RARE(v->acc & PL_ACC_FADE))
            pl_v_fade(v);
        if (!--v->lcut)
            pl_v_cut_soon(v);
    }
}

/* ---- the keys ---- */
static uint8_t pl_keys[8], pl_nkeys;     /* the keys down, oldest first (a 303 slides back to the last) */
static uint16_t pl_kgain[8];             /* ... each one's pressure (player_key_press): its notes' level x it / 256 */
static PLAT_COLD void pl_keys_add(uint32_t note)
{
    if (pl_nkeys < sizeof pl_keys) {
        pl_kgain[pl_nkeys] = 256;
        pl_keys[pl_nkeys++] = (uint8_t)note;
    }
}
static PLAT_COLD void pl_keys_drop(uint32_t note)
{
    uint32_t i, k;
    for (i = k = 0; i < pl_nkeys; i++)
        if (pl_keys[i] != note) {
            pl_kgain[k] = pl_kgain[i];
            pl_keys[k++] = pl_keys[i];
        }
    pl_nkeys = (uint8_t)k;
}
/* a key note's voices' dyn (pl_v_level): its pressure's gain, Q12 (4096: none, or not a key down) */
static int32_t pl_key_dyn(uint32_t note)
{
    uint32_t i;
    for (i = 0; i < pl_nkeys; i++)
        if (pl_keys[i] == note)
            return (int32_t)pl_kgain[i] << 4;
    return 4096;
}
static uint8_t pl_kfire;                 /* the keys started a note since the last block (FILTER's envelope) */
static int32_t pl_key_bend;              /* MIDI's pitch bend on the keys, 1/64 semitones */

/* ---- the keys' FUSION notes: their layers' tick commands. A key's row has no length of its own: its ticks count
 * from the press, at the tempo of what plays, for as long as the key is down (as the playground's): EDx starts a
 * layer x ticks late, ECx cuts it at tick x (at or before its start: it never sounds), E9x starts it again every
 * x ticks, 0xy arpeggiates it (its note, + x, + y semitones, a tick each), Axy slides its volume (x up, y down, 2
 * a tick, but on its starts). A song's FUSION cell whose row has E9x, 0xy or Axy runs here too (pl_sf), its ticks
 * from the note's start at its replay's tempo, for as long as the track's note sounds (its next note, a note off or
 * a cut stop them: specs/files/patterns.md#fusion-patterns); one with EDx and ECx alone keeps its own way (pl_pending,
 * pl_layer_cuts: the replay's ticks). */
#define PL_KF 4u                         /* key notes running at once (a fifth: the oldest gives way, sounding on) */
#define PL_SF 4u                         /* songs' FUSION notes with tick commands running at once (the same) */
#define PL_KL_NONE 0xFFu
typedef struct {
    int8_t v;                            /* its voice (-1: none) */
    uint8_t d, cut, rt, arp, sl, vol;    /* EDx; ECx (PL_KL_NONE: none); E9x; 0xy; Axy; its volume now */
    uint8_t done;                        /* cut, never to sound, or its voice taken by another note */
    uint16_t age;                        /* its voice's start (so a voice taken since is not its) */
} pl_kl_t;
typedef struct {
    uint8_t on, who, row, n;             /* who: the key's (a PV_KEY voice's who) or the track's (PV_SONG's: t + its
                                          * replay's 16); row: its note; n: its layers */
    uint8_t use, gen;                    /* PV_KEY or PV_SONG; a song's: its track's note (the voices' gen) */
    uint8_t lane;                        /* a loop's lane's (LOOPS: its lanes each their own), else 0xFF */
    pl_inst_t in;                        /* the FUSION instrument */
    uint16_t tick;                       /* ticks since the press */
    uint32_t q16;                        /* frames into this tick, Q16 */
    pl_kl_t l[PL_NLAYER];
} pl_fn_t;
static pl_fn_t pl_kf[PL_KF], pl_sf[PL_SF];

static pl_voice_t *pl_kl_voice(const pl_kl_t *l, const pl_fn_t *fn)   /* the layer's voice, while it is still its */
{
    pl_voice_t *v = l->v >= 0 ? &pl_v[l->v] : 0;
    return v && v->use == fn->use && v->who == fn->who && (uint16_t)v->age == l->age ? v : 0;
}

static PLAT_COLD uint32_t pl_ln_lc(uint32_t i);
static PLAT_COLD int32_t pl_fn_dyn(const pl_fn_t *fn);
static void pl_kl_start(pl_fn_t *fn, uint32_t k, const rec_cell_t *c)   /* layer k of FUSION note fn starts (again) */
{
    pl_kl_t *l = &fn->l[k];
    pl_voice_t *v = pl_kl_voice(l, fn);
    int key = fn->use == PV_KEY;
    if (v)
        pl_v_cut_soon(v);                /* (E9x: its last start fades out over a block) */
    pl_alloc_k = key ? -1 : (int8_t)(fn->who >> 4 & 1u);   /* (the keys ask, or the track's replay) */
    v = pl_layer_on(fn->use, fn->who | (PL_RARE(fn->lane != 0xFFu) && pl_ln_lc(fn->lane) ? PL_LC_WHO : 0u), fn->in, c,
                    key ? 128u : (uint32_t)PL_CH(fn->who).pan, 0);
    l->v = v ? (int8_t)(v - pl_v) : -1;
    if (!v) {
        l->done = 1;
        return;
    }
    l->age = (uint16_t)v->age;
    l->vol = (uint8_t)(c->has & RC_VOL ? c->vol : 127u);
    if (!key) {                          /* (a song's: its track's note, its ECx this runner's; its track's volume and
                                          * bend at once, as pl_track_follow has them at the next tick) */
        v->gen = fn->gen;
        v->lcut = 0;
        if (PL_RARE(fn->lane != 0xFFu))  /* (a loop's lane's: the stage's column, the stage's and the preview's) */
            pl_v_lc(v, pl_ln_lc(fn->lane));
        pl_v_level(v, pl_fn_dyn(fn));
        pl_v_pitch(v, PL_CH(fn->who).bend + PL_MCTX(fn->who >> 4)->key64 + v->arp64);
    } else if (pl_key_bend) {
        pl_v_pitch(v, pl_key_bend);
    }
}

/* a layer's volume now (Axy), as pl_voice_on's: a song's under its track's volume, as pl_track_follow has it */
static void pl_kl_vol(pl_voice_t *v, const pl_fn_t *fn, uint32_t vol)
{
    int32_t lq = pl_level_q12(fn->in), trim = pl_level_q12(v->inst);
    int32_t lvl = v->engine == EN_JUNO ? lq : (int32_t)(((int64_t)trim * lq) >> 12);
    v->lvl = (lvl > 65535 ? 65535 : lvl) * (int32_t)vol / 127;
    pl_v_level(v, fn->use == PV_KEY ? pl_key_dyn(fn->who) : pl_fn_dyn(fn));
}

static PLAT_COLD void pl_kf_tick(pl_fn_t *fn)   /* FUSION note fn's tick (fn->tick): its layers' commands */
{
    rec_cell_t *cells = pl_fcells;
    uint32_t n = fn->tick, k, got = 0, more = 0;
    for (k = 0; k < fn->n; k++) {
        pl_kl_t *l = &fn->l[k];
        pl_voice_t *v;
        if (l->done)
            continue;
        if (n < l->d) {
            more = 1;
            continue;
        }
        if (l->cut != PL_KL_NONE && n >= l->cut) {      /* ECx, before any start (at or before its EDx: silent) */
            if ((v = pl_kl_voice(l, fn)) != 0)
                pl_v_cut_soon(v);
            l->done = 1;
            continue;
        }
        if (n == l->d || (l->rt && (n - l->d) % l->rt == 0u)) {
            if (!got)                    /* (its row read again: what was read at the press is gone by now) */
                got = pl_fusion_row(fn->in, fn->row, cells) + 1u;
            if (k + 1u >= got) {
                l->done = 1;
                continue;
            }
            pl_kl_start(fn, k, &cells[k]);
            if (l->done)
                continue;
        } else if ((v = pl_kl_voice(l, fn)) != 0) {
            if (l->sl) {
                int32_t x = (int32_t)l->vol + 2 * ((int32_t)(l->sl >> 4) - (int32_t)(l->sl & 15u));
                l->vol = (uint8_t)(x < 0 ? 0 : x > 127 ? 127 : x);
                pl_kl_vol(v, fn, l->vol);
            }
            if (l->arp) {
                uint32_t s = (n - l->d) % 3u;
                int32_t a = 64 * (int32_t)(s == 0u ? 0u : s == 1u ? l->arp >> 4 : l->arp & 15u);
                if (fn->use == PV_KEY) {
                    pl_v_pitch(v, pl_key_bend + a);
                } else {                 /* (a song's: on its track's bend and its replay's KEY, as pl_track_follow) */
                    v->arp64 = (int16_t)a;
                    pl_v_pitch(v, PL_CH(fn->who).bend + PL_MCTX(fn->who >> 4)->key64 + a);
                }
            }
        } else {
            l->done = 1;                 /* (its voice taken by another note) */
            continue;
        }
        if (l->rt || l->arp || l->sl || l->cut != PL_KL_NONE)
            more = 1;
    }
    if (!more)                           /* (nothing more to come: its slot free) */
        fn->on = 0;
}

/* a FUSION note's row's layers, tick 0, in pool fs (n of them: the keys' or the songs'); who's own (a loop's lane's
 * own: lane, else 0xFF), else a free one, else the oldest gives way */
static PLAT_COLD void pl_fn_on(pl_fn_t *fs, uint32_t nfs, uint32_t use, uint32_t who, uint32_t gen, pl_inst_t in, uint32_t row,
                     uint32_t lane)
{
    uint32_t f, k, j, n = pl_fusion_row(in, row, pl_fcells);
    for (f = 0; f < nfs && !(fs[f].on && fs[f].who == who && fs[f].lane == lane); f++)
        ;
    if (f == nfs)
        for (f = 0; f < nfs && fs[f].on; f++)
            ;
    if (f == nfs)                        /* all running: the oldest gives way */
        for (f = k = 0; k < nfs; k++)
            if (fs[k].tick > fs[f].tick)
                f = k;
    pl_fn_t *fn = &fs[f];
    fn->on = 1;
    fn->who = (uint8_t)who;
    fn->use = (uint8_t)use;
    fn->gen = (uint8_t)gen;
    fn->lane = (uint8_t)lane;
    fn->row = (uint8_t)row;
    fn->in = in;
    fn->n = (uint8_t)n;
    fn->tick = 0;
    fn->q16 = 0;
    for (k = 0; k < n; k++) {
        const rec_cell_t *c = &pl_fcells[k];
        pl_kl_t *l = &fn->l[k];
        l->v = -1;
        l->done = 0;
        l->d = l->rt = l->arp = l->sl = 0;
        l->cut = PL_KL_NONE;
        l->vol = (uint8_t)(c->has & RC_VOL ? c->vol : 127u);
        for (j = 0; j < c->n; j++) {
            uint32_t code = c->cmd[j][0], val = c->cmd[j][1];
            if (code == 0x0Eu && val >> 4 == 0xDu)
                l->d = (uint8_t)(val & 15u);
            else if (code == 0x0Eu && val >> 4 == 0xCu)
                l->cut = (uint8_t)(val & 15u);
            else if (code == 0x0Eu && val >> 4 == 0x9u)
                l->rt = (uint8_t)(val & 15u);
            else if (code == 0x00u)
                l->arp = (uint8_t)val;
            else if (code == 0x0Au)
                l->sl = (uint8_t)val;
        }
    }
    pl_kf_tick(fn);
}
static void pl_kf_on(uint32_t who, pl_inst_t in, uint32_t row)   /* key who's FUSION note */
{
    pl_fn_on(pl_kf, PL_KF, PV_KEY, who, 0, in, row, 0xFFu);
}

static PLAT_COLD void pl_kf_off(int who)   /* key who let go (-1: all): its ticks stop; a layer still to start never does */
{
    uint32_t f;
    for (f = 0; f < PL_KF; f++)
        if (who < 0 || pl_kf[f].who == (uint32_t)who)
            pl_kf[f].on = 0;
}
/* a song's: track who's FUSION note ends (its next note, a note off, a cut: its ticks stop); -1 every one of replay
 * k's (k 2: both) */
static PLAT_COLD void pl_sf_off(int who, uint32_t k)   /* (per note: one copy, called; its loop unrolled at 8 sites
                                                        * was 300 B) */
{
    uint32_t f;
    for (f = 0; f < PL_SF; f++)
        if (who >= 0 ? pl_sf[f].who == (uint32_t)who : k > 1u || (pl_sf[f].who >> 4 & 1u) == k)
            pl_sf[f].on = 0;
}
static PLAT_COLD void pl_sf_lane_off(uint32_t lane) /* a loop's lane's FUSION note ends (LOOPS' lanes) */
{
    uint32_t f;
    for (f = 0; f < PL_SF; f++)
        if (pl_sf[f].lane == lane)
            pl_sf[f].on = 0;
}

static __attribute__((noinline)) void pl_kf_run(pl_fn_t *fn, uint32_t len)   /* (one sounding: out of the way) */
{
    fn->q16 += PL_BLOCK << 16;
    while (fn->on && fn->q16 >= len) {
        fn->q16 -= len;
        if (fn->tick < 0xFFFFu)
            fn->tick++;
        pl_kf_tick(fn);
    }
}
static void pl_kf_block(void)            /* a block on: the key notes' ticks due, at the tempo of what plays; the
                                          * songs' at their replay's */
{
    uint32_t f, len = pl_tick_q16 > (64u << 16) ? pl_tick_q16 : 882u << 16;
    for (f = 0; f < PL_KF; f++)
        if (PL_RARE(pl_kf[f].on))
            pl_kf_run(&pl_kf[f], len);
    for (f = 0; f < PL_SF; f++)          /* (as long as its note sounds, paused too: as the keys') */
        if (PL_RARE(pl_sf[f].on)) {
            uint32_t sl = PL_MCTX(pl_sf[f].who >> 4)->tick_q16;
            pl_kf_run(&pl_sf[f], sl > (64u << 16) ? sl : 882u << 16);
        }
}

/* the tap: a key's note (who: its key, or the arpeggiator), told only given an engine of the count; its end */
static PLAT_COLD int pl_tap_on(const pl_voice_t *v) { return v != 0 && pl_v_voiced(v); }
/* a TB-303 voice's note on to `note` (its slide there; a start still waiting for a fade starts there: its voice's note) */
static void pl_tb_slide(pl_voice_t *v, uint32_t note, uint32_t acc)
{
    v->note = v->key = (uint8_t)note;
    if (v->place != PL_NO_ENG)
        tb_slide_to(&PL_E(v)->u.tb, (int)note, (int)acc);
    else
        v->acc = (uint8_t)acc;
}
static PLAT_COLD void pl_tap_key(uint32_t who, uint32_t note, uint32_t vel, pl_inst_t in, int voiced)
{
    if (voiced)
        pl_tap_put(PT_KEY, note, vel ? vel : 127u, 0, who, PT_KEYCH, PL_TAP_IN(in));
}
static PLAT_COLD void pl_tap_keyup(uint32_t who)
{
    pl_tap_put(PT_KEY, PT_OFF, 0, 0, who, PT_KEYCH, 0);
}
static PLAT_COLD void pl_key_off(uint8_t note)   /* (the keys' note on and off, the arpeggio's: requests, per note:
                                                 * one copy each, called) */
{
    uint32_t i;
    pl_keys_drop(note);
    pl_kf_off(note);                     /* (a FUSION note's ticks stop with it) */
    if (PL_RARE(pl_tap_q != 0))
        pl_tap_keyup(note);
    for (i = 0; i < PL_NV; i++) {
        pl_voice_t *v = &pl_v[i];
        if (v->use != PV_KEY || v->who != note || !v->held)
            continue;
        if (v->engine == EN_TB && pl_nkeys) {   /* a 303 with keys still down: back to the last of them */
            v->who = pl_keys[pl_nkeys - 1u];
            pl_tb_slide(v, v->who, 0);
            pl_v_level(v, pl_key_dyn(v->who));   /* (that key's pressure now) */
        } else {
            pl_v_off(v);
        }
    }
}

static PLAT_COLD void pl_key_on(uint8_t note, pl_inst_t in, uint8_t vel)
{
    pl_alloc_k = -1;                     /* (the keys ask) */
    uint32_t i, e = pl_engine(in);
    pl_keys_add(note);
    if (e != EN_NONE)
        pl_kfire = 1;                    /* (FILTER's envelope, SOURCE KEYS) */
    if (e == EN_FUS) {                   /* its layers, their ticks from the press */
        pl_kf_on(note, in, note);
        if (PL_RARE(pl_tap_q != 0))
            pl_tap_key(note, note, vel, in, 1);
        return;
    }
    if (e == EN_NONE)
        return;
    if (e == EN_TB)                      /* a 303 sounding on the keys: legato, it slides there */
        for (i = 0; i < PL_NV; i++) {
            pl_voice_t *v = &pl_v[i];
            if (v->use == PV_KEY && v->engine == EN_TB && v->held && v->inst.cart == in.cart && v->inst.slot == in.slot) {
                v->who = note;
                pl_tb_slide(v, note, 0);
                pl_v_level(v, 4096);     /* (the new key's pressure: none yet) */
                return;
            }
        }
    {
        pl_voice_t *v = pl_alloc(-1, e);
        if (pl_voice_on(v, PV_KEY, note, in, note, vel ? vel : 127u, 128, 0, 4096, 0, 0, 0, 0) && pl_key_bend)
            pl_v_pitch(v, pl_key_bend);  /* (MIDI's pitch bend, as it stands) */
        if (PL_RARE(pl_tap_q != 0))
            pl_tap_key(note, note, vel, in, pl_tap_on(v));
    }
}

/* MIDI's pitch bend: the keys' sounding notes, and those to come, bent by pl_key_bend / 64 semitones */
static void pl_keys_bend(int32_t bend64)
{
    uint32_t i;
    pl_key_bend = bend64;
    for (i = 0; i < PL_NV; i++)
        if (pl_v[i].use == PV_KEY && pl_v[i].engine != EN_FUS)
            pl_v_pitch(&pl_v[i], bend64);
}

static void pl_keys_release(void)
{
    uint32_t i;
    pl_nkeys = 0;
    pl_kf_off(-1);
    for (i = 0; i < PL_NV; i++)
        if (pl_v[i].use == PV_KEY && pl_v[i].held)
            pl_v_off(&pl_v[i]);
}

/* ---- the arpeggiator (player.h): its notes sound on the keys' voices as one more key, PL_ARP_WHO ---- */
#define PL_ARP_WHO 0xFFu
static const char *const PL_RHYTHMS[10] = {"#", "#_", "#__", "#___", "##_", "###_", "##__", "#_##_", "#_______",
                                           "#_______________"};
static struct {
    uint8_t on, rhythm, pattern, latch, n, vel, sounding;
    uint8_t notes[8];                    /* in the order played */
    pl_inst_t inst;
    uint32_t k, i;                       /* notes played; the rhythm's steps */
    int32_t t, off;                      /* frames to its next step; to its sounding note's end */
    uint32_t seed;
} pl_arp;

static PLAT_COLD void pl_arp_silence(void)
{
    uint32_t i;
    pl_kf_off(PL_ARP_WHO);
    if (PL_RARE(pl_tap_q != 0))
        pl_tap_keyup(PL_ARP_WHO);
    for (i = 0; i < PL_NV; i++)
        if (pl_v[i].use == PV_KEY && pl_v[i].who == PL_ARP_WHO && pl_v[i].held)
            pl_v_off(&pl_v[i]);
    pl_arp.sounding = 0;
}

static void pl_arp_keep(uint32_t most)   /* the oldest go past `most` */
{
    while (pl_arp.n > most) {
        uint32_t i;
        for (i = 1; i < pl_arp.n; i++)
            pl_arp.notes[i - 1u] = pl_arp.notes[i];
        pl_arp.n--;
    }
}

static void pl_arp_add(uint8_t note, int alone)
{
    uint32_t i;
    if (alone && pl_arp.latch)           /* (a key with none held: a new set) */
        pl_arp.n = 0;
    for (i = 0; i < pl_arp.n; i++)
        if (pl_arp.notes[i] == note)
            return;
    pl_arp_keep(sizeof pl_arp.notes - 1u);
    pl_arp.notes[pl_arp.n++] = note;
    if (pl_arp.latch)
        pl_arp_keep(pl_arp.latch);
}

static void pl_arp_lift(uint8_t note)    /* its key let go: with the latch OFF, the note goes */
{
    uint32_t i, k;
    if (pl_arp.latch)
        return;
    for (i = k = 0; i < pl_arp.n; i++)
        if (pl_arp.notes[i] != note)
            pl_arp.notes[k++] = pl_arp.notes[i];
    pl_arp.n = (uint8_t)k;
}

static uint8_t pl_arp_next(void)         /* the next note in the pattern */
{
    uint8_t up[8], seq[16];
    uint32_t n = pl_arp.n, i, j, m = 0;
    for (i = 0; i < n; i++)              /* (sorted up) */
        up[i] = pl_arp.notes[i];
    for (i = 1; i < n; i++)
        for (j = i; j > 0 && up[j - 1u] > up[j]; j--) {
            uint8_t x = up[j];
            up[j] = up[j - 1u];
            up[j - 1u] = x;
        }
    if (pl_arp.pattern == PL_ARP_RANDOM) {
        pl_arp.seed = pl_arp.seed * 1103515245u + 12345u;
        return up[(pl_arp.seed >> 16) % n];
    }
    if (pl_arp.pattern == PL_ARP_PLAYED)
        return pl_arp.notes[pl_arp.k % n];
    for (i = 0; i < n; i++)
        seq[m++] = pl_arp.pattern == PL_ARP_DOWN ? up[n - 1u - i] : up[i];
    if (pl_arp.pattern == PL_ARP_UPDOWN)
        for (i = n >= 2u ? n - 2u : 0u; i >= 1u && i < n; i--)
            seq[m++] = up[i];
    return seq[pl_arp.k % m];
}

static PLAT_COLD void pl_arp_sound(uint8_t note)   /* a note of the arpeggio, the last key's instrument */
{
    pl_inst_t in = pl_arp.inst;
    uint32_t e = pl_engine(in);
    pl_alloc_k = -1;                     /* (the keys ask) */
    if (e != EN_NONE)
        pl_kfire = 1;                    /* (FILTER's envelope, SOURCE KEYS) */
    if (e == EN_FUS) {
        pl_kf_on(PL_ARP_WHO, in, note);
    } else if (e != EN_NONE) {
        pl_voice_t *v = pl_alloc(-1, e);
        pl_voice_on(v, PV_KEY, PL_ARP_WHO, in, note, pl_arp.vel ? pl_arp.vel : 127u, 128, 0, 4096, 0, 0, 0, 0);
        if (PL_RARE(pl_tap_q != 0))
            pl_tap_key(PL_ARP_WHO, note, pl_arp.vel, in, pl_tap_on(v));
    }
    pl_arp.sounding = 1;
}

static __attribute__((noinline)) void pl_arp_run(void)   /* (on: out of the way of the blocks without it) */
{
    int32_t row;
    const char *rh;
    uint32_t len;
    row = (int32_t)(fx_clk.beat_frames / (fx_clk.rpb ? fx_clk.rpb : 4u));
    rh = PL_RHYTHMS[pl_arp.rhythm < 10u ? pl_arp.rhythm : 3u];
    len = (uint32_t)strlen(rh);
    if (pl_arp.sounding && (pl_arp.off -= (int32_t)PL_BLOCK) <= 0)
        pl_arp_silence();
    if (!pl_arp.n) {                     /* (no notes: it waits for a key, from its rhythm's start) */
        pl_arp.t = 0;
        pl_arp.i = 0;
        return;
    }
    pl_arp.t -= (int32_t)PL_BLOCK;
    while (pl_arp.t <= 0) {
        if (rh[pl_arp.i % len] == '#') {
            pl_arp_silence();
            pl_arp_sound(pl_arp_next());
            pl_arp.k++;
            pl_arp.off = row * 9 / 10;
        }
        pl_arp.i++;
        pl_arp.t += row > (int32_t)PL_BLOCK ? row : (int32_t)PL_BLOCK;
    }
}
static void pl_arp_block(void)           /* a block on: its steps, a row each at the tempo now */
{
    if (PL_RARE(pl_arp.on))              /* (off: every block costs nothing) */
        pl_arp_run();
}

static void pl_arp_set(uint8_t on, uint8_t rhythm, uint8_t pattern, uint8_t latch)
{
    uint32_t i;
    if (on && !pl_arp.on) {              /* the keys held become its notes (no longer sounding as keys) */
        pl_arp.n = 0;
        for (i = 0; i < pl_nkeys && i < sizeof pl_arp.notes; i++)
            pl_arp.notes[pl_arp.n++] = pl_keys[i];
        for (i = 0; i < PL_NV; i++)
            if (pl_v[i].use == PV_KEY && pl_v[i].who != PL_ARP_WHO && pl_v[i].held)
                pl_v_off(&pl_v[i]);
        pl_arp.k = pl_arp.i = 0;
        pl_arp.t = 0;
        pl_arp.seed = 0x2545F491u;
    }
    if (!on && pl_arp.on)
        pl_arp_silence();
    pl_arp.on = on;
    pl_arp.rhythm = rhythm;
    pl_arp.pattern = pattern;
    pl_arp.latch = latch > 8u ? 8u : latch;
    if (pl_arp.latch) {                  /* (fewer kept: the oldest go; OFF: only the keys held stay) */
        pl_arp_keep(pl_arp.latch);
    } else {
        uint32_t k = 0, j;
        for (i = 0; i < pl_arp.n; i++)
            for (j = 0; j < pl_nkeys; j++)
                if (pl_keys[j] == pl_arp.notes[i]) {
                    pl_arp.notes[k++] = pl_arp.notes[i];
                    break;
                }
        pl_arp.n = (uint8_t)k;
    }
}

/* ---- LOOPS' lanes (player.h): their state. A lanes source (pl_source_t.lanes) plays on the second replay, which keeps
 * the time alone; loop i is its track i, read from a view of the store's loops (pl_lp: instrument, base, repeats, SHIFT,
 * its stream's cursor), taken at the loops' start and again at every edit of them (player_store_watch). Each loop has 4
 * lanes, each holding a note as a key does, its voices the track's with a gen of their own (the lane in bits 0-1, 4 the
 * preview's and the stage's, the lane's notes counted above), so the track's mix, mute, DUCK and the pool treat them as
 * any track's and only the lane ends them. The pattern recorder's preview is a loop more (PL_LPV, its lanes after the
 * loops'), its notes from its grid; the stage 4 more (PL_LPS), its notes the store's stage's, and its keys 4 more
 * (PL_LPT), their notes asked for; the keys while the stage is off 16 more (PL_LPO: PL_LP_STAGE_KEYS' lanes 4-19), their
 * notes asked for. A lane's place is 4 x the player.h loop number + its lane (16 the preview, 17 the stage, 18 its keys,
 * then the stage-off keys'). The preview's, the stage's and its keys' voices are their track's with the stage's column's
 * mark (pl_v_lc: no mute), told apart by it; the stage-off keys' each lane a mark of its own (PL_LC_OKEYS + its lane:
 * their gens are counted as the other lanes', so the mark keeps their voices apart). ---- */
#define PL_LPV 16u                       /* the preview's place among the loops */
#define PL_LPS (4u * PL_LPV + 4u)        /* the stage's first lane */
#define PL_LPT (PL_LPS + 4u)             /* the keys on the stage: their first lane (player.h's PL_LP_STAGE_KEYS' 4) */
#define PL_LPO (PL_LPT + 4u)             /* the keys while the stage is off: their first lane (PL_LP_STAGE_KEYS' lanes 4-19) */
#define PL_NLN (PL_LPO + PL_LP_OFF_LANES)   /* the lanes: 4 a loop, the preview's, the stage's, its keys', the stage-off keys'
                                          * 16 (92: within pl_lpb / pl_lpg's 3 words) */
#define PL_LPQ 16u                       /* notes asked for at rows ahead (player_lp_note) */
#define PL_LANES_SRC(c) ((c)->src && (c)->src->lanes)   /* replay c plays a lanes source */
enum { LF_ACC = 1, LF_SLD = 2, LF_LEG = 4 };   /* a note's ACC, its SLD (a TB-303's), its LEG */
typedef struct {
    pl_inst_t in;                        /* its instrument */
    uint8_t base, repeats;               /* its base's rows, its repeat count */
    uint8_t look;                        /* its colour and MONO (with its instrument: another loop in its place) */
    uint8_t shift;                       /* its SHIFT: it plays its row (row - shift) round the length */
    uint8_t cut;                         /* its cut (0 none): the loops' rows from their start go round it */
    rec_cur_t cur;                       /* its stream's cursor */
} pl_lp_t;
typedef struct {
    uint8_t note;                        /* its note (0: none sounding) */
    uint8_t gen;                         /* its voices' gen */
    uint8_t vnote;                       /* the note its voices started at (a glide bends them from it) */
    uint8_t wait;                        /* a note (or an off) waiting for its EDx: ticks left, 0 none; ... */
    uint8_t wnote, wvol, wfl, wglide;    /* ... its note (REC_NOTE_OFF: an off), volume, LF_*, glide */
    uint8_t koff;                        /* a key off (Kxx) due: ticks left, 0 none */
    uint8_t slide;                       /* a TB-303's: its note slides into the next (SLD) */
    uint8_t glide;                       /* a glide (3xx) under way: its xx (1/16 semitone a tick), 0 none */
    int8_t voice;                        /* a TB-303's voice, -1 none */
    int16_t bend, bend_to;               /* the glide: the pitch now and where it goes, against vnote, 1/64 semitones */
    int16_t gate;                        /* a TB-303's gate: blocks it stays open (< 0: till its next note) */
} pl_ln_t;
static pl_lp_t pl_lp[PL_LPV];
static pl_ln_t pl_ln[PL_NLN];
static uint8_t pl_lpn;                   /* the loops in the view */
static uint32_t pl_lpb[3], pl_lpg[3];    /* the lanes with something due each tick (a wait, a key off, a glide), with a
                                          * TB-303's gate open (counted a block) */
static uint32_t pl_lpvg[3];              /* the lanes gliding to a volume alone over its row (pl_lp_ramps, a block at a time;
                                          * to wnote from wvol, no note waiting meanwhile) */
#define PL_LPG_GLIDES (1u << 31)          /* pl_lpg's bit past the lanes' (95): some lane glides (pl_lp_gates' block) */
static uint8_t pl_lp_tk;                 /* the lanes source's ticks into its row (0 at the row's first) */
static uint16_t pl_lp_pass;              /* the loops' passes since they started */
static int16_t pl_lp_last;               /* the loops' row started last (-1: none since their start) */
static struct { uint8_t ln, note, vol, row, delay, glide; } pl_lpq[PL_LPQ];
static uint8_t pl_lpq_n;
static struct { uint16_t eff, bm, bs; uint8_t bar, rows; } pl_lpm;   /* the loops silent; a change waiting for the
                                          * bar line: its mutes, solos, the bar's rows */
static struct { uint8_t on, alone, kpos, krow; uint16_t off[4]; pl_lp_grid_t g; } pl_lpv;   /* the preview, its grid
                                          * (off: each lane's note offs, a bit a step, from its NOTE LENGTH and ties); alone:
                                          * the loops' place kept */
/* the stage (player_lp_stage): its sound, mode, the track whose mix it sounds through, the loop told silent, its rest;
 * MONO's merge (from: the lane whose note sounds, -1 none, as counted from the stage's row 0 up to row `at`, 0xFF not
 * known); its stream's cursor (the store's stage: player_store_watch). (Set by player_init, as pl_lph and
 * pl_lp_last are: no initialisers, nothing of them in the image) */
static struct { pl_inst_t in; uint8_t mono, track, silent, rest, at; int8_t from; rec_cur_t cur; } pl_lps;
static volatile uint8_t pl_lps_keep;     /* (the main loop's: player_lp_stage_end(loop) asked, not yet taken: a stage
                                          * dropped meanwhile keeps its lanes for it) */
static struct { uint16_t pass[4]; uint8_t row[4]; } pl_lph;   /* the stage's lanes held from (pass, row)
                                          * (player_lp_hold; row 0xFF free) */
/* a jump (player_lp_jump): queued (on: landing as the row ends) at row `to`, from row `from` the replay would have played
 * next, back (the last asked for went back: no pass counted); landings counted (n), the last one's row */
static struct { uint8_t on, to, from, back, n, lrow; } pl_lpj;
static pl_lp_grid_t pl_lpv_in;           /* player_lp_preview's (the main loop's: its sequence odd while written) */
static volatile uint32_t pl_lpv_seq;
/* RECORD LIVE's rest (player_lp_rest): on 1 the loops silent while their replay runs on, their place kr; 2 a jump
 * queued (on from their place, or their start: kr), landing at the next row; 3 silent from the next row (zero: their
 * place then their start; kr0, their place given: player_lp_rest_at). Each switch counted (n) with the rows played
 * where it took effect and the loops' row from there (0xFF silent); nat: the row a queued jump takes the place of (the
 * notes asked for it move with it) */
static struct { uint8_t on, kr, kr0, zero, nat, n, row, pend; uint32_t rows; } pl_lpr = {0, 0, 0xFF, 0, 0, 0, 0, 0, 0};
                                         /* (pend: the next pl_start's on: a silent start's 3, its first row silent) */

/* ---- the song through IBXM's replay ---- */
static PLAT_COLD uint32_t pl_key_of(uint32_t note) { return note < 12u ? 1u : note > 107u ? 96u : note - 11u; }

/* the replay's hook: pattern pat's cell (row, chan) as IBXM's note: the key (MIDI - 11; === key off), an
 * instrument (the replay's one: its default volume as the volume when the cell has none, as IBXM sets an
 * instrument's), the volume (0-127 -> 0-64), the tracker effects (code 0x1E, S3M's FINE VIBRATO: IBXM's
 * 0x95) and one volume-column effect; the other commands are the player's (pl_row_start), from pl_cells */
static void pl_gp_load(int pat)          /* the pattern the replay reads: its tracks' cursors at their starts */
{
    uint32_t t;
    int got = !pl_rec_pattern((uint8_t)pat, &pl_gp);
    if (!got)
        pl_gp.ntrk = 0;
    for (t = 0; t < PL_NCH; t++)
        rec_cur_set(&pl_gp_cur[t], t < pl_gp.ntrk ? pl_gp.trk[t] : 0);
    pl_gp_num = got ? pat : -1;          /* (not there: asked again at the next row; a pattern in ROM may come) */
}
/* LEG on cell c's note (commands.md#legato): legato only onto track chan's latest note, held and sounding (a ghost whose
 * end is not due, or in an engine that still sounds it: not a one-shot ended by itself, its engine kept till the next
 * voices pass, nor a ghost of one whose end has come, listed till then), of the row's instrument (the track's until
 * this row: the cell names the same or none) on DX7, JUNO-106, CHIP or a sampler; else a plain note. Not while
 * chasing: the first note heard has its attack */
static __attribute__((noinline)) PLAT_COLD int pl_leg_ok(int chan, const rec_cell_t *c)
{
    const pl_chan_t *ch = &pl_ch[chan];
    uint32_t e, i;
    if (pl_chasing || !(c->has & RC_NOTE) || c->note == REC_NOTE_OFF || !ch->has_ins ||
        ((c->has & RC_INS) && (c->cart != ch->ins.cart || c->slot != ch->ins.slot)))
        return 0;
    e = pl_engine(ch->ins);
    if (e != EN_DX7 && e != EN_JUNO && e != EN_SAMP && e != EN_CHIP)
        return 0;
    for (i = 0; i < PL_NV; i++) {
        const pl_voice_t *v = &pl_v[i];
        if (v->use == PV_SONG && v->who == (uint32_t)chan + pl_tbase && v->gen == ch->gen && v->held && !v->cut &&
            v->inst.cart == ch->ins.cart && v->inst.slot == ch->ins.slot &&
            (v->place == PL_NO_ENG ? !pl_t_due(v->t_end) : pl_e_sounds(&pl_e[v->place])))
            return 1;
    }
    return 0;
}
/* (a cell as IBXM's note, as above: the replay's, and a take's heard at once, pl_take_cell; inlined in both, the
 * replay's reading as it was. LEG, when pl_leg_ok, goes among the effects: IBXM plays it as a slide arriving at once) */
static inline __attribute__((always_inline)) void pl_cell_note(int chan, rec_cell_t *c, struct note *n)
{
    uint32_t k, nfx = 0, leg = 0;
    if (c->has & RC_NOTE)
        n->key = (uint8_t)(c->note == REC_NOTE_OFF ? 97u : pl_key_of(c->note));
    if (pl_src && (c->has & RC_NOTE) && c->note != REC_NOTE_OFF && !(c->has & RC_INS) && pl_ch[chan].has_ins) {
        c->has |= RC_INS;                /* (a source's note plays its track's sound, as an instrument named) */
        c->cart = pl_ch[chan].ins.cart;
        c->slot = pl_ch[chan].ins.slot;
    }
    if ((c->has & RC_INS) && !pl_chasing) {   /* (a chase: the channels' notes are not taken) */
        pl_inst_t in;
        const uint8_t *slot;
        uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
        uint32_t vol = 64;
        in.cart = c->cart;
        in.slot = c->slot;
        n->instrument = 1;
        if (pl_engine(in) == EN_SAMP && pl_engine_at(in, &slot, sb) == EN_SAMP) {   /* (a sampler's: its instrument's
                                          * VOLUME, as pl_sample_of gives it; a built-in's slot never unpacked here) */
            vol = rec_sampler_volume(slot);
            vol = vol > 64u ? 64u : vol;
        }
        n->volume = (uint8_t)(0x10u + vol);
    }
    if (c->has & RC_VOL)
        n->volume = (uint8_t)(0x10u + ((uint32_t)c->vol * 64u + 63u) / 127u);
    for (k = 0; k < c->n; k++) {
        uint32_t code = c->cmd[k][0], v = c->cmd[k][1];
        if (code < 0x24u) {
            code = code == 0x1Eu ? 0x95u : code;
            if (!nfx) {
                n->effect = (uint8_t)code;
                n->param = (uint8_t)v;
            } else if (nfx < 4u) {
                n->fx2[nfx - 1u] = (uint8_t)code;
                n->param2[nfx - 1u] = (uint8_t)v;
            }
            nfx++;
        } else if (code <= 0x2Du && !n->vcol) {
            n->vcol = (uint8_t)((0x60u + (code - 0x24u) * 16u) | (v & 15u));
        } else if (code == 0xD3u) {
            leg = 1;
        }
    }
    if (PL_RARE(leg) && nfx < 4u && pl_leg_ok(chan, c)) {   /* (a cell holds 4 commands, LEG one: a place left) */
        if (!nfx)
            n->effect = 0xD3u;
        else
            n->fx2[nfx - 1u] = 0xD3u;
    }
}
static void pl_cell_get(int pat, int row, int chan, struct note *n)
{
    rec_cell_t *c = &pl_cells[chan];
    if (pat != pl_gp_num)
        pl_gp_load(pat);
    pl_cell_none(c);
    if (chan >= pl_gp.ntrk || !rec_cur_at(&pl_gp_cur[chan], row, c))
        return;
    pl_cell_note(chan, c, n);
}
static PLAT_COLD void pl_get_note(struct module *m, int pat, int row, int chan, struct note *n)
{
    DBG_T(tc);
    (void)m;
    if (PL_RARE(PL_LANES_SRC(pl_cur)))   /* (LOOPS: no cells, the lanes play the notes) */
        return;
    pl_cell_get(pat, row, chan, n);
    PL_DBG_PART(DS_CELLS, tc);           /* (the debug build: REPLAY's reading of the cells) */
}

/* the order played as an IBXM module in IBXM's arena (no samples: one instrument for the replay's rules)
 * (pl_ib_module), and its replay, which starts at its first row, its notes waiting (pl_ib_replay): both at once
 * (pl_ib_build), or a half apart for a DJ deck's start made ready (pl_build_step) */
static PLAT_COLD uint32_t pl_ib_arena(void) { return pl_cur->k && pl_d2 ? 1u : 0u; }
static PLAT_COLD int pl_ib_module(void)
{
    struct module *m;
    struct sample *s;
    uint32_t i, ntrk = 1;
    {                                    /* (its arena: the second deck's own while DJ lends it, else the first's;
                                          * the other replay in the same one gives it up: it is paused) */
        uint32_t a = pl_ib_arena(), o = 1u - pl_cur->k, ao = o && pl_d2 ? 1u : 0u;
        ibxm_arena_use((int)a);
        if (ao == a) {
            pl_ctxs[o].rp = 0;
            if (pl_ctxs[o].state != PS_IDLE && pl_ctxs[o].state != PS_END)
                pl_ctxs[o].state = PS_IDLE;
        }
    }
    ibxm_arena_reset();
    pl_rp = 0;
    pl_gp_num = -1;
    m = ibxm_alloc(1, sizeof *m);
    if (!m)
        return 0;
    m->num_instruments = 1;
    m->num_patterns = 256;
    m->sequence_len = pl_len;
    m->restart_pos = pl_what == PL_LOOP || pl_src ? 0 : pl_sd.loop_from;
    m->default_gvol = pl_sd.gvol;
    m->default_speed = pl_sd.ticks;
    m->default_tempo = pl_sd.tempo;
    m->c2_rate = 8363;
    m->gain = 64;
    m->linear_periods = (pl_sd.flags & RS_LINEAR) != 0;
    m->fast_vol_slides = (pl_sd.flags & RS_FASTVOL) != 0;
    m->get_note = pl_get_note;
    m->fm1_song = 1;
    m->default_panning = ibxm_alloc(IBXM_MAX_CHANNELS, 1);
    m->sequence = ibxm_alloc(256, 1);
    m->patterns = ibxm_alloc(256, sizeof(struct pattern));
    m->instruments = ibxm_alloc(2, sizeof(struct instrument));
    s = ibxm_alloc(2, sizeof(struct sample));
    if (!m->default_panning || !m->sequence || !m->patterns || !m->instruments || !s)
        return 0;
    for (i = 0; i < IBXM_MAX_CHANNELS; i++)
        m->default_panning[i] = pl_sd.mix[i][RM_PAN];
    for (i = 0; i < 256u; i++) {         /* (a pattern not there: 64 empty rows) */
        m->patterns[i].num_channels = 1;
        m->patterns[i].num_rows = 64;
    }
    {
        uint32_t seen[8] = {0};          /* (each pattern's header read once: no stream walked here) */
        for (i = 0; i < pl_len; i++) {
            uint8_t num = pl_order[i], nt;
            uint16_t rows;
            m->sequence[i] = num;
            if (seen[num >> 5] >> (num & 31u) & 1u)
                continue;
            seen[num >> 5] |= 1u << (num & 31u);
            if (pl_src) {
                rec_pat_t pt;
                if (pl_src->pattern(num, &pt))
                    continue;
                nt = pt.ntrk;
                rows = pt.rows;
            } else if (rec_pattern_size(num, &nt, &rows)) {
                continue;
            }
            m->patterns[num].num_channels = nt;
            m->patterns[num].num_rows = (int)rows;
            if (nt > ntrk)
                ntrk = nt;
        }
    }
    m->num_channels = (int)ntrk;
    for (i = 0; i < 2u; i++) {
        struct instrument *in = &m->instruments[i];
        in->num_samples = 1;
        in->key_to_sample = ibxm_no_keys;
        in->vol_env = in->pan_env = &ibxm_no_env;
        in->samples = &s[i];
        s[i].volume = 64;
    }
    pl_mod = m;
    return 1;
}
static int pl_ib_replay(void)
{
    ibxm_arena_use((int)pl_ib_arena());  /* (its module's arena again: another replay may have been built since) */
    pl_rp = new_replay(pl_mod, PLAT_RATE, 0);
    pl_rp_ended = 0;
    return pl_rp != 0;
}
static int pl_ib_build(void) { return pl_ib_module() && pl_ib_replay(); }

/* a replay's tempo as a share of its song's, a turntable's pitch fader, Q16 (pl_tscale: each replay's); the
 * song's tempo commands act scaled with it. DJ's decks set theirs with player_deck_tempo; songs PLAYBACK's speed
 * (player_tempo_share: pl_ps_share, the main loop's request), each song at that share of its own tempo, 1.0 again
 * when anything but a song starts (pl_start); 1.0 for anything else */
static uint32_t pl_ps_share = 65536u;
/* ... and PLAYBACK's K3, the songs' volume (player_song_volume): dB on each song's own level, its voices alone (not
 * the keys'), -24 to +6, -25 OFF; kept and dropped as the speed is */
static int8_t pl_sv_db;
/* SONGS' play mode (player_end_mode): how a song ends while songs play, PL_END_OWN (its AT THE END) when anything but
 * a song starts; PLAY NEXT's next song (the main loop's, kept up), and the one to start at the next half's start */
static uint8_t pl_end_mode = PL_END_OWN, pl_end_next = 0xFF, pl_chain = 0xFF;
/* the FX page's effect under the cursor (player_fx_mine): the hand's alone. Nothing else turns its knobs or switches
 * it (a song's commands, DJ's FX LFO: pl_fx_turn), and a song's start keeps it as it plays (fx_setup_keep) */
static uint8_t pl_mine_e = 0xFF;
static uint64_t pl_mine_codes;
static void pl_fx_turn(uint32_t code, uint32_t v)
{
    if (code == 0xAEu || code == 0xAFu ? v == pl_mine_e : code >= 0x90u && code <= 0xBFu && (pl_mine_codes >> (code - 0x90u) & 1u))
        return;
    fx_cmd((uint8_t)code, (uint8_t)v);
}
/* what the screen edits (player_editing: PL_ED_*): commands never change it */
static uint8_t pl_ed_what;
static uint32_t pl_ed_key;
static int pl_inst_edited(const pl_chan_t *ch)   /* the track's instrument is being edited: no `*` commands for it */
{
    return pl_ed_what == PL_ED_INST && ch->has_ins && ((uint32_t)ch->ins.cart << 8 | ch->ins.slot) == pl_ed_key;
}
static PLAT_COLD uint8_t pl_np(const pl_chan_t *ch) { return pl_inst_edited(ch) ? 0u : ch->np; }   /* (its notes as edited) */
static int pl_mix_edited(uint32_t t) { return pl_ed_what == PL_ED_MIX && (pl_ed_key >> (t + pl_tbase) & 1u); }
static int pl_time_edited(void)          /* it plays at its setup's TICKS A ROW and TEMPO as they change, no Fxx: the loops
                                          * always (a change heard at once, K4's too, not at the length's end: they have no
                                          * Fxx of their own), a song while its properties are open */
{
    if (pl_cur->dj)
        return 0;
    if (pl_src)
        return pl_what == PL_LOOPS;
    return pl_ed_what == PL_ED_TIME && pl_what == PL_SONG && pl_ed_key == pl_song;
}
/* the song's mixer as read again (pl_sd) into its tracks as they play: every byte (all), or those that differ from
 * what the tracks last took (pl_handmix: the bytes changed by hand; one a command set and no hand changed stays); a PAN
 * changed into the replay's channel too, whose pan each tick is (fx.md#the-fx-setup: what you change is what you
 * hear) */
static void pl_mix_apply(int all)
{
    uint32_t t, k;
    for (t = 0; t < PL_NCH; t++)
        for (k = 0; k < RM_N; k++) {
            uint8_t v = pl_sd.mix[t][k];
            if (!all && v == pl_handmix[t][k])
                continue;
            pl_ch[t].mix[k] = v;
            if (k == RM_PAN && v != pl_handmix[t][k]) {
                pl_ch[t].pan = v;
                if (pl_rp)
                    replay_fm1_pan(pl_rp, (int)t, v);
            }
            pl_handmix[t][k] = v;
        }
}
/* SETTINGS' KEYS GAIN (player_keys_gain): dB on every note the keys start (MIDI's as the keys too), -24 to +12 */
static volatile int8_t pl_kg_db;
void player_keys_gain(int db) { pl_kg_db = (int8_t)(db < -24 ? -24 : db > 12 ? 12 : db); }
/* SETTINGS' KEYS (player_keys_dry): the keys heard DRY, past every effect (pl_hkmix) */
static volatile uint8_t pl_keys_dry;
void player_keys_dry(int on) { pl_keys_dry = (uint8_t)(on != 0); }
/* FX MIXER's KEYS column (player_keys_mix): the keys' PAN, DUCK amount and sends as a track's mixer bytes (RM_*; their
 * LEVEL is KEYS GAIN), and their DUCK this block (Q15, pl_levels: the song's replay's) */
static uint8_t pl_kstrip[RM_N] = {0x7F, 0x80, 0, 0x7F, 0x7F, 0x7F};
static int32_t pl_kdk = 32768;
static int32_t pl_kpeak;                 /* the keys' voices' loudest this block (DUCK's SOURCE KEYS) */
/* DUCK's level now (Q15: its source's, 4 x its peak at most full, falling over RELEASE), the song's replay's: FX
 * EDIT's DUCK meter */
int32_t player_duck_env(void) { return pl_ctxs[0].duck_env; }
void player_keys_mix(const uint8_t *mix)
{
    uint32_t i;
    for (i = RM_PAN; i < RM_N; i++)
        pl_kstrip[i] = mix[i];
}
/* LOOPS shown (player_keys_loop): the keys' voices through a loop's mix (pl_klp, its LEVEL too), no KEYS GAIN, no DRY;
 * PL_KMX: the strip the keys go through now */
static uint8_t pl_klp[RM_N];
static volatile uint8_t pl_klp_on;
#define PL_KMX (pl_klp_on ? pl_klp : pl_kstrip)
PLAT_COLD void player_keys_loop(const uint8_t *mix)
{
    uint32_t i;
    if (!mix) {
        pl_klp_on = 0;
        return;
    }
    for (i = 0; i < RM_N; i++)
        pl_klp[i] = mix[i];
    pl_klp_on = 1;
}

/* MIDI's SYNC EXTERNAL (specs/connections.md#clock): the outside clock's tempo, BPM x 10, in place of what
 * plays' own (0: its own); DJ's decks take it through their tempo (the main deck the clock's, its half or double) */
static volatile uint16_t pl_ext_bpm10;
void player_ext_tempo(uint16_t bpm10) { pl_ext_bpm10 = bpm10; }

/* ... and its clocks (player_ext_clock): counted since the master's START or CONTINUE (0: none since), the last
 * one's arrival (plat_ms), the time between two (us). The main loop writes them, odd seq while it does. */
static volatile struct { uint32_t seq, n, at_ms, per_us; } pl_ext;
void player_ext_clock(uint32_t n, uint32_t at_ms, uint32_t per_us)
{
    pl_ext.seq++;
    PL_BARRIER();
    pl_ext.n = n;
    pl_ext.at_ms = at_ms;
    pl_ext.per_us = per_us;
    PL_BARRIER();
    pl_ext.seq++;
}

/* the BPM x 10 a replay plays at in place of its song's own (0: its own): SYNC EXTERNAL's clock; on DJ the main
 * deck the clock's, its half or double, whichever is nearest its song's own (as SYNC picks the right deck's), and
 * a synced right deck that x SYNC's multiple; else a synced right deck's (bpm_fix) */
static uint32_t pl_fix10(void)
{
    const rec_song_t *s = &pl_ctxs[0].sd;
    uint32_t e = pl_ext_bpm10, own, best;
    if (!e)
        return pl_cur->bpm_fix;
    if (!pl_cur->dj)
        return e;
    if (PL_SIDE && !pl_djm.sync)
        return pl_cur->bpm_fix;
    own = ((uint32_t)s->tempo * 2400u / ((s->ticks ? s->ticks : 6u) * (s->rpb ? s->rpb : 4u)) + 5u) / 10u;   /* (rounded,
                                          * as the screen has it: dj_song_own10) */
    best = pl_mult_bpm10(e, pl_nearest_mult(e, own));
    return !PL_SIDE ? best : pl_mult_bpm10(best, pl_djm.sync_mult);
}

/* a tick's frames (Q16) in row `row`: 2.5 s / TEMPO; SWING: an even row's longer, an odd row's shorter */
static uint32_t pl_tick_len(uint32_t tempo, uint32_t row)
{
    /* (x 16, its share taken: DJ's or PLAYBACK's speed, 1.0 elsewhere; whole tempos alone stepped 1 BPM at 6 ticks of
     * 4 rows a beat, so a share of 0.1 BPM went unheard. At 1.0 exactly as ((110250 << 8) / tempo) << 8) */
    uint32_t t16 = (uint32_t)(((uint64_t)tempo * pl_tscale + 2048u) >> 12);
    if (PL_RARE(pl_cur->dj) && pl_dj.hand_n[PL_SIDE]) {   /* (HOLD's hand: a stepped row's ticks at its speed) */
        pl_dj.hand_n[PL_SIDE]--;
        return pl_dj.hand_q16[PL_SIDE];
    }
    t16 = t16 < PL_TEMPO_MIN * 16u ? PL_TEMPO_MIN * 16u : t16 > PL_TEMPO_MAX * 16u ? PL_TEMPO_MAX * 16u : t16;
    uint32_t base = ((110250u << 12) / t16) << 8, sw = pl_sd.swing;
    uint32_t fix = pl_fix10();          /* (SYNC EXTERNAL's clock; DJ's synced deck) */
    if (fix) {                           /* a beat (ROWS A BEAT rows of TICKS A ROW ticks) at that tempo: */
        uint32_t d = fix * (pl_sd.rpb ? pl_sd.rpb : 4u) * (pl_speed ? pl_speed : 6u);   /* (TEMPO x 240) */
        d = d < PL_TEMPO_MIN * 240u ? PL_TEMPO_MIN * 240u : d > PL_TEMPO_MAX * 240u ? PL_TEMPO_MAX * 240u : d;
        base = ((26460000u * 16u) / d) << 12;   /* 44,100 x 600 / d frames, Q16 */
    }
    if (pl_cur->ext_lock && pl_cur->ext_corr)   /* (on the clock: a little shorter or longer, till in place) */
        base = (uint32_t)(((uint64_t)base * (uint32_t)(65536 - pl_cur->ext_corr)) >> 16);
    return sw == 50u ? base : base / 50u * (row & 1u ? 100u - sw : sw);
}

static uint16_t pl_bpm10(void)           /* the current replay's tempo now, BPM x 10 */
{
    uint32_t b = pl_tempo * 240u / ((pl_speed ? pl_speed : 6u) * (pl_sd.rpb ? pl_sd.rpb : 4u)), fix = pl_fix10();
    if (fix)
        return (uint16_t)fix;
    return (uint16_t)(((uint64_t)b * pl_tscale + 32768u) >> 16);
}

/* track t's sounding notes let go: they ring on in their voices. A ghost of the track let go with the gen its next note
 * takes (256 notes ago, kept 10 s at the most) goes, never taken for that note (pl_track_follow, its commands, NOTE CUT;
 * a TB-303's note takes its gen first: there, the note after it) */
static void pl_track_release(uint32_t t)
{
    uint32_t i, gen = (uint8_t)(pl_ch[t].gen + 1u);
    for (i = 0; i < PL_NV; i++) {
        pl_voice_t *v = &pl_v[i];
        if (v->use != PV_SONG || v->who != t + pl_tbase)
            continue;
        if (v->held)
            pl_v_off(v);
        else if (PL_RARE((v->gh & 1u) && v->gen == gen))
            pl_v_free(v);
    }
}

/* a FUSION layer's NN_FAD ticks, its cell's (its track's FUSION note's row read again; its track on another instrument
 * by now: 0, unknown) */
static PLAT_COLD uint32_t pl_layer_fad(const pl_chan_t *ch, const pl_voice_t *v)
{
    uint32_t n, k, p = v->acc & 15u;
    const rec_cell_t *c;
    if ((ch->nna & PL_NN_INS) || !ch->has_ins || pl_engine(ch->ins) != EN_FUS ||
        p > (n = pl_fusion_row(ch->ins, ch->fus_note, pl_fcells)))
        return 0;
    c = &pl_fcells[p - 1u];
    for (k = 0; k < c->n; k++)
        if (c->cmd[k][0] == 0xD7u)
            return c->cmd[k][1] ? c->cmd[k][1] : 1u;
    return 0;
}

/* track t's next note starts: its current note does what NEW NOTE says (its track's command, else a FUSION layer's own,
 * else NN_CUT): cut (fades out over a block, gone), goes on held (CON), let go (OFF) or fades out over its ticks (FAD,
 * held; one without an engine: cut). The track's notes in the background are left as they are. A ghost of the track
 * let go with the gen its next note takes goes, as pl_track_release's; a note kept with that gen (256 notes on) moves to
 * an older one, so the new note never takes it */
static __attribute__((noinline)) void pl_track_nna(uint32_t t)
{
    pl_chan_t *ch = &pl_ch[t];
    uint32_t i, gen = (uint8_t)(ch->gen + 1u), a, f;
    for (i = 0; i < PL_NV; i++) {
        pl_voice_t *v = &pl_v[i];
        if (v->use != PV_SONG || v->who != t + pl_tbase)
            continue;
        if (v->gen != ch->gen) {
            if (PL_RARE(v->gen == gen)) {  /* (a note of 256 notes ago still there: a ghost let go goes; one kept
                                          * (CON, a long release) takes an older count, never the new note's) */
                if ((v->gh & 1u) && !v->held)
                    pl_v_free(v);
                else
                    v->gen = (uint8_t)(gen - 2u);
            }
            continue;
        }
        a = v->engine == EN_TB ? 0u : ch->nna & 7u ? ch->nna & 7u : v->acc >> 4 & 7u;   /* (a TB-303's: none, cut) */
#ifdef PL_TEST_NNA
        if (!a)
            PL_TEST_NNA(t, v);           /* (the host tests: a note the default cuts) */
#endif
        if (a == NN_CON)
            continue;
        f = a == NN_FAD ? (ch->nna & 7u ? ch->fad : pl_layer_fad(ch, v)) : 0u;
        if (a == NN_OFF || (a == NN_FAD && !f)) {   /* (a layer's FAD unknown, its track on another instrument: let go) */
            if (v->held)
                pl_v_off(v);
        } else if (a == NN_FAD && v->place != PL_NO_ENG) {
            v->lcut = (uint8_t)f;        /* (pl_layer_cuts: its ticks) */
            v->acc |= PL_ACC_FADE;
        } else {
            pl_v_cut_soon(v);
        }
    }
#ifdef PL_TEST_NNA
    PL_TEST_NNA(t, (const pl_voice_t *)0);   /* (the host tests: the new note's start) */
#endif
}

static PLAT_COLD void pl_track_follow(uint32_t t)  /* the voices of track t's latest note follow it */
{
    pl_chan_t *ch = &pl_ch[t];
    int32_t dyn = ch->vol * pl_gvol;     /* Q12 */
    uint32_t i;
    for (i = 0; i < PL_NV; i++) {
        pl_voice_t *v = &pl_v[i];
        if (v->use != PV_SONG || v->who != t + pl_tbase || v->gen != ch->gen)
            continue;
        pl_v_pitch(v, ch->bend + pl_cur->key64 + v->arp64);   /* (DJ: KEY and a stop's bend on top; a FUSION
                                                               * layer's arpeggio) */
        pl_v_level(v, dyn);
        v->pan = (uint8_t)ch->pan;
    }
}

/* a TB-303 note on track t: one voice a track, as the one 303 it is: a note after a slide glides there
 * (nothing starts again), else it starts again in that voice; its gate closes half a row on, unless it
 * slides into the next note. Its voice only while its engine is within the count in force (VOICES): one left above a
 * smaller count rings out there, let go, and the note takes an engine within it, as any new note */
static void pl_tb_note(uint32_t t, uint32_t note)
{
    pl_chan_t *ch = &pl_ch[t];
    pl_voice_t *v = ch->voice >= 0 ? &pl_v[ch->voice] : 0;
    uint32_t slide = ch->slide, i;
    ch->slide = ch->row_slide;
    ch->gate = ch->slide ? -1 : (int32_t)((pl_speed * (pl_tick_q16 >> 8)) >> 9);   /* half a row */
    ch->gen++;
    if (v && v->engine == EN_TB && v->use == PV_SONG && v->who == t + pl_tbase && v->inst.cart == ch->ins.cart &&
        v->inst.slot == ch->ins.slot && v->place < pl_nv && !v->cut && tb_active(&PL_E(v)->u.tb)) {
                                         /* (not one being cut: a NOTE CUT's fade gives it 0 and the voices pass cuts
                                          * it, so a note within that fade takes a voice of its own) */
        if (slide && v->held) {
            tb_slide_to(&PL_E(v)->u.tb, (int)note, ch->row_acc);
        } else {
            const uint8_t *slot;
            uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
            uint8_t k[TB_NK];
            pl_engine_at(ch->ins, &slot, sb);
            rec_tb_knobs(slot, k);
            for (i = 0; i < pl_np(ch); i++)
                if (ch->pc[i] >= 0x40u && ch->pc[i] < 0x40u + TB_NK)
                    k[ch->pc[i] - 0x40u] = (uint8_t)(ch->pv[i] > 127u ? 127u : ch->pv[i]);
            tb_note_on(&PL_E(v)->u.tb, k, (int)note, ch->row_acc);
        }
        for (i = 0; i < PL_NV; i++)      /* (the track's other notes let go) */
            if (&pl_v[i] != v && pl_v[i].use == PV_SONG && pl_v[i].who == t + pl_tbase && pl_v[i].held)
                pl_v_off(&pl_v[i]);
        v->held = 1;
        v->note = (uint8_t)note;
        v->age = ++pl_age;
        v->gen = ch->gen;
        return;
    }
    pl_track_release(t);
    v = pl_alloc((int)(t + pl_tbase), EN_TB);
    if (!pl_voice_on(v, PV_SONG, t + pl_tbase, ch->ins, (int)note, 127, (uint32_t)ch->pan, ch->row_acc, 4096, ch->pc,
                     ch->pv, pl_np(ch), 0))
        return;
    v->gen = ch->gen;
    ch->voice = (int8_t)(v - pl_v);
}

/* the replay started track t's note (key: IBXM's; the row's own MIDI note when it is that key). (Inlined: the replay's
 * tick keeps it in its loop, the EDITOR's take a copy of its own) */
static inline __attribute__((always_inline)) void pl_trigger(uint32_t t, const struct ibxm_fm1_chan *c)
{
    pl_chan_t *ch = &pl_ch[t];
    uint32_t note = ch->row_note && pl_key_of(ch->row_note) == (uint32_t)c->key ? ch->row_note : (uint32_t)c->key + 11u;
    uint32_t e;
    ch->note = (uint8_t)note;
    ch->npend = 0;
    pl_sf_off((int)(t + pl_tbase), 0);   /* (its FUSION note before: its ticks stop) */
    if (!ch->has_ins)
        return;
    e = pl_engine(ch->ins);
    if (e != EN_NONE && t < 16u)
        fx_clk.fire |= 2u << t;          /* (FILTER's envelope, SOURCE this track: this replay's clock) */
    if (player_note_hook && !PL_SIDE && t < 16u && !(pl_mute >> t & 1u))   /* MIDI OUT (ALL): the song's (the
                                                                     * main deck's) note, its volume as velocity */
        player_note_hook((uint8_t)t, (uint8_t)note, (uint8_t)(ch->vol >= 64 ? 127 : ch->vol < 1 ? 1 : ch->vol * 2));
#ifdef PL_TEST_TRIGGER
    if (e != EN_FUS)
        PL_TEST_TRIGGER(t, note, ch->ins);   /* (the host tests: every note the replay starts; FUSION's layers) */
#endif
    if (e == EN_TB) {
        pl_tb_note(t, note);
        ch->nna = 0;                     /* (NEW NOTE: none on a TB-303; this row's dropped) */
        return;
    }
    pl_track_nna(t);
    ch->gen++;                           /* (the others stay as they are) */
    ch->fad = ch->fadr;                  /* (NEW NOTE: this row's, for this note) */
    ch->nna >>= 4;
    if (e == EN_FUS) {                   /* its layers: each a voice (EDx: later) */
        rec_cell_t *cells = pl_fcells;
        uint32_t n = pl_fusion_row(ch->ins, note, cells), k, j;
        ch->fus_note = (uint8_t)note;
        for (k = 0; k < n; k++)          /* (E9x, 0xy or Axy in its row: the runner, every tick command) */
            for (j = 0; j < cells[k].n; j++) {
                uint32_t code = cells[k].cmd[j][0], val = cells[k].cmd[j][1];
                if ((code == 0x0Eu && val >> 4 == 0x9u && (val & 15u)) || (code == 0x00u && val) ||
                    (code == 0x0Au && val)) {
                    pl_fn_on(pl_sf, PL_SF, PV_SONG, t + pl_tbase, ch->gen, ch->ins, note, 0xFFu);
                    return;
                }
            }
        for (k = 0; k < n; k++) {
            uint32_t d = pl_layer_delay(&cells[k]);
            pl_voice_t *v;
            if (d && ch->npend < PL_NLAYER) {
                ch->pend[ch->npend][0] = (uint8_t)k;
                ch->pend[ch->npend++][1] = (uint8_t)d;
            } else if (!d && (v = pl_layer_on(PV_SONG, t + pl_tbase, ch->ins, &cells[k], (uint32_t)ch->pan, 0)) != 0) {
                v->gen = ch->gen;
            }
        }
        return;
    }
    if (e == EN_NONE)
        return;
    {
        pl_voice_t *v = pl_alloc((int)(t + pl_tbase), e);
        pl_vel_at = (uint8_t)(1 + (ch->vol >= 64 ? 127 : ch->vol < 0 ? 0 : 2 * ch->vol));   /* (its velocity: the cell's
                                          * volume, 0-64 in the replay) */
        if (pl_voice_on(v, PV_SONG, t + pl_tbase, ch->ins, (int)note, 127, (uint32_t)ch->pan, 0, 4096, ch->pc, ch->pv,
                        pl_np(ch), c->offset))
            v->gen = ch->gen;
    }
}

/* a legato note on track t (LEG, pl_leg_ok): the replay moved the track's pitch to it, so pl_track_follow retunes its
 * voices (nothing starts again: no FUSION, no FILTER envelope); the track's note is the new one, a JUNO-106's filter
 * follows the new key, MIDI OUT sends it */
static __attribute__((noinline)) PLAT_COLD void pl_legato(uint32_t t, const struct ibxm_fm1_chan *c)
{
    pl_chan_t *ch = &pl_ch[t];
    uint32_t note = ch->row_note && pl_key_of(ch->row_note) == (uint32_t)c->key ? ch->row_note : (uint32_t)c->key + 11u;
    uint32_t i;
    ch->note = (uint8_t)note;
    if (player_note_hook && !PL_SIDE && t < 16u && !(pl_mute >> t & 1u))   /* (as pl_trigger's) */
        player_note_hook((uint8_t)t, (uint8_t)note, (uint8_t)(ch->vol >= 64 ? 127 : ch->vol < 1 ? 1 : ch->vol * 2));
    for (i = 0; i < PL_NV; i++)
        if (pl_v[i].use == PV_SONG && pl_v[i].who == t + pl_tbase && pl_v[i].gen == ch->gen &&
            pl_v[i].engine == EN_JUNO)
            pl_v_jkey(&pl_v[i], note);
}

static void pl_pending(uint32_t t)       /* FUSION layers waiting for their EDx: a tick on */
{
    pl_chan_t *ch = &pl_ch[t];
    rec_cell_t *cells = pl_fcells;
    uint32_t i, j, n = 0;
    for (i = j = 0; i < ch->npend; i++) {
        if (--ch->pend[i][1]) {
            ch->pend[j][0] = ch->pend[i][0];
            ch->pend[j++][1] = ch->pend[i][1];
            continue;
        }
        if (!n)
            n = pl_fusion_row(ch->ins, ch->fus_note, cells);
        if (ch->pend[i][0] < n) {
            pl_voice_t *v = pl_layer_on(PV_SONG, t + pl_tbase, ch->ins, &cells[ch->pend[i][0]], (uint32_t)ch->pan,
                                        pl_layer_delay(&cells[ch->pend[i][0]]));
            if (v)
                v->gen = ch->gen;
        }
    }
    ch->npend = (uint8_t)j;
}

/* a parameter command on track t: kept for its next notes (until another instrument), and turned on its
 * sounding ones */
static void pl_param(uint32_t t, uint32_t code, uint32_t val)
{
    pl_chan_t *ch = &pl_ch[t];
    uint32_t i;
    for (i = 0; i < ch->np && ch->pc[i] != code; i++)
        ;
    if (i == ch->np) {
        if (ch->np < PL_NPAR) {
            ch->np++;
        } else {                         /* (full: the oldest goes) */
            for (i = 1; i < PL_NPAR; i++) {
                ch->pc[i - 1u] = ch->pc[i];
                ch->pv[i - 1u] = ch->pv[i];
            }
            i = PL_NPAR - 1u;
        }
        ch->pc[i] = (uint8_t)code;
    }
    ch->pv[i] = (uint8_t)val;
    for (i = 0; i < PL_NV; i++) {
        pl_voice_t *v = &pl_v[i];
        if (v->use == PV_SONG && v->who == t + pl_tbase && v->gen == ch->gen && v->engine != EN_FUS)
            pl_param_live(v, code, val);
    }
}

/* a song's ghost about to come back (pl_gh_ready): its parameter commands as they are now
 * (specs/proposals/202611121830-ghost-notes.md, section 2). A note's: its track's while the track is still on its
 * instrument, none once it took another (and a ghost let go then goes). A FUSION layer's (acc: its place in its row):
 * its own, its cell's as it started and its track's that turned it since (pl_param, as a sounding layer's), while its
 * FUSION note is its track's latest and its cell, read again, still holds its note and instrument (else it goes); one
 * of an older note (let go, its row not kept) goes, and so does one let go with its track off FUSION. A Juno-106's are
 * in its patch copy: kept. 0: the ghost goes */
static PLAT_COLD int pl_gh_pars(pl_voice_t *g)
{
    const pl_chan_t *ch = &PL_CH(g->who);
    const rec_cell_t *c;
    uint32_t i, n;
    if (g->acc) {
        if (g->gen != ch->gen) {
            PL_GF(pl_gf_go = GO_FUS_OLD);   /* (the figures' why, as each one goes) */
            return 0;
        }
        if (!ch->has_ins || pl_engine(ch->ins) != EN_FUS) {
            PL_GF(if (!g->held) pl_gf_go = GO_FUS_CELL);
            return g->held;
        }
        n = pl_fusion_row(ch->ins, ch->fus_note, pl_fcells);
        c = &pl_fcells[(g->acc & 15u) - 1u];
        i = (g->acc & 15u) <= n && (c->has & (RC_NOTE | RC_INS)) == (RC_NOTE | RC_INS) && c->note == g->note &&
            c->cart == g->inst.cart && c->slot == g->inst.slot;
        PL_GF(if (!i) pl_gf_go = GO_FUS_CELL);
        return (int)i;
    }
    n = 0;
    if (ch->has_ins && ch->ins.cart == g->inst.cart && ch->ins.slot == g->inst.slot)
        n = pl_np(ch);
    else if (!g->held) {
        PL_GF(pl_gf_go = GO_OFF_INST);
        return 0;
    }
    if (g->engine == EN_JUNO)
        return 1;
    g->p.par.n = 0;
    for (i = 0; i < n; i++)              /* (the track's) */
        pl_par_put(g, ch->pc[i], ch->pv[i]);
    if (g->engine == EN_SAMP)            /* (TUNE: the voice's) */
        for (i = 0, g->tune = 0; i < g->p.par.n; i++)
            if (g->p.par.pc[i] == 0x45u)
                g->tune = (int16_t)(((int32_t)g->p.par.pv[i] - 128) / 2);
    return 1;
}

/* NEW NOTE's command on a row: for the row's note, else the track's current one */
static __attribute__((noinline)) PLAT_COLD void pl_nn_cmd(pl_chan_t *ch, uint32_t code, uint32_t v)
{
    v = v ? v : 1u;
    code -= 0xD3u;
    if (ch->row_note) {
        ch->nna = (uint8_t)((ch->nna & 15u) | code << 4);
        ch->fadr = (uint8_t)v;
    } else {
        ch->nna = (uint8_t)((ch->nna & PL_NN_INS) | code);
        ch->fad = (uint8_t)v;
    }
}

/* the row the replay started: each track's instrument (another one drops its parameters), its parameters,
 * mixer, the FX, its 303's ACC / SLD, the punch-ins (as their keys held that many rows; one at a time, from
 * any track; not while chasing: they are events) */
static void pl_row_start(void)
{
    uint32_t t, k;
    for (t = 0; t < PL_NCH; t++) {
        pl_chan_t *ch = &pl_ch[t];
        const rec_cell_t *c = &pl_cells[t];
        ch->row_note = (uint8_t)((c->has & RC_NOTE) && c->note != REC_NOTE_OFF ? c->note : 0u);
        ch->row_acc = ch->row_slide = 0;
        if (PL_RARE(ch->nna >> 4)) {     /* (NEW NOTE on the row before, its note never started, a slide to it: the
                                          * current note's) */
            ch->nna = (uint8_t)(ch->nna >> 4 | (ch->nna & PL_NN_INS));
            ch->fad = ch->fadr;
        }
        if (c->has & RC_INS) {
            if (!ch->has_ins || c->cart != ch->ins.cart || c->slot != ch->ins.slot) {
                ch->np = 0;
                ch->nna |= PL_NN_INS;
            }
            ch->ins.cart = c->cart;
            ch->ins.slot = c->slot;
            ch->has_ins = 1;
        }
        for (k = 0; k < c->n; k++) {
            uint32_t code = c->cmd[k][0], v = c->cmd[k][1];
            if (code == 0xC0u || code == 0xC2u)
                ch->row_acc = 1;
            if (code == 0xC1u || code == 0xC2u)
                ch->row_slide = 1;
            if (code >= 0x40u && code < 0x80u) {
                if (!pl_inst_edited(ch))      /* (the instrument being edited plays as edited) */
                    pl_param(t, code, v);
            } else if (code >= 0x80u && code <= 0x84u) {   /* the mixer: LEVEL, the SENDS, DUCK (not one being edited) */
                if (!pl_mix_edited(t))
                    ch->mix[code == 0x80u ? RM_LEVEL : code == 0x84u ? RM_DUCK : RM_CHORUS + (code - 0x81u)] =
                        (uint8_t)(v > 127u ? 127u : v);
            }
            else if (code >= 0x90u && code <= 0xBFu) {
                if (pl_cur->dj)          /* (a deck: its own effects; DJ's CHORUS, DELAY, REVERB, LIMITER stay DJ's) */
                    fx_strip_cmd(&pl_dj.strip[PL_SIDE], (uint8_t)code, (uint8_t)v);
                else
                    pl_fx_turn(code, v);
            } else if (code >= 0xC3u && code <= 0xD2u && !pl_chasing &&
                       (!pl_cur->dj || !pl_dj_heard(1 - (int)PL_SIDE))) {   /* (DJ: only while its deck alone
                                                                                * is heard) */
                fx_punch((int)(code - 0xC3u), 1);
                pl_pu_rows = v ? v : 1u;
            } else if (code >= 0xD4u && code <= 0xD7u) {
                pl_nn_cmd(ch, code, v);
            }
        }
    }
}

/* ---- the music clock (fx_clk) ---- */
static void pl_clk_at_row(uint32_t r, uint32_t *beat, uint32_t *frac)
{
    uint32_t rpb = pl_sd.rpb ? pl_sd.rpb : 4u, m = r % rpb;
    *beat = r / rpb;
    *frac = m * (0xFFFFFFFFu / rpb + 1u);   /* (m / rpb of a beat, rounded up; no 64-bit divide) */
}

static void pl_clk_row(void)             /* a row started: the clock there */
{
    uint32_t r = pl_rows_seen ? pl_rows_seen - 1u : 0u;
    pl_clk_at_row(r, &fx_clk.beat, &fx_clk.frac);
    pl_clk_at_row(r + 1u, &pl_cap_beat, &pl_cap_frac);
}

static void pl_clk_pace(void)            /* a beat's frames now, a frame's step, the block's frames */
{
    uint32_t rpb = pl_sd.rpb ? pl_sd.rpb : 4u, bf;
    bf = (uint32_t)(((uint64_t)rpb * (pl_speed ? pl_speed : 6u) * pl_tick_q16) >> 16);
    bf = bf ? bf : 1u;
    fx_clk.beat_frames = bf;
    fx_clk.inc = 0xFFFFFFFFu / bf;
    fx_clk.rpb = (uint8_t)rpb;
    fx_clk.hold = PL_BLOCK;
    fx_clk.playing = pl_state == PS_PLAY;
    fx_clk.keys = pl_what == PL_NONE;    /* (THE KEYS' setup held: its tempo the keys') */
    if (pl_state == PS_PLAY) {
        uint64_t now = (uint64_t)fx_clk.beat << 32 | fx_clk.frac, cap = (uint64_t)pl_cap_beat << 32 | pl_cap_frac;
        uint32_t n = cap <= now ? 1u : cap - now > 0xFFFFFFFFu ? PL_BLOCK   /* (a beat or more away) */
                   : (uint32_t)(cap - now - 1u) / fx_clk.inc + 1u;
        fx_clk.hold = n < PL_BLOCK ? n : PL_BLOCK;
    }
}

/* FILTER's envelope's sources (fx_clock_t.fire, held): the notes held now, each replay's tracks' into its clock (a
 * ghost and a muted track's too), the keys' (keys down, or a key's note held) into what plays'; the notes started
 * are marked as they start (pl_trigger; pl_kfire) */
static void pl_env_held(uint32_t prim)
{
    uint32_t h[2] = {0, 0}, keys = pl_nkeys != 0, i, k;
    for (i = 0; i < PL_NV; i++) {
        const pl_voice_t *v = &pl_v[i];
        if (!v->held || v->cut)
            continue;
        if (v->use == PV_KEY)
            keys = 1;
        else if (v->use == PV_SONG && v->who < 2u * PL_NCH)
            h[(v->who >> 4 & 1u) ^ pl_swapped] |= 2u << (v->who & 15u);   /* (by the replay's side) */
    }
    for (k = 0; k < 2u; k++) {
        fx_clock_t *c = pl_cur == &pl_ctxs[k] ? &fx_clk : &pl_ctxs[k].clk;
        c->held = h[k] | (k == prim ? keys : 0u);
        if (k == prim && pl_kfire)
            c->fire |= 1u;
    }
    pl_kfire = 0;
}

/* a block on; a song that plays not past its next row (each replay's every block: one copy of its code) */
static __attribute__((noinline)) void pl_clk_advance(void)
{
    uint32_t f = fx_clk.frac + fx_clk.inc * PL_BLOCK;
    fx_clk.fire = 0;                     /* (FILTER's envelope: this block's notes taken) */
    fx_clk.beat += f < fx_clk.frac;
    fx_clk.frac = f;
    if (pl_state == PS_PLAY &&
        (fx_clk.beat > pl_cap_beat || (fx_clk.beat == pl_cap_beat && fx_clk.frac >= pl_cap_frac))) {
        fx_clk.beat = pl_cap_frac ? pl_cap_beat : pl_cap_beat - 1u;
        fx_clk.frac = pl_cap_frac - 1u;
    }
}

/* ---- LOOPS' lanes: their work (their state above). Only the second replay plays them, the audio context with it
 * (pl_cur), or the store's watch with the audio held off ---- */
static PLAT_COLD void pl_lbit(uint32_t *m, uint32_t i, int on)   /* lane i's bit in pl_lpb / pl_lpg */
{
    if (on)
        m[i >> 5] |= 1u << (i & 31u);
    else
        m[i >> 5] &= ~(1u << (i & 31u));
}
/* (pl_ln_who, pl_ln_lc, pl_ln_mine, the lanes' note, cell, glide, stop and rest below, the loops' reading of a row and the
 * requests' note, alone and cue drop run per note, tick, row or request, never per block or sample: PLAT_COLD, one copy
 * each, called) */
static PLAT_COLD uint32_t pl_ln_who(uint32_t i)   /* lane i's voices' track (16-31) */
{
    return 16u + (i < 4u * PL_LPV ? i >> 2 : i < PL_LPS ? pl_lpv.g.track & 15u : pl_lps.track & 15u);
}
static PLAT_COLD const pl_inst_t *pl_ln_in(uint32_t i)   /* lane i's instrument (the stage's and its keys': the keys') */
{
    return i < 4u * PL_LPV ? &pl_lp[i >> 2].in : i < PL_LPS ? &pl_lpv.g.inst : &pl_lps.in;
}
static PLAT_COLD uint32_t pl_ln_lc(uint32_t i)    /* lane i's voices' mark: the stage's column's (PL_LC_*), or none */
{
    return i < 4u * PL_LPV ? PL_LC_NONE : i < PL_LPS ? PL_LC_PREVIEW
           : i < PL_LPT ? PL_LC_STAGE : i < PL_LPO ? PL_LC_SKEYS : PL_LC_OKEYS + (i - PL_LPO);
}
/* a voice of lane i's note gen, a ghost let go too (MOVE takes it with its lane, as it takes its tail in an engine) */
static PLAT_COLD int pl_ln_of(const pl_voice_t *v, uint32_t i, uint32_t gen)
{
    return v->use == PV_SONG && v->who == pl_ln_who(i) && v->gen == gen && v->lc == pl_ln_lc(i);
}
/* a voice of lane i's note gen; never a ghost let go (a lane's gen comes round again every 32 notes: such a ghost is no
 * lane's current note) */
static PLAT_COLD int pl_ln_mine(const pl_voice_t *v, uint32_t i, uint32_t gen)
{
    return pl_ln_of(v, i, gen) && (v->held || !(v->gh & 1u));
}
/* a song's FUSION note's level: its track's volume, a lane's its own (wvol: the lanes of a loop share its track; a note
 * waiting there has it meanwhile, EDx), with the global volume (Q12) */
static PLAT_COLD int32_t pl_fn_dyn(const pl_fn_t *fn)
{
    int32_t v = PL_CH(fn->who).vol;
    if (fn->lane != 0xFFu && !pl_ln[fn->lane].wait)
        v = (int32_t)((pl_ln[fn->lane].wvol * 64u + 63u) / 127u);
    return v * PL_MCTX(fn->who >> 4)->gvol;
}
/* lane i's sounding note's voices at level dyn (Q12: the volume x the global volume) */
static __attribute__((noinline)) PLAT_COLD void pl_ln_dyn(uint32_t i, int32_t dyn)
{
    uint32_t k;
    for (k = 0; k < PL_NV; k++)
        if (pl_v[k].held && pl_ln_mine(&pl_v[k], i, pl_ln[i].gen))
            pl_v_level(&pl_v[k], dyn);
}
/* lane i's sounding note's volume now, vol 0-127 (a stage key's pressure, RQ_LP_NOTE's note 0; a volume alone's glide
 * there): its track's volume as a note's sets it, its voices' levels with it, the lane's own (wvol) */
static __attribute__((noinline)) PLAT_COLD void pl_ln_vol(uint32_t i, uint32_t vol)
{
    pl_ctx_t *c = &pl_ctxs[1];
    pl_chan_t *ch = &c->ch[pl_ln_who(i) & 15u];
    vol = vol > 127u ? 127u : vol;
    ch->vol = (int32_t)((vol * 64u + 63u) / 127u);
    pl_ln[i].wvol = (uint8_t)vol;
    pl_lbit(pl_lpvg, i, 0);
    pl_ln_dyn(i, ch->vol * c->gvol);
}
/* the tap (player.h): lane i's note fired, written if heard (a loop muted or silenced is not) and given an engine of the
 * count (a FUSION note's layers yet to start count), told as it sounds */
static PLAT_COLD void pl_tap_note(uint32_t i, uint32_t note, uint32_t vol, uint32_t fl, uint32_t glide)
{
    const pl_ln_t *ln = &pl_ln[i];
    pl_inst_t in = *pl_ln_in(i);
    uint32_t k, on = 0;
    if (i < 4u * PL_LPV && (pl_lpm.eff >> (i >> 2) & 1u))
        return;
    for (k = 0; k < PL_NV && !on; k++)
        on = pl_v[k].held && !pl_v[k].cut && pl_v_voiced(&pl_v[k]) && pl_ln_mine(&pl_v[k], i, ln->gen);
    for (k = 0; k < PL_SF && !on; k++)
        on = pl_sf[k].on && pl_sf[k].lane == i;
    if (!on)
        return;
    if (glide && pl_engine(in) == EN_TB) {    /* (a TB-303 slides: SLD on the note before) */
        glide = 0;
        fl |= PTF_SLID;
    }
    pl_tap_put(i, note, vol, fl, glide, pl_ln_who(i) & 15u, PL_TAP_IN(in));
}
/* voice v's note losing its engine (taken, past a smaller count, in a voice job core 2 lost: a ghost, or gone), while
 * the tap is on: told when none of its layers sounds on in one, a lane's by the lane, a key's by its key */
static PLAT_COLD void pl_tap_voice(const pl_voice_t *v)
{
    uint32_t k, lane;
    if (!pl_tap_q || !v->held || v->cut)
        return;
    for (k = 0; k < PL_NV; k++) {
        const pl_voice_t *o = &pl_v[k];
        if (o != v && o->use == v->use && o->held && !o->cut && o->who == v->who && o->gen == v->gen && o->lc == v->lc &&
            pl_v_voiced(o))
            return;
    }
    if (v->use == PV_KEY) {
        pl_tap_put(PT_KEY, PT_LOST, 0, 0, v->who, PT_KEYCH, 0);
        return;
    }
    if (v->use != PV_SONG || v->who < 16u)
        return;
    /* (PL_LC_PREVIEW, _STAGE, _SKEYS in a row, as their 4 lanes each are: 4 x PL_LPV, PL_LPS, PL_LPT) */
    lane = v->lc == PL_LC_NONE ? 4u * (v->who & 15u) + (v->gen & 3u) : v->lc >= PL_LC_OKEYS ? PL_LPO + (v->lc - PL_LC_OKEYS)
         : v->lc == PL_LC_HEAR ? PT_HEAR : 4u * PL_LPV + 4u * (v->lc - PL_LC_PREVIEW) + (v->gen & 3u);
    pl_tap_put(lane, PT_LOST, 0, 0, 0, 0, 0);
}
static PLAT_COLD void pl_tap_mutes(void)  /* the loops silent now */
{
    pl_tap_put(0, PT_MUTE, 0, 0, 0, 0, pl_lpm.eff);
}
static uint16_t pl_lp_silent(uint32_t muted, uint32_t soloed)   /* the loops not heard */
{
    return (uint16_t)(soloed & 0xFFFFu ? ~soloed : muted);
}
static PLAT_COLD void pl_ln_release(uint32_t i)   /* lane i's note let go: it rings on in its voices */
{
    uint32_t gen = pl_ln[i].gen, k;
    for (k = 0; k < PL_NV; k++)
        if (pl_v[k].held && pl_ln_mine(&pl_v[k], i, gen))
            pl_v_off(&pl_v[k]);
    pl_sf_lane_off(i);
}
static PLAT_COLD void pl_ln_off(uint32_t i)   /* lane i's note off (a note off, a key off) */
{
    pl_ln_t *ln = &pl_ln[i];
    if (PL_RARE(pl_tap_q != 0) && ln->note)
        pl_tap_put(i, PT_OFF, 0, 0, 0, 0, 0);
    pl_ln_release(i);
    ln->note = 0;
    ln->slide = ln->glide = 0;
    ln->gate = -1;
    pl_lbit(pl_lpg, i, 0);
}
static PLAT_COLD void pl_ln_end(uint32_t i)   /* lane i at rest: its note let go, nothing of it due */
{
    pl_ln_off(i);
    pl_ln[i].wait = pl_ln[i].koff = 0;
    pl_lbit(pl_lpb, i, 0);
}
static int pl_ln_busy(uint32_t i)        /* lane i holds a note, or something of it is due */
{
    const pl_ln_t *ln = &pl_ln[i];
    return ln->note || ln->wait || ln->koff;
}
static PLAT_COLD void pl_lp_stop(uint32_t lo)   /* loop lo's lanes at rest (its repeats over, a cut repeat's end, silent;
                                                 * 18 the stage's) */
{
    uint32_t l;
    for (l = 0; l < 4u; l++)
        pl_ln_end(4u * lo + l);
}
/* (the songs' functions call the lanes' under PL_RARE, never inlined: their code out of the songs' way) */
static PLAT_COLD void pl_lp_rest(void)   /* every lane at rest, nothing due (the loops' voices let go by the caller, the
                                          * keys' lanes' here) */
{
    uint32_t i;
    for (i = PL_LPS; i < PL_NLN; i++)
        pl_ln_release(i);
    for (i = 0; i < PL_NLN; i++) {
        pl_ln_t *ln = &pl_ln[i];
        uint8_t gen = ln->gen;
        if (PL_RARE(pl_tap_q != 0) && ln->note)
            pl_tap_put(i, PT_OFF, 0, 0, 0, 0, 0);
        memset(ln, 0, sizeof *ln);
        ln->gen = gen;
        ln->voice = -1;
        ln->gate = -1;
    }
    memset(pl_lpb, 0, sizeof pl_lpb);
    memset(pl_lpg, 0, sizeof pl_lpg);
    memset(pl_lpvg, 0, sizeof pl_lpvg);
    pl_lpq_n = 0;
}

static PLAT_COLD void pl_ln_glide(uint32_t i)   /* a tick of lane i's glide: xx / 16 semitone on toward its note */
{
    pl_ln_t *ln = &pl_ln[i];
    int32_t d = ln->bend_to - ln->bend, s = 4 * (int32_t)ln->glide;
    uint32_t k;
    ln->bend = (int16_t)(d > s ? ln->bend + s : d < -s ? ln->bend - s : ln->bend_to);
    if (ln->bend == ln->bend_to)
        ln->glide = 0;
    for (k = 0; k < PL_NV; k++)
        if (pl_ln_mine(&pl_v[k], i, ln->gen))
            pl_v_pitch(&pl_v[k], ln->bend + pl_v[k].arp64);
}

/* a TB-303 lane's note, as a track's (pl_tb_note): one voice the lane's, a note after a slide glides there (nothing
 * starts again), else it starts again in that voice; its gate closes half a row on, unless it slides into the next.
 * dyn: its level, as the track's volume gives it */
static PLAT_COLD void pl_ln_tb(uint32_t i, pl_inst_t in, const uint8_t *slot, uint32_t note, uint32_t fl, uint32_t glide,
                     int32_t dyn)
{
    pl_ln_t *ln = &pl_ln[i];
    const pl_ctx_t *c = &pl_ctxs[1];
    pl_voice_t *v = ln->voice >= 0 ? &pl_v[ln->voice] : 0;
    uint32_t who = pl_ln_who(i), slide = ln->slide || glide, acc = fl & LF_ACC ? 1u : 0u, old = ln->gen, k;
    ln->slide = (uint8_t)(fl & LF_SLD ? 1u : 0u);
    ln->gate = (int16_t)(ln->slide ? -1 : (int32_t)(((c->speed * (c->tick_q16 >> 8)) >> 15) + 1u));   /* (half a row
                                          * in blocks: a track's gate in frames, closed in the same block) */
    pl_lbit(pl_lpg, i, ln->gate >= 0);
    ln->note = ln->vnote = (uint8_t)note;
    ln->bend = ln->bend_to = 0;
    ln->glide = 0;
    if (v && v->engine == EN_TB && pl_ln_mine(v, i, old) && v->inst.cart == in.cart && v->inst.slot == in.slot &&
        v->place != PL_NO_ENG && tb_active(&PL_E(v)->u.tb)) {
        ln->gen = (uint8_t)(old + 8u);
        if (slide && v->held) {
            tb_slide_to(&PL_E(v)->u.tb, (int)note, (int)acc);
        } else {
            uint8_t kn[TB_NK];
            rec_tb_knobs(slot, kn);
            tb_note_on(&PL_E(v)->u.tb, kn, (int)note, (int)acc);
        }
        for (k = 0; k < PL_NV; k++)      /* (the lane's other notes let go) */
            if (&pl_v[k] != v && pl_v[k].held && pl_ln_mine(&pl_v[k], i, old))
                pl_v_off(&pl_v[k]);
        v->held = 1;
        v->note = (uint8_t)note;
        v->age = ++pl_age;
        v->gen = ln->gen;
    } else {
        pl_ln_release(i);
        ln->gen = (uint8_t)(old + 8u);
        v = pl_alloc((int)who, EN_TB);
        if (!pl_voice_on(v, PV_SONG, who, in, (int)note, 127u, (uint32_t)c->ch[who & 15u].pan, acc, 4096, 0, 0, 0, 0)) {
            ln->voice = -1;
            return;
        }
        v->gen = ln->gen;
        pl_v_lc(v, pl_ln_lc(i));
        ln->voice = (int8_t)(v - pl_v);
    }
    pl_v_level(v, dyn);
    pl_v_pitch(v, 0);
}

/* lane i's note legato (LEG, commands.md#legato) to note, onto its note held in instrument in (DX7, JUNO-106, CHIP or a
 * sampler: the caller's): its voices retuned there at once (the glide's bend, arrived), a JUNO-106's filter following
 * the new key; dyn >= 0 their level (a loop's lane's, as its glide's). 0 when it holds none: a plain note then */
static __attribute__((noinline)) PLAT_COLD int pl_ln_leg(uint32_t i, pl_inst_t in, uint32_t note, int32_t dyn)
{
    pl_ln_t *ln = &pl_ln[i];
    uint32_t k, n = 0;
    for (k = 0; k < PL_NV; k++)
        n += pl_v[k].held && !pl_v[k].cut && pl_ln_mine(&pl_v[k], i, ln->gen) && pl_v[k].inst.cart == in.cart &&
             pl_v[k].inst.slot == in.slot;
    if (!n)
        return 0;
    ln->note = (uint8_t)note;
    ln->bend = ln->bend_to = (int16_t)(((int32_t)note - ln->vnote) * 64);
    ln->glide = 0;
    for (k = 0; k < PL_NV; k++)
        if (pl_ln_mine(&pl_v[k], i, ln->gen)) {
            if (dyn >= 0 && pl_v[k].held)
                pl_v_level(&pl_v[k], dyn);
            pl_v_pitch(&pl_v[k], ln->bend + pl_v[k].arp64);
            if (pl_v[k].engine == EN_JUNO)
                pl_v_jkey(&pl_v[k], note);
        }
    return 1;
}

/* lane i's next note (12-127; vol 00-7F, 0xFF the instrument's own; LF_* flags; a glide's xx), started as a track's is
 * (pl_trigger), on the lane: only the lane's note before it let go */
static PLAT_COLD void pl_ln_note(uint32_t i, uint32_t note, uint32_t vol, uint32_t fl, uint32_t glide)
{
    pl_ln_t *ln = &pl_ln[i];
    pl_ctx_t *c = &pl_ctxs[1];
    uint32_t who = pl_ln_who(i), t = who & 15u, e, k, n, lc = pl_ln_lc(i);
    pl_chan_t *ch = &c->ch[t];
    pl_inst_t in = *pl_ln_in(i);
    const uint8_t *slot = 0;
    uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here: a TB-303's, its knobs) */
    int32_t dyn;
    pl_voice_t *v;
    if (note < 12u || note > 127u || (e = pl_engine(in)) == EN_NONE)
        return;
    if (e == EN_SAMP || e == EN_TB)      /* (the slot's bytes: only those two read them here) */
        pl_engine_at(in, &slot, sb);
    k = vol <= 127u ? (vol * 64u + 63u) / 127u : e == EN_SAMP ? rec_sampler_volume(slot) : 64u;   /* (as the replay
                                          * takes a cell's volume, or an instrument's own) */
    ch->vol = (int32_t)(k > 64u ? 64u : k);   /* (the track's volume: its last note's, as a song track's; a FUSION
                                               * note's tick layers take it) */
    ln->wvol = (uint8_t)(vol <= 127u ? vol : 127u);   /* (the lane's volume: a glide's start) */
    ch->note = (uint8_t)note;
    dyn = ch->vol * c->gvol;
    fx_clk.fire |= 2u << t;              /* (FILTER's envelope, SOURCE this track) */
    pl_alloc_k = 1;
#ifdef PL_TEST_LANE
    PL_TEST_LANE(i, note, ch->vol, glide);   /* (the host tests: every note a lane starts) */
#endif
    if (e == EN_TB) {
        pl_ln_tb(i, in, slot, note, fl, glide, dyn);
        return;
    }
    if (PL_RARE(fl & LF_LEG) && ln->note && e != EN_FUS && pl_ln_leg(i, in, note, dyn))
        return;                          /* (a legato: there at once, as below's glide arrived) */
    if (glide && ln->note && e != EN_FUS) {   /* a glide: the lane's note slides there, its voices going on */
        for (k = n = 0; k < PL_NV; k++)
            if (pl_v[k].held && pl_ln_mine(&pl_v[k], i, ln->gen)) {
                pl_v_level(&pl_v[k], dyn);
                n++;
            }
        if (n) {
            ln->note = (uint8_t)note;
            ln->bend_to = (int16_t)(((int32_t)note - ln->vnote) * 64);
            ln->glide = (uint8_t)glide;
            pl_lbit(pl_lpb, i, 1);
            return;
        }
    }
    pl_ln_release(i);
    ln->gen = (uint8_t)(ln->gen + 8u);
    ln->note = ln->vnote = (uint8_t)note;
    ln->bend = ln->bend_to = 0;
    ln->glide = 0;
    if (e == EN_FUS) {                   /* its layers, each a voice of the lane; a row with tick commands or delays runs
                                          * among the songs' FUSION notes (pl_sf), as the lane's own */
        rec_cell_t *cells = pl_fcells;
        uint32_t j, run = 0;
        n = pl_fusion_row(in, note, cells);
        for (k = 0; k < n && !run; k++)
            for (j = 0; j < cells[k].n; j++) {
                uint32_t code = cells[k].cmd[j][0], val = cells[k].cmd[j][1];
                run |= (code == 0x0Eu && (val >> 4 == 0x9u || val >> 4 == 0xDu) && (val & 15u)) ||
                       (code == 0x00u && val) || (code == 0x0Au && val);
            }
        if (run) {
            pl_fn_on(pl_sf, PL_SF, PV_SONG, who, ln->gen, in, note, i);
            return;
        }
        for (k = 0; k < n; k++)
            if ((v = pl_layer_on(PV_SONG, lc ? who + PL_LC_WHO : who, in, &cells[k], (uint32_t)ch->pan, 0)) != 0) {
                v->gen = ln->gen;
                pl_v_lc(v, lc);
                pl_v_level(v, dyn);
                pl_v_pitch(v, 0);
            }
        return;
    }
    v = pl_alloc((int)(lc ? who + PL_LC_WHO : who), e);   /* (the stage's column: no mute makes it a ghost) */
    pl_vel_at = (uint8_t)(1 + (vol <= 127u ? (int32_t)vol : ch->vol >= 64 ? 127 : 2 * ch->vol));   /* (its velocity:
                                          * its volume, or its instrument's own) */
    if (pl_voice_on(v, PV_SONG, who, in, (int)note, 127, (uint32_t)ch->pan, 0, 4096, 0, 0, 0, 0)) {
        v->gen = ln->gen;
        pl_v_lc(v, lc);
        pl_v_level(v, dyn);
        pl_v_pitch(v, 0);
    }
}
/* LOOPS' pattern recorder's note heard on its own (player_hear): on the loops' track t (the voices' 16 + t), through
 * its mix as the preview's notes are (the loops' held song's mix while their replay does not play), at vol 00-7F; the
 * one heard before let go first; note 0 only that. DJ's decks held (the right one on those tracks): a key's note */
#define PL_HEAR_GEN 0xFFu                /* (its voices' gen: never a lane's, a multiple of 8) */
static PLAT_COLD uint32_t pl_hear_v(pl_voice_t *v, int32_t dyn)   /* a voice of it set: 1 given an engine of the count */
{
    v->gen = PL_HEAR_GEN;
    pl_v_lc(v, PL_LC_HEAR);              /* (on the stage's column: no mute or solo silences it) */
    pl_v_level(v, dyn);
    pl_v_pitch(v, 0);
    return pl_v_voiced(v);
}
static PLAT_COLD void pl_hear(uint32_t note, pl_inst_t in, uint32_t vol, uint32_t t)
{
    static uint8_t keyed;                /* (DJ's decks held: the key's note heard) */
    pl_ctx_t *c = &pl_ctxs[1];
    uint32_t who = 16u + (t & 15u), k, n, g, run, heard = 0;
    pl_chan_t *ch = &c->ch[t & 15u];
    int32_t dyn;
    pl_voice_t *v;
    if (PL_RARE(pl_tap_q != 0))          /* (the tap: the one heard before ends) */
        pl_tap_put(PT_HEAR, PT_OFF, 0, 0, 0, 0, 0);
    for (k = 0; k < PL_NV; k++)
        if (pl_v[k].held && pl_v[k].use == PV_SONG && pl_v[k].who == who && pl_v[k].gen == PL_HEAR_GEN &&
            pl_v[k].lc == PL_LC_HEAR)
            pl_v_off(&pl_v[k]);
    if (keyed) {
        pl_key_off(keyed);
        keyed = 0;
    }
    if (note < 12u || note > 127u || pl_engine(in) == EN_NONE)
        return;
    if (PL_DJ_ON) {
        pl_key_on((uint8_t)note, in, (uint8_t)vol);
        keyed = (uint8_t)note;
        return;
    }
    run = c->state == PS_PLAY || c->state == PS_STEP || c->state == PS_HELD;
    if (!run && c->sd_ok) {              /* (the replay not playing: the track's mix as the held song has it) */
        memcpy(ch->mix, c->sd.mix[t & 15u], RM_N);
        ch->pan = ch->mix[RM_PAN];
    }
    g = run ? (uint32_t)c->gvol : c->sd_ok ? c->sd.gvol : 64u;
    dyn = (int32_t)(((vol > 127u ? 127u : vol) * 64u + 63u) / 127u * g);   /* (as a lane's note: its volume x the global) */
    pl_alloc_k = 1;
    if (pl_engine(in) == EN_FUS) {    /* (its layers, each a voice of the track) */
        rec_cell_t *cells = pl_fcells;
        n = pl_fusion_row(in, note, cells);
        for (k = 0; k < n; k++)
            if ((v = pl_layer_on(PV_SONG, who + PL_LC_WHO, in, &cells[k], (uint32_t)ch->pan, 0)) != 0)
                heard |= pl_hear_v(v, dyn);
    } else {
        v = pl_alloc((int)(who + PL_LC_WHO), pl_engine(in));   /* (the stage's column: no mute) */
        pl_vel_at = (uint8_t)(1u + (vol > 127u ? 127u : vol));
        if (pl_voice_on(v, PV_SONG, who, in, (int)note, 127, (uint32_t)ch->pan, 0, 4096, 0, 0, 0, 0))
            heard = pl_hear_v(v, dyn);
    }
    if (PL_RARE(pl_tap_q != 0) && heard)
        pl_tap_put(PT_HEAR, note, vol, 0, 0, t & 15u, PL_TAP_IN(in));
}
static PLAT_COLD void pl_ln_fire(uint32_t i, uint32_t note, uint32_t vol, uint32_t fl, uint32_t glide)
{
    if (note == REC_NOTE_OFF) {
        pl_ln_off(i);
        return;
    }
    pl_ln_note(i, note, vol, fl, glide);
    if (PL_RARE(pl_tap_q != 0))
        pl_tap_note(i, note, vol, fl, glide);
}
/* lane i's next event (a cell's, a preview's step, a key's): what waited replaced; after `delay` ticks (EDx), else
 * now */
static void pl_ln_event(uint32_t i, uint32_t note, uint32_t vol, uint32_t fl, uint32_t glide, uint32_t delay)
{
    pl_ln_t *ln = &pl_ln[i];
    ln->wait = ln->koff = 0;
    if (delay) {
        pl_lbit(pl_lpvg, i, 0);          /* (wnote the note's now: a volume's glide there ends where it stood) */
        ln->wait = (uint8_t)delay;
        ln->wnote = (uint8_t)note;
        ln->wvol = (uint8_t)vol;
        ln->wfl = (uint8_t)fl;
        ln->wglide = (uint8_t)glide;
        pl_lbit(pl_lpb, i, 1);
        return;
    }
    pl_ln_fire(i, note, vol, fl, glide);
}
/* lane i's cell at its row: a note or a note off (EDx: that many ticks late; past the row's ticks never, as in the
 * trackers), its volume, a key off (Kxx: at that tick of the row), a glide (3xx; 300 as 320), ACC, SLD and LEG */
static PLAT_COLD void pl_ln_cell(uint32_t i, const rec_cell_t *c)
{
    uint32_t k, delay = 0, koff = 0xFFu, glide = 0, fl = 0, sp = pl_ctxs[1].speed ? pl_ctxs[1].speed : 6u;
    for (k = 0; k < c->n; k++) {
        uint32_t code = c->cmd[k][0], v = c->cmd[k][1];
        if (code == 0x0Eu && v >> 4 == 0xDu)
            delay = v & 15u;
        else if (code == 0x14u)
            koff = v;
        else if (code == 0x03u)
            glide = v ? v : 0x20u;
        else if (code >= 0xC0u && code <= 0xC2u)
            fl |= code == 0xC0u ? (uint32_t)LF_ACC : code == 0xC1u ? (uint32_t)LF_SLD : (uint32_t)(LF_ACC | LF_SLD);
        else if (code == 0xD3u)
            fl |= LF_LEG;
    }
    if ((c->has & RC_NOTE) && delay < sp)
        pl_ln_event(i, c->note, c->has & RC_VOL ? c->vol : 0xFFu, fl, glide, delay);
    else if ((c->has & (RC_NOTE | RC_VOL)) == RC_VOL) {
        if (pl_ln[i].wait) {             /* (a volume alone: the lane's note glides there over the row, pl_lp_ramps; a
                                          * note waiting there, at once) */
            pl_ln_vol(i, c->vol);
        } else {
            pl_ln[i].wnote = c->vol;
            pl_lbit(pl_lpvg, i, 1);
            pl_lpg[2] |= PL_LPG_GLIDES;
        }
    }
    if (koff < sp) {
        if (!koff) {
            pl_ln_off(i);
        } else {
            pl_ln[i].koff = (uint8_t)koff;
            pl_lbit(pl_lpb, i, 1);
        }
    }
}

static void pl_lp_tick(void)             /* a tick on: the lanes' glides, waiting notes and key offs */
{
    uint32_t w, j, i;
    for (w = 0; w < 3u; w++)
        for (j = 0; j < 32u && pl_lpb[w] >> j; j++) {
            pl_ln_t *ln;
            if (!(pl_lpb[w] >> j & 1u))
                continue;
            i = 32u * w + j;
            ln = &pl_ln[i];
            if (ln->glide)
                pl_ln_glide(i);
            if (ln->wait && !--ln->wait)
                pl_ln_fire(i, ln->wnote, ln->wvol, ln->wfl, ln->wglide);
            if (ln->koff && !--ln->koff)
                pl_ln_off(i);
            if (!ln->wait && !ln->koff && !ln->glide)
                pl_lbit(pl_lpb, i, 0);
        }
}
/* the lanes gliding to a volume alone over its row (wnote; from wvol, where it stood), a block at a time: their voices
 * at its share of the row played so far; there at the row's end (land: the next row's start; a row held past its
 * ticks), as a volume set */
static __attribute__((noinline)) PLAT_COLD void pl_lp_ramps(int land)
{
    const pl_ctx_t *c = pl_cur;
    uint32_t w, j, i, sp = c->speed ? c->speed : 1u, q = c->tick_q16 >> 6, f;
    f = (pl_lp_tk * q + (c->clock >> 6)) / ((sp * q >> 8) + 1u);   /* (the row's share played, Q8) */
    for (w = 0; w < 3u; w++)
        for (j = 0; j < 32u && pl_lpvg[w] >> j; j++) {
            const pl_ln_t *ln = &pl_ln[i = 32u * w + j];
            int32_t s, e;
            if (!(pl_lpvg[w] >> j & 1u))
                continue;
            if (land || pl_lp_tk >= sp || f > 255u) {
                pl_ln_vol(i, ln->wnote);
                continue;
            }
            s = (int32_t)((ln->wvol * 64u + 63u) / 127u);   /* (in the replay's 0-64, as a note's and pl_ln_vol's) */
            e = (int32_t)((ln->wnote * 64u + 63u) / 127u);
            pl_ln_dyn(i, ((s << 8) + (e - s) * (int32_t)f) * c->gvol >> 8);
        }
    if (!(pl_lpvg[0] | pl_lpvg[1] | pl_lpvg[2]))
        pl_lpg[2] &= ~PL_LPG_GLIDES;
}
static __attribute__((noinline)) void pl_lp_gates(void)   /* a block on: the TB-303 lanes' gates (closed half a row
                                                           * on) */
{
    uint32_t w, j, i;
    if (pl_lpg[2] & PL_LPG_GLIDES)
        pl_lp_ramps(0);
    for (w = 0; w < 3u; w++)
        for (j = 0; j < 32u && pl_lpg[w] >> j; j++) {
            pl_ln_t *ln;
            pl_voice_t *v;
            if (!(pl_lpg[w] >> j & 1u) || (i = 32u * w + j) >= PL_NLN)
                continue;
            ln = &pl_ln[i];
            if (--ln->gate > 0)
                continue;
            ln->gate = -1;
            pl_lbit(pl_lpg, i, 0);
            v = ln->voice >= 0 ? &pl_v[ln->voice] : 0;
            if (v && v->engine == EN_TB && pl_ln_mine(v, i, ln->gen))
                pl_v_off(v);
        }
}

/* loop lo's cells at its base's row br (lane l at its stream's row 4 br + l) */
static PLAT_COLD void pl_lp_read(uint32_t lo, uint32_t br)
{
    rec_cur_t *c = &pl_lp[lo].cur;
    rec_cell_t cell;
    uint32_t s = 4u * br, l;
    if (!c->s || ((int)s > c->asked && c->row > (int)s + 3))   /* (no cell on these rows: the usual way) */
        return;
    for (l = 0; l < 4u; l++)
        if (rec_cur_at(c, (int)(s + l), &cell))
            pl_ln_cell(4u * lo + l, &cell);
}
/* the preview's row r of the loops (len rows): its steps from their start, a row each, repeated over their length, the
 * last repeat cut there (what it holds ends at their row 0) */
static void pl_lpv_row(uint32_t r, uint32_t len)
{
    const pl_lp_grid_t *g = &pl_lpv.g;
    uint32_t base = g->length, br = r % base, j;
    if (r == 0u && len % base)
        pl_lp_stop(PL_LPV);
    for (j = 0; j < 4u; j++) {
        if (g->steps[j] >> br & 1u)
            pl_ln_event(4u * PL_LPV + j, g->note[j], g->vol, 0, 0, 0);
        else if (pl_lpv.off[j] >> br & 1u)
            pl_ln_event(4u * PL_LPV + j, REC_NOTE_OFF, 0, 0, 0, 0);   /* (NOTE LENGTH and its ties on from its note) */
    }
}
/* the row of a cut loop's window at the loops' row r of this pass (len rows): their rows counted from their start across
 * the length's end, round its cut (the loop plays there what it plays at that row with none, its SHIFT included) */
static uint32_t pl_lp_cut_row(const pl_lp_t *p, uint32_t r, uint32_t len)
{
    return ((uint32_t)pl_lp_pass * len + r) % p->cut;
}
/* ---- LOOPS' stage (player.h): its lanes PL_LPS, read at the loops' rows from the store's stage (pl_lps.cur) ---- */
static int pl_lps_held(uint32_t l, uint32_t r)   /* its lane l held at the loops' row r (player_lp_hold) */
{
    int16_t d = (int16_t)(pl_lp_pass - pl_lph.pass[l]);
    return pl_lph.row[l] != 0xFFu && (d > 0 || (d == 0 && r >= pl_lph.row[l]));
}
static int pl_lps_stood(uint32_t l, uint32_t r)  /* a note asked for on its keys' lane l at row r stands in for its cell */
{
    uint32_t k;
    for (k = 0; k < pl_lpq_n; k++)
        if (pl_lpq[k].ln == PL_LPT + l && pl_lpq[k].row == r)
            return 1;
    return 0;
}
/* MONO's merge counted from the stage's row 0 up to row r (a jump, a start past it, the stage written meanwhile): what
 * playing it through from its start would have left (the stage's rows and the merge: rec.c's, LOOPS' screen's too) */
static PLAT_COLD void pl_lps_from(uint32_t r)
{
    rec_cur_t cu;
    rec_cell_t c4[4];
    int8_t from = -1;
    rec_cur_set_end(&cu, pl_lps.cur.s, pl_lps.cur.e);
    while (cu.row < (int)(4u * r))
        rec_stage_merge(rec_stage_cells(&cu, (int)((uint32_t)cu.row >> 2), c4), c4, &from);
    pl_lps.from = from;
}
/* the stage at row r of the loops (len rows): the lanes held at rest from their row; its cells on the other lanes, but
 * those a note asked for stands in for (MONO: merged onto lane 0, its other lanes at rest). Its row the loops', or over a
 * cut loop (its track's) that loop's window's: round its cut, what sounds over the wrap ending there */
static PLAT_COLD void pl_lps_row(uint32_t r, uint32_t len)
{
    rec_cell_t c4[4];
    uint32_t l, has, held = 0, t = pl_lps.track, lr = r;
    for (l = 0; l < 4u; l++)
        if (pl_lps_held(l, lr)) {
            held |= 1u << l;
            if (pl_ln_busy(PL_LPS + l))
                pl_ln_end(PL_LPS + l);
        }
    if (t < pl_lpn && pl_lp[t].cut && !(r = pl_lp_cut_row(&pl_lp[t], r, len)))
        pl_lp_stop(PL_LPS / 4u);
    if (!pl_lps.cur.s)
        return;
    if (pl_lps.mono) {
        int w;
        for (l = 1; l < 4u; l++)
            if (pl_ln_busy(PL_LPS + l))
                pl_ln_end(PL_LPS + l);
        if (r && pl_lps.at != r)         /* (row 0: the lane sounding over the line goes on, its end there played) */
            pl_lps_from(r);
        has = (uint32_t)rec_stage_cells(&pl_lps.cur, (int)r, c4);
        w = rec_stage_merge((int)has, c4, &pl_lps.from);
        pl_lps.at = (uint8_t)(r + 1u);
        if (w >= 0 && !(held & 1u) && !pl_lps_stood((uint32_t)w, lr))
            pl_ln_cell(PL_LPS, &c4[w]);
        return;
    }
    has = (uint32_t)rec_stage_cells(&pl_lps.cur, (int)r, c4);
    for (l = 0; l < 4u; l++)
        if ((has >> l & 1u) && !(held >> l & 1u) && !pl_lps_stood(l, lr))
            pl_ln_cell(PL_LPS + l, &c4[l]);
}
/* RECORD LIVE's switch at row r of the replay (pl_lpr.on 3: the loops silent from here, their voices let go; 2: a
 * jump landed, the loops on from here, the keys' notes asked for the row it took the place of here), counted */
static __attribute__((noinline)) PLAT_COLD void pl_lpr_row(uint32_t r)
{
    uint32_t i;
    if (pl_lpr.on == 3u) {
        for (i = 0; i < pl_lpn; i++)
            pl_lp_stop(i);
        pl_lpr.kr = (uint8_t)(pl_lpr.zero ? 0u : pl_lpr.kr0 != 0xFFu ? pl_lpr.kr0 : r);
        pl_lpr.kr0 = 0xFF;
        pl_lpr.on = 1;
        pl_lpr.row = 0xFF;
    } else {
        for (i = 0; i < pl_lpq_n; i++)
            if (pl_lpq[i].row == pl_lpr.nat)
                pl_lpq[i].row = (uint8_t)r;
        pl_lpr.on = 0;
        pl_lpr.row = (uint8_t)r;
    }
    pl_lpr.zero = 0;
    pl_lpr.rows = pl_rows_seen;
    pl_lpr.n++;
}
/* a jump landed on row r (len rows; the loops' place before it: row last0 of pass0): counted; the notes asked for at the
 * rows a jump forward passed over dropped, the offs among them played here (the note an off ends is never left
 * sounding: a key's end on a row the jump passed over); the stage's lanes held then go on from here (OVERWRITE); a switch
 * of the rest's (the loops' row from here). Once a landing, never per sample */
static PLAT_COLD void pl_lp_landed(uint32_t r, uint32_t len, uint16_t pass0, int32_t last0)
{
    uint32_t f = pl_lpj.from, skip = (r + len - f) % len, k, j, l;
    pl_lpj.on = 0;
    pl_lpj.n++;
    pl_lpj.lrow = (uint8_t)r;
    for (k = j = 0; k < pl_lpq_n; k++) {
        if (!pl_lpj.back && (pl_lpq[k].row + len - f) % len < skip) {
            if (pl_lpq[k].note == REC_NOTE_OFF)
                pl_ln_event(pl_lpq[k].ln, REC_NOTE_OFF, 0, 0, 0, 0);
            continue;
        }
        pl_lpq[j++] = pl_lpq[k];
    }
    pl_lpq_n = (uint8_t)j;
    for (l = 0; l < 4u; l++) {
        int16_t d = (int16_t)(pass0 - pl_lph.pass[l]);
        if (pl_lph.row[l] != 0xFFu && (d > 0 || (d == 0 && last0 >= (int32_t)pl_lph.row[l]))) {
            pl_lph.pass[l] = pl_lp_pass;
            pl_lph.row[l] = (uint8_t)r;
        }
    }
    pl_lpr.row = (uint8_t)r;             /* (a switch of the rest's: RECORD LIVE's song follows the loops from here) */
    pl_lpr.rows = pl_rows_seen;
    pl_lpr.n++;
}
/* row r of the loops started: a pass more when it is at or before the row played last (but a jump back's), a jump
 * landing, a mute change waiting for this bar line, each loop's cells at its base's row (r - SHIFT) while its repeats
 * last (then it rests: a jump landing there silences it; its last repeat the length cuts stops at its own row 0; the
 * loop told silent and RECORD LIVE's rest unread), the preview's, the stage's, the notes asked for at this row */
static PLAT_COLD void pl_lp_row(uint32_t r)
{
    uint32_t len = (uint32_t)pl_mod->patterns[pl_order[0]].num_rows, i, k, j, landed = pl_lpj.on, sil;
    uint16_t pass0 = pl_lp_pass;
    int32_t last0 = pl_lp_last;
    if (PL_RARE(pl_lpr.on >= 2u))
        pl_lpr_row(r);
    if (PL_RARE(landed) && pl_lpj.back)  /* (a jump back: the same pass) */
        pl_lp_last = (int16_t)((int32_t)r - 1);
    if ((int32_t)r <= pl_lp_last)
        pl_lp_pass++;
    pl_lp_last = (int16_t)r;
    if (PL_RARE(landed))
        pl_lp_landed(r, len, pass0, last0);
    if (pl_lpm.bar && r % pl_lpm.rows == 0u) {
        pl_lpm.eff = pl_lp_silent(pl_lpm.bm, pl_lpm.bs);
        pl_lpm.bar = 0;
        pl_mute = pl_lpm.eff;
        if (PL_RARE(pl_tap_q != 0))
            pl_tap_mutes();
    }
    sil = pl_lps.rest ? 0xFFu : pl_lps.silent;
    for (i = 0; i < pl_lpn && !pl_lpv.alone && pl_lpr.on != 1u; i++) {
        pl_lp_t *p = &pl_lp[i];
        uint32_t base = p->base ? p->base : 1u, end = base * p->repeats, rr = p->shift ? (r + len - p->shift % len) % len : r;
        if (i == sil)                    /* (the stage stands for it) */
            continue;
        if (p->cut) {                    /* (cut: round its cut, a note sounding over its wrap ending there; its base the
                                          * length, once) */
            if (!(rr = pl_lp_cut_row(p, r, len)))
                pl_lp_stop(i);
            pl_lp_read(i, (rr + len - p->shift % len) % len);
            continue;
        }
        if (rr == 0u && end > len && len % base)   /* (its last repeat cut: at its own row 0, its first's again) */
            pl_lp_stop(i);
        if (rr >= end) {
            if (rr == end || landed)
                pl_lp_stop(i);
            continue;
        }
        pl_lp_read(i, rr % base);
    }
    if (PL_RARE(pl_lpv.on) && !pl_lpv.g.mute)
        pl_lpv_row(r, len);
    if (!pl_lpv.alone && pl_lpr.on != 1u && !pl_lps.rest)
        pl_lps_row(r, len);
    for (k = j = 0; k < pl_lpq_n; k++) { /* (the notes asked for at this row, in their order; one heard already, at once,
                                          * only stood in for its cell) */
        if (pl_lpq[k].row == r) {
            if (!(pl_lpq[k].delay & 32u))
                pl_ln_event(pl_lpq[k].ln, pl_lpq[k].note, pl_lpq[k].vol, pl_lpq[k].delay & 16u ? (uint32_t)LF_LEG : 0u,
                            pl_lpq[k].glide, pl_lpq[k].delay & 15u);   /* (delay's 16: a legato) */
        } else {
            pl_lpq[j++] = pl_lpq[k];
        }
    }
    pl_lpq_n = (uint8_t)j;
}
static __attribute__((noinline)) PLAT_COLD void pl_lp_after(int row, uint32_t r)   /* after the lanes source's tick (row: it
                                                                          * started row r) */
{
    if (pl_chasing)                      /* (a chase: no notes; the cursors find their rows when asked) */
        return;
    pl_lpt++;
    pl_lp_tk = (uint8_t)(row ? 0u : pl_lp_tk + 1u);
    if (pl_lpb[0] | pl_lpb[1] | pl_lpb[2])
        pl_lp_tick();
    if (row) {
        pl_lp_ramps(1);                  /* (the last row's glides there) */
        pl_lp_row(r);
    }
}

/* the view of the loops read again from the store (rec_loops: their table, each one's stream); keep: each cursor stays
 * on its row (an edit while they play: heard from the next row), and a loop whose place another took (its instrument,
 * colour or MONO changed, a DELETE LOOP) or whose notes all went (REC into a loop) stops what its lanes hold */
static PLAT_COLD void pl_lp_load(int keep)
{
    rec_loops_t l;
    rec_loop_t e = {0};
    uint32_t i, n = rec_loops(&l, 1) ? 0u : l.n;
    for (i = 0; i < PL_LPV; i++) {
        pl_lp_t *p = &pl_lp[i];
        uint8_t look = 0;
        if (i < n) {
            rec_loop(&l, (int)i, &e);
            look = (uint8_t)(e.colour | e.mono << 4);
        }
        if (keep && i < pl_lpn && (i >= n || p->in.cart != e.cart || p->in.slot != e.slot || p->look != look ||
                                   (p->cur.s && !l.trk[i])))
            pl_lp_stop(i);
        if (i >= n) {
            rec_cur_set(&p->cur, 0);
            continue;
        }
        p->in.cart = e.cart;
        p->in.slot = e.slot;
        p->base = e.base;
        p->repeats = e.repeats;
        p->shift = e.shift;
        p->cut = e.cut;
        p->look = look;
        if (keep && i < pl_lpn)
            rec_cur_reseat(&p->cur, l.trk[i], l.trk_end[i]);
        else
            rec_cur_set_end(&p->cur, l.trk[i], l.trk_end[i]);
    }
    pl_lpn = (uint8_t)n;
}
/* the stage read again from the store (store_stage: written, moved, dropped; a mount, REVERT ALL, seeding): its cursor
 * onto it on its row (keep), or at its start; dropped, what its lanes hold stops (but for REC's hand-over: pl_lps_keep).
 * MONO's merge counted again */
static PLAT_COLD void pl_lps_load(int keep)
{
    uint32_t len;
    const uint8_t *s = store_stage(&len);
    pl_lps.at = 0xFF;
    if (!s || len <= 1u) {
        if (pl_lps.cur.s && !pl_lps_keep)
            pl_lp_stop(PL_LPS / 4u);
        rec_cur_set(&pl_lps.cur, 0);
        return;
    }
    if (keep && pl_lps.cur.s)
        rec_cur_reseat(&pl_lps.cur, s, s + len);
    else
        rec_cur_set_end(&pl_lps.cur, s, s + len);
}
/* the store's watch for LOOPS (the audio held off), reading no more than the edit changed: a loop's stream rewritten or
 * moved (its cursor onto it, on its row; all its notes gone: what its lanes hold stops); the head rewritten (a loop
 * new, gone or another in its place, its base, its repeats); else (a stream back as saved, REVERT, a save) the loops
 * read whole again, which walks every stream the flash holds */
static void pl_lp_watch(uint32_t id)
{
    rec_loops_t l;
    rec_loop_t e = {0};
    const uint8_t *s;
    uint32_t len, i;
    if (id < PL_LPV) {
        if (id >= pl_lpn)                /* (a loop the view has not yet: its head brings it) */
            return;
        if (!(s = store_piece(REC_LOOPS, 0, (uint16_t)id, &len))) {
            pl_lp_load(1);
            return;
        }
        if (len > 1u) {
            rec_cur_reseat(&pl_lp[id].cur, s, s + len);
        } else {
            if (pl_lp[id].cur.s)
                pl_lp_stop(id);
            rec_cur_set(&pl_lp[id].cur, 0);
        }
        return;
    }
    if (id != STORE_PC_HEAD) {
        if (id != STORE_PC_PHEAD)
            pl_lp_load(1);
        return;
    }
    if (rec_loops(&l, 0)) {
        pl_lp_load(1);
        return;
    }
    for (i = 0; i < PL_LPV; i++) {
        pl_lp_t *p = &pl_lp[i];
        uint8_t look;
        if (i >= l.n) {
            if (i < pl_lpn) {
                pl_lp_stop(i);
                rec_cur_set(&p->cur, 0);
            }
            continue;
        }
        rec_loop(&l, (int)i, &e);
        look = (uint8_t)(e.colour | e.mono << 4);
        if (i < pl_lpn && (p->in.cart != e.cart || p->in.slot != e.slot || p->look != look))
            pl_lp_stop(i);
        p->in.cart = e.cart;
        p->in.slot = e.slot;
        p->base = e.base;
        p->repeats = e.repeats;
        p->shift = e.shift;
        p->cut = e.cut;
        p->look = look;
        if (i >= pl_lpn) {               /* (a loop new to the view: its stream, a piece) */
            if (!(s = store_piece(REC_LOOPS, 0, (uint16_t)i, &len))) {
                pl_lp_load(1);
                return;
            }
            rec_cur_set_end(&p->cur, len > 1u ? s : 0, len > 1u ? s + len : 0);
        }
    }
    pl_lpn = l.n;
}
/* the lanes source starts (pl_start_tail; the voices let go before): the view and the stage read, every lane at rest,
 * none held, the passes from 0, no jump queued, the loops' mutes */
static __attribute__((noinline)) void pl_lp_start(void)
{
    pl_lp_load(0);
    pl_lps_load(0);
    pl_lp_rest();
    pl_lpt0 = pl_lpt + 1u;
    pl_lp_pass = 0;
    pl_lp_last = -1;
    pl_lpj.on = 0;
    memset(pl_lph.row, 0xFF, sizeof pl_lph.row);   /* (nothing held: the screen tells OVERWRITE again at the line) */
    pl_mute = pl_lpm.eff;
}
static __attribute__((noinline)) void pl_lp_changed(void)   /* the loops changed (player_source_changed; the view is
                                                             * the watch's): their voices' pan as their mix has it */
{
    uint32_t k;
    for (k = 0; k < PL_NV; k++)
        if (pl_v[k].use == PV_SONG && (pl_v[k].who >> 4) == 1u)
            pl_v[k].pan = (uint8_t)pl_ctxs[1].ch[pl_v[k].who & 15u].pan;
}

/* ---- the transport ---- */
static void pl_tracks_reset(void)        /* the tracks as at a song's start (no instrument yet, its mixer) */
{
    uint32_t c;
    for (c = 0; c < PL_NCH; c++) {
        pl_chan_t *ch = &pl_ch[c];
        ch->has_ins = 0;
        ch->note = ch->row_note = 0;
        ch->voice = -1;
        ch->slide = ch->row_slide = ch->row_acc = 0;
        ch->nna = ch->fad = ch->fadr = 0;
        ch->gate = -1;
        ch->np = ch->npend = 0;
        ch->bend = 0;
        ch->vol = 64;
        ch->pan = pl_sd.mix[c][RM_PAN];
        memcpy(ch->mix, pl_sd.mix[c], RM_N);
        memcpy(pl_handmix[c], pl_sd.mix[c], RM_N);
        ch->level = (int32_t)ch->mix[RM_LEVEL] * 4096 / 127;
        ch->peak = 0;
    }
    memset(pl_tk_skip, 0, sizeof pl_tk_skip);   /* (a take's notes left out ahead: none, the rows counted afresh) */
    pl_sf_off(-1, pl_cur->k);            /* (its FUSION notes' ticks) */
}

static PLAT_COLD void pl_song_release(void)   /* the song's notes let go (they ring out) */
{
    uint32_t i;
    for (i = 0; i < PL_NV; i++)          /* (this replay's: its tracks') */
        if (pl_v[i].use == PV_SONG && pl_v[i].held && (pl_v[i].who >> 4 & 1u) == pl_cur->k)
            pl_v_off(&pl_v[i]);
    for (i = 0; i < PL_NCH; i++)
        pl_ch[i].npend = 0;
    pl_sf_off(-1, pl_cur->k);            /* (its FUSION notes' ticks stop) */
    if (PL_RARE(PL_LANES_SRC(pl_cur)))   /* (LOOPS: every lane at rest) */
        pl_lp_rest();
}

/* the song stopped at its end (AT THE END = STOP): its notes let go and ring out; PLAY plays it again. A DJ deck is
 * paused at its end (its last position's last row: specs/ui/screens/dj.md#playing-and-pausing), what waited for its
 * beat dropped */
static void pl_song_end(void)
{
    pl_song_release();
    if (!pl_cur->dj)                     /* (DJ: the punch-ins are the mix's, not a deck's) */
        fx_punch_stop();
    pl_pu_rows = 0;
    pl_state = PS_END;
    pl_ended = 1;
    pl_kept_pos = pl_kept_row = 0;
    if (PL_RARE(pl_cur->dj) && pl_len) {
        pl_kept_pos = (uint8_t)(pl_len - 1u);
        pl_kept_row = (uint8_t)(pl_rows_of(pl_len - 1u) - 1u);
        pl_dj.jp_kind[PL_SIDE] = 0;
    }
}

/* after the replay's tick (row: it started a row): the tracks' notes start, let go, are cut; every track's
 * latest note follows its pitch, volume and pan. Chasing, only the rows' commands and the tracks' state */
static PLAT_COLD void pl_after_tick(int row)
{
    struct ibxm_fm1_state st;
    struct ibxm_fm1_chan c;
    uint32_t t, tk;
    pl_alloc_k = (int8_t)pl_cur->k;      /* (its notes ask for voices) */
    pl_layer_cuts();
    if (pl_rp)                           /* (its properties open: at its TICKS A ROW and TEMPO as they change, no Fxx) */
        replay_fm1_timing(pl_rp, pl_time_edited() && pl_sd_ok ? (int)pl_sd.ticks : 0, (int)pl_sd.tempo);
    replay_fm1_state(pl_rp, &st);
    if (st.ended != pl_rp_ended) {
        pl_rp_ended = st.ended;
        if (pl_chasing)
            return;
        if (pl_what == PL_LOOP || pl_src) {   /* the pattern loop, a source: each pass at its own tempo again */
            replay_set_position_row(pl_rp, 0, 0);
            replay_fm1_state(pl_rp, &st);
            pl_rp_ended = st.ended;
        } else if (pl_state == PS_PLAY && (pl_sd.flags & RS_STOP)) {
            /* the end of a song that stops: as SONGS' play mode says, else it stops (a looping song loops from its
             * LOOP FROM in every mode: the replay goes on by itself) */
            uint32_t em = pl_what == PL_SONG && !pl_cur->dj ? pl_end_mode : PL_END_OWN;
            if (em == PL_END_REPEAT) {   /* (again from its start) */
                replay_set_position_row(pl_rp, 0, 0);
                replay_fm1_state(pl_rp, &st);
                pl_rp_ended = st.ended;
            } else {
                if (PL_RARE(pl_cur->dj) && pl_onward && pl_dj.ld_on[PL_SIDE] && !pl_dj.stop[PL_SIDE].kind) {   /* (a
                                              * deck's LOAD waiting, no stop under way: its
                                              * song's end is its last bar line, the new song plays on: pl_dj_landing) */
                    pl_cur->restart = PL_LAND | 1u;
                    return;
                }
                if (em == PL_END_NEXT && pl_end_next != 0xFFu)
                    pl_chain = pl_end_next;  /* (the next song from its start, as the next half begins: pl_start out
                                              * of the replay's tick; this one stops at its end meanwhile) */
                pl_song_end();
                return;
            }
        }
    }
    pl_gvol = st.global_vol;
    pl_speed = (uint32_t)st.speed;
    pl_tempo = (uint32_t)st.tempo;
    pl_tick_q16 = pl_tick_len((uint32_t)st.tempo, (uint32_t)st.row);
    if (pl_skip_to >= 0 && st.row_count != pl_skip_rc) {
        pl_cur->restart = (uint16_t)(pl_skip_to + 1);  /* (the row ended: a queued skip lands, a clean start there,
                                                         * pl_clock_block's: this row's notes never start) */
        pl_skip_to = -1;
        return;
    }
    if (row) {
        pl_rows_seen++;
        pl_clk_row();
        if (pl_pu_rows && !--pl_pu_rows)
            fx_punch(-1, 0);
        if (pl_cur->dj && pl_dj_row(&st))   /* (a deck: its loop, its rows and bars counted for DJ) */
            return;                      /* (what waited lands here: this row's notes never start, pl_clock_block's) */
        if (!PL_RARE(PL_LANES_SRC(pl_cur)))
            pl_row_start();
    }
    if (PL_RARE(PL_LANES_SRC(pl_cur))) { /* LOOPS: the replay keeps the time, the lanes play the notes */
        pl_lp_after(row, (uint32_t)st.row);
        return;
    }
    tk = pl_rows_seen << 8 | (uint32_t)st.row;   /* (this row, as a take's notes left out ahead name it) */
    for (t = 0; t < PL_NCH && !pl_chasing; t++) {   /* (a chase's channels: untouched, they start over at its end) */
        pl_chan_t *ch = &pl_ch[t];
        if (t >= (uint32_t)pl_mod->num_channels)
            break;
        replay_fm1_chan(pl_rp, (int)t, &c);
        if (PL_RARE(pl_tk_skip[t][0] == tk))   /* (the EDITOR's take: its note heard at its key, not started again) */
            c.trig = c.leg = 0;
        if (PL_RARE(pl_tk_skip[t][1] == tk))   /* (its end heard at the key's release: not again, a later note going on) */
            c.off = 0;
        ch->bend = c.bend64;
        ch->vol = c.volume;
        ch->pan = c.panning;
        {
            DBG_T(tn);
            if (c.trig && c.key > 0 && c.key <= 96)
                pl_trigger(t, &c);
            else if (PL_RARE(c.leg))
                pl_legato(t, &c);
            else if (ch->npend)
                pl_pending(t);
            PL_DBG_PART(DS_NOTES, tn);   /* (the debug build: REPLAY's notes started) */
        }
        if ((c.off || c.cut) && player_note_hook && t < 16u)
            player_note_hook((uint8_t)t, 0, 0);     /* (MIDI OUT: the track's note sent ends) */
        if (c.off) {
            pl_track_release(t);
            ch->slide = 0;
            ch->gate = -1;
        }
        if (c.cut) {                     /* NOTE CUT: its notes fade out over a block and go (those in the background,
                                          * NEW NOTE's, too) */
            uint32_t i;
            for (i = 0; i < PL_NV; i++)
                if (pl_v[i].use == PV_SONG && pl_v[i].who == t + pl_tbase)
                    pl_v_cut_soon(&pl_v[i]);
            ch->npend = 0;
        }
        if (PL_RARE(c.off || c.cut))      /* (a FUSION note's ticks stop with it) */
            pl_sf_off((int)(t + pl_tbase), 0);
        pl_track_follow(t);
    }
}

/* the EDITOR's take (player_take_cell): track t's cell at row `row` of the pattern loop, just written, heard at its
 * key: its note now, as the replay would start it there (its EDx and Kxx not waited for: it is played now; its
 * instrument the track's from then, the row's own cell going on), or (off) the track's note let go now. at: 0, its row
 * started already; else the row's count: still to come, the cell stands in for itself there once (the replay's start
 * of its note, or its let-go, left out: pl_tk_skip); that row started already, read with it, heard there; read
 * without it (written after), now */
static __attribute__((noinline)) PLAT_COLD void pl_take_cell(uint32_t t, uint32_t row, uint32_t at, uint32_t off)
{
    pl_chan_t *ch = &pl_ch[t];
    const rec_cell_t *read = &pl_cells[t];   /* (the row playing, as the replay read it) */
    rec_cur_t cu;
    rec_cell_t c;
    struct note n;
    struct ibxm_fm1_chan o;
    uint32_t k, rn, ra, rs;
    if (pl_what != PL_LOOP || pl_state != PS_PLAY || !pl_rp || pl_gp_num != (int32_t)pl_loop_pat ||
        t >= (uint32_t)pl_gp.ntrk || t >= (uint32_t)pl_mod->num_channels)
        return;
    if (at > pl_rows_seen)               /* (its row ahead: left out there, this pass) */
        pl_tk_skip[t][off] = at << 8 | row;
    if (off) {
        for (k = 0; k < read->n && read->cmd[k][0] != 0x14u; k++)
            ;
        if (at && pl_rows_seen == at && ((read->has & RC_NOTE) || k < read->n))
            return;                      /* (read with it: the replay lets the note go there) */
        if (player_note_hook && t < 16u)
            player_note_hook((uint8_t)t, 0, 0);     /* (MIDI OUT: the track's note sent ends) */
        pl_track_release(t);
        ch->slide = 0;
        ch->gate = -1;
        pl_sf_off((int)(t + pl_tbase), 0);
        return;
    }
    rec_cur_set_end(&cu, pl_gp.trk[t], pl_gp.trk_end[t]);
    if (!rec_cur_at(&cu, (int)row, &c) || !(c.has & RC_NOTE) || c.note == REC_NOTE_OFF ||
        (at && pl_rows_seen == at && (read->has & RC_NOTE) && read->note == c.note))
        return;                          /* (read with it: heard there) */
    memset(&n, 0, sizeof n);
    pl_cell_note((int)t, &c, &n);
    if (c.has & RC_INS) {                /* (its instrument, as a row's start takes it) */
        if (!ch->has_ins || c.cart != ch->ins.cart || c.slot != ch->ins.slot) {
            ch->np = 0;
            ch->nna |= PL_NN_INS;
        }
        ch->ins.cart = c.cart;
        ch->ins.slot = c.slot;
        ch->has_ins = 1;
    }
    rn = ch->row_note;
    ra = ch->row_acc;
    rs = ch->row_slide;
    ch->row_note = c.note;
    ch->row_acc = ch->row_slide = 0;
    for (k = 0; k < c.n; k++) {          /* (its 303's ACC, SLD; its NEW NOTE) */
        if (c.cmd[k][0] == 0xC0u || c.cmd[k][0] == 0xC2u)
            ch->row_acc = 1;
        if (c.cmd[k][0] == 0xC1u || c.cmd[k][0] == 0xC2u)
            ch->row_slide = 1;
        if (c.cmd[k][0] >= 0xD4u && c.cmd[k][0] <= 0xD7u)
            pl_nn_cmd(ch, c.cmd[k][0], c.cmd[k][1]);
    }
    replay_fm1_note(pl_rp, (int)t, &n);
    replay_fm1_chan(pl_rp, (int)t, &o);
    ch->bend = o.bend64;
    ch->vol = o.volume;
    ch->pan = o.panning;
    pl_alloc_k = (int8_t)pl_cur->k;
    if (o.trig && o.key > 0 && o.key <= 96)
        pl_trigger(t, &o);
    else if (o.leg)
        pl_legato(t, &o);
    pl_track_follow(t);
    ch->row_note = (uint8_t)rn;          /* (the row's own again) */
    ch->row_acc = (uint8_t)ra;
    ch->row_slide = (uint8_t)rs;
}

/* SYNC EXTERNAL (specs/connections.md#clock): the replay that follows the clock (what plays; on DJ the main deck)
 * keeps its place on it. Each block, where the clock is when the block is heard (the last clock's count and
 * arrival, on at its pace; the block plays about a half after it is made) against where the replay is, both in
 * clocks (Q8); its ticks a little shorter or longer till they meet: 4 % for a clock apart, 5 % at most, so it
 * never drifts and the clock's jitter is smoothed. The first block it follows locks it: its place there is the
 * clock's. A beat or more apart (the clock's tempo jumped), its place is taken as the clock's again. Returns the
 * clocks a tick (Q8) to count its ticks with; 0 while the master's START waits for its first clock: it holds */
#define PL_EXT_LAT_US 6000u              /* (a block made now is heard about a half later) */
#define PL_EXT_GAIN 10                   /* (Q16 shorter for each 1/256 clock behind: 2,560 = 3.9 % a clock) */
#define PL_EXT_MOST 3277                 /* (5 %) */
static uint32_t pl_ext_follow(void)
{
    uint32_t seq = pl_ext.seq, n, at, per, rpb, spd, own10, cpt, own, master, dt, tk;
    int32_t err;
    n = pl_ext.n;
    at = pl_ext.at_ms;
    per = pl_ext.per_us;
    PL_BARRIER();
    rpb = pl_sd.rpb ? pl_sd.rpb : 4u;
    spd = pl_speed ? pl_speed : 6u;
    own10 = pl_cur->dj ? pl_bpm10() : pl_ext_bpm10;
    cpt = own10 ? 6144u * pl_ext_bpm10 / (own10 * rpb * spd) : 0u;   /* (24 a beat of the clock's, Q8) */
    if ((seq & 1u) || seq != pl_ext.seq || !per || !cpt)
        return cpt ? cpt : 1u;           /* (being written, no pace yet: as it was) */
    if (!n) {                            /* (START, no clock since: it waits for the first) */
        pl_cur->ext_lock = 0;
        pl_cur->ext_corr = 0;
        return 0;
    }
    dt = plat_ms() - at;
    dt = (dt > 2000u ? 2000u : dt) * 1000u + PL_EXT_LAT_US + pl_block_at * 10000u / 441u;
    master = (n - 1u) * 256u + dt * 256u / per;
    tk = pl_tick_q16 >> 8;
    tk = pl_clock / (tk ? tk : 1u);      /* (the tick's part played, Q8) */
    own = pl_cur->ext_own + (cpt * (tk > 256u ? 256u : tk) >> 8);
    err = (int32_t)(master - own);
    if (!pl_cur->ext_lock || err > 24 * 256 || err < -24 * 256) {
        pl_cur->ext_own += (uint32_t)err;  /* (locked here: its place is the clock's) */
        pl_cur->ext_lock = 1;
        err = 0;
    }
    err *= PL_EXT_GAIN;
    pl_cur->ext_corr = err > PL_EXT_MOST ? PL_EXT_MOST : err < -PL_EXT_MOST ? -PL_EXT_MOST : err;
    return cpt;
}

static void pl_start(uint8_t what, uint8_t num, uint8_t pos, uint8_t row);
static __attribute__((noinline)) void pl_clock_block(void)   /* the ticks due in this block (what plays: its own) */
{
    uint32_t cpt = 0;
    if (!pl_rp || (pl_state != PS_PLAY && pl_state != PS_STEP))
        return;
    if (pl_ext_bpm10 && pl_state == PS_PLAY &&
        (PL_DJ_ON ? !PL_SIDE : pl_cur->k == (PL_SECOND(pl_what) ? 1u : 0u))) {
        if (!(cpt = pl_ext_follow()))
            return;                      /* (the master's START: no clock yet) */
    } else {
        pl_cur->ext_lock = 0;
        pl_cur->ext_corr = 0;
    }
    pl_clock += PL_BLOCK << 16;
ticks:
    pl_onward = 1;
    while (pl_clock >= pl_tick_q16 && pl_rp && (pl_state == PS_PLAY || pl_state == PS_STEP) && !pl_cur->restart) {
        pl_clock -= pl_tick_q16;
        if (pl_state == PS_STEP)
            replay_hold_row(pl_rp);      /* (stepped: the row holds, its tick effects go on) */
        pl_after_tick(replay_fm1_tick(pl_rp));
        pl_cur->ext_own += cpt;
    }
    pl_onward = 0;
    if (PL_RARE(pl_cur->restart & PL_LAND)) {   /* a DJ deck's row: what waited for it lands, the block's ticks go on */
        pl_dj_landing(pl_cur->restart & 3u);
        goto ticks;
    }
    if (pl_cur->restart) {               /* PLAYBACK's K1 landed: every note of the song cut, the effects' tails emptied,
                                          * and the song started afresh at that position (its rows before run through) */
        uint32_t i, to = pl_cur->restart - 1u;
        pl_cur->restart = 0;
        for (i = 0; i < PL_NV; i++)
            if (pl_v[i].use == PV_SONG && (pl_v[i].who >> 4 & 1u) == pl_cur->k)
                pl_v_cut_soon(&pl_v[i]);
        for (i = 0; i < PL_NCH; i++)
            pl_ch[i].npend = 0;
        pl_sf_off(-1, pl_cur->k);
        fx_kill();
        pl_start(PL_SONG, pl_song, (uint8_t)to, 0);
    }
}

/* what plays from now: the song (or the pattern loop) read and built as IBXM's module, its tracks and FX
 * as at its start, at (pos, row): the rows before it run through first (a chase, PS_CHASE).
 * A DJ deck not sounding (paused, at its end, armed, chasing or already being made ready: its arena unused) is
 * made ready over the halves after this one (specs/ui/screens/dj.md#playing-and-pausing), so no half takes the
 * whole start: here the song read, its module built and its first pattern's tracks found (PS_BUILD); in the next
 * half the replay's seek to its first row; in the one after, the rest (pl_start_tail), its first notes then. Each
 * step is what this function did at once, in the same order: the deck sounds as it would have, two halves later */
static void pl_start_tail(uint8_t pos, uint8_t row);
static PLAT_COLD void pl_start(uint8_t what, uint8_t num, uint8_t pos, uint8_t row)
{
    int spread = what == PL_DJ && pl_cur->dj && pl_d2 &&
                 (pl_state == PS_IDLE || pl_state == PS_END || pl_state == PS_ARMED || pl_state == PS_CHASE ||
                  pl_state == PS_BUILD);
    uint8_t had_rp = (uint8_t)(pl_state == PS_BUILD ? pl_cur->build_rp : pl_rp != 0);
    if (PL_RARE(pl_cur->dj))             /* (HOLD's hand: a stepped row's ticks given up) */
        pl_dj.hand_n[PL_SIDE] = 0;
    pl_song_release();
    if (!pl_cur->dj)
        fx_punch_stop();
    pl_pu_rows = 0;
    pl_skip_to = -1;
    pl_cur->restart = 0;
    pl_ended = 0;
    pl_what = what;
    pl_lcue = 0;                         /* (something plays: the loops' hold for the keys over) */
    pl_lpr.on = pl_lpr.pend;             /* (and RECORD LIVE's rest: player_lp_rest sets it again after; a silent start
                                          * from its first row, which may start here) */
    pl_lpr.pend = 0;
    pl_cur->ext_lock = 0;                /* (on a clock: locked afresh where it starts) */
    pl_cur->ext_corr = 0;
    if (what != PL_SONG) {               /* (something else plays: PLAYBACK's speed and volume back to 1.0, 0 dB;
                                          * SONGS' play mode off, the songs end as their AT THE END says) */
        pl_ps_share = 65536u;
        pl_sv_db = 0;
        pl_end_mode = PL_END_OWN;
        pl_chain = 0xFF;
    }
    if (what != PL_DJ)                   /* (DJ's tempo share: only DJ's decks; a song PLAYBACK's speed) */
        pl_tscale = what == PL_SONG && !pl_cur->dj ? pl_ps_share : 65536u;
    if (what == PL_SONG)
        pl_song = num;
    else if (what == PL_LOOP)
        pl_loop_pat = num;
    pl_sd_ok = !pl_rec_song(&pl_sd);     /* (a source's own: LOOPS) */
    if (!pl_sd_ok) {                     /* (no song: the pattern loop at its defaults) */
        memset(&pl_sd, 0, sizeof pl_sd);
        pl_sd.tempo = 125;
        pl_sd.ticks = 6;
        pl_sd.rpb = 4;
        pl_sd.swing = 50;
        pl_sd.gvol = 64;
        pl_sd.len = 0;
        {
            uint32_t t;
            for (t = 0; t < PL_NCH; t++) {
                pl_sd.mix[t][RM_LEVEL] = 0x7F;
                pl_sd.mix[t][RM_PAN] = 0x80;
            }
        }
    }
    if (what == PL_LOOP) {
        pl_order1 = num;
        pl_order = &pl_order1;
        pl_len = 1;
        pos = 0;
        if (pl_lt.ticks) {               /* (its own timing: player_play_pattern_at, LOOPS' LOAD's preview) */
            pl_sd.tempo = pl_lt.tempo;
            pl_sd.ticks = pl_lt.ticks;
            pl_sd.rpb = pl_lt.rpb;
            pl_sd.swing = pl_lt.swing;
        }
    } else {
        pl_order = pl_sd.order;
        pl_len = pl_sd_ok ? pl_sd.len : 0;
    }
    pl_state = PS_IDLE;
    pl_cur->build = 0;
    if (spread) {
        if (!pl_len || !pl_ib_module())
            return;
        pl_gp_load(pl_order[0]);         /* (what the replay's seek reads first: its tracks found now) */
        pl_go_pos = (uint8_t)(pos >= pl_len ? pl_len - 1u : pos);
        pl_go_row = row;
        pl_state = PS_BUILD;
        pl_cur->build = 1;
        pl_cur->build_rp = had_rp;
        pl_cur->build_at = pl_halves;
        return;
    }
    if (!pl_len || !pl_ib_build())
        return;
    pl_start_tail(pos, row);
}
/* a DJ deck's start made ready (PS_BUILD): its next step, one a half after the start's own (pl_start) */
static void pl_build_step(void)
{
    if (pl_cur->build_at == pl_halves)
        return;
    pl_cur->build_at = pl_halves;
    if (pl_cur->build == 1) {            /* the replay, set at its first row */
        pl_cur->build = 2;
        if (!pl_ib_replay()) {
            pl_cur->build = 0;
            pl_state = PS_IDLE;
        }
        return;
    }
    pl_cur->build = 0;                   /* the rest of the start: the deck from here as pl_start had it */
    pl_state = PS_IDLE;
    pl_start_tail(pl_go_pos, pl_go_row);
    if (PL_RARE(pl_step_after) && pl_state != PS_CHASE) {   /* (HOLD's hand started it: stepped, its row held) */
        if (pl_state == PS_PLAY)
            pl_state = PS_STEP;
        pl_step_after = 0;
    }
}
/* nothing played yet (player_cue): the song held, its FX setup in the effects and its time in the clock, so the keys
 * play as a synth through what the FX page shows, at its tempo (pl_cur: the first replay; its notes untouched) */
static void pl_cue_load(void)
{
    fx_setup_keep(pl_sd_ok ? pl_sd.fx : 0, pl_mine_e, pl_mine_codes);
    pl_speed = pl_sd_ok && pl_sd.ticks ? pl_sd.ticks : 6u;
    pl_tempo = pl_sd_ok ? pl_sd.tempo : 125u;
    pl_tick_q16 = pl_tick_len(pl_tempo, 0);
}

static PLAT_COLD void pl_start_tail(uint8_t pos, uint8_t row)
{
    if (pos >= pl_len)
        pos = (uint8_t)(pl_len - 1u);
    if (pl_cur->dj)                      /* (a deck: its song's own effects; the shared ones are DJ's) */
        fx_strip_setup(&pl_dj.strip[PL_SIDE], pl_sd_ok ? pl_sd.fx : 0);
    else                                 /* (the FX page's effect under the cursor kept as it plays) */
        fx_setup_keep(pl_sd_ok ? pl_sd.fx : 0, pl_mine_e, pl_mine_codes);
    pl_tracks_reset();
    pl_src_insts();
    pl_gvol = pl_sd.gvol;
    pl_speed = pl_sd.ticks;
    pl_tempo = pl_sd.tempo;
    pl_tick_q16 = pl_tick_len(pl_sd.tempo, 0);
    pl_clock = 0;
    pl_rows_seen = 0;
    fx_clk.beat = fx_clk.frac = 0;
    pl_cap_beat = pl_cap_frac = 0;
    pl_duck_env = 0;
    pl_go_pos = pos;
    pl_go_row = row;
    pl_state = pos || row ? PS_CHASE : PS_PLAY;
    if (PL_RARE(PL_LANES_SRC(pl_cur)))
        pl_lp_start();                   /* (LOOPS: the loops read, their lanes at rest) */
    if (pl_state == PS_PLAY && pl_cur->arm) {   /* (DJ: armed, its notes wait for its start: pl_go) */
        pl_state = PS_ARMED;
        pl_cur->arm_chased = 0;
        return;
    }
    if (pl_state == PS_PLAY)
        pl_after_tick(1);                /* (row 0, processed by the replay's start: its notes now) */
}

static void pl_chase(void)               /* a half's share of the chase */
{
    uint32_t n;
    struct ibxm_fm1_state st;
    pl_chasing = 1;
    if (!pl_rows_seen)
        pl_after_tick(1);                /* (row 0's commands) */
    for (n = 0; n < PL_CHASE_ROWS; n++) {
        replay_fm1_state(pl_rp, &st);
        if (st.seq_pos == (int)pl_go_pos && st.row == (int)pl_go_row)
            break;
        if (pl_rows_seen > 65536u || (st.ended && pl_rows_seen > 1u)) {   /* (never there: from there as at the start) */
            replay_set_position_row(pl_rp, pl_go_pos, pl_go_row);
            break;
        }
        replay_fm1_chase_row(pl_rp);     /* (its cells and path only: the channels start over at the end) */
        pl_after_tick(1);
    }
    pl_chasing = 0;
    replay_fm1_state(pl_rp, &st);
    if ((st.seq_pos == (int)pl_go_pos && st.row == (int)pl_go_row) || n < PL_CHASE_ROWS) {
        if (n > PL_CHASE_ARRIVE && !pl_cur->arm)
            return;                      /* (there: it starts in the next half, its first notes with little chase; an
                                          * armed deck's notes wait for its start: armed at once, as before) */
        pl_rp_ended = st.ended;
        if (pl_cur->arm) {               /* (DJ: there, armed; its row's notes at pl_go) */
            pl_state = PS_ARMED;
            pl_cur->arm_chased = 1;
            pl_clock = 0;
            return;
        }
        pl_state = pl_step_after ? PS_STEP : PS_PLAY;
        pl_step_after = 0;
        pl_clock = 0;
        {                                /* (the trigger flags the chase left: its notes are not this row's) */
            struct ibxm_fm1_chan c;
            uint32_t t;
            for (t = 0; t < (uint32_t)pl_mod->num_channels; t++)
                replay_fm1_chan(pl_rp, (int)t, &c);
        }
        replay_set_position_row(pl_rp, pl_go_pos, pl_go_row);   /* (the row again: its notes) */
        pl_rows_seen--;                  /* (the chase counted it: once, or the music clock runs a row ahead) */
        pl_after_tick(1);
    }
}

static void pl_pause(void)               /* what plays pauses and keeps its place; its notes ring out */
{
    struct ibxm_fm1_state st;
    if (pl_state != PS_PLAY && pl_state != PS_CHASE && pl_state != PS_STEP && pl_state != PS_ARMED &&
        pl_state != PS_HELD && pl_state != PS_BUILD)
        return;
    pl_step_after = 0;
    pl_cur->arm = 0;
    pl_cur->build = 0;                   /* (a start being made ready: given up, its place kept as a chase's) */
    pl_skip_to = -1;                     /* (a K1 skip waiting for its row's end, or its restart: given up) */
    pl_cur->restart = 0;
    if (PL_RARE(pl_cur->dj)) {           /* (HOLD's hand: a stepped row's ticks given up; what waited for a bar line or
                                          * a beat dropped) */
        pl_dj.hand_n[PL_SIDE] = 0;
        pl_dj.ld_on[PL_SIDE] = pl_dj.jp_kind[PL_SIDE] = 0;
    }
    if ((pl_state == PS_PLAY || pl_state == PS_STEP || pl_state == PS_HELD) && pl_rp) {
        replay_fm1_state(pl_rp, &st);
        pl_kept_pos = (uint8_t)st.seq_pos;
        pl_kept_row = (uint8_t)st.row;
    } else {
        pl_kept_pos = pl_go_pos;
        pl_kept_row = pl_go_row;
    }
    if (PL_RARE(pl_lpr.on) && PL_LANES_SRC(pl_cur)) {   /* (RECORD LIVE's rest: the loops' place is theirs, not the
                                                         * replay's; a jump queued: where it went) */
        if (pl_lpr.on == 1u || pl_lpr.on == 2u) {
            pl_kept_pos = 0;
            pl_kept_row = pl_lpr.kr;
        }
        pl_lpr.on = 0;
    }
    pl_song_release();
    if (!pl_cur->dj)
        fx_punch_stop();
    pl_pu_rows = 0;
    pl_state = PS_IDLE;
    if (PL_RARE(PL_LANES_SRC(pl_cur))) { /* (LOOPS paused: a jump queued goes, the replay's next row as it was) */
        if (pl_lpj.on && pl_rp)
            replay_queue_row(pl_rp, 0, pl_lpj.from);
        pl_lpj.on = 0;
    }
}

/* PLAYBACK's stepping (player_step): the first step pauses (its notes let go) and plays the row it is on
 * again; then a row forward, or back as if it came next (no reset, no replay from the pattern's start); the
 * row holds between. From paused: what is paused, at its place, stepped there (a chase first if needed) */
static void pl_steps(int d)
{
    struct ibxm_fm1_state st;
    pl_skip_to = -1;                     /* (stepping: a K1 skip waiting, or its restart, given up) */
    pl_cur->restart = 0;
    if (pl_state == PS_PLAY && pl_rp) {
        replay_fm1_state(pl_rp, &st);
        pl_song_release();
        fx_punch_stop();
        pl_pu_rows = 0;
        pl_state = PS_STEP;
        replay_jump_row(pl_rp, st.seq_pos, st.row);
        pl_after_tick(1);
    } else if (pl_state == PS_STEP && pl_rp) {
        replay_fm1_state(pl_rp, &st);
        if (d > 0) {
            replay_next_row(pl_rp);
        } else {
            int pos = st.seq_pos, row = st.row;
            if (d < 0 && row > 0) {
                row--;
            } else if (d < 0 && pos > 0) {
                pos--;
                row = pl_mod->patterns[pl_order[pos]].num_rows - 1;
            }
            replay_jump_row(pl_rp, pos, row);
        }
        pl_after_tick(1);
    } else if (pl_state == PS_IDLE || pl_state == PS_END) {
        uint8_t pos = pl_ended ? 0 : pl_kept_pos, row = pl_ended ? 0 : pl_kept_row;
        if (pl_what == PL_NONE)
            return;
        pl_step_after = 1;
        pl_start(pl_what, pl_what == PL_LOOP ? pl_loop_pat : pl_song, pl_what == PL_LOOP ? 0 : pos, row);
        if (pl_state == PS_PLAY)         /* (from its start: row 0's notes are sounding) */
            pl_state = PS_STEP;
        if (pl_state != PS_CHASE)
            pl_step_after = 0;
    }
    pl_clock = 0;
}

static void pl_cut_all(void)             /* all sound off: every voice fades out over a block and goes */
{
    uint32_t i;
    for (i = 0; i < PL_NV; i++)
        if (pl_v[i].use != PV_FREE)
            pl_v_cut_soon(&pl_v[i]);
    for (i = 0; i < 2u * PL_NCH; i++)
        PL_CH(i).npend = 0;
    pl_sf_off(-1, 2u);
    pl_nkeys = 0;
    pl_kf_off(-1);                       /* (the keys' FUSION layers still to start: never) */
    pl_arp.n = 0;                        /* (the arpeggio's notes go too: it waits for a key) */
    pl_arp.sounding = 0;
    fx_kill();
    fx_punch_stop();
    pl_pu_rows = 0;
}

/* ---- DJ: the decks' own work in the audio context (specs/ui/screens/dj.md) ---- */
#define PL_BRAKE_F 22050u                /* BRAKE: to a stop in 0.5 s */
#define PL_BACK_F 44100u                 /* BACKSPIN: to a stop in 1 s, three times as fast at first */
#define PL_SPINUP_F 4410u                /* a stop let go: spinning up again in 0.1 s */
#define PL_ECHO_RING 176400u             /* ECHO OUT's echoes ring on 4 s */
#define PL_REV_RING 264600u              /* REVERB OUT's reverb 6 s */
/* a dB's gain, -24 to +12 dB (Q12: VOLUME's to +6, KEYS GAIN's to +12); the SMOOTH crossfader's law (a quarter
 * cosine, Q12, 0-32) */
static const int16_t PL_VOL_Q12[37] = {258, 290, 325, 365, 410, 460, 516, 579, 649, 728, 817, 917, 1029, 1154, 1295,
                                       1453, 1631, 1830, 2053, 2303, 2584, 2900, 3254, 3651, 4096, 4596, 5157, 5786,
                                       6492, 7284, 8173, 9170, 10289, 11544, 12953, 14533, 16306};
static const int16_t PL_COS_Q12[33] = {4096, 4091, 4076, 4052, 4017, 3973, 3920, 3857, 3784, 3703, 3612, 3513, 3406,
                                       3290, 3166, 3035, 2896, 2751, 2598, 2440, 2276, 2106, 1931, 1751, 1567, 1380,
                                       1189, 995, 799, 601, 401, 201, 0};

/* a ghost let go, back in its engine after its forward work (pl_forward), under hearing
 * (specs/proposals/202611121830-ghost-notes.md, section 5): the most its note still reaches (xx_heard, ../eng/fwd.h) at
 * the most gain its render takes, under PL_QUIET. The gain: its own (its level; a Juno-106's LEVEL, its level being in
 * its engine's), with PLAYBACK's VOLUME or KEYS GAIN where over 0 dB; its track's LEVEL and DUCK, never over 0 dB, left
 * out (a note that would be heard is never dropped) */
static PLAT_COLD int pl_gh_quiet(const pl_voice_t *v, const pl_eng_t *eng)
{
    uint32_t e = v->engine;
    int32_t h = e == EN_DX7 ? dx7_heard(&eng->u.dx) : e == EN_JUNO ? juno_heard(&eng->u.ju)
              : e == EN_SAMP ? samp_heard(&eng->u.sm) : chip_heard(&eng->u.ch);
    int32_t g = e == EN_JUNO ? (int32_t)(((int64_t)PL_ENG_Q12 * v->trim) >> 12) : v->gain;
    int db = v->use == PV_KEY ? pl_kg_db : pl_sv_db;
    if (db > 0)
        g = (int32_t)(((int64_t)g * PL_VOL_Q12[db + 24]) >> 12);
    return (((int64_t)h * g) >> 12) < PL_QUIET;
}

static int32_t pl_log2_q16(uint32_t x)   /* log2(x / 65536), Q16 (x > 0); within 0.01 */
{
    int32_t e = 0, m;
    while (x >= 131072u) {
        x >>= 1;
        e++;
    }
    while (x < 65536u) {
        x <<= 1;
        e--;
    }
    m = (int32_t)x - 65536;              /* log2(1 + m) ~ m (1.3465 - 0.3465 m) */
    return e * 65536 + (int32_t)(((int64_t)m * (88245 - ((22708 * (int64_t)m) >> 16))) >> 16);
}
static uint32_t pl_bar_rows(void)        /* the current replay's bar: BEATS A BAR beats of ROWS A BEAT rows */
{
    uint32_t rpb = pl_sd.rpb ? pl_sd.rpb : 4u, beats = pl_sd.fx ? pl_sd.fx[11] : 4u;
    return rpb * (beats < 1u ? 4u : beats > 16u ? 16u : beats);
}
static uint32_t pl_row_frames(void) { return (uint32_t)(((uint64_t)(pl_speed ? pl_speed : 6u) * pl_tick_q16) >> 16); }
static PLAT_COLD uint32_t pl_rows_of(uint32_t pos) { return pl_mod && pos < pl_len ? (uint32_t)pl_mod->patterns[pl_order[pos]].num_rows : 64u; }
static int pl_deck_runs(uint32_t k)      /* a deck plays (a stop's or a ROLL's counting included) */
{
    uint8_t s = pl_ctxs[k].state;        /* (a start being made ready does not run yet: it leads nothing; HOLD's hand
                                          * steps a held deck: it does not play) */
    return s == PS_PLAY || s == PS_HELD || (s == PS_CHASE && !pl_ctxs[k].arm && !pl_ctxs[k].step_after);
}

/* a deck's row started (pl_after_tick): its row and bar counted for DJ (BACKSPIN's rows back are no bar line: a held
 * stop's counted place has its own, pl_dj_stop_block); what waits for this row, played into with no stop under way,
 * lands (1: pl_clock_block's, this row's notes not started); its loop round (a jump queued for the row's end, as a
 * pattern break), in pl_dj_land's counted rows too (a ROLL counts no place) */
static int pl_dj_row(const struct ibxm_fm1_state *st)
{
    uint32_t k = PL_SIDE, br = pl_bar_rows(), bar = br && (uint32_t)st->row % br == 0u, stop = pl_dj.stop[k].kind;
    pl_dloop_t *lp = &pl_dj.loop[k];
    if (pl_chasing && !pl_dj_counting)
        return 0;
    pl_dj.row_now[k] = 1;
    if (bar && stop != PL_STOP_BRAKE && stop != PL_STOP_BACKSPIN)
        pl_dj.bar_now[k] = 1;
    if (PL_RARE(pl_onward && !stop && (pl_dj.ld_on[k] | pl_dj.jp_kind[k]))) {
        uint32_t rpb = pl_sd.rpb ? pl_sd.rpb : 4u;
        if (bar && pl_dj.ld_on[k]) {
            pl_cur->restart = PL_LAND | 1u;
            return 1;
        }
        if (pl_dj.jp_kind[k] && (uint32_t)st->row % rpb == 0u) {
            pl_cur->restart = PL_LAND | 2u;
            return 1;
        }
    }
    if (!lp->kind || (pl_chasing && lp->roll) || stop == PL_STOP_BACKSPIN)   /* (BACKSPIN's rows back go round the loop
                                          * by themselves: pl_dj_back) */
        return 0;
    if (lp->kind == PL_DLOOP_PATTERN) {  /* the position over and over, its breaks and jumps brought back too */
        if (st->seq_pos != lp->pos || (uint32_t)st->row + 1u >= pl_rows_of(lp->pos))
            replay_queue_row(pl_rp, lp->pos, 0);
        return 0;
    }
    if (st->seq_pos == lp->pos && st->row == lp->row)
        lp->n = 0;
    else
        lp->n++;
    if ((uint32_t)lp->n + 1u >= lp->rows)
        replay_queue_row(pl_rp, lp->pos, lp->row);
    return 0;
}

/* what waited for the current deck's row lands there (pl_dj_row; specs/ui/screens/dj.md#loading, #the-pads). how 1: a
 * LOAD: the song playing stops on its bar line and the new one plays on from its start, at the tempo asked, its
 * mutes, loop and KEY cleared, its filter as it is: all in this half (a deck started again while it plays), and a
 * JUMP or MOVE waiting dropped. how 2: a JUMP to its place, a MOVE into its bar on the beat the deck plays (the same
 * row of its bar), the row's time going on; a loop goes along (REPEAT PATTERN to the position, REPEAT bars to the
 * block around, a free LOOP from there; a ROLL stays) */
static PLAT_COLD void pl_dj_landing(uint32_t how)
{
    uint32_t k = PL_SIDE;
    pl_dloop_t *lp = &pl_dj.loop[k];
    struct ibxm_fm1_state st;
    pl_cur->restart = 0;
    if (how == 1u) {
        pl_dj.ld_on[k] = 0;
        pl_dj.jp_kind[k] = 0;
        pl_dj.loads[k]++;
        pl_dj.key0[k] = 1;
        memset(lp, 0, sizeof *lp);
        pl_mute = 0;
        pl_tscale = pl_dj.ld_share[k];
        pl_cur->bpm_fix = pl_dj.ld_fix[k];
        pl_song = pl_dj.ld_song[k];
        pl_start(PL_DJ, pl_song, 0, 0); /* (playing: not spread over halves; its row 0's notes in this block) */
        return;
    }
    {
        uint32_t kind = pl_dj.jp_kind[k], pos = pl_dj.jp_pos[k], row = pl_dj.jp_row[k], rows;
        pl_dj.jp_kind[k] = 0;
        pl_dj.jumps[k]++;
        if (!pl_rp || !pl_len)
            return;
        replay_fm1_state(pl_rp, &st);
        pos = pos < pl_len ? pos : pl_len - 1u;
        if ((kind & 3u) == 2u)           /* (MOVE: on the beat of the bar it was playing) */
            row += (uint32_t)st.row % (pl_bar_rows() ? pl_bar_rows() : 16u);
        rows = pl_rows_of(pos);
        row = row < rows ? row : rows - 1u;
        if (lp->kind == PL_DLOOP_PATTERN) {
            lp->pos = (uint8_t)pos;
        } else if (lp->kind == PL_DLOOP_ROWS && !lp->roll) {
            uint32_t start = kind & 4u ? row / lp->rows * lp->rows : row;
            lp->pos = (uint8_t)pos;
            lp->row = (uint8_t)start;
            lp->n = (uint16_t)(row > start ? row - start - 1u : 0u);   /* (pl_dj_row counts this row: row - start) */
        }
        pl_song_release();
        replay_jump_row(pl_rp, (int)pos, (int)row);
        pl_ended = 0;
        pl_rows_seen--;                  /* (the beat row counted: this one in its place) */
        pl_after_tick(1);
    }
}

/* the current deck plays on from where it would have been: from (pos, row) when the hands took it, frames
 * later at its tempo, through its song's flow (its jumps and breaks, round a LOOP or REPEAT set; the rows passed run
 * silently) */
static void pl_dj_land(uint8_t pos, uint8_t row, uint32_t frames, uint32_t row_frames)
{
    struct ibxm_fm1_state st;
    struct ibxm_fm1_chan c;
    uint32_t n = row_frames ? frames / row_frames : 0u, rem = row_frames ? frames - n * row_frames : 0u, i, t, ticks;
    pl_dloop_t *lp = &pl_dj.loop[PL_SIDE];
    if (!pl_rp)
        return;
    pl_song_release();
    pl_chasing = 1;
    pl_dj_counting = 1;                  /* (pl_dj_row: a loop goes round here too) */
    if (lp->kind == PL_DLOOP_ROWS)       /* (counted from where the hands took it: pl_dj_row counts on) */
        lp->n = (uint16_t)(lp->pos == pos && row >= lp->row ? row - lp->row - (row > lp->row) : lp->n);
    replay_jump_row(pl_rp, pos, row);
    pl_after_tick(1);
    for (i = 0; i < n && i < 4096u; i++) {
        replay_next_row(pl_rp);
        pl_after_tick(1);
    }
    pl_chasing = 0;
    pl_dj_counting = 0;
    replay_fm1_state(pl_rp, &st);
    for (t = 0; t < (uint32_t)pl_mod->num_channels; t++)
        replay_fm1_chan(pl_rp, (int)t, &c);   /* (the flags the silent rows left) */
    replay_jump_row(pl_rp, st.seq_pos, st.row);   /* (the row again: its notes) */
    pl_state = PS_PLAY;
    pl_clock = 0;
    pl_after_tick(1);
    rem = rem < 65535u ? rem : 65535u;   /* (into the row: its ticks, then the tick's frames) */
    ticks = pl_tick_q16 ? (rem << 16) / pl_tick_q16 : 0u;
    for (i = 0; i < ticks && i + 1u < pl_speed && pl_state == PS_PLAY; i++)
        pl_after_tick(replay_fm1_tick(pl_rp));
    pl_clock = (rem << 16) - i * pl_tick_q16;
    if (pl_clock >= pl_tick_q16)
        pl_clock = pl_tick_q16 - 1u;
}

static void pl_go(void)                  /* the current deck, armed, starts now */
{
    struct ibxm_fm1_chan c;
    uint32_t t;
    if (pl_state != PS_ARMED)
        return;
    pl_cur->arm = 0;
    pl_state = PS_PLAY;
    pl_clock = 0;
    if (pl_cur->arm_chased) {            /* (its row again: the chase's flags dropped, its notes now) */
        for (t = 0; t < (uint32_t)pl_mod->num_channels; t++)
            replay_fm1_chan(pl_rp, (int)t, &c);
        replay_set_position_row(pl_rp, pl_go_pos, pl_go_row);
        pl_rows_seen--;                  /* (the chase counted it: once) */
    }
    pl_after_tick(1);
}

static void pl_dj_cut(uint32_t k)        /* a deck's voices fade out over a block and go (k: its side) */
{
    uint32_t i, m = pl_ctxs[k].k;
    for (i = 0; i < PL_NV; i++)
        if (pl_v[i].use == PV_SONG && (pl_v[i].who >> 4 & 1u) == m)
            pl_v_cut_soon(&pl_v[i]);
}

static void pl_dj_back(void)             /* BACKSPIN: the current deck a row back (round a loop), its notes */
{
    struct ibxm_fm1_state st;
    pl_dloop_t *lp = &pl_dj.loop[PL_SIDE];
    int pos, row;
    replay_fm1_state(pl_rp, &st);
    pos = st.seq_pos;
    row = st.row;
    if (lp->kind == PL_DLOOP_ROWS && pos == lp->pos && row == lp->row) {   /* (round the loop: to its end) */
        row = lp->row + lp->rows - 1;
        if (row >= (int)pl_rows_of((uint32_t)pos))
            row = (int)pl_rows_of((uint32_t)pos) - 1;
    } else if (lp->kind == PL_DLOOP_PATTERN && row == 0) {
        row = (int)pl_rows_of((uint32_t)pos) - 1;
    } else if (row > 0) {
        row--;
    } else if (pos > 0) {
        pos--;
        row = (int)pl_rows_of((uint32_t)pos) - 1;
    } else {
        return;
    }
    replay_jump_row(pl_rp, pos, row);
    pl_after_tick(1);
}

/* a deck's stop, a block on (before its ticks): BRAKE and BACKSPIN bend and fade its voices as the record
 * slows; ECHO OUT and REVERB OUT stop it on its next beat; stood, it is silent, its place counting on */
static void pl_dj_stop_block(uint32_t k)
{
    pl_stop_t *s = &pl_dj.stop[k];
    int32_t bend = 0, gain = 4096;
    pl_use(k);
    if (s->spin) {                       /* (let go: spinning up from low, its notes rising) */
        uint32_t x = (PL_SPINUP_F - s->spin) * 65536u / PL_SPINUP_F;
        x = x < 4096u ? 4096u : x;
        bend = (768 * pl_log2_q16(x)) >> 16;
        gain = (int32_t)(x >> 4);
        s->spin = s->spin > PL_BLOCK ? s->spin - PL_BLOCK : 0u;
    }
    if (s->kind) {
        if (s->row_frames && (s->kind == PL_STOP_BRAKE || s->kind == PL_STOP_BACKSPIN || s->stood)) {
            uint32_t a = s->frames / s->row_frames, b = (s->frames + PL_BLOCK) / s->row_frames, br = pl_bar_rows();
            if (b != a && br && (s->row + b) % br == 0u)
                pl_dj.bar_now[k] = 1;        /* (its rows stand or go back: its counted place's bar lines, which a
                                              * synced start waits for) */
        }
        s->frames += PL_BLOCK;
        if (!s->stood && s->kind == PL_STOP_BRAKE) {
            uint32_t x = s->frames >= PL_BRAKE_F ? 0u : 65536u - s->frames * 65536u / PL_BRAKE_F;
            bend = x ? (768 * pl_log2_q16(x)) >> 16 : -3072;
            bend = bend < -3072 ? -3072 : bend;   /* (four octaves down at most) */
            gain = (int32_t)(x >> 4);
            if (!x) {
                s->stood = 1;
                pl_dj_cut(k);
            }
        } else if (!s->stood && s->kind == PL_STOP_BACKSPIN) {
            uint32_t x = s->frames >= PL_BACK_F ? 0u : 65536u - s->frames * 65536u / PL_BACK_F;
            bend = x ? (768 * pl_log2_q16(3u * x)) >> 16 : -3072;
            bend = bend < -3072 ? -3072 : bend;
            gain = x > 6554u ? 4096 : (int32_t)(x * 10u >> 4);   /* (the last tenth fading) */
            s->back += (3u * x * PL_BLOCK) >> 8;   /* (rows back at three times the row rate, slowing: Q8 frames) */
            while (x && s->row_frames && s->back >= s->row_frames << 8) {
                s->back -= s->row_frames << 8;
                pl_dj_back();
            }
            if (!x) {
                s->stood = 1;
                pl_dj_cut(k);
            }
        } else if (!s->stood && s->beat_wait && pl_rp) {   /* ECHO / REVERB OUT: its next beat */
            struct ibxm_fm1_state st;
            uint32_t rpb = pl_sd.rpb ? pl_sd.rpb : 4u, was = s->last_row;
            replay_fm1_state(pl_rp, &st);
            s->last_row = (uint8_t)st.row;
            if ((uint32_t)st.row != was && (uint32_t)st.row % rpb == 0u) {
                s->stood = 1;
                s->beat_wait = 0;
                pl_dj_cut(k);
                if (pl_state == PS_PLAY || pl_state == PS_STEP)
                    pl_state = PS_HELD;
                pl_dj.ring[k] = s->kind == PL_STOP_ECHO ? PL_ECHO_RING : PL_REV_RING;
                pl_dj.ring_fx[k] = s->kind == PL_STOP_ECHO ? 1u : 2u;
            }
        }
        if (s->stood) {
            gain = 0;
            if (s->stay && !s->held) {   /* (let go to stay: paused where the stop left it) */
                s->kind = PL_STOP_NONE;
                pl_pause();
            }
        }
    }
    pl_dj.sbend[k] = bend;
    pl_dj.sgain[k] = gain;
    if (pl_dj.ring[k])
        pl_dj.ring[k] = pl_dj.ring[k] > PL_BLOCK ? pl_dj.ring[k] - PL_BLOCK : 0u;
}

/* KEY and a stop's bend on a deck's voices, when they change */
static void pl_dj_pitch(uint32_t k)
{
    int32_t want = (pl_dj.key0[k] ? 0 : pl_djm.key[k]) * 64 + pl_dj.sbend[k];   /* (key0: a LOAD landed, KEY 0) */
    uint32_t i, m = pl_ctxs[k].k;        /* (k its side, m its voices' memory) */
    if (want == pl_dj.pbend[k])
        return;
    pl_dj.pbend[k] = want;
    pl_ctxs[k].key64 = want;
    for (i = 0; i < PL_NV; i++) {
        pl_voice_t *v = &pl_v[i];
        if (v->use == PV_SONG && (v->who >> 4 & 1u) == m && v->engine != EN_FUS)
            pl_v_pitch(v, PL_CH(v->who).bend + want);
    }
}

/* ---- DJ's LFOs (specs/ui/screens/dj.md#the-lfo-pads), as the playground's lfoRun: each swings by itself
 * from `from` to `to` and back, its phase counted a block at a time; what comes out is smoothed over ~15 ms;
 * switched off, its swing fades out over 0.2 s. The shapes move as a hand on a knob would ---- */
#define PL_LFO_SLEW 3021                 /* 1 - exp(-64 / 44100 / 0.015), Q15 */
#define PL_LFO_FADE 238                  /* 64 / 44100 / 0.2, Q15 */
#define PL_TRI_E 11141                   /* TRIANGLE's eased sixth (0.17), Q16 */
#define PL_TRI_K2 18494                  /* 2 x 0.17 x 0.83, Q16 */
static uint32_t pl_rnd = 0x9E3779B9u;
static int32_t pl_rnd16(void)
{
    pl_rnd ^= pl_rnd << 13;
    pl_rnd ^= pl_rnd >> 17;
    pl_rnd ^= pl_rnd << 5;
    return (int32_t)(pl_rnd >> 16);
}
static int32_t pl_cos16(uint32_t ph) { return dx7_sin(((ph + (1u << 30)) >> 8) & 0xFFFFFFu) >> 8; }   /* Q16 */
static int32_t pl_rc16(int32_t x)       /* (1 - cos(pi x)) / 2, x 0-1 Q16 */
{
    x = x < 0 ? 0 : x > 65536 ? 65536 : x;
    return (65536 - pl_cos16((uint32_t)x << 15)) >> 1;
}
static int32_t pl_ease16(int32_t x)     /* TRIANGLE's way: parabolas into the straight middle */
{
    if (x < PL_TRI_E)
        return (int32_t)(((int64_t)x * x >> 16) * 65536 / PL_TRI_K2);
    if (x > 65536 - PL_TRI_E) {
        int64_t y = 65536 - x;
        return 65536 - (int32_t)((y * y >> 16) * 65536 / PL_TRI_K2);
    }
    return (int32_t)((int64_t)(x - PL_TRI_E / 2) * 65536 / (65536 - PL_TRI_E));
}
/* x (0-65535) x 65536 / d (1-65536): in 32 bits unsigned, exactly (a 64-bit division is a slow loop on the FM-1) */
static int32_t pl_frac16(int32_t x, int32_t d) { return (int32_t)(((uint32_t)x << 16) / (uint32_t)d); }
static int32_t pl_lfo_w(const pl_lfo_st_t *st, int32_t e)   /* where the shape has it, 0-1 Q16 (e: a hand's time) */
{
    int32_t f = (int32_t)(st->ph >> 16);
    e = e < 1 ? 1 : e;
    switch (st->shape) {
    case 0:                              /* SINE */
        return (65536 - pl_cos16(st->ph)) >> 1;
    case 1:                              /* SQUARE */
        return f < e ? pl_rc16(pl_frac16(f, e)) : f < 32768 ? 65536
             : f < 32768 + e ? 65536 - pl_rc16(pl_frac16(f - 32768, e)) : 0;
    case 2:                              /* TRIANGLE */
        return pl_ease16(f < 32768 ? 2 * f : 131072 - 2 * f);
    case 3:                              /* SAW UP */
        return f < 65536 - e ? pl_frac16(f, 65536 - e) : 65536 - pl_rc16(pl_frac16(f - 65536 + e, e));
    case 4:                              /* SAW DOWN */
        return f < e ? pl_rc16(pl_frac16(f, e)) : 65536 - pl_frac16(f - e, 65536 - e);
    default:                             /* RANDOM */
        return st->r0 + (int32_t)(((int64_t)(st->r1 - st->r0) * pl_rc16(f)) >> 16);
    }
}
/* a fresh one sets off from where the thing is (u: between from and to, Q16), heading for `to` */
static void pl_lfo_start(pl_lfo_st_t *st, int32_t u, int32_t e)
{
    uint32_t lo = 0, hi = 32768, i;
    st->r0 = u;
    st->r1 = pl_rnd16();
    st->cyc = 0;
    if (st->shape == 0 || st->shape == 2) {   /* (its rising half: where it is u) */
        for (i = 0; i < 16u; i++) {
            uint32_t mid = (lo + hi) / 2u;
            st->ph = mid << 16;
            if (pl_lfo_w(st, e) < u)
                lo = mid;
            else
                hi = mid;
        }
        st->ph = hi << 16;
    } else if (st->shape == 3) {
        st->ph = (uint32_t)(((int64_t)u * (65536 - e)) >> 16) << 16;
    } else if (st->shape == 5) {
        st->ph = 0;
    } else {
        st->ph = (uint32_t)e << 16;
    }
}
static int32_t pl_u16(int32_t here, int32_t from, int32_t to);
/* an LFO a block on: a (its settings, or off), from / to / here / home as its thing stands now (where here is
 * between from and to: pl_u16, only when it sets off); ok: it may set off now (the lead deck started a row, or
 * none plays), late blocks after that row (it sets off as far on as it would be had it set off then). Returns
 * what comes out, Q8 */
static int32_t pl_lfo_run(pl_lfo_st_t *st, const pl_lfo_t *a, int ok, uint32_t late, int32_t from, int32_t to,
                          int32_t here, uint32_t inc, int32_t home)
{
    int32_t want = home, e = (int32_t)(((uint64_t)inc * 4064256u) >> 32);   /* (a hand: 90 ms, a quarter cycle at most) */
    e = e > 16384 ? 16384 : e;
    if (a && a->on) {
        if (!st->live || st->gen != a->gen) {
            if (ok) {
                st->gen = a->gen;
                st->shape = a->shape;
                st->live = 1;
                pl_lfo_start(st, pl_u16(here, from, to), e);
                if (late) {
                    uint32_t ph = st->ph;
                    st->ph += inc * late;
                    if (st->ph < ph) {   /* (a cycle on: RANDOM's next place) */
                        st->cyc++;
                        st->r0 = st->r1;
                        st->r1 = pl_rnd16();
                    }
                }
            }
        }
        if (st->live && st->gen == a->gen) {
            st->shape = a->shape;
            st->from = from;
            st->to = to;
            st->inc = inc;
            st->g = 32768;
        }
    } else if (st->live && (st->g -= PL_LFO_FADE) <= 0) {
        st->live = 0;
    }
    if (st->live) {
        uint32_t ph = st->ph;
        int32_t w = pl_lfo_w(st, e);
        want = home + (int32_t)(((int64_t)(st->from + (int32_t)(((int64_t)(st->to - st->from) * w) >> 16) - home) * st->g) >> 15);
        st->ph += st->inc;
        if (st->ph < ph) {               /* (a cycle on: RANDOM's next place) */
            st->cyc++;
            st->r0 = st->r1;
            st->r1 = pl_rnd16();
        }
    }
    if (!st->has_v || (want - st->v < 3 && st->v - want < 3))
        st->v = want;
    else
        st->v += (int32_t)(((int64_t)(want - st->v) * PL_LFO_SLEW) >> 15);
    st->has_v = 1;
    return st->v;
}
static int32_t pl_u16(int32_t here, int32_t from, int32_t to)   /* where `here` is between from and to, Q16 */
{
    int64_t u;
    if (to == from)
        return 0;
    u = (int64_t)(here - from) * 65536 / (to - from);
    return (int32_t)(u < 0 ? 0 : u > 65536 ? 65536 : u);
}
static int32_t pl_glide(int32_t v, int32_t to)   /* the ~15 ms smoothing */
{
    return to - v < 3 && v - to < 3 ? to : v + (int32_t)(((int64_t)(to - v) * PL_LFO_SLEW) >> 15);
}

static const uint8_t PL_MIXK[3] = {0xA7, 0xA3, 0x9E};            /* REVERB, DELAY, CHORUS: their MIX */
/* the LFOs, the crossfader, the filters as heard: a block on, as step j of those worked out at once (ok: an LFO may
 * set off, late blocks after the row that lets it: pl_lfo_run); what each block takes: lfo_xf, lfo_cut, lfo_mix at j */
static void pl_dj_lfo_step(uint32_t j, int ok, uint32_t late)
{
    uint32_t k, i;
    int32_t xf = (int32_t)pl_djm.xf << 8, from, to, end;
    /* the crossfader: its place to an end, end to end, SWING around its place, MIRROR */
    {
        const pl_lfo_t *F = &pl_djm.lfo[PL_LFO_FADER];
        uint32_t rev = F->rev ^ pl_swapped;
        if (pl_swapped)                  /* (worked the way the decks stood when DJ went on, mirrored there and back:
                                          * its sums the same whichever way they stand now) */
            xf = (32 << 8) - xf;
        end = rev ? 32 << 8 : 0;
        if (F->range == 2) {
            int32_t a = xf < (32 << 8) - xf ? xf : (32 << 8) - xf;
            from = rev ? xf + a : xf - a;
            to = rev ? xf - a : xf + a;
        } else if (F->range == 3) {
            from = xf;
            to = (32 << 8) - xf;
        } else if (F->range == 1) {
            from = (32 << 8) - end;
            to = end;
        } else {
            from = xf;
            to = end;
        }
        xf = pl_lfo_run(&pl_dj.lfo[PL_LFO_FADER], F, ok, late, from, to, xf, pl_dj.lfo[PL_LFO_FADER].inc, xf);
        pl_dj.lfo_xf[j] = pl_swapped ? (32 << 8) - xf : xf;
    }
    /* each DJ FILTER: as its knob and key have it (a slide in it), and its LFO, heard while its key has it on */
    for (k = 0; k < 2u; k++) {
        const pl_lfo_t *a = &pl_djm.lfo[PL_LFO_FILT_L + k];
        int32_t set = (int32_t)pl_djm.filt[k] * 256, target = pl_djm.filt_on[k] ? set : 0, h, v, p;
        int heard = pl_djm.filt_on[k] || pl_djm.filt_slide[k];
        if (pl_djm.filt_slide[k]) {      /* (the key held: from where it was, over 0.5 s at most) */
            if (!pl_dj.sliding[k]) {
                pl_dj.sliding[k] = 1;
                pl_dj.sl_from[k] = pl_dj.plain8[k];
                pl_dj.sl_n[k] = 0;
            }
            pl_dj.sl_n[k]++;
            i = pl_dj.sl_n[k] * PL_BLOCK >= 22050u ? 65536u : pl_dj.sl_n[k] * PL_BLOCK * 65536u / 22050u;
            pl_dj.plain8[k] = pl_dj.sl_from[k] + (int32_t)(((int64_t)(target - pl_dj.sl_from[k]) * (int32_t)i) >> 16);
        } else {
            pl_dj.sliding[k] = 0;
            pl_dj.plain8[k] = target;
        }
        h = heard ? pl_dj.plain8[k] : set;
        end = h > 0 ? 63 << 8 : -16384;
        if (a->range == 0) {
            from = h;
            to = 0;
        } else if (a->range == 2) {
            from = h;
            to = end;
        } else if (a->range == 3) {
            from = h;
            to = -h < -16384 ? -16384 : -h > (63 << 8) ? 63 << 8 : -h;
        } else if ((end - h < 0 ? h - end : end - h) >= (h < 0 ? -h : h)) {
            from = 0;
            to = end;
        } else {
            from = end;
            to = 0;
        }
        v = pl_lfo_run(&pl_dj.lfo[PL_LFO_FILT_L + k], a, ok, late, from, to, h, pl_dj.lfo[PL_LFO_FILT_L + k].inc,
                       a->on ? h : pl_dj.plain8[k]);
        pl_dj.prev8[k] = v;
        p = pl_dj.plain_v[k] = pl_glide(pl_dj.plain_v[k], pl_dj.plain8[k]);
        if (a->on) {
            int32_t on = heard ? 32768 : 0;
            pl_dj.heard[k] = on - pl_dj.heard[k] < 328 && pl_dj.heard[k] - on < 328 ? on
                           : pl_dj.heard[k] + (int32_t)(((int64_t)(on - pl_dj.heard[k]) * PL_LFO_SLEW) >> 15);
        }
        pl_dj.lfo_cut[k][j] = p + (int32_t)(((int64_t)(v - p) * pl_dj.heard[k]) >> 15);
    }
    /* the FX LFO: the MIX of the effect DJ's properties pick, only while it is on (off: it does nothing); a MIX to
     * give the effect waits for its block (pl_dj_lfo_block) */
    pl_dj.lfo_mix[j] = -1;
    {
        const pl_lfo_t *a = &pl_djm.lfo[PL_LFO_FX];
        uint32_t fx = pl_djm.lfo_fx > 2u ? 0u : pl_djm.lfo_fx, bit = fx == 0u ? FX_REVERB : fx == 1u ? FX_DELAY : FX_CHORUS;
        uint32_t on = pl_dj.setup ? ((uint32_t)(pl_dj.setup[7] | pl_dj.setup[8] << 8) >> bit & 1u) : 0u;
        int32_t set = (int32_t)pl_djm.mix_set[fx == 0u ? 2 : fx == 1u ? 1 : 0] << 8, m;
        if (pl_dj.mix_fx >= 0 && (uint32_t)pl_dj.mix_fx != fx) {   /* another effect: the one before back as set */
            uint32_t was = (uint32_t)pl_dj.mix_fx;      /* (at once: DJ's settings change only between halves, so
                                                         * this is the first step's, the first block's) */
            pl_fx_turn(PL_MIXK[was], pl_djm.mix_set[was == 0u ? 2 : was == 1u ? 1 : 0]);
            pl_dj.mix_fx = -1;
            memset(&pl_dj.lfo[PL_LFO_FX], 0, sizeof pl_dj.lfo[PL_LFO_FX]);
        }
        if (on && (a->on || pl_dj.lfo[PL_LFO_FX].live)) {
            from = a->range ? 0 : set;
            to = 100 << 8;
            m = pl_lfo_run(&pl_dj.lfo[PL_LFO_FX], a, ok, late, from, to, set,   /* (pl_u16: set x 65536 / (100 << 8) */
                           pl_dj.lfo[PL_LFO_FX].inc, set);                /* in range, 0 from set) */
            pl_dj.mix8 = pl_dj.lfo[PL_LFO_FX].live ? m : -1;
            pl_dj.mix_fx = (int8_t)fx;
            i = (uint32_t)((m + 128) >> 8);
            if (i != pl_dj.mix_sent || !pl_dj.lfo[PL_LFO_FX].live) {
                pl_dj.mix_sent = (uint8_t)i;
                pl_dj.lfo_mix[j] = (int16_t)(pl_dj.lfo[PL_LFO_FX].live ? i : (uint32_t)pl_djm.mix_set[fx == 0u ? 2 : fx == 1u ? 1 : 0]);
                pl_dj.lfo_mixk[j] = PL_MIXK[fx];
            }
            if (!pl_dj.lfo[PL_LFO_FX].live)
                pl_dj.mix_fx = -1;
        } else {
            pl_dj.mix8 = -1;
            pl_dj.lfo[PL_LFO_FX].live = 0;
        }
    }
}
/* the LFOs worked out for the next n blocks at once (n <= PL_LFO_STEPS): each block as it once was, a step each,
 * their code run in one go. Only two things differ from working each out in its own block: a fresh LFO sets off at
 * the first step, on the first row the lead deck started since the last time (in the blocks since, or this one), as
 * far on as it would be had it set off then (the blocks between give their thing as it was), not on a row started
 * in one of the n - 1 blocks to come (it sets off with the next ones then, as far on); and their speed is the lead
 * deck's tempo at the first block (a tempo command in the others reaches them at the next) */
static void pl_dj_lfos(uint32_t n)
{
    static const uint8_t HB[9] = {64, 32, 16, 8, 4, 2, 4, 2, 1};   /* each speed: bars (x beats x 2), else half beats */
    int lead = pl_deck_runs(0) ? 0 : pl_deck_runs(1) ? 1 : -1, seen = lead >= 0 && pl_dj.row_seen[lead];
    uint32_t bpm10 = 1200u, beats = 4u, i, j, late = seen ? pl_dj.row_ago[lead] : 0u;
    pl_dj.row_seen[0] = pl_dj.row_seen[1] = 0;
    if (lead >= 0) {
        pl_use((uint32_t)lead);
        bpm10 = pl_bpm10();
        beats = pl_bar_rows() / (pl_sd.rpb ? pl_sd.rpb : 4u);
    }
    for (i = 0; i < PL_NLFO; i++) {      /* (each one's speed: a note length of the lead deck's tempo) */
        const pl_lfo_t *a = &pl_djm.lfo[i];
        uint32_t len = a->len > 8u ? 6u : a->len, hb = len < 6u ? HB[len] * beats : HB[len], inc;
        inc = bpm10 * 20777u / (hb ? hb : 1u);
        pl_dj.lfo[i].inc = inc > 62331140u ? 62331140u : inc;   /* (10 Hz at most) */
    }
    for (j = 0; j < n; j++)
        pl_dj_lfo_step(j, lead < 0 || (!j && seen), j ? 0u : late);
}
static void pl_dj_lfo_block(uint32_t j)  /* a block takes step j's crossfader, filters and MIX */
{
    pl_dj.xf8 = pl_dj.lfo_xf[j];
    pl_dj.cut8[0] = pl_dj.lfo_cut[0][j];
    pl_dj.cut8[1] = pl_dj.lfo_cut[1][j];
    if (pl_dj.lfo_mix[j] >= 0)
        pl_fx_turn(pl_dj.lfo_mixk[j], (uint8_t)pl_dj.lfo_mix[j]);
}

/* the beat lock (SYNC): at the main deck's beat, the other's place against it; off by more than a block, its
 * clock nudged a little, by more than an eighth of a beat its rows moved (a note or two skipped or repeated) */
static void pl_dj_sync(void)
{
    struct ibxm_fm1_state s0, s1;
    uint32_t rpb0, rpb1, tf1, rf1, bf1, f0, f1, target;
    int32_t e;
    if (!pl_djm.sync || pl_ctxs[0].state != PS_PLAY || pl_ctxs[1].state != PS_PLAY || !pl_dj.row_now[0] ||
        pl_dj.stop[0].kind || pl_dj.stop[1].kind || pl_dj.loop[0].roll || pl_dj.loop[1].roll ||
        !pl_ctxs[0].rp || !pl_ctxs[1].rp)
        return;
    pl_use(0);
    replay_fm1_state(pl_rp, &s0);
    rpb0 = pl_sd.rpb ? pl_sd.rpb : 4u;
    if ((uint32_t)s0.row % rpb0 != 0u || (uint32_t)s0.tick + 1u < pl_speed)   /* (its beat's first tick) */
        return;
    f0 = pl_clock >> 16;
    pl_use(1);
    replay_fm1_state(pl_rp, &s1);
    rpb1 = pl_sd.rpb ? pl_sd.rpb : 4u;
    tf1 = pl_tick_q16 >> 16;
    rf1 = pl_row_frames();
    bf1 = rf1 * rpb1;
    if (!bf1)
        return;
    /* (its place in its beat: the rows, the row's ticks done (they count down: speed on its first, 1 on its last), the
     * tick's frames) */
    f1 = ((uint32_t)s1.row % rpb1) * rf1 + (pl_speed - (uint32_t)s1.tick < pl_speed ? (pl_speed - (uint32_t)s1.tick) * tf1 : 0u)
       + (pl_clock >> 16);
    target = pl_djm.sync_mult == 2u ? f0 * 2u : pl_djm.sync_mult == 1u ? ((pl_ctxs[0].rows_seen / rpb0) & 1u ? bf1 / 2u : 0u) + f0 / 2u : f0;
    e = (int32_t)(f1 % bf1) - (int32_t)(target % bf1);
    if (e > (int32_t)bf1 / 2)
        e -= (int32_t)bf1;
    else if (e < -(int32_t)bf1 / 2)
        e += (int32_t)bf1;
    if (e <= (int32_t)PL_BLOCK && e >= -(int32_t)PL_BLOCK)
        return;
    if (e < (int32_t)bf1 / 8 && e > -(int32_t)bf1 / 8) {   /* a nudge: within its tick, an eighth of it at most */
        int32_t n = e > (int32_t)tf1 / 8 ? (int32_t)tf1 / 8 : e < -(int32_t)tf1 / 8 ? -(int32_t)tf1 / 8 : e;
        int64_t c = (int64_t)pl_clock - ((int64_t)n << 16);
        pl_clock = c < 0 ? 0u : c >= (int64_t)pl_tick_q16 ? pl_tick_q16 - 1u : (uint32_t)c;
        return;
    }
    {                                    /* its rows moved onto the main's beat */
        int32_t rows = (e + (e > 0 ? (int32_t)rf1 / 2 : -(int32_t)rf1 / 2)) / (int32_t)(rf1 ? rf1 : 1u);
        int32_t row = s1.row - rows, rmax = (int32_t)pl_rows_of((uint32_t)s1.seq_pos) - 1;
        row = row < 0 ? 0 : row > rmax ? rmax : row;
        replay_jump_row(pl_rp, s1.seq_pos, row);
        pl_after_tick(1);
        pl_clock = (f0 << 16) < pl_tick_q16 ? f0 << 16 : 0u;
    }
}

/* armed decks: one waiting for the other's bar line starts on it, in phase */
static void pl_dj_starts(void)
{
    uint32_t d;
    for (d = 0; d < 2u; d++) {
        uint32_t o = 1u - d;
        if (!(pl_dj.arm_bar >> d & 1u) || pl_ctxs[d].state != PS_ARMED)
            continue;
        if (pl_deck_runs(o) && !pl_dj.bar_now[o])
            continue;                    /* (still waiting) */
        pl_dj.arm_bar &= (uint8_t)~(1u << d);
        pl_use(d);
        pl_go();
        if (pl_deck_runs(o))
            pl_clock = pl_ctxs[o].clock < pl_tick_q16 ? pl_ctxs[o].clock : 0u;   /* (as far into its row as the other) */
    }
}

/* a deck's sound and sends out at its gain (VOLUME x the crossfader), ramped over the block from g0 to g1 (Q12):
 * the first deck's as the mix and its sends (add 0), the second's added to them (add 1) */
static inline __attribute__((always_inline)) void pl_dj_out(const int32_t *l, const int32_t *r, int32_t *snd,
                                                            int32_t g0, int32_t g1, const int add)
{
    uint32_t i, s;
    if (g0 == g1 && g1 == 4096) {        /* (x x 4096 >> 12 is x: the sound as it is) */
        for (i = 0; i < PL_BLOCK; i++) {
            pl_mix[2u * i] = add ? pl_mix[2u * i] + l[i] : l[i];
            pl_mix[2u * i + 1u] = add ? pl_mix[2u * i + 1u] + r[i] : r[i];
        }
        if (add)
            for (i = 0; i < 3u * PL_BLOCK; i++)
                pl_send[i] += snd[i];
        return;
    }
#if PL_BLOCK != 64u
#error "pl_dj_out's ramp divides by 64 as shifts"
#endif
    for (i = 0; i < PL_BLOCK; i++) {     /* (/ 64 rounded toward 0 as shifts: the device's compiler divided, ~30
                                          * cycles a frame) */
        int32_t t = (g1 - g0) * (int32_t)(i + 1u), g = g0 + ((t + (int32_t)((uint32_t)(t >> 31) >> 26)) >> 6);
        int32_t a = (int32_t)(((int64_t)l[i] * g) >> 12), b = (int32_t)(((int64_t)r[i] * g) >> 12);
        pl_mix[2u * i] = add ? pl_mix[2u * i] + a : a;
        pl_mix[2u * i + 1u] = add ? pl_mix[2u * i + 1u] + b : b;
        for (s = 0; s < 3u; s++) {
            int32_t c = (int32_t)(((int64_t)snd[s * PL_BLOCK + i] * g) >> 12);
            pl_send[s * PL_BLOCK + i] = add ? pl_send[s * PL_BLOCK + i] + c : c;
        }
    }
}

/* DJ's mix, a block: each deck's own effects, its DJ FILTER (its sends too), ECHO / REVERB OUT fed, VOLUME x the
 * crossfader on its sound and sends, the decks summed; 1: the shared effects with DJ's setup are due on the mix and
 * sends (fx_clk the lead deck's), 0: CUT held, nothing more to do */
static int pl_dj_mix(void)
{
    int32_t l[PL_BLOCK], r[PL_BLOCK], g0, g1, x8;
    uint32_t k, m, i, s, lead = pl_deck_runs(0) ? 0u : pl_deck_runs(1) ? 1u : 0u, forced = 0, taken;
#ifdef PTFM_DEBUG
    uint32_t dm = plat_us(), dm_parts = dbg_half[DS_DJFILTERS] + dbg_half[DS_INSERTS];   /* (DJ MIX: this, less those) */
#endif
    if (PL_HUSHED) {                     /* (CUT held, faded out: the decks' clocks only, nothing worked on) */
        for (k = 0; k < (pl_d2 ? 2u : 1u); k++) {
            pl_use(k);
            pl_clk_pace();
        }
        pl_use(lead);
        fx_hold_block();
        memset(pl_mix, 0, PL_MIX_BYTES);
        return 0;
    }
    for (k = 0; k < (pl_d2 ? 2u : 1u); k++) {   /* (ECHO / REVERB OUT: the DELAY or REVERB made to take its send) */
        if (pl_dj.stop[k].kind == PL_STOP_ECHO || pl_dj.stop[k].kind == PL_STOP_REVERB)
            forced |= pl_dj.stop[k].kind == PL_STOP_ECHO ? 1u : 2u;
        if (pl_dj.ring[k])
            forced |= pl_dj.ring_fx[k];
    }
    taken = fx_sends_on((int)forced);    /* (a send whose effect is off: nobody hears it, not filtered) */
    for (m = 0; m < (pl_d2 ? 2u : 1u); m++) {   /* (no memory for the second deck: the main alone. In the memories'
                                          * order: memory 0's sound is in the mix, which the first one out writes) */
        int32_t *mix = m ? pl_mix1 : pl_mix, *snd = m ? pl_send1 : pl_send;
        int v;
        k = m ^ pl_swapped;              /* (its side: its own effects, filter, stop, VOLUME, the crossfader's end) */
        v = pl_djm.vol[k];
        pl_use(k);
        pl_clk_pace();
        for (i = 0; i < PL_BLOCK; i++) {
            l[i] = mix[2u * i];
            r[i] = mix[2u * i + 1u];
        }
        if (pl_ctxs[k].state == PS_BUILD ? pl_ctxs[k].build_rp : pl_ctxs[k].rp != 0) {   /* (its song's own effects:
                                          * their time counted here, apart from the mix's effects'; their code in
                                          * core 2's room, as the DJ FILTERs') */
            uint32_t us = PLAT_FAR(fx_strip_lr)(&pl_dj.strip[k], l, r, snd);
            DBG_ADD_US(DS_INSERTS, us);
            (void)us;
        }
        DBG_T(tf);
        PLAT_FAR(fx_djfilter)(&pl_dj.f_dry[k], l, r, pl_dj.cut8[k], pl_djm.reso);
        if (pl_djm.sends_filtered)
            for (s = 0; s < 3u; s++) {
                if (taken >> s & 1u)
                    PLAT_FAR(fx_djfilter)(&pl_dj.f_snd[k][s], snd + s * PL_BLOCK, 0, pl_dj.cut8[k], pl_djm.reso);
                else
                    PLAT_FAR(fx_djfilter_rest)(&pl_dj.f_snd[k][s], pl_dj.cut8[k]);
            }
        DBG_ADD(DS_DJFILTERS, tf);
        if (pl_dj.stop[k].kind == PL_STOP_ECHO || pl_dj.stop[k].kind == PL_STOP_REVERB) {
            int32_t *b = snd + (pl_dj.stop[k].kind == PL_STOP_ECHO ? 1u : 2u) * PL_BLOCK;
            if (!pl_dj.stop[k].stood)    /* (the deck's whole sound into it, till it stops) */
                for (i = 0; i < PL_BLOCK; i++)
                    b[i] += (l[i] + r[i]) >> 1;
        }
        /* VOLUME x the crossfader's law, ramped over the block */
        x8 = pl_dj.xf8 < 0 ? 0 : pl_dj.xf8 > (32 << 8) ? 32 << 8 : pl_dj.xf8;
        if (pl_djm.sharp) {
            g1 = k ? (x8 >= 2 << 8 ? 4096 : x8 * 8) : (x8 <= 30 << 8 ? 4096 : ((32 << 8) - x8) * 8);
        } else {
            int32_t x = k ? (32 << 8) - x8 : x8, i0 = x >> 8, f = x & 255;
            g1 = PL_COS_Q12[i0] + (i0 < 32 ? ((PL_COS_Q12[i0 + 1] - PL_COS_Q12[i0]) * f) >> 8 : 0);
        }
        g1 = v <= -25 ? 0 : (g1 * PL_VOL_Q12[(v < -24 ? -24 : v > 6 ? 6 : v) + 24]) >> 12;
        g0 = pl_dj.g_last[k];
        pl_dj.g_last[k] = g1;
        if (m)
            pl_dj_out(l, r, snd, g0, g1, 1);
        else
            pl_dj_out(l, r, snd, g0, g1, 0);
    }
#ifdef PTFM_DEBUG
    dbg_half[DS_DJMIX] += plat_us() - dm - (dbg_half[DS_DJFILTERS] + dbg_half[DS_INSERTS] - dm_parts);
#endif
    fx_force((int)(forced & 1u), (int)(forced & 2u));
    pl_use(lead);                        /* (the shared effects on the lead deck's clock) */
    return 1;
}

/* ---- requests ---- */
static PLAT_COLD void pl_post(uint8_t type, uint8_t a, uint8_t b, uint8_t c, uint8_t d)   /* (SIZE: one copy, called) */
{
    uint32_t w = pl_rq_w, used = w - pl_rq_r, i;
    int keep = type == RQ_KEY_OFF;       /* (what is never lost) */
    for (i = 0; i < sizeof PL_LATE; i++)
        keep |= type == PL_LATE[i];
    if (used >= PL_RQ || (!keep && used >= PL_RQ - PL_RQ_KEEP)) {
        if (type == RQ_KEY_OFF)          /* (full: kept aside, taken at the next half) */
            pl_koff_req[a >> 5 & 3u] ^= 1u << (a & 31u);
        for (i = 0; i < sizeof PL_LATE; i++)
            if (type == PL_LATE[i])
                pl_late_req[i]++;
        return;                          /* (another request is dropped) */
    }
    pl_rq[w % PL_RQ].type = type;
    pl_rq[w % PL_RQ].a = a;
    pl_rq[w % PL_RQ].b = b;
    pl_rq[w % PL_RQ].c = c;
    pl_rq[w % PL_RQ].d = d;
    PL_BARRIER();
    pl_rq_w = w + 1u;
}

void player_play_song(uint8_t song, uint8_t pos, uint8_t row) { pl_post(RQ_SONG, song, pos, row, 0); }
static void pl_post_p(uint8_t type, uint8_t a, uint8_t b, uint8_t c, uint8_t d, const void *p);
void player_play_pattern(uint8_t pat, uint8_t row) { pl_post_p(RQ_PATTERN, pat, row, 0, 0, 0); }
void player_play_pattern_at(uint8_t pat, uint8_t row, uint16_t tempo, uint8_t ticks, uint8_t rpb, uint8_t swing)
{
    pl_post_p(RQ_PATTERN, pat, row, ticks, rpb, (const void *)(uintptr_t)((uint32_t)tempo | (uint32_t)swing << 16));
}
void player_pause(void) { pl_post(RQ_PAUSE, 0, 0, 0, 0); }
void player_continue(void) { pl_post(RQ_CONTINUE, 0, 0, 0, 0); }
void player_to_start(void) { pl_post(RQ_TO_START, 0, 0, 0, 0); }
void player_stop(void) { pl_post(RQ_STOP, 0, 0, 0, 0); }
void player_skip(int positions) { pl_post(RQ_SKIP, (uint8_t)(int8_t)(positions < -128 ? -128 : positions > 127 ? 127 : positions), 0, 0, 0); }
void player_all_sound_off(void) { pl_post(RQ_CUT, 0, 0, 0, 0); }
void player_hush(int on) { pl_hush_want = (uint8_t)(on != 0); }
void player_mutes(uint32_t muted) { pl_post(RQ_MUTES, (uint8_t)muted, (uint8_t)(muted >> 8), 0, 0); }
void player_voice_count(int n) { pl_post(RQ_VOICES, (uint8_t)(n < 1 ? 1 : n > PL_VOICES_MOST ? PL_VOICES_MOST : n), 0, 0, 0); }   /* (applied at a half's start: pl_nv_half) */
void player_song_changed(uint8_t song) { pl_post(RQ_SONG_CHANGED, song, 0, 0, 0); }
void player_store_changed(void) { pl_post(RQ_STORE, 0, 0, 0, 0); }
void player_key_on(uint8_t note, pl_inst_t inst, uint8_t vel) { pl_post(RQ_KEY_ON, note, inst.cart, inst.slot, vel); }
void player_keys_sample(const uint8_t *slot)    /* (into the place not read, then turned to: a note-on reads it whole) */
{
    uint8_t *d = pl_ksamp_at == pl_ksamp2[0] ? pl_ksamp2[1] : pl_ksamp2[0];
    if (!slot) {
        pl_ksamp_at = 0;
        return;
    }
    memcpy(d, slot, PL_KEYS_SAMPLE_BYTES);
    PL_BARRIER();
    pl_ksamp_at = d;
}
void player_key_off(uint8_t note) { pl_post(RQ_KEY_OFF, note, 0, 0, 0); }
void player_key_press(uint8_t note, uint32_t g8) { pl_post(RQ_KEY_PRESS, note, (uint8_t)g8, (uint8_t)(g8 >> 8), 0); }
void player_keys_off(void) { pl_post(RQ_KEYS_OFF, 0, 0, 0, 0); }
void player_keys_bend(int16_t bend64) { pl_bend_req = bend64; PL_BARRIER(); pl_bend_seq++; }   /* (the latest wins) */
void (*volatile player_note_hook)(uint8_t track, uint8_t note, uint8_t vel);
void player_punch(int k, int down) { pl_post(RQ_PUNCH, (uint8_t)k, (uint8_t)(down != 0), 0, 0); }
void player_take_cell(int track, int row, uint32_t at, int off)
{
    if (track >= 0 && track < PL_TRACKS && row >= 0 && row < 256)
        pl_post_p(RQ_TAKE_CELL, (uint8_t)track, (uint8_t)row, (uint8_t)(off != 0), 0, (const void *)(uintptr_t)at);
}
void player_fx_cmd(uint8_t code, uint8_t value) { pl_post(RQ_FX_CMD, code, value, 0, 0); }
void player_source_changed(int rows_changed) { pl_post(RQ_SRC_CHANGED, (uint8_t)(rows_changed != 0), 0, 0, 0); }

static PLAT_COLD void pl_source_post(uint8_t what, const pl_source_t *src, uint8_t pos, uint8_t row, uint8_t silent)
{
    uint32_t w = pl_rq_w;
    if (w - pl_rq_r >= PL_RQ - PL_RQ_KEEP)
        return;
    pl_rq[w % PL_RQ].type = RQ_SOURCE;
    pl_rq[w % PL_RQ].a = what;
    pl_rq[w % PL_RQ].b = pos;
    pl_rq[w % PL_RQ].c = row;
    pl_rq[w % PL_RQ].d = silent;
    pl_rq[w % PL_RQ].ptr = src;
    PL_BARRIER();
    pl_rq_w = w + 1u;
}
void player_play_source(uint8_t what, const pl_source_t *src, uint8_t pos, uint8_t row) { pl_source_post(what, src, pos, row, 0); }
void player_play_source_silent(const pl_source_t *src, uint8_t place) { pl_source_post(PL_LOOPS, src, 0, 0, (uint8_t)(place + 1u)); }
PLAT_COLD void player_source_end(uint8_t what) { player_play_source(what, 0, 0, 0); }
/* LOOPS' lanes (player.h) */
void player_lp_mutes(uint32_t muted, uint32_t soloed)
{
    pl_post_p(RQ_LP_MUTES, (uint8_t)muted, (uint8_t)(muted >> 8), (uint8_t)soloed, (uint8_t)(soloed >> 8), 0);
}
void player_lp_mutes_at_bar(uint32_t muted, uint32_t soloed, int bar_rows)
{
    pl_post_p(RQ_LP_MUTES, (uint8_t)muted, (uint8_t)(muted >> 8), (uint8_t)soloed, (uint8_t)(soloed >> 8),
              (const void *)(uintptr_t)(uint32_t)(bar_rows < 1 ? 1 : bar_rows > 255 ? 255 : bar_rows));
}
void player_lp_note(int loop, int lane, uint8_t note, uint8_t vol, int row, int delay, unsigned glide)
{
    if (loop < 0 || (loop >= (int)PL_LPV && loop != PL_LP_STAGE_KEYS) || lane < 0 ||
        lane > (loop == PL_LP_STAGE_KEYS ? 3 + PL_LP_OFF_LANES : 3))   /* (the stage's keys: 4-19 the stage-off keys') */
        return;
    pl_post_p(RQ_LP_NOTE, (uint8_t)(4 * loop + lane), note, vol, (uint8_t)(row < 0 || row > 254 ? 0xFF : row),
              (const void *)(uintptr_t)((uint32_t)(delay < 0 ? 0 : delay > 15 ? 15 : delay) | (glide & 255u) << 8 |
                                        (glide & PL_LP_LEG ? 16u : 0u) | (glide & PL_LP_NOW ? 32u : 0u)));
}
PLAT_COLD void player_lp_off(int loop, int lane, int row) { player_lp_note(loop, lane, REC_NOTE_OFF, 0, row, 0, 0); }
void player_hear(uint8_t note, pl_inst_t inst, uint8_t vol, int track)
{
    pl_post_p(RQ_HEAR, note, inst.cart, inst.slot, vol, (const void *)(uintptr_t)(uint32_t)(track & 15));
}
void player_lp_stage(const pl_lp_stage_t *s)
{
    pl_post(RQ_LP_STAGE, s->inst.cart, s->inst.slot,
            (uint8_t)((s->track > 16u ? 16u : s->track) | (s->mono ? 32u : 0u) | (s->rest ? 64u : 0u)),
            (uint8_t)(s->silent < PL_LPV ? s->silent : 0xFFu));
}
void player_lp_hold(unsigned lanes, int pass, int row)
{
    pl_post_p(RQ_LP_HOLD, (uint8_t)(lanes & 15u), (uint8_t)(row < 0 || row > 254 ? 0xFF : row), 0, 0,
              (const void *)(uintptr_t)(uint16_t)pass);
}
void player_lp_jump(int rows) { pl_post_p(RQ_LP_JUMP, 0, 0, 0, 0, (const void *)(intptr_t)rows); }
void player_lp_stage_end(int loop)
{
    if (loop >= 0 && loop < (int)PL_LPV)
        pl_lps_keep = 1;                 /* (a drop of the stage before this is taken keeps its lanes for it) */
    pl_post(RQ_LP_SEND, (uint8_t)(loop >= 0 && loop < (int)PL_LPV ? loop : 0xFF), 0, 0, 0);
}
void player_lp_preview(const pl_lp_grid_t *g)
{
    if (g) {                             /* (the grid copied: taken whole at the next half) */
        pl_lpv_seq++;
        PL_BARRIER();
        pl_lpv_in = *g;
        PL_BARRIER();
        pl_lpv_seq++;
    }
    pl_post(RQ_LP_PREVIEW, (uint8_t)(g != 0), 0, 0, 0);
}
void player_lp_preview_alone(int on) { pl_post(RQ_LP_ALONE, (uint8_t)(on != 0), 0, 0, 0); }
void player_lp_rest(int how) { pl_post(RQ_LP_REST, (uint8_t)(how < 0 ? 0 : how > 2 ? 2 : how), 0, 0, 0); }
void player_lp_preview_keep(void) { pl_post(RQ_LP_KEEP, 0, 0, 0, 0); }
void player_fx_reload(void) { pl_post(RQ_FX_RELOAD, 0, 0, 0, 0); }
void player_fx_bypass(int on) { pl_post(RQ_BYPASS, (uint8_t)(on != 0), 0, 0, 0); }
void player_click(int accent) { pl_post(RQ_CLICK, (uint8_t)(accent != 0), 0, 0, 0); }
void player_count_in(int bars, int bpm10)
{
    pl_post(RQ_COUNT, (uint8_t)(bars < 1 ? 1 : bars > 2 ? 2 : bars), (uint8_t)bpm10, (uint8_t)(bpm10 >> 8), 0);
}
void player_count_stop(void) { pl_post(RQ_COUNT, 0, 0, 0, 0); }
void player_step(int rows) { pl_post(RQ_STEP, (uint8_t)(int8_t)(rows < 0 ? -1 : rows > 0 ? 1 : 0), 0, 0, 0); }
void player_arp(int on, uint8_t rhythm, uint8_t pattern, uint8_t latch) { pl_post(RQ_ARP, (uint8_t)(on != 0), rhythm, pattern, latch); }
void player_arp_clear(void) { pl_post(RQ_ARP_CLEAR, 0, 0, 0, 0); }
void player_arp_start(uint8_t note, pl_inst_t inst, uint8_t vel) { pl_post(RQ_ARP_START, note, inst.cart, inst.slot, vel); }
void player_arp_inst(pl_inst_t inst) { pl_post(RQ_ARP_INST, inst.cart, inst.slot, 0, 0); }

/* DJ's decks (player.h) */
static PLAT_COLD void pl_post_p(uint8_t type, uint8_t a, uint8_t b, uint8_t c, uint8_t d, const void *p)
{
    uint32_t w = pl_rq_w;
    if (w - pl_rq_r >= PL_RQ - PL_RQ_KEEP)
        return;
    pl_rq[w % PL_RQ].type = type;
    pl_rq[w % PL_RQ].a = a;
    pl_rq[w % PL_RQ].b = b;
    pl_rq[w % PL_RQ].c = c;
    pl_rq[w % PL_RQ].d = d;
    pl_rq[w % PL_RQ].ptr = p;
    PL_BARRIER();
    pl_rq_w = w + 1u;
}
void player_dj(int on, const uint8_t *fx_setup) { pl_post_p(RQ_DJ, (uint8_t)(on != 0), 0, 0, 0, fx_setup); }
uint32_t player_dj_mem_size(void) { return (uint32_t)sizeof(pl_d2_t) + ibxm_arena_size() + 8u; }
void player_dj_mem(void *mem) { pl_post_p(RQ_DJ_MEM, 0, 0, 0, 0, mem); }
static PLAT_COLD void pl_d2_set(void *mem)   /* the second deck's memory, or none (the deck on it pauses, empty) */
{
    pl_ctx_t *c = &pl_ctxs[1];
    uint32_t i;
    if (mem)                             /* (8-byte aligned: the arena's tables hold pointers) */
        mem = (void *)(((uintptr_t)mem + 7u) & ~(uintptr_t)7u);
    if (pl_d2 == mem)
        return;
    if (PL_RARE(pl_swapped))             /* (DJ's SWAP undone first: the second replay is memory 1's) */
        pl_dj_swap();
    pl_use(1);                           /* (the second replay pauses: its tracks and pattern change place) */
    pl_pause();
    pl_rp = 0;
    pl_gp_num = -1;
    if (pl_d2 && !mem)
        pl_song = 0xFF;
    for (i = 0; i < PL_NV; i++)          /* (its voices go: they belong to the tracks that move) */
        if (pl_v[i].use == PV_SONG && (pl_v[i].who >> 4 & 1u))
            pl_v_cut_soon(&pl_v[i]);
    pl_chorus_tail[1][0] = pl_chorus_tail[1][1] = 0;
    pl_d2 = (pl_d2_t *)mem;
    if (pl_d2) {
        memset(pl_d2, 0, sizeof *pl_d2);
        for (i = 0; i < PL_NCH; i++)
            pl_d2->ch[i].voice = -1;
        pl_dj.sgain[0] = pl_dj.sgain[1] = 4096;
        pl_dj.mix8 = -1;
        pl_dj.mix_fx = -1;
        c->ch = pl_d2->ch;
        c->gp = &pl_d2->gp;
        c->gp_cur = pl_d2->gp_cur;
        c->cells = pl_d2->cells;
    } else {                             /* (the second replay shares the first's again) */
        c->ch = pl_chs;
        c->gp = &pl_gp0;
        c->gp_cur = pl_gp_cur0;
        c->cells = pl_cells0;
        pl_ctxs[0].gp_num = -1;
    }
    ibxm_arena_mem1(pl_d2 ? (uint8_t *)pl_d2 + sizeof *pl_d2 : 0);
    pl_use(0);
}
void player_dj_set(const player_dj_t *m)
{
    pl_djm_seq++;                        /* (odd: being written) */
    PL_BARRIER();
    pl_djm_in = *m;
    PL_BARRIER();
    pl_djm_seq++;
}
void player_deck_load(int d, uint8_t song) { pl_post_p(RQ_DECK_LOAD, (uint8_t)(d & 1), song, 0, 0, 0); }
void player_deck_play(int d, int on, uint8_t pos, uint8_t row) { pl_post_p(RQ_DECK_PLAY, (uint8_t)(d & 1), (uint8_t)(on != 0), pos, row, 0); }
void player_deck_arm(int d, uint8_t pos, uint8_t row) { pl_post_p(RQ_DECK_ARM, (uint8_t)(d & 1), pos, row, 1, 0); }
void player_deck_place(int d, uint8_t pos, uint8_t row) { pl_post_p(RQ_DECK_PLACE, (uint8_t)(d & 1), pos, row, 0, 0); }
void player_tempo_share(uint32_t q16)
{
    uint32_t s = q16 < PL_SHARE_MIN ? PL_SHARE_MIN : q16 > PL_SHARE_MAX ? PL_SHARE_MAX : q16;
    pl_post_p(RQ_TEMPO_SHARE, 0, 0, 0, 0, (const void *)(uintptr_t)s);
}
void player_song_volume(int db) { pl_post(RQ_SONG_VOLUME, (uint8_t)(int8_t)(db < -25 ? -25 : db > 6 ? 6 : db), 0, 0, 0); }
void player_end_mode(uint8_t mode, uint8_t next) { pl_post(RQ_END_MODE, mode, next, 0, 0); }
void player_cue(uint8_t song) { pl_post(RQ_CUE, song, 0, 0, 0); }
void player_unload(void) { pl_post(RQ_UNLOAD, 0, 0, 0, 0); }
void player_cue_loops(const pl_source_t *src) { pl_post_p(RQ_CUE_LOOPS, 0, 0, 0, 0, src); }
void player_editing(uint8_t what, uint32_t key) { pl_post_p(RQ_EDITING, what, 0, 0, 0, (const void *)(uintptr_t)key); }
void player_fx_mine(uint8_t e, uint64_t codes)
{
    pl_post_p(RQ_FX_MINE, e, (uint8_t)(codes >> 32), (uint8_t)(codes >> 40), 0, (const void *)(uintptr_t)(uint32_t)codes);
}
void player_deck_tempo(int d, uint32_t share_q16, uint16_t fixed_bpm10)
{
    uint32_t s = share_q16 < PL_SHARE_MIN ? PL_SHARE_MIN : share_q16 > PL_SHARE_MAX ? PL_SHARE_MAX : share_q16;
    pl_post_p(RQ_DECK_TEMPO, (uint8_t)(d & 1), (uint8_t)fixed_bpm10, (uint8_t)(fixed_bpm10 >> 8), 0, (const void *)(uintptr_t)s);
}
void player_deck_mutes(int d, uint32_t muted) { pl_post_p(RQ_DECK_MUTES, (uint8_t)(d & 1), (uint8_t)muted, (uint8_t)(muted >> 8), 0, 0); }
void player_deck_stop(int d, int kind, int down, int stay)
{
    pl_post_p(RQ_DECK_STOP, (uint8_t)(d & 1), (uint8_t)kind, (uint8_t)(down != 0), (uint8_t)(stay != 0), 0);
}
void player_deck_loop(int d, int kind, uint8_t pos, uint8_t row, uint16_t rows, int roll)
{
    pl_post_p(RQ_DECK_LOOP, (uint8_t)((d & 1) | (kind & 3) << 1 | (roll ? 8 : 0)), pos, row, 0, (const void *)(uintptr_t)rows);
}
void player_deck_roll_end(int d) { pl_post_p(RQ_DECK_LOOP, (uint8_t)((d & 1) | 16), 0, 0, 0, 0); }
void player_dj_swap(uint8_t swaps) { pl_post_p(RQ_DJ_SWAP, 0, swaps, 0, 0, 0); }
void player_deck_hand(int d, uint8_t pos, uint8_t row, uint32_t ms)
{
    pl_post_p(RQ_DECK_HAND, (uint8_t)(d & 1), pos, row, 0, (const void *)(uintptr_t)(ms < 20u ? 20u : ms > 400u ? 400u : ms));
}
/* (RQ_DECK_LAND: a the deck | what << 1, 0 a LOAD, 1 a LOAD cancelled, 2 a jump; b its song or place's position; c, d
 * the LOAD's fixed BPM x 10, or the jump's row and its flags (1 MOVE, 2 REPEAT bars); ptr the LOAD's share) */
void player_deck_load_at(int d, uint8_t song, uint32_t share_q16, uint16_t fixed_bpm10)
{
    uint32_t s = share_q16 < PL_SHARE_MIN ? PL_SHARE_MIN : share_q16 > PL_SHARE_MAX ? PL_SHARE_MAX : share_q16;
    pl_post_p(RQ_DECK_LAND, (uint8_t)((d & 1) | (song == 0xFFu ? 2 : 0)), song, (uint8_t)fixed_bpm10,
              (uint8_t)(fixed_bpm10 >> 8), (const void *)(uintptr_t)s);
}
void player_deck_jump_at(int d, uint8_t pos, uint8_t row, int move, int bars)
{
    pl_post_p(RQ_DECK_LAND, (uint8_t)((d & 1) | 4), pos, row, (uint8_t)((move ? 1 : 0) | (bars ? 2 : 0)), 0);
}

/* SWAP (specs/ui/screens/dj.md#the-main-and-swap): the decks exchange sides as they play. The two replays, each with
 * its memory (k: its tracks, its IBXM arena, its mix), change places in pl_ctxs, the decks' own state in pl_dj with
 * them, the crossfader and its LFO's swing mirrored: nothing heard changes. The mix's settings mirrored to match (the
 * main loop's next ones are for the new sides) */
static PLAT_COLD void pl_dj_swap(void)
{
    uint32_t a = pl_dj.arm_bar, j;
    pl_use(0);
    pl_cur->clk = fx_clk;                /* (the current replay's clock is fx_clk) */
    pl_swap_bytes(&pl_ctxs[0], &pl_ctxs[1], sizeof pl_ctxs[0]);
    fx_clk = pl_cur->clk;                /* (the new main's) */
    pl_swapped ^= 1u;
    PL_SWAP2(pl_dj.strip);
    PL_SWAP2(pl_dj.f_dry);
    PL_SWAP2(pl_dj.f_snd);
    PL_SWAP2(pl_dj.g_last);
    PL_SWAP2(pl_dj.sgain);
    PL_SWAP2(pl_dj.sbend);
    PL_SWAP2(pl_dj.pbend);
    PL_SWAP2(pl_dj.plain8);
    PL_SWAP2(pl_dj.plain_v);
    PL_SWAP2(pl_dj.heard);
    PL_SWAP2(pl_dj.cut8);
    PL_SWAP2(pl_dj.prev8);
    PL_SWAP2(pl_dj.sliding);
    PL_SWAP2(pl_dj.sl_from);
    PL_SWAP2(pl_dj.sl_n);
    PL_SWAP2(pl_dj.stop);
    PL_SWAP2(pl_dj.loop);
    PL_SWAP2(pl_dj.hand_q16);
    PL_SWAP2(pl_dj.hand_n);
    PL_SWAP2(pl_dj.ring);
    PL_SWAP2(pl_dj.ring_fx);
    PL_SWAP2(pl_dj.row_now);
    PL_SWAP2(pl_dj.bar_now);
    PL_SWAP2(pl_dj.row_seen);
    PL_SWAP2(pl_dj.row_ago);
    PL_SWAP2(pl_dj.lfo_cut);
    PL_SWAP2(pl_dj.ld_on);               /* (what waits goes with its deck) */
    PL_SWAP2(pl_dj.ld_song);
    PL_SWAP2(pl_dj.ld_fix);
    PL_SWAP2(pl_dj.ld_share);
    PL_SWAP2(pl_dj.jp_kind);
    PL_SWAP2(pl_dj.jp_pos);
    PL_SWAP2(pl_dj.jp_row);
    PL_SWAP2(pl_dj.loads);
    PL_SWAP2(pl_dj.jumps);
    PL_SWAP2(pl_dj.key0);
    pl_swap_bytes(&pl_dj.lfo[PL_LFO_FILT_L], &pl_dj.lfo[PL_LFO_FILT_R], sizeof pl_dj.lfo[0]);
    pl_dj.arm_bar = (uint8_t)((a & ~3u) | (a & 1u) << 1 | (a >> 1 & 1u));
    pl_dj.xf8 = (32 << 8) - pl_dj.xf8;   /* (its LFO's state stays: pl_dj_lfo_step works it by pl_swapped) */
    for (j = 0; j < PL_LFO_STEPS; j++)
        pl_dj.lfo_xf[j] = (32 << 8) - pl_dj.lfo_xf[j];
    pl_djm_mirror(&pl_djm);
}

static PLAT_COLD void pl_dj_off(void)    /* the decks are no longer what plays: as a song's replays again */
{
    uint32_t k;
    if (!PL_DJ_ON)
        return;
    if (pl_swapped) {                    /* (each replay back on its memory's side, as the second deck's memory goes:
                                          * both paused, the main's song stays the one held, at its place, its module
                                          * built again when it plays) */
        pl_ctx_t *c = &pl_ctxs[0], *mn = &pl_ctxs[1];
        pl_dj_swap();
        pl_use(1);
        pl_pause();
        pl_use(0);
        pl_pause();
        c->state = mn->state == PS_END ? PS_END : PS_IDLE;
        c->song = mn->song;
        c->sd = mn->sd;
        c->sd_ok = mn->sd_ok;
        c->kept_pos = mn->kept_pos;
        c->kept_row = mn->kept_row;
        c->ended = mn->ended;
        c->order = mn->order;
        c->len = mn->len;
        c->rp = 0;
        c->gp_num = -1;
    }
    pl_dj_gen = 0;
    pl_dj.on = 0;
    fx_strip_noise(0);                   /* (the mix's noise from where the decks' DUST got to) */
    if (pl_dj.mix_fx >= 0) {             /* (the FX LFO's effect back to its MIX as set) */
        uint32_t was = (uint32_t)pl_dj.mix_fx;
        pl_fx_turn(PL_MIXK[was], pl_djm.mix_set[was == 0u ? 2 : was == 1u ? 1 : 0]);
        pl_dj.mix_fx = -1;
    }
    fx_force(0, 0);
    for (k = 0; k < 2u; k++) {
        pl_ctx_t *c = &pl_ctxs[k];
        c->dj = 0;
        c->arm = 0;
        c->bpm_fix = 0;
        c->tscale = 65536u;
        c->key64 = 0;
        memset(&pl_dj.stop[k], 0, sizeof pl_dj.stop[k]);
        memset(&pl_dj.loop[k], 0, sizeof pl_dj.loop[k]);
        pl_dj.sgain[k] = 4096;
        pl_dj.sbend[k] = pl_dj.pbend[k] = 0;
        pl_dj.ring[k] = 0;
        pl_dj.ld_on[k] = pl_dj.jp_kind[k] = pl_dj.key0[k] = 0;
    }
    pl_dj.arm_bar = 0;
    pl_d2_set(0);                        /* (the second deck's memory given up: the main loop returns it) */
}

static void pl_dj_on(const uint8_t *setup)   /* the decks are what plays, with DJ's FX setup on the shared effects */
{
    uint32_t k;
    if (!pl_d2)                          /* (no memory lent for DJ: no DJ) */
        return;
    pl_dj.setup = setup;
    if (!pl_dj.on) {
        pl_dj.on = 1;
        fx_strip_noise(1);               /* (the decks' DUST from where the mix's noise is) */
        memset(pl_dj.lfo, 0, sizeof pl_dj.lfo);
        memset(pl_dj.f_dry, 0, sizeof pl_dj.f_dry);
        memset(pl_dj.f_snd, 0, sizeof pl_dj.f_snd);
        pl_dj.mix8 = -1;
        pl_dj.mix_fx = -1;
        pl_dj.lfo_at = pl_halves - 1u;   /* (the LFOs worked out afresh in the first block) */
        pl_dj.row_seen[0] = pl_dj.row_seen[1] = 0;
        pl_dj.arm_bar = 0;
        pl_dj_gen = 0;                   /* (the stand's count starts again as the decks go live: dj.c) */
        for (k = 0; k < 2u; k++) {
            pl_dj.g_last[k] = 0;
            pl_dj.sgain[k] = 4096;
            pl_dj.sbend[k] = pl_dj.pbend[k] = 0;
            pl_dj.plain8[k] = pl_dj.plain_v[k] = 0;
            pl_dj.heard[k] = 0;
        }
        pl_use(1);                       /* (what plays stops: the loops, whose tracks the other deck plays on) */
        pl_lpv.on = pl_lpv.alone = 0;
        if (pl_src || pl_what == PL_LOOPS)
            pl_pause();
        pl_src = 0;
        pl_use(0);                       /* (a song or the pattern loop) */
        pl_pause();
        if (pl_what != PL_DJ)
            pl_song = 0xFF;
        pl_cut_all();                    /* (and its sound cut: every voice out, the effects' tails emptied: DJ
                                          * starts dry) */
        for (k = 0; k < 2u; k++) {
            pl_ctxs[k].dj = 1;
            fx_strip_setup(&pl_dj.strip[k], pl_ctxs[k].sd_ok ? pl_ctxs[k].sd.fx : 0);
        }
        if (pl_ctxs[1].state == PS_IDLE)
            pl_ctxs[1].song = 0xFF;
        pl_what = PL_DJ;
        pl_lcue = 0;
    }
    fx_setup(setup);
}

static void pl_deck_rq(const pl_rq_t *q)  /* a DJ deck's request */
{
    uint32_t d = q->a & 1u;
    pl_stop_t *s = &pl_dj.stop[d];
    pl_dloop_t *lp = &pl_dj.loop[d];
    struct ibxm_fm1_state st;
    pl_use(d);
    switch (q->type) {
    case RQ_DECK_LOAD:
        if (d && !pl_d2) {               /* (no memory for the second deck: it stays empty) */
            pl_song = 0xFF;
            break;
        }
        pl_pause();
        pl_cur->arm = 0;
        pl_dj.arm_bar &= (uint8_t)~(1u << d);
        memset(s, 0, sizeof *s);
        memset(lp, 0, sizeof *lp);
        pl_src = 0;
        pl_song = q->b;
        pl_kept_pos = pl_kept_row = 0;
        pl_ended = 0;
        pl_rp = 0;
        pl_sd_ok = q->b != 0xFFu && !rec_song(q->b, &pl_sd);
        if (!pl_sd_ok)
            pl_song = 0xFF;
        fx_strip_setup(&pl_dj.strip[d], pl_sd_ok ? pl_sd.fx : 0);
        break;
    case RQ_DECK_PLAY:
        if (q->b && pl_song != 0xFFu && pl_state == PS_STEP && pl_rp) {   /* (HOLD's hand let go: on from where it
                                                                          * left the deck, at once, a loop counted
                                                                          * from there) */
            pl_cur->arm = 0;
            pl_dj.arm_bar &= (uint8_t)~(1u << d);
            pl_dj.hand_n[d] = 0;
            pl_song_release();
            replay_jump_row(pl_rp, q->c, q->d);
            pl_state = PS_PLAY;
            pl_after_tick(1);
            pl_clock = 0;
            pl_ended = 0;
            if (lp->kind == PL_DLOOP_ROWS)
                lp->n = (uint16_t)(q->c == lp->pos && q->d >= lp->row ? q->d - lp->row : 0);
        } else if (q->b && pl_song != 0xFFu) {
            pl_cur->arm = 0;
            pl_dj.arm_bar &= (uint8_t)~(1u << d);
            pl_start(PL_DJ, pl_song, q->c, q->d);
        } else if (!q->b) {
            memset(s, 0, sizeof *s);
            pl_dj.arm_bar &= (uint8_t)~(1u << d);
            pl_pause();
        }
        break;
    case RQ_DECK_ARM:
        if (pl_song == 0xFFu)
            break;
        pl_cur->arm = 1;
        pl_start(PL_DJ, pl_song, q->b, q->c);
        if (q->d)
            pl_dj.arm_bar |= (uint8_t)(1u << d);
        break;
    case RQ_DECK_PLACE:
        pl_dj.jp_kind[d] = 0;            /* (a JUMP or MOVE waiting for the beat: this one instead; a LOAD waits on) */
        if ((pl_state == PS_PLAY || pl_state == PS_STEP) && pl_rp) {   /* (on from there at once: its notes) */
            pl_song_release();
            replay_jump_row(pl_rp, q->b, q->c);
            pl_after_tick(1);
            pl_clock = 0;
            pl_ended = 0;
            if (lp->kind == PL_DLOOP_ROWS)
                lp->n = (uint16_t)(q->b == lp->pos && q->c >= lp->row ? q->c - lp->row : 0);
        } else if (pl_state == PS_ARMED || ((pl_state == PS_CHASE || pl_state == PS_BUILD) && pl_cur->arm)) {
            pl_start(PL_DJ, pl_song, q->b, q->c);
        } else if (pl_state != PS_HELD) {
            pl_kept_pos = q->b;
            pl_kept_row = q->c;
            pl_ended = 0;
            if (pl_state == PS_END)
                pl_state = PS_IDLE;
        }
        break;
    case RQ_DECK_TEMPO:
        pl_tscale = (uint32_t)(uintptr_t)q->ptr;
        pl_cur->bpm_fix = (uint16_t)(q->b | q->c << 8);
        break;
    case RQ_DECK_MUTES:
        pl_mute = q->b | (uint32_t)q->c << 8;
        break;
    case RQ_DECK_STOP:
        if (q->c) {                      /* down: one stop at a time, on a deck playing */
            if (s->kind || (pl_state != PS_PLAY && pl_state != PS_STEP) || !pl_rp || q->b == PL_STOP_NONE)
                break;
            memset(s, 0, sizeof *s);
            replay_fm1_state(pl_rp, &st);
            s->kind = q->b;
            s->held = 1;
            s->pos = (uint8_t)st.seq_pos;
            s->row = (uint8_t)st.row;
            s->row_frames = pl_row_frames();
            s->last_row = (uint8_t)st.row;
            if (s->kind == PL_STOP_BRAKE || s->kind == PL_STOP_BACKSPIN)
                pl_state = PS_HELD;      /* (the record's hand: its rows stand, the stop moves them) */
            else
                s->beat_wait = 1;
        } else if (s->kind) {            /* up: on in time where it would have been, or stays stopped */
            uint8_t kind = s->kind;
            s->held = 0;
            s->stay = q->d;
            if (s->stay) {
                if (s->stood) {
                    s->kind = PL_STOP_NONE;
                    pl_pause();
                }
                break;                   /* (a stop still running: paused once it stands) */
            }
            s->kind = PL_STOP_NONE;
            s->stood = 0;
            if (pl_state == PS_HELD)
                pl_dj_land(s->pos, s->row, s->frames, s->row_frames);
            if (kind == PL_STOP_BRAKE || kind == PL_STOP_BACKSPIN)
                s->spin = PL_SPINUP_F;
        }
        break;
    case RQ_DECK_HAND: {                 /* HOLD's hand (dj.md#hold): the row at (b, c) heard as if it came next, its
                                          * ticks spread over the time since the hand's last click (ptr: ms), then held,
                                          * its notes ringing, as a step */
        uint32_t ms = (uint32_t)(uintptr_t)q->ptr, sp = pl_speed ? pl_speed : 6u;
        if (pl_song == 0xFFu)
            break;
        pl_cur->arm = 0;
        pl_dj.arm_bar &= (uint8_t)~(1u << d);
        if (pl_rp && (pl_state == PS_STEP || pl_state == PS_IDLE || pl_state == PS_END)) {
            pl_dj.hand_q16[d] = (ms * 441u / 10u / sp) << 16;
            pl_dj.hand_n[d] = (uint8_t)(sp - 1u);
            replay_jump_row(pl_rp, q->b, q->c);
            pl_state = PS_STEP;
            pl_ended = 0;
            pl_after_tick(1);
            pl_clock = 0;
        } else {                         /* (no replay to move yet, or a start under way: started there, stepped) */
            pl_dj.hand_n[d] = 0;
            pl_step_after = 1;
            pl_start(PL_DJ, pl_song, q->b, q->c);
            if (pl_state == PS_PLAY)
                pl_state = PS_STEP;
            if (pl_state != PS_CHASE && pl_state != PS_BUILD)
                pl_step_after = 0;
        }
        break;
    }
    case RQ_DECK_LAND:                   /* what waits for its next bar line or beat (pl_dj_row lands it): only a deck
                                          * that plays (or is being started) has it */
        if (q->a & 2u) {                 /* (a LOAD cancelled) */
            pl_dj.ld_on[d] = 0;
            break;
        }
        if (!pl_deck_runs(d) && !(pl_state == PS_BUILD && !pl_cur->arm && !pl_cur->step_after))
            break;
        if (!(q->a & 4u)) {
            pl_dj.ld_on[d] = 1;
            pl_dj.ld_song[d] = q->b;
            pl_dj.ld_fix[d] = (uint16_t)(q->c | q->d << 8);
            pl_dj.ld_share[d] = (uint32_t)(uintptr_t)q->ptr;
        } else {
            pl_dj.jp_kind[d] = (uint8_t)((q->d & 1u ? 2u : 1u) | (q->d & 2u ? 4u : 0u));
            pl_dj.jp_pos[d] = q->b;
            pl_dj.jp_row[d] = q->c;
        }
        break;
    case RQ_DJ_SWAP:                     /* (b: the stand's count of SWAPs; a lost one mended by the next) */
        if ((q->b ^ pl_dj_gen) & 1u)
            pl_dj_swap();
        pl_dj_gen = q->b;
        break;
    case RQ_DECK_LOOP:
        if (q->a & 16u) {                /* a ROLL let go: on from where the roll is, out through the loop's end */
            lp->kind = PL_DLOOP_NONE;
            lp->roll = 0;
            break;
        }
        lp->kind = (uint8_t)(q->a >> 1 & 3u);
        if (!lp->kind) {
            lp->roll = 0;
            break;
        }
        lp->pos = q->b;
        lp->row = q->c;
        lp->rows = (uint16_t)(uintptr_t)q->ptr;
        lp->rows = lp->rows ? lp->rows : 1u;
        lp->n = 0;
        if (pl_rp && (pl_state == PS_PLAY || pl_state == PS_STEP || pl_state == PS_HELD)) {
            replay_fm1_state(pl_rp, &st);
            if (lp->kind == PL_DLOOP_ROWS && st.seq_pos == lp->pos && st.row >= lp->row)
                lp->n = (uint16_t)(st.row - lp->row);
            if (q->a & 8u)               /* a ROLL: held */
                lp->roll = 1;
            if ((lp->kind == PL_DLOOP_ROWS && lp->n + 1u >= lp->rows) ||
                (lp->kind == PL_DLOOP_PATTERN && (uint32_t)st.row + 1u >= pl_rows_of((uint32_t)st.seq_pos)))
                replay_queue_row(pl_rp, lp->pos, lp->kind == PL_DLOOP_PATTERN ? 0 : lp->row);
        } else if (!(q->a & 8u)) {
            lp->roll = 0;
        }
        if (!(q->a & 8u))
            lp->roll = 0;
        break;
    default:
        break;
    }
}

void player_costs(player_costs_t *c, int reset)
{
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        c->eng_us[i] = pl_eng_us[i];
        c->eng_blocks[i] = pl_eng_blocks[i];
        if (reset)
            pl_eng_us[i] = pl_eng_blocks[i] = 0;   /* (a race with the audio context costs a block's figure) */
    }
    for (i = 0; i < 11u; i++) {
        c->fx_us[i] = fx_us[i] + (i < 4u ? fx_strip_us[i] : 0u);   /* (GATE .. LO-FI: the decks' own too) */
        if (reset)
            fx_us[i] = 0;
        if (reset && i < 4u)
            fx_strip_us[i] = 0;
    }
    c->blocks = pl_blocks;
    if (reset)
        pl_blocks = 0;
}

int player_master(int16_t *lr, int n)
{
    uint32_t w = pl_master_w, i;
    n = n < 0 ? 0 : n > (int)PL_MASTER ? (int)PL_MASTER : n;
    for (i = 0; i < (uint32_t)n; i++) {
        uint32_t j = (w + PL_MASTER - (uint32_t)n + i) % PL_MASTER;
        lr[2u * i] = pl_master[2u * j];
        lr[2u * i + 1u] = pl_master[2u * j + 1u];
    }
    return n;
}

PLAT_COLD void player_levels(uint16_t *lv)
{
    uint32_t t, b = pl_what == PL_LOOPS ? PL_TRACKS : PL_TRACKS * pl_ctxs[0].k;   /* (LOOPS: the loops', a loop a track: its
                                          * voices 16 + its number, the stage's and the preview's the loop they sound as;
                                          * else the main's tracks: DJ's SWAP moves it to the second memory's) */
    for (t = 0; t < PL_TRACKS; t++) {
        lv[t] = pl_tpeak[b + t];
        pl_tpeak[b + t] = 0;             /* (a race with the audio context costs one block's peak) */
    }
}

/* a source's length changed while it plays: its replay built again where it is (past its new end: LOOPS' row round the
 * new length, specs/ui/screens/loops.md#the-length, the next row a pass on; another source's at its start) */
static void pl_src_rebuild(void)
{
    struct ibxm_fm1_state st;
    struct ibxm_fm1_chan c;
    uint32_t t, pos, row;
    replay_fm1_state(pl_rp, &st);
    pl_order = pl_sd.order;
    pl_len = pl_sd_ok ? pl_sd.len : 0;
    if (!pl_len || !pl_ib_build()) {
        pl_state = PS_IDLE;
        return;
    }
    pos = st.seq_pos < (int)pl_len ? (uint32_t)st.seq_pos : 0u;
    row = (uint32_t)pl_mod->patterns[pl_order[pos]].num_rows;   /* (LOOPS: their place round the new length, the row
                                          * playing played on as that one: the next comes after it, a pass on) */
    row = st.row < (int)row ? (uint32_t)st.row : PL_LANES_SRC(pl_cur) ? (uint32_t)st.row % row : 0u;
    replay_set_position_row(pl_rp, (int)pos, (int)row);
    for (t = 0; t < (uint32_t)pl_mod->num_channels; t++)
        replay_fm1_chan(pl_rp, (int)t, &c);   /* (the row's notes are sounding already) */
}

/* ---- LOOPS' lanes: the main loop's requests (player.h), on the second replay (pl_cur) ---- */
/* a note (REC_NOTE_OFF: an off) for lane i: at row `row` of the loops (0xFF: at once), its delay counted from then
 * (delay's 16: a legato, LEG; 32: heard now all the same, the queue's entry standing in for its cell alone) */
static PLAT_COLD void pl_lp_rq_note(uint32_t i, uint32_t note, uint32_t vol, uint32_t row, uint32_t delay, uint32_t glide)
{
    if (!PL_LANES_SRC(pl_cur) || i >= PL_NLN || (i < 4u * PL_LPV && (i >> 2) >= pl_lpn))
        return;
    if (!note) {                         /* (a volume alone, now: a stage key's pressure) */
        pl_ln_vol(i, vol);
        return;
    }
    if (row != 0xFFu && pl_rp && pl_state == PS_PLAY && !pl_lpv.alone) {
        struct ibxm_fm1_state st;
        uint32_t len = (uint32_t)pl_mod->patterns[pl_order[0]].num_rows, d;
        replay_fm1_state(pl_rp, &st);
        d = (row + len - (uint32_t)st.row) % len;
        if (row < len && d && d <= len / 2u && pl_lpq_n < PL_LPQ) {   /* (a row ahead: then; else at once, as close to
                                                                       * its row as it can) */
            pl_lpq[pl_lpq_n].ln = (uint8_t)i;
            pl_lpq[pl_lpq_n].note = (uint8_t)note;
            pl_lpq[pl_lpq_n].vol = (uint8_t)vol;
            pl_lpq[pl_lpq_n].row = (uint8_t)row;
            pl_lpq[pl_lpq_n].delay = (uint8_t)delay;
            pl_lpq[pl_lpq_n++].glide = (uint8_t)glide;
            if (!(delay & 32u))
                return;
        }
    }
    pl_ln_event(i, note, vol, delay & 16u ? (uint32_t)LF_LEG : 0u, glide, delay & 15u);
}
/* lanes a0..a0 + 3's notes going on as lanes b0..b0 + 3's, without a break (b0's own let go first): their voices,
 * FUSION notes and TB-303 voice moved over (b0's track, a gen of b0's lanes, b0's mark), what they wait for with them */
static PLAT_COLD void pl_ln_move(uint32_t a0, uint32_t b0)
{
    uint32_t j, k, f;
    pl_lp_stop(b0 / 4u);
    for (j = 0; j < 4u; j++) {
        uint32_t a = a0 + j, b = b0 + j, wb = pl_ln_who(b), lb = pl_ln_lc(b);
        uint8_t gb = (uint8_t)(((pl_ln[b].gen + 8u) & ~7u) | (pl_ln[b].gen & 7u));
        if (PL_RARE(pl_tap_q != 0) && pl_ln[a].note)
            pl_tap_put(a, PT_MOVE, b, 0, 0, wb & 15u, 0);
        for (k = 0; k < PL_NV; k++)
            if (pl_ln_of(&pl_v[k], a, pl_ln[a].gen)) {
                pl_v[k].who = (uint8_t)wb;
                pl_v[k].gen = gb;
                pl_v_lc(&pl_v[k], lb);   /* (a loop's again: its mute heard from the next block) */
                pl_v[k].pan = (uint8_t)pl_ctxs[1].ch[wb & 15u].pan;
            }
        for (f = 0; f < PL_SF; f++)
            if (pl_sf[f].on && pl_sf[f].lane == a) {
                pl_sf[f].lane = (uint8_t)b;
                pl_sf[f].who = (uint8_t)wb;
                pl_sf[f].gen = gb;
            }
        pl_ln[b] = pl_ln[a];
        pl_ln[b].gen = gb;
        pl_lbit(pl_lpb, b, pl_lpb[a >> 5] >> (a & 31u) & 1u);
        pl_lbit(pl_lpg, b, pl_lpg[a >> 5] >> (a & 31u) & 1u);
        pl_ln[a].note = pl_ln[a].wait = pl_ln[a].koff = pl_ln[a].slide = pl_ln[a].glide = 0;
        pl_ln[a].voice = -1;
        pl_ln[a].gate = -1;
        pl_lbit(pl_lpb, a, 0);
        pl_lbit(pl_lpg, a, 0);
    }
}
/* player_lp_stage: the stage's sound, mode, track, the loop silent, its rest. A new track takes the stage's and its keys'
 * sounding notes there at once (the keys' while it is off too); a loop falling silent lets its notes go at once; the rest
 * begun, the stage's notes let go */
static PLAT_COLD void pl_lps_set(pl_inst_t in, uint32_t c, uint32_t silent)
{
    uint32_t track = c & 31u, mono = c >> 5 & 1u, rest = c >> 6 & 1u, k, f;
    uint32_t was = pl_lps.rest ? 0xFFu : pl_lps.silent, now = rest ? 0xFFu : silent;
    if (track != pl_lps.track) {
        uint32_t who = 16u + (track & 15u);
        for (k = 0; k < PL_NV; k++)
            if (pl_v[k].use == PV_SONG && (pl_v[k].lc == PL_LC_STAGE || pl_v[k].lc == PL_LC_SKEYS || pl_v[k].lc >= PL_LC_OKEYS)) {
                pl_v[k].who = (uint8_t)who;
                pl_v[k].pan = (uint8_t)pl_ctxs[1].ch[track & 15u].pan;
            }
        for (f = 0; f < PL_SF; f++)
            if (pl_sf[f].on && pl_sf[f].lane >= PL_LPS && pl_sf[f].lane < PL_NLN)
                pl_sf[f].who = (uint8_t)who;
    }
    pl_lps.in = in;
    pl_lps.track = (uint8_t)track;
    pl_lps.silent = (uint8_t)silent;
    if (mono != pl_lps.mono) {           /* (MONO: its lanes 1-3 at rest from the next row, pl_lps_row) */
        pl_lps.mono = (uint8_t)mono;
        pl_lps.at = 0xFF;
    }
    if (rest && !pl_lps.rest)
        pl_lp_stop(PL_LPS / 4u);
    pl_lps.rest = (uint8_t)rest;
    if (now != was && now < pl_lpn && PL_LANES_SRC(&pl_ctxs[1]))
        pl_lp_stop(now);
}
/* player_lp_hold: the stage's lanes held from (pass, row), at once when it has begun; row 0xFF: free */
static PLAT_COLD void pl_lph_set(uint32_t lanes, uint32_t pass, uint32_t row)
{
    struct ibxm_fm1_state st;
    uint32_t l, now = 0;
    if (row != 0xFFu && PL_LANES_SRC(pl_cur) && pl_rp && pl_state == PS_PLAY) {
        int16_t d = (int16_t)(pl_lp_pass - (uint16_t)pass);
        replay_fm1_state(pl_rp, &st);
        now = d > 0 || (d == 0 && (uint32_t)st.row >= row);
    }
    for (l = 0; l < 4u; l++) {
        if (!(lanes >> l & 1u))
            continue;
        pl_lph.pass[l] = (uint16_t)pass;
        pl_lph.row[l] = (uint8_t)row;
        if (now)
            pl_ln_end(PL_LPS + l);
    }
}
/* player_lp_jump: the replay's next row d rows on, round the length (from where a jump queued was going), landing as
 * the row ends; RECORD LIVE's rest keeping the loops silent: their place moved instead */
static PLAT_COLD void pl_lpj_req(int32_t d)
{
    struct ibxm_fm1_state st;
    int32_t len, from, to;
    if (!PL_LANES_SRC(pl_cur) || !pl_rp || pl_state != PS_PLAY || pl_lpv.alone || !d)
        return;
    len = pl_mod->patterns[pl_order[0]].num_rows;
    if (pl_lpr.on) {
        if (pl_lpr.on == 1u)
            pl_lpr.kr = (uint8_t)((((int32_t)pl_lpr.kr + d) % len + len) % len);
        return;
    }
    replay_fm1_state(pl_rp, &st);
    from = pl_lpj.on ? pl_lpj.to : (st.row + 1) % len;
    to = ((from + d) % len + len) % len;
    if (!pl_lpj.on)
        pl_lpj.from = (uint8_t)from;
    pl_lpj.to = (uint8_t)to;
    pl_lpj.back = d < 0;
    pl_lpj.on = 1;
    replay_queue_row(pl_rp, 0, to);
}
/* player_lp_stage_end: the stage's sounding notes going on as loop lo's (REC), or let go (lo 0xFF) */
static void pl_lps_end(uint32_t lo)
{
    if (PL_LANES_SRC(pl_cur) && lo < pl_lpn)
        pl_ln_move(PL_LPS, 4u * lo);
    else
        pl_lp_stop(PL_LPS / 4u);
    pl_lps_keep = 0;
}
/* the preview alone (player_lp_preview_alone): on, the loops pause where they are and the replay runs on (playing),
 * or runs from row 0 (not); off, the replay pauses, the loops' place as kept */
static PLAT_COLD void pl_lp_alone(int on)
{
    uint32_t i;
    if (!PL_LANES_SRC(pl_cur) || (on && !pl_lpv.on) || !on == !pl_lpv.alone)
        return;
    if (!on) {
        pl_lpv.alone = 0;
        pl_pause();
        pl_kept_pos = pl_lpv.kpos;
        pl_kept_row = pl_lpv.krow;
        return;
    }
    if (pl_rp && (pl_state == PS_PLAY || pl_state == PS_CHASE)) {
        struct ibxm_fm1_state st;
        replay_fm1_state(pl_rp, &st);
        pl_lpv.kpos = (uint8_t)(pl_state == PS_CHASE ? pl_go_pos : st.seq_pos);
        pl_lpv.krow = (uint8_t)(pl_state == PS_CHASE ? pl_go_row : st.row);
        for (i = 0; i < pl_lpn; i++)
            pl_lp_stop(i);
        pl_lp_stop(PL_LPS / 4u);         /* (the stage and its keys silent with them, the stage-off keys too) */
        for (i = PL_LPT / 4u; i < PL_NLN / 4u; i++)
            pl_lp_stop(i);
        pl_lpq_n = 0;
        if (pl_lpj.on) {                 /* (a jump queued: the loops' and gone with them, the preview on from the next
                                          * row) */
            replay_queue_row(pl_rp, 0, pl_lpj.from);
            pl_lpj.on = 0;
        }
        pl_lpv.alone = 1;
        return;
    }
    pl_lpv.kpos = pl_kept_pos;
    pl_lpv.krow = pl_kept_row;
    pl_lpv.alone = 1;
    pl_start(PL_LOOPS, 0, 0, 0);
}
/* player_lp_rest (RECORD LIVE): 1 the loops silent from the next row, their place kept (a replay just started: from
 * its first row); 0 on again from their place, on the next row; 2 to their start (playing: from the top on the next
 * row; silent or paused: waiting there). The jumps queued land as the row ends (replay_queue_row) */
static PLAT_COLD void pl_lpr_req(uint32_t how)
{
    struct ibxm_fm1_state st;
    uint32_t len;
    if (!PL_LANES_SRC(pl_cur) || pl_lpv.alone)
        return;
    pl_lpr.kr0 = 0xFF;
    if (pl_state != PS_PLAY && pl_state != PS_CHASE && pl_state != PS_BUILD && pl_state != PS_ARMED) {
        if (how == 2u)
            pl_kept_pos = pl_kept_row = 0;
        return;
    }
    if (how == 1u) {                     /* (a jump queued lands first, and is silent from there) */
        if (pl_lpr.on != 1u)
            pl_lpr.on = 3;
        return;
    }
    if (how == 0u && pl_lpr.on == 3u) {  /* (silence not begun: called off) */
        pl_lpr.on = 0;
        return;
    }
    if (how == 2u && pl_lpr.on == 3u) {
        pl_lpr.zero = 1;
        return;
    }
    if (how == 2u && pl_lpr.on == 1u) {
        pl_lpr.kr = 0;
        return;
    }
    if (how == 0u && pl_lpr.on != 1u)    /* (playing, or on its way: nothing to do) */
        return;
    if (pl_state != PS_PLAY || !pl_rp)   /* (still finding its place, or being made ready: from there) */
        return;
    replay_fm1_state(pl_rp, &st);
    len = (uint32_t)pl_mod->patterns[pl_order[0]].num_rows;
    if (how == 2u)
        pl_lpr.kr = 0;
    replay_queue_row(pl_rp, 0, pl_lpr.kr);
    pl_lpr.nat = (uint8_t)(len ? ((uint32_t)st.row + 1u) % len : 0u);
    pl_lpr.on = 2;
}
static void pl_lpv_off(void)             /* the preview gone (alone: the replay pauses, the loops' place kept) */
{
    pl_lp_stop(PL_LPV);
    pl_lp_alone(0);
    pl_lpv.on = 0;
}
static PLAT_COLD void pl_lpv_set(void)   /* player_lp_preview's grid taken (the main loop's copy, whole) */
{
    uint32_t q = pl_lpv_seq;
    pl_lp_grid_t g;
    PL_BARRIER();
    g = pl_lpv_in;
    PL_BARRIER();
    if ((q & 1u) || pl_lpv_seq != q)     /* (being written: its next request brings it) */
        return;
    g.length = (uint8_t)(g.length < 1u ? 1u : g.length > 16u ? 16u : g.length);
    if (!pl_lpv.on || g.mute || g.track != pl_lpv.g.track || g.inst.cart != pl_lpv.g.inst.cart ||
        g.inst.slot != pl_lpv.g.inst.slot)
        pl_lp_stop(PL_LPV);              /* (another sound, or none: what it holds stops) */
    {                                    /* each lane's note offs: a note held NOTE LENGTH's rows and its ties' steps,
                                          * ended where that comes before the lane's next note (round its steps: the next
                                          * repeat's first) and the step is not one of its notes (rec_note_offs, the
                                          * pattern recorder's REC's too) */
        uint32_t L = g.length, all = (1u << L) - 1u, j;
        for (j = 0; j < 4u; j++) {
            g.steps[j] = (uint16_t)(g.steps[j] & all);
            pl_lpv.off[j] = (uint16_t)rec_note_offs(g.steps[j], g.ties[j], L, g.note_rows);
        }
    }
    pl_lpv.g = g;
    pl_lpv.on = 1;
}
/* player_lp_preview_keep: REC put the preview onto the stage; its lanes' notes go on as the stage's (the stage's own let
 * go first), the preview gone; alone, the loops on from here. No stage: its notes let go */
static void pl_lpv_keep(void)
{
    if (!PL_LANES_SRC(pl_cur) || !pl_lpv.on) {
        if (pl_lpv.on)
            pl_lpv_off();
        return;
    }
    if (pl_lps.cur.s)
        pl_ln_move(4u * PL_LPV, PL_LPS);
    else
        pl_lp_stop(PL_LPV);              /* (no stage: its notes let go) */
    pl_lpv.on = 0;
    pl_lpv.alone = 0;                    /* (the loops on from the replay's place, theirs dropped) */
}

/* the loops' hold for the keys over (player_cue_loops): what was held before held again, as if they never were */
static PLAT_COLD void pl_lcue_drop(void)
{
    if (!pl_lcue || pl_what != PL_LOOPS)
        return;
    pl_use(1);
    pl_src = 0;
    pl_what = pl_lcue_back;
    pl_lcue = 0;
    pl_use(0);                           /* (a song held, or one paused: its setup again; a paused one keeps its place and
                                          * its replay's time) */
    if (pl_what == PL_NONE)
        pl_cue_load();
    else
        fx_setup_keep(pl_sd_ok ? pl_sd.fx : 0, pl_mine_e, pl_mine_codes);
}

static PLAT_COLD void pl_handle(pl_rq_t q)   /* a request, in the audio context */
{
    /* (the transport as if the loops were never held: PLAY goes on with what was held before, LOOPS' PLAY starts them
     * as from nothing; a start the count-in holds, at its end) */
    if (pl_lcue && (q.type == RQ_SONG || q.type == RQ_PATTERN || q.type == RQ_SOURCE || q.type == RQ_CONTINUE ||
                    q.type == RQ_TO_START || q.type == RQ_STEP || q.type == RQ_SKIP || q.type == RQ_DJ) &&
        !(pl_cnt.on && (q.type == RQ_PATTERN || q.type == RQ_SOURCE)))
        pl_lcue_drop();
    {
        if (q.type == RQ_COUNT) {        /* the count-in: bars (0: none, what it held dropped), the tempo */
            uint32_t bpm10 = q.b | (uint32_t)q.c << 8;
            memset(&pl_cnt, 0, sizeof pl_cnt);
            if (q.a) {
                pl_cnt.on = 1;
                pl_cnt.beats = (uint8_t)(4u * q.a);
                pl_cnt.fpb = 26460000u / (bpm10 ? bpm10 : 1200u);   /* (44100 x 600 / BPM x 10: at 0.1 BPM 26.5 M) */
            }
            return;
        }
        if (pl_cnt.on && (q.type == RQ_PATTERN || q.type == RQ_SOURCE)) {
            pl_cnt.def = q;              /* (held till the count's end) */
            pl_cnt.has_def = 1;
            return;
        }
        if (q.type == RQ_DJ_MEM) {       /* (the second deck's memory, lent or taken back) */
            pl_d2_set((void *)(uintptr_t)q.ptr);
            return;
        }
        if (q.type >= RQ_DECK_LOAD) {    /* (DJ's decks) */
            if (PL_DJ_ON)
                pl_deck_rq(&q);
            return;
        }
        if (PL_DJ_ON && (q.type == RQ_PAUSE || q.type == RQ_CONTINUE || q.type == RQ_TO_START || q.type == RQ_STOP)) {
            uint32_t k;                  /* (the decks are what played last: PLAY pauses and resumes both) */
            for (k = 0; k < 2u; k++) {
                pl_use(k);
                if (q.type == RQ_CONTINUE) {
                    if (pl_state == PS_IDLE && pl_song != 0xFFu && !pl_ended)
                        pl_start(PL_DJ, pl_song, pl_kept_pos, pl_kept_row);
                    else if (pl_state == PS_ARMED)
                        pl_go();
                } else {
                    memset(&pl_dj.stop[k], 0, sizeof pl_dj.stop[k]);
                    pl_pause();
                    if (q.type != RQ_PAUSE)
                        pl_kept_pos = pl_kept_row = 0;
                }
            }
            return;
        }
        pl_use(PL_SECOND(pl_what) ? 1u : 0u);   /* (what plays: the loops, a preview on the second replay) */
        switch (q.type) {
        case RQ_SONG:
        case RQ_PATTERN:
            pl_dj_off();                 /* (a song or a pattern started: the decks, the loops, a source go) */
            pl_use(1);
            pl_lpv.on = pl_lpv.alone = 0;
            pl_pause();
            pl_src = 0;
            pl_use(0);
            pl_src = 0;
            if (q.type == RQ_SONG)
                pl_start(PL_SONG, q.a, q.b, q.c);
            else {                       /* (c, d, ptr: its own timing, ticks 0 none: player_play_pattern_at) */
                uint32_t p = (uint32_t)(uintptr_t)q.ptr;
                pl_lt.ticks = q.c;
                pl_lt.rpb = q.d;
                pl_lt.tempo = (uint16_t)p;
                pl_lt.swing = (uint8_t)(p >> 16);
                pl_start(PL_LOOP, q.a, 0, q.b);
            }
            break;
        case RQ_SOURCE:
            pl_dj_off();
            pl_carts_forget();
            pl_use(0);                   /* (the loops: on the second replay, tracks 16-31; the song pauses) */
            pl_pause();
            pl_src = 0;
            pl_use(1);
            pl_src = (const pl_source_t *)q.ptr;
            pl_lpv.alone = 0;            /* (the loops start: the preview with them; another source: none) */
            if (!PL_LANES_SRC(pl_cur))
                pl_lpv.on = 0;
            if (pl_src) {
                if (q.d && PL_LANES_SRC(pl_cur)) {   /* (RECORD LIVE: the loops silent from the first row, their place
                                                      * given: player_play_source_silent) */
                    pl_lpr.pend = 3;
                    pl_lpr.zero = 0;
                    pl_lpr.kr0 = (uint8_t)(q.d - 1u);
                }
                pl_start(q.a, 0, q.b, q.c);
            } else {                     /* (a source's end: what played before it is what PLAY continues) */
                pl_pause();
                pl_what = q.a;
                pl_lcue = 0;
            }
            break;
        case RQ_DJ:
            if (q.a)
                pl_dj_on((const uint8_t *)q.ptr);
            else if (PL_DJ_ON) {         /* (the decks pause, a song's replays again: the main deck's song, paused) */
                pl_use(1);
                pl_pause();
                pl_use(0);
                pl_pause();
                pl_dj_off();
                pl_what = pl_song != 0xFFu ? PL_SONG : PL_NONE;
                pl_lcue = 0;
                fx_setup(pl_sd_ok ? pl_sd.fx : 0);
            }
            break;
        case RQ_SRC_CHANGED:
            pl_gp_num = -1;              /* (its cells read again from the next row on) */
            if (pl_src) {                /* its song again (the mixer, the tempo), its tracks' sounds */
                pl_sd_ok = !pl_rec_song(&pl_sd);
                if (pl_sd_ok)
                    pl_mix_apply(1);
                if (pl_mod && pl_sd_ok) {
                    pl_mod->default_speed = pl_sd.ticks;
                    pl_mod->default_tempo = pl_sd.tempo;
                    pl_mod->default_gvol = pl_sd.gvol;
                }
                pl_src_insts();
                if (pl_sd_ok && pl_what == PL_LOOPS && (pl_state == PS_IDLE || pl_state == PS_END))
                    pl_cue_load();       /* (the loops not playing: their setup and time as now, for the keys) */
                if (PL_LANES_SRC(pl_cur))
                    pl_lp_changed();     /* (LOOPS: the loops read again, their cursors on their rows) */
            }
            if (pl_src && q.a && pl_rp && (pl_state == PS_PLAY || pl_state == PS_CHASE))
                pl_src_rebuild();        /* its length changed: the replay built again where it is */
            break;
        case RQ_PAUSE:
            if (PL_RARE(pl_lpv.alone))
                pl_lp_alone(0);          /* (the preview alone stops) */
            pl_pause();
            break;
        case RQ_CONTINUE:
            if (PL_RARE(pl_lpv.alone) && PL_LANES_SRC(pl_cur)) {   /* (the preview alone: the loops from their place,
                                                                * the preview with them) */
                pl_lpv.alone = 0;
                pl_start(PL_LOOPS, 0, pl_lpv.kpos, pl_lpv.krow);
                break;
            }
            if (pl_state == PS_PLAY || pl_state == PS_CHASE)
                break;
            if (pl_state == PS_STEP) {   /* stepped: plays on from the row it holds */
                pl_state = PS_PLAY;
                pl_clock = 0;
                break;
            }
            if (pl_what == PL_LOOP)
                pl_start(PL_LOOP, pl_loop_pat, 0, pl_kept_row);
            else if (pl_src)
                pl_start(pl_what, 0, pl_kept_pos, pl_kept_row);
            else
                pl_start(PL_SONG, pl_song, pl_ended ? 0 : pl_kept_pos, pl_ended ? 0 : pl_kept_row);
            break;
        case RQ_TO_START:
            if (PL_RARE(pl_lpv.alone)) { /* (the preview alone: the loops' place back to their start) */
                pl_lpv.kpos = pl_lpv.krow = 0;
                break;
            }
            pl_kept_pos = pl_kept_row = 0;
            if (pl_state == PS_PLAY || pl_state == PS_CHASE)
                pl_start(pl_what, pl_what == PL_LOOP ? pl_loop_pat : pl_song, 0, 0);
            break;
        case RQ_STOP:
            if (PL_RARE(pl_lpv.alone))
                pl_lp_alone(0);
            pl_pause();
            pl_kept_pos = pl_kept_row = 0;
            break;
        case RQ_SKIP:
            if (pl_state == PS_PLAY && pl_what == PL_SONG && pl_rp) {   /* playing: a clean start there at the row's
                                                                          * end (pl_after_tick, pl_clock_block) */
                struct ibxm_fm1_state st;
                int32_t from, to;
                replay_fm1_state(pl_rp, &st);
                from = pl_skip_to >= 0 ? pl_skip_to : st.seq_pos;
                to = from + (int8_t)q.a;
                to = to < 0 ? 0 : to >= (int32_t)pl_len ? (int32_t)pl_len - 1 : to;
                if (to != from) {
                    pl_skip_to = to;
                    pl_skip_rc = st.row_count;
                }
            } else if (pl_state == PS_CHASE && pl_what == PL_SONG && !pl_cur->arm) {   /* (a start under way, a clean
                                                                                      * K1 start too: from there instead) */
                int32_t to = (int32_t)pl_go_pos + (int8_t)q.a;
                to = to < 0 ? 0 : to >= (int32_t)pl_len ? (int32_t)pl_len - 1 : to;
                if (to != (int32_t)pl_go_pos)
                    pl_start(PL_SONG, pl_song, (uint8_t)to, 0);
            } else if (pl_state != PS_PLAY && pl_state != PS_CHASE) {   /* paused: where PLAY goes on */
                int32_t to = (int32_t)pl_kept_pos + (int8_t)q.a, len = pl_sd_ok ? pl_sd.len : 1;
                pl_kept_pos = (uint8_t)(to < 0 ? 0 : to >= len ? len - 1 : to);
                pl_kept_row = 0;
                pl_ended = 0;
            }
            break;
        case RQ_CUT:
            pl_cut_all();
            break;
        case RQ_TAKE_CELL:               /* (a: the track, b: the row, c: off; ptr: the row's count, 0 started) */
            pl_take_cell(q.a, q.b, (uint32_t)(uintptr_t)q.ptr, q.c);
            break;
        case RQ_MUTES:                   /* (what plays: the song's tracks or a source's; on DJ, the main deck's; LOOPS'
                                          * lanes have theirs: player_lp_mutes) */
            pl_ctxs[0].mute = q.a | (uint32_t)q.b << 8;
            if (!PL_DJ_ON && !PL_LANES_SRC(&pl_ctxs[1]))
                pl_ctxs[1].mute = pl_ctxs[0].mute;
            break;
        case RQ_LP_MUTES: {              /* (LOOPS' mutes and solos: now, or at the next bar line, ptr its rows) */
            uint32_t m = q.a | (uint32_t)q.b << 8, s = q.c | (uint32_t)q.d << 8, bar = (uint32_t)(uintptr_t)q.ptr;
            if (bar) {
                pl_lpm.bm = (uint16_t)m;
                pl_lpm.bs = (uint16_t)s;
                pl_lpm.rows = (uint8_t)bar;
                pl_lpm.bar = 1;
                break;
            }
            pl_lpm.eff = pl_lp_silent(m, s);
            pl_lpm.bar = 0;
            if (PL_LANES_SRC(&pl_ctxs[1]))
                pl_ctxs[1].mute = pl_lpm.eff;
            if (PL_RARE(pl_tap_q != 0))
                pl_tap_mutes();
            break;
        }
        case RQ_LP_NOTE: {               /* (a: the lane, b: the note, c: its volume, d: its row (0xFF at once); ptr: its
                                          * delay, 16 a legato, 32 heard now, its glide << 8) */
            uint32_t p = (uint32_t)(uintptr_t)q.ptr;
            pl_use(1);
            pl_lp_rq_note(q.a, q.b, q.c, q.d, p & 63u, p >> 8 & 255u);
            break;
        }
        case RQ_LP_STAGE: {              /* (a, b: the instrument; c: the track, MONO << 5, the rest << 6; d: the loop
                                          * silent) */
            pl_inst_t in = {q.a, q.b};
            pl_use(1);
            pl_lps_set(in, q.c, q.d);
            break;
        }
        case RQ_LP_HOLD:                 /* (a: the lanes; b: the row, 0xFF free; ptr: the pass) */
            pl_use(1);
            pl_lph_set(q.a, (uint32_t)(uintptr_t)q.ptr, q.b);
            break;
        case RQ_LP_JUMP:                 /* (ptr: the rows, signed) */
            pl_use(1);
            pl_lpj_req((int32_t)(intptr_t)q.ptr);
            break;
        case RQ_LP_SEND:                 /* (a: the loop, 0xFF none) */
            pl_use(1);
            pl_lps_end(q.a);
            break;
        case RQ_LP_PREVIEW:
            pl_use(1);
            if (q.a)
                pl_lpv_set();
            else if (pl_lpv.on)
                pl_lpv_off();
            break;
        case RQ_LP_ALONE:
            pl_use(1);
            pl_lp_alone(q.a);
            break;
        case RQ_LP_KEEP:
            pl_use(1);
            pl_lpv_keep();
            break;
        case RQ_LP_REST:
            pl_use(1);
            pl_lpr_req(q.a);
            break;
        case RQ_HEAR: {                  /* (a: the note, 0 let go; b, c: its instrument; d: its volume; ptr: the track) */
            pl_inst_t in = {q.b, q.c};
            pl_hear(q.a, in, q.d, (uint32_t)(uintptr_t)q.ptr);
            break;
        }
        case RQ_VOICES:
            pl_nv_set = q.a;             /* (in force from this half: pl_nv_half) */
            break;
        case RQ_SONG_CHANGED:
            if (q.a == pl_song && pl_sd_ok && !pl_src) {
                pl_sd_ok = !rec_song(pl_song, &pl_sd);
                if (pl_sd_ok)                /* (the MIXER changed by hand: heard at once) */
                    pl_mix_apply(0);
                if (pl_mod && pl_sd_ok) {    /* (F00 and a start again: its own as it is now) */
                    pl_mod->default_speed = pl_sd.ticks;
                    pl_mod->default_tempo = pl_sd.tempo;
                }
                if (pl_sd_ok && pl_what == PL_NONE)   /* (held, nothing played: its tempo, swing, setup as now) */
                    pl_cue_load();
            }
            break;
        case RQ_TEMPO_SHARE:             /* (PLAYBACK's speed: the song's replay takes it now if that song plays) */
            pl_ps_share = (uint32_t)(uintptr_t)q.ptr;
            if (pl_what == PL_SONG && !PL_DJ_ON)
                pl_ctxs[0].tscale = pl_ps_share;
            break;
        case RQ_SONG_VOLUME:             /* (... and its volume: pl_voices takes it at once) */
            pl_sv_db = (int8_t)q.a;
            break;
        case RQ_END_MODE:                /* (SONGS' play mode, and PLAY NEXT's next song) */
            pl_end_mode = q.a <= PL_END_NEXT ? q.a : PL_END_OWN;
            pl_end_next = q.b;
            break;
        case RQ_UNLOAD:                  /* (UNLOAD SONG: what played last let go at once, a song, the EDITOR's pattern,
                                          * the loops or DJ's decks, as SOUND CUT cuts; nothing held, as at power-on:
                                          * the UI cues the keys' song next) */
            if (pl_what == PL_NONE || pl_what == PL_PREVIEW || pl_lcue)
                break;
            if (PL_DJ_ON) {              /* (as RQ_DJ's off: the decks pause, DJ's stand kept) */
                pl_use(1);
                pl_pause();
                pl_use(0);
                pl_pause();
                pl_dj_off();
            } else {
                pl_use(PL_SECOND(pl_what) ? 1u : 0u);
                pl_lpv.on = pl_lpv.alone = 0;
                pl_pause();
                pl_kept_pos = pl_kept_row = 0;
            }
            pl_cut_all();
            pl_what = PL_NONE;
            break;
        case RQ_CUE: {                   /* (nothing played yet: the keys' song's setup and time, for the keys) */
            rec_song_t s;
            if (pl_what != PL_NONE || PL_DJ_ON || rec_song(q.a, &s))
                break;
            pl_use(0);
            pl_song = q.a;
            pl_sd = s;
            pl_sd_ok = 1;
            pl_cue_load();
            break;
        }
        case RQ_CUE_LOOPS:               /* (LOOPS shown, nothing playing: the loops held on their replay for the keys,
                                          * nothing started; 0: LOOPS left, what was held before held again) */
            if (q.ptr) {
                rec_song_t s;
                uint32_t k, busy = 0;
                for (k = 0; k < 2u; k++)
                    busy |= pl_ctxs[k].state != PS_IDLE && pl_ctxs[k].state != PS_END;
                if (PL_DJ_ON || busy || (pl_what == PL_LOOPS && !pl_lcue) || pl_what == PL_PREVIEW ||
                    ((const pl_source_t *)q.ptr)->song(&s))
                    break;
                if (!pl_lcue)
                    pl_lcue_back = pl_what;
                pl_use(1);
                pl_src = (const pl_source_t *)q.ptr;
                pl_sd = s;
                pl_sd_ok = 1;
                pl_what = PL_LOOPS;
                pl_lcue = 1;
                pl_cue_load();
            } else
                pl_lcue_drop();
            break;
        case RQ_EDITING:                 /* (what the screen edits: the commands for it skipped) */
            pl_ed_what = q.a;
            pl_ed_key = (uint32_t)(uintptr_t)q.ptr;
            break;
        case RQ_FX_MINE:                 /* (the FX page's effect under the cursor, its knobs' codes) */
            pl_mine_e = q.a;
            pl_mine_codes = (uint32_t)(uintptr_t)q.ptr | (uint64_t)(q.b | (uint32_t)q.c << 8) << 32;
            break;
        case RQ_STORE: {
            uint32_t k;
            pl_carts_forget();
            for (k = 0; k < 2u; k++) {   /* (both replays read again) */
                pl_use(k);
                if (pl_state == PS_PLAY || pl_state == PS_CHASE || pl_state == PS_HELD || pl_state == PS_ARMED ||
                    pl_state == PS_BUILD)
                    pl_pause();
                if (k && PL_RARE(pl_lpv.alone)) {   /* (the preview alone: stopped, the loops' place as kept) */
                    pl_lpv.alone = 0;
                    pl_kept_pos = pl_lpv.kpos;
                    pl_kept_row = pl_lpv.krow;
                }
                pl_sd_ok = pl_song != 0xFFu && !pl_rec_song(&pl_sd);
                pl_rp = 0;
            }
            pl_lps_load(0);              /* (LOOPS' stage: kept through a SAVE, REVERT ALL and seeding, read again) */
            if (pl_what == PL_NONE && !PL_DJ_ON) {   /* (a song held, nothing played: its setup and time again) */
                pl_use(0);
                if (pl_sd_ok)
                    pl_cue_load();
            } else if (pl_lcue) {        /* (the loops held for the keys: theirs) */
                pl_use(1);
                pl_sd_ok = !pl_rec_song(&pl_sd);
                pl_cue_load();
            } else if (!PL_DJ_ON) {      /* (what played, paused now: its setup as the store has it, REVERT's too, as
                                          * its next start would read it; DJ's comes again with dj_load) */
                pl_use(PL_SECOND(pl_what) ? 1u : 0u);
                if (pl_src)
                    pl_sd_ok = !pl_rec_song(&pl_sd);
                fx_setup_keep(pl_sd_ok ? pl_sd.fx : 0, pl_mine_e, pl_mine_codes);
            }
            break;
        }
        case RQ_KEY_ON: {
            pl_inst_t in;
            in.cart = q.b;
            in.slot = q.c;
            if (pl_arp.on) {             /* the arpeggiator takes the key: a note of its set */
                int alone = pl_nkeys == 0;
                pl_keys_add(q.a);
                pl_arp_add(q.a, alone);
                pl_arp.inst = in;
                pl_arp.vel = q.d;
            } else {
                pl_key_on(q.a, in, q.d);
            }
            break;
        }
        case RQ_KEY_OFF:
            if (pl_arp.on) {
                pl_keys_drop(q.a);
                pl_arp_lift(q.a);
            } else {
                pl_key_off(q.a);
            }
            break;
        case RQ_KEYS_OFF:
            pl_keys_release();
            break;
        case RQ_KEY_PRESS: {             /* (a: the note; b, c: its gain x 256) the key's pressure: its own notes louder */
            uint32_t i, g = q.b | (uint32_t)q.c << 8;
            for (i = 0; i < pl_nkeys; i++)
                if (pl_keys[i] == q.a)
                    pl_kgain[i] = (uint16_t)g;
            for (i = 0; i < PL_NV; i++)
                if (pl_v[i].use == PV_KEY && pl_v[i].who == q.a && pl_v[i].held)
                    pl_v_level(&pl_v[i], pl_key_dyn(q.a));
            break;
        }
        case RQ_KEY_BEND:
            pl_keys_bend((int16_t)(q.a | q.b << 8));
            break;
        case RQ_PUNCH:
            fx_punch(q.a, q.b);
            break;
        case RQ_FX_CMD:
            fx_cmd(q.a, q.b);
            break;
        case RQ_FX_RELOAD:               /* (the song's, or the source's when it plays; DJ's on DJ) */
            if (PL_DJ_ON) {
                fx_setup(pl_dj.setup);
                break;
            }
            pl_sd_ok = !pl_rec_song(&pl_sd);
            fx_setup(pl_sd_ok ? pl_sd.fx : 0);
            break;
        case RQ_BYPASS:
            fx_bypass(q.a);
            break;
        case RQ_CLICK:
            fx_click(1, 60, q.a);        /* (BEEP, 60 %) */
            break;
        case RQ_ARP:
            pl_arp_set(q.a, q.b, q.c, q.d);
            break;
        case RQ_ARP_CLEAR:
            pl_arp.n = 0;
            pl_arp_silence();
            break;
        case RQ_ARP_START:               /* (FX LIVE: hands free, from the last note) */
            pl_arp.n = 1;
            pl_arp.notes[0] = q.a;
            pl_arp.inst.cart = q.b;
            pl_arp.inst.slot = q.c;
            pl_arp.vel = q.d;
            break;
        case RQ_ARP_INST:                /* (the current instrument changed: from the arpeggio's next note) */
            pl_arp.inst.cart = q.a;
            pl_arp.inst.slot = q.b;
            break;
        case RQ_STEP:
            pl_steps((int8_t)q.a);
            break;
        default:
            break;
        }
    }
}

/* the main loop's requests, in order; then those that found the queue full (key-offs, pauses, stops, all sound
 * off, the store read again, the keys let go: never lost), and MIDI's latest pitch bend */
static __attribute__((noinline)) void pl_requests_take(void)
{
    uint32_t i, k;
    pl_rq_t q;
    while (pl_rq_r != pl_rq_w) {
        PL_BARRIER();
        q = pl_rq[pl_rq_r % PL_RQ];
        pl_rq_r++;
        pl_handle(q);
    }
    memset(&q, 0, sizeof q);
    for (i = 0; i < sizeof PL_LATE; i++)
        if (pl_late_req[i] != pl_late_seen[i]) {
            pl_late_seen[i] = pl_late_req[i];
            q.type = PL_LATE[i];
            pl_handle(q);
        }
    for (k = 0; k < 4u; k++) {
        uint32_t pend = pl_koff_req[k] ^ pl_koff_ack[k];
        pl_koff_ack[k] ^= pend;
        for (i = 0; pend; i++, pend >>= 1)
            if (pend & 1u) {
                q.type = RQ_KEY_OFF;
                q.a = (uint8_t)(32u * k + i);
                pl_handle(q);
            }
    }
    if (pl_bend_seq != pl_bend_seen) {   /* (bends: only the latest counts) */
        pl_bend_seen = pl_bend_seq;
        pl_keys_bend(pl_bend_req);
    }
}
static void pl_requests(void)            /* (most halves find none: a short look, the taking out of the way) */
{
    uint32_t i, asked = pl_rq_r != pl_rq_w || pl_bend_seq != pl_bend_seen;
    for (i = 0; i < sizeof PL_LATE; i++)
        asked |= pl_late_req[i] != pl_late_seen[i];
    for (i = 0; i < 4u; i++)
        asked |= pl_koff_req[i] != pl_koff_ack[i];
    if (PL_RARE(asked))
        pl_requests_take();
}

/* ---- rendering ---- */
static void pl_ramp(int32_t g0, int32_t g1)   /* pl_vbuf times a gain ramped from g0 to g1 (Q12), in place */
{
    int32_t acc = g0 << 6, d = g1 - g0;
    uint32_t i;
    if (g0 == g1) {
        for (i = 0; i < PL_BLOCK; i++)
            pl_vbuf[i] = (pl_vbuf[i] * g1) >> 12;
        return;
    }
    for (i = 0; i < PL_BLOCK; i++) {
        acc += d;
        pl_vbuf[i] = (pl_vbuf[i] * (acc >> 6)) >> 12;
    }
}

static void pl_pan_out(uint32_t pan, int32_t *mix)   /* pl_vbuf into the mix, panned (0 left, 128 centre, 255 right) */
{
    int32_t gl = pan <= 128u ? 4096 : (int32_t)(255u - pan) * 32, gr = pan >= 128u ? 4096 : (int32_t)pan * 32;
    uint32_t i;
    for (i = 0; i < PL_BLOCK; i++) {
        mix[2u * i] += (pl_vbuf[i] * gl) >> 12;
        mix[2u * i + 1u] += (pl_vbuf[i] * gr) >> 12;
    }
}

static int32_t pl_scope_peak(uint32_t c)   /* engine c's block (as it goes into the mix) into its scope: its peak */
{
    int16_t *o = &pl_scope[c][pl_scope_w];
    int32_t pk = 0, s, a;
    uint32_t i;
    for (i = 0; i < PL_BLOCK; i++) {
        s = pl_vbuf[i];
        s = s > 32767 ? 32767 : s < -32768 ? -32768 : s;
        o[i] = (int16_t)s;
        a = s < 0 ? -s : s;
        pk = a > pk ? a : pk;
    }
    return pk;
}
#define pl_v_scope(v) ((v)->peak = (int16_t)pl_scope_peak((v)->place))   /* (the voice's: its peak) */

/* A voice's block into the mix in one pass: bit for bit what pl_ramp (its gain), pl_v_scope, its pan
 * (pl_pan_out) or its Juno-106 chorus bus, then its track's sends do one after another (a ramp with g0 == g1
 * multiplies by g1 throughout, as pl_ramp's own loop for it), without their loops' cost again and again (on
 * the FM-1 a taken jump is ~6 cycles: the separate loops were half of a voice's mixing). src: the voice's block
 * (pl_vbuf; the voice job's own on core 2); jb: the chorus bus, else panned into mix by gl / gr; ns sends,
 * sb[k] += x * sa[k] >> 7. Its peak back. */
#define PL_MIX_INLINE static inline __attribute__((always_inline))
PL_MIX_INLINE int32_t pl_mix_pass(const int32_t *src, int32_t g0, int32_t g1, int16_t *o, int32_t *mix, int32_t gl,
                                  int32_t gr, int32_t *jb, int32_t *const *sb, const int32_t *sa, const int ns)
{
    int32_t acc = g0 << 6, d = g1 - g0, pk = 0;
    int32_t *b0 = ns > 0 ? sb[0] : 0, *b1 = ns > 1 ? sb[1] : 0, *b2 = ns > 2 ? sb[2] : 0;
    int32_t a0 = ns > 0 ? sa[0] : 0, a1 = ns > 1 ? sa[1] : 0, a2 = ns > 2 ? sa[2] : 0;
    uint32_t i;
    for (i = 0; i < PL_BLOCK; i++) {
        int32_t x, s, a;
        acc += d;
        x = (src[i] * (acc >> 6)) >> 12;
        s = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
        o[i] = (int16_t)s;
        a = s < 0 ? -s : s;
        pk = a > pk ? a : pk;
        if (jb) {
            jb[i] += x;
        } else {
            mix[2u * i] += (x * gl) >> 12;
            mix[2u * i + 1u] += (x * gr) >> 12;
        }
        if (ns > 0)
            b0[i] += (x * a0) >> 7;
        if (ns > 1)
            b1[i] += (x * a1) >> 7;
        if (ns > 2)
            b2[i] += (x * a2) >> 7;
    }
    return pk;
}

static int32_t pl_mix_voice(const int32_t *src, int32_t g0, int32_t g1, int16_t *o, int32_t *mix, uint32_t pan,
                            int32_t *jb, int32_t *const *sb, const int32_t *sa, int ns)
{
    int32_t gl = pan <= 128u ? 4096 : (int32_t)(255u - pan) * 32, gr = pan >= 128u ? 4096 : (int32_t)pan * 32;
    if (jb)
        switch (ns) {
        case 0: return pl_mix_pass(src, g0, g1, o, mix, 0, 0, jb, sb, sa, 0);
        case 1: return pl_mix_pass(src, g0, g1, o, mix, 0, 0, jb, sb, sa, 1);
        case 2: return pl_mix_pass(src, g0, g1, o, mix, 0, 0, jb, sb, sa, 2);
        default: return pl_mix_pass(src, g0, g1, o, mix, 0, 0, jb, sb, sa, 3);
        }
    switch (ns) {
    case 0: return pl_mix_pass(src, g0, g1, o, mix, gl, gr, 0, sb, sa, 0);
    case 1: return pl_mix_pass(src, g0, g1, o, mix, gl, gr, 0, sb, sa, 1);
    case 2: return pl_mix_pass(src, g0, g1, o, mix, gl, gr, 0, sb, sa, 2);
    default: return pl_mix_pass(src, g0, g1, o, mix, gl, gr, 0, sb, sa, 3);
    }
}

/* every track's level for this block: its LEVEL, under DUCK (the source track's peak of the last block,
 * four times it at most full: at once up, down in a straight line over RELEASE) */
static void pl_levels(void)
{
    fx_duck_t d;
    uint32_t t, src;
    int32_t env = pl_duck_env;
    if (PL_RARE(pl_cur->dj))
        fx_strip_duck(&pl_dj.strip[PL_SIDE], &d);   /* (a deck's: its song's own) */
    else
        fx_duck(&d);
    src = d.on && d.src < PL_NCH ? d.src + 1u : d.on && d.src == FX_DUCK_KEYS ? PL_NCH + 1u : 0u;
    pl_cur->duck = (uint8_t)src;         /* (its muted notes keep their engines: pl_duck_src) */
    if (PL_RARE(src)) {                  /* (PL_NCH + 1: the keys, the song's replay's; no track is the source then) */
        int32_t pk = src > PL_NCH ? (PL_SIDE ? 0 : pl_kpeak) : pl_ch[src - 1u].peak, to = pk >= 8192 ? 32768 : pk * 4;
        int32_t step = d.release_frames ? (int32_t)(32768u * PL_BLOCK / d.release_frames) : 32768;
        env = to > env ? to : env - step < to ? to : env - step;
    } else {
        env = 0;
    }
    pl_duck_env = env;
    if (!PL_SIDE) {                      /* (the keys duck as a track of the song's replay: their DUCK amount, on LOOPS
                                          * the loop's; never as the source) */
        uint32_t kd = PL_KMX[RM_DUCK];
        pl_kdk = env && kd && src <= PL_NCH ? 32768 - ((env * d.depth_q15) >> 15) * (int32_t)kd / 127 : 32768;
        pl_kpeak = 0;
    }
    for (t = 0; t < PL_NCH; t++) {
        pl_chan_t *ch = &pl_ch[t];
        int32_t lv = ((int32_t)ch->mix[RM_LEVEL] * 2113666) >> 16;   /* (= x 4096 / 127 for every byte, no divide) */
        if (env && t != src - 1u && ch->mix[RM_DUCK])
            lv = (int32_t)(((int64_t)lv * (32768 - ((env * d.depth_q15) >> 15) * ch->mix[RM_DUCK] / 127)) >> 15);
        ch->level = lv;
        ch->peak = 0;
    }
}

/* Juno-106 chorus buses (chorus I, II: their lines, their tails, the buses, whether a voice used them) into a mix
 * (centre); a chorus without input stops once its line has run out. 1: something went into the mix */
static uint32_t pl_buses(juno_chorus_t *ch, uint16_t *tail, int32_t (*jb)[PL_BLOCK], uint8_t *used, int32_t *mix)
{
    int32_t *l = pl_vbuf, r[PL_BLOCK];   /* (pl_vbuf free here: the voices rendered) */
    uint32_t i, m, any = 0;
    for (m = 1; m < 3u; m++) {
        if (!tail[m - 1u])
            continue;
        if (!any) {
            memset(l, 0, PL_BLOCK * sizeof *l);
            memset(r, 0, PL_BLOCK * sizeof *r);
            any = 1;
        }
        juno_chorus(&ch[m - 1u], (int)m, jb[m - 1u], l, r);
        tail[m - 1u] = tail[m - 1u] > PL_BLOCK ? (uint16_t)(tail[m - 1u] - PL_BLOCK) : 0;
    }
    if (any)
        for (i = 0; i < PL_BLOCK; i++) {
            mix[2u * i] += l[i];
            mix[2u * i + 1u] += r[i];
        }
    if (*used) {                         /* (else they hold 0s still) */
        memset(jb, 0, sizeof pl_jbus0);
        *used = 0;
    }
    return any;
}
/* a replay's Juno-106 chorus buses into its mix */
static uint32_t pl_juno_buses(uint32_t k, int32_t *mix)
{
    return pl_buses(PL_CHORUS(k), pl_chorus_tail[k], PL_JBUS(k), &pl_jbus_used[k], mix);
}

static void pl_ticks(void)               /* the current replay's ticks due in this block */
{
    uint32_t c;
    if (pl_state == PS_PLAY || pl_state == PS_STEP) {
        pl_clock_block();
        for (c = 0; c < PL_NCH; c++)     /* the 303s' gates: closed half a row on (unless sliding) */
            if (pl_ch[c].gate >= 0 && (pl_ch[c].gate -= (int32_t)PL_BLOCK) < 0 && pl_ch[c].voice >= 0 &&
                pl_v[pl_ch[c].voice].engine == EN_TB)
                pl_v_off(&pl_v[pl_ch[c].voice]);
    }
    if (PL_RARE(pl_cur->k && (pl_lpg[0] | pl_lpg[1] | pl_lpg[2])))
        pl_lp_gates();                   /* (LOOPS' TB-303 lanes: theirs, playing or not; the lanes' volume glides) */
    if (!pl_cur->k || pl_ch != pl_chs)   /* (the second replay on the first's tracks: their levels are the first's
                                          * pass's, DUCK's included; a second pass would read the peaks it zeroed) */
        pl_levels();
}

/* ---- the voice job (specs/second-core.md#the-voices-on-core-2): the voices in the places from the block's split on
 * (pl_split: the top places, 10 at most) rendered on core 2, one after another into its one buffer, while core 1
 * renders those before it, and mixed there into mixes of core 2's own (a replay's mix, sends and Juno-106 chorus buses,
 * or the DRY keys'), which core 1 adds into its own after the job: whole-number sums, so the sound is one core's mixing
 * them all, wherever the split stands. A voice whose mute fades this block is not handed over: core 1 renders and
 * mixes it in its place, as its own. Core 1 makes every change to them before the hand-over (their gains, pans and
 * sends too); the job runs from the image (the engines' code, their state read in place), so every flash operation
 * waits for core 2 idle. PL_ONE_CORE_16: a test's reference, 16 voices on one core rendered in place (no job), whether
 * core 2 takes the halves or not, the load guard counting as core 2's runs ---- */
#define PL_V2 PL_C2_MOST
#define PL_V2_MIXES 3                    /* core 2's mixes: the first replay's, the second's, the DRY keys' */
enum { V2_MIX = 1u, V2_SEND = 2u, V2_JBUS = 16u };   /* what of a mix the job wrote (V2_SEND << send, V2_JBUS << bus) */
typedef struct {
    int32_t g0, g1;                      /* its gain ramp (Q12) */
    int32_t sa[3];                       /* its sends' amounts */
    uint8_t to, pan, ns, jb;             /* its mix (PL_V2_MIXES), pan, sends, chorus bus (1, 2; 0: none) */
    uint8_t sidx[3];                     /* its sends' buses (0-2) */
    int16_t peak;                        /* the job's: its peak */
} pl_v2mix_t;
typedef struct {                         /* a mix of core 2's, as core 1's: stereo, the sends, the chorus buses */
    int32_t mix[2u * PL_BLOCK], send[3][PL_BLOCK], jbus[2][PL_BLOCK];
} pl_v2out_t;
static struct {
    uint8_t n, tick;                     /* the voices handed over; the Juno-106's firmware tick this block */
    uint8_t place[PL_V2];                /* their places (their engines), in order */
    volatile uint8_t started, done;      /* the job's own marks: a fallback's job never ran, or ran part way */
    uint32_t us[PL_V2], mus[PL_V2];      /* each one's rendering time (player_costs, the engines' figures), mixing */
    pl_v2mix_t mx[PL_V2];
    uint8_t used[PL_V2_MIXES];           /* what of each mix the job wrote (V2_*) */
} pl_v2;
static int32_t pl_v2buf[PL_BLOCK] PLAT_POOL;   /* (each voice in turn: mixed before the next is rendered) */
static pl_v2out_t pl_v2out[PL_V2_MIXES] PLAT_POOL;
#ifdef PTFM_DEBUG
static uint32_t pl_v2_jobs, pl_v2_us, pl_v2_wait_sum, pl_v2_wait_max;   /* the debug build's (player_v2_figures) */
static uint32_t pl_v2_ksum, pl_v2_kn, pl_v2_vsum, pl_v2_waited;
static uint8_t pl_v2_most, pl_v2_klow = PL_NE;
#endif
#if defined(PTFM_DEBUG) || defined(POOL_CHECK)
/* (the switch's and the tests' splits, pl_split_how: SPLIT_FIXED places 11-16 at VOICES 16, none at 8 and 12;
 * SPLIT_CORE1 none; SPLIT_CORE2 the top 10 with a voice; SPLIT_RANDOM a place at random each block, raised till 10 at
 * most from it on) */
static PLAT_COLD __attribute__((noinline)) uint32_t pl_split_test(void)
{
    static uint32_t r = 2463534242u;
    uint32_t c, k = pl_nv, n = 0, lo = 0;
    if (pl_split_how == SPLIT_FIXED)
        return pl_nv > PL_VOICES_C1 ? PL_FIXED_FROM : pl_nv;
    if (pl_split_how == SPLIT_CORE1)
        return pl_nv;
    if (pl_split_how == SPLIT_RANDOM) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        lo = r % (pl_nv + 1u);
    }
    for (c = pl_nv; c-- > lo && n < PL_V2;)
        if (pl_e[c].voice != PL_NO_VOICE) {
            n++;
            k = c;
        }
    return k;
}
#endif

/* the block's split (specs/second-core.md#the-split): the place core 2's voices start from, pl_nv for none (core 2 not
 * taking the half's voices). Each place with a voice weighs its kind's work a block (pl_loadw); from the top place down
 * they go to core 2 while its share and the margin (pl_c2m: its effects, less core 1's work before the hand-over, as
 * the joins found them) stay under the rest's, core 1's, PL_V2 at most. A run of the top places, so every decision
 * drawn from a voice keeps the places' order */
static uint32_t pl_split(void)
{
    uint32_t c, k = pl_nv, n = 0;
    int32_t w = -pl_c2m, s = 0;
    if (!pl_c2t || PL_ONE_CORE_16)
        return pl_nv;
#if defined(PTFM_DEBUG) || defined(POOL_CHECK)
    if (PL_RARE(pl_split_how))
        return pl_split_test();
#endif
    for (c = 0; c < pl_nv; c++)
        if (pl_e[c].voice != PL_NO_VOICE)
            w += pl_loadw[pl_e[c].kind & 7u];
    for (c = pl_nv; c-- > 0 && n < PL_V2;) {
        if (pl_e[c].voice == PL_NO_VOICE)
            continue;
        s += 2 * pl_loadw[pl_e[c].kind & 7u];
        if (s >= w)
            break;
        n++;
        k = c;
    }
    return k;
}

/* a part of a mix of core 2's, the first time the job writes it this block: zeroed */
static int32_t *pl_v2_part(uint32_t to, uint32_t bit, int32_t *p, uint32_t bytes)
{
    if (!(pl_v2.used[to] & bit)) {
        memset(p, 0, bytes);
        pl_v2.used[to] |= (uint8_t)bit;
    }
    return p;
}

static __attribute__((noinline)) void pl_v2_job(uint32_t j)
{
    uint32_t i, k;
    (void)j;
    pl_v2.started = 1;
    for (i = 0; i < pl_v2.n; i++) {
        pl_eng_t *eng = &pl_e[pl_v2.place[i]];
        pl_v2mix_t *x = &pl_v2.mx[i];
        pl_v2out_t *o = &pl_v2out[x->to];
        int32_t *buf = pl_v2buf, *sb[3], *jb = 0, *mix = 0;
        uint32_t t0 = PLAT_FAR(plat_c2_us)();
        memset(buf, 0, sizeof pl_v2buf);
        if (eng->kind == EN_DX7)
            dx7_render(&eng->u.dx, buf);
        else if (eng->kind == EN_JUNO)
            juno_render(&eng->u.ju, buf, pl_v2.tick);
        else if (eng->kind == EN_TB)
            tb_render(&eng->u.tb, buf);
        else if (eng->kind == EN_CHIP)
            chip_render(&eng->u.ch, buf);
        else
            samp_render(&eng->u.sm, buf);
        t0 = PLAT_FAR(plat_c2_us)() - t0;
        pl_v2.us[i] = t0;
        DBG2_ADD_US(eng->kind == EN_DX7 ? DS_DX7 : eng->kind == EN_JUNO ? DS_JUNO : eng->kind == EN_TB ? DS_TB303 :
                    DS_SAMPLE, t0);
        DBG2_ADD_US(DS_VOICES, t0);
        t0 = PLAT_FAR(plat_c2_us)();     /* (into its mix of core 2's, as core 1 mixes its own) */
        if (x->jb)
            jb = pl_v2_part(x->to, V2_JBUS << (x->jb - 1u), o->jbus[x->jb - 1u], sizeof o->jbus[0]);
        else
            mix = pl_v2_part(x->to, V2_MIX, o->mix, sizeof o->mix);
        for (k = 0; k < x->ns; k++)
            sb[k] = pl_v2_part(x->to, V2_SEND << x->sidx[k], o->send[x->sidx[k]], sizeof o->send[0]);
        x->peak = (int16_t)pl_mix_voice(buf, x->g0, x->g1, &pl_scope[pl_v2.place[i]][pl_scope_w], mix, x->pan, jb,
                                        sb, x->sa, x->ns);
        t0 = PLAT_FAR(plat_c2_us)() - t0;
        pl_v2.mus[i] = t0;
        DBG2_ADD_US(DS_MIX, t0);
        DBG2_ADD_US(DS_VOICES, t0);
    }
    pl_v2.done = 1;
}

/* the job done: core 2's mixes added into core 1's (whole-number sums: the order makes no difference) */
static void pl_v2_add(void)
{
    uint32_t to, s, i;
    for (to = 0; to < PL_V2_MIXES; to++) {
        uint32_t u = pl_v2.used[to];
        const pl_v2out_t *o = &pl_v2out[to];
        if (!u)
            continue;
        if (u & V2_MIX) {
            int32_t *mix = to == 2u ? pl_kmix : to ? pl_mix1 : pl_mix;
            for (i = 0; i < 2u * PL_BLOCK; i++)
                mix[i] += o->mix[i];
        }
        for (s = 0; s < 3u; s++)
            if (u & V2_SEND << s) {
                int32_t *send = (to ? pl_send1 : pl_send) + s * PL_BLOCK;
                for (i = 0; i < PL_BLOCK; i++)
                    send[i] += o->send[s][i];
            }
        for (s = 0; s < 2u; s++)
            if (u & V2_JBUS << s) {
                int32_t *bus = to == 2u ? pl_kjbus[s] : PL_JBUS(to)[s];
                for (i = 0; i < PL_BLOCK; i++)
                    bus[i] += o->jbus[s][i];
            }
    }
}

/* the voice job not done (a fallback held core 2): that block's voices of core 2's unheard, the count 12 from here and
 * no split (core 1 renders them all, from this block's on). A job core 2 never started left its engines' state as it
 * was: its places up to 12 sound on (from silence), the held notes in 13-16 go on as ghosts as at any smaller count
 * (pl_nv_apply), their tails ring out where they are. A job it started may
 * have left its engines' state half done: every note of it leaves its engine (the next note there starts it from zero)
 * and goes on as a ghost, held or let go (its voice holds what a return needs; a sampler's place and a CHIP's ends taken
 * from its engine as it stands, within the block), made after the count's ghosts, so the first back within their kind;
 * a TB-303's, and a note being cut, goes. RECORD LIVE's tap is told of each held note that loses its engine */
static PLAT_COLD __attribute__((noinline)) void pl_v2_lost(void)
{
    uint32_t i, n = 0;
    uint8_t gone[PL_V2];
    PL_GF(pl_gf_mk = pl_v2.started ? GM_C2_BEGUN : GM_C2_NEVER);   /* (the figures' why) */
    for (i = 0; i < pl_v2.n; i++) {
        pl_eng_t *eng = &pl_e[pl_v2.place[i]];
        pl_voice_t *v;
        if (eng->voice == PL_NO_VOICE)
            continue;
        v = &pl_v[eng->voice];
        if (!pl_v2.started) {
            v->g_last = 0;               /* (unheard this block: what follows fades from silence) */
            continue;
        }
        pl_tap_voice(v);
        eng->kind = 255;
        if (v->engine != EN_TB && !v->cut) {
            pl_gh_figures(v, eng);
            if (!v->held)                /* (a ghost let go: 10 s after its let-go at the latest) */
                v->t_end = pl_t_min(v->t_end, v->t_off + PL_GH_KEEP);
            if (!pl_t_due(v->t_end)) {
                gone[n++] = (uint8_t)(v - pl_v);
                pl_unbind(v);
                continue;
            }
        }
        pl_v_free(v);
    }
    pl_c2t = 0;
    pl_nv_apply(PL_VOICES_C1);
    for (i = 0; i < n; i++) {            /* (their engines' order, the lowest first) */
        pl_voice_t *v = &pl_v[gone[i]];
        if (pl_gh_room(pl_gh_rank(v), v->t_off))
            pl_gh_add(v);
        else
            pl_v_free(v);
    }
    PL_GF(pl_gf_mk = GM_TAKEN);
}

/* the limit in force this half: SETTINGS' VOICES, 16 counted as 12 while core 2 does not take the halves (c2) */
static void pl_nv_half(int c2)
{
    uint32_t n = pl_nv_set > PL_VOICES_C1 && !c2 && !PL_ONE_CORE_16 ? PL_VOICES_C1 : pl_nv_set;
    if (n != pl_nv)
        pl_nv_apply(n);
}

/* a voice's gain into the mix this block (Q12): its gain (a Juno-106's is in its engine: its LEVEL here) x its
 * track's level, DJ's stop, PLAYBACK's song volume; the keys' KEYS GAIN (on LOOPS the loop's LEVEL instead) and DUCK; 0
 * while cut, come back from a ghost a quarter more each block. The keys': their PAN set (FX MIXER's KEYS column; on
 * LOOPS the loop's) */
static int32_t pl_v_gain(pl_voice_t *v, uint32_t key, uint32_t k, uint32_t dry, int32_t sv, int32_t kg)
{
    int32_t g = v->engine == EN_JUNO ? (int32_t)(((int64_t)PL_ENG_Q12 * v->trim) >> 12) : v->gain;
    if (!key)
        g = (g * PL_CH(v->who).level) >> 12;
    if (!key && PL_DJ_ON)                /* (DJ: a stop's fall or spin-up) */
        g = (g * pl_dj.sgain[k]) >> 12;
    if (!key && !k && sv != 4096)        /* (PLAYBACK's song volume: not the keys') */
        g = (g * sv) >> 12;
    else if (key) {                      /* (SETTINGS' KEYS GAIN: the keys' alone; their PAN and, through the effects,
                                          * their DUCK: FX MIXER's KEYS column; on LOOPS a loop's LEVEL, PAN, DUCK) */
        if (PL_RARE(pl_klp_on))
            g = (g * (((int32_t)pl_klp[RM_LEVEL] * 2113666) >> 16)) >> 12;   /* (its LEVEL, as a track's: pl_levels) */
        else if (kg != 4096)
            g = (g * kg) >> 12;
        if (!dry && pl_kdk != 32768)
            g = (int32_t)(((int64_t)g * pl_kdk) >> 15);
        v->pan = PL_KMX[RM_PAN];
    }
    if (v->cut)
        g = 0;
    else if (v->back)
        g = (int32_t)((int64_t)g * (int32_t)(PL_BACK_N + 1u - v->back) / (int32_t)PL_BACK_N);
    return g;
}

/* a note's sends: its track's (who), or the keys' (FX MIXER's KEYS column; on LOOPS the loop's); none DRY. Their buses
 * (0-2) and amounts, how many */
static uint32_t pl_w_sends(uint32_t who, uint32_t key, uint32_t sends, uint32_t dry, uint8_t *sidx, int32_t *sa)
{
    uint32_t s, ns = 0;
    if (sends && !dry) {
        const uint8_t *mx = key ? PL_KMX : PL_CH(who).mix;
        for (s = 0; s < 3u; s++)
            if (mx[RM_CHORUS + s]) {
                sidx[ns] = (uint8_t)s;
                sa[ns++] = mx[RM_CHORUS + s];
            }
    }
    return ns;
}
#define pl_v_sends(v, key, sends, dry, sidx, sa) pl_w_sends((v)->who, key, sends, dry, sidx, sa)

/* core 2's voice i, place v: its mixing as core 1 would do it this block (pl_voices). 0 while its mute fades: not
 * handed over (core 1 renders and mixes it in its place) */
static int pl_v2_prep(uint32_t i, pl_voice_t *v, int32_t sv, int32_t kg)
{
    pl_v2mix_t *x = &pl_v2.mx[i];
    const pl_eng_t *eng = PL_E(v);
    uint32_t key = v->use == PV_KEY, k = key ? 0u : v->who >> 4 & 1u, kb = pl_d2 ? k : 0u;
    uint32_t sends = PL_DJ_ON ? pl_dj.strip[k].route : (uint32_t)fx_sends(), dry = key && pl_keys_dry && !pl_klp_on;
    int32_t m = !key && !v->lc && (PL_MCTX(k)->mute >> (v->who & 15u) & 1u) ? 0 : 4096;
    if (m != 4096 || v->m_last != 4096)
        return 0;
    x->g0 = v->g_last;
    x->g1 = pl_v_gain(v, key, k, dry, sv, kg);
    x->to = (uint8_t)(dry ? 2u : kb);
    x->pan = v->pan;
    x->jb = eng->kind == EN_JUNO ? (uint8_t)juno_chorus_mode(eng->u.ju.p) : 0u;
    x->ns = (uint8_t)pl_v_sends(v, key, sends, dry, x->sidx, x->sa);
    return 1;
}

/* a fade note's engine has a Juno-106 in it, or a new Juno-106 note's start waits for its fade (the block's noise is
 * made; a ghost's return waiting there starts in the next block) */
static PLAT_COLD int pl_fades_juno(void)
{
    uint32_t i;
    for (i = 0; i < pl_nfd; i++) {
        const pl_eng_t *eng = &pl_e[pl_fd[i].eng];
        if (eng->kind == EN_JUNO ||
            (eng->wait != PL_NO_VOICE && pl_v[eng->wait].engine == EN_JUNO && pl_v[eng->wait].gh == GH_WAIT))
            return 1;
    }
    return 0;
}
/* the block's fade notes, before core 2 is handed its voices: each taken note's last block in its engine, its gain going
 * down to 0 over it, into its mix by its fade note (its sends, its Juno-106 chorus bus; its mute as it fades; its peak
 * into its track's and the meters); the engine then cut (as a note taken from it leaves it), and the note whose start
 * waited for that fade started there from its voice (let go meanwhile: let go once started); or, for the held ghost
 * whose return took a release tail's engine, that engine left fresh (kind 255): its return begins there in the next
 * block (pl_returns, its checks made again then) */
static PLAT_COLD __attribute__((noinline)) void pl_fades(int tick)
{
    uint32_t n = pl_nfd, i, s2, c2;
    pl_nfd = 0;                          /* (a fade begun from here on is the next block's) */
    for (i = 0; i < n; i++) {
        const pl_fade_t *f = &pl_fd[i];
        uint32_t c = f->eng, who = f->who, key = f->fl & FD_KEY, k = key ? 0u : who >> 4 & 1u, kb = pl_d2 ? k : 0u;
        uint32_t sends = PL_DJ_ON ? pl_dj.strip[k].route : (uint32_t)fx_sends(), dry = key && pl_keys_dry && !pl_klp_on;
        int32_t *mix = dry ? pl_kmix : kb ? pl_mix1 : pl_mix, *send = kb ? pl_send1 : pl_send;
        int32_t m = !key && !(f->fl & FD_LC) && (PL_MCTX(k)->mute >> (who & 15u) & 1u) ? 0 : 4096;   /* (a note muted at
                                          * its last block's end has no fade: pl_give) */
        int32_t pk, *sb[3], sa[3];
        pl_eng_t *eng = &pl_e[c];
        uint32_t jm = eng->kind == EN_JUNO ? (uint32_t)juno_chorus_mode(eng->u.ju.p) : 0u;
        int32_t *bus = jm ? dry ? pl_kjbus[jm - 1u] : PL_JBUS(kb)[jm - 1u] : 0;
        uint8_t sidx[3];
        uint32_t ns = pl_w_sends(who, key, sends, dry, sidx, sa), en;
        uint32_t t0;
        for (s2 = 0; s2 < ns; s2++)
            sb[s2] = send + sidx[s2] * PL_BLOCK;
        memset(pl_vbuf, 0, sizeof pl_vbuf);
        plat_sound_at = (uint8_t)(PLAT_AT_VOICE + eng->kind);
        t0 = plat_us();
        en = eng->kind == EN_DX7 ? 0u : eng->kind == EN_JUNO ? 1u : eng->kind == EN_TB ? 2u : 3u;
        if (eng->kind == EN_DX7)
            dx7_render(&eng->u.dx, pl_vbuf);
        else if (eng->kind == EN_JUNO)
            juno_render(&eng->u.ju, pl_vbuf, tick);
        else if (eng->kind == EN_TB)
            tb_render(&eng->u.tb, pl_vbuf);
        else if (eng->kind == EN_CHIP)
            chip_render(&eng->u.ch, pl_vbuf);
        else
            samp_render(&eng->u.sm, pl_vbuf);
        t0 = plat_us() - t0;
        pl_eng_us[en] += t0;
        pl_eng_blocks[en]++;
        DBG_ADD_US(DS_DX7 + en, t0);
        DBG_BLOCK(en);
        plat_sound_at = PLAT_AT_VOICES;
        if (dry)                         /* (as pl_voices mixes a voice) */
            pl_hb[pl_slot].keys = 1;
        else
            pl_silent = 0;
        if (jm && dry) {
            pl_kchorus_tail[jm - 1u] = 512;
            pl_kjbus_used = 1;
        } else if (jm) {
            pl_chorus_tail[kb][jm - 1u] = 512;
            pl_jbus_used[kb] = 1;
        }
        if (m == 4096) {
            pk = pl_mix_voice(pl_vbuf, f->g0, 0, &pl_scope[c][pl_scope_w], mix, f->pan, bus, sb, sa, (int)ns);
        } else {                         /* (muted since its last block: the mute's ramp too) */
            pl_ramp(f->g0, 0);
            pk = pl_scope_peak(c);
            pl_ramp(4096, 0);
            if (jm)
                for (c2 = 0; c2 < PL_BLOCK; c2++)
                    bus[c2] += pl_vbuf[c2];
            else
                pl_pan_out(f->pan, mix);
            for (s2 = 0; s2 < ns; s2++)
                for (c2 = 0; c2 < PL_BLOCK; c2++)
                    sb[s2][c2] += (pl_vbuf[c2] * sa[s2]) >> 7;
        }
        if (!key && pk > PL_CH(who).peak)
            PL_CH(who).peak = pk;
        else if (key && pk > pl_kpeak)
            pl_kpeak = pk;
        if (!key && who < 2u * PL_TRACKS && (uint32_t)pk > pl_tpeak[who])
            pl_tpeak[who] = (uint16_t)pk;
        pl_e_cut(eng);                   /* (faded out: the engine as its note leaves it, for the next) */
        eng->fade = PL_NO_FADE;
        if (eng->wait != PL_NO_VOICE) {  /* (the note that waited for it, from its voice: a new note's start; or a ghost
                                          * whose return begins there in the next block, pl_returns, from zero) */
            pl_voice_t *v = &pl_v[eng->wait];
            if (v->gh == GH_BACK) {
                eng->kind = 255;
            } else {
                eng->wait = PL_NO_VOICE;
                v->gh = GH_NO;
                if (pl_start_from(v, c) && !v->held)
                    pl_e_off(eng);
            }
        }
    }
}

/* note v, a mute's (pl_v_muted), its block rendered in the voices pass with its mute's ramp: it leaves its engine, cut,
 * and goes on as a ghost, held or let go (10 s after its let-go at the latest), its figures from its engine as its
 * block left it, so at the next block's start; one whose end falls by then goes, and so does one let go whose last
 * block peaked under hearing (PL_QUIET, measured before the mute: the quiet rule would free it); the list full, as its
 * drop says (pl_gh_room). Ghosts a mute makes at once are made in their engines' order, as the pass walks them. RECORD
 * LIVE's tap is told nothing: the mute itself is written.
 * The block clock reads the next block (pl_blk + 1) while it works, so its figures (pl_gh_figures) and its end are that
 * block's (passing the block to them instead cost more code). Nothing called here may take pl_blk as "now" for
 * anything else: a sampler ghost's place walked to now (pl_gh_walk) would find itself a block ahead of the clock (the
 * host tests' POOL_CHECK stops on it), and a figure or a stamp of when something happened would be a block late */
static PLAT_COLD void pl_mute_ghost(pl_voice_t *v)
{
    pl_eng_t *eng = PL_E(v);
    pl_blk++;
    pl_gh_figures(v, eng);
    if (!v->held)
        v->t_end = pl_t_min(v->t_end, v->t_off + PL_GH_KEEP);
    pl_e_cut(eng);
    pl_unbind(v);
    PL_GF(pl_gf_mk = GM_MUTED);          /* (the figures' why) */
    if (!pl_t_due(v->t_end) && (v->held || v->peak >= PL_QUIET) && pl_gh_room(pl_gh_rank(v), v->t_off))
        pl_gh_add(v);
    else
        pl_v_free(v);
    PL_GF(pl_gf_mk = GM_TAKEN);
    pl_blk--;
}

#ifdef PTFM_DEBUG
/* (the figures: the GHOSTS stage, the voices pass's ghost work: the ends' walk, the returns' walk from t, one that spent
 * nothing apart; a note's first block back rendered in us, engine kind k) */
static PLAT_DBG void pl_gf_ends(uint32_t t)
{
    t = plat_us() - t;
    dbg_gh_half += t;
    pl_gf.ends_n++;
    pl_gf.ends_us += t;
}
static PLAT_DBG void pl_gf_walk(uint32_t t)
{
    t = plat_us() - t;
    dbg_gh_half += t;
    if (pl_gf_spent <= 0) {
        pl_gf.idle_n++;
        pl_gf.idle_us += t;
        pl_gf.idle_in = (uint16_t)(pl_gf.idle_in + pl_gf_ins);
    }
    pl_gf_ins = 0;
}
static PLAT_DBG void pl_gf_first(uint32_t k, uint32_t us)
{
    if (k == EN_TB)
        return;
    pl_gf.first_n[PL_GF_E(k)]++;
    pl_gf.first_us[PL_GF_E(k)] += us;
}
#endif

/* every voice that sounds, into its replay's mix and sends (the keys' into the song's), engine by engine; the places
 * from the block's split on through the voice job when core 2 takes the half (pl_split); a note a mute silences goes on
 * as a ghost after its block (pl_mute_ghost) */
static void pl_voices(void)
{
    uint32_t c, c2, i, voices = 0, v2 = 0, v2i = 0, split;
    int tick;
    pl_tick_acc += juno_tick_q16;
    tick = pl_tick_acc >= 65536u;
    if (tick)
        pl_tick_acc -= 65536u;
    for (c = 0; c < 2u * PL_NCH; c++)
        PL_CH(c).live = 0;
    {                                    /* the noise generator, shared: run while a Juno-106 voice is there, else it
                                          * rests (a later note hears another stretch of the same noise; built with
                                          * PL_NOISE_ALWAYS it runs every block, as before, for comparing renders) */
        int juno = PL_NOISE_ALWAYS;
        if (PL_RARE(pl_gh_soon != PL_NEVER) && pl_t_due(pl_gh_soon)) {
            PL_GF_T(te);
            pl_gh_ends();                /* (ghosts ended by themselves or let go 10 s ago: gone) */
            PL_GFC(pl_gf_ends(te));       /* (the debug build: the GHOSTS stage) */
        }
        if (PL_RARE(pl_gn) && !pl_hush) {   /* (ghosts back into free engines of the count: a Juno-106 among them too; none
                                          * while the half is heavy, pl_heavy: the walk waits for the next block) */
            plat_sound_at = PLAT_AT_GHOSTS;
            PL_GF_T(tr);
            if (!pl_heavy())
                pl_returns();
            else                         /* (the debug build: a walk spending nothing, the guard's) */
                PL_GFC(pl_gf_spent = 0, pl_gf.held++);
            PL_GFC(pl_gf_walk(tr), pl_gf_could());   /* (the debug build: the stage, then (in no stage) the waits) */
            plat_sound_at = PLAT_AT_VOICES;
        }
#ifdef PTFM_DEBUG
        else if (pl_gn)                  /* (CUT held: no ghost may begin, every wait starts again after it) */
            pl_gf_vcan = 0;
#endif
        for (c = 0; c < PL_NE && !juno; c++)   /* (an engine's voice is in use) */
            juno = pl_e[c].kind == EN_JUNO && pl_e[c].voice != PL_NO_VOICE;
        if (PL_RARE(pl_nfd) && !juno)    /* (a fade's, or a start waiting for one) */
            juno = pl_fades_juno();
        if (juno)
            juno_block(tick);
    }
    pl_silent = 1;
    if (PL_RARE(pl_nfd))                 /* the notes taken: their last blocks, then the notes that took their engines */
        pl_fades(tick);
    /* PLAYBACK's song volume (pl_sv_*): the song's voices alone, while that song is what plays (4096: none) */
    int32_t sv = pl_what == PL_SONG && !PL_DJ_ON && pl_sv_db ? (pl_sv_db <= -25 ? 0 : PL_VOL_Q12[pl_sv_db + 24]) : 4096;
    int32_t kg = PL_VOL_Q12[pl_kg_db + 24];   /* (KEYS GAIN on the keys' voices; 4096: none) */
    split = pl_split();                  /* the block's split: the places from it on that sound, core 2's job, handed over
                                          * before core 1 renders its own (the ones the loop below would render) */
    if (split < pl_nv) {
        pl_v2.n = 0;
        for (c = split; c < pl_nv; c++) {
            uint32_t k = pl_e[c].voice;  /* (engine c's) */
            if (k != PL_NO_VOICE && pl_e_sounds(&pl_e[c]) && pl_v2_prep(pl_v2.n, &pl_v[k], sv, kg))
                pl_v2.place[pl_v2.n++] = (uint8_t)c;
        }
        if (pl_v2.n) {
            pl_v2.tick = (uint8_t)tick;
            pl_v2.started = pl_v2.done = 0;
            memset(pl_v2.used, 0, sizeof pl_v2.used);
            plat_c2_post(pl_v2_job, PLAT_C2_VOICE_JOB);
            v2 = 1;
#ifdef PTFM_DEBUG
            pl_v2_jobs++;
            pl_v2_vsum += pl_v2.n;
            if (pl_v2.n > pl_v2_most)
                pl_v2_most = pl_v2.n;
#endif
        }
    }
#ifdef PTFM_DEBUG
    if (pl_c2t) {                        /* (where the split stood) */
        pl_v2_ksum += split;
        pl_v2_kn++;
        if (split < pl_v2_klow)
            pl_v2_klow = (uint8_t)split;
    }
#endif
    for (c = 0; c < PL_NE; c++) {
        pl_eng_t *eng = &pl_e[c];
        pl_voice_t *v;
        if (PL_RARE(c == split && v2)) { /* core 2's voices next: their job done first; the margin moved by whether
                                          * core 1 had to wait for it */
            DBG_T(tw);
            int waited = plat_c2_wait();
            int32_t m = pl_c2m + (waited ? PL_C2M_STEP : -PL_C2M_STEP);
            pl_c2m = (int16_t)(m < PL_C2M_LOW ? PL_C2M_LOW : m > PL_C2M_HIGH ? PL_C2M_HIGH : m);
#ifdef PTFM_DEBUG
            tw = plat_us() - tw;
            pl_v2_wait_sum += tw;
            if (tw > pl_v2_wait_max)
                pl_v2_wait_max = tw;
            pl_v2_waited += (uint32_t)(waited != 0);
            for (i = 0; pl_v2.done && i < pl_v2.n; i++)
                pl_v2_us += pl_v2.us[i] + pl_v2.mus[i];
#endif
            if (PL_RARE(!pl_v2.done)) {  /* (a fallback: this block's unheard, v2 2 skips them) */
                pl_v2_lost();
                v2 = 2;
            } else {                     /* (its mixes into core 1's) */
                DBG_T(ta);
                pl_v2_add();
                DBG_ADD(DS_MIX, ta);
            }
        }
        if (PL_RARE(v2 == 2u && v2i < pl_v2.n && pl_v2.place[v2i] == c)) {
            v2i++;                       /* (unheard this block: pl_v2_lost) */
            continue;
        }
        if (eng->voice == PL_NO_VOICE)   /* (a free engine: a voice in it is in use) */
            continue;
        v = &pl_v[eng->voice];
        uint32_t key = v->use == PV_KEY, k = key ? 0u : v->who >> 4 & 1u, kb = pl_d2 ? k : 0u;   /* (kb: its bus) */
        uint32_t sends = PL_DJ_ON ? pl_dj.strip[k].route : (uint32_t)fx_sends(), dry = key && pl_keys_dry && !pl_klp_on;   /* (on
                                          * LOOPS never DRY: a loop's mix) */
        int32_t *mix = dry ? pl_kmix : kb ? pl_mix1 : pl_mix, *send = kb ? pl_send1 : pl_send;
        int32_t g;
        int jv = PL_RARE(v2 == 1u && v2i < pl_v2.n && pl_v2.place[v2i] == c);   /* (core 2 rendered and mixed it: the
                                          * job's) */
        const pl_v2mix_t *jx = jv ? &pl_v2.mx[v2i] : 0;
        if (!jv && !pl_e_sounds(eng)) {  /* it has ended (the job's: it sounded when handed over, as the render it
                                          * made, which may have ended it, was made) */
            pl_v_free(v);
            continue;
        }
        if (dry)                         /* (it goes into the keys' mix: the effects may rest) */
            pl_hb[pl_slot].keys = 1;
        else
            pl_silent = 0;               /* (it goes into the mix, the sends or the buses) */
        if (jv) {
            uint32_t en = eng->kind == EN_DX7 ? 0u : eng->kind == EN_JUNO ? 1u : eng->kind == EN_TB ? 2u : 3u;
            pl_eng_us[en] += pl_v2.us[v2i];
            pl_eng_blocks[en]++;
            DBG_BLOCK(en);
#ifdef PTFM_DEBUG
            PL_GFC(if (PL_RARE(v->back == PL_BACK_N)) pl_gf_first(eng->kind, pl_v2.us[v2i]));   /* (its first block back: a
                                          * sampler's seek in it) */
#endif
            v2i++;
        } else {
            memset(pl_vbuf, 0, sizeof pl_vbuf);
            plat_sound_at = (uint8_t)(PLAT_AT_VOICE + eng->kind);
            uint32_t t0 = plat_us(), en = eng->kind == EN_DX7 ? 0u : eng->kind == EN_JUNO ? 1u : eng->kind == EN_TB ? 2u : 3u;
            if (eng->kind == EN_DX7)                     /* (CHIP's time counted with the samples': en 3) */
                dx7_render(&eng->u.dx, pl_vbuf);
            else if (eng->kind == EN_JUNO)
                juno_render(&eng->u.ju, pl_vbuf, tick);
            else if (eng->kind == EN_TB)
                tb_render(&eng->u.tb, pl_vbuf);
            else if (eng->kind == EN_CHIP)
                chip_render(&eng->u.ch, pl_vbuf);
            else
                samp_render(&eng->u.sm, pl_vbuf);
            t0 = plat_us() - t0;
            pl_eng_us[en] += t0;
            pl_eng_blocks[en]++;
            DBG_ADD_US(DS_DX7 + en, t0);
            DBG_BLOCK(en);
#ifdef PTFM_DEBUG
            PL_GFC(if (PL_RARE(v->back == PL_BACK_N)) pl_gf_first(eng->kind, t0));   /* (its first block back: a sampler's
                                          * seek in it) */
#endif
            plat_sound_at = PLAT_AT_VOICES;
        }
        DBG_T(tm);                       /* (the debug build: its mixing in, to its peaks) */
        g = jx ? jx->g1 : pl_v_gain(v, key, k, dry, sv, kg);   /* (core 2's: its gain as handed over) */
        {
            int32_t m = !key && !v->lc && (PL_MCTX(k)->mute >> (v->who & 15u) & 1u) ? 0 : 4096;   /* (the stage's
                                          * column: never muted) */
            uint32_t jm = eng->kind == EN_JUNO ? (uint32_t)juno_chorus_mode(eng->u.ju.p) : 0u;   /* (its chorus bus) */
            int32_t *bus = jm ? dry ? pl_kjbus[jm - 1u] : PL_JBUS(kb)[jm - 1u] : 0;   /* (DRY keys: their own) */
            int32_t *sb[3], sa[3];
            uint8_t sidx[3];
            uint32_t ns = jx ? 0u : pl_v_sends(v, key, sends, dry, sidx, sa);
            for (c2 = 0; c2 < ns; c2++)
                sb[c2] = send + sidx[c2] * PL_BLOCK;
            if (jm && dry) {
                pl_kchorus_tail[jm - 1u] = 512;
                pl_kjbus_used = 1;
            } else if (jm) {
                pl_chorus_tail[kb][jm - 1u] = 512;
                pl_jbus_used[kb] = 1;
            }
            if (jx) {                    /* (core 2 mixed it: its peak) */
                v->peak = jx->peak;
                v->g_last = g;
            } else if (m == 4096 && v->m_last == 4096) {   /* (no mute fading: all in one pass) */
                v->peak = (int16_t)pl_mix_voice(pl_vbuf, v->g_last, g, &pl_scope[c][pl_scope_w], mix, v->pan, bus,
                                                sb, sa, (int)ns);
                v->g_last = g;
            } else {
                pl_ramp(v->g_last, g);
                v->g_last = g;
                pl_v_scope(v);           /* (before the mute: its scope, its peak, so its life and DUCK are as heard) */
                pl_ramp(v->m_last, m);
                v->m_last = m;
                if (jm)
                    for (i = 0; i < PL_BLOCK; i++)
                        bus[i] += pl_vbuf[i];
                else
                    pl_pan_out(v->pan, mix);
                for (c2 = 0; c2 < (uint32_t)ns; c2++)
                    for (i = 0; i < PL_BLOCK; i++)
                        sb[c2][i] += (pl_vbuf[i] * sa[c2]) >> 7;
            }
        }
        if (!key && v->peak > PL_CH(v->who).peak)
            PL_CH(v->who).peak = v->peak;
        else if (key && v->peak > pl_kpeak)
            pl_kpeak = v->peak;
        if (!key && v->who < 2u * PL_TRACKS && (uint16_t)v->peak > pl_tpeak[v->who])
            pl_tpeak[v->who] = (uint16_t)v->peak;
        DBG_ADD(DS_MIX, tm);
        if (v->cut) {                    /* (NOTE CUT: faded out) */
            pl_v_cut(v);
            continue;
        }
        if (v->back)
            v->back--;
        v->quiet = (uint8_t)(!v->held && v->peak < PL_QUIET ? v->quiet + 1u : 0u);
        if (v->quiet >= PL_QUIET_N) {    /* (a released note under hearing: it has ended) */
            PL_GF(if ((uint16_t)(pl_blk - pl_gf_vt[v - pl_v]) <= PL_QUIET_N)   /* (the figures: come back let go, under */
                      pl_gf.back_quiet++);   /* hearing at once) */
            pl_v_cut(v);
            continue;
        }
        if (!key)
            PL_CH(v->who).live = 1;
        voices++;
        if (PL_RARE(!v->m_last) && v->engine != EN_TB && pl_v_muted(v))   /* (muted, its mute's ramp made: a ghost
                                          * from the next block; DUCK's source's, a TB-303's keep their engines) */
            pl_mute_ghost(v);
    }
    pl_scope_w = (pl_scope_w + PL_BLOCK) % PL_SCOPE;
    DBG_T(tj);
    if (pl_juno_buses(0, pl_mix))
        pl_silent = 0;
    if (pl_d2 && pl_juno_buses(1, pl_mix1))
        pl_silent = 0;
    if ((pl_kchorus_tail[0] || pl_kchorus_tail[1] || pl_kjbus_used) &&   /* (the keys heard DRY: their own chorus) */
        pl_buses(pl_kchorus, pl_kchorus_tail, pl_kjbus, &pl_kjbus_used, pl_kmix))
        pl_hb[pl_slot].keys = 1;
    DBG_ADD(DS_JCHORUS, tj);
    pl_voices_now = (uint8_t)voices;
    if (voices > pl_voices_max)
        pl_voices_max = (uint8_t)voices;
    if (voices > pl_vw_cur)
        pl_vw_cur = (uint8_t)voices;
    pl_age_seen = pl_age;
    pl_blk++;                            /* (the block made: the block clock on, as pl_tick_acc above) */
}

/* the note whose key lights with voice v (pl_voice_info_t.key): a key's voice its key's (who: a FUSION's layers too); on
 * LOOPS a voice of a key's lane (the stage's keys, the stage-off keys) the lane's note now, while it is that note's (a
 * glide or a legato has moved it on already; an earlier note's tail lights nothing); 0 none */
static PLAT_COLD uint32_t pl_v_key(const pl_voice_t *v)
{
    const pl_ln_t *ln;
    if (v->use == PV_KEY)
        return v->who;
    if (v->use != PV_SONG || (v->lc != PL_LC_SKEYS && v->lc < PL_LC_OKEYS))
        return 0;
    ln = &pl_ln[v->lc == PL_LC_SKEYS ? PL_LPT + (v->gen & 3u) : PL_LPO + (uint32_t)(v->lc - PL_LC_OKEYS)];
    return v->gen == ln->gen ? (uint32_t)((int32_t)ln->vnote + ln->bend_to / 64) : 0u;
}

static void pl_snapshot(void)            /* what the screens read */
{
    uint32_t t, i;
    struct ibxm_fm1_state st;
    pl_snap_seq++;
    PL_BARRIER();
    pl_snap.what = pl_what;
    pl_snap.lcue = pl_lcue;
    pl_snap.lp_pass = pl_lp_pass;
    pl_snap.lp_jumps = pl_lpj.n;
    pl_snap.lp_land_row = pl_lpj.lrow;
    pl_snap.lp_bar_wait = pl_lpm.bar;
    pl_snap.lp_alone = pl_lpv.alone;
    pl_snap.lp_rest = pl_lpr.on;
    pl_snap.lp_rest_row = pl_lpr.kr;
    pl_snap.lp_sw = pl_lpr.n;
    pl_snap.lp_sw_row = pl_lpr.row;
    pl_snap.lp_sw_rows = pl_lpr.rows;
    pl_snap.lp_ticks = pl_lpt;
    pl_snap.lp_t0 = pl_lpt0;
    pl_snap.count_beats = pl_cnt.on ? pl_cnt.beats : 0u;
    pl_snap.count_beat = pl_cnt.beat;
    pl_snap.playing = (pl_state == PS_PLAY || (pl_state == PS_CHASE && !pl_step_after) || pl_state == PS_BUILD) &&
                      !pl_lpv.alone;    /* (the preview alone: the loops are paused) */
    pl_snap.stepping = pl_state == PS_STEP || (pl_state == PS_CHASE && pl_step_after);
    pl_snap.arp_on = pl_arp.on;
    pl_snap.arp_notes = pl_arp.n;
    pl_snap.ended = pl_ended;
    pl_snap.song = pl_song;
    pl_snap.voices = pl_voices_now;
    pl_snap.voices_max = pl_voices_max;
    pl_snap.voices_short = pl_vw_short;
    pl_snap.voices_long = pl_vw_long;
    pl_snap.tempo_share = pl_ps_share;
    pl_snap.vol_db = pl_sv_db;
    pl_snap.end_mode = pl_end_mode;
    pl_snap.end_next = pl_end_next;
    pl_snap.ed_what = pl_ed_what;
    pl_snap.ed_key = pl_ed_key;
    pl_snap.voice_count = pl_nv;
    pl_snap.steals = pl_steals;
    for (i = 0, pl_snap.ghosts = 0; i < pl_gn; i++)   /* (the held ghosts) */
        pl_snap.ghosts += pl_v[pl_gl[i]].held;
    pl_snap.hushed = pl_hush;
    pl_snap.muted = pl_mute;
    pl_snap.speed = (uint8_t)pl_speed;
    pl_snap.bpm10 = pl_bpm10();
    if (pl_ext_bpm10)
        pl_snap.bpm10 = pl_ext_bpm10;    /* (SYNC EXTERNAL: the clock's) */
    if (pl_rp && (pl_state == PS_PLAY || pl_state == PS_STEP)) {
        replay_fm1_state(pl_rp, &st);
        pl_snap.pos = (uint8_t)st.seq_pos;
        pl_snap.row = (uint8_t)st.row;
        pl_snap.tick = (uint8_t)(pl_speed - (uint32_t)st.tick);
    } else {
        pl_snap.pos = pl_state == PS_CHASE || pl_state == PS_BUILD ? pl_go_pos : pl_kept_pos;
        pl_snap.row = pl_state == PS_CHASE || pl_state == PS_BUILD ? pl_go_row : pl_kept_row;
        pl_snap.tick = 0;
    }
    pl_snap.pat = pl_len ? pl_order[pl_snap.pos < pl_len ? pl_snap.pos : 0] : 0;
    pl_snap.rows = pl_rp ? (uint8_t)(pl_mod->patterns[pl_snap.pat].num_rows - 1) : 63;
    pl_snap.ntrk = pl_rp ? (uint8_t)pl_mod->num_channels : 0;
    pl_snap.rows_played = pl_rows_seen;
    pl_snap.halves = pl_halves;
    for (t = 0; t < PL_TRACKS; t++) {
        pl_snap.track[t].note = pl_ch[t].note ? pl_ch[t].note : PL_NO_NOTE;
        pl_snap.track[t].inst = pl_ch[t].ins;
        pl_snap.track[t].vol = (uint8_t)(pl_ch[t].vol * 127 / 64);
        pl_snap.track[t].sounding = pl_ch[t].live;
    }
    for (i = 0; i < PL_NE; i++) {        /* (each engine, the note sounding in it: a ghost is not heard, so not here) */
        const pl_eng_t *eng = &pl_e[i];
        const pl_voice_t *v = eng->voice != PL_NO_VOICE ? &pl_v[eng->voice] : 0;
        pl_voice_info_t *o = &pl_vsnap[i];
        if (!v) {
            memset(o, 0, sizeof *o);
            o->pos = -1;
            continue;
        }
        o->on = 1;
        o->engine = v->engine == EN_DX7 ? PL_ENG_DX7 : v->engine == EN_JUNO ? PL_ENG_JUNO
                  : v->engine == EN_TB ? PL_ENG_TB303 : v->engine == EN_CHIP ? PL_ENG_CHIP : PL_ENG_SAMPLER;
        o->track = v->use == PV_KEY ? 0xFFu : v->who;
        o->note = v->note;
        o->inst = v->inst;
        o->level = (uint8_t)(v->peak >> 7);
        o->key = (uint8_t)pl_v_key(v);
        o->pos = v->engine == EN_SAMP ? eng->u.sm.pos : -1;
    }
    {                                    /* DJ: the decks, the LFOs */
        pl_ctx_t *was = pl_cur;
        uint32_t k;
        static const pl_dloop_t NO_LOOP;
        static const pl_stop_t NO_STOP;
        for (k = 0; k < 2u; k++) {
            pl_ctx_t *c = &pl_ctxs[k];
            const pl_dloop_t *lp = pl_d2 ? &pl_dj.loop[k] : &NO_LOOP;
            const pl_stop_t *sp = pl_d2 ? &pl_dj.stop[k] : &NO_STOP;
            pl_use(k);
            pl_snap.deck[k].song = pl_song;
            pl_snap.deck[k].playing = (uint8_t)(pl_deck_runs(k) || (c->state == PS_BUILD && !c->arm && !c->step_after));
            pl_snap.deck[k].armed = (uint8_t)(c->state == PS_ARMED || ((c->state == PS_CHASE || c->state == PS_BUILD) &&
                                                                       c->arm));
            pl_snap.deck[k].ended = pl_ended;
            if (pl_rp && (pl_state == PS_PLAY || pl_state == PS_STEP || pl_state == PS_HELD)) {
                replay_fm1_state(pl_rp, &st);
                pl_snap.deck[k].pos = (uint8_t)st.seq_pos;
                pl_snap.deck[k].row = (uint8_t)st.row;
                pl_snap.deck[k].tick = (uint8_t)(pl_speed - (uint32_t)st.tick);
            } else {
                int go = pl_state == PS_CHASE || pl_state == PS_ARMED || pl_state == PS_BUILD;
                pl_snap.deck[k].pos = go ? pl_go_pos : pl_kept_pos;
                pl_snap.deck[k].row = go ? pl_go_row : pl_kept_row;
                pl_snap.deck[k].tick = 0;
            }
            pl_snap.deck[k].pat = pl_len ? pl_order[pl_snap.deck[k].pos < pl_len ? pl_snap.deck[k].pos : 0] : 0;
            pl_snap.deck[k].rows = pl_rp ? (uint8_t)(pl_mod->patterns[pl_snap.deck[k].pat].num_rows - 1) : 63;
            pl_snap.deck[k].speed = (uint8_t)pl_speed;
            pl_snap.deck[k].bpm10 = pl_bpm10();
            pl_snap.deck[k].rows_played = pl_rows_seen;
            pl_snap.deck[k].stop = sp->kind;
            pl_snap.deck[k].stopped = sp->stood;
            pl_snap.deck[k].loop = lp->kind;
            pl_snap.deck[k].loop_pos = lp->pos;
            pl_snap.deck[k].loop_row = lp->row;
            pl_snap.deck[k].loop_rows = lp->rows;
            pl_snap.deck[k].roll = lp->roll;
            if (pl_d2) {
                pl_snap.deck[k].land = (uint8_t)(pl_dj.ld_on[k] | (pl_dj.jp_kind[k] & 3u) << 1);
                pl_snap.deck[k].loads = pl_dj.loads[k];
                pl_snap.deck[k].jumps = pl_dj.jumps[k];
            } else
                pl_snap.deck[k].land = pl_snap.deck[k].loads = pl_snap.deck[k].jumps = 0;
        }
        pl_use(was != &pl_ctxs[0]);
        pl_snap.lfo_xf8 = (int16_t)(PL_DJ_ON ? pl_dj.xf8 : (int32_t)pl_djm.xf << 8);
        pl_snap.lfo_live = 0;
        pl_snap.lfo_mix = -1;
        for (k = 0; k < 2u; k++)
            pl_snap.lfo_filt8[k] = pl_snap.lfo_prev8[k] = 0;
        if (pl_d2) {
            for (k = 0; k < 2u; k++) {
                pl_snap.lfo_filt8[k] = (int16_t)pl_dj.cut8[k];
                pl_snap.lfo_prev8[k] = (int16_t)pl_dj.prev8[k];
            }
            for (k = 0; k < PL_NLFO; k++)
                pl_snap.lfo_live |= (uint8_t)(pl_dj.lfo[k].live << k);
            pl_snap.lfo_mix = (int16_t)(pl_dj.mix8 < 0 ? -1 : (pl_dj.mix8 + 128) >> 8);
        }
        if (PL_DJ_ON)
            pl_snap.playing = (uint8_t)(pl_snap.deck[0].playing || pl_snap.deck[1].playing);
        pl_snap.dj_mem = pl_d2 != 0;
        pl_snap.dj_swaps = pl_dj_gen;
    }
    PL_BARRIER();
    pl_snap_seq++;
}

PLAT_COLD void player_state(player_state_t *s, int reset_max)
{
    uint32_t q, tries;
    for (tries = 0; tries < 8u; tries++) {   /* (a copy the audio context did not write into meanwhile) */
        q = pl_snap_seq;
        PL_BARRIER();
        memcpy(s, &pl_snap, sizeof *s);
        PL_BARRIER();
        if (!(q & 1u) && pl_snap_seq == q)
            break;
    }
    if (reset_max)
        pl_voices_max = 0;               /* (a byte: the audio context's next snapshot carries it) */
}

PLAT_COLD int player_voices_now(pl_voice_info_t *v, int max)
{
    uint32_t q, tries;
    int n = max < (int)PL_NE ? max : (int)PL_NE;
    for (tries = 0; tries < 8u; tries++) {
        q = pl_snap_seq;
        PL_BARRIER();
        memcpy(v, pl_vsnap, (uint32_t)n * sizeof *v);
        PL_BARRIER();
        if (!(q & 1u) && pl_snap_seq == q)
            break;
    }
    return n;
}

int32_t player_gain_of(int note)      /* (the host tests: the gain of the held voice sounding that note, -1 none) */
{
    uint32_t i;
    for (i = 0; i < PL_NV; i++)
        if (pl_v[i].use != PV_FREE && pl_v[i].held && pl_v[i].note == note)
            return pl_v[i].gain;
    return -1;
}
int player_scope(int voice, int16_t *dst, int n)   /* (engine `voice`'s scope row) */
{
    uint32_t w = pl_scope_w, i;
    if (voice < 0 || voice >= (int)PL_NE || n < 1)
        return 0;
    n = n > (int)PL_SCOPE ? (int)PL_SCOPE : n;
    for (i = 0; i < (uint32_t)n; i++)
        dst[i] = pl_scope[voice][(w + PL_SCOPE - (uint32_t)n + i) % PL_SCOPE];
    return n;
}

PLAT_COLD void player_init(void)
{
    uint32_t c;
    dx7_init();
    juno_init();
    fx_init();
    for (c = 0; c < PL_NV; c++) {        /* (every voice free, in no engine) */
        pl_v[c].use = PV_FREE;
        pl_v[c].engine = 255;            /* (no note yet) */
        pl_v[c].place = PL_NO_ENG;
        pl_v[c].gh = GH_NO;
    }
    for (c = 0; c < PL_NE; c++) {
        pl_e[c].kind = 255;              /* (none yet: the first note zeroes its state) */
        pl_e[c].voice = PL_NO_VOICE;
        pl_e[c].fade = PL_NO_FADE;
        pl_e[c].wait = PL_NO_VOICE;
    }
    pl_gn = pl_nfd = 0;
    pl_gh_soon = PL_NEVER;
    pl_ctx_init(0);
    pl_ctx_init(1);
    pl_ctxs[1].song = 0xFF;              /* (the second replay: no song till a deck has one) */
    pl_cur = &pl_ctxs[0];
    for (c = 0; c < PL_NCH; c++)
        pl_chs[c].voice = -1;
    for (c = 0; c < PL_NLN; c++)         /* (LOOPS' lanes: each its gen's low bits, the preview's and the stage's with 4) */
        pl_ln[c].gen = (uint8_t)((c & 3u) | (c >= 4u * PL_LPV ? 4u : 0u));
    pl_lp_rest();
    pl_lpn = 0;
    pl_lp_last = -1;
    memset(&pl_lpm, 0, sizeof pl_lpm);
    memset(&pl_lpv, 0, sizeof pl_lpv);
    memset(&pl_lps, 0, sizeof pl_lps);   /* (the stage: none told yet, POLY, no loop silent) */
    pl_lps.silent = pl_lps.at = 0xFF;
    pl_lps.from = -1;
    pl_lps_keep = 0;
    memset(&pl_lph, 0, sizeof pl_lph);
    memset(pl_lph.row, 0xFF, sizeof pl_lph.row);
    memset(&pl_lpj, 0, sizeof pl_lpj);
    for (c = 0; c < PL_SF; c++)
        pl_sf[c].lane = 0xFF;
    pl_carts_forget();
    pl_sd_ok = !rec_song(0, &pl_sd);
    pl_snapshot();
    store_set_watch(player_store_watch);
}

/* An edit wrote, moved or dropped a piece of what the store holds (store_set_watch: the main loop, the audio context
 * held off): what plays hears it from its next row or note (specs/files/ram.md#editing-and-saving). A pattern read
 * from the store has its tracks' places put on their streams as they are now, the row each is on kept; a FUSION
 * layout read again; a cartridge's layout read again at its next note; a song's record read again. */
PLAT_COLD void player_store_watch(uint8_t kind, uint8_t num, uint16_t id)
{
    uint32_t k, t;
    if (kind == REC_PATTERN) {
        for (k = 0; k < 2u; k++) {
            pl_ctx_t *c = &pl_ctxs[k];
            rec_pat_t np;
            if (c->src || c->gp_num != (int32_t)num)
                continue;
            if (rec_pattern(num, &np)) { /* (gone: asked again at the next row) */
                c->gp_num = -1;
                continue;
            }
            for (t = 0; t < PL_NCH; t++)
                if (id >= 16u || t == id)
                    rec_cur_reseat(&c->gp_cur[t], t < np.ntrk ? np.trk[t] : 0, t < np.ntrk ? np.trk_end[t] : 0);
            *c->gp = np;
        }
        for (t = 0; t < 2u; t++)
            if (pl_fpat[t].num == (int16_t)num)
                pl_fpat[t].num = -1;
    } else if (kind >= REC_DX7 && kind <= REC_CART_LAST) {
        for (k = 0; k < PL_NCART; k++)
            if (pl_carts[k].valid && pl_carts[k].num == num)
                pl_carts[k].valid = 0;
    } else if (kind == REC_SONG) {
        for (k = 0; k < 2u; k++) {
            pl_ctx_t *c = &pl_ctxs[k];
            if (!c->src && c->song == num && c->sd_ok)
                c->sd_ok = !rec_song(num, &c->sd);
        }
    } else if (kind == REC_LOOPS && PL_LANES_SRC(&pl_ctxs[1])) {
        pl_lp_watch(id);                 /* (LOOPS' lanes: what changed read again, each cursor on its row) */
    } else if (kind == STORE_STAGE) {
        pl_lps_load(1);                  /* (LOOPS' stage: its cursor onto it on its row; dropped: its lanes at rest) */
    }
}

/* the mix out, under a soft ceiling: straight up to 0.8 of full scale, then a tanh curve into the last 0.2
 * (the playground's output), so nothing past full scale is cut off hard */
static PLAT_C2 int16_t pl_ceiling(int32_t s)
{
    int32_t a = s < 0 ? -s : s;
    if (a > 26214) {
        int32_t u = (a - 26214) * 5, t;  /* (in units of 0.2 of full scale, Q15) */
        if (u >= 65536)
            t = FX_TANH_Q15[256];
        else
            t = FX_TANH_Q15[u >> 8] + (((FX_TANH_Q15[(u >> 8) + 1] - FX_TANH_Q15[u >> 8]) * (u & 255)) >> 8);
        a = 26214 + ((t * 6553) >> 15);
        a = a > 32767 ? 32767 : a;
    }
    return (int16_t)(s < 0 ? -a : a);
}

static void pl_dj_take(void)             /* the mailbox: DJ's mix as the main loop last wrote it, whole */
{
    uint32_t q = pl_djm_seq;
    player_dj_t m;
    if (q == pl_djm_seen || (q & 1u))
        return;
    PL_BARRIER();
    m = pl_djm_in;
    PL_BARRIER();
    if (pl_djm_seq != q)
        return;                          /* (written meanwhile: the next half) */
    if ((m.swaps ^ pl_dj_gen) & 1u)      /* (set for the sides after a SWAP not made here yet, or before one made:
                                          * for the decks as they are) */
        pl_djm_mirror(&m);
    pl_djm = m;
    pl_djm_seen = q;
    if (PL_RARE(pl_d2)) {                /* (a LOAD landed at KEY 0: so till the main loop's mix says so too) */
        if (!m.key[0])
            pl_dj.key0[0] = 0;
        if (!m.key[1])
            pl_dj.key0[1] = 0;
    }
}

void (*player_out)(const int32_t *lr, int at, int n);
void (*player_usb)(const int32_t *lr, const int16_t *click, int n);
/* a block of the count-in: a beat's click when one is due; past the last beat, what it held starts (1) */
static int pl_count_block(void)
{
    if (pl_cnt.left <= 0) {
        if (pl_cnt.beat >= pl_cnt.beats) {
            pl_rq_t d = pl_cnt.def;
            int has = pl_cnt.has_def;
            memset(&pl_cnt, 0, sizeof pl_cnt);
            if (has)
                pl_handle(d);
            return 1;
        }
        fx_click(1, 60, pl_cnt.beat % 4u == 0u);
        pl_cnt.beat++;
        pl_cnt.left += (int32_t)pl_cnt.fpb;
    }
    pl_cnt.left -= (int32_t)PL_BLOCK;
    return 0;
}

/* CUT, faded out: what still holds sound emptied, the effects (fx_empty), the Juno-106 chorus buses, DJ's FILTERs */
static void pl_hush_empty(void)
{
    uint32_t k, s;
    fx_empty();
    memset(pl_chorus0, 0, sizeof pl_chorus0);
    memset(pl_chorus_tail, 0, sizeof pl_chorus_tail);
    memset(pl_kchorus, 0, sizeof pl_kchorus);           /* (the keys' own, DRY) */
    memset(pl_kchorus_tail, 0, sizeof pl_kchorus_tail);
    if (!pl_d2)                          /* (DJ's own: only while DJ has its memory) */
        return;
    memset(pl_d2->chorus, 0, sizeof pl_d2->chorus);
    for (k = 0; k < 2u; k++) {
        memset(pl_dj.f_dry[k].s, 0, sizeof pl_dj.f_dry[k].s);
        for (s = 0; s < 3u; s++)
            memset(pl_dj.f_snd[k][s].s, 0, sizeof pl_dj.f_snd[k][s].s);
    }
}

/* the output's gain over the block (mix: its slot's), CUT's fade (Q15): silent while CUT is on, as it is (untouched)
 * otherwise */
static PLAT_C2 void pl_out_fade(int32_t *mix)
{
    int32_t g0 = pl_out_g, step = 32768 / (int32_t)PL_HUSH_N, g1 = pl_hush ? g0 - step : g0 + step;
    uint32_t i;
    g1 = g1 < 0 ? 0 : g1 > 32768 ? 32768 : g1;
    pl_out_g = g1;
    if (!PL_RARE(g0 != 32768 || g1 != 32768))   /* (no CUT, none fading back: the usual way) */
        return;
    if (!g0 && !g1) {
        c2_memset(mix, 0, PL_MIX_BYTES);
        return;
    }
    for (i = 0; i < PL_BLOCK; i++) {
        int32_t g = g0 + (int32_t)(((g1 - g0) * (int32_t)(i + 1u)) / (int32_t)PL_BLOCK);
        mix[2u * i] = (int32_t)(((int64_t)mix[2u * i] * g) >> 15);
        mix[2u * i + 1u] = (int32_t)(((int64_t)mix[2u * i + 1u] * g) >> 15);
    }
}

static void pl_use_slot(uint32_t j)      /* make block j in its slot (core 1) */
{
    pl_slot = j;
    pl_mix = pl_hmix[j];
    pl_send = pl_hsend[j];
    pl_kmix = pl_hkmix[j];
}

/* block j of the half (its frames from b; left: the blocks from it to the half's end), up to its effects: the
 * controls, the replays' ticks, the voices, DJ's decks' mix; what its effects work with kept in its slot (the music
 * clock, their settings: pl_hclk, pl_hset, pl_hb); then the music clocks a block on, SYNC PULSE's frame */
static void pl_audio_a(uint32_t b, uint32_t j, uint32_t left, uint32_t *prim)
{
    static uint8_t pulse_was_play;       /* (what plays played in the last block: its first, a click at once) */
    static uint64_t pulse_end;           /* (where the last block left what plays' music clock: beats Q32) */
    uint32_t k;
    DBG_T(dc);
    pl_use_slot(j);
    pl_block_at = b;
    pl_hb[j].b = (uint16_t)b;
    pl_blocks++;
    if (!pl_mix_clean) {                 /* (after a silent block at rest they hold 0s still) */
        memset(pl_mix, 0, PL_MIX_BYTES);
        memset(pl_send, 0, PL_SEND_BYTES);
    }
    pl_mix_clean = 0;
    if (PL_RARE(pl_d2)) {
        memset(pl_mix1, 0, sizeof pl_d2->mix);
        memset(pl_send1, 0, sizeof pl_d2->send);
    }
    if (PL_RARE(pl_cnt.on) && pl_count_block())   /* (the count-in over: what it held starts, on this block) */
        *prim = PL_SECOND(pl_what) ? 1u : 0u;
    pl_use(*prim);
    pl_arp_block();                      /* (the keys' arpeggio, at what plays' tempo) */
    pl_kf_block();                       /* (the keys' FUSION notes' ticks, the same) */
    if (PL_DJ_ON) {                      /* the decks: their stops, KEY */
        DBG_T(dj);
        pl_dj.row_now[0] = pl_dj.row_now[1] = pl_dj.bar_now[0] = pl_dj.bar_now[1] = 0;
        for (k = 0; k < 2u; k++) {
            pl_dj_stop_block(k);
            pl_dj_pitch(k);
        }
        DBG_ADD(DS_DJDECKS, dj);
    }
    DBG_ADD(DS_CONTROL, dc);
    DBG_T(dr);
#ifdef PTFM_DEBUG
    pl_dbg_rp = 1;
#endif
    plat_sound_at = PLAT_AT_NOTES;
    for (k = 0; k < 2u; k++) {           /* each replay's ticks due, its tracks' levels (in the memories' order: their
                                          * notes take voices in the same order whatever side each is on) */
        pl_use(k ^ pl_swapped);
        pl_ticks();
    }
#ifdef PTFM_DEBUG
    pl_dbg_rp = 0;
#endif
    DBG_ADD(DS_REPLAY, dr);
    DBG_T(dd);
    if (PL_DJ_ON) {
        pl_dj_starts();                  /* (armed decks on the other's bar line) */
        pl_dj_sync();
        DBG_ADD(DS_DJDECKS, dd);         /* (DJ's parts of CONTROL) */
        DBG_T(dl);
        for (k = 0; k < 2u; k++) {       /* (the first row since the LFOs were worked out, and how long ago) */
            if (pl_dj.row_seen[k])
                pl_dj.row_ago[k] += pl_dj.row_ago[k] < 255u;
            else if (pl_dj.row_now[k])
                pl_dj.row_seen[k] = 1, pl_dj.row_ago[k] = 0;
        }
        if (pl_dj.lfo_at != pl_halves || pl_dj.lfo_j >= pl_dj.lfo_n) {   /* (the half's blocks at once) */
            pl_dj.lfo_at = pl_halves;
            pl_dj.lfo_n = (uint8_t)(left < PL_LFO_STEPS ? left : PL_LFO_STEPS);
            pl_dj.lfo_j = 0;
            pl_dj_lfos(pl_dj.lfo_n);
        }
        pl_dj_lfo_block(pl_dj.lfo_j++);
        DBG_ADD(DS_DJLFOS, dl);
    }
    DBG_ADD(DS_CONTROL, dd);
    DBG_T(dv);
    pl_voices();
    pl_env_held(*prim);
    DBG_ADD(DS_VOICES, dv);
    if (PL_RARE(pl_hush && pl_hush_n)) {   /* CUT: what plays plays on unheard, the effects fed nothing (after the
                                          * block the notes faded out in) */
        memset(pl_mix, 0, PL_MIX_BYTES);
        memset(pl_send, 0, PL_SEND_BYTES);
        if (pl_d2) {
            memset(pl_mix1, 0, sizeof pl_d2->mix);
            memset(pl_send1, 0, sizeof pl_d2->send);
        }
    }
    pl_hb[j].fxm = pl_fxm_on != 0u;
    pl_hb[j].fx_us = 0;
    if (PL_DJ_ON) {
        uint32_t t = pl_hb[j].fxm ? plat_us() : 0u;
        DBG_T(de);
        pl_hb[j].fx = pl_dj_mix() ? 2u : 0u;   /* (fx_clk the lead deck's) */
        DBG_ADD(DS_EFFECTS, de);
        if (pl_hb[j].fxm)
            pl_hb[j].fx_us = (uint16_t)(plat_us() - t);
    } else {                             /* (the loops' tracks are in the mix already: one thing plays) */
        pl_use(*prim);
        DBG_T(dp);
        pl_clk_pace();
        DBG_ADD(DS_CLOCK, dp);
        if (PL_RARE(PL_HUSHED)) {        /* (CUT held, faded out: nothing worked on, the time going on) */
            DBG_T(de);
            fx_hold_block();
            memset(pl_mix, 0, PL_MIX_BYTES);
            pl_hb[j].fx = 0;
            DBG_ADD(DS_EFFECTS, de);
        } else {
            pl_hb[j].fx = 1;
            pl_hb[j].sends = (uint8_t)(fx_sends() != 0);
            pl_hb[j].silent = pl_silent;
        }
    }
    {
        DBG_T(db);
        pl_hclk[j] = fx_clk;             /* (what its effects work with: as at this point) */
        fx_set_get(&pl_hset[j]);
        DBG_ADD(DS_BLOCKS, db);
    }
    DBG_T(dk);
    {                                    /* (SYNC PULSE: a half beat of what plays crossed in this block, at its frame;
                                          * as it starts to play, at once; its side as the main loop has it now, kept
                                          * for the block's output) */
        uint32_t ck = PL_SIDE, a_beat = fx_clk.beat, a_frac = fx_clk.frac, inc = fx_clk.inc;
        uint8_t play = fx_clk.playing, side = pl_pulse_side;
        int32_t pulse_at = -1;
        for (k = 0; k < 2u; k++) {
            pl_use(k);
            pl_clk_advance();
        }
        if (PL_RARE(side && play)) {     /* (from where the last block left the clock: a row's start sets it at the
                                          * block's start; a start, or a jump back, from here) */
            uint64_t a = (uint64_t)a_beat << 32 | a_frac, e, from;
            int fresh = !pulse_was_play || a < pulse_end;
            pl_use(ck);
            e = (uint64_t)fx_clk.beat << 32 | fx_clk.frac;
            from = fresh ? a : pulse_end;
            if (fresh && !(a & 0x7FFFFFFFu))
                pulse_at = 0;            /* (starting on a half beat: at once) */
            else if ((e >> 31) > (from >> 31)) {
                uint64_t line = ((from >> 31) + 1u) << 31;
                uint32_t f = line <= a || !inc ? 0u : (uint32_t)(line - a) / inc;
                pulse_at = f < PL_BLOCK ? (int32_t)f : (int32_t)PL_BLOCK - 1;
            }
            pulse_end = e;
        }
        pulse_was_play = play;
        pl_hb[j].pulse_side = side;
        pl_hb[j].pulse_at = (int16_t)pulse_at;
    }
    DBG_ADD(DS_CLOCK, dk);
}

/* ---- a block's job (pl_c2_job: pl_audio_fx, pl_audio_c), on either core: its slot alone, through pointers of its
 * own, never the block being made (pl_slot, pl_mix, pl_send, pl_kmix, pl_mix_clean are core 1's); the output's state
 * (CUT's gain, SYNC PULSE's count, VISUAL's ring) is its own; its time goes to dbg2_half, never dbg_half. Its code is
 * core 2's (PLAT_C2: in its room on the FM-1), reached from core 1's through PLAT_FAR ---- */

/* block j's effects (its settings and music clock in place: fx_work) */
static PLAT_C2 void pl_audio_fx(uint32_t j)
{
    int32_t *mix = pl_hmix[j], *snd = pl_hsend[j];
    uint32_t t = pl_hb[j].fxm ? plat_c2_us() : 0u;
    DBG2_T(de);
    if (pl_hb[j].fx == 2u)
        fx_block(mix, snd);
    else if (pl_hb[j].fx == 1u) {
        if (pl_hb[j].silent && fx_rest_block())
            pl_hb[j].clean = 1;          /* (a silent block, the effects at rest: 0s through, their clocks on) */
        else
            fx_block(mix, pl_hb[j].sends ? snd : 0);
    }
    DBG2_ADD(DS_EFFECTS, de);
    if (pl_hb[j].fxm)                    /* (STATUS' EFFECTS: this block's, added at the next half's start) */
        pl_hb[j].fx_us = (uint16_t)(pl_hb[j].fx_us + plat_c2_us() - t);
}

/* block j out (into the codec's half at its frame b): CUT's fade, USB audio, the soft ceiling, SYNC PULSE, VISUAL's
 * ring, the output */
static PLAT_C2 void pl_audio_c(uint32_t j)
{
    int32_t *mix = pl_hmix[j], *kmix = pl_hkmix[j];
    int16_t *lr = pl_lr;
    uint32_t i, b = pl_hb[j].b, side = pl_hb[j].pulse_side;
    int32_t pulse_at = pl_hb[j].pulse_at;
    DBG2_T(dq);
    if (PL_RARE(pl_hb[j].keys)) {        /* the keys heard DRY: into the mix here, past every effect */
        for (i = 0; i < 2u * PL_BLOCK; i++)
            mix[i] += kmix[i];
        c2_memset(kmix, 0, PL_MIX_BYTES);
        pl_hb[j].keys = 0;
        pl_hb[j].clean = 0;              /* (written: the next block clears it) */
    }
    {                                    /* CUT's fade (faded out, CUT's halves empty the rest: player_audio) */
        int whole = pl_out_g == 32768 && !pl_hush;   /* (the clicks in the mix as they are) */
        pl_out_fade(mix);
        if (player_usb) {                /* USB audio: always the stereo mix, the clicks left out */
            DBG2_T(du);
            player_usb(mix, whole ? fx_clicks() : 0, (int)PL_BLOCK);
            DBG2_ADD(DS_USB, du);
        }
    }
    {                                    /* the soft ceiling, where the block reaches it (up to 0.8 of full scale it
                                          * changes nothing), and VISUAL's ring (a block at a time: never wraps in one) */
        uint32_t w = pl_master_w;
        int16_t *m = &pl_master[2u * w];
        int32_t pk = 0;
        if (pl_hb[j].clean && !(side && (pl_pulse_left || pulse_at >= 0))) {   /* (silent at rest: 0s) */
            c2_memset(m, 0, 2u * PL_BLOCK * sizeof *m);
            if (lr)
                c2_memset(&lr[2u * b], 0, 2u * PL_BLOCK * sizeof *lr);
        } else {
            for (i = 0; i < 2u * PL_BLOCK; i += 4u) {   /* (four values a turn: a turn costs as its work) */
                int32_t s0 = mix[i], s1 = mix[i + 1u], s2 = mix[i + 2u], s3 = mix[i + 3u];
                int32_t a0 = s0 < 0 ? -s0 : s0, a1 = s1 < 0 ? -s1 : s1, a2 = s2 < 0 ? -s2 : s2, a3 = s3 < 0 ? -s3 : s3;
                a0 = a0 > a1 ? a0 : a1;
                a2 = a2 > a3 ? a2 : a3;
                a0 = a0 > a2 ? a0 : a2;
                pk = a0 > pk ? a0 : pk;
                m[i] = (int16_t)s0;
                m[i + 1u] = (int16_t)s1;
                m[i + 2u] = (int16_t)s2;
                m[i + 3u] = (int16_t)s3;
            }
            if (pk > 26214)
                for (i = 0; i < 2u * PL_BLOCK; i++)
                    m[i] = (int16_t)(mix[i] = pl_ceiling(mix[i]));
            if (side) {                  /* SYNC PULSE: its side the clicks, the other the music in mono */
                uint32_t left = pl_pulse_left;
                for (i = 0; i < PL_BLOCK; i++) {
                    int32_t mono = (mix[2u * i] + mix[2u * i + 1u]) >> 1, c;
                    if ((int32_t)i == pulse_at)
                        left = PL_PULSE_N;
                    c = left ? 32767 : 0;
                    left -= left ? 1u : 0u;
                    mix[2u * i] = side == 1u ? c : mono;
                    mix[2u * i + 1u] = side == 1u ? mono : c;
                }
                pl_pulse_left = left;
                pl_hb[j].clean = 0;      /* (written: the next block clears it) */
                pk = 1;
            }
            if (lr)
                for (i = 0; i < 2u * PL_BLOCK; i++)
                    lr[2u * b + i] = (int16_t)mix[i];
        }
        pl_master_w = (w + PL_BLOCK) % PL_MASTER;
        if (player_out)                  /* (the device: the block out at once; a silent one as 0: nothing to scale) */
            player_out(pk ? mix : 0, (int)b, (int)PL_BLOCK);
    }
    DBG2_ADD(DS_OUTPUT, dq);
}

/* block j's job: its settings and music clock put in place, the changes to the effects' own state it made, its
 * effects, its output. Core 2 runs it as the block is handed over (plat_c2_post), core 1 in the halves it keeps (one
 * code: the same sound on either) */
static __attribute__((noinline)) PLAT_C2 void pl_c2_job(uint32_t j)
{
    DBG2_T(dh);
    fx_work(&pl_hset[j], &pl_hclk[j]);
    fx_events((int)j);
    DBG2_ADD(DS_BLOCKS, dh);
    pl_audio_fx(j);
    pl_audio_c(j);
}

/* block j's job in CUT's halves (core 1's, block after block): the same but for the changes to the effects, made at
 * once there, none kept */
static PLAT_C2 void pl_cut_job(uint32_t j)
{
    fx_work(&pl_hset[j], &pl_hclk[j]);
    pl_audio_fx(j);
    pl_audio_c(j);
}

/* STATUS' EFFECTS: the half before's blocks' effects time into the sums (core 2 has finished them), a half more */
static PLAT_COLD __attribute__((noinline)) void pl_fxm_take(void)
{
    uint32_t us = 0, j;
    for (j = 0; j < PL_HALF; j++) {
        if (pl_hb[j].fxm)
            us += pl_hb[j].fx_us;
        pl_hb[j].fxm = 0;
        pl_hb[j].fx_us = 0;
    }
    pl_fxm_us += us;
    pl_fxm_halves++;
    pl_fxm_on--;
}
/* (the main loop's; a race with the audio context costs a half's figure) */
void player_fx_cost(uint32_t *us, uint32_t *halves)
{
    *us = pl_fxm_us;
    *halves = pl_fxm_halves;
    pl_fxm_us = pl_fxm_halves = 0;
    pl_fxm_on = 40;                      /* (measured ~0.23 s more: STATUS asks every tenth of a second) */
}

void player_audio(int16_t *lr, int frames)
{
    uint32_t b, k, prim;
    int c2, c2v;
    plat_c2_wait();                      /* (the half before: core 2 finished it before anything here touches what it
                                          * worked on, as the FM-1's interrupt makes sure first thing) */
    plat_sound_at = PLAT_AT_START;       /* (where the sound's work stands: the freeze record's, plat.h) */
    if (PL_RARE(pl_fxm_on))
        pl_fxm_take();
    DBG_T(dt);                           /* (the debug build's stages: specs/debug.md) */
    rec_audio_ctx = 1;
    pl_lr = lr;
    pl_block_at = 0;                     /* (the requests' notes: at the half's start) */
    pl_h_load = 0;                       /* (the load guard's count: the half's own) */
    c2v = plat_c2_half();                /* (core 2 takes this half: its blocks' effects, but in CUT's halves, and the
                                          * voices from each block's split on, CUT's too) */
    pl_c2t = (uint8_t)(c2v != 0);
    pl_dj_take();                        /* DJ's mix as the main loop last set it */
    pl_requests();
    pl_nv_half(c2v);
    if (PL_RARE(pl_chain != 0xFFu)) {    /* SONGS' PLAY NEXT: the song that ended, the next one from its start */
        uint8_t n = pl_chain;
        pl_chain = 0xFF;
        if (pl_what == PL_SONG && !PL_DJ_ON) {
            pl_use(0);
            pl_start(PL_SONG, n, 0, 0);
        }
    }
    if (PL_RARE(pl_hush_want != pl_hush)) {   /* CUT on: all sound off, the fade begins; off: the fade back */
        pl_hush = pl_hush_want;
        if (pl_hush) {
            pl_cut_all();
            pl_hush_n = 0;
        }
    }
    for (k = 0; k < 2u; k++) {           /* (each deck's start being made ready: its next step) */
        pl_use(k);
        if (PL_RARE(pl_state == PS_BUILD))
            pl_build_step();
    }
    for (k = 0; k < 2u; k++) {           /* (each replay's chase: a half's share) */
        pl_use(k);
        if (PL_RARE(pl_state == PS_CHASE && pl_rp))
            pl_chase();
    }
    DBG_ADD(DS_START, dt);
    prim = PL_SECOND(pl_what) ? 1u : 0u;
    c2 = !PL_RARE(pl_hush) && c2v;       /* (core 2 takes the half's blocks' effects: never in CUT's halves, the one
                                          * CUT starts in too; their voice jobs it takes all the same) */
    for (b = 0; b + PL_BLOCK <= (uint32_t)frames;) {   /* (up to PL_HALF blocks at a time: a half) */
        uint32_t n = ((uint32_t)frames - b) / PL_BLOCK, j;
        n = n > PL_HALF ? PL_HALF : n;
        if (PL_RARE(pl_hush)) {          /* CUT: block after block, on core 1 (its fade counts blocks out: the next
                                          * waits); faded out, what still holds sound emptied */
            for (j = 0; j < n; j++, b += PL_BLOCK) {
                pl_audio_a(b, j, n - j, &prim);
                PLAT_FAR(pl_cut_job)(j);
                if (pl_hush_n < 255u && ++pl_hush_n == PL_HUSH_N)
                    pl_hush_empty();
            }
            continue;
        }
        if (c2) {                        /* each block to core 2 as it is made, the changes to its effects with it; core
                                          * 1 makes the next meanwhile, and returns after the last */
            if (b)
                plat_c2_wait();          /* (more than a half's blocks: their slots again once core 2 is done) */
            for (j = 0; j < n; j++) {
                fx_defer((int)j);
                pl_audio_a(b + j * PL_BLOCK, j, n - j, &prim);
                plat_c2_post(pl_c2_job, j);
            }
            fx_defer(-1);
            b += n * PL_BLOCK;
            continue;
        }
        for (j = 0; j < n; j++) {        /* every block up to its effects, the changes to theirs kept with it */
            fx_defer((int)j);
            pl_audio_a(b + j * PL_BLOCK, j, n - j, &prim);
        }
        DBG_T(db);
        fx_defer(-1);
        {
            int all = 1, together;
            for (j = 0; j < n; j++)      /* (a block silent, or done: a block at a time, the rest path its own) */
                all &= pl_hb[j].fx == 2u || (pl_hb[j].fx == 1u && !pl_hb[j].silent);
            together = all && fx_blocks_ok(n, pl_hset);
            DBG_ADD(DS_BLOCKS, db);
            if (together) {              /* the effects take them together: each its code once */
                int32_t *mix[PL_HALF];
                const int32_t *snd[PL_HALF];
                uint32_t t = pl_hb[0].fxm ? plat_us() : 0u;
                DBG_T(de);
                for (j = 0; j < n; j++) {
                    mix[j] = pl_hmix[j];
                    snd[j] = pl_hb[j].fx == 2u || pl_hb[j].sends ? pl_hsend[j] : 0;
                }
                plat_sound_at = PLAT_AT_EFFECTS;
                PLAT_FAR(fx_blocks)(mix, snd, n, pl_hclk, pl_hset);
                DBG_ADD(DS_EFFECTS, de);
                if (pl_hb[0].fxm)        /* (STATUS' EFFECTS: the half's, on its first block) */
                    pl_hb[0].fx_us = (uint16_t)(pl_hb[0].fx_us + plat_us() - t);
                plat_sound_at = PLAT_AT_OUTPUT;
                for (j = 0; j < n; j++)
                    PLAT_FAR(pl_audio_c)(j);
            } else {
                plat_sound_at = PLAT_AT_EFFECTS;   /* (the effects, then the output, block by block) */
                for (j = 0; j < n; j++)  /* (as each block had them: its settings, its clock, its changes) */
                    PLAT_FAR(pl_c2_job)(j);
            }
        }
        b += n * PL_BLOCK;
    }
    for (; lr && b < (uint32_t)frames; b++)  /* (a half not a whole number of blocks: silence for the rest) */
        lr[2u * b] = lr[2u * b + 1u] = 0;
    DBG_T(ds);
    pl_halves++;
    if (PL_RARE(++pl_vw_n >= PL_VW_SHORT)) {   /* (the voices' windows: one ended) */
        pl_vw_n = 0;
        pl_vw_short = pl_vw_cur;
        if (pl_vw_cur > pl_vw_acc)
            pl_vw_acc = pl_vw_cur;
        pl_vw_cur = 0;
        if (++pl_vw_k >= PL_VW_LONG) {
            pl_vw_k = 0;
            pl_vw_long = pl_vw_acc;
            pl_vw_acc = 0;
        }
    }
    pl_use(PL_SECOND(pl_what) ? 1u : 0u);
    pl_snapshot();
    rec_audio_ctx = 0;
    DBG_ADD(DS_END, ds);
}
#ifdef PTFM_DEBUG
uint8_t player_voices_sounding(void) { return pl_voices_now; }   /* (the debug build's window) */

/* (the main loop: a race with the audio context costs a block's figure, as player_costs; the debug part's) */
PLAT_DBG void player_v2_figures(player_v2_t *f)
{
    f->jobs = pl_v2_jobs;
    f->us = pl_v2_us;
    f->wait_sum = pl_v2_wait_sum;
    f->wait_max = pl_v2_wait_max;
    f->most = pl_v2_most;
    f->low = pl_v2_klow;
    f->fixed = (uint8_t)PL_SPLIT_FIXED;
    f->margin = pl_c2m;
    f->k_sum = pl_v2_ksum;
    f->k_blocks = pl_v2_kn;
    f->v_sum = pl_v2_vsum;
    f->waited = pl_v2_waited;
    pl_v2_jobs = pl_v2_us = pl_v2_wait_sum = pl_v2_wait_max = 0;
    pl_v2_ksum = pl_v2_kn = pl_v2_vsum = pl_v2_waited = 0;
    pl_v2_most = 0;
    pl_v2_klow = PL_NE;
}
/* (the debug part's, from 30 FIGURES?: taken by the audio context's next block) */
PLAT_DBG void player_split_fixed(int on) { pl_split_how = (uint8_t)(on ? SPLIT_FIXED : SPLIT_MOVES); }

/* the ghosts' figures since the last call (FIGURES 2's ghosts, specs/debug.md: their bytes from the 9th on, at g + 8; the
 * stage's first 8 are dbg.c's), and a new window started; the ghosts and the engines now, as they stand (the audio
 * context held back meanwhile). The debug part's */
static PLAT_DBG void pl_gf_put16(uint8_t *p, uint32_t v)
{
    v = v > 0xFFFFu ? 0xFFFFu : v;
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static PLAT_DBG void pl_gf_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
/* (the layout's fixed offsets, below, against the kinds' counts and the length: a kind added moves what follows) */
typedef char pl_gf_layout[44 + 2 * GM_N == 58 && 70 + 4 * GO_N == 130 && 134 + 2 * GG_N == 142 && 230 + 6 * GK_N == 248 &&
                          308 + 2 == DBG_GHOSTS_LEN ? 1 : -1];
PLAT_DBG void player_gh_figures(uint8_t *g)
{
    static const uint8_t cost[5][2] = PL_COSTS;
    uint8_t now[12], gn;
    uint32_t i, k, gtr = 0, etr = 0, was;
    uint8_t *p;
    pl_gf_t s;                           /* (the window's counts, taken under the lock, written out after it) */
    memset(now, 0, sizeof now);
    was = plat_lock();
    for (i = 0; i < pl_gn; i++) {        /* the ghosts now: held (heard, muted, a key's), let go; returning; by engine */
        const pl_voice_t *v = &pl_v[pl_gl[i]];
        now[0]++;
        now[!v->held ? 4 : v->use == PV_KEY ? 3 : pl_v_muted(v) ? 2 : 1]++;
        now[5] = (uint8_t)(now[5] + (v->gh == GH_BACK));
        if (v->engine != EN_TB && v->engine < EN_FUS)
            now[8 + PL_GF_E(v->engine)]++;
        if (v->use == PV_SONG && v->who < 32u)
            gtr |= 1u << v->who;
    }
    for (i = 0; i < pl_nv; i++) {        /* the notes in the count's engines: the keys', the songs' and loops' */
        const pl_voice_t *v = pl_e[i].voice != PL_NO_VOICE ? &pl_v[pl_e[i].voice] : 0;
        if (v && v->use == PV_KEY)
            now[6]++;
        else if (v && v->use == PV_SONG) {
            now[7]++;
            if (v->who < 32u)
                etr |= 1u << v->who;
        }
    }
    s = pl_gf;
    gn = pl_gn;
    memset(&pl_gf, 0, sizeof pl_gf);
    pl_gf.gn_most = gn;                  /* (the next window's most: at least those there at its start) */
    plat_unlock(was);
    memcpy(g + 8, now, 12);
    pl_gf_put32(g + 20, gtr);
    pl_gf_put32(g + 24, etr);
    g[28] = s.gn_most > gn ? s.gn_most : gn;
    g[29] = s.way_most;
    g[30] = s.n_most;
    g[31] = PL_RETURNS;
    pl_gf_put16(g + 32, PL_BUDGET);
    g[34] = PL_READY;
    g[35] = PL_SEEK;
    for (k = 0; k < 4u; k++) {           /* (DX7, Juno-106, sampler, CHIP: EN_* 0, 1, 2, 4) */
        g[36 + 2 * k] = cost[k == 3u ? EN_CHIP : k][0];
        g[37 + 2 * k] = cost[k == 3u ? EN_CHIP : k][1];
    }
    for (k = 0; k < GM_N; k++)
        pl_gf_put16(g + 44 + 2 * k, s.made[k]);
    pl_gf_put16(g + 58, s.made_tb);
    pl_gf_put16(g + 60, s.back_free);
    pl_gf_put16(g + 62, s.back_tail);
    pl_gf_put16(g + 64, s.tail_lost);
    pl_gf_put16(g + 66, s.back_mute);
    pl_gf_put16(g + 68, s.back_muted);
    for (k = 0; k < GO_N; k++) {
        pl_gf_put16(g + 70 + 4 * k, s.gone[k][0]);
        pl_gf_put16(g + 72 + 4 * k, s.gone[k][1]);
    }
    pl_gf_put16(g + 130, s.deferred);
    pl_gf_put16(g + 132, s.back_quiet);
    for (k = 0; k < GG_N; k++)
        pl_gf_put16(g + 134 + 2 * k, s.gave[k]);
    for (k = 0, p = g + 142; k < 4u; k++, p += 10) {   /* each engine's forward work: calls, steps, us */
        pl_gf_put16(p, s.fwd_n[k]);
        pl_gf_put32(p + 2, s.fwd_steps[k]);
        pl_gf_put32(p + 6, s.fwd_us[k]);
    }
    for (k = 0, p = g + 182; k < 4u; k++, p += 6) {    /* its note starts; its first blocks back rendered */
        pl_gf_put16(p, s.start_n[k]);
        pl_gf_put32(p + 2, s.start_us[k]);
        pl_gf_put16(p + 24, s.first_n[k]);
        pl_gf_put32(p + 26, s.first_us[k]);
    }
    for (k = 0, p = g + 230; k < GK_N; k++, p += 6) {  /* the checks: the others', a sampler's, a FUSION layer's */
        pl_gf_put16(p, s.ready_n[k]);
        pl_gf_put32(p + 2, s.ready_us[k]);
    }
    pl_gf_put16(g + 248, s.search_n);
    pl_gf_put32(g + 250, s.search_us);
    pl_gf_put16(g + 254, s.idle_n);
    pl_gf_put32(g + 256, s.idle_us);
    pl_gf_put16(g + 260, s.ends_n);
    pl_gf_put32(g + 262, s.ends_us);
    pl_gf_put32(g + 266, s.units);
    pl_gf_put16(g + 270, s.units_most);
    pl_gf_put16(g + 272, s.blocks);
    pl_gf_put16(g + 274, s.stop4);
    pl_gf_put16(g + 276, s.stopb);
    pl_gf_put16(g + 278, s.wait_most);
    pl_gf_put16(g + 280, s.way_long);
    pl_gf_put32(g + 282, s.oldest);
    g[286] = s.oldest_fl;
    g[287] = PL_READY_S;
    for (k = 0; k < 4u; k++)             /* the list full: the notes not kept, by rank */
        pl_gf_put16(g + 288 + 2 * k, s.full_new[k]);
    pl_gf_put16(g + 296, s.look_n);      /* the waits' own look (in no stage) */
    pl_gf_put32(g + 298, s.look_us);
    pl_gf_put16(g + 302, s.probe_n ? s.probe32 : 0xFFFFu);   /* a probe pair's own cost x 32 (0xFFFF: not measured) */
    pl_gf_put16(g + 304, s.idle_in);     /* the timed pieces inside the walks spending nothing */
    pl_gf_put16(g + 306, s.held);        /* the walks the load guard held; its cap */
    pl_gf_put16(g + 308, PL_LOAD_CAP);
}

/* (the tests' round trip of the layout: every count of the window set to a value of its own, the field's place in a
 * list the page's test knows (the "now" and the stage's bytes not: the pool's and dbg.c's). Each kind's count is set by
 * its name, in the page's order (fw/web/figures.js' GH_*_AT): a kind moved in its enum lands where the page does not
 * read it. Nothing on the FM-1 calls it) */
PLAT_DBG void player_gh_fill(void)
{
    static const uint8_t made[GM_N] = {GM_TAKEN, GM_BORN, GM_BORN_MUTED, GM_MUTED, GM_COUNT, GM_C2_BEGUN, GM_C2_NEVER};
    static const uint8_t gone[GO_N] = {GO_CUT, GO_KEEP, GO_SELF, GO_SELF_BACK, GO_INST, GO_FULL_LET, GO_FULL_MUTED,
                                       GO_FULL_SONG, GO_FULL_KEY, GO_QUIET, GO_JREL, GO_OFF_INST, GO_FUS_CELL, GO_FUS_OLD,
                                       GO_SAMP_END};
    static const uint8_t gave[GG_N] = {GG_NOTE, GG_COUNT, GG_CMD, GG_MUTE};
    static const uint8_t kind[GK_N] = {GK_PLAIN, GK_SAMP, GK_FUS};
    static const uint8_t rank[4] = {GR_LET, GR_MUTED, GR_SONG, GR_KEY};
    static const uint8_t eng[4] = {EN_DX7, EN_JUNO, EN_SAMP, EN_CHIP};
    uint32_t k, e, v = 1000;
    uint32_t was = plat_lock();
    memset(&pl_gf, 0, sizeof pl_gf);
    for (k = 0; k < GM_N; k++)
        pl_gf.made[made[k]] = (uint16_t)v++;
    pl_gf.made_tb = (uint16_t)v++;
    pl_gf.back_free = (uint16_t)v++;
    pl_gf.back_tail = (uint16_t)v++;
    pl_gf.tail_lost = (uint16_t)v++;
    pl_gf.back_mute = (uint16_t)v++;
    pl_gf.back_muted = (uint16_t)v++;
    for (k = 0; k < GO_N; k++) {
        pl_gf.gone[gone[k]][0] = (uint16_t)v++;
        pl_gf.gone[gone[k]][1] = (uint16_t)v++;
    }
    pl_gf.deferred = (uint16_t)v++;
    pl_gf.back_quiet = (uint16_t)v++;
    for (k = 0; k < GG_N; k++)
        pl_gf.gave[gave[k]] = (uint16_t)v++;
    for (k = 0; k < 4u; k++) {
        e = PL_GF_E(eng[k]);
        pl_gf.fwd_n[e] = (uint16_t)v++;
        pl_gf.fwd_steps[e] = 100000u + v++;
        pl_gf.fwd_us[e] = 200000u + v++;
    }
    for (k = 0; k < 4u; k++) {
        e = PL_GF_E(eng[k]);
        pl_gf.start_n[e] = (uint16_t)v++;
        pl_gf.start_us[e] = 300000u + v++;
    }
    for (k = 0; k < 4u; k++) {
        e = PL_GF_E(eng[k]);
        pl_gf.first_n[e] = (uint16_t)v++;
        pl_gf.first_us[e] = 400000u + v++;
    }
    for (k = 0; k < GK_N; k++) {
        pl_gf.ready_n[kind[k]] = (uint16_t)v++;
        pl_gf.ready_us[kind[k]] = 500000u + v++;
    }
    pl_gf.search_n = (uint16_t)v++;
    pl_gf.search_us = 600000u + v++;
    pl_gf.idle_n = (uint16_t)v++;
    pl_gf.idle_us = 600000u + v++;
    pl_gf.ends_n = (uint16_t)v++;
    pl_gf.ends_us = 600000u + v++;
    pl_gf.units = 700000u + v++;
    pl_gf.units_most = (uint16_t)v++;
    pl_gf.blocks = (uint16_t)v++;
    pl_gf.stop4 = (uint16_t)v++;
    pl_gf.stopb = (uint16_t)v++;
    pl_gf.wait_most = (uint16_t)v++;
    pl_gf.way_long = (uint16_t)v++;
    pl_gf.oldest = 800000u + v++;
    pl_gf.oldest_fl = 5;
    for (k = 0; k < 4u; k++)
        pl_gf.full_new[rank[k]] = (uint16_t)v++;
    pl_gf.look_n = (uint16_t)v++;
    pl_gf.look_us = 900000u + v++;
    pl_gf.probe32 = (uint16_t)v++;
    pl_gf.probe_n = 1;
    pl_gf.idle_in = (uint16_t)v++;
    pl_gf.held = (uint16_t)v++;
    pl_gf.n_most = 3;
    pl_gf.gn_most = 21;
    pl_gf.way_most = 2;
    plat_unlock(was);
}
#endif

/* ---- AUTO LEVEL's measurement (specs/files/instruments.md, LEVEL): an instrument's note alone, outside the pool,
 * as the LEVELs are defined and the demo disk's were measured: from a clean start (the voices new, a Juno-106
 * chorus's line silent and its LFO, and the Juno-106's firmware loop, where 2 s of silence leave them), held 1 s
 * of 1.2 s, the loudest 300 ms's mean square of (L + R) / 2, unity gain (no LEVEL, no track, voices not at half).
 * Its note: C-4; a TB-303's C-2; a sample instrument's its BASE NOTE. A FUSION instrument: its layers as they
 * start together (their parameter and tick commands aside), each at its own LEVEL and its cell's volume, the
 * louder of C-3 and E-4. The main loop's: a part's block at a time with the interrupts off (the engines' scratch,
 * pl_cart's cache and the noise generator are the audio context's too). Its sizeable state on the stack. ---- */
#define PM_HELD 689u                     /* blocks of 64 frames at 44,100 Hz: 1 s */
#define PM_ALL 826u                      /* 1.2 s */
#define PM_WIN 206u                      /* 300 ms */
#define PM_REST 1378u                    /* 2 s */
/* a note measured: a voice (its Juno-106 patch copy) and its engine, side by side in the caller's memory, never in
 * the pool (its engine is worked on directly) */
typedef struct { pl_voice_t v; pl_eng_t eng; } pm_note_t;
typedef struct { pm_note_t *n; int32_t gain; uint8_t mode; } pm_part_t;   /* gain Q12; mode: its chorus (0 off) */
static uint32_t (*pm_lock)(void);        /* the caller's: the interrupts held back, and let go */
static void (*pm_unlock)(uint32_t);

/* instrument in's note on part p, as pl_voice_on starts it (vol 1-127, at its LEVEL or not); 0 none. Interrupts off */
static PLAT_COLD int pm_start(pm_part_t *p, pl_inst_t in, int note, uint32_t vol, int level)
{
    const uint8_t *slot;
    uint8_t sb[REC_SLOT_BUF];          /* (a built-in's slot unpacked here) */
    pl_voice_t *v = &p->n->v;
    pl_eng_t *eng = &p->n->eng;
    uint32_t e = pl_engine_at(in, &slot, sb);
    int32_t trim = level ? pl_level_q12(in) : 4096, l = (int32_t)(4096u * vol / 127u);
    memset(p->n, 0, sizeof *p->n);
    v->place = PL_NO_ENG;                /* (outside the pool: linked to none of its engines, as its engine to none of
                                          * its voices) */
    eng->voice = eng->wait = PL_NO_VOICE;
    eng->fade = PL_NO_FADE;
    eng->kind = (uint8_t)e;
    p->mode = 0;
    p->gain = (int32_t)(((int64_t)trim * l) >> 12);
    if (e == EN_DX7) {
        uint8_t vc[156];
        rec_dx7_vced(slot, vc);
        dx7_note_on(&eng->u.dx, vc, note, PL_VEL, PL_VEL);   /* (its modulators too at the velocity LEVEL is measured at, a
                                                         * gain its volume: AUTO LEVEL as before 1.0, the disk's LEVELs) */
    } else if (e == EN_JUNO) {           /* (its level in the engine, its LEVEL on what it renders) */
        rec_juno_patch(slot, v->p.jp);
        juno_note_on(&eng->u.ju, v->p.jp, note, l);
        p->gain = trim;
        p->mode = (uint8_t)juno_chorus_mode(v->p.jp);
    } else if (e == EN_TB) {
        uint8_t k[TB_NK];
        rec_tb_knobs(slot, k);
        tb_note_on(&eng->u.tb, k, note, 0);
    } else if (e == EN_SAMP) {
        samp_t s;
        if (!pl_sample_of(in, &s, 0))
            return 0;
        samp_note_on(&eng->u.sm, &s, note, 0);
    } else if (e == EN_CHIP) {
        chip_patch_t cp;
        chip_unpack(slot, &cp);
        chip_note_on(&eng->u.ch, &cp, note);
    } else
        return 0;
    return 1;
}

/* the parts sounding together: the loudest window's mean square, the peak; 0 if none */
static PLAT_COLD int pm_run(pm_part_t *p, uint32_t n, uint32_t *ms, int32_t *peak)   /* (the main loop's: AUTO
                                                                                         * LEVEL's; the engines' work
                                                                                         * their own) */
{
    juno_chorus_t ch[2];
    juno_noise_t noise;
    int32_t tmp[PL_BLOCK], mix[PL_BLOCK], bus[2][PL_BLOCK], l[PL_BLOCK], r[PL_BLOCK];
    uint32_t win[PM_WIN], acc = 0, b, i, k, f, modes = 0, juno = 0;
    uint64_t sum = 0, best = 0;
    int32_t pk = 0;
    if (!n)
        return 0;
    for (k = 0; k < n; k++) {
        modes |= p[k].mode ? 1u << (p[k].mode - 1u) : 0u;
        juno |= p[k].n->eng.kind == EN_JUNO;
    }
    memset(ch, 0, sizeof ch);
    memset(tmp, 0, sizeof tmp);
    memset(l, 0, sizeof l);
    memset(r, 0, sizeof r);
    if (juno) {                          /* the noise generator from its power-on state (its slow flicker filters
                                          * would otherwise make a noise patch's reading wander by a dB or more),
                                          * the audio context's put back after */
        f = pm_lock();
        juno_noise_get(&noise);
        juno_init();
        pm_unlock(f);
    }
    for (b = 0; b < PM_REST; b++) {      /* (the silence before: the noise, the chorus's LFO, the firmware loop) */
        acc += juno_tick_q16;
        if (acc >= 65536u)
            acc -= 65536u;
        if (juno) {
            f = pm_lock();
            juno_block(0);
            pm_unlock(f);
        }
        for (k = 0; k < 2u; k++)
            if (modes >> k & 1u)
                juno_chorus(&ch[k], (int)k + 1, tmp, l, r);
    }
    for (b = 0; b < PM_ALL; b++) {
        int tick;
        uint64_t s = 0;
        acc += juno_tick_q16;
        tick = acc >= 65536u;
        if (tick)
            acc -= 65536u;
        memset(mix, 0, sizeof mix);
        memset(bus, 0, sizeof bus);
        if (juno) {
            f = pm_lock();
            juno_block(tick);
            pm_unlock(f);
        }
        for (k = 0; k < n; k++) {
            pl_eng_t *eng = &p[k].n->eng;
            int32_t *to = p[k].mode ? bus[p[k].mode - 1u] : mix;
            f = pm_lock();
            if (b == PM_HELD)
                pl_e_off(eng);
            if (eng->kind == EN_JUNO && !juno_busy(&eng->u.ju)) {
                juno_idle(&eng->u.ju, tick);
                pm_unlock(f);
                continue;
            }
            if (!pl_e_sounds(eng)) {
                pm_unlock(f);
                continue;
            }
            memset(tmp, 0, sizeof tmp);
            if (eng->kind == EN_DX7)
                dx7_render(&eng->u.dx, tmp);
            else if (eng->kind == EN_JUNO)
                juno_render(&eng->u.ju, tmp, tick);
            else if (eng->kind == EN_TB)
                tb_render(&eng->u.tb, tmp);
            else if (eng->kind == EN_CHIP)
                chip_render(&eng->u.ch, tmp);
            else
                samp_render(&eng->u.sm, tmp);
            pm_unlock(f);
            for (i = 0; i < PL_BLOCK; i++)
                to[i] += (int32_t)(((int64_t)tmp[i] * p[k].gain) >> 12);
        }
        memcpy(l, mix, sizeof l);
        memcpy(r, mix, sizeof r);
        for (k = 0; k < 2u; k++)
            if (modes >> k & 1u)
                juno_chorus(&ch[k], (int)k + 1, bus[k], l, r);
        for (i = 0; i < PL_BLOCK; i++) {
            int64_t m = (int64_t)l[i] + r[i];
            int32_t al = l[i] < 0 ? -l[i] : l[i], ar = r[i] < 0 ? -r[i] : r[i];
            s += (uint64_t)(m * m);
            if (al > pk)
                pk = al;
            if (ar > pk)
                pk = ar;
        }
        s >>= 8;                         /* (a block's mean square of (L + R) / 2) */
        if (b >= PM_WIN)
            sum -= win[b % PM_WIN];
        win[b % PM_WIN] = s > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)s;
        sum += win[b % PM_WIN];
        if (b + 1u >= PM_WIN && sum > best)
            best = sum;
    }
    if (juno) {
        f = pm_lock();
        juno_noise_set(&noise);
        pm_unlock(f);
    }
    *ms = (uint32_t)(best / PM_WIN);
    *peak = pk;
    return 1;
}

PLAT_COLD int player_measure(pl_inst_t in, void *mem, uint32_t size, uint32_t (*lock)(void), void (*unlock)(uint32_t),
                   uint32_t *ms, int32_t *peak)
{
    pm_part_t p[PL_NLAYER];
    pm_note_t *ns = mem;
    uint32_t nv = size / sizeof(pm_note_t), n = 0, f, e, k;
    int r = 0;
    if (nv > PL_NLAYER)
        nv = PL_NLAYER;
    if (!nv)
        return 0;
    pm_lock = lock;
    pm_unlock = unlock;
    for (k = 0; k < nv; k++)
        p[k].n = &ns[k];
    f = pm_lock();
    e = pl_engine(in);
    if (e != EN_FUS) {
        samp_t s;
        int note = e == EN_TB ? 36 : 60;
        if (e == EN_SAMP && pl_sample_of(in, &s, 0))
            note = s.base;
        n = (uint32_t)pm_start(&p[0], in, note, 127u, 0);
    }
    pm_unlock(f);
    if (e != EN_FUS)
        return pm_run(p, n, ms, peak);
    {
        static const uint8_t NOTES[2] = {48, 64};
        uint32_t j;
        *ms = 0;
        *peak = 0;
        for (j = 0; j < 2u; j++) {
            rec_cell_t cells[PL_NCH];
            uint32_t m, t, msj;
            int32_t pkj;
            n = 0;
            f = pm_lock();
            m = pl_fusion_row(in, NOTES[j], cells);
            for (t = 0; t < m && n < nv; t++) {
                const rec_cell_t *c = &cells[t];
                pl_inst_t li;
                if (!(c->has & RC_NOTE) || c->note == REC_NOTE_OFF || !(c->has & RC_INS))
                    continue;
                li.cart = c->cart;
                li.slot = c->slot;
                k = pl_engine(li);
                if (k == EN_NONE || k == EN_FUS)
                    continue;
                n += (uint32_t)pm_start(&p[n], li, c->note, c->has & RC_VOL ? c->vol : 127u, 1);
            }
            pm_unlock(f);
            if (pm_run(p, n, &msj, &pkj) && msj >= *ms) {
                *ms = msj;
                *peak = pkj;
                r = 1;
            }
        }
    }
    return r;
}
