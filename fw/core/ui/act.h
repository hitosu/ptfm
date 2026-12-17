/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* The action layer (specs/proposals/202612071836-action-automations.md, section 2): every change the player makes
 * goes through act(id, params), which checks the action's needs, makes it and hands it to the recorder; a playback
 * makes the same actions with act_made. A first part of the proposal's table: the generic setter FIELD_SET (an
 * instrument's parameter, an FX setup's knob or switch, a mixer field), the song's mutes and solo, the keys' notes, the
 * current instrument, the EDITOR's cursor and its notes written at it. */
#ifndef UI_ACT_H
#define UI_ACT_H
#include <stdint.h>

enum { ACT_OK, ACT_SKIP, ACT_NOTMET, ACT_FULL };        /* made; already so (skipped); its needs not met; the edit memory full */
/* the actions' numbers (to be fixed in specs/files/automations.md) */
enum { A_FIELD_SET = 1, A_MUTE, A_SOLO, A_NOTE_ON, A_NOTE_OFF, A_INSTRUMENT_PICK, A_FX_RESET, A_CURSOR, A_WRITE_NOTE,
       A_PLAY, A_PAUSE, A_REWIND, A_STOP_TO_START, A_JUMP, A_CUT_BEGIN, A_CUT_END, A_SOLOS_TO_MUTES, A_NOTE_PRESSURE,
       A_NOTE_BEND, A_PUNCH_BEGIN, A_PUNCH_HOLD, A_PUNCH_END, A_BYPASS_BEGIN, A_BYPASS_END, A_CUT_EFFECTS_OFF, A_FX_MOVE,
       A_LOOP_SELECT, A_LOOPS_ALL_ON, A_LOOPS_ALL_OFF, A_LOOP_CUT, A_LOOP_UNCUT, A_LOOP_QUANTIZE, A_LOOP_INSTRUMENT, A_LOOP_MOVE,
       A_LOOP_DELETE, A_LOOPS_DOUBLE, A_LOOPS_CLEAR, A_STAGE_POWER, A_STAGE_MODE, A_STAGE_CLEAR, A_STAGE_TO_LOOP,
       A_STAGE_FROM_LOOP, A_LOOPS_TO_PATTERN, A_LOOPS_FROM_PATTERN, A_SET_STORE, A_SET_LOAD, A_SET_RENAME, A_SET_DELETE,
       A_ARM, A_DISARM, A_COUNT_IN_CANCEL, A_STAGE_REST, A_STAGE_NOTE_ON, A_STAGE_NOTE_OFF, A_LOOPS_NOTE_ON, A_LOOPS_NOTE_OFF,
       A_EDIT_BEGIN, A_EDIT_END, A_CELL_SET, A_TAKE_CELL_INSTRUMENT, A_EDITOR_REC, A_BLOCK_COPY, A_BLOCK_CUT, A_BLOCK_PASTE,
       A_BLOCK_PASTE_MIX, A_BLOCK_CLEAR, A_BLOCK_MOVE, A_BLOCK_SWAP, A_BLOCK_TRANSPOSE, A_BLOCK_INTERPOLATE, A_ROW_INSERT,
       A_ROW_DELETE, A_BLOCK_SET, A_PATTERN_OPEN, A_PATTERN_EMPTY, A_PATTERN_LOAD, A_PATTERN_STORE,
       A_SAMPLE_SET, A_RENAME, A_SLOTS_COPY, A_SLOTS_PASTE, A_SLOTS_INIT, A_SLOTS_DELETE, A_SLOTS_MOVE, A_SLOTS_SWAP,
       A_SAMPLE_REPLACE, A_SAMPLE_INSTRUMENT_NEW, A_CARTRIDGE_NEW, A_CARTRIDGE_CLONE, A_CARTRIDGE_MOVE, A_CARTRIDGE_DELETE,
       A_FAV_ADD, A_FAV_REMOVE, A_FAV_SET,
       A_SONG_NEW, A_SONG_CLONE, A_SONG_MOVE, A_SONG_DELETE, A_SONG_RENAME, A_SONG_ORDER, A_PATTERN_NEW, A_PATTERN_CLONE,
       A_SONGS_PLAY_MODE, A_UNLOAD_SONG, A_SONG_STEP, A_SONG_SPEED, A_SONG_VOLUME,
       A_FUSION_NEW, A_STAGE_ERASE, A_STAGE_PATTERN,
       A_COUNT };
/* EDIT_BEGIN / EDIT_END's mode (EDIT_END: mode, 1 kept / 0 dropped): the edit memory's copy kept from its BEGIN, its END
 * keeping the changes or putting them back */
enum { AE_NOTE_EDITOR = 1, AE_INSTRUMENTS, AE_SONG_ORDER };   /* (EDIT_BEGIN: mode, the song for SONGS' order, else 0) */
/* SONG_ORDER's change at a position: its pattern set, the position doubled, taken out, a pattern put in after it */
enum { SO_SET, SO_INSERT, SO_REMOVE, SO_AFTER };
/* a target of the transport and the mutes: a song's number (00-EF), else one of these */
enum { AT_EDITOR = 0xF8, AT_LOOPS, AT_DJ, AT_DECK_L, AT_DECK_R };
#define ACT_PMAX 32                     /* an action's parameters at most here (bytes) */
/* FIELD_SET's item for an FX setup (else its mixer's column); its fields there: an FX command's code, AF_BYTE + the
 * setup's byte (a knob with no code), AF_SWITCH + the effect */
enum { AF_SETUP = 0xFF, AF_BYTE = 0x100, AF_SWITCH = 0x200, AF_ROUTING = 0x300 };
/* FIELD_SET of the settings (kind REC_SETTINGS, number 0): item 0 a byte's place in the record (125 KEYS: THROUGH FX /
 * DRY); item AF_KEYS the KEYS column, its field a mixer field (0 LEVEL in dB, as KEYS GAIN); items 0x10-0x1F a GATE
 * pattern, its field a step 0-15, its value OFF, ON, X2, X3, X4 */
enum { AF_KEYS = 0xFE, AF_KEYS_DRY = 125 };
/* FIELD_SET of LOOPS (kind REC_LOOPS): item a loop (its mixer, or its SHIFT: field AF_LOOP_SHIFT), AF_LOOP_NEW the NEW
 * column (RAM's), AF_PROPS LOOPS' properties (fields LPF_*; LPF_NEW + a mixer field: a new loop's default) */
enum { AF_LOOP_NEW = 0x10, AF_LOOP_SHIFT = 0x10, AF_PROPS = 0xFE };
enum { LPF_TEMPO, LPF_SWING, LPF_LENGTH, LPF_GRID, LPF_QUANT, LPF_LEGATO, LPF_COUNTIN, LPF_KEYS_MONO, LPF_NEW };

int act(int id, const uint8_t *p, int n);               /* the player's: made, then recorded (ACT_*) */
int act_made(int id, const uint8_t *p, int n);          /* a playback's: made only */
int act_playing(void);                                  /* 1 while a playback's action is made */
/* FIELD_SET of record kind / number / item, field f, to v (the screens' one call for it) */
int act_field(int kind, int num, int item, int f, int32_t v);
int act_target(void);                    /* what the transport acts on now (AT_*, or the song held) */
int act_tracks(void);                   /* what the tracks' mutes and solo act on (a song's number, or AT_EDITOR) */
int fx_bypass_act(int on);              /* scr_fx.c: BYPASS on / off (ACT_*) */
int ui_set_field(int item, int f, int32_t v);   /* ui_set.c: FIELD_SET of the settings (ACT_*) */
int lp_act(int id, const uint8_t *p);   /* scr_loops.c: LOOPS' actions (its mutes and solos too) */
int in_act(int id, const uint8_t *p);   /* scr_instr.c: INSTRUMENTS' actions (none needs the screen) */
int so_act(int id, const uint8_t *p);   /* scr_songs.c: SONGS' and PLAYBACK's actions, the order's edit mode */
int so_field(int num, int f, int32_t v);   /* scr_songs.c: FIELD_SET of a song's properties (its record's byte) */
int ed_field(int num, int item, int f, int32_t v);   /* scr_editor.c: FIELD_SET of a pattern (FF: the EDITOR's; item 0,
                                                     * field 0 TRACKS, 1 ROWS, 2 EDIT STEP) */
int lp_field(int item, int f, int32_t v);   /* scr_loops.c: FIELD_SET of LOOPS' properties and SHIFTs */
void lp_mixed(void);                    /* scr_loops.c: a loop's mix changed (the keys heard through it) */
int act_play_song(int song, int pos, int row, int mode);   /* PLAY of a song from (pos, row); mode: SONGS' play mode takes hold */
int ed_act(int id, const uint8_t *p, int n);            /* scr_editor.c: the EDITOR's actions */
void ua_act(int id, const uint8_t *p, int n);           /* scr_auto.c: an action made, to a recording in ACTIONS */

#endif
