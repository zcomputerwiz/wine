/*
 * Wayland surfaces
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

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ntstatus.h"

#include "waylanddrv.h"
#include "wexwayland.h"
#include "ntuser.h"
#include "wine/dcomp_underlay.h"
#include "wine/debug.h"
#include "wine/server.h"

WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

static struct wp_image_description_v1 *scrgb_desc;
static struct wp_image_description_v1 *bt2100_desc;
static BOOL color_manager_initialized;
static UINT wex_scale_message;

static void image_description_failed(void *user_data, struct wp_image_description_v1 *desc,
                                     uint32_t cause, const char *message)
{
    struct wp_image_description_v1 **ret = user_data;

    ERR("cause=%u message=%s\n", cause, debugstr_a(message));

    *ret = NULL;
    wp_image_description_v1_destroy(desc);
}

static void image_description_ready2(void *user_data, struct wp_image_description_v1 *desc,
                                     uint32_t identity_hi, uint32_t identity_lo)
{
    struct wp_image_description_v1 **ret = user_data;

    TRACE("id=%#x%x\n", identity_hi, identity_lo);

    *ret = desc;
}

static void image_description_ready(void *user_data, struct wp_image_description_v1 *desc, uint32_t identity)
{
    image_description_ready2(user_data, desc, 0, identity);
}

static const struct wp_image_description_v1_listener image_description_listener =
{
    image_description_failed,
    image_description_ready,
    image_description_ready2,
};

static void color_manager_supported_intent(void *data, struct wp_color_manager_v1 *manager, uint32_t intent)
{
}

static void color_manager_supported_feature(void *data, struct wp_color_manager_v1 *manager, uint32_t feature)
{
    struct wp_image_description_v1 *desc;

    TRACE("feature %u\n", feature);

    if (feature == WP_COLOR_MANAGER_V1_FEATURE_WINDOWS_SCRGB && (desc = wp_color_manager_v1_create_windows_scrgb(manager)))
    {
        scrgb_desc = (void *)-1;
        wp_image_description_v1_add_listener(desc, &image_description_listener, &scrgb_desc);
    }
    if (feature == WP_COLOR_MANAGER_V1_FEATURE_WINDOWS_BT2100 && (desc = wp_color_manager_v1_create_windows_bt2100(manager)))
    {
        bt2100_desc = (void *)-1;
        wp_image_description_v1_add_listener(desc, &image_description_listener, &bt2100_desc);
    }
}

static void color_manager_supported_named_tf(void *data, struct wp_color_manager_v1 *manager, uint32_t tf)
{
}

static void color_manager_supported_primaries(void *data, struct wp_color_manager_v1 *manager, uint32_t primaries)
{
}

static void color_manager_done(void *data, struct wp_color_manager_v1 *manager)
{
    color_manager_initialized = TRUE;
}

const struct wp_color_manager_v1_listener color_manager_listener =
{
    color_manager_supported_intent,
    color_manager_supported_feature,
    color_manager_supported_named_tf,
    color_manager_supported_primaries,
    color_manager_done,
};

void color_management_init(void)
{
    while (!color_manager_initialized || scrgb_desc == (void *)-1 || bt2100_desc == (void *)-1)
        wl_display_roundtrip_queue(process_wayland.wl_display, process_wayland.wl_event_queue);

    TRACE("Initialized image descriptors, scRGB %p BT.2100 %p\n", scrgb_desc, bt2100_desc);
}

static void xdg_surface_handle_configure(void *private, struct xdg_surface *xdg_surface,
                                         uint32_t serial)
{
    struct wayland_surface *surface;
    BOOL should_post = FALSE, initial_configure = FALSE;
    struct wayland_win_data *data;
    HWND hwnd = private;

    TRACE("serial=%u\n", serial);

    if (!(data = wayland_win_data_get(hwnd))) return;

    /* Handle this event only if wayland_surface is still associated with
     * the target xdg_surface. */
    if ((surface = data->wayland_surface) && wayland_surface_is_toplevel(surface) &&
        surface->xdg_surface == xdg_surface)
    {
        /* If we have a previously requested config, we have already sent a
         * WM_WAYLAND_CONFIGURE which hasn't been handled yet. In that case,
         * avoid sending another message to reduce message queue traffic. */
        should_post = surface->requested.serial == 0;
        initial_configure = surface->current.serial == 0;
        surface->pending.serial = serial;
        surface->requested = surface->pending;
        memset(&surface->pending, 0, sizeof(surface->pending));
    }

    wayland_win_data_release(data);

    if (should_post) NtUserPostMessage(hwnd, WM_WAYLAND_CONFIGURE, 0, 0);

    /* Flush the window surface in case there is content that we weren't
     * able to flush before due to the lack of the initial configure. */
    if (initial_configure)
    {
        NtUserExposeWindowSurface(hwnd, 0, NULL);
    }
}

static const struct xdg_surface_listener xdg_surface_listener =
{
    xdg_surface_handle_configure
};

static void xdg_toplevel_handle_configure(void *private,
                                          struct xdg_toplevel *xdg_toplevel,
                                          int32_t width, int32_t height,
                                          struct wl_array *states)
{
    struct wayland_surface *surface;
    HWND hwnd = private;
    uint32_t *state;
    enum wayland_surface_config_state config_state = 0;
    struct wayland_win_data *data;
    BOOL activated = FALSE;

    wl_array_for_each(state, states)
    {
        switch(*state)
        {
        case XDG_TOPLEVEL_STATE_MAXIMIZED:
            config_state |= WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;
            break;
        case XDG_TOPLEVEL_STATE_RESIZING:
            config_state |= WAYLAND_SURFACE_CONFIG_STATE_RESIZING;
            break;
        case XDG_TOPLEVEL_STATE_TILED_LEFT:
        case XDG_TOPLEVEL_STATE_TILED_RIGHT:
        case XDG_TOPLEVEL_STATE_TILED_TOP:
        case XDG_TOPLEVEL_STATE_TILED_BOTTOM:
            config_state |= WAYLAND_SURFACE_CONFIG_STATE_TILED;
            break;
        case XDG_TOPLEVEL_STATE_FULLSCREEN:
            config_state |= WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN;
            break;
        case XDG_TOPLEVEL_STATE_ACTIVATED:
            activated = TRUE;
            break;
        default:
            break;
        }
    }

    TRACE("hwnd=%p %dx%d,%#x activated=%d\n", hwnd, width, height, config_state, activated);

    if (!(data = wayland_win_data_get(hwnd))) return;

    if ((surface = data->wayland_surface) && wayland_surface_is_toplevel(surface))
    {
        SetRect(&surface->pending.rect, 0, 0, width, height);
        /* the compositor places a maximized, fullscreen or tiled window itself and need not report it: the last
         * reported zone position no longer proves where the window is (wayland_zone_place) */
        if ((config_state ^ surface->pending.state) & ~WAYLAND_SURFACE_CONFIG_STATE_RESIZING)
            surface->zone_has_reported = surface->zone_following = FALSE;
        surface->pending.state = config_state;
        surface->pending.activated = activated;
    }

    wayland_win_data_release(data);
}

static void xdg_toplevel_handle_close(void *data, struct xdg_toplevel *xdg_toplevel)
{
    NtUserPostMessage((HWND)data, WM_SYSCOMMAND, SC_CLOSE, 0);
}

static const struct xdg_toplevel_listener xdg_toplevel_listener =
{
    xdg_toplevel_handle_configure,
    xdg_toplevel_handle_close
};

/* A toplevel's scale is that of the output it is on by Windows' rule (largest intersection with the window rectangle,
 * a tie keeps the current output: wayland_output_scale_for_rect), not the compositor's preferred scale, which goes by the
 * largest VISIBLE area: a maximized frame whose border overhangs onto a 150% output, with an opaque native client covering
 * it on the 100% one, got 1.5, shrank off that output, got 1.0, and so on (KNOWN_BUGS B208 (b)). The output is chosen
 * again only when the window's top left changed (a move) or it no longer intersects the window: the shell's conversion
 * after a scale change keeps the top left and resizes, and choosing again on that resize could flip a window near the
 * boundary back and forth. A resize across the boundary therefore changes the scale on the next move (Windows judges on
 * a resize too). A window on no output keeps its scale. The compositor's scale is used for other roles, for a window
 * with no scale yet on no output, and for a window on one output
 * only: a live change of that output's scale reaches the window first as the compositor's preferred scale, before the
 * output's own events, and taking it at once keeps a hosted frame's conversion in step (the rule there let it drift).
 * Unless that preferred scale was held while the window intersected two outputs or more: it was chosen by visible area
 * (a restored maximized frame that overhung a 150% output still had 1.5), so the rule decides until a new one arrives.
 * An output's own change (its scale) chooses again from the output events (wayland_surfaces_choose_scale). */
static UINT choose_scale(HWND hwnd, struct wayland_win_data *data, struct wayland_surface *surface)
{
    UINT hint = (UINT)(surface->preferred_scale * 120.0 + 0.5), scale, count;
    const RECT *rect = &data->rects.window;
    uint32_t output_id = surface->scale_output_id;
    BOOL rechoose;

    if (surface->role != WAYLAND_SURFACE_ROLE_TOPLEVEL || rect->right <= rect->left || rect->bottom <= rect->top)
        return hint;
    rechoose = !surface->scale_output_id || rect->left != surface->scale_origin.x || rect->top != surface->scale_origin.y;
    /* on no output (minimized to -32000, or moved off every output) the window keeps its scale, as on Windows; the
     * compositor's hint may be one an overhang left (B208 (b)) */
    if (!(count = wayland_output_scale_for_rect(rect, rechoose, &output_id, &scale)))
        return surface->window.scale > 0 ? 0 : hint;
    /* the output is recorded on one output too: a tie later keeps it, and a resize or restack that keeps the top left
     * asks for no new choice (WAYLAND_WindowPosChanged) */
    surface->scale_output_id = output_id;
    surface->scale_origin.x = rect->left;
    surface->scale_origin.y = rect->top;
    if (count > 1) surface->preferred_scale_overhang = TRUE;
    else if (!surface->preferred_scale_overhang) return hint;
    if (scale != hint) TRACE("hwnd %p window %s: output %u at %u, compositor's %u\n", hwnd, wine_dbgstr_rect(rect),
                             surface->scale_output_id, scale, hint);
    return scale;
}

/* With the waylanddpi switch on, a top-level surface's scale is the effective DPI of the window's monitor, normalized
 * to 96 dpi for 1.0 (120 dpi = 1.25). 0 when win32u has no effective DPI for the window. */
static double wayland_surface_dpi_scale(HWND hwnd)
{
    UINT dpi = NtUserCallHwndParam(hwnd, MDT_EFFECTIVE_DPI, NtUserCallHwndParam_GetWinMonitorDpi);
    return dpi ? dpi / 96.0 : 0;
}

/* Applies the scale chosen for the window (choose_scale, or the effective DPI of the window's monitor with the
 * waylanddpi switch on) if it changed; called for the compositor's preferred scale and when the window moved. */
void wayland_surface_update_scale(HWND hwnd)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;
    UINT scale_fixed;
    double scale;
    BOOL dpi_scale;

    if (!(data = wayland_win_data_get(hwnd))) return;
    if (!(surface = data->wayland_surface))
    {
        wayland_win_data_release(data);
        return;
    }
    dpi_scale = wayland_experimental_dpi() && surface->role == WAYLAND_SURFACE_ROLE_TOPLEVEL;
    if (dpi_scale)
    {
        /* The compositor's preferred scale is not used for a top-level window with the switch on. */
        scale = wayland_surface_dpi_scale(hwnd);
        scale_fixed = (UINT)(scale * 120.0 + 0.5);
    }
    else
    {
        if (surface->preferred_scale <= 0)
        {
            wayland_win_data_release(data);
            return;
        }
        scale_fixed = choose_scale(hwnd, data, surface);
        scale = scale_fixed / 120.0;
    }
    if (!scale_fixed || scale == surface->window.scale)
    {
        wayland_win_data_release(data);
        return;
    }
    TRACE("hwnd=%p scale %lf -> %lf\n", hwnd, surface->window.scale, scale);

    /* The shell converts the placement of every restored window across a scale change from outside (explorer), but it
     * cannot see the restore rectangle of a maximized window of another process (GetWindowPlacement gives it the
     * current rectangle): that one is converted here, on the window's own thread. The switch on does not convert:
     * the DPI scale is not a compositor-driven hint, and the shell is not asked to convert (WM_WAYLAND_SCALE_RESTORE
     * is not posted). */
    if (process_wayland.wex_manager && !dpi_scale && surface->window.scale > 0 && (surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED))
        NtUserPostMessage(hwnd, WM_WAYLAND_SCALE_RESTORE, (WPARAM)(surface->window.scale * 120.0 + 0.5), scale_fixed);

    surface->window.scale = scale;
    if (process_wayland.wex_manager)
    {
        UNICODE_STRING name = RTL_CONSTANT_STRING(WEX_WAYLAND_SCALE_EVENT_MESSAGE);
        NtUserSetProp(hwnd, WEX_WAYLAND_SCALE_PROP, (HANDLE)(ULONG_PTR)scale_fixed);
        if (!wex_scale_message) wex_scale_message = NtUserRegisterWindowMessage(&name);
        if (wex_scale_message) NtUserPostMessage(hwnd, wex_scale_message, scale_fixed, 0);
        /* The shell converts one window's size for its own surface's scale (a window moved to an output of another
         * scale tells nobody else): report it to the taskbar window, with the window in lparam. */
        if (wex_scale_message)
        {
            UNICODE_STRING tray_class = RTL_CONSTANT_STRING(u"Shell_TrayWnd");
            HWND tray = NtUserFindWindowEx(NULL, NULL, &tray_class, NULL, 0);
            if (tray && tray != hwnd) NtUserPostMessage(tray, wex_scale_message, scale_fixed, (LPARAM)hwnd);
        }
        NtUserPostMessage(hwnd, WM_WAYLAND_WEX_UPDATE, SWP_FRAMECHANGED | SWP_NOZORDER, 0);
        surface->wex_host_attempted = FALSE;
    }

    /* the subsurface rect has changed */
    if (surface->role == WAYLAND_SURFACE_ROLE_SUBSURFACE)
    {
        surface->processing.serial = 1;
        surface->processing.processed = TRUE;
    }

    wayland_win_data_release(data);

    /* Reattach the client surfaces as their rects have changed. Not under win_data_mutex: update_client_surfaces takes
     * win32u's surfaces_lock, and a thread that holds that lock calls the driver's client surface update, which takes
     * win_data_mutex (B290: the two orders deadlocked a window creating an owned popup while the scale arrived). */
    update_client_surfaces(hwnd);

    NtUserExposeWindowSurface(hwnd, 0, NULL);
}

void wp_fractional_scale_handle_scale(void* user_data,
                                      struct wp_fractional_scale_v1 *fractional_scale_v1,
                                      uint32_t scale_fixed)
{
    struct wayland_win_data *data;
    HWND hwnd = user_data;

    TRACE("hwnd=%p scale=%lf\n", hwnd, scale_fixed / 120.0);

    if (!(data = wayland_win_data_get(hwnd))) return;
    if (data->wayland_surface)
    {
        data->wayland_surface->preferred_scale = scale_fixed / 120.0;
        data->wayland_surface->preferred_scale_overhang = FALSE;   /* choose_scale sets it again on two outputs */
    }
    wayland_win_data_release(data);
    wayland_surface_update_scale(hwnd);
}

static const struct wp_fractional_scale_v1_listener wp_fractional_scale_listener =
{
    wp_fractional_scale_handle_scale
};

/**********************************************************************
 *          wayland_surface_create
 *
 * Creates a role-less wayland surface.
 */
struct wayland_surface *wayland_surface_create(HWND hwnd)
{
    struct wayland_surface *surface;

    wayland_secure_exclusive();  /* only on the secure desktop */

    surface = calloc(1, sizeof(*surface));
    if (!surface)
    {
        ERR("Failed to allocate space for Wayland surface\n");
        goto err;
    }

    TRACE("surface=%p\n", surface);

    surface->hwnd = hwnd;
    surface->wl_surface = wl_compositor_create_surface(process_wayland.wl_compositor);
    if (!surface->wl_surface)
    {
        ERR("Failed to create wl_surface Wayland surface\n");
        goto err;
    }
    wl_surface_set_user_data(surface->wl_surface, hwnd);

    surface->wp_viewport =
        wp_viewporter_get_viewport(process_wayland.wp_viewporter,
                                   surface->wl_surface);
    if (!surface->wp_viewport)
    {
        ERR("Failed to create wp_viewport Wayland surface\n");
        goto err;
    }
    if (process_wayland.wp_alpha_modifier_v1)
    {
        COLORREF key;
        DWORD flags;
        BYTE alpha;

        surface->wp_alpha_modifier_surface_v1 =
            wp_alpha_modifier_v1_get_surface(process_wayland.wp_alpha_modifier_v1, surface->wl_surface);

        if (!NtUserGetLayeredWindowAttributes(hwnd, &key, &alpha, &flags)) flags = 0;
        wayland_surface_set_opacity(surface, alpha, flags);
    }

    surface->window.scale = 1.0;

    return surface;

err:
    if (surface) wayland_surface_destroy(surface);
    return NULL;
}

/**********************************************************************
 *          wayland_surface_destroy
 *
 * Destroys a wayland surface.
 */
void wayland_surface_destroy(struct wayland_surface *surface)
{
    pthread_mutex_lock(&process_wayland.pointer.mutex);
    if (process_wayland.pointer.focused_hwnd == surface->hwnd)
    {
        process_wayland.pointer.focused_hwnd = NULL;
        process_wayland.pointer.enter_serial = 0;
    }
    if (process_wayland.pointer.constraint_hwnd == surface->hwnd)
        wayland_pointer_clear_constraint();
    pthread_mutex_unlock(&process_wayland.pointer.mutex);

    pthread_mutex_lock(&process_wayland.keyboard.mutex);
    if (process_wayland.keyboard.focused_hwnd == surface->hwnd)
        process_wayland.keyboard.focused_hwnd = NULL;
    pthread_mutex_unlock(&process_wayland.keyboard.mutex);

    pthread_mutex_lock(&process_wayland.text_input.mutex);
    if (process_wayland.text_input.focused_hwnd == surface->hwnd)
        process_wayland.text_input.focused_hwnd = NULL;
    pthread_mutex_unlock(&process_wayland.text_input.mutex);

    wayland_surface_clear_role(surface);

    if (surface->wp_alpha_modifier_surface_v1)
    {
        wp_alpha_modifier_surface_v1_destroy(surface->wp_alpha_modifier_surface_v1);
        surface->wp_alpha_modifier_surface_v1 = NULL;
    }

    if (surface->wp_viewport)
    {
        wp_viewport_destroy(surface->wp_viewport);
        surface->wp_viewport = NULL;
    }

    free(surface->sub_stack);
    surface->sub_stack = NULL;
    surface->sub_stack_count = 0;

    if (surface->wl_surface)
    {
        wayland_layers_detach(surface->wl_surface);
        wl_surface_destroy(surface->wl_surface);
        surface->wl_surface = NULL;
    }

    if (surface->big_icon_buffer)
    {
        wayland_shm_buffer_unref(surface->big_icon_buffer);
        surface->big_icon_buffer = NULL;
    }

    if (surface->small_icon_buffer)
    {
        wayland_shm_buffer_unref(surface->small_icon_buffer);
        surface->small_icon_buffer = NULL;
    }

    wl_display_flush(process_wayland.wl_display);

    free(surface);
}

static void wayland_surface_init_fractional_scale(struct wayland_surface *surface,
                                                  double initial_scale)
{
    surface->window.scale = initial_scale;
    if (process_wayland.wex_manager)
    {
        NtUserSetProp(surface->hwnd, WEX_WAYLAND_SCALE_PROP,
                      (HANDLE)(ULONG_PTR)(unsigned int)(initial_scale * 120 + 0.5));
        /* the scale the window's placement is in, until the shell converts it (wexshell's scale_window); a surface
         * made again for the same window (its frame changed) keeps what the shell last converted to */
        if (!NtUserGetProp(surface->hwnd, WEX_WAYLAND_PLACEMENT_SCALE_PROP))
            NtUserSetProp(surface->hwnd, WEX_WAYLAND_PLACEMENT_SCALE_PROP, (HANDLE)(ULONG_PTR)(unsigned int)(initial_scale * 120 + 0.5));
        if (!NtUserGetProp(surface->hwnd, WEX_WAYLAND_PLACED_SCALE_PROP))
            NtUserSetProp(surface->hwnd, WEX_WAYLAND_PLACED_SCALE_PROP, (HANDLE)(ULONG_PTR)(unsigned int)(initial_scale * 120 + 0.5));
    }

    if (!process_wayland.wp_fractional_scale_manager_v1) return;

    surface->wp_fractional_scale_v1 =
        wp_fractional_scale_manager_v1_get_fractional_scale(
            process_wayland.wp_fractional_scale_manager_v1,
            surface->wl_surface);
    if (!surface->wp_fractional_scale_v1)
    {
        ERR("Failed to create wp_fractional_scale_v1\n");
        return;
    }
    wp_fractional_scale_v1_add_listener(
        surface->wp_fractional_scale_v1,
        &wp_fractional_scale_listener,
        surface->hwnd);
}

/**********************************************************************
 *          wayland_surface_make_toplevel
 *
 * Gives the toplevel role to a plain wayland surface.
 */
void wayland_surface_make_toplevel(struct wayland_surface *surface)
{
    WCHAR text[1024];
    double initial_scale = 1.0;

    TRACE("surface=%p\n", surface);

    assert(!surface->role || surface->role == WAYLAND_SURFACE_ROLE_TOPLEVEL);
    if (surface->xdg_surface && surface->xdg_toplevel) return;

    wayland_surface_clear_role(surface);
    surface->role = WAYLAND_SURFACE_ROLE_TOPLEVEL;

    surface->xdg_surface =
        xdg_wm_base_get_xdg_surface(process_wayland.xdg_wm_base, surface->wl_surface);
    if (!surface->xdg_surface) goto err;
    xdg_surface_add_listener(surface->xdg_surface, &xdg_surface_listener, surface->hwnd);

    surface->xdg_toplevel = xdg_surface_get_toplevel(surface->xdg_surface);
    if (!surface->xdg_toplevel) goto err;
    xdg_toplevel_add_listener(surface->xdg_toplevel, &xdg_toplevel_listener, surface->hwnd);

    if (process_name)
        xdg_toplevel_set_app_id(surface->xdg_toplevel, process_name);

    if (!NtUserInternalGetWindowText(surface->hwnd, text, ARRAY_SIZE(text)))
        text[0] = 0;
    wayland_surface_set_title(surface, text);

    wayland_surface_assign_icon(surface);

    /* The initial scale is 1.0, unless the waylanddpi switch is on: a top-level surface's scale is then the effective
     * DPI of the window's monitor (120 dpi = 1.25). */
    if (wayland_experimental_dpi())
    {
        double dpi_scale = wayland_surface_dpi_scale(surface->hwnd);
        if (dpi_scale > 0) initial_scale = dpi_scale;
    }
    wayland_surface_init_fractional_scale(surface, initial_scale);
    wayland_zone_create_item(surface);
    wayland_zone_place(surface);
    wayland_wex_create(surface);

    wl_surface_commit(surface->wl_surface);
    wl_display_flush(process_wayland.wl_display);

    return;

err:
    wayland_surface_clear_role(surface);
    ERR("Failed to assign toplevel role to wayland surface\n");
}

/**********************************************************************
 *          wayland_surface_make_subsurface
 *
 * Gives the subsurface role to a plain wayland surface.
 */
void wayland_surface_make_subsurface(struct wayland_surface *surface,
                                     struct wayland_surface *owner)
{
    assert(!surface->role || surface->role == WAYLAND_SURFACE_ROLE_SUBSURFACE);
    if (surface->wl_subsurface && surface->owner_hwnd == owner->hwnd) return;

    wayland_surface_clear_role(surface);
    surface->role = WAYLAND_SURFACE_ROLE_SUBSURFACE;

    TRACE("surface=%p owner=%p\n", surface, owner);

    surface->wl_subsurface =
        wl_subcompositor_get_subsurface(process_wayland.wl_subcompositor,
                                        surface->wl_surface,
                                        owner->wl_surface);
    if (!surface->wl_subsurface)
    {
        ERR("Failed to create client wl_subsurface\n");
        goto err;
    }

    wayland_surface_init_fractional_scale(surface, owner->window.scale);

    surface->role = WAYLAND_SURFACE_ROLE_SUBSURFACE;
    surface->owner_hwnd = owner->hwnd;
    owner->sub_stack_count = 0;   /* a new subsurface starts on top: place the stack again */
    wayland_stack_changed();

    /* Present contents independently of the owner surface. */
    wl_subsurface_set_desync(surface->wl_subsurface);

    wl_display_flush(process_wayland.wl_display);

    return;

err:
    wayland_surface_clear_role(surface);
    ERR("Failed to assign subsurface role to wayland surface\n");
}

/**********************************************************************
 *          wayland_surface_clear_role
 *
 * Clears the role related Wayland objects of a Wayland surface, making it a
 * plain surface again. We can later assign the same role (but not a
 * different one!) to the surface.
 */
void wayland_surface_clear_role(struct wayland_surface *surface)
{
    TRACE("surface=%p\n", surface);

    /* some objects are shared between several roles */

    if (surface->wp_fractional_scale_v1)
    {
        wp_fractional_scale_v1_destroy(surface->wp_fractional_scale_v1);
        surface->wp_fractional_scale_v1 = NULL;
    }

    switch (surface->role)
    {
    case WAYLAND_SURFACE_ROLE_NONE:
        break;

    case WAYLAND_SURFACE_ROLE_TOPLEVEL:
        if (surface->wex_window)
        {
            wayland_wex_destroy(surface);
        }
        if (surface->zone_item)
        {
            xx_zone_item_v1_destroy(surface->zone_item);
            surface->zone_item = NULL;
        }
        if (surface->xdg_toplevel_icon)
        {
            xdg_toplevel_icon_manager_v1_set_icon(
                process_wayland.xdg_toplevel_icon_manager_v1,
                surface->xdg_toplevel, NULL);
            xdg_toplevel_icon_v1_destroy(surface->xdg_toplevel_icon);
            surface->xdg_toplevel_icon = NULL;
        }

        if (surface->xdg_toplevel)
        {
            xdg_toplevel_destroy(surface->xdg_toplevel);
            surface->xdg_toplevel = NULL;
        }

        if (surface->xdg_surface)
        {
            xdg_surface_destroy(surface->xdg_surface);
            surface->xdg_surface = NULL;
        }
        break;

    case WAYLAND_SURFACE_ROLE_SUBSURFACE:
        if (surface->wl_subsurface)
        {
            wl_subsurface_destroy(surface->wl_subsurface);
            surface->wl_subsurface = NULL;
            wayland_stack_changed();
        }

        surface->owner_hwnd = NULL;
        break;
    }

    memset(&surface->pending, 0, sizeof(surface->pending));
    memset(&surface->requested, 0, sizeof(surface->requested));
    memset(&surface->processing, 0, sizeof(surface->processing));
    memset(&surface->current, 0, sizeof(surface->current));
    surface->state_asked = FALSE;

    /* Ensure no buffer is attached, otherwise future role assignments may fail. */
    wl_surface_attach(surface->wl_surface, NULL, 0, 0);
    wl_surface_commit(surface->wl_surface);

    surface->content_width = 0;
    surface->content_height = 0;

    wl_display_flush(process_wayland.wl_display);
}

/**********************************************************************
 *          wayland_surface_attach_shm
 *
 * Attaches a SHM buffer to a wayland surface.
 *
 * The buffer is marked as unavailable until committed and subsequently
 * released by the compositor.
 */
void wayland_surface_attach_shm(struct wayland_surface *surface,
                                struct wayland_shm_buffer *shm_buffer,
                                HRGN surface_damage_region)
{
    RGNDATA *surface_damage;
    int win_width, win_height;

    TRACE("surface=%p shm_buffer=%p (%dx%d)\n",
          surface, shm_buffer, shm_buffer->width, shm_buffer->height);

    shm_buffer->busy = TRUE;
    wayland_shm_buffer_ref(shm_buffer);

    wl_surface_attach(surface->wl_surface, shm_buffer->wl_buffer, 0, 0);

    /* Add surface damage, i.e., which parts of the surface have changed since
     * the last surface commit. Note that this is different from the buffer
     * damage region. */
    surface_damage = get_region_data(surface_damage_region);
    if (surface_damage)
    {
        RECT *rgn_rect = (RECT *)surface_damage->Buffer;
        RECT *rgn_rect_end = rgn_rect + surface_damage->rdh.nCount;

        for (;rgn_rect < rgn_rect_end; rgn_rect++)
        {
            wl_surface_damage_buffer(surface->wl_surface,
                                     rgn_rect->left, rgn_rect->top,
                                     rgn_rect->right - rgn_rect->left,
                                     rgn_rect->bottom - rgn_rect->top);
        }
        free(surface_damage);
    }

    win_width = surface->window.rect.right - surface->window.rect.left;
    win_height = surface->window.rect.bottom - surface->window.rect.top;

    /* It is an error to specify a wp_viewporter source rectangle that
     * is partially or completely outside of the wl_buffe.
     * 0 is also an invalid width / height value so use 1x1 instead.
     */
    win_width = max(1, min(win_width, shm_buffer->width));
    win_height = max(1, min(win_height, shm_buffer->height));

    wp_viewport_set_source(surface->wp_viewport, 0, 0,
                           wl_fixed_from_int(win_width),
                           wl_fixed_from_int(win_height));

    surface->content_width = win_width;
    surface->content_height = win_height;
}

/**********************************************************************
 *          wayland_surface_ack_current
 *
 * Acknowledges the current config, unless it is one that was applied again.
 */
void wayland_surface_ack_current(struct wayland_surface *surface)
{
    if (surface->current.acked) return;
    xdg_surface_ack_configure(surface->xdg_surface, surface->current.serial);
    surface->current.acked = TRUE;
}

/**********************************************************************
 *          wayland_surface_config_is_compatible
 *
 * Checks whether a wayland_surface_config object is compatible with the
 * the provided arguments.
 */
BOOL wayland_surface_config_is_compatible(struct wayland_surface_config *conf, RECT rect,
                                          enum wayland_surface_config_state state)
{
    static enum wayland_surface_config_state mask =
        WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;

    /* The fullscreen state requires a size smaller or equal to the configured
     * size. If we have a larger size, we can use surface geometry during
     * surface reconfiguration to provide the smaller size, so we are always
     * compatible with a fullscreen state.
     * NOTE: Fullscreen combined with maximized is the same as fullscreen. */
    if (conf->state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)
        return TRUE;

    /* We require the same state. */
    if ((state & mask) != (conf->state & mask)) return FALSE;

    /* The maximized state requires the configured size. During surface
     * reconfiguration we can use surface geometry to provide smaller areas
     * from larger sizes, so only smaller sizes are incompatible. */
    if ((conf->state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
        (rect.right - rect.left < conf->rect.right - conf->rect.left ||
         rect.bottom - rect.top < conf->rect.bottom - conf->rect.top))
    {
        return FALSE;
    }

    return TRUE;
}

/**********************************************************************
 *          wayland_surface_get_rect_in_monitor
 *
 * Gets the largest rectangle within a surface's window (in window coordinates)
 * that is visible in a monitor.
 */
static void wayland_surface_get_rect_in_monitor(struct wayland_surface *surface,
                                                RECT *rect)
{
    HMONITOR hmonitor;
    MONITORINFO mi;
    UINT context;
    BOOL ret;

    mi.cbSize = sizeof(mi);
    /* the window's rectangle is in raw pixels, the thread's own coordinates can be scaled */
    context = NtUserSetThreadDpiAwarenessContext(NTUSER_DPI_PER_MONITOR_AWARE);
    ret = (hmonitor = NtUserMonitorFromRect(&surface->window.rect, 0)) &&
          NtUserGetMonitorInfo(hmonitor, (MONITORINFO *)&mi);
    NtUserSetThreadDpiAwarenessContext(context);
    if (!ret)
    {
        SetRectEmpty(rect);
        return;
    }

    intersect_rect(rect, &mi.rcMonitor, &surface->window.rect);
    OffsetRect(rect, -surface->window.rect.left, -surface->window.rect.top);
}

/**********************************************************************
 *          wayland_surface_reconfigure_geometry
 *
 * Sets the xdg_surface geometry
 */
static void wayland_surface_reconfigure_geometry(struct wayland_surface *surface, RECT rect)
{
    /* If the window size is bigger than the current state accepts, use the
     * largest visible (from Windows' perspective) subregion of the window. */
    if ((surface->current.state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED |
                                   WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)) &&
        (rect.right - rect.left > surface->current.rect.right - surface->current.rect.left ||
         rect.bottom - rect.top > surface->current.rect.bottom - surface->current.rect.top))
    {
        wayland_surface_get_rect_in_monitor(surface, &rect);

        rect = map_rect_to_surface(surface, rect);

        /* If the window rect in the monitor is smaller than required,
         * fall back to an appropriately sized rect at the top-left. */
        if ((surface->current.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
            !(surface->current.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
            (rect.right - rect.left < surface->current.rect.right - surface->current.rect.left ||
             rect.bottom - rect.top < surface->current.rect.bottom - surface->current.rect.top))
        {
            SetRect(&rect, 0, 0, surface->current.rect.right - surface->current.rect.left,
                    surface->current.rect.bottom - surface->current.rect.top);
        }
        else
        {
            rect.right = min(rect.right, rect.left + surface->current.rect.right - surface->current.rect.left);
            rect.bottom = min(rect.bottom, rect.top + surface->current.rect.bottom - surface->current.rect.top);
        }
        TRACE("Window is too large for Wayland state, using subregion\n");
    }
    else
    {
        OffsetRect(&rect, -rect.left, -rect.top);
    }

    TRACE("hwnd=%p geometry=%s\n", surface->hwnd, wine_dbgstr_rect(&rect));

    if (!IsRectEmpty(&rect))
    {
        int width = rect.right - rect.left, height = rect.bottom - rect.top;
        xdg_surface_set_window_geometry(surface->xdg_surface,
                                        rect.left, rect.top,
                                        width, height);
        surface->window_geometry_offset.x = rect.left;
        surface->window_geometry_offset.y = rect.top;
        if (surface->window.resizeable)
        {
            xdg_toplevel_set_min_size(surface->xdg_toplevel, 0, 0);
            xdg_toplevel_set_max_size(surface->xdg_toplevel, 0, 0);
        }
        else
        {
            xdg_toplevel_set_min_size(surface->xdg_toplevel, width, height);
            xdg_toplevel_set_max_size(surface->xdg_toplevel, width, height);
        }
    }
}

/**********************************************************************
 *          wayland_surface_reconfigure_size
 *
 * Sets the surface size with viewporter
 */
static void wayland_surface_reconfigure_size(struct wayland_surface *surface,
                                             int width, int height)
{
    TRACE("hwnd=%p size=%dx%d\n", surface->hwnd, width, height);

    if (width != 0 && height != 0)
        wp_viewport_set_destination(surface->wp_viewport, width, height);
    else
        wp_viewport_set_destination(surface->wp_viewport, -1, -1);
}

struct subsurface_stack
{
    HWND toplevel;
    struct wl_surface *parent;     /* the toplevel's surface: its layers are subsurfaces of it */
    struct wayland_subsurface_entry *entries;
    UINT count, size;
};

static void subsurface_stack_add(struct subsurface_stack *stack, struct wl_surface *wl_surface,
                                 struct wl_subsurface *wl_subsurface)
{
    if (stack->count == stack->size)
    {
        UINT size = stack->size ? stack->size * 2 : 8;
        struct wayland_subsurface_entry *entries = realloc(stack->entries, size * sizeof(*entries));
        if (!entries) return;
        stack->entries = entries;
        stack->size = size;
    }
    stack->entries[stack->count].wl_surface = wl_surface;
    stack->entries[stack->count].wl_subsurface = wl_subsurface;
    stack->count++;
}

/* the window at first and the windows below it with the same parent, or with children all windows inside of it; topmost first, ending
 * with HWND_BOTTOM */
static HWND *list_windows_from(HWND first, BOOL children)
{
    ULONG count = 32;
    NTSTATUS status;
    HWND *list;

    for (;;)
    {
        if (!(list = malloc(count * sizeof(*list)))) return NULL;
        status = NtUserBuildHwndList(0, first, children, TRUE, 0, count, list, &count);
        if (!status) return list;
        free(list);
        if (status != STATUS_BUFFER_TOO_SMALL) return NULL;
    }
}

static HWND *list_siblings_from(HWND first)
{
    return list_windows_from(first, FALSE);
}

static void subsurface_stack_add_layer(void *context, struct wl_surface *wl_surface, struct wl_subsurface *wl_subsurface)
{
    subsurface_stack_add(context, wl_surface, wl_subsurface);
}

static void subsurface_stack_add_client(struct subsurface_stack *stack, HWND hwnd)
{
    struct wayland_win_data *data;
    struct wayland_client_surface *client;

    if (!(data = wayland_win_data_get(hwnd))) return;
    if ((client = data->client_surface) && client->wl_subsurface && client->toplevel == stack->toplevel)
        subsurface_stack_add(stack, client->wl_surface, client->wl_subsurface);
    wayland_win_data_release(data);
    /* the DirectComposition layers of the window follow its client surface, as wayland_layer_commit placed them (BINT-22) */
    wayland_layers_stack(hwnd, stack->parent, subsurface_stack_add_layer, stack);
}

/* the client surfaces of the descendants of parent in Win32 paint order: a window, then its own children, above the
 * sibling below it */
static void subsurface_stack_add_children(struct subsurface_stack *stack, HWND parent)
{
    HWND first, *list;
    UINT i, count;

    if (!(first = NtUserGetWindowRelative(parent, GW_CHILD))) return;
    if (!(list = list_siblings_from(first))) return;
    for (count = 0; list[count] != HWND_BOTTOM; count++) {}
    for (i = count; i; i--)
    {
        subsurface_stack_add_client(stack, list[i - 1]);
        subsurface_stack_add_children(stack, list[i - 1]);
    }
    free(list);
}

/* Counts what can change the order or the set of the subsurfaces of any window of the process: a window that is placed,
 * shown, given another parent or destroyed, and a subsurface that is made or goes. A frame that finds the number it has seen
 * need not ask the wineserver for the windows and their order: that was 40 requests for each present. */
static LONG stack_generation = 1;

void wayland_stack_changed(void)
{
    InterlockedIncrement(&stack_generation);
}

/**********************************************************************
 *          wayland_surface_restack_subsurfaces
 *
 * Orders the subsurfaces of a toplevel surface as Win32 stacks the windows they show: the toplevel's own client
 * surface, then its child windows' client surfaces in the child windows' z-order (a window below its own children,
 * above the sibling below it), then the owned popups that are subsurfaces of it in the top-level z-order. Each one is
 * placed above the previous one. The compositor is asked only when the order or the set of subsurfaces differs from
 * what it was last asked for: a subsurface placed directly above its parent on every update (as every one used to be)
 * ends up below any sibling that was placed before it, whatever the Win32 order.
 */
void wayland_surface_restack_subsurfaces(struct wayland_surface *surface)
{
    struct subsurface_stack stack = {.toplevel = surface->hwnd, .parent = surface->wl_surface};
    struct wl_surface *prev;
    LONG generation = ReadAcquire(&stack_generation);   /* before the windows are read */
    HWND *list;
    UINT i, count;

    if (surface->sub_stack_generation == generation) return;
    surface->sub_stack_generation = generation;

    subsurface_stack_add_client(&stack, surface->hwnd);
    subsurface_stack_add_children(&stack, surface->hwnd);

    if ((list = list_siblings_from(NtUserGetWindowRelative(NtUserGetDesktopWindow(), GW_CHILD))))
    {
        for (count = 0; list[count] != HWND_BOTTOM; count++) {}
        for (i = count; i; i--)
        {
            struct wayland_win_data *data;
            struct wayland_surface *popup;

            if (list[i - 1] == surface->hwnd || NtUserGetWindowRelative(list[i - 1], GW_OWNER) != surface->hwnd) continue;
            if (!(data = wayland_win_data_get(list[i - 1]))) continue;
            if ((popup = data->wayland_surface) && popup->role == WAYLAND_SURFACE_ROLE_SUBSURFACE &&
                popup->wl_subsurface && popup->owner_hwnd == surface->hwnd)
                subsurface_stack_add(&stack, popup->wl_surface, popup->wl_subsurface);
            wayland_win_data_release(data);
        }
        free(list);
    }

    if (stack.count == surface->sub_stack_count &&
        (!stack.count || !memcmp(stack.entries, surface->sub_stack, stack.count * sizeof(*stack.entries))))
    {
        free(stack.entries);
        return;
    }

    TRACE("hwnd=%p %u subsurfaces\n", surface->hwnd, stack.count);
    for (i = 0; i < stack.count; i++) TRACE("  %u: %p\n", i, stack.entries[i].wl_surface);
    prev = surface->wl_surface;
    for (i = 0; i < stack.count; i++)
    {
        wl_subsurface_place_above(stack.entries[i].wl_subsurface, prev);
        prev = stack.entries[i].wl_surface;
    }
    free(surface->sub_stack);
    surface->sub_stack = stack.entries;
    surface->sub_stack_count = stack.count;
}

/**********************************************************************
 *          wayland_surface_reconfigure_client
 *
 * Reconfigures the subsurface covering the client area.
 */
static void wayland_surface_reconfigure_client(struct wayland_surface *surface,
                                               struct wayland_client_surface *client,
                                               const RECT *client_rect)
{
    RECT rect = client_rect ? *client_rect : client->rect;

    /* The offset of the client area origin relatively to the window origin. */
    rect = map_rect_to_surface(surface, rect);

    TRACE("hwnd=%p rect=%s\n", surface->hwnd, wine_dbgstr_rect(&rect));

    if (client->wl_subsurface)
    {
        wl_subsurface_set_position(client->wl_subsurface, rect.left, rect.top);
        wayland_surface_restack_subsurfaces(surface);
    }

    if (rect.left != rect.right && rect.top != rect.bottom)
        wp_viewport_set_destination(client->wp_viewport, rect.right - rect.left, rect.bottom - rect.top);
    else /* We can't have a 0x0 destination, use 1x1 instead. */
        wp_viewport_set_destination(client->wp_viewport, 1, 1);

    client->rect = *client_rect;
}

/**********************************************************************
 *          wayland_surface_reconfigure_xdg
 *
 * Reconfigures the xdg surface as needed to match the latest requested
 * state.
 */
static BOOL wayland_surface_reconfigure_xdg(struct wayland_surface *surface, RECT rect)
{
    struct wayland_window_config *window = &surface->window;

    /* Acknowledge any compatible processed config. */
    if (surface->processing.serial && surface->processing.processed &&
        wayland_surface_config_is_compatible(&surface->processing, rect,
                                             window->state))
    {
        surface->current = surface->processing;
        memset(&surface->processing, 0, sizeof(surface->processing));
        wayland_surface_ack_current(surface);
    }
    /* If this is the initial configure, and we have a compatible requested
     * config, use that, in order to draw windows that don't go through the
     * message loop (e.g., some splash screens). Not while the window's thread
     * processes an earlier one: that would be acknowledged after this one,
     * which is a protocol error and ends the program. */
    else if (!surface->current.serial && !surface->processing.serial && surface->requested.serial &&
             wayland_surface_config_is_compatible(&surface->requested, rect,
                                                  window->state))
    {
        surface->current = surface->requested;
        memset(&surface->requested, 0, sizeof(surface->requested));
        surface->state_asked = FALSE;
        wayland_surface_ack_current(surface);
    }
    else if (!surface->current.serial ||
             !wayland_surface_config_is_compatible(&surface->current, rect,
                                                   window->state))
    {
        return FALSE;
    }

    wayland_surface_reconfigure_geometry(surface, rect);

    return TRUE;
}

/**********************************************************************
 *          wayland_surface_reconfigure_subsurface
 *
 * Reconfigures the subsurface as needed to match the latest requested
 * state.
 */
static void wayland_surface_reconfigure_subsurface(struct wayland_surface *surface)
{
    struct wayland_win_data *owner_data;
    struct wayland_surface *owner_surface;

    if (!surface->processing.serial || !surface->processing.processed) return;
    if (!(owner_data = wayland_win_data_get(surface->owner_hwnd))) return;

    if ((owner_surface = owner_data->wayland_surface))
    {
        RECT rect = surface->window.rect;

        OffsetRect(&rect, -owner_surface->window.rect.left, -owner_surface->window.rect.top);
        rect = map_rect_to_surface(surface, rect);

        TRACE("hwnd=%p rect=%s\n", surface->hwnd, wine_dbgstr_rect(&rect));

        wl_subsurface_set_position(surface->wl_subsurface, rect.left, rect.top);
        wayland_surface_restack_subsurfaces(owner_surface);
        wl_surface_commit(owner_surface->wl_surface);

        memset(&surface->processing, 0, sizeof(surface->processing));
    }

    wayland_win_data_release(owner_data);
}

/**********************************************************************
 *          wayland_surface_reconfigure
 *
 * Reconfigures the wayland surface as needed to match the latest requested
 * state.
 */
BOOL wayland_surface_reconfigure(struct wayland_surface *surface)
{
    struct wayland_window_config *window = &surface->window;
    RECT rect = map_rect_to_surface(surface, surface->window.rect);

    TRACE("hwnd=%p window=%s,%#x processing=%s,%#x current=%s,%#x\n",
          surface->hwnd, wine_dbgstr_rect(&rect), window->state,
          wine_dbgstr_rect(&surface->processing.rect), surface->processing.state,
          wine_dbgstr_rect(&surface->current.rect), surface->current.state);

    switch (surface->role)
    {
    case WAYLAND_SURFACE_ROLE_NONE:
        break;
    case WAYLAND_SURFACE_ROLE_TOPLEVEL:
        if (!surface->xdg_surface) break; /* surface role has been cleared */
        if (!wayland_surface_reconfigure_xdg(surface, rect)) return FALSE;
        wayland_zone_place(surface);
        break;
    case WAYLAND_SURFACE_ROLE_SUBSURFACE:
        if (!surface->wl_subsurface) break; /* surface role has been cleared */
        wayland_surface_reconfigure_subsurface(surface);
        break;
    }

    wayland_surface_reconfigure_size(surface, rect.right - rect.left, rect.bottom - rect.top);

    return TRUE;
}

/**********************************************************************
 *          wayland_shm_buffer_ref
 *
 * Increases the reference count of a SHM buffer.
 */
void wayland_shm_buffer_ref(struct wayland_shm_buffer *shm_buffer)
{
    InterlockedIncrement(&shm_buffer->ref);
}

/**********************************************************************
 *          wayland_shm_buffer_unref
 *
 * Decreases the reference count of a SHM buffer (and may destroy it).
 */
void wayland_shm_buffer_unref(struct wayland_shm_buffer *shm_buffer)
{
    if (InterlockedDecrement(&shm_buffer->ref) > 0) return;

    TRACE("destroying %p map=%p\n", shm_buffer, shm_buffer->map_data);

    if (shm_buffer->wl_buffer)
        wl_buffer_destroy(shm_buffer->wl_buffer);
    if (shm_buffer->map_data)
        NtUnmapViewOfSection(GetCurrentProcess(), shm_buffer->map_data);
    if (shm_buffer->damage_region)
        NtGdiDeleteObjectApp(shm_buffer->damage_region);

    free(shm_buffer);
}

/**********************************************************************
 *          wayland_shm_buffer_create
 *
 * Creates a SHM buffer with the specified width, height and format.
 */
struct wayland_shm_buffer *wayland_shm_buffer_create(int width, int height,
                                                     enum wl_shm_format format)
{
    struct wayland_shm_buffer *shm_buffer = NULL;
    HANDLE handle = 0;
    int fd = -1;
    SIZE_T view_size = 0;
    LARGE_INTEGER section_size;
    NTSTATUS status;
    struct wl_shm_pool *pool;
    int stride, size;

    stride = width * WINEWAYLAND_BYTES_PER_PIXEL;
    size = stride * height;
    if (size == 0)
    {
        ERR("Invalid shm_buffer size %dx%d\n", width, height);
        goto err;
    }

    shm_buffer = calloc(1, sizeof(*shm_buffer));
    if (!shm_buffer)
    {
        ERR("Failed to allocate space for SHM buffer\n");
        goto err;
    }

    TRACE("%p %dx%d format=%d size=%d\n", shm_buffer, width, height, format, size);

    shm_buffer->ref = 1;
    shm_buffer->width = width;
    shm_buffer->height = height;
    shm_buffer->format = format;
    shm_buffer->map_size = size;

    shm_buffer->damage_region = NtGdiCreateRectRgn(0, 0, width, height);
    if (!shm_buffer->damage_region)
    {
        ERR("Failed to create buffer damage region\n");
        goto err;
    }

    section_size.QuadPart = size;
    status = NtCreateSection(&handle,
                             GENERIC_READ | SECTION_MAP_READ | SECTION_MAP_WRITE,
                             NULL, &section_size, PAGE_READWRITE, SEC_COMMIT, 0);
    if (status)
    {
        ERR("Failed to create SHM section status=0x%x\n", status);
        goto err;
    }

    status = NtMapViewOfSection(handle, GetCurrentProcess(),
                                (PVOID)&shm_buffer->map_data, 0, 0, NULL,
                                &view_size, ViewUnmap, 0, PAGE_READWRITE);
    if (status)
    {
        shm_buffer->map_data = NULL;
        ERR("Failed to create map SHM handle status=0x%x\n", status);
        goto err;
    }

    status = wine_server_handle_to_fd(handle, FILE_READ_DATA, &fd, NULL);
    if (status)
    {
        ERR("Failed to get fd from SHM handle status=0x%x\n", status);
        goto err;
    }

    pool = wl_shm_create_pool(process_wayland.wl_shm, fd, size);
    if (!pool)
    {
        ERR("Failed to create SHM pool fd=%d size=%d\n", fd, size);
        goto err;
    }
    shm_buffer->wl_buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
                                                      stride, format);
    wl_shm_pool_destroy(pool);
    if (!shm_buffer->wl_buffer)
    {
        ERR("Failed to create SHM buffer %dx%d\n", width, height);
        goto err;
    }

    close(fd);
    NtClose(handle);

    TRACE("=> map=%p\n", shm_buffer->map_data);

    return shm_buffer;

err:
    if (fd >= 0) close(fd);
    if (handle) NtClose(handle);
    if (shm_buffer) wayland_shm_buffer_unref(shm_buffer);
    return NULL;
}

/***********************************************************************
 *           copy_rectangle_into_center_of_square
 *
 * Copies non-square rectangle src to the center of square dest.
 */
static void copy_rectangle_into_center_of_square(const unsigned int *src,
                                                 int src_w, int src_h,
                                                 unsigned int *dest)
{
    int dest_length;

    if (src_w > src_h)
    {
        dest += src_w * (src_w - src_h) / 2;
        dest_length = src_w;
    }
    else
    {
        dest += (src_h - src_w) / 2;
        dest_length = src_h;
    }

    for (int h = 0; h < src_h; h++, dest += dest_length, src += src_w)
        memcpy(dest, src, src_w * 4);
}

/***********************************************************************
 *           wayland_shm_buffer_from_color_bitmaps
 *
 * Create a wayland_shm_buffer for a color bitmap.
 *
 * Adapted from wineandroid.drv code.
 */
struct wayland_shm_buffer *wayland_shm_buffer_from_color_bitmaps(HDC hdc, HBITMAP color,
                                                                 HBITMAP mask,
                                                                 BOOL allow_padding)
{
    struct wayland_shm_buffer *shm_buffer = NULL;
    char buffer[FIELD_OFFSET(BITMAPINFO, bmiColors[256])];
    BITMAPINFO *info = (BITMAPINFO *)buffer;
    BITMAP bm;
    unsigned int *ptr, *bits = NULL;
    unsigned char *mask_bits = NULL;
    int i, j, square_length;
    BOOL has_alpha = FALSE, use_padding = FALSE;

    if (!NtGdiExtGetObjectW(color, sizeof(bm), &bm)) goto failed;

    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info->bmiHeader.biWidth = bm.bmWidth;
    info->bmiHeader.biHeight = -bm.bmHeight;
    info->bmiHeader.biPlanes = 1;
    info->bmiHeader.biBitCount = 32;
    info->bmiHeader.biCompression = BI_RGB;
    info->bmiHeader.biSizeImage = bm.bmWidth * bm.bmHeight * 4;
    info->bmiHeader.biXPelsPerMeter = 0;
    info->bmiHeader.biYPelsPerMeter = 0;
    info->bmiHeader.biClrUsed = 0;
    info->bmiHeader.biClrImportant = 0;

    use_padding = allow_padding && bm.bmWidth != bm.bmHeight;

    if (use_padding)
    {
        square_length = max(bm.bmWidth, bm.bmHeight);
        shm_buffer = wayland_shm_buffer_create(square_length, square_length,
                                               WL_SHM_FORMAT_ARGB8888);
        if (!shm_buffer) goto failed;
        if (!(bits = malloc(info->bmiHeader.biSizeImage))) goto failed;
    }
    else
    {
        shm_buffer = wayland_shm_buffer_create(bm.bmWidth, bm.bmHeight,
                                               WL_SHM_FORMAT_ARGB8888);
        if (!shm_buffer) goto failed;
        bits = shm_buffer->map_data;
    }

    if (!NtGdiGetDIBitsInternal(hdc, color, 0, bm.bmHeight, bits, info,
                                DIB_RGB_COLORS, 0, 0))
        goto failed;

    for (i = 0; i < bm.bmWidth * bm.bmHeight; i++)
        if ((has_alpha = (bits[i] & 0xff000000) != 0)) break;

    if (!has_alpha)
    {
        unsigned int width_bytes = (bm.bmWidth + 31) / 32 * 4;
        /* generate alpha channel from the mask */
        info->bmiHeader.biBitCount = 1;
        info->bmiHeader.biSizeImage = width_bytes * bm.bmHeight;
        if (!(mask_bits = malloc(info->bmiHeader.biSizeImage))) goto failed;
        if (!NtGdiGetDIBitsInternal(hdc, mask, 0, bm.bmHeight, mask_bits,
                                    info, DIB_RGB_COLORS, 0, 0))
            goto failed;
        ptr = bits;
        for (i = 0; i < bm.bmHeight; i++)
        {
            for (j = 0; j < bm.bmWidth; j++, ptr++)
            {
                if (!((mask_bits[i * width_bytes + j / 8] << (j % 8)) & 0x80))
                    *ptr |= 0xff000000;
            }
        }
        free(mask_bits);
    }

    if (use_padding)
    {
        copy_rectangle_into_center_of_square(bits, bm.bmWidth,
                                             bm.bmHeight, shm_buffer->map_data);
        free(bits);
        bits = shm_buffer->map_data;
    }

    /* Wayland requires pre-multiplied alpha values */
    for (ptr = bits, i = 0; i < shm_buffer->width * shm_buffer->height; ptr++, i++)
    {
        unsigned char alpha = *ptr >> 24;
        if (alpha == 0)
        {
            *ptr = 0;
        }
        else if (alpha != 255)
        {
            *ptr = (alpha << 24) |
                   (((BYTE)(*ptr >> 16) * alpha / 255) << 16) |
                   (((BYTE)(*ptr >> 8) * alpha / 255) << 8) |
                   (((BYTE)*ptr * alpha / 255));
        }
    }

    return shm_buffer;

failed:
    if (shm_buffer) wayland_shm_buffer_unref(shm_buffer);
    if (use_padding) free(bits);
    free(mask_bits);
    return NULL;
}

/**********************************************************************
 *          map_rect_to_surface
 *
 * Converts the window (logical) coordinates to wayland surface-local coordinates.
 */
RECT map_rect_to_surface(struct wayland_surface *surface, RECT rect)
{
    rect.left = round(rect.left / surface->window.scale);
    rect.top  = round(rect.top / surface->window.scale);
    rect.right = round(rect.right / surface->window.scale);
    rect.bottom  = round(rect.bottom / surface->window.scale);
    return rect;
}

/**********************************************************************
 *          map_point_to_surface
 *
 * Converts the window (logical) coordinates to wayland surface-local coordinates.
 */
POINT map_point_to_surface(struct wayland_surface *surface, POINT point)
{
    point.x = round(point.x / surface->window.scale);
    point.y  = round(point.y / surface->window.scale);
    return point;
}

/**********************************************************************
 *          map_rect_from_surface
 *
 * Converts the surface-local coordinates to window (logical) coordinates.
 */
RECT map_rect_from_surface(struct wayland_surface *surface, RECT rect)
{
    rect.left = round(rect.left * surface->window.scale);
    rect.top  = round(rect.top * surface->window.scale);
    rect.right = round(rect.right * surface->window.scale);
    rect.bottom  = round(rect.bottom * surface->window.scale);
    return rect;
}

/**********************************************************************
 *          map_point_from_surface
 *
 * Converts the surface-local coordinates to window (logical) coordinates.
 */
POINT map_point_from_surface(struct wayland_surface *surface, POINT point)
{
    point.x = round(point.x * surface->window.scale);
    point.y = round(point.y * surface->window.scale);
    return point;
}

static void wayland_client_surface_destroy(struct client_surface *client)
{
    struct wayland_client_surface *surface = impl_from_client_surface(client);

    TRACE("%s\n", debugstr_client_surface(client));

    if (surface->color_management)
        wp_color_management_surface_v1_destroy(surface->color_management);
    if (surface->alpha_modifier)
        wp_alpha_modifier_surface_v1_destroy(surface->alpha_modifier);
    if (surface->wp_viewport)
        wp_viewport_destroy(surface->wp_viewport);
    if (surface->wl_subsurface)
        wl_subsurface_destroy(surface->wl_subsurface);
    if (surface->wex_render_surface)
        wex_render_surface_v1_destroy(surface->wex_render_surface);
    if (surface->wex_render_inner)
        wl_subsurface_destroy(surface->wex_render_inner);
    if (surface->wex_render_holder)
        wl_surface_destroy(surface->wex_render_holder);
    if (surface->wl_surface)
        wl_surface_destroy(surface->wl_surface);
}

static void wayland_client_surface_detach(struct client_surface *client)
{
    struct wayland_client_surface *surface = impl_from_client_surface(client);
    struct wayland_win_data *data;

    if ((data = wayland_win_data_get(client->hwnd)))
    {
        if (data->client_surface == surface) data->client_surface = NULL;
        wayland_win_data_release(data);
    }
    wayland_client_surface_attach(surface, NULL, NULL);
}

static void wayland_client_surface_update(struct client_surface *client)
{
    struct wayland_client_surface *surface = impl_from_client_surface(client);
    HWND hwnd = client->hwnd, toplevel = client->toplevel;
    struct wayland_win_data *data;
    BOOL visible = FALSE;

    TRACE("%s\n", debugstr_client_surface(client));

    if (toplevel) visible = NtUserIsWindowVisible(hwnd);

    /* A window can have several, when a new swap chain comes while the old one is there still. The one that another has taken the
     * place of (set_client_surface) stays away: it would come back above that one, with its last picture (BGFX-76). */
    if (visible && (data = wayland_win_data_get(hwnd)))
    {
        if (data->client_surface && data->client_surface != surface) visible = FALSE;
        wayland_win_data_release(data);
    }

    if (toplevel && visible)
        wayland_client_surface_attach(surface, toplevel, &client->monitor_rect);
    else
        wayland_client_surface_attach(surface, NULL, NULL);
}

static void wayland_client_surface_present(struct client_surface *client, HDC hdc)
{
    struct wayland_client_surface *surface = impl_from_client_surface(client);
    HWND hwnd = client->hwnd, toplevel = client->toplevel;
    struct wayland_surface *wayland_surface;
    struct wayland_win_data *data;

    if (!(data = wayland_win_data_get(toplevel)))
    {
        set_client_surface(hwnd, surface);
        /* as set_client_surface does for a window of this process: a frame can come after the window was hidden (BGFX-75) */
        if (NtUserIsWindowVisible(hwnd)) wayland_client_surface_attach(surface, toplevel, &client->monitor_rect);
        else wayland_client_surface_attach(surface, NULL, NULL);
        wl_display_flush(process_wayland.wl_display);
        return;
    }

    if ((wayland_surface = data->wayland_surface))
    {
        wayland_surface_ensure_contents(wayland_surface);

        /* Handle any processed configure request, to ensure the related
         * surface state is applied by the compositor. */
        if (wayland_surface->processing.serial &&
            wayland_surface->processing.processed &&
            wayland_surface_reconfigure(wayland_surface))
        {
            wl_surface_commit(wayland_surface->wl_surface);
        }
    }

    wayland_win_data_release(data);

    set_client_surface(hwnd, surface);
}

static BOOL wayland_client_surface_set_color_space(struct client_surface *client, VkColorSpaceKHR color_space)
{
    struct wayland_client_surface *surface = impl_from_client_surface(client);
    struct wp_image_description_v1 *desc;
    struct wp_color_manager_v1 *manager;

    TRACE("%s color_space %#x\n", debugstr_client_surface(client), color_space);

    if (!(manager = process_wayland.wp_color_manager_v1)) return FALSE;

    switch (color_space)
    {
    case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT: desc = scrgb_desc; break;
    case VK_COLOR_SPACE_HDR10_ST2084_EXT:         desc = bt2100_desc; break;
    default:                                      desc = NULL; break;
    }

    if (!desc)
    {
        if (surface->color_management)
        {
            wp_color_management_surface_v1_destroy(surface->color_management);
            surface->color_management = NULL;
        }
    }
    else if (!surface->color_management && !(surface->color_management = wp_color_manager_v1_get_surface(manager, surface->wl_surface)))
    {
        WARN("Failed to create color management surface for %s\n", debugstr_client_surface(client));
        return FALSE;
    }
    else
    {
        wp_color_management_surface_v1_set_image_description(surface->color_management, desc, WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL);
    }
    wl_display_flush(process_wayland.wl_display);

    return desc || color_space == -1;
}

static const struct client_surface_funcs wayland_client_surface_funcs =
{
    .size = sizeof(struct wayland_client_surface),
    .destroy = wayland_client_surface_destroy,
    .detach = wayland_client_surface_detach,
    .update = wayland_client_surface_update,
    .present = wayland_client_surface_present,
    .set_color_space = wayland_client_surface_set_color_space,
};

struct wayland_client_surface *impl_from_client_surface(struct client_surface *client)
{
    assert(client->funcs == &wayland_client_surface_funcs);
    return CONTAINING_RECORD(client, struct wayland_client_surface, client);
}

struct client_surface *WAYLAND_CreateClientSurface(HWND hwnd, int pixel_format, BOOL raw)
{
    struct wayland_client_surface *client;
    struct wl_region *empty_region;

    if (!(client = client_surface_create(&wayland_client_surface_funcs, hwnd, pixel_format, raw))) return NULL;
    /* as winex11: wined3d keeps the frame's alpha then instead of shaping the window from it */
    if ((client->argb = dcomp_target_wants_argb(hwnd, TRUE) && (!pixel_format || wayland_format_has_alpha(pixel_format))))
        NtUserSetProp(hwnd, WINE_DCOMP_ARGB_PROP, (HANDLE)2);
    else
        NtUserRemoveProp(hwnd, WINE_DCOMP_ARGB_PROP);

    client->wl_surface =
        wl_compositor_create_surface(process_wayland.wl_compositor);
    if (!client->wl_surface)
    {
        ERR("Failed to create client wl_surface\n");
        goto err;
    }
    wl_surface_set_user_data(client->wl_surface, hwnd);

    /* Let parent handle all pointer events. */
    empty_region = wl_compositor_create_region(process_wayland.wl_compositor);
    if (!empty_region)
    {
        ERR("Failed to create wl_region\n");
        goto err;
    }
    wl_surface_set_input_region(client->wl_surface, empty_region);
    wl_region_destroy(empty_region);

    client->wp_viewport =
        wp_viewporter_get_viewport(process_wayland.wp_viewporter,
                                    client->wl_surface);
    if (!client->wp_viewport)
    {
        ERR("Failed to create client wp_viewport\n");
        goto err;
    }

    return &client->client;

err:
    client_surface_release(&client->client);
    return NULL;
}

static const struct wl_buffer_listener dummy_buffer_listener;

/* A transparent 1x1 surface holding the client surface as a desynchronized subsurface at its origin. The compositor
 * maps a surface only with a buffer; the client surface's contents and viewport stay its own. */
static struct wl_surface *wayland_client_surface_create_holder(struct wayland_client_surface *client)
{
    struct wayland_shm_buffer *buffer;
    struct wl_region *empty_region;

    if (client->wex_render_holder) return client->wex_render_holder;

    TRACE("hwnd %p moved from an in-process to a foreign parent, holding its surface\n", client->client.hwnd);
    if (!(client->wex_render_holder = wl_compositor_create_surface(process_wayland.wl_compositor))) return NULL;
    if ((empty_region = wl_compositor_create_region(process_wayland.wl_compositor)))
    {
        wl_surface_set_input_region(client->wex_render_holder, empty_region);
        wl_region_destroy(empty_region);
    }
    if ((buffer = wayland_shm_buffer_create(1, 1, WL_SHM_FORMAT_ARGB8888)))
    {
        wl_buffer_add_listener(buffer->wl_buffer, &dummy_buffer_listener, buffer);
        wl_surface_attach(client->wex_render_holder, buffer->wl_buffer, 0, 0);
        wl_surface_damage_buffer(client->wex_render_holder, 0, 0, 1, 1);
    }
    if ((client->wex_render_inner = wl_subcompositor_get_subsurface(process_wayland.wl_subcompositor,
                                                                    client->wl_surface, client->wex_render_holder)))
        wl_subsurface_set_desync(client->wex_render_inner);
    wl_surface_commit(client->wex_render_holder);
    return client->wex_render_holder;
}

static BOOL is_foreign_window(HWND hwnd)
{
    return HandleToULong(NtUserQueryWindow(hwnd, WindowProcess)) != GetCurrentProcessId() && NtUserIsWindowVisible(hwnd);
}

/* Is there a window of another process among those that this one lies above, as WebView2's below the title bar of Microsoft Teams?
 * What that one shows is no subsurface of ours: the compositor puts it above all of them. */
static BOOL is_above_foreign_window(HWND hwnd, HWND toplevel)
{
    HWND parent, next, *list, *inside;
    BOOL found = FALSE;
    UINT i, j;

    for (; !found && hwnd && hwnd != toplevel; hwnd = parent)
    {
        parent = NtUserGetAncestor(hwnd, GA_PARENT);
        if (!(next = NtUserGetWindowRelative(hwnd, GW_HWNDNEXT)) || !(list = list_windows_from(next, FALSE))) continue;
        for (i = 0; !found && list[i] != HWND_BOTTOM; i++)
        {
            if ((found = is_foreign_window(list[i])) || !(inside = list_windows_from(list[i], TRUE))) continue;
            for (j = 0; !found && inside[j] != HWND_BOTTOM; j++) found = is_foreign_window(inside[j]);
            free(inside);
        }
        free(list);
    }
    return found;
}

void wayland_client_surface_attach(struct wayland_client_surface *client, HWND toplevel, const RECT *rect)
{
    struct wayland_win_data *toplevel_data;
    struct wayland_surface *surface;

    if (!toplevel)
    {
        if (client->wex_render_surface && client->wex_render_parent[0])
        {
            wex_render_surface_v1_set_parent(client->wex_render_surface, "", 0, 0, 0, 0);
            client->wex_render_parent[0] = 0;
            wl_display_flush(process_wayland.wl_display);
        }
        if (client->wl_subsurface)
        {
            wl_subsurface_destroy(client->wl_subsurface);
            client->wl_subsurface = NULL;
            wayland_stack_changed();
        }

        client->toplevel = 0;
        return;
    }

    /* Then it becomes such a surface too; of those the compositor keeps the ones of the toplevel's own process on top. Once is enough,
     * and it costs calls: not at each frame. */
    if (!client->wex_render_surface && !client->above_foreign && process_wayland.wex_manager &&
        wex_window_manager_v1_get_version(process_wayland.wex_manager) >= 11 && client->client.hwnd != toplevel &&
        (client->toplevel != toplevel || NtGetTickCount() - client->foreign_checked >= 250))
    {
        client->above_foreign = is_above_foreign_window(client->client.hwnd, toplevel);
        client->foreign_checked = NtGetTickCount();
    }

    toplevel_data = wayland_win_data_get(toplevel);
    if (client->wex_render_surface || client->above_foreign || !toplevel_data || !toplevel_data->wayland_surface)
    {
        char handle[33];
        double scale;
        RECT logical;
        TRACE("cross-process render hwnd %p parent %p rect %s\n", client->client.hwnd, toplevel,
                rect ? wine_dbgstr_rect(rect) : "none");
        if (toplevel_data) wayland_win_data_release(toplevel_data);
        if (!process_wayland.wex_manager || wex_window_manager_v1_get_version(process_wayland.wex_manager) < 11)
            return wayland_client_surface_attach(client, NULL, NULL);
        if (!wayland_wex_get_render_parent(toplevel, handle, &scale) || !rect)
            return wayland_client_surface_attach(client, NULL, NULL);
        if (client->wl_subsurface)
        {
            wl_subsurface_destroy(client->wl_subsurface);
            client->wl_subsurface = NULL;
            wayland_stack_changed();
        }
        if (!client->wex_render_surface)
        {
            struct wl_surface *role_surface = client->wl_surface;
            /* A role is permanent: a surface that was a subsurface (its window was in this process) cannot become a
             * render surface, and EGL and Vulkan keep it. Give the render role to a holder instead. */
            if (client->had_subsurface && !(role_surface = wayland_client_surface_create_holder(client)))
                return wayland_client_surface_attach(client, NULL, NULL);
            client->wex_render_surface = wex_window_manager_v1_get_render_surface(process_wayland.wex_manager, role_surface);
        }
        logical.left = round(rect->left / scale); logical.top = round(rect->top / scale);
        logical.right = round(rect->right / scale); logical.bottom = round(rect->bottom / scale);
        if (IsRectEmpty(&logical)) return wayland_client_surface_attach(client, NULL, NULL);
        if (strcmp(client->wex_render_parent, handle) || !EqualRect(&logical, &client->wex_render_rect))
        {
            wp_viewport_set_destination(client->wp_viewport, logical.right - logical.left, logical.bottom - logical.top);
            wex_render_surface_v1_set_parent(client->wex_render_surface, handle, logical.left, logical.top,
                    logical.right - logical.left, logical.bottom - logical.top);
            strcpy(client->wex_render_parent, handle);
            client->wex_render_rect = logical;
        }
        client->rect = *rect;
        client->toplevel = toplevel;
        wl_display_flush(process_wayland.wl_display);
        return;
    }
    if (!(surface = toplevel_data->wayland_surface))
    {
        if (toplevel_data) wayland_win_data_release(toplevel_data);
        return wayland_client_surface_attach(client, NULL, NULL);
    }

    if (client->toplevel != toplevel)
    {
        wayland_client_surface_attach(client, NULL, NULL);

        client->wl_subsurface =
            wl_subcompositor_get_subsurface(process_wayland.wl_subcompositor,
                                            client->wl_surface,
                                            surface->wl_surface);
        if (!client->wl_subsurface) goto done;
        client->had_subsurface = TRUE;
        surface->sub_stack_count = 0;   /* a new subsurface starts on top: place the stack again */
        wayland_stack_changed();

        /* Present contents independently of the parent surface. */
        wl_subsurface_set_desync(client->wl_subsurface);

        client->toplevel = toplevel;
    }

    wayland_surface_reconfigure_client(surface, client, rect);
    /* Commit to apply subsurface positioning. */
    wl_surface_commit(surface->wl_surface);
    wl_display_flush(process_wayland.wl_display);

done:
    wayland_win_data_release(toplevel_data);
}

static void dummy_buffer_release(void *data, struct wl_buffer *buffer)
{
    struct wayland_shm_buffer *shm_buffer = data;
    TRACE("shm_buffer=%p\n", shm_buffer);
    wayland_shm_buffer_unref(shm_buffer);
}

static const struct wl_buffer_listener dummy_buffer_listener =
{
    dummy_buffer_release
};

/**********************************************************************
 *          wayland_surface_ensure_contents
 *
 * Ensure that the wayland surface has up-to-date contents, by committing
 * a dummy buffer if necessary.
 */
void wayland_surface_ensure_contents(struct wayland_surface *surface)
{
    struct wayland_shm_buffer *dummy_shm_buffer;
    HRGN damage;
    int width, height, held_width, held_height;
    BOOL needs_contents;

    width = surface->window.rect.right - surface->window.rect.left;
    height = surface->window.rect.bottom - surface->window.rect.top;
    /* win32u crops the surface of a window larger than the virtual screen to the screen (get_surface_rect), so for
     * such a window the buffer, and with it content_*, is smaller than the window rect for good: compare with what the
     * surface win32u made for the window can hold, or every DComp Commit or client surface attach replaces the real
     * content with a transparent dummy (B288). A window that merely grew has a larger surface, so it is still short
     * of contents. The size comes from the driver's own record of CreateWindowSurface: no user lock is taken here. */
    held_width = surface->window.surface_width ? min(width, surface->window.surface_width) : width;
    held_height = surface->window.surface_height ? min(height, surface->window.surface_height) : height;
    needs_contents = surface->window.visible &&
                     (surface->content_width != held_width ||
                      surface->content_height != held_height);

    TRACE("surface=%p hwnd=%p needs_contents=%d\n",
          surface, surface->hwnd, needs_contents);

    if (!needs_contents) return;

    /* Create a transparent dummy buffer. */
    dummy_shm_buffer = wayland_shm_buffer_create(width, height, WL_SHM_FORMAT_ARGB8888);
    if (!dummy_shm_buffer)
    {
        ERR("Failed to create dummy buffer\n");
        return;
    }
    wl_buffer_add_listener(dummy_shm_buffer->wl_buffer, &dummy_buffer_listener,
                           dummy_shm_buffer);

    if (!(damage = NtGdiCreateRectRgn(0, 0, width, height)))
        WARN("Failed to create damage region for dummy buffer\n");

    if (wayland_surface_reconfigure(surface))
    {
        wayland_surface_attach_shm(surface, dummy_shm_buffer, damage);
        wl_surface_commit(surface->wl_surface);
        wayland_wex_flush_activation(surface);
    }

    wayland_shm_buffer_unref(dummy_shm_buffer);
    if (damage) NtGdiDeleteObjectApp(damage);
}

/**********************************************************************
 *          wayland_surface_set_title
 */
void wayland_surface_set_title(struct wayland_surface *surface, LPCWSTR text)
{
    DWORD text_len;
    DWORD utf8_count;
    char *utf8 = NULL;

    assert(wayland_surface_is_toplevel(surface));

    TRACE("surface=%p hwnd=%p text='%s'\n",
          surface, surface->hwnd, wine_dbgstr_w(text));

    text_len = (lstrlenW(text) + 1) * sizeof(WCHAR);

    if (!RtlUnicodeToUTF8N(NULL, 0, &utf8_count, text, text_len) &&
        (utf8 = malloc(utf8_count)))
    {
        RtlUnicodeToUTF8N(utf8, utf8_count, &utf8_count, text, text_len);
        xdg_toplevel_set_title(surface->xdg_toplevel, utf8);
    }

    free(utf8);
}

/**********************************************************************
 *          wayland_surface_set_icon_buffer
 */
void wayland_surface_set_icon_buffer(struct wayland_surface *surface, UINT type, const ICONINFO *ii)
{
    struct wayland_shm_buffer *icon_buf;
    HDC hDC;

    if (!process_wayland.xdg_toplevel_icon_manager_v1) return;

    assert(ii);

    TRACE("surface=%p type=%x ii=%p\n", surface, type, ii);

    hDC = NtGdiCreateCompatibleDC(0);
    icon_buf = wayland_shm_buffer_from_color_bitmaps(hDC, ii->hbmColor, ii->hbmMask, TRUE);
    NtGdiDeleteObjectApp(hDC);

    if (surface->big_icon_buffer && type == ICON_BIG)
    {
        wayland_shm_buffer_unref(surface->big_icon_buffer);
        surface->big_icon_buffer = NULL;
    }
    else if (surface->small_icon_buffer && type != ICON_BIG)
    {
        wayland_shm_buffer_unref(surface->small_icon_buffer);
        surface->small_icon_buffer = NULL;
    }

    if (icon_buf)
    {
        if (type == ICON_BIG) surface->big_icon_buffer = icon_buf;
        else surface->small_icon_buffer = icon_buf;
    }
}

/**********************************************************************
 *          wayland_surface_assign_icon
 */
void wayland_surface_assign_icon(struct wayland_surface *surface)
{
    if (!process_wayland.xdg_toplevel_icon_manager_v1) return;

    assert(wayland_surface_is_toplevel(surface));

    TRACE("surface=%p\n", surface);

    if (surface->xdg_toplevel_icon)
    {
        xdg_toplevel_icon_manager_v1_set_icon(process_wayland.xdg_toplevel_icon_manager_v1,
                                              surface->xdg_toplevel, NULL);
        xdg_toplevel_icon_v1_destroy(surface->xdg_toplevel_icon);
        surface->xdg_toplevel_icon = NULL;
    }

    if (surface->big_icon_buffer)
    {
        surface->xdg_toplevel_icon =
            xdg_toplevel_icon_manager_v1_create_icon(process_wayland.xdg_toplevel_icon_manager_v1);

        /* FIXME: what to do with scale ? */
        xdg_toplevel_icon_v1_add_buffer(surface->xdg_toplevel_icon,
                                        surface->big_icon_buffer->wl_buffer, 1);
        if (surface->small_icon_buffer)
        {
            xdg_toplevel_icon_v1_add_buffer(surface->xdg_toplevel_icon,
                                            surface->small_icon_buffer->wl_buffer, 1);
        }

        xdg_toplevel_icon_v1_set_name(surface->xdg_toplevel_icon, "");

        xdg_toplevel_icon_manager_v1_set_icon(process_wayland.xdg_toplevel_icon_manager_v1,
                                              surface->xdg_toplevel, surface->xdg_toplevel_icon);
    }
}

void wayland_surface_set_opacity(struct wayland_surface *surface, BYTE alpha, UINT flags)
{
    if (surface->wp_alpha_modifier_surface_v1)
    {
        uint32_t opacity = (flags & LWA_ALPHA) ? (UINT32_MAX / 0xff) * alpha : UINT32_MAX;
        wp_alpha_modifier_surface_v1_set_multiplier(surface->wp_alpha_modifier_surface_v1, opacity);
        wl_surface_commit(surface->wl_surface);
        wl_display_flush(process_wayland.wl_display);
    }
}

/* SetLayeredWindowAttributes for what is drawn directly into a top-level window: the multiplier of the window's own surface does
 * not reach its subsurfaces. */
void wayland_client_surface_set_opacity(struct wayland_client_surface *client, BYTE alpha, UINT flags)
{
    uint32_t opacity = (flags & LWA_ALPHA) ? (UINT32_MAX / 0xff) * alpha : UINT32_MAX;

    if (!process_wayland.wp_alpha_modifier_v1 || (!client->alpha_modifier && opacity == UINT32_MAX)) return;
    if (!client->alpha_modifier)
        client->alpha_modifier = wp_alpha_modifier_v1_get_surface(process_wayland.wp_alpha_modifier_v1, client->wl_surface);
    wp_alpha_modifier_surface_v1_set_multiplier(client->alpha_modifier, opacity);
    wl_surface_commit(client->wl_surface);
    wl_display_flush(process_wayland.wl_display);
}

void wayland_surface_set_opaque_region(struct wayland_surface *surface, HRGN opaque_region)
{
    struct wl_region *region = NULL;
    RGNDATA *rgndata = NULL;

    if (opaque_region && (rgndata = get_region_data(opaque_region)))
    {
        if (rgndata->rdh.nCount > 0 &&
            (region = wl_compositor_create_region(process_wayland.wl_compositor)))
        {
            RECT *r = (RECT *)rgndata->Buffer;
            RECT *end = r + rgndata->rdh.nCount;
            for (; r < end; r++)
            {
            {
                /* The region is in buffer pixels, wl_surface wants surface units:
                 * divide by the window scale and round inward so no translucent pixel is claimed opaque. */
                int left = ceil(r->left / surface->window.scale), top = ceil(r->top / surface->window.scale);
                int right = floor(r->right / surface->window.scale), bottom = floor(r->bottom / surface->window.scale);
                if (right > left && bottom > top)
                    wl_region_add(region, left, top, right - left, bottom - top);
            }
            }
        }
        free(rgndata);
    }

    wl_surface_set_opaque_region(surface->wl_surface, region);
    if (region) wl_region_destroy(region);
    surface->has_opaque_region = (region != NULL);
}
