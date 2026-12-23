/*
 * WinRT Windows.Web.Http.Filters.HttpBaseProtocolFilter over WinHTTP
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

WINE_DEFAULT_DEBUG_CHANNEL(http);

#define MAX_REDIRECTS 50

/* ---- HttpCacheControl ---- */

struct cache_control
{
    IHttpCacheControl IHttpCacheControl_iface;
    LONG ref;
    LONG read_behavior;
    LONG write_behavior;
};

static inline struct cache_control *cc_from_iface( IHttpCacheControl *i )
{ return CONTAINING_RECORD( i, struct cache_control, IHttpCacheControl_iface ); }

static HRESULT WINAPI cc_QI( IHttpCacheControl *i, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpCacheControl ))
    { IHttpCacheControl_AddRef( (*out = i) ); return S_OK; }
    return E_NOINTERFACE;
}
static ULONG WINAPI cc_AddRef( IHttpCacheControl *i ) { return InterlockedIncrement( &cc_from_iface( i )->ref ); }
static ULONG WINAPI cc_Release( IHttpCacheControl *i )
{
    struct cache_control *c = cc_from_iface( i );
    ULONG ref = InterlockedDecrement( &c->ref );
    if (!ref) free( c );
    return ref;
}
static HRESULT WINAPI cc_GetIids( IHttpCacheControl *i, ULONG *cnt, IID **iids )
{
    IID *l;
    if (!cnt || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( sizeof(*l) ))) return E_OUTOFMEMORY;
    *l = IID_IHttpCacheControl; *cnt = 1; *iids = l; return S_OK;
}
static HRESULT WINAPI cc_GetRCN( IHttpCacheControl *i, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Web_Http_Filters_HttpCacheControl, n ); }
static HRESULT WINAPI cc_GetTL( IHttpCacheControl *i, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }
static HRESULT WINAPI cc_get_ReadBehavior( IHttpCacheControl *i, HttpCacheReadBehavior *v )
{ if (!v) return E_POINTER; *v = (HttpCacheReadBehavior)InterlockedCompareExchange( &cc_from_iface( i )->read_behavior, 0, 0 ); return S_OK; }
static HRESULT WINAPI cc_put_ReadBehavior( IHttpCacheControl *i, HttpCacheReadBehavior v )
{ InterlockedExchange( &cc_from_iface( i )->read_behavior, v ); return S_OK; }
static HRESULT WINAPI cc_get_WriteBehavior( IHttpCacheControl *i, HttpCacheWriteBehavior *v )
{ if (!v) return E_POINTER; *v = (HttpCacheWriteBehavior)InterlockedCompareExchange( &cc_from_iface( i )->write_behavior, 0, 0 ); return S_OK; }
static HRESULT WINAPI cc_put_WriteBehavior( IHttpCacheControl *i, HttpCacheWriteBehavior v )
{ InterlockedExchange( &cc_from_iface( i )->write_behavior, v ); return S_OK; }

static const IHttpCacheControlVtbl cache_control_vtbl =
{
    cc_QI, cc_AddRef, cc_Release, cc_GetIids, cc_GetRCN, cc_GetTL,
    cc_get_ReadBehavior, cc_put_ReadBehavior, cc_get_WriteBehavior, cc_put_WriteBehavior,
};

/* ---- HttpBaseProtocolFilter ---- */

struct http_filter
{
    IHttpBaseProtocolFilter IHttpBaseProtocolFilter_iface;
    IHttpBaseProtocolFilter2 IHttpBaseProtocolFilter2_iface;
    IHttpBaseProtocolFilter3 IHttpBaseProtocolFilter3_iface;
    IHttpBaseProtocolFilter4 IHttpBaseProtocolFilter4_iface;
    IHttpBaseProtocolFilter5 IHttpBaseProtocolFilter5_iface;
    IHttpFilter IHttpFilter_iface;
    IClosable IClosable_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    BOOL closed;
    LONG allow_auto_redirect;
    LONG allow_ui;
    LONG automatic_decompression;
    LONG use_proxy;
    LONG max_connections;
    LONG max_version;
    LONG cookie_usage;
    LONG next_token;

    IHttpCacheControl *cache_control;
    IHttpCookieManager *cookie_manager;
    IVector_ChainValidationResult *ignorable_errors;
    ICertificate *client_cert;
    IPasswordCredential *proxy_cred;
    IPasswordCredential *server_cred;
};

static inline struct http_filter *filter_from_iface( IHttpBaseProtocolFilter *iface )
{ return CONTAINING_RECORD( iface, struct http_filter, IHttpBaseProtocolFilter_iface ); }

static HRESULT WINAPI filter_QI( IHttpBaseProtocolFilter *iface, REFIID iid, void **out )
{
    struct http_filter *f = filter_from_iface( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter ))
        *out = &f->IHttpBaseProtocolFilter_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter2 ))
        *out = &f->IHttpBaseProtocolFilter2_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter3 ))
        *out = &f->IHttpBaseProtocolFilter3_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter4 ))
        *out = &f->IHttpBaseProtocolFilter4_iface;
    else if (IsEqualGUID( iid, &IID_IHttpBaseProtocolFilter5 ))
        *out = &f->IHttpBaseProtocolFilter5_iface;
    else if (IsEqualGUID( iid, &IID_IHttpFilter ))
        *out = &f->IHttpFilter_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &f->IClosable_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI filter_AddRef( IHttpBaseProtocolFilter *iface )
{ return InterlockedIncrement( &filter_from_iface( iface )->ref ); }
static ULONG WINAPI filter_Release( IHttpBaseProtocolFilter *iface )
{
    struct http_filter *f = filter_from_iface( iface );
    ULONG ref = InterlockedDecrement( &f->ref );
    if (!ref)
    {
        if (f->cache_control) IHttpCacheControl_Release( f->cache_control );
        if (f->cookie_manager) IHttpCookieManager_Release( f->cookie_manager );
        if (f->ignorable_errors) IVector_ChainValidationResult_Release( f->ignorable_errors );
        if (f->client_cert) ICertificate_Release( f->client_cert );
        if (f->proxy_cred) IPasswordCredential_Release( f->proxy_cred );
        if (f->server_cred) IPasswordCredential_Release( f->server_cred );
        DeleteCriticalSection( &f->cs );
        free( f );
    }
    return ref;
}
static HRESULT WINAPI filter_GetIids( IHttpBaseProtocolFilter *iface, ULONG *cnt, IID **iids )
{
    static const IID *const list[] =
    {
        &IID_IHttpBaseProtocolFilter, &IID_IHttpBaseProtocolFilter2,
        &IID_IHttpBaseProtocolFilter3, &IID_IHttpBaseProtocolFilter4,
        &IID_IHttpBaseProtocolFilter5, &IID_IHttpFilter, &IID_IClosable
    };
    IID *out;
    unsigned int i;
    if (!cnt || !iids) return E_POINTER;
    if (!(out = CoTaskMemAlloc( ARRAY_SIZE(list) * sizeof(IID) ))) return E_OUTOFMEMORY;
    for (i = 0; i < ARRAY_SIZE(list); i++) out[i] = *list[i];
    *cnt = ARRAY_SIZE(list);
    *iids = out;
    return S_OK;
}
static HRESULT WINAPI filter_GetRCN( IHttpBaseProtocolFilter *iface, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter, n ); }
static HRESULT WINAPI filter_GetTL( IHttpBaseProtocolFilter *iface, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }

static HRESULT get_iface_field( struct http_filter *f, IUnknown **field, IUnknown **out )
{
    if (!out) return E_POINTER;
    EnterCriticalSection( &f->cs );
    if ((*out = *field)) IUnknown_AddRef( *out );
    LeaveCriticalSection( &f->cs );
    return S_OK;
}
static HRESULT set_iface_field( struct http_filter *f, IUnknown **field, IUnknown *val )
{
    IUnknown *old;
    if (val) IUnknown_AddRef( val );
    EnterCriticalSection( &f->cs );
    old = *field;
    *field = val;
    LeaveCriticalSection( &f->cs );
    if (old) IUnknown_Release( old );
    return S_OK;
}

#define FILTER_BOOL_PROP( name, field )                                                  \
static HRESULT WINAPI filter_get_##name( IHttpBaseProtocolFilter *i, boolean *v )        \
{ if (!v) return E_POINTER; *v = !!InterlockedCompareExchange( &filter_from_iface( i )->field, 0, 0 ); return S_OK; } \
static HRESULT WINAPI filter_put_##name( IHttpBaseProtocolFilter *i, boolean v )         \
{ InterlockedExchange( &filter_from_iface( i )->field, !!v ); return S_OK; }

FILTER_BOOL_PROP( AllowAutoRedirect, allow_auto_redirect )
FILTER_BOOL_PROP( AllowUI, allow_ui )
FILTER_BOOL_PROP( AutomaticDecompression, automatic_decompression )
FILTER_BOOL_PROP( UseProxy, use_proxy )

static HRESULT WINAPI filter_get_CacheControl( IHttpBaseProtocolFilter *i, IHttpCacheControl **v )
{ if (!v) return E_POINTER; IHttpCacheControl_AddRef( (*v = filter_from_iface( i )->cache_control) ); return S_OK; }
static HRESULT WINAPI filter_get_CookieManager( IHttpBaseProtocolFilter *i, IHttpCookieManager **v )
{ if (!v) return E_POINTER; IHttpCookieManager_AddRef( (*v = filter_from_iface( i )->cookie_manager) ); return S_OK; }
static HRESULT WINAPI filter_get_ClientCertificate( IHttpBaseProtocolFilter *i, ICertificate **v )
{ struct http_filter *f = filter_from_iface( i ); return get_iface_field( f, (IUnknown **)&f->client_cert, (IUnknown **)v ); }
static HRESULT WINAPI filter_put_ClientCertificate( IHttpBaseProtocolFilter *i, ICertificate *v )
{ struct http_filter *f = filter_from_iface( i ); return set_iface_field( f, (IUnknown **)&f->client_cert, (IUnknown *)v ); }
static HRESULT WINAPI filter_get_IgnorableErrors( IHttpBaseProtocolFilter *i, IVector_ChainValidationResult **v )
{ if (!v) return E_POINTER; IVector_ChainValidationResult_AddRef( (*v = filter_from_iface( i )->ignorable_errors) ); return S_OK; }
static HRESULT WINAPI filter_get_MaxConnections( IHttpBaseProtocolFilter *i, UINT32 *v )
{ if (!v) return E_POINTER; *v = (UINT32)InterlockedCompareExchange( &filter_from_iface( i )->max_connections, 0, 0 ); return S_OK; }
static HRESULT WINAPI filter_put_MaxConnections( IHttpBaseProtocolFilter *i, UINT32 v )
{ if (!v) return E_INVALIDARG; InterlockedExchange( &filter_from_iface( i )->max_connections, (LONG)v ); return S_OK; }
static HRESULT WINAPI filter_get_ProxyCredential( IHttpBaseProtocolFilter *i, IPasswordCredential **v )
{ struct http_filter *f = filter_from_iface( i ); return get_iface_field( f, (IUnknown **)&f->proxy_cred, (IUnknown **)v ); }
static HRESULT WINAPI filter_put_ProxyCredential( IHttpBaseProtocolFilter *i, IPasswordCredential *v )
{ struct http_filter *f = filter_from_iface( i ); return set_iface_field( f, (IUnknown **)&f->proxy_cred, (IUnknown *)v ); }
static HRESULT WINAPI filter_get_ServerCredential( IHttpBaseProtocolFilter *i, IPasswordCredential **v )
{ struct http_filter *f = filter_from_iface( i ); return get_iface_field( f, (IUnknown **)&f->server_cred, (IUnknown **)v ); }
static HRESULT WINAPI filter_put_ServerCredential( IHttpBaseProtocolFilter *i, IPasswordCredential *v )
{ struct http_filter *f = filter_from_iface( i ); return set_iface_field( f, (IUnknown **)&f->server_cred, (IUnknown *)v ); }

static const IHttpBaseProtocolFilterVtbl filter_vtbl =
{
    filter_QI, filter_AddRef, filter_Release, filter_GetIids, filter_GetRCN, filter_GetTL,
    filter_get_AllowAutoRedirect, filter_put_AllowAutoRedirect,
    filter_get_AllowUI, filter_put_AllowUI,
    filter_get_AutomaticDecompression, filter_put_AutomaticDecompression,
    filter_get_CacheControl, filter_get_CookieManager,
    filter_get_ClientCertificate, filter_put_ClientCertificate,
    filter_get_IgnorableErrors,
    filter_get_MaxConnections, filter_put_MaxConnections,
    filter_get_ProxyCredential, filter_put_ProxyCredential,
    filter_get_ServerCredential, filter_put_ServerCredential,
    filter_get_UseProxy, filter_put_UseProxy,
};

DEFINE_IINSPECTABLE( filter2, IHttpBaseProtocolFilter2, struct http_filter, IHttpBaseProtocolFilter_iface )
static HRESULT WINAPI filter2_get_MaxVersion( IHttpBaseProtocolFilter2 *i, HttpVersion *v )
{ if (!v) return E_POINTER; *v = (HttpVersion)InterlockedCompareExchange( &impl_from_IHttpBaseProtocolFilter2( i )->max_version, 0, 0 ); return S_OK; }
static HRESULT WINAPI filter2_put_MaxVersion( IHttpBaseProtocolFilter2 *i, HttpVersion v )
{ InterlockedExchange( &impl_from_IHttpBaseProtocolFilter2( i )->max_version, v ); return S_OK; }
static const IHttpBaseProtocolFilter2Vtbl filter2_vtbl =
{ filter2_QueryInterface, filter2_AddRef, filter2_Release, filter2_GetIids, filter2_GetRuntimeClassName, filter2_GetTrustLevel,
  filter2_get_MaxVersion, filter2_put_MaxVersion };

DEFINE_IINSPECTABLE( filter3, IHttpBaseProtocolFilter3, struct http_filter, IHttpBaseProtocolFilter_iface )
static HRESULT WINAPI filter3_get_CookieUsageBehavior( IHttpBaseProtocolFilter3 *i, HttpCookieUsageBehavior *v )
{ if (!v) return E_POINTER; *v = (HttpCookieUsageBehavior)InterlockedCompareExchange( &impl_from_IHttpBaseProtocolFilter3( i )->cookie_usage, 0, 0 ); return S_OK; }
static HRESULT WINAPI filter3_put_CookieUsageBehavior( IHttpBaseProtocolFilter3 *i, HttpCookieUsageBehavior v )
{ InterlockedExchange( &impl_from_IHttpBaseProtocolFilter3( i )->cookie_usage, v ); return S_OK; }
static const IHttpBaseProtocolFilter3Vtbl filter3_vtbl =
{ filter3_QueryInterface, filter3_AddRef, filter3_Release, filter3_GetIids, filter3_GetRuntimeClassName, filter3_GetTrustLevel,
  filter3_get_CookieUsageBehavior, filter3_put_CookieUsageBehavior };

DEFINE_IINSPECTABLE( filter4, IHttpBaseProtocolFilter4, struct http_filter, IHttpBaseProtocolFilter_iface )
static HRESULT WINAPI filter4_add_ServerCustomValidationRequested( IHttpBaseProtocolFilter4 *i,
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *h,
        EventRegistrationToken *token )
{
    struct http_filter *f = impl_from_IHttpBaseProtocolFilter4( i );
    if (!h || !token) return E_INVALIDARG;
    FIXME( "ServerCustomValidationRequested handler is stored only; custom validation callback is not invoked.\n" );
    token->value = InterlockedIncrement( &f->next_token );
    return S_OK;
}
static HRESULT WINAPI filter4_remove_ServerCustomValidationRequested( IHttpBaseProtocolFilter4 *i, EventRegistrationToken token )
{ return S_OK; }
static HRESULT WINAPI filter4_ClearAuthenticationCache( IHttpBaseProtocolFilter4 *i ) { return S_OK; }
static const IHttpBaseProtocolFilter4Vtbl filter4_vtbl =
{ filter4_QueryInterface, filter4_AddRef, filter4_Release, filter4_GetIids, filter4_GetRuntimeClassName, filter4_GetTrustLevel,
  filter4_add_ServerCustomValidationRequested, filter4_remove_ServerCustomValidationRequested, filter4_ClearAuthenticationCache };

DEFINE_IINSPECTABLE( filter5, IHttpBaseProtocolFilter5, struct http_filter, IHttpBaseProtocolFilter_iface )
static HRESULT WINAPI filter5_get_User( IHttpBaseProtocolFilter5 *i, IUser **v )
{ if (!v) return E_POINTER; *v = NULL; return S_OK; }
static const IHttpBaseProtocolFilter5Vtbl filter5_vtbl =
{ filter5_QueryInterface, filter5_AddRef, filter5_Release, filter5_GetIids, filter5_GetRuntimeClassName, filter5_GetTrustLevel,
  filter5_get_User };

/* ---- WinHTTP request execution ---- */

static BOOL is_content_header_name( const WCHAR *name )
{
    return !wcsicmp( name, L"Content-Type" ) || !wcsicmp( name, L"Content-Length" ) ||
           !wcsicmp( name, L"Content-Encoding" ) || !wcsicmp( name, L"Content-Language" ) ||
           !wcsicmp( name, L"Content-Disposition" ) || !wcsicmp( name, L"Content-Location" ) ||
           !wcsicmp( name, L"Content-Range" ) || !wcsicmp( name, L"Content-MD5" ) ||
           !wcsicmp( name, L"Expires" ) || !wcsicmp( name, L"Last-Modified" );
}

static DWORD compute_security_flags( struct http_filter *f )
{
    ChainValidationResult *items = NULL;
    UINT32 count = 0, i;
    DWORD flags = 0;

    cert_error_vector_get_snapshot( f->ignorable_errors, &items, &count );
    for (i = 0; i < count; i++)
    {
        switch (items[i])
        {
        case ChainValidationResult_Untrusted: flags |= SECURITY_FLAG_IGNORE_UNKNOWN_CA; break;
        case ChainValidationResult_Expired: flags |= SECURITY_FLAG_IGNORE_CERT_DATE_INVALID; break;
        case ChainValidationResult_InvalidName: flags |= SECURITY_FLAG_IGNORE_CERT_CN_INVALID; break;
        case ChainValidationResult_WrongUsage: flags |= SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE; break;
        default: break;
        }
    }
    free( items );
    return flags;
}

static void report_stage( struct http_async_op *op, HttpProgressStage stage, UINT64 sent,
                          UINT64 total_send, BOOL has_send_total, UINT64 recv,
                          UINT64 total_recv, BOOL has_recv_total )
{
    HttpProgress prog = {0};
    if (!op) return;
    prog.Stage = stage;
    prog.BytesSent = sent;
    prog.BytesReceived = recv;
    if (has_send_total) box_uint64( total_send, &prog.TotalBytesToSend );
    if (has_recv_total) box_uint64( total_recv, &prog.TotalBytesToReceive );
    http_async_op_report_http_progress( op, &prog );
    if (prog.TotalBytesToSend) IReference_UINT64_Release( prog.TotalBytesToSend );
    if (prog.TotalBytesToReceive) IReference_UINT64_Release( prog.TotalBytesToReceive );
}

static HRESULT read_content_bytes( IHttpContent *content, struct http_async_op *outer,
                                   BYTE **out_data, UINT32 *out_len )
{
    IAsyncOperationWithProgress_IBuffer_UINT64 *op = NULL;
    IBuffer *buf = NULL;
    BYTE *ptr = NULL;
    UINT32 len = 0;
    HRESULT hr;

    *out_data = NULL;
    *out_len = 0;
    if (!content) return S_OK;
    if (FAILED(hr = IHttpContent_ReadAsBufferAsync( content, &op ))) return hr;
    hr = http_async_await( op, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64, outer );
    if (SUCCEEDED(hr))
        hr = IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( op, &buf );
    IAsyncOperationWithProgress_IBuffer_UINT64_Release( op );
    if (FAILED(hr) || !buf) return hr;

    if (SUCCEEDED(hr = get_buffer_bytes( buf, &ptr, &len )) && len)
    {
        if (!(*out_data = malloc( len ))) hr = E_OUTOFMEMORY;
        else { memcpy( *out_data, ptr, len ); *out_len = len; }
    }
    IBuffer_Release( buf );
    return hr;
}

static HRESULT add_headers_from_map( HINTERNET hreq, IInspectable *headers_obj, BOOL skip_auth,
                                     BOOL skip_cookie, BOOL skip_host, BOOL *saw_cookie )
{
    IIterable_IKeyValuePair_HSTRING_HSTRING *iterable = NULL;
    IIterator_IKeyValuePair_HSTRING_HSTRING *it = NULL;
    boolean has = FALSE;
    HRESULT hr = S_OK;

    if (!headers_obj) return S_OK;
    if (FAILED(IInspectable_QueryInterface( headers_obj, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING, (void **)&iterable )))
        return S_OK;
    if (SUCCEEDED(IIterable_IKeyValuePair_HSTRING_HSTRING_First( iterable, &it )) &&
        SUCCEEDED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( it, &has )))
    {
        while (has)
        {
            IKeyValuePair_HSTRING_HSTRING *pair = NULL;
            HSTRING hk = NULL, hv = NULL;
            UINT32 klen = 0, vlen = 0;
            const WCHAR *k, *v;
            if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( it, &pair ))) break;
            IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &hk );
            IKeyValuePair_HSTRING_HSTRING_get_Value( pair, &hv );
            IKeyValuePair_HSTRING_HSTRING_Release( pair );
            k = WindowsGetStringRawBuffer( hk, &klen );
            v = WindowsGetStringRawBuffer( hv, &vlen );
            if (k && klen)
            {
                if (!is_http_token( k, klen ) || !is_valid_header_value( v ? v : L"", vlen ))
                {
                    WindowsDeleteString( hk );
                    WindowsDeleteString( hv );
                    hr = E_INVALIDARG;
                    break;
                }
                if (!(skip_auth && (!wcsicmp( k, L"Authorization" ) || !wcsicmp( k, L"Proxy-Authorization" ))) &&
                    !(skip_cookie && !wcsicmp( k, L"Cookie" )) &&
                    !(skip_host && !wcsicmp( k, L"Host" )))
                {
                    if (saw_cookie && !wcsicmp( k, L"Cookie" )) *saw_cookie = TRUE;
                    if (wcsicmp( k, L"Content-Length" )) /* WinHttpSendRequest sets Content-Length */
                    {
                        SIZE_T line_len = (SIZE_T)klen + 2 + vlen + 2;
                        WCHAR *line = malloc( (line_len + 1) * sizeof(WCHAR) );
                        if (line)
                        {
                            memcpy( line, k, klen * sizeof(WCHAR) );
                            line[klen] = ':';
                            line[klen + 1] = ' ';
                            if (vlen) memcpy( line + klen + 2, v, vlen * sizeof(WCHAR) );
                            line[klen + 2 + vlen] = '\r';
                            line[klen + 3 + vlen] = '\n';
                            line[line_len] = 0;
                            WinHttpAddRequestHeaders( hreq, line, (DWORD)line_len,
                                                      WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE );
                            free( line );
                        }
                        else
                        {
                            WindowsDeleteString( hk );
                            WindowsDeleteString( hv );
                            hr = E_OUTOFMEMORY;
                            break;
                        }
                    }
                }
            }
            WindowsDeleteString( hk );
            WindowsDeleteString( hv );
            if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( it, &has ))) break;
        }
    }
    if (it) IIterator_IKeyValuePair_HSTRING_HSTRING_Release( it );
    IIterable_IKeyValuePair_HSTRING_HSTRING_Release( iterable );
    return hr;
}

static void store_parsed_header( const WCHAR *name, const WCHAR *val,
                                 const WCHAR *scheme, const WCHAR *host,
                                 const WCHAR *path, BOOL use_cookies,
                                 IHttpResponseHeaderCollection *resp_hdrs,
                                 IHttpContentHeaderCollection *content_hdrs,
                                 WCHAR **out_location, BOOL *out_has_cl, UINT64 *out_cl,
                                 BOOL *out_cl_conflict )
{
    UINT32 nlen = wcslen( name ), vlen = wcslen( val );

    if (!is_http_token( name, nlen ) || !is_valid_header_value( val, vlen )) return;
    if (use_cookies && !wcsicmp( name, L"Set-Cookie" ))
        cookie_store_set_from_header( scheme, host, path, val );
    if (!wcsicmp( name, L"Location" ) && !*out_location)
        *out_location = wcsdup_len( val, vlen );
    if (!wcsicmp( name, L"Content-Length" ))
    {
        UINT64 cl = 0;
        if (http_parse_uint64( val, &cl ))
        {
            if (*out_has_cl && *out_cl != cl) *out_cl_conflict = TRUE;
            else { *out_has_cl = TRUE; *out_cl = cl; }
        }
    }
    {
        HSTRING hn = NULL, hv = NULL;
        boolean ok = FALSE;
        if (SUCCEEDED(WindowsCreateString( name, nlen, &hn )) &&
            SUCCEEDED(WindowsCreateString( val, vlen, &hv )))
        {
            if (is_content_header_name( name ) && content_hdrs)
                IHttpContentHeaderCollection_TryAppendWithoutValidation( content_hdrs, hn, hv, &ok );
            else if (resp_hdrs)
                IHttpResponseHeaderCollection_TryAppendWithoutValidation( resp_hdrs, hn, hv, &ok );
        }
        WindowsDeleteString( hn );
        WindowsDeleteString( hv );
    }
}

#define MAX_RESPONSE_HEADERS_BYTES (4u * 1024u * 1024u)

static HRESULT parse_and_store_response_headers( HINTERNET hreq, const WCHAR *scheme, const WCHAR *host,
                                                 const WCHAR *path, BOOL use_cookies,
                                                 IHttpResponseHeaderCollection *resp_hdrs,
                                                 IHttpContentHeaderCollection *content_hdrs,
                                                 WCHAR **out_location, BOOL *out_has_cl, UINT64 *out_cl )
{
    DWORD size = 0;
    WCHAR *raw = NULL, *p, *prev_name = NULL, *prev_val = NULL;
    BOOL cl_conflict = FALSE;
    HRESULT hr = S_OK;

    *out_location = NULL;
    *out_has_cl = FALSE;
    *out_cl = 0;

    WinHttpQueryHeaders( hreq, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                         NULL, &size, WINHTTP_NO_HEADER_INDEX );
    if (size < sizeof(WCHAR)) return S_OK;
    if (size > MAX_RESPONSE_HEADERS_BYTES) return http_hr_from_win32( ERROR_WINHTTP_INVALID_SERVER_RESPONSE );
    if (!(raw = malloc( size + sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    if (!WinHttpQueryHeaders( hreq, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                              raw, &size, WINHTTP_NO_HEADER_INDEX ))
    { free( raw ); return S_OK; }
    raw[size / sizeof(WCHAR)] = 0;

    /* Skip the status line */
    p = wcsstr( raw, L"\r\n" );
    if (!p) { free( raw ); return S_OK; }
    p += 2;

    while (*p)
    {
        WCHAR *eol = wcsstr( p, L"\r\n" );
        BOOL has_crlf = eol != NULL;
        if (!eol) eol = p + wcslen( p );
        if (eol == p) break;
        *eol = 0;

        if (*p == ' ' || *p == '\t')
        {
            /* Unfold obsolete line folding (RFC 7230 §3.2.4) into a single space. */
            if (prev_name && prev_val)
            {
                const WCHAR *cs = p, *ce = eol;
                SIZE_T olen, clen;
                WCHAR *merged;
                http_trim_ows( &cs, &ce );
                clen = (SIZE_T)(ce - cs);
                if (clen)
                {
                    olen = wcslen( prev_val );
                    if ((merged = malloc( (olen + 1 + clen + 1) * sizeof(WCHAR) )))
                    {
                        memcpy( merged, prev_val, olen * sizeof(WCHAR) );
                        merged[olen] = ' ';
                        memcpy( merged + olen + 1, cs, clen * sizeof(WCHAR) );
                        merged[olen + 1 + clen] = 0;
                        free( prev_val );
                        prev_val = merged;
                    }
                    else { hr = E_OUTOFMEMORY; break; }
                }
            }
        }
        else
        {
            WCHAR *colon = wcschr( p, ':' );
            if (prev_name && prev_val)
            {
                store_parsed_header( prev_name, prev_val, scheme, host, path, use_cookies,
                                     resp_hdrs, content_hdrs, out_location, out_has_cl, out_cl, &cl_conflict );
                free( prev_name ); free( prev_val );
                prev_name = prev_val = NULL;
            }
            if (colon)
            {
                const WCHAR *ns = p, *ne = colon, *vs = colon + 1, *ve = eol;
                http_trim_ows( &ns, &ne );
                http_trim_ows( &vs, &ve );
                prev_name = wcsdup_len( ns, (SIZE_T)(ne - ns) );
                prev_val = wcsdup_len( vs, (SIZE_T)(ve - vs) );
                if (!prev_name || !prev_val) { hr = E_OUTOFMEMORY; break; }
            }
        }
        if (!has_crlf) break;
        p = eol + 2;
    }
    if (SUCCEEDED(hr) && prev_name && prev_val)
        store_parsed_header( prev_name, prev_val, scheme, host, path, use_cookies,
                             resp_hdrs, content_hdrs, out_location, out_has_cl, out_cl, &cl_conflict );
    free( prev_name );
    free( prev_val );
    free( raw );
    if (SUCCEEDED(hr) && cl_conflict)
        hr = http_hr_from_win32( ERROR_WINHTTP_INVALID_SERVER_RESPONSE );
    return hr;
}

struct active_transfer
{
    CRITICAL_SECTION cs;
    HINTERNET hsession;
    HINTERNET hconnect;
    HINTERNET hrequest;
};

static void active_transfer_close( struct active_transfer *tr )
{
    HINTERNET hreq, hconn, hses;
    EnterCriticalSection( &tr->cs );
    hreq = tr->hrequest; tr->hrequest = NULL;
    hconn = tr->hconnect; tr->hconnect = NULL;
    hses = tr->hsession; tr->hsession = NULL;
    LeaveCriticalSection( &tr->cs );
    if (hreq) WinHttpCloseHandle( hreq );
    if (hconn) WinHttpCloseHandle( hconn );
    if (hses) WinHttpCloseHandle( hses );
}

struct filter_send_ctx
{
    struct http_filter *filter;
    IHttpRequestMessage *request;
    HttpCompletionOption option;
    struct active_transfer tr;
};

static void free_filter_send_ctx( void *p )
{
    struct filter_send_ctx *ctx = p;
    active_transfer_close( &ctx->tr );
    DeleteCriticalSection( &ctx->tr.cs );
    IHttpBaseProtocolFilter_Release( &ctx->filter->IHttpBaseProtocolFilter_iface );
    IHttpRequestMessage_Release( ctx->request );
    free( ctx );
}

static HRESULT resolve_redirect_uri( IUriRuntimeClass *cur_uri, const WCHAR *scheme, const WCHAR *host,
                                     INT32 port, BOOL is_https, const WCHAR *path,
                                     const WCHAR *location, IUriRuntimeClass **out )
{
    HSTRING hloc = NULL;
    WCHAR *combined = NULL;
    const WCHAR *p;
    HRESULT hr = E_FAIL;

    *out = NULL;
    if (SUCCEEDED(WindowsCreateString( location, wcslen( location ), &hloc )))
    {
        hr = IUriRuntimeClass_CombineUri( cur_uri, hloc, out );
        WindowsDeleteString( hloc );
        if (SUCCEEDED(hr) && *out) return S_OK;
        *out = NULL;
    }
    /* Fallback when IUriRuntimeClass::CombineUri is unimplemented (Wine's iertutil stub returns E_NOTIMPL). */
    if (hr != E_NOTIMPL) return hr;

    for (p = location; (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                       (p > location && ((*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.')); p++)
        ;
    if (p > location && !wcsncmp( p, L"://", 3 ))
        return create_uri_from_string( location, out );

    if (location[0] == '/' && location[1] == '/')
    {
        SIZE_T len = wcslen( scheme ) + 1 + wcslen( location ) + 1;
        if (!(combined = malloc( len * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        swprintf( combined, len, L"%s:%s", scheme, location );
    }
    else
    {
        WCHAR port_buf[16] = L"";
        BOOL ipv6 = wcschr( host, ':' ) != NULL && host[0] != '[';
        const WCHAR *base_path = path && *path ? path : L"/";
        SIZE_T dir_len = 0, len;

        if (port != (is_https ? 443 : 80))
            swprintf( port_buf, ARRAY_SIZE(port_buf), L":%d", port );
        if (location[0] != '/')
        {
            const WCHAR *slash = wcsrchr( base_path, '/' );
            dir_len = slash ? (SIZE_T)(slash - base_path + 1) : 0;
        }
        len = wcslen( scheme ) + 3 + (ipv6 ? 2 : 0) + wcslen( host ) + wcslen( port_buf ) + 1 + dir_len + wcslen( location ) + 1;
        if (!(combined = malloc( len * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        if (location[0] == '/')
            swprintf( combined, len, L"%s://%s%s%s%s%s", scheme, ipv6 ? L"[" : L"", host, ipv6 ? L"]" : L"", port_buf, location );
        else
            swprintf( combined, len, L"%s://%s%s%s%s%.*s%s", scheme, ipv6 ? L"[" : L"", host, ipv6 ? L"]" : L"", port_buf,
                      (int)dir_len, base_path, location );
    }
    hr = create_uri_from_string( combined, out );
    free( combined );
    return hr;
}

static HRESULT execute_filter_request( struct http_filter *f, IHttpRequestMessage *request,
                                       HttpCompletionOption option, struct http_async_op *op,
                                       struct active_transfer *tr, IHttpResponseMessage **out_resp )
{
    IUriRuntimeClass *cur_uri = NULL;
    IHttpMethod *method_obj = NULL;
    IHttpRequestHeaderCollection *req_hdrs = NULL;
    IHttpContent *req_content = NULL;
    WCHAR *method_str = NULL;
    BYTE *body_data = NULL;
    UINT32 body_len = 0;
    BOOL drop_body = FALSE, strip_auth = FALSE, strip_cookie = FALSE, strip_host = FALSE;
    int redirect_count = 0;
    HRESULT hr = S_OK;

    *out_resp = NULL;
    if (!request) return E_INVALIDARG;
    EnterCriticalSection( &f->cs );
    if (f->closed) { LeaveCriticalSection( &f->cs ); return RO_E_CLOSED; }
    LeaveCriticalSection( &f->cs );

    if (FAILED(hr = IHttpRequestMessage_get_RequestUri( request, &cur_uri )) || !cur_uri)
        return E_INVALIDARG;
    if (FAILED(hr = IHttpRequestMessage_get_Method( request, &method_obj )) || !method_obj)
    { IUriRuntimeClass_Release( cur_uri ); return E_INVALIDARG; }
    {
        HSTRING hm = NULL;
        hr = IHttpMethod_get_Method( method_obj, &hm );
        IHttpMethod_Release( method_obj );
        if (SUCCEEDED(hr)) { hr = wcsdup_hstring( hm, &method_str ); WindowsDeleteString( hm ); }
        if (FAILED(hr)) { IUriRuntimeClass_Release( cur_uri ); return hr; }
    }
    IHttpRequestMessage_get_Headers( request, &req_hdrs );
    IHttpRequestMessage_get_Content( request, &req_content );

    if (req_content)
    {
        hr = read_content_bytes( req_content, op, &body_data, &body_len );
        if (FAILED(hr)) goto cleanup;
    }

    for (;;)
    {
        HSTRING hscheme = NULL, hhost = NULL, hpath = NULL, hquery = NULL;
        WCHAR *scheme = NULL, *host = NULL, *path = NULL, *query = NULL, *path_q = NULL;
        INT32 port = 0;
        BOOL is_https, use_proxy, auto_decomp, allow_redir, use_cookies, saw_cookie = FALSE;
        DWORD access_type, req_flags, status = 0, sz, ver_sz, sec_flags;
        WCHAR ver_buf[32], reason_buf[256];
        HINTERNET hses = NULL, hconn = NULL, hreq = NULL;
        WCHAR *location = NULL;
        BOOL has_cl = FALSE;
        UINT64 content_len = 0;
        IHttpResponseHeaderCollection *tmp_resp_hdrs = NULL;
        IHttpContentHeaderCollection *tmp_ct_hdrs = NULL;
        IHttpResponseMessage *resp = NULL;
        HttpVersion http_ver = HttpVersion_Http11;

        if (op && http_async_op_is_canceled( op )) { hr = HRESULT_FROM_WIN32( ERROR_CANCELLED ); goto cleanup; }

        IUriRuntimeClass_get_SchemeName( cur_uri, &hscheme );
        IUriRuntimeClass_get_Host( cur_uri, &hhost );
        IUriRuntimeClass_get_Path( cur_uri, &hpath );
        IUriRuntimeClass_get_Query( cur_uri, &hquery );
        IUriRuntimeClass_get_Port( cur_uri, &port );
        wcsdup_hstring( hscheme, &scheme );
        wcsdup_hstring( hhost, &host );
        wcsdup_hstring( hpath, &path );
        wcsdup_hstring( hquery, &query );
        WindowsDeleteString( hscheme );
        WindowsDeleteString( hhost );
        WindowsDeleteString( hpath );
        WindowsDeleteString( hquery );

        is_https = scheme && !wcsicmp( scheme, L"https" );
        if (!scheme || (wcsicmp( scheme, L"http" ) && !is_https))
        {
            free( scheme ); free( host ); free( path ); free( query );
            hr = E_INVALIDARG;
            goto cleanup;
        }
        if (port <= 0) port = is_https ? 443 : 80;
        {
            SIZE_T plen = wcslen( path && *path ? path : L"/" );
            SIZE_T qlen = query ? wcslen( query ) : 0;
            path_q = malloc( (plen + qlen + 1) * sizeof(WCHAR) );
            if (path_q)
            {
                memcpy( path_q, path && *path ? path : L"/", plen * sizeof(WCHAR) );
                if (qlen) memcpy( path_q + plen, query, qlen * sizeof(WCHAR) );
                path_q[plen + qlen] = 0;
            }
        }

        use_proxy = !!InterlockedCompareExchange( &f->use_proxy, 0, 0 );
        auto_decomp = !!InterlockedCompareExchange( &f->automatic_decompression, 0, 0 );
        allow_redir = !!InterlockedCompareExchange( &f->allow_auto_redirect, 0, 0 );
        use_cookies = InterlockedCompareExchange( &f->cookie_usage, 0, 0 ) == HttpCookieUsageBehavior_Default;

        report_stage( op, HttpProgressStage_DetectingProxy, 0, 0, FALSE, 0, 0, FALSE );
        access_type = use_proxy ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY;
        hses = WinHttpOpen( L"Windows.Web.Http", access_type, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
        if (!hses && use_proxy)
            hses = WinHttpOpen( L"Windows.Web.Http", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
        if (!hses)
        {
            hr = http_hr_from_win32( GetLastError() );
            goto hop_fail;
        }

        {
            DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            DWORD max_conns = (DWORD)InterlockedCompareExchange( &f->max_connections, 0, 0 );
            WinHttpSetOption( hses, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy) );
            WinHttpSetOption( hses, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &max_conns, sizeof(max_conns) );
            if (auto_decomp)
            {
                DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
                WinHttpSetOption( hses, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp) );
            }
        }

        report_stage( op, HttpProgressStage_ConnectingToServer, 0, 0, FALSE, 0, 0, FALSE );
        if (!(hconn = WinHttpConnect( hses, host, (INTERNET_PORT)port, 0 )))
        {
            hr = http_hr_from_win32( GetLastError() );
            goto hop_fail;
        }

        req_flags = is_https ? WINHTTP_FLAG_SECURE : 0;
        if (!(hreq = WinHttpOpenRequest( hconn, method_str, path_q ? path_q : L"/", NULL,
                                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, req_flags )))
        {
            hr = http_hr_from_win32( GetLastError() );
            goto hop_fail;
        }

        {
            DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
            WinHttpSetOption( hreq, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable) );
        }
        /* Security: only relax TLS checks explicitly listed in IgnorableServerCertificateErrors. */
        if (is_https)
        {
            sec_flags = compute_security_flags( f );
            if (sec_flags && !WinHttpSetOption( hreq, WINHTTP_OPTION_SECURITY_FLAGS, &sec_flags, sizeof(sec_flags) ))
            {
                hr = http_hr_from_win32( GetLastError() );
                goto hop_fail;
            }
        }

        if (tr)
        {
            EnterCriticalSection( &tr->cs );
            tr->hsession = hses;
            tr->hconnect = hconn;
            tr->hrequest = hreq;
            LeaveCriticalSection( &tr->cs );
        }

        if (op && http_async_op_is_canceled( op )) { hr = HRESULT_FROM_WIN32( ERROR_CANCELLED ); goto hop_fail; }

        if (FAILED(hr = add_headers_from_map( hreq, (IInspectable *)req_hdrs, strip_auth, strip_cookie, strip_host, &saw_cookie )))
            goto hop_fail;
        if (!drop_body && req_content)
        {
            IHttpContentHeaderCollection *ch = NULL;
            if (SUCCEEDED(IHttpContent_get_Headers( req_content, &ch )) && ch)
            {
                hr = add_headers_from_map( hreq, (IInspectable *)ch, FALSE, FALSE, FALSE, NULL );
                IHttpContentHeaderCollection_Release( ch );
                if (FAILED(hr)) goto hop_fail;
            }
        }
        if (use_cookies && !saw_cookie)
        {
            WCHAR *ck = NULL;
            cookie_store_get_header( scheme, host, path, &ck );
            if (ck && *ck && is_valid_header_value( ck, wcslen( ck ) ))
            {
                SIZE_T clen = wcslen( ck ) + 12;
                WCHAR *line = malloc( clen * sizeof(WCHAR) );
                if (line)
                {
                    swprintf( line, clen, L"Cookie: %s\r\n", ck );
                    WinHttpAddRequestHeaders( hreq, line, -1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE );
                    free( line );
                }
            }
            free( ck );
        }

        report_stage( op, HttpProgressStage_SendingHeaders, 0,
                      (!drop_body && body_len) ? body_len : 0, (!drop_body && body_len > 0), 0, 0, FALSE );
        {
            UINT32 send_len = drop_body ? 0 : body_len;
            if (!WinHttpSendRequest( hreq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                     WINHTTP_NO_REQUEST_DATA, 0, send_len, 0 ))
            {
                hr = http_hr_from_win32( GetLastError() );
                goto hop_fail;
            }
            if (send_len && body_data)
            {
                UINT32 sent = 0;
                while (sent < send_len)
                {
                    DWORD chunk = min( send_len - sent, 16384u ), written = 0;
                    if (op && http_async_op_is_canceled( op )) { hr = HRESULT_FROM_WIN32( ERROR_CANCELLED ); goto hop_fail; }
                    if (!WinHttpWriteData( hreq, body_data + sent, chunk, &written ))
                    {
                        hr = http_hr_from_win32( GetLastError() );
                        goto hop_fail;
                    }
                    if (!written)
                    {
                        hr = http_hr_from_win32( ERROR_WINHTTP_CONNECTION_ERROR );
                        goto hop_fail;
                    }
                    sent += written;
                    report_stage( op, HttpProgressStage_SendingContent, sent, send_len, TRUE, 0, 0, FALSE );
                }
            }
        }

        report_stage( op, HttpProgressStage_WaitingForResponse,
                      (!drop_body ? body_len : 0), (!drop_body ? body_len : 0), !drop_body && body_len > 0,
                      0, 0, FALSE );
        if (!WinHttpReceiveResponse( hreq, NULL ))
        {
            hr = http_hr_from_win32( GetLastError() );
            goto hop_fail;
        }
        report_stage( op, HttpProgressStage_ReceivingHeaders,
                      (!drop_body ? body_len : 0), (!drop_body ? body_len : 0), !drop_body && body_len > 0,
                      0, 0, FALSE );

        sz = sizeof(status);
        WinHttpQueryHeaders( hreq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX );
        reason_buf[0] = 0;
        sz = sizeof(reason_buf);
        WinHttpQueryHeaders( hreq, WINHTTP_QUERY_STATUS_TEXT,
                             WINHTTP_HEADER_NAME_BY_INDEX, reason_buf, &sz, WINHTTP_NO_HEADER_INDEX );
        ver_buf[0] = 0;
        ver_sz = sizeof(ver_buf);
        if (WinHttpQueryHeaders( hreq, WINHTTP_QUERY_VERSION,
                                 WINHTTP_HEADER_NAME_BY_INDEX, ver_buf, &ver_sz, WINHTTP_NO_HEADER_INDEX ))
        {
            if (wcsstr( ver_buf, L"2.0" )) http_ver = HttpVersion_Http20;
            else if (wcsstr( ver_buf, L"1.0" )) http_ver = HttpVersion_Http10;
            else http_ver = HttpVersion_Http11;
        }

        if (FAILED(hr = http_response_message_create( (HttpStatusCode)status, &resp ))) goto hop_fail;
        IHttpResponseMessage_put_Version( resp, http_ver );
        IHttpResponseMessage_put_Source( resp, HttpResponseMessageSource_Network );
        IHttpResponseMessage_put_RequestMessage( resp, request );
        if (reason_buf[0])
        {
            HSTRING hreason;
            if (SUCCEEDED(WindowsCreateString( reason_buf, wcslen( reason_buf ), &hreason )))
            { IHttpResponseMessage_put_ReasonPhrase( resp, hreason ); WindowsDeleteString( hreason ); }
        }
        IHttpResponseMessage_get_Headers( resp, &tmp_resp_hdrs );
        content_headers_create( &tmp_ct_hdrs );
        if (FAILED(hr = parse_and_store_response_headers( hreq, scheme, host, path, use_cookies,
                                                          tmp_resp_hdrs, tmp_ct_hdrs, &location, &has_cl, &content_len )))
            goto hop_fail;

        /* Handle redirects manually so Authorization/Host/Cookie are never leaked to another origin/host. */
        if (allow_redir && location && *location && redirect_count < MAX_REDIRECTS &&
            (status == 301 || status == 302 || status == 303 || status == 307 || status == 308))
        {
            IUriRuntimeClass *next_uri = NULL;
            HSTRING hns = NULL, hnh = NULL;
            INT32 next_port = 0;
            BOOL next_https = FALSE;

            resolve_redirect_uri( cur_uri, scheme, host, port, is_https, path, location, &next_uri );
            if (next_uri)
            {
                WCHAR *ns = NULL, *nh = NULL;
                IUriRuntimeClass_get_SchemeName( next_uri, &hns );
                IUriRuntimeClass_get_Host( next_uri, &hnh );
                IUriRuntimeClass_get_Port( next_uri, &next_port );
                wcsdup_hstring( hns, &ns );
                wcsdup_hstring( hnh, &nh );
                WindowsDeleteString( hns );
                WindowsDeleteString( hnh );
                next_https = ns && !wcsicmp( ns, L"https" );
                if (next_port <= 0) next_port = next_https ? 443 : 80;

                /* Disallow HTTPS -> HTTP downgrade redirect. */
                if (!(is_https && !next_https) && ns && (next_https || !wcsicmp( ns, L"http" )))
                {
                    if (wcsicmp( ns, scheme ) || wcsicmp( nh ? nh : L"", host ) || next_port != port)
                    {
                        strip_auth = TRUE;
                        strip_host = TRUE;
                    }
                    if (wcsicmp( ns, scheme ) || wcsicmp( nh ? nh : L"", host ))
                        strip_cookie = TRUE;

                    if ((status == 301 || status == 302 || status == 303) &&
                        wcsicmp( method_str, L"GET" ) && wcsicmp( method_str, L"HEAD" ))
                    {
                        free( method_str );
                        method_str = wcsdup_len( L"GET", 3 );
                        drop_body = TRUE;
                    }
                    redirect_count++;
                    IUriRuntimeClass_Release( cur_uri );
                    cur_uri = next_uri;
                    IHttpRequestMessage_put_RequestUri( request, cur_uri );

                    free( ns ); free( nh );
                    free( location );
                    if (tmp_resp_hdrs) IHttpResponseHeaderCollection_Release( tmp_resp_hdrs );
                    if (tmp_ct_hdrs) IHttpContentHeaderCollection_Release( tmp_ct_hdrs );
                    IHttpResponseMessage_Release( resp );
                    if (tr) active_transfer_close( tr );
                    else { if (hreq) WinHttpCloseHandle( hreq ); WinHttpCloseHandle( hconn ); WinHttpCloseHandle( hses ); }
                    free( scheme ); free( host ); free( path ); free( query ); free( path_q );
                    continue;
                }
                free( ns ); free( nh );
                IUriRuntimeClass_Release( next_uri );
            }
        }
        free( location );
        if (tmp_resp_hdrs) IHttpResponseHeaderCollection_Release( tmp_resp_hdrs );

        if (option == HttpCompletionOption_ResponseHeadersRead)
        {
            IHttpContent *sc = NULL;
            hr = http_response_stream_content_create( hses, hconn, hreq, &sc );
            if (SUCCEEDED(hr) && sc)
            {
                IHttpContentHeaderCollection *dest_ch = NULL;
                if (tr)
                {
                    EnterCriticalSection( &tr->cs );
                    tr->hsession = tr->hconnect = tr->hrequest = NULL;
                    LeaveCriticalSection( &tr->cs );
                }
                hses = hconn = hreq = NULL;
                if (SUCCEEDED(IHttpContent_get_Headers( sc, &dest_ch )) && dest_ch)
                {
                    IIterable_IKeyValuePair_HSTRING_HSTRING *itb = NULL;
                    IIterator_IKeyValuePair_HSTRING_HSTRING *it = NULL;
                    boolean has = FALSE;
                    if (tmp_ct_hdrs && SUCCEEDED(IHttpContentHeaderCollection_QueryInterface( tmp_ct_hdrs, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING, (void **)&itb )))
                    {
                        if (SUCCEEDED(IIterable_IKeyValuePair_HSTRING_HSTRING_First( itb, &it )) &&
                            SUCCEEDED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( it, &has )))
                        {
                            while (has)
                            {
                                IKeyValuePair_HSTRING_HSTRING *pair = NULL;
                                HSTRING hk = NULL, hv = NULL;
                                boolean ok = FALSE;
                                if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( it, &pair ))) break;
                                IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &hk );
                                IKeyValuePair_HSTRING_HSTRING_get_Value( pair, &hv );
                                IKeyValuePair_HSTRING_HSTRING_Release( pair );
                                IHttpContentHeaderCollection_TryAppendWithoutValidation( dest_ch, hk, hv, &ok );
                                WindowsDeleteString( hk ); WindowsDeleteString( hv );
                                if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( it, &has ))) break;
                            }
                        }
                        if (it) IIterator_IKeyValuePair_HSTRING_HSTRING_Release( it );
                        IIterable_IKeyValuePair_HSTRING_HSTRING_Release( itb );
                    }
                    IHttpContentHeaderCollection_Release( dest_ch );
                }
                IHttpResponseMessage_put_Content( resp, sc );
                IHttpContent_Release( sc );
            }
            if (tmp_ct_hdrs) IHttpContentHeaderCollection_Release( tmp_ct_hdrs );
            if (FAILED(hr))
            {
                if (tr) active_transfer_close( tr );
                else { if (hreq) WinHttpCloseHandle( hreq ); if (hconn) WinHttpCloseHandle( hconn ); if (hses) WinHttpCloseHandle( hses ); }
                IHttpResponseMessage_Release( resp );
            }
            else *out_resp = resp;
            free( scheme ); free( host ); free( path ); free( query ); free( path_q );
            goto cleanup;
        }
        else
        {
            BYTE *rdata = NULL;
            UINT32 rlen = 0, rcap = 0;
            IBuffer *rbuf = NULL;
            IHttpContent *bc = NULL;

            for (;;)
            {
                BYTE tmp[16384];
                DWORD got = 0;
                if (op && http_async_op_is_canceled( op )) { hr = HRESULT_FROM_WIN32( ERROR_CANCELLED ); break; }
                if (!WinHttpReadData( hreq, tmp, sizeof(tmp), &got ))
                {
                    hr = http_hr_from_win32( GetLastError() );
                    break;
                }
                if (!got) break;
                if (!http_bytes_reserve( &rdata, &rcap, rlen, got )) { hr = E_OUTOFMEMORY; break; }
                memcpy( rdata + rlen, tmp, got );
                rlen += got;
                report_stage( op, HttpProgressStage_ReceivingContent,
                              (!drop_body ? body_len : 0), (!drop_body ? body_len : 0), !drop_body && body_len > 0,
                              rlen, content_len, has_cl );
            }
            if (SUCCEEDED(hr) && SUCCEEDED(hr = create_buffer_from_bytes( rdata, rlen, &rbuf )))
            {
                hr = http_buffer_content_create( rbuf, 0, 0, FALSE, &bc );
                IBuffer_Release( rbuf );
            }
            free( rdata );
            if (SUCCEEDED(hr) && bc)
            {
                IHttpContentHeaderCollection *dest_ch = NULL;
                if (tmp_ct_hdrs && SUCCEEDED(IHttpContent_get_Headers( bc, &dest_ch )) && dest_ch)
                {
                    IIterable_IKeyValuePair_HSTRING_HSTRING *itb = NULL;
                    IIterator_IKeyValuePair_HSTRING_HSTRING *it = NULL;
                    boolean has = FALSE;
                    if (SUCCEEDED(IHttpContentHeaderCollection_QueryInterface( tmp_ct_hdrs, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING, (void **)&itb )))
                    {
                        if (SUCCEEDED(IIterable_IKeyValuePair_HSTRING_HSTRING_First( itb, &it )) &&
                            SUCCEEDED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_HasCurrent( it, &has )))
                        {
                            while (has)
                            {
                                IKeyValuePair_HSTRING_HSTRING *pair = NULL;
                                HSTRING hk = NULL, hv = NULL;
                                boolean ok = FALSE;
                                if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_get_Current( it, &pair ))) break;
                                IKeyValuePair_HSTRING_HSTRING_get_Key( pair, &hk );
                                IKeyValuePair_HSTRING_HSTRING_get_Value( pair, &hv );
                                IKeyValuePair_HSTRING_HSTRING_Release( pair );
                                IHttpContentHeaderCollection_TryAppendWithoutValidation( dest_ch, hk, hv, &ok );
                                WindowsDeleteString( hk ); WindowsDeleteString( hv );
                                if (FAILED(IIterator_IKeyValuePair_HSTRING_HSTRING_MoveNext( it, &has ))) break;
                            }
                        }
                        if (it) IIterator_IKeyValuePair_HSTRING_HSTRING_Release( it );
                        IIterable_IKeyValuePair_HSTRING_HSTRING_Release( itb );
                    }
                    IHttpContentHeaderCollection_Release( dest_ch );
                }
                IHttpResponseMessage_put_Content( resp, bc );
                IHttpContent_Release( bc );
            }
            if (tmp_ct_hdrs) IHttpContentHeaderCollection_Release( tmp_ct_hdrs );
            if (tr) active_transfer_close( tr );
            else { if (hreq) WinHttpCloseHandle( hreq ); WinHttpCloseHandle( hconn ); WinHttpCloseHandle( hses ); }
            free( scheme ); free( host ); free( path ); free( query ); free( path_q );
            if (SUCCEEDED(hr)) *out_resp = resp;
            else IHttpResponseMessage_Release( resp );
            goto cleanup;
        }

hop_fail:
        if (tmp_resp_hdrs) IHttpResponseHeaderCollection_Release( tmp_resp_hdrs );
        if (tmp_ct_hdrs) IHttpContentHeaderCollection_Release( tmp_ct_hdrs );
        if (resp) IHttpResponseMessage_Release( resp );
        free( location );
        if (tr) active_transfer_close( tr );
        else
        {
            if (hreq) WinHttpCloseHandle( hreq );
            if (hconn) WinHttpCloseHandle( hconn );
            if (hses) WinHttpCloseHandle( hses );
        }
        free( scheme ); free( host ); free( path ); free( query ); free( path_q );
        goto cleanup;
    }

cleanup:
    free( body_data );
    free( method_str );
    if (cur_uri) IUriRuntimeClass_Release( cur_uri );
    if (req_hdrs) IHttpRequestHeaderCollection_Release( req_hdrs );
    if (req_content) IHttpContent_Release( req_content );
    return hr;
}

static HRESULT filter_send_worker( struct http_async_op *op, void *p, IUnknown **obj, HSTRING *str, UINT64 *u64 )
{
    struct filter_send_ctx *ctx = p;
    IHttpResponseMessage *resp = NULL;
    HRESULT hr = execute_filter_request( ctx->filter, ctx->request, ctx->option, op, &ctx->tr, &resp );
    if (SUCCEEDED(hr)) *obj = (IUnknown *)resp;
    return hr;
}

BOOL http_is_own_base_filter( IHttpFilter *filter, IHttpBaseProtocolFilter **out )
{
    IHttpBaseProtocolFilter *bf = NULL;
    *out = NULL;
    if (!filter) return FALSE;
    if (SUCCEEDED(IHttpFilter_QueryInterface( filter, &IID_IHttpBaseProtocolFilter, (void **)&bf )))
    {
        if (bf->lpVtbl == &filter_vtbl)
        {
            *out = bf;
            return TRUE;
        }
        IHttpBaseProtocolFilter_Release( bf );
    }
    return FALSE;
}

HRESULT http_base_filter_send_request( IHttpBaseProtocolFilter *filter, IHttpRequestMessage *request,
                                       HttpCompletionOption option,
                                       struct http_async_op *op, IHttpResponseMessage **out_resp )
{
    struct http_filter *f = filter_from_iface( filter );
    return execute_filter_request( f, request, option, op, NULL, out_resp );
}

DEFINE_IINSPECTABLE( http_filter, IHttpFilter, struct http_filter, IHttpBaseProtocolFilter_iface )

static HRESULT WINAPI http_filter_SendRequestAsync( IHttpFilter *iface, IHttpRequestMessage *request,
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **operation )
{
    struct http_filter *f = impl_from_IHttpFilter( iface );
    struct filter_send_ctx *ctx;

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!request) return E_INVALIDARG;
    EnterCriticalSection( &f->cs );
    if (f->closed) { LeaveCriticalSection( &f->cs ); return RO_E_CLOSED; }
    LeaveCriticalSection( &f->cs );
    if (!(ctx = calloc( 1, sizeof(*ctx) ))) return E_OUTOFMEMORY;
    InitializeCriticalSectionEx( &ctx->tr.cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    ctx->filter = f;
    filter_AddRef( &f->IHttpBaseProtocolFilter_iface );
    ctx->request = request;
    IHttpRequestMessage_AddRef( request );
    ctx->option = HttpCompletionOption_ResponseContentRead;

    return async_http_response_create( filter_send_worker, NULL, ctx, free_filter_send_ctx, operation );
}

static const IHttpFilterVtbl http_filter_vtbl =
{
    http_filter_QueryInterface, http_filter_AddRef, http_filter_Release,
    http_filter_GetIids, http_filter_GetRuntimeClassName, http_filter_GetTrustLevel,
    http_filter_SendRequestAsync,
};

DEFINE_IINSPECTABLE( filter_closable, IClosable, struct http_filter, IHttpBaseProtocolFilter_iface )
static HRESULT WINAPI filter_closable_Close( IClosable *iface )
{
    struct http_filter *f = impl_from_IClosable( iface );
    EnterCriticalSection( &f->cs );
    f->closed = TRUE;
    LeaveCriticalSection( &f->cs );
    return S_OK;
}
static const IClosableVtbl filter_closable_vtbl =
{
    filter_closable_QueryInterface, filter_closable_AddRef, filter_closable_Release,
    filter_closable_GetIids, filter_closable_GetRuntimeClassName, filter_closable_GetTrustLevel,
    filter_closable_Close,
};

HRESULT http_base_filter_create( IHttpBaseProtocolFilter **out )
{
    struct cache_control *cache;
    struct http_filter *f;
    HRESULT hr;

    *out = NULL;
    if (!(cache = calloc( 1, sizeof(*cache) ))) return E_OUTOFMEMORY;
    cache->IHttpCacheControl_iface.lpVtbl = &cache_control_vtbl;
    cache->ref = 1;

    if (!(f = calloc( 1, sizeof(*f) ))) { free( cache ); return E_OUTOFMEMORY; }
    if (FAILED(hr = cookie_manager_create( &f->cookie_manager )) ||
        FAILED(hr = cert_error_vector_create( &f->ignorable_errors )))
    {
        if (f->cookie_manager) IHttpCookieManager_Release( f->cookie_manager );
        free( f );
        free( cache );
        return hr;
    }

    f->IHttpBaseProtocolFilter_iface.lpVtbl = &filter_vtbl;
    f->IHttpBaseProtocolFilter2_iface.lpVtbl = &filter2_vtbl;
    f->IHttpBaseProtocolFilter3_iface.lpVtbl = &filter3_vtbl;
    f->IHttpBaseProtocolFilter4_iface.lpVtbl = &filter4_vtbl;
    f->IHttpBaseProtocolFilter5_iface.lpVtbl = &filter5_vtbl;
    f->IHttpFilter_iface.lpVtbl = &http_filter_vtbl;
    f->IClosable_iface.lpVtbl = &filter_closable_vtbl;
    f->ref = 1;
    f->allow_auto_redirect = f->allow_ui = f->automatic_decompression = f->use_proxy = TRUE;
    f->max_connections = 6;
    f->max_version = HttpVersion_Http20;
    f->cookie_usage = HttpCookieUsageBehavior_Default;
    f->cache_control = &cache->IHttpCacheControl_iface;
    InitializeCriticalSectionEx( &f->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );

    *out = &f->IHttpBaseProtocolFilter_iface;
    return S_OK;
}

static HRESULT filter_activate( IInspectable **out )
{
    return http_base_filter_create( (IHttpBaseProtocolFilter **)out );
}

static HRESULT WINAPI filter_stat_CreateForUser( IHttpBaseProtocolFilterStatics *s, IUser *user,
                                                  IHttpBaseProtocolFilter **result )
{
    if (!result) return E_POINTER;
    *result = NULL;
    if (user)
    {
        FIXME( "per-user filter not implemented.\n" );
        return E_NOTIMPL;
    }
    return http_base_filter_create( result );
}

DEFINE_STATICS_IINSPECTABLE( filter_stat, IHttpBaseProtocolFilterStatics )
static const IHttpBaseProtocolFilterStaticsVtbl filter_stat_vtbl =
{
    filter_stat_QueryInterface, filter_stat_AddRef, filter_stat_Release,
    filter_stat_GetIids, filter_stat_GetRuntimeClassName, filter_stat_GetTrustLevel,
    filter_stat_CreateForUser,
};

static struct static_factory filter_sf =
{
    { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter,
    filter_activate, 1,
    { { &IID_IHttpBaseProtocolFilterStatics, { &filter_stat_vtbl, &filter_sf } } },
};

IActivationFactory *http_base_filter_factory = &filter_sf.IActivationFactory_iface;
