/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 SMKOrgan Contributors (Giubiasco Mascioni 2008 Pipe Organ)
 * Built on the bare-metal SMK-37 Pro / Felucca platform (GPL-3.0-only). */
/* GIUBIASCO v0.3-hifi — 6-bit BRR High-Fidelity 3-Sound Pipe Organ Engine (eng_organ.c)
 *
 * Ultra-clean 4-bank / 26-zone 6-bit Block-Adaptive 2nd-Order DPCM (BRR-6) pipe organ
 * built directly from the 48 kHz / 24-bit Mascioni 2008 (Santa Maria Assunta, Giubiasco)
 * recordings (51–63 dB SNR across every zone, ~0.85–1.15 s settled sustain loops, wrap=0!):
 *
 *   Manual (7 zones C2..E5, active bank 100% resident in .pool SRAM):
 *     Bank 0 — MAN SUAVE : GO Principale 8' + GO Flauto a camino 8'
 *     Bank 1 — MAN PLENO : Organo Pleno (GO + Positivo Tergale; no Voce Umana / Cello / Trem / Zimb)
 *
 *   Pedale (6 zones C2..E4, active bank 100% resident in .pool SRAM):
 *     Bank 2 — PED SUAVE : P Subbasso 16' + P Flauto 8'
 *     Bank 3 — PED FORTE : P Subbasso 16' + P Flauto 8' + P Contro Fagotto 16' (no Ottava 4')
 *
 *   3 Core Sounds (Factory Scenes):
 *     Sound 1 — 1 SUAVE        : Manual Suave + Baixo Suave
 *     Sound 2 — 2 SUAVE + PED+ : Manual Suave + Baixo Forte
 *     Sound 3 — 3 TUTTI PLENO  : Organo Pleno + Baixo Forte
 *
 * DSP Highlights:
 *   - 32 polyphonic voices with freestanding integer 6-bit BRR block decoder + 4-point
 *     Catmull-Rom / Hermite spline resampler (zero libm, zero 64-bit mul in hot loop!).
 *   - 100% linear chord summing (zero voice-bus intermodulation distortion; clean soft-knee
 *     DAC safety limiter in fx.c master_out()!).
 *   - Zero SPI Flash XIP reads in the audio ISR (both active Manual and active Pedale banks
 *     run from zero-wait-state .pool SRAM with click-free micro-fade bank-swap handshake!).
 *   - 100% transparent Swell Box bypass when open; smooth shutter LP when closed.
 *   - Momentary Sustain Pedal -> Auto-Bass Pedale Coupler (lowest manual note -> Pedale).
 */
#include "giubiasco_rom.h"

/* ----------------------------------------------------- patch byte layout --- */
enum {
    /* 0..4: 2-division timbre levels, independent enables, and active Sound preset */
    OP_MAN_LVL    = 0,   /* 0 Suave (Prin+Fl 8'), 1 Pleno (Organo Pleno GO+Positivo) */
    OP_PED_LVL    = 1,   /* 0 Suave (Sub+Flauto), 1 Forte (Sub+Flauto+Contro Fagotto) */
    OP_MAN_ON     = 2,   /* 0 off, 1 on */
    OP_PED_ON     = 3,   /* 0 off (momentary via pedal), 1 latched on */
    OP_SCENE      = 4,   /* 0..2 = Sound 1..3, 3 = Custom */
    /* 7..16: keyboard split, temperament, voicing & expression */
    OP_SPLIT_MODE = 7,   /* 0 FULL MANUAL (+ Auto-Bass), 1 SPLIT PED|MAN */
    OP_SPLIT_PT   = 8,   /* split MIDI note = 36 + val (default 12 = C3 / MIDI 48) */
    OP_TEMP       = 9,   /* 0 Tartini-Vallotti, 1 Equal 12-TET, 2 Meantone 1/4 */
    OP_WINDSAG    = 10,  /* 0..100 mechanical windchest pressure sag */
    OP_STEREO     = 11,  /* 0..100 C/C# windchest stereo width */
    OP_MAN_BAL    = 12,  /* 0..100 Manual volume (Fader 2) */
    OP_PED_BAL    = 13,  /* 0..100 Pedale volume (Fader 3) */
    OP_EXPR       = 14,  /* 0..60 Swell box attenuation (0 = open, 60 = -30 dB) (Fader 1) */
    OP_PED_OCT    = 15,  /* 0 = AUTO -1 OCT, 1 = SAME OCT (default for C2..C5 keybed) */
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
#define OP_UB OP_MAN_LVL

static inline uint32_t org_c9(uint32_t b) { return b <= 8u ? (b == 0u ? 4u : b) : 4u; }
static inline int32_t org_c11(uint32_t b) { return b <= 10u ? (b == 0u ? 0 : (int32_t)b - 5) : 0; }
static inline uint32_t org_ci(uint32_t id, uint32_t b)
{
    if (id == OP_SPLIT_PT)
        return b <= 48u ? b : 12u;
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
/* Active Manual bank (<= 156 KB) + active Pedale bank (<= 82 KB) both live 100%
 * inside zero-wait-state .pool SRAM — ZERO SPI Flash XIP reads in the audio ISR! */
#define GIU_MAN_CACHE_BYTES 167936u
#define GIU_PED_CACHE_BYTES 86016u

static uint8_t giu_ram_man[GIU_MAN_CACHE_BYTES] __attribute__((section(".pool")));
static uint8_t giu_ram_ped[GIU_PED_CACHE_BYTES] __attribute__((section(".pool")));

static uint32_t giu_rom_base[2];            /* ROM base offset of cached [MAN, PED] bank */
static volatile uint8_t giu_slot_want[2]   = { 0u, 2u };
static volatile uint8_t giu_slot_loaded[2] = { 255u, 255u };
static volatile uint8_t giu_div_ack[2];

/* ---------------------------------------------------- voice & organ state --- */
#define PO_NVOICE 32u
#define PO_QLEN 64u
#define PO_NKEY 160u    /* 0..60 Manual Ch1, 64..124 Manual Ch2 mirror, 128..159 Pedale direct Ch3 */

typedef struct {
    uint8_t  active;
    uint8_t  gate;
    uint8_t  div;       /* 0 MAN, 1 PED */
    uint8_t  bank;      /* 0..3 */
    uint8_t  note;      /* sounding MIDI note tag (for voice matching & release) */
    uint8_t  zone_idx;  /* global index into GIU_ZONES[0..25] */
    uint8_t  blk_pos;   /* next sample index inside blk[0..31], 32 => decode next block */
    uint8_t  pad0;
    uint16_t blk_idx;   /* next 32-sample BRR-6 block index to decode */
    int16_t  p1;        /* BRR-6 2nd-order predictor state z^-1 */
    int16_t  p2;        /* BRR-6 2nd-order predictor state z^-2 */
    uint16_t pad1;
    uint32_t frac_q16;  /* fractional phase within current sample [0..65535] */
    uint32_t inc_q16;   /* source samples per 44.1 kHz output sample (Q16) */
    uint32_t age;
    const uint8_t *data;/* pointer into .pool SRAM bank cache */
    float    s0, s1, s2, s3; /* 4-point Catmull-Rom / Hermite history */
    float    env;
    float    rel_mult;
    float    gain;      /* zone voicing gain * normalization */
    float    pan_l, pan_r;
    int16_t  blk[GIU_BRR_BLK_SAMPLES]; /* decoded 32-sample PCM16 block cache */
} po_voice_t;

static struct {
    uint8_t  keys[PO_NKEY];
    uint32_t kage[PO_NKEY];
    uint32_t kseq;
    uint32_t ndown;

    /* Manual held note tracking (for Auto-Bass lowest-note coupler!) */
    uint8_t  man_held[128];
    uint8_t  ped_direct[128];
    uint8_t  autobass_on;
    uint8_t  autobass_note;  /* logical manual MIDI note currently driving auto-bass */
    uint8_t  autobass_ped_n; /* sounding ped MIDI tag (for clean release) */
    uint8_t  ped_cpl_prev;

    /* Event ring from org_key() -> audio ISR */
    uint8_t  q[PO_QLEN];
    uint8_t  qk[PO_QLEN];
    uint32_t nq;

    /* 32 Hi-Fi BRR-6 pipe voices */
    po_voice_t v[PO_NVOICE];
    uint32_t vage;
    uint32_t nacl;          /* active voice count (checked by settings.c) */

    /* Cached patch parameters */
    uint8_t  man_lvl, ped_lvl;
    uint8_t  man_on, ped_on;
    uint8_t  temp;
    uint8_t  ped_oct;
    float    man_bal, ped_bal;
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
static float po_rel_mult(uint32_t rel_ms)
{
    float n = (float)(rel_ms < 25u ? 25u : rel_ms) * 44.1f;
    float m = 1.0f - (6.907755f / n);
    return m < 0.985f ? 0.985f : (m > 0.9997f ? 0.9997f : m);
}

/* ---------------------------------------------- SRAM Bank Cache Manager --- */
static void giu_copy_bank(uint32_t div, uint32_t bank_id)
{
    const giu_bank_desc_t *bd = &GIU_BANKS[bank_id];
    const giu_zone_t *z0 = &GIU_ZONES[bd->zone_start];
    const giu_zone_t *zl = &GIU_ZONES[bd->zone_start + bd->n_zones - 1u];
    uint32_t rom_start = z0->data_off;
    uint32_t rom_end   = (zl->data_off + zl->n_bytes + 3u) & ~3u;
    uint32_t sz = rom_end - rom_start;
    uint8_t *dst = (div == GIU_DIV_MAN) ? giu_ram_man : giu_ram_ped;
    uint32_t cap = (div == GIU_DIV_MAN) ? GIU_MAN_CACHE_BYTES : GIU_PED_CACHE_BYTES;
    if (sz <= cap) {
        memcpy(dst, GIU_SAMPLE_ROM + rom_start, sz);
        giu_rom_base[div] = rom_start;
    }
}

static uint32_t giu_fade_div_voices(uint32_t div)
{
    uint32_t i, alive = 0u;
    for (i = 0u; i < PO_NVOICE; i++) {
        if (org.v[i].active && org.v[i].div == div) {
            org.v[i].gate = 0u;
            /* Fast ~3 ms smooth exponential fade-out before swapping SRAM bank (zero click!) */
            if (org.v[i].rel_mult > 0.945f)
                org.v[i].rel_mult = 0.945f;
            alive++;
        }
    }
    return alive;
}

static void giu_sync_banks(void)
{
    uint32_t div;
    giu_slot_want[GIU_DIV_MAN] = (uint8_t)(org_patch[OP_MAN_LVL] & 1u);
    giu_slot_want[GIU_DIV_PED] = (uint8_t)(2u + (org_patch[OP_PED_LVL] & 1u));
    RING_PUBLISH();

    for (div = 0u; div < 2u; div++) {
        uint8_t want = giu_slot_want[div];
        if (giu_slot_loaded[div] == want)
            continue;
        /* Swap immediately on boot (255), or once audio ISR has smoothly faded out old voices */
        if (giu_slot_loaded[div] == 255u || giu_div_ack[div]) {
            giu_copy_bank(div, want);
            RING_PUBLISH();
            giu_slot_loaded[div] = want;
            giu_div_ack[div] = 0u;
            RING_PUBLISH();
        } else {
            /* If no voices are currently active in this division (e.g. idle), swap right away */
            uint32_t i, busy = 0u;
            for (i = 0u; i < PO_NVOICE; i++)
                if (org.v[i].active && org.v[i].div == div)
                    busy = 1u;
            if (!busy) {
                giu_copy_bank(div, want);
                RING_PUBLISH();
                giu_slot_loaded[div] = want;
                giu_div_ack[div] = 0u;
                RING_PUBLISH();
            }
        }
    }
}

/* ----------------------------------------------------- Factory 3 Sounds --- */
#define ORG_NFACTORY 3u

typedef struct {
    const char *name;
    uint8_t man_lvl;
    uint8_t ped_lvl;
    uint8_t rev_send;
    uint8_t rev_size;
} giu_scene_t;

static const giu_scene_t GIU_SCENES[ORG_NFACTORY] = {
    { "1 SUAVE",        0u, 0u, 54u, 88u }, /* Manual Prin+Fl 8' + Ped Sub+Flauto */
    { "2 SUAVE + PED+", 0u, 1u, 56u, 90u }, /* Manual Prin+Fl 8' + Ped Sub+Fl+Fagotto */
    { "3 TUTTI PLENO",  1u, 1u, 60u, 94u }, /* Organo Pleno (GO+Pos) + Ped Sub+Fl+Fagotto */
};

static uint8_t ORG_FACTORY[ORG_NFACTORY][ORG_PSIZE];
static const int16_t ORG_LEVEL[ORG_NFACTORY] = { 114, 114, 112 };
static uint8_t ORG_RVB[ORG_NFACTORY][2];
static preset_t ORG_PRESETS[ORG_NFACTORY];
static uint8_t giu_presets_ready;

static uint32_t org_pmax(uint32_t id)
{
    switch (id) {
    case OP_MAN_LVL: case OP_PED_LVL: return 1u;
    case OP_MAN_ON:  case OP_PED_ON:  return 1u;
    case OP_SCENE:      return 3u;
    case OP_SPLIT_MODE: return 1u;
    case OP_SPLIT_PT:   return 48u;
    case OP_TEMP:       return 2u;
    case OP_WINDSAG: case OP_STEREO: case OP_MAN_BAL: case OP_PED_BAL: return 100u;
    case OP_EXPR:       return 60u;
    case OP_PED_OCT:    return 1u;
    case OP_EQ_LOW: case OP_EQ_MID: case OP_EQ_HIGH: return 24u;
    case OP_EQ_FREQ:    return 11u;
    case OP_SPLIT:      return 1u;
    default:            return 127u;
    }
}

static void org_sanitize(uint8_t *v)
{
    v[OP_MAN_LVL]    = v[OP_MAN_LVL] ? 1u : 0u;
    v[OP_PED_LVL]    = v[OP_PED_LVL] ? 1u : 0u;
    v[OP_MAN_ON]     = v[OP_MAN_ON]  ? 1u : 0u;
    v[OP_PED_ON]     = v[OP_PED_ON]  ? 1u : 0u;
    if (v[OP_SCENE] > 3u) v[OP_SCENE] = 3u;
    v[OP_SPLIT_MODE] = v[OP_SPLIT_MODE] ? 1u : 0u;
    if (v[OP_SPLIT_PT] > 48u) v[OP_SPLIT_PT] = 12u;
    if (v[OP_TEMP] > 2u) v[OP_TEMP] = 0u;
    if (v[OP_WINDSAG] > 100u) v[OP_WINDSAG] = 20u;
    if (v[OP_STEREO] > 100u)  v[OP_STEREO]  = 72u;
    if (v[OP_MAN_BAL] > 100u) v[OP_MAN_BAL] = 100u;
    if (v[OP_PED_BAL] > 100u) v[OP_PED_BAL] = 92u;
    if (v[OP_EXPR] > 60u)     v[OP_EXPR]    = 0u;
    v[OP_PED_OCT] = v[OP_PED_OCT] ? 1u : 0u;
    v[OP_SPLIT]   = v[OP_SPLIT_MODE] ? 1u : 0u;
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
        dst[OP_MAN_LVL]    = sc->man_lvl;
        dst[OP_PED_LVL]    = sc->ped_lvl;
        dst[OP_MAN_ON]     = 1u;
        dst[OP_PED_ON]     = 1u;
        dst[OP_SCENE]      = (uint8_t)p;
        dst[OP_SPLIT_MODE] = 0u;   /* Full Manual + Auto-Bass default */
        dst[OP_SPLIT_PT]   = 12u;  /* C3 (MIDI 48, center of C2..C5 priority range) */
        dst[OP_SPLIT]      = 0u;
        dst[OP_TEMP]       = 0u;   /* Modified Tartini-Vallotti (authentic Giubiasco!) */
        dst[OP_WINDSAG]    = 20u;
        dst[OP_STEREO]     = 72u;
        dst[OP_MAN_BAL]    = 100u;
        dst[OP_PED_BAL]    = 92u;
        dst[OP_EXPR]       = 0u;   /* Swell open (100% transparent bypass) */
        dst[OP_PED_OCT]    = 1u;   /* SAME OCT default (C2..C5 -> 16' C1..C4) */
        dst[OP_EQ_LOW]     = 0u;
        dst[OP_EQ_MID]     = 0u;
        dst[OP_EQ_FREQ]    = 5u;
        dst[OP_EQ_HIGH]    = 0u;

        ORG_RVB[p][0] = 0u; /* 0 = NAVE HALL (8-line Paley FDN cathedral reverb) */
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
        if (org_patch[OP_MAN_LVL] == GIU_SCENES[s].man_lvl &&
            org_patch[OP_PED_LVL] == GIU_SCENES[s].ped_lvl) {
            org_patch[OP_SCENE] = (uint8_t)s;
            return;
        }
    }
    org_patch[OP_SCENE] = 3u; /* Custom combination (e.g. Pleno + Baixo Suave) */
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
        org_patch[OP_SPLIT] = v ? 1u : 0u;
    if (i == OP_MAN_LVL || i == OP_PED_LVL)
        giu_check_scene_match();
    RING_PUBLISH();
    org_pgen++;
    if (i == OP_MAN_LVL || i == OP_PED_LVL)
        giu_sync_banks();
}

/* Recall one of the 3 Sounds while preserving user's Pedale ON/OFF preference */
static void giu_apply_scene(uint32_t sc)
{
    if (sc >= ORG_NFACTORY)
        return;
    org_patch[OP_MAN_LVL] = GIU_SCENES[sc].man_lvl;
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

/* ------------------------------------------- 6-bit BRR Block Decoding --- */
static void brr6_decode_block(po_voice_t *v, const giu_zone_t *z)
{
    const uint8_t *p;
    uint32_t hdr, filt, step, g;
    int32_t p1, p2;
    int16_t *dst = v->blk;

    if (v->blk_idx >= z->end_blk) {
        /* Exact 3-pass fixed-point loop wrap -> zero click, zero DC drift! */
        v->blk_idx = z->loop_blk;
        v->p1 = z->loop_p1;
        v->p2 = z->loop_p2;
    }

    p = v->data + (uint32_t)v->blk_idx * GIU_BRR_BLK_BYTES;
    hdr = p[0];
    filt = hdr >> 6;
    step = GIU_BRR_STEP[hdr & 63u];
    p1 = v->p1;
    p2 = v->p2;
    p++;

    for (g = 0u; g < 8u; g++, p += 3) {
        uint32_t w = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
        uint32_t k;
        for (k = 0u; k < 4u; k++) {
            int32_t q = (int32_t)((w >> (k * 6u)) & 63u) - 32;
            int32_t pred;
            int32_t s;
            if (filt == 0u)      pred = 0;
            else if (filt == 1u) pred = (p1 * 15) >> 4;
            else if (filt == 2u) pred = (p1 * 29 - p2 * 14) >> 4;
            else                 pred = (p1 * 24 - p2 * 9) >> 4;
            s = pred + q * (int32_t)step;
            if (s > 32767) s = 32767;
            else if (s < -32768) s = -32768;
            p2 = p1;
            p1 = s;
            *dst++ = (int16_t)s;
        }
    }

    v->p1 = (int16_t)p1;
    v->p2 = (int16_t)p2;
    v->blk_idx++;
    v->blk_pos = 0u;
}

static inline int16_t brr6_next_sample(po_voice_t *v, const giu_zone_t *z)
{
    if (v->blk_pos >= GIU_BRR_BLK_SAMPLES)
        brr6_decode_block(v, z);
    return v->blk[v->blk_pos++];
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
    if (bd->div == GIU_DIV_MAN)
        return giu_ram_man + (z->data_off - giu_rom_base[GIU_DIV_MAN]);
    return giu_ram_ped + (z->data_off - giu_rom_base[GIU_DIV_PED]);
}

/* Start a single BRR-6 pipe voice on (div, bank_id, key_midi, pitch_midi) */
static void po_voice_start_bank(uint32_t div, uint32_t bank_id, uint32_t key_midi, uint32_t pitch_midi)
{
    uint32_t i, best = PO_NVOICE, zi;
    const giu_zone_t *z;
    const giu_bank_desc_t *bd;
    po_voice_t *v;
    float f_target, f_root, ratio, pan;
    int32_t det_hash;

    if (giu_slot_loaded[div] != bank_id)
        return; /* SRAM bank swap in progress (<= 3 ms) */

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

    /* Exact frequency ratio: target note (with temperament + A4 tuning) / zone root */
    f_target = GIU_MIDI_HZ[pitch_midi < 128u ? pitch_midi : 127u]
             * GIU_TEMP_RATIO[org.temp < 3u ? org.temp : 0u][pitch_midi % 12u]
             * ((float)org_tune_hz * (1.0f / 440.0f));
    f_root   = GIU_MIDI_HZ[z->root_midi < 128u ? z->root_midi : 127u];
    /* Subtle deterministic organic pipe micro-variation (+-0.10 cents) */
    det_hash = (int32_t)(((bank_id * 131u + pitch_midi * 37u) * 2654435761u) >> 24) - 128;
    ratio = (f_target / f_root) * (1.0f + (float)det_hash * (0.00006f / 128.0f));
    ratio *= (float)z->sr_hz * (1.0f / 44100.0f);
    if (ratio < 0.05f) ratio = 0.05f;
    if (ratio > 3.5f)  ratio = 3.5f;

    v->active   = 1u;
    v->gate     = 1u;
    v->div      = (uint8_t)div;
    v->bank     = (uint8_t)bank_id;
    v->note     = (uint8_t)key_midi;
    v->zone_idx = (uint8_t)zi;
    v->blk_idx  = 0u;
    v->blk_pos  = GIU_BRR_BLK_SAMPLES; /* force decode of block 0 on first read */
    v->p1       = 0;
    v->p2       = 0;
    v->frac_q16 = 0u;
    v->inc_q16  = (uint32_t)(ratio * 65536.0f);
    v->age      = ++org.vage;
    v->data     = po_zone_sram_ptr(bank_id, zi);
    v->env      = 1.0f;
    v->rel_mult = po_rel_mult(bd->rel_ms);

    /* Balanced dynamic voicing across Suave -> Pleno and Pedale Suave -> Forte (zero mud, zero clip!) */
    static const float BANK_VOICE_GAIN[GIU_NBANKS] = {
        1.05f,  /* 0: MAN SUAVE (Principale 8' + Flauto 8') */
        1.58f,  /* 1: MAN PLENO (Organo Pleno GO + Positivo) */
        0.86f,  /* 2: PED SUAVE (Subbasso 16' + Flauto 8') */
        1.18f   /* 3: PED FORTE (Subbasso 16' + Flauto 8' + Contro Fagotto 16') */
    };
    v->gain = (float)z->gain_q12 * (1.0f / (4096.0f * 32768.0f)) * BANK_VOICE_GAIN[bank_id];

    /* Prime 4-point Catmull-Rom spline buffer from real pipe attack */
    v->s0 = 0.0f;
    v->s1 = (float)brr6_next_sample(v, z);
    v->s2 = (float)brr6_next_sample(v, z);
    v->s3 = (float)brr6_next_sample(v, z);

    /* Authentic C / C# windchest stereo placement */
    {
        float side = ((pitch_midi & 1u) ? 1.0f : -1.0f);
        float bass_w = 1.0f - 0.006f * (float)(pitch_midi > 36u ? pitch_midi - 36u : 0u);
        if (bass_w < 0.45f) bass_w = 0.45f;
        if (div == GIU_DIV_PED)
            side *= 0.50f; /* Pedale bass towers slightly centered for tight low end */
        pan = side * bass_w * 0.42f * org.stereo_w;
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

/* Trigger active Pedale bank (2=Suave Sub+Flauto, 3=Forte Sub+Flauto+Contro Fagotto).
 * drop_oct: 1 when coupled from manual via Auto-Bass. */
static void po_ped_trigger(uint32_t key_midi, uint32_t manual_midi, uint32_t drop_oct)
{
    uint32_t bank_id = 2u + (org.ped_lvl & 1u);
    uint32_t p = manual_midi;

    if (drop_oct && org.ped_oct == 0u) {
        /* Optional -1 OCT coupler: drops C3..C5 to C2..C4 while keeping C2..B2 at authentic 16' C1..B1 */
        if (p >= 48u)
            p -= 12u;
    }
    /* Keep within authentic 30-note pedalboard upper limit (F4 = 65 -> sounding 16' F3) */
    while (p > 65u)
        p -= 12u;

    po_voice_start_bank(GIU_DIV_PED, bank_id, key_midi, p);
}

/* Re-evaluate Auto-Bass Pedale Coupler (lowest held manual note -> Pedale!) */
static void po_update_autobass(void)
{
    uint32_t m, lowest = 255u;
    uint8_t active = (uint8_t)(org.ped_on || org_sustain);

    if (active) {
        for (m = 0u; m < 128u; m++) {
            if (org.man_held[m]) {
                lowest = m;
                break;
            }
        }
    }

    if (lowest != 255u) {
        if (!org.autobass_on || org.autobass_note != (uint8_t)lowest) {
            if (org.autobass_on)
                po_voice_release_div(GIU_DIV_PED, org.autobass_ped_n);
            org.autobass_on = 1u;
            org.autobass_note = (uint8_t)lowest;
            org.autobass_ped_n = (uint8_t)(128u + (lowest & 127u));
            po_ped_trigger(org.autobass_ped_n, lowest, 1u);
        }
    } else if (org.autobass_on) {
        po_voice_release_div(GIU_DIV_PED, org.autobass_ped_n);
        org.autobass_on = 0u;
    }
}

/* Queue key press/release (contract: 0..60 Manual Ch1, 64..124 Manual Ch2, 128..159 PED direct) */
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
            /* Main keybed / MIDI Ch 1 */
            uint32_t midi = 36u + k;
            uint32_t smode = org_patch[OP_SPLIT_MODE];
            uint32_t spt   = 36u + org_ci(OP_SPLIT_PT, org_patch[OP_SPLIT_PT]);
            if (smode == 0u) {
                /* FULL MANUAL + Auto-Bass */
                if (on) {
                    org.man_held[midi] = 1u;
                    if (org.man_on)
                        po_voice_start_bank(GIU_DIV_MAN, org.man_lvl, midi, midi);
                } else {
                    org.man_held[midi] = 0u;
                    po_voice_release_div(GIU_DIV_MAN, midi);
                }
                need_ab = 1u;
            } else {
                /* SPLIT PED | MAN: left hand (< spt) = Pedale direct, right hand (>= spt) = Manual */
                if (on) {
                    if (midi < spt) {
                        org.ped_direct[midi] = 1u;
                        po_ped_trigger(midi, midi, 1u);
                    } else {
                        org.man_held[midi] = 1u;
                        if (org.man_on)
                            po_voice_start_bank(GIU_DIV_MAN, org.man_lvl, midi, midi);
                    }
                } else {
                    org.ped_direct[midi] = 0u;
                    org.man_held[midi] = 0u;
                    po_voice_release_div(GIU_DIV_PED, midi);
                    po_voice_release_div(GIU_DIV_MAN, midi);
                }
                need_ab = 1u;
            }
        } else if (k >= 64u && k <= 124u) {
            /* MIDI Ch 2 -> plays Manual as well */
            uint32_t midi = 36u + (k - 64u);
            if (on) {
                org.man_held[midi] = 1u;
                if (org.man_on)
                    po_voice_start_bank(GIU_DIV_MAN, org.man_lvl, midi, midi);
            } else {
                org.man_held[midi] = 0u;
                po_voice_release_div(GIU_DIV_MAN, midi);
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

    if (need_ab || org_sustain != org.ped_cpl_prev ||
        ((org.ped_on || org_sustain) && !org.autobass_on && giu_slot_loaded[GIU_DIV_PED] == giu_slot_want[GIU_DIV_PED])) {
        org.ped_cpl_prev = org_sustain;
        po_update_autobass();
    }
}

static void org_sustain_up(void) { org_sustain = 0u; }
static void org_sustain_on(void) { org_sustain = 1u; }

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

static void org_all_off(void) { org_panic(); }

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
    uint8_t prev_man_on = org.man_on;
    uint8_t prev_ped_on = org.ped_on;

    if (org_pgen == org_pgen_seen)
        return;
    org_pgen_seen = org_pgen;

    org.man_lvl = org_patch[OP_MAN_LVL] & 1u;
    org.ped_lvl = org_patch[OP_PED_LVL] & 1u;
    org.man_on  = org_patch[OP_MAN_ON]  ? 1u : 0u;
    org.ped_on  = org_patch[OP_PED_ON]  ? 1u : 0u;
    org.temp    = org_patch[OP_TEMP]    % 3u;
    org.ped_oct = org_patch[OP_PED_OCT] ? 1u : 0u;

    org.wind_sag_amt = (float)org_patch[OP_WINDSAG] * 0.01f;
    org.stereo_w     = (float)org_patch[OP_STEREO]  * 0.01f;
    /* Smooth audio-taper fader law: x * (0.35 + 0.65 * x) */
    {
        float xm = (float)org_patch[OP_MAN_BAL] * 0.01f;
        float xp = (float)org_patch[OP_PED_BAL] * 0.01f;
        org.man_bal = xm * (0.35f + 0.65f * xm);
        org.ped_bal = xp * (0.35f + 0.65f * xp);
    }

    if (prev_man_on && !org.man_on) {
        uint32_t i;
        for (i = 0u; i < PO_NVOICE; i++)
            if (org.v[i].active && org.v[i].div == GIU_DIV_MAN)
                org.v[i].gate = 0u;
    }
    if (prev_ped_on != org.ped_on)
        po_update_autobass();
}

/* ------------------------------------------- Audio ISR Render (CTL = 32) --- */
static uint32_t org_track_render(track_t *t, int32_t *out, uint32_t n)
{
    float bl[CTL], br[CTL];
    uint32_t i, vi, active_n = 0u;
    float sag_target, sag_amp;
    (void)t;

    /* Click-free bank-swap handshake: smoothly micro-fade old voices (~3 ms) then ack SRAM copy */
    for (i = 0u; i < 2u; i++) {
        if (giu_slot_want[i] != giu_slot_loaded[i]) {
            if (giu_fade_div_voices(i) == 0u) {
                if (i == GIU_DIV_PED)
                    org.autobass_on = 0u;
                giu_div_ack[i] = 1u;
                RING_PUBLISH();
            }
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
    sag_target = (float)active_n * 0.0020f * org.wind_sag_amt;
    if (sag_target > 0.04f) sag_target = 0.04f;
    org.wind_sag += (sag_target - org.wind_sag) * 0.025f;
    sag_amp = 1.0f - org.wind_sag;

    /* Render every active 6-bit BRR voice with 4-point Catmull-Rom / Hermite spline interpolation */
    for (vi = 0u; vi < PO_NVOICE; vi++) {
        po_voice_t *v = &org.v[vi];
        const giu_zone_t *z;
        float vgain;
        uint32_t inc;

        if (!v->active)
            continue;
        if (giu_slot_loaded[v->div] != v->bank)
            continue;

        z = &GIU_ZONES[v->zone_idx];
        vgain = v->gain * sag_amp * (v->div == GIU_DIV_MAN ? org.man_bal : org.ped_bal);
        inc = (uint32_t)((float)v->inc_q16 * (1.0f - org.wind_sag * 0.025f));

        for (i = 0u; i < n; i++) {
            float ft, c0, c1, c2, c3, y;

            if (!v->gate) {
                v->env *= v->rel_mult;
                if (v->env < 1e-4f) {
                    v->env = 0.0f;
                    v->active = 0u;
                    break;
                }
            }

            ft = (float)v->frac_q16 * (1.0f / 65536.0f);
            c0 = v->s1;
            c1 = 0.5f * (v->s2 - v->s0);
            c2 = v->s0 - 2.5f * v->s1 + 2.0f * v->s2 - 0.5f * v->s3;
            c3 = 0.5f * (v->s3 - v->s0) + 1.5f * (v->s1 - v->s2);
            y  = (((c3 * ft + c2) * ft + c1) * ft + c0) * (v->env * vgain);

            bl[i] += y * v->pan_l;
            br[i] += y * v->pan_r;

            v->frac_q16 += inc;
            while (v->frac_q16 >= 65536u) {
                v->frac_q16 -= 65536u;
                v->s0 = v->s1;
                v->s1 = v->s2;
                v->s2 = v->s3;
                v->s3 = (float)brr6_next_sample(v, z);
            }
        }
    }

    /* Acoustic Swell Box: 100% transparent linear bypass when open (>= 0.97),
     * smooth wooden shutter LP only when actually closing the swell! */
    org.expr_cur += (org.expr_target - org.expr_cur) * 0.08f;
    if (org.expr_cur >= 0.97f) {
        for (i = 0u; i < n; i++) {
            float fl = bl[i] * org.expr_cur;
            float fr = br[i] * org.expr_cur;
            org.swell_lp_l = fl;
            org.swell_lp_r = fr;
            fl *= 115000.0f;
            fr *= 115000.0f;
            out[i] = (int32_t)(0.5f * (fl + fr));
            org_stereo_side[i] = (int32_t)(0.5f * (fl - fr));
        }
    } else {
        float lp_alpha = 0.22f + 0.78f * org.expr_cur;
        for (i = 0u; i < n; i++) {
            float fl = bl[i] * org.expr_cur;
            float fr = br[i] * org.expr_cur;
            org.swell_lp_l += (fl - org.swell_lp_l) * lp_alpha;
            org.swell_lp_r += (fr - org.swell_lp_r) * lp_alpha;
            fl = org.swell_lp_l * 115000.0f;
            fr = org.swell_lp_r * 115000.0f;
            out[i] = (int32_t)(0.5f * (fl + fr));
            org_stereo_side[i] = (int32_t)(0.5f * (fl - fr));
        }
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
