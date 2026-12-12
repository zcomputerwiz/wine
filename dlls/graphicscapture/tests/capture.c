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
#include "dcomp.h"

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
#include "windows.graphics.directx.direct3d11.interop.h"

/* dcomp.h comes before initguid.h (it pulls in headers whose GUIDs dxguid and uuid have); no library has this one */
DEFINE_GUID(IID_test_IDCompositionDevice, 0xc37ea93a, 0xe7aa, 0x450d, 0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3);

#include "wine/test.h"

static HRESULT (WINAPI *pCreateDirect3D11DeviceFromDXGIDevice)( IDXGIDevice *, IInspectable ** );
static HRESULT (WINAPI *pDCompositionCreateDevice)( IDXGIDevice *, REFIID, void ** );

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
    LONG count;
    DWORD thread;
    HANDLE event;
};

static inline struct arrived_handler *impl_from_arrived( ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct arrived_handler, ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable_iface );
}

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
    struct arrived_handler *impl = impl_from_arrived( iface );

    if (InterlockedIncrement( &impl->count ) == 1)
    {
        impl->thread = GetCurrentThreadId();
        if (impl->event) SetEvent( impl->event );
    }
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
    check_interface( pool, &IID_IWeakReferenceSource, TRUE );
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
    check_interface( session, &IID_IWeakReferenceSource, TRUE );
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

static const COLORREF window_color = RGB( 0x20, 0x80, 0xc0 );

static LRESULT CALLBACK solid_wndproc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint( hwnd, &ps );
        HBRUSH brush = CreateSolidBrush( window_color );
        RECT rect;

        GetClientRect( hwnd, &rect );
        FillRect( dc, &rect, brush );
        DeleteObject( brush );
        EndPaint( hwnd, &ps );
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW( hwnd, msg, wparam, lparam );
}

/* waits up to 3 s for a frame, pumping messages */
static IDirect3D11CaptureFrame *wait_frame( IDirect3D11CaptureFramePool *pool )
{
    IDirect3D11CaptureFrame *frame = NULL;
    DWORD start = GetTickCount();
    HRESULT hr;

    while (GetTickCount() - start < 3000)
    {
        hr = IDirect3D11CaptureFramePool_TryGetNextFrame( pool, &frame );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        if (frame) break;
        pump_messages( 20 );
    }
    return frame;
}

static ID3D11Texture2D *frame_texture( IDirect3D11CaptureFrame *frame )
{
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess *access;
    ID3D11Texture2D *texture = NULL;
    IDirect3DSurface *surface;
    HRESULT hr;

    hr = IDirect3D11CaptureFrame_get_Surface( frame, &surface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3DSurface_QueryInterface( surface,
            &IID___x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess, (void **)&access );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_GetInterface( access, &IID_ID3D11Texture2D,
                                                                                               (void **)&texture );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_Release( access );
    IDirect3DSurface_Release( surface );
    return texture;
}

/* reads 8 bytes of the texture's pixel at (x, y) */
static void read_pixel( ID3D11Device *device, ID3D11Texture2D *texture, UINT x, UINT y, BYTE out[8] )
{
    D3D11_TEXTURE2D_DESC desc;
    ID3D11DeviceContext *context;
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11Texture2D *staging;
    UINT bpp;
    HRESULT hr;

    memset( out, 0xcc, 8 );
    ID3D11Texture2D_GetDesc( texture, &desc );
    bpp = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    hr = ID3D11Device_CreateTexture2D( device, &desc, NULL, &staging );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    ID3D11Device_GetImmediateContext( device, &context );
    ID3D11DeviceContext_CopyResource( context, (ID3D11Resource *)staging, (ID3D11Resource *)texture );
    hr = ID3D11DeviceContext_Map( context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        memcpy( out, (BYTE *)map.pData + y * map.RowPitch + x * bpp, bpp );
        ID3D11DeviceContext_Unmap( context, (ID3D11Resource *)staging, 0 );
    }
    ID3D11DeviceContext_Release( context );
    ID3D11Texture2D_Release( staging );
}

/* channels within 1 (8-bit) or 2 units in the last place (halves) */
static BOOL pixel_close( const BYTE *got, const BYTE *expected, UINT size )
{
    UINT i;

    for (i = 0; i < size; i += size / 4)
    {
        int a = size == 8 ? *(const UINT16 *)(got + i) : got[i];
        int b = size == 8 ? *(const UINT16 *)(expected + i) : expected[i];
        if (abs( a - b ) > (size == 8 ? 2 : 1)) return FALSE;
    }
    return TRUE;
}

static void test_frames( IGraphicsCaptureItemInterop *interop, IDirect3DDevice *device )
{
    static const struct
    {
        DirectXPixelFormat format;
        BYTE expected[8];
        UINT size;
    }
    tests[] =
    {
        {DirectXPixelFormat_B8G8R8A8UIntNormalized, {0xc0, 0x80, 0x20, 0xff}, 4},
        {DirectXPixelFormat_R8G8B8A8UIntNormalized, {0x20, 0x80, 0xc0, 0xff}, 4},
        /* linear: the sRGB values 0x20, 0x80, 0xc0 decoded, and 1.0, as halves */
        {DirectXPixelFormat_R16G16B16A16Float, {0x65, 0x23, 0xe8, 0x32, 0x37, 0x38, 0x00, 0x3c}, 8},
    };
    WNDCLASSW class = {.lpfnWndProc = solid_wndproc, .lpszClassName = L"capture_test_solid"};
    struct arrived_handler arrived = {{&arrived_vtbl}};
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess *access;
    Direct3DSurfaceDescription description;
    IDirect3D11CaptureFramePoolStatics2 *statics2;
    IDirect3D11CaptureFramePoolStatics *statics;
    IDirect3D11CaptureFramePool *pool;
    IGraphicsCaptureSession *session;
    IDirect3D11CaptureFrame *frame;
    IGraphicsCaptureItem *item;
    IDirect3DSurface *surface, *surface2;
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D *texture;
    ID3D11Device *d3d11, *owner;
    EventRegistrationToken token;
    LARGE_INTEGER counter, frequency;
    SizeInt32 size, item_size;
    TimeSpan time;
    INT64 before, after;
    BYTE pixel[8];
    HWND window;
    HRESULT hr;
    UINT i;

    hr = get_factory( L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &IID_IDirect3D11CaptureFramePoolStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = get_factory( L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &IID_IDirect3D11CaptureFramePoolStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDirect3DDevice_QueryInterface( device, &IID___x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess, (void **)&access );
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_GetInterface( access, &IID_ID3D11Device, (void **)&d3d11 );
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_Release( access );

    class.hInstance = GetModuleHandleW( NULL );
    RegisterClassW( &class );
    window = CreateWindowExW( WS_EX_TOPMOST, L"capture_test_solid", L"solid", WS_POPUP | WS_VISIBLE, 50, 50, 200, 150,
                              NULL, NULL, class.hInstance, NULL );
    UpdateWindow( window );
    pump_messages( 300 );
    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, window, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItem_get_Size( item, &item_size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "format %d", tests[i].format );
        size.Width = 64;
        size.Height = 48;
        arrived.count = 0;
        arrived.event = CreateEventW( NULL, TRUE, FALSE, NULL );
        hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, tests[i].format, 2, size, &pool );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IDirect3D11CaptureFramePool_add_FrameArrived( pool,
                &arrived.ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable_iface, &token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &session );
        ok( hr == S_OK, "got hr %#lx.\n", hr );

        QueryPerformanceFrequency( &frequency );
        QueryPerformanceCounter( &counter );
        before = counter.QuadPart * 10000000.0 / frequency.QuadPart;
        hr = IGraphicsCaptureSession_StartCapture( session );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !WaitForSingleObject( arrived.event, 3000 ), "no FrameArrived.\n" );
        ok( arrived.thread != GetCurrentThreadId(), "FrameArrived on the calling thread.\n" );
        frame = wait_frame( pool );
        ok( frame != NULL, "no frame.\n" );
        QueryPerformanceCounter( &counter );
        after = counter.QuadPart * 10000000.0 / frequency.QuadPart;
        if (!frame) goto next;

        if (!i)
        {
            check_class_name( frame, L"Windows.Graphics.Capture.Direct3D11CaptureFrame" );
            check_interface( frame, &IID_IAgileObject, TRUE );
            check_interface( frame, &IID_IClosable, TRUE );
            check_interface( frame, &IID_IWeakReferenceSource, TRUE );
        }
        hr = IDirect3D11CaptureFrame_get_ContentSize( frame, &size );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( size.Width == item_size.Width && size.Height == item_size.Height, "got content %dx%d, item %dx%d.\n",
            size.Width, size.Height, item_size.Width, item_size.Height );
        hr = IDirect3D11CaptureFrame_get_SystemRelativeTime( frame, &time );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        /* Windows' time can lead the counter read after the frame by about 14 ms */
        ok( time.Duration >= before - 10000000 && time.Duration <= after + 10000000, "got time %I64d, before %I64d, after %I64d.\n",
            time.Duration, before, after );

        hr = IDirect3D11CaptureFrame_get_Surface( frame, &surface );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IDirect3D11CaptureFrame_get_Surface( frame, &surface2 );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( surface == surface2, "got different surfaces.\n" );
        IDirect3DSurface_Release( surface2 );
        hr = IDirect3DSurface_get_Description( surface, &description );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( description.Format == tests[i].format, "got format %d.\n", description.Format );
        ok( description.Width == 64 && description.Height == 48, "got %dx%d.\n", description.Width, description.Height );

        texture = frame_texture( frame );
        ID3D11Texture2D_GetDesc( texture, &desc );
        ok( desc.MipLevels == 1 && desc.ArraySize == 1 && desc.SampleDesc.Count == 1, "got mips %u array %u samples %u.\n",
            desc.MipLevels, desc.ArraySize, desc.SampleDesc.Count );
        ok( desc.Usage == D3D11_USAGE_DEFAULT, "got usage %d.\n", desc.Usage );
        ok( desc.BindFlags == (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET), "got bind %#x.\n", desc.BindFlags );
        ok( !desc.CPUAccessFlags, "got cpu %#x.\n", desc.CPUAccessFlags );
        ID3D11Texture2D_GetDevice( texture, &owner );
        ok( owner == d3d11, "got device %p, expected %p.\n", owner, d3d11 );
        ID3D11Device_Release( owner );
        read_pixel( d3d11, texture, 20, 20, pixel );
        ok( pixel_close( pixel, tests[i].expected, tests[i].size ), "got %02x %02x %02x %02x %02x %02x %02x %02x.\n",
            pixel[0], pixel[1], pixel[2], pixel[3], pixel[4], pixel[5], pixel[6], pixel[7] );
        ID3D11Texture2D_Release( texture );

        close_object( frame );
        hr = IDirect3D11CaptureFrame_get_ContentSize( frame, &size );
        ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
        surface2 = (void *)0xdeadbeef;
        hr = IDirect3D11CaptureFrame_get_Surface( frame, &surface2 );
        ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
        hr = IDirect3DSurface_get_Description( surface, &description );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IDirect3DSurface_Release( surface );
        IDirect3D11CaptureFrame_Release( frame );

    next:
        hr = IDirect3D11CaptureFramePool_remove_FrameArrived( pool, token );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        close_object( session );
        IGraphicsCaptureSession_Release( session );
        close_object( pool );
        IDirect3D11CaptureFramePool_Release( pool );
        CloseHandle( arrived.event );
        arrived.event = NULL;
        winetest_pop_context();
    }

    /* a pool from Create on a thread without a dispatcher queue raises FrameArrived through the thread's messages */
    pump_messages( 200 );
    arrived.count = 0;
    arrived.thread = 0;
    hr = IDirect3D11CaptureFramePoolStatics_Create( statics, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 2,
                                                     (SizeInt32){64, 48}, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_add_FrameArrived( pool,
            &arrived.ITypedEventHandler_Direct3D11CaptureFramePool_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    frame = NULL;
    for (i = 0; i < 150 && !frame; i++)
    {
        Sleep( 20 );
        hr = IDirect3D11CaptureFramePool_TryGetNextFrame( pool, &frame );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    ok( frame != NULL, "no frame.\n" );
    ok( !arrived.count, "got %ld FrameArrived before pumping messages.\n", arrived.count );
    pump_messages( 300 );
    ok( arrived.count >= 1, "got %ld FrameArrived.\n", arrived.count );
    ok( arrived.thread == GetCurrentThreadId(), "FrameArrived on another thread.\n" );
    if (frame) IDirect3D11CaptureFrame_Release( frame );
    close_object( session );
    IGraphicsCaptureSession_Release( session );
    IDirect3D11CaptureFramePool_Release( pool );
    IGraphicsCaptureItem_Release( item );
    DestroyWindow( window );

    /* a monitor */
    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, NULL, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItem_get_Size( item, &item_size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 1,
                                                                  item_size, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    frame = wait_frame( pool );
    ok( frame != NULL, "no frame.\n" );
    if (frame)
    {
        hr = IDirect3D11CaptureFrame_get_ContentSize( frame, &size );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( size.Width == item_size.Width && size.Height == item_size.Height, "got %dx%d.\n", size.Width, size.Height );
        texture = frame_texture( frame );
        read_pixel( d3d11, texture, item_size.Width / 2, item_size.Height / 2, pixel );
        ok( pixel[3] == 0xff, "got alpha %#x.\n", pixel[3] );
        ID3D11Texture2D_Release( texture );
        IDirect3D11CaptureFrame_Release( frame );
    }
    close_object( session );
    IGraphicsCaptureSession_Release( session );
    IDirect3D11CaptureFramePool_Release( pool );
    IGraphicsCaptureItem_Release( item );

    ID3D11Device_Release( d3d11 );
    IDirect3D11CaptureFramePoolStatics2_Release( statics2 );
    IDirect3D11CaptureFramePoolStatics_Release( statics );
}

/* a window whose only content is a DirectComposition visual; its frames show the composed picture */
static void test_dcomp_window( IGraphicsCaptureItemInterop *interop, IDirect3DDevice *device )
{
    static const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess *access;
    MONITORINFO monitor_info;
    HDC screen_dc;
    COLORREF color;
    int i;
    RECT bounds;
    IDirect3D11CaptureFramePoolStatics2 *statics2;
    IDirect3D11CaptureFramePool *pool;
    IGraphicsCaptureSession *session;
    IDCompositionDevice *dcomp;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    IDCompositionSurface *surface;
    IDirect3D11CaptureFrame *frame;
    IGraphicsCaptureItem *item;
    ID3D11RenderTargetView *rtv;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *texture;
    IDXGIDevice *dxgi_device;
    ID3D11Device *d3d11;
    SizeInt32 item_size;
    BYTE pixel[8];
    POINT offset;
    HWND window;
    HRESULT hr;

    if (!pDCompositionCreateDevice)
    {
        win_skip( "No DCompositionCreateDevice.\n" );
        return;
    }
    IDirect3DDevice_QueryInterface( device, &IID___x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess, (void **)&access );
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_GetInterface( access, &IID_ID3D11Device, (void **)&d3d11 );
    __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_Release( access );
    ID3D11Device_QueryInterface( d3d11, &IID_IDXGIDevice, (void **)&dxgi_device );
    hr = pDCompositionCreateDevice( dxgi_device, &IID_test_IDCompositionDevice, (void **)&dcomp );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDXGIDevice_Release( dxgi_device );
    if (FAILED(hr))
    {
        ID3D11Device_Release( d3d11 );
        return;
    }

    window = CreateWindowExW( WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"static", L"dcomp", WS_POPUP | WS_VISIBLE,
                              300, 60, 160, 120, NULL, NULL, NULL, NULL );
    hr = IDCompositionDevice_CreateTargetForHwnd( dcomp, window, TRUE, &target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDCompositionDevice_CreateVisual( dcomp, &visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDCompositionDevice_CreateSurface( dcomp, 160, 120, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDCompositionSurface_BeginDraw( surface, NULL, &IID_ID3D11Texture2D, (void **)&texture, &offset );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = ID3D11Device_CreateRenderTargetView( d3d11, (ID3D11Resource *)texture, NULL, &rtv );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ID3D11Device_GetImmediateContext( d3d11, &context );
        ID3D11DeviceContext_ClearRenderTargetView( context, rtv, green );
        ID3D11DeviceContext_Release( context );
        ID3D11RenderTargetView_Release( rtv );
        ID3D11Texture2D_Release( texture );
        hr = IDCompositionSurface_EndDraw( surface );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    IDCompositionVisual_SetContent( visual, (IUnknown *)surface );
    IDCompositionTarget_SetRoot( target, visual );
    hr = IDCompositionDevice_Commit( dcomp );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    pump_messages( 500 );

    /* the frames show what is on the screen, which is the window's content also with desktop composition on X11
     * (BNPAD-31) */
    GetWindowRect( window, &bounds );
    screen_dc = GetDC( NULL );
    for (i = 0; i < 10; ++i)
    {
        color = GetPixel( screen_dc, (bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2 );
        if (color == RGB( 0, 0xff, 0 )) break;
        pump_messages( 300 );
    }
    ReleaseDC( NULL, screen_dc );
    ok( color == RGB( 0, 0xff, 0 ), "got screen pixel %06lx.\n", color );

    hr = IGraphicsCaptureItemInterop_CreateForWindow( interop, window, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureItem_get_Size( item, &item_size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = get_factory( L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &IID_IDirect3D11CaptureFramePoolStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 1,
                                                                  item_size, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    frame = wait_frame( pool );
    ok( frame != NULL, "no frame.\n" );
    if (frame)
    {
        texture = frame_texture( frame );
        read_pixel( d3d11, texture, item_size.Width / 2, item_size.Height / 2, pixel );
        ok( pixel[0] <= 1 && pixel[1] >= 0xfe && pixel[2] <= 1, "got %02x %02x %02x %02x.\n",
            pixel[0], pixel[1], pixel[2], pixel[3] );
        ID3D11Texture2D_Release( texture );
        IDirect3D11CaptureFrame_Release( frame );
    }
    close_object( session );
    IGraphicsCaptureSession_Release( session );
    IDirect3D11CaptureFramePool_Release( pool );
    IGraphicsCaptureItem_Release( item );

    /* and so does a monitor's frame, where the window is (physical coordinates) */
    if (FAILED(DwmGetWindowAttribute( window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds) )))
        GetWindowRect( window, &bounds );
    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, MonitorFromWindow( window, MONITOR_DEFAULTTOPRIMARY ),
                                                      &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    monitor_info.cbSize = sizeof(monitor_info);
    GetMonitorInfoW( MonitorFromWindow( window, MONITOR_DEFAULTTOPRIMARY ), &monitor_info );
    hr = IGraphicsCaptureItem_get_Size( item, &item_size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 1,
                                                                  item_size, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IGraphicsCaptureSession_StartCapture( session );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    frame = wait_frame( pool );
    ok( frame != NULL, "no frame.\n" );
    if (frame)
    {
        texture = frame_texture( frame );
        read_pixel( d3d11, texture, (bounds.left + bounds.right) / 2 - monitor_info.rcMonitor.left,
                    (bounds.top + bounds.bottom) / 2 - monitor_info.rcMonitor.top, pixel );
        ok( pixel[0] <= 1 && pixel[1] >= 0xfe && pixel[2] <= 1, "got %02x %02x %02x %02x.\n",
            pixel[0], pixel[1], pixel[2], pixel[3] );
        ID3D11Texture2D_Release( texture );
        IDirect3D11CaptureFrame_Release( frame );
    }
    close_object( session );
    IGraphicsCaptureSession_Release( session );
    IDirect3D11CaptureFramePool_Release( pool );
    IGraphicsCaptureItem_Release( item );
    IDirect3D11CaptureFramePoolStatics2_Release( statics2 );

    IDCompositionSurface_Release( surface );
    IDCompositionVisual_Release( visual );
    IDCompositionTarget_Release( target );
    IDCompositionDevice_Release( dcomp );
    DestroyWindow( window );
    ID3D11Device_Release( d3d11 );
}

/* interactive only: the CPU a monitor-sized session takes while nothing on the screen changes */
static void test_idle_cpu( IGraphicsCaptureItemInterop *interop, IDirect3DDevice *device )
{
    IDirect3D11CaptureFramePoolStatics2 *statics2;
    FILETIME create, exit_time, kernel[2], user[2];
    IDirect3D11CaptureFramePool *pool;
    IGraphicsCaptureSession *session;
    IDirect3D11CaptureFrame *frame;
    IGraphicsCaptureItem *item;
    SizeInt32 item_size;
    ULONGLONG cpu;
    DWORD start, frames = 0;
    HRESULT hr;

    hr = IGraphicsCaptureItemInterop_CreateForMonitor( interop, NULL, &IID_IGraphicsCaptureItem, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IGraphicsCaptureItem_get_Size( item, &item_size );
    get_factory( L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", &IID_IDirect3D11CaptureFramePoolStatics2, (void **)&statics2 );
    hr = IDirect3D11CaptureFramePoolStatics2_CreateFreeThreaded( statics2, device, DirectXPixelFormat_B8G8R8A8UIntNormalized, 2,
                                                                  item_size, &pool );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDirect3D11CaptureFramePool_CreateCaptureSession( pool, item, &session );
    IGraphicsCaptureSession_StartCapture( session );
    Sleep( 3000 ); /* past the first frame and the active period */
    while (SUCCEEDED(IDirect3D11CaptureFramePool_TryGetNextFrame( pool, &frame )) && frame) IDirect3D11CaptureFrame_Release( frame );

    GetProcessTimes( GetCurrentProcess(), &create, &exit_time, &kernel[0], &user[0] );
    start = GetTickCount();
    while (GetTickCount() - start < 10000)
    {
        Sleep( 100 );
        while (SUCCEEDED(IDirect3D11CaptureFramePool_TryGetNextFrame( pool, &frame )) && frame)
        {
            frames++;
            IDirect3D11CaptureFrame_Release( frame );
        }
    }
    GetProcessTimes( GetCurrentProcess(), &create, &exit_time, &kernel[1], &user[1] );
    cpu = (((ULONGLONG)kernel[1].dwHighDateTime << 32 | kernel[1].dwLowDateTime) -
           ((ULONGLONG)kernel[0].dwHighDateTime << 32 | kernel[0].dwLowDateTime) +
           ((ULONGLONG)user[1].dwHighDateTime << 32 | user[1].dwLowDateTime) -
           ((ULONGLONG)user[0].dwHighDateTime << 32 | user[0].dwLowDateTime)) / 10000;
    trace( "idle %dx%d monitor session: %I64u ms CPU in 10 s (%.1f%%), %lu frames.\n", item_size.Width, item_size.Height,
           cpu, cpu / 100.0, frames );

    close_object( session );
    IGraphicsCaptureSession_Release( session );
    IDirect3D11CaptureFramePool_Release( pool );
    IDirect3D11CaptureFramePoolStatics2_Release( statics2 );
    IGraphicsCaptureItem_Release( item );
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
    pDCompositionCreateDevice = (void *)GetProcAddress( LoadLibraryW( L"dcomp.dll" ), "DCompositionCreateDevice" );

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
        test_frames( interop, device );
        test_dcomp_window( interop, device );
        if (winetest_interactive) test_idle_cpu( interop, device );
        IDirect3DDevice_Release( device );
    }

    IGraphicsCaptureItemInterop_Release( interop );
    RoUninitialize();
}
