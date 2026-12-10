/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file ring_ripple_demo.c
 * @brief Frame pack lookup and the demo's create helper.
 *
 * Resources follow the HoneyGUI ROMFS layout (see root_image/mkromfs_0x704D1400.bat):
 * on the simulator the image is read from disk into resource_root, on the board it
 * is flashed at 0x704D1400 and RING_RIPPLE_A4_BIN is a flash address.
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include <stdlib.h>
#include "guidef.h"
#include "gui_api.h"
#include "gui_obj.h"
#include "gui_vfs.h"
#include "ring_ripple_demo.h"
#include "root_image/ui_resource.h"

/*============================================================================*
 *                           Constants
 *============================================================================*/
/* Effect size in px; the pack is baked for this size. Centered on larger screens. */
#ifndef RING_RIPPLE_DEMO_SIZE
#define RING_RIPPLE_DEMO_SIZE 360
#endif

/*============================================================================*
 *                            Variables
 *============================================================================*/
#ifdef _HONEYGUI_SIMULATOR_
unsigned char *resource_root = NULL;
#endif

/*============================================================================*
 *                           Private Functions
 *============================================================================*/
#ifdef _HONEYGUI_SIMULATOR_
static unsigned char *load_resource_file(const char *path)
{
    gui_vfs_stat_t stat;
    if (gui_vfs_stat(path, &stat) != 0 || stat.type != GUI_VFS_TYPE_FILE || stat.size == 0)
    {
        gui_log("Failed to get simulator resource: %s\n", path);
        return NULL;
    }
    gui_vfs_file_t *file = gui_vfs_open(path, GUI_VFS_READ);
    if (file == NULL)
    {
        gui_log("Failed to open simulator resource: %s\n", path);
        return NULL;
    }
    unsigned char *data = (unsigned char *)malloc(stat.size);
    if (data == NULL)
    {
        gui_vfs_close(file);
        return NULL;
    }
    size_t total = 0;
    while (total < stat.size)
    {
        int n = gui_vfs_read(file, data + total, stat.size - total);
        if (n <= 0)
        {
            gui_log("Failed to read simulator resource: %s\n", path);
            free(data);
            gui_vfs_close(file);
            return NULL;
        }
        total += (size_t)n;
    }
    gui_vfs_close(file);
    return data;
}
#endif

/*============================================================================*
 *                           Public Functions
 *============================================================================*/
ring_ripple_t *ring_ripple_demo_create(void *parent)
{
#ifdef _HONEYGUI_SIMULATOR_
    /* Cached: the helper may be called every time the effect is shown again. */
    if (resource_root == NULL)
    {
        resource_root = load_resource_file(
                            "/pc/example/widget/ring_ripple/root_image/root_0x704D1400.bin");
        if (resource_root == NULL)
        {
            return NULL;
        }
    }
#endif
    int16_t sw = (int16_t)gui_get_screen_width(), sh = (int16_t)gui_get_screen_height();
    int16_t size = RING_RIPPLE_DEMO_SIZE;

    ring_ripple_params_t p;
    ring_ripple_default_params(&p);
    ring_ripple_t *r = ring_ripple_create(parent, "ring_ripple", RING_RIPPLE_A4_BIN,
                                          (int16_t)((sw - size) / 2), (int16_t)((sh - size) / 2), size, &p);
    GUI_ASSERT(r != NULL);
    return r;
}
