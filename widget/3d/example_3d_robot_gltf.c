/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/* 3d robot demo start
 *
 * The stock robot.gltf already ships with a big dark panel on its torso
 * (material 3, M_Pantalla2, 16 triangles). robot_face_gltf/ carries the same
 * model with that panel re-unwrapped to 0..1 and textured, so it can be used
 * as a real LCD: the "Hi Realtek" face is drawn into it and swapped per frame
 * with l3_set_material_texture().
 *
 * Only 16 triangles are re-rasterised per frame, and the texture swap costs a
 * pointer store - no extra geometry, no morph targets (Lite3D has none).
 */
#include "guidef.h"
#include "gui_img.h"
#include "gui_obj.h"
#include "string.h"
#include "stdio.h"
#include "stdlib.h"
#include "stdint.h"
#include "gui_server.h"
#include "gui_components_init.h"
#include "gui_fb.h"

#include "gui_lite3d.h"
#include "tp_algo.h"
#include "robot_gltf/gltf_desc_robot_face.txt"
#include "robot_gltf/faces/idle.txt"
#include "robot_gltf/faces/hi.txt"
#include "robot_gltf/faces/a.txt"
#include "robot_gltf/faces/i.txt"
#include "robot_gltf/faces/u.txt"
#include "robot_gltf/faces/e.txt"
#include "robot_gltf/faces/o.txt"
#include "robot_gltf/faces/blink.txt"

/* materials order in the descriptor: 0 M_Rueda, 1 M_Metal1, 2 M_Pantalla1,
 * 3 M_Pantalla2 (the big chest screen) */
#define SCREEN_MATERIAL_INDEX   3

static float rot_angle = 0.0f;
static l3_model_base_t *robot_3d = NULL;

enum
{
    ROBOT_FACE_IDLE,
    ROBOT_FACE_HI,
    ROBOT_FACE_A,
    ROBOT_FACE_I,
    ROBOT_FACE_U,
    ROBOT_FACE_E,
    ROBOT_FACE_O,
    ROBOT_FACE_BLINK,
    ROBOT_FACE_COUNT
};

static const unsigned char *const robot_face_frames[ROBOT_FACE_COUNT] =
{
    [ROBOT_FACE_IDLE] = _acface_idle,
    [ROBOT_FACE_HI] = _acface_hi,
    [ROBOT_FACE_A] = _acface_a,
    [ROBOT_FACE_I] = _acface_i,
    [ROBOT_FACE_U] = _acface_u,
    [ROBOT_FACE_E] = _acface_e,
    [ROBOT_FACE_O] = _acface_o,
    [ROBOT_FACE_BLINK] = _acface_blink,
};

/* One cue = "show this face for `ticks` timer periods" (timer runs at 20 ms). */
typedef struct
{
    uint8_t face;
    uint16_t ticks;
} face_cue_t;

/* A wake-up beat:  idle -> "Hi Realtek" banner -> mouth flaps -> idle/blink */
static const face_cue_t talk_script[] =
{
    {ROBOT_FACE_IDLE,  60},   /*  1.2 s  standby                   */
    {ROBOT_FACE_HI,    42},   /*  0.84 s "Hi Realtek" banner       */
    {ROBOT_FACE_A,      7},
    {ROBOT_FACE_I,      6},
    {ROBOT_FACE_A,      8},
    {ROBOT_FACE_U,      6},
    {ROBOT_FACE_E,      7},
    {ROBOT_FACE_O,      8},
    {ROBOT_FACE_A,      6},
    {ROBOT_FACE_I,      7},
    {ROBOT_FACE_E,      6},
    {ROBOT_FACE_U,      6},
    {ROBOT_FACE_A,      9},
    {ROBOT_FACE_I,      6},
    {ROBOT_FACE_O,      7},
    {ROBOT_FACE_E,      6},
    {ROBOT_FACE_IDLE,  25},   /*  0.5 s  mouth closed              */
    {ROBOT_FACE_BLINK,  3},
    {ROBOT_FACE_IDLE,  90},   /*  1.8 s  before the loop restarts  */
};

#define SCRIPT_LEN  (sizeof(talk_script) / sizeof(talk_script[0]))

static uint16_t cue_index = 0;
static uint16_t cue_tick  = 0;

static void show_face(uint8_t face)
{
    if (robot_3d == NULL || face >= ROBOT_FACE_COUNT)
    {
        return;
    }
    l3_set_material_texture(robot_3d, SCREEN_MATERIAL_INDEX,
                            (void *)(uintptr_t)robot_face_frames[face]);
}

static void update_robot_animation(void *param)
{
    (void)param;

    touch_info_t *tp = tp_get_info();

    if (tp->pressed || tp->pressing)
    {
        rot_angle += tp->deltaX / 5.0f;
    }

    if (robot_3d == NULL)
    {
        return;
    }

    /* advance the wake-up / talking script */
    if (++cue_tick >= talk_script[cue_index].ticks)
    {
        cue_tick = 0;
        cue_index = (uint16_t)((cue_index + 1) % SCRIPT_LEN);
        show_face(talk_script[cue_index].face);
    }
}

static void robot_global_cb(l3_model_base_t *this)
{
    l3_camera_UVN_initialize(&this->camera, l3_4d_point(0, 0, 0), l3_4d_point(0, 0, 1), 1,
                             32767,
                             90, this->viewPortWidth, this->viewPortHeight);

    l3_world_initialize(&this->world, 0, 5, 8, 0, rot_angle, 0, 5);
}


static int app_init(void)
{
    gui_dispdev_t *dc = gui_get_dc();
    gui_set_bg_color(gui_color_css("#000000"));

    robot_3d = l3_create_model((void *)_acgltf_desc_robot_face, L3_DRAW_FRONT_AND_SORT, 0,
                               0,
                               dc->screen_width,
                               dc->screen_height);
    if (robot_3d == NULL)
    {
        return -1;
    }

    l3_set_global_transform(robot_3d, (l3_global_transform_cb)robot_global_cb);

    gui_lite3d_t *lite3d_robot = gui_lite3d_create(gui_obj_get_root(), "lite3d-widget",
                                                   robot_3d, 0, 0, 0, 0);

    /* the descriptor already carries ROBOT_FACE_IDLE as the material texture,
     * this only makes the state explicit */
    show_face(talk_script[0].face);

    gui_obj_create_timer(GUI_BASE(lite3d_robot), 20, true, update_robot_animation);


    return 0;

}

GUI_INIT_APP_EXPORT(app_init);

/* 3d robot demo end*/
