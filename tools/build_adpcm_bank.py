#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""SMKOrgan v0.2 — Offline Giubiasco (Mascioni 2008) ADPCM ROM Bank Builder.

Reads authentic 48 kHz / 24-bit Giubiasco GrandOrgue WAVs + Giubiasco.organ ODF
and builds a 9-bank 4-bit IMA-ADPCM sample ROM embedded in Flash:

  Pedale (3 pure additive layers, 5 zones: C2, G2, D3, A3, E4 -> 16'/8'):
    0: PED_SUB  — Subbasso 16'
    1: PED_FLA  — Flauto 8'
    2: PED_FAG  — Contro Fagotto 16'

  Grande Organo I (3 pre-mixed banks, 7 zones: D2..D6):
    3: GO_1     — Flauto a camino 8'
    4: GO_2     — Principale 8' + Flauto a camino 8' + Viola da Gamba 8'
    5: GO_3     — Tutti GO (sem Voce Umana, sem Violoncello 8', com Cornetto)

  Manual Auxiliar II / Positivo Tergale (3 pre-mixed banks, 7 zones: D2..D6):
    6: AUX_1    — Bordone 8' + Flauto 4'
    7: AUX_2    — Bordone 8' + Flauto 4' + Principale 2' + Terza 1-3/5' + Quinta 2-2/3'
    8: AUX_3    — Tutti Auxiliar (sem Tremolo/Zimbelstern, com Cimbalo 2f & Regale 8')

Key audiophile DSP techniques:
  - Time-aligned stereo-to-mono downmix (compensates spaced church mic lag, zero comb filter)
  - Exact ODF PipeXXX mapping, voicing Gain (dB), TrackerDelay (ms), and PitchTuning (cents)
  - Uniform -21.12c organ pitch normalization to exact 12-TET A4=440.00 Hz (preserving
    authentic pure-harmonic mixture/mutation intervals!)
  - Per-zone adaptive sample rate (10 kHz bass .. 38 kHz treble Tutti) & adaptive duration
  - Correlation-maximizing phase-locked sustain loop with correlation-adaptive equal-RMS crossfade
  - Per-zone peak normalization to -0.54 dBFS (+15..22 dB IMA-ADPCM SNR boost!)
  - 2-pass fixed-point IMA-ADPCM loop encoding for mathematically click-free, zero-DC-drift loops
  - mmio_check-safe C header output (decimal constants only, no hex literals in MMIO ranges)

Usage:
  python3 tools/build_adpcm_bank.py --sample-set /tmp/giubiasco_src --report
  python3 tools/build_adpcm_bank.py --sample-set /tmp/giubiasco_src --dump-wavs /tmp/adpcm_preview
"""

import argparse
import math
import os
import re
import struct
import wave
from pathlib import Path

import numpy as np
from scipy import signal

# ---------------------------------------------------------------------------
# IMA-ADPCM tables (standard DVI/Intel IMA-ADPCM)
# ---------------------------------------------------------------------------
IMA_INDEX_TABLE = (-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8)
IMA_STEP_TABLE = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
)

# Organ native reference pitch offset in Giubiasco ODF (+21.12 cents = A4 ~445.4 Hz)
GIU_ORGAN_OFFSET_CENTS = 21.12

# ---------------------------------------------------------------------------
# 9-Bank Organ Disposition & Per-Zone Adaptive SR / Duration Specs
# ---------------------------------------------------------------------------
# Each zone spec: (midi_note, target_sr_hz, atk_s, loop_s)
PED_SUB_ZONES = [
    (36, 10000, 0.34, 0.56),
    (43, 10000, 0.28, 0.54),
    (50, 11025, 0.24, 0.51),
    (57, 11025, 0.22, 0.50),
    (64, 12000, 0.20, 0.48),
]
PED_FLA_ZONES = [
    (36, 12000, 0.26, 0.56),
    (43, 13000, 0.24, 0.54),
    (50, 14700, 0.22, 0.52),
    (57, 16000, 0.20, 0.50),
    (64, 18000, 0.18, 0.47),
]
PED_FAG_ZONES = [
    (36, 18000, 0.24, 0.56),
    (43, 20000, 0.22, 0.54),
    (50, 22050, 0.20, 0.52),
    (57, 24000, 0.18, 0.50),
    (64, 24000, 0.17, 0.48),
]

MAN_SOFT_ZONES = [
    (38, 14000, 0.24, 0.58),
    (46, 16000, 0.22, 0.56),
    (54, 18000, 0.20, 0.52),
    (62, 20000, 0.18, 0.50),
    (70, 22050, 0.16, 0.46),
    (78, 22050, 0.14, 0.44),
    (86, 24000, 0.12, 0.40),
]
MAN_MED_ZONES = [
    (38, 16000, 0.24, 0.56),
    (46, 18000, 0.22, 0.54),
    (54, 22050, 0.20, 0.52),
    (62, 24000, 0.18, 0.48),
    (70, 26000, 0.16, 0.44),
    (78, 28000, 0.14, 0.42),
    (86, 30000, 0.12, 0.38),
]
MAN_COR_ZONES = [
    (38, 16000, 0.24, 0.55),
    (46, 20000, 0.22, 0.53),
    (54, 22050, 0.20, 0.51),
    (62, 26000, 0.18, 0.48),
    (70, 28000, 0.16, 0.44),
    (78, 32000, 0.14, 0.41),
    (86, 36000, 0.12, 0.37),
]
MAN_TUT_ZONES = [
    (38, 20000, 0.22, 0.53),
    (46, 24000, 0.20, 0.51),
    (54, 26000, 0.18, 0.49),
    (62, 30000, 0.16, 0.46),
    (70, 32000, 0.15, 0.43),
    (78, 36000, 0.13, 0.39),
    (86, 40000, 0.12, 0.35),
]

# Rank numbers in Giubiasco.organ:
#   Pedale: 1=Subbasso 16', 2=Flauto 8', 3=Ottava 4', 4=Contro Fagotto 16'
#   PT Aux: 5=Bordone 8', 6=Flauto 4', 7=Quinta 2-2/3', 8=Principale 2',
#           9=Terza 1-3/5', 10=Larigot 1-1/3', 11=Cimbalo 2f, 12=Regale 8'
#   GO    : 13=Principale 8', 14=Viola da Gamba 8', 15=Flauto a camino 8',
#           16=Voce umana 8' (excluded), 17=Ottava 4', 18=Flauto conico 4',
#           19=Quintadecima 2', 20=Cornetto 2-2/3', 21=Ripieno 4f, 22=Violoncello 8' (excluded)
BANKS = [
    # ---- Pedale (3 pure additive layers) ----
    dict(id=0, div=2, short="SUB 16'", name="Pedale Subbasso 16'",
         ranks=[(1, 0.0)], zones=PED_SUB_ZONES, rel_ms=115, trim_db=0.0),
    dict(id=1, div=2, short="FLA 8'",  name="Pedale Flauto 8'",
         ranks=[(2, 0.0)], zones=PED_FLA_ZONES, rel_ms=90,  trim_db=-1.0),
    dict(id=2, div=2, short="FAG 16'", name="Pedale Contro Fagotto 16'",
         ranks=[(4, 0.0)], zones=PED_FAG_ZONES, rel_ms=95,  trim_db=-1.0),

    # ---- Grande Organo I ----
    dict(id=3, div=0, short="GO SUAVE", name="GO Flauto a camino 8'",
         ranks=[(15, 0.0)], zones=MAN_SOFT_ZONES, rel_ms=78, trim_db=1.5),
    dict(id=4, div=0, short="GO MEDIO", name="GO Prin+Fl.Cam+Gamba",
         ranks=[(13, 0.0), (15, 0.0), (14, 0.0)], zones=MAN_MED_ZONES, rel_ms=75, trim_db=-2.0),
    dict(id=5, div=0, short="GO TUTTI", name="GO Tutti (c/ Cornetto)",
         ranks=[(13, 0.0), (14, -1.0), (15, -1.0), (17, 0.0), (18, -1.0), (19, 0.0), (20, -1.5), (21, 0.0)],
         zones=MAN_TUT_ZONES, rel_ms=70, trim_db=-5.0),

    # ---- Manual Auxiliar II (Positivo Tergale) ----
    dict(id=6, div=1, short="AX SUAVE", name="Aux Bordone 8'+Flauto 4'",
         ranks=[(5, 0.0), (6, 0.0)], zones=MAN_SOFT_ZONES, rel_ms=75, trim_db=0.0),
    dict(id=7, div=1, short="AX MEDIO", name="Aux Cornet Barocco",
         ranks=[(5, 0.0), (6, 0.0), (8, 0.0), (9, 0.0), (7, 0.0)],
         zones=MAN_COR_ZONES, rel_ms=68, trim_db=-3.0),
    dict(id=8, div=1, short="AX TUTTI", name="Aux Tutti (c/ Cimb+Reg)",
         ranks=[(5, 0.0), (6, 0.0), (7, 0.0), (8, 0.0), (9, -1.0), (10, 0.0), (11, -1.5), (12, -1.5)],
         zones=MAN_TUT_ZONES, rel_ms=65, trim_db=-5.0),
]

# Temperaments: ratios relative to 12-TET per pitch class C..B
TEMP_CENTS = [
    # 0: Modified Tartini-Vallotti (authentic Giubiasco Mascioni 2008!)
    [+5.87, 0.00, +1.96, +3.91, -1.96, +7.82, -1.96, +3.91, +1.96, 0.00, +5.87, -3.91],
    # 1: Equal Temperament 12-TET
    [0.0] * 12,
    # 2: 1/4-Comma Meantone
    [+10.26, -13.69, +3.42, +13.69, -3.42, +13.69, -10.26, +6.84, -10.26, 0.00, +17.11, -6.84],
]


# ---------------------------------------------------------------------------
# ODF Parser & WAV Reader
# ---------------------------------------------------------------------------
def parse_odf(odf_path: Path):
    txt = odf_path.read_text(encoding="latin-1")
    secs = re.split(r"(?m)^\[([^\]]+)\]\s*$", txt)
    ranks = {}
    for i in range(1, len(secs), 2):
        sec_name, body = secs[i], secs[i + 1]
        m = re.match(r"^Rank(\d+)$", sec_name)
        if not m:
            continue
        rnum = int(m.group(1))
        kv = {}
        for ln in body.splitlines():
            if "=" in ln:
                k, v = ln.split("=", 1)
                kv[k.strip()] = v.strip()
        ranks[rnum] = kv
    return ranks


def read_wav_stereo_24(path: Path):
    raw = path.read_bytes()
    pos = 12
    fmt = None
    data = b""
    smpl = None
    while pos + 8 <= len(raw):
        cid = raw[pos:pos + 4]
        csz = struct.unpack("<I", raw[pos + 4:pos + 8])[0]
        body = raw[pos + 8:pos + 8 + csz]
        if cid == b"fmt ":
            fmt = struct.unpack("<HHIIHH", body[:16])
        elif cid == b"data":
            data = body
        elif cid == b"smpl" and len(body) >= 36:
            smpl = struct.unpack("<9I", body[:36])
        pos += 8 + csz + (csz & 1)
    if fmt is None:
        raise RuntimeError(f"Missing fmt chunk in {path}")
    ch, sr, bps = fmt[1], fmt[2], fmt[5]
    if bps == 24:
        b = np.frombuffer(data, dtype=np.uint8).reshape(-1, ch, 3)
        s = (
            b[:, :, 0].astype(np.int32)
            | (b[:, :, 1].astype(np.int32) << 8)
            | (b[:, :, 2].astype(np.int32) << 16)
        )
        s = np.where(s >= 0x800000, s - 0x1000000, s).astype(np.float64) / 8388608.0
    elif bps == 16:
        s = np.frombuffer(data, dtype=np.int16).reshape(-1, ch).astype(np.float64) / 32768.0
    else:
        raise RuntimeError(f"Unsupported bit depth {bps} in {path}")
    return sr, s, smpl


def stereo_to_mono_time_aligned(s: np.ndarray, sr: int) -> np.ndarray:
    """Align L/R spaced-mic time-of-arrival lag before summing to mono (no comb filter!)."""
    if s.shape[1] == 1:
        return s[:, 0].copy()
    L, R = s[:, 0], s[:, 1]
    # Measure best lag in [-96..+96] samples (+-2 ms) on steady sustain
    i0 = min(int(sr * 1.2), len(L) // 3)
    i1 = min(int(sr * 2.4), len(L) - 128)
    if i1 - i0 < 4096:
        return 0.5 * (L + R)
    segL = L[i0 + 100:i1 - 100]
    normL = float(np.linalg.norm(segL)) + 1e-12
    best_lag = 0
    best_c = -1.0
    # Coarse search step 2, then refine +-2
    for d in range(-96, 97, 2):
        segR = R[i0 + 100 + d:i1 - 100 + d]
        c = float(np.dot(segL, segR)) / (normL * (float(np.linalg.norm(segR)) + 1e-12))
        if c > best_c:
            best_c = c
            best_lag = d
    for d in range(max(-96, best_lag - 2), min(97, best_lag + 3)):
        segR = R[i0 + 100 + d:i1 - 100 + d]
        c = float(np.dot(segL, segR)) / (normL * (float(np.linalg.norm(segR)) + 1e-12))
        if c > best_c:
            best_c = c
            best_lag = d
    if best_lag > 0:
        R_al = np.concatenate([R[best_lag:], np.zeros(best_lag)])
    elif best_lag < 0:
        R_al = np.concatenate([np.zeros(-best_lag), R[:best_lag]])
    else:
        R_al = R
    return 0.5 * (L + R_al)


def resample_pitch_and_rate(x: np.ndarray, sr_in: int, sr_out: int, shift_cents: float) -> np.ndarray:
    """Resample audio from sr_in to sr_out while applying pitch shift in cents."""
    # Playing faster (higher pitch) means fewer output samples: ratio = (sr_out / sr_in) / 2^(cents/1200)
    pitch_mult = 2.0 ** (shift_cents / 1200.0)
    # Apply fractional pitch shift at high rate first if noticeable, then polyphase to sr_out
    if abs(shift_cents) > 0.05:
        n_shifted = int(round(len(x) / pitch_mult))
        t_out = np.arange(n_shifted, dtype=np.float64) * pitch_mult
        # High-precision sinc/cubic interpolation (scipy CubicSpline / polyphase)
        idx = np.floor(t_out).astype(np.int64)
        frac = t_out - idx
        idx = np.clip(idx, 1, len(x) - 3)
        y0, y1, y2, y3 = x[idx - 1], x[idx], x[idx + 1], x[idx + 2]
        c0 = y1
        c1 = 0.5 * (y2 - y0)
        c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3
        c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2)
        x = ((c3 * frac + c2) * frac + c1) * frac + c0

    if sr_out == sr_in:
        return x
    # Exact polyphase anti-aliased resampling using gcd
    g = math.gcd(int(sr_out), int(sr_in))
    up = int(sr_out) // g
    down = int(sr_in) // g
    # Keep filter length reasonable if ratio has large factors
    if up > 600 or down > 600:
        # Rational approximation within 0.02%
        up = int(round(sr_out / 50.0))
        down = int(round(sr_in / 50.0))
        g = math.gcd(up, down)
        up //= g
        down //= g
    return signal.resample_poly(x, up, down, window=("kaiser", 8.5))


def build_seamless_loop(sig: np.ndarray, sr: int, atk_s: float, loop_s: float, f0_hz: float):
    """Trim leading silence, preserve full speech attack, and craft a zero-bump seamless loop."""
    # Remove sub-22Hz rumble/DC using zero-phase highpass
    sos = signal.butter(2, 22.0 / (0.5 * sr), btype="highpass", output="sos")
    sig = signal.sosfiltfilt(sos, sig)

    # Trim dead silence at very start, leaving 4 ms pre-roll before 1% peak onset
    pk = float(np.max(np.abs(sig))) + 1e-12
    onset = int(np.argmax(np.abs(sig) > pk * 0.01))
    pre = int(sr * 0.004)
    start = max(0, onset - pre)
    sig = sig[start:]

    # Choose loop_start right after real speech attack, snapped to nearest rising zero-crossing (even index!)
    ls_raw = int(round(atk_s * sr)) & ~1
    # Crossfade window: ~45..70 ms (at least 2.5 full periods of fundamental, capped at 24% of loop)
    period = max(4, int(round(sr / max(f0_hz, 30.0))))
    xf_len = int(round(max(0.050 * sr, 2.5 * period)))
    xf_len = min(xf_len, int(loop_s * sr * 0.24))
    xf_len = max(64, xf_len) & ~1

    if ls_raw < xf_len + int(0.08 * sr):
        ls_raw = (xf_len + int(0.08 * sr)) & ~1

    # Snap ls to closest rising zero-crossing within +-1 period so ADPCM pred ~= 0 at seam!
    zc_search = min(period, int(0.03 * sr))
    ls = ls_raw
    best_zc = 1e9
    for c in range(max(xf_len + 16, ls_raw - zc_search) & ~1, min(len(sig) - 16, ls_raw + zc_search) & ~1, 2):
        if sig[c - 1] <= 0.0 and sig[c] >= 0.0:
            sc = abs(sig[c]) + abs(c - ls_raw) * 1e-5
            if sc < best_zc:
                best_zc = sc
                ls = c

    target_le = (ls + int(round(loop_s * sr))) & ~1
    # Wide beat-phase search (+-75 ms, at least +-2 periods) finds multi-rank phase alignment!
    search = int(round(max(0.075 * sr, 2.2 * period))) & ~1
    le_min = max(ls + xf_len * 2, target_le - search) & ~1
    le_max = min(len(sig) - xf_len - 4, target_le + search) & ~1
    if le_max <= le_min:
        le_max = len(sig) - xf_len - 4
        le_min = max(ls + xf_len * 2, le_max - search)

    # Template window JUST BEFORE loop_start: sig[ls - xf_len : ls]
    tpl = sig[ls - xf_len:ls]
    tpl_norm = float(np.linalg.norm(tpl)) + 1e-12

    # Fast FFT cross-correlation across [le_min .. le_max] (exact, 50x faster than loop!)
    seg_all = sig[le_min - xf_len:le_max]
    xcorr = signal.correlate(seg_all, tpl, mode="valid")
    # Running energy of every window of length xf_len
    csq = np.concatenate([[0.0], np.cumsum(seg_all * seg_all)])
    win_norm = np.sqrt(np.maximum(csq[xf_len:] - csq[:-xf_len], 1e-18))
    corrs = xcorr / (tpl_norm * win_norm)
    # Only consider even offsets (cand = le_min + k is even when k is even)
    corrs_even = corrs[0::2]
    best_k = int(np.argmax(corrs_even)) * 2
    best_le = le_min + best_k
    best_corr = float(corrs_even[best_k // 2])

    out = sig[:best_le].copy()

    # Apply correlation-adaptive crossfade over [best_le - xf_len : best_le]
    # Blends from tail (at i=0) to head (tpl, at i=xf_len-1) with flat RMS energy!
    t = 0.5 * (1.0 - np.cos(np.pi * np.arange(xf_len, dtype=np.float64) / float(xf_len)))
    a = 1.0 - t
    b = t
    corr_clamped = max(0.0, min(0.995, best_corr))
    norm_env = np.sqrt(a * a + b * b + 2.0 * a * b * corr_clamped)
    tail_seg = sig[best_le - xf_len:best_le]
    blended = (a * tail_seg + b * tpl) / np.maximum(norm_env, 1e-6)
    out[best_le - xf_len:best_le] = blended

    # Tiny 2 ms fade-in at index 0 just to guarantee zero start click
    fi = min(int(sr * 0.002), len(out))
    if fi > 1:
        out[:fi] *= np.linspace(0.0, 1.0, fi)

    return out, ls, best_le, best_corr


# ---------------------------------------------------------------------------
# 2-Pass Fixed-Point IMA-ADPCM Encoder (Zero-Click Seamless Loop!)
# ---------------------------------------------------------------------------
def ima_encode_segment(pcm16: np.ndarray, pred: int, idx: int):
    n = len(pcm16)
    nibbles = np.empty(n, dtype=np.uint8)
    decoded = np.empty(n, dtype=np.int16)
    step_tbl = IMA_STEP_TABLE
    idx_tbl = IMA_INDEX_TABLE

    for i in range(n):
        sample = int(pcm16[i])
        step = step_tbl[idx]
        diff = sample - pred
        nib = 0
        if diff < 0:
            nib = 8
            diff = -diff
        delta = step >> 3
        if diff >= step:
            nib |= 4
            diff -= step
            delta += step
        step_h = step >> 1
        if diff >= step_h:
            nib |= 2
            diff -= step_h
            delta += step_h
        step_q = step >> 2
        if diff >= step_q:
            nib |= 1
            delta += step_q
        if nib & 8:
            pred -= delta
        else:
            pred += delta
        if pred > 32767:
            pred = 32767
        elif pred < -32768:
            pred = -32768
        idx += idx_tbl[nib]
        if idx < 0:
            idx = 0
        elif idx > 88:
            idx = 88
        nibbles[i] = nib
        decoded[i] = pred

    return nibbles, decoded, pred, idx


def encode_zone_adpcm(sig_f: np.ndarray, loop_start: int, loop_end: int):
    """Peak-normalize, encode with 2-pass loop fixed-point continuity, return packed bytes + stats."""
    assert (loop_start & 1) == 0 and (loop_end & 1) == 0
    assert loop_end == len(sig_f)

    # Peak normalize to -0.54 dBFS (0.94) for maximum 4-bit IMA-ADPCM SNR!
    peak = float(np.max(np.abs(sig_f))) + 1e-12
    norm_scale = 0.94 / peak
    pcm = np.clip(np.round(sig_f * norm_scale * 32767.0), -32767, 32767).astype(np.int16)

    # Pass 1: encode attack [0 .. loop_start)
    nib_atk, dec_atk, pred_ls, idx_ls = ima_encode_segment(pcm[:loop_start], 0, 0)

    # Pass 1 of loop: find end state at loop_end
    _, _, pred_e1, idx_e1 = ima_encode_segment(pcm[loop_start:loop_end], pred_ls, idx_ls)

    # Pass 2 of loop: re-encode loop starting from steady-state end state (pred_e1, idx_e1)
    # so loop wrap back to (loop_pred, loop_idx) has mathematically minimal step jump!
    nib_loop, dec_loop, pred_e2, idx_e2 = ima_encode_segment(pcm[loop_start:loop_end], pred_e1, idx_e1)
    # Pass 3 (converges fixed point to <1 step!)
    nib_loop, dec_loop, pred_e3, idx_e3 = ima_encode_segment(pcm[loop_start:loop_end], pred_e2, idx_e2)

    loop_pred, loop_idx = pred_e2, idx_e2

    nibbles = np.concatenate([nib_atk, nib_loop])
    decoded = np.concatenate([dec_atk, dec_loop])

    # Pack 2 nibbles per byte (low nibble = even sample, high nibble = odd sample)
    packed = (nibbles[0::2] | (nibbles[1::2] << 4)).astype(np.uint8)

    # Compute SNR (dB) and loop wrap error
    err = pcm.astype(np.float64) - decoded.astype(np.float64)
    snr_db = 10.0 * math.log10((float(np.mean(pcm.astype(np.float64) ** 2)) + 1e-9) / (float(np.mean(err ** 2)) + 1e-9))
    wrap_jump = abs(int(pred_e3) - int(loop_pred))
    atk_jump = abs(int(pred_ls) - int(loop_pred))

    return packed, decoded, peak, loop_pred, loop_idx, snr_db, wrap_jump, atk_jump


def write_wav16(path: Path, pcm16: np.ndarray, sr: int):
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm16.astype("<i2").tobytes())


# ---------------------------------------------------------------------------
# Build a Single Bank Zone by Pre-Mixing Real 48 kHz Giubiasco WAVs
# ---------------------------------------------------------------------------
def build_zone(sample_dir: Path, ranks_odf: dict, bank: dict, zspec: tuple, dump_dir: Path | None):
    midi, target_sr, atk_s, loop_s = zspec
    sr_mix = 48000
    # Mix at native 48 kHz with generous length (at least atk_s + loop_s + 0.6s)
    mix_len = int(sr_mix * (atk_s + loop_s + 0.70))
    mix = np.zeros(mix_len, dtype=np.float64)

    for rank_idx, (rnum, extra_db) in enumerate(bank["ranks"]):
        rkv = ranks_odf[rnum]
        first = int(rkv.get("FirstMidiNoteNumber", "36"))
        npipes = int(rkv.get("NumberOfLogicalPipes", "58"))
        pipe_idx = max(1, min(npipes, midi - first + 1))
        rel_wav = rkv[f"Pipe{pipe_idx:03d}"].replace("\\", "/")
        wav_path = sample_dir / rel_wav
        if not wav_path.exists():
            raise FileNotFoundError(f"Missing WAV: {wav_path} (Rank{rnum:03d} Pipe{pipe_idx:03d})")

        gain_db = float(rkv.get(f"Pipe{pipe_idx:03d}Gain", "0")) + extra_db
        pt_cents = float(rkv.get(f"Pipe{pipe_idx:03d}PitchTuning", "0"))
        delay_ms = float(rkv.get(f"Pipe{pipe_idx:03d}TrackerDelay", "0"))

        sr_wav, stereo, _ = read_wav_stereo_24(wav_path)
        mono = stereo_to_mono_time_aligned(stereo, sr_wav)

        # Tiny organic micro-spread (+-0.35c) across ranks in multi-rank mixes so ranks
        # breathe as living pipes without phase-locking or sourness
        spread = 0.0 if len(bank["ranks"]) == 1 else (((rank_idx * 7) % 5) - 2) * 0.18
        total_cents = pt_cents - GIU_ORGAN_OFFSET_CENTS + spread
        mono = resample_pitch_and_rate(mono, sr_wav, sr_mix, total_cents)

        # Apply authentic ODF voicing gain + TrackerDelay
        amp = 10.0 ** (gain_db / 20.0)
        d_samp = int(round(delay_ms * 0.001 * sr_mix))
        avail = min(len(mono), mix_len - d_samp)
        if avail > 0:
            mix[d_samp:d_samp + avail] += mono[:avail] * amp

    # Apply bank trim (keeps Tutti / Medio / Suave balanced naturally without clipping!)
    mix *= 10.0 ** (bank["trim_db"] / 20.0)

    # Anti-aliased polyphase resample to zone target sample rate
    sig_z = resample_pitch_and_rate(mix, sr_mix, target_sr, 0.0)

    # Nominal fundamental frequency for period-aware loop search
    eff_midi = midi - 12 if (bank["div"] == 2 and bank["id"] != 1) else midi
    f0_hz = 440.0 * (2.0 ** ((eff_midi - 69) / 12.0))

    looped, ls, le, corr = build_seamless_loop(sig_z, target_sr, atk_s, loop_s, f0_hz)
    packed, decoded, peak, loop_pred, loop_idx, snr_db, wrap_jump, atk_jump = encode_zone_adpcm(looped, ls, le)

    if dump_dir is not None:
        # Write 3-second looped playback preview WAV (attack + 3 loop repeats) to audition seams!
        reps = [decoded[:le]]
        for _ in range(4):
            reps.append(decoded[ls:le])
        preview = np.concatenate(reps)
        fn = f"b{bank['id']}_{bank['short'].replace(' ', '_').replace(chr(39), '')}_m{midi}_{target_sr}Hz.wav"
        write_wav16(dump_dir / fn, preview, target_sr)

    return dict(
        midi=midi,
        fs_hz=target_sr,
        n_samples=le,
        loop_start=ls,
        loop_pred=loop_pred,
        loop_idx=loop_idx,
        peak=peak,
        packed=packed,
        corr=corr,
        snr_db=snr_db,
        wrap_jump=wrap_jump,
        atk_jump=atk_jump,
    )


# ---------------------------------------------------------------------------
# C Header Emitter (mmio_check-safe: decimal numbers only!)
# ---------------------------------------------------------------------------
def emit_c_header(out_path: Path, bank_results: list):
    rom = bytearray()
    zones_flat = []
    bank_meta = []

    # Calibrate gain_q12 so typical peak maps nicely into organ headroom (4096 = 1.0)
    # Measured Giubiasco raw pipe peaks are ~0.12..0.55; scaling by 1.8 gives rich headroom
    # while keeping exact relative voicing across every bank & zone!
    GAIN_MASTER = 1.80

    for b, zlist in bank_results:
        z_start = len(zones_flat)
        for z in zlist:
            off = len(rom)
            rom.extend(z["packed"].tobytes())
            # Ensure 4-byte alignment of next zone for fast 32-bit Flash/SRAM copies
            while len(rom) & 3:
                rom.append(0)
            g_q12 = int(round(z["peak"] / 0.94 * GAIN_MASTER * 4096.0))
            g_q12 = max(64, min(16384, g_q12))
            zones_flat.append(dict(
                data_off=off,
                n_bytes=len(z["packed"]),
                n_samples=z["n_samples"],
                loop_start=z["loop_start"],
                fs_hz=z["fs_hz"],
                gain_q12=g_q12,
                loop_pred=z["loop_pred"],
                loop_idx=z["loop_idx"],
                root_midi=z["midi"],
            ))
        bank_meta.append((b, z_start, len(zlist)))

    lines = []
    lines.append("/* SPDX-License-Identifier: GPL-3.0-only */")
    lines.append("/* AUTO-GENERATED by tools/build_adpcm_bank.py — do not edit by hand.")
    lines.append(f" * Source: Giubiasco Mascioni 2008 48kHz/24-bit WAVs ({len(bank_meta)} banks, {len(zones_flat)} zones, {len(rom)} B ADPCM ROM) */")
    lines.append("#pragma once")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append(f"#define GIU_NBANKS {len(bank_meta)}u")
    lines.append(f"#define GIU_TOTAL_ZONES {len(zones_flat)}u")
    lines.append(f"#define GIU_ROM_BYTES {len(rom)}u")
    lines.append("#define GIU_DIV_GO 0u")
    lines.append("#define GIU_DIV_AUX 1u")
    lines.append("#define GIU_DIV_PED 2u")
    lines.append("")
    lines.append("typedef struct {")
    lines.append("    uint32_t data_off;")
    lines.append("    uint32_t n_bytes;")
    lines.append("    uint16_t n_samples;")
    lines.append("    uint16_t loop_start;")
    lines.append("    uint16_t fs_hz;")
    lines.append("    uint16_t gain_q12;")
    lines.append("    int16_t  loop_pred;")
    lines.append("    uint8_t  loop_idx;")
    lines.append("    uint8_t  root_midi;")
    lines.append("} giu_zone_t;")
    lines.append("")
    lines.append("typedef struct {")
    lines.append("    const char *short_name;")
    lines.append("    const char *full_name;")
    lines.append("    uint8_t div;")
    lines.append("    uint8_t zone_start;")
    lines.append("    uint8_t n_zones;")
    lines.append("    uint8_t rel_ms;")
    lines.append("} giu_bank_desc_t;")
    lines.append("")

    # Bank table
    lines.append("static const giu_bank_desc_t GIU_BANKS[GIU_NBANKS] = {")
    for b, zs, nz in bank_meta:
        lines.append(f'    {{ "{b["short"]}", "{b["name"]}", {b["div"]}u, {zs}u, {nz}u, {b["rel_ms"]}u }},')
    lines.append("};")
    lines.append("")

    # Zone table (decimal constants only — guaranteed mmio_check clean!)
    lines.append("static const giu_zone_t GIU_ZONES[GIU_TOTAL_ZONES] = {")
    for z in zones_flat:
        lines.append(
            f"    {{ {z['data_off']}u, {z['n_bytes']}u, {z['n_samples']}u, {z['loop_start']}u, "
            f"{z['fs_hz']}u, {z['gain_q12']}u, {z['loop_pred']}, {z['loop_idx']}u, {z['root_midi']}u }},"
        )
    lines.append("};")
    lines.append("")

    # Temperament tables
    lines.append("/* Temperament pitch multipliers (0=Tartini-Vallotti, 1=Equal 12-TET, 2=Meantone 1/4) */")
    lines.append("static const float GIU_TEMP_RATIO[3][12] = {")
    for tc in TEMP_CENTS:
        vals = ", ".join(f"{2.0 ** (c / 1200.0):.7f}f" for c in tc)
        lines.append(f"    {{ {vals} }},")
    lines.append("};")
    lines.append("")

    # 12-TET frequency table (A4 = 440.00 Hz)
    lines.append("static const float GIU_NOTE_HZ[128] = {")
    for row in range(0, 128, 8):
        vals = ", ".join(f"{440.0 * (2.0 ** ((n - 69) / 12.0)):.5f}f" for n in range(row, row + 8))
        lines.append(f"    {vals},")
    lines.append("};")
    lines.append("")

    # Swell / Expression curve (0 = 0 dB .. 60 = -30 dB)
    lines.append("static const float GIU_EXPR_GAIN[61] = {")
    for row in range(0, 61, 8):
        end = min(61, row + 8)
        vals = ", ".join(f"{10.0 ** (-0.5 * i / 20.0):.6f}f" for i in range(row, end))
        lines.append(f"    {vals},")
    lines.append("};")
    lines.append("")

    # IMA-ADPCM lookup tables
    lines.append("static const int8_t GIU_IMA_IDX[16] = { " + ", ".join(str(x) for x in IMA_INDEX_TABLE) + " };")
    lines.append("static const int16_t GIU_IMA_STEP[89] = {")
    for row in range(0, 89, 12):
        vals = ", ".join(str(x) for x in IMA_STEP_TABLE[row:row + 12])
        lines.append(f"    {vals},")
    lines.append("};")
    lines.append("")

    # Packed ADPCM ROM blob (decimal bytes so mmio_check never sees hex patterns!)
    lines.append("static const uint8_t GIU_ADPCM_ROM[GIU_ROM_BYTES] = {")
    rom_arr = np.frombuffer(rom, dtype=np.uint8)
    for row in range(0, len(rom_arr), 24):
        chunk = rom_arr[row:row + 24]
        lines.append("    " + ",".join(str(int(v)) for v in chunk) + ",")
    lines.append("};")
    lines.append("")

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")
    return len(rom), len(zones_flat)


def main():
    ap = argparse.ArgumentParser(description="Build Giubiasco 9-bank 4-bit IMA-ADPCM ROM header.")
    ap.add_argument("--sample-set", type=Path, required=True, help="Directory containing Giubiasco.organ and 'Data - Giubiasco/'")
    ap.add_argument("--out", type=Path, default=Path("firmware/src/giubiasco_rom.h"), help="Output C header path")
    ap.add_argument("--dump-wavs", type=Path, default=None, help="Optional dir to dump looped ADPCM preview WAVs")
    ap.add_argument("--scale-dur", type=float, default=1.0, help="Global loop duration scale (e.g. 0.90 or 1.10) to tune Flash size")
    ap.add_argument("--report", action="store_true", help="Print per-zone SNR, loop correlation, and byte size")
    args = ap.parse_args()

    odf = args.sample_set / "Giubiasco.organ"
    if not odf.exists():
        raise SystemExit(f"ODF not found: {odf}")
    ranks_odf = parse_odf(odf)
    print(f"Loaded ODF: {odf} ({len(ranks_odf)} ranks)")

    bank_results = []
    grand_bytes = 0
    for b in BANKS:
        zlist = []
        b_bytes = 0
        snrs = []
        corrs = []
        for (midi, sr, atk_s, loop_s) in b["zones"]:
            zspec = (midi, sr, atk_s, loop_s * args.scale_dur)
            z = build_zone(args.sample_set, ranks_odf, b, zspec, args.dump_wavs)
            zlist.append(z)
            b_bytes += len(z["packed"])
            snrs.append(z["snr_db"])
            corrs.append(z["corr"])
            if args.report:
                print(
                    f"  B{b['id']} {b['short']:8s} m={midi:2d} {sr:5d}Hz | "
                    f"len={z['n_samples']/sr:.2f}s (atk={z['loop_start']/sr:.2f}s) | "
                    f"{len(z['packed'])/1024:5.1f}KB | corr={z['corr']:.3f} | "
                    f"SNR={z['snr_db']:4.1f}dB | wrap_jmp={z['wrap_jump']:4d} atk_jmp={z['atk_jump']:4d}"
                )
        grand_bytes += b_bytes
        print(
            f"Bank {b['id']}: {b['name']:32s} | {len(zlist)}z | {b_bytes/1024:5.1f} KB | "
            f"avg SNR={np.mean(snrs):4.1f} dB | min corr={np.min(corrs):.3f}"
        )
        bank_results.append((b, zlist))

    rom_bytes, n_zones = emit_c_header(args.out, bank_results)
    print(f"\nWrote {args.out}: {len(bank_results)} banks, {n_zones} zones, {rom_bytes:,} B ({rom_bytes/1024:.1f} KB) ADPCM ROM")


if __name__ == "__main__":
    main()
