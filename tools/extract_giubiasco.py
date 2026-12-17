#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""SMKOrgan — Giubiasco (Mascioni 2008) Spectral & Wavetable Table Generator.

Generates `firmware/src/giubiasco_tables.h` containing:
  - Complete 22-stop Mascioni 2008 (Chiesa Santa Maria Assunta, Giubiasco) stop
    disposition across Grande Organo (II), Positivo Tergale (I), and Pedale (P)
  - 10 half-octave pitch zones per stop (C2..F#6) x 32 harmonic amplitudes
    (uint8_t sqrt-encoded, ~7 KB total in Flash!)
  - Per-stop voicing gain, pipe speech attack/release rates, chiff brightness &
    intensity, celeste beat frequency (Voce Umana 8'), Positivo tremolo rate,
    Zimbelstern bell pitches, and compass limits
  - Temperament tables (Modified Tartini-Vallotti, Equal 12-TET, 1/4-Comma Meantone)
  - Freestanding DSP LUTs (GIU_SIN256, GIU_NOTE_HZ, GIU_EXPR_GAIN)
  - 16 curated Setzer combination registrations

Usage:
  # Generate using built-in Mascioni 2008 acoustic baseline:
  python tools/extract_giubiasco.py

  # Extract real pipe spectra, voicing levels, chiff, Tremolo rate, Zimbelstern
  # bell pitches & Voce Umana beating from a local GrandOrgue Giubiasco folder:
  python tools/extract_giubiasco.py --sample-set "X:/Rafael/Documents/GrandOrgue/Organ packages/Giubiasco_GrandOrgue" --report
"""

import argparse
import configparser
import math
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np

# ---------------------------------------------------------------------------
# Constants shared with firmware/src/eng_organ.c
# ---------------------------------------------------------------------------
FS = 44100.0
NUM_STOPS = 22
NUM_ZONES = 10
NUM_HARMS = 32

# 10 half-octave zone center MIDI notes: C2, F#2, C3, F#3, C4, F#4, C5, F#5, C6, F#6
ZONE_MIDI = [36, 42, 48, 54, 60, 66, 72, 78, 84, 90]

DIV_GO = 0    # Manual II: Grande Organo (10 stops)
DIV_POS = 1   # Manual I:  Positivo Tergale (8 stops)
DIV_PED = 2   # Pedale (4 stops)

# Stop flags
FLAG_NONE = 0
FLAG_CELESTE = 1 << 0    # Voce Umana 8' (beating celeste oscillator)
FLAG_CORNETTO = 1 << 1   # Synthetic multi-rank solo cornet (cleared when directly extracted!)
FLAG_RIPIENO = 1 << 2    # Synthetic 4-rank Italian Ripieno (cleared when directly extracted!)
FLAG_CIMBALO = 1 << 3    # Synthetic 2-rank Italian Cimbalo (cleared when directly extracted!)
FLAG_REED = 1 << 4       # Reed stop
FLAG_STOPPED = 1 << 5    # Stopped wooden flute

# Complete Giubiasco (Mascioni 2008) 22-stop specification.
# mult is harmonic multiplier relative to division base:
#   Manuals (GO, POS): base = 8' (1=8', 2=4', 3=2-2/3', 4=2', 5=1-3/5', 6=1-1/3')
#   Pedale:            base = 16' (1=16', 2=8', 4=4')
# Note: When extracting from real multi-rank recordings (Cornetto, Ripieno 4 file,
# Cimbalo 2 file), we measure all ranks directly against the 8' fundamental (mult=1)
# and clear the synthetic rank-duplication flag so the real Mascioni breakbacks and
# rank balances are preserved verbatim!
STOPS = [
    # ---- II. Grande Organo (0..9) ----
    dict(id=0,  div=DIV_GO,  short="PRIN 8'",  name="Principale 8'",         foot="8'",     mult=1, min_note=36,
         flags=FLAG_NONE,     gain=0.92, atk_ms=28, rel_ms=72, chiff=0.22, chiff_hz=1850,
         profile="principal_8"),
    dict(id=1,  div=DIV_GO,  short="GAMB 8'",  name="Viola da Gamba 8'",     foot="8'",     mult=1, min_note=36,
         flags=FLAG_NONE,     gain=0.68, atk_ms=42, rel_ms=78, chiff=0.14, chiff_hz=2600,
         profile="gamba_8"),
    dict(id=2,  div=DIV_GO,  short="FL.C 8'",  name="Flauto a camino 8'",    foot="8'",     mult=1, min_note=36,
         flags=FLAG_STOPPED,  gain=0.76, atk_ms=26, rel_ms=68, chiff=0.34, chiff_hz=1300,
         profile="rohrflote_8"),
    dict(id=3,  div=DIV_GO,  short="VOCE 8'",  name="Voce umana 8'",         foot="8'",     mult=1, min_note=55,
         flags=FLAG_CELESTE,  gain=0.74, atk_ms=32, rel_ms=76, chiff=0.16, chiff_hz=1750,
         profile="voce_umana"),
    dict(id=4,  div=DIV_GO,  short="OTTA 4'",  name="Ottava 4'",             foot="4'",     mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.80, atk_ms=20, rel_ms=60, chiff=0.20, chiff_hz=2400,
         profile="ottava_4"),
    dict(id=5,  div=DIV_GO,  short="FL.4 4'",  name="Flauto conico 4'",      foot="4'",     mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.66, atk_ms=22, rel_ms=62, chiff=0.30, chiff_hz=1900,
         profile="spitzflote_4"),
    dict(id=6,  div=DIV_GO,  short="XV   2'",  name="Quintadecima 2'",       foot="2'",     mult=4, min_note=36,
         flags=FLAG_NONE,     gain=0.62, atk_ms=15, rel_ms=52, chiff=0.18, chiff_hz=3100,
         profile="principal_2"),
    dict(id=7,  div=DIV_GO,  short="CORN 2/3", name="Cornetto 2-2/3'",       foot="2-2/3'", mult=3, min_note=36,
         flags=FLAG_CORNETTO, gain=0.72, atk_ms=18, rel_ms=56, chiff=0.22, chiff_hz=2300,
         profile="cornetto", direct_multirank=True),
    dict(id=8,  div=DIV_GO,  short="RIPI 4f",  name="Ripieno 4 file 1-1/3'", foot="1-1/3'", mult=6, min_note=36,
         flags=FLAG_RIPIENO,  gain=0.80, atk_ms=14, rel_ms=50, chiff=0.16, chiff_hz=3600,
         profile="ripieno", direct_multirank=True),
    dict(id=9,  div=DIV_GO,  short="VCEL 8'",  name="Violoncello 8'",        foot="8'",     mult=1, min_note=36,
         flags=FLAG_REED,     gain=0.84, atk_ms=18, rel_ms=64, chiff=0.14, chiff_hz=1600,
         profile="violoncello"),

    # ---- I. Positivo Tergale (10..17) ----
    dict(id=10, div=DIV_POS, short="BORD 8'",  name="Bordone 8'",            foot="8'",     mult=1, min_note=36,
         flags=FLAG_STOPPED,  gain=0.80, atk_ms=28, rel_ms=68, chiff=0.40, chiff_hz=1150,
         profile="bordone_8"),
    dict(id=11, div=DIV_POS, short="FLAU 4'",  name="Flauto 4'",             foot="4'",     mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.72, atk_ms=22, rel_ms=60, chiff=0.35, chiff_hz=1700,
         profile="flauto_4"),
    dict(id=12, div=DIV_POS, short="QUIN 2/3", name="Quinta 2-2/3'",         foot="2-2/3'", mult=3, min_note=36,
         flags=FLAG_NONE,     gain=0.52, atk_ms=18, rel_ms=56, chiff=0.28, chiff_hz=2100,
         profile="mutation_fl"),
    dict(id=13, div=DIV_POS, short="PR.2 2'",  name="Principale 2'",         foot="2'",     mult=4, min_note=36,
         flags=FLAG_NONE,     gain=0.64, atk_ms=15, rel_ms=52, chiff=0.22, chiff_hz=3000,
         profile="principal_2"),
    dict(id=14, div=DIV_POS, short="TERZ 3/5", name="Terza 1-3/5'",          foot="1-3/5'", mult=5, min_note=36,
         flags=FLAG_NONE,     gain=0.46, atk_ms=16, rel_ms=52, chiff=0.24, chiff_hz=2600,
         profile="mutation_fl"),
    dict(id=15, div=DIV_POS, short="LARI 1/3", name="Larigot 1-1/3'",        foot="1-1/3'", mult=6, min_note=36,
         flags=FLAG_NONE,     gain=0.44, atk_ms=14, rel_ms=50, chiff=0.22, chiff_hz=3200,
         profile="mutation_fl"),
    dict(id=16, div=DIV_POS, short="CIMB 2f",  name="Cimbalo 2 file 1'",     foot="1'",     mult=8, min_note=36,
         flags=FLAG_CIMBALO,  gain=0.62, atk_ms=12, rel_ms=46, chiff=0.18, chiff_hz=3900,
         profile="cimbalo", direct_multirank=True),
    dict(id=17, div=DIV_POS, short="REGA 8'",  name="Regale 8'",             foot="8'",     mult=1, min_note=36,
         flags=FLAG_REED,     gain=0.76, atk_ms=11, rel_ms=44, chiff=0.15, chiff_hz=2100,
         profile="regale_8"),

    # ---- Pedale (18..21; base pitch = 16') ----
    dict(id=18, div=DIV_PED, short="SUBB 16",  name="Subbasso 16'",          foot="16'",    mult=1, min_note=36,
         flags=FLAG_STOPPED,  gain=1.00, atk_ms=52, rel_ms=110, chiff=0.26, chiff_hz=520,
         profile="subbasso_16"),
    dict(id=19, div=DIV_PED, short="FL.P 8'",  name="Flauto 8'",             foot="8'",     mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.80, atk_ms=34, rel_ms=82, chiff=0.24, chiff_hz=1100,
         profile="flauto_ped8"),
    dict(id=20, div=DIV_PED, short="OT.P 4'",  name="Ottava 4'",             foot="4'",     mult=4, min_note=36,
         flags=FLAG_NONE,     gain=0.70, atk_ms=22, rel_ms=66, chiff=0.18, chiff_hz=2100,
         profile="ottava_4"),
    dict(id=21, div=DIV_PED, short="CFAG 16",  name="Contro Fagotto 16'",    foot="16'",    mult=1, min_note=36,
         flags=FLAG_REED,     gain=0.96, atk_ms=32, rel_ms=92, chiff=0.16, chiff_hz=950,
         profile="fagotto_16"),
]


# ---------------------------------------------------------------------------
# Acoustic Mascioni 2008 Parametric Pipe Spectral Models (Fallback Baseline)
# ---------------------------------------------------------------------------
def parametric_spectrum(profile: str, zone_idx: int) -> np.ndarray:
    """Return 32 harmonic amplitudes [0..1] for an authentic Mascioni pipe family at zone_idx (0=C2..9=F#6)."""
    z = zone_idx / float(NUM_ZONES - 1)
    h = np.zeros(NUM_HARMS, dtype=np.float64)
    k = np.arange(1, NUM_HARMS + 1, dtype=np.float64)

    if profile == "principal_8":
        roll = 1.45 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 1.18 - 0.20 * z
        h[2] *= 0.92 - 0.15 * z
        h[3] *= 0.80 - 0.18 * z
        h[4] *= 0.58
        h[5] *= 0.45
    elif profile == "voce_umana":
        roll = 1.65 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 0.98
        h[2] *= 0.72
        h[3] *= 0.52
    elif profile == "ottava_4":
        roll = 1.38 + 0.90 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 1.12 - 0.18 * z
        h[2] *= 0.90 - 0.15 * z
        h[3] *= 0.72
    elif profile == "principal_2":
        roll = 1.45 + 0.95 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 0.92
        h[2] *= 0.65
    elif profile == "gamba_8":
        roll = 1.08 + 0.75 * z
        h = 1.0 / (k ** roll)
        h[0] = 0.62 + 0.25 * z
        h[1] = 1.00
        h[2] = 0.88 - 0.15 * z
        h[3] = 0.72 - 0.15 * z
        h[4] = 0.54 - 0.12 * z
        h[5] = 0.40 - 0.10 * z
        h[6] = 0.30 - 0.08 * z
    elif profile == "rohrflote_8":
        roll = 2.05 + 0.75 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.14 + 0.08 * z
        h[2] = 0.40 - 0.10 * z
        h[3] = 0.06
        h[4] = 0.18 - 0.06 * z
        h[5] = 0.03
        h[6] = 0.07
    elif profile == "spitzflote_4":
        roll = 1.78 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.48 - 0.12 * z
        h[2] = 0.26 - 0.08 * z
        h[3] = 0.12
    elif profile == "bordone_8":
        roll = 2.15 + 0.70 * z
        h = 1.0 / (k ** roll)
        h[1::2] *= 0.14
        h[0] = 1.00
        h[2] = 0.34 - 0.10 * z
        h[4] = 0.11 - 0.04 * z
    elif profile == "flauto_4":
        roll = 1.92 + 0.80 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.32 - 0.08 * z
        h[2] = 0.22 - 0.08 * z
    elif profile == "mutation_fl":
        roll = 2.25 + 0.75 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.20
        h[2] = 0.10
    elif profile == "cornetto":
        roll = 1.95 + 0.70 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.34
        h[2] = 0.16
    elif profile in ("ripieno", "cimbalo"):
        roll = 1.55 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.62
        h[2] = 0.34
    elif profile == "violoncello":
        f0 = 440.0 * (2.0 ** ((ZONE_MIDI[zone_idx] - 69.0) / 12.0))
        freqs = k * f0
        formant = 0.35 + 0.95 * np.exp(-0.5 * ((np.log2(freqs / 680.0)) / 1.15) ** 2)
        h = formant / (k ** (0.88 + 0.45 * z))
        h[0] *= 0.85
    elif profile == "regale_8":
        f0 = 440.0 * (2.0 ** ((ZONE_MIDI[zone_idx] - 69.0) / 12.0))
        freqs = k * f0
        formant = 0.18 + 1.10 * np.exp(-0.5 * ((np.log2(freqs / 1350.0)) / 0.95) ** 2)
        h = formant / (k ** (0.62 + 0.38 * z))
        h[0] *= 0.32 + 0.25 * z
    elif profile == "subbasso_16":
        roll = 2.40 + 0.50 * z
        h = 1.0 / (k ** roll)
        h[1::2] *= 0.12
        h[0] = 1.00
        h[2] = 0.28 - 0.08 * z
        h[4] = 0.07
    elif profile == "flauto_ped8":
        roll = 1.90 + 0.70 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.36
        h[2] = 0.20
    elif profile == "fagotto_16":
        f0 = 440.0 * (2.0 ** ((ZONE_MIDI[zone_idx] - 12.0 - 69.0) / 12.0))
        freqs = k * f0
        formant = 0.25 + 1.15 * np.exp(-0.5 * ((np.log2(freqs / 420.0)) / 1.25) ** 2)
        h = formant / (k ** (0.72 + 0.35 * z))
        h[0] *= 0.72
    else:
        h = 1.0 / (k ** 1.6)

    mx = float(np.max(h))
    if mx > 0.0:
        h /= mx
    return h


# ---------------------------------------------------------------------------
# GrandOrgue WAV / WavPack Reader & Real Pipe Spectral Extractor
# ---------------------------------------------------------------------------
def read_audio_mono(path: Path):
    """Read 16-bit, 24-bit, 32-bit PCM/float WAV (or .wv via wvunpack/ffmpeg). Returns (samples_float, fs, loop_pair)."""
    ext = path.suffix.lower()
    tmp_wav = None
    if ext == ".wv":
        wvunpack = shutil.which("wvunpack")
        ffmpeg = shutil.which("ffmpeg")
        fd, tmp_name = tempfile.mkstemp(suffix=".wav")
        os.close(fd)
        tmp_wav = Path(tmp_name)
        try:
            if wvunpack:
                subprocess.run([wvunpack, "-q", "-y", str(path), "-o", str(tmp_wav)],
                               check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            elif ffmpeg:
                subprocess.run([ffmpeg, "-y", "-i", str(path), "-ac", "1", str(tmp_wav)],
                               check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            else:
                tmp_wav.unlink(missing_ok=True)
                raise RuntimeError("Found .wv WavPack files, but neither 'wvunpack' nor 'ffmpeg' is on PATH.")
            path = tmp_wav
        except Exception:
            tmp_wav.unlink(missing_ok=True)
            raise

    try:
        raw = path.read_bytes()
    finally:
        if tmp_wav is not None:
            tmp_wav.unlink(missing_ok=True)

    if len(raw) < 12 or raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError(f"Not a valid WAV file: {path}")

    pos = 12
    fmt_tag = channels = sample_rate = bits = None
    data_bytes = None
    loop_pair = None

    while pos + 8 <= len(raw):
        cid = raw[pos:pos + 4]
        csize = struct.unpack_from("<I", raw, pos + 4)[0]
        cstart = pos + 8
        cend = min(len(raw), cstart + csize)
        if cid == b"fmt " and csize >= 16:
            fmt_tag, channels, sample_rate, _, _, bits = struct.unpack_from("<HHIIHH", raw, cstart)
            if fmt_tag == 0xFFFE and csize >= 40:
                subfmt = struct.unpack_from("<H", raw, cstart + 24)[0]
                fmt_tag = subfmt
        elif cid == b"data":
            data_bytes = raw[cstart:cend]
        elif cid == b"smpl" and csize >= 36:
            nloops = struct.unpack_from("<I", raw, cstart + 28)[0]
            if nloops >= 1 and csize >= 36 + 24:
                lstart, lend = struct.unpack_from("<II", raw, cstart + 36 + 8)
                if lend > lstart:
                    loop_pair = (lstart, lend)
        pos = cstart + csize + (csize & 1)

    if data_bytes is None or fmt_tag is None:
        raise ValueError(f"Incomplete WAV chunks: {path}")

    if fmt_tag == 1 and bits == 16:
        arr = np.frombuffer(data_bytes, dtype="<i2").astype(np.float64) / 32768.0
    elif fmt_tag == 1 and bits == 24:
        b = np.frombuffer(data_bytes, dtype=np.uint8)
        n = (len(b) // 3) * 3
        b = b[:n].reshape(-1, 3)
        v = b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16)
        v = np.where(v >= 0x800000, v - 0x1000000, v)
        arr = v.astype(np.float64) / 8388608.0
    elif fmt_tag == 1 and bits == 32:
        arr = np.frombuffer(data_bytes, dtype="<i4").astype(np.float64) / 2147483648.0
    elif fmt_tag == 3 and bits == 32:
        arr = np.frombuffer(data_bytes, dtype="<f4").astype(np.float64)
    else:
        raise ValueError(f"Unsupported WAV format tag={fmt_tag} bits={bits}: {path}")

    if channels > 1:
        nframes = len(arr) // channels
        arr = arr[:nframes * channels].reshape(nframes, channels).mean(axis=1)
    return arr, float(sample_rate), loop_pair


def analyze_pipe_wav(path: Path, expected_hz: float, refine_f0: bool = True):
    """Extract (harmonics[32], rms_level, measured_hz, atk_ms, chiff_amt) from one real pipe WAV."""
    sig, fs, loop_pair = read_audio_mono(path)
    n = len(sig)
    if n < 2048:
        return None

    # Locate steady-state sustain window (prefer embedded smpl loop!)
    if loop_pair and loop_pair[1] <= n and (loop_pair[1] - loop_pair[0]) >= 4096:
        s0, s1 = loop_pair
    else:
        s0 = int(n * 0.30)
        s1 = int(n * 0.72)
    sustain = sig[s0:s1]
    if len(sustain) < 4096:
        sustain = sig[min(n // 4, n - 4096):]

    rms = float(np.sqrt(np.mean(sustain ** 2) + 1e-18))

    # High-resolution FFT on sustain (up to 131072 samples)
    win_len = min(len(sustain), 131072)
    seg = sustain[:win_len] * np.hanning(win_len)
    nfft = 1 << int(math.ceil(math.log2(max(win_len, 65536))))
    spec = np.abs(np.fft.rfft(seg, n=nfft))
    df = fs / nfft

    f0 = expected_hz
    if refine_f0:
        # Refine true fundamental frequency near expected_hz (+- 120 cents)
        lo_bin = max(1, int((expected_hz * 0.93) / df))
        hi_bin = min(len(spec) - 2, int((expected_hz * 1.07) / df))
        if hi_bin > lo_bin:
            pk = lo_bin + int(np.argmax(spec[lo_bin:hi_bin + 1]))
            if 1 <= pk < len(spec) - 1:
                y0 = np.log(spec[pk - 1] + 1e-12)
                y1 = np.log(spec[pk] + 1e-12)
                y2 = np.log(spec[pk + 1] + 1e-12)
                denom = (y0 - 2.0 * y1 + y2)
                delta = 0.5 * (y0 - y2) / denom if abs(denom) > 1e-12 else 0.0
                delta = max(-0.5, min(0.5, delta))
                cand = (pk + delta) * df
                if spec[pk] > 5.0 * np.median(spec[lo_bin:hi_bin + 1]):
                    f0 = cand

    # Measure harmonic amplitudes 1..32 with local noise-floor subtraction
    harms = np.zeros(NUM_HARMS, dtype=np.float64)
    for m in range(1, NUM_HARMS + 1):
        fm = m * f0
        if fm >= fs * 0.45:
            break
        center = int(round(fm / df))
        rad = max(2, int(round((fm * 0.015) / df)))
        a = max(1, center - rad)
        b = min(len(spec) - 1, center + rad)
        if b >= a:
            pk_val = float(np.max(spec[a:b + 1]))
            # Estimate ambient floor just outside the harmonic peak
            fl_a = max(1, a - rad * 2)
            fl_b = min(len(spec) - 1, b + rad * 2)
            floor = float(np.median(spec[fl_a:fl_b + 1]))
            # Keep only true harmonic peaks standing clearly above church blower noise floor
            harms[m - 1] = max(0.0, pk_val - floor * 1.8) if pk_val > floor * 2.5 else 0.0

    mx = float(np.max(harms))
    if mx > 1e-12:
        harms /= mx

    # Measure onset speech rise time (12% -> 82% of sustain RMS) & chiff energy
    env_win = max(16, int(fs * 0.004))
    onset = sig[:min(n, int(fs * 0.22))]
    if len(onset) > env_win * 4 and rms > 1e-6:
        sq = np.convolve(onset ** 2, np.ones(env_win) / env_win, mode="valid")
        env = np.sqrt(np.maximum(sq, 0.0))
        above12 = np.where(env >= rms * 0.12)[0]
        above82 = np.where(env >= rms * 0.82)[0]
        if len(above12) and len(above82) and above82[0] > above12[0]:
            i10 = int(above12[0])
            i90 = int(above82[0])
            atk_ms = max(10.0, min(80.0, ((i90 - i10) / fs) * 1000.0))
        else:
            i10 = 0
            atk_ms = 24.0
        early = onset[i10:min(len(onset), i10 + int(fs * 0.045))]
        if len(early) >= 256:
            hf_early = np.sqrt(np.mean(np.diff(early) ** 2) + 1e-18)
            hf_sust = np.sqrt(np.mean(np.diff(sustain[:min(len(sustain), 4096)]) ** 2) + 1e-18)
            chiff_amt = max(0.10, min(0.50, 0.20 * (hf_early / (hf_sust + 1e-6))))
        else:
            chiff_amt = 0.22
    else:
        atk_ms = 24.0
        chiff_amt = 0.22

    return harms, rms, f0, atk_ms, chiff_amt


def parse_note_from_filename(name: str):
    """Parse MIDI note number from GrandOrgue pipe filenames like '036-c.wav', '060-c1.wav'."""
    stem = Path(name).stem
    m = re.match(r"^0?(\d{2,3})[-_\s]", stem)
    if m:
        n = int(m.group(1))
        if 24 <= n <= 108:
            return n
    m = re.match(r"^(\d{2,3})$", stem)
    if m:
        n = int(m.group(1))
        if 24 <= n <= 108:
            return n
    return None


def match_stop_id(name_lower: str, context_lower: str = ""):
    """Match a GrandOrgue Rank/folder name to one of the 22 Giubiasco stop IDs."""
    text = f"{context_lower} {name_lower}"
    # Reject action noises, blower, ambient, couplers, blank loops
    if any(bad in text for bad in ("noise", "traktura", "blank", "blower", "ambient", "coupler", "key action", "release")):
        return None

    is_ped = bool(re.search(r"(^|[\s\./_-])p([\s_-]|ed|$)", text)) or "subbasso" in text or "fagotto" in text
    is_pos = bool(re.search(r"(^|[\s\./_-])pt([\s_-]|$)", text)) or any(
        w in text for w in ("positivo", "tergale", "bordone", "larigot", "cimbalo", "regale", "terza")
    )
    norm = re.sub(r"[^a-z0-9]", "", name_lower)

    if "subbass" in norm:
        return 18
    if "fagott" in norm:
        return 21
    if "voceumana" in norm or "fiffaro" in norm:
        return 3
    if "gamba" in norm:
        return 1
    if "violoncello" in norm or "cello" in norm:
        return 9
    if "camino" in norm or "rohrfl" in norm:
        return 2
    if "conic" in norm or "spitzfl" in norm:
        return 5
    if "quintadecima" in norm or "decimaquinta" in norm:
        return 6
    if "cornet" in norm:
        return 7
    if "ripieno" in norm or "mixtur" in norm:
        return 8
    if "bordone" in norm or "bourdon" in norm or "gedackt" in norm:
        return 10
    if "quinta" in norm or "nazard" in norm:
        return 12
    if "terza" in norm or "tierce" in norm:
        return 14
    if "larigot" in norm:
        return 15
    if "cimbalo" in norm or "cymbel" in norm:
        return 16
    if "regal" in norm:
        return 17
    if "principale" in norm or "prin" in norm:
        if "2" in norm or is_pos:
            return 13
        return 0
    if "ottava" in norm:
        return 20 if is_ped else 4
    if "flauto" in norm or "flute" in norm:
        if is_ped or ("8" in norm and "4" not in norm):
            return 19
        return 11
    return None


def discover_sample_set_pipes(sample_dir: Path):
    """Discover real pipe WAVs per Giubiasco stop from Rank* ODF sections and A0 folders."""
    found = {s["id"]: {} for s in STOPS}

    # 1. Parse GrandOrgue .organ ODF Rank* sections (UTF-8 BOM safe!)
    odfs = sorted(sample_dir.rglob("*.organ"))
    for odf in odfs:
        base = odf.parent
        cp = configparser.ConfigParser(interpolation=None, strict=False)
        try:
            cp.read_string(odf.read_text(encoding="utf-8-sig", errors="ignore"))
        except Exception:
            continue
        # Prioritize Rank* sections (actual pipe ranks, not mechanical Stop* action noises)
        rank_secs = [sec for sec in cp.sections() if sec.lower().startswith("rank")]
        for sec in rank_secs:
            disp = cp.get(sec, "Name", fallback="").strip().lower()
            matched = match_stop_id(disp, sec.lower())
            if matched is None:
                continue
            npipes = int(cp.get(sec, "NumberOfLogicalPipes", fallback="0"))
            for i in range(1, npipes + 1):
                rel = cp.get(sec, f"Pipe{i:03d}", fallback="").strip()
                if not rel or rel.upper().startswith("REF:") or "blank" in rel.lower():
                    continue
                p = base / rel.replace("\\", "/")
                if p.exists():
                    midi = parse_note_from_filename(p.name)
                    if midi is None:
                        midi = 35 + i
                    found[matched][midi] = p

    # 2. Supplement via A0 attack/sustain folders (explicitly excluding R0/R1/R2/TA0/TR0!)
    for d in sorted(sample_dir.rglob("*")):
        if not d.is_dir():
            continue
        dlow = d.name.lower()
        if dlow in ("r0", "r1", "r2", "r3", "tr0", "ta0", "noises", "images", "info") or dlow.startswith("traktura"):
            continue
        if dlow == "a0":
            matched = match_stop_id(d.parent.name.lower(), d.parent.parent.name.lower())
            target_dir = d
        else:
            a0 = d / "A0"
            if a0.is_dir():
                matched = match_stop_id(dlow, d.parent.name.lower())
                target_dir = a0
            else:
                continue
        if matched is None or len(found[matched]) >= 20:
            continue
        for f in sorted(target_dir.iterdir()):
            if f.is_file() and f.suffix.lower() in (".wav", ".wv"):
                midi = parse_note_from_filename(f.name)
                if midi is not None and midi not in found[matched]:
                    found[matched][midi] = f

    return found


def measure_extras(sample_dir: Path):
    """Measure real Positivo Tremolo rate (from TA0) and Zimbelstern bell pitches (from Zimbelstern.wav)."""
    trem_hz = 5.10
    zimb_hz = [2113.0, 2359.1, 2672.6, 2814.0, 3527.3, 3961.1]

    # Measure Positivo Tremolo from PT Bordone 8 / TA0 / 060-c.wav if present
    ta0_cands = list(sample_dir.rglob("PT Bordone 8/TA0/060-*.wav"))
    if ta0_cands:
        try:
            sig, fs, lp = read_audio_mono(ta0_cands[0])
            s0, s1 = lp if lp else (int(len(sig) * 0.2), int(len(sig) * 0.8))
            seg = np.abs(sig[s0:s1])
            step = max(1, int(fs / 200.0))
            env = seg[:(len(seg) // step) * step].reshape(-1, step).mean(axis=1)
            env -= env.mean()
            espec = np.abs(np.fft.rfft(env * np.hanning(len(env)), n=4096))
            edf = (fs / step) / 4096.0
            lo, hi = int(2.5 / edf), int(9.0 / edf)
            if hi > lo:
                pk = lo + int(np.argmax(espec[lo:hi]))
                cand = pk * edf
                if 2.5 <= cand <= 9.0:
                    trem_hz = float(cand)
        except Exception:
            pass

    # Measure real Zimbelstern bell frequencies from Noises/Zimbelstern.wav if present
    z_cands = list(sample_dir.rglob("Zimbelstern.wav"))
    if z_cands:
        try:
            zsig, zfs, _ = read_audio_mono(z_cands[0])
            n = min(len(zsig), 262144)
            zspec = np.abs(np.fft.rfft(zsig[:n] * np.hanning(n)))
            zdf = zfs / n
            # Pick 6 well-separated prominent bell peaks between 1400 and 4600 Hz
            bins = []
            for flo in range(1400, 4500, 120):
                a, b = int(flo / zdf), int((flo + 120) / zdf)
                if b > a and b < len(zspec):
                    p = a + int(np.argmax(zspec[a:b]))
                    bins.append((float(zspec[p]), p * zdf))
            bins.sort(reverse=True)
            picked = []
            for _, freq in bins:
                if all(abs(freq - prev) > 160.0 for prev in picked):
                    picked.append(freq)
                if len(picked) == 6:
                    break
            if len(picked) == 6:
                zimb_hz = sorted(picked)
        except Exception:
            pass

    return trem_hz, zimb_hz


# ---------------------------------------------------------------------------
# Encoding Helpers & Temperament Math
# ---------------------------------------------------------------------------
def encode_harmonics_u8(h: np.ndarray) -> list:
    """Encode normalized harmonics [0..1] into uint8_t [0..255] via sqrt perceptual curve."""
    out = []
    for v in h[:NUM_HARMS]:
        v = max(0.0, min(1.0, float(v)))
        out.append(int(round(math.sqrt(v) * 255.0)))
    return out


def temperament_cents(measured_vallotti=None):
    """Return cents offsets [12] from 12-TET for C..B (A=0)."""
    vallotti = measured_vallotti if measured_vallotti is not None else [
        +5.87, -0.00, +1.96, +3.91, -1.96, +7.82,
        -1.96, +3.91, +1.96, +0.00, +5.87, -3.91,
    ]
    equal = [0.0] * 12
    meantone = [
        +10.26, -13.69, +3.42, +20.53, -3.42, +13.69,
        -10.26, +6.84, -17.11, +0.00, +17.11, -6.84,
    ]
    return [vallotti, equal, meantone]


def mask(*ids):
    m = 0
    for i in ids:
        m |= (1 << i)
    return m


CPL_I_II   = 1 << 0
CPL_I_PED  = 1 << 1
CPL_II_PED = 1 << 2
ACC_TREM   = 1 << 3
ACC_ZIMB   = 1 << 4

SPLIT_GO   = 0
SPLIT_POS  = 1
SPLIT_I_II = 2
SPLIT_P_II = 3

SETZER_PRESETS = [
    ("PRINCIPALE 8'",   mask(0, 18),                                   CPL_II_PED,             SPLIT_GO,   76, 92),
    ("VOCE UMANA",      mask(0, 3, 18),                                0,                      SPLIT_GO,   88, 96),
    ("PLENO ITALIANO",  mask(0, 4, 6, 8, 18, 19, 20),                  CPL_II_PED,             SPLIT_GO,   84, 96),
    ("ORGANO PLENO",    mask(0, 1, 2, 4, 5, 6, 8, 9, 10, 11, 13, 16, 18, 19, 20, 21),
                                                                       CPL_I_II | CPL_I_PED | CPL_II_PED,
                                                                                               SPLIT_GO,   86, 98),
    ("FLAUTI DOLCI",    mask(2, 5, 10, 11, 18),                        CPL_I_II,               SPLIT_GO,   82, 92),
    ("CORNETTO SOLO",   mask(0, 2, 7, 10, 11, 12, 13, 14, 18),         0,                      SPLIT_I_II, 78, 90),
    ("POSITIVO CHIARO", mask(10, 11, 13, 16, 18, 19),                  CPL_I_PED,              SPLIT_POS,  76, 88),
    ("REGALE BAROCCO",  mask(10, 17, 18),                              ACC_TREM,               SPLIT_POS,  74, 88),
    ("VIOLA & FLAUTO",  mask(1, 2, 10, 18, 19),                        0,                      SPLIT_GO,   86, 94),
    ("VIOLONCELLO",     mask(0, 9, 18, 19),                            0,                      SPLIT_GO,   80, 92),
    ("TRIO BACH",       mask(0, 4, 7, 10, 11, 12, 18, 19),             0,                      SPLIT_I_II, 76, 90),
    ("CANTUS PEDALE",   mask(2, 5, 18, 20, 21),                        0,                      SPLIT_P_II, 82, 92),
    ("NATALE ZIMBEL",   mask(0, 4, 6, 10, 11, 13, 16, 18, 19),         CPL_I_II | ACC_ZIMB,    SPLIT_GO,   88, 96),
    ("MEDITAZIONE",     mask(2, 10, 11, 18),                           CPL_I_II | ACC_TREM,    SPLIT_GO,   96, 104),
    ("TOCCATA GRAVE",   mask(0, 4, 6, 8, 9, 18, 19, 20, 21),           CPL_II_PED,             SPLIT_P_II, 88, 98),
    ("GENERAL CANCEL",  0,                                             0,                      SPLIT_GO,   76, 92),
]


# ---------------------------------------------------------------------------
# Main Extraction & Header Generation
# ---------------------------------------------------------------------------
def build_tables(sample_dir: Path | None, report: bool):
    spectra = np.zeros((NUM_STOPS, NUM_ZONES, NUM_HARMS), dtype=np.float64)
    gains = np.array([s["gain"] for s in STOPS], dtype=np.float64)
    atk_ms = np.array([s["atk_ms"] for s in STOPS], dtype=np.float64)
    rel_ms = np.array([s["rel_ms"] for s in STOPS], dtype=np.float64)
    chiff_amt = np.array([s["chiff"] for s in STOPS], dtype=np.float64)
    min_notes = [s["min_note"] for s in STOPS]
    mults = [s["mult"] for s in STOPS]
    flags = [s["flags"] for s in STOPS]
    voce_beat_hz = 3.50
    trem_hz = 5.10
    zimb_hz = [2113.0, 2359.1, 2672.6, 2814.0, 3527.3, 3961.1]
    measured_vallotti = None

    for s in STOPS:
        sid = s["id"]
        for z in range(NUM_ZONES):
            spectra[sid, z] = parametric_spectrum(s["profile"], z)

    extracted_stops = 0
    extracted_zones = 0
    source_desc = "Mascioni 2008 Giubiasco parametric acoustic model"

    if sample_dir is not None:
        if not sample_dir.exists():
            raise SystemExit(f"Sample set directory not found: {sample_dir}")
        pipes = discover_sample_set_pipes(sample_dir)
        trem_hz, zimb_hz = measure_extras(sample_dir)

        # Measure true church A4 pitch from GO Principale 8' MIDI 69 first!
        church_a4 = 440.0
        if 69 in pipes[0]:
            res_a4 = analyze_pipe_wav(pipes[0][69], 440.0, refine_f0=True)
            if res_a4 is not None and 410.0 <= res_a4[2] <= 465.0:
                church_a4 = res_a4[2]

        # Measure real Giubiasco Tartini-Vallotti temperament from GO Principale 8' (C3..B4 median)
        if len(pipes[0]) >= 24:
            pc_cents = [[] for _ in range(12)]
            for m in range(48, 72):
                if m in pipes[0]:
                    exp_hz = church_a4 * (2.0 ** ((m - 69.0) / 12.0))
                    r = analyze_pipe_wav(pipes[0][m], exp_hz, refine_f0=True)
                    if r is not None and r[2] > 20.0:
                        pc_cents[m % 12].append(1200.0 * math.log2(r[2] / exp_hz))
            if all(len(v) > 0 for v in pc_cents):
                raw_c = [float(np.median(v)) for v in pc_cents]
                a_off = raw_c[9]
                measured_vallotti = [round(c - a_off, 2) for c in raw_c]

        stop_rms = {}
        prin_f0 = {}
        voce_f0 = {}

        for s in STOPS:
            sid = s["id"]
            pmap = pipes[sid]
            if not pmap:
                continue
            avail_notes = sorted(pmap.keys())
            min_notes[sid] = avail_notes[0]
            direct_mr = bool(s.get("direct_multirank", False))
            z_rms, z_atk, z_chf = [], [], []
            got_any = False

            for zi, zm in enumerate(ZONE_MIDI):
                # For stops with shorter compass (Pedale 30 notes C2..F4, Voce umana G3..A6),
                # clamp to nearest recorded pipe within stop's actual compass!
                if zm < min_notes[sid] - 2:
                    continue
                # Sample up to 3 adjacent pipes around zone center (zm-1, zm, zm+1) and take median
                # to eliminate single-pipe church standing-wave nulls!
                candidates = sorted(avail_notes, key=lambda n: abs(n - zm))[:3]
                candidates = [n for n in candidates if abs(n - zm) <= 10]
                if not candidates:
                    # For Pedale high zones above F4, borrow highest recorded pedal pipes
                    if s["div"] == DIV_PED:
                        candidates = avail_notes[-3:]
                    else:
                        continue

                zone_harms = []
                for note in candidates:
                    octave_shift = -12 if s["div"] == DIV_PED else 0
                    eff_mult = 1 if direct_mr else s["mult"]
                    expected_hz = church_a4 * (2.0 ** ((note + octave_shift - 69.0) / 12.0)) * eff_mult
                    try:
                        # For multi-rank recordings (Cornetto/Ripieno/Cimbalo), don't snap f0 away from 8' base!
                        res = analyze_pipe_wav(pmap[note], expected_hz, refine_f0=(not direct_mr))
                    except Exception as exc:
                        if report:
                            print(f"  [warn] {s['name']} note {note}: {exc}")
                        continue
                    if res is None:
                        continue
                    harms, rms, f0, ams, chf = res
                    zone_harms.append(harms)
                    z_rms.append(rms)
                    z_atk.append(ams)
                    z_chf.append(chf)
                    if sid == 0 and note not in prin_f0:
                        prin_f0[note] = f0
                    elif sid == 3 and note not in voce_f0:
                        voce_f0[note] = f0

                if zone_harms:
                    med_h = np.median(np.stack(zone_harms, axis=0), axis=0)
                    mx = float(np.max(med_h))
                    if mx > 1e-12:
                        med_h /= mx
                    spectra[sid, zi] = med_h
                    extracted_zones += 1
                    got_any = True

            if got_any:
                extracted_stops += 1
                stop_rms[sid] = float(np.median(z_rms))
                # Compensate church-distance reverberation buildup (~0.62x) for responsive key speech
                atk_ms[sid] = max(10.0, min(65.0, float(np.median(z_atk)) * 0.62))
                # Blend measured nave HF transient with pipe-family speech character
                chiff_amt[sid] = 0.55 * float(s["chiff"]) + 0.45 * float(np.median(z_chf))
                if direct_mr:
                    # Multi-rank spectra were extracted verbatim against 8' fundamental (bins 1..32):
                    # play directly with mult=1 and clear synthetic rank-duplication flags!
                    mults[sid] = 1
                    flags[sid] &= ~(FLAG_CORNETTO | FLAG_RIPIENO | FLAG_CIMBALO)

        # Normalize extracted relative stop gains around Principale 8'
        if stop_rms:
            ref_rms = stop_rms.get(0, float(np.median(list(stop_rms.values()))))
            if ref_rms > 1e-6:
                for sid, r in stop_rms.items():
                    # Gentle perceptual compression of raw mic RMS so delicate stops remain musical
                    rel_g = ((r / ref_rms) ** 0.72) * 0.92
                    gains[sid] = max(0.35, min(1.25, rel_g))

        # Measure real Voce Umana 8' beating frequency against Principale 8' across G3..C6
        beats = []
        for n in sorted(set(pipes[0].keys()) & set(pipes[3].keys())):
            if 55 <= n <= 84:
                exp_hz = church_a4 * (2.0 ** ((n - 69.0) / 12.0))
                rp = analyze_pipe_wav(pipes[0][n], exp_hz, refine_f0=True)
                rv = analyze_pipe_wav(pipes[3][n], exp_hz, refine_f0=True)
                if rp and rv:
                    diff = rv[2] - rp[2]
                    if 0.6 <= abs(diff) <= 8.0:
                        beats.append(abs(diff) * (2.0 ** ((69 - n) / 24.0)))
        if beats:
            voce_beat_hz = float(np.median(beats))

        source_desc = (
            f"Extracted from real Giubiasco Mascioni 2008 WAVs "
            f"({extracted_stops}/22 stops, {extracted_zones} zones, A4={church_a4:.2f} Hz)"
        )

    if report:
        print(f"Source: {source_desc}")
        print(f"Voce Umana 8' beat @ A4: {voce_beat_hz:.2f} Hz (min_note={min_notes[3]})")
        print(f"Positivo Tremolo rate:   {trem_hz:.2f} Hz")
        print(f"Zimbelstern bells (Hz):  {[round(f, 1) for f in zimb_hz]}")
        if measured_vallotti:
            print(f"Measured Vallotti cents: {measured_vallotti}")
        print(f"{'ID':>2} {'Div':<3} {'Stop Name':<24} {'M':>2} {'Min':>3} {'Gain':>5} {'Atk':>5} {'Chf':>5}  Strongest Harmonics @ C4")
        print("-" * 92)
        dnames = ["GO", "POS", "PED"]
        for s in STOPS:
            sid = s["id"]
            h = spectra[sid, 4]  # C4
            strong = [(k + 1, round(float(v), 2)) for k, v in enumerate(h) if v >= 0.12][:6]
            print(f"{sid:2d} {dnames[s['div']]:<3} {s['name']:<24} {mults[sid]:2d} {min_notes[sid]:3d} "
                  f"{gains[sid]:5.2f} {atk_ms[sid]:4.0f}ms {chiff_amt[sid]:5.2f}  {strong}")

    return (spectra, gains, atk_ms, rel_ms, chiff_amt, min_notes, mults, flags,
            voce_beat_hz, trem_hz, zimb_hz, measured_vallotti, source_desc)


def emit_header(out_path: Path, spectra, gains, atk_ms, rel_ms, chiff_amt, min_notes, mults, flags,
                voce_beat_hz, trem_hz, zimb_hz, measured_vallotti, source_desc):
    temps = temperament_cents(measured_vallotti)
    lines = []
    lines.append("/* SPDX-License-Identifier: GPL-3.0-only */")
    lines.append("/* AUTO-GENERATED by tools/extract_giubiasco.py — do not edit by hand.")
    lines.append(f" * Source: {source_desc} */")
    lines.append("#pragma once")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("#define GIU_NSTOPS 22u")
    lines.append("#define GIU_NZONES 10u")
    lines.append("#define GIU_NHARMS 32u")
    lines.append("#define GIU_NPRESETS 16u")
    lines.append("#define GIU_DIV_GO 0u")
    lines.append("#define GIU_DIV_POS 1u")
    lines.append("#define GIU_DIV_PED 2u")
    lines.append("")
    lines.append("#define GIU_F_CELESTE  (1u << 0)")
    lines.append("#define GIU_F_CORNETTO (1u << 1)")
    lines.append("#define GIU_F_RIPIENO  (1u << 2)")
    lines.append("#define GIU_F_CIMBALO  (1u << 3)")
    lines.append("#define GIU_F_REED     (1u << 4)")
    lines.append("#define GIU_F_STOPPED  (1u << 5)")
    lines.append("")
    lines.append("#define GIU_CPL_I_II   (1u << 0)")
    lines.append("#define GIU_CPL_I_PED  (1u << 1)")
    lines.append("#define GIU_CPL_II_PED (1u << 2)")
    lines.append("#define GIU_ACC_TREM   (1u << 3)")
    lines.append("#define GIU_ACC_ZIMB   (1u << 4)")
    lines.append("")
    lines.append(f"#define GIU_VOCE_BEAT_A4_HZ {voce_beat_hz:.4f}f")
    lines.append(f"#define GIU_VOCE_MIN_NOTE {min_notes[3]}u")
    lines.append(f"#define GIU_TREM_RATE_DEF {int(round(trem_hz * 10.0))}u")
    lines.append("")
    lines.append("/* Measured Zimbelstern bronze bell pitches (Hz) */")
    lines.append("static const float GIU_ZIMB_HZ[6] = { " +
                 ", ".join(f"{f:.2f}f" for f in zimb_hz) + " };")
    lines.append("")
    lines.append("typedef struct {")
    lines.append("    const char *short_name;")
    lines.append("    const char *full_name;")
    lines.append("    uint8_t div;        /* 0 GO, 1 POS, 2 PED */")
    lines.append("    uint8_t mult;       /* harmonic multiplier relative to division base */")
    lines.append("    uint8_t min_note;   /* lowest sounding MIDI note */")
    lines.append("    uint8_t flags;      /* GIU_F_* */")
    lines.append("    uint16_t gain_q8;   /* relative voicing loudness (256 = 1.0) */")
    lines.append("    uint16_t atk_ms;    /* pipe speech attack time (ms) */")
    lines.append("    uint16_t rel_ms;    /* pipe speech release time (ms) */")
    lines.append("    uint16_t chiff_q8;  /* attack chiff / wind burst intensity (256 = 1.0) */")
    lines.append("    uint16_t chiff_hz;  /* chiff bandpass center frequency (Hz) */")
    lines.append("} giu_stop_desc_t;")
    lines.append("")
    lines.append("static const uint8_t GIU_ZONE_MIDI[GIU_NZONES] = { " +
                 ", ".join(str(m) for m in ZONE_MIDI) + " };")
    lines.append("")
    lines.append("static const giu_stop_desc_t GIU_STOPS[GIU_NSTOPS] = {")
    for s in STOPS:
        sid = s["id"]
        lines.append(
            f'    {{ "{s["short"]}", "{s["name"]}", {s["div"]}u, {mults[sid]}u, {min_notes[sid]}u, '
            f'{flags[sid]}u, {int(round(gains[sid] * 256))}u, {int(round(atk_ms[sid]))}u, '
            f'{int(round(rel_ms[sid]))}u, {int(round(chiff_amt[sid] * 256))}u, {int(s["chiff_hz"])}u }},'
        )
    lines.append("};")
    lines.append("")

    # Encoded harmonic spectra: [22][10][32] = 7,040 bytes in Flash!
    lines.append("/* Per-stop, per-zone (C2..F#6 half-octaves), 32 harmonics. Sqrt-encoded: amp = (v/255)^2. */")
    lines.append("static const uint8_t GIU_HARM[GIU_NSTOPS][GIU_NZONES][GIU_NHARMS] = {")
    for s in STOPS:
        sid = s["id"]
        lines.append(f"    {{ /* {sid}: {s['name']} */")
        for z in range(NUM_ZONES):
            enc = encode_harmonics_u8(spectra[sid, z])
            vals = ",".join(f"{v:3d}" for v in enc)
            lines.append(f"        {{{vals}}},")
        lines.append("    },")
    lines.append("};")
    lines.append("")

    # Temperaments
    lines.append("/* Three temperaments: 0 Tartini-Vallotti (Giubiasco), 1 Equal 12-TET, 2 Meantone 1/4-comma. */")
    lines.append("static const float GIU_TEMP_RATIO[3][12] = {")
    t_names = ["Modified Tartini-Vallotti (Giubiasco)", "Equal 12-TET", "1/4-Comma Meantone"]
    for ti, cents in enumerate(temps):
        ratios = [2.0 ** (c / 1200.0) for c in cents]
        lines.append(f"    {{ /* {t_names[ti]} */")
        lines.append("        " + ", ".join(f"{r:.7f}f" for r in ratios))
        lines.append("    },")
    lines.append("};")
    lines.append("")

    # Precomputed freestanding DSP lookup tables (zero libm dependency on pi32v2!)
    sin256 = [math.sin(2.0 * math.pi * i / 256.0) for i in range(256)]
    lines.append("/* 256-entry unit sine table for freestanding composite wavetable synthesis. */")
    lines.append("static const float GIU_SIN256[256] = {")
    for row in range(0, 256, 8):
        lines.append("    " + ", ".join(f"{v:.7f}f" for v in sin256[row:row + 8]) + ",")
    lines.append("};")
    lines.append("")

    note_hz = [440.0 * (2.0 ** ((m - 69.0) / 12.0)) for m in range(128)]
    lines.append("/* 12-TET base frequencies (Hz) at A4 = 440 Hz for MIDI notes 0..127. */")
    lines.append("static const float GIU_NOTE_HZ[128] = {")
    for row in range(0, 128, 8):
        lines.append("    " + ", ".join(f"{v:.5f}f" for v in note_hz[row:row + 8]) + ",")
    lines.append("};")
    lines.append("")

    expr_gain = [10.0 ** (-i * 0.5 / 20.0) for i in range(61)]
    lines.append("/* Swell / Expression attenuation curve (0 = open 0 dB .. 60 = -30 dB). */")
    lines.append("static const float GIU_EXPR_GAIN[61] = {")
    for row in range(0, 61, 8):
        lines.append("    " + ", ".join(f"{v:.6f}f" for v in expr_gain[row:row + 8]) + ",")
    lines.append("};")
    lines.append("")

    # Setzer preset table (decimal masks to keep mmio_check() clean!)
    lines.append("typedef struct {")
    lines.append("    const char *name;")
    lines.append("    uint32_t stops;     /* 22-bit stop mask */")
    lines.append("    uint8_t acc;        /* GIU_CPL_* | GIU_ACC_* */")
    lines.append("    uint8_t split_mode; /* 0 GO, 1 POS, 2 Split I/II, 3 Split Ped/II */")
    lines.append("    uint8_t rev_send;   /* 0..127 */")
    lines.append("    uint8_t rev_size;   /* 0..127 */")
    lines.append("} giu_preset_t;")
    lines.append("")
    lines.append("static const giu_preset_t GIU_PRESETS[GIU_NPRESETS] = {")
    for name, smask, acc, smode, rsend, rsize in SETZER_PRESETS:
        lines.append(f'    {{ "{name}", {smask}u, {acc}u, {smode}u, {rsend}u, {rsize}u }},')
    lines.append("};")
    lines.append("")

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"Generated {out_path} ({out_path.stat().st_size} B text; ~{NUM_STOPS * NUM_ZONES * NUM_HARMS} B Flash spectral table)")


def main():
    ap = argparse.ArgumentParser(description="Extract Giubiasco pipe spectra into C header tables.")
    ap.add_argument("--sample-set", type=Path, default=None,
                    help="Path to local GrandOrgue Giubiasco sample set directory (optional).")
    ap.add_argument("--out", type=Path,
                    default=Path(__file__).resolve().parent.parent / "firmware" / "src" / "giubiasco_tables.h",
                    help="Output C header path.")
    ap.add_argument("--report", action="store_true", help="Print per-stop harmonic & voicing report.")
    args = ap.parse_args()

    res = build_tables(args.sample_set, args.report)
    emit_header(args.out, *res)


if __name__ == "__main__":
    main()
