/*
 * SPDX-License-Identifier: LGPL-2.1-or-later OR GPL-2.0-or-later
 * Copyright 2026 WineExplorer contributors
 * Optional shared Wayland coordinate spaces.
 */
#if 0
#pragma makedep unix
#endif
#include "config.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "ntstatus.h"
#include "waylanddrv.h"
#include "wexwayland.h"
#include "wine/debug.h"
#include "wine/internal_lock.h"
WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);

static char *zone_handle;
static BOOL zone_done;

static NTSTATUS open_current_user(HANDLE *key)
{
    HANDLE token;
    char info[256], path[256];
    WCHAR path_w[256];
    SID *sid;
    ULONG size;
    unsigned int i, len;
    unsigned long long authority = 0;
    NTSTATUS status;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attr;

    if ((status = NtOpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))) return status;
    status = NtQueryInformationToken(token, TokenUser, info, sizeof(info), &size);
    NtClose(token);
    if (status) return status;
    sid = ((TOKEN_USER *)info)->User.Sid;
    for (i = 0; i < 6; ++i) authority = (authority << 8) | sid->IdentifierAuthority.Value[i];
    len = snprintf(path, sizeof(path), "\\Registry\\User\\S-%u-%llu", sid->Revision, authority);
    for (i = 0; i < sid->SubAuthorityCount; ++i)
        len += snprintf(path + len, sizeof(path) - len, "-%u", sid->SubAuthority[i]);
    for (i = 0; i <= len; ++i) path_w[i] = path[i];
    RtlInitUnicodeString(&name, path_w);
    InitializeObjectAttributes(&attr, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenKey(key, KEY_ALL_ACCESS, &attr);
}

/* The name of a value of Software\\Wine\\Wayland, one per socket: the runtime directory and the socket's name.
 * wexhost (waylandwm.c, wm_shell_socket) computes the same for the shell's value. */
static void socket_value_name(const char *prefix, const char *socket, WCHAR value_name[64])
{
    const char *p, *runtime = getenv("XDG_RUNTIME_DIR");
    unsigned int i, hash = 2166136261u;
    char buffer[64];

    for (p = runtime ? runtime : ""; *p; ++p) hash = (hash ^ (unsigned char)*p) * 16777619u;
    for (p = socket; *p; ++p) hash = (hash ^ (unsigned char)*p) * 16777619u;
    snprintf(buffer, sizeof(buffer), "%s_%08x", prefix, hash);
    for (i = 0; (value_name[i] = buffer[i]); ++i) {}
}

static BOOL is_elevated(void)
{
    TOKEN_ELEVATION elevation;
    HANDLE token;
    ULONG size;
    NTSTATUS status;

    if (NtOpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return TRUE;
    status = NtQueryInformationToken(token, TokenElevation, &elevation, sizeof(elevation), &size);
    NtClose(token);
    return status || elevation.TokenIsElevated;
}

/* The socket the shell of this Wine server is on, when this process was given the ordinary socket of the same session.
 * The shell publishes three strings: its runtime directory, the ordinary socket and its own. Any program of the user can
 * write there: only a plain name is taken, which means a socket in our own runtime directory, and an elevated program,
 * whose launcher gave it a checked name, does not look. */
BOOL wayland_get_shell_socket(char *name, unsigned int size)
{
    const char *display = getenv("WAYLAND_DISPLAY"), *runtime = getenv("XDG_RUNTIME_DIR");
    char buffer[512];
    KEY_VALUE_PARTIAL_INFORMATION *info = (void *)buffer;
    const char *str[3], *p, *end;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING key_name, value;
    WCHAR value_name[64];
    HANDLE user, key;
    NTSTATUS status;
    unsigned int i;
    ULONG len;

    if (!display) display = "wayland-0";
    if (!runtime || strchr(display, '/') || is_elevated() || open_current_user(&user)) return FALSE;
    RtlInitUnicodeString(&key_name, u"Software\\Wine\\Wayland");
    InitializeObjectAttributes(&attr, &key_name, OBJ_CASE_INSENSITIVE, user, NULL);
    status = NtOpenKey(&key, KEY_QUERY_VALUE, &attr);
    NtClose(user);
    if (status) return FALSE;
    socket_value_name("Shell", display, value_name);
    RtlInitUnicodeString(&value, value_name);
    status = NtQueryValueKey(key, &value, KeyValuePartialInformation, info, sizeof(buffer), &len);
    NtClose(key);
    if (status || info->Type != REG_BINARY) return FALSE;

    p = (const char *)info->Data;
    end = p + info->DataLength;
    for (i = 0; i < ARRAY_SIZE(str); ++i)
    {
        str[i] = p;
        if (!(p = memchr(p, 0, end - p))) return FALSE;
        ++p;
    }
    if (p != end || strcmp(str[0], runtime) || strcmp(str[1], display)) return FALSE;
    if (!*str[2] || strlen(str[2]) >= size || strchr(str[2], '/') || !strcmp(str[2], display)) return FALSE;
    strcpy(name, str[2]);
    return TRUE;
}

static void zone_size(void *data, struct xx_zone_v1 *zone, int32_t width, int32_t height)
{
    process_wayland.zone_width = width;
    process_wayland.zone_height = height;
    /* Re-place live items after changes to the compositor's coordinate space. */
    wayland_zones_reposition();
}

static void zone_handle_event(void *data, struct xx_zone_v1 *zone, const char *handle)
{
    free(zone_handle);
    zone_handle = strdup(handle);
    TRACE("shared zone handle %s\n", debugstr_a(handle));
}

static void zone_done_event(void *data, struct xx_zone_v1 *zone)
{
    zone_done = TRUE;
}

static void zone_item_rejected(void *data, struct xx_zone_v1 *zone, struct xx_zone_item_v1 *item)
{
    WARN("Compositor rejected zone item %p\n", item);
}

static void zone_item_entered(void *data, struct xx_zone_v1 *zone, struct xx_zone_item_v1 *item) {}

static void zone_item_left(void *data, struct xx_zone_v1 *zone, struct xx_zone_item_v1 *item)
{
    /* Item user data is an HWND, never a freed surface pointer. */
    HWND hwnd = wl_proxy_get_user_data((struct wl_proxy *)item);
    struct wayland_win_data *win = wayland_win_data_get(hwnd);
    if (!win) return;
    if (win->wayland_surface && win->wayland_surface->zone_item == item)
    {
        xx_zone_v1_add_item(zone, item);
        win->wayland_surface->zone_following = FALSE;
        wayland_zone_place(win->wayland_surface);
        wl_surface_commit(win->wayland_surface->wl_surface);
        wl_display_flush(process_wayland.wl_display);
    }
    wayland_win_data_release(win);
}

static const struct xx_zone_v1_listener zone_listener =
{
    zone_size, zone_handle_event, zone_done_event,
    zone_item_rejected, zone_item_entered, zone_item_left
};

void wayland_zones_init(void)
{
    HANDLE user, key = NULL, mutex = NULL;
    OBJECT_ATTRIBUTES attr;
    UNICODE_STRING name, value;
    WCHAR value_name[64], lock_name[96];
    char buffer[4096];
    KEY_VALUE_PARTIAL_INFORMATION *info = (void *)buffer;
    ULONG size;
    unsigned int i;
    struct wayland_output *output;
    struct wl_output *primary = NULL;

    if (!process_wayland.zone_manager) return;
    /* Serialize creation across Wine processes, including terminal launches.
     * Values are scoped to the socket this process is connected to, not to inherited environment tokens. */
    socket_value_name("Zone", process_wayland.socket_name, value_name);
    RtlInitUnicodeString(&value, value_name);
    /* one of Wine's internal locks (wine/internal_lock.h), out of \BaseNamedObjects */
    snprintf(buffer, sizeof(buffer), WINE_INTERNAL_LOCK_DIR_FMT "WineWaylandZones", NtCurrentTeb()->Peb->SessionId);
    for (i = 0; i < ARRAY_SIZE(lock_name) - 1 && (lock_name[i] = buffer[i]); ++i) {}
    lock_name[i] = 0;
    RtlInitUnicodeString(&name, lock_name);
    InitializeObjectAttributes(&attr, &name, OBJ_OPENIF | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NtCreateMutant(&mutex, MUTANT_ALL_ACCESS, &attr, FALSE) < 0) return;
    if (NtWaitForSingleObject(mutex, FALSE, NULL) < 0) { NtClose(mutex); return; }
    if (!open_current_user(&user))
    {
        RtlInitUnicodeString(&name, u"Software\\Wine\\Wayland");
        InitializeObjectAttributes(&attr, &name, OBJ_CASE_INSENSITIVE, user, NULL);
        if (!NtCreateKey(&key, KEY_ALL_ACCESS, &attr, 0, NULL, REG_OPTION_VOLATILE, NULL))
        {
            if (!NtQueryValueKey(key, &value, KeyValuePartialInformation, info, sizeof(buffer), &size) &&
                info->Type == REG_BINARY && info->DataLength &&
                info->DataLength <= sizeof(buffer) - offsetof(KEY_VALUE_PARTIAL_INFORMATION, Data) &&
                !info->Data[info->DataLength - 1])
                process_wayland.zone = xx_zone_manager_v1_get_zone_from_handle(
                    process_wayland.zone_manager, (char *)info->Data);
        }
        NtClose(user);
    }
    if (process_wayland.zone)
    {
        xx_zone_v1_add_listener(process_wayland.zone, &zone_listener, NULL);
        wl_display_roundtrip_queue(process_wayland.wl_display, process_wayland.wl_event_queue);
        if (!zone_done || !zone_handle || !*zone_handle || process_wayland.zone_width < 0)
        {
            xx_zone_v1_destroy(process_wayland.zone);
            process_wayland.zone = NULL;
        }
    }
    if (!process_wayland.zone)
    {
        pthread_mutex_lock(&process_wayland.output_mutex);
        wl_list_for_each(output, &process_wayland.output_list, link)
            if (!output->current.logical_x && !output->current.logical_y) { primary = output->wl_output; break; }
        pthread_mutex_unlock(&process_wayland.output_mutex);
        zone_done = FALSE;
        process_wayland.zone = xx_zone_manager_v1_get_zone(process_wayland.zone_manager, primary);
        xx_zone_v1_add_listener(process_wayland.zone, &zone_listener, NULL);
        wl_display_roundtrip_queue(process_wayland.wl_display, process_wayland.wl_event_queue);
    }
    if (key)
    {
        if (zone_done && zone_handle && *zone_handle && process_wayland.zone_width >= 0)
            NtSetValueKey(key, &value, 0, REG_BINARY, zone_handle, strlen(zone_handle) + 1);
        NtClose(key);
    }
    NtReleaseMutant(mutex, NULL);
    NtClose(mutex);
}

static void item_extents(void *data, struct xx_zone_item_v1 *item,
                         int32_t top, int32_t bottom, int32_t left, int32_t right)
{
    struct wayland_win_data *win = wayland_win_data_get(data);
    if (!win) return;
    if (win->wayland_surface && win->wayland_surface->zone_item == item)
    {
        /* with another frame the same Win32 place is another one for the compositor */
        if (win->wayland_surface->zone_frame.left != left || win->wayland_surface->zone_frame.top != top)
            win->wayland_surface->zone_following = FALSE;
        win->wayland_surface->zone_frame.left = left;
        win->wayland_surface->zone_frame.top = top;
    }
    wayland_win_data_release(win);
}

/* the window is where the compositor has put it (zone_following). A program that does not know the DPI takes the place in
 * its own, larger units, so it comes out beside the given one: that is the given place then */
static BOOL is_given_place(struct wayland_surface *surface)
{
    int x = surface->window.rect.left, y = surface->window.rect.top;

    if (x == surface->zone_follow.x && y == surface->zone_follow.y) return TRUE;
    if (!surface->zone_follow_pending || abs(x - surface->zone_follow.x) > surface->zone_follow_unit ||
        abs(y - surface->zone_follow.y) > surface->zone_follow_unit) return FALSE;
    surface->zone_follow.x = x;
    surface->zone_follow.y = y;
    return TRUE;
}

static void item_position(void *data, struct xx_zone_item_v1 *item, int32_t x, int32_t y)
{
    struct wayland_win_data *win = wayland_win_data_get(data);
    UINT dpi = NtUserGetDpiForWindow(data), raw_dpi, context;
    RECT rect;
    POINT point;
    if (!win) return;
    if (!win->wayland_surface || win->wayland_surface->zone_item != item)
    { wayland_win_data_release(win); return; }
    TRACE("hwnd %p zone position %d,%d\n", data, x, y);
    /* add_item emits an initial position before the first placement commit. */
    if (win->wayland_surface->zone_initial_position)
    {
        win->wayland_surface->zone_initial_position = FALSE;
        wayland_win_data_release(win);
        return;
    }
    /* Not the initial one above: that is a placeholder, and the first request must reach the compositor even when it
     * asks for the same place (it is what marks the window as placed by Wine). */
    win->wayland_surface->zone_reported.x = x;
    win->wayland_surface->zone_reported.y = y;
    /* The place of a maximized, full-screen or minimized window says nothing about where it goes when it is restored: that is
     * asked for even if it is the same place. */
    win->wayland_surface->zone_has_reported = !win->wayland_surface->window.minimized &&
        !((win->wayland_surface->window.state | win->wayland_surface->current.state) &
        (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED | WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN));
    /* Hosted proxies reconcile actual native geometry through the bridge.
     * An older zone placement echo must not undo a newer Win32 move/cancel.
     * Only those with the Windows frame, which the shell marks for as long as they live (their caption goes in full
     * screen). A native that draws its own frame is moved and sized by the compositor with its host when it asks for that.
     * A resize by the left edge brings the size with a configure and the place with this event; taking the size only, the
     * next one asked for the old place again (BINT-123). Older echoes are told apart below. */
    if (win->wayland_surface->wex_window && NtUserGetProp(data, WEX_WAYLAND_HOST_PROP) &&
        NtUserGetProp(data, WEX_WAYLAND_RESIZE_ENABLE_PROP))
    {
        wayland_win_data_release(win);
        return;
    }
    /* Where the compositor keeps a minimized window is not a place on Win32's desktop. Taking it moved a window that was
     * started minimized to another monitor, and it was maximized there. */
    if (win->wayland_surface->window.minimized)
    {
        wayland_win_data_release(win);
        return;
    }
    /* The compositor places a maximized or fullscreen toplevel itself. A position reported while either side is in
     * such a state is not the restored window's place: taking it would move the window that Win32 has just
     * restored (or maximized) back to where it was. */
    if ((win->wayland_surface->window.state | win->wayland_surface->current.state) &
        (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED | WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN))
    {
        wayland_win_data_release(win);
        return;
    }
    /* The echo of a position this driver asked for moves nothing: the Win32 rectangle already is what was asked, and
     * converting the compositor's number back at another moment's scale (an output's scale changes before the surface's)
     * only moved the window. Only a position of the compositor's own (a drag, a clamp) is converted.
     * The newest request is the one the compositor is honouring: its echo ends the matter and the older requests are
     * forgotten, so a window that the user then drags back to where an older request put it is a move like any other.
     * Until that echo arrives an older request's echo may still come (the compositor answers in order, the driver may
     * already have asked for something newer): it is stale and does not undo the newer move. At most 8 are kept: a
     * request is answered within a frame or two, so a few are ever in flight. */
    {
        struct wayland_surface *surface = win->wayland_surface;
        unsigned int i;
        for (i = 0; i < surface->zone_request_count; i++)
        {
            if (surface->zone_requests[i].x != x || surface->zone_requests[i].y != y) continue;
            if (i == surface->zone_request_count - 1)
            {
                surface->zone_requests[0] = surface->zone_requests[i];
                surface->zone_request_count = 1;
            }
            wayland_win_data_release(win);
            return;
        }
        /* A position of the compositor's own: the requests protect nothing any more. Forgetting them lets a later report
         * equal to one of them (a clamp to the corner the program once asked for, a drag back) be the move it is. One of
         * them may still be on its way, in a drag the compositor does not wait: its echo then counts as a move too, and
         * it is one, reports come in the order in which the compositor has moved the window. */
        surface->zone_request_count = 0;
    }
    point.x = x + win->wayland_surface->zone_frame.left - win->wayland_surface->window_geometry_offset.x;
    point.y = y + win->wayland_surface->zone_frame.top - win->wayland_surface->window_geometry_offset.y;
    /* the compositor's logical position to Win32 pixels with the scale of the output the point is on, not the
     * surface's: with outputs of different scales the surface's scale is that of the output it was last on, and a
     * logical position on another output then came out multiplied by the wrong factor (a window moved to the 150%
     * output was sent to 1.5 times its place and requested back, KNOWN_BUGS B208) */
    {
        POINT mapped;
        if (wayland_output_layout_map(point, FALSE, win->wayland_surface->window.scale, &mapped)) point = mapped;
        else point = map_point_from_surface(win->wayland_surface, point);
    }
    /* One place on its way is enough: once the process has its connection, only the thread of waylanddrv_unix_read_events
     * dispatches this queue, and it waits for NtUserSetWindowPos below before it reads the next report. */
    win->wayland_surface->zone_follow = point;
    win->wayland_surface->zone_follow_from.x = win->wayland_surface->window.rect.left;
    win->wayland_surface->zone_follow_from.y = win->wayland_surface->window.rect.top;
    raw_dpi = NtUserGetWinMonitorDpi(data, MDT_RAW_DPI);
    win->wayland_surface->zone_follow_unit = dpi && raw_dpi > dpi ? (raw_dpi + dpi - 1) / dpi : 0;
    win->wayland_surface->zone_following = win->wayland_surface->zone_follow_pending = TRUE;
    rect = win->rects.window;
    /* The Wayland surface may start inside the Win32 window rectangle. */
    point.x -= win->rects.visible.left - rect.left;
    point.y -= win->rects.visible.top - rect.top;
    wayland_win_data_release(win);
    if (point.x != rect.left || point.y != rect.top)
    {
        /* the place is in raw pixels, the thread's own coordinates can be scaled */
        context = NtUserSetThreadDpiAwarenessContext(NTUSER_DPI_PER_MONITOR_AWARE);
        NtUserSetWindowPos(data, 0, point.x, point.y, 0, 0,
                           SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        NtUserSetThreadDpiAwarenessContext(context);
    }
    /* Its thread has taken the place, or the program has refused or changed it (WM_WINDOWPOSCHANGING): then the compositor
     * is asked for the place where the window is. */
    if (!(win = wayland_win_data_get(data))) return;
    if (win->wayland_surface && win->wayland_surface->zone_item == item && win->wayland_surface->zone_following)
    {
        struct wayland_surface *surface = win->wayland_surface;

        BOOL given = is_given_place(surface);

        surface->zone_follow_pending = FALSE;
        if (!given)
        {
            wayland_zone_place(surface);
            wl_surface_commit(surface->wl_surface);
            wl_display_flush(process_wayland.wl_display);
        }
    }
    wayland_win_data_release(win);
}

static void item_position_failed(void *data, struct xx_zone_item_v1 *item)
{ WARN("Compositor refused position for hwnd %p\n", data); }
static void item_closed(void *data, struct xx_zone_item_v1 *item) {}
static const struct xx_zone_item_v1_listener item_listener =
{ item_extents, item_position, item_position_failed, item_closed };

void wayland_zone_create_item(struct wayland_surface *surface)
{
    if (!process_wayland.zone || process_wayland.zone_width < 0 || process_wayland.zone_height < 0) return;
    surface->zone_item = xx_zone_manager_v1_get_zone_item(process_wayland.zone_manager, surface->xdg_toplevel);
    surface->zone_initial_position = TRUE;
    surface->zone_has_reported = surface->zone_following = FALSE;
    surface->zone_output_id = 0;
    xx_zone_item_v1_add_listener(surface->zone_item, &item_listener, surface->hwnd);
    xx_zone_v1_add_item(process_wayland.zone, surface->zone_item);
}

/* Asks for a position, and keeps it to know its echo (item_position). */
static void request_position(struct wayland_surface *surface, POINT point)
{
    if (!surface->zone_request_count || surface->zone_requests[surface->zone_request_count - 1].x != point.x ||
        surface->zone_requests[surface->zone_request_count - 1].y != point.y)
    {
        if (surface->zone_request_count == ARRAY_SIZE(surface->zone_requests))
        {
            memmove(surface->zone_requests, surface->zone_requests + 1,
                    (ARRAY_SIZE(surface->zone_requests) - 1) * sizeof(*surface->zone_requests));
            surface->zone_request_count--;
        }
        surface->zone_requests[surface->zone_request_count++] = point;
    }
    xx_zone_item_v1_set_position(surface->zone_item, point.x, point.y);
}

/* Before a window is maximized, and when a maximized one has been moved to another monitor: there the compositor only takes the
 * output, for which the request's corner counts.
 * xdg_toplevel.set_maximized has no output: the compositor maximizes a window on the output it is on, and takes one of its own
 * choice (the one with the pointer) for a window that it has not shown yet. Win32 has chosen the monitor already: put the
 * window on it first. Where on it does not matter, Win32 asks for the window's place when it is restored. The compositor
 * takes the output that the window's middle is on: a window wider or higher than the output is centred on it. */
void wayland_zone_choose_output(struct wayland_surface *surface)
{
    struct wayland_output *output;
    uint32_t id = surface->zone_output_id;
    int width = 0, height = 0;
    BOOL found = FALSE;
    POINT point;
    UINT scale;

    if (!surface->zone_item || surface->window.minimized) return;
    if (surface->wex_window && NtUserGetProp(surface->hwnd, WEX_WAYLAND_HOST_PROP)) return;
    if (!wayland_output_scale_for_rect(&surface->window.rect, TRUE, &id, &scale)) return;
    /* a window without a picture may be placed, but its size is not known to the compositor, and so not its middle */
    if (id == surface->zone_output_id && surface->content_width) return;
    /* a maximized window's present size is not the one it is placed with */
    if (!((surface->current.state | (surface->state_asked ? surface->asked_state : 0)) &
          (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED | WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)))
    {
        width = surface->content_width / surface->window.scale;
        height = surface->content_height / surface->window.scale;
    }
    pthread_mutex_lock(&process_wayland.output_mutex);
    wl_list_for_each(output, &process_wayland.output_list, link)
        if (output->global_id == id)
        {
            point.x = output->current.logical_x + min(0, (output->current.logical_w - width) / 2);
            point.y = output->current.logical_y + min(0, (output->current.logical_h - height) / 2);
            found = TRUE;
            break;
        }
    pthread_mutex_unlock(&process_wayland.output_mutex);
    if (!found) return;
    TRACE("hwnd %p to output %u at %d,%d to be maximized there\n", surface->hwnd, id, point.x, point.y);
    surface->zone_output_id = id;
    surface->zone_has_reported = surface->zone_following = FALSE;
    request_position(surface, point);
}

void wayland_zone_place(struct wayland_surface *surface)
{
    uint32_t id;
    UINT scale;
    POINT point;
    if (!surface->zone_item || surface->window.minimized) return;
    /* The compositor places a maximized or fullscreen toplevel (window.rect may also still be the old state's
     * rectangle here); a hosted frame is placed by Win32 in every state. */
    if ((surface->window.state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED | WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)) &&
        !(surface->wex_window && NtUserGetProp(surface->hwnd, WEX_WAYLAND_HOST_PROP)))
        return;
    id = surface->zone_output_id;
    if (wayland_output_scale_for_rect(&surface->window.rect, TRUE, &id, &scale)) surface->zone_output_id = id;
    point.x = surface->window.rect.left;
    point.y = surface->window.rect.top;
    /* Where the compositor has put it: asking for that place in turn sent a step of a drag back that was over by then
     * (between outputs of different scales also rounded), and the window stayed behind the pointer or was sent to another
     * output (BINT-109). A program that has moved its window elsewhere meanwhile does ask. */
    if (surface->zone_following)
    {
        if (is_given_place(surface)) return;
        if (surface->zone_follow_pending && point.x == surface->zone_follow_from.x && point.y == surface->zone_follow_from.y) return;
        surface->zone_following = FALSE;
    }
    {   /* Win32 pixels to the compositor's logical position, output by output (see item_position) */
        POINT mapped;
        if (wayland_output_layout_map(point, TRUE, surface->window.scale, &mapped)) point = mapped;
        else point = map_point_to_surface(surface, point);
    }
    TRACE("hwnd %p request zone position %d,%d\n", surface->hwnd, point.x, point.y);
    point.x += surface->window_geometry_offset.x - surface->zone_frame.left;
    point.y += surface->window_geometry_offset.y - surface->zone_frame.top;
    /* Already there, and nothing else asked for since: every Win32 position change and surface reconfigure comes
     * here, most of them with an unchanged position, and each request costs a round trip and an echo. A newer request
     * for another place still in flight (the newest request differs) means the report is stale: send. */
    if (surface->zone_has_reported && surface->zone_reported.x == point.x && surface->zone_reported.y == point.y &&
        (!surface->zone_request_count ||
         (surface->zone_requests[surface->zone_request_count - 1].x == point.x &&
          surface->zone_requests[surface->zone_request_count - 1].y == point.y)))
    {
        TRACE("hwnd %p already at zone position %d,%d\n", surface->hwnd, point.x, point.y);
        return;
    }
    request_position(surface, point);
}
