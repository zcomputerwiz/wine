/*
 * Copyright 2025 Zhiyi Zhang for CodeWeavers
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
#include <stdarg.h>
#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#include "weakreference.h"
#include "wine/test.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_UI_Core
#define WIDL_using_Windows_UI_Input
#define WIDL_using_Windows_UI_ViewManagement
#define WIDL_using_Windows_UI_Core_Preview
#include "windows.ui.core.h"
#include "windows.ui.input.h"
#include "windows.ui.viewmanagement.h"
#include "initguid.h"
#include "windows.ui.core.corewindow.interop.h"
#include "inputpaneinterop.h"
#include "windows.ui.core.preview.h"

#define check_interface( obj, iid, exp ) check_interface_( __LINE__, obj, iid, exp )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *unk, *iface = obj;
    HRESULT hr, expected_hr;

    expected_hr = supported ? S_OK : E_NOINTERFACE;
    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == expected_hr, "Got hr %#lx, expected %#lx.\n", hr, expected_hr );
    if (SUCCEEDED( hr ))
        IUnknown_Release( unk );
}

/* CloseRequested: a handler that refuses, or that takes a deferral */
struct close_handler
{
    IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs iface;
    LONG ref;
    BOOL refuse, defer;
    unsigned int calls;
    IDeferral *deferral;
};

static HRESULT WINAPI close_handler_QueryInterface( IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs *iface,
                                                    REFIID iid, void **out )
{
    *out = NULL;
    if (!IsEqualGUID( iid, &IID_IUnknown ) && !IsEqualGUID( iid, &IID_IAgileObject ) &&
        !IsEqualGUID( iid, &IID_IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs )) return E_NOINTERFACE;
    *out = iface;
    IUnknown_AddRef( (IUnknown *)iface );
    return S_OK;
}

static ULONG WINAPI close_handler_AddRef( IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct close_handler, iface )->ref );
}

static ULONG WINAPI close_handler_Release( IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct close_handler, iface )->ref );
}

static HRESULT WINAPI close_handler_Invoke( IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs *iface, IInspectable *sender,
                                            ISystemNavigationCloseRequestedPreviewEventArgs *args )
{
    struct close_handler *handler = CONTAINING_RECORD( iface, struct close_handler, iface );
    boolean handled = TRUE;
    HRESULT hr;

    handler->calls++;
    ok( !!sender, "no sender.\n" );
    hr = ISystemNavigationCloseRequestedPreviewEventArgs_get_Handled( args, &handled );
    ok( hr == S_OK && !handled, "got hr %#lx, handled %d.\n", hr, handled );
    if (handler->refuse)
    {
        hr = ISystemNavigationCloseRequestedPreviewEventArgs_put_Handled( args, TRUE );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    if (handler->defer)
    {
        hr = ISystemNavigationCloseRequestedPreviewEventArgs_GetDeferral( args, &handler->deferral );
        ok( hr == S_OK && !!handler->deferral, "got hr %#lx.\n", hr );
    }
    return S_OK;
}

static const IEventHandler_SystemNavigationCloseRequestedPreviewEventArgsVtbl close_handler_vtbl =
{
    close_handler_QueryInterface,
    close_handler_AddRef,
    close_handler_Release,
    close_handler_Invoke,
};

/* Wine's own window: Windows raises the event for the view of an application only. The window is closed at the end */
static void check_CloseRequested( HWND hwnd )
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_Core_Preview_SystemNavigationManagerPreview;
    struct close_handler handler = { { &close_handler_vtbl }, 1 };
    ISystemNavigationManagerPreviewStatics *statics;
    ISystemNavigationManagerPreview *manager;
    EventRegistrationToken token;
    HSTRING str;
    HRESULT hr;
    MSG msg;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_ISystemNavigationManagerPreviewStatics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = ISystemNavigationManagerPreviewStatics_GetForCurrentView( statics, &manager );
    ok( hr == S_OK && !!manager, "got hr %#lx.\n", hr );
    hr = ISystemNavigationManagerPreview_add_CloseRequested( manager, &handler.iface, &token );
    ok( hr == S_OK && !!token.value, "got hr %#lx.\n", hr );

    handler.refuse = TRUE;
    SendMessageW( hwnd, WM_CLOSE, 0, 0 );
    ok( handler.calls == 1, "got %u calls.\n", handler.calls );
    ok( IsWindow( hwnd ), "a refused window was closed.\n" );

    handler.defer = TRUE;
    SendMessageW( hwnd, WM_CLOSE, 0, 0 );
    ok( handler.calls == 2 && !!handler.deferral, "got %u calls, deferral %p.\n", handler.calls, handler.deferral );
    if (handler.deferral)
    {
        hr = IDeferral_Complete( handler.deferral );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IDeferral_Release( handler.deferral );
        handler.deferral = NULL;
    }
    while (PeekMessageW( &msg, hwnd, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    ok( IsWindow( hwnd ), "a refused window was closed after its deferral.\n" );

    handler.refuse = FALSE;
    SendMessageW( hwnd, WM_CLOSE, 0, 0 );
    ok( handler.calls == 3 && !!handler.deferral, "got %u calls, deferral %p.\n", handler.calls, handler.deferral );
    while (PeekMessageW( &msg, hwnd, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    ok( IsWindow( hwnd ), "the window was closed before the deferral was completed.\n" );
    if (handler.deferral)
    {
        hr = IDeferral_Complete( handler.deferral );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IDeferral_Complete( handler.deferral );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IDeferral_Release( handler.deferral );
    }
    while (PeekMessageW( &msg, hwnd, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
    ok( !IsWindow( hwnd ), "the window is still there.\n" );

    hr = ISystemNavigationManagerPreview_remove_CloseRequested( manager, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.ref == 1, "got ref %ld.\n", handler.ref );
    ISystemNavigationManagerPreview_Release( manager );
    ISystemNavigationManagerPreviewStatics_Release( statics );
}

static void test_CoreWindow(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_Core_CoreWindow;
    ICoreWindowStatic *core_window_static;
    IActivationFactory *factory;
    ICoreWindow *core_window;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    if (FAILED( hr ))
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IAgileObject, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IActivationFactory, TRUE );
    check_interface( factory, &IID_ICoreWindowStatic, TRUE );

    /* Test ICoreWindowStatic */
    hr = IActivationFactory_QueryInterface( factory, &IID_ICoreWindowStatic, (void **)&core_window_static );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );

    /* Crash on Windows */
    if (0)
    {
    hr = ICoreWindowStatic_GetForCurrentThread( core_window_static, 0 );
    ok( hr == E_INVALIDARG, "Got unexpected hr %#lx.\n", hr );
    }

    /* How to create a ICoreWindow? */
    core_window = (ICoreWindow *)0xdeadbeef;
    hr = ICoreWindowStatic_GetForCurrentThread( core_window_static, &core_window );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    ok( core_window == NULL, "Got unexpected core_window.\n" );

    ICoreWindowStatic_Release( core_window_static );

    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "Got unexpected ref %ld.\n", ref );
}

static void test_CoreCursor(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_Core_CoreCursor;
    static const struct
    {
        UINT32 type, id, expect_type, expect_id;
    }
    tests[] =
    {
        { CoreCursorType_Arrow, 0, CoreCursorType_Arrow, 0 },
        { CoreCursorType_Hand, 0, CoreCursorType_Hand, 0 },
        { CoreCursorType_Arrow, 5, CoreCursorType_Arrow, 5 },
        { CoreCursorType_Custom, 101, CoreCursorType_Custom, 101 },
        { CoreCursorType_Custom, 0, CoreCursorType_Custom, 0 },
        { CoreCursorType_Person, 0, CoreCursorType_Person, 0 },
        { CoreCursorType_Person + 1, 0, CoreCursorType_Person, 0 },
        { 99, 7, CoreCursorType_Person, 0 },
    };
    ICoreCursorFactory *cursor_factory;
    ICoreCursor *cursor, *cursor2;
    IActivationFactory *factory;
    CoreCursorType type;
    HSTRING str;
    unsigned int i;
    UINT32 id;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    if (FAILED( hr ))
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    check_interface( factory, &IID_IAgileObject, TRUE );
    hr = IActivationFactory_QueryInterface( factory, &IID_ICoreCursorFactory, (void **)&cursor_factory );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%u", i );
        hr = ICoreCursorFactory_CreateCursor( cursor_factory, tests[i].type, tests[i].id, &cursor );
        ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
        check_interface( cursor, &IID_IAgileObject, TRUE );
        hr = ICoreCursor_get_Type( cursor, &type );
        ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
        ok( type == tests[i].expect_type, "Got type %d.\n", type );
        hr = ICoreCursor_get_Id( cursor, &id );
        ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
        ok( id == tests[i].expect_id, "Got id %u.\n", id );
        ICoreCursor_Release( cursor );
        winetest_pop_context();
    }

    /* equal arguments give separate objects */
    hr = ICoreCursorFactory_CreateCursor( cursor_factory, CoreCursorType_Hand, 0, &cursor );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    hr = ICoreCursorFactory_CreateCursor( cursor_factory, CoreCursorType_Hand, 0, &cursor2 );
    ok( hr == S_OK, "Got unexpected hr %#lx.\n", hr );
    ok( cursor != cursor2, "Got the same object.\n" );
    ICoreCursor_Release( cursor2 );
    ICoreCursor_Release( cursor );

    ICoreCursorFactory_Release( cursor_factory );
    IActivationFactory_Release( factory );
}

static void check_weak_reference( IActivationFactory *factory, void *instance, REFIID iid, BOOL final_release )
{
    IUnknown *object = instance, *identity, *actual, *requested;
    IWeakReference *weak, *other;
    IWeakReferenceSource *source;
    IInspectable *resolved;
    HRESULT hr;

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
    {
        IUnknown_Release( object );
        return;
    }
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
        IUnknown_Release( object );
        return;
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
    IUnknown_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "Resolve identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        IInspectable_Release( resolved );
    }
    if (final_release)
    {
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "Resolve after destruction returned %#lx, %p.\n", hr, resolved );
        if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
    }
    IWeakReference_Release( weak );
}

static void test_InputPane( HWND window )
{
    static const WCHAR *name = RuntimeClass_Windows_UI_ViewManagement_InputPane;
    IActivationFactory *factory;
    IInputPaneInterop *interop;
    IInputPane *pane;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_IInputPaneInterop, (void **)&interop );
    if (hr == E_NOINTERFACE)
        win_skip( "IInputPaneInterop is not available.\n" );
    else if (SUCCEEDED(hr))
    {
        hr = IInputPaneInterop_GetForWindow( interop, window, &IID_IInputPane, (void **)&pane );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_weak_reference( factory, pane, &IID_IInputPane2, FALSE );
        IInputPaneInterop_Release( interop );
    }
    else ok( 0, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
}

static void test_SystemNavigationManager(void)
{
    static const WCHAR *name = RuntimeClass_Windows_UI_Core_SystemNavigationManager;
    ISystemNavigationManagerStatics *statics;
    ISystemNavigationManager *manager;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IActivationFactory_QueryInterface( factory, &IID_ISystemNavigationManagerStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = ISystemNavigationManagerStatics_GetForCurrentView( statics, &manager );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr)) check_weak_reference( factory, manager, &IID_ISystemNavigationManager, FALSE );
        ISystemNavigationManagerStatics_Release( statics );
    }
    IActivationFactory_Release( factory );
}

/* the window XamlShim gives a XAML Islands thread (Wine only); its shape is the one measured on Windows 11 after
 * WindowsXamlManager.InitializeForCurrentThread */
static DWORD WINAPI island_window_thread( void *arg )
{
    HRESULT (WINAPI *create)( ICoreWindow ** ) = arg;
    ICoreWindowStatic *statics;
    ICoreWindowInterop *interop;
    ICoreDispatcher *dispatcher;
    ICoreWindow *window, *current;
    ICoreCursor *cursor, *cursor2;
    CoreCursorType type;
    WCHAR buffer[64];
    HWND hwnd, message_parent, probe;
    boolean visible;
    HSTRING str;
    HRESULT hr;
    Rect rect;

    hr = RoInitialize( RO_INIT_SINGLETHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCreateString( RuntimeClass_Windows_UI_Core_CoreWindow, wcslen( RuntimeClass_Windows_UI_Core_CoreWindow ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_ICoreWindowStatic, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );

    hr = create( &window );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = create( &current );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    hr = ICoreWindowStatic_GetForCurrentThread( statics, &current );
    ok( hr == S_OK && current == window, "got hr %#lx, %p and %p.\n", hr, current, window );
    if (current) ICoreWindow_Release( current );

    hr = ICoreWindow_get_Bounds( window, &rect );
    ok( hr == S_OK && !rect.X && !rect.Y && rect.Width == 1 && rect.Height == 1, "got hr %#lx, %f,%f %fx%f.\n", hr,
        rect.X, rect.Y, rect.Width, rect.Height );
    hr = ICoreWindow_get_Visible( window, &visible );
    ok( hr == S_OK && !visible, "got hr %#lx, visible %d.\n", hr, visible );
    hr = ICoreWindow_get_Dispatcher( window, &dispatcher );
    ok( hr == S_OK && !!dispatcher, "got hr %#lx.\n", hr );
    if (dispatcher) check_weak_reference( NULL, dispatcher, &IID_ICoreAcceleratorKeys, FALSE );

    hr = ICoreWindow_QueryInterface( window, &IID_ICoreWindowInterop, (void **)&interop );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hwnd = NULL;
    hr = ICoreWindowInterop_get_WindowHandle( interop, &hwnd );
    ok( hr == S_OK && !!hwnd, "got hr %#lx, hwnd %p.\n", hr, hwnd );
    ICoreWindowInterop_Release( interop );
    test_InputPane( hwnd );
    test_SystemNavigationManager();

    GetClassNameW( hwnd, buffer, ARRAY_SIZE(buffer) );
    ok( !wcscmp( buffer, L"Windows.UI.Core.CoreWindow" ), "got class %s.\n", wine_dbgstr_w( buffer ) );
    GetWindowTextW( hwnd, buffer, ARRAY_SIZE(buffer) );
    ok( !wcscmp( buffer, L"DesktopWindowXamlSource" ), "got title %s.\n", wine_dbgstr_w( buffer ) );
    ok( GetWindowLongW( hwnd, GWL_STYLE ) == (WS_CHILD | WS_CLIPSIBLINGS), "got style %#lx.\n", GetWindowLongW( hwnd, GWL_STYLE ) );
    ok( GetWindowLongW( hwnd, GWL_EXSTYLE ) == (WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP), "got exstyle %#lx.\n",
        GetWindowLongW( hwnd, GWL_EXSTYLE ) );
    probe = CreateWindowExW( 0, L"static", NULL, WS_CHILD, 0, 0, 1, 1, HWND_MESSAGE, NULL, NULL, NULL );
    message_parent = GetAncestor( probe, GA_PARENT );
    DestroyWindow( probe );
    ok( GetAncestor( hwnd, GA_PARENT ) == message_parent, "got parent %p, message-only %p.\n", GetAncestor( hwnd, GA_PARENT ), message_parent );
    ok( !IsWindowVisible( hwnd ), "window is visible.\n" );

    hr = ICoreWindow_Activate( window );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( GetWindowLongW( hwnd, GWL_STYLE ) == (WS_CHILD | WS_CLIPSIBLINGS | WS_VISIBLE), "got style %#lx.\n",
        GetWindowLongW( hwnd, GWL_STYLE ) );
    hr = ICoreWindow_get_Visible( window, &visible );
    ok( hr == S_OK && !visible, "got hr %#lx, visible %d.\n", hr, visible );

    /* an arrow until set; programs read it back to restore it (Snipping Tool's crop handles) */
    cursor = NULL;
    hr = ICoreWindow_get_PointerCursor( window, &cursor );
    ok( hr == S_OK && !!cursor, "got hr %#lx, cursor %p.\n", hr, cursor );
    if (cursor)
    {
        hr = ICoreCursor_get_Type( cursor, &type );
        ok( hr == S_OK && type == CoreCursorType_Arrow, "got hr %#lx, type %d.\n", hr, type );
        hr = ICoreWindow_get_PointerCursor( window, &cursor2 );
        ok( hr == S_OK && cursor2 == cursor, "got hr %#lx, %p and %p.\n", hr, cursor2, cursor );
        if (cursor2) ICoreCursor_Release( cursor2 );
        ICoreCursor_Release( cursor );
    }
    hr = ICoreWindow_put_PointerCursor( window, NULL );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    cursor = (void *)0xdeadbeef;
    hr = ICoreWindow_get_PointerCursor( window, &cursor );
    ok( hr == S_OK && !cursor, "got hr %#lx, cursor %p.\n", hr, cursor );

    check_CloseRequested( hwnd );

    ICoreWindow_Release( window );
    ICoreWindowStatic_Release( statics );
    RoUninitialize();
    return 0;
}

/* PointerPoint's statics read a pointer's information: a pointer without any (here, one this thread never saw) is an
 * invalid argument (Windows 11) */
static void test_PointerPoint(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_Input_PointerPoint;
    IPointerPointStatics *statics;
    IPointerPoint *point;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IPointerPointStatics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    point = (void *)0xdeadbeef;
    hr = IPointerPointStatics_GetCurrentPoint( statics, 4242, &point );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( point == (void *)0xdeadbeef, "got point %p.\n", point );

    IPointerPointStatics_Release( statics );
}

static void test_island_window(void)
{
    HRESULT (WINAPI *create)( ICoreWindow ** );
    HMODULE module = LoadLibraryW( L"windows.ui.dll" );
    HANDLE thread;

    if (!(create = (void *)GetProcAddress( module, "WineUICreateIslandCoreWindow" )))
    {
        win_skip( "WineUICreateIslandCoreWindow not found.\n" );
        FreeLibrary( module );
        return;
    }
    thread = CreateThread( NULL, 0, island_window_thread, create, 0, NULL );
    ok( !WaitForSingleObject( thread, 10000 ), "thread did not finish.\n" );
    CloseHandle( thread );
    FreeLibrary( module );
}

START_TEST(corewindow)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_CoreWindow();
    test_CoreCursor();

    test_PointerPoint();
    test_island_window();

    RoUninitialize();
}
