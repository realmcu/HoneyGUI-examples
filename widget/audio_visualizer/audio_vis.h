/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file audio_vis.h
 * @brief Circular audio visualizer: spectral-peak bars, transient glow and shards
 *        around a colored ring, drawn on one gui_canvas.
 *
 * The visualizer only consumes mono int16 PCM through audio_vis_push_pcm(),
 * so the source can be a decoded clip, an mp3 decoder or a BT stream. Field
 * names follow the keys exported by demo_video/audio_visualizer_prototype.html.
 */
#ifndef __AUDIO_VIS_H__
#define __AUDIO_VIS_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "gui_obj.h"

/** FFT size; 512 at 16 kHz gives a 32 ms window, close to the tuned 2048 @ 48 kHz. */
#define AUDIO_VIS_FFT_N     512

/** Screen size the pixel parameters are tuned for; see audio_vis_scale_params(). */
#define AUDIO_VIS_REF_SIZE  466

/** Bar sources. PEAKS: bands standing above their spectral neighbours, fixed
 *  angle per band. WAVE: latest PCM window wrapped around the ring (old look). */
#define AUDIO_VIS_BAR_PEAKS 0
#define AUDIO_VIS_BAR_WAVE  1

typedef struct audio_vis audio_vis_t;

/** Called at the start of every frame, before analysis; push new PCM from here. */
typedef void (*audio_vis_feed_cb_t)(audio_vis_t *vis, void *user);

typedef struct audio_vis_params
{
    uint32_t sample_rate;           /**< Hz of the PCM passed to audio_vis_push_pcm */
    float ring_r;                   /**< ring radius, px */

    /* Spectrum normalization. Smoothing coefficients are per frame at 60 fps
     * (as tuned in the prototype); they are rescaled to the real frame time. */
    float floor_db;
    float ceil_db;
    float tilt_db_oct;
    float attack;
    float release;

    float beat_lo_hz;
    float beat_hi_hz;
    float beat_sens;                /**< low band energy over running average */
    float beat_cool_s;
    float beat_decay;               /**< beat envelope decay, 1/s */

    float ring_w;
    float ring_glow_w;
    float ring_glow_a;
    uint32_t ring_colors[6];        /**< 0xRRGGBB at 0, 90, 135, 180, 230, 300 deg */

    uint16_t bar_n;
    uint8_t bar_src;                /**< AUDIO_VIS_BAR_PEAKS or AUDIO_VIS_BAR_WAVE */
    float pk_lo_hz;                 /**< peaks: log bands, one per bar */
    float pk_hi_hz;
    uint8_t pk_env;                 /**< peaks: half width of the local mean, bands */
    float pk_thr;                   /**< peaks: level above the local mean before a bar grows */
    float pk_gain;
    bool pk_shuffle;                /**< peaks: shuffle 3-band blocks around the ring */
    float wave_ms;                  /**< wave: PCM window wrapped around the ring */
    float wave_gain;
    float wave_thr;
    float bar_start_deg;
    bool bar_cw;
    float bar_min;
    float bar_max;
    float bar_in;                   /**< inward length as a fraction of outward */
    float bar_gamma;
    float bar_w;
    float bar_tint;                 /**< 0 = bar_color, 1 = ring color */
    float bar_a;
    uint32_t bar_color;
    /* Resting ticks are baked into the ring image. Absolute px, not scaled by
     * audio_vis_scale_params(): scaled down they disappear under the ring. */
    bool tick_on;
    float tick_out;
    float tick_in;
    float tick_w;
    float tick_a;

    uint16_t glow_bands;
    float glow_lo_hz;
    float glow_hi_hz;
    float glow_avg_k;
    float glow_gain;
    float glow_thr;
    float glow_center_deg;
    float glow_span_deg;
    float glow_base;
    float glow_len;
    float glow_gamma;
    float glow_atk;
    float glow_rel;
    uint8_t glow_smooth;
    float glow_boost;
    float glow_far_a;
    float glow_a;
    uint32_t glow_top;
    uint32_t glow_bot;
    uint32_t glow_far;

    uint16_t tri_max;
    float tri_rate;                 /**< spawns per second */
    uint16_t tri_burst;             /**< extra spawns per beat */
    float tri_rmin;                 /**< spawn annulus, multiples of ring_r */
    float tri_rmax;
    float tri_smin;
    float tri_smax;
    float tri_lmin;
    float tri_lmax;
    float tri_drift;
    float tri_kick;
    float tri_jitter;
    float tri_spin;
    float tri_a;
    float tri_line;                 /**< fraction drawn as thin slivers */
    uint32_t tri_colors[4];
    uint8_t tri_weights[4];
} audio_vis_params_t;

/** Fill p with the prototype defaults for an AUDIO_VIS_REF_SIZE square screen. */
void audio_vis_default_params(audio_vis_params_t *p);

/**
 * @brief Multiply every length (px) and speed (px/s) parameter by k.
 *
 * Use k = screen size / AUDIO_VIS_REF_SIZE, so params tuned at 466 (the
 * defaults and the prototype JSON) keep the same look on any square screen.
 */
void audio_vis_scale_params(audio_vis_params_t *p, float k);

/**
 * @brief Create the visualizer canvas. Only one instance is supported.
 *
 * @param p Parameters, copied. NULL uses audio_vis_default_params().
 * @return The visualizer, or NULL if one already exists or allocation failed.
 */
audio_vis_t *audio_vis_create(gui_obj_t *parent, const char *name,
                              int16_t x, int16_t y, int16_t w, int16_t h,
                              const audio_vis_params_t *p);

/**
 * @brief Free the visualizer and its baked images.
 *
 * Call it from the owner after the canvas object has been destroyed; this
 * function never touches the canvas. Required before creating another
 * instance, because only one may exist at a time.
 */
void audio_vis_destroy(audio_vis_t *vis);

void audio_vis_set_feed(audio_vis_t *vis, audio_vis_feed_cb_t cb, void *user);

/**
 * @brief Append mono PCM. Single producer: may run in another task, but only
 *        one task may push. Frames with no new samples are treated as silence.
 */
void audio_vis_push_pcm(audio_vis_t *vis, const int16_t *pcm, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif
