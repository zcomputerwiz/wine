/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * WGL_WINE_layer: DirectComposition layers as synchronized subsurfaces of a window, so the compositor composes
 * them as DWM composes a DComp visual tree (docs/WAYLAND_DCOMP_LAYERS.md, G2).
 */
#if 0
#pragma makedep unix
#endif
#include "config.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include "waylanddrv.h"
#include "wine/list.h"
#include "wine/opengl_driver.h"
#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

#define MAX_LAYER_BUFFERS 8
/* attached: the surface holds a buffer the layer no longer tracks (a replaced set, a detached subsurface), so the
 * next commit attaches a buffer or NULL */
#define LAYER_STALE MAX_LAYER_BUFFERS

struct wayland_layer
{
    struct list entry;
    UINT id;                            /* names the layer in events, which may outlive it */
    HWND hwnd;                          /* the DComp target, its client surface is below the layers */
    struct wl_surface *wl_surface;
    struct wl_surface *parent;          /* the window surface the subsurface belongs to, NULL: none */
    UINT order;                         /* its place in the z order of the last commit (the layers of one target stack in it) */
    struct wl_subsurface *wl_subsurface;
    struct wp_viewport *wp_viewport;
    struct wp_alpha_modifier_surface_v1 *alpha;
    struct wex_surface_effects_v1 *effects;
    struct wl_buffer *buffers[MAX_LAYER_BUFFERS];
    UINT buffer_count;
    SIZE size;
    int attached;                       /* buffer attached last, -1: none */
    UINT show_count;                    /* show_count of the state attached last */
    UINT busy;                          /* buffers attached and not yet released by the compositor */
    struct wp_presentation_feedback *feedback; /* presentation feedback of the last attach */
    int feedback_buffer;                /* and its buffer */
    int presented;                      /* buffer the compositor presented last, -1: none */
    BOOL opaque;                        /* the buffer set ignores alpha: imported with the X formats */
    BOOL opaque_region;                 /* the surface's opaque region is the whole surface */
    BOOL opaque_by_region;              /* the opaque set keeps its alpha format: only the opaque region hides alpha */
};

struct dmabuf_modifier
{
    uint32_t format;
    uint64_t modifier;
};

static pthread_mutex_t layers_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct list layers = LIST_INIT(layers);
static UINT next_layer_id = 1;
static struct zwp_linux_dmabuf_v1 *dmabuf;
static struct dmabuf_modifier *dmabuf_modifiers;
static UINT dmabuf_modifier_count;
static struct wex_window_manager_v1 *effects_manager;
static struct wp_presentation *presentation;

static void dmabuf_handle_format(void *data, struct zwp_linux_dmabuf_v1 *dmabuf, uint32_t format)
{
}

static void dmabuf_handle_modifier(void *data, struct zwp_linux_dmabuf_v1 *dmabuf, uint32_t format,
                                   uint32_t modifier_hi, uint32_t modifier_lo)
{
    struct dmabuf_modifier *modifiers;

    pthread_mutex_lock(&layers_mutex);
    if ((modifiers = realloc(dmabuf_modifiers, (dmabuf_modifier_count + 1) * sizeof(*modifiers))))
    {
        dmabuf_modifiers = modifiers;
        modifiers[dmabuf_modifier_count].format = format;
        modifiers[dmabuf_modifier_count].modifier = (uint64_t)modifier_hi << 32 | modifier_lo;
        dmabuf_modifier_count++;
    }
    pthread_mutex_unlock(&layers_mutex);
}

static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener =
{
    dmabuf_handle_format,
    dmabuf_handle_modifier,
};

/* zwp_linux_dmabuf_v1 version 3 lists every format and modifier it imports, the import is checked against them */
void wayland_layer_bind_dmabuf(struct wl_registry *registry, uint32_t id, uint32_t version)
{
    if (version < 3 || dmabuf) return;
    dmabuf = wl_registry_bind(registry, id, &zwp_linux_dmabuf_v1_interface, 3);
    zwp_linux_dmabuf_v1_add_listener(dmabuf, &dmabuf_listener, NULL);
}

/* presentation feedback tells which buffer was on screen; without it WGL_LAYER_PRESENTED_BUFFER_WINE is not offered */
void wayland_layer_bind_presentation(struct wl_registry *registry, uint32_t id, uint32_t version)
{
    if (presentation) return;
    presentation = wl_registry_bind(registry, id, &wp_presentation_interface, 1);
}

BOOL wayland_layers_supported(void)
{
    return dmabuf && process_wayland.wl_subcompositor && process_wayland.wp_viewporter;
}

static void effects_manager_native_environment(void *data, struct wex_window_manager_v1 *manager,
                                               const char *socket, const char *xdisplay)
{
}

static void effects_manager_frame(void *data, struct wex_window_manager_v1 *manager, uint32_t frame,
                                  uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec)
{
}

static void effects_manager_shell_key(void *data, struct wex_window_manager_v1 *manager, uint32_t keysym,
                                      uint32_t modifiers, uint32_t state)
{
}

static const struct wex_window_manager_v1_listener effects_manager_listener =
{
    effects_manager_native_environment,
    effects_manager_frame,
    effects_manager_shell_key,
};

/* wex_surface_effects_v1 needs the manager at version 17; the driver's own manager stays at 11, so that processes
 * without layers do not receive the per-frame events of version 14. Called with layers_mutex held. */
static struct wex_window_manager_v1 *get_effects_manager(void)
{
    if (!effects_manager && process_wayland.wex_manager_version >= 17)
    {
        effects_manager = wl_registry_bind(process_wayland.wl_registry, process_wayland.wex_manager_id,
                                           &wex_window_manager_v1_interface, 17);
        if (effects_manager) wex_window_manager_v1_add_listener(effects_manager, &effects_manager_listener, NULL);
    }
    return effects_manager;
}

/* called with layers_mutex held */
static struct wayland_layer *find_layer(UINT id)
{
    struct wayland_layer *layer;
    LIST_FOR_EACH_ENTRY(layer, &layers, struct wayland_layer, entry) if (layer->id == id) return layer;
    return NULL;
}

static void feedback_finished(struct wp_presentation_feedback *feedback, UINT id, BOOL presented)
{
    struct wayland_layer *layer;

    pthread_mutex_lock(&layers_mutex);
    /* otherwise the layer is gone or attached another buffer, and destroyed the feedback itself */
    if ((layer = find_layer(id)) && layer->feedback == feedback)
    {
        TRACE("layer %u buffer %d %s\n", id, layer->feedback_buffer, presented ? "presented" : "discarded");
        if (presented) layer->presented = layer->feedback_buffer;
        layer->feedback = NULL;
        wp_presentation_feedback_destroy(feedback);
    }
    pthread_mutex_unlock(&layers_mutex);
}

static void feedback_sync_output(void *data, struct wp_presentation_feedback *feedback, struct wl_output *output)
{
}

static void feedback_presented(void *data, struct wp_presentation_feedback *feedback, uint32_t sec_hi,
                               uint32_t sec_lo, uint32_t nsec, uint32_t refresh, uint32_t seq_hi,
                               uint32_t seq_lo, uint32_t flags)
{
    feedback_finished(feedback, (UINT)(UINT_PTR)data, TRUE);
}

static void feedback_discarded(void *data, struct wp_presentation_feedback *feedback)
{
    feedback_finished(feedback, (UINT)(UINT_PTR)data, FALSE);
}

static const struct wp_presentation_feedback_listener feedback_listener =
{
    feedback_sync_output,
    feedback_presented,
    feedback_discarded,
};

/* the compositor no longer reads the buffer: the caller may draw into it again */
static void buffer_release(void *data, struct wl_buffer *buffer)
{
    UINT id = (UINT_PTR)data / MAX_LAYER_BUFFERS, index = (UINT_PTR)data % MAX_LAYER_BUFFERS;
    struct wayland_layer *layer;

    pthread_mutex_lock(&layers_mutex);
    if ((layer = find_layer(id)) && index < layer->buffer_count && layer->buffers[index] == buffer)
        layer->busy &= ~(1u << index);
    pthread_mutex_unlock(&layers_mutex);
}

static const struct wl_buffer_listener buffer_listener =
{
    buffer_release,
};

static void layer_destroy_buffers(struct wayland_layer *layer)
{
    UINT i;
    for (i = 0; i < layer->buffer_count; i++) wl_buffer_destroy(layer->buffers[i]);
    layer->buffer_count = 0;
    layer->busy = 0;
}

static void layer_detach(struct wayland_layer *layer)
{
    if (layer->wl_subsurface)
    {
        wl_subsurface_destroy(layer->wl_subsurface);
        wayland_stack_changed();
    }
    layer->wl_subsurface = NULL;
    layer->parent = NULL;
    if (layer->attached != -1) layer->attached = LAYER_STALE;
}

void *wayland_layer_create(HWND hwnd)
{
    struct wex_window_manager_v1 *manager;
    struct wayland_layer *layer;
    struct wl_region *empty;

    if (!(layer = calloc(1, sizeof(*layer)))) return NULL;
    layer->hwnd = hwnd;
    layer->attached = layer->presented = layer->feedback_buffer = -1;

    if (!(layer->wl_surface = wl_compositor_create_surface(process_wayland.wl_compositor))) goto failed;
    if (!(layer->wp_viewport = wp_viewporter_get_viewport(process_wayland.wp_viewporter, layer->wl_surface)))
        goto failed;
    /* layers draw only: input goes to the window below, as for client surfaces */
    if ((empty = wl_compositor_create_region(process_wayland.wl_compositor)))
    {
        wl_surface_set_input_region(layer->wl_surface, empty);
        wl_region_destroy(empty);
    }
    if (process_wayland.wp_alpha_modifier_v1)
        layer->alpha = wp_alpha_modifier_v1_get_surface(process_wayland.wp_alpha_modifier_v1, layer->wl_surface);

    pthread_mutex_lock(&layers_mutex);
    if ((manager = get_effects_manager()))
        layer->effects = wex_window_manager_v1_get_surface_effects(manager, layer->wl_surface);
    layer->id = next_layer_id++;
    list_add_tail(&layers, &layer->entry);
    pthread_mutex_unlock(&layers_mutex);

    TRACE("hwnd %p layer %u surface %p alpha %p effects %p\n", hwnd, layer->id, layer->wl_surface,
          layer->alpha, layer->effects);
    return layer;

failed:
    ERR("Failed to create a layer surface for hwnd %p\n", hwnd);
    if (layer->wp_viewport) wp_viewport_destroy(layer->wp_viewport);
    if (layer->wl_surface) wl_surface_destroy(layer->wl_surface);
    free(layer);
    return NULL;
}

void wayland_layer_destroy(void *data)
{
    struct wayland_layer *layer = data;

    TRACE("layer %u\n", layer->id);

    pthread_mutex_lock(&layers_mutex);
    list_remove(&layer->entry);
    if (layer->feedback) wp_presentation_feedback_destroy(layer->feedback);
    if (layer->effects) wex_surface_effects_v1_destroy(layer->effects);
    if (layer->alpha) wp_alpha_modifier_surface_v1_destroy(layer->alpha);
    wp_viewport_destroy(layer->wp_viewport);
    layer_detach(layer);
    wl_surface_destroy(layer->wl_surface);
    layer_destroy_buffers(layer);
    pthread_mutex_unlock(&layers_mutex);
    wl_display_flush(process_wayland.wl_display);
    free(layer);
}

/* a window surface is about to be destroyed: its layer subsurfaces would become inert, the next commit makes new ones */
void wayland_layers_detach(struct wl_surface *parent)
{
    struct wayland_layer *layer;

    pthread_mutex_lock(&layers_mutex);
    LIST_FOR_EACH_ENTRY(layer, &layers, struct wayland_layer, entry)
        if (layer->parent == parent) layer_detach(layer);
    pthread_mutex_unlock(&layers_mutex);
}

/* the DComp target is gone: destroying the subsurface unmaps the layer at once, and its buffers are not needed any
 * more; the layer itself stays until wglDestroyLayerWINE */
void wayland_layers_window_destroyed(HWND hwnd)
{
    struct wayland_layer *layer;
    BOOL found = FALSE;

    pthread_mutex_lock(&layers_mutex);
    LIST_FOR_EACH_ENTRY(layer, &layers, struct wayland_layer, entry)
    {
        if (layer->hwnd != hwnd) continue;
        TRACE("hwnd %p layer %u\n", hwnd, layer->id);
        layer_detach(layer);
        layer_destroy_buffers(layer);
        found = TRUE;
    }
    pthread_mutex_unlock(&layers_mutex);
    if (found) wl_display_flush(process_wayland.wl_display);
}

struct dmabuf_import
{
    struct wl_buffer *buffer;
    BOOL done;
};

static void params_handle_created(void *data, struct zwp_linux_buffer_params_v1 *params, struct wl_buffer *buffer)
{
    struct dmabuf_import *import = data;
    import->buffer = buffer;
    import->done = TRUE;
}

static void params_handle_failed(void *data, struct zwp_linux_buffer_params_v1 *params)
{
    struct dmabuf_import *import = data;
    import->done = TRUE;
}

static const struct zwp_linux_buffer_params_v1_listener params_listener =
{
    params_handle_created,
    params_handle_failed,
};

/* called with layers_mutex held */
static BOOL dmabuf_supported(uint32_t format, uint64_t modifier)
{
    UINT i;
    for (i = 0; i < dmabuf_modifier_count; i++)
        if (dmabuf_modifiers[i].format == format && dmabuf_modifiers[i].modifier == modifier) return TRUE;
    return FALSE;
}

#define FOURCC(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

/* the X variant of a format: the same layout with the alpha bits ignored, 0 when there is none */
static uint32_t opaque_format(uint32_t format)
{
    static const uint32_t variants[][2] =
    {
        {FOURCC('A','R','2','4'), FOURCC('X','R','2','4')},
        {FOURCC('A','B','2','4'), FOURCC('X','B','2','4')},
        {FOURCC('R','A','2','4'), FOURCC('R','X','2','4')},
        {FOURCC('B','A','2','4'), FOURCC('B','X','2','4')},
        {FOURCC('A','R','3','0'), FOURCC('X','R','3','0')},
        {FOURCC('A','B','3','0'), FOURCC('X','B','3','0')},
        {FOURCC('A','R','4','H'), FOURCC('X','R','4','H')},
        {FOURCC('A','B','4','H'), FOURCC('X','B','4','H')},
    };
    UINT i;

    for (i = 0; i < ARRAY_SIZE(variants); i++)
        if (variants[i][0] == format || variants[i][1] == format) return variants[i][1];
    return 0;
}

/* the asynchronous create: a buffer the compositor refuses is reported, not a protocol error */
static struct wl_buffer *import_dmabuf(struct wl_event_queue *queue, const struct opengl_layer_buffer *desc,
                                       uint32_t format, SIZE size)
{
    struct dmabuf_import import = {0};
    struct zwp_linux_buffer_params_v1 *params;
    struct zwp_linux_dmabuf_v1 *wrapper;

    if (!(wrapper = wl_proxy_create_wrapper(dmabuf))) return NULL;
    wl_proxy_set_queue((struct wl_proxy *)wrapper, queue);
    params = zwp_linux_dmabuf_v1_create_params(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    if (!params) return NULL;

    zwp_linux_buffer_params_v1_add_listener(params, &params_listener, &import);
    zwp_linux_buffer_params_v1_add(params, desc->fd, 0, desc->offset, desc->stride,
                                   desc->modifier >> 32, desc->modifier & 0xffffffff);
    zwp_linux_buffer_params_v1_create(params, size.cx, size.cy, format, 0);
    while (!import.done && wl_display_roundtrip_queue(process_wayland.wl_display, queue) != -1) continue;
    zwp_linux_buffer_params_v1_destroy(params);

    /* release events go to the process queue */
    if (import.buffer) wl_proxy_set_queue((struct wl_proxy *)import.buffer, process_wayland.wl_event_queue);
    return import.buffer;
}

BOOL wayland_layer_set_buffers(void *data, UINT count, const struct opengl_layer_buffer *buffers, SIZE size,
                               BOOL opaque)
{
    struct wl_buffer *imported[MAX_LAYER_BUFFERS];
    uint32_t formats[MAX_LAYER_BUFFERS];
    struct wayland_layer *layer = data;
    struct wl_event_queue *queue;
    BOOL supported = TRUE, by_region = FALSE;
    UINT i, j;

    TRACE("layer %u count %u size %dx%d opaque %u\n", layer->id, count, (int)size.cx, (int)size.cy, opaque);

    if (count > MAX_LAYER_BUFFERS) return FALSE;

    pthread_mutex_lock(&layers_mutex);
    for (i = 0; i < count; i++)
    {
        uint32_t x_format = opaque ? opaque_format(buffers[i].format) : 0;

        /* an opaque set is the same memory imported with the X format, when the compositor lists it */
        formats[i] = buffers[i].format;
        if (x_format && dmabuf_supported(x_format, buffers[i].modifier)) formats[i] = x_format;
        /* else wexcomp: its scene draws the part of a surface its opaque region covers without blending
         * (scene_entry_render, blend mode NONE), so the alpha bits are ignored while the layer is fully opaque
         * and not rounded; WGL_LAYER_EFFECTS_WINE drops opacity and corners for such a set */
        else if (opaque && process_wayland.wex_manager_version) by_region = TRUE;
        else if (opaque) supported = FALSE;
        supported = supported && dmabuf_supported(formats[i], buffers[i].modifier);
    }
    pthread_mutex_unlock(&layers_mutex);

    i = 0;
    if (supported && (queue = wl_display_create_queue(process_wayland.wl_display)))
    {
        for (; i < count; i++) if (!(imported[i] = import_dmabuf(queue, buffers + i, formats[i], size))) break;
        wl_display_dispatch_queue_pending(process_wayland.wl_display, queue);
        wl_event_queue_destroy(queue);
    }

    if (i < count)
    {
        static LONG once;
        if (!InterlockedExchange(&once, 1))
            WARN("Failed to import buffer format %#x as %#x modifier %#jx (listed %u), layers fall back\n",
                 buffers[i].format, formats[i], (uintmax_t)buffers[i].modifier, supported);
        for (j = 0; j < i; j++) wl_buffer_destroy(imported[j]);
        return FALSE;
    }

    pthread_mutex_lock(&layers_mutex);
    /* the attached buffer keeps showing until the next commit attaches one of the new set, or NULL */
    layer_destroy_buffers(layer);
    memcpy(layer->buffers, imported, count * sizeof(*imported));
    for (i = 0; i < count; i++)
        wl_buffer_add_listener(imported[i], &buffer_listener, (void *)(UINT_PTR)(layer->id * MAX_LAYER_BUFFERS + i));
    layer->buffer_count = count;
    layer->size = size;
    layer->opaque = opaque;
    layer->opaque_by_region = by_region;
    if (layer->attached != -1) layer->attached = LAYER_STALE;
    pthread_mutex_unlock(&layers_mutex);
    TRACE("layer %u imported as %#x%s\n", layer->id, formats[0], by_region ? ", opaque by its opaque region" : "");
    return TRUE;
}

/* called with layers_mutex held */
static void layer_apply(struct wayland_layer *layer, struct wayland_surface *surface,
                        const struct opengl_layer_state *state, struct wl_surface *below)
{
    RECT rect = map_rect_to_surface(surface, state->rect), source = state->source;
    BOOL attach, opaque;

    if (state->buffer < 0 || state->buffer >= (int)layer->buffer_count || IsRectEmpty(&rect))
    {
        if (layer->attached != -1) wl_surface_attach(layer->wl_surface, NULL, 0, 0);
        layer->attached = -1;
        wl_surface_commit(layer->wl_surface);
        return;
    }

    wl_subsurface_set_position(layer->wl_subsurface, rect.left, rect.top);
    wl_subsurface_place_above(layer->wl_subsurface, below);

    /* the source must lie inside the buffer, or the commit is a protocol error */
    source.right = min(source.right, layer->size.cx);
    source.bottom = min(source.bottom, layer->size.cy);
    if (IsRectEmpty(&source) || (!source.left && !source.top && source.right == layer->size.cx &&
                                 source.bottom == layer->size.cy))
        wp_viewport_set_source(layer->wp_viewport, wl_fixed_from_int(-1), wl_fixed_from_int(-1),
                               wl_fixed_from_int(-1), wl_fixed_from_int(-1));
    else
        wp_viewport_set_source(layer->wp_viewport, wl_fixed_from_int(source.left), wl_fixed_from_int(source.top),
                               wl_fixed_from_int(source.right - source.left),
                               wl_fixed_from_int(source.bottom - source.top));
    wp_viewport_set_destination(layer->wp_viewport, rect.right - rect.left, rect.bottom - rect.top);

    if (layer->alpha)
        wp_alpha_modifier_surface_v1_set_multiplier(layer->alpha,
                                                    (uint64_t)min(state->opacity, 65535) * UINT32_MAX / 65535);
    else if (state->opacity < 65535)
        WARN("layer %u: no wp_alpha_modifier_v1, opacity %u ignored\n", layer->id, state->opacity);

    if (layer->effects)
    {
        UINT radius = state->corner_radius ? max(1, (UINT)round(state->corner_radius / surface->window.scale)) : 0;
        wex_surface_effects_v1_set_corner_radius(layer->effects, radius, radius ? state->corner_mask : 0);
        wex_surface_effects_v1_set_filter(layer->effects, state->filter ? WEX_SURFACE_EFFECTS_V1_FILTER_NEAREST
                                                                        : WEX_SURFACE_EFFECTS_V1_FILTER_LINEAR);
    }
    else if (state->corner_radius || state->filter)
        WARN("layer %u: no wex_surface_effects_v1, radius %u filter %u ignored\n", layer->id,
             state->corner_radius, state->filter);

    /* an opaque layer lets the compositor skip blending and what is below it, unless it is translucent or rounded */
    opaque = layer->opaque && state->opacity == 65535 && !state->corner_radius;
    if (layer->opaque_by_region && !opaque)
    {
        static LONG once;
        if (!InterlockedExchange(&once, 1))
            WARN("layer %u: opacity %u radius %u on an opaque set kept in its alpha format, its alpha shows\n",
                 layer->id, state->opacity, state->corner_radius);
    }
    if (opaque != layer->opaque_region)
    {
        struct wl_region *region = NULL;

        if (opaque && (region = wl_compositor_create_region(process_wayland.wl_compositor)))
            wl_region_add(region, 0, 0, INT32_MAX, INT32_MAX); /* clipped to the surface */
        wl_surface_set_opaque_region(layer->wl_surface, region);
        if (region) wl_region_destroy(region);
        layer->opaque_region = region != NULL;
    }

    attach = layer->attached != state->buffer || layer->show_count != state->show_count;
    if (attach)
    {
        wl_surface_attach(layer->wl_surface, layer->buffers[state->buffer], 0, 0);
        wl_surface_damage_buffer(layer->wl_surface, 0, 0, INT32_MAX, INT32_MAX);
        layer->busy |= 1u << state->buffer;
        if (layer->feedback) wp_presentation_feedback_destroy(layer->feedback);
        layer->feedback = NULL;
        if (presentation && (layer->feedback = wp_presentation_feedback(presentation, layer->wl_surface)))
            wp_presentation_feedback_add_listener(layer->feedback, &feedback_listener, (void *)(UINT_PTR)layer->id);
        layer->feedback_buffer = state->buffer;
        layer->attached = state->buffer;
        layer->show_count = state->show_count;
    }
    /* cached until the parent's commit: the subsurface is synchronized */
    wl_surface_commit(layer->wl_surface);
}

/* The layers of target that are subsurfaces of parent, in the z order of their last commit: wayland_surface_restack_subsurfaces
 * puts them directly above the target's client surface, where wayland_layer_commit placed them (BINT-22). */
void wayland_layers_stack(HWND target, struct wl_surface *parent,
                          void (*add)(void *context, struct wl_surface *wl_surface, struct wl_subsurface *wl_subsurface),
                          void *context)
{
    struct wayland_layer *layer, **found = NULL;
    UINT i, j, count = 0;

    pthread_mutex_lock(&layers_mutex);
    LIST_FOR_EACH_ENTRY(layer, &layers, struct wayland_layer, entry)
        if (layer->hwnd == target && layer->parent == parent && layer->wl_subsurface) count++;
    if (count && (found = malloc(count * sizeof(*found))))
    {
        count = 0;
        LIST_FOR_EACH_ENTRY(layer, &layers, struct wayland_layer, entry)
        {
            if (layer->hwnd != target || layer->parent != parent || !layer->wl_subsurface) continue;
            for (i = count; i && found[i - 1]->order > layer->order; i--) found[i] = found[i - 1];
            found[i] = layer;
            count++;
        }
        for (j = 0; j < count; j++) add(context, found[j]->wl_surface, found[j]->wl_subsurface);
        free(found);
    }
    pthread_mutex_unlock(&layers_mutex);
}

BOOL wayland_layer_commit(HWND toplevel, UINT count, void **layers, const struct opengl_layer_state *states)
{
    struct wayland_client_surface *client;
    struct wayland_win_data *data, *target;
    struct wayland_surface *surface;
    struct wl_surface **targets;
    UINT i, j;

    TRACE("toplevel %p count %u\n", toplevel, count);

    if (!(targets = calloc(max(count, 1), sizeof(*targets)))) return FALSE;
    if (!(data = wayland_win_data_get(toplevel))) goto failed;
    if (!(surface = data->wayland_surface) || !surface->wl_surface)
    {
        wayland_win_data_release(data);
        goto failed;
    }

    /* each layer goes above its target's client surface (its swapchain, when it has one), else above the window
     * surface; win_data_mutex is recursive, and is taken before layers_mutex. The hwnd never changes. */
    for (i = 0; i < count; i++)
    {
        targets[i] = surface->wl_surface;
        if (!(target = wayland_win_data_get(((struct wayland_layer *)layers[i])->hwnd))) continue;
        if ((client = target->client_surface) && client->toplevel == toplevel && client->wl_subsurface)
            targets[i] = client->wl_surface;
        wayland_win_data_release(target);
    }

    pthread_mutex_lock(&layers_mutex);
    for (i = 0; i < count; i++)
    {
        struct wayland_layer *layer = layers[i];
        struct wl_surface *below = targets[i];

        /* layers of one target stack in z order above its surface; different targets keep their own order */
        for (j = i; j--;)
        {
            struct wayland_layer *other = layers[j];
            if (other->hwnd != layer->hwnd || other->parent != surface->wl_surface) continue;
            below = other->wl_surface;
            break;
        }

        if (layer->parent != surface->wl_surface)
        {
            layer_detach(layer);
            /* a new subsurface is synchronized: its state applies with the parent's */
            if (!(layer->wl_subsurface = wl_subcompositor_get_subsurface(process_wayland.wl_subcompositor,
                                                                         layer->wl_surface, surface->wl_surface)))
                continue;
            layer->parent = surface->wl_surface;
            wayland_stack_changed();
        }
        if (layer->order != i) wayland_stack_changed();
        layer->order = i;
        layer_apply(layer, surface, states + i, below);
    }
    pthread_mutex_unlock(&layers_mutex);

    /* DComp's Commit: the window surface's commit applies every layer at once */
    wayland_surface_ensure_contents(surface);
    if (surface->processing.serial && surface->processing.processed) wayland_surface_reconfigure(surface);
    wl_surface_commit(surface->wl_surface);
    wl_display_flush(process_wayland.wl_display);

    wayland_win_data_release(data);
    free(targets);
    return TRUE;

failed:
    free(targets);
    return FALSE;
}

BOOL wayland_layer_query(void *data, unsigned int attribute, int *value)
{
    struct wayland_layer *layer = data;
    BOOL ret = TRUE;

    pthread_mutex_lock(&layers_mutex);
    switch (attribute)
    {
    case WGL_LAYER_PRESENTED_BUFFER_WINE:
        /* from wp_presentation feedback: on screen, not just committed */
        if ((ret = presentation != NULL)) *value = layer->presented;
        break;
    case WGL_LAYER_RELEASED_BUFFERS_WINE:
        /* bit i: the compositor does not read buffer i, so it may be drawn into */
        *value = ((1u << layer->buffer_count) - 1) & ~layer->busy;
        break;
    case WGL_LAYER_EFFECTS_WINE:
        /* 1: opacity, 2: rounded corners, 4: nearest filtering */
        *value = (layer->alpha ? 1 : 0) | (layer->effects ? 6 : 0);
        /* an opaque set in its alpha format is opaque only through its opaque region: full opacity, no corners */
        if (layer->opaque_by_region) *value &= ~3;
        break;
    default:
        ret = FALSE;
        break;
    }
    pthread_mutex_unlock(&layers_mutex);
    return ret;
}
