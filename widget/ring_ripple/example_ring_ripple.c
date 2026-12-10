/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file example_ring_ripple.c
 * @brief App entry for the ring ripple demo.
 *
 * The frame pack lookup and the create helper are in ring_ripple_demo.c. An app
 * that places the effect itself can build that file and call
 * ring_ripple_create() with its own parameters instead of using this entry.
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include "gui_obj.h"
#include "gui_components_init.h"
#include "ring_ripple_demo.h"

/*============================================================================*
 *                           Private Functions
 *============================================================================*/
static int app_init(void)
{
    return ring_ripple_demo_create(gui_obj_get_root()) != NULL ? 0 : -1;
}

GUI_INIT_APP_EXPORT(app_init);
