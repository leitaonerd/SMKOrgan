# AGENTS.md — Developer & AI Agent Guide for SMKOrgan

This document provides immediate technical context for continuing development of **SMKOrgan** on any machine (including with Antigravity).

## 1. Project Goal & Hardware Target

**SMKOrgan** is a native bare-metal **pipe organ firmware** (plus interactive browser WebAssembly simulator) for the **M-VAVE SMK-37 Pro** MIDI keyboard/synthesizer, modeled on the 2008 **Mascioni pipe organ of Santa Maria Assunta in Giubiasco, Switzerland** (Modified Tartini-Vallotti / Equal 12-TET / 1/4-Comma Meantone temperaments).

* **Branches:**
  * `main` — Preserves **v0.1.0-giubiasco** (22-stop single-cycle composite wavetable synthesis).
  * `adpcm-rompler` *(active)* — **v0.2.0-adpcm** Extreme Fidelity 4-bit IMA-ADPCM ROMpler built directly from authentic 48 kHz / 24-bit Giubiasco GrandOrgue pipe WAVs (9 banks, 57 zones, 393.4 KB sample ROM, 32 polyphonic voices).
* **SoC:** JieLi AC791N / WL82 (`pi32v2` 32-bit RISC, 240 MHz, single-precision hardware FPU, Clang 4.0.1 `-mcpu=r3 -mfprev1`).
* **Hardware limits & current v0.2.0-adpcm usage (verified by `tools/build.py --board smk37`):**
  * **SMK-37 Pro Flash app slot (`APP_SLOT = 0x97400`):** 619,520 B max — **582,352 B used (~37.2 KB free)**.
  * **RAM `.data` + `.bss`:** 73,728 B max — **17,700 B used (~56.0 KB free)**.
  * **RAM `.pool`:** 368,640 B max — **310,020 B used (~58.6 KB free)** (includes 100% SRAM cache for all 3 Pedale layers + active GO bank + active Aux bank!).
  * **Display:** 240×240 RGB565 LCD, rendered in two 120-row strips via `cv_begin(240u, 120u, C_BG)` / `cv_blit(0u, y)`.
  * **Audio:** 44.1 kHz stereo I2S, rendered in `CTL = 32` sample blocks inside the audio ISR.
  * **Inputs:** 37 velocity keys (C3–C6 at `OCT 0`), 16 RGB pads (2×8), 4 faders, 8 encoders (`K1..K8`), pitch/mod wheels, sustain pedal jack, USB MIDI In/Out, USB Audio Out, TRS MIDI Out.

## 2. v0.2.0-adpcm Architecture & Musical Design (`adpcm-rompler` branch)

### 9-Bank ADPCM Sample ROM (`firmware/src/giubiasco_rom.h`, 393.4 KB / 57 zones)
Built offline by `tools/build_adpcm_bank.py` directly from Piotr Grabowski's 48 kHz / 24-bit `Giubiasco.organ` + `A0/*.wav` recordings:

* **Pedale (3 pure additive layers, 5 zones `C2, G2, D3, A3, E4`, always resident in `.pool` SRAM = ~83 KB):**
  * `Bank 0` — **Subbasso 16'** (`10–12 kHz`, 19.7 KB, avg SNR 46.6 dB)
  * `Bank 1` — **Flauto 8'** (`12–18 kHz`, 26.0 KB, avg SNR 42.6 dB)
  * `Bank 2` — **Contro Fagotto 16'** (`18–24 kHz`, 37.1 KB, avg SNR 40.1 dB)
  * Levels: **1** = Flauto 8' · **2** = Subbasso 16' + Flauto 8' · **3** = Subbasso 16' + Flauto 8' + Contro Fagotto 16'.
* **I. Grande Organo (3 pre-mixed banks, 7 zones `D2..D6`, active bank cached in 64 KB `.pool` SRAM slot):**
  * `Bank 3` (`GO 1` Suave) — **Flauto a camino 8'** (`14–24 kHz`, 43.2 KB, avg SNR 40.0 dB)
  * `Bank 4` (`GO 2` Médio) — **Principale 8' + Flauto a camino 8' + Viola da Gamba 8'** (`16–30 kHz`, 49.6 KB, avg SNR 39.6 dB)
  * `Bank 5` (`GO 3` Tutti) — **Tutti GO** (Principale 8', Gamba 8', Flauto a camino 8', Ottava 4', Flauto conico 4', Quintadecima 2', **Cornetto 2-2/3'**, Ripieno 4f; **no Voce Umana**, **no Violoncello 8'**) (`20–40 kHz`, 60.0 KB, avg SNR 30.1 dB)
* **II. Manual Auxiliar / Positivo Tergale (3 pre-mixed banks, 7 zones `D2..D6`, active bank cached in 64 KB `.pool` SRAM slot):**
  * `Bank 6` (`AX 1` Suave) — **Bordone 8' + Flauto 4'** (`14–24 kHz`, 42.4 KB, avg SNR 36.4 dB)
  * `Bank 7` (`AX 2` Médio) — **Bordone 8' + Flauto 4' + Principale 2' + Terza 1-3/5' + Quinta 2-2/3'** (`16–36 kHz`, 53.5 KB, avg SNR 34.5 dB)
  * `Bank 8` (`AX 3` Tutti) — **Tutti Auxiliar** (Bordone 8', Flauto 4', Quinta 2-2/3', Principale 2', Terza 1-3/5', Larigot 1-1/3', **Cimbalo 2f**, **Regale 8'**; **no Tremolo**, **no Zimbelstern**) (`20–40 kHz`, 61.9 KB, avg SNR 31.6 dB)
  * *User note:* If Flash space ever gets tight in future iterations, **Cimbalo 2f** and **Regale 8'** are the first stops designated to cut from `AX 3` (currently they fit comfortably with 37.2 KB Flash to spare!).

### DSP & Encoding Techniques Implemented
* **Time-aligned L/R stereo-to-mono downmix** (compensates spaced church mic lag up to ±2 ms before summing, eliminating comb-filtering on Ripieno/Fagotto).
* **Exact ODF voicing (`PipeXXXGain`, `PipeXXXTrackerDelay`, `PipeXXXPitchTuning`)** normalized by `-21.12c` (Giubiasco native A4=445.4 Hz → 440.0 Hz 12-TET) while preserving authentic pure-harmonic mutation intervals (Terza 5/4, Quinta 3/2).
* **Per-zone peak normalization to -0.54 dBFS** (+15..22 dB IMA-ADPCM SNR boost; restored via `gain_q12` at playback).
* **FFT cross-correlated, correlation-adaptive equal-RMS crossfaded sustain loops** + **3-pass fixed-point IMA-ADPCM loop encoding** (`wrap_jmp = 0` on almost all zones, zero DC drift).
* **32-voice real-time engine** with freestanding integer IMA-ADPCM decoder + **4-point Catmull-Rom / Hermite spline interpolation**, non-blocking `.pool` SRAM bank-swap handshake (zero SPI Flash XIP reads in the audio ISR!), C/C# stereo placement, mechanical windchest sag, acoustic Swell Box (level + shutter LP), and **8-line Paley FDN Stereo Nave Hall / Cathedral Cloud reverb** + 3-band EQ in streamlined `fx.c` (rotary, drive, delay, chorus, room/spring/plate stripped).

### SMK-37 Pro Hardware Control Mapping (`firmware/src/smk_organ.c`)
* **2×8 RGB Pads (Earthy Mascioni Palette — single-screen layout, no pad bank switching needed):**
  * **Row 0 (`0..7`):** `[0..2]` GO I (`Suave/Médio/Tutti`) · `[3..5]` Aux II (`Suave/Médio/Tutti`) · `[6]` Scene 1 (`Suave Geral`) · `[7]` Scene 2 (`GO Suave + Aux Médio + Ped Tutti`)
  * **Row 1 (`8..15`):** `[8..10]` Pedale (`Flauto / Sub+Fl / Sub+Fl+Fagotto`) · `[11..13]` Division ON/OFF (`GO`, `AX`, `PD`) · `[14]` Scene 3 (`Médio Geral`) · `[15]` Scene 4 (`Tutti Geral`)
  * **Pad LED colors:** Individual selection/mute pads are **OFF `(0,0,0)`** when inactive and **near-white ivory** with subtle earthy division tints when active (**ochre** GO, **dark orange** Aux, **brown/umber** Pedale). The right **2×2 scene pads** stay **dimly lit** when inactive and turn **vivid earthy tones** when active.
* **Sustain Pedal / CC64:** **Momentary Auto-Bass Coupler** (while held, couples lowest manual note to Pedale **1 octave below manual**; on `C2..B2` 16' ranks stay at authentic C1–B1 32.7–61.7 Hz without dropping to inaudible C0, while `Flauto 8'` solo drops a full octave). Configurable in `GLOBAL > Pedale Octave` (`AUTO -1 OCT` / `NATIVE 0`).
* **`<` / `>` Buttons:** Transpose `-1` / `+1` semitone (press both together to reset to `0`).
* **`FADER BANK`:** Cycles keyboard routing (`LAYER GO+AX` → `SPLIT GO|AX` → `SPLIT PD|MN`).
* **4 Faders (`0..100%` audio taper):** `F1` Volume Geral (Swell/Expression) · `F2` Grande Organo I Volume · `F3` Auxiliar II Volume · `F4` Pedale Volume.
* **Mod Wheel:** Continuous Swell Shoe.

## 3. Key Files Map

### SMKOrgan Core (`adpcm-rompler`)
* `tools/build_adpcm_bank.py` — Offline 48 kHz WAV pre-mixer & 4-bit IMA-ADPCM ROM builder. Emits `firmware/src/giubiasco_rom.h`.
* `firmware/src/giubiasco_rom.h` — Auto-generated 9-bank / 57-zone ADPCM ROM (393.4 KB compiled Flash, decimal literals for `mmio_check` safety) + temperament/frequency/expression LUTs. Committed in git so other machines can build immediately without re-extracting the 4.2 GB RAR.
* `firmware/src/eng_organ.c` — 32-voice ADPCM pipe organ DSP engine, `.pool` SRAM bank cache manager, Catmull-Rom resampler, Momentary Auto-Bass Coupler, 4 Global Scenes, Split/Layer routing.
* `firmware/src/fx.c` — Streamlined cathedral mixer: `org_stereo_side` dry mix, 8-line Paley FDN Stereo `NAVE HALL` / `CATHEDRAL` reverb, 3-band stereo EQ (`eng_eq.c`), DC blocker & speaker lowcut.
* `firmware/src/organ_app.c` — 240×240 RGB565 earthy Mascioni console UI (`HOME`, `DIVISIONS`, `ACOUSTICS`, `GLOBAL`, `SAVE`, splash & toasts).
* `firmware/src/smk_organ.c` — 2×8 earthy RGB pad grid, `<`/`>` Transpose, 4 faders, Mod Wheel swell, Momentary Auto-Bass pedal, `FADER BANK` routing, diagnostics.
* `firmware/src/midi_control.c` — USB MIDI routing (Ch 1 GO/Layer/Split, Ch 2 Aux II, Ch 3 Pedale direct, CC 64 Momentary Auto-Bass, CC 7/11/1 Swell, CC 91 Reverb, CC 20–29 direct division/scene control).
* `web/emu/felucca_web.c` & `web/emu/smk/{index.html,worklet.js}` — Interactive SMK-37 Pro browser simulator (includes fixed RGB pad LED order, labeled 2×8 pads, and Spacebar / UI button Momentary Auto-Bass Pedal).
* `tests/verify_smkorgan.mjs` — Automated Node.js WASM verification (0 imports, LCD captures, earthy RGB pad LED checks, all 4 scenes + CC64 Auto-Bass test, zero-clip `<0.495` DAC guard, generates `build/emu/giubiasco_demo.wav`).

### Hardware-Verified Base Layer (DO NOT break!)
* `firmware/hal/*` & `firmware/loader/*` — Bare-metal SMK-37 Pro hardware drivers, startup vectors, and compile-time protected flash map (`firmware/hal/fm1_flash_map.h`).
  * **CRITICAL:** NEVER modify protected flash windows (`FL_HEAD_HI`, `FL_CAL_LO..HI` = `BTIF`/`USRTRIM`, `FL_USRRES_LO..HI` = stock rollback `USR`, `FL_KEYMAC_LO`).
* `firmware/src/felucca.c` — Single translation unit include order.
* `firmware/engines/` — Git submodule (`Felucca-Engines`, MIT; clone with `--recurse-submodules`).

## 4. Build & Verification Commands

```bash
# 0. Ensure submodule is initialized and branch is checked out
git checkout adpcm-rompler
git submodule update --init

# 1. (Optional) Rebuild 9-bank ADPCM ROM from local Giubiasco_GrandOrgue folder
python3 tools/build_adpcm_bank.py --sample-set <path-to-extracted-giubiasco> --report

# 2a. Build browser WASM simulator on Linux / WSL2 (with wasi-sdk-25 in ~/.wasi-sdk)
#     First run build/gen generators if build/gen/ doesn't exist yet:
WASI_SDK="$HOME/.wasi-sdk" SMK=1 OUT=build/emu web/emu/build_wasi.sh

# 2b. Build browser WASM simulator on Windows (auto-detects emcc)
powershell -ExecutionPolicy Bypass -File tools/build_sim.ps1

# 3. Run automated WASM audio + Auto-Bass + LCD + earthy pad LED test suite
node tests/verify_smkorgan.mjs

# 4. Serve interactive simulator locally (WebAudio + WebMIDI + Spacebar Auto-Bass)
python3 -m http.server -d build/emu 8790

# 5. Build real SMK-37 Pro .fwsc firmware (Linux / WSL2 x86_64)
bash tools/build_fw_wsl.sh
```

## 5. Non-Negotiable Embedded Constraints (`pi32v2` Target)

1. **Freestanding C99, NO `libm`:** Never call `sinf`, `cosf`, `powf`, `expf`, `sqrtf`, etc. in `firmware/src/*.c`. Precompute tables in `tools/build_adpcm_bank.py` or use inline approximations.
2. **Avoid 64-bit integer multiplies in hot loops:** The JieLi `pi32v2` core has a 64-bit multiply erratum; use single-precision `float` (`-mfprev1`) and 32-bit integers in audio DSP.
3. **Never write to flash or perform random SPI Flash XIP reads in the audio ISR:** All active ADPCM banks run 100% from `.pool` SRAM (`giu_ram_ped`, `giu_ram_go`, `giu_ram_aux`). Manual bank switches use the non-blocking ISR ack handshake (`giu_slot_want` / `giu_slot_loaded` / `giu_div_ack` + `RING_PUBLISH()`).
4. **Canvas rendering (`gfx.c`):** Always call `cv_begin(240u, 120u, C_BG)` before drawing each strip and `cv_blit(0u, y)` after. Keep `palette_set(2u)` in `settings_init()` so `ux.mono == 0`.
5. **MMIO checker (`tools/build.py mmio_check`):** Never put raw register addresses or hex literals matching `0x40000..0x43FFF`, `0x50000..0x51FFF`, `0x10000..0x13FFF` in `firmware/src/*.{c,h}` (always emit ROM bytes/tables in decimal).
6. **Always pass `tools/build.py --board smk37` checks** (`.ram_text` no calls, single core, Flash/RAM/pool headroom, `mmio_check`) before testing `.fwsc` in `fm1-emu` or on physical hardware.

## 6. Roadmap & Status (Next Session Checklist)

* [x] v0.1 (`main` branch): Spectral wavetable engine + browser simulator + verified `.fwsc` build.
* [x] **v0.2.0-adpcm (`adpcm-rompler` branch) — COMPLETE & VERIFIED:**
  * [x] Offline 9-bank / 57-zone IMA-ADPCM builder (`tools/build_adpcm_bank.py` → `firmware/src/giubiasco_rom.h`, 393.4 KB, 30–52 dB SNR).
  * [x] 32-voice ADPCM ROMpler engine with 4-point Catmull-Rom resampler & 100% `.pool` SRAM sample cache (`eng_organ.c`).
  * [x] Legacy rotary/drive/delay/chorus/extra reverbs stripped (`fx.c`), leaving 37.2 KB Flash + 58.6 KB `.pool` free.
  * [x] Earthy 2×8 RGB pad layout, `<`/`>` Transpose, Momentary Auto-Bass Sustain Pedal (-1 octave), updated 240×240 console UI & browser simulator.
  * [x] Automated WASM test suite (`tests/verify_smkorgan.mjs`) passing with zero DAC clipping (`peak <= 0.362 / 0.500`).
  * [x] Real SMK-37 Pro `.fwsc` (`build/smkorgan-smk37-v0.2.0-adpcm.fwsc`) built and passing all `build.py --board smk37` checks.
* [ ] **NEXT STEP (when resuming on new machine):** Audition `v0.2.0-adpcm` live in the browser simulator (`build/emu` on port 8790) with MIDI keyboard + sustain pedal! Tune any voicing balance, loop lengths, pad LED shades, or use the remaining **37.2 KB free Flash** (e.g., bump key manual banks from 7 → 8 zones or lengthen bass loops) based on listening feedback.
* [ ] Test `.fwsc` in `joakimeriksson/fm1-emu` (SMK-37 CPU emulator).
* [ ] Hardware backup (`USRTRIM` + stock `V016`) and first physical flash test on M-VAVE SMK-37 Pro.
