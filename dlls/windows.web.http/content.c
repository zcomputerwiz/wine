/*
 * WinRT Windows.Web.Http content classes (String, Buffer, Stream, FormUrlEncoded)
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

#include <stdio.h>
#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(http);

/* ---- Completion waiter helper for IInputStream::ReadAsync / IOutputStream::WriteAsync ---- */

struct stream_waiter
{
    IInspectable iface;
    LONG ref;
    HANDLE event;
    AsyncStatus status;
};

static HRESULT WINAPI waiter_QI( IInspectable *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32 ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI waiter_AddRef( IInspectable *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct stream_waiter, iface )->ref );
}
static ULONG WINAPI waiter_Release( IInspectable *iface )
{
    struct stream_waiter *w = CONTAINING_RECORD( iface, struct stream_waiter, iface );
    ULONG ref = InterlockedDecrement( &w->ref );
    if (!ref) { if (w->event) CloseHandle( w->event ); free( w ); }
    return ref;
}
static HRESULT WINAPI waiter_Invoke( IInspectable *iface, IInspectable *op, AsyncStatus status )
{
    struct stream_waiter *w = CONTAINING_RECORD( iface, struct stream_waiter, iface );
    w->status = status;
    SetEvent( w->event );
    return S_OK;
}

static const struct
{
    void *qi;
    void *addref;
    void *release;
    void *invoke;
} waiter_vtbl = { waiter_QI, waiter_AddRef, waiter_Release, waiter_Invoke };

static struct stream_waiter *stream_waiter_create(void)
{
    struct stream_waiter *w = calloc( 1, sizeof(*w) );
    if (!w) return NULL;
    w->iface.lpVtbl = (IInspectableVtbl *)&waiter_vtbl;
    w->ref = 1;
    w->event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!w->event) { free( w ); return NULL; }
    return w;
}

static HRESULT read_all_from_input_stream( IInputStream *stream, BYTE **out_data, UINT32 *out_len )
{
    IBufferFactory *factory = NULL;
    HSTRING name = NULL;
    BYTE *data = NULL;
    UINT32 len = 0, cap = 0;
    HRESULT hr;

    *out_data = NULL;
    *out_len = 0;
    if (!stream) return E_POINTER;

    if (FAILED(hr = create_hstring_literal( RuntimeClass_Windows_Storage_Streams_Buffer, &name )))
        return hr;
    hr = RoGetActivationFactory( name, &IID_IBufferFactory, (void **)&factory );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;

    for (;;)
    {
        IBuffer *buf = NULL, *result = NULL;
        IAsyncOperationWithProgress_IBuffer_UINT32 *op = NULL;
        struct stream_waiter *w;
        UINT32 got = 0;
        BYTE *ptr = NULL;

        if (FAILED(hr = IBufferFactory_Create( factory, 16384, &buf ))) break;
        hr = IInputStream_ReadAsync( stream, buf, 16384, InputStreamOptions_Partial, &op );
        if (FAILED(hr)) { IBuffer_Release( buf ); break; }

        w = stream_waiter_create();
        if (!w) { IAsyncOperationWithProgress_IBuffer_UINT32_Release( op ); IBuffer_Release( buf ); hr = E_OUTOFMEMORY; break; }
        hr = IAsyncOperationWithProgress_IBuffer_UINT32_put_Completed( op, (IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 *)&w->iface );
        if (SUCCEEDED(hr))
        {
            WaitForSingleObject( w->event, INFINITE );
            if (w->status == Completed)
                hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( op, &result );
            else
                hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
        }
        IInspectable_Release( &w->iface );
        IAsyncOperationWithProgress_IBuffer_UINT32_Release( op );
        IBuffer_Release( buf );
        if (FAILED(hr)) break;
        if (!result) break;

        hr = get_buffer_bytes( result, &ptr, &got );
        if (SUCCEEDED(hr) && got)
        {
            if (len + got > cap)
            {
                UINT32 ncap = (cap ? cap : 4096) * 2;
                BYTE *tmp;
                while (ncap < len + got) ncap *= 2;
                if (!(tmp = realloc( data, ncap ))) { IBuffer_Release( result ); hr = E_OUTOFMEMORY; break; }
                data = tmp; cap = ncap;
            }
            memcpy( data + len, ptr, got );
            len += got;
        }
        IBuffer_Release( result );
        if (FAILED(hr) || !got) break;
    }

    IBufferFactory_Release( factory );
    if (FAILED(hr)) { free( data ); return hr; }
    *out_data = data;
    *out_len = len;
    return S_OK;
}

static HRESULT write_bytes_to_output_stream( IOutputStream *stream, const BYTE *data, UINT32 len,
                                             struct http_async_op *op_notify )
{
    UINT32 offset = 0;
    HRESULT hr = S_OK;

    if (!stream) return E_POINTER;
    while (offset < len)
    {
        UINT32 chunk = min( len - offset, 16384u );
        IBuffer *buf = NULL;
        IAsyncOperationWithProgress_UINT32_UINT32 *op = NULL;
        struct stream_waiter *w;
        UINT32 written = 0;

        if (http_async_op_is_canceled( op_notify )) return HRESULT_FROM_WIN32( ERROR_CANCELLED );
        if (FAILED(hr = create_buffer_from_bytes( data + offset, chunk, &buf ))) break;
        hr = IOutputStream_WriteAsync( stream, buf, &op );
        IBuffer_Release( buf );
        if (FAILED(hr)) break;

        w = stream_waiter_create();
        if (!w) { IAsyncOperationWithProgress_UINT32_UINT32_Release( op ); hr = E_OUTOFMEMORY; break; }
        hr = IAsyncOperationWithProgress_UINT32_UINT32_put_Completed( op, (IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32 *)&w->iface );
        if (SUCCEEDED(hr))
        {
            WaitForSingleObject( w->event, INFINITE );
            if (w->status == Completed)
                hr = IAsyncOperationWithProgress_UINT32_UINT32_GetResults( op, &written );
            else
                hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
        }
        IInspectable_Release( &w->iface );
        IAsyncOperationWithProgress_UINT32_UINT32_Release( op );
        if (FAILED(hr)) break;

        offset += chunk;
        http_async_op_report_u64_progress( op_notify, offset );
    }
    return hr;
}

/* ---- Internal IInputStream over a byte array or WinHTTP handle ---- */

struct mem_input_stream
{
    IInputStream IInputStream_iface;
    IClosable IClosable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    BYTE *data;
    UINT32 len;
    UINT32 pos;
    BOOL closed;
};

struct mem_read_ctx
{
    struct mem_input_stream *stream;
    IBuffer *buffer;
    UINT32 count;
    InputStreamOptions options;
};

static void free_mem_read_ctx( void *p )
{
    struct mem_read_ctx *ctx = p;
    IInputStream_Release( &ctx->stream->IInputStream_iface );
    if (ctx->buffer) IBuffer_Release( ctx->buffer );
    free( ctx );
}

/* Simple IAsyncOperationWithProgress<IBuffer *, UINT32> for IInputStream::ReadAsync */
struct stream_read_op
{
    IAsyncOperationWithProgress_IBuffer_UINT32 IAsyncOp_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    AsyncStatus status;
    HRESULT hr;
    IBuffer *result;
    IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 *completed;
    IAsyncOperationProgressHandler_IBuffer_UINT32 *progress;
    struct mem_read_ctx *mem_ctx;
    struct winhttp_read_ctx *http_ctx;
    TP_WORK *work;
    BOOL canceled;
};

struct winhttp_input_stream
{
    IInputStream IInputStream_iface;
    IClosable IClosable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    HINTERNET hsession;
    HINTERNET hconnect;
    HINTERNET hrequest;
    BOOL closed;
};

struct winhttp_read_ctx
{
    struct winhttp_input_stream *stream;
    IBuffer *buffer;
    UINT32 count;
    InputStreamOptions options;
};

static inline struct stream_read_op *srop_from_op( IAsyncOperationWithProgress_IBuffer_UINT32 *iface )
{
    return CONTAINING_RECORD( iface, struct stream_read_op, IAsyncOp_iface );
}

static HRESULT WINAPI srop_QI( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, REFIID iid, void **out )
{
    struct stream_read_op *op = srop_from_op( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAsyncOperationWithProgress_IBuffer_UINT32 ))
        *out = &op->IAsyncOp_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo ))
        *out = &op->IAsyncInfo_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI srop_AddRef( IAsyncOperationWithProgress_IBuffer_UINT32 *iface )
{ return InterlockedIncrement( &srop_from_op( iface )->ref ); }
static ULONG WINAPI srop_Release( IAsyncOperationWithProgress_IBuffer_UINT32 *iface )
{
    struct stream_read_op *op = srop_from_op( iface );
    ULONG ref = InterlockedDecrement( &op->ref );
    if (!ref)
    {
        if (op->work) CloseThreadpoolWork( op->work );
        if (op->result) IBuffer_Release( op->result );
        if (op->completed) IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32_Release( op->completed );
        if (op->progress) IAsyncOperationProgressHandler_IBuffer_UINT32_Release( op->progress );
        if (op->mem_ctx) free_mem_read_ctx( op->mem_ctx );
        if (op->http_ctx)
        {
            IInputStream_Release( &op->http_ctx->stream->IInputStream_iface );
            if (op->http_ctx->buffer) IBuffer_Release( op->http_ctx->buffer );
            free( op->http_ctx );
        }
        DeleteCriticalSection( &op->cs );
        free( op );
    }
    return ref;
}
static HRESULT WINAPI srop_GetIids( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, ULONG *c, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IAsyncOperationWithProgress_IBuffer_UINT32; l[1] = IID_IAsyncInfo;
    *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI srop_GetRCN( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, HSTRING *n )
{ return create_hstring_literal( L"Windows.Foundation.IAsyncOperationWithProgress`2<Windows.Storage.Streams.IBuffer,UInt32>", n ); }
static HRESULT WINAPI srop_GetTL( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI srop_put_Progress( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, IAsyncOperationProgressHandler_IBuffer_UINT32 *h )
{
    struct stream_read_op *op = srop_from_op( iface );
    IAsyncOperationProgressHandler_IBuffer_UINT32 *old;
    EnterCriticalSection( &op->cs );
    old = op->progress;
    if (h) IAsyncOperationProgressHandler_IBuffer_UINT32_AddRef( h );
    op->progress = h;
    LeaveCriticalSection( &op->cs );
    if (old) IAsyncOperationProgressHandler_IBuffer_UINT32_Release( old );
    return S_OK;
}
static HRESULT WINAPI srop_get_Progress( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, IAsyncOperationProgressHandler_IBuffer_UINT32 **h )
{
    struct stream_read_op *op = srop_from_op( iface );
    *h = NULL;
    EnterCriticalSection( &op->cs );
    if ((*h = op->progress)) IAsyncOperationProgressHandler_IBuffer_UINT32_AddRef( *h );
    LeaveCriticalSection( &op->cs );
    return S_OK;
}
static HRESULT WINAPI srop_put_Completed( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 *h )
{
    struct stream_read_op *op = srop_from_op( iface );
    AsyncStatus st;
    EnterCriticalSection( &op->cs );
    if (op->completed) { LeaveCriticalSection( &op->cs ); return E_ILLEGAL_DELEGATE_ASSIGNMENT; }
    op->completed = h;
    if (!h) { LeaveCriticalSection( &op->cs ); return S_OK; }
    IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32_AddRef( h );
    st = op->status;
    if (st != Started)
    {
        op->completed = NULL;
        LeaveCriticalSection( &op->cs );
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32_Invoke( h, iface, st );
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32_Release( h );
        return S_OK;
    }
    LeaveCriticalSection( &op->cs );
    return S_OK;
}
static HRESULT WINAPI srop_get_Completed( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 **h )
{
    struct stream_read_op *op = srop_from_op( iface );
    *h = NULL;
    EnterCriticalSection( &op->cs );
    if ((*h = op->completed)) IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32_AddRef( *h );
    LeaveCriticalSection( &op->cs );
    return S_OK;
}
static HRESULT WINAPI srop_GetResults( IAsyncOperationWithProgress_IBuffer_UINT32 *iface, IBuffer **res )
{
    struct stream_read_op *op = srop_from_op( iface );
    HRESULT hr;
    if (!res) return E_POINTER;
    *res = NULL;
    EnterCriticalSection( &op->cs );
    if (op->status == Completed)
    {
        if ((*res = op->result)) IBuffer_AddRef( *res );
        hr = S_OK;
    }
    else if (op->status == Error || op->status == Canceled) hr = op->hr;
    else hr = E_ILLEGAL_METHOD_CALL;
    LeaveCriticalSection( &op->cs );
    return hr;
}
static const IAsyncOperationWithProgress_IBuffer_UINT32Vtbl srop_vtbl =
{
    srop_QI, srop_AddRef, srop_Release, srop_GetIids, srop_GetRCN, srop_GetTL,
    srop_put_Progress, srop_get_Progress, srop_put_Completed, srop_get_Completed, srop_GetResults,
};

DEFINE_IINSPECTABLE( srop_info, IAsyncInfo, struct stream_read_op, IAsyncOp_iface )
static HRESULT WINAPI srop_info_get_Id( IAsyncInfo *i, UINT32 *id ) { *id = 1; return S_OK; }
static HRESULT WINAPI srop_info_get_Status( IAsyncInfo *i, AsyncStatus *s )
{ struct stream_read_op *op = impl_from_IAsyncInfo( i ); EnterCriticalSection( &op->cs ); *s = op->status; LeaveCriticalSection( &op->cs ); return S_OK; }
static HRESULT WINAPI srop_info_get_ErrorCode( IAsyncInfo *i, HRESULT *e )
{ struct stream_read_op *op = impl_from_IAsyncInfo( i ); EnterCriticalSection( &op->cs ); *e = op->hr; LeaveCriticalSection( &op->cs ); return S_OK; }
static HRESULT WINAPI srop_info_Cancel( IAsyncInfo *i )
{
    struct stream_read_op *op = impl_from_IAsyncInfo( i );
    EnterCriticalSection( &op->cs );
    if (op->status == Started) { op->canceled = TRUE; op->status = Canceled; op->hr = HRESULT_FROM_WIN32( ERROR_CANCELLED ); }
    LeaveCriticalSection( &op->cs );
    return S_OK;
}
static HRESULT WINAPI srop_info_Close( IAsyncInfo *i ) { return S_OK; }
static const IAsyncInfoVtbl srop_info_vtbl =
{
    srop_info_QueryInterface, srop_info_AddRef, srop_info_Release,
    srop_info_GetIids, srop_info_GetRCN, srop_info_GetTL,
    srop_info_get_Id, srop_info_get_Status, srop_info_get_ErrorCode, srop_info_Cancel, srop_info_Close,
};

static void CALLBACK srop_worker( TP_CALLBACK_INSTANCE *inst, void *ctx, TP_WORK *work )
{
    struct stream_read_op *op = ctx;
    IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 *h = NULL;
    IBuffer *out_buf = NULL;
    AsyncStatus st;
    HRESULT hr = S_OK;

    if (op->mem_ctx)
    {
        struct mem_read_ctx *mc = op->mem_ctx;
        UINT32 cap = 0, to_copy;
        BYTE *dst = NULL;
        IBufferByteAccess *acc = NULL;

        if (SUCCEEDED(IBuffer_get_Capacity( mc->buffer, &cap )) &&
            SUCCEEDED(IBuffer_QueryInterface( mc->buffer, &IID_IBufferByteAccess, (void **)&acc )))
        {
            IBufferByteAccess_Buffer( acc, &dst );
            IBufferByteAccess_Release( acc );
        }
        EnterCriticalSection( &mc->stream->cs );
        if (mc->stream->closed) hr = RO_E_CLOSED;
        else
        {
            to_copy = min( mc->count, cap );
            if (to_copy > mc->stream->len - mc->stream->pos) to_copy = mc->stream->len - mc->stream->pos;
            if (to_copy && dst) memcpy( dst, mc->stream->data + mc->stream->pos, to_copy );
            mc->stream->pos += to_copy;
            IBuffer_put_Length( mc->buffer, to_copy );
            IBuffer_AddRef( (out_buf = mc->buffer) );
        }
        LeaveCriticalSection( &mc->stream->cs );
    }
    else if (op->http_ctx)
    {
        struct winhttp_read_ctx *hc = op->http_ctx;
        UINT32 cap = 0, to_read, total = 0;
        BYTE *dst = NULL;
        IBufferByteAccess *acc = NULL;
        HINTERNET hreq;

        if (FAILED(hr = IBuffer_get_Capacity( hc->buffer, &cap )) ||
            FAILED(hr = IBuffer_QueryInterface( hc->buffer, &IID_IBufferByteAccess, (void **)&acc )))
            goto finish;
        hr = IBufferByteAccess_Buffer( acc, &dst );
        IBufferByteAccess_Release( acc );
        if (FAILED(hr)) goto finish;

        EnterCriticalSection( &hc->stream->cs );
        hreq = hc->stream->closed ? NULL : hc->stream->hrequest;
        LeaveCriticalSection( &hc->stream->cs );
        if (!hreq) { hr = RO_E_CLOSED; goto finish; }

        to_read = min( hc->count, cap );
        while (total < to_read)
        {
            DWORD got = 0;
            if (!WinHttpReadData( hreq, dst + total, to_read - total, &got ))
            {
                DWORD err = GetLastError();
                if (err == ERROR_WINHTTP_OPERATION_CANCELLED) hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
                else hr = http_hr_from_win32( err );
                break;
            }
            if (!got) break;
            total += got;
            if (hc->options & InputStreamOptions_Partial) break;
        }
        if (SUCCEEDED(hr))
        {
            IBuffer_put_Length( hc->buffer, total );
            IBuffer_AddRef( (out_buf = hc->buffer) );
        }
    }

finish:
    EnterCriticalSection( &op->cs );
    if (op->canceled)
    {
        if (out_buf) IBuffer_Release( out_buf );
        op->status = Canceled;
        op->hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
    }
    else
    {
        op->hr = hr;
        if (SUCCEEDED(hr)) { op->result = out_buf; op->status = Completed; }
        else { if (out_buf) IBuffer_Release( out_buf ); op->status = Error; }
    }
    st = op->status;
    if ((h = op->completed)) op->completed = NULL;
    LeaveCriticalSection( &op->cs );

    if (h)
    {
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32_Invoke( h, &op->IAsyncOp_iface, st );
        IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32_Release( h );
    }
    srop_Release( &op->IAsyncOp_iface );
}

static HRESULT srop_start( struct stream_read_op *op, IAsyncOperationWithProgress_IBuffer_UINT32 **out )
{
    op->IAsyncOp_iface.lpVtbl = &srop_vtbl;
    op->IAsyncInfo_iface.lpVtbl = &srop_info_vtbl;
    op->ref = 1;
    op->status = Started;
    InitializeCriticalSectionEx( &op->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    if (!(op->work = CreateThreadpoolWork( srop_worker, op, NULL )))
    {
        HRESULT hr = HRESULT_FROM_WIN32( GetLastError() );
        DeleteCriticalSection( &op->cs );
        return hr;
    }
    srop_AddRef( &op->IAsyncOp_iface );
    SubmitThreadpoolWork( op->work );
    *out = &op->IAsyncOp_iface;
    return S_OK;
}

/* Memory input stream methods */
static inline struct mem_input_stream *mis_from_IInputStream( IInputStream *i )
{ return CONTAINING_RECORD( i, struct mem_input_stream, IInputStream_iface ); }
static HRESULT WINAPI mis_QI( IInputStream *i, REFIID iid, void **out )
{
    struct mem_input_stream *s = mis_from_IInputStream( i );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInputStream ))
        *out = &s->IInputStream_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &s->IClosable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI mis_AddRef( IInputStream *i ) { return InterlockedIncrement( &mis_from_IInputStream( i )->ref ); }
static ULONG WINAPI mis_Release( IInputStream *i )
{
    struct mem_input_stream *s = mis_from_IInputStream( i );
    ULONG ref = InterlockedDecrement( &s->ref );
    if (!ref) { free( s->data ); DeleteCriticalSection( &s->cs ); free( s ); }
    return ref;
}
static HRESULT WINAPI mis_GetIids( IInputStream *i, ULONG *c, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IInputStream; l[1] = IID_IClosable; *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI mis_GetRCN( IInputStream *i, HSTRING *n )
{ return create_hstring_literal( L"Windows.Storage.Streams.IInputStream", n ); }
static HRESULT WINAPI mis_GetTL( IInputStream *i, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI mis_ReadAsync( IInputStream *i, IBuffer *buf, UINT32 count, InputStreamOptions opts,
                                     IAsyncOperationWithProgress_IBuffer_UINT32 **out )
{
    struct mem_input_stream *s = mis_from_IInputStream( i );
    struct stream_read_op *op;
    struct mem_read_ctx *ctx;
    HRESULT hr;
    if (!buf || !out) return E_POINTER;
    *out = NULL;
    if (!(op = calloc( 1, sizeof(*op) ))) return E_OUTOFMEMORY;
    if (!(ctx = calloc( 1, sizeof(*ctx) ))) { free( op ); return E_OUTOFMEMORY; }
    ctx->stream = s; mis_AddRef( i );
    ctx->buffer = buf; IBuffer_AddRef( buf );
    ctx->count = count; ctx->options = opts;
    op->mem_ctx = ctx;
    if (FAILED(hr = srop_start( op, out ))) { free_mem_read_ctx( ctx ); free( op ); }
    return hr;
}
static const IInputStreamVtbl mis_vtbl =
{ mis_QI, mis_AddRef, mis_Release, mis_GetIids, mis_GetRCN, mis_GetTL, mis_ReadAsync };
DEFINE_IINSPECTABLE( mis_close, IClosable, struct mem_input_stream, IInputStream_iface )
static HRESULT WINAPI mis_close_Close( IClosable *i )
{
    struct mem_input_stream *s = impl_from_IClosable( i );
    EnterCriticalSection( &s->cs ); s->closed = TRUE; LeaveCriticalSection( &s->cs );
    return S_OK;
}
static const IClosableVtbl mis_close_vtbl =
{ mis_close_QueryInterface, mis_close_AddRef, mis_close_Release, mis_close_GetIids, mis_close_GetRuntimeClassName, mis_close_GetTrustLevel, mis_close_Close };

static HRESULT mem_input_stream_create( const BYTE *data, UINT32 len, IInputStream **out )
{
    struct mem_input_stream *s;
    if (!(s = calloc( 1, sizeof(*s) ))) return E_OUTOFMEMORY;
    s->IInputStream_iface.lpVtbl = &mis_vtbl;
    s->IClosable_iface.lpVtbl = &mis_close_vtbl;
    s->ref = 1;
    InitializeCriticalSectionEx( &s->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    if (len)
    {
        if (!(s->data = malloc( len ))) { DeleteCriticalSection( &s->cs ); free( s ); return E_OUTOFMEMORY; }
        memcpy( s->data, data, len );
        s->len = len;
    }
    *out = &s->IInputStream_iface;
    return S_OK;
}

/* WinHTTP input stream methods */
static inline struct winhttp_input_stream *wis_from_IInputStream( IInputStream *i )
{ return CONTAINING_RECORD( i, struct winhttp_input_stream, IInputStream_iface ); }
static HRESULT WINAPI wis_QI( IInputStream *i, REFIID iid, void **out )
{
    struct winhttp_input_stream *s = wis_from_IInputStream( i );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInputStream ))
        *out = &s->IInputStream_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &s->IClosable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI wis_AddRef( IInputStream *i ) { return InterlockedIncrement( &wis_from_IInputStream( i )->ref ); }
static void wis_close_handles( struct winhttp_input_stream *s )
{
    HINTERNET hreq, hconn, hses;
    EnterCriticalSection( &s->cs );
    s->closed = TRUE;
    hreq = s->hrequest; s->hrequest = NULL;
    hconn = s->hconnect; s->hconnect = NULL;
    hses = s->hsession; s->hsession = NULL;
    LeaveCriticalSection( &s->cs );
    if (hreq) WinHttpCloseHandle( hreq );
    if (hconn) WinHttpCloseHandle( hconn );
    if (hses) WinHttpCloseHandle( hses );
}
static ULONG WINAPI wis_Release( IInputStream *i )
{
    struct winhttp_input_stream *s = wis_from_IInputStream( i );
    ULONG ref = InterlockedDecrement( &s->ref );
    if (!ref) { wis_close_handles( s ); DeleteCriticalSection( &s->cs ); free( s ); }
    return ref;
}
static HRESULT WINAPI wis_GetIids( IInputStream *i, ULONG *c, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IInputStream; l[1] = IID_IClosable; *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI wis_GetRCN( IInputStream *i, HSTRING *n )
{ return create_hstring_literal( L"Windows.Web.Http.HttpResponseInputStream", n ); }
static HRESULT WINAPI wis_GetTL( IInputStream *i, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI wis_ReadAsync( IInputStream *i, IBuffer *buf, UINT32 count, InputStreamOptions opts,
                                     IAsyncOperationWithProgress_IBuffer_UINT32 **out )
{
    struct winhttp_input_stream *s = wis_from_IInputStream( i );
    struct stream_read_op *op;
    struct winhttp_read_ctx *ctx;
    HRESULT hr;
    if (!buf || !out) return E_POINTER;
    *out = NULL;
    if (!(op = calloc( 1, sizeof(*op) ))) return E_OUTOFMEMORY;
    if (!(ctx = calloc( 1, sizeof(*ctx) ))) { free( op ); return E_OUTOFMEMORY; }
    ctx->stream = s; wis_AddRef( i );
    ctx->buffer = buf; IBuffer_AddRef( buf );
    ctx->count = count; ctx->options = opts;
    op->http_ctx = ctx;
    if (FAILED(hr = srop_start( op, out )))
    {
        wis_Release( i ); IBuffer_Release( buf ); free( ctx ); free( op );
    }
    return hr;
}
static const IInputStreamVtbl wis_vtbl =
{ wis_QI, wis_AddRef, wis_Release, wis_GetIids, wis_GetRCN, wis_GetTL, wis_ReadAsync };
DEFINE_IINSPECTABLE( wis_close, IClosable, struct winhttp_input_stream, IInputStream_iface )
static HRESULT WINAPI wis_close_Close( IClosable *i )
{
    wis_close_handles( impl_from_IClosable( i ) );
    return S_OK;
}
static const IClosableVtbl wis_close_vtbl =
{ wis_close_QueryInterface, wis_close_AddRef, wis_close_Release, wis_close_GetIids, wis_close_GetRuntimeClassName, wis_close_GetTrustLevel, wis_close_Close };

/* ---- Shared IHttpContent implementation ---- */

enum content_kind
{
    CONTENT_BYTES,
    CONTENT_STREAM,
    CONTENT_WINHTTP,
};

struct http_content
{
    IHttpContent IHttpContent_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    const WCHAR *class_name;
    enum content_kind kind;
    IHttpContentHeaderCollection *headers;
    BOOL closed;
    BOOL buffered;
    BYTE *data;
    UINT32 len;
    IInputStream *src_stream;
    HINTERNET hsession;
    HINTERNET hconnect;
    HINTERNET hrequest;
};

static inline struct http_content *hc_from_IHttpContent( IHttpContent *iface )
{
    return CONTAINING_RECORD( iface, struct http_content, IHttpContent_iface );
}

static HRESULT content_ensure_buffered( struct http_content *c )
{
    BYTE *buf = NULL;
    UINT32 len = 0, cap = 0;
    HRESULT hr = S_OK;

    EnterCriticalSection( &c->cs );
    if (c->closed) { LeaveCriticalSection( &c->cs ); return RO_E_CLOSED; }
    if (c->buffered) { LeaveCriticalSection( &c->cs ); return S_OK; }

    if (c->kind == CONTENT_STREAM)
    {
        IInputStream *src = c->src_stream;
        if (src) IInputStream_AddRef( src );
        LeaveCriticalSection( &c->cs );
        hr = read_all_from_input_stream( src, &buf, &len );
        if (src) IInputStream_Release( src );
    }
    else if (c->kind == CONTENT_WINHTTP)
    {
        HINTERNET hreq = c->hrequest;
        LeaveCriticalSection( &c->cs );
        if (!hreq) return S_OK;
        for (;;)
        {
            BYTE tmp[16384];
            DWORD got = 0;
            if (!WinHttpReadData( hreq, tmp, sizeof(tmp), &got ))
            {
                hr = http_hr_from_win32( GetLastError() );
                break;
            }
            if (!got) break;
            if (len + got > cap)
            {
                UINT32 ncap = (cap ? cap : 4096) * 2;
                BYTE *n;
                while (ncap < len + got) ncap *= 2;
                if (!(n = realloc( buf, ncap ))) { hr = E_OUTOFMEMORY; break; }
                buf = n; cap = ncap;
            }
            memcpy( buf + len, tmp, got );
            len += got;
        }
    }
    else
    {
        LeaveCriticalSection( &c->cs );
        return S_OK;
    }

    if (FAILED(hr)) { free( buf ); return hr; }

    EnterCriticalSection( &c->cs );
    if (!c->buffered)
    {
        c->data = buf;
        c->len = len;
        c->buffered = TRUE;
        buf = NULL;
    }
    if (c->kind == CONTENT_WINHTTP)
    {
        HINTERNET hrq = c->hrequest, hcn = c->hconnect, hse = c->hsession;
        c->hrequest = c->hconnect = c->hsession = NULL;
        LeaveCriticalSection( &c->cs );
        if (hrq) WinHttpCloseHandle( hrq );
        if (hcn) WinHttpCloseHandle( hcn );
        if (hse) WinHttpCloseHandle( hse );
    }
    else LeaveCriticalSection( &c->cs );
    free( buf );
    return S_OK;
}

static HRESULT content_decode_string( struct http_content *c, HSTRING *out )
{
    IHttpMediaTypeHeaderValue *ct = NULL;
    WCHAR *cs_str = NULL;
    UINT32 wlen = 0;
    WCHAR *ws = NULL;
    HRESULT hr = S_OK;

    if (SUCCEEDED(IHttpContentHeaderCollection_get_ContentType( c->headers, &ct )) && ct)
    {
        HSTRING hcs = NULL;
        if (SUCCEEDED(IHttpMediaTypeHeaderValue_get_CharSet( ct, &hcs )) && hcs)
        {
            wcsdup_hstring( hcs, &cs_str );
            WindowsDeleteString( hcs );
        }
        IHttpMediaTypeHeaderValue_Release( ct );
    }

    EnterCriticalSection( &c->cs );
    if (!c->len)
    {
        LeaveCriticalSection( &c->cs );
        free( cs_str );
        return WindowsCreateString( L"", 0, out );
    }
    if (cs_str && (!wcsicmp( cs_str, L"utf-16" ) || !wcsicmp( cs_str, L"utf-16le" ) || !wcsicmp( cs_str, L"unicode" )))
    {
        UINT32 count = c->len / 2;
        hr = WindowsCreateString( (const WCHAR *)c->data, count, out );
        LeaveCriticalSection( &c->cs );
        free( cs_str );
        return hr;
    }
    if (cs_str && !wcsicmp( cs_str, L"utf-16be" ))
    {
        UINT32 count = c->len / 2, i;
        if (!(ws = malloc( (count + 1) * sizeof(WCHAR) ))) hr = E_OUTOFMEMORY;
        else
        {
            for (i = 0; i < count; i++)
                ws[i] = ((WCHAR)c->data[i * 2] << 8) | c->data[i * 2 + 1];
            ws[count] = 0;
            wlen = count;
        }
    }
    else
    {
        ws = utf8_to_wstr( (const char *)c->data, c->len, &wlen );
        if (!ws) hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection( &c->cs );
    free( cs_str );
    if (SUCCEEDED(hr)) hr = WindowsCreateString( ws, wlen, out );
    free( ws );
    return hr;
}

struct content_op_ctx
{
    struct http_content *content;
    IOutputStream *out_stream;
};

static void free_content_op_ctx( void *p )
{
    struct content_op_ctx *ctx = p;
    IHttpContent_Release( &ctx->content->IHttpContent_iface );
    if (ctx->out_stream) IOutputStream_Release( ctx->out_stream );
    free( ctx );
}

static HRESULT work_buffer_all( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    HRESULT hr = content_ensure_buffered( ctx->content );
    if (SUCCEEDED(hr))
    {
        *u64 = ctx->content->len;
        http_async_op_report_u64_progress( op, *u64 );
    }
    return hr;
}

static HRESULT work_read_buffer( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    IBuffer *buf = NULL;
    HRESULT hr = content_ensure_buffered( ctx->content );
    if (SUCCEEDED(hr))
    {
        EnterCriticalSection( &ctx->content->cs );
        hr = create_buffer_from_bytes( ctx->content->data, ctx->content->len, &buf );
        LeaveCriticalSection( &ctx->content->cs );
        if (SUCCEEDED(hr)) { *obj = (IUnknown *)buf; http_async_op_report_u64_progress( op, ctx->content->len ); }
    }
    return hr;
}

static HRESULT work_read_stream( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    struct http_content *c = ctx->content;
    IInputStream *stream = NULL;
    HRESULT hr = S_OK;

    EnterCriticalSection( &c->cs );
    if (c->closed) hr = RO_E_CLOSED;
    else if (c->buffered || c->kind == CONTENT_BYTES)
        hr = mem_input_stream_create( c->data, c->len, &stream );
    else if (c->kind == CONTENT_STREAM)
    {
        if ((stream = c->src_stream)) IInputStream_AddRef( stream );
        else hr = mem_input_stream_create( NULL, 0, &stream );
    }
    else if (c->kind == CONTENT_WINHTTP)
    {
        struct winhttp_input_stream *wis = calloc( 1, sizeof(*wis) );
        if (!wis) hr = E_OUTOFMEMORY;
        else
        {
            wis->IInputStream_iface.lpVtbl = &wis_vtbl;
            wis->IClosable_iface.lpVtbl = &wis_close_vtbl;
            wis->ref = 1;
            InitializeCriticalSectionEx( &wis->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
            wis->hsession = c->hsession; c->hsession = NULL;
            wis->hconnect = c->hconnect; c->hconnect = NULL;
            wis->hrequest = c->hrequest; c->hrequest = NULL;
            stream = &wis->IInputStream_iface;
        }
    }
    LeaveCriticalSection( &c->cs );
    if (SUCCEEDED(hr)) *obj = (IUnknown *)stream;
    return hr;
}

static HRESULT work_read_string( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    HRESULT hr = content_ensure_buffered( ctx->content );
    if (SUCCEEDED(hr)) hr = content_decode_string( ctx->content, str );
    return hr;
}

static HRESULT work_write_stream( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    HRESULT hr = content_ensure_buffered( ctx->content );
    if (SUCCEEDED(hr))
    {
        hr = write_bytes_to_output_stream( ctx->out_stream, ctx->content->data, ctx->content->len, op );
        if (SUCCEEDED(hr)) *u64 = ctx->content->len;
    }
    return hr;
}

static struct content_op_ctx *make_content_ctx( struct http_content *c, IOutputStream *os )
{
    struct content_op_ctx *ctx = calloc( 1, sizeof(*ctx) );
    if (!ctx) return NULL;
    ctx->content = c;
    IHttpContent_AddRef( &c->IHttpContent_iface );
    if ((ctx->out_stream = os)) IOutputStream_AddRef( os );
    return ctx;
}

static HRESULT WINAPI hc_QueryInterface( IHttpContent *iface, REFIID iid, void **out )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpContent ))
        *out = &c->IHttpContent_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &c->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &c->IStringable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI hc_AddRef( IHttpContent *iface ) { return InterlockedIncrement( &hc_from_IHttpContent( iface )->ref ); }
static void hc_close_internal( struct http_content *c )
{
    HINTERNET hrq, hcn, hse;
    IInputStream *src;
    EnterCriticalSection( &c->cs );
    c->closed = TRUE;
    hrq = c->hrequest; c->hrequest = NULL;
    hcn = c->hconnect; c->hconnect = NULL;
    hse = c->hsession; c->hsession = NULL;
    src = c->src_stream; c->src_stream = NULL;
    LeaveCriticalSection( &c->cs );
    if (hrq) WinHttpCloseHandle( hrq );
    if (hcn) WinHttpCloseHandle( hcn );
    if (hse) WinHttpCloseHandle( hse );
    if (src) IInputStream_Release( src );
}
static ULONG WINAPI hc_Release( IHttpContent *iface )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    ULONG ref = InterlockedDecrement( &c->ref );
    if (!ref)
    {
        hc_close_internal( c );
        if (c->headers) IHttpContentHeaderCollection_Release( c->headers );
        free( c->data );
        DeleteCriticalSection( &c->cs );
        free( c );
    }
    return ref;
}
static HRESULT WINAPI hc_GetIids( IHttpContent *iface, ULONG *cnt, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( 3 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IHttpContent; l[1] = IID_IClosable; l[2] = IID_IStringable;
    *cnt = 3; *iids = l; return S_OK;
}
static HRESULT WINAPI hc_GetRCN( IHttpContent *iface, HSTRING *n )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    return WindowsCreateString( c->class_name, wcslen( c->class_name ), n );
}
static HRESULT WINAPI hc_GetTL( IHttpContent *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hc_get_Headers( IHttpContent *iface, IHttpContentHeaderCollection **v )
{
    if (!v) return E_POINTER;
    IHttpContentHeaderCollection_AddRef( (*v = hc_from_IHttpContent( iface )->headers) );
    return S_OK;
}
static HRESULT WINAPI hc_BufferAllAsync( IHttpContent *iface, IAsyncOperationWithProgress_UINT64_UINT64 **op )
{
    struct content_op_ctx *ctx = make_content_ctx( hc_from_IHttpContent( iface ), NULL );
    if (!ctx) return E_OUTOFMEMORY;
    return async_content_u64_create( work_buffer_all, NULL, ctx, free_content_op_ctx, op );
}
static HRESULT WINAPI hc_ReadAsBufferAsync( IHttpContent *iface, IAsyncOperationWithProgress_IBuffer_UINT64 **op )
{
    struct content_op_ctx *ctx = make_content_ctx( hc_from_IHttpContent( iface ), NULL );
    if (!ctx) return E_OUTOFMEMORY;
    return async_content_buffer_create( work_read_buffer, NULL, ctx, free_content_op_ctx, op );
}
static HRESULT WINAPI hc_ReadAsInputStreamAsync( IHttpContent *iface, IAsyncOperationWithProgress_IInputStream_UINT64 **op )
{
    struct content_op_ctx *ctx = make_content_ctx( hc_from_IHttpContent( iface ), NULL );
    if (!ctx) return E_OUTOFMEMORY;
    return async_content_stream_create( work_read_stream, NULL, ctx, free_content_op_ctx, op );
}
static HRESULT WINAPI hc_ReadAsStringAsync( IHttpContent *iface, IAsyncOperationWithProgress_HSTRING_UINT64 **op )
{
    struct content_op_ctx *ctx = make_content_ctx( hc_from_IHttpContent( iface ), NULL );
    if (!ctx) return E_OUTOFMEMORY;
    return async_content_string_create( work_read_string, NULL, ctx, free_content_op_ctx, op );
}
static HRESULT WINAPI hc_TryComputeLength( IHttpContent *iface, UINT64 *length, boolean *succeeded )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    if (!length || !succeeded) return E_POINTER;
    *length = 0; *succeeded = FALSE;
    EnterCriticalSection( &c->cs );
    if (c->buffered || c->kind == CONTENT_BYTES)
    {
        *length = c->len;
        *succeeded = TRUE;
        LeaveCriticalSection( &c->cs );
        return S_OK;
    }
    LeaveCriticalSection( &c->cs );
    {
        IReference_UINT64 *ref = NULL;
        if (SUCCEEDED(IHttpContentHeaderCollection_get_ContentLength( c->headers, &ref )) && ref)
        {
            if (SUCCEEDED(IReference_UINT64_get_Value( ref, length ))) *succeeded = TRUE;
            IReference_UINT64_Release( ref );
        }
    }
    return S_OK;
}
static HRESULT WINAPI hc_WriteToStreamAsync( IHttpContent *iface, IOutputStream *os,
                                             IAsyncOperationWithProgress_UINT64_UINT64 **op )
{
    struct content_op_ctx *ctx;
    if (!os || !op) return E_INVALIDARG;
    if (!(ctx = make_content_ctx( hc_from_IHttpContent( iface ), os ))) return E_OUTOFMEMORY;
    return async_content_u64_create( work_write_stream, NULL, ctx, free_content_op_ctx, op );
}

static const IHttpContentVtbl hc_vtbl =
{
    hc_QueryInterface, hc_AddRef, hc_Release, hc_GetIids, hc_GetRCN, hc_GetTL,
    hc_get_Headers, hc_BufferAllAsync, hc_ReadAsBufferAsync, hc_ReadAsInputStreamAsync,
    hc_ReadAsStringAsync, hc_TryComputeLength, hc_WriteToStreamAsync,
};

DEFINE_IINSPECTABLE( hc_close, IClosable, struct http_content, IHttpContent_iface )
static HRESULT WINAPI hc_close_Close( IClosable *i )
{
    hc_close_internal( impl_from_IClosable( i ) );
    return S_OK;
}
static const IClosableVtbl hc_close_vtbl =
{ hc_close_QueryInterface, hc_close_AddRef, hc_close_Release, hc_close_GetIids, hc_close_GetRuntimeClassName, hc_close_GetTrustLevel, hc_close_Close };

DEFINE_IINSPECTABLE( hc_str, IStringable, struct http_content, IHttpContent_iface )
static HRESULT WINAPI hc_str_ToString( IStringable *i, HSTRING *out )
{
    struct http_content *c = impl_from_IStringable( i );
    if (!out) return E_POINTER;
    if (c->buffered || c->kind == CONTENT_BYTES) return content_decode_string( c, out );
    return WindowsCreateString( c->class_name, wcslen( c->class_name ), out );
}
static const IStringableVtbl hc_str_vtbl =
{ hc_str_QueryInterface, hc_str_AddRef, hc_str_Release, hc_str_GetIids, hc_str_GetRuntimeClassName, hc_str_GetTrustLevel, hc_str_ToString };

static HRESULT content_alloc( const WCHAR *class_name, enum content_kind kind, struct http_content **out )
{
    struct http_content *c;
    HRESULT hr;
    if (!(c = calloc( 1, sizeof(*c) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = content_headers_create( &c->headers ))) { free( c ); return hr; }
    c->IHttpContent_iface.lpVtbl = &hc_vtbl;
    c->IClosable_iface.lpVtbl = &hc_close_vtbl;
    c->IStringable_iface.lpVtbl = &hc_str_vtbl;
    c->ref = 1;
    c->class_name = class_name;
    c->kind = kind;
    InitializeCriticalSectionEx( &c->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    *out = c;
    return S_OK;
}

static void set_content_type_raw( IHttpContentHeaderCollection *headers, const WCHAR *ct_str )
{
    IHttpMediaTypeHeaderValue *mt = NULL;
    HSTRING h;
    if (SUCCEEDED(WindowsCreateString( ct_str, wcslen( ct_str ), &h )))
    {
        if (SUCCEEDED(header_media_type_parse( h, &mt )))
        {
            IHttpContentHeaderCollection_put_ContentType( headers, mt );
            IHttpMediaTypeHeaderValue_Release( mt );
        }
        WindowsDeleteString( h );
    }
}

/* ---- HttpStringContent ---- */

HRESULT http_string_content_create( HSTRING content, UnicodeEncoding encoding, HSTRING media_type, IHttpContent **out )
{
    struct http_content *c;
    const WCHAR *raw, *mt_raw, *charset = L"UTF-8";
    UINT32 wlen = 0, blen = 0;
    BYTE *bytes = NULL;
    WCHAR ct_buf[256];
    HRESULT hr;

    *out = NULL;
    raw = WindowsGetStringRawBuffer( content, &wlen );
    if (encoding == UnicodeEncoding_Utf8)
    {
        bytes = (BYTE *)wstr_to_utf8( raw ? raw : L"", wlen, &blen );
        if (!bytes) return E_OUTOFMEMORY;
        charset = L"UTF-8";
    }
    else if (encoding == UnicodeEncoding_Utf16LE)
    {
        blen = wlen * 2;
        if (blen)
        {
            if (!(bytes = malloc( blen ))) return E_OUTOFMEMORY;
            memcpy( bytes, raw, blen );
        }
        charset = L"utf-16";
    }
    else if (encoding == UnicodeEncoding_Utf16BE)
    {
        UINT32 i;
        blen = wlen * 2;
        if (blen)
        {
            if (!(bytes = malloc( blen ))) return E_OUTOFMEMORY;
            for (i = 0; i < wlen; i++)
            {
                bytes[i * 2] = (BYTE)(raw[i] >> 8);
                bytes[i * 2 + 1] = (BYTE)(raw[i] & 0xff);
            }
        }
        charset = L"utf-16BE";
    }
    else return E_INVALIDARG;

    if (FAILED(hr = content_alloc( RuntimeClass_Windows_Web_Http_HttpStringContent, CONTENT_BYTES, &c )))
    { free( bytes ); return hr; }
    c->data = bytes;
    c->len = blen;
    c->buffered = TRUE;

    mt_raw = WindowsGetStringRawBuffer( media_type, NULL );
    if (!mt_raw || !*mt_raw) mt_raw = L"text/plain";
    swprintf( ct_buf, ARRAY_SIZE(ct_buf), L"%s; charset=%s", mt_raw, charset );
    set_content_type_raw( c->headers, ct_buf );

    *out = &c->IHttpContent_iface;
    return S_OK;
}

static HRESULT WINAPI strc_fac_Str( IHttpStringContentFactory *f, HSTRING s, IHttpStringContent **v )
{ return http_string_content_create( s, UnicodeEncoding_Utf8, NULL, (IHttpContent **)v ); }
static HRESULT WINAPI strc_fac_Enc( IHttpStringContentFactory *f, HSTRING s, UnicodeEncoding e, IHttpStringContent **v )
{ return http_string_content_create( s, e, NULL, (IHttpContent **)v ); }
static HRESULT WINAPI strc_fac_EncMt( IHttpStringContentFactory *f, HSTRING s, UnicodeEncoding e, HSTRING mt, IHttpStringContent **v )
{ return http_string_content_create( s, e, mt, (IHttpContent **)v ); }
DEFINE_STATICS_IINSPECTABLE( strc_fac, IHttpStringContentFactory )
static const IHttpStringContentFactoryVtbl strc_fac_vtbl =
{ strc_fac_QueryInterface, strc_fac_AddRef, strc_fac_Release, strc_fac_GetIids, strc_fac_GetRuntimeClassName, strc_fac_GetTrustLevel,
  strc_fac_Str, strc_fac_Enc, strc_fac_EncMt };
static struct static_factory strc_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpStringContent, NULL, 1,
  { { &IID_IHttpStringContentFactory, { &strc_fac_vtbl, &strc_sf } } } };
IActivationFactory *http_string_content_factory = &strc_sf.IActivationFactory_iface;

/* ---- HttpBufferContent ---- */

HRESULT http_buffer_content_create( IBuffer *buffer, UINT32 offset, UINT32 count, BOOL use_range, IHttpContent **out )
{
    struct http_content *c;
    BYTE *src = NULL;
    UINT32 slen = 0;
    HRESULT hr;

    *out = NULL;
    if (!buffer) return E_INVALIDARG;
    if (FAILED(hr = get_buffer_bytes( buffer, &src, &slen ))) return hr;
    if (use_range)
    {
        if (offset > slen || count > slen - offset) return E_INVALIDARG;
    }
    else { offset = 0; count = slen; }

    if (FAILED(hr = content_alloc( RuntimeClass_Windows_Web_Http_HttpBufferContent, CONTENT_BYTES, &c ))) return hr;
    if (count)
    {
        if (!(c->data = malloc( count ))) { IHttpContent_Release( &c->IHttpContent_iface ); return E_OUTOFMEMORY; }
        memcpy( c->data, src + offset, count );
        c->len = count;
    }
    c->buffered = TRUE;
    *out = &c->IHttpContent_iface;
    return S_OK;
}

static HRESULT WINAPI bufc_fac_Buf( IHttpBufferContentFactory *f, IBuffer *b, IHttpBufferContent **v )
{ return http_buffer_content_create( b, 0, 0, FALSE, (IHttpContent **)v ); }
static HRESULT WINAPI bufc_fac_Off( IHttpBufferContentFactory *f, IBuffer *b, UINT32 o, UINT32 c, IHttpBufferContent **v )
{ return http_buffer_content_create( b, o, c, TRUE, (IHttpContent **)v ); }
DEFINE_STATICS_IINSPECTABLE( bufc_fac, IHttpBufferContentFactory )
static const IHttpBufferContentFactoryVtbl bufc_fac_vtbl =
{ bufc_fac_QueryInterface, bufc_fac_AddRef, bufc_fac_Release, bufc_fac_GetIids, bufc_fac_GetRuntimeClassName, bufc_fac_GetTrustLevel,
  bufc_fac_Buf, bufc_fac_Off };
static struct static_factory bufc_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpBufferContent, NULL, 1,
  { { &IID_IHttpBufferContentFactory, { &bufc_fac_vtbl, &bufc_sf } } } };
IActivationFactory *http_buffer_content_factory = &bufc_sf.IActivationFactory_iface;

/* ---- HttpStreamContent ---- */

HRESULT http_stream_content_create( IInputStream *stream, IHttpContent **out )
{
    struct http_content *c;
    HRESULT hr;
    *out = NULL;
    if (!stream) return E_INVALIDARG;
    if (FAILED(hr = content_alloc( RuntimeClass_Windows_Web_Http_HttpStreamContent, CONTENT_STREAM, &c ))) return hr;
    IInputStream_AddRef( (c->src_stream = stream) );
    *out = &c->IHttpContent_iface;
    return S_OK;
}

static HRESULT WINAPI strmc_fac_Create( IHttpStreamContentFactory *f, IInputStream *s, IHttpStreamContent **v )
{ return http_stream_content_create( s, (IHttpContent **)v ); }
DEFINE_STATICS_IINSPECTABLE( strmc_fac, IHttpStreamContentFactory )
static const IHttpStreamContentFactoryVtbl strmc_fac_vtbl =
{ strmc_fac_QueryInterface, strmc_fac_AddRef, strmc_fac_Release, strmc_fac_GetIids, strmc_fac_GetRuntimeClassName, strmc_fac_GetTrustLevel,
  strmc_fac_Create };
static struct static_factory strmc_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpStreamContent, NULL, 1,
  { { &IID_IHttpStreamContentFactory, { &strmc_fac_vtbl, &strmc_sf } } } };
IActivationFactory *http_stream_content_factory = &strmc_sf.IActivationFactory_iface;

/* ---- HttpFormUrlEncodedContent ---- */

static HRESULT url_encode_append( BYTE **buf, UINT32 *len, UINT32 *cap, const char *s, UINT32 slen )
{
    static const char hex[] = "0123456789ABCDEF";
    UINT32 i;
    for (i = 0; i < slen; i++)
    {
        unsigned char ch = (unsigned char)s[i];
        char enc[3];
        UINT32 elen;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '*')
        { enc[0] = (char)ch; elen = 1; }
        else if (ch == ' ') { enc[0] = '+'; elen = 1; }
        else { enc[0] = '%'; enc[1] = hex[ch >> 4]; enc[2] = hex[ch & 0xf]; elen = 3; }
        if (*len + elen + 1 > *cap)
        {
            UINT32 ncap = (*cap ? *cap : 64) * 2;
            BYTE *tmp;
            while (ncap < *len + elen + 1) ncap *= 2;
            if (!(tmp = realloc( *buf, ncap ))) return E_OUTOFMEMORY;
            *buf = tmp; *cap = ncap;
        }
        memcpy( *buf + *len, enc, elen );
        *len += elen;
    }
    return S_OK;
}

HRESULT http_form_content_create( IIterable_IKeyValuePair_HSTRING_HSTRING *items, IHttpContent **out )
{
    IIterator_IKeyValuePair_HSTRING_HSTRING *it = NULL;
    struct http_content *c;
    BYTE *data = NULL;
    UINT32 len = 0, cap = 0;
    boolean has = FALSE;
    BOOL first = TRUE;
    HRESULT hr;

    *out = NULL;
    if (!items) return E_INVALIDARG;
    if (FAILED(hr = IIterable_IKeyValuePair_HSTRING_HSTRING_First( items, &it ))) return hr;
    if (SUCCEEDED(hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( it, &has )))
    {
        while (has)
        {
            IKeyValuePair_HSTRING_HSTRING *pair = NULL;
            HSTRING hk = NULL, hv = NULL;
            UINT32 klen = 0, vlen = 0, ku8len = 0, vu8len = 0;
            char *ku8 = NULL, *vu8 = NULL;

            if (FAILED(hr = IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( it, &pair ))) break;
            IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &hk );
            IKeyValuePair_HSTRING_HSTRING_get_Value( pair, &hv );
            IKeyValuePair_HSTRING_HSTRING_Release( pair );

            if (!first)
            {
                if (len + 2 > cap)
                {
                    UINT32 ncap = (cap ? cap : 64) * 2;
                    BYTE *tmp = realloc( data, ncap );
                    if (!tmp) { hr = E_OUTOFMEMORY; WindowsDeleteString( hk ); WindowsDeleteString( hv ); break; }
                    data = tmp; cap = ncap;
                }
                data[len++] = '&';
            }
            first = FALSE;

            ku8 = wstr_to_utf8( WindowsGetStringRawBuffer( hk, &klen ), klen, &ku8len );
            vu8 = wstr_to_utf8( WindowsGetStringRawBuffer( hv, &vlen ), vlen, &vu8len );
            WindowsDeleteString( hk );
            WindowsDeleteString( hv );
            if (ku8 && vu8)
            {
                hr = url_encode_append( &data, &len, &cap, ku8, ku8len );
                if (SUCCEEDED(hr))
                {
                    if (len + 2 > cap)
                    {
                        UINT32 ncap = (cap ? cap : 64) * 2;
                        BYTE *tmp = realloc( data, ncap );
                        if (!tmp) hr = E_OUTOFMEMORY;
                        else { data = tmp; cap = ncap; }
                    }
                    if (SUCCEEDED(hr)) data[len++] = '=';
                }
                if (SUCCEEDED(hr)) hr = url_encode_append( &data, &len, &cap, vu8, vu8len );
            }
            else hr = E_OUTOFMEMORY;
            free( ku8 ); free( vu8 );
            if (FAILED(hr)) break;
            if (FAILED(hr = IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( it, &has ))) break;
        }
    }
    IIterator_IKeyValuePair_HSTRING_HSTRING_Release( it );
    if (FAILED(hr)) { free( data ); return hr; }

    if (FAILED(hr = content_alloc( RuntimeClass_Windows_Web_Http_HttpFormUrlEncodedContent, CONTENT_BYTES, &c )))
    { free( data ); return hr; }
    c->data = data;
    c->len = len;
    c->buffered = TRUE;
    set_content_type_raw( c->headers, L"application/x-www-form-urlencoded" );
    *out = &c->IHttpContent_iface;
    return S_OK;
}

static HRESULT WINAPI formc_fac_Create( IHttpFormUrlEncodedContentFactory *f,
                                        IIterable_IKeyValuePair_HSTRING_HSTRING *items,
                                        IHttpFormUrlEncodedContent **v )
{ return http_form_content_create( items, (IHttpContent **)v ); }
DEFINE_STATICS_IINSPECTABLE( formc_fac, IHttpFormUrlEncodedContentFactory )
static const IHttpFormUrlEncodedContentFactoryVtbl formc_fac_vtbl =
{ formc_fac_QueryInterface, formc_fac_AddRef, formc_fac_Release, formc_fac_GetIids, formc_fac_GetRuntimeClassName, formc_fac_GetTrustLevel,
  formc_fac_Create };
static struct static_factory formc_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpFormUrlEncodedContent, NULL, 1,
  { { &IID_IHttpFormUrlEncodedContentFactory, { &formc_fac_vtbl, &formc_sf } } } };
IActivationFactory *http_form_content_factory = &formc_sf.IActivationFactory_iface;

/* ---- Response stream content (used by filter.c) ---- */

HRESULT http_response_stream_content_create( HINTERNET hsession, HINTERNET hconnect, HINTERNET hrequest,
                                             IHttpContent **out )
{
    struct http_content *c;
    HRESULT hr;
    *out = NULL;
    if (FAILED(hr = content_alloc( L"Windows.Web.Http.HttpStreamContent", CONTENT_WINHTTP, &c )))
        return hr;
    c->hsession = hsession;
    c->hconnect = hconnect;
    c->hrequest = hrequest;
    *out = &c->IHttpContent_iface;
    return S_OK;
}
