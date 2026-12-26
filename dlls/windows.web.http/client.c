/*
 * WinRT Windows.Web.Http.HttpClient implementation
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
#include "wine/weakref.h"

struct http_client
{
    IHttpClient IHttpClient_iface;
    IHttpClient2 IHttpClient2_iface;
    IHttpClient3 IHttpClient3_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    struct weak_reference_source weak_source;
    CRITICAL_SECTION cs;
    BOOL closed;
    IHttpFilter *filter;
    IHttpRequestHeaderCollection *default_headers;
    HSTRING privacy;
};

static inline struct http_client *client_from_iface( IHttpClient *iface )
{
    return CONTAINING_RECORD( iface, struct http_client, IHttpClient_iface );
}

/* ---- Helpers to merge default headers and invoke filter ---- */

static void merge_default_headers( IHttpRequestHeaderCollection *defaults, IHttpRequestHeaderCollection *target )
{
    IMap_HSTRING_HSTRING *tmap = NULL;
    IIterable_IKeyValuePair_HSTRING_HSTRING *itb = NULL;
    IIterator_IKeyValuePair_HSTRING_HSTRING *it = NULL;
    boolean has = FALSE;

    if (!defaults || !target) return;
    if (FAILED(IHttpRequestHeaderCollection_QueryInterface( target, &IID_IMap_HSTRING_HSTRING, (void **)&tmap )))
        return;
    if (SUCCEEDED(IHttpRequestHeaderCollection_QueryInterface( defaults, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING, (void **)&itb )) &&
        SUCCEEDED(IIterable_IKeyValuePair_HSTRING_HSTRING_First( itb, &it )) &&
        SUCCEEDED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( it, &has )))
    {
        while (has)
        {
            IKeyValuePair_HSTRING_HSTRING *pair = NULL;
            HSTRING hk = NULL, hv = NULL;
            boolean exists = FALSE, replaced = FALSE;
            if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( it, &pair ))) break;
            IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &hk );
            IKeyValuePair_HSTRING_HSTRING_get_Value( pair, &hv );
            IKeyValuePair_HSTRING_HSTRING_Release( pair );
            if (SUCCEEDED(IMap_HSTRING_HSTRING_HasKey( tmap, hk, &exists )) && !exists)
                IMap_HSTRING_HSTRING_Insert( tmap, hk, hv, &replaced );
            WindowsDeleteString( hk );
            WindowsDeleteString( hv );
            if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( it, &has ))) break;
        }
    }
    if (it) IIterator_IKeyValuePair_HSTRING_HSTRING_Release( it );
    if (itb) IIterable_IKeyValuePair_HSTRING_HSTRING_Release( itb );
    IMap_HSTRING_HSTRING_Release( tmap );
}

/* Progress forwarder from custom filter op to outer client op */
struct prog_forwarder
{
    IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress iface;
    LONG ref;
    CRITICAL_SECTION cs;
    struct http_async_op *outer;
};

static HRESULT WINAPI pf_QI( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress ))
    { IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress_AddRef( (*out = i) ); return S_OK; }
    return E_NOINTERFACE;
}
static ULONG WINAPI pf_AddRef( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i )
{ return InterlockedIncrement( &CONTAINING_RECORD( i, struct prog_forwarder, iface )->ref ); }
static ULONG WINAPI pf_Release( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i )
{
    struct prog_forwarder *p = CONTAINING_RECORD( i, struct prog_forwarder, iface );
    ULONG ref = InterlockedDecrement( &p->ref );
    if (!ref) { DeleteCriticalSection( &p->cs ); free( p ); }
    return ref;
}
static HRESULT WINAPI pf_Invoke( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i,
                                 IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *op, HttpProgress prog )
{
    struct prog_forwarder *p = CONTAINING_RECORD( i, struct prog_forwarder, iface );
    struct http_async_op *outer;

    EnterCriticalSection( &p->cs );
    if ((outer = p->outer)) http_async_op_addref( outer );
    LeaveCriticalSection( &p->cs );

    if (outer)
    {
        http_async_op_report_http_progress( outer, &prog );
        http_async_op_release( outer );
    }
    return S_OK;
}
static const IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgressVtbl pf_vtbl =
{ pf_QI, pf_AddRef, pf_Release, pf_Invoke };

enum client_op_kind
{
    COP_SEND,
    COP_GET_BUFFER,
    COP_GET_STREAM,
    COP_GET_STRING,
    COP_TRY_SEND,
    COP_TRY_GET_BUFFER,
    COP_TRY_GET_STREAM,
    COP_TRY_GET_STRING,
};

struct client_send_ctx
{
    struct http_client *client;
    IHttpRequestMessage *request;
    HttpCompletionOption option;
    enum client_op_kind kind;
    CRITICAL_SECTION cancel_cs;
    IAsyncInfo *inner_info;
    BOOL canceled;
};

static void client_cancel_cb( void *p )
{
    struct client_send_ctx *ctx = p;
    IAsyncInfo *info = NULL;

    EnterCriticalSection( &ctx->cancel_cs );
    ctx->canceled = TRUE;
    if ((info = ctx->inner_info)) IAsyncInfo_AddRef( info );
    LeaveCriticalSection( &ctx->cancel_cs );

    if (info)
    {
        IAsyncInfo_Cancel( info );
        IAsyncInfo_Release( info );
    }
}

static void free_client_send_ctx( void *p )
{
    struct client_send_ctx *ctx = p;
    if (ctx->inner_info) IAsyncInfo_Release( ctx->inner_info );
    DeleteCriticalSection( &ctx->cancel_cs );
    IHttpClient_Release( &ctx->client->IHttpClient_iface );
    IHttpRequestMessage_Release( ctx->request );
    free( ctx );
}

static HRESULT send_through_filter( struct client_send_ctx *ctx, struct http_async_op *op,
                                    IHttpResponseMessage **out_resp )
{
    IHttpFilter *filter = ctx->client->filter;
    IHttpBaseProtocolFilter *base_filter = NULL;
    IHttpRequestHeaderCollection *req_hdrs = NULL;
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *inner_op = NULL;
    IAsyncInfo *info = NULL;
    struct prog_forwarder *pf = NULL;
    HRESULT hr;

    *out_resp = NULL;
    if (SUCCEEDED(IHttpRequestMessage_get_Headers( ctx->request, &req_hdrs )) && req_hdrs)
    {
        merge_default_headers( ctx->client->default_headers, req_hdrs );
        IHttpRequestHeaderCollection_Release( req_hdrs );
    }

    /* Use our direct WinHTTP entry point when backed by HttpBaseProtocolFilter so
     * ResponseHeadersRead and direct cancel are preserved without extra hops. */
    if (http_is_own_base_filter( filter, &base_filter ))
    {
        hr = http_base_filter_send_request( base_filter, ctx->request, ctx->option, op, out_resp );
        IHttpBaseProtocolFilter_Release( base_filter );
        return hr;
    }

    /* Custom user-supplied IHttpFilter: invoke its SendRequestAsync directly. */
    if (FAILED(hr = IHttpFilter_SendRequestAsync( filter, ctx->request, &inner_op )) || !inner_op)
        return FAILED(hr) ? hr : E_FAIL;

    if (SUCCEEDED(IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_QueryInterface(
            inner_op, &IID_IAsyncInfo, (void **)&info )))
    {
        BOOL already_canceled;
        EnterCriticalSection( &ctx->cancel_cs );
        already_canceled = ctx->canceled;
        ctx->inner_info = info;
        IAsyncInfo_AddRef( info );
        LeaveCriticalSection( &ctx->cancel_cs );
        if (already_canceled) IAsyncInfo_Cancel( info );
        IAsyncInfo_Release( info );
    }

    if ((pf = calloc( 1, sizeof(*pf) )))
    {
        pf->iface.lpVtbl = &pf_vtbl;
        pf->ref = 1;
        InitializeCriticalSectionEx( &pf->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
        pf->outer = op;
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_put_Progress( inner_op, &pf->iface );
    }

    hr = http_async_await( inner_op, &IID_IAsyncOperationWithProgressCompletedHandler_HttpResponseMessage_HttpProgress, op );
    if (SUCCEEDED(hr))
        hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( inner_op, out_resp );

    if (pf)
    {
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_put_Progress( inner_op, NULL );
        EnterCriticalSection( &pf->cs );
        pf->outer = NULL;
        LeaveCriticalSection( &pf->cs );
        pf_Release( &pf->iface );
    }
    EnterCriticalSection( &ctx->cancel_cs );
    info = ctx->inner_info;
    ctx->inner_info = NULL;
    LeaveCriticalSection( &ctx->cancel_cs );
    if (info) IAsyncInfo_Release( info );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( inner_op );
    return hr;
}

static HRESULT client_work_cb( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct client_send_ctx *ctx = p;
    IHttpResponseMessage *resp = NULL, *checked = NULL;
    IHttpContent *content = NULL;
    IBuffer *buf = NULL;
    IInputStream *strm = NULL;
    HSTRING hstr = NULL;
    HRESULT hr;

    hr = send_through_filter( ctx, op, &resp );
    if (ctx->kind == COP_SEND)
    {
        if (SUCCEEDED(hr)) *obj = (IUnknown *)resp;
        return hr;
    }
    if (ctx->kind == COP_TRY_SEND)
    {
        IHttpRequestResult *res = NULL;
        http_request_result_create( hr, ctx->request, resp, &res );
        if (resp) IHttpResponseMessage_Release( resp );
        *obj = (IUnknown *)res;
        return res ? S_OK : E_OUTOFMEMORY;
    }

    if (SUCCEEDED(hr) && resp)
    {
        hr = IHttpResponseMessage_EnsureSuccessStatusCode( resp, &checked );
        if (checked) IHttpResponseMessage_Release( checked );
    }
    if (SUCCEEDED(hr) && resp)
    {
        hr = IHttpResponseMessage_get_Content( resp, &content );
        if (SUCCEEDED(hr) && content)
        {
            if (ctx->kind == COP_GET_BUFFER || ctx->kind == COP_TRY_GET_BUFFER)
            {
                IAsyncOperationWithProgress_IBuffer_UINT64 *cop = NULL;
                if (SUCCEEDED(hr = IHttpContent_ReadAsBufferAsync( content, &cop )))
                {
                    hr = http_async_await( cop, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64, op );
                    if (SUCCEEDED(hr)) hr = IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( cop, &buf );
                    IAsyncOperationWithProgress_IBuffer_UINT64_Release( cop );
                }
            }
            else if (ctx->kind == COP_GET_STREAM || ctx->kind == COP_TRY_GET_STREAM)
            {
                IAsyncOperationWithProgress_IInputStream_UINT64 *cop = NULL;
                if (SUCCEEDED(hr = IHttpContent_ReadAsInputStreamAsync( content, &cop )))
                {
                    hr = http_async_await( cop, &IID_IAsyncOperationWithProgressCompletedHandler_IInputStream_UINT64, op );
                    if (SUCCEEDED(hr)) hr = IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( cop, &strm );
                    IAsyncOperationWithProgress_IInputStream_UINT64_Release( cop );
                }
            }
            else
            {
                IAsyncOperationWithProgress_HSTRING_UINT64 *cop = NULL;
                if (SUCCEEDED(hr = IHttpContent_ReadAsStringAsync( content, &cop )))
                {
                    hr = http_async_await( cop, &IID_IAsyncOperationWithProgressCompletedHandler_HSTRING_UINT64, op );
                    if (SUCCEEDED(hr)) hr = IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( cop, &hstr );
                    IAsyncOperationWithProgress_HSTRING_UINT64_Release( cop );
                }
            }
            IHttpContent_Release( content );
        }
    }

    if (ctx->kind == COP_GET_BUFFER)
    {
        if (resp) IHttpResponseMessage_Release( resp );
        if (SUCCEEDED(hr)) *obj = (IUnknown *)buf;
        return hr;
    }
    if (ctx->kind == COP_GET_STREAM)
    {
        if (resp) IHttpResponseMessage_Release( resp );
        if (SUCCEEDED(hr)) *obj = (IUnknown *)strm;
        return hr;
    }
    if (ctx->kind == COP_GET_STRING)
    {
        if (resp) IHttpResponseMessage_Release( resp );
        if (SUCCEEDED(hr)) *str = hstr;
        return hr;
    }
    if (ctx->kind == COP_TRY_GET_BUFFER)
    {
        IHttpGetBufferResult *res = NULL;
        http_get_buffer_result_create( hr, ctx->request, resp, buf, &res );
        if (buf) IBuffer_Release( buf );
        if (resp) IHttpResponseMessage_Release( resp );
        *obj = (IUnknown *)res;
        return res ? S_OK : E_OUTOFMEMORY;
    }
    if (ctx->kind == COP_TRY_GET_STREAM)
    {
        IHttpGetInputStreamResult *res = NULL;
        http_get_stream_result_create( hr, ctx->request, resp, strm, &res );
        if (strm) IInputStream_Release( strm );
        if (resp) IHttpResponseMessage_Release( resp );
        *obj = (IUnknown *)res;
        return res ? S_OK : E_OUTOFMEMORY;
    }
    {
        IHttpGetStringResult *res = NULL;
        http_get_string_result_create( hr, ctx->request, resp, hstr, &res );
        WindowsDeleteString( hstr );
        if (resp) IHttpResponseMessage_Release( resp );
        *obj = (IUnknown *)res;
        return res ? S_OK : E_OUTOFMEMORY;
    }
}

static HRESULT start_client_op( struct http_client *c, IHttpRequestMessage *req,
                                HttpCompletionOption opt, enum client_op_kind kind, void **out )
{
    struct client_send_ctx *ctx;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!req) return E_INVALIDARG;
    EnterCriticalSection( &c->cs );
    if (c->closed) { LeaveCriticalSection( &c->cs ); return RO_E_CLOSED; }
    LeaveCriticalSection( &c->cs );

    if (kind == COP_SEND)
    {
        IHttpBaseProtocolFilter *base_filter = NULL;
        if (!http_is_own_base_filter( c->filter, &base_filter ))
        {
            IHttpRequestHeaderCollection *req_hdrs = NULL;
            if (SUCCEEDED(IHttpRequestMessage_get_Headers( req, &req_hdrs )) && req_hdrs)
            {
                merge_default_headers( c->default_headers, req_hdrs );
                IHttpRequestHeaderCollection_Release( req_hdrs );
            }
            /* Measured on Windows 11 (26300): synchronous failure from a custom
             * IHttpFilter::SendRequestAsync is returned directly. */
            return IHttpFilter_SendRequestAsync( c->filter, req,
                    (IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **)out );
        }
        IHttpBaseProtocolFilter_Release( base_filter );
    }

    if (!(ctx = calloc( 1, sizeof(*ctx) ))) return E_OUTOFMEMORY;
    InitializeCriticalSectionEx( &ctx->cancel_cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    ctx->client = c;
    IHttpClient_AddRef( &c->IHttpClient_iface );
    ctx->request = req;
    IHttpRequestMessage_AddRef( req );
    ctx->option = opt;
    ctx->kind = kind;

    switch (kind)
    {
    case COP_SEND:
        return async_http_response_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                           (IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **)out );
    case COP_GET_BUFFER:
        return async_http_buffer_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                         (IAsyncOperationWithProgress_IBuffer_HttpProgress **)out );
    case COP_GET_STREAM:
        return async_http_stream_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                         (IAsyncOperationWithProgress_IInputStream_HttpProgress **)out );
    case COP_GET_STRING:
        return async_http_string_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                         (IAsyncOperationWithProgress_HSTRING_HttpProgress **)out );
    case COP_TRY_SEND:
        return async_http_request_result_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                                 (IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **)out );
    case COP_TRY_GET_BUFFER:
        return async_http_get_buffer_result_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                                    (IAsyncOperationWithProgress_HttpGetBufferResult_HttpProgress **)out );
    case COP_TRY_GET_STREAM:
        return async_http_get_stream_result_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                                    (IAsyncOperationWithProgress_HttpGetInputStreamResult_HttpProgress **)out );
    case COP_TRY_GET_STRING:
        return async_http_get_string_result_create( client_work_cb, client_cancel_cb, ctx, free_client_send_ctx,
                                                    (IAsyncOperationWithProgress_HttpGetStringResult_HttpProgress **)out );
    }
    free_client_send_ctx( ctx );
    return E_INVALIDARG;
}

static HRESULT start_method_op( struct http_client *c, const WCHAR *method_name, IUriRuntimeClass *uri,
                                IHttpContent *content, HttpCompletionOption opt, enum client_op_kind kind, void **out )
{
    IHttpMethod *method = NULL;
    IHttpRequestMessage *req = NULL;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!uri) return E_INVALIDARG;
    if (FAILED(hr = http_method_get_static( method_name, &method ))) return hr;
    hr = http_request_message_create( method, uri, &req );
    IHttpMethod_Release( method );
    if (FAILED(hr)) return hr;
    if (content && FAILED(hr = IHttpRequestMessage_put_Content( req, content )))
    {
        IHttpRequestMessage_Release( req );
        return hr;
    }
    hr = start_client_op( c, req, opt, kind, out );
    IHttpRequestMessage_Release( req );
    return hr;
}

/* ---- IHttpClient ---- */

static HRESULT WINAPI client_QI( IHttpClient *iface, REFIID iid, void **out )
{
    struct http_client *c = client_from_iface( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpClient ))
        *out = &c->IHttpClient_iface;
    else if (IsEqualGUID( iid, &IID_IHttpClient2 ))
        *out = &c->IHttpClient2_iface;
    else if (IsEqualGUID( iid, &IID_IHttpClient3 ))
        *out = &c->IHttpClient3_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &c->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &c->IStringable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &c->weak_source.IWeakReferenceSource_iface;
    else return E_NOINTERFACE;
    IHttpClient_AddRef( iface );
    return S_OK;
}
static ULONG WINAPI client_AddRef( IHttpClient *iface ) { return weak_reference_strong_add_ref( &client_from_iface( iface )->weak_source ); }
static ULONG WINAPI client_Release( IHttpClient *iface )
{
    struct http_client *c = client_from_iface( iface );
    ULONG ref = weak_reference_strong_release( &c->weak_source );
    if (!ref)
    {
        if (c->filter) IHttpFilter_Release( c->filter );
        if (c->default_headers) IHttpRequestHeaderCollection_Release( c->default_headers );
        if (c->privacy) WindowsDeleteString( c->privacy );
        DeleteCriticalSection( &c->cs );
        free( c );
    }
    return ref;
}
static HRESULT WINAPI client_GetIids( IHttpClient *iface, ULONG *cnt, IID **iids )
{
    IID *l;
    if (!cnt || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( 5 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IHttpClient; l[1] = IID_IHttpClient2; l[2] = IID_IHttpClient3;
    l[3] = IID_IClosable; l[4] = IID_IStringable;
    *cnt = 5; *iids = l; return S_OK;
}
static HRESULT WINAPI client_GetRCN( IHttpClient *iface, HSTRING *n )
{
    if (!n) return E_POINTER;
    return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpClient, n );
}
static HRESULT WINAPI client_GetTL( IHttpClient *iface, TrustLevel *l )
{
    if (!l) return E_POINTER;
    *l = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI client_DeleteAsync( IHttpClient *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"DELETE", u, NULL, HttpCompletionOption_ResponseContentRead, COP_SEND, (void **)op ); }
static HRESULT WINAPI client_GetAsync( IHttpClient *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"GET", u, NULL, HttpCompletionOption_ResponseContentRead, COP_SEND, (void **)op ); }
static HRESULT WINAPI client_GetWithOptionAsync( IHttpClient *i, IUriRuntimeClass *u, HttpCompletionOption o, IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"GET", u, NULL, o, COP_SEND, (void **)op ); }
static HRESULT WINAPI client_GetBufferAsync( IHttpClient *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_IBuffer_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"GET", u, NULL, HttpCompletionOption_ResponseContentRead, COP_GET_BUFFER, (void **)op ); }
static HRESULT WINAPI client_GetInputStreamAsync( IHttpClient *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_IInputStream_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"GET", u, NULL, HttpCompletionOption_ResponseHeadersRead, COP_GET_STREAM, (void **)op ); }
static HRESULT WINAPI client_GetStringAsync( IHttpClient *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HSTRING_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"GET", u, NULL, HttpCompletionOption_ResponseContentRead, COP_GET_STRING, (void **)op ); }
static HRESULT WINAPI client_PostAsync( IHttpClient *i, IUriRuntimeClass *u, IHttpContent *ct, IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"POST", u, ct, HttpCompletionOption_ResponseContentRead, COP_SEND, (void **)op ); }
static HRESULT WINAPI client_PutAsync( IHttpClient *i, IUriRuntimeClass *u, IHttpContent *ct, IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{ return start_method_op( client_from_iface( i ), L"PUT", u, ct, HttpCompletionOption_ResponseContentRead, COP_SEND, (void **)op ); }
static HRESULT WINAPI client_SendRequestAsync( IHttpClient *i, IHttpRequestMessage *r, IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{ return start_client_op( client_from_iface( i ), r, HttpCompletionOption_ResponseContentRead, COP_SEND, (void **)op ); }
static HRESULT WINAPI client_SendRequestWithOptionAsync( IHttpClient *i, IHttpRequestMessage *r, HttpCompletionOption o, IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{ return start_client_op( client_from_iface( i ), r, o, COP_SEND, (void **)op ); }
static HRESULT WINAPI client_get_DefaultRequestHeaders( IHttpClient *i, IHttpRequestHeaderCollection **v )
{ if (!v) return E_POINTER; IHttpRequestHeaderCollection_AddRef( (*v = client_from_iface( i )->default_headers) ); return S_OK; }

static const IHttpClientVtbl client_vtbl =
{
    client_QI, client_AddRef, client_Release, client_GetIids, client_GetRCN, client_GetTL,
    client_DeleteAsync, client_GetAsync, client_GetWithOptionAsync,
    client_GetBufferAsync, client_GetInputStreamAsync, client_GetStringAsync,
    client_PostAsync, client_PutAsync, client_SendRequestAsync, client_SendRequestWithOptionAsync,
    client_get_DefaultRequestHeaders,
};

/* ---- IHttpClient2 ---- */
DEFINE_IINSPECTABLE( client2, IHttpClient2, struct http_client, IHttpClient_iface )
static HRESULT WINAPI client2_TryDeleteAsync( IHttpClient2 *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"DELETE", u, NULL, HttpCompletionOption_ResponseContentRead, COP_TRY_SEND, (void **)op ); }
static HRESULT WINAPI client2_TryGetAsync( IHttpClient2 *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"GET", u, NULL, HttpCompletionOption_ResponseContentRead, COP_TRY_SEND, (void **)op ); }
static HRESULT WINAPI client2_TryGetAsync2( IHttpClient2 *i, IUriRuntimeClass *u, HttpCompletionOption o, IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"GET", u, NULL, o, COP_TRY_SEND, (void **)op ); }
static HRESULT WINAPI client2_TryGetBufferAsync( IHttpClient2 *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HttpGetBufferResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"GET", u, NULL, HttpCompletionOption_ResponseContentRead, COP_TRY_GET_BUFFER, (void **)op ); }
static HRESULT WINAPI client2_TryGetInputStreamAsync( IHttpClient2 *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HttpGetInputStreamResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"GET", u, NULL, HttpCompletionOption_ResponseHeadersRead, COP_TRY_GET_STREAM, (void **)op ); }
static HRESULT WINAPI client2_TryGetStringAsync( IHttpClient2 *i, IUriRuntimeClass *u, IAsyncOperationWithProgress_HttpGetStringResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"GET", u, NULL, HttpCompletionOption_ResponseContentRead, COP_TRY_GET_STRING, (void **)op ); }
static HRESULT WINAPI client2_TryPostAsync( IHttpClient2 *i, IUriRuntimeClass *u, IHttpContent *ct, IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"POST", u, ct, HttpCompletionOption_ResponseContentRead, COP_TRY_SEND, (void **)op ); }
static HRESULT WINAPI client2_TryPutAsync( IHttpClient2 *i, IUriRuntimeClass *u, IHttpContent *ct, IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **op )
{ return start_method_op( impl_from_IHttpClient2( i ), L"PUT", u, ct, HttpCompletionOption_ResponseContentRead, COP_TRY_SEND, (void **)op ); }
static HRESULT WINAPI client2_TrySendRequestAsync( IHttpClient2 *i, IHttpRequestMessage *r, IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **op )
{ return start_client_op( impl_from_IHttpClient2( i ), r, HttpCompletionOption_ResponseContentRead, COP_TRY_SEND, (void **)op ); }
static HRESULT WINAPI client2_TrySendRequestAsync2( IHttpClient2 *i, IHttpRequestMessage *r, HttpCompletionOption o, IAsyncOperationWithProgress_HttpRequestResult_HttpProgress **op )
{ return start_client_op( impl_from_IHttpClient2( i ), r, o, COP_TRY_SEND, (void **)op ); }

static const IHttpClient2Vtbl client2_vtbl =
{
    client2_QueryInterface, client2_AddRef, client2_Release, client2_GetIids, client2_GetRuntimeClassName, client2_GetTrustLevel,
    client2_TryDeleteAsync, client2_TryGetAsync, client2_TryGetAsync2,
    client2_TryGetBufferAsync, client2_TryGetInputStreamAsync, client2_TryGetStringAsync,
    client2_TryPostAsync, client2_TryPutAsync, client2_TrySendRequestAsync, client2_TrySendRequestAsync2,
};

/* ---- IHttpClient3 ---- */
DEFINE_IINSPECTABLE( client3, IHttpClient3, struct http_client, IHttpClient_iface )
static HRESULT WINAPI client3_get_DefaultPrivacyAnnotation( IHttpClient3 *i, HSTRING *v )
{
    struct http_client *c = impl_from_IHttpClient3( i );
    HRESULT hr;
    EnterCriticalSection( &c->cs );
    hr = WindowsDuplicateString( c->privacy, v );
    LeaveCriticalSection( &c->cs );
    return hr;
}
static HRESULT WINAPI client3_put_DefaultPrivacyAnnotation( IHttpClient3 *i, HSTRING v )
{
    struct http_client *c = impl_from_IHttpClient3( i );
    HSTRING copy = NULL, old;
    HRESULT hr = WindowsDuplicateString( v, &copy );
    if (FAILED(hr)) return hr;
    EnterCriticalSection( &c->cs );
    old = c->privacy; c->privacy = copy;
    LeaveCriticalSection( &c->cs );
    WindowsDeleteString( old );
    return S_OK;
}
static const IHttpClient3Vtbl client3_vtbl =
{ client3_QueryInterface, client3_AddRef, client3_Release, client3_GetIids, client3_GetRuntimeClassName, client3_GetTrustLevel,
  client3_get_DefaultPrivacyAnnotation, client3_put_DefaultPrivacyAnnotation };

/* ---- IClosable / IStringable ---- */
DEFINE_IINSPECTABLE( client_close, IClosable, struct http_client, IHttpClient_iface )
static HRESULT WINAPI client_close_Close( IClosable *i )
{
    struct http_client *c = impl_from_IClosable( i );
    IClosable *fcl = NULL;
    EnterCriticalSection( &c->cs );
    c->closed = TRUE;
    LeaveCriticalSection( &c->cs );
    if (c->filter && SUCCEEDED(IHttpFilter_QueryInterface( c->filter, &IID_IClosable, (void **)&fcl )))
    {
        IClosable_Close( fcl );
        IClosable_Release( fcl );
    }
    return S_OK;
}
static const IClosableVtbl client_close_vtbl =
{ client_close_QueryInterface, client_close_AddRef, client_close_Release, client_close_GetIids, client_close_GetRuntimeClassName, client_close_GetTrustLevel, client_close_Close };

DEFINE_IINSPECTABLE( client_str, IStringable, struct http_client, IHttpClient_iface )
static HRESULT WINAPI client_str_ToString( IStringable *i, HSTRING *v )
{ return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpClient, v ); }
static const IStringableVtbl client_str_vtbl =
{ client_str_QueryInterface, client_str_AddRef, client_str_Release, client_str_GetIids, client_str_GetRuntimeClassName, client_str_GetTrustLevel, client_str_ToString };

HRESULT http_client_create( IHttpFilter *filter, IHttpClient **out )
{
    struct http_client *c;
    IHttpFilter *use_filter = NULL;
    HRESULT hr;

    *out = NULL;
    if (!(c = calloc( 1, sizeof(*c) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = request_headers_create( &c->default_headers ))) { free( c ); return hr; }

    if (filter)
        IHttpFilter_AddRef( (use_filter = filter) );
    else
    {
        IHttpBaseProtocolFilter *bf = NULL;
        if (FAILED(hr = http_base_filter_create( &bf )))
        {
            IHttpRequestHeaderCollection_Release( c->default_headers );
            free( c );
            return hr;
        }
        hr = IHttpBaseProtocolFilter_QueryInterface( bf, &IID_IHttpFilter, (void **)&use_filter );
        IHttpBaseProtocolFilter_Release( bf );
        if (FAILED(hr))
        {
            IHttpRequestHeaderCollection_Release( c->default_headers );
            free( c );
            return hr;
        }
    }

    c->IHttpClient_iface.lpVtbl = &client_vtbl;
    c->IHttpClient2_iface.lpVtbl = &client2_vtbl;
    c->IHttpClient3_iface.lpVtbl = &client3_vtbl;
    c->IClosable_iface.lpVtbl = &client_close_vtbl;
    c->IStringable_iface.lpVtbl = &client_str_vtbl;
    if (FAILED(hr = weak_reference_source_init( &c->weak_source, (IUnknown *)&c->IHttpClient_iface )))
    {
        IHttpFilter_Release( use_filter );
        IHttpRequestHeaderCollection_Release( c->default_headers );
        free( c );
        return hr;
    }
    c->filter = use_filter;
    InitializeCriticalSectionEx( &c->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    *out = &c->IHttpClient_iface;
    return S_OK;
}

static HRESULT client_activate( IInspectable **out )
{ return http_client_create( NULL, (IHttpClient **)out ); }
static HRESULT WINAPI client_fac_Create( IHttpClientFactory *f, IHttpFilter *filter, IHttpClient **v )
{
    if (!filter) return E_INVALIDARG;
    return http_client_create( filter, v );
}
DEFINE_STATICS_IINSPECTABLE( client_fac, IHttpClientFactory )
static const IHttpClientFactoryVtbl client_fac_vtbl =
{ client_fac_QueryInterface, client_fac_AddRef, client_fac_Release, client_fac_GetIids, client_fac_GetRuntimeClassName, client_fac_GetTrustLevel, client_fac_Create };

static struct static_factory client_sf =
{
    { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpClient, client_activate, 1,
    { { &IID_IHttpClientFactory, { &client_fac_vtbl, &client_sf } } },
};

IActivationFactory *http_client_factory = &client_sf.IActivationFactory_iface;
