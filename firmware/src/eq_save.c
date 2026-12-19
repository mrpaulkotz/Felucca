/* SPDX-License-Identifier: GPL-3.0-only */
/* EQUATOR: the songs in flash. 8 slots in 9 areas of 7 sectors (28 KB: the largest song, every sequence at 64 steps,
 * fits). A save goes to the area no slot holds, its header written last; the slot's old area is then the spare. At
 * power-on the newest valid copy of each slot wins (a save torn by a power cut leaves the old one), and the song
 * saved last is loaded.
 *
 * Where: Felucca's user-sample slots (0xA0000..0xD7FFF, 8 areas; EQUATOR has no user samples, and the web editor's
 * sample writes are refused in this build: editor.c) and its project slots (0x97000..0x9DFFF, the 9th; EQUATOR's
 * screens never save a Felucca project). Both are in storage.c's st_erase / st_prog window. On the host (no
 * FELUCCA_FLASH) a RAM image stands in.
 *
 * An area: a 32-byte header at 0 (magic, version, slot, seq, payload length and CRC, the header's CRC), the payload
 * from 256: the song (eqs), the tempo, each track's envelope, the sequence headers, each sequence's steps up to its
 * length, the performance FX recording. */
#define EQF_SLOTS 8u
#define EQF_AREAS 9u
#define EQF_SECT 4096u
#define EQF_AREA (7u * EQF_SECT)
#define EQF_PAY 256u
#define EQF_MAGIC 0x31535145u                       /* "EQS1" */
#define EQF_VER 3u                                  /* (2: Track FX pages, the Mixer EQ; 3: 12-byte steps in 32
                                                     * slots, 6 drum lanes. A version 2 song loads converted) */
static const uint32_t EQF_BASE[EQF_AREAS] = {0xA0000u, 0xA7000u, 0xAE000u, 0xB5000u, 0xBC000u, 0xC3000u, 0xCA000u,
                                             0xD1000u, 0x97000u};
typedef struct {
    uint32_t magic;
    uint16_t ver, slot;
    uint32_t seq, len, crc, size_eqs, rsv, hcrc;
} eqf_hdr_t;
_Static_assert(sizeof(eqf_hdr_t) == 32u, "eqf_hdr_t: 32 bytes");

static struct {
    int8_t area[EQF_SLOTS];                         /* each slot's area, -1 empty */
    uint32_t seq[EQF_SLOTS], top;                   /* its copy's number; the highest */
    char name[EQF_SLOTS][12];
    uint8_t slot;                                   /* the slot the song on screen belongs to */
    uint8_t scanned;
    uint8_t page[256];                              /* the page being written */
    uint32_t at, n, crc;                            /* writing / reading: where, payload bytes so far, its CRC */
} eqf;

#if FELUCCA_FLASH
static int eqf_erase(uint32_t off) { int rc = st_erase(off); fm1_wdt_feed(); return rc; }
static int eqf_prog(uint32_t off, const void *src, uint32_t n) { return st_prog(off, src, n); }
static int eqf_read(uint32_t off, void *dst, uint32_t n) { return st_read(off, dst, n); }
#else
static uint8_t eqf_nor[0xD8000u - 0x97000u];       /* (host: 0x97000..0xD7FFF) */
static uint8_t *eqf_host(uint32_t off) { return &eqf_nor[off - 0x97000u]; }
static int eqf_erase(uint32_t off) { memset(eqf_host(off), 0xFF, EQF_SECT); return 0; }
static int eqf_prog(uint32_t off, const void *src, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        eqf_host(off)[i] &= ((const uint8_t *)src)[i];   /* (NOR: bits only go to 0) */
    return 0;
}
static int eqf_read(uint32_t off, void *dst, uint32_t n) { memcpy(dst, eqf_host(off), n); return 0; }
#endif

static uint32_t eqf_crc_add(uint32_t c, const void *p, uint32_t n)   /* CRC-32 (zlib's), a bit at a time */
{
    const uint8_t *b = p;
    uint32_t k;
    while (n--) {
        c ^= *b++;
        for (k = 0; k < 8u; k++)
            c = c & 1u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return c;
}
static uint32_t eqf_hcrc(const eqf_hdr_t *h) { return ~eqf_crc_add(0xFFFFFFFFu, h, sizeof *h - 4u); }

/* ---- writing: the payload page by page (no 28 KB buffer), the header last */
static int eqf_put(const void *src, uint32_t n)
{
    const uint8_t *s = src;
    eqf.crc = eqf_crc_add(eqf.crc, src, n);
    while (n) {
        uint32_t i = eqf.n % 256u, k = 256u - i < n ? 256u - i : n;
        if (eqf.n + k > EQF_AREA - EQF_PAY)
            return -1;
        memcpy(eqf.page + i, s, k);
        eqf.n += k;
        s += k;
        n -= k;
        if (!(eqf.n % 256u) && eqf_prog(eqf.at + EQF_PAY + eqf.n - 256u, eqf.page, 256u))
            return -2;
    }
    return 0;
}
/* ---- reading: from the area, in order (the CRC checked first, by eqf_valid) */
static int eqf_get(void *dst, uint32_t n)
{
    if (eqf.n + n > EQF_AREA - EQF_PAY || eqf_read(eqf.at + EQF_PAY + eqf.n, dst, n))
        return -1;
    eqf.n += n;
    return 0;
}

/* area a's header, if its header and payload check out */
static int eqf_valid(uint32_t a, eqf_hdr_t *h)
{
    uint32_t off = 0, c = 0xFFFFFFFFu;
    uint8_t b[256];
    if (eqf_read(EQF_BASE[a], h, sizeof *h) || h->magic != EQF_MAGIC || (h->ver != EQF_VER && h->ver != 2u) ||
        h->slot >= EQF_SLOTS ||
        h->len > EQF_AREA - EQF_PAY || h->hcrc != eqf_hcrc(h) || h->size_eqs != sizeof eqs)
        return 0;
    while (off < h->len) {
        uint32_t k = h->len - off < 256u ? h->len - off : 256u;
        if (eqf_read(EQF_BASE[a] + EQF_PAY + off, b, k))
            return 0;
        c = eqf_crc_add(c, b, k);
        off += k;
    }
    return ~c == h->crc;
}
static void eqf_scan(void)                          /* the slots' newest copies */
{
    uint32_t a, s;
    eqf_hdr_t h;
    for (s = 0; s < EQF_SLOTS; s++)
        eqf.area[s] = -1;
    eqf.top = 0;
    for (a = 0; a < EQF_AREAS; a++)
        if (eqf_valid(a, &h) && (eqf.area[h.slot] < 0 || (int32_t)(h.seq - eqf.seq[h.slot]) > 0)) {
            eqf.area[h.slot] = (int8_t)a;
            eqf.seq[h.slot] = h.seq;
            eqf.top = (int32_t)(h.seq - eqf.top) > 0 ? h.seq : eqf.top;
            eqf_read(EQF_BASE[a] + EQF_PAY, eqf.name[h.slot], sizeof eqf.name[0]);   /* (eqs.name: first) */
            eqf.name[h.slot][sizeof eqf.name[0] - 1u] = 0;
        }
    eqf.scanned = 1;
}

/* the current song into slot s: 0 saved, else an error. Stops the song (the steps must hold still) */
static int eq_save_song(uint32_t s)
{
    uint32_t a, t, k;
    int used[EQF_AREAS] = {0}, rc = 0;
    eqf_hdr_t h;
    uint16_t nev;
    if (!eqf.scanned)
        eqf_scan();
    if (s >= EQF_SLOTS)
        return -1;
    eq_play_stop();
    for (k = 0; k < EQF_SLOTS; k++)
        if (eqf.area[k] >= 0)
            used[eqf.area[k]] = 1;
    for (a = 0; a < EQF_AREAS && used[a]; a++)      /* the spare */
        ;
    if (a == EQF_AREAS)
        return -3;
    eqf.at = EQF_BASE[a];
    for (k = 0; k < EQF_AREA / EQF_SECT && !rc; k++)
        rc = eqf_erase(eqf.at + k * EQF_SECT);
    if (rc)
        return -2;
    eqf.n = 0;
    eqf.crc = 0xFFFFFFFFu;
    str_cpy(eqs.name, "Song 1", sizeof eqs.name);
    eqs.name[5] = (char)('1' + s);
    rc |= eqf_put(&eqs, sizeof eqs);
    rc |= eqf_put(&song.g[G_BPM], sizeof song.g[G_BPM]);
    for (t = 0; t < EQ_TRACKS; t++) {
        int16_t env[4] = {trk[t].p[P_ATK], trk[t].p[P_DEC], trk[t].p[P_REL], trk[t].p[P_SUS]};
        rc |= eqf_put(env, sizeof env);
    }
    rc |= eqf_put(eq_seqh, sizeof eq_seqh);
    for (k = 0; k < EQ_SEQS; k++)
        if (eq_seqh[k].track != EQ_FREE)
            rc |= eqf_put(eq_steps[k], eq_seqh[k].len * sizeof(eq_step_t));
    nev = eqx.nev;
    rc |= eqf_put(&nev, sizeof nev);
    rc |= eqf_put(eqx_ev, nev * sizeof eqx_ev[0]);
    if (!rc && eqf.n % 256u && eqf_prog(eqf.at + EQF_PAY + eqf.n / 256u * 256u, eqf.page, eqf.n % 256u))
        rc = -2;
    if (rc)
        return rc;
    memset(&h, 0, sizeof h);                        /* the commit: the header, last */
    h.magic = EQF_MAGIC;
    h.ver = EQF_VER;
    h.slot = (uint16_t)s;
    h.seq = eqf.top + 1u;
    h.len = eqf.n;
    h.crc = ~eqf.crc;
    h.size_eqs = sizeof eqs;
    h.hcrc = eqf_hcrc(&h);
    if (eqf_prog(eqf.at, &h, sizeof h))
        return -2;
    eqf.area[s] = (int8_t)a;
    eqf.seq[s] = h.seq;
    eqf.top = h.seq;
    str_cpy(eqf.name[s], eqs.name, sizeof eqf.name[s]);
    eqf.slot = (uint8_t)s;
    return 0;
}

/* slot s emptied: every copy of it in flash erased (its header's sector: an older copy would come back at the next
 * scan otherwise). 0 done, else an error. Stops the song */
static int eq_erase_slot(uint32_t s)
{
    uint32_t a;
    eqf_hdr_t h;
    int rc = 0;
    if (!eqf.scanned)
        eqf_scan();
    if (s >= EQF_SLOTS)
        return -1;
    eq_play_stop();
    for (a = 0; a < EQF_AREAS; a++)
        if (eqf_valid(a, &h) && h.slot == s)
            rc |= eqf_erase(EQF_BASE[a]);
    eqf.area[s] = -1;
    eqf.name[s][0] = 0;
    return rc;
}

/* a version 2 song's sequences (48 slots of 8-byte steps, 4 lanes) into ours: the first 32 in use kept (a track's
 * part playing one left out gets another of the track's), the hits' and notes' own bits as they were */
#define EQF_SEQS2 48u
static void eqf_get_v2(void)
{
    eq_seqh_t h2[EQF_SEQS2];
    uint8_t map[EQF_SEQS2], b[8];
    uint32_t k, m = 0, i, p, t;
    eqf_get(h2, sizeof h2);
    for (k = 0; k < EQ_SEQS; k++) {
        eq_seqh[k].track = EQ_FREE;
        memset(eq_steps[k], 0, sizeof eq_steps[k]);
    }
    for (k = 0; k < EQF_SEQS2; k++) {
        int keep = h2[k].track < EQ_TRACKS && h2[k].len <= EQ_STEPS && m < EQ_SEQS;
        int mel = h2[k].track < EQ_TRACKS && eq_inst_melodic(eqs.instr[h2[k].track]);
        map[k] = 0xFFu;
        if (h2[k].track >= EQ_TRACKS || h2[k].len > EQ_STEPS)
            continue;
        if (keep) {
            map[k] = (uint8_t)m;
            eq_seqh[m] = h2[k];
        }
        for (i = 0; i < h2[k].len; i++) {
            eqf_get(b, sizeof b);
            if (!keep)
                continue;
            if (mel) {
                eq_step_t *s = &eq_steps[m][i];
                s->m.note = b[0];
                s->m.lv = b[1];
                s->m.roll = b[2];
                s->m.rt = b[3];
                s->m.chord = b[4];
            } else {
                uint32_t l;
                for (l = 0; l < 4u; l++)
                    eq_steps[m][i].lane[l] = (uint16_t)((b[2u * l] | b[2u * l + 1u] << 8) & 0x1FFu);
            }
        }
        m += (uint32_t)keep;
    }
    for (p = 0; p < EQ_PARTS; p++)
        for (t = 0; t < EQ_TRACKS; t++) {
            uint32_t o = eqs.pseq[p][t], n = o < EQF_SEQS2 ? map[o] : 0xFFu;
            for (k = 0; n == 0xFFu && k < EQ_SEQS; k++)
                if (eq_seqh[k].track == t)
                    n = k;
            if (n == 0xFFu) {                       /* (none of the track's left: an empty one) */
                int s = eq_seq_new(t, -1);
                n = s >= 0 ? (uint32_t)s : 0u;
            }
            eqs.pseq[p][t] = (uint8_t)n;
        }
}

/* slot s into the song: 0 loaded, else an error (the song as it was if the slot is empty or does not check out) */
static int eq_load_song(uint32_t s)
{
    uint32_t t, k;
    eqf_hdr_t h;
    uint16_t nev;
    int16_t bpm;
    if (!eqf.scanned)
        eqf_scan();
    if (s >= EQF_SLOTS || eqf.area[s] < 0 || !eqf_valid((uint32_t)eqf.area[s], &h))
        return -1;
    eq_play_stop();
    eqf.at = EQF_BASE[eqf.area[s]];
    eqf.n = 0;
    fm1_irq_off();                                  /* (the audio reads the steps and the effects) */
    eqf_get(&eqs, sizeof eqs);
    eqf_get(&bpm, sizeof bpm);
    song.g[G_BPM] = (int16_t)eq_clamp(bpm, 40, 240);
    for (t = 0; t < EQ_TRACKS; t++)
        eqs.instr[t] = (uint8_t)(eqs.instr[t] < EQ_NINST ? eqs.instr[t] : 0u);
    fm1_irq_on();
    {
        int16_t env[EQ_TRACKS][4];
        eqf_get(env, sizeof env);
        fm1_irq_off();
        if (h.ver == 2u) {
            eqf_get_v2();
        } else {
            eqf_get(eq_seqh, sizeof eq_seqh);
            for (k = 0; k < EQ_SEQS; k++) {
                if (eq_seqh[k].track != EQ_FREE && (eq_seqh[k].track >= EQ_TRACKS || eq_seqh[k].len > EQ_STEPS))
                    eq_seqh[k].track = EQ_FREE;      /* (never: the CRC checked out) */
                memset(eq_steps[k], 0, sizeof eq_steps[k]);
                if (eq_seqh[k].track != EQ_FREE)
                    eqf_get(eq_steps[k], eq_seqh[k].len * sizeof(eq_step_t));
            }
        }
        eqf_get(&nev, sizeof nev);
        nev = nev > EQX_NEV ? EQX_NEV : nev;
        eqf_get(eqx_ev, nev * sizeof eqx_ev[0]);
        eqx.nev = nev;
        eqx.ai = 0;
        fm1_irq_on();
        for (t = 0; t < EQ_TRACKS; t++) {
            eq_sound(t);                            /* (the preset, then its envelope as saved) */
            trk[t].p[P_ATK] = env[t][0];
            trk[t].p[P_DEC] = env[t][1];
            trk[t].p[P_REL] = env[t][2];
            trk[t].p[P_SUS] = env[t][3];
        }
    }
    eq_mix_apply();
    eqf.slot = (uint8_t)s;
    return 0;
}

/* power-on: the song saved last, if any (its slot the current one) */
static void eq_load_last(void)
{
    uint32_t s, best = EQF_SLOTS;
    eqf_scan();
    for (s = 0; s < EQF_SLOTS; s++)
        if (eqf.area[s] >= 0 && (best == EQF_SLOTS || (int32_t)(eqf.seq[s] - eqf.seq[best]) > 0))
            best = s;
    eqf.slot = 0;
    if (best < EQF_SLOTS)
        eq_load_song(best);
}
