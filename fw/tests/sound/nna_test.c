/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Vasily Kazantsev */
/* NEW NOTE (specs/files/commands.md#new-note): a track's new note cuts its current one, or does what CUT, CON, OFF or
 * FAD (\\xx) on the note's row or a later one says: C-4 on a DX7, D-4 four rows on, === at row 12. Each case looks at
 * C-4's voice as D-4 starts and later: cut, held on, let go, fading out over its ticks; ===, ECx and the stop reach a
 * note in the background; a command on D-4's own row is D-4's, not C-4's.
 *   nna_test DISK */
#include <stdio.h>
#include <string.h>

#include "../../core/play/player.c"

int disk_load(const char *path);
void disk_put(uint8_t kind, uint8_t num, uint8_t sub, const uint8_t *p, uint32_t len);

enum { ROWS = 16, HALVES = 200 };        /* (a row 120 ms: 20.7 halves; 1.16 s) */
typedef struct { int row, note, cart, slot, vol, ncmd; uint8_t cmd[2][2]; } cell_t;

static uint8_t pats[3][256], songs[3][100];   /* (disk_put keeps the bytes in place: one each) */
static int16_t audio[HALVES][512];

/* pattern 0x40 + k, one track of the cells given (in row order), and song 0x40 + k playing it once */
static void make(int k, const cell_t *c, int n)
{
    int at = 5, row = 0, i;
    uint8_t *pat = pats[k], *song = songs[k];
    memset(pat, 0, 256);
    pat[0] = 1;
    pat[1] = ROWS - 1;
    pat[3] = 1;
    for (i = 0; i < n; i++) {
        int skip = c[i].row - row;
        pat[at++] = (uint8_t)((c[i].note ? 0x80 : 0) | (c[i].cart >= 0 ? 0x60 : 0) | (c[i].vol >= 0 ? 0x10 : 0) |
                              (c[i].ncmd ? 0x08 : 0) | (skip < 7 ? skip : 7));
        if (c[i].note)
            pat[at++] = (uint8_t)c[i].note;
        if (c[i].cart >= 0) {
            pat[at++] = (uint8_t)c[i].cart;
            pat[at++] = (uint8_t)c[i].slot;
        }
        if (c[i].vol >= 0)
            pat[at++] = (uint8_t)c[i].vol;
        if (c[i].ncmd == 1) {
            pat[at++] = c[i].cmd[0][0];
            pat[at++] = c[i].cmd[0][1];
        } else if (c[i].ncmd > 1) {
            int j;
            pat[at++] = 0xFF;
            pat[at++] = (uint8_t)c[i].ncmd;
            for (j = 0; j < c[i].ncmd; j++) {
                pat[at++] = c[i].cmd[j][0];
                pat[at++] = c[i].cmd[j][1];
            }
        }
        if (skip >= 7)                   /* (7: the skip in a byte of its own, the cell's last) */
            pat[at++] = (uint8_t)skip;
        row = c[i].row + 1;
    }
    pat[at++] = 0;
    disk_put(REC_PATTERN, (uint8_t)(0x40 + k), 0, pat, (uint32_t)at);
    memset(song, 0, 100);
    song[12] = 125;
    song[14] = 6;
    song[15] = 4;
    song[16] = 50;
    song[17] = 2 | 1;                    /* linear slides, STOP at the end */
    song[19] = 64;
    song[21] = (uint8_t)(0x40 + k);
    song[24] = 0xF7;
    memset(song + 25, 0xFF, 5);
    song[30] = 0x80;
    disk_put(REC_SONG, (uint8_t)(0x40 + k), 0, song, 23 + 64 + 8);
}


static int fails;
static void check(const char *what, int ok)
{
    printf("nna: %s %s\n", ok ? "ok    " : "FAILED", what);
    fails += !ok;
}

static int v0, age0;
static int layers(int gen, int held)     /* the track's voices of note gen sounding (held ones only: held) */
{
    int i, n = 0;
    for (i = 0; i < (int)PL_NV; i++)
        n += pl_v[i].use == PV_SONG && pl_v[i].who == 0 && pl_v[i].gen == gen && !pl_v[i].cut && (!held || pl_v[i].held);
    return n;
}
static int alive(void)                   /* C-4's voice still C-4's, sounding (not cut) */
{
    return pl_v[v0].use == PV_SONG && (int)pl_v[v0].age == age0 && !pl_v[v0].cut;
}
/* the song from its start to half `to`; C-4's voice taken at half 60 (row 2) */
static int hnow;
static void more(int to)                 /* the run on to half `to` */
{
    int i;
    for (; hnow < to; hnow++) {
        player_audio(audio[hnow % HALVES], 256);
        if (hnow == 60)
            for (i = 0; i < (int)PL_NV; i++)
                if (pl_v[i].use == PV_SONG && pl_v[i].who == 0 && pl_v[i].note == 60) {
                    v0 = i;
                    age0 = (int)pl_v[i].age;
                }
    }
}
static void run(const cell_t *c, int n, int to)
{
    make(0, c, n);
    player_init();
    player_play_song(0x40, 0, 0);
    v0 = -1;
    hnow = 0;
    more(to);
}
#define C4(n, c0, v) {0, 60, 0xF0, 0, 0x7F, n, {{c0, v}}}
#define D4(n, c0, v) {4, 62, -1, 0, -1, n, {{c0, v}}}
#define AT(r, n, c0, v) {r, 0, -1, 0, -1, n, {{c0, v}}}
#define OFF12 {12, REC_NOTE_OFF, -1, 0, -1, 0, {{0}}}

int main(int argc, char **argv)
{
    if (argc < 2 || disk_load(argv[1])) {
        printf("nna_test DISK\n");
        return 2;
    }
    {   /* (a row 6 ticks of 20 ms, 20.7 halves: D-4 at half ~83, === at ~248) */
        const cell_t plain[3] = {C4(0, 0, 0), D4(0, 0, 0), OFF12};
        const cell_t cut[3] = {C4(1, 0xD4, 0), D4(0, 0, 0), OFF12};
        const cell_t con[3] = {C4(1, 0xD5, 0), D4(0, 0, 0), OFF12};
        const cell_t conl[4] = {C4(0, 0, 0), AT(2, 1, 0xD5, 0), D4(0, 0, 0), OFF12};
        const cell_t off[3] = {C4(1, 0xD6, 0), D4(0, 0, 0), OFF12};
        const cell_t fad[3] = {C4(1, 0xD7, 8), D4(0, 0, 0), OFF12};
        const cell_t own[3] = {C4(0, 0, 0), D4(1, 0xD5, 0), OFF12};
        const cell_t ec[4] = {C4(1, 0xD5, 0), D4(0, 0, 0), AT(8, 1, 0x0E, 0xC0), OFF12};
        run(plain, 3, 70);
        check("C-4 sounds before D-4", v0 >= 0 && alive() && pl_v[v0].held);
        run(plain, 3, 90);
        check("no command: D-4 cuts C-4", !alive());
        run(cut, 3, 90);
        check("CUT: D-4 cuts C-4", !alive());
        run(con, 3, 90);
        check("CON: C-4 held on under D-4", alive() && pl_v[v0].held);
        {   /* 256 notes on, the track's count has come round to C-4's: it stays in the background, never the new note's */
            int k, ok = 1;
            for (k = 0; k < 256; k++) {
                pl_track_nna(0);
                pl_ch[0].gen++;
                pl_ch[0].nna = 0;
                ok &= alive() && pl_v[v0].held && pl_v[v0].gen != pl_ch[0].gen;
            }
            check("CON: C-4 held on through 256 more notes, never taken for the track's new one", ok);
        }
        run(con, 3, 240);
        check("CON: C-4 still held at row 11", alive() && pl_v[v0].held);
        run(con, 3, 260);
        check("CON: === lets the background C-4 go", pl_v[v0].use != PV_SONG || (int)pl_v[v0].age != age0 ||
              !pl_v[v0].held);
        run(conl, 4, 90);
        check("CON on a later row (2): C-4 held on", alive() && pl_v[v0].held);
        run(off, 3, 90);
        check("OFF: C-4 let go, ringing out", alive() && !pl_v[v0].held);
        run(fad, 3, 90);
        check("FAD \\08: C-4 held, fading", alive() && pl_v[v0].held && (pl_v[v0].acc & PL_ACC_FADE) &&
              pl_v[v0].lcut > 0 && pl_v[v0].lcut < 8);
        {
            int32_t g0 = pl_v[v0].gain;
            run(fad, 3, 95);
            check("FAD \\08: its level going down", alive() && pl_v[v0].gain < g0);
        }
        run(fad, 3, 120);
        check("FAD \\08: gone after 8 ticks (160 ms)", !alive());
        {   /* a TB-303's note (SLD: held to the next): NEW NOTE does nothing there; a DX7 note after it cuts it, its CON dropped */
            const cell_t tb[3] = {{0, 60, 0xFA, 0, 0x7F, 2, {{0xC1, 0}, {0xD5, 0}}}, {4, 62, 0xF0, 0, -1, 0, {{0}}}, OFF12};
            run(tb, 3, 70);                  /* (SLD: its gate open until the next note) */
            check("TB-303 with CON: its note sounds before D-4", v0 >= 0 && alive() && pl_v[v0].engine == EN_TB);
            more(90);
            check("TB-303 with CON: a DX7 D-4 after it cuts it (NEW NOTE does nothing on a TB-303)", !alive());
        }
        run(own, 3, 90);
        check("CON on D-4's own row is D-4's: C-4 cut", !alive());
        run(ec, 4, 160);
        check("CON then EC0 at row 8: C-4 held before row 8", alive() && pl_v[v0].held);
        run(ec, 4, 180);
        check("CON then EC0 at row 8: the background C-4 cut", !alive());
    }
    {   /* a FUSION note (the demo disk's A5: a drum kit) */
        const cell_t fus[3] = {{0, 60, 0xA5, 0, 0x7F, 0, {{0}}}, D4(0, 0, 0), OFF12};
        const cell_t fcon[3] = {{0, 60, 0xA5, 0, 0x7F, 1, {{0xD5, 0}}}, D4(0, 0, 0), OFF12};
        int g, n;
        run(fus, 3, 70);
        g = pl_ch[0].gen;
        n = layers(g, 0);
        more(90);
        check("FUSION: the next note cuts every layer", n > 0 && pl_ch[0].gen != g && layers(g, 0) == 0);
        run(fcon, 3, 70);
        g = pl_ch[0].gen;
        n = layers(g, 1);
        more(90);
        check("FUSION, CON in the song's cell: every layer held on", n > 0 && pl_ch[0].gen != g && layers(g, 1) == n);
    }
    printf("nna: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
