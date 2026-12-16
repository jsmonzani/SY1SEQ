/* Shared Nord-style UI. Five independent strips fit the existing RGB565 canvas.
 * Diagrams show settings; moving points come only from the consistent audio snapshot. */
#pragma once

#include "display.h"

/* JSM crop  actual proportional font widths, reserving room for the ellipsis. */
static void ux_fit(char *out, uint32_t cap, const char *text, const felucca_font_t *font, int32_t width)
{
    if (!out || cap == 0)
        return;

    uint32_t n = 0;
    while (text && text[n] && n + 1u < cap) {
        out[n] = text[n];
        n++;
    }
    out[n] = 0;

    while (n > 0 && ux_display_width(font, out) > width) {
        out[--n] = 0;
    }
}

static void ux_center(int32_t x, int32_t y, int32_t width, const felucca_font_t *font,
                      const char *text, uint16_t color)
{
    char fitted[40];
    ux_fit(fitted, sizeof fitted, text, font, width);
    ux_display_text(x + (width - ux_display_width(font, fitted)) / 2, y, font, fitted, color);
}

static int32_t ux_lo(uint32_t id)
{
    if (id == X_SEQ || id == X_SEQSIG || id == X_SEQLS || id == X_SEQLE || id == X_SEQST) return 0;
    if (id == X_SEQLEN) return 1;
    if (id == X_OCTAVE) return -3;
    if (id == X_RANDOM || id == X_LAYER) return 0;
    return id < S1_NPARAMS ? s1_param_min[id] : id == X_TEMPO ? 30 : id == X_CATEGORY ? CAT_BASS : id == X_DRONE || id == X_DISPLAY || id == X_BI || id == X_LAYOUT ? 0 : 1;
}
static int32_t ux_hi(uint32_t id)
{
    if (id == X_SEQ) return (int32_t)NSEQ - 1;
    if (id == X_SEQLEN) return (int32_t)SEQ_MAX_BARS;
    if (id == X_SEQSIG) return 1;
    if (id == X_SEQLS || id == X_SEQST) return (int32_t)seq_ui_bars[seq_ui_sel] - 1;   /* bars from 0 */
    if (id == X_SEQLE) return (int32_t)seq_ui_bars[seq_ui_sel];
    if (id == X_PART) return QUAD_ON ? 4 : 2;
    if (id == X_OCTAVE) return 3;
    if (id == X_LAYER || id == X_LAYOUT) return 1;
    if (id == X_CHL || id == X_CHR || id == X_QCH3 || id == X_QCH4) return 16;
    if (id == X_BI) return 2;
    if (id == X_VOICES && QUAD_ON) return QUAD_CORE_VOICES - set.quad[cur_part ^ 2u].voices;
    if (id == X_RANDOM) return VARIATION_COUNT;
    return id < S1_NPARAMS ? s1_param_max[id] : id == X_TEMPO ? 300 : id == X_CATEGORY ? CAT_LAST : id == X_DISPLAY ? DISPLAY_COUNT-1 : id == X_DRONE ? 1 : S1_MAX_VOICES;
}
static int32_t ux_norm_value(uint32_t id, int32_t value)
{
    const int32_t lo = ux_lo(id), hi = ux_hi(id);
    return clamp((value - lo) * 127 / (hi > lo ? hi - lo : 1), 0, 127);
}
static int32_t ux_norm(uint32_t id) { return ux_norm_value(id, cell_value(id)); }

static void ux_indicator(uint32_t id, int32_t x, uint16_t color)
{
    int32_t i;
    const int32_t norm = ux_norm(id), segment = (norm * 7 + 63) / 127;
    if (id >= X_CPU && id <= X_RAW) return;
    if (id < S1_NPARAMS && s1_param_max[id] - s1_param_min[id] == 1) {
        cv_rect(x, 29, 20, 5, cell_value(id) ? UX_RULE : color);
        cv_rect(x+28, 29, 20, 5, cell_value(id) ? color : UX_RULE);
    } else {
        for (i = 0; i < 8; i++) {
            const int lit = ux_centered(id) && cell_value(id)==64 ? 0 : ux_discrete(id) ? i == segment : ux_centered(id) ?
                (segment >= 4 ? i >= 4 && i <= segment : i < 4 && i >= segment) : i * 127 < norm * 8;
            cv_rect(x + i * 6, 29+3 /*JSM*/, 4, 5, lit ? color : UX_RULE);
        }
        if (ux_centered(id)) cv_rect(x + 23, 26, 1, 11, UX_MUTED);
    }
    if (id < S1_NPARAMS || id == X_CATEGORY) {
        const int32_t saved = ux_norm_value(id, id == X_CATEGORY ? saved_category : saved_values[id]);
        // cv_rect(x + saved * 46 / 127, 35, 2, 4, UX_MUTED);
        cv_rect(x + saved * 46 / 127, 29+2, 2, 7, UX_MUTED); // mini marker JSM 
    }
}

/* A schematic setting diagram, deliberately not a measured filter response. */
static void ux_filter(void)
{
    const int32_t cutoff = 32 + cur.values[S1P_FILTER_FREQ] * 164 / 127;
    const int32_t peak = 30 - cur.values[S1P_FILTER_RES] * 20 / 127;
    const int32_t type = cur.values[S1P_FILTER_TYPE];
    const int filter_focus = ui.ux_focus >= 0 &&
        PAGES[ui.page].rows[ui.row][ui.ux_focus] != S1P_AMP_GAIN;
    const uint16_t line = filter_focus ? UX_AMBER : UX_TEXT;
    cv_line2(12, 61, 227, 61, UX_RULE);
    cv_line2(cutoff, 14, cutoff, 61, UX_RULE);
    if (cur.values[S1P_FILTER_FREQ] != saved_values[S1P_FILTER_FREQ]) {
        const int32_t old = 32 + saved_values[S1P_FILTER_FREQ] * 164 / 127;
        int32_t y;
        for (y = 15; y < 60; y += 5) cv_rect(old, y, 1, 2, UX_MUTED);
    }
    if (type == 2) {
        cv_line2(12, 59, cutoff - 15, 35, line);
        cv_line2(cutoff - 15, 35, cutoff, peak, line);
        cv_line2(cutoff, peak, cutoff + 12, 30, line);
        cv_line2(cutoff + 12, 30, 227, 30, line);
    } else if (type == 3) {
        cv_line2(12, 59, cutoff - 16, 42, line);
        cv_line2(cutoff - 16, 42, cutoff, peak, line);
        cv_line2(cutoff, peak, cutoff + 16, 42, line);
        cv_line2(cutoff + 16, 42, 227, 59, line);
    } else {
        cv_line2(12, 30, cutoff - 17, 30, line);
        cv_line2(cutoff - 17, 30, cutoff - 6, peak + 3, line);
        cv_line2(cutoff - 6, peak + 3, cutoff, peak, line);
        cv_line2(cutoff, peak, cutoff + 9, 39, line);
        cv_line2(cutoff + 9, 39, cutoff + (type == 0 ? 28 : 16), 59, line);
    }
    cv_rect(cutoff - 2, peak - 2, 5, 5, line);

}

static void ux_envelope(int which)
{
    const uint32_t attack = which == 0 ? S1P_AMP_ATTACK : which == 1 ? S1P_FILTER_ATTACK : S1P_MOD_ENV_ATTACK;
    const uint32_t decay = which == 0 ? S1P_AMP_DECAY : which == 1 ? S1P_FILTER_DECAY : S1P_MOD_ENV_DECAY;
    const uint32_t sustain = which == 0 ? S1P_AMP_SUSTAIN : S1P_FILTER_SUSTAIN;
    const uint32_t release = which == 0 ? S1P_AMP_RELEASE : S1P_FILTER_RELEASE;
    const int32_t a = 17 + cur.values[attack] * 39 / 127;
    const int32_t d = a + 20 + cur.values[decay] * 32 / 127;
    const int32_t r = 227 - (which == 2 ? 19 : 19 + cur.values[release] * 44 / 127);
    const float sustain_level = which == 0 ? s1_t_amp_sustain[cur.values[sustain]] : which == 1 ?
        (float)cur.values[sustain] / 127.0f : 0.0f;
    const int32_t sy = 60 - (int32_t)(sustain_level * 48.0f);
    const int32_t xs[5] = {12, a, d, r, 227};
    const int32_t ys[5] = {60, 12, sy, sy, 60};
    //const char *const labels[] = {"A", "D", "S", "R"};
    int32_t i;
    cv_line2(12, 60, 227, 60, UX_RULE);
    for (i = 1; i < 4; i++) {
        int32_t y;
        for (y = ys[i] + 5; y < 60; y += 5) cv_rect(xs[i], y, 1, 2, UX_RULE);
    }
    for (i = 0; i < 4; i++) {
        const uint32_t parameter = i == 0 ? attack : i == 1 ? decay : i == 2 ? sustain : release;
        const int selected = ui.ux_focus >= 0 && PAGES[ui.page].rows[ui.row][ui.ux_focus] == parameter;
        const uint16_t color = selected ? UX_AMBER : UX_TEXT;
        cv_line2(xs[i], ys[i], xs[i + 1], ys[i + 1], color);
        cv_rect(xs[i + 1] - 3, ys[i + 1] - 3, 6, 6, color);
        //ux_center(i * 60, 64, 60, &FONT_XS, labels[i], selected ? UX_AMBER : UX_MUTED);
    }
    if (ux_live.active && ux_live.stage[which]) {
        const int32_t stage = ux_live.stage[which];
        const int32_t level = clamp(ux_live.env[which], 0, 1024);
        const int32_t y = 60 - level * 48 / 1024;
        int32_t x;
        if (stage == 1) x = 12 + (a - 12) * level / 1024;
        else if (stage == 2) x = level <= (int32_t)(sustain_level * 1024.0f) + 8 ? (d + r) / 2 :
            a + (d - a) * (1024 - level) / (1024 - (int32_t)(sustain_level * 1024.0f) + 1);
        else x = r + (227 - r) * (1024 - level) / 1024;
        cv_rect(clamp(x,12,227)-3, y-3, 7, 7, UX_AMBER);
    }

}

static void  ux_controls(void) // bottom knobs
{
    uint32_t c;
    cv_begin(240, 80, UX_PANEL);
    for (c = 0; c < 4; c++) {
        const uint32_t id = cell_at(ui.page, ui.row, c);
        const int32_t x = (int32_t)c * 60;
        const int active = ui.ux_focus == (int8_t)c;
        const uint16_t color = active ? UX_AMBER : UX_TEXT;
        const char *unit;
        char text[40];
        if (active) {
            cv_rect(x, 0, 60, 80, UX_FOCUS);
            cv_rect(x + 2, 0, 56, 2, UX_AMBER);
        }
        if (c) cv_rect(x, 5, 1, 70, UX_RULE);
        if (id == X_NONE) { ux_center(x, 42, 60, &FONT_S, "--", UX_MUTED); continue; }
        //ux_center(x + 3, 7, 54, &FONT_XS, ux_label(id), active ? UX_AMBER : UX_MUTED);
        ux_center(x + 3, 7, 54, &FONT_M, ux_label(id), active ? UX_AMBER : UX_MUTED); //JSM draw big
        ux_indicator(id, x + 7, color);
        ux_value(id, cell_value(id), text, &unit);
        const felucca_font_t *font = ux_display_width(&FONT_M,text) <= 52 ? &FONT_M : 
            //&FONT_S;
            ux_display_width(&FONT_S,text) <= 52 ? &FONT_S : &FONT_XS; 
        ux_center(x + 3, 40, 54, font, text, color);
        ux_center(x + 3, 66, 54, &FONT_T, id >= X_CPU && id <= X_RAW ? "READ ONLY" : unit, UX_MUTED);
    }
    if (plat_ms() < ui.msg_until && ui.msg_priority > 0 && ui.msg[0][0] != '\0') { // JSM app_say toast message
        uint32_t nlines = 0u, l;
        for (l = 0u; l < 3u; l++) {
            if (ui.msg[l][0] != '\0') nlines = l + 1u;
        }
        const int32_t step = 22;
        const int32_t top_y = (80 - (int32_t)nlines * step) / 2;
        const uint16_t tcol = ui.msg_priority >= 2 ? UX_AMBER : UX_TEXT;
        cv_rect(0, 0, 240, 80, UX_BG);
        cv_rect(0, 0, 240, 2, ui.msg_priority >= 2 ? UX_AMBER : UX_RULE);
        for (l = 0u; l < nlines; l++) {
            const char first = ui.msg[l][0];
            const int has_badge = (first == '#' || first == '~');
            const char *txt = has_badge ? ui.msg[l] + 1 : ui.msg[l];
            const int32_t line_y = top_y + (int32_t)l * step;
            const int32_t avail_w = has_badge ? (228 - 16) : 228;
            const felucca_font_t *tfont = ux_display_width(&FONT_M, txt) <= avail_w ? &FONT_M :
                ux_display_width(&FONT_S, txt) <= avail_w ? &FONT_S : &FONT_XS;
            int32_t text_x = 6;
            char fitted[40];

            if (has_badge) {
                const uint16_t bcol = (first == '#') ? UX_GREY : UX_WHITE;
                const int32_t box_y = line_y + (step - 12) / 2 - 2;
                cv_rect(6, box_y, 12, 12, bcol);
                text_x = 6 + 12 + 4;
            }
            ux_fit(fitted, sizeof fitted, txt, tfont, avail_w);
            ux_display_text(text_x, line_y, tfont, fitted, tcol);
        }
    }
    cv_blit(0, 136 +24 /*JSM no status bar at the bottom, more room for me*/);
}

static const char *ux_play_state(void)
{
    return (ui.status & 2u) ? (cur.values[S1P_ARP_ON] ? "ARP ON / HOLD ON" :
        (set.drone_replace ? "DRONE / REPLACE" : "DRONE / STACK")) :
        cur.values[S1P_ARP_ON] ? "ARP ON / HOLD OFF" : "ARP OFF / HOLD OFF";
}

static void ux_status(void) // small status, number of active voices
{
    char text[40], n[12];
    cv_begin(40, 16, UX_BG);
    //cv_rect(0, 0, 240, 1, UX_RULE);
    int_text((int32_t)shown_voices, text); text_cat(text, "/");
    int_text((int32_t)voice_budget(), n); text_cat(text, n);   // (each part has its limit) 
    ux_display_text(6, 1, &FONT_S, text, UX_TEXT);
    cv_blit(200, 22);
    
    /*char text[40], n[12];
    cv_begin(240, 24, UX_BG);
    cv_rect(0, 0, 240, 1, UX_RULE);
    int_text((int32_t)shown_voices, text); text_cat(text, "/");
    int_text((int32_t)voice_budget(), n); text_cat(text, n);   // (each part has its limit) 
    ux_display_text(6, 1, &FONT_T, text, UX_TEXT);
    text[0] = 0; text_cat(text, "OCT ");
    text[4] = set.octave < 0 ? '-' : '+';
    text[5] = (char)('0' + (set.octave < 0 ? -set.octave : set.octave)); text[6] = 0;
    ux_display_text(40, 1, &FONT_T, text, UX_MUTED);
    int_text((int32_t)(ext_tempo ? ext_tempo : set.tempo), text);
    text_cat(text, ext_tempo ? " EXT" : " INT");
    ux_display_text(94, 1, &FONT_T, text, UX_TEXT);
    ux_display_text(202, 1, &FONT_T, "MIDI", shown_midi ? UX_AMBER : UX_MUTED);
    cv_rect(230, 5, 4, 4, shown_midi ? UX_AMBER : UX_RULE);
    const char *state = ux_play_state();
    ux_display_text(6, 12, &FONT_T, state, (ui.status & 2u) || cur.values[S1P_ARP_ON] ? UX_AMBER : UX_MUTED);
    if (cpu_sheds) ux_display_text(199, 12, &FONT_T, "LIMIT", UX_AMBER);
    cv_blit(0, 216);
    */
}

static const char *ux_row_title(void)
{
    static const char *const titles[9][7] = {
        {"PLAY / FILTER", "PLAY / PERFORM", "PLAY / VOICE", "PLAY / UNISON", "PLAY / SPREAD", "PLAY / PATCH"},
        {"OSC / WAVES", "OSC / PITCH", "OSC / MOD", "OSC / SUB", "OSC / MOD ENV", "OSC / ENV TIME"},
        {"FILTER / MAIN", "FILTER / TRACK"},
        {"AMP ENV", "FILTER ENV", "ENV / LEVEL"},
        {"LFO 1", "LFO 1 / MOD", "LFO 2", "LFO 2 / MOD"},
        {"FX / EFFECT", "FX / MIX", "FX / EQ", "FX / DELAY", "FX / DELAY MIX", "FX / CHORUS", "FX / CHORUS MOD"},
        {"ARP", "ARP / GATE"},
        {"GLOBAL / PART", "GLOBAL / MODE", "GLOBAL / MIDI CHANNELS", "GLOBAL / SYSTEM", "GLOBAL / DIAGNOSTIC"},
        {"SEQUENCER", "SEQUENCER / LOOP"}
    };
    return titles[ui.page][ui.row];
}

static void ux_caption(const char *left, const char *right)
{
    char fitted[40];
    ux_fit(fitted, sizeof fitted, left, &FONT_T, 148);
    ux_display_text(8, 65, &FONT_T, fitted, UX_MUTED);
    ux_fit(fitted, sizeof fitted, right, &FONT_T, 72);
    ux_display_text(232 - ux_display_width(&FONT_T,fitted), 65, &FONT_T, fitted, UX_MUTED);
}

static void ux_big(const char *title, const char *value, const char *detail)
{
    ux_center(8, 2, 224, &FONT_M, title, UX_MUTED); // JSM larger
    ux_center(8, 28, 224, &FONT_M, value, UX_TEXT);
    ux_center(8, 59, 224, &FONT_S, detail, UX_MUTED); // JSM larger
}

static int32_t ux_wave_y(int shape, int32_t phase, int32_t amplitude, int32_t width)
{
    phase &= 127;
    if (shape == 0) return (int32_t)(s1_sin2pi((float)phase / 128.0f) * (float)amplitude);
    if (shape == 1) return amplitude - phase * amplitude / 64;
    if (shape == 2) return phase < 128 - width ? amplitude : -amplitude;
    if (shape == 3) return phase < 32 ? phase * amplitude / 32 : phase < 96 ?
        amplitude - (phase - 32) * amplitude / 32 : -amplitude + (phase - 96) * amplitude / 32;
    if (shape == 5) return phase < 64 ? -amplitude + phase * amplitude / 32 : 3 * amplitude - phase * amplitude / 32;
    return (int32_t)(((uint32_t)(phase / 5 + 1) * 1103515245u >> 16) % 31u) * amplitude / 15 - amplitude;
}

static void ux_wave_cycles(int shape, int32_t left, int32_t width, int32_t middle, int32_t amplitude,
                    int32_t duty, uint16_t color, int32_t cycles)
{
    int32_t x, old = middle - ux_wave_y(shape, 0, amplitude, duty);
    cv_line(left, middle, left + width, middle, UX_RULE);
    for (x = 4; x <= width; x += 4) {
        const int32_t y = middle - ux_wave_y(shape, x * cycles * 128 / width, amplitude, duty);
        cv_line(left + x - 4, old, left + x, y, color);
        old = y;
    }
}

static void ux_wave(int shape, int32_t left, int32_t width, int32_t middle, int32_t amplitude,
                    int32_t duty, uint16_t color)
{
    ux_wave_cycles(shape,left,width,middle,amplitude,duty,color,2);
}

static void ux_osc(void)
{
    char text[40], n[16];
    const uint16_t selected = ui.ux_focus >= 0 ? UX_AMBER : UX_TEXT;
    if (ui.row == 0) {
        ux_display_text(8, 6, &FONT_T, "OSC1", UX_MUTED);
        ux_display_text(8, 39, &FONT_T, "OSC2", UX_MUTED);
        ux_wave(cur.values[S1P_OSC1_SHAPE], 49, 180, 22, 3+(127-cur.values[S1P_OSC_MIX])*11/127,
                cur.values[S1P_OSC_PULSE_WIDTH] / 2,ui.ux_focus == 0 || ui.ux_focus >= 2 ? UX_AMBER : UX_TEXT);
        ux_wave(cur.values[S1P_OSC2_SHAPE] == 4 ? 4 : cur.values[S1P_OSC2_SHAPE], 49, 180, 53,
                3+cur.values[S1P_OSC_MIX]*11/127,cur.values[S1P_OSC_PULSE_WIDTH] / 2,
                ui.ux_focus == 1 || ui.ux_focus >= 2 ? UX_AMBER : UX_TEXT);
        ux_caption("WAVEFORMS / SETTINGS", "OSC MIX");
    } else if (ui.row == 1) {
        text[0] = 0; value_text(S1P_OSC2_SHAPE, cur.values[S1P_OSC2_SHAPE], text);
        ux_display_text(8, 3, &FONT_XS, "OSC 2", UX_MUTED);
        ux_display_text(232-ux_display_width(&FONT_XS,text),3,&FONT_XS,text,UX_TEXT);
        int_text(s1_t_osc2_semis[cur.values[S1P_OSC2_PITCH]],text); text_cat(text," st  ");
        int_text(s1_t_fine_cents[cur.values[S1P_OSC2_FINE]],n); text_cat(text,n); text_cat(text," cent");
        ux_center(8,25,224,&FONT_M,text,selected);
        ux_caption(cur.values[S1P_OSC2_KBD_TRACK] ? "KEY TRACK ON" : "KEY TRACK OFF",
                   cur.values[S1P_OSC2_SYNC] ? "SYNC ON" : "SYNC OFF");
    } else if (ui.row == 2) {
        ux_big("OSCILLATOR INTERACTION", cur.values[S1P_OSC2_RING] ? "RING" :
            cur.values[S1P_OSC1_FM] ? "FM" : "DIRECT", "OSC 1  >  OSC 2");
    } else if (ui.row == 3) {
        static const uint8_t sub_as_osc[] = {0,3,1,2};
        ux_wave(sub_as_osc[cur.values[S1P_SUB_SHAPE]],12,216,32,20,64,
                cur.values[S1P_SUB_GAIN] ? selected : UX_MUTED);
        ux_caption("SUB OSCILLATOR",cur.values[S1P_SUB_GAIN] ? "ON" : "OFF");
    } else {
        ux_envelope(2);
        if (!cur.values[S1P_MOD_ENV_ON]) ux_display_text(180,0,&FONT_T,"ENV OFF",UX_MUTED);
    }
}

static void ux_lfo(void)
{
    const uint32_t which = ui.row / 2, wave = cur.values[which ? S1P_LFO2_TYPE : S1P_LFO1_TYPE];
    const int on = cur.values[which ? S1P_LFO2_ON : S1P_LFO1_ON];
    const int sync = cur.values[which ? S1P_LFO2_TEMPO_SYNC : S1P_LFO1_TEMPO_SYNC];
    const int32_t amp = 5 + cur.values[which ? S1P_LFO2_DEPTH : S1P_LFO1_DEPTH] * 19 / 127;
    const int shape = wave == 0 ? 1 : wave == 1 ? 5 : wave == 2 ? 2 : wave == 5 ? 0 : 4;
    const int random = wave == 3 || wave == 4;
    if (random) {
        int32_t i, old_y = 33 - ux_lfo_history[which][ux_lfo_position] * amp / 1024;
        cv_line(12,33,228,33,UX_RULE);
        for (i=1;i<32;i++) {
            const int32_t y=33-ux_lfo_history[which][(ux_lfo_position+i)&31]*amp/1024;
            cv_line(12+(i-1)*216/31,old_y,12+i*216/31,y,on?UX_TEXT:UX_MUTED); old_y=y;
        }
    } else ux_wave_cycles(shape,12,216,33,amp,64,on ? UX_TEXT : UX_MUTED,1);
    if (on && ux_live.sequence) {
        const int32_t x = random ? 228 : 12 + ux_live.phase[which] * 216 / 255;
        const int32_t y = 33 - ux_live.lfo[which] * amp / 1024;
        cv_line(x,8,x,58,UX_RULE);
        cv_rect(x-2,y-2,5,5,UX_AMBER);
    }
    char dest[16]; dest[0]=0;
    value_text(which ? S1P_LFO2_DEST : S1P_LFO1_DEST,cur.values[which ? S1P_LFO2_DEST : S1P_LFO1_DEST],dest);
    ux_caption(on ? dest : "LFO OFF / SETTINGS",random ? "RECENT VALUES" : sync ? "TEMPO SYNC" : "FREE RATE");
}

static void ux_fx(void)
{
    char text[40];
    int32_t i;
    if (ui.row < 2) {
        value_text(S1P_EFFECT_TYPE,cur.values[S1P_EFFECT_TYPE],text);
        ux_big("INSERT EFFECT",text,cur.values[S1P_EFFECT_ON] ? "IN  >  EFFECT  >  OUT" : "BYPASS / SETTINGS EDITABLE");
    } else if (ui.row == 2) {
        const int32_t x=25+cur.values[S1P_EQ_FREQ]*180/127, y=32-(cur.values[S1P_EQ_LEVEL]-64)*24/64;
        cv_line(12,32,227,32,UX_RULE);
        cv_line(12,32,x-16,32,UX_TEXT); cv_line(x-16,32,x,y,UX_TEXT);
        cv_line(x,y,x+16,32,UX_TEXT);cv_line(x+16,32,227,32,UX_TEXT);
        cv_rect(x-2,y-2,5,5,UX_AMBER); ux_caption("EQ / SCHEMATIC", "CUT / BOOST");
    } else if (ui.row < 5) {
        const int on=cur.values[S1P_DELAY_ON];
        cv_line(12,56,227,56,UX_RULE);
        for(i=0;i<7;i++) {
            const int32_t h=42-i*(127-cur.values[S1P_DELAY_FEEDBACK])*5/127;
            cv_rect(16+i*30,56-h,4,h,on ? (i ? UX_MUTED : UX_AMBER) : UX_RULE);
        }
        ux_caption(on ? "DELAY / REPEATS" : "DELAY OFF / SETTINGS",cur.values[S1P_DELAY_TYPE]==2 ? "PING PONG" : "STEREO");
    } else {
        const int on=cur.values[S1P_CHORUS_ON];
        ux_wave(0,12,216,26,14,64,on ? UX_TEXT : UX_MUTED);
        ux_wave(0,12,216,43,12,64,on ? UX_AMBER : UX_MUTED);
        ux_caption(on ? "CHORUS / WIDTH" : "CHORUS OFF / SETTINGS", "MODULATION");
    }
}

static void ux_arp(void)
{
    int32_t i;
    const int on=cur.values[S1P_ARP_ON], total=ux_live.arp_total;
    if (!on || !total) {
        ux_big(on ? "ARPEGGIATOR" : "ARP OFF",on ? "PLAY A CHORD" :
            (ui.status & 2u) ? "DRONE" : "BYPASS",(ui.status & 2u) ?
            (set.drone_replace ? "REPLACE" : "STACK") : "DIRECTION / RANGE / GATE");
        return;
    }
    const int32_t count=total < 16 ? total : 16;
    const int32_t width=208/count;
    for(i=0;i<count;i++) {
        const int32_t x=16+i*width;
        cv_rect(x,19,width-3,28,i==ux_live.arp_step%count ? UX_AMBER : UX_RULE);
    }
    char text[32], n[8]; text[0]=0;
    if (ux_live.arp_note < 0) text_cat(text,"BETWEEN NOTES");
    else {
        static const char *const notes[12]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
        text_cat(text,"NOTE ");text_cat(text,notes[ux_live.arp_note%12]);
        int_text(ux_live.arp_note/12-1,n);text_cat(text,n);
    }
    ux_display_text(8,2,&FONT_T,text,UX_MUTED);
    text[0]=0;text_cat(text,"STEP ");int_text((int32_t)ux_live.arp_step+1,n);text_cat(text,n);
    text_cat(text,"/");int_text(total,n);text_cat(text,n);
    ux_caption(text,(ui.status&2u) ? "HOLD ON" : "HOLD OFF");
}


/* SEQ:the position in the loop (a bar mark each bar while there are few), the notes left. Nothing
 * here walks the sequence: it all comes from the audio side's snapshot (sq_p_*). */
static void ux_seq(void)
{
    char text[40], n[12];
    const int32_t len = sq_p_len ? (int32_t)sq_p_len : 1, bars = (int32_t)seq_ui_bars[seq_ui_sel];
    //const char *state = ui.seq_notice ? SEQ_NOTICE[ui.seq_notice < 7u ? ui.seq_notice : 0u] :
    //    sq_p_rec ? "RECORDING" : sq_p_run ? "PLAY" : !total ? "EMPTY SEQ" : !here ? "EMPTY TRACK" : "STOPPED";
    int32_t i;
    // text[0] = 0; text_cat(text, "SEQ "); int_text((int32_t)seq_ui_sel + 1, n); text_cat(text, n);
    //text_cat(text, " / TRACK "); int_text((int32_t)track + 1, n); text_cat(text, n);
    // ux_center(8, 2, 224, &FONT_XS, text, UX_MUTED);
    //ux_center(8, 20, 224, &FONT_M, state, ui.seq_notice || sq_p_rec ? UX_AMBER : UX_TEXT);
    /* markers (bars from 0): the loop [L.START, L.END) as a 2 px trait under the drawing, START as a red bar */
    uint32_t ls, le, st;
    seq_marks((uint32_t)bars, &ls, &le, &st);
    cv_rect(0, 2, 240, 58, UX_BG);      /* the drawing sits 2 px lower; the loop trait goes under it (y 60..61) */
    if (le > ls) // loop seletion
        cv_rect((int32_t)(ls * 240u / (uint32_t)bars), 2, (int32_t)(le * 240u / (uint32_t)bars - ls * 240u / (uint32_t)bars), 58, UX_DARK_ALT);
    if (bars <= 32)
        for (i = 1; i < bars; i++) cv_rect( i * 240 / bars, 2, 1, 58, UX_MUTED);
    if (sq_p_run) {
        const int32_t x =  (int32_t)sq_p_pos * 239 / len;
        cv_rect(0, 2, x , 58, sq_p_rec ? UX_AMBER : UX_CELLS);
        cv_rect(x, 2, 2, 58, UX_AMBER);
    }

    for (i = 0; i < seq_cur.count; i++) { // display notes 
        uint32_t x = seq_cur.note[i].time * 239/len;
        uint32_t xlen = (seq_cur.note[i].time + seq_cur.note[i].duration ) * 239/len - x;
        uint32_t y = 2 + seq_cur.note[i].track * 14;
        cv_rect(x, y, xlen, 12, UX_MUTED);
    }

    {   
        if (le > ls)
            cv_rect((int32_t)(ls * 240u / (uint32_t)bars), 60, (int32_t)(le * 240u / (uint32_t)bars - ls * 240u / (uint32_t)bars), 2, UX_TEXT);
        //cv_rect((int32_t)(st * 240u / (uint32_t)bars), 2, 2, 58, UX_RED);
        uint32_t x = (int32_t)(st * 240u / (uint32_t)bars);
        for (i = -7u ; i <= 7; i++) { // triangle start/paste
            cv_line(x, 60, x+i, 68, UX_TEXT);
        }
    }

    {
        const uint32_t count = QUAD_ON ? NPARTS : (BI_ON ? 2u : 1u);
        int32_t i;
        char label[48];
        for (i = 0; i < (int32_t)count; i++) {
            const uint32_t p = (uint32_t)i;
            const int active = ((int32_t)p == (int32_t)cur_part);
            const uint16_t col = active ? UX_AMBER : UX_TEXT;
            const char *pname = active ? cur.name : (QUAD_ON ? quad_panel[p].cur.name : other.cur.name);
            const int32_t y = 76 + (i < 2u ? i : i-2u) * 20;
            char left[48], num[8];
            label[0] = 0;
            if (MULTI_ON) {
                int_text((int32_t)i + 1, num);
                text_cat(label, num);
                text_cat(label, ".");
            }
            text_cat(label, pname);
            ux_fit(left, sizeof left, label, &FONT_S, 110);
            ux_display_text(i < 2u ? 8 : 120, y, &FONT_S, left, col);
        }
    }
    text[0] = 0; text_cat(text, "FREE "); int_text((int32_t)seq_free(), n); text_cat(text, n);
    ux_display_text(190, 62, &FONT_XS, text, UX_MUTED);   /* 2 px lower, clear of the loop trait */
}

static void ux_voice(uint32_t row)     /* PLAY's voice rows: voice mode, unison and spread */
{
    char text[40];
    if(row==0) {
        value_text(S1P_PLAY_MODE,cur.values[S1P_PLAY_MODE],text);
        ux_big("VOICE MODE",text,cur.values[S1P_PORTA_TIME] ? "PORTAMENTO ON" : "PORTAMENTO OFF");
    } else {
        const int32_t count=clamp(cur.values[S1P_UNISON_VOICES],2,8);
        int32_t i;
        for(i=0;i<count;i++) cv_rect(120-count*12+i*24,22,12,24,cur.values[S1P_UNISON_ON]?UX_TEXT:UX_RULE);
        text[0]=0;text_cat(text,row==2?"PITCH / PHASE / PATCH POLY":"SPREAD / PITCH");
        ux_caption(cur.values[S1P_UNISON_ON] ? "UNISON ON" : "UNISON OFF", text);
    }
}

static void ux_global(void)
{
    char text[40];
    if (ui.row == GLOBAL_PART) {
        const char *name = QUAD_ON ? QUAD_NAME[cur_part] : BI_ON ? (cur_part ? "PART R" : "PART L") : "STANDARD PART";
        if (QUAD_ON) {
            char n[8];
            text[0] = 0;
            text_cat(text, "WITH PART ");
            int_text((int32_t)((cur_part ^ 2u) + 1u), n); text_cat(text, n);
            text_cat(text, ": ");
            int_text((int32_t)(set.voices + set.quad[cur_part ^ 2u].voices), n); text_cat(text, n);
            text_cat(text, "/6");
            ux_big(name, text, "OCT TAP: PART / HOLD: OCTAVE");
        } else ux_big(name, set.drone_replace ? "DRONE REPLACE" : "DRONE STACK",
                      BI_ON ? "OCT TAP: PART / HOLD: OCTAVE" : "OCT- / OCT+: KEYBOARD OCTAVE");
    } else if (ui.row == GLOBAL_MODE) {
        if (!MULTI_ON) ux_big("ONE SOUND", "STANDARD", "OMNI MIDI / ALL CHANNELS");
        else ux_big(QUAD_ON ? "FOUR PARTS" : "TWO PARTS", cell_value(X_LAYOUT) ? "STEREO" :
                    QUAD_ON ? "L 1+2 / R 3+4" : "L LEFT / R RIGHT",
                    !QUAD_ON && BI_LAYER ? "LAYER ON / NOTES PLAY BOTH" : "MODE OR ROUTING STOPS NOTES");
    } else if (ui.row == GLOBAL_CHANNELS) {
        if (!MULTI_ON) ux_big("STANDARD MIDI", "OMNI", "RECEIVES ON ALL 16 CHANNELS");
        else {
            const uint32_t count = QUAD_ON ? NPARTS : 2u;
            const uint8_t channels[NPARTS] = {cell_value(X_CHL), cell_value(X_CHR), set.quad_ch[2], set.quad_ch[3]};
            uint32_t shared = 0;
            for (uint32_t p = 0; p < count; p++)
                for (uint32_t q = p + 1u; q < count; q++)
                    if (channels[p] == channels[q]) shared = 1;
            ux_big("MIDI RECEIVE CHANNELS", shared ? "SHARED CHANNEL" : "CHANNELS 1-16",
                   shared ? "MATCHING PARTS RESPOND TOGETHER" : QUAD_ON ? "SYN1 SYN2 MIDI1 MIDI2" : "L / R");
        }
    } else if (ui.row == GLOBAL_SYSTEM) {
        int_text((int32_t)(ext_tempo ? ext_tempo : set.tempo), text);
        text_cat(text, " BPM");
        ux_big(ext_tempo ? "EXTERNAL MIDI CLOCK" : "INTERNAL CLOCK", text,
               ext_tempo ? "INT BPM USED WHEN CLOCK STOPS" : UX_LCD ? "GREEN LCD" : UX_GREEN ? "GREEN LED" : "NORD DISPLAY");
    } else {
        ux_display_text(8,2,&FONT_XS,"PROCESSOR",UX_MUTED);
        cv_rect(12,25,216,12,UX_RULE);cv_rect(12,25,clamp((int32_t)shown_cpu,0,100)*216/100,12,shown_cpu>85?UX_AMBER:UX_TEXT);
        if(ui.ux_last_id<S1_NPARAMS) {
            char n[8];text[0]=0;text_cat(text,"P");int_text(ui.ux_last_id,n);text_cat(text,n);
            text_cat(text," ");text_cat(text,ux_label(ui.ux_last_id));
        } else {text[0]=0;text_cat(text,"TURN A PARAMETER TO INSPECT RAW");}
        ux_caption(text,cpu_sheds ? "VOICE LIMIT" : "READ ONLY");
    }
}

static void ux_graph(void)
{
    cv_begin(240,80 + 24 + 16 -2 /*JSM*/,UX_BG);
    if(ui.page==0 && ui.row==0) ux_filter();
    else if(ui.page==0 && ui.row==1) {
        char tempo[16];int_text((int32_t)(ext_tempo?ext_tempo:set.tempo),tempo);
        ux_big(ext_tempo?"EXTERNAL CLOCK / BPM":"INTERNAL TEMPO / BPM",tempo,ext_tempo ?
            "INT BPM USED WHEN CLOCK STOPS" : cur.values[S1P_PLAY_MODE]==0?"POLYPHONIC":cur.values[S1P_PLAY_MODE]==1?"MONOPHONIC":"LEGATO");
    } else if(ui.page==1) ux_osc();
    else if(ui.page==2 && ui.row==0) ux_filter();
    else if(ui.page==2) ux_big("FILTER RESPONSE",cur.values[S1P_FILTER_VEL_SWITCH]?"VELOCITY ON":"VELOCITY OFF","KEY TRACK / SATURATION");
    else if(ui.page==3 && ui.row<2) ux_envelope((int)ui.row);
    else if(ui.page==3) ux_big("AMPLIFIER","GAIN / VELOCITY","OUTPUT LEVEL / PLAYING DYNAMICS");
    else if(ui.page==4) ux_lfo();
    else if(ui.page==5) ux_fx();
    else if(ui.page==6) ux_arp();
    else if(ui.page==PAGE_SEQ) ux_seq();
    else if(ui.page==0 && ui.row==5) ux_big("PATCH SETTINGS", "VARIATION / CATEGORY", "SAVE TO KEEP PATCH EDITS");
    else if(ui.page==0) ux_voice(ui.row-HOME_VOICE_ROW);
    else ux_global();
    cv_blit(0,42);
}

static int ux_motion(void)
{
    if(ui.page==PAGE_SEQ) return sq_p_run;
    if(ui.page==3 && ui.row<2) return ux_live.active || ux_live.stage[ui.row];
    if(ui.page==1 && ui.row>=4) return cur.values[S1P_MOD_ENV_ON] && ux_live.active;
    if(ui.page==4) return cur.values[ui.row>=2?S1P_LFO2_ON:S1P_LFO1_ON];
    return ui.page==6 && cur.values[S1P_ARP_ON] && ux_live.arp_total;
}

static int32_t vu_bar_width(float peak, int32_t max_w)
{
    const float norm = peak * OUT_GAIN;
    const float clamped = norm < 0.0f ? 0.0f : (norm > 1.0f ? 1.0f : norm);
    const float curved = clamped / (0.35f + 0.65f * clamped);
    const float full = 1.0f / (0.35f + 0.65f);
    return (int32_t)((curved / full) * (float)max_w + 0.5f);
}

static int32_t stereo_diff_width(float l, float r)
{
    const float diff = (r - l) * OUT_GAIN;
    const float clamped = diff < -1.0f ? -1.0f : (diff > 1.0f ? 1.0f : diff);
    const float mag = clamped < 0.0f ? -clamped : clamped;
    const float curved = mag / (0.35f + 0.65f * mag);
    const float full = 1.0f / (0.35f + 0.65f);
    const int32_t w = (int32_t)((curved / full) * 19.0f + 0.5f);
    return clamped < 0.0f ? -w : w;
}

static void ux_vumeter(void) // Top viewmeters, 2px
{
    const float l = ux_vu_l;
    const float r = ux_vu_r;
    const float peak = l > r ? l : r;
    const float hi_thresh = 0.75f / OUT_GAIN;
    const int32_t w = vu_bar_width(peak, 158);
    const int32_t diff = stereo_diff_width(l, r);

    ux_vu_l = 0.0f;
    ux_vu_r = 0.0f;

    cv_begin(240, 2, UX_BG);
    if (w > 0)
        cv_rect(0, 0, w, 2, peak < hi_thresh ? C_WHITE : C_HI);

    /* Jauge de séparation stéréo (x: 160..198, largeur 38, centre à 179) */
    cv_rect(160, 0, 38, 2, UX_RULE);
    if (diff > 0)
        cv_rect(179, 0, diff, 2, C_WHITE);
    else if (diff < 0)
        cv_rect(179 + diff, 0, -diff, 2, C_WHITE);

    cv_rect(200, 0, 40, 2, UX_RULE);
    cv_rect(200, 0, clamp((int32_t)shown_cpu, 0, 100) * 40 / 100, 2, shown_cpu > 85 ? UX_AMBER : UX_TEXT);
    cv_blit(0, 0);
}
static void ux_header(void)  // Top header
{
    char text[40], label[48], num[8];
    cv_begin(240, 38, UX_BG);

    index_text(cur_index, text);
    ux_display_text(6, 22, &FONT_S, text, UX_MUTED);
    ux_display_text(160, 0, &FONT_M, CATEGORY[set.category], UX_MUTED);

    label[0] = 0;
    if (MULTI_ON) {
        int_text((int32_t)cur_part + 1, num);
        text_cat(label, num);
        text_cat(label, ".");
    }
    text_cat(label, cur.name);

    ux_fit(text, sizeof text, label, &FONT_M, 154);
    ux_display_text(6, 0, &FONT_M, text, UX_TEXT);

    cv_blit(0, 2);
}

/* Only changed zones are transferred. Animation never repaints the knob strip or patch name. */
static uint32_t ux_cache[5];
static uint8_t ux_cache_valid;
static uint32_t ux_hash(uint32_t hash, uint32_t value) { return (hash^value)*16777619u; }

static void ux_module(void) // JSM subpage (row) line indicator
{
    uint32_t p = 240u / PAGES[ui.page].nrows, i;
    cv_begin(240, 2, UX_BG); // subpage (row) line indicator
    for (i = 0u; i < PAGES[ui.page].nrows; i++) cv_rect(p * i, 0, p-2, 2, UX_RULE);
    cv_rect(p * ui.row, 0, p-2, 2, UX_MUTED);
    cv_blit(0, 40);
}
static void ux_draw(uint32_t areas)
{
    uint32_t keys[5]={2166136261u,2166136261u,2166136261u,2166136261u,2166136261u},i;
    for(i=0;i<5;i++) keys[i]=ux_hash(ux_hash(ux_hash(ux_hash(ux_hash(ux_hash(keys[i],set.display),set.bi),other.index),set.quad_enabled),cur_part),set.quad_layout);
    keys[0]=ux_hash(ux_hash(ux_hash(keys[0],cur_index),set.category),cur_dirty);
    for(i=0;i<S1_NAME_LEN && cur.name[i];i++) keys[0]=ux_hash(keys[0],(uint8_t)cur.name[i]);
    for(i=1;i<4;i++) keys[i]=ux_hash(ux_hash(keys[i],ui.page),ui.row);
    keys[2]=ux_hash(keys[2],(uint32_t)(ui.ux_focus+1));
    keys[3]=ux_hash(keys[3],(uint32_t)(ui.ux_focus+1));
    const int message=plat_ms()<ui.msg_until && ui.msg_priority>0;
    keys[3]=ux_hash(keys[3],(uint32_t)message);
    if(message) for(i=0;i<32;i++) {
        keys[3]=ux_hash(keys[3],(uint8_t)ui.msg[0][i]);
        keys[3]=ux_hash(keys[3],(uint8_t)ui.msg[1][i]);
        keys[3]=ux_hash(keys[3],(uint8_t)ui.msg[2][i]);
    }
    keys[1]=ux_hash(keys[1],cur_index);
    keys[2]=ux_hash(keys[2],ui.ref_serial);
    for(i=0;i<S1_NPARAMS;i++) keys[2]=ux_hash(keys[2],(uint32_t)cur.values[i]);
    if(ux_motion()) keys[2]=ux_hash(keys[2],ux_live.sequence);
    if(ui.page==7 && ui.row==4)
        keys[2]=ux_hash(ux_hash(ux_hash(ux_hash(keys[2],shown_cpu),cpu_high),cpu_sheds),ui.ux_last_id);
    keys[2]=ux_hash(ux_hash(ux_hash(keys[2],ext_tempo?ext_tempo:set.tempo),cur_category),ui.status);
    keys[2]=ux_hash(keys[2],set.drone_replace);
    if(ui.page==PAGE_SEQ) {
        keys[2]=ux_hash(ux_hash(ux_hash(keys[2],sq_p_pos),(uint32_t)sq_p_run|(uint32_t)sq_p_rec<<1|(uint32_t)ui.seq_notice<<2),
            (uint32_t)sq_p_count|(uint32_t)sq_p_tcount[seq_track()&3u]<<16);
        keys[2]=ux_hash(ux_hash(ux_hash(keys[2],seq_ui_sel),seq_ui_bars[seq_ui_sel]),seq_ui_sig[seq_ui_sel]);
        keys[2]=ux_hash(ux_hash(ux_hash(keys[2],sq_loop_start),sq_loop_end),sq_start);
        keys[3]=ux_hash(keys[3],sq_p_bar);
    }
    keys[3]=ux_hash(ux_hash(keys[3],ui.ref_serial),ui.ux_last_id);
    keys[3]=ux_hash(keys[3],ext_tempo!=0);
    for(i=0;i<4;i++) {
        const uint32_t id=cell_at(ui.page, ui.row, i);
        if(id!=X_NONE) keys[3]=ux_hash(keys[3],(uint32_t)cell_value(id));
    }
    keys[4]=ux_hash(ux_hash(ux_hash(ux_hash(keys[4],shown_voices),shown_midi),set.octave),ui.status);
    keys[4]=ux_hash(ux_hash(ux_hash(keys[4],ext_tempo?ext_tempo:set.tempo),ext_tempo!=0),(uint32_t)set.voices<<8|set.voices_b);
    keys[4]=ux_hash(ux_hash(keys[4],set.drone_replace),cpu_sheds);
    for(i=0;i<5;i++) if((areas&(1u<<i)) && (!(ux_cache_valid&(1u<<i)) || ux_cache[i]!=keys[i])) {
        if(i==0) ux_header();else if(i==1) ux_module();else if(i==2) ux_graph();else if(i==3) ux_controls();else ux_status();
        ux_cache[i]=keys[i];ux_cache_valid|=(uint8_t)(1u<<i);
    }
}
