/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: MIT
 */

/**
 * @file audio_vis_demo.c
 * @brief Built-in IMA ADPCM clip and the demo's create helper.
 *
 * The clip is decoded at real-time pace from gui_ms_get() and pushed to the
 * visualizer, so the demo runs unchanged on a board without an audio path.
 * Regenerate the clip with pcm_to_c.py in this directory.
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include <string.h>
#include "guidef.h"
#include "gui_api.h"
#include "gui_obj.h"
#include "audio_vis_demo.h"

/*============================================================================*
 *                           Constants
 *============================================================================*/
/* Visualizer size in px, 0 = fill the screen. A size smaller than the screen is
 * centered and clipped, so a 360 panel can be previewed on the 466 simulator. */
#ifndef AUDIO_VIS_DEMO_SIZE
#define AUDIO_VIS_DEMO_SIZE 360
#endif

#define MAX_BLOCK       512
#define MAX_PUSH_MS     100u

/*============================================================================*
 *                           Types
 *============================================================================*/
typedef struct
{
    uint32_t block;         /* next block to decode */
    uint32_t pos;           /* samples of the decoded block already pushed */
    uint32_t emitted;       /* samples pushed since the loop started */
    uint32_t start_ms;
    int16_t pcm[MAX_BLOCK];
} clip_player_t;

/*============================================================================*
 *                            Variables
 *============================================================================*/
extern const uint32_t audio_vis_clip_rate;
extern const uint32_t audio_vis_clip_samples;
extern const uint32_t audio_vis_clip_block;
extern const uint32_t audio_vis_clip_size;
extern const uint8_t audio_vis_clip_adpcm[];

static const int16_t ima_step[89] =
{
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
    88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
    3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635,
    13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const int8_t ima_index[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static clip_player_t s_player;

/*============================================================================*
 *                           Private Functions
 *============================================================================*/
/* Block layout from pcm_to_c.py: int16 predictor, uint8 index, pad, nibbles low first. */
static void adpcm_decode_block(uint32_t block, int16_t *out)
{
    const uint32_t n = audio_vis_clip_block;
    const uint8_t *src = audio_vis_clip_adpcm + block * (4u + n / 2u);
    int pred = (int16_t)(src[0] | (src[1] << 8));
    int idx = src[2] > 88 ? 88 : src[2];
    src += 4;
    for (uint32_t i = 0; i < n; i++)
    {
        int code = (i & 1u) ? (src[i >> 1] >> 4) : (src[i >> 1] & 0x0F);
        int step = ima_step[idx];
        int diff = step >> 3;
        if (code & 4)
        {
            diff += step;
        }
        if (code & 2)
        {
            diff += step >> 1;
        }
        if (code & 1)
        {
            diff += step >> 2;
        }
        pred += (code & 8) ? -diff : diff;
        pred = pred > 32767 ? 32767 : (pred < -32768 ? -32768 : pred);
        idx += ima_index[code & 7];
        idx = idx < 0 ? 0 : (idx > 88 ? 88 : idx);
        out[i] = (int16_t)pred;
    }
}

static void clip_feed(audio_vis_t *vis, void *user)
{
    clip_player_t *pl = (clip_player_t *)user;
    const uint32_t n = audio_vis_clip_block;
    const uint32_t blocks = audio_vis_clip_size / (4u + n / 2u);
    uint32_t now = gui_ms_get();

    uint32_t clip_ms = (uint32_t)((uint64_t)audio_vis_clip_samples * 1000u / audio_vis_clip_rate);
    if (pl->start_ms == 0 || now - pl->start_ms > clip_ms)
    {
        memset(pl, 0, sizeof(*pl));
        pl->start_ms = now ? now : 1u;
        pl->pos = n;
    }
    uint32_t due = (uint32_t)((uint64_t)(now - pl->start_ms) * audio_vis_clip_rate / 1000u);
    uint32_t cap = audio_vis_clip_rate * MAX_PUSH_MS / 1000u;
    if (due > pl->emitted + cap)
    {
        /* after a stall, skip ahead instead of pushing a long backlog */
        pl->emitted = due - cap;
        pl->block = pl->emitted / n;
        pl->pos = n;
    }
    while (pl->emitted < due && pl->block < blocks)
    {
        if (pl->pos >= n)
        {
            adpcm_decode_block(pl->block, pl->pcm);
            pl->pos = pl->emitted % n;
        }
        uint32_t take = n - pl->pos;
        take = take > due - pl->emitted ? due - pl->emitted : take;
        audio_vis_push_pcm(vis, pl->pcm + pl->pos, take);
        pl->pos += take;
        pl->emitted += take;
        if (pl->pos >= n)
        {
            pl->block++;
        }
    }
}

/*============================================================================*
 *                           Public Functions
 *============================================================================*/
audio_vis_t *audio_vis_demo_create(void *parent)
{
    GUI_ASSERT(audio_vis_clip_block <= MAX_BLOCK);
    memset(&s_player, 0, sizeof(s_player));
    audio_vis_params_t p;
    audio_vis_default_params(&p);
    p.sample_rate = audio_vis_clip_rate;

    int16_t sw = (int16_t)gui_get_screen_width(), sh = (int16_t)gui_get_screen_height();
    int16_t size = sw < sh ? sw : sh;
    if (AUDIO_VIS_DEMO_SIZE > 0 && AUDIO_VIS_DEMO_SIZE < size)
    {
        size = AUDIO_VIS_DEMO_SIZE;
    }
    audio_vis_scale_params(&p, (float)size / AUDIO_VIS_REF_SIZE);

    audio_vis_t *vis = audio_vis_create((gui_obj_t *)parent, "audio_vis",
                                        (int16_t)((sw - size) / 2), (int16_t)((sh - size) / 2), size, size, &p);
    GUI_ASSERT(vis != NULL);
    if (vis != NULL)
    {
        audio_vis_set_feed(vis, clip_feed, &s_player);
    }
    return vis;
}
