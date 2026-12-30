/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * Private shell window controls, offered only on the privileged socket.
 */
#if 0
#pragma makedep unix
#endif
#include "config.h"
#include <math.h>
#include <stdlib.h>
#include "waylanddrv.h"
#include "wexwayland.h"
#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

static const WCHAR handle_prop[] = u"__wine_wayland_window_handle";
static const WCHAR render_scale_prop[] = u"__wine_wayland_render_scale";
/* from dwmapi, as in winex11.drv/window.c, sync_window_dwm_margins */
static const WCHAR dwm_alpha_prop[] = u"__wine_dwm_alpha";
static const WCHAR dwm_frame_prop[] = u"__wine_dwm_frame";
static const WCHAR dwm_dark_prop[] = u"__wine_dwm_dark";
static const WCHAR dwm_border_prop[] = u"__wine_dwm_border";
static UINT resize_message;
static ULONGLONG resize_generation;
struct wex_resize_event
{
    struct wex_resize_event *next;
    uint32_t serial, stage, configure_serial;
    RECT rect;
};

static const WCHAR *const resize_event_props[] = {
    WEX_WAYLAND_RESIZE_EVENT_CONFIGURE_PROP,
    WEX_WAYLAND_RESIZE_EVENT_X_PROP, WEX_WAYLAND_RESIZE_EVENT_Y_PROP,
    WEX_WAYLAND_RESIZE_EVENT_WIDTH_PROP, WEX_WAYLAND_RESIZE_EVENT_HEIGHT_PROP,
};

/* A rectangle in the window's own coordinates (its client rectangle, the hole) in the frame's surface-local ones, rounded
 * from absolute coordinates and then taken from the frame's origin, the way the frame itself is (wayland_surface_reconfigure
 * maps window.rect). Mapping the window-relative rectangle on its own rounds each edge from a different origin, and at a
 * fractional scale a box with no margin could come out one pixel larger than the frame (853 against 852 at 150%, 640
 * against 639 at 200%; BINT-7). */
static RECT map_client_rect_to_frame(struct wayland_surface *surface, RECT rect)
{
    RECT frame = map_rect_to_surface(surface, surface->window.rect);

    OffsetRect(&rect, surface->window.rect.left, surface->window.rect.top);
    rect = map_rect_to_surface(surface, rect);
    OffsetRect(&rect, -frame.left, -frame.top);
    return rect;
}

/* One edge of the above, horizontal (left and right) or vertical (top and bottom): each edge is rounded on its own. */
static int map_client_edge_to_frame(struct wayland_surface *surface, BOOL vertical, int edge)
{
    RECT rect = { edge, edge, edge, edge };

    rect = map_client_rect_to_frame(surface, rect);
    return vertical ? rect.top : rect.left;
}

static BOOL hosting_enabled(struct wayland_surface *surface)
{
    return wex_window_v1_get_version(surface->wex_window) >= 7 &&
           NtUserGetProp(surface->hwnd, WEX_WAYLAND_HOST_PROP) &&
           (ULONG_PTR)NtUserGetProp(surface->hwnd, WEX_WAYLAND_ASSOCIATION_PROP) ==
               WEX_WAYLAND_ASSOCIATION_PREPARED && !surface->wex_association_pending;
}

static void wex_group(void *user_data, struct wex_window_v1 *window, uint32_t status)
{
    HWND hwnd = user_data;
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    struct wayland_surface *surface;
    BOOL clear = FALSE;
    uint32_t epoch = 0;
    if (!data) return;
    surface = data->wayland_surface;
    if (surface && surface->wex_window == window)
    {
        surface->wex_group = status;
        if (hosting_enabled(surface) && status)
            NtUserSetProp(hwnd, WEX_WAYLAND_GROUP_PROP, (HANDLE)(ULONG_PTR)status);
        else NtUserRemoveProp(hwnd, WEX_WAYLAND_GROUP_PROP);
        if (status != WEX_WINDOW_V1_GROUP_STATUS_ACTIVE)
        {
            surface->wex_resize_pending = FALSE;
            surface->wex_focus = WEX_WINDOW_V1_FOCUS_TARGET_NONE;
            NtUserRemoveProp(hwnd, WEX_WAYLAND_FOCUS_PROP);
            epoch = surface->wex_activation_epoch;
            clear = TRUE;
        }
    }
    wayland_win_data_release(data);
    if (clear) NtUserPostMessage(hwnd, WM_WAYLAND_CLEAR_FOREGROUND, epoch, 0);
}

static void wex_configured(void *user_data, struct wex_window_v1 *window, uint32_t serial, uint32_t status)
{
    struct wayland_win_data *data = wayland_win_data_get(user_data);
    struct wayland_surface *surface;
    if (!data) return;
    surface = data->wayland_surface;
    if (surface && surface->wex_window == window && serial == surface->wex_group_serial)
    {
        BOOL reconfiguring = surface->wex_host_reconfiguring;
        surface->wex_host_reconfiguring = FALSE;
        surface->wex_group_pending = FALSE;
        wayland_wex_update_hosting(surface);
        /* First adoption activates the native client. A later layout reply
         * must not override the frame focus requested by a resize controller. */
        if (!reconfiguring && status == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE && hosting_enabled(surface))
        {
            surface->wex_activation_pending = surface->hwnd == NtUserGetForegroundWindow();
            wayland_wex_flush_activation(surface);
        }
        wl_display_flush(process_wayland.wl_display);
    }
    wayland_win_data_release(data);
}

static void wex_focus(void *user_data, struct wex_window_v1 *window, uint32_t epoch, uint32_t target)
{
    HWND hwnd = user_data;
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    struct wayland_surface *surface;
    BOOL notify = FALSE;
    if (!data) return;
    surface = data->wayland_surface;
    if (surface && surface->wex_window == window && epoch == surface->wex_activation_epoch)
    {
        surface->wex_focus = target;
        surface->wex_focus_epoch = epoch;
        if (hosting_enabled(surface) && surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE)
        {
            if (target) NtUserSetProp(hwnd, WEX_WAYLAND_FOCUS_PROP, (HANDLE)(ULONG_PTR)target);
            else NtUserRemoveProp(hwnd, WEX_WAYLAND_FOCUS_PROP);
            notify = TRUE;
        }
    }
    wayland_win_data_release(data);
    if (notify) NtUserPostMessage(hwnd, target == WEX_WINDOW_V1_FOCUS_TARGET_NATIVE ?
                                 WM_WAYLAND_FOREIGN_FOREGROUND : WM_WAYLAND_CLEAR_FOREGROUND, epoch, 0);
}

static void wex_handle(void *user_data, struct wex_window_v1 *window, const char *handle)
{
    HWND hwnd = user_data;
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    struct wayland_surface *surface;
    WCHAR name[33];
    RTL_ATOM atom;
    unsigned int i;
    BOOL update = FALSE;
    if (!data) return;
    surface = data->wayland_surface;
    if (!surface || surface->wex_window != window || surface->wex_handle_atom) goto done;
    /* The private v2 server generates a 128-bit hexadecimal token. Avoid
     * publishing truncated names, and never treat tokens as pointers. */
    if (strlen(handle) != 32) goto done;
    for (i = 0; i < 32; ++i)
    {
        if (!((handle[i] >= '0' && handle[i] <= '9') ||
              (handle[i] >= 'a' && handle[i] <= 'f'))) goto done;
        name[i] = handle[i];
    }
    name[32] = 0;
    if (NtAddAtom(name, 32 * sizeof(WCHAR), &atom)) goto done;
    if (!NtUserSetProp(hwnd, handle_prop, (HANDLE)(ULONG_PTR)atom))
    {
        NtDeleteAtom(atom);
        goto done;
    }
    surface->wex_handle_atom = atom;
    /* A late handle participates in the current global Win32 order, rather
     * than the order in which separate Wayland connections happened to map. */
    update = TRUE;
done:
    wayland_win_data_release(data);
    if (update) NtUserPostMessage(hwnd, WM_WAYLAND_WEX_UPDATE, 0, 0);
}

static void wex_association(void *user_data, struct wex_window_v1 *window, uint32_t status)
{
    HWND hwnd = user_data;
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    struct wayland_surface *surface;
    BOOL update = FALSE;
    if (!data) return;
    surface = data->wayland_surface;
    if (surface && surface->wex_window == window)
    {
        /* Only one association request is outstanding. If the bridge changed
         * its atoms in the meantime, suppress the old response and send the
         * new pair after completing this one. */
        surface->wex_association_pending = FALSE;
        surface->wex_host_attempted = FALSE;
        if ((ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_NATIVE_PROP) == surface->wex_native_atom &&
            (ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_CONTROLLER_PROP) == surface->wex_controller_atom)
        {
            if (status) NtUserSetProp(hwnd, WEX_WAYLAND_ASSOCIATION_PROP, (HANDLE)(ULONG_PTR)status);
            else NtUserRemoveProp(hwnd, WEX_WAYLAND_ASSOCIATION_PROP);
        }
        update = TRUE;
    }
    wayland_win_data_release(data);
    /* Refreshing styles/z-order takes the USER lock. Do that on the owning
     * UI thread, never from a Wayland callback holding win_data_mutex: themed
     * painting can hold USER while flushing content and waiting for win_data. */
    if (update) NtUserPostMessage(hwnd, WM_WAYLAND_WEX_UPDATE, SWP_NOZORDER, 0);
}
static void wex_pointer_capture(void *user_data, struct wex_window_v1 *window,
                                uint32_t epoch, uint32_t captured)
{
    HWND hwnd = user_data;
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    struct wayland_surface *surface;
    if (!data) return;
    surface = data->wayland_surface;
    if (surface && surface->wex_window == window)
    {
        if (captured && epoch == surface->wex_activation_epoch && hosting_enabled(surface))
        {
            surface->wex_capture_epoch = epoch;
            NtUserSetProp(hwnd, WEX_WAYLAND_CAPTURE_PROP, (HANDLE)1);
        }
        else if (!captured && epoch == surface->wex_capture_epoch)
            NtUserRemoveProp(hwnd, WEX_WAYLAND_CAPTURE_PROP);
    }
    wayland_win_data_release(data);
}

static void wex_resize(void *user_data, struct wex_window_v1 *window, uint32_t serial,
                       uint32_t stage, uint32_t configure_serial,
                       int32_t x, int32_t y, int32_t width, int32_t height)
{
    HWND hwnd = user_data;
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    struct wayland_surface *surface;
    struct wex_resize_event *event;
    BOOL notify = FALSE;
    if (!data) return;
    surface = data->wayland_surface;
    if (!surface || surface->wex_window != window) goto done;
    if (!(event = calloc(1, sizeof(*event))))
    {
        ERR("cannot queue hosted resize transition for %p\n", hwnd);
        /* The compositor timeout still bounds recovery if memory is exhausted. */
        wex_window_v1_cancel_foreign_resize(window, serial);
        wl_display_flush(process_wayland.wl_display);
        goto done;
    }
    event->serial = serial;
    event->stage = stage;
    event->configure_serial = configure_serial;
    SetRect(&event->rect, x, y, x + width, y + height);
    if (surface->wex_resize_tail) surface->wex_resize_tail->next = event;
    else surface->wex_resize_head = event;
    surface->wex_resize_tail = event;
    notify = TRUE;
done:
    wayland_win_data_release(data);
    /* No application call or USER acquisition under win_data. */
    if (notify) NtUserPostMessage(hwnd, WM_WAYLAND_WEX_RESIZE, 0, 0);
}

/* One edge of a rectangle in the window's own coordinates that maps to the surface-local edge a native reports. The mapping
 * is the frame's (map_client_rect_to_frame), so the answer is exact: the edge the window already has when it maps there (the
 * compositor echoing our own box gives the same physical rectangle back), else the nearest physical value that does. A
 * surface pixel is at least one physical pixel, so there is one. Mapping the offset from the hole instead rounds from another
 * origin and can be a pixel off (BINT-7, one level down). */
static int physical_client_edge(struct wayland_surface *surface, BOOL vertical, int native_edge, int held_edge)
{
    POINT base = { native_edge, native_edge };
    int center, i, step;

    if (map_client_edge_to_frame(surface, vertical, held_edge) == native_edge) return held_edge;
    base = map_point_from_surface(surface, base);
    center = vertical ? base.y : base.x;
    for (i = 0; i <= 6; i++)
    {
        step = (i & 1) ? -((i + 1) / 2) : i / 2;   /* 0, -1, +1, -2, +2, -3, +3 */
        if (map_client_edge_to_frame(surface, vertical, center + step) == native_edge) return center + step;
    }
    return center;
}

/* The native's client box (surface-local, in the frame) as the window's own physical rectangle: every edge exact. */
static RECT resize_rect_from_surface(struct wayland_surface *surface, RECT native)
{
    RECT rect = map_rect_from_surface(surface, native), hole = surface->window.client_rect;

    if (IsRectEmpty(&native)) return rect;
    OffsetRect(&hole, -surface->window.rect.left, -surface->window.rect.top);
    rect.left = physical_client_edge(surface, FALSE, native.left, hole.left);
    rect.top = physical_client_edge(surface, TRUE, native.top, hole.top);
    rect.right = physical_client_edge(surface, FALSE, native.right, hole.right);
    rect.bottom = physical_client_edge(surface, TRUE, native.bottom, hole.bottom);
    return rect;
}

void wayland_wex_dispatch_resize(HWND hwnd)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;
    struct wex_resize_event *event;
    ULONGLONG generation;
    RECT rect;
    unsigned int i;
    for (;;)
    {
        if (!(data = wayland_win_data_get(hwnd))) return;
        surface = data->wayland_surface;
        if (!surface || surface->wex_resize_dispatching || !(event = surface->wex_resize_head))
        {
            wayland_win_data_release(data);
            return;
        }
        generation = surface->wex_resize_generation;
        surface->wex_resize_head = event->next;
        if (!event->next) surface->wex_resize_tail = NULL;
        surface->wex_resize_dispatching = TRUE;
        rect = resize_rect_from_surface(surface, event->rect);
        if (event->stage == WEX_WINDOW_V1_RESIZE_STAGE_ACCEPTED)
        {
            surface->wex_resize_serial = event->serial;
            surface->wex_resize_pending = TRUE;
        }
        if (event->serial == surface->wex_resize_serial &&
            (event->stage == WEX_WINDOW_V1_RESIZE_STAGE_COMPLETE ||
             event->stage == WEX_WINDOW_V1_RESIZE_STAGE_CANCELLED))
        {
            surface->wex_host_rect = surface->window.client_rect;
            OffsetRect(&surface->wex_host_rect, -surface->window.rect.left, -surface->window.rect.top);
            surface->wex_host_rect = map_client_rect_to_frame(surface, surface->wex_host_rect);
            surface->wex_host_content_width = surface->content_width;
            surface->wex_host_content_height = surface->content_height;
            surface->wex_resize_pending = FALSE;
        }
        if (event->serial == surface->wex_resize_serial &&
            event->stage == WEX_WINDOW_V1_RESIZE_STAGE_FAILED) surface->wex_resize_pending = FALSE;
        NtUserSetProp(hwnd, resize_event_props[0], (HANDLE)(ULONG_PTR)event->configure_serial);
        NtUserSetProp(hwnd, resize_event_props[1], (HANDLE)(LONG_PTR)rect.left);
        NtUserSetProp(hwnd, resize_event_props[2], (HANDLE)(LONG_PTR)rect.top);
        NtUserSetProp(hwnd, resize_event_props[3], (HANDLE)(LONG_PTR)(rect.right - rect.left));
        NtUserSetProp(hwnd, resize_event_props[4], (HANDLE)(LONG_PTR)(rect.bottom - rect.top));
        wayland_win_data_release(data);
        send_message(hwnd, resize_message, event->serial, event->stage);
        free(event);
        /* Application callbacks can pump messages or replace/destroy the
         * surface. Recheck identity after SendMessage; nested drains cannot
         * overwrite this snapshot. No Unix pointer crosses into WoW64 PE. */
        if (!(data = wayland_win_data_get(hwnd))) return;
        surface = data->wayland_surface;
        if (!surface || surface->wex_resize_generation != generation)
        {
            wayland_win_data_release(data);
            return;
        }
        for (i = 0; i < ARRAY_SIZE(resize_event_props); ++i) NtUserRemoveProp(hwnd, resize_event_props[i]);
        surface->wex_resize_dispatching = FALSE;
        wayland_win_data_release(data);
    }
}

static void update_resize_request(struct wayland_surface *surface)
{
    unsigned int command, serial, edges;
    RECT rect;
    HWND hwnd = surface->hwnd;
    if (wex_window_v1_get_version(surface->wex_window) < 10) return;
    command = (ULONG_PTR)NtUserRemoveProp(hwnd, WEX_WAYLAND_RESIZE_COMMAND_PROP);
    serial = (ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_SERIAL_PROP);
    if (!command || !serial) return;
    switch (command)
    {
    case WEX_WAYLAND_RESIZE_REQUEST:
        rect.left = (LONG)(ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_X_PROP);
        rect.top = (LONG)(ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_Y_PROP);
        rect.right = (LONG)(ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_WIDTH_PROP);
        rect.bottom = (LONG)(ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_HEIGHT_PROP);
        if (rect.right < 1 || rect.bottom < 1 || rect.right > 32768 || rect.bottom > 32768 ||
            rect.left < -1000000 || rect.left > 1000000 || rect.top < -1000000 || rect.top > 1000000)
            break;
        rect.right += rect.left;
        rect.bottom += rect.top;
        rect = map_client_rect_to_frame(surface, rect);
        edges = (ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_EDGES_PROP);
        wex_window_v1_resize_foreign(surface->wex_window, serial, edges,
                                   rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
        break;
    case WEX_WAYLAND_RESIZE_COMMIT:
        rect = surface->window.client_rect;
        OffsetRect(&rect, -surface->window.rect.left, -surface->window.rect.top);
        rect = map_client_rect_to_frame(surface, rect);
        wex_window_v1_commit_foreign_resize(surface->wex_window, serial,
                                          rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
        break;
    case WEX_WAYLAND_RESIZE_CANCEL:
        wex_window_v1_cancel_foreign_resize(surface->wex_window, serial);
        break;
    }
}

static const struct wex_window_v1_listener wex_listener = {
    .handle = wex_handle, .foreign_association = wex_association,
    .foreign_group = wex_group, .foreign_focus = wex_focus,
    .configured_foreign = wex_configured,
    .foreign_pointer_capture = wex_pointer_capture,
    .foreign_resize = wex_resize,
};

void wayland_wex_update_hosting(struct wayland_surface *surface)
{
    RECT rect = surface->window.client_rect;
    BOOL enabled;
    ULONG_PTR focus;
    if (!surface->wex_window || wex_window_v1_get_version(surface->wex_window) < 7 ||
        surface->wex_group_pending) return;
    enabled = hosting_enabled(surface);
    /* The Win32 icon rectangle is not a new native client size. Keep the
     * hidden group intact so restore can still reach its associated native. */
    if (enabled && surface->window.minimized) return;
    OffsetRect(&rect, -surface->window.rect.left, -surface->window.rect.top);
    rect = map_client_rect_to_frame(surface, rect);
    if (surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE &&
        !enabled)
    {
        surface->wex_group_pending = TRUE;
        surface->wex_host_attempted = FALSE;
        wex_window_v1_uncommit_foreign(surface->wex_window, ++surface->wex_group_serial);
        return;
    }
    if (!enabled)
    {
        NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_GROUP_PROP);
        NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_FOCUS_PROP);
        return;
    }
    if (!surface->content_width || surface->window.minimized) return;
    /* An output scale change alone is not a new layout for a hosted group: the shell converts the Win32 placement
     * (the window keeps its top left and its device-independent size, wexshell's wex_scale_changed), and the
     * request follows that. A request made now, from the unconverted rectangle at the new scale, resizes the native
     * client for the other scale, and its answer races the conversion. Maximized and fullscreen windows keep the
     * driver's own conversion (the shell leaves them alone).
     * The shell says it has converted by the window's placed scale property (WEX_WAYLAND_PLACED_SCALE_PROP, written
     * after it has moved the window; the placement scale property is the claim, written before): wait while that
     * is not the surface's scale. The client rectangle
     * is not a sign of it: the frame's own metrics change at the new scale (SWP_FRAMECHANGED from the scale event)
     * before the conversion, and a request made from that rectangle asked for 178x110 for a 240x169 client (B213).
     * Without the property (no shell), or when the shell has not answered in two seconds (logged: a shell that does
     * not convert is a bug), the earlier test applies: the client rectangle has not changed since the last request. */
    if (wayland_experimental_dpi() && surface->role == WAYLAND_SURFACE_ROLE_TOPLEVEL)
    {
        /* As on Windows the frame is resized for the new DPI (WM_DPICHANGED, the shell's frame). Until then the client
         * rectangle is the old one, and a request made from it at the new scale resizes the native client by the scale
         * ratio each time (B231). Wait until the client rectangle changes, at most two seconds. Maximized and
         * fullscreen windows keep their physical rectangle, so their request is right at once. */
        BOOL waiting = FALSE;

        /* The size, not the rectangle: a window dragged to another output moves before its DPI change resizes it. */
        if (!(surface->window.state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED | WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)) &&
            surface->wex_host_scale > 0 && surface->window.scale != surface->wex_host_scale &&
            surface->window.client_rect.right - surface->window.client_rect.left ==
                surface->wex_host_client.right - surface->wex_host_client.left &&
            surface->window.client_rect.bottom - surface->window.client_rect.top ==
                surface->wex_host_client.bottom - surface->wex_host_client.top)
        {
            DWORD now = NtGetTickCount();
            if (!surface->wex_scale_wait_since) surface->wex_scale_wait_since = now ? now : 1;
            if ((DWORD)(now - surface->wex_scale_wait_since) < 2000) waiting = TRUE;
            else ERR("hwnd %p: the frame was not resized for scale %f in 2 s\n", surface->hwnd, surface->window.scale);
        }
        else surface->wex_scale_wait_since = 0;
        if (waiting)
        {
            TRACE("host %p: scale %f -> %f, waiting for the resized frame\n", surface->hwnd,
                  surface->wex_host_scale, surface->window.scale);
            return;
        }
    }
    else if (!(surface->window.state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED | WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)))
    {
        ULONG_PTR placed = (ULONG_PTR)NtUserGetProp(surface->hwnd, WEX_WAYLAND_PLACED_SCALE_PROP);
        BOOL waiting = FALSE;

        if (placed && surface->window.scale > 0 && placed != (ULONG_PTR)(surface->window.scale * 120 + 0.5))
        {
            DWORD now = NtGetTickCount();
            if (!surface->wex_scale_wait_since) surface->wex_scale_wait_since = now ? now : 1;
            if ((DWORD)(now - surface->wex_scale_wait_since) < 2000) waiting = TRUE;
            else ERR("hwnd %p: the shell has not converted the placement to scale %f in 2 s (%lu)\n", surface->hwnd,
                     surface->window.scale, (unsigned long)placed);
        }
        else surface->wex_scale_wait_since = 0;
        if (!waiting && surface->wex_host_scale > 0 && surface->window.scale != surface->wex_host_scale &&
            EqualRect(&surface->window.client_rect, &surface->wex_host_client) && !placed)
            waiting = TRUE;
        if (waiting)
        {
            TRACE("host %p: scale %f -> %f, waiting for the converted placement\n", surface->hwnd,
                  surface->wex_host_scale, surface->window.scale);
            return;
        }
    }
    else surface->wex_scale_wait_since = 0;   /* a wait begun before maximizing does not count after the restore */
    /* A scale change sends a layout even when the mapped rectangle comes out the same: a compositor that refused the
     * layout made for the old scale (D6 follow-up 2) waits for one made for the new scale. */
    if (!surface->wex_resize_pending &&
        (!surface->wex_host_attempted || !EqualRect(&rect, &surface->wex_host_rect) ||
         surface->content_width != surface->wex_host_content_width ||
         surface->content_height != surface->wex_host_content_height ||
         surface->window.scale != surface->wex_host_scale))
    {
        surface->wex_host_rect = rect;
        surface->wex_host_client = surface->window.client_rect;
        surface->wex_host_scale = surface->window.scale;
        surface->wex_host_content_width = surface->content_width;
        surface->wex_host_content_height = surface->content_height;
        surface->wex_host_attempted = TRUE;
        surface->wex_host_reconfiguring = surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE;
        surface->wex_group_pending = TRUE;
        TRACE("host %p client %s content %dx%d\n", surface->hwnd, wine_dbgstr_rect(&rect),
              surface->content_width, surface->content_height);
        NtUserSetProp(surface->hwnd, WEX_WAYLAND_GROUP_SERIAL_PROP, (HANDLE)(ULONG_PTR)(surface->wex_group_serial + 1));
        if (wex_window_v1_get_version(surface->wex_window) >= 19)
        {
            /* The frame this layout goes with: the size of the window rectangle mapped exactly as the frame's viewport
             * destination is (wayland_surface_reconfigure), and the scale both are mapped for. The compositor takes
             * the frame's margins from it instead of inferring them from an earlier frame (D6 follow-up 1). */
            RECT frame = map_rect_to_surface(surface, surface->window.rect);
            wex_window_v1_configure_foreign_frame(surface->wex_window, ++surface->wex_group_serial,
                                                  rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                                                  frame.right - frame.left, frame.bottom - frame.top,
                                                  (uint32_t)(surface->window.scale * 120 + 0.5));
        }
        else
            wex_window_v1_configure_foreign(surface->wex_window, ++surface->wex_group_serial,
                                          rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
    }
    if (surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE &&
        (focus = (ULONG_PTR)NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_FOCUS_REQUEST_PROP)) &&
        surface->hwnd == NtUserGetForegroundWindow() && focus <= WEX_WAYLAND_FOCUS_RESTORE_NATIVE)
        wex_window_v1_set_foreign_focus(surface->wex_window, ++surface->wex_activation_epoch, focus);
    if (surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE &&
        NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_CAPTURE_REQUEST_PROP) &&
        surface->hwnd == NtUserGetForegroundWindow() && surface->wex_focus == WEX_WINDOW_V1_FOCUS_TARGET_FRAME)
        wex_window_v1_capture_foreign_pointer(surface->wex_window, surface->wex_activation_epoch, TRUE);
}

static BOOL get_atom_handle(RTL_ATOM id, char handle[33])
{
    union { ATOM_BASIC_INFORMATION info; char buffer[sizeof(ATOM_BASIC_INFORMATION) + 66]; } atom;
    unsigned int i;
    if (!id) { handle[0] = 0; return TRUE; }
    if (NtQueryInformationAtom(id, AtomBasicInformation, &atom, sizeof(atom), NULL) ||
        atom.info.NameLength != 32 * sizeof(WCHAR)) return FALSE;
    for (i=0;i<32;i++)
    {
        WCHAR ch = atom.info.Name[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return FALSE;
        handle[i] = ch;
    }
    handle[32] = 0;
    return TRUE;
}

BOOL wayland_wex_get_render_parent(HWND hwnd, char handle[33], double *scale)
{
    ULONG_PTR fixed = (ULONG_PTR)NtUserGetProp(hwnd, render_scale_prop);
    RTL_ATOM atom = (ULONG_PTR)NtUserGetProp(hwnd, handle_prop);
    if (!fixed || !atom || !get_atom_handle(atom, handle))
    {
        TRACE("render parent %p has no published identity/scale (%lu, %u)\n", hwnd, fixed, atom);
        return FALSE;
    }
    *scale = fixed / 65536.0;
    return *scale > 0 && *scale <= 16;
}

static void update_foreign_association(struct wayland_surface *surface)
{
    RTL_ATOM native, controller;
    char token[33], handle[33];
    if (wex_window_v1_get_version(surface->wex_window) < 4 || surface->wex_association_pending) return;
    native = (ULONG_PTR)NtUserGetProp(surface->hwnd, WEX_WAYLAND_NATIVE_PROP);
    controller = (ULONG_PTR)NtUserGetProp(surface->hwnd, WEX_WAYLAND_CONTROLLER_PROP);
    if (native == surface->wex_native_atom && controller == surface->wex_controller_atom) return;
    if (!get_atom_handle(native, token)) strcpy(token,"?");
    if (!get_atom_handle(controller, handle)) strcpy(handle,"?");
    surface->wex_native_atom = native;
    surface->wex_controller_atom = controller;
    surface->wex_association_pending = TRUE;
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_ASSOCIATION_PROP);
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_GROUP_PROP);
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_FOCUS_PROP);
    wex_window_v1_associate_foreign(surface->wex_window, token, handle);
}

void wayland_wex_destroy(struct wayland_surface *surface)
{
    struct wex_resize_event *event;
    unsigned int i;
    NtUserRemoveProp(surface->hwnd, render_scale_prop);
    while ((event = surface->wex_resize_head))
    {
        surface->wex_resize_head = event->next;
        free(event);
    }
    surface->wex_resize_tail = NULL;
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_RESIZE_PROTOCOL_PROP);
    for (i = 0; i < ARRAY_SIZE(resize_event_props); ++i) NtUserRemoveProp(surface->hwnd, resize_event_props[i]);
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_CAPTURE_PROP);
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_ASSOCIATION_PROP);
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_GROUP_PROP);
    NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_FOCUS_PROP);
    if (surface->wex_handle_atom)
    {
        if ((ULONG_PTR)NtUserGetProp(surface->hwnd, handle_prop) == surface->wex_handle_atom)
            NtUserRemoveProp(surface->hwnd, handle_prop);
        NtDeleteAtom(surface->wex_handle_atom);
        surface->wex_handle_atom = 0;
    }
    wex_window_v1_destroy(surface->wex_window);
    surface->wex_window = NULL;
}

static unsigned int window_layer(HWND hwnd)
{
    unsigned int role = (ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_ROLE_PROP);
    return role == WEX_WAYLAND_DESKTOP || role == WEX_WAYLAND_SHELL ? role :
           NtUserGetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST ?
           WEX_WINDOW_V1_LAYER_TOPMOST : WEX_WINDOW_V1_LAYER_NORMAL;
}

/* the layer stacking compares: a shell window that is not topmost stacks with the normal windows (set_topmost), one that is with
 * the topmost ones, for a compositor that has them in one stack */
static unsigned int shell_stack_layer(BOOL notopmost)
{
    if (notopmost) return WEX_WINDOW_V1_LAYER_NORMAL;
    return process_wayland.wex_manager_version >= 26 ? WEX_WINDOW_V1_LAYER_TOPMOST : WEX_WINDOW_V1_LAYER_SHELL;
}

static unsigned int stack_layer(struct wayland_surface *surface)
{
    unsigned int layer = window_layer(surface->hwnd);
    /* what was sent, not the property: exact against a compositor without set_topmost (the property alone says nothing there) */
    if (layer == WEX_WINDOW_V1_LAYER_SHELL) return shell_stack_layer(surface->wex_notopmost == 1);
    return layer;
}

static unsigned int hwnd_stack_layer(HWND hwnd)
{
    unsigned int layer = window_layer(hwnd);
    struct wayland_win_data *data;
    if (layer != WEX_WINDOW_V1_LAYER_SHELL) return layer;
    if (!(data = wayland_win_data_get(hwnd)))
    {
        /* a window of another process (the taskbar, from a program's point of view): what its process sent is not known here,
         * the property it sets first is, and a compositor of version 21 or later is the one that acts on it */
        return shell_stack_layer(process_wayland.wex_manager_version >= 21 && NtUserGetProp(hwnd, WEX_WAYLAND_NOTOPMOST_PROP));
    }
    layer = shell_stack_layer(data->wayland_surface && data->wayland_surface->wex_notopmost == 1);
    wayland_win_data_release(data);
    return layer;
}

/* the output the surface is on, for set_topmost: the one its scale was chosen for, else the first */
static struct wl_output *topmost_output(struct wayland_surface *surface, uint32_t *id)
{
    struct wayland_output *output, *found = NULL;
    pthread_mutex_lock(&process_wayland.output_mutex);
    LIST_FOR_EACH_ENTRY(output, &process_wayland.output_list, struct wayland_output, link)
    {
        if (!found || output->global_id == surface->scale_output_id) found = output;
        if (output->global_id == surface->scale_output_id) break;
    }
    pthread_mutex_unlock(&process_wayland.output_mutex);
    if (!found) return NULL;
    *id = found->global_id;
    return found->wl_output;
}

static BOOL stack_with_sibling(struct wayland_surface *surface, HWND hwnd, BOOL above)
{
    struct wayland_win_data *data;
    struct wayland_surface *sibling;
    BOOL placed = FALSE;
    if (hwnd_stack_layer(hwnd) != stack_layer(surface)) return FALSE;
    if (wex_window_v1_get_version(surface->wex_window) >= 2)
    {
        union { ATOM_BASIC_INFORMATION info; char buffer[sizeof(ATOM_BASIC_INFORMATION) + 66]; } atom;
        RTL_ATOM id = (ULONG_PTR)NtUserGetProp(hwnd, handle_prop);
        char handle[33];
        unsigned int i;
        if (id && !NtQueryInformationAtom(id, AtomBasicInformation, &atom, sizeof(atom), NULL)
            && atom.info.NameLength == 32 * sizeof(WCHAR))
        {
            for (i = 0; i < 32; ++i) handle[i] = atom.info.Name[i];
            handle[32] = 0;
            if (above) wex_window_v1_place_above_handle(surface->wex_window, handle);
            else wex_window_v1_place_below_handle(surface->wex_window, handle);
            return TRUE;
        }
    }
    /* v1 compositors accept objects only from this process's connection. */
    if (!(data = wayland_win_data_get(hwnd))) return FALSE;
    sibling = data->wayland_surface;
    if (sibling && sibling->wex_window && stack_layer(sibling) == stack_layer(surface))
    {
        if (above) wex_window_v1_place_above(surface->wex_window, sibling->wex_window);
        else wex_window_v1_place_below(surface->wex_window, sibling->wex_window);
        placed = TRUE;
    }
    wayland_win_data_release(data);
    return placed;
}

void wayland_wex_create(struct wayland_surface *surface)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(WEX_WAYLAND_RESIZE_EVENT_MESSAGE);
    if (!process_wayland.wex_manager) return;
    if (!resize_message) resize_message = NtUserRegisterWindowMessage(&name);
    surface->wex_window = wex_window_manager_v1_get_window(process_wayland.wex_manager, surface->xdg_toplevel);
    surface->wex_resize_generation = ++resize_generation;
    wex_window_v1_add_listener(surface->wex_window, &wex_listener, surface->hwnd);
    if (resize_message && wex_window_v1_get_version(surface->wex_window) >= 10)
        NtUserSetProp(surface->hwnd, WEX_WAYLAND_RESIZE_PROTOCOL_PROP, (HANDLE)10);
    surface->wex_layer = ~0u;
    surface->wex_edge = ~0u;
    surface->wex_frame_flags = surface->wex_frame_color = 0;
    SetRectEmpty(&surface->wex_frame);
    surface->wex_notopmost = ~0u;   /* a re-created surface sends the state again (set_topmost) */
    surface->wex_activation_pending = surface->hwnd == NtUserGetForegroundWindow();
    wayland_wex_update(surface, HWND_TOP, SWP_NOZORDER);
}

/* The visible frame of a window with a glass frame: the band for resizing around it is invisible, and the compositor draws the shadow,
 * the round corners and the border. The insets are those of frame_bounds() in WineExplorer's compose.c, which does it on X11. */
static void update_frame(struct wayland_surface *surface)
{
    const RECT *window = &surface->window.rect, *client = &surface->window.client_rect;
    ULONG_PTR frame = (ULONG_PTR)NtUserGetProp(surface->hwnd, dwm_frame_prop), border;
    unsigned int flags = 0, color = 0;
    RECT insets = {0};

    if (wex_window_v1_get_version(surface->wex_window) < 22) return;
    if (NtUserGetProp(surface->hwnd, dwm_alpha_prop) && (frame == 1 || frame == 2))
    {
        int left = client->left - window->left, top = client->top - window->top, right = window->right - client->right;
        BOOL own = !left && !top && !right && client->bottom == window->bottom;

        flags = WEX_WINDOW_V1_FRAME_FLAGS_VISIBLE;
        if (frame == 2) flags |= WEX_WINDOW_V1_FRAME_FLAGS_AERO;
        else if (own) flags |= WEX_WINDOW_V1_FRAME_FLAGS_OWN;
        if (NtUserGetProp(surface->hwnd, dwm_dark_prop)) flags |= WEX_WINDOW_V1_FRAME_FLAGS_DARK;
        if ((border = (ULONG_PTR)NtUserGetProp(surface->hwnd, dwm_border_prop)))
        {
            if (border & 0x2000000) flags |= WEX_WINDOW_V1_FRAME_FLAGS_NO_BORDER;
            else
            {
                flags |= WEX_WINDOW_V1_FRAME_FLAGS_BORDER_COLOR;
                color = (border & 0xff) << 16 | (border & 0xff00) | (border >> 16 & 0xff);   /* a COLORREF */
            }
        }
        if ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) ||
            ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) && !left && !top))
        {
            /* its frame is outside of its monitor; a scroll bar is on one side only */
            flags |= WEX_WINDOW_V1_FRAME_FLAGS_FULL;
            insets.left = insets.right = insets.bottom = max(0, min(left, right));
            insets.top = min(insets.left, max(0, top));
        }
        else if (frame != 2 && !own)
        {
            /* less the border; without a frame at the sides (a title of the window's own size) none is drawn, as on X11 */
            if (left > 1) insets.left = insets.right = insets.bottom = left - 1;
            else flags = color = 0;
        }
    }
    /* the insets in surface coordinates, to the pixel */
    insets.left = insets.right = insets.bottom = wl_fixed_from_double(insets.left / surface->window.scale);
    insets.top = wl_fixed_from_double(insets.top / surface->window.scale);
    if (flags == surface->wex_frame_flags && color == surface->wex_frame_color && EqualRect(&insets, &surface->wex_frame)) return;
    TRACE("hwnd=%p flags=%#x color=%06x insets=%s\n", surface->hwnd, flags, color, wine_dbgstr_rect(&insets));
    wex_window_v1_set_frame(surface->wex_window, flags, color, insets.left, insets.top, insets.right, insets.bottom);
    surface->wex_frame_flags = flags;
    surface->wex_frame_color = color;
    surface->wex_frame = insets;
}

void wayland_wex_update(struct wayland_surface *surface, HWND insert_after, UINT flags)
{
    HWND hwnd;
    unsigned int layer, edge = 0, size = 0;
    if (!surface->wex_window) return;
    NtUserSetProp(surface->hwnd, render_scale_prop, (HANDLE)(ULONG_PTR)round(surface->window.scale * 65536.0));
    if (flags & SWP_FRAMECHANGED) surface->wex_host_attempted = FALSE;
    update_foreign_association(surface);
    if (hosting_enabled(surface) && surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE &&
        surface->wex_focus == WEX_WINDOW_V1_FOCUS_TARGET_FRAME &&
        NtUserGetProp(surface->hwnd, WEX_WAYLAND_CAPTURE_PROP))
    {
        ULONG_PTR state = (ULONG_PTR)NtUserRemoveProp(surface->hwnd, WEX_WAYLAND_MAXIMIZE_REQUEST_PROP);
        /* State and resize travel on the same connection, before the native
         * client's idle configure. The compositor can retain the original
         * group while the client responds with maximized pixel dimensions. */
        if (state == 1) xdg_toplevel_set_maximized(surface->xdg_toplevel);
        else if (state == 2) xdg_toplevel_unset_maximized(surface->xdg_toplevel);
    }
    update_resize_request(surface);
    layer = window_layer(surface->hwnd);
    if (layer != surface->wex_layer)
    {
        wex_window_v1_set_layer(surface->wex_window, layer);
        surface->wex_layer = layer;
    }
    if (wex_window_v1_get_version(surface->wex_window) >= 21)
    {
        /* before the stacking below: the compositor puts a not-topmost shell window among the normal ones first */
        unsigned int notopmost = layer == WEX_WINDOW_V1_LAYER_SHELL && NtUserGetProp(surface->hwnd, WEX_WAYLAND_NOTOPMOST_PROP) ? 1 : 0;
        uint32_t output_id = 0;
        struct wl_output *wl_output = topmost_output(surface, &output_id);
        if (wl_output && (notopmost != surface->wex_notopmost || (notopmost && output_id != surface->wex_notopmost_output)))
        {
            if (surface->wex_notopmost == 1 && output_id != surface->wex_notopmost_output)
            {
                /* the window moved to another output: topmost again on the old one */
                struct wayland_output *old;
                pthread_mutex_lock(&process_wayland.output_mutex);
                LIST_FOR_EACH_ENTRY(old, &process_wayland.output_list, struct wayland_output, link)
                    if (old->global_id == surface->wex_notopmost_output)
                    {
                        wex_window_v1_set_topmost(surface->wex_window, old->wl_output, 1);
                        break;
                    }
                pthread_mutex_unlock(&process_wayland.output_mutex);
            }
            if (notopmost || surface->wex_notopmost == 1) wex_window_v1_set_topmost(surface->wex_window, wl_output, !notopmost);
            surface->wex_notopmost = notopmost;
            surface->wex_notopmost_output = output_id;
        }
    }
    if (layer == WEX_WINDOW_V1_LAYER_SHELL)
    {
        edge = (ULONG_PTR)NtUserGetProp(surface->hwnd, WEX_WAYLAND_EDGE_PROP);
        size = (ULONG_PTR)NtUserGetProp(surface->hwnd, WEX_WAYLAND_SIZE_PROP);
        size = round(size / surface->window.scale);
        if (edge > WEX_WINDOW_V1_EDGE_RIGHT) edge = WEX_WINDOW_V1_EDGE_NONE;
    }
    if (edge != surface->wex_edge || size != surface->wex_size)
    {
        wex_window_v1_set_exclusive_edge(surface->wex_window, edge, size);
        surface->wex_edge = edge;
        surface->wex_size = size;
    }
    update_frame(surface);
    if (!(flags & SWP_NOZORDER))
    {
        if (insert_after == HWND_BOTTOM) wex_window_v1_place_bottom(surface->wex_window);
        else
        {
            hwnd = NtUserGetWindowRelative(surface->hwnd, GW_HWNDPREV);
            for (; hwnd; hwnd = NtUserGetWindowRelative(hwnd, GW_HWNDPREV))
                if (stack_with_sibling(surface, hwnd, FALSE)) break;
            if (!hwnd)
            {
                hwnd = NtUserGetWindowRelative(surface->hwnd, GW_HWNDNEXT);
                for (; hwnd; hwnd = NtUserGetWindowRelative(hwnd, GW_HWNDNEXT))
                    if (stack_with_sibling(surface, hwnd, TRUE)) break;
            }
        }
    }
    if (surface->wex_minimized && !surface->window.minimized)
    {
        /* Restoration is a state request. A later focus request must not undo
         * a newer native-side minimize while this round trip is in flight. */
        if (wex_window_v1_get_version(surface->wex_window) >= 2)
            wex_window_v1_restore(surface->wex_window);
        if (surface->hwnd == NtUserGetForegroundWindow()) surface->wex_activation_pending = TRUE;
    }
    surface->wex_minimized = surface->window.minimized;
    /* Restore can reuse its existing buffer without triggering a new paint.
     * Once the updated Win32 state is non-minimized, flush a pending activation
     * against that committed content instead of waiting for another buffer. */
    wayland_wex_flush_activation(surface);
    wl_display_flush(process_wayland.wl_display);
}

void wayland_wex_flush_activation(struct wayland_surface *surface)
{
    wayland_wex_update_hosting(surface);
    if (!surface->wex_window || !surface->wex_activation_pending || !surface->content_width ||
        surface->window.minimized) return;
    surface->wex_activation_pending = FALSE;
    /* A Win32 activation can precede the first buffer commit. The compositor
     * can focus only mapped views, so send the request after that commit. */
    if (surface->hwnd == NtUserGetForegroundWindow())
    {
        if (surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE && hosting_enabled(surface))
            wex_window_v1_set_foreign_focus(surface->wex_window, surface->wex_activation_epoch,
                                          WEX_WINDOW_V1_FOCUS_TARGET_NATIVE);
        else wex_window_v1_activate(surface->wex_window);
    }
}

void WAYLAND_ActivateWindow(HWND hwnd, HWND previous)
{
    struct wayland_win_data *data;
    TRACE("activate hwnd=%p previous=%p\n", hwnd, previous);
    /* activate() raises the compositor view. Keep Wine's own hit-test order
     * consistent with that raise, including cross-thread foreground changes. */
    if (process_wayland.wex_manager)
        NtUserSetWindowPos(hwnd, window_layer(hwnd) == WEX_WINDOW_V1_LAYER_DESKTOP ? HWND_BOTTOM : HWND_TOP,
                           0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    data = wayland_win_data_get(hwnd);
    if (!data) return;
    if (data->wayland_surface && data->wayland_surface->wex_window)
    {
        ++data->wayland_surface->wex_activation_epoch;
        /* The previous epoch's observation cannot acknowledge this activation,
         * in particular when restore precedes its native focus round trip. */
        NtUserRemoveProp(hwnd, WEX_WAYLAND_FOCUS_PROP);
        data->wayland_surface->wex_activation_pending = TRUE;
        wayland_wex_flush_activation(data->wayland_surface);
        wl_display_flush(process_wayland.wl_display);
    }
    wayland_win_data_release(data);
}

void WAYLAND_SetCapture(HWND hwnd, UINT flags, HWND previous)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;
    if (previous && previous != hwnd && (data = wayland_win_data_get(previous)))
    {
        surface = data->wayland_surface;
        if (surface && surface->wex_window && wex_window_v1_get_version(surface->wex_window) >= 8)
            wex_window_v1_capture_foreign_pointer(surface->wex_window, surface->wex_activation_epoch, FALSE);
        wayland_win_data_release(data);
    }
    if (hwnd && (flags & GUI_INMOVESIZE) && (data = wayland_win_data_get(hwnd)))
    {
        surface = data->wayland_surface;
        if (surface && surface->wex_window && wex_window_v1_get_version(surface->wex_window) >= 8 &&
            hosting_enabled(surface) && surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE)
            wex_window_v1_capture_foreign_pointer(surface->wex_window, surface->wex_activation_epoch, TRUE);
        wayland_win_data_release(data);
    }
    wl_display_flush(process_wayland.wl_display);
}
