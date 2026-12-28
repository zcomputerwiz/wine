/*
 * Tests of a view extended into the title bar (Wine only)
 *
 * Copyright (C) 2026 WineExplorer contributors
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

#define COBJMACROS
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winstring.h"
#include "appmodel.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_UI_Core
#define WIDL_using_Windows_UI_ViewManagement
#define WIDL_using_Windows_ApplicationModel
#define WIDL_using_Windows_ApplicationModel_Core
#define WIDL_using_Windows_ApplicationModel_Activation
#define WIDL_using_Windows_ApplicationModel_DataTransfer
#include "windows.foundation.h"
#include "windows.ui.core.h"
#include "windows.ui.viewmanagement.h"
#include "windows.applicationmodel.h"
#include "windows.applicationmodel.core.h"
#include "windows.applicationmodel.datatransfer.h"
#include "windows.ui.core.corewindow.interop.h"

#include "weakreference.h"
#include "wine/test.h"

/* twinapi.c defines the common GUIDs (initguid.h); this is this file's own */
static const GUID iid_core_window_interop = {0x45d64a29, 0xa63e, 0x4cb6, {0xb4, 0x98, 0x57, 0x81, 0xd2, 0x98, 0xcb, 0x4f}};

/* wParam of the message between the title bar and the XAML host (title_bar.c) */
#define TITLE_BAR_HOSTED 2

static ICoreApplicationViewTitleBar *title_bar;
static HWND core_hwnd;
static ICoreWindow *core_window;
static const char *place_case;

static void flush_events(void)
{
    DWORD end = GetTickCount() + 300;
    RECT rect;
    MSG msg;
    HDC dc;

    while ((int)(end - GetTickCount()) > 0)
    {
        /* winewayland takes over a state from the compositor only with the window's next picture; an application has
         * one soon enough */
        if (core_hwnd && (dc = GetDC( core_hwnd )))
        {
            GetClientRect( core_hwnd, &rect );
            FillRect( dc, &rect, GetStockObject( LTGRAY_BRUSH ) );
            ReleaseDC( core_hwnd, dc );
        }
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 50, QS_ALLINPUT );
    }
}

static void get_client_rect( RECT *rect )
{
    GetClientRect( core_hwnd, rect );
    MapWindowPoints( core_hwnd, 0, (POINT *)rect, 2 );
}

#define check_metrics( a ) check_metrics_( __LINE__, a )
static void check_metrics_( unsigned int line, BOOL framed )
{
    boolean visible;
    DOUBLE height, left, right;
    HRESULT hr;

    hr = ICoreApplicationViewTitleBar_get_Height( title_bar, &height );
    ok_(__FILE__, line)( hr == S_OK && height == (framed ? 0 : 32), "got hr %#lx, height %f.\n", hr, height );
    hr = ICoreApplicationViewTitleBar_get_SystemOverlayLeftInset( title_bar, &left );
    ok_(__FILE__, line)( hr == S_OK && !left, "got hr %#lx, left inset %f.\n", hr, left );
    hr = ICoreApplicationViewTitleBar_get_SystemOverlayRightInset( title_bar, &right );
    ok_(__FILE__, line)( hr == S_OK && right == (framed ? 0 : 188), "got hr %#lx, right inset %f.\n", hr, right );
    if (!framed)
    {
        hr = ICoreApplicationViewTitleBar_get_IsVisible( title_bar, &visible );
        ok_(__FILE__, line)( hr == S_OK && visible, "got hr %#lx, visible %d.\n", hr, visible );
    }
}

#define check_frame( a ) check_frame_( __LINE__, a )
static void check_frame_( unsigned int line, BOOL framed )
{
    RECT window, client;

    GetWindowRect( core_hwnd, &window );
    get_client_rect( &client );
    ok_(__FILE__, line)( EqualRect( &window, &client ) == !framed, "got window %s, client %s.\n",
                         wine_dbgstr_rect( &window ), wine_dbgstr_rect( &client ) );
    check_metrics_( line, framed );
}

/* a pixel apart: the rounding of a fractional scale */
static BOOL near_rect( const RECT *a, const RECT *b )
{
    return abs( a->left - b->left ) <= 1 && abs( a->top - b->top ) <= 1 &&
           abs( a->right - b->right ) <= 1 && abs( a->bottom - b->bottom ) <= 1;
}

static void put_extend( boolean value )
{
    boolean extend = !value;
    HRESULT hr;

    hr = ICoreApplicationViewTitleBar_put_ExtendViewIntoTitleBar( title_bar, value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreApplicationViewTitleBar_get_ExtendViewIntoTitleBar( title_bar, &extend );
    ok( hr == S_OK && extend == value, "got hr %#lx, extend %d.\n", hr, extend );
}

static DWORD WINAPI other_thread( void *arg )
{
    put_extend( TRUE );
    return 0;
}

static BOOL has_region(void)
{
    RECT rect;
    return GetWindowRgnBox( core_hwnd, &rect ) != ERROR;
}

static void set_region(void)
{
    BOOL ret = SetWindowRgn( core_hwnd, CreateRoundRectRgn( 0, 0, 200, 200, 10, 10 ), TRUE );
    ok( ret, "SetWindowRgn failed.\n" );
    ok( has_region(), "no region.\n" );
}

/* maximized at the work area with the sizing borders outside of it, and the same with other sizes */
static void test_maximized(void)
{
    static const int smaller[] = { 0, 1, -1 };
    MONITORINFO info = { sizeof(info) };
    RECT outer, window, client, expect;
    unsigned int i;

    ShowWindow( core_hwnd, SW_MAXIMIZE );
    flush_events();
    ok( IsZoomed( core_hwnd ), "not maximized.\n" );
    GetMonitorInfoW( MonitorFromWindow( core_hwnd, MONITOR_DEFAULTTONEAREST ), &info );
    outer = info.rcWork;
    AdjustWindowRectExForDpi( &outer, WS_THICKFRAME | WS_BORDER, FALSE, 0, GetDpiForWindow( core_hwnd ) );

    /* a shell compositor puts the borders outside of the work area; the view is the work area all the same */
    GetWindowRect( core_hwnd, &window );
    ok( near_rect( &window, &info.rcWork ) || near_rect( &window, &outer ), "got window %s, work area %s.\n",
        wine_dbgstr_rect( &window ), wine_dbgstr_rect( &info.rcWork ) );
    get_client_rect( &client );
    ok( near_rect( &client, &info.rcWork ), "got client %s, work area %s.\n", wine_dbgstr_rect( &client ),
        wine_dbgstr_rect( &info.rcWork ) );
    check_metrics( FALSE );

    for (i = 0; i < ARRAY_SIZE(smaller); i++)
    {
        winetest_push_context( "%d", smaller[i] );
        SetWindowPos( core_hwnd, NULL, outer.left, outer.top, outer.right - outer.left - smaller[i],
                      outer.bottom - outer.top - smaller[i], SWP_NOZORDER | SWP_NOSENDCHANGING | SWP_FRAMECHANGED );
        GetWindowRect( core_hwnd, &window );
        get_client_rect( &client );
        expect = info.rcWork;
        expect.right -= smaller[i];
        expect.bottom -= smaller[i];
        if (window.left == outer.left && window.right == outer.right - smaller[i])
            ok( EqualRect( &client, &expect ), "got client %s, expected %s, window %s.\n", wine_dbgstr_rect( &client ),
                wine_dbgstr_rect( &expect ), wine_dbgstr_rect( &window ) );
        else skip( "the window manager moved the window to %s.\n", wine_dbgstr_rect( &window ) );
        winetest_pop_context();
    }
    ShowWindow( core_hwnd, SW_RESTORE );
    flush_events();
    check_frame( FALSE );
}

/* a window procedure from before the title bar's (set in view_SetWindow) and one from after it: the title bar must
 * work the same between the two, as it does not know when a XAML host subclasses the window */
static WNDPROC inner_proc, outer_proc;
static LONG inner_ncactivate, outer_hit_tests;
static LPARAM inner_ncactivate_lparam;

static LRESULT CALLBACK inner_window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_NCACTIVATE)
    {
        inner_ncactivate++;
        inner_ncactivate_lparam = lp;
    }
    return CallWindowProcW( inner_proc, hwnd, msg, wp, lp );
}

static LRESULT CALLBACK outer_window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_NCHITTEST) outer_hit_tests++;
    return CallWindowProcW( outer_proc, hwnd, msg, wp, lp );
}

static void test_subclass_order(void)
{
    RECT rect;
    LRESULT ret;
    LONG count;

    /* extended here; a procedure set after the title bar's passes everything on */
    outer_proc = (WNDPROC)SetWindowLongPtrW( core_hwnd, GWLP_WNDPROC, (LONG_PTR)outer_window_proc );
    get_client_rect( &rect );
    ret = SendMessageW( core_hwnd, WM_NCHITTEST, 0, MAKELPARAM( (rect.left + rect.right) / 2, rect.top + 16 ) );
    ok( ret == HTCAPTION, "strip: got %Id.\n", ret );
    ret = SendMessageW( core_hwnd, WM_NCHITTEST, 0, MAKELPARAM( (rect.left + rect.right) / 2, rect.top + 100 ) );
    ok( ret == HTCLIENT, "below the strip: got %Id.\n", ret );
    ok( outer_hit_tests == 2, "got %ld hit tests.\n", outer_hit_tests );

    /* the procedures before the title bar's see the activation, with the parameter that paints nothing */
    count = inner_ncactivate;
    SendMessageW( core_hwnd, WM_NCACTIVATE, TRUE, 0 );
    ok( inner_ncactivate == count + 1, "got %ld activations, expected %ld.\n", inner_ncactivate, count + 1 );
    ok( inner_ncactivate_lparam == -1, "got lparam %Id.\n", inner_ncactivate_lparam );

    SetWindowLongPtrW( core_hwnd, GWLP_WNDPROC, (LONG_PTR)outer_proc );
}

static void test_title_bar(void)
{
    UINT message = RegisterWindowMessageW( L"WineCoreTitleBar" );
    HANDLE thread;
    LRESULT ret;
    BOOL themed;

    check_frame( TRUE );
    /* a visual style with rounded captions gives the frame a region */
    if ((themed = has_region())) trace( "the frame has a region.\n" );

    /* kept, but another thread does not reach the window */
    thread = CreateThread( NULL, 0, other_thread, NULL, 0, NULL );
    WaitForSingleObject( thread, 10000 );
    CloseHandle( thread );
    ret = SendMessageW( core_hwnd, message, TITLE_BAR_HOSTED, 0 );
    ok( !ret, "got %Id.\n", ret );

    /* the thread of the window does, with the same value; nobody draws the caption buttons: the frame stays */
    put_extend( TRUE );
    flush_events();
    check_frame( TRUE );

    ret = SendMessageW( core_hwnd, message, TITLE_BAR_HOSTED, 0 );
    ok( ret == TRUE, "got %Id.\n", ret );
    flush_events();
    check_frame( FALSE );
    ok( (GetWindowLongW( core_hwnd, GWL_STYLE ) & (WS_CAPTION | WS_THICKFRAME)) == (WS_CAPTION | WS_THICKFRAME),
        "got style %#lx.\n", GetWindowLongW( core_hwnd, GWL_STYLE ) );
    ok( !has_region(), "the region is still there.\n" );
    SetWindowTextW( core_hwnd, L"text" );
    ok( !has_region(), "the region is still there.\n" );
    test_subclass_order();

    put_extend( FALSE );
    flush_events();
    check_frame( TRUE );
    ok( has_region() == themed, "got region %d.\n", has_region() );

    /* the region of a themed frame does not outlive the frame, and does not come back with the title */
    set_region();
    put_extend( TRUE );
    flush_events();
    check_frame( FALSE );
    ok( !has_region(), "the region is still there.\n" );
    set_region();
    SetWindowTextW( core_hwnd, L"title" );
    ok( !has_region(), "the region is still there.\n" );

    test_maximized();
    ok( !has_region(), "the region is still there.\n" );

    put_extend( FALSE );
    flush_events();
    check_frame( TRUE );
}

static void check_full_( unsigned int line, IApplicationView3 *view, BOOL mode, BOOL full, BOOL visible )
{
    MONITORINFO info = { sizeof(info) };
    boolean value;
    RECT client;
    HRESULT hr;

    hr = IApplicationView3_get_IsFullScreenMode( view, &value );
    ok_(__FILE__, line)( hr == S_OK && value == mode, "got hr %#lx, mode %d.\n", hr, value );
    if (full)
    {
        GetMonitorInfoW( MonitorFromWindow( core_hwnd, MONITOR_DEFAULTTONEAREST ), &info );
        get_client_rect( &client );
        ok_(__FILE__, line)( EqualRect( &client, &info.rcMonitor ), "got client %s, monitor %s.\n",
                             wine_dbgstr_rect( &client ), wine_dbgstr_rect( &info.rcMonitor ) );
    }
    hr = ICoreApplicationViewTitleBar_get_IsVisible( title_bar, &value );
    ok_(__FILE__, line)( hr == S_OK && value == visible, "got hr %#lx, visible %d.\n", hr, value );
}
#define check_full( a, b, c, d ) check_full_( __LINE__, a, b, c, d )

/* from a state of the window into full screen mode and back */
static void test_full_screen_from( IApplicationView3 *view, BOOL extended )
{
    Size size = { 300, 200 };
    RECT before, after;
    WINDOWPLACEMENT old = { sizeof(old) }, new = { sizeof(new) };
    DWORD style = GetWindowLongW( core_hwnd, GWL_STYLE );
    boolean success;
    DOUBLE height;
    HRESULT hr;

    GetWindowRect( core_hwnd, &before );
    GetWindowPlacement( core_hwnd, &old );

    success = FALSE;
    hr = IApplicationView3_TryEnterFullScreenMode( view, &success );
    ok( hr == S_OK && success, "got hr %#lx, success %d.\n", hr, success );
    check_full( view, TRUE, FALSE, TRUE );   /* the window follows */
    GetWindowRect( core_hwnd, &after );
    ok( EqualRect( &before, &after ), "got window %s.\n", wine_dbgstr_rect( &after ) );
    flush_events();
    check_full( view, TRUE, TRUE, FALSE );
    ok( !has_region(), "the region is still there.\n" );
    hr = ICoreApplicationViewTitleBar_get_Height( title_bar, &height );
    ok( hr == S_OK && height == (extended ? 32 : 0), "got hr %#lx, height %f.\n", hr, height );
    ok( SendMessageW( core_hwnd, WM_NCHITTEST, 0, MAKELPARAM( 200, 1 ) ) == HTCLIENT, "got no client area.\n" );

    success = TRUE;
    hr = IApplicationView3_TryEnterFullScreenMode( view, &success );
    ok( hr == S_OK && !success, "got hr %#lx, success %d.\n", hr, success );
    success = TRUE;
    hr = IApplicationView3_TryResizeView( view, size, &success );
    ok( hr == S_OK && !success, "got hr %#lx, success %d.\n", hr, success );
    SendMessageW( core_hwnd, WM_SYSCOMMAND, SC_RESTORE, 0 );
    SetWindowPos( core_hwnd, NULL, 10, 10, 200, 200, SWP_NOZORDER );
    flush_events();
    check_full( view, TRUE, TRUE, FALSE );

    hr = IApplicationView3_ExitFullScreenMode( view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_full( view, FALSE, FALSE, FALSE );
    flush_events();
    check_full( view, FALSE, FALSE, TRUE );
    GetWindowRect( core_hwnd, &after );
    GetWindowPlacement( core_hwnd, &new );
    ok( EqualRect( &before, &after ), "got window %s, expected %s.\n", wine_dbgstr_rect( &after ), wine_dbgstr_rect( &before ) );
    ok( EqualRect( &old.rcNormalPosition, &new.rcNormalPosition ), "got normal position %s, expected %s.\n",
        wine_dbgstr_rect( &new.rcNormalPosition ), wine_dbgstr_rect( &old.rcNormalPosition ) );
    ok( GetWindowLongW( core_hwnd, GWL_STYLE ) == style, "got style %#lx, expected %#lx.\n",
        GetWindowLongW( core_hwnd, GWL_STYLE ), style );
    hr = IApplicationView3_ExitFullScreenMode( view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
}

/* minimized and restored in full screen mode; then left while minimized */
static void test_full_screen_minimized( IApplicationView3 *view )
{
    DWORD style = GetWindowLongW( core_hwnd, GWL_STYLE );
    WINDOWPLACEMENT old = { sizeof(old) }, new = { sizeof(new) };
    RECT before, after;
    boolean success;
    HRESULT hr;

    GetWindowRect( core_hwnd, &before );
    GetWindowPlacement( core_hwnd, &old );
    hr = IApplicationView3_TryEnterFullScreenMode( view, &success );
    ok( hr == S_OK && success, "got hr %#lx, success %d.\n", hr, success );
    flush_events();
    ShowWindow( core_hwnd, SW_MINIMIZE );
    flush_events();
    ok( IsIconic( core_hwnd ), "not minimized.\n" );
    ShowWindow( core_hwnd, SW_RESTORE );
    flush_events();
    ok( !IsIconic( core_hwnd ), "still minimized.\n" );
    check_full( view, TRUE, TRUE, FALSE );

    ShowWindow( core_hwnd, SW_MINIMIZE );
    flush_events();
    hr = IApplicationView3_ExitFullScreenMode( view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    flush_events();
    ok( IsIconic( core_hwnd ), "not minimized.\n" );
    ShowWindow( core_hwnd, SW_RESTORE );
    flush_events();
    check_full( view, FALSE, FALSE, TRUE );
    GetWindowRect( core_hwnd, &after );
    GetWindowPlacement( core_hwnd, &new );
    ok( EqualRect( &before, &after ), "got window %s, expected %s.\n", wine_dbgstr_rect( &after ), wine_dbgstr_rect( &before ) );
    ok( EqualRect( &old.rcNormalPosition, &new.rcNormalPosition ), "got normal position %s, expected %s.\n",
        wine_dbgstr_rect( &new.rcNormalPosition ), wine_dbgstr_rect( &old.rcNormalPosition ) );
    ok( GetWindowLongW( core_hwnd, GWL_STYLE ) == style, "got style %#lx, expected %#lx.\n",
        GetWindowLongW( core_hwnd, GWL_STYLE ), style );
}

static LONG suspending_count;

static HRESULT WINAPI suspending_QueryInterface( IEventHandler_SuspendingEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IEventHandler_SuspendingEventArgs ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI suspending_AddRef( IEventHandler_SuspendingEventArgs *iface )
{
    return 2;
}

static ULONG WINAPI suspending_Release( IEventHandler_SuspendingEventArgs *iface )
{
    return 1;
}

static void check_class_name( IInspectable *object, const WCHAR *expected )
{
    HSTRING str = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName( object, &str );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( str, NULL ), expected ), "got hr %#lx, %s.\n", hr, wine_dbgstr_hstring( str ) );
    WindowsDeleteString( str );
}

/* The operation is not the arguments: .NET takes an identity that it knows already for the object it has made for it, of the
 * class of the arguments, and the application ends with InvalidCastException. */
static HRESULT WINAPI suspending_Invoke( IEventHandler_SuspendingEventArgs *iface, IInspectable *sender, ISuspendingEventArgs *args )
{
    ISuspendingOperation *operation, *other;
    ISuspendingDeferral *deferral;
    IUnknown *unk1, *unk2;
    HRESULT hr;

    suspending_count++;
    hr = ISuspendingEventArgs_get_SuspendingOperation( args, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return S_OK;
    ISuspendingEventArgs_QueryInterface( args, &IID_IUnknown, (void **)&unk1 );
    ISuspendingOperation_QueryInterface( operation, &IID_IUnknown, (void **)&unk2 );
    ok( unk1 != unk2, "the operation is the arguments.\n" );
    IUnknown_Release( unk1 );
    IUnknown_Release( unk2 );
    hr = ISuspendingEventArgs_QueryInterface( args, &IID_ISuspendingOperation, (void **)&other );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
    check_class_name( (IInspectable *)args, L"Windows.ApplicationModel.SuspendingEventArgs" );
    check_class_name( (IInspectable *)operation, L"Windows.ApplicationModel.SuspendingOperation" );
    hr = ISuspendingOperation_GetDeferral( operation, &deferral );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( (IInspectable *)deferral, L"Windows.ApplicationModel.SuspendingDeferral" );
    hr = ISuspendingDeferral_Complete( deferral );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ISuspendingDeferral_Release( deferral );
    ISuspendingOperation_Release( operation );
    return S_OK;
}

static const IEventHandler_SuspendingEventArgsVtbl suspending_vtbl =
{
    suspending_QueryInterface,
    suspending_AddRef,
    suspending_Release,
    suspending_Invoke,
};

static IEventHandler_SuspendingEventArgs suspending_handler = { &suspending_vtbl };

static ICoreApplication *get_core_application(void)
{
    ICoreApplication *application = NULL;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Core_CoreApplication,
                         wcslen( RuntimeClass_Windows_ApplicationModel_Core_CoreApplication ), &str );
    hr = RoGetActivationFactory( str, &IID_ICoreApplication, (void **)&application );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    return application;
}

static void test_suspending(void)
{
    ICoreApplication *application;
    EventRegistrationToken token;
    ICoreDispatcher *dispatcher;
    HRESULT hr;

    if (!(application = get_core_application())) return;
    hr = ICoreWindow_get_Dispatcher( core_window, &dispatcher );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreApplication_add_Suspending( application, &suspending_handler, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICoreWindow_Activate( core_window );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    flush_events();
    ICoreDispatcher_ProcessEvents( dispatcher, CoreProcessEventsOption_ProcessAllIfPresent );
    ShowWindow( core_hwnd, SW_MINIMIZE );
    flush_events();
    ICoreDispatcher_ProcessEvents( dispatcher, CoreProcessEventsOption_ProcessAllIfPresent );
    ok( suspending_count == 1, "got %ld events.\n", suspending_count );
    ShowWindow( core_hwnd, SW_RESTORE );
    flush_events();
    ICoreDispatcher_ProcessEvents( dispatcher, CoreProcessEventsOption_ProcessAllIfPresent );
    hr = ICoreApplication_remove_Suspending( application, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICoreDispatcher_Release( dispatcher );
    ICoreApplication_Release( application );
}

/* the place of the window of an application is kept when it is closed (window.c of windows.ui) */
static const WCHAR place_key[] = L"Software\\WineExplorer\\ApplicationFrame\\Positions";
static const WCHAR place_app[] = L"Wine.PlaceTest_8wekyb3d8bbwe!App";

struct place
{
    DWORD version;
    RECT rect;
    DWORD maximized;
};

static const struct place_test
{
    const char *name;
    struct place before, after;
    BOOL zoomed;
    RECT start;             /* when it is not zoomed */
}
place_tests[] =
{
    { "moved",     { 1, { 120, 50, 620, 450 } }, { 1, { 60, 40, 460, 390 } }, FALSE, { 120, 50, 620, 450 } },
    { "minimized", { 1, { 120, 50, 620, 450 } }, { 1, { 60, 40, 460, 390 } }, FALSE, { 120, 50, 620, 450 } },
    { "topmost",   { 1, { 120, 50, 620, 450 } }, { 1, { 120, 50, 620, 450 } }, FALSE, { 120, 50, 620, 450 } },
    { "zoomed",    { 1, { 120, 50, 620, 450 }, 1 }, { 1, { 120, 50, 620, 450 }, 1 }, TRUE },
    { "outside",   { 1, { -300, -100, 100, 250 } }, { 1, { 0, 0, 400, 350 } }, FALSE, { 0, 0, 400, 350 } },   /* counted from the work area */
    { "large",     { 1, { 0, 0, 20000, 400 } }, { 1 }, TRUE },
};

static void run_place_test(void)
{
    const struct place_test *test;
    WINDOWPLACEMENT placement = { sizeof(placement) };
    RECT rect, start, normal, work;
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(place_tests); i++) if (!strcmp( place_tests[i].name, place_case )) break;
    test = &place_tests[i];
    SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
    start = test->start;
    if (!strcmp( place_case, "outside" )) OffsetRect( &start, work.left, work.top );
    winetest_push_context( "%s", test->name );
    hr = ICoreWindow_Activate( core_window );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    flush_events();
    GetWindowRect( core_hwnd, &rect );
    GetWindowPlacement( core_hwnd, &placement );
    ok( !!IsZoomed( core_hwnd ) == test->zoomed, "got zoomed %d.\n", IsZoomed( core_hwnd ) );
    normal = placement.rcNormalPosition;
    OffsetRect( &normal, work.left, work.top );
    if (!test->zoomed) ok( EqualRect( &rect, &start ), "got %s.\n", wine_dbgstr_rect( &rect ) );
    else if (test->before.maximized) ok( EqualRect( &normal, &test->before.rect ), "got %s.\n", wine_dbgstr_rect( &normal ) );
    else ok( placement.rcNormalPosition.right - placement.rcNormalPosition.left < 20000, "got %s.\n", wine_dbgstr_rect( &placement.rcNormalPosition ) );
    if (!strcmp( place_case, "topmost" )) SetWindowPos( core_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE );
    if (strcmp( place_case, "outside" ) && !test->zoomed) SetWindowPos( core_hwnd, NULL, 60, 40, 400, 350, SWP_NOZORDER );
    if (!strcmp( place_case, "minimized" )) ShowWindow( core_hwnd, SW_MINIMIZE );
    flush_events();
    SendMessageW( core_hwnd, WM_CLOSE, 0, 0 );
    winetest_pop_context();
}

static void test_place( const char *program )
{
    char cmdline[MAX_PATH + 32];
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = { sizeof(si) };
    struct place place, after;
    unsigned int i;
    LSTATUS ret;
    DWORD size;
    RECT work;

    SystemParametersInfoW( SPI_GETWORKAREA, 0, &work, 0 );
    for (i = 0; i < ARRAY_SIZE(place_tests); i++)
    {
        after = place_tests[i].after;
        if (!strcmp( place_tests[i].name, "outside" )) OffsetRect( &after.rect, work.left, work.top );
        winetest_push_context( "%s", place_tests[i].name );
        ret = RegSetKeyValueW( HKEY_CURRENT_USER, place_key, place_app, REG_BINARY, &place_tests[i].before, sizeof(place) );
        ok( !ret, "got %ld.\n", ret );
        sprintf( cmdline, "\"%s\" titlebar place %s", program, place_tests[i].name );
        if (!CreateProcessA( NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
        {
            ok( 0, "CreateProcess failed, error %lu.\n", GetLastError() );
            winetest_pop_context();
            break;
        }
        wait_child_process( &pi );
        memset( &place, 0xcc, sizeof(place) );
        size = sizeof(place);
        ret = RegGetValueW( HKEY_CURRENT_USER, place_key, place_app, RRF_RT_REG_BINARY, NULL, &place, &size );
        ok( !ret && size == sizeof(place), "got %ld, size %lu.\n", ret, size );
        if (place_tests[i].after.rect.right)
            ok( !memcmp( &place, &after, sizeof(place) ), "got %s, maximized %lu.\n", wine_dbgstr_rect( &place.rect ), place.maximized );
        else
            ok( place.maximized == 1 && place.rect.right - place.rect.left < 20000, "got %s, maximized %lu.\n", wine_dbgstr_rect( &place.rect ), place.maximized );
        winetest_pop_context();
    }
    RegDeleteKeyValueW( HKEY_CURRENT_USER, place_key, place_app );
}

static ULONG check_weak_reference( IActivationFactory *factory, void *instance, REFIID iid, BOOL final_release )
{
    IUnknown *object = instance, *identity, *actual, *requested = NULL;
    IWeakReference *weak = NULL, *other;
    IWeakReferenceSource *source;
    IInspectable *resolved;
    HRESULT hr;
    ULONG ref;

    if (factory)
    {
        source = (void *)0xdeadbeef;
        hr = IActivationFactory_QueryInterface( factory, &IID_IWeakReferenceSource, (void **)&source );
        ok( hr == E_NOINTERFACE && !source, "Factory QueryInterface returned %#lx, %p.\n", hr, source );
        if (SUCCEEDED(hr) && source) IWeakReferenceSource_Release( source );
    }

    hr = IUnknown_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr))
        return IUnknown_Release( object );
    hr = IUnknown_QueryInterface( object, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK, "Object QueryInterface returned %#lx.\n", hr );
    hr = IWeakReferenceSource_QueryInterface( source, &IID_IUnknown, (void **)&actual );
    ok( hr == S_OK && actual == identity, "Source identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
    if (SUCCEEDED(hr)) IUnknown_Release( actual );

    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok( hr == S_OK && !!weak, "GetWeakReference returned %#lx, %p.\n", hr, weak );
    if (FAILED(hr) || !weak)
    {
        IWeakReferenceSource_Release( source );
        IUnknown_Release( identity );
        return IUnknown_Release( object );
    }
    hr = IWeakReferenceSource_GetWeakReference( source, &other );
    ok( hr == S_OK && other == weak, "GetWeakReference returned %#lx, %p, expected %p.\n", hr, other, weak );
    if (SUCCEEDED(hr)) IWeakReference_Release( other );
    IWeakReferenceSource_Release( source );

    hr = IUnknown_QueryInterface( object, iid, (void **)&requested );
    ok( hr == S_OK, "Requested interface QueryInterface returned %#lx.\n", hr );
    hr = IWeakReference_Resolve( weak, iid, &resolved );
    ok( hr == S_OK && resolved == (void *)requested, "Resolve returned %#lx, %p, expected %p.\n", hr, resolved, requested );
    if (requested) IUnknown_Release( requested );
    IUnknown_Release( identity );
    ref = IUnknown_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "Resolve identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        ref = IInspectable_Release( resolved );
    }
    if (final_release)
    {
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "Resolve after destruction returned %#lx, %p.\n", hr, resolved );
        if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
    }
    IWeakReference_Release( weak );
    return ref;
}

static void test_current_view_weak_reference(void)
{
    static const WCHAR name[] = L"Windows.UI.ViewManagement.ApplicationView";
    IApplicationViewStatics2 *statics;
    IApplicationViewTitleBar *app_title_bar;
    IActivationFactory *factory;
    IApplicationView3 *view3;
    IApplicationView *view;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, ARRAY_SIZE(name) - 1, &str );
    hr = RoGetActivationFactory( str, &IID_IApplicationViewStatics2, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IApplicationViewStatics2_GetForCurrentView( statics, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        IApplicationViewStatics2_Release( statics );
        return;
    }
    hr = IApplicationViewStatics2_QueryInterface( statics, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) factory = NULL;
    IApplicationViewStatics2_Release( statics );
    hr = IApplicationView_QueryInterface( view, &IID_IApplicationView3, (void **)&view3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IApplicationView3_get_TitleBar( view3, &app_title_bar );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_weak_reference( NULL, app_title_bar, &IID_IApplicationViewTitleBar, FALSE );
        IApplicationView3_Release( view3 );
    }
    check_weak_reference( factory, view, &IID_IApplicationView3, FALSE );
    if (factory) IActivationFactory_Release( factory );
}

static void test_data_transfer_manager(void)
{
    static const WCHAR name[] = L"Windows.ApplicationModel.DataTransfer.DataTransferManager";
    IDataTransferManagerStatics *statics;
    IDataTransferManager *manager;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, ARRAY_SIZE(name) - 1, &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_IDataTransferManagerStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IDataTransferManagerStatics_GetForCurrentView( statics, &manager );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_weak_reference( factory, manager, &IID_IDataTransferManager, FALSE );
        IDataTransferManagerStatics_Release( statics );
    }
    IActivationFactory_Release( factory );
}

static void test_full_screen(void)
{
    static const WCHAR name[] = L"Windows.UI.ViewManagement.ApplicationView";
    IApplicationViewStatics2 *statics;
    IApplicationView3 *view3;
    IApplicationView *view;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, ARRAY_SIZE(name) - 1, &str );
    hr = RoGetActivationFactory( str, &IID_IApplicationViewStatics2, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IApplicationViewStatics2_GetForCurrentView( statics, &view );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IApplicationViewStatics2_Release( statics );
    if (FAILED(hr)) return;
    hr = IApplicationView_QueryInterface( view, &IID_IApplicationView3, (void **)&view3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IApplicationView_Release( view );
    if (FAILED(hr)) return;

    winetest_push_context( "standard" );
    test_full_screen_from( view3, FALSE );
    check_frame( TRUE );
    test_full_screen_minimized( view3 );
    check_frame( TRUE );
    winetest_pop_context();

    put_extend( TRUE );
    flush_events();
    winetest_push_context( "extended" );
    test_full_screen_from( view3, TRUE );
    check_frame( FALSE );
    test_full_screen_minimized( view3 );
    check_frame( FALSE );
    winetest_pop_context();

    ShowWindow( core_hwnd, SW_MAXIMIZE );
    flush_events();
    winetest_push_context( "maximized" );
    test_full_screen_from( view3, TRUE );
    test_full_screen_minimized( view3 );
    winetest_pop_context();
    ShowWindow( core_hwnd, SW_RESTORE );
    put_extend( FALSE );
    flush_events();
    ShowWindow( core_hwnd, SW_MAXIMIZE );
    flush_events();
    winetest_push_context( "maximized standard" );
    test_full_screen_from( view3, FALSE );
    test_full_screen_minimized( view3 );
    winetest_pop_context();
    ShowWindow( core_hwnd, SW_RESTORE );
    flush_events();
    check_frame( TRUE );
    IApplicationView3_Release( view3 );
}

/* ---- the application ---- */

static HRESULT WINAPI view_QueryInterface( IFrameworkView *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IFrameworkView ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI view_AddRef( IFrameworkView *iface )
{
    return 2;
}

static ULONG WINAPI view_Release( IFrameworkView *iface )
{
    return 1;
}

static HRESULT WINAPI activated_QueryInterface( ITypedEventHandler_CoreApplicationView_IActivatedEventArgs *iface,
                                                REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_CoreApplicationView_IActivatedEventArgs ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI activated_AddRef( ITypedEventHandler_CoreApplicationView_IActivatedEventArgs *iface )
{
    return 2;
}

static ULONG WINAPI activated_Release( ITypedEventHandler_CoreApplicationView_IActivatedEventArgs *iface )
{
    return 1;
}

static HRESULT WINAPI activated_Invoke( ITypedEventHandler_CoreApplicationView_IActivatedEventArgs *iface,
                                         ICoreApplicationView *view, IActivatedEventArgs *args )
{
    ISplashScreen *splash;
    HRESULT hr;

    hr = IActivatedEventArgs_get_SplashScreen( args, &splash );
    ok( hr == S_OK && !!splash, "got hr %#lx, splash %p.\n", hr, splash );
    if (SUCCEEDED(hr) && splash) check_weak_reference( NULL, splash, &IID_ISplashScreen, FALSE );
    return S_OK;
}

static const ITypedEventHandler_CoreApplicationView_IActivatedEventArgsVtbl activated_vtbl =
{
    activated_QueryInterface,
    activated_AddRef,
    activated_Release,
    activated_Invoke,
};

static ITypedEventHandler_CoreApplicationView_IActivatedEventArgs activated_handler = {&activated_vtbl};

static HRESULT WINAPI view_GetIids( IFrameworkView *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI view_GetRuntimeClassName( IFrameworkView *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI view_GetTrustLevel( IFrameworkView *iface, TrustLevel *level )
{
    return E_NOTIMPL;
}

/* the view's own bag: WinUI 2 keeps an object in it, without a check that the view has the interface. That it is empty
 * at first and the same object each time is not measured on Windows. */
static void test_view_properties( ICoreApplicationView *view )
{
    IPropertySet *set = NULL, *again = NULL;
    IMap_HSTRING_IInspectable *map;
    ICoreApplicationView5 *view5;
    UINT32 size = 0xdead;
    HRESULT hr;

    hr = ICoreApplicationView_QueryInterface( view, &IID_ICoreApplicationView5, (void **)&view5 );
    ok( hr == S_OK, "got %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = ICoreApplicationView5_get_Properties( view5, &set );
    ok( hr == S_OK && set, "got %#lx, %p.\n", hr, set );
    hr = ICoreApplicationView5_get_Properties( view5, &again );
    ok( hr == S_OK && again == set, "got %#lx, %p and %p.\n", hr, set, again );
    if (again) IPropertySet_Release( again );
    if (set)
    {
        hr = IPropertySet_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map );
        ok( hr == S_OK, "got %#lx.\n", hr );
        hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
        ok( hr == S_OK && !size, "got %#lx, size %u.\n", hr, size );
        IMap_HSTRING_IInspectable_Release( map );
        IPropertySet_Release( set );
    }
    ICoreApplicationView5_Release( view5 );
}

static HRESULT WINAPI view_Initialize( IFrameworkView *iface, ICoreApplicationView *view )
{
    ICoreApplicationView3 *view3;
    EventRegistrationToken token;
    HRESULT hr;

    test_view_properties( view );
    hr = ICoreApplicationView_QueryInterface( view, &IID_ICoreApplicationView3, (void **)&view3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    hr = ICoreApplicationView3_get_TitleBar( view3, &title_bar );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_weak_reference( NULL, view3, &IID_ICoreApplicationView, FALSE );
    if (FAILED(hr)) return hr;
    ICoreApplicationViewTitleBar_AddRef( title_bar );
    check_weak_reference( NULL, title_bar, &IID_ICoreApplicationViewTitleBar, FALSE );
    hr = ICoreApplicationView_add_Activated( view, &activated_handler, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return hr;
}

static HRESULT WINAPI view_SetWindow( IFrameworkView *iface, ICoreWindow *window )
{
    ICoreWindowInterop *interop;
    HRESULT hr;

    hr = ICoreWindow_QueryInterface( window, &iid_core_window_interop, (void **)&interop );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    hr = ICoreWindowInterop_get_WindowHandle( interop, &core_hwnd );
    ok( hr == S_OK && core_hwnd, "got hr %#lx, hwnd %p.\n", hr, core_hwnd );
    ICoreWindowInterop_Release( interop );
    /* before the title bar subclasses the window: a procedure the title bar's must still call */
    if (core_hwnd) inner_proc = (WNDPROC)SetWindowLongPtrW( core_hwnd, GWLP_WNDPROC, (LONG_PTR)inner_window_proc );
    ICoreWindow_AddRef( (core_window = window) );
    return hr;
}

static HRESULT WINAPI view_Load( IFrameworkView *iface, HSTRING entry )
{
    return S_OK;
}

static HRESULT WINAPI view_Run( IFrameworkView *iface )
{
    if (place_case)
    {
        run_place_test();
        fflush( stdout );
        ExitProcess( min( winetest_get_failures(), 255 ) );
    }
    ShowWindow( core_hwnd, SW_SHOWNORMAL );
    SetWindowPos( core_hwnd, NULL, 100, 80, 500, 400, SWP_NOZORDER );
    flush_events();
    test_current_view_weak_reference();
    test_data_transfer_manager();
    test_title_bar();
    test_full_screen();
    test_suspending();
    /* Run ends the process with 0: the failures are for the parent */
    fflush( stdout );
    ExitProcess( min( winetest_get_failures(), 255 ) );
}

static HRESULT WINAPI view_Uninitialize( IFrameworkView *iface )
{
    return S_OK;
}

static const IFrameworkViewVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    view_Initialize,
    view_SetWindow,
    view_Load,
    view_Run,
    view_Uninitialize,
};

static IFrameworkView framework_view = { &view_vtbl };

static HRESULT WINAPI source_QueryInterface( IFrameworkViewSource *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IFrameworkViewSource ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI source_AddRef( IFrameworkViewSource *iface )
{
    return 2;
}

static ULONG WINAPI source_Release( IFrameworkViewSource *iface )
{
    return 1;
}

static HRESULT WINAPI source_GetIids( IFrameworkViewSource *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI source_GetRuntimeClassName( IFrameworkViewSource *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI source_GetTrustLevel( IFrameworkViewSource *iface, TrustLevel *level )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI source_CreateView( IFrameworkViewSource *iface, IFrameworkView **view )
{
    *view = &framework_view;
    return S_OK;
}

static const IFrameworkViewSourceVtbl source_vtbl =
{
    source_QueryInterface,
    source_AddRef,
    source_Release,
    source_GetIids,
    source_GetRuntimeClassName,
    source_GetTrustLevel,
    source_CreateView,
};

static IFrameworkViewSource view_source = { &source_vtbl };

static LONG WINAPI fake_GetCurrentPackageFullName( UINT32 *length, WCHAR *name )
{
    *length = 64;
    return ERROR_INSUFFICIENT_BUFFER;
}

static LONG WINAPI fake_GetCurrentApplicationUserModelId( UINT32 *length, WCHAR *id )
{
    if (*length < ARRAY_SIZE(place_app)) return ERROR_INSUFFICIENT_BUFFER;
    *length = ARRAY_SIZE(place_app);
    wcscpy( id, place_app );
    return ERROR_SUCCESS;
}

/* CoreApplication.Run needs a packaged process; a package needs an installation. Only the module's own import is
 * changed, in this process. */
static BOOL fake_import( const WCHAR *name, const char *function_name, void *fake )
{
    char *module = (char *)LoadLibraryW( name );
    void *function = GetProcAddress( GetModuleHandleW( L"kernelbase.dll" ), function_name );
    const IMAGE_NT_HEADERS *nt = (void *)(module + ((IMAGE_DOS_HEADER *)module)->e_lfanew);
    const IMAGE_IMPORT_DESCRIPTOR *import = (void *)(module +
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    BOOL found = FALSE;

    for (; import->Name; import++)
    {
        void **thunk = (void **)(module + import->FirstThunk);
        DWORD protect;

        for (; *thunk; thunk++)
        {
            if (*thunk != function) continue;
            VirtualProtect( thunk, sizeof(*thunk), PAGE_READWRITE, &protect );
            *thunk = fake;
            VirtualProtect( thunk, sizeof(*thunk), protect, &protect );
            found = TRUE;
        }
    }
    return found;
}

static void run_application(void)
{
    ICoreApplication *application;
    HSTRING str;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Core_CoreApplication,
                         wcslen( RuntimeClass_Windows_ApplicationModel_Core_CoreApplication ), &str );
    hr = RoGetActivationFactory( str, &IID_ICoreApplication, (void **)&application );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    if (FAILED(hr)) return;
    ok( fake_import( L"twinapi.appcore.dll", "GetCurrentPackageFullName", fake_GetCurrentPackageFullName ), "the import was not found.\n" );
    if (place_case)
        ok( fake_import( L"windows.ui.dll", "GetCurrentApplicationUserModelId", fake_GetCurrentApplicationUserModelId ), "the import was not found.\n" );
    hr = ICoreApplication_Run( application, &view_source );
    ok( 0, "Run returned %#lx.\n", hr );
}

START_TEST(titlebar)
{
    PROCESS_INFORMATION pi;
    STARTUPINFOA si = { sizeof(si) };
    char **argv, cmdline[MAX_PATH + 32];
    int argc = winetest_get_mainargs( &argv );

    if (strcmp( winetest_platform, "wine" ))
    {
        skip( "the title bar's host is Wine's own.\n" );
        return;
    }
    if (argc > 2)
    {
        if (argc > 3) place_case = argv[3];
        run_application();
        return;
    }
    sprintf( cmdline, "\"%s\" titlebar run", argv[0] );
    if (!CreateProcessA( NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi ))
    {
        ok( 0, "CreateProcess failed, error %lu.\n", GetLastError() );
        return;
    }
    wait_child_process( &pi );
    test_place( argv[0] );
}
