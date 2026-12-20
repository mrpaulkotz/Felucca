/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: the song, as the prototype (equator-fm/prototype/index.html) keeps it.
 *   song -> blocks -> parts A..H -> one sequence per track (4 tracks) -> steps (1..64)
 * A part is 1..16 bars of the song's time signature. Every sequence restarts at the start of each block, loops, and
 * is cut off at the block's end. The sequences live in 32 slots shared by the song (any track up to 16). */

/* ---------------------------------------------------------------- strings --- */
static void eq_dec(char *b, uint32_t v)                    /* v in decimal */
{
    char t[11];
    uint32_t n = 0, i;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    for (i = 0; i < n; i++) b[i] = t[n - 1u - i];
    b[n] = 0;
}
static void eq_cat(char *d, const char *s, uint32_t max)
{
    uint32_t n = 0;
    while (n < max && d[n]) n++;
    while (n + 1u < max && *s) d[n++] = *s++;
    if (n < max) d[n] = 0;
}
static int32_t eq_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ----------------------------------------------------------- instruments --- */
enum { K_DRUM, K_MALLET, K_ORGAN, K_PERC, K_PAD, K_VOICE };
typedef struct {
    const char *name;
    uint8_t kind, nlane;
    const char *lane[6];
    const char *var[4];
} eq_inst_t;
#define EQ_NINST 6u
static const eq_inst_t EQ_INST[EQ_NINST] = {   /* any track can play any instrument (P), four variations each (A) */
    {"Felt kit", K_DRUM, 6, {"Kick", "Snare", "Rim", "Hat", "Open hat", "Cowbell"}, {"Thump", "Soft", "Tape", "Dust"}},
    {"Mallet", K_MALLET, 1, {"Notes"}, {"Felt", "Wood", "Kalimba", "Bamboo"}},
    {"Organ", K_ORGAN, 1, {"Notes"}, {"Sine", "Combo", "Vibrato", "Soft"}},
    {"Percussion", K_PERC, 6, {"Conga hi", "Conga lo", "Guiro", "Shaker", "Wood block", "Log"},
     {"Synthetic", "Wooden", "Dry", "Bright"}},
    {"Pad", K_PAD, 1, {"Notes"}, {"Tanpura", "Shruti", "Ney", "Bowed"}},
    {"Voices", K_VOICE, 1, {"Notes"}, {"Cricket", "Whistle", "Cicada", "Coqui"}}};
static int eq_inst_melodic(uint32_t i) { return EQ_INST[i].kind != K_DRUM && EQ_INST[i].kind != K_PERC; }

/* ------------------------------------------------------------------ steps --- */
/* A step, 12 bytes. Drum and percussion tracks: a 16-bit hit per lane (6). Melodic tracks: one note, and its chord
 * (a custom chord's intervals in civ).
 * Levels: 0 none, 1 Ghost, 2 Neutral, 3 Accent. Roll: 0 None .. 8 Strum. Roll time: 0..6 (1/2 .. 4 steps). */
#define EQ_NLANE 6u                                        /* the most lanes an instrument has */
#define EQ_LV(h) ((h) & 3u)                                /* a drum lane's hit: bits 0-1 level, */
#define EQ_ROLL(h) (((h) >> 2) & 15u)                      /* 2-5 roll, */
#define EQ_RT(h) (((h) >> 6) & 7u)                         /* 6-8 roll time, */
#define EQ_PIT(h) ((int32_t)((((uint32_t)(h) >> 9) & 63u) ^ 32u) - 32)   /* 9-14 its pitch: semitones, signed */
#define EQ_PITB(p) ((uint16_t)(((uint32_t)(p) & 63u) << 9))
#define EQ_PMAX 24                                         /* (a hit's pitch: -24 .. +24 semitones) */
#define EQ_HIT(lv, roll, rt) ((uint16_t)((lv) | (roll) << 2 | (rt) << 6))
#define EQ_RT_DEF 2u                                       /* 1 step */
#define EQ_KEEP(h) ((h) & 0x7E00u)                         /* the pitch: a change of level, roll or time keeps it */
#define EQ_TIE 1u                                          /* a melodic step's note: 0 empty, 1 tie, else the note */
#define EQ_CIV_OFF (-128)                                  /* a custom chord's note not played */
typedef union {
    uint16_t lane[EQ_NLANE];
    struct { uint8_t note, lv, roll, rt, chord; int8_t civ[4]; uint8_t rsv[3]; } m;
} eq_step_t;
_Static_assert(sizeof(eq_step_t) == 12u, "eq_step_t: 12 bytes");

#define EQ_TRACKS 4u
#define EQ_SEQS 32u                                        /* (32 x 64 steps x 12 B: 24 KB, as 48 x 8 B were) */
#define EQ_SEQ_PER_TRACK 16u
#define EQ_STEPS 64u
#define EQ_FREE 0xFFu
typedef struct { uint8_t track, len, sig, swing; } eq_seqh_t;   /* track EQ_FREE: a free slot */
static eq_step_t eq_steps[EQ_SEQS][EQ_STEPS] __attribute__((section(".pool")));   /* 24 KB */
static eq_seqh_t eq_seqh[EQ_SEQS];

/* ------------------------------------------------------------------ the song --- */
#define EQ_PARTS 8u
#define EQ_BLOCKS 64u
static const char *const EQ_SIGS[] = {"2/4", "3/4", "4/4", "5/4", "6/8", "7/8"};
static const uint8_t EQ_SIG_N[] = {2, 3, 4, 5, 6, 7}, EQ_SIG_D[] = {4, 4, 4, 4, 8, 8};
#define EQ_NSIG 6u
#define EQ_SIG_44 2u
/* the Mixer's EQ, per channel (4 tracks, then Master): low shelf and mid gain (dB), the mid's frequency, high shelf */
enum { EQB_LOW, EQB_MID, EQB_FREQ, EQB_HIGH, EQB_N };
/* each track's two FX pages (Track FX 1 and 2): the effect each plays (P), and every effect's 4 settings kept per page
 * (the 4th on / off), so going back to one finds it as it was */
enum { TFX_TREM, TFX_DRIVE, TFX_PHASER, TFX_CHORUS, TFX_N };
#define EQ_TFX_ON 3u
static struct {
    char name[12];
    uint8_t sig;                     /* EQ_SIGS index */
    uint8_t nblock, block[EQ_BLOCKS];   /* the part each block plays, 0..7 = A..H */
    uint8_t used;                    /* bit per part made */
    uint8_t bars[EQ_PARTS];          /* each part's length in bars of the song's signature, 1..16 */
    uint8_t pseq[EQ_PARTS][EQ_TRACKS];   /* the sequence slot each track plays in each part */
    uint8_t instr[EQ_TRACKS], ivar[EQ_TRACKS];   /* each track's instrument and its variation */
    uint8_t muted;                   /* bit per track */
    uint8_t tfx[EQ_TRACKS][2];       /* each track's FX pages: their effects, TFX_* */
    int8_t tfp[EQ_TRACKS][2][TFX_N][4];   /* their settings, per effect */
    int8_t eq[EQ_TRACKS + 1][EQB_N]; /* the Mixer's EQ page, per channel */
    int8_t mix[EQ_TRACKS + 1][5];    /* the Mixer's channels (4 tracks, then Master): MX_* */
    int8_t bus[6];                   /* the shared reverb and delay: BUS_* */
} eqs;
/* the Mixer (the prototype's mix[] and bus): level dB (-41 off .. +6), pan -100..100, compressor 0..100,
 * (no filter page: the DJ filter, a performance effect, does that), reverb and delay sends 0..100 (tracks only) */
enum { MX_LVL, MX_PAN, MX_CMP, MX_REV, MX_DLY };
enum { BUS_RTYPE, BUS_RSIZE, BUS_RDAMP, BUS_DTYPE, BUS_DTIME, BUS_FB };
#define EQ_MASTER EQ_TRACKS
/* the track effects' settings (the prototype's fx[t]) */

static uint32_t eq_spb(void) { return EQ_SIG_N[eqs.sig] * 16u / EQ_SIG_D[eqs.sig]; }   /* steps per bar */
static uint32_t eq_bpm(void) { return (uint32_t)song.g[G_BPM]; }
static uint32_t eq_ptk(uint32_t p) { return eq_spb() * eqs.bars[p]; }                  /* steps of a part */
static uint32_t eq_song_ticks(void)
{
    uint32_t i, n = 0;
    for (i = 0; i < eqs.nblock; i++)
        n += eq_ptk(eqs.block[i]);
    return n;
}
static uint32_t eq_block_at(uint32_t tick)                 /* the block a song position falls in */
{
    uint32_t i, a = 0;
    for (i = 0; i < eqs.nblock; i++) {
        a += eq_ptk(eqs.block[i]);
        if (tick < a)
            return i;
    }
    return 0;
}
static int eq_next_part(void)                              /* the first letter not made yet, -1 when all 8 are */
{
    uint32_t p;
    for (p = 0; p < EQ_PARTS; p++)
        if (!(eqs.used & (1u << p)))
            return (int)p;
    return -1;
}

/* -------------------------------------------------------------- sequences --- */
static uint32_t eq_free_slots(void)
{
    uint32_t i, n = 0;
    for (i = 0; i < EQ_SEQS; i++)
        n += eq_seqh[i].track == EQ_FREE;
    return n;
}
static uint32_t eq_track_seqs(uint32_t t, uint8_t *out)    /* track t's sequences, in slot order */
{
    uint32_t i, n = 0;
    for (i = 0; i < EQ_SEQS; i++)
        if (eq_seqh[i].track == t)
            out[n++] = (uint8_t)i;
    return n;
}
/* a new sequence for track t: empty (16 steps, 4/4), or a copy of slot src; -1 when the song has no room */
static int eq_seq_blank(uint32_t s)                         /* no step holds anything */
{
    const uint8_t *b = (const uint8_t *)eq_steps[s];
    uint32_t i;
    for (i = 0; i < sizeof eq_steps[s]; i++)
        if (b[i])
            return 0;
    return 1;
}
static int eq_seq_played(uint32_t s)                        /* some part made plays it */
{
    uint32_t p;
    for (p = 0; p < EQ_PARTS; p++)
        if (((eqs.used >> p) & 1u) && eqs.pseq[p][eq_seqh[s].track] == s)
            return 1;
    return 0;
}
/* blank sequences no part plays are given back (S past a track's last one makes them; nothing is lost). Not while a
 * part is being made: its new sequences aren't played until it's marked used */
static void eq_seq_gc(void)
{
    uint32_t s;
    for (s = 0; s < EQ_SEQS; s++)
        if (eq_seqh[s].track != EQ_FREE && !eq_seq_played(s) && eq_seq_blank(s))
            eq_seqh[s].track = EQ_FREE;
}
static int eq_seq_new(uint32_t t, int src)
{
    uint8_t tmp[EQ_SEQS];
    uint32_t i;
    if (eq_track_seqs(t, tmp) >= EQ_SEQ_PER_TRACK)
        return -1;
    for (i = 0; i < EQ_SEQS && eq_seqh[i].track != EQ_FREE; i++)
        ;
    if (i == EQ_SEQS)
        return -1;
    if (src >= 0) {
        eq_seqh[i] = eq_seqh[src];
        memcpy(eq_steps[i], eq_steps[src], sizeof eq_steps[i]);
    } else {
        eq_seqh[i].len = 16;
        eq_seqh[i].sig = EQ_SIG_44;
        eq_seqh[i].swing = 50;
        memset(eq_steps[i], 0, sizeof eq_steps[i]);
    }
    eq_seqh[i].track = (uint8_t)t;
    return (int)i;
}
/* a new part: blank (empty 16-step sequences, 4 bars) or a copy of part src; -1 when there is no room */
/* why a new part can't be made (shown as is), 0 when it can: a free letter, a free slot for each track, and no track
 * at its 16 already (eq_seq_new would refuse it there, half way through the part) */
static const char *eq_part_room(void)
{
    uint8_t tmp[EQ_SEQS];
    uint32_t t;
    eq_seq_gc();
    if (eq_next_part() < 0)
        return "8 parts a song";
    if (eq_free_slots() < EQ_TRACKS)
        return "32 sequences a song";
    for (t = 0; t < EQ_TRACKS; t++)
        if (eq_track_seqs(t, tmp) >= EQ_SEQ_PER_TRACK)
            return "16 sequences a track";
    return 0;
}
static int eq_part_new(int src)
{
    int p = eq_next_part();
    uint32_t t;
    if (eq_part_room())
        return -1;
    for (t = 0; t < EQ_TRACKS; t++)
        eqs.pseq[p][t] = (uint8_t)eq_seq_new(t, src >= 0 ? (int)eqs.pseq[src][t] : -1);
    eqs.bars[p] = src >= 0 ? eqs.bars[src] : 4u;
    eqs.used |= (uint8_t)(1u << p);
    return p;
}
/* the effects' settings as new (all off): Tremolo sine, 1/8, 50%; Drive 30; Phaser feedback 40, 0.5 Hz, 50; Chorus
 * depth 50, 0.8 Hz, 50 */
static const int8_t EQ_TFX_DEF[TFX_N][4] = {{0, 4, 50, 0}, {0, 0, 30, 0}, {40, 3, 50, 0}, {50, 4, 50, 0}};
static void eq_fx_default(uint32_t t)                     /* track t's FX pages as new: Tremolo, then Drive */
{
    uint32_t s;
    eqs.tfx[t][0] = TFX_TREM;
    eqs.tfx[t][1] = TFX_DRIVE;
    for (s = 0; s < 2u; s++)
        memcpy(eqs.tfp[t][s], EQ_TFX_DEF, sizeof EQ_TFX_DEF);
}
static void eq_song_new(void)                              /* one block of part A, empty 16-step sequences, 4/4 */
{
    uint32_t i;
    memset(&eqs, 0, sizeof eqs);
    for (i = 0; i < EQ_SEQS; i++)
        eq_seqh[i].track = EQ_FREE;
    str_cpy(eqs.name, "Song 1", sizeof eqs.name);
    eqs.sig = EQ_SIG_44;
    for (i = 0; i < EQ_TRACKS; i++)
        eqs.instr[i] = (uint8_t)i;                          /* Felt kit, Mallet, Organ, Percussion */
    eqs.bus[BUS_RSIZE] = 10;
    eqs.bus[BUS_RDAMP] = 80;
    eqs.bus[BUS_DTIME] = 1;                                 /* 1/16T */
    eqs.bus[BUS_FB] = 50;
    for (i = 0; i < EQ_TRACKS; i++)
        eq_fx_default(i);
    for (i = 0; i <= EQ_TRACKS; i++)
        eqs.eq[i][EQB_FREQ] = 4;                            /* the Mixer's EQ: flat, the mid at 1.2 kHz */
    eq_part_new(-1);
    eqs.nblock = 1;
}

/* track t plays instrument i (its variation back to the first). Between a drum and a melodic instrument the steps
 * convert:
 * - melodic to drums: a note becomes a hit (its level, roll and time) on a lane by its pitch: the sequence's pitches,
 *   low to high, spread over the lanes in EQ_LANE_UP's order (kick .. open hat; log .. shaker). Ties and chords go.
 * - drums to melodic: the lowest lane hit (in EQ_LANE_UP's order) becomes a note: its lane's (EQ_LANE_PITCH) moved
 *   by the hit's pitch, with its level, roll and time. The other lanes' hits go.
 * (A step has no room to keep the other kind's data, so going back does not restore it.) */
static const uint8_t EQ_LANE_UP[EQ_NINST][EQ_NLANE] = {    /* the drum lanes, low to high */
    {0, 1, 5, 2, 3, 4}, {0}, {0}, {5, 1, 0, 4, 2, 3}, {0}, {0}};   /* Kick Snare Cowbell Rim Hat Open hat;
                                                                 * Log, Conga lo, hi, Wood block, Guiro, Shaker */
static const uint8_t EQ_LANE_PITCH[EQ_NLANE] = {48, 52, 55, 60, 64, 67};   /* a lane's note, by its place there */
static void eq_to_drums(eq_step_t *a, uint32_t d)
{
    uint32_t pr[4] = {0}, cnt = 0, nl = EQ_INST[d].nlane, k;
    for (k = 0; k < EQ_STEPS; k++)                        /* the pitches used */
        if (a[k].m.note > EQ_TIE && !((pr[a[k].m.note >> 5] >> (a[k].m.note & 31u)) & 1u)) {
            pr[a[k].m.note >> 5] |= 1u << (a[k].m.note & 31u);
            cnt++;
        }
    for (k = 0; k < EQ_STEPS; k++) {
        eq_step_t *q = &a[k], n;
        uint32_t note = q->m.note & 127u;
        memset(&n, 0, sizeof n);
        if (note > EQ_TIE) {                               /* a lane by its pitch */
            uint32_t rk = 0, b;
            for (b = 0; b < note; b++)
                rk += (pr[b >> 5] >> (b & 31u)) & 1u;
            b = cnt <= nl ? rk : rk * nl / cnt;
            n.lane[EQ_LANE_UP[d][b < nl ? b : nl - 1u]] = EQ_HIT(q->m.lv ? q->m.lv & 3u : 2u, q->m.roll & 15u,
                                                                 q->m.rt & 7u);
        }
        *q = n;
    }
}
static void eq_to_melodic(eq_step_t *a, uint32_t d)
{
    uint32_t nl = EQ_INST[d].nlane, k, p;
    for (k = 0; k < EQ_STEPS; k++) {
        eq_step_t *q = &a[k], n;
        memset(&n, 0, sizeof n);
        for (p = 0; p < nl; p++) {                         /* the lowest lane hit */
            uint32_t h = q->lane[EQ_LANE_UP[d][p]];
            if (EQ_LV(h)) {
                n.m.note = (uint8_t)eq_clamp((int32_t)EQ_LANE_PITCH[p] + EQ_PIT(h), 24, 96);
                n.m.lv = (uint8_t)EQ_LV(h);
                n.m.roll = (uint8_t)EQ_ROLL(h);
                n.m.rt = (uint8_t)EQ_RT(h);
                break;
            }
        }
        *q = n;
    }
}
static void eq_set_inst(uint32_t t, uint32_t i)
{
    uint32_t s, from = eqs.instr[t];
    if (eq_inst_melodic(from) != eq_inst_melodic(i))
        for (s = 0; s < EQ_SEQS; s++)
            if (eq_seqh[s].track == t) {
                if (eq_inst_melodic(i))
                    eq_to_melodic(eq_steps[s], from);
                else
                    eq_to_drums(eq_steps[s], i);
            }
    eqs.instr[t] = (uint8_t)i;
    eqs.ivar[t] = 0;
}

/* a melodic note plays through every following step up to the last tie before the next note (in steps) */
static uint32_t eq_hold_len(const eq_step_t *a, uint32_t i, uint32_t len)
{
    uint32_t k, n = 1;
    for (k = i + 1u; k < len; k++) {
        if (a[k].m.note == EQ_TIE) n = k - i + 1u;
        else if (a[k].m.note) break;
    }
    return n;
}
/* middle octave plain, - or + per octave away: --Ab is A flat two octaves down */
static void eq_note_name(char *b, uint32_t n)
{
    static const char *const NN[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    int32_t o = (int32_t)(n / 12u) - 5;
    uint32_t k = 0;
    for (; o < 0; o++) b[k++] = '-';
    for (; o > 0; o--) b[k++] = '+';
    b[k] = 0;
    eq_cat(b, NN[n % 12u], 8);
}

/* ------------------------------------------------------------------ chords --- */
/* chords built on a melodic step's note (the Chord page; the step's m.chord). Auto fits the key the part's other
 * tracks are in (eq_keys). Custom: the root and up to 4 notes at the step's own intervals (m.civ; EQ_CIV_OFF not
 * played). New chords go before Custom, which stays last (a song keeps the chord's index) */
typedef struct { const char *name; uint8_t n; int8_t iv[6]; } eq_chord_t;
static const eq_chord_t EQ_CHORDS[] = {
    {"Single", 1, {0}}, {"Auto", 1, {0}}, {"Major", 3, {0, 4, 7}}, {"Minor", 3, {0, 3, 7}},
    {"sus 2", 3, {0, 2, 7}}, {"sus 4", 3, {0, 5, 7}}, {"7sus4", 4, {0, 5, 7, 10}}, {"maj 7", 4, {0, 4, 7, 11}},
    {"min 7", 4, {0, 3, 7, 10}}, {"7", 4, {0, 4, 7, 10}}, {"6", 4, {0, 4, 7, 9}}, {"min 6", 4, {0, 3, 7, 9}},
    {"6/9", 5, {0, 4, 7, 9, 14}}, {"add 9", 4, {0, 4, 7, 14}}, {"maj 9", 5, {0, 4, 7, 11, 14}},
    {"min 9", 5, {0, 3, 7, 10, 14}}, {"9", 5, {0, 4, 7, 10, 14}}, {"min 11", 6, {0, 3, 7, 10, 14, 17}},
    {"13", 5, {0, 4, 10, 14, 21}}, {"min maj 7", 4, {0, 3, 7, 11}}, {"m7b5", 4, {0, 3, 6, 10}},
    {"dim", 3, {0, 3, 6}}, {"dim 7", 4, {0, 3, 6, 9}}, {"aug", 3, {0, 4, 8}},
    {"5", 2, {0, 7}}, {"min add 9", 4, {0, 3, 7, 14}}, {"9sus4", 5, {0, 5, 7, 10, 14}}, {"7b9", 5, {0, 4, 7, 10, 13}},
    {"7#9", 5, {0, 4, 7, 10, 15}}, {"maj7#11", 5, {0, 4, 7, 11, 18}}, {"min 6/9", 5, {0, 3, 7, 9, 14}},
    {"maj 13", 5, {0, 4, 11, 14, 21}}, {"Quartal", 4, {0, 5, 10, 15}},
    {"Custom", 1, {0}}};
#define EQ_NCHORD (sizeof EQ_CHORDS / sizeof EQ_CHORDS[0])
enum { EQC_SINGLE, EQC_AUTO, EQC_MAJOR, EQC_SUS2 = 4, EQC_MAJ7 = 7, EQC_MIN7, EQC_7, EQC_M7B5 = 20 };
#define EQC_CUSTOM (EQ_NCHORD - 1u)
#define EQ_CIV_LO (-12)                                    /* a custom chord's notes: -12 .. +24 from the root */
#define EQ_CIV_HI 24

/* keys: the root (0 C .. 11 B) + 16 for minor; EQ_NOKEY when the part has no notes to tell */
#define EQ_NOKEY 0xFFu
static uint8_t eq_keys[EQ_PARTS][EQ_TRACKS];               /* the key track t's Auto chords fit in part p */
static const char *const EQ_NN[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};

/* the part's notes as a pitch-class histogram, weighted by length and level (track skip left out; -1 none) */
static int eq_key_hist(uint32_t p, int32_t skip, int32_t *h)
{
    static const uint8_t W[4] = {80, 55, 80, 100};         /* the prototype's Ghost / Neutral / Accent velocities */
    uint32_t t, i, k;
    int any = 0;
    memset(h, 0, 12u * sizeof *h);
    for (t = 0; t < EQ_TRACKS; t++) {
        const eq_seqh_t *hd = &eq_seqh[eqs.pseq[p][t]];
        const eq_step_t *a = eq_steps[eqs.pseq[p][t]];
        if ((int32_t)t == skip || !eq_inst_melodic(eqs.instr[t]) || hd->track == EQ_FREE)
            continue;
        for (i = 0; i < hd->len; i++) {
            const eq_chord_t *c;
            int32_t w;
            if (a[i].m.note <= EQ_TIE)
                continue;
            w = (int32_t)(eq_hold_len(a, i, hd->len) * W[a[i].m.lv & 3u]);
            c = &EQ_CHORDS[a[i].m.chord < EQ_NCHORD ? a[i].m.chord : 0u];
            for (k = 0; k < c->n; k++)                     /* (Auto: its root only) */
                h[(a[i].m.note + (uint32_t)c->iv[k]) % 12u] += w;
            if (a[i].m.chord == EQC_CUSTOM)                /* (Custom: its notes too) */
                for (k = 0; k < 4u; k++)
                    if (a[i].m.civ[k] != EQ_CIV_OFF)
                        h[(uint32_t)((int32_t)a[i].m.note + a[i].m.civ[k] + 120) % 12u] += w;
            any = 1;
        }
    }
    return any;
}
/* the best of the 24 keys (Krumhansl-Kessler profiles, as the prototype). The correlation's spread of the
 * histogram is the same for every key, so each profile's share is a constant: Y (12 p - sum p) and C (2^24 /
 * the root of its sum of squares) */
static uint32_t eq_key_detect(uint32_t p, int32_t skip)
{
    static const int16_t Y[2][12] = {{3441, -1503, -3, -1383, 1077, 729, -1155, 2049, -1311, 213, -1431, -723},
                                     {3145, -1235, -227, 2005, -1331, -215, -1403, 1249, 325, -1223, -443, -647}};
    static const int32_t C[2] = {3195, 3494};
    int32_t h[12];
    int64_t best = INT64_MIN;
    uint32_t k, m, i, key = EQ_NOKEY;
    if (!eq_key_hist(p, skip, h) && !eq_key_hist(p, -1, h))
        return EQ_NOKEY;
    for (k = 0; k < 12u; k++)
        for (m = 0; m < 2u; m++) {
            int64_t n = 0;
            for (i = 0; i < 12u; i++)
                n += (int64_t)h[(i + k) % 12u] * Y[m][i];
            n *= C[m];
            if (n > best) {
                best = n;
                key = k + 16u * m;
            }
        }
    return key;
}
static void eq_keys_update(void)                           /* (the UI, after an edit) */
{
    uint32_t p, t;
    for (p = 0; p < EQ_PARTS; p++)
        for (t = 0; t < EQ_TRACKS; t++)
            eq_keys[p][t] = (uint8_t)((eqs.used >> p) & 1u ? eq_key_detect(p, (int32_t)t) : EQ_NOKEY);
}
static void eq_key_name(char *b, uint32_t key)             /* "C maj", "F# min", "?" */
{
    if (key == EQ_NOKEY) {
        str_cpy(b, "?", 8);
        return;
    }
    str_cpy(b, EQ_NN[key & 15u], 8);
    eq_cat(b, key & 16u ? " min" : " maj", 8);
}
/* the chord of the key on this root, with its seventh; outside the key (or no key): Major */
static uint32_t eq_fit_chord(uint32_t root, uint32_t key)
{
    static const uint8_t SC[2][7] = {{0, 2, 4, 5, 7, 9, 11}, {0, 2, 3, 5, 7, 8, 10}};
    const uint8_t *sc;
    uint32_t d, r, iv[3], j;
    if (key == EQ_NOKEY)
        return EQC_MAJOR;
    sc = SC[(key >> 4) & 1u];
    r = (root + 12u - (key & 15u) % 12u) % 12u;
    for (d = 0; d < 7u && sc[d] != r; d++)
        ;
    if (d == 7u)
        return EQC_MAJOR;
    for (j = 0; j < 3u; j++) {                             /* the third, fifth and seventh above it in the scale */
        uint32_t s = d + 2u * (j + 1u);
        iv[j] = sc[s % 7u] + (s >= 7u ? 12u : 0u) - sc[d];
    }
    if (iv[0] == 4u && iv[1] == 7u)
        return iv[2] == 11u ? EQC_MAJ7 : EQC_7;
    if (iv[0] == 3u && iv[1] == 7u)
        return EQC_MIN7;
    if (iv[0] == 3u && iv[1] == 6u)
        return EQC_M7B5;
    return EQC_MAJOR;
}
/* the chord a step plays (Auto resolved for track t in part p) */
static uint32_t eq_chord_of(uint32_t ci, uint32_t root, uint32_t p, uint32_t t)
{
    ci = ci < EQ_NCHORD ? ci : EQC_SINGLE;
    return ci == EQC_AUTO ? eq_fit_chord(root, eq_keys[p][t]) : ci;
}
/* its notes (at most 6; civ: a custom chord's intervals) */
static uint32_t eq_chord_notes(uint8_t *out, uint32_t ci, uint32_t root, const int8_t *civ, uint32_t p, uint32_t t)
{
    uint32_t r = eq_chord_of(ci, root, p, t), k, n = 1;
    const eq_chord_t *c = &EQ_CHORDS[r];
    if (r == EQC_CUSTOM) {
        out[0] = (uint8_t)root;
        for (k = 0; k < 4u; k++)
            if (civ[k] != EQ_CIV_OFF)
                out[n++] = (uint8_t)eq_clamp((int32_t)root + civ[k], 0, 127);
        return n;
    }
    for (k = 0; k < c->n; k++)
        out[k] = (uint8_t)(root + (uint32_t)c->iv[k]);
    return c->n;
}
/* a custom chord's notes from chord ci on the step (the notes above the root; past the fourth left out) */
static void eq_civ_seed(eq_step_t *s, uint32_t ci, uint32_t p, uint32_t t)
{
    const eq_chord_t *c = &EQ_CHORDS[eq_chord_of(ci, s->m.note, p, t)];
    uint32_t k;
    for (k = 0; k < 4u; k++)
        s->m.civ[k] = (int8_t)(k + 1u < c->n ? c->iv[k + 1u] : EQ_CIV_OFF);
}

/* ------------------------------------------------------------------ seeds --- */
/* genre templates from near the equator (the prototype's SEEDS): New part > Seed: a part made from one, each track by
 * its instrument. Drum and percussion lanes (ours: kit Kick Snare Rim Hat Open hat Cowbell; percussion Conga hi,
 * Conga lo, Guiro, Shaker, Wood block, Log; 0 none): X Accent, x Neutral, g Ghost, ? maybe (Neutral, half the time),
 * o maybe (Ghost, a third of the time), . rest. Mallet and Voices walk the scale on the mel rhythm; the Organ plays
 * held notes (tied over seg steps) or stabs on its rhythm, on the progression (scale degrees); the Pad holds the
 * progression too, with its chords (diatonic, sevenths) when the scale has 7 notes.
 * A seed is a starting point for a vibe, not the genre done right: every take loosens it (eq_loose, eq_take_t), so
 * no two are the same. */
enum { EQO_PAD, EQO_STAB };
typedef struct {
    const char *name;
    uint8_t sig, len, swing, root, n;                      /* (sig: EQ_SIGS) */
    int8_t scale[7];
    const char *drum[6], *perc[6], *mel;
    uint8_t ostyle;
    const char *orhythm;
    uint8_t prog[4], np, seg;
} eq_seed_t;
static const eq_seed_t EQ_SEEDS[] = {
    {"Calypso", 2, 16, 54, 72, 7, {0, 2, 4, 5, 7, 9, 11},
     {"X...x...X...x...", "....X..g....X..g", "..x..x....x..x..", "gxgxgxgxgxgxgxgx"},
     {"...x..x....x..x.", "x.......x.......", 0, ".x.x.x.x.x.x.x.x"},
     "x.xx.x.?x.xx.?.x", EQO_STAB, "..x...x...x...x.", {0, 3, 4, 0}, 4, 4},
    {"Cumbia", 2, 16, 50, 69, 7, {0, 2, 3, 5, 7, 8, 10},
     {"X.......x.......", "....x.......x...", "..o...o...o...o.", "..x...x...x...x."},
     {"..x..x....x..x..", "x.......x.......", "X.gxX.gxX.gxX.gx"},
     "x.?.x.x.?.x.x?..", EQO_STAB, "..x...x...x...x.", {0, 5, 6, 4}, 4, 4},
    {"Samba", 0, 16, 56, 67, 7, {0, 2, 4, 5, 7, 9, 10},
     {"g...X...g...X...", "xgxxxgxxxgxxxgxx", "X.X..X.X.X.X..X.", "o.o.o.o.o.o.o.o."},
     {"....x..?....x..?", "..x.......x.....", 0, "xgxgxgxgxgxgxgxg"},
     "x.?x.?x.?.x?.x.?", EQO_PAD, 0, {0, 4}, 2, 8},
    {"Baiao", 0, 16, 52, 69, 7, {0, 2, 4, 6, 7, 9, 10},
     {"X..x....X..x....", "....x.......x...", 0, "xgXgxgXgxgXgxgXg"},
     {0, "X..x....X..x....", 0, "xgXgxgXgxgXgxgXg"},
     "x.x.?x.x?.x.?x.x", EQO_PAD, 0, {0, 4}, 2, 8},
    {"Highlife", 4, 12, 50, 67, 5, {0, 2, 4, 7, 9},
     {"X.....x.....", "...x.....x..", "X.x.xx.x.x.x", "..o..o..o..o"},
     {"...x.....x.x", "x.....x..x..", 0, "xggxggxggxgg"},
     "x.?x.?x.x?.x", EQO_PAD, 0, {0, 3}, 2, 6},
    {"Afrobeat", 2, 16, 58, 62, 7, {0, 2, 3, 5, 7, 9, 10},
     {"X.....x...x.....", "....x..g....x.g.", "..x.......x..x..", "xgxgxxgxxgxgxxgx"},
     {"..x...x..x....x.", "x.....x.........", 0, "xgxgxgxgxgxgxgxg"},
     "x.x.?.x.x.?.x.x.", EQO_STAB, "..x.x..x..x.x..x", {0, 3}, 2, 8},
    {"Soukous", 2, 16, 50, 76, 7, {0, 2, 4, 5, 7, 9, 11},
     {"X...x...X...x...", "....x.......x...", "xgxgxgxgxgxgxgxg", "x.x.x.x.x.x.x.x."},
     {"..x..x....x..x.."},
     "xxxxxxxxx?x?xxx?", EQO_PAD, 0, {0, 3, 4, 3}, 4, 4},
    {"Maqsum", 2, 16, 50, 62, 7, {0, 1, 4, 5, 7, 8, 10},
     {"X.......x.......", "..x...x.....x...", "o..o..o..o..o..o", ".o.o.o.o.o.o.o.o"},
     {"..x...x.....x...", "X.......x.......", 0, "xgxgxgxgxgxgxgxg"},
     "x.x?x.x.x?x.xx.?", EQO_PAD, 0, {0}, 1, 16},
    {"Benga", 2, 16, 50, 69, 7, {0, 2, 4, 5, 7, 9, 11},
     {"X.x.X.x.X.x.X.x.", "....x.......x...", "..x...x...x...x.", "gxgxgxgxgxgxgxgx"},
     {0, 0, 0, "xgxgxgxgxgxgxgxg"},
     "x.x.x?x.x.x.x?x.", EQO_STAB, "x.x.x.x.x.x.x.x.", {0, 4, 3, 4}, 4, 4},
    {"Khaleeji", 4, 12, 50, 64, 7, {0, 1, 3, 5, 7, 8, 10},
     {"X.....x.x...", "...x.....x..", "...X.....X..", "..o..o..o..o"},
     {"...x..x..x..", "X.....x.x...", 0, "xggxggxggxgg"},
     "x.?x.x?.x.x.", EQO_PAD, 0, {0}, 1, 12},
    {"Bhangra", 2, 16, 58, 74, 7, {0, 2, 4, 5, 7, 9, 10},
     {"X.....x...X.....", "....X.......X...", "..x..x.x..x..x.x", "x.x.x.x.x.x.x.x."},
     {"..x..x.x..x..x.x", "X.....x...X.....", 0, ".x.x.x.x.x.x.x.x"},
     "xx.xx.x.xx.xx.x.", EQO_PAD, 0, {0, 4}, 2, 8},
    {"Carnatic", 2, 16, 50, 62, 7, {0, 1, 4, 5, 7, 8, 11},
     {"X.......x..x....", "..x.x.....x.x...", "x..x..x.x..x..x.", "o.o.o.o.o.o.o.o."},
     {"x..x..x.x..x..x.", "X.......x......."},
     "x.xx.xx.x.xx.xx.", EQO_PAD, 0, {0, 4}, 2, 8},
    {"Gamelan", 2, 16, 50, 64, 5, {0, 1, 3, 7, 8},
     {"X...............", "........x.......", "....x.......x...", "..x...x...x...x."},
     {"..o...o...o...o.", "x..x.x..x..x.x.."},
     "xxxxxxxxxxxxxxxx", EQO_PAD, 0, {0, 2, 1, 3}, 4, 4}};
#define EQ_NSEED (sizeof EQ_SEEDS / sizeof EQ_SEEDS[0])

/* the prototype's random numbers (mulberry32): 0 .. 2^32 - 1 */
static uint32_t eq_rand(uint32_t *s)
{
    uint32_t t = *s += 0x6D2B79F5u;
    t = (t ^ (t >> 15)) * (t | 1u);
    t = (t + ((t ^ (t >> 7)) * (t | 61u))) ^ t;
    return t ^ (t >> 14);
}
static uint32_t eq_tpl(char c, uint32_t *rs)               /* a template's step: its level, 0 a rest */
{
    switch (c) {
    case 'X': return 3u;
    case 'x': return 2u;
    case 'g': return 1u;
    case '?': return eq_rand(rs) < 0x80000000u ? 2u : 0u;  /* (half the time) */
    case 'o': return eq_rand(rs) < 0x5999999Au ? 1u : 0u;  /* (35%) */
    }
    return 0;
}
static uint32_t eq_rn(uint32_t *rs, uint32_t n)           /* 0 .. n-1 */
{
    return (uint32_t)(((uint64_t)eq_rand(rs) * n) >> 32);
}
static int eq_pc(uint32_t *rs, uint32_t pct)                /* true pct% of the time */
{
    return eq_rn(rs, 100u) < pct;
}
/* a template step loosened: hits dropped now and then (never step 0's) or a level up or down, the odd rest played */
static uint32_t eq_loose(char c, uint32_t i, uint32_t *rs)
{
    uint32_t lv = eq_tpl(c, rs);
    if (lv) {
        if (i && eq_pc(rs, 12u))
            return 0;
        if (eq_pc(rs, 20u))
            lv = eq_clamp((int32_t)lv + (eq_pc(rs, 50u) ? 1 : -1), 1, 3);
    } else if (eq_pc(rs, 7u))
        lv = eq_pc(rs, 65u) ? 1u : 2u;
    return lv;
}
/* what one take shares across its tracks: the progression, shuffled a little */
typedef struct {
    uint8_t prog[4];
} eq_take_t;
static void eq_take(eq_take_t *tk, const eq_seed_t *g, uint32_t *rs)
{
    static const uint8_t ALT[5] = {0, 3, 4, 5, 1};          /* degrees a chord may wander to */
    uint32_t r = eq_pc(rs, 40u) ? eq_rn(rs, g->np) : 0u, i;
    for (i = 0; i < g->np; i++) {
        uint32_t d = g->prog[(i + r) % g->np];
        if (eq_pc(rs, 25u))
            d = ALT[eq_rn(rs, 5u)] % g->n;
        tk->prog[i] = (uint8_t)d;
    }
}
static uint32_t eq_deg(const eq_seed_t *g, uint32_t base, uint32_t d)   /* scale degree d (up) over base */
{
    return base + (uint32_t)g->scale[d % g->n] + 12u * (d / g->n);
}
/* track t's sequence in slot s from seed g, by its instrument */
static void eq_seed_seq(uint32_t s, const eq_seed_t *g, const eq_take_t *tk, uint32_t t, uint32_t *rs)
{
    static const int8_t WALK[7] = {-2, -1, -1, 0, 1, 1, 2};
    eq_step_t *q = eq_steps[s];
    uint32_t in = eqs.instr[t], kind = EQ_INST[in].kind, len = g->len, base = g->root - 12u, i, k, l;
    eq_seqh[s].len = (uint8_t)len;
    eq_seqh[s].sig = g->sig;
    eq_seqh[s].swing = (uint8_t)eq_clamp((int32_t)g->swing + (int32_t)eq_rn(rs, 9u) - 4, 50, 66);
    memset(q, 0, sizeof eq_steps[s]);
    if (!eq_inst_melodic(in)) {
        const char *const *src = kind == K_DRUM ? g->drum : g->perc;
        for (l = 0; l < EQ_INST[in].nlane; l++) {
            if (src[l]) {
                for (i = 0; i < len; i++) {
                    uint32_t lv = eq_loose(src[l][i], i, rs);
                    if (lv)
                        q[i].lane[l] = EQ_HIT(lv, 0u, EQ_RT_DEF);
                }
            } else if (eq_pc(rs, 40u)) {                    /* a lane the seed leaves out: sometimes a sparse part */
                static const uint8_t EVERY[4] = {3, 4, 6, 8};
                uint32_t e = EVERY[eq_rn(rs, 4u)], o = eq_rn(rs, e);
                for (i = o; i < len; i += e)
                    if (eq_pc(rs, 75u))
                        q[i].lane[l] = EQ_HIT(1u + eq_rn(rs, 2u), 0u, EQ_RT_DEF);
            }
        }
        return;
    }
    if (kind == K_MALLET || kind == K_VOICE) {              /* a walk over two octaves of the scale */
        int32_t d = (int32_t)g->n + (kind == K_VOICE ? 2 : 0) + (int32_t)eq_rn(rs, 5u) - 2;
        for (i = 0; i < len; i++) {
            uint32_t lv = eq_loose(g->mel[i], i, rs);
            if (!lv)
                continue;
            d = eq_clamp(d + WALK[(uint32_t)(((uint64_t)eq_rand(rs) * 7u) >> 32)], 0, 2 * g->n - 1);
            q[i].m.note = (uint8_t)eq_deg(g, base, (uint32_t)d);
            q[i].m.lv = (uint8_t)lv;
            q[i].m.rt = EQ_RT_DEF;
        }
        return;
    }
    if (kind == K_ORGAN && g->ostyle == EQO_STAB) {         /* stabs on the rhythm, a third up now and then */
        for (i = 0; i < len; i++) {
            uint32_t lv = eq_loose(g->orhythm[i], i, rs);
            if (!lv)
                continue;
            q[i].m.note = (uint8_t)eq_deg(g, base, tk->prog[i / g->seg % g->np] + (eq_rand(rs) < 0x40000000u ? 2u : 0u));
            q[i].m.lv = (uint8_t)lv;
            q[i].m.rt = EQ_RT_DEF;
        }
        return;
    }
    for (k = 0; k * g->seg < len; k++) {                   /* held notes: one a segment, tied to its last step */
        uint32_t st = k * g->seg, en = (st + g->seg < len ? st + g->seg : len) - 1u, d = tk->prog[k % g->np];
        q[st].m.note = (uint8_t)eq_deg(g, base, d);
        q[st].m.lv = 2;
        q[st].m.rt = EQ_RT_DEF;
        if (en > st)
            q[en].m.note = EQ_TIE;
        if (kind == K_PAD && g->n >= 7u) {                 /* the chord the scale builds on it, with its seventh */
            uint32_t iv[3], j;
            for (j = 0; j < 3u; j++) {
                uint32_t e = d + 2u * (j + 1u);
                iv[j] = ((uint32_t)g->scale[e % g->n] + (e >= g->n ? 12u : 0u) + 12u - (uint32_t)g->scale[d % g->n]) % 12u;
            }
            q[st].m.chord = (uint8_t)(iv[0] == 4u && iv[1] == 7u ? (iv[2] == 11u ? EQC_MAJ7 : EQC_7)
                                      : iv[0] == 3u && iv[1] == 7u ? EQC_MIN7
                                      : iv[0] == 3u && iv[1] == 6u ? EQC_M7B5 : EQC_SUS2);
        }
    }
}
/* a new part from seed g (4 bars, as the prototype's); -1 when there is no room */
static int eq_part_seed(const eq_seed_t *g, uint32_t *rs)
{
    int p = eq_next_part();
    uint32_t t;
    eq_take_t tk;
    if (eq_part_room())
        return -1;
    eq_take(&tk, g, rs);
    for (t = 0; t < EQ_TRACKS; t++) {
        uint32_t s = (uint32_t)eq_seq_new(t, -1);
        eq_seed_seq(s, g, &tk, t, rs);
        eqs.pseq[p][t] = (uint8_t)s;
    }
    eqs.bars[p] = 4;
    eqs.used |= (uint8_t)(1u << p);
    return p;
}
/* part p unmade: its sequences freed (a preview's, in no block and sharing none) */
static void eq_part_drop(uint32_t p)
{
    uint32_t t;
    for (t = 0; t < EQ_TRACKS; t++)
        eq_seqh[eqs.pseq[p][t]].track = EQ_FREE;
    eqs.used &= (uint8_t)~(1u << p);
}
