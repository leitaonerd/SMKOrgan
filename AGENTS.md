# AGENTS.md — Developer & AI Agent Guide for SMKOrgan

This document provides immediate technical context for continuing development of **SMKOrgan** on any machine (including with Antigravity).

## 1. Project Goal & Hardware Target

**SMKOrgan** is a native bare-metal **pipe organ firmware** (plus interactive browser WebAssembly simulator) for the **M-VAVE SMK-37 Pro** MIDI keyboard/synthesizer, modeled on the 2008 **Mascioni pipe organ of Santa Maria Assunta in Giubiasco, Switzerland** (Modified Tartini-Vallotti / Equal 12-TET / 1/4-Comma Meantone temperaments).

* **Branches:**
  * `main` — Preserves **v0.1.0-giubiasco** (22-stop single-cycle composite wavetable synthesis).
  * `adpcm-rompler` — Preserves **v0.2.0-adpcm** (9-bank / 57-zone 4-bit IMA-ADPCM ROMpler across GO, Auxiliar II & Pedale).
  * `hifi-3sounds` *(active)* — **v0.3.0-hifi** High-Fidelity **6-bit BRR** (Block-Adaptive 2nd-Order DPCM) 3-Sound / 4-Bank ROMpler built directly from the authentic 48 kHz / 24-bit Giubiasco GrandOrgue WAVs (4 banks, 26 zones, 422.8 KB sample ROM, 51.7–62.0 dB avg SNR, ~0.90–1.16 s loops, 32 polyphonic voices).
* **SoC:** JieLi AC791N / WL82 (`pi32v2` 32-bit RISC, 240 MHz, single-precision hardware FPU, Clang 4.0.1 `-mcpu=r3 -mfprev1`).
* **Hardware limits & current v0.3.0-hifi usage (verified by `tools/build.py --board smk37`):**
  * **SMK-37 Pro Flash app slot (`APP_SLOT = 0x97400`):** 619,520 B max — **610,744 B used (~8.8 KB free)**.
  * **RAM `.data` + `.bss`:** 73,728 B max — **19,604 B used (~54.1 KB free)**.
  * **RAM `.pool`:** 368,640 B max — **349,928 B used (~18.7 KB free)** (includes 100% zero-wait-state SRAM cache for BOTH the active Manual bank `<= 164 KB` and active Pedale bank `<= 84 KB`!).
  * **Display:** 240×240 RGB565 LCD, rendered in two 120-row strips via `cv_begin(240u, 120u, C_BG)` / `cv_blit(0u, y)`.
  * **Audio:** 44.1 kHz stereo I2S, rendered in `CTL = 32` sample blocks inside the audio ISR.
  * **Inputs:** 37 velocity keys (`C2..C5` at `OCT 0` priority organ range), 16 RGB pads (2×8), 4 faders, 8 encoders (`K1..K8`), pitch/mod wheels, sustain pedal jack, USB MIDI In/Out, USB Audio Out, TRS MIDI Out.

## 2. v0.3.0-hifi Architecture & Musical Design (`hifi-3sounds` branch)

Created specifically to eliminate all 5 audio artifacts reported when auditioning `v0.2.0-adpcm` (hiss/chiado, muffled highs, crackling/clipping, muddy bass in reverb, and short/repetitive loops) by focusing the entire Flash & SRAM budget on **3 core sounds (4 Hi-Fi sample banks)**:

### 3 Core Sounds & 4-Bank 6-bit BRR Sample ROM (`firmware/src/giubiasco_rom.h`, 422.8 KB / 26 zones)
Built offline by `tools/build_hifi_bank.py` directly from Piotr Grabowski's 48 kHz / 24-bit `Giubiasco.organ` + `A0/*.wav` recordings:

* **3 Core Sounds (Factory Scenes):**
  * **Som 1 (`1 SUAVE`):** Manual Suave + Baixo Suave
  * **Som 2 (`2 SUAVE + PED+`):** Manual Suave + Baixo Forte
  * **Som 3 (`3 TUTTI PLENO`):** Organo Pleno (`GO + Positivo`) + Baixo Forte
* **Manual (2 Hi-Fi banks, 7 zones `C2..E5`: `36, 42, 48, 54, 60, 68, 76`, active bank cached in `164 KB` `.pool` SRAM):**
  * `Bank 0` (`MAN SUAVE`) — **GO Principale 8' + GO Flauto a camino 8'** (`14–24 kHz`, 118.0 KB, **avg SNR 60.3 dB**, min 55.8 dB, avg loop `1.03 s`, `wrap=0`)
  * `Bank 1` (`MAN PLENO`) — **Organo Pleno (GO + Positivo Tergale)**: GO `Principale 8'`, `Gamba 8'`, `Flauto a camino 8'`, `Ottava 4'`, `Flauto conico 4'`, `Quintadecima 2'`, `Cornetto 2-2/3'`, `Ripieno 4f` + Positivo `Bordone 8'`, `Flauto 4'`, `Quinta 2-2/3'`, `Principale 2'`, `Terza 1-3/5'`, `Larigot 1-1/3'`, `Cimbalo 2f`, `Regale 8'` (**NO Voce Umana, NO Violoncello 8', NO Tremolo, NO Zimbelstern**; redundant 8'/4' flutes tucked `-3..-4.5 dB` + `-2.5 dB` @ `215 Hz` cleanup for clarity) (`20–36 kHz`, 154.2 KB, **avg SNR 51.7 dB** vs 30.1 dB in v0.2, min 48.5 dB, avg loop `0.90 s`, `wrap=0`)
* **Pedale (2 Hi-Fi banks, 6 zones `C2..E4`: `36, 41, 46, 51, 56, 64`, active bank cached in `84 KB` `.pool` SRAM):**
  * `Bank 2` (`PED SUAVE`) — **P Subbasso 16' + P Flauto 8'** (`10–14 kHz`, 68.7 KB, **avg SNR 62.0 dB**, min 61.0 dB, avg loop `1.10 s`, `wrap=0`)
  * `Bank 3` (`PED FORTE`) — **P Subbasso 16' + P Flauto 8' + P Contro Fagotto 16'** (**NO Ottava 4'**) (`13–19 kHz`, 82.0 KB, **avg SNR 59.7 dB**, min 56.0 dB, avg loop `0.96 s`, `wrap=0`)

### Hi-Fi DSP & Codec Upgrades Implemented (`v0.3.0-hifi`)
* **6-bit BRR Block-Adaptive 2nd-Order DPCM (`25 B / 32 samples = 0.78125 B/sample`):**
  * 1-byte header (`[filt:2][scale_idx:6]`, 64 fine ~1.06 dB log steps `1..2200`) + 24 payload bytes (8 groups of `4 × 6-bit -> 3 bytes`).
  * 4 shift-only integer 2nd-order predictors (`0`, `(15*p1)>>4`, `(29*p1 - 14*p2)>>4`, `(24*p1 - 9*p2)>>4`) — zero 64-bit mul, decodes a 32-sample block on demand into `v->blk[32]`.
  * **+19 to +22 dB SNR gain** over 4-bit IMA-ADPCM — eliminates audible hiss even on bright Organo Pleno mixtures/reeds.
* **Long, natural, block-aligned loops (`~0.90–1.16 s`, `wrap=0` on all 26 zones):**
  * Extracted from settled church sustain (`t >= 1.8 s`, guided by RIFF `smpl` markers), gentle circular RMS leveling (`0.72..1.38`), sample-accurate fundamental-weighted FFT cross-correlation resampled to exact 32-sample block multiples with `sr_eff` compensation (`0.00 cents` pitch error), and 3-pass fixed-point BRR loop encoding storing exact `(loop_p1, loop_p2)`.
  * Preserves exact `smpl` pitch calibration (`RANK_PURE_CENTS` for pure 3/2 fifths & 5/4 thirds) and time-aligned L/R stereo-to-mono downmix.
* **Clean, Unmuffled, Non-Clipping Cathedral Audio Path (`eng_organ.c` & `fx.c`):**
  * **100% linear voice summing** (removed per-sample `x/(1+|x|)` intermodulation distortion from `eng_organ.c`).
  * **100% transparent Swell Box bypass** when expression is open (`expr_cur >= 0.97`).
  * **Click-free ~3 ms micro-fade bank-swap handshake** (`giu_fade_div_voices`) when switching Manual or Pedale banks live.
  * **2nd-order ~215 Hz HPF** on `hall_send()` (`fx.c`) keeps dry Pedale bass deep & tight without muddying the cathedral reverb tail.
  * **+3.1 dB extra internal FDN headroom** (`1800` send scale + `HL_OUT = 5`), brighter default `G_RDAMP = 98` (was `74`), balanced default `P_REV = 54..60`.
  * **Smooth C1 soft-knee master safety limiter (`soft_limit16`)** in `fx.c` `master_out()` — 100% transparent below `-2.5 dBFS` (`±24576`), smoothly asymptotes to `±32200`, verified **zero hard clipping even on 8-note Organo Pleno + Pedale Forte at 100% MASTER**.

### SMK-37 Pro Hardware Control Mapping (`firmware/src/smk_organ.c`)
* **2×8 RGB Pads (Earthy Mascioni Palette — single-screen layout):**
  * **Row 0 (`0..7`):** `[0] M SV` (Manual Suave) · `[1] M PL` (Manual Pleno) · `[2] MAN` (Manual ON/OFF) · `[3] SPL` (Full Manual / Split Ped|Man) · `[4] —` · **`[5] S1` (`1 SUAVE`) · `[6] S2` (`2 SUAVE+PED+`) · `[7] S3` (`3 TUTTI PLENO`)**
  * **Row 1 (`8..15`):** `[8] P SV` (Pedale Suave) · `[9] P FT` (Pedale Forte) · `[10] PED` (Pedale Fixed ON / Auto-Bass indicator) · `[11] -1O` (Pedale Octave `-1 OCT` / `SAME OCT`) · `[12..13] —` · `[14] HALL` (Nave Hall) · `[15] CATH` (Cathedral Cloud)
  * **Pad LED colors:** Individual selection/toggle pads (`0..3, 8..11`) are **OFF `(0,0,0)`** when inactive and **near-white ivory with subtle earthy division tints** when active (**ochre** Manual, **umber/brown** Pedale, **terracotta** routing). The **3 Sound pads (`5..7`)** and **2 Space pads (`14..15`)** stay **dimly lit** when inactive and turn **vivid earthy tones** when active.
* **4 Faders (`0..100%` audio taper, with MIDI CC Learn in browser simulator):** `F1` Volume Geral (Swell/Expression) · `F2` Manual Volume · `F3` Pedale Volume · `F4` Reverb Mix.
* **Sustain Pedal / CC64:** **Momentary Auto-Bass Coupler** (couples lowest held manual note to Pedale; `OP_PED_OCT = 1` `SAME OCT` default for `C2..C5` priority keybed so 16' sounds `C1..C4`, toggleable to `-1 OCT` via Pad 11 or `GLOBAL`).
* **`<` / `>` Buttons:** Transpose `-1` / `+1` semitone (press both together to reset to `0`).
* **`FADER BANK`:** Toggles `FULL MANUAL` / `SPLIT PD|MN` (default split point `C3` / MIDI 48).
* **Mod Wheel:** Continuous Swell Shoe.

## 3. Key Files Map

### SMKOrgan Core (`hifi-3sounds`)
* `tools/build_hifi_bank.py` — Offline 48 kHz WAV pre-mixer & 4-bank / 26-zone **6-bit BRR** ROM builder. Emits `firmware/src/giubiasco_rom.h`. (Legacy 9-bank IMA-ADPCM builder remains at `tools/build_adpcm_bank.py` for reference.)
* `firmware/src/giubiasco_rom.h` — Auto-generated 4-bank / 26-zone 6-bit BRR ROM (422.8 KB compiled Flash, decimal literals for `mmio_check` safety) + BRR step / temperament / frequency / expression LUTs. Committed in git so other machines can build immediately without re-extracting the 4.2 GB RAR.
* `firmware/src/eng_organ.c` — 32-voice 6-bit BRR pipe organ DSP engine, `.pool` SRAM dual-bank cache manager with 3 ms micro-fade swap, Catmull-Rom resampler, linear chord summing, transparent open Swell Box, Momentary Auto-Bass Coupler, 3 Core Sounds.
* `firmware/src/fx.c` — Streamlined cathedral mixer: `org_stereo_side` dry mix, 8-line Paley FDN Stereo `NAVE HALL` / `CATHEDRAL` reverb with 2nd-order ~215 Hz bass-clearing send HPF + extra FDN headroom, 3-band stereo EQ (`eng_eq.c`), DC blocker, and `soft_limit16` soft-knee master safety limiter.
* `firmware/src/organ_app.c` — 240×240 RGB565 OLED obsidian / earthy Mascioni console UI (`HOME` with 2×2 spacious visual pipe cards + 4 fader pills `VOL/MAN/PED/REV`, `DIVISIONS`, `ACOUSTICS`, `GLOBAL`, `SAVE`, splash & toasts).
* `firmware/src/smk_organ.c` — 2×8 earthy RGB pad grid, `<`/`>` Transpose, 4 faders (`GERAL/MAN/PED/REV`), Mod Wheel swell, Momentary Auto-Bass pedal, `FADER BANK` split toggle, diagnostics.
* `firmware/src/midi_control.c` — USB MIDI routing (Ch 1 Manual, Ch 3 Pedale direct, CC 64 Momentary Auto-Bass, CC 7/11/1 Swell, CC 91 Reverb, CC 20–28 direct division/sound control).
* `web/emu/felucca_web.c` & `web/emu/smk/{index.html,worklet.js}` — Interactive SMK-37 Pro browser simulator (`C2..C5` keybed, `STOCK_PAD_MAP`, 180 ms pad debounce, multi-port MIDI deduplication, interactive 4-fader MIDI CC Learn, Spacebar / UI button Momentary Auto-Bass).
* `tests/verify_smkorgan.mjs` — Automated Node.js WASM verification (0 imports, 6 LCD captures, earthy RGB pad LED checks, all 3 Core Sounds across >2.0 s loop holds, CC64 Auto-Bass test, **100% MASTER 8-note Tutti soft-limiter stress test**, generates `build/emu/giubiasco_demo.wav`).

### Hardware-Verified Base Layer (DO NOT break!)
* `firmware/hal/*` & `firmware/loader/*` — Bare-metal SMK-37 Pro hardware drivers, startup vectors, and compile-time protected flash map (`firmware/hal/fm1_flash_map.h`).
  * **CRITICAL:** NEVER modify protected flash windows (`FL_HEAD_HI`, `FL_CAL_LO..HI` = `BTIF`/`USRTRIM`, `FL_USRRES_LO..HI` = stock rollback `USR`, `FL_KEYMAC_LO`).
* `firmware/src/felucca.c` — Single translation unit include order.
* `firmware/engines/` — Git submodule (`Felucca-Engines`, MIT; clone with `--recurse-submodules`).

## 4. Build & Verification Commands

```bash
# 0. Ensure submodule is initialized and branch is checked out
git checkout hifi-3sounds
git submodule update --init

# 1. (Optional) Rebuild 4-bank 6-bit BRR ROM from local Giubiasco_GrandOrgue folder
python3 tools/build_hifi_bank.py --sample-set <path-to-extracted-giubiasco> --report

# 2a. Build browser WASM simulator on Linux / WSL2 (with wasi-sdk-25 in ~/.wasi-sdk)
WASI_SDK="$HOME/.wasi-sdk" SMK=1 OUT=build/emu bash web/emu/build_wasi.sh

# 2b. Build browser WASM simulator on Windows (auto-detects emcc)
powershell -ExecutionPolicy Bypass -File tools/build_sim.ps1

# 3. Run automated WASM audio + Auto-Bass + 100% MASTER Limiter + LCD + pad LED test suite
node tests/verify_smkorgan.mjs

# 4. Serve interactive simulator locally (WebAudio + WebMIDI + Spacebar Auto-Bass)
python3 -m http.server -d build/emu 8790

# 5. Build real SMK-37 Pro .fwsc firmware (Linux / WSL2 x86_64)
SKIP_GEN=1 bash tools/build_fw_wsl.sh
```

## 5. Non-Negotiable Embedded Constraints (`pi32v2` Target)

1. **Freestanding C99, NO `libm`:** Never call `sinf`, `cosf`, `powf`, `expf`, `sqrtf`, etc. in `firmware/src/*.c`. Precompute tables in `tools/build_hifi_bank.py` or use inline approximations.
2. **Avoid 64-bit integer multiplies in hot loops:** The JieLi `pi32v2` core has a 64-bit multiply erratum; use single-precision `float` (`-mfprev1`) and 32-bit integers in audio DSP.
3. **Never write to flash or perform random SPI Flash XIP reads in the audio ISR:** Both active sample banks run 100% from `.pool` SRAM (`giu_ram_man`, `giu_ram_ped`). Live bank switches use the non-blocking 3 ms fade + ISR ack handshake (`giu_slot_want` / `giu_slot_loaded` / `giu_div_ack` + `RING_PUBLISH()`).
4. **Canvas rendering (`gfx.c`):** Always call `cv_begin(240u, 120u, C_BG)` before drawing each strip and `cv_blit(0u, y)` after. Keep `palette_set(2u)` in `settings_init()` so `ux.mono == 0`.
5. **MMIO checker (`tools/build.py mmio_check`):** Never put raw register addresses or hex literals matching `0x40000..0x43FFF`, `0x50000..0x51FFF`, `0x10000..0x13FFF` in `firmware/src/*.{c,h}` (always emit ROM bytes/tables in decimal).
6. **Always pass `tools/build.py --board smk37` checks** (`.ram_text` no calls, single core, Flash/RAM/pool headroom, `mmio_check`) before testing `.fwsc` in `fm1-emu` or on physical hardware.

## 6. Roadmap & Status (Next Session Checklist)

* [x] v0.1 (`main` branch): Spectral wavetable engine + browser simulator + verified `.fwsc` build.
* [x] v0.2 (`adpcm-rompler` branch): 9-bank / 57-zone 4-bit IMA-ADPCM ROMpler + OLED pipe UI + `C2..C5` priority range + 4-fader MIDI CC Learn.
* [x] **v0.3.0-hifi (`hifi-3sounds` branch) — COMPLETE & VERIFIED:**
  * [x] Offline 4-bank / 26-zone **6-bit BRR** builder (`tools/build_hifi_bank.py` → `firmware/src/giubiasco_rom.h`, 422.8 KB, **51.7–62.0 dB avg SNR**, `wrap=0` on all 26 zones, ~0.90–1.16 s loops).
  * [x] 32-voice 6-bit BRR DSP engine with 100% linear chord summing, transparent open Swell Box, click-free 3 ms micro-fade SRAM bank swaps (`eng_organ.c`).
  * [x] Cathedral mixer upgrades (`fx.c`): 2nd-order ~215 Hz reverb send HPF (tight, non-muddy bass), +3.1 dB FDN headroom, brighter `G_RDAMP=98`, smooth C1 `soft_limit16` safety limiter.
  * [x] Adapted 2×2 spacious pipe console UI (`organ_app.c`), 2×8 earthy RGB pad grid + `GERAL/MAN/PED/REV` faders (`smk_organ.c`), and browser simulator (`web/emu/smk/index.html`).
  * [x] Automated WASM verification (`tests/verify_smkorgan.mjs`) passing all 3 sounds + Auto-Bass CC64 + **100% MASTER 8-note Tutti stress test (`Peak 0.4613 / 0.5000`, zero hard clipping)**.
  * [x] Real SMK-37 Pro `.fwsc` (`build/smkorgan-smk37-v0.3.0-hifi.fwsc`) built and passing all `build.py --board smk37` checks (`610,744 / 619,520 B` Flash, `349,928 / 368,640 B` `.pool`).
* [ ] **NEXT STEP (when resuming on the other machine):** Build (`tools/build_sim.ps1` on Windows or `web/emu/build_wasi.sh` on Linux) and audition `v0.3.0-hifi` live in the browser simulator (`python3 -m http.server -d build/emu 8790`) with the SMK-37 Pro + sustain pedal! Compare brightness, bass clarity, hiss floor, loop smoothness, and Suave/Pleno balance against `adpcm-rompler`, then fine-tune voicing or EQ if desired.
* [ ] Test `.fwsc` in `joakimeriksson/fm1-emu` (SMK-37 CPU emulator).
* [ ] Hardware backup (`USRTRIM` + stock `V016`) and first physical flash test on M-VAVE SMK-37 Pro.
