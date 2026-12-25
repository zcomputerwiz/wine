/* WinRT Windows.Storage.FileProperties: the properties of what is in a file
 * Windows.Storage.StorageProvider: where a file is kept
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

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

/* Every file and folder here is on this computer: one object says so. Windows has others for what a program such as OneDrive
 * registers as a provider. */

static HRESULT WINAPI provider_QueryInterface( IStorageProvider *iface, REFIID iid, void **out );

static ULONG WINAPI provider_AddRef( IStorageProvider *iface )
{
    return 2;
}

static ULONG WINAPI provider_Release( IStorageProvider *iface )
{
    return 1;
}

static HRESULT WINAPI provider_GetIids( IStorageProvider *iface, ULONG *iid_count, IID **iids )
{
    if (!iid_count || !iids) return E_POINTER;
    *iid_count = 0;
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(IID) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IStorageProvider;
    (*iids)[1] = IID_IStorageProvider2;
    *iid_count = 2;
    return S_OK;
}

static HRESULT WINAPI provider_GetRuntimeClassName( IStorageProvider *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.StorageProvider";

    if (!class_name) return E_POINTER;
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI provider_GetTrustLevel( IStorageProvider *iface, TrustLevel *trust_level )
{
    if (!trust_level) return E_POINTER;
    *trust_level = PartialTrust;
    return S_OK;
}

static HRESULT WINAPI provider_get_Id( IStorageProvider *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return WindowsCreateString( L"computer", 8, value );
}

static HRESULT WINAPI provider_get_DisplayName( IStorageProvider *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return WindowsCreateString( L"This PC", 7, value );
}

static const struct IStorageProviderVtbl provider_vtbl =
{
    provider_QueryInterface,
    provider_AddRef,
    provider_Release,
    /* IInspectable methods */
    provider_GetIids,
    provider_GetRuntimeClassName,
    provider_GetTrustLevel,
    /* IStorageProvider methods */
    provider_get_Id,
    provider_get_DisplayName,
};

static IStorageProvider provider = { &provider_vtbl };

static HRESULT WINAPI provider2_QueryInterface( IStorageProvider2 *iface, REFIID iid, void **out )
{
    return provider_QueryInterface( &provider, iid, out );
}

static ULONG WINAPI provider2_AddRef( IStorageProvider2 *iface )
{
    return 2;
}

static ULONG WINAPI provider2_Release( IStorageProvider2 *iface )
{
    return 1;
}

static HRESULT WINAPI provider2_GetIids( IStorageProvider2 *iface, ULONG *iid_count, IID **iids )
{
    return provider_GetIids( &provider, iid_count, iids );
}

static HRESULT WINAPI provider2_GetRuntimeClassName( IStorageProvider2 *iface, HSTRING *class_name )
{
    return provider_GetRuntimeClassName( &provider, class_name );
}

static HRESULT WINAPI provider2_GetTrustLevel( IStorageProvider2 *iface, TrustLevel *trust_level )
{
    return provider_GetTrustLevel( &provider, trust_level );
}

/* No file here is kept in part only. The provider of the computer on Windows answers the same for each name. */
static HRESULT partial_file_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
}

static HRESULT WINAPI provider2_IsPropertySupportedForPartialFileAsync( IStorageProvider2 *iface, HSTRING name,
                                                                        IAsyncOperation_boolean **operation )
{
    TRACE( "iface %p, name %s, operation %p.\n", iface, debugstr_hstring( name ), operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    return async_operation_boolean_create( (IUnknown *)iface, NULL, partial_file_async, operation );
}

static const struct IStorageProvider2Vtbl provider2_vtbl =
{
    provider2_QueryInterface,
    provider2_AddRef,
    provider2_Release,
    /* IInspectable methods */
    provider2_GetIids,
    provider2_GetRuntimeClassName,
    provider2_GetTrustLevel,
    /* IStorageProvider2 methods */
    provider2_IsPropertySupportedForPartialFileAsync,
};

static IStorageProvider2 provider2 = { &provider2_vtbl };

static HRESULT WINAPI provider_QueryInterface( IStorageProvider *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStorageProvider ))
        *out = &provider;
    else if (IsEqualGUID( iid, &IID_IStorageProvider2 ))
        *out = &provider2;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

HRESULT storage_provider_get( IInspectable **out )
{
    *out = (IInspectable *)&provider;
    return S_OK;
}
