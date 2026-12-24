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
#include "async.h"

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
    UINT32 id;
    HANDLE cancel_event; /* ends the waits of the worker */

    CRITICAL_SECTION cs;
    AsyncStatus status;
    BOOL canceled;
    HRESULT hr;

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
        if (impl->progress_handler) IUnknown_Release( impl->progress_handler );
        if (impl->completed_handler && impl->completed_handler != HANDLER_NOT_SET)
            IUnknown_Release( impl->completed_handler );
        if (impl->result_obj) IUnknown_Release( impl->result_obj );
        if (impl->result_str) WindowsDeleteString( impl->result_str );
        if (impl->free_ctx && impl->ctx) impl->free_ctx( impl->ctx );
        CloseHandle( impl->cancel_event );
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
    if (impl->status != Started)
    {
        /* there is no more progress, and a handler that knows the operation would keep it alive */
        LeaveCriticalSection( &impl->cs );
        return S_OK;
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
        op_AddRef( &impl->op_iface );
        invoke_completed( impl, handler, status );
        op_Release( &impl->op_iface );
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
    else if (impl->status == Error)
        hr = impl->hr;
    else if (impl->status == Canceled)
        hr = E_ILLEGAL_METHOD_CALL; /* Measured on Windows 11 (26300) */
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
    else if (impl->status == Error)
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
    else if (impl->status == Error)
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
    *id = 0;
    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    *id = impl->id;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );

    if (!status) return E_POINTER;
    *status = (AsyncStatus)0;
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

/* Calls the Completed handler, if there is one that was not called yet. */
static void fire_completed( struct http_async_op *impl )
{
    IUnknown *handler = NULL, *progress;
    AsyncStatus status;

    EnterCriticalSection( &impl->cs );
    if (impl->canceled) status = Canceled;
    else status = FAILED(impl->hr) ? Error : Completed;
    if (impl->completed_handler && impl->completed_handler != HANDLER_NOT_SET)
    {
        handler = impl->completed_handler;
        impl->completed_handler = NULL;
    }
    progress = impl->progress_handler;
    impl->progress_handler = NULL;
    LeaveCriticalSection( &impl->cs );

    if (progress) IUnknown_Release( progress );
    if (handler)
    {
        invoke_completed( impl, handler, status );
        IUnknown_Release( handler );
    }
}

static void CALLBACK canceled_callback( TP_CALLBACK_INSTANCE *instance, void *ctx )
{
    struct http_async_op *impl = ctx;

    fire_completed( impl );
    op_Release( &impl->op_iface );
}

static HRESULT WINAPI info_Cancel( IAsyncInfo *iface )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );
    BOOL canceled = FALSE;

    EnterCriticalSection( &impl->cs );
    if (impl->status == ASYNC_STATUS_CLOSED)
    {
        LeaveCriticalSection( &impl->cs );
        return E_ILLEGAL_METHOD_CALL;
    }
    if (impl->status == Started)
    {
        canceled = impl->canceled = TRUE;
        impl->status = Canceled;
        impl->hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
    }
    LeaveCriticalSection( &impl->cs );
    if (!canceled) return S_OK;

    SetEvent( impl->cancel_event );
    if (impl->cancel_cb && impl->ctx) impl->cancel_cb( impl->ctx );

    /* The worker may sit in a winhttp call that only a timeout ends (Wine's winhttp does not interrupt a call when
     * another thread closes the handle), so the operation ends here and the worker's result is dropped. The handler
     * is not called on this thread, which may hold locks of the application. */
    op_AddRef( &impl->op_iface );
    if (!TrySubmitThreadpoolCallback( canceled_callback, impl, NULL )) canceled_callback( NULL, impl );
    return S_OK;
}

static HRESULT WINAPI info_Close( IAsyncInfo *iface )
{
    struct http_async_op *impl = impl_from_IAsyncInfo( iface );
    HRESULT hr = S_OK;

    EnterCriticalSection( &impl->cs );
    if (impl->status == Started)
        hr = E_ILLEGAL_STATE_CHANGE;
    else
        impl->status = ASYNC_STATUS_CLOSED;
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

HANDLE http_async_op_get_cancel_event( struct http_async_op *op )
{
    return op ? op->cancel_event : NULL;
}

void http_async_op_addref( struct http_async_op *op )
{
    if (op) op_AddRef( &op->op_iface );
}

void http_async_op_release( struct http_async_op *op )
{
    if (op) op_Release( &op->op_iface );
}

static void CALLBACK async_work_callback( TP_CALLBACK_INSTANCE *instance, void *ctx )
{
    struct http_async_op *impl = ctx;
    IUnknown *result_obj = NULL;
    HSTRING result_str = NULL;
    UINT64 result_u64 = 0;
    HRESULT hr = S_OK;

    if (http_async_op_is_canceled( impl )) hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
    else if (impl->work_cb) hr = impl->work_cb( impl, impl->ctx, &result_obj, &result_str, &result_u64 );

    EnterCriticalSection( &impl->cs );
    if (impl->canceled || hr == HRESULT_FROM_WIN32( ERROR_CANCELLED ))
    {
        impl->canceled = TRUE;
        if (impl->status == Started) impl->status = Canceled;
        impl->hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
    }
    else
    {
        impl->hr = hr;
        if (SUCCEEDED(hr))
        {
            impl->result_obj = result_obj;
            impl->result_str = result_str;
            impl->result_u64 = result_u64;
            result_obj = NULL;
            result_str = NULL;
            impl->status = Completed;
        }
        else impl->status = Error;
    }
    LeaveCriticalSection( &impl->cs );

    if (result_obj) IUnknown_Release( result_obj );
    WindowsDeleteString( result_str );

    fire_completed( impl );
    op_Release( &impl->op_iface );
}

/* ---- Waiting for another operation ---- */

struct op_waiter
{
    /* every Completed handler has the same Invoke( operation, AsyncStatus ) */
    IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 iface;
    LONG ref;
    const IID *iid;
    HANDLE event;
    AsyncStatus status;
};

static inline struct op_waiter *waiter_from_iface( IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *iface )
{
    return CONTAINING_RECORD( iface, struct op_waiter, iface );
}

static HRESULT WINAPI waiter_QueryInterface( IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *iface,
                                             REFIID iid, void **out )
{
    struct op_waiter *waiter = waiter_from_iface( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, waiter->iid ))
    {
        IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64_AddRef( (*out = iface) );
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI waiter_AddRef( IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *iface )
{
    return InterlockedIncrement( &waiter_from_iface( iface )->ref );
}

static ULONG WINAPI waiter_Release( IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *iface )
{
    struct op_waiter *waiter = waiter_from_iface( iface );
    ULONG ref = InterlockedDecrement( &waiter->ref );

    if (!ref)
    {
        CloseHandle( waiter->event );
        free( waiter );
    }
    return ref;
}

static HRESULT WINAPI waiter_Invoke( IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *iface,
                                     IAsyncOperationWithProgress_UINT64_UINT64 *operation, AsyncStatus status )
{
    struct op_waiter *waiter = waiter_from_iface( iface );

    waiter->status = status;
    SetEvent( waiter->event );
    return S_OK;
}

static const IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64Vtbl waiter_vtbl =
{
    waiter_QueryInterface,
    waiter_AddRef,
    waiter_Release,
    waiter_Invoke,
};

HRESULT http_async_await( void *operation, const IID *handler_iid, struct http_async_op *outer )
{
    IAsyncOperationWithProgress_UINT64_UINT64 *op = operation;
    IAsyncInfo *info = NULL;
    struct op_waiter *waiter;
    DWORD count = 0, ret;
    HANDLE handles[2];
    HRESULT hr, error;

    if (!(waiter = calloc( 1, sizeof(*waiter) ))) return E_OUTOFMEMORY;
    waiter->iface.lpVtbl = &waiter_vtbl;
    waiter->ref = 1;
    waiter->iid = handler_iid;
    waiter->status = Started;
    if (!(waiter->event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( waiter );
        return hr;
    }

    hr = IAsyncOperationWithProgress_UINT64_UINT64_put_Completed( op, &waiter->iface );
    if (SUCCEEDED(hr))
    {
        handles[count++] = waiter->event;
        if (outer) handles[count++] = outer->cancel_event;
        ret = WaitForMultipleObjects( count, handles, FALSE, INFINITE );
        if (ret == WAIT_OBJECT_0 && waiter->status == Completed) hr = S_OK;
        else
        {
            hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
            if (FAILED(IAsyncOperationWithProgress_UINT64_UINT64_QueryInterface( op, &IID_IAsyncInfo, (void **)&info )))
                info = NULL;
            if (ret != WAIT_OBJECT_0)
            {
                if (info) IAsyncInfo_Cancel( info );
            }
            else if (waiter->status == Error)
            {
                hr = E_FAIL;
                if (info && SUCCEEDED(IAsyncInfo_get_ErrorCode( info, &error )) && FAILED(error)) hr = error;
            }
            if (info) IAsyncInfo_Release( info );
        }
    }
    waiter_Release( &waiter->iface );
    return hr;
}

HRESULT http_async_op_create_http( http_async_work_cb work_cb, http_async_cancel_cb cancel_cb,
                                   void *ctx, void (*free_ctx)( void * ),
                                   const IID *op_iid, const WCHAR *class_name,
                                   int result_kind, BOOL has_http_progress, void **out )
{
    struct http_async_op *impl;
    const void *vtbl;
    HRESULT hr;

    if (!out)
    {
        hr = E_POINTER;
        goto failed;
    }
    *out = NULL;

    switch (result_kind)
    {
    case HTTP_ASYNC_RES_OBJECT:  vtbl = &op_vtbl_obj; break;
    case HTTP_ASYNC_RES_HSTRING: vtbl = &op_vtbl_str; break;
    case HTTP_ASYNC_RES_UINT64:  vtbl = &op_vtbl_u64; break;
    default:
        hr = E_INVALIDARG;
        goto failed;
    }

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        hr = E_OUTOFMEMORY;
        goto failed;
    }
    if (!(impl->cancel_event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( impl );
        goto failed;
    }

    impl->op_iface.lpVtbl = (IInspectableVtbl *)vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &info_vtbl;
    impl->ref = 2; /* the caller's and the worker's */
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
    impl->id = InterlockedIncrement( &next_async_id );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );

    if (!TrySubmitThreadpoolCallback( async_work_callback, impl, NULL ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        CloseHandle( impl->cancel_event );
        DeleteCriticalSection( &impl->cs );
        free( impl );
        goto failed;
    }

    *out = &impl->op_iface;
    return S_OK;

failed:
    if (free_ctx && ctx) free_ctx( ctx );
    return hr;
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
