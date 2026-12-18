/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 SMKOrgan Contributors (Giubiasco Mascioni 2008 Pipe Organ)
 * Built on the bare-metal SMK-37 Pro / Felucca platform (GPL-3.0-only). */
/* GIUBIASCO v0.2 EXTREME FIDELITY ADPCM ROMPLER ENGINE (eng_organ.c)
 *
 * Authentic 4-bit IMA-ADPCM pipe organ engine built directly from the 48 kHz / 24-bit
 * Mascioni 2008 (Santa Maria Assunta, Giubiasco) recordings (9 banks, 57 zones, ~393 KB Flash):
 *
 *   - Pedale (3 pure additive layers, always resident in .pool SRAM = ~84 KB):
 *       Level 0: Flauto 8'
 *       Level 1: Subbasso 16' + Flauto 8'
 *       Level 2: Subbasso 16' + Flauto 8' + Contro Fagotto 16'
 *   - Grande Organo I (active bank cached in .pool SRAM = 64 KB slot):
 *       Level 0: Flauto a camino 8'
 *       Level 1: Principale 8' + Flauto a camino 8' + Viola da Gamba 8'
 *       Level 2: Tutti GO (com Cornetto, sem Voce Umana / Violoncello)
 *   - Manual Auxiliar II / Positivo Tergale (active bank cached in .pool SRAM = 64 KB slot):
 *       Level 0: Bordone 8' + Flauto 4'
 *       Level 1: Bordone 8' + Flauto 4' + Principale 2' + Terza 1-3/5' + Quinta 2-2/3'
 *       Level 2: Tutti Auxiliar (com Cimbalo 2f & Regale 8', sem Tremolo / Zimbelstern)
 *
 * DSP Highlights:
 *   - 32 polyphonic voices with freestanding integer IMA-ADPCM decoder + 4-point
 *     Catmull-Rom / Hermite spline resampler (zero libm, zero 64-bit mul in hot loop!).
 *   - Zero SPI Flash XIP reads inside the audio ISR (100% active samples run from .pool SRAM!).
 *   - Mathematically click-free fixed-point ADPCM looping (exact loop_pred / loop_idx).
 *   - Momentary Sustain Pedal -> Auto-Bass Coupler (lowest manual note -> Pedale 1 octave down).
 *   - C/C# windchest stereo placement, windchest sag, acoustic Swell Box (gain + shutter LP),
 *     Tartini-Vallotti / Equal 12-TET / 1/4-Comma Meantone temperaments.
 */
#include "giubiasco_rom.h"

/* ----------------------------------------------------- patch byte layout --- */
enum {
    /* 0..6: 3-division levels, independent enables, and active global scene */
    OP_GO_LVL     = 0,   /* 0 Suave, 1 Medio, 2 Tutti */
    OP_AUX_LVL    = 1,   /* 0 Suave, 1 Medio, 2 Tutti */
    OP_PED_LVL    = 2,   /* 0 Flauto 8', 1 Subbasso+Flauto, 2 Sub+Fl+Fagotto */
    OP_GO_ON      = 3,   /* 0 off, 1 on */
    OP_AUX_ON     = 4,   /* 0 off, 1 on */
    OP_PED_ON     = 5,   /* 0 off (momentary via pedal), 1 latched on */
    OP_SCENE      = 6,   /* 0..3 = Global Scenes 1..4, 4 = Custom */
    /* 7..16: keyboard split, temperament, voicing & expression */
    OP_SPLIT_MODE = 7,   /* 0 LAYER GO+AUX, 1 SPLIT GO|AUX, 2 SPLIT PED|MAN */
    OP_SPLIT_PT   = 8,   /* split MIDI note = 36 + val (default 24 = C4 / MIDI 60) */
    OP_TEMP       = 9,   /* 0 Tartini-Vallotti, 1 Equal 12-TET, 2 Meantone 1/4 */
    OP_WINDSAG    = 10,  /* 0..100 mechanical windchest pressure sag */
    OP_STEREO     = 11,  /* 0..100 C/C# windchest stereo width */
    OP_AUX_BAL    = 12,  /* 0..100 Manual Auxiliar II balance */
    OP_PED_BAL    = 13,  /* 0..100 Pedale balance */
    OP_EXPR       = 14,  /* 0..60 Swell box attenuation (0 = open, 60 = -30 dB) */
    OP_PED_OCT    = 15,  /* 0 = AUTO -1 OCT (default), 1 = NATIVE 0 OCT */
    OP_GO_BAL     = 16,  /* 0..100 Grande Organo I balance */
    /* 38..41: 3-band stereo acoustic EQ (shared with fx.c eng_eq.c) */
    OP_EQ_LOW     = 38,
    OP_EQ_MID     = 39,
    OP_EQ_FREQ    = 40,
    OP_EQ_HIGH    = 41,
    /* 63: split compatibility mirror for midi_control.c */
    OP_SPLIT      = 63,
    ORG_PSIZE     = 90u
};

/* Compatibility aliases for shared Felucca infrastructure */
#define OP_UB OP_GO_LVL

static inline uint32_t org_c9(uint32_t b) { return b <= 8u ? (b == 0u ? 4u : b) : 4u; }
static inline int32_t org_c11(uint32_t b) { return b <= 10u ? (b == 0u ? 0 : (int32_t)b - 5) : 0; }
static inline uint32_t org_ci(uint32_t id, uint32_t b)
{
    if (id == OP_SPLIT_PT)
        return b <= 48u ? b : 24u;
    return b;
}

/* -------------------------------------------------------- global patch --- */
static uint8_t org_patch[ORG_PSIZE];
static volatile uint32_t org_pgen;
static uint32_t org_pgen_seen = 0xFFFFFFFFu;

/* Shared with fx.c / audio.c / seq.c / midi_control.c */
static volatile uint32_t audio_t5_q8, audio_t5_rem;
static volatile uint8_t org_dbp_mode, org_dbp_key;
static volatile uint16_t cpu_pop;
static volatile uint8_t org_shed_req;
uint8_t org_sustain;          /* momentary Auto-Bass Pedale coupler state (0/1) */

/* Stereo side buffer populated by org_track_render and consumed by fx.c mix_part */
static int32_t org_stereo_side[CTL];
static uint8_t org_stereo_valid;

/* ----------------------------------------------- .pool SRAM sample cache --- */
/* All 3 Pedale layers stay permanently resident in .pool SRAM (zero reload latency!).
 * Active GO bank and active AUX bank each live in a dedicated 64 KB .pool SRAM slot,
 * so the audio ISR NEVER performs random SPI Flash XIP reads! */
#define GIU_PED_CACHE_BYTES 94208u
#define GIU_MAN_CACHE_BYTES 65536u

static uint8_t giu_ram_ped[GIU_PED_CACHE_BYTES] __attribute__((section(".pool")));
static uint8_t giu_ram_go[GIU_MAN_CACHE_BYTES]  __attribute__((section(".pool")));
static uint8_t giu_ram_aux[GIU_MAN_CACHE_BYTES] __attribute__((section(".pool")));

static uint32_t giu_ped_base_off[3]; /* offset of banks 0,1,2 inside giu_ram_ped */
static uint32_t giu_man_rom_base[2]; /* ROM base offset of currently cached GO/AUX bank */
static volatile uint8_t giu_slot_want[2]   = { 3u, 6u };
static volatile uint8_t giu_slot_loaded[2] = { 255u, 255u };
static volatile uint8_t giu_div_ack[2];

/* ---------------------------------------------------- voice & organ state --- */
#define PO_NVOICE 32u
#define PO_QLEN 64u
#define PO_NKEY 160u    /* 0..60 GO (C2..C7), 64..124 AUX (C2..C7), 128..159 PED (C2..G4) */

typedef struct {
    uint8_t  active;
    uint8_t  gate;
    uint8_t  div;       /* 0 GO, 1 AUX, 2 PED */
    uint8_t  bank;      /* 0..8 */
    uint8_t  note;      /* sounding MIDI note (for voice matching & release) */
    uint8_t  zone_idx;  /* global index into GIU_ZONES[0..56] */
    uint8_t  step_idx;  /* IMA-ADPCM step index 0..88 */
    uint8_t  pad0;
    int16_t  pred;      /* IMA-ADPCM predictor -32768..32767 */
    uint16_t spos;      /* next source sample index to decode */
    uint32_t frac_q16;  /* fractional phase within current sample [0..65535] */
    uint32_t inc_q16;   /* source samples per 44.1 kHz output sample (Q16) */
    uint32_t age;
    const uint8_t *data;/* pointer into .pool SRAM bank cache */
    float    s0, s1, s2, s3; /* 4-point Catmull-Rom / Hermite history */
    float    env;
    float    rel_mult;
    float    gain;      /* zone voicing gain * normalization */
    float    pan_l, pan_r;
} po_voice_t;

static struct {
    uint8_t  keys[PO_NKEY];
    uint32_t kage[PO_NKEY];
    uint32_t kseq;
    uint32_t ndown;

    /* Manual held note tracking (for Auto-Bass lowest-note coupler!) */
    uint8_t  man_held[2][128];
    uint8_t  ped_direct[128];
    uint8_t  autobass_on;
    uint8_t  autobass_note;  /* logical manual MIDI note currently driving auto-bass */
    uint8_t  autobass_ped_n; /* sounding ped MIDI note (for clean release) */
    uint8_t  ped_cpl_prev;

    /* Event ring from org_key() -> audio ISR */
    uint8_t  q[PO_QLEN];
    uint8_t  qk[PO_QLEN];
    uint32_t nq;

    /* 32 ADPCM pipe voices */
    po_voice_t v[PO_NVOICE];
    uint32_t vage;
    uint32_t nacl;          /* active voice count (checked by settings.c) */

    /* Cached patch parameters */
    uint8_t  go_lvl, aux_lvl, ped_lvl;
    uint8_t  go_on, aux_on, ped_on;
    uint8_t  temp;
    uint8_t  ped_oct;
    float    go_bal, aux_bal, ped_bal;
    float    wind_sag_amt;
    float    stereo_w;

    /* Expression / Swell Box */
    uint16_t swell;          /* 0..32768 (Mod Wheel / CC7 / CC11) */
    float    expr_target;
    float    expr_cur;
    float    swell_lp_l, swell_lp_r;
    float    wind_sag;
} org;

static uint32_t org_tune_hz = 440u;

/* ----------------------------------------------------- helpers (no libm!) --- */
static inline float po_fabsf(float x) { return x < 0.0f ? -x : x; }

/* Release exponential factor per 44.1 kHz sample for release time ms (~60..120 ms):
 * Decay to -60 dB (0.001, ln=6.9078) over rel_ms -> 1 - 6.9078 / (rel_ms * 44.1). */
static float po_rel_mult(uint32_t rel_ms)
{
    float n = (float)(rel_ms < 25u ? 25u : rel_ms) * 44.1f;
    float m = 1.0f - (6.907755f / n);
    return m < 0.985f ? 0.985f : (m > 0.9997f ? 0.9997f : m);
}

/* ---------------------------------------------- SRAM Bank Cache Manager --- */
static void giu_load_ped_cache(void)
{
    uint32_t b, dst_off = 0u;
    for (b = 0u; b < 3u; b++) {
        const giu_bank_desc_t *bd = &GIU_BANKS[b];
        const giu_zone_t *z0 = &GIU_ZONES[bd->zone_start];
        const giu_zone_t *zl = &GIU_ZONES[bd->zone_start + bd->n_zones - 1u];
        uint32_t rom_start = z0->data_off;
        uint32_t rom_end   = (zl->data_off + zl->n_bytes + 3u) & ~3u;
        uint32_t sz = rom_end - rom_start;
        giu_ped_base_off[b] = dst_off;
        if (dst_off + sz <= GIU_PED_CACHE_BYTES) {
            memcpy(giu_ram_ped + dst_off, GIU_ADPCM_ROM + rom_start, sz);
            dst_off += sz;
        }
    }
}

static void giu_copy_man_bank(uint32_t div, uint32_t bank_id)
{
    const giu_bank_desc_t *bd = &GIU_BANKS[bank_id];
    const giu_zone_t *z0 = &GIU_ZONES[bd->zone_start];
    const giu_zone_t *zl = &GIU_ZONES[bd->zone_start + bd->n_zones - 1u];
    uint32_t rom_start = z0->data_off;
    uint32_t rom_end   = (zl->data_off + zl->n_bytes + 3u) & ~3u;
    uint32_t sz = rom_end - rom_start;
    uint8_t *dst = (div == GIU_DIV_GO) ? giu_ram_go : giu_ram_aux;
    if (sz <= GIU_MAN_CACHE_BYTES) {
        memcpy(dst, GIU_ADPCM_ROM + rom_start, sz);
        giu_man_rom_base[div] = rom_start;
    }
}

static void giu_kill_div_voices(uint32_t div)
{
    uint32_t i;
    for (i = 0u; i < PO_NVOICE; i++) {
        if (org.v[i].active && org.v[i].div == div) {
            org.v[i].active = 0u;
            org.v[i].gate = 0u;
        }
    }
}

static void giu_sync_banks(void)
{
    uint32_t div;
    giu_slot_want[GIU_DIV_GO]  = (uint8_t)(3u + (org_patch[OP_GO_LVL]  % 3u));
    giu_slot_want[GIU_DIV_AUX] = (uint8_t)(6u + (org_patch[OP_AUX_LVL] % 3u));
    RING_PUBLISH();

    for (div = 0u; div < 2u; div++) {
        uint8_t want = giu_slot_want[div];
        if (giu_slot_loaded[div] == want)
            continue;
#if FELUCCA_WEB
        /* Single-threaded WASM: audio ISR cannot preempt main loop, swap immediately! */
        giu_kill_div_voices(div);
        giu_copy_man_bank(div, want);
        giu_slot_loaded[div] = want;
        giu_div_ack[div] = 0u;
#else
        /* Bare-metal hardware: wait for audio ISR to acknowledge & silence div (<= 0.72 ms),
         * or copy immediately during boot before audio ISR has started (giu_slot_loaded == 255). */
        if (giu_slot_loaded[div] == 255u || giu_div_ack[div]) {
            giu_copy_man_bank(div, want);
            RING_PUBLISH();
            giu_slot_loaded[div] = want;
            giu_div_ack[div] = 0u;
            RING_PUBLISH();
        }
#endif
    }
}

/* ----------------------------------------------------- Factory 4 Scenes --- */
#define ORG_NFACTORY 4u

typedef struct {
    const char *name;
    uint8_t go_lvl;
    uint8_t aux_lvl;
    uint8_t ped_lvl;
    uint8_t rev_send;
    uint8_t rev_size;
} giu_scene_t;

static const giu_scene_t GIU_SCENES[ORG_NFACTORY] = {
    { "1 SUAVE GERAL",  0u, 0u, 0u, 78u, 92u }, /* GO Suave, Aux Suave, Ped Flauto */
    { "2 SOLO AUX+PED", 0u, 1u, 2u, 80u, 94u }, /* GO Suave, Aux Medio (Cornet), Ped Tutti */
    { "3 MEDIO GERAL",  1u, 1u, 1u, 82u, 94u }, /* GO Medio, Aux Medio, Ped Sub+Fl */
    { "4 TUTTI GERAL",  2u, 2u, 2u, 86u, 98u }, /* GO Tutti, Aux Tutti, Ped Tutti */
};

static uint8_t ORG_FACTORY[ORG_NFACTORY][ORG_PSIZE];
static const int16_t ORG_LEVEL[ORG_NFACTORY] = { 114, 112, 110, 108 };
static uint8_t ORG_RVB[ORG_NFACTORY][2];
static preset_t ORG_PRESETS[ORG_NFACTORY];
static uint8_t giu_presets_ready;

static uint32_t org_pmax(uint32_t id)
{
    switch (id) {
    case OP_GO_LVL: case OP_AUX_LVL: case OP_PED_LVL: return 2u;
    case OP_GO_ON: case OP_AUX_ON: case OP_PED_ON: return 1u;
    case OP_SCENE: return 4u;
    case OP_SPLIT_MODE: return 2u;
    case OP_SPLIT_PT: return 48u;
    case OP_TEMP: return 2u;
    case OP_WINDSAG: case OP_STEREO: case OP_AUX_BAL: case OP_PED_BAL: case OP_GO_BAL: return 100u;
    case OP_EXPR: return 60u;
    case OP_PED_OCT: return 1u;
    case OP_EQ_LOW: case OP_EQ_MID: case OP_EQ_HIGH: return 24u;
    case OP_EQ_FREQ: return 11u;
    case OP_SPLIT: return 1u;
    default: return 127u;
    }
}

static void org_sanitize(uint8_t *v)
{
    if (v[OP_GO_LVL] > 2u) v[OP_GO_LVL] = 0u;
    if (v[OP_AUX_LVL] > 2u) v[OP_AUX_LVL] = 0u;
    if (v[OP_PED_LVL] > 2u) v[OP_PED_LVL] = 0u;
    v[OP_GO_ON]  = v[OP_GO_ON]  ? 1u : 0u;
    v[OP_AUX_ON] = v[OP_AUX_ON] ? 1u : 0u;
    v[OP_PED_ON] = v[OP_PED_ON] ? 1u : 0u;
    if (v[OP_SCENE] > 4u) v[OP_SCENE] = 4u;
    if (v[OP_SPLIT_MODE] > 2u) v[OP_SPLIT_MODE] = 0u;
    if (v[OP_SPLIT_PT] > 48u) v[OP_SPLIT_PT] = 24u;
    if (v[OP_TEMP] > 2u) v[OP_TEMP] = 0u;
    if (v[OP_WINDSAG] > 100u) v[OP_WINDSAG] = 25u;
    if (v[OP_STEREO] > 100u) v[OP_STEREO] = 72u;
    if (v[OP_GO_BAL] > 100u) v[OP_GO_BAL] = 100u;
    if (v[OP_AUX_BAL] > 100u) v[OP_AUX_BAL] = 88u;
    if (v[OP_PED_BAL] > 100u) v[OP_PED_BAL] = 95u;
    if (v[OP_EXPR] > 60u) v[OP_EXPR] = 0u;
    v[OP_PED_OCT] = v[OP_PED_OCT] ? 1u : 0u;
    v[OP_SPLIT] = (v[OP_SPLIT_MODE] >= 1u) ? 1u : 0u;
}

static void giu_init_factory_presets(void)
{
    uint32_t p;
    if (giu_presets_ready)
        return;
    giu_presets_ready = 1u;
    for (p = 0u; p < ORG_NFACTORY; p++) {
        const giu_scene_t *sc = &GIU_SCENES[p];
        uint8_t *dst = ORG_FACTORY[p];
        memset(dst, 0, ORG_PSIZE);
        dst[OP_GO_LVL]     = sc->go_lvl;
        dst[OP_AUX_LVL]    = sc->aux_lvl;
        dst[OP_PED_LVL]    = sc->ped_lvl;
        dst[OP_GO_ON]      = 1u;
        dst[OP_AUX_ON]     = 1u;
        dst[OP_PED_ON]     = 1u;
        dst[OP_SCENE]      = (uint8_t)p;
        dst[OP_SPLIT_MODE] = 0u;   /* Layer GO+AUX default (FADER BANK toggles Split GO|AUX!) */
        dst[OP_SPLIT_PT]   = 12u;  /* C3 (MIDI 48, center of C2..C5 priority range!) */
        dst[OP_SPLIT]      = 0u;
        dst[OP_TEMP]       = 0u;   /* Modified Tartini-Vallotti (Giubiasco!) */
        dst[OP_WINDSAG]    = 25u;
        dst[OP_STEREO]     = 72u;
        dst[OP_GO_BAL]     = 100u;
        dst[OP_AUX_BAL]    = 88u;
        dst[OP_PED_BAL]    = 95u;
        dst[OP_EXPR]       = 0u;   /* Swell open */
        dst[OP_PED_OCT]    = 1u;   /* SAME OCT default (keybed is natively C2..C5 -> 16' sounds C1..C4!) */
        dst[OP_EQ_LOW]     = 0u;
        dst[OP_EQ_MID]     = 0u;
        dst[OP_EQ_FREQ]    = 5u;
        dst[OP_EQ_HIGH]    = 0u;

        ORG_RVB[p][0] = 0u; /* 0 = HALL (8-line Paley FDN cathedral reverb) */
        ORG_RVB[p][1] = sc->rev_size;

        memset(&ORG_PRESETS[p], 0, sizeof(preset_t));
        ORG_PRESETS[p].name = sc->name;
        ORG_PRESETS[p].fx[3] = (uint8_t)(sc->rev_send + 1u);
    }
}

static void giu_check_scene_match(void)
{
    uint32_t s;
    for (s = 0u; s < ORG_NFACTORY; s++) {
        if (org_patch[OP_GO_LVL]  == GIU_SCENES[s].go_lvl &&
            org_patch[OP_AUX_LVL] == GIU_SCENES[s].aux_lvl &&
            org_patch[OP_PED_LVL] == GIU_SCENES[s].ped_lvl) {
            org_patch[OP_SCENE] = (uint8_t)s;
            return;
        }
    }
    org_patch[OP_SCENE] = 4u; /* Custom combination */
}

static void org_set_patch(const uint8_t *v)
{
    uint8_t s[ORG_PSIZE];
    memcpy(s, v, ORG_PSIZE);
    org_sanitize(s);
    memcpy(org_patch, s, ORG_PSIZE);
    giu_check_scene_match();
    RING_PUBLISH();
    org_pgen++;
    giu_sync_banks();
}

static void org_set(uint32_t i, uint32_t v)
{
    if (i >= ORG_PSIZE)
        return;
    if (v > org_pmax(i))
        v = org_pmax(i);
    org_patch[i] = (uint8_t)v;
    if (i == OP_SPLIT_MODE)
        org_patch[OP_SPLIT] = v >= 1u ? 1u : 0u;
    if (i == OP_GO_LVL || i == OP_AUX_LVL || i == OP_PED_LVL)
        giu_check_scene_match();
    RING_PUBLISH();
    org_pgen++;
    if (i == OP_GO_LVL || i == OP_AUX_LVL)
        giu_sync_banks();
}

/* Recall one of the 4 global scenes while preserving the user's Pedale ON/OFF preference
 * (so if Pedale is OFF for momentary Sustain-Pedal Auto-Bass, switching scenes keeps it!). */
static void giu_apply_scene(uint32_t sc)
{
    if (sc >= ORG_NFACTORY)
        return;
    org_patch[OP_GO_LVL]  = GIU_SCENES[sc].go_lvl;
    org_patch[OP_AUX_LVL] = GIU_SCENES[sc].aux_lvl;
    org_patch[OP_PED_LVL] = GIU_SCENES[sc].ped_lvl;
    org_patch[OP_SCENE]   = (uint8_t)sc;
    RING_PUBLISH();
    org_pgen++;
    giu_sync_banks();
}

static void org_set_tuning(uint32_t hz)
{
    if (hz < 400u) hz = 400u;
    if (hz > 466u) hz = 466u;
    org_tune_hz = hz;
}

static void org_adv_poll(void)
{
    giu_sync_banks();
}

/* ------------------------------------------- IMA-ADPCM Voice Decoding --- */
static inline int16_t ima_step_decode(po_voice_t *v, const giu_zone_t *z)
{
    uint32_t pos = v->spos;
    uint8_t byte, nib;
    int32_t step, diff, pred, idx;

    if (pos >= z->n_samples) {
        /* Seamless click-free loop wrap with exact 2-pass fixed-point state! */
        pos = z->loop_start;
        v->pred = z->loop_pred;
        v->step_idx = z->loop_idx;
    }

    byte = v->data[pos >> 1];
    nib  = (pos & 1u) ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0Fu);
    v->spos = (uint16_t)(pos + 1u);

    idx  = v->step_idx;
    step = GIU_IMA_STEP[idx];
    diff = step >> 3;
    if (nib & 1u) diff += step >> 2;
    if (nib & 2u) diff += step >> 1;
    if (nib & 4u) diff += step;

    pred = (int32_t)v->pred + ((nib & 8u) ? -diff : diff);
    if (pred > 32767) pred = 32767;
    else if (pred < -32768) pred = -32768;

    idx += GIU_IMA_IDX[nib];
    if (idx < 0) idx = 0;
    else if (idx > 88) idx = 88;

    v->pred = (int16_t)pred;
    v->step_idx = (uint8_t)idx;
    return (int16_t)pred;
}

/* Pick closest zone in bank for a target MIDI note */
static uint32_t po_find_zone(uint32_t bank_id, uint32_t midi)
{
    const giu_bank_desc_t *bd = &GIU_BANKS[bank_id];
    uint32_t i, best = bd->zone_start;
    int32_t best_d = 999;
    for (i = 0u; i < bd->n_zones; i++) {
        uint32_t zi = bd->zone_start + i;
        int32_t d = (int32_t)midi - (int32_t)GIU_ZONES[zi].root_midi;
        if (d < 0) d = -d;
        if (d < best_d) {
            best_d = d;
            best = zi;
        }
    }
    return best;
}

static const uint8_t *po_zone_sram_ptr(uint32_t bank_id, uint32_t zi)
{
    const giu_bank_desc_t *bd = &GIU_BANKS[bank_id];
    const giu_zone_t *z = &GIU_ZONES[zi];
    if (bank_id < 3u) {
        uint32_t rom_base = GIU_ZONES[bd->zone_start].data_off;
        return giu_ram_ped + giu_ped_base_off[bank_id] + (z->data_off - rom_base);
    }
    if (bd->div == GIU_DIV_GO)
        return giu_ram_go + (z->data_off - giu_man_rom_base[GIU_DIV_GO]);
    return giu_ram_aux + (z->data_off - giu_man_rom_base[GIU_DIV_AUX]);
}

/* Start a single ADPCM pipe voice on (div, bank_id, sounding_midi, pitch_midi) */
static void po_voice_start_bank(uint32_t div, uint32_t bank_id, uint32_t key_midi, uint32_t pitch_midi)
{
    uint32_t i, best = PO_NVOICE, zi;
    const giu_zone_t *z;
    const giu_bank_desc_t *bd;
    po_voice_t *v;
    float f_target, f_root, ratio, pan;
    int32_t det_hash;

    if (div < 2u && giu_slot_loaded[div] != bank_id)
        return; /* bank swap in progress (<= 1 block) */

    zi = po_find_zone(bank_id, pitch_midi);
    z  = &GIU_ZONES[zi];
    bd = &GIU_BANKS[bank_id];

    /* 1. Reuse same (div, bank, key_midi) if already sounding/releasing */
    for (i = 0u; i < PO_NVOICE; i++) {
        if (org.v[i].active && org.v[i].div == div && org.v[i].bank == bank_id && org.v[i].note == key_midi) {
            best = i;
            break;
        }
    }
    /* 2. Free slot */
    if (best == PO_NVOICE) {
        for (i = 0u; i < PO_NVOICE; i++)
            if (!org.v[i].active) {
                best = i;
                break;
            }
    }
    /* 3. Steal oldest releasing voice */
    if (best == PO_NVOICE) {
        for (i = 0u; i < PO_NVOICE; i++)
            if (!org.v[i].gate && (best == PO_NVOICE || org.v[i].age < org.v[best].age))
                best = i;
    }
    /* 4. Steal oldest held non-pedal voice */
    if (best == PO_NVOICE) {
        for (i = 0u; i < PO_NVOICE; i++)
            if (org.v[i].div != GIU_DIV_PED && (best == PO_NVOICE || org.v[i].age < org.v[best].age))
                best = i;
    }
    if (best == PO_NVOICE)
        best = 0u;

    v = &org.v[best];

    /* Exact frequency ratio: target note (with temperament + A4 tuning) / zone root (12-TET 440) */
    f_target = GIU_NOTE_HZ[pitch_midi < 128u ? pitch_midi : 127u]
             * GIU_TEMP_RATIO[org.temp < 3u ? org.temp : 0u][pitch_midi % 12u]
             * ((float)org_tune_hz * (1.0f / 440.0f));
    f_root   = GIU_NOTE_HZ[z->root_midi < 128u ? z->root_midi : 127u];
    /* Subtle deterministic organic pipe micro-variation (+-0.12 cents — silky chorus, zero fast beating in treble) */
    det_hash = (int32_t)(((bank_id * 131u + pitch_midi * 37u) * 2654435761u) >> 24) - 128;
    ratio = (f_target / f_root) * (1.0f + (float)det_hash * (0.00007f / 128.0f));
    ratio *= (float)z->fs_hz * (1.0f / 44100.0f);
    if (ratio < 0.05f) ratio = 0.05f;
    if (ratio > 3.5f)  ratio = 3.5f;

    v->active   = 1u;
    v->gate     = 1u;
    v->div      = (uint8_t)div;
    v->bank     = (uint8_t)bank_id;
    v->note     = (uint8_t)key_midi;
    v->zone_idx = (uint8_t)zi;
    v->step_idx = 0u;
    v->pred     = 0;
    v->spos     = 0u;
    v->frac_q16 = 0u;
    v->inc_q16  = (uint32_t)(ratio * 65536.0f);
    v->age      = ++org.vage;
    v->data     = po_zone_sram_ptr(bank_id, zi);
    v->env      = 1.0f;
    v->rel_mult = po_rel_mult(bd->rel_ms);
    /* Authentic dynamic voicing across Suave -> Medio -> Tutti + commanding Pedale */
    static const float BANK_VOICE_GAIN[GIU_NBANKS] = {
        1.20f, 0.92f, 1.28f,  /* Ped: Subbasso 16', Flauto 8', Contro Fagotto 16' */
        0.74f, 1.15f, 1.65f,  /* GO : Suave, Medio, Tutti */
        0.72f, 1.22f, 1.55f   /* AUX: Suave, Medio (Cornet solo!), Tutti */
    };
    v->gain     = (float)z->gain_q12 * (1.0f / (4096.0f * 32768.0f)) * BANK_VOICE_GAIN[bank_id];

    /* Prime 4-point Catmull-Rom spline buffer from real pipe attack */
    v->s0 = 0.0f;
    v->s1 = (float)ima_step_decode(v, z);
    v->s2 = (float)ima_step_decode(v, z);
    v->s3 = (float)ima_step_decode(v, z);

    /* Authentic C / C# windchest stereo placement */
    {
        float side = ((pitch_midi & 1u) ? 1.0f : -1.0f);
        float bass_w = 1.0f - 0.006f * (float)(pitch_midi > 36u ? pitch_midi - 36u : 0u);
        if (bass_w < 0.45f) bass_w = 0.45f;
        if (div == GIU_DIV_AUX)
            side = -side * 0.85f; /* Positivo Tergale behind organist, slightly mirrored */
        else if (div == GIU_DIV_PED)
            side *= 0.65f;        /* Subbasso/Fagotto towers slightly centered */
        pan = side * bass_w * 0.40f * org.stereo_w;
        v->pan_l = 0.7071f * (1.0f - pan);
        v->pan_r = 0.7071f * (1.0f + pan);
    }
}

static void po_voice_release_div(uint32_t div, uint32_t key_midi)
{
    uint32_t i;
    for (i = 0u; i < PO_NVOICE; i++) {
        if (org.v[i].active && org.v[i].div == div && org.v[i].note == key_midi)
            org.v[i].gate = 0u;
    }
}

/* Trigger all additive Pedale layers for current OP_PED_LVL (0=FLA, 1=SUB+FLA, 2=SUB+FLA+FAG).
 * drop_oct: 1 when coupled from a manual via Auto-Bass (-1 octave below manual!). */
static void po_ped_trigger(uint32_t key_midi, uint32_t manual_midi, uint32_t drop_oct)
{
    uint32_t lvl = org.ped_lvl;
    uint32_t p16 = manual_midi;
    uint32_t p8  = manual_midi;

    if (drop_oct && org.ped_oct == 0u) {
        /* 1 octave below manual!
         * On SMK-37 (C3=48..C6=84), manual C3(48) -> ped 36 -> Subbasso 16'=C1(32.7Hz), Flauto 8'=C2(65.4Hz).
         * If manual goes down to C2..B2 (36..47):
         *   - 16' ranks stay at 36..47 (already sounding C1..B1 = 32.7..61.7 Hz, 1 octave below manual!)
         *   - Flauto 8' solo (lvl 0) drops to 24..35 (sounding C1..B1 = 32.7..61.7 Hz, 1 octave below manual!);
         *     in lvl 1/2 it stays at 36..47 to reinforce Subbasso 16' at the authentic 8' octave! */
        if (p16 >= 48u)
            p16 -= 12u;
        if (lvl == 0u) {
            p8 = (p8 >= 36u) ? (p8 - 12u) : 24u;
        } else {
            p8 = p16;
        }
    }
    /* Keep within authentic 30-note pedalboard upper limit (F4 = 65 -> sounding 16' F3) */
    while (p16 > 65u) p16 -= 12u;
    while (p8  > 65u) p8  -= 12u;

    /* Layer 1: Flauto 8' (present in all 3 Pedale levels) */
    po_voice_start_bank(GIU_DIV_PED, 1u, key_midi, p8);
    /* Layer 0: Subbasso 16' (present in levels 1 and 2) */
    if (lvl >= 1u)
        po_voice_start_bank(GIU_DIV_PED, 0u, key_midi, p16);
    /* Layer 2: Contro Fagotto 16' (present in level 2) */
    if (lvl >= 2u)
        po_voice_start_bank(GIU_DIV_PED, 2u, key_midi, p16);
}

/* Re-evaluate Auto-Bass Pedale Coupler (lowest held manual note -> Pedale!) */
static void po_update_autobass(void)
{
    uint32_t m, lowest = 255u;
    uint8_t active = (uint8_t)(org.ped_on || org_sustain);

    if (active) {
        /* Prefer lowest held Grande Organo note; fall back to Auxiliar if GO has no held notes */
        for (m = 0u; m < 128u; m++) {
            if (org.man_held[GIU_DIV_GO][m]) {
                lowest = m;
                break;
            }
        }
        if (lowest == 255u) {
            for (m = 0u; m < 128u; m++) {
                if (org.man_held[GIU_DIV_AUX][m]) {
                    lowest = m;
                    break;
                }
            }
        }
    }

    if (lowest != 255u) {
        if (!org.autobass_on || org.autobass_note != (uint8_t)lowest) {
            if (org.autobass_on)
                po_voice_release_div(GIU_DIV_PED, org.autobass_ped_n);
            org.autobass_on = 1u;
            org.autobass_note = (uint8_t)lowest;
            org.autobass_ped_n = (uint8_t)(128u + (lowest & 127u)); /* distinct key tag from direct Ch3 */
            po_ped_trigger(org.autobass_ped_n, lowest, 1u);
        }
    } else if (org.autobass_on) {
        po_voice_release_div(GIU_DIV_PED, org.autobass_ped_n);
        org.autobass_on = 0u;
    }
}

/* Queue key press/release (contract: 0..60 GO, 64..124 AUX, 128..159 PED direct) */
static void org_key(uint32_t k, uint32_t on)
{
    if (k >= PO_NKEY || (k > 60u && k < 64u) || (k > 124u && k < 128u))
        return;
    if (on && org.keys[k])
        org_key(k, 0u);
    if (!on && !org.keys[k])
        return;
    if (org.nq >= PO_QLEN)
        return;
    if (on) {
        org.keys[k] = 1u;
        org.ndown++;
        org.kage[k] = ++org.kseq;
        org.q[org.nq] = 1u;
    } else {
        org.keys[k] = 0u;
        if (org.ndown) org.ndown--;
        org.q[org.nq] = 0u;
    }
    org.qk[org.nq++] = (uint8_t)k;
}

static void po_process_queue(void)
{
    uint32_t i;
    uint8_t need_ab = 0u;

    if (org_shed_req) {
        uint32_t oldest = PO_NVOICE;
        org_shed_req = 0u;
        for (i = 0u; i < PO_NVOICE; i++)
            if (org.v[i].active && org.v[i].gate &&
                (oldest == PO_NVOICE || org.v[i].age < org.v[oldest].age))
                oldest = i;
        if (oldest < PO_NVOICE)
            org.v[oldest].gate = 0u;
    }

    for (i = 0u; i < org.nq; i++) {
        uint32_t k = org.qk[i], on = org.q[i];
        if (k <= 60u) {
            /* Manual I / Main input (from SMK-37 keybed or MIDI Ch 1) */
            uint32_t midi = 36u + k;
            uint32_t smode = org_patch[OP_SPLIT_MODE];
            uint32_t spt   = 36u + org_ci(OP_SPLIT_PT, org_patch[OP_SPLIT_PT]);
            if (smode == 0u) {
                /* LAYER GO + AUX: plays whichever manuals are enabled */
                if (on) {
                    org.man_held[GIU_DIV_GO][midi] = 1u;
                    if (org.go_on)
                        po_voice_start_bank(GIU_DIV_GO, 3u + org.go_lvl, midi, midi);
                    if (org.aux_on)
                        po_voice_start_bank(GIU_DIV_AUX, 6u + org.aux_lvl, midi, midi);
                } else {
                    org.man_held[GIU_DIV_GO][midi] = 0u;
                    po_voice_release_div(GIU_DIV_GO, midi);
                    po_voice_release_div(GIU_DIV_AUX, midi);
                }
                need_ab = 1u;
            } else if (smode == 1u) {
                /* SPLIT GO | AUX: left hand (< spt) = GO, right hand (>= spt) = AUX */
                if (on) {
                    if (midi < spt) {
                        org.man_held[GIU_DIV_GO][midi] = 1u;
                        if (org.go_on)
                            po_voice_start_bank(GIU_DIV_GO, 3u + org.go_lvl, midi, midi);
                    } else {
                        org.man_held[GIU_DIV_AUX][midi] = 1u;
                        if (org.aux_on)
                            po_voice_start_bank(GIU_DIV_AUX, 6u + org.aux_lvl, midi, midi);
                    }
                } else {
                    org.man_held[GIU_DIV_GO][midi] = 0u;
                    org.man_held[GIU_DIV_AUX][midi] = 0u;
                    po_voice_release_div(GIU_DIV_GO, midi);
                    po_voice_release_div(GIU_DIV_AUX, midi);
                }
                need_ab = 1u;
            } else {
                /* SPLIT PED | MAN: left hand (< spt) = Pedale direct (-1 oct), right hand = GO + AUX */
                if (on) {
                    if (midi < spt) {
                        org.ped_direct[midi] = 1u;
                        po_ped_trigger(midi, midi, 1u);
                    } else {
                        org.man_held[GIU_DIV_GO][midi] = 1u;
                        if (org.go_on)
                            po_voice_start_bank(GIU_DIV_GO, 3u + org.go_lvl, midi, midi);
                        if (org.aux_on)
                            po_voice_start_bank(GIU_DIV_AUX, 6u + org.aux_lvl, midi, midi);
                    }
                } else {
                    org.ped_direct[midi] = 0u;
                    org.man_held[GIU_DIV_GO][midi] = 0u;
                    po_voice_release_div(GIU_DIV_PED, midi);
                    po_voice_release_div(GIU_DIV_GO, midi);
                    po_voice_release_div(GIU_DIV_AUX, midi);
                }
                need_ab = 1u;
            }
        } else if (k >= 64u && k <= 124u) {
            /* Direct Manual Auxiliar II (MIDI Ch 2) */
            uint32_t midi = 36u + (k - 64u);
            if (on) {
                org.man_held[GIU_DIV_AUX][midi] = 1u;
                if (org.aux_on)
                    po_voice_start_bank(GIU_DIV_AUX, 6u + org.aux_lvl, midi, midi);
            } else {
                org.man_held[GIU_DIV_AUX][midi] = 0u;
                po_voice_release_div(GIU_DIV_AUX, midi);
            }
            need_ab = 1u;
        } else {
            /* Direct Pedale (MIDI Ch 3, 128..159 -> MIDI 36..67) */
            uint32_t midi = 36u + (k - 128u);
            if (on) {
                org.ped_direct[midi] = 1u;
                po_ped_trigger(midi, midi, 0u);
            } else {
                org.ped_direct[midi] = 0u;
                po_voice_release_div(GIU_DIV_PED, midi);
            }
        }
    }
    org.nq = 0u;

    /* Momentary sustain pedal edge or division change also triggers Auto-Bass re-evaluation */
    if (need_ab || org_sustain != org.ped_cpl_prev) {
        org.ped_cpl_prev = org_sustain;
        po_update_autobass();
    }
}

/* Momentary Auto-Bass Pedale coupler release hook (called by smk_organ.c / midi_control.c) */
static void org_sustain_up(void)
{
    org_sustain = 0u;
}

static void org_sustain_on(void)
{
    org_sustain = 1u;
}

/* Keyboard / panic hooks expected by voice.c / seq.c / audio.c / ui.c */
static void org_note(uint32_t note, uint32_t on)
{
    if (note >= 36u && note <= 96u)
        org_key(note - 36u, on);
}

static void org_panic(void)
{
    uint32_t i;
    org.nq = 0u;
    org.ndown = 0u;
    org.nacl = 0u;
    org.autobass_on = 0u;
    memset(org.keys, 0, sizeof org.keys);
    memset(org.man_held, 0, sizeof org.man_held);
    memset(org.ped_direct, 0, sizeof org.ped_direct);
    for (i = 0u; i < PO_NVOICE; i++) {
        org.v[i].active = 0u;
        org.v[i].gate = 0u;
    }
}

static void org_all_off(void)
{
    org_panic();
}

static void org_fragment(void)
{
    uint32_t k, best = PO_NKEY;
    for (k = 0u; k < PO_NKEY; k++)
        if (org.keys[k] && (best == PO_NKEY || org.kage[k] < org.kage[best]))
            best = k;
    if (best < PO_NKEY)
        org_key(best, 0u);
}

static void org_apply_patch(void)
{
    uint8_t prev_ped_lvl = org.ped_lvl;
    uint8_t prev_ped_on  = org.ped_on;
    uint8_t prev_go_on   = org.go_on;
    uint8_t prev_aux_on  = org.aux_on;

    if (org_pgen == org_pgen_seen)
        return;
    org_pgen_seen = org_pgen;

    org.go_lvl   = org_patch[OP_GO_LVL]  % 3u;
    org.aux_lvl  = org_patch[OP_AUX_LVL] % 3u;
    org.ped_lvl  = org_patch[OP_PED_LVL] % 3u;
    org.go_on    = org_patch[OP_GO_ON]   ? 1u : 0u;
    org.aux_on   = org_patch[OP_AUX_ON]  ? 1u : 0u;
    org.ped_on   = org_patch[OP_PED_ON]  ? 1u : 0u;
    org.temp     = org_patch[OP_TEMP]    % 3u;
    org.ped_oct  = org_patch[OP_PED_OCT] ? 1u : 0u;

    org.wind_sag_amt = (float)org_patch[OP_WINDSAG] * 0.01f;
    org.stereo_w     = (float)org_patch[OP_STEREO]  * 0.01f;
    /* Smooth audio-taper fader law: x * (0.35 + 0.65 * x), 0% = silent, 50% = -9.4 dB, 100% = 0 dB */
    {
        float xg = (float)org_patch[OP_GO_BAL]  * 0.01f;
        float xa = (float)org_patch[OP_AUX_BAL] * 0.01f;
        float xp = (float)org_patch[OP_PED_BAL] * 0.01f;
        org.go_bal  = xg * (0.35f + 0.65f * xg);
        org.aux_bal = xa * (0.35f + 0.65f * xa);
        org.ped_bal = xp * (0.35f + 0.65f * xp);
    }

    /* If a division was muted live, smoothly release its held voices */
    if (prev_go_on && !org.go_on) {
        uint32_t i;
        for (i = 0u; i < PO_NVOICE; i++)
            if (org.v[i].active && org.v[i].div == GIU_DIV_GO)
                org.v[i].gate = 0u;
    }
    if (prev_aux_on && !org.aux_on) {
        uint32_t i;
        for (i = 0u; i < PO_NVOICE; i++)
            if (org.v[i].active && org.v[i].div == GIU_DIV_AUX)
                org.v[i].gate = 0u;
    }
    /* If Pedale level or ON/OFF changed, refresh Auto-Bass immediately! */
    if (prev_ped_lvl != org.ped_lvl && org.autobass_on) {
        po_voice_release_div(GIU_DIV_PED, org.autobass_ped_n);
        po_ped_trigger(org.autobass_ped_n, org.autobass_note, 1u);
    }
    if (prev_ped_on != org.ped_on)
        po_update_autobass();
}

/* ------------------------------------------- Audio ISR Render (CTL = 32) --- */
static uint32_t org_track_render(track_t *t, int32_t *out, uint32_t n)
{
    float bl[CTL], br[CTL];
    uint32_t i, vi, active_n = 0u;
    float sag_target, sag_amp, lp_alpha;
    (void)t;

    /* Handle non-blocking bank-swap handshake from main loop */
    for (i = 0u; i < 2u; i++) {
        if (giu_slot_want[i] != giu_slot_loaded[i]) {
            giu_kill_div_voices(i);
            giu_div_ack[i] = 1u;
            RING_PUBLISH();
        }
    }

    org_apply_patch();
    po_process_queue();

    for (vi = 0u; vi < PO_NVOICE; vi++)
        if (org.v[vi].active)
            active_n++;
    org.nacl = active_n;

    if (active_n == 0u) {
        for (i = 0u; i < n; i++) {
            out[i] = 0;
            org_stereo_side[i] = 0;
        }
        org_stereo_valid = 0u;
        return 0u;
    }

    for (i = 0u; i < n; i++) {
        bl[i] = 0.0f;
        br[i] = 0.0f;
    }

    /* Combined Swell Box expression (OP_EXPR + Mod Wheel / CC7 / CC11) */
    {
        uint32_t ex = org_patch[OP_EXPR] <= 60u ? org_patch[OP_EXPR] : 60u;
        float sw = (float)org.swell * (1.0f / 32768.0f);
        org.expr_target = GIU_EXPR_GAIN[ex] * (0.04f + 0.96f * sw);
    }

    /* Subtle mechanical windchest sag under heavy polyphony */
    sag_target = (float)active_n * 0.0022f * org.wind_sag_amt;
    if (sag_target > 0.05f) sag_target = 0.05f;
    org.wind_sag += (sag_target - org.wind_sag) * 0.025f;
    sag_amp = 1.0f - org.wind_sag;

    /* Render every active ADPCM voice with 4-point Catmull-Rom / Hermite interpolation */
    for (vi = 0u; vi < PO_NVOICE; vi++) {
        po_voice_t *v = &org.v[vi];
        const giu_zone_t *z;
        float vgain;
        uint32_t inc;

        if (!v->active)
            continue;
        if (v->div < 2u && giu_slot_loaded[v->div] != v->bank)
            continue;

        z = &GIU_ZONES[v->zone_idx];
        vgain = v->gain * sag_amp;
        if (v->div == GIU_DIV_GO)       vgain *= org.go_bal;
        else if (v->div == GIU_DIV_AUX) vgain *= org.aux_bal;
        else                            vgain *= org.ped_bal;

        /* Tiny authentic pitch dip during heavy windchest sag */
        inc = (uint32_t)((float)v->inc_q16 * (1.0f - org.wind_sag * 0.03f));

        for (i = 0u; i < n; i++) {
            float t, c0, c1, c2, c3, y;

            if (!v->gate) {
                v->env *= v->rel_mult;
                if (v->env < 1e-4f) {
                    v->env = 0.0f;
                    v->active = 0u;
                    break;
                }
            }

            /* 4-point Catmull-Rom / Hermite spline interpolation between s1 and s2 */
            t  = (float)v->frac_q16 * (1.0f / 65536.0f);
            c0 = v->s1;
            c1 = 0.5f * (v->s2 - v->s0);
            c2 = v->s0 - 2.5f * v->s1 + 2.0f * v->s2 - 0.5f * v->s3;
            c3 = 0.5f * (v->s3 - v->s0) + 1.5f * (v->s1 - v->s2);
            y  = (((c3 * t + c2) * t + c1) * t + c0) * (v->env * vgain);

            bl[i] += y * v->pan_l;
            br[i] += y * v->pan_r;

            /* Advance fractional phase and decode new ADPCM nibbles as needed */
            v->frac_q16 += inc;
            while (v->frac_q16 >= 65536u) {
                v->frac_q16 -= 65536u;
                v->s0 = v->s1;
                v->s1 = v->s2;
                v->s2 = v->s3;
                v->s3 = (float)ima_step_decode(v, z);
            }
        }
    }

    /* Acoustic Swell Box: smooth level + warm wooden shutter lowpass when closed */
    org.expr_cur += (org.expr_target - org.expr_cur) * 0.08f;
    lp_alpha = 0.14f + 0.86f * org.expr_cur;
    if (lp_alpha > 1.0f) lp_alpha = 1.0f;

    /* Scale into Felucca master headroom (zero DAC clipping even in 8-note Full Tutti!) */
    for (i = 0u; i < n; i++) {
        float fl = bl[i] * org.expr_cur;
        float fr = br[i] * org.expr_cur;
        float mid, side;
        org.swell_lp_l += (fl - org.swell_lp_l) * lp_alpha;
        org.swell_lp_r += (fr - org.swell_lp_r) * lp_alpha;
        fl = org.swell_lp_l * 135000.0f;
        fr = org.swell_lp_r * 135000.0f;
        fl = fl / (1.0f + po_fabsf(fl) * (1.0f / 540000.0f));
        fr = fr / (1.0f + po_fabsf(fr) * (1.0f / 540000.0f));
        mid  = 0.5f * (fl + fr);
        side = 0.5f * (fl - fr);
        out[i] = (int32_t)mid;
        org_stereo_side[i] = (int32_t)side;
    }
    org_stereo_valid = 1u;
    return 1u;
}

static void org_init(void)
{
    giu_init_factory_presets();
    memset(&org, 0, sizeof org);
    org.swell = 32768u;
    org.expr_cur = 1.0f;
    org.expr_target = 1.0f;
    org_pgen_seen = 0xFFFFFFFFu;
    giu_slot_loaded[0] = 255u;
    giu_slot_loaded[1] = 255u;
    giu_div_ack[0] = 0u;
    giu_div_ack[1] = 0u;
    /* Load all 3 Pedale layers permanently into .pool SRAM */
    giu_load_ped_cache();
    org_set_patch(ORG_FACTORY[0]);
}

/* ------------------------------------------- Felucca engine_t descriptor --- */
static void org_note_on_unused(struct track *t, voice_t *v) { (void)t; (void)v; }
static void org_render_unused(struct track *t, voice_t *v, int32_t *out, uint32_t n, const vmod_t *m)
{
    (void)t; (void)v; (void)out; (void)n; (void)m;
}

#define ORG_NODESC {"-", F_INT, 0, 0, 0, 0, 0}
static const engine_t ENG_ORGAN = {
    .name = "GIUBIASCO",
    .page_title = {"-", "-"},
    .edit = {ORG_NODESC, ORG_NODESC, ORG_NODESC, ORG_NODESC, ORG_NODESC, ORG_NODESC, ORG_NODESC, ORG_NODESC},
    .presets = ORG_PRESETS,
    .npresets = ORG_NFACTORY,
    .note_on = org_note_on_unused,
    .render = org_render_unused,
    .knob = {P_E0, P_E1, P_E2, P_E3},
};
