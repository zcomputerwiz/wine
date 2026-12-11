/*
 * Tests of Windows.Graphics.Capture items, frame pools, sessions and GraphicsCaptureAccess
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
#include "winuser.h"
#include "winstring.h"
#include "d3d11.h"
#include "dxgi.h"
#include "dwmapi.h"

#include "initguid.h"
#include "inspectable.h"
#include "roapi.h"
#include "weakreference.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Graphics
#define WIDL_using_Windows_Graphics_DirectX
#define WIDL_using_Windows_Graphics_DirectX_Direct3D11
#define WIDL_using_Windows_System
#define WIDL_using_Windows_Security_Authorization_AppCapabilityAccess
#define WIDL_using_Windows_Graphics_Capture
#include "windows.foundation.h"
#include "windows.graphics.capture.h"
#include "windows.graphics.capture.interop.h"

#include "wine/test.h"

static HRESULT (WINAPI *pCreateDirect3D11DeviceFromDXGIDevice)( IDXGIDevice *, IInspectable ** );

#define check_interface( a, b, c ) check_interface_( __LINE__, a, b, c )
static void check_interface_( unsigned int line, void *obj, const IID *iid, BOOL supported )
{
    IUnknown *iface = obj, *unknown;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unknown );
    ok_(__FILE__, line)( hr == (supported ? S_OK : E_NOINTERFACE), "%s: got hr %#lx.\n", debugstr_guid( iid ), hr );
    if (SUCCEEDED(hr)) IUnknown_Release( unknown );
}

#define check_class_name( a, b ) check_class_name_( __LINE__, a, b )
static void check_class_name_( unsigned int line, void *obj, const WCHAR *expected )
{
    HSTRING name = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName( (IInspectable *)obj, &name );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), expected ), "got %s.\n",
                         wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );
}

static HRESULT get_factory( const WCHAR *name, const IID *iid, void **out )
{
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, iid, out );
    WindowsDeleteString( str );
    return hr;
}

static void pump_messages( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while ((LONG)(end - GetTickCount()) > 0)
    {
        MsgWaitForMultipleObjects( 0, NULL, FALSE, end - GetTickCount(), QS_ALLINPUT );
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
    }
}

static void close_object( void *obj )
{
    IClosable *closable;
    HRESULT hr;

    hr = IInspectable_QueryInterface( (IInspectable *)obj, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IClosable_Release( closable );
}

/* TypedEventHandler<GraphicsCaptureItem, IInspectable> */
struct closed_handler
{
    ITypedEventHandler_GraphicsCaptureItem_IInspectable ITypedEventHandler_GraphicsCaptureItem_IInspectable_iface;
    LONG ref;
    LONG count;
    IGraphicsCaptureItem *sender;
};

static inline struct closed_handler *impl_from_closed( ITypedEventHandler_GraphicsCaptureItem_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct closed_handler, ITypedEventHandler_GraphicsCaptureItem_IInspectable_iface );
}

static HRESULT WINAPI closed_QueryInterface( ITypedEventHandler_GraphicsCaptureItem_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_GraphicsCaptureItem_IInspectable ))
    {
        *out = iface;
        ITypedEventHandler_GraphicsCaptureItem_IInspectable_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI closed_AddRef( ITypedEventHandler_GraphicsCaptureItem_IInspectable *iface )
{
    return InterlockedIncrement( &impl_from_closed( iface )->ref );
}

static ULONG WINAPI closed_Release( ITypedEventHandler_GraphicsCaptureItem_IInspectable *iface )
{
    return InterlockedDecrement( &impl_from_closed( iface )->ref );
}

static HRESULT WINAPI closed_Invoke( ITypedEventHandler_GraphicsCaptureItem_IInspectable *iface, IGraphicsCaptureItem *sender,
                                     IInspectable *args )
{
    struct closed_handler *impl = impl_from_closed( iface );
    impl->sender = sender;
    InterlockedIncrement( &impl->count );
    return S_OK;
}

static const ITypedEventHandler_GraphicsCaptureItem_IInspectableVtbl closed_vtbl =
{
    closed_QueryInterface,
    closed_AddRef,
    closed_Release,
    closed_Invoke,
};

/* TypedEventHandler<Direct3D11CaptureFramePool, IInspectable> */
struct arrived_handler
{
    ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable_iface;
    LONG ref;
};

static HRESULT WINAPI arrived_QueryInterface( ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable *iface, REFIID iid, void **out )
{
    *out = iface;
    return S_OK;
}

static ULONG WINAPI arrived_AddRef( ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable *iface )
{
    return 2;
}

static ULONG WINAPI arrived_Release( ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable *iface )
{
    return 1;
}

static HRESULT WINAPI arrived_Invoke( ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable *iface,
                                      IDirect3D11CaptureFramePool *sender, IInspectable *args )
{
    return S_OK;
}

static const ITypedEventHandler_Direct3D11CaptureFramePool_IInspectableVtbl arrived_vtbl =
{
    arrived_QueryInterface,
    arrived_AddRef,
    arrived_Release,
    arrived_Invoke,
};

static void test_access(void)
{
    IAsyncOperation_AppCapabilityAccessStatus *operation;
    IGraphicsCaptureAccessStatics *statics;
    AppCapabilityAccessStatus result;
    IAsyncInfo *info;
    AsyncStatus status;
    HRESULT hr;
    int kind;

    hr = get_factory( L"Windows.Graphics.Capture.GraphicsCaptureAccess", &IID_IGraphicsCaptureAccessStatics, (void **)&statics );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        win_skip( "GraphicsCaptureAccess is not available.\n" );
        return;
    }
    check_interface( statics, &IID_IAgileObject, TRUE );

    for (kind = GraphicsCaptureAccessKind_Borderless; kind <= GraphicsCaptureAccessKind_Programmatic; kind++)
    {
        winetest_push_context( "kind %d", kind );
        hr = IGraphicsCaptureAccessStatics_RequestAccessAsync( statics, kind, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IAsyncOperation_AppCapabilityAccessStatus_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        status = Started;
        hr = IAsyncInfo_get_Status( info, &status );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( status == Completed, "got status %d.\n", status );
        result = AppCapabilityAccessStatus_DeniedBySystem;
        hr = IAsyncOperation_AppCapabilityAccessStatus_GetResults( operation, &result );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( result == AppCapabilityAccessStatus_Allowed, "got result %d.\n", result );
        IAsyncInfo_Release( info );
        IAsyncOperation_AppCapabilityAccessStatus_Release( operation );
        winetest_pop_context();
    }
    IGraphicsCaptureAccessStatics_Release( statics );
}

static void get_window_area( HWND window, RECT *rect )
{
    if (FAILED(DwmGetWindowAttribute( window, DWMWA_EXTENDED_FRAME_BOUNDS, rect, sizeof(*rect) )) || IsRectEmpty( rect ))
        GetWindowRect( window, rect );
}

static void test_items( IGraphicsCaptureItemInterop *interop )
{
    MONITORINFO info = {.cbSize = sizeof(info)};
    struct closed_handler closed = {{&closed_vtbl}, 1};
    EventRegistrationToken token;
    IGraphicsCaptureItem *item;
    IActivationFactory *factory;
    HWND window, child, hidden;
    IInspectable *inspectable;
    HMONITOR monitor;
    HSTRING name;
    SizeInt32 size;
    DWORD start;
    HRESULT hr;
    RECT rect;

    hr = IGraphicsCaptureItemInterop_QueryInterface( interop, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    check_interface( interop, &IID_IAgileObject, TRUE );

    /* monitors */
    item = (void *)0xdeadbeef;
    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, (HMONITOR)0x1234, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, NULL, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IGraphicsCaptureItem_Release( item );

    monitor = MonitorFromPoint( (POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY );
    GetMonitorInfoW( monitor, &info );
    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, monitor, &IID_IInspectable, (void **)&inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inspectable );
    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, monitor, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( item, L"Windows.Graphics.Capture.GraphicsCaptureItem" );
    check_interface( item, &IID_IAgileObject, TRUE );
    check_interface( item, &IID_IMarshal, TRUE );
    check_interface( item, &IID_IWeakReferenceSource, TRUE );
    check_interface( item, &IID_IClosable, FALSE );
    hr = IGraphicsCaptureItem_get_Size( item, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size.Width == info.rcMonitor.right - info.rcMonitor.left && size.Height == info.rcMonitor.bottom - info.rcMonitor.top,
        "got size %dx%d.\n", size.Width, size.Height );
    hr = IGraphicsCaptureItem_get_DisplayName( item, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcsncmp( WindowsGetStringRawBuffer( name, NULL ), L"Display ", 8 ), "got name %s.\n",
        wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );
    IGraphicsCaptureItem_Release( item );

    /* windows */
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, NULL, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, (HWND)0x1234, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, GetDesktopWindow(), &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IGraphicsCaptureItem_Release( item );

    hidden = CreateWindowW( L"static", L"hidden", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, NULL, NULL, NULL, NULL );
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, hidden, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    DestroyWindow( hidden );

    window = CreateWindowW( L"static", L"capture test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300, NULL, NULL, NULL, NULL );
    child = CreateWindowW( L"static", L"child", WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, window, NULL, NULL, NULL );
    pump_messages( 200 );
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, child, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    item = (void *)0xdeadbeef;
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, window, &IID_IClosable, (void **)&item );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
    ok( !item, "got %p.\n", item );
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, window, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    get_window_area( window, &rect );
    hr = IGraphicsCaptureItem_get_Size( item, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size.Width == rect.right - rect.left && size.Height == rect.bottom - rect.top, "got size %dx%d, expected %ldx%ld.\n",
        size.Width, size.Height, rect.right - rect.left, rect.bottom - rect.top );
    hr = IGraphicsCaptureItem_get_DisplayName( item, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"capture test" ), "got name %s.\n",
        wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );

    /* the size and the name follow the window */
    SetWindowTextW( window, L"renamed" );
    MoveWindow( window, 100, 100, 500, 350, TRUE );
    pump_messages( 200 );
    get_window_area( window, &rect );
    hr = IGraphicsCaptureItem_get_Size( item, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size.Width == rect.right - rect.left && size.Height == rect.bottom - rect.top, "got size %dx%d, expected %ldx%ld.\n",
        size.Width, size.Height, rect.right - rect.left, rect.bottom - rect.top );
    hr = IGraphicsCaptureItem_get_DisplayName( item, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"renamed" ), "got name %s.\n",
        wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );

    /* Closed follows the window's destruction */
    hr = IGraphicsCaptureItem_add_Closed( item, &closed.ITypedEventHandler_GraphicsCaptureItem_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( closed.ref > 1, "got ref %ld.\n", closed.ref );
    DestroyWindow( window );
    start = GetTickCount();
    while (!closed.count && GetTickCount() - start < 2000) pump_messages( 20 );
    ok( closed.count == 1, "got count %ld.\n", closed.count );
    if (closed.sender)
    {
        IUnknown *sender_identity, *item_identity;

        /* Windows passes another interface of the item */
        IUnknown_QueryInterface( (IUnknown *)closed.sender, &IID_IUnknown, (void **)&sender_identity );
        IGraphicsCaptureItem_QueryInterface( item, &IID_IUnknown, (void **)&item_identity );
        ok( sender_identity == item_identity, "got sender %p, expected %p.\n", sender_identity, item_identity );
        IUnknown_Release( sender_identity );
        IUnknown_Release( item_identity );
    }
    hr = IGraphicsCaptureItem_remove_Closed( item, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItem_remove_Closed( item, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( closed.ref == 1, "got ref %ld.\n", closed.ref );
    IGraphicsCaptureItem_Release( item );
}

static void test_pool( IGraphicsCaptureItemInterop *interop, IDirect3DDevice *device )
{
    static const DirectXPixelFormat bad_formats[] =
    {
        DirectXPixelFormat_Unknown, DirectXPixelFormat_R8G8B8A8UIntNormalizedSrgb, DirectXPixelFormat_B8G8R8A8UIntNormalizedSrgb,
        DirectXPixelFormat_R10G10B10A2UIntNormalized,
    };
    static const DirectXPixelFormat good_formats[] =
    {
        DirectXPixelFormat_B8G8R8A8UIntNormalized, DirectXPixelFormat_R8G8B8A8UIntNormalized, DirectXPixelFormat_R16G16B16A16Float,
    };
    struct arrived_handler arrived = {{&arrived_vtbl}};
    IDirect3D11CaptureFramePoolStatics2 *statics2;
    IDirect3D11CaptureFramePoolStatics *statics;
    IGraphicsCaptureSession *session, *second;
    IGraphicsCaptureSession2 *session2;
    IGraphicsCaptureSession3 *session3;
    IDirect3D11CaptureFramePool *pool;
    IDirect3D11CaptureFrame *frame;
    SizeInt32 size = {64, 48};
    EventRegistrationToken token, unknown = {0x12345678};
    IGraphicsCaptureItem *item;
    IDispatcherQueue *queue;
    boolean value;
    HRESULT hr;
    UINT i;

    hr = get_factory( L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &IID_IDirect3D11CaptureFramePoolStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = get_factory( L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &IID_IDirect3D11CaptureFramePoolStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, NULL, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* parameters */
    for (i = 0; i < ARRAY_SIZE(bad_formats); i++)
    {
        pool = (void *)0xdeadbeef;
        hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, bad_formats[i], 2, size, &pool );
        ok( hr == E_INVALIDARG, "format %d: got hr %#lx.\n", bad_formats[i], hr );
    }
    for (i = 0; i < ARRAY_SIZE(good_formats); i++)
    {
        hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, good_formats[i], 2, size, &pool );
        ok( hr == S_OK, "format %d: got hr %#lx.\n", good_formats[i], hr );
        if (SUCCEEDED(hr)) IDirect3D11CaptureFramePool_Release( pool );
    }
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 2,
                                                                  (SizeInt32){0, 0}, &pool );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 2,
                                                                  (SizeInt32){-1, 10}, &pool );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 100,
                                                                  size, &pool );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, -1,
                                                                  size, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDirect3D11CaptureFramePool_Release( pool );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 0,
                                                                  size, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, NULL, &session );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    IDirect3D11CaptureFramePool_Release( pool );

    /* a pool from Create on a thread without a dispatcher queue */
    hr = IDirect3D11CaptureFramePoolStatics_Create( statics, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 2, size, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( pool, L"Windows.Graphics.Capture.Direct3D11CaptureFramePool" );
    check_interface( pool, &IID_IAgileObject, TRUE );
    check_interface( pool, &IID_IClosable, TRUE );
    queue = (void *)0xdeadbeef;
    hr = IDirect3D11CaptureFramePool_get_DispatcherQueue( pool, &queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !queue, "got %p.\n", queue );
    frame = (void *)0xdeadbeef;
    hr = IDirect3D11CaptureFramePool_TryGetNextFrame( pool, &frame );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !frame, "got %p.\n", frame );
    hr = IDirect3D11CaptureFramePool_add_FrameArrived( pool,
            &arrived.ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_remove_FrameArrived( pool, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_remove_FrameArrived( pool, unknown );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_Recreate( pool, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 3, (SizeInt32){320, 200} );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* one session per pool */
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_class_name( session, L"Windows.Graphics.Capture.GraphicsCaptureSession" );
    check_interface( session, &IID_IAgileObject, TRUE );
    check_interface( session, &IID_IClosable, TRUE );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &second );
    ok( hr == E_UNEXPECTED, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, NULL, &second );
    ok( hr == E_UNEXPECTED, "got hr %#lx.\n", hr );

    hr = IGraphicsCaptureSession_QueryInterface( session, &IID_IGraphicsCaptureSession2, (void **)&session2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    value = 2;
    hr = IGraphicsCaptureSession2_get_IsCursorCaptureEnabled( session2, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    hr = IGraphicsCaptureSession2_put_IsCursorCaptureEnabled( session2, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession2_get_IsCursorCaptureEnabled( session2, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got %d.\n", value );
    IGraphicsCaptureSession2_Release( session2 );

    hr = IGraphicsCaptureSession_QueryInterface( session, &IID_IGraphicsCaptureSession3, (void **)&session3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    value = 2;
    hr = IGraphicsCaptureSession3_get_IsBorderRequired( session3, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == TRUE, "got %d.\n", value );
    hr = IGraphicsCaptureSession3_put_IsBorderRequired( session3, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession3_get_IsBorderRequired( session3, &value );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( value == FALSE, "got %d.\n", value );
    IGraphicsCaptureSession3_Release( session3 );

    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* closing the pool while it captures */
    close_object( pool );
    frame = (void *)0xdeadbeef;
    hr = IDirect3D11CaptureFramePool_TryGetNextFrame( pool, &frame );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    ok( !frame, "got %p.\n", frame );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &second );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    close_object( session );
    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    close_object( session );

    IGraphicsCaptureSession_Release( session );
    IDirect3D11CaptureFramePool_Release( pool );
    IGraphicsCaptureItem_Release( item );
    IDirect3D11CaptureFramePoolStatics2_Release( statics2 );
    IDirect3D11CaptureFramePoolStatics_Release( statics );
}

static IDirect3DDevice *create_device(void)
{
    IInspectable *inspectable = NULL;
    IDirect3DDevice *device = NULL;
    IDXGIDevice *dxgi_device;
    ID3D11Device *d3d11;
    HRESULT hr;

    hr = D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION,
                            &d3d11, NULL, NULL );
    if (FAILED(hr))
        hr = D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION,
                                &d3d11, NULL, NULL );
    if (FAILED(hr)) return NULL;
    ID3D11Device_QueryInterface( d3d11, &IID_IDXGIDevice, (void **)&dxgi_device );
    hr = pCreateDirect3D11DeviceFromDXGIDevice( dxgi_device, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (inspectable)
    {
        IInspectable_QueryInterface( inspectable, &IID_IDirect3DDevice, (void **)&device );
        IInspectable_Release( inspectable );
    }
    IDXGIDevice_Release( dxgi_device );
    ID3D11Device_Release( d3d11 );
    return device;
}

START_TEST(capture)
{
    IGraphicsCaptureItemInterop *interop;
    IDirect3DDevice *device;
    HRESULT hr;

    pCreateDirect3D11DeviceFromDXGIDevice = (void *)GetProcAddress( GetModuleHandleW( L"d3d11.dll" ), "CreateDirect3D11DeviceFromDXGIDevice" );

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    test_access();

    hr = get_factory( L"Windows.Graphics.Capture.GraphicsCaptureItem", &IID_IGraphicsCaptureItemInterop, (void **)&interop );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        win_skip( "GraphicsCaptureItem is not available.\n" );
        RoUninitialize();
        return;
    }
    test_items( interop );

    if (!pCreateDirect3D11DeviceFromDXGIDevice) win_skip( "No CreateDirect3D11DeviceFromDXGIDevice.\n" );
    else if (!(device = create_device())) skip( "No Direct3D 11 device.\n" );
    else
    {
        test_pool( interop, device );
        IDirect3DDevice_Release( device );
    }

    IGraphicsCaptureItemInterop_Release( interop );
    RoUninitialize();
}
