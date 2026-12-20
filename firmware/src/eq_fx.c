/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: the track effects. Each track: its two FX pages (Track FX 1, 2: Tremolo, Drive, Phaser or Chorus), then
 * the Mixer's compressor / limiter and EQ. fx.c mix_part calls eq_track_fx on each part's block (#ifdef EQUATOR) after
 * Felucca's own DIST, INSERT and SLICER, before its level, pan and sends. Each stage costs nothing while it is off or
 * at rest. The tables come from tools/gen_eq_tables.py (build/gen/eq_tables.h): no maths library. The settings are
 * eqs.tfx, eqs.tfp, eqs.mix and eqs.eq (eq_song.c). */
#include "eq_tables.h"

static void eq_pfx_master(int32_t *l, int32_t *r, int32_t *wet, uint32_t n);   /* eq_pfx.c: the performance effects */
static void eq_bus_live(void);
static void eql_track(uint32_t t, int32_t *b, uint32_t n);   /* eq_pfx.c: Life, the tracks moving each other */

static const char *const EQ_TRS[9] = {"1/1", "1/2", "1/4", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
static const uint8_t EQ_TRB_N[9] = {4, 2, 1, 2, 1, 1, 1, 1, 1}, EQ_TRB_D[9] = {1, 1, 1, 3, 2, 3, 4, 6, 8};   /* beats a cycle */
static const char *const EQ_TSH[4] = {"Sine", "Triangle", "Square", "Ramp"};
static const uint16_t EQ_EQF[8] = {200, 300, 500, 800, 1200, 2000, 3000, 5000};

/* a biquad's state; e: the remainder its last output's >> 28 dropped, added to the next (error feedback, as fx.c
 * dc_block). Truncating without it leaves a dead band: a low shelf's poles near DC can hold an offset of a thousand
 * or more after a sound, which steps when the sound changes (thumps, and tails out of Felucca's DC blocker) */
typedef struct { int32_t x1, x2, y1, y2, e; } eq_bq_t;
typedef struct {
    int32_t env;                     /* the level followed (a voice's full scale 32768) */
    int32_t gc;                      /* the gain last block, Q16 */
    int32_t gr16;                    /* its gain reduction, dB x 16 (the Mixer shows it) */
} eq_cmp_t;
static struct {
    eq_bq_t bq[3];                   /* the Mixer's EQ: low, mid, high */
    eq_cmp_t mc;                     /* the Mixer: its compressor / limiter */
} eqfx[EQ_TRACKS];
typedef struct {                     /* an FX page's effect's state */
    uint32_t ph;                     /* the LFO's phase */
    int32_t lf;                      /* the tremolo's LFO after the 40 Hz smoothing, Q15 */
    int32_t ax[4], ay[4], fb;        /* the phaser's all-passes, its last output (the feedback) */
} eq_fs_t;
static eq_fs_t eqfs[EQ_TRACKS][2];
#define EQ_CHL 512u                  /* the chorus's line: 11.6 ms (one a track: its first Chorus page) */
static int16_t eq_chl[EQ_TRACKS][EQ_CHL];
static uint16_t eq_chw[EQ_TRACKS];
static const char *const EQ_TFXN[TFX_N] = {"Tremolo", "Drive", "Phaser", "Chorus"};
static const uint8_t EQ_RATE10[9] = {1, 2, 3, 5, 8, 12, 20, 30, 50};   /* the Phaser's and Chorus's rates, 0.1 Hz */
static const char *const EQ_RATEN[9] = {"0.1 Hz", "0.2 Hz", "0.3 Hz", "0.5 Hz", "0.8 Hz", "1.2 Hz", "2 Hz", "3 Hz",
                                        "5 Hz"};
static struct {
    eq_cmp_t c;                      /* the Master channel: its compressor / limiter, */
    eq_bq_t bq[2][3];                /* its EQ, L R */
    eq_bq_t lp[2];                   /* the prototype's last low-pass (8.5 kHz), L R */
    int32_t pk[2];                   /* its meters' peaks (the UI reads and clears them, as Felucca's t->peak) */
} eqm;

static void eq_bq(eq_bq_t *s, const int32_t *c, int32_t *b, uint32_t n)   /* a biquad, Q28, direct form I */
{
    int32_t x1 = s->x1, x2 = s->x2, y1 = s->y1, y2 = s->y2, e = s->e;
    uint32_t i;
    for (i = 0; i < n; i++) {
        int32_t x = b[i], y;
        int64_t a = (int64_t)c[0] * x + (int64_t)c[1] * x1 + (int64_t)c[2] * x2 - (int64_t)c[3] * y1 - (int64_t)c[4] * y2 + e;
        y = (int32_t)(a >> 28);
        e = (int32_t)(a - ((int64_t)y << 28));
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        b[i] = y;
    }
    s->x1 = x1;
    s->x2 = x2;
    s->y1 = y1;
    s->y2 = y2;
    s->e = e;
}

static int32_t eq_db16(uint32_t x)                  /* 16 x the dB of x over 32768 (x > 0) */
{
    uint32_t e = 31u - (uint32_t)__builtin_clz(x), f = e >= 6u ? (x >> (e - 6u)) & 63u : (x << (6u - e)) & 63u;
    int32_t l2 = (int32_t)(e << 16) + (int32_t)EQ_LOG2[f] - (15 << 16);   /* log2(x / 32768), Q16 */
    return (l2 >> 4) * 9633 / 409600;               /* x 6.0206 dB, x 16 (no 64-bit divide in the firmware) */
}
static uint32_t eq_gain16(int32_t db16)             /* the linear gain of 16 x dB, Q16 (-96 .. +48 dB) */
{
    int32_t l, e;
    db16 = db16 < -1536 ? -1536 : db16 > 768 ? 768 : db16;
    l = db16 * 6804 / 10;                           /* log2, Q16: 65536 / (16 x 6.0206) */
    uint32_t v;
    l = l < -(16 << 16) ? -(16 << 16) : l > (8 << 16) ? (8 << 16) : l;
    e = l >> 16;                                    /* (floor) */
    v = EQ_EXP2[(l & 0xFFFF) >> 10];
    return e >= 0 ? v << e : v >> -e;
}

static int32_t eq_peak(const int32_t *b, uint32_t n)
{
    int32_t pk = 0;
    uint32_t i;
    for (i = 0; i < n; i++) {
        int32_t v = b[i] < 0 ? -b[i] : b[i];
        pk = v > pk ? v : pk;
    }
    return pk;
}
/* a compressor's gain for this block (Q16; c->gc keeps the last, to ramp from), from the block's peak pk: threshold and
 * knee in dB x 16, slope 1 - 1 / ratio (Q15), attack in tenths of a ms (0: at once), release in ms */
static int32_t eq_cmp_gain(eq_cmp_t *c, int32_t pk, uint32_t n, int32_t thr16, int32_t slope, int32_t knee16,
                           uint32_t atk10, uint32_t rel)
{
    uint32_t atk = atk10 ? n * 327680u / atk10 / (uint32_t)(FS / 1000) : 32768u;   /* n / (FS x attack), Q15 */
    int32_t over, gr, h = knee16 / 2;
    atk = atk > 32768u ? 32768u : atk;
    if (pk > c->env)
        c->env += (int32_t)(((int64_t)(pk - c->env) * (int32_t)atk) >> 15);
    else
        c->env += (int32_t)(((int64_t)(pk - c->env) * (int32_t)(n * 32768u / (rel * (uint32_t)(FS / 1000)))) >> 15);
    over = c->env > 0 ? eq_db16((uint32_t)c->env) - thr16 : -9999;
    if (over <= -h)
        gr = 0;
    else if (over < h)
        gr = (slope * (over + h) * (over + h) / (2 * knee16)) >> 15;
    else
        gr = (slope * (over < 2000 ? over : 2000)) >> 15;
    c->gr16 = gr;
    return (int32_t)eq_gain16(-gr);
}

/* Tremolo (p: shape, time, amount): 1 - amount / 2 + amount / 2 x the LFO; locked to the song position while playing */
static void eq_trem(eq_fs_t *st, const int8_t *p, int32_t *b, uint32_t n)
{
    uint32_t spd = (uint32_t)p[1] % 9u, step = div_samples(EQ_DIV16), cyc, inc, ph, i;
    int32_t dh = p[2] * 16384 / 100, lf = st->lf;
    cyc = 4u * step * EQ_TRB_N[spd] / EQ_TRB_D[spd];   /* samples a cycle */
    cyc = cyc ? cyc : 1u;
    inc = 0xFFFFFFFFu / cyc;
    if (eqp.run) {
        ph = (eqp.tick * step + eqp.acc) % cyc * inc;
    } else {
        ph = st->ph;
    }
    for (i = 0; i < n; i++, ph += inc) {
        int32_t v, g;
        switch (p[0] & 3) {
        case 0: v = EQ_SIN[ph >> 24]; break;
        case 1: v = (int32_t)(ph >> 16); v = v < 32768 ? 2 * v - 32768 : 98303 - 2 * v; break;
        case 2: v = ph < 0x80000000u ? 32767 : -32767; break;
        default: v = (int32_t)(ph >> 16) - 32768;
        }
        lf += ((v - lf) * 186) >> 15;               /* 40 Hz */
        g = 32768 - dh + ((dh * lf) >> 15);
        b[i] = (int32_t)(((int64_t)b[i] * g) >> 15);
    }
    st->ph = ph;
    st->lf = lf;
}

/* Phaser (p: feedback, rate, amount): 4 first-order all-passes swept 200 Hz .. 2 kHz (exponentially) by a sine, the
 * last one's output fed back (feedback 90: 0.7, so the peaks stay below 3 x the input); the dry and the swept mixed
 * (amount 100: half each, the deepest notches) */
static void eq_phaser(eq_fs_t *st, const int8_t *p, int32_t *b, uint32_t n)
{
    uint32_t inc = (uint32_t)EQ_RATE10[(uint32_t)p[1] % 9u] * (0xFFFFFFFFu / (uint32_t)FS / 10u), i, k;
    int32_t u = (EQ_SIN[st->ph >> 24] + 32768) >> 1, w, a, fb = p[0] * 255, m = p[2] * 16384 / 100;
    w = (int32_t)((200u * eq_gain16(u * 320 / 32768) >> 16) * 2334u / 1000u);   /* pi f / FS, Q15 (f: 200 x 10^u) */
    a = (32768 - w) * 32768 / (32768 + w);         /* the all-passes' coefficient, Q15 (one a block) */
    for (i = 0; i < n; i++) {
        int32_t x = b[i], y = x + (int32_t)(((int64_t)st->fb * fb) >> 15);
        for (k = 0; k < 4u; k++) {
            int32_t o = st->ax[k] + (int32_t)(((int64_t)(st->ay[k] - y) * a) >> 15);
            st->ax[k] = y;
            st->ay[k] = o;
            y = o;
        }
        st->fb = y;
        b[i] = x + (int32_t)(((int64_t)(y - x) * m) >> 15);
    }
    for (k = 0; k < n; k++)
        st->ph += inc;
}

/* Chorus (p: depth, rate, amount): the track through a line read 2 .. 10 ms back (6 ms +- 4 x depth), swung by a
 * sine; the dry and the delayed mixed (amount 100: half each) */
static void eq_chorus(uint32_t t, eq_fs_t *st, const int8_t *p, int32_t *b, uint32_t n)
{
    uint32_t inc = (uint32_t)EQ_RATE10[(uint32_t)p[1] % 9u] * (0xFFFFFFFFu / (uint32_t)FS / 10u), i, w = eq_chw[t];
    int32_t dep = p[0] * 176 / 100, m = p[2] * 16384 / 100;
    int16_t *ln = eq_chl[t];
    for (i = 0; i < n; i++, st->ph += inc) {
        int32_t x = b[i], d = (265 << 8) + ((dep * EQ_SIN[st->ph >> 24]) >> 7), r, y0, y1, y;
        ln[w] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        r = (int32_t)w - (d >> 8);
        y0 = ln[(uint32_t)r & (EQ_CHL - 1u)];
        y1 = ln[(uint32_t)(r - 1) & (EQ_CHL - 1u)];
        y = y0 + (((y1 - y0) * (d & 255)) >> 8);
        b[i] = x + (int32_t)(((int64_t)(y - x) * m) >> 15);
        w = (w + 1u) & (EQ_CHL - 1u);
    }
    eq_chw[t] = (uint16_t)w;
}

/* the Mixer's EQ on one channel's buffer (e: EQB_*) */
static void eq_eq(eq_bq_t *bq, const int8_t *e, int32_t *b, uint32_t n)
{
    if (e[EQB_LOW])
        eq_bq(&bq[0], EQ_BQ_LOW[e[EQB_LOW] + 12], b, n);
    if (e[EQB_MID])
        eq_bq(&bq[1], EQ_BQ_MID[(uint32_t)e[EQB_FREQ] & 7u][e[EQB_MID] + 12], b, n);
    if (e[EQB_HIGH])
        eq_bq(&bq[2], EQ_BQ_HIGH[e[EQB_HIGH] + 12], b, n);
}

/* Drive (EQUATOR's; not in the prototype): tanh(k x) / tanh(k / 4) / 4, k = 1 + 9 x Amount (x: 1 at REF). A voice at
 * a quarter of REF keeps its level; quieter ones come up, louder ones round off */
static int32_t eq_tanh_q8(int32_t p)                /* tanh(p / 8192), Q15 (p: the table's index, Q8) */
{
    int32_t idx = p >> 8;
    return idx >= 128 ? 32767 : EQ_TANH[idx] + (((EQ_TANH[idx + 1] - EQ_TANH[idx]) * (p & 255)) >> 8);
}
static void eq_drive(int32_t a, int32_t *b, uint32_t n)
{
    const int32_t REF = 49152;                      /* (the Comp's full scale) */
    int32_t kq8 = 256 + 2304 * a / 100, m, sc;
    uint32_t i;
    m = kq8 * 128 / 3;                              /* |x| m >> 16: k |x| / REF, the table's index (Q8) */
    sc = (int32_t)((uint32_t)(REF / 4) * 32768u / (uint32_t)eq_tanh_q8(kq8 * 8));   /* REF / 4 over tanh(k / 4) */
    for (i = 0; i < n; i++) {
        int32_t x = b[i], ax = x < 0 ? -x : x, y;
        y = eq_tanh_q8((int32_t)(((int64_t)ax * m) >> 16));
        y = (int32_t)(((int64_t)y * sc) >> 15);
        b[i] = x < 0 ? -y : y;
    }
}

/* the Mixer's compressor / limiter (the prototype's one knob: threshold -30 dB x a, ratio 1 + 19 a^2, a 6 dB knee,
 * attack 12 ms x (1 - a), release 180 ms; a make-up gain as the browser's own: 0.6 of the reduction at full scale) */
static int32_t eq_mcmp_gain(eq_cmp_t *c, int32_t a, int32_t pk, uint32_t n, uint32_t *mk)
{
    int32_t thr16 = -30 * 16 * a / 100, slope = 19 * a * a * 2048 / (10000 + 19 * a * a) * 16, g;
    g = eq_cmp_gain(c, pk, n, thr16, slope, 96, (uint32_t)(120 * (100 - a) / 100), 180u);
    *mk = eq_gain16(6 * ((-thr16 * slope) >> 15) / 10);
    return g;
}
static void eq_gain_ramp(int32_t *b, uint32_t n, int32_t g0, int32_t g1, uint32_t mk)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        int32_t g = g0 + (g1 - g0) * (int32_t)i / (int32_t)n;
        int32_t x = (int32_t)(((int64_t)b[i] * g) >> 16);
        b[i] = (int32_t)(((int64_t)x * mk) >> 16);
    }
}

/* the Master channel (fx.c mix_block, before Felucca's MASTER and limiter): the dry mix and the buses' return
 * summed through the performance effects (eq_pfx.c), then pan, level, compressor / limiter (the prototype's order) */
static void eq_master_fx(int32_t *l, int32_t *r, int32_t *wet, uint32_t n)
{
    const int8_t *m = eqs.mix[EQ_MASTER];
    int32_t lv = m[MX_LVL] <= -41 ? 0 : LEVEL_Q12[112 + 2 * m[MX_LVL]], p = m[MX_PAN];
    int32_t gl = p > 0 ? (100 - p) * lv / 100 : lv, gr = p < 0 ? (100 + p) * lv / 100 : lv, pl = 0, pr = 0;
    uint32_t i;
    eq_pfx_master(l, r, wet, n);
    for (i = 0; i < n; i++) {
        l[i] = (int32_t)(((int64_t)l[i] * gl) >> 12);
        r[i] = (int32_t)(((int64_t)r[i] * gr) >> 12);
    }
    if (m[MX_CMP] > 0) {
        int32_t a = eq_peak(l, n), b = eq_peak(r, n), g0 = eqm.c.gc, g1;
        uint32_t mk;
        g1 = eq_mcmp_gain(&eqm.c, m[MX_CMP], a > b ? a : b, n, &mk);
        eqm.c.gc = g1;
        eq_gain_ramp(l, n, g0, g1, mk);
        eq_gain_ramp(r, n, g0, g1, mk);
    } else {
        eqm.c.gr16 = 0;
    }
    eq_eq(eqm.bq[0], eqs.eq[EQ_MASTER], l, n);      /* the Master's EQ (after its compressor: the page order) */
    eq_eq(eqm.bq[1], eqs.eq[EQ_MASTER], r, n);
    eq_bq(&eqm.lp[0], EQ_BQ_MASTER, l, n);           /* (the prototype's output: everything through it) */
    eq_bq(&eqm.lp[1], EQ_BQ_MASTER, r, n);
    pl = eq_peak(l, n);
    pr = eq_peak(r, n);
    eqm.pk[0] = pl > eqm.pk[0] ? pl : eqm.pk[0];
    eqm.pk[1] = pr > eqm.pk[1] ? pr : eqm.pk[1];
    for (i = 0; i < n && eqk.amp > 16; i++) {           /* the recording's click (eq_play.c): past the effects and
                                                     * the meters; 1.5 kHz on the bar, 1 kHz on the beats */
        int32_t v = (EQ_SIN[eqk.ph >> 24] * eqk.amp) >> 15;
        l[i] += v;
        r[i] += v;
        eqk.ph += eqk.inc;
        eqk.amp -= (eqk.amp >> 8) + 1;                 /* (+1: down to nothing) */
    }
}

/* the Mixer's settings into Felucca's: each track's LEVEL (dB = (v - 112) / 2), PAN and sends; the reverb bus (its
 * TYPE, SIZE, DAMP) and the delay (TIME, FDBK, COLR). Felucca's stand-ins: Plate is its HALL; the delay types are its
 * COLR (Tape dark, Ping between, Digital bright: no ping-pong yet, as the prototype) */
static const char *const EQ_RTYPE[4] = {"Hall", "Room", "Plate", "Spring"};
static const uint8_t EQ_RTYPE_F[4] = {2, 0, 2, 1};
static const char *const EQ_DTYPE[3] = {"Tape", "Digital", "Ping"};
static const uint8_t EQ_DCOLOR[3] = {40, 127, 85};
#define EQ_NDTIME 12u
static const char *const EQ_DTIME[EQ_NDTIME] = {"1/32", "1/16t", "1/16", "1/8t", "1/16d", "1/8", "1/8d", "1/4", "1/4d",
                                               "1/2", "1 bar", "2 bars"};
static const uint8_t EQ_DTIME_F[EQ_NDTIME] = {3, 5, 2, 4, 11, 1, 10, 0, 12, 6, 7, 8};   /* params.c N_DTIME */
static void eq_mix_apply(void)
{
    uint32_t t;
    for (t = 0; t < EQ_TRACKS; t++) {
        const int8_t *m = eqs.mix[t];
        int16_t *p = trk[t].p;
        p[P_LEVEL] = (int16_t)(m[MX_LVL] <= -41 ? 0 : 112 + 2 * m[MX_LVL]);
        p[P_PAN] = (int16_t)eq_clamp(m[MX_PAN] * 64 / 100, -64, 63);
        p[P_REV] = (int16_t)(m[MX_REV] * 127 / 100);
        p[P_DLY] = (int16_t)(m[MX_DLY] * 127 / 100);
    }
    song.g[G_RTYPE] = EQ_RTYPE_F[eqs.bus[BUS_RTYPE] & 3];
    song.g[G_RDAMP] = (int16_t)(eqs.bus[BUS_RDAMP] * 127 / 100);
    song.g[G_DTIME] = EQ_DTIME_F[(uint32_t)eqs.bus[BUS_DTIME] % EQ_NDTIME];
    eq_bus_live();                                  /* the size and the feedback (Wash, Echo throw held: more) */
    song.g[G_DCOLOR] = EQ_DCOLOR[(uint32_t)eqs.bus[BUS_DTYPE] % 3u];
}

static void eq_track_fx(track_t *tr, int32_t *b, uint32_t n)
{
    uint32_t t = (uint32_t)(tr - trk);
    const int8_t *f;
    if (t >= EQ_TRACKS)
        return;
    {                                               /* the FX pages, in order: each on what the pages before made */
        uint32_t s, chorus = 0;
        for (s = 0; s < 2u; s++) {
            uint32_t ty = eqs.tfx[t][s] % TFX_N;
            const int8_t *p = eqs.tfp[t][s][ty];
            if (!p[EQ_TFX_ON])
                continue;
            if (ty == TFX_TREM && p[2] > 0)
                eq_trem(&eqfs[t][s], p, b, n);
            else if (ty == TFX_DRIVE && p[2] > 0)
                eq_drive(p[2], b, n);
            else if (ty == TFX_PHASER && p[2] > 0)
                eq_phaser(&eqfs[t][s], p, b, n);
            else if (ty == TFX_CHORUS && p[2] > 0 && !chorus++)   /* (one line a track: a second Chorus rests) */
                eq_chorus(t, &eqfs[t][s], p, b, n);
        }
    }
    f = eqs.mix[t];                                 /* the Mixer: compressor / limiter (then Felucca's pan and level:
                                                     * the prototype's order) */
    if (f[MX_CMP] > 0) {
        int32_t g0 = eqfx[t].mc.gc, g1;
        uint32_t mk;
        g1 = eq_mcmp_gain(&eqfx[t].mc, f[MX_CMP], eq_peak(b, n), n, &mk);
        eqfx[t].mc.gc = g1;
        eq_gain_ramp(b, n, g0, g1, mk);
    } else {
        eqfx[t].mc.gr16 = 0;
    }
    eq_eq(eqfx[t].bq, eqs.eq[t], b, n);             /* the Mixer's EQ (after its compressor: the page order) */
    eql_track(t, b, n);                             /* Life (a performance effect): the others move it */
}
