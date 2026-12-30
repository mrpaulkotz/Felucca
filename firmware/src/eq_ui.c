/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: our screens, ported from the web prototype (equator-fm/prototype/index.html).
 * felucca.c includes this file just before main.c and points the main loop's ui_input / ui_leds / ui_draw at
 * eq_input / eq_leds / eq_draw. While Felucca's own menu is open (a GLO tap) they hand over to
 * Felucca's, and HOME closes it as before.
 *
 * Done: the Song screen, the part lists (Add block, Change part, New part), the Part screen, the track's Sequence
 * page (the white keys enter steps; EDIT: note edit), SCL held + keys 1-4 mute tracks, and PLAY (eq_play.c: our
 * sequences on Felucca's engines, as stand-ins). The keys play nothing of Felucca's (its song.grid 2).
 *
 * Coordinates are the prototype's (its Figma frame, 240 x 240), rounded to whole pixels. A text's y is the
 * top of its line box, as the prototype's txt() y. */
#include "eq_fonts.h"
#include "eq_song.c"
#include "eq_play.c"
#include "eq_fx.c"
#include "eq_pfx.c"
#include "eq_save.c"

/* ---------------------------------------------------------------- colours --- */
#define EQ_BG RGB(0x2B, 0x2A, 0x2F)
#define EQ_W RGB(0xF4, 0xF4, 0xF4)
#define EQ_TEAL RGB(0x20, 0xE3, 0xB2)
#define EQ_DARK RGB(0x1B, 0x1B, 0x1F)
#define EQ_GREY RGB(0x9C, 0x9B, 0xA2)                     /* held steps, the x count */
#define EQ_INACT RGB(0x7C, 0x7B, 0x82)                    /* an inactive control */
#define EQ_MUTED RGB(0x6C, 0x6B, 0x72)                    /* a muted track */
#define EQ_EDGE RGB(0xD8, 0xD8, 0xD8)                     /* the steps' outline */
#define EQ_LIME RGB(0xB8, 0xDC, 0x1E)                     /* the Mixer's meters, */
#define EQ_ORANGE RGB(0xFF, 0x8A, 0x3D)                   /* their top 3 dB, a compressor's gain reduction */
#define EQ_FADER RGB(0xF0, 0xF0, 0xF0)
#define EQ_REC RGB(0xFF, 0x3B, 0x30)                      /* REC armed: recording, */
#define EQ_REC_ARM RGB(0xFF, 0x8A, 0x80)                  /* not (the song not playing) */
static const uint16_t EQ_PC[8] = {   /* part colours A..H */
    RGB(0xF2, 0xC2, 0x30), RGB(0xB8, 0xDC, 0x1E), RGB(0x4F, 0xE0, 0x4F), RGB(0x1F, 0xE0, 0xB4),
    RGB(0xFF, 0x8A, 0x3D), RGB(0xFF, 0x6F, 0x9A), RGB(0xA5, 0x8B, 0xFF), RGB(0x4F, 0xB3, 0xFF)};

#define EQ_MS(t) ((t) * 1000u * FM1_TICKS_PER_US)       /* ms in fm1_ticks */

/* the white keys, steps 1..16: their note keys (0 = F3 .. 26 = G5) */
static const uint8_t EQ_WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};

/* -------------------------------------------------------------- the screens --- */
enum { EQ_SONG, EQ_PICK, EQ_PART, EQ_SEQ, EQ_MIX, EQ_FX, EQ_CONFIRM, EQ_SONGS, EQ_COPY };   /* FX: the performance
                                                                       * effects; SONGS: the 8 song slots; COPY: the
                                                                       * track's sequence to another part */
/* the Mixer's pages (S) */
enum { MP_LEVEL, MP_REVERB, MP_DELAY, MP_COMP, MP_EQ, MP_N };
static const char *const EQ_MPN[MP_N] = {"Levels & Pan", "Reverb", "Delay", "Compressor/Limiter", "EQ"};
#define EQ_MSEND(p) ((p) == MP_REVERB || (p) == MP_DELAY)   /* the sends: the tracks only (no Master) */
/* the track's pages (S; Chord on melodic tracks only). The FX pages run in order, each on the pages before it.
 * ENV, SEQ and FX jump to Instrument, Sequence and Track FX 1 */
enum { TP_INST, TP_SEQ, TP_CHORD, TP_FEEL, TP_ROLLS, TP_FX1, TP_FX2, TP_N };
static const char *const EQ_TPN[TP_N] = {"Instrument", "Sequence", "Chord", "Feel", "Rolls", "Track FX 1", "Track FX 2"};
/* an FX page's effect's settings (1-4): the range of each (hi 0: none); the 4th is on / off */
static const struct { int8_t lo, hi; } EQ_TFR[TFX_N][4] = {
    {{0, 3}, {0, 8}, {0, 100}, {0, 1}},                    /* Tremolo: shape, time, amount */
    {{0, 0}, {0, 0}, {0, 100}, {0, 1}},                    /* Drive: amount */
    {{0, 90}, {0, 8}, {0, 100}, {0, 1}},                   /* Phaser: feedback, rate, amount */
    {{0, 100}, {0, 8}, {0, 100}, {0, 1}}};                 /* Chorus: depth, rate, amount */
static const char *const EQ_TFL[TFX_N][4] = {{"Shape", "Time", "Amount", "On/Off"}, {0, 0, "Amount", "On/Off"},
                                             {"Feedback", "Rate", "Amount", "On/Off"},
                                             {"Depth", "Rate", "Amount", "On/Off"}};
#define EQ_STEPPG(tp) ((tp) == TP_CHORD || (tp) == TP_FEEL || (tp) == TP_ROLLS)   /* one step at a time (the cursor) */
static const char *const EQ_LVN[4] = {"Neutral", "Ghost", "Neutral", "Accent"};
static const uint8_t EQ_ENVP[4] = {P_ATK, P_DEC, P_REL, P_SUS};   /* the Instrument page's (Felucca's ADSR) */
/* REC held: clear or delete what (S or ④ picks, OCT+ does it). The choices by screen (eq_clear_open):
 * - Song and Mixer: Delete song (the slot's saved copies erased, a new song in it), Clear song (every sequence's
 *   steps, every track's effects and envelope; blocks, parts, instruments, the Mixer and the tempo stay), Clear
 *   performance FX (its recording)
 * - Part: Clear part (every track's steps in it), Delete part (its blocks go, and its sequences no other part plays)
 * - the track's pages: Clear sequence (its steps here: notes, feel, chords, rolls; swing back to none; its length
 *   stays), Reset track (as in a new song: its sequences in every part empty, 16 steps 4/4, its instrument, variation,
 *   envelope and effect pages; its Mixer channel and mute stay)
 * - the FX screen: Clear performance FX */
enum { KA_COPY, KA_LINK, KA_UNLINK };                       /* Copy or link: what */
enum { CL_SEQ, CL_TRACK, CL_PART, CL_SONG, CL_DEL_SONG, CL_DEL_PART, CL_PFX, CL_N };
enum { PK_ADD, PK_CHANGE, PK_NEW };                        /* the lists (the prototype's openPick modes) */
#define IT_NEWPART 0x80u                                   /* list items: New part, Blank part, Part L, Copy Part L, */
#define IT_BLANK 0x81u
#define IT_SEED 0x90u                                      /* Seed: g (0x90 + g; checked before IT_PART / IT_COPY) */
#define IT_IS_SEED(it) (((it) & 0xF0u) == IT_SEED)
#define IT_PART 0x40u
#define IT_COPY 0x20u
static struct {
    uint8_t ready, scr, cur, labels, dirty;
    uint8_t pend;                    /* ④ on the Song screen past the parts: 1 "+" New part, 2 "-" Remove block */
    uint32_t start;                  /* the song position Play starts from (S jogs it by bars) */
    uint8_t pmode, pret, psel, pn, pitem[EQ_PARTS + 2 + EQ_NSEED];
    uint8_t pv, pv_item;             /* a seed's preview (SCL held on it): its part + 1 (0 none), the item it is of */
    uint32_t rs;                     /* the seeds' random numbers */
    uint8_t part, row;               /* the part being edited, its track */
    uint8_t lane, cursor, tp, edit;  /* the Sequence page: the lane, the step, the page (0 Sequence), note edit */
    uint8_t sel;                     /* SCL held: keys 1-4 mute tracks */
    int8_t tap_key;                  /* a melodic step's first tap: a second within 320 ms makes it a tie */
    uint32_t tap_t;
    uint32_t home_t0, glo_t0;
    uint8_t glo_held;                /* GLO down (S not turned): Felucca's menu opens when it is let go */
    uint8_t glo_used;                /* S turned while GLO was held (the track changed): no menu */
    uint8_t in_menu;                 /* Felucca's menu was open last frame */
    uint8_t msg_t;                   /* frames left of a message in place of the title */
    uint32_t play_t;                 /* PLAY's last tap (a second within 350 ms: the song on a loop) */
    uint8_t mtp;                     /* the Mixer's page */
    uint8_t msel;                    /* the Mixer's channels selected (white keys 1-5; bit 4 Master) */
    uint8_t mprev;                   /* the ones before a key's first tap (a second tap adds to them) */
    uint8_t home_lbl;                /* HOME held long enough for the labels (its release is no tap) */
    uint32_t meter_t;                /* the Mixer's meters last drawn */
    int32_t mpk[5][2];               /* their peaks for this drawing (taken once: the screen is drawn in two bands) */
    uint32_t shown;                  /* the step playing when last drawn */
    uint8_t fxprev, cprev;           /* the screen FX and the question came from */
    uint8_t copt[3], cn;             /* the question's choices (CL_*), how many */
    uint8_t csel;                    /* the one picked */
    uint8_t ssel, sprev;             /* the Songs list: the slot picked, the screen it came from */
    uint32_t save_t0;                /* SAVE held since (0: up) */
    uint8_t save_long;               /* held long enough: the Songs list opened */
    uint16_t xheld;                  /* the performance effects at work when last drawn */
    uint32_t rec_t0;                 /* REC down since (held 0.6 s: the question) */
    uint8_t rec_long;                /* .. held that long (its release is no tap) */
    uint8_t xarm;                    /* REC armed, recording: as last drawn */
    uint8_t rarm;                    /* the Sequence page's REC: the keys play the track and record */
    uint8_t lt;                      /* the track the live keys held play */
    uint32_t lprev;                  /* the live keys held, as sent */
    uint8_t cshown;                  /* the count-in as drawn */
    uint32_t seq_t0;                 /* SEQ down since (the Part screen: held 0.6 s, Copy sequence) */
    uint8_t seq_long;
    uint8_t kn, ksel, kitem[EQ_PARTS];   /* Copy or link: the parts it can go to, the one picked */
    uint8_t kstep, kan, kasel, kact[3];  /* .. 0 choosing what (kact: KA_*), 1 the part */
    uint8_t life_k;                  /* the FX screen: Life's key down last frame (a tap toggles it) */
    uint8_t oct_hold, oct_used;      /* OCT+ down on the Song screen (it acts when let go); ④ turned meanwhile (the
                                      * block moved: no OCT+ of its own) */
    char msg[24];
} eq;

static void eq_pv_drop(void);
static void eq_go(uint32_t s)
{
    if (s != EQ_PICK)
        eq_pv_drop();                                      /* (a seed's preview not kept: gone with the list) */
    eq.scr = (uint8_t)s;
    eq.pend = 0;
    eq.edit = 0;
    eq.rarm = 0;
    eq.dirty = 1;
}
static void eq_message(const char *m) { str_cpy(eq.msg, m, sizeof eq.msg); eq.msg_t = 90; eq.dirty = 1; }

static uint32_t eq_slot(void) { return eqs.pseq[eq.part][eq.row]; }   /* the sequence being edited */
static eq_seqh_t *eq_h(void) { return &eq_seqh[eq_slot()]; }
static eq_step_t *eq_q(void) { return eq_steps[eq_slot()]; }
static int eq_mel(void) { return eq_inst_melodic(eqs.instr[eq.row]); }

/* step i on the lane shown: on (a note or a hit; not a tie) */
static int eq_on_at(const eq_step_t *q, uint32_t i)
{
    return eq_mel() ? q[i].m.note > EQ_TIE : EQ_LV(q[i].lane[eq.lane]) != 0;
}
/* a step's level (1 Ghost .. 3 Accent), roll and roll time (f 0, 1, 2), on the lane shown */
static uint32_t eq_fld(const eq_step_t *s, uint32_t f)
{
    uint32_t h = s->lane[eq.lane];
    if (eq_mel())
        return f == 0 ? (s->m.lv ? s->m.lv : 2u) : f == 1 ? s->m.roll : s->m.rt;
    return f == 0 ? EQ_LV(h) : f == 1 ? EQ_ROLL(h) : EQ_RT(h);
}
static void eq_fld_set(eq_step_t *s, uint32_t f, uint32_t v)
{
    uint16_t *h = &s->lane[eq.lane];
    uint32_t a[3];
    if (eq_mel()) {
        if (f == 0) s->m.lv = (uint8_t)v;
        else if (f == 1) s->m.roll = (uint8_t)v;
        else s->m.rt = (uint8_t)v;
        return;
    }
    a[0] = EQ_LV(*h);
    a[1] = EQ_ROLL(*h);
    a[2] = EQ_RT(*h);
    a[f] = v;
    *h = (uint16_t)(EQ_KEEP(*h) | EQ_HIT(a[0], a[1], a[2]));
}
static void eq_hear(const eq_step_t *s)                    /* the step as it plays, level and roll (stopped) */
{
    uint8_t n[6];
    uint32_t nn = 1;
    if (eq_mel())
        nn = eq_chord_notes(n, s->m.chord, s->m.note, s->m.civ, eq.part, eq.row);
    else
        n[0] = EQ_LANE_NOTE[eqs.instr[eq.row]][eq.lane];
    eq_audition_roll(eq.row, n, nn, EQ_VEL[eq_fld(s, 0)], eq_fld(s, 1), eq_fld(s, 2),
                     eq_mel() ? 0 : EQ_PIT(s->lane[eq.lane]));
}
static int eq_first_on(void)                               /* the first step on from the cursor's row of 16, -1 none */
{
    uint32_t i, len = eq_h()->len;
    for (i = eq.cursor / 16u * 16u; i < len; i++)
        if (eq_on_at(eq_q(), i))
            return (int)i;
    return -1;
}

/* ---------------------------------------------------------------- the lists --- */
static void eq_pick_open(uint32_t mode, uint32_t ret)
{
    uint32_t p;
    eq_pv_drop();
    eq.pmode = (uint8_t)mode;
    eq.pret = (uint8_t)ret;
    eq.pn = 0;
    if (mode == PK_NEW) {
        eq.pitem[eq.pn++] = IT_BLANK;
        for (p = 0; p < EQ_NSEED; p++)                     /* the genre seeds */
            eq.pitem[eq.pn++] = (uint8_t)(IT_SEED + p);
        for (p = 0; p < EQ_PARTS; p++)
            if (eqs.used & (1u << p))
                eq.pitem[eq.pn++] = (uint8_t)(IT_COPY | p);
    } else {
        eq.pitem[eq.pn++] = IT_NEWPART;                    /* (always: when full, choosing it says why) */
        for (p = 0; p < EQ_PARTS; p++)
            if (eqs.used & (1u << p))
                eq.pitem[eq.pn++] = (uint8_t)(IT_PART | p);
    }
    eq.psel = 0;
    eq_go(EQ_PICK);
}
static void eq_item_label(uint32_t it, char *b)
{
    if (it == IT_NEWPART) str_cpy(b, "New part", 16);
    else if (it == IT_BLANK) str_cpy(b, "Blank part", 16);
    else if (IT_IS_SEED(it)) { str_cpy(b, "Seed: ", 16); eq_cat(b, EQ_SEEDS[it & 15u].name, 16); }
    else if (it & IT_PART) { str_cpy(b, "Part A", 16); b[5] = (char)('A' + (it & 7u)); }
    else { str_cpy(b, "Copy Part A", 16); b[10] = (char)('A' + (it & 7u)); }
}
static void eq_place(uint32_t mode, uint32_t p)            /* a block added at the end, or the current one changed */
{
    if (mode == PK_ADD) {
        if (eqs.nblock >= EQ_BLOCKS)
            return;
        eqs.block[eqs.nblock++] = (uint8_t)p;
        eq.cur = (uint8_t)(eqs.nblock - 1u);
    } else {
        eqs.block[eq.cur] = (uint8_t)p;
    }
}
static void eq_pick_act(void)
{
    uint32_t it = eq.pitem[eq.psel];
    int p;
    if (it == IT_NEWPART) {
        if (eq_part_room())
            eq_message(eq_part_room());
        else if (eq.pmode == PK_ADD && eqs.nblock >= EQ_BLOCKS)
            eq_message("64 blocks a song");
        else
            eq_pick_open(PK_NEW, eq.pmode);
        return;
    }
    if (eq.pret == PK_ADD && eqs.nblock >= EQ_BLOCKS) {
        eq_message("64 blocks a song");                    /* (else a part would be made and placed nowhere) */
        return;
    }
    if (IT_IS_SEED(it)) {                                  /* a seed: the variation heard, else a new one */
        if (eq.pv && eq.pv_item == it) {
            eq_play_stop();
            p = eq.pv - 1;
            eq.pv = 0;
        } else {
            eq_pv_drop();
            p = eq_part_seed(&EQ_SEEDS[it & 15u], &eq.rs);
        }
    } else if (it & IT_PART) {
        eq_place(eq.pmode, it & 7u);
        eq_go(EQ_SONG);
        return;
    } else {
        p = eq_part_new(it == IT_BLANK ? -1 : (int)(it & 7u));   /* Blank or Copy: a new letter */
    }
    if (p < 0) {
        eq_message(eq_part_room() ? eq_part_room() : "No room for a part");
        return;
    }
    eq_place(eq.pret, (uint32_t)p);
    eq.part = (uint8_t)p;                                  /* on into the new part */
    eq.row = 0;
    eq_go(EQ_PART);
}

/* holding SCL on a seed plays a part made from it, on a loop (4 bars), from the start; letting go stops it and keeps
 * it, so that OCT+ makes the part heard. Another item, or leaving the list, unmakes it */
static void eq_pv_drop(void)
{
    if (!eq.pv)
        return;
    eq_play_stop();
    fm1_irq_off();
    eq_part_drop(eq.pv - 1u);
    fm1_irq_on();
    eq.pv = 0;
}
static void eq_pv_start(void)
{
    uint32_t it = eq.pitem[eq.psel];
    int p;
    if (!IT_IS_SEED(it))
        return;
    if (!eq.pv || eq.pv_item != it) {
        eq_pv_drop();
        p = eq_part_seed(&EQ_SEEDS[it & 15u], &eq.rs);
        if (p < 0) {
            eq_message(eq_part_room() ? eq_part_room() : "No room for a part");
            return;
        }
        eq.pv = (uint8_t)(p + 1);
        eq.pv_item = (uint8_t)it;
    }
    eq_play_stop();
    eq_play_start(1, eq.pv - 1u, 0, 1);
}

/* ④'s choices on a block: the parts made, then "+" (when full, it says why), then "-" while there are 2 blocks */
static uint32_t eq_opts(uint8_t *o)
{
    uint32_t p, n = 0;
    for (p = 0; p < EQ_PARTS; p++)
        if (eqs.used & (1u << p))
            o[n++] = (uint8_t)p;
    o[n++] = 0x10;
    if (eqs.nblock > 1u)
        o[n++] = 0x20;
    return n;
}
static int eq_confirm_pend(void)
{
    uint32_t i, total;
    if (!eq.pend || eq.cur >= eqs.nblock)
        return 0;
    if (eq.pend == 1) {
        if (eq_part_room()) {
            eq_message(eq_part_room());
            return 1;
        }
        eq.pend = 0;
        eq_pick_open(PK_NEW, PK_CHANGE);
        return 1;
    }
    for (i = eq.cur; i + 1u < eqs.nblock; i++)             /* (no memmove in the firmware's libc) */
        eqs.block[i] = eqs.block[i + 1u];
    eqs.nblock--;
    if (eq.cur >= eqs.nblock)
        eq.cur = (uint8_t)(eqs.nblock - 1u);
    total = eq_song_ticks();
    if (eq.start >= total)
        eq.start = total ? total - 1u : 0u;
    eq.pend = 0;
    return 1;
}

/* OCT+ held + ④ on the Song screen: the selected block moves d places, the others close up behind it */
static void eq_block_move(int32_t d)
{
    uint32_t to, i;
    uint8_t p;
    if (eq.cur >= eqs.nblock)
        return;
    to = (uint32_t)eq_clamp((int32_t)eq.cur + d, 0, (int32_t)eqs.nblock - 1);
    if (to == eq.cur)
        return;
    fm1_irq_off();                                         /* (the player reads the blocks) */
    p = eqs.block[eq.cur];
    if (to > eq.cur)
        for (i = eq.cur; i < to; i++)
            eqs.block[i] = eqs.block[i + 1u];
    else
        for (i = eq.cur; i > to; i--)
            eqs.block[i] = eqs.block[i - 1u];
    eqs.block[to] = p;
    fm1_irq_on();
    eq.cur = (uint8_t)to;
    eq.pend = 0;
}

/* the other parts made that play part p's sequence on track t (linked to it), as a bit per part */
static uint32_t eq_links(uint32_t p, uint32_t t)
{
    uint32_t q, m = 0;
    for (q = 0; q < EQ_PARTS; q++)
        if (q != p && ((eqs.used >> q) & 1u) && eqs.pseq[q][t] == eqs.pseq[p][t])
            m |= 1u << q;
    return m;
}
/* SEQ held on the Part screen: Copy or link, the selected track's sequence. First what (④): Copy to a part, Link to a
 * part, and Unlink when it's linked; then the part (④) */
static void eq_copy_open(void)
{
    uint32_t p, n = 0;
    for (p = 0; p < EQ_PARTS; p++)
        n += p != eq.part && ((eqs.used >> p) & 1u);
    eq.kan = 0;
    if (n) {
        eq.kact[eq.kan++] = KA_COPY;
        eq.kact[eq.kan++] = KA_LINK;
    }
    if (eq_links(eq.part, eq.row))
        eq.kact[eq.kan++] = KA_UNLINK;
    if (!eq.kan) {
        eq_message("No other part");
        return;
    }
    eq.kasel = 0;
    eq.kstep = 0;
    eq_go(EQ_COPY);
}
/* .. OCT+ on what: Unlink is done; Copy and Link go on to the parts (Link: those not linked already) */
static void eq_copy_what(void)
{
    uint32_t a = eq.kact[eq.kasel < eq.kan ? eq.kasel : 0u], p, ln = eq_links(eq.part, eq.row);
    if (a == KA_UNLINK) {                                  /* this part gets its own copy; the others keep theirs */
        int s;
        eq_seq_gc();
        s = eq_seq_new(eq.row, (int)eqs.pseq[eq.part][eq.row]);
        if (s < 0) {
            eq_message(eq_free_slots() ? "16 sequences a track" : "32 sequences a song");
            return;
        }
        fm1_irq_off();
        eqs.pseq[eq.part][eq.row] = (uint8_t)s;
        fm1_irq_on();
        eq_go(EQ_PART);
        eq_message("Unlinked");
        return;
    }
    eq.kn = 0;
    for (p = 0; p < EQ_PARTS; p++)
        if (p != eq.part && ((eqs.used >> p) & 1u) && !(a == KA_LINK && ((ln >> p) & 1u)))
            eq.kitem[eq.kn++] = (uint8_t)p;
    if (!eq.kn) {
        eq_message("Linked to every part");
        return;
    }
    eq.ksel = 0;
    eq.kstep = 1;
}
/* .. Link, OCT+ on part q: q plays this part's sequence from now on (one sequence, edited from either). The one q
 * played is let go, unless another part plays it too */
static void eq_link_do(uint32_t q)
{
    uint32_t t = eq.row, old = eqs.pseq[q][t], p, kept = 0;
    char m[24];
    fm1_irq_off();
    eqs.pseq[q][t] = eqs.pseq[eq.part][t];
    for (p = 0; p < EQ_PARTS; p++)
        kept |= ((eqs.used >> p) & 1u) && eqs.pseq[p][t] == old;
    if (!kept)
        eq_seqh[old].track = EQ_FREE;
    fm1_irq_on();
    str_cpy(m, "Linked to Part A", sizeof m);
    m[15] = (char)('A' + q);
    eq_message(m);
}
/* .. OCT+: track eq.row's sequence in part eq.part copied into part q's. Its own sequence there is overwritten; one
 * another part plays too is left to it, and part q gets a new copy */
static void eq_copy_do(uint32_t q)
{
    uint32_t t = eq.row, src = eqs.pseq[eq.part][t], dst = eqs.pseq[q][t], p, shared = 0;
    char m[24];
    if (src == dst) {
        eq_message("The same sequence");
        return;
    }
    for (p = 0; p < EQ_PARTS; p++)
        shared |= p != q && ((eqs.used >> p) & 1u) && eqs.pseq[p][t] == dst;
    fm1_irq_off();                                         /* (the player reads them) */
    if (shared) {
        int s;
        eq_seq_gc();
        s = eq_seq_new(t, (int)src);
        if (s >= 0)
            eqs.pseq[q][t] = (uint8_t)s;
        fm1_irq_on();
        if (s < 0) {
            eq_message("No room for a sequence");
            return;
        }
    } else {
        eq_seqh[dst] = eq_seqh[src];
        memcpy(eq_steps[dst], eq_steps[src], sizeof eq_steps[dst]);
        fm1_irq_on();
    }
    str_cpy(m, "Copied to Part A", sizeof m);
    m[15] = (char)('A' + q);
    eq_message(m);
}

/* ----------------------------------------------------------------- input --- */
static void eq_turn_song(uint32_t k, int32_t d)
{
    switch (k) {
    case 1:                                                /* (an external clock sets it: midi_clock.c) */
        if (!song.g[G_CLOCK])
            song.g[G_BPM] = (int16_t)eq_clamp(song.g[G_BPM] + d, 40, 240);
        break;
    case 2:
        eqs.sig = (uint8_t)(((int32_t)eqs.sig + d % (int32_t)EQ_NSIG + (int32_t)EQ_NSIG) % (int32_t)EQ_NSIG);
        break;
    case 4:                                                /* the block (past the last: Add block) */
        if (eq.oct_hold) {                                 /* OCT+ held: the block moves */
            eq.oct_used = 1;
            eq_block_move(d);
            break;
        }
        eq.cur = (uint8_t)eq_clamp((int32_t)eq.cur + d, 0, eqs.nblock);
        eq.pend = 0;
        break;
    case 3: {                                              /* the block's part (past the parts: New part, Remove) */
        uint8_t o[EQ_PARTS + 2];
        uint32_t n, i, now;
        int32_t k2;
        if (eq.cur >= eqs.nblock)
            return;
        n = eq_opts(o);
        now = eq.pend == 1 ? 0x10u : eq.pend == 2 ? 0x20u : eqs.block[eq.cur];
        for (i = 0; i < n && o[i] != now; i++)
            ;
        k2 = eq_clamp((int32_t)i + d, 0, (int32_t)n - 1);
        if (o[k2] == 0x10) eq.pend = 1;
        else if (o[k2] == 0x20) eq.pend = 2;
        else { eq.pend = 0; eqs.block[eq.cur] = o[k2]; }
        break;
    }
    case 7: {                                              /* S: jog by bars (playing: the playhead moves) */
        uint32_t bar = eq_spb(), total = eq_song_ticks();
        int32_t end = total ? (int32_t)total - 1 : 0;
        if (eqp.run && !eqp.solo) {
            fm1_irq_off();                                 /* (the player reads and moves the tick) */
            eq_play_jump((uint32_t)eq_clamp((int32_t)(eqp.tick / bar * bar) + d * (int32_t)bar, 0, end));
            fm1_irq_on();
            eq.start = eqp.tick;
        } else {
            eq.start = (uint32_t)eq_clamp((int32_t)(eq.start / bar * bar) + d * (int32_t)bar, 0, end);
        }
        break;
    }
    }
}
/* P's order: the drum instruments, then the melodic ones together (no drum kit between two melodic ones: a melodic
 * sequence goes through the drum conversion only on the way to a drum instrument) */
static const uint8_t EQ_IORD[EQ_NINST] = {0, 3, 1, 2, 4, 5};   /* Felt kit, Percussion, Mallet, Organ, Pad, Voices */
static void eq_turn_inst(uint32_t k, int32_t d)            /* P and A, on the Part screen and the Instrument page */
{
    if (k == 5) {
        uint32_t o, n;
        for (o = 0; o < EQ_NINST - 1u && EQ_IORD[o] != eqs.instr[eq.row]; o++)
            ;
        n = EQ_IORD[eq_clamp((int32_t)o + d, 0, EQ_NINST - 1)];
        if (n != eqs.instr[eq.row]) {
            fm1_irq_off();                                 /* (the steps change under the player) */
            eq_set_inst(eq.row, n);
            fm1_irq_on();
            eq.lane = 0;
            eq.edit = 0;
            if (eq.tp == TP_CHORD && !eq_mel())
                eq.tp = TP_SEQ;
            eq_sound(eq.row);
        }
    } else if (k == 6) {
        uint32_t v = (uint32_t)eq_clamp((int32_t)eqs.ivar[eq.row] + d, 0, 3);
        if (v != eqs.ivar[eq.row]) {
            eqs.ivar[eq.row] = (uint8_t)v;
            eq_sound(eq.row);
        }
    }
}
static void eq_turn_part(uint32_t k, int32_t d)
{
    switch (k) {
    case 3:                                                /* the part's length */
        eqs.bars[eq.part] = (uint8_t)eq_clamp((int32_t)eqs.bars[eq.part] + d, 1, 16);
        break;
    case 4:                                                /* the track */
        eq.row = (uint8_t)eq_clamp((int32_t)eq.row + d, 0, EQ_TRACKS - 1);
        break;
    case 7: {                                              /* S: the track's sequence; past the last one, a new one */
        uint8_t list[EQ_SEQS];
        uint32_t n, i;
        eq_seq_gc();
        n = eq_track_seqs(eq.row, list);
        int32_t j;
        for (i = 0; i < n && list[i] != eq_slot(); i++)
            ;
        j = (int32_t)i + d;
        if (j >= (int32_t)n && i == n - 1u && eq_seq_blank(eq_slot())) {
            j = (int32_t)n - 1;                            /* on a blank one already: no more */
        } else if (j >= (int32_t)n) {
            int s = eq_seq_new(eq.row, -1);
            if (s >= 0)
                list[n++] = (uint8_t)s;
            else
                eq_message(n >= EQ_SEQ_PER_TRACK ? "16 sequences a track" : "No room for a sequence");
        }
        eqs.pseq[eq.part][eq.row] = list[eq_clamp(j, 0, (int32_t)n - 1)];
        break;
    }
    default:
        eq_turn_inst(k, d);
    }
}
static void eq_page(int32_t d)                             /* S: the track's pages */
{
    int was = EQ_STEPPG(eq.tp);
    int32_t n = eq_clamp((int32_t)eq.tp + d, 0, TP_N - 1);
    if (n == TP_CHORD && !eq_mel())                        /* (drums: no chords) */
        n = eq_clamp(n + (d > 0 ? 1 : -1), 0, TP_N - 1);
    if (n == TP_CHORD && !eq_mel())
        n = eq.tp;
    eq.tp = (uint8_t)n;
    eq.edit = 0;
    eq.rarm = 0;
    if (EQ_STEPPG(eq.tp) && !was) {                        /* onto the first step that is on */
        int f = eq_first_on();
        eq.cursor = (uint8_t)(f >= 0 ? (uint32_t)f : eq.cursor / 16u * 16u);
    } else if (!EQ_STEPPG(eq.tp)) {
        eq.cursor = (uint8_t)(eq.cursor / 16u * 16u);
    }
}
static void eq_track_to(int32_t d)                         /* GLO held + S on the track's pages: the next track */
{
    uint32_t n = (uint32_t)eq_clamp((int32_t)eq.row + d, 0, EQ_TRACKS - 1);
    if (n == eq.row)
        return;
    eq.row = (uint8_t)n;
    eq.lane = 0;
    eq.edit = 0;
    eq.cursor = 0;
    if (eq.tp == TP_CHORD && !eq_mel())                    /* (drums: no chords) */
        eq.tp = TP_SEQ;
    if (EQ_STEPPG(eq.tp)) {
        int f = eq_first_on();
        eq.cursor = (uint8_t)(f >= 0 ? (uint32_t)f : 0u);
    }
}
static void eq_page_to(uint32_t tp)                        /* ENV, SEQ, FX on the track's pages: straight to one */
{
    eq_page((int32_t)tp - (int32_t)eq.tp);
}
/* Chord: ③ chord ④ step (① key and ② note shown); its custom chord (OCT+): ①-④ each note's interval. Feel: ①
 * swing ② lane ③ accent / ghost ④ step. Rolls: ① time ② lane ③ roll ④ step */
static void eq_turn_steppg(uint32_t k, int32_t d)
{
    eq_seqh_t *h = eq_h();
    eq_step_t *s = &eq_q()[eq.cursor];
    int on = eq_on_at(eq_q(), eq.cursor), f;
    if (eq.tp == TP_CHORD && eq.edit) {                    /* a note of the custom chord: Off, -12 .. +24 */
        if (k >= 1u && k <= 4u && on) {
            int8_t *c = &s->m.civ[k - 1u];
            int32_t v = *c == EQ_CIV_OFF ? EQ_CIV_LO - 1 : *c;
            v = eq_clamp(v + d, EQ_CIV_LO - 1, EQ_CIV_HI);
            *c = (int8_t)(v < EQ_CIV_LO ? EQ_CIV_OFF : v);
            eq_hear(s);
        }
        return;
    }
    if (eq.tp == TP_CHORD && k < 3u)                      /* (① ② only shown) */
        return;
    if (k == 2u) {                                         /* the lane */
        if (eq_mel())
            return;
        eq.lane = (uint8_t)eq_clamp((int32_t)eq.lane + d, 0, EQ_INST[eqs.instr[eq.row]].nlane - 1);
        f = eq_first_on();
        if (f >= 0 && !eq_on_at(eq_q(), eq.cursor))
            eq.cursor = (uint8_t)f;
        return;
    }
    switch (k) {
    case 1:
        if (eq.tp == TP_FEEL) {                            /* Feel: swing */
            h->swing = (uint8_t)eq_clamp((int32_t)(h->swing > 50u ? h->swing : 50u) + d, 50, 75);
        } else if (on && eq_fld(s, 1)) {                   /* Rolls: the roll's time */
            eq_fld_set(s, 2, (uint32_t)eq_clamp((int32_t)eq_fld(s, 2) + d, 0, EQ_NRT - 1));
            eq_hear(s);
        }
        break;
    case 4:                                                /* the step */
        eq.cursor = (uint8_t)eq_clamp((int32_t)eq.cursor + d, 0, h->len - 1);
        break;
    case 3:                                                /* the step's level, roll or chord */
        if (!on)
            break;
        if (eq.tp == TP_FEEL)
            eq_fld_set(s, 0, (uint32_t)eq_clamp((int32_t)eq_fld(s, 0) + d, 1, 3));
        else if (eq.tp == TP_ROLLS)
            eq_fld_set(s, 1, (uint32_t)eq_clamp((int32_t)eq_fld(s, 1) + d, 0, EQ_NROLL - 1));
        else {                                             /* (onto Custom never set: the chord it came from) */
            uint32_t was = s->m.chord < EQ_NCHORD ? s->m.chord : 0u;
            s->m.chord = (uint8_t)eq_clamp((int32_t)was + d, 0, EQ_NCHORD - 1);
            if (s->m.chord == EQC_CUSTOM && !(s->m.civ[0] | s->m.civ[1] | s->m.civ[2] | s->m.civ[3]))
                eq_civ_seed(s, was, eq.part, eq.row);
        }
        eq_hear(s);
        break;
    }
}
static void eq_turn_seq(uint32_t k, int32_t d)
{
    eq_seqh_t *h = eq_h();
    eq_step_t *q = eq_q();
    if (k >= 5u) {
        if (k == 7u)
            eq_page(d);
        else if (eq.tp == TP_INST)                         /* (P and A: the instrument, on its page only) */
            eq_turn_inst(k, d);
        else if (k == 5u && eq.tp >= TP_FX1)               /* P on an FX page: its effect */
            eqs.tfx[eq.row][eq.tp - TP_FX1] = (uint8_t)eq_clamp((int32_t)eqs.tfx[eq.row][eq.tp - TP_FX1] + d, 0,
                                                                 TFX_N - 1);
        return;
    }
    if (eq.tp == TP_INST) {                                /* Felucca's ADSR, 0..127 each */
        int16_t *v = &trk[eq.row].p[EQ_ENVP[k - 1u]];
        *v = (int16_t)eq_clamp(*v + d, 0, 127);
        return;
    }
    if (EQ_STEPPG(eq.tp)) {
        eq_turn_steppg(k, d);
        return;
    }
    if (eq.tp >= TP_FX1) {                                 /* an FX page: its effect's settings */
        uint32_t s = eq.tp - TP_FX1, ty = eqs.tfx[eq.row][s] % TFX_N;
        int8_t *v = &eqs.tfp[eq.row][s][ty][k - 1u];
        if (EQ_TFR[ty][k - 1u].hi)
            *v = (int8_t)eq_clamp(*v + d, EQ_TFR[ty][k - 1u].lo, EQ_TFR[ty][k - 1u].hi);
        return;
    }
    if (eq.edit) {                                         /* ④ the step, ③ its pitch (drums: ② the lane) */
        if (k == 4) {
            eq.cursor = (uint8_t)eq_clamp((int32_t)eq.cursor + d, 0, h->len - 1);
        } else if (k == 3 && eq_mel() && q[eq.cursor].m.note > EQ_TIE) {
            q[eq.cursor].m.note = (uint8_t)eq_clamp((int32_t)q[eq.cursor].m.note + d, 24, 96);
            eq_audition(eq.row, q[eq.cursor].m.note, EQ_VEL[2]);
        } else if (k == 3 && !eq_mel() && EQ_LV(q[eq.cursor].lane[eq.lane])) {   /* a hit: -24 .. +24 semitones */
            uint16_t *l = &q[eq.cursor].lane[eq.lane];
            *l = (uint16_t)((*l & 0x1FFu) | EQ_PITB(eq_clamp(EQ_PIT(*l) + d, -EQ_PMAX, EQ_PMAX)));
            eq_hear(&q[eq.cursor]);
        } else if (k == 2 && !eq_mel()) {
            eq.lane = (uint8_t)eq_clamp((int32_t)eq.lane + d, 0, EQ_INST[eqs.instr[eq.row]].nlane - 1);
        }
        return;
    }
    switch (k) {                                           /* ① time sig ② length ③ lane ④ the row of 16 */
    case 3:
        if (!eq_mel())
            eq.lane = (uint8_t)eq_clamp((int32_t)eq.lane + d, 0, EQ_INST[eqs.instr[eq.row]].nlane - 1);
        break;
    case 1:
        h->sig = (uint8_t)(((int32_t)h->sig + d % (int32_t)EQ_NSIG + (int32_t)EQ_NSIG) % (int32_t)EQ_NSIG);
        break;
    case 2:
        h->len = (uint8_t)eq_clamp((int32_t)h->len + d, 1, EQ_STEPS);
        if (eq.cursor >= h->len)
            eq.cursor = (uint8_t)(h->len - 1u);
        break;
    case 4: {                                              /* the row of 16 the white keys play */
        int32_t pages = (h->len + 15) / 16;
        eq.cursor = (uint8_t)(eq_clamp(eq.cursor / 16 + d, 0, pages - 1) * 16);
        break;
    }
    }
}
/* the Mixer's channels the encoders change: the ones selected (Reverb and Delay: the tracks only) */
static uint32_t eq_mchans(void) { return eq.msel & (EQ_MSEND(eq.mtp) ? 0x0Fu : 0x1Fu); }
/* white key i (0..4): a tap selects it alone; a second tap within 320 ms keeps the ones selected before as well */
static void eq_mpick(uint32_t i, uint32_t now)
{
    uint32_t b = 1u << i;
    if (i > 4u || (EQ_MSEND(eq.mtp) && i == 4u))
        return;
    if (eq.tap_key == (int8_t)(16 + i) && now - eq.tap_t < EQ_MS(320u)) {
        eq.msel = (uint8_t)(eq.mprev | b);
        eq.tap_key = -1;
        return;
    }
    eq.mprev = eq.msel;
    eq.msel = (uint8_t)b;
    eq.tap_key = (int8_t)(16 + i);                         /* (16 on: not a step's key) */
    eq.tap_t = now;
}
/* Levels: 3 pan, 4 level. Reverb: 1 type, 2 size, 3 HF damp, 4 mix. Delay: 1 type, 2 time, 3 feedback, 4 mix.
 * Compressor: 4 amount. EQ: 1 low, 2 mid, 3 mid freq, 4 high. A channel's own setting changes on each selected one; the
 * EQ's starts from the leftmost selected channel's value (all the selected get it) */
static void eq_turn_mix(uint32_t k, int32_t d)
{
    static const struct { int8_t lo, hi; } EQR[EQB_N] = {{-12, 12}, {-12, 12}, {0, 7}, {-12, 12}};
    uint32_t on = eq_mchans(), i, left = 5u;
    int8_t *bus = eqs.bus;
    if (k == 7u) {
        eq.mtp = (uint8_t)eq_clamp((int32_t)eq.mtp + d, 0, MP_N - 1);
        return;
    }
    if (k < 1u || k > 4u)
        return;
    for (i = 0; i < 5u && left == 5u; i++)
        if ((on >> i) & 1u)
            left = i;
    switch (eq.mtp) {
    case MP_LEVEL:
        for (i = 0; i < 5u; i++)
            if ((on >> i) & 1u) {
                int8_t *m = eqs.mix[i];
                if (k == 3u) m[MX_PAN] = (int8_t)eq_clamp(m[MX_PAN] + 5 * d, -100, 100);
                else if (k == 4u) m[MX_LVL] = (int8_t)eq_clamp(m[MX_LVL] + d, -41, 6);
            }
        break;
    case MP_REVERB:
        if (k == 1u) bus[BUS_RTYPE] = (int8_t)eq_clamp(bus[BUS_RTYPE] + d, 0, 3);
        else if (k == 2u) bus[BUS_RSIZE] = (int8_t)eq_clamp(bus[BUS_RSIZE] + d, 0, 100);
        else if (k == 3u) bus[BUS_RDAMP] = (int8_t)eq_clamp(bus[BUS_RDAMP] + d, 0, 100);
        else
            for (i = 0; i < 4u; i++)
                if ((on >> i) & 1u)
                    eqs.mix[i][MX_REV] = (int8_t)eq_clamp(eqs.mix[i][MX_REV] + 2 * d, 0, 100);
        break;
    case MP_DELAY:
        if (k == 1u) bus[BUS_DTYPE] = (int8_t)eq_clamp(bus[BUS_DTYPE] + d, 0, 2);
        else if (k == 2u) bus[BUS_DTIME] = (int8_t)eq_clamp(bus[BUS_DTIME] + d, 0, EQ_NDTIME - 1);
        else if (k == 3u) bus[BUS_FB] = (int8_t)eq_clamp(bus[BUS_FB] + d, 0, 95);
        else
            for (i = 0; i < 4u; i++)
                if ((on >> i) & 1u)
                    eqs.mix[i][MX_DLY] = (int8_t)eq_clamp(eqs.mix[i][MX_DLY] + 2 * d, 0, 100);
        break;
    case MP_COMP:
        for (i = 0; i < 5u && k == 4u; i++)
            if ((on >> i) & 1u)
                eqs.mix[i][MX_CMP] = (int8_t)eq_clamp(eqs.mix[i][MX_CMP] + 2 * d, 0, 100);
        break;
    default:                                               /* EQ */
        if (left < 5u) {
            int8_t v = (int8_t)eq_clamp(eqs.eq[left][k - 1u] + d, EQR[k - 1u].lo, EQR[k - 1u].hi);
            for (i = 0; i < 5u; i++)
                if ((on >> i) & 1u)
                    eqs.eq[i][k - 1u] = v;
        }
    }
    eq_mix_apply();
}

/* the FX screen: (4) the setting of the last effect pressed, while any is held */
static void eq_turn_fx(uint32_t k, int32_t d)
{
    uint32_t e = eqx.last;
    int32_t v;
    if (e >= PX_N || !((eqx.held >> e) & 1u))
        e = PX_LIFE;                                       /* (the last one let go: Life's, if it's on) */
    if (k != 4u || !((eqx.held >> e) & 1u))
        return;
    v = eq_clamp(eqx.v[e] + d * EQX_SET[e].st, EQX_SET[e].lo, EQX_SET[e].hi);
    if (v != eqx.v[e]) {
        eqx.v[e] = (int8_t)v;
        eqx.vrec = (uint8_t)(e + 1u);
    }
}

static void eq_turn(uint32_t k, int32_t d)                 /* k: 1..4 the knobs, 5 P, 6 A, 7 S */
{
    switch (eq.scr) {
    case EQ_MIX: eq_turn_mix(k, d); break;
    case EQ_FX: eq_turn_fx(k, d); break;
    case EQ_SONGS:
        if (k == 7u)                                       /* S: the slot */
            eq.ssel = (uint8_t)eq_clamp((int32_t)eq.ssel + d, 0, EQF_SLOTS - 1);
        break;
    case EQ_CONFIRM:
        if (k == 7u || k == 4u)                            /* S or ④: what */
            eq.csel = (uint8_t)eq_clamp((int32_t)eq.csel + d, 0, (int32_t)eq.cn - 1);
        break;
    case EQ_COPY:                                          /* ④: what, then the part */
        if (k == 4 && eq.kstep)
            eq.ksel = (uint8_t)eq_clamp((int32_t)eq.ksel + d, 0, (int32_t)eq.kn - 1);
        else if (k == 4)
            eq.kasel = (uint8_t)eq_clamp((int32_t)eq.kasel + d, 0, (int32_t)eq.kan - 1);
        break;
    case EQ_PICK:                                          /* ④: the item (a preview: the new one's, if a seed) */
        if (k == 4) {
            uint32_t was = eq.psel;
            eq.psel = (uint8_t)eq_clamp((int32_t)eq.psel + d, 0, (int32_t)eq.pn - 1);
            if (eq.psel != was) {
                eq_pv_drop();
                if (eq.sel)
                    eq_pv_start();
            }
        }
        break;
    case EQ_PART: eq_turn_part(k, d); break;
    case EQ_SEQ: eq_turn_seq(k, d); break;
    default: eq_turn_song(k, d);
    }
}

static void eq_song_fresh(uint32_t slot)                   /* a new song, in slot `slot` */
{
    uint32_t t;
    eq_play_stop();
    fm1_irq_off();
    eq_song_new();
    eqx.nev = 0;
    eqx.ai = 0;
    fm1_irq_on();
    eqs.name[5] = (char)('1' + slot);
    for (t = 0; t < EQ_TRACKS; t++)
        eq_sound(t);
    eq_mix_apply();
    eqf.slot = (uint8_t)slot;
    eq.cur = 0;
    eq.start = 0;
    eq.part = 0;
    eq.row = 0;
}
/* part p deleted: its blocks go (none left: one block of the first part there is), and the sequences no other part
 * plays are freed. 0 done, -1 it is the only part */
static int eq_part_delete(uint32_t p)
{
    uint32_t t, q, i, n = 0, first = EQ_PARTS;
    for (q = 0; q < EQ_PARTS; q++)
        if (q != p && ((eqs.used >> q) & 1u) && first == EQ_PARTS)
            first = q;
    if (first == EQ_PARTS || !((eqs.used >> p) & 1u))
        return -1;
    eq_play_stop();
    fm1_irq_off();
    for (t = 0; t < EQ_TRACKS; t++) {
        uint32_t slot = eqs.pseq[p][t], shared = 0;
        for (q = 0; q < EQ_PARTS; q++)
            shared |= q != p && ((eqs.used >> q) & 1u) && eqs.pseq[q][t] == slot;
        if (!shared)
            eq_seqh[slot].track = EQ_FREE;
    }
    for (i = 0; i < eqs.nblock; i++)
        if (eqs.block[i] != p)
            eqs.block[n++] = eqs.block[i];
    if (!n)
        eqs.block[n++] = (uint8_t)first;
    eqs.nblock = (uint8_t)n;
    eqs.used &= (uint8_t)~(1u << p);
    fm1_irq_on();
    eq.cur = (uint8_t)(eq.cur < n ? eq.cur : n - 1u);
    eq.start = 0;
    eq.part = (uint8_t)first;
    eq.row = 0;
    return 0;
}
static void eq_clear(uint32_t what)                        /* CL_*: the question, answered */
{
    static const char *const MSG[CL_N] = {"Sequence cleared", "Track reset", "Part cleared", "Song cleared",
                                          "Song deleted", "Part deleted", "Perf FX cleared"};
    uint32_t s, t;
    what = what < CL_N ? what : CL_SEQ;
    if (what == CL_PFX) {                                  /* (the ISR clears it) */
        eqx.clear = 1;
    } else if (what == CL_DEL_SONG) {
        uint32_t slot = eqf.slot;
        if (eq_erase_slot(slot)) {
            eq_message("Delete failed");
            return;
        }
        eq_song_fresh(slot);
    } else if (what == CL_DEL_PART) {
        if (eq_part_delete(eq.part)) {
            eq_message("The only part: kept");
            return;
        }
    } else {
        fm1_irq_off();                                     /* (the player reads the steps) */
        for (s = 0; s < EQ_SEQS; s++) {
            uint32_t tr = eq_seqh[s].track, hit = 0;
            if (tr == EQ_FREE)
                continue;
            switch (what) {
            case CL_SEQ: hit = s == eq_slot(); break;
            case CL_TRACK: hit = tr == eq.row; break;
            case CL_PART: hit = s == eqs.pseq[eq.part][tr]; break;
            default: hit = 1;
            }
            if (!hit)
                continue;
            memset(eq_steps[s], 0, sizeof eq_steps[s]);
            eq_seqh[s].swing = 50;
            if (what == CL_TRACK) {
                eq_seqh[s].len = 16;
                eq_seqh[s].sig = EQ_SIG_44;
            }
        }
        eqr.held = 0;
        if (what == CL_TRACK) {                            /* (its steps are empty: no conversion) */
            eqs.instr[eq.row] = eq.row;
            eqs.ivar[eq.row] = 0;
        }
        fm1_irq_on();
        for (t = 0; t < EQ_TRACKS; t++)
            if (what == CL_SONG || (what == CL_TRACK && t == eq.row)) {
                eq_fx_default(t);
                eq_sound(t);                               /* (the preset's envelope again) */
            }
        if (what == CL_TRACK) {
            eq.lane = 0;
            if (eq.tp == TP_CHORD && !eq_mel())
                eq.tp = TP_SEQ;
        }
    }
    eq_message(MSG[what]);
}
static void eq_songs_load(void)                            /* OCT+ on the Songs list: the slot's song (empty: a new one) */
{
    char m[24];
    if (eqf.area[eq.ssel] >= 0) {
        if (eq_load_song(eq.ssel)) {
            eq_message("Load failed");
            return;
        }
        str_cpy(m, "Loaded ", sizeof m);
        eq_cat(m, eqs.name, sizeof m);
    } else {
        eq_song_fresh(eq.ssel);
        str_cpy(m, "New song", sizeof m);
    }
    eq.cur = 0;
    eq.start = 0;
    eq.part = 0;
    eq.row = 0;
    eq_go(EQ_SONG);
    eq_message(m);
}
static void eq_save_btn(uint32_t s)                        /* SAVE: the song into slot s */
{
    char m[24], t[4];
    int rc = eq_save_song(s);
    str_cpy(m, rc ? "Save failed" : "Saved to slot ", sizeof m);
    if (!rc) {
        eq_dec(t, s + 1u);
        eq_cat(m, t, sizeof m);
    }
    eq_message(m);
}
/* REC held: the question, its choices by the screen (none on the lists and the question itself) */
static void eq_clear_open(void)
{
    static const uint8_t O[4][3] = {{CL_DEL_SONG, CL_SONG, CL_PFX}, {CL_PART, CL_DEL_PART}, {CL_SEQ, CL_TRACK},
                                    {CL_PFX}};
    static const uint8_t N[4] = {3, 2, 2, 1}, SEL[4] = {1, 0, 0, 0};   /* (Song: Clear song picked first) */
    uint32_t c;
    switch (eq.scr) {
    case EQ_SONG: case EQ_MIX: c = 0; break;
    case EQ_PART: c = 1; break;
    case EQ_SEQ: c = 2; break;
    case EQ_FX: c = 3; break;
    default: return;
    }
    memcpy(eq.copt, O[c], sizeof eq.copt);
    eq.cn = N[c];
    eq.csel = SEL[c];
    eq.cprev = eq.scr;
    eq_go(EQ_CONFIRM);
}
static void eq_into(void)                                  /* OCT+ */
{
    switch (eq.scr) {
    case EQ_SONGS: eq_songs_load(); break;
    case EQ_PICK: eq_pick_act(); break;
    case EQ_COPY:
        if (!eq.kstep) {
            eq_copy_what();
            break;
        }
        eq_go(EQ_PART);
        if (eq.kact[eq.kasel] == KA_LINK)
            eq_link_do(eq.kitem[eq.ksel < eq.kn ? eq.ksel : 0u]);
        else
            eq_copy_do(eq.kitem[eq.ksel < eq.kn ? eq.ksel : 0u]);
        break;
    case EQ_SONG:
        if (eq_confirm_pend())
            break;
        if (eq.cur == eqs.nblock) {
            eq_pick_open(PK_ADD, PK_ADD);
            break;
        }
        eq.part = eqs.block[eq.cur];
        eq.row = 0;
        eq_go(EQ_PART);
        break;
    case EQ_PART:                                          /* into the track: its Instrument page first */
        eq.cursor = 0;
        eq.lane = 0;
        eq.tp = TP_INST;
        eq.edit = 0;
        eq_go(EQ_SEQ);
        break;
    case EQ_SEQ:                                           /* the Sequence page: down from the row of 16 to a step */
        if (eq.tp == TP_SEQ && !eq.edit) {
            uint32_t pg = eq.cursor / 16u * 16u, len = eq_h()->len, i;
            for (i = pg; i < len && !eq_on_at(eq_q(), i); i++)   /* on the row's first note (drums: hit on the lane) */
                ;
            eq.cursor = (uint8_t)(i < len ? i : pg);
            eq.edit = 1;
        } else if (eq.tp == TP_CHORD && !eq.edit && eq_on_at(eq_q(), eq.cursor)) {   /* the step's chord as Custom */
            eq_step_t *s = &eq_q()[eq.cursor];
            if (s->m.chord != EQC_CUSTOM) {
                eq_civ_seed(s, s->m.chord, eq.part, eq.row);
                s->m.chord = (uint8_t)EQC_CUSTOM;
            }
            eq.edit = 1;
            eq_hear(s);
        }
        break;
    case EQ_CONFIRM: {                                     /* (a deleted part: the Song screen) */
        uint32_t what = eq.copt[eq.csel < eq.cn ? eq.csel : 0u];
        eq_go(what == CL_DEL_PART ? EQ_SONG : eq.cprev);
        eq_clear(what);
        eq.edit = 0;
        eq.cursor = 0;
        break;
    }
    }
}
static void eq_back(void)                                  /* OCT- */
{
    switch (eq.scr) {
    case EQ_PICK:
        if (eq.pmode == PK_NEW)                            /* New part: back to the list it came from */
            eq_pick_open(eq.pret, eq.pret);
        else
            eq_go(EQ_SONG);
        break;
    case EQ_SEQ:                                           /* a step: back up to its row of 16; else to the Part */
        if (eq.edit) {                                     /* (the Chord page keeps its step) */
            eq.edit = 0;
            if (!EQ_STEPPG(eq.tp))
                eq.cursor = (uint8_t)(eq.cursor / 16u * 16u);
        } else {
            eq_go(EQ_PART);
        }
        break;
    case EQ_PART: eq_go(EQ_SONG); break;
    case EQ_FX: eq_go(eq.fxprev); break;
    case EQ_CONFIRM: eq_go(eq.cprev); break;
    case EQ_SONGS: eq_go(eq.sprev); break;
    case EQ_COPY:                                          /* (from the part: back to what) */
        if (eq.kstep) eq.kstep = 0;
        else eq_go(EQ_PART);
        break;
    default: eq.pend = 0;
    }
}
static void eq_edit_btn(void)                              /* EDIT: on the Song screen, the block's part */
{
    if (eq.scr == EQ_SONG && eq.cur < eqs.nblock)
        eq_pick_open(PK_CHANGE, PK_CHANGE);
}
static void eq_key(uint32_t k, uint32_t now)               /* white key k (0..15) pressed */
{
    eq_seqh_t *h;
    eq_step_t *q;
    uint32_t i;
    if (eq.sel) {                                          /* SCL held: keys 1-4 mute tracks */
        if (k < EQ_TRACKS)
            eqs.muted ^= (uint8_t)(1u << k);
        return;
    }
    if (eq.scr == EQ_MIX) {                                /* keys 1-5: the channels */
        eq_mpick(k, now);
        return;
    }
    if (eq.scr == EQ_SEQ && EQ_STEPPG(eq.tp)) {           /* Chord, Feel, Rolls: a key picks the step */
        i = eq.cursor / 16u * 16u + k;
        if (i < eq_h()->len && i != eq.cursor) {
            eq.cursor = (uint8_t)i;
            eq.edit = 0;                                   /* (out of a custom chord) */
        }
        return;
    }
    if (eq.scr != EQ_SEQ || eq.tp != TP_SEQ)
        return;
    h = eq_h();
    q = eq_q();
    i = eq.cursor / 16u * 16u + k;
    if (i >= h->len)
        return;
    if (eq_mel()) {
        eq_step_t *s = &q[i];
        if (eq.tap_key == (int8_t)k && now - eq.tap_t < EQ_MS(320u)) {
            s->m.note = EQ_TIE;                            /* a double tap: a tie */
            eq.tap_key = -1;
        } else {
            if (s->m.note) {
                memset(s, 0, sizeof *s);
            } else {
                s->m.note = 60;                            /* new notes start at middle C */
                s->m.lv = 2;
                s->m.rt = EQ_RT_DEF;
                eq_audition(eq.row, 60u, EQ_VEL[2]);
            }
            eq.tap_key = (int8_t)k;
            eq.tap_t = now;
        }
        if (eq.edit)
            eq.cursor = (uint8_t)i;
    } else {                                               /* a hit on, at its lane's own pitch; or off */
        uint16_t *l = &q[i].lane[eq.lane];
        *l = EQ_LV(*l) ? 0u : EQ_HIT(2u, 0u, EQ_RT_DEF);
        if (EQ_LV(*l))
            eq_audition(eq.row, EQ_LANE_NOTE[eqs.instr[eq.row]][eq.lane], EQ_VEL[2]);
        if (eq.edit)
            eq.cursor = (uint8_t)i;
    }
}

static int eq_btn(uint32_t pressed, uint32_t b) { return (pressed >> panel.btn[b]) & 1u; }
static int eq_down(uint32_t b) { return (fm1_in.buttons >> panel.btn[b]) & 1u; }

/* PLAY: a tap plays the song once from where S put it (the Sequence page: its part, on a loop, from its start); a
 * tap while playing stops. A second tap within 350 ms plays the song on a loop (it never stops it) */
static void eq_play_tap(uint32_t now)
{
    uint32_t total = eq_song_ticks();
    int dbl = eq.play_t && now - eq.play_t < EQ_MS(350u);
    int seq = eq.scr == EQ_SEQ || (eq.scr == EQ_FX && eq.fxprev == EQ_SEQ);   /* (the part on its own) */
    eq.play_t = dbl ? 0u : now | 1u;
    if (dbl && !seq) {
        if (!eqp.run)
            eq_play_start(0, 0, total ? eq.start % total : 0u, 1);
        eqp.loop = 1;
        return;
    }
    if (eqp.run) {
        eq_play_stop();
        if (!eqp.solo && total)
            eq.start = eqp.tick % total;                   /* Play again goes on from here */
    } else if (seq) {
        if (eq.rarm && eq.scr == EQ_SEQ)
            eqr.cin_next = (uint8_t)eq_spb();              /* recording: a bar's count-in */
        eq_play_start(1, eq.part, 0u, 0);
    } else {
        eq_play_start(0, 0, total ? eq.start % total : 0u, 0);
    }
}

/* MENU > MIDI > CLOCK (menu_items.c eq_clock_src): INT, or follow MIDI clock from USB or TRS. Felucca follows it
 * (midi_clock.c: the tempo from the pulses, Start / Continue / Stop); eq_play.c steps on it. Each frame: the setting
 * into song.g (Felucca's project value, which a song or project load would change), what an external Start or
 * Continue plays (as a PLAY tap would: the Sequence page its part on a loop, else the song, Start from the top and
 * Continue from where it stopped, on a loop: the clock decides when it ends), the place an external Stop left */
static void eq_clock_ui(void)
{
    uint32_t total = eq_song_ticks();
    int seq = eq.scr == EQ_SEQ || (eq.scr == EQ_FX && eq.fxprev == EQ_SEQ);
    if ((uint32_t)song.g[G_CLOCK] != eq_clock_src()) {
        song.g[G_CLOCK] = (int16_t)eq_clock_src();
        eq.dirty = 1;
    }
    if (eqp.xstop) {
        eqp.xstop = 0;
        if (!eqp.solo && total)
            eq.start = eqp.tick % total;                   /* (Continue, or PLAY, goes on from here) */
        eq.dirty = 1;
    }
    eqp.xpart = eq.part;
    eqp.xfrom = total ? eq.start % total : 0u;
    eqp.xsolo = (uint8_t)seq;
    if (clock_lost) {                                      /* PLAY, or a Start, and then no clock for 0.5 s */
        eq_message(clock_lost == 1u ? "No clock (USB)" : "No clock (TRS)");
        clock_lost = 0;
    }
}

static void eq_init(void)
{
    uint32_t t;
    eq_song_new();
    for (t = 0; t < EQ_TRACKS; t++) {
        trk[t].p[P_MUTE] = 0;                              /* (Felucca's last session may have muted one) */
        eq_sound(t);
    }
    memset(&eq, 0, sizeof eq);
    eq_keys_update();
    eq.tap_key = -1;
    eq.msel = 1;                                           /* the Mixer: track 1 */
    eqx_init();
    eq_mix_apply();
    eq_load_last();                                        /* the song saved last (eq_save.c) */
    eq.ready = 1;
    eq.dirty = 1;
}

/* REC armed on the Sequence page: the keys play the track (melodic: their own pitch, F3 .. G5; drums: white keys 1-6
 * its lanes) and, playing, record (eq_play.c). Each frame: the keys pressed and let go since, to the audio */
static void eq_live_keys(void)
{
    uint32_t act = eq.scr == EQ_SEQ && eq.tp == TP_SEQ && eq.rarm && !eq.sel;
    uint32_t live = act ? fm1_in.notes & 0x7FFFFFFu : 0u, d = live ^ eq.lprev, b;
    eqr.rec_t = (uint8_t)(act ? eq.row + 1u : 0u);
    if (!eq.lprev)
        eq.lt = eq.row;
    for (b = 0; d && b < 27u; b++) {
        uint32_t t = eq.lt, in = eqs.instr[t], note, lane = 0xFFu, k, e;
        if (!((d >> b) & 1u))
            continue;
        if (eq_inst_melodic(in)) {
            note = 53u + b;
        } else {
            for (k = 0; k < EQ_NLANE && EQ_WHITE[k] != b; k++)
                ;
            if (k >= EQ_INST[in].nlane) {
                eq.lprev ^= 1u << b;                       /* (not a lane: nothing to send) */
                continue;
            }
            lane = k;
            note = EQ_LANE_NOTE[in][k];
        }
        if ((uint8_t)(eqr.head - eqr.tail) >= EQ_NLIVE)
            break;
        e = eqr.head % EQ_NLIVE;
        eqr.t[e] = (uint8_t)t;
        eqr.note[e] = (uint8_t)note;
        eqr.lane[e] = (uint8_t)lane;
        eqr.on[e] = (uint8_t)((live >> b) & 1u);
        eqr.head++;                                        /* (after the event: the ISR reads up to it) */
        eq.lprev ^= 1u << b;                               /* (a full queue: the rest next frame) */
    }
}

static void eq_input(void)
{
    uint32_t pressed, notes, now = fm1_ticks(), k, turned = 0;
    static const uint8_t ENC[7] = {EN_K1, EN_K2, EN_K3, EN_K4, EN_PRESET, EN_ALGO, EN_SELECT};
    if (!eq.ready)
        eq_init();
    if (ui.menu || ui.uboot) {                             /* Felucca's menu (or the UBOOT countdown): its own input */
        eq.in_menu = 1;
        eqx.keys &= (uint16_t)(1u << PX_LIFE);             /* (Life stays as it is) */
        ui_input();
        return;
    }
    if (eq.in_menu) {                                      /* the menu just closed: our screen again */
        eq.in_menu = 0;
        eq.dirty = 1;
        eq.home_t0 = eq_down(B_HOME) ? now | 1u : 0u;      /* (the HOME that closed it: no tap of ours) */
        eq.home_lbl = 1;
        fm1_input_edges(0);                                /* (the HOME that closed it is not ours) */
        fm1_input_note_edges();
        return;
    }
    song.grid = 2;                                         /* the keys are ours: none plays a Felucca sound */
    perf_kill = 0;                                         /* Felucca's FX layer: only our Echo throw and Wash, */
    perf_mask = kb_mask = 0;                               /* none of its keys (its menu may have left them set) */
    kb_lock = 0;
    /* Felucca's per-frame housekeeping that does not belong to its screens */
    midi_take();
    midi_pc_poll();
    fm6_poll();
    settings_later_poll();
    usb_serial_apply();

    pressed = fm1_input_edges(0);
    notes = fm1_input_note_edges();
    for (k = 0; k < 7u; k++) {
        int32_t s = panel_enc(ENC[k]);
        if (s && k == 6u && eq.scr == EQ_SEQ && eq_down(B_GLO)) {   /* GLO + S: the track, the same page */
            eq_track_to(s);
            eq.glo_used = 1;
            eq.glo_held = 0;
            eq.dirty = 1;
            turned = 1;
        } else if (s) {
            eq_turn(k + 1u, s);
            eq.dirty = 1;
            turned = 1;
        }
    }
    /* OCT+: on the Song screen it acts when let go, unless ④ moved the block while it was held (OCT+ + ④) */
    if (eq_btn(pressed, B_OCTUP)) {
        if (eq.scr == EQ_SONG) {
            eq.oct_hold = 1;
            eq.oct_used = 0;
        } else {
            eq_into();
        }
        eq.dirty = 1;
    }
    if (eq.oct_hold && !eq_down(B_OCTUP)) {
        eq.oct_hold = 0;
        if (!eq.oct_used && eq.scr == EQ_SONG)
            eq_into();
        eq.dirty = 1;
    }
    if (eq_btn(pressed, B_OCTDN)) { eq_back(); eq.dirty = 1; }
    if (eq_btn(pressed, B_EDIT)) { eq_edit_btn(); eq.dirty = 1; }
    if (eq_btn(pressed, B_PLAY)) { eq_play_tap(now); eq.dirty = 1; }
    if (eq.scr == EQ_SEQ) {                                /* the track's pages: ENV, SEQ, FX jump to theirs */
        if (eq_btn(pressed, B_ENV)) { eq_page_to(TP_INST); eq.dirty = 1; }
        if (eq_btn(pressed, B_SEQ)) { eq_page_to(TP_SEQ); eq.dirty = 1; }
        if (eq_btn(pressed, B_FX)) { eq_page_to(TP_FX1); eq.dirty = 1; pressed &= ~(1u << panel.btn[B_FX]); }
    }
    if (eq_btn(pressed, B_FX)) {                           /* FX: the performance effects, and back */
        if (eq.scr == EQ_FX) {
            eq_go(eq.fxprev);
        } else if (eq.scr != EQ_CONFIRM && eq.scr != EQ_COPY) {
            eq.fxprev = eq.scr;
            eq_go(EQ_FX);
        }
    }
    /* SEQ held 0.6 s on the Part screen: Copy sequence */
    if (eq_down(B_SEQ)) {
        if (!eq.seq_t0) {
            eq.seq_t0 = now | 1u;
        } else if (!eq.seq_long && now - eq.seq_t0 > EQ_MS(600u)) {
            eq.seq_long = 1;
            if (eq.scr == EQ_PART) {
                eq_copy_open();
                eq.dirty = 1;
            }
        }
    } else {
        eq.seq_t0 = 0;
        eq.seq_long = 0;
    }
    /* SAVE: a tap saves the song into its slot (on the Songs list: into the slot picked); held 0.6 s, the Songs list */
    if (eq_down(B_SAVE)) {
        if (!eq.save_t0) {
            eq.save_t0 = now | 1u;
        } else if (!eq.save_long && now - eq.save_t0 > EQ_MS(600u)) {
            eq.save_long = 1;
            if (eq.scr != EQ_SONGS && eq.scr != EQ_CONFIRM) {
                eq.sprev = eq.scr == EQ_PICK ? EQ_SONG : eq.scr;
                eq.ssel = eqf.slot;
                eq_go(EQ_SONGS);
            }
        }
    } else {
        if (eq.save_t0 && !eq.save_long && eq.scr != EQ_CONFIRM) {
            eq_save_btn(eq.scr == EQ_SONGS ? eq.ssel : eqf.slot);
            eq.dirty = 1;
        }
        eq.save_t0 = 0;
        eq.save_long = 0;
    }
    /* REC: a tap arms the recording or not; held 0.6 s, the question: clear it? */
    if (eq_down(B_REC)) {
        if (!eq.rec_t0) {
            eq.rec_t0 = now | 1u;
        } else if (!eq.rec_long && now - eq.rec_t0 > EQ_MS(600u)) {
            eq.rec_long = 1;
            eq_clear_open();
        }
    } else {
        if (eq.rec_t0 && !eq.rec_long) {
            if (eq.scr == EQ_CONFIRM)                      /* (the question: OCT answers) */
                ;
            else if (eq.scr == EQ_SEQ && eq.tp == TP_SEQ)  /* the Sequence page: note recording */
                eq.rarm = (uint8_t)!eq.rarm;
            else
                eqx.arm = (uint8_t)!eqx.arm;
            eq.dirty = 1;
        }
        eq.rec_t0 = 0;
        eq.rec_long = 0;
    }
    {   /* the FX screen: white keys 1-12 and 14-16 (the fills) hold the effects (any other screen: none held); key 13 Life,
         * a tap on and a tap off (latched: it stays on on any screen) */
        uint32_t keys = 0, life = (eqx.keys >> PX_LIFE) & 1u;
        if (eq.scr == EQ_FX) {
            for (k = 0; k < PX_N; k++)
                if (k != PX_LIFE && ((fm1_in.notes >> EQ_WHITE[k]) & 1u)) {
                    keys |= 1u << k;
                    if (!((eqx.keys >> k) & 1u))
                        eqx.last = (uint8_t)k;     /* (pressed now: (1) sets it) */
                }
            k = (fm1_in.notes >> EQ_WHITE[PX_LIFE]) & 1u;
            if (k && !eq.life_k) {
                life ^= 1u;
                eqx.last = PX_LIFE;
            }
            eq.life_k = (uint8_t)k;
        }
        eqx.keys = (uint16_t)(keys | life << PX_LIFE);
    }
    if (eqx.held != eq.xheld) {
        eq.xheld = eqx.held;
        eq.dirty = 1;
    }
    {
        uint8_t a = (uint8_t)(eq.scr == EQ_SEQ && eq.tp == TP_SEQ ? (eq.rarm ? 1u + (eqp.run && eqp.solo && !eqr.cin) : 0u)
                                                                 : eqx.arm ? 1u + (eqp.run && !eqp.solo) : 0u);
        if (a != eq.xarm) {
            eq.xarm = a;
            eq.dirty = 1;
        }
    }
    if (eqp.ended) {                                       /* the end of the song: the next Play from its start */
        eqp.ended = 0;
        eq.start = 0;
        eq.dirty = 1;
    }
    if (eqp.run && (eqp.tick != eq.shown || eqr.cin != eq.cshown)) {
        eq.shown = eqp.tick;
        eq.cshown = eqr.cin;
        eq.dirty = 1;
    }
    if (eq.sel != (uint8_t)eq_down(B_SCL)) {
        eq.sel = (uint8_t)eq_down(B_SCL);
        eq.rs = eq.rs * 1664525u + now;                    /* (the seeds' numbers: from when SCL moved) */
        if (eq.scr == EQ_PICK) {                           /* on a seed: its preview, while held */
            if (eq.sel)
                eq_pv_start();
            else if (eq.pv)
                eq_play_stop();
        }
        eq.dirty = 1;
    }
    eq_live_keys();
    for (k = 0; k < 16u && eq.scr != EQ_FX && !eqr.rec_t; k++)
        if ((notes >> EQ_WHITE[k]) & 1u) {
            eq_key(k, now);
            eq.dirty = 1;
        }
    if (turned || pressed || notes)
        eq_keys_update();                                  /* (the notes may have changed: Auto chords' keys) */
    if (eq.msg_t && !--eq.msg_t)
        eq.dirty = 1;
    eq_clock_ui();

    /* HOME: held, the controls' labels in place of their values; a tap: the Song screen opens the Mixer, any other
     * screen goes back to the Song screen */
    if (eq_down(B_HOME)) {
        if (!eq.home_t0)
            eq.home_t0 = now | 1u;
        else if (!eq.labels && now - eq.home_t0 > EQ_MS(350u)) {
            eq.labels = 1;
            eq.home_lbl = 1;
            eq.dirty = 1;
        }
    } else {
        if (eq.home_t0 && !eq.home_lbl) {
            eq_go(eq.scr == EQ_SONG ? EQ_MIX : EQ_SONG);
        }
        eq.home_t0 = 0;
        eq.home_lbl = 0;
        if (eq.labels) {
            eq.labels = 0;
            eq.dirty = 1;
        }
    }
    if (eq.scr == EQ_MIX && eqp.run && fm1_ms - eq.meter_t >= 50u) {   /* the meters, 20 times a second */
        eq.meter_t = fm1_ms;
        eq.dirty = 1;
    }
    /* GLO pressed and let go: Felucca's menu (its settings: MIDI, USB, display, calibration, About); not when S
     * turned while it was held (GLO + S: the track) */
    if (eq_down(B_GLO)) {
        if (!eq.glo_t0)
            eq.glo_t0 = now | 1u;
        eq.glo_held = !eq.glo_used;
    } else {
        eq.glo_t0 = 0;
        eq.glo_used = 0;
        if (eq.glo_held) {
            eq.glo_held = 0;
            ui.menu = 1;
            ui.confirm = 0;
            name_close();
            ui.force = 1;
            eq.in_menu = 1;
        }
    }
}

/* the white keys' lights: SCL held, the tracks playing (1-4); on the Sequence page, the steps of the row shown */
static void eq_leds(void)
{
    static uint8_t ready;
    uint8_t nl[FM1_NCOL] = {0}, nd[FM1_NCOL] = {0};
    uint32_t k, c;
    if (ui.menu || ui.uboot) {
        ui_leds();
        return;
    }
    if (fm1_led_anim_on())                                 /* the power-on sweep has them */
        return;
    if (!ready) {
        led_pos_init();
        ready = 1;
    }
    if (eq.sel) {
        for (k = 0; k < EQ_TRACKS; k++)
            led_put(nl, 14u + EQ_WHITE[k], !((eqs.muted >> k) & 1u));
    } else if (eq.scr == EQ_FX) {                          /* the effects at work */
        for (k = 0; k < PX_N; k++)
            led_put(nl, 14u + EQ_WHITE[k], (eqx.held >> k) & 1u);
    } else if (eq.scr == EQ_MIX) {                         /* the channels selected */
        for (k = 0; k < 5u; k++)
            led_put(nl, 14u + EQ_WHITE[k], (eq_mchans() >> k) & 1u);
    } else if (eq.scr == EQ_SEQ && (eq.tp == TP_SEQ || EQ_STEPPG(eq.tp))) {
        const eq_step_t *q = eq_q();
        uint32_t base = eq.cursor / 16u * 16u, len = eq_h()->len, mel = (uint32_t)eq_mel();
        for (k = 0; k < 16u && base + k < len; k++)
            led_put(nl, 14u + EQ_WHITE[k], mel ? q[base + k].m.note != 0 : EQ_LV(q[base + k].lane[eq.lane]) != 0);
    }
    if (settings_leds == LEDS_DIM || settings_leds == LEDS_DIM_LO) {   /* MENU > LEDS: DIM LO / HI the buttons and keys
                                                                         * glow; TEXT LO / HI the buttons only */
        for (k = 0; k < NB; k++)
            led_put(nd, panel.btn[k], 1);
        for (k = 0; k < 27u && !leds_text(); k++)
            led_put(nd, 14u + k, 1);
    }
    fm1_led_dim_level(settings_leds == LEDS_DIM_LO);
    for (c = 0; c < FM1_NCOL; c++) {                       /* (a byte a column: no dark gap for the scan to catch) */
        fm1_led[c] = nl[c];
        fm1_led_dim[c] = (uint8_t)(nd[c] & ~nl[c]);
        fm1_led_breath[c] = 0;
        fm1_led_mid[c] = 0;
    }
}

/* --------------------------------------------------------------- drawing --- */
static uint16_t eq_under = EQ_BG;                          /* what lies under the next text */
#define EQ_INACTIVE ((const char *)1)                      /* a corner's value: the control does nothing here */

static void eq_text(int32_t x, int32_t y, const aafont_t *f, const char *s, uint16_t c, int align)
{                                                          /* align: 0 left, 1 centre, 2 right (by the advance) */
    int32_t w = align ? text_w(f, s) : 0;
    y -= f->asc / 10;                                      /* (Inter Tight sits a tenth of its size lower than the
                                                            * prototype's Inter set by the browser) */
    cv_text_on(align == 2 ? x - w : align == 1 ? x - w / 2 : x, y, f, s, c, eq_under);
}
/* a rounded outline: lw px inside the box, filled with in */
static void eq_frame(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, int32_t lw, uint16_t c, uint16_t in,
                     uint16_t under)
{
    cv_rrect(x, y, w, h, -r, c, under);
    cv_rrect(x + lw, y + lw, w - 2 * lw, h - 2 * lw, -(r > lw ? r - lw : 1), in, c);
}
static void eq_badge_c(int32_t x, int32_t y, const char *n, uint16_t c)   /* an encoder's badge: a disc, its name */
{
    cv_rrect(x, y, 15, 15, -7, c, EQ_BG);
    cv_text_in(x, y, 15, &AF_EQD, n, EQ_DARK, c);         /* (the prototype: the line top at the disc's) */
}
static void eq_badge(int32_t x, int32_t y, const char *n) { eq_badge_c(x, y, n, EQ_W); }
static const char *eq_label(char k)                        /* the control's label while HOME is held, 0 none */
{
    switch (eq.scr) {
    case EQ_PICK:
        return k == '4' ? "Choose" : 0;
    case EQ_COPY:
        return k == '4' ? (eq.kstep ? "To part" : "Choose") : 0;
    case EQ_PART:
        return k == '3' ? "Bars" : k == '4' ? "Track" : 0;
    case EQ_FX:
        return k == '4' ? "Setting" : 0;
    case EQ_CONFIRM:
        return (k == 'S' || k == '4') && eq.cn > 1u ? "What" : 0;
    case EQ_SONGS:
        return k == 'S' ? "Slot" : 0;
    case EQ_MIX: {
        static const char *const L[MP_N][4] = {{0, 0, "Pan", "Level"}, {"Type", "Size", "HF damp", "Mix"},
                                               {"Type", "Time", "Feedback", "Mix"}, {0, 0, 0, "Amount"},
                                               {"Low gain", "Mid gain", "Mid freq", "High gain"}};
        switch (k) {
        case '1': case '2': case '3': case '4': return L[eq.mtp][k - '1'];
        case 'S': return "Page";
        case 'K': return "Keys 1-5";
        }
        return 0;
    }
    case EQ_SEQ:
        if (k >= '1' && k <= '4' && eq.tp >= TP_FX1)
            return EQ_TFL[eqs.tfx[eq.row][eq.tp - TP_FX1] % TFX_N][k - '1'];
        if (k == 'P' && eq.tp >= TP_FX1)
            return "Effect";
        if (k >= '1' && k <= '4' && eq.tp == TP_CHORD && eq.edit) {
            static const char *const N[4] = {"Note 2", "Note 3", "Note 4", "Note 5"};
            return N[k - '1'];
        }
        if (k >= '1' && k <= '4' && eq.tp != TP_SEQ) {
            static const char *const L[TP_FX1][4] = {
                {"Attack", "Decay", "Release", "Sustain"}, {0, 0, 0, 0}, {"Key", "Note", "Chord", "Step"},
                {"Swing", "Lane", "Accent", "Step"}, {"Time", "Lane", "Roll", "Step"}};
            return L[eq.tp][k - '1'];
        }
        switch (k) {
        case '1': return eq.edit ? 0 : "Time sig";
        case '2': return eq.edit ? (eq_mel() ? 0 : "Lane") : "Length";
        case '3': return eq.edit ? "Pitch" : "Lane";
        case '4': return eq.edit ? "Step" : "Step block";
        case 'P': return eq.tp == TP_INST ? "Instrument" : 0;
        case 'A': return eq.tp == TP_INST ? "Variation" : 0;
        case 'S': return "Page";
        }
        return 0;
    }
    switch (k) {
    case '1': return "BPM";
    case '2': return "Time sig";
    case '3': return eq.cur < eqs.nblock ? "Part" : 0;
    case '4': return eq.oct_hold ? "Move block" : "Block";
    case 'S': return "Jog";
    }
    return 0;
}
/* a value, or its control's label while HOME is held ("Inactive" in grey for a control that does nothing here) */
static void eq_lt(char k, const char *v, int32_t x, int32_t y, int align)
{
    const char *l = eq.labels ? eq_label(k) : 0;
    if (v == EQ_INACTIVE)
        eq_text(x, y, &AF_EQB, "Inactive", EQ_INACT, align);
    else if (l)
        eq_text(x, y + 2, &AF_EQK, l, EQ_TEAL, align);
    else
        eq_text(x, y, &AF_EQB, v, EQ_W, align);
}
/* the four encoders' values in the corners (0: none) */
/* dim: bit 0 ①, bit 1 ②: a value shown that its encoder does not change (a grey badge) */
static void eq_corners_d(uint32_t dim, const char *v1, const char *v2, const char *v3, const char *v4)
{
    if (v1) { eq_badge_c(11, 194, "1", v1 == EQ_INACTIVE || (dim & 1u) ? EQ_INACT : EQ_W); eq_lt('1', v1, 30, 191, 0); }
    if (v2) { eq_lt('2', v2, 213, 191, 2); eq_badge_c(217, 194, "2", v2 == EQ_INACTIVE || (dim & 2u) ? EQ_INACT : EQ_W); }
    if (v3) { eq_badge(10, 217, "3"); eq_lt('3', v3, 29, 214, 0); }
    if (v4) { eq_lt('4', v4, 213, 212, 2); eq_badge(218, 215, "4"); }
}
static void eq_corners(const char *v1, const char *v2, const char *v3, const char *v4)
{
    eq_corners_d(0, v1, v2, v3, v4);
}
static void eq_bar(void) { cv_rect(0, 0, 240, 10, EQ_TEAL); }
static void eq_title(const char *s)                        /* the screen's title, or a message in its place */
{
    eq_text(10, 31, &AF_EQT, eq.msg_t ? eq.msg : s, eq.msg_t ? EQ_TEAL : EQ_W, 0);
}
/* .. in w px at most (a message too wide in the body face) */
static void eq_title_w(const char *s, int32_t w)
{
    const char *v = eq.msg_t ? eq.msg : s;
    int big = (int32_t)text_w(&AF_EQT, v) <= w;
    eq_text(10, big ? 31 : 34, big ? &AF_EQT : &AF_EQB, v, eq.msg_t ? EQ_TEAL : EQ_W, 0);
}

static void eq_mmss(char *b, uint32_t s)
{
    uint32_t n;
    eq_dec(b, s / 60u);
    for (n = 0; b[n]; n++)
        ;
    b[n++] = ':';
    b[n++] = (char)('0' + s % 60u / 10u);
    b[n++] = (char)('0' + s % 10u);
    b[n] = 0;
}

/* a small loop: a ring with an arrow head, 13 x 13 */
static void eq_loop_mark(int32_t x, int32_t y)
{
    eq_frame(x, y + 2, 13, 11, 5, 2, EQ_W, EQ_BG, EQ_BG);
    cv_rect(x + 8, y, 5, 5, EQ_BG);                        /* a gap at the top right, */
    cv_rect(x + 7, y, 2, 6, EQ_W);                         /* and the arrow's head */
    cv_rect(x + 9, y + 2, 2, 4, EQ_W);
    cv_rect(x + 11, y + 4, 1, 2, EQ_W);
}

static void eq_draw_song(void)
{
    char b[32], t[8];
    uint32_t n = eqs.nblock, i, total = eq_song_ticks(), lr = 0, rows, top, sel_r, pb, pos;
    int32_t lx = 14, xs[EQ_BLOCKS + 1], rs[EQ_BLOCKS + 1], ws[EQ_BLOCKS + 1];

    eq_title(eqs.name);
    eq_lt('S', "FF/Rew", 208, 16, 2);
    eq_badge(212, 19, "S");
    eq_badge(13, 193, "1");
    eq_dec(b, eq_bpm());
    if (song.g[G_CLOCK])                                   /* following MIDI clock: where from */
        eq_cat(b, song.g[G_CLOCK] == 1 ? " USB" : " TRS", sizeof b);
    eq_lt('1', b, 34, 190, 0);
    eq_lt('2', EQ_SIGS[eqs.sig], 210, 190, 2);
    eq_badge(214, 193, "2");
    pos = eqp.run && !eqp.solo ? eqp.tick : eq.start;
    eq_mmss(b, pos * 15u / eq_bpm());                      /* seconds: steps x 15 / BPM (four steps a beat) */
    eq_cat(b, "/", sizeof b);
    eq_mmss(t, total * 15u / eq_bpm());
    eq_cat(b, t, sizeof b);
    eq_text(227, 35, &AF_EQB, b, EQ_W, 2);
    if (eqp.run && eqp.loop && !eqp.solo)                  /* the loop mark left of the time */
        eq_loop_mark(227 - (int32_t)text_w(&AF_EQB, b) - 18, 36);

    /* the blocks: 8 px a bar (a 4-bar block is a 32 px square), wrapping onto the next row; then the + */
    for (i = 0; i <= n; i++) {
        int32_t w = i == n ? 32 : 8 * (int32_t)eqs.bars[eqs.block[i]];
        if (lx + w > 226 && lx > 14) {
            lx = 14;
            lr++;
        }
        xs[i] = lx;
        rs[i] = (int32_t)lr;
        ws[i] = w;
        lx += w + 4;
    }
    rows = lr + 1u;
    pb = pos > 0u || (eqp.run && !eqp.solo) ? eq_block_at(pos) : 0xFFu;
    sel_r = (uint32_t)rs[eq.cur];
    top = sel_r > 0u ? sel_r - 1u : 0u;                    /* the view follows the selected block */
    if (top > (rows > 3u ? rows - 3u : 0u))
        top = rows > 3u ? rows - 3u : 0u;
    for (i = 0; i <= n; i++) {
        int32_t x = xs[i], w = ws[i], y;
        if ((uint32_t)rs[i] < top || (uint32_t)rs[i] >= top + 3u)
            continue;
        y = 71 + 36 * (rs[i] - (int32_t)top);
        if (i == n) {
            eq_frame(x, y, 32, 32, 2, i == eq.cur ? 2 : 1, EQ_W, EQ_BG, EQ_BG);
            eq_text(x + 16, y + 3, &AF_EQP, "+", EQ_W, 1);
        } else {
            uint16_t pc = EQ_PC[eqs.block[i]];
            char l[2] = {(char)('A' + eqs.block[i]), 0};
            if (i == eq.cur && eq.pend)
                l[0] = eq.pend == 1 ? '+' : '-';
            if (i == eq.cur)
                eq_frame(x, y, w, 32, 2, 2, EQ_W, pc, EQ_BG);
            else
                cv_rrect(x, y, w, 32, -2, pc, EQ_BG);
            if (w >= 14) {
                eq_under = pc;
                eq_text(x + w / 2, y + 3, &AF_EQP, l, EQ_DARK, 1);
                eq_under = EQ_BG;
            }
        }
        if (i == pb) {
            int32_t m = w / 4 < 4 ? w / 4 : 4;
            cv_rect(x + m, y + 33, w - 2 * m, 3, EQ_W);
        }
    }

    if (eq.cur < n) {                                      /* ③ the block's part, ④ the block */
        if (eq.pend == 1) str_cpy(b, "New part", sizeof b);
        else if (eq.pend == 2) str_cpy(b, "Remove block", sizeof b);
        else { str_cpy(b, "Part A", sizeof b); b[5] = (char)('A' + eqs.block[eq.cur]); }
        eq_badge(13, 215, "3");
        eq_lt('3', b, 34, 212, 0);
        str_cpy(b, "Block ", sizeof b);
        eq_dec(t, eq.cur + 1u);
        eq_cat(b, t, sizeof b);
        eq_cat(b, "/", sizeof b);
        eq_dec(t, n);
        eq_cat(b, t, sizeof b);
        eq_lt('4', b, 210, 212, 2);
    } else {
        eq_lt('4', "Add block", 210, 212, 2);
    }
    eq_badge(214, 215, "4");
}

static void eq_draw_pick(void)
{
    static const char *const TITLE[3] = {"Add block", "Change part", "New part"};
    static const int16_t Y[4] = {76, 113, 147, 181};
    char b[16];
    uint32_t k, top = eq.psel > 3u ? eq.psel - 3u : 0u;
    if (eq.pn > 4u && top > eq.pn - 4u)
        top = eq.pn - 4u;
    eq_bar();
    eq_title(TITLE[eq.pmode]);
    for (k = 0; k < 4u && top + k < eq.pn; k++) {
        eq_item_label(eq.pitem[top + k], b);
        if (top + k == eq.psel)
            eq_frame(6, Y[k] - 7, 223, 33, 3, 2, EQ_W, EQ_BG, EQ_BG);
        eq_text(15, Y[k], &AF_EQB, b, EQ_W, 0);
    }
    eq_item_label(eq.pitem[eq.psel], b);                   /* ④ the item */
    eq_lt('4', b, 213, 212, 2);
    eq_badge(218, 215, "4");
    if (IT_IS_SEED(eq.pitem[eq.psel]))                     /* a seed: how to hear it */
        eq_text(10, 214, &AF_EQB, eq.pv && eqp.run ? "Playing" : "Hold SCL", EQ_INACT, 0);
    if (eq.pv && eqp.run) {                                /* a seed's preview: where it is in its 4 bars */
        uint32_t n = eq_ptk(eq.pv - 1u);
        cv_rect(0, 10, (int32_t)(240u * (eqp.tick % (n ? n : 1u)) / (n ? n : 1u)), 2, EQ_W);
    }
}

/* x the times a sequence plays in one block of its part ("x1", "x1.5", "x0.33": cut off when not whole) */
static void eq_times(char *b, uint32_t part_steps, uint32_t len)
{
    uint32_t h = (part_steps * 100u + len / 2u) / len, n;
    char t[8];
    b[0] = (char)0xD7;                                     /* x */
    b[1] = 0;
    eq_dec(t, h / 100u);
    eq_cat(b, t, 12);
    if (h % 100u) {
        n = 0;
        while (b[n]) n++;
        b[n++] = '.';
        b[n++] = (char)('0' + h % 100u / 10u);
        if (h % 10u) b[n++] = (char)('0' + h % 10u);
        b[n] = 0;
    }
}

static void eq_link_icon(int32_t x, int32_t y, uint16_t c)    /* two links of a chain, 16 x 7 from x, y */
{
    cv_frame(x, y, 10, 7, c);
    cv_frame(x + 6, y, 10, 7, c);
    cv_frame(x + 1, y + 1, 8, 5, c);                       /* (2 px thick) */
    cv_frame(x + 7, y + 1, 8, 5, c);
}
static void eq_draw_part(void)
{
    char b[24], t[8];
    uint32_t r;
    eq_bar();
    str_cpy(b, "Part A", sizeof b);
    b[5] = (char)('A' + eq.part);
    eq_title(b);
    for (r = 0; r < EQ_TRACKS; r++) {
        int32_t y = 76 + 35 * (int32_t)r;
        const eq_seqh_t *h = &eq_seqh[eqs.pseq[eq.part][r]];
        uint16_t c = (eqs.muted >> r) & 1u ? EQ_MUTED : EQ_W;
        if (r == eq.row)
            eq_frame(6, y - 7, 223, 33, 3, 2, EQ_W, EQ_BG, EQ_BG);
        eq_dec(b, r + 1u);
        eq_cat(b, " ", sizeof b);
        eq_cat(b, EQ_INST[eqs.instr[r]].name, sizeof b);
        eq_text(15, y, &AF_EQB, b, c, 0);
        if (eq_links(eq.part, r)) {                        /* linked: another part plays this sequence */
            int32_t lx = 15 + (int32_t)text_w(&AF_EQB, b) + 5;
            eq_link_icon(lx < 108 ? lx : 108, y + 5, c);   /* (after "4 Percussion" too, short of the signature) */
        }
        eq_text(127, y, &AF_EQB, EQ_SIGS[h->sig], c, 0);
        eq_dec(t, h->len);
        eq_text(183, y, &AF_EQB, t, c, 2);
        eq_times(b, eq_ptk(eq.part), h->len);
        eq_text(220, y + 2, &AF_EQK, b, (eqs.muted >> r) & 1u ? c : EQ_GREY, 2);
    }
    eq_badge(11, 215, "3");                                /* ③ the part's length, ④ the track */
    eq_dec(b, eqs.bars[eq.part]);
    eq_cat(b, eqs.bars[eq.part] == 1u ? " bar" : " bars", sizeof b);
    eq_lt('3', b, 32, 212, 0);
    str_cpy(b, "Track ", sizeof b);
    eq_dec(t, eq.row + 1u);
    eq_cat(b, t, sizeof b);
    eq_lt('4', b, 213, 212, 2);
    eq_badge(218, 215, "4");
}

/* a roll's mark on a step (the prototype's): lines in quarter pixels across, 22nds of 15 px down */
static const int8_t EQ_RMARK[][5] = {
    {1, 14, 7, 14, 15}, {1, 24, 7, 24, 15}, {1, 34, 7, 34, 15},
    {2, 10, 8, 38, 8}, {2, 10, 11, 38, 11}, {2, 10, 14, 38, 14},
    {3, 16, 12, 16, 15}, {3, 32, 6, 32, 15},
    {4, 12, 12, 12, 15}, {4, 22, 12, 22, 15}, {4, 34, 6, 34, 15},
    {5, 8, 8, 15, 14}, {5, 15, 14, 22, 8}, {5, 22, 8, 29, 14}, {5, 29, 14, 36, 8},
    {6, 12, 6, 12, 16}, {6, 24, 9, 24, 16}, {6, 36, 12, 36, 16},
    {7, 12, 12, 12, 16}, {7, 24, 9, 24, 16}, {7, 36, 6, 36, 16},
    {8, 12, 15, 36, 7}};
static void eq_roll_mark(int32_t x, int32_t y, uint32_t roll)
{
    uint32_t k;
    for (k = 0; k < sizeof EQ_RMARK / sizeof EQ_RMARK[0]; k++)
        if ((uint32_t)EQ_RMARK[k][0] == roll)
            cv_line(x + EQ_RMARK[k][1] / 4, y + EQ_RMARK[k][2] * 15 / 22, x + EQ_RMARK[k][3] / 4,
                    y + EQ_RMARK[k][4] * 15 / 22, EQ_DARK);
}
/* an envelope time as the prototype shows it: "12 ms", "1.4 s" */
static void eq_env_ms(char *b, uint32_t v)
{
    uint32_t m10 = TIME_MS_X10[v & 127u], d;
    char t[4];
    if (m10 < 9995u) {
        eq_dec(b, (m10 + 5u) / 10u);
        eq_cat(b, " ms", 12);
        return;
    }
    d = (m10 + 500u) / 1000u;                              /* tenths of a second */
    eq_dec(b, d / 10u);
    t[0] = '.';
    t[1] = (char)('0' + d % 10u);
    t[2] = 0;
    eq_cat(b, t, 12);
    eq_cat(b, " s", 12);
}

static void eq_pct(char *b, const char *pre, int32_t v, const char *post);
static void eq_draw_seq(void)
{
    char b[24], t[8], v4[16];
    const eq_seqh_t *h = eq_h();
    const eq_step_t *q = eq_q();
    const eq_inst_t *in = &EQ_INST[eqs.instr[eq.row]];
    uint32_t mel = (uint32_t)eq_mel(), len = h->len, cur_row = eq.cursor / 16u, r, j, i;
    uint8_t held[EQ_STEPS] = {0};
    int stp = EQ_STEPPG(eq.tp), ed = eq.edit || stp;
    uint32_t ph = 0xFFu;                                   /* the step playing, in teal */
    if (eqp.run && !eqr.cin) {
        uint32_t local, p = eq_play_where(eqp.tick, &local);
        if (p == eq.part)
            ph = local % len;
    }

    eq_bar();
    if (eqp.run && eqr.cin) {                              /* the count-in: the beats to go, in the title's place */
        uint32_t beat = 16u / EQ_SIG_D[eqs.sig];
        eq_dec(t, (eqr.cin + beat - 1u) / beat);
        str_cpy(b, "Count-in ", sizeof b);
        eq_cat(b, t, sizeof b);
        eq_text(10, 31, &AF_EQT, b, EQ_REC, 0);
    } else {
        str_cpy(b, "Track ", sizeof b);
        eq_dec(t, eq.row + 1u);
        eq_cat(b, t, sizeof b);
        eq_title_w(b, 188 - (int32_t)text_w(&AF_EQB, EQ_TPN[eq.tp]));
        if (!eq.msg_t && eq_links(eq.part, eq.row))        /* linked: edits here change the other parts too */
            eq_link_icon(10 + (int32_t)text_w(&AF_EQT, b) + 8, 39, EQ_W);
    }
    eq_lt('S', EQ_TPN[eq.tp], 208, 33, 2);                /* S the page, top right */
    eq_badge(212, 36, "S");

    if (eq.tp >= TP_FX1) {                                 /* an FX page: P its effect; its settings */
        uint32_t sl = eq.tp - TP_FX1, ty = eqs.tfx[eq.row][sl] % TFX_N;
        const int8_t *p = eqs.tfp[eq.row][sl][ty];
        const char *on = p[EQ_TFX_ON] ? "On" : "Off";
        char e[3][24];
        eq_badge(15, 66, "P");
        eq_lt('P', EQ_TFXN[ty], 35, 64, 0);
        eq_pct(e[2], "Amount ", p[2], ty == TFX_DRIVE ? "" : "%");
        switch (ty) {
        case TFX_TREM: eq_corners(EQ_TSH[p[0] & 3], EQ_TRS[(uint32_t)p[1] % 9u], e[2], on); break;
        case TFX_DRIVE: eq_corners(0, 0, e[2], on); break;
        default:
            eq_pct(e[0], ty == TFX_PHASER ? "Feedback " : "Depth ", p[0], "%");
            eq_corners(e[0], EQ_RATEN[(uint32_t)p[1] % 9u], e[2], on);
        }
        return;
    }
    if (eq.tp == TP_INST) {                                /* P instrument, A variation; ① attack ② decay ③ release
                                                            * ④ sustain */
        char e[4][16];
        const int16_t *p = trk[eq.row].p;
        eq_badge(15, 66, "P");
        eq_lt('P', in->name, 35, 64, 0);
        eq_lt('A', in->var[eqs.ivar[eq.row]], 202, 64, 2);
        eq_badge(208, 66, "A");
        eq_env_ms(e[0], (uint32_t)p[P_ATK]);
        eq_env_ms(e[1], (uint32_t)p[P_DEC]);
        eq_env_ms(e[2], (uint32_t)p[P_REL]);
        eq_dec(e[3], (uint32_t)p[P_SUS] * 100u / 127u);
        eq_cat(e[3], "%", sizeof e[3]);
        eq_corners(e[0], e[1], e[2], e[3]);
        return;
    }

    if (mel)                                               /* the steps a note holds through */
        for (i = 0; i < len; i++)
            if (q[i].m.note > EQ_TIE) {
                uint32_t n = eq_hold_len(q, i, len), k;
                for (k = 1; k < n; k++)
                    held[i + k] = 1;
            }
    /* all 64 steps on screen: 4 rows of 16, 16 px tall on a 22 px pitch. ④ picks the row the white keys play */
    for (r = 0; r < 4u && r * 16u < len; r++) {
        int32_t y = 66 + 22 * (int32_t)r;
        if (r == cur_row && !ed)
            eq_frame(6, y - 3, 222, 22, 3, 2, EQ_W, EQ_BG, EQ_BG);
        for (j = 0; j < 16u && (i = r * 16u + j) < len; j++) {
            int32_t x = 14 + 13 * (int32_t)j;
            int on = mel ? q[i].m.note > EQ_TIE : EQ_LV(q[i].lane[eq.lane]) != 0;
            int hl = mel && (held[i] || q[i].m.note == EQ_TIE);
            eq_frame(x, y, 12, 16, 2, 1, EQ_EDGE, i == ph ? EQ_TEAL : on ? EQ_W : hl ? EQ_GREY : EQ_BG, EQ_BG);
            if (!mel && on && !stp && EQ_PIT(q[i].lane[eq.lane])) {   /* a hit's pitch: a bar at the top (up) or
                                                                     * the bottom (down) */
                int32_t pu = EQ_PIT(q[i].lane[eq.lane]) > 0;
                cv_rect(x + 3, pu ? y + 2 : y + 12, 6, 2, EQ_DARK);
            }
            if (stp && on) {
                uint32_t lv = eq_fld(&q[i], 0), ro = eq_fld(&q[i], 1);
                if (eq.tp == TP_FEEL && lv != 2u)          /* Accent: a dot at the top; Ghost: at the bottom */
                    cv_rrect(x + 4, lv == 3u ? y + 2 : y + 10, 4, 4, -2, EQ_DARK, i == ph ? EQ_TEAL : EQ_W);
                else if (eq.tp == TP_ROLLS && ro)
                    eq_roll_mark(x, y, ro);
            }
            if (ed && i == eq.cursor)
                cv_rect(x, y + 17, 12, 2, EQ_W);
        }
    }

    if (stp) {
        const eq_step_t *s = &q[eq.cursor];
        int on = eq_on_at(q, eq.cursor), tie = mel && s->m.note == EQ_TIE;
        const char *v2, *lane;
        char sw[16];
        str_cpy(b, "Step ", sizeof b);
        eq_dec(t, eq.cursor + 1u);
        eq_cat(b, t, sizeof b);
        if (eq.tp == TP_CHORD && eq.edit && on) {         /* the custom chord: each note's interval, and its name */
            char v[4][12];
            uint32_t j;
            for (j = 0; j < 4u; j++) {
                int32_t c = s->m.civ[j];
                if (c == EQ_CIV_OFF) {
                    str_cpy(v[j], "Off", sizeof v[j]);
                    continue;
                }
                str_cpy(v[j], c < 0 ? "-" : "+", sizeof v[j]);
                eq_dec(t, (uint32_t)(c < 0 ? -c : c));
                eq_cat(v[j], t, sizeof v[j]);
                eq_cat(v[j], " ", sizeof v[j]);
                eq_cat(v[j], EQ_NN[(uint32_t)((int32_t)s->m.note + c + 120) % 12u], sizeof v[j]);
            }
            {                                              /* and in the middle: "Custom chord" and its notes */
                uint8_t n[6];
                char ns[40];
                uint32_t nn = eq_chord_notes(n, s->m.chord, s->m.note, s->m.civ, eq.part, eq.row);
                ns[0] = 0;
                for (j = 0; j < nn; j++) {
                    char nt[8];
                    eq_note_name(nt, n[j]);
                    if (j) eq_cat(ns, "  ", sizeof ns);
                    eq_cat(ns, nt, sizeof ns);
                }
                eq_text(120, 128, &AF_EQB, "Custom chord", EQ_INACT, 1);
                eq_text(120, 156, &AF_EQB, ns, EQ_W, 1);
            }
            eq_corners(v[0], v[1], v[2], v[3]);
            return;
        }
        if (eq.tp == TP_CHORD) {
            char key[24], nt[8];
            str_cpy(key, "Key ", sizeof key);
            eq_key_name(sw, eq_keys[eq.part][eq.row]);
            eq_cat(key, sw, sizeof key);
            if (on) {
                uint32_t ci = s->m.chord < EQ_NCHORD ? s->m.chord : 0u;
                eq_note_name(nt, s->m.note);
                str_cpy(v4, ci == EQC_AUTO ? "Auto " : "", sizeof v4);
                eq_cat(v4, EQ_CHORDS[eq_chord_of(ci, s->m.note, eq.part, eq.row)].name, sizeof v4);
            } else {
                str_cpy(v4, tie ? "Tie" : "Empty", sizeof v4);
            }
            eq_corners_d(3u, key, on ? nt : EQ_INACTIVE, v4, b);   /* ③ chord ④ step */
            return;
        }
        lane = mel ? EQ_INACTIVE : in->lane[eq.lane];
        if (eq.tp == TP_FEEL) {                            /* ① swing ② lane ③ accent / ghost ④ step */
            str_cpy(sw, "Swing ", sizeof sw);
            eq_dec(t, h->swing > 50u ? h->swing : 50u);
            eq_cat(sw, t, sizeof sw);
            eq_cat(sw, "%", sizeof sw);
            str_cpy(v4, tie ? "Tie" : on ? EQ_LVN[eq_fld(s, 0)] : "Empty", sizeof v4);
            eq_corners(sw, lane, v4, b);
        } else {                                           /* ① time ② lane ③ roll ④ step */
            v2 = on && eq_fld(s, 1) ? EQ_RTN[eq_fld(s, 2) < EQ_NRT ? eq_fld(s, 2) : 2u] : EQ_INACTIVE;
            str_cpy(v4, tie ? "Tie" : on ? EQ_ROLLN[eq_fld(s, 1) < EQ_NROLL ? eq_fld(s, 1) : 0u] : "Empty", sizeof v4);
            eq_corners(v2, lane, v4, b);
        }
        return;
    }
    if (ed) {
        const eq_step_t *s = &q[eq.cursor];
        str_cpy(b, "Step ", sizeof b);
        eq_dec(t, eq.cursor + 1u);
        eq_cat(b, t, sizeof b);
        if (!mel) {                                        /* a hit: its pitch in semitones from its own */
            uint32_t h0 = s->lane[eq.lane];
            int32_t pt = EQ_PIT(h0);
            if (EQ_LV(h0)) {
                str_cpy(v4, pt > 0 ? "Pitch +" : pt < 0 ? "Pitch -" : "Pitch ", sizeof v4);
                eq_dec(t, (uint32_t)(pt < 0 ? -pt : pt));
                eq_cat(v4, t, sizeof v4);
            } else {
                str_cpy(v4, "Empty", sizeof v4);
            }
            eq_corners(EQ_INACTIVE, in->lane[eq.lane], v4, b);   /* ② lane ③ pitch ④ step */
            return;
        }
        if (s->m.note > EQ_TIE) eq_note_name(v4, s->m.note);
        else str_cpy(v4, s->m.note == EQ_TIE ? "Tie" : "Empty", sizeof v4);
        eq_corners(EQ_INACTIVE, EQ_INACTIVE, v4, b);     /* ③ pitch ④ step */
        return;
    }
    eq_dec(b, len);
    eq_cat(b, " steps", sizeof b);
    {
        uint32_t a = cur_row * 16u + 1u, z = a + 15u < len ? a + 15u : len;
        str_cpy(v4, "Steps ", sizeof v4);
        eq_dec(t, a);
        eq_cat(v4, t, sizeof v4);
        eq_cat(v4, "-", sizeof v4);
        eq_dec(t, z);
        eq_cat(v4, t, sizeof v4);
    }
    eq_corners(EQ_SIGS[h->sig], b, mel ? 0 : in->lane[eq.lane], v4);   /* ① time sig ② length ③ lane ④ row */
}

/* the Mixer (the prototype's): a strip per channel (tracks 1-4, M), the selected ones framed */
static void eq_pct(char *b, const char *pre, int32_t v, const char *post)
{
    char t[8];
    str_cpy(b, pre, 24);
    eq_dec(t, (uint32_t)(v < 0 ? -v : v));
    eq_cat(b, t, 24);
    eq_cat(b, post, 24);
}
static int32_t eq_meter_h(int32_t pk)                      /* a peak (32768: 0 dBFS) as px: -48 .. 0 dB over 53 */
{
    int32_t db16 = pk > 0 ? eq_db16((uint32_t)pk) : -9999;
    return eq_clamp((db16 + 768) * 53 / 768, 0, 53);
}
static void eq_draw_mix(void)
{
    static const int16_t CX[5] = {32, 72, 112, 152, 208};
    char b[24], c2[24], c3[24], c4[24];
    uint32_t on = eq_mchans(), i, first = 0, n = 0;
    const int8_t *sel;
    eq_bar();
    eq_title("Mixer");
    eq_badge(15, 55, "S");
    eq_lt('S', EQ_MPN[eq.mtp], 35, 53, 0);
    for (i = 0; i < 5u; i++) {
        int32_t cx = CX[i];
        const int8_t *m = eqs.mix[i];
        char l[2] = {(char)(i < 4u ? '1' + i : 'M'), 0};
        if (EQ_MSEND(eq.mtp) && i == 4u)
            continue;                                      /* (the sends: tracks only) */
        if ((on >> i) & 1u)
            eq_frame(cx - 16, 79, 32, 96, 2, 2, EQ_W, EQ_BG, EQ_BG);
        eq_text(cx, 148, &AF_EQB, l, EQ_W, 1);
        if (eq.mtp == MP_LEVEL) {
            int32_t k;
            cv_rect(cx - 11, 87, 22, 2, EQ_W);              /* pan */
            cv_rect(cx + m[MX_PAN] * 11 / 100 - 1, 83, 2, 9, EQ_W);
            for (k = 0; k < 2; k++) {
                int32_t h = eqp.run ? eq_meter_h(eq.mpk[i][k]) : 0, x = cx + (k ? 1 : -10);
                if (h > 0)
                    cv_rrect(x, 146 - h, 9, h, -1, h > 50 ? EQ_ORANGE : EQ_LIME, EQ_BG);
                else
                    cv_rect(x, 144, 9, 2, EQ_LIME);
            }
        } else if (eq.mtp == MP_EQ) {                      /* low, mid, high: up or down from 0 dB (+-12: 26 px) */
            static const uint8_t B[3] = {EQB_LOW, EQB_MID, EQB_HIGH};
            int32_t j;
            cv_rect(cx - 11, 119, 22, 1, EQ_GREY);
            for (j = 0; j < 3; j++) {
                int32_t g = eqs.eq[i][B[j]], h = (g < 0 ? -g : g) * 26 / 12;
                if (h)
                    cv_rect(cx - 9 + 7 * j, g > 0 ? 119 - h : 120, 5, h, EQ_FADER);
            }
        } else {
            int32_t h;
            cv_rect(cx - 11, 146, 22, 2, EQ_W);
            cv_rect(cx - 11, 92, 22, 2, EQ_W);
            if (eq.mtp == MP_COMP) {                       /* the amount; its gain reduction from the top */
                int32_t gr = i < 4u ? eqfx[i].mc.gr16 : eqm.c.gr16, g;
                h = m[MX_CMP] * 53 / 100;
                if (h)
                    cv_rrect(cx - 10, 146 - h, 9, h, -1, EQ_FADER, EQ_BG);
                g = eqp.run && m[MX_CMP] ? eq_clamp(gr * 53 / (20 * 16), 0, 53) : 0;
                if (g)
                    cv_rrect(cx + 1, 94, 9, g, -1, EQ_ORANGE, EQ_BG);
            } else {                                       /* the track's send */
                h = (eq.mtp == MP_REVERB ? m[MX_REV] : m[MX_DLY]) * 53 / 100;
                if (h)
                    cv_rrect(cx - 5, 146 - h, 9, h, -1, EQ_FADER, EQ_BG);
            }
        }
    }
    /* the values shown are the first selected channel's (the strips show each); the selection, top right */
    for (i = 0; i < 5u; i++)
        if ((on >> i) & 1u) {
            if (!n++)
                first = i;
        }
    if (!n) {
        str_cpy(b, "Select a track", sizeof b);
    } else if (n == 1u) {
        str_cpy(b, first < 4u ? "Track " : "Master", sizeof b);
        if (first < 4u) {
            c2[0] = (char)('1' + first);
            c2[1] = 0;
            eq_cat(b, c2, sizeof b);
        }
    } else {
        uint32_t listed = 0;
        str_cpy(b, (on & 0x0Fu) ? "Tracks " : "", sizeof b);
        for (i = 0; i < 5u; i++)
            if ((on >> i) & 1u) {
                c2[0] = (char)(i < 4u ? '1' + i : 'M');
                c2[1] = 0;
                if (listed++)
                    eq_cat(b, ", ", sizeof b);
                eq_cat(b, c2, sizeof b);
            }
    }
    eq_lt('K', b, 229, 33, 2);
    sel = eqs.mix[n ? first : 0u];
    switch (eq.mtp) {
    case MP_LEVEL:
        if (sel[MX_LVL] <= -41) str_cpy(c2, "Off", sizeof c2);
        else eq_pct(c2, sel[MX_LVL] > 0 ? "+" : sel[MX_LVL] < 0 ? "-" : "", sel[MX_LVL], " dB");
        if (!sel[MX_PAN]) str_cpy(c3, "C", sizeof c3);
        else eq_pct(c3, sel[MX_PAN] < 0 ? "L " : "R ", sel[MX_PAN], "%");
        eq_corners(0, 0, c3, c2);                          /* 3 pan, 4 level */
        break;
    case MP_COMP:
        if (!sel[MX_CMP]) str_cpy(c2, "Off", sizeof c2);
        else eq_pct(c2, "Amount ", sel[MX_CMP], "");
        eq_corners(0, 0, 0, c2);
        break;
    case MP_EQ: {
        static const char *const N[4] = {"Low ", "Mid ", 0, "High "};
        const int8_t *e = eqs.eq[n ? first : 0u];
        char ev[4][24];
        uint32_t j, hz = EQ_EQF[e[EQB_FREQ] & 7];
        for (j = 0; j < 4u; j++)
            if (j != 2u) {
                char pf[12];
                str_cpy(pf, N[j], sizeof pf);
                eq_cat(pf, e[j] > 0 ? "+" : e[j] < 0 ? "-" : "", sizeof pf);
                eq_pct(ev[j], pf, e[j], " dB");
            }
        if (hz < 1000u) {
            eq_dec(c3, hz);
        } else {
            eq_dec(c3, hz / 1000u);
            if (hz % 1000u) {
                c4[0] = '.';
                c4[1] = (char)('0' + hz % 1000u / 100u);
                c4[2] = 0;
                eq_cat(c3, c4, sizeof c3);
            }
            eq_cat(c3, "k", sizeof c3);
        }
        str_cpy(ev[2], "Mid freq ", sizeof ev[2]);
        eq_cat(ev[2], c3, sizeof ev[2]);
        eq_corners(ev[0], ev[1], ev[2], ev[3]);
        break;
    }
    case MP_REVERB:
        eq_pct(c2, "Size ", eqs.bus[BUS_RSIZE], "");
        eq_pct(c3, "Damp ", eqs.bus[BUS_RDAMP], "");
        if (sel[MX_REV]) eq_pct(c4, "Mix ", sel[MX_REV], "");
        else str_cpy(c4, "Off", sizeof c4);
        eq_corners(EQ_RTYPE[eqs.bus[BUS_RTYPE] & 3], c2, c3, n ? c4 : 0);
        break;
    default:
        if (sel[MX_DLY]) eq_pct(c2, "Mix ", sel[MX_DLY], "");
        else str_cpy(c2, "Off", sizeof c2);
        eq_pct(c4, "Feedback ", eqs.bus[BUS_FB], "");
        eq_corners(EQ_DTYPE[(uint32_t)eqs.bus[BUS_DTYPE] % 3u], EQ_DTIME[(uint32_t)eqs.bus[BUS_DTIME] % EQ_NDTIME], c4,
                   n ? c2 : 0);                            /* 1 type, 2 time, 3 feedback, 4 mix */
    }
}

/* the FX screen: the effects' names; while some are held, the last two pressed and the setting of the last */
static void eq_draw_fx(void)
{
    uint32_t e, a = PX_N, b = PX_N, n = 0;
    char t[48], v[24];
    eq_bar();
    for (e = 0; e < PX_N; e++)                             /* the last pressed (b) and the one before it (a); Life, on,
                                                            * shows in the list */
        if (e != PX_LIFE && ((eqx.held >> e) & 1u)) {
            n++;
            if (b == PX_N || eqx.ord[e] - eqx.ord[b] < 0x80000000u) {
                a = b;
                b = e;
            } else if (a == PX_N || eqx.ord[e] - eqx.ord[a] < 0x80000000u) {
                a = e;
            }
        }
    if (n) {
        if (n > 1u) {
            str_cpy(t, EQX_NAME[a], sizeof t);
            eq_cat(t, " + ", sizeof t);
            eq_cat(t, EQX_NAME[b], sizeof t);
            if (n > 2u)
                eq_cat(t, " ...", sizeof t);
            eq_text(10, 31, &AF_EQB, t, EQ_W, 0);
        } else {
            eq_title(EQX_NAME[b]);
        }
        eqx_val(v, eqx.last < PX_N && eqx_on(eqx.last) ? eqx.last : b);   /* ④ its setting */
        eq_lt('4', v, 213, 212, 2);
        eq_badge(218, 215, "4");
        return;
    }
    eq_title("Performance FX");
    for (e = 0; e < PX_N; e++)
        eq_text(e % 2u ? 131 : 13, 58 + (int32_t)(e / 2u) * 19, &AF_EQB, EQX_NAME[e],   /* (8 rows) */
                e == PX_LIFE && eqx_on(PX_LIFE) ? EQ_TEAL : EQ_W, 0);
    if (eqx_on(PX_LIFE)) {                                 /* Life on: ④ its amount */
        eqx_val(v, PX_LIFE);
        str_cpy(t, "Life ", sizeof t);
        eq_cat(t, v, sizeof t);
        eq_lt('4', t, 213, 212, 2);
        eq_badge(218, 215, "4");
    }
}
static void eq_draw_confirm(void)                          /* the question: a row per choice, its name and what goes */
{
    static const char *const NAME[CL_N] = {"Clear sequence", "Reset track ", "Clear part ", "Clear song",
                                           "Delete Song ", "Delete part ", "Clear performance FX"};
    static const char *const WHAT[CL_N] = {"Its steps: notes, feel, chords, rolls", "Every part, sound, effects",
                                           "Every track's steps", "Every sequence, track effects",
                                           "Its slot emptied, a new song", "Its blocks and sequences",
                                           "Its recording"};
    char b[32], t[4];
    uint32_t i, w;
    eq_bar();
    eq_title(eq.cn > 1u ? "Clear what?" : "Clear?");
    for (i = 0; i < eq.cn; i++) {
        int32_t y = 58 + 44 * (int32_t)i;
        w = eq.copt[i];
        str_cpy(b, NAME[w], sizeof b);
        t[0] = 0;
        if (w == CL_TRACK) {
            eq_dec(t, eq.row + 1u);
        } else if (w == CL_DEL_SONG) {
            eq_dec(t, eqf.slot + 1u);
        } else if (w == CL_PART || w == CL_DEL_PART) {
            t[0] = (char)('A' + eq.part);
            t[1] = 0;
        }
        eq_cat(b, t, sizeof b);
        if (i == eq.csel)
            eq_frame(6, y - 6, 228, 42, 4, 2, EQ_W, EQ_BG, EQ_BG);
        eq_text(16, y, &AF_EQB, b, EQ_W, 0);
        eq_text(16, y + 19, &AF_EQK, WHAT[w], EQ_GREY, 0);
    }
    w = eq.copt[eq.csel < eq.cn ? eq.csel : 0u];
    eq_text(13, 205, &AF_EQB, w == CL_DEL_SONG || w == CL_DEL_PART ? "Oct + Delete" : "Oct + Clear", EQ_W, 0);
    eq_text(227, 205, &AF_EQB, "Oct - Cancel", EQ_W, 2);
}

/* the Songs list: the 8 slots (the song on screen's marked), S picks; OCT+ loads (an empty slot: a new song), SAVE
 * saves into it, OCT- back */
static void eq_draw_songs(void)
{
    char b[20], t[4];
    uint32_t i;
    eq_bar();
    eq_title("Songs");
    for (i = 0; i < EQF_SLOTS; i++) {
        int32_t y = 55 + 18 * (int32_t)i;
        eq_dec(t, i + 1u);
        if (i == eq.ssel)
            eq_frame(6, y - 3, 228, 20, 4, 2, EQ_W, EQ_BG, EQ_BG);
        eq_text(16, y, &AF_EQK, t, EQ_GREY, 0);
        str_cpy(b, eqf.area[i] >= 0 ? eqf.name[i] : "Empty", sizeof b);
        eq_text(36, y, &AF_EQK, b, eqf.area[i] >= 0 ? EQ_W : EQ_GREY, 0);
        if (i == eqf.slot)
            eq_text(224, y, &AF_EQK, "Open", EQ_TEAL, 2);
    }
    eq_text(13, 205, &AF_EQK, eqf.area[eq.ssel] >= 0 ? "Oct + Load" : "Oct + New song", EQ_W, 0);
    eq_text(227, 205, &AF_EQK, "Save: into it", EQ_W, 2);
}

/* Copy or link: from the part and track on screen. First what, then the part ④ picks (the parts there are, the
 * current one left out; for Link, those linked already too) */
static void eq_draw_copy(void)
{
    static const int16_t Y[3] = {104, 138, 172};
    static const char *const ACT[3] = {"Copy to a part", "Link to a part", "Unlink"};
    char b[48], t[4];
    uint32_t k, top = eq.ksel > 2u ? eq.ksel - 2u : 0u, a = eq.kact[eq.kasel < eq.kan ? eq.kasel : 0u];
    eq_bar();
    if (!eq.kstep) {
        uint32_t ln = eq_links(eq.part, eq.row), p;
        eq_title("Copy or link");
        str_cpy(b, "Track ", sizeof b);
        eq_dec(t, eq.row + 1u);
        eq_cat(b, t, sizeof b);
        eq_cat(b, " of Part ", sizeof b);
        t[0] = (char)('A' + eq.part);
        t[1] = 0;
        eq_cat(b, t, sizeof b);
        if (ln) {                                          /* "linked with C, E" */
            eq_cat(b, ", linked with ", sizeof b);
            for (p = 0, k = 0; p < EQ_PARTS; p++)
                if ((ln >> p) & 1u) {
                    if (k++)
                        eq_cat(b, " ", sizeof b);
                    t[0] = (char)('A' + p);
                    eq_cat(b, t, sizeof b);
                }
        }
        eq_text(13, 64, &AF_EQK, b, EQ_GREY, 0);
        for (k = 0; k < eq.kan; k++) {
            if (k == eq.kasel)
                eq_frame(6, Y[k] - 7, 223, 30, 3, 2, EQ_W, EQ_BG, EQ_BG);
            eq_text(15, Y[k] - 2, &AF_EQB, ACT[eq.kact[k]], EQ_W, 0);
        }
        eq_text(13, 205, &AF_EQK, a == KA_UNLINK ? "Oct + Unlink   Oct - Cancel" : "Oct + Next   Oct - Cancel",
                EQ_W, 0);
        eq_lt('4', a == KA_UNLINK ? "Unlink" : a == KA_LINK ? "Link" : "Copy", 213, 212, 2);
        eq_badge(218, 215, "4");
        return;
    }
    eq_title(a == KA_LINK ? "Link sequence" : "Copy sequence");
    str_cpy(b, "Track ", sizeof b);
    eq_dec(t, eq.row + 1u);
    eq_cat(b, t, sizeof b);
    eq_cat(b, " of Part ", sizeof b);
    t[0] = (char)('A' + eq.part);
    t[1] = 0;
    eq_cat(b, t, sizeof b);
    eq_cat(b, ", to", sizeof b);
    eq_text(13, 64, &AF_EQK, b, EQ_GREY, 0);
    for (k = 0; k < 3u && top + k < eq.kn; k++) {
        str_cpy(b, "Part A", sizeof b);
        b[5] = (char)('A' + eq.kitem[top + k]);
        if (top + k == eq.ksel)
            eq_frame(6, Y[k] - 7, 223, 30, 3, 2, EQ_W, EQ_BG, EQ_BG);
        eq_text(15, Y[k] - 2, &AF_EQB, b, EQ_W, 0);
    }
    eq_text(13, 205, &AF_EQK, a == KA_LINK ? "Oct + Link   Oct - Back" : "Oct + Copy   Oct - Back", EQ_W, 0);
    str_cpy(b, "Part A", sizeof b);
    b[5] = (char)('A' + eq.kitem[eq.ksel < eq.kn ? eq.ksel : 0u]);
    eq_lt('4', b, 213, 212, 2);
    eq_badge(218, 215, "4");
}

static void eq_draw_screen(void)
{
    switch (eq.scr) {
    case EQ_COPY: eq_draw_copy(); break;
    case EQ_SONGS: eq_draw_songs(); break;
    case EQ_FX: eq_draw_fx(); break;
    case EQ_CONFIRM: eq_draw_confirm(); break;
    case EQ_PICK: eq_draw_pick(); break;
    case EQ_PART: eq_draw_part(); break;
    case EQ_SEQ: eq_draw_seq(); break;
    case EQ_MIX: eq_draw_mix(); break;
    default: eq_draw_song();
    }
}

static void eq_draw(void)
{
    uint32_t band;
    if (!eq.ready)
        eq_init();
    if (ui.menu || ui.uboot) {
        ui_draw();
        return;
    }
    if (!eq.dirty)
        return;
    eq.dirty = 0;
    if (eq.scr == EQ_MIX) {                                /* the meters' peaks since the last drawing (read and
                                                            * cleared, as Felucca's own meters do) */
        uint32_t i;
        for (i = 0; i < EQ_TRACKS; i++) {
            eq.mpk[i][0] = eq.mpk[i][1] = trk[i].peak;
            trk[i].peak = 0;
        }
        eq.mpk[4][0] = eqm.pk[0];
        eq.mpk[4][1] = eqm.pk[1];
        eqm.pk[0] = eqm.pk[1] = 0;
    }
    {   /* our colours are fixed: Felucca's palette (MENU > COLOR; GREY turns every colour grey) is set aside while
         * we draw, and its text ramps made again for ours (a gen of its own), then for Felucca's after */
        uint8_t mono = ux.mono, light = ux.light;
        uint32_t gen = ux.gen;
        ux.mono = 0;
        ux.light = 0;
        ux.gen = gen ^ 0x80000000u;
        for (band = 0; band < 2u; band++) {                /* the canvas holds 124 rows: two bands of 120 */
            cv_begin(240, 120, EQ_BG);
            cv_oy = -(int32_t)(band * 120u);
            eq_under = EQ_BG;
            eq_draw_screen();
            if (eq.xarm)                                   /* REC armed: a dot, top right (red while recording) */
                cv_rrect(229, 2, 7, 7, -3, eq.xarm == 2u ? EQ_REC : EQ_REC_ARM, eq.scr == EQ_SONG ? EQ_BG : EQ_TEAL);
            cv_oy = 0;
            cv_blit(0, band * 120u);
        }
        ux.mono = mono;
        ux.light = light;
        ux.gen = gen;
    }
}
