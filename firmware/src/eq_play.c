/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: playback. Our sequences play Felucca's four tracks from the audio interrupt: seq.c events_block calls
 * eq_play_block once a block (n samples), in place of Felucca's own sequencer (#ifdef EQUATOR). Felucca's engines
 * and presets stand in for our instruments until we make our own (EQ_SND). The UI starts and stops it
 * (eq_play_start, eq_play_stop) and asks for a note to audition (eq_audition). */

/* the sounds: per instrument, per variation (A), an engine and its preset: all ours (eq_eng.c, the prototype's) */
typedef struct { uint8_t eng, preset; } eq_snd_t;
static const eq_snd_t EQ_SND[EQ_NINST][4] = {
    {{ENGI_EQ, 0}, {ENGI_EQ, 1}, {ENGI_EQ, 2}, {ENGI_EQ, 3}},               /* Felt kit */
    {{ENGI_EQ, 4}, {ENGI_EQ, 5}, {ENGI_EQ, 6}, {ENGI_EQ, 7}},               /* Mallet */
    {{ENGI_EQ, 8}, {ENGI_EQ, 9}, {ENGI_EQ, 10}, {ENGI_EQ, 11}},             /* Organ */
    {{ENGI_EQ, 12}, {ENGI_EQ, 13}, {ENGI_EQ, 14}, {ENGI_EQ, 15}},           /* Percussion */
    {{ENGI_EQ, 16}, {ENGI_EQ, 17}, {ENGI_EQ, 18}, {ENGI_EQ, 19}},           /* Pad */
    {{ENGI_EQ, 20}, {ENGI_EQ, 21}, {ENGI_EQ, 22}, {ENGI_EQ, 23}}};          /* Voices */
/* a drum or percussion instrument's lanes as notes: our engine's lane is the note - 36 (eq_eng.c) */
static const uint8_t EQ_LANE_NOTE[EQ_NINST][EQ_NLANE] = {
    {36, 37, 38, 39, 40, 41}, {0}, {0}, {36, 37, 38, 39, 40, 41}, {0}, {0}};
/* the performance effects the sequencer plays (eq_pfx.c, included after this) */
static void eqx_block(void);
static void eqx_sync(uint32_t at);
static void eqx_stop(void);
static uint32_t eqx_at(uint32_t tick);
static uint32_t eqx_half(void);
static int32_t eqx_drop(void);
static int32_t eqx_tr(void);
static int32_t eqx_life(void);
static int32_t eqx_fill(void);
static uint32_t eqx_fill_at(void);
/* none, Ghost, Neutral, Accent. On our instruments (eq_eng.c's curve) Ghost is about 12 dB under Neutral and Accent
 * 6 dB over it (they were 50, 85, 120: -7 and +4.5 dB) */
static const uint8_t EQ_VEL[4] = {0, 30, 78, 127};
#define EQ_DIV16 2u                                         /* div_samples(2): a 1/16 step */

/* rolls (the prototype's ROLLS): hits at a time into the roll (1/256 of its length; abs: ms, for Flam, Drag and
 * Strum, which only get tighter or looser with the time) and a level (%). The roll's time (EQ_RT4: quarter steps,
 * 1/2 .. 4 steps) is how long it takes. Strum spreads a chord's notes; a single note plays as a grace then the note */
#define EQ_NROLL 9u
#define EQ_STRUM 8u
static const char *const EQ_ROLLN[EQ_NROLL] = {"None", "Ratchet", "Bubble", "Flam", "Drag", "Buzz", "Bounce", "Swell", "Strum"};
static const struct { uint8_t n, abs, at[8], g[8]; } EQ_ROLLS[EQ_NROLL] = {
    {1, 0, {0}, {100}},
    {3, 0, {0, 85, 171}, {100, 95, 90}},
    {4, 0, {0, 67, 128, 195}, {80, 55, 75, 50}},
    {2, 1, {0, 28}, {45, 100}},
    {3, 1, {0, 18, 40}, {40, 45, 100}},
    {8, 0, {0, 32, 64, 96, 128, 160, 192, 224}, {72, 68, 64, 60, 56, 52, 48, 44}},
    {6, 0, {0, 87, 146, 187, 215, 236}, {100, 62, 40, 26, 17, 11}},
    {6, 0, {0, 43, 85, 128, 171, 213}, {30, 44, 58, 72, 86, 100}},
    {2, 1, {0, 28}, {45, 100}}};
#define EQ_NRT 7u
static const uint8_t EQ_RT4[EQ_NRT] = {2, 3, 4, 6, 8, 12, 16};
static const char *const EQ_RTN[EQ_NRT] = {"\xBD step", "\xBE step", "1 step", "1\xBD steps", "2 steps", "3 steps", "4 steps"};

/* the hits still to come (a roll's), per track */
typedef struct { uint32_t due, len; uint8_t note, vel; int8_t pit; uint8_t rsv; } eq_ev_t;   /* pit: a drum hit's */
#define EQ_NEV 48u                                          /* (a Buzz on a six-note chord) */
static eq_ev_t eq_ev[EQ_TRACKS][EQ_NEV] __attribute__((section(".pool")));
static uint8_t eq_nev[EQ_TRACKS];
static int8_t eq_rpit;                                      /* the pitch of the hits eq_roll makes (drums; 0 notes) */
static uint32_t eq_rdly;                                    /* samples later the hits eq_roll makes (Life's push) */

static struct {
    volatile uint8_t run;                                   /* playing (song.playing with it) */
    volatile uint8_t ended;                                 /* the song played to its end (the UI goes back to 0:00) */
    volatile uint8_t loop;                                  /* the song again from the start at its end */
    uint8_t solo, part;                                     /* solo: part `part` on a loop (the Sequence page) */
    volatile uint32_t tick;                                 /* the step playing (in the song, or in the part) */
    uint32_t acc;                                           /* samples into it */
    uint32_t uacc;                                          /* an external clock's units into it (then the truth:
                                                             * acc follows it, so nothing drifts) */
    volatile uint8_t xsolo, xpart;                          /* what an external Start / Continue plays (the UI sets
                                                             * them each frame: as a PLAY tap would) */
    volatile uint32_t xfrom;                                /* .. and where Continue goes on (the song) */
    volatile uint8_t xstop;                                 /* the external clock stopped it: the UI keeps the place */
    uint32_t step;                                          /* a step's samples now (Half time: 2 .. 4 x a 1/16) */
    uint8_t fired;                                          /* bit per track: its step of this tick has played */
    uint8_t note[EQ_TRACKS][8], nn[EQ_TRACKS];              /* the notes sounding per track, */
    uint32_t off[EQ_TRACKS];                                /* samples until they are let go */
    volatile uint8_t aud_t, aud_vel, aud_roll, aud_rt, aud_nn;   /* audition: track + 1 (0 none), the velocity,
                                                                   * the roll and roll time, the notes, */
    volatile int8_t aud_pit;                                /* a drum hit's pitch */
    uint8_t aud_notes[6];
} eqp;

/* live notes: the keys on the Sequence page while REC is armed (eq_ui.c queues them; played and recorded here). A
 * hit snaps to the nearest step: one after the step's middle goes on the next step, which then does not play it
 * again. A melodic note held over more steps writes ties. While recording, a click on the beats (eqk, eq_fx.c) */
#define EQ_NLIVE 16u
static struct {
    uint8_t t[EQ_NLIVE], note[EQ_NLIVE], lane[EQ_NLIVE], on[EQ_NLIVE];   /* lane: a drum's, 0xFF melodic */
    volatile uint8_t head, tail;                            /* the UI writes head, the ISR tail */
    volatile uint8_t rec_t;                                 /* track + 1 recording (armed, on its Sequence page) */
    volatile uint8_t cin;                                   /* count-in steps left (nothing plays, the click does) */
    uint8_t cin_next;                                       /* the next eq_play_start's count-in */
    uint8_t newstep;                                        /* a step began: the click looks */
    uint8_t skip, skipl[EQ_TRACKS];                         /* track bit: at skip_at, these lanes recorded already */
    uint32_t skip_at[EQ_TRACKS];
    uint8_t held, held_t, held_i;                           /* the melodic note held: its track, its step */
    uint32_t held_at;                                       /* the song step it began on */
} eqr;
static struct { uint32_t ph, inc; int32_t amp; } eqk;      /* the click sounding */

static void eq_mix_apply(void);                             /* (eq_fx.c) */
/* track t plays instrument eqs.instr[t], variation eqs.ivar[t] (the UI, after a change; with the audio running) */
static void eq_sound(uint32_t t)
{
    const eq_snd_t *s = &EQ_SND[eqs.instr[t]][eqs.ivar[t] & 3u];
    track_t *tr = &trk[t];
    if (tr->eng_req != s->eng)
        set_engine_of(tr, s->eng);
    apply_preset_to(tr, s->preset);
    tr->p[P_SPRD] = 0;                                      /* (no SPREAD: our track effects are on the mono sum) */
    eq_mix_apply();                                         /* (the Mixer's level, pan and sends over the preset's) */
}

static void eq_rel(uint32_t t)
{
    uint32_t k;
    for (k = 0; k < eqp.nn[t]; k++)
        trk_note_off(&trk[t], eqp.note[t][k]);
    eqp.nn[t] = 0;
}
static void eq_on(uint32_t t, uint32_t note, uint32_t vel)
{
    uint32_t k;
    for (k = 0; k < eqp.nn[t] && eqp.note[t][k] != note; k++)
        ;
    if (k < eqp.nn[t])
        trk_note_off(&trk[t], note);                        /* sounding: again */
    trk_note_on(&trk[t], note, vel);
    if (k == eqp.nn[t] && eqp.nn[t] < 8u)
        eqp.note[t][eqp.nn[t]++] = (uint8_t)note;
}
/* a hit now that lets go after len samples (pit: a drum hit's pitch) */
static void eq_hit(uint32_t t, uint32_t note, uint32_t vel, uint32_t len, int32_t pit)
{
    eqe_pitch = (int8_t)pit;
    eq_on(t, note, vel ? vel : 1u);
    eqe_pitch = 0;
    eqp.off[t] = len;
}
static void eq_at(uint32_t t, uint32_t due, uint32_t note, uint32_t vel, uint32_t len)   /* a hit, now or later */
{
    due += eq_rdly;
    if (!due) {
        eq_hit(t, note, vel, len, eq_rpit);
    } else if (eq_nev[t] < EQ_NEV) {
        eq_ev_t *e = &eq_ev[t][eq_nev[t]++];
        e->due = due;
        e->len = len;
        e->note = (uint8_t)note;
        e->vel = (uint8_t)vel;
        e->pit = eq_rpit;
    }
}
/* a step's notes (a chord's, or one; a lane's hit) with its roll: the first hit now, the rest queued. hold: the
 * last hit's length. A chord is quieter by its size (n^-1/3, as the prototype); Strum spreads its notes 30 ms apart */
static void eq_roll(uint32_t t, const uint8_t *notes, uint32_t nn, uint32_t vel, uint32_t roll, uint32_t rt,
                    uint32_t step, uint32_t hold)
{
    static const uint8_t CS[7] = {100, 100, 79, 69, 63, 58, 55};
    uint32_t k, j, n, rl, rt4 = EQ_RT4[rt < EQ_NRT ? rt : 2u];
    roll = roll < EQ_NROLL ? roll : 0u;
    nn = nn < 6u ? nn : 6u;
    vel = vel * CS[nn] / 100u;
    if (roll == EQ_STRUM && nn > 1u) {
        for (j = 0; j < nn; j++)
            eq_at(t, (uint32_t)FS / 1000u * 30u * j * rt4 / 4u, notes[j], vel, hold);
        return;
    }
    rl = step * rt4 / 4u;
    n = EQ_ROLLS[roll].n;
    for (k = 0; k < n; k++) {
        uint32_t due = EQ_ROLLS[roll].abs ? (uint32_t)FS / 1000u * EQ_ROLLS[roll].at[k] * rt4 / 4u
                                         : rl * EQ_ROLLS[roll].at[k] / 256u;
        uint32_t v = vel * EQ_ROLLS[roll].g[k] / 100u, len = k + 1u == n ? hold : step / 2u;
        for (j = 0; j < nn; j++)
            eq_at(t, due, notes[j], v, len);
    }
}
static void eq_ev_block(uint32_t n)                         /* the queued hits due in this block */
{
    uint32_t t, k, w;
    for (t = 0; t < EQ_TRACKS; t++) {
        for (k = w = 0; k < eq_nev[t]; k++) {
            eq_ev_t *e = &eq_ev[t][k];
            if (e->due <= n) {
                eq_hit(t, e->note, e->vel, e->len, e->pit);
            } else {
                e->due -= n;
                eq_ev[t][w++] = *e;
            }
        }
        eq_nev[t] = (uint8_t)w;
    }
}

/* the part playing at step `tick` and the step's place in it */
static uint32_t eq_play_where(uint32_t tick, uint32_t *local)
{
    uint32_t i, a = 0, n;
    if (eqp.solo) {
        n = eq_ptk(eqp.part);
        *local = n ? tick % n : 0u;
        return eqp.part;
    }
    for (i = 0; i < eqs.nblock; i++) {
        n = eq_ptk(eqs.block[i]);
        if (tick < a + n) {
            *local = tick - a;
            return eqs.block[i];
        }
        a += n;
    }
    *local = 0;
    return eqs.block[0];
}

/* Life's collisions (a performance effect; c its amount 1..100): the steps that land together, or just after one
 * another, react. A melodic note on the kick is pushed late (8 .. 38 ms: it makes room); the Pad drops its chord's
 * top note when the Organ plays with it; a melodic track, silent, sometimes answers the note another just played
 * (its pitch, near its own, a ghost); the Percussion's accent gives way (a level down) to another's on the same step;
 * the kit and the Percussion answer each other's accent with a ghost (the hat, the shaker) on an empty step after it.
 * Chances grow with c; at 0 the steps play as written */
static uint32_t eq_lrnd = 0x1234567u;
static uint8_t eq_lnote[EQ_TRACKS];                         /* each track's last note (melodic), */
static uint32_t eq_ltick[EQ_TRACKS];                        /* .. at song step + 1 (0: none) */
static uint16_t eq_lstat[5];                                /* what Life did (the host checks): pushed, thinned,
                                                             * answered, gave way, ghosts */
static int eq_lchance(int32_t c, uint32_t pct)              /* true c x pct / 100 % of the time */
{
    eq_lrnd = eq_lrnd * 1664525u + 1013904223u;
    return (eq_lrnd >> 16) % 100u < (uint32_t)c * pct / 100u;
}
/* what track u plays at its step of part p's step `local` (or the one before: back 1): its loudest level 0..3; *kick:
 * the kit's kick there (lane 1). A muted track plays nothing */
static uint32_t eq_life_lv(uint32_t u, uint32_t p, uint32_t local, uint32_t back, uint32_t *kick)
{
    uint32_t slot = eqs.pseq[p][u], in = eqs.instr[u], l, lv = 0, i;
    const eq_seqh_t *h = &eq_seqh[slot];
    const eq_step_t *s;
    if (kick)
        *kick = 0;
    if (h->track == EQ_FREE || !h->len || ((eqs.muted >> u) & 1u) || local < back)
        return 0;
    i = (local - back) % h->len;
    s = &eq_steps[slot][i];
    if (eq_inst_melodic(in))
        return s->m.note > EQ_TIE ? (s->m.lv & 3u ? s->m.lv & 3u : 2u) : 0u;
    for (l = 0; l < EQ_INST[in].nlane; l++)
        lv = EQ_LV(s->lane[l]) > lv ? EQ_LV(s->lane[l]) : lv;
    if (kick && EQ_INST[in].kind == K_DRUM)
        *kick = EQ_LV(s->lane[0]);
    return lv;
}
/* the others at this step: the loudest level, the kick, an Organ playing, the loudest level a step back of the
 * drum-like ones (kit or Percussion, not t) */
static void eq_life_scan(uint32_t t, uint32_t p, uint32_t local, uint32_t *lv, uint32_t *kick, uint32_t *organ,
                         uint32_t *drum_prev)
{
    uint32_t u, k, v;
    *lv = *kick = *organ = *drum_prev = 0;
    for (u = 0; u < EQ_TRACKS; u++) {
        uint32_t kind = EQ_INST[eqs.instr[u]].kind;
        if (u == t)
            continue;
        v = eq_life_lv(u, p, local, 0, &k);
        *lv = v > *lv ? v : *lv;
        *kick = k > *kick ? k : *kick;
        *organ |= kind == K_ORGAN && v;
        if (kind == K_DRUM || kind == K_PERC) {
            v = eq_life_lv(u, p, local, 1u, 0);
            *drum_prev = v > *drum_prev ? v : *drum_prev;
        }
    }
}

/* Fill (a performance effect, held): the kit and the Percussion play a fill in place of their steps, building to the
 * next bar line: denser and louder through the bar's quarters (Ghost, Neutral, Neutral, Accent), and the last step
 * lands on an accent. Pressed on beat 3 it is a half-bar fill; held over the bar line it starts again. Its small
 * variations come from the step it began at, so a recorded fill plays the same again. Kinds (④):
 *   0 Snare: the snare in 8ths, then accented 16ths from beat 3; the kick on the beats, the hat in soft 8ths; the shaker keeps time, a
 *      low conga on the offbeat
 *   1 Congas: the congas run down (high, high, low, low) in 8ths, then 16ths, a flam on the beats; the kick under it
 *   2 Rolls: snare rolls, never softer than Neutral: Ratchets on the 8ths, then Swells into each 8th (Accent),
 *      then a Buzz on every 16th (a press roll to the line); rim accents; the guiro swells on the beats, then the
 *      high conga ratchets on the 8ths
 *   3 Break: near silence: the kick on 1, rim and wood-block calls here and there
 * Every kind lands with the kick and the open hat (the kit), the high conga and the log (the Percussion).
 * 1 and *o the step to play; 0 none (no Fill, or not a drum track) */
static const uint8_t EQ_FILL_G[4] = {100, 64, 58, 100};   /* each kind's level (%): about as loud as each other,
                                                            * a little over the groove (measured, LUFS) */
static int eq_fill_step(uint32_t kind, eq_step_t *o)
{
    int32_t f = eqx_fill();
    uint32_t bar = eq_spb(), pos, q, r, lv, kit = kind == K_DRUM;
    if (f < 0 || (kind != K_DRUM && kind != K_PERC) || !bar)
        return 0;
    memset(o, 0, sizeof *o);
    pos = eqp.tick % bar;
    q = pos * 4u / bar;                                     /* the bar's quarter */
    lv = q == 0u ? 1u : q < 3u ? 2u : 3u;
    r = eqx_fill_at() * 2654435761u ^ eqp.tick * 40503u ^ kind * 977u;   /* this step's variation */
    r ^= r >> 13;
    r *= 0x5BD1E995u;
    r ^= r >> 15;
    if (pos + 1u == bar) {                                  /* the landing */
        if (kit) {
            o->lane[0] = EQ_HIT(3u, 0u, EQ_RT_DEF);
            o->lane[4] = EQ_HIT(3u, 0u, EQ_RT_DEF);
            if (f != 3)
                o->lane[1] = EQ_HIT(3u, 0u, EQ_RT_DEF);
        } else {
            o->lane[0] = EQ_HIT(3u, f == 1 ? 3u : 0u, EQ_RT_DEF);
            o->lane[5] = EQ_HIT(3u, 0u, EQ_RT_DEF);
        }
        return 1;
    }
    switch (f) {
    case 0:                                                 /* Snare */
        if (kit) {
            if (!(pos & 1u) || q >= 2u)                    /* (16ths from beat 3: an odd one now and then a ghost) */
                o->lane[1] = EQ_HIT((pos & 1u) && !(r & 3u) ? 1u : q >= 2u ? 3u : 2u, 0u, EQ_RT_DEF);
            if (pos % 4u == 0u)
                o->lane[0] = EQ_HIT(2u, 0u, EQ_RT_DEF);
            if (q < 3u && !(pos & 1u))
                o->lane[3] = EQ_HIT(1u, 0u, EQ_RT_DEF);    /* the hat keeps time, softly */
        } else {
            if (q < 3u)
                o->lane[3] = EQ_HIT(1u, 0u, EQ_RT_DEF);
            if (pos % 4u == 2u)
                o->lane[1] = EQ_HIT(2u, 0u, EQ_RT_DEF);
        }
        break;
    case 1:                                                 /* Congas */
        if (kit) {
            if (pos % 4u == 0u && q < 2u)
                o->lane[0] = EQ_HIT(2u, 0u, EQ_RT_DEF);
            else if ((r & 7u) == 0u)
                o->lane[1] = EQ_HIT(1u, 0u, EQ_RT_DEF);
        } else if (!(pos & 1u) || q >= 2u) {
            o->lane[pos % 4u < 2u ? 0u : 1u] = EQ_HIT(lv, pos % 4u == 0u && q ? 3u : 0u, EQ_RT_DEF);
        }
        break;
    case 2:                                                 /* Rolls (roll times: EQ_RT4 0 half a step, 2 one) */
        if (kit) {
            if (q < 2u && !(pos & 1u))
                o->lane[1] = EQ_HIT(2u, 1u, 2u);           /* Ratchet, Neutral */
            else if (q == 2u && !(pos & 1u))
                o->lane[1] = EQ_HIT(3u, 7u, 2u);           /* Swell over the 8th, Accent */
            else if (q == 3u)
                o->lane[1] = EQ_HIT(3u, 5u, 0u);           /* Buzz on every 16th, Accent */
            if (pos % 4u == 3u && q && q < 3u && (r & 1u))
                o->lane[2] = EQ_HIT(3u, 0u, EQ_RT_DEF);
        } else {
            if (q < 2u && pos % 4u == 0u)
                o->lane[2] = EQ_HIT(2u, 7u, EQ_RT_DEF);    /* the guiro swells */
            else if (q >= 2u && !(pos & 1u))
                o->lane[0] = EQ_HIT(lv, 1u, 2u);           /* the high conga's ratchets */
        }
        break;
    default:                                                /* Break */
        if (kit) {
            if (pos == 0u)
                o->lane[0] = EQ_HIT(3u, 0u, EQ_RT_DEF);
            else if ((pos & 1u) && (r % 5u) == 0u)
                o->lane[2] = EQ_HIT(1u + (r >> 8 & 1u), 0u, EQ_RT_DEF);
        } else if (pos % 3u == 0u && (r & 1u)) {
            o->lane[4] = EQ_HIT(2u, 0u, EQ_RT_DEF);
        }
        break;
    }
    return 1;
}

/* track t's step: when it is due (its swing delays the odd steps), it plays. Drop (a performance effect) keeps only
 * 0 the kit, its kick; 1 the percussion; 2 the melodic tracks; 3 all but the kick and the organ (the bass) */
static void eq_play_track(uint32_t t, uint32_t p, uint32_t local, uint32_t step)
{
    uint32_t slot = eqs.pseq[p][t], in = eqs.instr[t], i, l, sw, kind = EQ_INST[in].kind, sk, hit = 0;
    uint32_t olv = 0, okick = 0, oorg = 0, oprev = 0;
    uint8_t ch[6];
    eq_step_t fstep;
    int32_t drop = eqx_drop(), life;
    const eq_seqh_t *h = &eq_seqh[slot];
    const eq_step_t *s;
    if (h->track == EQ_FREE || !h->len)
        return;
    i = local % h->len;
    sw = h->swing > 50u ? h->swing : 50u;
    if ((i & 1u) && eqp.acc < (sw - 50u) * step / 50u)
        return;                                             /* not yet */
    eqp.fired |= (uint8_t)(1u << t);
    if ((eqs.muted >> t) & 1u)
        return;
    if ((drop == 0 && kind != K_DRUM) || (drop == 1 && kind != K_PERC) || (drop == 2 && !eq_inst_melodic(in)) ||
        (drop == 3 && kind == K_ORGAN))
        return;
    s = eq_fill_step(kind, &fstep) ? &fstep : &eq_steps[slot][i];   /* (Fill: its step in place of the written one) */
    sk = ((eqr.skip >> t) & 1u) && eqr.skip_at[t] == eqp.tick ? eqr.skipl[t] : 0u;   /* (recorded live: heard) */
    life = eqx_life();
    if (life)
        eq_life_scan(t, p, local, &olv, &okick, &oorg, &oprev);
    if (eq_inst_melodic(in)) {
        if (s->m.note <= EQ_TIE || sk) {                    /* empty, or a tie: the note before goes on */
            uint32_t u;
            if (!life || s->m.note == EQ_TIE || sk || eqp.nn[t] || !eq_lchance(life, 25u))
                return;
            for (u = 0; u < EQ_TRACKS; u++)                 /* Life: silent, it answers a note 1 or 2 steps back */
                if (u != t && eq_ltick[u] && eq_ltick[u] <= eqp.tick && eqp.tick - eq_ltick[u] <= 1u &&
                    eq_inst_melodic(eqs.instr[u]) && !((eqs.muted >> u) & 1u))
                    break;
            if (u == EQ_TRACKS)
                return;
            {
                int32_t near = eq_ltick[t] ? eq_lnote[t] : 60, nt = eq_lnote[u];
                while (nt - near > 6)
                    nt -= 12;
                while (near - nt > 6)
                    nt += 12;
                ch[0] = (uint8_t)eq_clamp(nt, 24, 108);
                eq_roll(t, ch, 1u, EQ_VEL[1], 0u, 2u, step, step);
                eq_lstat[2]++;
            }
            return;
        }
        uint32_t nn = eq_chord_notes(ch, s->m.chord, s->m.note, s->m.civ, p, t), k;
        int32_t tr = eqx_tr();                              /* Transpose */
        for (k = 0; tr && k < nn; k++)
            ch[k] = (uint8_t)eq_clamp(ch[k] + tr, 24, 108);
        if (life && kind == K_PAD && oorg && nn > 2u && eq_lchance(life, 60u))
            nn--, eq_lstat[1]++;                            /* Life: crowded by the Organ, the chord's top note goes */
        if (life && okick && eq_lchance(life, 70u))         /* Life: on the kick, pushed late */
            eq_rdly = (uint32_t)FS / 1000u * (8u + 30u * (uint32_t)life / 100u), eq_lstat[0]++;
        eq_lnote[t] = ch[0];
        eq_ltick[t] = eqp.tick + 1u;
        eq_rel(t);
        {
            uint32_t hold = eq_hold_len(&eq_steps[slot][0], i, h->len) * step - step / 8u;
            if (kind == K_PAD && hold < 2u * step)          /* (a pad sounds two steps at least, as the prototype's) */
                hold = 2u * step;
            eq_roll(t, ch, nn, EQ_VEL[s->m.lv & 3u] ? EQ_VEL[s->m.lv & 3u] : EQ_VEL[2], s->m.roll, s->m.rt, step,
                    hold);
        }
        eq_rdly = 0;
        return;
    }
    for (l = 0; l < EQ_INST[in].nlane; l++)
        if (EQ_LV(s->lane[l]) && !((sk >> l) & 1u) && !(kind == K_DRUM && ((drop == 0 && l) || (drop == 3 && !l)))) {
            uint32_t lv = EQ_LV(s->lane[l]);
            if (life && kind == K_PERC && lv == 3u && olv == 3u && eq_lchance(life, 60u))
                lv = 2u, eq_lstat[3]++;                     /* Life: its accent gives way to another's */
            eq_rpit = (int8_t)EQ_PIT(s->lane[l]);          /* (its pitch) */
            eq_roll(t, &EQ_LANE_NOTE[in][l], 1u, s == &fstep ? EQ_VEL[lv] * EQ_FILL_G[eqx_fill()] / 100u : EQ_VEL[lv],
                    EQ_ROLL(s->lane[l]), EQ_RT(s->lane[l]), step, step / 2u);
            eq_rpit = 0;
            hit = 1;
        }
    if (life && !hit && oprev == 3u && EQ_INST[in].nlane > 3u && eq_lchance(life, 35u)) {
        eq_roll(t, &EQ_LANE_NOTE[in][3], 1u, EQ_VEL[1], 0u, 2u, step, step / 2u);   /* Life: a ghost answers an accent */
        eq_lstat[4]++;
    }
}

static void eq_play_end(void)                               /* (IRQ off, or the ISR) */
{
    uint32_t t;
    eqp.run = 0;
    song.playing = 0;
    eqr.cin = 0;
    eqr.held = 0;
    eqx_stop();
    for (t = 0; t < EQ_TRACKS; t++) {
        eq_nev[t] = 0;
        eq_rel(t);
    }
}

/* the song step a live hit lands on (the nearest), and its step in track t's sequence; 0: not recording there */
static int eq_rec_where(uint32_t t, uint32_t *at, uint32_t *i)
{
    uint32_t n = eq_ptk(eqp.part), slot = eqs.pseq[eqp.part][t], late = eqp.acc * 2u >= eqp.step;
    const eq_seqh_t *h = &eq_seqh[slot];
    if (!eqp.run || !eqp.solo || eqr.cin || eqr.rec_t != t + 1u || !n || h->track == EQ_FREE || !h->len)
        return 0;
    *at = eqp.tick + late;
    *i = (eqp.tick % n + late) % n % h->len;
    return 1;
}
static void eq_rec_skip(uint32_t t, uint32_t at, uint32_t lanes)   /* the step at `at` not again (it is on now) */
{
    if (at == eqp.tick)
        return;                                             /* (that step played already) */
    if (!((eqr.skip >> t) & 1u) || eqr.skip_at[t] != at)
        eqr.skipl[t] = 0;
    eqr.skip |= (uint8_t)(1u << t);
    eqr.skip_at[t] = at;
    eqr.skipl[t] |= (uint8_t)lanes;
}
static void eq_rec_end(uint32_t at)                         /* the melodic note held ends at song step `at`: ties */
{
    uint32_t t = eqr.held_t, slot, len, d, k;
    if (!eqr.held)
        return;
    eqr.held = 0;
    slot = eqs.pseq[eqp.part][t];
    len = eq_seqh[slot].len;
    d = at > eqr.held_at ? at - eqr.held_at : 1u;
    d = d < len ? d : len;
    for (k = 1; k < d; k++) {
        eq_step_t *s = &eq_steps[slot][(eqr.held_i + k) % len];
        memset(s, 0, sizeof *s);
        s->m.note = EQ_TIE;
    }
}
static void eq_live_block(void)
{
    while (eqr.tail != eqr.head) {
        uint32_t e = eqr.tail % EQ_NLIVE, t = eqr.t[e], note = eqr.note[e], lane = eqr.lane[e], at, i;
        int rec = eq_rec_where(t, &at, &i);
        if (eqr.on[e]) {
            eqe_pitch = 0;
            trk_note_on(&trk[t], note, EQ_VEL[2]);
            if (rec && lane == 0xFFu) {
                eq_step_t *s = &eq_steps[eqs.pseq[eqp.part][t]][i];
                eq_rec_end(at);                             /* (a note still held: it ends here) */
                memset(s, 0, sizeof *s);
                s->m.note = (uint8_t)note;
                s->m.lv = 2;
                s->m.rt = EQ_RT_DEF;
                eqr.held = (uint8_t)note;
                eqr.held_t = (uint8_t)t;
                eqr.held_i = (uint8_t)i;
                eqr.held_at = at;
                eq_rec_skip(t, at, 0xFFu);
            } else if (rec) {
                uint16_t *h = &eq_steps[eqs.pseq[eqp.part][t]][i].lane[lane];
                if (!EQ_LV(*h))
                    *h = (uint16_t)(EQ_KEEP(*h) | EQ_HIT(2u, 0u, EQ_RT_DEF));
                eq_rec_skip(t, at, 1u << lane);
            }
        } else {
            trk_note_off(&trk[t], note);
            if (eqr.held == note && eqr.held_t == t) {
                if (rec)
                    eq_rec_end(at);
                else
                    eqr.held = 0;
            }
        }
        eqr.tail++;
    }
}
static void eq_click(int accent)
{
    eqk.ph = 0;
    eqk.inc = (accent ? 1500u : 1000u) * (0xFFFFFFFFu / (uint32_t)FS);
    eqk.amp = accent ? 14000 : 9000;
}

static void eq_play_begin(int solo, uint32_t part, uint32_t from, int loop);
/* n: the block's samples; with an external clock (ext: G_CLOCK 1 USB, 2 TRS) units is how far the clock went
 * (MIDI_CLOCK_GRID a beat, seq.c), else units = n */
static void eq_play_block(uint32_t n, uint32_t units, uint32_t ext)
{
    uint32_t t, step = div_samples(EQ_DIV16) * eqx_half(), p, local, nst = 0;
    eqp.step = step;
    if (ext) {                                              /* the external clock's Start (the top) and Continue */
        uint32_t r = eq_ext_req;                            /* (where it stopped); its Stop: seq.c seq_stop */
        eq_ext_req = 0;
        if (r == 0xFAu || r == 0xFBu) {
            if (eqp.run)
                eq_play_end();
            eq_play_begin(eqp.xsolo, eqp.xpart, r == 0xFAu ? 0u : eqp.xfrom, !eqp.xsolo);
        }
    }
    if (eqp.run && !song.playing) {                         /* Felucca's transport stopped (the clock's Stop, the
                                                             * clock lost, CLOCK changed) */
        eq_play_end();
        eqp.xstop = 1;
    }
    for (t = 0; t < EQ_TRACKS; t++)
        if (eqp.nn[t]) {
            if (eqp.off[t] <= n)
                eq_rel(t);
            else
                eqp.off[t] -= n;
        }
    eq_ev_block(n);
    if (eqp.aud_t) {                                        /* a step entered or changed, stopped: hear it */
        t = eqp.aud_t - 1u;
        eq_rel(t);
        eq_nev[t] = 0;
        eq_rpit = eqp.aud_pit;
        eq_roll(t, eqp.aud_notes, eqp.aud_nn, eqp.aud_vel, eqp.aud_roll, eqp.aud_rt, step, step * 2u);
        eq_rpit = 0;
        eqp.aud_t = 0;
    }
    if (eqp.run) {
        if (ext) {                                          /* a 1/16 is a quarter of the clock's beat */
            uint32_t u = MIDI_CLOCK_GRID / 4u * eqx_half();
            eqp.uacc += units;
            nst = eqp.uacc / u;
            eqp.uacc %= u;
            eqp.acc = eqp.uacc * (step / 8u) / (u / 8u);    /* (32 bits: 24000 x 8300 at most) */
        } else {
            eqp.acc += n;
            for (; eqp.acc >= step; nst++)
                eqp.acc -= step;
        }
        while (nst--) {
            if (eqr.cin) {
                eqr.cin--;
            } else {
                eqp.tick++;
                eqp.fired = 0;
            }
            eqr.newstep = 1;
        }
        if (!eqp.solo) {
            uint32_t total = eq_song_ticks();
            if (eqp.tick >= total) {
                if (eqp.loop && total) {
                    eqp.tick = 0;
                    eqx_sync(0);                            /* (the effects as recorded at the top) */
                } else {
                    eq_play_end();
                    eqp.ended = 1;
                }
            }
        }
    }
    eqx_block();                                            /* the performance effects at this step */
    eq_live_block();
    if (!eqp.run)
        return;
    if (eqr.newstep) {                                      /* recording: the click on the beats */
        uint32_t bar = eq_spb(), beat = 16u / EQ_SIG_D[eqs.sig], pos, pn = eq_ptk(eqp.part);
        eqr.newstep = 0;
        pos = eqr.cin ? bar - eqr.cin % bar : (pn ? eqp.tick % pn : 0u);
        pos = pos % bar;
        if (eqr.rec_t && eqp.solo && beat && pos % beat == 0u)
            eq_click(pos == 0u);
    }
    if (eqr.cin)
        return;                                             /* the count-in */
    p = eq_play_where(eqx_at(eqp.tick), &local);
    for (t = 0; t < EQ_TRACKS; t++)
        if (!((eqp.fired >> t) & 1u))
            eq_play_track(t, p, local, step);
}

/* the UI's side (the main loop), and an external clock's Start / Continue (the ISR) */
static void eq_play_begin(int solo, uint32_t part, uint32_t from, int loop)
{
    eqp.solo = (uint8_t)solo;
    eqp.part = (uint8_t)part;
    eqp.loop = (uint8_t)loop;
    eqp.tick = from;
    eqp.acc = eqp.uacc = 0;
    eqp.fired = 0;
    eqp.ended = 0;
    eqr.cin = eqr.cin_next;
    eqr.cin_next = 0;
    eqr.newstep = 1;
    eqr.skip = 0;
    eqr.held = 0;
    memset(eq_ltick, 0, sizeof eq_ltick);                   /* (Life: no note just played) */
    if (!solo)
        eqx_sync(from);                                     /* the recording's effects as they are there */
    eqp.run = 1;
    song.tick = 0;
    song.playing = 1;
}
/* the song playing jumps to step `to` (S on the Song screen; IRQ off): the step there plays at once, the rolls still
 * queued are dropped and the performance recording is as it is there */
static void eq_play_jump(uint32_t to)
{
    uint32_t t;
    if (!eqp.run || eqp.solo)
        return;
    eqp.tick = to;
    eqp.fired = 0;
    eqr.skip = 0;
    eqr.held = 0;
    for (t = 0; t < EQ_TRACKS; t++)
        eq_nev[t] = 0;
    eqx_sync(to);
}
static void eq_play_start(int solo, uint32_t part, uint32_t from, int loop)
{
    fm1_irq_off();
    eq_play_begin(solo, part, from, loop);
    if (song.g[G_CLOCK])
        transport_req = 1;                                  /* (an external clock: Felucca waits for its pulses from
                                                             * now, and stops after 0.5 s without one) */
    fm1_irq_on();
}
static void eq_play_stop(void)
{
    fm1_irq_off();
    eq_play_end();
    fm1_irq_on();
}
/* a step heard (stopped): its notes, velocity, roll and roll time, a drum hit's pitch */
static void eq_audition_roll(uint32_t t, const uint8_t *notes, uint32_t nn, uint32_t vel, uint32_t roll, uint32_t rt,
                             int32_t pit)
{
    uint32_t k;
    if (eqp.run)
        return;
    for (k = 0; k < nn && k < 6u; k++)
        eqp.aud_notes[k] = notes[k];
    eqp.aud_nn = (uint8_t)k;
    eqp.aud_vel = (uint8_t)vel;
    eqp.aud_roll = (uint8_t)roll;
    eqp.aud_rt = (uint8_t)rt;
    eqp.aud_pit = (int8_t)pit;
    eqp.aud_t = (uint8_t)(t + 1u);
}
static void eq_audition(uint32_t t, uint32_t note, uint32_t vel)
{
    uint8_t n = (uint8_t)note;
    eq_audition_roll(t, &n, 1u, vel, 0u, EQ_RT_DEF, 0);
}
