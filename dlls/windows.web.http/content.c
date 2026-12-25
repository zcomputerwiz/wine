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
#include "async.h"

static HRESULT read_all_from_input_stream( IInputStream *stream, struct http_async_op *outer,
                                           BYTE **out_data, UINT32 *out_len )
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
        UINT32 got = 0;
        BYTE *ptr = NULL;

        if (http_async_op_is_canceled( outer )) { hr = HRESULT_FROM_WIN32( ERROR_CANCELLED ); break; }
        if (FAILED(hr = IBufferFactory_Create( factory, 16384, &buf ))) break;
        hr = IInputStream_ReadAsync( stream, buf, 16384, InputStreamOptions_Partial, &op );
        if (FAILED(hr)) { IBuffer_Release( buf ); break; }

        hr = http_async_await( op, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32, outer );
        if (SUCCEEDED(hr))
            hr = IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( op, &result );
        IAsyncOperationWithProgress_IBuffer_UINT32_Release( op );
        IBuffer_Release( buf );
        if (FAILED(hr)) break;
        if (!result) break;

        hr = get_buffer_bytes( result, &ptr, &got );
        if (SUCCEEDED(hr) && got)
        {
            if (!http_bytes_reserve( &data, &cap, len, got )) { IBuffer_Release( result ); hr = E_OUTOFMEMORY; break; }
            memcpy( data + len, ptr, got );
            len += got;
            http_async_op_report_u64_progress( outer, len );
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
        UINT32 written = 0;

        if (http_async_op_is_canceled( op_notify )) return HRESULT_FROM_WIN32( ERROR_CANCELLED );
        if (FAILED(hr = create_buffer_from_bytes( data + offset, chunk, &buf ))) break;
        hr = IOutputStream_WriteAsync( stream, buf, &op );
        IBuffer_Release( buf );
        if (FAILED(hr)) break;

        hr = http_async_await( op, &IID_IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32, op_notify );
        if (SUCCEEDED(hr))
            hr = IAsyncOperationWithProgress_UINT32_UINT32_GetResults( op, &written );
        IAsyncOperationWithProgress_UINT32_UINT32_Release( op );
        if (FAILED(hr)) break;
        if (!written) { hr = E_FAIL; break; }

        offset += min( written, chunk );
        http_async_op_report_u64_progress( op_notify, offset );
    }
    return hr;
}

/* ---- Shared refcounted WinHTTP transfer object ---- */

/* Owns a WinHTTP session/connect/request handle triple together with the
 * response body read state so HttpContent and HttpResponseInputStream share
 * one body and one reader lock. Close() and Cancel() only set `closed`; the
 * handles are closed only when the last reference is released so WinHTTP
 * cannot recycle handle numbers while another thread is still using them.
 *
 * Lock ordering: tr->read_cs -> tr->cs (never reverse), and tr->read_cs ->
 * http_content.cs (never reverse). tr->cs and http_content.cs are never nested. */
struct http_transfer
{
    LONG ref;
    CRITICAL_SECTION cs;
    CRITICAL_SECTION read_cs;
    HINTERNET hsession;
    HINTERNET hconnect;
    HINTERNET hrequest;
    BOOL closed;
    UINT64 bytes_read;
    BOOL eof;
    HRESULT error;
};

struct http_transfer *http_transfer_create( HINTERNET hsession, HINTERNET hconnect, HINTERNET hrequest )
{
    struct http_transfer *tr;

    if (!(tr = calloc( 1, sizeof(*tr) ))) return NULL;
    tr->ref = 1;
    tr->hsession = hsession;
    tr->hconnect = hconnect;
    tr->hrequest = hrequest;
    tr->error = S_OK;
    InitializeCriticalSectionEx( &tr->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    InitializeCriticalSectionEx( &tr->read_cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    return tr;
}

void http_transfer_addref( struct http_transfer *tr )
{
    if (tr) InterlockedIncrement( &tr->ref );
}

void http_transfer_release( struct http_transfer *tr )
{
    if (!tr) return;
    if (!InterlockedDecrement( &tr->ref ))
    {
        if (tr->hrequest) WinHttpCloseHandle( tr->hrequest );
        if (tr->hconnect) WinHttpCloseHandle( tr->hconnect );
        if (tr->hsession) WinHttpCloseHandle( tr->hsession );
        DeleteCriticalSection( &tr->read_cs );
        DeleteCriticalSection( &tr->cs );
        free( tr );
    }
}

void http_transfer_close( struct http_transfer *tr )
{
    if (!tr) return;
    EnterCriticalSection( &tr->cs );
    tr->closed = TRUE;
    LeaveCriticalSection( &tr->cs );
}

/* Closed, or closed by a cancelled read: nothing can be read any more. */
static BOOL http_transfer_is_closed( struct http_transfer *tr )
{
    BOOL closed;

    EnterCriticalSection( &tr->cs );
    closed = tr->closed || tr->error == HRESULT_FROM_WIN32( ERROR_CANCELLED );
    LeaveCriticalSection( &tr->cs );
    return closed;
}

static void http_transfer_set_error( struct http_transfer *tr, HRESULT hr )
{
    if (!tr || SUCCEEDED(hr)) return;
    EnterCriticalSection( &tr->cs );
    if (SUCCEEDED(tr->error)) tr->error = hr;
    LeaveCriticalSection( &tr->cs );
}

/* Caller must hold tr->read_cs and a reference to tr. */
static HRESULT http_transfer_read_locked( struct http_transfer *tr, void *buf, DWORD to_read, DWORD *out_read )
{
    HINTERNET hreq;
    DWORD got = 0;
    BOOL ok;

    *out_read = 0;
    if (!tr) return RO_E_CLOSED;

    EnterCriticalSection( &tr->cs );
    if (FAILED(tr->error))
    {
        HRESULT hr = tr->error;
        LeaveCriticalSection( &tr->cs );
        return hr;
    }
    if (tr->closed)
    {
        LeaveCriticalSection( &tr->cs );
        return RO_E_CLOSED;
    }
    if (tr->eof)
    {
        LeaveCriticalSection( &tr->cs );
        return S_OK;
    }
    hreq = tr->hrequest;
    LeaveCriticalSection( &tr->cs );

    if (!hreq) return RO_E_CLOSED;
    ok = WinHttpReadData( hreq, buf, to_read, &got );
    if (!ok)
    {
        DWORD err = GetLastError();
        /* Measured on Windows 11 (26300): a body ending early (short Content-Length,
         * truncated chunked, or truncated gzip) completes with the bytes already read. */
        if (err == ERROR_WINHTTP_CONNECTION_ERROR ||
            err == ERROR_WINHTTP_INVALID_SERVER_RESPONSE ||
            err == ERROR_NO_DATA)
        {
            EnterCriticalSection( &tr->cs );
            tr->eof = TRUE;
            LeaveCriticalSection( &tr->cs );
            return S_OK;
        }
        {
            HRESULT hr = http_hr_from_win32( err );
            EnterCriticalSection( &tr->cs );
            if (SUCCEEDED(tr->error)) tr->error = hr;
            hr = tr->error;
            LeaveCriticalSection( &tr->cs );
            return hr;
        }
    }

    EnterCriticalSection( &tr->cs );
    if (got)
    {
        tr->bytes_read += got;
        *out_read = got;
        LeaveCriticalSection( &tr->cs );
        return S_OK;
    }
    tr->eof = TRUE;
    LeaveCriticalSection( &tr->cs );
    return S_OK;
}

HRESULT http_transfer_read( struct http_transfer *tr, void *buf, DWORD to_read, DWORD *out_read )
{
    HRESULT hr;

    *out_read = 0;
    if (!tr) return RO_E_CLOSED;
    EnterCriticalSection( &tr->read_cs );
    hr = http_transfer_read_locked( tr, buf, to_read, out_read );
    LeaveCriticalSection( &tr->read_cs );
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
    UINT32 id;
    BOOL canceled;
};

static LONG next_srop_id;

struct winhttp_input_stream
{
    IInputStream IInputStream_iface;
    IClosable IClosable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    struct http_transfer *transfer;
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
    else if (op->status == Error) hr = op->hr;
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
static HRESULT WINAPI srop_info_get_Id( IAsyncInfo *i, UINT32 *id )
{ if (!id) return E_POINTER; *id = impl_from_IAsyncInfo( i )->id; return S_OK; }
static HRESULT WINAPI srop_info_get_Status( IAsyncInfo *i, AsyncStatus *s )
{ struct stream_read_op *op = impl_from_IAsyncInfo( i ); if (!s) return E_POINTER; EnterCriticalSection( &op->cs ); *s = op->status; LeaveCriticalSection( &op->cs ); return S_OK; }
static HRESULT WINAPI srop_info_get_ErrorCode( IAsyncInfo *i, HRESULT *e )
{ struct stream_read_op *op = impl_from_IAsyncInfo( i ); if (!e) return E_POINTER; EnterCriticalSection( &op->cs ); *e = op->hr; LeaveCriticalSection( &op->cs ); return S_OK; }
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
    srop_info_GetIids, srop_info_GetRuntimeClassName, srop_info_GetTrustLevel,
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

        if (FAILED(hr = IBuffer_get_Capacity( mc->buffer, &cap )) ||
            FAILED(hr = IBuffer_QueryInterface( mc->buffer, &IID_IBufferByteAccess, (void **)&acc )))
            goto finish;
        hr = IBufferByteAccess_Buffer( acc, &dst );
        IBufferByteAccess_Release( acc );
        if (FAILED(hr)) goto finish;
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
        struct http_transfer *tr = NULL;

        if (FAILED(hr = IBuffer_get_Capacity( hc->buffer, &cap )) ||
            FAILED(hr = IBuffer_QueryInterface( hc->buffer, &IID_IBufferByteAccess, (void **)&acc )))
            goto finish;
        hr = IBufferByteAccess_Buffer( acc, &dst );
        IBufferByteAccess_Release( acc );
        if (FAILED(hr)) goto finish;

        EnterCriticalSection( &hc->stream->cs );
        if (!hc->stream->closed && hc->stream->transfer)
            http_transfer_addref( (tr = hc->stream->transfer) );
        LeaveCriticalSection( &hc->stream->cs );
        if (!tr) { hr = RO_E_CLOSED; goto finish; }

        to_read = min( hc->count, cap );
        EnterCriticalSection( &tr->read_cs );
        while (total < to_read)
        {
            DWORD got = 0;
            BOOL canceled;

            EnterCriticalSection( &op->cs );
            canceled = op->canceled;
            LeaveCriticalSection( &op->cs );
            if (canceled)
            {
                hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
                http_transfer_set_error( tr, hr );
                break;
            }
            hr = http_transfer_read_locked( tr, dst + total, to_read - total, &got );
            EnterCriticalSection( &op->cs );
            canceled = op->canceled;
            LeaveCriticalSection( &op->cs );
            if (canceled)
            {
                hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
                http_transfer_set_error( tr, hr );
                break;
            }
            if (FAILED(hr) || !got) break;
            total += got;
            if (hc->options & InputStreamOptions_Partial) break;
        }
        LeaveCriticalSection( &tr->read_cs );
        http_transfer_release( tr );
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
    op->id = InterlockedIncrement( &next_srop_id );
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
    BOOL closed;
    HRESULT hr;
    if (!buf || !out) return E_POINTER;
    *out = NULL;
    EnterCriticalSection( &s->cs );
    closed = s->closed;
    LeaveCriticalSection( &s->cs );
    if (closed) return RO_E_CLOSED;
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
DEFINE_IINSPECTABLE_( mis_close, IClosable, struct mem_input_stream, mis_from_IClosable, IClosable_iface, &impl->IInputStream_iface )
static HRESULT WINAPI mis_close_Close( IClosable *i )
{
    struct mem_input_stream *s = mis_from_IClosable( i );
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
    struct http_transfer *tr;
    /* Measured on Windows 11 (26300): explicit Close() on the content's stream
     * closes the content too (subsequent ReadAsBufferAsync / ReadAsStringAsync
     * and stream ReadAsync all fail with RO_E_CLOSED). */
    EnterCriticalSection( &s->cs );
    s->closed = TRUE;
    tr = s->transfer;
    s->transfer = NULL;
    LeaveCriticalSection( &s->cs );
    if (tr)
    {
        http_transfer_close( tr );
        http_transfer_release( tr );
    }
}
static ULONG WINAPI wis_Release( IInputStream *i )
{
    struct winhttp_input_stream *s = wis_from_IInputStream( i );
    ULONG ref = InterlockedDecrement( &s->ref );
    if (!ref)
    {
        /* Releasing the stream must not close the shared transfer object; only
         * an explicit IClosable::Close() sets closed. */
        if (s->transfer) http_transfer_release( s->transfer );
        DeleteCriticalSection( &s->cs );
        free( s );
    }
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
    struct http_transfer *tr = NULL;
    BOOL closed = TRUE;
    HRESULT hr;
    if (!buf || !out) return E_POINTER;
    *out = NULL;
    EnterCriticalSection( &s->cs );
    if (!s->closed && (tr = s->transfer)) http_transfer_addref( tr );
    LeaveCriticalSection( &s->cs );
    if (tr)
    {
        closed = http_transfer_is_closed( tr );
        http_transfer_release( tr );
    }
    if (closed) return RO_E_CLOSED;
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
DEFINE_IINSPECTABLE_( wis_close, IClosable, struct winhttp_input_stream, wis_from_IClosable, IClosable_iface, &impl->IInputStream_iface )
static HRESULT WINAPI wis_close_Close( IClosable *i )
{
    wis_close_handles( wis_from_IClosable( i ) );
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
    CRITICAL_SECTION read_cs; /* serializes CONTENT_STREAM readers */
    const WCHAR *class_name;
    enum content_kind kind;
    IHttpContentHeaderCollection *headers;
    BOOL closed;
    BOOL buffered;
    BOOL read_in_progress;
    UINT32 read_gen;
    HRESULT error;
    BYTE *data;
    UINT32 len;
    IInputStream *src_stream;
    IInputStream *stream; /* cached stream returned by ReadAsInputStreamAsync; must not reference http_content */
    struct http_transfer *transfer;
};

static inline struct http_content *hc_from_IHttpContent( IHttpContent *iface )
{
    return CONTAINING_RECORD( iface, struct http_content, IHttpContent_iface );
}

/* Measured on Windows 11 (26300): after Close() of the content or of its stream, and after a read was cancelled,
 * the call itself fails with RO_E_CLOSED. */
static HRESULT content_begin_read( struct http_content *c, UINT32 *out_gen )
{
    struct http_transfer *tr = NULL;
    HRESULT hr = S_OK;

    if (out_gen) *out_gen = 0;

    EnterCriticalSection( &c->cs );
    if (c->closed || c->error == HRESULT_FROM_WIN32( ERROR_CANCELLED )) hr = RO_E_CLOSED;
    else if (!c->buffered && c->kind == CONTENT_WINHTTP)
    {
        if ((tr = c->transfer)) http_transfer_addref( tr );
        else hr = RO_E_CLOSED;
    }
    LeaveCriticalSection( &c->cs );
    if (tr)
    {
        if (http_transfer_is_closed( tr )) hr = RO_E_CLOSED;
        http_transfer_release( tr );
    }
    if (FAILED(hr)) return hr;

    EnterCriticalSection( &c->cs );
    if (!c->buffered && c->kind != CONTENT_BYTES)
    {
        /* Measured on Windows 11 (26300): starting a second buffering read while
         * one is already running on unbuffered content fails synchronously with
         * E_ILLEGAL_METHOD_CALL (0x8000000e). */
        if (c->read_in_progress)
            hr = E_ILLEGAL_METHOD_CALL;
        else
        {
            c->read_in_progress = TRUE;
            if (out_gen) *out_gen = ++c->read_gen;
        }
    }
    LeaveCriticalSection( &c->cs );
    return hr;
}

static void content_end_read( struct http_content *c, UINT32 gen )
{
    EnterCriticalSection( &c->cs );
    if (gen && c->read_gen == gen)
        c->read_in_progress = FALSE;
    LeaveCriticalSection( &c->cs );
}

static HRESULT content_ensure_buffered( struct http_content *c, struct http_async_op *outer )
{
    BYTE *buf = NULL;
    UINT32 len = 0, cap = 0;
    enum content_kind kind;
    struct http_transfer *tr = NULL, *old_tr = NULL;
    IInputStream *src = NULL, *old_stream = NULL;
    HRESULT hr = S_OK;

    EnterCriticalSection( &c->cs );
    if (c->closed) { LeaveCriticalSection( &c->cs ); return RO_E_CLOSED; }
    if (FAILED(c->error)) { hr = c->error; LeaveCriticalSection( &c->cs ); return hr; }
    if (c->buffered) { LeaveCriticalSection( &c->cs ); return S_OK; }
    kind = c->kind;
    if (kind == CONTENT_WINHTTP && c->transfer)
        http_transfer_addref( (tr = c->transfer) );
    LeaveCriticalSection( &c->cs );

    if (kind == CONTENT_STREAM)
    {
        EnterCriticalSection( &c->read_cs );
        EnterCriticalSection( &c->cs );
        if (c->closed) { LeaveCriticalSection( &c->cs ); LeaveCriticalSection( &c->read_cs ); return RO_E_CLOSED; }
        if (FAILED(c->error)) { hr = c->error; LeaveCriticalSection( &c->cs ); LeaveCriticalSection( &c->read_cs ); return hr; }
        if (c->buffered) { LeaveCriticalSection( &c->cs ); LeaveCriticalSection( &c->read_cs ); return S_OK; }
        if ((src = c->src_stream)) IInputStream_AddRef( src );
        LeaveCriticalSection( &c->cs );

        hr = read_all_from_input_stream( src, outer, &buf, &len );
        if (src) IInputStream_Release( src );

        EnterCriticalSection( &c->cs );
        if (FAILED(hr))
        {
            if (SUCCEEDED(c->error)) c->error = hr;
            hr = c->error;
        }
        else if (c->closed) hr = RO_E_CLOSED;
        else if (!c->buffered)
        {
            c->data = buf;
            c->len = len;
            c->buffered = TRUE;
            buf = NULL;
        }
        LeaveCriticalSection( &c->cs );
        LeaveCriticalSection( &c->read_cs );
        free( buf );
        return hr;
    }

    if (kind == CONTENT_WINHTTP)
    {
        if (!tr) return RO_E_CLOSED;
        /* Wait for any concurrent reader (stream or content buffering) to finish
         * before reading or taking the buffered data. */
        EnterCriticalSection( &tr->read_cs );
        EnterCriticalSection( &c->cs );
        if (c->closed) { LeaveCriticalSection( &c->cs ); LeaveCriticalSection( &tr->read_cs ); http_transfer_release( tr ); return RO_E_CLOSED; }
        if (FAILED(c->error)) { hr = c->error; LeaveCriticalSection( &c->cs ); LeaveCriticalSection( &tr->read_cs ); http_transfer_release( tr ); return hr; }
        if (c->buffered) { LeaveCriticalSection( &c->cs ); LeaveCriticalSection( &tr->read_cs ); http_transfer_release( tr ); return S_OK; }
        LeaveCriticalSection( &c->cs );

        /* If a stream was read only in part before buffering, this returns the
         * unread remainder (unmeasured on Windows). For unread and fully read
         * streams, this matches Windows 11 (26300). */
        for (;;)
        {
            BYTE tmp[16384];
            DWORD got = 0;
            if (http_async_op_is_canceled( outer ))
            {
                hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
                http_transfer_set_error( tr, hr );
                break;
            }
            hr = http_transfer_read_locked( tr, tmp, sizeof(tmp), &got );
            if (http_async_op_is_canceled( outer ))
            {
                hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
                http_transfer_set_error( tr, hr );
                break;
            }
            if (FAILED(hr) || !got) break;
            if (!http_bytes_reserve( &buf, &cap, len, got ))
            {
                hr = E_OUTOFMEMORY;
                http_transfer_set_error( tr, hr );
                break;
            }
            memcpy( buf + len, tmp, got );
            len += got;
            http_async_op_report_u64_progress( outer, len );
        }

        EnterCriticalSection( &c->cs );
        if (FAILED(hr))
        {
            if (SUCCEEDED(c->error)) c->error = hr;
            hr = c->error;
        }
        else if (c->closed) hr = RO_E_CLOSED;
        else if (!c->buffered)
        {
            /* Buffering succeeded (measured on Windows 11 (26300)): close and
             * drop the transfer and the cached winhttp stream so the old stream
             * fails with RO_E_CLOSED, closing it no longer affects the content,
             * and future ReadAsInputStreamAsync calls return fresh memory streams. */
            c->data = buf;
            c->len = len;
            c->buffered = TRUE;
            buf = NULL;
            old_tr = c->transfer;
            c->transfer = NULL;
            old_stream = c->stream;
            c->stream = NULL;
        }
        LeaveCriticalSection( &c->cs );
        LeaveCriticalSection( &tr->read_cs );
        if (old_tr)
        {
            http_transfer_close( old_tr );
            http_transfer_release( old_tr );
        }
        if (old_stream) IInputStream_Release( old_stream );
        http_transfer_release( tr );
        free( buf );
        return hr;
    }

    return S_OK;
}

static UINT codepage_from_charset( const WCHAR *cs )
{
    static const struct
    {
        const WCHAR *name;
        UINT cp;
    } map[] =
    {
        { L"utf-8", 65001 },
        { L"utf8", 65001 },
        { L"us-ascii", 20127 },
        { L"ascii", 20127 },
        { L"iso-ir-6", 20127 },
        { L"windows-1250", 1250 }, { L"cp1250", 1250 },
        { L"windows-1251", 1251 }, { L"cp1251", 1251 },
        { L"windows-1252", 1252 }, { L"cp1252", 1252 },
        { L"windows-1253", 1253 }, { L"cp1253", 1253 },
        { L"windows-1254", 1254 }, { L"cp1254", 1254 },
        { L"windows-1255", 1255 }, { L"cp1255", 1255 },
        { L"windows-1256", 1256 }, { L"cp1256", 1256 },
        { L"windows-1257", 1257 }, { L"cp1257", 1257 },
        { L"windows-1258", 1258 }, { L"cp1258", 1258 },
        { L"iso-8859-1", 28591 }, { L"iso8859-1", 28591 }, { L"latin1", 28591 },
        { L"iso-8859-2", 28592 }, { L"iso8859-2", 28592 },
        { L"iso-8859-3", 28593 }, { L"iso8859-3", 28593 },
        { L"iso-8859-4", 28594 }, { L"iso8859-4", 28594 },
        { L"iso-8859-5", 28595 }, { L"iso8859-5", 28595 },
        { L"iso-8859-6", 28596 }, { L"iso8859-6", 28596 },
        { L"iso-8859-7", 28597 }, { L"iso8859-7", 28597 },
        { L"iso-8859-8", 28598 }, { L"iso8859-8", 28598 },
        { L"iso-8859-9", 28599 }, { L"iso8859-9", 28599 },
        { L"iso-8859-13", 28603 }, { L"iso8859-13", 28603 },
        { L"iso-8859-15", 28605 }, { L"iso8859-15", 28605 },
        { L"shift_jis", 932 }, { L"shift-jis", 932 }, { L"sjis", 932 },
        { L"ms932", 932 }, { L"windows-31j", 932 },
        { L"gb2312", 936 }, { L"gbk", 936 }, { L"csgb2312", 936 },
        { L"cp936", 936 }, { L"ms936", 936 },
        { L"gb18030", 54936 },
        { L"euc-kr", 949 }, { L"ks_c_5601-1987", 949 }, { L"cp949", 949 },
        { L"big5", 950 }, { L"csbig5", 950 }, { L"cp950", 950 },
        { L"koi8-r", 20866 }, { L"koi8r", 20866 },
        { L"koi8-u", 21866 }, { L"koi8u", 21866 },
        { L"euc-jp", 51932 },
    };
    unsigned int i;

    if (!cs || !*cs) return CP_UTF8;
    for (i = 0; i < ARRAY_SIZE(map); i++)
        if (!wcsicmp( cs, map[i].name )) return map[i].cp;
    return CP_UTF8;
}

static WCHAR *mb_to_wstr( UINT cp, const char *s, UINT32 len, UINT32 *out_wlen )
{
    int needed;
    WCHAR *buf;

    *out_wlen = 0;
    if (!len)
    {
        buf = malloc( sizeof(WCHAR) );
        if (buf) buf[0] = 0;
        return buf;
    }
    if (len > (UINT32)INT_MAX) return NULL;
    if (!IsValidCodePage( cp )) cp = CP_UTF8;
    needed = MultiByteToWideChar( cp, 0, s, (int)len, NULL, 0 );
    if (needed <= 0) return NULL;
    if (!(buf = malloc( ((SIZE_T)needed + 1) * sizeof(WCHAR) ))) return NULL;
    MultiByteToWideChar( cp, 0, s, (int)len, buf, needed );
    buf[needed] = 0;
    *out_wlen = (UINT32)needed;
    return buf;
}

static HRESULT content_decode_string( struct http_content *c, HSTRING *out )
{
    IHttpMediaTypeHeaderValue *ct = NULL;
    WCHAR *cs_str = NULL, *cs_match;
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
    cs_match = cs_str;
    if (cs_match && cs_match[0] == '"')
    {
        SIZE_T len = wcslen( cs_match );
        if (len >= 2 && cs_match[len - 1] == '"')
        {
            cs_match[len - 1] = 0;
            cs_match++;
        }
    }

    EnterCriticalSection( &c->cs );
    if (!c->len)
    {
        LeaveCriticalSection( &c->cs );
        free( cs_str );
        return WindowsCreateString( L"", 0, out );
    }
    if (cs_match && (!wcsicmp( cs_match, L"utf-16" ) || !wcsicmp( cs_match, L"utf-16le" ) || !wcsicmp( cs_match, L"unicode" )))
    {
        UINT32 count = c->len / 2;
        hr = WindowsCreateString( (const WCHAR *)c->data, count, out );
        LeaveCriticalSection( &c->cs );
        free( cs_str );
        return hr;
    }
    if (cs_match && !wcsicmp( cs_match, L"utf-16be" ))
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
        UINT cp = codepage_from_charset( cs_match );
        ws = (cp == CP_UTF8)
            ? utf8_to_wstr( (const char *)c->data, c->len, &wlen )
            : mb_to_wstr( cp, (const char *)c->data, c->len, &wlen );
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
    UINT32 read_gen;
};

static void free_content_op_ctx( void *p )
{
    struct content_op_ctx *ctx = p;
    IHttpContent_Release( &ctx->content->IHttpContent_iface );
    if (ctx->out_stream) IOutputStream_Release( ctx->out_stream );
    free( ctx );
}

/* S1: if a buffering op is canceled before its worker runs (or while blocked),
 * mark the content and transfer canceled and end the read slot immediately,
 * without nesting c->cs and tr->cs. */
static void cancel_content_op( void *p )
{
    struct content_op_ctx *ctx = p;
    struct http_content *c = ctx->content;
    struct http_transfer *tr = NULL;

    EnterCriticalSection( &c->cs );
    if (!c->buffered)
    {
        if (SUCCEEDED(c->error))
            c->error = HRESULT_FROM_WIN32( ERROR_CANCELLED );
        if (ctx->read_gen && c->read_gen == ctx->read_gen)
            c->read_in_progress = FALSE;
        if ((tr = c->transfer))
            http_transfer_addref( tr );
    }
    LeaveCriticalSection( &c->cs );

    if (tr)
    {
        http_transfer_set_error( tr, HRESULT_FROM_WIN32( ERROR_CANCELLED ) );
        http_transfer_release( tr );
    }
}

static HRESULT work_buffer_all( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    HRESULT hr = content_ensure_buffered( ctx->content, op );
    content_end_read( ctx->content, ctx->read_gen );
    if (SUCCEEDED(hr))
    {
        EnterCriticalSection( &ctx->content->cs );
        *u64 = ctx->content->len;
        LeaveCriticalSection( &ctx->content->cs );
    }
    return hr;
}

static HRESULT work_read_buffer( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    IBuffer *buf = NULL;
    HRESULT hr = content_ensure_buffered( ctx->content, op );
    content_end_read( ctx->content, ctx->read_gen );
    if (SUCCEEDED(hr))
    {
        EnterCriticalSection( &ctx->content->cs );
        hr = create_buffer_from_bytes( ctx->content->data, ctx->content->len, &buf );
        LeaveCriticalSection( &ctx->content->cs );
        if (SUCCEEDED(hr)) *obj = (IUnknown *)buf;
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
    /* Measured on Windows 11 (26300):
     * - If the content is closed, ReadAsInputStreamAsync fails with RO_E_CLOSED.
     * - If buffered, every call returns a NEW stream starting at the beginning.
     * - If not buffered (CONTENT_WINHTTP), every call returns the same stream
     *   object, including after an explicit Close() on that stream. */
    if (c->closed) hr = RO_E_CLOSED;
    else if (c->buffered || c->kind == CONTENT_BYTES)
        hr = mem_input_stream_create( c->data, c->len, &stream );
    else if (c->kind == CONTENT_STREAM)
    {
        if (FAILED(c->error)) hr = c->error;
        else if ((stream = c->src_stream)) IInputStream_AddRef( stream );
        else hr = mem_input_stream_create( NULL, 0, &stream );
    }
    else if (c->kind == CONTENT_WINHTTP)
    {
        if (c->stream)
            IInputStream_AddRef( (stream = c->stream) );
        else if (FAILED(c->error))
            hr = c->error;
        else if (!c->transfer)
            hr = mem_input_stream_create( NULL, 0, &stream );
        else
        {
            struct winhttp_input_stream *wis = calloc( 1, sizeof(*wis) );
            if (!wis) hr = E_OUTOFMEMORY;
            else
            {
                wis->IInputStream_iface.lpVtbl = &wis_vtbl;
                wis->IClosable_iface.lpVtbl = &wis_close_vtbl;
                wis->ref = 1;
                InitializeCriticalSectionEx( &wis->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
                /* Content keeps its share of the transfer object so ReadAsBufferAsync
                 * and ReadAsStringAsync can read whatever the stream has not read yet
                 * (C4(c), measured on Windows 11 (26300) for unread and fully read streams;
                 * partially read streams are unmeasured). The stream does NOT hold the
                 * content, so there is no reference cycle. */
                http_transfer_addref( (wis->transfer = c->transfer) );
                stream = &wis->IInputStream_iface;
                IInputStream_AddRef( (c->stream = stream) );
            }
        }
    }
    LeaveCriticalSection( &c->cs );
    if (SUCCEEDED(hr)) *obj = (IUnknown *)stream;
    return hr;
}

static HRESULT work_read_string( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    HRESULT hr = content_ensure_buffered( ctx->content, op );
    content_end_read( ctx->content, ctx->read_gen );
    if (SUCCEEDED(hr)) hr = content_decode_string( ctx->content, str );
    return hr;
}

static HRESULT work_write_stream( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct content_op_ctx *ctx = p;
    HRESULT hr = content_ensure_buffered( ctx->content, op );
    content_end_read( ctx->content, ctx->read_gen );
    if (SUCCEEDED(hr))
    {
        const BYTE *data;
        UINT32 len;
        EnterCriticalSection( &ctx->content->cs );
        data = ctx->content->data;
        len = ctx->content->len;
        LeaveCriticalSection( &ctx->content->cs );
        hr = write_bytes_to_output_stream( ctx->out_stream, data, len, op );
        if (SUCCEEDED(hr)) *u64 = len;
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
    struct http_transfer *tr;
    IInputStream *src, *stream;
    EnterCriticalSection( &c->cs );
    c->closed = TRUE;
    tr = c->transfer; c->transfer = NULL;
    src = c->src_stream; c->src_stream = NULL;
    stream = c->stream; c->stream = NULL;
    LeaveCriticalSection( &c->cs );
    if (tr)
    {
        http_transfer_close( tr );
        http_transfer_release( tr );
    }
    if (stream) IInputStream_Release( stream );
    if (src) IInputStream_Release( src );
}
static ULONG WINAPI hc_Release( IHttpContent *iface )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    ULONG ref = InterlockedDecrement( &c->ref );
    if (!ref)
    {
        /* Releasing the content must not close the shared transfer object; only
         * an explicit IClosable::Close() sets closed. */
        if (c->stream) IInputStream_Release( c->stream );
        if (c->src_stream) IInputStream_Release( c->src_stream );
        if (c->transfer) http_transfer_release( c->transfer );
        if (c->headers) IHttpContentHeaderCollection_Release( c->headers );
        free( c->data );
        DeleteCriticalSection( &c->read_cs );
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
    struct http_content *c = hc_from_IHttpContent( iface );
    struct content_op_ctx *ctx;
    UINT32 gen = 0;
    HRESULT hr;
    if (!op) return E_POINTER;
    *op = NULL;
    if (FAILED(hr = content_begin_read( c, &gen ))) return hr;
    if (!(ctx = make_content_ctx( c, NULL ))) { content_end_read( c, gen ); return E_OUTOFMEMORY; }
    ctx->read_gen = gen;
    hr = async_content_u64_create( work_buffer_all, cancel_content_op, ctx, free_content_op_ctx, op );
    if (FAILED(hr)) content_end_read( c, gen );
    return hr;
}
static HRESULT WINAPI hc_ReadAsBufferAsync( IHttpContent *iface, IAsyncOperationWithProgress_IBuffer_UINT64 **op )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    struct content_op_ctx *ctx;
    UINT32 gen = 0;
    HRESULT hr;
    if (!op) return E_POINTER;
    *op = NULL;
    if (FAILED(hr = content_begin_read( c, &gen ))) return hr;
    if (!(ctx = make_content_ctx( c, NULL ))) { content_end_read( c, gen ); return E_OUTOFMEMORY; }
    ctx->read_gen = gen;
    hr = async_content_buffer_create( work_read_buffer, cancel_content_op, ctx, free_content_op_ctx, op );
    if (FAILED(hr)) content_end_read( c, gen );
    return hr;
}
static HRESULT WINAPI hc_ReadAsInputStreamAsync( IHttpContent *iface, IAsyncOperationWithProgress_IInputStream_UINT64 **op )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    struct content_op_ctx *ctx;
    BOOL closed;
    if (!op) return E_POINTER;
    *op = NULL;
    EnterCriticalSection( &c->cs );
    closed = c->closed;
    LeaveCriticalSection( &c->cs );
    if (closed) return RO_E_CLOSED;
    if (!(ctx = make_content_ctx( c, NULL ))) return E_OUTOFMEMORY;
    return async_content_stream_create( work_read_stream, NULL, ctx, free_content_op_ctx, op );
}
static HRESULT WINAPI hc_ReadAsStringAsync( IHttpContent *iface, IAsyncOperationWithProgress_HSTRING_UINT64 **op )
{
    struct http_content *c = hc_from_IHttpContent( iface );
    struct content_op_ctx *ctx;
    UINT32 gen = 0;
    HRESULT hr;
    if (!op) return E_POINTER;
    *op = NULL;
    if (FAILED(hr = content_begin_read( c, &gen ))) return hr;
    if (!(ctx = make_content_ctx( c, NULL ))) { content_end_read( c, gen ); return E_OUTOFMEMORY; }
    ctx->read_gen = gen;
    hr = async_content_string_create( work_read_string, cancel_content_op, ctx, free_content_op_ctx, op );
    if (FAILED(hr)) content_end_read( c, gen );
    return hr;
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
    struct http_content *c = hc_from_IHttpContent( iface );
    struct content_op_ctx *ctx;
    UINT32 gen = 0;
    HRESULT hr;
    if (!os || !op) return E_INVALIDARG;
    *op = NULL;
    if (FAILED(hr = content_begin_read( c, &gen ))) return hr;
    if (!(ctx = make_content_ctx( c, os ))) { content_end_read( c, gen ); return E_OUTOFMEMORY; }
    ctx->read_gen = gen;
    hr = async_content_u64_create( work_write_stream, cancel_content_op, ctx, free_content_op_ctx, op );
    if (FAILED(hr)) content_end_read( c, gen );
    return hr;
}

static const IHttpContentVtbl hc_vtbl =
{
    hc_QueryInterface, hc_AddRef, hc_Release, hc_GetIids, hc_GetRCN, hc_GetTL,
    hc_get_Headers, hc_BufferAllAsync, hc_ReadAsBufferAsync, hc_ReadAsInputStreamAsync,
    hc_ReadAsStringAsync, hc_TryComputeLength, hc_WriteToStreamAsync,
};

DEFINE_IINSPECTABLE_( hc_close, IClosable, struct http_content, hc_from_IClosable, IClosable_iface, &impl->IHttpContent_iface )
static HRESULT WINAPI hc_close_Close( IClosable *i )
{
    hc_close_internal( hc_from_IClosable( i ) );
    return S_OK;
}
static const IClosableVtbl hc_close_vtbl =
{ hc_close_QueryInterface, hc_close_AddRef, hc_close_Release, hc_close_GetIids, hc_close_GetRuntimeClassName, hc_close_GetTrustLevel, hc_close_Close };

DEFINE_IINSPECTABLE_( hc_str, IStringable, struct http_content, hc_from_IStringable, IStringable_iface, &impl->IHttpContent_iface )
static HRESULT WINAPI hc_str_ToString( IStringable *i, HSTRING *out )
{
    struct http_content *c = hc_from_IStringable( i );
    BOOL is_buf;
    if (!out) return E_POINTER;
    EnterCriticalSection( &c->cs );
    is_buf = c->buffered || c->kind == CONTENT_BYTES;
    LeaveCriticalSection( &c->cs );
    if (is_buf) return content_decode_string( c, out );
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
    c->error = S_OK;
    InitializeCriticalSectionEx( &c->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    InitializeCriticalSectionEx( &c->read_cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    *out = c;
    return S_OK;
}

static HRESULT set_content_type_raw( IHttpContentHeaderCollection *headers, const WCHAR *ct_str )
{
    IHttpMediaTypeHeaderValue *mt = NULL;
    HSTRING h;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( ct_str, wcslen( ct_str ), &h ))) return hr;
    hr = header_media_type_parse( h, &mt );
    WindowsDeleteString( h );
    if (SUCCEEDED(hr))
    {
        hr = IHttpContentHeaderCollection_put_ContentType( headers, mt );
        IHttpMediaTypeHeaderValue_Release( mt );
    }
    return hr;
}

/* ---- HttpStringContent ---- */

HRESULT http_string_content_create( HSTRING content, UnicodeEncoding encoding, HSTRING media_type, IHttpContent **out )
{
    struct http_content *c;
    const WCHAR *raw, *mt_raw, *charset = L"UTF-8";
    UINT32 wlen = 0, blen = 0, mt_len = 0;
    BYTE *bytes = NULL;
    WCHAR *ct_buf;
    SIZE_T ct_len;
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
        if (wlen > UINT32_MAX / 2) return E_OUTOFMEMORY;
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
        if (wlen > UINT32_MAX / 2) return E_OUTOFMEMORY;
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

    mt_raw = WindowsGetStringRawBuffer( media_type, &mt_len );
    if (!mt_raw || !mt_len) { mt_raw = L"text/plain"; mt_len = 10; }
    ct_len = (SIZE_T)mt_len + 10 + wcslen( charset );
    if (!(ct_buf = malloc( (ct_len + 1) * sizeof(WCHAR) )))
    {
        IHttpContent_Release( &c->IHttpContent_iface );
        return E_OUTOFMEMORY;
    }
    swprintf( ct_buf, ct_len + 1, L"%s; charset=%s", mt_raw, charset );
    hr = set_content_type_raw( c->headers, ct_buf );
    free( ct_buf );
    if (FAILED(hr))
    {
        IHttpContent_Release( &c->IHttpContent_iface );
        return hr;
    }

    *out = &c->IHttpContent_iface;
    return S_OK;
}

static HRESULT WINAPI strc_fac_Str( IHttpStringContentFactory *f, HSTRING s, IHttpContent **v )
{ return http_string_content_create( s, UnicodeEncoding_Utf8, NULL, v ); }
static HRESULT WINAPI strc_fac_Enc( IHttpStringContentFactory *f, HSTRING s, UnicodeEncoding e, IHttpContent **v )
{ return http_string_content_create( s, e, NULL, v ); }
static HRESULT WINAPI strc_fac_EncMt( IHttpStringContentFactory *f, HSTRING s, UnicodeEncoding e, HSTRING mt, IHttpContent **v )
{ return http_string_content_create( s, e, mt, v ); }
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

static HRESULT WINAPI bufc_fac_Buf( IHttpBufferContentFactory *f, IBuffer *b, IHttpContent **v )
{ return http_buffer_content_create( b, 0, 0, FALSE, v ); }
static HRESULT WINAPI bufc_fac_Off( IHttpBufferContentFactory *f, IBuffer *b, UINT32 o, UINT32 c, IHttpContent **v )
{ return http_buffer_content_create( b, o, c, TRUE, v ); }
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

static HRESULT WINAPI strmc_fac_Create( IHttpStreamContentFactory *f, IInputStream *s, IHttpContent **v )
{ return http_stream_content_create( s, v ); }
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
        if (!http_bytes_reserve( buf, cap, *len, elen + 1 )) return E_OUTOFMEMORY;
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
                if (!http_bytes_reserve( &data, &cap, len, 2 ))
                { hr = E_OUTOFMEMORY; WindowsDeleteString( hk ); WindowsDeleteString( hv ); break; }
                data[len++] = '&';
            }
            first = FALSE;

            {
                const WCHAR *kw = WindowsGetStringRawBuffer( hk, &klen );
                const WCHAR *vw = WindowsGetStringRawBuffer( hv, &vlen );
                ku8 = wstr_to_utf8( kw, klen, &ku8len );
                vu8 = wstr_to_utf8( vw, vlen, &vu8len );
            }
            WindowsDeleteString( hk );
            WindowsDeleteString( hv );
            if (ku8 && vu8)
            {
                hr = url_encode_append( &data, &len, &cap, ku8, ku8len );
                if (SUCCEEDED(hr))
                {
                    if (!http_bytes_reserve( &data, &cap, len, 2 )) hr = E_OUTOFMEMORY;
                    else data[len++] = '=';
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
                                        IHttpContent **v )
{ return http_form_content_create( items, v ); }
DEFINE_STATICS_IINSPECTABLE( formc_fac, IHttpFormUrlEncodedContentFactory )
static const IHttpFormUrlEncodedContentFactoryVtbl formc_fac_vtbl =
{ formc_fac_QueryInterface, formc_fac_AddRef, formc_fac_Release, formc_fac_GetIids, formc_fac_GetRuntimeClassName, formc_fac_GetTrustLevel,
  formc_fac_Create };
static struct static_factory formc_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpFormUrlEncodedContent, NULL, 1,
  { { &IID_IHttpFormUrlEncodedContentFactory, { &formc_fac_vtbl, &formc_sf } } } };
IActivationFactory *http_form_content_factory = &formc_sf.IActivationFactory_iface;

/* ---- Response stream content (used by filter.c) ---- */

HRESULT http_response_stream_content_create( struct http_transfer *tr, IHttpContent **out )
{
    struct http_content *c;
    HRESULT hr;
    *out = NULL;
    if (FAILED(hr = content_alloc( L"Windows.Web.Http.HttpStreamContent", CONTENT_WINHTTP, &c )))
        return hr;
    http_transfer_addref( (c->transfer = tr) );
    *out = &c->IHttpContent_iface;
    return S_OK;
}
