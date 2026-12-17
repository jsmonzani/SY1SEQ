/* SPDX-License-Identifier: GPL-3.0-only */
/* Optimized Dattorro-style plate reverb:
 * - Fits under 128 KiB in 32-bit float (~121.5 KiB) at ~44.1 - 45.1 kHz
 * - Dark damping & extended decay range for long, non-metallic tails
 * - Reduced CPU load: 2 input diffusers, 4 output taps/side, decimated LFO, compile-time lengths
 */

#define DS(n) (((n) * 14110 + 5000) / 10000)  /* Scaled for ~45.1 kHz while keeping buffer < 128 KiB */
#define PRE_N 442                              /* ~9.8 ms predelay */
#define EXC   DS(16)                           /* Tank allpass modulation depth (~23 samples) */

enum {
    L_PRE,
    L_IN1,
    L_IN3,
    L_APL,
    L_D1L,
    L_AP2L,
    L_D2L,
    L_APR,
    L_D1R,
    L_AP2R,
    L_D2R,
    L_N
};

/* Precomputed compile-time lengths (coprime/irregular ratios preserved) */
enum {
    LEN_IN1  = DS(142),
    LEN_IN3  = DS(379),
    LEN_APL  = DS(672),
    LEN_D1L  = DS(4453),
    LEN_AP2L = DS(1800),
    LEN_D2L  = DS(3720),
    LEN_APR  = DS(908),
    LEN_D1R  = DS(4217),
    LEN_AP2R = DS(2656),
    LEN_D2R  = DS(3163),

    /* Output tap offsets */
    TAP_L1 = DS(266),
    TAP_L2 = DS(2974),
    TAP_L3 = DS(1913),
    TAP_L4 = DS(1066),

    TAP_R1 = DS(353),
    TAP_R2 = DS(3627),
    TAP_R3 = DS(1228),
    TAP_R4 = DS(2111)
};

static const int DL_LEN[L_N] = {
    PRE_N,
    LEN_IN1,
    LEN_IN3,
    LEN_APL + EXC + 2,
    LEN_D1L,
    LEN_AP2L,
    LEN_D2L,
    LEN_APR + EXC + 2,
    LEN_D1R,
    LEN_AP2R,
    LEN_D2R
};

#define DL_TOTAL (PRE_N + LEN_IN1 + LEN_IN3 + LEN_APL + LEN_D1L + LEN_AP2L + LEN_D2L + \
                  LEN_APR + LEN_D1R + LEN_AP2R + LEN_D2R + 2 * (EXC + 2))

/* 31,106 floats = 124,424 bytes (~121.5 KiB) */
static float pl_buf[DL_TOTAL] PLAT_POOL;

typedef struct {
    float *b;
    int n, i;
} dl_t;

static dl_t dl[L_N];

static float pl_bw, pl_damp_l, pl_damp_r;
static float pl_decay = 0.75f, pl_dd2 = 0.5f;
static float pl_damp_coeff = 0.28f; /* Lower = darker tail (0.20f - 0.35f recommended) */
static float lfo_s, lfo_c = 1.0f;
static int lfo_div = 0;

static inline float tap(const dl_t *d, int k)
{
    int j = d->i - k;
    return d->b[j < 0 ? j + d->n : j];
}

static inline void push(dl_t *d, float x)
{
    d->b[d->i] = x;
    if (++d->i >= d->n)
        d->i = 0;
}

static inline float allpass(dl_t *d, int len, float x, float g)
{
    float z = tap(d, len);
    float v = x - g * z;
    push(d, fm_flush(v));
    return z + g * v;
}

static inline float allpass_mod(dl_t *d, float len, float x, float g)
{
    int k = (int)len;
    float f = len - (float)k;
    float z0 = tap(d, k);
    float z1 = tap(d, k + 1);
    float z = z0 + (z1 - z0) * f;
    float v = x - g * z;
    push(d, fm_flush(v));
    return z + g * v;
}

static inline void reverb(float in, float *ol, float *or_)
{
    float x, a, b;
    float fb_l = tap(&dl[L_D2R], LEN_D2R);
    float fb_r = tap(&dl[L_D2L], LEN_D2L);

    /* Predelay & dark input lowpass */
    push(&dl[L_PRE], in);
    x = tap(&dl[L_PRE], PRE_N);
    pl_bw = fm_flush(pl_bw + 0.55f * (x - pl_bw));

    /* 2 input diffusers instead of 4 */
    x = allpass(&dl[L_IN1], LEN_IN1, pl_bw, 0.75f);
    x = allpass(&dl[L_IN3], LEN_IN3, x, 0.625f);

    /* Decimated ~0.9 Hz quadrature LFO (updated every 8 samples) */
    if ((++lfo_div & 7) == 0) {
        float s = lfo_s + 0.001024f * lfo_c;
        float c = lfo_c - 0.001024f * s;
        lfo_s = s;
        lfo_c = c;
    }

    /* Left tank half */
    a = allpass_mod(&dl[L_APL], (float)LEN_APL + (float)EXC * lfo_s, x + pl_decay * fb_l, -0.7f);
    push(&dl[L_D1L], a);
    b = tap(&dl[L_D1L], LEN_D1L);
    pl_damp_l = fm_flush(pl_damp_l + pl_damp_coeff * (b - pl_damp_l));
    b = allpass(&dl[L_AP2L], LEN_AP2L, pl_damp_l * pl_decay, pl_dd2);
    push(&dl[L_D2L], b);

    /* Right tank half */
    a = allpass_mod(&dl[L_APR], (float)LEN_APR + (float)EXC * lfo_c, x + pl_decay * fb_r, -0.7f);
    push(&dl[L_D1R], a);
    b = tap(&dl[L_D1R], LEN_D1R);
    pl_damp_r = fm_flush(pl_damp_r + pl_damp_coeff * (b - pl_damp_r));
    b = allpass(&dl[L_AP2R], LEN_AP2R, pl_damp_r * pl_decay, pl_dd2);
    push(&dl[L_D2R], b);

    /* 4 taps per channel instead of 7 */
    *ol = 0.85f * (tap(&dl[L_D1R], TAP_L1) + tap(&dl[L_D1R], TAP_L2)
                 - tap(&dl[L_AP2R], TAP_L3) - tap(&dl[L_D2L], TAP_L4));

    *or_ = 0.85f * (tap(&dl[L_D1L], TAP_R1) + tap(&dl[L_D1L], TAP_R2)
                  - tap(&dl[L_AP2L], TAP_R3) - tap(&dl[L_D1R], TAP_R4));
}

static void reverb_init(void)
{
    float *p = pl_buf;
    int k, i;
    for (k = 0; k < L_N; k++) {
        dl[k].b = p;
        dl[k].n = DL_LEN[k];
        dl[k].i = 0;
        p += DL_LEN[k];
    }
    for (i = 0; i < DL_TOTAL; i++)
        pl_buf[i] = 0.0f;

    pl_bw = pl_damp_l = pl_damp_r = 0.0f;
    lfo_s = 0.0f;
    lfo_c = 1.0f;
    lfo_div = 0;
}

static void reverb_size(float v01) /* v01 in [0..1]: medium room to very long dark hall */
{
    pl_decay = 0.45f + 0.50f * v01; /* Up to 0.95f for very long tails */
    pl_dd2 = fm_clampf(pl_decay + 0.15f, 0.25f, 0.5f);
}

static void reverb_tone(float brightness01) /* Optional helper: 0.0f = very dark, 1.0f = brighter */
{
    pl_damp_coeff = 0.16f + 0.34f * fm_clampf(brightness01, 0.0f, 1.0f);
}
static float reverb_get_size(void) /* Returns v01 in [0..1] from pl_decay */
{
    /* pl_decay = 0.45f + 0.50f * v01  =>  v01 = (pl_decay - 0.45f) / 0.50f */
    float v01 = (pl_decay - 0.45f) / 0.50f;
    return fm_clampf(v01, 0.0f, 1.0f);
}

static float reverb_get_tone(void) /* Reurns brightness01 in [0..1] from pl_damp_coeff */
{
    /* pl_damp_coeff = 0.16f + 0.34f * brightness01  =>  brightness01 = (pl_damp_coeff - 0.16f) / 0.34f */
    float brightness01 = (pl_damp_coeff - 0.16f) / 0.34f;
    return fm_clampf(brightness01, 0.0f, 1.0f);
}