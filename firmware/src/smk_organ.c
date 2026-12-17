/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 SMKOrgan Contributors (Giubiasco Mascioni 2008 Pipe Organ)
 * Built on the SMK-37 Pro board layer of genkigenki/fm1-to-smk37 & OrganVave (GPL-3.0-only). */
/* SMK-37 Pro Hardware Control Mapping for Giubiasco Pipe Organ (smk_organ.c).
 *
 *  - 16 RGB Pads (3 banks cycled via KNOB BANK):
 *      Bank 0 (GO + ACC):  Pads 1-10 Grande Organo stops (gold), 11-13 Couplers I/II, I/P, II/P (cyan),
 *                          14 Tremolo (purple), 15 Zimbelstern (white-gold), 16 TUTTI (red).
 *      Bank 1 (POS + PED): Pads 1-8 Positivo Tergale stops (emerald), 9-12 Pedale stops (blue),
 *                          13-15 Couplers (cyan), 16 TUTTI (red).
 *      Bank 2 (SETZER):    Pads 1-16 recall all 16 Giubiasco Setzer registrations directly!
 *  - 4 Faders (soft takeover):
 *      F1 Expression/Swell, F2 Church Reverb Mix, F3 Church Reverb Size, F4 Pipe Chiff/Air.
 *  - Mod Wheel: smooth continuous Swell Shoe (expression).
 *  - Pedal Jack: Sustain or Next Setzer piston (configured in GLOBAL).
 *  - FADER BANK: cycles Keyboard Split Mode (GO FULL -> POS FULL -> SPLIT I/II -> SPLIT PED/II).
 *  - < / >: previous / next Setzer registration.
 *  - KNOB BANK + FADER BANK together: live SMK-37 hardware diagnostics screen.
 */
#ifndef SMK_ORGAN_C
#define SMK_ORGAN_C

static uint8_t smk_diag;
static uint8_t smk_ftake = 1;

static uint32_t smk_len(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}
static char *smk_cpy(char *d, const char *s)
{
    char *o = d;
    while ((*o++ = *s++) != 0)
        ;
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

static void smk_toggle_acc(uint32_t idx)
{
    static const char *const AN[6] = {
        "I al II", "I al Pedale", "II al Pedale", "Tremolo", "Zimbelstern", "TUTTI"
    };
    char m[36];
    uint32_t nv = org_patch[OP_CPL_I_II + idx] ? 0u : 1u;
    org_set(OP_CPL_I_II + idx, nv);
    smk_cpy(m, AN[idx]);
    smk_cat(m, nv ? ": ON" : ": OFF");
    oa_flash_low(m);
}

static void smk_toggle_stop_toast(uint32_t sid)
{
    char m[36];
    giu_toggle_stop(sid);
    smk_cpy(m, GIU_STOPS[sid].full_name);
    smk_cat(m, org_patch[OP_STOP0 + sid] ? ": ON" : ": OFF");
    oa_flash_low(m);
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

        if (smk_pad_bank == 0u) {
            /* Bank 0: Grande Organo 0..9 + Couplers/Trem/Zimb/Tutti 10..15 */
            if (p < 10u)
                smk_toggle_stop_toast(p);
            else
                smk_toggle_acc(p - 10u);
        } else if (smk_pad_bank == 1u) {
            /* Bank 1: Positivo 10..17 (pads 0..7) + Pedale 18..21 (pads 8..11) + Couplers/Tutti (12..15) */
            if (p < 8u)
                smk_toggle_stop_toast(10u + p);
            else if (p < 12u)
                smk_toggle_stop_toast(18u + (p - 8u));
            else if (p < 15u)
                smk_toggle_acc(p - 12u);
            else
                smk_toggle_acc(5u); /* TUTTI */
        } else {
            /* Bank 2: Instant 16 Giubiasco Setzer Registrations! */
            oa_load_factory(p);
        }
        ui_touched();
    }
}

static void smk_pad_leds(void)
{
    uint32_t eff = giu_effective_stops();
    uint32_t p;
    uint8_t tut = org_patch[OP_TUTTI];

    if (smk_pad_bank == 0u) {
        for (p = 0u; p < 10u; p++) {
            uint8_t on = (uint8_t)((eff >> p) & 1u);
            if (p == 3u) /* Voce umana: warm amber */
                padled_set(p, on ? 100u : 7u, on ? 56u : 4u, on ? 8u : 1u);
            else
                padled_set(p, on ? 96u : 6u, on ? 72u : 5u, on ? 22u : 2u);
        }
        for (p = 0u; p < 3u; p++) {
            uint8_t on = org_patch[OP_CPL_I_II + p] | tut;
            padled_set(10u + p, 0u, on ? 75u : 4u, on ? 95u : 6u);
        }
        {
            uint8_t tr = org_patch[OP_TREM];
            uint8_t zb = org_patch[OP_ZIMB];
            padled_set(13u, tr ? 75u : 5u, tr ? 18u : 1u, tr ? 100u : 7u);
            padled_set(14u, zb ? 100u : 6u, zb ? 96u : 6u, zb ? 80u : 5u);
            padled_set(15u, tut ? 100u : 8u, tut ? 12u : 1u, tut ? 10u : 1u);
        }
    } else if (smk_pad_bank == 1u) {
        for (p = 0u; p < 8u; p++) {
            uint8_t on = (uint8_t)((eff >> (10u + p)) & 1u);
            padled_set(p, on ? 10u : 1u, on ? 92u : 6u, on ? 62u : 4u);
        }
        for (p = 0u; p < 4u; p++) {
            uint8_t on = (uint8_t)((eff >> (18u + p)) & 1u);
            padled_set(8u + p, on ? 18u : 1u, on ? 48u : 3u, on ? 100u : 7u);
        }
        for (p = 0u; p < 3u; p++) {
            uint8_t on = org_patch[OP_CPL_I_II + p] | tut;
            padled_set(12u + p, 0u, on ? 75u : 4u, on ? 95u : 6u);
        }
        padled_set(15u, tut ? 100u : 8u, tut ? 12u : 1u, tut ? 10u : 1u);
    } else {
        for (p = 0u; p < 16u; p++) {
            uint8_t cur = (TSEL->preset == p);
            if (p == 15u) /* General Cancel */
                padled_set(p, cur ? 95u : 12u, cur ? 24u : 2u, cur ? 24u : 2u);
            else
                padled_set(p, cur ? 100u : 14u, cur ? 72u : 9u, cur ? 18u : 2u);
        }
    }
}

/* ---------------------------------------------------------------- faders --- */
static void smk_fader_set(uint32_t f, uint32_t v)
{
    char m[32];
    if (f == 0u) {
        /* Fader 1: Expression / Swell (top = 0 dB open, bottom = -30 dB closed) */
        uint32_t ex = ((127u - v) * 60u + 63u) / 127u;
        org_set(OP_EXPR, ex);
        smk_cpy(m, "SWELL: ");
        fmt_fix(m + smk_len(m), (int32_t)(v * 100u / 127u), 0);
        smk_cat(m, "%");
    } else if (f == 1u) {
        /* Fader 2: Church Reverb Mix */
        TSEL->p[P_REV] = (int16_t)v;
        smk_cpy(m, "REVERB MIX: ");
        fmt_fix(m + smk_len(m), (int32_t)(v * 100u / 127u), 0);
        smk_cat(m, "%");
    } else if (f == 2u) {
        /* Fader 3: Church Reverb Size / Decay */
        song.g[G_RSIZE] = (int16_t)v;
        smk_cpy(m, "NAVE SIZE: ");
        fmt_fix(m + smk_len(m), (int32_t)(v * 100u / 127u), 0);
        smk_cat(m, "%");
    } else {
        /* Fader 4: Pipe Chiff / Mechanical Air */
        uint32_t ch = (v * 100u + 63u) / 127u;
        org_set(OP_CHIFF, ch);
        smk_cpy(m, "PIPE CHIFF: ");
        fmt_fix(m + smk_len(m), (int32_t)ch, 0);
        smk_cat(m, "%");
    }
    oa_flash_low(m);
}

static void smk_master_out(void)
{
    static int32_t last = -1;
    int32_t c = smk_master >> 3;
    if (c > 127)
        c = 127;
    if (c != last) {
        if (last >= 0)
            smk_out_cc(SMK_CC_KNOB0, (uint32_t)c);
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
        /* Mod wheel acts as smooth Swell Shoe (down = open 100%, up = soft/closed or vice versa) */
        org.swell = (uint16_t)(((127 - mw) * 32768 + 63) / 127);
        ui_touched();
    }
}

static uint8_t smk_ped_down;
static void smk_pedal(void)
{
    uint32_t raw = fm1_in.pedal;
    if (fm1_in.frames < 200u)
        return;
    if (!smk_ped_down) {
        if (smk_ped_rev ? raw > 700u : raw < 300u) {
            smk_ped_down = 1u;
            if (smk_ped_fn)
                oa_preset(1); /* Foot piston: advance to next Giubiasco Setzer combination! */
            else
                org_sustain = 1u;
            ui_touched();
        }
    } else if (smk_ped_rev ? raw < 300u : raw > 700u) {
        smk_ped_down = 0u;
        if (!smk_ped_fn)
            org_sustain_up();
    }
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
static uint32_t smk_buttons(uint32_t pressed)
{
    static uint32_t prev;
    static uint8_t combo;
    uint32_t b = fm1_in.buttons, up = prev & ~b;
    if ((pressed & 3u) && (b & 3u) == 3u) {
        smk_diag = (uint8_t)!smk_diag;
        combo = 1u;
    }
    if (!combo && ((up >> SMK_BTN_KNOB_BANK) & 1u)) {
        static const char *const PN[3] = {
            "PADS: GRANDE ORGANO", "PADS: POSITIVO + PED", "PADS: SETZER 1-16"
        };
        smk_pad_bank = (uint8_t)((smk_pad_bank + 1u) % 3u);
        oa_flash(PN[smk_pad_bank]);
    }
    if (!combo && ((up >> SMK_BTN_FADER_BANK) & 1u)) {
        uint32_t nm = (org_patch[OP_SPLIT_MODE] + 1u) & 3u;
        char m[32];
        org_set(OP_SPLIT_MODE, nm);
        panic_req |= 1u;
        smk_cpy(m, "KEYS: ");
        smk_cat(m, SPLIT_NAMES[nm]);
        oa_flash(m);
    }
    if (!(b & 3u))
        combo = 0u;
    if ((pressed >> SMK_BTN_LEFT) & 1u)
        oa_preset(-1);
    if ((pressed >> SMK_BTN_RIGHT) & 1u)
        oa_preset(1);
    prev = b;
    return pressed & ~0xFu;
}

static void smk_btn_leds(void)
{
    fm1_led_key(SMK_BTN_KNOB_BANK, smk_pad_bank != 0u);
    fm1_led_key(SMK_BTN_FADER_BANK, org_patch[OP_SPLIT_MODE] != 0u);
    fm1_led_key(SMK_BTN_LEFT, 0u);
    fm1_led_key(SMK_BTN_RIGHT, 0u);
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
    ctext(120, y, &AF_M, "SMKORGAN DIAGNOSTICS", C_GOLD, BG);
    y += AF_M.h + 6;
    m[0] = 0;
    ltext(6, y, &AF_X, smk_hex(smk_cpy(m, "KEYS "), (uint32_t)(fm1_in.keys >> 32), 2), C_CREAM, BG);
    ltext(6 + text_w(&AF_X, m), y, &AF_X, smk_hex(smk_cpy(m, ""), (uint32_t)fm1_in.keys, 8), C_CREAM, BG);
    y += AF_X.h + 4;
    smk_cpy(m, "FADERS ");
    for (i = 0u; i < 4u; i++) {
        smk_num(m, fm1_in.fader[i]);
        smk_cat(m, " ");
    }
    ltext(6, y, &AF_X, m, C_CREAM, BG);
    y += AF_X.h + 4;
    smk_cpy(m, "PITCH ");
    smk_num(m, fm1_in.wheel[0]);
    smk_cat(m, "  MOD ");
    smk_num(m, fm1_in.wheel[1]);
    smk_cat(m, "  PED ");
    smk_num(m, fm1_in.pedal);
    ltext(6, y, &AF_X, m, C_CREAM, BG);
    y += AF_X.h + 4;
    smk_hex(smk_cpy(m, "BTN "), fm1_in.buttons, 5);
    smk_cat(m, "  MSTR ");
    smk_num(m, (uint32_t)smk_master);
    ltext(6, y, &AF_X, m, C_CREAM, BG);
    y += AF_X.h + 4;
    smk_cpy(m, "CPU ");
    smk_num(m, (song.cpu_q8 * 100u) >> 8);
    smk_cat(m, "%  BATT ");
    smk_num(m, fm1_in.batt);
    smk_cat(m, "  FL ");
    smk_cat(m, flash_ok ? "OK" : "OFF");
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
