/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: renders of our screens (firmware/src/eq_ui.c) on tests/ui_test.c's stub display, buttons and knobs.
 *   eq_render OUTDIR      writes OUTDIR/<scene>.ppm (equator-fm/build-firmware.sh screens makes PNGs of them)
 * Each scene is driven through the controls, as on the FM-1. */
#include <time.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#define UI_TEST_NO_MAIN 1
#include "ui_test.c"
#include "../firmware/src/eq_ui.c"

static const char *out_dir;

static void eq_frame_host(void)
{
    host_ticks += 16000u;
    fm1_ms += 16u;
    eq_input();
    eq_draw();
}
static void eq_turn_host(uint32_t role, int32_t d)
{
    host_enc[panel.enc[role] % 7u] += d * panel.dir[role];
    eq_frame_host();
}
static void eq_tap(uint32_t b)
{
    fm1_in.buttons |= 1u << panel.btn[b];
    host_pressed |= 1u << panel.btn[b];
    eq_frame_host();
    fm1_in.buttons &= ~(1u << panel.btn[b]);
    eq_frame_host();
}
static void eq_white(uint32_t k)                           /* white key k (0..15) tapped */
{
    host_notes |= 1u << EQ_WHITE[k];
    host_ticks += 400000u;                                  /* (0.4 s apart: no double tap) */
    eq_frame_host();
}
static void eq_blocks(uint32_t n)                          /* audio: n blocks of 32 */
{
    static int32_t out[64];
    while (n--) mix_block(out, 32u);
}
static void eq_rec_hold(void)                              /* REC held 0.8 s, then let go */
{
    uint32_t k;
    fm1_in.buttons |= 1u << panel.btn[B_REC];
    for (k = 0; k < 50u; k++) eq_frame_host();
    fm1_in.buttons &= ~(1u << panel.btn[B_REC]);
    eq_frame_host();
}
/* the song as the build before 12-byte steps saved it (version 2: 48 slots of 8-byte steps, 4 lanes, the slots
 * given here in reverse), into slot s, on the host's flash */
static int eq_write_v2(uint32_t s)
{
    uint32_t a, k, t, i;
    int used[EQF_AREAS] = {0}, rc = 0;
    eqf_hdr_t h;
    eq_seqh_t h2[EQF_SEQS2];
    uint8_t pseq[EQ_PARTS][EQ_TRACKS];
    uint16_t nev = 0;
    for (k = 0; k < EQF_SLOTS; k++)
        if (eqf.area[k] >= 0)
            used[eqf.area[k]] = 1;
    for (a = 0; a < EQF_AREAS && used[a]; a++)
        ;
    eqf.at = EQF_BASE[a];
    for (k = 0; k < 7u; k++)
        eqf_erase(eqf.at + k * EQF_SECT);
    eqf.n = 0;
    eqf.crc = 0xFFFFFFFFu;
    memcpy(pseq, eqs.pseq, sizeof pseq);
    for (k = 0; k < EQF_SEQS2; k++)
        h2[k].track = EQ_FREE;
    for (k = 0; k < EQ_SEQS; k++)                       /* our slot k as their slot 47 - k */
        h2[EQF_SEQS2 - 1u - k] = eq_seqh[k];
    for (i = 0; i < EQ_PARTS; i++)
        for (t = 0; t < EQ_TRACKS; t++)
            eqs.pseq[i][t] = (uint8_t)(EQF_SEQS2 - 1u - pseq[i][t]);
    rc |= eqf_put(&eqs, sizeof eqs);
    memcpy(eqs.pseq, pseq, sizeof pseq);
    rc |= eqf_put(&song.g[G_BPM], 2);
    for (t = 0; t < EQ_TRACKS; t++) {
        int16_t env[4] = {trk[t].p[P_ATK], trk[t].p[P_DEC], trk[t].p[P_REL], trk[t].p[P_SUS]};
        rc |= eqf_put(env, sizeof env);
    }
    rc |= eqf_put(h2, sizeof h2);
    for (k = 0; k < EQF_SEQS2; k++)                     /* (in their slots' order, as that build saved them) */
        if (h2[k].track != EQ_FREE) {
            const eq_step_t *q = eq_steps[EQF_SEQS2 - 1u - k];
            for (i = 0; i < h2[k].len; i++) {
                uint8_t b[8];
                memcpy(b, &q[i], 8);                       /* (melodic: note .. chord, then 3 bytes that were kept bits) */
                if (!eq_inst_melodic(eqs.instr[h2[k].track])) {
                    uint32_t l;
                    for (l = 0; l < 4u; l++) {             /* (bits 9-15 were a kept melodic step: noise to drop) */
                        uint16_t v = (uint16_t)((q[i].lane[l] & 0x1FFu) | 0xA400u);
                        b[2u * l] = (uint8_t)v;
                        b[2u * l + 1u] = (uint8_t)(v >> 8);
                    }
                } else {
                    b[5] = 0x5A;
                }
                rc |= eqf_put(b, 8);
            }
        }
    rc |= eqf_put(&nev, 2);
    if (eqf.n % 256u)
        eqf_prog(eqf.at + EQF_PAY + eqf.n / 256u * 256u, eqf.page, eqf.n % 256u);
    memset(&h, 0, sizeof h);
    h.magic = EQF_MAGIC;
    h.ver = 2;
    h.slot = (uint16_t)s;
    h.seq = eqf.top + 1u;
    h.len = eqf.n;
    h.crc = ~eqf.crc;
    h.size_eqs = sizeof eqs;
    h.hcrc = eqf_hcrc(&h);
    eqf_prog(eqf.at, &h, sizeof h);
    eqf_scan();
    return rc;
}
/* the song by what plays (each part's sequences, whatever their slots), the tempo and the envelopes */
static uint32_t eq_snap_play(void)
{
    uint32_t c, p, t;
    uint8_t keep[EQ_PARTS][EQ_TRACKS];
    memcpy(keep, eqs.pseq, sizeof keep);
    memset(eqs.pseq, 0, sizeof eqs.pseq);
    c = eqf_crc_add(~0u, &eqs, sizeof eqs);
    memcpy(eqs.pseq, keep, sizeof keep);
    for (p = 0; p < EQ_PARTS; p++)
        for (t = 0; t < EQ_TRACKS && ((eqs.used >> p) & 1u); t++) {
            const eq_seqh_t *h = &eq_seqh[eqs.pseq[p][t]];
            c = eqf_crc_add(c, h, sizeof *h);
            c = eqf_crc_add(c, eq_steps[eqs.pseq[p][t]], h->len * sizeof(eq_step_t));
        }
    c = eqf_crc_add(c, &song.g[G_BPM], 2);
    for (t = 0; t < EQ_TRACKS; t++)
        c = eqf_crc_add(c, &trk[t].p[P_ATK], 2);
    return c;
}
static void eq_hold(uint32_t k, int down)                   /* white key k held or let go, the audio after it */
{
    if (down) fm1_in.notes |= 1u << EQ_WHITE[k];
    else fm1_in.notes &= ~(1u << EQ_WHITE[k]);
    eq_frame_host();
    eq_blocks(4u);
    eq_frame_host();
}
static void eq_audio_to(uint32_t step)                      /* audio until the song is at `step` */
{
    uint32_t cap = 200000u;                                 /* (never forever) */
    while (eqp.run && eqp.tick < step && --cap) eq_blocks(1u);
    eq_frame_host();
}
static void eq_shot(const char *name)
{
    char path[512];
    uint32_t i;
    FILE *f;
    snprintf(path, sizeof path, "%s/%s.ppm", out_dir, name);
    f = fopen(path, "wb");
    if (!f) { perror(path); return; }
    fprintf(f, "P6 240 240 255\n");
    for (i = 0; i < 240u * 240u; i++) {
        uint16_t v = host_screen[i];
        uint16_t c = (uint16_t)((v >> 8) | (v << 8));       /* (stored byte-swapped, as the panel takes it) */
        uint8_t rgb[3] = {(uint8_t)(((c >> 11) & 31u) * 255u / 31u), (uint8_t)(((c >> 5) & 63u) * 255u / 63u),
                          (uint8_t)((c & 31u) * 255u / 31u)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("  %s  scr %u part %u row %u cur %u\n", name, eq.scr, eq.part, eq.row, eq.cur);
}

int main(int argc, char **argv)
{
    uint32_t k;
    out_dir = argc > 1 ? argv[1] : ".";
    ui_power_on();
    panel = PANEL_DEFAULT;
    song.g[G_BPM] = 120;
    eq_frame_host();
    eq_shot("01_song_new");

    fm1_in.buttons |= 1u << panel.btn[B_HOME];                /* HOME held: the labels */
    for (k = 0; k < 30u; k++) eq_frame_host();
    eq_shot("02_song_labels");
    fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
    eq_frame_host();

    eq_turn_host(EN_K4, 1);                                    /* ④ to "+": Add block */
    eq_shot("03_song_add");
    eq_tap(B_OCTUP);
    eq_shot("04_pick_add_block");
    eq_tap(B_OCTUP);                                           /* New part */
    eq_shot("05_pick_new_part");
    eq_tap(B_OCTUP);                                           /* Blank part: B, opens its Part screen */
    eq_tap(B_OCTDN);

    eq_turn_host(EN_K4, 1);                                    /* another block: Copy Part A, as C */
    eq_tap(B_OCTUP);
    eq_tap(B_OCTUP);
    eq_turn_host(EN_K4, 2);
    eq_tap(B_OCTUP);
    eq_tap(B_OCTDN);
    for (k = 0; k < 5u; k++) {                                 /* five more blocks of part A */
        eq_turn_host(EN_K4, 8);
        eq_tap(B_OCTUP);
        eq_turn_host(EN_K4, 1);
        eq_tap(B_OCTUP);
    }
    eq_turn_host(EN_K4, -4);
    eq_turn_host(EN_K1, -18);                                  /* 102 BPM, 6/8 */
    eq_turn_host(EN_K2, 2);
    eq_turn_host(EN_SELECT, 3);                                /* jogged 3 bars in */
    eq_shot("06_song_blocks");
    eq_turn_host(EN_K3, 3);                                    /* ③ past the parts: + New part */
    eq_shot("07_song_pend_new");
    eq_turn_host(EN_K3, 1);                                    /* - Remove block */
    eq_shot("08_song_pend_remove");
    eq_tap(B_OCTUP);
    eq_shot("09_song_removed");
    {                                                          /* OCT+ held + ④: block 4 (C) moves 2 left */
        uint32_t i;
        printf("  move block: before");
        for (i = 0; i < eqs.nblock; i++) printf(" %c", 'A' + eqs.block[i]);
        fm1_in.buttons |= 1u << panel.btn[B_OCTUP];
        host_pressed |= 1u << panel.btn[B_OCTUP];
        eq_frame_host();
        eq_turn_host(EN_K4, -2);
        eq_shot("09b_song_move_block");
        fm1_in.buttons &= ~(1u << panel.btn[B_OCTUP]);
        eq_frame_host();
        printf(", after");
        for (i = 0; i < eqs.nblock; i++) printf(" %c", 'A' + eqs.block[i]);
        printf(" (selected %u, scr %u: still the Song screen)\n", eq.cur + 1u, eq.scr);
        fm1_in.buttons |= 1u << panel.btn[B_OCTUP];             /* and back */
        host_pressed |= 1u << panel.btn[B_OCTUP];
        eq_frame_host();
        eq_turn_host(EN_K4, 2);
        fm1_in.buttons &= ~(1u << panel.btn[B_OCTUP]);
        eq_frame_host();
    }
    eq_tap(B_EDIT);                                            /* EDIT on a block: Change part */
    eq_turn_host(EN_K4, 2);
    eq_shot("10_pick_change");
    eq_tap(B_OCTDN);

    /* the Part and Sequence screens */
    eq_turn_host(EN_K4, -10);                                  /* block 1 (part A): into its Part screen */
    eq_tap(B_OCTUP);
    eq_shot("13_part");
    eq_tap(B_OCTUP);                                           /* track 1, Felt kit: the Instrument page first */
    eq_shot("13b_track_inst_first");
    eq_tap(B_SEQ);                                             /* SEQ: the Sequence page */
    for (k = 0; k < 16u; k += 4u) eq_white(k);                 /* kick on the beats */
    eq_turn_host(EN_K2, 16);                                   /* 32 steps */
    eq_turn_host(EN_K3, 3);                                    /* the hat lane */
    for (k = 0; k < 16u; k += 2u) eq_white(k);
    eq_shot("14_seq_kit");
    eq_turn_host(EN_K4, 1);                                    /* the second row of 16 */
    eq_white(3);
    eq_shot("15_seq_kit_row2");
    eq_tap(B_OCTUP);                                           /* OCT+: the row's first hat (step 20), up 5, down 2 */
    eq_turn_host(EN_K3, 5);
    eq_shot("15b_seq_kit_pitch");
    eq_turn_host(EN_K3, -7);
    printf("  drum pitch: edit %u step %u lane %u pitch %d (-2), lv %u\n", eq.edit, eq.cursor + 1u, eq.lane,
           (int)EQ_PIT(eq_q()[eq.cursor].lane[eq.lane]), (unsigned)EQ_LV(eq_q()[eq.cursor].lane[eq.lane]));
    eq_turn_host(EN_K3, 2);
    eq_turn_host(EN_K2, -3);                                   /* ② the lane: kick */
    eq_turn_host(EN_K3, 3);                                    /* (no kick on step 20: nothing changes) */
    printf("  drum pitch: lane %u, kick step 20 %04x, hat %04x\n", eq.lane, eq_q()[19].lane[0], eq_q()[19].lane[3]);
    eq_turn_host(EN_K2, 3);
    eq_tap(B_OCTDN);
    eq_tap(B_OCTDN);
    eq_turn_host(EN_K4, 1);                                    /* track 2, Mallet */
    eq_turn_host(EN_K3, -2);                                   /* part A: 2 bars */
    eq_shot("16_part_bars");
    eq_tap(B_OCTUP);
    eq_tap(B_SEQ);
    eq_white(0); eq_white(3); eq_white(6);                     /* three notes */
    host_notes |= 1u << EQ_WHITE[9]; host_ticks += 400000u; eq_frame_host();   /* a note, then a tie: double tap */
    host_notes |= 1u << EQ_WHITE[11]; host_ticks += 400000u; eq_frame_host();
    host_notes |= 1u << EQ_WHITE[11]; host_ticks += 100000u; eq_frame_host();
    eq_turn_host(EN_K2, -4);                                   /* 12 steps */
    eq_shot("17_seq_mallet");
    eq_tap(B_OCTUP);                                           /* OCT+: down into the step, step 1, up a fifth */
    eq_turn_host(EN_K3, 7);
    eq_shot("18_seq_edit");
    eq_turn_host(EN_K4, 3);
    eq_turn_host(EN_K3, -14);
    eq_shot("19_seq_edit_low");
    fm1_in.buttons |= 1u << panel.btn[B_HOME];                /* labels */
    for (k = 0; k < 30u; k++) eq_frame_host();
    eq_shot("20_seq_edit_labels");
    fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
    eq_frame_host();
    eq_tap(B_OCTDN);                                           /* OCT-: back up to the row */
    printf("  step edit: OCT- leaves it, scr %u (seq %u) edit %u\n", eq.scr, EQ_SEQ, eq.edit);
    eq_turn_host(EN_PRESET, 3);                                /* P off the Instrument page: nothing */
    eq_tap(B_ENV);                                             /* ENV: the Instrument page */
    eq_turn_host(EN_PRESET, 2);                                /* P: Mallet -> Organ -> Pad */
    eq_turn_host(EN_ALGO, 2);                                  /* A: Ney */
    eq_shot("21_inst_pad");
    eq_tap(B_OCTDN);
    {                                                          /* SEQ held on the Part screen: Copy sequence, to C */
        uint32_t i, n = 0, was = eqs.pseq[2][1];
        fm1_in.buttons |= 1u << panel.btn[B_SEQ];
        for (k = 0; k < 50u; k++) eq_frame_host();
        fm1_in.buttons &= ~(1u << panel.btn[B_SEQ]);
        eq_frame_host();
        eq_shot("22_copy_or_link");
        eq_tap(B_OCTUP);                                   /* Copy to a part */
        eq_turn_host(EN_K4, 1);
        eq_shot("22a_copy_seq");
        eq_tap(B_OCTUP);
        for (i = 0; i < EQ_STEPS; i++) n += eq_steps[eqs.pseq[2][1]][i].m.note > EQ_TIE;
        printf("  copy sequence: track 2 of A to C: notes there %u (want 4), len %u (want %u), slot kept %u, scr %u (%s)\n",
               n, eq_seqh[eqs.pseq[2][1]].len, eq_seqh[eqs.pseq[0][1]].len, eqs.pseq[2][1] == was, eq.scr, eq.msg);
    }
    fm1_in.buttons |= 1u << panel.btn[B_SCL];                 /* SCL held: mute tracks 2 and 4 */
    eq_frame_host();
    eq_white(1); eq_white(3);
    fm1_in.buttons &= ~(1u << panel.btn[B_SCL]);
    eq_frame_host();
    eq_shot("22_part_muted");
    eq_tap(B_OCTDN);

    eq_tap(B_GLO);                                             /* a GLO tap: Felucca's menu */
    for (k = 0; k < 3u; k++) eq_frame_host();
    printf("  GLO tap: menu %u, display rows %u (", ui.menu, mtab_rows(MTAB_DISPLAY));
    for (k = 0; k < mtab_rows(MTAB_DISPLAY); k++)
        printf("%s%s", k ? ", " : "", MI_NAME[mtab_row(MTAB_DISPLAY, k)]);
    printf(")\n");
    eq_shot("11_felucca_menu");
    {
        uint32_t v, id, nk, nb;
        ui.menu_sel = MI_LEDS;
        ui.menu = 0;
        eq_leds();                                     /* (its led_pos_init once; then a made-up matrix, every LED its */
        ui.menu = 1;                                   /* own place: the host's key map is a stub, as in v156_test) */
        for (id = 0; id < 41u; id++)
            led_pos[id] = (uint8_t)((id / 4u) << 3 | (1u + id % 4u));
        for (v = 0; v < LEDS_ROWS; v++) {
            menu_put(MI_LEDS, v);
            if (v == 6u) {
                ui.force = 1;
                eq_frame_host();
                eq_shot("11b_menu_leds_text");
            }
            ui.menu = 0;                               /* (our LEDs, the menu shut for a moment) */
            eq_leds();
            ui.menu = 1;
            for (nk = nb = 0, id = 0; id < 41u; id++)
                if ((fm1_led_dim[led_pos[id] >> 3] >> (led_pos[id] & 7u)) & 1u) {
                    nk += id >= 14u;
                    nb += id < 14u;
                }
            printf("  LEDS %-7s: get %u, glow buttons %u keys %u\n", LEDS_ROW_N[v], menu_get(MI_LEDS), nb, nk);
        }
        menu_put(MI_LEDS, 2u);                         /* back to DIM HI */
        ui.menu_sel = MI_COLOR;
    }
    eq_tap(B_HOME);                                            /* HOME closes it: our Song screen again */
    for (k = 0; k < 3u; k++) eq_frame_host();
    eq_shot("12_menu_closed");

    /* playback: the audio's blocks driven here (32 samples each) */
    eq_tap(B_PLAY);                                            /* a double tap: the song on a loop */
    eq_tap(B_PLAY);
    for (k = 0; k < 20u * div_samples(EQ_DIV16) / 32u; k++) events_block(32u);   /* 20 steps */
    eq_frame_host();
    printf("  playing %u loop %u tick %u notes %u %u %u %u\n", eqp.run, eqp.loop, eqp.tick,
           eqp.nn[0], eqp.nn[1], eqp.nn[2], eqp.nn[3]);
    eq_shot("23_song_loop");
    {                                                          /* S while playing: the playhead jumps by bars */
        uint32_t t0 = eqp.tick, t1, t2;
        eq_turn_host(EN_SELECT, 2);
        t1 = eqp.tick;
        eq_turn_host(EN_SELECT, -1);
        t2 = eqp.tick;
        printf("  jog while playing: tick %u -> S+2 %u -> S-1 %u (bar %u steps), still playing %u\n", t0, t1, t2,
               eq_spb(), eqp.run);
    }
    eq_tap(B_PLAY);                                            /* stop: Play goes on from here */
    eq_frame_host();
    eq_shot("24_song_stopped");
    eq_tap(B_OCTUP);                                           /* the part playing there, track 1's sequence */
    eq_tap(B_OCTUP);
    eq_tap(B_SEQ);
    eq_tap(B_PLAY);
    for (k = 0; k < 5u * div_samples(EQ_DIV16) / 32u + 8u; k++) events_block(32u);
    eq_frame_host();
    {
        uint32_t t, v, on = 0;
        for (t = 0; t < 4u; t++)
            for (v = 0; v < NVOICE; v++)
                on += trk[t].v[v].active;
        printf("  part tick %u, voices active %u, track 1 engine %u preset %u, track 3 engine %u\n",
               eqp.tick, on, trk[0].engine, trk[0].preset, trk[2].engine);
    }
    eq_shot("25_seq_playhead");
    eq_tap(B_PLAY);

    /* the track's pages: S */
    eq_turn_host(EN_SELECT, 1);                                /* Feel: on the first kick */
    eq_turn_host(EN_K3, 1);                                    /* Accent */
    eq_turn_host(EN_K4, 4);                                    /* step 5: Ghost */
    eq_turn_host(EN_K3, -1);
    eq_turn_host(EN_K1, 4);                                    /* swing 54% */
    eq_shot("26_feel");
    eq_turn_host(EN_SELECT, 1);                                /* Rolls */
    eq_turn_host(EN_K3, 3);                                    /* step 5: Flam */
    eq_white(8);                                               /* step 9: Ratchet over 2 steps */
    eq_turn_host(EN_K3, 1);
    eq_turn_host(EN_K1, 2);
    eq_shot("27_rolls");
    eq_turn_host(EN_K2, 3);                                    /* the hat lane: one of each */
    for (k = 1; k < 8u; k++) {
        eq_white(2u * k);
        eq_turn_host(EN_K3, (int32_t)k + 1);
    }
    eq_shot("28_rolls_hat");
    eq_tap(B_PLAY);                                            /* they play */
    {
        uint32_t most = 0, hits = 0, was = 0;
        for (k = 0; k < 16u * div_samples(EQ_DIV16) / 32u; k++) {
            events_block(32u);
            most = eq_nev[0] > most ? eq_nev[0] : most;
            hits += eq_nev[0] < was;                       /* (a queued hit played) */
            was = eq_nev[0];
        }
        printf("  rolls: tick %u, most queued %u, blocks a queued hit played in %u\n", eqp.tick, most, hits);
    }
    eq_tap(B_PLAY);
    eq_tap(B_ENV);                                             /* ENV: the Instrument page */
    eq_turn_host(EN_K1, 20);
    eq_shot("29_inst");
    fm1_in.buttons |= 1u << panel.btn[B_HOME];
    for (k = 0; k < 30u; k++) eq_frame_host();
    eq_shot("30_inst_labels");
    fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
    for (k = 0; k < 3u; k++) eq_frame_host();

    /* chords: track 3 (Organ) plays C F G A */
    eq_tap(B_OCTDN);
    eq_turn_host(EN_K4, 2);
    eq_tap(B_OCTUP);
    eq_tap(B_SEQ);
    eq_white(0); eq_white(4); eq_white(8); eq_white(12);
    eq_tap(B_OCTUP);
    eq_turn_host(EN_K4, 4); eq_turn_host(EN_K3, 5);           /* F */
    eq_turn_host(EN_K4, 4); eq_turn_host(EN_K3, 7);           /* G */
    eq_turn_host(EN_K4, 4); eq_turn_host(EN_K3, -3);          /* low A */
    eq_tap(B_OCTDN);
    eq_turn_host(EN_SELECT, 1);                                /* Chord, on the first note */
    eq_turn_host(EN_K3, 1);                                    /* Auto */
    eq_shot("31_chord_auto");
    eq_turn_host(EN_K4, 12);                                   /* the A: Auto too */
    eq_turn_host(EN_K3, 1);
    eq_shot("32_chord_auto_a");
    eq_turn_host(EN_K4, -8);                                   /* the F: maj 9 */
    eq_turn_host(EN_K3, 14);
    for (k = 0; k < 4u; k++) events_block(32u);                /* (its audition) */
    {
        uint32_t v, on = 0;
        for (v = 0; v < NVOICE; v++)
            on += trk[2].v[v].active;
        printf("  chord audition: track 3 voices %u\n", on);
    }
    eq_shot("33_chord_maj9");
    fm1_in.buttons |= 1u << panel.btn[B_HOME];
    for (k = 0; k < 30u; k++) eq_frame_host();
    eq_shot("34_chord_labels");
    fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
    for (k = 0; k < 3u; k++) eq_frame_host();
    {                                                          /* OCT+: the maj 9 as a custom chord, its notes moved */
        uint8_t n[6];
        uint32_t nn, j;
        const eq_step_t *s = &eq_q()[eq.cursor];
        eq_tap(B_OCTUP);
        eq_turn_host(EN_K1, -2);                               /* the third down to a second */
        eq_turn_host(EN_K2, -30);                              /* the fifth: Off */
        eq_turn_host(EN_K4, 40);                               /* the ninth: up to +24 */
        eq_shot("34b_chord_custom");
        fm1_in.buttons |= 1u << panel.btn[B_HOME];
        for (k = 0; k < 30u; k++) eq_frame_host();
        eq_shot("34c_chord_custom_labels");
        fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
        for (k = 0; k < 3u; k++) eq_frame_host();
        nn = eq_chord_notes(n, s->m.chord, s->m.note, s->m.civ, eq.part, eq.row);
        printf("  custom chord: edit %u chord %u (%s) notes", eq.edit, s->m.chord, EQ_CHORDS[s->m.chord].name);
        for (j = 0; j < nn; j++) printf(" %u", n[j]);
        printf(" (F 65: 67 76 89)\n");
        eq_tap(B_OCTDN);
        eq_turn_host(EN_K3, -2);                               /* the chords before it, then Custom again: kept */
        eq_shot("34d_chord_new");
        printf("  custom chord: back a step %s,", EQ_CHORDS[s->m.chord].name);
        eq_turn_host(EN_K3, 2);
        nn = eq_chord_notes(n, s->m.chord, s->m.note, s->m.civ, eq.part, eq.row);
        printf(" then %s:", EQ_CHORDS[s->m.chord].name);
        for (j = 0; j < nn; j++) printf(" %u", n[j]);
        printf(" (edit %u cursor %u)\n", eq.edit, eq.cursor);
    }

    /* the effect pages */
    eq_tap(B_FX);                                              /* FX: Track FX 1, Tremolo; Square, 1/16, on */
    eq_turn_host(EN_K1, 2);
    eq_turn_host(EN_K2, 2);
    eq_turn_host(EN_K4, 1);
    eq_shot("35_trem");
    eq_turn_host(EN_SELECT, 1);                                /* Track FX 2, Drive 30, on */
    eq_turn_host(EN_K3, 30);
    eq_turn_host(EN_K4, 1);
    eq_shot("36_drive");
    eq_turn_host(EN_PRESET, 1);                                /* P: Phaser, on */
    eq_turn_host(EN_K4, 1);
    eq_shot("37_phaser");
    eq_turn_host(EN_PRESET, 1);                                /* P: Chorus */
    eq_turn_host(EN_K4, 1);
    eq_shot("38_chorus");
    eq_turn_host(EN_PRESET, -2);                               /* back to Drive */
    printf("  track FX: slot 1 %u (%d %d %d on %d), slot 2 %u drive %d on %d\n", eqs.tfx[2][0],
           eqs.tfp[2][0][TFX_TREM][0], eqs.tfp[2][0][TFX_TREM][1], eqs.tfp[2][0][TFX_TREM][2],
           eqs.tfp[2][0][TFX_TREM][3], eqs.tfx[2][1], eqs.tfp[2][1][TFX_DRIVE][2], eqs.tfp[2][1][TFX_DRIVE][3]);
    fm1_in.buttons |= 1u << panel.btn[B_GLO];                 /* GLO held 1 s + S: track 2, still FX 2; no menu */
    for (k = 0; k < 70u; k++) eq_frame_host();
    eq_turn_host(EN_SELECT, -1);
    fm1_in.buttons &= ~(1u << panel.btn[B_GLO]);
    for (k = 0; k < 3u; k++) eq_frame_host();
    printf("  GLO + S: row %u page %u (FX 2 %u), menu %u\n", eq.row, eq.tp, TP_FX2, ui.menu);
    eq_shot("38b_fx2_track2");
    fm1_in.buttons |= 1u << panel.btn[B_GLO];                 /* back to track 3 */
    eq_turn_host(EN_SELECT, 1);
    fm1_in.buttons &= ~(1u << panel.btn[B_GLO]);
    eq_frame_host();

    /* realtime recording: track 3's Sequence page, REC, PLAY: a bar's count-in with the click, then the keys record */
    eq_tap(B_SEQ);
    eq_tap(B_REC);
    eq_shot("38c_rec_armed");
    eq_tap(B_PLAY);
    eq_blocks(eqp.step / 32u + 4u);
    eq_frame_host();
    printf("  rec: count-in %u steps left (bar %u), tick %u, click amp %d, dot %u\n", eqr.cin, eq_spb(), eqp.tick,
           eqk.amp, eq.xarm);
    eq_shot("38d_rec_countin");
    eq_audio_to(2u);
    eq_hold(4u, 1);                                            /* C4 on step 3, held to step 6: two ties */
    eq_audio_to(5u);
    eq_hold(4u, 0);
    eq_audio_to(6u);
    eq_blocks(eqp.step * 3u / 4u / 32u);                       /* late in step 7: E4 on step 8 */
    eq_hold(6u, 1);
    printf("  rec: late press at tick %u: skip %02x at %u\n", eqp.tick, eqr.skip, eqr.skip_at[2]);
    eq_hold(6u, 0);
    eq_frame_host();
    eq_shot("38e_rec_recording");
    {
        const eq_step_t *q = eq_steps[eqs.pseq[0][2]];
        printf("  rec: track 3 steps 1-9:");
        for (k = 0; k < 9u; k++) printf(" %u", q[k].m.note);
        printf(" (want 60 0 60 1 1 0 0 64 67)\n");
    }
    fm1_in.buttons |= 1u << panel.btn[B_GLO];                 /* GLO + S: track 1 (Felt kit), still recording */
    eq_turn_host(EN_SELECT, -2);
    fm1_in.buttons &= ~(1u << panel.btn[B_GLO]);
    eq_frame_host();
    eq_audio_to(eqp.tick + 2u);
    eq_hold(1u, 1);                                            /* white key 2: the snare */
    eq_hold(1u, 0);
    {
        uint32_t n = eq_ptk(0), at = eqp.tick % n % eq_seqh[eqs.pseq[0][0]].len;
        printf("  rec: kit snare at step %u: lane 1 %x\n", at + 1u, eq_steps[eqs.pseq[0][0]][at].lane[1]);
    }
    eq_tap(B_PLAY);
    eq_tap(B_REC);
    printf("  rec: stopped, armed %u, dot %u\n", eq.rarm, eq.xarm);
    fm1_in.buttons |= 1u << panel.btn[B_HOME];
    for (k = 0; k < 30u; k++) eq_frame_host();
    eq_shot("40_seq_labels");
    fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
    eq_frame_host();

    /* REC held on a track page: Clear sequence or Reset track; on the Part screen: Clear part or Delete part. S or ④
     * picks, OCT+ does it, OCT- cancels */
    {
        uint32_t n0 = 0, n3 = 0, i;
        eq_rec_hold();
        eq_shot("40b_clear_what");
        eq_turn_host(EN_SELECT, 1);
        eq_shot("40c_clear_track");
        eq_turn_host(EN_K4, -1);
        printf("  clear: choices %u, picked %u, ", eq.cn, eq.csel);
        eq_tap(B_OCTDN);
        printf("cancelled: scr %u page %u; ", eq.scr, eq.tp);
        eq_seqh[eq_slot()].swing = 60;
        eq_rec_hold();
        eq_tap(B_OCTUP);
        for (i = 0; i < EQ_STEPS; i++) {
            n3 += eq_steps[eqs.pseq[0][2]][i].m.note != 0;
            n0 += EQ_LV(eq_steps[eqs.pseq[0][0]][i].lane[0]) != 0;
        }
        printf("sequence: track 3 steps on %u, track 1 kicks %u swing %u, scr %u (%s)\n", n3, n0,
               eq_seqh[eq_slot()].swing, eq.scr, eq.msg);
        eq_shot("40d_cleared");
        eqs.tfp[eq.row][1][TFX_DRIVE][2] = 60;            /* (the track being reset: Drive 60, on; Soft) */
        eqs.tfp[eq.row][1][TFX_DRIVE][3] = 1;
        eqs.ivar[eq.row] = 1;
        eq_seqh[eq_slot()].len = 40;
        printf("  reset track %u: drive %d var %u len %u, ", eq.row + 1u, eqs.tfp[eq.row][1][TFX_DRIVE][2],
               eqs.ivar[eq.row], eq_seqh[eq_slot()].len);
        eq_rec_hold();
        eq_turn_host(EN_SELECT, 1);
        eq_tap(B_OCTUP);
        printf("after %d on %d var %u len %u, tremolo amount %d, fx %u %u (%s)\n", eqs.tfp[eq.row][1][TFX_DRIVE][2],
               eqs.tfp[eq.row][1][TFX_DRIVE][3], eqs.ivar[eq.row], eq_seqh[eq_slot()].len,
               eqs.tfp[eq.row][0][TFX_TREM][2], eqs.tfx[eq.row][0], eqs.tfx[eq.row][1], eq.msg);
        eq_tap(B_OCTDN);                                       /* the Part screen: Clear part A */
        eq_rec_hold();
        eq_shot("40e_clear_part");
        eq_tap(B_OCTUP);
        for (i = n3 = 0; i < EQ_STEPS; i++) n3 += eq_steps[eqs.pseq[0][2]][i].m.note != 0;
        printf("  clear part A: track 3 notes %u (%s), scr %u\n", n3, eq.msg, eq.scr);
    }

    /* the effects on sines (track 4: settings set here). e: the Mixer's EQ; ty, p: Track FX 1; cmp: the Mixer's comp */
    {
        static const struct { int8_t e[4], ty, p[4], cmp; double hz, amp; const char *what; } C[] = {
            {{0, 0, 4, 0}, 0, {0}, 0, 1000, 8000, "flat: 0 dB"},
            {{12, 0, 4, 0}, 0, {0}, 0, 50, 8000, "low +12 at 50 Hz: about +12"},
            {{12, 0, 4, 0}, 0, {0}, 0, 5000, 8000, "low +12 at 5 kHz: about 0"},
            {{0, -12, 4, 0}, 0, {0}, 0, 1200, 8000, "mid -12 at 1.2 kHz: -12"},
            {{0, -12, 0, 0}, 0, {0}, 0, 1200, 8000, "mid -12 at 200 Hz, 1.2 kHz: about -1.5"},
            {{0, 0, 4, 6}, 0, {0}, 0, 12000, 8000, "high +6 at 12 kHz: about +6"},
            {{0, 0, 4, 0}, TFX_TREM, {2, 4, 100, 1}, 0, 1000, 8000, "tremolo 100% square: about -3"},
            {{0, 0, 4, 0}, TFX_TREM, {2, 4, 100, 0}, 0, 1000, 8000, "tremolo switched off: 0"},
            {{0, 0, 4, 0}, TFX_DRIVE, {0, 0, 1, 1}, 0, 1000, 12288, "drive 1, a quarter: about 0"},
            {{0, 0, 4, 0}, TFX_DRIVE, {0, 0, 50, 1}, 0, 1000, 3000, "drive 50, quiet: up"},
            {{0, 0, 4, 0}, TFX_DRIVE, {0, 0, 50, 1}, 0, 1000, 12288, "drive 50, a quarter: about 0"},
            {{0, 0, 4, 0}, TFX_DRIVE, {0, 0, 50, 1}, 0, 1000, 49152, "drive 50, full scale: down"},
            {{0, 0, 4, 0}, TFX_DRIVE, {0, 0, 100, 1}, 0, 1000, 12288, "drive 100, a quarter: about 0"},
            {{0, 0, 4, 0}, TFX_PHASER, {0, 4, 100, 1}, 0, 100, 8000, "phaser 100, 100 Hz: near 0"},
            {{0, 0, 4, 0}, TFX_PHASER, {0, 4, 100, 1}, 0, 700, 8000, "phaser 100, 700 Hz: notches, down"},
            {{0, 0, 4, 0}, TFX_PHASER, {60, 4, 50, 1}, 0, 700, 8000, "phaser fb 60 mix 50, 700 Hz"},
            {{0, 0, 4, 0}, TFX_PHASER, {90, 8, 100, 1}, 0, 1000, 24000, "phaser fb 90 loud: no blow-up"},
            {{0, 0, 4, 0}, TFX_CHORUS, {50, 4, 50, 1}, 0, 300, 8000, "chorus 50/50, 300 Hz: near 0"},
            {{0, 0, 4, 0}, TFX_CHORUS, {100, 8, 100, 1}, 0, 1000, 8000, "chorus 100/100 (half each), 1 kHz: -2.6"},
            {{0, 0, 4, 0}, TFX_CHORUS, {100, 8, 50, 1}, 0, 5000, 8000, "chorus 50/50, 5 kHz: a little down"},
            {{0, 0, 4, 0}, 0, {0}, 20, 1000, 3000, "mixer comp 20, quiet"},
            {{0, 0, 4, 0}, 0, {0}, 20, 1000, 24000, "mixer comp 20, loud"},
            {{0, 0, 4, 0}, 0, {0}, 100, 1000, 24000, "mixer comp 100, loud"}};
        uint32_t c, i, blk;
        int8_t keep = eqs.mix[3][MX_CMP];
        for (c = 0; c < sizeof C / sizeof C[0]; c++) {
            double si = 0, so = 0, pk = 0;
            int32_t b[32];
            memcpy(eqs.eq[3], C[c].e, 4);
            eq_fx_default(3);
            eqs.tfx[3][0] = (uint8_t)C[c].ty;
            if (C[c].p[3] || C[c].p[2])
                memcpy(eqs.tfp[3][0][C[c].ty], C[c].p, 4);
            eqs.mix[3][MX_CMP] = C[c].cmp;
            memset(&eqfx[3], 0, sizeof eqfx[3]);
            memset(eqfs[3], 0, sizeof eqfs[3]);
            eqfx[3].mc.gc = 65536;
            for (blk = 0; blk < 4000u; blk++) {
                for (i = 0; i < 32u; i++) {
                    double x = C[c].amp * sin(2 * 3.14159265358979 * C[c].hz * (blk * 32u + i) / FS);
                    b[i] = (int32_t)x;
                    if (blk >= 2000u) si += x * x;
                }
                eq_track_fx(&trk[3], b, 32u);
                if (blk >= 2000u)
                    for (i = 0; i < 32u; i++) {
                        so += (double)b[i] * b[i];
                        if (fabs((double)b[i]) > pk) pk = fabs((double)b[i]);
                    }
            }
            printf("  fx %-40s %+6.2f dB  (peak %.0f)\n", C[c].what, 10 * log10(so / si), pk);
        }
        eqs.mix[3][MX_CMP] = keep;
        eq_fx_default(3);
        memset(eqs.eq[3], 0, 4);
        eqs.eq[3][EQB_FREQ] = 4;
    }

    /* the Mixer: HOME taps (Track 3 -> Song -> Mixer), the song playing for the meters */
    eq_tap(B_HOME);
    eq_tap(B_HOME);
    eq_white(1);                                               /* track 2 alone (a tap) */
    printf("  mixer keys: tap -> %02x", eq.msel);
    eq_white(0);                                               /* track 1 alone, then 2 and Master kept: double taps */
    eq_white(1);
    host_notes |= 1u << EQ_WHITE[1]; host_ticks += 100000u; eq_frame_host();
    eq_white(4);
    host_notes |= 1u << EQ_WHITE[4]; host_ticks += 100000u; eq_frame_host();
    printf(", tap 1, double 2, double M -> %02x (want 13)\n", eq.msel);
    eq_turn_host(EN_K4, -6);                                   /* ④ level: -6 dB */
    eq_turn_host(EN_K3, -4);                                   /* ③ pan: L 20% */
    eq_tap(B_PLAY);
    {
        static int32_t out[64];
        for (k = 0; k < 3000u; k++) mix_block(out, 32u);
    }
    eq.meter_t = 0;
    fm1_ms += 100u;
    eq_frame_host();
    eq_shot("39_mix_levels");
    eq_turn_host(EN_SELECT, 1);                                /* Reverb: Spring, mix 40 on 1 and 2 */
    eq_turn_host(EN_K1, 3);
    eq_turn_host(EN_K4, 20);
    eq_shot("42_mix_reverb");
    eq_turn_host(EN_SELECT, 1);                                /* Delay: ② time, ③ feedback, ④ mix */
    eq_turn_host(EN_K2, 15);
    eq_turn_host(EN_K3, 5);
    eq_turn_host(EN_K4, 10);
    eq_shot("43_mix_delay");
    printf("  mixer: track 1 level %d pan %d rev %d dly %d; rtype %d dtime %d fdbk %d\n",
           trk[0].p[P_LEVEL], trk[0].p[P_PAN], trk[0].p[P_REV], trk[0].p[P_DLY], song.g[G_RTYPE], song.g[G_DTIME],
           song.g[G_DFDBK]);
    eq_turn_host(EN_SELECT, 1);                                /* Compressor/Limiter: ④ 60 */
    eq_turn_host(EN_K4, 30);
    host_ticks += EQ_MS(1000u);                                /* (from the top again: part A has notes) */
    eq_tap(B_PLAY);
    eq.start = 0;
    host_ticks += EQ_MS(1000u);
    eq_tap(B_PLAY);
    {
        static int32_t out[64];
        for (k = 0; k < 3000u; k++) mix_block(out, 32u);
    }
    printf("  comp: page %u, run %u, track 1 gr %d env %d, master gr %d env %d cmp %d\n", eq.mtp, eqp.run,
           eqfx[0].mc.gr16, eqfx[0].mc.env, eqm.c.gr16, eqm.c.env, eqs.mix[4][MX_CMP]);
    fm1_ms += 100u;
    eq_frame_host();
    eq_shot("41_mix_comp");
    eq_turn_host(EN_SELECT, 1);                                /* EQ: track 2 differs; the leftmost (1) leads */
    eqs.eq[1][EQB_LOW] = 9;
    eq_turn_host(EN_K1, 3);
    eq_turn_host(EN_K2, -4);
    eq_turn_host(EN_K3, 1);
    eq_turn_host(EN_K4, 6);
    printf("  mixer EQ: sel %02x, track 1 %d %d %d %d, track 2 %d %d %d %d, master low %d\n", eq.msel,
           eqs.eq[0][0], eqs.eq[0][1], eqs.eq[0][2], eqs.eq[0][3], eqs.eq[1][0], eqs.eq[1][1], eqs.eq[1][2],
           eqs.eq[1][3], eqs.eq[4][0]);
    eq_shot("43b_mix_eq");
    fm1_in.buttons |= 1u << panel.btn[B_HOME];
    for (k = 0; k < 30u; k++) eq_frame_host();
    eq_shot("44_mix_labels");
    fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
    eq_frame_host();
    eq_tap(B_PLAY);

    /* the performance effects: FX from the Song screen, keys held */
    eq_tap(B_HOME);                                            /* (the Mixer -> Song) */
    eq_tap(B_FX);
    eq_shot("45_fx_list");
    eq_hold(7u, 1);                                            /* DJ filter: LP 40% */
    eq_turn_host(EN_K4, -18);
    eq_shot("46_fx_dj");
    eq_turn_host(EN_K1, 5);                                    /* (① does nothing here now) */
    printf("  fx: DJ filter after (4) -18 and (1) +5: %d (want -40)\n", eqx.v[PX_DJF]);
    eq_hold(0u, 1);                                            /* + Tape stop */
    eq_shot("47_fx_two");
    eq_hold(10u, 1);                                           /* + Freeze */
    eq_shot("48_fx_three");
    fm1_in.buttons |= 1u << panel.btn[B_HOME];
    for (k = 0; k < 30u; k++) eq_frame_host();
    eq_shot("49_fx_labels");
    fm1_in.buttons &= ~(1u << panel.btn[B_HOME]);
    eq_frame_host();
    eq_hold(7u, 0);
    eq_hold(0u, 0);
    eq_hold(10u, 0);
    {                                                          /* Drop: a click a kind */
        char v[24];
        eq_hold(6u, 1);
        printf("  fx: Drop");
        for (k = 0; k < 4u; k++) {
            eqx_val(v, PX_DROP);
            printf(" %s,", v);
            eq_turn_host(EN_K4, k < 3u ? 1 : -3);
        }
        eqx_val(v, PX_DROP);
        printf(" then -3: %s\n", v);
        eq_shot("49b_fx_drop");
        eq_hold(6u, 0);
        eqx.v[PX_DROP] = EQX_SET[PX_DROP].v;
    }
    eq_tap(B_REC);                                             /* REC armed (stopped: the pale dot) */
    eq_shot("50_fx_rec_armed");
    fm1_in.buttons |= 1u << panel.btn[B_REC];                  /* REC held: the question */
    for (k = 0; k < 50u; k++) eq_frame_host();
    fm1_in.buttons &= ~(1u << panel.btn[B_REC]);
    eq_frame_host();
    eq_shot("51_fx_confirm");
    eq_tap(B_OCTDN);
    printf("  fx: after the question scr %u (FX %u), armed %u\n", eq.scr, EQ_FX, eqx.arm);

    /* the recording: armed, the song on a loop, DJ filter held over steps 4 .. 9 */
    eq.start = 0;
    host_ticks += EQ_MS(1000u);
    eq_tap(B_PLAY);
    host_ticks += EQ_MS(100u);
    eq_tap(B_PLAY);                                            /* (a double tap: on a loop) */
    printf("  rec: playing from %u, %u steps\n", eqp.tick, eq_song_ticks());
    eq_audio_to(4u);
    eq_hold(7u, 1);
    eq_shot("52_fx_recording");
    eq_audio_to(9u);
    eq_hold(7u, 0);
    printf("  rec: %u events:", eqx.nev);
    for (k = 0; k < eqx.nev; k++) printf(" %u@%u", eqx_ev[k].k, eqx_ev[k].t);
    printf("\n");
    eqx.arm = 0;
    {                                                          /* round the loop: at 6 the DJ filter again */
        uint32_t cap = 400000u;
        while (eqp.tick >= 9u && --cap) eq_blocks(1u);
        eq_audio_to(6u);
    }
    printf("  replay: step %u, held %04x (DJ %u)\n", eqp.tick, eqx.held, (eqx.held >> PX_DJF) & 1u);
    {   /* Half time: steps a second, before and while held */
        uint32_t t0 = eqp.tick, t1;
        eq_blocks(1378u);
        t1 = eqp.tick;
        eq_hold(9u, 1);
        eq_blocks(1378u);
        printf("  half time: %u steps a second, then %u\n", t1 - t0, eqp.tick - t1);
        eq_hold(9u, 0);
    }
    eq_tap(B_PLAY);
    eqx.clear = 1;
    eq_blocks(1u);

    /* the effects on a sine, alone (the song stopped) */
    {
        static const struct { uint32_t e; int8_t v; double hz; const char *what; } C[] = {
            {PX_DJF, 50, 100, "DJ HP 50%, 100 Hz"}, {PX_DJF, 50, 2000, "DJ HP 50%, 2 kHz"},
            {PX_DJF, -50, 400, "DJ LP 50%, 400 Hz"}, {PX_DJF, -50, 8000, "DJ LP 50%, 8 kHz"},
            {PX_RADIO, 50, 1200, "Radio Mid, 1.2 kHz"}, {PX_RADIO, 50, 100, "Radio Mid, 100 Hz"},
            {PX_TREM, 50, 1000, "Tremolo 1/16"}, {PX_WOB, 100, 1000, "Wobble 100%"},
            {PX_WASH, 100, 1000, "Wash 100% (the dry)"}};
        uint32_t c, i, blk;
        for (c = 0; c < sizeof C / sizeof C[0]; c++) {
            double si = 0, so = 0;
            int32_t l[32], r[32], w[32] = {0};
            eqx.v[C[c].e] = C[c].v;
            eqx.keys = (uint16_t)(1u << C[c].e);
            for (blk = 0; blk < 4000u; blk++) {
                eqx_block();
                for (i = 0; i < 32u; i++) {
                    double x = 8000 * sin(2 * 3.14159265358979 * C[c].hz * (blk * 32u + i) / FS);
                    l[i] = r[i] = (int32_t)x;
                    if (blk >= 2000u) si += x * x;
                }
                eq_pfx_master(l, r, w, 32u);
                if (blk >= 2000u)
                    for (i = 0; i < 32u; i++) so += (double)l[i] * l[i];
            }
            printf("  pfx %-28s %+6.2f dB\n", C[c].what, 10 * log10(so / si));
            eqx.keys = 0;
            for (blk = 0; blk < 400u; blk++) {
                eqx_block();
                memset(l, 0, sizeof l);
                memset(r, 0, sizeof r);
                eq_pfx_master(l, r, w, 32u);
            }
            eqx.v[C[c].e] = EQX_SET[C[c].e].v;
        }
    }
    {   /* Tape stop (1.1 s) and Freeze (58 ms): the level each 0.1 s; Freeze's input silent after 0.1 s */
        uint32_t e, blk, i, j;
        for (e = 0; e < 2u; e++) {
            uint32_t fx = e ? PX_FRZ : PX_TAPE;
            int32_t l[32], r[32], w[32] = {0};
            printf("  pfx %-10s", e ? "Freeze" : "Tape stop");
            for (blk = 0; blk < 1000u; blk++) {        /* the ring full */
                eqx_block();
                for (i = 0; i < 32u; i++) l[i] = r[i] = (int32_t)(8000 * sin(2 * 3.14159265358979 * 440 * (blk * 32u + i) / FS));
                eq_pfx_master(l, r, w, 32u);
            }
            eqx.keys = (uint16_t)(1u << fx);
            for (j = 0; j < 14u; j++) {
                double so = 0;
                for (blk = 0; blk < 138u; blk++) {
                    eqx_block();
                    for (i = 0; i < 32u; i++)
                        l[i] = r[i] = e && j ? 0 : (int32_t)(8000 * sin(2 * 3.14159265358979 * 440 * (blk * 32u + i) / FS));
                    eq_pfx_master(l, r, w, 32u);
                    for (i = 0; i < 32u; i++) so += (double)l[i] * l[i];
                }
                printf(" %5.0f", sqrt(so / (138 * 32)));
            }
            eqx.keys = 0;
            for (blk = 0; blk < 1000u; blk++) {
                eqx_block();
                memset(l, 0, sizeof l);
                memset(r, 0, sizeof r);
                eq_pfx_master(l, r, w, 32u);
            }
            printf("  (rms of 5657 in)\n");
        }
    }

    /* saving: 8 slots in 9 areas (eq_save.c), on the host's RAM flash */
    {
        uint32_t c0, c1, i, a0, ok = 1, rot = 0;
        #define EQ_SNAP() ({ uint32_t c_ = eqf_crc_add(~0u, &eqs, sizeof eqs), k_; \
            c_ = eqf_crc_add(c_, eq_seqh, sizeof eq_seqh); \
            for (k_ = 0; k_ < EQ_SEQS; k_++) if (eq_seqh[k_].track != EQ_FREE) \
                c_ = eqf_crc_add(c_, eq_steps[k_], eq_seqh[k_].len * sizeof(eq_step_t)); \
            c_ = eqf_crc_add(c_, &song.g[G_BPM], 2); c_ = eqf_crc_add(c_, eqx_ev, eqx.nev * sizeof eqx_ev[0]); \
            c_ = eqf_crc_add(c_, &trk[2].p[P_ATK], 2); c_ ^ eqx.nev; })
        eqx_ev[0].t = 4; eqx_ev[0].k = 0; eqx_ev[0].i = 7;   /* an FX recording to keep */
        eqx_ev[1].t = 9; eqx_ev[1].k = 1; eqx_ev[1].i = 7;
        eqx.nev = 2;
        printf("  save: slot 0 -> %d, ", eq_save_song(0));
        c0 = EQ_SNAP();
        eq_song_new();
        song.g[G_BPM] = 77;
        trk[2].p[P_ATK] = 1;
        eqx.nev = 0;
        c1 = EQ_SNAP();
        printf("emptied (same %u), ", c1 == c0);
        printf("load -> %d, ", eq_load_song(0));
        c1 = EQ_SNAP();
        printf("same %u, events %u\n", c1 == c0, eqx.nev);
        a0 = (uint32_t)eqf.area[0];
        for (i = 0; i < 10u; i++) {                            /* saved again and again: the areas take turns */
            ok &= eq_save_song(0) == 0;
            rot += (uint32_t)eqf.area[0] != a0;
            a0 = (uint32_t)eqf.area[0];
        }
        for (i = 1; i < EQF_SLOTS; i++) ok &= eq_save_song(i) == 0;   /* all 8 slots, then slot 2 twice more */
        ok &= eq_save_song(2) == 0;
        a0 = (uint32_t)eqf.area[2];
        song.g[G_BPM] = 99;
        ok &= eq_save_song(2) == 0;
        printf("  save: 10 saves of slot 0 moved area %u times; all 8 slots and more: ok %u\n", rot, ok);
        eqf_host(EQF_BASE[eqf.area[2]])[4] ^= 0xFFu;           /* the newest copy of slot 2 torn (its header) */
        eqf_scan();
        printf("  save: slot 2 torn: back on its old area %u (want %u); ", eqf.area[2], a0);
        eq_load_last();
        printf("power-on loads slot %u, bpm %d (want 2, 102: its older copy was the last whole save)\n", eqf.slot,
               song.g[G_BPM]);
        eq_load_song(0);
        printf("  save: slot 0 loads back the same %u\n", EQ_SNAP() == c0);
        eq_go(EQ_SONG);
        fm1_in.buttons |= 1u << panel.btn[B_SAVE];             /* SAVE held: the Songs list */
        for (k = 0; k < 50u; k++) eq_frame_host();
        fm1_in.buttons &= ~(1u << panel.btn[B_SAVE]);
        eq_frame_host();
        eq_turn_host(EN_SELECT, 3);
        eq_shot("53_songs");
        eq_tap(B_SAVE);                                        /* SAVE: into slot 4 */
        printf("  songs: SAVE on the list -> slot %u, %s\n", eqf.slot, eq.msg);
        eq_tap(B_OCTDN);
        eq_shot("54_saved");
        eq_load_song(0);
        eqx.nev = 0;
        {                                                  /* a version 2 song loads, converted */
            uint32_t c2, c3, slot;
            eqf.slot = 0;
            eq_save_song(0);                               /* (eqs.name as the save makes it) */
            c2 = eq_snap_play();
            printf("  save v2: written %d, ", eq_write_v2(6));
            eq_song_new();
            printf("load -> %d, ", eq_load_song(6));
            str_cpy(eqs.name, "Song 1", sizeof eqs.name);
            c3 = eq_snap_play();
            for (slot = 0; slot < EQ_SEQS && eq_seqh[slot].track == EQ_FREE; slot++)
                ;
            printf("the same song %u (first slot used %u)\n", c2 == c3, slot);
            eq_load_song(0);
        }
        #undef EQ_SNAP
    }

    /* melodic <-> drums converts the steps (eq_set_inst): track 3's sequence, Organ -> Felt kit -> Organ */
    {
        static eq_step_t keep[EQ_STEPS];
        eq_step_t *q = eq_steps[eqs.pseq[0][2]];
        uint32_t was = eqs.instr[2], wv = eqs.ivar[2], i, l;
        static const uint8_t SHOW[] = {0, 1, 2, 4, 6, 8, 12, 14};
        memcpy(keep, q, sizeof keep);
        memset(q, 0, sizeof keep);
        q[0].m.note = 60; q[0].m.lv = 2; q[0].m.chord = 3; q[0].m.roll = 1; q[0].m.rt = 2;
        q[1].m.note = EQ_TIE; q[2].m.note = EQ_TIE;
        q[4].m.note = 64; q[4].m.lv = 2; q[4].m.rt = 2;
        q[8].m.note = 67; q[8].m.lv = 3; q[8].m.rt = 2;
        q[12].m.note = 72; q[12].m.lv = 1; q[12].m.roll = 2; q[12].m.rt = 4;
        q[14].m.note = 40; q[14].m.lv = 2; q[14].m.rt = 2;
        eqs.instr[2] = 2;
        eq_set_inst(2, 0);
        printf("  convert to Felt kit, lanes hit (step:lanes):");
        for (i = 0; i < sizeof SHOW; i++) {
            printf(" %u:", SHOW[i] + 1u);
            for (l = 0; l < EQ_NLANE; l++) if (EQ_LV(q[SHOW[i]].lane[l])) printf("%u", l + 1u);
        }
        printf("  (want 1:2 5:6 9:3 13:4 15:1: kick snare cowbell rim hat by pitch)\n");
        q[6].lane[1] = (uint16_t)(EQ_HIT(2u, 0u, EQ_RT_DEF) | EQ_PITB(-3));   /* a snare 3 semitones down on step 7 */
        eq_set_inst(2, 2);
        printf("  back to Organ (step:note lv roll rt chord):");
        for (i = 0; i < sizeof SHOW; i++)
            printf(" %u:%u/%u/%u/%u/%u", SHOW[i] + 1u, q[SHOW[i]].m.note, q[SHOW[i]].m.lv, q[SHOW[i]].m.roll,
                   q[SHOW[i]].m.rt, q[SHOW[i]].m.chord);
        printf("\n    (want 1:52/2/1/2/0 5:55/2/0/2/0 7:49/2/0/2/0 9:60/3/0/2/0 13:64/1/2/4/0 15:48/2/0/2/0)\n");
        memset(q, 0, sizeof keep);                                 /* a kit pattern -> Mallet */
        eq_set_inst(2, 0);
        q[0].lane[0] = EQ_HIT(3u, 0u, EQ_RT_DEF);
        q[0].lane[3] = EQ_HIT(1u, 0u, EQ_RT_DEF);
        q[4].lane[1] = EQ_HIT(2u, 3u, 4u);
        q[6].lane[5] = (uint16_t)(EQ_HIT(2u, 1u, EQ_RT_DEF) | EQ_PITB(5));
        eq_set_inst(2, 1);
        printf("  kit -> Mallet notes: %u %u %u (want 48 52 60: kick, snare, cowbell +5)\n", q[0].m.note, q[4].m.note,
               q[6].m.note);
        memcpy(q, keep, sizeof keep);
        eqs.instr[2] = (uint8_t)was;
        eqs.ivar[2] = (uint8_t)wv;
    }

    /* MIDI clock: MENU > MIDI > CLOCK USB; a Start, then 24 pulses a beat every 21 ms (119 BPM): our steps follow
     * them; a Stop keeps the place, Continue goes on from it; no pulses for 0.5 s stops it ("No clock") */
    {
        uint32_t pu, b, t0;
        eq_go(EQ_SONG);
        eq.start = 0;
        menu_put(MI_CLOCK, 1u);
        eq_frame_host();
        eq_blocks(8u);
        printf("  clock: setting %u, G_CLOCK %d, rows in MIDI %u (", menu_get(MI_CLOCK), song.g[G_CLOCK],
               mtab_rows(MTAB_MIDI));
        for (b = 0; b < mtab_rows(MTAB_MIDI); b++)
            printf("%s%s", b ? ", " : "", MI_NAME[mtab_row(MTAB_MIDI, b)]);
        printf(")\n");
        midi_enqueue(0xFu | 0xFAu << 8, 1u);                 /* Start */
        for (pu = 0; pu < 96u; pu++) {                       /* 4 beats: 16 steps */
            midi_enqueue(0xFu | 0xF8u << 8, 1u);
            for (b = 0; b < 29u; b++) {                      /* 21 ms of 32-sample blocks */
                events_block(32u);
                if (b % 4u == 3u) fm1_ms++;
            }
            fm1_ms += 14u;
        }
        printf("  clock: after 96 pulses run %u tick %u (want 15: 95 intervals), BPM %d (want 119), %s\n", eqp.run, eqp.tick,
               song.g[G_BPM], eqp.solo ? "part" : "song");
        midi_enqueue(0xFu | 0xFCu << 8, 1u);                 /* Stop */
        events_block(32u);
        eq_frame_host();
        printf("  clock: Stop -> run %u, start %u; ", eqp.run, eq.start);
        eq_frame_host();
        t0 = eq.start;
        midi_enqueue(0xFu | 0xFBu << 8, 1u);                 /* Continue */
        for (pu = 0; pu < 24u; pu++) {
            midi_enqueue(0xFu | 0xF8u << 8, 1u);
            for (b = 0; b < 29u; b++) {
                events_block(32u);
                if (b % 4u == 3u) fm1_ms++;
            }
            fm1_ms += 14u;
        }
        printf("Continue + 24 pulses -> tick %u (want %u: 23 intervals)\n", eqp.tick, t0 + 3u);
        eq_frame_host();
        eq_shot("53_song_clock_usb");
        for (pu = 0; pu < 1600u; pu++) {                     /* the cable pulled: no pulses for 0.8 s */
            events_block(32u);
            if (pu % 2u) fm1_ms++;
        }
        eq_frame_host();
        printf("  clock: lost -> run %u, msg \"%s\"\n", eqp.run, eq.msg);
        menu_put(MI_CLOCK, 0u);
        eq_frame_host();
        eq_blocks(8u);
        printf("  clock: INT again, G_CLOCK %d\n", song.g[G_CLOCK]);
    }

    /* our instruments: each sound alone (track 1, the Mixer flat, no effects), to OUTDIR/../eq_sounds/*.wav; the
     * peak, how long it sounds and (melodic) its pitch from the zero crossings of the first 0.3 s */
    {
        static int16_t wav[2u * 66150u];
        static int32_t out[64];
        uint32_t in, v, lane;
        char path[600];
        memset(eqs.mix[0], 0, sizeof eqs.mix[0]);
        memset(eqs.mix[4], 0, sizeof eqs.mix[4]);
        eq_fx_default(0);
        memset(eqs.eq[0], 0, 4);
        eqs.eq[0][EQB_FREQ] = 4;
        eqs.muted = 0;
        song.master_q12 = MASTER_FULL;
        for (in = 0; in < EQ_NINST; in++)
            for (v = 0; v < 4u; v++)
                for (lane = 0; lane < (eq_inst_melodic(in) ? 1u : EQ_INST[in].nlane); lane++) {
                    uint32_t i, j, last = 0, xs = 0, note = eq_inst_melodic(in) ? 69u : EQ_LANE_NOTE[in][lane];
                    int32_t pk = 0, prev = 0;
                    FILE *f;
                    eqs.instr[0] = (uint8_t)in;
                    eqs.ivar[0] = (uint8_t)v;
                    eq_sound(0);
                    eq_blocks(2000u);                          /* (the engine switch's fade, the old tails) */
                    eq_audition(0, note, EQ_VEL[2]);
                    for (i = 0; i < 66150u / 32u; i++) {
                        mix_block(out, 32u);
                        for (j = 0; j < 32u; j++) {
                            int32_t l = out[2u * j], a = l < 0 ? -l : l;
                            wav[2u * (i * 32u + j)] = (int16_t)clamp(l, -32768, 32767);
                            wav[2u * (i * 32u + j) + 1u] = (int16_t)clamp(out[2u * j + 1u], -32768, 32767);
                            if (a > pk) pk = a;
                            if (a > 100) last = i * 32u + j;
                            if (i * 32u + j < 13230u && prev < 0 && l >= 0) xs++;
                            prev = l;
                        }
                    }
                    snprintf(path, sizeof path, "%s/../eq_sounds/%u%u%u_%s_%s%s%s.wav", out_dir, in, v, lane,
                             EQ_INST[in].name, EQ_INST[in].var[v], eq_inst_melodic(in) ? "" : "_",
                             eq_inst_melodic(in) ? "" : EQ_INST[in].lane[lane]);
                    for (j = 0; path[j]; j++) if (path[j] == ' ') path[j] = '-';
                    f = fopen(path, "wb");
                    if (f) {
                        uint32_t d = sizeof wav, h[11] = {0x46464952u, 36u + d, 0x45564157u, 0x20746d66u, 16u,
                                                          0x00020001u, 44100u, 44100u * 4u, 0x00100004u, 0x61746164u, d};
                        fwrite(h, 4, 11, f);
                        fwrite(wav, 1, d, f);
                        fclose(f);
                    }
                    printf("  sound %-10s %-9s %-8s peak %6d  %4u ms", EQ_INST[in].name, EQ_INST[in].var[v],
                           eq_inst_melodic(in) ? "" : EQ_INST[in].lane[lane], pk, last * 10u / 441u);
                    if (eq_inst_melodic(in)) printf("  ~%u Hz (A4 440)", xs * 10u / 3u);
                    printf("\n");
                }
    }
    /* the Pad held 3 s on A3: per 50 ms its level (rms) and zero crossings a second (as the prototype's, rendered
     * offline in Chromium, to compare: the slow movements, the jawari sweep, the beating) */
    {
        static int32_t out[64];
        uint32_t v, w, i, j;
        eqs.instr[0] = 4;
        for (v = 0; v < 4u; v++) {
            int32_t prev = 0;
            eqs.ivar[0] = (uint8_t)v;
            eq_sound(0);
            eq_blocks(3000u);
            trk_note_on(&trk[0], 57, 78);
            printf("  held Pad %-8s", EQ_INST[4].var[v]);
            for (w = 0; w < 60u; w++) {
                int64_t r = 0;
                uint32_t z = 0;
                for (i = 0; i < 2205u / 32u + (w % 2u); i++) {   /* (68.9 blocks of 32 a window) */
                    mix_block(out, 32u);
                    for (j = 0; j < 32u; j++) {
                        r += (int64_t)out[2u * j] * out[2u * j];
                        if (prev < 0 && out[2u * j] >= 0) z++;
                        prev = out[2u * j];
                    }
                }
                printf(" %d/%u", (int)sqrt((double)r / (i * 32u)), z * 20u);
            }
            printf("\n");
            trk_note_off(&trk[0], 57);
        }
    }
    /* a drum hit's pitch: the Log at 0 and +12, its zero crossings over 0.2 s (an octave up: about twice) */
    {
        static int32_t out[64];
        uint32_t i, j, xs[2];
        int32_t pit, prev = 0;
        eqs.instr[0] = 3;
        eqs.ivar[0] = 0;
        eq_sound(0);
        for (pit = 0; pit <= 12; pit += 12) {
            uint8_t n = EQ_LANE_NOTE[3][5];
            eq_blocks(2000u);
            eq_audition_roll(0, &n, 1u, EQ_VEL[2], 0u, EQ_RT_DEF, pit);
            xs[pit / 12] = 0;
            for (i = 0; i < 8820u / 32u; i++) {
                mix_block(out, 32u);
                for (j = 0; j < 32u; j++) {
                    if (prev < 0 && out[2u * j] >= 0) xs[pit / 12]++;
                    prev = out[2u * j];
                }
            }
        }
        printf("  drum pitch: Log crossings %u at 0, %u at +12\n", xs[0], xs[1]);
    }
    /* REC held on the Song screen: Delete song, Clear song, Clear performance FX; Delete part from the Part screen */
    {
        int p;
        uint32_t i, freed0 = eq_free_slots();
        eq_go(EQ_SONG);
        p = eq_part_new(-1);                                   /* a part B in blocks 2 and 4 */
        eqs.block[eqs.nblock++] = (uint8_t)p;
        eqs.block[eqs.nblock++] = 0;
        eqs.block[eqs.nblock++] = (uint8_t)p;
        eq.part = (uint8_t)p;
        eq_go(EQ_PART);
        eq_frame_host();
        printf("  delete part %c: blocks", 'A' + p);
        for (i = 0; i < eqs.nblock; i++) printf(" %c", 'A' + eqs.block[i]);
        eq_rec_hold();
        eq_turn_host(EN_K4, 1);
        eq_shot("55_delete_part");
        eq_tap(B_OCTUP);
        printf(" -> blocks");
        for (i = 0; i < eqs.nblock; i++) printf(" %c", 'A' + eqs.block[i]);
        printf(", used %02x, free slots %u (was %u), scr %u (%s)\n", eqs.used, eq_free_slots(), freed0, eq.scr, eq.msg);
        eq_part_delete(1);                                     /* B and C go: A is the only part, kept */
        eq_part_delete(2);
        eq.part = 0;
        eq_go(EQ_PART);
        eq_rec_hold();
        eq_turn_host(EN_K4, 1);
        eq_tap(B_OCTUP);
        printf("  delete the only part: used %02x (%s)\n", eqs.used, eq.msg);
        eq_go(EQ_SONG);

        eqx_ev[0].t = 4; eqx_ev[0].k = 0; eqx_ev[0].i = 7;   /* Clear performance FX */
        eqx.nev = 1;
        eq_rec_hold();
        eq_shot("56_clear_song_menu");
        eq_turn_host(EN_SELECT, 1);
        eq_tap(B_OCTUP);
        eq_blocks(1u);
        printf("  clear perf FX from the Song screen: events %u (%s)\n", eqx.nev, eq.msg);

        printf("  delete song: save to slot 6 -> %d, ", eq_save_song(1));
        eq_save_song(1);                                       /* (twice: two copies of slot 2 in flash) */
        eq_save_song(5);
        eq_save_song(1);                                       /* (slot 2 the open one) */
        eq_rec_hold();
        eq_turn_host(EN_K4, -1);
        eq_shot("57_delete_song");
        eq_tap(B_OCTUP);
        eqf_scan();
        printf("deleted: slot 6 area %d, slot 2 area %d, song \"%s\" blocks %u, open slot %u (%s)\n", eqf.area[5],
               eqf.area[1], eqs.name, eqs.nblock, eqf.slot + 1u, eq.msg);
    }
    {   /* Feel: the kick and the organ at Ghost, Neutral and Accent (the peaks) */
        static int32_t out[64];
        uint32_t in, lv, i;
        eqs.mix[0][MX_LVL] = -12;                          /* (under the master's limiter) */
        eq_mix_apply();
        for (in = 0; in < 3u; in += 2u) {
            int32_t p2 = 1;
            printf("  feel %-8s", EQ_INST[in].name);
            eqs.instr[0] = (uint8_t)in;
            eqs.ivar[0] = 0;
            eq_sound(0);
            eq_audition(0, 60u, EQ_VEL[1]);                /* (a first note after the engine switch: let it pass) */
            eq_blocks(3000u);
            for (lv = 1; lv < 4u; lv++) {
                int32_t pk = 0;
                eq_blocks(3000u);
                eq_audition(0, in ? 60u : EQ_LANE_NOTE[0][0], EQ_VEL[lv]);
                for (i = 0; i < 300u; i++) {
                    uint32_t j;
                    mix_block(out, 32u);
                    for (j = 0; j < 64u; j++) pk = abs(out[j]) > pk ? abs(out[j]) : pk;
                }
                if (lv == 1u) p2 = pk;
                printf("  %s %6d (%+5.1f dB over Ghost)", EQ_LVN[lv], pk, 20 * log10((double)pk / p2));
            }
            printf("\n");
        }
    }
    {   /* New part from a genre seed: the list, SCL held previews (another seed while held: a new preview), let go
         * keeps it, OCT+ makes the part heard; OCT+ on a seed not heard makes a new one; leaving drops a preview */
        static const char *const KN[6] = {"kit", "mallet", "organ", "perc", "pad", "voices"};
        uint32_t t, i, free0, pv1;
        int p;
        eq_go(EQ_SONG);
        eqs.instr[0] = 0; eqs.instr[1] = 1; eqs.instr[2] = 2; eqs.instr[3] = 4;   /* kit, mallet, organ, pad */
        eq.cur = 0;
        free0 = eq_free_slots();
        eq_pick_open(PK_NEW, PK_CHANGE);
        eq_frame_host();
        eq_turn_host(EN_K4, 1);                            /* Seed: Calypso */
        eq_shot("58_new_part_seed");
        fm1_in.buttons |= 1u << panel.btn[B_SCL];          /* SCL held: Calypso plays */
        eq_frame_host();
        eq_blocks(400u);
        eq_frame_host();
        printf("  seed preview: playing %u solo %u part %c, free slots %u (was %u)\n", eqp.run, eqp.solo,
               'A' + (eq.pv ? eq.pv - 1 : 0), eq_free_slots(), free0);
        eq_shot("59_seed_preview");
        pv1 = eq.pv;
        eq_turn_host(EN_K4, 1);                            /* Cumbia, still held: a new preview */
        eq_blocks(200u);
        printf("  seed preview: Cumbia part %c (Calypso's was %c), playing %u, free slots %u\n",
               'A' + eq.pv - 1, 'A' + pv1 - 1, eqp.run, eq_free_slots());
        fm1_in.buttons &= ~(1u << panel.btn[B_SCL]);       /* let go: stops, kept */
        eq_frame_host();
        pv1 = eq.pv;
        printf("  seed preview: let go, playing %u, kept %u\n", eqp.run, eq.pv != 0);
        eq_tap(B_OCTUP);                                   /* OCT+: the part heard */
        p = eq.part;
        printf("  seed Cumbia: part %c (heard %c), screen %u (part %u), block %u is %c, preview %u\n", 'A' + p,
               'A' + pv1 - 1, eq.scr, EQ_PART, eq.cur, 'A' + eqs.block[eq.cur], eq.pv);
        for (t = 0; t < EQ_TRACKS; t++) {
            const eq_seqh_t *h = &eq_seqh[eqs.pseq[p][t]];
            const eq_step_t *q = eq_steps[eqs.pseq[p][t]];
            printf("    %-6s len %u %s swing %u:", KN[EQ_INST[eqs.instr[t]].kind], h->len, EQ_SIGS[h->sig], h->swing);
            for (i = 0; i < h->len; i++) {
                if (!eq_inst_melodic(eqs.instr[t])) {
                    uint32_t l;
                    printf(" ");
                    for (l = 0; l < 4u; l++) printf("%c", ".gxX"[EQ_LV(q[i].lane[l])]);
                } else if (q[i].m.note > EQ_TIE) {
                    printf(" %u/%u", q[i].m.note, q[i].m.lv);
                    if (q[i].m.chord) printf("(%s)", EQ_CHORDS[q[i].m.chord].name);
                } else {
                    printf(" %s", q[i].m.note ? "T" : ".");
                }
            }
            printf("\n");
        }
        eq_shot("60_seed_part");
        eq_go(EQ_SONG);                                    /* OCT+ on Highlife, not heard: a new one, 6/8 x 12 */
        eq_pick_open(PK_NEW, PK_ADD);
        eq_turn_host(EN_K4, 5);
        eq_tap(B_OCTUP);
        printf("  seed Highlife: part %c, kit len %u %s, block %u of %u\n", 'A' + eq.part,
               eq_seqh[eqs.pseq[eq.part][0]].len, EQ_SIGS[eq_seqh[eqs.pseq[eq.part][0]].sig], eq.cur + 1u, eqs.nblock);
        free0 = eq_free_slots();
        eq_go(EQ_SONG);                                    /* a preview, then OCT-: gone */
        eq_pick_open(PK_NEW, PK_ADD);
        eq_turn_host(EN_K4, 13);
        fm1_in.buttons |= 1u << panel.btn[B_SCL];
        eq_frame_host();
        fm1_in.buttons &= ~(1u << panel.btn[B_SCL]);
        eq_frame_host();
        printf("  seed preview of %s, then OCT-:", EQ_SEEDS[eq.pitem[eq.psel] & 15u].name);
        eq_tap(B_OCTDN);
        printf(" preview %u, free slots %u (was %u), parts used %02x\n", eq.pv, eq_free_slots(), free0, eqs.used);
        {                                                  /* three takes of Calypso: no two alike */
            uint32_t rs = 12345u, k, pp[3];
            for (k = 0; k < 3u; k++) {
                const eq_step_t *kq, *oq;
                uint32_t d = 0, l;
                pp[k] = (uint32_t)eq_part_seed(&EQ_SEEDS[0], &rs);
                kq = eq_steps[eqs.pseq[pp[k]][0]];
                oq = eq_steps[eqs.pseq[pp[k]][2]];
                printf("  take %u of Calypso: kit", k + 1u);
                for (i = 0; i < 16u; i++) {
                    printf(" ");
                    for (l = 0; l < 6u; l++) printf("%c", ".gxX"[EQ_LV(kq[i].lane[l])]);
                }
                printf("  organ");
                for (i = 0; i < 16u; i++)
                    if (oq[i].m.note > EQ_TIE) printf(" %u", oq[i].m.note);
                if (k) {
                    const eq_step_t *a = eq_steps[eqs.pseq[pp[k - 1u]][0]];
                    for (i = 0; i < 16u; i++)
                        for (l = 0; l < 6u; l++) d += a[i].lane[l] != kq[i].lane[l];
                    printf("  (%u kit steps differ from take %u)", d, k);
                }
                printf("\n");
            }
            for (k = 0; k < 3u; k++) eq_part_drop(pp[k]);
        }
        {                                                  /* a full song: New part and "+" still there, saying why */
            uint8_t used0 = eqs.used, made = 0, mk[EQ_PARTS], s16[EQ_SEQS];
            uint32_t k, n16 = 0;
            int q;
            while ((q = eq_part_new(-1)) >= 0) mk[made++] = (uint8_t)q;
            eq_go(EQ_SONG);
            eq_pick_open(PK_ADD, PK_ADD);
            char lbl[24];
            eq_item_label(eq.pitem[0], lbl);
            eq.msg[0] = 0;
            eq_tap(B_OCTUP);
            printf("  8 parts (used %02x): Add block's first item \"%s\", OCT+: screen %u, \"%s\"\n", eqs.used, lbl, eq.scr, eq.msg);
            eq_go(EQ_SONG);
            eq.cur = 0;
            eq.pend = 1;
            eq.msg[0] = 0;
            eq_tap(B_OCTUP);
            printf("  8 parts, \"+\" then OCT+: screen %u, \"%s\"\n", eq.scr, eq.msg);
            for (k = 0; k < made; k++) eq_part_drop(mk[k]);
            while ((q = eq_seq_new(1, -1)) >= 0) {        /* (each with a note: blank ones are given back) */
                eq_steps[q][0].m.note = 60;
                s16[n16++] = (uint8_t)q;
            }
            printf("  track 2 full (%u more made): room says \"%s\", eq_part_new %d\n", n16, eq_part_room() ? eq_part_room() : "ok", eq_part_new(-1));
            for (k = 0; k < n16; k++) eq_seqh[s16[k]].track = EQ_FREE;
            printf("  after: used %02x (was %02x), free slots %u\n", eqs.used, used0, eq_free_slots());
            eq.pend = 0;
        }
        {                                                  /* Link: track 2 of A into B, one sequence for both */
            uint32_t f0, f1, bwas = eqs.pseq[1][1], ln;
            eq.part = 0;
            eq.row = 1;
            eq_go(EQ_PART);
            f0 = eq_free_slots();
            fm1_in.buttons |= 1u << panel.btn[B_SEQ];
            for (k = 0; k < 50u; k++) eq_frame_host();
            fm1_in.buttons &= ~(1u << panel.btn[B_SEQ]);
            eq_frame_host();
            eq_turn_host(EN_K4, 1);                        /* Link to a part */
            eq_tap(B_OCTUP);
            eq.msg_t = 0;
            eq_shot("61_link_to");
            printf("  link: step %u, parts offered %u, first %c\n", eq.kstep, eq.kn, 'A' + eq.kitem[0]);
            eq_tap(B_OCTUP);                               /* Part B */
            ln = eq_links(0, 1);
            f1 = eq_free_slots();
            printf("  linked A>B track 2: links %02x, same slot %u, B's old slot %s, free slots %u -> %u, \"%s\"\n", ln,
                   eqs.pseq[0][1] == eqs.pseq[1][1], eq_seqh[bwas].track == EQ_FREE ? "freed" : "kept", f0, f1, eq.msg);
            eq.msg_t = 0;
            eq_shot("62_part_linked");
            printf("  name widths: \"4 Percussion\" %u, \"4 Felt kit\" %u, \"4 Voices\" %u (the icon ends 22 px later; 4/4 at 122)\n",
                   text_w(&AF_EQB, "4 Percussion"), text_w(&AF_EQB, "4 Felt kit"), text_w(&AF_EQB, "4 Voices"));
            {                                              /* (Percussion on track 2 for a look: the longest name) */
                uint8_t was = eqs.instr[1];
                eqs.instr[1] = 3;
                eq.dirty = 1;
                eq_frame_host();
                eq_shot("62b_part_linked_perc");
                eqs.instr[1] = was;
                eq.dirty = 1;
            }
            eq_steps[eqs.pseq[0][1]][5].m.note = 70;       /* an edit in A shows in B */
            printf("  edit in A, B's step 6: %u\n", eq_steps[eqs.pseq[1][1]][5].m.note);
            eq_tap(B_OCTUP);                               /* the track page: the link marked */
            eq.msg_t = 0;
            eq_shot("63_seq_linked");
            eq_tap(B_OCTDN);
            fm1_in.buttons |= 1u << panel.btn[B_SEQ];      /* again: Unlink is offered */
            for (k = 0; k < 50u; k++) eq_frame_host();
            fm1_in.buttons &= ~(1u << panel.btn[B_SEQ]);
            eq_frame_host();
            eq.msg_t = 0;
            eq_shot("64_copy_link_unlink");
            printf("  linked, what is offered: %u (%s)\n", eq.kan, eq.kact[eq.kan - 1u] == KA_UNLINK ? "last Unlink" : "no Unlink");
            eq_turn_host(EN_K4, 2);
            eq_tap(B_OCTUP);
            printf("  unlinked: links %02x, A's step 6 %u, B's %u, free slots %u, scr %u \"%s\"\n", eq_links(0, 1),
                   eq_steps[eqs.pseq[0][1]][5].m.note, eq_steps[eqs.pseq[1][1]][5].m.note, eq_free_slots(), eq.scr, eq.msg);
            eq_go(EQ_SONG);
        }
        {                                                  /* Life: the FX list, a tap on, a tap off */
            char v[24];
            eq_go(EQ_FX);
            eq_hold(12u, 1);
            eq_hold(12u, 0);
            printf("  life: tap: on %u, last %u", eqx_on(PX_LIFE), eqx.last);
            eq_turn_host(EN_K4, 10);
            eqx_val(v, PX_LIFE);
            printf(", (4) +10: %d (%s)", eqx.v[PX_LIFE], v);
            eq.msg_t = 0;
            eq_shot("65_fx_life_on");
            eq_go(EQ_SONG);
            eq_frame_host();
            printf(", on the Song screen still %u", eqx_on(PX_LIFE));
            eq_go(EQ_FX);
            eq_hold(12u, 1);
            eq_hold(12u, 0);
            printf(", tapped again %u\n", eqx_on(PX_LIFE));
            eqx.v[PX_LIFE] = EQX_SET[PX_LIFE].v;
            eq_go(EQ_SONG);
        }
        {                                                  /* Life heard: a Cumbia take on part A, Life 0, 40, 100 */
            static const uint8_t AMT[6] = {0, 40, 100, 0, 40, 100};
            static const uint8_t INS[2][4] = {{0, 1, 2, 4}, {0, 3, 2, 4}};   /* kit, mallet / percussion, organ, pad */
            static int16_t wav[2u * 44100u * 6u];
            static int32_t out[64];
            uint32_t rs = 777u, a, t, i, j;
            eq_take_t tk;
            const eq_seed_t *g = &EQ_SEEDS[1];
            eq_play_stop();
            eqs.muted = 0;
            eqs.bars[0] = 4;
            song.g[G_BPM] = 100;
            for (a = 0; a < 6u; a++) {
                if (a % 3u == 0u) {                        /* the band: with the Mallet, then the Percussion */
                    rs = 777u;
                    for (t = 0; t < EQ_TRACKS; t++) {
                        eqs.instr[t] = INS[a / 3u][t];
                        eqs.ivar[t] = 0;
                        eq_sound(t);
                    }
                    eq_take(&tk, g, &rs);
                    for (t = 0; t < EQ_TRACKS; t++) eq_seed_seq(eqs.pseq[0][t], g, &tk, t, &rs);
                }
                int32_t gmin = 32768, gmax = 32768, pmin = 99, pmax = -99, pk = 0;
                uint64_t e2 = 0;
                FILE *fw;
                char path[600];
                memset(eq_lstat, 0, sizeof eq_lstat);
                eqx.v[PX_LIFE] = (int8_t)AMT[a];
                eqx.keys = AMT[a] ? (uint16_t)(1u << PX_LIFE) : 0u;
                eq_blocks(30000u);                         /* (the depth glided, the old tails gone) */
                eq_play_start(1, 0, 0, 1);
                for (i = 0; i < 44100u * 6u / 32u; i++) {
                    mix_block(out, 32u);
                    for (j = 0; j < 32u; j++) {
                        int32_t l = out[2u * j], r = out[2u * j + 1u], x = l < 0 ? -l : l;
                        wav[2u * (i * 32u + j)] = (int16_t)clamp(l, -32768, 32767);
                        wav[2u * (i * 32u + j) + 1u] = (int16_t)clamp(r, -32768, 32767);
                        pk = x > pk ? x : pk;
                        e2 += (uint64_t)((int64_t)l * l);
                    }
                    if (eql.g[3] < gmin) gmin = eql.g[3];
                    if (eql.g[3] > gmax) gmax = eql.g[3];
                    if (trk[1].p[P_PAN] < pmin) pmin = trk[1].p[P_PAN];
                    if (trk[1].p[P_PAN] > pmax) pmax = trk[1].p[P_PAN];
                }
                eq_play_stop();
                snprintf(path, sizeof path, "%s/../eq_sounds/life_%s_%03u_cumbia.wav", out_dir, a < 3u ? "mallet" : "perc",
                         AMT[a]);
                fw = fopen(path, "wb");
                if (fw) {
                    uint32_t d = sizeof wav, h[11] = {0x46464952u, 36u + d, 0x45564157u, 0x20746d66u, 16u,
                                                      0x00020001u, 44100u, 44100u * 4u, 0x00100004u, 0x61746164u, d};
                    fwrite(h, 4, 11, fw);
                    fwrite(wav, 1, d, fw);
                    fclose(fw);
                }
                {
                    uint32_t ms = (uint32_t)(e2 / (44100u * 6u)), rms = 0;
                    while ((rms + 1u) * (rms + 1u) <= ms) rms++;
                    printf("  life %s %3u: pad gain %d..%d%%, track 2 pan %d..%d, peak %d rms %u; pushed %u, thinned %u, "
                           "answered %u, gave way %u, ghosts %u\n", a < 3u ? "mallet" : "perc  ", AMT[a], gmin * 100 / 32768, gmax * 100 / 32768,
                           pmin, pmax, pk, rms, eq_lstat[0], eq_lstat[1], eq_lstat[2], eq_lstat[3], eq_lstat[4]);
                }
            }
            {                                              /* Fill: each kind's bar, then heard */
                static int16_t wf[2u * 44100u * 8u];
                uint32_t kd, pos, z, y;
                const char *const KN2[2] = {"kit ", "perc"};
                eqx.keys = 0;
                for (kd = 0; kd < 4u; kd++) {
                    uint32_t from;
                    for (from = 0; from < 16u; from += 8u) {
                        uint32_t kk;
                        eqx.v[PX_FILL] = (int8_t)kd;
                        eqx.held = (uint16_t)(1u << PX_FILL);
                        eqx.fill_at = from;
                        for (kk = 0; kk < 2u; kk++) {
                            printf("  fill %-6s from %2u %s:", EQX_FILL[kd], from, KN2[kk]);
                            for (pos = from; pos < 16u; pos++) {
                                eq_step_t st;
                                uint32_t l;
                                eqp.tick = pos;
                                eq_fill_step(kk ? K_PERC : K_DRUM, &st);
                                printf(" ");
                                for (l = 0; l < 6u; l++) {
                                    uint32_t h = st.lane[l];
                                    printf("%c", EQ_ROLL(h) ? "rRBFDZOSU"[EQ_ROLL(h)] : ".gxX"[EQ_LV(h)]);
                                }
                            }
                            printf("\n");
                        }
                    }
                    eqx.held = 0;
                    {                                      /* heard: a bar of the groove, the fill from beat 3, a bar */
                        char path[600];
                        FILE *fw;
                        eq_blocks(30000u);
                        eq_play_start(1, 0, 0, 1);
                        for (z = 0; z < 44100u * 8u / 32u; z++) {
                            if (eqp.tick == 24u && !(eqx.keys >> PX_FILL & 1u) && z < 44100u * 6u / 32u)
                                eqx.keys = (uint16_t)(1u << PX_FILL);
                            if (eqp.tick >= 32u)
                                eqx.keys = 0;
                            mix_block(out, 32u);
                            for (y = 0; y < 64u; y++) wf[64u * z + y] = (int16_t)clamp(out[y], -32768, 32767);
                        }
                        eq_play_stop();
                        eqx.keys = 0;
                        snprintf(path, sizeof path, "%s/../eq_sounds/fill_%u_%s.wav", out_dir, kd, EQX_FILL[kd]);
                        fw = fopen(path, "wb");
                        if (fw) {
                            uint32_t d = sizeof wf, h[11] = {0x46464952u, 36u + d, 0x45564157u, 0x20746d66u, 16u,
                                                             0x00020001u, 44100u, 44100u * 4u, 0x00100004u, 0x61746164u, d};
                            fwrite(h, 4, 11, fw);
                            fwrite(wf, 1, d, fw);
                            fclose(fw);
                        }
                    }
                }
                eqx.v[PX_FILL] = 0;
                eq_go(EQ_FX);                              /* the list, then Fill held */
                eq.msg_t = 0;
                eq_shot("66_fx_list_fill");
                eq_hold(13u, 1);
                eq_turn_host(EN_K4, 2);
                eq.msg_t = 0;
                eq_shot("67_fx_fill");
                printf("  fill held: kind %d, held %04x", eqx_fill(), eqx.held);
                eq_hold(13u, 0);
                eqx.v[PX_FILL] = 0;
                eq_hold(14u, 1);
                printf("; key 15: kind %d", eqx_fill());
                eq_hold(15u, 1);
                printf("; then 16 too: kind %d", eqx_fill());
                eq_hold(15u, 0);
                printf("; 16 let go: kind %d", eqx_fill());
                eq_hold(14u, 0);
                printf("; none: %d\n", eqx_fill());
                eqx.keys = (uint16_t)(1u << PX_LIFE);
                eq_blocks(4u);
                eq_go(EQ_FX);
                eq.msg_t = 0;
                eq.dirty = 1;
                eq_frame_host();
                eq_shot("68_fx_list_life");
                eqx.keys = 0;
                eq_go(EQ_SONG);
            }
            if (getenv("EQ_WASH")) {                       /* (EQ_WASH=1: the mix's level, Wash off / held, per type) */
                uint32_t ty, w, bl, z;
                for (ty = 0; ty < 5u; ty++)                /* (5: Hall at Size 0, no duck: the loudest Wash) */
                for (w = 0; w < 2u; w++) {
                    uint64_t e2 = 0;
                    int32_t mx = 0, lpk = 0;
                    eqs.bus[BUS_RTYPE] = (int8_t)(ty & 3u);
                    eq_mix_apply();
                    eqx.keys = 0;
                    eqx.v[PX_WASH] = ty == 4u ? 0 : EQX_SET[PX_WASH].v;
                    eq_blocks(30000u);
                    eq_play_start(1, 0, 0, 1);
                    eqx.keys = w ? (uint16_t)(1u << PX_WASH) : 0u;
                    {
                    char path[600];
                    FILE *fw;
                    snprintf(path, sizeof path, "%s/../eq_sounds/wash_%u_%u.raw", out_dir, ty, w);
                    fw = fopen(path, "wb");
                    for (bl = 0; bl < 8000u; bl++) {
                        int16_t o16[64];
                        mix_block(out, 32u);
                        for (z = 0; z < 64u; z++) o16[z] = (int16_t)clamp(out[z], -32768, 32767);
                        if (fw && bl >= 2000u) fwrite(o16, 2, 64, fw);
                        for (z = 0; z < sizeof rev_comb / 2u; z++) {
                            int32_t v = rev_comb[z] < 0 ? -rev_comb[z] : rev_comb[z];
                            lpk = v > lpk ? v : lpk;
                        }
                        if (bl >= 2000u)
                            for (z = 0; z < 64u; z++) {
                                int32_t v = out[z] < 0 ? -out[z] : out[z];
                                e2 += (uint64_t)((int64_t)out[z] * out[z]);
                                mx = v > mx ? v : mx;
                            }
                    }
                    if (fw) fclose(fw);
                    }
                    eq_play_stop();
                    eqx.keys = 0;
                    printf("  wash type %u %s: rms %.0f peak %d, the reverb's lines peak %d\n", ty, w ? "held" : "off ",
                           sqrt((double)e2 / (6000.0 * 64.0)), mx, lpk);
                }
                {                                          /* the leveller: a dry 8000, a return of 12000 (too loud) */
                    static int32_t L[32], R[32], W[32];
                    uint32_t k, s, ph = 0;
                    double eo = 0, edr = 0;
                    eqx.v[PX_WASH] = 0;
                    for (k = 0; k < 4000u; k++) {
                        eqx.held = k < 3000u ? (uint16_t)(1u << PX_WASH) : 0u;
                        for (s = 0; s < 32u; s++, ph++) {
                            L[s] = R[s] = (int32_t)(8000.0 * sin(ph * 0.05));
                            W[s] = (int32_t)(12000.0 * sin(ph * 0.031));
                        }
                        if (k >= 2000u && k < 3000u)
                            for (s = 0; s < 32u; s++) edr += (double)L[s] * L[s];
                        eq_pfx_master(L, R, W, 32u);
                        if (k >= 2000u && k < 3000u)
                            for (s = 0; s < 32u; s++) eo += (double)L[s] * L[s];
                    }
                    printf("  wash leveller: dry rms %.0f, unlevelled %.0f, out %.0f; gain after let go %d\n", sqrt(edr / 32000.0),
                           sqrt(4000.0 * 4000.0 * 2.0 + 6000.0 * 6000.0 * 2.0), sqrt(eo / 32000.0), eqw.g);
                    eqx.held = 0;
                    eqx.v[PX_WASH] = EQX_SET[PX_WASH].v;
                }
                eqs.bus[BUS_RTYPE] = 0;
                eq_mix_apply();
            }
            if (getenv("EQ_REV")) {                        /* (EQ_REV=1: how full the Hall's lines run, sends 40 / 100) */
                uint32_t r, q, bl, ty;
                for (ty = 0; ty < 3u; ty++)
                for (r = 0; r < 2u; r++) {
                    int32_t mx = 0, mxo = 0;
                    uint64_t e2 = 0;
                    uint32_t cnt = 0;
                    for (q = 0; q < EQ_TRACKS; q++) eqs.mix[q][MX_REV] = r ? 100 : 40;
                    eqs.bus[BUS_RSIZE] = 60;
                    eqs.bus[BUS_RTYPE] = (int8_t)(ty == 0u ? 0 : ty == 1u ? 1 : 3);   /* Hall, Room, Spring */
                    eq_mix_apply();
                    eqx.keys = 0;
                    eq_blocks(30000u);
                    eq_play_start(1, 0, 0, 1);
                    for (bl = 0; bl < 20000u; bl++) {
                        uint32_t z;
                        mix_block(out, 32u);
                        for (z = 0; z < sizeof rev_comb / 2u; z++) {
                            int32_t v = rev_comb[z] < 0 ? -rev_comb[z] : rev_comb[z];
                            mx = v > mx ? v : mx;
                            if (!(bl & 63u)) { e2 += (uint64_t)((int64_t)rev_comb[z] * rev_comb[z]); cnt++; }
                        }
                        for (z = 0; z < 64u; z++) { int32_t v = out[z] < 0 ? -out[z] : out[z]; mxo = v > mxo ? v : mxo; }
                    }
                    eq_play_stop();
                    if (r == 0u) {                         /* (the mix with sends 40, written: two builds compared) */
                        static int16_t w2[2u * 44100u * 4u];
                        uint32_t z;
                        char path[600];
                        FILE *fw;
                        eq_blocks(30000u);
                        eq_play_start(1, 0, 0, 1);
                        for (z = 0; z < 44100u * 4u / 32u; z++) {
                            uint32_t y;
                            mix_block(out, 32u);
                            for (y = 0; y < 64u; y++) w2[64u * z + y] = (int16_t)clamp(out[y], -32768, 32767);
                        }
                        eq_play_stop();
                        snprintf(path, sizeof path, "%s/../eq_sounds/rev_%u.raw", out_dir, ty);
                        fw = fopen(path, "wb");
                        if (fw) { fwrite(w2, 1, sizeof w2, fw); fclose(fw); }
                    }
                    {
                        uint32_t ms = (uint32_t)(e2 / (cnt ? cnt : 1u)), rms = 0;
                        while ((rms + 1u) * (rms + 1u) <= ms) rms++;
                        printf("  %s lines, sends %u: peak %d rms %u (of 32767); mix peak %d\n", ty == 0u ? "hall  " : ty == 1u ? "room  " : "spring",
                               r ? 100u : 40u, mx, rms, mxo);
                    }
                }
                for (q = 0; q < EQ_TRACKS; q++) eqs.mix[q][MX_REV] = 0;
                eqs.bus[BUS_RTYPE] = 0;
                eq_mix_apply();
            }
            if (getenv("EQ_TIME")) {                       /* (EQ_TIME=1: the audio's cost, Life off and at 100) */
                uint32_t r;
                for (r = 0; r < 2u; r++) {
                    struct timespec t0, t1;
                    eqx.v[PX_LIFE] = 100;
                    eqx.keys = r ? (uint16_t)(1u << PX_LIFE) : 0u;
                    eq_blocks(30000u);
                    eq_play_start(1, 0, 0, 1);
                    clock_gettime(CLOCK_MONOTONIC, &t0);
                    eq_blocks(200000u);
                    clock_gettime(CLOCK_MONOTONIC, &t1);
                    eq_play_stop();
                    printf("  time: life %s: %.1f ns a block\n", r ? "100" : "off",
                           ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 200000.0);
                }
            }
            eqx.keys = 0;
            eq_blocks(30000u);
            printf("  life off again: depth %d, pans", eql.lv);
            for (t = 0; t < EQ_TRACKS; t++) printf(" %d/%d", trk[t].p[P_PAN], eqs.mix[t][MX_PAN] * 64 / 100);
            printf("\n");
            eqx.v[PX_LIFE] = EQX_SET[PX_LIFE].v;
        }
        {                                                  /* Life recorded: on at 4, ④ at 6, off at 10; replayed */
            uint32_t n0, k2, on5, on12;
            int32_t v7;
            eqx.clear = 1;
            eq_blocks(2u);
            eq_go(EQ_FX);
            eq_play_start(0, 0, 0, 1);
            eqx.arm = 1;
            eq_audio_to(4u);
            eq_hold(12u, 1);
            eq_hold(12u, 0);
            eq_audio_to(6u);
            eq_turn_host(EN_K4, 15);                       /* 40 -> 70 */
            eq_audio_to(10u);
            eq_hold(12u, 1);
            eq_hold(12u, 0);
            eqx.arm = 0;
            n0 = eqx.nev;
            printf("  life rec: %u events:", n0);
            for (k2 = 0; k2 < n0; k2++) printf(" %s@%u", eqx_ev[k2].k == XE_ON ? "on" : eqx_ev[k2].k == XE_OFF ? "off" : "val", eqx_ev[k2].t);
            eqx.v[PX_LIFE] = 40;                            /* (as before the take: the replay sets it) */
            {
                uint32_t cap = 400000u;
                while (eqp.tick >= 10u && --cap) eq_blocks(1u);
            }
            eq_audio_to(5u);
            on5 = eqx_on(PX_LIFE);
            eq_audio_to(7u);
            v7 = eqx.v[PX_LIFE];
            eq_audio_to(12u);
            on12 = eqx_on(PX_LIFE);
            printf("; replayed: on at 5 %u, amount at 7 %d, on at 12 %u, latched %u\n", on5, v7, on12,
                   (eqx.keys >> PX_LIFE) & 1u);
            eq_play_stop();
            eqx.clear = 1;
            eq_blocks(2u);
            eqx.v[PX_LIFE] = EQX_SET[PX_LIFE].v;
            eq_go(EQ_SONG);
        }
        {                                                  /* S spun on the Part screen: no slots eaten */
            uint32_t f0 = eq_free_slots(), f1, f2, n0;
            uint8_t lst[EQ_SEQS];
            eq.part = 0;
            eq.row = 1;
            eq_go(EQ_PART);
            n0 = eq_track_seqs(1, lst);
            eq_turn_host(EN_SELECT, 12);                   /* 12 clicks on, past the last */
            f1 = eq_free_slots();
            printf("  Part A track 2, S +12: seqs %u -> %u, free slots %u -> %u, on a blank one %d\n", n0,
                   eq_track_seqs(1, lst), f0, f1, eq_seq_blank(eqs.pseq[0][1]));
            eq_turn_host(EN_SELECT, -12);                  /* back to the first */
            eq_turn_host(EN_SELECT, 1);                    /* (any turn tidies) */
            eq_turn_host(EN_SELECT, -1);
            f2 = eq_free_slots();
            printf("  S back: seqs %u, free slots %u (blank one given back)\n", eq_track_seqs(1, lst), f2);
            eq_go(EQ_SONG);
        }
    }
    return 0;
}
