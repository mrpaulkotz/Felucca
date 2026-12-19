/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: our instruments, an engine on Felucca's voices (engines.c ENGINES[], #ifdef EQUATOR). It plays the
 * patches tools/gen_eq_patches.py transcribes from the prototype's voice() (build/gen/eq_patches.h): each a few ops,
 * an oscillator or noise with a gliding pitch, a gain envelope, up to two filters, into the patch's bus (two filters
 * more) or straight out. Felucca does the rest: voices, the Env page's ADSR on top (as the prototype's), level, pan,
 * the sends. The prototype's velocity curve ((v / 100)^1.5 x 1.25) in place of Felucca's linear one.
 * P_E0 is the instrument, P_E1 the variation (A); a drum or percussion lane is the note - 36 (eq_play.c), and its
 * hit's pitch (semitones) is eqe_pitch at the note-on: it moves the ops' pitches and their own filters.
 * The pitches, envelopes and filters move once a control block (32 samples), the gains glide across it.
 * For Pad and Voices a patch can also have: a waveshaper on its bus (Web Audio's WaveShaper: the input clipped to
 * +-1, then the curve) with a gain after it; up to four bus filters, peaking ones too; a modulation LFO (sine, saw or
 * square) that moves the level (of every op, or of the bus after its filters) and the bus filters' pitch (fmask),
 * with a pitch envelope of its own for those filters; vibrato that fades in after a delay. */

typedef struct { uint8_t k; int16_t n; int32_t v, m; } eqs_seg_t;     /* a segment: kind, blocks, target, Q30 x */
typedef struct { uint8_t t, abs; int16_t p, k, cap, g; } eqs_flt_t;   /* a filter: F_*, Hz or a ratio of the note
                                                                       * (pitch 1/16 st), damping Q12, a top, a
                                                                       * peaking filter's gain - 1 (Q12) */
typedef struct {
    uint8_t wave, bus, nf, pabs;
    int16_t p0;                                                       /* pitch: 1/16 st, of the note or MIDI */
    uint16_t pseg, gseg;
    int32_t vib, fine;                                                /* vibrato depth, detune: Q16 ratios */
    eqs_flt_t f[2];
} eqs_op_t;
typedef struct {
    uint8_t op0, nop, nbus;
    uint32_t vrate;                                                   /* vibrato rate: phase a block */
    eqs_flt_t f[4];                                                   /* the bus filters */
    uint8_t lw, amw, fmask, shp;     /* the LFO's wave (EL_*), its level target (EA_*), bus filters it moves (bits),
                                      * the waveshaper (0 none, else EQS_SHP[shp - 1]) */
    uint32_t lrate;                                                   /* the LFO's rate: phase a block */
    int16_t adc, adep, fdep;         /* level = adc + adep x LFO (Q15); filters + fdep x LFO (1/16 st) */
    int16_t sgain;                                                    /* after the waveshaper, Q15 */
    uint16_t fseg;                   /* the bus filters' pitch envelope (1/16 st; 0xFFFF none) */
    uint16_t vdel, vrise;            /* vibrato: silent for vdel blocks, then up to full over vrise */
} eqs_patch_t;
enum { EW_SIN, EW_TRI, EW_SAW, EW_SQR, EW_NOISE };
enum { EF_NONE, EF_LP, EF_BP, EF_HP, EF_PK };
enum { EL_SIN, EL_SAW, EL_SQR };
enum { EA_NONE, EA_OPS, EA_BUS };
enum { ES_LIN, ES_EXP, ES_HOLD, ES_STAY, ES_END };
#include "eq_patches.h"
static int8_t eqe_pitch;                                              /* the next drum hit's pitch (eq_play.c sets it) */

typedef struct {
    uint32_t ph;
    int32_t p, ps;                   /* pitch (1/16 st Q8, of the note or MIDI), its step a block */
    int32_t g, gs, g0;               /* gain (Q15 << 8), its step a block, last block's (Q15) */
    uint16_t pi, pn, gi, gn;         /* the segments playing and their blocks left (0: entering) */
    int32_t nz;                      /* noise */
    uint8_t done;
    tsvf_t c[2];
    int32_t z[2][2];
} eqo_t;
typedef struct {
    eqo_t o[EQS_MAXOP];
    tsvf_t bc[4];
    int32_t bz[4][2];
    uint32_t lph;                    /* the vibrato's phase */
    uint32_t mph;                    /* the modulation LFO's phase */
    int32_t am0;                     /* its level last block (Q15) */
    int32_t fp, fps;                 /* the bus filters' pitch envelope (Q8 of 1/16 st), its step */
    uint16_t fi, fn, age;            /* its segment and blocks left; blocks since the note-on */
    int32_t vg;                      /* the velocity's correction, Q12 */
    int32_t dp;                      /* a drum hit's pitch, 1/16 st */
    uint8_t pat, live;
} eqv_t;
typedef struct { eqv_t v[NVOICE]; } eqe_mem_t;
ENG_MEM_FITS("EQUATOR", sizeof(eqe_mem_t));
#define EQE(t) (&((eqe_mem_t *)ENG_MEM((uint32_t)((t) - trk)))->v[0])

/* a filter's coefficients for the note (pitch16), moved by dp (1/16 st): its cutoff index (dsp.c SVF_G: 30 Hz .. 16
 * kHz over 0..127) */
static void eqe_coef(tsvf_t *c, const eqs_flt_t *f, int32_t note16, int32_t dp)
{
    int32_t p = (f->abs ? f->p : note16 + f->p) + dp;
    if (f->cap && p > f->cap)
        p = f->cap;
    tsvf_coef_k(c, (p - 360) * 299 / 16, f->k);
}
/* a sample through filter f: low-, band- (unity at its centre, Web Audio's) or high-pass */
static inline int32_t eqe_svf(const tsvf_t *c, const eqs_flt_t *f, int32_t in, int32_t *z)
{
    int32_t v3 = in - z[1], v1 = (c->a1 * z[0] + c->a2 * v3) >> 13, v2 = z[1] + ((c->a2 * z[0] + c->a3 * v3) >> 13);
    z[0] = clamp(2 * v1 - z[0], -150000, 150000);
    z[1] = clamp(2 * v2 - z[1], -150000, 150000);
    if (f->t == EF_LP)
        return v2;
    if (f->t == EF_BP)
        return (v1 * f->k) >> 12;
    if (f->t == EF_PK)                                                /* (a bell: the band-pass added, +- gain) */
        return in + ((((v1 * f->k) >> 12) * (f->g >> 2)) >> 10);
    return in - ((v1 * f->k) >> 12) - v2;
}
/* the phase step of a pitch (1/16 st, may pass pitch_inc's top: octaves up), 0 at or past Nyquist */
static uint32_t eqe_inc(int32_t p)
{
    uint32_t s = 0, inc;
    while (p > 2047) {
        p -= 192;
        s++;
    }
    inc = pitch_inc(clamp(p, 0, 2047));
    return s && inc >= (0x80000000u >> s) ? 0u : inc << s;
}

/* a segment list one block on: *v (Q8 of the unit) toward the targets; 1 while it moves or holds, 0 at its end */
static int eqe_seg(uint16_t *i, uint16_t *n, int32_t *v, int32_t *st)
{
    const eqs_seg_t *s = &EQS_SEG[*i];
    if (!*n) {                                                        /* entering it */
        if (s->k == ES_STAY)
            return 1;
        if (s->k == ES_END) {
            *v = 0;
            return 0;
        }
        *n = (uint16_t)s->n;
        if (s->k == ES_LIN)
            *st = ((s->v << 8) - *v) / s->n;
    }
    if (s->k == ES_LIN)
        *v += *st;
    else if (s->k == ES_EXP)
        *v = (int32_t)(((int64_t)*v * s->m) >> 30);
    if (!--*n) {
        if (s->k != ES_HOLD)
            *v = s->v << 8;
        (*i)++;
    }
    return 1;
}

static void eqe_note_on(track_t *t, voice_t *v)
{
    eqv_t *V = &EQE(t)[v - t->v];
    uint32_t in = (uint32_t)t->p[P_E0] % 6u, var = (uint32_t)t->p[P_E1] & 3u, lane = 0, k;
    const eqs_patch_t *P;
    int32_t note16 = v->note * 16;
    V->dp = 0;
    if (in == 0u || in == 3u) {                                       /* (the kit's and the percussion's lanes) */
        lane = (uint32_t)v->note - 36u;
        lane = lane < 6u ? lane : 0u;
        V->dp = eqe_pitch * 16;
    }
    V->pat = EQS_OF[in][var][lane];
    V->live = V->pat != 255u;
    if (!V->live)
        return;
    P = &EQS_PATCH[V->pat];
    V->vg = EQS_VELG[v->vel & 127u];
    V->lph = 0;
    V->mph = 0;
    V->am0 = P->amw ? P->adc : 32768;
    V->fp = 0;
    V->fi = P->fseg;
    V->fn = 0;
    V->age = 0;
    for (k = 0; k < P->nbus; k++) {
        eqe_coef(&V->bc[k], &P->f[k], note16, 0);                     /* (the bus: the kit's tone stays) */
        V->bz[k][0] = V->bz[k][1] = 0;
    }
    for (k = 0; k < P->nop; k++) {
        const eqs_op_t *O = &EQS_OP[P->op0 + k];
        eqo_t *o = &V->o[k];
        uint32_t j;
        memset(o, 0, sizeof *o);
        o->p = O->p0 << 8;
        o->pi = O->pseg;
        o->gi = O->gseg;
        o->nz = (int32_t)(v->age * 2654435761u + k * 40503u) | 1;
        for (j = 0; j < O->nf; j++)
            eqe_coef(&o->c[j], &O->f[j], note16, V->dp);
    }
}

static int32_t eqe_amp(track_t *t, voice_t *v, int32_t adsr)
{
    if (v->active && !EQE(t)[v - t->v].live) {                       /* every op silent: the voice ends */
        v->active = v->gate = 0;
        v->stage = 0;
        v->env = 0;
        return 0;
    }
    return adsr;
}

static void eqe_render(track_t *t, voice_t *v, int32_t *out, uint32_t n, const vmod_t *m)
{
    eqv_t *V = &EQE(t)[v - t->v];
    const eqs_patch_t *P;
    int32_t bus[CTL], dir[CTL], vib = 0, note16 = m->pitch16;     /* (the note, with Felucca's tune and glide) */
    int32_t am0 = 32768, am1 = 32768, lv = 0;
    uint32_t i, k, live = 0, nb = 0, nd = 0;
    if (!V->live)
        return;
    P = &EQS_PATCH[V->pat];
    if (V->age < 0xFFFFu)
        V->age++;
    if (P->vrate) {
        vib = osc_sine(V->lph);
        V->lph += P->vrate;
        if (P->vrise && V->age < P->vdel + P->vrise)               /* (fading in after its delay) */
            vib = V->age <= P->vdel ? 0 : vib * (int32_t)(V->age - P->vdel) / P->vrise;
    }
    if (P->lrate) {                                                   /* the modulation LFO: -32768 .. 32767 */
        uint32_t ph = V->mph;
        lv = P->lw == EL_SIN ? osc_sine(ph)
           : P->lw == EL_SAW ? (int32_t)((ph + 0x80000000u) >> 16) - 32768    /* (rising, from 0 as Web Audio's) */
                             : (ph < 0x80000000u ? 32767 : -32767);
        V->mph += P->lrate;
    }
    if (P->amw) {                                                     /* its level, gliding across the block */
        am0 = V->am0;
        am1 = P->adc + ((P->adep * lv) >> 15);
        V->am0 = am1;
    }
    if (P->fmask) {                                                   /* the bus filters it moves */
        int32_t fo;
        if (P->fseg != 0xFFFFu)
            eqe_seg(&V->fi, &V->fn, &V->fp, &V->fps);
        fo = (V->fp >> 8) + ((P->fdep * lv) >> 15);
        for (k = 0; k < P->nbus; k++)
            if ((P->fmask >> k) & 1u)
                eqe_coef(&V->bc[k], &P->f[k], note16, fo);
    }
    for (k = 0; k < P->nop; k++) {
        const eqs_op_t *O = &EQS_OP[P->op0 + k];
        eqo_t *o = &V->o[k];
        int32_t *dst = O->bus ? bus : dir, g0, g1, dg;
        uint32_t inc = 0;
        if (o->done)
            continue;
        eqe_seg(&o->pi, &o->pn, &o->p, &o->ps);
        if (!eqe_seg(&o->gi, &o->gn, &o->g, &o->gs) && !o->g0) {
            o->done = 1;
            continue;
        }
        live = 1;
        g0 = o->g0;
        g1 = o->g >> 8;
        o->g0 = g1;
        if (P->amw == EA_OPS) {                                       /* (the LFO's level on every op) */
            g0 = (g0 * am0) >> 15;
            g1 = (g1 * am1) >> 15;
        }
        dg = g1 - g0;
        if (O->wave != EW_NOISE) {
            int32_t x = O->fine + (O->vib ? (int32_t)(((int64_t)O->vib * vib) >> 15) : 0);
            inc = eqe_inc((O->pabs ? 0 : note16) + (o->p >> 8) + V->dp);
            if (x)
                inc += (uint32_t)(((int64_t)inc * x) >> 16);
            if (!inc)
                continue;                                             /* (past Nyquist: silent) */
        }
        if (!(O->bus ? nb++ : nd++))                                  /* (the first into it: clear it) */
            memset(dst, 0, sizeof bus);
        for (i = 0; i < n; i++) {
            int32_t s, g = g0 + ((dg * (int32_t)i) >> 5);
            switch (O->wave) {
            case EW_SIN: s = osc_sine(o->ph); break;
            case EW_TRI: s = osc_tri(o->ph); break;
            case EW_SAW: s = osc_saw(o->ph, inc); break;
            case EW_SQR: s = osc_pulse(o->ph, inc, 0x80000000u) * 2; break;   /* (osc_pulse: half scale) */
            default: s = (int32_t)noise32(&o->nz) >> 16;
            }
            o->ph += inc;
            if (O->nf) {
                s = eqe_svf(&o->c[0], &O->f[0], s, o->z[0]);
                if (O->nf > 1u)
                    s = eqe_svf(&o->c[1], &O->f[1], s, o->z[1]);
            }
            dst[i] += (s * (g >> 1)) >> 14;                           /* (g up to 1.64 x Q15: no overflow) */
        }
    }
    V->live = (uint8_t)live;
    if (!nb && !nd)
        return;
    for (i = 0; i < n; i++) {
        int32_t s = nb ? bus[i] : 0;
        if (nb && P->shp) {                                           /* the waveshaper: clipped to +-1, its curve */
            const int16_t *c = EQS_SHP[P->shp - 1u];
            int32_t x = clamp(s, -32768, 32767) + 32768, j = x >> 10;
            s = c[j] + (((c[j + 1] - c[j]) * (x & 1023)) >> 10);
            s = (s * P->sgain) >> 15;
        }
        for (k = 0; nb && k < P->nbus; k++)
            s = eqe_svf(&V->bc[k], &P->f[k], s, V->bz[k]);
        if (P->amw == EA_BUS)
            s = (int32_t)(((int64_t)s * (am0 + (((am1 - am0) * (int32_t)i) >> 5))) >> 15);
        if (nd)
            s += dir[i];
        out[i] += voice_amp((s * V->vg) >> 12, m, i);
    }
}

/* the presets: one per instrument and variation ({instrument, variation}, the prototype's Env defaults: attack 0,
 * decay 320 ms, sustain full, release 1.2 s) */
#define EQE_P(name, i, v) {name, {i, v, 0, 0, 0, 0, 0, 0}, {0, 80, 127, 98}, 0, 0, FX(0, 0, 0, 0), PAT(0)}
static const preset_t EQE_PRESETS[24] = {
    EQE_P("THUMP", 0, 0), EQE_P("SOFT", 0, 1), EQE_P("TAPE", 0, 2), EQE_P("DUST", 0, 3),
    EQE_P("FELT", 1, 0), EQE_P("WOOD", 1, 1), EQE_P("KALIMBA", 1, 2), EQE_P("BAMBOO", 1, 3),
    EQE_P("SINE", 2, 0), EQE_P("COMBO", 2, 1), EQE_P("VIBRATO", 2, 2), EQE_P("SOFT ORGAN", 2, 3),
    EQE_P("SYNTHETIC", 3, 0), EQE_P("WOODEN", 3, 1), EQE_P("DRY", 3, 2), EQE_P("BRIGHT", 3, 3),
    EQE_P("TANPURA", 4, 0), EQE_P("SHRUTI", 4, 1), EQE_P("NEY", 4, 2), EQE_P("BOWED", 4, 3),
    EQE_P("CRICKET", 5, 0), EQE_P("WHISTLE", 5, 1), EQE_P("CICADA", 5, 2), EQE_P("COQUI", 5, 3)};
static const char *const EQE_INSTN[6] = {"FELT KIT", "MALLET", "ORGAN", "PERC", "PAD", "VOICES"};

static const engine_t ENG_EQ = {
    .name = "EQUATOR",
    .page_title = {"INSTRUMENT", "-"},
    .edit = {
        {"INST", F_ENUM, 0, 5, 0, EQE_INSTN, 0},
        {"VAR", F_INT, 0, 3, 0, 0, 0},
        {"-", F_INT, 0, 0, 0, 0, 0}, {"-", F_INT, 0, 0, 0, 0, 0}, {"-", F_INT, 0, 0, 0, 0, 0},
        {"-", F_INT, 0, 0, 0, 0, 0}, {"-", F_INT, 0, 0, 0, 0, 0}, {"-", F_INT, 0, 0, 0, 0, 0},
    },
    .presets = EQE_PRESETS,
    .npresets = 24,
    .knob = {P_E0, P_E1, P_E2, P_E3},
    .note_on = eqe_note_on,
    .render = eqe_render,
    .amp = eqe_amp,
    .mem = sizeof(eqe_mem_t),
};
