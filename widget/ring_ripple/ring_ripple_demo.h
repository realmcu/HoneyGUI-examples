/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file ring_ripple_demo.h
 * @brief Demo helper that locates the frame pack and creates the widget.
 *
 * Kept apart from the app entry so an app can build this file and place the
 * effect itself instead of running the demo as-is.
 */
#ifndef RING_RIPPLE_DEMO_H
#define RING_RIPPLE_DEMO_H

#include "ring_ripple.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create the effect centered on the screen at RING_RIPPLE_DEMO_SIZE.
 *
 * The frame pack comes from the demo's root_image: on the simulator it is read
 * from disk once and kept cached, on a board RING_RIPPLE_A4_BIN is a flash
 * address.
 *
 * @return NULL if the pack could not be loaded or create failed.
 */
ring_ripple_t *ring_ripple_demo_create(void *parent);

#ifdef __cplusplus
}
#endif

#endif /* RING_RIPPLE_DEMO_H */
