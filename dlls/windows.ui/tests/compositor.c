/*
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
#define COBJMACROS
#include <stdarg.h>
#include <string.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_Foundation_Numerics
#define WIDL_using_Windows_System
#include "windows.system.h"
#include "dispatcherqueue.h"
#define WIDL_using_Windows_UI
#define WIDL_using_Windows_Graphics_DirectX
#define WIDL_using_Windows_UI_Composition
#include "windows.ui.composition.h"
#define WIDL_using_Windows_UI_Composition_Desktop
#include "windows.ui.composition.interop.h"
#include "d3d11.h"
#include "d2d1_1.h"

#include "wine/test.h"

/* Private interfaces of the system compositor, with this test's own names; what is known of them was measured at the interface
 * boundary on Windows 10 19045 and Windows 11 26300. The compositor of Windows 10 serves the factory (slot 8: a DirectComposition
 * shared visual handle and an out pointer, a target), that of Windows 11 refuses it. The target's pointer is the second
 * interface, an IUnknown whose slot 4 sets the root visual. */
static const GUID IID_shared_target_factory = { 0x4ba72ec1, 0x8968, 0x4103, { 0x91, 0x11, 0x0d, 0x70, 0x57, 0x5a, 0xdd, 0x0f } };
static const GUID IID_shared_target = { 0xdba1813c, 0x60c5, 0x4a42, { 0xa4, 0xd2, 0x33, 0x80, 0xcd, 0xdc, 0xe8, 0xa1 } };

typedef HRESULT (WINAPI *create_target_fn)( IInspectable *factory, HANDLE handle, IUnknown **target );   /* slot 8 */
typedef HRESULT (WINAPI *set_root_fn)( IUnknown *target, IUnknown *visual );                             /* slot 4 */
typedef HRESULT (WINAPI *create_shared_visual_handle_fn)( HANDLE *handle );                             /* dcomp ordinal 1040 */

static void test_shared_target( IInspectable *compositor, IInspectable *compositor_other )
{
    create_shared_visual_handle_fn create_shared_visual_handle;
    ICompositionTarget *composition_target;
    IInspectable *factory, *inspectable;
    ISpriteVisual *sprite;
    ICompositor *icompositor;
    IUnknown *target, *unk;
    HANDLE handle, event;
    HMODULE dcomp;
    HSTRING name;
    HRESULT hr;

    hr = IInspectable_QueryInterface( compositor, &IID_shared_target_factory, (void **)&factory );
    ok( hr == S_OK || broken( hr == E_NOINTERFACE ) /* Windows 11 */, "got hr %#lx.\n", hr );
    if (FAILED(hr))
    {
        win_skip( "the compositor has no shared target factory.\n" );
        return;
    }

    dcomp = LoadLibraryW( L"dcomp.dll" );
    create_shared_visual_handle = (void *)GetProcAddress( dcomp, (const char *)1040 );
    ok( !!create_shared_visual_handle, "no DCompositionCreateSharedVisualHandle.\n" );
    if (!create_shared_visual_handle)
    {
        IInspectable_Release( factory );
        return;
    }

    /* Windows 10 fail-fasts for a handle that is not a shared visual handle; Wine fails the call */
    if (!strcmp( winetest_platform, "wine" ))
    {
        event = CreateEventW( NULL, FALSE, FALSE, NULL );
        target = (IUnknown *)0xdeadbeef;
        hr = ((create_target_fn)((void **)factory->lpVtbl)[8])( factory, event, &target );
        ok( hr == E_HANDLE, "got hr %#lx.\n", hr );
        ok( !target, "got target %p.\n", target );
        CloseHandle( event );
        target = (IUnknown *)0xdeadbeef;
        hr = ((create_target_fn)((void **)factory->lpVtbl)[8])( factory, (HANDLE)GetDesktopWindow(), &target );
        ok( hr == E_HANDLE, "got hr %#lx.\n", hr );
        ok( !target, "got target %p.\n", target );
    }

    handle = NULL;
    hr = create_shared_visual_handle( &handle );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!handle, "got no handle.\n" );

    target = NULL;
    hr = ((create_target_fn)((void **)factory->lpVtbl)[8])( factory, handle, &target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!target, "got no target.\n" );
    if (!target) goto done;

    /* the pointer handed out is the private interface, not the object's IInspectable */
    hr = IUnknown_QueryInterface( target, &IID_shared_target, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( unk == target, "got %p, expected %p.\n", unk, target );
    IUnknown_Release( unk );
    hr = IUnknown_QueryInterface( target, &IID_IInspectable, (void **)&inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( (IUnknown *)inspectable != target, "got the same pointer.\n" );
    hr = IInspectable_GetRuntimeClassName( inspectable, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.UI.Composition.CompositionTarget" ) ||
        broken( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.UI.Composition.VisualTarget (internal)" ) ),
        "got %s.\n", wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );
    IInspectable_Release( inspectable );
    hr = IUnknown_QueryInterface( target, &IID_ICompositionTarget, (void **)&composition_target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IUnknown_QueryInterface( target, &IID_ICompositionObject, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IUnknown_QueryInterface( target, &IID_IClosable, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );

    /* slot 4 sets the root: a sprite visual with a colour brush, then NULL */
    hr = IInspectable_QueryInterface( compositor, &IID_ICompositor, (void **)&icompositor );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositor_CreateSpriteVisual( icompositor, &sprite );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        Color color = { 0xff, 0xf9, 0xf9, 0xf9 };
        ICompositionColorBrush *color_brush;
        ICompositionBrush *brush;
        IVisual *visual = NULL;
        IVisual2 *visual2;
        Vector2 one = { 1.0f, 1.0f };

        hr = ISpriteVisual_QueryInterface( sprite, &IID_IVisual2, (void **)&visual2 );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IVisual2_put_RelativeSizeAdjustment( visual2, one );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IVisual2_Release( visual2 );

        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, (IUnknown *)sprite );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ICompositionTarget_get_Root( composition_target, &visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !!visual, "got no root.\n" );
        if (visual) IVisual_Release( visual );

        /* the brush after the root, as the Windows App SDK sets it */
        hr = ICompositor_CreateColorBrushWithColor( icompositor, color, &color_brush );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ICompositionColorBrush_QueryInterface( color_brush, &IID_ICompositionBrush, (void **)&brush );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ISpriteVisual_put_Brush( sprite, brush );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ICompositionBrush_Release( brush );
        ICompositionColorBrush_Release( color_brush );

        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        visual = (IVisual *)0xdeadbeef;
        hr = ICompositionTarget_get_Root( composition_target, &visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !visual, "got root %p.\n", visual );
        ISpriteVisual_Release( sprite );
    }

    /* a sprite visual of another compositor as the root is refused (Windows 10: E_ACCESSDENIED); then a change of the sprite */
    if (compositor_other)
    {
        ICompositor *other_compositor;
        ISpriteVisual *other_sprite;
        IVisual *other_visual, *visual;
        Vector2 size = { 10.0f, 10.0f };

        hr = IInspectable_QueryInterface( compositor_other, &IID_ICompositor, (void **)&other_compositor );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ICompositor_CreateSpriteVisual( other_compositor, &other_sprite );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, (IUnknown *)other_sprite );
        ok( hr == E_ACCESSDENIED, "got hr %#lx.\n", hr );
        visual = (IVisual *)0xdeadbeef;
        hr = ICompositionTarget_get_Root( composition_target, &visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !visual, "got root %p.\n", visual );
        hr = ICompositionTarget_put_Root( composition_target, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = ISpriteVisual_QueryInterface( other_sprite, &IID_IVisual, (void **)&other_visual );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IVisual_put_Size( other_visual, size );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IVisual_Release( other_visual );
        hr = ((set_root_fn)((void **)target->lpVtbl)[4])( target, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ISpriteVisual_Release( other_sprite );
        ICompositor_Release( other_compositor );
    }
    ICompositor_Release( icompositor );
    ICompositionTarget_Release( composition_target );
    IUnknown_Release( target );

done:
    CloseHandle( handle );
    IInspectable_Release( factory );
}

static const GUID iid_desktop_interop = { 0x29e691fa, 0x4567, 0x4dca, { 0xb3, 0x19, 0xd0, 0xf2, 0x07, 0xeb, 0x68, 0x07 } };
static const GUID iid_compositor_interop = { 0x25297d5c, 0x3ad4, 0x4c9c, { 0xb5, 0xcf, 0xe3, 0x6a, 0x38, 0x51, 0x23, 0x30 } };
static const GUID iid_surface_interop = { 0xfd04e6e3, 0xfe0c, 0x4c3c, { 0xab, 0x19, 0xa0, 0x76, 0x01, 0xa5, 0x76, 0xee } };
static const GUID iid_window_interop = { 0x35dbf59e, 0xe3f9, 0x45b0, { 0x81, 0xe7, 0xfe, 0x75, 0xf4, 0x14, 0x5d, 0xc9 } };

static const Color red = { 255, 255, 0, 0 }, blue = { 255, 0, 0, 255 }, yellow = { 255, 255, 255, 0 }, white = { 255, 255, 255, 255 };

static void pump_for( DWORD ms )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while (GetTickCount() < end)
    {
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        Sleep( 5 );
    }
}

/* a sprite visual of a colour (or none), at a place */
static ISpriteVisual *create_sprite( ICompositor *compositor, const Color *color, float x, float y, float width, float height, IVisual **visual )
{
    Vector3 offset = { x, y, 0.0f };
    Vector2 size = { width, height };
    ICompositionColorBrush *color_brush;
    ICompositionBrush *brush;
    ISpriteVisual *sprite;
    HRESULT hr;

    hr = ICompositor_CreateSpriteVisual( compositor, &sprite );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISpriteVisual_QueryInterface( sprite, &IID_IVisual, (void **)visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisual_put_Offset( *visual, offset );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisual_put_Size( *visual, size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (!color) return sprite;
    hr = ICompositor_CreateColorBrushWithColor( compositor, *color, &color_brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionColorBrush_QueryInterface( color_brush, &IID_ICompositionBrush, (void **)&brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISpriteVisual_put_Brush( sprite, brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionBrush_Release( brush );
    ICompositionColorBrush_Release( color_brush );
    return sprite;
}

#define check_count( a, b ) check_count_( __LINE__, a, b )
static void check_count_( int line, IVisualCollection *collection, int expected )
{
    INT32 count = -1;
    HRESULT hr = IVisualCollection_get_Count( collection, &count );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( count == expected, "got %d children, expected %d.\n", count, expected );
}

static void test_visual_tree( ICompositor *compositor, ICompositor *compositor_other )
{
    IVisual *root, *first, *second, *other, *visual;
    IContainerVisual *container, *parent, *first_container;
    IVisualCollection *children, *grandchildren;
    ISpriteVisual *sprite1, *sprite2, *sprite3;
    HRESULT hr;

    hr = ICompositor_CreateContainerVisual( compositor, &container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IContainerVisual_QueryInterface( container, &IID_ISpriteVisual, (void **)&sprite1 );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
    hr = IContainerVisual_QueryInterface( container, &IID_IVisual, (void **)&root );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IContainerVisual_get_Children( container, &children );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_count( children, 0 );

    sprite1 = create_sprite( compositor, NULL, 0, 0, 10, 10, &first );
    sprite2 = create_sprite( compositor, NULL, 0, 0, 10, 10, &second );
    sprite3 = create_sprite( compositor_other, NULL, 0, 0, 10, 10, &other );
    parent = (void *)0xdeadbeef;
    hr = IVisual_get_Parent( first, &parent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !parent, "got parent %p.\n", parent );

    hr = IVisualCollection_InsertAtTop( children, first );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_count( children, 1 );
    hr = IVisual_get_Parent( first, &parent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( parent == container, "got parent %p, expected %p.\n", parent, container );
    if (parent) IContainerVisual_Release( parent );

    /* a visual has one parent and stays with its compositor; Windows lets one be its own child, Wine does not */
    hr = IVisualCollection_InsertAtTop( children, first );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtTop( children, NULL );
    ok( hr == E_INVALIDARG || hr == E_POINTER, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtTop( children, other );
    ok( hr == E_ACCESSDENIED || hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = ISpriteVisual_QueryInterface( sprite1, &IID_IContainerVisual, (void **)&first_container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IContainerVisual_get_Children( first_container, &grandchildren );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAbove( children, second, root );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    check_count( children, 1 );

    hr = IVisualCollection_InsertBelow( children, second, first );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_count( children, 2 );
    hr = IVisualCollection_Remove( children, first );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_count( children, 1 );
    hr = IVisualCollection_Remove( children, first );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IVisual_get_Parent( first, &parent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !parent, "got parent %p.\n", parent );
    hr = IVisualCollection_RemoveAll( children );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_count( children, 0 );

    /* the collection keeps its visual */
    hr = IVisualCollection_InsertAtTop( grandchildren, second );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IVisual_Release( second );
    ISpriteVisual_Release( sprite2 );
    IVisual_Release( first );
    ISpriteVisual_Release( sprite1 );
    IContainerVisual_Release( first_container );
    check_count( grandchildren, 1 );
    hr = IVisualCollection_RemoveAll( grandchildren );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IVisualCollection_Release( grandchildren );

    visual = NULL;
    hr = IVisualCollection_QueryInterface( children, &IID_IVisual, (void **)&visual );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );

    IVisual_Release( other );
    ISpriteVisual_Release( sprite3 );
    IVisualCollection_Release( children );
    IVisual_Release( root );
    IContainerVisual_Release( container );
}

/* a surface of 20x20 pixels that the program's device has filled: green, its right half white */
/* 20x20: the left half green, or for a mask transparent, the right half white */
static ICompositionSurface *create_surface( ICompositor *compositor, BOOL mask, BOOL direct2d )
{
    static const float green[] = { 0.0f, 1.0f, 0.0f, 1.0f }, transparent[4];
    static const SIZE half = { 10, 20 };
    HRESULT (WINAPI *create_device)( IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
                                     ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext ** );
    ICompositionDrawingSurfaceInterop *surface_interop;
    ICompositionDrawingSurface *drawing_surface;
    ICompositionGraphicsDevice *graphics_device;
    ICompositionSurface *surface = NULL;
    ICompositorInterop *interop;
    ID2D1Device *d2d_device = NULL;
    ID3D11DeviceContext *context;
    ID3D11RenderTargetView *view;
    ID3D11Texture2D *texture;
    DWORD pixels[10 * 20];
    Size size = { 20, 20 };
    ID3D11Device *device;
    D3D11_BOX box;
    POINT offset;
    HRESULT hr;

    create_device = (void *)GetProcAddress( LoadLibraryW( L"d3d11.dll" ), "D3D11CreateDevice" );
    hr = create_device( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context );
    if (FAILED(hr)) hr = create_device( NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return NULL;

    hr = ICompositor_QueryInterface( compositor, &iid_compositor_interop, (void **)&interop );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (direct2d)
    {
        HRESULT (WINAPI *create_d2d_device)( IDXGIDevice *, const D2D1_CREATION_PROPERTIES *, ID2D1Device ** );
        IDXGIDevice *dxgi_device;

        create_d2d_device = (void *)GetProcAddress( LoadLibraryW( L"d2d1.dll" ), "D2D1CreateDevice" );
        hr = ID3D11Device_QueryInterface( device, &IID_IDXGIDevice, (void **)&dxgi_device );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = create_d2d_device( dxgi_device, NULL, &d2d_device );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IDXGIDevice_Release( dxgi_device );
    }
    hr = ICompositorInterop_CreateGraphicsDevice( interop, d2d_device ? (IUnknown *)d2d_device : (IUnknown *)device, &graphics_device );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionGraphicsDevice_CreateDrawingSurface( graphics_device, size, (DirectXPixelFormat)DXGI_FORMAT_B8G8R8A8_UNORM,
                                                          DirectXAlphaMode_Premultiplied, &drawing_surface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    size.Width = size.Height = 0;
    hr = ICompositionDrawingSurface_get_Size( drawing_surface, &size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( size.Width == 20 && size.Height == 20, "got %fx%f.\n", size.Width, size.Height );
    hr = ICompositionDrawingSurface_QueryInterface( drawing_surface, &IID_ICompositionSurface, (void **)&surface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = ICompositionDrawingSurface_QueryInterface( drawing_surface, &iid_surface_interop, (void **)&surface_interop );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (direct2d)
    {
        static const D2D1_COLOR_F white_color = { 1.0f, 1.0f, 1.0f, 1.0f };
        ID2D1DeviceContext *d2d_context;
        ID2D1SolidColorBrush *brush;
        D2D1_RECT_F rect;

        hr = ICompositionDrawingSurfaceInterop_BeginDraw( surface_interop, NULL, &IID_ID2D1DeviceContext, (void **)&d2d_context, &offset );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ID2D1DeviceContext_Clear( d2d_context, NULL );
        hr = ID2D1DeviceContext_CreateSolidColorBrush( d2d_context, &white_color, NULL, &brush );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        rect.left = offset.x + half.cx;
        rect.right = rect.left + half.cx;
        rect.top = offset.y;
        rect.bottom = rect.top + half.cy;
        ID2D1DeviceContext_FillRectangle( d2d_context, &rect, (ID2D1Brush *)brush );
        ID2D1SolidColorBrush_Release( brush );
        ID2D1DeviceContext_Release( d2d_context );
        hr = ICompositionDrawingSurfaceInterop_EndDraw( surface_interop );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ID2D1Device_Release( d2d_device );
        hr = E_NOTIMPL;
    }
    else
    {
        hr = ICompositionDrawingSurfaceInterop_BeginDraw( surface_interop, NULL, &IID_ID3D11Texture2D, (void **)&texture, &offset );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    if (SUCCEEDED(hr))
    {
        hr = ID3D11Device_CreateRenderTargetView( device, (ID3D11Resource *)texture, NULL, &view );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ID3D11DeviceContext_ClearRenderTargetView( context, view, mask ? transparent : green );
        ID3D11RenderTargetView_Release( view );
        memset( pixels, 0xff, sizeof(pixels) );
        box.left = offset.x + half.cx;
        box.right = box.left + half.cx;
        box.top = offset.y;
        box.bottom = box.top + half.cy;
        box.front = 0;
        box.back = 1;
        ID3D11DeviceContext_UpdateSubresource( context, (ID3D11Resource *)texture, 0, &box, pixels, half.cx * sizeof(*pixels), 0 );
        ID3D11Texture2D_Release( texture );
        hr = ICompositionDrawingSurfaceInterop_EndDraw( surface_interop );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
    }
    ICompositionDrawingSurfaceInterop_Release( surface_interop );
    ICompositionDrawingSurface_Release( drawing_surface );
    ICompositionGraphicsDevice_Release( graphics_device );
    ICompositorInterop_Release( interop );
    ID3D11DeviceContext_Release( context );
    ID3D11Device_Release( device );
    return surface;
}

struct pixel { int x, y; COLORREF color; };

/* the pixels of the window on the screen, when the frame is there */
#define check_pixels( a, b, c ) check_pixels_( __LINE__, a, b, ARRAY_SIZE(b), c )
static void check_pixels_( int line, HWND hwnd, const struct pixel *pixels, unsigned int count, const char *what )
{
    COLORREF color = 0;
    unsigned int i, n;
    RECT rect;
    HDC dc;

    GetWindowRect( hwnd, &rect );
    for (n = 0; n < 60; n++)
    {
        pump_for( 50 );
        dc = GetDC( NULL );
        for (i = 0; i < count && (color = GetPixel( dc, rect.left + pixels[i].x, rect.top + pixels[i].y )) == pixels[i].color; i++) ;
        ReleaseDC( NULL, dc );
        if (i == count) return;
    }
    dc = GetDC( NULL );
    for (i = 0; i < count; i++)
    {
        color = GetPixel( dc, rect.left + pixels[i].x, rect.top + pixels[i].y );
        ok_(__FILE__, line)( color == pixels[i].color, "%s: got %06lx at %d,%d, expected %06lx.\n", what, color, pixels[i].x, pixels[i].y, pixels[i].color );
    }
    ReleaseDC( NULL, dc );
}

#define RED    RGB( 255, 0, 0 )
#define GREEN  RGB( 0, 255, 0 )
#define BLUE   RGB( 0, 0, 255 )
#define YELLOW RGB( 255, 255, 0 )
#define WHITE  RGB( 255, 255, 255 )

/* a red sprite through the picture, which is as large as it */
static ISpriteVisual *create_masked_sprite( ICompositor *compositor, float x, float y, BOOL direct2d, ICompositionColorBrush **color, IVisual **visual )
{
    ICompositionSurfaceBrush *surface_brush;
    ICompositionMaskBrush *mask_brush;
    ICompositionSurface *surface;
    ICompositionBrush *brush;
    ICompositor2 *compositor2;
    ISpriteVisual *sprite;
    HRESULT hr;

    sprite = create_sprite( compositor, NULL, x, y, 20, 20, visual );
    hr = ICompositor_QueryInterface( compositor, &IID_ICompositor2, (void **)&compositor2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositor2_CreateMaskBrush( compositor2, &mask_brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositor2_Release( compositor2 );
    hr = ICompositor_CreateColorBrushWithColor( compositor, red, color );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionColorBrush_QueryInterface( *color, &IID_ICompositionBrush, (void **)&brush );
    hr = ICompositionMaskBrush_put_Source( mask_brush, brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionBrush_Release( brush );
    hr = ICompositionMaskBrush_QueryInterface( mask_brush, &IID_ICompositionBrush, (void **)&brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISpriteVisual_put_Brush( sprite, brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionBrush_Release( brush );
    surface = create_surface( compositor, TRUE, direct2d );
    hr = ICompositor_CreateSurfaceBrushWithSurface( compositor, surface, &surface_brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (surface) ICompositionSurface_Release( surface );
    ICompositionSurfaceBrush_QueryInterface( surface_brush, &IID_ICompositionBrush, (void **)&brush );
    hr = ICompositionMaskBrush_put_Mask( mask_brush, brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionBrush_Release( brush );
    ICompositionSurfaceBrush_Release( surface_brush );
    ICompositionMaskBrush_Release( mask_brush );
    return sprite;
}

static void test_mask_brush( ICompositor *compositor )
{
    static const struct pixel first[] = { { 13, 15, BLUE }, { 27, 25, RED }, { 53, 15, BLUE }, { 67, 25, RED }, { 80, 50, BLUE } };
    static const struct pixel second[] = { { 13, 15, BLUE }, { 27, 25, YELLOW }, { 53, 15, BLUE }, { 67, 25, RED } };
    IVisual *root, *direct3d_visual, *direct2d_visual;
    ISpriteVisual *root_sprite, *direct3d, *direct2d;
    ICompositionColorBrush *color, *color2;
    IDesktopWindowTarget *window_target;
    ICompositorDesktopInterop *interop;
    IContainerVisual *container;
    IVisualCollection *children;
    ICompositionTarget *target;
    HWND hwnd;
    HRESULT hr;

    if (FAILED(ICompositor_QueryInterface( compositor, &iid_desktop_interop, (void **)&interop ))) return;
    hwnd = CreateWindowExW( WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"static", L"masks", WS_POPUP | WS_VISIBLE, 300, 60, 100, 60, NULL, NULL, NULL, NULL );
    hr = ICompositorDesktopInterop_CreateDesktopWindowTarget( interop, hwnd, TRUE, &window_target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDesktopWindowTarget_QueryInterface( window_target, &IID_ICompositionTarget, (void **)&target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    root_sprite = create_sprite( compositor, &blue, 0, 0, 100, 60, &root );
    ISpriteVisual_QueryInterface( root_sprite, &IID_IContainerVisual, (void **)&container );
    hr = IContainerVisual_get_Children( container, &children );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionTarget_put_Root( target, root );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    pump_for( 100 );
    direct3d = create_masked_sprite( compositor, 10, 10, FALSE, &color, &direct3d_visual );
    direct2d = create_masked_sprite( compositor, 50, 10, TRUE, &color2, &direct2d_visual );
    hr = IVisualCollection_InsertAtTop( children, direct3d_visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtTop( children, direct2d_visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_pixels( hwnd, first, "masks" );
    hr = ICompositionColorBrush_put_Color( color, yellow );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_pixels( hwnd, second, "another colour" );

    ICompositionTarget_put_Root( target, NULL );
    ICompositionColorBrush_Release( color ); ICompositionColorBrush_Release( color2 );
    IVisual_Release( direct3d_visual ); ISpriteVisual_Release( direct3d );
    IVisual_Release( direct2d_visual ); ISpriteVisual_Release( direct2d );
    IVisualCollection_Release( children );
    IContainerVisual_Release( container );
    IVisual_Release( root ); ISpriteVisual_Release( root_sprite );
    ICompositionTarget_Release( target );
    IDesktopWindowTarget_Release( window_target );
    ICompositorDesktopInterop_Release( interop );
    DestroyWindow( hwnd );
}

static void test_window_target( ICompositor *compositor )
{
    static const struct pixel first[] =
    {
        { 5, 5, WHITE }, { 12, 12, RED }, { 109, 69, RED }, { 111, 71, WHITE },
        { 45, 25, BLUE }, { 35, 25, RED },                      /* above the red one */
        { 142, 12, GREEN }, { 155, 45, GREEN }, { 165, 12, WHITE }, { 178, 48, WHITE },
        { 2, 115, YELLOW }, { 98, 109, YELLOW }, { 102, 115, WHITE }, { 2, 105, WHITE },  /* relative to the root */
        { 145, 65, BLUE }, { 158, 78, BLUE }, { 161, 81, WHITE },       /* twice as large */
    };
    static const struct pixel second[] =
    {
        { 12, 12, WHITE }, { 28, 40, WHITE }, { 32, 12, RED },  /* cut */
        { 45, 25, RED }, { 12 + 110, 30, WHITE },               /* the blue one is below now */
        { 145, 65, YELLOW },                                    /* another colour */
        { 2, 115, WHITE },                                      /* gone */
        { 142, 12, WHITE }, { 142, 32, GREEN }, { 148, 32, GREEN }, { 165, 32, WHITE }, { 155, 48, WHITE },   /* not stretched as much */
    };
    static const struct pixel third[] = { { 12, 12, BLUE }, { 100, 100, BLUE } };
    static const Vector2 window_size = { 200, 120 }, half_width = { 0.5f, 0.1f }, no_size = { 0, 0 };
    static const Vector3 bottom = { 0.0f, 0.9f, 0.0f }, twice = { 2.0f, 2.0f, 1.0f };
    IVisual *root, *red_visual, *blue_visual, *picture, *strip, *large, *all;
    ISpriteVisual *root_sprite, *red_sprite, *blue_sprite, *picture_sprite, *strip_sprite, *large_sprite, *all_sprite;
    IDesktopWindowTarget *window_target, *window_target2;
    IDesktopWindowTargetInterop *window_interop;
    ICompositionSurfaceBrush *surface_brush;
    ICompositorDesktopInterop *interop;
    ICompositionTarget *target;
    IContainerVisual *container;
    IVisualCollection *children;
    ICompositionSurface *surface;
    ICompositionColorBrush *color_brush;
    ICompositionClip *clip;
    ICompositionBrush *brush;
    IInsetClip *inset_clip;
    IVisual2 *visual2;
    boolean topmost;
    HWND hwnd, hwnd2;
    HSTRING name;
    HRESULT hr;

    hr = ICompositor_QueryInterface( compositor, &iid_desktop_interop, (void **)&interop );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hwnd = CreateWindowExW( WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"static", L"visuals", WS_POPUP | WS_VISIBLE, 300, 60, 200, 120, NULL, NULL, NULL, NULL );
    ok( !!hwnd, "no window.\n" );

    window_target = (void *)0xdeadbeef;
    hr = ICompositorDesktopInterop_CreateDesktopWindowTarget( interop, NULL, TRUE, &window_target );
    ok( FAILED(hr), "got hr %#lx.\n", hr );
    hr = ICompositorDesktopInterop_CreateDesktopWindowTarget( interop, hwnd, TRUE, &window_target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositorDesktopInterop_CreateDesktopWindowTarget( interop, hwnd, TRUE, &window_target2 );
    ok( hr == 0x88980800 /* DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED */, "got hr %#lx.\n", hr );
    topmost = FALSE;
    hr = IDesktopWindowTarget_get_IsTopmost( window_target, &topmost );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( topmost == TRUE, "got %d.\n", topmost );
    hr = IDesktopWindowTarget_GetRuntimeClassName( window_target, &name );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.UI.Composition.Desktop.DesktopWindowTarget" ),
        "got %s.\n", wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );
    hr = IDesktopWindowTarget_QueryInterface( window_target, &iid_window_interop, (void **)&window_interop );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hwnd2 = NULL;
    hr = IDesktopWindowTargetInterop_get_Hwnd( window_interop, &hwnd2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( hwnd2 == hwnd, "got %p.\n", hwnd2 );
    IDesktopWindowTargetInterop_Release( window_interop );
    hr = IDesktopWindowTarget_QueryInterface( window_target, &IID_ICompositionTarget, (void **)&target );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    root_sprite = create_sprite( compositor, &white, 0, 0, window_size.X, window_size.Y, &root );
    hr = ISpriteVisual_QueryInterface( root_sprite, &IID_IContainerVisual, (void **)&container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IContainerVisual_get_Children( container, &children );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    red_sprite = create_sprite( compositor, &red, 10, 10, 100, 60, &red_visual );
    blue_sprite = create_sprite( compositor, &blue, 40, 20, 50, 30, &blue_visual );
    picture_sprite = create_sprite( compositor, NULL, 140, 10, 40, 40, &picture );
    strip_sprite = create_sprite( compositor, &yellow, 0, 0, 0, 0, &strip );
    large_sprite = create_sprite( compositor, &blue, 140, 60, 10, 10, &large );
    hr = IVisual_put_Scale( large, twice );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisual_QueryInterface( strip, &IID_IVisual2, (void **)&visual2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisual2_put_RelativeSizeAdjustment( visual2, half_width );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisual2_put_RelativeOffsetAdjustment( visual2, bottom );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    surface = create_surface( compositor, FALSE, FALSE );
    hr = ICompositor_CreateSurfaceBrushWithSurface( compositor, surface, &surface_brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (surface) ICompositionSurface_Release( surface );
    hr = ICompositionSurfaceBrush_put_BitmapInterpolationMode( surface_brush, CompositionBitmapInterpolationMode_NearestNeighbor );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionSurfaceBrush_QueryInterface( surface_brush, &IID_ICompositionBrush, (void **)&brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISpriteVisual_put_Brush( picture_sprite, brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionBrush_Release( brush );

    hr = IVisualCollection_InsertAtTop( children, red_visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAbove( children, blue_visual, red_visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtTop( children, picture );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtTop( children, strip );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtTop( children, large );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionTarget_put_Root( target, root );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_pixels( hwnd, first, "first" );

    hr = ICompositor_CreateInsetClipWithInsets( compositor, 20, 0, 0, 0, &inset_clip );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInsetClip_QueryInterface( inset_clip, &IID_ICompositionClip, (void **)&clip );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisual_put_Clip( red_visual, clip );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionClip_Release( clip );
    IInsetClip_Release( inset_clip );
    hr = IVisualCollection_Remove( children, blue_visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtBottom( children, blue_visual );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisual2_put_RelativeSizeAdjustment( visual2, no_size );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionSurfaceBrush_put_Stretch( surface_brush, CompositionStretch_None );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionSurfaceBrush_put_HorizontalAlignmentRatio( surface_brush, 0.0f );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ISpriteVisual_get_Brush( large_sprite, &brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionBrush_QueryInterface( brush, &IID_ICompositionColorBrush, (void **)&color_brush );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ICompositionColorBrush_put_Color( color_brush, yellow );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ICompositionColorBrush_Release( color_brush );
    ICompositionBrush_Release( brush );
    check_pixels( hwnd, second, "second" );

    /* another root; the old one can be a child then */
    all_sprite = create_sprite( compositor, &blue, 0, 0, window_size.X, window_size.Y, &all );
    hr = ICompositionTarget_put_Root( target, all );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_pixels( hwnd, third, "third" );
    IContainerVisual_Release( container );
    IVisualCollection_RemoveAll( children );
    IVisualCollection_Release( children );
    hr = ISpriteVisual_QueryInterface( all_sprite, &IID_IContainerVisual, (void **)&container );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IContainerVisual_get_Children( container, &children );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVisualCollection_InsertAtTop( children, root );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    {
        static const struct pixel fourth[] = { { 12, 12, WHITE }, { 100, 100, WHITE } };
        check_pixels( hwnd, fourth, "fourth" );
    }

    ICompositionTarget_put_Root( target, NULL );
    IVisualCollection_Release( children );
    IContainerVisual_Release( container );
    IVisual2_Release( visual2 );
    ICompositionSurfaceBrush_Release( surface_brush );
    IVisual_Release( all ); ISpriteVisual_Release( all_sprite );
    IVisual_Release( large ); ISpriteVisual_Release( large_sprite );
    IVisual_Release( strip ); ISpriteVisual_Release( strip_sprite );
    IVisual_Release( picture ); ISpriteVisual_Release( picture_sprite );
    IVisual_Release( blue_visual ); ISpriteVisual_Release( blue_sprite );
    IVisual_Release( red_visual ); ISpriteVisual_Release( red_sprite );
    IVisual_Release( root ); ISpriteVisual_Release( root_sprite );
    ICompositionTarget_Release( target );
    IDesktopWindowTarget_Release( window_target );
    ICompositorDesktopInterop_Release( interop );
    DestroyWindow( hwnd );
}

static void test_Compositor(void)
{
    static const WCHAR *name = L"Windows.UI.Composition.Compositor";
    /* Windows 10 refuses the activation (E_ACCESSDENIED) on a thread of the multithreaded apartment */
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_STA };
    HRESULT (WINAPI *pCreateDispatcherQueueController)( DispatcherQueueOptions, PDISPATCHERQUEUECONTROLLER * );
    IDispatcherQueueController *controller = NULL;
    IInspectable *compositor = NULL, *compositor2 = NULL;
    IUnknown *unk;
    HSTRING str;
    HRESULT hr;

    pCreateDispatcherQueueController = (void *)GetProcAddress( LoadLibraryW( L"coremessaging.dll" ),
                                                               "CreateDispatcherQueueController" );
    if (!pCreateDispatcherQueueController)
    {
        win_skip( "CreateDispatcherQueueController is not available.\n" );
        return;
    }
    /* the compositor of Windows wants a dispatcher queue on the thread */
    hr = pCreateDispatcherQueueController( options, (PDISPATCHERQUEUECONTROLLER *)&controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = WindowsCreateString( name, wcslen( name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( str, &compositor );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        WindowsDeleteString( str );
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( name ) );
        IDispatcherQueueController_Release( controller );
        return;
    }
    /* the factory answers the interfaces it has and refuses others */
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        IUnknown *unk2 = (IUnknown *)0xdeadbeef;

        hr = IUnknown_QueryInterface( unk, &IID_ICompositionTarget, (void **)&unk2 );
        ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
        ok( !unk2, "got %p.\n", unk2 );
        hr = IUnknown_QueryInterface( unk, &IID_ICompositor, (void **)&unk2 );
        ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
        IUnknown_Release( unk );
    }

    /* an activation makes a compositor of its own */
    hr = RoActivateInstance( str, &compositor2 );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( compositor2 != compositor, "got the same compositor.\n" );

    hr = IInspectable_QueryInterface( compositor, &IID_ICompositor, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IInspectable_QueryInterface( compositor, &IID_ICompositor3, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IInspectable_QueryInterface( compositor, &IID_IClosable, (void **)&unk );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
    hr = IInspectable_QueryInterface( compositor, &IID_ICompositionTarget, (void **)&unk );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );

    test_shared_target( compositor, compositor2 );
    {
        ICompositor *icompositor, *other;

        hr = IInspectable_QueryInterface( compositor, &IID_ICompositor, (void **)&icompositor );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IInspectable_QueryInterface( compositor2, &IID_ICompositor, (void **)&other );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        test_visual_tree( icompositor, other );
        test_window_target( icompositor );
        test_mask_brush( icompositor );
        ICompositor_Release( other );
        ICompositor_Release( icompositor );
    }

    if (compositor2) IInspectable_Release( compositor2 );
    IInspectable_Release( compositor );
    IDispatcherQueueController_Release( controller );
}

START_TEST(compositor)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_SINGLETHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_Compositor();

    RoUninitialize();
}
