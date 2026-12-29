/*
 * WAYLAND display device functions
 *
 * Copyright 2020 Alexandros Frantzis for Collabora Ltd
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

#if 0
#pragma makedep unix
#endif

#include "config.h"

#include "ntstatus.h"
#include "waylanddrv.h"

#include "wine/debug.h"

#include "ntuser.h"

#include <math.h>
#include <stdlib.h>

WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

struct output_info
{
    int x, y;
    struct wayland_output_state *output;
};

static int output_info_cmp_primary_x_y(const void *va, const void *vb)
{
    const struct output_info *a = va;
    const struct output_info *b = vb;
    BOOL a_is_primary = a->x == 0 && a->y == 0;
    BOOL b_is_primary = b->x == 0 && b->y == 0;

    if (a_is_primary && !b_is_primary) return -1;
    if (!a_is_primary && b_is_primary) return 1;
    if (a->x < b->x) return -1;
    if (a->x > b->x) return 1;
    if (a->y < b->y) return -1;
    if (a->y > b->y) return 1;
    return strcmp(a->output->name, b->output->name);
}

static inline BOOL output_info_overlap(struct output_info *a, struct output_info *b)
{
    return b->x < a->x + a->output->current_mode->width &&
           b->x + b->output->current_mode->width > a->x &&
           b->y < a->y + a->output->current_mode->height &&
           b->y + b->output->current_mode->height > a->y;
}

/* Map a point to one of the four quadrants of our 2d coordinate space:
 * 0: bottom right (x >= 0, y >= 0)
 * 1: top right (x >= 0, y < 0)
 * 2: bottom left (x < 0, y >= 0)
 * 3: top left (x < 0, y < 0) */
static inline int point_to_quadrant(int x, int y)
{
    return (x < 0) * 2 + (y < 0);
}

/* Decide which of two outputs to keep stationary in order
 * to resolve an overlap. */
static struct output_info *output_info_get_overlap_anchor(struct output_info *a,
                                                          struct output_info *b)
{
    /* Preferences for the direction of growth in each quadrant, with a
     * lower value signifying a higher preference. */
    static const int quadrant_prefs[4][4] =
    {
        {0, 1, 2, 3}, /* quadrant 0 */
        {3, 0, 2, 1}, /* quadrant 1 */
        {2, 3, 0, 1}, /* quadrant 2 */
        {3, 2, 1, 0}, /* quadrant 3 */
    };
    int qa = point_to_quadrant(a->output->logical_x, a->output->logical_y);
    int qb = point_to_quadrant(b->output->logical_x, b->output->logical_y);
    /* Direction of growth if a is the anchor. */
    int qab = point_to_quadrant(b->output->logical_x - a->output->logical_x,
                                b->output->logical_y - a->output->logical_y);
    /* Direction of growth if b is the anchor. */
    int qba = point_to_quadrant(a->output->logical_x - b->output->logical_x,
                                a->output->logical_y - b->output->logical_y);

    /* If the two output origins are in different quadrants, use the output
     * in the lower valued quadrant as the anchor (so effectively outputs
     * grow/move away from quadrant 0). */
    if (qa != qb) return (qa < qb) ? a : b;

    /* If the outputs are in the same quadrant, use the preference for the
     * direction of growth in that quadrant to select the anchor. Again the
     * intended effect is to grow/move outputs away from the origin. */
    return (quadrant_prefs[qa][qab] < quadrant_prefs[qa][qba]) ? a : b;
}

static BOOL output_info_array_resolve_overlaps(struct wl_array *output_info_array)
{
    struct output_info *a, *b;
    BOOL found_overlap = FALSE;

    wl_array_for_each(a, output_info_array)
    {
        wl_array_for_each(b, output_info_array)
        {
            struct output_info *anchor, *move;
            BOOL x_use_end, y_use_end;
            double rel_x, rel_y;

            /* Break if we reach the same output in the inner loop, so that we
             * don't process output pairs twice (since order doesn't matter for
             * our algorithm.) */
            if (a == b) break;

            if (!output_info_overlap(a, b)) continue;
            found_overlap = TRUE;

            /* Decide which output to move to resolve the overlap. */
            anchor = output_info_get_overlap_anchor(a, b);
            move = anchor == a ? b : a;

            /* Move the selected output on the X axis to resolve the overlap,
             * while maintaining the same relative positioning of the outputs as
             * the one they have in logical space. Use either the start or end
             * of the moved output as the point to maintain the relative
             * position of, depending on whether the anchor is before or after
             * the moved output on the axis. */
            x_use_end = move->output->logical_x < anchor->output->logical_x;
            rel_x = (move->output->logical_x - anchor->output->logical_x +
                     (x_use_end ? move->output->logical_w : 0)) /
                    (double)anchor->output->logical_w;
            move->x = anchor->x + anchor->output->current_mode->width * rel_x -
                      (x_use_end ? move->output->current_mode->width : 0);

            /* Similarly for the Y axis. */
            y_use_end = move->output->logical_y < anchor->output->logical_y;
            rel_y = (move->output->logical_y - anchor->output->logical_y +
                     (y_use_end ? move->output->logical_h : 0)) /
                    (double)anchor->output->logical_h;
            move->y = anchor->y + anchor->output->current_mode->height * rel_y -
                      (y_use_end ? move->output->current_mode->height : 0);
        }
    }

    return found_overlap;
}

static void output_info_array_arrange_physical_coords(struct wl_array *output_info_array)
{
    struct output_info *info;
    size_t num_outputs = output_info_array->size / sizeof(struct output_info);
    int steps = 0;

    /* Set the initial physical pixel coordinates. */
    wl_array_for_each(info, output_info_array)
    {
        info->x = info->output->logical_x;
        info->y = info->output->logical_y;
    }

    /* Try to iteratively resolve overlaps, but be defensive and set an upper
     * iteration bound to ensure we avoid infinite loops. */
    while (output_info_array_resolve_overlaps(output_info_array) &&
           ++steps < num_outputs)
        continue;

    /* Now that we have our physical pixel coordinates, sort from physical left
     * to right, but ensure the primary output is first. */
    qsort(output_info_array->data, num_outputs, sizeof(struct output_info),
          output_info_cmp_primary_x_y);
}

static void wayland_add_device_gpu(const struct gdi_device_manager *device_manager,
                                   void *param)
{
    struct pci_id pci_id = {0};

    TRACE("\n");

    device_manager->add_gpu(NULL, &pci_id, NULL, param);
}

/* The output's DPI: the same longer-side rule as wayland_output_scale_for_rect (the mode and the logical size are both
 * rotated), expressed in physical pixels per inch. An output with no current mode or no logical size gets the system
 * DPI. */
static UINT wayland_output_dpi(const struct wayland_output_state *output)
{
    if (!output->current_mode || output->logical_w <= 0 || output->logical_h <= 0)
        return NtUserGetSystemDpiForProcess( NULL );
    return (UINT)(96.0 * max(output->current_mode->width, output->current_mode->height) /
                  max(output->logical_w, output->logical_h) + 0.5);
}

static void wayland_add_device_source(const struct gdi_device_manager *device_manager,
                                       void *param, UINT state_flags, struct output_info *output_info)
{
    UINT dpi = NtUserGetSystemDpiForProcess( NULL );

    TRACE("name=%s state_flags=0x%x\n",
          output_info->output->name, state_flags);
    if (wayland_experimental_dpi()) dpi = wayland_output_dpi(output_info->output);
    device_manager->add_source(output_info->output->name, state_flags, dpi, param);
}

static void wayland_add_device_monitor(const struct gdi_device_manager *device_manager,
                                       void *param, struct output_info *output_info,
                                       struct output_info *primary)
{
    struct gdi_monitor monitor = {0};

    SetRect(&monitor.rc_monitor, output_info->x, output_info->y,
            output_info->x + output_info->output->current_mode->width,
            output_info->y + output_info->output->current_mode->height);
    OffsetRect(&monitor.rc_monitor, -primary->x, -primary->y);

    /* We don't have a direct way to get the work area in Wayland. */
    monitor.rc_work = monitor.rc_monitor;

    TRACE("name=%s rc_monitor=rc_work=%s\n",
          output_info->output->name, wine_dbgstr_rect(&monitor.rc_monitor));

    device_manager->add_monitor(&monitor, param);
}

static void populate_devmode(struct wayland_output_mode *output_mode, int transform, DEVMODEW *mode)
{
    mode->dmFields = DM_DISPLAYORIENTATION | DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT |
                     DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY;
    /* the rotation part of the transform, as winex11 maps RandR's (both count counter-clockwise); a flip has no
     * Windows equivalent. The modes are already rotated (wayland_output_done). */
    mode->dmDisplayOrientation = transform & 3;
    mode->dmDisplayFlags = 0;
    mode->dmBitsPerPel = 32;
    mode->dmPelsWidth = output_mode->width;
    mode->dmPelsHeight = output_mode->height;
    /* Round the refresh rate to calculate the win32 display frequency. */
    mode->dmDisplayFrequency = (output_mode->refresh + 500) / 1000;
}

static void wayland_add_device_modes(const struct gdi_device_manager *device_manager,
                                     void *param, struct output_info *output_info,
                                     struct output_info *primary)
{
    DEVMODEW *modes, current = {.dmSize = sizeof(current)};
    struct wayland_output_mode *output_mode;
    int modes_count = 0;

    if (!(modes = malloc(output_info->output->modes_count * sizeof(*modes))))
        return;

    populate_devmode(output_info->output->current_mode, output_info->output->transform, &current);
    current.dmFields |= DM_POSITION;
    current.dmPosition.x = output_info->x - primary->x;
    current.dmPosition.y = output_info->y - primary->y;

    RB_FOR_EACH_ENTRY(output_mode, &output_info->output->modes,
                      struct wayland_output_mode, entry)
    {
        DEVMODEW mode = {.dmSize = sizeof(mode)};
        populate_devmode(output_mode, output_info->output->transform, &mode);
        modes[modes_count++] = mode;
    }

    device_manager->add_modes(&current, modes_count, modes, param);
    free(modes);
}

/***********************************************************************
 *      UpdateDisplayDevices (WAYLAND.@)
 */
UINT WAYLAND_UpdateDisplayDevices(const struct gdi_device_manager *device_manager, void *param)
{
    struct wayland_output *output;
    DWORD state_flags = DISPLAY_DEVICE_ATTACHED_TO_DESKTOP | DISPLAY_DEVICE_PRIMARY_DEVICE;
    struct output_info *primary = NULL, *output_info;
    struct wl_array output_info_array;

    TRACE("\n");

    wl_array_init(&output_info_array);

    pthread_mutex_lock(&process_wayland.output_mutex);

    wl_list_for_each(output, &process_wayland.output_list, link)
    {
        if (!output->current.current_mode) continue;
        output_info = wl_array_add(&output_info_array, sizeof(*output_info));
        if (output_info) output_info->output = &output->current;
        else ERR("Failed to allocate space for output_info\n");
    }

    output_info_array_arrange_physical_coords(&output_info_array);

    /* Populate GDI devices. */
    wayland_add_device_gpu(device_manager, param);

    wl_array_for_each(output_info, &output_info_array)
    {
        if (!primary) primary = output_info;
        wayland_add_device_source(device_manager, param, state_flags, output_info);
        wayland_add_device_monitor(device_manager, param, output_info, primary);
        wayland_add_device_modes(device_manager, param, output_info, primary);
        state_flags &= ~DISPLAY_DEVICE_PRIMARY_DEVICE;
    }

    wl_array_release(&output_info_array);

    pthread_mutex_unlock(&process_wayland.output_mutex);

    return STATUS_SUCCESS;
}

/***********************************************************************
 *      wayland_output_scale_for_rect
 *
 * The scale (120ths, the fractional-scale protocol's unit) of the output a window with this Win32 rectangle (physical
 * pixels, as the display devices above) is on, by Windows' rule: the output with the largest intersection with the window
 * rectangle, a tie keeping the current one (*output_id). Occlusion plays no part, unlike the compositor's preferred
 * scale (the output with the largest visible area): a maximized window whose border overhangs onto the next output never
 * belongs to that output (KNOWN_BUGS B208 (b)). Unless `rechoose`, the current output is kept while it still intersects.
 * Returns the number of outputs the rectangle intersects (the output and scale are set unless 0); the caller decides
 * whether the rule or the compositor's preferred scale applies to a window on one output (choose_scale).
 * Lock order as wayland_output_layout_map (output_mutex is a leaf).
 */
UINT wayland_output_scale_for_rect(const RECT *rect, BOOL rechoose, uint32_t *output_id, UINT *scale)
{
    struct wl_array output_info_array;
    struct output_info *info, *primary = NULL;
    struct wayland_output *output, *best = NULL;
    LONGLONG best_area = 0;
    BOOL current_found = FALSE;
    UINT count = 0;

    wl_array_init(&output_info_array);
    pthread_mutex_lock(&process_wayland.output_mutex);

    wl_list_for_each(output, &process_wayland.output_list, link)
    {
        if (!output->current.current_mode || output->current.logical_w <= 0 ||
            output->current.logical_h <= 0) continue;
        info = wl_array_add(&output_info_array, sizeof(*info));
        if (info) info->output = &output->current;
    }
    output_info_array_arrange_physical_coords(&output_info_array);

    wl_array_for_each(info, &output_info_array)
    {
        RECT monitor, overlap;
        LONGLONG area;

        if (!primary) primary = info;   /* sorted primary first, the origin of Win32's coordinates */
        output = wl_container_of(info->output, output, current);
        SetRect(&monitor, info->x - primary->x, info->y - primary->y,
                info->x - primary->x + info->output->current_mode->width,
                info->y - primary->y + info->output->current_mode->height);
        if (!intersect_rect(&overlap, &monitor, rect)) continue;
        count++;
        area = (LONGLONG)(overlap.right - overlap.left) * (overlap.bottom - overlap.top);
        if (current_found) continue;   /* kept: the current output, not rechoosing */
        if (output->global_id == *output_id && !rechoose)
        {
            best = output;
            current_found = TRUE;
            continue;
        }
        if (!best || area > best_area || (area == best_area && output->global_id == *output_id))
        {
            best = output;
            best_area = area;
        }
    }

    if (best)
    {
        *output_id = best->global_id;
        /* longer side over longer side (the mode and the logical size are both rotated, wayland_output_done) */
        *scale = (UINT)(max(best->current.current_mode->width, best->current.current_mode->height) * 120.0 /
                        max(best->current.logical_w, best->current.logical_h) + 0.5);
    }

    pthread_mutex_unlock(&process_wayland.output_mutex);
    wl_array_release(&output_info_array);
    return count;
}

/* The outputs that count, arranged in Win32's physical pixel space (primary first). Called with output_mutex held. */
static void output_info_array_collect(struct wl_array *output_info_array)
{
    struct wayland_output *output;
    struct output_info *info;

    wl_list_for_each(output, &process_wayland.output_list, link)
    {
        if (!output->current.current_mode || output->current.logical_w <= 0 ||
            output->current.logical_h <= 0) continue;
        info = wl_array_add(output_info_array, sizeof(*info));
        if (info) info->output = &output->current;
    }
    output_info_array_arrange_physical_coords(output_info_array);
}

/***********************************************************************
 *      wayland_output_capture_rect
 *
 * Asks for a picture of each output that the rectangle (Win32's physical pixels) touches. The requests are made with
 * output_mutex held, so the outputs are still there; the manager's queue gets the answers. Returns the number of them.
 */
unsigned int wayland_output_capture_rect(const RECT *rect, struct zwlr_screencopy_manager_v1 *manager,
                                         const struct zwlr_screencopy_frame_v1_listener *listener,
                                         struct wayland_output_capture *captures, unsigned int max)
{
    struct output_info *info, *primary = NULL;
    struct wl_array output_info_array;
    unsigned int count = 0;

    wl_array_init(&output_info_array);
    pthread_mutex_lock(&process_wayland.output_mutex);
    output_info_array_collect(&output_info_array);
    wl_array_for_each(info, &output_info_array)
    {
        struct wayland_output *output = wl_container_of(info->output, output, current);
        struct wayland_output_capture *capture = &captures[count];
        RECT overlap;

        if (!primary) primary = info;
        if (count == max) break;
        SetRect(&capture->monitor, info->x - primary->x, info->y - primary->y,
                info->x - primary->x + info->output->current_mode->width,
                info->y - primary->y + info->output->current_mode->height);
        if (!intersect_rect(&overlap, &capture->monitor, rect)) continue;
        capture->transform = info->output->transform;
        if (!(capture->frame = zwlr_screencopy_manager_v1_capture_output(manager, 0, output->wl_output))) continue;
        zwlr_screencopy_frame_v1_add_listener(capture->frame, listener, capture);
        count++;
    }
    pthread_mutex_unlock(&process_wayland.output_mutex);
    wl_array_release(&output_info_array);
    return count;
}

/* The output nearest a point, in the logical space or in the physical one. */
static struct output_info *output_info_array_nearest(struct wl_array *output_info_array, POINT in, BOOL logical)
{
    struct output_info *info, *best = NULL;
    double best_distance = 0;

    wl_array_for_each(info, output_info_array)
    {
        const struct wayland_output_state *o = info->output;
        int x0, y0, x1, y1;
        double dx, dy, distance;

        if (!logical)
        {
            x0 = info->x;
            y0 = info->y;
            x1 = x0 + o->current_mode->width;
            y1 = y0 + o->current_mode->height;
        }
        else
        {
            x0 = o->logical_x;
            y0 = o->logical_y;
            x1 = x0 + o->logical_w;
            y1 = y0 + o->logical_h;
        }
        dx = in.x < x0 ? x0 - in.x : (in.x >= x1 ? in.x - x1 + 1 : 0);
        dy = in.y < y0 ? y0 - in.y : (in.y >= y1 ? in.y - y1 + 1 : 0);
        distance = dx * dx + dy * dy;
        if (!best || distance < best_distance)
        {
            best = info;
            best_distance = distance;
        }
    }
    return best;
}

/***********************************************************************
 *      wex_wayland_output_origins
 *
 * For wexhost (same process, found with dlsym; the one prototype is in wexwayland.h): the output a point of the compositor's
 * logical space is on (the nearest one), as that output's origin in the logical space (logical_x, logical_y), its origin in
 * Win32's physical space (physical_x, physical_y). The scale stays the event's, as in layout_map. The shell maps a native window's geometry from
 * these, output-local, the way wayland_output_layout_map does for the zones: one set of outputs, the driver's. FALSE when
 * there is no output. Lock order as wayland_output_layout_map.
 */
__attribute__((visibility("default")))
BOOL wex_wayland_output_origins(int x, int y, int *logical_x, int *logical_y, int *physical_x, int *physical_y)
{
    struct wl_array output_info_array;
    struct output_info *best, *primary;
    POINT in = { x, y };
    BOOL ret = FALSE;

    wl_array_init(&output_info_array);
    pthread_mutex_lock(&process_wayland.output_mutex);
    output_info_array_collect(&output_info_array);
    if ((best = output_info_array_nearest(&output_info_array, in, TRUE)))
    {
        const struct wayland_output_state *o = best->output;
        *logical_x = o->logical_x;
        *logical_y = o->logical_y;
        /* the array is sorted primary first, the origin of Win32's coordinates (as in wayland_output_scale_for_rect) */
        primary = (struct output_info *)output_info_array.data;
        *physical_x = best->x - primary->x;
        *physical_y = best->y - primary->y;
        ret = TRUE;
    }
    pthread_mutex_unlock(&process_wayland.output_mutex);
    wl_array_release(&output_info_array);
    return ret;
}

/***********************************************************************
 *      wayland_output_point_from_layout
 *
 * The Win32 pixel at a point of the compositor's layout. FALSE when there is no output.
 */
BOOL wayland_output_point_from_layout(double x, double y, POINT *out)
{
    struct wl_array output_info_array;
    struct output_info *best, *primary;
    POINT in = { floor(x), floor(y) };

    wl_array_init(&output_info_array);
    pthread_mutex_lock(&process_wayland.output_mutex);
    output_info_array_collect(&output_info_array);
    if ((best = output_info_array_nearest(&output_info_array, in, TRUE)))
    {
        const struct wayland_output_state *o = best->output;

        primary = (struct output_info *)output_info_array.data;
        out->x = best->x - primary->x + floor((x - o->logical_x) * o->current_mode->width / o->logical_w);
        out->y = best->y - primary->y + floor((y - o->logical_y) * o->current_mode->height / o->logical_h);
    }
    pthread_mutex_unlock(&process_wayland.output_mutex);
    wl_array_release(&output_info_array);
    return best != NULL;
}

/***********************************************************************
 *      wayland_output_layout_map
 *
 * Maps a point between the compositor's logical space (the zone's coordinates) and Win32's physical pixel space, output by
 * output: an output covers its logical rectangle in the first and its physical one (device pixels, as arranged for the display
 * devices above) in the second, so the point is converted from the origin of the output it is on, with that output's own scale as
 * the factor (`scale` is the surface's, used while it and the output's disagree for want of catching up: see below). One origin for the
 * whole space (a plain multiplication of the whole coordinate) is right only while every output has the same scale: with an
 * output at 150% beside one at 100% a point on the second output (logical 1340,60 on an output at logical 1280,0) is physical
 * 1370,90, not 1.5 times 1340,60. A point outside every output is taken from the nearest one. Returns FALSE when there is no output.
 * Lock order: this takes output_mutex and may be called with a window's data held (wayland_win_data_get): the window data lock
 * comes first, output_mutex is a leaf (nothing that holds it takes a window's data or calls into Win32).
 */
BOOL wayland_output_layout_map(POINT in, BOOL to_logical, double scale, POINT *out)
{
    struct wl_array output_info_array;
    struct output_info *info, *best;
    BOOL ret = FALSE;

    wl_array_init(&output_info_array);
    pthread_mutex_lock(&process_wayland.output_mutex);

    output_info_array_collect(&output_info_array);
    best = output_info_array_nearest(&output_info_array, in, !to_logical);

    if (best)
    {
        const struct wayland_output_state *o = best->output;
        double own = (double)o->current_mode->width / o->logical_w;   /* the output's own scale */
        double factor = scale;

        /* The factor is the output's own scale, except while the surface's scale and this output's scale disagree because
         * the two have not caught up with each other. After an output's scale changed, the surface's scale and the
         * output's arrive in either order (the events come on different objects and, under load, a process can see one
         * well before the other), and the placement logic (the shell's conversion, the hosted frames' hold) relies on
         * both directions using the number the surface has: the surface's scale is the factor then, as it always was.
         * The one case where the surface's scale is not about this output is a window across two outputs of different
         * scales: the surface has the scale of the output the compositor judged it to be on, and using that number here
         * makes the position depend on where the compositor put the window, which depends on the position (a window
         * across a 100% and a 150% output flipped between the two forever). It is told by another output having exactly
         * the surface's scale, which explains it: then this output's own scale is the factor. A scale change of one
         * output while another keeps the old scale looks the same and is not covered (untested). When the two agree within the
         * tolerance the surface's own number is the factor, not the output's width over its logical width (which is 1.50059
         * for 1280 pixels at 1.5): with one output nothing is then different from the calculation without this function. */
        if (scale <= 0) factor = own;
        else if (fabs(scale - own) >= 0.005)
        {
            BOOL explained = FALSE;

            wl_array_for_each(info, &output_info_array)
            {
                const struct wayland_output_state *other = info->output;
                if (other != o && fabs((double)other->current_mode->width / other->logical_w - scale) < 0.005)
                    explained = TRUE;
            }
            if (explained) factor = own;
        }

        if (to_logical)
        {
            out->x = round(o->logical_x + (in.x - best->x) / factor);
            out->y = round(o->logical_y + (in.y - best->y) / factor);
        }
        else
        {
            out->x = round(best->x + (in.x - o->logical_x) * factor);
            out->y = round(best->y + (in.y - o->logical_y) * factor);
        }
        ret = TRUE;
    }

    pthread_mutex_unlock(&process_wayland.output_mutex);
    wl_array_release(&output_info_array);
    return ret;
}
