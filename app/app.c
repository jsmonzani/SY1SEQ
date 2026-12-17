/* SY1: the app. The engine (dsp/) plays in the audio interrupt; the main loop reads the panel, draws the screen,
 * keeps the patches and hands the engine its changes through a small queue. Part of the unity build
 * (base/device/unity.c, base/host/plat_host.c), after the platform: gfx.c and announce.c are in scope. */
#include "s1_synth.h"
#include "s1_patch.h"
#include "s1_fx.h"
#include "bank.h"
#include "s1_math.h"
#include "reverb.c"
static int ux_equal(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

#define SR 44100.0f
#define MAX_VOICES_DEFAULT 8             /* until measured on the FM-1; GLOBAL > VOICES changes it, an overload lowers it */
#define OUT_GAIN 1.0f /*2.0f*/                    /* one voice peaks near 0.2 of full scale, as Synth1's does */
//#define DELAY_LEN 32768u                 /* 0.74 s a side, 16-bit: 128 KiB of the pool (longer echoes play an octave shorter) */
#define DELAY_LEN 32u                 /*  JSM ultra small */
#define CHORUS_LEN 4096u

/* --------------------------------------------------------------- settings --- */
#define SET_MAGIC 0x53593131u            /* "SY11" */
enum { DISPLAY_NORD, DISPLAY_GREEN, DISPLAY_LCD, DISPLAY_COUNT };
#define SET_LEGACY_BYTES 12u
#define SET_V2_BYTES 16u                 /* 0.3: up to patch_b */
#define SET_V3_BYTES 20u                 /* up to octave_b */
#define SET_V4_BYTES 24u                 /* standard/bitimbral settings before QUAD */
typedef struct {
    uint16_t patch;
    int8_t octave;
    uint8_t voices, drone, category;
} quad_part_t;
typedef struct {
    uint32_t magic;
    uint16_t patch;                      /* the list's index: the built-in ones, then the user's slots */
    int8_t octave;                       /* -3 .. +3 */
    uint8_t voices;                      /* 1 .. S1_MAX_VOICES */
    uint16_t tempo;                      /* 30 .. 300 */
    uint8_t category, drone_replace;     /* uses the old reserved bytes: settings stay compatible. category: the
                                          * browser's, of the part the panel is on (category_b: the other part's) */
    uint8_t display;                     /* appended: old 12-byte settings migrate without losing patches */
    uint8_t bi;                          /* bit 0: Bitimbral, bits 1-2: legacy output, bit 3: panel on R */
    uint16_t patch_b;                    /* part R's patch (the list's index) */
    uint8_t ch_l, ch_r;                  /* appended again: the parts' MIDI channels in bitimbral, 1 .. 16 (0: 3 and 4) */
    uint8_t category_b;                  /* the browser's category of the part the panel is not on */
    int8_t octave_b;                     /* and that part's octave. Bitimbral: octave, voices, category and
                                          * drone_replace above are the part's the panel is on; these the other's */
    uint8_t voices_b, drone_b, spare[2]; /* spare[0]: category schema; spare[1]: layer in Split */
    uint8_t quad_enabled, quad_layout, quad_focus, quad_version;
    uint8_t quad_ch[4];                 /* Circuit Synth 1/2 and MIDI 1/2: 1,2,3,4 */
    quad_part_t quad[4];                /* separate patches/settings from standard and bitimbral */
} settings_t;
_Static_assert(sizeof(settings_t) <= 3840u, "settings_t exceeds ST_PAYLOAD_MAX"); // JSM
static settings_t set;
enum { LAY_SPLIT, LAY_STEREO, LAY_DOUBLE, LAY_COUNT };
#define BI_ON (set.bi & 1u)
#define BI_LAYOUT ((uint32_t)(set.bi >> 1) & 3u)
#define BI_AUDIO (BI_LAYOUT == LAY_SPLIT ? LAY_SPLIT : LAY_STEREO)
#define BI_LAYER (BI_LAYOUT == LAY_DOUBLE || (BI_LAYOUT == LAY_SPLIT && set.spare[1]))
#define CH_L (set.ch_l ? set.ch_l : 3u)   /* the Circuit Tracks' MIDI 1 */
#define QUAD_ON (set.quad_enabled != 0u)
#define MULTI_ON (QUAD_ON || BI_ON)
#define MODE_VALUE (QUAD_ON ? 2 : (int)BI_ON)
#define CH_R (set.ch_r ? set.ch_r : 4u)   /* and MIDI 2 */

static void settings_defaults(void)
{
    set = (settings_t){0};
    set.magic = SET_MAGIC;
    set.patch = 0;
    set.octave = 0;
    set.voices = MAX_VOICES_DEFAULT;
    set.tempo = 120;
    set.category = CAT_ALL;
    set.drone_replace = 0;
    set.spare[0] = CAT_COUNT;
}

/* ----------------------------------------------------------------- engine --- */
#define NPARTS 4u
//#define DELAY_LEN_B 16384u
//#define QUAD_DELAY_LEN 8192u            /* 0.186 s per side, four independent stereo delays */
#define DELAY_LEN_B 16u
#define QUAD_DELAY_LEN 8u            /* JSM ultra small */
#define QUAD_CORE_VOICES 8u             /* parts 1+3 on core 0; 2+4 on core 1 */
static s1_synth synth, synth_b, synth_c, synth_d;
static s1_synth *const PART[NPARTS] = {&synth, &synth_b, &synth_c, &synth_d};
/* Only the audio interrupt switches this arena, with both cores idle. Legacy modes retain their exact buffers. */
static union {
    struct {
        int16_t delay[2u * DELAY_LEN], delay_b[2u * DELAY_LEN_B];
        float chorus[2u * CHORUS_LEN], chorus_b[2u * CHORUS_LEN];
    } legacy;
    struct {
        int16_t delay[NPARTS][2u * QUAD_DELAY_LEN];
        float chorus[NPARTS][2u * CHORUS_LEN];
    } quad;
} fx_arena PLAT_POOL;
#define legacy_delay (fx_arena.legacy.delay)
#define delay_buf_b (fx_arena.legacy.delay_b)
#define legacy_chorus (fx_arena.legacy.chorus)
#define chorus_buf_b (fx_arena.legacy.chorus_b)
static float buf_l[APP_BLOCK], buf_r[APP_BLOCK], buf2_l[APP_BLOCK], buf2_r[APP_BLOCK];
static float buf3_l[APP_BLOCK], buf3_r[APP_BLOCK], buf4_l[APP_BLOCK], buf4_r[APP_BLOCK];
static float *const PART_L[NPARTS] = {buf_l, buf2_l, buf3_l, buf4_l};
static float *const PART_R[NPARTS] = {buf_r, buf2_r, buf3_r, buf4_r};
static volatile uint8_t w_ch[NPARTS] = {2, 3, 2, 3};
static volatile uint8_t w_bi, w_quad, w_layout, w_focus, w_limit[NPARTS], w_drone[NPARTS];
static volatile uint8_t w_layer;
static uint8_t a_bi, a_quad, a_layout, a_layer, a_ch[NPARTS];
static volatile uint8_t ux_refocus;
static uint32_t dual_jobs, dual_self;
static uint32_t audio_parts(void) { return a_quad ? NPARTS : a_bi ? 2u : 1u; }
static void part_b_job(uint32_t m)
{
    s1_render(&synth_b, buf2_l, buf2_r, (int)m);
    if (a_quad) s1_render(&synth_d, buf4_l, buf4_r, (int)m);
}
static void quad_defaults(void);
static void quad_focus(uint32_t part);
static void quad_enter(void);
static void quad_leave(void);
static void quad_sync(void);
static int settings_save(void);
static void queue_mode_patches(void);
static float gain_now;
#include "ui/live.h"

/* main loop -> audio interrupt: a ring of small events, and a whole patch at a time */
enum { EV_NOTE_ON, EV_NOTE_OFF, EV_PARAM, EV_PANIC, EV_TEMPO, EV_VOICES, EV_HOLD, EV_DRONE_MODE, EV_MODE, EV_CHANNEL, EV_SEQ };   /* bits 6..7: part 0..3 */
typedef struct { uint8_t type, a; int16_t b; } ev_t;
static ev_t evq[64];
static volatile uint32_t ev_w, ev_r;
static volatile uint8_t ev_overflow;
static int32_t patch_next[NPARTS][S1_NPARAMS];
static volatile uint8_t patch_ready[NPARTS];
static volatile int32_t want_program[NPARTS] = {-1, -1, -1, -1};   /* a program change from MIDI per part, for the main loop */
static volatile uint32_t ext_tempo;          /* MIDI clock's tempo, 0 none yet */
static volatile uint8_t shed;                /* the render ran out of time: the main loop lowers the voices */
static volatile uint32_t midi_notes;         /* notes in from MIDI (the screen's activity mark) */
static uint32_t clk_n;
static uint64_t clk_t0, clk_last;
static uint8_t clk_live;                 /* clocks are coming in: the arpeggiators step on them */
static volatile float ux_vu_l, ux_vu_r; // JSM vu-meter values


static uint8_t cur_part;                 /* the part the panel is on: 0 L, 1 R (always L in standard mode) */
static void ev_push_to(uint32_t part, uint32_t type, uint32_t a, int32_t b);
static void ev_push(uint32_t type, uint32_t a, int32_t b) { ev_push_to(cur_part, type, a, b); }
static void ev_push_to(uint32_t part, uint32_t type, uint32_t a, int32_t b)
{
    const uint32_t w = ev_w;
    if (w - ev_r >= 64u) {
        ev_overflow = 1;                 /* a dropped note-off must never leave a latched sound */
        return;
    }
    evq[w & 63u].type = (uint8_t)(type | part << 6);
    evq[w & 63u].a = (uint8_t)a;
    evq[w & 63u].b = (int16_t)b;
    ev_w = w + 1u;
}
#include "seq.h"

/* --------------------------------------------- the Circuit's eight knobs --- */
/* In bitimbral the Circuit Tracks' macro knobs (its factory MIDI template: these controllers) each move the part's
 * parameters that match the knob's label. The knob in its middle (64) is the patch as loaded or edited; either way
 * from there adds to it, gliding, so a knob far from where the sound is does not jump. A new patch starts from the
 * middle again. Audio interrupt, but macro_param: the main loop's popup uses it too. */
#define NMACRO 8u
typedef struct { uint8_t id; int8_t depth; } mtarget_t;   /* depth: knob units at the knob's end, from its middle */
/* Circuit Tracks' default MIDI template, in physical knob order: 5..8 send 71, 74, 12, 13 (measured on a Circuit
 * Tracks, 2026-11-21; its MIDI tracks send these on their own channels, 3 and 4 by default). */
static const uint8_t MACRO_CC[NMACRO] = {1, 2, 5, 11, 71, 74, 12, 13};
static const char *const MACRO_NAME[NMACRO] = {"OSCILLATOR", "OSC MOD", "AMP ENV", "FILTER ENV", "FILTER FREQ",
                                               "RESONANCE", "MODULATION", "FX"};
static const mtarget_t MACRO[NMACRO][2] = {
    {{S1P_OSC_MIX, 64}, {255, 0}},                       /* OSCILLATOR   the two oscillators' balance */
    {{S1P_OSC1_DETUNE, 64}, {S1P_OSC2_FINE, 24}},        /* OSC MOD      the detuned copies, osc 2 a little off */
    {{S1P_AMP_RELEASE, 64}, {S1P_AMP_DECAY, 48}},        /* AMP ENV      release and decay; the attack stays */
    {{S1P_FILTER_AMOUNT, 64}, {S1P_FILTER_DECAY, 32}},   /* FILTER ENV   its amount, and its decay a little */
    {{S1P_FILTER_FREQ, 64}, {255, 0}},                   /* FILTER FREQ  cutoff */
    {{S1P_FILTER_RES, 64}, {255, 0}},                    /* RESONANCE */
    {{S1P_LFO1_DEPTH, 64}, {255, 0}},                    /* MODULATION   LFO 1's depth (switched on above the middle) */
    {{S1P_DELAY_DRY_WET, 64}, {255, 0}},                 /* FX           the delay's level (switched on above the middle) */
};
static const uint8_t MACRO_ON[NMACRO] = {255, 255, 255, 255, 255, 255, S1P_LFO1_ON, S1P_DELAY_ON};
static struct {
    int32_t base[S1_NPARAMS];            /* the patch with the panel's edits: what the knobs add to */
    float pos[NMACRO];                   /* where each knob is now, gliding to target */
    uint8_t target[NMACRO];
    uint8_t live;                        /* the knobs still gliding */
} mac[NPARTS];
static volatile uint32_t macro_seen;     /* the last knob the Circuit moved: a count << 8 | part << 3 | knob */

static int32_t macro_param(const int32_t *base, uint32_t m, uint32_t k, float pos)
{
    const mtarget_t t = MACRO[m][k];
    const float d = (pos - 64.0f) * (float)t.depth * (1.0f / 64.0f);
    return clamp(base[t.id] + (int32_t)(d + (d < 0.0f ? -0.5f : 0.5f)), s1_param_min[t.id], s1_param_max[t.id]);
}

static void macro_apply(uint32_t p, uint32_t m)
{
    uint32_t k;
    for (k = 0; k < 2u; k++)
        if (MACRO[m][k].id != 255u) {
            const int32_t v = macro_param(mac[p].base, m, k, mac[p].pos[m]);
            if (s1_get_param(PART[p], MACRO[m][k].id) != v)
                s1_set_param(PART[p], MACRO[m][k].id, v);
        }
    if (MACRO_ON[m] != 255u) {
        const int32_t v = mac[p].pos[m] > 64.5f ? 1 : mac[p].base[MACRO_ON[m]];
        if (s1_get_param(PART[p], MACRO_ON[m]) != v)
            s1_set_param(PART[p], MACRO_ON[m], v);
    }
}

static void macro_patch(uint32_t p, const int32_t *values)   /* a new patch: the knobs count from their middle again */
{
    uint32_t i;
    for (i = 0; i < S1_NPARAMS; i++)
        mac[p].base[i] = values[i];
    for (i = 0; i < NMACRO; i++) {
        mac[p].pos[i] = 64.0f;
        mac[p].target[i] = 64;
    }
    mac[p].live = 0;
}

static void macro_param_set(uint32_t p, uint32_t id, int32_t v)   /* the panel's edit: the knobs add to the new value */
{
    uint32_t m;
    mac[p].base[id] = v;
    s1_set_param(PART[p], (int)id, v);
    for (m = 0; m < NMACRO; m++)
        if ((MACRO[m][0].id == id || MACRO[m][1].id == id || MACRO_ON[m] == id) && mac[p].pos[m] != 64.0f)
            macro_apply(p, m);
}

static int macro_cc(uint32_t p, uint32_t cc, uint32_t value)   /* 1: one of the eight knobs */
{
    uint32_t m;
    for (m = 0; m < NMACRO; m++)
        if ((a_quad && p < 2u ? 80u + m : MACRO_CC[m]) == cc) {
            mac[p].target[m] = (uint8_t)value;
            mac[p].live |= (uint8_t)(1u << m);
            macro_seen = ((macro_seen >> 8) + 1u) << 8 | p << 3 | m;
            return 1;
        }
    return 0;
}

static void macro_run(uint32_t p, uint32_t frames)
{
    /* Keep the knob's roughly 0.12 s full sweep independent of the audio buffer size. */
    const float step = (6.0f / 256.0f) * (float)frames;
    uint32_t m;
    for (m = 0; m < NMACRO && mac[p].live; m++)
        if (mac[p].live & (1u << m)) {
            const float d = (float)mac[p].target[m] - mac[p].pos[m];
            if (d >= -step && d <= step) {
                mac[p].pos[m] = (float)mac[p].target[m];
                mac[p].live &= (uint8_t)~(1u << m);
            } else
                mac[p].pos[m] += d < 0.0f ? -step : step;
            macro_apply(p, m);
        }
}

static void macro_release(void)          /* standard again: both parts as their patches are */
{
    uint32_t p, m;
    for (p = 0; p < NPARTS; p++) {
        for (m = 0; m < NMACRO; m++) {
            mac[p].pos[m] = 64.0f;
            mac[p].target[m] = 64;
            macro_apply(p, m);
        }
        mac[p].live = 0;
    }
}

static void all_off(void)
{
    for (uint32_t p = 0; p < NPARTS; p++) s1_all_notes_off(PART[p], 1);
}

static void mode_take(void)              /* audio interrupt: the mode as the main loop has it; nothing sounds across it */
{
    all_off();
    if (a_quad != w_quad) {
        for (uint32_t p = 0; p < NPARTS; p++) {
            s1_synth *S = PART[p];
            S->cfg.delay_buf = w_quad ? fx_arena.quad.delay[p] : p == 0 ? legacy_delay : p == 1 ? delay_buf_b : 0;
            S->cfg.delay_len = w_quad ? QUAD_DELAY_LEN : p == 0 ? DELAY_LEN : p == 1 ? DELAY_LEN_B : 0;
            S->cfg.chorus_buf = w_quad ? fx_arena.quad.chorus[p] : p == 0 ? legacy_chorus : p == 1 ? chorus_buf_b : 0;
            S->cfg.chorus_len = CHORUS_LEN;
            S->cfg.max_voices = w_limit[p];
            S->drone_replace = w_drone[p];
            S->dirty = 1;
        }
        for (uint32_t p = 0; p < NPARTS; p++) s1_fx_reset(PART[p]);
        macro_release();
    }
    if (a_bi && !w_bi) {
        s1_fx_reset(&synth_b);           /* no echo of this session when R comes back */
        macro_release();
    }
    a_bi = w_bi;
    a_quad = w_quad;
    a_layout = w_layout;
    a_layer = w_layer;
    for (uint32_t p = 0; p < NPARTS; p++) a_ch[p] = w_ch[p];
}

static void ux_restart(void)             /* audio interrupt: the live view follows another patch or part */
{
    ux_track = -1;
    ux_track_age = 0;
    ux_audio_frames = 2940u;
    ux_render_generation = ux_wanted_generation;
}

static void events(void)                 /* audio interrupt */
{
    uint32_t p;
    for (p = 0; p < NPARTS; p++)
        if (patch_ready[p]) {
            s1_set_patch(PART[p], patch_next[p]);
            macro_patch(p, patch_next[p]);
            if (p == w_focus)
                ux_restart();
            patch_ready[p] = 0;
        }
    if (ux_refocus) {
        ux_refocus = 0;
        ux_restart();
    }
    if (ev_overflow) {
        ev_r = ev_w;
        ev_overflow = 0;
        mode_take();
        return;
    }
    while (ev_r != ev_w) {
        const ev_t e = evq[ev_r & 63u];
        s1_synth *const part = PART[e.type >> 6];
        ev_r++;
        switch (e.type & 0x3Fu) {
        case EV_NOTE_ON: s1_note_on(part, e.a, e.b); seq_rec_on(e.type >> 6, e.a, (uint32_t)e.b); break;
        case EV_NOTE_OFF: s1_note_off(part, e.a); seq_rec_off(e.type >> 6, e.a); break;
        case EV_SEQ: seq_command(e.a, e.b); break;
        case EV_PARAM: macro_param_set(e.type >> 6, e.a, e.b); break;
        case EV_PANIC: all_off(); break;
        case EV_TEMPO:
            if (!clk_live)
                for (p = 0; p < NPARTS; p++) s1_set_tempo(PART[p], (float)e.b);
            break;
        case EV_HOLD: s1_set_hold(part, e.b); break;
        case EV_DRONE_MODE: part->drone_replace = (uint8_t)e.b; break;
        case EV_MODE: mode_take(); break;
        case EV_CHANNEL:
            if (a_ch[e.type >> 6] == e.a) break;
            a_ch[e.type >> 6] = e.a;
            if (a_bi && a_layer) all_off();   /* notes on either channel belong to both parts */
            else s1_all_notes_off(part, 1);
            break;
        case EV_VOICES:
            s1_all_notes_off(part, 1);
            part->cfg.max_voices = clamp(e.b, 1, S1_MAX_VOICES);
            break;
        }
    }
}

static void midi_event(uint32_t pkt)
{
    const uint32_t st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu;
    const uint32_t ch = st & 0x0Fu, kind = st & 0xF0u, note = kind == 0x90u || kind == 0x80u;
    uint32_t mask = 1u, p;
    if (a_bi || a_quad) {
        mask = 0;
        for (p = 0; p < audio_parts(); p++)
            if (ch == a_ch[p]) mask |= 1u << p;
        if (mask && note && a_bi && a_layer) mask = 3u;
    }
    if (st < 0xF0u) {
        for (p = 0; p < audio_parts(); p++) {
            s1_synth *const part = PART[p];
            if (!(mask & (1u << p)))
                continue;
            switch (kind) {
            case 0x90u:
                if (d2) {
                    s1_note_on(part, (int)d1, (int)d2);
                    seq_rec_on(p, d1, d2);
                    midi_notes++;
                    break;
                }
                /* fall through */
            case 0x80u: s1_note_off(part, (int)d1); seq_rec_off(p, d1); break;
            case 0xB0u:
                if ((!a_bi && !a_quad) || !macro_cc(p, d1, d2))
                    s1_control_change(part, (int)d1, (int)d2);
                break;
            case 0xC0u: want_program[p] = (int32_t)d1; break;
            case 0xD0u: s1_pressure(part, (int)d1); break;
            case 0xE0u: s1_pitch_bend(part, (int)(d1 | d2 << 7)); break;
            default: break;
            }
        }
        return;
    }
    if (st == 0xF8u) {           /* MIDI clock: the tempo over each quarter note (24 ticks) */
        clk_last = synth.now;
        clk_live = 1;
        if (clk_n == 0u)
            clk_t0 = synth.now;
        else if (clk_n == 24u) {
            const uint32_t span = (uint32_t)(synth.now - clk_t0);
            if (span > 4000u && span < 100000u) {
                const float exact = 60.0f * SR / (float)span;
                const uint32_t bpm = (uint32_t)(exact + 0.5f);
                if (bpm != ext_tempo) {
                    ext_tempo = bpm;     /* (the screen's; the delay and LFOs follow the whole number too) */
                    for (p = 0; p < NPARTS; p++) s1_set_tempo(PART[p], (float)bpm);
                }
            }
            clk_t0 = synth.now;
            clk_n = 0u;
        }
        clk_n++;
        /* Silent parts still follow the transport so a mode switch joins the same grid. */
        for (p = 0; p < NPARTS; p++) s1_clock(PART[p], S1_CLOCK_TICK);
    } else if (st == 0xFAu || st == 0xFCu) {
        clk_n = 0u;
        if (st == 0xFAu) {       /* Start: the arpeggiators' patterns from the top, on the bar */
            for (p = 0; p < NPARTS; p++) s1_clock(PART[p], S1_CLOCK_START);
        }
        if (st == 0xFCu)
            all_off();
    }
}

static void clock_timeout(void)
{
    if (clk_live && synth.now - clk_last > 88200u) {  /* unplugged clock: return to the internal tempo */
        ext_tempo = 0;
        clk_live = 0;
        clk_n = 0;
        for (uint32_t p = 0; p < NPARTS; p++) {
            s1_set_tempo(PART[p], (float)set.tempo);
            s1_clock(PART[p], S1_CLOCK_OFF);
        }
    }
}

/* the output's ceiling: straight up to 0.75 of full scale, then bending toward 1 (a big chord is squeezed, not cut) */
static inline float soft(float x)
{
    const float a = x < 0.0f ? -x : x;
    float y;
    if (a <= 0.75f)
        return x;
    y = 1.0f - 0.0625f / (a - 0.5f);
    return x < 0.0f ? -y : y;
}

/* Render between MIDI events. Both parts finish this span before the next event is applied. */
static void render_span(int32_t *lr, uint32_t m, float step)
{
    uint32_t i;
    const int two = a_bi || a_quad, on2 = two && plat_cpu2_on() && plat_cpu2_run(part_b_job, m);
    s1_render(&synth, buf_l, buf_r, (int)m);
    if (a_quad) s1_render(&synth_c, buf3_l, buf3_r, (int)m);
    if (two) {
        if (!on2 || plat_cpu2_wait() != 0) {
            part_b_job(m);           /* one core, or the second dropped the job */
            dual_self++;
        } else
            dual_jobs++;
    }
    for (i = 0; i < m; i++) {
        /* SPLIT: L on the left only, R on the right only, each part summed to mono; else both in stereo */
        float l = !two ? buf_l[i] : a_layout == LAY_SPLIT ? 0.5f * (buf_l[i] + buf_r[i]) : buf_l[i] + buf2_l[i];
        float r = !two ? buf_r[i] : a_layout == LAY_SPLIT ? 0.5f * (buf2_l[i] + buf2_r[i]) : buf_r[i] + buf2_r[i];
        if (a_quad) {
            if (a_layout == LAY_SPLIT) {
                l = 0.5f * (buf_l[i] + buf_r[i] + buf2_l[i] + buf2_r[i]);
                r = 0.5f * (buf3_l[i] + buf3_r[i] + buf4_l[i] + buf4_r[i]);
            } else {
                l = buf_l[i] + buf2_l[i] + buf3_l[i] + buf4_l[i];
                r = buf_r[i] + buf2_r[i] + buf3_r[i] + buf4_r[i];
            }

        }
        /* Reverb globale alimentée uniquement par le canal gauche l */
        {
            const float rev_mix = 0.50f; /* niveau wet de test (0.0f à 1.0f) */
            float rev_l = 0.0f;
            float rev_r = 0.0f;
            reverb(0.5f * (l + r), &rev_l, &rev_r);
            l += rev_l * rev_mix;
            r += rev_r * rev_mix;
        }
        { // JSM metronome
            const float m_sig = metro_sample();
            l += m_sig;
            r += m_sig;
        }        
        gain_now += step;
        lr[2u * i] = (int32_t)(soft(l * OUT_GAIN) * gain_now);
        lr[2u * i + 1u] = (int32_t)(soft(r * OUT_GAIN) * gain_now);
        { // JSM vu-meter values
            const float al = l < 0.0f ? -l : l;
            const float ar = r < 0.0f ? -r : r;
            if (al > ux_vu_l) ux_vu_l = al;
            if (ar > ux_vu_r) ux_vu_r = ar;
        }
    }
    
}

#if FM1B_MIDI_STAMP
typedef struct {
    uint32_t notes, releases, clocks, last_clock;
    uint32_t max_clock_gap, long_clock_gaps, max_age, overdue, future;
} midi_timing_t;
/* Cumulative from boot. The render is the sole writer; each log field is a 32-bit read. */
static volatile midi_timing_t usb_timing, trs_timing;

static void midi_timing_receive(int port, uint32_t packet, uint32_t stamp, int32_t age, int overdue)
{
    volatile midi_timing_t *const timing = port == PORT_TRS ? &trs_timing : port == PORT_USB ? &usb_timing : 0;
    if (!timing) return;
    const uint32_t status = (packet >> 8) & 0xffu;
    switch (status >> 4) {
    case 9:
        if (packet >> 24 & 0x7fu) { timing->notes++; break; }
        /* Velocity-zero note-on is a note release. */
        /* fall through */
    case 8: timing->releases++; break;
    }
    if (status == 0xf8u) {
        if (timing->clocks) {
            const uint32_t gap = stamp - timing->last_clock;
            if (gap > 2000000u * PLAT_TICKS_PER_US) timing->long_clock_gaps++;
            else if (gap > timing->max_clock_gap) timing->max_clock_gap = gap;
        }
        timing->last_clock = stamp;
        timing->clocks++;
    }
    if (age < 0) timing->future++;
    else {
        if ((uint32_t)age > timing->max_age) timing->max_age = (uint32_t)age;
        if (overdue) timing->overdue++;
    }
}

static uint32_t midi_offset(uint32_t end_ticks, uint32_t n, uint32_t packet, int port)
{
    /* Replay the previous block's arrivals. Subtract first so 24 MHz clock wrap is harmless. */
    const uint32_t stamp = plat_midi_in_t24(), age = end_ticks - stamp;
    const uint32_t frames_ago = (uint32_t)((float)age * (SR / (PLAT_TICKS_PER_US * 1000000.0f)) + 0.5f);
    midi_timing_receive(port, packet, stamp, (int32_t)age, frames_ago > n);
    return frames_ago < n ? (n - frames_ago) / S1_CHUNK * S1_CHUNK : 0;
}
#endif

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
#if FM1B_MIDI_STAMP
    const uint32_t end_ticks = plat_ticks24();
#endif
    const float gain = (float)master_q12 * (1.0f / 4096.0f) * 8388607.0f;
    const float step = n ? (gain - gain_now) / (float)n : 0.0f;
    uint32_t pkt, pos = 0;
    int port, pending;
    events();
    seq_run(n);                          /* the sequencer's clock, by this block's frames */
    pending = plat_midi_in(&pkt, &port);
    for (;;) {
#if FM1B_MIDI_STAMP
        const uint32_t at = pending ? midi_offset(end_ticks, n, pkt, port) : n;
#else
        const uint32_t at = pending ? 0 : n;
#endif
        if (pos < at) {
            if (!pos) {
                clock_timeout();
                for (uint32_t p = 0; p < audio_parts(); p++) macro_run(p, n);
            }
            while (pos < at) {
                const uint32_t m = at - pos < APP_BLOCK ? at - pos : APP_BLOCK;
                render_span(lr + 2u * pos, m, step);
                pos += m;
            }
        }
        if (!pending)
            break;
        midi_event(pkt);                 /* keep wire order for simultaneous or overdue events */
        pending = plat_midi_in(&pkt, &port);
    }
    gain_now = gain;
    ux_publish(n);
}

void app_panic(void)
{
    all_off();
    gain_now = 0.0f;
}

void app_overload(void) { shed = 1; }

/* ---------------------------------------------------------------- patches --- */
static struct {
    char msg[3][24];
    uint32_t msg_until;
    uint32_t keys, btn;
    uint8_t held_note[NKEYS];            /* the note each held key started (the octave may change under it) */
    uint32_t page, row;
    uint32_t arp_ms;
    uint8_t arp_down;                   /* tap toggles; hold opens/advances the settings page */
    uint8_t held_ch[NKEYS];             /* keep note-off on its original outgoing MIDI channel */
    uint8_t held_part[NKEYS];            /* the parts each held key plays (bit 0 L, bit 1 R) */
    uint32_t oct_ms;                     /* OCT- / OCT+: when the gesture began */
    uint8_t oct_used;                    /* it has acted (both: the mode; bitimbral, held: the octave) */
    int8_t oct_step;                     /* the octave step it made, taken back when the other OCT follows */
    uint8_t status;
    uint8_t redraw;
    int8_t ux_focus;
    uint8_t ux_page, ux_row, ux_rows[9], ux_last_id;   /* one row per page, SEQ included */
    uint8_t rec_down, seq_notice;        /* REC held: 1 pressed, 2 track cleared, 3 sequence cleared; the status line's notice */
    uint32_t rec_ms, seq_until;
    uint8_t msg_priority;
    uint32_t ref_serial;
    uint8_t seq_key_hint, seq_used;      /* SEQ held: a key was used with it (so releasing it changes nothing) */
    uint32_t seq_ms;                     /* when SEQ was pressed */
} ui;

enum { UX_HEAD = 1, UX_BAR = 2, UX_GRAPH = 4, UX_CELLS = 8, UX_FOOT = 16, UX_ALL = 31 };
static uint32_t shown_voices, shown_cpu, shown_midi;
static uint32_t cpu_high, cpu_sheds;

static s1_patch cur;                     /* the patch playing, with the player's edits */
static uint32_t cur_index;
static uint8_t cur_dirty, set_dirty;
static uint8_t cur_category;
static int32_t saved_values[S1_NPARAMS];
static uint8_t saved_category;
static char saved_name[S1_NAME_LEN];

/* Small offsets in Synth1 parameter units keep each variation close to the starting sound. */
static const struct { uint8_t id, radius; } variation_params[] = {
    {S1P_OSC_MIX, 12}, {S1P_OSC_PULSE_WIDTH, 10}, {S1P_FILTER_FREQ, 18},
    {S1P_FILTER_RES, 8}, {S1P_FILTER_AMOUNT, 10}, {S1P_FILTER_DECAY, 10},
    {S1P_AMP_ATTACK, 5}, {S1P_AMP_RELEASE, 8}
};
enum { VARIATION_COUNT = 8, VARIATION_PARAMS = sizeof variation_params / sizeof variation_params[0] };
typedef struct {
    uint8_t position, base[VARIATION_PARAMS];
    uint32_t seed;
} variation_t;
static variation_t variations[NPARTS];

static void patch_reference(void)
{
    uint32_t i;
    variations[cur_part].position = 0;
    variations[cur_part].seed = 0;
    for (i = 0; i < S1_NPARAMS; i++) saved_values[i] = cur.values[i];
    for (i = 0; i < S1_NAME_LEN; i++) saved_name[i] = cur.name[i];
    saved_category = cur_category;
    ui.ref_serial++;
    cur_dirty = 0;
}

/* The other part's patch, as the main loop keeps it. The names above (cur, cur_index ..) are always the part the
 * panel is on; part_swap exchanges the two. */
static struct {
    s1_patch cur;
    uint32_t index;
    uint32_t page, row;                  /* where the panel was on it */
    uint8_t ux_rows[9];
    uint8_t dirty, category, saved_category;
    int32_t saved_values[S1_NPARAMS];
    char saved_name[S1_NAME_LEN];
} other;

static void ux_live_reset(void)
{
    uint32_t j;
    ui.ux_focus = -1;
    ux_live.active = 0;
    ux_live.stage[0] = ux_live.stage[1] = ux_live.stage[2] = 0;
    ux_live.sequence = ux_audio.sequence;
    for (j = 0; j < 32; j++) ux_lfo_history[0][j] = ux_lfo_history[1][j] = 0;
    ux_lfo_position = 0;
}

static void part_swap(void)
{
    uint32_t i;
    const s1_patch p = cur;
    const uint32_t index = cur_index;
    const uint8_t dirty = cur_dirty, category = cur_category, sc = saved_category;
    cur = other.cur; other.cur = p;
    cur_index = other.index; other.index = index;
    cur_dirty = other.dirty; other.dirty = dirty;
    cur_category = other.category; other.category = category;
    saved_category = other.saved_category; other.saved_category = sc;
    for (i = 0; i < S1_NPARAMS; i++) {
        const int32_t v = saved_values[i];
        saved_values[i] = other.saved_values[i]; other.saved_values[i] = v;
    }
    for (i = 0; i < S1_NAME_LEN; i++) {
        const char c = saved_name[i];
        saved_name[i] = other.saved_name[i]; other.saved_name[i] = c;
    }
    {                                    /* each part is a synth of its own: its browser's category, octave, voice
                                          * limit, drone mode and the page the panel was on. The tempo is shared */
        const uint8_t c = set.category, v = set.voices, dr = set.drone_replace;
        const int8_t o = set.octave;
        const uint32_t page = ui.page, row = ui.row;
        set.category = set.category_b; set.category_b = c;
        set.voices = set.voices_b; set.voices_b = v;
        set.drone_replace = set.drone_b; set.drone_b = dr;
        set.octave = set.octave_b; set.octave_b = o;
        ui.page = other.page; other.page = page;
        ui.row = other.row; other.row = row;
        for (i = 0; i < 9u; i++) {
            const uint8_t r = ui.ux_rows[i];
            ui.ux_rows[i] = other.ux_rows[i]; other.ux_rows[i] = r;
        }
    }
    cur_part ^= 1u;
    w_focus = cur_part;
    ui.ref_serial++;
    ux_live_reset();
    ux_wanted_generation++;
    ux_refocus = 1;
    ui.redraw = UX_ALL;
}

static void refresh_dirty(void)
{
    uint32_t i;
    cur_dirty = cur_category != saved_category || !ux_equal(cur.name, saved_name);
    for (i = 0; i < S1_NPARAMS && !cur_dirty; i++) cur_dirty = cur.values[i] != saved_values[i];
}

static uint32_t list_count(void) { return FACTORY500_END; }
static int list_has(uint32_t i) { return i < NFACT || factory500_has(i) || (user_index(i) && bank_used(i - NFACT)); }

static uint8_t patch_category(uint32_t i)
{
    return i < NFACT ? category_guess(FACT[i].name) : factory500_has(i) ?
        FACTORY500[i - FACTORY500_BASE][2] : bank_category[i - NFACT];
}

static int category_matches(uint32_t i)
{
    return list_has(i) && (set.category == CAT_ALL ||
        (set.category == CAT_USER ? user_index(i) : set.category == CAT_FACTORY ? factory500_has(i) : patch_category(i) == set.category));
}

static void to_engine(void)
{
    uint32_t i;
    patch_ready[cur_part] = 0;           /* the interrupt leaves a half-written patch alone */
    for (i = 0; i < S1_NPARAMS; i++)
        patch_next[cur_part][i] = cur.values[i];
    ux_wanted_generation++;
    patch_ready[cur_part] = 1;
}

static void patch_select(uint32_t i)
{
    seq_cmd(SQC_CLOSE, 0);               /* the notes still held in the sequence end here */
    if (i >= list_count() || !list_has(i))
        i = 0;
    if (i < NFACT)
        fact_load(i, &cur);
    else if (factory500_has(i))
        bank_decode(FACTORY500[i - FACTORY500_BASE], &cur);
    else
        bank_load(i - NFACT, &cur);
    cur_index = i;
    cur_category = patch_category(i);
    if (!category_matches(i)) {
        set.category = CAT_ALL;          /* a MIDI program change stays reachable in the browser */
        set_dirty = 1;
    }
    patch_reference();
    ux_live_reset();
    {
        uint16_t *const kept = QUAD_ON ? &set.quad[cur_part].patch : cur_part ? &set.patch_b : &set.patch;
        if (*kept != i) {
            *kept = (uint16_t)i;
            set_dirty = 1;
        }
    }
    to_engine();
    ui.redraw = UX_ALL;
}

static void patch_step(int32_t d)        /* to the next patch that exists, d of them on, round the ends */
{
    const uint32_t n = list_count();
    uint32_t i = cur_index;
    int32_t left = d < 0 ? -d : d;
    while (left > 0) {
        uint32_t tried = 0;
        do {
            i = d > 0 ? (i + 1u) % n : (i + n - 1u) % n;
            tried++;
        } while (!category_matches(i) && tried < n);
        if (!category_matches(i)) {
            set.category = CAT_ALL;      /* the manager may have removed the last matching sound */
            set_dirty = 1;
            continue;
        }
        left--;
    }
    if (i != cur_index)
        patch_select(i);
}

static void other_select(uint32_t i)     /* a patch for the part the panel is not on */
{
    part_swap();
    patch_select(i);
    part_swap();
}

// #include "quad.h"

static uint32_t category_position(uint32_t cat)   /* where a category is in the browser's order */
{
    uint32_t k;
    for (k = 0; k < CAT_COUNT && CAT_ORDER[k] != cat; k++) {}
    return k < CAT_COUNT ? k : 0u;
}

static void category_step(int32_t d)
{
    const uint32_t n = list_count();
    uint32_t pos = category_position(set.category), tries, i;
    int32_t left = d < 0 ? -d : d;
    while (left-- > 0) {
        for (tries = 0; tries < CAT_COUNT; tries++) {
            pos = d > 0 ? (pos + 1u) % CAT_COUNT : (pos + CAT_COUNT - 1u) % CAT_COUNT;
            set.category = CAT_ORDER[pos];
            for (i = 0; i < n && !category_matches(i); i++) {}
            if (i < n)
                break;                  /* skip categories with no sounds */
        }
    }
    set_dirty = 1;
    if (!category_matches(cur_index)) {
        for (i = 0; i < n && !category_matches(i); i++) {}
        patch_select(i);
    }
    ui.redraw = UX_ALL;
}

/* ---------------------------------------------------------------- strings --- */
static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}

static void uint_text(uint32_t u, char *b)
{
    char t[10];
    int n = 0;
    do
        t[n++] = (char)('0' + u % 10u);
    while (u /= 10u);
    while (n)
        *b++ = t[--n];
    *b = 0;
}

static void int_text(int32_t v, char *b)
{
    if (v < 0) *b++ = '-';
    uint_text(v < 0 ? 0u - (uint32_t)v : (uint32_t)v, b);
}

static void num3(uint32_t v, char *b)    /* three digits */
{
    b[0] = (char)('0' + v / 100u % 10u);
    b[1] = (char)('0' + v / 10u % 10u);
    b[2] = (char)('0' + v % 10u);
    b[3] = 0;
}

static void index_text(uint32_t i, char *b)   /* P03: built in; 012: the user's slot 12 */
{
    if (factory500_has(i)) {
        b[0] = 'F'; num3(i - FACTORY500_BASE + 1u, b + 1);
    } else if (i < NFACT) {
        b[0] = 'P';
        b[1] = (char)('0' + (i + 1u) / 10u % 10u);
        b[2] = (char)('0' + (i + 1u) % 10u);
        b[3] = 0;
    } else
        num3(i - NFACT + 1u, b);
}

/* ------------------------------------------------------------------ pages --- */
enum { X_TEMPO = 100, X_VOICES, X_DRONE, X_CATEGORY, X_CPU, X_PEAK, X_SHED, X_RAW, X_DISPLAY, X_BI, X_LAYOUT, X_CHL, X_CHR, X_RANDOM, X_PART, X_LAYER, X_QCH3, X_QCH4, X_OCTAVE, X_SEQ, X_SEQLEN, X_SEQSIG, X_SEQLS, X_SEQLE, X_SEQST, X_NONE = 255 };

static const char *const PNAME[S1_NPARAMS] = {
    "OSC1", "OSC2", "PITCH", "FINE", "TRACK", "MIX", "SYNC", "RING", "PW", "SHIFT",
    "M.ENV", "M.AMT", "M.ATK", "M.DEC", "TYPE", "ATTACK", "DECAY", "SUSTN", "RELEAS", "FREQ",
    "RESO", "AMOUNT", "KBD", "SATUR", "VEL.SW", "ATTACK", "DECAY", "SUSTN", "RELEAS", "GAIN",
    "VELOC", "TYPE", "RANGE", "BEAT", "GATE", "TIME", "FEEDBK", "WET", "MODE", "PORTA",
    "BEND", "DEST", "WAV", "SPD", "DEP", "FM", "DEST", "WAV", "SPD", "DEP",
    "MW1", "MW2", "TIME", "DEPTH", "RATE", "FEEDBK", "LEVEL", "LFO1", "LFO2", "ARP",
    "TONE", "EQ FRQ", "EQ LVL", "EQ Q", "TYPE", "DELAY", "CHORUS", "SYNC", "KEY", "SYNC",
    "KEY", "M.DEST", "TUNE", "UNISON", "P.AUTO", "U.DET", "DETUNE", "EFFECT", "TYPE", "CTL1",
    "CTL2", "LEVEL", "TYPE", "SPREAD", "U.PAN", "U.PIT", "", "", "", "",
    "PAN", "PHASE", "U.PHAS", "U.VOIC", "POLY", "SUB", "S.WAVE", "S.OCT", "D.TONE",
};

typedef struct { const char *title; uint8_t button, nrows; const uint8_t (*rows)[4]; } page_t;
/* PLAY: quick performance controls and edits to the active patch. */
static const uint8_t R_HOME[][4] = {
    {S1P_FILTER_FREQ, S1P_FILTER_RES, S1P_FILTER_AMOUNT, S1P_AMP_GAIN},
    {S1P_PORTA_TIME, S1P_PAN, X_TEMPO, X_VOICES},
    {S1P_PLAY_MODE, S1P_PORTA_TIME, S1P_PORTA_AUTO, S1P_BEND_RANGE},
    {S1P_UNISON_ON, S1P_UNISON_VOICES, S1P_UNISON_DETUNE, S1P_UNISON_PAN},
    {S1P_UNISON_PITCH, S1P_UNISON_PHASE, S1P_POLYPHONY, X_NONE},
    {X_RANDOM, X_CATEGORY, X_NONE, X_NONE}};
#define HOME_VOICE_ROW 2u                /* PLAY's first voice row (ux_graph) */
static const uint8_t R_OSC[][4] = {
    {S1P_OSC1_SHAPE, S1P_OSC2_SHAPE, S1P_OSC_MIX, S1P_OSC_PULSE_WIDTH},
    {S1P_OSC2_PITCH, S1P_OSC2_FINE, S1P_OSC2_KBD_TRACK, S1P_OSC2_SYNC},
    {S1P_OSC2_RING, S1P_OSC1_FM, S1P_OSC1_DETUNE, S1P_OSC_PHASE},
    {S1P_SUB_GAIN, S1P_SUB_SHAPE, S1P_SUB_OCTAVE, S1P_OSC_KEY_SHIFT},
    {S1P_MOD_ENV_ON, S1P_MOD_ENV_DEST, S1P_MOD_ENV_AMOUNT, S1P_OSC_FINE_TUNE},
    {S1P_MOD_ENV_ATTACK, S1P_MOD_ENV_DECAY, X_NONE, X_NONE}};
static const uint8_t R_FILTER[][4] = {
    {S1P_FILTER_TYPE, S1P_FILTER_FREQ, S1P_FILTER_RES, S1P_FILTER_AMOUNT},
    {S1P_FILTER_KBD_TRACK, S1P_FILTER_SAT, S1P_FILTER_VEL_SWITCH, X_NONE}};
static const uint8_t R_ENV[][4] = {
    {S1P_AMP_ATTACK, S1P_AMP_DECAY, S1P_AMP_SUSTAIN, S1P_AMP_RELEASE},
    {S1P_FILTER_ATTACK, S1P_FILTER_DECAY, S1P_FILTER_SUSTAIN, S1P_FILTER_RELEASE},
    {S1P_AMP_GAIN, S1P_AMP_VEL_SENS, X_NONE, X_NONE}};
static const uint8_t R_LFO[][4] = {
    {S1P_LFO1_ON, S1P_LFO1_DEST, S1P_LFO1_TYPE, S1P_LFO1_SPEED},
    {S1P_LFO1_DEPTH, S1P_LFO1_TEMPO_SYNC, S1P_LFO1_KEY_SYNC, S1P_WHEEL_SPEED_SENS},
    {S1P_LFO2_ON, S1P_LFO2_DEST, S1P_LFO2_TYPE, S1P_LFO2_SPEED},
    {S1P_LFO2_DEPTH, S1P_LFO2_TEMPO_SYNC, S1P_LFO2_KEY_SYNC, S1P_WHEEL_AMOUNT_SENS}};
static const uint8_t R_FX[][4] = {
    {S1P_EFFECT_ON, S1P_EFFECT_TYPE, S1P_EFFECT_CTRL1, S1P_EFFECT_CTRL2},
    {S1P_EFFECT_LEVEL, S1P_EQ_TONE, X_NONE, X_NONE},
    {S1P_EQ_FREQ, S1P_EQ_LEVEL, S1P_EQ_Q, X_NONE},
    {S1P_DELAY_ON, S1P_DELAY_TYPE, S1P_DELAY_TIME, S1P_DELAY_FEEDBACK},
    {S1P_DELAY_DRY_WET, S1P_DELAY_SPREAD, S1P_DELAY_TONE, X_NONE},
    {S1P_CHORUS_ON, S1P_CHORUS_TYPE, S1P_CHORUS_TIME, S1P_CHORUS_DEPTH},
    {S1P_CHORUS_RATE, S1P_CHORUS_FEEDBACK, S1P_CHORUS_LEVEL, X_NONE}};
static const uint8_t R_ARP[][4] = {
    {S1P_ARP_ON, S1P_ARP_TYPE, S1P_ARP_OCT_RANGE, S1P_ARP_BEAT},
    {S1P_ARP_GATE, X_TEMPO, X_DRONE, X_NONE}};
static const uint8_t R_SEQ[][4] = {
    {X_SEQ, X_SEQLEN, X_SEQSIG, X_TEMPO},    /* K1 sequence, K2 bars, K3 meter, K4 tempo; REC / PLAY run it */
    {X_SEQLS, X_SEQLE, X_SEQST, X_NONE}};    /* K1 loop start, K2 loop end, K3 play start (bars from 0) */
enum { GLOBAL_PART, GLOBAL_MODE, GLOBAL_CHANNELS, GLOBAL_SYSTEM, GLOBAL_DIAG };
static const uint8_t R_GLOBAL[][4] = {
    {X_PART, X_VOICES, X_DRONE, X_OCTAVE},
    {X_BI, X_LAYOUT, X_LAYER, X_NONE},
    {X_CHL, X_CHR, X_QCH3, X_QCH4},
    {X_TEMPO, X_DISPLAY, X_NONE, X_NONE},
    {X_CPU, X_PEAK, X_SHED, X_RAW}};
#define ROWS(r) (uint8_t)(sizeof r / sizeof r[0]), r
static const page_t PAGES[] = {
    {"PLAY", B_HOME, ROWS(R_HOME)},     {"OSC", B_EDIT, ROWS(R_OSC)},   {"FILTER", B_SEL, ROWS(R_FILTER)},
    {"ENV", B_ENV, ROWS(R_ENV)},        {"LFO", B_LFO, ROWS(R_LFO)},    {"EFFECTS", B_FX, ROWS(R_FX)},
    {"ARP", B_ARP, ROWS(R_ARP)},        {"GLOBAL", B_GLO, ROWS(R_GLOBAL)},
    {"SEQ", B_SEQ, ROWS(R_SEQ)},
};
#define NPAGES ((uint32_t)(sizeof PAGES / sizeof PAGES[0]))
#define PAGE_GLOBAL 7u
#define PAGE_SEQ 8u
_Static_assert(NPAGES == 9u, "ui.ux_rows, other.ux_rows and nord.h's titles hold one entry per page");


#include "quad.h"

static const char *const LAYOUT[2] = {"SPLIT", "STEREO"};
static const char *const BITIMBRAL_PARTS[2] = {"L", "R"};

static uint32_t cell_at(uint32_t page, uint32_t row, uint32_t knob)
{
    const uint32_t id = PAGES[page].rows[row][knob];
    if (page != PAGE_GLOBAL) return id;
    if ((!MULTI_ON && (row == GLOBAL_CHANNELS || id == X_LAYOUT || id == X_PART)) ||
        (id == X_LAYER && (!BI_ON || QUAD_ON)) ||
        (!QUAD_ON && (id == X_QCH3 || id == X_QCH4))) return X_NONE;
    return id;
}

/* a value as the screen shows it */
static void value_text(uint32_t id, int32_t v, char *t)
{
    static const char *const OSC1[] = {"SIN", "SAW", "PULSE", "TRI"}, *const OSC2[] = {"SAW", "PULSE", "TRI", "NOISE"};
    static const char *const SUB[] = {"SIN", "TRI", "SAW", "SQR"}, *const FILT[] = {"LP12", "LP24", "HP12", "BP12", "LPDL"};
    static const char *const DEST[] = {"OSC2", "OSC12", "FILTER", "AMP", "PW", "FM", "PAN"};
    static const char *const WAVE[] = {"SAW", "TRI", "SQR", "S+H", "RANDOM", "SIN"};
    static const char *const MODE[] = {"POLY", "MONO", "LEGATO"}, *const ARP[] = {"UPDOWN", "UP", "DOWN", "RANDOM"};
    static const char *const FX[] = {"AD1", "AD2", "DD", "DECI", "RING", "COMP", "PH1", "PH2", "PH3", "PH4"};
    static const char *const DLY[] = {"ST", "X", "PP"}, *const CHO[] = {"X1", "X2", "X2", "X4"};
    static const char *const MDEST[] = {"OSC2", "FM", "PW"};
    const char *s = 0;
    t[0] = 0;
    switch (id) {
    case X_RANDOM: if (v == 0) s = "BASE"; break;
    case X_DISPLAY: s = v == DISPLAY_LCD ? "LCD" : v == DISPLAY_GREEN ? "GREEN" : "NORD"; break;
    case X_CATEGORY: s = CATEGORY[clamp(v, CAT_BASS, CAT_LAST)]; break;
    case X_DRONE: s = v ? "REPLACE" : "STACK"; break;
    case X_BI: s = v == 2 ? "QUAD" : v ? "BITIMB" : "STANDARD"; break;
    case X_LAYOUT: s = LAYOUT[clamp(v, 0, 1)]; break;
    case X_LAYER: s = v ? "ON" : "OFF"; break;
    case X_SEQSIG: s = v ? "3/4" : "4/4"; break;
    case X_PART: if (!QUAD_ON) s = BITIMBRAL_PARTS[clamp(v, 1, 2) - 1]; break;
    case S1P_OSC1_SHAPE: s = OSC1[v & 3]; break;
    case S1P_OSC2_SHAPE: s = OSC2[clamp(v - 1, 0, 3)]; break;
    case S1P_SUB_SHAPE: s = SUB[v & 3]; break;
    case S1P_SUB_OCTAVE: s = v ? "-1" : "0"; break;
    case S1P_FILTER_TYPE: s = FILT[clamp(v, 0, 4)]; break;
    case S1P_LFO1_DEST: case S1P_LFO2_DEST: s = DEST[clamp(v - 1, 0, 6)]; break;
    case S1P_LFO1_TYPE: case S1P_LFO2_TYPE: s = WAVE[clamp(v, 0, 5)]; break;
    case S1P_PLAY_MODE: s = MODE[clamp(v, 0, 2)]; break;
    case S1P_ARP_TYPE: s = ARP[clamp(v - 1, 0, 3)]; break;
    case S1P_EFFECT_TYPE: s = FX[clamp(v, 0, 9)]; break;
    case S1P_DELAY_TYPE: s = DLY[clamp(v, 0, 2)]; break;
    case S1P_CHORUS_TYPE: s = CHO[clamp(v - 1, 0, 3)]; break;
    case S1P_MOD_ENV_DEST: s = MDEST[clamp(v, 0, 2)]; break;
    default:
        if (id < S1_NPARAMS && s1_param_min[id] == 0 && s1_param_max[id] == 1)
            s = v ? "ON" : "OFF";
        break;
    }
    if (s)
        text_cat(t, s);
    else
        int_text(v, t);
}

static const char *cell_name(uint32_t id)
{
    if (id == X_PART) return "PART";
    if (id == X_LAYER) return "LAYER";
    if (id == X_OCTAVE) return "OCTAVE";
    if (id == X_SEQ) return "SEQ";
    if (id == X_SEQLEN) return "BARS";
    if (id == X_SEQSIG) return "METER";
    if (id == X_SEQLS) return "FROM";
    if (id == X_SEQLE) return "TO";
    if (id == X_SEQST) return "POS";
    if (id == X_QCH3) return "3 CH";
    if (id == X_QCH4) return "4 CH";
    if (QUAD_ON && (id == X_CHL || id == X_CHR)) return id == X_CHL ? "1 CH" : "2 CH";
    if (id == X_RANDOM) return "VARIATION";
    return id == X_TEMPO ? "TEMPO" : id == X_VOICES ? "POLY" : id == X_DRONE ? "DRONE" :
        id == X_CATEGORY ? "PATCH CAT" : id == X_DISPLAY ? "STYLE" : id == X_BI ? "MODE" : id == X_LAYOUT ? "ROUTING" : id == X_CHL ? "L CH" : id == X_CHR ? "R CH" : id < S1_NPARAMS ? PNAME[id] : "";
}
static int32_t cell_value(uint32_t id)
{
    if (id == X_RANDOM) return variations[cur_part].position;
    if (id == X_DISPLAY) return set.display;
    if (id == X_PART) return cur_part + 1;
    if (id == X_LAYER) return BI_LAYER;
    if (id == X_OCTAVE) return set.octave;
    if (id == X_SEQ) return seq_ui_sel;
    if (id == X_SEQLEN) return seq_ui_bars[seq_ui_sel];
    if (id == X_SEQSIG) return seq_ui_sig[seq_ui_sel];
    if (id == X_SEQLS) return sq_loop_start;
    if (id == X_SEQLE) return sq_loop_end;
    if (id == X_SEQST) return sq_start;
    if (id == X_QCH3) return set.quad_ch[2];
    if (id == X_QCH4) return set.quad_ch[3];
    if (id == X_BI) return MODE_VALUE;
    if (id == X_LAYOUT) return QUAD_ON ? set.quad_layout : (int32_t)BI_AUDIO;
    if (id == X_CHL) return QUAD_ON ? set.quad_ch[0] : (int32_t)CH_L;
    if (id == X_CHR) return QUAD_ON ? set.quad_ch[1] : (int32_t)CH_R;
    if (id == X_CPU) return (int32_t)shown_cpu;
    if (id == X_PEAK) return (int32_t)cpu_high;
    if (id == X_SHED) return (int32_t)cpu_sheds;
    if (id == X_RAW) return ui.ux_last_id < S1_NPARAMS ? cur.values[ui.ux_last_id] : 0;
    return id == X_TEMPO ? (int32_t)set.tempo : id == X_VOICES ? (int32_t)set.voices :
        id == X_DRONE ? set.drone_replace : id == X_CATEGORY ? cur_category : cur.values[id];
}

#include "ui/values.h"

/* --------------------------------------------------------------------- UI --- */

void app_say_priority(const char *a, const char *b, uint8_t priority)
{
    char t[96];
    uint32_t line = 0u, col = 0u, i = 0u, nlines = 0u;

    t[0] = 0;
    if (a) text_cat(t, a);
    if (b && b[0]) { text_cat(t, " "); text_cat(t, b); }

    if (ann_on()) {
        ann_say(t, 0, ANN_NOW | (priority == 2 ? ANN_KEEP : 0));
    }
    if (plat_ms() < ui.msg_until && priority < ui.msg_priority) return;
    ui.msg_priority = priority;

    for (i = 0u; t[i] && line < 3u; i++) {
        if (t[i] == '\n') {
            ui.msg[line][col] = 0;
            line++;
            col = 0u;
        } else if (col + 1u < sizeof ui.msg[0]) {
            ui.msg[line][col++] = t[i];
        }
    }
    if (line < 3u)
        ui.msg[line][col] = 0;
    for (line = line + (col > 0u || (i > 0u && t[i - 1u] == '\n') ? 1u : 0u); line < 3u; line++)
        ui.msg[line][0] = 0;

    for (i = 0u; i < 3u; i++) {
        if (ui.msg[i][0] != '\0') nlines = i + 1u;
    }
    if (nlines == 0u) nlines = 1u;

    ui.msg_until = plat_ms() + 1500u * nlines;
    ui.redraw |= UX_CELLS;
}
void app_say(const char *a, const char *b)
{
    const uint8_t priority = a && (ux_equal(a, "CPU FULL") || ux_equal(a, "SAVE")) ? 2 :
        a && (a[0] == 'L' || a[0] == 'R' || (a[0] >= '1' && a[0] <= '4')) && a[1] == ' ' ? 1 :
        a && (ux_equal(a, "SAVED") || ux_equal(a, "RECEIVED") || ux_equal(a, "REVERT") ||
              ux_equal(a, "ALL NOTES") || ux_equal(a, "BANK") || ux_equal(a, "PART L") || ux_equal(a, "PART R") ||
              (QUAD_ON && ux_equal(a, QUAD_NAME[cur_part])) || ux_equal(a, "QUAD") ||
              ux_equal(a, "BITIMBRAL") || ux_equal(a, "STANDARD") || ux_equal(a, "ROUTING")) ? 1 : 0;

    app_say_priority(a, b, priority);
}

static void say_patch(void)
{
    char t[8];
    index_text(cur_index, t);
    app_say(t, cur.name);
}

static const char *ux_row_title(void);
static const char *ux_play_state(void);

static void say_page(void)
{
    char text[40], n[8];
    text[0] = 0; text_cat(text, ux_row_title()); text_cat(text," ");
    int_text((int32_t)ui.row+1,n);text_cat(text,n);text_cat(text,"/");
    int_text(PAGES[ui.page].nrows,n);text_cat(text,n);
    app_say("PAGE",text);
}

static void speak(void)                  /* explicit WHERE: identity, subpage, values and playing state */
{
    char t[240], n[12], value[32];
    if (ann_on() && ann_where()) {
        uint32_t c;
        const char *unit;
        index_text(cur_index, n);
        t[0] = 0;
        text_cat(t, APP_NAME ". PATCH ");
        text_cat(t, n);
        text_cat(t, " ");
        text_cat(t, cur.name);
        if (factory500_has(cur_index)) {
            const uint32_t source = FACTORY500_BANK[cur_index - FACTORY500_BASE];
            ux_append(t,sizeof t,". BY ");ux_append(t,sizeof t,FACTORY500_SOURCE[source].author);
        }
        text_cat(t, ". PAGE ");
        text_cat(t, PAGES[ui.page].title);
        ux_append(t,sizeof t,". ");ux_append(t,sizeof t,ux_row_title());
        ux_append(t,sizeof t," ");int_text((int32_t)ui.row+1,n);ux_append(t,sizeof t,n);
        for(c=0;c<4;c++) {
            const uint32_t id=cell_at(ui.page, ui.row, c);
            if(id==X_NONE) continue;
            ux_value(id,cell_value(id),value,&unit);
            ux_append(t,sizeof t,". ");ux_append(t,sizeof t,ux_label(id));ux_append(t,sizeof t," ");
            ux_append(t,sizeof t,value);ux_append(t,sizeof t," ");ux_append(t,sizeof t,unit);
        }
        ux_append(t,sizeof t,". ");ux_append(t,sizeof t,ux_play_state());
        ann_say(t, 0, ANN_NOW);
    }
    ann_tick(plat_ms());
}

/* ---------------------------------------------------------- bitimbral --- */
static void mode_push(void)              /* the render takes the mode at an event: every note stops there */
{
    w_bi = (uint8_t)(!QUAD_ON && BI_ON);
    w_quad = (uint8_t)QUAD_ON;
    w_layout = (uint8_t)(QUAD_ON ? set.quad_layout : BI_AUDIO);
    w_layer = (uint8_t)(!QUAD_ON && BI_ON && BI_LAYER);
    for (uint32_t p = 0; p < NPARTS; p++) {
        w_ch[p] = (uint8_t)(QUAD_ON ? set.quad_ch[p] - 1u : p == 0 ? CH_L - 1u : CH_R - 1u);
        w_limit[p] = QUAD_ON ? set.quad[p].voices : p == cur_part ? set.voices : p < 2 ? set.voices_b : MAX_VOICES_DEFAULT;
        w_drone[p] = QUAD_ON ? set.quad[p].drone : p == cur_part ? set.drone_replace : p < 2 ? set.drone_b : 0;
    }
    ev_push(EV_MODE, 0, 0);
    set_dirty = 1;
    ui.redraw = UX_ALL;
}

static void focus_set(uint32_t part)     /* the panel and the keys follow this part */
{
    const uint32_t page = ui.page, row = ui.row;
    if (part != cur_part) seq_cmd(SQC_CLOSE, 0);   /* another track: the held notes end here */
    if (QUAD_ON) quad_focus(part);
    else if (BI_ON && part != cur_part) {
        part_swap();
        set.bi = (uint8_t)((set.bi & ~8u) | (cur_part ? 8u : 0u));
        set_dirty = 1;
        //app_say(cur_part ? "PART R" : "PART L", cur.name);
    }
    if (page == PAGE_GLOBAL) {
        ui.page = page; ui.row = row; ui.redraw = UX_ALL;
    }
    if (page < NPAGES) { // JSM force refresh anyway
        ui.redraw = UX_ALL;
    }
}

static void mode_set(int on)             /* Standard, Bitimbral or QUAD */
{
    on = clamp(on, 0, 2);
    if (MODE_VALUE == on) return;
    if (on == 2) {
        quad_enter();
        mode_push();
        app_say("QUAD", "FOUR PARTS / CIRCUIT");
        return;
    }
    const int from_quad = QUAD_ON;
    if (from_quad) quad_leave();
    if (!on && cur_part)
        part_swap();                     /* standard plays part L */
    set.bi = (uint8_t)((set.bi & ~9u) | (on ? 1u : 0u));
    if (from_quad) queue_mode_patches();
    mode_push();
    app_say(on ? "BITIMBRAL" : "STANDARD", on ? LAYOUT[BI_AUDIO] : "OMNI MIDI");
}

/* The original settings and SysEx encode Stereo+Layer as DOUBLE. The reserved
 * settings byte distinguishes Split+Layer while preserving the legacy prefix. */
static void bi_routing_set(uint8_t audio, uint8_t layer)
{
    if (audio == BI_AUDIO && layer == BI_LAYER) return;
    const uint32_t legacy = audio == LAY_STEREO && layer ? LAY_DOUBLE : audio;
    set.bi = (uint8_t)((set.bi & ~6u) | legacy << 1);
    set.spare[1] = (uint8_t)(audio == LAY_SPLIT && layer);
    set_dirty = 1;
    if (BI_ON && !QUAD_ON) mode_push();
    app_say("ROUTING", LAYOUT[audio]);
}

static void quad_routing_set(uint8_t audio)
{
    if (audio == set.quad_layout) return;
    set.quad_layout = audio;
    set_dirty = 1;
    if (QUAD_ON) mode_push();
    app_say("ROUTING", audio == LAY_SPLIT ? "L 1+2 / R 3+4" : "STEREO");
}

static void layout_set(uint32_t legacy)    /* command 08 compatibility */
{
    if (QUAD_ON) {
        if (legacy <= LAY_STEREO) quad_routing_set((uint8_t)legacy);
    } else if (legacy < LAY_COUNT) {
        bi_routing_set(legacy == LAY_SPLIT ? LAY_SPLIT : LAY_STEREO, legacy == LAY_DOUBLE);
    }
}

static void channel_set(int quad, uint32_t part, uint8_t channel)
{
    uint8_t *const dst = quad ? &set.quad_ch[part] : part ? &set.ch_r : &set.ch_l;
    const uint8_t previous = quad ? *dst : part ? CH_R : CH_L;
    if (channel == previous) return;
    *dst = channel;
    set_dirty = 1;
    ui.redraw = UX_ALL;
    if ((quad && QUAD_ON) || (!quad && BI_ON && !QUAD_ON)) {
        w_ch[part] = channel - 1u;
        want_program[part] = -1;
        ev_push_to(part, EV_CHANNEL, w_ch[part], 0);
    }
}

static void variation_select(int32_t position)
{
    variation_t *const variation = &variations[cur_part];
    if (!variation->seed) {
        variation->seed = plat_ms() | 1u;
        for (uint32_t i = 0; i < VARIATION_PARAMS; i++)
            variation->base[i] = (uint8_t)cur.values[variation_params[i].id];
    }
    /* Regenerate a position from the same seed, so browsing in either direction is reversible. */
    uint32_t rng = variation->seed + (uint32_t)position * 2654435761u;
    for (uint32_t i = 0; i < VARIATION_PARAMS; i++) {
        const uint32_t id = variation_params[i].id;
        const int32_t radius = variation_params[i].radius;
        rng = rng * 1664525u + 1013904223u;
        const int32_t offset = (int32_t)((rng >> 16) % (2u * radius + 1u)) - radius;
        const int32_t value = clamp(variation->base[i] + (position ? offset : 0), s1_param_min[id], s1_param_max[id]);
        if (value != cur.values[id]) {
            cur.values[id] = value;
            ev_push(EV_PARAM, id, value);
        }
    }
    variation->position = (uint8_t)position;
    refresh_dirty();
}

static void octave_step(int32_t d);

static void cell_edit(uint32_t id, int32_t d)
{
    char t[32];
    const char *unit;
    int32_t v;
    if (id == X_NONE || (id >= X_CPU && id <= X_RAW) || d == 0)
        return;
    if (id == X_RANDOM) {
        v = clamp(variations[cur_part].position + d, 0, VARIATION_COUNT);
        if (v == variations[cur_part].position) return;
        variation_select(v);
    } else if (id == X_VOICES) {
        v = clamp((int32_t)set.voices + (d > 0 ? 1 : -1), 1, QUAD_ON ? (int32_t)(QUAD_CORE_VOICES - set.quad[cur_part ^ 2u].voices) : S1_MAX_VOICES);
        if (v == (int32_t)set.voices)
            return;
        set.voices = (uint8_t)v;
        set_dirty = 1;
        ev_push(EV_VOICES, 0, v);
    } else if (id == X_DRONE) {
        v = clamp(set.drone_replace + d, 0, 1);
        set.drone_replace = (uint8_t)v;
        set_dirty = 1;
        ev_push(EV_DRONE_MODE, 0, v);
    } else if (id == X_DISPLAY) {
        v = clamp(set.display + d, DISPLAY_NORD, DISPLAY_COUNT - 1);
        if (v == set.display) return;
        set.display = (uint8_t)v;
        set_dirty = 1;
    } else if (id == X_BI) {
        const uint32_t page = ui.page, row = ui.row;
        mode_set(clamp(MODE_VALUE + (d > 0 ? 1 : -1), 0, 2));
        ui.page = page; ui.row = row; ui.redraw = UX_ALL;
        return;
    } else if (id == X_LAYOUT) {
        const uint8_t output = d > 0 ? LAY_STEREO : LAY_SPLIT;
        if (QUAD_ON) quad_routing_set(output);
        else if (BI_ON) bi_routing_set(output, BI_LAYER);
        return;
    } else if (id == X_LAYER) {
        if (BI_ON && !QUAD_ON) bi_routing_set(BI_AUDIO, d > 0);
        return;
    } else if (id == X_PART) {
        focus_set((uint32_t)clamp((int32_t)cur_part + (d > 0 ? 1 : -1), 0, QUAD_ON ? 3 : 1));
        return;
    } else if (id == X_OCTAVE) {
        octave_step(d > 0 ? 1 : -1);
        return;
    } else if (id == X_SEQ || id == X_SEQLEN || id == X_SEQSIG || id == X_SEQLS || id == X_SEQLE || id == X_SEQST) {
        v = seq_edit(id == X_SEQ ? 0u : id == X_SEQLEN ? 1u : id == X_SEQSIG ? 2u : id == X_SEQLS ? 3u : id == X_SEQLE ? 4u : 5u, d);
        if (v < 0)
            return;
    } else if (id == X_CHL || id == X_CHR || id == X_QCH3 || id == X_QCH4) {
        if (!MULTI_ON || (!QUAD_ON && (id == X_QCH3 || id == X_QCH4))) return;
        const uint32_t part = id == X_CHL ? 0u : id == X_CHR ? 1u : id == X_QCH3 ? 2u : 3u;
        v = clamp(cell_value(id) + (d > 0 ? 1 : -1), 1, 16);
        if (v == cell_value(id)) return;
        channel_set(QUAD_ON, part, (uint8_t)v);
    } else if (id == X_CATEGORY) {
        /* in the browser's order: BASS .. ARP, DRUMS .. VOCAL, FX, OTHER */
        v = CAT_ORDER[clamp((int32_t)category_position(cur_category) + d, 1, CAT_LAST)];
        if (v == cur_category)
            return;
        cur_category = (uint8_t)v;
        refresh_dirty();
        set.category = CAT_ALL;
        set_dirty = 1;
    } else if (id == X_TEMPO) {
        v = clamp((int32_t)set.tempo + d, 30, 300);
        if (v == (int32_t)set.tempo)
            return;
        set.tempo = (uint16_t)v;
        set_dirty = 1;
        seq_cur.bpm = (uint16_t)v;
        sq_dirty[seq_ui_sel] = 1;
        ev_push(EV_TEMPO, 0, v);        
    } else {
        v = clamp(cur.values[id] + d, s1_param_min[id], s1_param_max[id]);
        if (v == cur.values[id])
            return;
        cur.values[id] = v;
        /* A manual sound edit becomes the starting point for the next set of variations. */
        variations[cur_part].position = 0;
        variations[cur_part].seed = 0;
        refresh_dirty();
        ev_push(EV_PARAM, id, v);
    }
    if (QUAD_ON) quad_sync();
    ux_value(id, v, t, &unit);
    if (unit[0]) { text_cat(t, " "); text_cat(t, unit); }
    if (ann_on()) app_say(ux_label(id), t);
    ui.redraw = UX_ALL;
}

#define PACK_COUNT 4u
#define PACK_SLOTS 4u

static uint32_t pack_base_slot(uint32_t pack_num) /* pack_num: 1 .. 4 */
{
    return BANK_SLOTS - (PACK_COUNT + 1u - pack_num) * PACK_SLOTS;
}

static int pack_has_saved(uint32_t pack_num)
{
    return bank_used(pack_base_slot(pack_num)) != 0;
}

static uint32_t pack_part_count(void)
{
    if (QUAD_ON) return NPARTS;
    if (BI_ON) return 2u;
    return 1u;
}

static const s1_patch *pack_part_patch(uint32_t p, uint8_t *out_cat)
{
    if (p == cur_part) {
        if (out_cat) *out_cat = cur_category;
        return &cur;
    }
    if (QUAD_ON) {
        if (out_cat) *out_cat = set.quad[p].category;
        return &quad_panel[p].cur;
    }
    if (out_cat) *out_cat = other.category;
    return &other.cur;
}

static void pack_apply_to_part(uint32_t p, const s1_patch *pk)
{
    uint32_t i;
    if (p == cur_part) {
        cur = *pk;
        patch_reference();
        ux_live_reset();
        to_engine();
        ui.redraw = UX_ALL;
        return;
    }
    if (QUAD_ON) {
        quad_panel[p].cur = *pk;
        quad_panel[p].dirty = 0;
        for (i = 0; i < S1_NPARAMS; i++) quad_panel[p].saved_values[i] = pk->values[i];
        for (i = 0; i < S1_NAME_LEN; i++) quad_panel[p].saved_name[i] = pk->name[i];
        quad_panel[p].saved_category = quad_panel[p].category;
    } else {
        other.cur = *pk;
        other.dirty = 0;
        for (i = 0; i < S1_NPARAMS; i++) other.saved_values[i] = pk->values[i];
        for (i = 0; i < S1_NAME_LEN; i++) other.saved_name[i] = pk->name[i];
        other.saved_category = other.category;
    }
    patch_ready[p] = 0;
    for (i = 0; i < S1_NPARAMS; i++) patch_next[p][i] = pk->values[i];
    patch_ready[p] = 1;
    ui.redraw = UX_ALL;
}

static void save_pack(uint32_t pack_num)
{
    const uint32_t base = pack_base_slot(pack_num);
    const uint32_t count = pack_part_count();
    char msg[17] = "Parts saved in 1";
    uint8_t rec[BANK_REC];

    ev_push(EV_PANIC, 0, 0);
    for (uint32_t p = 0; p < PACK_SLOTS; p++) {
        if (p < count) {
            uint8_t cat = CAT_ALL;
            const s1_patch *src = pack_part_patch(p, &cat);
            bank_pack(src, rec);
            rec[2] = cat;
            rec[3] = CAT_MARK;
            if (bank_write(base + p, rec)) {
                app_say_priority("SAVE", "FAILED",1);
                return;
            }
        } else {
            (void)bank_write(base + p, 0);
        }
    }
    msg[15] = (char)('0' + pack_num);
    app_say_priority(msg, 0, 1);
}

static void load_pack(uint32_t pack_num)
{
    const uint32_t base = pack_base_slot(pack_num);
    const uint32_t count = pack_part_count();
    char msg[17] = "Parts 1 loaded";

    if (!bank_used(base)) {
        app_say_priority("NOTHING TO LOAD", 0,1);
        return;
    }
    for (uint32_t p = 0; p < count; p++) {
        s1_patch pk;
        if (!bank_used(base + p)) break;
        bank_load(base + p, &pk);
        pack_apply_to_part(p, &pk);
    }
    msg[6] = (char)('0' + pack_num);
    app_say_priority(msg, 0, 1);
}

/* Clavier démarrant sur F grave (index 0) :
 * Blanches : F(0), G(2), A(4), B(6), C(7), D(9), E(11)
 * Noires   : F#(1), G#(3), A#(5), C#(8), D#(10) */
static int is_white_key(uint32_t k)
{
    switch (k % 12u) {
    case 0u:  /* F */
    case 2u:  /* G */
    case 4u:  /* A */
    case 6u:  /* B */
    case 7u:  /* C */
    case 9u:  /* D */
    case 11u: /* E */
        return 1;
    default:  /* F#(1), G#(3), A#(5), C#(8), D#(10) */
        return 0;
    }
}

/* Index de la (n + 1)-ième touche blanche (n = 0..3 -> 0, 2, 4, 6) */
static uint32_t white_key_index(uint32_t n)
{
    uint32_t found = 0;
    for (uint32_t k = 0; k < NKEYS; k++) {
        if (is_white_key(k)) {
            if (found == n) return k;
            found++;
        }
    }
    return NKEYS;
}

/* Index de la (n + 1)-ième touche noire (n = 0..3 -> 1, 3, 5, 8) */
static uint32_t black_key_index(uint32_t n)
{
    uint32_t found = 0;
    for (uint32_t k = 0; k < NKEYS; k++) {
        if (!is_white_key(k)) {
            if (found == n) return k;
            found++;
        }
    }
    return NKEYS;
}

static uint32_t last_white_key(void)
{
    for (uint32_t k = NKEYS; k > 0u; k--) {
        if (is_white_key(k - 1u)) return k - 1u;
    }
    return NKEYS;
}

static uint32_t save_mode_key_leds(void)
{
    uint32_t mask = 0;
    const uint32_t last_w = last_white_key();

    for (uint32_t i = 0; i < PACK_COUNT; i++) {
        const uint32_t wk = white_key_index(i);
        const uint32_t bk = black_key_index(i);
        if (wk < NKEYS) mask |= 1u << wk;
        if (bk < NKEYS && pack_has_saved(i + 1u)) mask |= 1u << bk;
    }
    if (last_w < NKEYS) mask |= 1u << last_w;
    return mask;
}

static uint32_t seq_mode_key_leds(void) // which leds to light for seq pressed
{
    uint32_t mask = 0u;

    for (uint32_t i = 0u; i < 3u; i++) {
        const uint32_t wk = white_key_index(i);
        if (wk < NKEYS) mask |= 1u << wk;
    }
    for (uint32_t i = 0u; i < 2u; i++) {
        const uint32_t bk = black_key_index(i);
        if (bk < NKEYS) mask |= 1u << bk;
    }
    return mask;
}

static void save_patch(void)
{
    uint8_t rec[BANK_REC];
    int slot = user_index(cur_index) ? (int)(cur_index - NFACT) : bank_free_slot(); /* built-ins save a copy */
    if (slot < 0) {
        app_say("SAVE", "BANK FULL");
        return;
    }
    bank_pack(&cur, rec);
    rec[2] = cur_category;
    rec[3] = CAT_MARK;
    ev_push(EV_PANIC, 0, 0);             /* the flash write stops the sound a moment */
    if (bank_write((uint32_t)slot, rec)) {
        app_say("SAVE", "FAILED");
        return;
    }
    cur_index = NFACT + (uint32_t)slot;
    if (!category_matches(cur_index)) set.category = CAT_USER;
    patch_reference();
    *(QUAD_ON ? &set.quad[cur_part].patch : cur_part ? &set.patch_b : &set.patch) = (uint16_t)cur_index;
    settings_save();
    set_dirty = 0;
    app_say("SAVED", cur.name);
}

static void octave_step(int32_t d)
{
    char t[4];
    const int32_t o = clamp(set.octave + d, -3, 3);
    if (o == set.octave)
        return;
    set.octave = (int8_t)o;
    set_dirty = 1;
    t[0] = o < 0 ? '-' : '+';
    t[1] = (char)('0' + (o < 0 ? -o : o));
    t[2] = 0;
    app_say("OCTAVE", t);
}

static uint32_t seq_track(void) { return MULTI_ON ? cur_part : 0u; }   /* the track the panel is on */
#define SEQ_LONG_MS 500u                 /* SEQ held this long: no page change, the SEQ + key functions instead */

static void input(void)
{
    uint32_t keys, btn = plat_buttons(), k, lit;
    int32_t e;
    seq_midi_flush();
    touch_poll();
    keys = touch_keys();
    if ((btn & (1u << B_ARP)) && !(ui.btn & (1u << B_ARP))) {
        ui.arp_down = 1;
        ui.arp_ms = plat_ms();
    }
    if (ui.arp_down == 1 && plat_ms() - ui.arp_ms >= 500u) {
        ui.arp_down = 2;
        if (ui.page == 6u)
            ui.row = (ui.row + 1u) % PAGES[6].nrows;
        else {
            ui.page = 6;
            ui.row = ui.ux_rows[6];
        }
        if (ann_on()) say_page();
        ui.redraw = UX_ALL;
    }
    if (!(btn & (1u << B_ARP)) && ui.arp_down) {
        if (ui.arp_down == 1) {
            cell_edit(S1P_ARP_ON, cur.values[S1P_ARP_ON] ? -1 : 1);
            app_say("ARP", cur.values[S1P_ARP_ON] ? "ON" : "OFF");
        }
        ui.arp_down = 0;
    }
    if ((btn & (1u << B_REC)) && !(ui.btn & (1u << B_REC))) {
        ui.rec_down = 1;
        ui.rec_ms = plat_ms();
    }
    if (ui.rec_down) {                   /* REC: a tap records (on release); 3 s clears the track, 6 s the sequence */
        const uint32_t held = plat_ms() - ui.rec_ms;
        if (ui.rec_down < 2u && held >= 3000u) {
            ui.rec_down = 2;
            seq_cmd(SQC_CLEAR_TRACK, (int32_t)seq_track());
        }
        if (ui.rec_down < 3u && held >= 6000u) {
            ui.rec_down = 3;
            seq_cmd(SQC_CLEAR_ALL, 0);
        }
        if (!(btn & (1u << B_REC))) {
            if (ui.rec_down == 1) seq_cmd(SQC_REC, 0);
            ui.rec_down = 0;
        }
    }
    {   /* OCT- and OCT+ together: standard <-> bitimbral. One alone: the octave; in bitimbral a tap puts the panel on
         * part L (OCT-) or R (OCT+), and holding it half a second moves the octave */
        const uint32_t both = 1u << B_OCTDN | 1u << B_OCTUP, oct = btn & both, was = ui.btn & both;
        if (oct && !was) {
            ui.oct_ms = plat_ms();
            ui.oct_used = 0;
            ui.oct_step = 0;
            if (!MULTI_ON) {
                const int8_t before = set.octave;
                octave_step(oct & (1u << B_OCTDN) ? -1 : 1);
                ui.oct_step = (int8_t)(set.octave - before);
            }
        }
        if (oct == both && was != both && ui.oct_used != 2u) {
            if (ui.oct_step) {           /* the first of the two had moved the octave */
                set.octave = (int8_t)(set.octave - ui.oct_step);
                ui.oct_step = 0;
            }
            ui.oct_used = 2;
            mode_set(QUAD_ON ? 0 : !BI_ON);
        }
        if (MULTI_ON && oct && oct != both && !ui.oct_used && plat_ms() - ui.oct_ms >= 500u) {
            ui.oct_used = 1;
            octave_step(oct & (1u << B_OCTDN) ? -1 : 1);
        }
        if (!oct && was && was != both && !ui.oct_used && MULTI_ON)
            focus_set(QUAD_ON ? (cur_part + (was & (1u << B_OCTUP) ? 1u : 3u)) % NPARTS : was & (1u << B_OCTUP) ? 1u : 0u);
    }

    if ((btn & (1u << B_SEQ)) && !(ui.btn & (1u << B_SEQ))) {
        ui.seq_ms = plat_ms();
        ui.seq_used = 0;
    }
    /* SEQ as a modifier: at once on the SEQ page, after a long press elsewhere */
    const uint32_t seq_held = ((btn & (1u << B_SEQ)) != 0u) && (plat_ms() - ui.seq_ms >= SEQ_LONG_MS);
    const uint32_t seq_mod = ((btn & (1u << B_SEQ)) != 0u) && (ui.page == PAGE_SEQ || seq_held);
    {
        const uint32_t w2 = white_key_index(2u); /* A */

        if (seq_held) {
            if (!ui.seq_key_hint) {
                ui.seq_key_hint = 1u;
                app_say_priority("~Quantize 1/8-16\n~Del while recording\n#Clone at POS, Del sel", 0, 1);
            }
        } else if (!seq_mod && ui.seq_key_hint) {
            ui.seq_key_hint = 0u;
            seq_cmd(SQC_ERASE_STEP, (int32_t)seq_track());
            ui.redraw = UX_ALL;
        }
        /* only a short tap with no key changes page (or row); a long press or a SEQ + key action does not */
        if (!(btn & (1u << B_SEQ)) && (ui.btn & (1u << B_SEQ)) && !ui.seq_used && plat_ms() - ui.seq_ms < SEQ_LONG_MS) {
            if (ui.page == PAGE_SEQ)
                ui.row = (ui.row + 1u) % PAGES[PAGE_SEQ].nrows;
            else {
                ui.page = PAGE_SEQ;
                ui.row = ui.ux_rows[PAGE_SEQ];
            }
            if (ann_on())
                say_page();
            ui.redraw = UX_ALL;
        }

        if (seq_mod && w2 < NKEYS) {
            const uint8_t erase_active = (uint8_t)(((keys & (1u << w2)) != 0u) && sq_p_run && sq_p_rec);
            const uint8_t prev_active = (uint8_t)(((ui.keys & (1u << w2)) != 0u) && sq_p_run && sq_p_rec);
            if (erase_active != prev_active) {
                seq_cmd(SQC_ERASE_STEP, (int32_t)(seq_track() | ((uint32_t)erase_active << 8)));
            }
        }
    }    
    for (k = 0; k < NKEYS; k++) {            /* key 0 is F3 (MIDI 53) */
        const uint32_t bit = 1u << k;
        if (seq_mod) {
            if ((keys & bit) && !(ui.keys & bit)) {
                ui.seq_used = 1;
            if (k == white_key_index(0u)) {
                    seq_cmd(SQC_QUANT_8, (int32_t)seq_track());
                    ui.redraw = UX_ALL;
                    app_say_priority("QUANTIZE 1/8", 0, 1);
                } else if (k == white_key_index(1u)) {
                    seq_cmd(SQC_QUANT_16, (int32_t)seq_track());
                    ui.redraw = UX_ALL;
                    app_say_priority("QUANTIZE 1/16", 0, 1);
                } else if (k == white_key_index(2u)) {
                    if (sq_p_run && sq_p_rec) {
                        seq_cmd(SQC_ERASE_STEP, (int32_t)(seq_track() | (1u << 8)));
                        app_say_priority("ERASE REC", 0, 1);
                    }
                } else if (k == black_key_index(0u)) {   /* F#: DUPLICATE L.START..L.END to START */
                    seq_cmd(SQC_DUPLICATE, (int32_t)seq_track());
                    ui.redraw = UX_ALL;
                    app_say_priority("DUPLICATED", 0, 1);
                } else if (k == black_key_index(1u)) {   /* G#: CLEAR L.START..L.END */
                    seq_cmd(SQC_CLEAR_LOOP, (int32_t)seq_track());
                    ui.redraw = UX_ALL;
                    app_say_priority("CLEARED", 0, 1);
                }
            }
            continue;
        }
        if (btn & (1u << B_SAVE)) {
            if ((keys & bit) && !(ui.keys & bit)) {
                const uint32_t last_w = last_white_key();
                if (k == last_w) {
                    save_patch();
                    app_say_priority("PRESET SAVED", 0, 1);
                } else if (is_white_key(k)) {
                    for (uint32_t i = 0; i < PACK_COUNT; i++) {
                        if (k == white_key_index(i)) {
                            save_pack(i + 1u);
                            break;
                        }
                    }
                } else {
                    for (uint32_t i = 0; i < PACK_COUNT; i++) {
                        if (k == black_key_index(i)) {
                            load_pack(i + 1u);
                            break;
                        }
                    }
                }
            }
            continue;
        }
        if ((keys & bit) && !(ui.keys & bit)) {
            const uint32_t note = (uint32_t)clamp(53 + (int32_t)k + 12 * set.octave, 0, 127), v = 80 + (touch_vel(k) >> 2 ); /*JSM less velocity v = touch_vel(k);*/
            const uint32_t parts = !QUAD_ON && BI_ON && BI_LAYER ? 3u : 1u << cur_part;
            ui.held_note[k] = (uint8_t)note;
            ui.held_ch[k] = QUAD_ON ? set.quad_ch[cur_part] - 1u : 0u;
            ui.held_part[k] = (uint8_t)parts;
            for (uint32_t p = 0; p < NPARTS; p++) if (parts & (1u << p)) ev_push_to(p, EV_NOTE_ON, note, (int32_t)(v ? v : 1u));
            plat_midi_send(0x09u | (0x90u | (uint32_t)ui.held_ch[k]) << 8 | note << 16 | v << 24, TO_USB | TO_BLE);
        } else if (!(keys & bit) && (ui.keys & bit)) {
            for (uint32_t p = 0; p < NPARTS; p++) if (ui.held_part[k] & (1u << p)) ev_push_to(p, EV_NOTE_OFF, ui.held_note[k], 0);
            plat_midi_send(0x08u | (0x80u | (uint32_t)ui.held_ch[k]) << 8 | (uint32_t)ui.held_note[k] << 16, TO_USB | TO_BLE);
        }
    }
    for (k = 0; k < NB; k++) {
        const uint32_t bit = 1u << k;
        uint32_t pg;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        //if (k == B_ARP || k == B_OCTDN || k == B_OCTUP || k == B_REC)
        if (k == B_ARP || k == B_OCTDN || k == B_OCTUP || k == B_REC || k == B_SEQ)
            continue;
        for (pg = 0; pg < NPAGES && PAGES[pg].button != k; pg++) {}
        if (pg < NPAGES) {                   /* a page; again: its next row */
            if (ui.page == pg)
                ui.row = (ui.row + 1u) % PAGES[pg].nrows;
            else {
                ui.page = pg;
                ui.row = ui.ux_rows[pg];
            }
            if (ann_on())
                say_page();
            ui.redraw = UX_ALL;
        } else if (k == B_SAVE) {
            app_say_priority("~Save parts (x4)\n~Save single patch (x1)\n#Load parts (x4)", 0,1);
            ui.redraw = UX_ALL;
        }
        else if (k == B_PLAY)                /* the sequencer: start / stop */
            seq_cmd(SQC_PLAY, 0);
        else
            app_say("BUTTON", "NOT USED");
    }
    if ((e = plat_enc(EN_PRESET)) != 0) {
        patch_step(e);
        say_patch();
    }
    if ((e = plat_enc(EN_ALGO)) != 0) {
        category_step(e);
        app_say(CATEGORY[set.category], cur.name);
    }
    if ((e = plat_enc(EN_SELECT)) != 0) {
        const uint32_t previous = ui.row;
        ui.row = (uint32_t)clamp((int32_t)ui.row + e, 0, (int32_t)PAGES[ui.page].nrows - 1);
        if (ui.row != previous && ann_on()) say_page();
        ui.redraw = UX_ALL;
    }
    /* K1..K4: the row's four values; a fast turn goes further. */
    if (ui.ux_page != ui.page || ui.ux_row != ui.row) {
        ui.ux_focus = -1;
        ui.ux_page = (uint8_t)ui.page;
        ui.ux_row = (uint8_t)ui.row;
    }
    ui.ux_rows[ui.page] = (uint8_t)ui.row;
    for (k = 0; k < 4u; k++)
        if ((e = plat_enc((int)(EN_K1 + k))) != 0) {
            const uint32_t id = cell_at(ui.page, ui.row, k);
            if (id != X_NONE) {
                ui.ux_focus = (int8_t)k;
                if (id < S1_NPARAMS) ui.ux_last_id = (uint8_t)id;
                ui.redraw |= UX_GRAPH | UX_CELLS; /* also at a parameter's limit */
            }
            cell_edit(id, id == X_RANDOM ? e : e * (e < 0 ? -e : e));
        }
    if (keys != ui.keys || btn != ui.btn)
        ui.redraw = UX_ALL;
    ui.keys = keys;
    ui.btn = btn;
    lit = (btn | 1u << PAGES[ui.page].button) & ~(1u << B_ARP);
    if (cur.values[S1P_ARP_ON])
        lit |= 1u << B_ARP;
    {
        const uint8_t status = (uint8_t)((PART[cur_part]->hold ? 2u : 0u) | (cur.values[S1P_ARP_ON] ? 1u : 0u));
        if (ui.status != status) {
            ui.status = status;
            ui.redraw = UX_ALL;
        }
    }
    if (cur_dirty)
        lit |= 1u << B_SAVE;
    if (sq_p_run) lit |= 1u << B_PLAY;
    if (sq_p_rec) lit |= 1u << B_REC;
    if (BI_ON && !QUAD_ON) lit |= 1u << (cur_part ? B_OCTUP : B_OCTDN);
    plat_play_red(!QUAD_ON && BI_ON && cur_part);
    plat_glow(1);
    const uint32_t key_leds = (btn & (1u << B_SEQ)) ? seq_mode_key_leds() :
                              (btn & (1u << B_SAVE)) ? save_mode_key_leds() : 0u;
    if (((ui.btn & (1u << B_SAVE)) && !(btn & (1u << B_SAVE))) ||
        ((ui.btn & (1u << B_SEQ)) && !(btn & (1u << B_SEQ))))
        ui.redraw = UX_ALL;
    plat_leds(lit, key_leds);
    //plat_leds(lit, keys);
}

void app_input_only(void) { input(); }

static uint32_t peak_cpu, peak_voices, sheds;   /* since the last readout (app_log) */

/* the development readout (tools/fm1_remote.py log): the render's load now and at its highest since the last
 * readout, with the voices that were sounding, and how often an overload dropped a voice */
#if FM1B_MIDI_STAMP
/* The platform's 48-byte SysEx log frame has room for 43 text bytes. */
static void midi_timing_line(void (*line)(const char *), const char *topic, const char *port,
                             const char *key1, uint32_t value1, const char *key2, uint32_t value2)
{
    char text[44] = "sy1 ", number[11];
    text_cat(text, topic); text_cat(text, " "); text_cat(text, port);
    text_cat(text, key1); uint_text(value1, number); text_cat(text, number);
    text_cat(text, key2); uint_text(value2, number); text_cat(text, number);
    line(text);
}

static void midi_timing_log(void (*line)(const char *), const char *port, const volatile midi_timing_t *timing)
{
    midi_timing_line(line, "midi", port, " on ", timing->notes, " off ", timing->releases);
    midi_timing_line(line, "midi", port, " clk ", timing->clocks,
                     " gap_us ", timing->max_clock_gap / PLAT_TICKS_PER_US);
    midi_timing_line(line, "age", port, " max_us ", timing->max_age / PLAT_TICKS_PER_US,
                     " late ", timing->overdue);
    midi_timing_line(line, "age", port, " fut ", timing->future, " pause ", timing->long_clock_gaps);
}
#endif

void app_log(void (*line)(const char *t))
{
    char t[41], n[12];
    t[0] = 0;
    text_cat(t, "sy1 cpu ");
    int_text((int32_t)plat_cpu_pct(), n);
    text_cat(t, n);
    text_cat(t, " peak ");
    int_text((int32_t)peak_cpu, n);
    text_cat(t, n);
    text_cat(t, " voices ");
    int_text((int32_t)peak_voices, n);
    text_cat(t, n);
    text_cat(t, "/");
    int_text((int32_t)voice_budget(), n);
    text_cat(t, n);
    text_cat(t, " shed ");
    int_text((int32_t)sheds, n);
    text_cat(t, n);
    line(t);
    t[0] = 0;                            /* the second core and part R */
    text_cat(t, "sy1 c2 ");
    int_text(plat_cpu2_on(), n); text_cat(t, n);
    text_cat(t, " gu ");
    int_text(plat_cpu2_gave_up(), n); text_cat(t, n);
    text_cat(t, " bad ");
    int_text((int32_t)plat_cpu2_bad(), n); text_cat(t, n);
    text_cat(t, " stk ");
    int_text((int32_t)plat_cpu2_stack(), n); text_cat(t, n);
    text_cat(t, " vb ");
    int_text(s1_active_voices(&synth_b), n); text_cat(t, n);
    line(t);
    t[0] = 0;
    text_cat(t, "sy1 jobs ");
    int_text((int32_t)dual_jobs, n); text_cat(t, n);
    text_cat(t, " self ");
    int_text((int32_t)dual_self, n); text_cat(t, n);
    text_cat(t, " bi ");
    int_text((int32_t)set.bi, n); text_cat(t, n);
    line(t);
    dual_jobs = dual_self = 0;
    peak_cpu = peak_voices = sheds = 0;
#if FM1B_MIDI_STAMP
    midi_timing_log(line, "trs", &trs_timing);
    midi_timing_log(line, "usb", &usb_timing);
#endif
}
#include "ui/nord.h"

/* -------------------------------------------------------------------- SysEx --- */
static void sysex_reply(uint32_t cmd, const uint8_t *d, uint32_t n)   /* d: n data bytes, 7 bits each */
{
    uint8_t f[32];
    uint32_t k = 0, i;
    f[k++] = 0xF0; f[k++] = 0x7D; f[k++] = 0x53; f[k++] = 0x59; f[k++] = 0x31;
    f[k++] = (uint8_t)cmd;
    for (i = 0; i < n && i < 24u; i++)
        f[k++] = d[i] & 0x7Fu;
    f[k++] = 0xF7;
    plat_sysex_send(f, k);
}

int app_sysex(const uint8_t *p, uint32_t n)   /* main loop: the bytes between F0 and F7 (bank.h) */
{
    uint8_t d[24];
    if (n < 5u || p[0] != 0x7Du || p[1] != 0x53u || p[2] != 0x59u || p[3] != 0x31u)
        return 0;
    /* Keep the legacy librarian operating on its own panels, including while QUAD is active. */
    if (QUAD_ON && (p[4] == 0x01u || p[4] == 0x02u || p[4] == 0x05u)) {
        quad_leave();
        const int handled = app_sysex(p, n);
        quad_enter(); mode_push();
        return handled;
    }
    if (p[4] == 0x01u && n >= 7u) {          /* write a slot */
        const uint32_t slot = p[5] | (uint32_t)p[6] << 7;
        uint8_t rec[BANK_REC];
        uint32_t i, got = 0, status = 1;
        for (i = 0; i < BANK_REC; i++)
            rec[i] = 0xFF;
        for (i = 7u; i + 8u <= n && got < BANK_PAYLOAD; i += 8u) {   /* 8 bytes carry 7 */
            uint32_t j;
            for (j = 0; j < 7u && got < BANK_PAYLOAD; j++)
                rec[got++] = (uint8_t)(p[i + 1u + j] | ((p[i] >> j & 1u) << 7));
        }
        if (got == BANK_PAYLOAD && slot < BANK_SLOTS && rec[0] == BANK_USED && rec[1] == 1u) {
            ev_push(EV_PANIC, 0, 0);
            status = bank_write(slot, rec) ? 2u : 0u;
        }
        d[0] = p[5];
        d[1] = p[6];
        d[2] = (uint8_t)status;
        sysex_reply(0x41, d, 3);
        if (!status) {
            char t[8];
            num3(slot + 1u, t);
            app_say("RECEIVED", t);
            quad_bank_refresh((int32_t)slot);
            if (other.index == NFACT + slot && !other.dirty)
                other_select(other.index);
            if (cur_index == NFACT + slot) {
                if (!cur_dirty) patch_select(cur_index);
                else {  /* keep the player's edits, compare them to what is now actually stored */
                    s1_patch stored;
                    uint32_t j;
                    bank_load(slot, &stored);
                    for (j = 0; j < S1_NPARAMS; j++) saved_values[j] = stored.values[j];
                    for (j = 0; j < S1_NAME_LEN; j++) saved_name[j] = stored.name[j];
                    saved_category = patch_category(cur_index);
                    ui.ref_serial++;
                    refresh_dirty();
                }
            }
        }
    } else if (p[4] == 0x02u) {              /* erase all */
        ev_push(EV_PANIC, 0, 0);
        d[0] = bank_erase_all() ? 2u : 0u;
        sysex_reply(0x42, d, 1);
        if (!d[0]) quad_bank_refresh(-1);
        if (user_index(other.index))
            other_select(0);
        if (user_index(cur_index))
            patch_select(0);
        app_say("BANK", "ERASED");
    } else if (p[4] == 0x04u && n >= 7u) {   /* a slot's name */
        const uint32_t slot = p[5] | (uint32_t)p[6] << 7;
        const uint8_t *r = bank_rec(slot);
        uint8_t f[40];
        uint32_t k = 0, i;
        f[k++] = 0xF0; f[k++] = 0x7D; f[k++] = 0x53; f[k++] = 0x59; f[k++] = 0x31; f[k++] = 0x44;
        f[k++] = p[5] & 0x7Fu;
        f[k++] = p[6] & 0x7Fu;
        f[k++] = (uint8_t)bank_used(slot);
        for (i = 0; bank_used(slot) && i < 23u && r[4u + i]; i++)
            f[k++] = r[4u + i] >= 32u && r[4u + i] < 127u ? r[4u + i] : '?';
        f[k++] = 0xF7;
        plat_sysex_send(f, k);
        return 1;                            /* (nothing changed: no redraw) */
    } else if (p[4] == 0x05u && n >= 7u) {   /* empty a slot */
        const uint32_t slot = p[5] | (uint32_t)p[6] << 7;
        uint32_t status = 1;
        if (slot < BANK_SLOTS) {
            ev_push(EV_PANIC, 0, 0);
            status = bank_write(slot, 0) ? 2u : 0u;
        }
        d[0] = p[5];
        d[1] = p[6];
        d[2] = (uint8_t)status;
        sysex_reply(0x45, d, 3);
        if (!status) quad_bank_refresh((int32_t)slot);
        if (!status && other.index == NFACT + slot)
            other_select(0);
        if (!status && cur_index == NFACT + slot)
            patch_select(0);                 /* the patch playing is gone */
    } else if (p[4] == 0x08u && n >= 7u) {   /* the mode (0 standard, 1 bitimbral) and the output (LAY_*); another
                                              * value leaves it as it is, so 7F 7F only asks */
        if (p[5] <= 2u)
            mode_set((int)p[5]);
        if (p[6] < LAY_COUNT) layout_set(p[6]);
        {
            const uint32_t l = QUAD_ON ? (cur_part == 0 ? cur_index : quad_panel[0].index) : cur_part ? other.index : cur_index;
            const uint32_t r = QUAD_ON ? (cur_part == 1 ? cur_index : quad_panel[1].index) : cur_part ? cur_index : other.index;
            const uint32_t sl = user_index(l) ? l - NFACT + 1u : 0u, sr = user_index(r) ? r - NFACT + 1u : 0u;
            d[0] = (uint8_t)MODE_VALUE;
            d[1] = (uint8_t)(QUAD_ON ? set.quad_layout : BI_LAYOUT);
            d[2] = cur_part;
            d[3] = (uint8_t)(QUAD_ON ? set.quad_ch[0] - 1u : CH_L - 1u);     /* the parts' channels, 0 .. 15 */
            d[4] = (uint8_t)(QUAD_ON ? set.quad_ch[1] - 1u : CH_R - 1u);
            d[5] = (uint8_t)(sl & 0x7Fu);    /* the user slot each part plays, 1 .. 1024 (0: a built-in or factory one) */
            d[6] = (uint8_t)(sl >> 7);
            d[7] = (uint8_t)(sr & 0x7Fu);
            d[8] = (uint8_t)(sr >> 7);
            if (QUAD_ON) {
                d[9] = set.quad_ch[2] - 1u; d[10] = set.quad_ch[3] - 1u;
                for (uint32_t part = 2; part < NPARTS; part++) {
                    const uint32_t index = cur_part == part ? cur_index : quad_panel[part].index;
                    const uint32_t slot = user_index(index) ? index - NFACT + 1u : 0;
                    d[11u + (part - 2u) * 2u] = slot & 127u;
                    d[12u + (part - 2u) * 2u] = slot >> 7;
                }
            }
            sysex_reply(0x48, d, QUAD_ON ? 15 : 9);
        }
        return 1;
    } else if (p[4] == 0x09u && n >= 8u) {   /* part p[5] (0 L, 1 R) plays a user slot, as a program change would,
                                              * but any of the 1,024 */
        const uint32_t part = p[5], slot = p[6] | (uint32_t)p[7] << 7;
        uint32_t status = 1;
        if (part < (QUAD_ON ? NPARTS : 2u) && slot < BANK_SLOTS && bank_used(slot)) {
            if (part == cur_part) {
                patch_select(NFACT + slot);
                say_patch();
            } else if (QUAD_ON) quad_select(part, NFACT + slot);
            else other_select(NFACT + slot);
            status = 0;
        }
        d[0] = (uint8_t)part;
        d[1] = p[6] & 0x7Fu;
        d[2] = p[7] & 0x7Fu;
        d[3] = (uint8_t)status;
        sysex_reply(0x49, d, 4);
    } else if (p[4] == 0x0Au && n >= 11u) { /* QUAD settings; 7F leaves each field unchanged */
        if (p[5] < NPARTS) {
            if (QUAD_ON) quad_focus(p[5]); else { set.quad_focus = p[5]; set_dirty = 1; }
        }
        if (p[6] < 2u) quad_routing_set(p[6]);
        for (uint32_t part = 0; part < NPARTS; part++)
            if (p[7u + part] < 16u) channel_set(1, part, p[7u + part] + 1u);
        ui.redraw = UX_ALL;
        d[0] = set.quad_focus; d[1] = set.quad_layout;
        for (uint32_t part = 0; part < NPARTS; part++) d[part + 2u] = set.quad_ch[part] - 1u;
        sysex_reply(0x4A, d, 6);
        return 1;
    } else if (p[4] == 0x0Bu && n >= 9u) { /* Bitimbral routing, layer and channels; 7F keeps a field */
        bi_routing_set(p[5] < 2u ? p[5] : BI_AUDIO, p[6] < 2u ? p[6] : BI_LAYER);
        for (uint32_t part = 0; part < 2u; part++)
            if (p[7u + part] < 16u) channel_set(0, part, p[7u + part] + 1u);
        d[0] = (uint8_t)BI_AUDIO; d[1] = (uint8_t)BI_LAYER;
        d[2] = CH_L - 1u; d[3] = CH_R - 1u;
        sysex_reply(0x4B, d, 4);
        return 1;
    } else if (p[4] == 0x06u && n >= 8u) {   /* complete credits/readmes, read-only and byte-preserving */
        const uint32_t offset = p[5] | (uint32_t)p[6] << 7 | (uint32_t)p[7] << 14;
        uint8_t frame[204];
        uint32_t at = 0, i;
        frame[at++]=0xF0;frame[at++]=0x7D;frame[at++]=0x53;frame[at++]=0x59;frame[at++]=0x31;frame[at++]=0x46;
        frame[at++]=p[5]&127u;frame[at++]=p[6]&127u;frame[at++]=p[7]&127u;
        for(i=0;i<96u && offset+i<sizeof FACTORY500_CREDITS;i++) {
            const uint8_t byte=FACTORY500_CREDITS[offset+i];
            frame[at++]=byte>>4;frame[at++]=byte&15u;
        }
        frame[at++]=0xF7;plat_sysex_send(frame,at);return 1;
    } else if (p[4] == 0x07u && n >= 8u) {   /* a slot's whole record, in two parts: read only */
        const uint32_t slot = p[5] | (uint32_t)p[6] << 7;
        const uint32_t from = p[7] ? BANK_PART : 0u, to = p[7] ? BANK_PAYLOAD : BANK_PART;
        const uint8_t *r = bank_rec(slot);
        const int used = bank_used(slot);
        uint8_t f[10u + (BANK_PART + 6u) / 7u * 8u + 1u];
        uint32_t k = 0, i, j;
        f[k++] = 0xF0; f[k++] = 0x7D; f[k++] = 0x53; f[k++] = 0x59; f[k++] = 0x31; f[k++] = 0x47;
        f[k++] = p[5] & 0x7Fu;
        f[k++] = p[6] & 0x7Fu;
        f[k++] = p[7] ? 1u : 0u;
        f[k++] = (uint8_t)used;
        for (i = from; used && i < to; i += 7u) {   /* 7 bytes as 8, as they came in; the last group padded */
            uint8_t top = 0;
            for (j = 0; j < 7u && i + j < to; j++)
                top |= (uint8_t)((r[i + j] >> 7) << j);
            f[k++] = top;
            for (j = 0; j < 7u; j++)
                f[k++] = i + j < to ? r[i + j] & 0x7Fu : 0u;
        }
        f[k++] = 0xF7;
        plat_sysex_send(f, k);
        return 1;                            /* (nothing changed: no redraw) */
    } else if (p[4] == 0x03u) {              /* user slots only; built-ins consume none of these */
        d[0] = (uint8_t)(bank_count & 0x7Fu);
        d[1] = (uint8_t)(bank_count >> 7);
        d[2] = (uint8_t)(BANK_SLOTS & 0x7Fu);
        d[3] = (uint8_t)(BANK_SLOTS >> 7);
        d[4] = 15u;                           /* bit 0: records; bit 1: parts; bit 2: QUAD; bit 3: Bitimbral settings */
        sysex_reply(0x43, d, 5);
    } else if (p[4] == 0x0Cu && n >= 6u) {   /* current sequence (seq_cur) for MIDI export, no heap */
        const uint8_t sub = p[5];
        if (sub == 0u) {
            /* Metadata: [bars, sig3, count_lo, count_hi, bpm_lo, bpm_hi, active_seq_idx] */
            const uint16_t bpm = (seq_cur.bpm >= 30u && seq_cur.bpm <= 300u) ? seq_cur.bpm : (uint16_t)set.tempo;
            d[0] = seq_cur.bars & 0x7Fu;
            d[1] = seq_cur.sig3 & 0x01u;
            d[2] = (uint8_t)(seq_cur.count & 0x7Fu);
            d[3] = (uint8_t)((seq_cur.count >> 7) & 0x7Fu);
            d[4] = (uint8_t)(bpm & 0x7Fu);
            d[5] = (uint8_t)((bpm >> 7) & 0x7Fu);
            d[6] = sq.active & 0x7Fu;
            sysex_reply(0x4C, d, 7);
            return 1;
        } else if (sub == 1u && n >= 8u) {
            /* Chunk of up to 16 notes (128 bytes raw -> 144 bytes 7-bit packed) */
            enum { CHUNK_NOTES = 16u, CHUNK_RAW = CHUNK_NOTES * sizeof(seqnote_t) };
            static uint8_t chunk_frame[10u + ((CHUNK_RAW + 6u) / 7u) * 8u + 1u];
            const uint32_t start = (uint32_t)(p[6] & 0x7Fu) | ((uint32_t)(p[7] & 0x7Fu) << 7);
            uint32_t n_notes = 0u;
            if (start < (uint32_t)seq_cur.count) {
                n_notes = (uint32_t)seq_cur.count - start;
                if (n_notes > CHUNK_NOTES) n_notes = CHUNK_NOTES;
            }
            {
                const uint32_t raw_len = n_notes * (uint32_t)sizeof(seqnote_t);
                const uint8_t *raw = (const uint8_t *)&seq_cur.note[start];
                uint32_t k = 0u, i, j;

                chunk_frame[k++] = 0xF0;
                chunk_frame[k++] = 0x7D; chunk_frame[k++] = 0x53; chunk_frame[k++] = 0x59; chunk_frame[k++] = 0x31;
                chunk_frame[k++] = 0x4C;
                chunk_frame[k++] = 1u;
                chunk_frame[k++] = p[6] & 0x7Fu;
                chunk_frame[k++] = p[7] & 0x7Fu;
                chunk_frame[k++] = (uint8_t)n_notes;

                for (i = 0u; i < raw_len; i += 7u) {
                    uint8_t top = 0u;
                    for (j = 0u; j < 7u && i + j < raw_len; j++)
                        top |= (uint8_t)(((raw[i + j] >> 7) & 1u) << j);
                    chunk_frame[k++] = top;
                    for (j = 0u; j < 7u; j++)
                        chunk_frame[k++] = (i + j < raw_len) ? (raw[i + j] & 0x7Fu) : 0u;
                }
                chunk_frame[k++] = 0xF7;
                plat_sysex_send(chunk_frame, k);
            }
            return 1;
        }
    } else
        return 0;
    ui.redraw = UX_ALL;
    return 1;
}

/* ------------------------------------------------------------------- start --- */
void app_init(void)
{
    s1_config cfg;
    int loaded;
    ux_live = (ux_live_t){0};
    ux_audio = (ux_live_t){0};
    ux_audio_frames = ux_track_age = 0;
    ux_render_generation = ux_wanted_generation = 0;
    ux_track = -1;
    set = (settings_t){0};
    seq_init();
    loaded = plat_store_load(OBJ_SETTINGS, &set, sizeof set);
    if ((loaded != (int)sizeof set && loaded != (int)SET_V4_BYTES && loaded != (int)SET_V3_BYTES && loaded != (int)SET_V2_BYTES && loaded != SET_LEGACY_BYTES) || set.magic != SET_MAGIC ||
        set.octave < -3 || set.octave > 3 || set.voices < 1u || set.voices > S1_MAX_VOICES || set.tempo < 30u ||
        set.tempo > 300u)
        settings_defaults();
    if (set.spare[0] != CAT_COUNT) {     /* saved before 0.5's 13 categories: USER was 9 and FACTORY 10 */
        if (set.category == 9u || set.category == 10u) set.category += CAT_USER - 9u;
        if (set.category_b == 9u || set.category_b == 10u) set.category_b += CAT_USER - 9u;
        set.spare[0] = CAT_COUNT;
    }
    if (set.category >= CAT_COUNT)
        set.category = CAT_ALL;
    if (set.drone_replace > 1)
        set.drone_replace = 0;
    if (set.display >= DISPLAY_COUNT)
        set.display = DISPLAY_NORD;
    if (loaded == SET_LEGACY_BYTES || BI_LAYOUT >= LAY_COUNT || (set.bi & 0xF0u)) {
        set.bi = 0;
        set.patch_b = 0;
    }
    if (!BI_ON)
        set.bi &= (uint8_t)~8u;
    if (set.ch_l > 16u || set.ch_r > 16u)
        set.ch_l = set.ch_r = 0;
    if (set.category_b >= CAT_COUNT)
        set.category_b = CAT_ALL;
    if (loaded < (int)SET_V4_BYTES || set.octave_b < -3 || set.octave_b > 3 || set.voices_b < 1u ||
        set.voices_b > S1_MAX_VOICES || set.drone_b > 1u) {   /* settings from before the parts had their own */
        set.octave_b = set.octave;
        set.voices_b = set.voices;
        set.drone_b = set.drone_replace;
    }
    if (loaded != (int)sizeof set || set.quad_version != 1u) quad_defaults();
    for (uint32_t p = 0; p < NPARTS; p++) {
        if (set.quad_ch[p] < 1 || set.quad_ch[p] > 16) set.quad_ch[p] = p + 1;
        if (set.quad[p].voices < 1 || set.quad[p].voices > 5) set.quad[p].voices = 3;
        if (set.quad[p].octave < -3 || set.quad[p].octave > 3) set.quad[p].octave = 0;
        if (set.quad[p].drone > 1) set.quad[p].drone = 0;
        if (set.quad[p].category >= CAT_COUNT) set.quad[p].category = CAT_ALL;
    }
    for (uint32_t p = 0; p < 2u; p++) if (set.quad[p].voices + set.quad[p + 2].voices > QUAD_CORE_VOICES)
        set.quad[p].voices = set.quad[p + 2].voices = 3;
    if (set.quad_layout > 1) set.quad_layout = LAY_SPLIT;
    if (set.quad_focus > 3) set.quad_focus = 0;
    const int restore_quad = set.quad_enabled == 1u;
    set.quad_enabled = 0;
    quad_initialized = 0;
    w_quad = a_quad = 0;
    set.spare[1] = (uint8_t)(loaded >= (int)sizeof set && BI_LAYOUT == LAY_SPLIT && set.spare[1] == 1u);
    cfg.sample_rate = SR;
    cfg.max_voices = set.voices;
    cfg.delay_buf = legacy_delay;
    cfg.delay_len = DELAY_LEN;
    cfg.chorus_buf = legacy_chorus;
    cfg.chorus_len = CHORUS_LEN;
    s1_init(&synth, &cfg);
    cfg.delay_buf = delay_buf_b;
    cfg.delay_len = DELAY_LEN_B;
    cfg.chorus_buf = chorus_buf_b;
    s1_init(&synth_b, &cfg);
    cfg.delay_buf = 0; cfg.delay_len = 0; cfg.chorus_buf = 0;
    s1_init(&synth_c, &cfg); s1_init(&synth_d, &cfg);
    reverb_init(); // JSM
    (void)plat_cpu2_set(1);              /* -1: one core, part B renders on the first */
    {                                    /* as saved, the plain fields are the part's the panel was on */
        const uint32_t on_r = set.bi & 8u;
        synth.cfg.max_voices = on_r ? set.voices_b : set.voices;
        synth_b.cfg.max_voices = on_r ? set.voices : set.voices_b;
        synth.drone_replace = on_r ? set.drone_b : set.drone_replace;
        synth_b.drone_replace = on_r ? set.drone_replace : set.drone_b;
    }
    w_bi = a_bi = (uint8_t)BI_ON;
    w_layout = a_layout = (uint8_t)BI_AUDIO;
    w_layer = a_layer = (uint8_t)(BI_ON && BI_LAYER);
    w_ch[0] = a_ch[0] = (uint8_t)(CH_L - 1u);
    w_ch[1] = a_ch[1] = (uint8_t)(CH_R - 1u);
    macro_seen = 0;
    w_focus = cur_part = 0;
    ux_refocus = 0;
#if FM1B_MIDI_STAMP
    usb_timing = trs_timing = (midi_timing_t){0};
#endif
    clk_n = clk_t0 = clk_last = ext_tempo = 0;
    clk_live = 0;
    for (uint32_t p = 0; p < NPARTS; p++) { want_program[p] = -1; patch_ready[p] = 0; variations[p] = (variation_t){0}; }
    ev_overflow = 0;
    for (uint32_t p = 0; p < NPARTS; p++) s1_set_tempo(PART[p], (float)set.tempo);
    bank_scan();
    {
        /* as saved, category is the part's the panel was on and category_b the other's */
        const uint32_t on_r = set.bi & 8u;
        const uint8_t cat_l = on_r ? set.category_b : set.category, cat_r = on_r ? set.category : set.category_b;
        uint32_t i;
        cur_part = 1;                    /* part R first, then L */
        set.category = cat_r;
        patch_select(set.patch_b);
        set.category_b = cat_l;
        if (!on_r) {                     /* (the swaps below exchange the parts' settings: R's in the plain fields first) */
            const uint8_t v = set.voices, dr = set.drone_replace;
            const int8_t o = set.octave;
            set.voices = set.voices_b; set.voices_b = v;
            set.drone_replace = set.drone_b; set.drone_b = dr;
            set.octave = set.octave_b; set.octave_b = o;
        }
        ui.page = ui.row = other.page = other.row = 0;
        for (i = 0; i < 9u; i++)
            ui.ux_rows[i] = other.ux_rows[i] = 0;
        part_swap();                     /* R's patch and settings into the other part's place: the panel on L */
        patch_select(set.patch);
        if (on_r)
            part_swap();
    }
    if (restore_quad) { quad_enter(); mode_push(); }
    set_dirty = 0;
}

void app_ui_init(void)
{
    ui.ux_focus = -1;
    ui.ux_last_id = X_NONE;
    ui.ux_page = (uint8_t)ui.page;
    ui.ux_row = (uint8_t)ui.row;
    ui.seq_key_hint = 0;
    ux_cache_valid = 0;
    touch_on(1);
    lcd_fill(0, 0, 240, 240, C_BLACK);
    ui.redraw = UX_ALL;
}

void app_frame(void)
{
    static uint32_t last_save, last_seq_save, last_stat, midi_seen, midi_at, displayed_tempo, displayed_clock;
    const uint32_t now = plat_ms();
    input();
    speak();
    const int was_moving = ux_motion();
    if (ux_read_live()) {
        if (was_moving || ux_motion()) ui.redraw |= UX_GRAPH;
        const uint32_t voices = QUAD_ON ? all_voices() : ux_live.voices;
        if (shown_voices != voices) {
            shown_voices = voices;
            ui.redraw |= UX_FOOT;
        }
    }
    if (midi_notes != midi_seen) { midi_seen = midi_notes; midi_at = now; }
    if (shown_midi != (uint32_t)(midi_at && now - midi_at < 150u)) {
        shown_midi = midi_at && now - midi_at < 150u;
        ui.redraw |= UX_FOOT;
    }
    const uint32_t tempo = ext_tempo ? ext_tempo : set.tempo;
    if (tempo != displayed_tempo || (ext_tempo != 0) != displayed_clock) {
        displayed_tempo = tempo;
        displayed_clock = ext_tempo != 0;
        ui.redraw |= UX_GRAPH | UX_CELLS | UX_FOOT;
    }
    {                                        /* a Circuit knob moved: its part and label, what it does, the value */
        static uint32_t macro_shown;
        const uint32_t seen = macro_seen;
        if (seen != macro_shown) {
            const uint32_t p = seen >> 3 & 3u, m = seen & 7u, id = MACRO[m][0].id;
            const int32_t *const base = p == cur_part ? cur.values : QUAD_ON ? quad_panel[p].cur.values : other.cur.values;
            char a[24], b[32];
            const char *unit;
            macro_shown = seen;
            a[0] = 0; text_cat(a, QUAD_ON ? QUAD_LABEL[p] : p ? "R " : "L "); text_cat(a, MACRO_NAME[m]);
            b[0] = 0; text_cat(b, ux_label(id)); text_cat(b, " ");
            {
                char *end = b;
                while (*end) end++;
                ux_value(id, macro_param(base, m, 0, (float)mac[p].target[m]), end, &unit);
            }
            if (unit[0]) { text_cat(b, " "); text_cat(b, unit); }
            app_say(a, b);
        }
    }
    {                                        /* a program change: the list's patch of that number, if there is one */
        uint32_t p;
        for (p = 0; p < (QUAD_ON ? NPARTS : 2u); p++)
            if (want_program[p] >= 0) {
                const uint32_t i = (uint32_t)want_program[p];
                want_program[p] = -1;
                if (i >= list_count() || !list_has(i))
                    continue;
                if (p == cur_part) {
                    patch_select(i);
                    say_patch();
                } else
                    if (QUAD_ON) quad_select(p, i); else other_select(i);
            }
    }
    if (QUAD_ON) quad_sync();
    if (shed && QUAD_ON) {
        quad_shed();
        shed = 0; sheds++; cpu_sheds++;
    }
    if (shed) {                              /* the render ran out of time: one voice fewer */
        shed = 0;
        sheds++;
        cpu_sheds++;
        ui.redraw |= UX_FOOT | UX_GRAPH | UX_CELLS;
        /* the part with the most voices sounding gives one up */
        const uint32_t p = BI_ON && s1_active_voices(PART[cur_part ^ 1u]) > s1_active_voices(PART[cur_part]) ?
            cur_part ^ 1u : cur_part;
        uint8_t *const limit = p == cur_part ? &set.voices : &set.voices_b;
        if (*limit > 2u) {
            (*limit)--;
            set_dirty = 1;
            ev_push_to(p, EV_VOICES, 0, *limit);
            app_say("CPU FULL", "FEWER VOICES");
        }
    }
    {                                        /* the sequencer: its notices, and a redraw when what the SEQ page shows moved */
        static uint32_t seen;
        const uint8_t notice = sq_p_notice;
        const uint32_t sig = (uint32_t)sq_p_run | (uint32_t)sq_p_rec << 1 | (uint32_t)sq_p_bar << 2 |
                            (uint32_t)sq_p_count << 12 | (uint32_t)sq_p_active << 22 | (uint32_t)sq_p_edit << 24;
        if (notice) {
            sq_p_notice = 0;
            ui.seq_notice = notice;
            ui.seq_until = now + 2000u;
            app_say("SEQ", SEQ_NOTICE[notice < SQN_COUNT ? notice : 0]);
            ui.redraw |= UX_GRAPH;
        }
        if (ui.seq_notice && now >= ui.seq_until) {
            ui.seq_notice = 0;
            ui.redraw |= UX_GRAPH;
        }
        if (sig != seen) {
            if ((seen & 3u) != (sig & 3u) && ann_on()) app_say("SEQ", sq_p_rec ? "RECORDING" : sq_p_run ? "PLAY" : "HAS NOTES");
            if (((seen >> 24) & 0xFFu) != ((sig >> 24) & 0xFFu)) {
                ux_cache_valid = 0;
                ui.redraw = UX_ALL;
            }
            seen = sig;
            ui.redraw |= UX_GRAPH | UX_CELLS | UX_FOOT;
        }
    }
    seq_frame();
    {
        static uint8_t last_seq_active = 0xFFu;
        if (sq_p_active != last_seq_active) {
            const uint16_t seq_bpm = seq_cur.bpm;
            last_seq_active = sq_p_active;
            if (seq_bpm >= 30u && seq_bpm <= 300u && (uint32_t)seq_bpm != (uint32_t)set.tempo) {
                set.tempo = seq_bpm;
                set_dirty = 1;
                ev_push(EV_TEMPO, 0, (int32_t)seq_bpm);
                ui.redraw |= UX_GRAPH | UX_CELLS | UX_FOOT;
            }
        }
    }
    if (seq_any_dirty() && !sq_swap && !sq_p_run && ev_r == ev_w && !ui.keys && !all_voices() && now - last_seq_save >= 5000u) {
        last_seq_save = now;             /* the flash write stops the sound a moment: only when nothing is going on */
        seq_save_pending();
    }
    if (now - last_stat >= 250u) {           /* the footer's numbers, four times a second */
        const uint32_t v = all_voices(), cpu = plat_cpu_pct();
        last_stat = now;
        if (cpu > peak_cpu)
            peak_cpu = cpu;
        if (cpu > cpu_high) cpu_high = cpu;
        if (v > peak_voices)
            peak_voices = v;
        if (v != shown_voices || cpu != shown_cpu) {
            shown_voices = v;
            shown_cpu = cpu;
            ui.redraw = UX_ALL;
        }
    }
    if (set_dirty && !ui.keys && !all_voices() && now - last_save >= 5000u) {
        last_save = now;
        if (settings_save() == 0)
            set_dirty = 0;
    }
    if (ui.msg_until && now >= ui.msg_until) {
        ui.msg_until = 0;
        ui.msg_priority = 0;
        ui.msg[0][0] = 0;
        ui.msg[1][0] = 0;
        ui.msg[2][0] = 0;
        ui.redraw |= UX_CELLS;
    }
    if (ui.redraw) {
        const uint32_t areas = ui.redraw;
        ui.redraw = 0;
        ux_draw(areas);
    }
    ux_vumeter(); // JSM
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "patch"))
        *got = (int)cur_index;
    else if (!strcmp(what, "count"))
        *got = (int)bank_count;
    else if (!strcmp(what, "factory")) *got = FACTORY500_COUNT;
    else if (!strcmp(what, "voices"))
        *got = s1_active_voices(&synth);
    else if (!strcmp(what, "voicesb")) *got = s1_active_voices(&synth_b);
    else if (!strcmp(what, "voicesc")) *got = s1_active_voices(&synth_c);
    else if (!strcmp(what, "voicesd")) *got = s1_active_voices(&synth_d);
    else if (!strcmp(what, "mode")) *got = MODE_VALUE;
    else if (!strncmp(what, "qch", 3) && what[3] >= '1' && what[3] <= '4' && !what[4])
        *got = set.quad_ch[what[3] - '1'];
    else if (!strcmp(what, "layout")) *got = QUAD_ON ? set.quad_layout : (int)BI_AUDIO;
    else if (!strcmp(what, "layer")) *got = !QUAD_ON && BI_ON && BI_LAYER;
    else if (!strcmp(what, "part")) *got = cur_part;
    else if (!strcmp(what, "patchb")) *got = (int)(cur_part ? set.patch : set.patch_b);
    else if (!strcmp(what, "arpstep")) *got = PART[cur_part]->arp_step;
    else if (!strcmp(what, "clkpos")) *got = (int)PART[cur_part]->clk_pos;
    else if (!strcmp(what, "arpext")) *got = PART[cur_part]->arp_ext;
    else if (!strcmp(what, "chl")) *got = (int)CH_L;
    else if (!strcmp(what, "chr")) *got = (int)CH_R;
    else if (!strcmp(what, "maxvb")) *got = set.voices_b;
    else if (!strcmp(what, "maxv"))
        *got = set.voices;
    else if (!strcmp(what, "page"))
        *got = (int)ui.page;
    else if (!strcmp(what, "row"))
        *got = (int)ui.row;
    else if (!strcmp(what, "ux_focus"))
        *got = ui.ux_focus;
    else if (!strcmp(what, "display")) *got = set.display;
    else if (!strcmp(what, "ux_note")) *got = ux_live.active ? ux_live.note : -1;
    else if (!strcmp(what, "ux_stage")) *got = ux_live.stage[0];
    else if (!strcmp(what, "ux_live")) *got = (int)ux_live.sequence;
    else if (!strcmp(what, "dirty"))
        *got = cur_dirty;
    else if (!strcmp(what, "octave"))
        *got = set.octave;
    else if (!strcmp(what, "tempo"))
        *got = (int)(ext_tempo ? ext_tempo : set.tempo);
    else if (!strcmp(what, "seqrun")) *got = sq_p_run;
    else if (!strcmp(what, "seqrec")) *got = sq_p_rec;
    else if (!strcmp(what, "seqpos")) *got = sq_p_pos;
    else if (!strcmp(what, "seqbar")) *got = sq_p_bar;
    else if (!strcmp(what, "seqcount")) *got = sq_p_count;
    else if (!strcmp(what, "seqfree")) *got = (int)seq_free();
    else if (!strcmp(what, "hold"))
        *got = PART[cur_part]->hold;
    else if (!strcmp(what, "category"))
        *got = set.category;
    else if (what[0] == 'p' && what[1] >= '0' && what[1] <= '9')   /* pN: the playing patch's parameter N */
        *got = (int)cur.values[atoi(what + 1) % S1_NPARAMS];
    else if (what[0] == 'e' && what[1] >= '0' && what[1] <= '9')   /* eN: the same as the engine has it */
        *got = (int)s1_get_param(PART[cur_part], atoi(what + 1));
    else
        return 0;
    return 1;
}
#endif
