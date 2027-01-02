/*
 * Wayland driver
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

#ifndef __WINE_WAYLANDDRV_H
#define __WINE_WAYLANDDRV_H

#ifndef __WINE_CONFIG_H
# error You must include config.h to use this header
#endif

#include <pthread.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbregistry.h>
#include "cursor-shape-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "xdg-toplevel-icon-v1-client-protocol.h"
#include "pointer-warp-v1-client-protocol.h"
#include "alpha-modifier-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "color-management-v1-client-protocol.h"
#include "xx-zones-v1-client-protocol.h"
#include "wex-window-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"

#include "windef.h"
#include "winbase.h"
#include "ntgdi.h"
#include "wine/gdi_driver.h"
#include "wine/list.h"
#include "wine/rbtree.h"

#include "unixlib.h"

/* We only use 4 byte formats. */
#define WINEWAYLAND_BYTES_PER_PIXEL 4

/**********************************************************************
 *          Globals
 */

extern char *process_name;
extern struct wayland process_wayland;
extern const struct user_driver_funcs waylanddrv_funcs;

/**********************************************************************
 *          Definitions for wayland types
 */

enum wayland_window_message
{
    WM_WAYLAND_INIT_DISPLAY_DEVICES = WM_WINE_FIRST_DRIVER_MSG,
    WM_WAYLAND_CONFIGURE,
    WM_WAYLAND_SET_FOREGROUND,
    WM_WAYLAND_CLEAR_FOREGROUND,
    WM_WAYLAND_FOREIGN_FOREGROUND,
    WM_WAYLAND_WEX_UPDATE,
    WM_WAYLAND_WEX_RESIZE,
    WM_WAYLAND_SCALE_RESTORE,   /* wp: the old scale, lp: the new one (thousandths of 1/120): convert the restore rect */
    WM_WAYLAND_CHOOSE_SCALE,    /* the window moved: choose its output (and so its scale) again */
    WM_WAYLAND_TELL_CURSOR,     /* to the window under the pointer, wp: the window that asks, lp: a cursor of the receiver's process */
    WM_WAYLAND_FOREIGN_CURSOR,  /* the answer, wp: its shape (wp_cursor_shape_device_v1), lp: the cursor */
};

enum wayland_surface_config_state
{
    WAYLAND_SURFACE_CONFIG_STATE_MAXIMIZED = (1 << 0),
    WAYLAND_SURFACE_CONFIG_STATE_RESIZING = (1 << 1),
    WAYLAND_SURFACE_CONFIG_STATE_TILED = (1 << 2),
    WAYLAND_SURFACE_CONFIG_STATE_FULLSCREEN = (1 << 3)
};

enum wayland_surface_role
{
    WAYLAND_SURFACE_ROLE_NONE,
    WAYLAND_SURFACE_ROLE_TOPLEVEL,
    WAYLAND_SURFACE_ROLE_SUBSURFACE,
};

struct wayland_keyboard
{
    struct wl_keyboard *wl_keyboard;
    struct xkb_context *xkb_context;
    struct xkb_state *xkb_state;
    HWND focused_hwnd;
    pthread_mutex_t mutex;
};

struct wayland_cursor
{
    struct wayland_shm_buffer *shm_buffer;
    struct wl_surface *wl_surface;
    struct wp_viewport *wp_viewport;
    int hotspot_x, hotspot_y;
};

struct wayland_pointer
{
    struct wl_pointer *wl_pointer;
    struct zwp_confined_pointer_v1 *zwp_confined_pointer_v1;
    struct zwp_locked_pointer_v1 *zwp_locked_pointer_v1;
    struct zwp_relative_pointer_v1 *zwp_relative_pointer_v1;
    struct wp_cursor_shape_device_v1 *wp_cursor_shape_device_v1;
    HCURSOR last_hcursor;       /* the last visible cursor of this process, and its shape if it is a standard one */
    uint32_t last_shape;
    HWND focused_hwnd;
    HWND constraint_hwnd;
    BOOL relative_mode;
    BOOL pending_warp;
    uint32_t enter_serial;
    uint32_t button_serial;
    unsigned int buttons_held;
    struct wayland_cursor cursor;
    double accum_x;
    double accum_y;
    pthread_mutex_t mutex;
};

struct wayland_text_input
{
    struct zwp_text_input_v3 *zwp_text_input_v3;
    struct
    {
        WCHAR *string;
        DWORD cursor_pos;
    } preedit, current_preedit;
    WCHAR *commit_string;
    HWND focused_hwnd;
    pthread_mutex_t mutex;
};

struct wayland_seat
{
    struct wl_seat *wl_seat;
    uint32_t global_id;
    pthread_mutex_t mutex;
};

struct wayland_data_device
{
    union
    {
        struct
        {
            struct zwlr_data_control_device_v1 *zwlr_data_control_device_v1;
            struct zwlr_data_control_source_v1 *zwlr_data_control_source_v1;
            struct zwlr_data_control_offer_v1 *clipboard_zwlr_data_control_offer_v1;
        };
        struct
        {
            struct wl_data_device *wl_data_device;
            struct wl_data_source *wl_data_source;
            struct wl_data_offer *clipboard_wl_data_offer;
        };
    };
    pthread_mutex_t mutex;
};

struct wayland
{
    BOOL initialized;
    struct wl_display *wl_display;
    const char *socket_name;  /* the socket wl_display was connected to, which WAYLAND_DISPLAY need not name */
    struct wl_event_queue *wl_event_queue;
    struct wl_registry *wl_registry;
    struct zxdg_output_manager_v1 *zxdg_output_manager_v1;
    struct wl_compositor *wl_compositor;
    struct xdg_wm_base *xdg_wm_base;
    struct wl_shm *wl_shm;
    struct wp_viewporter *wp_viewporter;
    struct wl_subcompositor *wl_subcompositor;
    struct wp_fractional_scale_manager_v1 *wp_fractional_scale_manager_v1;
    struct zwp_pointer_constraints_v1 *zwp_pointer_constraints_v1;
    struct zwp_relative_pointer_manager_v1 *zwp_relative_pointer_manager_v1;
    struct zwp_text_input_manager_v3 *zwp_text_input_manager_v3;
    struct zwlr_data_control_manager_v1 *zwlr_data_control_manager_v1;
    struct zwlr_screencopy_manager_v1 *zwlr_screencopy_manager_v1;
    struct wl_data_device_manager *wl_data_device_manager;
    struct xdg_toplevel_icon_manager_v1 *xdg_toplevel_icon_manager_v1;
    struct wp_cursor_shape_manager_v1 *wp_cursor_shape_manager_v1;
    struct wp_pointer_warp_v1 *wp_pointer_warp_v1;
    struct wp_alpha_modifier_v1 *wp_alpha_modifier_v1;
    struct wp_color_manager_v1 *wp_color_manager_v1;
    struct xx_zone_manager_v1 *zone_manager;
    struct wex_window_manager_v1 *wex_manager;
    struct wex_window_manager_v1 *wex_pointer_manager;  /* bound at 25, for get_pointer_position only */
    uint32_t wex_manager_id, wex_manager_version;  /* its global, bound again at 17 for layer effects */
    struct xx_zone_v1 *zone;
    int zone_width, zone_height;
    struct wayland_seat seat;
    struct wayland_keyboard keyboard;
    struct wayland_pointer pointer;
    struct wayland_text_input text_input;
    struct wayland_data_device data_device;
#ifdef WL_FIXES_ACK_GLOBAL_REMOVE
    struct wl_fixes *wl_fixes;
#endif
    struct wl_list output_list;
    /* Protects the output_list and the wayland_output.current states. */
    pthread_mutex_t output_mutex;
    LONG input_serial;
};

struct wayland_output_mode
{
    struct rb_entry entry;
    int32_t width;
    int32_t height;
    int32_t refresh;
};

struct wayland_output_state
{
    int modes_count;
    struct rb_tree modes;
    struct wayland_output_mode *current_mode;
    char *name;
    int logical_x, logical_y;
    int logical_w, logical_h;
    int transform;  /* enum wl_output_transform; the current modes are rotated by it */
};

struct wayland_output
{
    struct wl_list link;
    struct wl_output *wl_output;
    struct zxdg_output_v1 *zxdg_output_v1;
    uint32_t global_id;
    unsigned int pending_flags;
    struct wayland_output_state pending;
    struct wayland_output_state current;
};

struct wayland_surface_config
{
    RECT rect;
    enum wayland_surface_config_state state;
    uint32_t serial;
    BOOL processed;
    BOOL activated; /* the compositor shows the window as the active one */
    BOOL acked; /* the serial has been acknowledged, which must not happen twice */
};

struct wayland_window_config
{
    RECT rect;
    RECT client_rect;
    enum wayland_surface_config_state state;
    /* The scale (i.e., normalized dpi) the window is rendering at. */
    double scale;
    BOOL visible;
    BOOL managed;
    BOOL minimized;
    BOOL resizeable;
    /* size of the window surface win32u created for the window (win32u crops it to the virtual screen and rounds it
     * up to 128), 0 when the driver has not been given one */
    int surface_width, surface_height;
};

struct wayland_client_surface
{
    struct client_surface client;
    HWND toplevel;
    RECT rect;
    struct wl_surface *wl_surface;
    struct wl_subsurface *wl_subsurface;
    struct wex_render_surface_v1 *wex_render_surface;
    BOOL had_subsurface;                     /* wl_surface has the wl_subsurface role, for good */
    struct wl_surface *wex_render_holder;    /* then it gets the render role, wl_surface its subsurface */
    struct wl_subsurface *wex_render_inner;
    char wex_render_parent[33];
    RECT wex_render_rect;
    BOOL above_foreign;                      /* lies above a window of another process (is_above_foreign_window) */
    DWORD foreign_checked;                   /* when that was looked at last */
    struct wp_viewport *wp_viewport;
    struct wp_color_management_surface_v1 *color_management;
    struct wp_alpha_modifier_surface_v1 *alpha_modifier;
    BOOL argb;                               /* its frames keep their alpha (dcomp_target_wants_argb) */
};

extern struct wayland_client_surface *impl_from_client_surface(struct client_surface *client);

struct wayland_shm_buffer
{
    struct wl_list link;
    struct wl_buffer *wl_buffer;
    int width, height;
    uint32_t format;
    void *map_data;
    size_t map_size;
    BOOL busy;
    LONG ref;
    HRGN damage_region;
};

struct wayland_subsurface_entry
{
    struct wl_surface *wl_surface;
    struct wl_subsurface *wl_subsurface;
};

struct wayland_surface
{
    HWND hwnd;

    struct wl_surface *wl_surface;
    struct wp_viewport *wp_viewport;
    struct wp_fractional_scale_v1 *wp_fractional_scale_v1;
    DWORD wex_scale_wait_since;   /* tick count (32-bit, compared modulo 2^32) of the first hosting update that waited for the shell's conversion (0: none) */
    struct wayland_shm_buffer *small_icon_buffer;
    struct wayland_shm_buffer *big_icon_buffer;

    enum wayland_surface_role role;
    union
    {
        struct
        {
            struct xdg_surface *xdg_surface;
            struct xdg_toplevel *xdg_toplevel;
            struct xdg_toplevel_icon_v1 *xdg_toplevel_icon;
        };
        struct
        {
            struct wl_subsurface *wl_subsurface;
            HWND owner_hwnd;
        };
    };
    struct wp_alpha_modifier_surface_v1 *wp_alpha_modifier_surface_v1;
    struct xx_zone_item_v1 *zone_item;
    /* the subsurfaces of this surface (client surfaces of its child windows, owned popups) in the order last asked of the
     * compositor, bottom first (wayland_surface_restack_subsurfaces) */
    struct wayland_subsurface_entry *sub_stack;
    UINT sub_stack_count;
    LONG sub_stack_generation; /* wayland_stack_changed() when the stack was last looked at */
    RECT zone_frame;
    POINT window_geometry_offset;
    /* a toplevel's scale follows the output it is on by Windows' rule (wayland_output_scale_for_rect), not the
     * compositor's preferred scale (kept here, 0 = none yet): the output chosen last (its global id, 0 = none) and the
     * window's top left when it was chosen (the output is chosen again only when the window moves); whether the
     * compositor's preferred scale was held while the window intersected two outputs or more (chosen by visible area,
     * so not that of the one output the window may be on later: choose_scale) */
    double preferred_scale;
    uint32_t scale_output_id;
    uint32_t fullscreen_output_id;   /* the output the last xdg_toplevel.set_fullscreen named, 0: none */
    POINT scale_origin;
    BOOL preferred_scale_overhang;
    BOOL zone_initial_position;
    /* the positions this driver asked the compositor for, newest last (the zone's own coordinates): a position the
     * compositor reports back that is one of them is the echo of our own request and moves nothing */
    POINT zone_requests[8];
    unsigned int zone_request_count;
    /* the compositor moved the window (a drag): the place in Win32 pixels it gave, and the one the window has until its
     * thread has taken it. The window is where the compositor has it, so neither place is asked for (wayland_zone_place).
     * zone_follow_unit: how far beside the given place an enlarged window may come out, whose own units are larger */
    BOOL zone_following, zone_follow_pending;
    POINT zone_follow, zone_follow_from;
    int zone_follow_unit;
    /* the position the compositor reported last (the zone's own coordinates), echo or its own: a request for that
     * position, when it is also the newest request, would move nothing and is not sent */
    POINT zone_reported;
    BOOL zone_has_reported;
    uint32_t zone_output_id;       /* the output the last request placed the window on */
    struct wex_window_v1 *wex_window;
    unsigned int wex_layer, wex_edge, wex_size;
    unsigned int wex_frame_flags, wex_frame_color;   /* set_frame, as sent last */
    RECT wex_frame;
    unsigned int wex_notopmost;          /* 1: set_topmost 0 sent for wex_notopmost_output; 0 or ~0u (unknown): topmost */
    uint32_t wex_notopmost_output;       /* the output's global id (0 = the first output) it was sent for */
    unsigned int wex_activation_epoch;
    RTL_ATOM wex_handle_atom;
    RTL_ATOM wex_native_atom, wex_controller_atom;
    BOOL wex_association_pending;
    BOOL wex_minimized;
    BOOL wex_activation_pending;
    BOOL wex_keys_elsewhere; /* the active window, but the keys went to another desktop */
    unsigned int wex_group, wex_focus, wex_focus_epoch;
    unsigned int wex_capture_epoch;
    unsigned int wex_group_serial;
    BOOL wex_group_pending, wex_host_attempted, wex_host_reconfiguring;
    struct wex_resize_event *wex_resize_head, *wex_resize_tail;
    unsigned int wex_resize_serial;
    ULONGLONG wex_resize_generation;
    BOOL wex_resize_pending, wex_resize_dispatching;
    RECT wex_host_rect;
    int wex_host_content_width, wex_host_content_height;
    RECT wex_host_client;   /* the Win32 client rectangle the last layout request was made from */
    double wex_host_scale;  /* and the scale it was converted at */

    struct wayland_surface_config pending, requested, processing, current;
    /* the state last asked of the compositor, until a config of its is taken over */
    BOOL state_asked;
    enum wayland_surface_config_state asked_state;
    BOOL resizing;
    struct wayland_window_config window;
    int content_width, content_height;
    BOOL has_opaque_region;
    HCURSOR hcursor;
    uint32_t cursor_shape; /* hcursor is of another process, which has told its shape */
    BOOL cursor_set;                         /* the two above are what the window has set, maybe nothing */
};

/**********************************************************************
 *          Wayland initialization
 */

BOOL wayland_process_init(void);
void wayland_secure_exclusive(void);
BOOL wayland_desktop_has_input(void);
void wayland_zones_init(void);
BOOL wayland_get_shell_socket(char *name, unsigned int size);
void wayland_zones_reposition(void);
void wayland_zone_create_item(struct wayland_surface *surface);
void wayland_zone_choose_output(struct wayland_surface *surface);
void wayland_zone_place(struct wayland_surface *surface);
void wayland_wex_create(struct wayland_surface *surface);
BOOL wayland_wex_get_render_parent(HWND hwnd, char handle[33], double *scale);
void wayland_wex_destroy(struct wayland_surface *surface);
void wayland_wex_update(struct wayland_surface *surface, HWND insert_after, UINT flags);
void WAYLAND_ActivateWindow(HWND hwnd, HWND previous);
void WAYLAND_SetCapture(HWND hwnd, UINT flags, HWND previous);
void wayland_wex_flush_activation(struct wayland_surface *surface);
void wayland_wex_update_hosting(struct wayland_surface *surface);
void wayland_wex_dispatch_resize(HWND hwnd);

/**********************************************************************
 *          WGL_WINE_layer (wayland_layer.c)
 */

struct opengl_layer_buffer;
struct opengl_layer_state;
void wayland_layer_bind_dmabuf(struct wl_registry *registry, uint32_t id, uint32_t version);
void wayland_layer_bind_presentation(struct wl_registry *registry, uint32_t id, uint32_t version);
BOOL wayland_layers_supported(void);
void wayland_layers_detach(struct wl_surface *parent);
void wayland_layers_stack(HWND target, struct wl_surface *parent,
                          void (*add)(void *context, struct wl_surface *wl_surface, struct wl_subsurface *wl_subsurface),
                          void *context);
void wayland_layers_window_destroyed(HWND hwnd);
void *wayland_layer_create(HWND hwnd);
BOOL wayland_layer_set_buffers(void *layer, UINT count, const struct opengl_layer_buffer *buffers, SIZE size,
                               BOOL opaque);
BOOL wayland_layer_commit(HWND toplevel, UINT count, void **layers, const struct opengl_layer_state *states);
BOOL wayland_layer_query(void *layer, unsigned int attribute, int *value);
void wayland_layer_destroy(void *layer);
HWND wayland_keyboard_get_focused_hwnd(void);
void wayland_keyboard_press_entered_modifiers(void);

/**********************************************************************
 *          Wayland output
 */

BOOL wayland_output_create(uint32_t id, uint32_t version);
void wayland_output_destroy(struct wayland_output *output);
void wayland_output_use_xdg_extension(struct wayland_output *output);

/* a picture of an output (wayland_screen.c) */
struct wayland_output_capture
{
    RECT monitor;  /* in Win32's physical pixels */
    int transform;
    struct zwlr_screencopy_frame_v1 *frame;
    struct wayland_shm_buffer *buffer;
    BOOL done, ready, y_invert;
};
unsigned int wayland_output_capture_rect(const RECT *rect, struct zwlr_screencopy_manager_v1 *manager,
                                         const struct zwlr_screencopy_frame_v1_listener *listener,
                                         struct wayland_output_capture *captures, unsigned int max);

/**********************************************************************
 *          Wayland surface
 */

extern const struct wp_color_manager_v1_listener color_manager_listener;
void color_management_init(void);

/* The WINE_EXPERIMENTAL=waylanddpi switch, read once per process. */
BOOL wayland_experimental_dpi(void);

struct wayland_surface *wayland_surface_create(HWND hwnd);
void wayland_surface_destroy(struct wayland_surface *surface);
void wayland_surface_make_toplevel(struct wayland_surface *surface);
void wayland_surface_make_subsurface(struct wayland_surface *surface,
                                     struct wayland_surface *parent);
void wayland_surface_clear_role(struct wayland_surface *surface);
void wayland_surface_attach_shm(struct wayland_surface *surface,
                                struct wayland_shm_buffer *shm_buffer,
                                HRGN surface_damage_region);
BOOL wayland_surface_reconfigure(struct wayland_surface *surface);
void wayland_surface_ack_current(struct wayland_surface *surface);
BOOL wayland_surface_config_is_compatible(struct wayland_surface_config *conf, RECT rect,
                                          enum wayland_surface_config_state state);
RECT map_rect_to_surface(struct wayland_surface *surface, RECT rect);
POINT map_point_to_surface(struct wayland_surface *surface, POINT point);
RECT map_rect_from_surface(struct wayland_surface *surface, RECT rect);
POINT map_point_from_surface(struct wayland_surface *surface, POINT point);
BOOL wayland_output_layout_map(POINT in, BOOL to_logical, double scale, POINT *out);
BOOL wayland_output_point_from_layout(double x, double y, POINT *out);
UINT wayland_output_scale_for_rect(const RECT *rect, BOOL rechoose, uint32_t *output_id, UINT *scale);
void wayland_surface_update_scale(HWND hwnd);
void wayland_surfaces_choose_scale(void);
void wayland_client_surface_attach(struct wayland_client_surface *client, HWND toplevel, const RECT *rect);
void wayland_stack_changed(void);
void wayland_surface_restack_subsurfaces(struct wayland_surface *surface);
void wayland_surface_ensure_contents(struct wayland_surface *surface);
void wayland_surface_set_title(struct wayland_surface *surface, LPCWSTR title);
void wayland_surface_assign_icon(struct wayland_surface *surface);
void wayland_surface_set_icon_buffer(struct wayland_surface *surface, UINT type, const ICONINFO *ii);
void wayland_surface_set_opacity(struct wayland_surface *surface, BYTE alpha, UINT flags);
void wayland_client_surface_set_opacity(struct wayland_client_surface *client, BYTE alpha, UINT flags);
void wayland_surface_set_opaque_region(struct wayland_surface *surface, HRGN opaque_region);

static inline BOOL wayland_surface_is_toplevel(struct wayland_surface *surface)
{
    return surface->role == WAYLAND_SURFACE_ROLE_TOPLEVEL && surface->xdg_toplevel;
}

/**********************************************************************
 *          Wayland SHM buffer
 */

struct wayland_shm_buffer *wayland_shm_buffer_create(int width, int height,
                                                     enum wl_shm_format format);
struct wayland_shm_buffer *wayland_shm_buffer_from_color_bitmaps(HDC hdc, HBITMAP color,
                                                                 HBITMAP mask, BOOL allow_padding);
void wayland_shm_buffer_ref(struct wayland_shm_buffer *shm_buffer);
void wayland_shm_buffer_unref(struct wayland_shm_buffer *shm_buffer);

/**********************************************************************
 *          Wayland Window
 */

/* private window data */
struct wayland_win_data
{
    struct rb_entry entry;
    /* hwnd that this private data belongs to */
    HWND hwnd;
    /* last buffer that was set as window contents */
    struct wayland_shm_buffer *window_contents;
    /* wayland surface (if any) for this window */
    struct wayland_surface *wayland_surface;
    /* wayland client surface (if any) for this window */
    struct wayland_client_surface *client_surface;
    /* window rects, relative to parent client area */
    struct window_rects rects;
    BOOL is_fullscreen;
    BOOL resizeable;
    BOOL managed;
    BOOL layered_attribs_set;
    BOOL maximized;                /* WS_MAXIMIZE and not minimized, at the last change of the window's place */
    BOOL own_maximized_size;       /* maximized, but not over its monitor's work area: an ordinary window for the compositor */
    int opaque_bars[4];            /* menu bar and scroll bars of a glass frame, see wex_get_opaque_bars */
    RECT maximized_config_rect;    /* the window rectangle for the maximized size that the compositor asked for last */
    /* size of the window surface win32u last created for the window (WAYLAND_CreateWindowSurface) */
    int surface_width, surface_height;
};

struct wayland_win_data *wayland_win_data_get_diag(HWND hwnd, const char *func);
#define wayland_win_data_get(hwnd) wayland_win_data_get_diag((hwnd), __func__)
void wayland_win_data_release(struct wayland_win_data *data);

struct wayland_client_surface *get_client_surface(HWND hwnd);
void set_client_surface(HWND hwnd, struct wayland_client_surface *client);
BOOL set_window_surface_contents(HWND hwnd, struct wayland_shm_buffer *shm_buffer, HRGN damage_region, HRGN opaque_region);
BOOL get_window_surface_contents(HWND hwnd, struct wayland_shm_buffer **buffer);
void wayland_window_init(void);
BOOL wayland_window_dwm_alpha(HWND hwnd);
HRGN wayland_window_get_dwm_opaque_region(HWND hwnd, const RECT *surface_rect);

/**********************************************************************
 *          Wayland Keyboard
 */

void wayland_keyboard_init(struct wl_keyboard *wl_keyboard);
void wayland_keyboard_deinit(void);
HKL WAYLAND_GetKeyboardLayout(void);
UINT WAYLAND_GetKeyboardLayoutList(INT size, HKL *layouts);
const KBDTABLES *WAYLAND_KbdLayerDescriptor(HKL hkl);
void WAYLAND_ReleaseKbdTables(const KBDTABLES *);
void activate_keyboard_hkl(HWND hwnd, BOOL ime);

/**********************************************************************
 *          Wayland pointer
 */

void wayland_pointer_init(struct wl_pointer *wl_pointer);
void wayland_pointer_deinit(void);
void wayland_pointer_clear_constraint(void);

/**********************************************************************
 *          Wayland text input
 */

void wayland_text_input_init(void);
void wayland_text_input_deinit(void);

/**********************************************************************
 *          Wayland data device
 */

void wayland_data_device_init(void);

/**********************************************************************
 *          Helpers
 */

static inline BOOL intersect_rect(RECT *dst, const RECT *src1, const RECT *src2)
{
    dst->left = max(src1->left, src2->left);
    dst->top = max(src1->top, src2->top);
    dst->right = min(src1->right, src2->right);
    dst->bottom = min(src1->bottom, src2->bottom);
    return !IsRectEmpty(dst);
}

static inline LRESULT send_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    return NtUserMessageCall(hwnd, msg, wparam, lparam, NULL, NtUserSendMessage, FALSE);
}

RGNDATA *get_region_data(HRGN region);

/**********************************************************************
 *          USER driver functions
 */

LRESULT WAYLAND_ClipboardWindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
BOOL WAYLAND_CreateDC(PHYSDEV *pdev, LPCWSTR device, LPCWSTR output, const DEVMODEW *devmode);
BOOL WAYLAND_DeleteDC(PHYSDEV dev);
DWORD WAYLAND_GetImage(PHYSDEV dev, BITMAPINFO *info, struct gdi_image_bits *bits, struct bitblt_coords *src);
BOOL WAYLAND_GetCursorPos(LPPOINT pos);
BOOL WAYLAND_ClipCursor(const RECT *clip, BOOL reset);
LRESULT WAYLAND_DesktopWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void WAYLAND_DestroyWindow(HWND hwnd);
BOOL WAYLAND_SetIMECompositionRect(HWND hwnd, RECT rect);
void WAYLAND_SetCursor(HWND hwnd, HCURSOR hcursor);
void wayland_tell_cursor(HWND asker, HCURSOR hcursor);
void wayland_set_foreign_cursor(HWND hwnd, HCURSOR hcursor, uint32_t shape);
BOOL WAYLAND_SetCursorPos(INT x, INT y);
void WAYLAND_SetLayeredWindowAttributes(HWND hwnd, COLORREF key, BYTE alpha, DWORD flags);
void WAYLAND_SetWindowIcons(HWND hwnd, HICON icon, const ICONINFO *ii, HICON icon_small, const ICONINFO *ii_small);
void WAYLAND_SetWindowStyle(HWND hwnd, INT offset, STYLESTRUCT *style);
void WAYLAND_SetWindowText(HWND hwnd, LPCWSTR text);
LRESULT WAYLAND_SysCommand(HWND hwnd, WPARAM wparam, LPARAM lparam, const POINT *pos);
void WAYLAND_UpdateLayeredWindow(HWND hwnd, BYTE alpha, UINT flags);
UINT WAYLAND_UpdateDisplayDevices(const struct gdi_device_manager *device_manager, void *param);
LRESULT WAYLAND_WindowMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
void WAYLAND_WindowPosChanged(HWND hwnd, HWND insert_after, HWND owner_hint, UINT swp_flags,
                              const struct window_rects *new_rects, struct window_surface *surface);
BOOL WAYLAND_WindowPosChanging(HWND hwnd, UINT swp_flags, BOOL shaped, const struct window_rects *rects);
struct client_surface *WAYLAND_CreateClientSurface(HWND hwnd, int pixel_format, BOOL raw);
BOOL WAYLAND_CreateWindowSurface(HWND hwnd, BOOL layered, const RECT *surface_rect, struct window_surface **surface);
UINT WAYLAND_VulkanInit(UINT version, void *vulkan_handle, const struct vulkan_driver_funcs **driver_funcs);
BOOL wayland_format_has_alpha(int format);
UINT WAYLAND_OpenGLInit(UINT version, const struct opengl_funcs *opengl_funcs, const struct opengl_driver_funcs **driver_funcs);

#endif /* __WINE_WAYLANDDRV_H */
