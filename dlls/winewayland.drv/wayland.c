/*
 * Wayland core handling
 *
 * Copyright (c) 2020 Alexandros Frantzis for Collabora Ltd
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

#include "waylanddrv.h"

#include "wine/debug.h"

#include <stdlib.h>

#include "wine/experimental.h"

WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

/* The WINE_EXPERIMENTAL=waylanddpi switch, read once per process into a static. */
BOOL wayland_experimental_dpi(void)
{
    static BOOL enabled = -1;
    if (enabled == -1) enabled = __wine_experimental_enabled_unix("waylanddpi");
    return enabled;
}

struct wayland process_wayland =
{
    .seat.mutex = PTHREAD_MUTEX_INITIALIZER,
    .keyboard.mutex = PTHREAD_MUTEX_INITIALIZER,
    .pointer.mutex = PTHREAD_MUTEX_INITIALIZER,
    .text_input.mutex = PTHREAD_MUTEX_INITIALIZER,
    .data_device.mutex = PTHREAD_MUTEX_INITIALIZER,
    .output_list = {&process_wayland.output_list, &process_wayland.output_list},
    .output_mutex = PTHREAD_MUTEX_INITIALIZER
};

/**********************************************************************
 *          xdg_wm_base handling
 */

static void xdg_wm_base_handle_ping(void *data, struct xdg_wm_base *shell,
                                    uint32_t serial)
{
    xdg_wm_base_pong(shell, serial);
}

static const struct xdg_wm_base_listener xdg_wm_base_listener =
{
    xdg_wm_base_handle_ping
};

/**********************************************************************
 *          wl_seat handling
 */

static void wl_seat_handle_capabilities(void *data, struct wl_seat *seat,
                                        enum wl_seat_capability caps)
{
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !process_wayland.pointer.wl_pointer)
        wayland_pointer_init(wl_seat_get_pointer(seat));
    else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && process_wayland.pointer.wl_pointer)
        wayland_pointer_deinit();

    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !process_wayland.keyboard.wl_keyboard)
        wayland_keyboard_init(wl_seat_get_keyboard(seat));
    else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && process_wayland.keyboard.wl_keyboard)
        wayland_keyboard_deinit();
}

static void wl_seat_handle_name(void *data, struct wl_seat *seat, const char *name)
{
}

static const struct wl_seat_listener seat_listener =
{
    wl_seat_handle_capabilities,
    wl_seat_handle_name
};

/**********************************************************************
 *          Registry handling
 */

static void wex_native_environment(void *data, struct wex_window_manager_v1 *manager,
                                   const char *socket, const char *xdisplay)
{
    /* Native launch routing belongs to wexhost. Wine processes retain their
     * privileged socket and their own graphics-driver environment. */
}
static void wex_frame(void *data, struct wex_window_manager_v1 *manager, uint32_t frame,
                      uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec)
{
}
static void wex_shell_key(void *data, struct wex_window_manager_v1 *manager, uint32_t keysym,
                          uint32_t modifiers, uint32_t state)
{
}
/* At version 19 the frame event is opt-in (set_frame_events) and shell_key goes only to set_shell_keys' manager:
 * neither reaches this binding, but a listener must not have holes. */
static const struct wex_window_manager_v1_listener wex_manager_listener =
{
    wex_native_environment,
    wex_frame,
    wex_shell_key,
};

static void registry_handle_global(void *data, struct wl_registry *registry,
                                   uint32_t id, const char *interface,
                                   uint32_t version)
{
    TRACE("interface=%s version=%u id=%u\n", interface, version, id);

    if (strcmp(interface, "wl_output") == 0)
    {
        if (!wayland_output_create(id, version))
            ERR("Failed to create wayland_output for global id=%u\n", id);
    }
    else if (strcmp(interface, "zxdg_output_manager_v1") == 0)
    {
        struct wayland_output *output;

        process_wayland.zxdg_output_manager_v1 =
            wl_registry_bind(registry, id, &zxdg_output_manager_v1_interface,
                             version < 3 ? version : 3);

        /* Add zxdg_output_v1 to existing outputs. */
        wl_list_for_each(output, &process_wayland.output_list, link)
            wayland_output_use_xdg_extension(output);
    }
    else if (strcmp(interface, "wex_window_manager_v1") == 0)
    {
        /* 19 for configure_foreign_frame (its frame event is opt-in there), else 11: never 14-18, where every frame
         * would wake the process (wayland_layer.c binds 17 for layers only). */
        process_wayland.wex_manager = wl_registry_bind(registry, id, &wex_window_manager_v1_interface,
                                                       version >= 22 ? 22 : version >= 21 ? 21 : version >= 19 ? 19 : min(version, 11));
        process_wayland.wex_manager_id = id;
        process_wayland.wex_manager_version = version;
        wex_window_manager_v1_add_listener(process_wayland.wex_manager, &wex_manager_listener, NULL);
        if (version >= 25)
        {
            process_wayland.wex_pointer_manager = wl_registry_bind(registry, id, &wex_window_manager_v1_interface, 25);
            wex_window_manager_v1_add_listener(process_wayland.wex_pointer_manager, &wex_manager_listener, NULL);
        }
    }
    else if (strcmp(interface, "xx_zone_manager_v1") == 0)
        process_wayland.zone_manager = wl_registry_bind(registry, id, &xx_zone_manager_v1_interface, 1);
    else if (strcmp(interface, "wl_compositor") == 0)
    {
        process_wayland.wl_compositor =
            wl_registry_bind(registry, id, &wl_compositor_interface, 4);
    }
    else if (strcmp(interface, "xdg_wm_base") == 0)
    {
        /* Bind version 2 so that compositors (e.g., sway) can properly send tiled
         * states, instead of falling back to (ab)using the maximized state. */
        process_wayland.xdg_wm_base =
            wl_registry_bind(registry, id, &xdg_wm_base_interface,
                             version < 2 ? version : 2);
        xdg_wm_base_add_listener(process_wayland.xdg_wm_base, &xdg_wm_base_listener, NULL);
    }
    else if (strcmp(interface, "wl_shm") == 0)
    {
        process_wayland.wl_shm = wl_registry_bind(registry, id, &wl_shm_interface, 1);
    }
    else if (strcmp(interface, "wl_seat") == 0)
    {
        struct wayland_seat *seat = &process_wayland.seat;
        if (seat->wl_seat)
        {
            WARN("Only a single seat is currently supported, ignoring additional seats.\n");
            return;
        }
        pthread_mutex_lock(&seat->mutex);
        seat->wl_seat = wl_registry_bind(registry, id, &wl_seat_interface,
                                         version < 8 ? version : 8);
        seat->global_id = id;
        wl_seat_add_listener(seat->wl_seat, &seat_listener, NULL);
        pthread_mutex_unlock(&seat->mutex);
        if (process_wayland.zwp_text_input_manager_v3) wayland_text_input_init();
        /* Recreate the data device for the new seat. */
        if (process_wayland.data_device.zwlr_data_control_device_v1 ||
            process_wayland.data_device.wl_data_device)
        {
            wayland_data_device_init();
        }
    }
    else if (strcmp(interface, "zwp_linux_dmabuf_v1") == 0)
        wayland_layer_bind_dmabuf(registry, id, version);
    else if (strcmp(interface, "wp_presentation") == 0)
        wayland_layer_bind_presentation(registry, id, version);
    else if (strcmp(interface, "wp_viewporter") == 0)
    {
        process_wayland.wp_viewporter =
            wl_registry_bind(registry, id, &wp_viewporter_interface, 1);
    }
    else if (strcmp(interface, "wl_subcompositor") == 0)
    {
        process_wayland.wl_subcompositor =
            wl_registry_bind(registry, id, &wl_subcompositor_interface, 1);
    }
    else if (strcmp(interface, "zwp_pointer_constraints_v1") == 0)
    {
        process_wayland.zwp_pointer_constraints_v1 =
            wl_registry_bind(registry, id, &zwp_pointer_constraints_v1_interface, 1);
    }
    else if (strcmp(interface, "zwp_relative_pointer_manager_v1") == 0)
    {
        process_wayland.zwp_relative_pointer_manager_v1 =
            wl_registry_bind(registry, id, &zwp_relative_pointer_manager_v1_interface, 1);
    }
    else if (strcmp(interface, "zwp_text_input_manager_v3") == 0)
    {
        process_wayland.zwp_text_input_manager_v3 =
            wl_registry_bind(registry, id, &zwp_text_input_manager_v3_interface, 1);
        if (process_wayland.seat.wl_seat) wayland_text_input_init();
    }
    else if (strcmp(interface, "zwlr_data_control_manager_v1") == 0)
    {
        process_wayland.zwlr_data_control_manager_v1 =
            wl_registry_bind(registry, id, &zwlr_data_control_manager_v1_interface, 1);
    }
    else if (strcmp(interface, "zwlr_screencopy_manager_v1") == 0)
    {
        process_wayland.zwlr_screencopy_manager_v1 =
            wl_registry_bind(registry, id, &zwlr_screencopy_manager_v1_interface, 1);
    }
    else if (strcmp(interface, "wl_data_device_manager") == 0)
    {
        process_wayland.wl_data_device_manager =
            wl_registry_bind(registry, id, &wl_data_device_manager_interface, 2);
    }
    else if (strcmp(interface, "xdg_toplevel_icon_manager_v1") == 0)
    {
        process_wayland.xdg_toplevel_icon_manager_v1 =
            wl_registry_bind(registry, id, &xdg_toplevel_icon_manager_v1_interface, 1);
    }
    else if (strcmp(interface, "wp_cursor_shape_manager_v1") == 0)
    {
        process_wayland.wp_cursor_shape_manager_v1 =
            wl_registry_bind(registry, id, &wp_cursor_shape_manager_v1_interface,
                             version < 2 ? version : 2);
    }
    else if (strcmp(interface, "wp_pointer_warp_v1") == 0)
    {
        process_wayland.wp_pointer_warp_v1 =
            wl_registry_bind(registry, id, &wp_pointer_warp_v1_interface, 1);
    }
    else if (strcmp(interface, "wp_alpha_modifier_v1") == 0)
    {
        process_wayland.wp_alpha_modifier_v1 =
            wl_registry_bind(registry, id, &wp_alpha_modifier_v1_interface, 1);
    }
    else if (strcmp(interface, "wp_fractional_scale_manager_v1") == 0)
    {
        process_wayland.wp_fractional_scale_manager_v1 =
            wl_registry_bind(registry, id, &wp_fractional_scale_manager_v1_interface, 1);
    }
    else if (strcmp(interface, "wp_color_manager_v1") == 0)
    {
        process_wayland.wp_color_manager_v1 =
            wl_registry_bind(registry, id, &wp_color_manager_v1_interface,
                             version < 3 ? version : 3);
        wp_color_manager_v1_add_listener(process_wayland.wp_color_manager_v1,
                                         &color_manager_listener, NULL);
    }
#ifdef WL_FIXES_ACK_GLOBAL_REMOVE
    else if (strcmp(interface, "wl_fixes") == 0)
    {
        if (version < 2)
            return;

        process_wayland.wl_fixes =
            wl_registry_bind(registry, id, &wl_fixes_interface, 2);
    }
#endif
}

static void registry_handle_global_remove(void *data, struct wl_registry *registry,
                                          uint32_t id)
{
    struct wayland_output *output, *tmp;
    struct wayland_seat *seat;

    TRACE("id=%u\n", id);

#ifdef WL_FIXES_ACK_GLOBAL_REMOVE
    if (process_wayland.wl_fixes)
        wl_fixes_ack_global_remove(process_wayland.wl_fixes, registry, id);
#endif

    wl_list_for_each_safe(output, tmp, &process_wayland.output_list, link)
    {
        if (output->global_id == id)
        {
            TRACE("removing output->name=%s\n", output->current.name);
            wayland_output_destroy(output);
            return;
        }
    }

    seat = &process_wayland.seat;
    if (seat->wl_seat && seat->global_id == id)
    {
        TRACE("removing seat\n");
        if (process_wayland.pointer.wl_pointer) wayland_pointer_deinit();
        if (process_wayland.text_input.zwp_text_input_v3) wayland_text_input_deinit();
        pthread_mutex_lock(&seat->mutex);
        wl_seat_release(seat->wl_seat);
        seat->wl_seat = NULL;
        seat->global_id = 0;
        pthread_mutex_unlock(&seat->mutex);
    }
}

static const struct wl_registry_listener registry_listener = {
    registry_handle_global,
    registry_handle_global_remove
};

/**********************************************************************
 *          connect_display
 *
 * A Windows program started from a native one has inherited the ordinary socket, where it may not ask for the focus.
 * When the shell of this Wine server runs in the same session, use the socket the shell is on. In every other case,
 * and when that socket does not answer, connect as usual.
 */
static struct wl_display *connect_display(void)
{
    struct wl_display *display;
    char name[108];

    if (!getenv("WAYLAND_SOCKET") && wayland_get_shell_socket(name, sizeof(name)))
    {
        if ((display = wl_display_connect(name)))
        {
            /* one plain roundtrip before anything is bound: nothing has to be undone when it fails */
            if (wl_display_roundtrip(display) >= 0 && (process_wayland.socket_name = strdup(name)))
            {
                TRACE("using the shell's socket %s\n", debugstr_a(name));
                return display;
            }
            wl_display_disconnect(display);
        }
        WARN("the shell's socket %s does not answer\n", debugstr_a(name));
    }
    if (!(process_wayland.socket_name = getenv("WAYLAND_DISPLAY"))) process_wayland.socket_name = "wayland-0";
    return wl_display_connect(NULL);
}

/**********************************************************************
 *          wayland_process_init
 *
 *  Initialise the per process wayland objects.
 *
 */
BOOL wayland_process_init(void)
{
    struct wl_display *wl_display_wrapper;

    process_wayland.wl_display = connect_display();
    if (!process_wayland.wl_display)
        return FALSE;

    TRACE("wl_display=%p\n", process_wayland.wl_display);

#if (WAYLAND_VERSION_MAJOR == 1 && WAYLAND_VERSION_MINOR >= 23)
    if (!(process_wayland.wl_event_queue =
          wl_display_create_queue_with_name(process_wayland.wl_display, process_name ? process_name : "winewayland")))
#else
    if (!(process_wayland.wl_event_queue = wl_display_create_queue(process_wayland.wl_display)))
#endif
    {
        ERR("Failed to create event queue\n");
        return FALSE;
    }

    if (!(wl_display_wrapper = wl_proxy_create_wrapper(process_wayland.wl_display)))
    {
        ERR("Failed to create proxy wrapper for wl_display\n");
        return FALSE;
    }
    wl_proxy_set_queue((struct wl_proxy *) wl_display_wrapper,
                       process_wayland.wl_event_queue);

    process_wayland.wl_registry = wl_display_get_registry(wl_display_wrapper);
    wl_proxy_wrapper_destroy(wl_display_wrapper);
    if (!process_wayland.wl_registry)
    {
        ERR("Failed to get to wayland registry\n");
        return FALSE;
    }

    wayland_window_init();

    /* Populate registry */
    wl_registry_add_listener(process_wayland.wl_registry, &registry_listener, NULL);

    /* We need two roundtrips. One to get and bind globals, one to handle all
     * initial events produced from registering the globals. */
    wl_display_roundtrip_queue(process_wayland.wl_display, process_wayland.wl_event_queue);
    wl_display_roundtrip_queue(process_wayland.wl_display, process_wayland.wl_event_queue);
    wayland_zones_init();

    /* Check for required protocol globals. */
    if (!process_wayland.wl_compositor)
    {
        ERR("Wayland compositor doesn't support wl_compositor\n");
        return FALSE;
    }
    if (!process_wayland.xdg_wm_base)
    {
        ERR("Wayland compositor doesn't support xdg_wm_base\n");
        return FALSE;
    }
    if (!process_wayland.wl_shm)
    {
        ERR("Wayland compositor doesn't support wl_shm\n");
        return FALSE;
    }
    if (!process_wayland.wl_subcompositor)
    {
        ERR("Wayland compositor doesn't support wl_subcompositor\n");
        return FALSE;
    }
    if (!process_wayland.wp_viewporter)
    {
        ERR("Wayland compositor doesn't support wp_viewporter\n");
        return FALSE;
    }

    /* Check for optional globals. */
    if (!process_wayland.zwp_pointer_constraints_v1)
        ERR("Wayland compositor doesn't support optional zwp_pointer_constraints_v1 (pointer locking/confining won't work)\n");

    if (!process_wayland.zwp_relative_pointer_manager_v1)
        ERR("Wayland compositor doesn't support optional zwp_relative_pointer_manager_v1 (relative motion won't work)\n");

    if (!process_wayland.zwp_text_input_manager_v3)
        ERR("Wayland compositor doesn't support optional zwp_text_input_manager_v3 (host input methods won't work)\n");

    if (!process_wayland.zwlr_data_control_manager_v1)
    {
        if (!process_wayland.wl_data_device_manager)
            ERR("Wayland compositor doesn't support optional wl_data_device_manager (clipboard won't work)\n");
        else
            ERR("Wayland compositor doesn't support optional zwlr_data_control_manager_v1 (clipboard functionality will be limited)\n");
    }

    if (!process_wayland.xdg_toplevel_icon_manager_v1)
        ERR("Wayland compositor doesn't support xdg_toplevel_icon_manager_v1 (window icons will not be supported)\n");

    if (!process_wayland.wp_fractional_scale_manager_v1)
        ERR("Wayland compositor doesn't support wp_fractional_scale_manager_v1 (fractional scaling will be broken)\n");

    if (process_wayland.wp_color_manager_v1) color_management_init();
    else WARN("Wayland compositor doesn't support wp_color_manager_v1 (color management will be broken)\n");

    process_wayland.initialized = TRUE;

    return TRUE;
}
