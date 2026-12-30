/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: the performance effects (the prototype's PFX), on the master. On the FX screen (FX) the white keys 1-12
 * hold them, several at once; (1) sets the last one pressed. REC (a tap) arms the recording: while the song plays (not
 * a part on its own: the Sequence page) the presses, the lets-go and the settings turned are stored at the song's
 * steps, and later plays play them again. REC held clears them (after a question).
 *
 * Ours: Tape stop and Freeze (in the SLICER's buffer, sl_buf, borrowed for good: a ring of 8192 stereo frames at
 * 22.05 kHz, 371 ms; Freeze's slice is 30 .. 250 ms, not the prototype's 500, for it), Wobble, Radio, the DJ filter
 * and Tremolo; in the sequencer (eq_play.c): Beat repeat, Drop, Half time and Transpose. Felucca's stand-ins (its FX
 * layer, perform.c): Echo throw is its ECHO THROW (every track's delay send full, the feedback 0.7 at least, more with
 * the setting), Wash its REV THROW (every reverb send full, the size the setting at least) with the dry sound ducked
 * as the prototype's.
 * The chain (eq_fx.c eq_master_fx calls eq_pfx_master, then the Mixer's Master): the dry sound ducked (Wash) and the
 * buses' return -> Wobble -> Radio -> DJ filter -> Tremolo -> ducked with the Freeze loop added -> Tape stop.
 * Tape stop and Freeze share the ring: the last pressed plays. Each stage costs nothing while it is at rest.
 * Fill 1, 2, 3 (keys 14, 15, 16, held, as Beat repeat): the kit and the Percussion play a fill in place of their
 * steps (eq_play.c eq_fill_step), building to the next bar line; ④ each one's kind: Snare, Congas, Rolls, Break (at
 * first Snare, Congas, Rolls). Two held: the last pressed plays.
 * Life (key 13) is latched, not held: a tap on, a tap off (eq_ui.c), so it can run while you work elsewhere; its
 * amount (④) and its taps record as the others'. It makes the tracks a little ecosystem: their sounds move each
 * other (eql_track, on each track before its level, pan and sends) and their steps collide (eq_play.c eq_life_*). */

enum { PX_TAPE, PX_REP, PX_ECHO, PX_WASH, PX_WOB, PX_RADIO, PX_DROP, PX_DJF, PX_TREM, PX_HALF, PX_FRZ, PX_TR, PX_LIFE,
       PX_FILL, PX_FILL2, PX_FILL3, PX_N };
static const char *const EQX_NAME[PX_N] = {"Tape stop", "Beat repeat", "Echo throw", "Wash", "Wobble", "Radio",
                                           "Drop", "DJ filter", "Tremolo", "Half time", "Freeze", "Transpose", "Life",
                                           "Fill 1", "Fill 2", "Fill 3"};
/* each setting's first value, range and step a click of (1) */
/* (Drop: its four kinds, a click each) */
static const struct { int8_t v, lo, hi, st; } EQX_SET[PX_N] = {
    {50, 0, 100, 2}, {50, 0, 100, 2}, {60, 0, 100, 2}, {70, 0, 100, 2}, {50, 0, 100, 2}, {50, 0, 100, 2},
    {1, 0, 3, 1}, {50, -100, 100, 5}, {50, 0, 100, 2}, {0, 0, 100, 2}, {6, 0, 47, 2}, {5, -12, 12, 1},
    {40, 0, 100, 2}, {0, 0, 3, 1}, {1, 0, 3, 1}, {2, 0, 3, 1}};   /* (the fills: Snare, Congas, Rolls) */
static const char *const EQX_REP[4] = {"1/2", "1/4", "1/8", "1/16"};
static const char *const EQX_DROP[4] = {"Kick only", "Perc only", "Melodic only", "No kick or bass"};
static const char *const EQX_FILL[4] = {"Snare", "Congas", "Rolls", "Break"};   /* (Fill's kinds: eq_play.c) */
static const char *const EQX_TRN[6] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
static const uint8_t EQX_TRB_N[6] = {4, 2, 4, 1, 2, 1}, EQX_TRB_D[6] = {1, 1, 3, 1, 3, 2};   /* steps a cycle */

/* the recording: events at song steps, in order */
enum { XE_ON, XE_OFF, XE_VAL };
typedef struct { uint32_t t; uint8_t k, i; int8_t v, rsv; } eqx_ev_t;
#define EQX_NEV 256u
static eqx_ev_t eqx_ev[EQX_NEV] __attribute__((section(".pool")));   /* 2 KB */

static struct {
    /* the main loop's */
    volatile uint16_t keys;          /* the effects their keys hold (the FX screen) */
    volatile int8_t v[PX_N];         /* the settings (the ISR's too: the recording plays them) */
    volatile uint8_t vrec;           /* setting vrec - 1 turned: to be recorded */
    volatile uint8_t arm, clear;     /* REC armed; forget the recording */
    volatile uint8_t last;           /* the effect (1) sets: the last pressed */
    /* the ISR's */
    volatile uint16_t held;          /* the effects at work: their keys' and the recording's */
    uint16_t aon, pkeys, prev;       /* the recording's; the keys and the effects last block */
    volatile uint16_t nev;           /* events recorded */
    uint16_t ai;                     /* the next to play */
    uint8_t fresh;                   /* the step playing not yet looked at (a start, a jump) */
    uint32_t tk;                     /* the step last looked at */
    uint32_t ord[PX_N], seq;         /* press order (the title names the last two) */
    uint32_t rep_at;                 /* Beat repeat: the step it repeats from */
    uint32_t fill_at;                /* Fill: the step it began at (its variations come from it) */
} eqx;

static int eqx_on(uint32_t e) { return (eqx.held >> e) & 1u; }
static uint32_t eqx_q4(uint32_t e) { uint32_t q = (uint32_t)eqx.v[e] / 25u; return q > 3u ? 3u : q; }
/* the sequencer's: Beat repeat's length in steps, Half time's factor, Drop's kind (-1 none), Transpose */
static uint32_t eqx_rep_len(void) { return 8u >> eqx_q4(PX_REP); }
static uint32_t eqx_half(void)
{
    return eqx_on(PX_HALF) ? (eqx.v[PX_HALF] < 34 ? 2u : eqx.v[PX_HALF] < 67 ? 3u : 4u) : 1u;
}
/* Drop's kind 0..3 (a recording made before Drop took a click a kind holds 0..100: a quarter each) */
static uint32_t eqx_dropk(void) { int32_t v = eqx.v[PX_DROP]; return v > 3 ? eqx_q4(PX_DROP) : (uint32_t)(v < 0 ? 0 : v); }
static int32_t eqx_drop(void) { return eqx_on(PX_DROP) ? (int32_t)eqx_dropk() : -1; }
static int32_t eqx_tr(void) { return eqx_on(PX_TR) ? eqx.v[PX_TR] : 0; }
static int32_t eqx_life(void) { return eqx_on(PX_LIFE) ? eqx.v[PX_LIFE] : 0; }   /* (the steps' collisions: 0 none) */
static int32_t eqx_fill(void)                              /* the fill's kind (the last pressed of the three held), -1 none */
{
    uint32_t e, b = PX_N;
    for (e = PX_FILL; e <= PX_FILL3; e++)
        if (eqx_on(e) && (b == PX_N || eqx.ord[e] - eqx.ord[b] < 0x80000000u))
            b = e;
    return b == PX_N ? -1 : eq_clamp(eqx.v[b], 0, 3);
}
static uint32_t eqx_fill_at(void) { return eqx.fill_at; }
/* the step to play at song step `tick` (Beat repeat: the last 1/2 .. 1/16 bar again; L a power of two, so the
 * unsigned difference is right before the anchor too) */
static uint32_t eqx_at(uint32_t tick)
{
    uint32_t n = eqx_rep_len();
    return eqx_on(PX_REP) ? eqx.rep_at + (tick - eqx.rep_at) % n : tick;
}
static void eqx_stop(void) { eqx.aon = 0; }        /* (stopped: the recording's effects let go) */

/* a setting as the screen shows it */
static void eqx_val(char *b, uint32_t e)
{
    int32_t v = eqx.v[e];
    char t[8];
    b[0] = 0;
    switch (e) {
    case PX_TAPE:
        v = 2 + 18 * v / 100;                       /* tenths of a second */
        eq_dec(b, (uint32_t)v / 10u);
        eq_cat(b, ".", 24);
        eq_dec(t, (uint32_t)v % 10u);
        eq_cat(b, t, 24);
        eq_cat(b, " s", 24);
        return;
    case PX_REP: str_cpy(b, EQX_REP[eqx_q4(e)], 24); return;
    case PX_ECHO: str_cpy(b, "Feedback ", 24); break;
    case PX_WASH: str_cpy(b, "Size ", 24); break;
    case PX_WOB: str_cpy(b, "Depth ", 24); break;
    case PX_RADIO: str_cpy(b, v < 34 ? "Muffled" : v < 67 ? "Mid" : "Tinny", 24); return;
    case PX_DROP: str_cpy(b, EQX_DROP[eqx_dropk()], 24); return;
    case PX_FILL:
    case PX_FILL2:
    case PX_FILL3: str_cpy(b, EQX_FILL[eq_clamp(v, 0, 3)], 24); return;
    case PX_DJF:
        if (!v) {
            str_cpy(b, "Off", 24);
            return;
        }
        str_cpy(b, v > 0 ? "HP " : "LP ", 24);
        v = v < 0 ? -v : v;
        break;
    case PX_TREM: str_cpy(b, EQX_TRN[v / 17 > 5 ? 5 : v / 17], 24); return;
    case PX_HALF: str_cpy(b, v < 34 ? "\xBD speed" : v < 67 ? "1/3 speed" : "\xBC speed", 24); return;
    case PX_FRZ:
        eq_dec(b, (uint32_t)(30 + (470 * v + 50) / 100));
        eq_cat(b, " ms", 24);
        return;
    case PX_LIFE: str_cpy(b, v < 30 ? "Stirring " : v < 60 ? "Alive " : v < 85 ? "Wild " : "Feral ", 24); break;
    default:                                        /* Transpose */
        str_cpy(b, v > 0 ? "+" : v < 0 ? "-" : "", 24);
        eq_dec(t, (uint32_t)(v < 0 ? -v : v));
        eq_cat(b, t, 24);
        eq_cat(b, v == 1 || v == -1 ? " semitone" : " semitones", 24);
        return;
    }
    eq_dec(t, (uint32_t)v);
    eq_cat(b, t, 24);
    eq_cat(b, "%", 24);
}

static void eqx_init(void)
{
    uint32_t e;
    for (e = 0; e < PX_N; e++)
        eqx.v[e] = EQX_SET[e].v;
    sl_lent = 1;                                    /* the SLICER's buffer is ours: Freeze's and Tape stop's ring */
    perf_drop_slicer();
}

/* ------------------------------------------------------------ the recording --- */
/* an event at step t, after those of t already there (the ISR: ai is the first after the step playing) */
static void eqx_rec(uint32_t t, uint32_t k, uint32_t i, int32_t v)
{
    uint32_t j;
    eqx_ev_t *p = eqx.ai ? &eqx_ev[eqx.ai - 1u] : 0;
    if (k == XE_VAL && p && p->t == t && p->k == XE_VAL && p->i == i) {
        p->v = (int8_t)v;                           /* (a knob turning: one value a step) */
        return;
    }
    if (eqx.nev >= EQX_NEV)
        return;
    for (j = eqx.nev; j > eqx.ai; j--)
        eqx_ev[j] = eqx_ev[j - 1u];
    eqx_ev[eqx.ai].t = t;
    eqx_ev[eqx.ai].k = (uint8_t)k;
    eqx_ev[eqx.ai].i = (uint8_t)i;
    eqx_ev[eqx.ai].v = (int8_t)v;
    eqx.ai++;
    eqx.nev++;
}
static void eqx_apply(const eqx_ev_t *e)
{
    if (e->k == XE_ON)
        eqx.aon |= (uint16_t)(1u << e->i);
    else if (e->k == XE_OFF)
        eqx.aon &= (uint16_t)~(1u << e->i);
    else
        eqx.v[e->i] = e->v;
}
/* the recording's effects and settings as they are at step `at` (a start, the loop back to the top) */
static void eqx_sync(uint32_t at)
{
    uint32_t j;
    eqx.aon = 0;
    for (j = 0; j < eqx.nev && eqx_ev[j].t < at; j++)
        eqx_apply(&eqx_ev[j]);
    eqx.ai = (uint16_t)j;
    eqx.fresh = 1;
}

/* ------------------------------------------------------------------- the DSP --- */
#define XG30 25                                     /* a glide over 30 ms, Q15 a sample */
#define XF40 9511                                   /* Freeze's fades, Q24 a sample: in 40 ms, out 0.6 s */
#define XF600 634
#define XB_FR (NTRK * SL_LEN / 2u)                  /* the ring: stereo frames at 22.05 kHz (8192: 371 ms) */
#define XB_MASK (XB_FR - 1u)
#define XW_LEN 1024u                                /* Wobble's line, samples (23 ms) */
typedef struct {
    uint32_t r0, n, x, p, jq, jinc;                 /* first sample (44.1 kHz) in the ring, length, cross-fade, place */
    int32_t g, gt, gs;                              /* gain, its target, its step (Q24) */
} eqx_loop_t;
static int16_t eqx_wl[XW_LEN][2] __attribute__((section(".pool")));   /* Wobble's line (4 KB) */
static struct {
    uint32_t bw;                                    /* the ring: frames written */
    uint8_t bodd, tape;                             /* a pair's first sample waiting; Tape stop playing */
    int32_t bhl, bhr;
    eqx_loop_t lp[2];                               /* Freeze: its loop, and the one it replaced, fading */
    int8_t fv;                                      /* .. the setting it took its slice with */
    int32_t fd;                                     /* .. the live sound's share, Q15 (0.15 while frozen) */
    uint32_t t0, tpos, tv, dv, tw;                  /* Tape stop: its first frame, place (frames, Q16), speed and its
                                                     * step (Q16), the frames it records */
    int32_t tg;                                     /* .. the live sound's share after it (back in 30 ms) */
    int32_t wd;                                     /* Wash: the dry sound's share */
    uint32_t wp, ph1, ph2;                          /* Wobble: the line's place, its two LFOs */
    int32_t ws, wdp;                                /* .. its share, its depth */
    eq_bq_t rb[2];                                  /* Radio: the band-pass, L R */
    int32_t rs;                                     /* .. its share */
    eq_bq_t df[2];                                  /* the DJ filter, L R */
    int32_t dpos, dl[2][2];                         /* .. its place in EQ_BQ_DJ (20: none); the last two samples */
    uint32_t tph;                                   /* Tremolo: its phase (stopped), */
    int32_t tlf, tsh;                               /* its square after 40 Hz, its share */
} eqd = {.fd = 32768, .tg = 32768, .wd = 32768, .dpos = 20};

static inline int32_t eqx_mul(int32_t x, int32_t g) { return (int32_t)(((int64_t)x * g) >> 15); }
static inline int32_t eqx_glide(int32_t v, int32_t t, int32_t s) { return v < t ? (t - v < s ? t : v + s) : (v - t < s ? t : v - s); }
static inline int32_t eqx_sin(uint32_t ph)          /* sine, Q15, between the table's points */
{
    uint32_t i = ph >> 24;
    int32_t a = EQ_SIN[i];
    return a + (((EQ_SIN[(i + 1u) & 255u] - a) * (int32_t)((ph >> 8) & 0xFFFFu)) >> 16);
}
static inline int32_t eqx_bq1(eq_bq_t *s, const int32_t *c, int32_t x)   /* eq_bq, a sample */
{
    int64_t a = (int64_t)c[0] * x + (int64_t)c[1] * s->x1 + (int64_t)c[2] * s->x2 - (int64_t)c[3] * s->y1 -
                (int64_t)c[4] * s->y2 + s->e;
    int32_t y = (int32_t)(a >> 28);
    s->e = (int32_t)(a - ((int64_t)y << 28));
    s->x2 = s->x1;
    s->x1 = x;
    s->y2 = s->y1;
    s->y1 = y;
    return y;
}

/* the ring: a sample in (a frame, the pair's mean at half the level, every other one); sample s back (between two
 * frames on an odd one) */
static int16_t *const eqx_rg = &sl_buf[0][0];
static inline void xb_put(int32_t l, int32_t r)
{
    int16_t *p;
    if (!eqd.bodd) {
        eqd.bhl = l;
        eqd.bhr = r;
        eqd.bodd = 1;
        return;
    }
    eqd.bodd = 0;
    p = eqx_rg + 2u * (eqd.bw & XB_MASK);
    p[0] = (int16_t)eq_clamp((eqd.bhl + l) >> 2, -32768, 32767);
    p[1] = (int16_t)eq_clamp((eqd.bhr + r) >> 2, -32768, 32767);
    eqd.bw++;
}
static inline void xb_at(uint32_t s, int32_t *l, int32_t *r)
{
    const int16_t *p = eqx_rg + 2u * ((s >> 1) & XB_MASK), *q = eqx_rg + 2u * (((s >> 1) + 1u) & XB_MASK);
    if (s & 1u) {
        *l = p[0] + q[0];
        *r = p[1] + q[1];
    } else {
        *l = p[0] * 2;
        *r = p[1] * 2;
    }
}

/* Freeze: a slice of what just played, n samples looped, its end cross-faded (0.4 n) into its start (the
 * prototype's frzGrab); the loop before fades out meanwhile */
static void eqx_grab(void)
{
    uint32_t n = (30u + 470u * (uint32_t)eqx.v[PX_FRZ] / 100u) * 441u / 10u, x = n * 2u / 5u;
    eqx_loop_t *L = &eqd.lp[0];
    if (L->g || L->gt) {
        eqd.lp[1] = *L;
        eqd.lp[1].gt = 0;
        eqd.lp[1].gs = XF40;
    }
    L->n = n;
    L->x = x;
    L->p = 0;
    L->jq = 0;
    L->r0 = 2u * eqd.bw - n - x;
    L->jinc = (64u << 16) / x;
    L->g = 0;
    L->gt = 1 << 24;
    L->gs = XF40;
    eqd.fv = eqx.v[PX_FRZ];
}
static inline void eqx_loop(eqx_loop_t *L, int32_t *yl, int32_t *yr)
{
    uint32_t p = L->p, a0 = L->n - L->x;
    int32_t a, b, g;
    if (!L->g && !L->gt)
        return;
    if (p < a0) {
        xb_at(L->r0 + L->x + p, &a, &b);
    } else {                                        /* the end into the start, sine / cosine */
        uint32_t k = p - a0, j = L->jq >> 16;
        int32_t c, d, sn = EQ_SIN[j], cs = EQ_SIN[64u - j];
        xb_at(L->r0 + L->n + k, &a, &b);
        xb_at(L->r0 + k, &c, &d);
        a = ((a * cs) >> 15) + ((c * sn) >> 15);
        b = ((b * cs) >> 15) + ((d * sn) >> 15);
        L->jq += L->jinc;
    }
    if (++L->p >= L->n) {
        L->p = 0;
        L->jq = 0;
    }
    L->g = eqx_glide(L->g, L->gt, L->gs);
    g = L->g >> 9;
    *yl += eqx_mul(a, g);
    *yr += eqx_mul(b, g);
}

/* Tape stop: the sound slows to a stop over S (0.2 .. 2 s) and fades with it (the prototype's: a delay growing as
 * t^2 / 2S). Read from the ring behind the writing, which stops at S / 2 (all it will read; the reading lags S / 8 at
 * most: 0.25 s) */
static void eqx_tape(void)
{
    uint32_t s = (2u + 18u * (uint32_t)eqx.v[PX_TAPE] / 100u) * 4410u;
    eqd.lp[0].gt = eqd.lp[1].gt = 0;               /* (Freeze, playing: out, quickly) */
    eqd.lp[0].gs = eqd.lp[1].gs = XF40;
    eqd.tape = 1;
    eqd.t0 = eqd.bw - 2u;                           /* (two frames back: written already) */
    eqd.tpos = 0;
    eqd.tv = 65536;
    eqd.dv = 65536u / s + 1u;
    eqd.tw = s / 4u + 4u;
    eqd.tg = 0;
}

static void eqx_buf(int32_t *l, int32_t *r, uint32_t n)
{
    uint32_t i;
    int frz = (eqd.lp[0].g | eqd.lp[0].gt | eqd.lp[1].g | eqd.lp[1].gt) != 0;
    int32_t ft = eqd.lp[0].gt ? 4915 : 32768;
    if (!frz && !eqd.tape && eqd.tg == 32768 && eqd.fd == 32768) {
        for (i = 0; i < n; i++)
            xb_put(l[i], r[i]);
        return;
    }
    for (i = 0; i < n; i++) {
        int32_t a = l[i], b = r[i];
        eqd.fd = eqx_glide(eqd.fd, ft, XG30);
        if (eqd.fd != 32768) {
            a = eqx_mul(a, eqd.fd);
            b = eqx_mul(b, eqd.fd);
        }
        if (frz) {
            eqx_loop(&eqd.lp[0], &a, &b);
            eqx_loop(&eqd.lp[1], &a, &b);
        }
        if (eqd.tape) {
            uint32_t f;
            int32_t fr, yl, yr;
            const int16_t *p, *q;
            if (eqd.bw - eqd.t0 < eqd.tw)
                xb_put(a, b);
            f = eqd.t0 + (eqd.tpos >> 16);
            fr = (int32_t)((eqd.tpos >> 1) & 0x7FFFu);
            p = eqx_rg + 2u * (f & XB_MASK);
            q = eqx_rg + 2u * ((f + 1u) & XB_MASK);
            yl = (p[0] + (((q[0] - p[0]) * fr) >> 15)) * 2;
            yr = (p[1] + (((q[1] - p[1]) * fr) >> 15)) * 2;
            a = eqx_mul(yl, (int32_t)(eqd.tv >> 1));
            b = eqx_mul(yr, (int32_t)(eqd.tv >> 1));
            eqd.tpos += eqd.tv >> 1;                /* (a sample is half a frame) */
            eqd.tv = eqd.tv > eqd.dv ? eqd.tv - eqd.dv : 0u;
        } else {
            if (!frz)
                xb_put(a, b);
            if (eqd.tg != 32768) {
                eqd.tg = eqx_glide(eqd.tg, 32768, XG30);
                a = eqx_mul(a, eqd.tg);
                b = eqx_mul(b, eqd.tg);
            }
        }
        l[i] = a;
        r[i] = b;
    }
}

/* Wobble: a delay of 12 ms swayed by two LFOs (0.55 Hz, 6 ms; 6.5 Hz, 0.9 ms at full depth): tape wow and flutter */
static void eqx_wobble(int32_t *l, int32_t *r, uint32_t n, int on)
{
    uint32_t i;
    int32_t tw = on ? 32768 : 0, td = on ? eqx.v[PX_WOB] * 32768 / 100 : 0;
    if (!eqd.ws)                                    /* starting: the line empty */
        memset(eqx_wl, 0, sizeof eqx_wl);
    for (i = 0; i < n; i++) {
        int32_t m, d, f, a, b;
        uint32_t di, i0, i1;
        eqd.ws = eqx_glide(eqd.ws, tw, XG30);
        eqd.wdp = eqx_glide(eqd.wdp, td, XG30);
        eqx_wl[eqd.wp][0] = (int16_t)eq_clamp(l[i] >> 1, -32768, 32767);
        eqx_wl[eqd.wp][1] = (int16_t)eq_clamp(r[i] >> 1, -32768, 32767);
        m = (eqx_sin(eqd.ph1) * 265 + eqx_sin(eqd.ph2) * 40) >> 7;   /* Q8 samples at full depth */
        eqd.ph1 += 53567u;                          /* 0.55 Hz */
        eqd.ph2 += 633042u;                         /* 6.5 Hz */
        d = (529 << 8) + eqx_mul(m, eqd.wdp);
        di = (uint32_t)d >> 8;
        f = d & 255;
        i0 = (eqd.wp - di) & (XW_LEN - 1u);
        i1 = (eqd.wp - di - 1u) & (XW_LEN - 1u);
        a = (eqx_wl[i0][0] + (((eqx_wl[i1][0] - eqx_wl[i0][0]) * f) >> 8)) * 2;
        b = (eqx_wl[i0][1] + (((eqx_wl[i1][1] - eqx_wl[i0][1]) * f) >> 8)) * 2;
        l[i] += eqx_mul(a - l[i], eqd.ws);
        r[i] += eqx_mul(b - r[i], eqd.ws);
        eqd.wp = (eqd.wp + 1u) & (XW_LEN - 1u);
    }
}

/* Radio: a band-pass (Q 1.3; Muffled 500 Hz, Mid 1.2 kHz, Tinny 2.8 kHz), then tanh(3 x) x 0.55, in place of the sound */
static inline int32_t eqx_tanh3(int32_t x)
{
    int32_t ax = x < 0 ? -x : x, p = (3 * ax) >> 2, i = p >> 8, y;   /* EQ_TANH's index, Q8: tanh(i / 32) */
    y = i >= 128 ? 32767 : EQ_TANH[i] + (((EQ_TANH[i + 1] - EQ_TANH[i]) * (p & 255)) >> 8);
    y = (y * 18022) >> 15;                          /* x 0.55 */
    return x < 0 ? -y : y;
}
static void eqx_radio(int32_t *l, int32_t *r, uint32_t n, int on)
{
    int32_t v = eqx.v[PX_RADIO];
    const int32_t *c = EQ_BQ_BP[v < 34 ? 0 : v < 67 ? 1 : 2];
    uint32_t i;
    if (!eqd.rs)
        memset(eqd.rb, 0, sizeof eqd.rb);
    for (i = 0; i < n; i++) {
        int32_t a = eqx_tanh3(eqx_bq1(&eqd.rb[0], c, l[i])), b = eqx_tanh3(eqx_bq1(&eqd.rb[1], c, r[i]));
        eqd.rs = eqx_glide(eqd.rs, on ? 32768 : 0, XG30);
        l[i] += eqx_mul(a - l[i], eqd.rs);
        r[i] += eqx_mul(b - r[i], eqd.rs);
    }
}

/* the DJ filter: left a low-pass down, right a high-pass up, Q 2.5 (EQ_BQ_DJ); it glides a step a block through
 * its middle (no filter) */
static void eqx_dj(int32_t *l, int32_t *r, uint32_t n, int on)
{
    int32_t t = on ? (eqx.v[PX_DJF] + 100) / 5 : 20;
    if (eqd.dpos == 20 && t == 20) {
        eqd.dl[0][0] = l[n - 1u];
        eqd.dl[0][1] = l[n - 2u];
        eqd.dl[1][0] = r[n - 1u];
        eqd.dl[1][1] = r[n - 2u];
        return;
    }
    if (eqd.dpos == 20) {                           /* from rest: its memory as if it had been passing the sound */
        uint32_t c;
        for (c = 0; c < 2u; c++) {
            eqd.df[c].x1 = eqd.df[c].y1 = eqd.dl[c][0];
            eqd.df[c].x2 = eqd.df[c].y2 = eqd.dl[c][1];
        }
    }
    eqd.dpos += t > eqd.dpos ? 1 : t < eqd.dpos ? -1 : 0;
    eq_bq(&eqd.df[0], EQ_BQ_DJ[eqd.dpos], l, n);
    eq_bq(&eqd.df[1], EQ_BQ_DJ[eqd.dpos], r, n);
}

/* Tremolo: a square (after 40 Hz) between 0.1 and 1, in time with the song (1/4 .. 1/32) */
static void eqx_trem(int32_t *l, int32_t *r, uint32_t n, int on)
{
    uint32_t q = (uint32_t)eqx.v[PX_TREM] / 17u, step = eqp.step ? eqp.step : div_samples(EQ_DIV16), cyc, inc, ph, i;
    q = q > 5u ? 5u : q;
    cyc = step * EQX_TRB_N[q] / EQX_TRB_D[q];
    cyc = cyc ? cyc : 1u;
    inc = 0xFFFFFFFFu / cyc;
    ph = eqp.run ? (eqp.tick * step + eqp.acc) % cyc * inc : eqd.tph;
    for (i = 0; i < n; i++, ph += inc) {
        int32_t a, g;
        eqd.tlf += (((ph < 0x80000000u ? 32767 : -32767) - eqd.tlf) * 186) >> 15;
        eqd.tsh = eqx_glide(eqd.tsh, on ? 32768 : 0, XG30);
        a = (14746 * (32768 - eqd.tlf)) >> 15;      /* 0.45 (1 - the square) */
        g = 32768 - ((a * eqd.tsh) >> 15);
        l[i] = eqx_mul(l[i], g);
        r[i] = eqx_mul(r[i], g);
    }
    eqd.tph = ph;
}

/* Life's sound: each track's level is followed, and the others react to it a block late, by what they are (EQL_W):
 * the kit presses the Pad, Organ and Voices down (quieter and darker: they breathe with the groove), the Percussion
 * lifts the Mallet, the Pad lifts the other melodic tracks a little (a lift: a touch louder, never darker). Busy
 * neighbours push a track across the stereo field (even tracks one way, odd the other), and each melodic track
 * breathes by itself (a slow drift of its level). The kit and Percussion are moved only in the stereo field: their
 * sound is left alone, at no cost. The depth glides to the amount (0.3 s). Past 60 it grows faster, and every 4 bars a different track
 * leads each one (who moves whom changes). At rest (off, glided out) nothing runs and the pans are put back */
#define EQL_REF 14000                               /* a track's level that presses fully (a voice is 32768 at most) */
static const int16_t EQL_W[6][6] = {                /* source kind (row) on target kind, /256; < 0 lifts */
    /*          kit  mallet organ perc  pad  voices */
    /* kit */  {0,   110,   220,  70,   256, 200},
    /* mallet */ {0, 30,    50,   0,    80,  50},
    /* organ */ {0,  40,    30,   0,    90,  50},
    /* perc */ {0,   -110,  50,   0,    60,  30},
    /* pad */  {0,   -50,   -40,  0,    0,   -50},
    /* voices */ {0, 30,    30,   0,    50,  0}};
static const uint16_t EQL_LP[17] = {32768, 27478, 25149, 22567, 19885, 17240, 14738, 12449, 10411, 8634, 7111,
                                    5824,  4749,  3857,  3124,  2524,  2035};   /* one-pole low-pass, 16 kHz .. 450 Hz */
static struct {
    int32_t lv;                                     /* the depth now, Q15 */
    int32_t env[EQ_TRACKS];                         /* each track's level followed, Q15 of EQL_REF */
    int32_t g[EQ_TRACKS], y[EQ_TRACKS];             /* its gain now (Q15, 1.0 = 32768), its low-pass's output */
    int32_t br[EQ_TRACKS], bt[EQ_TRACKS];           /* its breath and where it drifts to, Q15 (-1 .. 1) */
    int32_t ps[EQ_TRACKS];                          /* the pressure on it, eased in over 10 ms (no click) */
    int8_t pan[EQ_TRACKS];                          /* its push across the stereo field now (a step a block) */
    uint32_t bn, rnd;                               /* samples to the next drift; the random numbers */
    uint8_t moved, seen;                            /* pans moved (to be put back); the tracks heard this block */
} eql = {.g = {32768, 32768, 32768, 32768}};
/* (no divide in the audio path: the FM-1's core divides slowly, and a 64-bit divide is a library call) */
static int32_t eql_fall(int32_t e, uint32_t n) { return e - (e * (int32_t)((n * 2536u) >> 8) >> 16); }   /* 150 ms:
                                                                                                * 2^24 / 6615 */
/* once a block, after the tracks (eq_pfx_master): the depth glides (0.3 s across), a silent track's level falls (it
 * was not followed: no sound, no block), the breath drifts on, and at rest the Mixer's pans come back */
static void eql_block(uint32_t n)
{
    int32_t tgt = eqx_on(PX_LIFE) ? eqx.v[PX_LIFE] * 328 : 0, st = (int32_t)((n * 634u) >> 8);   /* (0.3 s across) */
    uint32_t s;
    eql.lv = eqx_glide(eql.lv, tgt, st > 0 ? st : 1);
    for (s = 0; s < EQ_TRACKS; s++)
        if (!((eql.seen >> s) & 1u))
            eql.env[s] = eql_fall(eql.env[s], n);
    eql.seen = 0;
    if (!eql.lv && eql.moved) {
        for (s = 0; s < EQ_TRACKS; s++)
            trk[s].p[P_PAN] = (int16_t)eq_clamp(eqs.mix[s][MX_PAN] * 64 / 100, -64, 63);
        eql.moved = 0;
    }
    if (eql.bn <= n) {                              /* the breath: a new place to drift to, every 0.4 s */
        eql.bn = (uint32_t)FS * 2u / 5u;
        for (s = 0; s < EQ_TRACKS; s++) {
            eql.rnd = eql.rnd * 1664525u + 1013904223u;
            eql.bt[s] = (int32_t)(eql.rnd >> 16) - 32768;
        }
    } else {
        eql.bn -= n;
    }
}
static void eql_track(uint32_t t, int32_t *b, uint32_t n)
{
    int32_t d, p, lv, pk, g0, g1, a, off, base, push;
    uint32_t s, i, kt = EQ_INST[eqs.instr[t]].kind, lead;
    if (!eql.lv) {
        eql.g[t] = 32768;
        eql.env[t] = eql.ps[t] = eql.pan[t] = 0;
        return;
    }
    pk = eq_peak(b, n);                             /* this track, followed (fast up, 150 ms down) */
    pk = pk >= EQL_REF ? 32768 : pk * 2397 >> 10;   /* (x 32768 / EQL_REF) */
    eql.env[t] = pk > eql.env[t] ? pk : eql_fall(eql.env[t], n);
    eql.seen |= (uint8_t)(1u << t);
    lv = eql.lv > 19661 ? eql.lv + (eql.lv - 19661) * 3 / 2 : eql.lv;   /* past 60: faster, x 1.6 at 100 */
    lead = (t + 1u + (eqp.tick / 64u) % 3u) % EQ_TRACKS;   /* who leads this track, these 4 bars */
    p = 0;
    push = 0;
    for (s = 0; s < EQ_TRACKS; s++) {
        int32_t w;
        if (s == t || ((eqs.muted >> s) & 1u))
            continue;
        w = EQL_W[EQ_INST[eqs.instr[s]].kind][kt];
        if (s == lead && eql.lv > 19661)
            w += (eql.lv - 19661) * 5 >> 8;         /* (+1 at 100) */
        p += w * eql.env[s] >> 8;
        push += eql.env[s];
    }
    p = (int32_t)((int64_t)p * lv >> 15);           /* the pressure (< 0: a lift), Q15 */
    p = eq_clamp(p, -32768, 32768);
    {
        int32_t up = (int32_t)n * 74;               /* (10 ms across) */
        eql.ps[t] = p > eql.ps[t] + up ? eql.ps[t] + up : p;
        p = eql.ps[t];
    }
    eql.br[t] = eqx_glide(eql.br[t], eql.bt[t], (int32_t)n * 2);
    g1 = p > 0 ? 32768 - (p >> 1) : 32768 + (-p * 11 >> 5);   /* down to 0.5 (-6 dB), up to 1.34 (+2.5 dB) */
    if (kt != K_DRUM && kt != K_PERC)               /* the breath: +-1 dB at full depth (not the drums: they skip) */
        g1 += (int32_t)((int64_t)eql.br[t] * eql.lv >> 18);
    g0 = eql.g[t];
    eql.g[t] = g1;
    d = p > 0 ? p : 0;                              /* the low-pass: closed as it is pressed */
    i = (uint32_t)d >> 11;
    a = EQL_LP[i] + (int32_t)(((int32_t)EQL_LP[i < 16u ? i + 1u : 16u] - EQL_LP[i]) * (d & 2047) >> 11);
    {                                               /* the gain ramped over the block, the low-pass (when closing) */
        int32_t gs = n == 32u ? (g1 - g0) >> 5 : (g1 - g0) / (int32_t)n, g = g0, y = eql.y[t];
        if (a >= 32768 && g0 == 32768 && g1 == 32768) {
            y = b[n - 1u];                          /* untouched (the drums, nothing on them): no work */
        } else if (a < 32768) {
            for (i = 0; i < n; i++) {
                g += gs;
                y += (int32_t)((int64_t)(b[i] - y) * a >> 15);
                b[i] = eqx_mul(y, g);
            }
        } else {
            for (i = 0; i < n; i++) {
                g += gs;
                b[i] = eqx_mul(b[i], g);
            }
            y = b[n - 1u];
        }
        eql.y[t] = y;
    }
    base = eq_clamp(eqs.mix[t][MX_PAN] * 64 / 100, -64, 63);   /* the stereo: pushed away by busy neighbours */
    push = push > 32768 ? 32768 : push;
    off = (int32_t)((int64_t)push * lv >> 15) * 40 >> 15;      /* up to 40 of 64 (60 past 60) */
    if (((t + eqp.tick / 64u) & 1u))
        off = -off;
    eql.pan[t] = (int8_t)(eql.pan[t] + (off > eql.pan[t]) - (off < eql.pan[t]));   /* (a step a block: 1.4 k a second) */
    trk[t].p[P_PAN] = (int16_t)eq_clamp(base + eql.pan[t], -64, 63);
    eql.moved = 1;
}

/* Wash's level: every track thrown into the reverb at once can come out louder than the song was (how much depends
 * on the song's sends and its reverb), so while Wash is in, the output is held to the dry mix's level as it was
 * (before Wash's duck): both followed (~0.75 s), and when the output is over, its gain steps down (6 dB in ~0.2 s, to
 * -12 dB at most); under, or Wash let go, it steps back up (half as fast). Never louder, never pumped by a hit */
static struct { uint64_t ed, eo; int32_t g; } eqw = {0, 0, 32768};
static inline uint32_t eqw_sq(int32_t x)            /* (x / 16)^2, below 2^31 */
{
    x = eq_clamp(x >> 4, -46340, 46340);
    return (uint32_t)(x * x);
}

/* the master (eq_fx.c eq_master_fx): l / r the dry mix, wet the buses' return (summed in here: 0 after) */
static void eq_pfx_master(int32_t *l, int32_t *r, int32_t *wet, uint32_t n)
{
    uint32_t h = eqx.held, i, act;
    int32_t t, g, g1, gs;
    uint64_t ed = 0, eo = 0;
    eql_block(n);                                   /* Life: once a block */
    t = (h >> PX_WASH) & 1u ? 32768 - 24576 * eqx.v[PX_WASH] / 100 : 32768;   /* Wash: 1 - 0.75 x Size */
    act = ((h >> PX_WASH) & 1u) || eqd.wd != 32768;
    g = eqw.g;
    if (act && eqw.eo > eqw.ed)
        g1 = g > 8256 ? g - 64 : 8192;
    else if (!act || eqw.eo < eqw.ed - (eqw.ed >> 4))
        g1 = g < 32736 ? g + 32 : 32768;
    else
        g1 = g;
    gs = n == 32u ? (g1 - g) >> 5 : (g1 - g) / (int32_t)n;
    for (i = 0; i < n; i++) {
        ed += eqw_sq(l[i]) + (uint64_t)eqw_sq(r[i]);
        eqd.wd = eqx_glide(eqd.wd, t, XG30);
        if (eqd.wd != 32768) {
            l[i] = eqx_mul(l[i], eqd.wd);
            r[i] = eqx_mul(r[i], eqd.wd);
        }
        l[i] += wet[i];
        r[i] += wet[i];
        wet[i] = 0;
        if (g != 32768 || g1 != 32768) {
            g += gs;
            l[i] = eqx_mul(l[i], g);
            r[i] = eqx_mul(r[i], g);
        }
        if (act)
            eo += eqw_sq(l[i]) + (uint64_t)eqw_sq(r[i]);
    }
    eqw.g = g1;
    eqw.ed += (ed >> 10) - (eqw.ed >> 10);          /* (~0.75 s: a bar's swell, not a hit) */
    eqw.eo = act ? eqw.eo + (eo >> 10) - (eqw.eo >> 10) : eqw.ed;
    if (((h >> PX_WOB) & 1u) || eqd.ws)
        eqx_wobble(l, r, n, (h >> PX_WOB) & 1u);
    if (((h >> PX_RADIO) & 1u) || eqd.rs)
        eqx_radio(l, r, n, (h >> PX_RADIO) & 1u);
    eqx_dj(l, r, n, (h >> PX_DJF) & 1u);
    if (((h >> PX_TREM) & 1u) || eqd.tsh)
        eqx_trem(l, r, n, (h >> PX_TREM) & 1u);
    eqx_buf(l, r, n);
}

/* Echo throw and Wash: the delay's feedback and the reverb's size while held (Felucca's ECHO THROW makes it 0.7 at
 * least); the Mixer's otherwise */
static void eq_bus_live(void)
{
    int32_t fb = eqs.bus[BUS_FB] * 120 / 95, sz = eqs.bus[BUS_RSIZE];
    if (eqx_on(PX_ECHO)) {
        int32_t e = (20 + 70 * eqx.v[PX_ECHO] / 100) * 1425 / 1000;   /* 0.2 .. 0.9 as G_DFDBK (x 230, Q15) */
        e = e > 120 ? 120 : e;
        fb = e > fb ? e : fb;
    }
    if (eqx_on(PX_WASH) && eqx.v[PX_WASH] > sz)
        sz = eqx.v[PX_WASH];
    song.g[G_DFDBK] = (int16_t)fb;
    song.g[G_RSIZE] = (int16_t)(sz * 127 / 100);
}

/* ------------------------------------------------------------ the ISR's turn --- */
/* each block (eq_play.c eq_play_block, after the step moved on): the recording played and recorded at the step
 * playing, the effects pressed and let go */
static void eqx_block(void)
{
    uint32_t k = eqx.keys, h, pr, rl, e, vr = eqx.vrec;
    int rec = eqp.run && !eqp.solo;
    if (eqx.clear) {
        eqx.nev = eqx.ai = 0;
        eqx.aon = 0;
        eqx.clear = 0;
    }
    if (rec && (eqx.fresh || eqp.tick != eqx.tk)) {   /* a step begins: what the recording has at it */
        eqx.fresh = 0;
        eqx.tk = eqp.tick;
        while (eqx.ai < eqx.nev && eqx_ev[eqx.ai].t <= eqp.tick)
            eqx_apply(&eqx_ev[eqx.ai++]);
    }
    if (rec && eqx.arm) {
        for (e = 0; e < PX_N; e++)
            if (((k ^ eqx.pkeys) >> e) & 1u)
                eqx_rec(eqp.tick, (k >> e) & 1u ? XE_ON : XE_OFF, e, 0);
        if (vr)
            eqx_rec(eqp.tick, XE_VAL, vr - 1u, eqx.v[vr - 1u]);
    }
    if (vr)
        eqx.vrec = 0;
    eqx.pkeys = (uint16_t)k;
    h = k | eqx.aon;
    pr = h & ~(uint32_t)eqx.prev;
    rl = eqx.prev & ~h;
    for (e = 0; e < PX_N; e++) {
        if ((pr >> e) & 1u) {
            eqx.ord[e] = ++eqx.seq;
            eqx.last = (uint8_t)e;
            if (e == PX_REP)
                eqx.rep_at = eqp.tick / eqx_rep_len() * eqx_rep_len();
            else if (e >= PX_FILL && e <= PX_FILL3)
                eqx.fill_at = eqp.tick;
            else if (e == PX_FRZ) {
                if (eqd.tape) {
                    eqd.tape = 0;
                    eqd.tg = 0;
                }
                eqx_grab();
            } else if (e == PX_TAPE) {
                eqx_tape();
            }
        }
        if ((rl >> e) & 1u) {
            if (e == PX_FRZ) {
                eqd.lp[0].gt = 0;
                eqd.lp[0].gs = XF600;
            } else if (e == PX_TAPE && eqd.tape) {
                eqd.tape = 0;
                eqd.tg = 0;
            }
        }
    }
    if (((h >> PX_FRZ) & 1u) && eqd.lp[0].gt && eqx.v[PX_FRZ] != eqd.fv)
        eqx_grab();                                 /* (its length turned: a new slice) */
    eqx.prev = (uint16_t)h;
    eqx.held = (uint16_t)h;
    perf_held = (perf_held & ~(PF_BIT(PF_RTHR) | PF_BIT(PF_ETHR))) | ((h >> PX_WASH) & 1u ? PF_BIT(PF_RTHR) : 0u) |
                ((h >> PX_ECHO) & 1u ? PF_BIT(PF_ETHR) : 0u);
    eq_bus_live();
}
