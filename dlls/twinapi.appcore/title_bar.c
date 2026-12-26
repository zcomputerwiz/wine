/* WinRT title bars of a view (WineExplorer UWP compatibility)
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

/*
 * CoreApplicationView.TitleBar (CoreApplicationViewTitleBar) and ApplicationView.TitleBar (ApplicationViewTitleBar).
 *
 * A view extended into the title bar covers the whole window, and the caption buttons are drawn over it. On Windows the
 * frame process draws them; here the XAML host does (it is the only one that can blend them with the content), so a
 * view is extended only once a XAML host says it draws them. Without one the CoreWindow keeps its standard frame,
 * ExtendViewIntoTitleBar is kept as set and the metrics stay those before the window is shown.
 *
 * The host and this module talk with one registered message, WineCoreTitleBar, sent to the CoreWindow (enum
 * title_bar_message). The host subclasses the CoreWindow as this module does, so each sees the other's messages,
 * whichever came last: this module answers only TITLE_BAR_HOSTED and TITLE_BAR_UPDATE and passes every other message
 * on to the procedures before it, the host must pass on what it does not answer.
 *
 * Measured on Windows 10 19045 (tests/uwp/xaml/cx-probe, titlebar session), at 96 dpi: the window keeps its size and
 * the view grows; height 32, right inset 188 (three buttons of 46 and 50 to drag the window by), left inset 0; the
 * property changes at once and the rest later: SizeChanged, then LayoutMetricsChanged, then IsVisibleChanged, each with
 * null arguments. The metrics are there before the window is shown, IsVisible is set when it is shown.
 * IsVisibleChanged follows every change of the metrics of a visible window, also when IsVisible stays the same.
 *
 * Full screen mode (application_view.c) hides the title bar: IsVisible changes, the metrics stay.
 *
 * Windows' view grows by the strip only (800x600 to 800x632). Here the whole window becomes the view, so it is also
 * wider by the side borders and higher by the bottom one.
 */

#include "private.h"
#include "winuser.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

/* ---- CoreApplicationViewTitleBar ---- */

#define TITLE_BAR_HEIGHT 32
#define TITLE_BAR_RIGHT_INSET 188

enum title_bar_message
{
    TITLE_BAR_QUERY_HOST = 1,   /* to the host: nonzero when it draws the caption buttons */
    TITLE_BAR_HOSTED,           /* from the host: it draws them from now on */
    TITLE_BAR_EXTENDED,         /* to the host: whether the view is extended, in lparam */
    TITLE_BAR_UPDATE,           /* posted to ourselves: apply ExtendViewIntoTitleBar and raise the events */
    TITLE_BAR_SHOW,             /* to the host: whether the caption buttons are shown, in lparam; not in full screen mode */
    TITLE_BAR_COLOR = 0x100,    /* to the host: plus enum title_bar_color, 0xaarrggbb in lparam */
    TITLE_BAR_NO_COLOR = 0x200, /* to the host: plus enum title_bar_color, the default colour */
};

struct core_title_bar
{
    ICoreApplicationViewTitleBar ICoreApplicationViewTitleBar_iface;
    struct weak_reference_source weak_reference_source;
    boolean extend;             /* as set by the application */

    CRITICAL_SECTION cs;
    struct list metrics_handlers;
    struct list visible_handlers;

    /* used on the thread of the window */
    HWND hwnd;                  /* the subclassed CoreWindow */
    WNDPROC proc;
    BOOL hosted;
    BOOL extended;              /* the frame is off */

    /* as reported to the application */
    LONG height;
    LONG visible;
};

static const WCHAR title_bar_prop[] = L"__wine_core_title_bar";

static UINT title_bar_message(void)
{
    static UINT message;

    if (!message) message = RegisterWindowMessageW( L"WineCoreTitleBar" );
    return message;
}

static inline struct core_title_bar *impl_from_ICoreApplicationViewTitleBar( ICoreApplicationViewTitleBar *iface )
{
    return CONTAINING_RECORD( iface, struct core_title_bar, ICoreApplicationViewTitleBar_iface );
}

static HRESULT WINAPI core_title_bar_QueryInterface( ICoreApplicationViewTitleBar *iface, REFIID iid, void **out )
{
    struct core_title_bar *impl = impl_from_ICoreApplicationViewTitleBar( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ICoreApplicationViewTitleBar ))
    {
        ICoreApplicationViewTitleBar_AddRef( (*out = &impl->ICoreApplicationViewTitleBar_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        ICoreApplicationViewTitleBar_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI core_title_bar_AddRef( ICoreApplicationViewTitleBar *iface )
{
    return weak_reference_strong_add_ref( &impl_from_ICoreApplicationViewTitleBar( iface )->weak_reference_source );
}

static ULONG WINAPI core_title_bar_Release( ICoreApplicationViewTitleBar *iface )
{
    struct core_title_bar *impl = impl_from_ICoreApplicationViewTitleBar( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        handler_list_clear( &impl->metrics_handlers );
        handler_list_clear( &impl->visible_handlers );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static void core_title_bar_raise( struct core_title_bar *bar, struct list *list )
{
    unsigned int i, count;
    IUnknown **handlers = handler_list_snapshot( list, &bar->cs, &count );

    for (i = 0; i < count; i++)
        ITypedEventHandler_CoreApplicationViewTitleBar_IInspectable_Invoke(
            (ITypedEventHandler_CoreApplicationViewTitleBar_IInspectable *)handlers[i],
            &bar->ICoreApplicationViewTitleBar_iface, NULL );
    handler_list_snapshot_free( handlers, count );
}

/* uxtheme gives a themed frame rounded corners with a window region of the frame's size, which nothing keeps up to date
 * once the frame is not painted any more */
void remove_frame_region( HWND hwnd )
{
    RECT rect;

    if (GetWindowRgnBox( hwnd, &rect ) != ERROR) SetWindowRgn( hwnd, NULL, TRUE );
}

/* take the frame off the window, or put it back: the window keeps its size, its client area changes */
static void core_title_bar_apply( struct core_title_bar *bar )
{
    BOOL extended = bar->extend && bar->hosted;

    if (bar->extended == extended) return;
    TRACE( "hwnd %p, extended %d.\n", bar->hwnd, extended );
    bar->extended = extended;
    if (extended)
    {
        view_title_bar_send_colors( bar->hwnd );
        if (application_view_is_full_screen( bar->hwnd ))
            SendMessageW( bar->hwnd, title_bar_message(), TITLE_BAR_SHOW, FALSE );
        remove_frame_region( bar->hwnd );
    }
    SendMessageW( bar->hwnd, title_bar_message(), TITLE_BAR_EXTENDED, extended );
    SetWindowPos( bar->hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED );
}

static void core_title_bar_update( struct core_title_bar *bar )
{
    LONG height, visible;
    BOOL metrics_changed, visible_changed;

    core_title_bar_apply( bar );
    if (!bar->hosted) return;
    height = bar->extended ? TITLE_BAR_HEIGHT : 0;
    visible = IsWindowVisible( bar->hwnd ) && !application_view_is_full_screen( bar->hwnd );
    metrics_changed = height != bar->height;
    visible_changed = visible != bar->visible || (IsWindowVisible( bar->hwnd ) && metrics_changed);

    InterlockedExchange( &bar->height, height );
    if (metrics_changed) core_title_bar_raise( bar, &bar->metrics_handlers );
    InterlockedExchange( &bar->visible, visible );
    if (visible_changed) core_title_bar_raise( bar, &bar->visible_handlers );
}

/* The edges resize the window and the top strip moves it: the answer of the CoreWindow is this geometry only, so it does
 * not matter which of the two subclassed the window last. The host decides before it, in a window of its own that
 * covers the CoreWindow: that one gets the hit test, asks the CoreWindow, and is transparent only for the edges and the
 * parts of the strip that hold no content of the application. */
static LRESULT core_title_bar_hit_test( HWND hwnd, int x, int y )
{
    UINT dpi = GetDpiForWindow( hwnd );
    RECT rect;

    if (application_view_is_full_screen( hwnd )) return HTCLIENT;
    GetWindowRect( hwnd, &rect );
    if (!IsZoomed( hwnd ) && (GetWindowLongW( hwnd, GWL_STYLE ) & WS_THICKFRAME))
    {
        int cx = GetSystemMetricsForDpi( SM_CXSIZEFRAME, dpi ), cy = GetSystemMetricsForDpi( SM_CYSIZEFRAME, dpi );
        BOOL left = x < rect.left + cx, right = x >= rect.right - cx;
        BOOL top = y < rect.top + cy, bottom = y >= rect.bottom - cy;

        if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (bottom) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
    }
    GetClientRect( hwnd, &rect );
    MapWindowPoints( hwnd, 0, (POINT *)&rect, 2 );
    if (y < rect.top + MulDiv( TITLE_BAR_HEIGHT, dpi, USER_DEFAULT_SCREEN_DPI )) return HTCAPTION;
    return HTCLIENT;
}

static LRESULT CALLBACK core_title_bar_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    struct core_title_bar *bar = GetPropW( hwnd, title_bar_prop );
    WNDPROC proc;
    LRESULT ret;

    if (!bar) return DefWindowProcW( hwnd, msg, wp, lp );
    proc = bar->proc;

    if (msg == title_bar_message())
    {
        if (wp == TITLE_BAR_HOSTED)
        {
            bar->hosted = TRUE;
            core_title_bar_apply( bar );   /* now: the host asks before it shows the window */
            PostMessageW( hwnd, msg, TITLE_BAR_UPDATE, 0 );
            return TRUE;
        }
        if (wp == TITLE_BAR_UPDATE)
        {
            ICoreApplicationViewTitleBar_AddRef( &bar->ICoreApplicationViewTitleBar_iface );
            core_title_bar_update( bar );
            ICoreApplicationViewTitleBar_Release( &bar->ICoreApplicationViewTitleBar_iface );
            return 0;
        }
    }

    switch (msg)
    {
    case WM_NCCALCSIZE:
        if (bar->extended && !IsIconic( hwnd ))
        {
            RECT *rect = (RECT *)lp;   /* the first of NCCALCSIZE_PARAMS too */
            MONITORINFO info = { sizeof(info) };

            /* All of it is client area. A shell compositor makes a maximized window larger than the work area by the sizing
             * borders whatever WM_GETMINMAXINFO says: these stay outside. Its size may differ from the work area's by the
             * rounding of a fractional scale, so only the position tells. */
            if (IsZoomed( hwnd ) && GetMonitorInfoW( MonitorFromRect( rect, MONITOR_DEFAULTTONEAREST ), &info ))
            {
                RECT outer = info.rcWork;

                AdjustWindowRectExForDpi( &outer, WS_THICKFRAME | WS_BORDER, FALSE, 0, GetDpiForWindow( hwnd ) );
                if (rect->left == outer.left && rect->top == outer.top)
                {
                    rect->left += info.rcWork.left - outer.left;
                    rect->top += info.rcWork.top - outer.top;
                    rect->right += info.rcWork.right - outer.right;
                    rect->bottom += info.rcWork.bottom - outer.bottom;
                }
            }
            return 0;
        }
        break;
    case WM_NCPAINT:
        if (bar->extended) return 0;
        break;
    case WM_NCACTIVATE:
        /* -1: the state changes, for the frame to come back with, and nothing is painted */
        if (bar->extended) return CallWindowProcW( proc, hwnd, msg, wp, -1 );
        break;
    case WM_NCHITTEST:
        if (bar->extended) return core_title_bar_hit_test( hwnd, (short)LOWORD( lp ), (short)HIWORD( lp ) );
        break;
    case WM_GETMINMAXINFO:
        ret = CallWindowProcW( proc, hwnd, msg, wp, lp );
        if (bar->extended)
        {
            /* No borders to hide beyond the edges of the screen. On Windows the frame around the view has them; here the
             * view is the window, and a window manager makes a window without borders as large as the work area. */
            MONITORINFO info = { sizeof(info) };
            MINMAXINFO *minmax = (MINMAXINFO *)lp;

            if (GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &info ))
            {
                minmax->ptMaxPosition.x = info.rcWork.left;
                minmax->ptMaxPosition.y = info.rcWork.top;
                minmax->ptMaxSize.x = info.rcWork.right - info.rcWork.left;
                minmax->ptMaxSize.y = info.rcWork.bottom - info.rcWork.top;
            }
        }
        return ret;
    case WM_SETTEXT:
    case WM_SETICON:
        ret = CallWindowProcW( proc, hwnd, msg, wp, lp );
        /* DefWindowProc draws the caption itself, over the client area */
        if (bar->extended)
        {
            remove_frame_region( hwnd );
            RedrawWindow( hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN );
        }
        return ret;
    case WM_WINDOWPOSCHANGED:
        ret = CallWindowProcW( proc, hwnd, msg, wp, lp );
        if (((WINDOWPOS *)lp)->flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW))
            PostMessageW( hwnd, title_bar_message(), TITLE_BAR_UPDATE, 0 );
        return ret;
    case WM_NCDESTROY:
        RemovePropW( hwnd, title_bar_prop );
        bar->hwnd = NULL;
        bar->hosted = bar->extended = FALSE;
        ret = CallWindowProcW( proc, hwnd, msg, wp, lp );
        ICoreApplicationViewTitleBar_Release( &bar->ICoreApplicationViewTitleBar_iface );
        return ret;
    }
    return CallWindowProcW( proc, hwnd, msg, wp, lp );
}

/* on the thread of the window; off it, or without a window, the property is only kept. The window is the calling
 * thread's CoreWindow, not that of the view the object came from: there is one view (CreateNewView fails), so the two
 * are the same; with more views this needs the object's own window. */
static void core_title_bar_attach( struct core_title_bar *bar )
{
    HWND hwnd;

    if (bar->hwnd || !(hwnd = current_core_hwnd())) return;
    if (!SetPropW( hwnd, title_bar_prop, bar )) return;
    ICoreApplicationViewTitleBar_AddRef( &bar->ICoreApplicationViewTitleBar_iface );   /* until WM_NCDESTROY */
    bar->hwnd = hwnd;
    bar->proc = (WNDPROC)SetWindowLongPtrW( hwnd, GWLP_WNDPROC, (LONG_PTR)core_title_bar_proc );
    bar->hosted = SendMessageW( hwnd, title_bar_message(), TITLE_BAR_QUERY_HOST, 0 ) != 0;
}

/* full screen mode hides the title bar, its metrics stay: to the host now, to the application after the change of size */
void core_title_bar_show( HWND hwnd, BOOL show )
{
    SendMessageW( hwnd, title_bar_message(), TITLE_BAR_SHOW, show );
    PostMessageW( hwnd, title_bar_message(), TITLE_BAR_UPDATE, 0 );
}

/* whether the view of the window covers its title bar */
BOOL core_title_bar_is_extended( HWND hwnd )
{
    struct core_title_bar *bar = GetPropW( hwnd, title_bar_prop );
    return bar && bar->extended;
}

static HRESULT WINAPI core_title_bar_GetIids( ICoreApplicationViewTitleBar *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI core_title_bar_GetRuntimeClassName( ICoreApplicationViewTitleBar *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.ApplicationModel.Core.CoreApplicationViewTitleBar";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI core_title_bar_GetTrustLevel( ICoreApplicationViewTitleBar *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI core_title_bar_put_ExtendViewIntoTitleBar( ICoreApplicationViewTitleBar *iface, boolean value )
{
    struct core_title_bar *impl = impl_from_ICoreApplicationViewTitleBar( iface );

    HWND hwnd = impl->hwnd;
    BOOL changed = impl->extend != !!value;

    TRACE( "iface %p, value %d.\n", iface, value );
    impl->extend = !!value;
    if (value) core_title_bar_attach( impl );   /* an earlier call may have had no window or been on another thread */
    if (!changed && impl->hwnd == hwnd) return S_OK;
    if (impl->hwnd) PostMessageW( impl->hwnd, title_bar_message(), TITLE_BAR_UPDATE, 0 );
    return S_OK;
}

static HRESULT WINAPI core_title_bar_get_ExtendViewIntoTitleBar( ICoreApplicationViewTitleBar *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_ICoreApplicationViewTitleBar( iface )->extend;
    return S_OK;
}

static HRESULT WINAPI core_title_bar_get_SystemOverlayLeftInset( ICoreApplicationViewTitleBar *iface, DOUBLE *value )
{
    if (!value) return E_POINTER;
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI core_title_bar_get_SystemOverlayRightInset( ICoreApplicationViewTitleBar *iface, DOUBLE *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_ICoreApplicationViewTitleBar( iface )->height ? TITLE_BAR_RIGHT_INSET : 0;
    return S_OK;
}

static HRESULT WINAPI core_title_bar_get_Height( ICoreApplicationViewTitleBar *iface, DOUBLE *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_ICoreApplicationViewTitleBar( iface )->height;
    return S_OK;
}

static HRESULT WINAPI core_title_bar_add_LayoutMetricsChanged( ICoreApplicationViewTitleBar *iface,
        ITypedEventHandler_CoreApplicationViewTitleBar_IInspectable *handler, EventRegistrationToken *token )
{
    struct core_title_bar *impl = impl_from_ICoreApplicationViewTitleBar( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    if (!handler || !token) return E_INVALIDARG;
    return handler_list_add( &impl->metrics_handlers, &impl->cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI core_title_bar_remove_LayoutMetricsChanged( ICoreApplicationViewTitleBar *iface, EventRegistrationToken token )
{
    struct core_title_bar *impl = impl_from_ICoreApplicationViewTitleBar( iface );

    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl->metrics_handlers, &impl->cs, token );
}

static HRESULT WINAPI core_title_bar_get_IsVisible( ICoreApplicationViewTitleBar *iface, boolean *value )
{
    if (!value) return E_POINTER;
    *value = !!impl_from_ICoreApplicationViewTitleBar( iface )->visible;
    return S_OK;
}

static HRESULT WINAPI core_title_bar_add_IsVisibleChanged( ICoreApplicationViewTitleBar *iface,
        ITypedEventHandler_CoreApplicationViewTitleBar_IInspectable *handler, EventRegistrationToken *token )
{
    struct core_title_bar *impl = impl_from_ICoreApplicationViewTitleBar( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    if (!handler || !token) return E_INVALIDARG;
    return handler_list_add( &impl->visible_handlers, &impl->cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI core_title_bar_remove_IsVisibleChanged( ICoreApplicationViewTitleBar *iface, EventRegistrationToken token )
{
    struct core_title_bar *impl = impl_from_ICoreApplicationViewTitleBar( iface );

    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl->visible_handlers, &impl->cs, token );
}

static const ICoreApplicationViewTitleBarVtbl core_title_bar_vtbl =
{
    core_title_bar_QueryInterface,
    core_title_bar_AddRef,
    core_title_bar_Release,
    /* IInspectable methods */
    core_title_bar_GetIids,
    core_title_bar_GetRuntimeClassName,
    core_title_bar_GetTrustLevel,
    /* ICoreApplicationViewTitleBar methods */
    core_title_bar_put_ExtendViewIntoTitleBar,
    core_title_bar_get_ExtendViewIntoTitleBar,
    core_title_bar_get_SystemOverlayLeftInset,
    core_title_bar_get_SystemOverlayRightInset,
    core_title_bar_get_Height,
    core_title_bar_add_LayoutMetricsChanged,
    core_title_bar_remove_LayoutMetricsChanged,
    core_title_bar_get_IsVisible,
    core_title_bar_add_IsVisibleChanged,
    core_title_bar_remove_IsVisibleChanged,
};

HRESULT core_title_bar_create( ICoreApplicationViewTitleBar **out )
{
    struct core_title_bar *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ICoreApplicationViewTitleBar_iface.lpVtbl = &core_title_bar_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->ICoreApplicationViewTitleBar_iface )))
    {
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": core_title_bar.cs");
    list_init( &impl->metrics_handlers );
    list_init( &impl->visible_handlers );
    *out = &impl->ICoreApplicationViewTitleBar_iface;
    return S_OK;
}

/* ---- ApplicationViewTitleBar ---- */

enum title_bar_color
{
    FOREGROUND, BACKGROUND, BUTTON_FOREGROUND, BUTTON_BACKGROUND, BUTTON_HOVER_FOREGROUND, BUTTON_HOVER_BACKGROUND,
    BUTTON_PRESSED_FOREGROUND, BUTTON_PRESSED_BACKGROUND, INACTIVE_FOREGROUND, INACTIVE_BACKGROUND,
    BUTTON_INACTIVE_FOREGROUND, BUTTON_INACTIVE_BACKGROUND, TITLE_BAR_COLOR_COUNT
};

struct view_title_bar
{
    IApplicationViewTitleBar IApplicationViewTitleBar_iface;
    struct weak_reference_source weak_reference_source;
    CRITICAL_SECTION cs;
    IReference_Color *colors[TITLE_BAR_COLOR_COUNT];
};

static inline struct view_title_bar *impl_from_IApplicationViewTitleBar( IApplicationViewTitleBar *iface )
{
    return CONTAINING_RECORD( iface, struct view_title_bar, IApplicationViewTitleBar_iface );
}

static HRESULT WINAPI view_title_bar_QueryInterface( IApplicationViewTitleBar *iface, REFIID iid, void **out )
{
    struct view_title_bar *impl = impl_from_IApplicationViewTitleBar( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IApplicationViewTitleBar ))
    {
        IApplicationViewTitleBar_AddRef( (*out = &impl->IApplicationViewTitleBar_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        IApplicationViewTitleBar_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI view_title_bar_AddRef( IApplicationViewTitleBar *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IApplicationViewTitleBar( iface )->weak_reference_source );
}

static ULONG WINAPI view_title_bar_Release( IApplicationViewTitleBar *iface )
{
    struct view_title_bar *impl = impl_from_IApplicationViewTitleBar( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );
    unsigned int i;

    if (!ref)
    {
        for (i = 0; i < TITLE_BAR_COLOR_COUNT; i++)
            if (impl->colors[i]) IReference_Color_Release( impl->colors[i] );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI view_title_bar_GetIids( IApplicationViewTitleBar *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI view_title_bar_GetRuntimeClassName( IApplicationViewTitleBar *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.ViewManagement.ApplicationViewTitleBar";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI view_title_bar_GetTrustLevel( IApplicationViewTitleBar *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT get_color( IApplicationViewTitleBar *iface, enum title_bar_color which, IReference_Color **value );

static void send_color( HWND hwnd, enum title_bar_color which, IReference_Color *value )
{
    Color color;

    if (value && SUCCEEDED(IReference_Color_get_Value( value, &color )))
        SendMessageW( hwnd, title_bar_message(), TITLE_BAR_COLOR + which,
                      (LPARAM)(LONG)((DWORD)color.A << 24 | color.R << 16 | color.G << 8 | color.B) );
    else SendMessageW( hwnd, title_bar_message(), TITLE_BAR_NO_COLOR + which, 0 );
}

/* every colour of the view's title bar, to the host that draws the buttons */
void view_title_bar_send( IApplicationViewTitleBar *iface, HWND hwnd )
{
    IReference_Color *value;
    unsigned int i;

    for (i = 0; i < TITLE_BAR_COLOR_COUNT; i++)
    {
        if (FAILED(get_color( iface, i, &value ))) continue;
        send_color( hwnd, i, value );
        if (value) IReference_Color_Release( value );
    }
}

static HRESULT put_color( IApplicationViewTitleBar *iface, enum title_bar_color which, IReference_Color *value )
{
    struct view_title_bar *impl = impl_from_IApplicationViewTitleBar( iface );
    IReference_Color *old;
    HWND hwnd;

    TRACE( "iface %p, color %u, value %p.\n", iface, which, value );
    if (value) IReference_Color_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->colors[which];
    impl->colors[which] = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IReference_Color_Release( old );
    if ((hwnd = current_core_hwnd()) && core_title_bar_is_extended( hwnd )) send_color( hwnd, which, value );
    return S_OK;
}

static HRESULT get_color( IApplicationViewTitleBar *iface, enum title_bar_color which, IReference_Color **value )
{
    struct view_title_bar *impl = impl_from_IApplicationViewTitleBar( iface );

    TRACE( "iface %p, color %u, value %p.\n", iface, which, value );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->colors[which])) IReference_Color_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

#define TITLE_BAR_COLOR( name, which )                                                                       \
    static HRESULT WINAPI view_title_bar_put_##name( IApplicationViewTitleBar *iface, IReference_Color *value ) \
    {                                                                                                       \
        return put_color( iface, which, value );                                                            \
    }                                                                                                       \
    static HRESULT WINAPI view_title_bar_get_##name( IApplicationViewTitleBar *iface, IReference_Color **value ) \
    {                                                                                                       \
        return get_color( iface, which, value );                                                            \
    }

TITLE_BAR_COLOR( ForegroundColor, FOREGROUND )
TITLE_BAR_COLOR( BackgroundColor, BACKGROUND )
TITLE_BAR_COLOR( ButtonForegroundColor, BUTTON_FOREGROUND )
TITLE_BAR_COLOR( ButtonBackgroundColor, BUTTON_BACKGROUND )
TITLE_BAR_COLOR( ButtonHoverForegroundColor, BUTTON_HOVER_FOREGROUND )
TITLE_BAR_COLOR( ButtonHoverBackgroundColor, BUTTON_HOVER_BACKGROUND )
TITLE_BAR_COLOR( ButtonPressedForegroundColor, BUTTON_PRESSED_FOREGROUND )
TITLE_BAR_COLOR( ButtonPressedBackgroundColor, BUTTON_PRESSED_BACKGROUND )
TITLE_BAR_COLOR( InactiveForegroundColor, INACTIVE_FOREGROUND )
TITLE_BAR_COLOR( InactiveBackgroundColor, INACTIVE_BACKGROUND )
TITLE_BAR_COLOR( ButtonInactiveForegroundColor, BUTTON_INACTIVE_FOREGROUND )
TITLE_BAR_COLOR( ButtonInactiveBackgroundColor, BUTTON_INACTIVE_BACKGROUND )

static const IApplicationViewTitleBarVtbl view_title_bar_vtbl =
{
    view_title_bar_QueryInterface,
    view_title_bar_AddRef,
    view_title_bar_Release,
    /* IInspectable methods */
    view_title_bar_GetIids,
    view_title_bar_GetRuntimeClassName,
    view_title_bar_GetTrustLevel,
    /* IApplicationViewTitleBar methods */
    view_title_bar_put_ForegroundColor,
    view_title_bar_get_ForegroundColor,
    view_title_bar_put_BackgroundColor,
    view_title_bar_get_BackgroundColor,
    view_title_bar_put_ButtonForegroundColor,
    view_title_bar_get_ButtonForegroundColor,
    view_title_bar_put_ButtonBackgroundColor,
    view_title_bar_get_ButtonBackgroundColor,
    view_title_bar_put_ButtonHoverForegroundColor,
    view_title_bar_get_ButtonHoverForegroundColor,
    view_title_bar_put_ButtonHoverBackgroundColor,
    view_title_bar_get_ButtonHoverBackgroundColor,
    view_title_bar_put_ButtonPressedForegroundColor,
    view_title_bar_get_ButtonPressedForegroundColor,
    view_title_bar_put_ButtonPressedBackgroundColor,
    view_title_bar_get_ButtonPressedBackgroundColor,
    view_title_bar_put_InactiveForegroundColor,
    view_title_bar_get_InactiveForegroundColor,
    view_title_bar_put_InactiveBackgroundColor,
    view_title_bar_get_InactiveBackgroundColor,
    view_title_bar_put_ButtonInactiveForegroundColor,
    view_title_bar_get_ButtonInactiveForegroundColor,
    view_title_bar_put_ButtonInactiveBackgroundColor,
    view_title_bar_get_ButtonInactiveBackgroundColor,
};

HRESULT view_title_bar_create( IApplicationViewTitleBar **out )
{
    struct view_title_bar *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IApplicationViewTitleBar_iface.lpVtbl = &view_title_bar_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->IApplicationViewTitleBar_iface )))
    {
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": view_title_bar.cs");
    *out = &impl->IApplicationViewTitleBar_iface;
    return S_OK;
}
