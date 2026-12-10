/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file example_audio_visualizer.c
 * @brief App entry for the audio visualizer demo.
 *
 * The visualizer itself and its clip feed are in audio_vis_demo.c. An app that
 * does not want the demo's built-in clip can build that file and drive
 * audio_vis_* directly instead of using this entry.
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include "gui_obj.h"
#include "gui_components_init.h"
#include "audio_vis_demo.h"

/*============================================================================*
 *                           Private Functions
 *============================================================================*/
static int app_init(void)
{
    return audio_vis_demo_create(gui_obj_get_root()) != NULL ? 0 : -1;
}

GUI_INIT_APP_EXPORT(app_init);
