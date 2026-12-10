/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include <math.h>
#include <string.h>
#include "guidef.h"
#include "gui_api.h"
#include "gui_canvas.h"
#include "gui_matrix.h"
#include "draw_img.h"
#include "acc_api.h"
#include "audio_vis.h"

/*============================================================================*
 *                           Constants
 *============================================================================*/
#define FFT_N               AUDIO_VIS_FFT_N
#define PCM_RING_N          2048u
#define PCM_RING_MASK       (PCM_RING_N - 1u)
#define MAX_BARS            256
#define MAX_BANDS           64
#define MAX_TRIS            128
#define RING_SEG            60
#define BAR_BUCKETS         12
#define TRI_COLORS          4
#define TRI_ALPHA_LEVELS    8
#define TRI_BUCKETS         (TRI_COLORS * TRI_ALPHA_LEVELS)
#define GLOW_INNER_SEG      8
#define GLOW_PTS            (MAX_BANDS + GLOW_INNER_SEG + 1)
/* One half-plane cut of an m-vertex polygon yields at most 2m vertices; two cuts 4n. */
#define GLOW_CLIP_PTS       (4 * GLOW_PTS)
/* Clip lines sit this far outside the AA margin. nanovg's fill offset moves a
 * vertex on the clip line by at most 0.5 px vertically, so 2 px keeps every
 * edge it adds out of the frame buffer. */
#define GLOW_CLIP_PAD       2.0f
#define SILENCE_MS          100u
#define PERF_LOG_FRAMES     90u
/* Peaks mode keeps runs of this many adjacent bands together when shuffling. */
#define PK_BLOCK            3
#define PK_SHUFFLE_SEED     0x9E3779B9u
/* Bars grown less than this many px past bar_min are left to the baked ticks.
 * Release decays exponentially, so a level cut would keep most bars stroked.
 * The prototype uses the same cut. */
#define BAR_SKIP_PX         0.5f
/* Slack around the ring stroke when sizing the baked image, for the AA edge. */
#define RING_BAKE_PAD       2.0f

/* 1 = blit the ring from an image baked at init, 0 = restroke it every frame.
 * Set to 0 to A/B the look; the runtime path falls back to strokes by itself
 * when the bake cannot get memory. */
#ifndef AUDIO_VIS_RING_BAKED
#define AUDIO_VIS_RING_BAKED    1
#endif

/* 1 = render the whole effect once per frame into an RGB565 image and copy one band of
 * it into each display section. The copy is opaque: the widget hides whatever is behind
 * it, so this only suits a black background. 0 = redraw every layer in every section.
 * Off: on the board the image clear and band copies cost more than they save. */
#ifndef AUDIO_VIS_FULL_FRAME
#define AUDIO_VIS_FULL_FRAME    0
#endif

#define PI_F                3.14159265f
#define DEG2RAD             (PI_F / 180.0f)

#ifndef AUDIO_VIS_PERF_LOG
#define AUDIO_VIS_PERF_LOG  1
#endif

/* CLEAR: full-frame image clear and context setup; COPY: per-section band copies */
enum { PERF_GLOW, PERF_TRI, PERF_RING, PERF_BAR, PERF_CLEAR, PERF_COPY, PERF_STAGES };
/* frame_timer_cb split; the [audio_vis] "analyze" bucket is feed plus all of these */
enum { TP_FEED, TP_FFT, TP_BARS, TP_GLOWLVL, TP_BEAT, TP_SLEW, TP_TRIS, TP_GEO, TP_STAGES };
#if AUDIO_VIS_PERF_LOG
#define PERF_MARK(stage)    do { uint32_t t_ = gui_us_get(); v->perf_stage_us[stage] += t_ - t_mark; t_mark = t_; } while (0)
#define PERF_CALL(stage)    (v->perf_calls[stage]++)
/* needs a t_mark in scope, like PERF_MARK */
#define TMARK(stage)        do { uint32_t t_ = gui_us_get(); v->perf_t_us[stage] += t_ - t_mark; t_mark = t_; } while (0)
#else
#define PERF_MARK(stage)    ((void)0)
#define PERF_CALL(stage)    ((void)0)
#define TMARK(stage)        ((void)0)
#endif

/*============================================================================*
 *                           Types
 *============================================================================*/
typedef struct
{
    float x0, y0, x1, y1;
    float ymin, ymax;
    uint8_t skip;                   /* bar at rest, covered by the baked tick */
} vis_seg_t;

typedef struct
{
    float r, th, vr, vt, rot, spin, size, age, life, amax;
    float vx[3], vy[3];
    uint8_t color;
    uint8_t line;
} vis_tri_t;

typedef struct
{
    float x[4], y[4];
    float ymin, ymax;
    uint8_t n;
} vis_tri_geo_t;

typedef struct
{
    float x[GLOW_PTS], y[GLOW_PTS];
    uint16_t n;
    float ymin, ymax;
    float gx0, gy0, gx1, gy1;
    NVGcolor c0, c1;
} vis_glow_geo_t;

struct audio_vis
{
    gui_canvas_t *canvas;
    audio_vis_params_t p;
    audio_vis_feed_cb_t feed;
    void *feed_user;
    float cx, cy, w, h;

    int16_t pcm[PCM_RING_N];
    volatile uint32_t pcm_w;
    uint32_t last_w;
    uint32_t last_new_ms;
    uint32_t last_ms;
    float sim_time;
    uint32_t rng;

    float win[FFT_N];
    float cs[FFT_N / 2], sn[FFT_N / 2];
    uint16_t rev[FFT_N];
    float re[FFT_N], im[FFT_N], mag[FFT_N / 2];

    int16_t band_lo[MAX_BANDS], band_hi[MAX_BANDS];
    float band_c[MAX_BANDS], band_tilt[MAX_BANDS];
    int16_t beat_b0, beat_b1;

    float bar_target[MAX_BARS], bar_val[MAX_BARS];
    float bar_cos[MAX_BARS], bar_sin[MAX_BARS];
    /* peaks mode: one log band per bar, written to a fixed shuffled slot */
    int16_t pk_lo[MAX_BARS], pk_hi[MAX_BARS];
    float pk_c[MAX_BARS], pk_tilt[MAX_BARS], pk_lvl[MAX_BARS];
    uint8_t pk_slot[MAX_BARS];
    float glow_target[MAX_BANDS], glow_val[MAX_BANDS], glow_avg[MAX_BANDS], glow_tmp[MAX_BANDS];
    float beat_avg, beat_env, beat_last;

    uint32_t ring_lut[360];
    vis_seg_t ring_seg[RING_SEG];
    uint32_t ring_seg_color[RING_SEG];

    /* Ring and its outer glow are static: baked once into an ARGB8888 image and
     * blitted per section instead of restroked every frame. */
    uint8_t *ring_img;
    draw_img_t *ring_draw;
    float ring_cx, ring_cy;     /* ring centre in image coordinates */
    int16_t ring_size;          /* baked image side length, px */
    int16_t ring_ox, ring_oy;   /* image origin in widget coordinates */
    NVGcolor bar_bucket_color[BAR_BUCKETS];
    NVGcolor tri_color[TRI_COLORS];

    /* AUDIO_VIS_FULL_FRAME: w x h RGB565 image of the whole effect, redrawn in the first
     * section after frame_timer_cb sets frame_stale. NULL = per-section path. */
    uint8_t *frame_img;
    draw_img_t *frame_draw;
    uint8_t frame_stale;

    vis_tri_t tris[MAX_TRIS];
    uint16_t tri_count;
    float spawn_acc;

    vis_seg_t bar_geo[MAX_BARS];
    /* The glow's outer edge and inner arc sit at fixed angles; only the radius moves. */
    float glow_cos[2][MAX_BANDS], glow_sin[2][MAX_BANDS];
    float glow_ic_cos[2][GLOW_INNER_SEG + 1], glow_ic_sin[2][GLOW_INNER_SEG + 1];
    vis_glow_geo_t glow_geo[2];
    /* glow polygon clipped to one section: [0] after the top cut, [1] final */
    float clip_x[2][GLOW_CLIP_PTS], clip_y[2][GLOW_CLIP_PTS];
    vis_tri_geo_t tri_geo[MAX_TRIS];
    uint8_t tri_order[MAX_TRIS];
    uint8_t tri_bucket_start[TRI_BUCKETS + 1];

    uint32_t perf_frames, perf_start_ms, perf_analyze_us, perf_draw_us, perf_bars;
    uint16_t bars_live;
    /* draw split per layer; gap = time between two draw_cb calls of one frame */
    uint32_t perf_stage_us[PERF_STAGES], perf_calls[PERF_STAGES];
    uint32_t perf_t_us[TP_STAGES];
    uint32_t perf_sections, perf_gap_us, perf_last_end_us;
};

/*============================================================================*
 *                            Variables
 *============================================================================*/
/* gui_canvas has no user pointer, so the draw callback reaches its state here. */
static audio_vis_t *s_vis;

/*============================================================================*
 *                           Private Functions
 *============================================================================*/
static float clamp01(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static float frand(audio_vis_t *v)
{
    uint32_t x = v->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    v->rng = x;
    return (float)(x >> 8) * (1.0f / 16777216.0f);
}

/* Bit-trick + polynomial log2/exp2, good to about 2e-4 relative: far below the 1/8 alpha
 * step and the 0.5 px bar length quantum. Used instead of libm powf/log10f, which are
 * several times slower and run about 440 times a frame. */
static float fast_log2(float x)
{
    if (!(x > 0.0f))
    {
        return -126.0f;
    }
    union { float f; uint32_t u; } c;
    c.f = x;
    int e = (int)((c.u >> 23) & 0xFFu) - 127;
    c.u = (c.u & 0x007FFFFFu) | 0x3F800000u;        /* mantissa into [1, 2) */
    float m = c.f;
    if (m > 1.4142136f)                             /* narrow to [0.707, 1.414) */
    {
        m *= 0.5f;
        e++;
    }
    float t = m - 1.0f;                             /* ln(1+t)/ln2, |t| <= 0.415 */
    float p = 0.2060993f;
    p = -0.2404492f + t * p;
    p = 0.2885390f + t * p;
    p = -0.3606738f + t * p;
    p = 0.4808983f + t * p;
    p = -0.7213475f + t * p;
    p = 1.4426950f + t * p;
    return (float)e + t * p;
}

static float fast_exp2(float x)
{
    x = x < -126.0f ? -126.0f : (x > 126.0f ? 126.0f : x);
    float n = floorf(x);
    float f = x - n;
    float p = 0.0001540f;
    p = 0.0013334f + f * p;
    p = 0.0096181f + f * p;
    p = 0.0555041f + f * p;
    p = 0.2402265f + f * p;
    p = 0.6931472f + f * p;
    p = 1.0f + f * p;
    union { float f; uint32_t u; } c;
    c.u = (uint32_t)((int)n + 127) << 23;
    return p * c.f;
}

/* x in [0, 1] raised to a positive power, the only shape this widget needs. */
static float fast_pow01(float x, float g)
{
    return x <= 1e-20f ? 0.0f : fast_exp2(g * fast_log2(x));
}

static float fast_log10(float x)
{
    return fast_log2(x) * 0.3010300f;
}

/* Smoothing factors were tuned per frame at 60 fps; keep the same time constant at any dt. */
static float per_dt(float c60, float dt)
{
    if (c60 >= 1.0f)
    {
        return 1.0f;
    }
    return 1.0f - powf(1.0f - c60, dt * 60.0f);
}

static uint32_t mix_rgb(uint32_t a, uint32_t b, float t)
{
    uint32_t out = 0;
    for (int s = 0; s <= 16; s += 8)
    {
        float ca = (float)((a >> s) & 0xFF), cb = (float)((b >> s) & 0xFF);
        out |= ((uint32_t)(ca + (cb - ca) * t + 0.5f) & 0xFF) << s;
    }
    return out;
}

static NVGcolor rgb_a(uint32_t rgb, float a)
{
    return nvgRGBA((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, (unsigned char)(clamp01(a) * 255.0f));
}

static uint32_t ring_color_at(const audio_vis_t *v, float deg)
{
    int d = (int)floorf(deg + 0.5f) % 360;
    return v->ring_lut[d < 0 ? d + 360 : d];
}

static void build_ring_lut(audio_vis_t *v)
{
    static const int16_t stop_deg[7] = {0, 90, 135, 180, 230, 300, 360};
    const uint32_t *c = v->p.ring_colors;
    int i = 0;
    for (int d = 0; d < 360; d++)
    {
        while (stop_deg[i + 1] <= d)
        {
            i++;
        }
        float t = (float)(d - stop_deg[i]) / (float)(stop_deg[i + 1] - stop_deg[i]);
        v->ring_lut[d] = mix_rgb(c[i], c[(i + 1) % 6], t);
    }
}

/* Log bands: bin range when a band spans whole bins, else a fractional center bin. */
static void build_log_bands(const audio_vis_params_t *p, float f_lo, float f_hi, int n,
                            int16_t *lo_out, int16_t *hi_out, float *c_out, float *tilt_out)
{
    const float sr = (float)p->sample_rate;
    const int nyq = FFT_N / 2 - 1;
    const float ratio = f_hi / f_lo;
    for (int i = 0; i < n; i++)
    {
        float f0 = f_lo * powf(ratio, (float)i / n);
        float f1 = f_lo * powf(ratio, (float)(i + 1) / n);
        float b0 = f0 * FFT_N / sr, b1 = f1 * FFT_N / sr;
        int lo = (int)ceilf(b0), hi = (int)floorf(b1);
        lo = lo < 1 ? 1 : lo;
        hi = hi > nyq ? nyq : hi;
        float c = (b0 + b1) * 0.5f;
        c = c < 1.0f ? 1.0f : (c > (float)(nyq - 1) ? (float)(nyq - 1) : c);
        lo_out[i] = (int16_t)lo;
        hi_out[i] = (int16_t)hi;
        c_out[i] = c;
        tilt_out[i] = p->tilt_db_oct * log2f(sqrtf(f0 * f1) / 1000.0f);
    }
}

/* Band -> bar slot: PK_BLOCK adjacent bands stay together, blocks shuffled with a
 * fixed xorshift seed. Must stay identical to barSlots() in the prototype. */
static void build_pk_slots(audio_vis_t *v)
{
    const int n = v->p.bar_n;
    const int nblk = (n + PK_BLOCK - 1) / PK_BLOCK;
    uint8_t order[(MAX_BARS + PK_BLOCK - 1) / PK_BLOCK];
    for (int i = 0; i < nblk; i++)
    {
        order[i] = (uint8_t)i;
    }
    if (v->p.pk_shuffle)
    {
        uint32_t x = PK_SHUFFLE_SEED;
        for (int i = nblk - 1; i > 0; i--)
        {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            int j = (int)(x % (uint32_t)(i + 1));
            uint8_t t = order[i];
            order[i] = order[j];
            order[j] = t;
        }
    }
    int pos = 0;
    for (int b = 0; b < nblk; b++)
    {
        for (int k = order[b] * PK_BLOCK; k < (order[b] + 1) * PK_BLOCK && k < n; k++)
        {
            v->pk_slot[k] = (uint8_t)pos++;
        }
    }
}

static float band_mag(const audio_vis_t *v, int16_t lo, int16_t hi, float c)
{
    float m = 0.0f;
    if (hi >= lo)
    {
        for (int b = lo; b <= hi; b++)
        {
            m = v->mag[b] > m ? v->mag[b] : m;
        }
    }
    else
    {
        int ci = (int)c;
        float t = c - (float)ci;
        m = v->mag[ci] * (1.0f - t) + v->mag[ci + 1] * t;
    }
    return m;
}

static void build_tables(audio_vis_t *v)
{
    const audio_vis_params_t *p = &v->p;
    const float sr = (float)p->sample_rate;
    int levels = 0;
    while ((1 << levels) < FFT_N)
    {
        levels++;
    }
    for (int i = 0; i < FFT_N; i++)
    {
        int r = 0;
        for (int b = 0, x = i; b < levels; b++, x >>= 1)
        {
            r = (r << 1) | (x & 1);
        }
        v->rev[i] = (uint16_t)r;
        v->win[i] = 0.5f - 0.5f * cosf(2.0f * PI_F * (float)i / (float)(FFT_N - 1));
    }
    for (int i = 0; i < FFT_N / 2; i++)
    {
        v->cs[i] = cosf(2.0f * PI_F * (float)i / (float)FFT_N);
        v->sn[i] = sinf(2.0f * PI_F * (float)i / (float)FFT_N);
    }

    const int nyq = FFT_N / 2 - 1;
    build_log_bands(p, p->glow_lo_hz, p->glow_hi_hz, p->glow_bands,
                    v->band_lo, v->band_hi, v->band_c, v->band_tilt);
    build_log_bands(p, p->pk_lo_hz, p->pk_hi_hz, p->bar_n,
                    v->pk_lo, v->pk_hi, v->pk_c, v->pk_tilt);
    build_pk_slots(v);

    int b0 = (int)floorf(p->beat_lo_hz * FFT_N / sr);
    int b1 = (int)ceilf(p->beat_hi_hz * FFT_N / sr);
    v->beat_b0 = (int16_t)(b0 < 1 ? 1 : b0);
    v->beat_b1 = (int16_t)(b1 < v->beat_b0 ? v->beat_b0 : (b1 > nyq ? nyq : b1));

    build_ring_lut(v);

    const float R = p->ring_r, half_w = (p->ring_w + p->ring_glow_w) * 0.5f + 1.0f;
    for (int s = 0; s < RING_SEG; s++)
    {
        /* small overlap hides the seams between butt-capped segments */
        float a0 = (float)s * 360.0f / RING_SEG, a1 = (float)(s + 1) * 360.0f / RING_SEG + 0.3f;
        vis_seg_t *g = &v->ring_seg[s];
        g->x0 = v->cx + R * cosf(a0 * DEG2RAD);
        g->y0 = v->cy - R * sinf(a0 * DEG2RAD);
        g->x1 = v->cx + R * cosf(a1 * DEG2RAD);
        g->y1 = v->cy - R * sinf(a1 * DEG2RAD);
        g->ymin = fminf(g->y0, g->y1) - half_w;
        g->ymax = fmaxf(g->y0, g->y1) + half_w;
        v->ring_seg_color[s] = ring_color_at(v, (a0 + a1) * 0.5f);
    }

    const float dir = p->bar_cw ? -1.0f : 1.0f;
    for (int i = 0; i < p->bar_n; i++)
    {
        float a = (p->bar_start_deg + dir * (float)i / p->bar_n * 360.0f) * DEG2RAD;
        v->bar_cos[i] = cosf(a);
        v->bar_sin[i] = sinf(a);
    }
    for (int side = 0; side < 2; side++)
    {
        const float sgn = side == 0 ? -1.0f : 1.0f;
        for (int i = 0; i < p->glow_bands && i < MAX_BANDS; i++)
        {
            float f = p->glow_bands > 1 ? (float)i / (float)(p->glow_bands - 1) : 0.0f;
            float a = (p->glow_center_deg + sgn * f * p->glow_span_deg) * DEG2RAD;
            v->glow_cos[side][i] = cosf(a);
            v->glow_sin[side][i] = sinf(a);
        }
        for (int k = 0; k <= GLOW_INNER_SEG; k++)
        {
            float a = (p->glow_center_deg + sgn * (float)k / GLOW_INNER_SEG * p->glow_span_deg) * DEG2RAD;
            v->glow_ic_cos[side][k] = cosf(a);
            v->glow_ic_sin[side][k] = sinf(a);
        }
    }
    for (int b = 0; b < BAR_BUCKETS; b++)
    {
        float a = p->bar_start_deg + dir * ((float)b + 0.5f) / BAR_BUCKETS * 360.0f;
        v->bar_bucket_color[b] = rgb_a(mix_rgb(p->bar_color, ring_color_at(v, a), p->bar_tint), p->bar_a);
    }
    for (int c = 0; c < TRI_COLORS; c++)
    {
        v->tri_color[c] = rgb_a(p->tri_colors[c], 1.0f);
    }
}

/*============================================================================*
 *                          Baked ring image
 *============================================================================*/
/* The ring never changes, and stroking it costs two passes over 60 coloured
 * segments per section. Rasterise it once into an ARGB8888 image and blit that.
 * Two concentric bands are all it is, so cover them analytically: AGGE writes
 * source-over a zeroed buffer as pre-multiplied alpha, which the blit would
 * then apply a second time. */
static bool ring_bake(audio_vis_t *v)
{
#if !AUDIO_VIS_RING_BAKED
    GUI_UNUSED(v);
    return false;
#else
    const audio_vis_params_t *p = &v->p;
    const float ring_hw = p->ring_w * 0.5f;
    const float glow_hw = (p->ring_w + p->ring_glow_w) * 0.5f;
    const float glow_a = (p->ring_glow_w > 0.0f && p->ring_glow_a > 0.0f) ? clamp01(p->ring_glow_a) : 0.0f;
    const bool ticks = p->tick_on && p->tick_a > 0.0f && (p->tick_out > 0.0f || p->tick_in > 0.0f);
    float reach = glow_a > 0.0f ? glow_hw : ring_hw;
    reach = ticks && p->tick_out > reach ? p->tick_out : reach;
    const float outer = p->ring_r + reach + RING_BAKE_PAD;
    int side = (int)(outer * 2.0f) + 2;
    if (side & 1)
    {
        side++;                             /* even side keeps the centre on a pixel */
    }

    uint32_t bytes = (uint32_t)sizeof(gui_rgb_data_head_t) + (uint32_t)side * (uint32_t)side * 4u;
    uint8_t *buf = gui_malloc(bytes);
    if (buf == NULL)
    {
        return false;
    }
    memset(buf, 0, bytes);
    {
        gui_rgb_data_head_t *head = (gui_rgb_data_head_t *)(void *)buf;
        head->type = ARGB8888;
        head->w = (short)side;
        head->h = (short)side;
    }

    v->ring_size = (int16_t)side;
    v->ring_ox = (int16_t)((int)floorf(v->cx + 0.5f) - side / 2);
    v->ring_oy = (int16_t)((int)floorf(v->cy + 0.5f) - side / 2);
    v->ring_cx = v->cx - (float)v->ring_ox;
    v->ring_cy = v->cy - (float)v->ring_oy;

    /* Tick i sits at bar_start_deg + dir * i * step, as the bars in build_tables(). */
    const float step = 360.0f / (float)p->bar_n, dir = p->bar_cw ? -1.0f : 1.0f;
    const float tick_hw = p->tick_w * 0.5f, tick_a = clamp01(p->tick_a);
    const float r_in = p->ring_r - p->tick_in, r_out = p->ring_r + p->tick_out;

    uint8_t *pix = buf + sizeof(gui_rgb_data_head_t);
    for (int j = 0; j < side; j++)
    {
        uint8_t *row = pix + (size_t)j * (size_t)side * 4u;
        float dy = v->ring_cy - ((float)j + 0.5f);

        for (int i = 0; i < side; i++)
        {
            float dx = ((float)i + 0.5f) - v->ring_cx;
            float r = sqrtf(dx * dx + dy * dy);
            float d = fabsf(r - p->ring_r);
            float cov_ring = clamp01(ring_hw + 0.5f - d);
            float cov_glow = clamp01(glow_hw + 0.5f - d) * glow_a;
            float a = cov_ring + cov_glow * (1.0f - cov_ring);
            float deg = atan2f(dy, dx) * (180.0f / PI_F);
            uint32_t c = ring_color_at(v, deg);

            if (ticks && r > r_in - 1.0f && r < r_out + 1.0f)
            {
                /* nearest tick, then perpendicular distance to its centre line */
                float k = floorf((deg - p->bar_start_deg) * dir / step + 0.5f);
                float off = (deg - (p->bar_start_deg + dir * k * step)) * DEG2RAD;
                float cov = clamp01(tick_hw + 0.5f - fabsf(r * sinf(off)));
                cov *= clamp01(r - r_in + 0.5f) * clamp01(r_out - r + 0.5f) * tick_a;
                if (cov > 0.0f)
                {
                    float tdeg = p->bar_start_deg + dir * k * step;
                    uint32_t tc = mix_rgb(p->bar_color, ring_color_at(v, tdeg), p->bar_tint);
                    /* tick over ring, straight alpha out */
                    float ao = cov + a * (1.0f - cov);
                    c = mix_rgb(c, tc, ao > 0.0f ? cov / ao : 0.0f);
                    a = ao;
                }
            }

            if (a < 0.004f)
            {
                continue;
            }
            uint8_t *px = row + i * 4;
            px[0] = (uint8_t)(c & 0xFF);
            px[1] = (uint8_t)((c >> 8) & 0xFF);
            px[2] = (uint8_t)((c >> 16) & 0xFF);
            px[3] = (uint8_t)(a * 255.0f + 0.5f);
        }
    }

    v->ring_draw = gui_malloc(sizeof(draw_img_t));
    if (v->ring_draw == NULL)
    {
        gui_free(buf);
        return false;
    }
    memset(v->ring_draw, 0, sizeof(draw_img_t));
    v->ring_draw->data = buf;
    v->ring_draw->opacity_value = 0xFF;
    v->ring_draw->blend_mode = IMG_SRC_OVER_MODE;
    v->ring_draw->high_quality = 0;          /* axis aligned, filtering only costs time */
    v->ring_img = buf;

    /* The image lives in PSRAM, which the blit engine reads behind the D-cache. */
    gui_get_dc()->cache_need_clean = 1;
    return true;
#endif
}

static void run_fft(audio_vis_t *v)
{
    float *re = v->re, *im = v->im;
    for (int size = 2; size <= FFT_N; size <<= 1)
    {
        int half = size >> 1, step = FFT_N / size;
        for (int i = 0; i < FFT_N; i += size)
        {
            for (int j = 0; j < half; j++)
            {
                int k = j * step, a = i + j, b = a + half;
                float tr = re[b] * v->cs[k] + im[b] * v->sn[k];
                float ti = im[b] * v->cs[k] - re[b] * v->sn[k];
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
            }
        }
    }
    /* full-scale sine reads 1.0 with the Hann window */
    const float norm = 4.0f / FFT_N;
    for (int i = 0; i < FFT_N / 2; i++)
    {
        v->mag[i] = sqrtf(re[i] * re[i] + im[i] * im[i]) * norm;
    }
}

static void spawn_tri(audio_vis_t *v)
{
    const audio_vis_params_t *p = &v->p;
    uint16_t cap = p->tri_max < MAX_TRIS ? p->tri_max : MAX_TRIS;
    if (v->tri_count >= cap)
    {
        return;
    }
    vis_tri_t *t = &v->tris[v->tri_count++];
    float u = frand(v);
    t->r = p->ring_r * (p->tri_rmin + (p->tri_rmax - p->tri_rmin) * u * u);
    t->life = p->tri_lmin + frand(v) * fmaxf(0.0f, p->tri_lmax - p->tri_lmin);
    t->size = p->tri_smin + frand(v) * fmaxf(0.0f, p->tri_smax - p->tri_smin);
    float base = frand(v) * 2.0f * PI_F;
    for (int k = 0; k < 3; k++)
    {
        float a = base + (float)k * 2.0944f + (frand(v) - 0.5f) * 0.9f;
        float d = t->size * (0.55f + frand(v) * 0.45f);
        t->vx[k] = cosf(a) * d;
        t->vy[k] = sinf(a) * d;
    }
    t->th = frand(v) * 2.0f * PI_F;
    t->vr = p->tri_drift;
    t->vt = (frand(v) - 0.5f) * 2.0f * p->tri_jitter;
    t->rot = frand(v) * 2.0f * PI_F;
    t->spin = (frand(v) - 0.5f) * 2.0f * p->tri_spin;
    t->age = 0.0f;
    t->amax = p->tri_a * (0.45f + frand(v) * 0.55f);
    t->line = frand(v) < p->tri_line;

    uint32_t sum = 0;
    for (int c = 0; c < TRI_COLORS; c++)
    {
        sum += p->tri_weights[c];
    }
    float r = frand(v) * (float)(sum ? sum : 1u);
    t->color = TRI_COLORS - 1;
    for (int c = 0; c < TRI_COLORS; c++)
    {
        r -= (float)(sum ? p->tri_weights[c] : 1u);
        if (r <= 0.0f)
        {
            t->color = (uint8_t)c;
            break;
        }
    }
}

static void on_beat(audio_vis_t *v)
{
    for (int i = 0; i < v->p.tri_burst; i++)
    {
        spawn_tri(v);
    }
    for (int i = 0; i < v->tri_count; i++)
    {
        v->tris[i].vr += v->p.tri_kick * (0.4f + frand(v) * 0.6f);
    }
}

static void analyze(audio_vis_t *v, float dt, uint32_t now)
{
    const audio_vis_params_t *p = &v->p;
    const int nb = p->bar_n, ng = p->glow_bands;
    uint32_t w = v->pcm_w;
#if AUDIO_VIS_PERF_LOG
    uint32_t t_mark = gui_us_get();
#endif

    if (w != v->last_w)
    {
        v->last_w = w;
        v->last_new_ms = now;
    }
    bool live = w != 0 && (now - v->last_new_ms) < SILENCE_MS;

    if (live)
    {
        for (int i = 0; i < FFT_N; i++)
        {
            float s = (float)v->pcm[(w - FFT_N + (uint32_t)i) & PCM_RING_MASK] * (1.0f / 32768.0f);
            v->re[v->rev[i]] = s * v->win[i];
            v->im[v->rev[i]] = 0.0f;
        }
        run_fft(v);
        TMARK(TP_FFT);

        const float span_db = p->ceil_db - p->floor_db;
        if (p->bar_src == AUDIO_VIS_BAR_WAVE)
        {
            /* bars: peak |x| per bar over the latest wave_ms of PCM */
            uint32_t total = (uint32_t)(p->sample_rate * p->wave_ms / 1000.0f);
            total = total > PCM_RING_N ? PCM_RING_N : (total < (uint32_t)nb ? (uint32_t)nb : total);
            const float per = (float)total / nb, thr = p->wave_thr;
            for (int i = 0; i < nb; i++)
            {
                uint32_t k0 = (uint32_t)((float)i * per), k1 = (uint32_t)((float)(i + 1) * per);
                k1 = k1 > k0 ? k1 : k0 + 1;
                int m = 0;
                for (uint32_t k = k0; k < k1; k++)
                {
                    int s = v->pcm[(w - total + k) & PCM_RING_MASK];
                    s = s < 0 ? -s : s;
                    m = s > m ? s : m;
                }
                v->bar_target[i] = clamp01(((float)m * (1.0f / 32768.0f) * p->wave_gain - thr) / (1.0f - thr));
            }
        }
        else
        {
            /* bars: bands standing above their +-pk_env neighbourhood. A broadband hit
             * lifts the band and its neighbourhood together, so it does not fill the ring. */
            for (int i = 0; i < nb; i++)
            {
                float db = 20.0f * fast_log10(band_mag(v, v->pk_lo[i], v->pk_hi[i], v->pk_c[i]) + 1e-9f) + v->pk_tilt[i];
                v->pk_lvl[i] = clamp01((db - p->floor_db) / span_db);
            }
            const int e = p->pk_env < 1 ? 1 : p->pk_env;
            const float inv = 1.0f / (float)(2 * e + 1);
            float sum = 0.0f;
            for (int i = -e; i <= e; i++)
            {
                sum += v->pk_lvl[i < 0 ? 0 : (i > nb - 1 ? nb - 1 : i)];
            }
            for (int i = 0; i < nb; i++)
            {
                v->bar_target[v->pk_slot[i]] = clamp01((v->pk_lvl[i] - sum * inv - p->pk_thr) * p->pk_gain);
                int add = i + e + 1, sub = i - e;
                sum += v->pk_lvl[add > nb - 1 ? nb - 1 : add] - v->pk_lvl[sub < 0 ? 0 : sub];
            }
        }

        TMARK(TP_BARS);

        /* glow: only energy above each band's slow average pushes it out */
        const float avg_k = per_dt(p->glow_avg_k, dt);
        for (int i = 0; i < ng; i++)
        {
            float m = band_mag(v, v->band_lo[i], v->band_hi[i], v->band_c[i]);
            float db = 20.0f * fast_log10(m + 1e-9f) + v->band_tilt[i];
            float lvl = clamp01((db - p->floor_db) / span_db);
            v->glow_avg[i] += (lvl - v->glow_avg[i]) * avg_k;
            v->glow_target[i] = clamp01((lvl - v->glow_avg[i] - p->glow_thr) * p->glow_gain);
        }

        TMARK(TP_GLOWLVL);

        float e = 0.0f;
        for (int b = v->beat_b0; b <= v->beat_b1; b++)
        {
            e += v->mag[b] * v->mag[b];
        }
        e /= (float)(v->beat_b1 - v->beat_b0 + 1);
        if (e > v->beat_avg * p->beat_sens && e > 1e-5f && v->sim_time - v->beat_last > p->beat_cool_s)
        {
            v->beat_last = v->sim_time;
            v->beat_env = 1.0f;
            on_beat(v);
        }
        v->beat_avg += (e - v->beat_avg) * per_dt(0.07f, dt);
        TMARK(TP_BEAT);
    }
    else
    {
        memset(v->bar_target, 0, sizeof(v->bar_target));
        memset(v->glow_target, 0, sizeof(v->glow_target));
        TMARK(TP_FFT);
        TMARK(TP_BARS);
        TMARK(TP_GLOWLVL);
        TMARK(TP_BEAT);
    }

    for (int s = 0; s < p->glow_smooth; s++)
    {
        for (int i = 0; i < ng; i++)
        {
            float a = v->glow_target[i > 0 ? i - 1 : 0];
            float c = v->glow_target[i < ng - 1 ? i + 1 : ng - 1];
            v->glow_tmp[i] = (a + 2.0f * v->glow_target[i] + c) * 0.25f;
        }
        memcpy(v->glow_target, v->glow_tmp, sizeof(float) * (size_t)ng);
    }

    const float atk = per_dt(p->attack, dt), rel = per_dt(p->release, dt);
    for (int i = 0; i < nb; i++)
    {
        float t = v->bar_target[i], c = v->bar_val[i];
        v->bar_val[i] = c + (t - c) * (t > c ? atk : rel);
    }
    const float gatk = per_dt(p->glow_atk, dt), grel = per_dt(p->glow_rel, dt);
    for (int i = 0; i < ng; i++)
    {
        float t = v->glow_target[i], c = v->glow_val[i];
        v->glow_val[i] = c + (t - c) * (t > c ? gatk : grel);
    }
    v->beat_env *= expf(-dt * p->beat_decay);
    TMARK(TP_SLEW);
}

static void update_tris(audio_vis_t *v, float dt)
{
    const audio_vis_params_t *p = &v->p;
    v->spawn_acc += p->tri_rate * dt;
    while (v->spawn_acc >= 1.0f)
    {
        spawn_tri(v);
        v->spawn_acc -= 1.0f;
    }
    const float pull = fminf(1.0f, dt * 3.0f);
    uint16_t keep = 0;
    for (uint16_t i = 0; i < v->tri_count; i++)
    {
        vis_tri_t *t = &v->tris[i];
        t->age += dt;
        t->vr += (p->tri_drift - t->vr) * pull;
        t->r += t->vr * dt;
        t->th += t->vt / fmaxf(20.0f, t->r) * dt;
        t->rot += t->spin * dt;
        if (t->age < t->life && t->r < v->w)
        {
            v->tris[keep++] = *t;
        }
    }
    v->tri_count = keep;
}

static void build_geometry(audio_vis_t *v)
{
    const audio_vis_params_t *p = &v->p;
    const float R = p->ring_r, cx = v->cx, cy = v->cy;

    /* With the ticks baked, a resting bar is already on screen; only grown ones are drawn. */
    const bool ticks = v->ring_img != NULL && p->tick_on;
    uint16_t live = 0;
    for (int i = 0; i < p->bar_n; i++)
    {
        float lv = fast_pow01(v->bar_val[i], p->bar_gamma);
        vis_seg_t *g = &v->bar_geo[i];
        g->skip = ticks && lv * p->bar_max < BAR_SKIP_PX;
        if (g->skip)
        {
            continue;
        }
        live++;
        float lo = p->bar_min + lv * p->bar_max, li = lo * p->bar_in;
        g->x0 = cx + v->bar_cos[i] * (R - li);
        g->y0 = cy - v->bar_sin[i] * (R - li);
        g->x1 = cx + v->bar_cos[i] * (R + lo);
        g->y1 = cy - v->bar_sin[i] * (R + lo);
        g->ymin = fminf(g->y0, g->y1) - p->bar_w;
        g->ymax = fmaxf(g->y0, g->y1) + p->bar_w;
    }
    v->bars_live = live;

    /* Glow: one polygon per side with a near-to-far linear gradient, no offscreen blur. */
    const int ng = p->glow_bands;
    const float len = p->glow_len * (1.0f + p->glow_boost * v->beat_env);
    for (int side = 0; side < 2; side++)
    {
        vis_glow_geo_t *g = &v->glow_geo[side];
        uint16_t n = 0;
        for (int i = 0; i < ng; i++)
        {
            float r = R + p->glow_base + fast_pow01(v->glow_val[i], p->glow_gamma) * len;
            g->x[n] = cx + r * v->glow_cos[side][i];
            g->y[n++] = cy - r * v->glow_sin[side][i];
        }
        for (int k = GLOW_INNER_SEG; k >= 0; k--)
        {
            float rr = R - 2.0f;
            g->x[n] = cx + rr * v->glow_ic_cos[side][k];
            g->y[n++] = cy - rr * v->glow_ic_sin[side][k];
        }
        g->n = n;
        g->ymin = g->ymax = g->y[0];
        for (uint16_t k = 1; k < n; k++)
        {
            g->ymin = fminf(g->ymin, g->y[k]);
            g->ymax = fmaxf(g->ymax, g->y[k]);
        }
        /* the gradient runs from the table's first angle to its last */
        const int last = ng > 1 ? ng - 1 : 0;
        g->gx0 = cx + R * v->glow_cos[side][0];
        g->gy0 = cy - R * v->glow_sin[side][0];
        g->gx1 = cx + R * v->glow_cos[side][last];
        g->gy1 = cy - R * v->glow_sin[side][last];
        uint32_t near = side == 0 ? p->glow_top : p->glow_bot;
        g->c0 = rgb_a(near, p->glow_a);
        g->c1 = rgb_a(p->glow_far, p->glow_a * p->glow_far_a);
    }

    /* Shards: bucket by color and quantized alpha so each bucket is one fill. */
    uint8_t bucket[MAX_TRIS];
    uint8_t count[TRI_BUCKETS + 1];
    memset(count, 0, sizeof(count));
    for (uint16_t i = 0; i < v->tri_count; i++)
    {
        const vis_tri_t *t = &v->tris[i];
        vis_tri_geo_t *g = &v->tri_geo[i];
        float k = t->age / t->life;
        float env = k < 0.15f ? k / 0.15f : (k > 0.7f ? (1.0f - k) / 0.3f : 1.0f);
        float a = clamp01(t->amax * env * (1.0f + 0.3f * v->beat_env));
        int lvl = (int)(a * TRI_ALPHA_LEVELS + 0.5f);
        bucket[i] = TRI_BUCKETS;
        if (lvl <= 0)
        {
            count[TRI_BUCKETS]++;
            continue;
        }
        bucket[i] = (uint8_t)(t->color * TRI_ALPHA_LEVELS + lvl - 1);
        count[bucket[i]]++;

        float x = cx + t->r * cosf(t->th), y = cy - t->r * sinf(t->th);
        float c = cosf(t->rot), s = sinf(t->rot);
        if (t->line)
        {
            float L = t->size * 1.4f, nx = -s * 0.5f, ny = c * 0.5f;
            g->x[0] = x - c * L + nx; g->y[0] = y - s * L + ny;
            g->x[1] = x + c * L + nx; g->y[1] = y + s * L + ny;
            g->x[2] = x + c * L - nx; g->y[2] = y + s * L - ny;
            g->x[3] = x - c * L - nx; g->y[3] = y - s * L - ny;
            g->n = 4;
        }
        else
        {
            for (int q = 0; q < 3; q++)
            {
                g->x[q] = x + t->vx[q] * c - t->vy[q] * s;
                g->y[q] = y + t->vx[q] * s + t->vy[q] * c;
            }
            g->n = 3;
        }
        g->ymin = g->ymax = g->y[0];
        for (int q = 1; q < g->n; q++)
        {
            g->ymin = fminf(g->ymin, g->y[q]);
            g->ymax = fmaxf(g->ymax, g->y[q]);
        }
    }
    uint8_t fill[TRI_BUCKETS + 1];
    v->tri_bucket_start[0] = 0;
    for (int b = 0; b < TRI_BUCKETS; b++)
    {
        v->tri_bucket_start[b + 1] = (uint8_t)(v->tri_bucket_start[b] + count[b]);
        fill[b] = v->tri_bucket_start[b];
    }
    for (uint16_t i = 0; i < v->tri_count; i++)
    {
        if (bucket[i] < TRI_BUCKETS)
        {
            v->tri_order[fill[bucket[i]]++] = (uint8_t)i;
        }
    }
}

static void frame_timer_cb(void *obj)
{
    audio_vis_t *v = s_vis;
    GUI_UNUSED(obj);
    if (v == NULL)
    {
        return;
    }
    uint32_t t0 = gui_us_get();
    uint32_t now = gui_ms_get();
#if AUDIO_VIS_PERF_LOG
    uint32_t t_mark = t0;
#endif
    float dt = v->last_ms ? (float)(now - v->last_ms) * 0.001f : 1.0f / 30.0f;
    dt = dt > 0.1f ? 0.1f : (dt <= 0.0f ? 0.001f : dt);
    v->last_ms = now;
    v->sim_time += dt;

    if (v->feed != NULL)
    {
        v->feed(v, v->feed_user);
    }
    TMARK(TP_FEED);
    analyze(v, dt, now);
#if AUDIO_VIS_PERF_LOG
    t_mark = gui_us_get();          /* analyze marks its own phases */
#endif
    update_tris(v, dt);
    TMARK(TP_TRIS);
    build_geometry(v);
    TMARK(TP_GEO);
    v->frame_stale = 1;

#if AUDIO_VIS_PERF_LOG
    v->perf_analyze_us += gui_us_get() - t0;
    v->perf_bars += v->bars_live;
    if (v->perf_frames == 0)
    {
        v->perf_start_ms = now;
    }
    if (++v->perf_frames >= PERF_LOG_FRAMES)
    {
        uint32_t span = now - v->perf_start_ms;
        gui_log("[audio_vis] %u fps, per frame: analyze %u us, draw %u us, shards %u, bars %u\n",
                (unsigned)(span ? (v->perf_frames - 1u) * 1000u / span : 0u),
                (unsigned)(v->perf_analyze_us / v->perf_frames),
                (unsigned)(v->perf_draw_us / v->perf_frames), (unsigned)v->tri_count,
                (unsigned)(v->perf_bars / v->perf_frames));
        /* separate prefix so fxparse's [audio_vis] matcher never sees this line */
        const uint32_t n = v->perf_frames;
        gui_log("[audio_vis_stage] per frame us/calls: glow %u/%u, tri %u/%u, ring %u/%u, "
                "bar %u/%u, gap %u, sections %u, clear %u/%u, copy %u/%u\n",
                (unsigned)(v->perf_stage_us[PERF_GLOW] / n), (unsigned)(v->perf_calls[PERF_GLOW] / n),
                (unsigned)(v->perf_stage_us[PERF_TRI] / n), (unsigned)(v->perf_calls[PERF_TRI] / n),
                (unsigned)(v->perf_stage_us[PERF_RING] / n), (unsigned)(v->perf_calls[PERF_RING] / n),
                (unsigned)(v->perf_stage_us[PERF_BAR] / n), (unsigned)(v->perf_calls[PERF_BAR] / n),
                (unsigned)(v->perf_gap_us / n), (unsigned)(v->perf_sections / n),
                (unsigned)(v->perf_stage_us[PERF_CLEAR] / n), (unsigned)(v->perf_calls[PERF_CLEAR] / n),
                (unsigned)(v->perf_stage_us[PERF_COPY] / n), (unsigned)(v->perf_calls[PERF_COPY] / n));
        /* same separate prefix; splits the [audio_vis] "analyze" bucket */
        gui_log("[audio_vis_tphase] per frame us: feed %u, fft %u, bars %u, glowlvl %u, "
                "beat %u, slew %u, tris %u, geo %u\n",
                (unsigned)(v->perf_t_us[TP_FEED] / n), (unsigned)(v->perf_t_us[TP_FFT] / n),
                (unsigned)(v->perf_t_us[TP_BARS] / n), (unsigned)(v->perf_t_us[TP_GLOWLVL] / n),
                (unsigned)(v->perf_t_us[TP_BEAT] / n), (unsigned)(v->perf_t_us[TP_SLEW] / n),
                (unsigned)(v->perf_t_us[TP_TRIS] / n), (unsigned)(v->perf_t_us[TP_GEO] / n));
        v->perf_frames = 0;
        v->perf_analyze_us = 0;
        v->perf_draw_us = 0;
        v->perf_bars = 0;
        memset(v->perf_stage_us, 0, sizeof(v->perf_stage_us));
        memset(v->perf_calls, 0, sizeof(v->perf_calls));
        memset(v->perf_t_us, 0, sizeof(v->perf_t_us));
        v->perf_sections = 0;
        v->perf_gap_us = 0;
    }
#else
    GUI_UNUSED(t0);
#endif
}

/* Sutherland-Hodgman against y >= y0 (keep_below) or y <= y0. */
static uint16_t clip_half_y(const float *xs, const float *ys, uint16_t n, float y0, int keep_below,
                            float *ox, float *oy)
{
    uint16_t m = 0;
    for (uint16_t i = 0; i < n; i++)
    {
        uint16_t j = (uint16_t)(i + 1 == n ? 0 : i + 1);
        float da = keep_below ? ys[i] - y0 : y0 - ys[i];
        float db = keep_below ? ys[j] - y0 : y0 - ys[j];
        if (da >= 0.0f)
        {
            ox[m] = xs[i];
            oy[m++] = ys[i];
        }
        if ((da >= 0.0f) != (db >= 0.0f))
        {
            float t = da / (da - db);
            ox[m] = xs[i] + (xs[j] - xs[i]) * t;
            oy[m++] = y0;
        }
    }
    return m;
}

/* Every section used to receive the whole glow polygon, and the per-fill cost of
 * flattening and edge setup is the same however few rows fall in the band. Cutting it
 * to the band leaves every in-band edge collinear with the original, so the pixels match. */
static uint16_t glow_clip_band(audio_vis_t *v, const vis_glow_geo_t *g, float y_top, float y_bot)
{
    if (g->ymin >= y_top && g->ymax <= y_bot)
    {
        memcpy(v->clip_x[1], g->x, sizeof(float) * g->n);
        memcpy(v->clip_y[1], g->y, sizeof(float) * g->n);
        return g->n;
    }
    uint16_t m = clip_half_y(g->x, g->y, g->n, y_top, 1, v->clip_x[0], v->clip_y[0]);
    return m < 3 ? 0 : clip_half_y(v->clip_x[0], v->clip_y[0], m, y_bot, 0, v->clip_x[1], v->clip_y[1]);
}

/* Issues every layer that meets widget rows [sy1, sy2]. vg draws into dc's buffer, and
 * base maps widget coordinates to dc pixels for the ring blit. */
static void draw_layers(audio_vis_t *v, NVGcontext *vg, gui_dispdev_t *dc, const gui_matrix_t *base,
                        float sy1, float sy2)
{
    const audio_vis_params_t *p = &v->p;
#if AUDIO_VIS_PERF_LOG
    uint32_t t_mark = gui_us_get();
#endif
#define IN_SECTION(lo, hi) ((hi) >= sy1 && (lo) <= sy2)
    for (int side = 0; side < 2; side++)
    {
        const vis_glow_geo_t *g = &v->glow_geo[side];
        if (g->n < 3 || !IN_SECTION(g->ymin, g->ymax))
        {
            continue;
        }
        uint16_t cn = glow_clip_band(v, g, sy1 - GLOW_CLIP_PAD, sy2 + GLOW_CLIP_PAD);
        if (cn < 3)
        {
            continue;
        }
        const float *cxs = v->clip_x[1], *cys = v->clip_y[1];
        nvgBeginPath(vg);
        nvgMoveTo(vg, cxs[0], cys[0]);
        for (uint16_t k = 1; k < cn; k++)
        {
            nvgLineTo(vg, cxs[k], cys[k]);
        }
        nvgClosePath(vg);
        nvgFillPaint(vg, nvgLinearGradient(vg, g->gx0, g->gy0, g->gx1, g->gy1, g->c0, g->c1));
        nvgFill(vg);
        PERF_CALL(PERF_GLOW);
    }
    PERF_MARK(PERF_GLOW);

    for (int b = 0; b < TRI_BUCKETS; b++)
    {
        int any = 0;
        for (int j = v->tri_bucket_start[b]; j < v->tri_bucket_start[b + 1]; j++)
        {
            const vis_tri_geo_t *g = &v->tri_geo[v->tri_order[j]];
            if (!IN_SECTION(g->ymin, g->ymax))
            {
                continue;
            }
            if (!any)
            {
                nvgBeginPath(vg);
                any = 1;
            }
            nvgMoveTo(vg, g->x[0], g->y[0]);
            for (int q = 1; q < g->n; q++)
            {
                nvgLineTo(vg, g->x[q], g->y[q]);
            }
            nvgClosePath(vg);
        }
        if (any)
        {
            NVGcolor c = v->tri_color[b / TRI_ALPHA_LEVELS];
            c.a = (float)(b % TRI_ALPHA_LEVELS + 1) / TRI_ALPHA_LEVELS;
            nvgFillColor(vg, c);
            nvgFill(vg);
            PERF_CALL(PERF_TRI);
        }
    }
    PERF_MARK(PERF_TRI);

    if (v->ring_img != NULL)
    {
        /* One blit per section replaces both stroke passes over the ring. */
        gui_matrix_t m;
        memcpy(&m, base, sizeof(m));
        matrix_translate((float)v->ring_ox, (float)v->ring_oy, &m);
        memcpy(&v->ring_draw->matrix, &m, sizeof(m));
        memcpy(&v->ring_draw->inverse, &m, sizeof(m));
        matrix_inverse(&v->ring_draw->inverse);
        draw_img_load_scale(v->ring_draw, IMG_SRC_MEMADDR);
        draw_img_new_area(v->ring_draw, NULL);
        gui_acc_blit_to_dc(v->ring_draw, dc, NULL);
        if (draw_img_acc_end_cb != NULL)
        {
            draw_img_acc_end_cb(v->ring_draw);
        }
        PERF_CALL(PERF_RING);
    }
    else
    {
        for (int pass = 0; pass < 2; pass++)
        {
            if (pass == 0 && (p->ring_glow_w <= 0.0f || p->ring_glow_a <= 0.0f))
            {
                continue;
            }
            nvgStrokeWidth(vg, pass == 0 ? p->ring_w + p->ring_glow_w : p->ring_w);
            for (int s = 0; s < RING_SEG; s++)
            {
                const vis_seg_t *g = &v->ring_seg[s];
                if (!IN_SECTION(g->ymin, g->ymax))
                {
                    continue;
                }
                nvgBeginPath(vg);
                nvgMoveTo(vg, g->x0, g->y0);
                nvgLineTo(vg, g->x1, g->y1);
                nvgStrokeColor(vg, rgb_a(v->ring_seg_color[s], pass == 0 ? p->ring_glow_a : 1.0f));
                nvgStroke(vg);
                PERF_CALL(PERF_RING);
            }
        }
    }
    PERF_MARK(PERF_RING);

    /* A butt-capped bar is a rectangle, so fill it directly: the AGGE backend strokes from
     * the centreline with its own generator, which is slower and under-covers sub-pixel
     * widths. Vertex order matches the outline nanovg would build for the stroke. */
    const float bar_hw = p->bar_w * 0.5f;
    for (int b = 0; b < BAR_BUCKETS; b++)
    {
        int i0 = b * p->bar_n / BAR_BUCKETS, i1 = (b + 1) * p->bar_n / BAR_BUCKETS;
        int any = 0;
        for (int i = i0; i < i1; i++)
        {
            const vis_seg_t *g = &v->bar_geo[i];
            if (g->skip || !IN_SECTION(g->ymin, g->ymax))
            {
                continue;
            }
            if (!any)
            {
                nvgBeginPath(vg);
                any = 1;
            }
            /* perpendicular of the bar direction (cos, -sin) is (sin, cos) */
            const float nx = v->bar_sin[i] * bar_hw, ny = v->bar_cos[i] * bar_hw;
            nvgMoveTo(vg, g->x0 + nx, g->y0 + ny);
            nvgLineTo(vg, g->x0 - nx, g->y0 - ny);
            nvgLineTo(vg, g->x1 - nx, g->y1 - ny);
            nvgLineTo(vg, g->x1 + nx, g->y1 + ny);
            nvgClosePath(vg);
        }
        if (any)
        {
            nvgFillColor(vg, v->bar_bucket_color[b]);
            nvgFill(vg);
            PERF_CALL(PERF_BAR);
        }
    }
    PERF_MARK(PERF_BAR);
#undef IN_SECTION
    GUI_UNUSED(dc);
}

#if AUDIO_VIS_FULL_FRAME
/* the AGGE backend has no public header; gui_canvas.c declares these the same way */
extern NVGcontext *nvgCreateAGGE(uint32_t w, uint32_t h, uint32_t stride, enum NVGtexture format,
                                 uint8_t *data);
extern void nvgDeleteAGGE(NVGcontext *ctx);

/* false leaves frame_img NULL, and draw_cb keeps drawing every section itself. */
static bool frame_img_alloc(audio_vis_t *v)
{
    const uint32_t w = (uint32_t)v->w, h = (uint32_t)v->h;
    uint8_t *buf = gui_malloc((uint32_t)sizeof(gui_rgb_data_head_t) + w * h * 2u);
    draw_img_t *d = gui_malloc(sizeof(draw_img_t));
    if (buf == NULL || d == NULL)
    {
        if (buf != NULL)
        {
            gui_free(buf);
        }
        if (d != NULL)
        {
            gui_free(d);
        }
        return false;
    }
    memset(buf, 0, sizeof(gui_rgb_data_head_t));
    gui_rgb_data_head_t *head = (gui_rgb_data_head_t *)(void *)buf;
    head->type = RGB565;
    head->w = (short)w;
    head->h = (short)h;
    memset(d, 0, sizeof(*d));
    d->data = buf;
    d->opacity_value = 0xFF;
    d->blend_mode = IMG_BYPASS_MODE;    /* opaque RGB565 at 1:1 is a plain PPE copy */
    v->frame_img = buf;
    v->frame_draw = d;
    v->frame_stale = 1;
    return true;
}

static void frame_render(audio_vis_t *v)
{
#if AUDIO_VIS_PERF_LOG
    uint32_t t_clear = gui_us_get();
#endif
    const int w = (int)v->w, h = (int)v->h;
    uint8_t *pix = v->frame_img + sizeof(gui_rgb_data_head_t);
    memset(pix, 0, (size_t)w * (size_t)h * 2u);

    /* The ring blit takes its target from a dc, so hand it one that covers the image. */
    gui_dispdev_t fdc;
    memcpy(&fdc, gui_get_dc(), sizeof(fdc));
    fdc.frame_buf = pix;
    fdc.fb_width = (uint16_t)w;
    fdc.fb_height = (uint16_t)h;
    fdc.bit_depth = 16;
    fdc.section = (gui_rect_t) {0, 0, (int16_t)(w - 1), (int16_t)(h - 1)};
    fdc.section_count = 0;
    /* The PPE ring blit reads and writes the image after the CPU filled the layers
     * below it: the flag makes that blit write back and drop the D-cache first. */
    fdc.cache_need_clean = true;

    NVGcontext *vg = nvgCreateAGGE((uint32_t)w, (uint32_t)h, (uint32_t)w * 2u, NVG_TEXTURE_BGR565, pix);
    nvgBeginFrame(vg, (float)w, (float)h, 1);
    nvgScissor(vg, 0.0f, 0.0f, (float)w, (float)h);
    nvgResetTransform(vg);
    gui_matrix_t identity;
    matrix_identity(&identity);
#if AUDIO_VIS_PERF_LOG
    v->perf_stage_us[PERF_CLEAR] += gui_us_get() - t_clear;
    v->perf_calls[PERF_CLEAR]++;
#endif
    draw_layers(v, vg, &fdc, &identity, -1.0f, (float)h + 1.0f);
    nvgEndFrame(vg);
    nvgDeleteAGGE(vg);
    /* the bars were written through the cache, and the section copies read via PPE */
    gui_get_dc()->cache_need_clean = 1;
}

static void frame_copy(audio_vis_t *v, const gui_canvas_t *canvas, gui_dispdev_t *dc)
{
#if AUDIO_VIS_PERF_LOG
    uint32_t t = gui_us_get();
#endif
    draw_img_t *d = v->frame_draw;
    memcpy(&d->matrix, canvas->base.matrix, sizeof(d->matrix));
    memcpy(&d->inverse, canvas->base.matrix, sizeof(d->inverse));
    matrix_inverse(&d->inverse);
    draw_img_load_scale(d, IMG_SRC_MEMADDR);
    draw_img_new_area(d, NULL);
    gui_acc_blit_to_dc(d, dc, NULL);
    if (draw_img_acc_end_cb != NULL)
    {
        draw_img_acc_end_cb(d);
    }
#if AUDIO_VIS_PERF_LOG
    v->perf_stage_us[PERF_COPY] += gui_us_get() - t;
    v->perf_calls[PERF_COPY]++;
#endif
}
#endif

/* Called once per display section. */
static void draw_cb(gui_canvas_t *canvas)
{
    audio_vis_t *v = s_vis;
    if (v == NULL)
    {
        return;
    }
    uint32_t t0 = gui_us_get();
    gui_dispdev_t *dc = gui_get_dc();
#if AUDIO_VIS_PERF_LOG
    if (dc->section_count != 0 && v->perf_last_end_us != 0)
    {
        v->perf_gap_us += t0 - v->perf_last_end_us;
    }
    v->perf_last_end_us = t0;   /* refreshed at the end; covers the early return */
    v->perf_sections++;
#endif
    const float oy = canvas->base.matrix->m[1][2];
    /* Shards reach 2.5 R, past the widget edge, and gui_canvas only clips to the frame
     * buffer. An empty scissor means "no clip" to AGGE, so skip sections outside first. */
    if ((float)dc->section.y2 < oy || (float)dc->section.y1 >= oy + v->h)
    {
        return;
    }
#if AUDIO_VIS_FULL_FRAME
    if (v->frame_img != NULL)
    {
        if (v->frame_stale)
        {
            frame_render(v);
            v->frame_stale = 0;
        }
        frame_copy(v, canvas, dc);
    }
    else
#endif
    {
        /* 1 px margin: anti-aliased edges reach past the geometric bounds */
        const float sy1 = (float)dc->section.y1 - oy - 1.0f, sy2 = (float)dc->section.y2 + 2.0f - oy;
        nvgIntersectScissor(canvas->vg, 0.0f, 0.0f, v->w, v->h);
        draw_layers(v, canvas->vg, dc, canvas->base.matrix, sy1, sy2);
    }
#if AUDIO_VIS_PERF_LOG
    v->perf_last_end_us = gui_us_get();
    v->perf_draw_us += v->perf_last_end_us - t0;
#else
    GUI_UNUSED(t0);
#endif
}

/*============================================================================*
 *                           Public Functions
 *============================================================================*/
void audio_vis_default_params(audio_vis_params_t *p)
{
    static const audio_vis_params_t def =
    {
        .sample_rate = 16000,
        .ring_r = 117.0f,
        .floor_db = -72.0f, .ceil_db = -18.0f, .tilt_db_oct = 3.0f,
        .attack = 0.7f, .release = 0.10f,
        .beat_lo_hz = 40.0f, .beat_hi_hz = 160.0f, .beat_sens = 1.35f, .beat_cool_s = 0.2f,
        .beat_decay = 6.0f,
        .ring_w = 1.6f, .ring_glow_w = 5.0f, .ring_glow_a = 0.22f,
        .ring_colors = {0x8fa6e0, 0xd6d2cc, 0xffc2a0, 0xc7a2e0, 0x9a6ef0, 0xcdd8ee},
        .bar_n = 180, .bar_src = AUDIO_VIS_BAR_PEAKS,
        .pk_lo_hz = 80.0f, .pk_hi_hz = 6000.0f, .pk_env = 6, .pk_thr = 0.06f, .pk_gain = 4.0f,
        .pk_shuffle = true,
        .wave_ms = 40.0f, .wave_gain = 1.0f, .wave_thr = 0.55f,
        .bar_start_deg = 90.0f, .bar_cw = true, .bar_min = 1.5f, .bar_max = 42.0f, .bar_in = 0.6f,
        .bar_gamma = 1.6f, .bar_w = 1.0f, .bar_tint = 0.25f, .bar_a = 0.9f, .bar_color = 0xffffff,
        .tick_on = true, .tick_out = 3.0f, .tick_in = 2.0f, .tick_w = 1.0f, .tick_a = 0.55f,
        .glow_bands = 40, .glow_lo_hz = 40.0f, .glow_hi_hz = 2500.0f,
        .glow_avg_k = 0.04f, .glow_gain = 4.0f, .glow_thr = 0.12f,
        .glow_center_deg = 180.0f, .glow_span_deg = 80.0f, .glow_base = 2.0f, .glow_len = 60.0f,
        .glow_gamma = 2.4f, .glow_atk = 0.85f, .glow_rel = 0.1f, .glow_smooth = 2, .glow_boost = 0.5f,
        .glow_far_a = 0.2f, .glow_a = 0.9f,
        .glow_top = 0xff8a4c, .glow_bot = 0xe36cff, .glow_far = 0xa57cff,
        .tri_max = 80, .tri_rate = 60.0f, .tri_burst = 10, .tri_rmin = 1.12f, .tri_rmax = 2.5f,
        .tri_smin = 4.0f, .tri_smax = 16.0f, .tri_lmin = 0.35f, .tri_lmax = 1.3f,
        .tri_drift = 10.0f, .tri_kick = 90.0f, .tri_jitter = 12.0f, .tri_spin = 2.5f,
        .tri_a = 0.95f, .tri_line = 0.08f,
        .tri_colors = {0xb3a9f2, 0x6464dc, 0xd2d6e2, 0xeab2cc},
        .tri_weights = {4, 3, 3, 1},
    };
    *p = def;
}

void audio_vis_scale_params(audio_vis_params_t *p, float k)
{
    float *px[] =
    {
        &p->ring_r, &p->ring_w, &p->ring_glow_w,
        &p->bar_min, &p->bar_max, &p->bar_w,
        &p->glow_base, &p->glow_len,
        &p->tri_smin, &p->tri_smax, &p->tri_drift, &p->tri_kick, &p->tri_jitter,
    };
    for (size_t i = 0; i < sizeof(px) / sizeof(px[0]); i++)
    {
        *px[i] *= k;
    }
}

audio_vis_t *audio_vis_create(gui_obj_t *parent, const char *name,
                              int16_t x, int16_t y, int16_t w, int16_t h,
                              const audio_vis_params_t *p)
{
    if (s_vis != NULL)
    {
        return NULL;
    }
    audio_vis_t *v = gui_malloc(sizeof(audio_vis_t));
    if (v == NULL)
    {
        return NULL;
    }
    memset(v, 0, sizeof(*v));
    if (p != NULL)
    {
        v->p = *p;
    }
    else
    {
        audio_vis_default_params(&v->p);
    }
    v->p.bar_n = v->p.bar_n > MAX_BARS ? MAX_BARS : (v->p.bar_n < BAR_BUCKETS ? BAR_BUCKETS : v->p.bar_n);
    v->p.glow_bands = v->p.glow_bands > MAX_BANDS ? MAX_BANDS : (v->p.glow_bands < 2 ? 2 : v->p.glow_bands);
    v->cx = (float)w * 0.5f;
    v->cy = (float)h * 0.5f;
    v->w = (float)w;
    v->h = (float)h;
    v->rng = 0x2545F491u;
    v->beat_last = -1.0f;
    build_tables(v);
    if (!ring_bake(v))
    {
        gui_log("[audio_vis] ring bake failed, drawing the ring per frame\n");
    }
#if AUDIO_VIS_FULL_FRAME
    if (!frame_img_alloc(v))
    {
        gui_log("[audio_vis] no memory for the frame image, drawing per section\n");
    }
#endif

    v->canvas = gui_canvas_create(parent, name, NULL, x, y, w, h);
    if (v->canvas == NULL)
    {
        gui_free(v);
        return NULL;
    }
    gui_canvas_set_canvas_cb(v->canvas, draw_cb);
    v->canvas->render = 1;
    s_vis = v;
    gui_obj_create_timer(GUI_BASE(v->canvas), 1, true, frame_timer_cb);
    gui_obj_start_timer(GUI_BASE(v->canvas));
    return v;
}

void audio_vis_destroy(audio_vis_t *vis)
{
    if (vis == NULL)
    {
        return;
    }
    if (vis->ring_draw != NULL)
    {
        gui_free(vis->ring_draw->data);
        gui_free(vis->ring_draw);
    }
    if (vis->frame_draw != NULL)
    {
        gui_free(vis->frame_draw->data);
        gui_free(vis->frame_draw);
    }
    if (s_vis == vis)
    {
        s_vis = NULL;
    }
    gui_free(vis);
}

void audio_vis_set_feed(audio_vis_t *vis, audio_vis_feed_cb_t cb, void *user)
{
    vis->feed = cb;
    vis->feed_user = user;
}

void audio_vis_push_pcm(audio_vis_t *vis, const int16_t *pcm, uint32_t n)
{
    uint32_t w = vis->pcm_w;
    if (n > PCM_RING_N)
    {
        pcm += n - PCM_RING_N;
        n = PCM_RING_N;
    }
    for (uint32_t i = 0; i < n; i++)
    {
        vis->pcm[(w + i) & PCM_RING_MASK] = pcm[i];
    }
    /* publish after the samples are written; the reader only trusts pcm_w */
    vis->pcm_w = w + n;
}
