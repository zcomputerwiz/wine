/*
 * Shared WinRT already-completed asynchronous action and operation helpers:
 *   - WINRT_ASYNC_ACTION : IAsyncAction
 *   - WINRT_ASYNC_VALUE  : IAsyncOperation<HSTRING | interface pointer>
 *   - WINRT_ASYNC_U32    : IAsyncOperation<32-bit enum/scalar>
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

#ifndef __WINE_WINE_WINRT_ASYNC_H
#define __WINE_WINE_WINRT_ASYNC_H

/*
 * Include after windows.foundation.h with COBJMACROS and WIDL_using_Windows_Foundation defined,
 * and after wine/debug.h with a default debug channel.
 * Define WINRT_ASYNC_ACTION, WINRT_ASYNC_VALUE, and/or WINRT_ASYNC_U32 before including to emit
 * only the helpers used by this translation unit.
 *
 * Behaviour:
 *   - The operation is already in Completed (SUCCEEDED(hr)) or Error (FAILED(hr)) when created.
 *   - GetIids returns { <main IID>, IID_IAsyncInfo }.
 *   - GetRuntimeClassName returns the class name without the terminating NUL in its length.
 *   - The rest as measured on Windows 11 26100 with finished operations of DataPackageView, StorageFile,
 *     InMemoryRandomAccessStream, Launcher and JumpList:
 *     put_Completed calls the handler at once, on the calling thread, and does not keep it. It can be
 *     called once (E_ILLEGAL_DELEGATE_ASSIGNMENT after that); NULL is accepted and counts as that call.
 *     get_Completed returns no handler.
 *     After Close, Close and Cancel still return S_OK and everything else E_ILLEGAL_METHOD_CALL;
 *     get_Id stores the id all the same.
 */

static inline HRESULT winrt_async_create_name( const WCHAR *text, HSTRING *name )
{
    if (!name) return E_POINTER;
    return WindowsCreateString( text, wcslen( text ), name );
}

static inline HRESULT winrt_async_get_iids( const GUID *main_iid, ULONG *count, IID **iids )
{
    IID *list;

    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = *main_iid;
    list[1] = IID_IAsyncInfo;
    *count = 2;
    *iids = list;
    return S_OK;
}

#if defined(WINRT_ASYNC_ACTION)

struct winrt_completed_action
{
    IAsyncAction IAsyncAction_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    HRESULT hr;
    LONG handler_set;
    LONG closed;
    UINT32 id;
};

static inline struct winrt_completed_action *winrt_completed_action_from_iface( IAsyncAction *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_completed_action, IAsyncAction_iface );
}

static inline struct winrt_completed_action *winrt_completed_action_from_info( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_completed_action, IAsyncInfo_iface );
}

static HRESULT WINAPI winrt_completed_action_QueryInterface( IAsyncAction *iface, REFIID iid, void **out )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAsyncAction ))
        *out = &impl->IAsyncAction_iface;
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

static ULONG WINAPI winrt_completed_action_AddRef( IAsyncAction *iface )
{
    return InterlockedIncrement( &winrt_completed_action_from_iface( iface )->ref );
}

static ULONG WINAPI winrt_completed_action_Release( IAsyncAction *iface )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI winrt_completed_action_GetIids( IAsyncAction *iface, ULONG *count, IID **iids )
{
    return winrt_async_get_iids( &IID_IAsyncAction, count, iids );
}

static HRESULT WINAPI winrt_completed_action_GetRuntimeClassName( IAsyncAction *iface, HSTRING *name )
{
    return winrt_async_create_name( L"Windows.Foundation.IAsyncAction", name );
}

static HRESULT WINAPI winrt_completed_action_GetTrustLevel( IAsyncAction *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_action_put_Completed( IAsyncAction *iface,
                                                            IAsyncActionCompletedHandler *handler )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_iface( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );
    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (InterlockedExchange( &impl->handler_set, 1 )) return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    if (handler)
        IAsyncActionCompletedHandler_Invoke( handler, iface, SUCCEEDED(impl->hr) ? Completed : Error );
    return S_OK;
}

static HRESULT WINAPI winrt_completed_action_get_Completed( IAsyncAction *iface,
                                                            IAsyncActionCompletedHandler **handler )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_iface( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );
    *handler = NULL;
    return impl->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}

static HRESULT WINAPI winrt_completed_action_GetResults( IAsyncAction *iface )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_iface( iface );

    TRACE( "iface %p.\n", iface );
    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    return impl->hr;
}

static const IAsyncActionVtbl winrt_completed_action_vtbl =
{
    winrt_completed_action_QueryInterface,
    winrt_completed_action_AddRef,
    winrt_completed_action_Release,
    winrt_completed_action_GetIids,
    winrt_completed_action_GetRuntimeClassName,
    winrt_completed_action_GetTrustLevel,
    winrt_completed_action_put_Completed,
    winrt_completed_action_get_Completed,
    winrt_completed_action_GetResults,
};

static HRESULT WINAPI winrt_completed_action_info_QueryInterface( IAsyncInfo *iface, REFIID iid, void **out )
{
    return winrt_completed_action_QueryInterface( &winrt_completed_action_from_info( iface )->IAsyncAction_iface,
                                                    iid, out );
}

static ULONG WINAPI winrt_completed_action_info_AddRef( IAsyncInfo *iface )
{
    return winrt_completed_action_AddRef( &winrt_completed_action_from_info( iface )->IAsyncAction_iface );
}

static ULONG WINAPI winrt_completed_action_info_Release( IAsyncInfo *iface )
{
    return winrt_completed_action_Release( &winrt_completed_action_from_info( iface )->IAsyncAction_iface );
}

static HRESULT WINAPI winrt_completed_action_info_GetIids( IAsyncInfo *iface, ULONG *count, IID **iids )
{
    return winrt_completed_action_GetIids( &winrt_completed_action_from_info( iface )->IAsyncAction_iface, count, iids );
}

static HRESULT WINAPI winrt_completed_action_info_GetRuntimeClassName( IAsyncInfo *iface, HSTRING *name )
{
    return winrt_completed_action_GetRuntimeClassName( &winrt_completed_action_from_info( iface )->IAsyncAction_iface,
                                                       name );
}

static HRESULT WINAPI winrt_completed_action_info_GetTrustLevel( IAsyncInfo *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_action_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_info( iface );

    *id = impl->id;
    return impl->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}

static HRESULT WINAPI winrt_completed_action_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_info( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *status = SUCCEEDED(impl->hr) ? Completed : Error;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_action_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct winrt_completed_action *impl = winrt_completed_action_from_info( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *error_code = impl->hr;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_action_info_Cancel( IAsyncInfo *iface )
{
    return S_OK;
}

static HRESULT WINAPI winrt_completed_action_info_Close( IAsyncInfo *iface )
{
    winrt_completed_action_from_info( iface )->closed = 1;
    return S_OK;
}

static const IAsyncInfoVtbl winrt_completed_action_info_vtbl =
{
    winrt_completed_action_info_QueryInterface,
    winrt_completed_action_info_AddRef,
    winrt_completed_action_info_Release,
    winrt_completed_action_info_GetIids,
    winrt_completed_action_info_GetRuntimeClassName,
    winrt_completed_action_info_GetTrustLevel,
    winrt_completed_action_info_get_Id,
    winrt_completed_action_info_get_Status,
    winrt_completed_action_info_get_ErrorCode,
    winrt_completed_action_info_Cancel,
    winrt_completed_action_info_Close,
};

static inline HRESULT winrt_completed_action_create( HRESULT hr, IAsyncAction **out )
{
    static LONG next_id;
    struct winrt_completed_action *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncAction_iface.lpVtbl = &winrt_completed_action_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &winrt_completed_action_info_vtbl;
    impl->ref = 1;
    impl->hr = hr;
    impl->id = InterlockedIncrement( &next_id );
    *out = &impl->IAsyncAction_iface;
    return S_OK;
}

#endif /* WINRT_ASYNC_ACTION */

#if defined(WINRT_ASYNC_VALUE)

struct winrt_completed_op_value
{
    IAsyncOperation_IInspectable IAsyncOperation_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    const GUID *iid;
    const WCHAR *class_name;
    BOOL is_hstring;
    HRESULT hr;
    HSTRING string;
    IUnknown *object;
    LONG handler_set;
    LONG closed;
    UINT32 id;
};

static inline struct winrt_completed_op_value *winrt_completed_op_value_from_iface(
        IAsyncOperation_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_completed_op_value, IAsyncOperation_iface );
}

static inline struct winrt_completed_op_value *winrt_completed_op_value_from_info( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_completed_op_value, IAsyncInfo_iface );
}

static HRESULT WINAPI winrt_completed_op_value_QueryInterface( IAsyncOperation_IInspectable *iface,
                                                               REFIID iid, void **out )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, impl->iid ))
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

static ULONG WINAPI winrt_completed_op_value_AddRef( IAsyncOperation_IInspectable *iface )
{
    return InterlockedIncrement( &winrt_completed_op_value_from_iface( iface )->ref );
}

static ULONG WINAPI winrt_completed_op_value_Release( IAsyncOperation_IInspectable *iface )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->string );
        if (impl->object) IUnknown_Release( impl->object );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI winrt_completed_op_value_GetIids( IAsyncOperation_IInspectable *iface, ULONG *count, IID **iids )
{
    return winrt_async_get_iids( winrt_completed_op_value_from_iface( iface )->iid, count, iids );
}

static HRESULT WINAPI winrt_completed_op_value_GetRuntimeClassName( IAsyncOperation_IInspectable *iface,
                                                                    HSTRING *name )
{
    return winrt_async_create_name( winrt_completed_op_value_from_iface( iface )->class_name, name );
}

static HRESULT WINAPI winrt_completed_op_value_GetTrustLevel( IAsyncOperation_IInspectable *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_put_Completed(
        IAsyncOperation_IInspectable *iface, IAsyncOperationCompletedHandler_IInspectable *handler )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_iface( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );
    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (InterlockedExchange( &impl->handler_set, 1 )) return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    if (handler)
        IAsyncOperationCompletedHandler_IInspectable_Invoke( handler, iface, SUCCEEDED(impl->hr) ? Completed : Error );
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_get_Completed(
        IAsyncOperation_IInspectable *iface, IAsyncOperationCompletedHandler_IInspectable **handler )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_iface( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );
    *handler = NULL;
    return impl->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_GetResults( IAsyncOperation_IInspectable *iface,
                                                           IInspectable **results )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_iface( iface );

    TRACE( "iface %p, results %p.\n", iface, results );
    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (FAILED(impl->hr)) return impl->hr;
    if (impl->is_hstring) return WindowsDuplicateString( impl->string, (HSTRING *)results );
    if ((*results = (IInspectable *)impl->object)) IUnknown_AddRef( impl->object );
    return S_OK;
}

static const IAsyncOperation_IInspectableVtbl winrt_completed_op_value_vtbl =
{
    winrt_completed_op_value_QueryInterface,
    winrt_completed_op_value_AddRef,
    winrt_completed_op_value_Release,
    winrt_completed_op_value_GetIids,
    winrt_completed_op_value_GetRuntimeClassName,
    winrt_completed_op_value_GetTrustLevel,
    winrt_completed_op_value_put_Completed,
    winrt_completed_op_value_get_Completed,
    winrt_completed_op_value_GetResults,
};

static HRESULT WINAPI winrt_completed_op_value_info_QueryInterface( IAsyncInfo *iface, REFIID iid, void **out )
{
    return winrt_completed_op_value_QueryInterface( &winrt_completed_op_value_from_info( iface )->IAsyncOperation_iface,
                                                      iid, out );
}

static ULONG WINAPI winrt_completed_op_value_info_AddRef( IAsyncInfo *iface )
{
    return winrt_completed_op_value_AddRef( &winrt_completed_op_value_from_info( iface )->IAsyncOperation_iface );
}

static ULONG WINAPI winrt_completed_op_value_info_Release( IAsyncInfo *iface )
{
    return winrt_completed_op_value_Release( &winrt_completed_op_value_from_info( iface )->IAsyncOperation_iface );
}

static HRESULT WINAPI winrt_completed_op_value_info_GetIids( IAsyncInfo *iface, ULONG *count, IID **iids )
{
    return winrt_completed_op_value_GetIids( &winrt_completed_op_value_from_info( iface )->IAsyncOperation_iface,
                                             count, iids );
}

static HRESULT WINAPI winrt_completed_op_value_info_GetRuntimeClassName( IAsyncInfo *iface, HSTRING *name )
{
    return winrt_completed_op_value_GetRuntimeClassName(
            &winrt_completed_op_value_from_info( iface )->IAsyncOperation_iface, name );
}

static HRESULT WINAPI winrt_completed_op_value_info_GetTrustLevel( IAsyncInfo *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_info( iface );

    *id = impl->id;
    return impl->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_info( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *status = SUCCEEDED(impl->hr) ? Completed : Error;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct winrt_completed_op_value *impl = winrt_completed_op_value_from_info( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *error_code = impl->hr;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_info_Cancel( IAsyncInfo *iface )
{
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_value_info_Close( IAsyncInfo *iface )
{
    winrt_completed_op_value_from_info( iface )->closed = 1;
    return S_OK;
}

static const IAsyncInfoVtbl winrt_completed_op_value_info_vtbl =
{
    winrt_completed_op_value_info_QueryInterface,
    winrt_completed_op_value_info_AddRef,
    winrt_completed_op_value_info_Release,
    winrt_completed_op_value_info_GetIids,
    winrt_completed_op_value_info_GetRuntimeClassName,
    winrt_completed_op_value_info_GetTrustLevel,
    winrt_completed_op_value_info_get_Id,
    winrt_completed_op_value_info_get_Status,
    winrt_completed_op_value_info_get_ErrorCode,
    winrt_completed_op_value_info_Cancel,
    winrt_completed_op_value_info_Close,
};

static inline HRESULT winrt_completed_op_value_create( const GUID *iid, const WCHAR *class_name, BOOL is_hstring,
                                                       HSTRING string, IUnknown *object, HRESULT hr, void **out )
{
    static LONG next_id;
    struct winrt_completed_op_value *impl;
    HRESULT result;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncOperation_iface.lpVtbl = &winrt_completed_op_value_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &winrt_completed_op_value_info_vtbl;
    impl->ref = 1;
    impl->iid = iid;
    impl->class_name = class_name;
    impl->is_hstring = is_hstring;
    impl->hr = hr;
    impl->id = InterlockedIncrement( &next_id );
    if (is_hstring)
    {
        if (SUCCEEDED(hr) && FAILED(result = WindowsDuplicateString( string, &impl->string )))
        {
            free( impl );
            return result;
        }
    }
    else if (object && SUCCEEDED(hr))
    {
        impl->object = object;
        IUnknown_AddRef( object );
    }
    *out = &impl->IAsyncOperation_iface;
    return S_OK;
}

#endif /* WINRT_ASYNC_VALUE */

#if defined(WINRT_ASYNC_U32)

struct winrt_completed_op_u32
{
    IAsyncOperation_UINT32 IAsyncOperation_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    const GUID *iid;
    const WCHAR *class_name;
    HRESULT hr;
    UINT32 value;
    LONG handler_set;
    LONG closed;
    UINT32 id;
};

static inline struct winrt_completed_op_u32 *winrt_completed_op_u32_from_iface( IAsyncOperation_UINT32 *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_completed_op_u32, IAsyncOperation_iface );
}

static inline struct winrt_completed_op_u32 *winrt_completed_op_u32_from_info( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_completed_op_u32, IAsyncInfo_iface );
}

static HRESULT WINAPI winrt_completed_op_u32_QueryInterface( IAsyncOperation_UINT32 *iface, REFIID iid, void **out )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, impl->iid ))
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

static ULONG WINAPI winrt_completed_op_u32_AddRef( IAsyncOperation_UINT32 *iface )
{
    return InterlockedIncrement( &winrt_completed_op_u32_from_iface( iface )->ref );
}

static ULONG WINAPI winrt_completed_op_u32_Release( IAsyncOperation_UINT32 *iface )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI winrt_completed_op_u32_GetIids( IAsyncOperation_UINT32 *iface, ULONG *count, IID **iids )
{
    return winrt_async_get_iids( winrt_completed_op_u32_from_iface( iface )->iid, count, iids );
}

static HRESULT WINAPI winrt_completed_op_u32_GetRuntimeClassName( IAsyncOperation_UINT32 *iface, HSTRING *name )
{
    return winrt_async_create_name( winrt_completed_op_u32_from_iface( iface )->class_name, name );
}

static HRESULT WINAPI winrt_completed_op_u32_GetTrustLevel( IAsyncOperation_UINT32 *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_put_Completed( IAsyncOperation_UINT32 *iface,
                                                            IAsyncOperationCompletedHandler_UINT32 *handler )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_iface( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );
    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (InterlockedExchange( &impl->handler_set, 1 )) return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    if (handler)
        IAsyncOperationCompletedHandler_UINT32_Invoke( handler, iface, SUCCEEDED(impl->hr) ? Completed : Error );
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_get_Completed( IAsyncOperation_UINT32 *iface,
                                                            IAsyncOperationCompletedHandler_UINT32 **handler )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_iface( iface );

    TRACE( "iface %p, handler %p.\n", iface, handler );
    *handler = NULL;
    return impl->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_GetResults( IAsyncOperation_UINT32 *iface, UINT32 *results )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_iface( iface );

    TRACE( "iface %p, results %p.\n", iface, results );
    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    if (FAILED(impl->hr)) return impl->hr;
    *results = impl->value;
    return S_OK;
}

static const IAsyncOperation_UINT32Vtbl winrt_completed_op_u32_vtbl =
{
    winrt_completed_op_u32_QueryInterface,
    winrt_completed_op_u32_AddRef,
    winrt_completed_op_u32_Release,
    winrt_completed_op_u32_GetIids,
    winrt_completed_op_u32_GetRuntimeClassName,
    winrt_completed_op_u32_GetTrustLevel,
    winrt_completed_op_u32_put_Completed,
    winrt_completed_op_u32_get_Completed,
    winrt_completed_op_u32_GetResults,
};

static HRESULT WINAPI winrt_completed_op_u32_info_QueryInterface( IAsyncInfo *iface, REFIID iid, void **out )
{
    return winrt_completed_op_u32_QueryInterface( &winrt_completed_op_u32_from_info( iface )->IAsyncOperation_iface,
                                                    iid, out );
}

static ULONG WINAPI winrt_completed_op_u32_info_AddRef( IAsyncInfo *iface )
{
    return winrt_completed_op_u32_AddRef( &winrt_completed_op_u32_from_info( iface )->IAsyncOperation_iface );
}

static ULONG WINAPI winrt_completed_op_u32_info_Release( IAsyncInfo *iface )
{
    return winrt_completed_op_u32_Release( &winrt_completed_op_u32_from_info( iface )->IAsyncOperation_iface );
}

static HRESULT WINAPI winrt_completed_op_u32_info_GetIids( IAsyncInfo *iface, ULONG *count, IID **iids )
{
    return winrt_completed_op_u32_GetIids( &winrt_completed_op_u32_from_info( iface )->IAsyncOperation_iface,
                                             count, iids );
}

static HRESULT WINAPI winrt_completed_op_u32_info_GetRuntimeClassName( IAsyncInfo *iface, HSTRING *name )
{
    return winrt_completed_op_u32_GetRuntimeClassName(
            &winrt_completed_op_u32_from_info( iface )->IAsyncOperation_iface, name );
}

static HRESULT WINAPI winrt_completed_op_u32_info_GetTrustLevel( IAsyncInfo *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_info( iface );

    *id = impl->id;
    return impl->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_info( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *status = SUCCEEDED(impl->hr) ? Completed : Error;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct winrt_completed_op_u32 *impl = winrt_completed_op_u32_from_info( iface );

    if (impl->closed) return E_ILLEGAL_METHOD_CALL;
    *error_code = impl->hr;
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_info_Cancel( IAsyncInfo *iface )
{
    return S_OK;
}

static HRESULT WINAPI winrt_completed_op_u32_info_Close( IAsyncInfo *iface )
{
    winrt_completed_op_u32_from_info( iface )->closed = 1;
    return S_OK;
}

static const IAsyncInfoVtbl winrt_completed_op_u32_info_vtbl =
{
    winrt_completed_op_u32_info_QueryInterface,
    winrt_completed_op_u32_info_AddRef,
    winrt_completed_op_u32_info_Release,
    winrt_completed_op_u32_info_GetIids,
    winrt_completed_op_u32_info_GetRuntimeClassName,
    winrt_completed_op_u32_info_GetTrustLevel,
    winrt_completed_op_u32_info_get_Id,
    winrt_completed_op_u32_info_get_Status,
    winrt_completed_op_u32_info_get_ErrorCode,
    winrt_completed_op_u32_info_Cancel,
    winrt_completed_op_u32_info_Close,
};

static inline HRESULT winrt_completed_op_u32_create( const GUID *iid, const WCHAR *class_name, UINT32 value,
                                                     HRESULT hr, void **out )
{
    static LONG next_id;
    struct winrt_completed_op_u32 *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncOperation_iface.lpVtbl = &winrt_completed_op_u32_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &winrt_completed_op_u32_info_vtbl;
    impl->ref = 1;
    impl->iid = iid;
    impl->class_name = class_name;
    impl->hr = hr;
    impl->value = value;
    impl->id = InterlockedIncrement( &next_id );
    *out = &impl->IAsyncOperation_iface;
    return S_OK;
}

#endif /* WINRT_ASYNC_U32 */

#endif /* __WINE_WINE_WINRT_ASYNC_H */
