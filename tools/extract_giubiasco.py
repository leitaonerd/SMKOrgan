#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""SMKOrgan — Giubiasco (Mascioni 2008) Spectral & Wavetable Table Generator.

Generates `firmware/src/giubiasco_tables.h` containing:
  - Complete 22-stop Mascioni 2008 (Chiesa Santa Maria Assunta, Giubiasco) stop
    disposition across Grande Organo (II), Positivo Tergale (I), and Pedale (P)
  - 10 half-octave pitch zones per stop (C2..F#6) x 32 harmonic amplitudes
    (uint8_t log-encoded, ~7 KB total in Flash!)
  - Per-stop voicing gain, pipe speech attack/release rates, chiff brightness &
    intensity, celeste beat frequency (Voce Umana 8'), and compass limits
  - Exact Italian Ripieno 4 file / Cimbalo 2 file / Cornetto 2-2/3' rank rules
  - Temperament tables (Modified Tartini-Vallotti, Equal 12-TET, 1/4-Comma Meantone)
  - 16 curated Setzer combination registrations

Usage:
  # Generate using built-in Mascioni 2008 acoustic baseline:
  python tools/extract_giubiasco.py

  # Extract real pipe spectra, voicing levels, chiff & Voce Umana beating from
  # your local GrandOrgue Giubiasco sample set directory:
  python tools/extract_giubiasco.py --sample-set "C:/Path/To/Giubiasco" --report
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
# Constants shared with firmware/src/eng_pipe_organ.c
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
FLAG_CORNETTO = 1 << 1   # Multi-rank solo cornet (2-2/3' + 1-3/5' from c1)
FLAG_RIPIENO = 1 << 2    # 4-rank Italian Ripieno with breakbacks
FLAG_CIMBALO = 1 << 3    # 2-rank Italian Cimbalo with breakbacks
FLAG_REED = 1 << 4       # Reed stop (brighter nasal speech, faster onset)
FLAG_STOPPED = 1 << 5    # Stopped wooden flute (odd-harmonic rich)

# Complete Giubiasco (Mascioni 2008) 22-stop specification.
# mult_num / mult_den is frequency multiplier relative to division base:
#   Manuals (GO, POS): base = 8' (1x = 8', 2x = 4', 3x = 2-2/3', 4x = 2', 5x = 1-3/5', 6x = 1-1/3')
#   Pedale:            base = 16' (1x = 16', 2x = 8', 4x = 4')
STOPS = [
    # ---- II. Grande Organo (0..9) ----
    dict(id=0,  div=DIV_GO,  short="PRIN 8'",  name="Principale 8'",         foot="8'",   mult=1, min_note=36,
         flags=FLAG_NONE,     gain=0.92, atk_ms=28, rel_ms=72, chiff=0.22, chiff_hz=1850,
         profile="principal_8", odf_keys=["principale8", "principale 8", "prin8"]),
    dict(id=1,  div=DIV_GO,  short="GAMB 8'",  name="Viola da Gamba 8'",     foot="8'",   mult=1, min_note=36,
         flags=FLAG_NONE,     gain=0.68, atk_ms=42, rel_ms=78, chiff=0.14, chiff_hz=2600,
         profile="gamba_8",     odf_keys=["viola da gamba", "gamba", "violadagamba"]),
    dict(id=2,  div=DIV_GO,  short="FL.C 8'",  name="Flauto a camino 8'",    foot="8'",   mult=1, min_note=36,
         flags=FLAG_STOPPED,  gain=0.76, atk_ms=26, rel_ms=68, chiff=0.34, chiff_hz=1300,
         profile="rohrflote_8", odf_keys=["flauto a camino", "camino", "rohrfl"]),
    dict(id=3,  div=DIV_GO,  short="VOCE 8'",  name="Voce umana 8'",         foot="8'",   mult=1, min_note=57,
         flags=FLAG_CELESTE,  gain=0.74, atk_ms=32, rel_ms=76, chiff=0.16, chiff_hz=1750,
         profile="voce_umana",  odf_keys=["voce umana", "voceumana", "fiffaro"]),
    dict(id=4,  div=DIV_GO,  short="OTTA 4'",  name="Ottava 4'",             foot="4'",   mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.80, atk_ms=20, rel_ms=60, chiff=0.20, chiff_hz=2400,
         profile="ottava_4",    odf_keys=["ottava4", "ottava 4"]),
    dict(id=5,  div=DIV_GO,  short="FL.4 4'",  name="Flauto conico 4'",      foot="4'",   mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.66, atk_ms=22, rel_ms=62, chiff=0.30, chiff_hz=1900,
         profile="spitzflote_4", odf_keys=["flauto conico", "conico", "spitzfl"]),
    dict(id=6,  div=DIV_GO,  short="XV   2'",  name="Quintadecima 2'",       foot="2'",   mult=4, min_note=36,
         flags=FLAG_NONE,     gain=0.62, atk_ms=15, rel_ms=52, chiff=0.18, chiff_hz=3100,
         profile="principal_2", odf_keys=["quintadecima", "decimaquinta", "xv"]),
    dict(id=7,  div=DIV_GO,  short="CORN 2/3", name="Cornetto 2-2/3'",       foot="2-2/3'", mult=3, min_note=60,
         flags=FLAG_CORNETTO, gain=0.64, atk_ms=18, rel_ms=56, chiff=0.22, chiff_hz=2300,
         profile="cornetto",    odf_keys=["cornetto", "cornet"]),
    dict(id=8,  div=DIV_GO,  short="RIPI 4f",  name="Ripieno 4 file 1-1/3'", foot="1⅓'",  mult=6, min_note=36,
         flags=FLAG_RIPIENO,  gain=0.72, atk_ms=14, rel_ms=50, chiff=0.16, chiff_hz=3600,
         profile="ripieno",     odf_keys=["ripieno", "mixtur", "plein"]),
    dict(id=9,  div=DIV_GO,  short="VCEL 8'",  name="Violoncello 8'",        foot="8'",   mult=1, min_note=36,
         flags=FLAG_REED,     gain=0.84, atk_ms=18, rel_ms=64, chiff=0.14, chiff_hz=1600,
         profile="violoncello", odf_keys=["violoncello", "cello"]),

    # ---- I. Positivo Tergale (10..17) ----
    dict(id=10, div=DIV_POS, short="BORD 8'",  name="Bordone 8'",            foot="8'",   mult=1, min_note=36,
         flags=FLAG_STOPPED,  gain=0.80, atk_ms=28, rel_ms=68, chiff=0.40, chiff_hz=1150,
         profile="bordone_8",   odf_keys=["bordone", "bourdon", "gedackt"]),
    dict(id=11, div=DIV_POS, short="FLAU 4'",  name="Flauto 4'",             foot="4'",   mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.72, atk_ms=22, rel_ms=60, chiff=0.35, chiff_hz=1700,
         profile="flauto_4",    odf_keys=["flauto4", "flauto 4", "flauto_4"]),
    dict(id=12, div=DIV_POS, short="QUIN 2/3", name="Quinta 2-2/3'",         foot="2-2/3'", mult=3, min_note=36,
         flags=FLAG_NONE,     gain=0.52, atk_ms=18, rel_ms=56, chiff=0.28, chiff_hz=2100,
         profile="mutation_fl", odf_keys=["quinta", "nasardo", "nazard"]),
    dict(id=13, div=DIV_POS, short="PR.2 2'",  name="Principale 2'",         foot="2'",   mult=4, min_note=36,
         flags=FLAG_NONE,     gain=0.64, atk_ms=15, rel_ms=52, chiff=0.22, chiff_hz=3000,
         profile="principal_2", odf_keys=["principale2", "principale 2", "prin2"]),
    dict(id=14, div=DIV_POS, short="TERZ 3/5", name="Terza 1-3/5'",          foot="1-3/5'", mult=5, min_note=36,
         flags=FLAG_NONE,     gain=0.46, atk_ms=16, rel_ms=52, chiff=0.24, chiff_hz=2600,
         profile="mutation_fl", odf_keys=["terza", "tierce"]),
    dict(id=15, div=DIV_POS, short="LARI 1/3", name="Larigot 1-1/3'",        foot="1-1/3'", mult=6, min_note=36,
         flags=FLAG_NONE,     gain=0.44, atk_ms=14, rel_ms=50, chiff=0.22, chiff_hz=3200,
         profile="mutation_fl", odf_keys=["larigot"]),
    dict(id=16, div=DIV_POS, short="CIMB 2f",  name="Cimbalo 2 file 1'",     foot="1'",   mult=8, min_note=36,
         flags=FLAG_CIMBALO,  gain=0.58, atk_ms=12, rel_ms=46, chiff=0.18, chiff_hz=3900,
         profile="cimbalo",     odf_keys=["cimbalo", "cymbel", "zimbel"]),
    dict(id=17, div=DIV_POS, short="REGA 8'",  name="Regale 8'",             foot="8'",   mult=1, min_note=36,
         flags=FLAG_REED,     gain=0.76, atk_ms=11, rel_ms=44, chiff=0.15, chiff_hz=2100,
         profile="regale_8",    odf_keys=["regale", "regal"]),

    # ---- Pedale (18..21; base pitch = 16') ----
    dict(id=18, div=DIV_PED, short="SUBB 16",  name="Subbasso 16'",          foot="16'",  mult=1, min_note=36,
         flags=FLAG_STOPPED,  gain=1.00, atk_ms=52, rel_ms=110, chiff=0.26, chiff_hz=520,
         profile="subbasso_16", odf_keys=["subbasso", "subbass"]),
    dict(id=19, div=DIV_PED, short="FL.P 8'",  name="Flauto 8'",             foot="8'",   mult=2, min_note=36,
         flags=FLAG_NONE,     gain=0.80, atk_ms=34, rel_ms=82, chiff=0.24, chiff_hz=1100,
         profile="flauto_ped8", odf_keys=["pedflauto", "flauto8", "flauto 8", "flautoped"]),
    dict(id=20, div=DIV_PED, short="OT.P 4'",  name="Ottava 4'",             foot="4'",   mult=4, min_note=36,
         flags=FLAG_NONE,     gain=0.70, atk_ms=22, rel_ms=66, chiff=0.18, chiff_hz=2100,
         profile="ottava_4",    odf_keys=["pedottava", "ottavaped", "choralbass"]),
    dict(id=21, div=DIV_PED, short="CFAG 16",  name="Contro Fagotto 16'",    foot="16'",  mult=1, min_note=36,
         flags=FLAG_REED,     gain=0.96, atk_ms=32, rel_ms=92, chiff=0.16, chiff_hz=950,
         profile="fagotto_16",  odf_keys=["fagotto", "controfagotto", "contro fagotto", "posaune"]),
]


# ---------------------------------------------------------------------------
# Acoustic Mascioni 2008 Parametric Pipe Spectral Models (Fallback Baseline)
# ---------------------------------------------------------------------------
def parametric_spectrum(profile: str, zone_idx: int) -> np.ndarray:
    """Return 32 harmonic amplitudes [0..1] for an authentic Mascioni pipe family at zone_idx (0=C2..9=F#6)."""
    z = zone_idx / float(NUM_ZONES - 1)  # 0.0 (bass) .. 1.0 (treble)
    h = np.zeros(NUM_HARMS, dtype=np.float64)
    k = np.arange(1, NUM_HARMS + 1, dtype=np.float64)

    if profile == "principal_8":
        # Warm, cantabile Italian Principale: rich 1-4, singing upper brilliance softening in treble
        roll = 1.45 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 1.18 - 0.20 * z
        h[2] *= 0.92 - 0.15 * z
        h[3] *= 0.80 - 0.18 * z
        h[4] *= 0.58
        h[5] *= 0.45
    elif profile == "voce_umana":
        # Slightly softer, velvety Italian principal rank tuned sharp for gentle celeste undulation
        roll = 1.65 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 0.98
        h[2] *= 0.72
        h[3] *= 0.52
    elif profile == "ottava_4":
        # Crisp bright Italian 4' principal
        roll = 1.38 + 0.90 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 1.12 - 0.18 * z
        h[2] *= 0.90 - 0.15 * z
        h[3] *= 0.72
    elif profile == "principal_2":
        # Sparkling 2' Quintadecima / Principale 2'
        roll = 1.45 + 0.95 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] *= 0.92
        h[2] *= 0.65
    elif profile == "gamba_8":
        # Narrow-scale Viola da Gamba: weaker fundamental in bass, prominent 2nd-7th string partials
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
        # Flauto a camino (chimney flute): fundamental + chimney resonance at 3rd & 5th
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
        # Flauto conico 4' (tapered conical flute): silky fundamental + clear 2nd/3rd
        roll = 1.78 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.48 - 0.12 * z
        h[2] = 0.26 - 0.08 * z
        h[3] = 0.12
    elif profile == "bordone_8":
        # Stopped wooden Gedackt/Bordone: strong fundamental, suppressed evens, woody 3rd & 5th
        roll = 2.15 + 0.70 * z
        h = 1.0 / (k ** roll)
        h[1::2] *= 0.14  # suppress even harmonics
        h[0] = 1.00
        h[2] = 0.34 - 0.10 * z
        h[4] = 0.11 - 0.04 * z
    elif profile == "flauto_4":
        # Open/semi-covered Positivo Flauto 4'
        roll = 1.92 + 0.80 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.32 - 0.08 * z
        h[2] = 0.22 - 0.08 * z
    elif profile == "mutation_fl":
        # Soft flute mutations (Quinta 2-2/3', Terza 1-3/5', Larigot 1-1/3') — fuse cleanly!
        roll = 2.25 + 0.75 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.20
        h[2] = 0.10
    elif profile == "cornetto":
        # Solo Cornetto (wide-scale flute timbre)
        roll = 1.95 + 0.70 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.34
        h[2] = 0.16
    elif profile in ("ripieno", "cimbalo"):
        # Principal mixture pipes (pure crisp silvery upper principal ranks)
        roll = 1.55 + 0.85 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.62
        h[2] = 0.34
    elif profile == "violoncello":
        # Mascioni Violoncello 8' (rich singing solo reed/string hybrid with warm formant ~700 Hz)
        f0 = 440.0 * (2.0 ** ((ZONE_MIDI[zone_idx] - 69.0) / 12.0))
        freqs = k * f0
        formant = 0.35 + 0.95 * np.exp(-0.5 * ((np.log2(freqs / 680.0)) / 1.15) ** 2)
        h = formant / (k ** (0.88 + 0.45 * z))
        h[0] *= 0.85
    elif profile == "regale_8":
        # Baroque Regale 8': short resonator reed — weak fundamental, strong nasal formant ~1350 Hz!
        f0 = 440.0 * (2.0 ** ((ZONE_MIDI[zone_idx] - 69.0) / 12.0))
        freqs = k * f0
        formant = 0.18 + 1.10 * np.exp(-0.5 * ((np.log2(freqs / 1350.0)) / 0.95) ** 2)
        h = formant / (k ** (0.62 + 0.38 * z))
        h[0] *= 0.32 + 0.25 * z
    elif profile == "subbasso_16":
        # Deep weighty wooden Subbasso 16' (fundamental + gentle woody 3rd, very clean bottom)
        roll = 2.40 + 0.50 * z
        h = 1.0 / (k ** roll)
        h[1::2] *= 0.12
        h[0] = 1.00
        h[2] = 0.28 - 0.08 * z
        h[4] = 0.07
    elif profile == "flauto_ped8":
        # Pedal Flauto 8': solid warm open pedal flute
        roll = 1.90 + 0.70 * z
        h = 1.0 / (k ** roll)
        h[0] = 1.00
        h[1] = 0.36
        h[2] = 0.20
    elif profile == "fagotto_16":
        # Contro Fagotto 16': majestic dark Baroque pedal reed with formant around 320-650 Hz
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


def analyze_pipe_wav(path: Path, expected_hz: float):
    """Extract (harmonics[32], rms_level, measured_hz, atk_ms, chiff_amt) from one real pipe WAV."""
    sig, fs, loop_pair = read_audio_mono(path)
    n = len(sig)
    if n < 2048:
        return None

    # Locate steady-state sustain window
    if loop_pair and loop_pair[1] <= n and (loop_pair[1] - loop_pair[0]) >= 4096:
        s0, s1 = loop_pair
    else:
        s0 = int(n * 0.30)
        s1 = int(n * 0.72)
    sustain = sig[s0:s1]
    if len(sustain) < 4096:
        sustain = sig[min(n // 4, n - 4096):]

    rms = float(np.sqrt(np.mean(sustain ** 2) + 1e-18))

    # High-resolution FFT on sustain (up to 65536 samples)
    win_len = min(len(sustain), 65536)
    seg = sustain[:win_len] * np.hanning(win_len)
    nfft = 1 << int(math.ceil(math.log2(max(win_len, 16384))))
    spec = np.abs(np.fft.rfft(seg, n=nfft))
    df = fs / nfft

    # Refine true fundamental frequency near expected_hz (+- 120 cents)
    lo_bin = max(1, int((expected_hz * 0.93) / df))
    hi_bin = min(len(spec) - 2, int((expected_hz * 1.07) / df))
    # Search around fundamental or 2nd harmonic (for weak-fundamental reeds/strings)
    f0 = expected_hz
    if hi_bin > lo_bin:
        pk = lo_bin + int(np.argmax(spec[lo_bin:hi_bin + 1]))
        # Parabolic interpolation around peak
        if 1 <= pk < len(spec) - 1:
            y0, y1, y2 = np.log(spec[pk - 1] + 1e-12), np.log(spec[pk] + 1e-12), np.log(spec[pk + 1] + 1e-12)
            denom = (y0 - 2.0 * y1 + y2)
            delta = 0.5 * (y0 - y2) / denom if abs(denom) > 1e-12 else 0.0
            delta = max(-0.5, min(0.5, delta))
            cand = (pk + delta) * df
            # Only trust refinement if peak stands well above local floor
            if spec[pk] > 4.0 * np.median(spec[lo_bin:hi_bin + 1]):
                f0 = cand

    # Measure harmonic amplitudes 1..32
    harms = np.zeros(NUM_HARMS, dtype=np.float64)
    for m in range(1, NUM_HARMS + 1):
        fm = m * f0
        if fm >= fs * 0.46:
            break
        center = int(round(fm / df))
        rad = max(2, int(round((fm * 0.012) / df)))
        a = max(1, center - rad)
        b = min(len(spec) - 1, center + rad)
        if b >= a:
            harms[m - 1] = float(np.max(spec[a:b + 1]))

    mx = float(np.max(harms))
    if mx > 1e-12:
        harms /= mx

    # Measure onset speech rise time (10% -> 90% of sustain RMS) & chiff energy
    env_win = max(16, int(fs * 0.004))
    onset = sig[:min(n, int(fs * 0.18))]
    if len(onset) > env_win * 4 and rms > 1e-6:
        sq = np.convolve(onset ** 2, np.ones(env_win) / env_win, mode="valid")
        env = np.sqrt(np.maximum(sq, 0.0))
        i10 = np.argmax(env >= rms * 0.12)
        i90 = np.argmax(env >= rms * 0.82)
        atk_ms = max(8.0, min(85.0, ((i90 - i10) / fs) * 1000.0)) if i90 > i10 else 25.0
        # Chiff proxy: high-frequency residual in first 45 ms vs sustain
        early = onset[i10:min(len(onset), i10 + int(fs * 0.045))]
        if len(early) >= 256:
            hf_early = np.sqrt(np.mean(np.diff(early) ** 2) + 1e-18)
            hf_sust = np.sqrt(np.mean(np.diff(sustain[:min(len(sustain), 4096)]) ** 2) + 1e-18)
            chiff_amt = max(0.08, min(0.55, 0.18 * (hf_early / (hf_sust + 1e-6))))
        else:
            chiff_amt = 0.22
    else:
        atk_ms = 25.0
        chiff_amt = 0.22

    return harms, rms, f0, atk_ms, chiff_amt


def parse_note_from_filename(name: str):
    """Parse MIDI note number from GrandOrgue pipe filenames like '036-C.wav', '060-c1.wav', 'C2.wav'."""
    stem = Path(name).stem
    # Common Piotr Grabowski / GrandOrgue format: '036-C.wav', '060-c.wav'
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


def discover_sample_set_pipes(sample_dir: Path):
    """Discover pipes per Giubiasco stop from .organ ODF (preferred) or folder scan."""
    found = {s["id"]: {} for s in STOPS}  # stop_id -> {midi_note: Path}

    # 1. Try parsing GrandOrgue .organ ODF file(s)
    odfs = sorted(sample_dir.rglob("*.organ"))
    for odf in odfs:
        base = odf.parent
        cp = configparser.ConfigParser(interpolation=None, strict=False)
        try:
            cp.read(odf, encoding="utf-8", errors="ignore")
        except Exception:
            continue
        for sec in cp.sections():
            if not (sec.lower().startswith("stop") or sec.lower().startswith("rank")):
                continue
            disp = cp.get(sec, "Name", fallback="").strip().lower()
            if not disp:
                continue
            first_midi = int(cp.get(sec, "FirstAccessiblePipeLogicalKeyNumber", fallback="1"))
            # Match to one of our 22 Giubiasco stops
            matched = match_stop_id(disp, sec.lower())
            if matched is None:
                continue
            npipes = int(cp.get(sec, "NumberOfLogicalPipes", fallback="0"))
            for i in range(1, npipes + 1):
                key = f"Pipe{i:03d}"
                rel = cp.get(sec, key, fallback="").strip()
                if not rel or rel.upper().startswith("REF:"):
                    continue
                p = base / rel.replace("\\", "/")
                if p.exists():
                    midi = parse_note_from_filename(p.name)
                    if midi is None:
                        midi = 35 + first_midi + (i - 1)
                    found[matched][midi] = p

    # 2. Fallback / supplement: match subdirectories by stop name keywords
    for d in sorted(sample_dir.rglob("*")):
        if not d.is_dir():
            continue
        dlow = d.name.lower()
        # Ignore release-only folders
        if dlow.startswith("rel") or "release" in dlow:
            continue
        matched = match_stop_id(dlow, str(d.parent.name).lower())
        if matched is None or len(found[matched]) >= 12:
            continue
        for f in sorted(d.iterdir()):
            if f.is_file() and f.suffix.lower() in (".wav", ".wv"):
                midi = parse_note_from_filename(f.name)
                if midi is not None and midi not in found[matched]:
                    found[matched][midi] = f

    return found


def match_stop_id(name_lower: str, context_lower: str = ""):
    """Match a GrandOrgue stop/folder name to one of the 22 Giubiasco stop IDs."""
    text = f"{context_lower} {name_lower}"
    is_ped = any(w in text for w in ("ped", "pedal", "subbasso", "fagotto"))
    is_pos = any(w in text for w in ("pos", "tergale", "ruck", "man1", "manual1", "bordone", "larigot", "cimbalo", "regale", "terza"))
    norm = re.sub(r"[^a-z0-9]", "", name_lower)

    # Disambiguate stops sharing names across divisions (Flauto 8'/4', Ottava 4', Principale 8'/2')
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
        if is_ped or "8" in norm:
            return 19
        return 11
    return None


# ---------------------------------------------------------------------------
# Encoding Helpers & Temperament Math
# ---------------------------------------------------------------------------
def encode_harmonics_u8(h: np.ndarray) -> list:
    """Encode normalized harmonics [0..1] into uint8_t [0..255] via sqrt perceptual curve.
    On playback: amp = (val / 255.0)^2 -> preserves quiet upper harmonics down to -48 dB!
    """
    out = []
    for v in h[:NUM_HARMS]:
        v = max(0.0, min(1.0, float(v)))
        out.append(int(round(math.sqrt(v) * 255.0)))
    return out


def temperament_cents():
    """Return cents offsets [12] from 12-TET for C, C#, D, ..., B (with A=0 or C=0 normalized around A4)."""
    # 1. Modified Tartini-Vallotti (Giubiasco authentic):
    #    6 fifths F-C-G-D-A-E-B narrowed by 1/6 Pythagorean comma (23.46 / 6 = 3.91 cents),
    #    remaining 6 fifths pure (+1.955 cents vs 12-TET).
    #    Standard Vallotti offsets relative to A=0:
    vallotti = [
        +5.87,  # C
        -0.00,  # C#
        +1.96,  # D
        +3.91,  # D# / Eb
        -1.96,  # E
        +7.82,  # F
        -1.96,  # F#
        +3.91,  # G
        +1.96,  # G# / Ab
        +0.00,  # A (reference 440 Hz)
        +5.87,  # A# / Bb
        -3.91,  # B
    ]
    # 2. Equal 12-TET:
    equal = [0.0] * 12
    # 3. 1/4-Comma Meantone (Renaissance Italian — Frescobaldi!):
    meantone = [
        +10.26,  # C
        -13.69,  # C#
        +3.42,   # D
        +20.53,  # Eb
        -3.42,   # E
        +13.69,  # F
        -10.26,  # F#
        +6.84,   # G
        -17.11,  # G#
        +0.00,   # A
        +17.11,  # Bb
        -6.84,   # B
    ]
    return [vallotti, equal, meantone]


# 16 Curated Giubiasco Setzer Combinations (bitmask of 22 stops + flags + default reverb/split)
# Bit i = stop i (0..21)
def mask(*ids):
    m = 0
    for i in ids:
        m |= (1 << i)
    return m


# Accessory bits: bit 0=I/II, 1=I/Ped, 2=II/Ped, 3=Tremolo, 4=Zimbelstern
CPL_I_II   = 1 << 0
CPL_I_PED  = 1 << 1
CPL_II_PED = 1 << 2
ACC_TREM   = 1 << 3
ACC_ZIMB   = 1 << 4

# Split modes: 0=GO Full, 1=POS Full, 2=Split I/II, 3=Split Ped/II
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
# Header Code Generation
# ---------------------------------------------------------------------------
def build_tables(sample_dir: Path | None, report: bool):
    spectra = np.zeros((NUM_STOPS, NUM_ZONES, NUM_HARMS), dtype=np.float64)
    gains = np.array([s["gain"] for s in STOPS], dtype=np.float64)
    atk_ms = np.array([s["atk_ms"] for s in STOPS], dtype=np.float64)
    rel_ms = np.array([s["rel_ms"] for s in STOPS], dtype=np.float64)
    chiff_amt = np.array([s["chiff"] for s in STOPS], dtype=np.float64)
    voce_beat_hz = 1.75  # Default Mascioni Voce Umana 8' gentle Italian celeste beat at A4

    # Fill parametric Mascioni 2008 baseline first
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
        stop_rms = {}
        prin_f0 = {}
        voce_f0 = {}

        for s in STOPS:
            sid = s["id"]
            pmap = pipes[sid]
            if not pmap:
                continue
            avail_notes = sorted(pmap.keys())
            z_rms = []
            z_atk = []
            z_chf = []
            got_any = False

            for zi, zm in enumerate(ZONE_MIDI):
                if zm < s["min_note"]:
                    continue
                nearest = min(avail_notes, key=lambda n: abs(n - zm))
                if abs(nearest - zm) > 10:
                    continue
                # Expected sounding frequency for this pipe
                octave_shift = -12 if s["div"] == DIV_PED else 0
                expected_hz = 440.0 * (2.0 ** ((nearest + octave_shift - 69.0) / 12.0)) * s["mult"]
                try:
                    res = analyze_pipe_wav(pmap[nearest], expected_hz)
                except Exception as exc:
                    if report:
                        print(f"  [warn] {s['name']} note {nearest}: {exc}")
                    continue
                if res is None:
                    continue
                harms, rms, f0, ams, chf = res
                spectra[sid, zi] = harms
                z_rms.append(rms)
                z_atk.append(ams)
                z_chf.append(chf)
                extracted_zones += 1
                got_any = True
                if sid == 0:
                    prin_f0[nearest] = f0
                elif sid == 3:
                    voce_f0[nearest] = f0

            if got_any:
                extracted_stops += 1
                stop_rms[sid] = float(np.median(z_rms))
                atk_ms[sid] = float(np.median(z_atk))
                chiff_amt[sid] = float(np.median(z_chf))

        # Normalize extracted relative stop gains around Principale 8' (or median)
        if stop_rms:
            ref_rms = stop_rms.get(0, float(np.median(list(stop_rms.values()))))
            if ref_rms > 1e-6:
                for sid, r in stop_rms.items():
                    rel_g = (r / ref_rms) * 0.90
                    gains[sid] = max(0.30, min(1.25, rel_g))

        # Measure real Voce Umana beating frequency against Principale 8'
        beats = []
        for n in set(prin_f0.keys()) & set(voce_f0.keys()):
            if 60 <= n <= 81:
                diff = abs(voce_f0[n] - prin_f0[n])
                if 0.4 <= diff <= 5.0:
                    # Normalize beat rate to A4 (MIDI 69)
                    beats.append(diff * (2.0 ** ((69 - n) / 24.0)))
        if beats:
            voce_beat_hz = float(np.median(beats))

        source_desc = f"Extracted from Giubiasco sample set ({extracted_stops}/22 stops, {extracted_zones} zones)"

    if report:
        print(f"Source: {source_desc}")
        print(f"Voce Umana 8' celeste beat @ A4: {voce_beat_hz:.2f} Hz")
        print(f"{'ID':>2} {'Div':<3} {'Stop Name':<24} {'Gain':>5} {'Atk':>5} {'Chiff':>5}  Top-5 Harmonics @ C4")
        print("-" * 82)
        dnames = ["GO", "POS", "PED"]
        for s in STOPS:
            sid = s["id"]
            h = spectra[sid, 4]  # C4
            top5 = " ".join(f"{v:.2f}" for v in h[:5])
            print(f"{sid:2d} {dnames[s['div']]:<3} {s['name']:<24} {gains[sid]:5.2f} "
                  f"{atk_ms[sid]:4.0f}ms {chiff_amt[sid]:5.2f}  [{top5}]")

    return spectra, gains, atk_ms, rel_ms, chiff_amt, voce_beat_hz, source_desc


def emit_header(out_path: Path, spectra, gains, atk_ms, rel_ms, chiff_amt, voce_beat_hz, source_desc):
    temps = temperament_cents()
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
    lines.append("")
    lines.append("typedef struct {")
    lines.append("    const char *short_name;")
    lines.append("    const char *full_name;")
    lines.append("    uint8_t div;        /* 0 GO, 1 POS, 2 PED */")
    lines.append("    uint8_t mult;       /* integer harmonic multiplier relative to division base */")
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
            f'    {{ "{s["short"]}", "{s["name"]}", {s["div"]}u, {s["mult"]}u, {s["min_note"]}u, '
            f'{s["flags"]}u, {int(round(gains[sid] * 256))}u, {int(round(atk_ms[sid]))}u, '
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

    # Temperaments: frequency multiplier relative to A4=440Hz for MIDI notes 24..108 (85 notes)
    # Stored as float Hz at A4=440 (scaled by tuning_hz / 440.0f on load)
    lines.append("/* Three temperaments: 0 Tartini-Vallotti (Giubiasco), 1 Equal 12-TET, 2 Meantone 1/4-comma. */")
    lines.append("/* Frequency ratio for pitch classes C..B relative to 12-TET (2^(cents/1200)). */")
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

    expr_gain = [10.0 ** (-i * 0.5 / 20.0) for i in range(61)]  # 0 .. -30 dB musical swell box
    lines.append("/* Swell / Expression attenuation curve (0 = open 0 dB .. 60 = -30 dB). */")
    lines.append("static const float GIU_EXPR_GAIN[61] = {")
    for row in range(0, 61, 8):
        lines.append("    " + ", ".join(f"{v:.6f}f" for v in expr_gain[row:row + 8]) + ",")
    lines.append("};")
    lines.append("")

    # Setzer preset table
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
