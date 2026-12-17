/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Guilherme Ruppert (organvave) */
/* The organ's screens and controls (firmware/src/organ_app.c) on the host: HOME and DRAWBARS drawn and told apart, the
 * drawbar controls (SELECT picks a bar, ALGORITHM pulls it, the knobs 1-4 pull the picked bar and the next three, the range
 * clamped; LOWER shares its page with the pedal's two bars), PRESET over the factory and the user
 * presets (wrapping), SAVE (the first free slot, the name, the patch kept), GLO (MIDI IN, MIDI CHANNEL, ABOUT closes),
 * the octave keys, and the FX pages PERC & VIB, ROTARY, DRIVE, REVERB, DELAY and EQ: SELECT picks a row, ALGORITHM changes it,
 * the knobs 1-4 go to the first four rows (with a directory argument the pages are written as .ppm). */
#define CHECK_TAG "organ app"
#include "editor_host.h"

static void press(uint32_t btn) { host_pressed = 1u << panel.btn[btn]; oa_input(); }
/* a turn, then the next frame (the main loop's): a preset change is seen there, and closes the SAVE dialog */
static void turn(uint32_t enc, int32_t s) { host_enc[panel.enc[enc]] = s; oa_input(); oa_input(); }
static uint32_t frame_hash(void)                        /* what a frame draws (oa_draw into host_screen) */
{
    uint32_t i, h = 2166136261u;
    oa_draw();
    for (i = 0; i < 240u * 240u; i++)
        h = (h ^ host_screen[i]) * 16777619u;
    return h;
}

static const char *shot_dir;
/* with a directory argument: the screen as it is now, as a .ppm (the GLOBAL and SUPPORT shots) */
static void shot_write(const char *name, int force)   /* (force: redraw even if the screen signature is unchanged) */
{
    char path[200];
    FILE *f;
    uint32_t i;
    if (!shot_dir)
        return;
    ui.force = (uint8_t)force;
    (void)frame_hash();
    snprintf(path, sizeof path, "%s/%s.ppm", shot_dir, name);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n240 240\n255\n");
    for (i = 0; i < 240u * 240u; i++) {
        uint16_t c = (uint16_t)((host_screen[i] >> 8) | (host_screen[i] << 8));
        unsigned char px[3] = {(unsigned char)(((c >> 11) & 31) * 255 / 31), (unsigned char)(((c >> 5) & 63) * 255 / 63), (unsigned char)((c & 31) * 255 / 31)};
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    int bad = 0;
    shot_dir = argc > 1 ? argv[1] : 0;
    uint32_t h_home, h_draw, h_save, k, v0, i;
    uint8_t pk[UPF_N];

    reset();
    panel.magic = 0;
    panel_init();                                         /* (main.c: the panel's ids as the boot leaves them) */
    oa_init();
    h_home = frame_hash();
    bad += check("power-on: HOME drawn, the instrument is the organ, the first factory preset",
                 oa_page == 0 && TSEL->eng_req == ENGI_ORGAN && TSEL->preset == 0 && host_blit_rows > 0u);

    press(B_EDIT);
    h_draw = frame_hash();
    bad += check("EDIT: PRESET SETTINGS only, a different picture", oa_page == 8 && h_draw != h_home);
    press(B_EDIT);
    bad += check("EDIT again: back to HOME", oa_page == 0);
    press(B_EDIT);
    bad += check("HOME, EDIT: ADVANCED EDIT again", oa_page == 8);

    /* HOME: SELECT picks the region (not cyclic), the knobs work on it and stay on HOME; ALGORITHM is the Leslie (not cyclic) */
    {
        uint32_t v0, v4;
        press(B_HOME);
        bad += check("HOME: the first page", oa_page == 0);
        org_set(OP_UB + 0u, 3u);
        turn(EN_K1, -1);
        bad += check("HOME: region 1 (bars 1-4): K1 moves bar 1, the page stays HOME", oa_page == 0 && org_patch[OP_UB + 0] == 4);
        {
            uint32_t sg = oa_signature();
            turn(EN_SELECT, 1);
            bad += check("  .. a new region is a new picture (the redraw follows SELECT)", oa_signature() != sg);
        }
        org_set(OP_UB + 4u, 4u);
        turn(EN_K1, 1);
        bad += check("HOME: SELECT +1, region 2 (bars 5-8): K1 moves bar 5", oa_page == 0 && org_patch[OP_UB + 4] == 3);
        turn(EN_SELECT, 4);
        bad += check("  .. SELECT +4 goes on, 6 regions: region 6 (the knobs)", oa_home_reg == 5);
        turn(EN_SELECT, 1);
        bad += check("  .. SELECT +1 at the end: it stays on the knobs (not cyclic)", oa_home_reg == 5);
        turn(EN_SELECT, -1);
        bad += check("  .. SELECT -1: region 5 (percussion's neighbour)", oa_home_reg == 4);
        turn(EN_SELECT, -1);
        bad += check("  .. SELECT -1: region 4 (vibrato), no bar moved", oa_home_reg == 3);
        org_set(OP_VIB, 0u);
        turn(EN_K1 + 1, 1);
        bad += check("  .. vibrato: K2 (LO) on: V3", org_patch[OP_VIB] == 3);
        turn(EN_K1 + 2, 1);
        bad += check("  .. K3 turns the selector clockwise (V1 C1 V2 C2 V3 C3): C3", org_patch[OP_VIB] == 6);
        turn(EN_K1 + 2, 9);
        bad += check("  .. and stops at C3, the last position", org_patch[OP_VIB] == 6);
        turn(EN_K1 + 2, -2);
        bad += check("  .. K3 two to the left: V3, then C2", org_patch[OP_VIB] == 5);
        turn(EN_K1 + 2, -9);
        bad += check("  .. and stops at V1, the first", org_patch[OP_VIB] == 1);
        org_set(OP_VIB, 0u);
        turn(EN_K1 + 2, 2);
        bad += check("  .. no type (vibrato off): K3 two to the right, V1 then C1", org_patch[OP_VIB] == 4);
        bad += check("  .. K3 turns it: the pop-up is on for 1 s (V-1 .. C-3, a hyphen)", oa_vp_on() && oa_vp_until - fm1_ms == 1000u);
        fm1_ms += 1001u;
        bad += check("  .. and off after 1 s", !oa_vp_on());
        turn(EN_K1 + 1, -1);
        bad += check("  .. K2 down: the lower manual is off the scanner; the upper is still on it", org_patch[OP_VIB_LO] == 0 && vib_up() == 1 && vib_on() == 1);
        turn(EN_K1, -1);
        bad += check("  .. K1 (UP) down: the scanner is off (no manual routed through it)", org_patch[OP_VIB_UP] == 0 && vib_on() == 0);
        turn(EN_K1, 1);
        bad += check("  .. K1 (UP) up: the scanner is on again", org_patch[OP_VIB_UP] == 1 && vib_on() == 1);
        turn(EN_K1 + 1, 1);
        bad += check("  .. K2 up: the lower manual joins it (the routing bytes are written)", org_patch[OP_VIB_LO] == 1 && org_patch[OP_VIB_ROUTE] == 1);
        turn(EN_K1 + 1, -1);
        turn(EN_SELECT, 1);
        bad += check("  .. SELECT +1: region 5 (percussion)", oa_home_reg == 4);
        org_set(OP_PERC, 0u);
        turn(EN_K1, 1);
        bad += check("  .. percussion: K1 turns ON", org_patch[OP_PERC] == 1);
        turn(EN_SELECT, 1);
        bad += check("  .. SELECT +1: the four knobs", oa_home_reg == 5);
        v0 = org_patch[OP_DRV_GAIN];
        turn(EN_K1, 1);
        bad += check("  .. the knobs: K1 is DRIVE, and turns its GAIN up (0.11.1: no switch)", org_patch[OP_DRV_GAIN] == v0 + HOME4_SPEED && oa_page == 0);
        turn(EN_K1 + 3, 1);
        bad += check("  .. EXPR (K4): clockwise at full stays at full (0 dB down)", org_patch[OP_EXPR] == 0);
        turn(EN_K1 + 3, -2);
        bad += check("  .. EXPR: counter-clockwise two steps: 2 detents x HOME4_SPEED dB down", org_patch[OP_EXPR] == 2 * HOME4_SPEED);
        turn(EN_K1 + 3, 2);
        bad += check("  .. EXPR back to full", org_patch[OP_EXPR] == 0);
        turn(EN_SELECT, -4);
        bad += check("  .. SELECT -4: region 2 (bar 9)", oa_home_reg == 1);
        turn(EN_SELECT, 1);
        bad += check("  .. SELECT +1: region 3 (bars 6-9)", oa_home_reg == 2);
        v4 = org_patch[OP_UB + 5];
        turn(EN_K1, -1);
        bad += check("  .. bars 6-9: K1 moves bar 6", org_patch[OP_UB + 5] == (v4 < 8 ? v4 + 1 : 8));
        v4 = org_patch[OP_UB + 8];
        turn(EN_K4, -1);
        bad += check("  .. and K4 moves bar 9", org_patch[OP_UB + 8] == (v4 < 8 ? v4 + 1 : 8));
        org_set(OP_ROT, 0u);
        turn(EN_ALGO, 1);
        bad += check("  .. ALGORITHM is the Leslie: from STOP to FAST", org_patch[OP_ROT] == 1 && org_patch[OP_ROT_SPEED] == 2);
        turn(EN_ALGO, 3);
        bad += check("  .. and stops at FAST (not cyclic)", org_patch[OP_ROT] == 1 && org_patch[OP_ROT_SPEED] == 2);
        turn(EN_ALGO, -5);
        bad += check("  .. down to SLOW and stops there", org_patch[OP_ROT] == 1 && org_patch[OP_ROT_SPEED] == 1);
        turn(EN_ALGO, 1);
        bad += check("  .. up once: STOP, the rotary stays on (the speed is 0)", org_patch[OP_ROT] == 1 && org_patch[OP_ROT_SPEED] == 0);
        turn(EN_ALGO, -1);
        bad += check("  .. down from STOP: SLOW", org_patch[OP_ROT] == 1 && org_patch[OP_ROT_SPEED] == 1);
        turn(EN_ALGO, 1);
        turn(EN_ALGO, 1);
        bad += check("  .. and back to FAST", org_patch[OP_ROT] == 1 && org_patch[OP_ROT_SPEED] == 2);
    }
    /* PRESET steps through the factory patches and wraps */
    press(B_HOME);
    turn(EN_PRESET, 1);
    bad += check("PRESET +1: the second factory patch, its LEVEL",
                 TSEL->preset == 1 && !memcmp(org_patch, ORG_FACTORY[1], ORG_PSIZE) && TSEL->p[P_LEVEL] == ORG_LEVEL[1]);
    turn(EN_PRESET, -1);
    turn(EN_PRESET, -1);
    bad += check("PRESET -2: wraps to the last factory patch", TSEL->preset == ORG_NFACTORY - 1u &&
                 TSEL->p[P_LEVEL] == ORG_LEVEL[ORG_NFACTORY - 1u]);
    turn(EN_PRESET, 1);
    bad += check("  .. and forward to the first again", TSEL->preset == 0);

    /* SAVE: the first free slot, the name shown, the patch kept with it */
    press(B_SAVE);
    bad += check("SAVE: the dialog opens on the first free slot", oa_sv == 1 && oa_sv_slot == 0);
    h_save = frame_hash();
    bad += check("  .. drawn differently", h_save != h_draw);
    press(B_SAVE);
    k = oa_sv_slot;
    bad += check("SAVE again: the preset is written to that slot", !oa_sv && up_used(k) && TSEL->user == k + 1u &&
                 up_rec(k)->engine == ENGI_ORGAN);
    bad += check("  .. with the patch", upf_get(k, pk) == 0 && !memcmp(pk, org_patch, ORG_PSIZE));
    bad += check("  .. and a message: SAVED", oa_msg_on() && !memcmp(oa_msg, "SAVED", 5));

    /* the user presets follow the factory ones in PRESET: the saved one is on the instrument now */
    bad += check("the saved preset plays", TSEL->user == k + 1u);
    turn(EN_PRESET, 1);
    bad += check("PRESET +1 from the user preset: the first factory patch", TSEL->user == 0 && TSEL->preset == 0);
    turn(EN_PRESET, -1);
    bad += check("  .. and back: the user preset", TSEL->user == k + 1u);

    /* GLO: MIDI IN, the three channels, MIDI CC, ABOUT; a second GLO closes */
    fm_midi_src = 3; fm_midi_base(0);
    oa_gl_row = 0;
    press(B_GLO);
    bad += check("GLO opens the list", oa_gl == 1);
    turn(EN_ALGO, 1);                                     /* 0.9.77: GLOBAL's MIDI SETTINGS line opens its list (FMini-1's) */
    bad += check("  .. MIDI SETTINGS opens its list", oa_gl == 6);
    oa_ms_row = 0;
    turn(EN_ALGO, -1);
    bad += check("  .. MIDI IN: ALL to MIDI", fm_midi_src == 1);
    turn(EN_SELECT, 1);
    bad += check("  .. UPPER defaults to ALL", fm_ch_up == 0);
    turn(EN_ALGO, 1);
    bad += check("  .. UPPER CHANNEL 1", fm_ch_up == 1);
    turn(EN_ALGO, -1);
    bad += check("  .. and back to ALL", fm_ch_up == 0);
    turn(EN_SELECT, 1);
    bad += check("  .. LOWER defaults to 2", fm_ch_lo == 2);
    turn(EN_ALGO, 1);
    bad += check("  .. LOWER CHANNEL 3", fm_ch_lo == 3);
    for (i = 0; i < 4u; i++) turn(EN_ALGO, -1);
    bad += check("  .. LOWER OFF at the bottom", fm_ch_lo == 0);
    turn(EN_ALGO, 1);
    turn(EN_SELECT, 1);
    bad += check("  .. PEDAL defaults to 3", fm_ch_pd == 3);
    turn(EN_ALGO, 1);
    bad += check("  .. PEDAL CHANNEL 4", fm_ch_pd == 4);
    turn(EN_SELECT, 1);
    turn(EN_ALGO, 1);
    bad += check("  .. MIDI CC opens its list", oa_gl == 2);
    {
        uint32_t learn_ok;
        oa_cc_row = 0;                                   /* UPPER 16' */
        midi_control(0, 21, 100);
        oa_cc_poll();
        bad += check("  .. a CC arriving is learned for the highlighted control", oa_ccmap[0] == 21);
        turn(EN_SELECT, 1);
        midi_control(0, 22, 50);
        oa_cc_poll();
        bad += check("  .. the next control takes the next CC", oa_ccmap[1] == 22 && oa_ccmap[0] == 21);
        midi_control(0, 21, 50);
        oa_cc_poll();
        bad += check("  .. a CC taken by another control moves over", oa_ccmap[1] == 21 && oa_ccmap[0] == 0);
        midi_control(0, 7, 50);
        midi_control(0, 72, 50);
        oa_cc_poll();
        bad += check("  .. the CCs with a meaning of their own are not learned", oa_ccmap[1] == 21);
        turn(EN_ALGO, 1);
        learn_ok = oa_ccmap[1] == 22;
        bad += check("  .. ALGORITHM steps to the next free CC (22)", learn_ok);
        for (i = 0; i < 40u; i++)
            turn(EN_ALGO, -1);
        bad += check("  .. and down to OFF (CC 1, 7 and the others with a meaning of their own skipped)", oa_ccmap[1] == 0);
        oa_cc_assign(oa_cc_row, 30);
        turn(EN_SELECT, -1);
        oa_cc_assign(oa_cc_row, 31);
        press(B_GLO);
        bad += check("  .. GLO goes back to MIDI SETTINGS", oa_gl == 6);
        press(B_GLO);
        bad += check("  .. GLO goes back to the list", oa_gl == 1);
        press(B_GLO);
        bad += check("  .. and closes", oa_gl == 0);
        org_set(OP_UB + 0, 0);
        midi_control(0, 31, 127);
        oa_cc_poll();
        bad += check("a learned CC moves its control over the range (127: 8)", org_patch[OP_UB] == 8);
        midi_control(0, 31, 0);
        oa_cc_poll();
        bad += check("  .. and 0: 0", org_patch[OP_UB] == 0);
        oa_cc_assign(OP_SPLIT_PT, 41);
        midi_control(0, 41, 127);
        oa_cc_poll();
        bad += check("a CC on SPLIT POINT: the top note", org_ci(OP_SPLIT_PT, org_patch[OP_SPLIT_PT]) == 60);
        oa_cc_assign(OP_SPLIT_PT, 0);
        oa_cc_assign(OP_UB, 0);
        oa_cc_assign(1, 0);
        oa_cfg_dirty = 1;
        oa_cfg_save();
    }
    fm_midi_base(0);
    press(B_GLO);
    oa_gl_row = 5;                                        /* ABOUT is the last row (0.13: the benchmark screen is gone) */
    turn(EN_ALGO, 1);
    bad += check("  .. ABOUT", oa_gl == 3);
    turn(EN_ALGO, 1);
    bad += check("  .. an encoder goes back to the list", oa_gl == 1 && oa_gl_row == 5);
    press(B_GLO);
    bad += check("GLO again: closed", oa_gl == 0);

    /* 0.9.74, FMini-1's GLOBAL: TUNING (410 .. 470 Hz; the wheels follow), TRANSPOSE (-12 .. +12 on the keys), kept in the settings */
    press(B_GLO);
    oa_gl_row = 1;
    turn(EN_ALGO, 1);
    bad += check("TUNING: 441 Hz on ALGORITHM", oa_tune == 441u);
    bad += check("  .. the wheels follow: 441 / 440 of the factory table",
                 org.wtab[0][45] == (uint32_t)((uint64_t)ORG_WINC[0][45] * 441u / 440u) &&
                 org.wtab[2][5] == (uint32_t)((uint64_t)ORG_WINC[2][5] * 441u / 440u));
    for (i = 0; i < 40u; i++) turn(EN_ALGO, 1);
    bad += check("  .. 470 Hz at the top", oa_tune == 470u);
    for (i = 0; i < 80u; i++) turn(EN_ALGO, -1);
    bad += check("  .. 410 Hz at the bottom", oa_tune == 410u);
    for (i = 0; i < 30u; i++) turn(EN_ALGO, 1);
    bad += check("  .. 440 again: the factory table, bit for bit", oa_tune == 440u && org.wtab[1][30] == ORG_WINC[1][30]);
    turn(EN_SELECT, 1);
    for (i = 0; i < 30u; i++) turn(EN_ALGO, 1);
    bad += check("TRANSPOSE: +12 at the top", glo_transpose == 12);
    {
        uint32_t n0 = kb_pitch(TSEL, 7u, song.octave);
        bad += check("  .. the keys sound 12 up", kb_map(TSEL, 7u) == (n0 + 12u > 127u ? 127u : n0 + 12u));
    }
    for (i = 0; i < 60u; i++) turn(EN_ALGO, -1);
    bad += check("  .. -12 at the bottom", glo_transpose == -12);
    for (i = 0; i < 12u; i++) turn(EN_ALGO, 1);
    bad += check("  .. back to 0", glo_transpose == 0);
    shot_write("global_top", 0);
    turn(EN_SELECT, -1);
    oa_gl_row = 1;
    oa_tune = 455u; org_set_tuning(455u); glo_transpose = 5;   /* kept in the settings: read back */
    oa_cfg_dirty = 1;
    oa_cfg_save();
    oa_tune = 440u; org_set_tuning(440u); glo_transpose = 0;
    oa_cfg_load();
    bad += check("TUNING 455 Hz and TRANSPOSE +5 are read back from the settings",
                 oa_tune == 455u && glo_transpose == 5 && org.wtab[0][45] == (uint32_t)((uint64_t)ORG_WINC[0][45] * 455u / 440u));
    oa_tune = 440u; org_set_tuning(440u); glo_transpose = 0;
    oa_cfg_dirty = 1;
    oa_cfg_save();
    press(B_GLO);
    bad += check("GLO closes the list", oa_gl == 0);

    /* 0.9.77, MIDI SETTINGS (FMini-1's MIDI folder) with the MIDI MONITOR (SELECT scrolls, ALGORITHM or any key goes back) */
    press(B_GLO);
    oa_gl_row = 0;
    turn(EN_ALGO, 1);
    oa_ms_row = 5;
    turn(EN_ALGO, 1);
    bad += check("MIDI MONITOR opens from MIDI SETTINGS", oa_gl == 7 && oa_mon_off == 0);
    shot_write("midi_monitor", 1);
    turn(EN_SELECT, 1);
    bad += check("  .. SELECT scrolls only when there are messages to scroll", oa_mon_off == 0);
    turn(EN_ALGO, 1);
    bad += check("  .. ALGORITHM goes back to MIDI SETTINGS", oa_gl == 6);
    shot_write("midi_settings", 1);
    press(B_GLO);
    press(B_GLO);
    bad += check("  .. and GLO twice closes", oa_gl == 0);

    /* octave keys: -2..2 */
    for (i = 0; i < 4u; i++) press(B_OCTUP);
    bad += check("OCT+ four times: the top octave", song.octave == 2);
    for (i = 0; i < 6u; i++) press(B_OCTDN);
    bad += check("OCT- six times: the bottom octave", song.octave == -2);

    /* PERC & VIB (0.2.0): FX opens the page, ENV and LFO switch the percussion and the vibrato on HOME, the knobs and
     * ALGORITHM on the page; the lamps and the picture follow the patch */
    {
        uint32_t h_pv, h_home2;
        press(B_HOME);
        h_home2 = frame_hash();
        oa_page = 2;                                       /* (FX no longer goes to this page, 0.9.66: it is set by hand here) */
        bad += check("the PERC & VIB page (set by hand)", oa_page == 2);
        h_pv = frame_hash();
        bad += check("  .. a different picture", h_pv != h_home2);
        turn(EN_K1, 1);
        bad += check("  .. KNOB 1 clockwise switches the percussion on", org_patch[OP_PERC] == 1);
        turn(EN_K1, -1);
        bad += check("  .. counter-clockwise, off again", org_patch[OP_PERC] == 0);
        turn(EN_K2, 1);
        bad += check("  .. KNOB 2: soft", org_patch[OP_PERC_SOFT] == 1);
        turn(EN_K3, 1);
        bad += check("  .. KNOB 3: fast", org_patch[OP_PERC_FAST] == 1);
        turn(EN_K4, 1);
        bad += check("  .. KNOB 4: the 2 2/3' third", org_patch[OP_PERC_SEL] == 1);
        bad += check("  .. SELECT starts on the first row", oa_row[2] == 0);
        for (i = 0; i < 4u; i++)
            turn(EN_SELECT, 1);
        bad += check("  .. SELECT picks the fifth row, the vibrato", oa_row[2] == 4);
        turn(EN_ALGO, 1);
        bad += check("  .. ALGORITHM: VIB 1", org_patch[OP_VIB] == 1);
        turn(EN_ALGO, 9);
        bad += check("  .. the selector stops at CHO 3", org_patch[OP_VIB] == 6);
        turn(EN_SELECT, 1);
        bad += check("  .. SELECT past the last row stays on it (the page stays)", oa_row[2] == 4 && oa_page == 2);
        for (i = 0; i < 4u; i++)
            turn(EN_SELECT, -1);
        bad += check("  .. and back to the first row", oa_row[2] == 0);
        turn(EN_ALGO, 1);
        bad += check("  .. ALGORITHM on the first row: the percussion on", org_patch[OP_PERC] == 1);
        turn(EN_ALGO, -1);
        bad += check("  .. and off", org_patch[OP_PERC] == 0);
        org_set(OP_PERC_SOFT, 0); org_set(OP_PERC_FAST, 0); org_set(OP_PERC_SEL, 0); org_set(OP_VIB, 6);
        press(B_FX);
        bad += check("FX again: the ROTARY page", oa_page == 3);
        press(B_FX);
        bad += check("FX again: the DRIVE page", oa_page == 4);
        press(B_FX);
        bad += check("FX again: the REVERB page", oa_page == 5);
        press(B_FX);
        bad += check("FX again: the DELAY page", oa_page == 6);
        press(B_FX);
        bad += check("FX again: the EQ page", oa_page == 7);
        press(B_FX);
        bad += check("FX again: HOME", oa_page == 0);
        press(B_ENV);
        bad += check("ENV on HOME: the percussion on", org_patch[OP_PERC] == 1);
        org_set(OP_VIB_UP, 1u); org_set(OP_VIB_LO, 0u); org_set(OP_VIB_ROUTE, 1u);
        press(B_LFO);
        bad += check("LFO: the UP tab off, the selector stays (CHO 3)", org_patch[OP_VIB_UP] == 0 && org_patch[OP_VIB] == 6);
        press(B_LFO);
        bad += check("  .. and on again, still CHO 3", org_patch[OP_VIB_UP] == 1 && org_patch[OP_VIB] == 6 && org_patch[OP_VIB_LO] == 0);
        org_set(OP_VIB, 0u); org_set(OP_VIB_ROUTE, 0u); org_set(OP_VIB_UP, 0u); org_set(OP_VIB_LO, 0u);
        press(B_LFO);
        bad += check("  .. vibrato off, no routing (a factory preset): LFO turns UP on (V3), LO stays off",
                     org_patch[OP_VIB] == 3 && vib_up() == 1 && vib_lo() == 0);
        press(B_LFO);
        bad += check("  .. LFO again: UP off, the selector and LO stay", org_patch[OP_VIB] == 3 && vib_up() == 0 && vib_lo() == 0);
        org_set(OP_VIB_LO, 1u); org_set(OP_VIB, 2u);
        press(B_LFO);
        bad += check("  .. with LO on: LFO leaves it on (UP on, V2 stays)", org_patch[OP_VIB] == 2 && vib_up() == 1 && vib_lo() == 1);
        org_set(OP_VIB, 1u);
        {   /* HOME again (page 9): SELECT as HOME's; region 0 is the pedal (K1, K2: 16', 8'), then the lower's three */
            uint8_t pb0 = org_patch[OP_PB], pb2 = org_patch[OP_PB + 2], lb0 = org_patch[OP_LB], lb4 = org_patch[OP_LB + 4], lb5 = org_patch[OP_LB + 5];
            press(B_HOME);
            org_set(OP_PB, 4u);
            org_set(OP_PB + 2, 4u);
            org_set(OP_LB, 4u);
            org_set(OP_LB + 4, 4u);
            turn(EN_SELECT, -3);
            bad += check("HOME 2: SELECT -3 from region 3 is the pedal (region 0), and it stops there", oa_home_reg == 0 && oa_page == 9);
            turn(EN_K1, -1);
            bad += check("  .. the pedal: K1 turns the 16' up (left: up)", org_patch[OP_PB] == 5);
            turn(EN_K1 + 1, -1);
            bad += check("  .. K2 turns the 8'", org_patch[OP_PB + 2] == 5);
            turn(EN_K1 + 2, -1);
            bad += check("  .. K3 does nothing on the pedal", org_patch[OP_PB + 2] == 5 && oa_page == 9);
            turn(EN_SELECT, 1);
            bad += check("  .. SELECT +1: region 1, the lower's bars 1-4", oa_home_reg == 1);
            turn(EN_K1, -1);
            bad += check("  .. K1 turns the lower's bar 1 up", org_patch[OP_LB] == 5);
            {   /* the lower's heads are the upper's art, smaller (0.9.47): bar 1's (brown) under its stem, at its step */
                int32_t ht = HU10(930 + 217 * 5);
                uint16_t px;
                uint32_t mu = oa_msg_until, pu = oa_pp_until;
                oa_msg_until = 0;                         /* (no value pop-up over the bars) */
                oa_pp_until = 0;
                (void)frame_hash();
                oa_msg_until = mu;
                oa_pp_until = pu;
                px = (uint16_t)((host_screen[(ht + 11) * 240 + 72] >> 8) | (host_screen[(ht + 11) * 240 + 72] << 8));
                bad += check("  .. HOME 2 draws the lower's bar 1 with its head (the small art), 4 px right (0.9.50)", px == HOME_HEAD_S[0][11 * HOME_HEAD_SW + 7]);
                {   /* the rule under the drawbars: under the lower's nine only (0.9.48), not under the pedal's */
                    uint16_t pp = (uint16_t)((host_screen[HU(340) * 240 + 14] >> 8) | (host_screen[HU(340) * 240 + 14] << 8));
                    uint16_t lp = (uint16_t)((host_screen[HU(340) * 240 + 80] >> 8) | (host_screen[HU(340) * 240 + 80] << 8));
                    uint16_t g0 = (uint16_t)((host_screen[HU(340) * 240 + 4 + 51] >> 8) | (host_screen[HU(340) * 240 + 4 + 51] << 8));
                    uint16_t g1 = (uint16_t)((host_screen[HU(340) * 240 + 4 + 61] >> 8) | (host_screen[HU(340) * 240 + 4 + 61] << 8));
                    bad += check("  .. HOME 2's rules: under the pedal (0.9.50) and under the lower, 11 px apart (0.9.51)",
                                 lp == 0xffff && pp == 0xffff && g0 != 0xffff && g1 != 0xffff);
                    {   /* the Lower label's box: 34 px (0.9.52), the rule reaches 4 px from its text */
                        uint16_t a0 = (uint16_t)((host_screen[HU(340) * 240 + 4 + 122] >> 8) | (host_screen[HU(340) * 240 + 4 + 122] << 8));
                        uint16_t a1 = (uint16_t)((host_screen[HU(340) * 240 + 4 + 157] >> 8) | (host_screen[HU(340) * 240 + 4 + 157] << 8));
                        bad += check("  .. the Lower label's box is as narrow as Upper's", a0 == 0xffff && a1 == 0xffff);
                    }
                    {   /* the side frames are the owner's pictures (0.9.53): a pixel of each, halfway down */
                        uint32_t yy = HU(64) + 100u;
                        uint16_t fl = (uint16_t)((host_screen[yy * 240 + 3] >> 8) | (host_screen[yy * 240 + 3] << 8));
                        uint16_t fr = (uint16_t)((host_screen[yy * 240 + HU(557) + 3] >> 8) | (host_screen[yy * 240 + HU(557) + 3] << 8));
                        bad += check("  .. the side frames are the pictures", fl == HOME_FRAME[0][100 * HOME_FRAME_W + 3] && fr == HOME_FRAME[1][100 * HOME_FRAME_W + 3]);
                        {   /* the top frame (0.9.54): the owner's band, a pixel of it; no wood at the bottom of HOME */
                            uint16_t tp = (uint16_t)((host_screen[(HU(64) + 10) * 240 + HU(20) + 40] >> 8) | (host_screen[(HU(64) + 10) * 240 + HU(20) + 40] << 8));
                            uint16_t bp = (uint16_t)((host_screen[239 * 240 + 120] >> 8) | (host_screen[239 * 240 + 120] << 8));
                            bad += check("  .. the top frame is the picture, and the bottom has none", tp == HOME_TOP[10 * HOME_TOP_W + 40] && bp == RGB565(0x0b, 0x0b, 0x0b));
                            {   /* the middle frame (0.9.57): the top frame's picture cut to the middle's size, a pixel of it */
                                uint32_t my = HU(358) + 4;
                                uint16_t mp = (uint16_t)((host_screen[my * 240 + HU(20) + 40] >> 8) | (host_screen[my * 240 + HU(20) + 40] << 8));
                                bad += check("  .. the middle frame is the cut picture (0.9.57)", mp == HOME_MID[4 * HOME_MID_W + 40]);
                            }
                        }
                    }
                }
            }
            turn(EN_SELECT, 2);
            bad += check("  .. SELECT +2: region 3, the lower's bars 6-9", oa_home_reg == 3);
            org_set(OP_LB + 5, 4u);
            turn(EN_K1, -1);
            bad += check("  .. K1 turns the lower's bar 6 up", org_patch[OP_LB + 5] == 5);
            turn(EN_SELECT, 9);
            bad += check("  .. SELECT goes on to the vibrato, the percussion, the knobs (7 regions, not cyclic)", oa_home_reg == 6);
            press(B_HOME);
            bad += check("  .. HOME again: HOME", oa_page == 0);
            org_set(OP_PB, pb0);
            org_set(OP_PB + 2, pb2);
            org_set(OP_LB, lb0);
            org_set(OP_LB + 4, lb4);
            org_set(OP_LB + 5, lb5);
        }
        press(B_ENV);
        bad += check("ENV again: the percussion off", org_patch[OP_PERC] == 0);
    }

    /* ROTARY and DRIVE (0.3.0): the pages, the knobs, SCL */
    {
        uint32_t h_r, h_d;
        press(B_HOME);
        org_set(OP_ROT, 0);                                   /* (the preset on air may have it on) */
        bad += check("SCL with the rotary off: ROTARY on at SLOW", (press(B_SCL), org_patch[OP_ROT] == 1 && org_patch[OP_ROT_SPEED] == 1));
        press(B_SCL);
        bad += check("SCL again: FAST", org_patch[OP_ROT_SPEED] == 2);
        press(B_SCL);
        bad += check("SCL again: STOP", org_patch[OP_ROT_SPEED] == 0);
        press(B_SCL);
        bad += check("SCL again: SLOW", org_patch[OP_ROT_SPEED] == 1);
        press(B_FX);
        bad += check("FX from HOME: the ROTARY page (PERC & VIB is off the cycle)", oa_page == 3);
        h_r = frame_hash();
        turn(EN_K1, -1);
        bad += check("ROTARY: KNOB 1 counter-clockwise switches it off", org_patch[OP_ROT] == 0);
        turn(EN_K1, 1);
        {   /* the model is 122, the only one (since 0.13): KNOB 2 turns nothing, and the stored byte is not read */
            uint32_t m0 = org_patch[OP_ROT_MODEL];
            turn(EN_K2, 1);
            turn(EN_K2, -5);
            bad += check("  .. KNOB 2 turns nothing: the model stays as stored (122)", org_patch[OP_ROT_MODEL] == m0);
        }
        turn(EN_K3, 1);
        bad += check("  .. KNOB 3: the sharp horn", org_patch[OP_ROT_HORN] == 1);
        org_set(OP_ROT_SPEED, 1);
        turn(EN_K4, 1);
        bad += check("  .. KNOB 4: FAST", org_patch[OP_ROT_SPEED] == 2);
        turn(EN_K4, 1);
        bad += check("  .. KNOB 4 stops at FAST", org_patch[OP_ROT_SPEED] == 2);
        bad += check("  .. fifteen rows: the list scrolls", OA_NR[3] == 15 && oa_row[3] == 0 && oa_top[3] == 0);
        for (i = 0; i < 4u; i++)
            turn(EN_SELECT, 1);
        bad += check("  .. SELECT picks the fifth row: the mic angle", oa_row[3] == 4);
        turn(EN_ALGO, -1);
        bad += check("  .. ALGORITHM counter-clockwise narrows the image", org_patch[OP_ROT_MIC] == 1);
        for (i = 0; i < 8u; i++)
            turn(EN_ALGO, -1);
        bad += check("  .. and stops at mono", org_patch[OP_ROT_MIC] == 6);
        turn(EN_SELECT, 1);
        bad += check("  .. SELECT picks the sixth row: the mic distance (0.13)", oa_row[3] == 5 && org_patch[OP_ROT_MICD] == 0);
        turn(EN_ALGO, 1);
        bad += check("  .. ALGORITHM clockwise: CLOSE (18 cm), byte 1", org_patch[OP_ROT_MICD] == 1);
        turn(EN_ALGO, -1);
        bad += check("  .. and back to NORMAL, which stops there", org_patch[OP_ROT_MICD] == 0);
        turn(EN_ALGO, -1);
        bad += check("  .. (NORMAL is the bottom: counter-clockwise stays)", org_patch[OP_ROT_MICD] == 0);
        turn(EN_SELECT, 1);
        org_set(OP_ROT_BAL, 4);
        turn(EN_ALGO, -1);
        bad += check("  .. SELECT then ALGORITHM: the horn level", oa_row[3] == 6 && org_patch[OP_ROT_BAL] == 3);
        {   /* the Leslie's own parameters: the speeds and the ramps, nine steps each, the byte 0 the default */
            static const uint8_t OPS[8] = {OP_ROT_HSLOW, OP_ROT_HFAST, OP_ROT_DSLOW, OP_ROT_DFAST, OP_ROT_HRAMP, OP_ROT_HDEC, OP_ROT_DRAMP, OP_ROT_DDEC};
            uint32_t j;
            for (j = 0; j < 8u; j++) {
                turn(EN_SELECT, 1);
                bad += check("  .. SELECT picks the next Leslie parameter", oa_row[3] == 7u + j);
                bad += check("  .. it starts at the default (byte 0)", org_patch[OPS[j]] == 0);
                turn(EN_ALGO, 1);
                bad += check("  .. one step up (byte 1, index 5)", org_patch[OPS[j]] == 1 && org_c9(org_patch[OPS[j]]) == 5);
                turn(EN_ALGO, 40);
                bad += check("  .. stops at the top (index 8)", org_c9(org_patch[OPS[j]]) == 8);
                turn(EN_ALGO, -40);
                bad += check("  .. and at the bottom (index 0)", org_c9(org_patch[OPS[j]]) == 0);
                org_set(OPS[j], 0);
            }
            (void)frame_hash();
            bad += check("  .. the list scrolled to keep the pick in view", oa_top[3] + OA_VIS > oa_row[3] && oa_top[3] <= oa_row[3] && oa_top[3] > 0);
            turn(EN_SELECT, 1);
            (void)frame_hash();
            bad += check("  .. past the last row it stays on it (the list does not wrap)", oa_row[3] == 14 && oa_top[3] == 15 - OA_VIS);
        }
        bad += check("  .. a different picture from the first", frame_hash() != h_r);
        press(B_FX);
        bad += check("FX: the DRIVE page", oa_page == 4);
        h_d = frame_hash();
        org_set(OP_DRV_TYPE, 2u);
        turn(EN_K1, 1);
        bad += check("DRIVE: KNOB 1 is the TYPE (0.11.1: no switch; the rows are TYPE, GAIN, TREBLE, MIDDLE, BASS, OUTPUT)", org_patch[OP_DRV_TYPE] == 3);
        bad += check("  .. six rows (0.11.1: the switch is gone)", OA_NR[4] == 6 && !strcmp(OA_LB[4][0], "TYPE") && !strcmp(OA_LB[4][1], "GAIN") &&
                     !strcmp(OA_LB[4][2], "TREBLE") && !strcmp(OA_LB[4][3], "MIDDLE") && !strcmp(OA_LB[4][4], "BASS") && !strcmp(OA_LB[4][5], "OUTPUT"));
        turn(EN_K1, -1);
        bad += check("  .. KNOB 1 back to TUBE DRIVE (2)", org_patch[OP_DRV_TYPE] == 2);
        turn(EN_K1, -1);
        bad += check("  .. the bottom stays TUBE DRIVE", org_patch[OP_DRV_TYPE] == 2);
        {   /* 0.9.41: six types, the bytes 2 .. 7 in order, each with its name */
            static const char *const NM[6] = {"TUBE DRIVE", "DISTORTION", "SOFT TUBE", "SCREAMER", "HARD CLIP", "TIGHT TUBE"};
            int ok = 1, k;
            for (k = 0; k < 6; k++) {
                if (org_patch[OP_DRV_TYPE] != 2 + k || strcmp(OA_DRV_NAME[dr_type_of(org_patch[OP_DRV_TYPE])], NM[k]))
                    ok = 0;
                turn(EN_K1, 1);
            }
            bad += check("  .. KNOB 1 steps through the six types (0.9.41): TUBE DRIVE, DISTORTION, SOFT TUBE, SCREAMER, HARD CLIP, TIGHT TUBE", ok);
        }
        turn(EN_K1, 9);
        bad += check("  .. the top is EXTREME (8, 0.11.0)", org_patch[OP_DRV_TYPE] == 8);
        turn(EN_K1, -4);
        bad += check("  .. and four down, SOFT TUBE (4)", org_patch[OP_DRV_TYPE] == 4);
        {   /* the GAIN row's meter: nine cells as the other rows (0.9.31; it was 101, off the screen) */
            oa_val_t gv;
            int ok = 1;
            static const uint8_t G[5] = {0, 1, 50, 99, 100}, L[5] = {0, 1, 5, 9, 9};
            for (i = 0; i < 5u; i++) {
                org_set(OP_DRV_GAIN, G[i]);
                oa_val(4, 1, &gv);
                ok &= gv.mn == 9 && gv.mv == (int8_t)L[i];
            }
            bad += check("  .. the GAIN meter has nine cells: 0.0 none, 0.1 one, 5.0 five, 9.9 and 10.0 all", ok);
        }
        org_set(OP_DRV_GAIN, 60);
        turn(EN_K2, 1);
        bad += check("  .. KNOB 2 is the GAIN: up a tenth (6.0 to 6.1)", org_patch[OP_DRV_GAIN] == 61);
        org_set(OP_DRV_GAIN, 3);
        for (i = 0; i < 5u; i++)
            turn(EN_K2, -1);
        bad += check("  .. and down to the bottom (0: the bypass)", org_patch[OP_DRV_GAIN] == 0);
        turn(EN_K2, -1);
        bad += check("  .. the bottom stays at 0", org_patch[OP_DRV_GAIN] == 0);
        turn(EN_K3, 1);
        bad += check("  .. KNOB 3: the TREBLE up a step (+1, byte 1)", org_patch[OP_DRV_TREB] == 1 && org_c11(org_patch[OP_DRV_TREB]) == 1);
        {   /* TREBLE, MIDDLE, BASS: -5 .. +5, the ends hold, the value as "+3" / "-5" / "0", an 11-cell meter */
            oa_val_t tv;
            int ok = 1;
            for (i = 0; i < 9u; i++)
                turn(EN_K3, 1);
            ok &= org_c11(org_patch[OP_DRV_TREB]) == 5;
            oa_val(4, 2, &tv);
            ok &= !strcmp(tv.t, "+5") && tv.mn == 11 && tv.mv == 11;
            for (i = 0; i < 14u; i++)
                turn(EN_K3, -1);
            ok &= org_c11(org_patch[OP_DRV_TREB]) == -5 && org_patch[OP_DRV_TREB] == 6;
            oa_val(4, 2, &tv);
            ok &= !strcmp(tv.t, "-5") && tv.mv == 1;
            org_set(OP_DRV_TREB, 0);
            oa_val(4, 2, &tv);
            ok &= !strcmp(tv.t, "0") && tv.mv == 6;
            bad += check("  .. TREBLE -5 .. +5: the ends hold, shown \"+5\", \"-5\", \"0\", an 11-cell meter", ok);
        }
        for (i = 0; i < 3u; i++)
            turn(EN_SELECT, 1);
        bad += check("  .. SELECT picks the fourth row, MIDDLE", oa_row[4] == 3);
        turn(EN_ALGO, 2);
        bad += check("  .. ALGORITHM: MIDDLE up two (+2)", org_c11(org_patch[OP_DRV_MID]) == 2);
        turn(EN_SELECT, 1);
        turn(EN_ALGO, -3);
        bad += check("  .. the fifth, BASS: down three (-3, byte 8)", org_c11(org_patch[OP_DRV_BASS]) == -3 && org_patch[OP_DRV_BASS] == 8);
        turn(EN_SELECT, 1);
        bad += check("  .. SELECT picks the sixth row, the output", oa_row[4] == 5);
        turn(EN_ALGO, -2);
        bad += check("  .. ALGORITHM: the output down two steps (-4 dB, index 2)", org_c9(org_patch[OP_DRV_OUT]) == 2);
        bad += check("  .. a different picture", frame_hash() != h_d);
        org_set(OP_DRV_MID, 0); org_set(OP_DRV_BASS, 0); org_set(OP_DRV_OUT, 0); org_set(OP_DRV_GAIN, 6);
        {   /* an old patch's TONE becomes its TREBLE when it is set (0.9.44) */
            uint8_t pk[ORG_PSIZE];
            memcpy(pk, org_patch, ORG_PSIZE);
            pk[OP_DRV_TONE] = (uint8_t)org_b9(8);       /* the brightest TONE */
            org_set_patch(pk);
            bad += check("  .. an old patch: TONE bright 8 is TREBLE +5, the TONE byte 0", org_c11(org_patch[OP_DRV_TREB]) == 5 && org_patch[OP_DRV_TONE] == 0);
            pk[OP_DRV_TONE] = (uint8_t)org_b9(1);
            org_set_patch(pk);
            bad += check("  .. TONE dark 1 is TREBLE -4", org_c11(org_patch[OP_DRV_TREB]) == -4 && org_patch[OP_DRV_TONE] == 0);
            org_set(OP_DRV_TREB, 0);
        }
        /* ADVANCED EDIT (0.9.4, 0.9.7): EDIT, EDIT, EDIT; SELECT picks a row, ALGORITHM changes it by one step, the knobs 1-4 go to rows 1-4.
         * 0.9.7: no TUNING and no TEMPERAMENT rows (60 Hz gear and A 440 are fixed): the first row is SPLIT */
        {
            uint32_t h_a, r;
            memset(org_patch + OP_TUNING, 0, ORG_PSIZE - OP_TUNING);
            press(B_HOME);
            press(B_EDIT);
            bad += check("PRESET SETTINGS (was ADVANCED EDIT): opened from HOME by one EDIT", oa_page == 8);
            h_a = frame_hash();
            bad += check("  .. 18 rows, the first picked (VOLUME; then SPLIT, no TUNING or TEMPERAMENT row)", OA_NR[8] == 16 && oa_row[8] == 0 && !strcmp(OA_LB[8][0], "VOLUME") && !strcmp(OA_LB[8][1], "SPLIT"));
            turn(EN_SELECT, 1);
            bad += check("  .. SELECT picks the next row (SPLIT)", oa_row[8] == 1);
            turn(EN_ALGO, 1);
            bad += check("  .. ALGORITHM on SPLIT switches it on", org_patch[OP_SPLIT] == 1 && frame_hash() != h_a);
            turn(EN_ALGO, -1);
            bad += check("  .. and off again", org_patch[OP_SPLIT] == 0);
            turn(EN_SELECT, -1);
            bad += check("  .. the tuning is fixed: the patch's TUNING byte is not read (60 Hz gear, A 440)", org_ci(OP_TUNING, 0) == 64 && !org.temp && memcmp(org.wtab, ORG_WINC, sizeof ORG_WINC) == 0);
            turn(EN_K2, 1);
            bad += check("  .. knob 2 is SPLIT: OFF -> ON (knob 1 is VOLUME)", org_patch[OP_SPLIT] == 1);
            turn(EN_K3, 3);
            bad += check("  .. knob 3 is SPLIT POINT: G3 -> G#3 .. (3 steps up: B3)", org_ci(OP_SPLIT_PT, org_patch[OP_SPLIT_PT]) == 22);
            turn(EN_K2, -1);
            turn(EN_K3, 3);
            bad += check("  .. SPLIT POINT waits while the split is off", org_ci(OP_SPLIT_PT, org_patch[OP_SPLIT_PT]) == 22);
            org_set(OP_SPLIT_PT, 0);
            for (i = 0; i < 40u; i++)
                turn(EN_SELECT, 1);
            bad += check("  .. SELECT stops at the last row (no wrap)", oa_row[8] == 15);
            for (i = 0; i < 40u; i++)
                turn(EN_SELECT, -1);
            bad += check("  .. and at the first", oa_row[8] == 0);
            for (r = 0; r < OA_NR[8]; r++) {
                uint32_t op = OA_AOP[r], rows_ok;
                if (op == OA_VOL)                                /* (VOLUME is the preset's level: the check below is the patch's) */
                    continue;
                uint8_t before = org_patch[op];
                oa_row[8] = (uint8_t)r;
                oa_top[8] = 0;
                turn(EN_ALGO, 1);
                turn(EN_ALGO, -1);
                rows_ok = op == OP_SPLIT ? org_patch[op] == 0u : org_ci(op, org_patch[op]) == org_ci(op, before) || org_ci(op, before) == org_pmax(op);   /* (at the top the step up stays, the one down moves) */
                if (!rows_ok) printf("row %u op %u before %u after %u\n", r, op, before, org_patch[op]);
                bad += check("  .. every row: a step up and down is a round trip (or the end stop)", rows_ok);
                bad += org_patch[op] <= org_pmax(op) ? 0 : check("  .. every row stays in range", 0);
            }
            {
                oa_val_t v;
                memset(org_patch + OP_TUNING, 0, ORG_PSIZE - OP_TUNING);
                oa_val(8u, 10u, &v);
                bad += check("  .. PERC TRIGGER 1'", !strcmp(v.t, "1'"));
                oa_val(8u, 11u, &v);
                bad += check("  .. VIBRATO RATE 7.25 HZ", !strcmp(v.t, "7.25 HZ") && !strcmp(OA_LB[8][11], "VIBRATO RATE"));
                oa_val(8u, 5u, &v);
                bad += check("  .. PERC FAST 1.0 S", !strcmp(v.t, "1.0 S"));
                oa_val(8u, 9u, &v);
                bad += check("  .. PERC GAIN 11.0", !strcmp(v.t, "11.0"));
                bad += check("  .. no PERC BUS A / B rows (retired in 0.18.7)", !strstr(OA_LB[8][10], "BUS") && OA_NR[8] == 16);
                oa_val(8u, 3u, &v);
                bad += check("  .. ATTACK CLICK 100 % by default (0.9.5)", !strcmp(v.t, "100 %"));
                oa_val(8u, 4u, &v);
                bad += check("  .. RELEASE CLICK 50.0 % by default (0.9.5)", !strcmp(v.t, "50.0 %"));
                org_set(OP_ATK_LEVEL, org_bi(OP_ATK_LEVEL, 40));
                oa_val(8u, 3u, &v);
                bad += check("  .. ATTACK CLICK up to 200 %", !strcmp(v.t, "200 %"));
                oa_val(8u, 1u, &v);
                bad += check("  .. SPLIT OFF by default", !strcmp(v.t, "OFF") && !v.on);
                oa_val(8u, 2u, &v);
                bad += check("  .. SPLIT POINT G3 by default, dim while the split is off", !strcmp(v.t, "G3") && !v.on);
                org_set(OP_SPLIT, 1);
                oa_val(8u, 2u, &v);
                bad += check("  .. SPLIT POINT lit with the split on", v.on);
                org_set(OP_SPLIT_PT, org_bi(OP_SPLIT_PT, 60));
                oa_val(8u, 2u, &v);
                bad += check("  .. SPLIT POINT tops at C7 (96)", !strcmp(v.t, "C7"));
                org_set(OP_SPLIT_PT, org_bi(OP_SPLIT_PT, 1));
                oa_val(8u, 2u, &v);
                bad += check("  .. and the bottom C#2 (37) is the second", !strcmp(v.t, "C#2"));
            }
            memset(org_patch + OP_TUNING, 0, ORG_PSIZE - OP_TUNING);
            {   /* 0.9.78: VOLUME, the last row, is the preset's level (P_LEVEL): one unit a detent, 0..127, OFF at 0 */
                oa_val_t v;
                uint8_t lv0;
                oa_row[8] = 0;
                oa_top[8] = 0;
                TSEL->p[P_LEVEL] = 112;
                oa_val(8u, 0u, &v);
                oa_row[8] = 0;
                oa_top[8] = 0;
                shot_write("preset_settings", 1);
                bad += check("  .. VOLUME shows 112 at P_LEVEL 112 (0 .. 127)", !strcmp(v.t, "112"));
                turn(EN_ALGO, -1);
                bad += check("  .. ALGORITHM down takes it one unit (111)", TSEL->p[P_LEVEL] == 111);
                turn(EN_ALGO, 1);
                bad += check("  .. and up again (112)", TSEL->p[P_LEVEL] == 112);
                TSEL->p[P_LEVEL] = 0;
                oa_val(8u, 0u, &v);
                bad += check("  .. at 0 it reads 0 and does not go below", !strcmp(v.t, "0"));
                turn(EN_ALGO, -1);
                bad += check("  .. (still 0)", TSEL->p[P_LEVEL] == 0);
                TSEL->p[P_LEVEL] = 127;
                turn(EN_ALGO, 1);
                bad += check("  .. and tops at 127", TSEL->p[P_LEVEL] == 127 && !strcmp((oa_val(8u, 0u, &v), v.t), "127"));
                lv0 = 112;
                TSEL->p[P_LEVEL] = lv0;
                oa_row[8] = 0;
            }
            press(B_EDIT);
            bad += check("  .. EDIT again goes back to HOME", oa_page == 0);
            press(B_HOME);
        }
        /* REVERB and DELAY (0.4.0): the send is the part's, the rest the instrument's globals */
        {
            uint32_t h_rv, h_dl;
            int16_t sz;
            TSEL->p[P_REV] = 0; TSEL->p[P_DLY] = 0;
            song.g[G_RTYPE] = 1; song.g[G_RSIZE] = 64; song.g[G_RDAMP] = 64;
            song.g[G_DTIME] = 0; song.g[G_DRREV] = 64; song.g[G_DFDBK] = 60; song.g[G_DCOLOR] = 64; song.g[G_DMIX] = 64;
            oa_page = 5;
            h_rv = frame_hash();
            turn(EN_K1, 1);
            bad += check("REVERB: KNOB 1 raises the send (one percent a detent)", TSEL->p[P_REV] == send_val(1) && send_pct(TSEL->p[P_REV]) == 1);
            turn(EN_K1, -3);
            bad += check("  .. and stops at 0", TSEL->p[P_REV] == 0);
            for (i = 0; i < 105u; i++)
                turn(EN_K1, 1);
            bad += check("  .. and at 100 % (127)", TSEL->p[P_REV] == 127 && send_pct(127) == 100);
            turn(EN_K2, 1);
            bad += check("  .. KNOB 2: the type", song.g[G_RTYPE] == 2);
            for (i = 0; i < 4u; i++)
                turn(EN_K2, 1);
            bad += check("  .. round the five types", song.g[G_RTYPE] == 1);
            turn(EN_K2, -1); turn(EN_K2, -1);
            bad += check("  .. and backwards round", song.g[G_RTYPE] == 4);
            sz = song.g[G_RSIZE];
            turn(EN_K3, 1);
            turn(EN_K4, -1);
            bad += check("  .. KNOB 3: size, KNOB 4: tone", song.g[G_RSIZE] == sz + 8 && song.g[G_RDAMP] == 56);
            bad += check("  .. a different picture", frame_hash() != h_rv);
            press(B_FX);
            bad += check("REVERB: FX goes on to DELAY", oa_page == 6);
            h_dl = frame_hash();
            turn(EN_K1, 2);
            turn(EN_K2, -1);
            turn(EN_K3, 1);
            turn(EN_K4, 1);
            for (i = 0; i < 4u; i++)
                turn(EN_SELECT, 1);
            turn(EN_ALGO, -1);
            turn(EN_SELECT, 1);
            turn(EN_ALGO, 1);
            bad += check("DELAY: send (two detents), type (wraps back to REVERSE), time, feedback; SELECT then ALGORITHM: colour, mix",
                         TSEL->p[P_DLY] == send_val(2) && send_pct(TSEL->p[P_DLY]) == 2 && song.g[G_DTIME] == 6 && song.g[G_DRREV] == 72 && song.g[G_DFDBK] == 68 &&
                         song.g[G_DCOLOR] == 56 && song.g[G_DMIX] == 72 && oa_row[6] == 5);
            for (i = 0; i < 30u; i++)
                turn(EN_K4, 1);
            bad += check("  .. the feedback stops at 120", song.g[G_DFDBK] == 120);
            bad += check("  .. a different picture", frame_hash() != h_dl);
            oa_page = 4;
        }
        /* EQ (0.5.0): on, LOW, MID, HIGH in 1 dB steps (0 is flat), the MID's frequency on ALGORITHM */
        {
            uint32_t h_eq, i;
            org_set(OP_EQ_LOW, 0); org_set(OP_EQ_MID, 0); org_set(OP_EQ_HIGH, 0); org_set(OP_EQ_FREQ, 0);
            oa_page = 6;
            press(B_FX);
            bad += check("DELAY: FX goes on to the EQ page", oa_page == 7);
            h_eq = frame_hash();
            turn(EN_K1, 1);
            bad += check("EQ: KNOB 1 is LOW, up 1 dB (byte 1; 0.11.1: no switch, all three flat is the bypass)", eq_db(org_patch[OP_EQ_LOW]) == 1 && org_patch[OP_EQ_LOW] == 1);
            turn(EN_K1, -1); turn(EN_K1, -1);
            bad += check("  .. and below flat: -1 dB is byte 24", eq_db(org_patch[OP_EQ_LOW]) == -1 && org_patch[OP_EQ_LOW] == 24);
            for (i = 0; i < 20u; i++)
                turn(EN_K1, -1);
            bad += check("  .. stops at -12 dB", eq_db(org_patch[OP_EQ_LOW]) == -12);
            for (i = 0; i < 30u; i++)
                turn(EN_K2, 1);
            bad += check("  .. KNOB 2: MID stops at +12 dB", eq_db(org_patch[OP_EQ_MID]) == 12);
            turn(EN_K3, 1);
            bad += check("  .. KNOB 3: HIGH up 1 dB", eq_db(org_patch[OP_EQ_HIGH]) == 1);
            for (i = 0; i < 3u; i++)
                turn(EN_SELECT, 1);
            bad += check("  .. SELECT picks the fourth row, the MID's frequency", oa_row[7] == 3);
            turn(EN_ALGO, 1);
            bad += check("  .. ALGORITHM: the MID's frequency 900 -> 1280 Hz", EQ_FREQ_HZ[eq_fidx(org_patch[OP_EQ_FREQ])] == 1280);
            for (i = 0; i < 20u; i++)
                turn(EN_ALGO, 1);
            bad += check("  .. up to 7.2 kHz and stops", EQ_FREQ_HZ[eq_fidx(org_patch[OP_EQ_FREQ])] == 7200);
            for (i = 0; i < 20u; i++)
                turn(EN_ALGO, -1);
            bad += check("  .. down to 160 Hz and stops", EQ_FREQ_HZ[eq_fidx(org_patch[OP_EQ_FREQ])] == 160);
            bad += check("  .. a different picture", frame_hash() != h_eq);
            org_set(OP_EQ_LOW, 0); org_set(OP_EQ_MID, 0); org_set(OP_EQ_HIGH, 0); org_set(OP_EQ_FREQ, 0);
            oa_page = 4;
        }
        if (shot_dir) {
            static const char *const N[11] = {"home", "drawbars", "perc", "rotary", "drive", "reverb", "delay", "eq", "lower", "advanced", "home2"};
            uint32_t pg;
            org_set(OP_ROT, 1);
            org_set(OP_DRV_GAIN, 60);
            oa_msg_until = 0;
            oa_pp_until = 0;
            for (pg = 0; pg < 11u; pg++) {
                char path[200];
                FILE *f;
                if (pg == 7u) {                               /* (the EQ's shot shows something set) */
                    org_set(OP_EQ_LOW, eq_byte(5)); org_set(OP_EQ_MID, eq_byte(-3)); org_set(OP_EQ_FREQ, eq_fbyte(7));
                    org_set(OP_EQ_HIGH, eq_byte(2));
                }
                oa_page = (uint8_t)(pg == 10u ? 9u : pg == 9u ? 8u : pg == 8u ? 1u : pg);
                oa_man = (uint8_t)(pg == 8u);
                oa_sel = (uint8_t)(pg == 8u ? 3u : 0u);
                (void)frame_hash();
                snprintf(path, sizeof path, "%s/%s.ppm", shot_dir, N[pg]);
                f = fopen(path, "wb");
                if (f) {
                    fprintf(f, "P6\n240 240\n255\n");
                    for (i = 0; i < 240u * 240u; i++) {
                        uint16_t c = (uint16_t)((host_screen[i] >> 8) | (host_screen[i] << 8));     /* (host.h stores the LCD's byte order) */
                        unsigned char px[3] = {(unsigned char)(((c >> 11) & 31) * 255 / 31), (unsigned char)(((c >> 5) & 63) * 255 / 63), (unsigned char)((c & 31) * 255 / 31)};
                        fwrite(px, 1, 3, f);
                    }
                    fclose(f);
                }
            }
        }
        press(B_HOME);
    }
    {   /* DRAWBAR PRESET MODE (0.9.32): ARP opens it; the keys of the middle octave (C .. C, keys 7 .. 19: the keyboard starts on F)
         * set the upper drawbars, silently; the C above brings back the bars of before; any other button leaves, the bars stay */
        static const uint8_t START[9] = {1, 2, 3, 4, 5, 6, 7, 8, 0}, A[9] = {0, 0, 4, 6, 7, 5, 3, 0, 0}, C[9] = {8, 0, 0, 0, 0, 0, 0, 0, 0};
        uint32_t h0, ok;
        press(B_HOME);
        for (i = 0; i < 9u; i++)
            org_set(OP_UB + i, START[i]);
        h0 = frame_hash();
        fm1_in.notes = 1u << 12;                          /* a key held before the mode */
        keyboard_block();
        bad += check("DRAWBAR PRESET: a key plays before the mode", kb_note[12] != KB_SILENT);
        press(B_ARP);
        keyboard_block();
        bad += check("  .. ARP opens it, and the key held lets go (silent)",
                     oa_dbp && org_dbp_mode && kb_note[12] == KB_SILENT);
        bad += check("  .. the pop-up is drawn over the page", frame_hash() != h0);
        {   /* the lights (0.9.81): the keys with a function glow weak, the one on strong. The host has no key map for the
             * LEDs (tests/host.h), so the logic is checked here: which keys have a function, and which is on */
            uint32_t k;
            int fn_ok = 1, on_ok = 1;
            for (k = 0; k < 27u; k++) {
                int want_fn = k == 0u || k == 1u || k == 3u || (k >= 7u && k <= 26u);
                fn_ok &= oa_dbp_fn(k) == want_fn;
            }
            bad += check("DRAWBAR PRESET LIGHTS: the keys with a function are 0, 1, 3 and 7 .. 26; the others none", fn_ok);
            /* the A preset is up (the bars of OA_DBP's A) and only it is on */
            for (i = 0; i < 9u; i++)
                org_set(OP_UB + i, oa_dbp_tab[9][i]);
            for (k = 7u; k <= 18u; k++)
                on_ok &= oa_dbp_on(k) == (k == 16u);
            on_ok &= !oa_dbp_on(19u) && !oa_dbp_on(2u);
            bad += check("  .. with the A's bars up, the A key is on and no other preset or the C above", on_ok);
            oa_leds();                                       /* runs with the mode open and the switches off */
            bad += check("  .. the lights draw without an error", 1);
        }
        fm1_in.notes = (1u << 12) | (1u << 16);           /* A of the middle octave */
        keyboard_block();
        oa_input();
        for (ok = 1, i = 0; i < 9u; i++)
            ok &= org_patch[OP_UB + i] == A[i];
        bad += check("  .. A sets 004675300 on the upper drawbars, and sounds nothing", ok && kb_note[16] == KB_SILENT);
        fm1_in.notes = 0;
        keyboard_block();
        fm1_in.notes = 1u << 19;                          /* the C above */
        keyboard_block();
        oa_input();
        for (ok = 1, i = 0; i < 9u; i++)
            ok &= org_patch[OP_UB + i] == START[i];
        bad += check("  .. the C above brings back the bars of before the mode", ok);
        fm1_in.notes = 0;
        keyboard_block();
        fm1_in.notes = 1u << 2;                           /* the lowest G: no function yet */
        keyboard_block();
        oa_input();
        for (ok = 1, i = 0; i < 9u; i++)
            ok &= org_patch[OP_UB + i] == START[i];
        bad += check("  .. a key with no function (the lowest G) does nothing (and is silent)", ok && kb_note[2] == KB_SILENT && !oa_fl_on());
        fm1_in.notes = 0;
        keyboard_block();
        {   /* the switches (0.9.35): the key, then the state and the quick message */
            static const struct { uint8_t key; const char *msg1, *msg2; } SW[] = {
                {0, "FAST", "SLOW"}, {1, 0, 0}, {3, 0, 0}, {21, 0, 0}, {23, 0, 0}, {24, 0, 0}, {26, 0, 0}, {25, 0, 0},
                {20, "OVERDRIVE ON", "OVERDRIVE OFF"}, {22, "HIGH-GAIN ON", "HIGH-GAIN OFF"}};
            uint32_t n;
            uint8_t perc0 = org_patch[OP_PERC], soft0 = org_patch[OP_PERC_SOFT], fast0 = org_patch[OP_PERC_FAST], sel0 = org_patch[OP_PERC_SEL];
            uint32_t up0 = vib_up(), lo0 = vib_lo(), rev0 = TSEL->p[P_REV];
            org_set(OP_ROT, 1); org_set(OP_ROT_SPEED, 1); org_set(OP_DRV_GAIN, 0);
            for (n = 0; n < sizeof SW / sizeof SW[0]; n++) {
                uint32_t r;
                for (r = 0; r < 2u; r++) {
                    char what[120];
                    int good = 1;
                    fm1_in.notes = 1u << SW[n].key;
                    keyboard_block();
                    oa_input();
                    fm1_in.notes = 0;
                    keyboard_block();
                    switch (SW[n].key) {
                    case 0: good = org_patch[OP_ROT] && org_patch[OP_ROT_SPEED] == (r ? 1u : 2u); break;
                    case 1: good = vib_up() == (r ? up0 : !up0) && !strcmp(oa_fl, vib_up() ? "Upper C/V ON" : "Upper C/V OFF"); break;
                    case 3: good = vib_lo() == (r ? lo0 : !lo0) && !strcmp(oa_fl, vib_lo() ? "Lower C/V ON" : "Lower C/V OFF"); break;
                    case 21: good = org_patch[OP_PERC] == (r ? perc0 : !perc0) && !strcmp(oa_fl, org_patch[OP_PERC] ? "Percussion ON" : "Percussion OFF"); break;
                    case 23: good = org_patch[OP_PERC_SOFT] == (r ? soft0 : !soft0) && !strcmp(oa_fl, org_patch[OP_PERC_SOFT] ? "Percussion SOFT" : "Percussion NORMAL"); break;
                    case 24: good = org_patch[OP_PERC_FAST] == (r ? fast0 : !fast0) && !strcmp(oa_fl, org_patch[OP_PERC_FAST] ? "Percussion FAST" : "Percussion SLOW"); break;
                    case 26: good = org_patch[OP_PERC_SEL] == (r ? sel0 : !sel0) && !strcmp(oa_fl, org_patch[OP_PERC_SEL] ? "Percussion 3rd" : "Percussion 2nd"); break;
                    case 25: good = (TSEL->p[P_REV] != 0) == (r ? rev0 != 0 : rev0 == 0) && !strcmp(oa_fl, TSEL->p[P_REV] ? "Reverb ON" : "Reverb OFF") &&
                                    (!r || TSEL->p[P_REV] == rev0 || !rev0); break;
                    case 20: good = r ? org_patch[OP_DRV_GAIN] == 0u : org_patch[OP_DRV_TYPE] == 2u && org_patch[OP_DRV_GAIN] == 25u; break;
                    case 22: good = r ? org_patch[OP_DRV_GAIN] == 0u : org_patch[OP_DRV_TYPE] == 2u && org_patch[OP_DRV_GAIN] == 80u; break;
                    }
                    if (SW[n].msg1)
                        good &= !strcmp(oa_fl, r ? SW[n].msg2 : SW[n].msg1);
                    good &= oa_fl_on() && oa_dbp;
                    snprintf(what, sizeof what, "  .. key %u, %s: %s", SW[n].key, r ? "again" : "once", oa_fl);
                    bad += check(what, good);
                }
            }
            fm1_ms += 600;                                /* (host.h's clock) */
            bad += check("  .. the message is gone after 0.5 s", !oa_fl_on());
        }
        fm1_in.notes = 0;
        keyboard_block();
        fm1_in.notes = 1u << 7;                           /* C */
        keyboard_block();
        oa_input();
        fm1_in.notes = 0;
        keyboard_block();
        if (shot_dir) {
            char path[200];
            FILE *f;
            (void)frame_hash();
            snprintf(path, sizeof path, "%s/drawbar_preset.ppm", shot_dir);
            f = fopen(path, "wb");
            if (f) {
                fprintf(f, "P6\n240 240\n255\n");
                for (i = 0; i < 240u * 240u; i++) {
                    uint16_t c = (uint16_t)((host_screen[i] >> 8) | (host_screen[i] << 8));
                    unsigned char px[3] = {(unsigned char)(((c >> 11) & 31) * 255 / 31), (unsigned char)(((c >> 5) & 63) * 255 / 63), (unsigned char)((c & 31) * 255 / 31)};
                    fwrite(px, 1, 3, f);
                }
                fclose(f);
            }
        }
        press(B_FX);
        for (ok = 1, i = 0; i < 9u; i++)
            ok &= org_patch[OP_UB + i] == C[i];
        bad += check("  .. another button (FX) leaves the mode and does its work; the bars picked (C: 800000000) stay",
                     !oa_dbp && !org_dbp_mode && oa_page == 3u && ok);
        fm1_in.notes = 1u << 7;
        keyboard_block();
        bad += check("  .. the keys play again", kb_note[7] != KB_SILENT);
        fm1_in.notes = 0;
        keyboard_block();
        press(B_ARP);
        press(B_ARP);
        bad += check("  .. ARP again closes it", !oa_dbp && !org_dbp_mode);
        press(B_HOME);
    }

    {   /* SAVE in the DRAWBAR PRESET MODE (0.9.72): SAVE, a middle-octave key, SAVE again stores the bars over that preset */
        static const uint8_t D[9] = {2, 3, 4, 5, 6, 7, 8, 1, 0};
        uint32_t j;
        int32_t ok2;
        press(B_ARP);
        press(B_SAVE);
        bad += check("SAVE in the mode: waits for a key", oa_dbp && oa_dbp_sv == 1u);
        for (j = 0; j < 9u; j++)
            org_set(OP_UB + j, D[j]);
        oa_dbp_key(7u + 3u);                              /* D# (C is 7) */
        bad += check("  .. a key of the middle octave picks the preset: D#, ready to confirm", oa_dbp_sv == 2u && oa_dbp_slot == 3u);
        press(B_SAVE);
        for (ok2 = 1, j = 0; j < 9u; j++)
            ok2 &= oa_dbp_tab[3][j] == D[j];
        bad += check("  .. SAVE again stores the bars over D#, and leaves the mode's pick", ok2 && oa_dbp_sv == 0u && oa_dbp);
        press(B_ARP);
        press(B_ARP);
        for (j = 0; j < 9u; j++)
            org_set(OP_UB + j, 0u);
        oa_dbp_key(7u + 3u);                              /* plays the stored D# */
        for (ok2 = 1, j = 0; j < 9u; j++)
            ok2 &= org_patch[OP_UB + j] == D[j];
        bad += check("  .. the stored preset plays when the mode is open again", ok2);
        press(B_ARP);
        for (j = 0; j < 9u; j++)
            oa_dbp_tab[3][j] = OA_DBP[3][j];              /* back to the factory D# for the tests below */
        oa_cfg_dirty = 1;
        oa_cfg_save();
    }

    {   /* HOME's DRIVE and REVERB knobs keep to their travel (0.9.37: the DRIVE knob was on the old 0..12 scale, REVERB over 100) */
        int32_t a0, a1, a2, r0, r1;
        org_set(OP_DRV_GAIN, 0);   a0 = home_ang_drv();
        org_set(OP_DRV_GAIN, 50);  a1 = home_ang_drv();
        org_set(OP_DRV_GAIN, 100); a2 = home_ang_drv();
        TSEL->p[P_REV] = 0;   r0 = home_ang_rev();
        TSEL->p[P_REV] = 127; r1 = home_ang_rev();
        printf("organ app: HOME knobs: DRIVE %d / %d / %d degrees, REVERB %d / %d\n", a0, a1, a2, r0, r1);
        bad += check("HOME: the DRIVE knob runs -135 .. +135 over GAIN 0.0 .. 10.0 (0 at 5.0), REVERB over its send 0 .. 127",
                     a0 == -135 && a1 == 0 && a2 == 135 && r0 == -135 && r1 == 135);
        org_set(OP_DRV_GAIN, 0);
        TSEL->p[P_REV] = 0;
    }

    /* 0.9.74: SUPPORT ORGANVAVE (its QR screen: any key goes back) and FACTORY RESET (NO first; SAVE on YES resets all) */
    press(B_GLO);
    oa_gl_row = 4;
    turn(EN_ALGO, 1);
    bad += check("SUPPORT ORGANVAVE: the QR screen", oa_gl == 5);
    shot_write("support", 1);
    press(B_OCTUP);
    bad += check("  .. any key goes back to GLOBAL's row", oa_gl == 1 && oa_gl_row == 4);
    oa_gl_row = 3;
    oa_tune = 450u; org_set_tuning(450u); glo_transpose = 3;
    fm_ch_up = 5; oa_ccmap[0] = 21; oa_dbp_tab[0][0] = OA_DBP[0][0] == 1 ? 2 : 1;
    turn(EN_ALGO, 1);
    bad += check("FACTORY RESET asks first, NO first", oa_gl == 4 && oa_fr_yes == 0);
    shot_write("factory_reset", 1);
    press(B_SAVE);
    bad += check("  .. SAVE on NO goes back: nothing reset", oa_gl == 1 && oa_tune == 450u && glo_transpose == 3 && fm_ch_up == 5);
    turn(EN_ALGO, 1);
    bad += check("  .. opened again: NO", oa_gl == 4 && oa_fr_yes == 0);
    turn(EN_ALGO, 1);
    bad += check("  .. ALGORITHM turns it to YES", oa_fr_yes == 1);
    press(B_SAVE);
    bad += check("  .. SAVE on YES resets: closed", oa_gl == 0);
    bad += check("  .. every user preset is gone", oa_nuser() == 0 && TSEL->user == 0);
    bad += check("  .. GLOBAL's settings are the factory ones (440 Hz, TRANSPOSE 0, UPPER ALL, MIDI ALL, no CC)",
                 oa_tune == 440u && glo_transpose == 0 && fm_ch_up == 0 && fm_midi_src == 3 && oa_ccmap[0] == 0);
    bad += check("  .. the drawbar presets are the factory ones", oa_dbp_tab[0][0] == OA_DBP[0][0]);

    printf("%s\n", bad ? "ORGAN APP TEST FAILED" : "organ app test passed");
    /* 0.18.6: the HOME CLICK knob: ATTACK CLICK and RELEASE CLICK together, index 0 .. 40 (the maximum: 200 %, 100 %) */
    reset();
    memset(org_patch, 0, sizeof org_patch);
    org_pgen++;
    bad += check("HOME CLICK knob: the default is the centre (index 20) for both click levels",
                 home_click_idx() == 20u && org_ci(OP_REL_LEVEL, org_patch[OP_REL_LEVEL]) == 20u);
    home_click(1);
    bad += check("HOME CLICK knob: one detent moves both click levels one index",
                 org_ci(OP_ATK_LEVEL, org_patch[OP_ATK_LEVEL]) == 21u && org_ci(OP_REL_LEVEL, org_patch[OP_REL_LEVEL]) == 21u);
    home_click(100);
    bad += check("HOME CLICK knob: turned up to the end, both levels at their maximum (40)",
                 org_ci(OP_ATK_LEVEL, org_patch[OP_ATK_LEVEL]) == 40u && org_ci(OP_REL_LEVEL, org_patch[OP_REL_LEVEL]) == 40u);
    home_click(1);
    bad += check("HOME CLICK knob: the maximum does not go past 40", home_click_idx() == 40u);
    home_click(-100);
    bad += check("HOME CLICK knob: turned down to the end, both levels at 0 (no click)",
                 org_ci(OP_ATK_LEVEL, org_patch[OP_ATK_LEVEL]) == 0u && org_ci(OP_REL_LEVEL, org_patch[OP_REL_LEVEL]) == 0u);
    home_click(-1);
    bad += check("HOME CLICK knob: the minimum does not go below 0", home_click_idx() == 0u);
    reset();
    /* 0.18.8: the MIDI CC list shows only live controls, each with a name; TUNING (57) is one of them */
    {
        uint32_t b, named = 1;
        char nm[24];
        for (b = 0; b < OA_NCTL; b++) {
            if (oa_cc_skip(b))
                continue;
            oa_ctl_name(nm, b);
            if (!strcmp(nm, "-"))
                named = 0;
        }
        bad += check("MIDI CC: every live control has a name", named);
        oa_ctl_name(nm, OP_TUNING);
        bad += check("MIDI CC: the tuning is named TUNING", !strcmp(nm, "TUNING"));
        bad += check("MIDI CC: the retired and reserved bytes are skipped, the tuning is not", oa_cc_skip(OP_XT_COMP) && oa_cc_skip(OP_PC_BUSB) && oa_cc_skip(28) && oa_cc_skip(OP_TEMP) && !oa_cc_skip(OP_TUNING));
        bad += check("MIDI CC: the list goes 26 -> 29 and 57 -> 59", oa_cc_nb(26, 1) == 29 && oa_cc_nb(57, 1) == 59 && oa_cc_nb(59, -1) == 57);
        {   /* 0.18.12: LEAKAGE and CLICK are controls; CLICK sets both click levels, 0 .. the maximum */
            char nm2[24];
            oa_ctl_name(nm2, 85u);
            bad += check("MIDI CC: LEAKAGE is named and listed", !strcmp(nm2, "LEAKAGE") && !oa_cc_skip(85u));
            oa_ctl_name(nm2, OA_CLICK_CC);
            bad += check("MIDI CC: CLICK is named and listed", !strcmp(nm2, "CLICK") && !oa_cc_skip(OA_CLICK_CC) && oa_cc_nb(85u, 1) == (int32_t)OA_CLICK_CC);
            oa_ctl_cc(OA_CLICK_CC, 127u);
            bad += check("MIDI CC: CLICK at 127 sets ATTACK and RELEASE CLICK to the maximum (40)",
                         org_ci(OP_ATK_LEVEL, org_patch[OP_ATK_LEVEL]) == 40u && org_ci(OP_REL_LEVEL, org_patch[OP_REL_LEVEL]) == 40u);
            oa_ctl_cc(OA_CLICK_CC, 0u);
            bad += check("  .. and 0 sets both to 0", org_ci(OP_ATK_LEVEL, org_patch[OP_ATK_LEVEL]) == 0u && org_ci(OP_REL_LEVEL, org_patch[OP_REL_LEVEL]) == 0u);
        }
        bad += check("MIDI CC: the pedal shows its 16' and 8' only (18, 20), not its other seven", oa_cc_nb(18, 1) == 20 && oa_cc_nb(20, 1) == 29 && oa_cc_nb(20, -1) == 18 &&
                     oa_cc_skip(OP_PB + 1) && oa_cc_skip(OP_PB + 3) && oa_cc_skip(OP_PB + 8) && !oa_cc_skip(OP_PB + 2));
    }
    return bad != 0;
}
