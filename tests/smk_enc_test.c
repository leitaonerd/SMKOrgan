/* SPDX-License-Identifier: GPL-3.0-only */
/* Host test of the SMK-37's encoder decoder (firmware/hal/smk_input.h, smk__encoders) with the real header.
 * The matrix is driven one frame at a time (the frame is 16 columns of the 10 kHz tick, 1.6 ms): a detent is four
 * state changes, each held for `hold` frames. Checked (0.18.8, #126 as the FM-1's):
 *   - a slow turn (4 frames a change) counts every detent, both ways;
 *   - a fast turn (1 frame a change, a detent in 6.4 ms, ~150 detents/s) counts every detent, both ways;
 *   - a very fast turn (a frame skips a state: two changes at once) counts every detent, both ways (0.18.13);
 *   - a detent is one step. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define BOARD_SMK37 1
static uint32_t host_now;
#define FM1_INPUT_NOW() host_now
#pragma GCC diagnostic ignored "-Wint-to-pointer-cast"
#include "../firmware/hal/fm1_time.h"
#include "../firmware/hal/fm1_gpio.h"
static volatile uint32_t host_reg[16][64];
static uint32_t host_step = 2400u;
static uint32_t host_ticks(void) { return host_now += host_step; }
static uint32_t host_bus;
#undef FM1_PR
#define FM1_PR(p, r) (*(host_now += host_bus, &host_reg[(p) & 15u][((r) / 4u) & 63u]))
#define fm1_ticks host_ticks
#include "../firmware/hal/smk_input.h"

static int fails;
static int check(const char *what, int ok)
{
    printf("%-72s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok)
        fails++;
    return ok;
}
/* the two contacts of encoder e as the matrix holds them */
static void set_contact(uint32_t code, uint32_t closed)
{
    uint32_t col = code >> 4, row = code & 15u;
    fm1_in.raw[col] = (uint8_t)((fm1_in.raw[col] & ~(1u << row)) | (closed << row));
}
static void drive(uint32_t e, uint32_t st)
{
    set_contact(SMK_ENCC[e][0], st & 1u);
    set_contact(SMK_ENCC[e][1], (st >> 1) & 1u);
}
/* n detents, `hold` frames a change; dir +1 clockwise. Returns the steps the decoder counted. */
static int32_t turn(uint32_t e, int32_t n, int32_t dir, uint32_t hold, uint32_t per)
{
    static const uint32_t FWD[4] = {0, 1, 3, 2};
    uint32_t k, f, st = 0;
    int32_t total = 0;
    memset(fm1_in.enc_last, 0xFF, sizeof fm1_in.enc_last);
    memset(fm1_in.enc_hist, 0, sizeof fm1_in.enc_hist);
    memset(fm1_in.enc_cnt, 0, sizeof fm1_in.enc_cnt);
    memset(fm1_in.enc_steps, 0, sizeof fm1_in.enc_steps);
    for (f = 0; f < 4u; f++) {                        /* settle at the detent state */
        drive(e, 0u);
        smk__encoders();
    }
    for (k = 0; k < 4u; k++) {                        /* a warm-up detent, every state: the decoder learns the direction */
        st = FWD[(dir > 0 ? k + 1u : 4u - (k + 1u) % 4u) % 4u];
        for (f = 0; f < hold; f++) {
            drive(e, st);
            smk__encoders();
        }
    }
    fm1_in.enc_steps[e] = 0;
    for (k = 0; k < (uint32_t)n * 4u; k++) {
        uint32_t i = dir > 0 ? (k + 1u) % 4u : (4u - (k + 1u) % 4u) % 4u;
        st = FWD[i];
        if (per > 1u && k % per != per - 1u)            /* per > 1: the frame skips these states (two bits change at once) */
            continue;
        for (f = 0; f < hold; f++) {
            drive(e, st);
            smk__encoders();
        }
    }
    for (f = 0; f < 8u; f++) {                        /* a few idle frames */
        drive(e, st);
        smk__encoders();
    }
    total = fm1_in.enc_steps[e];
    return total;
}

int main(void)
{
    static const uint32_t ENC[2] = {0u, 4u};          /* K1 (the FM-1's MASTER pot's role) and K5 (KNOB 1) */
    uint32_t i;
    for (i = 0; i < 2u; i++) {
        uint32_t e = ENC[i];
        char what[96];
        int32_t cw, ccw;
        snprintf(what, sizeof what, "encoder %u, slow turn (4 frames a change): 12 detents, one way", (unsigned)e);
        cw = turn(e, 12, 1, 4u, 1u);
        check(what, labs(cw) == 12);
        snprintf(what, sizeof what, "encoder %u, slow turn: 12 detents, the other way (opposite sign)", (unsigned)e);
        ccw = turn(e, 12, -1, 4u, 1u);
        check(what, labs(ccw) == 12 && (cw > 0) != (ccw > 0));
        snprintf(what, sizeof what, "encoder %u, fast turn (1 frame a change, ~150 detents/s): 20 detents, one way", (unsigned)e);
        cw = turn(e, 20, 1, 1u, 1u);
        check(what, labs(cw) == 20);
        snprintf(what, sizeof what, "encoder %u, fast turn: 20 detents, the other way", (unsigned)e);
        ccw = turn(e, 20, -1, 1u, 1u);
        check(what, labs(ccw) == 20 && (cw > 0) != (ccw > 0));
        snprintf(what, sizeof what, "encoder %u, very fast turn (a frame skips a state: two changes at once): 20 detents, one way", (unsigned)e);
        cw = turn(e, 20, 1, 1u, 2u);
        check(what, labs(cw) == 20);
        snprintf(what, sizeof what, "encoder %u, very fast turn: 20 detents, the other way", (unsigned)e);
        ccw = turn(e, 20, -1, 1u, 2u);
        check(what, labs(ccw) == 20 && (cw > 0) != (ccw > 0));
    }
    printf("%s\n", fails ? "SMK ENCODERS FAILED" : "SMK ENCODERS PASSED");
    return fails != 0;
}
