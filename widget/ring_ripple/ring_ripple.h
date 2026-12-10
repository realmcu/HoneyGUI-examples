/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file ring_ripple.h
 * @brief Expanding tinted rings drawn from a pre-baked A4 + RLE frame pack.
 *
 * One ring's whole life is baked offline (demo_video/ring_ripple_bake.js) into a
 * pack of A4 frames; every ring on screen replays the same pack with its own start
 * time and tint, so the shape costs no CPU at run time.
 *
 * Pack layout (little-endian):
 *   header 16 B : "RRA4", u16 version (1), u16 frames, u16 fps, u16 size, u32 reserved
 *   index       : frames x { u32 offset, i16 x, i16 y, u32 bytes }; offset 0 = empty
 *   images      : HoneyGUI A4 images, RLE compressed, 4-byte aligned
 */
#ifndef RING_RIPPLE_H
#define RING_RIPPLE_H

#include <stdint.h>
#include "gui_obj.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RING_RIPPLE_MAX_RINGS   6
#define RING_RIPPLE_MAX_COLORS  4

typedef struct
{
    uint32_t birth;     /* 0xRRGGBB at birth */
    uint32_t main;      /* 0xRRGGBB the ring settles to */
} ring_ripple_color_t;

typedef struct
{
    uint16_t interval_ms;   /* time between births */
    uint8_t ring_max;       /* a birth is skipped while this many rings are alive */
    uint8_t color_n;        /* colors cycle 0..color_n-1 */
    uint16_t color_tau_ms;  /* birth -> main color time constant */
    ring_ripple_color_t colors[RING_RIPPLE_MAX_COLORS];
} ring_ripple_params_t;

typedef struct ring_ripple ring_ripple_t;

/** Defaults matching ring_ripple_prototype.html (teal, blue, gold; 1 s; 3 rings). */
void ring_ripple_default_params(ring_ripple_params_t *p);

/**
 * @brief Create the effect as a size x size canvas at (x, y) under parent.
 * @param pack Frame pack in memory or memory-mapped flash; must outlive the widget.
 *             Its size field must equal size (frames are not scaled).
 * @return NULL if the pack is invalid or memory runs out.
 */
ring_ripple_t *ring_ripple_create(void *parent, const char *name, const void *pack,
                                  int16_t x, int16_t y, int16_t size,
                                  const ring_ripple_params_t *p);

#ifdef __cplusplus
}
#endif

#endif
