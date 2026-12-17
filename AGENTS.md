# AGENTS.md — Developer & AI Agent Guide for SMKOrgan

This document provides immediate technical context for continuing development of **SMKOrgan** on any machine (including with Antigravity).

## 1. Project Goal & Hardware Target

**SMKOrgan** is a native bare-metal **pipe organ firmware** (plus interactive browser WebAssembly simulator) for the **M-VAVE SMK-37 Pro** MIDI keyboard/synthesizer, modeled on the 2008 **Mascioni pipe organ of Santa Maria Assunta in Giubiasco, Switzerland** (22 stops, 2 manuals + pedal, 3 couplers, Tremolo, Zimbelstern, Modified Tartini-Vallotti / Equal / 1/4-Comma Meantone temperaments).

* **SoC:** JieLi AC791N / WL82 (`pi32v2` 32-bit RISC, 240 MHz, single-precision hardware FPU, Clang 4.0.1 `-mcpu=r3 -mfprev1`).
* **Hardware limits (enforced by `tools/build.py`):**
  * **Flash app slot:** 581,564 B max (currently ~283 KB used, ~298 KB free).
  * **RAM `.data` + `.bss`:** 73,728 B max (currently ~47 KB used, ~26 KB free).
  * **RAM `.pool`:** 368,640 B max (currently ~321 KB used, ~47 KB free).
  * **Display:** 240×240 RGB565 LCD, rendered in two 120-row strips via `cv_begin(240u, 120u, C_BG)` / `cv_blit(0u, y)`.
  * **Audio:** 44.1 kHz stereo I2S, rendered in `CTL = 32` sample blocks inside the audio ISR.
  * **Inputs:** 37 velocity keys, 16 RGB pads, 4 faders, 8 encoders (`K1..K8`), pitch/mod wheels, sustain pedal jack, USB MIDI In/Out, USB Audio Out, TRS MIDI Out.

## 2. Key Files Map

### SMKOrgan Core (actively developed)
* `tools/extract_giubiasco.py` — Offline spectral/wavetable extractor & Mascioni 2008 acoustic baseline generator. Reads GrandOrgue `.organ` + `.wav`/`.wv` files (`--sample-set <dir>`) and emits `firmware/src/giubiasco_tables.h` (~7 KB Flash).
* `firmware/src/giubiasco_tables.h` — Auto-generated 22-stop harmonic tables (10 half-octave zones × 32 sqrt-encoded harmonics), freestanding `GIU_SIN256` / `GIU_NOTE_HZ` / `GIU_EXPR_GAIN` LUTs, temperament ratios, and 16 Setzer presets.
* `firmware/src/eng_organ.c` — 24-voice real-time pipe organ DSP engine: double-buffered 256-sample composite bandlimited wavetables in `.pool` (60 KB + 10 KB Voce Umana celeste), lip pitch-swoop, bandpass chiff noise burst, Positivo Tremolo, Zimbelstern bells, windchest sag, acoustic Swell lowpass, C/C# stereo side signal (`org_stereo_side[CTL]`).
* `firmware/src/organ_app.c` — 240×240 RGB565 Mascioni console UI (`HOME`, `STOPS`, `ACOUSTICS`, `GLOBAL`, `SAVE`, splash screen, toast overlays).
* `firmware/src/smk_organ.c` — SMK-37 Pro hardware control mapping (3 RGB pad banks via `KNOB BANK`, 4 faders, Mod Wheel swell, Sustain/Next-Setzer pedal, `FADER BANK` split cycling, `<`/`>` preset steppers, hardware diagnostics).
* `firmware/src/midi_control.c` — USB MIDI routing (Ch 1 GO, Ch 2 Positivo, Ch 3 Pedale C2–G4 & C1–B1, CC 7/11/1 Swell, CC 64 Sustain, CC 91 Reverb, CC 20–47 direct stops/couplers/accessories).
* `firmware/src/fx.c` — Master mixer, stereo side mix (`org_stereo_side`), 8-line Paley FDN Stereo Hall/Cloud reverb, 3-band EQ, DC blocker.
* `web/emu/felucca_web.c` & `web/emu/smk/{index.html,worklet.js}` — Interactive SMK-37 Pro browser simulator compiling the exact C firmware into a zero-import WebAssembly module.
* `tests/verify_smkorgan.mjs` — Automated Node.js WASM verification (boot, 0 imports, LCD framebuffer PNG capture, pad LEDs, 6 presets stereo RMS/peak/reverb tail check, generates `build/emu/giubiasco_demo.wav`).

### Hardware-Verified Base Layer (DO NOT break!)
* `firmware/hal/*` & `firmware/loader/*` — Bare-metal SMK-37 Pro hardware drivers, startup vectors, and compile-time protected flash map (`firmware/hal/fm1_flash_map.h`).
  * **CRITICAL:** NEVER modify protected flash windows (`FL_HEAD_HI`, `FL_CAL_LO..HI` = `BTIF`/`USRTRIM`, `FL_USRRES_LO..HI` = stock rollback `USR`, `FL_KEYMAC_LO`).
* `firmware/src/felucca.c` — Single translation unit include order.
* `firmware/engines/` — Git submodule (`Felucca-Engines`, MIT; clone with `--recurse-submodules`).

## 3. Build & Verification Commands

```powershell
# 1. Regenerate spectral tables (optional: add --sample-set "<path>" --report)
python tools/extract_giubiasco.py

# 2. Build interactive browser simulator (Windows, auto-detects emcc)
powershell -ExecutionPolicy Bypass -File tools/build_sim.ps1

# 3. Run automated WASM audio + stereo + LCD + pad LED test suite
node tests/verify_smkorgan.mjs

# 4. Serve interactive simulator locally (WebAudio + WebMIDI)
python -m http.server -d build/emu 8790

# 5. Build real SMK-37 Pro .fwsc firmware (via WSL2 Ubuntu or Linux x86_64)
wsl -d Ubuntu-24.04 -- bash /mnt/x/Rafael/Documents/SMKOrgan/tools/build_fw_wsl.sh
```

## 4. Non-Negotiable Embedded Constraints (`pi32v2` Target)

1. **Freestanding C99, NO `libm`:** Never call `sinf`, `cosf`, `powf`, `expf`, `sqrtf`, etc. in `firmware/src/*.c`. Precompute tables in `tools/extract_giubiasco.py` or use inline approximations (`po_invsqrtf`, `GIU_SIN256`).
2. **Avoid 64-bit integer multiplies in hot loops:** The JieLi `pi32v2` core has a 64-bit multiply erratum; use single-precision `float` and 32-bit integers in audio DSP.
3. **Never write to flash or run heavy loops in the audio ISR:** Composite wavetables rebuild in `org_set*` / `org_adv_poll()` (main loop) into the inactive double-buffer slot and flip `giu_wt_idx[div]` atomically with `RING_PUBLISH()`.
4. **Canvas rendering (`gfx.c`):** Always call `cv_begin(240u, 120u, C_BG)` before drawing each strip and `cv_blit(0u, y)` after. Keep `palette_set(2u)` (non-greyscale) in `settings_init()` so `ux.mono == 0` and text renders in full RGB565 color.
5. **MMIO checker (`tools/build.py mmio_check`):** Never put raw register addresses or hex literals matching `0x40000..0x43FFF`, `0x50000..0x51FFF`, `0x10000..0x13FFF` in `firmware/src/*.{c,h}` (emit bitmasks as decimal in generated headers like `giubiasco_tables.h`).
6. **Always pass `tools/build.py --board smk37` checks** (`.ram_text` no calls, single core, Flash/RAM/pool headroom, `mmio_check`) before testing `.fwsc` in `fm1-emu` or on physical hardware.

## 5. Next Roadmap Items

* [x] Run `tools/extract_giubiasco.py --sample-set "<local Giubiasco GrandOrgue path>" --report` — **DONE** (22/22 real Mascioni 2008 stops, 217 half-octave zones, measured Tartini-Vallotti temperament, Voce Umana 8' G3/MIDI 55 +3.53 Hz @ A4 beat curve, Positivo 5.08 Hz Tremolo, and real Zimbelstern bell pitches baked into `firmware/src/giubiasco_tables.h`).
* [ ] Listening evaluation & voicing fine-tuning in the browser simulator with physical SMK-37 Pro connected over WebMIDI.
* [ ] Test `build/smkorgan-smk37.fwsc` in `joakimeriksson/fm1-emu` (SMK-37 CPU emulator).
* [ ] Add optional attack-transient / chiff spectral shaping tables per pipe family (Principal, Flute, String, Reed) using remaining Flash budget (~298 KB free).
* [ ] Hardware backup (`USRTRIM` + stock `V016`) and first physical flash test on M-VAVE SMK-37 Pro.
