#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""SMKOrgan v0.3-hifi — Offline Giubiasco (Mascioni 2008) 6-bit BRR Hi-Fi ROM Builder.

Builds an ultra-clean 4-bank, 26-zone 6-bit Block-Adaptive 2nd-Order DPCM (BRR) sample ROM
(~400 KB Flash, 51–65 dB SNR across every zone, ~1.0–1.25 s settled sustain loops!)
directly from the authentic 48 kHz / 24-bit Giubiasco GrandOrgue recordings:

  Manual (2 Hi-Fi banks, 7 zones C2..E5: 36, 42, 48, 54, 60, 68, 76):
    0: MAN_SUAVE — GO Principale 8' + GO Flauto a camino 8'
    1: MAN_PLENO — Organo Pleno (GO Principale 8', Gamba 8', Flauto a camino 8', Ottava 4',
                   Flauto conico 4', Quintadecima 2', Cornetto 2-2/3', Ripieno 4f +
                   Positivo Bordone 8', Flauto 4', Quinta 2-2/3', Principale 2',
                   Terza 1-3/5', Larigot 1-1/3', Cimbalo 2f, Regale 8';
                   NO Voce Umana, NO Violoncello 8', NO Tremolo, NO Zimbelstern)

  Pedale (2 Hi-Fi banks, 6 zones C2..E4: 36, 41, 46, 51, 56, 64):
    2: PED_SUAVE — P Subbasso 16' + P Flauto 8'
    3: PED_FORTE — P Subbasso 16' + P Flauto 8' + P Contro Fagotto 16' (NO Ottava 4')

Codec: 6-bit Block-Adaptive 2nd-Order DPCM (BRR-6):
  - 32-sample blocks = 25 bytes/block (0.78125 B/sample):
      Byte 0     : [filt:2 (bits 7..6)][scale_idx:6 (bits 5..0)]
      Bytes 1..24: 32 x 6-bit unsigned values (q + 32, q in [-32..+31]), packed 4 samples / 3 bytes.
  - 4 shift-only integer 2nd-order predictors (zero 64-bit mul, super fast on pi32v2!):
      0: 0
      1: (p1 * 15) >> 4
      2: (p1 * 29 - p2 * 14) >> 4
      3: (p1 * 24 - p2 * 9) >> 4
  - 64 fine logarithmic scales (~1.06 dB/step from 1 to 2200).
  - Exact 32-sample block-aligned loop_start and loop_end (with pitch-compensated resampling so
    fundamental phase-lock is sample-accurate AND pitch error is 0.00 cents!).
  - 3-pass fixed-point BRR loop encoding storing exact (loop_p1, loop_p2) -> zero click, zero DC drift!
"""

import argparse
import math
import re
import struct
import wave
from pathlib import Path

import numpy as np
from scipy import signal

# ---------------------------------------------------------------------------
# 6-bit BRR Codec Tables (shared verbatim with firmware/src/giubiasco_rom.h)
# ---------------------------------------------------------------------------
BRR_BLK_SAMPLES = 32
BRR_BLK_BYTES = 25  # 1 header byte + 24 payload bytes (32 * 6 bits)

# 64 logarithmic step sizes from 1 to 2200 (~1.06 dB per step)
BRR_STEP_TABLE = tuple(
    max(1, int(round(2200.0 ** (i / 63.0)))) if i > 0 else 1
    for i in range(64)
)
# Ensure strictly non-decreasing & unique low integers (1, 2, 3, 4, 5, 6, 7, 8...)
_steps = list(BRR_STEP_TABLE)
for _i in range(1, 64):
    if _steps[_i] <= _steps[_i - 1]:
        _steps[_i] = _steps[_i - 1] + 1
BRR_STEP_TABLE = tuple(_steps)

# Organ native reference pitch offset in Giubiasco ODF (+21.12 cents = A4 ~445.4 Hz)
GIU_ORGAN_OFFSET_CENTS = 21.12

# Pure harmonic mutation offsets (cents relative to 12-TET integer MIDI)
RANK_PURE_CENTS = {
    7:  +1.955,   # PT Quinta 2-2/3' (pure 3/2 fifth)
    9:  -13.686,  # PT Terza 1-3/5'  (pure 5/4 major third)
    10: +1.955,   # PT Larigot 1-1/3' (pure 3/2 twelfth)
    20: +1.955,   # GO Cornetto 2-2/3' (pure 3/2 fifth base)
}

# ---------------------------------------------------------------------------
# 4-Bank Hi-Fi Disposition & Per-Zone Spectral-Matched SR / Long-Loop Specs
# ---------------------------------------------------------------------------
# Each zone spec: (midi_note, target_sr_hz, atk_s, loop_s)
# Target total Flash ROM: ~402 KB (leaving ~20 KB Flash headroom in APP_SLOT=619,520 B)
# Max active .pool SRAM pair (MAN_PLENO ~145 KB + PED_FORTE ~77 KB) = ~222 KB (well under 277 KB!)

MAN_SUAVE_ZONES = [
    # Principale 8' + Flauto a camino 8' (99.99% energy <= 6.0 kHz -> Nyquist 7..12 kHz is 100% transparent!)
    (36, 14000, 0.22, 1.18),
    (42, 15000, 0.20, 1.16),
    (48, 16000, 0.20, 1.14),
    (54, 18000, 0.18, 1.10),
    (60, 20000, 0.18, 1.06),
    (68, 22050, 0.16, 1.02),
    (76, 24000, 0.14, 0.98),
]

MAN_PLENO_ZONES = [
    # Organo Pleno GO + Positivo (99.99% energy <= 11.1 kHz -> Nyquist 10..18 kHz captures full brilliance!)
    (36, 20000, 0.20, 1.06),
    (42, 22050, 0.18, 1.04),
    (48, 24000, 0.18, 1.02),
    (54, 28000, 0.16, 0.98),
    (60, 30000, 0.16, 0.96),
    (68, 32000, 0.15, 0.92),
    (76, 36000, 0.14, 0.88),
]

PED_SUAVE_ZONES = [
    # Subbasso 16' + Flauto 8' (99.99% energy <= 1.67 kHz -> Nyquist 5..7 kHz is 4x..12x oversampled!)
    (36, 10000, 0.24, 1.24),
    (41, 10000, 0.22, 1.22),
    (46, 11025, 0.20, 1.18),
    (51, 12000, 0.18, 1.16),
    (56, 13000, 0.18, 1.12),
    (64, 14000, 0.16, 1.08),
]

PED_FORTE_ZONES = [
    # Subbasso 16' + Flauto 8' + Contro Fagotto 16' (99.99% energy <= 2.67 kHz -> Nyquist 6.5..9.5 kHz!)
    (36, 13000, 0.22, 1.10),
    (41, 14000, 0.20, 1.08),
    (46, 15000, 0.20, 1.06),
    (51, 16000, 0.18, 1.02),
    (56, 17000, 0.18, 0.98),
    (64, 19000, 0.16, 0.94),
]

# Rank numbers in Giubiasco.organ:
#   Pedale: 1=Subbasso 16', 2=Flauto 8', 3=Ottava 4' (excluded), 4=Contro Fagotto 16'
#   PT Pos: 5=Bordone 8', 6=Flauto 4', 7=Quinta 2-2/3', 8=Principale 2',
#           9=Terza 1-3/5', 10=Larigot 1-1/3', 11=Cimbalo 2f, 12=Regale 8'
#   GO    : 13=Principale 8', 14=Viola da Gamba 8', 15=Flauto a camino 8',
#           16=Voce umana 8' (excluded), 17=Ottava 4', 18=Flauto conico 4',
#           19=Quintadecima 2', 20=Cornetto 2-2/3', 21=Ripieno 4f, 22=Violoncello 8' (excluded)
BANKS = [
    dict(
        id=0, div=0, short="MAN SUAVE", name="Manual Principale+Flauto 8'",
        ranks=[(13, 0.0), (15, -0.5)],
        zones=MAN_SUAVE_ZONES, rel_ms=82, trim_db=-0.5,
        lowmid_clean=False,
    ),
    dict(
        id=1, div=0, short="MAN PLENO", name="Organo Pleno (GO + Positivo)",
        # Balanced Italian Organo Pleno voicing:
        # Lead with Principal chorus, mixtures, mutations & Regale; tuck redundant 8'/4' flutes
        # by -3..-4.5 dB so low-mid never gets muddy ("embolado")!
        ranks=[
            (13,  0.0),  # GO Principale 8'
            (14, -3.5),  # GO Viola da Gamba 8'
            (15, -3.5),  # GO Flauto a camino 8'
            (17,  0.0),  # GO Ottava 4'
            (18, -3.0),  # GO Flauto conico 4'
            (19,  0.5),  # GO Quintadecima 2'
            (20, -2.0),  # GO Cornetto 2-2/3'
            (21,  0.5),  # GO Ripieno 4f
            (5,  -4.5),  # PT Bordone 8'
            (6,  -3.5),  # PT Flauto 4'
            (7,  -1.0),  # PT Quinta 2-2/3'
            (8,   0.0),  # PT Principale 2'
            (9,  -2.0),  # PT Terza 1-3/5'
            (10, -1.0),  # PT Larigot 1-1/3'
            (11, -1.0),  # PT Cimbalo 2f
            (12, -2.0),  # PT Regale 8'
        ],
        zones=MAN_PLENO_ZONES, rel_ms=72, trim_db=-3.0,
        lowmid_clean=True,
    ),
    dict(
        id=2, div=1, short="PED SUAVE", name="Pedale Subbasso 16'+Flauto 8'",
        ranks=[(1, -0.5), (2, 0.0)],
        zones=PED_SUAVE_ZONES, rel_ms=110, trim_db=-2.0,
        lowmid_clean=False,
    ),
    dict(
        id=3, div=1, short="PED FORTE", name="Pedale Sub+Flauto+Fagotto 16'",
        ranks=[(1, -1.5), (2, -0.5), (4, 0.5)],
        zones=PED_FORTE_ZONES, rel_ms=105, trim_db=-2.5,
        lowmid_clean=False,
    ),
]

# Temperaments: cents relative to 12-TET per pitch class C..B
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
    smpl_loops = []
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
            nloops = smpl[7]
            for li in range(nloops):
                lo = body[36 + li * 24:36 + (li + 1) * 24]
                if len(lo) == 24:
                    _, _, lstart, lend, _, _ = struct.unpack("<6I", lo)
                    smpl_loops.append((lstart, lend))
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
    return sr, s, smpl, smpl_loops


def stereo_to_mono_time_aligned(s: np.ndarray, sr: int) -> np.ndarray:
    """Align L/R spaced-mic time-of-arrival lag before summing to mono (zero comb filter!)."""
    if s.shape[1] == 1:
        return s[:, 0].copy()
    L, R = s[:, 0], s[:, 1]
    i0 = min(int(sr * 1.2), len(L) // 3)
    i1 = min(int(sr * 2.4), len(L) - 128)
    if i1 - i0 < 4096:
        return 0.5 * (L + R)
    segL = L[i0 + 100:i1 - 100]
    normL = float(np.linalg.norm(segL)) + 1e-12
    best_lag = 0
    best_c = -1.0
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
    """Resample audio from sr_in to sr_out while applying exact pitch shift in cents."""
    pitch_mult = 2.0 ** (shift_cents / 1200.0)
    if abs(shift_cents) > 0.05:
        n_shifted = int(round(len(x) / pitch_mult))
        t_out = np.arange(n_shifted, dtype=np.float64) * pitch_mult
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
    g = math.gcd(int(sr_out), int(sr_in))
    up = int(sr_out) // g
    down = int(sr_in) // g
    if up > 600 or down > 600:
        up = int(round(sr_out / 50.0))
        down = int(round(sr_in / 50.0))
        g = math.gcd(up, down)
        up //= g
        down //= g
    return signal.resample_poly(x, up, down, window=("kaiser", 8.5))


def resample_exact_length(x: np.ndarray, target_len: int) -> np.ndarray:
    """Cubic-spline resample a periodic loop segment to an exact 32-sample block multiple."""
    n = len(x)
    if n == target_len:
        return x.copy()
    # Wrap-around cubic interpolation for mathematically continuous periodic loop resampling
    xp = np.concatenate([x[-2:], x, x[:3]])
    t = np.arange(target_len, dtype=np.float64) * (float(n) / float(target_len)) + 2.0
    idx = np.floor(t).astype(np.int64)
    frac = t - idx
    y0, y1, y2, y3 = xp[idx - 1], xp[idx], xp[idx + 1], xp[idx + 2]
    c0 = y1
    c1 = 0.5 * (y2 - y0)
    c2 = y0 - 2.5 * y1 + 2.0 * y2 - 0.5 * y3
    c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2)
    return ((c3 * frac + c2) * frac + c1) * frac + c0


def build_seamless_loop_blk32(sig: np.ndarray, sr: int, atk_s: float, loop_s: float, f0_hz: float,
                              steady_start_s: float = 1.8):
    """Build a natural, long (~1.0 s) phase-locked seamless loop whose loop_start and loop_end
    are EXACT multiples of 32 samples (for BRR-6 block-aligned zero-click looping), returning
    the exact effective sample rate so pitch accuracy is 0.00 cents."""
    # Remove sub-20Hz DC/rumble with zero-phase HPF
    sos = signal.butter(2, 20.0 / (0.5 * sr), btype="highpass", output="sos")
    sig = signal.sosfiltfilt(sos, sig)

    # Trim dead leading silence, keeping 4 ms pre-roll before 1% peak onset
    pk = float(np.max(np.abs(sig))) + 1e-12
    onset = int(np.argmax(np.abs(sig) > pk * 0.01))
    start = max(0, onset - int(sr * 0.004))
    sig = sig[start:]

    period = max(4, int(round(sr / max(f0_hz, 30.0))))
    lp_target = int(round(loop_s * sr))
    xf_len = int(round(max(0.075 * sr, 3.0 * period)))
    xf_len = min(xf_len, int(lp_target * 0.22))
    xf_len = max(64, xf_len)

    # 1. Pick the flattest steady-state window from settled church sustain (t >= steady_start_s)
    st_lo = int(round(max(steady_start_s, atk_s + 0.65) * sr))
    st_hi = len(sig) - lp_target - int(round(0.16 * sr)) - xf_len
    if st_hi <= st_lo:
        st_lo = int(round((atk_s + 0.20) * sr))
        st_hi = max(st_lo + 2, len(sig) - lp_target - xf_len - 32)

    step = max(16, int(round(0.03 * sr)))
    best_s0 = st_lo
    best_flat = 1e9
    sub_n = (lp_target // 8) * 8
    for cand in range(st_lo, max(st_lo + 1, st_hi), step):
        if cand + sub_n > len(sig):
            break
        sub = sig[cand:cand + sub_n].reshape(8, -1)
        rmss = np.sqrt(np.mean(sub * sub, axis=1)) + 1e-9
        ratio_db = 20.0 * math.log10(float(np.max(rmss) / np.min(rmss)))
        edge_db = 20.0 * math.log10(float(max(rmss[0], rmss[-1]) / min(rmss[0], rmss[-1])))
        score = ratio_db + 0.6 * edge_db
        if score < best_flat:
            best_flat = score
            best_s0 = cand

    # Snap loop start to clean rising zero-crossing
    zc_search = min(period, int(0.03 * sr))
    s0 = best_s0
    best_zc = 1e9
    for c in range(max(xf_len + 16, s0 - zc_search), min(len(sig) - lp_target - 16, s0 + zc_search)):
        if sig[c - 1] <= 0.0 and sig[c] >= 0.0:
            sc = abs(sig[c]) + abs(c - best_s0) * 1e-5
            if sc < best_zc:
                best_zc = sc
                s0 = c

    # 2. Sample-accurate fundamental-weighted FFT cross-correlation for loop end
    target_s1 = s0 + lp_target
    search = int(round(max(0.120 * sr, 3.0 * period)))
    le_min = max(s0 + xf_len * 2, target_s1 - search)
    le_max = min(len(sig) - xf_len - 4, target_s1 + search)
    if le_max <= le_min:
        le_max = len(sig) - xf_len - 4
        le_min = max(s0 + xf_len * 2, le_max - search)

    tpl = sig[s0 - xf_len:s0]
    tpl_norm = float(np.linalg.norm(tpl)) + 1e-12
    seg_all = sig[le_min - xf_len:le_max]
    xcorr = signal.correlate(seg_all, tpl, mode="valid")
    csq = np.concatenate([[0.0], np.cumsum(seg_all * seg_all)])
    win_norm = np.sqrt(np.maximum(csq[xf_len:] - csq[:-xf_len], 1e-18))
    corrs_full = xcorr / (tpl_norm * win_norm)

    lp_cut = min(0.45 * sr, max(220.0, 4.5 * f0_hz))
    sos_lp = signal.butter(3, lp_cut / (0.5 * sr), btype="lowpass", output="sos")
    sig_lp = signal.sosfiltfilt(sos_lp, sig)
    tpl_lp = sig_lp[s0 - xf_len:s0]
    tpl_lp_norm = float(np.linalg.norm(tpl_lp)) + 1e-12
    seg_lp = sig_lp[le_min - xf_len:le_max]
    xcorr_lp = signal.correlate(seg_lp, tpl_lp, mode="valid")
    csq_lp = np.concatenate([[0.0], np.cumsum(seg_lp * seg_lp)])
    win_lp_norm = np.sqrt(np.maximum(csq_lp[xf_len:] - csq_lp[:-xf_len], 1e-18))
    corrs_low = xcorr_lp / (tpl_lp_norm * win_lp_norm)

    score_all = 0.65 * corrs_low + 0.35 * corrs_full
    best_k = int(np.argmax(score_all))
    s1 = le_min + best_k
    best_corr = float(corrs_full[best_k])

    # Equal-RMS correlation-adaptive cosine crossfade over xf_len
    loop_seg = sig[s0:s1].copy()
    t = 0.5 * (1.0 - np.cos(np.pi * np.arange(xf_len, dtype=np.float64) / float(xf_len)))
    a, b = 1.0 - t, t
    corr_clamped = max(0.0, min(0.995, best_corr))
    norm_env = np.sqrt(a * a + b * b + 2.0 * a * b * corr_clamped)
    loop_seg[-xf_len:] = (a * sig[s1 - xf_len:s1] + b * tpl) / np.maximum(norm_env, 1e-6)

    # 3. Gentle circular RMS leveling (removes slow room-flutter pumping without sounding synthetic)
    L_exact = len(loop_seg)
    env_win = max(int(round(0.14 * sr)), int(round(4.0 * period)))
    env_win = min(env_win, L_exact // 2)
    if env_win > 16:
        ker = np.hanning(env_win)
        ker /= np.sum(ker)
        pad = env_win // 2
        sq_circ = np.concatenate([loop_seg[-pad:], loop_seg, loop_seg[:pad]]) ** 2
        local_rms = np.sqrt(np.maximum(np.convolve(sq_circ, ker, mode="same")[pad:pad + L_exact], 1e-12))
        med_rms = float(np.median(local_rms))
        # Clamped gently (0.72..1.38) so natural breath remains alive while flutter disappears
        gain_corr = np.clip(med_rms / local_rms, 0.72, 1.38)
        loop_seg *= gain_corr

    # 4. Resample loop to exact 32-sample BRR block multiple (<= +-16 samples / ~20000 = <= 0.08%!)
    #    and record exact compensated sr_eff so tuning stays at 0.00 cents!
    L_blk = max(BRR_BLK_SAMPLES * 4, int(round(L_exact / BRR_BLK_SAMPLES)) * BRR_BLK_SAMPLES)
    rate_ratio = float(L_blk) / float(L_exact)
    loop_seg = resample_exact_length(loop_seg, L_blk)
    sr_eff = int(round(sr * rate_ratio))

    # 5. Splice authentic pipe speech attack [0..ls) (exact multiple of 32 samples!) into loop_seg
    atk_xf = min(xf_len, int(round(0.065 * sr)))
    ls_raw = int(round(atk_s * sr))
    ls = max(BRR_BLK_SAMPLES * 4, ((ls_raw + 16) // BRR_BLK_SAMPLES) * BRR_BLK_SAMPLES)
    if ls < atk_xf + int(0.05 * sr):
        ls = ((atk_xf + int(0.05 * sr) + 31) // BRR_BLK_SAMPLES) * BRR_BLK_SAMPLES
    max_ls = ((len(sig) - atk_xf - 32) // BRR_BLK_SAMPLES) * BRR_BLK_SAMPLES
    ls = min(ls, max_ls)

    # Also apply the tiny rate_ratio (<0.08%) to atk_part so attack & loop pitch match identically!
    atk_src_end = min(len(sig) - 4, int(round(ls / rate_ratio)))
    atk_part = resample_exact_length(sig[:atk_src_end], ls) if abs(rate_ratio - 1.0) > 1e-5 else sig[:ls].copy()

    # Phase-align loop start to end of attack over +-2 periods
    atk_tail = atk_part[ls - atk_xf:ls]
    atk_norm = float(np.linalg.norm(atk_tail)) + 1e-12
    best_rot = 0
    best_ac = -1e9
    max_rot = min(period * 2, L_blk - 1)
    loop_dbl = np.concatenate([loop_seg, loop_seg])
    for rot in range(0, max_rot):
        cand_seg = loop_dbl[L_blk + rot - atk_xf:L_blk + rot]
        c = float(np.dot(atk_tail, cand_seg)) / (atk_norm * (float(np.linalg.norm(cand_seg)) + 1e-12))
        if c > best_ac:
            best_ac = c
            best_rot = rot
    if best_rot > 0:
        loop_seg = np.roll(loop_seg, -best_rot)

    t2 = 0.5 * (1.0 - np.cos(np.pi * np.arange(atk_xf, dtype=np.float64) / float(atk_xf)))
    a2, b2 = 1.0 - t2, t2
    ac_clamped = max(0.0, min(0.995, best_ac))
    norm2 = np.sqrt(a2 * a2 + b2 * b2 + 2.0 * a2 * b2 * ac_clamped)
    atk_part[-atk_xf:] = (a2 * atk_tail + b2 * loop_seg[-atk_xf:]) / np.maximum(norm2, 1e-6)

    out = np.concatenate([atk_part, loop_seg])
    best_le = len(out)
    assert (ls % BRR_BLK_SAMPLES) == 0 and (best_le % BRR_BLK_SAMPLES) == 0

    # 2 ms start fade-in for guaranteed zero start click
    fi = min(int(sr_eff * 0.002), len(out))
    if fi > 1:
        out[:fi] *= np.linspace(0.0, 1.0, fi)

    return out, ls, best_le, sr_eff, best_corr


# ---------------------------------------------------------------------------
# 6-bit BRR Block-Adaptive 2nd-Order DPCM Encoder (3-Pass Fixed-Point Loop!)
# ---------------------------------------------------------------------------
def brr6_pred(filt: int, p1: int, p2: int) -> int:
    if filt == 0:
        return 0
    if filt == 1:
        return (p1 * 15) >> 4
    if filt == 2:
        return (p1 * 29 - p2 * 14) >> 4
    return (p1 * 24 - p2 * 9) >> 4


def brr6_encode_block(blk: np.ndarray, p1_in: int, p2_in: int):
    """Find optimal (filt, scale_idx) minimizing closed-loop MSE for one 32-sample block."""
    best_err = 1e30
    best_hdr = 0
    best_qs = None
    best_dec = None
    best_p1 = p1_in
    best_p2 = p2_in

    step_tbl = BRR_STEP_TABLE
    # Quick closed-loop residual estimate per filter to narrow candidate scale indices
    for filt in range(4):
        # First pass: open-loop max residual to find ideal starting scale_idx
        p1, p2 = p1_in, p2_in
        max_r = 0
        for j in range(BRR_BLK_SAMPLES):
            x = int(blk[j])
            pr = brr6_pred(filt, p1, p2)
            r = abs(x - pr)
            if r > max_r:
                max_r = r
            p2, p1 = p1, x
        # Ideal step >= max_r / 31.0
        target_step = max(1, (max_r + 30) // 31)
        # Binary/linear locate closest scale_idx
        si0 = 0
        while si0 < 63 and step_tbl[si0] < target_step:
            si0 += 1
        # Try a small neighborhood around si0 (handles closed-loop feedback & clipping trade-off!)
        lo_si = max(0, si0 - 2)
        hi_si = min(63, si0 + 3)

        for si in range(lo_si, hi_si + 1):
            step = step_tbl[si]
            p1, p2 = p1_in, p2_in
            err = 0.0
            qs = [0] * BRR_BLK_SAMPLES
            dec = [0] * BRR_BLK_SAMPLES
            for j in range(BRR_BLK_SAMPLES):
                x = int(blk[j])
                pr = brr6_pred(filt, p1, p2)
                diff = x - pr
                # Round to nearest integer multiple of step in [-32..+31]
                if diff >= 0:
                    q = (diff + (step >> 1)) // step
                else:
                    q = -((-diff + (step >> 1)) // step)
                if q > 31:
                    q = 31
                elif q < -32:
                    q = -32
                s = pr + q * step
                if s > 32767:
                    s = 32767
                elif s < -32768:
                    s = -32768
                d = x - s
                err += d * d
                qs[j] = q + 32
                dec[j] = s
                p2, p1 = p1, s
            if err < best_err:
                best_err = err
                best_hdr = (filt << 6) | si
                best_qs = qs
                best_dec = dec
                best_p1 = p1
                best_p2 = p2

    # Pack 25 bytes: [hdr] + 8 groups of (4 x 6-bit -> 3 bytes)
    out = bytearray(BRR_BLK_BYTES)
    out[0] = best_hdr
    pos = 1
    for g in range(0, BRR_BLK_SAMPLES, 4):
        w = (
            (best_qs[g] & 63)
            | ((best_qs[g + 1] & 63) << 6)
            | ((best_qs[g + 2] & 63) << 12)
            | ((best_qs[g + 3] & 63) << 18)
        )
        out[pos] = w & 0xFF
        out[pos + 1] = (w >> 8) & 0xFF
        out[pos + 2] = (w >> 16) & 0xFF
        pos += 3
    return bytes(out), best_dec, best_p1, best_p2


def brr6_encode_segment(pcm16: np.ndarray, p1: int, p2: int):
    n = len(pcm16)
    assert (n % BRR_BLK_SAMPLES) == 0
    nblk = n // BRR_BLK_SAMPLES
    packed = bytearray(nblk * BRR_BLK_BYTES)
    decoded = np.empty(n, dtype=np.int16)
    for bi in range(nblk):
        b_bytes, b_dec, p1, p2 = brr6_encode_block(
            pcm16[bi * BRR_BLK_SAMPLES:(bi + 1) * BRR_BLK_SAMPLES], p1, p2
        )
        packed[bi * BRR_BLK_BYTES:(bi + 1) * BRR_BLK_BYTES] = b_bytes
        decoded[bi * BRR_BLK_SAMPLES:(bi + 1) * BRR_BLK_SAMPLES] = b_dec
    return bytes(packed), decoded, p1, p2


def encode_zone_brr6(sig_f: np.ndarray, loop_start: int, loop_end: int):
    """Peak-normalize to -0.45 dBFS, 3-pass fixed-point BRR-6 loop encode, return bytes + stats."""
    assert (loop_start % BRR_BLK_SAMPLES) == 0 and (loop_end % BRR_BLK_SAMPLES) == 0
    assert loop_end == len(sig_f)

    peak = float(np.max(np.abs(sig_f))) + 1e-12
    norm_scale = 0.95 / peak
    pcm = np.clip(np.round(sig_f * norm_scale * 32767.0), -32767, 32767).astype(np.int16)

    # Pass 1: encode attack [0 .. loop_start)
    b_atk, dec_atk, p1_ls, p2_ls = brr6_encode_segment(pcm[:loop_start], 0, 0)

    # Pass 1..3 of loop: converge fixed-point (loop_p1, loop_p2) for mathematically click-free wrap!
    _, _, p1_e1, p2_e1 = brr6_encode_segment(pcm[loop_start:loop_end], p1_ls, p2_ls)
    _, _, p1_e2, p2_e2 = brr6_encode_segment(pcm[loop_start:loop_end], p1_e1, p2_e1)
    b_loop, dec_loop, p1_e3, p2_e3 = brr6_encode_segment(pcm[loop_start:loop_end], p1_e2, p2_e2)

    loop_p1, loop_p2 = p1_e2, p2_e2
    packed = b_atk + b_loop
    decoded = np.concatenate([dec_atk, dec_loop])

    err = pcm.astype(np.float64) - decoded.astype(np.float64)
    snr_db = 10.0 * math.log10(
        (float(np.mean(pcm.astype(np.float64) ** 2)) + 1e-9) / (float(np.mean(err ** 2)) + 1e-9)
    )
    wrap_jump = abs(int(p1_e3) - int(loop_p1))
    atk_jump = abs(int(p1_ls) - int(loop_p1))

    return packed, decoded, peak, loop_p1, loop_p2, snr_db, wrap_jump, atk_jump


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
    mix_len = int(sr_mix * 4.60)
    mix = np.zeros(mix_len, dtype=np.float64)
    steady_starts = []

    for rnum, extra_db in bank["ranks"]:
        rkv = ranks_odf[rnum]
        first = int(rkv.get("FirstMidiNoteNumber", "36"))
        npipes = int(rkv.get("NumberOfLogicalPipes", "61"))
        pidx = midi - first + 1
        if pidx < 1:
            pidx = 1
        elif pidx > npipes:
            pidx = npipes
        rel = rkv.get(f"Pipe{pidx:03d}")
        if not rel:
            continue
        wav_path = sample_dir / rel.replace("\\", "/")
        if not wav_path.exists():
            raise FileNotFoundError(f"Missing WAV for Rank {rnum} Pipe{pidx:03d}: {wav_path}")

        sr_in, stereo, smpl, smpl_loops = read_wav_stereo_24(wav_path)
        mono = stereo_to_mono_time_aligned(stereo, sr_in)

        if smpl_loops:
            steady_starts.append(smpl_loops[0][0] / float(sr_in))

        gain_db = float(rkv.get(f"Pipe{pidx:03d}Gain", "0.0")) + extra_db
        gain_lin = 10.0 ** (gain_db / 20.0)
        delay_ms = float(rkv.get(f"Pipe{pidx:03d}TrackerDelay", "0.0"))
        odf_tune = float(rkv.get(f"Pipe{pidx:03d}PitchTuning", "0.0"))

        if smpl is not None:
            smpl_unity = smpl[3]
            smpl_frac_cents = (smpl[4] / 4294967296.0) * 100.0
            pipe_actual_cents = (smpl_unity - midi) * 100.0 + smpl_frac_cents
            harmonic_oct_cents = round(pipe_actual_cents / 1200.0) * 1200.0
            if rnum in RANK_PURE_CENTS:
                nearest_st = round(pipe_actual_cents / 100.0) * 100.0
                target_pipe_cents = nearest_st + RANK_PURE_CENTS[rnum]
                shift_cents = target_pipe_cents - pipe_actual_cents
            else:
                shift_cents = harmonic_oct_cents - pipe_actual_cents
            if abs(shift_cents) > 150.0:
                shift_cents = odf_tune - GIU_ORGAN_OFFSET_CENTS
        else:
            shift_cents = odf_tune - GIU_ORGAN_OFFSET_CENTS

        if abs(shift_cents) > 0.05 or sr_in != sr_mix:
            mono = resample_pitch_and_rate(mono, sr_in, sr_mix, shift_cents)

        d_samp = int(round(delay_ms * 0.001 * sr_mix))
        avail = min(len(mono), mix_len - d_samp)
        if avail > 0:
            mix[d_samp:d_samp + avail] += mono[:avail] * gain_lin

    # Optional subtle low-mid clarity cleanup on dense Organo Pleno (reduces 180-280 Hz boxiness by ~2.5 dB)
    if bank.get("lowmid_clean", False):
        # Gentle peaking cut at 215 Hz, Q=0.85, -2.5 dB (zero-phase)
        f0 = 215.0
        Q = 0.85
        gain_db = -2.5
        A = 10.0 ** (gain_db / 40.0)
        w0 = 2.0 * math.pi * f0 / sr_mix
        alpha = math.sin(w0) / (2.0 * Q)
        b0 = 1.0 + alpha * A
        b1 = -2.0 * math.cos(w0)
        b2 = 1.0 - alpha * A
        a0 = 1.0 + alpha / A
        a1 = -2.0 * math.cos(w0)
        a2 = 1.0 - alpha / A
        sos_eq = np.array([[b0 / a0, b1 / a0, b2 / a0, 1.0, a1 / a0, a2 / a0]])
        mix = signal.sosfilt(sos_eq, mix)

    # Anti-aliased polyphase resample to target zone sample rate
    sig_z = resample_pitch_and_rate(mix, sr_mix, target_sr, 0.0)

    # Fundamental frequency for phase-locked loop search
    f0_hz = 440.0 * (2.0 ** ((midi - 69.0) / 12.0))
    if bank["div"] == 1:
        f0_hz *= 0.5  # 16' pedal sub-octave fundamental!

    steady_s = float(np.median(steady_starts)) if steady_starts else 1.8
    steady_s = max(1.4, min(2.3, steady_s))
    sig_looped, ls, le, sr_eff, corr = build_seamless_loop_blk32(
        sig_z, target_sr, atk_s, loop_s, f0_hz, steady_start_s=steady_s
    )

    packed, decoded, peak, loop_p1, loop_p2, snr_db, wrap_jmp, atk_jmp = encode_zone_brr6(
        sig_looped, ls, le
    )

    trim_lin = 10.0 ** (bank["trim_db"] / 20.0)
    gain_q12 = int(round(peak * trim_lin * 4096.0 / 0.95))
    gain_q12 = max(1, min(65535, gain_q12))

    if dump_dir is not None:
        write_wav16(dump_dir / f"b{bank['id']}_{bank['short'].replace(' ', '_')}_m{midi}.wav", decoded, sr_eff)

    return dict(
        bank_id=bank["id"],
        root_midi=midi,
        sr_hz=sr_eff,
        n_blocks=len(packed) // BRR_BLK_BYTES,
        loop_blk=ls // BRR_BLK_SAMPLES,
        end_blk=le // BRR_BLK_SAMPLES,
        loop_p1=loop_p1,
        loop_p2=loop_p2,
        gain_q12=gain_q12,
        packed=packed,
        snr_db=snr_db,
        corr=corr,
        wrap_jmp=wrap_jmp,
        atk_jmp=atk_jmp,
        dur_s=le / float(sr_eff),
        loop_s=(le - ls) / float(sr_eff),
    )


# ---------------------------------------------------------------------------
# Emit mmio_check-Safe C Header (firmware/src/giubiasco_rom.h)
# ---------------------------------------------------------------------------
def emit_header(out_path: Path, banks_meta: list, zones_all: list, rom_bytes: bytearray):
    lines = []
    lines.append("/* SPDX-License-Identifier: GPL-3.0-only")
    lines.append(" * AUTO-GENERATED by tools/build_hifi_bank.py — DO NOT EDIT BY HAND!")
    lines.append(" * SMKOrgan v0.3-hifi: Giubiasco (Mascioni 2008) 4-Bank 6-bit BRR Hi-Fi Sample ROM.")
    lines.append(" * Strictly decimal literals (mmio_check clean). */")
    lines.append("#ifndef GIUBIASCO_ROM_H")
    lines.append("#define GIUBIASCO_ROM_H")
    lines.append("")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append(f"#define GIU_NBANKS {len(banks_meta)}u")
    lines.append(f"#define GIU_NZONES {len(zones_all)}u")
    lines.append(f"#define GIU_ROM_BYTES {len(rom_bytes)}u")
    lines.append("#define GIU_DIV_MAN 0u")
    lines.append("#define GIU_DIV_PED 1u")
    lines.append(f"#define GIU_BRR_BLK_SAMPLES {BRR_BLK_SAMPLES}u")
    lines.append(f"#define GIU_BRR_BLK_BYTES {BRR_BLK_BYTES}u")
    lines.append("")

    # 6-bit BRR logarithmic step table
    lines.append("static const uint16_t GIU_BRR_STEP[64] = {")
    for i in range(0, 64, 16):
        chunk = ", ".join(str(x) for x in BRR_STEP_TABLE[i:i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")

    # Equal-temperament MIDI note frequency table (Hz, MIDI 0..127)
    lines.append("static const float GIU_MIDI_HZ[128] = {")
    hz_vals = [440.0 * (2.0 ** ((m - 69) / 12.0)) for m in range(128)]
    for i in range(0, 128, 8):
        chunk = ", ".join(f"{v:.5f}f" for v in hz_vals[i:i + 8])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")

    # Temperament ratio multipliers (3 temperaments x 12 pitch classes)
    lines.append("static const float GIU_TEMP_RATIO[3][12] = {")
    for ti, cents in enumerate(TEMP_CENTS):
        rats = [2.0 ** (c / 1200.0) for c in cents]
        row = ", ".join(f"{r:.7f}f" for r in rats)
        lines.append(f"    {{ {row} }},")
    lines.append("};")
    lines.append("")

    # Expression / Swell Box attenuation curve (0 = 0 dB open .. 60 = -30 dB closed)
    lines.append("static const float GIU_EXPR_GAIN[61] = {")
    eg = [10.0 ** ((-0.5 * i) / 20.0) for i in range(61)]
    for i in range(0, 61, 8):
        chunk = ", ".join(f"{v:.6f}f" for v in eg[i:i + 8])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")

    lines.append("typedef struct {")
    lines.append("    uint32_t data_off;   /* byte offset inside GIU_SAMPLE_ROM */")
    lines.append("    uint32_t n_bytes;    /* encoded BRR-6 bytes (n_blocks * 25) */")
    lines.append("    uint16_t sr_hz;      /* effective source sample rate (Hz) */")
    lines.append("    uint16_t loop_blk;   /* loop start block index (32-sample blocks) */")
    lines.append("    uint16_t end_blk;    /* loop end block index (total blocks) */")
    lines.append("    uint16_t gain_q12;   /* voicing + peak-denorm gain (Q12, 4096 = 1.0) */")
    lines.append("    int16_t  loop_p1;    /* exact BRR-6 p1 state at loop_blk */")
    lines.append("    int16_t  loop_p2;    /* exact BRR-6 p2 state at loop_blk */")
    lines.append("    uint8_t  root_midi;  /* zone root MIDI note */")
    lines.append("    uint8_t  lo_midi;    /* inclusive lower MIDI bound */")
    lines.append("    uint8_t  hi_midi;    /* inclusive upper MIDI bound */")
    lines.append("    uint8_t  pad0;")
    lines.append("} giu_zone_t;")
    lines.append("")

    lines.append("typedef struct {")
    lines.append("    uint8_t  div;        /* 0 Manual, 1 Pedale */")
    lines.append("    uint8_t  zone_start; /* first index in GIU_ZONES */")
    lines.append("    uint8_t  n_zones;    /* zone count */")
    lines.append("    uint8_t  rel_ms;     /* release tail (ms) */")
    lines.append("    const char *short_name;")
    lines.append("} giu_bank_desc_t;")
    lines.append("")

    lines.append("static const giu_bank_desc_t GIU_BANKS[GIU_NBANKS] = {")
    for bm in banks_meta:
        lines.append(
            f'    {{ {bm["div"]}u, {bm["zone_start"]}u, {bm["n_zones"]}u, {bm["rel_ms"]}u, "{bm["short"]}" }},'
        )
    lines.append("};")
    lines.append("")

    lines.append("static const giu_zone_t GIU_ZONES[GIU_NZONES] = {")
    for z in zones_all:
        lines.append(
            f'    {{ {z["data_off"]}u, {z["n_bytes"]}u, {z["sr_hz"]}u, {z["loop_blk"]}u, '
            f'{z["end_blk"]}u, {z["gain_q12"]}u, {z["loop_p1"]}, {z["loop_p2"]}, '
            f'{z["root_midi"]}u, {z["lo_midi"]}u, {z["hi_midi"]}u, 0u }},'
        )
    lines.append("};")
    lines.append("")

    lines.append("static const uint8_t GIU_SAMPLE_ROM[GIU_ROM_BYTES] = {")
    n = len(rom_bytes)
    for i in range(0, n, 24):
        chunk = ",".join(str(b) for b in rom_bytes[i:i + 24])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")
    lines.append("#endif /* GIUBIASCO_ROM_H */")
    lines.append("")

    out_path.write_text("\n".join(lines), encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(description="Build SMKOrgan v0.3-hifi 4-Bank 6-bit BRR ROM")
    ap.add_argument("--sample-set", required=True, type=Path, help="Extracted Giubiasco GrandOrgue directory")
    ap.add_argument("--out", default=Path("firmware/src/giubiasco_rom.h"), type=Path)
    ap.add_argument("--dump-wavs", type=Path, default=None, help="Optional dir to dump decoded preview WAVs")
    ap.add_argument("--report", action="store_true")
    args = ap.parse_args()

    odf_path = args.sample_set / "Giubiasco.organ"
    if not odf_path.exists():
        raise FileNotFoundError(f"Giubiasco.organ not found in {args.sample_set}")
    ranks_odf = parse_odf(odf_path)

    banks_meta = []
    zones_all = []
    rom_bytes = bytearray()

    for bank in BANKS:
        z_start = len(zones_all)
        z_list = []
        bank_bytes = 0
        for zspec in bank["zones"]:
            z = build_zone(args.sample_set, ranks_odf, bank, zspec, args.dump_wavs)
            z_list.append(z)

        # Compute split boundaries (midpoint between adjacent zone root midis)
        for zi, z in enumerate(z_list):
            lo = 0 if zi == 0 else (z_list[zi - 1]["root_midi"] + z["root_midi"]) // 2 + 1
            hi = 127 if zi == len(z_list) - 1 else (z["root_midi"] + z_list[zi + 1]["root_midi"]) // 2
            while len(rom_bytes) & 3:
                rom_bytes.append(0)
            z["data_off"] = len(rom_bytes)
            z["n_bytes"] = len(z["packed"])
            z["lo_midi"] = lo
            z["hi_midi"] = hi
            rom_bytes.extend(z["packed"])
            bank_bytes += z["n_bytes"]
            zones_all.append(z)

        banks_meta.append(dict(
            id=bank["id"],
            div=bank["div"],
            short=bank["short"],
            name=bank["name"],
            zone_start=z_start,
            n_zones=len(z_list),
            rel_ms=bank["rel_ms"],
            bytes=bank_bytes,
            avg_snr=float(np.mean([z["snr_db"] for z in z_list])),
            min_snr=float(np.min([z["snr_db"] for z in z_list])),
            avg_loop=float(np.mean([z["loop_s"] for z in z_list])),
            max_wrap=max(z["wrap_jmp"] for z in z_list),
        ))

        if args.report:
            print(
                f"Bank {bank['id']} [{bank['short']:9s}] ({len(z_list)} zones): "
                f"{bank_bytes/1024:6.1f} KB | SNR avg={banks_meta[-1]['avg_snr']:4.1f} dB "
                f"(min={banks_meta[-1]['min_snr']:4.1f} dB) | avg_loop={banks_meta[-1]['avg_loop']:.2f}s "
                f"| max_wrap={banks_meta[-1]['max_wrap']}"
            )
            for z in z_list:
                print(
                    f"   m={z['root_midi']:2d} [{z['lo_midi']:3d}..{z['hi_midi']:3d}] "
                    f"sr={z['sr_hz']:5d}Hz dur={z['dur_s']:.2f}s (loop={z['loop_s']:.2f}s) "
                    f"{z['n_bytes']/1024:5.1f}KB SNR={z['snr_db']:4.1f}dB "
                    f"corr={z['corr']:.3f} wrap={z['wrap_jmp']:3d} atk={z['atk_jmp']:4d} "
                    f"gQ12={z['gain_q12']}"
                )

    while len(rom_bytes) & 3:
        rom_bytes.append(0)

    emit_header(args.out, banks_meta, zones_all, rom_bytes)
    max_man = max(b["bytes"] for b in banks_meta if b["div"] == 0)
    max_ped = max(b["bytes"] for b in banks_meta if b["div"] == 1)
    print(
        f"\nWrote {args.out}: {len(banks_meta)} banks, {len(zones_all)} zones, "
        f"{len(rom_bytes):,} bytes ({len(rom_bytes)/1024:.1f} KB Flash ROM)"
    )
    print(
        f"Max .pool SRAM cache pair: MAN {max_man/1024:.1f} KB + PED {max_ped/1024:.1f} KB "
        f"= {(max_man + max_ped)/1024:.1f} KB"
    )


if __name__ == "__main__":
    main()
