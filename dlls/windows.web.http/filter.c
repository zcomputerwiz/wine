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
#include "wincrypt.h"
#include "wine/winhttp_priv.h"
#include "wine/weakref.h"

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
{
    if (v != HttpCacheReadBehavior_Default)
        FIXME( "CacheControl.ReadBehavior %d is stored only and not used.\n", v );
    InterlockedExchange( &cc_from_iface( i )->read_behavior, v );
    return S_OK;
}
static HRESULT WINAPI cc_get_WriteBehavior( IHttpCacheControl *i, HttpCacheWriteBehavior *v )
{ if (!v) return E_POINTER; *v = (HttpCacheWriteBehavior)InterlockedCompareExchange( &cc_from_iface( i )->write_behavior, 0, 0 ); return S_OK; }
static HRESULT WINAPI cc_put_WriteBehavior( IHttpCacheControl *i, HttpCacheWriteBehavior v )
{
    if (v != HttpCacheWriteBehavior_Default)
        FIXME( "CacheControl.WriteBehavior %d is stored only and not used.\n", v );
    InterlockedExchange( &cc_from_iface( i )->write_behavior, v );
    return S_OK;
}

static const IHttpCacheControlVtbl cache_control_vtbl =
{
    cc_QI, cc_AddRef, cc_Release, cc_GetIids, cc_GetRCN, cc_GetTL,
    cc_get_ReadBehavior, cc_put_ReadBehavior, cc_get_WriteBehavior, cc_put_WriteBehavior,
};

/* ---- HttpBaseProtocolFilter ---- */

struct cert_val_handler
{
    struct list entry;
    EventRegistrationToken token;
    ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *handler;
};

struct http_filter
{
    IHttpBaseProtocolFilter IHttpBaseProtocolFilter_iface;
    IHttpBaseProtocolFilter2 IHttpBaseProtocolFilter2_iface;
    IHttpBaseProtocolFilter3 IHttpBaseProtocolFilter3_iface;
    IHttpBaseProtocolFilter4 IHttpBaseProtocolFilter4_iface;
    IHttpBaseProtocolFilter5 IHttpBaseProtocolFilter5_iface;
    IHttpFilter IHttpFilter_iface;
    IClosable IClosable_iface;
    struct weak_reference_source weak_source;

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
    struct list cert_val_handlers;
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
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &f->weak_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IHttpBaseProtocolFilter_AddRef( iface );
    return S_OK;
}
static ULONG WINAPI filter_AddRef( IHttpBaseProtocolFilter *iface )
{ return weak_reference_strong_add_ref( &filter_from_iface( iface )->weak_source ); }
static ULONG WINAPI filter_Release( IHttpBaseProtocolFilter *iface )
{
    struct http_filter *f = filter_from_iface( iface );
    ULONG ref = weak_reference_strong_release( &f->weak_source );
    if (!ref)
    {
        struct cert_val_handler *h, *next;
        LIST_FOR_EACH_ENTRY_SAFE( h, next, &f->cert_val_handlers, struct cert_val_handler, entry )
        {
            list_remove( &h->entry );
            ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_Release( h->handler );
            free( h );
        }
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
{
    struct http_filter *f = filter_from_iface( i );
    if (v) FIXME( "ClientCertificate %p is stored only and not used.\n", v );
    return set_iface_field( f, (IUnknown **)&f->client_cert, (IUnknown *)v );
}
static HRESULT WINAPI filter_get_IgnorableErrors( IHttpBaseProtocolFilter *i, IVector_ChainValidationResult **v )
{ if (!v) return E_POINTER; IVector_ChainValidationResult_AddRef( (*v = filter_from_iface( i )->ignorable_errors) ); return S_OK; }
static HRESULT WINAPI filter_get_MaxConnections( IHttpBaseProtocolFilter *i, UINT32 *v )
{ if (!v) return E_POINTER; *v = (UINT32)InterlockedCompareExchange( &filter_from_iface( i )->max_connections, 0, 0 ); return S_OK; }
static HRESULT WINAPI filter_put_MaxConnections( IHttpBaseProtocolFilter *i, UINT32 v )
{ if (!v) return E_INVALIDARG; InterlockedExchange( &filter_from_iface( i )->max_connections, (LONG)v ); return S_OK; }
static HRESULT WINAPI filter_get_ProxyCredential( IHttpBaseProtocolFilter *i, IPasswordCredential **v )
{ struct http_filter *f = filter_from_iface( i ); return get_iface_field( f, (IUnknown **)&f->proxy_cred, (IUnknown **)v ); }
static HRESULT WINAPI filter_put_ProxyCredential( IHttpBaseProtocolFilter *i, IPasswordCredential *v )
{
    struct http_filter *f = filter_from_iface( i );
    if (v) FIXME( "ProxyCredential %p is stored only and not used.\n", v );
    return set_iface_field( f, (IUnknown **)&f->proxy_cred, (IUnknown *)v );
}
static HRESULT WINAPI filter_get_ServerCredential( IHttpBaseProtocolFilter *i, IPasswordCredential **v )
{ struct http_filter *f = filter_from_iface( i ); return get_iface_field( f, (IUnknown **)&f->server_cred, (IUnknown **)v ); }
static HRESULT WINAPI filter_put_ServerCredential( IHttpBaseProtocolFilter *i, IPasswordCredential *v )
{
    struct http_filter *f = filter_from_iface( i );
    if (v) FIXME( "ServerCredential %p is stored only and not used.\n", v );
    return set_iface_field( f, (IUnknown **)&f->server_cred, (IUnknown *)v );
}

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
{
    if (v != HttpVersion_Http20)
        FIXME( "MaxVersion %d is stored only and not used.\n", v );
    InterlockedExchange( &impl_from_IHttpBaseProtocolFilter2( i )->max_version, v );
    return S_OK;
}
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
    struct cert_val_handler *node;

    if (!h || !token) return E_INVALIDARG;
    if (!(node = malloc( sizeof(*node) ))) return E_OUTOFMEMORY;
    node->token.value = InterlockedIncrement( &f->next_token );
    ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_AddRef( (node->handler = h) );
    EnterCriticalSection( &f->cs );
    list_add_tail( &f->cert_val_handlers, &node->entry );
    LeaveCriticalSection( &f->cs );
    *token = node->token;
    return S_OK;
}
static HRESULT WINAPI filter4_remove_ServerCustomValidationRequested( IHttpBaseProtocolFilter4 *i, EventRegistrationToken token )
{
    struct http_filter *f = impl_from_IHttpBaseProtocolFilter4( i );
    struct cert_val_handler *node, *found = NULL;

    EnterCriticalSection( &f->cs );
    LIST_FOR_EACH_ENTRY( node, &f->cert_val_handlers, struct cert_val_handler, entry )
    {
        if (node->token.value == token.value)
        {
            list_remove( &node->entry );
            found = node;
            break;
        }
    }
    LeaveCriticalSection( &f->cs );
    if (found)
    {
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_Release( found->handler );
        free( found );
    }
    return S_OK;
}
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

/* Errors explicitly listed by the program in IgnorableServerCertificateErrors
 * are ignored (as on Windows), and no other error. */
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
        case ChainValidationResult_IncompleteChain:
            FIXME( "IgnorableServerCertificateErrors: IncompleteChain cannot be ignored separately by WinHTTP.\n" );
            break;
        case ChainValidationResult_RevocationInformationMissing:
            FIXME( "IgnorableServerCertificateErrors: RevocationInformationMissing cannot be ignored by WinHTTP.\n" );
            break;
        case ChainValidationResult_RevocationFailure:
            FIXME( "IgnorableServerCertificateErrors: RevocationFailure cannot be ignored by WinHTTP.\n" );
            break;
        default: break;
        }
    }
    free( items );
    return flags;
}

/* ---- ServerCustomValidationRequested event args & deferral ---- */

struct cert_val_args
{
    IHttpServerCustomValidationRequestedEventArgs IHttpServerCustomValidationRequestedEventArgs_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    IHttpRequestMessage *request;
    ICertificate *server_cert;
    SocketSslErrorSeverity severity;
    IVectorView_ChainValidationResult *errors;
    IVectorView_Certificate *intermediates;
    BOOL rejected;
    UINT32 pending_deferrals;
    HANDLE deferral_done_event;
};

struct cert_val_deferral
{
    IDeferral IDeferral_iface;
    IClosable IClosable_iface;
    LONG ref;
    struct cert_val_args *args;
    BOOL completed;
};

static inline struct cert_val_args *cva_from_iface( IHttpServerCustomValidationRequestedEventArgs *i )
{ return CONTAINING_RECORD( i, struct cert_val_args, IHttpServerCustomValidationRequestedEventArgs_iface ); }

static inline struct cert_val_deferral *cvd_from_iface( IDeferral *i )
{ return CONTAINING_RECORD( i, struct cert_val_deferral, IDeferral_iface ); }

static HRESULT WINAPI cvd_QI( IDeferral *i, REFIID iid, void **out )
{
    struct cert_val_deferral *d = cvd_from_iface( i );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDeferral ))
        *out = &d->IDeferral_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &d->IClosable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI cvd_AddRef( IDeferral *i )
{ return InterlockedIncrement( &cvd_from_iface( i )->ref ); }
static ULONG WINAPI cvd_Release( IDeferral *i )
{
    struct cert_val_deferral *d = cvd_from_iface( i );
    ULONG ref = InterlockedDecrement( &d->ref );
    if (!ref)
    {
        IHttpServerCustomValidationRequestedEventArgs_Release( &d->args->IHttpServerCustomValidationRequestedEventArgs_iface );
        free( d );
    }
    return ref;
}
static HRESULT WINAPI cvd_GetIids( IDeferral *i, ULONG *c, IID **iids )
{
    IID *l;
    if (!c || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IDeferral; l[1] = IID_IClosable;
    *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI cvd_GetRCN( IDeferral *i, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Foundation_Deferral, n ); }
static HRESULT WINAPI cvd_GetTL( IDeferral *i, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }
static HRESULT WINAPI cvd_Complete( IDeferral *i )
{
    struct cert_val_deferral *d = cvd_from_iface( i );
    struct cert_val_args *a = d->args;

    EnterCriticalSection( &a->cs );
    if (!d->completed)
    {
        d->completed = TRUE;
        if (a->pending_deferrals && !--a->pending_deferrals)
            SetEvent( a->deferral_done_event );
    }
    LeaveCriticalSection( &a->cs );
    return S_OK;
}
static const IDeferralVtbl cvd_vtbl =
{
    cvd_QI, cvd_AddRef, cvd_Release, cvd_GetIids, cvd_GetRCN, cvd_GetTL, cvd_Complete,
};

DEFINE_IINSPECTABLE_( cvd_close, IClosable, struct cert_val_deferral, cvd_from_IClosable, IClosable_iface, &impl->IDeferral_iface )
static HRESULT WINAPI cvd_close_Close( IClosable *i )
{
    return cvd_Complete( &cvd_from_IClosable( i )->IDeferral_iface );
}
static const IClosableVtbl cvd_close_vtbl =
{
    cvd_close_QueryInterface, cvd_close_AddRef, cvd_close_Release,
    cvd_close_GetIids, cvd_close_GetRuntimeClassName, cvd_close_GetTrustLevel,
    cvd_close_Close,
};

static HRESULT WINAPI cva_QI( IHttpServerCustomValidationRequestedEventArgs *i, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpServerCustomValidationRequestedEventArgs ))
    {
        IHttpServerCustomValidationRequestedEventArgs_AddRef( (*out = i) );
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI cva_AddRef( IHttpServerCustomValidationRequestedEventArgs *i )
{ return InterlockedIncrement( &cva_from_iface( i )->ref ); }
static ULONG WINAPI cva_Release( IHttpServerCustomValidationRequestedEventArgs *i )
{
    struct cert_val_args *a = cva_from_iface( i );
    ULONG ref = InterlockedDecrement( &a->ref );
    if (!ref)
    {
        if (a->request) IHttpRequestMessage_Release( a->request );
        if (a->server_cert) ICertificate_Release( a->server_cert );
        if (a->errors) IVectorView_ChainValidationResult_Release( a->errors );
        if (a->intermediates) IVectorView_Certificate_Release( a->intermediates );
        if (a->deferral_done_event) CloseHandle( a->deferral_done_event );
        DeleteCriticalSection( &a->cs );
        free( a );
    }
    return ref;
}
static HRESULT WINAPI cva_GetIids( IHttpServerCustomValidationRequestedEventArgs *i, ULONG *c, IID **iids )
{
    IID *l;
    if (!c || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( sizeof(*l) ))) return E_OUTOFMEMORY;
    *l = IID_IHttpServerCustomValidationRequestedEventArgs;
    *c = 1; *iids = l; return S_OK;
}
static HRESULT WINAPI cva_GetRCN( IHttpServerCustomValidationRequestedEventArgs *i, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Web_Http_Filters_HttpServerCustomValidationRequestedEventArgs, n ); }
static HRESULT WINAPI cva_GetTL( IHttpServerCustomValidationRequestedEventArgs *i, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }
static HRESULT WINAPI cva_get_RequestMessage( IHttpServerCustomValidationRequestedEventArgs *i, IHttpRequestMessage **v )
{
    struct cert_val_args *a = cva_from_iface( i );
    if (!v) return E_POINTER;
    if ((*v = a->request)) IHttpRequestMessage_AddRef( *v );
    return S_OK;
}
static HRESULT WINAPI cva_get_ServerCertificate( IHttpServerCustomValidationRequestedEventArgs *i, ICertificate **v )
{
    struct cert_val_args *a = cva_from_iface( i );
    if (!v) return E_POINTER;
    ICertificate_AddRef( (*v = a->server_cert) );
    return S_OK;
}
static HRESULT WINAPI cva_get_ServerCertificateErrorSeverity( IHttpServerCustomValidationRequestedEventArgs *i, SocketSslErrorSeverity *v )
{
    if (!v) return E_POINTER;
    *v = cva_from_iface( i )->severity;
    return S_OK;
}
static HRESULT WINAPI cva_get_ServerCertificateErrors( IHttpServerCustomValidationRequestedEventArgs *i, IVectorView_ChainValidationResult **v )
{
    if (!v) return E_POINTER;
    IVectorView_ChainValidationResult_AddRef( (*v = cva_from_iface( i )->errors) );
    return S_OK;
}
static HRESULT WINAPI cva_get_ServerIntermediateCertificates( IHttpServerCustomValidationRequestedEventArgs *i, IVectorView_Certificate **v )
{
    if (!v) return E_POINTER;
    IVectorView_Certificate_AddRef( (*v = cva_from_iface( i )->intermediates) );
    return S_OK;
}
static HRESULT WINAPI cva_Reject( IHttpServerCustomValidationRequestedEventArgs *i )
{
    struct cert_val_args *a = cva_from_iface( i );
    EnterCriticalSection( &a->cs );
    a->rejected = TRUE;
    LeaveCriticalSection( &a->cs );
    return S_OK;
}
static HRESULT WINAPI cva_GetDeferral( IHttpServerCustomValidationRequestedEventArgs *i, IDeferral **result )
{
    struct cert_val_args *a = cva_from_iface( i );
    struct cert_val_deferral *d;

    if (!result) return E_POINTER;
    *result = NULL;
    if (!(d = calloc( 1, sizeof(*d) ))) return E_OUTOFMEMORY;
    d->IDeferral_iface.lpVtbl = &cvd_vtbl;
    d->IClosable_iface.lpVtbl = &cvd_close_vtbl;
    d->ref = 1;
    d->args = a;
    cva_AddRef( i );
    EnterCriticalSection( &a->cs );
    a->pending_deferrals++;
    ResetEvent( a->deferral_done_event );
    LeaveCriticalSection( &a->cs );
    *result = &d->IDeferral_iface;
    return S_OK;
}

static const IHttpServerCustomValidationRequestedEventArgsVtbl cva_vtbl =
{
    cva_QI, cva_AddRef, cva_Release, cva_GetIids, cva_GetRCN, cva_GetTL,
    cva_get_RequestMessage, cva_get_ServerCertificate, cva_get_ServerCertificateErrorSeverity,
    cva_get_ServerCertificateErrors, cva_get_ServerIntermediateCertificates,
    cva_Reject, cva_GetDeferral,
};

struct cert_val_ctx
{
    struct http_filter *filter;
    IHttpRequestMessage *request;
    const WCHAR *host;
    struct http_async_op *op;
    ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs **handlers;
    UINT32 handler_count;
    ChainValidationResult *ignorable;
    UINT32 ignorable_count;
    DWORD err;
};

static BOOL error_in_list( ChainValidationResult err, const ChainValidationResult *list, UINT32 count )
{
    UINT32 i;
    for (i = 0; i < count; i++)
        if (list[i] == err) return TRUE;
    return FALSE;
}

static HRESULT build_intermediates_view( const CERT_CHAIN_CONTEXT *chain, IVectorView_Certificate **out_view )
{
    ICertificate **items = NULL;
    UINT32 count = 0, i;
    const CERT_SIMPLE_CHAIN *simple;
    DWORD end;
    HRESULT hr = S_OK;

    *out_view = NULL;
    if (!chain || !chain->cChain || !chain->rgpChain || !chain->rgpChain[0])
        return empty_cert_vector_view_create( out_view );

    simple = chain->rgpChain[0];
    end = simple->cElement;
    if (end > 0 && simple->rgpElement[end - 1] &&
        (simple->rgpElement[end - 1]->TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED))
        end--;
    if (end <= 1)
        return empty_cert_vector_view_create( out_view );

    count = end - 1;
    if (!(items = calloc( count, sizeof(*items) ))) return E_OUTOFMEMORY;
    for (i = 0; i < count; i++)
    {
        const CERT_CHAIN_ELEMENT *elem = simple->rgpElement[i + 1];
        if (!elem || !elem->pCertContext || FAILED(hr = winrt_cert_create( elem->pCertContext, &items[i] )))
        {
            if (SUCCEEDED(hr)) hr = E_UNEXPECTED;
            break;
        }
    }
    if (SUCCEEDED(hr))
        hr = cert_vector_view_create( items, count, out_view );
    for (i = 0; i < count; i++)
        if (items[i]) ICertificate_Release( items[i] );
    free( items );
    return hr;
}

static HRESULT collect_chain_errors( const CERT_CHAIN_CONTEXT *chain, const WCHAR *host,
                                     const ChainValidationResult *ignorable, UINT32 ignorable_count,
                                     IVectorView_ChainValidationResult **out_view,
                                     SocketSslErrorSeverity *out_severity )
{
    ChainValidationResult errs[16];
    UINT32 count = 0, i;
    DWORD st = chain->TrustStatus.dwErrorStatus;
    DWORD known = 0;
    BOOL all_ignorable = TRUE;

    *out_view = NULL;
    *out_severity = SocketSslErrorSeverity_None;

    if (st & CERT_TRUST_IS_NOT_TIME_VALID) { errs[count++] = ChainValidationResult_Expired; known |= CERT_TRUST_IS_NOT_TIME_VALID; }
    if (st & CERT_TRUST_IS_UNTRUSTED_ROOT) { errs[count++] = ChainValidationResult_Untrusted; known |= CERT_TRUST_IS_UNTRUSTED_ROOT; }
    if (st & CERT_TRUST_IS_PARTIAL_CHAIN) { errs[count++] = ChainValidationResult_IncompleteChain; known |= CERT_TRUST_IS_PARTIAL_CHAIN; }
    if (st & CERT_TRUST_IS_REVOKED) { errs[count++] = ChainValidationResult_Revoked; known |= CERT_TRUST_IS_REVOKED; }
    if (st & CERT_TRUST_IS_NOT_VALID_FOR_USAGE) { errs[count++] = ChainValidationResult_WrongUsage; known |= CERT_TRUST_IS_NOT_VALID_FOR_USAGE; }
    if (st & CERT_TRUST_IS_NOT_SIGNATURE_VALID) { errs[count++] = ChainValidationResult_InvalidSignature; known |= CERT_TRUST_IS_NOT_SIGNATURE_VALID; }
    if (st & CERT_TRUST_INVALID_POLICY_CONSTRAINTS) { errs[count++] = ChainValidationResult_InvalidCertificateAuthorityPolicy; known |= CERT_TRUST_INVALID_POLICY_CONSTRAINTS; }
    if (st & CERT_TRUST_INVALID_BASIC_CONSTRAINTS) { errs[count++] = ChainValidationResult_BasicConstraintsError; known |= CERT_TRUST_INVALID_BASIC_CONSTRAINTS; }
    if (st & CERT_TRUST_HAS_NOT_SUPPORTED_CRITICAL_EXT) { errs[count++] = ChainValidationResult_UnknownCriticalExtension; known |= CERT_TRUST_HAS_NOT_SUPPORTED_CRITICAL_EXT; }
    if (st & CERT_TRUST_REVOCATION_STATUS_UNKNOWN) { errs[count++] = ChainValidationResult_RevocationInformationMissing; known |= CERT_TRUST_REVOCATION_STATUS_UNKNOWN; }
    if (st & CERT_TRUST_IS_OFFLINE_REVOCATION) { errs[count++] = ChainValidationResult_RevocationFailure; known |= CERT_TRUST_IS_OFFLINE_REVOCATION; }
    if (st & ~known) errs[count++] = ChainValidationResult_OtherErrors;

    {
        CERT_CHAIN_CONTEXT copy = *chain;
        SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl_para;
        CERT_CHAIN_POLICY_PARA para;
        CERT_CHAIN_POLICY_STATUS status = { sizeof(status) };

        copy.TrustStatus.dwErrorStatus = 0;
        memset( &ssl_para, 0, sizeof(ssl_para) );
        ssl_para.cbSize = sizeof(ssl_para);
        ssl_para.dwAuthType = AUTHTYPE_SERVER;
        /* Pass 0 so an ignored wrong-name error is still reported in the list
         * with severity Ignorable. */
        ssl_para.fdwChecks = 0;
        ssl_para.pwszServerName = (WCHAR *)host;
        para.cbSize = sizeof(para);
        para.dwFlags = 0;
        para.pvExtraPolicyPara = &ssl_para;
        if (CertVerifyCertificateChainPolicy( CERT_CHAIN_POLICY_SSL, &copy, &para, &status ) && status.dwError)
        {
            if (status.dwError == CERT_E_CN_NO_MATCH) errs[count++] = ChainValidationResult_InvalidName;
            else errs[count++] = ChainValidationResult_OtherErrors;
        }
    }

    if (count)
    {
        for (i = 0; i < count; i++)
            if (!error_in_list( errs[i], ignorable, ignorable_count )) { all_ignorable = FALSE; break; }
        *out_severity = all_ignorable ? SocketSslErrorSeverity_Ignorable : SocketSslErrorSeverity_Fatal;
    }

    return cert_error_vector_view_create( errs, count, out_view );
}

static void snapshot_cert_val_handlers( struct http_filter *f,
                                        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs ***out_handlers,
                                        UINT32 *out_count, HRESULT *out_hr )
{
    struct cert_val_handler *node;
    UINT32 count = 0, i = 0;
    ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs **arr = NULL;

    *out_handlers = NULL;
    *out_count = 0;
    *out_hr = S_OK;

    EnterCriticalSection( &f->cs );
    LIST_FOR_EACH_ENTRY( node, &f->cert_val_handlers, struct cert_val_handler, entry )
        count++;
    if (count)
    {
        if (!(arr = malloc( count * sizeof(*arr) )))
            *out_hr = E_OUTOFMEMORY;
        else
        {
            LIST_FOR_EACH_ENTRY( node, &f->cert_val_handlers, struct cert_val_handler, entry )
                ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_AddRef( (arr[i++] = node->handler) );
            *out_handlers = arr;
            *out_count = count;
        }
    }
    LeaveCriticalSection( &f->cs );
}

static void free_cert_val_handlers(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs **handlers,
        UINT32 count )
{
    UINT32 i;
    for (i = 0; i < count; i++)
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_Release( handlers[i] );
    free( handlers );
}

static DWORD CALLBACK winhttp_pre_send_check( HINTERNET hreq, void *ctx_ptr )
{
    struct cert_val_ctx *cv = ctx_ptr;
    const CERT_CONTEXT *cert = NULL;
    const CERT_CHAIN_CONTEXT *chain = NULL;
    ICertificate *server_cert = NULL;
    IVectorView_ChainValidationResult *errors_view = NULL;
    IVectorView_Certificate *intermediates_view = NULL;
    SocketSslErrorSeverity severity = SocketSslErrorSeverity_None;
    struct cert_val_args *args = NULL;
    DWORD sz, i;
    BOOL any_failed = FALSE, canceled = FALSE, rejected = FALSE, wait_deferral = FALSE;

    if (!cv) return ERROR_WINHTTP_SECURE_INVALID_CERT;
    cv->err = ERROR_SUCCESS;
    if (cv->op && http_async_op_is_canceled( cv->op ))
    {
        cv->err = ERROR_WINHTTP_OPERATION_CANCELLED;
        return cv->err;
    }

    sz = sizeof(cert);
    if (!WinHttpQueryOption( hreq, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &sz ) || !cert)
    {
        cv->err = ERROR_WINHTTP_SECURE_INVALID_CERT;
        return cv->err;
    }

    sz = sizeof(chain);
    if (!WinHttpQueryOption( hreq, WINHTTP_OPTION_SERVER_CERT_CHAIN_CONTEXT, &chain, &sz ) || !chain)
    {
        CertFreeCertificateContext( cert );
        cv->err = ERROR_WINHTTP_SECURE_INVALID_CERT;
        return cv->err;
    }

    if (FAILED(winrt_cert_create( cert, &server_cert )) ||
        FAILED(collect_chain_errors( chain, cv->host, cv->ignorable, cv->ignorable_count,
                                     &errors_view, &severity )) ||
        FAILED(build_intermediates_view( chain, &intermediates_view )) ||
        !(args = calloc( 1, sizeof(*args) )))
    {
        goto fail_err;
    }
    if (!(args->deferral_done_event = CreateEventW( NULL, TRUE, TRUE, NULL )))
    {
        free( args );
        args = NULL;
        goto fail_err;
    }
    args->IHttpServerCustomValidationRequestedEventArgs_iface.lpVtbl = &cva_vtbl;
    args->ref = 1;
    InitializeCriticalSectionEx( &args->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    IHttpRequestMessage_AddRef( (args->request = cv->request) );
    args->server_cert = server_cert; server_cert = NULL;
    args->severity = severity;
    args->errors = errors_view; errors_view = NULL;
    args->intermediates = intermediates_view; intermediates_view = NULL;

    /* Invoke handlers without holding any lock. */
    for (i = 0; i < cv->handler_count; i++)
    {
        HRESULT hr = ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_Invoke(
            cv->handlers[i], &cv->filter->IHttpBaseProtocolFilter_iface,
            &args->IHttpServerCustomValidationRequestedEventArgs_iface );
        if (FAILED(hr)) any_failed = TRUE;
    }

    EnterCriticalSection( &args->cs );
    wait_deferral = args->pending_deferrals > 0;
    LeaveCriticalSection( &args->cs );

    if (wait_deferral)
    {
        HANDLE wait_handles[2];
        DWORD wait_count = 0, wres;
        HANDLE cancel_ev = cv->op ? http_async_op_get_cancel_event( cv->op ) : NULL;

        wait_handles[wait_count++] = args->deferral_done_event;
        if (cancel_ev) wait_handles[wait_count++] = cancel_ev;
        wres = WaitForMultipleObjects( wait_count, wait_handles, FALSE, INFINITE );
        if (wres != WAIT_OBJECT_0) canceled = TRUE;
    }

    EnterCriticalSection( &args->cs );
    rejected = args->rejected;
    LeaveCriticalSection( &args->cs );

    cva_Release( &args->IHttpServerCustomValidationRequestedEventArgs_iface );
    CertFreeCertificateChain( chain );
    CertFreeCertificateContext( cert );

    if (canceled || (cv->op && http_async_op_is_canceled( cv->op )))
        cv->err = ERROR_WINHTTP_OPERATION_CANCELLED;
    else if (any_failed || rejected)
        cv->err = ERROR_WINHTTP_SECURE_INVALID_CERT;
    else
        cv->err = ERROR_SUCCESS;
    return cv->err;

fail_err:
    if (server_cert) ICertificate_Release( server_cert );
    if (errors_view) IVectorView_ChainValidationResult_Release( errors_view );
    if (intermediates_view) IVectorView_Certificate_Release( intermediates_view );
    CertFreeCertificateChain( chain );
    CertFreeCertificateContext( cert );
    cv->err = ERROR_WINHTTP_SECURE_INVALID_CERT;
    return cv->err;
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
                                 BOOL *out_cl_conflict, BOOL *out_has_te )
{
    UINT32 nlen = wcslen( name ), vlen = wcslen( val );

    if (!is_http_token( name, nlen ) || !is_valid_header_value( val, vlen )) return;
    if (use_cookies && !wcsicmp( name, L"Set-Cookie" ))
        cookie_store_set_from_header( scheme, host, path, val );
    if (!wcsicmp( name, L"Location" ) && !*out_location)
        *out_location = wcsdup_len( val, vlen );
    if (!wcsicmp( name, L"Transfer-Encoding" ))
        *out_has_te = TRUE;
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
                                                 WCHAR **out_location, BOOL *out_has_cl, UINT64 *out_cl,
                                                 BOOL *out_has_te )
{
    DWORD size = 0;
    WCHAR *raw = NULL, *p, *prev_name = NULL, *prev_val = NULL;
    BOOL cl_conflict = FALSE;
    HRESULT hr = S_OK;

    *out_location = NULL;
    *out_has_cl = FALSE;
    *out_cl = 0;
    *out_has_te = FALSE;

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
                                     resp_hdrs, content_hdrs, out_location, out_has_cl, out_cl, &cl_conflict, out_has_te );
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
                             resp_hdrs, content_hdrs, out_location, out_has_cl, out_cl, &cl_conflict, out_has_te );
    free( prev_name );
    free( prev_val );
    free( raw );
    if (SUCCEEDED(hr) && cl_conflict)
        hr = http_hr_from_win32( ERROR_WINHTTP_INVALID_SERVER_RESPONSE );
    return hr;
}

struct filter_send_ctx
{
    struct http_filter *filter;
    IHttpRequestMessage *request;
    HttpCompletionOption option;
    CRITICAL_SECTION cs;
    struct http_transfer *tr;
    BOOL canceled;
};

static void filter_send_cancel_cb( void *p )
{
    struct filter_send_ctx *ctx = p;
    struct http_transfer *tr = NULL;

    EnterCriticalSection( &ctx->cs );
    ctx->canceled = TRUE;
    if (ctx->tr) http_transfer_addref( (tr = ctx->tr) );
    LeaveCriticalSection( &ctx->cs );

    if (tr)
    {
        http_transfer_close( tr );
        http_transfer_release( tr );
    }
}

static void free_filter_send_ctx( void *p )
{
    struct filter_send_ctx *ctx = p;
    if (ctx->tr) http_transfer_release( ctx->tr );
    DeleteCriticalSection( &ctx->cs );
    IHttpBaseProtocolFilter_Release( &ctx->filter->IHttpBaseProtocolFilter_iface );
    IHttpRequestMessage_Release( ctx->request );
    free( ctx );
}

static HRESULT resolve_redirect_uri( IUriRuntimeClass *cur_uri, const WCHAR *location,
                                     IUriRuntimeClass **out )
{
    HSTRING hloc = NULL;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = WindowsCreateString( location, wcslen( location ), &hloc ))) return hr;
    hr = IUriRuntimeClass_CombineUri( cur_uri, hloc, out );
    WindowsDeleteString( hloc );
    if (FAILED(hr)) *out = NULL;
    return hr;
}

static HRESULT execute_filter_request( struct http_filter *f, IHttpRequestMessage *request,
                                       HttpCompletionOption option, struct http_async_op *op,
                                       struct filter_send_ctx *send_ctx, IHttpResponseMessage **out_resp )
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
        BOOL is_https, use_proxy, auto_decomp, allow_redir, use_cookies, saw_cookie = FALSE, proxy_refused = FALSE;
        DWORD access_type, req_flags, status = 0, sz, ver_sz, sec_flags = 0;
        WCHAR ver_buf[32], reason_buf[256];
        HINTERNET hses = NULL, hconn = NULL, hreq = NULL;
        struct http_transfer *hop_tr = NULL;
        struct cert_val_ctx cv = {0};
        BOOL cb_installed = FALSE;
        WCHAR *location = NULL;
        BOOL has_cl = FALSE, has_te = FALSE;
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
        if (FAILED(wcsdup_hstring( hscheme, &scheme )) ||
            FAILED(wcsdup_hstring( hhost, &host )) ||
            FAILED(wcsdup_hstring( hpath, &path )) ||
            FAILED(wcsdup_hstring( hquery, &query )))
            hr = E_OUTOFMEMORY;
        WindowsDeleteString( hscheme );
        WindowsDeleteString( hhost );
        WindowsDeleteString( hpath );
        WindowsDeleteString( hquery );
        if (FAILED(hr))
        {
            free( scheme ); free( host ); free( path ); free( query );
            goto cleanup;
        }

        is_https = !wcsicmp( scheme, L"https" );
        if (wcsicmp( scheme, L"http" ) && !is_https)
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
            if (!path_q)
            {
                free( scheme ); free( host ); free( path ); free( query );
                hr = E_OUTOFMEMORY;
                goto cleanup;
            }
            memcpy( path_q, path && *path ? path : L"/", plen * sizeof(WCHAR) );
            if (qlen) memcpy( path_q + plen, query, qlen * sizeof(WCHAR) );
            path_q[plen + qlen] = 0;
        }

        use_proxy = !!InterlockedCompareExchange( &f->use_proxy, 0, 0 );
        auto_decomp = !!InterlockedCompareExchange( &f->automatic_decompression, 0, 0 );
        allow_redir = !!InterlockedCompareExchange( &f->allow_auto_redirect, 0, 0 );
        use_cookies = InterlockedCompareExchange( &f->cookie_usage, 0, 0 ) == HttpCookieUsageBehavior_Default;

        report_stage( op, HttpProgressStage_DetectingProxy, 0, 0, FALSE, 0, 0, FALSE );
        access_type = use_proxy ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY;
        hses = WinHttpOpen( L"Windows.Web.Http", access_type, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0 );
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
        if (!(hreq = WinHttpOpenRequest( hconn, method_str, path_q, NULL,
                                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, req_flags )))
        {
            hr = http_hr_from_win32( GetLastError() );
            goto hop_fail;
        }

        if (!(hop_tr = http_transfer_create( hses, hconn, hreq )))
        {
            hr = E_OUTOFMEMORY;
            goto hop_fail;
        }
        if (send_ctx)
        {
            EnterCriticalSection( &send_ctx->cs );
            if (send_ctx->canceled)
            {
                LeaveCriticalSection( &send_ctx->cs );
                hr = HRESULT_FROM_WIN32( ERROR_CANCELLED );
                goto hop_fail;
            }
            http_transfer_addref( (send_ctx->tr = hop_tr) );
            LeaveCriticalSection( &send_ctx->cs );
        }

        {
            DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
            WinHttpSetOption( hreq, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable) );
        }
        /* Security: only relax TLS checks explicitly listed in IgnorableServerCertificateErrors,
         * as on Windows. These listed errors also hold after a redirect to another host
         * (probably as on Windows, not measured). */
        if (is_https)
        {
            sec_flags = compute_security_flags( f );
            if (sec_flags && !WinHttpSetOption( hreq, WINHTTP_OPTION_SECURITY_FLAGS, &sec_flags, sizeof(sec_flags) ))
            {
                hr = http_hr_from_win32( GetLastError() );
                goto hop_fail;
            }
        }

        if (op && http_async_op_is_canceled( op )) { hr = HRESULT_FROM_WIN32( ERROR_CANCELLED ); goto hop_fail; }

        if (is_https)
        {
            snapshot_cert_val_handlers( f, &cv.handlers, &cv.handler_count, &hr );
            if (FAILED(hr)) goto hop_fail;
            if (cv.handler_count)
            {
                struct wine_winhttp_pre_send_check check = { winhttp_pre_send_check, &cv };
                cv.filter = f;
                cv.request = request;
                cv.host = host;
                cv.op = op;
                if (FAILED(hr = cert_error_vector_get_snapshot( f->ignorable_errors, &cv.ignorable, &cv.ignorable_count )))
                    goto hop_fail;
                if (!WinHttpSetOption( hreq, WINHTTP_OPTION_WINE_PRE_SEND_CHECK, &check, sizeof(check) ))
                {
                    hr = http_hr_from_win32( GetLastError() );
                    goto hop_fail;
                }
                cb_installed = TRUE;
            }
        }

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
            BOOL proxy_refused = FALSE;
            DWORD pr_sz = sizeof(proxy_refused);
            if (!WinHttpSendRequest( hreq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                     WINHTTP_NO_REQUEST_DATA, 0, send_len, 0 ))
            {
                hr = http_hr_from_win32( GetLastError() );
                goto hop_fail;
            }
            if (WinHttpQueryOption( hreq, WINHTTP_OPTION_WINE_PROXY_REFUSED, &proxy_refused, &pr_sz ) && proxy_refused)
                send_len = 0;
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
        /* Keep the pre-send check active through WinHttpReceiveResponse so any
         * WinHTTP-initiated resend runs it before headers leave. */
        if (cb_installed)
        {
            WinHttpSetOption( hreq, WINHTTP_OPTION_WINE_PRE_SEND_CHECK, NULL, 0 );
            cb_installed = FALSE;
            free_cert_val_handlers( cv.handlers, cv.handler_count );
            cv.handlers = NULL; cv.handler_count = 0;
            free( cv.ignorable );
            cv.ignorable = NULL; cv.ignorable_count = 0;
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
        /* A proxy that refused the tunnel is not the origin: it sets no cookies for it and redirects nowhere. */
        sz = sizeof(proxy_refused);
        if (!WinHttpQueryOption( hreq, WINHTTP_OPTION_WINE_PROXY_REFUSED, &proxy_refused, &sz )) proxy_refused = FALSE;
        if (FAILED(hr = parse_and_store_response_headers( hreq, scheme, host, path, use_cookies && !proxy_refused,
                                                          tmp_resp_hdrs, tmp_ct_hdrs, &location,
                                                          &has_cl, &content_len, &has_te )))
            goto hop_fail;

        /* Handle redirects manually so Authorization/Host/Cookie are never leaked to another origin/host. */
        if (allow_redir && !proxy_refused && location && *location && redirect_count < MAX_REDIRECTS &&
            (status == 301 || status == 302 || status == 303 || status == 307 || status == 308))
        {
            IUriRuntimeClass *next_uri = NULL;
            HSTRING hns = NULL, hnh = NULL;
            INT32 next_port = 0;
            BOOL next_https = FALSE;
            HRESULT redir_hr = resolve_redirect_uri( cur_uri, location, &next_uri );

            if (redir_hr == E_OUTOFMEMORY)
            {
                hr = E_OUTOFMEMORY;
                goto hop_fail;
            }
            if (next_uri)
            {
                WCHAR *ns = NULL, *nh = NULL;
                HRESULT h1, h2;
                IUriRuntimeClass_get_SchemeName( next_uri, &hns );
                IUriRuntimeClass_get_Host( next_uri, &hnh );
                IUriRuntimeClass_get_Port( next_uri, &next_port );
                h1 = wcsdup_hstring( hns, &ns );
                h2 = wcsdup_hstring( hnh, &nh );
                WindowsDeleteString( hns );
                WindowsDeleteString( hnh );
                if (FAILED(h1) || FAILED(h2))
                {
                    free( ns ); free( nh );
                    IUriRuntimeClass_Release( next_uri );
                    hr = E_OUTOFMEMORY;
                    goto hop_fail;
                }
                next_https = !wcsicmp( ns, L"https" );
                if (next_port <= 0) next_port = next_https ? 443 : 80;

                /* Disallow HTTPS -> HTTP downgrade redirect. */
                if (!(is_https && !next_https) && (next_https || !wcsicmp( ns, L"http" )))
                {
                    if (wcsicmp( ns, scheme ) || wcsicmp( nh, host ) || next_port != port)
                    {
                        strip_auth = TRUE;
                        strip_host = TRUE;
                    }
                    if (wcsicmp( ns, scheme ) || wcsicmp( nh, host ))
                        strip_cookie = TRUE;

                    if ((status == 301 || status == 302 || status == 303) &&
                        wcsicmp( method_str, L"GET" ) && wcsicmp( method_str, L"HEAD" ))
                    {
                        WCHAR *new_method = wcsdup_len( L"GET", 3 );
                        if (!new_method)
                        {
                            free( ns ); free( nh );
                            IUriRuntimeClass_Release( next_uri );
                            hr = E_OUTOFMEMORY;
                            goto hop_fail;
                        }
                        free( method_str );
                        method_str = new_method;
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
                    if (send_ctx)
                    {
                        struct http_transfer *old_tr;
                        EnterCriticalSection( &send_ctx->cs );
                        old_tr = send_ctx->tr;
                        send_ctx->tr = NULL;
                        LeaveCriticalSection( &send_ctx->cs );
                        if (old_tr) http_transfer_release( old_tr );
                    }
                    http_transfer_release( hop_tr );
                    hop_tr = NULL;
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
            hr = http_response_stream_content_create( hop_tr, &sc );
            if (SUCCEEDED(hr) && sc)
            {
                IHttpContentHeaderCollection *dest_ch = NULL;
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
            if (send_ctx)
            {
                struct http_transfer *old_tr;
                EnterCriticalSection( &send_ctx->cs );
                old_tr = send_ctx->tr;
                send_ctx->tr = NULL;
                LeaveCriticalSection( &send_ctx->cs );
                if (old_tr) http_transfer_release( old_tr );
            }
            http_transfer_release( hop_tr );
            if (FAILED(hr))
                IHttpResponseMessage_Release( resp );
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
                hr = http_transfer_read( hop_tr, tmp, sizeof(tmp), &got );
                if (FAILED(hr) || !got) break;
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
            if (send_ctx)
            {
                struct http_transfer *old_tr;
                EnterCriticalSection( &send_ctx->cs );
                old_tr = send_ctx->tr;
                send_ctx->tr = NULL;
                LeaveCriticalSection( &send_ctx->cs );
                if (old_tr) http_transfer_release( old_tr );
            }
            http_transfer_release( hop_tr );
            free( scheme ); free( host ); free( path ); free( query ); free( path_q );
            if (SUCCEEDED(hr)) *out_resp = resp;
            else IHttpResponseMessage_Release( resp );
            goto cleanup;
        }

hop_fail:
        if (cb_installed)
            WinHttpSetOption( hreq, WINHTTP_OPTION_WINE_PRE_SEND_CHECK, NULL, 0 );
        free_cert_val_handlers( cv.handlers, cv.handler_count );
        free( cv.ignorable );
        if (tmp_resp_hdrs) IHttpResponseHeaderCollection_Release( tmp_resp_hdrs );
        if (tmp_ct_hdrs) IHttpContentHeaderCollection_Release( tmp_ct_hdrs );
        if (resp) IHttpResponseMessage_Release( resp );
        free( location );
        if (send_ctx)
        {
            struct http_transfer *old_tr;
            EnterCriticalSection( &send_ctx->cs );
            old_tr = send_ctx->tr;
            send_ctx->tr = NULL;
            LeaveCriticalSection( &send_ctx->cs );
            if (old_tr) http_transfer_release( old_tr );
        }
        if (hop_tr)
            http_transfer_release( hop_tr );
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
    HRESULT hr = execute_filter_request( ctx->filter, ctx->request, ctx->option, op, ctx, &resp );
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
    InitializeCriticalSectionEx( &ctx->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    ctx->filter = f;
    filter_AddRef( &f->IHttpBaseProtocolFilter_iface );
    ctx->request = request;
    IHttpRequestMessage_AddRef( request );
    ctx->option = HttpCompletionOption_ResponseContentRead;

    return async_http_response_create( filter_send_worker, filter_send_cancel_cb, ctx, free_filter_send_ctx, operation );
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
        FAILED(hr = cert_error_vector_create( &f->ignorable_errors )) ||
        FAILED(hr = weak_reference_source_init( &f->weak_source, (IUnknown *)&f->IHttpBaseProtocolFilter_iface )))
    {
        if (f->ignorable_errors) IVector_ChainValidationResult_Release( f->ignorable_errors );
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
    f->allow_auto_redirect = f->allow_ui = f->automatic_decompression = f->use_proxy = TRUE;
    f->max_connections = 6;
    f->max_version = HttpVersion_Http20;
    f->cookie_usage = HttpCookieUsageBehavior_Default;
    f->cache_control = &cache->IHttpCacheControl_iface;
    list_init( &f->cert_val_handlers );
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
