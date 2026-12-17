/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* The punch-ins played live (ui_punch.h). */
#include "ui_core.h"
#include "ui_punch.h"
#include "../play/player.h"
#include "act.h"

const txt_t UI_PUNCH_NAME[16] = {TX("LOOP 1/4"), TX("LOOP 1/8"), TX("LOOP 1/16"), TX("LOOP 1/32"), TX("STUTTER 1/16T"),
                                 TX("BIT CRUSH"), TX("GATE 1/16"), TX("GATE 1/32"), TX("LOW-PASS SWEEP"), TX("HIGH-PASS SWEEP"),
                                 TX("ECHO THROW"), TX("REVERB SWELL"), TX("REVERSE"), TX("HALF SPEED"), TX("TAPE STOP"),
                                 TX("VINYL STOP")};
const txt_t UI_PUNCH_CHIP[16] = {TX("LOOP 1/4"), TX("LOOP 1/8"), TX("LOOP 1/16"), TX("LOOP 1/32"), TX("STUTTER"), TX("BIT CRUSH"),
                                 TX("GATE 1/16"), TX("GATE 1/32"), TX("LP SWEEP"), TX("HP SWEEP"), TX("ECHO THRW"), TX("REV SWELL"),
                                 TX("REVERSE"), TX("HALF SPD"), TX("TAPE STOP"), TX("VINYL STP")};

static struct { int8_t k; uint8_t kept; } pin = {-1, 0};

/* the actions PUNCH_BEGIN, PUNCH_HOLD, PUNCH_END (act.c): p[0] the punch-in; END's p[1] 1: replaced by the next
 * BEGIN (no let-go of its own: the next press replaces it, as by hand) */
int ui_punch_act(int id, const uint8_t *p)
{
    int k = p[0];
    if (k > 15) return ACT_NOTMET;
    if (id == A_PUNCH_BEGIN) {
        if (pin.k == k && !pin.kept) return ACT_SKIP;
        player_punch(k, 1);                                         /* (another running is replaced) */
        pin.k = (int8_t)k;
        pin.kept = 0;
    } else if (pin.k != k) return ACT_SKIP;
    else if (id == A_PUNCH_HOLD) {
        if (pin.kept) return ACT_SKIP;
        pin.kept = 1;
        ui_toast(ui_txt_t(TX("# HELD ON: ITS KEY STOPS IT"), T(UI_PUNCH_NAME[k])));
    } else {
        if (!p[1]) player_punch(k, 0);
        pin.k = -1;
        pin.kept = 0;
    }
    ui_dirty();
    return ACT_OK;
}
static void end_of(int k, int replaced) { uint8_t a[2] = {(uint8_t)k, (uint8_t)replaced}; act(A_PUNCH_END, a, 2); }
void ui_punch_down(int k)
{
    if (k < 0 || k > 15) return;
    if (pin.k == k && pin.kept) { end_of(k, 0); return; }         /* its own key again: off */
    if (pin.k >= 0 && pin.k != k) end_of(pin.k, 1);                /* (another running: replaced, its end written) */
    uint8_t a[1] = {(uint8_t)k};
    act(A_PUNCH_BEGIN, a, 1);
}
void ui_punch_up(int k) { if (pin.k == k && !pin.kept) end_of(k, 0); }
void ui_punch_off(void) { if (pin.k >= 0) end_of(pin.k, 0); }
int ui_punch_arp(void)
{
    if (pin.k < 0 || pin.kept) return 0;
    uint8_t a[1] = {(uint8_t)pin.k};
    act(A_PUNCH_HOLD, a, 1);
    return 1;
}
int ui_punch_now(void) { return pin.k; }
int ui_punch_kept(void) { return pin.k >= 0 && pin.kept; }
void ui_punch_leds(uint8_t *keys)
{
    for (int t = 0; t < 16; t++) keys[UI_WHITE[t]] = (uint8_t)(pin.k == t ? LV_FULL : t % 4 == 0 ? LV_DIM : 0);
}
