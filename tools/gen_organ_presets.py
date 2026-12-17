#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Guilherme Ruppert (OrganVave)
"""The organ's factory presets: tools/organ_bank.py (physical units) -> firmware/src/eng_organ_presets.h.

    python3 tools/gen_organ_presets.py

Writes ORG_NFACTORY, ORG_FACTORY[n][ORG_PSIZE] (the organ patch, eng_organ.c OP_*) and ORG_PRESETS (the engine's
preset_t list: the name, the reverb send). The level (P_LEVEL: 112 = 0 dB, 0.5 dB a step) makes every preset's C major
chord (keys 24 28 31: C4 E4 G4 at 8') as loud (rms) as JAZZ's at 0 dB: computed from setBfree's contributions
(tools/setbfree_ref/tonegen_dump.txt), the wheels taken as independent sines, with the key compression of 3 keys.
"""
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from organ_bank import BANK  # noqa: E402

OUT = os.path.join(HERE, "..", "firmware", "src", "eng_organ_presets.h")
DUMP = os.path.join(HERE, "setbfree_ref", "tonegen_dump.txt")
PSIZE = 96
OP_UB, OP_LB, OP_PB, OP_TEMP = 0, 9, 18, 27
# 0.15.0: the crosstalk is setBfree's again (ported to eng_organ_xt.c, always on). The levels are computed with it (the
# contributions of tonegen_dump.txt's contrib lines). The crosstalk is not a preset byte: its six parameters (bytes 64..69)
# come with the PRESET SETTINGS screen, and their defaults are setBfree's.
OP_ROT, OP_ROT_MODEL, OP_ROT_SPEED, OP_ROT_HORN, OP_ROT_MIC, OP_ROT_BAL = 34, 35, 36, 37, 38, 39
OP_VIB = 33                                           # the scanner: 0 off, 1..3 VIB1..3, 4..6 CHO1..3 (eng_organ.c)
# 0.11.1 (owner): every preset has the scanner at 7.00 Hz (index 12 of 4.0 .. 22.0 in 0.25: byte (12 - 13) % 73 = 72), the
# VIB1 / VIB2 / VIB3 depths at 6 / 9 / 12 (index 12, 18, 24 of 0 .. 12 in 0.5; each byte is index - default: 6, 6, 6), the
# LOWER and the PEDAL at 8 on 16' and 8' (808000000 and 88 = the same two drawbars).
OP_SC_HZ, OP_SC_V1, OP_SC_V2, OP_SC_V3 = 78, 79, 80, 81
SC_HZ_BYTE, SC_V_BYTES = 72, (6, 6, 6)
DEFAULT_LOWER = "808000000"
DEFAULT_PEDAL = "808000000"
NEW_FROM = 17                                          # 0.18.17: the bank's entries from index 17 (preset 18) on: their own LOWER and PEDAL
N_FACTORY = 64                                         # 0.11.1 (owner): 64 presets; the new ones are copies of 001
OP_DRV, OP_DRV_GAIN = 40, 41
OP_DRV_TYPE, OP_DRV_TONE, OP_DRV_OUT = 48, 49, 50     # 0.9.2: the type, the tone and the output (9 steps, "zero is the default")
OP_DRV_TREB = 90                                    # 0.9.44: the tone stack's TREBLE (MIDDLE 91, BASS 92), -5 .. +5, 0 flat (11 steps)
OP_PERC, OP_PERC_SOFT, OP_PERC_FAST, OP_PERC_SEL = 29, 30, 31, 32   # the percussion (0.2.0)
OP_SPLIT, OP_SPLIT_PT = 82, 83                        # the keyboard split (0 off, 1 on) and its point: the note - 36 (MIDI 36 .. 96)
RTYPES = {"room": 0, "hall": 1, "plate": 2, "spring": 3, "cloud": 4}   # params.c N_RTYPE
TEMPS = {"gear60": 0, "gear50": 1, "equal": 2}
# 0.11.0: the complete crosstalk (setBfree's) raises a few chords' peaks: REED's registration put one sample over 30000 (the
# health limit). A step (0.5 dB) under its RMS level; the other presets keep the RMS calibration unchanged.
PEAK_TRIM = {"REED": -1}


def effects(p, fx):
    """The rotary and the drive bytes (0.3.0). Without them the neutral values are written (horn level even, drive GAIN 0 = off),
    so that turning an effect on in the panel starts from a sensible place."""
    p[OP_ROT_BAL] = 4
    p[OP_DRV_GAIN] = 0                                  # 0.11.1: GAIN 0 is the drive's bypass (there is no switch)
    if "rot" in fx:
        model, speed, horn, width, hdb = fx["rot"]
        assert model in ("classic", "classic2") and speed in ("stop", "slow", "fast") and horn in ("normal", "sharp")
        assert width in (0, 30, 60, 90, 120, 150, 180) and -6 <= hdb <= 6
        p[OP_ROT] = 1
        p[OP_ROT_MODEL] = 0 if model == "classic" else 1   # CLASSIC 2 (0.9.23: LIGHT is gone)
        p[OP_ROT_SPEED] = ("stop", "slow", "fast").index(speed)
        p[OP_ROT_HORN] = 0 if horn == "normal" else 1
        p[OP_ROT_MIC] = (180 - width) // 30
        p[OP_ROT_BAL] = 4 + int(round(hdb / 1.5))
    if "vib" in fx:                                       # 0.18.21: the scanner's selector (OP_VIB 33): VIB1..3 = 1..3, CHO1..3 = 4..6
        assert fx["vib"] in ("VIB1", "VIB2", "VIB3", "CHO1", "CHO2", "CHO3")
        p[OP_VIB] = ("VIB1", "VIB2", "VIB3", "CHO1", "CHO2", "CHO3").index(fx["vib"]) + 1
    if "drv" in fx:
        gdb, typ, tone, odb = fx["drv"]
        # the drive's types (0.9.30): TUBE DRIVE 2, DISTORTION 3 (0 and 1 play as TUBE DRIVE); the bank's "tube" is TUBE DRIVE
        # and "distortion" DISTORTION. Its gain_db (2 dB steps re the old setBfree default) maps to the 0..10 knob (approximate:
        # 4 is the middle; TUBE DRIVE's knob follows its distortion since 0.9.30: 2.0 about 3 %, 4.0 about 7.5 %, 5.0 10 %)
        assert (gdb is None or -12 <= gdb <= 12) and typ in ("distortion", "tube") and -4 <= tone <= 4 and -8 <= odb <= 8 and odb % 2 == 0
        # 0.18.21: gdb None is GAIN 0 %, the drive's bypass (the type and tone are still written)
        p[OP_DRV_GAIN] = 0 if gdb is None else max(10, min(100, 10 * (4 + int(round(gdb / 2)))))   # tenths (0.9.25)
        p[OP_DRV_TYPE] = 3 if typ == "distortion" else 2
        # 0.9.44: the bank's tone (-4 dark .. +4 bright) is the TREBLE, as the firmware moves an old TONE (org_sanitize)
        treb = (-5, -4, -3, -2, 0, 2, 3, 4, 5)[tone + 4]
        p[OP_DRV_TREB] = treb if treb >= 0 else treb + 11
        p[OP_DRV_OUT] = (odb // 2 + 4 + 5) % 9
    if "perc" in fx:                                      # 0.9.8: the percussion (OP_PERC 29, SEL 32, SOFT 30, FAST 31)
        harm, soft, decay = fx["perc"]
        assert harm in ("4'", "third") and soft in ("normal", "soft") and decay in ("slow", "fast")
        p[OP_PERC] = 1
        p[OP_PERC_SEL] = 1 if harm == "third" else 0
        p[OP_PERC_SOFT] = 1 if soft == "soft" else 0
        p[OP_PERC_FAST] = 1 if decay == "fast" else 0
    if "split" in fx:                                     # 0.18.17: the split point's note (36 .. 96); the lower manual and the pedals play below it
        note = fx["split"]
        assert 36 <= note <= 96
        p[OP_SPLIT] = 1
        p[OP_SPLIT_PT] = note - 36


def bars(s):
    d = s.replace(" ", "")
    assert len(d) == 9 and all(c in "012345678" for c in d), s
    return [int(c) for c in d]


def load():
    contrib = {True: {}, False: {}}
    for line in open(DUMP):
        t = line.split()
        if t and t[0] in ("contrib", "contribnx"):
            contrib[t[0] == "contrib"].setdefault(int(t[1]), []).append((int(t[2]), int(t[3]), float(t[4])))
    return contrib


def chord_rms(contrib, ub, xt, keys=(24, 28, 31)):
    g = {}
    for k in keys:
        for w, b, v in contrib[xt][k]:
            if b < 9:
                g[w] = g.get(w, 0.0) + v * ub[b] / 8.0
    return math.sqrt(sum(x * x for x in g.values()) / 2.0)


def main():
    contrib = load()
    ref = chord_rms(contrib, bars("88 8000 000"), True)
    L = ["/* SPDX-License-Identifier: GPL-3.0-only",
         " * Generated by tools/gen_organ_presets.py from tools/organ_bank.py. Do not edit. */",
         "#ifndef ENG_ORGAN_PRESETS_H", "#define ENG_ORGAN_PRESETS_H", "",
         "#define ORG_NFACTORY %du" % N_FACTORY, "",
         "/* the organ patch of each factory preset (eng_organ.c OP_*) */",
         "static const uint8_t ORG_FACTORY[ORG_NFACTORY][ORG_PSIZE] = {"]
    levels = []
    rvb = []
    entries = list(BANK) + [("PRESET %02d" % (i + 1),) + tuple(BANK[0][1:]) for i in range(len(BANK), N_FACTORY)]
    for idx, (name, up, lo, pe, tun, xt, rev, *fx) in enumerate(entries):
        fx = fx[0] if fx else {}
        assert len(name) <= 12 and name == name.upper(), name
        p = [0] * PSIZE
        p[OP_UB:OP_UB + 9] = bars(up)
        # 0.18.17: the presets 18 .. 64 (idx >= 17) have their own lower manual and pedal; 1 .. 17 keep the 0.11.1 defaults,
        # unless the entry says "own": True (0.18.19: JON LORD, preset 3)
        own = idx >= NEW_FROM or fx.get("own", False)
        p[OP_LB:OP_LB + 9] = bars(lo if own else DEFAULT_LOWER)
        p[OP_PB:OP_PB + 9] = bars(pe if own else DEFAULT_PEDAL)
        p[OP_SC_HZ] = SC_HZ_BYTE
        p[OP_SC_V1], p[OP_SC_V2], p[OP_SC_V3] = SC_V_BYTES
        p[OP_TEMP] = TEMPS[tun]
        effects(p, fx)
        db = 20 * math.log10(ref / chord_rms(contrib, bars(up), True))
        lv = max(1, min(127, 112 + int(round(2 * db)) + PEAK_TRIM.get(name if idx < len(BANK) else BANK[0][0], 0)))   # the copies: 001's trim
        levels.append((name, db, lv))
        rt, rs = fx.get("rvb", ("room", 20))   # 0.18.18: the presets 2 .. 64 are a short room unless named (the long ones: CATHEDRAL, CLOUD CHOIR, HALL WASH)
        assert rt in RTYPES and 0 <= rs <= 100
        rvb.append((RTYPES[rt], int(round(rs * 127 / 100.0))))
        L.append("    {%s},   /* %s */" % (", ".join(str(x) for x in p), name))
    L.append("};")
    L.append("")
    L.append("/* level (P_LEVEL, 112 = 0 dB) of each factory preset: the C major chord as loud as JAZZ's */")
    L.append("static const uint8_t ORG_LEVEL[ORG_NFACTORY] = {%s};" % ", ".join(str(lv) for _, _, lv in levels))
    L.append("")
    L.append("/* the reverb's TYPE and SIZE (0..127) of each factory preset: the preset sets them (0.9.8) */")
    L.append("static const uint8_t ORG_RVB[ORG_NFACTORY][2] = {%s};" % ", ".join("{%d, %d}" % t for t in rvb))
    L.append("")
    L.append("/* the engine's presets: the name and the reverb send (FX(dist, chorus, delay, reverb)) */")
    L.append("static const preset_t ORG_PRESETS[ORG_NFACTORY] = {")
    for e in entries:
        name, rev = e[0], e[6]
        dly = e[7].get("dly", 0) if len(e) > 7 else 0    # 0.18.17: the delay send (0 .. 127), the preset's own
        L.append('    {"%s", {0, 0, 0, 0, 0, 0, 0, 0}, {0, 64, 127, 10}, 0, 0, FX(0, 0, %d, %d)},' % (name, dly, rev))
    L.append("};")
    L.append("")
    L.append("#endif")
    open(OUT, "w").write("\n".join(L) + "\n")
    for name, db, lv in levels:
        print("%-12s %+6.2f dB  level %d" % (name, db, lv))
    print("wrote", os.path.relpath(OUT))


if __name__ == "__main__":
    main()
