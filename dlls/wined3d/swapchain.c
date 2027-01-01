/*
 * Copyright 2002-2003 Jason Edmeades
 * Copyright 2002-2003 Raphael Junqueira
 * Copyright 2005 Oliver Stieber
 * Copyright 2007-2008 Stefan Dösinger for CodeWeavers
 * Copyright 2011 Henri Verbeet for CodeWeavers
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

#include "wined3d_private.h"
#include "wined3d_gl.h"
#include "wined3d_vk.h"
#include "wine/dcomp_underlay.h"
#include "wine/experimental.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d);
WINE_DECLARE_DEBUG_CHANNEL(d3d_perf);
WINE_DECLARE_DEBUG_CHANNEL(dcomplayers);

/* Retained composition frames are independent of rotating back buffers and
 * of the lifetime of their producing swapchains. Only the device CS accesses
 * pixels; scene publication drains that CS before replacing frame references. */
struct wined3d_dcomp_frame
{
    unsigned int refcount, width, height;
    UINT64 presents;                    /* how often its swapchain has presented, under wined3d_mutex */
    uint32_t *pixels;
    struct wined3d_texture *gpu_texture;
    BOOL gpu_valid;
    BOOL surface;                       /* a composition surface's snapshot (wined3d_dcomp_frame_create_from_texture) */
    UINT64 gpu_captures, cpu_readbacks;
    /* WINE_EXPERIMENTAL=dcomplayers: the producer's back buffers as a compositor layer (WGL_WINE_layer) */
    struct wined3d_swapchain *owner;    /* the producing swapchain, NULL once it is destroyed */
    DWORD shown_tick;                   /* the last time a buffer was shown (GetTickCount) */
    BOOL presented;                     /* the producer presented, so its last back buffer holds a frame */
    BOOL layer_failed;                  /* export or import failed: composed as before for the producer's life */
    GLuint layer;
    HWND layer_hwnd;
    GLuint layer_textures[8];           /* the exported texture names, by buffer index */
    unsigned int layer_count, layer_width, layer_height;
    GLint layer_effects, layer_buffer;
    BOOL layer_opaque;                  /* the buffers were imported opaque (DXGI_ALPHA_MODE_IGNORE) */
    /* A composition surface's two snapshot frames, paired (struct dcomp_pair): one layer with the two textures as its
     * buffers. The layer fields above, in the pair's own frame, belong to the pair. */
    struct dcomp_pair *pair;            /* NULL, or published (release) under wined3d_mutex; the CS reads it once */
    unsigned int pair_index;            /* 0 or 1: the frame's buffer in the pair's layer */
    struct wined3d_swapchain *home;     /* the swap chain a surface frame was made for */
    struct wined3d_texture *pair_textures[2];   /* in the pair's frame: the buffers */
    BOOL (WINAPI *layer_query)(GLuint, GLenum, GLint *);
};

struct dcomp_pair
{
    unsigned int refcount;                      /* one per paired frame; under wined3d_mutex */
    struct list entry;                          /* in the swap chain's dcomp_pairs */
    struct wined3d_swapchain *swapchain;        /* NULL once the swap chain is destroyed (its layer is gone then) */
    struct wined3d_dcomp_frame *frames[2];      /* weak, under wined3d_mutex */
    struct wined3d_dcomp_frame host;            /* the layer's state: only the layer fields and the buffers are used */
};

static BOOL dcomp_layers_enabled(void)
{
    static LONG enabled = -1;

    if (enabled < 0) enabled = __wine_experimental_enabled(L"dcomplayers");
    return enabled;
}

/* On the CS thread: the swap chain is going away. */
static void dcomp_pair_layer_destroy_object(void *object)
{
    struct dcomp_pair *pair = object;
    struct wined3d_context *context = context_acquire(pair->swapchain->device, NULL, 0);
    const struct wined3d_gl_info *gl_info = wined3d_context_gl(context)->gl_info;

    GL_EXTCALL(wglDestroyLayerWINE(pair->host.layer));
    context_release(context);
    pair->host.layer = 0;
}

/* On the CS thread, which the layer calls dispatch through: the last reference to a pair is gone (queued behind every
 * present that shows it). The textures the frames released go after it. */
static void dcomp_pair_free_object(void *object)
{
    struct dcomp_pair *pair = object;

    if (pair->host.layer)
    {
        struct wined3d_context *context = context_acquire(pair->swapchain->device, NULL, 0);
        const struct wined3d_gl_info *gl_info = wined3d_context_gl(context)->gl_info;

        struct wined3d_swapchain *swapchain = pair->swapchain;
        unsigned int i;

        GL_EXTCALL(wglDestroyLayerWINE(pair->host.layer));
        context_release(context);
        for (i = 0; i < swapchain->dcomp_shown_count; ++i)
        {
            if (swapchain->dcomp_shown_layers[i] != pair->host.layer) continue;
            swapchain->dcomp_shown_layers[i] = swapchain->dcomp_shown_layers[--swapchain->dcomp_shown_count];
            break;
        }
    }
    free(pair);
}

/* Under wined3d_mutex. */
static void dcomp_pair_unref(struct dcomp_pair *pair)
{
    if (--pair->refcount) return;
    list_remove(&pair->entry);
    /* always through the CS: a present in flight may have just made the layer */
    if (pair->swapchain)
        wined3d_cs_destroy_object(pair->swapchain->device->cs, dcomp_pair_free_object, pair);
    else
        free(pair);
}

/* Under wined3d_mutex. Either frame going away unpairs both: the layer's buffers include its texture. */
static void dcomp_frame_unpair(struct wined3d_dcomp_frame *frame)
{
    struct dcomp_pair *pair = frame->pair;
    struct wined3d_dcomp_frame *other;

    if (!pair) return;
    pair->frames[frame->pair_index] = NULL;
    frame->pair = NULL;
    if ((other = pair->frames[!frame->pair_index]))
    {
        pair->frames[!frame->pair_index] = NULL;
        WritePointerRelease((void **)&other->pair, NULL);
        dcomp_pair_unref(pair);
    }
    dcomp_pair_unref(pair);
}

static void dcomp_frame_release(struct wined3d_dcomp_frame *frame)
{
    if (frame && !--frame->refcount)
    {
        dcomp_frame_unpair(frame);
        if (frame->gpu_texture) wined3d_texture_decref(frame->gpu_texture);
        free(frame->pixels);
        free(frame);
    }
}

/* CS thread: a producer's frame, published with a release store by the application side (C, claim 5). */
static struct wined3d_dcomp_frame *dcomp_cs_frame(struct wined3d_swapchain *swapchain)
{
    return ReadPointerAcquire((void **)&swapchain->dcomp_frame);
}

static void dcomp_scene_cleanup(struct wined3d_dcomp_target_scene *scene)
{
    unsigned int i;
    for (i = 0; i < scene->layer_count; ++i)
        dcomp_frame_release(scene->layers[i].frame);
    memset(scene, 0, sizeof(*scene));
}

struct wined3d_dcomp_background
{
    unsigned int refcount, width, height;
    HBITMAP bitmap;
    uint32_t *pixels;
    BOOL from_parent;   /* a child island without a redirection bitmap: the parent's pixels under it */
};

static void dcomp_background_release(struct wined3d_dcomp_background *background)
{
    if (background && !--background->refcount)
    {
        DeleteObject(background->bitmap);
        free(background);
    }
}

/* Scene publication without command-stream drains (WineExplorer docs/DCOMP_SURFACE_FRAMES.md, C).
 *
 * The CS reads the published scene from swapchain->target_scene, composite_texture and dcomp_background when a
 * present runs. Those fields are replaced only on the CS thread, in queue order, by dcomp_scene_apply: a present
 * queued after a publication sees the new scene, one queued before sees the old one. The replaced scene goes back to
 * the application side on the swap chain's retired list, and only a thread holding wined3d_mutex releases it
 * (dcomp_scene_collect); its textures are then destroyed in queue order like any WineD3D resource. Frame and
 * background reference counts change only under wined3d_mutex. */
struct wined3d_dcomp_scene_update
{
    struct list entry;
    struct wined3d_swapchain *swapchain;
    struct wined3d_dcomp_target_scene scene;
    struct wined3d_texture *surface;
    struct wined3d_dcomp_background *background;
    BOOL has_scene;
    BOOL layered;   /* the target window was shown as layered when the scene was published (dcomp_window_layered) */
};

/* Scenes per swap chain besides the one the CS shows: queued, or retired and not yet collected. */
#define DCOMP_MAX_PENDING_SCENES 2

static BOOL dcomp_drain_mode(void)
{
    static LONG drain = -1;

    if (drain < 0)
    {
        const char *value = getenv("WINE_DCOMP_DRAIN");
        drain = value && *value == '1';
        if (drain) FIXME("WINE_DCOMP_DRAIN=1: scene publication drains the command stream.\n");
    }
    return drain;
}

/* Under wined3d_mutex. A drain on the scene paths, counted for the tests (no drain per Commit after warm-up). */
static void dcomp_scene_drain(struct wined3d_swapchain *swapchain)
{
    ++swapchain->dcomp_scene_drains;
    wined3d_cs_finish(swapchain->device->cs, WINED3D_CS_QUEUE_DEFAULT);
}

/* dcomp_gpu_scene's layer rule without its window check (no win32u call on the CS here) */
static BOOL dcomp_census_narrow(const struct wined3d_dcomp_target_scene *scene)
{
    BOOL content = FALSE;
    unsigned int i;

    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        if (layer->opacity != 1.0f || layer->has_clip) return FALSE;
        if (!layer->frame && !layer->swapchain) continue;
        if (!layer->ignore_alpha || layer->m11 != 1.0f || layer->m22 != 1.0f
                || layer->m12 != 0.0f || layer->m21 != 0.0f
                || floorf(layer->m31) != layer->m31 || floorf(layer->m32) != layer->m32)
            return FALSE;
        content = TRUE;
    }
    return content;
}

/* CS thread, +dcomplayers: the features of a scene the CS takes, for the census of the GPU route (WineExplorer
 * docs/DCOMP_GPU_SCENE.md, D0). Plain data only: no win32u calls. A layer B is a descendant of A when
 * A < B < A.subtree_end. */
static void dcomp_scene_census(const struct wined3d_swapchain *swapchain, const struct wined3d_dcomp_target_scene *scene)
{
    unsigned int i, j, content = 0, soft = 0, clips = 0, rounded = 0, max_clip_depth = 0, groups = 0, max_group_depth = 0;
    unsigned int multiply = 0, faded = 0, bilinear = 0, opaque = 0, transformed = 0, fractional = 0, gpu = 0, cpu = 0;
    unsigned int swapchains = 0, invalid = 0;

    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        unsigned int clip_depth = 0, group_depth = 0, leaves = 0;

        if (layer->frame)
        {
            ++content;
            if (layer->frame->gpu_valid) ++gpu;
            else if (layer->frame->pixels) ++cpu;
        }
        else if (layer->swapchain) ++swapchains;
        soft += !!layer->soft_border;
        if (layer->has_clip)
        {
            ++clips;
            if (layer->radius_tl_x > 0.0f || layer->radius_tl_y > 0.0f || layer->radius_tr_x > 0.0f
                    || layer->radius_tr_y > 0.0f || layer->radius_bl_x > 0.0f || layer->radius_bl_y > 0.0f
                    || layer->radius_br_x > 0.0f || layer->radius_br_y > 0.0f)
                ++rounded;
        }
        multiply += !!layer->opacity_mode;
        faded += layer->opacity != 1.0f;
        bilinear += !!layer->interpolation_mode;
        opaque += !!layer->ignore_alpha;
        if (!isfinite(layer->m11) || !isfinite(layer->m12) || !isfinite(layer->m21) || !isfinite(layer->m22)
                || !isfinite(layer->m31) || !isfinite(layer->m32))
            ++invalid;
        else if (layer->m12 != 0.0f || layer->m21 != 0.0f || layer->m11 != 1.0f || layer->m22 != 1.0f)
            ++transformed;
        else if (floorf(layer->m31) != layer->m31 || floorf(layer->m32) != layer->m32)
            ++fractional;

        /* this layer and its ancestors: clips that apply, and isolated groups that need a temporary */
        for (j = 0; j <= i; ++j)
        {
            const struct wined3d_dcomp_layer *a = &scene->layers[j];
            if (j != i && !(i < a->subtree_end)) continue;
            if (a->has_clip) ++clip_depth;
        }
        for (j = i; j < layer->subtree_end && j < scene->layer_count; ++j)
            if (scene->layers[j].frame || scene->layers[j].swapchain) ++leaves;
        if (!layer->opacity_mode && layer->opacity < 1.0f && leaves > 1)
        {
            ++groups;
            for (j = 0; j <= i; ++j)
            {
                const struct wined3d_dcomp_layer *a = &scene->layers[j];
                unsigned int k, a_leaves = 0;
                if (j != i && !(i < a->subtree_end)) continue;
                if (a->opacity_mode || a->opacity >= 1.0f) continue;
                for (k = j; k < a->subtree_end && k < scene->layer_count; ++k)
                    if (scene->layers[k].frame || scene->layers[k].swapchain) ++a_leaves;
                if (a_leaves > 1) ++group_depth;
            }
        }
        max_clip_depth = max(max_clip_depth, clip_depth);
        max_group_depth = max(max_group_depth, group_depth);
    }
    TRACE_(dcomplayers)("Census: swapchain %p window %p layers %u content %u (gpu %u cpu %u swapchains %u) soft %u "
            "clips %u rounded %u clip_depth %u groups %u group_depth %u multiply %u faded %u bilinear %u opaque %u "
            "transformed %u fractional %u invalid %u narrow_gl %d.\n", swapchain, scene->target_hwnd,
            scene->layer_count, content, gpu, cpu, swapchains, soft, clips, rounded, max_clip_depth, groups,
            max_group_depth, multiply, faded, bilinear, opaque, transformed, fractional, invalid,
            dcomp_census_narrow(scene));
}

/* CS thread. */
static void dcomp_scene_apply(void *object)
{
    struct wined3d_dcomp_scene_update *update = object;
    struct wined3d_swapchain *swapchain = update->swapchain;
    struct wined3d_texture *surface = swapchain->composite_texture;
    struct wined3d_dcomp_background *background = swapchain->dcomp_background;
    BOOL has_scene = swapchain->has_target_scene;
    unsigned int i;

    /* swap in place: the scenes are large, and only the layers in use are copied */
    for (i = 0; i < max(update->scene.layer_count, swapchain->target_scene.layer_count); ++i)
    {
        struct wined3d_dcomp_layer layer = swapchain->target_scene.layers[i];
        swapchain->target_scene.layers[i] = update->scene.layers[i];
        update->scene.layers[i] = layer;
    }
    i = swapchain->target_scene.layer_count;
    swapchain->target_scene.layer_count = update->scene.layer_count;
    update->scene.layer_count = i;
    {
        HWND hwnd = swapchain->target_scene.target_hwnd;
        swapchain->target_scene.target_hwnd = update->scene.target_hwnd;
        update->scene.target_hwnd = hwnd;
    }
    swapchain->composite_texture = update->surface;
    swapchain->dcomp_background = update->background;
    swapchain->has_target_scene = update->has_scene;
    swapchain->dcomp_target_layered = update->layered;
    update->surface = surface;
    update->background = background;
    update->has_scene = has_scene;
    if (swapchain->has_target_scene && TRACE_ON(dcomplayers))
        dcomp_scene_census(swapchain, &swapchain->target_scene);

    AcquireSRWLockExclusive(&swapchain->dcomp_retired_lock);
    list_add_tail(&swapchain->dcomp_retired, &update->entry);
    ReleaseSRWLockExclusive(&swapchain->dcomp_retired_lock);
    SetEvent(swapchain->dcomp_retired_event);
}

/* Under wined3d_mutex: releases the scenes the CS has handed back. */
static void dcomp_scene_collect(struct wined3d_swapchain *swapchain)
{
    struct wined3d_dcomp_scene_update *update, *next;
    struct list retired;

    list_init(&retired);
    AcquireSRWLockExclusive(&swapchain->dcomp_retired_lock);
    list_move_tail(&retired, &swapchain->dcomp_retired);
    ReleaseSRWLockExclusive(&swapchain->dcomp_retired_lock);
    LIST_FOR_EACH_ENTRY_SAFE(update, next, &retired, struct wined3d_dcomp_scene_update, entry)
    {
        list_remove(&update->entry);
        dcomp_scene_cleanup(&update->scene);
        if (update->surface) wined3d_texture_decref(update->surface);
        dcomp_background_release(update->background);
        free(update);
        --swapchain->dcomp_scenes_pending;
    }
}

/* Under wined3d_mutex: room for one more queued scene. Collects first; if the CS is still too far behind, waits
 * until it has taken a queued scene (each apply sets the event), never for the whole queue. The CS does not need
 * wined3d_mutex to run, as for wined3d_cs_finish. */
static void dcomp_scene_reserve(struct wined3d_swapchain *swapchain)
{
    for (;;)
    {
        dcomp_scene_collect(swapchain);
        if (swapchain->dcomp_scenes_pending < DCOMP_MAX_PENDING_SCENES) return;
        ++swapchain->dcomp_scene_waits;
        WaitForSingleObject(swapchain->dcomp_retired_event, INFINITE);
    }
}

/* Whether a composition target window is shown as a layered window. On Windows a layered window without a
 * redirection bitmap (Chromium's DirectComposition child) shows its composition tree as a plain window does, also
 * after UpdateLayeredWindow, unless SetLayeredWindowAttributes applies a colour key or an alpha below 255. The
 * server's layered info, which GetLayeredWindowAttributes reads, is set only by SetLayeredWindowAttributes: never by
 * UpdateLayeredWindow, which fails once it is set. */
static BOOL dcomp_window_layered(HWND hwnd, DWORD ex_style)
{
    DWORD flags;
    COLORREF key;
    BYTE alpha;

    if (!(ex_style & WS_EX_LAYERED)) return FALSE;
    if (!(ex_style & WS_EX_NOREDIRECTIONBITMAP)) return TRUE;
    if (!GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags)) return FALSE;
    /* a child's alpha alone is applied to the tree (dcomp_child_window_alpha), that of a glass window by the compositor: both
     * are drawn as plain */
    if ((flags & (LWA_ALPHA | LWA_COLORKEY)) == LWA_ALPHA
            && ((GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD) || GetPropW(hwnd, WINE_DCOMP_ARGB_PROP))) return FALSE;
    return (flags & LWA_COLORKEY) || ((flags & LWA_ALPHA) && alpha != 0xff);
}

/* SetLayeredWindowAttributes alpha (without a colour key) on a child target without a redirection bitmap: Windows
 * multiplies the whole tree by it over the parent (host probe, BNPAD-20). Nothing composes a child window's alpha
 * on X, so the tree takes it. 0xff: none. */
static BYTE dcomp_child_window_alpha(HWND hwnd, DWORD ex_style)
{
    DWORD flags;
    COLORREF key;
    BYTE alpha;

    if ((ex_style & (WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP)) != (WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP))
        return 0xff;
    if (!(GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD)) return 0xff;
    if (!GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags)) return 0xff;
    return (flags & (LWA_ALPHA | LWA_COLORKEY)) == LWA_ALPHA ? alpha : 0xff;
}

/* The window alpha as an isolated (LAYER) root group around the whole tree, as Windows applies it once to the
 * composed window. With no room for another layer, the top-level layers take it instead: the same unless they
 * overlap. */
static void dcomp_scene_apply_window_alpha(struct wined3d_dcomp_target_scene *scene, BYTE alpha)
{
    unsigned int i, count = scene->layer_count;
    struct wined3d_dcomp_layer *root;

    if (alpha == 0xff || !count) return;
    if (count == WINED3D_DCOMP_MAX_LAYERS)
    {
        for (i = 0; i < count; i = scene->layers[i].subtree_end) scene->layers[i].opacity *= alpha / 255.0f;
        return;
    }
    memmove(&scene->layers[1], &scene->layers[0], count * sizeof(*scene->layers));
    for (i = 1; i <= count; ++i) ++scene->layers[i].subtree_end;
    root = &scene->layers[0];
    memset(root, 0, sizeof(*root));
    root->subtree_end = count + 1;
    root->m11 = root->m22 = 1.0f;
    root->opacity = alpha / 255.0f;
    root->opacity_mode = 0; /* DCOMPOSITION_OPACITY_MODE_LAYER */
    scene->layer_count = count + 1;
}

/* The scene as the CS gets it; the references in it stay the caller's until dcomp_scene_publish. */
static void dcomp_scene_fill(struct wined3d_dcomp_scene_update *update, const struct wined3d_dcomp_target_scene *scene)
{
    update->scene.target_hwnd = scene->target_hwnd;
    update->scene.layer_count = scene->layer_count;
    memcpy(update->scene.layers, scene->layers, scene->layer_count * sizeof(*scene->layers));
    /* read here, once per Commit, so the CS's GPU scene route makes no win32u call per present; so is a child's
     * window alpha, which the tree takes (BNPAD-20) */
    if (scene->target_hwnd)
    {
        DWORD ex_style = GetWindowLongW(scene->target_hwnd, GWL_EXSTYLE);

        update->layered = dcomp_window_layered(scene->target_hwnd, ex_style);
        dcomp_scene_apply_window_alpha(&update->scene, dcomp_child_window_alpha(scene->target_hwnd, ex_style));
    }
    else update->layered = FALSE;
}

/* How many frames the swapchains in the scene have presented. */
static UINT64 dcomp_scene_content(const struct wined3d_dcomp_target_scene *scene)
{
    UINT64 count = 0;
    unsigned int i;

    for (i = 0; i < scene->layer_count; ++i)
        if (scene->layers[i].frame) count += scene->layers[i].frame->presents;
    return count;
}

/* What decides, besides the scene, how a composition reaches the target's window. */
static unsigned int dcomp_scene_route(HWND target)
{
    HWND root = GetAncestor(target, GA_ROOT);

    return (GetPropW(root, WINE_DWM_ALPHA_PROP) ? 1 : 0) | (GetPropW(root, WINE_DWM_SHEET_PROP) ? 2 : 0)
            | (GetPropW(root, WINE_DWM_BACKDROP_PROP) ? 4 : 0) | HandleToULong(GetPropW(target, WINE_DCOMP_ARGB_PROP)) << 3;
}

/* Under wined3d_mutex. Whether the target shows the scene in update already: an application commits after each Present, mostly
 * without a change, and on Windows that costs nothing. The frames of app_scene are alive, its scene is the newest one the CS has
 * or gets. A composition surface gets another frame with each change; a swapchain keeps its frame and counts. What the
 * application paints under the scene asks for its own repaint (win32u, window_surface_flush). */
static BOOL dcomp_scene_shown(struct wined3d_swapchain *swapchain, const struct wined3d_dcomp_scene_update *update,
        const struct wined3d_texture *surface, const struct wined3d_dcomp_background *background)
{
    const struct wined3d_dcomp_target_scene *scene = &update->scene, *shown = &swapchain->app_scene;
    BOOL visible = IsWindowVisible(scene->target_hwnd), was_visible = swapchain->app_scene_visible;
    unsigned int route = dcomp_scene_route(scene->target_hwnd), old_route = swapchain->app_scene_route;

    swapchain->app_scene_visible = visible;
    swapchain->app_scene_route = route;
    return swapchain->app_has_scene && swapchain->app_scene_shown && visible && was_visible && route == old_route
            && surface && surface == swapchain->app_surface && background == swapchain->app_background
            && update->layered == swapchain->app_layered && swapchain->win_handle == scene->target_hwnd
            && scene->target_hwnd == shown->target_hwnd && scene->layer_count == shown->layer_count
            && !memcmp(scene->layers, shown->layers, scene->layer_count * sizeof(*scene->layers))
            && dcomp_scene_content(scene) == swapchain->app_scene_content;
}

/* Under wined3d_mutex, after dcomp_scene_fill and dcomp_scene_reserve. Takes over the references in the scene, surface and
 * background, and queues them to the CS; update is a preallocated object. */
static void dcomp_scene_publish(struct wined3d_swapchain *swapchain, struct wined3d_dcomp_scene_update *update,
        struct wined3d_texture *surface, struct wined3d_dcomp_background *background, BOOL has_scene)
{
    update->swapchain = swapchain;
    update->surface = surface;
    update->background = background;
    update->has_scene = has_scene;

    /* the application side's view: geometry only, its own references to the surface and background */
    swapchain->app_scene_shown = FALSE;
    swapchain->app_scene.target_hwnd = update->scene.target_hwnd;
    swapchain->app_scene.layer_count = update->scene.layer_count;
    memcpy(swapchain->app_scene.layers, update->scene.layers, update->scene.layer_count * sizeof(*update->scene.layers));
    swapchain->app_has_scene = has_scene;
    swapchain->app_layered = update->layered;
    if (surface) wined3d_texture_incref(surface);
    if (swapchain->app_surface) wined3d_texture_decref(swapchain->app_surface);
    swapchain->app_surface = surface;
    if (background) ++background->refcount;
    dcomp_background_release(swapchain->app_background);
    swapchain->app_background = background;

    ++swapchain->dcomp_scenes_pending;
    wined3d_cs_destroy_object(swapchain->device->cs, dcomp_scene_apply, update);
    if (dcomp_drain_mode()) dcomp_scene_drain(swapchain);
}

static HRESULT dcomp_background_for_window(struct wined3d_swapchain *swapchain, HWND hwnd,
        unsigned int width, unsigned int height, struct wined3d_dcomp_background **out)
{
    struct wined3d_dcomp_background *background = swapchain->app_background;
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER)}};
    DWORD ex_style = GetWindowLongW(hwnd, GWL_EXSTYLE);
    BOOL from_parent = FALSE;

    *out = NULL;
    /* These windows have no ordinary opaque GDI redirection underlay. */
    if (dcomp_window_layered(hwnd, ex_style)) return S_OK;
    if (ex_style & WS_EX_NOREDIRECTIONBITMAP)
    {
        /* A child target without a redirection bitmap (a WinUI island: the tab strip, menu row and status bar of a
         * WinUI 3 window) is drawn over its parent on Windows: its transparent pixels show the parent's. Its own GL
         * output is opaque, so the parent's pixels under it are its underlay. Composed over zeros instead, every
         * island was a black bar. Only where nothing blends the target's alpha: with DwmAlpha the compositor shows
         * what is under its transparent pixels (a translucent popup's soft shadow), and an opaque underlay hid it. */
        if (!(GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD)) return S_OK;
        if (GetPropW(GetAncestor(hwnd, GA_ROOT), L"__wine_dwm_alpha")) return S_OK;
        from_parent = TRUE;
    }
    if (background && background->width == width && background->height == height
            && background->from_parent == from_parent)
    {
        ++background->refcount;
        *out = background;
        return S_OK;
    }
    if (!(background = calloc(1, sizeof(*background)))) return E_OUTOFMEMORY;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -(LONG)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    if (!(background->bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS,
            (void **)&background->pixels, NULL, 0)))
    {
        free(background);
        return E_OUTOFMEMORY;
    }
    background->refcount = 1;
    background->width = width;
    background->height = height;
    background->from_parent = from_parent;
    *out = background;
    return S_OK;
}

/* A deliberately narrow GL route, with no CPU readback: opaque content,
 * unit opacity, no masks, unit affine scale and integer placement.
 * More complex scenes continue to use the explicit reference compositor. */
static BOOL dcomp_gpu_scene(const struct wined3d_dcomp_target_scene *scene, BOOL layered)
{
    BOOL content = FALSE;
    unsigned int i;
    /* LAYERED: the target was layered when the scene was published (read once per Commit, dcomp_scene_publish) */
    if (layered)
    {
        TRACE_(dcomplayers)("narrow route: hwnd %p is layered.\n", scene->target_hwnd);
        return FALSE;
    }
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        if (layer->opacity != 1.0f || layer->has_clip)
        {
            TRACE_(dcomplayers)("narrow route: layer %u, opacity %.8e, clip %d.\n", i, layer->opacity, layer->has_clip);
            return FALSE;
        }
        if (!layer->frame && !layer->swapchain) continue;
        if (!layer->ignore_alpha || layer->m11 != 1.0f || layer->m22 != 1.0f
                || layer->m12 != 0.0f || layer->m21 != 0.0f
                || floorf(layer->m31) != layer->m31 || floorf(layer->m32) != layer->m32)
        {
            TRACE_(dcomplayers)("narrow route: layer %u, ignore_alpha %d, matrix %.8e %.8e %.8e %.8e %.8e %.8e.\n", i,
                    layer->ignore_alpha, layer->m11, layer->m12, layer->m21, layer->m22, layer->m31, layer->m32);
            return FALSE;
        }
        content = TRUE;
    }
    if (!content) TRACE_(dcomplayers)("narrow route: no content.\n");
    return content;
}

/* The GPU scene route (WineExplorer docs/DCOMP_GPU_SCENE.md): scenes are composed by one GLSL pass that does what
 * swapchain_composite_layers does per pixel, in the same order and in float, and writes once. Scenes of whole-pixel
 * translations, with clips that cut at whole pixels, need neither sub-samples nor filters and have a short program of
 * their own. A longer one takes scales, parts of pixels and rounded or soft clips, with the CPU compositor's 64 samples in
 * the pixels that an edge goes through. Anything else goes to the CPU compositor, with a reason. */
static BOOL dcomp_gpu_scene_enabled(void)
{
    static LONG enabled = -1;

    if (enabled < 0)
    {
        const char *value = getenv("WINE_DCOMP_GPU");
        enabled = !(value && *value == '0');
        if (!enabled) FIXME("WINE_DCOMP_GPU=0: DirectComposition scenes are composed on the CPU.\n");
    }
    return enabled;
}

static const char *dcomp_gpu_reason_name(unsigned int reason)
{
    static const char *const names[] =
    {
        "ok", "disabled", "renderer", "transform", "clip", "group", "layers", "frame", "program", "window", "empty",
    };
    return reason < ARRAY_SIZE(names) ? names[reason] : "?";
}

#define DCOMP_GPU_MAX_EDGES 4

/* a clip that needs more than a rectangle of whole pixels, in target coordinates; radii: top left, top right, bottom
 * left, bottom right */
struct dcomp_gpu_edge
{
    float left, top, right, bottom;
    float rx[4], ry[4];
    BOOL soft;
};

struct dcomp_gpu_layer
{
    const struct wined3d_dcomp_frame *frame;
    RECT clip;
    int x, y;
    float opacity;
    BOOL ignore_alpha;
    /* for the longer program */
    BOOL mapped;    /* scaled, or not at a whole pixel */
    float scale_x, scale_y, offset_x, offset_y;
    BOOL soft, bilinear;
    unsigned int edge_count;
    struct dcomp_gpu_edge edges[DCOMP_GPU_MAX_EDGES];
    GLuint upload;  /* the texture of a frame that has only CPU pixels, for one pass */
};

static BOOL dcomp_gpu_scene_mapped(const struct dcomp_gpu_layer *layers, unsigned int count)
{
    unsigned int i;

    for (i = 0; i < count; ++i) if (layers[i].mapped || layers[i].edge_count) return TRUE;
    return FALSE;
}

/* Whole pixels clear of every window; dcomp's "no clip on this side" is a huge float. */
#define DCOMP_GPU_CLIP_LIMIT 65536

/* A clip edge as the first target pixel at or after it: dcomp_inside_clip tests the pixel centre. A SOFT edge inside a
 * pixel needs coverage. */
static BOOL dcomp_gpu_clip_edge(float edge, float offset, BOOL soft, LONG *pixel)
{
    if (isnan(edge)) return FALSE;
    edge = max(-DCOMP_GPU_CLIP_LIMIT, min(DCOMP_GPU_CLIP_LIMIT, edge));
    if (soft && floorf(edge) != edge) return FALSE;
    *pixel = ceilf(edge - 0.5f) + offset;
    return TRUE;
}

static BOOL dcomp_gpu_whole_pixels(const struct wined3d_dcomp_layer *layer)
{
    return layer->m11 == 1.0f && layer->m22 == 1.0f && floorf(layer->m31) == layer->m31 && floorf(layer->m32) == layer->m32;
}

static BOOL dcomp_gpu_clip_rounded(const struct wined3d_dcomp_layer *layer)
{
    return layer->radius_tl_x > 0.0f || layer->radius_tl_y > 0.0f || layer->radius_tr_x > 0.0f || layer->radius_tr_y > 0.0f
            || layer->radius_bl_x > 0.0f || layer->radius_bl_y > 0.0f || layer->radius_br_x > 0.0f || layer->radius_br_y > 0.0f;
}

static void dcomp_gpu_edge_init(struct dcomp_gpu_edge *edge, const struct wined3d_dcomp_layer *layer)
{
    const struct wined3d_dcomp_clip_rect *rect = &layer->clip_rect;

    edge->left = max(-DCOMP_GPU_CLIP_LIMIT, rect->left * layer->m11 + layer->m31);
    edge->top = max(-DCOMP_GPU_CLIP_LIMIT, rect->top * layer->m22 + layer->m32);
    edge->right = min(DCOMP_GPU_CLIP_LIMIT, rect->right * layer->m11 + layer->m31);
    edge->bottom = min(DCOMP_GPU_CLIP_LIMIT, rect->bottom * layer->m22 + layer->m32);
    edge->rx[0] = layer->radius_tl_x * layer->m11; edge->ry[0] = layer->radius_tl_y * layer->m22;
    edge->rx[1] = layer->radius_tr_x * layer->m11; edge->ry[1] = layer->radius_tr_y * layer->m22;
    edge->rx[2] = layer->radius_bl_x * layer->m11; edge->ry[2] = layer->radius_bl_y * layer->m22;
    edge->rx[3] = layer->radius_br_x * layer->m11; edge->ry[3] = layer->radius_br_y * layer->m22;
    edge->soft = layer->soft_border;
}

/* The scenes for which the pass gives what the CPU compositor does, whatever their frames; fills the content layers in
 * drawing order. Used on the application's thread too (which frames to keep on the GPU). */
static unsigned int dcomp_gpu_scene_layers(const struct wined3d_dcomp_target_scene *scene,
        struct dcomp_gpu_layer *out, unsigned int *count)
{
    static const RECT no_clip = {-2 * DCOMP_GPU_CLIP_LIMIT, -2 * DCOMP_GPU_CLIP_LIMIT,
            2 * DCOMP_GPU_CLIP_LIMIT, 2 * DCOMP_GPU_CLIP_LIMIT};
    unsigned int stack[WINED3D_DCOMP_MAX_LAYERS], depth = 0, i, j, leaves;
    BYTE edges[WINED3D_DCOMP_MAX_LAYERS][DCOMP_GPU_MAX_EDGES], edge_count[WINED3D_DCOMP_MAX_LAYERS];
    float effective[WINED3D_DCOMP_MAX_LAYERS];
    BOOL skipped[WINED3D_DCOMP_MAX_LAYERS];
    RECT clips[WINED3D_DCOMP_MAX_LAYERS];

    *count = 0;
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        float inherited = 1.0f;
        BOOL parent_skipped = FALSE;

        while (depth && i >= scene->layers[stack[depth - 1]].subtree_end) --depth;
        clips[i] = no_clip;
        edge_count[i] = 0;
        if (depth)
        {
            edge_count[i] = edge_count[stack[depth - 1]];
            memcpy(edges[i], edges[stack[depth - 1]], sizeof(edges[i]));
            inherited = effective[stack[depth - 1]];
            parent_skipped = skipped[stack[depth - 1]];
            clips[i] = clips[stack[depth - 1]];
        }
        if (!isfinite(layer->m11) || !isfinite(layer->m22) || !isfinite(layer->m31) || !isfinite(layer->m32)
                || layer->m12 != 0.0f || layer->m21 != 0.0f || layer->m11 < 1e-3f || layer->m22 < 1e-3f
                || layer->m11 > DCOMP_GPU_CLIP_LIMIT || layer->m22 > DCOMP_GPU_CLIP_LIMIT
                || fabsf(layer->m31) > 16384.0f || fabsf(layer->m32) > 16384.0f)
            return WINED3D_DCOMP_GPU_TRANSFORM;
        if (layer->has_clip)
        {
            const struct wined3d_dcomp_clip_rect *rect = &layer->clip_rect;
            RECT clip;

            if (isnan(rect->left) || isnan(rect->top) || isnan(rect->right) || isnan(rect->bottom)) return WINED3D_DCOMP_GPU_CLIP;
            if (dcomp_gpu_whole_pixels(layer) && !dcomp_gpu_clip_rounded(layer)
                    && dcomp_gpu_clip_edge(rect->left, layer->m31, layer->soft_border, &clip.left)
                    && dcomp_gpu_clip_edge(rect->top, layer->m32, layer->soft_border, &clip.top)
                    && dcomp_gpu_clip_edge(rect->right, layer->m31, layer->soft_border, &clip.right)
                    && dcomp_gpu_clip_edge(rect->bottom, layer->m32, layer->soft_border, &clip.bottom))
            {
                /* not IntersectRect, which makes an empty result {0, 0, 0, 0}; an empty one here contains no pixel either */
                clips[i].left = max(clips[i].left, clip.left);
                clips[i].top = max(clips[i].top, clip.top);
                clips[i].right = min(clips[i].right, clip.right);
                clips[i].bottom = min(clips[i].bottom, clip.bottom);
            }
            else
            {
                if (edge_count[i] == DCOMP_GPU_MAX_EDGES) return WINED3D_DCOMP_GPU_CLIP;
                edges[i][edge_count[i]++] = i;
            }
        }
        /* as dcomp_render_pixel: a layer at opacity <= 0 draws nothing, nor does its subtree */
        effective[i] = inherited * layer->opacity;
        skipped[i] = parent_skipped || !(effective[i] > 0.0f);
        if (!layer->opacity_mode && effective[i] != 1.0f && !skipped[i])
        {
            /* an isolated group equals its single leaf drawn at the group's opacity; several need a temporary */
            for (j = i, leaves = 0; j < layer->subtree_end && j < scene->layer_count; ++j)
                if (scene->layers[j].frame || scene->layers[j].swapchain) ++leaves;
            if (leaves > 1) return WINED3D_DCOMP_GPU_GROUP;
        }
        if (layer->subtree_end > i + 1 && depth < ARRAY_SIZE(stack)) stack[depth++] = i;
        if ((!layer->frame && !layer->swapchain) || skipped[i]) continue;
        if (*count == WINED3D_DCOMP_GPU_MAX_LAYERS) return WINED3D_DCOMP_GPU_LAYERS;
        out[*count].frame = layer->frame;
        out[*count].clip = clips[i];
        out[*count].x = layer->m31;
        out[*count].y = layer->m32;
        out[*count].opacity = effective[i];
        out[*count].ignore_alpha = layer->ignore_alpha;
        out[*count].mapped = !dcomp_gpu_whole_pixels(layer);
        out[*count].scale_x = layer->m11;
        out[*count].scale_y = layer->m22;
        out[*count].offset_x = layer->m31;
        out[*count].offset_y = layer->m32;
        out[*count].soft = layer->soft_border;
        out[*count].bilinear = layer->interpolation_mode != 0;
        out[*count].edge_count = edge_count[i];
        for (j = 0; j < edge_count[i]; ++j) dcomp_gpu_edge_init(&out[*count].edges[j], &scene->layers[edges[i][j]]);
        out[*count].upload = 0;
        ++*count;
    }
    return *count ? WINED3D_DCOMP_GPU_OK : WINED3D_DCOMP_GPU_EMPTY;
}

/* Whether a present into this scene keeps its frame on the GPU: either GL route may compose it. */
static BOOL dcomp_gpu_scene_capture(const struct wined3d_dcomp_target_scene *scene, BOOL layered)
{
    struct dcomp_gpu_layer layers[WINED3D_DCOMP_GPU_MAX_LAYERS];
    unsigned int count;

    if (dcomp_gpu_scene(scene, layered)) return TRUE;
    return !layered && dcomp_gpu_scene_enabled() && !dcomp_gpu_scene_layers(scene, layers, &count);
}

void CDECL wined3d_swapchain_get_dcomp_stats(struct wined3d_swapchain *swapchain,
        struct wined3d_dcomp_stats *stats)
{
    wined3d_mutex_lock();
    wined3d_cs_finish(swapchain->device->cs, WINED3D_CS_QUEUE_DEFAULT);
    dcomp_scene_collect(swapchain);
    memset(stats, 0, sizeof(*stats));
    stats->scene_drains = swapchain->dcomp_scene_drains;
    stats->scene_waits = swapchain->dcomp_scene_waits;
    if (swapchain->dcomp_frame)
    {
        stats->gpu_captures = swapchain->dcomp_frame->gpu_captures;
        stats->cpu_readbacks = swapchain->dcomp_frame->cpu_readbacks;
    }
    stats->gpu_compositions = swapchain->dcomp_gpu_compositions;
    stats->cpu_compositions = swapchain->dcomp_cpu_compositions;
    stats->surface_snapshots = swapchain->dcomp_surface_snapshots;
    stats->surface_downloads = swapchain->dcomp_surface_downloads;
    stats->gpu_scene_fallbacks = swapchain->dcomp_gpu_scene_fallbacks;
    stats->gpu_scene_reason = swapchain->dcomp_gpu_scene_reason;
    stats->layer_scenes = swapchain->dcomp_layer_scenes;
    stats->layers_shown = swapchain->dcomp_layers_shown;
    stats->surface_layers_shown = swapchain->dcomp_surface_layers_shown;
    stats->layer_buffer_swaps = swapchain->dcomp_buffer_swaps;
    stats->layer_buffers_held = swapchain->dcomp_buffers_held;
    stats->layer_buffers_forced = swapchain->dcomp_buffers_forced;
    wined3d_mutex_unlock();
}

static BOOL set_window_present_rect(HWND hwnd, UINT x, UINT y, UINT width, UINT height)
{
    RECT rect = {x, y, x + width, y + height};
    D3DKMT_ESCAPE escape = {0};

    escape.Type = D3DKMT_ESCAPE_SET_PRESENT_RECT_WINE;
    escape.hContext = HandleToULong(hwnd);
    escape.pPrivateDriverData = &rect;
    escape.PrivateDriverDataSize = sizeof(rect);

    return !D3DKMTEscape(&escape);
}

void wined3d_swapchain_cleanup(struct wined3d_swapchain *swapchain)
{
    HRESULT hr;
    UINT i;

    TRACE("Destroying swapchain %p.\n", swapchain);

    /* the CS was drained (wined3d_swapchain_decref): every queued scene update has run and is on the retired list */
    if (swapchain->dcomp_retired.next) dcomp_scene_collect(swapchain);
    if (swapchain->app_surface) wined3d_texture_decref(swapchain->app_surface);
    swapchain->app_surface = NULL;
    dcomp_background_release(swapchain->app_background);
    swapchain->app_background = NULL;
    if (swapchain->dcomp_retired_event) CloseHandle(swapchain->dcomp_retired_event);
    swapchain->dcomp_retired_event = NULL;
    dcomp_scene_cleanup(&swapchain->target_scene);
    dcomp_scene_cleanup(&swapchain->prepared_scene);
    if (swapchain->dcomp_frame) swapchain->dcomp_frame->owner = NULL;
    dcomp_frame_release(swapchain->dcomp_frame);
    if (swapchain->prepared_surface) wined3d_texture_decref(swapchain->prepared_surface);
    dcomp_background_release(swapchain->dcomp_background);
    dcomp_background_release(swapchain->prepared_background);

    wined3d_swapchain_state_cleanup(&swapchain->state);
    wined3d_swapchain_set_gamma_ramp(swapchain, 0, &swapchain->orig_gamma);

    /* Release the swapchain's draw buffers. Make sure swapchain->back_buffers[0]
     * is the last buffer to be destroyed, FindContext() depends on that. */
    if (swapchain->front_buffer)
    {
        wined3d_texture_set_swapchain(swapchain->front_buffer, NULL);
        if (wined3d_texture_decref(swapchain->front_buffer))
            WARN("Something's still holding the front buffer (%p).\n", swapchain->front_buffer);
        swapchain->front_buffer = NULL;
    }

    if (swapchain->dcomp_spare)
    {
        wined3d_texture_decref(swapchain->dcomp_spare);
        swapchain->dcomp_spare = NULL;
        swapchain->dcomp_spare_held = -1;
    }

    if (swapchain->back_buffers)
    {
        i = swapchain->state.desc.backbuffer_count;

        while (i--)
        {
            wined3d_texture_set_swapchain(swapchain->back_buffers[i], NULL);
            if (wined3d_texture_decref(swapchain->back_buffers[i]))
                WARN("Something's still holding back buffer %u (%p).\n", i, swapchain->back_buffers[i]);
        }
        free(swapchain->back_buffers);
        swapchain->back_buffers = NULL;
    }

    if (swapchain->composite_texture)
    {
        wined3d_texture_decref(swapchain->composite_texture);
        swapchain->composite_texture = NULL;
    }
    /* the window keeps its last region: a new swapchain of the same window may already have queued its own */
    free(swapchain->dcomp_shape);
    swapchain->dcomp_shape = NULL;
    if (swapchain->dcomp_gdi_cs_init)
    {
        /* dxgi holds a reference of the swapchain across wined3d_swapchain_repaint_gdi, so none is running now */
        if (swapchain->dcomp_gdi_flagged) RemovePropW(swapchain->win_handle, WINE_DCOMP_GDI_PRESENT_PROP);
        free(swapchain->dcomp_gdi_bits);
        DeleteCriticalSection(&swapchain->dcomp_gdi_cs);
        swapchain->dcomp_gdi_cs_init = FALSE;
    }

    /* Restore the screen resolution if we rendered in fullscreen.
     * This will restore the screen resolution to what it was before creating
     * the swapchain. In case of d3d8 and d3d9 this will be the original
     * desktop resolution. In case of d3d7 this will be a NOP because ddraw
     * sets the resolution before starting up Direct3D, thus orig_width and
     * orig_height will be equal to the modes in the presentation params. */
    if (!swapchain->state.desc.windowed)
    {
        if (swapchain->state.desc.auto_restore_display_mode)
        {
            if (FAILED(hr = wined3d_restore_display_modes(swapchain->device->wined3d)))
                ERR("Failed to restore display mode, hr %#lx.\n", hr);

            if (swapchain->state.desc.flags & WINED3D_SWAPCHAIN_RESTORE_WINDOW_RECT)
            {
                wined3d_swapchain_state_restore_from_fullscreen(&swapchain->state,
                        swapchain->state.device_window, &swapchain->state.original_window_rect);
                wined3d_device_release_focus_window(swapchain->device);
            }
        }
        else
        {
            wined3d_swapchain_state_restore_from_fullscreen(&swapchain->state, swapchain->state.device_window, NULL);
        }
    }
}

void wined3d_swapchain_gl_cleanup(struct wined3d_swapchain_gl *swapchain_gl)
{
    wined3d_swapchain_cleanup(&swapchain_gl->s);
}

static void wined3d_swapchain_vk_destroy_vulkan_swapchain(struct wined3d_swapchain_vk *swapchain_vk)
{
    struct wined3d_device_vk *device_vk = wined3d_device_vk(swapchain_vk->s.device);
    const struct wined3d_vk_info *vk_info;
    unsigned int i;
    VkResult vr;

    TRACE("swapchain_vk %p.\n", swapchain_vk);

    vk_info = &wined3d_adapter_vk(device_vk->d.adapter)->vk_info;

    if ((vr = VK_CALL(vkQueueWaitIdle(device_vk->graphics_queue.vk_queue))) < 0)
        ERR("Failed to wait on queue, vr %s.\n", wined3d_debug_vkresult(vr));
    free(swapchain_vk->vk_images);
    for (i = 0; i < swapchain_vk->image_count; ++i)
    {
        VK_CALL(vkDestroySemaphore(device_vk->vk_device, swapchain_vk->vk_semaphores[i].available, NULL));
        VK_CALL(vkDestroySemaphore(device_vk->vk_device, swapchain_vk->vk_semaphores[i].presentable, NULL));
    }
    free(swapchain_vk->vk_semaphores);
    VK_CALL(vkDestroySwapchainKHR(device_vk->vk_device, swapchain_vk->vk_swapchain, NULL));
    VK_CALL(vkDestroySurfaceKHR(vk_info->instance, swapchain_vk->vk_surface, NULL));

    swapchain_vk->vk_images = NULL;
    swapchain_vk->vk_semaphores = NULL;
    swapchain_vk->image_count = 0;
    swapchain_vk->vk_swapchain = VK_NULL_HANDLE;
    swapchain_vk->vk_surface = VK_NULL_HANDLE;
}

static void wined3d_swapchain_vk_destroy_object(void *object)
{
    wined3d_swapchain_vk_destroy_vulkan_swapchain(object);
}

void wined3d_swapchain_vk_cleanup(struct wined3d_swapchain_vk *swapchain_vk)
{
    struct wined3d_cs *cs = swapchain_vk->s.device->cs;

    wined3d_cs_destroy_object(cs, wined3d_swapchain_vk_destroy_object, swapchain_vk);
    wined3d_cs_finish(cs, WINED3D_CS_QUEUE_DEFAULT);

    wined3d_swapchain_cleanup(&swapchain_vk->s);
}

ULONG CDECL wined3d_swapchain_incref(struct wined3d_swapchain *swapchain)
{
    unsigned int refcount = InterlockedIncrement(&swapchain->ref);

    TRACE("%p increasing refcount to %u.\n", swapchain, refcount);

    return refcount;
}

/* The layer calls dispatch through the CS thread's GL table, so a layer is destroyed there, before the device's
 * contexts may go. */
static void dcomp_layer_destroy_object(void *object)
{
    struct wined3d_swapchain *swapchain = object;
    struct wined3d_context *context = context_acquire(swapchain->device, NULL, 0);
    const struct wined3d_gl_info *gl_info = wined3d_context_gl(context)->gl_info;

    GL_EXTCALL(wglDestroyLayerWINE(swapchain->dcomp_frame->layer));
    swapchain->dcomp_frame->layer = 0;
    context_release(context);
}

ULONG CDECL wined3d_swapchain_decref(struct wined3d_swapchain *swapchain)
{
    unsigned int refcount = InterlockedDecrement(&swapchain->ref);

    TRACE("%p decreasing refcount to %u.\n", swapchain, refcount);

    if (!refcount)
    {
        struct wined3d_device *device;

        wined3d_mutex_lock();

        device = swapchain->device;
        if (swapchain->dcomp_frame && dcomp_layers_enabled())
        {
            /* a queued present may still make the layer */
            wined3d_cs_finish(device->cs, WINED3D_CS_QUEUE_DEFAULT);
            if (swapchain->dcomp_frame->layer)
                wined3d_cs_destroy_object(device->cs, dcomp_layer_destroy_object, swapchain);
        }
        if (!list_empty(&swapchain->dcomp_pairs))
        {
            struct dcomp_pair *pair, *next;

            /* the layers of composition surfaces go before the device's contexts do; frames that outlive the swap
             * chain find no layer and no swap chain */
            wined3d_cs_finish(device->cs, WINED3D_CS_QUEUE_DEFAULT);
            LIST_FOR_EACH_ENTRY(pair, &swapchain->dcomp_pairs, struct dcomp_pair, entry)
            {
                if (pair->host.layer) wined3d_cs_destroy_object(device->cs, dcomp_pair_layer_destroy_object, pair);
            }
            wined3d_cs_finish(device->cs, WINED3D_CS_QUEUE_DEFAULT);
            LIST_FOR_EACH_ENTRY_SAFE(pair, next, &swapchain->dcomp_pairs, struct dcomp_pair, entry)
            {
                list_remove(&pair->entry);
                list_init(&pair->entry);
                pair->swapchain = NULL;
            }
        }
        if (device->swapchain_count && device->swapchains[0] == swapchain)
            wined3d_device_uninit_3d(device);
        wined3d_cs_finish(device->cs, WINED3D_CS_QUEUE_DEFAULT);

        if (swapchain->dc)
            wined3d_release_dc(swapchain->win_handle, swapchain->dc);

        CloseHandle(swapchain->frame_latency_semaphore);

        swapchain->parent_ops->wined3d_object_destroyed(swapchain->parent);
        swapchain->device->adapter->adapter_ops->adapter_destroy_swapchain(swapchain);

        wined3d_mutex_unlock();
    }

    return refcount;
}

void * CDECL wined3d_swapchain_get_parent(const struct wined3d_swapchain *swapchain)
{
    TRACE("swapchain %p.\n", swapchain);

    return swapchain->parent;
}

static void dcomp_leave_gdi_present(struct wined3d_swapchain *swapchain);

void CDECL wined3d_swapchain_set_window(struct wined3d_swapchain *swapchain, HWND window)
{
    if (!window)
        window = swapchain->state.device_window;
    if (window == swapchain->win_handle)
        return;

    TRACE("Setting swapchain %p window from %p to %p.\n",
            swapchain, swapchain->win_handle, window);

    wined3d_cs_finish(swapchain->device->cs, WINED3D_CS_QUEUE_DEFAULT);

    if (swapchain->dc)
        wined3d_release_dc(swapchain->win_handle, swapchain->dc);

    dcomp_leave_gdi_present(swapchain);
    swapchain->win_handle = window;

    if (!(swapchain->dc = GetDCEx(swapchain->win_handle, 0, DCX_USESTYLE | DCX_CACHE | DCX_WINE_COMPOSITION)))
        WARN("Failed to retrieve device context, trying swapchain backup.\n");
}

static HRESULT dcomp_surface_for_window(struct wined3d_swapchain *swapchain, HWND window,
        struct wined3d_texture **out)
{
    struct wined3d_resource_desc desc = {0};
    RECT client;
    unsigned int width, height;

    *out = NULL;
    if (!GetClientRect(window, &client)) return E_INVALIDARG;
    width = client.right;
    height = client.bottom;
    if (!width || !height) return S_OK;
    /* Bound this deliberately CPU reference path to 64 MiB per target surface. */
    if (width > 8192 || height > 8192 || (size_t)width * height > 16777216) return E_NOTIMPL;
    if (swapchain->app_surface && swapchain->app_surface->resource.width == width
            && swapchain->app_surface->resource.height == height)
    {
        *out = swapchain->app_surface;
        wined3d_texture_incref(*out);
        return S_OK;
    }
    desc.resource_type = WINED3D_RTYPE_TEXTURE_2D;
    desc.format = WINED3DFMT_B8G8R8A8_UNORM;
    desc.multisample_type = WINED3D_MULTISAMPLE_NONE;
    desc.bind_flags = WINED3D_BIND_RENDER_TARGET;
    desc.access = WINED3D_RESOURCE_ACCESS_GPU | WINED3D_RESOURCE_ACCESS_MAP_R | WINED3D_RESOURCE_ACCESS_MAP_W;
    desc.width = width;
    desc.height = height;
    desc.depth = 1;
    return wined3d_texture_create(swapchain->device, &desc, 1, 1, 0,
            NULL, NULL, &wined3d_null_parent_ops, out);
}

enum dcomp_scene_op
{
    DCOMP_SCENE_PREPARE,    /* snapshot SCENE (NULL: drop the prepared one) */
    DCOMP_SCENE_ACTIVATE,   /* publish the prepared snapshot */
    DCOMP_SCENE_REVOKE,     /* present the underlay alone and drop the active scene */
    DCOMP_SCENE_DROP,       /* drop the active scene, the window shows another swapchain's */
};

static HRESULT swapchain_target_scene(struct wined3d_swapchain *swapchain, enum dcomp_scene_op op,
        const struct wined3d_dcomp_target_scene *scene)
{
    BOOL prepare = op == DCOMP_SCENE_PREPARE;
    struct wined3d_dcomp_scene_update *update = NULL, *revoke = NULL;
    struct wined3d_dcomp_target_scene snapshot = {0};
    struct wined3d_texture *surface = NULL;
    struct wined3d_dcomp_background *background = NULL;
    unsigned int i;
    HRESULT hr = S_OK;

    wined3d_mutex_lock();
    /* No drain here (C): prepare touches only the application side's objects, and publication is queued. */
    if (dcomp_drain_mode()) dcomp_scene_drain(swapchain);
    dcomp_scene_collect(swapchain);
    if (!prepare)
    {
        if (!(update = calloc(1, sizeof(*update)))
                || (op == DCOMP_SCENE_REVOKE && swapchain->app_has_scene && !(revoke = calloc(1, sizeof(*revoke)))))
        {
            free(update);
            wined3d_mutex_unlock();
            return E_OUTOFMEMORY;
        }
    }
    if (op == DCOMP_SCENE_ACTIVATE)
    {
        if (!swapchain->has_prepared_scene) { hr = E_UNEXPECTED; goto done; }
        snapshot = swapchain->prepared_scene;
        surface = swapchain->prepared_surface;
        background = swapchain->prepared_background;
        memset(&swapchain->prepared_scene, 0, sizeof(swapchain->prepared_scene));
        swapchain->prepared_surface = NULL;
        swapchain->prepared_background = NULL;
        swapchain->has_prepared_scene = FALSE;
        dcomp_scene_fill(update, &snapshot);
        if (dcomp_scene_shown(swapchain, update, surface, background))
        {
            hr = S_FALSE;
            goto failed;
        }
        goto publish;
    }
    if (prepare && scene)
    {
        unsigned int ends[WINED3D_DCOMP_MAX_LAYERS], depth = 0;
        if (scene->layer_count > WINED3D_DCOMP_MAX_LAYERS)
        {
            hr = E_INVALIDARG;
            goto done;
        }
        /* Validate the preorder intervals before any retained references are
         * acquired. Rendering must never follow an invalid/non-advancing link. */
        for (i = 0; i < scene->layer_count; ++i)
        {
            unsigned int end = scene->layers[i].subtree_end;
            while (depth && ends[depth - 1] == i) --depth;
            if (end <= i || end > scene->layer_count || (depth && end > ends[depth - 1])
                    || (!i && end != scene->layer_count))
            {
                hr = E_INVALIDARG;
                goto done;
            }
            ends[depth++] = end;
        }
        if (FAILED(hr = dcomp_surface_for_window(swapchain, scene->target_hwnd, &surface))) goto done;
        if (surface && FAILED(hr = dcomp_background_for_window(swapchain, scene->target_hwnd,
                surface->resource.width, surface->resource.height, &background))) goto failed;
        snapshot = *scene;
        /* Track how many layers had a reference acquired so a failure releases
         * exactly those, rather than relying on truncating layer_count. */
        unsigned int acquired = 0;
        for (i = 0; i < snapshot.layer_count; ++i)
        {
            struct wined3d_swapchain *source = snapshot.layers[i].swapchain;
            if (snapshot.layers[i].frame)
            {
                /* Caller-supplied frame (a composition surface): the snapshot keeps its own reference. */
                ++snapshot.layers[i].frame->refcount;
                ++acquired;
                continue;
            }
            if (!source) { ++acquired; continue; } /* Contentless retained visual. */
            if (source->device != swapchain->device)
            {
                hr = E_NOTIMPL;
                snapshot.layer_count = acquired;
                goto failed;
            }
            if (!source->dcomp_frame)
            {
                struct wined3d_dcomp_frame *frame;

                if (!(frame = calloc(1, sizeof(*frame))))
                {
                    hr = E_OUTOFMEMORY;
                    snapshot.layer_count = acquired;
                    goto failed;
                }
                frame->refcount = 1;
                frame->owner = source;
                frame->layer_buffer = -1;
                /* The producer's queued presents may be running on the CS: they see either no frame or this one,
                 * whole (release store here, acquire load in dcomp_cs_frame). */
                InterlockedExchangePointer((void **)&source->dcomp_frame, frame);
            }
            snapshot.layers[i].frame = source->dcomp_frame;
            ++snapshot.layers[i].frame->refcount;
            snapshot.layers[i].swapchain = NULL;
            ++acquired;
        }
    }
    if (prepare)
    {
        dcomp_scene_cleanup(&swapchain->prepared_scene);
        if (swapchain->prepared_surface) wined3d_texture_decref(swapchain->prepared_surface);
        dcomp_background_release(swapchain->prepared_background);
        swapchain->prepared_scene = snapshot;
        swapchain->prepared_surface = surface;
        swapchain->prepared_background = background;
        swapchain->has_prepared_scene = !!scene;
        goto done;
    }
    if (revoke && swapchain->app_surface && IsWindow(swapchain->win_handle))
    {
        struct wined3d_dcomp_target_scene empty = {0};

        /* Revoke the active visual tree by presenting only its underlay before
         * releasing the resources. Do NOT replace/consume prepared_scene: a
         * Commit may have already prepared this producer's next placement.
         * The underlay is a scene of its own with no layers, so its present takes the composed path and updates
         * the window's shape (dcomp_update_shape replaces or removes the region) before the scene is dropped.
         * CLEAR_ONLY presents without capturing or rotating an unpresented producer back buffer. */
        empty.target_hwnd = swapchain->app_scene.target_hwnd;
        wined3d_texture_incref(swapchain->app_surface);
        if (swapchain->app_background) ++swapchain->app_background->refcount;
        dcomp_scene_reserve(swapchain);
        dcomp_scene_fill(revoke, &empty);
        dcomp_scene_publish(swapchain, revoke, swapchain->app_surface, swapchain->app_background, TRUE);
        revoke = NULL;
        hr = wined3d_swapchain_present(swapchain, NULL, NULL, swapchain->win_handle,
                0, WINED3D_PRESENT_CLEAR_ONLY);
    }
publish:
    /* All allocations succeeded before the visual tree transaction was applied. */
    if (op != DCOMP_SCENE_ACTIVATE) dcomp_scene_fill(update, &snapshot);
    dcomp_scene_reserve(swapchain);
    dcomp_scene_publish(swapchain, update, surface, background, op == DCOMP_SCENE_ACTIVATE);
    update = NULL;
    goto done;

failed:
    dcomp_scene_cleanup(&snapshot);
    if (surface) wined3d_texture_decref(surface);
    dcomp_background_release(background);
done:
    free(update);
    free(revoke);
    wined3d_mutex_unlock();
    return hr;
}

static HRESULT swapchain_create_texture(struct wined3d_swapchain *swapchain,
        bool front, bool depth, struct wined3d_texture **texture);

/* The spare texture of BINT-17 (dcomp_next_buffer_free) is made here, in the application's thread: a texture cannot be
 * created on the command stream. It holds no storage until it is used. */
static void dcomp_ensure_spare(struct wined3d_swapchain *swapchain)
{
    if (swapchain->dcomp_spare || !dcomp_layers_enabled() || swapchain->state.desc.backbuffer_count < 2) return;
    if (FAILED(swapchain_create_texture(swapchain, false, false, &swapchain->dcomp_spare))) return;
    wined3d_texture_set_swapchain(swapchain->dcomp_spare, NULL);
}

HRESULT CDECL wined3d_swapchain_prepare_target_scene(struct wined3d_swapchain *swapchain,
        const struct wined3d_dcomp_target_scene *scene)
{
    unsigned int i;

    TRACE("swapchain %p, scene %p.\n", swapchain, scene);

    for (i = 0; scene && i < scene->layer_count; ++i)
        if (scene->layers[i].swapchain) dcomp_ensure_spare(scene->layers[i].swapchain);

    return swapchain_target_scene(swapchain, DCOMP_SCENE_PREPARE, scene);
}

/* S_FALSE: the target shows this scene already, there is nothing to present. */
HRESULT CDECL wined3d_swapchain_activate_target_scene(struct wined3d_swapchain *swapchain)
{
    TRACE("swapchain %p.\n", swapchain);

    return swapchain_target_scene(swapchain, DCOMP_SCENE_ACTIVATE, NULL);
}

/* replaced: another swapchain shows its scene in the window already, and the underlay would cover it. */
HRESULT CDECL wined3d_swapchain_revoke_target_scene(struct wined3d_swapchain *swapchain, BOOL replaced)
{
    TRACE("swapchain %p, replaced %d.\n", swapchain, replaced);

    return swapchain_target_scene(swapchain, replaced ? DCOMP_SCENE_DROP : DCOMP_SCENE_REVOKE, NULL);
}

static HRESULT dcomp_prepare_gpu_frame(struct wined3d_swapchain *swapchain)
{
    struct wined3d_dcomp_frame *frame = swapchain->dcomp_frame;
    const struct wined3d_resource *source = &swapchain->back_buffers[0]->resource;
    struct wined3d_resource_desc desc = {0};
    struct wined3d_texture *texture;
    HRESULT hr;

    if (!(source->format_caps & WINED3D_FORMAT_CAP_FBO_ATTACHABLE)
            || !wined3d_adapter_gl(swapchain->device->adapter)->gl_info.fbo_ops.glBlitFramebuffer) return S_FALSE;
    if (frame->gpu_texture && frame->gpu_texture->resource.width == source->width
            && frame->gpu_texture->resource.height == source->height
            && frame->gpu_texture->resource.format->id == source->format->id) return S_OK;
    /* Only allocation/resize drains the CS. Ordinary frames copy in the ordered
     * GPU stream, with no new per-frame CPU completion/readback barrier. */
    dcomp_scene_drain(swapchain);
    desc.resource_type = WINED3D_RTYPE_TEXTURE_2D;
    desc.format = source->format->id;
    desc.multisample_type = WINED3D_MULTISAMPLE_NONE;
    desc.bind_flags = WINED3D_BIND_RENDER_TARGET | WINED3D_BIND_SHADER_RESOURCE;
    desc.access = WINED3D_RESOURCE_ACCESS_GPU | WINED3D_RESOURCE_ACCESS_MAP_R;
    desc.width = source->width;
    desc.height = source->height;
    desc.depth = 1;
    if (FAILED(hr = wined3d_texture_create(swapchain->device, &desc, 1, 1, 0,
            NULL, NULL, &wined3d_null_parent_ops, &texture))) return hr;
    if (frame->gpu_texture) wined3d_texture_decref(frame->gpu_texture);
    frame->gpu_texture = texture;
    frame->gpu_valid = FALSE;
    return S_OK;
}

HRESULT CDECL wined3d_swapchain_present(struct wined3d_swapchain *swapchain,
        const RECT *src_rect, const RECT *dst_rect, HWND dst_window_override,
        unsigned int swap_interval, uint32_t flags)
{
    const struct wined3d_swapchain_desc *desc = &swapchain->state.desc;
    RECT s, d;
    struct wined3d_texture *surface;
    struct wined3d_dcomp_background *background = NULL;
    RECT client;
    BOOL repaint;
    HRESULT hr;

    TRACE("swapchain %p, src_rect %s, dst_rect %s, dst_window_override %p, swap_interval %u, flags %#x.\n",
            swapchain, wine_dbgstr_rect(src_rect), wine_dbgstr_rect(dst_rect),
            dst_window_override, swap_interval, flags);

    dcomp_ensure_spare(swapchain);

    if ((swapchain->app_has_scene || (flags & WINED3D_PRESENT_CAPTURE_ONLY)) &&
            ((desc->backbuffer_format != WINED3DFMT_B8G8R8A8_UNORM
                && desc->backbuffer_format != WINED3DFMT_R8G8B8A8_UNORM)
             || desc->backbuffer_width > 8192 || desc->backbuffer_height > 8192
             || (size_t)desc->backbuffer_width * desc->backbuffer_height > 16777216))
        return E_NOTIMPL;

    if ((flags & WINED3D_PRESENT_CAPTURE_ONLY) && wined3d_get_renderer() != WINED3D_RENDERER_OPENGL
            && wined3d_get_renderer() != WINED3D_RENDERER_VULKAN) return E_NOTIMPL;
    if (flags & ~(WINED3D_PRESENT_CLEAR | WINED3D_PRESENT_CLEAR_ONLY | WINED3D_PRESENT_CAPTURE_ONLY
            | WINED3D_PRESENT_TRY_WAIT))
        FIXME("Ignoring flags %#x.\n", flags);

    /* a repaint that the CS has not begun yet reads the window's pixels later than this request */
    if ((repaint = flags & WINED3D_PRESENT_TRY_WAIT) && InterlockedOr(&swapchain->dcomp_repaint_queued, 0))
        return WINED3D_OK;

    if (!(swapchain->state.desc.flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
    {
        /* Limit input latency by limiting the number of presents that we can
         * get ahead of the worker thread. Avoid holding the D3D mutex across
         * to not block other threads.
         *
         * The repaint of a composition target (dxgi) runs on a thread shared by many windows, and presents the CS may
         * need that thread's windows to finish: it must not wait for the CS without a bound (WineExplorer
         * BINT-15). It waits WINED3D_PRESENT_TRY_WAIT_MS for a slot, and when none frees up it submits nothing and
         * returns WINED3DOK_PRESENT_BUSY (nothing was taken from the semaphore), and the caller asks for the repaint
         * again. Every other caller waits as before. */
        if (flags & WINED3D_PRESENT_TRY_WAIT)
        {
            if (WaitForSingleObject(swapchain->frame_latency_semaphore, WINED3D_PRESENT_TRY_WAIT_MS) == WAIT_TIMEOUT)
            {
                TRACE_(dcomplayers)("swapchain %p: no slot of the frame latency in %u ms.\n", swapchain,
                        WINED3D_PRESENT_TRY_WAIT_MS);
                return WINED3DOK_PRESENT_BUSY;
            }
        }
        else
        {
            WaitForSingleObject(swapchain->frame_latency_semaphore, INFINITE);
        }
    }
    flags &= ~WINED3D_PRESENT_TRY_WAIT;

    wined3d_mutex_lock();

    dcomp_scene_collect(swapchain);

    if ((flags & WINED3D_PRESENT_CAPTURE_ONLY) && !swapchain->dcomp_frame)
    {
        struct wined3d_dcomp_frame *frame;

        if (!(frame = calloc(1, sizeof(*frame))))
        {
            if (!(desc->flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
                ReleaseSemaphore(swapchain->frame_latency_semaphore, 1, NULL);
            wined3d_mutex_unlock();
            return E_OUTOFMEMORY;
        }
        frame->refcount = 1;
        frame->owner = swapchain;
        frame->layer_buffer = -1;
        /* earlier presents of this swap chain may still run on the CS: release store, see dcomp_cs_frame */
        InterlockedExchangePointer((void **)&swapchain->dcomp_frame, frame);
    }

    if (!swapchain->back_buffers)
    {
        WARN("Swapchain doesn't have a backbuffer, returning WINED3DERR_INVALIDCALL.\n");
        wined3d_mutex_unlock();
        return WINED3DERR_INVALIDCALL;
    }

    if ((swapchain->app_has_scene || (flags & WINED3D_PRESENT_CAPTURE_ONLY)) && !(flags & WINED3D_PRESENT_CLEAR_ONLY)
            && wined3d_get_renderer() == WINED3D_RENDERER_OPENGL
            && ((flags & WINED3D_PRESENT_CAPTURE_ONLY) || dcomp_gpu_scene_capture(&swapchain->app_scene, swapchain->app_layered))
            && (hr = dcomp_prepare_gpu_frame(swapchain)) != S_OK)
    {
        if (hr == S_FALSE)
        {
            TRACE_(dcomplayers)("swapchain %p: frame kept on the CPU, the back buffer cannot be blitted.\n", swapchain);
            goto gpu_frame_done;
        }
        if (!(desc->flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
            ReleaseSemaphore(swapchain->frame_latency_semaphore, 1, NULL);
        wined3d_mutex_unlock();
        return hr;
    }
gpu_frame_done:
    if (TRACE_ON(dcomplayers) && swapchain->app_has_scene && !(flags & WINED3D_PRESENT_CLEAR_ONLY))
        TRACE_(dcomplayers)("swapchain %p: bound present, frame %p, gpu texture %p.\n", swapchain,
                swapchain->dcomp_frame, swapchain->dcomp_frame ? swapchain->dcomp_frame->gpu_texture : NULL);

    if (swapchain->app_has_scene && GetClientRect(swapchain->win_handle, &client)
            && client.right > 0 && client.bottom > 0
            && (!swapchain->app_surface
                || swapchain->app_surface->resource.width != (unsigned int)client.right
                || swapchain->app_surface->resource.height != (unsigned int)client.bottom))
    {
        /* resize: the CS's composite texture is replaced in place, so the CS must be idle (once per size) */
        dcomp_scene_drain(swapchain);
        dcomp_scene_collect(swapchain);
        if (FAILED(hr = dcomp_surface_for_window(swapchain, swapchain->win_handle, &surface)))
        {
            if (!(desc->flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
                ReleaseSemaphore(swapchain->frame_latency_semaphore, 1, NULL);
            wined3d_mutex_unlock();
            return hr;
        }
        if (surface && FAILED(hr = dcomp_background_for_window(swapchain, swapchain->win_handle,
                surface->resource.width, surface->resource.height, &background)))
        {
            wined3d_texture_decref(surface);
            if (!(desc->flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
                ReleaseSemaphore(swapchain->frame_latency_semaphore, 1, NULL);
            wined3d_mutex_unlock();
            return hr;
        }
        if (swapchain->composite_texture) wined3d_texture_decref(swapchain->composite_texture);
        dcomp_background_release(swapchain->dcomp_background);
        swapchain->composite_texture = surface;
        swapchain->dcomp_background = background;
        /* the application side's own references to the same objects */
        if (surface) wined3d_texture_incref(surface);
        if (swapchain->app_surface) wined3d_texture_decref(swapchain->app_surface);
        swapchain->app_surface = surface;
        if (background) ++background->refcount;
        dcomp_background_release(swapchain->app_background);
        swapchain->app_background = background;
    }

    if (!src_rect)
    {
        SetRect(&s, 0, 0, desc->backbuffer_width, desc->backbuffer_height);
        src_rect = &s;
    }

    if (!dst_rect)
    {
        if (!desc->windowed)
            SetRect(&d, 0, 0, desc->backbuffer_width, desc->backbuffer_height);
        else
            GetClientRect(swapchain->win_handle, &d);
        dst_rect = &d;
    }

    if (repaint) InterlockedExchange(&swapchain->dcomp_repaint_queued, TRUE);
    hr = wined3d_cs_emit_present(swapchain->device->cs, swapchain, src_rect,
            dst_rect, dst_window_override, swap_interval, flags);
    if (!(flags & WINED3D_PRESENT_CLEAR_ONLY) && swapchain->dcomp_frame) ++swapchain->dcomp_frame->presents;
    if (swapchain->app_has_scene && !(flags & WINED3D_PRESENT_CAPTURE_ONLY))
    {
        swapchain->app_scene_shown = hr == WINED3D_OK;
        swapchain->app_scene_content = dcomp_scene_content(&swapchain->app_scene);
    }
    if (repaint && hr != WINED3D_OK) InterlockedExchange(&swapchain->dcomp_repaint_queued, FALSE);
    /* No drain after a clear-only present (C): the scene it composes is the CS's own, released only after the CS
     * hands it back. WINE_DCOMP_DRAIN=1 restores the drain. */
    if (swapchain->app_has_scene && (flags & WINED3D_PRESENT_CLEAR_ONLY) && dcomp_drain_mode())
        dcomp_scene_drain(swapchain);

    wined3d_mutex_unlock();

    return hr;
}

HRESULT CDECL wined3d_swapchain_get_front_buffer_data(const struct wined3d_swapchain *swapchain,
        struct wined3d_texture *dst_texture, unsigned int sub_resource_idx)
{
    RECT src_rect, dst_rect;

    TRACE("swapchain %p, dst_texture %p, sub_resource_idx %u.\n", swapchain, dst_texture, sub_resource_idx);

    SetRect(&src_rect, 0, 0, swapchain->front_buffer->resource.width, swapchain->front_buffer->resource.height);
    dst_rect = src_rect;

    if (swapchain->state.desc.windowed)
    {
        MapWindowPoints(swapchain->win_handle, NULL, (POINT *)&dst_rect, 2);
        FIXME("Using destination rect %s in windowed mode, this is likely wrong.\n",
                wine_dbgstr_rect(&dst_rect));
    }

    return wined3d_device_context_blt(&swapchain->device->cs->c, dst_texture, sub_resource_idx, &dst_rect,
            swapchain->front_buffer, 0, &src_rect, 0, NULL, WINED3D_TEXF_POINT);
}

struct wined3d_texture * CDECL wined3d_swapchain_get_back_buffer(const struct wined3d_swapchain *swapchain,
        UINT back_buffer_idx)
{
    TRACE("swapchain %p, back_buffer_idx %u.\n",
            swapchain, back_buffer_idx);

    /* Return invalid if there is no backbuffer array, otherwise it will
     * crash when ddraw is used (there swapchain->back_buffers is always
     * NULL). We need this because this function is called from
     * stateblock_init_default_state() to get the default scissorrect
     * dimensions. */
    if (!swapchain->back_buffers || back_buffer_idx >= swapchain->state.desc.backbuffer_count)
    {
        WARN("Invalid back buffer index.\n");
        /* Native d3d9 doesn't set NULL here, just as wine's d3d9. But set it
         * here in wined3d to avoid problems in other libs. */
        return NULL;
    }

    TRACE("Returning back buffer %p.\n", swapchain->back_buffers[back_buffer_idx]);

    return swapchain->back_buffers[back_buffer_idx];
}

struct wined3d_texture * CDECL wined3d_swapchain_get_front_buffer(const struct wined3d_swapchain *swapchain)
{
    TRACE("swapchain %p.\n", swapchain);

    return swapchain->front_buffer;
}

struct wined3d_output * wined3d_swapchain_get_output(const struct wined3d_swapchain *swapchain)
{
    TRACE("swapchain %p.\n", swapchain);

    return swapchain->state.desc.output;
}

HRESULT CDECL wined3d_swapchain_get_raster_status(const struct wined3d_swapchain *swapchain,
        struct wined3d_raster_status *raster_status)
{
    struct wined3d_output *output;

    TRACE("swapchain %p, raster_status %p.\n", swapchain, raster_status);

    output = wined3d_swapchain_get_output(swapchain);
    if (!output)
    {
        ERR("Failed to get output from swapchain %p.\n", swapchain);
        return E_FAIL;
    }

    return wined3d_output_get_raster_status(output, raster_status);
}

struct wined3d_swapchain_state * CDECL wined3d_swapchain_get_state(struct wined3d_swapchain *swapchain)
{
    return &swapchain->state;
}

HRESULT CDECL wined3d_swapchain_get_display_mode(const struct wined3d_swapchain *swapchain,
        struct wined3d_display_mode *mode, enum wined3d_display_rotation *rotation)
{
    struct wined3d_output *output;
    HRESULT hr;

    TRACE("swapchain %p, mode %p, rotation %p.\n", swapchain, mode, rotation);

    if (!(output = wined3d_swapchain_get_output(swapchain)))
    {
        ERR("Failed to get output from swapchain %p.\n", swapchain);
        return E_FAIL;
    }

    hr = wined3d_output_get_display_mode(output, mode, rotation);

    TRACE("Returning w %u, h %u, refresh rate %u, format %s.\n",
            mode->width, mode->height, mode->refresh_rate, debug_d3dformat(mode->format_id));

    return hr;
}

struct wined3d_device * CDECL wined3d_swapchain_get_device(const struct wined3d_swapchain *swapchain)
{
    TRACE("swapchain %p.\n", swapchain);

    return swapchain->device;
}

void CDECL wined3d_swapchain_get_desc(const struct wined3d_swapchain *swapchain,
        struct wined3d_swapchain_desc *desc)
{
    TRACE("swapchain %p, desc %p.\n", swapchain, desc);

    *desc = swapchain->state.desc;
}

HRESULT CDECL wined3d_swapchain_set_gamma_ramp(const struct wined3d_swapchain *swapchain,
        uint32_t flags, const struct wined3d_gamma_ramp *ramp)
{
    struct wined3d_output *output;

    TRACE("swapchain %p, flags %#x, ramp %p.\n", swapchain, flags, ramp);

    if (flags)
        FIXME("Ignoring flags %#x.\n", flags);

    if (!(output = wined3d_swapchain_get_output(swapchain)))
    {
        ERR("Failed to get output from swapchain %p.\n", swapchain);
        return E_FAIL;
    }

    return wined3d_output_set_gamma_ramp(output, ramp);
}

void CDECL wined3d_swapchain_set_palette(struct wined3d_swapchain *swapchain, struct wined3d_palette *palette)
{
    TRACE("swapchain %p, palette %p.\n", swapchain, palette);

    wined3d_cs_finish(swapchain->device->cs, WINED3D_CS_QUEUE_DEFAULT);

    swapchain->palette = palette;
}

HRESULT CDECL wined3d_swapchain_get_gamma_ramp(const struct wined3d_swapchain *swapchain,
        struct wined3d_gamma_ramp *ramp)
{
    struct wined3d_output *output;

    TRACE("swapchain %p, ramp %p.\n", swapchain, ramp);

    if (!(output = wined3d_swapchain_get_output(swapchain)))
    {
        ERR("Failed to get output from swapchain %p.\n", swapchain);
        return E_FAIL;
    }

    return wined3d_output_get_gamma_ramp(output, ramp);
}

static void swapchain_blit_gdi_texture(struct wined3d_swapchain *swapchain,
        struct wined3d_context *context, struct wined3d_texture *texture,
        const RECT *src_rect, const RECT *dst_rect)
{
    D3DKMT_DESTROYDCFROMMEMORY destroy_desc;
    D3DKMT_CREATEDCFROMMEMORY create_desc;
    const struct wined3d_format *format;
    unsigned int row_pitch, slice_pitch;
    NTSTATUS status;
    HBITMAP bitmap;
    HDC src_dc;

    format = texture->resource.format;
    if (!format->ddi_format)
    {
        WARN("Cannot create a DC for format %s.\n", debug_d3dformat(format->id));
        return;
    }

    wined3d_texture_load_location(texture, 0, context, WINED3D_LOCATION_SYSMEM);
    wined3d_texture_get_pitch(texture, 0, &row_pitch, &slice_pitch);

    create_desc.pMemory = texture->resource.heap_memory;
    create_desc.Format = format->ddi_format;
    create_desc.Width = wined3d_texture_get_level_width(texture, 0);
    create_desc.Height = wined3d_texture_get_level_height(texture, 0);
    create_desc.Pitch = row_pitch;
    create_desc.hDeviceDc = CreateCompatibleDC(NULL);
    create_desc.pColorTable = NULL;

    status = D3DKMTCreateDCFromMemory(&create_desc);
    DeleteDC(create_desc.hDeviceDc);
    if (status)
    {
        WARN("Failed to create DC, status %#lx.\n", status);
        return;
    }

    src_dc = create_desc.hDc;
    bitmap = create_desc.hBitmap;

    TRACE("Created source DC %p, bitmap %p for texture %p.\n", src_dc, bitmap, texture);

    if (!StretchBlt(swapchain->dc, dst_rect->left, dst_rect->top, dst_rect->right - dst_rect->left,
            dst_rect->bottom - dst_rect->top, src_dc, src_rect->left, src_rect->top,
            src_rect->right - src_rect->left, src_rect->bottom - src_rect->top, SRCCOPY))
        ERR("Failed to blit.\n");

    destroy_desc.hDc = src_dc;
    destroy_desc.hBitmap = bitmap;
    if ((status = D3DKMTDestroyDCFromMemory(&destroy_desc)))
        ERR("Failed to destroy src dc, status %#lx.\n", status);
}

/* The is a fallback for cases where we e.g. can't create a GL context or
 * Vulkan swapchain for the swapchain window. */
static void swapchain_blit_gdi(struct wined3d_swapchain *swapchain,
        struct wined3d_context *context, const RECT *src_rect, const RECT *dst_rect)
{
    static unsigned int once;

    TRACE("swapchain %p, context %p, src_rect %s, dst_rect %s.\n",
            swapchain, context, wine_dbgstr_rect(src_rect), wine_dbgstr_rect(dst_rect));

    if (!once++)
        FIXME("Using GDI present.\n");

    swapchain_blit_gdi_texture(swapchain, context, swapchain->back_buffers[0], src_rect, dst_rect);
}

/* A GL context is provided by the caller */
static void swapchain_blit(const struct wined3d_swapchain *swapchain,
        struct wined3d_context *context, const RECT *src_rect, const RECT *dst_rect)
{
    struct wined3d_texture *texture = swapchain->back_buffers[0];
    struct wined3d_device *device = swapchain->device;
    enum wined3d_texture_filter_type filter;
    DWORD location;

    TRACE("swapchain %p, context %p, src_rect %s, dst_rect %s.\n",
            swapchain, context, wine_dbgstr_rect(src_rect), wine_dbgstr_rect(dst_rect));

    if ((src_rect->right - src_rect->left == dst_rect->right - dst_rect->left
            && src_rect->bottom - src_rect->top == dst_rect->bottom - dst_rect->top)
            || is_complex_fixup(texture->resource.format->color_fixup))
        filter = WINED3D_TEXF_NONE;
    else
        filter = WINED3D_TEXF_LINEAR;

    location = WINED3D_LOCATION_TEXTURE_RGB;
    if (texture->resource.multisample_type)
        location = WINED3D_LOCATION_RB_RESOLVED;

    wined3d_texture_validate_location(texture, 0, WINED3D_LOCATION_DRAWABLE);
    device->blitter->ops->blitter_blit(device->blitter, WINED3D_BLIT_OP_COLOR_BLIT, context, texture, 0,
            location, src_rect, texture, 0, WINED3D_LOCATION_DRAWABLE, dst_rect, NULL, filter, NULL);
    wined3d_texture_invalidate_location(texture, 0, WINED3D_LOCATION_DRAWABLE);
}

static void swapchain_gl_set_swap_interval(struct wined3d_swapchain *swapchain,
        struct wined3d_context_gl *context_gl, unsigned int swap_interval)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;

    swap_interval = swap_interval <= 4 ? swap_interval : 1;
    if (swapchain->swap_interval == swap_interval)
        return;

    swapchain->swap_interval = swap_interval;

    if (!gl_info->supported[WGL_EXT_SWAP_CONTROL])
        return;

    if (!GL_EXTCALL(wglSwapIntervalEXT(swap_interval)))
    {
        ERR("Failed to set swap interval %u for context %p, last error %#lx.\n",
                swap_interval, context_gl, GetLastError());
    }
}

/* Context activation is done by the caller. */
static void wined3d_swapchain_gl_rotate(struct wined3d_swapchain *swapchain, struct wined3d_context *context)
{
    struct wined3d_texture_sub_resource *sub_resource;
    struct wined3d_texture_gl *texture, *texture_prev;
    struct gl_texture tex0;
    GLuint rb0;
    DWORD locations0;
    unsigned int i;
    static const DWORD supported_locations = WINED3D_LOCATION_TEXTURE_RGB | WINED3D_LOCATION_RB_MULTISAMPLE;

    if (swapchain->state.desc.backbuffer_count < 2)
        return;

    texture_prev = wined3d_texture_gl(swapchain->back_buffers[0]);

    /* Back buffer 0 is already in the draw binding. */
    tex0 = texture_prev->texture_rgb;
    rb0 = texture_prev->rb_multisample;
    locations0 = texture_prev->t.sub_resources[0].locations;

    for (i = 1; i < swapchain->state.desc.backbuffer_count; ++i)
    {
        texture = wined3d_texture_gl(swapchain->back_buffers[i]);
        sub_resource = &texture->t.sub_resources[0];

        if (!(sub_resource->locations & supported_locations))
            wined3d_texture_load_location(&texture->t, 0, context, texture->t.resource.draw_binding);

        texture_prev->texture_rgb = texture->texture_rgb;
        texture_prev->rb_multisample = texture->rb_multisample;

        wined3d_texture_validate_location(&texture_prev->t, 0, sub_resource->locations & supported_locations);
        wined3d_texture_invalidate_location(&texture_prev->t, 0, ~(sub_resource->locations & supported_locations));

        texture_prev = texture;
    }

    texture_prev->texture_rgb = tex0;
    texture_prev->rb_multisample = rb0;

    wined3d_texture_validate_location(&texture_prev->t, 0, locations0 & supported_locations);
    wined3d_texture_invalidate_location(&texture_prev->t, 0, ~(locations0 & supported_locations));

    device_invalidate_state(swapchain->device, STATE_FRAMEBUFFER);

    swapchain->current_buffer_index++;
    swapchain->current_buffer_index %= swapchain->state.desc.backbuffer_count;
}

static bool swapchain_present_is_partial_copy(struct wined3d_swapchain *swapchain, const RECT *dst_rect)
{
    enum wined3d_swap_effect swap_effect = swapchain->state.desc.swap_effect;
    const struct wined3d_swapchain_desc *desc = &swapchain->state.desc;
    unsigned int width, height;

    if (swap_effect != WINED3D_SWAP_EFFECT_COPY && swap_effect != WINED3D_SWAP_EFFECT_COPY_VSYNC)
        return false;

    if (!desc->windowed)
    {
        width = desc->backbuffer_width;
        height = desc->backbuffer_height;
    }
    else
    {
        RECT client_rect;
        GetClientRect(swapchain->win_handle, &client_rect);
        width = client_rect.right - client_rect.left;
        height = client_rect.bottom - client_rect.top;
    }

    if ((dst_rect->left && dst_rect->right) || abs(dst_rect->right - dst_rect->left) != width)
        return true;
    if ((dst_rect->top && dst_rect->bottom) || abs(dst_rect->bottom - dst_rect->top) != height)
        return true;

    return false;
}

static BOOL dcomp_read_texture(struct wined3d_dcomp_frame *frame,
        struct wined3d_texture *texture, struct wined3d_context *context)
{
    unsigned int pitch, slice, x, y, width = texture->resource.width, height = texture->resource.height;
    uint32_t *pixels;

    if (!width || !height || width > SIZE_MAX / sizeof(*pixels) / height) return FALSE;
    if (!wined3d_texture_load_location(texture, 0, context, WINED3D_LOCATION_SYSMEM)) return FALSE;
    if (!(pixels = malloc((size_t)width * height * sizeof(*pixels)))) return FALSE;
    wined3d_texture_get_pitch(texture, 0, &pitch, &slice);
    for (y = 0; y < height; ++y)
    {
        const uint32_t *row = (const uint32_t *)((const BYTE *)texture->resource.heap_memory + y * pitch);
        for (x = 0; x < width; ++x)
        {
            uint32_t p = row[x];
            if (texture->resource.format->id == WINED3DFMT_R8G8B8A8_UNORM)
                p = (p & 0xff00ff00) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
            pixels[y * width + x] = p;
        }
    }
    free(frame->pixels);
    frame->pixels = pixels;
    frame->width = width;
    frame->height = height;
    ++frame->cpu_readbacks;
    return TRUE;
}

/* A retained composition frame from CPU pixels (e.g. a mapped copy of a DirectComposition surface), so callers never
 * touch a GL context outside the CS thread. 32-bit premultiplied pixels, BGRA unless rgba is set. The caller owns the
 * initial reference and releases it with wined3d_dcomp_frame_release. */
struct wined3d_dcomp_frame * CDECL wined3d_dcomp_frame_create_from_pixels(const void *data, unsigned int pitch,
        unsigned int width, unsigned int height, BOOL rgba)
{
    struct wined3d_dcomp_frame *frame;
    unsigned int x, y;

    TRACE("data %p, pitch %u, width %u, height %u, rgba %#x.\n", data, pitch, width, height, rgba);
    if (!data || !width || !height || width > SIZE_MAX / sizeof(*frame->pixels) / height)
        return NULL;
    if (!(frame = calloc(1, sizeof(*frame))))
        return NULL;
    if (!(frame->pixels = malloc((size_t)width * height * sizeof(*frame->pixels))))
    {
        free(frame);
        return NULL;
    }
    for (y = 0; y < height; ++y)
    {
        const uint32_t *row = (const uint32_t *)((const BYTE *)data + (size_t)y * pitch);
        for (x = 0; x < width; ++x)
        {
            uint32_t p = row[x];
            if (rgba)
                p = (p & 0xff00ff00) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
            frame->pixels[y * width + x] = p;
        }
    }
    frame->refcount = 1;
    frame->width = width;
    frame->height = height;
    ++frame->cpu_readbacks;
    return frame;
}

/* Under wined3d_mutex. Whether the compositor is done with the buffer of a paired frame, so its texture may be drawn
 * into again (WGL_LAYER_RELEASED_BUFFERS_WINE; the query takes no GL context). A frame with no layer is free. A buffer
 * the last present showed, or one the compositor still holds, is not: the caller then fills a new frame, and the scene
 * is composed on the CPU until the pair is made again. Nothing waits. */
static BOOL dcomp_frame_buffer_released(struct wined3d_dcomp_frame *frame)
{
    struct wined3d_dcomp_frame *host;
    GLint released = 0;

    if (!frame->pair) return TRUE;
    host = &frame->pair->host;
    if (!host->layer) return TRUE;
    if (host->layer_buffer == (int)frame->pair_index) return FALSE;
    if (!host->layer_query || !host->layer_query(host->layer, WGL_LAYER_RELEASED_BUFFERS_WINE, &released))
        return FALSE;
    return (released >> frame->pair_index) & 1;
}

/* The copy is queued on the device's immediate context, behind everything the application queued before it there
 * (the draw it ended with EndDraw), so no thread waits for rendering: the composition that uses the frame is queued
 * later on the same command stream. A reused frame is one no scene holds: scene publication drains the command
 * stream before it replaces frame references, so no queued composition reads it, and the CPU pixels the reference
 * compositor downloaded from it before can be dropped here. */
struct wined3d_dcomp_frame * CDECL wined3d_dcomp_frame_create_from_texture(struct wined3d_swapchain *swapchain,
        struct wined3d_texture *texture, struct wined3d_dcomp_frame *reuse)
{
    struct wined3d_resource *source = &texture->resource;
    struct wined3d_resource_desc desc = {0};
    struct wined3d_dcomp_frame *frame = NULL;
    struct wined3d_texture *copy = NULL;

    TRACE("swapchain %p, texture %p, reuse %p.\n", swapchain, texture, reuse);

    if (source->device != swapchain->device || source->type != WINED3D_RTYPE_TEXTURE_2D
            || (source->format->id != WINED3DFMT_B8G8R8A8_UNORM && source->format->id != WINED3DFMT_R8G8B8A8_UNORM)
            || source->multisample_type != WINED3D_MULTISAMPLE_NONE || !source->width || !source->height
            || source->width > 8192 || source->height > 8192)
        return NULL;

    wined3d_mutex_lock();
    /* Frames the CS has finished with come back with their retired scenes. If a scene still queued holds the frame
     * to refill, wait for the CS to take it (C, condition 1): two frames per surface, without a drain. */
    dcomp_scene_collect(swapchain);
    while (reuse && reuse->refcount > 1 && swapchain->dcomp_scenes_pending)
    {
        ++swapchain->dcomp_scene_waits;
        WaitForSingleObject(swapchain->dcomp_retired_event, INFINITE);
        dcomp_scene_collect(swapchain);
    }
    if (reuse && reuse->refcount == 1 && reuse->gpu_texture && !reuse->owner
            && reuse->gpu_texture->resource.width == source->width
            && reuse->gpu_texture->resource.height == source->height
            && reuse->gpu_texture->resource.format->id == source->format->id
            && dcomp_frame_buffer_released(reuse))
    {
        frame = reuse;
        ++frame->refcount;
    }
    else
    {
        desc.resource_type = WINED3D_RTYPE_TEXTURE_2D;
        desc.format = source->format->id;
        desc.multisample_type = WINED3D_MULTISAMPLE_NONE;
        desc.bind_flags = WINED3D_BIND_RENDER_TARGET | WINED3D_BIND_SHADER_RESOURCE;
        desc.access = WINED3D_RESOURCE_ACCESS_GPU | WINED3D_RESOURCE_ACCESS_MAP_R;
        desc.width = source->width;
        desc.height = source->height;
        desc.depth = 1;
        if (!(frame = calloc(1, sizeof(*frame)))
                || FAILED(wined3d_texture_create(swapchain->device, &desc, 1, 1, 0,
                        NULL, NULL, &wined3d_null_parent_ops, &copy)))
        {
            free(frame);
            wined3d_mutex_unlock();
            return NULL;
        }
        frame->refcount = 1;
        frame->layer_buffer = -1;
        frame->home = swapchain;
        frame->gpu_texture = copy;
    }
    if (FAILED(wined3d_device_context_copy_sub_resource_region(&swapchain->device->cs->c,
            &frame->gpu_texture->resource, 0, 0, 0, 0, source, 0, NULL, 0)))
    {
        dcomp_frame_release(frame);
        wined3d_mutex_unlock();
        return NULL;
    }
    free(frame->pixels);
    frame->pixels = NULL;
    frame->width = source->width;
    frame->height = source->height;
    frame->gpu_valid = TRUE;
    frame->surface = TRUE;
    ++swapchain->dcomp_surface_snapshots;
    wined3d_mutex_unlock();
    return frame;
}

/* The pair's frames must be composition surface snapshots of one swap chain and one size and format, both unpaired
 * or already each other's. The first is buffer 0. */
void CDECL wined3d_dcomp_frame_pair(struct wined3d_dcomp_frame *first, struct wined3d_dcomp_frame *second)
{
    struct dcomp_pair *pair;

    TRACE("first %p, second %p.\n", first, second);

    if (!dcomp_layers_enabled() || !first || !second || first == second) return;
    wined3d_mutex_lock();
    if (first->pair && first->pair == second->pair) goto done;
    if (first->pair || second->pair || !first->surface || !second->surface || first->owner || second->owner
            || !first->gpu_texture || !second->gpu_texture || !first->home || first->home != second->home
            || first->width != second->width || first->height != second->height
            || first->gpu_texture->resource.format->id != second->gpu_texture->resource.format->id
            || !(pair = calloc(1, sizeof(*pair))))
        goto done;
    pair->refcount = 2;
    pair->swapchain = first->home;
    pair->frames[0] = first;
    pair->frames[1] = second;
    pair->host.refcount = 1;
    pair->host.width = first->width;
    pair->host.height = first->height;
    pair->host.layer_buffer = -1;
    pair->host.pair_textures[0] = first->gpu_texture;
    pair->host.pair_textures[1] = second->gpu_texture;
    first->pair_index = 0;
    second->pair_index = 1;
    list_add_tail(&pair->swapchain->dcomp_pairs, &pair->entry);
    WritePointerRelease((void **)&first->pair, pair);
    WritePointerRelease((void **)&second->pair, pair);
    TRACE_(dcomplayers)("Frames %p and %p of swap chain %p are a pair.\n", first, second, pair->swapchain);
done:
    wined3d_mutex_unlock();
}

BOOL CDECL wined3d_dcomp_frame_is_free(struct wined3d_dcomp_frame *frame)
{
    BOOL ret;

    wined3d_mutex_lock();
    ret = frame->refcount == 1;
    wined3d_mutex_unlock();
    return ret;
}

void CDECL wined3d_dcomp_frame_addref(struct wined3d_dcomp_frame *frame)
{
    TRACE("frame %p.\n", frame);
    wined3d_mutex_lock();
    ++frame->refcount;
    wined3d_mutex_unlock();
}

void CDECL wined3d_dcomp_frame_release(struct wined3d_dcomp_frame *frame)
{
    TRACE("frame %p.\n", frame);
    wined3d_mutex_lock();
    dcomp_frame_release(frame);
    wined3d_mutex_unlock();
}

static BOOL swapchain_capture_frame(struct wined3d_swapchain *swapchain, struct wined3d_context *context, BOOL unbound)
{
    struct wined3d_texture *texture = swapchain->back_buffers[0];
    struct wined3d_dcomp_frame *frame = dcomp_cs_frame(swapchain);

    if (!frame) return FALSE;
    if (wined3d_get_renderer() == WINED3D_RENDERER_OPENGL && (unbound || dcomp_gpu_scene_capture(&swapchain->target_scene, swapchain->dcomp_target_layered))
            && frame->gpu_texture && frame->gpu_texture->resource.width == texture->resource.width
            && frame->gpu_texture->resource.height == texture->resource.height
            && frame->gpu_texture->resource.format->id == texture->resource.format->id
            && (texture->resource.format_caps & WINED3D_FORMAT_CAP_FBO_ATTACHABLE)
            && wined3d_context_gl(context)->gl_info->fbo_ops.glBlitFramebuffer)
    {
        RECT rect = {0, 0, texture->resource.width, texture->resource.height};
        DWORD location;

        if (!wined3d_texture_load_location(texture, 0, context, WINED3D_LOCATION_TEXTURE_RGB)
                || !wined3d_texture_prepare_location(frame->gpu_texture, 0, context, WINED3D_LOCATION_TEXTURE_RGB))
            return FALSE;
        location = swapchain->device->blitter->ops->blitter_blit(swapchain->device->blitter,
                WINED3D_BLIT_OP_COLOR_BLIT, context, texture, 0, WINED3D_LOCATION_TEXTURE_RGB, &rect,
                frame->gpu_texture, 0, WINED3D_LOCATION_TEXTURE_RGB, &rect, NULL, WINED3D_TEXF_POINT, NULL);
        if (!location) return FALSE;
        wined3d_texture_validate_location(frame->gpu_texture, 0, location);
        wined3d_texture_invalidate_location(frame->gpu_texture, 0, ~location);
        free(frame->pixels);
        frame->pixels = NULL;
        frame->width = texture->resource.width;
        frame->height = texture->resource.height;
        frame->gpu_valid = TRUE;
        ++frame->gpu_captures;
        return TRUE;
    }
    wined3d_texture_load_location(texture, 0, context, texture->resource.draw_binding);
    wined3d_texture_invalidate_location(texture, 0, WINED3D_LOCATION_SYSMEM);
    if (!dcomp_read_texture(frame, texture, context)) return FALSE;
    frame->gpu_valid = FALSE;
    return TRUE;
}

/* Per-pixel isolation avoids allocating one full-window surface per group.
 * Scene entries retain contentless ancestors; clipping is evaluated in each
 * ancestor's own (pre-offset/pre-2D-transform) coordinates. */
struct dcomp_color
{
    float r, g, b, a;
};

struct dcomp_sample_transform
{
    float inv11, inv12, inv21, inv22;
    BOOL valid;
};

static BOOL dcomp_inside_corner(float u, float v, float cx, float cy, float rx, float ry)
{
    float x, y;
    if (rx <= 0.0f || ry <= 0.0f) return TRUE;
    x = (u - cx) / rx;
    y = (v - cy) / ry;
    return x * x + y * y <= 1.0f;
}

/* F (WineExplorer docs/DCOMP_SURFACE_FRAMES.md): the CPU compositor's per-pixel paths called ucrtbase's fminf and
 * fmaxf, which are not inlined in a PE build. These helpers are the same functions (musl's, as ucrtbase uses: a NaN
 * argument returns the other one, signed zeros per C99 F.9.9.2), so the output is identical by construction.
 * WINE_DCOMP_CPU_FAST=0 restores the calls and the per-pixel antialiasing test everywhere. */
static BOOL dcomp_cpu_fast(void)
{
    static int fast = -1;
    const char *env;

    if (fast < 0)
    {
        fast = !((env = getenv("WINE_DCOMP_CPU_FAST")) && *env == '0');
        if (!fast) FIXME("WINE_DCOMP_CPU_FAST=0: the CPU compositor calls fminf/fmaxf and tests every pixel.\n");
    }
    return fast;
}

static inline BOOL dcomp_signbitf(float f)
{
    uint32_t bits;

    memcpy(&bits, &f, sizeof(bits));
    return bits >> 31;
}

static inline float dcomp_fmaxf_inline(float x, float y)
{
    if (x != x) return y;
    if (y != y) return x;
    if (dcomp_signbitf(x) != dcomp_signbitf(y)) return dcomp_signbitf(x) ? y : x;
    return x < y ? y : x;
}

static inline float dcomp_fminf_inline(float x, float y)
{
    if (x != x) return y;
    if (y != y) return x;
    if (dcomp_signbitf(x) != dcomp_signbitf(y)) return dcomp_signbitf(x) ? x : y;
    return x < y ? x : y;
}

static inline float dcomp_fmaxf(BOOL fast, float x, float y)
{
    return fast ? dcomp_fmaxf_inline(x, y) : fmaxf(x, y);
}

static inline float dcomp_fminf(BOOL fast, float x, float y)
{
    return fast ? dcomp_fminf_inline(x, y) : fminf(x, y);
}

static BOOL dcomp_inside_clip(const struct wined3d_dcomp_layer *layer, float u, float v)
{
    const struct wined3d_dcomp_clip_rect *rect = &layer->clip_rect;
    float cx, cy;
    if (!layer->has_clip) return TRUE;
    if (u < rect->left || u >= rect->right || v < rect->top || v >= rect->bottom) return FALSE;

    cx = rect->left + layer->radius_tl_x; cy = rect->top + layer->radius_tl_y;
    if (u < cx && v < cy && !dcomp_inside_corner(u, v, cx, cy, layer->radius_tl_x, layer->radius_tl_y))
        return FALSE;
    cx = rect->right - layer->radius_tr_x; cy = rect->top + layer->radius_tr_y;
    if (u > cx && v < cy && !dcomp_inside_corner(u, v, cx, cy, layer->radius_tr_x, layer->radius_tr_y))
        return FALSE;
    cx = rect->left + layer->radius_bl_x; cy = rect->bottom - layer->radius_bl_y;
    if (u < cx && v > cy && !dcomp_inside_corner(u, v, cx, cy, layer->radius_bl_x, layer->radius_bl_y))
        return FALSE;
    cx = rect->right - layer->radius_br_x; cy = rect->bottom - layer->radius_br_y;
    if (u > cx && v > cy && !dcomp_inside_corner(u, v, cx, cy, layer->radius_br_x, layer->radius_br_y))
        return FALSE;
    return TRUE;
}

static void dcomp_blend(struct dcomp_color *dst, const struct dcomp_color *src, float opacity)
{
    float inverse_alpha = 1.0f - src->a * opacity;
    dst->r = src->r * opacity + dst->r * inverse_alpha;
    dst->g = src->g * opacity + dst->g * inverse_alpha;
    dst->b = src->b * opacity + dst->b * inverse_alpha;
    dst->a = src->a * opacity + dst->a * inverse_alpha;
}

static struct dcomp_color dcomp_sample_bitmap(const struct wined3d_dcomp_layer *layer, float u, float v)
{
    const struct wined3d_dcomp_frame *frame = layer->frame;
    struct dcomp_color color = {0};
    float fx, fy, weight;
    int x, y, ix, iy;
    unsigned int i, j;
    uint32_t pixel;

    if (!layer->interpolation_mode)
    {
        pixel = frame->pixels[(unsigned int)v * frame->width + (unsigned int)u];
        return (struct dcomp_color){((pixel >> 16) & 0xff) / 255.0f,
                ((pixel >> 8) & 0xff) / 255.0f, (pixel & 0xff) / 255.0f,
                layer->ignore_alpha ? 1.0f : (pixel >> 24) / 255.0f};
    }
    /* Coordinates address texel centers. Interpolate premultiplied components
     * together, clamping taps to the bitmap, not into unrelated frame memory. */
    x = floorf(u - 0.5f); y = floorf(v - 0.5f);
    fx = u - 0.5f - x; fy = v - 0.5f - y;
    for (j = 0; j < 2; ++j)
        for (i = 0; i < 2; ++i)
        {
            ix = max(0, min((int)frame->width - 1, x + (int)i));
            iy = max(0, min((int)frame->height - 1, y + (int)j));
            pixel = frame->pixels[iy * frame->width + ix];
            weight = (i ? fx : 1.0f - fx) * (j ? fy : 1.0f - fy);
            color.r += ((pixel >> 16) & 0xff) / 255.0f * weight;
            color.g += ((pixel >> 8) & 0xff) / 255.0f * weight;
            color.b += (pixel & 0xff) / 255.0f * weight;
            color.a += (layer->ignore_alpha ? 1.0f : (pixel >> 24) / 255.0f) * weight;
        }
    return color;
}

static void dcomp_render_pixel(const struct wined3d_dcomp_target_scene *scene,
        const struct dcomp_sample_transform *transforms, unsigned int index,
        float x, float y, float sample_x, float sample_y,
        float inherited_opacity, struct dcomp_color *destination)
{
    const struct wined3d_dcomp_layer *layer = &scene->layers[index];
    const struct dcomp_sample_transform *transform = &transforms[index];
    const struct wined3d_dcomp_frame *frame = layer->frame;
    struct dcomp_color isolated = {0}, color;
    struct dcomp_color *output = destination;
    float px = x - layer->m31, py = y - layer->m32;
    float u, v, center_u, center_v, opacity = inherited_opacity * layer->opacity, content_opacity = opacity;
    unsigned int child;

    if (!transform->valid || opacity <= 0.0f) return;
    center_u = u = px * transform->inv11 + py * transform->inv21;
    center_v = v = px * transform->inv12 + py * transform->inv22;
    if (layer->soft_border)
    {
        px = sample_x - layer->m31; py = sample_y - layer->m32;
        u = px * transform->inv11 + py * transform->inv21;
        v = px * transform->inv12 + py * transform->inv22;
    }
    if (!dcomp_inside_clip(layer, u, v)) return;

    /* LAYER starts its subtree at unit opacity, then blends the result once.
     * MULTIPLY instead passes effective opacity to each descendant surface. */
    if (!layer->opacity_mode)
    {
        output = &isolated;
        content_opacity = 1.0f;
    }
    if (frame && frame->pixels && u >= 0.0f && v >= 0.0f && u < frame->width && v < frame->height)
    {
        /* Edge coverage must not change the selected bitmap interpolation.
         * Partial pixels extend the nearest texel at the bitmap boundary. */
        BOOL fast = dcomp_cpu_fast();

        color = dcomp_sample_bitmap(layer, dcomp_fmaxf(fast, 0.0f, dcomp_fminf(fast, frame->width - 0.5f, center_u)),
                dcomp_fmaxf(fast, 0.0f, dcomp_fminf(fast, frame->height - 0.5f, center_v)));
        dcomp_blend(output, &color, content_opacity);
    }
    for (child = index + 1; child < layer->subtree_end; child = scene->layers[child].subtree_end)
        dcomp_render_pixel(scene, transforms, child, x, y, sample_x, sample_y, content_opacity, output);
    if (!layer->opacity_mode) dcomp_blend(destination, &isolated, opacity);
}

/* Conservative boundary detection: a transformed pixel wholly inside a convex
 * clip needs no coverage samples; a bounding box wholly outside cannot touch it.
 * Inconclusive pixels use an independent 8x8 coverage reference. HARD nodes
 * always test the pixel center, even beneath a SOFT ancestor. */
static BOOL dcomp_pixel_needs_aa(const struct wined3d_dcomp_target_scene *scene,
        const struct dcomp_sample_transform *transforms, float x, float y)
{
    BOOL fast = dcomp_cpu_fast();
    unsigned int i, j;
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        const struct dcomp_sample_transform *t = &transforms[i];
        float u[4], v[4], left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
        if (!layer->soft_border || !t->valid) continue;
        for (j = 0; j < 4; ++j)
        {
            float px = x + (j & 1) - layer->m31, py = y + (j >> 1) - layer->m32;
            u[j] = px * t->inv11 + py * t->inv21;
            v[j] = px * t->inv12 + py * t->inv22;
            left = dcomp_fminf(fast, left, u[j]); right = dcomp_fmaxf(fast, right, u[j]);
            top = dcomp_fminf(fast, top, v[j]); bottom = dcomp_fmaxf(fast, bottom, v[j]);
        }
        if (layer->frame && right > 0 && bottom > 0 && left < layer->frame->width && top < layer->frame->height
                && (left < 0 || top < 0 || right > layer->frame->width || bottom > layer->frame->height))
            return TRUE;
        if (layer->has_clip && right > layer->clip_rect.left && bottom > layer->clip_rect.top
                && left < layer->clip_rect.right && top < layer->clip_rect.bottom)
            for (j = 0; j < 4; ++j) if (!dcomp_inside_clip(layer,u[j],v[j])) return TRUE;
    }
    return FALSE;
}

/* F: which pixels of row y can need antialiasing, as a mask for dcomp_pixel_needs_aa. Along a row each corner of a
 * pixel's footprint maps to u, v linear in x, so "the footprint's u/v box overlaps a rectangle" and "it lies inside a
 * rectangle" are x intervals. dcomp_pixel_needs_aa can only say yes where the box overlaps the frame or clip but is
 * not inside it (inside a rounded clip's inner rectangle, every corner is inside the clip). The intervals are padded
 * by 2 px for rounding, and a pixel in the mask still gets the full test, so the decision is the same as before. */
struct dcomp_interval
{
    double lo, hi;
};

/* the x where a * x + k > t, within *i */
static void dcomp_interval_gt(struct dcomp_interval *i, double a, double k, double t)
{
    if (a > 0.0) i->lo = max(i->lo, (t - k) / a);
    else if (a < 0.0) i->hi = min(i->hi, (t - k) / a);
    else if (!(k > t)) i->hi = -INFINITY;
}

static void dcomp_mask_fill(BYTE *mask, unsigned int width, double lo, double hi)
{
    int a, b;

    if (!(hi >= lo)) return;
    a = lo < 0.0 ? 0 : lo > width ? width : (int)floor(lo);
    b = hi < 0.0 ? -1 : hi >= width - 1 ? width - 1 : (int)ceil(hi);
    if (a <= b) memset(mask + a, 1, b - a + 1);
}

/* left/right/top/bottom of the footprint box as k + slope * x; rect L,T,R,B; inner rect for "inside" */
static void dcomp_mask_rect(BYTE *mask, unsigned int width, double au, double ku_min, double ku_max,
        double av, double kv_min, double kv_max, double L, double T, double R, double B,
        double iL, double iT, double iR, double iB)
{
    struct dcomp_interval o = {-INFINITY, INFINITY}, in = {-INFINITY, INFINITY};

    /* overlap: right > L, left < R, bottom > T, top < B */
    dcomp_interval_gt(&o, au, ku_max, L);
    dcomp_interval_gt(&o, -au, -ku_min, -R);
    dcomp_interval_gt(&o, av, kv_max, T);
    dcomp_interval_gt(&o, -av, -kv_min, -B);
    if (!(o.hi >= o.lo)) return;
    /* inside: left > iL, right < iR, top > iT, bottom < iB (strict here; the padding covers the boundary) */
    if (iR > iL && iB > iT)
    {
        dcomp_interval_gt(&in, au, ku_min, iL);
        dcomp_interval_gt(&in, -au, -ku_max, -iR);
        dcomp_interval_gt(&in, av, kv_min, iT);
        dcomp_interval_gt(&in, -av, -kv_max, -iB);
    }
    else
    {
        in.lo = INFINITY;
        in.hi = -INFINITY;
    }
    if (in.hi - in.lo > 4.0)
    {
        dcomp_mask_fill(mask, width, o.lo - 2.0, min(o.hi + 2.0, in.lo + 2.0));
        dcomp_mask_fill(mask, width, max(o.lo - 2.0, in.hi - 2.0), o.hi + 2.0);
    }
    else
    {
        dcomp_mask_fill(mask, width, o.lo - 2.0, o.hi + 2.0);
    }
}

static void dcomp_aa_row_mask(const struct wined3d_dcomp_target_scene *scene,
        const struct dcomp_sample_transform *transforms, unsigned int y, unsigned int width, BYTE *mask)
{
    unsigned int i;

    memset(mask, 0, width);
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        const struct dcomp_sample_transform *t = &transforms[i];
        double au, av, ku, kv, mu, Mu, mv, Mv, rx_l, rx_r, ry_t, ry_b;

        if (!layer->soft_border || !t->valid) continue;
        /* corner (dx, dy) of pixel (x, y): u = inv11 * (x + dx - m31) + inv21 * (y + dy - m32) */
        au = t->inv11;
        av = t->inv12;
        ku = -(double)layer->m31 * t->inv11 + ((double)y - layer->m32) * t->inv21;
        kv = -(double)layer->m31 * t->inv12 + ((double)y - layer->m32) * t->inv22;
        mu = min(min(0.0, (double)t->inv11), min((double)t->inv21, (double)t->inv11 + t->inv21));
        Mu = max(max(0.0, (double)t->inv11), max((double)t->inv21, (double)t->inv11 + t->inv21));
        mv = min(min(0.0, (double)t->inv12), min((double)t->inv22, (double)t->inv12 + t->inv22));
        Mv = max(max(0.0, (double)t->inv12), max((double)t->inv22, (double)t->inv12 + t->inv22));
        if (!isfinite(ku) || !isfinite(kv) || !isfinite(mu + Mu + mv + Mv))
        {
            memset(mask, 1, width);
            return;
        }
        if (layer->frame)
            dcomp_mask_rect(mask, width, au, ku + mu, ku + Mu, av, kv + mv, kv + Mv,
                    0.0, 0.0, layer->frame->width, layer->frame->height,
                    0.0, 0.0, layer->frame->width, layer->frame->height);
        if (layer->has_clip)
        {
            rx_l = max(0.0f, max(layer->radius_tl_x, layer->radius_bl_x));
            rx_r = max(0.0f, max(layer->radius_tr_x, layer->radius_br_x));
            ry_t = max(0.0f, max(layer->radius_tl_y, layer->radius_tr_y));
            ry_b = max(0.0f, max(layer->radius_bl_y, layer->radius_br_y));
            dcomp_mask_rect(mask, width, au, ku + mu, ku + Mu, av, kv + mv, kv + Mv,
                    layer->clip_rect.left, layer->clip_rect.top, layer->clip_rect.right, layer->clip_rect.bottom,
                    layer->clip_rect.left + rx_l, layer->clip_rect.top + ry_t,
                    layer->clip_rect.right - rx_r, layer->clip_rect.bottom - ry_b);
        }
    }
}

/* A target whose client surface the driver made 32-bit (a DirectComposition target in a glass window or a glass window itself,
 * DwmAlpha; on Wayland in any sheet of glass): its frame keeps its alpha on the way to the compositor, which blends it, soft shadows
 * and all. */
static BOOL dcomp_argb_target(HWND hwnd)
{
    HWND root = GetAncestor(hwnd, GA_ROOT);
    ULONG_PTR argb;

    if (!root || !(argb = (ULONG_PTR)GetPropW(hwnd, WINE_DCOMP_ARGB_PROP))) return FALSE;
    return (argb == 2 && root != hwnd) || GetPropW(root, WINE_DWM_ALPHA_PROP);
}

/* The pixels to compose over, for the CS thread. None below a target that keeps its alpha: what is there is the
 * compositor's to show. dcomp_background_for_window knows that only of DwmAlpha, the driver decides with the drawable. */
static struct wined3d_dcomp_background *dcomp_underlay(const struct wined3d_swapchain *swapchain)
{
    struct wined3d_dcomp_background *background = swapchain->dcomp_background;

    return background && background->from_parent && dcomp_argb_target(swapchain->win_handle) ? NULL : background;
}

/* Read the window's GDI backing bitmap, not the screen / GL drawable that
 * contains our previously composed frame. Never bake our output into its own
 * underlay. DIB storage is prepared transactionally, with no retained HDC tied
 * to a caller thread; only the CS selects the bitmap into a temporary DC. */
static BOOL dcomp_has_opaque_cover(const struct wined3d_dcomp_target_scene *scene, const RECT *client)
{
    unsigned int i, x, y, left, top;
    for (i = 0; i < scene->layer_count; ++i)
        if (scene->layers[i].opacity != 1.0f || scene->layers[i].has_clip) return FALSE;
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        const struct wined3d_dcomp_frame *frame = layer->frame;
        BOOL opaque = TRUE;
        if (!frame || (!frame->pixels && !frame->gpu_valid)
                || layer->m11 != 1.0f || layer->m22 != 1.0f || layer->m12 != 0.0f || layer->m21 != 0.0f
                || layer->m31 > 0 || layer->m32 > 0 || floorf(layer->m31) != layer->m31 || floorf(layer->m32) != layer->m32
                || layer->m31 + frame->width < client->right || layer->m32 + frame->height < client->bottom) continue;
        if (layer->ignore_alpha) return TRUE;
        if (!frame->pixels) continue;
        left = -layer->m31; top = -layer->m32;
        for (y = 0; opaque && y < client->bottom; ++y)
            for (x = 0; x < client->right; ++x)
                if ((frame->pixels[(top + y) * frame->width + left + x] >> 24) != 255) { opaque = FALSE; break; }
        if (opaque) return TRUE;
    }
    return FALSE;
}

static BOOL dcomp_capture_background(struct wined3d_swapchain *swapchain, struct wined3d_context *context, BOOL required)
{
    struct wined3d_dcomp_background *background = dcomp_underlay(swapchain);
    unsigned int width = swapchain->composite_texture->resource.width;
    unsigned int height = swapchain->composite_texture->resource.height;
    unsigned int pitch, slice_pitch, x, y;
    HWND source_hwnd = swapchain->win_handle;
    POINT origin = {0, 0};
    HDC source = NULL, memory = NULL;
    HGDIOBJ previous = NULL;
    uint32_t *row;
    BOOL success = FALSE;

    /* before the pixels are read: a repaint that misses the flag then has its pixels read here */
    InterlockedExchange(&swapchain->dcomp_over_window, background && required);
    if (background && required)
    {
        if (background->width != width || background->height != height) return FALSE;
        if (background->from_parent)
        {
            /* the parent's own GDI pixels under the island (its window surface holds no presented GL output) */
            source_hwnd = GetAncestor(swapchain->win_handle, GA_PARENT);
            MapWindowPoints(swapchain->win_handle, source_hwnd, &origin, 1);
        }
        if (!(source = GetDCEx(source_hwnd, 0, DCX_USESTYLE | DCX_WINE_COMPOSITION)) || !(memory = CreateCompatibleDC(NULL))) goto done;
        if (!(previous = SelectObject(memory, background->bitmap)) || previous == HGDI_ERROR) goto done;
        if (!BitBlt(memory, 0, 0, width, height, source, origin.x, origin.y, SRCCOPY)) goto done;
        GdiFlush();
    }
    if (!wined3d_texture_prepare_location(swapchain->composite_texture, 0, context, WINED3D_LOCATION_SYSMEM)) goto done;
    wined3d_texture_get_pitch(swapchain->composite_texture, 0, &pitch, &slice_pitch);
    if (!swapchain->composite_texture->resource.heap_memory) goto done;
    for (y = 0; y < height; ++y)
    {
        row = (uint32_t *)((BYTE *)swapchain->composite_texture->resource.heap_memory + y * pitch);
        for (x = 0; x < width; ++x)
            row[x] = background && required ? background->pixels[y * width + x] | 0xff000000 : 0;
    }
    wined3d_texture_validate_location(swapchain->composite_texture, 0, WINED3D_LOCATION_SYSMEM);
    wined3d_texture_invalidate_location(swapchain->composite_texture, 0, ~WINED3D_LOCATION_SYSMEM);
    success = TRUE;
done:
    if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
    if (memory) DeleteDC(memory);
    if (source) ReleaseDC(source_hwnd, source);
    if (!success) ERR("Failed to capture application composition background.\n");
    return success;
}

/* CPU pixels for every layer and the inverse of each layer's transform. */
static BOOL dcomp_prepare_layers(struct wined3d_swapchain *swapchain, const struct wined3d_dcomp_target_scene *scene,
        struct wined3d_context *context, struct dcomp_sample_transform *transforms, BOOL *soft_border)
{
    unsigned int i;

    *soft_border = FALSE;
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        float det = layer->m11 * layer->m22 - layer->m12 * layer->m21;
        /* on the command stream: a snapshot is downloaded once, an unchanged one keeps its pixels */
        if (layer->frame && !layer->frame->pixels && layer->frame->gpu_valid)
        {
            if (!dcomp_read_texture(layer->frame, layer->frame->gpu_texture, context)) return FALSE;
            if (layer->frame->surface) ++swapchain->dcomp_surface_downloads;
        }
        transforms[i].valid = fabsf(det) >= 1e-7f;
        if (!transforms[i].valid) continue;
        transforms[i].inv11 = layer->m22 / det;
        transforms[i].inv12 = -layer->m12 / det;
        transforms[i].inv21 = -layer->m21 / det;
        transforms[i].inv22 = layer->m11 / det;
        *soft_border |= layer->soft_border;
    }
    return TRUE;
}

static BOOL swapchain_composite_layers(struct wined3d_swapchain *swapchain, struct wined3d_context *context)
{
    const struct wined3d_dcomp_target_scene *scene = &swapchain->target_scene;
    struct dcomp_sample_transform transforms[WINED3D_DCOMP_MAX_LAYERS];
    unsigned int width, height, pitch, slice_pitch, x, y, sx, sy;
    struct dcomp_color color, background, sample;
    BOOL soft_border, fast = dcomp_cpu_fast();
    BYTE *aa_mask = NULL;
    uint32_t *row;
    RECT client;

    if (!GetClientRect(swapchain->win_handle, &client) || client.right <= 0 || client.bottom <= 0)
        return FALSE;
    width = client.right;
    height = client.bottom;
    if (!swapchain->composite_texture || swapchain->composite_texture->resource.width != width
            || swapchain->composite_texture->resource.height != height)
        return FALSE;

    if (!dcomp_prepare_layers(swapchain, scene, context, transforms, &soft_border)) return FALSE;

    /* A fully covering opaque retained image makes an inaccessible foreign
     * GDI backing irrelevant. Never skip it for partial/translucent scenes. */
    if (!dcomp_capture_background(swapchain, context, !dcomp_has_opaque_cover(scene, &client))) return FALSE;
    wined3d_texture_get_pitch(swapchain->composite_texture, 0, &pitch, &slice_pitch);
    if (soft_border && fast && !(aa_mask = malloc(width))) fast = FALSE;
    for (y = 0; y < height; ++y)
    {
        row = (uint32_t *)((BYTE *)swapchain->composite_texture->resource.heap_memory + y * pitch);
        if (aa_mask) dcomp_aa_row_mask(scene, transforms, y, width, aa_mask);
        for (x = 0; x < width; ++x)
        {
            color = (struct dcomp_color){((row[x] >> 16) & 0xff) / 255.0f,
                    ((row[x] >> 8) & 0xff) / 255.0f, (row[x] & 0xff) / 255.0f, (row[x] >> 24) / 255.0f};
            if (soft_border && (!aa_mask || aa_mask[x]) && dcomp_pixel_needs_aa(scene, transforms, x, y))
            {
                background = color;
                color = (struct dcomp_color){0};
                for (sy = 0; sy < 8; ++sy)
                    for (sx = 0; sx < 8; ++sx)
                    {
                        sample = background;
                        dcomp_render_pixel(scene, transforms, 0, x + 0.5f, y + 0.5f,
                                x + (sx + 0.5f) / 8, y + (sy + 0.5f) / 8, 1.0f, &sample);
                        color.r += sample.r / 64; color.g += sample.g / 64;
                        color.b += sample.b / 64; color.a += sample.a / 64;
                    }
            }
            else if (scene->layer_count)
                dcomp_render_pixel(scene, transforms, 0, x + 0.5f, y + 0.5f,
                        x + 0.5f, y + 0.5f, 1.0f, &color);
            row[x] = (uint32_t)(dcomp_fminf(fast, 1.0f, color.b) * 255.0f + 0.5f)
                    | ((uint32_t)(dcomp_fminf(fast, 1.0f, color.g) * 255.0f + 0.5f) << 8)
                    | ((uint32_t)(dcomp_fminf(fast, 1.0f, color.r) * 255.0f + 0.5f) << 16)
                    | ((uint32_t)(dcomp_fminf(fast, 1.0f, color.a) * 255.0f + 0.5f) << 24);
        }
    }
    free(aa_mask);
    if (TRACE_ON(dcomplayers))
    {
        /* lets WINE_DCOMP_CPU_FAST=0 and 1 be compared frame by frame */
        uint64_t hash = 0xcbf29ce484222325ull;

        for (y = 0; y < height; ++y)
        {
            row = (uint32_t *)((BYTE *)swapchain->composite_texture->resource.heap_memory + y * pitch);
            for (x = 0; x < width; ++x) hash = (hash ^ row[x]) * 0x100000001b3ull;
        }
        TRACE_(dcomplayers)("CPU composition %ux%u fast %d hash %s.\n", width, height, fast,
                wine_dbgstr_longlong(hash));
    }
    wined3d_texture_validate_location(swapchain->composite_texture, 0, WINED3D_LOCATION_SYSMEM);
    wined3d_texture_invalidate_location(swapchain->composite_texture, 0, ~WINED3D_LOCATION_SYSMEM);
    ++swapchain->dcomp_cpu_compositions;
    return TRUE;
}

/* Parts of a 32-bit drawable: opaque with the colours they have, or clear. */
static void dcomp_gl_set_alpha(struct wined3d_context_gl *context_gl, const RECT *rects, unsigned int count, LONG height, BOOL opaque)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    unsigned int i;

    wined3d_context_gl_apply_fbo_state_explicit(context_gl, GL_FRAMEBUFFER, NULL, 0, NULL, 0, WINED3D_LOCATION_DRAWABLE);
    gl_info->gl_ops.gl.p_glEnable(GL_SCISSOR_TEST);
    gl_info->gl_ops.gl.p_glColorMask(!opaque, !opaque, !opaque, GL_TRUE);
    gl_info->gl_ops.gl.p_glClearColor(0, 0, 0, opaque);
    for (i = 0; i < count; ++i)
    {
        gl_info->gl_ops.gl.p_glScissor(rects[i].left, height - rects[i].bottom, rects[i].right - rects[i].left,
                rects[i].bottom - rects[i].top);
        gl_info->gl_ops.gl.p_glClear(GL_COLOR_BUFFER_BIT);
    }
    gl_info->gl_ops.gl.p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_info->gl_ops.gl.p_glDisable(GL_SCISSOR_TEST);
    context_invalidate_state(&context_gl->c, STATE_RASTERIZER);
    context_invalidate_state(&context_gl->c, STATE_BLEND);
    context_invalidate_state(&context_gl->c, STATE_FRAMEBUFFER);
}

/* The program for these layers, as an index: one for each number of layers, and the same again with coverage and filters. */
static unsigned int dcomp_gpu_scene_program(const struct dcomp_gpu_layer *layers, unsigned int count)
{
    return count + (dcomp_gpu_scene_mapped(layers, count) ? WINED3D_DCOMP_GPU_MAX_LAYERS + 1 : 0);
}

static void dcomp_append(char *buffer, size_t size, const char *format, ...)
{
    size_t len = strlen(buffer);
    va_list args;

    va_start(args, format);
    vsnprintf(buffer + len, size - len, format, args);
    va_end(args);
}

/* dcomp_render_pixel, dcomp_sample_bitmap and dcomp_pixel_needs_aa for scales and translations. The colour of a layer is
 * that of the pixel's centre; an edge that goes through the pixel is tested at 64 places for SOFT, at the centre for HARD. */
static const char dcomp_gpu_mapped_functions[] =
"bool edge_inside(int k, vec2 p)\n"
"{\n"
"    vec4 r = edge_rect[k], rx = edge_rx[k], ry = edge_ry[k];\n"
"    vec2 d = vec2(0.0);\n"
"    if (p.x < r.x || p.y < r.y || p.x >= r.z || p.y >= r.w) return false;\n"
"    if (rx.x > 0.0 && ry.x > 0.0 && p.x < r.x + rx.x && p.y < r.y + ry.x\n"
"            && length((p - r.xy) / vec2(rx.x, ry.x) - 1.0) > 1.0) return false;\n"
"    if (rx.y > 0.0 && ry.y > 0.0 && p.x > r.z - rx.y && p.y < r.y + ry.y\n"
"            && length((p - vec2(r.z - rx.y, r.y + ry.y)) / vec2(rx.y, ry.y)) > 1.0) return false;\n"
"    if (rx.z > 0.0 && ry.z > 0.0 && p.x < r.x + rx.z && p.y > r.w - ry.z\n"
"            && length((p - vec2(r.x + rx.z, r.w - ry.z)) / vec2(rx.z, ry.z)) > 1.0) return false;\n"
"    if (rx.w > 0.0 && ry.w > 0.0 && p.x > r.z - rx.w && p.y > r.w - ry.w\n"
"            && length((p - r.zw) / vec2(rx.w, ry.w) + 1.0) > 1.0) return false;\n"
"    return true;\n"
"}\n"
"bool edge_cuts(int k, vec2 q)\n"
"{\n"
"    vec4 r = edge_rect[k], rx = max(edge_rx[k], 0.0), ry = max(edge_ry[k], 0.0);\n"
"    if (q.x + 1.0 <= r.x || q.y + 1.0 <= r.y || q.x >= r.z || q.y >= r.w) return false;\n"
"    return q.x < r.x + max(rx.x, rx.z) || q.y < r.y + max(ry.x, ry.y)\n"
"            || q.x + 1.0 > r.z - max(rx.y, rx.w) || q.y + 1.0 > r.w - max(ry.z, ry.w);\n"
"}\n"
"vec2 to_frame(int i, vec2 p) { return (p - map[i].zw) / map[i].xy; }\n"
"bool layer_shown(int i, vec2 c, vec2 s)\n"
"{\n"
"    vec2 uv = to_frame(i, (info[i].z & 2) != 0 ? s : c);\n"
"    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(info[i].xy)))) return false;\n"
"    for (int k = 0; k < info[i].w; ++k)\n"
"        if (!edge_inside(i * MAX_EDGES + k, edge_soft[i * MAX_EDGES + k] != 0 ? s : c)) return false;\n"
"    return true;\n"
"}\n"
"bool layer_cut(int i, vec2 q)\n"
"{\n"
"    vec2 a = to_frame(i, q), b = to_frame(i, q + 1.0), size = vec2(info[i].xy);\n"
"    if ((info[i].z & 2) != 0 && all(greaterThan(b, vec2(0.0))) && all(lessThan(a, size))\n"
"            && (any(lessThan(a, vec2(0.0))) || any(greaterThan(b, size)))) return true;\n"
"    for (int k = 0; k < info[i].w; ++k)\n"
"        if (edge_soft[i * MAX_EDGES + k] != 0 && edge_cuts(i * MAX_EDGES + k, q)) return true;\n"
"    return false;\n"
"}\n"
"vec4 layer_colour(sampler2D frame, int i, vec2 c)\n"
"{\n"
"    vec2 uv = clamp(to_frame(i, c), vec2(0.0), vec2(info[i].xy) - 0.5), b, f;\n"
"    ivec2 lo, hi;\n"
"    vec4 s;\n"
"    if ((info[i].z & 1) == 0) s = texelFetch(frame, ivec2(uv), 0);\n"
"    else\n"
"    {\n"
"        b = floor(uv - 0.5);\n"
"        f = uv - 0.5 - b;\n"
"        lo = max(ivec2(b), ivec2(0));\n"
"        hi = min(ivec2(b) + 1, info[i].xy - 1);\n"
"        s = mix(mix(texelFetch(frame, lo, 0), texelFetch(frame, ivec2(hi.x, lo.y), 0), f.x),\n"
"                mix(texelFetch(frame, ivec2(lo.x, hi.y), 0), texelFetch(frame, hi, 0), f.x), f.y);\n"
"    }\n"
"    if (params[i].y != 0.0) s.a = 1.0;\n"
"    return s * params[i].x;\n"
"}\n";

static void dcomp_gpu_scene_mapped_source(char *source, size_t size, unsigned int count)
{
    unsigned int i;

    dcomp_append(source, size, "#define MAX_EDGES %u\nuniform vec4 map[%u];\nuniform ivec4 info[%u];\n"
            "uniform vec4 edge_rect[%u];\nuniform vec4 edge_rx[%u];\nuniform vec4 edge_ry[%u];\nuniform int edge_soft[%u];\n",
            DCOMP_GPU_MAX_EDGES, count, count, count * DCOMP_GPU_MAX_EDGES, count * DCOMP_GPU_MAX_EDGES,
            count * DCOMP_GPU_MAX_EDGES, count * DCOMP_GPU_MAX_EDGES);
    dcomp_append(source, size, "%s", dcomp_gpu_mapped_functions);
    dcomp_append(source, size, "void main()\n{\n"
            "    ivec2 p = ivec2(int(gl_FragCoord.x), height - 1 - int(gl_FragCoord.y));\n"
            "    vec2 q = vec2(p), t;\n"
            "    vec4 c = vec4(0.0), base, s[%u];\n"
            "    bool drawn[%u], cut = false;\n"
            "    if (has_underlay != 0) c = texelFetch(underlay, p, 0);\n"
            "    base = c;\n", count, count);
    for (i = 0; i < count; ++i)
        dcomp_append(source, size,
                "    drawn[%u] = all(greaterThanEqual(p, clip[%u].xy)) && all(lessThan(p, clip[%u].zw));\n"
                "    if (drawn[%u])\n    {\n        s[%u] = layer_colour(frame%u, %u, q + 0.5);\n"
                "        cut = cut || layer_cut(%u, q);\n    }\n", i, i, i, i, i, i, i, i);
    /* the shape of a window is that of the centres */
    dcomp_append(source, size, "    vec4 sum = vec4(0.0);\n"
            "    int samples = cut && probe == 0 ? 64 : 1;\n"
            "    for (int k = 0; k < samples; ++k)\n    {\n"
            "        t = samples == 1 ? q + 0.5 : q + (vec2(float(k & 7), float(k >> 3)) + 0.5) / 8.0;\n"
            "        c = base;\n"
            "        for (int i = 0; i < %u; ++i)\n"
            "            if (drawn[i] && layer_shown(i, q + 0.5, t)) c = s[i] + c * (1.0 - s[i].a);\n"
            "        sum += c;\n    }\n"
            "    c = sum / float(samples);\n", count);
}

/* CS thread, context current: a program for count content layers. Made when a scene needs it first: that takes less time than
 * the CPU compositor for the same picture, and a program may have a device for each of its menus (WinUI). */
static void dcomp_gpu_scene_compile(struct wined3d_device_gl *device_gl, const struct wined3d_gl_info *gl_info,
        unsigned int index)
{
    BOOL mapped = index > WINED3D_DCOMP_GPU_MAX_LAYERS;
    unsigned int count = mapped ? index - (WINED3D_DCOMP_GPU_MAX_LAYERS + 1) : index;
    BOOL legacy = gl_info->glsl_version < MAKEDWORD_VERSION(1, 50);
    unsigned int version = legacy ? 130 : 150, i;
    GLuint program, vs, fs;
    char *source, name[16];
    GLint status, location;
    const char *ptr;

    if (!count || count > WINED3D_DCOMP_GPU_MAX_LAYERS || device_gl->dcomp_scene_programs[index]) return;
    device_gl->dcomp_scene_programs[index] = ~0u;
    if (!(source = malloc(16384))) return;

    program = GL_EXTCALL(glCreateProgram());
    vs = GL_EXTCALL(glCreateShader(GL_VERTEX_SHADER));
    source[0] = 0;
    dcomp_append(source, 16384, "#version %u\nin vec2 pos;\nvoid main()\n{\n    gl_Position = vec4(pos, 0.0, 1.0);\n}\n",
            version);
    ptr = source;
    GL_EXTCALL(glShaderSource(vs, 1, &ptr, NULL));
    GL_EXTCALL(glCompileShader(vs));
    print_glsl_info_log(gl_info, vs, FALSE);
    GL_EXTCALL(glAttachShader(program, vs));
    GL_EXTCALL(glDeleteShader(vs));

    fs = GL_EXTCALL(glCreateShader(GL_FRAGMENT_SHADER));
    source[0] = 0;
    dcomp_append(source, 16384, "#version %u\nuniform sampler2D underlay;\nuniform int has_underlay;\n"
            "uniform int height;\nuniform int probe;\nuniform ivec4 clip[%u];\nuniform vec2 params[%u];\n", version, count, count);
    for (i = 0; i < count; ++i) dcomp_append(source, 16384, "uniform sampler2D frame%u;\n", i);
    if (!legacy) dcomp_append(source, 16384, "out vec4 ps_out;\n");
    /* the order and the arithmetic of dcomp_render_pixel and dcomp_blend */
    if (mapped) dcomp_gpu_scene_mapped_source(source, 16384, count);
    else
    {
        dcomp_append(source, 16384, "uniform ivec4 rect[%u];\nvoid main()\n{\n"
                "    ivec2 p = ivec2(int(gl_FragCoord.x), height - 1 - int(gl_FragCoord.y));\n"
                "    vec4 c = vec4(0.0), s;\n"
                "    ivec2 q;\n"
                "    float o;\n"
                "    if (has_underlay != 0) c = texelFetch(underlay, p, 0);\n", count);
        for (i = 0; i < count; ++i)
            dcomp_append(source, 16384,
                    "    q = p - rect[%u].xy;\n"
                    "    if (all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, rect[%u].zw))\n"
                    "            && all(greaterThanEqual(p, clip[%u].xy)) && all(lessThan(p, clip[%u].zw)))\n"
                    "    {\n"
                    "        s = texelFetch(frame%u, q, 0);\n"
                    "        if (params[%u].y != 0.0) s.a = 1.0;\n"
                    "        o = params[%u].x;\n"
                    "        c = s * o + c * (1.0 - s.a * o);\n"
                    "    }\n", i, i, i, i, i, i, i);
    }
    dcomp_append(source, 16384, "    if (probe != 0) { if (c.a >= 0.5) discard; c = vec4(0.0); }\n");
    dcomp_append(source, 16384, "    %s = c;\n}\n", legacy ? "gl_FragData[0]" : "ps_out");
    ptr = source;
    GL_EXTCALL(glShaderSource(fs, 1, &ptr, NULL));
    GL_EXTCALL(glCompileShader(fs));
    print_glsl_info_log(gl_info, fs, FALSE);
    GL_EXTCALL(glAttachShader(program, fs));
    GL_EXTCALL(glDeleteShader(fs));
    free(source);

    GL_EXTCALL(glBindAttribLocation(program, 0, "pos"));
    if (!legacy) GL_EXTCALL(glBindFragDataLocation(program, 0, "ps_out"));
    GL_EXTCALL(glLinkProgram(program));
    GL_EXTCALL(glGetProgramiv(program, GL_LINK_STATUS, &status));
    if (!status)
    {
        print_glsl_info_log(gl_info, program, TRUE);
        ERR("Failed to link the DirectComposition scene program for %u layers.\n", count);
        GL_EXTCALL(glDeleteProgram(program));
        checkGLcall("dcomp scene program");
        return;
    }
    GL_EXTCALL(glUseProgram(program));
    location = GL_EXTCALL(glGetUniformLocation(program, "underlay"));
    GL_EXTCALL(glUniform1i(location, 0));
    for (i = 0; i < count; ++i)
    {
        sprintf(name, "frame%u", i);
        location = GL_EXTCALL(glGetUniformLocation(program, name));
        GL_EXTCALL(glUniform1i(location, i + 1));
    }
    GL_EXTCALL(glUseProgram(0));
    checkGLcall("dcomp scene program");
    device_gl->dcomp_scene_programs[index] = program;
    TRACE_(dcomplayers)("Compiled the GPU scene program for %u layers, mapped %d.\n", count, mapped);
}

void wined3d_device_gl_destroy_dcomp_programs(struct wined3d_device_gl *device_gl, struct wined3d_context_gl *context_gl)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(device_gl->dcomp_scene_programs); ++i)
    {
        if (device_gl->dcomp_scene_programs[i] && device_gl->dcomp_scene_programs[i] != ~0u)
            GL_EXTCALL(glDeleteProgram(device_gl->dcomp_scene_programs[i]));
        device_gl->dcomp_scene_programs[i] = 0;
    }
}

/* CS thread: the scene rule, the frames and the program it needs. */
static unsigned int dcomp_gpu_scene_qualify(const struct wined3d_swapchain *swapchain,
        struct wined3d_context_gl *context_gl, const struct wined3d_dcomp_target_scene *scene,
        struct dcomp_gpu_layer *out, unsigned int *count)
{
    struct wined3d_device_gl *device_gl = wined3d_device_gl(swapchain->device);
    unsigned int reason, index, i, j;

    *count = 0;
    if (!dcomp_gpu_scene_enabled()) return WINED3D_DCOMP_GPU_DISABLED;
    if (context_gl->gl_info->glsl_version < MAKEDWORD_VERSION(1, 30)) return WINED3D_DCOMP_GPU_RENDERER;
    if (swapchain->dcomp_target_layered) return WINED3D_DCOMP_GPU_WINDOW;
    if ((reason = dcomp_gpu_scene_layers(scene, out, count))) return reason;
    for (i = j = 0; i < *count; ++i)
    {
        const struct wined3d_dcomp_frame *frame = out[i].frame;

        /* a swapchain that has not presented yet draws nothing */
        if (!frame) continue;
        if (!frame->gpu_valid && frame->pixels)
        {
            out[j++] = out[i];
            continue;
        }
        if (!frame->gpu_valid || !frame->gpu_texture || frame->gpu_texture->resource.width < frame->width
                || frame->gpu_texture->resource.height < frame->height)
            return WINED3D_DCOMP_GPU_FRAME;
        switch (frame->gpu_texture->resource.format->id)
        {
            case WINED3DFMT_B8G8R8A8_UNORM:
            case WINED3DFMT_R8G8B8A8_UNORM:
                break;
            default:
                return WINED3D_DCOMP_GPU_FRAME;
        }
        if (!is_identity_fixup(frame->gpu_texture->resource.format->color_fixup)) return WINED3D_DCOMP_GPU_FRAME;
        out[j++] = out[i];
    }
    if (!(*count = j)) return WINED3D_DCOMP_GPU_EMPTY;
    index = dcomp_gpu_scene_program(out, *count);
    if (!device_gl->dcomp_scene_programs[index])
    {
        /* Forgets the current program: the compile ends with glUseProgram(0), and a draw with the program that was current
         * before would not set it again. Its output was black. */
        swapchain->device->shader_backend->shader_disable(swapchain->device->shader_priv, &context_gl->c);
        dcomp_gpu_scene_compile(device_gl, context_gl->gl_info, index);
        context_invalidate_state(&context_gl->c, STATE_SHADER(WINED3D_SHADER_TYPE_PIXEL));
        context_invalidate_state(&context_gl->c, STATE_SHADER(WINED3D_SHADER_TYPE_VERTEX));
    }
    return device_gl->dcomp_scene_programs[index] == ~0u ? WINED3D_DCOMP_GPU_RENDERER : WINED3D_DCOMP_GPU_OK;
}

/* CS thread: the scene's pass over the current draw framebuffer, which has the size of client. The frames are loaded. As a
 * probe it draws only the pixels whose composed alpha is below one half, as zero. */
static void dcomp_gpu_scene_draw(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl,
        const struct dcomp_gpu_layer *layers, unsigned int count, const RECT *client, BOOL underlay, BOOL probe)
{
    GLuint program = wined3d_device_gl(swapchain->device)->dcomp_scene_programs[dcomp_gpu_scene_program(layers, count)];
    GLint rects[WINED3D_DCOMP_GPU_MAX_LAYERS * 4], clips[WINED3D_DCOMP_GPU_MAX_LAYERS * 4];
    static const float quad[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    struct wined3d_context *context = &context_gl->c;
    GLfloat params[WINED3D_DCOMP_GPU_MAX_LAYERS * 2];
    GLint location;
    unsigned int i, j;

    for (i = 0; i < count; ++i)
    {
        rects[i * 4] = layers[i].x;
        rects[i * 4 + 1] = layers[i].y;
        rects[i * 4 + 2] = layers[i].frame->width;
        rects[i * 4 + 3] = layers[i].frame->height;
        clips[i * 4] = layers[i].clip.left;
        clips[i * 4 + 1] = layers[i].clip.top;
        clips[i * 4 + 2] = layers[i].clip.right;
        clips[i * 4 + 3] = layers[i].clip.bottom;
        params[i * 2] = layers[i].opacity;
        params[i * 2 + 1] = layers[i].ignore_alpha ? 1.0f : 0.0f;
    }

    wined3d_context_gl_apply_blit_state(context_gl, swapchain->device);
    gl_info->gl_ops.gl.p_glViewport(0, 0, client->right, client->bottom);
    context_invalidate_state(context, STATE_VIEWPORT);

    GL_EXTCALL(glUseProgram(program));
    location = GL_EXTCALL(glGetUniformLocation(program, "has_underlay"));
    GL_EXTCALL(glUniform1i(location, underlay));
    location = GL_EXTCALL(glGetUniformLocation(program, "probe"));
    GL_EXTCALL(glUniform1i(location, probe));
    location = GL_EXTCALL(glGetUniformLocation(program, "height"));
    GL_EXTCALL(glUniform1i(location, client->bottom));
    location = GL_EXTCALL(glGetUniformLocation(program, "clip"));
    GL_EXTCALL(glUniform4iv(location, count, clips));
    location = GL_EXTCALL(glGetUniformLocation(program, "params"));
    GL_EXTCALL(glUniform2fv(location, count, params));
    if (!dcomp_gpu_scene_mapped(layers, count))
    {
        location = GL_EXTCALL(glGetUniformLocation(program, "rect"));
        GL_EXTCALL(glUniform4iv(location, count, rects));
    }
    else
    {
        GLfloat map[WINED3D_DCOMP_GPU_MAX_LAYERS * 4], rect[WINED3D_DCOMP_GPU_MAX_LAYERS * DCOMP_GPU_MAX_EDGES * 4] = {0};
        GLfloat rx[ARRAY_SIZE(rect)] = {0}, ry[ARRAY_SIZE(rect)] = {0};
        GLint info[WINED3D_DCOMP_GPU_MAX_LAYERS * 4], soft[WINED3D_DCOMP_GPU_MAX_LAYERS * DCOMP_GPU_MAX_EDGES] = {0};

        for (i = 0; i < count; ++i)
        {
            map[i * 4] = layers[i].scale_x;
            map[i * 4 + 1] = layers[i].scale_y;
            map[i * 4 + 2] = layers[i].offset_x;
            map[i * 4 + 3] = layers[i].offset_y;
            info[i * 4] = layers[i].frame->width;
            info[i * 4 + 1] = layers[i].frame->height;
            info[i * 4 + 2] = (layers[i].bilinear ? 1 : 0) | (layers[i].soft ? 2 : 0);
            info[i * 4 + 3] = layers[i].edge_count;
            for (j = 0; j < layers[i].edge_count; ++j)
            {
                const struct dcomp_gpu_edge *edge = &layers[i].edges[j];
                unsigned int k = i * DCOMP_GPU_MAX_EDGES + j;

                rect[k * 4] = edge->left;
                rect[k * 4 + 1] = edge->top;
                rect[k * 4 + 2] = edge->right;
                rect[k * 4 + 3] = edge->bottom;
                memcpy(&rx[k * 4], edge->rx, sizeof(edge->rx));
                memcpy(&ry[k * 4], edge->ry, sizeof(edge->ry));
                soft[k] = edge->soft;
            }
        }
        location = GL_EXTCALL(glGetUniformLocation(program, "map"));
        GL_EXTCALL(glUniform4fv(location, count, map));
        location = GL_EXTCALL(glGetUniformLocation(program, "info"));
        GL_EXTCALL(glUniform4iv(location, count, info));
        location = GL_EXTCALL(glGetUniformLocation(program, "edge_rect"));
        GL_EXTCALL(glUniform4fv(location, count * DCOMP_GPU_MAX_EDGES, rect));
        location = GL_EXTCALL(glGetUniformLocation(program, "edge_rx"));
        GL_EXTCALL(glUniform4fv(location, count * DCOMP_GPU_MAX_EDGES, rx));
        location = GL_EXTCALL(glGetUniformLocation(program, "edge_ry"));
        GL_EXTCALL(glUniform4fv(location, count * DCOMP_GPU_MAX_EDGES, ry));
        location = GL_EXTCALL(glGetUniformLocation(program, "edge_soft"));
        GL_EXTCALL(glUniform1iv(location, count * DCOMP_GPU_MAX_EDGES, soft));
    }
    for (i = 0; i <= count; ++i)
    {
        GLuint name = 0;

        if (i) name = layers[i - 1].upload ? layers[i - 1].upload : wined3d_texture_gl(layers[i - 1].frame->gpu_texture)->texture_rgb.name;
        else if (underlay) name = wined3d_texture_gl(swapchain->composite_texture)->texture_rgb.name;
        wined3d_context_gl_active_texture(context_gl, gl_info, i);
        if (gl_info->supported[ARB_SAMPLER_OBJECTS]) GL_EXTCALL(glBindSampler(i, 0));
        wined3d_context_gl_bind_texture(context_gl, GL_TEXTURE_2D, name);
    }

    if (!context_gl->blit_vbo) GL_EXTCALL(glGenBuffers(1, &context_gl->blit_vbo));
    GL_EXTCALL(glBindBuffer(GL_ARRAY_BUFFER, context_gl->blit_vbo));
    GL_EXTCALL(glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STREAM_DRAW));
    wined3d_context_gl_unload_numbered_arrays(context_gl);
    GL_EXTCALL(glVertexAttribPointer(0, 2, GL_FLOAT, FALSE, 2 * sizeof(float), NULL));
    GL_EXTCALL(glEnableVertexAttribArray(0));
    gl_info->gl_ops.gl.p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    GL_EXTCALL(glDisableVertexAttribArray(0));
    GL_EXTCALL(glBindBuffer(GL_ARRAY_BUFFER, 0));
    checkGLcall("dcomp scene draw");

    for (i = count + 1; i-- > 0;)
    {
        wined3d_context_gl_active_texture(context_gl, gl_info, i);
        wined3d_context_gl_bind_texture(context_gl, GL_TEXTURE_2D, 0);
    }
    GL_EXTCALL(glUseProgram(0));
    context_invalidate_state(context, STATE_SHADER(WINED3D_SHADER_TYPE_PIXEL));
    context_invalidate_state(context, STATE_SHADER(WINED3D_SHADER_TYPE_VERTEX));
    context_invalidate_state(context, STATE_GRAPHICS_SHADER_RESOURCE_BINDING);
    context_invalidate_state(context, STATE_STREAMSRC);
    context_invalidate_state(context, STATE_VDECL);
    context_invalidate_state(context, STATE_FRAMEBUFFER);
}

static void dcomp_gpu_scene_unload(struct dcomp_gpu_layer *layers, unsigned int count, struct wined3d_context_gl *context_gl)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    unsigned int i;

    for (i = 0; i < count; ++i)
    {
        if (layers[i].upload) gl_info->gl_ops.gl.p_glDeleteTextures(1, &layers[i].upload);
        layers[i].upload = 0;
    }
}

/* CS thread: every frame as a texture; followed by dcomp_gpu_scene_unload.
 * ponytail: a frame of the CPU is uploaded for each pass. Mostly that is the one pixel of a plain colour; if large ones come up,
 * their texture could stay with the frame until its pixels change. */
static BOOL dcomp_gpu_scene_load(struct dcomp_gpu_layer *layers, unsigned int count, struct wined3d_context_gl *context_gl)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    unsigned int i;

    for (i = 0; i < count; ++i)
    {
        const struct wined3d_dcomp_frame *frame = layers[i].frame;

        if (frame->gpu_valid)
        {
            if (wined3d_texture_load_location(frame->gpu_texture, 0, &context_gl->c, WINED3D_LOCATION_TEXTURE_RGB)) continue;
            dcomp_gpu_scene_unload(layers, count, context_gl);
            return FALSE;
        }
        gl_info->gl_ops.gl.p_glGenTextures(1, &layers[i].upload);
        wined3d_context_gl_active_texture(context_gl, gl_info, 0);
        wined3d_context_gl_bind_texture(context_gl, GL_TEXTURE_2D, layers[i].upload);
        gl_info->gl_ops.gl.p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl_info->gl_ops.gl.p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl_info->gl_ops.gl.p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        GL_EXTCALL(glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0));
        gl_info->gl_ops.gl.p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, frame->width, frame->height, 0,
                GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, frame->pixels);
        wined3d_context_gl_bind_texture(context_gl, GL_TEXTURE_2D, 0);
        context_invalidate_state(&context_gl->c, STATE_GRAPHICS_SHADER_RESOURCE_BINDING);
        checkGLcall("dcomp frame upload");
    }
    return TRUE;
}

/* CS thread: which pixels of the target are at least half covered, by the GPU, which keeps the frames there. FALSE where the
 * GPU cannot say. *mask is NULL if all are: then the answer waits for the frames to be drawn, but nothing is read back. Else it
 * has a byte for each pixel, not 0 if it is covered, the lowest row first. */
static BOOL dcomp_gpu_scene_mask(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl,
        const RECT *client, BYTE **mask)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    struct wined3d_texture *texture = swapchain->composite_texture;
    struct dcomp_gpu_layer layers[WINED3D_DCOMP_GPU_MAX_LAYERS];
    struct wined3d_context *context = &context_gl->c;
    GLuint query, samples = 1;
    unsigned int count;
    GLint active = 0;

    *mask = NULL;
    if (!gl_info->supported[ARB_OCCLUSION_QUERY] || !texture || texture->resource.width != client->right
            || texture->resource.height != client->bottom
            || dcomp_gpu_scene_qualify(swapchain, context_gl, &swapchain->target_scene, layers, &count))
        return FALSE;
    /* the application's own occlusion query over this present: there can be only one */
    GL_EXTCALL(glGetQueryiv(GL_SAMPLES_PASSED, GL_CURRENT_QUERY, &active));
    if (active || !wined3d_texture_prepare_location(texture, 0, context, WINED3D_LOCATION_TEXTURE_RGB)
            || !dcomp_gpu_scene_load(layers, count, context_gl))
        return FALSE;

    context_gl_apply_texture_draw_state(context_gl, texture, 0, WINED3D_LOCATION_TEXTURE_RGB);
    gl_info->gl_ops.gl.p_glDisable(GL_SCISSOR_TEST);
    gl_info->gl_ops.gl.p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    gl_info->gl_ops.gl.p_glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    gl_info->gl_ops.gl.p_glClear(GL_COLOR_BUFFER_BIT);
    context_invalidate_state(context, STATE_RASTERIZER);
    context_invalidate_state(context, STATE_BLEND);
    GL_EXTCALL(glGenQueries(1, &query));
    GL_EXTCALL(glBeginQuery(GL_SAMPLES_PASSED, query));
    dcomp_gpu_scene_draw(swapchain, context_gl, layers, count, client, FALSE, TRUE);
    GL_EXTCALL(glEndQuery(GL_SAMPLES_PASSED));
    GL_EXTCALL(glGetQueryObjectuiv(query, GL_QUERY_RESULT, &samples));
    GL_EXTCALL(glDeleteQueries(1, &query));
    dcomp_gpu_scene_unload(layers, count, context_gl);
    /* the scratch texture of the CPU compositor and of the underlay, which fill it anew */
    wined3d_texture_validate_location(texture, 0, WINED3D_LOCATION_TEXTURE_RGB);
    wined3d_texture_invalidate_location(texture, 0, ~WINED3D_LOCATION_TEXTURE_RGB);
    checkGLcall("dcomp scene probe");
    if (!samples) return TRUE;

    if (!(*mask = malloc((size_t)client->right * client->bottom))) return FALSE;
    wined3d_context_gl_apply_fbo_state_explicit(context_gl, GL_READ_FRAMEBUFFER, &texture->resource, 0, NULL, 0,
            WINED3D_LOCATION_TEXTURE_RGB);
    gl_info->gl_ops.gl.p_glReadBuffer(wined3d_context_gl_get_offscreen_gl_buffer(context_gl));
    GL_EXTCALL(glBindBuffer(GL_PIXEL_PACK_BUFFER, 0));
    gl_info->gl_ops.gl.p_glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl_info->gl_ops.gl.p_glReadPixels(0, 0, client->right, client->bottom, GL_RED, GL_UNSIGNED_BYTE, *mask);
    gl_info->gl_ops.gl.p_glPixelStorei(GL_PACK_ALIGNMENT, swapchain->device->surface_alignment);
    context_invalidate_state(context, STATE_FRAMEBUFFER);
    checkGLcall("dcomp scene mask");
    return TRUE;
}

/* CS thread: compose the scene into the window's drawable, or return FALSE for the CPU compositor. */
static BOOL swapchain_gl_composite_scene(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl)
{
    const struct wined3d_dcomp_target_scene *scene = &swapchain->target_scene;
    struct wined3d_texture *back_buffer = swapchain->back_buffers[0];
    struct dcomp_gpu_layer layers[WINED3D_DCOMP_GPU_MAX_LAYERS];
    struct wined3d_context *context = &context_gl->c;
    unsigned int reason, count;
    BOOL underlay;
    RECT client;

    if (!GetClientRect(swapchain->win_handle, &client) || client.right <= 0 || client.bottom <= 0) return FALSE;
    /* the same preconditions as swapchain_composite_layers: it would not compose either */
    if (!swapchain->composite_texture || swapchain->composite_texture->resource.width != client.right
            || swapchain->composite_texture->resource.height != client.bottom)
        return FALSE;
    if ((reason = dcomp_gpu_scene_qualify(swapchain, context_gl, scene, layers, &count)))
    {
        ++swapchain->dcomp_gpu_scene_fallbacks;
        if (swapchain->dcomp_gpu_scene_reason != reason)
            TRACE_(dcomplayers)("Swapchain %p composes on the CPU: %s.\n", swapchain, dcomp_gpu_reason_name(reason));
        swapchain->dcomp_gpu_scene_reason = reason;
        return FALSE;
    }

    /* the CPU compositor's start: the GDI underlay unless an opaque layer covers it, else transparent black */
    underlay = dcomp_underlay(swapchain) && !dcomp_has_opaque_cover(scene, &client);
    if (!underlay) InterlockedExchange(&swapchain->dcomp_over_window, FALSE);
    else
    {
        if (!dcomp_capture_background(swapchain, context, TRUE)) return FALSE;
        if (!wined3d_texture_load_location(swapchain->composite_texture, 0, context, WINED3D_LOCATION_TEXTURE_RGB))
            return FALSE;
    }
    if (!dcomp_gpu_scene_load(layers, count, context_gl)) return FALSE;

    wined3d_texture_validate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
    context_gl_apply_texture_draw_state(context_gl, back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
    dcomp_gpu_scene_draw(swapchain, context_gl, layers, count, &client, underlay, FALSE);
    dcomp_gpu_scene_unload(layers, count, context_gl);
    wined3d_texture_invalidate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);

    swapchain->dcomp_gpu_scene_reason = WINED3D_DCOMP_GPU_OK;
    ++swapchain->dcomp_gpu_compositions;
    return TRUE;
}

static BOOL swapchain_gl_composite_opaque(struct wined3d_swapchain *swapchain,
        struct wined3d_context_gl *context_gl)
{
    const struct wined3d_dcomp_target_scene *scene = &swapchain->target_scene;
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    struct wined3d_texture *back_buffer = swapchain->back_buffers[0];
    struct wined3d_context *context = &context_gl->c;
    struct wined3d_dcomp_frame *frame;
    RECT client, src, dst;
    unsigned int i;
    int x, y;
    BOOL background_required, argb;

    if (!dcomp_gpu_scene(scene, swapchain->dcomp_target_layered) || !gl_info->fbo_ops.glBlitFramebuffer) return FALSE;
    argb = dcomp_argb_target(swapchain->win_handle);
    background_required = swapchain->dcomp_background && !(argb && swapchain->dcomp_background->from_parent);
    for (i = 0; i < scene->layer_count; ++i)
        if ((frame = scene->layers[i].frame) && !frame->gpu_valid && frame->pixels) return FALSE;
    if (!GetClientRect(swapchain->win_handle, &client)) return FALSE;
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        if ((frame = layer->frame) && frame->gpu_valid
                && layer->m31 <= 0.0f && layer->m32 <= 0.0f
                && layer->m31 + frame->width >= client.right
                && layer->m32 + frame->height >= client.bottom)
            background_required = FALSE;
    }
    /* A full opaque covering leaf makes the underlay irrelevant. Otherwise
     * upload current GDI backing pixels, without reading GPU producer images. */
    if (!background_required) InterlockedExchange(&swapchain->dcomp_over_window, FALSE);
    else
    {
        if (!dcomp_capture_background(swapchain, context, TRUE)) return FALSE;
        if (!wined3d_texture_load_location(swapchain->composite_texture, 0,
                context, WINED3D_LOCATION_TEXTURE_RGB)) return FALSE;
    }
    wined3d_context_gl_apply_fbo_state_explicit(context_gl, GL_FRAMEBUFFER,
            NULL, 0, NULL, 0, WINED3D_LOCATION_DRAWABLE);
    gl_info->gl_ops.gl.p_glDisable(GL_SCISSOR_TEST);
    gl_info->gl_ops.gl.p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    /* what no layer covers is clear in a 32-bit drawable (premultiplied: transparent black) */
    gl_info->gl_ops.gl.p_glClearColor(0, 0, 0, argb ? 0 : 1);
    gl_info->gl_ops.gl.p_glClear(GL_COLOR_BUFFER_BIT);
    context_invalidate_state(context, STATE_RASTERIZER);
    context_invalidate_state(context, STATE_BLEND);
    context_invalidate_state(context, STATE_FRAMEBUFFER);
    if (background_required)
    {
        wined3d_texture_validate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
        swapchain->device->blitter->ops->blitter_blit(swapchain->device->blitter,
                WINED3D_BLIT_OP_COLOR_BLIT, context, swapchain->composite_texture, 0,
                WINED3D_LOCATION_TEXTURE_RGB, &client, back_buffer, 0,
                WINED3D_LOCATION_DRAWABLE, &client, NULL, WINED3D_TEXF_POINT, NULL);
        wined3d_texture_invalidate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
    }
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        if (!(frame = layer->frame) || !frame->gpu_valid) continue;
        x = layer->m31;
        y = layer->m32;
        SetRect(&src, max(0, -x), max(0, -y), min((int)frame->width, client.right - x),
                min((int)frame->height, client.bottom - y));
        if (src.right > src.left && src.bottom > src.top)
        {
            SetRect(&dst, src.left + x, src.top + y, src.right + x, src.bottom + y);
            wined3d_texture_load_location(frame->gpu_texture, 0, context, WINED3D_LOCATION_TEXTURE_RGB);
            wined3d_texture_validate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
            swapchain->device->blitter->ops->blitter_blit(swapchain->device->blitter,
                    WINED3D_BLIT_OP_COLOR_BLIT, context, frame->gpu_texture, 0, WINED3D_LOCATION_TEXTURE_RGB,
                    &src, back_buffer, 0, WINED3D_LOCATION_DRAWABLE, &dst, NULL, WINED3D_TEXF_POINT, NULL);
            wined3d_texture_invalidate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
            /* DXGI_ALPHA_MODE_IGNORE: without the alpha it was drawn with */
            if (argb && layer->ignore_alpha) dcomp_gl_set_alpha(context_gl, &dst, 1, client.bottom, TRUE);
        }
    }
    ++swapchain->dcomp_gpu_compositions;
    return TRUE;
}

/* A target window with per-pixel alpha (WineExplorer's DwmAlpha, set by dcomp for windows without a redirection
 * bitmap) whose drawable is opaque (dcomp_argb_target: it became glass after it had the drawable, or there is no 32-bit one):
 * the CPU composition, premultiplied, goes to the window's ARGB surface through GDI. Only without an underlay, which would
 * otherwise read this output back. */
static BOOL dcomp_alpha_window(const struct wined3d_swapchain *swapchain)
{
    return !swapchain->dcomp_background && GetPropW(swapchain->win_handle, WINE_DWM_ALPHA_PROP)
            && !dcomp_argb_target(swapchain->win_handle);
}

/* A target in a glass sheet (a top-level window given DwmExtendFrameIntoClientArea with a negative margin, which dwmapi
 * marks): where nothing blends its alpha, its transparent pixels, which show what is below on Windows, would be black.
 * That is so without WineExplorer's DwmAlpha, and with it for a target that is a child window (the GL output that
 * reaches the window has no alpha; only a top-level target is presented with alpha, through GDI). The pixels at least
 * half covered become the top-level window's region instead: translucent popups (Chromium's bubbles and menus, whose
 * targets are child windows) keep their shape without a black box; only their soft shadows are lost. */
static BOOL dcomp_shape_root(HWND root, HWND target)
{
    if (!GetPropW(root, L"__wine_dwm_sheet")) return FALSE;
    /* the compositor blends the alpha of a top-level target (GDI) or of a 32-bit child (dcomp_argb_target). Without
     * DwmAlpha the window's own surface below the child is opaque: the shape cuts that, but not a backdrop, which is
     * there to be seen through the child */
    if (!GetPropW(root, L"__wine_dwm_alpha"))
        return !(GetPropW(root, WINE_DWM_BACKDROP_PROP) && dcomp_argb_target(target));
    return target != root && !dcomp_argb_target(target);
}

/* Setting the region of another process's window waits for its thread (the window position is updated there), and
 * that thread may be waiting for this present: a worker applies the newest region of each window instead. */
struct dcomp_shape_request
{
    struct list entry;
    HWND hwnd;
    HWND target;    /* the composition target inside it, drawn again once the region is set */
    HRGN region;    /* NULL removes the region */
};

static struct list dcomp_shape_requests = LIST_INIT(dcomp_shape_requests);
static BOOL dcomp_shape_worker_running;
static CRITICAL_SECTION dcomp_shape_cs;
static CRITICAL_SECTION_DEBUG dcomp_shape_cs_debug =
{
    0, 0, &dcomp_shape_cs,
    { &dcomp_shape_cs_debug.ProcessLocksList, &dcomp_shape_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": dcomp_shape_cs") }
};
static CRITICAL_SECTION dcomp_shape_cs = { &dcomp_shape_cs_debug, -1, 0, 0, 0, 0 };

static DWORD WINAPI dcomp_shape_worker(void *arg)
{
    struct dcomp_shape_request *request;

    for (;;)
    {
        EnterCriticalSection(&dcomp_shape_cs);
        if (list_empty(&dcomp_shape_requests))
        {
            dcomp_shape_worker_running = FALSE;
            LeaveCriticalSection(&dcomp_shape_cs);
            return 0;
        }
        request = LIST_ENTRY(list_head(&dcomp_shape_requests), struct dcomp_shape_request, entry);
        list_remove(&request->entry);
        LeaveCriticalSection(&dcomp_shape_cs);

        TRACE("Window %p, target %p, region %p.\n", request->hwnd, request->target, request->region);
        /* Without a redraw, which would paint the window over the composed content. The window's surface is
         * flushed again all the same, and a static target presents no more: the target's retained frames are asked
         * for (later flushes of the top-level window do the same). */
        if (SetWindowRgn(request->hwnd, request->region, FALSE))
        {
            HWND sink = GetPropW(request->target, WINE_DCOMP_REPAINT_SINK_PROP);
            if (sink) PostMessageW(sink, WM_WINE_DCOMP_REPAINT, 0, 0);
        }
        else if (request->region) DeleteObject(request->region);
        free(request);
    }
}

/* Takes ownership of region. */
static void dcomp_queue_shape(HWND hwnd, HWND target, HRGN region)
{
    struct dcomp_shape_request *request;

    EnterCriticalSection(&dcomp_shape_cs);
    LIST_FOR_EACH_ENTRY(request, &dcomp_shape_requests, struct dcomp_shape_request, entry)
    {
        if (request->hwnd != hwnd) continue;
        if (request->region) DeleteObject(request->region);
        request->target = target;
        request->region = region;
        LeaveCriticalSection(&dcomp_shape_cs);
        return;
    }
    if (!(request = malloc(sizeof(*request))))
    {
        LeaveCriticalSection(&dcomp_shape_cs);
        if (region) DeleteObject(region);
        return;
    }
    request->hwnd = hwnd;
    request->target = target;
    request->region = region;
    list_add_tail(&dcomp_shape_requests, &request->entry);
    if (!dcomp_shape_worker_running)
    {
        if (QueueUserWorkItem(dcomp_shape_worker, NULL, WT_EXECUTEDEFAULT)) dcomp_shape_worker_running = TRUE;
        else ERR("Failed to queue the window shape worker.\n");
    }
    LeaveCriticalSection(&dcomp_shape_cs);
}

/* The composed alpha of a row, over nothing: what dcomp_render_pixel gives for scenes of whole pixels. For Vulkan, and where
 * the GPU route is off. The shape is computed at every present, and a whole window through dcomp_render_pixel took about 60 ms. */
static void dcomp_row_alpha(const struct dcomp_gpu_layer *layers, unsigned int count, int y, int width, float *alpha)
{
    unsigned int i;
    int x, x0, x1;

    memset(alpha, 0, width * sizeof(*alpha));
    for (i = 0; i < count; ++i)
    {
        const struct dcomp_gpu_layer *layer = &layers[i];
        const struct wined3d_dcomp_frame *frame = layer->frame;
        float opacity = layer->opacity, a;
        const uint32_t *row;

        if (!frame || !frame->pixels || y < layer->clip.top || y >= layer->clip.bottom
                || y < layer->y || y >= layer->y + (int)frame->height)
            continue;
        x0 = max(0, max(layer->clip.left, layer->x));
        x1 = min(width, min(layer->clip.right, layer->x + (int)frame->width));
        row = frame->pixels + (size_t)(y - layer->y) * frame->width;
        for (x = x0; x < x1; ++x)
        {
            a = (layer->ignore_alpha ? 1.0f : (row[x - layer->x] >> 24) / 255.0f) * opacity;
            alpha[x] = a + alpha[x] * (1.0f - a);
        }
    }
}

/* The region, in window coordinates, of the composed pixels whose alpha is at least one half. Rows with the same
 * runs share their rectangles. context_gl is NULL with Vulkan. */
static RGNDATA *dcomp_shape_region(struct wined3d_swapchain *swapchain, struct wined3d_context *context,
        struct wined3d_context_gl *context_gl, const RECT *client, int dx, int dy)
{
    const struct wined3d_dcomp_target_scene *scene = &swapchain->target_scene;
    struct dcomp_sample_transform transforms[WINED3D_DCOMP_MAX_LAYERS];
    unsigned int count = 0, capacity = 64, row_start = 0, row_count = 0, prev_start = 0, prev_count = 0, i;
    struct dcomp_gpu_layer layers[WINED3D_DCOMP_GPU_MAX_LAYERS];
    unsigned int layer_count;
    RGNDATA *data;
    RECT *rects, *grown, bound;
    struct dcomp_color color;
    float *alpha = NULL;
    BYTE *mask = NULL;
    BOOL soft_border, inside, same;
    int x, y, run;

    if (!scene->layer_count || !(rects = malloc(capacity * sizeof(*rects)))) return NULL;
    SetRectEmpty(&bound);
    if (context_gl && dcomp_gpu_scene_mask(swapchain, context_gl, client, &mask))
    {
        /* mostly so, for a program's main window */
        if (!mask)
        {
            SetRect(&rects[count++], dx, dy, client->right + dx, client->bottom + dy);
            goto build;
        }
    }
    else
    {
        if (!dcomp_prepare_layers(swapchain, scene, context, transforms, &soft_border)) goto failed;
        if (!dcomp_gpu_scene_layers(scene, layers, &layer_count) && !dcomp_gpu_scene_mapped(layers, layer_count))
            alpha = malloc(client->right * sizeof(*alpha));
    }
    for (y = 0; y < client->bottom; ++y)
    {
        row_start = count;
        row_count = 0;
        if (alpha) dcomp_row_alpha(layers, layer_count, y, client->right, alpha);
        for (x = 0, run = -1; x <= client->right; ++x)
        {
            inside = FALSE;
            if (x < client->right && mask)
            {
                inside = mask[(size_t)(client->bottom - 1 - y) * client->right + x] != 0;
            }
            else if (x < client->right && alpha)
            {
                inside = alpha[x] >= 0.5f;
            }
            else if (x < client->right)
            {
                color = (struct dcomp_color){0};
                dcomp_render_pixel(scene, transforms, 0, x + 0.5f, y + 0.5f, x + 0.5f, y + 0.5f, 1.0f, &color);
                inside = color.a >= 0.5f;
            }
            if (inside && run < 0) run = x;
            if (inside || run < 0) continue;
            if (count == capacity)
            {
                if (!(grown = realloc(rects, capacity * 2 * sizeof(*rects)))) goto failed;
                rects = grown;
                capacity *= 2;
            }
            SetRect(&rects[count++], run + dx, y + dy, x + dx, y + dy + 1);
            ++row_count;
            run = -1;
        }
        /* the same runs as the row above: that row's rectangles grow instead */
        same = row_count && row_count == prev_count;
        for (i = 0; same && i < row_count; ++i)
            same = rects[row_start + i].left == rects[prev_start + i].left
                    && rects[row_start + i].right == rects[prev_start + i].right
                    && rects[prev_start + i].bottom == y + dy;
        if (same)
        {
            for (i = 0; i < row_count; ++i) ++rects[prev_start + i].bottom;
            count = row_start;
            continue;
        }
        prev_start = row_start;
        prev_count = row_count;
    }
    /* Nothing drawn yet: the window stays as it is until there is content. (An empty region also leaves the target
     * child of another process with an empty visible region after later regions, so it is never given.) */
    if (!count) goto failed;
build:
    for (i = 0; i < count; ++i) UnionRect(&bound, &bound, &rects[i]);

    if (!(data = malloc(sizeof(data->rdh) + count * sizeof(RECT)))) goto failed;
    data->rdh.dwSize = sizeof(data->rdh);
    data->rdh.iType = RDH_RECTANGLES;
    data->rdh.nCount = count;
    data->rdh.nRgnSize = count * sizeof(RECT);
    data->rdh.rcBound = bound;
    memcpy(data->Buffer, rects, count * sizeof(RECT));
    free(alpha);
    free(mask);
    free(rects);
    return data;

failed:
    free(alpha);
    free(mask);
    free(rects);
    return NULL;
}

static void dcomp_update_shape(struct wined3d_swapchain *swapchain, struct wined3d_context *context,
        struct wined3d_context_gl *context_gl)
{
    HWND hwnd = swapchain->win_handle, root = GetAncestor(hwnd, GA_ROOT);
    HRGN region = NULL, current;
    RECT client, window;
    POINT origin = {0, 0};
    RGNDATA *data = NULL;
    int kind, dx = 0, dy = 0;
    BOOL unshaped;

    if (!root) return;
    if (dcomp_shape_root(root, hwnd))
    {
        if (!GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0
                || !GetWindowRect(root, &window) || !ClientToScreen(hwnd, &origin))
            return;
        dx = origin.x - window.left;
        dy = origin.y - window.top;
        /* an opaque layer over the whole target leaves nothing to cut */
        if (!dcomp_has_opaque_cover(&swapchain->target_scene, &client)
                && !(data = dcomp_shape_region(swapchain, context, context_gl, &client, dx, dy)))
            return;
        /* and a shape that is the whole window is none. Both forms can take turns from frame to frame (Copilot), and
         * each change of the region makes the application draw another frame: that never ended. */
        if (data && data->rdh.nCount == 1)
        {
            const RECT *r = (const RECT *)data->Buffer;

            if (r->left <= 0 && r->top <= 0 && r->right >= window.right - window.left
                    && r->bottom >= window.bottom - window.top)
            {
                free(data);
                data = NULL;
            }
        }
    }
    /* dcomp hides a sheet until its first shape (an empty region): replaced here, or removed if there is none */
    if ((unshaped = !!GetPropW(root, WINE_DCOMP_UNSHAPED_PROP)))
    {
        /* only while dcomp's empty region is still there: a region the application set since then stays */
        current = CreateRectRgn(0, 0, 0, 0);
        if (GetWindowRgn(root, current) != NULLREGION)
        {
            RemovePropW(root, WINE_DCOMP_UNSHAPED_PROP);
            unshaped = FALSE;
        }
        DeleteObject(current);
    }
    if (!data && !swapchain->dcomp_shape && !unshaped) return;
    if (data && swapchain->dcomp_shape && data->rdh.nCount == swapchain->dcomp_shape->rdh.nCount
            && !memcmp(data, swapchain->dcomp_shape, sizeof(data->rdh) + data->rdh.nRgnSize))
    {
        free(data);
        return;
    }
    if (data && !swapchain->dcomp_shape && !unshaped)
    {
        /* a region the application set itself stays */
        current = CreateRectRgn(0, 0, 0, 0);
        kind = GetWindowRgn(root, current);
        DeleteObject(current);
        if (kind != ERROR)
        {
            free(data);
            return;
        }
    }
    /* The rest of the sheet, outside the target, is the window's own drawing, black or blank where it is meant
     * to be clear (Chromium's popups while their target grows): it is cut too. */
    if (data && !(region = ExtCreateRegion(NULL, sizeof(data->rdh) + data->rdh.nRgnSize, data)))
    {
        free(data);
        return;
    }
    TRACE("Window %p of target %p, %lu rectangles.\n", root, hwnd, data ? data->rdh.nCount : 0);
    free(swapchain->dcomp_shape);
    swapchain->dcomp_shape = data;
    if (unshaped) RemovePropW(root, WINE_DCOMP_UNSHAPED_PROP);
    dcomp_queue_shape(root, hwnd, region);
}

/* WINE_EXPERIMENTAL=dcomplayers (WAYLAND_DCOMP_LAYERS.md, G3): a scene the compositor can express is shown as compositor
 * layers through WGL_WINE_layer, as DWM composes shared surfaces, instead of being composed here. Each producer's back
 * buffers are exported once; its Present shows the buffer it drew (flip model) and the target's swapchain draws
 * nothing. A scene that does not qualify, and any failure, keeps the routes above. */
struct dcomp_layer_plan
{
    RECT dst;       /* in the target's client coordinates; empty: hidden */
    RECT src;       /* in buffer pixels */
    GLint opacity, radius, mask, filter;
    GLint effects;  /* the WGL_LAYER_EFFECTS_WINE bits the layer needs */
    BOOL opaque;    /* DXGI_ALPHA_MODE_IGNORE: buffers imported without alpha (WGL_LAYER_OPAQUE_WINE) */
};

struct dcomp_rectf
{
    float left, top, right, bottom;
};

static LONG dcomp_round(float value)
{
    return floorf(value + 0.5f);
}

static void dcomp_rectf_intersect(struct dcomp_rectf *rect, const struct dcomp_rectf *other)
{
    rect->left = fmaxf(rect->left, other->left);
    rect->top = fmaxf(rect->top, other->top);
    rect->right = fminf(rect->right, other->right);
    rect->bottom = fminf(rect->bottom, other->bottom);
}

/* The qualification rule: every layer is expressible. Matrices with no rotation or skew and a positive scale, no soft
 * border, content only from swapchains (not retained frames) with an exportable format, rounded clips only on leaf
 * swapchain layers, with equal circular radii and the clip inside the content and every ancestor's clip, group opacity
 * only over a single swapchain (or multiplied), and a topmost target or one without GDI content. Ancestors' clips are
 * intersected and their opacities multiplied into each layer. */
static BOOL dcomp_layers_plan(const struct wined3d_dcomp_target_scene *scene, struct dcomp_layer_plan *plans,
        const char **why)
{
    struct dcomp_rectf clip[WINED3D_DCOMP_MAX_LAYERS + 1], own, d;
    unsigned int ends[WINED3D_DCOMP_MAX_LAYERS], depth = 0, i, j, contents;
    float opacity[WINED3D_DCOMP_MAX_LAYERS + 1], o, r = 0.0f;
    HWND hwnd = scene->target_hwnd;

    /* a layer stacks above the window's GDI content: only where DComp draws above it too, or where there is none */
    if (!(GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP)
            && (!GetPropW(hwnd, WINE_DCOMP_UNDERLAY_TOP_PROP) || GetPropW(hwnd, WINE_DCOMP_UNDERLAY_BOTTOM_PROP)))
    {
        *why = "the target has GDI content and is not topmost only";
        return FALSE;
    }
    /* a glass sheet target needs its window region cut from the composed pixels */
    if (dcomp_shape_root(GetAncestor(hwnd, GA_ROOT), hwnd))
    {
        *why = "a glass sheet target without DwmAlpha needs a window region";
        return FALSE;
    }

    clip[0].left = clip[0].top = -INFINITY;
    clip[0].right = clip[0].bottom = INFINITY;
    opacity[0] = 1.0f;
    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct wined3d_dcomp_layer *layer = &scene->layers[i];
        const struct wined3d_dcomp_frame *frame = layer->frame;
        const struct wined3d_swapchain_desc *desc;
        const struct wined3d_dcomp_frame *host;
        struct wined3d_texture *tex;
        unsigned int width, height;
        struct dcomp_layer_plan *plan = &plans[i];
        BOOL rounded = FALSE;

        while (depth && ends[depth - 1] <= i) --depth;
        memset(plan, 0, sizeof(*plan));
        /* a leaf with no content draws nothing, whatever its transform or clip: structure only (a XAML tree has many) */
        if (!frame && layer->subtree_end == i + 1) continue;
        if (layer->m12 != 0.0f || layer->m21 != 0.0f || !(layer->m11 > 0.0f) || !(layer->m22 > 0.0f)
                || layer->soft_border)
        {
            *why = "rotation, skew, a non-positive scale or a soft border";
            return FALSE;
        }

        o = opacity[depth] * layer->opacity;
        d = clip[depth];
        if (layer->has_clip)
        {
            own.left = layer->m31 + layer->m11 * layer->clip_rect.left;
            own.top = layer->m32 + layer->m22 * layer->clip_rect.top;
            own.right = layer->m31 + layer->m11 * layer->clip_rect.right;
            own.bottom = layer->m32 + layer->m22 * layer->clip_rect.bottom;
            dcomp_rectf_intersect(&d, &own);
            r = fmaxf(fmaxf(layer->radius_tl_x, layer->radius_tr_x), fmaxf(layer->radius_bl_x, layer->radius_br_x));
            rounded = r > 0.0f || layer->radius_tl_y > 0.0f || layer->radius_tr_y > 0.0f
                    || layer->radius_bl_y > 0.0f || layer->radius_br_y > 0.0f;
            if (rounded && (layer->subtree_end != i + 1 || layer->m11 != layer->m22
                    || layer->radius_tl_x != layer->radius_tl_y || layer->radius_tr_x != layer->radius_tr_y
                    || layer->radius_bl_x != layer->radius_bl_y || layer->radius_br_x != layer->radius_br_y
                    || (layer->radius_tl_x && layer->radius_tl_x != r) || (layer->radius_tr_x && layer->radius_tr_x != r)
                    || (layer->radius_bl_x && layer->radius_bl_x != r) || (layer->radius_br_x && layer->radius_br_x != r)))
            {
                *why = "a rounded clip that is not one circular radius on a leaf";
                return FALSE;
            }
        }
        /* an isolated group's opacity applies once to the group: the same as per layer only over one content layer */
        if (!layer->opacity_mode && layer->opacity != 1.0f)
        {
            for (j = i, contents = 0; j < layer->subtree_end; ++j) if (scene->layers[j].frame) ++contents;
            if (contents > 1)
            {
                *why = "group opacity over more than one content layer";
                return FALSE;
            }
        }
        clip[depth + 1] = d;
        opacity[depth + 1] = o;
        ends[depth++] = layer->subtree_end;

        if (!frame) continue;
        /* retained frames (composition surfaces) are CPU copies, unless the surface's two snapshot frames are a pair
         * (dxgi, wined3d_dcomp_frame_pair): then the pair is one layer. Every surface of the scene has its own pair (dxgi keeps
         * the frames per presenting swap chain, so a surface in two targets has a pair in each). */
        if (!frame->owner)
        {
            struct dcomp_pair *pair = ReadPointerAcquire((void **)&frame->pair);

            if (!frame->surface || !pair || !frame->gpu_texture)
            {
                *why = "a retained frame (composition surface) that is not one of a pair";
                return FALSE;
            }
            host = &pair->host;
            tex = frame->gpu_texture;
            if ((tex->resource.format->id != WINED3DFMT_B8G8R8A8_UNORM && tex->resource.format->id != WINED3DFMT_R8G8B8A8_UNORM)
                    || tex->resource.multisample_type != WINED3D_MULTISAMPLE_NONE
                    || tex->resource.draw_binding != WINED3D_LOCATION_TEXTURE_RGB
                    || wined3d_texture_gl(tex)->target != GL_TEXTURE_2D)
            {
                *why = "the surface's format, sample count or texture target";
                return FALSE;
            }
            width = frame->width;
            height = frame->height;
        }
        else
        {
            host = frame;
            desc = &frame->owner->state.desc;
            if ((desc->backbuffer_format != WINED3DFMT_B8G8R8A8_UNORM && desc->backbuffer_format != WINED3DFMT_R8G8B8A8_UNORM)
                    || desc->multisample_type != WINED3D_MULTISAMPLE_NONE
                    || desc->backbuffer_count < 2 || desc->backbuffer_count > ARRAY_SIZE(frame->layer_textures)
                    || frame->owner->back_buffers[0]->resource.draw_binding != WINED3D_LOCATION_TEXTURE_RGB
                    || wined3d_texture_gl(frame->owner->back_buffers[0])->target != GL_TEXTURE_2D)
            {
                *why = "the producer's format, sample count, buffer count or texture target";
                return FALSE;
            }
            width = desc->backbuffer_width;
            height = desc->backbuffer_height;
        }
        if (host->layer_failed)
        {
            *why = "the producer's buffers could not be exported or imported";
            return FALSE;
        }
        /* DXGI_ALPHA_MODE_IGNORE: imported opaque (an X format), so the drawn alpha is not blended */
        plan->opaque = layer->ignore_alpha;
        for (j = 0; j < i; ++j) if (scene->layers[j].frame == frame)
        {
            *why = "a swapchain shown twice";
            return FALSE;
        }
        own.left = layer->m31;
        own.top = layer->m32;
        own.right = layer->m31 + layer->m11 * width;
        own.bottom = layer->m32 + layer->m22 * height;
        dcomp_rectf_intersect(&d, &own);
        /* ponytail: whole client pixels; fractional placement rounds (sub-pixel shift), wl_fixed sources would not */
        /* WGL_WINE_layer takes coordinates within +-2^20 */
        if (fabsf(d.left) > 1048576.0f || fabsf(d.top) > 1048576.0f
                || fabsf(d.right) > 1048576.0f || fabsf(d.bottom) > 1048576.0f)
        {
            *why = "coordinates beyond 2^20";
            return FALSE;
        }
        SetRect(&plan->dst, dcomp_round(d.left), dcomp_round(d.top), dcomp_round(d.right), dcomp_round(d.bottom));
        if (o <= 0.0f || plan->dst.right <= plan->dst.left || plan->dst.bottom <= plan->dst.top)
        {
            SetRectEmpty(&plan->dst);
            continue;
        }
        SetRect(&plan->src, dcomp_round((d.left - layer->m31) / layer->m11), dcomp_round((d.top - layer->m32) / layer->m22),
                dcomp_round((d.right - layer->m31) / layer->m11), dcomp_round((d.bottom - layer->m32) / layer->m22));
        plan->opacity = min(65535, dcomp_round(fminf(o, 1.0f) * 65535.0f));
        plan->filter = layer->interpolation_mode ? 0 : 1;
        if (rounded)
        {
            RECT clip_rect;

            /* the compositor rounds the destination's corners: it must be the clip itself */
            SetRect(&clip_rect, dcomp_round(layer->m31 + layer->m11 * layer->clip_rect.left),
                    dcomp_round(layer->m32 + layer->m22 * layer->clip_rect.top),
                    dcomp_round(layer->m31 + layer->m11 * layer->clip_rect.right),
                    dcomp_round(layer->m32 + layer->m22 * layer->clip_rect.bottom));
            if (!EqualRect(&clip_rect, &plan->dst))
            {
                *why = "a rounded clip that is not the layer's whole destination";
                return FALSE;
            }
            plan->radius = dcomp_round(r * layer->m11);
            plan->mask = (layer->radius_tl_x ? 1 : 0) | (layer->radius_tr_x ? 2 : 0)
                    | (layer->radius_br_x ? 4 : 0) | (layer->radius_bl_x ? 8 : 0);
        }
        if (plan->opacity < 65535) plan->effects |= 1;
        if (plan->radius) plan->effects |= 2;
        if (plan->filter && (plan->dst.right - plan->dst.left != plan->src.right - plan->src.left
                || plan->dst.bottom - plan->dst.top != plan->src.bottom - plan->src.top))
            plan->effects |= 4;
    }
    return TRUE;
}

static int dcomp_layer_index(const struct wined3d_dcomp_frame *frame, struct wined3d_texture *texture)
{
    GLuint name = wined3d_texture_gl(texture)->texture_rgb.name;
    unsigned int i;

    for (i = 0; i < frame->layer_count; ++i) if (frame->layer_textures[i] == name) return i;
    return -1;
}

/* Export the producer's back buffers as the layer's buffers, once per set of buffers (again after ResizeBuffers). For a
 * composition surface, frame is the pair's host and the buffers are the two snapshot textures. */
static BOOL dcomp_layer_export(struct wined3d_dcomp_frame *frame, struct wined3d_context_gl *context_gl,
        HWND hwnd, HDC dc, BOOL opaque)
{
    const GLint opaque_attribs[] = {WGL_LAYER_OPAQUE_WINE, opaque, 0};
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    struct wined3d_swapchain *owner = frame->owner;
    struct wined3d_texture *buffers[ARRAY_SIZE(frame->layer_textures)];
    unsigned int i, count, width, height;
    GLuint textures[ARRAY_SIZE(frame->layer_textures)];

    if (owner)
    {
        count = owner->state.desc.backbuffer_count;
        width = owner->state.desc.backbuffer_width;
        height = owner->state.desc.backbuffer_height;
        for (i = 0; i < count; ++i) buffers[i] = owner->back_buffers[i];
    }
    else
    {
        count = 2;
        width = frame->width;
        height = frame->height;
        buffers[0] = frame->pair_textures[0];
        buffers[1] = frame->pair_textures[1];
    }
    for (i = 0; i < count; ++i)
    {
        if (!wined3d_texture_prepare_location(buffers[i], 0, &context_gl->c, WINED3D_LOCATION_TEXTURE_RGB))
            return FALSE;
        textures[i] = wined3d_texture_gl(buffers[i])->texture_rgb.name;
    }
    if (frame->layer && frame->layer_hwnd != hwnd)
    {
        GL_EXTCALL(wglDestroyLayerWINE(frame->layer));
        frame->layer = 0;
    }
    if (frame->layer && frame->layer_count == count && frame->layer_width == width && frame->layer_height == height
            && frame->layer_opaque == opaque)
    {
        /* the spare's names, in the ring while the compositor holds a buffer, are not exported and stay out of the set */
        for (i = 0; i < count && (dcomp_layer_index(frame, buffers[i]) >= 0 || (owner && owner->dcomp_spare_held >= 0
                && textures[i] == owner->dcomp_spare_name)); ++i) {}
        if (i == count) return TRUE;
    }
    if (!frame->layer)
    {
        if (!(frame->layer = GL_EXTCALL(wglCreateLayerWINE(dc)))) goto failed;
        frame->layer_hwnd = hwnd;
    }
    /* the next buffer set takes the mode; when the compositor can show it neither as an X format nor through an
     * opaque region, the set fails and the producer is composed */
    if (!GL_EXTCALL(wglSetLayerAttribsWINE(frame->layer, opaque_attribs))) goto failed;
    if (!GL_EXTCALL(wglSetLayerBuffersWINE(frame->layer, count, textures, width, height))) goto failed;
    /* the set decides the effects: an opaque one kept in its alpha format has neither opacity nor corners */
    if (!GL_EXTCALL(wglQueryLayerWINE(frame->layer, WGL_LAYER_EFFECTS_WINE, &frame->layer_effects)))
        frame->layer_effects = 0;
    frame->layer_opaque = opaque;
    memcpy(frame->layer_textures, textures, count * sizeof(*textures));
    frame->layer_count = count;
    frame->layer_width = width;
    frame->layer_height = height;
    frame->layer_buffer = -1;
    frame->layer_query = gl_info->gl_ops.ext.p_wglQueryLayerWINE;
    TRACE_(dcomplayers)("Swapchain %p: %u %ux%u buffers exported as %slayer %u of window %p, effects %#x.\n",
            owner ? (void *)owner : (void *)frame, count, width, height, opaque ? "opaque " : "", frame->layer, hwnd,
            frame->layer_effects);
    return TRUE;

failed:
    WARN_(dcomplayers)("Swapchain %p cannot be a compositor layer; it is composed as before.\n",
            owner ? (void *)owner : (void *)frame);
    if (frame->layer) GL_EXTCALL(wglDestroyLayerWINE(frame->layer));
    frame->layer = 0;
    frame->layer_failed = TRUE;
    return FALSE;
}

static BOOL dcomp_layer_show(struct wined3d_dcomp_frame *frame, struct wined3d_context_gl *context_gl, int index)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;

    if (!GL_EXTCALL(wglShowLayerBufferWINE(frame->layer, index))) return FALSE;
    frame->layer_buffer = index;
    if (index >= 0) frame->shown_tick = GetTickCount();
    return TRUE;
}

/* A target without a redirection bitmap shows nothing of its own on Windows, only what DComp draws: under its layers
 * its window surface (ARGB with DwmAlpha) must stay transparent, not keep its first fill or a repaint's brush. With
 * check, the surface is cleared only if it is not clear already: the clear is itself a flush, which asks for a repaint
 * (a CLEAR_ONLY present) again. */
static void dcomp_clear_gdi(HWND hwnd, HDC dc, BOOL check)
{
    BITMAPINFO info = {{sizeof(BITMAPINFOHEADER)}};
    HGDIOBJ previous = NULL;
    HBITMAP bitmap;
    uint32_t *bits;
    size_t i, count;
    HDC memory;
    RECT client;

    if (!GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0) return;
    info.bmiHeader.biWidth = client.right;
    info.bmiHeader.biHeight = -client.bottom;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    if (!(bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void **)&bits, NULL, 0))) return;
    count = (size_t)client.right * client.bottom;
    if ((memory = CreateCompatibleDC(NULL)) && (previous = SelectObject(memory, bitmap)) && previous != HGDI_ERROR)
    {
        if (check && BitBlt(memory, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY))
        {
            GdiFlush();
            for (i = 0; i < count && !bits[i]; ++i) {}
            if (i == count) goto done;
        }
        memset(bits, 0, count * sizeof(*bits));
        BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        TRACE_(dcomplayers)("Cleared the window surface of target %p, %ldx%ld.\n", hwnd, client.right, client.bottom);
    }
done:
    if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
    if (memory) DeleteDC(memory);
    DeleteObject(bitmap);
}

/* Present the target scene as compositor layers. FALSE: it is composed as before. */
/* Test hook, WINED3D_DCOMP_TEST_HOLD=all|next with WINED3D_DCOMP_TEST_HOLD_MS (default 200): the buffers shown more
 * recently than that are reported as still held by the compositor: every buffer (all) or only the one the application
 * would get next (next). Off when unset. */
static BOOL dcomp_test_hold(int index, int next, DWORD shown_tick)
{
    DWORD hold_ms = 200;
    char env[32];
    int mode = 0;

    /* read at each check, so that a test can switch it on and off; the checks are few */
    if (GetEnvironmentVariableA("WINED3D_DCOMP_TEST_HOLD", env, sizeof(env)))
        mode = !strcmp(env, "all") ? 1 : !strcmp(env, "next") ? 2 : 0;
    if (!mode) return FALSE;
    if (GetEnvironmentVariableA("WINED3D_DCOMP_TEST_HOLD_MS", env, sizeof(env))) hold_ms = atoi(env);
    if ( GetTickCount() - shown_tick >= hold_ms) return FALSE;
    return mode == 1 || index == next;
}

/* Whether the compositor released buffer index of the producer's layer (it may be drawn into); a failed query counts as
 * held. next: the buffer the application gets after this Present, for the test hook. */
static BOOL dcomp_buffer_released(struct wined3d_context_gl *context_gl, struct wined3d_dcomp_frame *frame,
        int index, int next)
{
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    GLint released = 0;

    if (dcomp_test_hold(index, next, frame->shown_tick)) return FALSE;
    return GL_EXTCALL(wglQueryLayerWINE(frame->layer, WGL_LAYER_RELEASED_BUFFERS_WINE, &released))
            && (released & (1 << index));
}

/* Gives two textures each other's GL names and contents, as the rotation of the back buffers does. */
static void dcomp_swap_texture_names(struct wined3d_texture *a, struct wined3d_texture *b, struct wined3d_context *context)
{
    static const DWORD supported = WINED3D_LOCATION_TEXTURE_RGB | WINED3D_LOCATION_RB_MULTISAMPLE;
    struct wined3d_texture_gl *ta = wined3d_texture_gl(a), *tb = wined3d_texture_gl(b);
    struct gl_texture tex;
    GLuint rb;
    DWORD la, lb;

    if (!(ta->t.sub_resources[0].locations & supported))
        wined3d_texture_load_location(&ta->t, 0, context, ta->t.resource.draw_binding);
    if (!(tb->t.sub_resources[0].locations & supported))
        wined3d_texture_load_location(&tb->t, 0, context, tb->t.resource.draw_binding);
    la = ta->t.sub_resources[0].locations & supported;
    lb = tb->t.sub_resources[0].locations & supported;
    tex = ta->texture_rgb; ta->texture_rgb = tb->texture_rgb; tb->texture_rgb = tex;
    rb = ta->rb_multisample; ta->rb_multisample = tb->rb_multisample; tb->rb_multisample = rb;
    wined3d_texture_validate_location(&ta->t, 0, lb);
    wined3d_texture_invalidate_location(&ta->t, 0, ~lb);
    wined3d_texture_validate_location(&tb->t, 0, la);
    wined3d_texture_invalidate_location(&tb->t, 0, ~la);
    device_invalidate_state(a->resource.device, STATE_FRAMEBUFFER);
}

/* BINT-17: a buffer the compositor holds is never drawn into. The buffer the application gets after this Present
 * (back buffer 1, before the rotation) is checked; held after a short wait, another released buffer takes its place in
 * the order, and if none is free the application gets a buffer that is not shown (a spare) and that frame is composed
 * on the CPU, as for any buffer the layer route cannot show. Nothing waits for the compositor beyond the short bound. */
static void dcomp_next_buffer_free(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl,
        struct wined3d_dcomp_frame *frame)
{
    unsigned int count = swapchain->state.desc.backbuffer_count, k;
    int next, other, i;

    if ((next = dcomp_layer_index(frame, swapchain->back_buffers[1])) < 0) return;
    for (i = 0; i < 20; ++i)
    {
        if (dcomp_buffer_released(context_gl, frame, next, next)) return;
        Sleep(1);
    }
    for (k = 2; k < count; ++k)
    {
        if ((other = dcomp_layer_index(frame, swapchain->back_buffers[k])) < 0
                || !dcomp_buffer_released(context_gl, frame, other, next))
            continue;
        dcomp_swap_texture_names(swapchain->back_buffers[1], swapchain->back_buffers[k], &context_gl->c);
        ++swapchain->dcomp_buffer_swaps;
        return;
    }
    /* none free: the application draws into a buffer that is not shown (the spare's names, which may be in the ring
     * already); its frame cannot be a layer */
    for (k = 0; k < count; ++k)
    {
        if (k == 1 || dcomp_layer_index(frame, swapchain->back_buffers[k]) >= 0) continue;
        dcomp_swap_texture_names(swapchain->back_buffers[1], swapchain->back_buffers[k], &context_gl->c);
        ++swapchain->dcomp_buffers_held;
        return;
    }
    if (dcomp_layer_index(frame, swapchain->back_buffers[1]) < 0)
    {
        ++swapchain->dcomp_buffers_held;
        return;
    }
    if (swapchain->dcomp_spare_held < 0 && swapchain->dcomp_spare)
    {
        wined3d_texture_load_location(swapchain->dcomp_spare, 0, &context_gl->c,
                swapchain->dcomp_spare->resource.draw_binding);
        swapchain->dcomp_spare_name = wined3d_texture_gl(swapchain->dcomp_spare)->texture_rgb.name;
        dcomp_swap_texture_names(swapchain->back_buffers[1], swapchain->dcomp_spare, &context_gl->c);
        swapchain->dcomp_spare_held = next;
        ++swapchain->dcomp_buffers_held;
        return;
    }
    {
        static LONG once;
        if (!InterlockedExchange(&once, 1))
            WARN_(dcomplayers)("The compositor holds every buffer and there is no spare; handing out buffer %d anyway.\n", next);
    }
    ++swapchain->dcomp_buffers_forced;
}

/* After a Present: the held buffer the spare keeps goes back into the ring in place of the spare's names, once the
 * compositor released it and the application is not drawing into the spare's names. */
static void dcomp_spare_restore(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl)
{
    struct wined3d_dcomp_frame *frame = dcomp_cs_frame(swapchain);
    unsigned int k;

    if (swapchain->dcomp_spare_held < 0 || !frame || !frame->layer) return;
    if (!dcomp_buffer_released(context_gl, frame, swapchain->dcomp_spare_held, -1)) return;
    for (k = 1; k < swapchain->state.desc.backbuffer_count; ++k)
    {
        if (wined3d_texture_gl(swapchain->back_buffers[k])->texture_rgb.name != swapchain->dcomp_spare_name) continue;
        dcomp_swap_texture_names(swapchain->back_buffers[k], swapchain->dcomp_spare, &context_gl->c);
        swapchain->dcomp_spare_held = -1;
        return;
    }
}

static BOOL swapchain_gl_present_layers(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl,
        unsigned int swap_interval, uint32_t flags)
{
    const struct wined3d_dcomp_target_scene *scene = &swapchain->target_scene;
    const struct wined3d_gl_info *gl_info = context_gl->gl_info;
    struct dcomp_layer_plan plans[WINED3D_DCOMP_MAX_LAYERS];
    struct wined3d_dcomp_frame *frame, *own = dcomp_cs_frame(swapchain), *hosts[WINED3D_DCOMP_MAX_LAYERS];
    GLuint shown[WINED3D_DCOMP_MAX_LAYERS];
    unsigned int i, j, contents = 0, shown_count = 0, surface_layers = 0;
    struct wined3d_texture *texture;
    BOOL own_shown = FALSE, ret = FALSE;
    const char *why = NULL;
    HDC dc = NULL;
    int index;

    if (!dcomp_layers_enabled()) return FALSE;
    if (!gl_info->supported[WGL_WINE_LAYER])
    {
        static LONG once;
        if (!InterlockedExchange(&once, 1))
            WARN_(dcomplayers)("No WGL_WINE_layer: DirectComposition scenes are composed as before.\n");
        return FALSE;
    }
    /* the producer's context may draw to its own composition window: layers and commits use the target's DC */
    if (!(dc = GetDCEx(scene->target_hwnd, 0, DCX_USESTYLE | DCX_WINE_COMPOSITION)))
    {
        why = "no DC for the target window";
        goto compose;
    }
    if (!dcomp_layers_plan(scene, plans, &why)) goto compose;
    for (i = 0; i < scene->layer_count; ++i)
    {
        hosts[i] = NULL;
        if (!(frame = scene->layers[i].frame)) continue;
        ++contents;
        if (frame->owner) hosts[i] = frame;
        else
        {
            struct dcomp_pair *pair = ReadPointerAcquire((void **)&frame->pair);

            /* its partner was released since the plan: the frame is composed again */
            if (!pair)
            {
                why = "a retained frame (composition surface) that is not one of a pair";
                goto compose;
            }
            hosts[i] = &pair->host;
        }
        if (!dcomp_layer_export(hosts[i], context_gl, scene->target_hwnd, dc, plans[i].opaque))
        {
            why = plans[i].opaque ? "a producer's buffers could not be exported or imported opaque (X format)"
                    : "a producer's buffers could not be exported or imported";
            goto compose;
        }
        if (plans[i].effects & ~hosts[i]->layer_effects)
        {
            static LONG once;
            if (!InterlockedExchange(&once, 1))
                WARN_(dcomplayers)("The compositor lacks effects %#x; such scenes are composed as before.\n",
                        plans[i].effects & ~hosts[i]->layer_effects);
            why = "the compositor lacks an effect the scene needs";
            goto compose;
        }
    }
    /* revoking a scene that was never shown as layers stays on the composed route */
    if (!contents && !swapchain->dcomp_layered) goto done;

    for (i = 0; i < scene->layer_count; ++i)
    {
        const struct dcomp_layer_plan *plan = &plans[i];
        GLint attribs[] =
        {
            WGL_LAYER_X_WINE, plan->dst.left, WGL_LAYER_Y_WINE, plan->dst.top,
            WGL_LAYER_WIDTH_WINE, plan->dst.right - plan->dst.left,
            WGL_LAYER_HEIGHT_WINE, plan->dst.bottom - plan->dst.top,
            WGL_LAYER_SOURCE_X_WINE, plan->src.left, WGL_LAYER_SOURCE_Y_WINE, plan->src.top,
            WGL_LAYER_SOURCE_WIDTH_WINE, plan->src.right - plan->src.left,
            WGL_LAYER_SOURCE_HEIGHT_WINE, plan->src.bottom - plan->src.top,
            WGL_LAYER_OPACITY_WINE, plan->opacity, WGL_LAYER_CORNER_RADIUS_WINE, plan->radius,
            WGL_LAYER_CORNER_MASK_WINE, plan->mask, WGL_LAYER_FILTER_WINE, plan->filter,
            WGL_LAYER_Z_ORDER_WINE, i, 0
        };

        if (!(frame = scene->layers[i].frame)) continue;
        if (!GL_EXTCALL(wglSetLayerAttribsWINE(hosts[i]->layer, attribs)))
        {
            why = "the layer attributes were refused";
            goto compose;
        }
        if (hosts[i] != frame)
        {
            /* a composition surface: its pair's buffer for this frame. The snapshot rule keeps the other buffer free
             * for the next draw; a Commit that changed the surface flipped the index. */
            index = frame->pair_index;
            if (!wined3d_texture_load_location(frame->gpu_texture, 0, &context_gl->c, WINED3D_LOCATION_TEXTURE_RGB))
            {
                why = "a surface's snapshot could not be loaded";
                goto compose;
            }
            if (hosts[i]->layer_buffer != index)
            {
                /* the copy's commands must reach the GPU before the compositor reads the buffer */
                gl_info->gl_ops.gl.p_glFlush();
                if (!dcomp_layer_show(hosts[i], context_gl, index))
                {
                    why = "a surface's buffer could not be shown";
                    goto compose;
                }
            }
            shown[shown_count++] = hosts[i]->layer;
            ++surface_layers;
            continue;
        }
        if (frame == own && !(flags & WINED3D_PRESENT_CLEAR_ONLY))
        {
            /* the frame just drawn, in back buffer 0; rotation hands the application the next one */
            texture = swapchain->back_buffers[0];
            if (!wined3d_texture_load_location(texture, 0, &context_gl->c, WINED3D_LOCATION_TEXTURE_RGB)
                    || (index = dcomp_layer_index(frame, texture)) < 0)
            {
                why = "the drawn back buffer is not an exported buffer";
                goto compose;
            }
            if (swapchain->device->context_count > 1)
            {
                WARN_(d3d_perf)("Multiple contexts, calling glFinish() to enforce ordering.\n");
                gl_info->gl_ops.gl.p_glFinish();
            }
            if (!dcomp_layer_show(frame, context_gl, index))
            {
                why = "a buffer could not be shown";
                goto compose;
            }
            own_shown = TRUE;
        }
        else if (frame->layer_buffer == -1 && frame->presented)
        {
            /* not shown yet: the producer's last presented frame, rotated to its last back buffer */
            texture = frame->owner->back_buffers[frame->owner->state.desc.backbuffer_count - 1];
            if (!wined3d_texture_load_location(texture, 0, &context_gl->c, WINED3D_LOCATION_TEXTURE_RGB)
                    || (index = dcomp_layer_index(frame, texture)) < 0 || !dcomp_layer_show(frame, context_gl, index))
            {
                why = "a producer's last frame could not be shown";
                goto compose;
            }
        }
        if (frame == own) own = NULL;
    }
    /* a producer that left the scene (or a revoked one) hides its layer */
    if (own && own->layer) dcomp_layer_show(own, context_gl, -1);
    /* so does a composition surface that left it */
    for (i = 0; i < swapchain->dcomp_shown_count; ++i)
    {
        for (j = 0; j < shown_count && shown[j] != swapchain->dcomp_shown_layers[i]; ++j) {}
        if (j == shown_count) GL_EXTCALL(wglShowLayerBufferWINE(swapchain->dcomp_shown_layers[i], -1));
    }
    memcpy(swapchain->dcomp_shown_layers, shown, shown_count * sizeof(*shown));
    swapchain->dcomp_shown_count = shown_count;

    if (!swapchain->dcomp_layered && contents)
    {
        TRACE_(dcomplayers)("Swapchain %p shows the scene of window %p as %u layers.\n",
                swapchain, scene->target_hwnd, contents);
        if (swapchain->dcomp_drawable_used)
        {
            /* the last composed frame would stay under the layers */
            wined3d_context_gl_apply_fbo_state_explicit(context_gl, GL_FRAMEBUFFER,
                    NULL, 0, NULL, 0, WINED3D_LOCATION_DRAWABLE);
            gl_info->gl_ops.gl.p_glDisable(GL_SCISSOR_TEST);
            gl_info->gl_ops.gl.p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            gl_info->gl_ops.gl.p_glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            gl_info->gl_ops.gl.p_glClear(GL_COLOR_BUFFER_BIT);
            context_invalidate_state(&context_gl->c, STATE_RASTERIZER);
            context_invalidate_state(&context_gl->c, STATE_BLEND);
            context_invalidate_state(&context_gl->c, STATE_FRAMEBUFFER);
            gl_info->gl_ops.wgl.p_wglSwapBuffers(context_gl->dc);
            swapchain->dcomp_drawable_used = FALSE;
        }
    }
    if (contents && (GetWindowLongW(scene->target_hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP))
    {
        BOOL entering = !swapchain->dcomp_layered, resized;
        RECT client;

        /* on entering and after a resize at once; at a repaint (Commit, a flush of the target) only if not clear */
        GetClientRect(scene->target_hwnd, &client);
        resized = client.right != swapchain->dcomp_cleared_size.cx || client.bottom != swapchain->dcomp_cleared_size.cy;
        if (entering || resized || (flags & WINED3D_PRESENT_CLEAR_ONLY))
            dcomp_clear_gdi(scene->target_hwnd, dc, !entering && !resized);
        swapchain->dcomp_cleared_size.cx = client.right;
        swapchain->dcomp_cleared_size.cy = client.bottom;
    }
    /* an emptied (revoked) scene leaves the layered route: the next scene starts afresh */
    swapchain->dcomp_layered = contents != 0;
    if (contents)
    {
        ++swapchain->dcomp_layer_scenes;
        swapchain->dcomp_layers_shown += contents;
        swapchain->dcomp_surface_layers_shown += surface_layers;
    }
    if (!GL_EXTCALL(wglCommitLayersWINE(dc))) ERR_(dcomplayers)("Failed to commit the layers.\n");
    TRACE_(dcomplayers)("Swapchain %p, flags %#x: %u layers committed%s.\n", swapchain, flags, contents,
            own_shown ? ", new frame shown" : "");

    /* ponytail: polls the layer state (1 ms steps, bounded); an event to wait on would spare the polling */
    if (own_shown)
    {
        GLint presented = -1;

        frame = dcomp_cs_frame(swapchain);
        /* a sync interval waits until the compositor presented the frame (wp_presentation); FALSE: unknown */
        for (i = 0; swap_interval && i < 50 && presented != frame->layer_buffer; ++i)
        {
            if (!GL_EXTCALL(wglQueryLayerWINE(frame->layer, WGL_LAYER_PRESENTED_BUFFER_WINE, &presented))) break;
            if (presented != frame->layer_buffer) Sleep(1);
        }
        /* rotation hands the application back buffer 1 next: the compositor must have released it, or the
         * application gets another buffer (BINT-17) */
        dcomp_next_buffer_free(swapchain, context_gl, frame);
    }
    swapchain->dcomp_layers_why = NULL;
    ret = TRUE;
    goto done;

compose:
    /* once per reason and swapchain, not every frame */
    if (why != swapchain->dcomp_layers_why)
        TRACE_(dcomplayers)("Swapchain %p composes the scene of window %p: %s.\n", swapchain, scene->target_hwnd, why);
    swapchain->dcomp_layers_why = why;
    if (swapchain->dcomp_layered)
    {
        TRACE_(dcomplayers)("Swapchain %p composes the scene of window %p again.\n", swapchain, scene->target_hwnd);
        for (i = 0; i < scene->layer_count; ++i)
            if ((frame = scene->layers[i].frame) && frame->layer) dcomp_layer_show(frame, context_gl, -1);
        if (own && own->layer) dcomp_layer_show(own, context_gl, -1);
        for (i = 0; i < swapchain->dcomp_shown_count; ++i)
            GL_EXTCALL(wglShowLayerBufferWINE(swapchain->dcomp_shown_layers[i], -1));
        swapchain->dcomp_shown_count = 0;
        if (dc) GL_EXTCALL(wglCommitLayersWINE(dc));
        swapchain->dcomp_layered = FALSE;
    }
    /* the frame was composed, and rotation hands the application back buffer 1 next: if the compositor still holds it
     * (a buffer shown earlier), the application gets another one (BINT-17) */
    if (own && own->layer && own->layer_count && !(flags & WINED3D_PRESENT_CLEAR_ONLY) && dc)
        dcomp_next_buffer_free(swapchain, context_gl, own);
done:
    if (dc) ReleaseDC(scene->target_hwnd, dc);
    return ret;
}

/* Another path presents now: the offscreen surface is the window's content again. */
static void dcomp_leave_gdi_present(struct wined3d_swapchain *swapchain)
{
    if (!swapchain->dcomp_gdi_flagged) return;
    RemovePropW(swapchain->win_handle, WINE_DCOMP_GDI_PRESENT_PROP);
    swapchain->dcomp_gdi_flagged = FALSE;
    EnterCriticalSection(&swapchain->dcomp_gdi_cs);
    free(swapchain->dcomp_gdi_bits);
    swapchain->dcomp_gdi_bits = NULL;
    LeaveCriticalSection(&swapchain->dcomp_gdi_cs);
}

static BOOL swapchain_dcomp_present_gdi(struct wined3d_swapchain *swapchain, struct wined3d_context *context)
{
    BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER) }};
    unsigned int pitch, slice_pitch, width, height;
    BOOL ret;
    HDC dc;

    /* before the first draw: its flush asks for a repaint at once */
    if (!swapchain->dcomp_gdi_flagged && SetPropW(swapchain->win_handle, WINE_DCOMP_GDI_PRESENT_PROP, (HANDLE)1))
        swapchain->dcomp_gdi_flagged = TRUE;
    if (!swapchain_composite_layers(swapchain, context)) return FALSE;
    width = swapchain->composite_texture->resource.width;
    height = swapchain->composite_texture->resource.height;
    wined3d_texture_get_pitch(swapchain->composite_texture, 0, &pitch, &slice_pitch);
    info.bmiHeader.biWidth = pitch / 4;
    info.bmiHeader.biHeight = -(int)height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    /* the kept copy is what a repaint from another thread draws (wined3d_swapchain_repaint_gdi) */
    EnterCriticalSection(&swapchain->dcomp_gdi_cs);
    if (swapchain->dcomp_gdi_width != width || swapchain->dcomp_gdi_height != height
            || swapchain->dcomp_gdi_pitch != pitch || !swapchain->dcomp_gdi_bits)
    {
        free(swapchain->dcomp_gdi_bits);
        swapchain->dcomp_gdi_bits = malloc((size_t)pitch * height);
        swapchain->dcomp_gdi_width = width;
        swapchain->dcomp_gdi_height = height;
        swapchain->dcomp_gdi_pitch = pitch;
    }
    if (swapchain->dcomp_gdi_bits)
        memcpy(swapchain->dcomp_gdi_bits, swapchain->composite_texture->resource.heap_memory, (size_t)pitch * height);
    if (!(dc = GetDCEx(swapchain->win_handle, 0, DCX_USESTYLE | DCX_WINE_COMPOSITION)))
    {
        LeaveCriticalSection(&swapchain->dcomp_gdi_cs);
        return FALSE;
    }
    ret = SetDIBitsToDevice(dc, 0, 0, width, height, 0, 0, 0, height,
            swapchain->composite_texture->resource.heap_memory, &info, DIB_RGB_COLORS) == height;
    ReleaseDC(swapchain->win_handle, dc);
    LeaveCriticalSection(&swapchain->dcomp_gdi_cs);
    return ret;
}

/* The last composition presented through GDI, drawn again at the window's origin, never stretched and never beyond
 * the kept copy: the window's own GDI painting (a class that paints its background) lands on the same window surface
 * and wins otherwise (BNPAD-31). No device, context or renderer is used, so any thread may call it; the swapchain's
 * lock keeps it apart from a present and from the cleanup, and the caller holds a reference of the swapchain.
 * FALSE when the window's content is not presented through GDI. */
BOOL CDECL wined3d_swapchain_repaint_gdi(struct wined3d_swapchain *swapchain)
{
    BITMAPINFO info = {{ sizeof(BITMAPINFOHEADER) }};
    BOOL ret = FALSE;
    HDC dc;

    if (!swapchain->dcomp_gdi_cs_init) return FALSE;
    EnterCriticalSection(&swapchain->dcomp_gdi_cs);
    if (swapchain->dcomp_gdi_flagged && swapchain->dcomp_gdi_bits)
    {
        info.bmiHeader.biWidth = swapchain->dcomp_gdi_pitch / 4;
        info.bmiHeader.biHeight = -(int)swapchain->dcomp_gdi_height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        if ((dc = GetDCEx(swapchain->win_handle, 0, DCX_USESTYLE | DCX_WINE_COMPOSITION)))
        {
            SetDIBitsToDevice(dc, 0, 0, swapchain->dcomp_gdi_width, swapchain->dcomp_gdi_height, 0, 0, 0,
                    swapchain->dcomp_gdi_height, swapchain->dcomp_gdi_bits, &info, DIB_RGB_COLORS);
            ReleaseDC(swapchain->win_handle, dc);
        }
        ret = TRUE;
    }
    LeaveCriticalSection(&swapchain->dcomp_gdi_cs);
    return ret;
}

/* The picture shows what the application painted into the window, or its parent, under the scene: it is out of date when
 * that changes. Any thread may ask. */
BOOL CDECL wined3d_swapchain_composed_over_window(const struct wined3d_swapchain *swapchain)
{
    return ReadNoFence(&swapchain->dcomp_over_window);
}

/* On the CS, with the new frame kept: the window is composed once for a Present and the Commit after it, by the later one when
 * that waits already. Never twice in a row, or an application that is faster than the CS would show nothing. */
static BOOL dcomp_superseded(struct wined3d_swapchain *swapchain, unsigned int *swap_interval)
{
    if (!swapchain->dcomp_skipped && ReadNoFence(&swapchain->dcomp_redraws_queued) > 0)
    {
        swapchain->dcomp_skipped = TRUE;
        swapchain->dcomp_skipped_interval = *swap_interval;
        return TRUE;
    }
    if (swapchain->dcomp_skipped) *swap_interval = max(*swap_interval, swapchain->dcomp_skipped_interval);
    swapchain->dcomp_skipped = FALSE;
    return FALSE;
}

/* On Wayland the frame of a glass window is a surface of its own above the window's: what the window does to its own surface has to
 * be done to the frame. Glass that was switched off is opaque, and the window's region cuts the frame. */
static void dcomp_gl_fit_window(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl)
{
    HWND hwnd = swapchain->win_handle;
    HRGN region, outside;
    POINT origin = {0, 0};
    RECT client, window;
    RGNDATA *data;
    DWORD size;

    if (HandleToULong(GetPropW(hwnd, WINE_DCOMP_ARGB_PROP)) != 2 || GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    if (!GetClientRect(hwnd, &client)) return;
    if (!GetPropW(hwnd, WINE_DWM_ALPHA_PROP)) dcomp_gl_set_alpha(context_gl, &client, 1, client.bottom, TRUE);
    region = CreateRectRgn(0, 0, 0, 0);
    if (GetWindowRgn(hwnd, region) != ERROR && GetWindowRect(hwnd, &window) && ClientToScreen(hwnd, &origin))
    {
        OffsetRgn(region, window.left - origin.x, window.top - origin.y);
        outside = CreateRectRgnIndirect(&client);
        if (CombineRgn(outside, outside, region, RGN_DIFF) > NULLREGION && (size = GetRegionData(outside, 0, NULL))
                && (data = malloc(size)))
        {
            if (GetRegionData(outside, size, data))
                dcomp_gl_set_alpha(context_gl, (const RECT *)data->Buffer, data->rdh.nCount, client.bottom, FALSE);
            free(data);
        }
        DeleteObject(outside);
    }
    DeleteObject(region);
}

static void swapchain_gl_show_scene(struct wined3d_swapchain *swapchain, struct wined3d_context_gl *context_gl,
        unsigned int swap_interval)
{
    dcomp_gl_fit_window(swapchain, context_gl);
    swapchain_gl_set_swap_interval(swapchain, context_gl, swap_interval);
    context_gl->gl_info->gl_ops.wgl.p_wglSwapBuffers(context_gl->dc);
    swapchain->dcomp_drawable_used = TRUE;
}

/* A present with the swap effect COPY that changes a part of the window. After a swap the drawable's other parts are undefined, and
 * what GDI draws lies behind the drawable's picture. So the front buffer's texture keeps what the window shows, from the first such
 * present on: it gets the part, and the drawable gets all of it. The first time it is filled from the back buffer, which a COPY
 * leaves alone. FALSE: not possible, nothing was done. ponytail: GL only, the Vulkan side still uses GDI. */
static bool swapchain_gl_blit_partial(struct wined3d_swapchain *swapchain, struct wined3d_context *context,
        const RECT *src_rect, const RECT *dst_rect)
{
    struct wined3d_texture *back = swapchain->back_buffers[0], *front = swapchain->front_buffer;
    struct wined3d_blitter *blitter = swapchain->device->blitter;
    RECT all = {0, 0, front->resource.width, front->resource.height}, client;
    bool scaled;

    GetClientRect(swapchain->win_handle, &client);
    if (back->resource.multisample_type || !EqualRect(&client, &all) || back->resource.width != front->resource.width
            || back->resource.height != front->resource.height
            || !wined3d_texture_prepare_location(front, 0, context, WINED3D_LOCATION_TEXTURE_RGB))
    {
        swapchain->front_kept = false;
        return false;
    }

    wined3d_texture_load_location(back, 0, context, WINED3D_LOCATION_TEXTURE_RGB);
    if (!swapchain->front_kept)
        blitter->ops->blitter_blit(blitter, WINED3D_BLIT_OP_COLOR_BLIT, context, back, 0, WINED3D_LOCATION_TEXTURE_RGB,
                &all, front, 0, WINED3D_LOCATION_TEXTURE_RGB, &all, NULL, WINED3D_TEXF_NONE, NULL);
    swapchain->front_kept = true;
    /* a present leaves only the drawable marked as valid; a blit to a part loads the rest first */
    wined3d_texture_validate_location(front, 0, WINED3D_LOCATION_TEXTURE_RGB);

    scaled = src_rect->right - src_rect->left != dst_rect->right - dst_rect->left
            || src_rect->bottom - src_rect->top != dst_rect->bottom - dst_rect->top;
    blitter->ops->blitter_blit(blitter, WINED3D_BLIT_OP_COLOR_BLIT, context, back, 0, WINED3D_LOCATION_TEXTURE_RGB,
            src_rect, front, 0, WINED3D_LOCATION_TEXTURE_RGB, dst_rect, NULL,
            scaled ? WINED3D_TEXF_LINEAR : WINED3D_TEXF_NONE, NULL);
    /* the back buffer's drawable: the front buffer's is GL_FRONT */
    wined3d_texture_validate_location(back, 0, WINED3D_LOCATION_DRAWABLE);
    blitter->ops->blitter_blit(blitter, WINED3D_BLIT_OP_COLOR_BLIT, context, front, 0, WINED3D_LOCATION_TEXTURE_RGB,
            &all, back, 0, WINED3D_LOCATION_DRAWABLE, &all, NULL, WINED3D_TEXF_NONE, NULL);
    wined3d_texture_invalidate_location(back, 0, WINED3D_LOCATION_DRAWABLE);
    return true;
}

static void swapchain_gl_present(struct wined3d_swapchain *swapchain,
        const RECT *src_rect, const RECT *dst_rect, unsigned int swap_interval, uint32_t flags)
{
    struct wined3d_texture *back_buffer = swapchain->back_buffers[0];
    const struct wined3d_pixel_format *pixel_format;
    const struct wined3d_gl_info *gl_info;
    struct wined3d_context_gl *context_gl;
    struct wined3d_context *context;
    bool partial;

    context = context_acquire(swapchain->device, swapchain->front_buffer, 0);
    context_gl = wined3d_context_gl(context);
    if (!context_gl->valid)
    {
        context_release(context);
        WARN("Invalid context, skipping present.\n");
        return;
    }

    TRACE("Presenting DC %p.\n", context_gl->dc);

    if (flags & WINED3D_PRESENT_CAPTURE_ONLY)
    {
        if (!swapchain_capture_frame(swapchain, context, TRUE)) ERR("Failed to retain unbound composition frame.\n");
        goto frame_done;
    }

    pixel_format = &wined3d_adapter_gl(swapchain->device->adapter)->pixel_formats[context_gl->pixel_format - 1];
    if (swapchain->has_target_scene)
    {
        RECT client;
        if (swapchain_gl_present_layers(swapchain, context_gl, swap_interval, flags))
        {
            InterlockedExchange(&swapchain->dcomp_over_window, FALSE);
            /* removes a window region left by a composed scene; a layered scene computes none */
            dcomp_update_shape(swapchain, context, context_gl);
            goto frame_done;
        }
        /* CPU reference composition, followed by Wine's normal drawable blit.
         * The drawable belongs to the real swapchain, NOT the scratch texture. */
        if (!(flags & WINED3D_PRESENT_CLEAR_ONLY)) swapchain_capture_frame(swapchain, context, FALSE);
        if (dcomp_superseded(swapchain, &swap_interval)) goto frame_done;
        /* also at a Commit, which redraws the retained frames */
        dcomp_update_shape(swapchain, context, context_gl);
        if (dcomp_alpha_window(swapchain))
        {
            if (!swapchain_dcomp_present_gdi(swapchain, context)) ERR("Failed to present transparent composition.\n");
            goto frame_done;
        }
        dcomp_leave_gdi_present(swapchain);
        if (swapchain_gl_composite_opaque(swapchain, context_gl) || swapchain_gl_composite_scene(swapchain, context_gl))
        {
            swapchain_gl_show_scene(swapchain, context_gl, swap_interval);
            goto frame_done;
        }
        GetClientRect(swapchain->win_handle, &client);
        if (!swapchain_composite_layers(swapchain, context)) goto frame_done;
        if (swapchain->composite_texture)
        {
            gl_info = context_gl->gl_info;
            wined3d_texture_load_location(swapchain->composite_texture, 0, context, WINED3D_LOCATION_TEXTURE_RGB);
            wined3d_context_gl_apply_fbo_state_explicit(context_gl, GL_FRAMEBUFFER,
                    NULL, 0, NULL, 0, WINED3D_LOCATION_DRAWABLE);
            gl_info->gl_ops.gl.p_glDisable(GL_SCISSOR_TEST);
            gl_info->gl_ops.gl.p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            context_invalidate_state(context, STATE_RASTERIZER);
            context_invalidate_state(context, STATE_BLEND);
            context_invalidate_state(context, STATE_FRAMEBUFFER);
            wined3d_texture_validate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
            swapchain->device->blitter->ops->blitter_blit(swapchain->device->blitter,
                    WINED3D_BLIT_OP_COLOR_BLIT, context,
                    swapchain->composite_texture, 0, WINED3D_LOCATION_TEXTURE_RGB, &client,
                    back_buffer, 0, WINED3D_LOCATION_DRAWABLE, &client,
                    NULL, WINED3D_TEXF_NONE, NULL);
            wined3d_texture_invalidate_location(back_buffer, 0, WINED3D_LOCATION_DRAWABLE);
            swapchain_gl_show_scene(swapchain, context_gl, swap_interval);
        }
        goto frame_done;
    }
    partial = pixel_format->swap_method != WGL_SWAP_COPY_ARB && swapchain_present_is_partial_copy(swapchain, dst_rect);
    if (context_gl->dc != wined3d_device_gl(swapchain->device)->backup_dc && (partial || swapchain->front_kept)
            && !(flags & (WINED3D_PRESENT_CLEAR | WINED3D_PRESENT_CLEAR_ONLY))
            && swapchain_gl_blit_partial(swapchain, context, src_rect, dst_rect))
    {
        swapchain_gl_set_swap_interval(swapchain, context_gl, swap_interval);
        context_gl->gl_info->gl_ops.wgl.p_wglSwapBuffers(context_gl->dc);
    }
    else if (context_gl->dc == wined3d_device_gl(swapchain->device)->backup_dc || partial)
    {
        if (flags & WINED3D_PRESENT_CLEAR)
        {
            RECT rc;
            GetClientRect(swapchain->win_handle, &rc);
            PatBlt(swapchain->dc, 0, 0, rc.right, rc.bottom, BLACKNESS);
        }
        if (!(flags & WINED3D_PRESENT_CLEAR_ONLY))
            swapchain_blit_gdi(swapchain, context, src_rect, dst_rect);

    }
    else
    {
        gl_info = context_gl->gl_info;

        swapchain_gl_set_swap_interval(swapchain, context_gl, swap_interval);

        wined3d_texture_load_location(back_buffer, 0, context, back_buffer->resource.draw_binding);

        if (flags & WINED3D_PRESENT_CLEAR)
        {
            wined3d_context_gl_apply_fbo_state_explicit(context_gl, GL_FRAMEBUFFER,
                    NULL, 0, NULL, 0, WINED3D_LOCATION_DRAWABLE);
            gl_info->gl_ops.gl.p_glDisable(GL_SCISSOR_TEST);
            gl_info->gl_ops.gl.p_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            context_invalidate_state(context, STATE_RASTERIZER);
            context_invalidate_state(context, STATE_BLEND);
            context_invalidate_state(context, STATE_FRAMEBUFFER);
            gl_info->gl_ops.gl.p_glClearColor(0, 0, 0, 0);
            gl_info->gl_ops.gl.p_glClear(GL_COLOR_BUFFER_BIT);
        }
        if (!(flags & WINED3D_PRESENT_CLEAR_ONLY))
            swapchain_blit(swapchain, context, src_rect, dst_rect);

        if (swapchain->device->context_count > 1)
        {
            WARN_(d3d_perf)("Multiple contexts, calling glFinish() to enforce ordering.\n");
            gl_info->gl_ops.gl.p_glFinish();
        }

        /* call wglSwapBuffers through the gl table to avoid confusing the Steam overlay */
        gl_info->gl_ops.wgl.p_wglSwapBuffers(context_gl->dc);

    }

frame_done:
    if (context->d3d_info->fences)
        wined3d_context_gl_submit_command_fence(context_gl);

    if (!(flags & WINED3D_PRESENT_CLEAR_ONLY))
    {
        struct wined3d_dcomp_frame *own = dcomp_cs_frame(swapchain);

        wined3d_swapchain_gl_rotate(swapchain, context);
        if (own) own->presented = TRUE;
        dcomp_spare_restore(swapchain, wined3d_context_gl(context));
    }

    TRACE("SwapBuffers called, Starting new frame\n");

    if (!(flags & WINED3D_PRESENT_CAPTURE_ONLY))
    {
        wined3d_texture_validate_location(swapchain->front_buffer, 0, WINED3D_LOCATION_DRAWABLE);
        wined3d_texture_invalidate_location(swapchain->front_buffer, 0, ~WINED3D_LOCATION_DRAWABLE);
    }

    context_release(context);
}

static void swapchain_frontbuffer_updated(struct wined3d_swapchain *swapchain)
{
    struct wined3d_texture *front_buffer = swapchain->front_buffer;
    struct wined3d_context *context;

    context = context_acquire(swapchain->device, front_buffer, 0);
    wined3d_texture_load_location(front_buffer, 0, context, front_buffer->resource.draw_binding);
    context_release(context);
    SetRectEmpty(&swapchain->front_buffer_update);
}

static const struct wined3d_swapchain_ops swapchain_gl_ops =
{
    swapchain_gl_present,
    swapchain_frontbuffer_updated,
};

static bool wined3d_swapchain_vk_present_mode_supported(struct wined3d_swapchain_vk *swapchain_vk,
        VkPresentModeKHR vk_present_mode)
{
    struct wined3d_device_vk *device_vk = wined3d_device_vk(swapchain_vk->s.device);
    const struct wined3d_vk_info *vk_info;
    struct wined3d_adapter_vk *adapter_vk;
    VkPhysicalDevice vk_physical_device;
    VkPresentModeKHR *vk_modes;
    bool supported = false;
    uint32_t count, i;
    VkResult vr;

    adapter_vk = wined3d_adapter_vk(device_vk->d.adapter);
    vk_physical_device = adapter_vk->physical_device;
    vk_info = &adapter_vk->vk_info;

    if ((vr = VK_CALL(vkGetPhysicalDeviceSurfacePresentModesKHR(vk_physical_device,
            swapchain_vk->vk_surface, &count, NULL))) < 0)
    {
        ERR("Failed to get supported present mode count, vr %s.\n", wined3d_debug_vkresult(vr));
        return false;
    }

    if (!(vk_modes = calloc(count, sizeof(*vk_modes))))
        return false;

    if ((vr = VK_CALL(vkGetPhysicalDeviceSurfacePresentModesKHR(vk_physical_device,
            swapchain_vk->vk_surface, &count, vk_modes))) < 0)
    {
        ERR("Failed to get supported present modes, vr %s.\n", wined3d_debug_vkresult(vr));
        goto done;
    }

    for (i = 0; i < count; ++i)
    {
        if (vk_modes[i] == vk_present_mode)
        {
            supported = true;
            goto done;
        }
    }

done:
    free(vk_modes);
    return supported;
}

static VkFormat get_swapchain_fallback_format(VkFormat vk_format)
{
    switch (vk_format)
    {
        case VK_FORMAT_R8G8B8A8_SRGB:
            return VK_FORMAT_B8G8R8A8_SRGB;
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return VK_FORMAT_B8G8R8A8_UNORM;
        default:
            WARN("Unhandled format %#x.\n", vk_format);
            return VK_FORMAT_UNDEFINED;
    }
}

static VkFormat wined3d_swapchain_vk_select_vk_format(struct wined3d_swapchain_vk *swapchain_vk,
        VkSurfaceKHR vk_surface)
{
    struct wined3d_device_vk *device_vk = wined3d_device_vk(swapchain_vk->s.device);
    const struct wined3d_swapchain_desc *desc = &swapchain_vk->s.state.desc;
    const struct wined3d_vk_info *vk_info;
    struct wined3d_adapter_vk *adapter_vk;
    const struct wined3d_format *format;
    VkPhysicalDevice vk_physical_device;
    VkSurfaceFormatKHR *vk_formats;
    uint32_t format_count, i;
    VkFormat vk_format;
    VkResult vr;

    adapter_vk = wined3d_adapter_vk(device_vk->d.adapter);
    vk_physical_device = adapter_vk->physical_device;
    vk_info = &adapter_vk->vk_info;

    if ((format = wined3d_get_format(&adapter_vk->a, desc->backbuffer_format, WINED3D_BIND_RENDER_TARGET)))
        vk_format = wined3d_format_vk(format)->vk_format;
    else
        vk_format = VK_FORMAT_B8G8R8A8_UNORM;

    vr = VK_CALL(vkGetPhysicalDeviceSurfaceFormatsKHR(vk_physical_device, vk_surface, &format_count, NULL));
    if (vr < 0 || !format_count)
    {
        WARN("Failed to get supported surface format count, vr %s.\n", wined3d_debug_vkresult(vr));
        return VK_FORMAT_UNDEFINED;
    }

    if (!(vk_formats = calloc(format_count, sizeof(*vk_formats))))
        return VK_FORMAT_UNDEFINED;

    if ((vr = VK_CALL(vkGetPhysicalDeviceSurfaceFormatsKHR(vk_physical_device,
            vk_surface, &format_count, vk_formats))) < 0)
    {
        WARN("Failed to get supported surface formats, vr %s.\n", wined3d_debug_vkresult(vr));
        free(vk_formats);
        return VK_FORMAT_UNDEFINED;
    }

    for (i = 0; i < format_count; ++i)
    {
        if (vk_formats[i].format == vk_format && vk_formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            break;
    }
    if (i == format_count)
    {
        /* Try to create a swapchain with format conversion. */
        vk_format = get_swapchain_fallback_format(vk_format);
        WARN("Failed to find Vulkan swapchain format for %s.\n", debug_d3dformat(desc->backbuffer_format));
        for (i = 0; i < format_count; ++i)
        {
            if (vk_formats[i].format == vk_format && vk_formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                break;
        }
    }
    free(vk_formats);
    if (i == format_count)
    {
        FIXME("Failed to find Vulkan swapchain format for %s.\n", debug_d3dformat(desc->backbuffer_format));
        return VK_FORMAT_UNDEFINED;
    }

    TRACE("Using Vulkan swapchain format %#x.\n", vk_format);

    return vk_format;
}

static bool wined3d_swapchain_vk_create_vulkan_swapchain_images(struct wined3d_swapchain_vk *swapchain_vk,
        VkSwapchainKHR vk_swapchain)
{
    struct wined3d_device_vk *device_vk = wined3d_device_vk(swapchain_vk->s.device);
    const struct wined3d_vk_info *vk_info;
    VkSemaphoreCreateInfo semaphore_info;
    uint32_t image_count, i;
    VkResult vr;

    vk_info = &wined3d_adapter_vk(device_vk->d.adapter)->vk_info;

    if ((vr = VK_CALL(vkGetSwapchainImagesKHR(device_vk->vk_device, vk_swapchain, &image_count, NULL))) < 0)
    {
        ERR("Failed to get image count, vr %s\n", wined3d_debug_vkresult(vr));
        return false;
    }

    if (!(swapchain_vk->vk_images = calloc(image_count, sizeof(*swapchain_vk->vk_images))))
    {
        ERR("Failed to allocate images array.\n");
        return false;
    }

    if ((vr = VK_CALL(vkGetSwapchainImagesKHR(device_vk->vk_device,
            vk_swapchain, &image_count, swapchain_vk->vk_images))) < 0)
    {
        ERR("Failed to get swapchain images, vr %s.\n", wined3d_debug_vkresult(vr));
        free(swapchain_vk->vk_images);
        return false;
    }

    if (!(swapchain_vk->vk_semaphores = calloc(image_count, sizeof(*swapchain_vk->vk_semaphores))))
    {
        ERR("Failed to allocate semaphores array.\n");
        free(swapchain_vk->vk_images);
        return false;
    }

    semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    semaphore_info.pNext = NULL;
    semaphore_info.flags = 0;
    for (i = 0; i < image_count; ++i)
    {
        if ((vr = VK_CALL(vkCreateSemaphore(device_vk->vk_device,
                &semaphore_info, NULL, &swapchain_vk->vk_semaphores[i].available))) < 0)
        {
            ERR("Failed to create semaphore, vr %s.\n", wined3d_debug_vkresult(vr));
            goto fail;
        }

        if ((vr = VK_CALL(vkCreateSemaphore(device_vk->vk_device,
                &semaphore_info, NULL, &swapchain_vk->vk_semaphores[i].presentable))) < 0)
        {
            ERR("Failed to create semaphore, vr %s.\n", wined3d_debug_vkresult(vr));
            goto fail;
        }
    }
    swapchain_vk->image_count = image_count;

    return true;

fail:
    for (i = 0; i < image_count; ++i)
    {
        if (swapchain_vk->vk_semaphores[i].available)
            VK_CALL(vkDestroySemaphore(device_vk->vk_device, swapchain_vk->vk_semaphores[i].available, NULL));
        if (swapchain_vk->vk_semaphores[i].presentable)
            VK_CALL(vkDestroySemaphore(device_vk->vk_device, swapchain_vk->vk_semaphores[i].presentable, NULL));
    }
    free(swapchain_vk->vk_semaphores);
    free(swapchain_vk->vk_images);
    swapchain_vk->vk_semaphores = NULL;
    swapchain_vk->vk_images = NULL;
    return false;
}

static HRESULT wined3d_swapchain_vk_create_vulkan_swapchain(struct wined3d_swapchain_vk *swapchain_vk)
{
    struct wined3d_device_vk *device_vk = wined3d_device_vk(swapchain_vk->s.device);
    const struct wined3d_swapchain_desc *desc = &swapchain_vk->s.state.desc;
    VkSwapchainCreateInfoKHR vk_swapchain_desc;
    VkWin32SurfaceCreateInfoKHR surface_desc;
    unsigned int width, height, image_count;
    const struct wined3d_vk_info *vk_info;
    VkSurfaceCapabilitiesKHR surface_caps;
    struct wined3d_adapter_vk *adapter_vk;
    VkCompositeAlphaFlagBitsKHR composite_alpha;
    VkPresentModeKHR vk_present_mode;
    VkSwapchainKHR vk_swapchain;
    VkImageUsageFlags usage;
    VkSurfaceKHR vk_surface;
    VkBool32 supported;
    VkFormat vk_format;
    RECT client_rect;
    VkResult vr;

    adapter_vk = wined3d_adapter_vk(device_vk->d.adapter);
    vk_info = &adapter_vk->vk_info;

    surface_desc.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
    surface_desc.pNext = NULL;
    surface_desc.flags = 0;
    surface_desc.hinstance = (HINSTANCE)GetWindowLongPtrW(swapchain_vk->s.win_handle, GWLP_HINSTANCE);
    surface_desc.hwnd = swapchain_vk->s.win_handle;
    if ((vr = VK_CALL(vkCreateWin32SurfaceKHR(vk_info->instance, &surface_desc, NULL, &vk_surface))) < 0)
    {
        ERR("Failed to create Vulkan surface, vr %s.\n", wined3d_debug_vkresult(vr));
        return E_FAIL;
    }
    swapchain_vk->vk_surface = vk_surface;

    if ((vr = VK_CALL(vkGetPhysicalDeviceSurfaceSupportKHR(adapter_vk->physical_device,
            device_vk->graphics_queue.vk_queue_family_index, vk_surface, &supported))) < 0 || !supported)
    {
        ERR("Queue family does not support presentation on this surface, vr %s.\n", wined3d_debug_vkresult(vr));
        goto fail;
    }

    if ((vk_format = wined3d_swapchain_vk_select_vk_format(swapchain_vk, vk_surface)) == VK_FORMAT_UNDEFINED)
    {
        ERR("Failed to select swapchain format.\n");
        goto fail;
    }

    if ((vr = VK_CALL(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(adapter_vk->physical_device,
            swapchain_vk->vk_surface, &surface_caps))) < 0)
    {
        ERR("Failed to get surface capabilities, vr %s.\n", wined3d_debug_vkresult(vr));
        goto fail;
    }

    image_count = desc->backbuffer_count;
    if (image_count < surface_caps.minImageCount)
        image_count = surface_caps.minImageCount;
    else if (surface_caps.maxImageCount && image_count > surface_caps.maxImageCount)
        image_count = surface_caps.maxImageCount;

    if (image_count != desc->backbuffer_count)
        WARN("Image count %u is not supported (%u-%u).\n", desc->backbuffer_count,
                surface_caps.minImageCount, surface_caps.maxImageCount);

    GetClientRect(swapchain_vk->s.win_handle, &client_rect);

    width = client_rect.right - client_rect.left;
    if (width < surface_caps.minImageExtent.width)
        width = surface_caps.minImageExtent.width;
    else if (width > surface_caps.maxImageExtent.width)
        width = surface_caps.maxImageExtent.width;

    height = client_rect.bottom - client_rect.top;
    if (height < surface_caps.minImageExtent.height)
        height = surface_caps.minImageExtent.height;
    else if (height > surface_caps.maxImageExtent.height)
        height = surface_caps.maxImageExtent.height;

    if (width != client_rect.right - client_rect.left || height != client_rect.bottom - client_rect.top)
        WARN("Swapchain dimensions %lux%lu are not supported (%u-%u x %u-%u).\n",
                client_rect.right - client_rect.left, client_rect.bottom - client_rect.top,
                surface_caps.minImageExtent.width, surface_caps.maxImageExtent.width,
                surface_caps.minImageExtent.height, surface_caps.maxImageExtent.height);

    usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    usage |= surface_caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    usage |= surface_caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!(usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        WARN("Transfer not supported for swapchain images.\n");

    /* A DirectComposition target that keeps its alpha (dcomp_argb_target) hands the premultiplied frame of the CPU
     * composition on to the compositor. Its 32-bit window offers no opaque mode (Mesa), so the window decides then. */
    if (dcomp_argb_target(swapchain_vk->s.win_handle)
            && (surface_caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR))
        composite_alpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    else if (surface_caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
        composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    else if (surface_caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
        composite_alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    else
    {
        FIXME("Unsupported alpha mode, %#x.\n", surface_caps.supportedCompositeAlpha);
        goto fail;
    }
    TRACE("Composite alpha %#x of %#x.\n", composite_alpha, surface_caps.supportedCompositeAlpha);

    vk_present_mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!swapchain_vk->s.swap_interval)
    {
        if (wined3d_swapchain_vk_present_mode_supported(swapchain_vk, VK_PRESENT_MODE_IMMEDIATE_KHR))
            vk_present_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        else
            FIXME("Unsupported swap interval %u.\n", swapchain_vk->s.swap_interval);
    }

    vk_swapchain_desc.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    vk_swapchain_desc.pNext = NULL;
    vk_swapchain_desc.flags = 0;
    vk_swapchain_desc.surface = vk_surface;
    vk_swapchain_desc.minImageCount = image_count;
    vk_swapchain_desc.imageFormat = vk_format;
    vk_swapchain_desc.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    vk_swapchain_desc.imageExtent.width = width;
    vk_swapchain_desc.imageExtent.height = height;
    vk_swapchain_desc.imageArrayLayers = 1;
    vk_swapchain_desc.imageUsage = usage;
    vk_swapchain_desc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vk_swapchain_desc.queueFamilyIndexCount = 0;
    vk_swapchain_desc.pQueueFamilyIndices = NULL;
    vk_swapchain_desc.preTransform = surface_caps.currentTransform;
    vk_swapchain_desc.compositeAlpha = composite_alpha;
    vk_swapchain_desc.presentMode = vk_present_mode;
    vk_swapchain_desc.clipped = VK_TRUE;
    vk_swapchain_desc.oldSwapchain = VK_NULL_HANDLE;
    if ((vr = VK_CALL(vkCreateSwapchainKHR(device_vk->vk_device, &vk_swapchain_desc, NULL, &vk_swapchain))) < 0)
    {
        ERR("Failed to create Vulkan swapchain, vr %s.\n", wined3d_debug_vkresult(vr));
        goto fail;
    }

    if (!wined3d_swapchain_vk_create_vulkan_swapchain_images(swapchain_vk, vk_swapchain))
    {
        VK_CALL(vkDestroySwapchainKHR(device_vk->vk_device, vk_swapchain, NULL));
        goto fail;
    }

    swapchain_vk->vk_swapchain = vk_swapchain;

    swapchain_vk->width = width;
    swapchain_vk->height = height;

    return WINED3D_OK;

fail:
    VK_CALL(vkDestroySurfaceKHR(vk_info->instance, vk_surface, NULL));
    swapchain_vk->vk_surface = 0;
    return E_FAIL;
}

static HRESULT wined3d_swapchain_vk_recreate(struct wined3d_swapchain_vk *swapchain_vk)
{
    TRACE("swapchain_vk %p.\n", swapchain_vk);

    wined3d_swapchain_vk_destroy_vulkan_swapchain(swapchain_vk);

    return wined3d_swapchain_vk_create_vulkan_swapchain(swapchain_vk);
}

static void wined3d_swapchain_vk_set_swap_interval(struct wined3d_swapchain_vk *swapchain_vk,
        unsigned int swap_interval)
{
    if (swap_interval > 1)
    {
        if (swap_interval <= 4)
            FIXME("Unsupported swap interval %u.\n", swap_interval);
        swap_interval = 1;
    }

    if (swapchain_vk->s.swap_interval == swap_interval)
        return;

    swapchain_vk->s.swap_interval = swap_interval;
    wined3d_swapchain_vk_recreate(swapchain_vk);
}

static VkResult wined3d_swapchain_vk_blit(struct wined3d_swapchain_vk *swapchain_vk,
        struct wined3d_context_vk *context_vk, const RECT *src_rect, const RECT *dst_rect,
        unsigned int swap_interval, uint32_t flags)
{
    struct wined3d_texture_vk *back_buffer_vk = wined3d_texture_vk(swapchain_vk->s.has_target_scene
            ? swapchain_vk->s.composite_texture : swapchain_vk->s.back_buffers[0]);
    struct wined3d_device_vk *device_vk = wined3d_device_vk(swapchain_vk->s.device);
    const struct wined3d_swapchain_desc *desc = &swapchain_vk->s.state.desc;
    const struct wined3d_vk_info *vk_info = context_vk->vk_info;
    VkCommandBuffer vk_command_buffer;
    VkImageSubresourceRange vk_range;
    VkPresentInfoKHR present_desc;
    unsigned int present_idx;
    VkImageLayout vk_layout;
    uint32_t image_idx;
    RECT dst_rect_tmp;
    VkImageBlit blit;
    VkFilter filter;
    VkResult vr;
    static const VkClearColorValue clear_color = {{0}};

    static const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

    TRACE("swapchain_vk %p, context_vk %p, src_rect %s, dst_rect %s, swap_interval %u.\n",
            swapchain_vk, context_vk, wine_dbgstr_rect(src_rect), wine_dbgstr_rect(dst_rect), swap_interval);

    wined3d_swapchain_vk_set_swap_interval(swapchain_vk, swap_interval);
    if (!swapchain_vk->vk_swapchain)
        return VK_ERROR_SURFACE_LOST_KHR;

    present_idx = swapchain_vk->current++ % swapchain_vk->image_count;
    wined3d_context_vk_wait_command_buffer(context_vk, swapchain_vk->vk_semaphores[present_idx].command_buffer_id);
    if ((vr = VK_CALL(vkAcquireNextImageKHR(device_vk->vk_device, swapchain_vk->vk_swapchain, UINT64_MAX,
            swapchain_vk->vk_semaphores[present_idx].available, VK_NULL_HANDLE, &image_idx))) < 0)
    {
        WARN("Failed to acquire image, vr %s.\n", wined3d_debug_vkresult(vr));
        return vr;
    }

    if (dst_rect->right > swapchain_vk->width || dst_rect->bottom > swapchain_vk->height)
    {
        dst_rect_tmp = *dst_rect;
        if (dst_rect->right > swapchain_vk->width)
            dst_rect_tmp.right = swapchain_vk->width;
        if (dst_rect->bottom > swapchain_vk->height)
            dst_rect_tmp.bottom = swapchain_vk->height;
        dst_rect = &dst_rect_tmp;
    }
    filter = src_rect->right - src_rect->left != dst_rect->right - dst_rect->left
            || src_rect->bottom - src_rect->top != dst_rect->bottom - dst_rect->top
            ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    vk_command_buffer = wined3d_context_vk_get_command_buffer(context_vk);

    wined3d_context_vk_end_current_render_pass(context_vk);

    vk_range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vk_range.baseMipLevel = 0;
    vk_range.levelCount = 1;
    vk_range.baseArrayLayer = 0;
    vk_range.layerCount = 1;

    wined3d_context_vk_image_barrier(context_vk, vk_command_buffer,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            vk_access_mask_from_bind_flags(back_buffer_vk->t.resource.bind_flags),
            VK_ACCESS_TRANSFER_READ_BIT,
            back_buffer_vk->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            back_buffer_vk->image.vk_image, &vk_range);

    wined3d_context_vk_image_barrier(context_vk, vk_command_buffer,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            swapchain_vk->vk_images[image_idx], &vk_range);

    if (flags & WINED3D_PRESENT_CLEAR)
    {
        VK_CALL(vkCmdClearColorImage(vk_command_buffer, swapchain_vk->vk_images[image_idx],
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear_color, 1, &vk_range));
        wined3d_context_vk_image_barrier(context_vk, vk_command_buffer,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                swapchain_vk->vk_images[image_idx], &vk_range);
    }
    blit.srcSubresource.aspectMask = vk_range.aspectMask;
    blit.srcSubresource.mipLevel = vk_range.baseMipLevel;
    blit.srcSubresource.baseArrayLayer = vk_range.baseArrayLayer;
    blit.srcSubresource.layerCount = vk_range.layerCount;
    blit.srcOffsets[0].x = src_rect->left;
    blit.srcOffsets[0].y = src_rect->top;
    blit.srcOffsets[0].z = 0;
    blit.srcOffsets[1].x = src_rect->right;
    blit.srcOffsets[1].y = src_rect->bottom;
    blit.srcOffsets[1].z = 1;
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[0].x = dst_rect->left;
    blit.dstOffsets[0].y = dst_rect->top;
    blit.dstOffsets[0].z = 0;
    blit.dstOffsets[1].x = dst_rect->right;
    blit.dstOffsets[1].y = dst_rect->bottom;
    blit.dstOffsets[1].z = 1;
    if (!(flags & WINED3D_PRESENT_CLEAR_ONLY))
        VK_CALL(vkCmdBlitImage(vk_command_buffer,
            back_buffer_vk->image.vk_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            swapchain_vk->vk_images[image_idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &blit, filter));


    wined3d_context_vk_reference_texture(context_vk, back_buffer_vk);
    wined3d_context_vk_image_barrier(context_vk, vk_command_buffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT, 0,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            swapchain_vk->vk_images[image_idx], &vk_range);

    if (desc->swap_effect == WINED3D_SWAP_EFFECT_DISCARD || desc->swap_effect == WINED3D_SWAP_EFFECT_FLIP_DISCARD)
        vk_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    else
        vk_layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    wined3d_context_vk_image_barrier(context_vk, vk_command_buffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_ACCESS_TRANSFER_READ_BIT,
            vk_access_mask_from_bind_flags(back_buffer_vk->t.resource.bind_flags),
            vk_layout, back_buffer_vk->layout,
            back_buffer_vk->image.vk_image, &vk_range);
    back_buffer_vk->bind_mask = 0;

    swapchain_vk->vk_semaphores[present_idx].command_buffer_id = context_vk->current_command_buffer.id;
    wined3d_context_vk_submit_command_buffer(context_vk,
            1, &swapchain_vk->vk_semaphores[present_idx].available, &wait_stage,
            1, &swapchain_vk->vk_semaphores[present_idx].presentable);

    present_desc.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present_desc.pNext = NULL;
    present_desc.waitSemaphoreCount = 1;
    present_desc.pWaitSemaphores = &swapchain_vk->vk_semaphores[present_idx].presentable;
    present_desc.swapchainCount = 1;
    present_desc.pSwapchains = &swapchain_vk->vk_swapchain;
    present_desc.pImageIndices = &image_idx;
    present_desc.pResults = NULL;
    if ((vr = VK_CALL(vkQueuePresentKHR(device_vk->graphics_queue.vk_queue, &present_desc))))
        WARN("Present returned vr %s.\n", wined3d_debug_vkresult(vr));
    return vr;
}

static void wined3d_swapchain_vk_rotate(struct wined3d_swapchain *swapchain, struct wined3d_context_vk *context_vk)
{
    struct wined3d_texture_sub_resource *sub_resource;
    struct wined3d_texture_vk *texture, *texture_prev;
    struct wined3d_image_vk image0;
    VkDescriptorImageInfo vk_info0;
    VkImageLayout vk_layout0;
    uint32_t bind_mask0;
    DWORD locations0;
    unsigned int i;

    static const DWORD supported_locations = WINED3D_LOCATION_TEXTURE_RGB | WINED3D_LOCATION_RB_MULTISAMPLE;

    if (swapchain->state.desc.backbuffer_count < 2)
        return;

    texture_prev = wined3d_texture_vk(swapchain->back_buffers[0]);

    /* Back buffer 0 is already in the draw binding. */
    image0 = texture_prev->image;
    vk_layout0 = texture_prev->layout;
    bind_mask0 = texture_prev->bind_mask;
    vk_info0 = texture_prev->default_image_info;
    locations0 = texture_prev->t.sub_resources[0].locations;

    for (i = 1; i < swapchain->state.desc.backbuffer_count; ++i)
    {
        texture = wined3d_texture_vk(swapchain->back_buffers[i]);
        sub_resource = &texture->t.sub_resources[0];

        if (!(sub_resource->locations & supported_locations))
            wined3d_texture_load_location(&texture->t, 0, &context_vk->c, texture->t.resource.draw_binding);

        texture_prev->image = texture->image;
        texture_prev->layout = texture->layout;
        texture_prev->bind_mask = texture->bind_mask;
        texture_prev->default_image_info = texture->default_image_info;

        wined3d_texture_validate_location(&texture_prev->t, 0, sub_resource->locations & supported_locations);
        wined3d_texture_invalidate_location(&texture_prev->t, 0, ~(sub_resource->locations & supported_locations));

        texture_prev = texture;
    }

    texture_prev->image = image0;
    texture_prev->layout = vk_layout0;
    texture_prev->bind_mask = bind_mask0;
    texture_prev->default_image_info = vk_info0;

    wined3d_texture_validate_location(&texture_prev->t, 0, locations0 & supported_locations);
    wined3d_texture_invalidate_location(&texture_prev->t, 0, ~(locations0 & supported_locations));

    device_invalidate_state(swapchain->device, STATE_FRAMEBUFFER);

    swapchain->current_buffer_index++;
    swapchain->current_buffer_index %= swapchain->state.desc.backbuffer_count;
}

static void swapchain_vk_present(struct wined3d_swapchain *swapchain, const RECT *src_rect,
        const RECT *dst_rect, unsigned int swap_interval, uint32_t flags)
{
    struct wined3d_swapchain_vk *swapchain_vk = wined3d_swapchain_vk(swapchain);
    struct wined3d_texture *back_buffer = swapchain->back_buffers[0];
    struct wined3d_context_vk *context_vk;
    VkResult vr;
    HRESULT hr;
    RECT client;
    BOOL retained_only = flags & WINED3D_PRESENT_CLEAR_ONLY;

    context_vk = wined3d_context_vk(context_acquire(swapchain->device, back_buffer, 0));

    if (flags & WINED3D_PRESENT_CAPTURE_ONLY)
    {
        if (!swapchain_capture_frame(swapchain, &context_vk->c, TRUE)) ERR("Failed to retain unbound composition frame.\n");
        goto frame_done;
    }

    if (swapchain->has_target_scene)
    {
        if (!(flags & WINED3D_PRESENT_CLEAR_ONLY)) swapchain_capture_frame(swapchain, &context_vk->c, FALSE);
        if (dcomp_superseded(swapchain, &swap_interval)) goto frame_done;
        /* as with GL: a glass window without a compositor is shaped from the frame's alpha */
        dcomp_update_shape(swapchain, &context_vk->c, NULL);
        if (!swapchain_vk->vk_swapchain)
        {
            /* no Vulkan surface for the window: drawn through GDI in the way that a repaint knows, or each flush of what
             * was drawn would ask for the next repaint. The kept copy does not follow what the application paints
             * under a translucent scene. */
            if (!swapchain_dcomp_present_gdi(swapchain, &context_vk->c)) ERR("Failed to present composition through GDI.\n");
            goto frame_done;
        }
        dcomp_leave_gdi_present(swapchain);
        GetClientRect(swapchain->win_handle, &client);
        if (!swapchain_composite_layers(swapchain, &context_vk->c)) goto frame_done;
        if (!swapchain->composite_texture) goto frame_done;
        if (swapchain_vk->width != (unsigned int)client.right || swapchain_vk->height != (unsigned int)client.bottom)
        {
            if (FAILED(hr = wined3d_swapchain_vk_recreate(swapchain_vk)))
            {
                ERR("Failed to resize retained target, hr %#lx.\n", hr);
                goto frame_done;
            }
        }
        wined3d_texture_load_location(swapchain->composite_texture, 0, &context_vk->c,
                swapchain->composite_texture->resource.draw_binding);
        src_rect = dst_rect = &client;
        flags &= ~WINED3D_PRESENT_CLEAR_ONLY;
    }

    if (!swapchain_vk->vk_swapchain || swapchain_present_is_partial_copy(swapchain, dst_rect))
    {
        if (flags & WINED3D_PRESENT_CLEAR)
        {
            RECT rc;
            GetClientRect(swapchain->win_handle, &rc);
            PatBlt(swapchain->dc, 0, 0, rc.right, rc.bottom, BLACKNESS);
        }
        if (!(flags & WINED3D_PRESENT_CLEAR_ONLY))
            swapchain_blit_gdi_texture(swapchain, &context_vk->c,
                    swapchain->has_target_scene ? swapchain->composite_texture : back_buffer, src_rect, dst_rect);
    }
    else
    {
        wined3d_texture_load_location(back_buffer, 0, &context_vk->c, back_buffer->resource.draw_binding);

        if ((vr = wined3d_swapchain_vk_blit(swapchain_vk, context_vk, src_rect, dst_rect, swap_interval, flags)))
        {
            if (vr == VK_ERROR_OUT_OF_DATE_KHR || vr == VK_SUBOPTIMAL_KHR)
            {
                if (FAILED(hr = wined3d_swapchain_vk_recreate(swapchain_vk)))
                    ERR("Failed to recreate swapchain, hr %#lx.\n", hr);
                else if (vr == VK_ERROR_OUT_OF_DATE_KHR && (vr = wined3d_swapchain_vk_blit(
                        swapchain_vk, context_vk, src_rect, dst_rect, swap_interval, flags)))
                    ERR("Failed to blit image, vr %s.\n", wined3d_debug_vkresult(vr));
            }
            else
            {
                ERR("Failed to blit image, vr %s.\n", wined3d_debug_vkresult(vr));
            }
        }
    }

frame_done:
    if (!retained_only) wined3d_swapchain_vk_rotate(swapchain, context_vk);

    if (!(flags & WINED3D_PRESENT_CAPTURE_ONLY))
    {
        wined3d_texture_validate_location(swapchain->front_buffer, 0, WINED3D_LOCATION_DRAWABLE);
        wined3d_texture_invalidate_location(swapchain->front_buffer, 0, ~WINED3D_LOCATION_DRAWABLE);
    }

    TRACE("Starting new frame.\n");

    context_release(&context_vk->c);
}

static const struct wined3d_swapchain_ops swapchain_vk_ops =
{
    swapchain_vk_present,
    swapchain_frontbuffer_updated,
};

static void swapchain_gdi_frontbuffer_updated(struct wined3d_swapchain *swapchain)
{
    struct wined3d_dc_info *front;
    POINT offset = {0, 0};
    RECT draw_rect;
    HWND window;
    HDC src_dc;

    TRACE("swapchain %p.\n", swapchain);

    front = &swapchain->front_buffer->dc_info[0];
    if (swapchain->palette)
        wined3d_palette_apply_to_dc(swapchain->palette, front->dc);

    if (swapchain->front_buffer->resource.map_count)
        ERR("Trying to blit a mapped surface.\n");

    TRACE("Copying surface %p to screen.\n", front);

    src_dc = front->dc;
    window = swapchain->win_handle;

    /* Front buffer coordinates are screen coordinates. Map them to the
     * destination window if not fullscreened. */
    if (swapchain->state.desc.windowed)
        ClientToScreen(window, &offset);

    TRACE("offset %s.\n", wine_dbgstr_point(&offset));

    SetRect(&draw_rect, 0, 0, swapchain->front_buffer->resource.width,
            swapchain->front_buffer->resource.height);
    IntersectRect(&draw_rect, &draw_rect, &swapchain->front_buffer_update);

    BitBlt(swapchain->dc, draw_rect.left - offset.x, draw_rect.top - offset.y,
            draw_rect.right - draw_rect.left, draw_rect.bottom - draw_rect.top,
            src_dc, draw_rect.left, draw_rect.top, SRCCOPY);

    SetRectEmpty(&swapchain->front_buffer_update);
}

static void swapchain_gdi_present(struct wined3d_swapchain *swapchain,
        const RECT *src_rect, const RECT *dst_rect, unsigned int swap_interval, uint32_t flags)
{
    struct wined3d_dc_info *front, *back;
    HBITMAP bitmap;
    void *heap_pointer;
    void *heap_memory;
    HDC dc;

    front = &swapchain->front_buffer->dc_info[0];
    back = &swapchain->back_buffers[0]->dc_info[0];

    /* Flip the surface data. */
    dc = front->dc;
    bitmap = front->bitmap;
    heap_pointer = swapchain->front_buffer->resource.heap_pointer;
    heap_memory = swapchain->front_buffer->resource.heap_memory;

    front->dc = back->dc;
    front->bitmap = back->bitmap;
    swapchain->front_buffer->resource.heap_pointer = swapchain->back_buffers[0]->resource.heap_pointer;
    swapchain->front_buffer->resource.heap_memory = swapchain->back_buffers[0]->resource.heap_memory;

    back->dc = dc;
    back->bitmap = bitmap;
    swapchain->back_buffers[0]->resource.heap_pointer = heap_pointer;
    swapchain->back_buffers[0]->resource.heap_memory = heap_memory;

    SetRect(&swapchain->front_buffer_update, 0, 0,
            swapchain->front_buffer->resource.width,
            swapchain->front_buffer->resource.height);
    swapchain_gdi_frontbuffer_updated(swapchain);
}

static const struct wined3d_swapchain_ops swapchain_no3d_ops =
{
    swapchain_gdi_present,
    swapchain_gdi_frontbuffer_updated,
};

static void wined3d_swapchain_apply_sample_count_override(const struct wined3d_swapchain *swapchain,
        enum wined3d_format_id format_id, enum wined3d_multisample_type *type, unsigned int *quality)
{
    const struct wined3d_adapter *adapter;
    const struct wined3d_format *format;
    enum wined3d_multisample_type t;

    if (wined3d_settings.sample_count == ~0u)
        return;

    adapter = swapchain->device->adapter;
    if (!(format = wined3d_get_format(adapter, format_id, WINED3D_BIND_RENDER_TARGET)))
        return;

    if ((t = min(wined3d_settings.sample_count, adapter->d3d_info.limits.sample_count)))
        while (!(format->multisample_types & 1u << (t - 1)))
            ++t;
    TRACE("Using sample count %u.\n", t);
    *type = t;
    *quality = 0;
}

HRESULT CDECL wined3d_swapchain_set_max_frame_latency(struct wined3d_swapchain *swapchain, unsigned int latency)
{
    TRACE("swapchain %p, latency %u.\n", swapchain, latency);

    if (!(swapchain->state.desc.flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
        return WINED3DERR_INVALIDCALL;

    if (!latency)
        return WINED3DERR_INVALIDCALL;

    if (latency > swapchain->max_frame_latency)
    {
        if (!ReleaseSemaphore(swapchain->frame_latency_semaphore, latency - swapchain->max_frame_latency, NULL))
        {
            ERR("Failed to release semaphore, error %lu.\n", GetLastError());
            return HRESULT_FROM_WIN32(GetLastError());
        }
    }
    swapchain->max_frame_latency = latency;
    return WINED3D_OK;
}

HRESULT CDECL wined3d_swapchain_get_max_frame_latency(struct wined3d_swapchain *swapchain, unsigned int *latency)
{
    TRACE("swapchain %p, latency %p.\n", swapchain, latency);

    if (!(swapchain->state.desc.flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
        return WINED3DERR_INVALIDCALL;

    *latency = swapchain->max_frame_latency;
    return WINED3D_OK;
}

HANDLE CDECL wined3d_swapchain_get_frame_latency_waitable_object(struct wined3d_swapchain *swapchain)
{
    HANDLE handle;

    TRACE("swapchain %p.\n", swapchain);

    if (!(swapchain->state.desc.flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT))
        return NULL;

    if (!DuplicateHandle(GetCurrentProcess(), swapchain->frame_latency_semaphore, GetCurrentProcess(),
            &handle, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        ERR("Failed to duplicate handle, error %lu.\n", GetLastError());
        return NULL;
    }

    return handle;
}

static enum wined3d_format_id adapter_format_from_backbuffer_format(const struct wined3d_adapter *adapter,
        enum wined3d_format_id format_id)
{
    const struct wined3d_format *backbuffer_format;

    backbuffer_format = wined3d_get_format(adapter, format_id, WINED3D_BIND_RENDER_TARGET);
    return pixelformat_for_depth(backbuffer_format->byte_count * CHAR_BIT);
}

static HRESULT wined3d_swapchain_state_init(struct wined3d_swapchain_state *state,
        const struct wined3d_swapchain_desc *desc, HWND window, struct wined3d *wined3d,
        struct wined3d_swapchain_state_parent *parent)
{
    HRESULT hr;

    state->desc = *desc;

    if (FAILED(hr = wined3d_output_get_display_mode(desc->output, &state->original_mode, NULL)))
    {
        ERR("Failed to get current display mode, hr %#lx.\n", hr);
        return hr;
    }

    if (state->desc.windowed)
    {
        RECT client_rect;

        GetClientRect(window, &client_rect);
        TRACE("Client rect %s.\n", wine_dbgstr_rect(&client_rect));

        if (!state->desc.backbuffer_width)
        {
            state->desc.backbuffer_width = client_rect.right ? client_rect.right : 8;
            TRACE("Updating width to %u.\n", state->desc.backbuffer_width);
        }
        if (!state->desc.backbuffer_height)
        {
            state->desc.backbuffer_height = client_rect.bottom ? client_rect.bottom : 8;
            TRACE("Updating height to %u.\n", state->desc.backbuffer_height);
        }

        if (state->desc.backbuffer_format == WINED3DFMT_UNKNOWN)
        {
            state->desc.backbuffer_format = state->original_mode.format_id;
            TRACE("Updating format to %s.\n", debug_d3dformat(state->original_mode.format_id));
        }
    }
    else
    {
        if (desc->flags & WINED3D_SWAPCHAIN_ALLOW_MODE_SWITCH)
        {
            state->d3d_mode.width = desc->backbuffer_width;
            state->d3d_mode.height = desc->backbuffer_height;
            state->d3d_mode.format_id = adapter_format_from_backbuffer_format(desc->output->adapter,
                    desc->backbuffer_format);
            state->d3d_mode.refresh_rate = desc->refresh_rate;
            state->d3d_mode.scanline_ordering = WINED3D_SCANLINE_ORDERING_UNKNOWN;
        }
        else
        {
            state->d3d_mode = state->original_mode;
        }
    }

    GetWindowRect(window, &state->original_window_rect);
    state->wined3d = wined3d;
    state->device_window = window;
    state->desc.device_window = window;
    state->parent = parent;

    if (desc->flags & WINED3D_SWAPCHAIN_REGISTER_STATE)
        wined3d_swapchain_state_register(state);

    return hr;
}

static HRESULT swapchain_create_texture(struct wined3d_swapchain *swapchain,
        bool front, bool depth, struct wined3d_texture **texture)
{
    const struct wined3d_swapchain_desc *swapchain_desc = &swapchain->state.desc;
    struct wined3d_device *device = swapchain->device;
    struct wined3d_resource_desc texture_desc;
    uint32_t texture_flags = 0;
    HRESULT hr;

    texture_desc.resource_type = WINED3D_RTYPE_TEXTURE_2D;
    texture_desc.format = depth ? swapchain_desc->auto_depth_stencil_format : swapchain_desc->backbuffer_format;
    texture_desc.multisample_type = swapchain_desc->multisample_type;
    texture_desc.multisample_quality = swapchain_desc->multisample_quality;
    texture_desc.usage = 0;
    if (!depth && (device->wined3d->flags & WINED3D_NO3D))
        texture_desc.usage |= WINED3DUSAGE_OWNDC;
    if (device->wined3d->flags & WINED3D_NO3D)
        texture_desc.access = WINED3D_RESOURCE_ACCESS_CPU;
    else
        texture_desc.access = WINED3D_RESOURCE_ACCESS_GPU;
    if (!depth && (swapchain_desc->flags & WINED3D_SWAPCHAIN_LOCKABLE_BACKBUFFER) && !swapchain_desc->multisample_type)
        texture_desc.access |= WINED3D_RESOURCE_ACCESS_MAP_R | WINED3D_RESOURCE_ACCESS_MAP_W;
    texture_desc.width = swapchain_desc->backbuffer_width;
    texture_desc.height = swapchain_desc->backbuffer_height;
    texture_desc.depth = 1;
    texture_desc.size = 0;

    if (front)
        texture_desc.bind_flags = 0;
    else if (depth)
        texture_desc.bind_flags = WINED3D_BIND_DEPTH_STENCIL;
    else
        texture_desc.bind_flags = swapchain_desc->backbuffer_bind_flags;

    if (swapchain_desc->flags & WINED3D_SWAPCHAIN_GDI_COMPATIBLE)
        texture_flags |= WINED3D_TEXTURE_CREATE_GET_DC;

    if (FAILED(hr = wined3d_texture_create(device, &texture_desc, 1, 1,
            texture_flags, NULL, NULL, &wined3d_null_parent_ops, texture)))
    {
        WARN("Failed to create texture, hr %#lx.\n", hr);
        return hr;
    }

    if (!depth)
        wined3d_texture_set_swapchain(*texture, swapchain);

    return S_OK;
}

HRESULT wined3d_swapchain_desc_validate_flags(const struct wined3d_swapchain_desc *desc)
{
    /* d3d8 allows the lockable flag even though the backbuffer is not lockable. */
    if ((desc->flags & WINED3D_SWAPCHAIN_LOCKABLE_BACKBUFFER) && desc->multisample_type
            && !(desc->flags & WINED3D_SWAPCHAIN_ALLOW_MS_LOCKABLE_BACKBUFFER))
        return WINED3DERR_INVALIDCALL;

    return WINED3D_OK;
}

static HRESULT wined3d_swapchain_init(struct wined3d_swapchain *swapchain, struct wined3d_device *device,
        const struct wined3d_swapchain_desc *desc, struct wined3d_swapchain_state_parent *state_parent,
        void *parent, const struct wined3d_parent_ops *parent_ops,
        const struct wined3d_swapchain_ops *swapchain_ops)
{
    struct wined3d_output_desc output_desc;
    BOOL displaymode_set = FALSE;
    HRESULT hr = E_FAIL;
    unsigned int i;
    HWND window;

    if (desc->swap_effect != WINED3D_SWAP_EFFECT_DISCARD
            && desc->swap_effect != WINED3D_SWAP_EFFECT_SEQUENTIAL
            && desc->swap_effect != WINED3D_SWAP_EFFECT_COPY)
        FIXME("Unimplemented swap effect %#x.\n", desc->swap_effect);

    if (FAILED(hr = wined3d_swapchain_desc_validate_flags(desc)))
        return hr;

    wined3d_mutex_lock();

    window = desc->device_window ? desc->device_window : device->create_parms.focus_window;
    TRACE("Using target window %p.\n", window);

    if (FAILED(hr = wined3d_swapchain_state_init(&swapchain->state, desc, window, device->wined3d, state_parent)))
    {
        ERR("Failed to initialise swapchain state, hr %#lx.\n", hr);
        wined3d_mutex_unlock();
        return hr;
    }

    swapchain->swapchain_ops = swapchain_ops;
    swapchain->device = device;
    swapchain->parent = parent;
    swapchain->parent_ops = parent_ops;
    swapchain->ref = 1;
    swapchain->win_handle = window;
    InitializeCriticalSection(&swapchain->dcomp_gdi_cs);
    swapchain->dcomp_gdi_cs_init = TRUE;
    swapchain->swap_interval = WINED3D_SWAP_INTERVAL_DEFAULT;
    if (desc->flags & WINED3D_SWAPCHAIN_FRAME_LATENCY_WAITABLE_OBJECT)
        swapchain->max_frame_latency = 1;
    else
        swapchain->max_frame_latency = device->max_frame_latency;

    if (!(swapchain->frame_latency_semaphore = CreateSemaphoreW(NULL, swapchain->max_frame_latency, LONG_MAX, NULL)))
    {
        ERR("Failed to create frame latency semaphore, error %lu.\n", GetLastError());
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto err;
    }
    list_init(&swapchain->dcomp_retired);
    list_init(&swapchain->dcomp_pairs);
    swapchain->dcomp_spare_held = -1;
    InitializeSRWLock(&swapchain->dcomp_retired_lock);
    if (!(swapchain->dcomp_retired_event = CreateEventW(NULL, FALSE, FALSE, NULL)))
    {
        ERR("Failed to create the scene retirement event, error %lu.\n", GetLastError());
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto err;
    }

    if (!(swapchain->dc = GetDCEx(swapchain->win_handle, 0, DCX_USESTYLE | DCX_CACHE | DCX_WINE_COMPOSITION)))
        WARN("Failed to retrieve device context, trying swapchain backup.\n");

    if (!swapchain->state.desc.windowed)
    {
        if (FAILED(hr = wined3d_output_get_desc(desc->output, &output_desc)))
        {
            ERR("Failed to get output description, hr %#lx.\n", hr);
            goto err;
        }

        wined3d_swapchain_state_setup_fullscreen(&swapchain->state, window,
                output_desc.desktop_rect.left, output_desc.desktop_rect.top, desc->backbuffer_width,
                desc->backbuffer_height);
    }
    wined3d_swapchain_apply_sample_count_override(swapchain, swapchain->state.desc.backbuffer_format,
            &swapchain->state.desc.multisample_type, &swapchain->state.desc.multisample_quality);

    TRACE("Creating front buffer.\n");

    if (FAILED(hr = swapchain_create_texture(swapchain, true, false, &swapchain->front_buffer)))
    {
        WARN("Failed to create front buffer, hr %#lx.\n", hr);
        goto err;
    }

    if (!(device->wined3d->flags & WINED3D_NO3D))
    {
        wined3d_texture_validate_location(swapchain->front_buffer, 0, WINED3D_LOCATION_DRAWABLE);
        wined3d_texture_invalidate_location(swapchain->front_buffer, 0, ~WINED3D_LOCATION_DRAWABLE);
    }

    /* MSDN says we're only allowed a single fullscreen swapchain per device,
     * so we should really check to see if there is a fullscreen swapchain
     * already. Does a single head count as full screen? */
    if (!desc->windowed && desc->flags & WINED3D_SWAPCHAIN_ALLOW_MODE_SWITCH)
    {
        /* Change the display settings */
        if (FAILED(hr = wined3d_output_set_display_mode(desc->output,
                &swapchain->state.d3d_mode)))
        {
            WARN("Failed to set display mode, hr %#lx.\n", hr);
            goto err;
        }
        displaymode_set = TRUE;
    }

    if (swapchain->state.desc.backbuffer_count > 0)
    {
        if (!(swapchain->back_buffers = calloc(swapchain->state.desc.backbuffer_count,
                sizeof(*swapchain->back_buffers))))
        {
            ERR("Failed to allocate backbuffer array memory.\n");
            hr = E_OUTOFMEMORY;
            goto err;
        }

        for (i = 0; i < swapchain->state.desc.backbuffer_count; ++i)
        {
            TRACE("Creating back buffer %u.\n", i);
            if (FAILED(hr = swapchain_create_texture(swapchain, false, false, &swapchain->back_buffers[i])))
            {
                WARN("Failed to create back buffer %u, hr %#lx.\n", i, hr);
                swapchain->state.desc.backbuffer_count = i;
                goto err;
            }
        }
    }

    /* Swapchains share the depth/stencil buffer, so only create a single depthstencil surface. */
    if (desc->enable_auto_depth_stencil)
    {
        TRACE("Creating depth/stencil buffer.\n");
        if (!device->auto_depth_stencil_view)
        {
            struct wined3d_view_desc desc;
            struct wined3d_texture *ds;

            if (FAILED(hr = swapchain_create_texture(swapchain, false, true, &ds)))
            {
                WARN("Failed to create the auto depth/stencil surface, hr %#lx.\n", hr);
                goto err;
            }

            desc.format_id = ds->resource.format->id;
            desc.flags = 0;
            desc.u.texture.level_idx = 0;
            desc.u.texture.level_count = 1;
            desc.u.texture.layer_idx = 0;
            desc.u.texture.layer_count = 1;
            hr = wined3d_rendertarget_view_create(&desc, &ds->resource, NULL, &wined3d_null_parent_ops,
                    &device->auto_depth_stencil_view);
            wined3d_texture_decref(ds);
            if (FAILED(hr))
            {
                ERR("Failed to create rendertarget view, hr %#lx.\n", hr);
                goto err;
            }
        }
    }

    wined3d_swapchain_get_gamma_ramp(swapchain, &swapchain->orig_gamma);

    wined3d_mutex_unlock();

    return WINED3D_OK;

err:
    if (displaymode_set)
    {
        if (FAILED(wined3d_restore_display_modes(device->wined3d)))
            ERR("Failed to restore display mode.\n");
    }

    if (swapchain->back_buffers)
    {
        for (i = 0; i < swapchain->state.desc.backbuffer_count; ++i)
        {
            if (swapchain->back_buffers[i])
            {
                wined3d_texture_set_swapchain(swapchain->back_buffers[i], NULL);
                wined3d_texture_decref(swapchain->back_buffers[i]);
            }
        }
        free(swapchain->back_buffers);
    }

    if (swapchain->front_buffer)
    {
        wined3d_texture_set_swapchain(swapchain->front_buffer, NULL);
        wined3d_texture_decref(swapchain->front_buffer);
    }

    if (swapchain->dc)
        wined3d_release_dc(swapchain->win_handle, swapchain->dc);

    CloseHandle(swapchain->frame_latency_semaphore);
    if (swapchain->dcomp_retired_event) CloseHandle(swapchain->dcomp_retired_event);
    swapchain->dcomp_retired_event = NULL;

    wined3d_swapchain_state_cleanup(&swapchain->state);
    wined3d_mutex_unlock();

    return hr;
}

HRESULT wined3d_swapchain_no3d_init(struct wined3d_swapchain *swapchain_no3d, struct wined3d_device *device,
        const struct wined3d_swapchain_desc *desc, struct wined3d_swapchain_state_parent *state_parent,
        void *parent, const struct wined3d_parent_ops *parent_ops)
{
    TRACE("swapchain_no3d %p, device %p, desc %p, state_parent %p, parent %p, parent_ops %p.\n",
            swapchain_no3d, device, desc, state_parent, parent, parent_ops);

    return wined3d_swapchain_init(swapchain_no3d, device, desc, state_parent, parent, parent_ops,
            &swapchain_no3d_ops);
}

HRESULT wined3d_swapchain_gl_init(struct wined3d_swapchain_gl *swapchain_gl, struct wined3d_device *device,
        const struct wined3d_swapchain_desc *desc, struct wined3d_swapchain_state_parent *state_parent,
        void *parent, const struct wined3d_parent_ops *parent_ops)
{
    TRACE("swapchain_gl %p, device %p, desc %p, state_parent %p, parent %p, parent_ops %p.\n",
            swapchain_gl, device, desc, state_parent, parent, parent_ops);

    return wined3d_swapchain_init(&swapchain_gl->s, device, desc, state_parent, parent,
            parent_ops, &swapchain_gl_ops);
}

HRESULT wined3d_swapchain_vk_init(struct wined3d_swapchain_vk *swapchain_vk, struct wined3d_device *device,
        const struct wined3d_swapchain_desc *desc, struct wined3d_swapchain_state_parent *state_parent,
        void *parent, const struct wined3d_parent_ops *parent_ops)
{
    HRESULT hr;

    TRACE("swapchain_vk %p, device %p, desc %p, parent %p, parent_ops %p.\n",
            swapchain_vk, device, desc, parent, parent_ops);

    if (FAILED(hr = wined3d_swapchain_init(&swapchain_vk->s, device, desc, state_parent, parent,
            parent_ops, &swapchain_vk_ops)))
        return hr;

    if (swapchain_vk->s.win_handle == GetDesktopWindow())
    {
        WARN("Creating a desktop window swapchain.\n");
        return hr;
    }

    if (FAILED(hr = wined3d_swapchain_vk_create_vulkan_swapchain(swapchain_vk)))
    {
        WARN("Failed to create a Vulkan swapchain, hr %#lx.\n", hr);
        return hr;
    }

    return WINED3D_OK;
}

HRESULT CDECL wined3d_swapchain_create(struct wined3d_device *device,
        const struct wined3d_swapchain_desc *desc, struct wined3d_swapchain_state_parent *state_parent,
        void *parent, const struct wined3d_parent_ops *parent_ops,
        struct wined3d_swapchain **swapchain)
{
    struct wined3d_swapchain *object;
    HRESULT hr;

    if (FAILED(hr = device->adapter->adapter_ops->adapter_create_swapchain(device,
            desc, state_parent, parent, parent_ops, &object)))
        return hr;

    if (desc->flags & WINED3D_SWAPCHAIN_IMPLICIT)
    {
        wined3d_mutex_lock();
        if (FAILED(hr = wined3d_device_set_implicit_swapchain(device, object)))
        {
            wined3d_cs_finish(device->cs, WINED3D_CS_QUEUE_DEFAULT);
            device->adapter->adapter_ops->adapter_destroy_swapchain(object);
            wined3d_mutex_unlock();
            return hr;
        }
        wined3d_mutex_unlock();
    }

    *swapchain = object;

    return hr;
}

static struct wined3d_context_gl *wined3d_swapchain_gl_create_context(struct wined3d_swapchain_gl *swapchain_gl)
{
    struct wined3d_device *device = swapchain_gl->s.device;
    struct wined3d_context_gl *context_gl;

    TRACE("Creating a new context for swapchain %p, thread %lu.\n", swapchain_gl, GetCurrentThreadId());

    wined3d_from_cs(device->cs);

    if (!(context_gl = calloc(1, sizeof(*context_gl))))
    {
        ERR("Failed to allocate context memory.\n");
        return NULL;
    }

    if (FAILED(wined3d_context_gl_init(context_gl, swapchain_gl)))
    {
        WARN("Failed to initialise context.\n");
        free(context_gl);
        return NULL;
    }

    if (!device_context_add(device, &context_gl->c))
    {
        ERR("Failed to add the newly created context to the context list.\n");
        wined3d_context_gl_destroy(context_gl);
        return NULL;
    }

    TRACE("Created context %p.\n", context_gl);

    context_release(&context_gl->c);

    return context_gl;
}

struct wined3d_context_gl *wined3d_swapchain_gl_get_context(struct wined3d_swapchain_gl *swapchain_gl)
{
    struct wined3d_device *device = swapchain_gl->s.device;
    DWORD tid = GetCurrentThreadId();
    unsigned int i;

    for (i = 0; i < device->context_count; ++i)
    {
        if (wined3d_context_gl(device->contexts[i])->tid == tid)
            return wined3d_context_gl(device->contexts[i]);
    }

    /* Create a new context for the thread. */
    return wined3d_swapchain_gl_create_context(swapchain_gl);
}

void swapchain_update_draw_bindings(struct wined3d_swapchain *swapchain)
{
    UINT i;

    wined3d_resource_update_draw_binding(&swapchain->front_buffer->resource);

    for (i = 0; i < swapchain->state.desc.backbuffer_count; ++i)
    {
        wined3d_resource_update_draw_binding(&swapchain->back_buffers[i]->resource);
    }
}

void wined3d_swapchain_activate(struct wined3d_swapchain *swapchain, BOOL activate)
{
    struct wined3d_device *device = swapchain->device;
    HWND window = swapchain->state.device_window;
    struct wined3d_output_desc output_desc;
    unsigned int screensaver_active;
    struct wined3d_output *output;
    BOOL focus_messages, filter;
    HRESULT hr;

    /* This code is not protected by the wined3d mutex, so it may run while
     * wined3d_device_reset is active. Testing on Windows shows that changing
     * focus during resets and resetting during focus change events causes
     * the application to crash with an invalid memory access. */

    if (!(focus_messages = device->wined3d->flags & WINED3D_FOCUS_MESSAGES))
        filter = wined3d_filter_messages(window, TRUE);

    if (activate)
    {
        SystemParametersInfoW(SPI_GETSCREENSAVEACTIVE, 0, &screensaver_active, 0);
        if ((device->restore_screensaver = !!screensaver_active))
            SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, FALSE, NULL, 0);

        if (!(device->create_parms.flags & WINED3DCREATE_NOWINDOWCHANGES))
        {
            /* The d3d versions do not agree on the exact messages here. D3d8 restores
             * the window but leaves the size untouched, d3d9 sets the size on an
             * invisible window, generates messages but doesn't change the window
             * properties. The implementation follows d3d9.
             *
             * Guild Wars 1 wants a WINDOWPOSCHANGED message on the device window to
             * resume drawing after a focus loss. */
            output = wined3d_swapchain_get_output(swapchain);
            if (!output)
            {
                ERR("Failed to get output from swapchain %p.\n", swapchain);
                return;
            }

            if (SUCCEEDED(hr = wined3d_output_get_desc(output, &output_desc)))
                SetWindowPos(window, NULL, output_desc.desktop_rect.left,
                        output_desc.desktop_rect.top, swapchain->state.desc.backbuffer_width,
                        swapchain->state.desc.backbuffer_height, SWP_NOACTIVATE | SWP_NOZORDER);
            else
                ERR("Failed to get output description, hr %#lx.\n", hr);
        }

        if (device->wined3d->flags & WINED3D_RESTORE_MODE_ON_ACTIVATE)
        {
            output = wined3d_swapchain_get_output(swapchain);
            if (!output)
            {
                ERR("Failed to get output from swapchain %p.\n", swapchain);
                return;
            }

            if (FAILED(hr = wined3d_output_set_display_mode(output,
                    &swapchain->state.d3d_mode)))
                ERR("Failed to set display mode, hr %#lx.\n", hr);
        }

        if (swapchain == device->swapchains[0])
            device->device_parent->ops->activate(device->device_parent, TRUE);
    }
    else
    {
        if (device->restore_screensaver)
        {
            SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, TRUE, NULL, 0);
            device->restore_screensaver = FALSE;
        }

        if (FAILED(hr = wined3d_restore_display_modes(device->wined3d)))
            ERR("Failed to restore display modes, hr %#lx.\n", hr);

        swapchain->reapply_mode = TRUE;

        /* Some DDraw apps (Deus Ex: GOTY, and presumably all UT 1 based games) destroy the device
         * during window minimization. Do our housekeeping now, as the device may not exist after
         * the ShowWindow call.
         *
         * In d3d9, the device is marked lost after the window is minimized. If we find an app
         * that needs this behavior (e.g. because it calls TestCooperativeLevel in the window proc)
         * we'll have to control this via a create flag. Note that the device and swapchain are not
         * safe to access after the ShowWindow call. */
        if (swapchain == device->swapchains[0])
            device->device_parent->ops->activate(device->device_parent, FALSE);

        if (!(device->create_parms.flags & WINED3DCREATE_NOWINDOWCHANGES) && IsWindowVisible(window))
            ShowWindow(window, SW_MINIMIZE);
    }

    if (!focus_messages)
        wined3d_filter_messages(window, filter);
}

HRESULT CDECL wined3d_swapchain_resize_buffers(struct wined3d_swapchain *swapchain, unsigned int buffer_count,
        unsigned int width, unsigned int height, enum wined3d_format_id format_id,
        enum wined3d_multisample_type multisample_type, unsigned int multisample_quality,
        unsigned int flags)
{
    struct wined3d_swapchain_desc *desc = &swapchain->state.desc;
    bool recreate = false;

    TRACE("swapchain %p, buffer_count %u, width %u, height %u, format %s, "
            "multisample_type %#x, multisample_quality %#x.\n",
            swapchain, buffer_count, width, height, debug_d3dformat(format_id),
            multisample_type, multisample_quality);

    wined3d_swapchain_apply_sample_count_override(swapchain, format_id, &multisample_type, &multisample_quality);

    if (buffer_count && buffer_count != desc->backbuffer_count)
        FIXME("Cannot change the back buffer count yet.\n");

    wined3d_cs_finish(swapchain->device->cs, WINED3D_CS_QUEUE_DEFAULT);

    if (!width || !height)
    {
        RECT client_rect;

        /* The application is requesting that either the swapchain width or
         * height be set to the corresponding dimension in the window's
         * client rect. */

        if (!GetClientRect(swapchain->state.device_window, &client_rect))
        {
            ERR("Failed to get client rect, last error %#lx.\n", GetLastError());
            return WINED3DERR_INVALIDCALL;
        }

        if (!width)
            width = client_rect.right;

        if (!height)
            height = client_rect.bottom;
    }

    if (width != desc->backbuffer_width || height != desc->backbuffer_height)
    {
        desc->backbuffer_width = width;
        desc->backbuffer_height = height;
        recreate = true;
    }

    if (format_id == WINED3DFMT_UNKNOWN)
    {
        if (!desc->windowed)
            return WINED3DERR_INVALIDCALL;
        format_id = swapchain->state.original_mode.format_id;
    }

    if (format_id != desc->backbuffer_format)
    {
        desc->backbuffer_format = format_id;
        recreate = true;
    }

    if (multisample_type != desc->multisample_type
            || multisample_quality != desc->multisample_quality)
    {
        desc->multisample_type = multisample_type;
        desc->multisample_quality = multisample_quality;
        recreate = true;
    }

    if (flags)
    {
        if ((desc->flags ^ flags) & WINED3D_SWAPCHAIN_GDI_COMPATIBLE)
            recreate = true;
        desc->flags = flags;
    }

    if (recreate)
    {
        struct wined3d_texture *new_texture;
        HRESULT hr;
        UINT i;

        TRACE("Recreating swapchain textures.\n");

        if (FAILED(hr = swapchain_create_texture(swapchain, true, false, &new_texture)))
            return hr;
        wined3d_texture_set_swapchain(swapchain->front_buffer, NULL);
        if (wined3d_texture_decref(swapchain->front_buffer))
            ERR("Something's still holding the front buffer (%p).\n", swapchain->front_buffer);
        swapchain->front_buffer = new_texture;
        swapchain->front_kept = false;

        if (!(swapchain->device->wined3d->flags & WINED3D_NO3D))
        {
            wined3d_texture_validate_location(swapchain->front_buffer, 0, WINED3D_LOCATION_DRAWABLE);
            wined3d_texture_invalidate_location(swapchain->front_buffer, 0, ~WINED3D_LOCATION_DRAWABLE);
        }

        if (swapchain->dcomp_spare)
        {
            wined3d_texture_decref(swapchain->dcomp_spare);
            swapchain->dcomp_spare = NULL;
            swapchain->dcomp_spare_held = -1;
        }
        for (i = 0; i < desc->backbuffer_count; ++i)
        {
            if (FAILED(hr = swapchain_create_texture(swapchain, false, false, &new_texture)))
                return hr;
            wined3d_texture_set_swapchain(swapchain->back_buffers[i], NULL);
            if (wined3d_texture_decref(swapchain->back_buffers[i]))
                ERR("Something's still holding back buffer %u (%p).\n", i, swapchain->back_buffers[i]);
            swapchain->back_buffers[i] = new_texture;
        }
    }

    swapchain_update_draw_bindings(swapchain);

    return WINED3D_OK;
}

static HRESULT wined3d_swapchain_state_set_display_mode(struct wined3d_swapchain_state *state,
        struct wined3d_output *output, struct wined3d_display_mode *mode)
{
    HRESULT hr;

    if (state->desc.flags & WINED3D_SWAPCHAIN_USE_CLOSEST_MATCHING_MODE)
    {
        if (FAILED(hr = wined3d_output_find_closest_matching_mode(output, mode)))
        {
            WARN("Failed to find closest matching mode, hr %#lx.\n", hr);
        }
    }

    if (output != state->desc.output)
    {
        if (FAILED(hr = wined3d_restore_display_modes(state->wined3d)))
        {
            WARN("Failed to restore display modes, hr %#lx.\n", hr);
            return hr;
        }

        if (FAILED(hr = wined3d_output_get_display_mode(output, &state->original_mode, NULL)))
        {
            WARN("Failed to get current display mode, hr %#lx.\n", hr);
            return hr;
        }
    }

    if (FAILED(hr = wined3d_output_set_display_mode(output, mode)))
    {
        WARN("Failed to set display mode, hr %#lx.\n", hr);
        return WINED3DERR_INVALIDCALL;
    }

    return WINED3D_OK;
}

HRESULT CDECL wined3d_swapchain_state_resize_target(struct wined3d_swapchain_state *state,
        const struct wined3d_display_mode *mode)
{
    struct wined3d_display_mode actual_mode;
    struct wined3d_output_desc output_desc;
    RECT original_window_rect, window_rect;
    int x, y, width, height;
    HWND window;
    HRESULT hr;

    TRACE("state %p, mode %p.\n", state, mode);

    wined3d_mutex_lock();

    window = state->device_window;

    if (state->desc.windowed)
    {
        SetRect(&window_rect, 0, 0, mode->width, mode->height);
        AdjustWindowRectEx(&window_rect,
                GetWindowLongW(window, GWL_STYLE), FALSE,
                GetWindowLongW(window, GWL_EXSTYLE));
        GetWindowRect(window, &original_window_rect);

        x = original_window_rect.left;
        y = original_window_rect.top;
        width = window_rect.right - window_rect.left;
        height = window_rect.bottom - window_rect.top;
    }
    else
    {
        if (FAILED(hr = wined3d_output_get_desc(state->desc.output, &output_desc)))
        {
            ERR("Failed to get output description, hr %#lx.\n", hr);
            wined3d_mutex_unlock();
            return hr;
        }
        width = output_desc.desktop_rect.right - output_desc.desktop_rect.left;
        height = output_desc.desktop_rect.bottom - output_desc.desktop_rect.top;

        GetWindowRect(window, &window_rect);
        if (width != window_rect.right - window_rect.left || height != window_rect.bottom - window_rect.top)
        {
            TRACE("Update saved window state.\n");
            state->original_window_rect = window_rect;
        }

        if (state->desc.flags & WINED3D_SWAPCHAIN_ALLOW_MODE_SWITCH)
        {
            actual_mode = *mode;
            if (FAILED(hr = wined3d_swapchain_state_set_display_mode(state, state->desc.output,
                    &actual_mode)))
            {
                ERR("Failed to set display mode, hr %#lx.\n", hr);
                wined3d_mutex_unlock();
                return hr;
            }
            if (FAILED(hr = wined3d_output_get_desc(state->desc.output, &output_desc)))
            {
                ERR("Failed to get output description, hr %#lx.\n", hr);
                wined3d_mutex_unlock();
                return hr;
            }

            width = output_desc.desktop_rect.right - output_desc.desktop_rect.left;
            height = output_desc.desktop_rect.bottom - output_desc.desktop_rect.top;
        }
        x = output_desc.desktop_rect.left;
        y = output_desc.desktop_rect.top;
    }

    wined3d_mutex_unlock();

    MoveWindow(window, x, y, width, height, TRUE);

    return WINED3D_OK;
}

static LONG fullscreen_style(LONG style)
{
    /* Make sure the window is managed, otherwise we won't get keyboard input. */
    style |= WS_POPUP | WS_SYSMENU;
    style &= ~(WS_CAPTION | WS_THICKFRAME);

    return style;
}

static LONG fullscreen_exstyle(LONG exstyle)
{
    /* Filter out window decorations. */
    exstyle &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE);

    return exstyle;
}

struct wined3d_window_state
{
    HWND window;
    HWND window_pos_after;
    LONG style, exstyle;
    int x, y, width, height;
    uint32_t flags;
    bool set_style;
    bool register_topmost_timer;
    bool set_topmost_timer;
};

#define WINED3D_WINDOW_TOPMOST_TIMER_ID 0x4242

static void CALLBACK topmost_timer_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    if (!(GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    KillTimer(hwnd, WINED3D_WINDOW_TOPMOST_TIMER_ID);
}

static DWORD WINAPI set_window_state_thread(void *ctx)
{
    struct wined3d_window_state *s = ctx;
    bool filter;

    filter = wined3d_filter_messages(s->window, TRUE);

    if (s->set_style)
    {
        SetWindowLongW(s->window, GWL_STYLE, s->style);
        SetWindowLongW(s->window, GWL_EXSTYLE, s->exstyle);
    }
    SetWindowPos(s->window, s->window_pos_after, s->x, s->y, s->width, s->height, s->flags);

    wined3d_filter_messages(s->window, filter);

    free(s);

    return 0;
}

static void set_window_state(struct wined3d_window_state *s)
{
    static const UINT timeout = 1500;
    DWORD window_tid = GetWindowThreadProcessId(s->window, NULL);
    DWORD tid = GetCurrentThreadId();
    HANDLE thread;

    TRACE("Window %p belongs to thread %#lx.\n", s->window, window_tid);
    /* If the window belongs to a different thread, modifying the style and/or
     * position can potentially deadlock if that thread isn't processing
     * messages. */
    if (window_tid == tid)
    {
        /* Deus Ex: Game of the Year Edition removes WS_EX_TOPMOST after changing resolutions in
         * exclusive fullscreen mode. Tests show that WS_EX_TOPMOST will be restored when a ~1.5s
         * timer times out */
        if (s->register_topmost_timer)
        {
            if (s->set_topmost_timer)
                SetTimer(s->window, WINED3D_WINDOW_TOPMOST_TIMER_ID, timeout, topmost_timer_proc);
            else
                KillTimer(s->window, WINED3D_WINDOW_TOPMOST_TIMER_ID);
        }

        set_window_state_thread(s);
    }
    else if ((thread = CreateThread(NULL, 0, set_window_state_thread, s, 0, NULL)))
    {
        SetThreadDescription(thread, L"wined3d_set_window_state");
        CloseHandle(thread);
    }
    else
    {
        ERR("Failed to create thread.\n");
    }
}

HRESULT wined3d_swapchain_state_setup_fullscreen(struct wined3d_swapchain_state *state,
        HWND window, int x, int y, int width, int height)
{
    struct wined3d_window_state *s;

    TRACE("Setting up window %p for fullscreen mode.\n", window);

    if (!IsWindow(window))
    {
        WARN("%p is not a valid window.\n", window);
        return WINED3DERR_NOTAVAILABLE;
    }

    set_window_present_rect(window, x, y, width, height);

    if (!(s = malloc(sizeof(*s))))
        return E_OUTOFMEMORY;
    s->window = window;
    s->window_pos_after = HWND_TOPMOST;
    s->x = x;
    s->y = y;
    s->width = width;
    s->height = height;

    if (state->style || state->exstyle)
    {
        ERR("Changing the window style for window %p, but another style (%08lx, %08lx) is already stored.\n",
                window, state->style, state->exstyle);
    }

    s->flags = SWP_FRAMECHANGED | SWP_NOACTIVATE;
    if (state->desc.flags & WINED3D_SWAPCHAIN_NO_WINDOW_CHANGES)
        s->flags |= SWP_NOZORDER;
    else
        s->flags |= SWP_SHOWWINDOW;

    state->style = GetWindowLongW(window, GWL_STYLE);
    state->exstyle = GetWindowLongW(window, GWL_EXSTYLE);

    s->style = fullscreen_style(state->style);
    s->exstyle = fullscreen_exstyle(state->exstyle);
    s->set_style = true;
    s->register_topmost_timer = !!(state->desc.flags & WINED3D_SWAPCHAIN_REGISTER_TOPMOST_TIMER);
    s->set_topmost_timer = true;

    TRACE("Old style was %08lx, %08lx, setting to %08lx, %08lx.\n",
            state->style, state->exstyle, s->style, s->exstyle);

    set_window_state(s);
    return WINED3D_OK;
}

void wined3d_swapchain_state_restore_from_fullscreen(struct wined3d_swapchain_state *state,
        HWND window, const RECT *window_rect)
{
    struct wined3d_window_state *s;
    LONG style, exstyle;

    set_window_present_rect(window, 0, 0, 0, 0);

    if (!state->style && !state->exstyle)
        return;

    if (!(s = malloc(sizeof(*s))))
        return;

    s->window = window;
    s->window_pos_after = NULL;
    s->flags = SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE;

    if ((state->desc.flags & WINED3D_SWAPCHAIN_RESTORE_WINDOW_STATE)
            && !(state->desc.flags & WINED3D_SWAPCHAIN_NO_WINDOW_CHANGES))
    {
        s->window_pos_after = (state->exstyle & WS_EX_TOPMOST) ? HWND_TOPMOST : HWND_NOTOPMOST;
        s->flags |= (state->style & WS_VISIBLE) ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        s->flags &= ~SWP_NOZORDER;
    }

    style = GetWindowLongW(window, GWL_STYLE);
    exstyle = GetWindowLongW(window, GWL_EXSTYLE);

    /* These flags are set by wined3d_device_setup_fullscreen_window, not the
     * application, and we want to ignore them in the test below, since it's
     * not the application's fault that they changed. Additionally, we want to
     * preserve the current status of these flags (i.e. don't restore them) to
     * more closely emulate the behavior of Direct3D, which leaves these flags
     * alone when returning to windowed mode. */
    state->style ^= (state->style ^ style) & WS_VISIBLE;
    state->exstyle ^= (state->exstyle ^ exstyle) & WS_EX_TOPMOST;

    TRACE("Restoring window style of window %p to %08lx, %08lx.\n",
            window, state->style, state->exstyle);

    s->style = state->style;
    s->exstyle = state->exstyle;
    /* Only restore the style if the application didn't modify it during the
     * fullscreen phase. Some applications change it before calling Reset()
     * when switching between windowed and fullscreen modes (HL2), some
     * depend on the original style (Eve Online). */
    s->set_style = style == fullscreen_style(state->style) && exstyle == fullscreen_exstyle(state->exstyle);
    s->register_topmost_timer = !!(state->desc.flags & WINED3D_SWAPCHAIN_REGISTER_TOPMOST_TIMER);
    s->set_topmost_timer = false;

    if (window_rect)
    {
        s->x = window_rect->left;
        s->y = window_rect->top;
        s->width = window_rect->right - window_rect->left;
        s->height = window_rect->bottom - window_rect->top;
    }
    else
    {
        s->x = s->y = s->width = s->height = 0;
        s->flags |= (SWP_NOMOVE | SWP_NOSIZE);
    }

    set_window_state(s);

    /* Delete the old values. */
    state->style = 0;
    state->exstyle = 0;
}

HRESULT CDECL wined3d_swapchain_state_set_fullscreen(struct wined3d_swapchain_state *state,
        const struct wined3d_swapchain_desc *swapchain_desc,
        const struct wined3d_display_mode *mode)
{
    struct wined3d_display_mode actual_mode;
    struct wined3d_output_desc output_desc;
    BOOL windowed = state->desc.windowed;
    HRESULT hr;

    TRACE("state %p, swapchain_desc %p, mode %p.\n", state, swapchain_desc, mode);

    if (state->desc.flags & WINED3D_SWAPCHAIN_ALLOW_MODE_SWITCH)
    {
        if (mode)
        {
            actual_mode = *mode;
            if (FAILED(hr = wined3d_swapchain_state_set_display_mode(state, swapchain_desc->output,
                    &actual_mode)))
                return hr;
        }
        else
        {
            if (!swapchain_desc->windowed)
            {
                actual_mode.width = swapchain_desc->backbuffer_width;
                actual_mode.height = swapchain_desc->backbuffer_height;
                actual_mode.refresh_rate = swapchain_desc->refresh_rate;
                actual_mode.format_id = adapter_format_from_backbuffer_format(swapchain_desc->output->adapter,
                        swapchain_desc->backbuffer_format);
                actual_mode.scanline_ordering = WINED3D_SCANLINE_ORDERING_UNKNOWN;
                if (FAILED(hr = wined3d_swapchain_state_set_display_mode(state, swapchain_desc->output,
                        &actual_mode)))
                    return hr;
            }
            else
            {
                if (FAILED(hr = wined3d_restore_display_modes(state->wined3d)))
                {
                    WARN("Failed to restore display modes for all outputs, hr %#lx.\n", hr);
                    return hr;
                }
            }
        }
    }
    else
    {
        if (mode)
            WARN("WINED3D_SWAPCHAIN_ALLOW_MODE_SWITCH is not set, ignoring mode.\n");

        if (FAILED(hr = wined3d_output_get_display_mode(swapchain_desc->output, &actual_mode,
                NULL)))
        {
            ERR("Failed to get display mode, hr %#lx.\n", hr);
            return WINED3DERR_INVALIDCALL;
        }
    }

    if (!swapchain_desc->windowed)
    {
        unsigned int width = actual_mode.width;
        unsigned int height = actual_mode.height;

        if (FAILED(hr = wined3d_output_get_desc(swapchain_desc->output, &output_desc)))
        {
            ERR("Failed to get output description, hr %#lx.\n", hr);
            return hr;
        }

        if (state->desc.windowed)
        {
            /* Switch from windowed to fullscreen */
            if (FAILED(hr = wined3d_swapchain_state_setup_fullscreen(state, state->device_window,
                    output_desc.desktop_rect.left, output_desc.desktop_rect.top, width, height)))
                return hr;
        }
        else
        {
            HWND window = state->device_window;
            BOOL filter;

            set_window_present_rect(state->device_window, output_desc.desktop_rect.left,
                    output_desc.desktop_rect.top, width, height);

            /* Fullscreen -> fullscreen mode change */
            filter = wined3d_filter_messages(window, TRUE);
            MoveWindow(window, output_desc.desktop_rect.left, output_desc.desktop_rect.top, width,
                    height, TRUE);
            ShowWindow(window, SW_SHOW);
            wined3d_filter_messages(window, filter);
        }
        state->d3d_mode = actual_mode;
    }
    else if (!state->desc.windowed)
    {
        /* Fullscreen -> windowed switch */
        RECT *window_rect = NULL;
        if (state->desc.flags & WINED3D_SWAPCHAIN_RESTORE_WINDOW_RECT)
            window_rect = &state->original_window_rect;
        wined3d_swapchain_state_restore_from_fullscreen(state, state->device_window, window_rect);
    }

    state->desc.output = swapchain_desc->output;
    state->desc.windowed = swapchain_desc->windowed;

    if (windowed != state->desc.windowed)
        state->parent->ops->windowed_state_changed(state->parent, state->desc.windowed);

    return WINED3D_OK;
}

BOOL CDECL wined3d_swapchain_state_is_windowed(const struct wined3d_swapchain_state *state)
{
    TRACE("state %p.\n", state);

    return state->desc.windowed;
}

void CDECL wined3d_swapchain_state_get_size(const struct wined3d_swapchain_state *state,
        unsigned int *width, unsigned int *height)
{
    TRACE("state %p.\n", state);

    *width = state->desc.backbuffer_width;
    *height = state->desc.backbuffer_height;
}

void CDECL wined3d_swapchain_state_destroy(struct wined3d_swapchain_state *state)
{
    wined3d_swapchain_state_cleanup(state);
    free(state);
}

HRESULT CDECL wined3d_swapchain_state_create(const struct wined3d_swapchain_desc *desc,
        HWND window, struct wined3d *wined3d, struct wined3d_swapchain_state_parent *state_parent,
        struct wined3d_swapchain_state **state)
{
    struct wined3d_swapchain_state *s;
    HRESULT hr;

    TRACE("desc %p, window %p, wined3d %p, state %p.\n", desc, window, wined3d, state);

    if (!(s = calloc(1, sizeof(*s))))
        return E_OUTOFMEMORY;

    if (FAILED(hr = wined3d_swapchain_state_init(s, desc, window, wined3d, state_parent)))
    {
        free(s);
        return hr;
    }

    *state = s;

    return hr;
}
