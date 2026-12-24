/*
 * Completed asynchronous operations for installservice.dll
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(installservice);

enum async_kind
{
    ASYNC_BOOL,
    ASYNC_APP_INSTALL_ITEM,
    ASYNC_APP_INSTALL_ITEM_VIEW,
};

struct async_value
{
    IAsyncOperation_AppInstallItem IAsyncOperation_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    enum async_kind kind;
    HRESULT hr;
    boolean bool_value;
    IUnknown *object;
    LONG handler_set;
    LONG closed;
    UINT32 id;
};

static inline struct async_value *impl_from_IAsyncOperation( IAsyncOperation_AppInstallItem *iface )
{
    return CONTAINING_RECORD( iface, struct async_value, IAsyncOperation_iface );
}

static const GUID *async_iid( enum async_kind kind )
{
    switch (kind)
    {
    case ASYNC_BOOL:
        return &IID_IAsyncOperation_boolean;
    case ASYNC_APP_INSTALL_ITEM_VIEW:
        return &IID_IAsyncOperation_IVectorView_AppInstallItem;
    default:
        return &IID_IAsyncOperation_AppInstallItem;
    }
}

static HRESULT WINAPI async_QueryInterface( IAsyncOperation_AppInstallItem *iface, REFIID iid, void **out )
{
    struct async_value *impl = impl_from_IAsyncOperation( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, async_iid( impl->kind ) ))
        *out = &impl->IAsyncOperation_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo ))
        *out = &impl->IAsyncInfo_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI async_AddRef( IAsyncOperation_AppInstallItem *iface )
{
    return InterlockedIncrement( &impl_from_IAsyncOperation( iface )->ref );
}

static ULONG WINAPI async_Release( IAsyncOperation_AppInstallItem *iface )
{
    struct async_value *impl = impl_from_IAsyncOperation( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->object) IUnknown_Release( impl->object );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI async_GetIids( IAsyncOperation_AppInstallItem *iface, ULONG *count, IID **iids )
{
    struct async_value *impl = impl_from_IAsyncOperation( iface );
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = *async_iid( impl->kind );
    list[1] = IID_IAsyncInfo;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI async_GetRuntimeClassName( IAsyncOperation_AppInstallItem *iface, HSTRING *name )
{
    struct async_value *impl = impl_from_IAsyncOperation( iface );
    const WCHAR *str;

    switch (impl->kind)
    {
    case ASYNC_BOOL:
        str = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
        break;
    case ASYNC_APP_INSTALL_ITEM_VIEW:
        str = L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.Store.Preview.InstallControl.AppInstallItem>>";
        break;
    default:
        str = L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.Store.Preview.InstallControl.AppInstallItem>";
        break;
    }
    return WindowsCreateString( str, wcslen( str ), name );
}

static HRESULT WINAPI async_GetTrustLevel( IAsyncOperation_AppInstallItem *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

/* The operation is already complete when created; a handler set later is invoked immediately. */
static HRESULT WINAPI async_put_Completed( IAsyncOperation_AppInstallItem *iface,
                                           IAsyncOperationCompletedHandler_AppInstallItem *handler )
{
    struct async_value *impl = impl_from_IAsyncOperation( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (!handler) return E_INVALIDARG;
    if (InterlockedExchange( &impl->handler_set, 1 )) return E_ILLEGAL_DELEGATE_ASSIGNMENT;

    IAsyncOperationCompletedHandler_AppInstallItem_AddRef( handler );
    IAsyncOperationCompletedHandler_AppInstallItem_Invoke( handler, iface, SUCCEEDED( impl->hr ) ? Completed : Error );
    IAsyncOperationCompletedHandler_AppInstallItem_Release( handler );
    return S_OK;
}

static HRESULT WINAPI async_get_Completed( IAsyncOperation_AppInstallItem *iface,
                                           IAsyncOperationCompletedHandler_AppInstallItem **handler )
{
    TRACE( "iface %p, handler %p.\n", iface, handler );
    *handler = NULL;
    return S_OK;
}

static HRESULT WINAPI async_GetResults( IAsyncOperation_AppInstallItem *iface, IAppInstallItem **results )
{
    struct async_value *impl = impl_from_IAsyncOperation( iface );

    TRACE( "iface %p, results %p.\n", iface, results );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (FAILED( impl->hr )) return impl->hr;

    if ((*results = (IAppInstallItem *)impl->object))
        IUnknown_AddRef( impl->object );
    return S_OK;
}

static const IAsyncOperation_AppInstallItemVtbl async_object_vtbl =
{
    async_QueryInterface,
    async_AddRef,
    async_Release,
    /* IInspectable methods */
    async_GetIids,
    async_GetRuntimeClassName,
    async_GetTrustLevel,
    /* IAsyncOperation methods */
    async_put_Completed,
    async_get_Completed,
    async_GetResults,
};

static HRESULT WINAPI async_bool_QueryInterface( IAsyncOperation_boolean *iface, REFIID iid, void **out )
{
    return async_QueryInterface( (IAsyncOperation_AppInstallItem *)iface, iid, out );
}

static ULONG WINAPI async_bool_AddRef( IAsyncOperation_boolean *iface )
{
    return async_AddRef( (IAsyncOperation_AppInstallItem *)iface );
}

static ULONG WINAPI async_bool_Release( IAsyncOperation_boolean *iface )
{
    return async_Release( (IAsyncOperation_AppInstallItem *)iface );
}

static HRESULT WINAPI async_bool_GetIids( IAsyncOperation_boolean *iface, ULONG *count, IID **iids )
{
    return async_GetIids( (IAsyncOperation_AppInstallItem *)iface, count, iids );
}

static HRESULT WINAPI async_bool_GetRuntimeClassName( IAsyncOperation_boolean *iface, HSTRING *name )
{
    return async_GetRuntimeClassName( (IAsyncOperation_AppInstallItem *)iface, name );
}

static HRESULT WINAPI async_bool_GetTrustLevel( IAsyncOperation_boolean *iface, TrustLevel *level )
{
    return async_GetTrustLevel( (IAsyncOperation_AppInstallItem *)iface, level );
}

static HRESULT WINAPI async_bool_put_Completed( IAsyncOperation_boolean *iface,
                                                IAsyncOperationCompletedHandler_boolean *handler )
{
    return async_put_Completed( (IAsyncOperation_AppInstallItem *)iface,
                                (IAsyncOperationCompletedHandler_AppInstallItem *)handler );
}

static HRESULT WINAPI async_bool_get_Completed( IAsyncOperation_boolean *iface,
                                                IAsyncOperationCompletedHandler_boolean **handler )
{
    return async_get_Completed( (IAsyncOperation_AppInstallItem *)iface,
                                (IAsyncOperationCompletedHandler_AppInstallItem **)handler );
}

static HRESULT WINAPI async_bool_GetResults( IAsyncOperation_boolean *iface, boolean *results )
{
    struct async_value *impl = impl_from_IAsyncOperation( (IAsyncOperation_AppInstallItem *)iface );

    TRACE( "iface %p, results %p.\n", iface, results );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (FAILED( impl->hr )) return impl->hr;

    *results = impl->bool_value;
    return S_OK;
}

static const IAsyncOperation_booleanVtbl async_bool_vtbl =
{
    async_bool_QueryInterface,
    async_bool_AddRef,
    async_bool_Release,
    /* IInspectable methods */
    async_bool_GetIids,
    async_bool_GetRuntimeClassName,
    async_bool_GetTrustLevel,
    /* IAsyncOperation<boolean> methods */
    async_bool_put_Completed,
    async_bool_get_Completed,
    async_bool_GetResults,
};

DEFINE_IINSPECTABLE( async_info, IAsyncInfo, struct async_value, IAsyncOperation_iface )

static HRESULT WINAPI async_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    *id = impl_from_IAsyncInfo( iface )->id;
    return S_OK;
}

static HRESULT WINAPI async_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct async_value *impl = impl_from_IAsyncInfo( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *status = SUCCEEDED( impl->hr ) ? Completed : Error;
    return S_OK;
}

static HRESULT WINAPI async_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct async_value *impl = impl_from_IAsyncInfo( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *error_code = impl->hr;
    return S_OK;
}

static HRESULT WINAPI async_info_Cancel( IAsyncInfo *iface )
{
    if (impl_from_IAsyncInfo( iface )->closed) return E_ILLEGAL_METHOD_CALL;
    return S_OK;
}

static HRESULT WINAPI async_info_Close( IAsyncInfo *iface )
{
    impl_from_IAsyncInfo( iface )->closed = 1;
    return S_OK;
}

static const IAsyncInfoVtbl async_info_vtbl =
{
    async_info_QueryInterface,
    async_info_AddRef,
    async_info_Release,
    /* IInspectable methods */
    async_info_GetIids,
    async_info_GetRuntimeClassName,
    async_info_GetTrustLevel,
    /* IAsyncInfo methods */
    async_info_get_Id,
    async_info_get_Status,
    async_info_get_ErrorCode,
    async_info_Cancel,
    async_info_Close,
};

static HRESULT async_create( enum async_kind kind, boolean bool_value, IUnknown *object, HRESULT hr, void **out )
{
    static LONG next_id;
    struct async_value *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncOperation_iface.lpVtbl = (kind == ASYNC_BOOL)
                                         ? (const IAsyncOperation_AppInstallItemVtbl *)&async_bool_vtbl
                                         : &async_object_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &async_info_vtbl;
    impl->ref = 1;
    impl->kind = kind;
    impl->hr = hr;
    impl->id = InterlockedIncrement( &next_id );
    if (kind == ASYNC_BOOL)
    {
        impl->bool_value = !!bool_value;
    }
    else if (object && SUCCEEDED( hr ))
    {
        impl->object = object;
        IUnknown_AddRef( object );
    }
    *out = &impl->IAsyncOperation_iface;
    return S_OK;
}

HRESULT async_bool_completed( boolean value, HRESULT hr, IAsyncOperation_boolean **out )
{
    return async_create( ASYNC_BOOL, value, NULL, hr, (void **)out );
}

HRESULT async_app_install_item_completed( IAppInstallItem *value, HRESULT hr,
                                          IAsyncOperation_AppInstallItem **out )
{
    return async_create( ASYNC_APP_INSTALL_ITEM, FALSE, (IUnknown *)value, hr, (void **)out );
}

HRESULT async_app_install_item_view_completed( IVectorView_AppInstallItem *value, HRESULT hr,
                                               IAsyncOperation_IVectorView_AppInstallItem **out )
{
    return async_create( ASYNC_APP_INSTALL_ITEM_VIEW, FALSE, (IUnknown *)value, hr, (void **)out );
}
