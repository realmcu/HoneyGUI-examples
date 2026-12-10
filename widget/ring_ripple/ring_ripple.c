/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file ring_ripple.c
 * @brief Expanding tinted rings drawn from a pre-baked A4 + RLE frame pack.
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include <math.h>
#include <string.h>
#include "guidef.h"
#include "gui_api.h"
#include "gui_obj.h"
#include "gui_fb.h"
#include "draw_img.h"
#include "acc_api.h"
#include "ring_ripple.h"

/*============================================================================*
 *                           Constants
 *============================================================================*/
/* 1: decode each frame into RAM once per frame (acc->idu->load) and blit raw A4.
 * 0: hand the compressed image to the blit; the PPE path IDU-decodes only the rows
 * of the current section. The software blit has no A4 RLE reader, so the simulator
 * must use 1. */
#ifndef RING_RIPPLE_PREDECODE
#ifdef _HONEYGUI_SIMULATOR_
#define RING_RIPPLE_PREDECODE 1
#else
#define RING_RIPPLE_PREDECODE 0
#endif
#endif

/* Every PERF_LOG_FRAMES frames: "[ring_ripple] <fps> fps, per frame: analyze <us> us,
 * draw <us> us, shards <rings drawn x 10>", the line shape tools/fxperf parses. */
#ifndef RING_RIPPLE_PERF_LOG
#ifdef _HONEYGUI_SIMULATOR_
#define RING_RIPPLE_PERF_LOG 0
#else
#define RING_RIPPLE_PERF_LOG 1
#endif
#endif
#define PERF_LOG_FRAMES 90u

#define PACK_MAGIC      0x34415252u     /* "RRA4" */
#define PACK_HEAD_SIZE  16u
#define PACK_ENTRY_SIZE 12u

/*============================================================================*
 *                           Types
 *============================================================================*/
typedef struct
{
    uint16_t frame;         /* index into the pack */
    uint8_t color;          /* palette slot */
    uint32_t tint;          /* 0xFFRRGGBB for this frame */
} ring_draw_t;

typedef struct
{
    int frame;              /* -1 = unused */
    void *data;             /* decoded image (PREDECODE) or pointer into the pack */
} frame_slot_t;

struct ring_ripple
{
    gui_obj_t base;
    const uint8_t *pack;
    uint16_t frames;
    uint16_t fps;
    uint16_t size;
    ring_ripple_params_t p;

    uint32_t start_ms;
    uint32_t next_birth;        /* index of the next scheduled birth slot */
    uint32_t birth_ms[RING_RIPPLE_MAX_RINGS];
    uint8_t birth_color[RING_RIPPLE_MAX_RINGS];
    uint8_t alive;              /* rings in birth_ms[], oldest first */
    uint8_t color_next;

    ring_draw_t draw[RING_RIPPLE_MAX_RINGS];
    uint8_t draw_n;
    frame_slot_t slot[RING_RIPPLE_MAX_RINGS];
    draw_img_t img;
#if RING_RIPPLE_PERF_LOG
    uint32_t perf_frames;
    uint32_t perf_start_ms;
    uint32_t perf_prepare_us;
    uint32_t perf_draw_us;
    uint32_t perf_rings;
#endif
};

/*============================================================================*
 *                           Private Functions
 *============================================================================*/
static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static const uint8_t *pack_entry(const ring_ripple_t *r, uint16_t frame)
{
    return r->pack + PACK_HEAD_SIZE + (uint32_t)frame * PACK_ENTRY_SIZE;
}

static uint32_t mix_color(const ring_ripple_color_t *c, float m)
{
    uint32_t out = 0xFF000000u;
    for (int s = 0; s < 24; s += 8)
    {
        float a = (float)((c->birth >> s) & 0xFFu), b = (float)((c->main >> s) & 0xFFu);
        out |= (uint32_t)(a + (b - a) * m + 0.5f) << s;
    }
    return out;
}

/* Advance the birth schedule to now and rebuild the draw list, oldest ring first. */
static void update_rings(ring_ripple_t *r, uint32_t now)
{
    const uint32_t life_ms = (uint32_t)r->frames * 1000u / r->fps;
    const uint32_t t = now - r->start_ms;

    while (r->next_birth * r->p.interval_ms <= t)
    {
        uint32_t b = r->next_birth * r->p.interval_ms;
        while (r->alive > 0 && b - r->birth_ms[0] >= life_ms)
        {
            memmove(r->birth_ms, r->birth_ms + 1, (r->alive - 1u) * sizeof(r->birth_ms[0]));
            memmove(r->birth_color, r->birth_color + 1, r->alive - 1u);
            r->alive--;
        }
        if (r->alive < r->p.ring_max)
        {
            r->birth_ms[r->alive] = b;
            r->birth_color[r->alive] = r->color_next;
            r->alive++;
            r->color_next = (uint8_t)((r->color_next + 1u) % r->p.color_n);
        }
        r->next_birth++;
    }

    r->draw_n = 0;
    for (uint8_t i = 0; i < r->alive; i++)
    {
        uint32_t age = t - r->birth_ms[i];
        uint32_t f = (age * r->fps + 500u) / 1000u;
        if (f >= r->frames || rd32(pack_entry(r, (uint16_t)f)) == 0)
        {
            continue;
        }
        float m = 1.0f - expf(-(float)age / (float)r->p.color_tau_ms);
        ring_draw_t *d = &r->draw[r->draw_n++];
        d->frame = (uint16_t)f;
        d->color = r->birth_color[i];
        d->tint = mix_color(&r->p.colors[d->color], m);
    }
}

static void slot_release(frame_slot_t *s)
{
#if RING_RIPPLE_PREDECODE
    struct acc_engine *acc = gui_get_acc();
    if (s->data != NULL && acc != NULL && acc->idu != NULL && acc->idu->release != NULL)
    {
        acc->idu->release(s->data);
    }
#endif
    s->frame = -1;
    s->data = NULL;
}

/* Image data for a frame; PREDECODE keeps one decoded copy per frame drawn. */
static void *frame_data(ring_ripple_t *r, uint16_t frame)
{
    void *src = (void *)(r->pack + rd32(pack_entry(r, frame)));
#if RING_RIPPLE_PREDECODE
    frame_slot_t *free_slot = NULL;
    for (int i = 0; i < RING_RIPPLE_MAX_RINGS; i++)
    {
        if (r->slot[i].frame == frame)
        {
            return r->slot[i].data;
        }
        if (r->slot[i].frame < 0 && free_slot == NULL)
        {
            free_slot = &r->slot[i];
        }
    }
    struct acc_engine *acc = gui_get_acc();
    if (free_slot == NULL || acc == NULL || acc->idu == NULL || acc->idu->load == NULL)
    {
        return NULL;
    }
    free_slot->data = acc->idu->load(src);
    free_slot->frame = free_slot->data != NULL ? frame : -1;
    return free_slot->data;
#else
    return src;
#endif
}

/* Drop decoded frames that this frame's draw list no longer uses. */
static void slots_trim(ring_ripple_t *r)
{
    for (int i = 0; i < RING_RIPPLE_MAX_RINGS; i++)
    {
        bool used = false;
        for (uint8_t k = 0; k < r->draw_n; k++)
        {
            used |= r->slot[i].frame == r->draw[k].frame;
        }
        if (r->slot[i].frame >= 0 && !used)
        {
            slot_release(&r->slot[i]);
        }
    }
}

#if RING_RIPPLE_PERF_LOG
/* Called once per frame from prepare: closes the previous frame's draw time. */
static void perf_frame(ring_ripple_t *r, uint32_t now, uint32_t prepare_us)
{
    r->perf_prepare_us += prepare_us;
    r->perf_rings += r->draw_n;
    if (r->perf_frames == 0)
    {
        r->perf_start_ms = now;
    }
    if (++r->perf_frames >= PERF_LOG_FRAMES)
    {
        uint32_t span = now - r->perf_start_ms;
        gui_log("[ring_ripple] %u fps, per frame: analyze %u us, draw %u us, shards %u\n",
                (unsigned)(span ? (r->perf_frames - 1u) * 1000u / span : 0u),
                (unsigned)(r->perf_prepare_us / r->perf_frames),
                (unsigned)(r->perf_draw_us / r->perf_frames),
                (unsigned)(r->perf_rings * 10u / r->perf_frames));
        r->perf_frames = 0;
        r->perf_prepare_us = 0;
        r->perf_draw_us = 0;
        r->perf_rings = 0;
    }
}
#endif

static void ring_ripple_prepare(ring_ripple_t *r)
{
#if RING_RIPPLE_PERF_LOG
    uint32_t t0 = gui_us_get();
#endif
#ifdef RING_RIPPLE_FIXED_MS
    /* test builds only: freeze the effect clock for screenshot comparisons */
    update_rings(r, r->start_ms + (uint32_t)(RING_RIPPLE_FIXED_MS));
#else
    update_rings(r, gui_ms_get());
#endif
    slots_trim(r);
    for (uint8_t k = 0; k < r->draw_n; k++)
    {
        (void)frame_data(r, r->draw[k].frame);
    }
    gui_fb_change();
#if RING_RIPPLE_PERF_LOG
    perf_frame(r, gui_ms_get(), gui_us_get() - t0);
#endif
}

static void ring_ripple_draw(ring_ripple_t *r)
{
    gui_dispdev_t *dc = gui_get_dc();
    const gui_obj_t *o = &r->base;
    draw_img_t *img = &r->img;
#if RING_RIPPLE_PERF_LOG
    uint32_t t0 = gui_us_get();
#endif

    for (uint8_t k = 0; k < r->draw_n; k++)
    {
        const ring_draw_t *d = &r->draw[k];
        const uint8_t *e = pack_entry(r, d->frame);
        void *data = frame_data(r, d->frame);
        if (data == NULL)
        {
            continue;
        }
        const gui_rgb_data_head_t *head = (const gui_rgb_data_head_t *)data;
        float fx = (float)(int16_t)rd16(e + 4), fy = (float)(int16_t)rd16(e + 6);
        if ((float)dc->section.y2 < o->matrix->m[1][2] + fy ||
            (float)dc->section.y1 > o->matrix->m[1][2] + fy + (float)head->h)
        {
            continue;
        }
        memset(img, 0, sizeof(*img));
        img->data = data;
        img->blend_mode = IMG_2D_SW_FIX_A8_FG;
        img->fg_color_set = d->tint;
        img->opacity_value = 0xFF;
        memcpy(&img->matrix, o->matrix, sizeof(img->matrix));
        matrix_translate(fx, fy, &img->matrix);
        memcpy(&img->inverse, &img->matrix, sizeof(img->inverse));
        matrix_inverse(&img->inverse);
        draw_img_load_scale(img, IMG_SRC_MEMADDR);
        draw_img_new_area(img, NULL);
        gui_acc_blit_to_dc(img, dc, NULL);
        if (draw_img_acc_end_cb != NULL)
        {
            draw_img_acc_end_cb(img);
        }
    }
#if RING_RIPPLE_PERF_LOG
    r->perf_draw_us += gui_us_get() - t0;
#endif
}

static void ring_ripple_destroy(ring_ripple_t *r)
{
    for (int i = 0; i < RING_RIPPLE_MAX_RINGS; i++)
    {
        slot_release(&r->slot[i]);
    }
}

static void ring_ripple_cb(gui_obj_t *obj, T_OBJ_CB_TYPE cb_type)
{
    ring_ripple_t *r = (ring_ripple_t *)obj;
    switch (cb_type)
    {
    case OBJ_PRE_PROCESS:
        ring_ripple_prepare(r);
        break;
    case OBJ_PROCESS:
        ring_ripple_draw(r);
        break;
    case OBJ_DESTROY:
        ring_ripple_destroy(r);
        break;
    default:
        break;
    }
}

static bool pack_valid(const uint8_t *pack, int16_t size)
{
    return pack != NULL && rd32(pack) == PACK_MAGIC && rd16(pack + 4) == 1u &&
           rd16(pack + 6) > 0u && rd16(pack + 8) > 0u && rd16(pack + 10) == (uint16_t)size;
}

/*============================================================================*
 *                           Public Functions
 *============================================================================*/
void ring_ripple_default_params(ring_ripple_params_t *p)
{
    static const ring_ripple_color_t colors[RING_RIPPLE_MAX_COLORS] =
    {
        {0xB4FFF6u, 0x7BFFE1u},     /* teal */
        {0x0CE3FFu, 0x2FCDFFu},     /* blue */
        {0xFFF402u, 0xFFC83Bu},     /* gold */
        {0xFF9AD5u, 0xE070FFu},     /* pink (unused with color_n 3) */
    };
    memset(p, 0, sizeof(*p));
    p->interval_ms = 1000;
    p->ring_max = 3;
    p->color_n = 3;
    p->color_tau_ms = 500;
    memcpy(p->colors, colors, sizeof(colors));
}

ring_ripple_t *ring_ripple_create(void *parent, const char *name, const void *pack,
                                  int16_t x, int16_t y, int16_t size,
                                  const ring_ripple_params_t *p)
{
    GUI_ASSERT(parent != NULL);
    if (!pack_valid((const uint8_t *)pack, size) || p->interval_ms == 0 || p->color_n == 0 ||
        p->color_n > RING_RIPPLE_MAX_COLORS || p->ring_max == 0 || p->ring_max > RING_RIPPLE_MAX_RINGS)
    {
        gui_log("[ring_ripple] bad pack or params\n");
        return NULL;
    }
    ring_ripple_t *r = gui_malloc(sizeof(ring_ripple_t));
    if (r == NULL)
    {
        return NULL;
    }
    memset(r, 0, sizeof(*r));
    gui_obj_ctor(&r->base, (gui_obj_t *)parent, name != NULL ? name : "ring_ripple", x, y, size, size);
    r->base.type = GUI_VENDOR_TYPE;
    r->base.obj_cb = ring_ripple_cb;
    r->base.has_pre_process_cb = true;
    r->base.has_process_cb = true;
    r->base.has_destroy_cb = true;

    r->pack = (const uint8_t *)pack;
    r->frames = rd16(r->pack + 6);
    r->fps = rd16(r->pack + 8);
    r->size = (uint16_t)size;
    r->p = *p;
    r->p.color_tau_ms = r->p.color_tau_ms ? r->p.color_tau_ms : 1u;
    r->start_ms = gui_ms_get();
    for (int i = 0; i < RING_RIPPLE_MAX_RINGS; i++)
    {
        r->slot[i].frame = -1;
    }

    gui_list_init(&r->base.child_list);
    if (r->base.parent != NULL)
    {
        gui_list_insert_before(&r->base.parent->child_list, &r->base.brother_list);
    }
    r->base.create_done = true;
    return r;
}
