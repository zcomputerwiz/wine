/* Direct3D 11 WinRT interop: IDirect3DDevice and IDirect3DSurface over DXGI objects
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
#include "objbase.h"
#include "d3d11.h"
#include "dxgi1_3.h"

#include "initguid.h"
#include "inspectable.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Graphics_DirectX_Direct3D11
#include "windows.foundation.h"
#include "windows.graphics.directx.direct3d11.h"
#include "windows.graphics.directx.direct3d11.interop.h"
#include "wine/weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(d3d11);

typedef __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess IDxgiAccess;
typedef __x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccessVtbl IDxgiAccessVtbl;
#define IID_IDxgiAccess IID___x_Windows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDxgiInterfaceAccess

/* One object type for both wrappers: a device wraps an IDXGIDevice, a surface an IDXGISurface. Each holds one
 * reference on the DXGI object until it is closed or released; after Close every method but Close fails with
 * RO_E_CLOSED (Windows does the same). Both are agile and free-threaded, with weak references (Windows answers
 * IAgileObject, IMarshal and IWeakReferenceSource). */
struct wrapper
{
    IDirect3DDevice IDirect3DDevice_iface;
    IDirect3DSurface IDirect3DSurface_iface;
    IClosable IClosable_iface;
    IDxgiAccess IDxgiAccess_iface;
    struct weak_reference_source weak_reference_source;
    IUnknown *marshal;
    BOOL surface;
    SRWLOCK lock;
    IUnknown *object;   /* IDXGIDevice or IDXGISurface; NULL once closed */
};

static IInspectable *wrapper_primary( struct wrapper *impl )
{
    return impl->surface ? (IInspectable *)&impl->IDirect3DSurface_iface : (IInspectable *)&impl->IDirect3DDevice_iface;
}

static HRESULT wrapper_query( struct wrapper *impl, REFIID iid, void **out )
{
    TRACE( "wrapper %p, iid %s.\n", impl, debugstr_guid( iid ) );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        (!impl->surface && IsEqualGUID( iid, &IID_IDirect3DDevice )) || (impl->surface && IsEqualGUID( iid, &IID_IDirect3DSurface )))
        *out = wrapper_primary( impl );
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IDxgiAccess ))
        *out = &impl->IDxgiAccess_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else if (IsEqualGUID( iid, &IID_IMarshal ))
        return IUnknown_QueryInterface( impl->marshal, iid, out );
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG wrapper_add_ref( struct wrapper *impl )
{
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "wrapper %p increasing refcount to %lu.\n", impl, ref );
    return ref;
}

static ULONG wrapper_release( struct wrapper *impl )
{
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "wrapper %p decreasing refcount to %lu.\n", impl, ref );
    if (!ref)
    {
        if (impl->object) IUnknown_Release( impl->object );
        IUnknown_Release( impl->marshal );
        free( impl );
    }
    return ref;
}

static HRESULT wrapper_get_iids( struct wrapper *impl, ULONG *count, IID **iids )
{
    TRACE( "wrapper %p, count %p, iids %p.\n", impl, count, iids );

    if (!(*iids = CoTaskMemAlloc( 3 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = impl->surface ? IID_IDirect3DSurface : IID_IDirect3DDevice;
    (*iids)[1] = IID_IWeakReferenceSource;
    (*iids)[2] = IID_IClosable;
    *count = 3;
    return S_OK;
}

static HRESULT wrapper_class_name( struct wrapper *impl, HSTRING *name )
{
    const WCHAR *str = impl->surface ? L"Windows.Graphics.DirectX.Direct3D11.IDirect3DSurface"
                                     : L"Windows.Graphics.DirectX.Direct3D11.IDirect3DDevice";
    TRACE( "wrapper %p, name %p.\n", impl, name );
    return WindowsCreateString( str, wcslen( str ), name );
}

/* the wrapped object with a reference, or NULL once closed */
static IUnknown *wrapper_object( struct wrapper *impl )
{
    IUnknown *object;

    AcquireSRWLockShared( &impl->lock );
    if ((object = impl->object)) IUnknown_AddRef( object );
    ReleaseSRWLockShared( &impl->lock );
    return object;
}

static inline struct wrapper *impl_from_IDirect3DDevice( IDirect3DDevice *iface )
{
    return CONTAINING_RECORD( iface, struct wrapper, IDirect3DDevice_iface );
}

static HRESULT WINAPI device_QueryInterface( IDirect3DDevice *iface, REFIID iid, void **out )
{
    return wrapper_query( impl_from_IDirect3DDevice( iface ), iid, out );
}

static ULONG WINAPI device_AddRef( IDirect3DDevice *iface )
{
    return wrapper_add_ref( impl_from_IDirect3DDevice( iface ) );
}

static ULONG WINAPI device_Release( IDirect3DDevice *iface )
{
    return wrapper_release( impl_from_IDirect3DDevice( iface ) );
}

static HRESULT WINAPI device_GetIids( IDirect3DDevice *iface, ULONG *count, IID **iids )
{
    return wrapper_get_iids( impl_from_IDirect3DDevice( iface ), count, iids );
}

static HRESULT WINAPI device_GetRuntimeClassName( IDirect3DDevice *iface, HSTRING *name )
{
    return wrapper_class_name( impl_from_IDirect3DDevice( iface ), name );
}

static HRESULT WINAPI device_GetTrustLevel( IDirect3DDevice *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI device_Trim( IDirect3DDevice *iface )
{
    struct wrapper *impl = impl_from_IDirect3DDevice( iface );
    IDXGIDevice3 *device3;
    IUnknown *object;

    TRACE( "iface %p.\n", iface );

    if (!(object = wrapper_object( impl ))) return RO_E_CLOSED;
    if (SUCCEEDED(IUnknown_QueryInterface( object, &IID_IDXGIDevice3, (void **)&device3 )))
    {
        IDXGIDevice3_Trim( device3 );
        IDXGIDevice3_Release( device3 );
    }
    IUnknown_Release( object );
    return S_OK;
}

static const struct IDirect3DDeviceVtbl device_vtbl =
{
    device_QueryInterface,
    device_AddRef,
    device_Release,
    device_GetIids,
    device_GetRuntimeClassName,
    device_GetTrustLevel,
    device_Trim,
};

static inline struct wrapper *impl_from_IDirect3DSurface( IDirect3DSurface *iface )
{
    return CONTAINING_RECORD( iface, struct wrapper, IDirect3DSurface_iface );
}

static HRESULT WINAPI surface_QueryInterface( IDirect3DSurface *iface, REFIID iid, void **out )
{
    return wrapper_query( impl_from_IDirect3DSurface( iface ), iid, out );
}

static ULONG WINAPI surface_AddRef( IDirect3DSurface *iface )
{
    return wrapper_add_ref( impl_from_IDirect3DSurface( iface ) );
}

static ULONG WINAPI surface_Release( IDirect3DSurface *iface )
{
    return wrapper_release( impl_from_IDirect3DSurface( iface ) );
}

static HRESULT WINAPI surface_GetIids( IDirect3DSurface *iface, ULONG *count, IID **iids )
{
    return wrapper_get_iids( impl_from_IDirect3DSurface( iface ), count, iids );
}

static HRESULT WINAPI surface_GetRuntimeClassName( IDirect3DSurface *iface, HSTRING *name )
{
    return wrapper_class_name( impl_from_IDirect3DSurface( iface ), name );
}

static HRESULT WINAPI surface_GetTrustLevel( IDirect3DSurface *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI surface_get_Description( IDirect3DSurface *iface, Direct3DSurfaceDescription *value )
{
    struct wrapper *impl = impl_from_IDirect3DSurface( iface );
    DXGI_SURFACE_DESC desc;
    IDXGISurface *surface;
    IUnknown *object;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!(object = wrapper_object( impl ))) return RO_E_CLOSED;
    if (SUCCEEDED(hr = IUnknown_QueryInterface( object, &IID_IDXGISurface, (void **)&surface )))
    {
        if (SUCCEEDED(hr = IDXGISurface_GetDesc( surface, &desc )))
        {
            value->Format = desc.Format;
            value->Width = desc.Width;
            value->Height = desc.Height;
            value->MultisampleDescription.Count = desc.SampleDesc.Count;
            value->MultisampleDescription.Quality = desc.SampleDesc.Quality;
        }
        IDXGISurface_Release( surface );
    }
    IUnknown_Release( object );
    return hr;
}

static const struct IDirect3DSurfaceVtbl surface_vtbl =
{
    surface_QueryInterface,
    surface_AddRef,
    surface_Release,
    surface_GetIids,
    surface_GetRuntimeClassName,
    surface_GetTrustLevel,
    surface_get_Description,
};

static inline struct wrapper *impl_from_IClosable( IClosable *iface )
{
    return CONTAINING_RECORD( iface, struct wrapper, IClosable_iface );
}

static HRESULT WINAPI closable_QueryInterface( IClosable *iface, REFIID iid, void **out )
{
    return wrapper_query( impl_from_IClosable( iface ), iid, out );
}

static ULONG WINAPI closable_AddRef( IClosable *iface )
{
    return wrapper_add_ref( impl_from_IClosable( iface ) );
}

static ULONG WINAPI closable_Release( IClosable *iface )
{
    return wrapper_release( impl_from_IClosable( iface ) );
}

static HRESULT WINAPI closable_GetIids( IClosable *iface, ULONG *count, IID **iids )
{
    return wrapper_get_iids( impl_from_IClosable( iface ), count, iids );
}

static HRESULT WINAPI closable_GetRuntimeClassName( IClosable *iface, HSTRING *name )
{
    return wrapper_class_name( impl_from_IClosable( iface ), name );
}

static HRESULT WINAPI closable_GetTrustLevel( IClosable *iface, TrustLevel *level )
{
    TRACE( "iface %p, level %p.\n", iface, level );
    *level = BaseTrust;
    return S_OK;
}

/* releases the DXGI object; closing again does nothing */
static HRESULT WINAPI closable_Close( IClosable *iface )
{
    struct wrapper *impl = impl_from_IClosable( iface );
    IUnknown *object;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    object = impl->object;
    impl->object = NULL;
    ReleaseSRWLockExclusive( &impl->lock );
    if (object) IUnknown_Release( object );
    return S_OK;
}

static const struct IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    closable_Close,
};

static inline struct wrapper *impl_from_IDxgiAccess( IDxgiAccess *iface )
{
    return CONTAINING_RECORD( iface, struct wrapper, IDxgiAccess_iface );
}

static HRESULT WINAPI access_QueryInterface( IDxgiAccess *iface, REFIID iid, void **out )
{
    return wrapper_query( impl_from_IDxgiAccess( iface ), iid, out );
}

static ULONG WINAPI access_AddRef( IDxgiAccess *iface )
{
    return wrapper_add_ref( impl_from_IDxgiAccess( iface ) );
}

static ULONG WINAPI access_Release( IDxgiAccess *iface )
{
    return wrapper_release( impl_from_IDxgiAccess( iface ) );
}

/* any interface of the wrapped object */
static HRESULT WINAPI access_GetInterface( IDxgiAccess *iface, REFIID iid, void **out )
{
    struct wrapper *impl = impl_from_IDxgiAccess( iface );
    IUnknown *object;
    HRESULT hr;

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    /* a closed wrapper leaves *out as it was */
    if (!(object = wrapper_object( impl ))) return RO_E_CLOSED;
    hr = IUnknown_QueryInterface( object, iid, out );
    IUnknown_Release( object );
    return hr;
}

static const IDxgiAccessVtbl access_vtbl =
{
    access_QueryInterface,
    access_AddRef,
    access_Release,
    access_GetInterface,
};

static HRESULT wrapper_create( IUnknown *object, BOOL surface, IInspectable **out )
{
    struct wrapper *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IDirect3DDevice_iface.lpVtbl = &device_vtbl;
    impl->IDirect3DSurface_iface.lpVtbl = &surface_vtbl;
    impl->IClosable_iface.lpVtbl = &closable_vtbl;
    impl->IDxgiAccess_iface.lpVtbl = &access_vtbl;
    impl->surface = surface;
    impl->object = object;
    InitializeSRWLock( &impl->lock );
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)wrapper_primary( impl ) )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)wrapper_primary( impl ), &impl->marshal )))
    {
        weak_reference_strong_release( &impl->weak_reference_source );
        free( impl );
        return hr;
    }
    *out = wrapper_primary( impl );
    TRACE( "created %s wrapper %p of %p.\n", surface ? "surface" : "device", impl, object );
    return S_OK;
}

/***********************************************************************
 *              CreateDirect3D11DeviceFromDXGIDevice (D3D11.@)
 */
HRESULT WINAPI CreateDirect3D11DeviceFromDXGIDevice( IDXGIDevice *dxgi_device, IInspectable **out )
{
    IDXGIDevice *device;
    HRESULT hr;

    TRACE( "dxgi_device %p, out %p.\n", dxgi_device, out );

    if (!out) return E_POINTER;
    *out = NULL;
    /* any interface of a DXGI device: Windows takes an ID3D11Device pointer as well */
    if (!dxgi_device || FAILED(IUnknown_QueryInterface( dxgi_device, &IID_IDXGIDevice, (void **)&device ))) return E_INVALIDARG;
    if (FAILED(hr = wrapper_create( (IUnknown *)device, FALSE, out ))) IDXGIDevice_Release( device );
    return hr;
}

/***********************************************************************
 *              CreateDirect3D11SurfaceFromDXGISurface (D3D11.@)
 */
HRESULT WINAPI CreateDirect3D11SurfaceFromDXGISurface( IDXGISurface *dxgi_surface, IInspectable **out )
{
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D *texture;
    IDXGISurface *surface;
    HRESULT hr;

    TRACE( "dxgi_surface %p, out %p.\n", dxgi_surface, out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!dxgi_surface || FAILED(IUnknown_QueryInterface( dxgi_surface, &IID_IDXGISurface, (void **)&surface ))) return E_INVALIDARG;
    /* a surface is one 2D image: Windows refuses texture arrays */
    if (SUCCEEDED(IDXGISurface_QueryInterface( surface, &IID_ID3D11Texture2D, (void **)&texture )))
    {
        ID3D11Texture2D_GetDesc( texture, &desc );
        ID3D11Texture2D_Release( texture );
        if (desc.ArraySize > 1)
        {
            IDXGISurface_Release( surface );
            return E_INVALIDARG;
        }
    }
    if (FAILED(hr = wrapper_create( (IUnknown *)surface, TRUE, out ))) IDXGISurface_Release( surface );
    return hr;
}
