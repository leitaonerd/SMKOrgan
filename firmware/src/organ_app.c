/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 SMKOrgan Contributors (Giubiasco Mascioni 2008 Pipe Organ)
 * Built on the bare-metal SMK-37 Pro / Felucca graphics & UI framework (GPL-3.0-only). */
/* Giubiasco Pipe Organ 240x240 RGB565 Console UI (organ_app.c).
 *
 * Pages:
 *   0 HOME      — Mascioni Giubiasco stop console (all 22 stops across GO, POS, PED + couplers/acc)
 *   1 STOPS     — Full-name scrollable stop & coupler list (toggle via K4/K5)
 *   2 ACOUSTICS — Church reverb (HALL/CLOUD/ROOM), pipe chiff, wind sag, chest stereo, tremolo, balances
 *   3 GLOBAL    — Split mode & point, temperament (Tartini-Vallotti / Equal / Meantone), A4 tuning, pedal, MIDI
 *   4 SAVE      — Store current registration to flash user Setzer slots (USER 01..32)
 */

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define C_BG      RGB565(0x10, 0x0d, 0x0b)
#define C_PANEL   RGB565(0x18, 0x13, 0x10)
#define C_PANEL2  RGB565(0x26, 0x1e, 0x19)
#define C_SLOT    RGB565(0x09, 0x07, 0x06)
#define C_CREAM   RGB565(0xf2, 0xe8, 0xd4)
#define C_DIM     RGB565(0x8e, 0x82, 0x72)
#define C_GOLD    RGB565(0xf5, 0xb8, 0x41)
#define C_AMBER   RGB565(0xff, 0x99, 0x2a)
#define C_ORANGE  RGB565(0xff, 0x6a, 0x13)
#define C_TEAL    RGB565(0x28, 0xc4, 0x96)
#define C_BLUE    RGB565(0x45, 0x8f, 0xff)
#define C_CYAN    RGB565(0x38, 0xd8, 0xf2)
#define C_PURPLE  RGB565(0xc2, 0x6e, 0xff)
#define C_RED     RGB565(0xe0, 0x3b, 0x30)
#define C_CHR_HI  RGB565(0xe6, 0xd8, 0xbe)
#define C_CHR     RGB565(0xa6, 0x92, 0x72)
#define C_CHR_LO  RGB565(0x5a, 0x4b, 0x38)
#define C_POP     RGB565(0x1e, 0x18, 0x14)
#define C_HOT     RGB565(0x33, 0x29, 0x20)

#if BOARD_SMK37
static uint32_t smk_buttons(uint32_t pressed);
static void smk_draw(void);
static uint32_t smk_sig(void);
static void smk_btn_leds(void);
static uint8_t smk_pad_bank; /* 0 = GO+ACC, 1 = POS+PED, 2 = SETZER 1-16 */
#endif

static uint8_t smk_ped_fn;   /* 0 = SUSTAIN, 1 = NEXT SETZER */
static uint8_t smk_ped_rev;  /* 0 = NORMAL, 1 = REVERSE */

enum { OA_HOME = 0, OA_STOPS = 1, OA_FX = 2, OA_GLO = 3, OA_SAVE = 4 };
static uint8_t oa_page;
static uint8_t oa_stop_cur, oa_stop_top;
static uint8_t oa_fx_cur, oa_fx_top;
static uint8_t oa_glo_cur, oa_glo_top;
static uint8_t oa_save_slot;
static uint32_t oa_sig_prev = 0xFFFFFFFFu;
static char oa_msg[36];
static uint32_t oa_msg_until;
static uint8_t oa_msg_low;

/* ----------------------------------------------------- pixel & text utils --- */
static uint16_t px_get(int32_t x, int32_t y)
{
    y += cv_oy;
    if ((uint32_t)x >= cv_w || (uint32_t)y >= cv_h)
        return 0;
    return swap16(cv_px[(uint32_t)y * cv_w + (uint32_t)x]);
}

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

/* Warm Mascioni walnut wood header with subtle grain */
static void wood(int32_t x, int32_t y, int32_t w, int32_t h)
{
    static const uint16_t W[3] = {RGB565(0x4a, 0x22, 0x0e), RGB565(0x74, 0x39, 0x18), RGB565(0x52, 0x26, 0x10)};
    int32_t i, j;
    for (j = y; j < y + h; j++)
        if (oa_row_in(j))
            for (i = x; i < x + w; i++) {
                int32_t t = (j - y) * 512 / (h > 1 ? h - 1 : 1);
                uint16_t c = t < 256 ? mix(W[0], W[1], t) : mix(W[1], W[2], t - 256);
                int32_t g = (i * 3 + (j - y) * 17 + ((i * i) >> 7)) % 23;
                if (g < 2)
                    c = mix(c, RGB565(0x2e, 0x14, 0x08), 110);
                else if (g == 9)
                    c = mix(c, RGB565(0xa8, 0x5c, 0x2a), 64);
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

/* ----------------------------------------------------- preset helpers --- */
static const char *const SPLIT_NAMES[4] = {"GO FULL", "POS FULL", "SPLIT I/II", "SPLIT P/II"};
static const char *const TEMP_NAMES[3]  = {"VALLOTTI", "EQUAL 12", "MEANTONE"};
static const char *const RVB_NAMES[5]   = {"ROOM", "SPRING", "HALL", "PLATE", "CLOUD"};
static const char *const NOTE_NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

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
    TSEL->p[P_REV] = (int16_t)GIU_PRESETS[pi].rev_send;
    song.g[G_RTYPE] = (int16_t)ORG_RVB[pi][0];
    song.g[G_RSIZE] = (int16_t)ORG_RVB[pi][1];
    song.g[G_RDAMP] = 74; /* Warm church nave air absorption */
    panic_req |= 1u;
    {
        char b[36];
        fmt_int(b, (int32_t)(pi + 1u));
        {
            uint32_t l = str_len(b);
            b[l++] = ' ';
            str_cpy(b + l, ORG_PRESETS[pi].name, sizeof b - l);
        }
        oa_flash(b);
    }
}

static void oa_preset(int32_t dir)
{
    int32_t n = (int32_t)TSEL->preset + dir;
    while (n < 0)
        n += (int32_t)ORG_NFACTORY;
    oa_load_factory((uint32_t)n % ORG_NFACTORY);
}

static void oa_cfg_load(void)
{
    /* Persistent user config in settings.c set_bytes[0][..] */
    uint8_t *cfg = set_bytes[0];
    if (cfg[0] == 0x47u && cfg[1] == 0x49u) { /* "GI" magic */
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
    cfg[1] = 0x49u;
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
        wood(0, 0, 240, 74);
        brass_trim(0, 74, 240);
        ctext(120, 20, &AF_L, "SMKORGAN", C_GOLD, C_PANEL);
        ctext(120, 52, &AF_S, "GIUBIASCO  MASCIONI 2008", C_CREAM, C_PANEL);

        /* Stylized golden organ facade pipes */
        {
            static const uint8_t PH[13] = {54, 48, 42, 36, 32, 38, 60, 38, 32, 36, 42, 48, 54};
            uint32_t p;
            for (p = 0u; p < 13u; p++) {
                int32_t px = 38 + (int32_t)p * 13;
                int32_t ph = PH[p];
                int32_t py = 152 - ph;
                cv_rect(px, py, 9, ph, C_CHR);
                cv_rect(px + 2, py, 3, ph, C_CHR_HI);
                cv_rect(px + 7, py, 2, ph, C_CHR_LO);
                cv_rect(px + 1, 145, 7, 3, C_GOLD); /* pipe mouth */
            }
            wood(28, 152, 184, 14);
            brass_trim(28, 152, 184);
        }

        ctext(120, 178, &AF_M, "22 STOPS  2 MAN + PED", C_CREAM, C_BG);
        ctext(120, 200, &AF_S, "TARTINI-VALLOTTI  44.1 kHz", C_GOLD, C_BG);
        ctext(120, 220, &AF_X, ORGANVAVE_VERSION, C_DIM, C_BG);
        cv_blit(0u, y);
    }
    cv_oy = 0;
}

static void oa_init(void)
{
    oa_cfg_load();
    oa_page = OA_HOME;
    oa_stop_cur = oa_stop_top = 0u;
    oa_fx_cur = oa_fx_top = 0u;
    oa_glo_cur = oa_glo_top = 0u;
    oa_save_slot = 0u;
    oa_load_factory(0u); /* Boot into 01 PRINCIPALE 8' with lush Giubiasco church Hall reverb! */
    oa_msg_until = 0u;
    oa_sig_prev = 0xFFFFFFFFu;
}

/* ----------------------------------------------------- MIDI CC polling --- */
static void oa_cc_poll(void)
{
    uint32_t cc;
    for (cc = 20u; cc <= 47u; cc++) {
        if ((fm_cc_pend[cc >> 5] >> (cc & 31u)) & 1u) {
            uint8_t val = fm_cc_rx[cc];
            fm_cc_pend[cc >> 5] &= ~(1u << (cc & 31u));
            if (cc <= 41u) {
                uint32_t sid = cc - 20u;
                org_set(OP_STOP0 + sid, val >= 64u ? 1u : 0u);
            } else {
                uint32_t acc = cc - 42u; /* 0..5: I/II, I/P, II/P, TREM, ZIMB, TUTTI */
                org_set(OP_CPL_I_II + acc, val >= 64u ? 1u : 0u);
            }
        }
    }
}

/* ------------------------------------------------------- screen drawing --- */
static void draw_header(const char *title, const char *right_lbl)
{
    wood(0, 0, 240, 26);
    brass_trim(0, 26, 240);
    ltext(7, 6, &AF_M, title, C_GOLD, C_PANEL);
    if (right_lbl)
        rtext(233, 8, &AF_S, right_lbl, C_CREAM, C_PANEL);
}

static void draw_stop_pill(int32_t x, int32_t y, int32_t w, int32_t h,
                           const char *lbl, uint8_t on, uint16_t col_on)
{
    uint16_t fill = on ? mix(C_PANEL, col_on, 64) : C_SLOT;
    uint16_t bdr  = on ? col_on : C_PANEL2;
    uint16_t fg   = on ? C_CREAM : C_DIM;
    box_fill(x, y, w, h, fill, bdr);
    if (on)
        cv_rect(x + 2, y + 2, 3, h - 4, col_on);
    ctext(x + w / 2 + (on ? 1 : 0), y + (h - AF_X.h) / 2 + 1, &AF_X, lbl, fg, fill);
}

/* Short 4-5 char console drawknob tags for the compact 22-stop home view */
static const char *const STOP_TAG[GIU_NSTOPS] = {
    "PRI8", "GAM8", "FLC8", "VOC8", "OTT4",
    "FL4",  "XV2",  "CORN", "RIPI", "VCEL",
    "BOR8", "FLA4", "QUI2", "PR2",
    "TERZ", "LARI", "CIMB", "REGA",
    "SUB16","FLP8", "OTP4", "FAG16"
};

static void draw_home(void)
{
    uint32_t eff = giu_effective_stops();
    uint32_t i;
    char hdr_r[24], b[32];

    /* Top header: GIUBIASCO + active preset */
    fmt_int(hdr_r, (int32_t)(TSEL->preset + 1u));
    {
        uint32_t l = str_len(hdr_r);
        hdr_r[l++] = ' ';
        str_cpy(hdr_r + l, ORG_PRESETS[TSEL->preset % ORG_NFACTORY].name, sizeof hdr_r - l);
    }
    draw_header("GIUBIASCO", hdr_r);

    /* II. GRANDE ORGANO (10 stops: 2 rows x 5) */
    ltext(6, 31, &AF_X, "II. GRANDE ORGANO", C_GOLD, C_BG);
    rtext(234, 31, &AF_X, SPLIT_NAMES[org_patch[OP_SPLIT_MODE] & 3u], C_AMBER, C_BG);
    for (i = 0u; i < 10u; i++) {
        int32_t col = (int32_t)(i % 5u), row = (int32_t)(i / 5u);
        uint16_t c = (i == 3u) ? C_AMBER : C_GOLD;
        draw_stop_pill(4 + col * 47, 43 + row * 21, 45, 19, STOP_TAG[i], (uint8_t)((eff >> i) & 1u), c);
    }

    /* I. POSITIVO TERGALE (8 stops: 2 rows x 4) */
    ltext(6, 89, &AF_X, "I. POSITIVO TERGALE", C_TEAL, C_BG);
    rtext(234, 89, &AF_X, TEMP_NAMES[org_patch[OP_TEMP] % 3u], C_DIM, C_BG);
    for (i = 0u; i < 8u; i++) {
        int32_t col = (int32_t)(i % 4u), row = (int32_t)(i / 4u);
        draw_stop_pill(4 + col * 59, 101 + row * 21, 56, 19, STOP_TAG[10u + i], (uint8_t)((eff >> (10u + i)) & 1u), C_TEAL);
    }

    /* PEDALE (4 stops: 1 row x 4) */
    ltext(6, 146, &AF_X, "PEDALE", C_BLUE, C_BG);
    str_cpy(b, "OCT ", sizeof b);
    fmt_int(b + 4, song.octave);
    rtext(234, 146, &AF_X, b, C_DIM, C_BG);
    for (i = 0u; i < 4u; i++) {
        draw_stop_pill(4 + (int32_t)i * 59, 158, 56, 19, STOP_TAG[18u + i], (uint8_t)((eff >> (18u + i)) & 1u), C_BLUE);
    }

    /* Couplers & Accessories row (6 badges) */
    {
        static const char *const ALBL[6] = {"I/II", "I/P", "II/P", "TREM", "ZIMB", "TUTTI"};
        const uint16_t ACOL[6] = {C_CYAN, C_CYAN, C_CYAN, C_PURPLE, C_CREAM, C_RED};
        uint8_t tut = org_patch[OP_TUTTI];
        for (i = 0u; i < 6u; i++) {
            uint8_t on = org_patch[OP_CPL_I_II + i] | (i < 3u ? tut : 0u);
            draw_stop_pill(4 + (int32_t)i * 39, 182, 37, 18, ALBL[i], on, ACOL[i]);
        }
    }

    /* Bottom status bar: Pad bank + Swell + Reverb + Chiff bars */
    cv_rect(0, 205, 240, 35, C_PANEL);
    brass_trim(0, 204, 240);
    {
        static const char *const PB[3] = {"PADS: GO+ACC", "PADS: POS+PED", "PADS: SETZER"};
#if BOARD_SMK37
        const char *pstr = PB[smk_pad_bank % 3u];
#else
        const char *pstr = PB[0];
#endif
        int32_t expr_pct = (int32_t)((60u - (org_patch[OP_EXPR] <= 60u ? org_patch[OP_EXPR] : 60u)) * 100u / 60u);
        int32_t rev_pct  = (int32_t)(TSEL->p[P_REV] * 100 / 127);
        int32_t chf_pct  = (int32_t)org_patch[OP_CHIFF];

        ltext(6, 209, &AF_X, pstr, C_GOLD, C_PANEL);
        rtext(234, 209, &AF_X, RVB_NAMES[song.g[G_RTYPE] % 5], C_DIM, C_PANEL);

        /* Compact live meters */
        ltext(6, 224, &AF_X, "SWL", C_DIM, C_PANEL);
        cv_rect(30, 226, 44, 6, C_SLOT);
        cv_rect(30, 226, expr_pct * 44 / 100, 6, C_GOLD);

        ltext(82, 224, &AF_X, "REV", C_DIM, C_PANEL);
        cv_rect(106, 226, 44, 6, C_SLOT);
        cv_rect(106, 226, rev_pct * 44 / 100, 6, C_TEAL);

        ltext(158, 224, &AF_X, "CHF", C_DIM, C_PANEL);
        cv_rect(182, 226, 48, 6, C_SLOT);
        cv_rect(182, 226, chf_pct * 48 / 100, 6, C_BLUE);
    }
}

/* ------------------------------------------------ scrollable list screens --- */
static void draw_list_row(int32_t y, const char *label, const char *val, uint8_t sel, uint16_t val_col)
{
    uint16_t bg = sel ? C_HOT : C_BG;
    cv_rect(0, y, 240, 22, bg);
    if (sel)
        cv_rect(0, y, 4, 22, C_GOLD);
    ltext(10, y + 4, &AF_S, label, sel ? C_CREAM : C_DIM, bg);
    rtext(232, y + 4, &AF_S, val, val_col, bg);
}

static void draw_stops_page(void)
{
    static const char *const ACC_FULL[6] = {
        "Coupler I al II", "Coupler I al Pedale", "Coupler II al Pedale",
        "Tremolo (Positivo)", "Zimbelstern (Bells)", "TUTTI (Organo Pleno)"
    };
    uint32_t eff = giu_effective_stops();
    uint32_t row;
    draw_header("STOPS & COUPLERS", "22 + 6");
    for (row = 0u; row < 9u; row++) {
        uint32_t idx = oa_stop_top + row;
        int32_t y = 32 + (int32_t)row * 22;
        if (idx >= GIU_NSTOPS + 6u)
            break;
        if (idx < GIU_NSTOPS) {
            uint8_t on = (uint8_t)((eff >> idx) & 1u);
            uint16_t col = GIU_STOPS[idx].div == GIU_DIV_GO ? C_GOLD
                         : GIU_STOPS[idx].div == GIU_DIV_POS ? C_TEAL : C_BLUE;
            draw_list_row(y, GIU_STOPS[idx].full_name, on ? "ON" : "off", idx == oa_stop_cur, on ? col : C_DIM);
        } else {
            uint32_t a = idx - GIU_NSTOPS;
            uint8_t on = org_patch[OP_CPL_I_II + a];
            draw_list_row(y, ACC_FULL[a], on ? "ON" : "off", idx == oa_stop_cur, on ? C_CYAN : C_DIM);
        }
    }
}

#define N_FX_ROWS 9u
static void draw_fx_page(void)
{
    static const char *const LAB[N_FX_ROWS] = {
        "Reverb Type", "Reverb Mix", "Reverb Size", "Reverb Tone",
        "Pipe Chiff", "Windchest Sag", "Chest Stereo", "Positivo Balance", "Pedale Balance"
    };
    uint32_t i;
    char v[16];
    draw_header("ACOUSTICS & WIND", "NAVE");
    for (i = 0u; i < N_FX_ROWS; i++) {
        int32_t y = 32 + (int32_t)i * 22;
        switch (i) {
        case 0: str_cpy(v, RVB_NAMES[song.g[G_RTYPE] % 5], sizeof v); break;
        case 1: fmt_int(v, TSEL->p[P_REV] * 100 / 127); str_cpy(v + str_len(v), "%", 4); break;
        case 2: fmt_int(v, song.g[G_RSIZE] * 100 / 127); str_cpy(v + str_len(v), "%", 4); break;
        case 3: fmt_int(v, song.g[G_RDAMP] * 100 / 127); str_cpy(v + str_len(v), "%", 4); break;
        case 4: fmt_int(v, org_patch[OP_CHIFF]); str_cpy(v + str_len(v), "%", 4); break;
        case 5: fmt_int(v, org_patch[OP_WINDSAG]); str_cpy(v + str_len(v), "%", 4); break;
        case 6: fmt_int(v, org_patch[OP_STEREO]); str_cpy(v + str_len(v), "%", 4); break;
        case 7: fmt_int(v, org_patch[OP_POS_BAL]); str_cpy(v + str_len(v), "%", 4); break;
        default: fmt_int(v, org_patch[OP_PED_BAL]); str_cpy(v + str_len(v), "%", 4); break;
        }
        draw_list_row(y, LAB[i], v, i == oa_fx_cur, i == oa_fx_cur ? C_GOLD : C_CREAM);
    }
}

#define N_GLO_ROWS 9u
static void draw_glo_page(void)
{
    static const char *const LAB[N_GLO_ROWS] = {
        "Keyboard Split", "Split Point", "Temperament", "Tuning A4",
        "Pedal Function", "Pedal Polarity", "GO MIDI Ch", "POS MIDI Ch", "PED MIDI Ch"
    };
    uint32_t i;
    char v[16];
    draw_header("CONSOLE & MIDI", "GLOBAL");
    for (i = 0u; i < N_GLO_ROWS; i++) {
        int32_t y = 32 + (int32_t)i * 22;
        switch (i) {
        case 0: str_cpy(v, SPLIT_NAMES[org_patch[OP_SPLIT_MODE] & 3u], sizeof v); break;
        case 1: fmt_midi_note(v, 36u + org_patch[OP_SPLIT_PT]); break;
        case 2: str_cpy(v, TEMP_NAMES[org_patch[OP_TEMP] % 3u], sizeof v); break;
        case 3: fmt_int(v, (int32_t)org_tune_hz); str_cpy(v + str_len(v), " Hz", 5); break;
        case 4: str_cpy(v, smk_ped_fn ? "NEXT SETZ" : "SUSTAIN", sizeof v); break;
        case 5: str_cpy(v, smk_ped_rev ? "REVERSE" : "NORMAL", sizeof v); break;
        case 6: if (fm_ch_up) fmt_int(v, fm_ch_up); else str_cpy(v, "ALL", sizeof v); break;
        case 7: if (fm_ch_lo) fmt_int(v, fm_ch_lo); else str_cpy(v, "OFF", sizeof v); break;
        default: if (fm_ch_pd) fmt_int(v, fm_ch_pd); else str_cpy(v, "OFF", sizeof v); break;
        }
        draw_list_row(y, LAB[i], v, i == oa_glo_cur, i == oa_glo_cur ? C_GOLD : C_CREAM);
    }
}

static void draw_save_page(void)
{
    char b[32];
    draw_header("SAVE SETZER", "FLASH");
    ctext(120, 62, &AF_M, "Save Registration to Slot:", C_CREAM, C_BG);
    str_cpy(b, "USER SETZER ", sizeof b);
    fmt_int(b + str_len(b), (int32_t)(oa_save_slot + 1u));
    box_fill(34, 96, 172, 34, C_PANEL2, C_GOLD);
    ctext(120, 106, &AF_M, b, C_GOLD, C_PANEL2);
    ctext(120, 152, &AF_S, "K2/K3: choose slot", C_DIM, C_BG);
    ctext(120, 172, &AF_S, "SAVE again to write", C_CREAM, C_BG);
    ctext(120, 192, &AF_S, "HOME to cancel", C_DIM, C_BG);
}

static void draw_toast(void)
{
    int32_t y;
    if (!oa_msg[0] || (int32_t)(oa_msg_until - fm1_ms) <= 0)
        return;
    y = oa_msg_low ? 174 : 104;
    box_fill(16, y, 208, 28, C_POP, C_GOLD);
    ctext(120, y + 7, &AF_S, oa_msg, C_CREAM, C_POP);
}

static uint32_t oa_signature(void)
{
    uint32_t h = 2166136261u, i;
    const uint8_t *p = org_patch;
#if BOARD_SMK37
    uint32_t s = smk_sig();
    if (s)
        return s;
    h = (h ^ smk_pad_bank) * 16777619u;
#endif
    h = (h ^ oa_page) * 16777619u;
    h = (h ^ TSEL->preset) * 16777619u;
    h = (h ^ (uint32_t)(TSEL->p[P_REV] & 0xFF)) * 16777619u;
    h = (h ^ (uint32_t)(song.g[G_RTYPE] & 0xFF)) * 16777619u;
    h = (h ^ (uint32_t)(song.g[G_RSIZE] & 0xFF)) * 16777619u;
    h = (h ^ (uint32_t)(song.octave + 8)) * 16777619u;
    h = (h ^ oa_stop_cur ^ (oa_fx_cur << 6) ^ (oa_glo_cur << 12) ^ (oa_save_slot << 18)) * 16777619u;
    h = (h ^ org_tune_hz ^ (smk_ped_fn << 9) ^ (smk_ped_rev << 10)) * 16777619u;
    h = (h ^ fm_ch_up ^ (fm_ch_lo << 5) ^ (fm_ch_pd << 10)) * 16777619u;
    if (oa_msg[0] && (int32_t)(oa_msg_until - fm1_ms) > 0)
        h = (h ^ oa_msg_until ^ (uint32_t)oa_msg[0] ^ ((uint32_t)oa_msg[3] << 8)) * 16777619u;
    for (i = 0u; i < 42u; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static void oa_draw(void)
{
    uint32_t sig = oa_signature(), y;
    if (sig == oa_sig_prev && !ui.force)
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
            if (oa_page == OA_HOME)
                draw_home();
            else if (oa_page == OA_STOPS)
                draw_stops_page();
            else if (oa_page == OA_FX)
                draw_fx_page();
            else if (oa_page == OA_GLO)
                draw_glo_page();
            else
                draw_save_page();
            draw_toast();
        }
        cv_blit(0u, y);
    }
    cv_oy = 0;
}

/* ------------------------------------------------------- button & enc UI --- */
static void oa_fx_adjust(uint32_t row, int32_t d)
{
    int32_t v;
    if (!d)
        return;
    switch (row) {
    case 0:
        v = ((int32_t)song.g[G_RTYPE] + d + 5) % 5;
        song.g[G_RTYPE] = (int16_t)v;
        break;
    case 1:
        TSEL->p[P_REV] = (int16_t)clamp(TSEL->p[P_REV] + d * 4, 0, 127);
        break;
    case 2:
        song.g[G_RSIZE] = (int16_t)clamp(song.g[G_RSIZE] + d * 4, 0, 127);
        break;
    case 3:
        song.g[G_RDAMP] = (int16_t)clamp(song.g[G_RDAMP] + d * 4, 0, 127);
        break;
    case 4:
        org_set(OP_CHIFF, (uint32_t)clamp((int32_t)org_patch[OP_CHIFF] + d * 5, 0, 100));
        break;
    case 5:
        org_set(OP_WINDSAG, (uint32_t)clamp((int32_t)org_patch[OP_WINDSAG] + d * 5, 0, 100));
        break;
    case 6:
        org_set(OP_STEREO, (uint32_t)clamp((int32_t)org_patch[OP_STEREO] + d * 5, 0, 100));
        break;
    case 7:
        org_set(OP_POS_BAL, (uint32_t)clamp((int32_t)org_patch[OP_POS_BAL] + d * 4, 0, 100));
        break;
    default:
        org_set(OP_PED_BAL, (uint32_t)clamp((int32_t)org_patch[OP_PED_BAL] + d * 4, 0, 100));
        break;
    }
}

static void oa_glo_adjust(uint32_t row, int32_t d)
{
    if (!d)
        return;
    switch (row) {
    case 0:
        org_set(OP_SPLIT_MODE, (uint32_t)(((int32_t)org_patch[OP_SPLIT_MODE] + d + 4) % 4));
        break;
    case 1:
        org_set(OP_SPLIT_PT, (uint32_t)clamp((int32_t)org_patch[OP_SPLIT_PT] + d, 0, 48));
        break;
    case 2:
        org_set(OP_TEMP, (uint32_t)(((int32_t)org_patch[OP_TEMP] + d + 3) % 3));
        break;
    case 3:
        org_set_tuning((uint32_t)clamp((int32_t)org_tune_hz + d, 415, 446));
        oa_cfg_save();
        break;
    case 4:
        smk_ped_fn = (uint8_t)!smk_ped_fn;
        oa_cfg_save();
        break;
    case 5:
        smk_ped_rev = (uint8_t)!smk_ped_rev;
        oa_cfg_save();
        break;
    case 6:
        fm_ch_up = (uint8_t)(((int32_t)fm_ch_up + d + 17) % 17);
        oa_cfg_save();
        break;
    case 7:
        fm_ch_lo = (uint8_t)(((int32_t)fm_ch_lo + d + 17) % 17);
        oa_cfg_save();
        break;
    default:
        fm_ch_pd = (uint8_t)(((int32_t)fm_ch_pd + d + 17) % 17);
        oa_cfg_save();
        break;
    }
}

static void oa_input(void)
{
    uint32_t pressed = fm1_input_edges(0);
    int32_t ep, es, ea, ek1, ek2, ek3, ek4;

    midi_pc_poll();
    oa_cc_poll();

#if BOARD_SMK37
    pressed = smk_buttons(pressed);
#endif

    if (pressed)
        ui_touched();

    if ((pressed >> panel.btn[B_HOME]) & 1u) {
        oa_page = OA_HOME;
        oa_msg[0] = 0;
    }
    if ((pressed >> panel.btn[B_EDIT]) & 1u) {
        oa_page = (oa_page == OA_STOPS) ? OA_HOME : OA_STOPS;
        oa_msg[0] = 0;
    }
    if ((pressed >> panel.btn[B_FX]) & 1u) {
        oa_page = (oa_page == OA_FX) ? OA_HOME : OA_FX;
        oa_msg[0] = 0;
    }
    if ((pressed >> panel.btn[B_GLO]) & 1u) {
        oa_page = (oa_page == OA_GLO) ? OA_HOME : OA_GLO;
        oa_msg[0] = 0;
    }
    if ((pressed >> panel.btn[B_SAVE]) & 1u) {
        if (oa_page == OA_SAVE) {
            up_rec_t rec;
            char nm[16];
            str_cpy(nm, "SETZER ", sizeof nm);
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
        if (song.octave > -2) {
            song.octave--;
            panic_req |= 1u;
            oa_flash("OCTAVE DOWN");
        }
    }
    if ((pressed >> panel.btn[B_OCTUP]) & 1u) {
        if (song.octave < 2) {
            song.octave++;
            panic_req |= 1u;
            oa_flash("OCTAVE UP");
        }
    }
    if ((pressed >> panel.btn[B_ENV]) & 1u) {
        org_set(OP_TREM, org_patch[OP_TREM] ? 0u : 1u);
        oa_flash(org_patch[OP_TREM] ? "Tremolo: ON" : "Tremolo: OFF");
    }
    if ((pressed >> panel.btn[B_LFO]) & 1u) {
        org_set(OP_ZIMB, org_patch[OP_ZIMB] ? 0u : 1u);
        oa_flash(org_patch[OP_ZIMB] ? "Zimbelstern: ON" : "Zimbelstern: OFF");
    }
    if ((pressed >> panel.btn[B_ARP]) & 1u) {
        org_set(OP_TUTTI, org_patch[OP_TUTTI] ? 0u : 1u);
        oa_flash(org_patch[OP_TUTTI] ? "TUTTI: ON" : "TUTTI: OFF");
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
        /* Direct musical controls on HOME via K5..K8 (EN_K1..EN_K4) and K3/K4! */
        if (es)
            oa_preset(es > 0 ? 1 : -1);
        if (ea) {
            org_set(OP_TEMP, (uint32_t)(((int32_t)org_patch[OP_TEMP] + (ea > 0 ? 1 : -1) + 3) % 3));
            oa_flash(TEMP_NAMES[org_patch[OP_TEMP] % 3u]);
        }
        if (ek1) {
            int32_t ex = clamp((int32_t)org_patch[OP_EXPR] - ek1 * 2, 0, 60);
            org_set(OP_EXPR, (uint32_t)ex);
        }
        if (ek2)
            TSEL->p[P_REV] = (int16_t)clamp(TSEL->p[P_REV] + ek2 * 4, 0, 127);
        if (ek3)
            org_set(OP_CHIFF, (uint32_t)clamp((int32_t)org_patch[OP_CHIFF] + ek3 * 5, 0, 100));
        if (ek4)
            song.g[G_RSIZE] = (int16_t)clamp(song.g[G_RSIZE] + ek4 * 4, 0, 127);
    } else if (oa_page == OA_STOPS) {
        if (es) {
            int32_t n = clamp((int32_t)oa_stop_cur + es, 0, (int32_t)(GIU_NSTOPS + 5u));
            oa_stop_cur = (uint8_t)n;
            if (oa_stop_cur < oa_stop_top)
                oa_stop_top = oa_stop_cur;
            if (oa_stop_cur >= oa_stop_top + 9u)
                oa_stop_top = (uint8_t)(oa_stop_cur - 8u);
        }
        if (ea || ek1) {
            if (oa_stop_cur < GIU_NSTOPS)
                giu_toggle_stop(oa_stop_cur);
            else {
                uint32_t a = oa_stop_cur - GIU_NSTOPS;
                org_set(OP_CPL_I_II + a, org_patch[OP_CPL_I_II + a] ? 0u : 1u);
            }
        }
    } else if (oa_page == OA_FX) {
        if (es)
            oa_fx_cur = (uint8_t)clamp((int32_t)oa_fx_cur + es, 0, (int32_t)(N_FX_ROWS - 1u));
        if (ea || ek1)
            oa_fx_adjust(oa_fx_cur, ea ? ea : ek1);
    } else if (oa_page == OA_GLO) {
        if (es)
            oa_glo_cur = (uint8_t)clamp((int32_t)oa_glo_cur + es, 0, (int32_t)(N_GLO_ROWS - 1u));
        if (ea || ek1)
            oa_glo_adjust(oa_glo_cur, ea ? ea : ek1);
    } else if (oa_page == OA_SAVE) {
        if (es)
            oa_save_slot = (uint8_t)(((int32_t)oa_save_slot + es + (int32_t)UP_SLOTS) % (int32_t)UP_SLOTS);
    }
}

static void oa_leds(void)
{
    fm1_led_key(panel.btn[B_HOME], oa_page == OA_HOME);
    fm1_led_key(panel.btn[B_EDIT], oa_page == OA_STOPS);
    fm1_led_key(panel.btn[B_FX],   oa_page == OA_FX);
    fm1_led_key(panel.btn[B_GLO],  oa_page == OA_GLO);
    fm1_led_key(panel.btn[B_SAVE], oa_page == OA_SAVE);
    fm1_led_key(panel.btn[B_ENV],  org_patch[OP_TREM] != 0u);
    fm1_led_key(panel.btn[B_LFO],  org_patch[OP_ZIMB] != 0u);
    fm1_led_key(panel.btn[B_ARP],  org_patch[OP_TUTTI] != 0u);
    fm1_led_key(panel.btn[B_OCTDN], song.octave < 0);
    fm1_led_key(panel.btn[B_OCTUP], song.octave > 0);
#if BOARD_SMK37
    smk_btn_leds();
#endif
}
