/*
 * WinRT IAsyncOperationWithProgress implementation for Windows.Web.Http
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

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(http);

#define ASYNC_STATUS_CLOSED ((AsyncStatus)4)
#define HANDLER_NOT_SET ((IUnknown *)~(ULONG_PTR)0)

struct http_async_op
{
    /* Generic primary interface pointer cast to the specific IAsyncOperationWithProgress vtable. */
    IInspectable op_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;

    const IID *op_iid;
    const WCHAR *class_name;
    enum http_async_result_kind result_kind;
    BOOL has_http_progress;

    http_async_work_cb work_cb;
    http_async_cancel_cb cancel_cb;
    void *ctx;
    void (*free_ctx)( void * );
    TP_WORK *tp_work;

    CRITICAL_SECTION cs;
    AsyncStatus status;
    BOOL canceled;
    HRESULT hr;
    HINTERNET winhttp_req;

    IUnknown *progress_handler;
    IUnknown *completed_handler;

    IUnknown *result_obj;
    HSTRING result_str;
    UINT64 result_u64;
};

static LONG next_async_id;

static inline struct http_async_op *impl_from_op( void *iface )
{
    return CONTAINING_RECORD( iface, struct http_async_op, op_iface );
}

static inline struct http_async_op *impl_from_IAsyncInfo( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct http_async_op, IAsyncInfo_iface );
}

static void invoke_completed( struct http_async_op *impl, IUnknown *handler, AsyncStatus status )
{
    /* Every IAsyncOperationWithProgressCompletedHandler<T,P> shares the exact same
     * Invoke(op *, AsyncStatus) ABI layout. */
    IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *typed =
        (IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *)handler;
    IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64_Invoke(
        typed, (IAsyncOperationWithProgress_UINT64_UINT64 *)&impl->op_iface, status );
}

static HRESULT WINAPI op_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct http_async_op *impl = impl_from_op( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, impl->op_iid ))
        *out = &impl->op_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo ))
        *out = &impl->IAsyncInfo_iface;
    else
        return E_NOINTERFACE;

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI op_AddRef( IInspectable *iface )
{
    struct http_async_op *impl = impl_from_op( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI op_Release( IInspectable *iface )
{
    struct http_async_op *impl = impl_from_op( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->tp_work)
        {
            CloseThreadpoolWork( impl->tp_work );
            impl->tp_work = NULL;
        }
        if (impl->progress_handler) IUnknown_Release( impl->progress_handler );
        if (impl->completed_handler && impl->completed_handler != HANDLER_NOT_SET)
            IUnknown_Release( impl->completed_handler );
        if (impl->result_obj) IUnknown_Release( impl->result_obj );
        if (impl->result_str) WindowsDeleteString( impl->result_str );
        if (impl->free_ctx && impl->ctx) impl->free_ctx( impl->ctx );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI op_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    struct http_async_op *impl = impl_from_op( iface );
    IID *list;

    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = *impl->op_iid;
    list[1] = IID_IAsyncInfo;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI op_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    struct http_async_op *impl = impl_from_op( iface );

    if (!name) return E_POINTER;
    return WindowsCreateString( impl->class_name, wcslen( impl->class_name ), name );
}

static HRESULT WINAPI op_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI op_put_Progress( IInspectable *iface, IUnknown *handler )
{
    struct http_async_op *impl = impl_from_op( iface );
    IUnknown *old;

    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    old = impl->progress_handler;
    if (handler) IUnknown_AddRef( handler );
    impl->progress_handler = handler;
    LeaveCriticalSection( &impl->cs );

    if (old) IUnknown_Release( old );
    return S_OK;
}

static HRESULT WINAPI op_get_Progress( IInspectable *iface, IUnknown **handler )
{
    struct http_async_op *impl = impl_from_op( iface );

    if (!handler) return E_POINTER;
    *handler = NULL;

    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    if (impl->progress_handler)
    {
        IUnknown_AddRef( impl->progress_handler );
        *handler = impl->progress_handler;
    }
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI op_put_Completed( IInspectable *iface, IUnknown *handler )
{
    struct http_async_op *impl = impl_from_op( iface );
    AsyncStatus status;

    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    if (impl->completed_handler != HANDLER_NOT_SET)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    }
    impl->completed_handler = handler;
    if (!handler)
    {
        LeaveCriticalSection( &impl->cs );
        return S_OK;
    }
    IUnknown_AddRef( handler );
    status = impl->status;
    if (status != Started)
    {
        impl->completed_handler = NULL;
        LeaveCriticalSection( &impl->cs );
        invoke_completed( impl, handler, status );
        IUnknown_Release( handler );
        return S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI op_get_Completed( IInspectable *iface, IUnknown **handler )
{
    struct http_async_op *impl = impl_from_op( iface );

    if (!handler) return E_POINTER;
    *handler = NULL;

    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    if (impl->completed_handler && impl->completed_handler != HANDLER_NOT_SET)
    {
        IUnknown_AddRef( impl->completed_handler );
        *handler = impl->completed_handler;
    }
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI op_GetResults_obj( IInspectable *iface, IUnknown **result )
{
    struct http_async_op *impl = impl_from_op( iface );
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = NULL;

    EnterCriticalSection( &impl->cs );
    if (impl->status == Completed)
    {
        if ((*result = impl->result_obj)) IUnknown_AddRef( *result );
        hr = S_OK;
    }
    else if (impl->status == Error || impl->status == Canceled)
        hr = impl->hr;
    else
        hr = E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI op_GetResults_str( IInspectable *iface, HSTRING *result )
{
    struct http_async_op *impl = impl_from_op( iface );
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = NULL;

    EnterCriticalSection( &impl->cs );
    if (impl->status == Completed)
        hr = WindowsDuplicateString( impl->result_str, result );
    else if (impl->status == Error || impl->status == Canceled)
        hr = impl->hr;
    else
        hr = E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI op_GetResults_u64( IInspectable *iface, UINT64 *result )
{
    struct http_async_op *impl = impl_from_op( iface );
    HRESULT hr;

    if (!result) return E_POINTER;
    *result = 0;

    EnterCriticalSection( &impl->cs );
    if (impl->status == Completed)
    {
        *result = impl->result_u64;
        hr = S_OK;
    }
    else if (impl->status == Error || impl->status == Canceled)
        hr = impl->hr;
    else
        hr = E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

struct generic_op_vtbl
{
    HRESULT (WINAPI *QueryInterface)( IInspectable *, REFIID, void ** );
    ULONG (WINAPI *AddRef)( IInspectable * );
    ULONG (WINAPI *Release)( IInspectable * );
    HRESULT (WINAPI *GetIids)( IInspectable *, ULONG *, IID ** );
    HRESULT (WINAPI *GetRuntimeClassName)( IInspectable *, HSTRING * );
    HRESULT (WINAPI *GetTrustLevel)( IInspectable *, TrustLevel * );
    HRESULT (WINAPI *put_Progress)( IInspectable *, IUnknown * );
    HRESULT (WINAPI *get_Progress)( IInspectable *, IUnknown ** );
    HRESULT (WINAPI *put_Completed)( IInspectable *, IUnknown * );
    HRESULT (WINAPI *get_Completed)( IInspectable *, IUnknown ** );
    void *GetResults;
};

static const struct generic_op_vtbl op_vtbl_obj =
{
    op_QueryInterface,
    op_AddRef,
    op_Release,
    op_GetIids,
    op_GetRuntimeClassName,
    op_GetTrustLevel,
    op_put_Progress,
    op_get_Progress,
    op_put_Completed,
    op_get_Completed,
    op_GetResults_obj,
};

static const struct generic_op_vtbl op_vtbl_str =
{
    op_QueryInterface,
    op_AddRef,
    op_Release,
    op_GetIids,
    op_GetRuntimeClassName,
    op_GetTrustLevel,
    op_put_Progress,
    op_get_Progress,
    op_put_Completed,
    op_get_Completed,
    op_GetResults_str,
};

static const struct generic_op_vtbl op_vtbl_u64 =
{
    op_QueryInterface,
    op_AddRef,
    op_Release,
    op_GetIids,
    op_GetRuntimeClassName,
    op_GetTrustLevel,
    op_put_Progress,
    op_get_Progress,
    op_put_Completed,
    op_get_Completed,
    op_GetResults_u64,
};

/* ---- IAsyncInfo ---- */

static HRESULT WINAPI info_QueryInterface( IAsyncInfo *iface, REFIID iid, void **out )
{
    return op_QueryInterface( &impl_from_IAsyncInfo( iface )->op_iface, iid, out );
}

static ULONG WINAPI info_AddRef( IAsyncInfo *iface )
{
    return op_AddRef( &impl_from_IAsyncInfo( iface )->op_iface );
}

static ULONG WINAPI info_Release( IAsyncInfo *iface )
{
    return op_Release( &impl_from_IAsyncInfo( iface )->op_iface );
}

static HRESULT WINAPI info_GetIids( IAsyncInfo *iface, ULONG *count, IID **iids )
{
    return op_GetIids( &impl_from_IAsyncInfo( iface )->op_iface, count, iids );
}

static HRESULT WINAPI info_GetRuntimeClassName( IAsyncInfo *iface, HSTRING *name )
{
    return op_GetRuntimeClassName( &impl_from_IAsyncInfo( iface )->op_iface, name );
}

static HRESULT WINAPI info_GetTrustLevel( IAsyncInfo *iface, TrustLevel *level )
{
    return op_GetTrustLevel( &impl_from_IAsyncInfo( iface )->op_iface, level );
}

static HRESULT WINAPI info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );

    if (!id) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    *id = (UINT32)InterlockedCompareExchange( &next_async_id, 0, 0 );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );

    if (!status) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    *status = impl->status;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI info_get_ErrorCode( IAsyncInfo *iface, HRESULT *error_code )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );

    if (!error_code) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        *error_code = E_ILLEGAL_METHOD_CALL;
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    *error_code = impl->hr;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI info_Cancel( IAsyncInfo *iface )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );
    http_async_cancel_cb cancel_cb = NULL;
    HINTERNET hreq = NULL;
    void *ctx = NULL;

    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    if (impl->status == Started && !impl->canceled)
    {
        impl->canceled = TRUE;
        impl->status = Canceled;
        impl->hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
        cancel_cb = impl->cancel_cb;
        ctx = impl->ctx;
        hreq = impl->winhttp_req;
        impl->winhttp_req = NULL;
    }
    LeaveCriticalSection( &impl->cs );

    if (hreq) WinHttpCloseHandle( hreq );
    if (cancel_cb && ctx) cancel_cb( ctx );
    return S_OK;
}

static HRESULT WINAPI info_Close( IAsyncInfo *iface )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    EnterCriticalSection( &impl->cs );
    if (impl->status == Started)
        hr = E_ILLEGAL_STATE_CHANGE;
    else if (impl->status != ASYNC_STATUS_CLOSED)
    {
        if (impl->tp_work)
        {
            CloseThreadpoolWork( impl->tp_work );
            impl->tp_work = NULL;
        }
        impl->status = ASYNC_STATUS_CLOSED;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static const IAsyncInfoVtbl info_vtbl =
{
    info_QueryInterface,
    info_AddRef,
    info_Release,
    info_GetIids,
    info_GetRuntimeClassName,
    info_GetTrustLevel,
    info_get_Id,
    info_get_Status,
    info_get_ErrorCode,
    info_Cancel,
    info_Close,
};

/* ---- Progress & Worker ---- */

void http_async_op_report_http_progress( struct http_async_op *op, const HttpProgress *progress )
{
    IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *typed;
    IUnknown *handler = NULL;

    if (!op || !progress || !op->has_http_progress) return;

    EnterCriticalSection( &op->cs );
    if (op->status == Started && !op->canceled && op->progress_handler)
    {
        handler = op->progress_handler;
        IUnknown_AddRef( handler );
    }
    LeaveCriticalSection( &op->cs );

    if (handler)
    {
        typed = (IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *)handler;
        IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress_Invoke(
            typed, (IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *)&op->op_iface, *progress );
        IUnknown_Release( handler );
    }
}

void http_async_op_report_u64_progress( struct http_async_op *op, UINT64 progress )
{
    IAsyncOperationProgressHandler_UINT64_UINT64 *typed;
    IUnknown *handler = NULL;

    if (!op || op->has_http_progress) return;

    EnterCriticalSection( &op->cs );
    if (op->status == Started && !op->canceled && op->progress_handler)
    {
        handler = op->progress_handler;
        IUnknown_AddRef( handler );
    }
    LeaveCriticalSection( &op->cs );

    if (handler)
    {
        typed = (IAsyncOperationProgressHandler_UINT64_UINT64 *)handler;
        IAsyncOperationProgressHandler_UINT64_UINT64_Invoke(
            typed, (IAsyncOperationWithProgress_UINT64_UINT64 *)&op->op_iface, progress );
        IUnknown_Release( handler );
    }
}

BOOL http_async_op_is_canceled( struct http_async_op *op )
{
    BOOL canceled;

    if (!op) return FALSE;
    EnterCriticalSection( &op->cs );
    canceled = op->canceled;
    LeaveCriticalSection( &op->cs );
    return canceled;
}

BOOL http_async_op_set_winhttp_handle( struct http_async_op *op, HINTERNET hreq )
{
    if (!op || !hreq) return TRUE;
    EnterCriticalSection( &op->cs );
    if (op->canceled)
    {
        LeaveCriticalSection( &op->cs );
        WinHttpCloseHandle( hreq );
        return FALSE;
    }
    op->winhttp_req = hreq;
    LeaveCriticalSection( &op->cs );
    return TRUE;
}

BOOL http_async_op_clear_winhttp_handle( struct http_async_op *op, HINTERNET hreq )
{
    BOOL owned = TRUE;
    if (!op || !hreq) return TRUE;
    EnterCriticalSection( &op->cs );
    if (op->winhttp_req == hreq) op->winhttp_req = NULL;
    else owned = FALSE; /* already taken and closed by Cancel */
    LeaveCriticalSection( &op->cs );
    return owned;
}

static void CALLBACK async_work_callback( TP_CALLBACK_INSTANCE *instance, void *ctx, TP_WORK *work )
{
    struct http_async_op *impl = ctx;
    IUnknown *result_obj = NULL;
    HSTRING result_str = NULL;
    UINT64 result_u64 = 0;
    IUnknown *handler = NULL;
    AsyncStatus status;
    HRESULT hr;

    hr = impl->work_cb( impl, impl->ctx, &result_obj, &result_str, &result_u64 );

    EnterCriticalSection( &impl->cs );
    if (impl->canceled || hr == HRESULT_FROM_WIN32( ERROR_CANCELLED ))
    {
        impl->canceled = TRUE;
        if (impl->status != ASYNC_STATUS_CLOSED) impl->status = Canceled;
        impl->hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
        if (result_obj) IUnknown_Release( result_obj );
        if (result_str) WindowsDeleteString( result_str );
    }
    else
    {
        impl->hr = hr;
        if (SUCCEEDED(hr))
        {
            impl->result_obj = result_obj;
            impl->result_str = result_str;
            impl->result_u64 = result_u64;
            if (impl->status != ASYNC_STATUS_CLOSED) impl->status = Completed;
        }
        else
        {
            if (result_obj) IUnknown_Release( result_obj );
            if (result_str) WindowsDeleteString( result_str );
            if (impl->status != ASYNC_STATUS_CLOSED) impl->status = Error;
        }
    }
    status = impl->status;
    if (impl->completed_handler && impl->completed_handler != HANDLER_NOT_SET)
    {
        handler = impl->completed_handler;
        impl->completed_handler = NULL;
    }
    LeaveCriticalSection( &impl->cs );

    if (handler)
    {
        invoke_completed( impl, handler, status );
        IUnknown_Release( handler );
    }

    op_Release( &impl->op_iface );
}

HRESULT http_async_op_create_http( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                   void *ctx, void (*free_ctx)( void * ),
                                   const IID *op_iid, const WCHAR *class_name,
                                   int result_kind, BOOL has_http_progress, void **out )
{
    struct http_async_op *impl;
    const void *vtbl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        if (free_ctx && ctx) free_ctx( ctx );
        return E_OUTOFMEMORY;
    }

    switch (result_kind)
    {
    case HTTP_ASYNC_RES_OBJECT:  vtbl = &op_vtbl_obj; break;
    case HTTP_ASYNC_RES_HSTRING: vtbl = &op_vtbl_str; break;
    case HTTP_ASYNC_RES_UINT64:  vtbl = &op_vtbl_u64; break;
    default:
        free( impl );
        if (free_ctx && ctx) free_ctx( ctx );
        return E_INVALIDARG;
    }

    impl->op_iface.lpVtbl = (IInspectableVtbl *)vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &info_vtbl;
    impl->ref = 1;
    impl->op_iid = op_iid;
    impl->class_name = class_name;
    impl->result_kind = result_kind;
    impl->has_http_progress = has_http_progress;
    impl->work_cb = work_cb;
    impl->cancel_cb = cancel_cb;
    impl->ctx = ctx;
    impl->free_ctx = free_ctx;
    impl->completed_handler = HANDLER_NOT_SET;
    impl->status = Started;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    InterlockedIncrement( &next_async_id );

    if (!(impl->tp_work = CreateThreadpoolWork( async_work_callback, impl, NULL )))
    {
        HRESULT hr = HRESULT_FROM_WIN32( GetLastError() );
        DeleteCriticalSection( &impl->cs );
        if (free_ctx && ctx) free_ctx( ctx );
        free( impl );
        return hr;
    }

    /* Hold a reference for the worker thread. */
    op_AddRef( &impl->op_iface );
    SubmitThreadpoolWork( impl->tp_work );

    *out = &impl->op_iface;
    return S_OK;
}

#define DEFINE_ASYNC_CTOR( fn_name, iface_type, class_str, kind, http_prog )                           \
HRESULT fn_name( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,                           \
                 void *ctx, void (*free_ctx)( void * ), iface_type **out )                             \
{                                                                                                      \
    return http_async_op_create_http( work_cb, cancel_cb, ctx, free_ctx,                               \
                                      &IID_##iface_type, class_str, kind, http_prog, (void **)out );   \
}

DEFINE_ASYNC_CTOR( async_http_response_create,
                   IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpResponseMessage,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_OBJECT, TRUE )

DEFINE_ASYNC_CTOR( async_http_buffer_create,
                   IAsyncOperationWithProgress_IBuffer_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_OBJECT, TRUE )

DEFINE_ASYNC_CTOR( async_http_stream_create,
                   IAsyncOperationWithProgress_IInputStream_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IInputStream,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_OBJECT, TRUE )

DEFINE_ASYNC_CTOR( async_http_string_create,
                   IAsyncOperationWithProgress_HSTRING_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<String,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_HSTRING, TRUE )

DEFINE_ASYNC_CTOR( async_http_request_result_create,
                   IAsyncOperationWithProgress_HttpRequestResult_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpRequestResult,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_OBJECT, TRUE )

DEFINE_ASYNC_CTOR( async_http_get_buffer_result_create,
                   IAsyncOperationWithProgress_HttpGetBufferResult_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpGetBufferResult,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_OBJECT, TRUE )

DEFINE_ASYNC_CTOR( async_http_get_stream_result_create,
                   IAsyncOperationWithProgress_HttpGetInputStreamResult_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpGetInputStreamResult,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_OBJECT, TRUE )

DEFINE_ASYNC_CTOR( async_http_get_string_result_create,
                   IAsyncOperationWithProgress_HttpGetStringResult_HttpProgress,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Web.Http.HttpGetStringResult,Windows.Web.Http.HttpProgress>",
                   HTTP_ASYNC_RES_OBJECT, TRUE )

DEFINE_ASYNC_CTOR( async_content_u64_create,
                   IAsyncOperationWithProgress_UINT64_UINT64,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<UInt64,UInt64>",
                   HTTP_ASYNC_RES_UINT64, FALSE )

DEFINE_ASYNC_CTOR( async_content_buffer_create,
                   IAsyncOperationWithProgress_IBuffer_UINT64,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer,UInt64>",
                   HTTP_ASYNC_RES_OBJECT, FALSE )

DEFINE_ASYNC_CTOR( async_content_stream_create,
                   IAsyncOperationWithProgress_IInputStream_UINT64,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IInputStream,UInt64>",
                   HTTP_ASYNC_RES_OBJECT, FALSE )

DEFINE_ASYNC_CTOR( async_content_string_create,
                   IAsyncOperationWithProgress_HSTRING_UINT64,
                   L"Windows.Foundation.IAsyncOperationWithProgress`2<String,UInt64>",
                   HTTP_ASYNC_RES_HSTRING, FALSE )
