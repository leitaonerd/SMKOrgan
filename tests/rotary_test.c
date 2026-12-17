/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Guilherme Ruppert (OrganVave) */
/* The rotary CLASSIC (src/eng_rotary.c) on the host, against numbers measured on setBfree's own whirl.c
 * (tools/setbfree_ref/whirl_render; DEVELOPING.md).
 * 1. sidebands: 440 Hz at 0.5, horn 400 rpm, drum stopped, last second of 4 s: the carrier's sidebands at -/+ 6.67 Hz and
 *    -13.33 Hz are setBfree's -16.26 / -26.82 / -30.48 dB (Hann window; within 0.5 dB, measured within 0.05).
 *    The same with the mic angle at 90 degrees (right channel: -5.85 / -13.09 / -15.12 dB).
 * 2. stopped rotors: no sidebands (rounding noise only), and the same render twice is identical.
 * 3. the speed ramp: reaches its target exactly (no stall short of it, 400 rpm horn, 340 rpm drum) and holds.
 * 4. bounds: a loud chord and full-scale sines at the filters' resonances never overflow (the output stays within 8x full scale, the rms in setBfree's range) with both rotors turning; silence in, silence out.
 * 5. the mics at 18 cm (CLOSE, 0.13): the sidebands are setBfree's at whirl.mic.distance 18 (WHIRL_MIC_DIST=18),
 *    and the sound differs from 42 cm. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../firmware/src/eng_rotary.c"

static int bad;
static void check(const char *what, int ok)
{
    printf("rotary: %-100s %s\n", what, ok ? "ok" : "FAIL");
    bad += !ok;
}
static uint32_t mic_deg = 180;                       /* render(): the horn mic angle */
static uint32_t mic_close = 0;                       /* render(): the mics' distance, 1 CLOSE (18 cm) */
static uint32_t turn(double rpm) { return (uint32_t)(rpm / 60.0 / 44100.0 * 4294967296.0 + 0.5); }

/* renders n samples of in[] (float, 1.0 = full scale) into L, R (float) */
static void render(const float *in, float *L, float *R, size_t n, double hrpm, double drpm)
{
    rot_t *r = calloc(1, sizeof *r);
    int32_t x[ROT_CTL], l[ROT_CTL], rr[ROT_CTL];
    size_t i, j;
    rot_init(r); r->k_ha = rot_k(161000u); r->k_hd = rot_k(321000u);   /* (setBfree's horn ramps: the reference's; the firmware's defaults are slower since 0.9.3) */
    rot_mic(r, mic_deg);
    rot_mic_dist(r, mic_close);
    rot_target(r, turn(hrpm), turn(drpm));
    for (i = 0; i < n; i += ROT_CTL) {
        size_t k = n - i < ROT_CTL ? n - i : ROT_CTL;
        for (j = 0; j < k; j++) x[j] = (int32_t)lrintf(in[i + j] * 32768.0f);
        rot_block(r, x, l, rr, (uint32_t)k);
        for (j = 0; j < k; j++) { L[i + j] = l[j] / 32768.0f; R[i + j] = rr[j] / 32768.0f; }
    }
    free(r);
}
static double amp(const float *y, size_t n, double f)
{
    double re = 0, im = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        double a = 2 * M_PI * f * i / 44100.0, w = 0.5 - 0.5 * cos(2 * M_PI * i / n);
        re += w * y[i] * cos(a);
        im -= w * y[i] * sin(a);
    }
    return 2 * sqrt(re * re + im * im) / n;
}
static double peak(const float *y, size_t n) { double m = 0; size_t i; for (i = 0; i < n; i++) if (fabs(y[i]) > m) m = fabs(y[i]); return m; }

int main(void)
{
    rot_load_tables();                          /* (main.c's boot: the tables to SRAM and the 256-angle copies) */
    enum { N = 176400 };
    static float in[N], L[N], R[N], L2[N], R2[N];
    double fr = 400.0 / 60.0, c, s1, s2, s3;
    size_t i;
    int f;

    for (i = 0; i < N; i++) in[i] = 0.5f * (float)sin(2 * M_PI * 440.0 * i / 44100.0);
    render(in, L, R, N, 400, 0);
    c = amp(L + 3 * 44100, 44100, 440.0);
    s1 = 20 * log10(amp(L + 3 * 44100, 44100, 440.0 - fr) / c);
    s2 = 20 * log10(amp(L + 3 * 44100, 44100, 440.0 + fr) / c);
    s3 = 20 * log10(amp(L + 3 * 44100, 44100, 440.0 - 2 * fr) / c);
    printf("rotary: sidebands %.2f %.2f %.2f dB\n", s1, s2, s3);
    check("sideband at 440 - 6.67 Hz is setBfree's -16.26 dB", fabs(s1 + 16.26) < 0.5);
    check("sideband at 440 + 6.67 Hz is setBfree's -26.82 dB", fabs(s2 + 26.82) < 0.5);
    check("sideband at 440 - 13.33 Hz is setBfree's -30.48 dB", fabs(s3 + 30.48) < 0.5);

    /* 5. the mics at 18 cm (CLOSE, 0.13): setBfree's whirl.mic.distance 18 (WHIRL_MIC_DIST=18 whirl_render: the
     * left -18.72 / -29.32 / -32.97 dB, the right -10.38 / -17.58 / -19.64 dB) and the tables switch, not only the sound */
    mic_close = 1;
    render(in, L, R, N, 400, 0);
    s1 = 20 * log10(amp(L + 3 * 44100, 44100, 440.0 - fr) / amp(L + 3 * 44100, 44100, 440.0));
    s2 = 20 * log10(amp(L + 3 * 44100, 44100, 440.0 + fr) / amp(L + 3 * 44100, 44100, 440.0));
    s3 = 20 * log10(amp(L + 3 * 44100, 44100, 440.0 - 2 * fr) / amp(L + 3 * 44100, 44100, 440.0));
    printf("rotary: mics at 18 cm, left sidebands %.2f %.2f %.2f dB\n", s1, s2, s3);
    check("mics at 18 cm: the left sidebands are setBfree's (-18.72 / -29.32 / -32.97 dB)",
          fabs(s1 + 18.72) < 0.5 && fabs(s2 + 29.32) < 0.5 && fabs(s3 + 32.97) < 0.5);
    s1 = 20 * log10(amp(R + 3 * 44100, 44100, 440.0 - fr) / amp(R + 3 * 44100, 44100, 440.0));
    s2 = 20 * log10(amp(R + 3 * 44100, 44100, 440.0 + fr) / amp(R + 3 * 44100, 44100, 440.0));
    s3 = 20 * log10(amp(R + 3 * 44100, 44100, 440.0 - 2 * fr) / amp(R + 3 * 44100, 44100, 440.0));
    check("mics at 18 cm: the right sidebands are setBfree's (-10.38 / -17.58 / -19.64 dB)",
          fabs(s1 + 10.38) < 0.5 && fabs(s2 + 17.58) < 0.5 && fabs(s3 + 19.64) < 0.5);
    mic_close = 0;
    render(in, L2, R2, N, 400, 0);
    check("mics at 18 cm: the sound differs from 42 cm (the tables switch)", memcmp(L, L2, sizeof L) != 0);

    mic_deg = 90;
    render(in, L, R, N, 400, 0);
    s1 = 20 * log10(amp(R + 3 * 44100, 44100, 440.0 - fr) / amp(R + 3 * 44100, 44100, 440.0));
    s2 = 20 * log10(amp(R + 3 * 44100, 44100, 440.0 + fr) / amp(R + 3 * 44100, 44100, 440.0));
    s3 = 20 * log10(amp(R + 3 * 44100, 44100, 440.0 - 2 * fr) / amp(R + 3 * 44100, 44100, 440.0));
    printf("rotary: mic 90 degrees, right channel sidebands %.2f %.2f %.2f dB\n", s1, s2, s3);
    check("mic angle 90: the right channel's sidebands are setBfree's (-5.85 / -13.09 / -15.12 dB)",
          fabs(s1 + 5.85) < 0.5 && fabs(s2 + 13.09) < 0.5 && fabs(s3 + 15.12) < 0.5);
    mic_deg = 180;

    render(in, L, R, N, 0, 0);
    render(in, L2, R2, N, 0, 0);
    s1 = 20 * log10(amp(L + 3 * 44100, 44100, 440.0 - fr) / amp(L + 3 * 44100, 44100, 440.0) + 1e-12);
    printf("rotary: stopped sideband %.1f dB\n", s1);
    check("stopped rotors: no sidebands (below -55 dB: the window's leakage; rotating: -16 dB)", s1 < -55);
    check("stopped rotors: deterministic", !memcmp(L, L2, sizeof L) && !memcmp(R, R2, sizeof R));

    {
        rot_t *r = calloc(1, sizeof *r);
        int32_t x[ROT_CTL] = {0}, l[ROT_CTL], rr[ROT_CTL];
        int k;
        rot_init(r); r->k_ha = rot_k(161000u); r->k_hd = rot_k(321000u);   /* (setBfree's horn ramps: the reference's; the firmware's defaults are slower since 0.9.3) */
        rot_target(r, turn(400), turn(340));
        for (k = 0; k < 44100 * 45 / ROT_CTL; k++) rot_block(r, x, l, rr, ROT_CTL);
        check("speed ramp: the horn reaches 400 rpm exactly", r->inc_h == turn(400) && !r->acdc_h);
        check("speed ramp: the drum reaches 340 rpm exactly", r->inc_d == turn(340) && !r->acdc_d);
        rot_target(r, 0, 0);
        for (k = 0; k < 44100 * 30 / ROT_CTL; k++) rot_block(r, x, l, rr, ROT_CTL);
        check("speed ramp: both rotors come to rest exactly", r->inc_h == 0 && r->inc_d == 0);
        free(r);
    }

    for (i = 0; i < N; i++) {
        double t = i / 44100.0;
        in[i] = (float)(0.55 * sin(2 * M_PI * 55 * t) + 0.3 * sin(2 * M_PI * 110 * t) + 0.15 * sin(2 * M_PI * 1760 * t));
    }
    render(in, L, R, N, 400, 340);
    check("a loud chord with both rotors turning stays within 4x full scale", peak(L, N) < 4 && peak(R, N) < 4);
    {
        static const int hz[4] = {263, 668, 1182, 4486};
        int ok = 1;
        for (f = 0; f < 4; f++) {
            for (i = 0; i < N; i++) in[i] = 0.99f * (float)sin(2 * M_PI * hz[f] * i / 44100.0);
            render(in, L, R, N, 400, 340);
            ok &= peak(L, N) < 8 && peak(R, N) < 8;
            /* an overflow shows as a burst: the rms stays in setBfree's range (0.25 to 1.5 for these sines) */
            {
                double e = 0;
                for (i = 0; i < N; i++) e += (double)L[i] * L[i] + (double)R[i] * R[i];
                e = sqrt(e / N);
                ok &= e > 0.15 && e < 2.5;
            }
        }
        check("full-scale sines at the filters' resonances (263, 668, 1182, 4486 Hz) never overflow", ok);
    }
    memset(in, 0, sizeof in);
    render(in, L, R, N, 400, 340);
    check("silence in, silence out", peak(L, N) == 0 && peak(R, N) == 0);
    return bad ? 1 : 0;
}
