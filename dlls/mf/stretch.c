/*
 * Changes the speed of audio and keeps its pitch, for the audio renderer
 *
 * Copyright 2026 WineExplorer contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

/* Overlap and add with a search for the most similar waveform (WSOLA). Each step writes one hop. It fades from what would follow the
 * piece written last into a piece that begins near the place in the input which is due by the rate, where the two are most alike. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mf_private.h"

#define COARSE 4

struct time_stretch
{
    unsigned int channels;
    unsigned int sample_rate;
    BOOL is_float;
    unsigned int hop;           /* frames that a step writes */
    unsigned int search;        /* frames to look before and after the place that is due */
    float *fade;                /* from 0 to 1 over a hop */

    float *frames;              /* the input */
    float *mono;                /* its channels added up */
    size_t frames_capacity, mono_capacity;
    unsigned int count;
    LONGLONG time;              /* of the first frame */

    double due;                 /* where the next piece should begin */
    unsigned int follow;        /* where the piece written last goes on */
    BOOL started;
    BOOL ended;                 /* silence was added after the last frame */
    unsigned int end;           /* without that silence */
};

struct time_stretch *time_stretch_create(unsigned int channels, unsigned int sample_rate, BOOL is_float)
{
    struct time_stretch *stretch;
    unsigned int i;

    if (!channels || sample_rate < 1000 || !(stretch = calloc(1, sizeof(*stretch))))
        return NULL;

    stretch->channels = channels;
    stretch->sample_rate = sample_rate;
    stretch->is_float = is_float;
    stretch->hop = sample_rate / 50;
    stretch->search = sample_rate / 100;

    if (!(stretch->fade = malloc(stretch->hop * sizeof(*stretch->fade))))
    {
        free(stretch);
        return NULL;
    }
    for (i = 0; i < stretch->hop; ++i)
        stretch->fade[i] = 0.5f - 0.5f * cosf(3.14159265f * (i + 0.5f) / stretch->hop);

    return stretch;
}

void time_stretch_destroy(struct time_stretch *stretch)
{
    if (!stretch)
        return;
    free(stretch->frames);
    free(stretch->mono);
    free(stretch->fade);
    free(stretch);
}

void time_stretch_reset(struct time_stretch *stretch)
{
    stretch->count = 0;
    stretch->due = 0.0;
    stretch->follow = 0;
    stretch->started = stretch->ended = FALSE;
}

unsigned int time_stretch_get_hop(const struct time_stretch *stretch)
{
    return stretch->hop;
}

BOOL time_stretch_is_empty(const struct time_stretch *stretch)
{
    return !stretch->count || (stretch->ended && stretch->due >= stretch->end);
}

static BOOL time_stretch_reserve(struct time_stretch *stretch, unsigned int count)
{
    return mf_array_reserve((void **)&stretch->frames, &stretch->frames_capacity,
            (size_t)(stretch->count + count) * stretch->channels, sizeof(*stretch->frames))
            && mf_array_reserve((void **)&stretch->mono, &stretch->mono_capacity,
            stretch->count + count, sizeof(*stretch->mono));
}

BOOL time_stretch_push(struct time_stretch *stretch, const void *data, unsigned int count, LONGLONG time)
{
    float *dst, sum;
    unsigned int i, j;

    if (!time_stretch_reserve(stretch, count))
        return FALSE;

    dst = stretch->frames + (size_t)stretch->count * stretch->channels;
    for (i = 0; i < count; ++i)
    {
        for (j = 0, sum = 0.0f; j < stretch->channels; ++j, ++dst)
        {
            size_t index = (size_t)i * stretch->channels + j;
            *dst = stretch->is_float ? ((const float *)data)[index] : ((const short *)data)[index] / 32768.0f;
            sum += *dst;
        }
        stretch->mono[stretch->count + i] = sum;
    }
    stretch->time = time - (LONGLONG)stretch->count * 10000000 / stretch->sample_rate;
    stretch->count += count;

    return TRUE;
}

/* No more input comes: what is there can be written to its end. FALSE when that was said already. */
BOOL time_stretch_end(struct time_stretch *stretch)
{
    unsigned int count = stretch->search + 3 * stretch->hop;

    if (stretch->ended)
        return FALSE;
    if (!time_stretch_reserve(stretch, count))
        return FALSE;

    memset(stretch->frames + (size_t)stretch->count * stretch->channels, 0, (size_t)count * stretch->channels * sizeof(*stretch->frames));
    memset(stretch->mono + stretch->count, 0, count * sizeof(*stretch->mono));
    stretch->end = stretch->count;
    stretch->count += count;
    stretch->ended = TRUE;

    return TRUE;
}

BOOL time_stretch_is_ready(const struct time_stretch *stretch)
{
    if (time_stretch_is_empty(stretch))
        return FALSE;
    return stretch->count >= max((unsigned int)stretch->due + stretch->search + 1, stretch->follow) + stretch->hop;
}

static float compare_pieces(const float *a, const float *b, unsigned int count, unsigned int step)
{
    float product = 0.0f, energy = 1e-9f;
    unsigned int i;

    for (i = 0; i < count; i += step)
    {
        product += a[i] * b[i];
        energy += b[i] * b[i];
    }
    return product / sqrtf(energy);
}

static unsigned int find_piece(const struct time_stretch *stretch, float rate)
{
    unsigned int due = stretch->due, first, last, i, best;
    const float *follow = stretch->mono + stretch->follow;
    float value, best_value;

    first = due > stretch->search ? due - stretch->search : 0;
    last = due + stretch->search;

    /* at the normal speed it just goes on */
    if (rate == 1.0f && stretch->follow >= first && stretch->follow <= last)
        return stretch->follow;

    best = due;
    best_value = compare_pieces(follow, stretch->mono + due, stretch->hop, COARSE);
    for (i = first; i <= last; i += COARSE)
    {
        if ((value = compare_pieces(follow, stretch->mono + i, stretch->hop, COARSE)) > best_value)
        {
            best_value = value;
            best = i;
        }
    }

    first = max(first + COARSE, best) - COARSE;
    last = min(last, best + COARSE);
    best_value = compare_pieces(follow, stretch->mono + best, stretch->hop, 1);
    for (i = first; i <= last; ++i)
    {
        if ((value = compare_pieces(follow, stretch->mono + i, stretch->hop, 1)) > best_value)
        {
            best_value = value;
            best = i;
        }
    }

    return best;
}

/* Writes one hop, when it is ready. The time is the one of the input that is due at its beginning. */
void time_stretch_render(struct time_stretch *stretch, float rate, void *data, LONGLONG *time)
{
    unsigned int piece, used, i, j;
    const float *from, *to;

    *time = stretch->time + (LONGLONG)(stretch->due * 10000000.0 / stretch->sample_rate);

    piece = stretch->started ? find_piece(stretch, rate) : (unsigned int)stretch->due;
    from = stretch->frames + (size_t)(stretch->started ? stretch->follow : piece) * stretch->channels;
    to = stretch->frames + (size_t)piece * stretch->channels;

    for (i = 0; i < stretch->hop; ++i)
    {
        for (j = 0; j < stretch->channels; ++j, ++from, ++to)
        {
            size_t index = (size_t)i * stretch->channels + j;
            float value = from == to ? *to : *from + (*to - *from) * stretch->fade[i];

            if (stretch->is_float)
                ((float *)data)[index] = value;
            else
                ((short *)data)[index] = max(-32768.0f, min(32767.0f, floorf(value * 32768.0f + 0.5f)));
        }
    }

    stretch->started = TRUE;
    stretch->follow = piece + stretch->hop;
    stretch->due += (double)rate * stretch->hop;

    /* let go of what is not needed any more */
    used = stretch->due > stretch->search ? (unsigned int)stretch->due - stretch->search : 0;
    used = min(used, min(stretch->follow, stretch->count));
    if (used)
    {
        stretch->count -= used;
        memmove(stretch->frames, stretch->frames + (size_t)used * stretch->channels,
                (size_t)stretch->count * stretch->channels * sizeof(*stretch->frames));
        memmove(stretch->mono, stretch->mono + used, stretch->count * sizeof(*stretch->mono));
        stretch->due -= used;
        stretch->follow -= used;
        stretch->end -= min(stretch->end, used);
        stretch->time += (LONGLONG)used * 10000000 / stretch->sample_rate;
    }
}
