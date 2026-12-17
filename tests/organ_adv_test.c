/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Guilherme Ruppert (OrganVave) */
/* ADVANCED EDIT (eng_organ.c, the tables built in the main loop: org_env_build, org_adv_poll) on the host, against setBfree's
 * own tonegen.c (tests/organ_adv_ref.txt: tools/gen_organ_adv_ref.py).
 * 1. the defaults: the builders given a patch of zeros give the flash envelopes (within 2 LSB).
 * 2. setBfree's click settings: the eight attack / release envelopes (within 3 LSB of Q14).
 * 3. in the engine: the reserved bytes (28, 84) are not read.
 * 4. the tuning, the percussion and the scanner follow their bytes.
 * 5. the crosstalk settings (bytes 64..69, 0.16.0): the table waits while a key is held or queued, then follows them, and it is
 *    the table a fresh start builds from the same bytes. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "felucca_tables.h"
#define NVOICE 1
#define NPART 1
static inline int32_t clamp_(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
#include "../firmware/engines/src/felucca_engine.h"
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
enum { P_E0, P_E1, P_E2, P_E3 };
struct track { int dummy; };
#include "../firmware/engines/src/dsp.c"
static void fm1_irq_off(void) {}
static void fm1_irq_on(void) {}
#include "../firmware/src/eng_organ.c"

static int bad;
static void check(const char *what, int ok)
{
    printf("organ adv: %-110s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}

static void patch_zero(void)
{
    memset(org_patch, 0, sizeof org_patch);
    org_pgen++;
}

/* 1. the defaults */
static void defaults(void)
{
    uint8_t z[ORG_PSIZE];
    uint32_t b, i, bad_a = 0, bad_r = 0, worst = 0;
    memset(z, 0, sizeof z);
    org_env_build(z);
    for (b = 0; b < 8u; b++)
        for (i = 0; i < 128u; i++) {
            int da = abs((int)org_atk_ram[b][i] - (int)ORG_ATK[b][i]), dr = abs((int)org_rel_ram[b][i] - (int)ORG_REL[b][i]);
            bad_a += da > 2;
            bad_r += dr > 2;
            worst = (uint32_t)(da > (int)worst ? da : dr > (int)worst ? dr : (int)worst);
        }
    printf("organ adv: default envelopes: worst %u LSB\n", worst);
    check("the default attack envelopes (setBfree's rand() stream, click, 50 %, 16..80 samples) are the flash ones within 2 LSB", bad_a == 0);
    check("the default release envelopes (CLICK, 0.9.5) are the flash ones", bad_r == 0);
}

/* 2. setBfree's settings */
static int near_(int64_t a, int64_t b, int64_t tol_abs, double tol_rel)
{
    int64_t d = a > b ? a - b : b - a;
    int64_t m = b < 0 ? -b : b;
    return d <= tol_abs || (double)d <= tol_rel * (double)m;
}
static void reference(void)
{
    FILE *f = fopen("tests/organ_adv_ref.txt", "r");
    char line[8192], name[64] = "";
    uint8_t p[ORG_PSIZE];
    static int64_t rk[96][4];
    static uint8_t rkset[96];
    static int renv[2][8][128];
    int in_set = 0, ncmp = 0;
    if (!f) {
        check("tests/organ_adv_ref.txt is there", 0);
        return;
    }
    memset(p, 0, sizeof p);
    for (;;) {
        char *s = fgets(line, sizeof line, f);
        int last = !s || !strncmp(line, "set ", 4);
        if (last && in_set) {   /* compare the set that was read */
            uint32_t b, i, ebad = 0, nbad = 0, worst = 0;
            {
                ncmp++;
                org_env_build(p);
                for (b = 0; b < 8u; b++)
                    for (i = 0; i < 128u; i++) {
                        int da = abs((int)org_atk_ram[b][i] - renv[0][b][i]), dr = abs((int)org_rel_ram[b][i] - renv[1][b][i]);
                        ebad += da > 3;
                        ebad += dr > 3;
                        worst = (uint32_t)(da > (int)worst ? da : dr > (int)worst ? dr : (int)worst);
                        nbad++;
                    }
                {
                    char w[160];
                    snprintf(w, sizeof w, "%s: the eight attack and release envelopes are setBfree's within 3 LSB (worst %u)", name, worst);
                    check(w, ebad == 0 && nbad == 1024u);
                }
            }
            in_set = 0;
        }
        if (!s)
            break;
        if (!strncmp(line, "set ", 4)) {
            char *q = line + 4;
            int n = 0, v;
            uint32_t i;
            sscanf(q, "%63s%n", name, &n);
            q += n;
            memset(p, 0, sizeof p);
            for (i = 58; i < 70u; i++) {
                if (sscanf(q, "%d%n", &v, &n) != 1)
                    break;
                p[i] = (uint8_t)v;
                q += n;
            }
            memset(rk, 0, sizeof rk);
            memset(rkset, 0, sizeof rkset);
            memset(renv, 0, sizeof renv);
            in_set = 1;
        } else if (!strncmp(line, "key ", 4)) {
            int k;
            long long a, b, c, d;
            if (sscanf(line + 4, "%d %lld %lld %lld %lld", &k, &a, &b, &c, &d) == 5) {
                rk[k][0] = a; rk[k][1] = b; rk[k][2] = c; rk[k][3] = d;
                rkset[k] = 1;
            }
        } else if (!strncmp(line, "attack ", 7) || !strncmp(line, "release ", 8)) {
            int isr = line[0] == 'r', b, n = 0, i = 0, v;
            char *q = line + (isr ? 8 : 7);
            sscanf(q, "%d%n", &b, &n);
            q += n;
            while (i < 128 && sscanf(q, "%d%n", &v, &n) == 1) {
                renv[isr][b][i++] = (v + (v < 0 ? -1 : 1)) / 2;      /* the reference is Q15; the firmware's envelopes are Q14 (0.9.5) */
                q += n;
            }
        }
    }
    fclose(f);
    printf("organ adv: the reference's click sets compared: %d\n", ncmp);
    check("the reference's click sets (no crosstalk) are compared", ncmp >= 1);
}

/* 4. the engine */
static void org_rst(void)
{
    org_init();
    patch_zero();
    org_pgen_seen = 0xFF;
}
static void render(uint32_t blocks)
{
    int32_t b[CTL];
    while (blocks--) {
        memset(b, 0, sizeof b);
        org_render(b, CTL);
    }
}
static int quiet(void)
{
    uint32_t w, d, z = 1;
    for (w = 1; w < ORG_NWHEEL; w++) {
        if (org.w[w].refc)
            z = 0;
        for (d = 0; d < ORG_NBUS; d++)
            if (org.w[w].lvl[d])
                z = 0;
    }
    return z && org.nacl == 0 && org.ndown == 0;
}
/* a chord of three keys on the upper manual, the reserved bytes set to fill (28, 84: retired in 0.18.3) */
static void chord(int32_t *out, uint8_t fill)
{
    uint32_t i, k;
    static const uint8_t CH[3] = {24, 28, 31};
    org_rst();
    for (i = 0; i < ORG_PSIZE; i++)
        org_patch[i] = 0;
    org_patch[OP_UB + 2] = 8;
    org_patch[OP_UB + 3] = 8;
    org_patch[28] = fill;
    org_patch[84] = fill;
    org_pgen++;
    org_block(0);
    org_adv_poll();
    for (k = 0; k < 3u; k++)
        org_key(CH[k], 1);
    for (i = 0; i < 40u; i++) {
        memset(out + i * CTL, 0, CTL * sizeof(int32_t));
        org_render(out + i * CTL, CTL);
    }
}
static void engine(void)
{
    static int32_t ea[40 * CTL], eb[40 * CTL];
    chord(ea, 0);
    chord(eb, 127);
    check("the reserved bytes (28, 85) are not read: a chord with them at 127 is the same as with zeros",
          memcmp(ea, eb, sizeof ea) == 0);
    check("  .. and the chord sounds", !quiet() && org.ndown == 3u);
    org_key(24, 0);
    org_key(28, 0);
    org_key(31, 0);
    render(8);
    check("  .. and every key leaves nothing behind", quiet());
}

/* 5. the tuning, the percussion, the scanner */
static double freq_of(uint32_t key)           /* the sounding wheel's frequency, from the render (zero crossings of one key, no crosstalk) */
{
    static int32_t y[CTL * 700];
    uint32_t i, n = 0, z = 0;
    int32_t b[CTL];
    int last = 0;
    org_all_off();
    render(16);
    for (i = 0; i < 9u; i++)
        org.bars[i] = i == 2u ? 8u : 0u;
    org_key(key, 1);
    render(16);
    for (i = 0; i < 700u; i++) {
        memset(b, 0, sizeof b);
        org_render(b, CTL);
        memcpy(y + i * CTL, b, sizeof b);
    }
    for (i = 1; i < CTL * 700u; i++)
        if (y[i - 1] < 0 && y[i] >= 0) {
            if (!z)
                z = i;
            last = (int)i;
            n++;
        }
    org_key(key, 0);
    return n > 2 ? 44100.0 * (double)(n - 1) / (double)(last - (int)z) : 0.0;
}
static void params(void)
{
    double f0, f1;
    org_rst();
    org_block(0);
    f0 = freq_of(33);                        /* A4 on the upper manual's 8' */
    /* 0.9.7: the tuning is fixed (A 440, the 60 Hz gear): the patch's TUNING and TEMPERAMENT bytes are kept but not read */
    org_patch[OP_TUNING] = (uint8_t)org_bi(OP_TUNING, 64 + 20);             /* +10 Hz: 450 Hz, if it were read */
    org_patch[OP_TEMP] = 2;                                                /* equal, if it were read */
    org_pgen++;
    org_adv_poll();
    org_block(0);
    f1 = freq_of(33);
    printf("organ adv: A4 %.3f Hz at the stored tuning, %.3f at 440\n", f1, f0);
    check("TUNING and TEMPERAMENT are fixed: the stored bytes are not read (A4 stays at 440, the 60 Hz gear)", fabs(f1 / f0 - 1.0) < 0.001 && memcmp(org.wtab, ORG_WINC, sizeof ORG_WINC) == 0 && org.temp == 0);
    org_patch[OP_TUNING] = 0;
    org_patch[OP_TEMP] = 0;
    org_pgen++;
    org_adv_poll();
    org_rst();
    org_patch[OP_PC_FAST] = (uint8_t)org_bi(OP_PC_FAST, 4);                 /* 0.5 s */
    org_patch[OP_PC_NORM] = (uint8_t)org_bi(OP_PC_NORM, 6);                 /* -6 dB */
    org_patch[OP_PC_GAIN] = (uint8_t)org_bi(OP_PC_GAIN, 44);                /* 22.0 */
    org_patch[OP_PC_BUSA] = 7;                                              /* retired (0.18.7): a byte that is not read */
    org_patch[OP_PC_TRIG] = (uint8_t)org_bi(OP_PC_TRIG, 0);                 /* none */
    org_patch[OP_SC_HZ] = (uint8_t)org_bi(OP_SC_HZ, 13 + 4 * 4);            /* 11.25 Hz */
    org_patch[OP_SC_V2] = (uint8_t)org_bi(OP_SC_V2, 2);                     /* 1.0 */
    org_pgen++;
    org_block(0);
    check("PERC FAST 0.5 s: the decay per block is 60 dB in 0.5 s", org.pdec_fast == (uint16_t)lround(65536 * pow(10.0, -96.0 / (44100.0 * 0.5))));
    check("PERC NORMAL -6 dB and GAIN 22: the envelope starts at 22 x 0.501", fabs((double)org.pe_norm / 16777216.0 - 22.0 * pow(10.0, -0.3)) < 0.01);
    check("PERC SOFT at its default keeps setBfree's start (5.5132) only with the default gain", org.pe_soft != ORG_PERC_SOFT);
    check("PERC BUS A and B retired: the buses stay 3 and 4 whatever the bytes say, TRIG none", org.pbusa == 3u && org.pbusb == 4u && org.ptrig == -1);
    check("SCANNER 11.25 Hz and VIB2 depth 1.0", fabs((double)org.vinc / (double)ORG_VIB_INC - 11.25 / 7.25) < 1e-5 && org.vamp2[1] == 2u);
    org_rst();
    org_block(0);
    check("a patch of zeros: setBfree's defaults (perc 11.0 / 5.5132, 1 s / 4 s, buses 3 / 4, mutes 1', scanner 7.25 Hz, depths 3 / 6 / 9)",
          org.pe_norm == ORG_PERC_NORM && org.pe_soft == ORG_PERC_SOFT && org.pdec_fast == ORG_PERC_FAST && org.pdec_slow == ORG_PERC_SLOW &&
          org.pbusa == 3u && org.pbusb == 4u && org.ptrig == 8 && org.vinc == ORG_VIB_INC && org.vamp2[0] == 6u && org.vamp2[1] == 12u &&
          org.vamp2[2] == 18u);
    /* the bytes' ranges */
    {
        uint32_t i, ok = 1;
        uint8_t v[ORG_PSIZE];
        memset(v, 127, sizeof v);
        org_sanitize(v);
        for (i = 0; i < ORG_NADV; i++) {
            const org_adv_t *a = &ORG_ADV[i];
            ok &= v[a->op] == a->n - 1u && org_bi(a->op, org_ci(a->op, 5u % a->n)) == 5u % a->n && org_ci(a->op, 0) == a->d;
        }
        for (i = OP_ROT_DDEC + 1; i < ORG_PSIZE; i++)        /* (0.13.0: 93 is the mic distance, 0..1; 94 and 95 the decelerations, 0..8; no byte left over) */
            ok &= v[i] == 0;
        ok &= v[OP_DRV_TREB] == 10 && v[OP_DRV_MID] == 10 && v[OP_DRV_BASS] == 10 && v[OP_DRV_TONE] == 0 && v[OP_ROT_MICD] == 1 && v[OP_ROT_HDEC] == 8 && v[OP_ROT_DDEC] == 8;
        check("every ADVANCED EDIT byte: its range is N - 1, byte 0 is the default index, the coding round-trips; the bytes after the record are 0", ok);
    }
}

/* 5. the crosstalk settings (bytes 64..69): the table waits while a key is held or queued (a key keeps the table it went down
 * with), then follows them; the result is the table a fresh start builds from the same bytes, and zero bytes give setBfree's */
static uint32_t xt_a[ORG_XT_CAP], xt_b[ORG_XT_CAP];
/* whole fragments (128 samples): the key messages are applied at the start of each */
static void xt_run(int32_t *rb)
{
    uint32_t i;
    for (i = 0; i < 128u / CTL; i++)
        org_render(rb, CTL);
}
/* 0.18.3: LEAKAGE (byte 85) sets the compartment, the wiring and the terminal strip; the comparisons with setBfree build
 * setBfree's own table (-40 dB at all three, which no LEAKAGE index gives: -60 + (v - 1) * 40 / 99 dB) */
static const org_xtp_t SBF = {0.01f, 0.0f, 0.01f, 0.01f, 0.0000158f, 0.0f};
static void setbfree_build(void)
{
    (void)org_xt_build(&SBF);
}
static void pin_adv(void)
{
    patch_zero();
    org_pgen++;
}
static void xtalk(void)
{
    static int32_t rb[CTL];
    static const uint32_t TOPS[1] = {OP_XT_LEAK};
    uint32_t n, nb, i, k;
    char what[96];
    /* setBfree's table: the builder with setBfree's values gives its 10687 contributions, none dropped */
    org_init();
    setbfree_build();
    n = org_xt_off[96];
    check("setBfree's own table: 10687 contributions, none dropped", n == 10687u && org_xt_over == 0);
    memcpy(xt_a, org_xt_tab, n * sizeof(uint32_t));
    /* the default (zero bytes): LEAKAGE 26, about -50 dB at the compartment, the wiring and the strip */
    org_init();
    pin_adv();
    org_block(0);
    org_adv_poll();
    nb = org_xt_off[96];
    check("the default (LEAKAGE 26) builds its own table, none dropped", nb != 10687u && org_xt_over == 0);
    memcpy(xt_b, org_xt_tab, nb * sizeof(uint32_t));
    /* a setting waits while a key is held: LEAKAGE 1 (-60 dB) queued; the table follows when no key is held or queued */
    org_key(24, 1);
    xt_run(rb);
    org_patch[OP_XT_LEAK] = (uint8_t)org_bi(OP_XT_LEAK, 1u);
    org_pgen++;
    org_block(0);
    org_adv_poll();
    check("a crosstalk setting waits while a key is held: the table is still the default's",
          org_xt_off[96] == nb && memcmp(xt_b, org_xt_tab, nb * sizeof(uint32_t)) == 0);
    org_key(24, 0);
    xt_run(rb);
    org_adv_poll();
    k = org_xt_off[96];
    check("the table follows LEAKAGE 1 once no key is held or queued",
          org_xt_over == 0 && k != nb && org.ndown == 0 && org.nq == 0);
    memcpy(xt_a, org_xt_tab, k * sizeof(uint32_t));
    org_init();
    org_patch[OP_XT_LEAK] = (uint8_t)org_bi(OP_XT_LEAK, 1u);
    org_pgen++;
    org_block(0);
    org_adv_poll();
    check("  .. and it is the table a fresh start builds from the same byte",
          org_xt_off[96] == k && memcmp(xt_a, org_xt_tab, k * sizeof(uint32_t)) == 0);
    for (i = 0; i < 1u; i++)
        check("  .. ADVANCED: the setting's byte is in range", org_patch[TOPS[i]] <= org_pmax(TOPS[i]));
    /* the LEAKAGE levels: the table gets bigger as the level rises; the worst case (LEAKAGE 100, transformer on, floor off)
     * must fit ORG_XT_CAP, or entries are dropped (org_xt_over) */
    {
        static const uint32_t LV[3] = {1u, 26u, 100u};
        for (k = 0; k < 3u; k++) {
            pin_adv();
            org_patch[OP_XT_LEAK] = (uint8_t)org_bi(OP_XT_LEAK, LV[k]);
            org_pgen++;
            org_block(0);
            org_adv_poll();
            snprintf(what, sizeof what, "  .. LEAKAGE %u: %u contributions, none dropped", (unsigned)LV[k], (unsigned)org_xt_off[96]);
            check(what, org_xt_over == 0);
        }
        pin_adv();
        org_patch[OP_XT_LEAK] = (uint8_t)org_bi(OP_XT_LEAK, 100u);
        org_pgen++;
        org_block(0);
        org_adv_poll();
        snprintf(what, sizeof what, "  .. the worst case (LEAKAGE 100): %u of %u, none dropped",
                 (unsigned)org_xt_off[96], (unsigned)ORG_XT_CAP);
        check(what, org_xt_over == 0 && org_xt_off[96] <= ORG_XT_CAP);
    }
    /* LEAKAGE 0: the crosstalk off, each terminal keeps its own level: fewer entries, none dropped */
    pin_adv();
    org_patch[OP_XT_LEAK] = (uint8_t)org_bi(OP_XT_LEAK, 0u);
    org_pgen++;
    org_block(0);
    org_adv_poll();
    check("LEAKAGE 0 (crosstalk off): the table is smaller and none is dropped",
          org_xt_off[96] > 0 && org_xt_off[96] < nb && org_xt_over == 0);
    pin_adv();
    org_block(0);
    org_adv_poll();
    check("  .. and back to the default table", org_xt_off[96] == nb && memcmp(xt_b, org_xt_tab, nb * sizeof(uint32_t)) == 0);
}

/* 0.18.5: the CLICK at 0 % is no click. A key's onset and its release are steps as big as the wave's own, not bigger: the
 * biggest sample-to-sample step at the onset (and after the key off) stays within 2 % of the steady wave's step */
static uint32_t click_step(uint32_t a, uint32_t b, const int32_t *x)
{
    uint32_t i, mx = 0;
    for (i = a; i + 1 < b; i++) {
        int32_t d = x[i + 1] - x[i];
        uint32_t u = (uint32_t)(d < 0 ? -d : d);
        if (u > mx)
            mx = u;
    }
    return mx;
}
static void click_render(uint32_t atk_idx, uint32_t rel_idx, uint32_t *steady, uint32_t *onset, uint32_t *rel)
{
    static int32_t buf[12288];
    static int32_t rb[CTL];
    uint32_t i;
    (void)rb;
    org_init();
    patch_zero();
    org_patch[OP_UB + 2] = 8;                                   /* the upper 8 foot at full */
    org_patch[OP_ATK_LEVEL] = (uint8_t)org_bi(OP_ATK_LEVEL, atk_idx);
    org_patch[OP_REL_LEVEL] = (uint8_t)org_bi(OP_REL_LEVEL, rel_idx);
    org_pgen++;
    org_block(0);
    org_adv_poll();
    org_key(24, 1);
    for (i = 0; i < 8192u; i += CTL)
        org_render(buf + i, CTL);
    org_key(24, 0);
    for (i = 8192u; i < 12288u; i += CTL)
        org_render(buf + i, CTL);
    *steady = click_step(4096u, 4352u, buf);
    *onset = click_step(0u, 256u, buf);
    *rel = click_step(8192u, 8448u, buf);
}
static void click_zero(void)
{
    uint32_t steady, onset, rel, steady20, onset20, rel20;
    click_render(0u, 0u, &steady, &onset, &rel);
    click_render(20u, 20u, &steady20, &onset20, &rel20);
    check("the CLICK at 0 %: the onset makes no step bigger than the steady wave's (2 %)", onset <= steady + steady / 50u + 1u);
    check("  .. and the release makes none either", rel <= steady + steady / 50u + 1u);
    check("  .. while the default CLICK (20 %) makes a step several times the wave's (the designed click)", onset20 > 3u * steady20);
}

int main(void)
{
    org_init();
    defaults();
    reference();
    engine();
    xtalk();
    click_zero();
    params();
    printf(bad ? "organ adv: %d FAILED\n" : "organ adv: all ok\n", bad);
    return bad != 0;
}
