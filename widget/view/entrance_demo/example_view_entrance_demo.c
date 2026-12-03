/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/* View entrance demo: one dashboard page, nine motion styles.
 *
 * The layout follows the HoneyDesigner project (test_project/ui/entrance_index.hml):
 * a dark page with a header and a 3x3 grid of style cards. Tapping a card
 * selects that style and replays the entrance of the whole page with it, the
 * selected card is highlighted by a brighter stroke and glow.
 *
 * The card title is the motion style name, the second line describes the
 * motion, exactly like the designer index page.
 */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "guidef.h"
#include "gui_obj.h"
#include "gui_text.h"
#include "gui_rect.h"
#include "gui_circle.h"
#include "gui_api_color.h"
#include "gui_components_init.h"
#include "gui_view.h"
#include "gui_view_instance.h"
#include "gui_view_entrance.h"

#define CURRENT_VIEW_NAME  "entrance_demo"

/*============================================================================*
 *                             Layout and palette
 *============================================================================*/
#define PAGE_W             480
#define HEAD_H             104

#define TILE_W             136
#define TILE_H             100
#define TILE_X0            24
#define TILE_DX            148
#define TILE_Y0            104
#define TILE_DY            112

#define TILE_COUNT         9

#define COLOR_BG           0x07090D
#define COLOR_TEXT         0xF4F8FB
#define COLOR_SUB          0x8B98A4
#define COLOR_HINT         0x74818E
#define COLOR_KICKER       0x62DDB6

static gui_color_t demo_rgb(uint32_t rgb)
{
    return gui_rgb((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
}

static gui_color_t demo_rgba(uint32_t rgb, uint8_t alpha)
{
    return gui_rgba((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, alpha);
}

/* Dark tint of an accent, used as a card background. */
static uint32_t demo_dim(uint32_t rgb, uint8_t percent)
{
    uint32_t r = ((rgb >> 16) & 0xFF) * percent / 100;
    uint32_t g = ((rgb >> 8) & 0xFF) * percent / 100;
    uint32_t b = (rgb & 0xFF) * percent / 100;

    return (r << 16) | (g << 8) | b;
}

/*============================================================================*
 *                             Style table
 *============================================================================*/
typedef struct
{
    const char *name;       /* Short name shown in the card. */
    const char *sub;        /* Short description shown in the card. */
    gui_view_entrance_style_t style;
    uint32_t accent;
} demo_style_t;

static const demo_style_t g_styles[TILE_COUNT] =
{
    {"rise",       "fade up",    GUI_VIEW_ENTRANCE_RISE,        0x53DDB0},
    {"pop",        "scale in",   GUI_VIEW_ENTRANCE_POP,         0x6C9FFF},
    {"spin",       "rotate in",  GUI_VIEW_ENTRANCE_SPIN,        0xE68BB9},
    {"cascade",    "row wave",   GUI_VIEW_ENTRANCE_CASCADE,     0xB478FF},
    {"fromBottom", "slide up",   GUI_VIEW_ENTRANCE_FROM_BOTTOM, 0x4CEA8B},
    {"fromTop",    "slide down", GUI_VIEW_ENTRANCE_FROM_TOP,    0xFF6670},
    {"fromLeft",   "slide in",   GUI_VIEW_ENTRANCE_FROM_LEFT,   0xF8DE62},
    {"fromRight",  "slide in",   GUI_VIEW_ENTRANCE_FROM_RIGHT,  0x8AB4FF},
    {"fromCenter", "burst out",  GUI_VIEW_ENTRANCE_FROM_CENTER, 0x9BE8C8},
};

/*============================================================================*
 *                             State
 *============================================================================*/
static gui_view_entrance_t *g_entrance = NULL;
static gui_rounded_rect_t *g_tiles[TILE_COUNT];
static const char *const g_tile_names[TILE_COUNT] =
{
    "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7", "t8",
};
static gui_text_t *g_hint = NULL;
static char g_hint_text[32];
static uint8_t g_current = 0;

static void demo_switch_in(gui_view_t *view);
static void demo_switch_out(gui_view_t *view);

GUI_VIEW_INSTANCE(CURRENT_VIEW_NAME, true, demo_switch_in, demo_switch_out, false);

/*============================================================================*
 *                             Look and feel
 *============================================================================*/
/* Card background: diagonal gradient from a tint of the accent to near black,
 * 1 px stroke, soft outer glow and a drop shadow, like the designer cards. */
static gui_rounded_rect_t *demo_card_bg(gui_obj_t *parent, int16_t w, int16_t h,
                                        int16_t radius, uint32_t accent)
{
    gui_rounded_rect_t *bg = gui_rect_create(parent, "bg", 0, 0, w, h, radius,
                                             demo_rgb(demo_dim(accent, 22)));

    gui_rect_set_linear_gradient(bg, RECT_GRADIENT_DIAGONAL_TL_BR);
    gui_rect_add_gradient_stop(bg, 0.0f, demo_rgb(demo_dim(accent, 36)));
    gui_rect_add_gradient_stop(bg, 0.5f, demo_rgb(demo_dim(accent, 16)));
    gui_rect_add_gradient_stop(bg, 1.0f, demo_rgb(0x0D1219));

    gui_rect_set_stroke(bg, 1.0f, demo_rgba(accent, 40));
    gui_rect_set_glow(bg, demo_rgba(accent, 18), 14);

    gui_rect_set_shadow(bg);
    gui_rect_set_shadow_color(bg, demo_rgba(0x000000, 130));
    gui_rect_set_shadow_blur(bg, 8);
    gui_rect_set_shadow_direction(bg, GUI_SHADOW_DIR_BOTTOM, 6);

    return bg;
}

/* Accent dot with a soft halo. */
static void demo_dot(gui_obj_t *parent, int16_t x, int16_t y, int radius, uint32_t accent)
{
    gui_circle_t *dot = gui_circle_create(parent, "dot", x, y, radius, demo_rgb(accent));

    gui_circle_set_glow(dot, demo_rgba(accent, 130), 9);
}

/* Highlight the selected card: brighter stroke and a stronger glow. */
static void demo_select(uint8_t idx)
{
    if (idx >= TILE_COUNT)
    {
        return;
    }

    for (uint8_t i = 0; i < TILE_COUNT; i++)
    {
        uint32_t accent = g_styles[i].accent;
        uint8_t on = (i == idx) ? 1 : 0;

        if (g_tiles[i] == NULL)
        {
            continue;
        }
        gui_rect_set_stroke(g_tiles[i], on ? 2.0f : 1.0f,
                            demo_rgba(accent, (uint8_t)(on ? 170 : 40)));
        gui_rect_set_glow(g_tiles[i], demo_rgba(accent, (uint8_t)(on ? 60 : 18)),
                          (uint8_t)(on ? 22 : 14));
    }

    g_current = idx;

    if (g_hint != NULL)
    {
        snprintf(g_hint_text, sizeof(g_hint_text), "style: %s", g_styles[idx].name);
        gui_text_content_set(g_hint, g_hint_text, (uint16_t)strlen(g_hint_text));
    }
}

/*============================================================================*
 *                             Widgets
 *============================================================================*/
/* view entrance replay start*/
static void demo_tile_cb(void *obj, gui_event_t *e)
{
    uint8_t idx = (uint8_t)(uintptr_t)e->user_data;

    GUI_UNUSED(obj);

    if ((idx >= TILE_COUNT) || (g_entrance == NULL))
    {
        return;
    }

    demo_select(idx);
    gui_view_entrance_set_style(g_entrance, g_styles[idx].style);
    gui_view_entrance_restart(g_entrance);
}
/* view entrance replay end*/

/* view entrance unit start*/
static void demo_tile(uint8_t idx, int16_t x, int16_t y)
{
    const demo_style_t *style = &g_styles[idx];
    gui_obj_t *tile;
    gui_text_t *text;

    tile = gui_view_entrance_group_create(g_entrance, g_tile_names[idx], x, y, TILE_W, TILE_H);
    if (tile == NULL)
    {
        return;
    }

    g_tiles[idx] = demo_card_bg(tile, TILE_W, TILE_H, 20, style->accent);
    demo_dot(tile, 14, 14, 9, style->accent);

    text = gui_text_create(tile, "title", 12, 42, TILE_W - 24, 28);
    gui_text_set(text, (void *)style->name, FONT_SRC_MEMADDR, demo_rgb(COLOR_TEXT),
                 (uint16_t)strlen(style->name), 16);

    text = gui_text_create(tile, "sub", 12, 72, TILE_W - 24, 22);
    gui_text_set(text, (void *)style->sub, FONT_SRC_MEMADDR, demo_rgb(COLOR_SUB),
                 (uint16_t)strlen(style->sub), 11);

    gui_obj_add_event_cb(tile, (gui_event_cb_t)demo_tile_cb, GUI_EVENT_TOUCH_CLICKED,
                         (void *)(uintptr_t)idx);
}
/* view entrance unit end*/

/*============================================================================*
 *                             Page
 *============================================================================*/
static void demo_switch_out(gui_view_t *view)
{
    GUI_UNUSED(view);
    g_entrance = NULL;  /* released with the view */
}

/* view entrance page start*/
static void demo_switch_in(gui_view_t *view)
{
    gui_obj_t * head_group;
    gui_text_t *text;

    gui_view_set_animate_step(view, 20);
    gui_view_set_bg_color(view, demo_rgb(COLOR_BG));

    memset(g_tiles, 0, sizeof(g_tiles));
    g_hint = NULL;

    /* One group per unit: the header plus one per card. Each group is placed
     * and sized by the entrance API and moves on its own. */
    g_entrance = gui_view_entrance_create(view, "entrance", g_styles[g_current].style);
    if (g_entrance == NULL)
    {
        return;
    }

    head_group = gui_view_entrance_group_create(g_entrance, "head", 0, 0, PAGE_W, HEAD_H);
    if (head_group == NULL)
    {
        return;
    }
    // gui_view_entrance_group_set_style(head_group, GUI_VIEW_ENTRANCE_FROM_TOP);

    text = gui_text_create(head_group, "kicker", 24, 12, 320, 22);
    gui_text_set(text, "HONEYGUI/MOTION-LAB", FONT_SRC_MEMADDR,
                 demo_rgb(COLOR_KICKER), 19, 12);

    text = gui_text_create(head_group, "title", 24, 32, 380, 42);
    gui_text_set(text, "Entrance-Lab", FONT_SRC_MEMADDR, demo_rgb(COLOR_TEXT), 12, 26);

    g_hint = gui_text_create(head_group, "hint", 24, 74, 430, 22);
    gui_text_set(g_hint, "", FONT_SRC_MEMADDR, demo_rgb(COLOR_HINT), 0, 12);

    /* 3 x 3 grid, filled left to right, top to bottom. */
    for (uint8_t i = 0; i < TILE_COUNT; i++)
    {
        int16_t x = (int16_t)(TILE_X0 + (i % 3) * TILE_DX);
        int16_t y = (int16_t)(TILE_Y0 + (i / 3) * TILE_DY);

        demo_tile(i, x, y);
    }

    demo_select(g_current);
}
/* view entrance page end*/

/*============================================================================*
 *                             Entry point
 *============================================================================*/
static int demo_app_init(void)
{
    gui_view_create(gui_obj_get_root(), CURRENT_VIEW_NAME, 0, 0, 0, 0);
    return 0;
}

GUI_INIT_APP_EXPORT(demo_app_init);
