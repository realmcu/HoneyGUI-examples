/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file audio_vis_demo.h
 * @brief Demo helper that feeds the visualizer from the built-in clip.
 *
 * Kept apart from the app entry so an app can build this file and drive the
 * visualizer itself instead of running the demo as-is.
 */
#ifndef AUDIO_VIS_DEMO_H
#define AUDIO_VIS_DEMO_H

#include "audio_vis.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create the visualizer under parent, centered and clipped to
 *        AUDIO_VIS_DEMO_SIZE, and feed it the built-in IMA ADPCM clip.
 *
 * Nothing is played. The feed restarts the clip on every call.
 *
 * @return NULL if the visualizer could not be created.
 */
audio_vis_t *audio_vis_demo_create(void *parent);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_VIS_DEMO_H */
