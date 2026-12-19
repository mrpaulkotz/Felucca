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
  SEG(pts, end)       the prototype's setValueAtTime / linearRampToValueAtTime lists: ('lin', sec, level) or
                      ('hold', sec); then held (end False) or silent (end True)
Pitch curves: a glide, or op(pseg=[('lin', sec, f), ('hold', sec), ...]) the same way (f as the op's own: Hz or
('r', ratio)), linear in pitch (Web Audio's exponential ramps of frequency).

Pad and Voices (patch()): lfo=(wave, Hz) moves the level, am=(dc, depth, 'ops' or 'bus'), and the bus filters in
fmask by fdep semitones (and fenv, a pitch curve for them: [(sec, ratio), ...]); shaper=(k, gain): Web Audio's
WaveShaper with the curve tanh(k x) / tanh(k) on the bus, then a gain; vib_del / vib_rise: vibrato fading in.
"""
import math
import sys

FS = 44100
CTL = 32
Q15 = 32768

W_SIN, W_TRI, W_SAW, W_SQR, W_NOISE = range(5)
F_LP, F_BP, F_HP, F_PK = 1, 2, 3, 4
L_SIN, L_SAW, L_SQR = range(3)
A_OPS, A_BUS = 1, 2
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


def SEG(pts, end=True, scale=1.0):
    s = []
    for p in pts:
        if p[0] == 'lin':
            s.append((S_LIN, blocks(p[1]), int(round(p[2] * scale * Q15)), 0))
        else:
            s.append((S_HOLD, blocks(p[1]), 0, 0))
    s.append((S_END if end else S_STAY, 0, 0, 0))
    return s


def flt(kind, f, q, db=0.0):
    """a filter: f Hz, or ('r', ratio[, cap Hz]) of the note; q Web Audio's (low- / high-pass: dB); db a peaking
    filter's gain"""
    k = 1 / (10 ** (q / 20)) if kind in (F_LP, F_HP) else 1 / q
    if kind == F_PK:                                        # (Web Audio's peaking: damping 1 / (A Q), A = 10^(dB/40):
        k /= 10 ** (db / 40)                                # a boost narrows, a cut widens)
    g = int(round((10 ** (db / 20) - 1) * 4096)) if kind == F_PK else 0
    if isinstance(f, tuple):
        return (kind, 0, p16_ratio(f[1]), int(round(k * 4096)), p16_hz(f[2]) if len(f) > 2 else 0, g)
    return (kind, 1, p16_hz(f), int(round(k * 4096)), 0, g)


def op(wave, f, gain, glide=None, filters=(), bus=True, vib=0.0, fine=0.0, pseg=None):
    """f: Hz, or ('r', ratio) of the note; glide: (f1, seconds) the same way, exponential; pseg: a pitch curve"""
    pabs = not isinstance(f, tuple)
    pf = (lambda x: p16_hz(x)) if pabs else (lambda x: p16_ratio(x[1]))
    p0 = 0 if wave == W_NOISE else pf(f)
    ps = []
    if glide:
        ps = [(S_LIN, blocks(glide[1]), pf(glide[0]), 0)]
    for p in pseg or ():
        ps.append((S_LIN, blocks(p[1]), pf(p[2]), 0) if p[0] == 'lin' else (S_HOLD, blocks(p[1]), 0, 0))
    ps.append((S_STAY, 0, 0, 0))
    return dict(wave=wave, pabs=int(pabs), p0=p0, pseg=ps, gseg=gain, flt=list(filters), bus=int(bus),
                vib=int(round(vib * 65536)), fine=int(round(fine * 65536)))


def rate(hz):
    return int(round(hz * CTL / FS * 2 ** 32))


def patch(ops, busf=(), vib_hz=0.0, vib_del=0.0, vib_rise=0.0, lfo=None, am=None, fmask=0, fdep=0.0, fenv=None,
          shaper=None):
    assert len(busf) <= 4
    fs = None
    if fenv:
        fs = [(S_LIN, blocks(sec), p16_ratio(r), 0) for sec, r in fenv] + [(S_STAY, 0, 0, 0)]
    return dict(ops=ops, busf=list(busf), vrate=rate(vib_hz), vdel=blocks(vib_del) if vib_del else 0,
                vrise=blocks(vib_rise) if vib_rise else 0, lw=lfo[0] if lfo else 0, lrate=rate(lfo[1]) if lfo else 0,
                amw=(A_OPS if am[2] == 'ops' else A_BUS) if am else 0, adc=int(round(am[0] * Q15)) if am else 0,
                adep=int(round(am[1] * Q15)) if am else 0, fmask=fmask, fdep=int(round(fdep * 16)), fseg=fs,
                shp=shaper)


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


def pad(v):
    """world drones, held while the note sounds (the Env page's release ends them)"""
    cents = lambda c: 2 ** (c / 1200) - 1
    if v == 0:                                              # Tanpura: two buzzing saws (4 cents apart) through a
        # tanh shaper and a resonant peak that a 0.72 Hz saw sweeps over the overtones (jawari), the level dipping
        # with it (re-plucked each cycle); then a dip at 950 Hz and two low-passes
        o = [op(W_SAW, ('r', 1), EN(1, .02)), op(W_SAW, ('r', 1), EN(1, .02), fine=cents(4))]
        return patch(o, [flt(F_PK, ('r', math.sqrt(2.25 * 4.75)), 9, 14),   # (f x 2.25 .. 4.75)
                         flt(F_PK, 950, .7, -18), flt(F_LP, 2700, .5),
                         flt(F_LP, 4200, .5)],
                     lfo=(L_SAW, .72), am=(.78, -.11, 'bus'), fmask=1, fdep=12 * math.log2(4.75 / 2.25) / 2,
                     shaper=(4.5, .05))
    if v == 1:                                              # Shruti: reed box, square plus saw, slow bellows swell
        o = [op(W_SQR, ('r', 1), EN(.045, .45)), op(W_SAW, ('r', 1), EN(.045, .45), fine=cents(5))]
        return patch(o, [flt(F_LP, 1600, 1)], lfo=(L_SIN, .22), am=(.8, .22, 'bus'))
    if v == 2:                                              # Ney: breathy reed flute, scoops into pitch, late vibrato
        o = [op(W_SIN, ('r', .982), EN(.095, .3), glide=(('r', 1), .25), vib=.006),
             op(W_TRI, ('r', 2 * .982), EN(.095 * .12, .3), glide=(('r', 2), .25)),
             op(W_NOISE, 0, EN(.095 * .22, .3), filters=[flt(F_BP, ('r', 2), 2.5)])]
        return patch(o, [flt(F_LP, 5000, .3)], vib_hz=5.2, vib_del=.4, vib_rise=.7)
    # Bowed: vibraphone partials (1, 4, 10), each a pair beating 0.25 Hz apart (exact at the Pad's A3), a slow bowed
    # swell that settles and sustains, a motor-style tremolo
    o = []
    for r, a, sl in ((1, 1, .85), (4, .18, .6), (10, .05, .5)):
        pk = .09 * a
        for b in (0, .25):
            o.append(op(W_SIN, ('r', r), SEG([('lin', .6, pk), ('lin', .4, pk * sl)], end=False),
                        fine=b / (220 * r)))
    return patch(o, [], lfo=(L_SIN, 4.6), am=(.9, .035, 'bus'))


def voices(v):
    """creatures: short calls, done on their own"""
    if v == 0:                                              # Cricket: 4 gated pulses, the pitch stepping down
        g = []
        for k in range(4):
            g += [('lin', .002, .16), ('hold', .014), ('lin', .003, 0)] + ([('hold', .009)] if k < 3 else [])
        o = [op(W_TRI, ('r', 2), SEG(g), glide=(('r', 2 * .94), .11))]
        return patch(o, [flt(F_HP, 900, .7)])
    if v == 1:                                              # Whistle: "wheet-oo", a 31 Hz trill throughout, a breath
        k = .7
        g = [('lin', .03 * k, .2), ('hold', .1 * k), ('lin', .04 * k, .06), ('lin', .03 * k, .16), ('hold', .1 * k),
             ('lin', .08 * k, 0)]
        ps = [('lin', .15 * k, ('r', 2 * 1.12)), ('hold', .03 * k), ('lin', .001, ('r', 2 * 1.05)),
              ('lin', .18 * k, ('r', 2 * .84))]
        o = [op(W_SIN, ('r', 2 * .94), SEG(g), pseg=ps, vib=.045),
             op(W_SIN, ('r', 2 * .94), SEG(g, scale=.12), pseg=ps, vib=.045, filters=[flt(F_HP, ('r', 3, 9000), .7)]),
             op(W_NOISE, 0, SEG([('lin', .03 * k, .05), ('lin', .33 * k, 0)]),
                filters=[flt(F_BP, ('r', 2, 9000), 6)])]
        return patch(o, [], vib_hz=31)
    if v == 2:                                              # Cicada: a saw pulsing at 115 Hz through a resonant band
        # that sweeps up and back
        o = [op(W_SAW, ('r', 1), SEG([('lin', .06, .12 * 2.2), ('hold', .16), ('lin', .12, 0)]))]
        return patch(o, [flt(F_BP, ('r', 3, 9000), 7)], lfo=(L_SQR, 115), am=(.55, .45, 'ops'), fmask=1,
                     fenv=[(.18, 5 / 3), (.16, 3.5 / 3)])
    # Coqui: a short low "ko", then a rising "kee"
    o = [op(W_SIN, ('r', 1), G(.004, .2, .045)),
         op(W_SIN, ('r', 1.22), G(.01, .2, .15, at=.075), pseg=[('hold', .075), ('lin', .11, ('r', 1.6))])]
    return patch(o)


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
                elif lane == 0 and i == 4:
                    p = pad(v)
                elif lane == 0 and i == 5:
                    p = voices(v)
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
    prow, shp = [], []
    for p in pats:
        op0 = len(ops)
        for o in p["ops"]:
            f = (o["flt"] + [(0, 0, 0, 0, 0, 0)] * 2)[:2]
            ops.append("{%d, %d, %d, %d, %d, %d, %d, %d, %d, {%s}}" % (
                o["wave"], o["bus"], len(o["flt"]), o["pabs"], o["p0"], addseg(o["pseg"]), addseg(o["gseg"]),
                o["vib"], o["fine"], ", ".join("{%d, %d, %d, %d, %d, %d}" % x for x in f)))
        b = (p["busf"] + [(0, 0, 0, 0, 0, 0)] * 4)[:4]
        s, sg = 0, 0
        if p["shp"]:                                        # the curve: 65 points over -1 .. 1
            k = p["shp"][0]
            shp.append([int(round(math.tanh(k * (j / 32 - 1)) / math.tanh(k) * 32767)) for j in range(65)])
            s, sg = len(shp), int(round(p["shp"][1] * Q15))
        fseg = addseg(p["fseg"]) if p["fseg"] else 0xFFFF
        prow.append("{%d, %d, %d, %u, {%s}, %d, %d, %d, %d, %u, %d, %d, %d, %d, %d, %d, %d}" % (
            op0, len(p["ops"]), len(p["busf"]), p["vrate"], ", ".join("{%d, %d, %d, %d, %d, %d}" % x for x in b),
            p["lw"], p["amw"], p["fmask"], s, p["lrate"], p["adc"], p["adep"], p["fdep"], sg, fseg, p["vdel"],
            p["vrise"]))
    out += ["/* generated by tools/gen_eq_patches.py: do not edit */", "#pragma once", "",
            f"#define EQS_MAXOP {maxop}u", f"#define EQS_NPATCH {len(pats)}u", ""]
    out.append(f"static const eqs_seg_t EQS_SEG[{len(segs)}] = {{")
    out += ["    {%d, %d, %d, %d}," % s for s in segs]
    out.append("};")
    out.append(f"static const eqs_op_t EQS_OP[{len(ops)}] = {{")
    out += ["    " + o + "," for o in ops]
    out.append("};")
    out.append(f"static const int16_t EQS_SHP[{max(1, len(shp))}][65] = {{")   # the waveshapers' curves
    for c in shp or [[0] * 65]:
        out.append("    {" + ", ".join(str(x) for x in c) + "},")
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
