/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 SMKOrgan Contributors (Giubiasco Mascioni 2008 Pipe Organ)
 * Built on the bare-metal SMK-37 Pro / Felucca graphics & UI framework (GPL-3.0-only). */
/* Giubiasco v0.2 ADPCM Pipe Organ 240x240 RGB565 Console UI (organ_app.c).
 *
 * Earthy Mascioni walnut/ochre/terracotta/umber console UI:
 *   0 HOME      — 3 Divisions (Grande Organo I, Auxiliar II, Pedale) x 3 Levels + ON/OFF + 4 Scenes + Status
 *   1 MIXER     — Division levels, ON/OFF, balances, and Auto-Bass coupler state
 *   2 ACOUSTICS — Cathedral Reverb (HALL/CLOUD), Size, Damping, Wind Sag, Chest Stereo, 3-band EQ
 *   3 GLOBAL    — Split mode & point, Pedale Octave (-1 OCT / 0 OCT), Temperament, A4 Tuning, Pedal, MIDI
 *   4 SAVE      — Store custom registrations to flash user slots (USER 01..32)
 */

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define C_BG      RGB565(0x0b, 0x0a, 0x09)   /* deep OLED obsidian matching SMK-37 bezel */
#define C_PANEL   RGB565(0x16, 0x13, 0x11)   /* matte charcoal surface */
#define C_PANEL2  RGB565(0x28, 0x22, 0x1d)   /* subtle hairline / border */
#define C_SLOT    RGB565(0x11, 0x0e, 0x0c)   /* recessed inactive slot */
#define C_CREAM   RGB565(0xf4, 0xec, 0xdc)
#define C_DIM     RGB565(0x7c, 0x70, 0x64)
/* Earthy Mascioni Organ Palette (matches physical 2x8 RGB pads) */
#define C_OCHRE   RGB565(0xe8, 0xb4, 0x44)   /* Grande Organo I: warm ochre gold */
#define C_GOLD    C_OCHRE
#define C_TERRA   RGB565(0xea, 0x74, 0x2e)   /* Manual Auxiliar II: terracotta orange */
#define C_UMBER   RGB565(0xc6, 0x8b, 0x5a)   /* Pedale: warm umber sienna */
#define C_RUST    RGB565(0xdc, 0x42, 0x24)   /* Tutti accent */
#define C_IVORY   RGB565(0xfa, 0xf3, 0xe6)
#define C_CHR_HI  RGB565(0xe6, 0xd6, 0xb8)
#define C_CHR     RGB565(0xa6, 0x8e, 0x6c)
#define C_CHR_LO  RGB565(0x5a, 0x48, 0x34)
#define C_POP     RGB565(0x1c, 0x17, 0x13)
#define C_HOT     RGB565(0x30, 0x25, 0x1c)

#if BOARD_SMK37
static uint32_t smk_buttons(uint32_t pressed);
static void smk_draw(void);
static uint32_t smk_sig(void);
static void smk_btn_leds(void);
#endif

static uint8_t smk_ped_fn;   /* 0 = AUTO-BASS COUPLER, 1 = NEXT SCENE */
static uint8_t smk_ped_rev;  /* 0 = NORMAL, 1 = REVERSE */

enum { OA_HOME = 0, OA_MIX = 1, OA_FX = 2, OA_GLO = 3, OA_SAVE = 4 };
static uint8_t oa_page;
static uint8_t oa_mix_cur;
static uint8_t oa_fx_cur;
static uint8_t oa_glo_cur;
static uint8_t oa_save_slot;
static uint32_t oa_sig_prev = 0xFFFFFFFFu;
static char oa_msg[36];
static uint32_t oa_msg_until;
static uint8_t oa_msg_low;

/* ----------------------------------------------------- pixel & text utils --- */
static uint16_t mix(uint16_t a, uint16_t b, int32_t t)
{
    int32_t r  = (a >> 11) + ((((b >> 11) - (a >> 11)) * t) >> 8);
    int32_t g  = ((a >> 5) & 63) + (((((b >> 5) & 63) - ((a >> 5) & 63)) * t) >> 8);
    int32_t bl = (a & 31) + ((((b & 31) - (a & 31)) * t) >> 8);
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

static int oa_row_in(int32_t y) { return (uint32_t)(y + cv_oy) < cv_h; }

static void box_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t fill, uint16_t border)
{
    cv_rect(x, y, w, h, border);
    if (w > 2 && h > 2)
        cv_rect(x + 1, y + 1, w - 2, h - 2, fill);
}

/* Crisp rounded rectangle (radius 4) — zero libm, strip-safe for 2x120 LCD DMA */
static void rrect_solid(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    if (w <= 0 || h <= 0)
        return;
    if (w < 8 || h < 8) {
        cv_rect(x, y, w, h, c);
        return;
    }
    cv_rect(x + 3, y,         w - 6, 1, c);
    cv_rect(x + 1, y + 1,     w - 2, 1, c);
    cv_rect(x + 1, y + 2,     w - 2, 1, c);
    cv_rect(x,     y + 3,     w,     h - 6, c);
    cv_rect(x + 1, y + h - 3, w - 2, 1, c);
    cv_rect(x + 1, y + h - 2, w - 2, 1, c);
    cv_rect(x + 3, y + h - 1, w - 6, 1, c);
}

static void rrect_card(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t fill, uint16_t border, uint8_t thick)
{
    int32_t t = thick ? 2 : 1;
    rrect_solid(x, y, w, h, border);
    if (w > t * 2 + 2 && h > t * 2 + 2)
        rrect_solid(x + t, y + t, w - t * 2, h - t * 2, fill);
}

/* Minimalist architectural organ pipe silhouette (centered at cx, base at yb) */
static void draw_pipe(int32_t cx, int32_t yb, int32_t w, int32_t h, uint16_t col, uint16_t hi, uint16_t cut)
{
    int32_t x = cx - w / 2, yt = yb - h;
    cv_rect(x, yt, w, h, col);
    if (w >= 4)
        cv_rect(x + 1, yt, 1, h - 4, hi);
    /* Tapered foot + subtle mouth lip cut */
    cv_rect(x + 1, yb - 4, w - 2, 1, cut);
    if (w >= 5) {
        cv_pset(x, yb - 1, cut);
        cv_pset(x + w - 1, yb - 1, cut);
    }
}

/* Draw 1 / 3 / 5 architectural pipe icons inside a 3x3 registration cell */
static void draw_cell_pipes(int32_t cx, int32_t yb, uint32_t lvl, uint8_t is_ped, uint16_t col, uint16_t hi, uint16_t cut)
{
    if (is_ped) {
        if (lvl == 0u) {
            draw_pipe(cx, yb, 7, 23, col, hi, cut);
        } else if (lvl == 1u) {
            draw_pipe(cx - 8, yb, 8, 26, col, hi, cut);
            draw_pipe(cx + 7, yb, 6, 20, col, hi, cut);
        } else {
            draw_pipe(cx - 14, yb, 8, 25, col, hi, cut);
            draw_pipe(cx,      yb, 7, 21, col, hi, cut);
            draw_pipe(cx + 14, yb, 8, 26, col, hi, cut);
        }
    } else {
        if (lvl == 0u) {
            draw_pipe(cx, yb, 6, 24, col, hi, cut);
        } else if (lvl == 1u) {
            draw_pipe(cx - 11, yb, 5, 19, col, hi, cut);
            draw_pipe(cx,      yb, 6, 26, col, hi, cut);
            draw_pipe(cx + 11, yb, 5, 19, col, hi, cut);
        } else {
            draw_pipe(cx - 18, yb, 5, 24, col, hi, cut);
            draw_pipe(cx - 9,  yb, 4, 18, col, hi, cut);
            draw_pipe(cx,      yb, 6, 26, col, hi, cut);
            draw_pipe(cx + 9,  yb, 4, 18, col, hi, cut);
            draw_pipe(cx + 18, yb, 5, 24, col, hi, cut);
        }
    }
}

static int32_t cap_y(const aafont_t *f)
{
    return f == &AF_L ? AF_L_CAP_Y : f == &AF_N ? AF_N_CAP_Y : f == &AF_X ? AF_X_CAP_Y : f == &AF_S ? AF_S_CAP_Y : AF_M_CAP_Y;
}

static void ctext(int32_t cx, int32_t ytop, const aafont_t *f, const char *s, uint16_t fg, uint16_t bg)
{
    cv_text_on(cx - text_w(f, s) / 2, ytop - cap_y(f), f, s, fg, bg);
}
static void ltext(int32_t x, int32_t ytop, const aafont_t *f, const char *s, uint16_t fg, uint16_t bg)
{
    cv_text_on(x, ytop - cap_y(f), f, s, fg, bg);
}
static void rtext(int32_t xr, int32_t ytop, const aafont_t *f, const char *s, uint16_t fg, uint16_t bg)
{
    cv_text_on(xr - text_w(f, s), ytop - cap_y(f), f, s, fg, bg);
}

static void wood(int32_t x, int32_t y, int32_t w, int32_t h)
{
    static const uint16_t W[3] = {RGB565(0x46, 0x20, 0x0d), RGB565(0x6e, 0x35, 0x16), RGB565(0x4c, 0x23, 0x0e)};
    int32_t i, j;
    for (j = y; j < y + h; j++)
        if (oa_row_in(j))
            for (i = x; i < x + w; i++) {
                int32_t t = (j - y) * 512 / (h > 1 ? h - 1 : 1);
                uint16_t c = t < 256 ? mix(W[0], W[1], t) : mix(W[1], W[2], t - 256);
                int32_t g = (i * 3 + (j - y) * 17 + ((i * i) >> 7)) % 23;
                if (g < 2)
                    c = mix(c, RGB565(0x2a, 0x12, 0x07), 110);
                else if (g == 9)
                    c = mix(c, RGB565(0xa4, 0x58, 0x28), 64);
                cv_pset(i, j, c);
            }
}

static void brass_trim(int32_t x, int32_t y, int32_t w)
{
    cv_rect(x, y, w, 1, C_CHR_HI);
    cv_rect(x, y + 1, w, 1, C_CHR_LO);
}

static void oa_flash_ex(const char *s, uint8_t low)
{
    str_cpy(oa_msg, s, sizeof oa_msg);
    oa_msg_until = fm1_ms + 900u;
    oa_msg_low = low;
}
static void oa_flash(const char *s) { oa_flash_ex(s, 0u); }
static void oa_flash_low(const char *s) { oa_flash_ex(s, 1u); }

/* ----------------------------------------------------- labels & scenes --- */
static const char *const SPLIT_NAMES[3] = {"LAYER GO+AX", "SPLIT GO|AX", "SPLIT PD|MN"};
static const char *const TEMP_NAMES[3]  = {"VALLOTTI", "EQUAL 12", "MEANTONE"};
static const char *const RVB_NAMES[2]   = {"NAVE HALL", "CATHEDRAL"};
static const char *const NOTE_NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const GO_LVL_LBL[3]  = {"FLAUTO 8'", "PR+FL+GAM", "TUTTI GO"};
static const char *const AX_LVL_LBL[3]  = {"BORD+FL4", "CORNET 5R", "TUTTI AUX"};
static const char *const PD_LVL_LBL[3]  = {"FLAUTO 8'", "SUB+FLAUT", "SUB+FL+FG"};
static const char *const SC_SHORT[4]    = {"SUAVE", "SOLO", "MEDIO", "TUTTI"};

static void fmt_midi_note(char *dst, uint32_t midi)
{
    const char *nn = NOTE_NAMES[midi % 12u];
    int32_t oct = (int32_t)(midi / 12u) - 1;
    uint32_t l;
    str_cpy(dst, nn, 8);
    l = str_len(dst);
    fmt_int(dst + l, oct);
}

static void oa_load_factory(uint32_t pi)
{
    pi %= ORG_NFACTORY;
    TSEL->preset = (uint8_t)pi;
    TSEL->user = 0u;
    org_set_patch(ORG_FACTORY[pi]);
    TSEL->p[P_LEVEL] = ORG_LEVEL[pi];
    TSEL->p[P_REV] = (int16_t)GIU_SCENES[pi].rev_send;
    song.g[G_RTYPE] = (int16_t)ORG_RVB[pi][0];
    song.g[G_RSIZE] = (int16_t)ORG_RVB[pi][1];
    song.g[G_RDAMP] = 74;
    panic_req |= 1u;
    oa_flash(GIU_SCENES[pi].name);
}

/* Switch one of the 4 global scenes live via the 2x2 pad block without overriding
 * the user's ON/OFF division mute state or Reverb/Split settings */
static void oa_apply_scene(uint32_t sc)
{
    sc %= ORG_NFACTORY;
    TSEL->preset = (uint8_t)sc;
    TSEL->user = 0u;
    giu_apply_scene(sc);
    TSEL->p[P_LEVEL] = ORG_LEVEL[sc];
    oa_flash(GIU_SCENES[sc].name);
}

static void oa_preset(int32_t dir)
{
    int32_t n = (int32_t)TSEL->preset + dir;
    while (n < 0) n += (int32_t)ORG_NFACTORY;
    oa_apply_scene((uint32_t)n % ORG_NFACTORY);
}

static void oa_cfg_load(void)
{
    uint8_t *cfg = set_bytes[0];
    if (cfg[0] == 0x47u && cfg[1] == 0x32u) { /* "G2" magic (v0.2) */
        uint32_t hz = 400u + cfg[2];
        org_set_tuning(hz <= 466u ? hz : 440u);
        smk_ped_fn = cfg[3] & 1u;
        smk_ped_rev = cfg[4] & 1u;
        if (cfg[5] <= 16u) fm_ch_up = cfg[5];
        if (cfg[6] <= 16u) fm_ch_lo = cfg[6];
        if (cfg[7] <= 16u) fm_ch_pd = cfg[7];
    }
}

static void oa_cfg_save(void)
{
    uint8_t *cfg = set_bytes[0];
    cfg[0] = 0x47u;
    cfg[1] = 0x32u;
    cfg[2] = (uint8_t)(org_tune_hz - 400u);
    cfg[3] = smk_ped_fn;
    cfg[4] = smk_ped_rev;
    cfg[5] = fm_ch_up;
    cfg[6] = fm_ch_lo;
    cfg[7] = fm_ch_pd;
    settings_save();
}

/* ------------------------------------------------------------ splash --- */
static void oa_splash(void)
{
    uint32_t y;
    for (y = 0u; y < 240u; y += 120u) {
        cv_begin(240u, 120u, C_BG);
        cv_oy = -(int32_t)y;

        /* Clean minimalist Mascioni pipe organ facade silhouette */
        {
            static const uint8_t PH[11] = {62, 52, 42, 34, 48, 72, 48, 34, 42, 52, 62};
            uint32_t p;
            for (p = 0u; p < 11u; p++) {
                int32_t cx = 50 + (int32_t)p * 14;
                int32_t ph = PH[p];
                uint16_t pc = (p == 5u || p == 0u || p == 10u) ? C_OCHRE : C_CHR;
                uint16_t hi = (p == 5u || p == 0u || p == 10u) ? C_IVORY : C_CHR_HI;
                draw_pipe(cx, 126, 8, ph, pc, hi, C_BG);
            }
            rrect_solid(36, 130, 168, 4, C_PANEL2);
            rrect_solid(84, 130, 72, 4, C_OCHRE);
        }

        ctext(120, 152, &AF_L, "SMKORGAN", C_IVORY, C_BG);
        ctext(120, 186, &AF_S, "GIUBIASCO  2008", C_OCHRE, C_BG);
        ctext(120, 212, &AF_X, ORGANVAVE_VERSION, C_DIM, C_BG);
        cv_blit(0u, y);
    }
    cv_oy = 0;
}

static void oa_init(void)
{
    oa_cfg_load();
    oa_page = OA_HOME;
    oa_mix_cur = oa_fx_cur = oa_glo_cur = 0u;
    oa_save_slot = 0u;
    oa_load_factory(0u); /* Boot into 1 SUAVE GERAL with Giubiasco Nave Hall reverb */
    oa_msg_until = 0u;
    oa_sig_prev = 0xFFFFFFFFu;
}

/* ----------------------------------------------------- MIDI CC polling --- */
static void oa_cc_poll(void)
{
    uint32_t cc;
    for (cc = 20u; cc <= 32u; cc++) {
        if ((fm_cc_pend[cc >> 5] >> (cc & 31u)) & 1u) {
            uint8_t val = fm_cc_rx[cc];
            fm_cc_pend[cc >> 5] &= ~(1u << (cc & 31u));
            if (cc == 20u) org_set(OP_GO_LVL,  val % 3u);
            else if (cc == 21u) org_set(OP_AUX_LVL, val % 3u);
            else if (cc == 22u) org_set(OP_PED_LVL, val % 3u);
            else if (cc == 23u) org_set(OP_GO_ON,  val >= 64u ? 1u : 0u);
            else if (cc == 24u) org_set(OP_AUX_ON, val >= 64u ? 1u : 0u);
            else if (cc == 25u) org_set(OP_PED_ON, val >= 64u ? 1u : 0u);
            else if (cc >= 26u && cc <= 29u && val >= 64u) oa_apply_scene(cc - 26u);
        }
    }
}

/* ------------------------------------------------------- screen drawing --- */
static void draw_header(const char *title, const char *right_lbl)
{
    cv_rect(0, 0, 240, 30, C_PANEL);
    cv_rect(0, 30, 240, 1, C_PANEL2);
    ltext(10, 8, &AF_M, title, C_IVORY, C_PANEL);
    if (right_lbl)
        rtext(230, 10, &AF_S, right_lbl, C_OCHRE, C_PANEL);
}

/* Minimalist 1-inch HOME screen:
 *   Top (0..38)     : 2x2 Scene pad glyph + bold Scene name + clean Key Range / Transpose badge
 *   Center (46..182): Hero 3x3 Visual Pipe Matrix (I GO, II AUX, P PED x Suave / Medio / Tutti)
 *   Bottom (190..234): 4 sleek rounded fader bars (VOL, I, II, P) mirroring physical F1..F4 */
static void draw_matrix_row(int32_t y, const char *tag, uint8_t lv, uint8_t on, uint8_t pulse_ivory,
                            uint8_t is_ped, uint16_t accent)
{
    uint32_t i;
    /* Left division status pill (26x40) — solid glow when ON, dark recessed when OFF */
    uint16_t p_fill = pulse_ivory ? C_IVORY : (on ? accent : C_SLOT);
    uint16_t p_bdr  = pulse_ivory ? C_IVORY : (on ? accent : C_PANEL2);
    uint16_t p_fg   = (on || pulse_ivory) ? C_BG : C_DIM;
    rrect_card(10, y, 26, 40, p_fill, p_bdr, 0u);
    ctext(23, y + 13, &AF_M, tag, p_fg, p_fill);

    /* 3 intensity tiles (58x40 each, 6px gaps) with purely visual organ pipe glyphs */
    for (i = 0u; i < 3u; i++) {
        int32_t bx = 44 + (int32_t)i * 64;
        uint8_t sel = (lv == i);
        uint16_t fill, bdr, pcol, phi;
        if (sel && on) {
            fill = mix(C_PANEL, accent, 54);
            bdr  = pulse_ivory ? C_IVORY : accent;
            pcol = C_IVORY;
            phi  = accent;
        } else if (sel) {
            /* Armed registration while division is muted */
            fill = C_SLOT;
            bdr  = mix(C_PANEL2, accent, 115);
            pcol = mix(C_DIM, accent, 90);
            phi  = pcol;
        } else {
            fill = C_SLOT;
            bdr  = C_PANEL2;
            pcol = mix(C_SLOT, C_DIM, 52);
            phi  = pcol;
        }
        rrect_card(bx, y, 58, 40, fill, bdr, (uint8_t)(sel && on));
        draw_cell_pipes(bx + 29, y + 33, i, is_ped, pcol, phi, fill);
        if (sel && on)
            cv_rect(bx + 12, y + 35, 34, 2, bdr);
    }
}

static void draw_fader_pill(int32_t x, int32_t w, const char *lbl, int32_t pct, uint8_t on, uint16_t col)
{
    uint16_t lcol = on ? col : C_DIM;
    uint16_t fcol = on ? col : mix(C_PANEL, col, 65);
    int32_t fw;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    fw = (pct * (w - 2) + 50) / 100;

    ctext(x + w / 2, 195, &AF_S, lbl, lcol, C_BG);
    rrect_solid(x, 216, w, 11, C_PANEL2);
    if (fw >= 4)
        rrect_solid(x + 1, 217, fw, 9, fcol);
    else if (fw > 0)
        cv_rect(x + 1, 218, fw, 7, fcol);
}

static void draw_home(void)
{
    static const uint16_t SCOL[4] = {C_OCHRE, C_TERRA, C_UMBER, C_RUST};
    uint8_t sc = org_patch[OP_SCENE];
    uint8_t go_on  = org_patch[OP_GO_ON];
    uint8_t aux_on = org_patch[OP_AUX_ON];
    uint8_t ped_on = org_patch[OP_PED_ON];
    uint8_t ped_eff = (uint8_t)(ped_on || org_sustain);
    uint8_t smode = org_patch[OP_SPLIT_MODE] % 3u;
    int32_t tr = TSEL->p[P_TRANS];
    char b[16];
    uint32_t i;

    /* 1. Minimalist Top Bar (y = 0..38): 2x2 Scene glyph + Scene title + Range/Transpose badge */
    for (i = 0u; i < 4u; i++) {
        int32_t sx = 10 + (int32_t)(i & 1u) * 8;
        int32_t sy = 11 + (int32_t)(i >> 1) * 8;
        uint16_t c = (sc == i) ? SCOL[i] : mix(C_SLOT, SCOL[i], 55);
        cv_rect(sx, sy, 6, 6, c);
    }
    ltext(32, 11, &AF_M, sc < ORG_NFACTORY ? SC_SHORT[sc] : "CUSTOM",
          sc < ORG_NFACTORY ? C_IVORY : C_DIM, C_BG);

    /* Right side: clean routing icon + Transpose (if active) or key range (C2-C5) */
    if (tr != 0) {
        b[0] = tr > 0 ? '+' : '-';
        fmt_int(b + 1, tr > 0 ? tr : -tr);
        str_cpy(b + str_len(b), "st", 4);
        rtext(230, 13, &AF_S, b, C_TERRA, C_BG);
    } else {
        int32_t lo_oct = 2 + song.octave;
        int32_t hi_oct = 5 + song.octave;
        b[0] = 'C';
        fmt_int(b + 1, lo_oct);
        str_cpy(b + str_len(b), "-C", 4);
        fmt_int(b + str_len(b), hi_oct);
        rtext(230, 13, &AF_S, b, song.octave ? C_OCHRE : C_DIM, C_BG);
    }
    /* Tiny geometric routing glyph left of range badge (x=166..178): == Layer, | Split */
    if (smode == 0u) {
        cv_rect(164, 15, 10, 2, C_OCHRE);
        cv_rect(164, 20, 10, 2, C_TERRA);
    } else {
        uint16_t lc = (smode == 2u) ? C_UMBER : C_OCHRE;
        uint16_t rc = (smode == 2u) ? C_OCHRE : C_TERRA;
        cv_rect(164, 15, 4, 7, lc);
        cv_rect(170, 15, 4, 7, rc);
    }
    cv_rect(10, 38, 220, 1, C_PANEL2);

    /* 2. Hero 3x3 Visual Pipe Matrix (y = 46..182) */
    draw_matrix_row(46,  "I",  org_patch[OP_GO_LVL]  % 3u, go_on,   0u, 0u, C_OCHRE);
    draw_matrix_row(94,  "II", org_patch[OP_AUX_LVL] % 3u, aux_on,  0u, 0u, C_TERRA);
    draw_matrix_row(142, "P",  org_patch[OP_PED_LVL] % 3u, ped_eff, (uint8_t)(org_sustain && !ped_on), 1u, C_UMBER);

    /* 3. Bottom Minimal Mixer Footer (y = 188..234): 4 fader bars mirroring physical F1..F4 */
    cv_rect(10, 188, 220, 1, C_PANEL2);
    {
        int32_t ex_pct = (int32_t)((60u - (org_patch[OP_EXPR] <= 60u ? org_patch[OP_EXPR] : 60u)) * 100u / 60u);
        int32_t sw_pct = (int32_t)(((uint32_t)org.swell * 100u + 16384u) >> 15);
        int32_t vol_pct = (ex_pct * sw_pct + 50) / 100;
        draw_fader_pill(10,  46, "VOL", vol_pct, 1u, C_IVORY);
        draw_fader_pill(68,  46, "I",   (int32_t)org_patch[OP_GO_BAL],  go_on,   C_OCHRE);
        draw_fader_pill(126, 46, "II",  (int32_t)org_patch[OP_AUX_BAL], aux_on,  C_TERRA);
        draw_fader_pill(184, 46, "P",   (int32_t)org_patch[OP_PED_BAL], ped_eff, C_UMBER);
    }
}

static void draw_list_row(int32_t y, const char *name, const char *val, uint8_t cur, uint16_t val_col)
{
    uint16_t bg = cur ? C_HOT : C_BG;
    cv_rect(4, y, 232, 20, bg);
    if (cur)
        cv_rect(4, y, 3, 20, C_OCHRE);
    ltext(11, y + 5, &AF_S, name, cur ? C_CREAM : C_DIM, bg);
    if (val)
        rtext(230, y + 5, &AF_S, val, val_col, bg);
}

#define N_MIX_ROWS 9u
static void draw_mix_page(void)
{
    static const char *const LAB[N_MIX_ROWS] = {
        "GO I Level", "GO I Active", "Aux II Level", "Aux II Active",
        "Pedale Level", "Pedale Fixed", "GO I Volume", "Aux II Volume", "Pedale Volume"
    };
    uint32_t i;
    draw_header("DIVISIONS", "K3:NAV K4:SET");
    for (i = 0u; i < N_MIX_ROWS; i++) {
        char v[20];
        uint16_t vc = C_CREAM;
        v[0] = 0;
        switch (i) {
        case 0: str_cpy(v, GO_LVL_LBL[org_patch[OP_GO_LVL] % 3u], sizeof v); vc = C_OCHRE; break;
        case 1: str_cpy(v, org_patch[OP_GO_ON] ? "ON" : "OFF", sizeof v); vc = org_patch[OP_GO_ON] ? C_OCHRE : C_DIM; break;
        case 2: str_cpy(v, AX_LVL_LBL[org_patch[OP_AUX_LVL] % 3u], sizeof v); vc = C_TERRA; break;
        case 3: str_cpy(v, org_patch[OP_AUX_ON] ? "ON" : "OFF", sizeof v); vc = org_patch[OP_AUX_ON] ? C_TERRA : C_DIM; break;
        case 4: str_cpy(v, PD_LVL_LBL[org_patch[OP_PED_LVL] % 3u], sizeof v); vc = C_UMBER; break;
        case 5: str_cpy(v, org_patch[OP_PED_ON] ? "ON" : "PEDAL ONLY", sizeof v); vc = org_patch[OP_PED_ON] ? C_UMBER : C_DIM; break;
        case 6: fmt_int(v, org_patch[OP_GO_BAL]);  str_cpy(v + str_len(v), "%", 4); break;
        case 7: fmt_int(v, org_patch[OP_AUX_BAL]); str_cpy(v + str_len(v), "%", 4); break;
        case 8: fmt_int(v, org_patch[OP_PED_BAL]); str_cpy(v + str_len(v), "%", 4); break;
        }
        draw_list_row(32 + (int32_t)i * 22, LAB[i], v, i == oa_mix_cur, vc);
    }
}

#define N_FX_ROWS 9u
static void draw_fx_page(void)
{
    static const char *const LAB[N_FX_ROWS] = {
        "Reverb Model", "Reverb Mix", "Nave Size", "Air Damping",
        "Windchest Sag", "Chest Stereo", "EQ Low", "EQ Mid", "EQ High"
    };
    uint32_t i;
    draw_header("ACOUSTICS", "CHURCH DSP");
    for (i = 0u; i < N_FX_ROWS; i++) {
        char v[20];
        v[0] = 0;
        switch (i) {
        case 0: str_cpy(v, RVB_NAMES[song.g[G_RTYPE] & 1], sizeof v); break;
        case 1: fmt_int(v, TSEL->p[P_REV] * 100 / 127); str_cpy(v + str_len(v), "%", 4); break;
        case 2: fmt_int(v, song.g[G_RSIZE] * 100 / 127); str_cpy(v + str_len(v), "%", 4); break;
        case 3: fmt_int(v, song.g[G_RDAMP] * 100 / 127); str_cpy(v + str_len(v), "%", 4); break;
        case 4: fmt_int(v, org_patch[OP_WINDSAG]); str_cpy(v + str_len(v), "%", 4); break;
        case 5: fmt_int(v, org_patch[OP_STEREO]);  str_cpy(v + str_len(v), "%", 4); break;
        case 6: { int32_t db = eq_db(org_patch[OP_EQ_LOW]);  if (db > 0) { v[0] = '+'; fmt_int(v + 1, db); } else fmt_int(v, db); str_cpy(v + str_len(v), "dB", 4); } break;
        case 7: { int32_t db = eq_db(org_patch[OP_EQ_MID]);  if (db > 0) { v[0] = '+'; fmt_int(v + 1, db); } else fmt_int(v, db); str_cpy(v + str_len(v), "dB", 4); } break;
        case 8: { int32_t db = eq_db(org_patch[OP_EQ_HIGH]); if (db > 0) { v[0] = '+'; fmt_int(v + 1, db); } else fmt_int(v, db); str_cpy(v + str_len(v), "dB", 4); } break;
        }
        draw_list_row(32 + (int32_t)i * 22, LAB[i], v, i == oa_fx_cur, i == oa_fx_cur ? C_OCHRE : C_CREAM);
    }
}

#define N_GLO_ROWS 9u
static void draw_glo_page(void)
{
    static const char *const LAB[N_GLO_ROWS] = {
        "Key Routing", "Split Note", "Pedale Octave", "Temperament",
        "A4 Tuning", "Sustain Pedal", "Pedal Polarity", "MIDI GO Ch", "MIDI Aux Ch"
    };
    uint32_t i;
    draw_header("GLOBAL", "CONSOLE");
    for (i = 0u; i < N_GLO_ROWS; i++) {
        char v[20];
        v[0] = 0;
        switch (i) {
        case 0: str_cpy(v, SPLIT_NAMES[org_patch[OP_SPLIT_MODE] % 3u], sizeof v); break;
        case 1: fmt_midi_note(v, 36u + org_ci(OP_SPLIT_PT, org_patch[OP_SPLIT_PT])); break;
        case 2: str_cpy(v, org_patch[OP_PED_OCT] ? "SAME OCT" : "-1 OCT", sizeof v); break;
        case 3: str_cpy(v, TEMP_NAMES[org_patch[OP_TEMP] % 3u], sizeof v); break;
        case 4: fmt_int(v, (int32_t)org_tune_hz); str_cpy(v + str_len(v), " Hz", 4); break;
        case 5: str_cpy(v, smk_ped_fn ? "NEXT SCENE" : "AUTO-BASS", sizeof v); break;
        case 6: str_cpy(v, smk_ped_rev ? "REVERSE" : "NORMAL", sizeof v); break;
        case 7: if (fm_ch_up) fmt_int(v, fm_ch_up); else str_cpy(v, "OMNI", sizeof v); break;
        case 8: if (fm_ch_lo) fmt_int(v, fm_ch_lo); else str_cpy(v, "OFF", sizeof v); break;
        }
        draw_list_row(32 + (int32_t)i * 22, LAB[i], v, i == oa_glo_cur, i == oa_glo_cur ? C_OCHRE : C_CREAM);
    }
}

static void draw_save_page(void)
{
    char s[28];
    draw_header("SAVE SETZER", "FLASH");
    ctext(120, 62, &AF_S, "STORE CURRENT REGISTRATION", C_DIM, C_BG);
    box_fill(34, 92, 172, 46, C_PANEL, C_OCHRE);
    str_cpy(s, "USER SLOT ", sizeof s);
    fmt_int(s + str_len(s), (int32_t)(oa_save_slot + 1u));
    ctext(120, 108, &AF_M, s, C_CREAM, C_PANEL);
    ctext(120, 158, &AF_S, "K2/K3: SLOT   SAVE: STORE", C_OCHRE, C_BG);
    ctext(120, 182, &AF_X, "HOME: CANCEL", C_DIM, C_BG);
}

static void draw_toast(void)
{
    int32_t y;
    if (!oa_msg[0] || (int32_t)(oa_msg_until - fm1_ms) <= 0)
        return;
    y = oa_msg_low ? 194 : 102;
    rrect_card(16, y, 208, 32, C_POP, C_OCHRE, 0u);
    ctext(120, y + 10, &AF_S, oa_msg, C_IVORY, C_POP);
}

static uint32_t oa_sig(void)
{
    uint32_t h = 2166136261u, i;
    for (i = 0u; i < 20u; i++)
        h = (h ^ org_patch[i]) * 16777619u;
    h = (h ^ oa_page ^ (TSEL->preset << 4) ^ ((uint32_t)TSEL->p[P_REV] << 8)
           ^ ((uint32_t)(TSEL->p[P_TRANS] + 16) << 16) ^ ((uint32_t)org_sustain << 24)) * 16777619u;
    h = (h ^ (uint32_t)song.g[G_RTYPE] ^ ((uint32_t)song.g[G_RSIZE] << 4)
           ^ ((uint32_t)(song.octave + 4) << 12) ^ ((uint32_t)(org.swell >> 9) << 18)) * 16777619u;
    h = (h ^ oa_mix_cur ^ (oa_fx_cur << 6) ^ (oa_glo_cur << 12) ^ (oa_save_slot << 18)) * 16777619u;
    h = (h ^ org_tune_hz ^ (smk_ped_fn << 9) ^ (smk_ped_rev << 10)) * 16777619u;
    if (oa_msg[0] && (int32_t)(oa_msg_until - fm1_ms) > 0)
        h ^= 0xA5A50000u ^ (uint32_t)oa_msg[0] ^ ((uint32_t)oa_msg[4] << 8);
#if BOARD_SMK37
    h ^= smk_sig();
#endif
    return h;
}

static void oa_draw(void)
{
    uint32_t sig = oa_sig(), y;
    if (!ui.force && sig == oa_sig_prev)
        return;
    oa_sig_prev = sig;
    ui.force = 0;

    for (y = 0u; y < 240u; y += 120u) {
        cv_begin(240u, 120u, C_BG);
        cv_oy = -(int32_t)y;
#if BOARD_SMK37
        if (smk_sig()) {
            smk_draw();
        } else
#endif
        {
            switch (oa_page) {
            case OA_HOME: draw_home(); break;
            case OA_MIX:  draw_mix_page(); break;
            case OA_FX:   draw_fx_page(); break;
            case OA_GLO:  draw_glo_page(); break;
            case OA_SAVE: draw_save_page(); break;
            }
            draw_toast();
        }
        cv_blit(0u, y);
    }
    cv_oy = 0;
}

/* ----------------------------------------------------- input handling --- */
static void oa_mix_adjust(uint32_t row, int32_t d)
{
    int32_t step = d > 0 ? 1 : -1;
    switch (row) {
    case 0: org_set(OP_GO_LVL,  (uint32_t)((org_patch[OP_GO_LVL]  + step + 3) % 3)); break;
    case 1: org_set(OP_GO_ON,   org_patch[OP_GO_ON]  ? 0u : 1u); break;
    case 2: org_set(OP_AUX_LVL, (uint32_t)((org_patch[OP_AUX_LVL] + step + 3) % 3)); break;
    case 3: org_set(OP_AUX_ON,  org_patch[OP_AUX_ON] ? 0u : 1u); break;
    case 4: org_set(OP_PED_LVL, (uint32_t)((org_patch[OP_PED_LVL] + step + 3) % 3)); break;
    case 5: org_set(OP_PED_ON,  org_patch[OP_PED_ON] ? 0u : 1u); break;
    case 6: org_set(OP_GO_BAL,  (uint32_t)clamp((int32_t)org_patch[OP_GO_BAL]  + d * 4, 0, 100)); break;
    case 7: org_set(OP_AUX_BAL, (uint32_t)clamp((int32_t)org_patch[OP_AUX_BAL] + d * 4, 0, 100)); break;
    case 8: org_set(OP_PED_BAL, (uint32_t)clamp((int32_t)org_patch[OP_PED_BAL] + d * 4, 0, 100)); break;
    }
}

static void oa_fx_adjust(uint32_t row, int32_t d)
{
    switch (row) {
    case 0: song.g[G_RTYPE] = (int16_t)((song.g[G_RTYPE] + (d > 0 ? 1 : -1) + 2) & 1); break;
    case 1: TSEL->p[P_REV]  = (int16_t)clamp(TSEL->p[P_REV]  + d * 4, 0, 127); break;
    case 2: song.g[G_RSIZE] = (int16_t)clamp(song.g[G_RSIZE] + d * 4, 0, 127); break;
    case 3: song.g[G_RDAMP] = (int16_t)clamp(song.g[G_RDAMP] + d * 4, 0, 127); break;
    case 4: org_set(OP_WINDSAG, (uint32_t)clamp((int32_t)org_patch[OP_WINDSAG] + d * 5, 0, 100)); break;
    case 5: org_set(OP_STEREO,  (uint32_t)clamp((int32_t)org_patch[OP_STEREO]  + d * 5, 0, 100)); break;
    case 6: org_set(OP_EQ_LOW,  eq_byte(clamp(eq_db(org_patch[OP_EQ_LOW])  + d, -12, 12))); break;
    case 7: org_set(OP_EQ_MID,  eq_byte(clamp(eq_db(org_patch[OP_EQ_MID])  + d, -12, 12))); break;
    case 8: org_set(OP_EQ_HIGH, eq_byte(clamp(eq_db(org_patch[OP_EQ_HIGH]) + d, -12, 12))); break;
    }
}

static void oa_glo_adjust(uint32_t row, int32_t d)
{
    switch (row) {
    case 0:
        org_set(OP_SPLIT_MODE, (uint32_t)((org_patch[OP_SPLIT_MODE] + (d > 0 ? 1 : -1) + 3) % 3));
        panic_req |= 1u;
        break;
    case 1:
        org_set(OP_SPLIT_PT, (uint32_t)clamp((int32_t)org_patch[OP_SPLIT_PT] + d, 0, 48));
        panic_req |= 1u;
        break;
    case 2:
        org_set(OP_PED_OCT, org_patch[OP_PED_OCT] ? 0u : 1u);
        panic_req |= 1u;
        break;
    case 3:
        org_set(OP_TEMP, (uint32_t)((org_patch[OP_TEMP] + (d > 0 ? 1 : -1) + 3) % 3));
        break;
    case 4:
        org_set_tuning((uint32_t)clamp((int32_t)org_tune_hz + d, 400, 466));
        oa_cfg_save();
        break;
    case 5:
        smk_ped_fn ^= 1u;
        oa_cfg_save();
        break;
    case 6:
        smk_ped_rev ^= 1u;
        oa_cfg_save();
        break;
    case 7:
        fm_ch_up = (uint8_t)((fm_ch_up + (d > 0 ? 1 : -1) + 17) % 17);
        oa_cfg_save();
        break;
    case 8:
        fm_ch_lo = (uint8_t)((fm_ch_lo + (d > 0 ? 1 : -1) + 17) % 17);
        oa_cfg_save();
        break;
    }
}

static void oa_input(void)
{
    uint32_t rel = 0u, pressed = fm1_input_edges(&rel);
    int32_t ep, es, ea, ek1, ek2, ek3, ek4;
    (void)rel;

    oa_cc_poll();

#if BOARD_SMK37
    pressed = smk_buttons(pressed);
#endif

    if ((pressed >> panel.btn[B_HOME]) & 1u) { oa_page = OA_HOME; oa_msg[0] = 0; }
    if ((pressed >> panel.btn[B_EDIT]) & 1u) { oa_page = OA_MIX;  oa_msg[0] = 0; }
    if ((pressed >> panel.btn[B_FX])   & 1u) { oa_page = OA_FX;   oa_msg[0] = 0; }
    if ((pressed >> panel.btn[B_GLO])  & 1u) { oa_page = OA_GLO;  oa_msg[0] = 0; }
    if ((pressed >> panel.btn[B_SAVE]) & 1u) {
        if (oa_page == OA_SAVE) {
            up_rec_t rec;
            char nm[16];
            str_cpy(nm, "GIU USER ", sizeof nm);
            fmt_int(nm + str_len(nm), (int32_t)(oa_save_slot + 1u));
            up_capture(&rec, 0u, nm);
            if (up_put(oa_save_slot, &rec) == 0)
                oa_flash("SAVED TO FLASH");
            else
                oa_flash("SAVED IN RAM");
            oa_page = OA_HOME;
        } else {
            oa_page = OA_SAVE;
        }
    }
    if ((pressed >> panel.btn[B_OCTDN]) & 1u) {
        if (song.octave > -2) { song.octave--; panic_req |= 1u; oa_flash("OCTAVE DOWN"); }
    }
    if ((pressed >> panel.btn[B_OCTUP]) & 1u) {
        if (song.octave < 2) { song.octave++; panic_req |= 1u; oa_flash("OCTAVE UP"); }
    }
    if ((pressed >> panel.btn[B_ARP]) & 1u) {
        oa_apply_scene(3u); /* Quick Tutti Geral */
    }

    ep  = panel_enc(EN_PRESET);
    es  = panel_enc(EN_SELECT);
    ea  = panel_enc(EN_ALGO);
    ek1 = panel_enc(EN_K1);
    ek2 = panel_enc(EN_K2);
    ek3 = panel_enc(EN_K3);
    ek4 = panel_enc(EN_K4);

    if (ep) {
        if (oa_page == OA_SAVE)
            oa_save_slot = (uint8_t)(((int32_t)oa_save_slot + ep + (int32_t)UP_SLOTS) % (int32_t)UP_SLOTS);
        else
            oa_preset(ep > 0 ? 1 : -1);
    }

    if (oa_page == OA_HOME) {
        if (es) oa_preset(es > 0 ? 1 : -1);
        if (ea) {
            org_set(OP_TEMP, (uint32_t)(((int32_t)org_patch[OP_TEMP] + (ea > 0 ? 1 : -1) + 3) % 3));
            oa_flash(TEMP_NAMES[org_patch[OP_TEMP] % 3u]);
        }
        if (ek1) org_set(OP_EXPR,    (uint32_t)clamp((int32_t)org_patch[OP_EXPR] - ek1 * 2, 0, 60));
        if (ek2) org_set(OP_GO_BAL,  (uint32_t)clamp((int32_t)org_patch[OP_GO_BAL] + ek2 * 4, 0, 100));
        if (ek3) org_set(OP_AUX_BAL, (uint32_t)clamp((int32_t)org_patch[OP_AUX_BAL] + ek3 * 4, 0, 100));
        if (ek4) org_set(OP_PED_BAL, (uint32_t)clamp((int32_t)org_patch[OP_PED_BAL] + ek4 * 4, 0, 100));
    } else if (oa_page == OA_MIX) {
        if (es) oa_mix_cur = (uint8_t)clamp((int32_t)oa_mix_cur + es, 0, (int32_t)(N_MIX_ROWS - 1u));
        if (ea || ek1) oa_mix_adjust(oa_mix_cur, ea ? ea : ek1);
    } else if (oa_page == OA_FX) {
        if (es) oa_fx_cur = (uint8_t)clamp((int32_t)oa_fx_cur + es, 0, (int32_t)(N_FX_ROWS - 1u));
        if (ea || ek1) oa_fx_adjust(oa_fx_cur, ea ? ea : ek1);
    } else if (oa_page == OA_GLO) {
        if (es) oa_glo_cur = (uint8_t)clamp((int32_t)oa_glo_cur + es, 0, (int32_t)(N_GLO_ROWS - 1u));
        if (ea || ek1) oa_glo_adjust(oa_glo_cur, ea ? ea : ek1);
    } else if (oa_page == OA_SAVE) {
        if (es) oa_save_slot = (uint8_t)(((int32_t)oa_save_slot + es + (int32_t)UP_SLOTS) % (int32_t)UP_SLOTS);
    }
}

static void oa_leds(void)
{
    fm1_led_key(panel.btn[B_HOME], oa_page == OA_HOME);
    fm1_led_key(panel.btn[B_EDIT], oa_page == OA_MIX);
    fm1_led_key(panel.btn[B_FX],   oa_page == OA_FX);
    fm1_led_key(panel.btn[B_GLO],  oa_page == OA_GLO);
    fm1_led_key(panel.btn[B_SAVE], oa_page == OA_SAVE);
    fm1_led_key(panel.btn[B_ARP],  org_patch[OP_SCENE] == 3u);
    fm1_led_key(panel.btn[B_OCTDN], song.octave < 0);
    fm1_led_key(panel.btn[B_OCTUP], song.octave > 0);
#if BOARD_SMK37
    smk_btn_leds();
#endif
}
