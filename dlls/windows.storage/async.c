/* WinRT IAsync* implementation
 *
 * Copyright 2022 Bernhard Kölbl for CodeWeavers
 * Copyright 2022 Rémi Bernon for CodeWeavers
 * Copyright 2026 Conor McCarthy for CodeWeavers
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

#define WIDL_using_Wine_Internal
#include "private.h"
#include "initguid.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

#define Closed 4
#define HANDLER_NOT_SET ((void *)~(ULONG_PTR)0)

struct async_info
{
    IAsyncInfoImpl IAsyncInfoImpl_iface;
    IAsyncInfo IAsyncInfo_iface;
    IInspectable *IInspectable_outer;
    LONG ref;

    async_operation_callback callback;
    TP_WORK *async_run_work;
    IUnknown *invoker;
    IUnknown *param;

    CRITICAL_SECTION cs;
    IAsyncOperationCompletedHandlerImpl *handler;
    PROPVARIANT result;
    AsyncStatus status;
    HRESULT hr;
};

static inline struct async_info *impl_from_IAsyncInfoImpl( IAsyncInfoImpl *iface )
{
    return CONTAINING_RECORD( iface, struct async_info, IAsyncInfoImpl_iface );
}

static HRESULT WINAPI async_impl_QueryInterface( IAsyncInfoImpl *iface, REFIID iid, void **out )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncInfoImpl ))
    {
        IInspectable_AddRef( (*out = &impl->IAsyncInfoImpl_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IAsyncInfo ))
    {
        IInspectable_AddRef( (*out = &impl->IAsyncInfo_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI async_impl_AddRef( IAsyncInfoImpl *iface )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI async_impl_Release( IAsyncInfoImpl *iface )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->handler && impl->handler != HANDLER_NOT_SET) IAsyncOperationCompletedHandlerImpl_Release( impl->handler );
        IAsyncInfo_Close( &impl->IAsyncInfo_iface );
        if (impl->param) IUnknown_Release( impl->param );
        if (impl->invoker) IUnknown_Release( impl->invoker );
        PropVariantClear( &impl->result );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI async_impl_put_Completed( IAsyncInfoImpl *iface, IAsyncOperationCompletedHandlerImpl *handler )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->handler != HANDLER_NOT_SET) hr = E_ILLEGAL_DELEGATE_ASSIGNMENT;
    else if ((impl->handler = handler))
    {
        IAsyncOperationCompletedHandlerImpl_AddRef( impl->handler );

        if (impl->status > Started)
        {
            IInspectable *operation = impl->IInspectable_outer;
            AsyncStatus status = impl->status;
            impl->handler = NULL; /* Prevent concurrent invoke. */
            LeaveCriticalSection( &impl->cs );

            IAsyncOperationCompletedHandlerImpl_Invoke( handler, operation, status );
            IAsyncOperationCompletedHandlerImpl_Release( handler );

            return S_OK;
        }
    }
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_impl_get_Completed( IAsyncInfoImpl *iface, IAsyncOperationCompletedHandlerImpl **handler )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    if (impl->handler == NULL || impl->handler == HANDLER_NOT_SET) *handler = NULL;
    else IAsyncOperationCompletedHandlerImpl_AddRef( (*handler = impl->handler) );
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_impl_get_Result( IAsyncInfoImpl *iface, PROPVARIANT *result )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );
    HRESULT hr = E_ILLEGAL_METHOD_CALL;

    TRACE( "iface %p, result %p.\n", iface, result );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Completed || impl->status == Error)
    {
        PropVariantCopy( result, &impl->result );
        hr = impl->hr;
    }
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static BOOL async_info_complete( struct async_info *impl, BOOL called_async )
{
    IInspectable *operation = impl->IInspectable_outer;
    PROPVARIANT result = {0};
    HRESULT hr;

    hr = impl->callback( impl->invoker, impl->param, &result, called_async );
    if (!called_async && hr == STATUS_PENDING) return FALSE;

    EnterCriticalSection( &impl->cs );
    if (impl->status != Closed) impl->status = FAILED(hr) ? Error : Completed;
    PropVariantCopy( &impl->result, &result );
    impl->hr = hr;

    if (impl->handler != NULL && impl->handler != HANDLER_NOT_SET)
    {
        IAsyncOperationCompletedHandlerImpl *handler = impl->handler;
        AsyncStatus status = impl->status;
        impl->handler = NULL; /* Prevent concurrent invoke. */
        LeaveCriticalSection( &impl->cs );

        IAsyncOperationCompletedHandlerImpl_Invoke( handler, operation, status );
        IAsyncOperationCompletedHandlerImpl_Release( handler );
    }
    else LeaveCriticalSection( &impl->cs );

    /* release refcount acquired in Start */
    IInspectable_Release( operation );

    PropVariantClear( &result );
    return TRUE;
}

static HRESULT WINAPI async_impl_Start( IAsyncInfoImpl *iface )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );

    TRACE( "iface %p.\n", iface );

    /* keep the async alive in the callback */
    IInspectable_AddRef( impl->IInspectable_outer );
    if (!async_info_complete( impl, FALSE )) SubmitThreadpoolWork( impl->async_run_work );

    return S_OK;
}

static const struct IAsyncInfoImplVtbl async_impl_vtbl =
{
    /* IUnknown methods */
    async_impl_QueryInterface,
    async_impl_AddRef,
    async_impl_Release,
    /* IAsyncInfoImpl */
    async_impl_put_Completed,
    async_impl_get_Completed,
    async_impl_get_Result,
    async_impl_Start,
};

DEFINE_IINSPECTABLE_OUTER( async_info, IAsyncInfo, struct async_info, IInspectable_outer )

static HRESULT WINAPI async_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, id %p.\n", iface, id );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    *id = 1;
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, status %p.\n", iface, status );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    *status = impl->status;
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p, error_code %p.\n", iface, error_code );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) *error_code = hr = E_ILLEGAL_METHOD_CALL;
    else *error_code = impl->hr;
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_Cancel( IAsyncInfo *iface )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Closed) hr = E_ILLEGAL_METHOD_CALL;
    else if (impl->status == Started) impl->status = Canceled;
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static HRESULT WINAPI async_info_Close( IAsyncInfo *iface )
{
    struct async_info *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->status == Started)
        hr = E_ILLEGAL_STATE_CHANGE;
    else if (impl->status != Closed)
    {
        CloseThreadpoolWork( impl->async_run_work );
        impl->async_run_work = NULL;
        impl->status = Closed;
    }
    LeaveCriticalSection( &impl->cs );

    return hr;
}

static const struct IAsyncInfoVtbl async_info_vtbl =
{
    /* IUnknown methods */
    async_info_QueryInterface,
    async_info_AddRef,
    async_info_Release,
    /* IInspectable methods */
    async_info_GetIids,
    async_info_GetRuntimeClassName,
    async_info_GetTrustLevel,
    /* IAsyncInfo */
    async_info_get_Id,
    async_info_get_Status,
    async_info_get_ErrorCode,
    async_info_Cancel,
    async_info_Close,
};

static void CALLBACK async_info_callback( TP_CALLBACK_INSTANCE *instance, void *iface, TP_WORK *work )
{
    struct async_info *impl = impl_from_IAsyncInfoImpl( iface );

    async_info_complete( impl, TRUE );
}

static HRESULT async_info_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback,
                                  IInspectable *outer, IAsyncInfoImpl **out )
{
    struct async_info *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(struct async_info) ))) return E_OUTOFMEMORY;
    impl->IAsyncInfoImpl_iface.lpVtbl = &async_impl_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &async_info_vtbl;
    impl->IInspectable_outer = outer;
    impl->ref = 1;

    impl->callback = callback;
    impl->handler = HANDLER_NOT_SET;
    impl->status = Started;
    if (!(impl->async_run_work = CreateThreadpoolWork( async_info_callback, &impl->IAsyncInfoImpl_iface, NULL )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( impl );
        return hr;
    }

    if ((impl->invoker = invoker)) IUnknown_AddRef( impl->invoker );
    if ((impl->param = param)) IUnknown_AddRef( impl->param );

    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)( __FILE__ ": async_info.cs" );

    *out = &impl->IAsyncInfoImpl_iface;
    return S_OK;
}

#define DEFINE_IASYNCOPERATIONWITHPROGRESS( iface_type, progress_type, completed_type, cs_type_str, impl_type,      \
        result_type, propvar_type, propvar_name, creation_fn )                                                      \
static inline struct impl_type *impl_from_##iface_type( iface_type *iface )                                         \
{                                                                                                                   \
    return CONTAINING_RECORD( iface, struct impl_type, iface_type##_iface );                                        \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_QueryInterface( iface_type *iface, REFIID iid, void **out )                       \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
                                                                                                                    \
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );                                       \
                                                                                                                    \
    if (IsEqualGUID( iid, &IID_IUnknown ) ||                                                                        \
        IsEqualGUID( iid, &IID_IInspectable ) ||                                                                    \
        IsEqualGUID( iid, &IID_IAgileObject ) ||                                                                    \
        IsEqualGUID( iid, &IID_##iface_type ))                                                                      \
    {                                                                                                               \
        IInspectable_AddRef( (*out = &impl->iface_type##_iface) );                                                  \
        return S_OK;                                                                                                \
    }                                                                                                               \
                                                                                                                    \
    return IAsyncInfoImpl_QueryInterface( impl->IAsyncInfoImpl_inner, iid, out );                                   \
}                                                                                                                   \
static ULONG WINAPI impl_type##_AddRef( iface_type *iface )                                                         \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    ULONG ref = InterlockedIncrement( &impl->ref );                                                                 \
    TRACE( "iface %p, ref %lu.\n", iface, ref );                                                                    \
    return ref;                                                                                                     \
}                                                                                                                   \
static ULONG WINAPI impl_type##_Release( iface_type *iface )                                                        \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    ULONG ref = InterlockedDecrement( &impl->ref );                                                                 \
    TRACE( "iface %p, ref %lu.\n", iface, ref );                                                                    \
                                                                                                                    \
    if (!ref)                                                                                                       \
    {                                                                                                               \
        /* guard against re-entry if inner releases an outer iface */                                               \
        InterlockedIncrement( &impl->ref );                                                                         \
        IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );                                                       \
        free( impl );                                                                                               \
    }                                                                                                               \
                                                                                                                    \
    return ref;                                                                                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )                        \
{                                                                                                                   \
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );                                     \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )                     \
{                                                                                                                   \
    return WindowsCreateString( L"Windows.Foundation.IAsyncOperationWithProgress`2<"cs_type_str">",                 \
                                ARRAY_SIZE(L"Windows.Foundation.IAsyncOperationWithProgress`2<"cs_type_str">"),     \
                                class_name );                                                                       \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )                       \
{                                                                                                                   \
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );                                                \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_put_Progress( iface_type *iface, progress_type *handler )                         \
{                                                                                                                   \
    FIXME( "iface %p, handler %p stub!\n", iface, handler );                                                        \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_get_Progress( iface_type *iface, progress_type **handler )                        \
{                                                                                                                   \
    FIXME( "iface %p, handler %p stub!\n", iface, handler );                                                        \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_put_Completed( iface_type *iface, completed_type *typed_handler )                 \
{                                                                                                                   \
    IAsyncOperationCompletedHandlerImpl *handler = (IAsyncOperationCompletedHandlerImpl *)typed_handler;            \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    TRACE( "iface %p, handler %p.\n", iface, handler );                                                             \
    return IAsyncInfoImpl_put_Completed( impl->IAsyncInfoImpl_inner, handler );                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_get_Completed( iface_type *iface, completed_type **typed_handler )                \
{                                                                                                                   \
    IAsyncOperationCompletedHandlerImpl **handler = (IAsyncOperationCompletedHandlerImpl **)typed_handler;          \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    TRACE( "iface %p, handler %p.\n", iface, handler );                                                             \
    return IAsyncInfoImpl_get_Completed( impl->IAsyncInfoImpl_inner, handler );                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetResults( iface_type *iface, result_type *results )                             \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    PROPVARIANT result = {.vt = propvar_type};                                                                      \
    HRESULT hr;                                                                                                     \
                                                                                                                    \
    TRACE( "iface %p, results %p.\n", iface, results );                                                             \
                                                                                                                    \
    hr = IAsyncInfoImpl_get_Result( impl->IAsyncInfoImpl_inner, &result );                                          \
                                                                                                                    \
    *results = (result_type)result.propvar_name;                                                                    \
    if (propvar_type == VT_UNKNOWN && result.punkVal) IUnknown_AddRef( result.punkVal );                            \
    PropVariantClear( &result );                                                                                    \
    return hr;                                                                                                      \
}                                                                                                                   \
static const struct iface_type##Vtbl impl_type##_vtbl =                                                             \
{                                                                                                                   \
    /* IUnknown methods */                                                                                          \
    impl_type##_QueryInterface,                                                                                     \
    impl_type##_AddRef,                                                                                             \
    impl_type##_Release,                                                                                            \
    /* IInspectable methods */                                                                                      \
    impl_type##_GetIids,                                                                                            \
    impl_type##_GetRuntimeClassName,                                                                                \
    impl_type##_GetTrustLevel,                                                                                      \
    /* IAsyncOperationWithProgress<result_type,prog_type> */                                                        \
    impl_type##_put_Progress,                                                                                       \
    impl_type##_get_Progress,                                                                                       \
    impl_type##_put_Completed,                                                                                      \
    impl_type##_get_Completed,                                                                                      \
    impl_type##_GetResults,                                                                                         \
};                                                                                                                  \
HRESULT creation_fn( IUnknown *invoker, IUnknown *param,                                                            \
        async_operation_callback callback, iface_type **out )                                                       \
{                                                                                                                   \
    struct impl_type *impl;                                                                                         \
    HRESULT hr;                                                                                                     \
                                                                                                                    \
    *out = NULL;                                                                                                    \
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;                                                 \
    impl->iface_type##_iface.lpVtbl = &impl_type##_vtbl;                                                            \
    impl->ref = 1;                                                                                                  \
                                                                                                                    \
    if (FAILED(hr = async_info_create( invoker, param, callback,                                                    \
            (IInspectable *)&impl->iface_type##_iface, &impl->IAsyncInfoImpl_inner ))                               \
            || FAILED(hr = IAsyncInfoImpl_Start( impl->IAsyncInfoImpl_inner )))                                     \
    {                                                                                                               \
        if (impl->IAsyncInfoImpl_inner) IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );                       \
        free( impl );                                                                                               \
        return hr;                                                                                                  \
    }                                                                                                               \
                                                                                                                    \
    *out = &impl->iface_type##_iface;                                                                               \
    TRACE( "created IAsyncOperationWithProgress %p.\n", *out );                                                      \
    return S_OK;                                                                                                    \
}                                                                                                                   \

/* Narrowly typed non-progress IAsyncOperation<T> wrapper over the same async_info
 * machinery. The module only ships WithProgress wrappers, so this adds the single
 * typed operation needed for StorageFolder::GetFolderFromPathAsync. */
#define DEFINE_IASYNCOPERATION( iface_type, completed_type, cs_type_str, impl_type,                                  \
        result_type, propvar_type, propvar_name, creation_fn )                                                      \
static inline struct impl_type *impl_from_##iface_type( iface_type *iface )                                         \
{                                                                                                                   \
    return CONTAINING_RECORD( iface, struct impl_type, iface_type##_iface );                                        \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_QueryInterface( iface_type *iface, REFIID iid, void **out )                       \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
                                                                                                                    \
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );                                       \
                                                                                                                    \
    if (IsEqualGUID( iid, &IID_IUnknown ) ||                                                                        \
        IsEqualGUID( iid, &IID_IInspectable ) ||                                                                    \
        IsEqualGUID( iid, &IID_IAgileObject ) ||                                                                    \
        IsEqualGUID( iid, &IID_##iface_type ))                                                                      \
    {                                                                                                               \
        IInspectable_AddRef( (*out = &impl->iface_type##_iface) );                                                  \
        return S_OK;                                                                                                \
    }                                                                                                               \
                                                                                                                    \
    return IAsyncInfoImpl_QueryInterface( impl->IAsyncInfoImpl_inner, iid, out );                                   \
}                                                                                                                   \
static ULONG WINAPI impl_type##_AddRef( iface_type *iface )                                                         \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    ULONG ref = InterlockedIncrement( &impl->ref );                                                                 \
    TRACE( "iface %p, ref %lu.\n", iface, ref );                                                                    \
    return ref;                                                                                                     \
}                                                                                                                   \
static ULONG WINAPI impl_type##_Release( iface_type *iface )                                                        \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    ULONG ref = InterlockedDecrement( &impl->ref );                                                                 \
    TRACE( "iface %p, ref %lu.\n", iface, ref );                                                                    \
                                                                                                                    \
    if (!ref)                                                                                                       \
    {                                                                                                               \
        /* guard against re-entry if inner releases an outer iface */                                               \
        InterlockedIncrement( &impl->ref );                                                                         \
        IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );                                                       \
        free( impl );                                                                                               \
    }                                                                                                               \
                                                                                                                    \
    return ref;                                                                                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetIids( iface_type *iface, ULONG *iid_count, IID **iids )                        \
{                                                                                                                   \
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );                                     \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetRuntimeClassName( iface_type *iface, HSTRING *class_name )                     \
{                                                                                                                   \
    return WindowsCreateString( L"Windows.Foundation.IAsyncOperation`1<"cs_type_str">",                             \
                                ARRAY_SIZE(L"Windows.Foundation.IAsyncOperation`1<"cs_type_str">") - 1,             \
                                class_name );                                                                       \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetTrustLevel( iface_type *iface, TrustLevel *trust_level )                       \
{                                                                                                                   \
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );                                                \
    return E_NOTIMPL;                                                                                               \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_put_Completed( iface_type *iface, completed_type *typed_handler )                 \
{                                                                                                                   \
    IAsyncOperationCompletedHandlerImpl *handler = (IAsyncOperationCompletedHandlerImpl *)typed_handler;            \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    TRACE( "iface %p, handler %p.\n", iface, handler );                                                             \
    return IAsyncInfoImpl_put_Completed( impl->IAsyncInfoImpl_inner, handler );                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_get_Completed( iface_type *iface, completed_type **typed_handler )                \
{                                                                                                                   \
    IAsyncOperationCompletedHandlerImpl **handler = (IAsyncOperationCompletedHandlerImpl **)typed_handler;          \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    TRACE( "iface %p, handler %p.\n", iface, handler );                                                             \
    return IAsyncInfoImpl_get_Completed( impl->IAsyncInfoImpl_inner, handler );                                     \
}                                                                                                                   \
static HRESULT WINAPI impl_type##_GetResults( iface_type *iface, result_type *results )                             \
{                                                                                                                   \
    struct impl_type *impl = impl_from_##iface_type( iface );                                                       \
    PROPVARIANT result = {.vt = propvar_type};                                                                      \
    HRESULT hr;                                                                                                     \
                                                                                                                    \
    TRACE( "iface %p, results %p.\n", iface, results );                                                             \
                                                                                                                    \
    if (!results) return E_POINTER;                                                                                 \
    memset( results, 0, sizeof(*results) );                                                                         \
    hr = IAsyncInfoImpl_get_Result( impl->IAsyncInfoImpl_inner, &result );                                          \
                                                                                                                    \
    if (propvar_type == VT_LPWSTR)                                                                               \
    {                                                                                                               \
        /* a string result is carried as VT_LPWSTR and handed out as an HSTRING */                                  \
        if (SUCCEEDED(hr) && result.pwszVal)                                                                        \
            hr = WindowsCreateString( result.pwszVal, wcslen( result.pwszVal ), (HSTRING *)results );               \
    }                                                                                                               \
    else                                                                                                            \
    {                                                                                                               \
        *results = (result_type)result.propvar_name;                                                                \
        if (propvar_type == VT_UNKNOWN && result.punkVal) IUnknown_AddRef( result.punkVal );                        \
    }                                                                                                               \
    PropVariantClear( &result );                                                                                    \
    return hr;                                                                                                      \
}                                                                                                                   \
static const struct iface_type##Vtbl impl_type##_vtbl =                                                             \
{                                                                                                                   \
    /* IUnknown methods */                                                                                          \
    impl_type##_QueryInterface,                                                                                     \
    impl_type##_AddRef,                                                                                             \
    impl_type##_Release,                                                                                            \
    /* IInspectable methods */                                                                                      \
    impl_type##_GetIids,                                                                                            \
    impl_type##_GetRuntimeClassName,                                                                                \
    impl_type##_GetTrustLevel,                                                                                      \
    /* IAsyncOperation<result_type> */                                                                              \
    impl_type##_put_Completed,                                                                                      \
    impl_type##_get_Completed,                                                                                      \
    impl_type##_GetResults,                                                                                         \
};                                                                                                                  \
HRESULT creation_fn( IUnknown *invoker, IUnknown *param,                                                            \
        async_operation_callback callback, iface_type **out )                                                       \
{                                                                                                                   \
    struct impl_type *impl;                                                                                         \
    HRESULT hr;                                                                                                     \
                                                                                                                    \
    *out = NULL;                                                            \
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;                                                 \
    impl->iface_type##_iface.lpVtbl = &impl_type##_vtbl;                                                            \
    impl->ref = 1;                                                                                                  \
                                                                                                                    \
    if (FAILED(hr = async_info_create( invoker, param, callback,                                                    \
            (IInspectable *)&impl->iface_type##_iface, &impl->IAsyncInfoImpl_inner ))                               \
            || FAILED(hr = IAsyncInfoImpl_Start( impl->IAsyncInfoImpl_inner )))                                     \
    {                                                                                                               \
        if (impl->IAsyncInfoImpl_inner) IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );                       \
        free( impl );                                                                                               \
        return hr;                                                                                                  \
    }                                                                                                               \
                                                                                                                    \
    *out = &impl->iface_type##_iface;                                                                               \
    TRACE( "created IAsyncOperation %p.\n", *out );                                                                 \
    return S_OK;                                                                                                    \
}                                                                                                                   \

struct async_buffer_uint32
{
    IAsyncOperationWithProgress_IBuffer_UINT32 IAsyncOperationWithProgress_IBuffer_UINT32_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATIONWITHPROGRESS( IAsyncOperationWithProgress_IBuffer_UINT32, \
        IAsyncOperationProgressHandler_IBuffer_UINT32, \
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32, \
        "IBuffer,UInt32", async_buffer_uint32, IBuffer*, VT_UNKNOWN, punkVal, async_operation_buffer_uint32_create )

struct async_uint32_uint32
{
    IAsyncOperationWithProgress_UINT32_UINT32 IAsyncOperationWithProgress_UINT32_UINT32_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATIONWITHPROGRESS( IAsyncOperationWithProgress_UINT32_UINT32, \
        IAsyncOperationProgressHandler_UINT32_UINT32, \
        IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32, \
        "UInt32,UInt32", async_uint32_uint32, UINT32, VT_UI4, ulVal, async_operation_uint32_uint32_create )

struct async_storage_folder
{
    IAsyncOperation_StorageFolder IAsyncOperation_StorageFolder_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_StorageFolder, \
        IAsyncOperationCompletedHandler_StorageFolder, \
        "Windows.Storage.StorageFolder", async_storage_folder, IStorageFolder*, VT_UNKNOWN, punkVal, async_operation_storage_folder_create )

struct async_storage_file
{
    IAsyncOperation_StorageFile IAsyncOperation_StorageFile_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_StorageFile, IAsyncOperationCompletedHandler_StorageFile,
        "Windows.Storage.StorageFile", async_storage_file, IStorageFile *, VT_UNKNOWN, punkVal,
        async_operation_storage_file_create )

struct async_storage_item
{
    IAsyncOperation_IStorageItem IAsyncOperation_IStorageItem_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IStorageItem, IAsyncOperationCompletedHandler_IStorageItem,
        "Windows.Storage.IStorageItem", async_storage_item, IStorageItem *, VT_UNKNOWN, punkVal,
        async_operation_storage_item_create )

struct async_file_view
{
    IAsyncOperation_IVectorView_StorageFile IAsyncOperation_IVectorView_StorageFile_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IVectorView_StorageFile, IAsyncOperationCompletedHandler_IVectorView_StorageFile,
        "Windows.Foundation.Collections.IVectorView`1<Windows.Storage.StorageFile>", async_file_view, IVectorView_StorageFile *, VT_UNKNOWN, punkVal,
        async_operation_file_view_create )

struct async_folder_view
{
    IAsyncOperation_IVectorView_StorageFolder IAsyncOperation_IVectorView_StorageFolder_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IVectorView_StorageFolder, IAsyncOperationCompletedHandler_IVectorView_StorageFolder,
        "Windows.Foundation.Collections.IVectorView`1<Windows.Storage.StorageFolder>", async_folder_view, IVectorView_StorageFolder *, VT_UNKNOWN, punkVal,
        async_operation_folder_view_create )

struct async_item_view
{
    IAsyncOperation_IVectorView_IStorageItem IAsyncOperation_IVectorView_IStorageItem_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IVectorView_IStorageItem, IAsyncOperationCompletedHandler_IVectorView_IStorageItem,
        "Windows.Foundation.Collections.IVectorView`1<Windows.Storage.IStorageItem>", async_item_view, IVectorView_IStorageItem *, VT_UNKNOWN, punkVal,
        async_operation_item_view_create )

struct async_basic_properties
{
    IAsyncOperation_BasicProperties IAsyncOperation_BasicProperties_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_BasicProperties, IAsyncOperationCompletedHandler_BasicProperties,
        "Windows.Storage.FileProperties.BasicProperties", async_basic_properties, IBasicProperties *, VT_UNKNOWN, punkVal,
        async_operation_basic_properties_create )

struct async_hstring
{
    IAsyncOperation_HSTRING IAsyncOperation_HSTRING_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_HSTRING, IAsyncOperationCompletedHandler_HSTRING,
        "String", async_hstring, HSTRING, VT_LPWSTR, pwszVal,
        async_operation_hstring_create )

struct async_buffer
{
    IAsyncOperation_IBuffer IAsyncOperation_IBuffer_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IBuffer, IAsyncOperationCompletedHandler_IBuffer,
        "Windows.Storage.Streams.IBuffer", async_buffer, IBuffer *, VT_UNKNOWN, punkVal,
        async_operation_buffer_create )

struct async_hstring_vector
{
    IAsyncOperation_IVector_HSTRING IAsyncOperation_IVector_HSTRING_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IVector_HSTRING, IAsyncOperationCompletedHandler_IVector_HSTRING,
        "Windows.Foundation.Collections.IVector`1<String>", async_hstring_vector, IVector_HSTRING *, VT_UNKNOWN, punkVal,
        async_operation_hstring_vector_create )

struct async_boolean
{
    IAsyncOperation_boolean IAsyncOperation_boolean_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_boolean, IAsyncOperationCompletedHandler_boolean,
        "Boolean", async_boolean, boolean, VT_UI1, bVal,
        async_operation_boolean_create )

struct async_uint32
{
    IAsyncOperation_UINT32 IAsyncOperation_UINT32_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_UINT32, IAsyncOperationCompletedHandler_UINT32,
        "UInt32", async_uint32, UINT32, VT_UI4, ulVal,
        async_operation_uint32_create )

struct async_indexed_state
{
    IAsyncOperation_IndexedState IAsyncOperation_IndexedState_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IndexedState, IAsyncOperationCompletedHandler_IndexedState,
        "Windows.Storage.Search.IndexedState", async_indexed_state, IndexedState, VT_UI4, ulVal,
        async_operation_indexed_state_create )

struct async_random_access_stream
{
    IAsyncOperation_IRandomAccessStream IAsyncOperation_IRandomAccessStream_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IRandomAccessStream, IAsyncOperationCompletedHandler_IRandomAccessStream,
        "Windows.Storage.Streams.IRandomAccessStream", async_random_access_stream, IRandomAccessStream *, VT_UNKNOWN, punkVal,
        async_operation_random_access_stream_create )

struct async_typed_stream
{
    IAsyncOperation_IRandomAccessStreamWithContentType IAsyncOperation_IRandomAccessStreamWithContentType_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IRandomAccessStreamWithContentType,
        IAsyncOperationCompletedHandler_IRandomAccessStreamWithContentType,
        "Windows.Storage.Streams.IRandomAccessStreamWithContentType", async_typed_stream,
        IRandomAccessStreamWithContentType *, VT_UNKNOWN, punkVal,
        async_operation_typed_stream_create )

struct async_thumbnail
{
    IAsyncOperation_StorageItemThumbnail IAsyncOperation_StorageItemThumbnail_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_StorageItemThumbnail, IAsyncOperationCompletedHandler_StorageItemThumbnail,
        "Windows.Storage.FileProperties.StorageItemThumbnail", async_thumbnail, IRandomAccessStreamWithContentType *,
        VT_UNKNOWN, punkVal, async_operation_thumbnail_create )

struct async_music_properties
{
    IAsyncOperation_MusicProperties IAsyncOperation_MusicProperties_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_MusicProperties,
        IAsyncOperationCompletedHandler_MusicProperties,
        "Windows.Storage.FileProperties.MusicProperties", async_music_properties, IMusicProperties *,
        VT_UNKNOWN, punkVal, async_operation_music_properties_create )

struct async_video_properties
{
    IAsyncOperation_VideoProperties IAsyncOperation_VideoProperties_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_VideoProperties,
        IAsyncOperationCompletedHandler_VideoProperties,
        "Windows.Storage.FileProperties.VideoProperties", async_video_properties, IVideoProperties *,
        VT_UNKNOWN, punkVal, async_operation_video_properties_create )

struct async_image_properties
{
    IAsyncOperation_ImageProperties IAsyncOperation_ImageProperties_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_ImageProperties,
        IAsyncOperationCompletedHandler_ImageProperties,
        "Windows.Storage.FileProperties.ImageProperties", async_image_properties, IImageProperties *,
        VT_UNKNOWN, punkVal, async_operation_image_properties_create )

struct async_document_properties
{
    IAsyncOperation_DocumentProperties IAsyncOperation_DocumentProperties_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_DocumentProperties,
        IAsyncOperationCompletedHandler_DocumentProperties,
        "Windows.Storage.FileProperties.DocumentProperties", async_document_properties, IDocumentProperties *,
        VT_UNKNOWN, punkVal, async_operation_document_properties_create )

struct async_property_map
{
    IAsyncOperation_IMap_HSTRING_IInspectable IAsyncOperation_IMap_HSTRING_IInspectable_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IMap_HSTRING_IInspectable,
        IAsyncOperationCompletedHandler_IMap_HSTRING_IInspectable,
        "Windows.Foundation.Collections.IMap`2<String, Object>", async_property_map, IMap_HSTRING_IInspectable *,
        VT_UNKNOWN, punkVal, async_operation_property_map_create )

struct async_input_stream
{
    IAsyncOperation_IInputStream IAsyncOperation_IInputStream_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IInputStream, IAsyncOperationCompletedHandler_IInputStream,
        "Windows.Storage.Streams.IInputStream", async_input_stream, IInputStream *, VT_UNKNOWN, punkVal,
        async_operation_input_stream_create )

struct async_transaction
{
    IAsyncOperation_StorageStreamTransaction IAsyncOperation_StorageStreamTransaction_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_StorageStreamTransaction, IAsyncOperationCompletedHandler_StorageStreamTransaction,
        "Windows.Storage.StorageStreamTransaction", async_transaction, IStorageStreamTransaction *, VT_UNKNOWN, punkVal,
        async_operation_transaction_create )

struct async_access_status
{
    IAsyncOperation_KnownFoldersAccessStatus IAsyncOperation_KnownFoldersAccessStatus_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_KnownFoldersAccessStatus, IAsyncOperationCompletedHandler_KnownFoldersAccessStatus,
        "Windows.Storage.KnownFoldersAccessStatus", async_access_status, KnownFoldersAccessStatus, VT_I4, lVal,
        async_operation_access_status_create )

struct async_storage_library
{
    IAsyncOperation_StorageLibrary IAsyncOperation_StorageLibrary_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_StorageLibrary, IAsyncOperationCompletedHandler_StorageLibrary,
        "Windows.Storage.StorageLibrary", async_storage_library, IStorageLibrary *, VT_UNKNOWN, punkVal,
        async_operation_storage_library_create )

struct async_change_view
{
    IAsyncOperation_IVectorView_StorageLibraryChange IAsyncOperation_IVectorView_StorageLibraryChange_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

DEFINE_IASYNCOPERATION( IAsyncOperation_IVectorView_StorageLibraryChange, IAsyncOperationCompletedHandler_IVectorView_StorageLibraryChange,
        "Windows.Foundation.Collections.IVectorView`1<Windows.Storage.StorageLibraryChange>", async_change_view,
        IVectorView_StorageLibraryChange *, VT_UNKNOWN, punkVal, async_operation_change_view_create )

/* IAsyncAction over the same machinery (the result of the callback is not used) */
struct async_action
{
    IAsyncAction IAsyncAction_iface;
    IAsyncInfoImpl *IAsyncInfoImpl_inner;
    LONG ref;
};

static inline struct async_action *impl_from_IAsyncAction( IAsyncAction *iface )
{
    return CONTAINING_RECORD( iface, struct async_action, IAsyncAction_iface );
}

static HRESULT WINAPI async_action_QueryInterface( IAsyncAction *iface, REFIID iid, void **out )
{
    struct async_action *impl = impl_from_IAsyncAction( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAsyncAction ))
    {
        IInspectable_AddRef( (*out = &impl->IAsyncAction_iface) );
        return S_OK;
    }
    return IAsyncInfoImpl_QueryInterface( impl->IAsyncInfoImpl_inner, iid, out );
}

static ULONG WINAPI async_action_AddRef( IAsyncAction *iface )
{
    return InterlockedIncrement( &impl_from_IAsyncAction( iface )->ref );
}

static ULONG WINAPI async_action_Release( IAsyncAction *iface )
{
    struct async_action *impl = impl_from_IAsyncAction( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        /* guard against re-entry if inner releases an outer iface */
        InterlockedIncrement( &impl->ref );
        IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI async_action_GetIids( IAsyncAction *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI async_action_GetRuntimeClassName( IAsyncAction *iface, HSTRING *class_name )
{
    return WindowsCreateString( L"Windows.Foundation.IAsyncAction", ARRAY_SIZE(L"Windows.Foundation.IAsyncAction") - 1,
                                class_name );
}

static HRESULT WINAPI async_action_GetTrustLevel( IAsyncAction *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI async_action_put_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler *handler )
{
    struct async_action *impl = impl_from_IAsyncAction( iface );
    return IAsyncInfoImpl_put_Completed( impl->IAsyncInfoImpl_inner, (IAsyncOperationCompletedHandlerImpl *)handler );
}

static HRESULT WINAPI async_action_get_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler **handler )
{
    struct async_action *impl = impl_from_IAsyncAction( iface );
    return IAsyncInfoImpl_get_Completed( impl->IAsyncInfoImpl_inner, (IAsyncOperationCompletedHandlerImpl **)handler );
}

static HRESULT WINAPI async_action_GetResults( IAsyncAction *iface )
{
    struct async_action *impl = impl_from_IAsyncAction( iface );
    PROPVARIANT result = {.vt = VT_EMPTY};
    HRESULT hr = IAsyncInfoImpl_get_Result( impl->IAsyncInfoImpl_inner, &result );

    PropVariantClear( &result );
    return hr;
}

static const struct IAsyncActionVtbl async_action_vtbl =
{
    async_action_QueryInterface,
    async_action_AddRef,
    async_action_Release,
    /* IInspectable methods */
    async_action_GetIids,
    async_action_GetRuntimeClassName,
    async_action_GetTrustLevel,
    /* IAsyncAction methods */
    async_action_put_Completed,
    async_action_get_Completed,
    async_action_GetResults,
};

HRESULT async_action_create( IUnknown *invoker, IUnknown *param, async_operation_callback callback, IAsyncAction **out )
{
    struct async_action *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncAction_iface.lpVtbl = &async_action_vtbl;
    impl->ref = 1;

    if (FAILED(hr = async_info_create( invoker, param, callback, (IInspectable *)&impl->IAsyncAction_iface,
                                       &impl->IAsyncInfoImpl_inner )) ||
        FAILED(hr = IAsyncInfoImpl_Start( impl->IAsyncInfoImpl_inner )))
    {
        if (impl->IAsyncInfoImpl_inner) IAsyncInfoImpl_Release( impl->IAsyncInfoImpl_inner );
        free( impl );
        return hr;
    }

    *out = &impl->IAsyncAction_iface;
    return S_OK;
}
