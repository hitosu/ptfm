/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* Between the UI core's own files (ui.c, ui_dlg.c, ui_set.c, screens.c): not for the screens. */
#ifndef UI_PRIV_H
#define UI_PRIV_H
#include "ui_core.h"

/* the members of a held combination (what acted locks it) */
enum { CK_NONE, CK_SELECT, CK_BLACK, CK_WHITE, CK_SEQ, CK_PLAY, CK_REC, CK_LFO, CK_PUNCH, CK_PRESETS, CK_MARK, CK_BIG,
       CK_ARP, CK_BUTTON = 32 };

/* HOME's combination, held or tapped open; solo: its white keys mute (0), solo (1, SEQ), play the automations (2, ARP) or
 * record them (3, ARP then REC) */
typedef struct { int lock; uint8_t solo, closed; uint32_t at; uint8_t is_ov; } combo_t;
combo_t *ui_home_combo(void);
int ui_home_seq_switches(const combo_t *c);    /* SEQ and ARP (after ARP, REC) switch the white keys (while they are
                                                 * members) */
int ui_home_switch(combo_t *c, int b);  /* b SEQ or ARP switching them: 1 done */
int ui_solo_on(void);                   /* a solo on here: HOME's combination opens in SOLO (its white keys act on what is heard) */
#define UI_LINE_RUNS 12                 /* runs a line of a combination's panel holds at most */
int ui_home_lines(const combo_t *c, g_run_t (*lines)[UI_LINE_RUNS], int *nruns, char (*buf)[48], int max);
void ui_open_home(void);

/* the held buttons' layers (dialogs.md#hold-layers) */
int ui_layer_open(int b);               /* 1 if b has a layer here (then it shows until let go) */
int ui_sel_fav_here(void);              /* SEL + GLO goes to FAVORITES and back here (its layer says so) */
int ui_glo_fav_here(void);              /* GLO + PRESETS picks a favourite once here (GLO's layer says so) */
void ui_layer_close(int b);
void ui_layers_draw(void);

const char *ui_help_page_text(ui_overlay_t *help, char *buf);   /* the help's `1/7` */
/* a question's foot (dialogs.md#questions): the buttons lb (no) and rb (yes) over their answers from ay, the keys'
 * line at the bottom */
void ui_ask_foot(int ay, int bottom, const char *yes, const char *no, const g_run_t *keys, int nk, int lb, int rb);
void ui_seed_draw(void);                /* the body while seeding */
void ui_dlg_poll(void);                 /* the progress bar's time */
ui_overlay_t *ui_overlay_at(int i);
void ui_tap(int b);
void ui_render(void);
extern void (*ui_between_halves)(void); /* the tests': called between a frame's two halves */

int ui_save_all(void);                  /* SAVE: every change to the flash; 0 done */
void ui_save_refs(int uses);            /* YES to UPDATE REFERENCES?: playback paused, SAVE with its own texts */
void ui_ask_storage_full(void);         /* NOT ENOUGH STORAGE TO SAVE or TOO MANY RECORDS TO SAVE, CLEAN UP or BACK */
void ui_revert_all(void);               /* REVERT ALL: the changes dropped, all read again */
void ui_revert_all_ask(void);           /* REVERT ALL's question (SAVE + OCT-, SETTINGS' TOOLS), then ui_revert_all */
void ui_factory_reset_ask(void);        /* SETTINGS' TOOLS: FACTORY RESET's two questions, the erase, the restart */
void ui_save_answer(int a);             /* MEMORY FOR EDITS IS FULL's answer: SAVE NOW (1) */
void ui_save_again(void);               /* SAVE as its tap does (after a CLEAN UP) */
void ui_controller_ask(void);           /* SETTINGS' MIDI CONTROLLER: its questions, then the switch (ui.h) */
void ui_settings_reload(void);          /* the settings record read again (after REVERT) and applied */
void ui_unsaved_refresh(void);          /* ui_unsaved from the edit memory and the settings, DJ's stand moved */
int ui_dj_stand_moved(void);            /* DJ's decks standing otherwise than written, not an edit yet (scr_dj.c) */
void ui_dj_stand_put(void);             /* a save, the decks paused: where they stand put as the stand's edit */
void ui_dj_poll(void);                  /* the main loop, on every screen: DJ's waits while it is live elsewhere */
uint16_t ui_settings_inst(void);        /* the current instrument the settings record keeps (F0:00 with none) */
uint8_t ui_settings_pattern(void);      /* the EDITOR's pattern it keeps (UI_EDITOR_PATTERN: its own, also with none) */
void ui_settings_keep_state(void);      /* SAVE: the current instrument (and the screen) into the record, if changed */
void ui_edit_init(void);                /* the edit memory's hooks into the store */
int ui_edit_save(void);                 /* SAVE: starts writing every change (store_poll writes it); STORE_* */
void ui_progress_pct(const char *text, int (*pct)(void));  /* a progress bar its owner fills, 0-100; input waits */
void ui_progress_close(void);
void ui_edit_drop(void);                /* every change dropped */

/* the settings as SETTINGS lists them (specs/ui/screens/settings.md) */
typedef struct {
    txt_t name;                         /* TX("VOICES"), drawn through T() */
    const txt_t *list;                  /* a list's words (TX); NULL: a number from min to max */
    uint8_t n;                          /* the list's length */
    int16_t min, max, step, def;        /* a list's def: its index */
    uint8_t fmt;                        /* SF_* */
} ui_setting_t;
enum { SF_LIST, SF_DB, SF_HEX, SF_SIGNED, SF_MS, SF_HZ, SF_NUM };
extern const ui_setting_t UI_SETTINGS[S_COUNT];
extern const ui_setting_t UI_MIDI_SETTINGS[S_MIDI_COUNT];
void ui_setting_text(const ui_setting_t *s, int v, char *dst);
void ui_settings_changed(void);         /* a setting changed: unsaved until SAVE */

void ui_screens_register(void);         /* every screen built (screens.c) */
/* HOME's round (ui.c): a screen's place in it (0xFF none), the screen at a place (NULL none, or AUTOMATIONS') */
int ui_round_at(const ui_screen_t *s);
const ui_screen_t *ui_round_screen(int i);
/* AUTOMATIONS (scr_auto.c): each pass's input (ui_poll), recorded or stood in for; 0 idle, 1 recording, 2 playing; its slot */
void ua_input(plat_input_t *in, const plat_input_t *last);
/* the pass's input time (ms), what the knobs' acceleration counts from: the clock as the pass began, or, while an
 * automation plays, the time recorded for the pass it plays (so a turn's steps come out as recorded) */
extern uint32_t ui_in_t;
int ua_state(void);
void ua_record_actions(int on);
int ui_song_play(int song, int pos, int row, int mode);   /* the PLAY action of a song (act.c) */
void ui_play_song_m(uint8_t song, int from, int mode);    /* ui_play_song, mode 1: SONGS' play mode taking hold */
int ui_cut(int on);                     /* CUT on / off (the actions CUT_BEGIN / CUT_END) */
void ui_songs_mode(uint8_t song);       /* SONGS' play mode takes hold for the song */          /* the record mode: 1 ACTIONS, 0 CONTROLS */
void ua_reverted(void);                 /* REVERT ALL: a recording or a playback ends */
void ui_go_back(const ui_screen_t *s);  /* back to s from AUTOMATIONS, as if it had not opened (FX's origin kept) */
int ua_slot(void);
int ua_holds(int s);                    /* slot s holds an automation */
int ua_shortcut(int s, int r);          /* HOME, ARP, a white key: slot s played (r: HOME, ARP, REC, recorded into; 0 refused:
                                         * the combination stays open) */
void ua_end(void);                      /* a recording ends there (HOME + OP6, HOME, ARP, REC), the end's controls out */
const ui_screen_t *ui_power_on_screen(void);    /* SETTINGS' POWER-ON SCREEN */

#endif
