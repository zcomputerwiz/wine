/*
 * Tests of the Direct3D 11 WinRT interop (CreateDirect3D11DeviceFromDXGIDevice, CreateDirect3D11SurfaceFromDXGISurface)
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
#include "winstring.h"
#include "d3d11.h"
#include "dxgi1_3.h"

#include "initguid.h"
#include "inspectable.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Graphics_DirectX_Direct3D11
#include "windows.foundation.h"
#include "windows.graphics.directx.direct3d11.h"
#include "windows.graphics.directx.direct3d11.interop.h"
#include "weakreference.h"

#include "wine/test.h"

typedef __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess IDxgiAccess;
#define IID_IDxgiAccess IID___x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess
#define IDxgiAccess_GetInterface __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_GetInterface
#define IDxgiAccess_Release __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess_Release

static HRESULT (WINAPI *pCreateDirect3D11DeviceFromDXGIDevice)( IDXGIDevice *, IInspectable ** );
static HRESULT (WINAPI *pCreateDirect3D11SurfaceFromDXGISurface)( IDXGISurface *, IInspectable ** );

static ULONG get_refcount( void *iface )
{
    IUnknown *unknown = iface;
    IUnknown_AddRef( unknown );
    return IUnknown_Release( unknown );
}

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
static void check_class_name_( unsigned int line, IInspectable *inspectable, const WCHAR *expected )
{
    HSTRING name = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName( inspectable, &name );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( name, NULL ), expected ), "got %s.\n",
                         wine_dbgstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
    WindowsDeleteString( name );
}

#define check_iids( a, b ) check_iids_( __LINE__, a, b )
static void check_iids_( unsigned int line, IInspectable *inspectable, const IID *first )
{
    ULONG count = 0;
    IID *iids = NULL;
    HRESULT hr;

    hr = IInspectable_GetIids( inspectable, &count, &iids );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( count == 3, "got count %lu.\n", count );
    if (count == 3)
    {
        ok_(__FILE__, line)( IsEqualGUID( &iids[0], first ), "got %s.\n", debugstr_guid( &iids[0] ) );
        ok_(__FILE__, line)( IsEqualGUID( &iids[1], &IID_IWeakReferenceSource ), "got %s.\n", debugstr_guid( &iids[1] ) );
        ok_(__FILE__, line)( IsEqualGUID( &iids[2], &IID_IClosable ), "got %s.\n", debugstr_guid( &iids[2] ) );
    }
    CoTaskMemFree( iids );
}

static ID3D11Device *create_device(void)
{
    ID3D11Device *device;

    if (SUCCEEDED(D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, NULL )))
        return device;
    if (SUCCEEDED(D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, NULL )))
        return device;
    return NULL;
}

static void test_device( ID3D11Device *device )
{
    IInspectable *inspectable, *second;
    IWeakReferenceSource *weak_source;
    IDirect3DDevice *d3d_device;
    IWeakReference *weak;
    IDXGIDevice *dxgi_device;
    IUnknown *unknown;
    IClosable *closable;
    IDxgiAccess *access;
    TrustLevel trust;
    ULONG ref, before;
    HRESULT hr;

    hr = pCreateDirect3D11DeviceFromDXGIDevice( NULL, &inspectable );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    hr = ID3D11Device_QueryInterface( device, &IID_IDXGIDevice, (void **)&dxgi_device );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    before = get_refcount( dxgi_device );
    hr = pCreateDirect3D11DeviceFromDXGIDevice( dxgi_device, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ref = get_refcount( dxgi_device );
    ok( ref == before + 1, "got refcount %lu, before %lu.\n", ref, before );
    ref = get_refcount( inspectable );
    ok( ref == 1, "got refcount %lu.\n", ref );

    /* any interface of the device is taken */
    hr = pCreateDirect3D11DeviceFromDXGIDevice( (IDXGIDevice *)device, &second );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( second != inspectable, "got the same wrapper.\n" );
    IInspectable_Release( second );

    check_class_name( inspectable, L"Windows.Graphics.DirectX.Direct3D11.IDirect3DDevice" );
    check_iids( inspectable, &IID_IDirect3DDevice );
    hr = IInspectable_GetTrustLevel( inspectable, &trust );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( trust == BaseTrust, "got trust %d.\n", trust );
    check_interface( inspectable, &IID_IUnknown, TRUE );
    check_interface( inspectable, &IID_IInspectable, TRUE );
    check_interface( inspectable, &IID_IAgileObject, TRUE );
    check_interface( inspectable, &IID_IMarshal, TRUE );
    check_interface( inspectable, &IID_IWeakReferenceSource, TRUE );
    check_interface( inspectable, &IID_IClosable, TRUE );
    check_interface( inspectable, &IID_IDxgiAccess, TRUE );
    check_interface( inspectable, &IID_IDirect3DDevice, TRUE );
    check_interface( inspectable, &IID_IDirect3DSurface, FALSE );
    check_interface( inspectable, &IID_ID3D11Device, FALSE );
    check_interface( inspectable, &IID_IDXGIDevice, FALSE );

    hr = IInspectable_QueryInterface( inspectable, &IID_IDxgiAccess, (void **)&access );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDxgiAccess_GetInterface( access, &IID_ID3D11Device, (void **)&unknown );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( unknown == (IUnknown *)device, "got %p, expected %p.\n", unknown, device );
    IUnknown_Release( unknown );
    hr = IDxgiAccess_GetInterface( access, &IID_IDXGIDevice, (void **)&unknown );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( unknown == (IUnknown *)dxgi_device, "got %p, expected %p.\n", unknown, dxgi_device );
    IUnknown_Release( unknown );
    unknown = (IUnknown *)0xdeadbeef;
    hr = IDxgiAccess_GetInterface( access, &IID_ID3D11DeviceContext, (void **)&unknown );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );
    ok( !unknown, "got %p.\n", unknown );

    hr = IInspectable_QueryInterface( inspectable, &IID_IWeakReferenceSource, (void **)&weak_source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IWeakReferenceSource_GetWeakReference( weak_source, &weak );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IWeakReferenceSource_Release( weak_source );
    hr = IWeakReference_Resolve( weak, &IID_IDirect3DDevice, (IInspectable **)&d3d_device );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( d3d_device != NULL, "got NULL.\n" );

    hr = IDirect3DDevice_Trim( d3d_device );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IInspectable_QueryInterface( inspectable, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ref = get_refcount( dxgi_device );
    ok( ref == before, "got refcount %lu, before %lu.\n", ref, before );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDirect3DDevice_Trim( d3d_device );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    unknown = (IUnknown *)0xdeadbeef;
    hr = IDxgiAccess_GetInterface( access, &IID_ID3D11Device, (void **)&unknown );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    ok( unknown == (IUnknown *)0xdeadbeef, "got %p.\n", unknown );
    IClosable_Release( closable );
    IDxgiAccess_Release( access );
    IDirect3DDevice_Release( d3d_device );

    ref = IInspectable_Release( inspectable );
    ok( !ref, "got refcount %lu.\n", ref );
    d3d_device = (IDirect3DDevice *)0xdeadbeef;
    hr = IWeakReference_Resolve( weak, &IID_IDirect3DDevice, (IInspectable **)&d3d_device );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !d3d_device, "got %p.\n", d3d_device );
    IWeakReference_Release( weak );
    IDXGIDevice_Release( dxgi_device );
}

static void test_surface( ID3D11Device *device )
{
    D3D11_TEXTURE2D_DESC desc = {64, 32, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {4, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    Direct3DSurfaceDescription description;
    IDirect3DSurface *d3d_surface;
    IDXGISurface *dxgi_surface;
    IInspectable *inspectable;
    ID3D11Texture2D *texture;
    IClosable *closable;
    IDxgiAccess *access;
    IUnknown *unknown;
    ULONG ref, before;
    HRESULT hr;

    hr = pCreateDirect3D11SurfaceFromDXGISurface( NULL, &inspectable );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    hr = ID3D11Device_CreateTexture2D( device, &desc, NULL, &texture );
    if (FAILED(hr))
    {
        desc.SampleDesc.Count = 1;
        hr = ID3D11Device_CreateTexture2D( device, &desc, NULL, &texture );
    }
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ID3D11Texture2D_QueryInterface( texture, &IID_IDXGISurface, (void **)&dxgi_surface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    before = get_refcount( texture );
    hr = pCreateDirect3D11SurfaceFromDXGISurface( dxgi_surface, &inspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ref = get_refcount( texture );
    ok( ref == before + 1, "got refcount %lu, before %lu.\n", ref, before );

    check_class_name( inspectable, L"Windows.Graphics.DirectX.Direct3D11.IDirect3DSurface" );
    check_iids( inspectable, &IID_IDirect3DSurface );
    check_interface( inspectable, &IID_IAgileObject, TRUE );
    check_interface( inspectable, &IID_IMarshal, TRUE );
    check_interface( inspectable, &IID_IWeakReferenceSource, TRUE );
    check_interface( inspectable, &IID_IClosable, TRUE );
    check_interface( inspectable, &IID_IDxgiAccess, TRUE );
    check_interface( inspectable, &IID_IDirect3DSurface, TRUE );
    check_interface( inspectable, &IID_IDirect3DDevice, FALSE );
    check_interface( inspectable, &IID_ID3D11Texture2D, FALSE );

    hr = IInspectable_QueryInterface( inspectable, &IID_IDirect3DSurface, (void **)&d3d_surface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    memset( &description, 0xcc, sizeof(description) );
    hr = IDirect3DSurface_get_Description( d3d_surface, &description );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( (DXGI_FORMAT)description.Format == DXGI_FORMAT_R8G8B8A8_UNORM, "got format %d.\n", description.Format );
    ok( description.Width == 64 && description.Height == 32, "got %dx%d.\n", description.Width, description.Height );
    ok( description.MultisampleDescription.Count == desc.SampleDesc.Count, "got %d samples.\n", description.MultisampleDescription.Count );
    ok( !description.MultisampleDescription.Quality, "got quality %d.\n", description.MultisampleDescription.Quality );

    hr = IInspectable_QueryInterface( inspectable, &IID_IDxgiAccess, (void **)&access );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDxgiAccess_GetInterface( access, &IID_ID3D11Texture2D, (void **)&unknown );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( unknown == (IUnknown *)texture, "got %p, expected %p.\n", unknown, texture );
    IUnknown_Release( unknown );
    hr = IDxgiAccess_GetInterface( access, &IID_IDXGISurface, (void **)&unknown );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( unknown == (IUnknown *)dxgi_surface, "got %p, expected %p.\n", unknown, dxgi_surface );
    IUnknown_Release( unknown );
    hr = IDxgiAccess_GetInterface( access, &IID_ID3D11Device, (void **)&unknown );
    ok( hr == E_NOINTERFACE, "got hr %#lx.\n", hr );

    hr = IInspectable_QueryInterface( inspectable, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ref = get_refcount( texture );
    ok( ref == before, "got refcount %lu, before %lu.\n", ref, before );
    hr = IDirect3DSurface_get_Description( d3d_surface, &description );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    hr = IDxgiAccess_GetInterface( access, &IID_ID3D11Texture2D, (void **)&unknown );
    ok( hr == RO_E_CLOSED, "got hr %#lx.\n", hr );
    IClosable_Release( closable );
    IDxgiAccess_Release( access );
    IDirect3DSurface_Release( d3d_surface );
    ref = IInspectable_Release( inspectable );
    ok( !ref, "got refcount %lu.\n", ref );
    IDXGISurface_Release( dxgi_surface );
    ID3D11Texture2D_Release( texture );

    /* a texture array is not one surface */
    desc.SampleDesc.Count = 1;
    desc.ArraySize = 3;
    hr = ID3D11Device_CreateTexture2D( device, &desc, NULL, &texture );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = ID3D11Texture2D_QueryInterface( texture, &IID_IDXGISurface, (void **)&dxgi_surface );
    if (SUCCEEDED(hr))
    {
        inspectable = (IInspectable *)0xdeadbeef;
        hr = pCreateDirect3D11SurfaceFromDXGISurface( dxgi_surface, &inspectable );
        ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
        ok( !inspectable, "got %p.\n", inspectable );
        IDXGISurface_Release( dxgi_surface );
    }
    ID3D11Texture2D_Release( texture );
}

START_TEST(winrt)
{
    HMODULE module = GetModuleHandleW( L"d3d11.dll" );
    ID3D11Device *device;

    pCreateDirect3D11DeviceFromDXGIDevice = (void *)GetProcAddress( module, "CreateDirect3D11DeviceFromDXGIDevice" );
    pCreateDirect3D11SurfaceFromDXGISurface = (void *)GetProcAddress( module, "CreateDirect3D11SurfaceFromDXGISurface" );
    if (!pCreateDirect3D11DeviceFromDXGIDevice || !pCreateDirect3D11SurfaceFromDXGISurface)
    {
        win_skip( "The Direct3D 11 WinRT interop exports are not available.\n" );
        return;
    }
    RoInitialize( RO_INIT_MULTITHREADED );
    if (!(device = create_device()))
    {
        skip( "No Direct3D 11 device.\n" );
        RoUninitialize();
        return;
    }
    test_device( device );
    test_surface( device );
    ID3D11Device_Release( device );
    RoUninitialize();
}
