/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments;
 * SMKOrgan v0.2 streamlined cathedral acoustic FX chain (8-line Paley FDN Hall/Cloud + 3-band EQ). */
/* Streamlined Effects for SMKOrgan v0.2 ADPCM Pipe Organ:
 *   - Removed unused synth delay (128 KB .pool), chorus (4 KB .pool), rotary speaker (~78 KB Flash),
 *     distortion/drive (~14 KB Flash), and Room/Spring/Plate reverbs (~24 KB .pool) to maximize
 *     Flash & SRAM headroom for authentic 48 kHz Giubiasco ADPCM pipe samples.
 *   - Keeps the crown jewel: 8-line Paley FDN Stereo Cathedral Reverb (HALL & CLOUD modes),
 *     C/C# windchest stereo dry mix (org_stereo_side), 3-band stereo EQ (eng_eq.c),
 *     DC blocker, and speaker lowcut / BASS+. */

static const uint16_t HL_LEN[8] = {701, 769, 829, 887, 953, 1021, 1091, 1163}; /* (+1 each: mirror) */
#define HL_NL 8u
#define HL_NAP 2u
#define HL_NAPX 4u
#define HL_NC (CTL / 2u)
#define HL_MOD 1
#define HL_LPM 0x69u
#define HL_KD(d) (32767 - (d) * 180)
#define HL_LOUD 32
#define HL_OUT 5
static const uint16_t HL_AP[HL_NAPX] = {131, 307, 89, 223};
static const int16_t HL_APG[HL_NAPX] = {11469, 10240, 9830, 9011}; /* Q14: 0.7, 0.625, 0.6, 0.55 */

#define HL_COMB_LEN (701u + 769u + 829u + 887u + 953u + 1021u + 1091u + 1163u + HL_NL)
#define HL_AP_LEN   (131u + 307u)
#define HL_APX_LEN  (89u + 223u)

static int16_t rev_comb[HL_COMB_LEN] __attribute__((section(".pool")));
static int16_t rev_ap[HL_AP_LEN]     __attribute__((section(".pool")));
static int16_t rev_apx[HL_APX_LEN]   __attribute__((section(".pool")));

static struct {
    uint16_t i[HL_NL], d[HL_NAPX];
    uint8_t  mode;      /* 0 HALL (church nave), 1 CLOUD (cathedral) */
    uint8_t  rev_on;
    uint8_t  rtype;
    uint8_t  side;
    int32_t  lp[HL_NL], le[HL_NL];
    int32_t  x, m, s, hp, he, hp2, he2;
    int16_t  g[HL_NL], sz;
    uint32_t ph;
    int32_t  sd[CTL];
    int32_t  bx[HL_NC], l[HL_NC], r[HL_NC];
    int16_t  y[HL_NL][HL_NC];
} hl __attribute__((section(".pool")));

#define rev_side (hl.sd)
#define RDAMP (127 - song.g[G_RDAMP])

/* ----------------------------------------------------- master output --- */
static volatile uint8_t fx_usb_fixed;
#define MASTER_FULL 4096
#define ORG_TO_MASTER 728
static inline uint32_t master_of_pot(uint32_t k10) { return (k10 * k10) >> 8; }

static __attribute__((noinline)) void usb_fixed_dac(int32_t *out, uint32_t n)
{
    uint32_t i;
    int32_t m = (int32_t)song.master_q12;
    for (i = 0; i < 2u * n; i++)
        out[i] = (out[i] * m) >> 12;
}

static volatile uint8_t fx_lowcut;
static int32_t lc_l1, lc_l2, lc_r1, lc_r2, dc_l, dc_r, dce_l, dce_r;
static int32_t lce[4];

static inline int32_t dc_block(int32_t x, int32_t *dc, int32_t *err)
{
    int32_t e = (x << 6) - *dc + *err, d = e >> 12;
    *err = e - (d << 12);
    *dc += d;
    return x - ((*dc + 32) >> 6);
}

static inline int32_t lowcut1(int32_t x, int32_t *lc, int32_t *err, uint32_t sh)
{
    int32_t e = x - *lc + *err, d = e >> sh;
    *err = e - (d << sh);
    *lc += d;
    return x - *lc;
}

static int32_t sb_lp1, sb_lp2, sb_lp3, sb_lp4, sb_env, sb_h1, sb_h2, sb_hl;
static inline int32_t spk_bass(int32_t m)
{
    int32_t a, t, u;
    sb_lp1 += ((m - sb_lp1) * 692) >> 15;
    sb_lp2 += ((sb_lp1 - sb_lp2) * 692) >> 15;
    sb_lp3 += ((sb_lp2 - sb_lp3) * 692) >> 15;
    sb_lp4 += ((sb_lp3 - sb_lp4) * 692) >> 15;
    a = sb_lp4 < 0 ? -sb_lp4 : sb_lp4;
    if (a > sb_env)
        sb_env += (a - sb_env) >> 2;
    else if (sb_env > 0)
        sb_env -= (sb_env >> 11) + 1;
    t = clamp(sb_lp4 * 8, -sb_env, sb_env);
    sb_h1 += (t - sb_h1) >> 5;
    u = t - sb_h1;
    sb_h2 += (u - sb_h2) >> 5;
    u -= sb_h2;
    sb_hl += (u - sb_hl) >> 3;
    return sb_hl + (sb_hl >> 1);
}

static inline int32_t soft_limit16(int32_t x)
{
    /* Transparent below +-24576 (-2.5 dBFS); smooth C1 soft knee asymptotic to +-32200.
     * Prevents hard-clip crackling even at 100% MASTER + full Organo Pleno chords! */
    int32_t a = x < 0 ? -x : x;
    if (a <= 24576)
        return x;
    {
        int32_t e = a - 24576;
        int32_t y;
        if (e > 262143)
            e = 262143;
        y = 24576 + (e * 7624) / (e + 7624);
        return x < 0 ? -y : y;
    }
}

static inline void master_out(int32_t *l, int32_t *r)
{
    *l = dc_block(*l, &dc_l, &dce_l);
    *r = dc_block(*r, &dc_r, &dce_r);
    if (fx_lowcut) {
        uint32_t sh = fx_lowcut == 2u ? 5u : 6u;
        int32_t b = fx_lowcut == 2u ? spk_bass((*l + *r) >> 1) : 0;
        *l = lowcut1(*l, &lc_l1, &lce[0], sh);
        *l = lowcut1(*l, &lc_l2, &lce[1], sh) + b;
        *r = lowcut1(*r, &lc_r1, &lce[2], sh);
        *r = lowcut1(*r, &lc_r2, &lce[3], sh) + b;
    }
    *l = soft_limit16(*l);
    *r = soft_limit16(*r);
}

/* Timing helpers kept for seq.c compatibility */
static const uint8_t DIV_DEN[6] = {1, 2, 4, 8, 3, 6};
static uint32_t beat_samples(void) { return (uint32_t)FS * 60u / (uint32_t)song.g[G_BPM]; }
static uint32_t div_samples(uint32_t div)
{
    uint32_t quarter = beat_samples();
    return div < 6u ? quarter / DIV_DEN[div] : div < 10u ? quarter << (div - 5u) : quarter / DIV_DEN[div % 6u];
}

/* ------------------------------------------- 8-Line Paley FDN Reverb --- */
static inline int32_t sh_tz(int32_t m, uint32_t sh) { return (m + ((m >> 31) & ((1 << sh) - 1))) >> sh; }

static uint32_t exp2_neg(uint32_t x)
{
    uint32_t i = x >> 16, u = 32768u - ((x & 0xFFFFu) >> 1), p = 2579u;
    p = ((p * u) >> 15) + 7409u;
    p = ((p * u) >> 15) + 22780u;
    p = ((p * u) >> 15) + 32768u;
    return i < 15u ? p >> (i + 1u) : 0u;
}

static __attribute__((noinline)) void hall_gains(int32_t s, uint32_t mode)
{
    uint32_t kd = mode != 0u ? 42u : 30u, co = mode == 0u ? 59u : 10u, gm = mode == 1u ? 32720u : 32440u;
    uint32_t q = exp2_neg((uint32_t)s * 65536u / kd), k, g;
    for (k = 0; k < HL_NL; k++) {
        g = exp2_neg((HL_LEN[k] * co * q) >> 15);
        hl.g[k] = (int16_t)(((g > gm ? gm : g) * 6193u) >> 15);
    }
    hl.sz = (int16_t)(s + 1 + (int32_t)mode * 256);
}

static inline void hall_ap(int16_t *q, int32_t g, int32_t *x, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        int32_t y = q[i], v = x[i] + sh_tz(y * g, 14);
        q[i] = (int16_t)clamp(v, -32768, 32767);
        x[i] = y - ((v * g + 8192) >> 14);
    }
}

static inline void hall_end(const int16_t *b, int32_t f, int16_t *y, uint32_t n, int32_t g, int lo)
{
    uint32_t i;
    if (lo)
        for (i = 0; i < n; i++)
            y[i] = (int16_t)sh_tz((b[i] + (((b[i + 1u] - b[i]) * f + 128) >> 8)) * g, 14);
    else
        for (i = 0; i < n; i++)
            y[i] = (int16_t)(((b[i] + (((b[i + 1u] - b[i]) * f + 128) >> 8)) * g + 8192) >> 14);
}

static inline void hall_end_lp(const int16_t *b, int16_t *y, uint32_t n, int32_t g, int lo,
                               int32_t *lp, int32_t *le, int32_t kd)
{
    uint32_t i;
    int32_t l = *lp, r = *le, e;
    if (lo)
        for (i = 0; i < n; i++) {
            e = (b[i] - l) * kd + r, r = e & 32767, l += e >> 15;
            y[i] = (int16_t)sh_tz(l * g, 14);
        }
    else
        for (i = 0; i < n; i++) {
            e = (b[i] - l) * kd + r, r = e & 32767, l += e >> 15;
            y[i] = (int16_t)((l * g + 8192) >> 14);
        }
    *lp = l;
    *le = r;
}

#define HL_RUNS(d, len, k, s, body)                                                         \
    for (s = 0; s < HL_NC; s += k) {                                                        \
        k = (len) - (d) < HL_NC - s ? (len) - (d) : HL_NC - s;                              \
        body;                                                                               \
        d = (d) + k >= (len) ? 0u : (d) + k;                                                \
    }

static inline void hall_send(const int32_t *rev_in)
{
    uint32_t i;
    int32_t xp = hl.x, hp = hl.hp, he = hl.he, hp2 = hl.hp2, he2 = hl.he2;
    for (i = 0; i < HL_NC; i++) {
        int32_t x = (xp + 2 * rev_in[2u * i] + rev_in[2u * i + 1u]) >> 2, v;
        xp = rev_in[2u * i + 1u];
        /* +3.1 dB extra internal FDN headroom prevents 16-bit comb saturation on Organo Pleno */
        x = mulq15(clamp(x, -262143, 262143), 1800);
        /* 2nd-order ~215 Hz HPF at 22.05 kHz keeps Pedale sub-bass clean & dry (zero reverb mud!) */
        v = x - hp + he;
        he = v & 15;
        hp += v >> 4;
        x -= hp;
        v = x - hp2 + he2;
        he2 = v & 15;
        hp2 += v >> 4;
        hl.bx[i] = x - hp2;
    }
    hl.x = xp; hl.hp = hp; hl.he = he; hl.hp2 = hp2; hl.he2 = he2;
}

#define HL_LFO ((uint32_t)(0.17 * CTL / FS * 4294967296.0))
static __attribute__((noinline)) void rev_hall(const int32_t *rev_in, int32_t *out, uint32_t n)
{
    int16_t *b = rev_comb, *a = rev_ap;
    uint32_t i, k, s, m, d;
    int32_t kd = HL_KD(hl.mode == 1u ? 30 + RDAMP * 97 / 127 : RDAMP);
    uint32_t nap = hl.mode == 1u ? HL_NAPX : HL_NAP;
    int32_t mp = hl.m, sp = hl.s;
    (void)n;
    if (hl.sz != song.g[G_RSIZE] + 1 + (int32_t)hl.mode * 256)
        hall_gains(song.g[G_RSIZE], hl.mode);
    hall_send(rev_in);
    for (k = 0; k < nap; k++) {
        int16_t *q = k < HL_NAP ? a : rev_apx + (k == 2u ? 0u : HL_AP[2]);
        d = hl.d[k];
        HL_RUNS(d, HL_AP[k], m, s, hall_ap(q + d, HL_APG[k], hl.bx + s, m));
        hl.d[k] = (uint16_t)d;
        if (k < HL_NAP)
            a += HL_AP[k];
    }
    hl.ph += HL_LFO;
    for (k = 0; k < HL_NL; k++) {
        int32_t g = hl.g[k], f = 0, lo;
        if ((HL_LPM >> k) & 1u)
            d = hl.i[k];
        else {
            uint32_t r = (uint32_t)(((HL_MOD + 2) << 8) +
                                    ((osc_sine(hl.ph * (1u + (k & 1u)) + k * 0x2C000000u) * HL_MOD) >> 7));
            f = (int32_t)(r & 255u);
            d = hl.i[k] + (r >> 8);
            d = d >= HL_LEN[k] ? d - HL_LEN[k] : d;
        }
        s = d + HL_LEN[k] / 2u;
        s = s >= HL_LEN[k] ? s - HL_LEN[k] : s;
        lo = (b[d] < 0 ? -b[d] : b[d]) + (b[s] < 0 ? -b[s] : b[s]) < HL_LOUD;
        if ((HL_LPM >> k) & 1u) {
            HL_RUNS(d, HL_LEN[k], m, s, hall_end_lp(b + d, hl.y[k] + s, m, g, lo, &hl.lp[k], &hl.le[k], kd));
        } else {
            HL_RUNS(d, HL_LEN[k], m, s, hall_end(b + d, f, hl.y[k] + s, m, g, lo));
        }
        b += HL_LEN[k] + 1u;
    }
    for (i = 0; i < HL_NC; i++) {
        int32_t y0 = hl.y[0][i], y1 = hl.y[1][i], y2 = hl.y[2][i], y3 = hl.y[3][i];
        int32_t y4 = hl.y[4][i], y5 = hl.y[5][i], y6 = hl.y[6][i], y7 = hl.y[7][i], x = hl.bx[i];
        int32_t t, p0, p1, p2, p3, p4, p5, p6;
        hl.l[i] = y0 + y3 + y4 - y7;
        hl.r[i] = y1 + y2 + y5 + y6;
        t = y1 + y2 + y3 + y4 + y5 + y6 + y7;
        p0 = y2 + y3 + y5, p1 = y3 + y4 + y6, p2 = y4 + y5 + y7, p3 = y5 + y6 + y1;
        p4 = y6 + y7 + y2, p5 = y7 + y1 + y3, p6 = y1 + y2 + y4;
        y0 += t;
        hl.y[0][i] = (int16_t)clamp(t + x, -32768, 32767);
        hl.y[1][i] = (int16_t)clamp(2 * p0 + y1 - y0 + x, -32768, 32767);
        hl.y[2][i] = (int16_t)clamp(2 * p1 + y2 - y0 + x, -32768, 32767);
        hl.y[3][i] = (int16_t)clamp(2 * p2 + y3 - y0 + x, -32768, 32767);
        hl.y[4][i] = (int16_t)clamp(2 * p3 + y4 - y0 + x, -32768, 32767);
        hl.y[5][i] = (int16_t)clamp(2 * p4 + y5 - y0 + x, -32768, 32767);
        hl.y[6][i] = (int16_t)clamp(2 * p5 + y6 - y0 + x, -32768, 32767);
        hl.y[7][i] = (int16_t)clamp(2 * p6 + y7 - y0 - x, -32768, 32767);
    }
    b = rev_comb;
    for (k = 0; k < HL_NL; k++) {
        d = hl.i[k];
        HL_RUNS(d, HL_LEN[k], m, s, for (i = 0; i < m; i++) b[d + i] = hl.y[k][s + i]; if (!d) b[HL_LEN[k]] = b[0]);
        hl.i[k] = (uint16_t)d;
        b += HL_LEN[k] + 1u;
    }
    for (i = 0; i < HL_NC; i++) {
        int32_t mm = (hl.l[i] + hl.r[i]) * HL_OUT, ss = (hl.l[i] - hl.r[i]) * HL_OUT;
        out[2u * i] += (mp + mm) >> 1;
        out[2u * i + 1u] += mm;
        rev_side[2u * i] = (sp + ss) >> 1;
        rev_side[2u * i + 1u] = ss;
        mp = mm;
        sp = ss;
    }
    hl.m = mp, hl.s = sp;
    hl.side = 1;
}

static void rev_clear(void)
{
    uint32_t i;
    for (i = 0; i < HL_COMB_LEN; i++) rev_comb[i] = 0;
    for (i = 0; i < HL_AP_LEN; i++)   rev_ap[i] = 0;
    for (i = 0; i < HL_APX_LEN; i++)  rev_apx[i] = 0;
    for (i = 0; i < HL_NL; i++)       hl.lp[i] = hl.le[i] = 0;
    for (i = 0; i < HL_NAPX; i++)     hl.d[i] = 0;
    hl.x = hl.m = hl.s = hl.hp = hl.he = hl.hp2 = hl.he2 = 0;
}

static int32_t part_buf[CTL];

static int32_t fx_any(const int32_t *x, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        if (x[i]) return 1;
    return 0;
}

static void fx_buses(const int32_t *rev_in, int32_t *wet, uint32_t n)
{
    uint32_t i, sr = 0, k;
    uint8_t rt;
    for (i = 0; i < n; i++)
        wet[i] = 0;
    for (k = 0; k < NTRK; k++)
        sr |= (uint32_t)(trk[k].p[P_REV] > 0);
    if (!(sr || fx_any(rev_in, n))) {
        if (hl.rev_on) {
            rev_clear();
            hl.rev_on = 0;
        }
        hl.side = 0;
        return;
    }
    hl.rev_on = 1;
    hl.side = 0;
    /* 0 = HALL (Giubiasco nave), 1 = CLOUD (large cathedral) */
    rt = (song.g[G_RTYPE] & 1) ? 1u : 0u;
    if (rt != hl.rtype) {
        int32_t *t = part_buf, g = 65536, d = 65536 / (int32_t)n;
        for (i = 0; i < n; i++) t[i] = 0;
        hl.mode = hl.rtype;
        rev_hall(rev_in, t, n);
        for (i = 0; i < n; i++, g -= d) {
            wet[i] += mulq16(t[i], (uint32_t)g);
            rev_side[i] = mulq16(rev_side[i], (uint32_t)g);
        }
        rev_clear();
        hl.rtype = rt;
    } else {
        hl.mode = rt;
        rev_hall(rev_in, wet, n);
    }
}

static __attribute__((noinline)) void rev_side_mix(int32_t *l, int32_t *r, uint32_t n)
{
    uint32_t i;
    if (!hl.side)
        return;
    for (i = 0; i < n; i++) {
        l[i] += rev_side[i];
        r[i] -= rev_side[i];
    }
}

/* ------------------------------------------- Mixer & 3-Band Stereo EQ --- */
static int32_t send_r[CTL], wet[CTL], mix_l[CTL], mix_r[CTL];

static void mix_part(track_t *t, uint32_t n)
{
    int32_t *b = part_buf;
    uint32_t i;
    if (!track_render(t, b, n))
        return;
    {
        int32_t lvl = LEVEL_Q12[t->p[P_LEVEL] & 127], pan = t->p[P_PAN];
        int32_t gl = 4096 - (pan > 0 ? pan * 64 : 0), gr = 4096 + (pan < 0 ? pan * 64 : 0);
        int32_t r = t->p[P_REV] * 258, pk = t->peak;
        int32_t xmax = 0x7FFFFFFF / (r | 1);
        for (i = 0; i < n; i++) {
            int32_t x = ((b[i] >> 2) * lvl) >> 10, a = x < 0 ? -x : x;
            int32_t sd = org_stereo_valid ? (((org_stereo_side[i] >> 2) * lvl) >> 10) : 0;
            int32_t xs = clamp(x, -xmax, xmax);
            if (a > pk) pk = a;
            if (r) send_r[i] += mulq15(xs, r);
            mix_l[i] += ((x + sd) * gl) >> 12;
            mix_r[i] += ((x - sd) * gr) >> 12;
        }
        t->peak = pk;
    }
}

static void events_block(uint32_t n);
#include "eng_eq.c"
static eq_t eq_st;
static volatile uint8_t eq_on;
static uint8_t fxo_seen = 0xFF;

#define CPU_POP_BLOCKS 689u
static void fx_cpu_pop(void) { cpu_pop = CPU_POP_BLOCKS; }
static void fx_cpu_high(void) { org_shed_req = 1; }

static void fx_organ_apply(void)
{
    if (org_pgen == fxo_seen)
        return;
    fxo_seen = org_pgen;
    eq_set(&eq_st, org_patch[OP_EQ_LOW], org_patch[OP_EQ_MID], org_patch[OP_EQ_FREQ], org_patch[OP_EQ_HIGH]);
    eq_on = org_patch[OP_EQ_LOW] != 0u || org_patch[OP_EQ_MID] != 0u || org_patch[OP_EQ_HIGH] != 0u;
}

#define FX_FADE 1170
#define EQ_IDLE_BLOCKS 1500u
static int32_t eq_w;
static uint32_t eq_idle;

static inline int32_t fx_lerp(int32_t a, int32_t b, int32_t w)
{
    return a + ((((b - a) >> 2) * (w >> 3)) >> 10);
}

static void fx_eq_apply(int32_t *l, int32_t *r, uint32_t n)
{
    int32_t el[CTL], er[CTL], pk = 0;
    uint32_t i;
    if (eq_on && !eq_w)
        eq_clear(&eq_st);
    eq_w += eq_on ? FX_FADE : -FX_FADE;
    eq_w = eq_w < 0 ? 0 : eq_w > 32768 ? 32768 : eq_w;
    for (i = 0; i < n; i++) {
        int32_t m = (l[i] < 0 ? -l[i] : l[i]) + (r[i] < 0 ? -r[i] : r[i]);
        pk = m > pk ? m : pk;
        el[i] = l[i];
        er[i] = r[i];
    }
    eq_block(&eq_st, el, er, n);
    if (eq_w == 32768) {
        for (i = 0; i < n; i++) {
            l[i] = el[i];
            r[i] = er[i];
        }
    } else {
        for (i = 0; i < n; i++) {
            l[i] = fx_lerp(l[i], el[i], eq_w);
            r[i] = fx_lerp(r[i], er[i], eq_w);
        }
    }
    if (pk >= 8)
        eq_idle = 0;
    else if (eq_idle < EQ_IDLE_BLOCKS + 1u && ++eq_idle == EQ_IDLE_BLOCKS)
        eq_clear(&eq_st);
}

static void mix_block(int32_t *out, uint32_t n)
{
    uint32_t i;
    int32_t mg = ((fx_usb_fixed ? MASTER_FULL : (int32_t)song.master_q12) * ORG_TO_MASTER + 2048) >> 12;
    int32_t eq_a[CTL], eq_b[CTL];
    fx_organ_apply();
    if (cpu_pop)
        cpu_pop--;
    for (i = 0; i < n; i++)
        send_r[i] = mix_l[i] = mix_r[i] = 0;
    events_block(n);
    for (i = 0; i < NPART; i++)
        mix_part(&trk[i], n);
    for (i = 0; i < NPART; i++)
        track_lfo_end(&trk[i]);
    fx_buses(send_r, wet, n);
    if (hl.side)
        rev_side_mix(mix_l, mix_r, n);
    for (i = 0; i < n; i++) {
        eq_a[i] = (((mix_l[i] + wet[i]) >> 2) * mg) >> 10;
        eq_b[i] = (((mix_r[i] + wet[i]) >> 2) * mg) >> 10;
    }
    if (eq_on || eq_w)
        fx_eq_apply(eq_a, eq_b, n);
    for (i = 0; i < n; i++) {
        int32_t l = eq_a[i], r = eq_b[i];
        master_out(&l, &r);
        out[2u * i] = l;
        out[2u * i + 1u] = r;
    }
}
