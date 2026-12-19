// Application au moteur de reverb : seq_cur.reverb_size et seq_cur.reverb_tone sont maintenant stockés dans la séquence ; il faudra simplement les pousser vers ton traitement de reverb au chargement (seq_load) et lorsque l'utilisateur modifie ces paramètres (en marquant sq_dirty[sq.active] = 1
/* The free-flow sequencer: 4 sequences of up to 128 bars, 4 tracks (one per part) sharing each sequence's note pool.
 * Part of the unity build (included by app.c, after ev_push_to).
 *
 * Who owns what:
 *   - the audio interrupt owns the notes, the clock, the position and the record/play state. The main loop only sends
 *     commands (EV_SEQ in the event ring, so they stay in order with the notes) and reads the sq_p_* snapshot;
 *   - the main loop owns the knobs' mirrors (seq_ui_*) and the flash writes (idle only: stopped, keys up, silent);
 *   - MIDI out is queued by the audio interrupt (sq_out) and sent by the main loop (seq_midi_flush), like every other
 *     plat_midi_send of the app.
 * Time: 24 ticks per quarter note from the active tempo (no external clock phase), a free-running global tick counter
 * so that a start lands on the next 1/16 (6 ticks). A note is stored at the tick it was pressed in (the last tick
 * already played, so it is never played twice), with the tick it was released in as its end. */
#pragma once

#define NSEQ 4u
#define SEQSIZE 470u                     /* 470 * 8 + 18 bytes of header/tail = 3778 <= ST_PAYLOAD_MAX (3840) */
#define SEQ_MAX_BARS 255u
#define SEQ_MAGIC 0x53513031u            /* "SQ01" */
#define SEQ_DIV 110250u                  /* frames * bpm per tick: 44100 * 60 / 24 */
#define SEQ_OUT 256u

typedef struct {
    uint16_t time;      /* first tick (0 .. bars * ticks per bar - 1) */
    uint16_t duration;  /* ticks, 0 while the note is still held */
    uint8_t  note;      /* MIDI note 0 .. 127 */
    uint8_t  velocity;  /* 1 .. 127 */
    uint8_t  track;     /* 0 .. 3 */
    uint8_t  reserved;  /* 0 */
} seqnote_t;
_Static_assert(sizeof(seqnote_t) == 8, "seqnote_t must be 8 bytes");

typedef struct {
    uint32_t magic;
    uint16_t count;     /* notes used in the pool */
    uint8_t bars;       /* 1 .. 255 */
    uint8_t sig3;       /* 0: 4/4 (96 ticks a bar), 1: 3/4 (72) */
    seqnote_t note[SEQSIZE];
    uint16_t bpm;       /* appended at end for backward compatibility (30 .. 300) */
    float reverb_size;  /* 0.0 .. 1.0 (default 0.75) */
    float reverb_tone;  /* 0.0 .. 1.0 (default 0.5) */
    float reverb_volume;/* 0.0 .. 1.0 (default 0.5) */
    //uint8_t quad_voices[4]; /* unused yet: global voices limit per QUAD part (1..5, default 3) */
} seq_t;
_Static_assert(sizeof(seq_t) <= 3840u, "seq_t exceeds ST_PAYLOAD_MAX");
_Static_assert(SEQ_MAX_BARS * 96u <= 65535u, "a sequence's ticks must fit seqnote_t.time");

enum {
    SQC_BARS, SQC_SIG, SQC_REC, SQC_PLAY, SQC_CLOSE,
    SQC_CLEAR_TRACK, SQC_CLEAR_ALL,
    SQC_QUANT_8, SQC_QUANT_16, SQC_ERASE_STEP,
    SQC_DUPLICATE, SQC_CLEAR_LOOP
};
enum { SQN_NONE, SQN_T1, SQN_T2, SQN_T3, SQN_T4, SQN_ALL, SQN_FULL,   /* notices for the status line */
       SQN_DUP, SQN_LCLR, SQN_NOLOOP, SQN_STIN, SQN_OVER, SQN_FIT, SQN_COUNT };
static const char *const SEQ_NOTICE[SQN_COUNT] = {"", "T.1 CLEARED", "T.2 CLEARED", "T.3 CLEARED", "T.4 CLEARED", "SEQ CLEARED", "SEQ FULL",
    "LOOP COPIED", "LOOP CLEARED", "NO LOOP", "START IN LOOP", "COPY OVERLAPS", "COPY TOO LONG"};


#define METRO_CLICK_SAMPLES  140u     /* total click length in samples (e.g. 60..140) */
#define METRO_LP_SHIFT       2u       /* 1-pole low-pass: y += (x - y) >> METRO_LP_SHIFT */
#define METRO_GAIN_Q15       18000     /* output level in Q15 (~0.7) */
#define METRO_TICKS_PER_BEAT 24u      /* 24 ticks per quarter note */

typedef struct {
    uint8_t  active;
    uint32_t rng;
    uint32_t rem;
    uint32_t total;
    int32_t  amp_q15;
    int32_t  lp_q15;
    uint8_t  bars_left;               /* nombre de mesures restantes à compter (max 2) */
} metro_t;

static metro_t metro = {
    .active = 0,
    .rng = 0x5A17C39Du,
    .rem = 0u,
    .total = METRO_CLICK_SAMPLES,
    .amp_q15 = 0,
    .lp_q15 = 0,
    .bars_left = 0
};

static void metro_trig(void)
{
    metro.total = METRO_CLICK_SAMPLES;
    metro.rem = METRO_CLICK_SAMPLES;
    metro.amp_q15 = METRO_GAIN_Q15;
    metro.active = 1;
}

static void metro_stop(void)
{
    metro.bars_left = 0;
    metro.active = 0;
    metro.rem = 0u;
    metro.lp_q15 = 0;
}

static inline float metro_sample(void)
{
    uint32_t x;
    int32_t noise_q15, env_q15, raw_q15;

    if (!metro.active || metro.rem == 0u)
        return 0.0f;

    x = metro.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    metro.rng = x;

    noise_q15 = (int32_t)x >> 16; /* -32768 .. 32767 */

    /* Fast attack (first 1/8 of click), linear decay to 0 on the remainder */
    {
        const uint32_t done = metro.total - metro.rem;
        const uint32_t att = metro.total >> 3;
        if (att > 0u && done < att) {
            env_q15 = (int32_t)(((done + 1u) * 32768u) / att);
            if (env_q15 > 32768) env_q15 = 32768;
        } else {
            const uint32_t dec_len = metro.total - (att < metro.total ? att : 0u);
            env_q15 = dec_len > 0u ? (int32_t)((metro.rem * 32768u) / dec_len) : 0;
        }
    }

    metro.rem--;
    if (metro.rem == 0u)
        metro.active = 0;

    raw_q15 = (int32_t)(((int64_t)noise_q15 * env_q15 * metro.amp_q15) >> 30);
    metro.lp_q15 += (raw_q15 - metro.lp_q15) >> METRO_LP_SHIFT;
    if (metro.rem == 0u)
        metro.lp_q15 = 0;

    return (float)metro.lp_q15 * (1.0f / 32768.0f);
}
/* Only the active sequence lives in RAM (3832 bytes, ordinary .bss: the POOL region has no room left, fm1-base keeps
 * 8 KiB of it free). The other three stay in their store objects until selected. */
static seq_t seq_cur;
static volatile uint8_t sq_swap;         /* selecting another sequence: 0 idle, 1 asked (main loop), 2 audio parked (main loop swaps) */
static volatile uint8_t sq_p_run, sq_p_rec, sq_p_active, sq_p_notice, sq_p_edit;
static volatile uint8_t sq_erase_hold, sq_erase_track;

static struct {                          /* audio interrupt only */
    uint8_t run, rec, armed, active;     /* armed: waiting for the next 1/16 to start (rec says as what) */
    uint32_t pos, gt, acc;
    uint32_t sound[4][4];                /* the notes the sequencer has on, per track */
    int16_t open[4][128];                /* the recorded note still held: its index in the pool, or -1 */
} sq;

/* audio -> main loop */
static volatile uint16_t sq_p_pos, sq_p_len, sq_p_bar, sq_p_count, sq_p_tcount[4];
static volatile uint8_t sq_dirty[NSEQ];
static uint32_t sq_out[SEQ_OUT];
static volatile uint32_t sq_ow, sq_or;

/* main loop's mirrors of the knobs (the commands carry absolute values) */
static uint8_t seq_ui_sel, seq_ui_bars[NSEQ], seq_ui_sig[NSEQ];

/* Markers, in bars counted from 0, volatile and never stored (reset when a sequence is loaded). The loop is
 * [sq_loop_start, sq_loop_end): L.START included, L.END excluded. sq_start is where play begins. The main loop
 * writes them (seq_edit), the audio interrupt reads them through seq_marks(), which re-clamps them to the bars. */
static volatile uint8_t sq_loop_start, sq_loop_end, sq_start;

static int32_t seq_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static uint32_t seq_len(const seq_t *s) { return (uint32_t)s->bars * (s->sig3 ? 72u : 96u); }
static void seq_cmd(uint32_t cmd, int32_t arg) { ev_push_to(0, EV_SEQ, cmd, arg); }

/* The markers as a consistent snapshot for `bars` bars: ls <= le <= bars, ls < bars, st < bars. */
static void seq_marks(uint32_t bars, uint32_t *ls, uint32_t *le, uint32_t *st)
{
    uint32_t a = sq_loop_start, b = sq_loop_end, s = sq_start, t;
    if (bars < 1u)
        bars = 1u;
    if (a > bars - 1u) a = bars - 1u;
    if (b > bars) b = bars;
    if (a > b) { t = a; a = b; b = t; }
    if (s > bars - 1u) s = bars - 1u;
    *ls = a; *le = b; *st = s;
}

/* -------------------------------------------------------------- playback --- */
static void seq_midi(uint32_t on, uint32_t track, uint32_t note, uint32_t vel)
{
    const uint32_t ch = a_quad ? (set.quad_ch[track] - 1u) & 15u : track & 15u, w = sq_ow;
    if (w - sq_or >= SEQ_OUT)
        return;
    sq_out[w % SEQ_OUT] = on ? (0x09u | (0x90u | ch) << 8 | note << 16 | vel << 24) : (0x08u | (0x80u | ch) << 8 | note << 16);
    sq_ow = w + 1u;
}

static void seq_note_start(uint32_t track, uint32_t note, uint32_t vel)
{
    s1_note_on(PART[track], (int)note, (int)vel);
    seq_midi(1, track, note, vel);
    sq.sound[track][note >> 5] |= 1u << (note & 31u);
}

static void seq_note_end(uint32_t track, uint32_t note)
{
    s1_note_off(PART[track], (int)note);
    seq_midi(0, track, note, 0);
    sq.sound[track][note >> 5] &= ~(1u << (note & 31u));
}

static int seq_sounding(uint32_t track, uint32_t note) { return (sq.sound[track][note >> 5] >> (note & 31u)) & 1u; }

static void seq_release(int32_t track)   /* every note the sequencer has on (one track, or all: -1) */
{
    uint32_t t, n;
    for (t = 0; t < 4u; t++)
        if (track < 0 || (uint32_t)track == t)
            for (n = 0; n < 128u; n++)
                if (seq_sounding(t, n))
                    seq_note_end(t, n);
}

/* ------------------------------------------------------------- recording --- */
static void seq_close_one(uint32_t track, uint32_t note, uint32_t end)
{
    seq_t *const s = &seq_cur;
    const int32_t i = sq.open[track][note];
    uint32_t d, len = seq_len(s);
    sq.open[track][note] = -1;
    if (i < 0 || (uint32_t)i >= s->count)
        return;
    if (end >= s->note[i].time) {
        d = end - s->note[i].time;
    } else {
        d = (len - s->note[i].time) + end;
    }
    if (!d)
        d = 1u;
    s->note[i].duration = (uint16_t)seq_clamp((int32_t)d, 1, 65535);
    sq_dirty[sq.active] = 1;
}

static void seq_close_open(uint32_t end)
{
    uint32_t t, n;
    for (t = 0; t < 4u; t++)
        for (n = 0; n < 128u; n++)
            if (sq.open[t][n] >= 0)
                seq_close_one(t, n, end);
}

static void seq_recount(void)
{
    const seq_t *const s = &seq_cur;
    uint32_t i, c[4] = {0, 0, 0, 0};
    for (i = 0; i < s->count; i++)
        c[s->note[i].track & 3u]++;
    for (i = 0; i < 4u; i++)
        sq_p_tcount[i] = (uint16_t)c[i];
    sq_p_count = s->count;
    sq_p_active = sq.active;
}

static void seq_stop(void)
{
    seq_close_open(sq.pos);
    seq_release(-1);
    sq.run = sq.rec = sq.armed = 0;
    sq.pos = 0;
    metro_stop();
}

static void seq_remove(int32_t track)    /* the notes of one track, or of all (-1); nothing is held any more */
{
    seq_t *const s = &seq_cur;
    uint32_t i, k = 0, t, n;
    for (i = 0; i < s->count; i++)
        if (track >= 0 && s->note[i].track != (uint8_t)track)
            s->note[k++] = s->note[i];
    for (i = k; i < s->count; i++)
        s->note[i] = (seqnote_t){0};
    s->count = (uint16_t)k;
    for (t = 0; t < 4u; t++)
        for (n = 0; n < 128u; n++)
            sq.open[t][n] = -1;
    sq_dirty[sq.active] = 1;
    seq_recount();
}

/* Called from the audio interrupt for every note the player starts (the keys, MIDI in), with the part it plays. */
static void seq_rec_on(uint32_t part, uint32_t note, uint32_t vel)
{
    seq_t *const s = &seq_cur;
    seqnote_t *n;
    if (sq_swap == 2u || !sq.run || !sq.rec || part >= 4u || note > 127u)
        return;
    if (sq.open[part][note] >= 0)
        seq_close_one(part, note, sq.pos);
    if (s->count >= SEQSIZE) {           /* full: recording ends by itself */
        seq_stop();
        sq_p_notice = SQN_FULL;
        return;
    }
    n = &s->note[s->count];
    n->time = (uint16_t)sq.pos;
    n->duration = 0;
    n->note = (uint8_t)note;
    n->velocity = (uint8_t)seq_clamp((int32_t)vel, 1, 127);
    n->track = (uint8_t)part;
    n->reserved = 0;
    sq.open[part][note] = (int16_t)s->count;
    s->count++;
    sq_p_tcount[part]++;
    sq_p_count = s->count;
    sq_dirty[sq.active] = 1;
}

static void seq_rec_off(uint32_t part, uint32_t note)
{
    if (sq_swap != 2u && part < 4u && note < 128u && sq.open[part][note] >= 0)
        seq_close_one(part, note, sq.pos);
}

/* ----------------------------------------------------------------- clock --- */
static void seq_fire(void)               /* the notes that end, then the notes that start, on this tick */
{
    const seq_t *const s = &seq_cur;
    const uint32_t len = seq_len(s), parts = audio_parts();
    uint32_t i;
    for (i = 0; i < s->count; i++) {
        const seqnote_t *const n = &s->note[i];
        uint32_t end;
        if (!n->duration || n->time >= len || n->track >= parts)
            continue;
        if (n->duration >= len) {
            end = len;                   /* garde-fou : coupe en fin de boucle si la note >= len */
        } else {
            end = n->time + n->duration;
            if (end >= len)
                end %= len;              /* continue dans la boucle suivante */
        }
        if (end == sq.pos && seq_sounding(n->track, n->note))
            seq_note_end(n->track, n->note);
    }
    for (i = 0; i < s->count; i++) {
        const seqnote_t *const n = &s->note[i];
        if (n->duration && n->time == sq.pos && n->track < parts && !seq_sounding(n->track, n->note))
            seq_note_start(n->track, n->note, n->velocity);
    }
}

static void seq_quantize_track(uint32_t track, uint32_t grid_ticks, uint32_t tol_ticks)
{
    seq_t *const s = &seq_cur;
    const uint32_t len = seq_len(s);
    uint32_t i, changed = 0;

    if (track >= 4u || grid_ticks == 0u || len == 0u)
        return;

    for (i = 0; i < s->count; i++) {
        seqnote_t *const n = &s->note[i];
        uint32_t t, prev_g, next_g, target, dist;
        int32_t delta;

        if ((uint32_t)n->track != track)
            continue;

        t = (uint32_t)n->time;
        prev_g = (t / grid_ticks) * grid_ticks;
        next_g = prev_g + grid_ticks;

        if ((t - prev_g) <= (next_g - t)) {
            target = prev_g;
            dist = t - prev_g;
        } else {
            target = next_g;
            dist = next_g - t;
        }

        /* Si la cible tombe exactement sur la fin de boucle, ramener à 0 */
        if (target >= len) {
            const uint32_t d_zero = len - t;
            if (d_zero < dist) {
                target = 0u;
                dist = d_zero;
            }
        }

        if (dist <= tol_ticks)
            continue;

        delta = (int32_t)target - (int32_t)t;
        /* Rapprochement de 50% vers le timing cible */
        {
            int32_t step = delta / 2;
            int32_t nt = (int32_t)t + step;
            if (nt < 0) nt += (int32_t)len;
            if ((uint32_t)nt >= len) nt %= (int32_t)len;
            n->time = (uint16_t)nt;
            changed = 1;
        }
    }

    if (changed) {
        sq_dirty[sq.active] = 1;
        sq_p_edit++;
        seq_recount();
    }
}

/* Efface les notes de `track` qui sont jouées / démarrées à la position courante (sq.pos) */
static void seq_erase_at_pos(uint32_t track)
{
    seq_t *const s = &seq_cur;
    const uint32_t len = seq_len(s);
    uint32_t i, k = 0, removed = 0;

    if (track >= 4u || len == 0u)
        return;

    for (i = 0; i < s->count; i++) {
        const seqnote_t n = s->note[i];
        int hit = 0;

        if ((uint32_t)n.track == track && n.duration > 0u && (uint32_t)n.time < len) {
            if ((uint32_t)n.time == sq.pos) {
                hit = 1;
            } else if ((uint32_t)n.duration < len) {
                const uint32_t start = (uint32_t)n.time;
                const uint32_t end = (start + (uint32_t)n.duration) % len;
                if (start < end) {
                    hit = (sq.pos >= start && sq.pos < end);
                } else {
                    /* Note qui wrappe par-dessus la fin de la boucle */
                    hit = (sq.pos >= start || sq.pos < end);
                }
            } else {
                hit = 1;
            }
        }

        if (hit) {
            if (seq_sounding(track, n.note))
                seq_note_end(track, n.note);
            removed = 1;
        } else {
            s->note[k++] = n;
        }
    }

    if (removed) {
        for (i = k; i < s->count; i++)
            s->note[i] = (seqnote_t){0};
        s->count = (uint16_t)k;
        for (i = 0; i < 128u; i++)
            sq.open[track][i] = -1;
        sq_dirty[sq.active] = 1;
        seq_recount();
    }
}


/* Notes of `track` that start in [t0, t1) (ticks) */
static uint32_t seq_count_range(uint32_t track, uint32_t t0, uint32_t t1)
{
    const seq_t *const s = &seq_cur;
    uint32_t i, c = 0;
    for (i = 0; i < s->count; i++)
        if (s->note[i].track == track && s->note[i].time >= t0 && s->note[i].time < t1)
            c++;
    return c;
}

/* Removes the notes of `track` that start in [t0, t1). The caller has closed the held notes (seq_close_open), because
 * the pool is compacted and their indexes would be stale. A removed note that sounds is ended. */
static uint32_t seq_remove_range(uint32_t track, uint32_t t0, uint32_t t1)
{
    seq_t *const s = &seq_cur;
    uint32_t i, k = 0, removed = 0;
    for (i = 0; i < s->count; i++) {
        const seqnote_t n = s->note[i];
        if (n.track == track && n.time >= t0 && n.time < t1) {
            if (seq_sounding(track, n.note))
                seq_note_end(track, n.note);
            removed++;
        } else {
            s->note[k++] = n;
        }
    }
    if (removed) {
        for (i = k; i < s->count; i++)
            s->note[i] = (seqnote_t){0};
        s->count = (uint16_t)k;
        sq_dirty[sq.active] = 1;
        sq_p_edit++;
        seq_recount();
    }
    return removed;
}

/* SEQ + F#: copies the notes of `track` from [L.START, L.END) to START (same length). Refused when the loop is empty,
 * when START is inside the loop, when the copy would overlap the loop or leave the sequence, or when the pool is full. */
static void seq_duplicate(uint32_t track)
{
    seq_t *const s = &seq_cur;
    const uint32_t tpb = s->sig3 ? 72u : 96u;
    uint32_t ls, le, st, n, src0, src1, dst0, dst1, i, n0;
    if (track >= 4u)
        return;
    seq_marks(s->bars, &ls, &le, &st);
    n = le - ls;
    if (!n) { sq_p_notice = SQN_NOLOOP; return; }
    if (st >= ls && st < le) { sq_p_notice = SQN_STIN; return; }
    if (st + n > s->bars) { sq_p_notice = SQN_FIT; return; }
    if (st < le && st + n > ls) { sq_p_notice = SQN_OVER; return; }
    src0 = ls * tpb; src1 = le * tpb;
    dst0 = st * tpb; dst1 = dst0 + (src1 - src0);
    if ((uint32_t)s->count - seq_count_range(track, dst0, dst1) + seq_count_range(track, src0, src1) > SEQSIZE) {
        sq_p_notice = SQN_FULL;
        return;
    }
    seq_close_open(sq.pos);
    seq_remove_range(track, dst0, dst1);
    n0 = s->count;                       /* the copies are appended after the notes that were there */
    for (i = 0; i < n0; i++) {
        const seqnote_t src = s->note[i];
        if (src.track == track && src.time >= src0 && src.time < src1) {
            seqnote_t c = src;
            c.time = (uint16_t)(src.time - src0 + dst0);
            s->note[s->count++] = c;
        }
    }
    sq_dirty[sq.active] = 1;
    sq_p_edit++;
    seq_recount();
    sq_p_notice = SQN_DUP;
}

/* SEQ + G#: erases the notes of `track` that start in [L.START, L.END). Same guards on the loop and on START. */
static void seq_clear_loop(uint32_t track)
{
    const uint32_t tpb = seq_cur.sig3 ? 72u : 96u;
    uint32_t ls, le, st;
    if (track >= 4u)
        return;
    seq_marks(seq_cur.bars, &ls, &le, &st);
    if (le <= ls) { sq_p_notice = SQN_NOLOOP; return; }
    if (st >= ls && st < le) { sq_p_notice = SQN_STIN; return; }
    seq_close_open(sq.pos);
    seq_remove_range(track, ls * tpb, le * tpb);
    sq_p_notice = SQN_LCLR;
}

static void seq_tick(void)
{
    const uint32_t tpb = seq_cur.sig3 ? 72u : 96u;
    sq.gt++;
    if (sq.armed) {
        const uint32_t len = seq_len(&seq_cur);
        sq.armed = 0;
        sq.run = 1;
        {
            uint32_t ls, le, st;
            const uint32_t bars = seq_cur.bars;
            seq_marks(bars, &ls, &le, &st);
            /* démarre sur la mesure qui précède START (START = 0 : la dernière mesure), le tick suivant tombe sur START */
            //sq.pos = len > tpb ? ((st + bars - 1u) % bars) * tpb : 0;
            /* démarre directement sur START */
            sq.pos = len > tpb ? st * tpb : 0;
        }
        if (sq.rec && metro.bars_left > 0u) {
            metro_trig(); /* temps 1 de la 1re mesure (dernière mesure de la séquence) */
        }
        seq_fire();
        return;
    }
    if (!sq.run)
        return;

    /* Fin de la mesure courante : on consomme 1 mesure de métronome */
    if ((sq.pos + 1u) % tpb == 0u) {
        if (metro.bars_left > 0u)
            metro.bars_left--;
    }

    if (++sq.pos >= seq_len(&seq_cur)) {
        sq.pos = 0;
    }

    /* S'il reste des mesures de métronome à jouer, clic sur chaque temps (0, 24, 48, 72...) */
    if (sq.rec && metro.bars_left > 0u && (sq.pos % METRO_TICKS_PER_BEAT) == 0u) {
        metro_trig();
    }
    /* Si SEQ + 3e touche blanche est maintenu pendant la lecture + REC, on efface les notes de la part courante */
    if (sq.run && sq.rec && sq_erase_hold) {
        seq_erase_at_pos(sq_erase_track);
    }
    seq_fire();
}

static void seq_publish(void)
{
    const seq_t *const s = &seq_cur;
    const uint32_t tpb = s->sig3 ? 72u : 96u;
    sq_p_run = (uint8_t)(sq.run || sq.armed);
    sq_p_rec = sq.rec;
    sq_p_len = (uint16_t)seq_len(s);
    sq_p_pos = (uint16_t)(sq.run ? sq.pos : 0u);
    sq_p_bar = (uint16_t)(sq.run ? sq.pos / tpb + 1u : 1u);
}

/* Audio interrupt, once per render call, after the events: advance the clock by this block's frames. */
static void seq_run(uint32_t frames)
{
    const uint32_t bpm = ext_tempo ? ext_tempo : set.tempo;
    if (sq_swap) {                       /* another sequence is being loaded: stop, park, and wait */
        if (sq_swap == 1u) {
            seq_stop();
            sq_swap = 2;
        }
        seq_publish();
        return;
    }
    sq.acc += frames * bpm;
    while (sq.acc >= SEQ_DIV) {
        sq.acc -= SEQ_DIV;
        seq_tick();
    }
    seq_publish();
}

static void seq_command(uint32_t cmd, int32_t arg)   /* audio interrupt, from the event ring */
{
    seq_t *const s = &seq_cur;
    if (sq_swap == 2u)
        return;
    switch (cmd) {
    case SQC_BARS:
    case SQC_SIG:
        seq_close_open(sq.pos);
        seq_release(-1);                 /* the ends the sequence was waiting for may not exist any more */
        if (cmd == SQC_BARS)
            s->bars = (uint8_t)seq_clamp(arg, 1, (int32_t)SEQ_MAX_BARS);
        else
            s->sig3 = arg ? 1u : 0u;
        if (sq.pos >= seq_len(s))
            sq.pos = 0;
        sq_dirty[sq.active] = 1;
        break;
    case SQC_REC:                        /* recording: a second press stops; playing: it records on; stopped: it starts on the 1/16 */
        if (sq.rec) {
            sq.rec = sq.armed = 0;       /* stop recording, keep playing if it's playing */
            metro_stop();
        } else if (sq.run || sq.armed) {
            sq.rec = 1;
        } else {
            sq.armed = 1;
            sq.rec = 1;
            metro.bars_left = seq_cur.bars + 1u; // if you want only for 2 bars: seq_cur.bars >= 2u ? 2u : 1u;
        }
        break;
    case SQC_PLAY:
        if (sq.run || sq.armed)
            seq_stop();
        else {
            sq.armed = 1;
            sq.rec = 0;
        }
        break;
    case SQC_CLOSE:                      /* another track or patch: the held notes end here */
        seq_close_open(sq.pos);
        break;
    case SQC_CLEAR_TRACK:
        if (arg >= 0 && arg < 4) {
            seq_close_open(sq.pos);
            seq_release(arg);
            seq_remove(arg);
            sq_p_notice = (uint8_t)(SQN_T1 + arg);
        }
        break;
    case SQC_CLEAR_ALL:
        seq_close_open(sq.pos);
        seq_release(-1);
        seq_remove(-1);
        sq_p_notice = SQN_ALL;
        break;
    case SQC_QUANT_8:
        /* Croche = 12 ticks (24 ticks / 2), tolérance +-1 ticks */
        seq_quantize_track((uint32_t)arg, 12u, 1u);
        break;
    case SQC_QUANT_16:
        /* Double croche = 6 ticks (24 ticks / 4), tolérance +-1 ticks */
        seq_quantize_track((uint32_t)arg, 6u, 1u);
        break;
    case SQC_DUPLICATE:
        seq_duplicate((uint32_t)arg);
        break;
    case SQC_CLEAR_LOOP:
        seq_clear_loop((uint32_t)arg);
        break;
    case SQC_ERASE_STEP:
        /* arg bit 8 = hold (1/0), bits 0..7 = track */
        sq_erase_track = (uint8_t)(arg & 0xFF);
        sq_erase_hold = (uint8_t)((arg >> 8) & 1u);
        if (sq_erase_hold && sq.run && sq.rec)
            seq_erase_at_pos(sq_erase_track);
        break;
    }
    
}

/* ------------------------------------------------------- main loop side --- */
static void seq_midi_flush(void)         /* main loop: what the playback sends to MIDI out */
{
    while (sq_or != sq_ow) {
        plat_midi_send(sq_out[sq_or % SEQ_OUT], TO_USB | TO_BLE);
        sq_or++;
    }
}

/* The markers can't outlive a shorter sequence: bring them back inside `bars` (main loop). */
static void seq_marks_fit(void)
{
    uint32_t ls, le, st;
    seq_marks(seq_ui_bars[seq_ui_sel], &ls, &le, &st);
    sq_loop_start = (uint8_t)ls;
    sq_loop_end = (uint8_t)le;
    sq_start = (uint8_t)st;
}

/* 3: L.START, 4: L.END, 5: START (bars from 0). L.START and L.END swap when they cross. */
static int32_t seq_mark_edit(uint32_t which, int32_t d)
{
    const int32_t bars = (int32_t)seq_ui_bars[seq_ui_sel];
    int32_t ls = sq_loop_start, le = sq_loop_end, v;
    if (seq_ui_sel != sq_p_active)       /* still swapping */
        return -1;
    if (which == 5u) {
        v = seq_clamp((int32_t)sq_start + d, 0, bars - 1);
        if (v == (int32_t)sq_start)
            return -1;
        sq_start = (uint8_t)v;
        return v;
    }
    if (which == 3u)
        ls = seq_clamp(ls + d, 0, bars - 1);
    else
        le = seq_clamp(le + d, 0, bars);
    if (ls > le) {
        v = ls; ls = le; le = v;
    }
    if (ls == (int32_t)sq_loop_start && le == (int32_t)sq_loop_end)
        return -1;
    sq_loop_start = (uint8_t)ls;         /* the audio side re-sorts a snapshot taken in between */
    sq_loop_end = (uint8_t)le;
    return which == 3u ? ls : le;
}

/* The knobs: K1 the sequence, K2 the bars, K3 the meter, 3..5 the markers. Returns the new value, or -1 if nothing changed. */
static int32_t seq_edit(uint32_t which, int32_t d)
{
    int32_t v;
    if (which >= 3u)
        return seq_mark_edit(which, d);
    if (which == 0u) {
        v = seq_clamp((int32_t)seq_ui_sel + (d > 0 ? 1 : -1), 0, (int32_t)NSEQ - 1);
        if (v == (int32_t)seq_ui_sel)
            return -1;
        seq_ui_sel = (uint8_t)v;         /* seq_frame loads it */
    } else if (which == 1u) {
        if (seq_ui_sel != sq_p_active)   /* still swapping */
            return -1;
        v = seq_clamp((int32_t)seq_ui_bars[seq_ui_sel] + d, 1, (int32_t)SEQ_MAX_BARS);
        if (v == (int32_t)seq_ui_bars[seq_ui_sel])
            return -1;
        seq_ui_bars[seq_ui_sel] = (uint8_t)v;
        seq_cmd(SQC_BARS, v);
        seq_marks_fit();
    } else {
        if (seq_ui_sel != sq_p_active)
            return -1;
        v = d > 0 ? 1 : 0;
        if (v == (int32_t)seq_ui_sig[seq_ui_sel])
            return -1;
        seq_ui_sig[seq_ui_sel] = (uint8_t)v;
        seq_cmd(SQC_SIG, v);
    }
    return v;
}

static uint32_t seq_free(void) { return SEQSIZE - (uint32_t)sq_p_count; }

static void seq_sync_other_settings_before_save(void)
{
    const uint32_t active_bpm = ext_tempo ? ext_tempo : (uint32_t)set.tempo;
    if (active_bpm >= 30u && active_bpm <= 300u)
        seq_cur.bpm = (uint16_t)active_bpm;
    else if (seq_cur.bpm < 30u || seq_cur.bpm > 300u)
        seq_cur.bpm = 120u;
}

/* Flash: one store object per sequence, written when nothing sounds and nothing is being played. */
static void seq_save_pending(void)
{
    const uint32_t i = sq.active;       /* only the one in RAM can have changed */
    if (sq_dirty[i]) {
        sq_dirty[i] = 0;
        seq_sync_other_settings_before_save();
        if (plat_store_save(OBJ_SEQ0 + i, &seq_cur, sizeof seq_cur))
            sq_dirty[i] = 1;             /* failed (-8: pool full ...): try again later */
    }
}
static int seq_any_dirty(void)
{
    uint32_t i;
    for (i = 0; i < NSEQ; i++)
        if (sq_dirty[i])
            return 1;
    return 0;
}
static int seq_valid_reverb_param(float v)
{
    return v >= 0.0f && v <= 1.0f;
}
/*static int seq_valid_quad_voice(uint8_t v)
{
    return v >= 1u && v <= 5u;
}

static void seq_sanitize_quad_voices(uint8_t v[4])
{
    uint32_t p;
    for (p = 0; p < 4u; p++) {
        if (!seq_valid_quad_voice(v[p])) {
            const uint8_t fallback = set.quad[p].voices;
            v[p] = seq_valid_quad_voice(fallback) ? fallback : 3u;
        }
    }
    for (p = 0; p < 2u; p++) {
        if ((uint32_t)v[p] + (uint32_t)v[p + 2u] > QUAD_CORE_VOICES) {
            v[p] = 3u;
            v[p + 2u] = 3u;
        }
    }
}*/

static void seq_defaults(seq_t *s)
{
    uint32_t i;
    s->magic = SEQ_MAGIC;
    s->count = 0;
    s->bars = 8;
    s->sig3 = 0;
    s->bpm = (set.tempo >= 30u && set.tempo <= 300u) ? set.tempo : 120u;
    s->reverb_size = 0.75f;
    s->reverb_tone = 0.5f;
    s->reverb_volume = 0.5f;
    /*for (i = 0; i < 4u; i++)
        s->quad_voices[i] = seq_valid_quad_voice(set.quad[i].voices) ? set.quad[i].voices : 3u;
    seq_sanitize_quad_voices(s->quad_voices);*/
    for (i = 0; i < SEQSIZE; i++)
        s->note[i] = (seqnote_t){0};
}

static void seq_validate(seq_t *s)       /* a stored sequence is trusted only after its checks */
{
    uint32_t i, k = 0;
    if (s->bars < 1u || s->bars > SEQ_MAX_BARS)
        s->bars = 8;
    s->sig3 &= 1u;
    if (s->count > SEQSIZE)
        s->count = SEQSIZE;
    for (i = 0; i < s->count; i++) {
        seqnote_t n = s->note[i];
        if (n.note > 127u || n.track > 3u)
            continue;
        if (n.velocity < 1u || n.velocity > 127u)
            n.velocity = (uint8_t)seq_clamp(n.velocity, 1, 127);
        if (!n.duration)
            n.duration = 1;
        n.reserved = 0;
        s->note[k++] = n;
    }
    for (i = k; i < SEQSIZE; i++)
        s->note[i] = (seqnote_t){0};
    s->count = (uint16_t)k;
    if (s->bpm < 30u || s->bpm > 300u)
        s->bpm = (set.tempo >= 30u && set.tempo <= 300u) ? set.tempo : 120u;
    if (!seq_valid_reverb_param(s->reverb_size))
        s->reverb_size = 0.75f;
    if (!seq_valid_reverb_param(s->reverb_tone))
        s->reverb_tone = 0.5f;
    if (!seq_valid_reverb_param(s->reverb_volume))
        s->reverb_volume = 0.5f;
}

static void seq_load(uint32_t i)         /* into seq_cur; the audio side is parked or not running yet */
{
    enum {
        SEQ_REV_BYTES = sizeof(float) * 3u,
        SEQ_WITH_BPM_BYTES = sizeof(seq_t) - SEQ_REV_BYTES,
        SEQ_LEGACY_BYTES = SEQ_WITH_BPM_BYTES - sizeof(uint16_t)
    };
    uint32_t t, n;
    const int got = plat_store_load(OBJ_SEQ0 + i, &seq_cur, sizeof seq_cur);
    if ((got != (int)sizeof seq_cur && got != (int)SEQ_WITH_BPM_BYTES && got != (int)SEQ_LEGACY_BYTES) ||
        seq_cur.magic != SEQ_MAGIC) {
        seq_defaults(&seq_cur);
    } else {
        if (got == (int)SEQ_LEGACY_BYTES) {
            seq_cur.bpm = (set.tempo >= 30u && set.tempo <= 300u) ? set.tempo : 120u;
            seq_cur.reverb_size = 0.75f;
            seq_cur.reverb_tone = 0.5f;
            seq_cur.reverb_volume = 0.5f;
        } else if (got == (int)SEQ_WITH_BPM_BYTES) {
            seq_cur.reverb_size = 0.75f;
            seq_cur.reverb_tone = 0.5f;
            seq_cur.reverb_volume = 0.5f;
        }
        seq_validate(&seq_cur);
    }
    reverb_size(seq_cur.reverb_size);
    reverb_tone(seq_cur.reverb_tone);
    seq_ui_bars[i] = seq_cur.bars;
    seq_ui_sig[i] = seq_cur.sig3;
    sq_dirty[i] = 0;
    sq_loop_start = sq_loop_end = sq_start = 0;   /* markers are not stored */
    sq.active = (uint8_t)i;
    sq.run = sq.rec = sq.armed = 0;
    sq.pos = 0;
    for (t = 0; t < 4u; t++) {
        for (n = 0; n < 4u; n++)
            sq.sound[t][n] = 0;
        for (n = 0; n < 128u; n++)
            sq.open[t][n] = -1;
    }
    seq_recount();
}

static void seq_init(void)               /* app_init, before the audio runs */
{
    uint32_t i;
    for (i = NSEQ; i-- > 0;)             /* each one's bars and meter for the knobs; sequence 0 stays loaded */
        seq_load(i);
    sq.gt = sq.acc = 0;
    seq_ui_sel = 0;
    sq_swap = 0;
    sq_ow = sq_or = 0;
    sq_p_notice = SQN_NONE;
    seq_publish();
}

/* Main loop, every frame: K1 chose another sequence. The audio side stops and parks, the one in RAM is written if it
 * changed, the chosen one is read in. A failed write keeps the old sequence (and the knob goes back to it). */
static void load_pack(uint32_t pack_num);
static void seq_frame(void)
{
    if (sq_swap == 2u) {
        const uint32_t from = sq.active;
        if (sq_dirty[from]) {
            ev_push_to(0, EV_PANIC, 0, 0);    /* the flash write stops the sound a moment */
            seq_sync_other_settings_before_save();
            if (plat_store_save(OBJ_SEQ0 + from, &seq_cur, sizeof seq_cur)) {
                seq_ui_sel = (uint8_t)from;
                sq_swap = 0;
                return;
            }
            sq_dirty[from] = 0;
        }
        load_pack(seq_ui_sel + 1u);
        seq_load(seq_ui_sel);

        sq_swap = 0;
    } else if (!sq_swap && seq_ui_sel != sq_p_active)
        sq_swap = 1;
}