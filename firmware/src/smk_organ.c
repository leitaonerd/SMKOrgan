/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 SMKOrgan Contributors (Giubiasco Mascioni 2008 Pipe Organ)
 * Built on the SMK-37 Pro board layer of genkigenki/fm1-to-smk37 & OrganVave (GPL-3.0-only). */
/* SMK-37 Pro Hardware Control Mapping for Giubiasco v0.2 ADPCM Pipe Organ (smk_organ.c).
 *
 * 2 x 8 RGB Pad Grid (single-screen layout — no pad bank switching needed!):
 *
 *   Row 0 (pads 0..7):
 *     [0: GO Suave] [1: GO Medio] [2: GO Tutti]  | [3: AX Suave] [4: AX Medio] [5: AX Tutti] | [6: S1 Suave ] [7: S2 Solo/Ped]
 *   Row 1 (pads 8..15):
 *     [8: PD Flaut] [9: PD Sub+F] [10: PD Tutti] | [11: GO ON  ] [12: AX ON  ] [13: PD ON  ] | [14: S3 Medio] [15: S4 Tutti  ]
 *
 * Earthy Palette:
 *   - Individual selection pads (0..5, 8..13): OFF (0,0,0) when inactive; warm near-white ivory
 *     when active with 3 subtle earthy tints:
 *       GO I  = Ochre-Ivory       (114, 98, 66)
 *       AX II = Dark-Orange-Ivory (120, 86, 62)
 *       PED   = Brown/Umber-Ivory (104, 84, 70)
 *   - 4 Global Scene pads (6, 7, 14, 15): dimly lit in the earthy palette when inactive,
 *     vivid earthy tones when active!
 *
 * Other Controls:
 *   - 4 Faders (soft takeover):
 *       F1 Geral (Swell/Expression), F2 Grande Organo I Volume, F3 Auxiliar II Volume, F4 Pedale Volume.
 *   - Mod Wheel: smooth continuous Swell Shoe.
 *   - Sustain Pedal Jack: Momentary Auto-Bass Coupler (GO -> Pedale, 1 octave down).
 *   - < / > Buttons: Transpose -1 / +1 semitone (press both together to reset to 0).
 *   - FADER BANK: cycles Keyboard Routing (LAYER GO+AUX -> SPLIT GO|AUX -> SPLIT PED|MAN).
 *   - KNOB BANK + FADER BANK together: live SMK-37 hardware diagnostics screen.
 */
#ifndef SMK_ORGAN_C
#define SMK_ORGAN_C

static uint8_t smk_diag;
static uint8_t smk_ftake = 1;

static uint32_t smk_len(const char *s)
{
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}
static char *smk_cpy(char *d, const char *s)
{
    char *o = d;
    while ((*o++ = *s++) != 0) ;
    return d;
}
static char *smk_cat(char *d, const char *s)
{
    smk_cpy(d + smk_len(d), s);
    return d;
}

/* ------------------------------------------------------------------ pads --- */
static void smk_pad_midi(uint32_t p, uint32_t v)
{
    uint32_t n = SMK_PAD_NOTE(p);
    if (v)
        smk_out_ui(0x09u | ((0x90u | SMK_PAD_CH) << 8) | (n << 16) | (v << 24));
    else
        smk_out_ui(0x08u | ((0x80u | SMK_PAD_CH) << 8) | (n << 16));
}

static void smk_pads_in(void)
{
    int32_t e;
    smk_pad_cmd = 1;
    while ((e = smk_padcmd_take()) >= 0) {
        uint32_t p = (uint32_t)e >> 8;
        if (p < SMK_NPAD)
            smk_pad_midi(p, (uint32_t)e & 0x7Fu);
        if (!(e & 0x7Fu) || p >= SMK_NPAD)
            continue;

        if (p <= 2u) {
            /* Row 0 cols 0..2: Grande Organo I level (Suave / Medio / Tutti) */
            static const char *const GL[3] = {"GO: Flauto camino", "GO: Prin+Fl+Gamba", "GO: TUTTI"};
            org_set(OP_GO_LVL, p);
            if (!org_patch[OP_GO_ON])
                org_set(OP_GO_ON, 1u);
            oa_flash_low(GL[p]);
        } else if (p >= 3u && p <= 5u) {
            /* Row 0 cols 3..5: Manual Auxiliar II level (Suave / Medio / Tutti) */
            static const char *const AL[3] = {"AUX: Bord+Flauto 4'", "AUX: Cornet Barocco", "AUX: TUTTI"};
            uint32_t lv = p - 3u;
            org_set(OP_AUX_LVL, lv);
            if (!org_patch[OP_AUX_ON])
                org_set(OP_AUX_ON, 1u);
            oa_flash_low(AL[lv]);
        } else if (p >= 8u && p <= 10u) {
            /* Row 1 cols 0..2: Pedale level (Flauto / Sub+Flauto / Sub+Fl+Fagotto) */
            static const char *const PL[3] = {"PED: Flauto 8'", "PED: Subbasso+Fl", "PED: Sub+Fl+Fagotto"};
            uint32_t lv = p - 8u;
            org_set(OP_PED_LVL, lv);
            oa_flash_low(PL[lv]);
        } else if (p == 11u) {
            /* Row 1 col 3: Grande Organo I ON/OFF */
            uint32_t nv = org_patch[OP_GO_ON] ? 0u : 1u;
            org_set(OP_GO_ON, nv);
            oa_flash_low(nv ? "GRANDE ORGANO: ON" : "GRANDE ORGANO: OFF");
        } else if (p == 12u) {
            /* Row 1 col 4: Manual Auxiliar II ON/OFF */
            uint32_t nv = org_patch[OP_AUX_ON] ? 0u : 1u;
            org_set(OP_AUX_ON, nv);
            oa_flash_low(nv ? "AUXILIAR II: ON" : "AUXILIAR II: OFF");
        } else if (p == 13u) {
            /* Row 1 col 5: Pedale ON/OFF (when OFF, Sustain Pedal still engages momentary Auto-Bass!) */
            uint32_t nv = org_patch[OP_PED_ON] ? 0u : 1u;
            org_set(OP_PED_ON, nv);
            oa_flash_low(nv ? "PEDALE: FIXO ON" : "PEDALE: SO NO PEDAL");
        } else {
            /* Right 2x2 Global Scenes: P6=Scene 0, P7=Scene 1, P14=Scene 2, P15=Scene 3 */
            uint32_t sc = (p == 6u) ? 0u : (p == 7u) ? 1u : (p == 14u) ? 2u : 3u;
            oa_apply_scene(sc);
        }
        ui_touched();
    }
}

static void smk_pad_leds(void)
{
    uint32_t i;
    uint8_t go_on  = org_patch[OP_GO_ON];
    uint8_t aux_on = org_patch[OP_AUX_ON];
    uint8_t ped_on = org_patch[OP_PED_ON];
    uint8_t ped_eff = (uint8_t)(ped_on || org_sustain);
    uint8_t go_lv  = org_patch[OP_GO_LVL]  % 3u;
    uint8_t aux_lv = org_patch[OP_AUX_LVL] % 3u;
    uint8_t ped_lv = org_patch[OP_PED_LVL] % 3u;
    uint8_t sc     = org_patch[OP_SCENE];

    /* 1. Grande Organo I (pads 0..2): OFF when unselected, Warm Ochre-Ivory on selected level */
    for (i = 0u; i < 3u; i++) {
        if (go_lv == i)
            padled_set(i, 122u, 106u, 72u);   /* near-white with ochre accent */
        else
            padled_set(i, 0u, 0u, 0u);
    }

    /* 2. Manual Auxiliar II (pads 3..5): OFF when unselected, Warm Burnt-Orange-Ivory on selected level */
    for (i = 0u; i < 3u; i++) {
        if (aux_lv == i)
            padled_set(3u + i, 128u, 90u, 64u); /* near-white with dark-orange accent */
        else
            padled_set(3u + i, 0u, 0u, 0u);
    }

    /* 3. Pedale (pads 8..10): OFF when unselected, Warm Umber/Brown-Ivory on selected level (always shows armed bass!) */
    for (i = 0u; i < 3u; i++) {
        if (ped_lv == i)
            padled_set(8u + i, 108u, 86u, 72u); /* near-white with warm brown accent */
        else
            padled_set(8u + i, 0u, 0u, 0u);
    }

    /* 4. Bottom-middle 3 pads (11..13): Division ON/OFF (OFF when muted, division ivory when active) */
    if (go_on)       padled_set(11u, 122u, 106u, 72u); else padled_set(11u, 0u, 0u, 0u);
    if (aux_on)      padled_set(12u, 128u,  90u, 64u); else padled_set(12u, 0u, 0u, 0u);
    if (ped_eff)     padled_set(13u, 108u,  86u, 72u); else padled_set(13u, 0u, 0u, 0u);

    /* 5. Right 2x2 Global Scene pads (6, 7, 14, 15):
     *    Always dimly lit in earthy palette when inactive; vivid earthy tones when active! */
    /* P6: Scene 1 (Suave Geral) -> Vivid Warm Ochre */
    if (sc == 0u) padled_set(6u,  145u, 98u, 12u); else padled_set(6u,  18u, 12u, 2u);
    /* P7: Scene 2 (GO Suave + Aux Medio + Ped Tutti) -> Vivid Dark Orange / Terracotta */
    if (sc == 1u) padled_set(7u,  155u, 58u,  6u); else padled_set(7u,  19u,  7u, 1u);
    /* P14: Scene 3 (Medio Geral) -> Vivid Warm Sienna / Copper-Brown */
    if (sc == 2u) padled_set(14u, 128u, 62u, 16u); else padled_set(14u, 16u,  8u, 2u);
    /* P15: Scene 4 (Tutti Geral) -> Vivid Deep Burnt Rust / Mahogany */
    if (sc == 3u) padled_set(15u, 158u, 26u,  4u); else padled_set(15u, 20u,  3u, 1u);
}

/* ---------------------------------------------------------------- faders --- */
static void smk_fader_set(uint32_t f, uint32_t v)
{
    char m[32];
    if (f == 0u) {
        /* Fader 1: Volume Geral / Swell (top = 0 dB open, bottom = -30 dB closed) */
        uint32_t ex = ((127u - v) * 60u + 63u) / 127u;
        org_set(OP_EXPR, ex);
        smk_cpy(m, "GERAL: ");
        fmt_fix(m + smk_len(m), (int32_t)(v * 100u / 127u), 0);
        smk_cat(m, "%");
    } else if (f == 1u) {
        /* Fader 2: Grande Organo I Volume (0..100%) */
        uint32_t bal = (v * 100u + 63u) / 127u;
        org_set(OP_GO_BAL, bal);
        smk_cpy(m, "GRANDE ORG: ");
        fmt_fix(m + smk_len(m), (int32_t)bal, 0);
        smk_cat(m, "%");
    } else if (f == 2u) {
        /* Fader 3: Manual Auxiliar II Volume (0..100%) */
        uint32_t bal = (v * 100u + 63u) / 127u;
        org_set(OP_AUX_BAL, bal);
        smk_cpy(m, "AUXILIAR II: ");
        fmt_fix(m + smk_len(m), (int32_t)bal, 0);
        smk_cat(m, "%");
    } else {
        /* Fader 4: Pedale Volume (0..100%) */
        uint32_t bal = (v * 100u + 63u) / 127u;
        org_set(OP_PED_BAL, bal);
        smk_cpy(m, "PEDALE: ");
        fmt_fix(m + smk_len(m), (int32_t)bal, 0);
        smk_cat(m, "%");
    }
    oa_flash_low(m);
}

static void smk_master_out(void)
{
    static int32_t last = -1;
    int32_t c = smk_master >> 3;
    if (c > 127) c = 127;
    if (c != last) {
        if (last >= 0) smk_out_cc(SMK_CC_KNOB0, (uint32_t)c);
        last = c;
    }
}

static void smk_faders(void)
{
    static uint8_t last[4], out[4], out_set;
    uint32_t i;
    if (fm1_in.frames < 120u)
        return;
    if (!out_set) {
        for (i = 0u; i < 4u; i++)
            out[i] = (uint8_t)fm1_in.fader[i];
        out_set = 1u;
    }
    for (i = 0u; i < 4u; i++) {
        uint32_t v = fm1_in.fader[i];
        if (v != out[i]) {
            out[i] = (uint8_t)v;
            smk_out_cc(SMK_CC_FADER0 + i, v);
        }
        if (smk_ftake) {
            last[i] = (uint8_t)v;
            continue;
        }
        if (v == last[i])
            continue;
        last[i] = (uint8_t)v;
        smk_fader_set(i, v);
        ui_touched();
    }
    smk_ftake = 0u;
}

/* ----------------------------------------------------- wheels and pedal --- */
static void smk_wheels(void)
{
    enum { DEAD = 12, MOD_LO = 485, MOD_HI = 615 };
    static int32_t mlo, mhi, last_mw = -1;
    int32_t m = fm1_in.wheel[1], mw;
    if (fm1_in.frames < 150u)
        return;
    if (!mhi) {
        mlo = m < MOD_LO ? m : MOD_LO;
        mhi = m > MOD_HI ? m : MOD_HI;
    }
    if (m < mlo) mlo = m;
    if (m > mhi) mhi = m;
    mw = mhi - m <= DEAD ? 0 : (mhi - m - DEAD) * 127 / (mhi - mlo - DEAD > 1 ? mhi - mlo - DEAD : 1);
    if (mw < 0) mw = 0;
    if (mw > 127) mw = 127;
    if (last_mw < 0) {
        last_mw = mw;
        return;
    }
    if (mw != last_mw && (mw - last_mw >= 2 || last_mw - mw >= 2)) {
        last_mw = mw;
        org.swell = (uint16_t)(((127 - mw) * 32768 + 63) / 127);
        ui_touched();
    }
}

static uint8_t smk_ped_down;
static void smk_pedal(void)
{
#if FELUCCA_WEB
    return; /* In browser simulator, Spacebar / UI button / WebMIDI CC64 drive Auto-Bass directly */
#else
    uint32_t raw = fm1_in.pedal;
    if (fm1_in.frames < 200u)
        return;
    if (!smk_ped_down) {
        if (smk_ped_rev ? raw > 700u : raw < 300u) {
            smk_ped_down = 1u;
            if (smk_ped_fn)
                oa_preset(1); /* Optional foot piston mode: step scenes */
            else
                org_sustain_on(); /* Default: Momentary Auto-Bass Pedale Coupler! */
            ui_touched();
        }
    } else if (smk_ped_rev ? raw < 300u : raw > 700u) {
        smk_ped_down = 0u;
        if (!smk_ped_fn)
            org_sustain_up();
    }
#endif
}

static void smk_pedal_boot(void)
{
    uint32_t raw = fm1_in.pedal;
    if (raw < 300u)
        smk_ped_rev = 1u;
    else if (raw > 700u)
        smk_ped_rev = 0u;
    smk_ped_down = 0u;
    org_sustain = 0u;
}

/* --------------------------------------------------------------- buttons --- */
static void smk_transpose_step(int32_t dir)
{
    char m[32];
    int32_t tr = TSEL->p[P_TRANS];
    if (dir == 0)
        tr = 0;
    else
        tr = clamp(tr + dir, -12, 12);
    TSEL->p[P_TRANS] = (int16_t)tr;
    panic_req |= 1u;
    smk_cpy(m, "TRANSPOSE: ");
    if (tr > 0) smk_cat(m, "+");
    fmt_int(m + smk_len(m), tr);
    smk_cat(m, " st");
    oa_flash(m);
}

static uint32_t smk_buttons(uint32_t pressed)
{
    static uint32_t prev;
    static uint8_t combo, tr_combo;
    uint32_t b = fm1_in.buttons, up = prev & ~b;

    /* KNOB BANK + FADER BANK -> hardware diagnostics */
    if ((pressed & 3u) && (b & 3u) == 3u) {
        smk_diag = (uint8_t)!smk_diag;
        combo = 1u;
    }
    if (!combo && ((up >> SMK_BTN_KNOB_BANK) & 1u)) {
        /* Quick toggle between Pedale ON / Momentary-only */
        uint32_t nv = org_patch[OP_PED_ON] ? 0u : 1u;
        org_set(OP_PED_ON, nv);
        oa_flash(nv ? "PEDALE: FIXO ON" : "PEDALE: SO NO PEDAL");
    }
    if (!combo && ((up >> SMK_BTN_FADER_BANK) & 1u)) {
        uint32_t nm = (org_patch[OP_SPLIT_MODE] + 1u) % 3u;
        char m[32];
        org_set(OP_SPLIT_MODE, nm);
        panic_req |= 1u;
        smk_cpy(m, "KEYS: ");
        smk_cat(m, SPLIT_NAMES[nm]);
        oa_flash(m);
    }
    if (!(b & 3u))
        combo = 0u;

    /* < and > buttons: Transpose -1 / +1 semitone (press both together -> reset 0) */
    if ((pressed & 12u) && (b & 12u) == 12u) {
        smk_transpose_step(0);
        tr_combo = 1u;
    }
    if (!tr_combo && ((up >> SMK_BTN_LEFT) & 1u))
        smk_transpose_step(-1);
    if (!tr_combo && ((up >> SMK_BTN_RIGHT) & 1u))
        smk_transpose_step(1);
    if (!(b & 12u))
        tr_combo = 0u;

    prev = b;
    return pressed & ~0xFu;
}

static void smk_btn_leds(void)
{
    fm1_led_key(SMK_BTN_KNOB_BANK, org_patch[OP_PED_ON] != 0u);
    fm1_led_key(SMK_BTN_FADER_BANK, org_patch[OP_SPLIT_MODE] != 0u);
    fm1_led_key(SMK_BTN_LEFT, TSEL->p[P_TRANS] < 0);
    fm1_led_key(SMK_BTN_RIGHT, TSEL->p[P_TRANS] > 0);
}

/* ----------------------------------------------------------- diagnostics --- */
static char *smk_num(char *m, uint32_t v)
{
    fmt_fix(m + smk_len(m), (int32_t)v, 0);
    return m;
}
static char *smk_hex(char *m, uint32_t v, uint32_t digits)
{
    static const char H[] = "0123456789ABCDEF";
    char *o = m + smk_len(m);
    while (digits--)
        *o++ = H[(v >> (4u * digits)) & 15u];
    *o = 0;
    return m;
}

static uint32_t smk_sig(void)
{
    return smk_diag ? fm1_in.frames : 0u;
}

static void smk_draw(void)
{
    char m[64];
    uint32_t i, y = 10;
    const uint16_t BG = RGB565(0x00, 0x00, 0x00);
    if (!smk_diag)
        return;
    cv_rect(0, 0, 240, 240, BG);
    ctext(120, y, &AF_M, "SMKORGAN v0.2 DIAG", C_GOLD, BG);
    y += AF_M.h + 6;
    m[0] = 0;
    ltext(6, y, &AF_X, smk_hex(smk_cpy(m, "KEYS "), (uint32_t)(fm1_in.keys >> 32), 2), C_CREAM, BG);
    ltext(6 + text_w(&AF_X, m), y, &AF_X, smk_hex(smk_cpy(m, ""), (uint32_t)fm1_in.keys, 8), C_CREAM, BG);
    y += AF_X.h + 4;
    smk_cpy(m, "FADERS ");
    for (i = 0u; i < 4u; i++) { smk_num(m, fm1_in.fader[i]); smk_cat(m, " "); }
    ltext(6, y, &AF_X, m, C_CREAM, BG);
    y += AF_X.h + 4;
    smk_cpy(m, "PITCH "); smk_num(m, fm1_in.wheel[0]);
    smk_cat(m, "  MOD "); smk_num(m, fm1_in.wheel[1]);
    smk_cat(m, "  PED "); smk_num(m, fm1_in.pedal);
    ltext(6, y, &AF_X, m, C_CREAM, BG);
    y += AF_X.h + 4;
    smk_hex(smk_cpy(m, "BTN "), fm1_in.buttons, 5);
    smk_cat(m, "  MSTR "); smk_num(m, (uint32_t)smk_master);
    ltext(6, y, &AF_X, m, C_CREAM, BG);
    y += AF_X.h + 4;
    smk_cpy(m, "CPU "); smk_num(m, (song.cpu_q8 * 100u) >> 8);
    smk_cat(m, "%  ROM "); smk_num(m, GIU_ROM_BYTES / 1024u);
    smk_cat(m, "KB  FL "); smk_cat(m, flash_ok ? "OK" : "OFF");
    ltext(6, y, &AF_X, m, C_CREAM, BG);
    y += AF_X.h + 12;
    ctext(120, y, &AF_X, "KNOB BANK + FADER BANK: close", C_GOLD, BG);
}

/* ----------------------------------------------------------------- hooks --- */
static void smk_frame(void)
{
    smk_master_out();
    smk_pads_in();
    smk_faders();
    smk_wheels();
    smk_pedal();
    smk_pad_leds();
}

static void smk_poll(void)
{
    smk_pads_in();
    smk_wheels();
    smk_pedal();
}

#endif /* SMK_ORGAN_C */
