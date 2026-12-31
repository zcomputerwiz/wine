/*
 * Wayland window handling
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
#include <errno.h>
#include <stdlib.h>
#include <time.h>

#include "ntstatus.h"

#include "waylanddrv.h"
#include "wexwayland.h"

#include "wine/debug.h"
#include "wine/wex_opaque_bars.h"

WINE_DEFAULT_DEBUG_CHANNEL(waylanddrv);


static int wayland_win_data_cmp_rb(const void *key,
                                   const struct rb_entry *entry)
{
    HWND key_hwnd = (HWND)key; /* cast to work around const */
    const struct wayland_win_data *entry_win_data =
        RB_ENTRY_VALUE(entry, const struct wayland_win_data, entry);

    if (key_hwnd < entry_win_data->hwnd) return -1;
    if (key_hwnd > entry_win_data->hwnd) return 1;
    return 0;
}

static pthread_mutex_t win_data_mutex;
static struct rb_tree win_data_rb = { wayland_win_data_cmp_rb };

/* BNPAD-44 diagnostic: a thread that waits for win_data_mutex more than 10 s reports it once, with the owner's thread and
 * the function that took it and the window surface locks (win32u) both threads hold, then keeps waiting. The mutex is
 * recursive: the owner is recorded by the outermost lock. */
static struct
{
    DWORD tid;
    const char *func;
    HWND hwnd;
    unsigned int depth;
} win_data_owner;

/* A window surface flush runs under win32u's user lock (update_surface_region keeps the window locked while it sets
 * the shape, and the shape flushes), and the driver's own paths call into win32u with win_data_mutex held (a window
 * thread in WindowPosChanged takes the user lock for a style or a property). The flush waiting for win_data_mutex
 * without a limit is the other half of that cycle (BNPAD-44), so it waits at most FLUSH_WAIT_MS. That is a deadlock
 * breaker, not a contention policy: only a cycle holds the lock for a second. The surface keeps its bounds when the
 * flush gives up (they are only reset after a flush succeeded) and the next flush draws them. */
#define FLUSH_WAIT_MS 1000

static void win_data_lock(const char *func, HWND hwnd);

static BOOL win_data_lock_wait(const char *func, HWND hwnd, unsigned int ms)
{
    struct timespec ts;

    lock_order_acquire(WINE_LOCK_WIN_DATA, func);
    if (pthread_mutex_trylock(&win_data_mutex))
    {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += (long)ms * 1000000;
        ts.tv_sec += ts.tv_nsec / 1000000000;
        ts.tv_nsec %= 1000000000;
        if (pthread_mutex_timedlock(&win_data_mutex, &ts))
        {
            /* the owner is read without the lock: it is a log line */
            WARN("win_data_mutex busy for %u ms, thread %04x in %s (window %p) not flushing window %p now, held by thread %04x in %s (window %p)\n",
                 ms, (unsigned int)HandleToULong(NtCurrentTeb()->ClientId.UniqueThread), func, hwnd, hwnd,
                 (unsigned int)win_data_owner.tid, win_data_owner.func ? win_data_owner.func : "?", win_data_owner.hwnd);
            lock_order_release(WINE_LOCK_WIN_DATA);
            return FALSE;
        }
    }
    if (!win_data_owner.depth++)
    {
        win_data_owner.tid = HandleToULong(NtCurrentTeb()->ClientId.UniqueThread);
        win_data_owner.func = func;
        win_data_owner.hwnd = hwnd;
    }
    return TRUE;
}

static void win_data_lock(const char *func, HWND hwnd)
{
    DWORD tid = HandleToULong(NtCurrentTeb()->ClientId.UniqueThread);
    struct timespec ts;

    lock_order_acquire(WINE_LOCK_WIN_DATA, func);
    if (pthread_mutex_trylock(&win_data_mutex))
    {
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 10;
        if (pthread_mutex_timedlock(&win_data_mutex, &ts) == ETIMEDOUT)
        {
            char theirs[256], mine[256];
            DWORD owner = win_data_owner.tid;
            const char *owner_func = win_data_owner.func ? win_data_owner.func : "?";
            HWND owner_hwnd = win_data_owner.hwnd;

            window_surface_diag_held(owner, theirs, sizeof(theirs));
            window_surface_diag_held(tid, mine, sizeof(mine));
            ERR("BNPAD-44: thread %04x in %s (window %p) waited over 10 s for win_data_mutex, held by thread %04x in %s"
                " (window %p); surface locks of the owner: %s; of the waiter: %s\n", (unsigned int)tid, func, hwnd,
                (unsigned int)owner, owner_func, owner_hwnd, theirs, mine);
            pthread_mutex_lock(&win_data_mutex);
        }
    }
    if (!win_data_owner.depth++)
    {
        win_data_owner.tid = tid;
        win_data_owner.func = func;
        win_data_owner.hwnd = hwnd;
    }
}

static void win_data_unlock(void)
{
    if (!--win_data_owner.depth)
    {
        win_data_owner.tid = 0;
        win_data_owner.func = NULL;
        win_data_owner.hwnd = NULL;
    }
    pthread_mutex_unlock(&win_data_mutex);
    lock_order_release(WINE_LOCK_WIN_DATA);
}

void wayland_zones_reposition(void)
{
    struct wayland_win_data *data;
    win_data_lock(__func__, NULL);
    RB_FOR_EACH_ENTRY(data, &win_data_rb, struct wayland_win_data, entry)
    {
        if (!data->wayland_surface || !data->wayland_surface->zone_item) continue;
        data->wayland_surface->zone_following = FALSE;   /* the outputs changed: the same place has another number */
        wayland_zone_place(data->wayland_surface);
        wl_surface_commit(data->wayland_surface->wl_surface);
    }
    win_data_unlock();
}

/* An output's state changed (its scale, mode or place): choose every toplevel's scale again (wayland_surface_update_scale,
 * on the window's thread). The compositor sends a surface its new preferred scale before the output's own events, so the
 * choice made on that hint still read the output's old scale and kept it (a live change from 100% to 150% left every window
 * at 100%, upscaled by the compositor). */
void wayland_surfaces_choose_scale(void)
{
    struct wayland_win_data *data;
    win_data_lock(__func__, NULL);
    RB_FOR_EACH_ENTRY(data, &win_data_rb, struct wayland_win_data, entry)
    {
        if (!data->wayland_surface || data->wayland_surface->preferred_scale <= 0 ||
            data->wayland_surface->role != WAYLAND_SURFACE_ROLE_TOPLEVEL) continue;
        /* With the switch on a top-level window's scale is the effective DPI of the window's monitor, set at move or
         * create time; the compositor's hint is not chosen from here. */
        if (wayland_experimental_dpi()) continue;
        NtUserPostMessage(data->hwnd, WM_WAYLAND_CHOOSE_SCALE, 0, 0);
    }
    win_data_unlock();
}

/***********************************************************************
 *           wayland_win_data_create
 *
 * Create a data window structure for an existing window.
 */
static struct wayland_win_data *wayland_win_data_create(HWND hwnd, const struct window_rects *rects)
{
    struct wayland_win_data *data;
    struct rb_entry *rb_entry;
    HWND parent;

    /* Don't create win data for desktop or HWND_MESSAGE windows. */
    if (!(parent = NtUserGetAncestor(hwnd, GA_PARENT))) return NULL;
    if (parent != NtUserGetDesktopWindow() && !NtUserGetAncestor(parent, GA_PARENT))
        return NULL;

    if (!(data = calloc(1, sizeof(*data)))) return NULL;

    data->hwnd = hwnd;
    data->rects = *rects;

    win_data_lock(__func__, hwnd);

    /* Check that another thread hasn't already created the wayland_win_data. */
    if ((rb_entry = rb_get(&win_data_rb, hwnd)))
    {
        free(data);
        return RB_ENTRY_VALUE(rb_entry, struct wayland_win_data, entry);
    }

    rb_put(&win_data_rb, hwnd, &data->entry);

    TRACE("hwnd=%p\n", data->hwnd);

    return data;
}

/***********************************************************************
 *           wayland_win_data_destroy
 */
static void wayland_win_data_destroy(struct wayland_win_data *data)
{
    TRACE("hwnd=%p\n", data->hwnd);

    rb_remove(&win_data_rb, &data->entry);

    win_data_unlock();

    if (data->wayland_surface) wayland_surface_destroy(data->wayland_surface);
    if (data->window_contents) wayland_shm_buffer_unref(data->window_contents);
    free(data);
}

/***********************************************************************
 *           wayland_win_data_get
 *
 * Lock and return the data structure associated with a window.
 */
struct wayland_win_data *wayland_win_data_get_diag(HWND hwnd, const char *func)
{
    struct rb_entry *entry;

    win_data_lock(func, hwnd);
    if ((entry = rb_get(&win_data_rb, hwnd)))
        return RB_ENTRY_VALUE(entry, struct wayland_win_data, entry);
    win_data_unlock();

    return NULL;
}

/***********************************************************************
 *           wayland_win_data_release
 *
 * Release the data returned by wayland_win_data_get.
 */
void wayland_win_data_release(struct wayland_win_data *data)
{
    assert(data);
    win_data_unlock();
}

/* Whether a maximized window has a size of its own, from the program's WM_GETMINMAXINFO or because the program moved or sized
 * it: win32u's rule (update_maximized_pos), in the window's own pixels. xdg_toplevel's maximized windows have the
 * compositor's size, so for the compositor such a window is an ordinary one. */
static BOOL misses_work_area(HWND hwnd)
{
    UINT context = NtUserSetThreadDpiAwarenessContext(NtUserGetWindowDpiAwarenessContext(hwnd));
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    BOOL ret = FALSE;
    RECT rect;

    if (NtUserGetWindowRect(hwnd, &rect, NtUserCallHwnd(hwnd, NtUserCallHwnd_GetDpiForWindow)) &&
        NtUserGetMonitorInfo(NtUserMonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi))
        ret = rect.left > mi.rcWork.left || rect.top > mi.rcWork.top ||
              rect.right < mi.rcWork.right || rect.bottom < mi.rcWork.bottom;
    NtUserSetThreadDpiAwarenessContext(context);
    return ret;
}

/* The compositor's maximized size can miss the work area too: rounded at a fractional scale, or before the work area has
 * followed a new scale. win32u may round the rectangle again for a window that is not DPI-aware. */
static BOOL is_maximized_config_rect(const struct wayland_win_data *data, const RECT *rect)
{
    const RECT *config = &data->maximized_config_rect;

    return !IsRectEmpty(config) && abs(rect->left - config->left) <= 2 && abs(rect->top - config->top) <= 2 &&
           abs(rect->right - config->right) <= 2 && abs(rect->bottom - config->bottom) <= 2;
}

static void wayland_win_data_get_config(struct wayland_win_data *data,
                                        struct wayland_window_config *conf)
{
    enum wayland_surface_config_state window_state = 0;
    DWORD style;

    conf->rect = data->rects.visible;
    conf->client_rect = data->rects.client;
    style = NtUserGetWindowLongW(data->hwnd, GWL_STYLE);

    TRACE("window=%s style=%#x\n", wine_dbgstr_rect(&conf->rect), style);

    conf->minimized = !!(style & WS_MINIMIZE);

    /* The fullscreen state is implied by the window position and style. */
    if (data->is_fullscreen)
    {
        /* The host of a native that draws its own frame has no caption: the shell says when it is full screen. Maximized on
         * a monitor without a taskbar it covers it just the same, and the native would be told full screen (BINT-128). */
        if ((style & WS_MAXIMIZE) && ((style & WS_CAPTION) == WS_CAPTION ||
            (NtUserGetProp(data->hwnd, WEX_WAYLAND_HOST_PROP) && !NtUserGetProp(data->hwnd, WEX_WAYLAND_FULLSCREEN_HOST_PROP))))
            window_state |= WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;
        else if (!(style & WS_MINIMIZE))
            window_state |= WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN;
    }
    else if ((style & WS_MAXIMIZE) && !data->own_maximized_size)
    {
        window_state |= WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;
    }

    conf->resizeable = data->resizeable;
    conf->state = window_state;
    conf->visible = (style & WS_VISIBLE) == WS_VISIBLE;
    conf->managed = data->managed;
    conf->surface_width = data->surface_width;
    conf->surface_height = data->surface_height;
}

static void reapply_cursor_clipping(void)
{
    RECT rect;
    UINT context = NtUserSetThreadDpiAwarenessContext(NTUSER_DPI_PER_MONITOR_AWARE);
    if (NtUserGetClipCursor(&rect)) NtUserClipCursor(&rect);
    NtUserSetThreadDpiAwarenessContext(context);
}

static BOOL wayland_win_data_create_wayland_surface(struct wayland_win_data *data, struct wayland_surface *owner_surface,
                                                    struct wayland_surface **retired)
{
    struct wayland_surface *surface;
    enum wayland_surface_role role;
    BOOL visible;
    DWORD exstyle = NtUserGetWindowLongW(data->hwnd, GWL_EXSTYLE);
    struct wl_region *input_region;

    TRACE("hwnd=%p\n", data->hwnd);

    visible = ((NtUserGetWindowLongW(data->hwnd, GWL_STYLE) & WS_VISIBLE) == WS_VISIBLE) &&
               (!(exstyle & WS_EX_LAYERED) || data->layered_attribs_set);

    if (!visible) role = WAYLAND_SURFACE_ROLE_NONE;
    else if (owner_surface && !(process_wayland.wex_manager &&
             wex_window_manager_v1_get_version(process_wayland.wex_manager) >= 4 &&
             NtUserGetProp(data->hwnd, WEX_WAYLAND_NATIVE_PROP))) role = WAYLAND_SURFACE_ROLE_SUBSURFACE;
    else role = WAYLAND_SURFACE_ROLE_TOPLEVEL;

    /* we can temporarily clear the role of a surface but cannot assign a different one after it's set */
    if ((surface = data->wayland_surface) && role && surface->role && surface->role != role)
    {
        /* The old surface is destroyed by the caller, after it released win_data_mutex, and only once the client
         * surfaces were updated: update_client_surfaces takes win32u's surfaces_lock, and a thread holding that lock
         * calls the driver's client surface update, which takes win_data_mutex (B290, the order of
         * wayland_surface_update_scale). The client surfaces are reattached when win32u updates them again after
         * WindowPosChanged.
         */
        data->wayland_surface = NULL;
        *retired = surface;
    }

    if (!(surface = data->wayland_surface) && !(surface = wayland_surface_create(data->hwnd))) return FALSE;

    /* Pass through mouse events for layered, transparent windows, to match
     * Windows behavior. */
    input_region = ((exstyle & WS_EX_TRANSPARENT) && (exstyle & WS_EX_LAYERED)) ?
                   wl_compositor_create_region(process_wayland.wl_compositor) :
                   NULL;
    wl_surface_set_input_region(surface->wl_surface, input_region);
    if (input_region) wl_region_destroy(input_region);

    wayland_win_data_get_config(data, &surface->window);

    /* If the window is a visible toplevel make it a wayland
     * xdg_toplevel. Otherwise keep it role-less to avoid polluting the
     * compositor with empty xdg_toplevels. */
    switch (role)
    {
    case WAYLAND_SURFACE_ROLE_NONE:
        wayland_surface_clear_role(surface);
        break;
    case WAYLAND_SURFACE_ROLE_TOPLEVEL:
        wayland_surface_make_toplevel(surface);
        break;
    case WAYLAND_SURFACE_ROLE_SUBSURFACE:
        wayland_surface_make_subsurface(surface, owner_surface);
        break;
    }

    /* Size/position changes affect the effective pointer constraint, so update
     * it as needed. */
    if (data->hwnd == NtUserGetForegroundWindow()) reapply_cursor_clipping();

    TRACE("hwnd=%p surface=%p=>%p\n", data->hwnd, data->wayland_surface, surface);
    data->wayland_surface = surface;
    return TRUE;
}

/* The output a full-screen window is on in Win32. Without one the compositor takes the output of its own choice, for a new
 * window the one with the pointer. */
static struct wl_output *fullscreen_output(struct wayland_surface *surface, uint32_t *output_id)
{
    struct wl_output *wl_output = NULL;
    struct wayland_output *output;
    uint32_t id = surface->scale_output_id;
    UINT scale;

    *output_id = 0;
    if (!wayland_output_scale_for_rect(&surface->window.rect, TRUE, &id, &scale)) return NULL;
    pthread_mutex_lock(&process_wayland.output_mutex);
    wl_list_for_each(output, &process_wayland.output_list, link)
        if (output->global_id == id) { wl_output = output->wl_output; *output_id = id; break; }
    pthread_mutex_unlock(&process_wayland.output_mutex);
    return wl_output;
}

static void wayland_surface_update_state_toplevel(struct wayland_surface *surface)
{
    BOOL processing_config = surface->processing.serial &&
                             !surface->processing.processed;
    /* The state the compositor has the window in, or will have once it has done what we asked for. A config that was
     * processed becomes the current one only with the window's next picture, which may be long in coming. */
    enum wayland_surface_config_state state = surface->state_asked ? surface->asked_state
                                            : surface->processing.serial ? surface->processing.state
                                            : surface->current.state;
    enum wayland_surface_config_state asked = state;

    TRACE("hwnd=%p window_state=%#x %s state=%#x\n",
          surface->hwnd, surface->window.state,
          surface->state_asked ? "asked" : surface->processing.serial ? "processing" : "current", state);

    /* If we are not processing a compositor requested config, use the
     * window state to determine and update the Wayland state. */
    if (!processing_config)
    {
        xdg_toplevel_set_min_size(surface->xdg_toplevel, 0, 0);
        xdg_toplevel_set_max_size(surface->xdg_toplevel, 0, 0);

         /* First do all state unsettings, before setting new state. Some
          * Wayland compositors misbehave if the order is reversed. */
        if (!(surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
            (state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
            !surface->window.minimized)
        {
            xdg_toplevel_unset_maximized(surface->xdg_toplevel);
            asked &= ~WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;
        }
        if (!(surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
            (state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
            !surface->window.minimized)
        {
            xdg_toplevel_unset_fullscreen(surface->xdg_toplevel);
            asked &= ~WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN;
        }

        if ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
           !(state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED))
        {
            wayland_zone_choose_output(surface);
            xdg_toplevel_set_maximized(surface->xdg_toplevel);
            asked |= WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED;
        }
        if ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
           !(state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN))
        {
            struct wl_output *output = fullscreen_output(surface, &surface->fullscreen_output_id);

            xdg_toplevel_set_fullscreen(surface->xdg_toplevel, output);
            asked |= WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN;
        }
        if (asked != state)
        {
            surface->state_asked = TRUE;
            surface->asked_state = asked;
        }
        if (surface->window.minimized)
        {
            xdg_toplevel_set_minimized(surface->xdg_toplevel);
        }
    }
    else
    {
        surface->processing.processed = TRUE;
    }

    /* maximized already, and moved to another output */
    if ((surface->window.state & state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) &&
        !((surface->window.state | state) & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) && surface->content_width)
        wayland_zone_choose_output(surface);

    /* full screen already, and moved to another output */
    if ((surface->window.state & state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
        !surface->window.minimized)
    {
        uint32_t id;
        struct wl_output *output = fullscreen_output(surface, &id);

        if (output && id != surface->fullscreen_output_id)
        {
            TRACE("hwnd=%p full screen on output %u, was %u\n", surface->hwnd, id, surface->fullscreen_output_id);
            surface->fullscreen_output_id = id;
            xdg_toplevel_set_fullscreen(surface->xdg_toplevel, output);
        }
    }
}

static void wayland_win_data_update_wayland_state(struct wayland_win_data *data)
{
    struct wayland_surface *surface = data->wayland_surface;

    switch (surface->role)
    {
    case WAYLAND_SURFACE_ROLE_NONE:
        break;
    case WAYLAND_SURFACE_ROLE_TOPLEVEL:
        if (!surface->xdg_surface) break; /* surface role has been cleared */
        wayland_surface_update_state_toplevel(surface);
        break;
    case WAYLAND_SURFACE_ROLE_SUBSURFACE:
        TRACE("hwnd=%p subsurface owner=%p\n", surface->hwnd, surface->owner_hwnd);
        /* Although subsurfaces don't have a dedicated surface config mechanism,
         * we use the config fields to mark them as updated. */
        surface->processing.serial = 1;
        surface->processing.processed = TRUE;
        break;
    }

    wl_display_flush(process_wayland.wl_display);
}

static BOOL is_managed(HWND hwnd)
{
    struct wayland_win_data *data = wayland_win_data_get(hwnd);
    BOOL ret = data && data->managed;
    if (data) wayland_win_data_release(data);
    return ret;
}

static HWND *build_hwnd_list(void)
{
    NTSTATUS status;
    HWND *list;
    ULONG count = 128;

    for (;;)
    {
        if (!(list = malloc(count * sizeof(*list)))) return NULL;
        status = NtUserBuildHwndList(0, 0, 0, 0, 0, count, list, &count);
        if (!status) return list;
        free(list);
        if (status != STATUS_BUFFER_TOO_SMALL) return NULL;
    }
}

static BOOL has_owned_popups(HWND hwnd)
{
    HWND *list;
    UINT i;
    BOOL ret = FALSE;

    if (!(list = build_hwnd_list())) return FALSE;

    for (i = 0; list[i] != HWND_BOTTOM; i++)
    {
        if (list[i] == hwnd) break;  /* popups are always above owner */
        if (NtUserGetWindowRelative(list[i], GW_OWNER) != hwnd) continue;
        if ((ret = is_managed(list[i]))) break;
    }

    free(list);
    return ret;
}

static inline HWND get_active_window(void)
{
    GUITHREADINFO info;
    info.cbSize = sizeof(info);
    return NtUserGetGUIThreadInfo(GetCurrentThreadId(), &info) ? info.hwndActive : 0;
}

/***********************************************************************
 *		is_window_managed
 *
 * Check if a given window should be managed
 */
static BOOL is_window_managed(HWND hwnd, UINT swp_flags, BOOL fullscreen)
{
    DWORD style, ex_style;

    /* child windows are not managed */
    style = NtUserGetWindowLongW(hwnd, GWL_STYLE);
    if ((style & (WS_CHILD|WS_POPUP)) == WS_CHILD) return FALSE;
    /* activated windows are managed */
    if (!(swp_flags & (SWP_NOACTIVATE|SWP_HIDEWINDOW))) return TRUE;
    if (hwnd == get_active_window()) return TRUE;
    /* windows with caption are managed */
    if ((style & WS_CAPTION) == WS_CAPTION) return TRUE;
    /* windows with thick frame are managed */
    if (style & WS_THICKFRAME) return TRUE;
    if (style & WS_POPUP)
    {
        /* popup with sysmenu == caption are managed */
        if (style & WS_SYSMENU) return TRUE;
        /* full-screen popup windows are managed */
        if (fullscreen) return TRUE;
    }
    /* application windows are managed */
    ex_style = NtUserGetWindowLongW(hwnd, GWL_EXSTYLE);
    if (ex_style & WS_EX_APPWINDOW) return TRUE;
    /* The private shell compositor can position nonactivating topmost
     * overlays independently. Explorer's Alt+Tab UI must not become a
     * subsurface clipped by a hosted native frame's client hole. */
    if (process_wayland.wex_manager && (ex_style & WS_EX_TOPMOST)) return TRUE;
    /* With the shell compositor a popup stays a toplevel it places above the owner (unmanaged here only means
     * no activation). As a subsurface of its owner it would share the owner's stack with the owner's other
     * subsurfaces (WinUI islands, client surfaces), which are all placed directly above the owner on every update,
     * so an update of the popup or of any of them reorders them: the popup lands under an island placed before it
     * (Notepad's menu under its status bar, BINT-18). One without an owner would become a subsurface of whatever window
     * lies behind its corner, as soon as it is not active, and go when that window goes. */
    if (process_wayland.wex_manager && (style & WS_POPUP)) return TRUE;
    /* windows that own popups are managed */
    if (has_owned_popups(hwnd)) return TRUE;
    /* default: not managed */
    return FALSE;
}

/***********************************************************************
 *           WAYLAND_DestroyWindow
 */
void WAYLAND_DestroyWindow(HWND hwnd)
{
    struct wayland_win_data *data;

    TRACE("%p\n", hwnd);

    wayland_layers_window_destroyed(hwnd);
    if (!(data = wayland_win_data_get(hwnd))) return;
    wayland_win_data_destroy(data);
}

/***********************************************************************
 *           WAYLAND_WindowPosChanging
 */
BOOL WAYLAND_WindowPosChanging(HWND hwnd, UINT swp_flags, BOOL shaped, const struct window_rects *rects)
{
    struct wayland_win_data *data = wayland_win_data_get(hwnd);

    TRACE("hwnd %p, swp_flags %04x, shaped %u, rects %s\n", hwnd, swp_flags, shaped, debugstr_window_rects(rects));

    if (!data && !(data = wayland_win_data_create(hwnd, rects)))
        return hwnd == NtUserGetDesktopWindow();  /* asked for its surface, it says that it has none */

    wayland_win_data_release(data);

    return TRUE;
}

/***********************************************************************
 *           wayland_surface_reapply_maximized
 *
 * Win32 restores a minimized window to the maximized size of the monitor. The
 * compositor's size may be smaller (panels), and as the window never stopped
 * being maximized for it, no configure comes: apply the last one again.
 * Returns whether WM_WAYLAND_CONFIGURE has to be posted.
 */
static BOOL wayland_surface_reapply_maximized(struct wayland_surface *surface)
{
    const enum wayland_surface_config_state mask = WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED |
                                                   WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN;
    const RECT *config = &surface->current.rect;
    RECT rect;

    if (!wayland_surface_is_toplevel(surface) || surface->wex_window) return FALSE;
    if (surface->window.minimized || !surface->current.serial) return FALSE;
    if (surface->requested.serial || surface->processing.serial) return FALSE; /* a newer one */
    if ((surface->window.state & mask) != WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED ||
        (surface->current.state & mask) != WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) return FALSE;
    if (IsRectEmpty(config)) return FALSE;

    rect = map_rect_to_surface(surface, surface->window.rect);
    if (rect.right - rect.left == config->right - config->left &&
        rect.bottom - rect.top == config->bottom - config->top) return FALSE;

    TRACE("hwnd=%p size %s, maximized config %s\n", surface->hwnd, wine_dbgstr_rect(&rect), wine_dbgstr_rect(config));
    surface->requested = surface->current;
    surface->requested.processed = FALSE;
    return TRUE;
}

/***********************************************************************
 *           WAYLAND_WindowPosChanged
 */
void WAYLAND_WindowPosChanged(HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,
                              const struct window_rects *new_rects, struct window_surface *surface)
{
    HWND owner = NtUserGetAncestor(hwnd, GA_ROOT);
    struct wayland_surface *owner_surface;
    struct wayland_win_data *data, *owner_data;
    BOOL managed, fullscreen = swp_flags & WINE_SWP_FULLSCREEN;
    BOOL dpi_toplevel = FALSE, was_minimized, reapply = FALSE, expose = FALSE;
    struct wayland_surface *retired = NULL;
    BOOL maximized, own_size;
    int bars[4] = {0};
    DWORD style;

    TRACE("hwnd %p new_rects %s after %p flags %08x\n", hwnd, debugstr_window_rects(new_rects), insert_after, swp_flags);

    wayland_stack_changed();   /* SetParent, ShowWindow and the changes of the z-order all come here */

    /* Get the managed state with win_data unlocked, as is_window_managed
     * may need to query win_data information about other HWNDs and thus
     * acquire the lock itself internally. */
    if (!(managed = is_window_managed(hwnd, swp_flags, fullscreen)) && surface) owner = owner_hint;

    style = NtUserGetWindowLongW(hwnd, GWL_STYLE);
    maximized = (style & WS_MAXIMIZE) && !(style & WS_MINIMIZE);
    own_size = maximized && misses_work_area(hwnd);
    if (surface && wayland_window_dwm_alpha(hwnd))
        wex_get_opaque_bars(hwnd, new_rects->client.right - new_rects->client.left,
                            new_rects->client.bottom - new_rects->client.top, bars);

    if (!(data = wayland_win_data_get(hwnd))) return;
    /* Only a change of the window counts: when the work area has changed, the window is about to be maximized again. */
    if (!maximized || !data->maximized || !EqualRect(&data->rects.window, &new_rects->window))
        data->own_maximized_size = own_size && !is_maximized_config_rect(data, &new_rects->window);
    data->maximized = maximized;
    owner_data = owner && owner != hwnd ? wayland_win_data_get(owner) : NULL;
    owner_surface = owner_data ? owner_data->wayland_surface : NULL;

    data->rects = *new_rects;
    memcpy(data->opaque_bars, bars, sizeof(bars));
    data->is_fullscreen = fullscreen;
    data->resizeable = swp_flags & WINE_SWP_RESIZABLE;
    data->managed = managed;
    was_minimized = data->wayland_surface && data->wayland_surface->window.minimized;

    if (!surface)
    {
        if (data->wayland_surface)
        {
            wayland_surface_destroy(data->wayland_surface);
            data->wayland_surface = NULL;
        }
    }
    else if (wayland_win_data_create_wayland_surface(data, owner_surface, &retired))
    {
        wayland_win_data_update_wayland_state(data);
        if (was_minimized) reapply = wayland_surface_reapply_maximized(data->wayland_surface);
        /* A CSD host's entire client is a hole, so changing its size need not
         * produce any GDI damage. Real gedit shrinks to the 150% work area
         * during startup; keep its transparent proxy extent current using the
         * same dummy-content path as native client surfaces. SSD frame pixels
         * still require their ordinary paint/transaction, never a dummy. */
        if (data->wayland_surface->wex_window && NtUserGetProp(hwnd, WEX_WAYLAND_HOST_PROP) &&
            !data->wayland_surface->window.minimized &&
            EqualRect(&data->wayland_surface->window.rect, &data->wayland_surface->window.client_rect))
            wayland_surface_ensure_contents(data->wayland_surface);
        wayland_wex_update(data->wayland_surface, insert_after, swp_flags);
        /* A pure move can reuse the existing buffer without another paint.
         * Apply zone placement now, including rollback after Escape. */
        if (!(swp_flags & SWP_NOMOVE) && (swp_flags & SWP_NOSIZE) &&
            data->wayland_surface->zone_item && data->wayland_surface->content_width)
        {
            wayland_zone_place(data->wayland_surface);
            wl_surface_commit(data->wayland_surface->wl_surface);
            wl_display_flush(process_wayland.wl_display);
        }
        /* moved: the output it is on (and so its scale) may have changed (wayland_surface_update_scale) */
        if (!wayland_experimental_dpi() &&
            data->wayland_surface->preferred_scale > 0 &&
            data->wayland_surface->role == WAYLAND_SURFACE_ROLE_TOPLEVEL &&
            (!data->wayland_surface->scale_output_id ||
             new_rects->window.left != data->wayland_surface->scale_origin.x ||
             new_rects->window.top != data->wayland_surface->scale_origin.y))
            NtUserPostMessage(hwnd, WM_WAYLAND_CHOOSE_SCALE, 0, 0);
        dpi_toplevel = data->wayland_surface->role == WAYLAND_SURFACE_ROLE_TOPLEVEL;
        /* A new subsurface has no initial configure that would bring what was drawn before (UpdateLayeredWindow of a
         * window that was not shown yet, or another surface of the window). */
        expose = data->wayland_surface->role == WAYLAND_SURFACE_ROLE_SUBSURFACE && data->window_contents &&
                 !data->wayland_surface->content_width;
    }

    if (owner_data) wayland_win_data_release(owner_data);
    wayland_win_data_release(data);
    if (reapply) NtUserPostMessage(hwnd, WM_WAYLAND_CONFIGURE, 0, 0);
    /* a surface whose role changed: detach the client surfaces from it, then destroy it, without win_data_mutex */
    if (retired)
    {
        update_client_surfaces(hwnd);
        wayland_surface_destroy(retired);
    }
    if (expose) NtUserExposeWindowSurface(hwnd, 0, NULL);
    /* With the switch on, a top-level window's scale is the effective DPI of the window's monitor: set it here, on the
     * same path as the compositor's preferred scale, so the viewport and buffers update as they do today. */
    if (dpi_toplevel && wayland_experimental_dpi())
        wayland_surface_update_scale(hwnd);
}

static void wayland_configure_window(HWND hwnd)
{
    struct wayland_surface *surface;
    INT width, height;
    UINT flags = 0;
    uint32_t state;
    DWORD style;
    BOOL needs_enter_size_move = FALSE;
    BOOL needs_exit_size_move = FALSE;
    BOOL restoring_from_minimize = FALSE;
    BOOL move_to_work_area = FALSE, own_maximized_size;
    struct wayland_win_data *data;
    RECT rect, surface_rect;

    if (!(data = wayland_win_data_get(hwnd))) return;
    if (!(surface = data->wayland_surface))
    {
        wayland_win_data_release(data);
        return;
    }

    if (!wayland_surface_is_toplevel(surface))
    {
        TRACE("missing xdg_toplevel, returning\n");
        wayland_win_data_release(data);
        return;
    }

    if (!surface->requested.serial)
    {
        TRACE("requested configure event already handled, returning\n");
        wayland_win_data_release(data);
        return;
    }

    /* Only a config that is applied again is acknowledged already. The window
     * may have been minimized or restored since it was posted. */
    if (surface->requested.acked &&
        (surface->window.minimized ||
         (surface->window.state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED |
                                   WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)) != WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED))
    {
        TRACE("hwnd=%p no longer maximized, returning\n", hwnd);
        memset(&surface->requested, 0, sizeof(surface->requested));
        wayland_win_data_release(data);
        return;
    }

    /* The program has changed its mind since: this is the answer to an earlier request, and the one to the last request
     * follows. wexcomp answers each; another compositor may refuse one, and then this would wait for ever. */
    if (surface->state_asked && surface->wex_window && surface->current.serial && !surface->requested.acked &&
        !(surface->requested.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
        ((surface->requested.state ^ surface->asked_state) & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED))
    {
        TRACE("hwnd=%p state %#x is not the one asked for, %#x\n", hwnd, surface->requested.state, surface->asked_state);
        memset(&surface->requested, 0, sizeof(surface->requested));
        wayland_win_data_release(data);
        return;
    }

    /* the compositor's answer, or its own wish; one that is applied again is neither */
    if (!surface->requested.acked) surface->state_asked = FALSE;
    surface->processing = surface->requested;
    memset(&surface->requested, 0, sizeof(surface->requested));

    /* wex views restore only through explicit client activation. A configure
     * after minimize may merely acknowledge geometry or a work-area change. */
    if (surface->wex_window && surface->window.minimized)
    {
        surface->current = surface->processing;
        memset(&surface->processing, 0, sizeof(surface->processing));
        wayland_surface_ack_current(surface);
        wayland_win_data_release(data);
        return;
    }

    /* The hosted frame controller owns Win32 maximize/restore geometry. An
     * xdg state acknowledgement can still contain the old frame size; applying
     * it with NOSENDCHANGING would bypass the controller and undo its matching
     * native-ready frame (reproduced with real foot work-area maximize). */
    if (surface->wex_window && NtUserGetProp(hwnd, WEX_WAYLAND_HOST_PROP) &&
        NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_ENABLE_PROP) &&
        surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE)
    {
        surface->processing.processed = TRUE;
        if (wayland_surface_reconfigure(surface))
        {
            if (data->window_contents && !data->window_contents->busy)
            {
                wayland_surface_attach_shm(surface, data->window_contents, NULL);
                wl_surface_damage_buffer(surface->wl_surface, 0, 0,
                    data->window_contents->width, data->window_contents->height);
            }
            wl_surface_commit(surface->wl_surface);
            wayland_wex_flush_activation(surface);
        }
        wl_display_flush(process_wayland.wl_display);
        wayland_win_data_release(data);
        return;
    }

    state = surface->processing.state;
    /* Ignore size hints if we don't have a state that requires strict
     * size adherence, in order to avoid spurious resizes. The config that
     * ends a resize has its last size. */
    if (state || surface->resizing)
    {
        width = surface->processing.rect.right - surface->processing.rect.left;
        height = surface->processing.rect.bottom - surface->processing.rect.top;
    }
    else
    {
        width = height = 0;
    }

    if ((state & WAYLAND_SURFACE_CONFIG_STATE_RESIZING) && !surface->resizing)
    {
        surface->resizing = TRUE;
        needs_enter_size_move = TRUE;
    }

    if (!(state & WAYLAND_SURFACE_CONFIG_STATE_RESIZING) && surface->resizing)
    {
        surface->resizing = FALSE;
        needs_exit_size_move = TRUE;
    }

    /* Transitions between normal/max/fullscreen may entail a frame change. */
    if ((state ^ surface->current.state) &
        (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED |
         WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN))
    {
        flags |= SWP_FRAMECHANGED;
    }

    surface_rect = map_rect_to_surface(surface, surface->window.rect);

    /* If the window is already fullscreen and its size is compatible with what
     * the compositor is requesting, don't force a resize, since some applications
     * are very insistent on a particular fullscreen size (which may not match
     * the monitor size). */
    if ((surface->window.state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN) &&
        wayland_surface_config_is_compatible(&surface->processing, surface_rect,
                                             surface->window.state))
    {
        flags |= SWP_NOSIZE;
    }

    /* Detect a restore from an application-initiated minimize: the last
     * requested config placed the window at the offscreen sentinel position
     * with WS_MINIMIZE, and the compositor is now sending a configure. Ack
     * the configure to avoid a protocol violation and send SC_RESTORE so
     * Win32 runs the full restore sequence (clearing WS_MINIMIZE, restoring
     * position/size, sending WM_SIZE, etc.), which triggers a new configure
     * cycle. Only a window that becomes active is being restored: minimizing
     * the active one brings a configure too, which says that it no longer is. */
    restoring_from_minimize = surface->window.rect.left <= -32000 &&
                              surface->window.rect.top  <= -32000 &&
                              surface->window.minimized;
    if (restoring_from_minimize)
    {
        BOOL activated = surface->processing.activated;

        TRACE("hwnd=%p configure while minimized, activated=%d\n", hwnd, activated);
        surface->current = surface->processing;
        memset(&surface->processing, 0, sizeof(surface->processing));
        wayland_surface_ack_current(surface);
        wayland_win_data_release(data);
        if (activated) send_message(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
        return;
    }

    SetRect(&rect, 0, 0, width, height);
    rect = map_rect_from_surface(surface, rect);
    OffsetRect(&rect, data->rects.window.left, data->rects.window.top);

    /* Compositor maximize dimensions describe the visible frame. Win32's
     * maximized window rectangle also includes its invisible resize borders. */
    if (surface->wex_window && width && height && (state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED))
    {
        RECT borders = {0};
        UINT dpi = NtUserCallHwnd(hwnd, NtUserCallHwnd_GetDpiForWindow);
        DWORD style = NtUserGetWindowLongW(hwnd, GWL_STYLE);
        if (style & WS_THICKFRAME)
        {
            /* the rectangles here are in raw pixels, the thread's own coordinates can be scaled */
            UINT context = NtUserSetThreadDpiAwarenessContext(NTUSER_DPI_PER_MONITOR_AWARE);
            UINT raw_dpi = NtUserGetWinMonitorDpi(hwnd, MDT_RAW_DPI);
            MONITORINFO mi = {.cbSize = sizeof(mi)};
            HMONITOR monitor = NtUserMonitorFromRect(&data->rects.window, MONITOR_DEFAULTTONEAREST);
            RECT work;
            NtUserAdjustWindowRect(&borders, WS_THICKFRAME | WS_BORDER, FALSE, 0, dpi);
            if (dpi && raw_dpi && dpi != raw_dpi)
            {
                borders.left = borders.left * (INT)raw_dpi / (INT)dpi;
                borders.top = borders.top * (INT)raw_dpi / (INT)dpi;
                borders.right = borders.right * (INT)raw_dpi / (INT)dpi;
                borders.bottom = borders.bottom * (INT)raw_dpi / (INT)dpi;
            }
            /* of the monitor the window is on, not of the primary one */
            if (monitor && NtUserGetMonitorInfo(monitor, &mi)) work = mi.rcWork;
            else NtUserSystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
            NtUserSetThreadDpiAwarenessContext(context);
            rect.right += borders.right - borders.left;
            rect.bottom += borders.bottom - borders.top;
            OffsetRect(&rect, work.left + borders.left - rect.left, work.top + borders.top - rect.top);
            move_to_work_area = TRUE;
        }
    }

    if (state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) data->maximized_config_rect = rect;
    own_maximized_size = data->own_maximized_size;
    wayland_win_data_release(data);

    TRACE("processing=%dx%d,%#x\n", width, height, state);

    if (needs_enter_size_move) send_message(hwnd, WM_ENTERSIZEMOVE, 0, 0);
    if (needs_exit_size_move) send_message(hwnd, WM_EXITSIZEMOVE, 0, 0);

    flags |= SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOMOVE;
    if (move_to_work_area) flags &= ~SWP_NOMOVE;
    if (rect.left == rect.right || rect.bottom == rect.top) flags |= SWP_NOSIZE;

    style = NtUserGetWindowLongW(hwnd, GWL_STYLE);
    /* maximized with a size of its own: an ordinary window for the compositor, and it stays maximized for the program */
    if (own_maximized_size && !(state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED | WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN)))
        flags |= SWP_NOSIZE;
    else if (!(state & WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED) != !(style & WS_MAXIMIZE)
        && !(state & WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN))
        NtUserSetWindowLong(hwnd, GWL_STYLE, style ^ WS_MAXIMIZE, FALSE);

    /* The Wayland maximized and fullscreen states are very strict about
     * surface size, so don't let the application override it. The tiled state
     * is not as strict, but it indicates a strong size preference, so try to
     * respect it. */
    if (state & (WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED |
                 WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN |
                 WAYLAND_SURFACE_CONFIG_STATE_TILED))
    {
        flags |= SWP_NOSENDCHANGING;
    }

    NtUserSetRawWindowPos(hwnd, rect, flags, FALSE);
}

/**********************************************************************
 *           wayland_scale_restore_rect
 *
 * A maximized window restores to the rectangle it had before: in the pixels of the scale it was maximized at. After an
 * output scale change keep the client area's device-independent size, as the shell does for restored windows (top left
 * kept, the frame keeps its physical metrics). Runs on the window's thread, which owns the restore rectangle.
 */
static void wayland_scale_restore_rect(HWND hwnd, UINT old_scale, UINT new_scale)
{
    WINDOWPLACEMENT wpl = { .length = sizeof(wpl) };
    DWORD style, ex_style;
    RECT frame = {0};
    int client_w, client_h;

    if (!old_scale || !new_scale || old_scale == new_scale) return;
    if (!NtUserGetWindowPlacement(hwnd, &wpl) || wpl.showCmd != SW_SHOWMAXIMIZED) return;
    style = NtUserGetWindowLongW(hwnd, GWL_STYLE);
    ex_style = NtUserGetWindowLongW(hwnd, GWL_EXSTYLE);
    if (!(style & WS_MAXIMIZE)) return;
    NtUserAdjustWindowRect(&frame, style, FALSE, ex_style, 0);
    client_w = wpl.rcNormalPosition.right - wpl.rcNormalPosition.left - (frame.right - frame.left);
    client_h = wpl.rcNormalPosition.bottom - wpl.rcNormalPosition.top - (frame.bottom - frame.top);
    if (client_w <= 0 || client_h <= 0) return;
    client_w = ((long long)client_w * new_scale + old_scale / 2) / old_scale;
    client_h = ((long long)client_h * new_scale + old_scale / 2) / old_scale;
    TRACE("hwnd %p restore rect %s, scale %u -> %u, client %dx%d\n", hwnd, wine_dbgstr_rect(&wpl.rcNormalPosition),
          old_scale, new_scale, client_w, client_h);
    wpl.rcNormalPosition.right = wpl.rcNormalPosition.left + client_w + (frame.right - frame.left);
    wpl.rcNormalPosition.bottom = wpl.rcNormalPosition.top + client_h + (frame.bottom - frame.top);
    NtUserSetWindowPlacement(hwnd, &wpl);
}

/**********************************************************************
 *           WAYLAND_WindowMessage
 */
LRESULT WAYLAND_WindowMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct wayland_win_data *data;
    BOOL clear;
    switch (msg)
    {
    case WM_WAYLAND_INIT_DISPLAY_DEVICES:
        NtUserCallNoParam(NtUserCallNoParam_DisplayModeChanged);
        return 0;
    case WM_WAYLAND_CONFIGURE:
        wayland_configure_window(hwnd);
        return 0;
    case WM_WAYLAND_WEX_UPDATE:
        /* A scale change refreshes a hosted frame's client-hole extents with a
         * frame change. Any other window keeps its Win32 frame: the
         * pointer-free refresh below updates its reserved edge and render
         * scale, wayland_surface_update_scale has exposed its surface again,
         * and with waylanddpi win32u changes its frame and surface itself
         * (update_window_state, WM_DPICHANGED): a frame change here would be
         * a second one (stock Wine has none). */
        if ((wp & SWP_FRAMECHANGED) && NtUserGetProp(hwnd, WEX_WAYLAND_HOST_PROP))
        {
            /* A preferred-scale change affects zone placement, the reserved
             * shell edge and client-hole extents even at unchanged Win32
             * geometry. Refresh on the owner thread, outside callback locks. */
            NtUserSetWindowPos(hwnd, 0, 0, 0, 0, 0,
                              SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                              SWP_NOACTIVATE | SWP_FRAMECHANGED);
            return 0;
        }
        if ((data = wayland_win_data_get(hwnd)))
        {
            /* Pointer-free refresh of current state. Destroyed/recreated
             * surfaces do not consume any callback's old surface pointer. */
            if (data->wayland_surface && data->wayland_surface->wex_window)
                wayland_wex_update(data->wayland_surface, HWND_TOP, wp & SWP_NOZORDER);
            wayland_win_data_release(data);
        }
        return 0;
    case WM_WAYLAND_WEX_RESIZE:
        wayland_wex_dispatch_resize(hwnd);
        return 0;
    case WM_WAYLAND_SCALE_RESTORE:
        wayland_scale_restore_rect(hwnd, wp, lp);
        return 0;
    case WM_WAYLAND_TELL_CURSOR:
        wayland_tell_cursor((HWND)wp, (HCURSOR)lp);
        return 0;
    case WM_WAYLAND_FOREIGN_CURSOR:
        wayland_set_foreign_cursor(hwnd, (HCURSOR)lp, wp);
        return 0;
    case WM_WAYLAND_CHOOSE_SCALE:
        wayland_surface_update_scale(hwnd);
        return 0;
    case WM_WAYLAND_SET_FOREGROUND:
        /* Private shell views are focused only in response to Wine's own
         * activation requests. A queued keyboard-enter is an acknowledgement,
         * not a new foreground decision; echoing stale enters back to the
         * compositor can endlessly alternate two windows during creation. */
        if (process_wayland.wex_manager) return 0;
        NtUserSetForegroundWindowInternal(hwnd);
        return 0;
    case WM_WAYLAND_CLEAR_FOREGROUND:
        clear = FALSE;
        if ((data = wayland_win_data_get(hwnd)))
        {
            if (data->wayland_surface && data->wayland_surface->wex_window &&
                data->wayland_surface->wex_activation_epoch == (unsigned int)wp &&
                (data->wayland_surface->wex_group != WEX_WINDOW_V1_GROUP_STATUS_ACTIVE ||
                 (data->wayland_surface->wex_focus == WEX_WINDOW_V1_FOCUS_TARGET_NONE &&
                  data->wayland_surface->wex_focus_epoch == (unsigned int)wp))) clear = TRUE;
            wayland_win_data_release(data);
        }
        /* On native-app focus, deactivate on the owning UI thread so the next
         * click can activate this window again. Reject old leave messages after
         * a new Wine activation or a focus change to another Wine window. */
        if (clear && !wayland_keyboard_get_focused_hwnd() && NtUserGetForegroundWindow() == hwnd)
        {
            if (wayland_desktop_has_input()) NtUserSetActiveWindow(NULL);
            else if ((data = wayland_win_data_get(hwnd)))
            {
                if (data->wayland_surface) data->wayland_surface->wex_keys_elsewhere = TRUE;
                wayland_win_data_release(data);
            }
        }
        return 0;
    case WM_WAYLAND_FOREIGN_FOREGROUND:
        clear = FALSE;
        if ((data = wayland_win_data_get(hwnd)))
        {
            if (data->wayland_surface &&
                data->wayland_surface->wex_activation_epoch == (unsigned int)wp &&
                data->wayland_surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE &&
                data->wayland_surface->wex_focus == WEX_WINDOW_V1_FOCUS_TARGET_NATIVE &&
                !(NtUserGetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) clear = TRUE;
            wayland_win_data_release(data);
        }
        if (clear && NtUserGetForegroundWindow() != hwnd) NtUserSetForegroundWindowInternal(hwnd);
        return 0;
    default:
        FIXME("got window msg %x hwnd %p wp %lx lp %lx\n", msg, hwnd, (long)wp, lp);
        return 0;
    }
}

/**********************************************************************
 *           WAYLAND_DesktopWindowProc
 */
LRESULT WAYLAND_DesktopWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return NtUserMessageCall(hwnd, msg, wp, lp, 0, NtUserDefWindowProc, FALSE);
}

/*****************************************************************
 *		WAYLAND_SetLayeredWindowAttributes
 */
void WAYLAND_SetLayeredWindowAttributes(HWND hwnd, COLORREF key, BYTE alpha, DWORD flags)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;

    if (!(data = wayland_win_data_get(hwnd))) return;

    if ((surface = data->wayland_surface))
        wayland_surface_set_opacity(surface, alpha, flags);
    if (data->client_surface && data->client_surface->client.toplevel == hwnd)
        wayland_client_surface_set_opacity(data->client_surface, alpha, flags);
    data->layered_attribs_set = TRUE;

    wayland_win_data_release(data);
}

static enum xdg_toplevel_resize_edge hittest_to_resize_edge(WPARAM hittest)
{
    switch (hittest)
    {
    case WMSZ_LEFT:        return XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
    case WMSZ_RIGHT:       return XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
    case WMSZ_TOP:         return XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    case WMSZ_TOPLEFT:     return XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT;
    case WMSZ_TOPRIGHT:    return XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT;
    case WMSZ_BOTTOM:      return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    case WMSZ_BOTTOMLEFT:  return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT;
    case WMSZ_BOTTOMRIGHT: return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT;
    default:               return XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    }
}

/*****************************************************************
 *		WAYLAND_SetWindowIcons
 */
void WAYLAND_SetWindowIcons(HWND hwnd, HICON icon, const ICONINFO *ii, HICON icon_small, const ICONINFO *ii_small)
{
    struct wayland_surface *surface;
    struct wayland_win_data *data;

    TRACE("hwnd=%p icon=%p ii=%p icon_small=%p ii_small=%p\n", hwnd, icon, ii, icon_small, ii_small);

    if (process_wayland.xdg_toplevel_icon_manager_v1)
    {
        if ((data = wayland_win_data_get(hwnd)))
        {
            if ((surface = data->wayland_surface))
            {
                wayland_surface_set_icon_buffer(surface, ICON_BIG, ii);
                if (icon_small) wayland_surface_set_icon_buffer(surface, ICON_SMALL, ii_small);
                if (wayland_surface_is_toplevel(surface))
                    wayland_surface_assign_icon(surface);
            }
            wayland_win_data_release(data);
        }
    }
}

/***********************************************************************
 *		WAYLAND_SetWindowStyle
 */
void WAYLAND_SetWindowStyle(HWND hwnd, INT offset, STYLESTRUCT *style)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;
    DWORD changed = style->styleNew ^ style->styleOld;

    if (hwnd == NtUserGetDesktopWindow()) return;
    if (!(data = wayland_win_data_get(hwnd))) return;

    /* Changing WS_EX_LAYERED resets attributes */
    if (offset == GWL_EXSTYLE && (changed & WS_EX_LAYERED))
    {
        if ((surface = data->wayland_surface))
            wayland_surface_set_opacity(surface, 0, 0);
        if (data->client_surface && data->client_surface->client.toplevel == hwnd)
            wayland_client_surface_set_opacity(data->client_surface, 0, 0);
        data->layered_attribs_set = FALSE;
    }

    wayland_win_data_release(data);
}

/*****************************************************************
 *		WAYLAND_SetWindowText
 */
void WAYLAND_SetWindowText(HWND hwnd, LPCWSTR text)
{
    struct wayland_surface *surface;
    struct wayland_win_data *data;

    TRACE("hwnd=%p text=%s\n", hwnd, wine_dbgstr_w(text));

    if ((data = wayland_win_data_get(hwnd)))
    {
        if ((surface = data->wayland_surface) && wayland_surface_is_toplevel(surface))
            wayland_surface_set_title(surface, text);
        wayland_win_data_release(data);
    }
}

/***********************************************************************
 *          WAYLAND_SysCommand
 */
LRESULT WAYLAND_SysCommand(HWND hwnd, WPARAM wparam, LPARAM lparam, const POINT *pos)
{
    LRESULT ret = -1;
    WPARAM command = wparam & 0xfff0;
    uint32_t button_serial;
    struct wl_seat *wl_seat;
    struct wayland_surface *surface;
    struct wayland_win_data *data;

    TRACE("cmd=%lx hwnd=%p, %lx, %lx\n",
          (long)command, hwnd, (long)wparam, lparam);

    /* Hosted native frames use Wine's move loop and zone geometry. The xdg
     * interactive move requires a live pointer serial, which a keyboard menu
     * command does not have, and cannot supply Win32 move-loop focus/lifetime. */
    if (process_wayland.wex_manager && (command == SC_MOVE || (command == SC_SIZE &&
         wex_window_manager_v1_get_version(process_wayland.wex_manager) >= 10 &&
         NtUserGetProp(hwnd, WEX_WAYLAND_RESIZE_ENABLE_PROP))) &&
        wex_window_manager_v1_get_version(process_wayland.wex_manager) >= 8 &&
        NtUserGetProp(hwnd, WEX_WAYLAND_HOST_PROP) &&
        (ULONG_PTR)NtUserGetProp(hwnd, WEX_WAYLAND_GROUP_PROP) == WEX_WAYLAND_GROUP_ACTIVE)
        return -1;

    /* win32u refuses to move or size a maximized window; the compositor would restore it, at its maximized size */
    if ((command == SC_MOVE || command == SC_SIZE) && (NtUserGetWindowLongW(hwnd, GWL_STYLE) & WS_MAXIMIZE)) return -1;

    pthread_mutex_lock(&process_wayland.pointer.mutex);
    if (process_wayland.pointer.focused_hwnd == hwnd)
        button_serial = process_wayland.pointer.button_serial;
    else
        button_serial = 0;
    pthread_mutex_unlock(&process_wayland.pointer.mutex);

    if (command == SC_MOVE || command == SC_SIZE)
    {
        if ((data = wayland_win_data_get(hwnd)))
        {
            pthread_mutex_lock(&process_wayland.seat.mutex);
            wl_seat = process_wayland.seat.wl_seat;
            if (wl_seat && (surface = data->wayland_surface) &&
                wayland_surface_is_toplevel(surface) && button_serial)
            {
                if (command == SC_MOVE)
                {
                    xdg_toplevel_move(surface->xdg_toplevel, wl_seat, button_serial);
                }
                else if (command == SC_SIZE)
                {
                    xdg_toplevel_resize(surface->xdg_toplevel, wl_seat, button_serial,
                                        hittest_to_resize_edge(wparam & 0x0f));
                }
            }
            pthread_mutex_unlock(&process_wayland.seat.mutex);
            wayland_win_data_release(data);
            ret = 0;
        }
    }

    wl_display_flush(process_wayland.wl_display);
    return ret;
}

/***********************************************************************
 *          WAYLAND_UpdateLayeredWindow
 */
void WAYLAND_UpdateLayeredWindow(HWND hwnd, BYTE alpha, UINT flags)
{
    struct wayland_win_data *data;
    struct wayland_surface *surface;

    if (!(data = wayland_win_data_get(hwnd))) return;

    if ((surface = data->wayland_surface))
        wayland_surface_set_opacity(surface, alpha, flags);

    wayland_win_data_release(data);
}

void set_client_surface(HWND hwnd, struct wayland_client_surface *new_client)
{
    HWND toplevel = new_client->client.toplevel;
    RECT rect = new_client->client.monitor_rect;
    struct wayland_client_surface *old_client;
    struct wayland_win_data *data;
    BOOL visible = FALSE;

    /* ownership is shared with the callers, the last caller to release
     * its reference will also destroy it and clear our pointer. */
    if(toplevel) visible = NtUserIsWindowVisible(hwnd);
    if (!(data = wayland_win_data_get(hwnd))) return;

    if (new_client != data->client_surface)
    {
        if ((old_client = data->client_surface))
            wayland_client_surface_attach(old_client, NULL, NULL);

        wayland_stack_changed();
        if ((data->client_surface = new_client))
        {
            COLORREF key;
            DWORD flags;
            BYTE alpha;

            if (toplevel == hwnd && NtUserGetLayeredWindowAttributes(hwnd, &key, &alpha, &flags))
                wayland_client_surface_set_opacity(new_client, alpha, flags);
            if (toplevel && visible)
                wayland_client_surface_attach(new_client, toplevel, &rect);
            else
                wayland_client_surface_attach(new_client, NULL, NULL);
        }
    }

    wayland_win_data_release(data);
}

/* Both functions below run in a window surface flush: they give up (return FALSE) when win_data_mutex stays taken for
 * FLUSH_WAIT_MS, see win_data_lock_wait. */
BOOL set_window_surface_contents(HWND hwnd, struct wayland_shm_buffer *shm_buffer,
                                 HRGN damage_region, HRGN opaque_region)
{
    struct wayland_surface *wayland_surface;
    struct wayland_win_data *data;
    struct rb_entry *entry;
    BOOL committed = FALSE;

    if (!win_data_lock_wait(__func__, hwnd, FLUSH_WAIT_MS)) return FALSE;
    if (!(entry = rb_get(&win_data_rb, hwnd)))
    {
        win_data_unlock();
        return FALSE;
    }
    data = RB_ENTRY_VALUE(entry, struct wayland_win_data, entry);

    /* Hosted native groups retain the normal frame buffer while minimized.
     * Painting Wine's iconic caption would shrink it and detach the native,
     * leaving restore with only an obsolete frame to activate. Do not replace
     * window_contents with that iconic buffer either. */
    if (data->wayland_surface && data->wayland_surface->window.minimized &&
        NtUserGetProp(hwnd, WEX_WAYLAND_HOST_PROP))
    {
        wayland_win_data_release(data);
        return TRUE;
    }

    if ((wayland_surface = data->wayland_surface))
    {
        if (wayland_surface_reconfigure(wayland_surface))
        {
            /* An active group's new logical client hole must reach the
             * compositor before its differently sized frame buffer. It can
             * retain both old roots until matching native content arrives. */
            if (wayland_surface->wex_group == WEX_WINDOW_V1_GROUP_STATUS_ACTIVE)
                wayland_wex_update_hosting(wayland_surface);
            wayland_surface_attach_shm(wayland_surface, shm_buffer, damage_region);
            if (opaque_region)
                wayland_surface_set_opaque_region(wayland_surface, opaque_region);
            else if (wayland_surface->has_opaque_region)
                wayland_surface_set_opaque_region(wayland_surface, NULL);
            wl_surface_commit(wayland_surface->wl_surface);
            wayland_wex_flush_activation(wayland_surface);
            committed = TRUE;
        }
        else
        {
            TRACE("Wayland surface not configured yet, not flushing\n");
        }
    }

    /* Update the latest window buffer for the wayland surface. Note that we
     * only care whether the buffer contains the latest window contents,
     * it's irrelevant if it was actually committed or not. */
    if (data->window_contents)
        wayland_shm_buffer_unref(data->window_contents);
    wayland_shm_buffer_ref((data->window_contents = shm_buffer));

    wayland_win_data_release(data);

    return committed;
}

BOOL get_window_surface_contents(HWND hwnd, struct wayland_shm_buffer **buffer)
{
    struct wayland_shm_buffer *shm_buffer = NULL;
    struct rb_entry *entry;

    *buffer = NULL;
    if (!win_data_lock_wait(__func__, hwnd, FLUSH_WAIT_MS)) return FALSE;
    if ((entry = rb_get(&win_data_rb, hwnd)))
    {
        struct wayland_win_data *data = RB_ENTRY_VALUE(entry, struct wayland_win_data, entry);
        if ((shm_buffer = data->window_contents)) wayland_shm_buffer_ref(shm_buffer);
    }
    win_data_unlock();

    *buffer = shm_buffer;
    return TRUE;
}

void wayland_window_init(void)
{
    pthread_mutexattr_t attr;

    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&win_data_mutex, &attr);
    pthread_mutexattr_destroy(&attr);
}

static const WCHAR dwm_alpha_prop[] =
    {'_','_','w','i','n','e','_','d','w','m','_','a','l','p','h','a',0};
static const WCHAR dwm_frame_prop[] =
    {'_','_','w','i','n','e','_','d','w','m','_','f','r','a','m','e',0};
static const WCHAR margin_props[4][32] =
{
    {'_','_','w','i','n','e','_','d','w','m','_','m','a','r','g','i','n','_','l','e','f','t',0},
    {'_','_','w','i','n','e','_','d','w','m','_','m','a','r','g','i','n','_','r','i','g','h','t',0},
    {'_','_','w','i','n','e','_','d','w','m','_','m','a','r','g','i','n','_','t','o','p',0},
    {'_','_','w','i','n','e','_','d','w','m','_','m','a','r','g','i','n','_','b','o','t','t','o','m',0}
};

BOOL wayland_window_dwm_alpha(HWND hwnd)
{
    return NtUserGetProp(hwnd, dwm_alpha_prop) != NULL;
}

HRGN wayland_window_get_dwm_opaque_region(HWND hwnd, const RECT *surface_rect)
{
    struct wayland_win_data *data;
    RECT client_rect = {0};
    RECT inner;
    int margins[4], bars[4] = {0};
    BOOL full_client_glass = FALSE;
    BOOL frame_is_glass = FALSE;
    int i;
    HRGN opaque_rgn;

    if ((data = wayland_win_data_get(hwnd)))
    {
        client_rect.left = data->rects.client.left - data->rects.visible.left;
        client_rect.top = data->rects.client.top - data->rects.visible.top;
        client_rect.right = client_rect.left + (data->rects.client.right - data->rects.client.left);
        client_rect.bottom = client_rect.top + (data->rects.client.bottom - data->rects.client.top);
        memcpy(bars, data->opaque_bars, sizeof(bars));
        wayland_win_data_release(data);
    }
    else
    {
        NtUserGetClientRect(hwnd, &client_rect, NtUserGetDpiForWindow(hwnd));
    }
    intersect_rect(&client_rect, &client_rect, surface_rect);

    for (i = 0; i < 4; i++)
    {
        LONG_PTR stored = (LONG_PTR)NtUserGetProp(hwnd, margin_props[i]);
        if (stored == 0x10000)
        {
            margins[i] = -1;
            full_client_glass = TRUE;
        }
        else if (stored > 0)
        {
            margins[i] = (int)(stored - 1);
            if (margins[i] < 0) full_client_glass = TRUE;
        }
        else
        {
            margins[i] = 0;
        }
    }

    if (NtUserGetProp(hwnd, dwm_frame_prop))
        frame_is_glass = TRUE;

    if (!full_client_glass)
    {
        inner.left = client_rect.left + margins[0];
        inner.top = client_rect.top + margins[2];
        inner.right = client_rect.right - margins[1];
        inner.bottom = client_rect.bottom - margins[3];

        if (inner.left < client_rect.left) inner.left = client_rect.left;
        if (inner.top < client_rect.top) inner.top = client_rect.top;
        if (inner.right > client_rect.right) inner.right = client_rect.right;
        if (inner.bottom > client_rect.bottom) inner.bottom = client_rect.bottom;
        if (inner.left >= inner.right || inner.top >= inner.bottom)
            SetRectEmpty(&inner);
    }
    else
    {
        SetRectEmpty(&inner);
    }

    if (frame_is_glass)
    {
        if (full_client_glass || IsRectEmpty(&inner))
            opaque_rgn = NtGdiCreateRectRgn(0, 0, 0, 0);
        else
            opaque_rgn = NtGdiCreateRectRgn(inner.left, inner.top, inner.right, inner.bottom);
        /* the menu bar and the scroll bars around the client area, also where the application extended the frame */
        if (bars[0] || bars[1] || bars[2] || bars[3])
        {
            RECT outer = {client_rect.left - bars[0], client_rect.top - bars[2], client_rect.right + bars[1], client_rect.bottom + bars[3]};
            HRGN bars_rgn, client_rgn;

            intersect_rect(&outer, &outer, surface_rect);
            bars_rgn = NtGdiCreateRectRgn(outer.left, outer.top, outer.right, outer.bottom);
            client_rgn = NtGdiCreateRectRgn(client_rect.left, client_rect.top, client_rect.right, client_rect.bottom);
            NtGdiCombineRgn(bars_rgn, bars_rgn, client_rgn, RGN_DIFF);
            NtGdiCombineRgn(opaque_rgn, opaque_rgn, bars_rgn, RGN_OR);
            NtGdiDeleteObjectApp(client_rgn);
            NtGdiDeleteObjectApp(bars_rgn);
        }
    }
    else
    {
        HRGN glass_rgn;
        opaque_rgn = NtGdiCreateRectRgn(surface_rect->left, surface_rect->top,
                                        surface_rect->right, surface_rect->bottom);
        if (full_client_glass || IsRectEmpty(&inner))
        {
            glass_rgn = NtGdiCreateRectRgn(client_rect.left, client_rect.top,
                                           client_rect.right, client_rect.bottom);
        }
        else
        {
            HRGN client_rgn = NtGdiCreateRectRgn(client_rect.left, client_rect.top,
                                                 client_rect.right, client_rect.bottom);
            HRGN inner_rgn = NtGdiCreateRectRgn(inner.left, inner.top,
                                                inner.right, inner.bottom);
            glass_rgn = NtGdiCreateRectRgn(0, 0, 0, 0);
            NtGdiCombineRgn(glass_rgn, client_rgn, inner_rgn, RGN_DIFF);
            NtGdiDeleteObjectApp(client_rgn);
            NtGdiDeleteObjectApp(inner_rgn);
        }
        NtGdiCombineRgn(opaque_rgn, opaque_rgn, glass_rgn, RGN_DIFF);
        NtGdiDeleteObjectApp(glass_rgn);
    }

    return opaque_rgn;
}
