/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file example_scribble.c
 * @brief Apple Watch style Scribble input demo.
 *
 * Layout: Cancel / Send on top, the dot-matrix pad in the middle, and
 * SPACE / delete at the bottom. Recognition is not wired in yet: on commit
 * each input is shown as a small stroke thumbnail in the preview strip, so
 * the recorded point data can be checked visually.
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include <stdlib.h>
#include <string.h>
#include "gui_server.h"
#include "gui_components_init.h"
#include "gui_api.h"
#include "gui_fb.h"
#include "gui_obj.h"
#include "gui_win.h"
#include "gui_text.h"
#include "gui_rect.h"
#include "gui_vfs.h"
#include "gui_scribble.h"

/*============================================================================*
 *                           Constants
 *============================================================================*/
#define SCREEN_W            410
#define SCREEN_H            502

#define BAR_H               56
#define PREVIEW_H           64
#define PAD_Y               (BAR_H + PREVIEW_H)
#define PAD_H               (SCREEN_H - PAD_Y - BAR_H)
#define DOT_PITCH           12

#define THUMB_SIZE          56
#define THUMB_GAP           6
#define THUMB_MAX           6
#define THUMB_DOT           3

#define FONT_PATH           "/pc/example/assets/font/NotoSans_Regular_vector.bin"
#define FONT_SIZE           24

/*============================================================================*
 *                            Variables
 *============================================================================*/
static gui_scribble_t *s_pad;
static gui_win_t *s_preview;
static gui_obj_t *s_thumbs[THUMB_MAX];
static uint8_t s_thumb_count;
static void *s_font;

/*============================================================================*
 *                           Private Functions
 *============================================================================*/

static void *load_file(const char *path)
{
    gui_vfs_stat_t stat;
    if (gui_vfs_stat(path, &stat) != 0 || stat.type != GUI_VFS_TYPE_FILE || stat.size == 0)
    {
        gui_log("scribble: missing %s\n", path);
        return NULL;
    }

    gui_vfs_file_t *file = gui_vfs_open(path, GUI_VFS_READ);
    if (file == NULL)
    {
        return NULL;
    }

    uint8_t *data = gui_malloc(stat.size);
    GUI_ASSERT(data != NULL);
    size_t total = 0;
    while (total < stat.size)
    {
        int n = gui_vfs_read(file, data + total, stat.size - total);
        if (n <= 0)
        {
            gui_free(data);
            gui_vfs_close(file);
            return NULL;
        }
        total += (size_t)n;
    }
    gui_vfs_close(file);
    return data;
}

static void add_label(void *parent, const char *name, const char *str, int16_t x, int16_t y,
                      int16_t w, int16_t h, gui_color_t color)
{
    if (s_font == NULL)
    {
        return;
    }
    gui_text_t *text = gui_text_create(parent, name, x, y, w, h);
    gui_text_set(text, (void *)str, GUI_FONT_SRC_TTF, color, strlen(str), FONT_SIZE);
    gui_text_type_set(text, s_font, FONT_SRC_MEMADDR);
    gui_text_mode_set(text, MID_CENTER);
}

static void add_button(void *parent, const char *name, const char *label, int16_t x, int16_t y,
                       int16_t w, int16_t h, gui_color_t fill, gui_color_t ink,
                       gui_event_cb_t cb)
{
    gui_rounded_rect_t *btn = gui_rect_create(parent, name, x, y, w, h, h / 2, fill);
    gui_rect_on_click(btn, (void *)cb, NULL);
    add_label(btn, "label", label, 0, 0, w, h, ink);
}

static void thumbs_clear(void)
{
    for (uint8_t i = 0; i < s_thumb_count; i++)
    {
        gui_obj_tree_free(s_thumbs[i]);
        s_thumbs[i] = NULL;
    }
    s_thumb_count = 0;
    gui_fb_change();
}

/* Draw the committed points scaled into a square tile, one small rect per point. */
static void thumbs_add(const gui_scribble_point_t *pts, uint16_t count)
{
    if (count == 0)
    {
        return;
    }
    if (s_thumb_count == THUMB_MAX)
    {
        thumbs_clear();
    }

    int16_t x1 = pts[0].x, y1 = pts[0].y;
    int16_t x2 = x1, y2 = y1;
    for (uint16_t i = 1; i < count; i++)
    {
        x1 = _UI_MIN(x1, pts[i].x);
        x2 = _UI_MAX(x2, pts[i].x);
        y1 = _UI_MIN(y1, pts[i].y);
        y2 = _UI_MAX(y2, pts[i].y);
    }
    int32_t span = _UI_MAX(_UI_MAX(x2 - x1, y2 - y1), 1);
    int32_t inner = THUMB_SIZE - 8 - THUMB_DOT;
    int32_t off_x = (inner - (x2 - x1) * inner / span) / 2;
    int32_t off_y = (inner - (y2 - y1) * inner / span) / 2;

    int16_t tx = (int16_t)(THUMB_GAP + s_thumb_count * (THUMB_SIZE + THUMB_GAP));
    int16_t ty = (PREVIEW_H - THUMB_SIZE) / 2;
    gui_rounded_rect_t *tile = gui_rect_create(s_preview, "thumb", tx, ty, THUMB_SIZE, THUMB_SIZE,
                                               8, gui_rgb(28, 28, 30));
    gui_color_t ink = gui_rgb(10, 132, 255);
    /* Subsample long inputs; every point gets its own widget here. */
    uint16_t step = (uint16_t)(count / 64 + 1);
    for (uint16_t i = 0; i < count; i += step)
    {
        int32_t px = 4 + off_x + (pts[i].x - x1) * inner / span;
        int32_t py = 4 + off_y + (pts[i].y - y1) * inner / span;
        gui_rect_create(tile, "p", (int)px, (int)py, THUMB_DOT, THUMB_DOT, 1, ink);
    }
    s_thumbs[s_thumb_count++] = GUI_BASE(tile);
    gui_fb_change();
}

static void on_commit(gui_scribble_t *pad, void *user_data)
{
    GUI_UNUSED(user_data);
    uint16_t count = 0;
    const gui_scribble_point_t *pts = gui_scribble_get_points(pad, &count);
    gui_log("scribble: commit %u strokes, %u points\n",
            (unsigned)gui_scribble_get_stroke_count(pad), (unsigned)count);
    thumbs_add(pts, count);
}

static void on_cancel(void *obj, gui_event_t *e)
{
    GUI_UNUSED(obj);
    GUI_UNUSED(e);
    gui_scribble_clear(s_pad);
    thumbs_clear();
}

static void on_send(void *obj, gui_event_t *e)
{
    GUI_UNUSED(obj);
    GUI_UNUSED(e);
    gui_log("scribble: send %u items\n", (unsigned)s_thumb_count);
    gui_scribble_clear(s_pad);
    thumbs_clear();
}

static void on_space(void *obj, gui_event_t *e)
{
    GUI_UNUSED(obj);
    GUI_UNUSED(e);
    gui_log("scribble: space\n");
}

static void on_delete(void *obj, gui_event_t *e)
{
    GUI_UNUSED(obj);
    GUI_UNUSED(e);
    if (gui_scribble_get_state(s_pad) != GUI_SCRIBBLE_IDLE)
    {
        gui_scribble_clear(s_pad);
        return;
    }
    if (s_thumb_count > 0)
    {
        s_thumb_count--;
        gui_obj_tree_free(s_thumbs[s_thumb_count]);
        s_thumbs[s_thumb_count] = NULL;
        gui_fb_change();
    }
}

static int scribble_demo_init(void)
{
    gui_obj_t *root = gui_obj_get_root();
    gui_color_t white = APP_COLOR_WHITE;
    gui_color_t gray = gui_rgb(44, 44, 46);

    s_font = load_file(FONT_PATH);

    gui_win_t *win = gui_win_create(root, "scribble_win", 0, 0, SCREEN_W, SCREEN_H);
    gui_set_bg_color(APP_COLOR_BLACK);

    /* The pad sits below the bars so button touches never start a stroke. */
    s_pad = gui_scribble_create(win, "pad", 0, PAD_Y, SCREEN_W, PAD_H, DOT_PITCH);
    gui_scribble_set_commit(s_pad, 1000, 350, on_commit, NULL);

    s_preview = gui_win_create(win, "preview", 0, BAR_H, SCREEN_W, PREVIEW_H);

    add_button(win, "cancel", "Cancel", 12, 8, 120, 40, gray, white, on_cancel);
    add_button(win, "send", "Send", SCREEN_W - 132, 8, 120, 40, gui_rgb(10, 132, 255), white,
               on_send);
    add_button(win, "space", "SPACE", 12, SCREEN_H - BAR_H + 8, 250, 40, gray, white, on_space);
    add_button(win, "delete", "DEL", SCREEN_W - 132, SCREEN_H - BAR_H + 8, 120, 40, gray, white,
               on_delete);

    gui_set_keep_active_time(0xFFFFFFFF);
    return 0;
}

GUI_INIT_APP_EXPORT(scribble_demo_init);
