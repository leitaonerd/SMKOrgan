# Credits

**SMKOrgan (Giubiasco Mascioni 2008 Pipe Organ)** is built on the bare-metal M-VAVE SMK-37 Pro firmware & browser emulator foundation from [OrganVave](https://github.com/ruppert/organvave) (Guilherme Ruppert), [Felucca](https://github.com/hugelton/Felucca) (Leo Kuroshita, Hügelton Instruments), [fm1-to-smk37](https://github.com/genkigenki/fm1-to-smk37) (M. Geisler / genkigenki), and [Felucca SMK](https://github.com/ChanceTheMaker/felucca-smk) (Chance Roth), all under GPL-3.0. Its pipe organ stop disposition and temperament are modeled after the 2008 Mascioni pipe organ in Chiesa Santa Maria Assunta, Giubiasco (Switzerland), documented and sampled for GrandOrgue by Piotr Grabowski.

Upstream credits retained below:

Felucca is Leo Kuroshita's ([@kurogedelic](https://github.com/kurogedelic), [Hügelton Instruments](https://hugelton.com)). It uses and
thanks the work below; each keeps its own licence (see [LICENSE](LICENSE), [LICENSING.md](LICENSING.md) and [LICENSES/](LICENSES/)).
OrganVave (Guilherme Ruppert) is built on FMini-1 and Felucca with Felucca's other engines, its sample sets and its
second core taken out; the credits for those parts stay below, marked "(Felucca: not in this firmware)".

- OrganVave's organ and rotary speaker (in development, ORGAN.md) are ported from [setBfree](https://github.com/pantherb/setBfree)
  by Fredrik Kilander, Robin Gareus, Ken Restivo and Will Panther (GPL-2.0-or-later): its tone generator, keys and buses,
  tapering and crosstalk, envelopes and key click, percussion, scanner vibrato / chorus, preamp curve and the rotary speaker
  `whirl.c`, rewritten in integer C with the same algorithms and data; the derived files keep its copyright notices. setBfree's
  rotary cites, and its constants come from: J. Herrera, C. Hanson, J. S. Abel, "Discrete Time Emulation of the Leslie
  Speaker", AES 127th Convention, 2009 (speeds and time constants); J. Smith, S. Serafin, J. Abel, D. Berners, "Doppler
  simulation and the Leslie", DAFx-02, 2002 (the horn's angle-dependent impulse responses, read off a figure by setBfree's
  author)
- The drive's type EXTREME (0.11.0) is setBfree's own overdrive, `b_overdrive/overdrive.c` (GPL-2.0-or-later; the same authors),
  in single precision: its curve, sag, feedback, the two one-poles, the 33-tap interpolation and decimation filters
  (`tests/drive_orig_ref.h` and `tools/gen_drive_tables.py` copy its filter definitions) and its default constants. The DC
  blocker after it is OrganVave's (setBfree's has none).
- The equaliser's filters (0.5.0) use the formulas of Robert Bristow-Johnson's "Cookbook formulae for audio EQ biquad filter
  coefficients" (a published recipe, no code taken), evaluated by `tools/gen_eq_tables.py`
- The splash picture is the owner's

- **[Hügelton Instruments](https://hugelton.com)** (Leo Kuroshita, [@kurogedelic](https://github.com/kurogedelic)):
  Felucca itself; (not in this firmware: the PHASE engine's waveforms (a C port of the oscillator of
  [CrispyZebra](https://github.com/hugelton/CrispyZebra), GPL-3.0); the DRUM voices and kits; the Hügelton Sample
  Pack, the drum samples, GPL-3.0-only); the [Fukiai](https://github.com/hugelton/Fukiai) icon
  font ([MIT](LICENSES/MIT-Fukiai.txt)); the shared DSP helpers of the ANALOG, LOFI, TRIO, WHEEL and NOISE engines
  ([Felucca-Engines](https://github.com/hugelton/Felucca-Engines), [MIT](LICENSES/MIT-Felucca-Engines.txt))
- Fonts: [Inter Tight](https://github.com/rsms/inter-tight) by The Inter Project Authors, [SIL OFL 1.1](LICENSES/OFL-InterTight.txt);
  the browser emulator's labels: [DotGothic16](https://github.com/fontworks-fonts/DotGothic16) by The DotGothic16 Project Authors, [SIL OFL 1.1](LICENSES/OFL-DotGothic16.txt)
- (Felucca: not in this firmware) Samples: [Versilian Studios](https://versilian-studios.com/) [VSCO-2 Community Edition](https://github.com/sgossner/VSCO-2-CE) and [VCSL](https://github.com/sgossner/VCSL), CC0 1.0: the SAMPLE sets, also SLICE's PIANO and PIANO HD
- (Felucca: not in this firmware) VOICE engine: after [klattsch](https://github.com/tgies/klattsch) by Tony Gies (MIT); formant data from Klatt (1980) and Hillenbrand et al. (1995)
- (Felucca: not in this firmware) PHYS engine: models ported from [DaisySP](https://github.com/electro-smith/DaisySP) by Electrosmith and Emilie Gillet (MIT) and from Emilie Gillet's [eurorack](https://github.com/pichenettes/eurorack) code (MIT)
- (Felucca: not in this firmware) FM6 engine: msfa from [Dexed](https://github.com/asb2m10/dexed) by Google Inc. and Pascal Gauthier (Apache-2.0)
- Guilherme Ruppert: FMini-1 (the FMUG engine, its app and editor: not in this firmware since 0.1.0) and organvave. FMUG filter (FMini-1 1.7.0): the Minimoog ladder's calibration (the singing pitch against the corner, the feedback lag pole, the critical loop gain,
  the cutoff and emphasis dials) read from the circuit notes of [CA-72](https://github.com/idlefoundry/ca-72) by idlefoundry (GPL-3.0-or-later); the
  integer implementation (tools/fmug_filter.py, firmware/src/eng_fmug.c) is written for this firmware
- SMK-37 port (`BOARD_SMK37`, [SMK37.md](SMK37.md)): the board layer of M. Geisler's ([genkigenki](https://github.com/genkigenki))
  SMK-37 target for Felucca (genkigenki/Felucca, branch `smk37`, hugelton/Felucca#237, GPL-3.0: `hal/smk_input.h`,
  `hal/smk_compat.h`, `hal/fm1_flash_map.h`, the SMK parts of the flash driver, the LCD, the pad LEDs, the update path,
  the build, the installers and their tests), applied by hand; the porting kit
  [fm1-to-smk37](https://github.com/genkigenki/fm1-to-smk37) (its guide and setup-file template, CC BY-NC 4.0) for the
  method and `smk37-port.yaml`. The SMK-37 hardware facts in that layer build on [FM-1-RE](https://github.com/AL-255/FM-1-RE)
  (AL-255) and [kagaimiq](https://github.com/kagaimiq)'s JieLi tools.
- (Felucca: not in this firmware) Second core: its start, mailbox and guards from [X0X](https://github.com/charlesvestal/fm1-x0x) by [charlesvestal](https://github.com/charlesvestal)
  with the dual-core findings of [Melodee](https://github.com/keremimo/melodee) by [keremimo](https://github.com/keremimo); its audio split,
  measurements and hardening after [Jangada](https://github.com/zednaked/jangada) by [zednaked](https://github.com/zednaked) (all GPL-3.0)
- Browser emulator: after [X0X](https://github.com/charlesvestal/fm1-x0x) by [charlesvestal](https://github.com/charlesvestal) (GPL-3.0), a Felucca fork whose browser build showed the way
- Package format and boot files: [JieLi AC79 SDK](https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK) ([Apache-2.0](LICENSES/Apache-2.0.txt); three of its files are in every package, none in this tree)
- Contributions: [keremimo](https://github.com/keremimo) (white-key scales, #2), [ChanceTheMaker](https://github.com/ChanceTheMaker)
  (TRS MIDI, bend, sustain and clock, palettes, favourites, editor display settings: #8, #10, #11, #12),
  [andreahaku](https://github.com/andreahaku) (sample recording and trim, #29; SLICE manual slices and tests, #27, #22),
  [spinkham](https://github.com/spinkham) (the boot fix for 0.9 projects, #111; the emulator's MIDI knobs, #182),
  [ugai](https://github.com/ugai) (the Try page's horizontal knob drag, #240),
  [zednaked](https://github.com/zednaked) (ratchets, #100),
  [jasonpersinger](https://github.com/jasonpersinger) (the ROOM reverb click fix, #121),
  [renebohne](https://github.com/renebohne) (MIDI Program Change, #179),
  [gospodindilly-ops](https://github.com/gospodindilly-ops) (the second core, #247)
- Drive (0.9.24 .. 0.9.29; the type was removed in 0.9.30, the credit is kept for its history): TUBE SCREAM inspired by [TS-808-Ultra](https://github.com/JamesStubbsEng/TS-808-Ultra)
  by James Stubbs (GPL-3.0; its diode-clipper and tone-stage behaviour, fitted here as tanh curves: no code copied)
- Drive (0.9.24 .. 0.9.29; removed in 0.9.30): TUBE PREAMP inspired by [ValveLord](https://github.com/D4p0up/ValveLord) by D4p0up (a 12AU7 overdrive circuit; the
  repository has schematics and PCB only, no licence and no code: only the circuit's topology was used as a reference)
- Drive, TIGHT TUBE (0.9.41): the 12AX7's plate curves from Norman Koren's triode model ("Improved VT models for SPICE simulations",
  Glass Audio, 1996; the published equations and the 12AX7 parameters mu 100, ex 1.4, kG1 1060, kp 600, kvb 300), solved on the load
  line in `tools/gen_drive_tables.py`: equations only, no code. SCREAMER follows the well-known topology of the classic green
  mid-boost overdrive pedal (an op-amp stage with a 720 Hz leg), without its diodes: no code or schematic copied.
