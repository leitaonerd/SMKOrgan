# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Guilherme Ruppert (OrganVave)
"""OrganVave's factory bank, in physical units (CLAUDE.md: the bank is written in units, the generator converts):
tools/gen_organ_presets.py -> firmware/src/eng_organ_presets.h.

A preset: its name (no trademarks, no artists), the upper drawbars as the console writes them ("88 8000 000": 16' 5 1/3'
8' | 4' 2 2/3' 2' 1 3/5' | 1 1/3' 1'), the lower and the pedal drawbars (0.4.0 plays them; stored now), the tuning
("gear60", "gear50", "equal"), the crosstalk (setBfree's model on or off; 0.15.0: not written until the port) and the reverb send (0..127). The level is not
written here: the generator sets it so that every preset's C major chord (C4 E4 G4) is as loud as JAZZ's at 0 dB.

From 0.3.0 a preset may carry a last field, a dict of effects (absent: both off):
  "rot": (model, speed, horn, width, horn_db)   model "classic" | "classic2" (CLASSIC 2, the horn every 8 samples; the old LIGHT: 0.9.23); speed "stop" | "slow" | "fast"; horn "normal" |
         "sharp"; width in degrees (180 widest .. 0 narrowest, 30 a step); horn_db the horn's level against the drum (1.5 dB steps)
  "perc": (harmonic, soft, decay)   harmonic "4'" | "third" (2 2/3'); soft "normal" | "soft"; decay "slow" (4 s) | "fast" (1 s); the percussion is on
  "rvb": (type, size_pct)   the reverb's TYPE "room" | "hall" | "plate" | "spring" | "cloud" and SIZE in percent (0..100): the preset sets them (absent: room, 20 %)
  "drv": (gain_db, type, tone, out_db)   gain_db re setBfree's default (2 dB steps, -12 .. +12); type "distortion" (setBfree's
         preamp) | "tube" (a valve's soft saturation); tone -4 (dark) .. +4 (bright), 0 flat; out_db -8 .. +8 in 2 dB steps
The rotary or the drive switched on in the panel starts from the neutral values the generator writes for a preset without it
(width 180, horn level even, drive GAIN 0: the bypass). The rotary costs CPU: CLASSIC is the heavy model; CLASSIC 2 (the same sound family, the horn's geometry every 8 samples)
is the cheaper one, so most presets use CLASSIC 2 until the instrument's CPU meter says otherwise.
"""

BANK = [
    # name,          upper,         lower,         pedal,      tuning,   crosstalk, reverb, effects (optional)
    ("JAZZ B3",      "888000000",   "000000000",   "000000000",   "gear60", True, 10,
                     {"rot": ("classic", "slow", "normal", 180, 0), "perc": ("third", "normal", "slow"), "rvb": ("room", 40)}),
    ("FULL ORGAN",   "88 8888 888", "00 8888 000", "80 8000 000", "gear60", True, 13, {"rot": ("classic", "slow", "normal", 180, 0), "rvb": ("room", 20)}),
    ("JON LORD",     "888800000", "848000000", "000000000", "gear60", True, 30, {"own": True, "rot": ("classic2", "slow", "normal", 180, 0), "rvb": ("room", 50), "drv": (4, "tube", 0, 0)}),
    ("GOSPEL",       "88 8800 000", "00 8880 000", "80 6000 000", "gear60", True, 20, {"rot": ("classic", "fast", "normal", 180, 0), "drv": (0, "tube", 0, 0)}),
    ("MR. GARNER",   "800008888", "808000000", "400000000", "gear60", True, 20, {"own": True, "vib": "CHO3", "rot": ("classic2", "fast", "normal", 180, 0), "drv": (None, "tube", 0, 0)}),
    ("WHISTLE",      "80 0000 008", "00 8000 000", "60 4000 000", "gear60", True, 20),
    ("BALLAD",       "68 8600 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 120, 0)}),
    ("REED",         "00 6876 540", "00 4440 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "sharp", 180, 0)}),
    ("SWEET",        "87 6543 211", "00 7600 000", "70 5000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 180, 0), "drv": (-4, "tube", 0, 0)}),
    ("BLUES",        "80 8800 000", "00 8600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 150, 0), "drv": (2, "tube", 0, 0)}),
    ("ROCK",         "88 8800 008", "00 8800 000", "80 6000 000", "gear60", True, 20, {"rot": ("classic", "fast", "sharp", 180, 0), "drv": (4, "distortion", 0, 0)}),
    ("SOUL",         "80 8860 000", "00 7600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 120, 0)}),
    ("CHURCH",       "60 8640 220", "00 6420 000", "80 6000 000", "gear60", True, 20),
    ("STRINGS",      "00 4568 654", "00 4440 000", "50 3000 000", "gear60", False, 20, {"rot": ("classic2", "slow", "normal", 180, 0)}),
    ("FLUTE",        "00 8400 000", "00 5200 000", "40 2000 000", "gear60", True, 20),
    ("TREMOLO",      "00 8800 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic", "fast", "normal", 180, 0)}),
    ("BRIGHT",       "00 8888 800", "00 8800 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "fast", "sharp", 180, 0), "drv": (0, "tube", 0, 0)}),
    # 18..64 (0.18.17, owner): the rest of the bank. Overdrive (drv), long reverbs (rvb hall/cloud 100), delay (dly), splits (split: the
    # note of the split point, 36..96, the upper below it plays the lower manual and the pedals)
    ("JAZZ WALK",    "88 8000 000", "00 8800 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 180, 0)}),
    ("PERC JAZZ",    "88 8000 000", "00 0000 000", "60 4000 000", "gear60", True, 20, {"perc": ("third", "soft", "fast")}),
    ("PERC GOSPEL",  "88 8800 008", "00 8800 000", "80 6000 000", "gear60", True, 20, {"perc": ("4'", "normal", "fast"), "rot": ("classic2", "fast", "normal", 120, 0)}),
    ("GOSPEL HYMN",  "88 8800 000", "00 8800 000", "80 6000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 180, 0), "rvb": ("room", 20)}),
    ("PSALM",        "76 8640 220", "00 6420 000", "80 6000 000", "gear60", True, 20, {"rvb": ("room", 20)}),
    ("SOFT ROCK",    "68 6000 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 150, 0)}),
    ("STRING ORGAN", "00 3456 543", "00 4440 000", "50 3000 000", "gear60", False, 20, {"rot": ("classic2", "slow", "normal", 180, 0)}),
    ("PICCOLO",      "00 0008 880", "00 0000 000", "00 0000 000", "gear60", True, 20),
    ("BRASS HORN",   "00 6870 000", "00 6000 000", "40 2000 000", "gear60", True, 20),
    ("MUSETTE",      "00 4576 776", "00 3000 000", "40 2000 000", "gear50", True, 20, {"rot": ("classic2", "fast", "sharp", 150, 0)}),
    ("SUB BASS",     "80 0000 000", "00 0000 000", "80 8000 000", "gear60", True, 10),
    ("FULL DRAW",    "88 8888 888", "00 8888 888", "80 8000 000", "gear60", True, 15, {"rot": ("classic2", "fast", "normal", 180, 0)}),
    ("PERC BRIGHT",  "00 8888 888", "00 8800 000", "60 4000 000", "gear60", True, 20, {"perc": ("4'", "normal", "slow")}),
    ("EQUAL JAZZ",   "88 8000 000", "00 8800 000", "60 4000 000", "equal", True, 20, {"rot": ("classic2", "slow", "normal", 180, 0)}),
    ("GEAR 50 HZ",   "88 8000 000", "00 8800 000", "60 4000 000", "gear50", True, 20),
    ("SLOW BALLAD",  "78 6600 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 120, 0)}),
    ("TWANG",        "00 8870 000", "00 6000 000", "70 5000 000", "gear60", True, 20),
    ("WHISPER",      "00 0004 448", "00 0000 000", "40 0000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 90, 0)}),
    ("RHYTHM SOUL",  "88 8800 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"perc": ("4'", "soft", "fast"), "rot": ("classic2", "fast", "normal", 120, 0)}),
    ("LATIN BOSS",   "88 8000 800", "00 0000 000", "60 4000 000", "gear60", True, 20, {"perc": ("third", "normal", "fast"), "rot": ("classic2", "fast", "normal", 150, 0)}),
    ("MELLOW",       "66 6600 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 120, 0)}),
    # splits (5)
    ("SPLIT BASS",   "00 8888 000", "00 6600 000", "80 6000 000", "gear60", True, 15, {"split": 52}),
    ("SPLIT JAZZ",   "88 8000 000", "00 8800 000", "60 4000 000", "gear60", True, 20, {"split": 55, "rot": ("classic2", "slow", "normal", 180, 0)}),
    ("SPLIT PAD",    "00 4568 654", "00 8800 000", "50 3000 000", "gear60", False, 20, {"split": 60, "rvb": ("room", 20)}),
    ("SPLIT ROCK",   "88 8800 008", "00 8800 000", "80 6000 000", "gear60", True, 20, {"split": 48, "drv": (4, "distortion", 2, -2)}),
    ("SPLIT SOUL",   "80 8860 000", "00 7600 000", "60 4000 000", "gear60", True, 20, {"split": 55, "rot": ("classic2", "slow", "normal", 120, 0)}),
    # overdrive (10): subtle (tube, -4 .. +4 dB) and aggressive (distortion, +6 .. +12 dB)
    ("TUBE PUSH",    "88 8000 000", "00 0000 000", "60 4000 000", "gear60", True, 20, {"drv": (-4, "tube", 0, 2)}),
    ("WARM TUBE",    "68 6800 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"drv": (-2, "tube", -2, 0)}),
    ("TUBE CREAM",   "68 8600 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 180, 0), "drv": (4, "tube", 1, 0)}),
    ("SOFT CRUNCH",  "78 8800 000", "00 0000 000", "60 4000 000", "gear60", True, 20, {"drv": (2, "tube", 0, 0)}),
    ("DIRTY BLUES",  "88 6800 000", "00 8600 000", "80 6000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 150, 0), "drv": (6, "tube", 0, -2)}),
    ("ROCK 60S",     "88 8800 008", "00 0000 000", "80 6000 000", "gear60", True, 20, {"rot": ("classic2", "fast", "sharp", 180, 0), "drv": (6, "distortion", 2, -2)}),
    ("EDGY LEAD",    "00 0088 808", "00 0000 000", "00 0000 000", "gear60", True, 20, {"drv": (6, "distortion", 2, -2)}),
    ("BRIGHT GRIT",  "00 8888 800", "00 8800 000", "00 0000 000", "gear60", True, 20, {"drv": (4, "distortion", 4, -6)}),
    ("ROCK SHOUT",   "88 8888 888", "00 0000 000", "80 8000 000", "gear60", True, 15, {"drv": (10, "distortion", 3, -4)}),
    ("FUZZ ORGAN",   "88 8000 008", "00 0000 000", "80 0000 000", "gear60", True, 10, {"drv": (12, "distortion", 4, -6)}),
    # long reverbs (3)
    ("CATHEDRAL",    "60 8640 220", "00 6420 000", "80 6000 000", "gear60", True, 90, {"rvb": ("hall", 100)}),
    ("CLOUD CHOIR",  "00 4568 654", "00 4440 000", "50 3000 000", "gear60", False, 80, {"rvb": ("cloud", 100)}),
    ("HALL WASH",    "00 8888 888", "00 8800 000", "60 4000 000", "gear60", True, 70, {"rvb": ("hall", 100)}),
    # delay (3)
    ("ECHO JAZZ",    "88 8000 000", "00 8800 000", "60 4000 000", "gear60", True, 20, {"dly": 45, "rot": ("classic2", "slow", "normal", 180, 0)}),
    ("DELAY BLUES",  "88 8800 000", "00 0000 000", "60 4000 000", "gear60", True, 15, {"dly": 60, "drv": (3, "tube", 0, 0)}),
    ("ECHO SWELL",   "00 6640 000", "00 6600 000", "40 2000 000", "gear60", True, 20, {"dly": 35, "rvb": ("room", 20)}),
    # the rest (5)
    ("SWELL BLUES",  "88 6600 000", "00 6600 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 150, 0)}),
    ("GOSPEL FAST",  "88 8800 000", "00 8800 000", "80 6000 000", "gear60", True, 20, {"rot": ("classic", "fast", "normal", 180, 0)}),
    ("QUIET JAZZ",   "78 8000 000", "00 8000 000", "60 4000 000", "gear60", True, 20, {"rot": ("classic2", "slow", "normal", 180, 0)}),
    ("PERC ROCK",    "88 8800 008", "00 8800 000", "80 6000 000", "gear60", True, 20, {"perc": ("4'", "normal", "fast"), "rot": ("classic2", "fast", "sharp", 180, 0)}),
    ("SOLEMN",       "80 8640 220", "00 6420 000", "80 6000 000", "gear60", True, 20, {"rvb": ("room", 20)}),

]
