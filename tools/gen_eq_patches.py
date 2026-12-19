#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""EQUATOR: our instruments (firmware/src/eq_eng.c plays them), transcribed from the prototype's voice()
(equator-fm/prototype/index.html) in its own terms: seconds, Hz, ratios of the note, Web Audio's filters.

  gen_eq_patches.py OUT.h

A patch is a few ops. An op is an oscillator (sine, triangle, saw, square) or noise, with a pitch (a ratio of the
note, or Hz) that can glide, a gain envelope of segments, up to two filters of its own, and it goes to the patch's
bus (up to two filters more) or straight out. Times become control blocks of 32 samples at 44.1 kHz; pitches 1/16
semitone (MIDI x 16); gains Q15 (1.0 = Web Audio's full scale).

Gain envelopes are the prototype's:
  G(a, pk, dec, at)   0 until at, linear to pk over a, then exponential to 0.0001 over dec (Web Audio's
                      exponentialRampToValueAtTime: how fast it falls depends on pk), then silent: the op is done
  EN(lvl, att)        linear to lvl over att, then held while the voice sounds (the Env page's release ends it)
"""
import math
import sys

FS = 44100
CTL = 32
Q15 = 32768

W_SIN, W_TRI, W_SAW, W_SQR, W_NOISE = range(5)
F_LP, F_BP, F_HP = 1, 2, 3
S_LIN, S_EXP, S_HOLD, S_STAY, S_END = range(5)        # gain / pitch segments
INSTS = ["Felt kit", "Mallet", "Organ", "Percussion", "Pad", "Voices"]


def blocks(sec):
    return max(1, int(round(sec * FS / CTL)))


def p16_hz(hz):
    return int(round(16 * (69 + 12 * math.log2(hz / 440))))


def p16_ratio(r):
    return int(round(16 * 12 * math.log2(r)))


def G(a, pk, dec, at=0.0):
    s = []
    if at > 0:
        s.append((S_HOLD, blocks(at), 0, 0))
    s.append((S_LIN, blocks(a), int(round(pk * Q15)), 0))
    n = blocks(dec)
    s.append((S_EXP, n, 3, int(round((1e-4 / pk) ** (1 / n) * (1 << 30)))))
    s.append((S_END, 0, 0, 0))
    return s


def EN(lvl, att):
    return [(S_LIN, blocks(att), int(round(lvl * Q15)), 0), (S_STAY, 0, 0, 0)]


def flt(kind, f, q):
    """a filter: f Hz, or ('r', ratio[, cap Hz]) of the note; q Web Audio's (low- / high-pass: dB)"""
    k = 1 / (10 ** (q / 20)) if kind in (F_LP, F_HP) else 1 / q
    if isinstance(f, tuple):
        return (kind, 0, p16_ratio(f[1]), int(round(k * 4096)), p16_hz(f[2]) if len(f) > 2 else 0)
    return (kind, 1, p16_hz(f), int(round(k * 4096)), 0)


def op(wave, f, gain, glide=None, filters=(), bus=True, vib=0.0, fine=0.0):
    """f: Hz, or ('r', ratio) of the note; glide: (f1, seconds) the same way, exponential"""
    pabs = not isinstance(f, tuple)
    p0 = 0 if wave == W_NOISE else p16_hz(f) if pabs else p16_ratio(f[1])
    ps = []
    if glide:
        p1 = p16_hz(glide[0]) if pabs else p16_ratio(glide[0][1])
        ps = [(S_LIN, blocks(glide[1]), p1, 0)]
    ps.append((S_STAY, 0, 0, 0))
    return dict(wave=wave, pabs=int(pabs), p0=p0, pseg=ps, gseg=gain, flt=list(filters), bus=int(bus),
                vib=int(round(vib * 65536)), fine=int(round(fine * 65536)))


def patch(ops, busf=(), vib_hz=0.0):
    return dict(ops=ops, busf=list(busf), vrate=int(round(vib_hz * CTL / FS * 2 ** 32)))


# ------------------------------------------------------------------ the instruments --- #
def felt_kit(v, lane):
    """muted and thumpy: short pitch drops, everything through a low low-pass (the hats around it)"""
    tune, dk = [1, .9, 1.04, .86][v], [1, .75, 1.15, .8][v]
    bus = [flt(F_LP, [1500, 900, 2200, 1100][v], .5)]
    if lane == 0:
        o = [op(W_SIN, 165 * tune, G(.002, 1, .19 * dk), glide=(52 * tune, .035)),
             op(W_NOISE, 0, G(.001, .18, .012), filters=[flt(F_BP, 1100, 1)])]
    elif lane == 1:
        o = [op(W_SIN, 190 * tune, G(.002, .45, .09 * dk), glide=(170 * tune, .03)),
             op(W_SIN, 335 * tune, G(.002, .2, .06 * dk), glide=(320 * tune, .03)),
             op(W_NOISE, 0, G(.002, .35, .11 * dk), filters=[flt(F_BP, 1800, .8)])]
    elif lane == 2:
        o = [op(W_NOISE, 0, G(.001, 1.4, .045), filters=[flt(F_BP, 1250 * tune, 14)]),
             op(W_SIN, 830 * tune, G(.001, .18, .03), glide=(800 * tune, .02))]
    elif lane == 3:
        o = [op(W_NOISE, 0, G(.001, .14, .032 * dk), filters=[flt(F_BP, 7800, 1.2), flt(F_LP, 6500, 0)], bus=False)]
    elif lane == 4:                                         # Open hat: the hat's noise, lower and darker, ringing on
        o = [op(W_NOISE, 0, G(.002, .13, .3 * dk), filters=[flt(F_BP, 6400, 1.1), flt(F_LP, 5000, 0)], bus=False),
             op(W_NOISE, 0, G(.001, .06, .02), filters=[flt(F_BP, 3600, 1.5)], bus=False)]
    else:                                                   # Cowbell: a soft, earthy bell (agogo-like), no squares:
        # two sines a fifth-ish apart settling into pitch, a faint triangle partial and a wooden tick, through the felt
        o = [op(W_SIN, 590 * tune, G(.001, .2, .17 * dk), glide=(562 * tune, .008)),
             op(W_SIN, 885 * tune, G(.001, .12, .12 * dk), glide=(845 * tune, .008)),
             op(W_TRI, 1690 * tune, G(.001, .03, .04 * dk)),
             op(W_NOISE, 0, G(.001, .1, .006), filters=[flt(F_BP, 2200, 1.2)])]
    return patch(o, bus)


def percussion(v, lane):
    tone, dk = [1, .94, 1, 1.18][v], [1, .85, .55, .9][v]
    if lane < 2:                                            # Conga hi, lo
        f = (370 if lane == 0 else 245) * tone
        o = [op(W_SIN, f * 1.35, G(.001, .6, .24 * dk), glide=(f, .018))]
        if v == 1:
            o.append(op(W_SIN, f * 2.3, G(.001, .12, .07), glide=(f * 2.25, .02)))
        o.append(op(W_NOISE, 0, G(.001, .12, .014), filters=[flt(F_BP, 2200, 1.2)]))
    elif lane == 2:                                         # Guiro: eight scrapes
        o = [op(W_NOISE, 0, G(.001, .22 + k * .02, .009, at=k * .017), filters=[flt(F_BP, 2600 * tone + k * 90, 6)])
             for k in range(8)]
    elif lane == 3:                                         # Shaker
        o = [op(W_NOISE, 0, G(.018, .12, .05 * dk), filters=[flt(F_BP, 6200 * tone, 1.1)])]
    elif lane == 4:                                         # Wood block: a hollow knock, a quick drop into its pitch
        f = 1180 * tone
        o = [op(W_SIN, f * 1.06, G(.001, .5, .075 * dk), glide=(f, .006)),
             op(W_SIN, f * 2.62, G(.001, .12, .03 * dk)),
             op(W_NOISE, 0, G(.001, .12, .006), filters=[flt(F_BP, 3500, 1.5)])]
    else:                                                   # Log: a slit drum, low and round, an octave above it
        f = 196 * tone
        o = [op(W_SIN, f * 1.04, G(.002, .6, .4 * dk), glide=(f, .03)),
             op(W_SIN, f * 2.01, G(.002, .16, .17 * dk), glide=(f * 2, .03)),
             op(W_TRI, f * 3.9, G(.001, .05, .05 * dk)),
             op(W_NOISE, 0, G(.001, .1, .01), filters=[flt(F_BP, 900, 1.2)])]
    return patch(o)


def mallet(v):
    """modal mallet: a few decaying partials, soft felt attack, dark"""
    rt, amp, dec, att = [[[1, 4, 10], [1, .22, .05], [.9, .22, .07], .007],
                         [[1, 2.76, 5.4], [1, .32, .09], [.45, .14, .06], .003],
                         [[1, 5.95, 8.5], [1, .2, .06], [1.1, .18, .08], .002],
                         [[1, 3.2, 6.7], [1, .38, .12], [.32, .11, .05], .002]][v]
    o = [op(W_SIN, ('r', rt[i]), G(att, .32 * amp[i], dec[i])) for i in range(3)]
    if v in (1, 3):
        o.append(op(W_NOISE, 0, G(.001, .08, .012), filters=[flt(F_BP, ('r', 3), 3)]))
    return patch(o, [flt(F_LP, ('r', 7, 4200), .4)])


def organ(v):
    """transistor organ: sine drawbars, vibrato (the same Hz on every bar), held while the note sounds"""
    depth, rate = [.003, .002, .019, .004][v], [6.2, 6.2, 6.6, 5.8][v]
    lvl, att = [.2 * 1.45, .2 * .8, .2 * 1.05, .2 * 1.6][v], [.003, .01, .01, .008][v]
    bars = [[[1, .6], [2, .28], [3, .1]], [[1, .45], [2, .3], [4, .12]],
            [[1, .55], [2, .25], [3, .14], [4, .08], [6, .05], [8, .03]], [[.5, .42], [1, .6], [1.5, .2], [2, .16]]][v]
    o = [op(W_SQR if v == 1 and m == 1 else W_SIN, ('r', m), EN(lvl * a, att), vib=depth / m) for m, a in bars]
    if v == 3:                                              # Soft: a 2nd-harmonic percussion, a low thump
        o.append(op(W_SIN, ('r', 2), G(.002, .1, .11)))
        o.append(op(W_SIN, ('r', 1.6), G(.001, .12, .025), glide=(('r', .5), .02)))
    return patch(o, [flt(F_LP, [3200, 1900, 6000, 3400][v], .5)], rate)


def build():
    """every patch, and which one each instrument, variation and lane plays (None: not ours yet)"""
    pats, idx = [], []
    for i, name in enumerate(INSTS):
        rows = []
        for v in range(4):
            lanes = []
            for lane in range(6):
                p = None
                if i == 0:
                    p = felt_kit(v, lane)
                elif i == 3:
                    p = percussion(v, lane)
                elif lane == 0 and i == 1:
                    p = mallet(v)
                elif lane == 0 and i == 2:
                    p = organ(v)
                if p is None:
                    lanes.append(255)
                else:
                    lanes.append(len(pats))
                    pats.append(p)
            rows.append(lanes)
        idx.append(rows)
    return pats, idx


def main():
    pats, idx = build()
    segs, ops, out = [], [], []

    def addseg(s):
        segs.extend(s)
        return len(segs) - len(s)

    maxop = max(len(p["ops"]) for p in pats)
    prow = []
    for p in pats:
        op0 = len(ops)
        for o in p["ops"]:
            f = (o["flt"] + [(0, 0, 0, 0, 0)] * 2)[:2]
            ops.append("{%d, %d, %d, %d, %d, %d, %d, %d, %d, {%s}}" % (
                o["wave"], o["bus"], len(o["flt"]), o["pabs"], o["p0"], addseg(o["pseg"]), addseg(o["gseg"]),
                o["vib"], o["fine"], ", ".join("{%d, %d, %d, %d, %d}" % x for x in f)))
        b = (p["busf"] + [(0, 0, 0, 0, 0)] * 2)[:2]
        prow.append("{%d, %d, %d, %u, {%s}}" % (op0, len(p["ops"]), len(p["busf"]), p["vrate"],
                                                ", ".join("{%d, %d, %d, %d, %d}" % x for x in b)))
    out += ["/* generated by tools/gen_eq_patches.py: do not edit */", "#pragma once", "",
            f"#define EQS_MAXOP {maxop}u", f"#define EQS_NPATCH {len(pats)}u", ""]
    out.append(f"static const eqs_seg_t EQS_SEG[{len(segs)}] = {{")
    out += ["    {%d, %d, %d, %d}," % s for s in segs]
    out.append("};")
    out.append(f"static const eqs_op_t EQS_OP[{len(ops)}] = {{")
    out += ["    " + o + "," for o in ops]
    out.append("};")
    out.append(f"static const eqs_patch_t EQS_PATCH[{len(pats)}] = {{")
    out += ["    " + r + "," for r in prow]
    out.append("};")
    out.append("/* the patch of each instrument, variation (A) and lane (drums and percussion; 0 the others); 255: not "
               "ours yet */")
    out.append("static const uint8_t EQS_OF[6][4][6] = {")
    for i, rows in enumerate(idx):
        out.append("    {" + ", ".join("{" + ", ".join(str(x) for x in l) + "}" for l in rows) + "},   /* " + INSTS[i] + " */")
    out.append("};")
    # velocity: the prototype's (v / 100)^1.5 x 1.25, over Felucca's v / 127, Q12
    vg = [0] + [int(round((v / 100) ** 1.5 * 1.25 / (v / 127) * 4096)) for v in range(1, 128)]
    out.append("static const uint16_t EQS_VELG[128] = {")
    for i in range(0, 128, 16):
        out.append("    " + ", ".join(str(x) for x in vg[i:i + 16]) + ",")
    out.append("};")
    with open(sys.argv[1], "w") as fh:
        fh.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
