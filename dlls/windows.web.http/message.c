/*
 * WinRT Windows.Web.Http messages, HttpMethod, transport info and Try* results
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

/* ---- HttpMethod ---- */

struct http_method
{
    IHttpMethod IHttpMethod_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *method;
};

static inline struct http_method *meth_from_IHttpMethod( IHttpMethod *iface )
{
    return CONTAINING_RECORD( iface, struct http_method, IHttpMethod_iface );
}

static HRESULT WINAPI meth_QueryInterface( IHttpMethod *iface, REFIID iid, void **out )
{
    struct http_method *m = meth_from_IHttpMethod( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpMethod ))
        *out = &m->IHttpMethod_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &m->IStringable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI meth_AddRef( IHttpMethod *iface ) { return InterlockedIncrement( &meth_from_IHttpMethod( iface )->ref ); }
static ULONG WINAPI meth_Release( IHttpMethod *iface )
{
    struct http_method *m = meth_from_IHttpMethod( iface );
    ULONG ref = InterlockedDecrement( &m->ref );
    if (!ref) { free( m->method ); free( m ); }
    return ref;
}
static HRESULT WINAPI meth_GetIids( IHttpMethod *iface, ULONG *c, IID **iids )
{
    IID *l;
    if (!c || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IHttpMethod; l[1] = IID_IStringable; *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI meth_GetRCN( IHttpMethod *iface, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpMethod, n ); }
static HRESULT WINAPI meth_GetTL( IHttpMethod *iface, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }
static HRESULT WINAPI meth_get_Method( IHttpMethod *iface, HSTRING *v )
{
    struct http_method *m = meth_from_IHttpMethod( iface );
    if (!v) return E_POINTER;
    return WindowsCreateString( m->method, wcslen( m->method ), v );
}
static const IHttpMethodVtbl meth_vtbl =
{ meth_QueryInterface, meth_AddRef, meth_Release, meth_GetIids, meth_GetRCN, meth_GetTL, meth_get_Method };

DEFINE_IINSPECTABLE_( meth_str, IStringable, struct http_method, meth_from_IStringable, IStringable_iface, &impl->IHttpMethod_iface )
static HRESULT WINAPI meth_str_ToString( IStringable *i, HSTRING *v )
{ return meth_get_Method( &meth_from_IStringable( i )->IHttpMethod_iface, v ); }
static const IStringableVtbl meth_str_vtbl =
{ meth_str_QueryInterface, meth_str_AddRef, meth_str_Release, meth_str_GetIids, meth_str_GetRuntimeClassName, meth_str_GetTrustLevel, meth_str_ToString };

static HRESULT http_method_create_w( const WCHAR *name, IHttpMethod **out )
{
    struct http_method *m;
    *out = NULL;
    if (!name || !is_http_token( name, wcslen( name ) )) return E_INVALIDARG;
    if (!(m = calloc( 1, sizeof(*m) ))) return E_OUTOFMEMORY;
    m->IHttpMethod_iface.lpVtbl = &meth_vtbl;
    m->IStringable_iface.lpVtbl = &meth_str_vtbl;
    m->ref = 1;
    m->method = wcsdup_len( name, wcslen( name ) );
    if (!m->method) { free( m ); return E_OUTOFMEMORY; }
    *out = &m->IHttpMethod_iface;
    return S_OK;
}

HRESULT http_method_create( HSTRING method, IHttpMethod **out )
{
    WCHAR *w; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( method, &w ))) return hr;
    hr = http_method_create_w( w, out );
    free( w );
    return hr;
}

HRESULT http_method_get_static( const WCHAR *name, IHttpMethod **out )
{
    return http_method_create_w( name, out );
}

static HRESULT WINAPI meth_fac_Create( IHttpMethodFactory *f, HSTRING m, IHttpMethod **v )
{ return http_method_create( m, v ); }
DEFINE_STATICS_IINSPECTABLE( meth_fac, IHttpMethodFactory )
static const IHttpMethodFactoryVtbl meth_fac_vtbl =
{ meth_fac_QueryInterface, meth_fac_AddRef, meth_fac_Release, meth_fac_GetIids, meth_fac_GetRuntimeClassName, meth_fac_GetTrustLevel, meth_fac_Create };

/* IHttpMethodStatics: exact alphabetical order! */
static HRESULT WINAPI meth_stat_Delete( IHttpMethodStatics *s, IHttpMethod **v ) { return http_method_create_w( L"DELETE", v ); }
static HRESULT WINAPI meth_stat_Get( IHttpMethodStatics *s, IHttpMethod **v ) { return http_method_create_w( L"GET", v ); }
static HRESULT WINAPI meth_stat_Head( IHttpMethodStatics *s, IHttpMethod **v ) { return http_method_create_w( L"HEAD", v ); }
static HRESULT WINAPI meth_stat_Options( IHttpMethodStatics *s, IHttpMethod **v ) { return http_method_create_w( L"OPTIONS", v ); }
static HRESULT WINAPI meth_stat_Patch( IHttpMethodStatics *s, IHttpMethod **v ) { return http_method_create_w( L"PATCH", v ); }
static HRESULT WINAPI meth_stat_Post( IHttpMethodStatics *s, IHttpMethod **v ) { return http_method_create_w( L"POST", v ); }
static HRESULT WINAPI meth_stat_Put( IHttpMethodStatics *s, IHttpMethod **v ) { return http_method_create_w( L"PUT", v ); }
DEFINE_STATICS_IINSPECTABLE( meth_stat, IHttpMethodStatics )
static const IHttpMethodStaticsVtbl meth_stat_vtbl =
{
    meth_stat_QueryInterface, meth_stat_AddRef, meth_stat_Release,
    meth_stat_GetIids, meth_stat_GetRuntimeClassName, meth_stat_GetTrustLevel,
    meth_stat_Delete, meth_stat_Get, meth_stat_Head, meth_stat_Options,
    meth_stat_Patch, meth_stat_Post, meth_stat_Put,
};

static struct static_factory meth_sf =
{
    { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpMethod, NULL, 2,
    { { &IID_IHttpMethodFactory, { &meth_fac_vtbl, &meth_sf } },
      { &IID_IHttpMethodStatics, { &meth_stat_vtbl, &meth_sf } } },
};

IActivationFactory *http_method_factory = &meth_sf.IActivationFactory_iface;

/* ---- Default reason phrases ---- */

const WCHAR *http_default_reason_phrase( HttpStatusCode status )
{
    switch (status)
    {
    case HttpStatusCode_Continue: return L"Continue";
    case HttpStatusCode_SwitchingProtocols: return L"Switching Protocols";
    case HttpStatusCode_Ok: return L"OK";
    case HttpStatusCode_Created: return L"Created";
    case HttpStatusCode_Accepted: return L"Accepted";
    case HttpStatusCode_NoContent: return L"No Content";
    case HttpStatusCode_PartialContent: return L"Partial Content";
    case HttpStatusCode_MovedPermanently: return L"Moved Permanently";
    case HttpStatusCode_Found: return L"Found";
    case HttpStatusCode_SeeOther: return L"See Other";
    case HttpStatusCode_NotModified: return L"Not Modified";
    case HttpStatusCode_TemporaryRedirect: return L"Temporary Redirect";
    case HttpStatusCode_PermanentRedirect: return L"Permanent Redirect";
    case HttpStatusCode_BadRequest: return L"Bad Request";
    case HttpStatusCode_Unauthorized: return L"Unauthorized";
    case HttpStatusCode_Forbidden: return L"Forbidden";
    case HttpStatusCode_NotFound: return L"Not Found";
    case HttpStatusCode_MethodNotAllowed: return L"Method Not Allowed";
    case HttpStatusCode_Conflict: return L"Conflict";
    case HttpStatusCode_InternalServerError: return L"Internal Server Error";
    case HttpStatusCode_NotImplemented: return L"Not Implemented";
    case HttpStatusCode_BadGateway: return L"Bad Gateway";
    case HttpStatusCode_ServiceUnavailable: return L"Service Unavailable";
    case HttpStatusCode_GatewayTimeout: return L"Gateway Timeout";
    default: return L"";
    }
}

static const WCHAR *http_version_str( HttpVersion v )
{
    switch (v)
    {
    case HttpVersion_Http10: return L"1.0";
    case HttpVersion_Http11: return L"1.1";
    case HttpVersion_Http20: return L"2.0";
    default: return L"0.0";
    }
}

/* ---- HttpTransportInformation ---- */

struct transport_info
{
    IHttpTransportInformation IHttpTransportInformation_iface;
    IStringable IStringable_iface;
    LONG ref;
    IVectorView_ChainValidationResult *errors;
    IVectorView_Certificate *intermediates;
};

static inline struct transport_info *ti_from_iface( IHttpTransportInformation *i )
{ return CONTAINING_RECORD( i, struct transport_info, IHttpTransportInformation_iface ); }

static HRESULT WINAPI ti_QI( IHttpTransportInformation *i, REFIID iid, void **out )
{
    struct transport_info *t = ti_from_iface( i );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpTransportInformation ))
        *out = &t->IHttpTransportInformation_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &t->IStringable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI ti_AddRef( IHttpTransportInformation *i ) { return InterlockedIncrement( &ti_from_iface( i )->ref ); }
static ULONG WINAPI ti_Release( IHttpTransportInformation *i )
{
    struct transport_info *t = ti_from_iface( i );
    ULONG ref = InterlockedDecrement( &t->ref );
    if (!ref)
    {
        if (t->errors) IVectorView_ChainValidationResult_Release( t->errors );
        if (t->intermediates) IVectorView_Certificate_Release( t->intermediates );
        free( t );
    }
    return ref;
}
static HRESULT WINAPI ti_GetIids( IHttpTransportInformation *i, ULONG *c, IID **iids )
{
    IID *l;
    if (!c || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IHttpTransportInformation; l[1] = IID_IStringable; *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI ti_GetRCN( IHttpTransportInformation *i, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpTransportInformation, n ); }
static HRESULT WINAPI ti_GetTL( IHttpTransportInformation *i, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }
static HRESULT WINAPI ti_get_ServerCertificate( IHttpTransportInformation *i, ICertificate **v )
{ if (!v) return E_POINTER; *v = NULL; return S_OK; }
static HRESULT WINAPI ti_get_Severity( IHttpTransportInformation *i, SocketSslErrorSeverity *v )
{ if (!v) return E_POINTER; *v = SocketSslErrorSeverity_None; return S_OK; }
static HRESULT WINAPI ti_get_Errors( IHttpTransportInformation *i, IVectorView_ChainValidationResult **v )
{ if (!v) return E_POINTER; IVectorView_ChainValidationResult_AddRef( (*v = ti_from_iface( i )->errors) ); return S_OK; }
static HRESULT WINAPI ti_get_Intermediates( IHttpTransportInformation *i, IVectorView_Certificate **v )
{ if (!v) return E_POINTER; IVectorView_Certificate_AddRef( (*v = ti_from_iface( i )->intermediates) ); return S_OK; }

static const IHttpTransportInformationVtbl ti_vtbl =
{
    ti_QI, ti_AddRef, ti_Release, ti_GetIids, ti_GetRCN, ti_GetTL,
    ti_get_ServerCertificate, ti_get_Severity, ti_get_Errors, ti_get_Intermediates,
};

DEFINE_IINSPECTABLE_( ti_str, IStringable, struct transport_info, ti_from_IStringable, IStringable_iface, &impl->IHttpTransportInformation_iface )
static HRESULT WINAPI ti_str_ToString( IStringable *i, HSTRING *v )
{ return WindowsCreateString( L"", 0, v ); }
static const IStringableVtbl ti_str_vtbl =
{ ti_str_QueryInterface, ti_str_AddRef, ti_str_Release, ti_str_GetIids, ti_str_GetRuntimeClassName, ti_str_GetTrustLevel, ti_str_ToString };

HRESULT http_transport_info_create( IHttpTransportInformation **out )
{
    struct transport_info *t;
    HRESULT hr;
    *out = NULL;
    if (!(t = calloc( 1, sizeof(*t) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = empty_cert_error_vector_view_create( &t->errors )) ||
        FAILED(hr = empty_cert_vector_view_create( &t->intermediates )))
    {
        if (t->errors) IVectorView_ChainValidationResult_Release( t->errors );
        free( t );
        return hr;
    }
    t->IHttpTransportInformation_iface.lpVtbl = &ti_vtbl;
    t->IStringable_iface.lpVtbl = &ti_str_vtbl;
    t->ref = 1;
    *out = &t->IHttpTransportInformation_iface;
    return S_OK;
}

/* ---- HttpRequestMessage ---- */

struct req_msg
{
    IHttpRequestMessage IHttpRequestMessage_iface;
    IHttpRequestMessage2 IHttpRequestMessage2_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    IHttpContent *content;
    IHttpRequestHeaderCollection *headers;
    IHttpMethod *method;
    IMap_HSTRING_IInspectable *props;
    IUriRuntimeClass *uri;
    IHttpTransportInformation *transport;
    HSTRING privacy;
};

static inline struct req_msg *req_from_iface( IHttpRequestMessage *i )
{ return CONTAINING_RECORD( i, struct req_msg, IHttpRequestMessage_iface ); }

static HRESULT WINAPI req_QI( IHttpRequestMessage *i, REFIID iid, void **out )
{
    struct req_msg *r = req_from_iface( i );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpRequestMessage ))
        *out = &r->IHttpRequestMessage_iface;
    else if (IsEqualGUID( iid, &IID_IHttpRequestMessage2 ))
        *out = &r->IHttpRequestMessage2_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &r->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &r->IStringable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI req_AddRef( IHttpRequestMessage *i ) { return InterlockedIncrement( &req_from_iface( i )->ref ); }
static ULONG WINAPI req_Release( IHttpRequestMessage *i )
{
    struct req_msg *r = req_from_iface( i );
    ULONG ref = InterlockedDecrement( &r->ref );
    if (!ref)
    {
        if (r->content) IHttpContent_Release( r->content );
        if (r->headers) IHttpRequestHeaderCollection_Release( r->headers );
        if (r->method) IHttpMethod_Release( r->method );
        if (r->props) IMap_HSTRING_IInspectable_Release( r->props );
        if (r->uri) IUriRuntimeClass_Release( r->uri );
        if (r->transport) IHttpTransportInformation_Release( r->transport );
        if (r->privacy) WindowsDeleteString( r->privacy );
        DeleteCriticalSection( &r->cs );
        free( r );
    }
    return ref;
}
static HRESULT WINAPI req_GetIids( IHttpRequestMessage *i, ULONG *c, IID **iids )
{
    IID *l;
    if (!c || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( 4 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IHttpRequestMessage; l[1] = IID_IHttpRequestMessage2;
    l[2] = IID_IClosable; l[3] = IID_IStringable;
    *c = 4; *iids = l; return S_OK;
}
static HRESULT WINAPI req_GetRCN( IHttpRequestMessage *i, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpRequestMessage, n ); }
static HRESULT WINAPI req_GetTL( IHttpRequestMessage *i, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }

static HRESULT WINAPI req_get_Content( IHttpRequestMessage *i, IHttpContent **v )
{
    struct req_msg *r = req_from_iface( i );
    EnterCriticalSection( &r->cs );
    if ((*v = r->content)) IHttpContent_AddRef( *v );
    LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI req_put_Content( IHttpRequestMessage *i, IHttpContent *v )
{
    struct req_msg *r = req_from_iface( i );
    IHttpContent *old;
    if (v) IHttpContent_AddRef( v );
    EnterCriticalSection( &r->cs );
    old = r->content; r->content = v;
    LeaveCriticalSection( &r->cs );
    if (old) IHttpContent_Release( old );
    return S_OK;
}
static HRESULT WINAPI req_get_Headers( IHttpRequestMessage *i, IHttpRequestHeaderCollection **v )
{ IHttpRequestHeaderCollection_AddRef( (*v = req_from_iface( i )->headers) ); return S_OK; }
static HRESULT WINAPI req_get_Method( IHttpRequestMessage *i, IHttpMethod **v )
{
    struct req_msg *r = req_from_iface( i );
    EnterCriticalSection( &r->cs );
    if ((*v = r->method)) IHttpMethod_AddRef( *v );
    LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI req_put_Method( IHttpRequestMessage *i, IHttpMethod *v )
{
    struct req_msg *r = req_from_iface( i );
    IHttpMethod *old;
    if (!v) return E_INVALIDARG;
    IHttpMethod_AddRef( v );
    EnterCriticalSection( &r->cs );
    old = r->method; r->method = v;
    LeaveCriticalSection( &r->cs );
    if (old) IHttpMethod_Release( old );
    return S_OK;
}
static HRESULT WINAPI req_get_Properties( IHttpRequestMessage *i, IMap_HSTRING_IInspectable **v )
{
    struct req_msg *r = req_from_iface( i );
    if (!r->props) return E_NOTIMPL;
    IMap_HSTRING_IInspectable_AddRef( (*v = r->props) );
    return S_OK;
}
static HRESULT WINAPI req_get_RequestUri( IHttpRequestMessage *i, IUriRuntimeClass **v )
{
    struct req_msg *r = req_from_iface( i );
    EnterCriticalSection( &r->cs );
    if ((*v = r->uri)) IUriRuntimeClass_AddRef( *v );
    LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI req_put_RequestUri( IHttpRequestMessage *i, IUriRuntimeClass *v )
{
    struct req_msg *r = req_from_iface( i );
    IUriRuntimeClass *old;
    if (v) IUriRuntimeClass_AddRef( v );
    EnterCriticalSection( &r->cs );
    old = r->uri; r->uri = v;
    LeaveCriticalSection( &r->cs );
    if (old) IUriRuntimeClass_Release( old );
    return S_OK;
}
static HRESULT WINAPI req_get_TransportInformation( IHttpRequestMessage *i, IHttpTransportInformation **v )
{ IHttpTransportInformation_AddRef( (*v = req_from_iface( i )->transport) ); return S_OK; }

static const IHttpRequestMessageVtbl req_vtbl =
{
    req_QI, req_AddRef, req_Release, req_GetIids, req_GetRCN, req_GetTL,
    req_get_Content, req_put_Content, req_get_Headers, req_get_Method, req_put_Method,
    req_get_Properties, req_get_RequestUri, req_put_RequestUri, req_get_TransportInformation,
};

DEFINE_IINSPECTABLE( req2, IHttpRequestMessage2, struct req_msg, IHttpRequestMessage_iface )
static HRESULT WINAPI req2_get_PrivacyAnnotation( IHttpRequestMessage2 *i, HSTRING *v )
{
    struct req_msg *r = impl_from_IHttpRequestMessage2( i );
    EnterCriticalSection( &r->cs );
    { HRESULT hr = WindowsDuplicateString( r->privacy, v ); LeaveCriticalSection( &r->cs ); return hr; }
}
static HRESULT WINAPI req2_put_PrivacyAnnotation( IHttpRequestMessage2 *i, HSTRING v )
{
    struct req_msg *r = impl_from_IHttpRequestMessage2( i );
    HSTRING copy = NULL, old;
    HRESULT hr = WindowsDuplicateString( v, &copy );
    if (FAILED(hr)) return hr;
    EnterCriticalSection( &r->cs );
    old = r->privacy; r->privacy = copy;
    LeaveCriticalSection( &r->cs );
    WindowsDeleteString( old );
    return S_OK;
}
static const IHttpRequestMessage2Vtbl req2_vtbl =
{ req2_QueryInterface, req2_AddRef, req2_Release, req2_GetIids, req2_GetRuntimeClassName, req2_GetTrustLevel, req2_get_PrivacyAnnotation, req2_put_PrivacyAnnotation };

DEFINE_IINSPECTABLE_( req_close, IClosable, struct req_msg, req_from_IClosable, IClosable_iface, &impl->IHttpRequestMessage_iface )
static HRESULT WINAPI req_close_Close( IClosable *i )
{
    struct req_msg *r = req_from_IClosable( i );
    IHttpContent *c;
    EnterCriticalSection( &r->cs );
    c = r->content; r->content = NULL;
    LeaveCriticalSection( &r->cs );
    if (c)
    {
        IClosable *cl;
        if (SUCCEEDED(IHttpContent_QueryInterface( c, &IID_IClosable, (void **)&cl )))
        { IClosable_Close( cl ); IClosable_Release( cl ); }
        IHttpContent_Release( c );
    }
    return S_OK;
}
static const IClosableVtbl req_close_vtbl =
{ req_close_QueryInterface, req_close_AddRef, req_close_Release, req_close_GetIids, req_close_GetRuntimeClassName, req_close_GetTrustLevel, req_close_Close };

DEFINE_IINSPECTABLE_( req_str, IStringable, struct req_msg, req_from_IStringable, IStringable_iface, &impl->IHttpRequestMessage_iface )
static HRESULT WINAPI req_str_ToString( IStringable *i, HSTRING *out )
{
    struct req_msg *r = req_from_IStringable( i );
    IHttpMethod *method = NULL;
    IUriRuntimeClass *uri = NULL;
    HSTRING hm = NULL, hu = NULL, hh = NULL;
    IStringable *hs = NULL;
    const WCHAR *ms, *us, *hdrs;
    SIZE_T needed;
    WCHAR *buf;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    EnterCriticalSection( &r->cs );
    if ((method = r->method)) IHttpMethod_AddRef( method );
    if ((uri = r->uri)) IUriRuntimeClass_AddRef( uri );
    LeaveCriticalSection( &r->cs );

    if (method) { IHttpMethod_get_Method( method, &hm ); IHttpMethod_Release( method ); }
    if (uri) { IUriRuntimeClass_get_AbsoluteUri( uri, &hu ); IUriRuntimeClass_Release( uri ); }
    if (SUCCEEDED(IHttpRequestHeaderCollection_QueryInterface( r->headers, &IID_IStringable, (void **)&hs )))
    { IStringable_ToString( hs, &hh ); IStringable_Release( hs ); }

    ms = hm ? WindowsGetStringRawBuffer( hm, NULL ) : L"";
    us = hu ? WindowsGetStringRawBuffer( hu, NULL ) : L"<null>";
    hdrs = hh ? WindowsGetStringRawBuffer( hh, NULL ) : L"";
    needed = 38 + wcslen( ms ) + wcslen( us ) + wcslen( hdrs ) + 1;
    if ((buf = malloc( needed * sizeof(WCHAR) )))
    {
        swprintf( buf, needed, L"Method: %s, RequestUri: '%s', Headers:\r\n%s", ms, us, hdrs );
        hr = WindowsCreateString( buf, wcslen( buf ), out );
        free( buf );
    }
    else hr = E_OUTOFMEMORY;
    WindowsDeleteString( hm ); WindowsDeleteString( hu ); WindowsDeleteString( hh );
    return hr;
}
static const IStringableVtbl req_str_vtbl =
{ req_str_QueryInterface, req_str_AddRef, req_str_Release, req_str_GetIids, req_str_GetRuntimeClassName, req_str_GetTrustLevel, req_str_ToString };

HRESULT http_request_message_create( IHttpMethod *method, IUriRuntimeClass *uri, IHttpRequestMessage **out )
{
    struct req_msg *r;
    IInspectable *ps = NULL;
    HSTRING ps_name;
    HRESULT hr;

    *out = NULL;
    if (!(r = calloc( 1, sizeof(*r) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = request_headers_create( &r->headers )) ||
        FAILED(hr = http_transport_info_create( &r->transport )))
    {
        if (r->headers) IHttpRequestHeaderCollection_Release( r->headers );
        free( r );
        return hr;
    }
    if (method) IHttpMethod_AddRef( (r->method = method) );
    else if (FAILED(hr = http_method_create_w( L"GET", &r->method )))
    {
        IHttpRequestHeaderCollection_Release( r->headers );
        IHttpTransportInformation_Release( r->transport );
        free( r );
        return hr;
    }
    if (uri) IUriRuntimeClass_AddRef( (r->uri = uri) );
    if (SUCCEEDED(create_hstring_literal( RuntimeClass_Windows_Foundation_Collections_PropertySet, &ps_name )))
    {
        if (SUCCEEDED(RoActivateInstance( ps_name, &ps )))
        {
            IInspectable_QueryInterface( ps, &IID_IMap_HSTRING_IInspectable, (void **)&r->props );
            IInspectable_Release( ps );
        }
        WindowsDeleteString( ps_name );
    }
    r->IHttpRequestMessage_iface.lpVtbl = &req_vtbl;
    r->IHttpRequestMessage2_iface.lpVtbl = &req2_vtbl;
    r->IClosable_iface.lpVtbl = &req_close_vtbl;
    r->IStringable_iface.lpVtbl = &req_str_vtbl;
    r->ref = 1;
    InitializeCriticalSectionEx( &r->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    *out = &r->IHttpRequestMessage_iface;
    return S_OK;
}

static HRESULT req_activate( IInspectable **out )
{ return http_request_message_create( NULL, NULL, (IHttpRequestMessage **)out ); }
static HRESULT WINAPI req_fac_Create( IHttpRequestMessageFactory *f, IHttpMethod *m, IUriRuntimeClass *u, IHttpRequestMessage **v )
{
    if (!m) return E_INVALIDARG;
    return http_request_message_create( m, u, v );
}
DEFINE_STATICS_IINSPECTABLE( req_fac, IHttpRequestMessageFactory )
static const IHttpRequestMessageFactoryVtbl req_fac_vtbl =
{ req_fac_QueryInterface, req_fac_AddRef, req_fac_Release, req_fac_GetIids, req_fac_GetRuntimeClassName, req_fac_GetTrustLevel, req_fac_Create };
static struct static_factory req_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpRequestMessage, req_activate, 1,
  { { &IID_IHttpRequestMessageFactory, { &req_fac_vtbl, &req_sf } } } };
IActivationFactory *http_request_message_factory = &req_sf.IActivationFactory_iface;

/* ---- HttpResponseMessage ---- */

struct resp_msg
{
    IHttpResponseMessage IHttpResponseMessage_iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    IHttpContent *content;
    IHttpResponseHeaderCollection *headers;
    WCHAR *reason;
    IHttpRequestMessage *request;
    HttpResponseMessageSource source;
    HttpStatusCode status;
    HttpVersion version;
};

static inline struct resp_msg *resp_from_iface( IHttpResponseMessage *i )
{ return CONTAINING_RECORD( i, struct resp_msg, IHttpResponseMessage_iface ); }

static HRESULT WINAPI resp_QI( IHttpResponseMessage *i, REFIID iid, void **out )
{
    struct resp_msg *r = resp_from_iface( i );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpResponseMessage ))
        *out = &r->IHttpResponseMessage_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &r->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &r->IStringable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI resp_AddRef( IHttpResponseMessage *i ) { return InterlockedIncrement( &resp_from_iface( i )->ref ); }
static ULONG WINAPI resp_Release( IHttpResponseMessage *i )
{
    struct resp_msg *r = resp_from_iface( i );
    ULONG ref = InterlockedDecrement( &r->ref );
    if (!ref)
    {
        if (r->content) IHttpContent_Release( r->content );
        if (r->headers) IHttpResponseHeaderCollection_Release( r->headers );
        if (r->request) IHttpRequestMessage_Release( r->request );
        free( r->reason );
        DeleteCriticalSection( &r->cs );
        free( r );
    }
    return ref;
}
static HRESULT WINAPI resp_GetIids( IHttpResponseMessage *i, ULONG *c, IID **iids )
{
    IID *l;
    if (!c || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( 3 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IHttpResponseMessage; l[1] = IID_IClosable; l[2] = IID_IStringable;
    *c = 3; *iids = l; return S_OK;
}
static HRESULT WINAPI resp_GetRCN( IHttpResponseMessage *i, HSTRING *n )
{ if (!n) return E_POINTER; return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpResponseMessage, n ); }
static HRESULT WINAPI resp_GetTL( IHttpResponseMessage *i, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }

static HRESULT WINAPI resp_get_Content( IHttpResponseMessage *i, IHttpContent **v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs );
    if ((*v = r->content)) IHttpContent_AddRef( *v );
    LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_put_Content( IHttpResponseMessage *i, IHttpContent *v )
{
    struct resp_msg *r = resp_from_iface( i );
    IHttpContent *old;
    if (v) IHttpContent_AddRef( v );
    EnterCriticalSection( &r->cs );
    old = r->content; r->content = v;
    LeaveCriticalSection( &r->cs );
    if (old) IHttpContent_Release( old );
    return S_OK;
}
static HRESULT WINAPI resp_get_Headers( IHttpResponseMessage *i, IHttpResponseHeaderCollection **v )
{ IHttpResponseHeaderCollection_AddRef( (*v = resp_from_iface( i )->headers) ); return S_OK; }
static HRESULT WINAPI resp_get_IsSuccessStatusCode( IHttpResponseMessage *i, boolean *v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs );
    *v = (r->status >= 200 && r->status <= 299);
    LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_get_ReasonPhrase( IHttpResponseMessage *i, HSTRING *v )
{
    struct resp_msg *r = resp_from_iface( i );
    HRESULT hr;
    EnterCriticalSection( &r->cs );
    hr = WindowsCreateString( r->reason ? r->reason : L"", r->reason ? wcslen( r->reason ) : 0, v );
    LeaveCriticalSection( &r->cs );
    return hr;
}
static HRESULT WINAPI resp_put_ReasonPhrase( IHttpResponseMessage *i, HSTRING v )
{
    struct resp_msg *r = resp_from_iface( i );
    WCHAR *copy; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( v, &copy ))) return hr;
    EnterCriticalSection( &r->cs );
    free( r->reason ); r->reason = copy;
    LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_get_RequestMessage( IHttpResponseMessage *i, IHttpRequestMessage **v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs );
    if ((*v = r->request)) IHttpRequestMessage_AddRef( *v );
    LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_put_RequestMessage( IHttpResponseMessage *i, IHttpRequestMessage *v )
{
    struct resp_msg *r = resp_from_iface( i );
    IHttpRequestMessage *old;
    if (v) IHttpRequestMessage_AddRef( v );
    EnterCriticalSection( &r->cs );
    old = r->request; r->request = v;
    LeaveCriticalSection( &r->cs );
    if (old) IHttpRequestMessage_Release( old );
    return S_OK;
}
static HRESULT WINAPI resp_get_Source( IHttpResponseMessage *i, HttpResponseMessageSource *v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs ); *v = r->source; LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_put_Source( IHttpResponseMessage *i, HttpResponseMessageSource v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs ); r->source = v; LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_get_StatusCode( IHttpResponseMessage *i, HttpStatusCode *v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs ); *v = r->status; LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_put_StatusCode( IHttpResponseMessage *i, HttpStatusCode v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs ); r->status = v; LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_get_Version( IHttpResponseMessage *i, HttpVersion *v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs ); *v = r->version; LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_put_Version( IHttpResponseMessage *i, HttpVersion v )
{
    struct resp_msg *r = resp_from_iface( i );
    EnterCriticalSection( &r->cs ); r->version = v; LeaveCriticalSection( &r->cs );
    return S_OK;
}
static HRESULT WINAPI resp_EnsureSuccessStatusCode( IHttpResponseMessage *i, IHttpResponseMessage **result )
{
    struct resp_msg *r = resp_from_iface( i );
    HttpStatusCode st;
    if (!result) return E_POINTER;
    *result = NULL;
    EnterCriticalSection( &r->cs );
    st = r->status;
    LeaveCriticalSection( &r->cs );
    if (st >= 200 && st <= 299)
    {
        resp_AddRef( (*result = i) );
        return S_OK;
    }
    return (HRESULT)(0x80190000u | ((UINT32)st & 0xffffu));
}

static const IHttpResponseMessageVtbl resp_vtbl =
{
    resp_QI, resp_AddRef, resp_Release, resp_GetIids, resp_GetRCN, resp_GetTL,
    resp_get_Content, resp_put_Content, resp_get_Headers, resp_get_IsSuccessStatusCode,
    resp_get_ReasonPhrase, resp_put_ReasonPhrase, resp_get_RequestMessage, resp_put_RequestMessage,
    resp_get_Source, resp_put_Source, resp_get_StatusCode, resp_put_StatusCode,
    resp_get_Version, resp_put_Version, resp_EnsureSuccessStatusCode,
};

DEFINE_IINSPECTABLE_( resp_close, IClosable, struct resp_msg, resp_from_IClosable, IClosable_iface, &impl->IHttpResponseMessage_iface )
static HRESULT WINAPI resp_close_Close( IClosable *i )
{
    struct resp_msg *r = resp_from_IClosable( i );
    IHttpContent *c;
    EnterCriticalSection( &r->cs );
    c = r->content; r->content = NULL;
    LeaveCriticalSection( &r->cs );
    if (c)
    {
        IClosable *cl;
        if (SUCCEEDED(IHttpContent_QueryInterface( c, &IID_IClosable, (void **)&cl )))
        { IClosable_Close( cl ); IClosable_Release( cl ); }
        IHttpContent_Release( c );
    }
    return S_OK;
}
static const IClosableVtbl resp_close_vtbl =
{ resp_close_QueryInterface, resp_close_AddRef, resp_close_Release, resp_close_GetIids, resp_close_GetRuntimeClassName, resp_close_GetTrustLevel, resp_close_Close };

DEFINE_IINSPECTABLE_( resp_str, IStringable, struct resp_msg, resp_from_IStringable, IStringable_iface, &impl->IHttpResponseMessage_iface )
static HRESULT WINAPI resp_str_ToString( IStringable *i, HSTRING *out )
{
    struct resp_msg *r = resp_from_IStringable( i );
    IStringable *hs = NULL;
    HSTRING hh = NULL;
    HttpStatusCode st;
    HttpVersion ver;
    WCHAR *reason = NULL, *buf;
    const WCHAR *rs, *vs, *hdrs;
    SIZE_T needed;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    EnterCriticalSection( &r->cs );
    st = r->status;
    ver = r->version;
    if (r->reason) reason = wcsdup_len( r->reason, wcslen( r->reason ) );
    LeaveCriticalSection( &r->cs );

    if (SUCCEEDED(IHttpResponseHeaderCollection_QueryInterface( r->headers, &IID_IStringable, (void **)&hs )))
    { IStringable_ToString( hs, &hh ); IStringable_Release( hs ); }

    rs = reason ? reason : L"";
    vs = http_version_str( ver );
    hdrs = hh ? WindowsGetStringRawBuffer( hh, NULL ) : L"";
    needed = 64 + wcslen( rs ) + wcslen( vs ) + wcslen( hdrs ) + 1;
    if ((buf = malloc( needed * sizeof(WCHAR) )))
    {
        swprintf( buf, needed, L"StatusCode: %u, ReasonPhrase: '%s', Version: %s, Headers:\r\n%s",
                  (UINT32)st, rs, vs, hdrs );
        hr = WindowsCreateString( buf, wcslen( buf ), out );
        free( buf );
    }
    else hr = E_OUTOFMEMORY;
    free( reason );
    WindowsDeleteString( hh );
    return hr;
}
static const IStringableVtbl resp_str_vtbl =
{ resp_str_QueryInterface, resp_str_AddRef, resp_str_Release, resp_str_GetIids, resp_str_GetRuntimeClassName, resp_str_GetTrustLevel, resp_str_ToString };

HRESULT http_response_message_create( HttpStatusCode status_code, IHttpResponseMessage **out )
{
    struct resp_msg *r;
    const WCHAR *phrase;
    HRESULT hr;

    *out = NULL;
    if (!(r = calloc( 1, sizeof(*r) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = response_headers_create( &r->headers ))) { free( r ); return hr; }
    phrase = http_default_reason_phrase( status_code );
    r->reason = wcsdup_len( phrase, wcslen( phrase ) );
    r->IHttpResponseMessage_iface.lpVtbl = &resp_vtbl;
    r->IClosable_iface.lpVtbl = &resp_close_vtbl;
    r->IStringable_iface.lpVtbl = &resp_str_vtbl;
    r->ref = 1;
    r->status = status_code;
    r->version = HttpVersion_Http11;
    r->source = HttpResponseMessageSource_None;
    InitializeCriticalSectionEx( &r->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    *out = &r->IHttpResponseMessage_iface;
    return S_OK;
}

static HRESULT resp_activate( IInspectable **out )
{ return http_response_message_create( HttpStatusCode_Ok, (IHttpResponseMessage **)out ); }
static HRESULT WINAPI resp_fac_Create( IHttpResponseMessageFactory *f, HttpStatusCode st, IHttpResponseMessage **v )
{ return http_response_message_create( st, v ); }
DEFINE_STATICS_IINSPECTABLE( resp_fac, IHttpResponseMessageFactory )
static const IHttpResponseMessageFactoryVtbl resp_fac_vtbl =
{ resp_fac_QueryInterface, resp_fac_AddRef, resp_fac_Release, resp_fac_GetIids, resp_fac_GetRuntimeClassName, resp_fac_GetTrustLevel, resp_fac_Create };
static struct static_factory resp_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpResponseMessage, resp_activate, 1,
  { { &IID_IHttpResponseMessageFactory, { &resp_fac_vtbl, &resp_sf } } } };
IActivationFactory *http_response_message_factory = &resp_sf.IActivationFactory_iface;

/* ---- Try* Result objects (HttpRequestResult, HttpGetBufferResult, HttpGetInputStreamResult, HttpGetStringResult) ---- */

struct http_result
{
    IInspectable iface;
    IClosable IClosable_iface;
    IStringable IStringable_iface;
    LONG ref;
    const IID *iid;
    const WCHAR *class_name;
    HRESULT err;
    IHttpRequestMessage *req;
    IHttpResponseMessage *resp;
    IUnknown *val_obj;
    HSTRING val_str;
};

static inline struct http_result *res_from_iface( IInspectable *i )
{ return CONTAINING_RECORD( i, struct http_result, iface ); }
static HRESULT WINAPI res_QI( IInspectable *i, REFIID iid, void **out )
{
    struct http_result *r = res_from_iface( i );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, r->iid ))
        *out = &r->iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &r->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &r->IStringable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI res_AddRef( IInspectable *i ) { return InterlockedIncrement( &res_from_iface( i )->ref ); }
static ULONG WINAPI res_Release( IInspectable *i )
{
    struct http_result *r = res_from_iface( i );
    ULONG ref = InterlockedDecrement( &r->ref );
    if (!ref)
    {
        if (r->req) IHttpRequestMessage_Release( r->req );
        if (r->resp) IHttpResponseMessage_Release( r->resp );
        if (r->val_obj) IUnknown_Release( r->val_obj );
        if (r->val_str) WindowsDeleteString( r->val_str );
        free( r );
    }
    return ref;
}
static HRESULT WINAPI res_GetIids( IInspectable *i, ULONG *c, IID **iids )
{
    struct http_result *r = res_from_iface( i );
    IID *l;
    if (!c || !iids) return E_POINTER;
    if (!(l = CoTaskMemAlloc( 3 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = *r->iid; l[1] = IID_IClosable; l[2] = IID_IStringable; *c = 3; *iids = l; return S_OK;
}
static HRESULT WINAPI res_GetRCN( IInspectable *i, HSTRING *n )
{ struct http_result *r = res_from_iface( i ); if (!n) return E_POINTER; return WindowsCreateString( r->class_name, wcslen( r->class_name ), n ); }
static HRESULT WINAPI res_GetTL( IInspectable *i, TrustLevel *l )
{ if (!l) return E_POINTER; *l = BaseTrust; return S_OK; }
static HRESULT WINAPI res_get_ExtendedError( IInspectable *i, HRESULT *v )
{ if (!v) return E_POINTER; *v = res_from_iface( i )->err; return S_OK; }
static HRESULT WINAPI res_get_RequestMessage( IInspectable *i, IHttpRequestMessage **v )
{ struct http_result *r = res_from_iface( i ); if (!v) return E_POINTER; if ((*v = r->req)) IHttpRequestMessage_AddRef( *v ); return S_OK; }
static HRESULT WINAPI res_get_ResponseMessage( IInspectable *i, IHttpResponseMessage **v )
{ struct http_result *r = res_from_iface( i ); if (!v) return E_POINTER; if ((*v = r->resp)) IHttpResponseMessage_AddRef( *v ); return S_OK; }
static HRESULT WINAPI res_get_Succeeded( IInspectable *i, boolean *v )
{ if (!v) return E_POINTER; *v = SUCCEEDED(res_from_iface( i )->err); return S_OK; }
static HRESULT WINAPI res_get_Value_obj( IInspectable *i, IUnknown **v )
{ struct http_result *r = res_from_iface( i ); if (!v) return E_POINTER; if ((*v = r->val_obj)) IUnknown_AddRef( *v ); return S_OK; }
static HRESULT WINAPI res_get_Value_str( IInspectable *i, HSTRING *v )
{ if (!v) return E_POINTER; return WindowsDuplicateString( res_from_iface( i )->val_str, v ); }

static const IHttpRequestResultVtbl res_req_vtbl =
{ (void *)res_QI, (void *)res_AddRef, (void *)res_Release, (void *)res_GetIids, (void *)res_GetRCN, (void *)res_GetTL,
  (void *)res_get_ExtendedError, (void *)res_get_RequestMessage, (void *)res_get_ResponseMessage, (void *)res_get_Succeeded };
static const IHttpGetBufferResultVtbl res_buf_vtbl =
{ (void *)res_QI, (void *)res_AddRef, (void *)res_Release, (void *)res_GetIids, (void *)res_GetRCN, (void *)res_GetTL,
  (void *)res_get_ExtendedError, (void *)res_get_RequestMessage, (void *)res_get_ResponseMessage, (void *)res_get_Succeeded,
  (void *)res_get_Value_obj };
static const IHttpGetStringResultVtbl res_str_vtbl =
{ (void *)res_QI, (void *)res_AddRef, (void *)res_Release, (void *)res_GetIids, (void *)res_GetRCN, (void *)res_GetTL,
  (void *)res_get_ExtendedError, (void *)res_get_RequestMessage, (void *)res_get_ResponseMessage, (void *)res_get_Succeeded,
  (void *)res_get_Value_str };

DEFINE_IINSPECTABLE_( res_close, IClosable, struct http_result, res_from_IClosable, IClosable_iface, &impl->iface )
static HRESULT WINAPI res_close_Close( IClosable *i )
{
    struct http_result *r = res_from_IClosable( i );
    if (r->val_obj)
    {
        IClosable *cl;
        if (SUCCEEDED(IUnknown_QueryInterface( r->val_obj, &IID_IClosable, (void **)&cl )))
        { IClosable_Close( cl ); IClosable_Release( cl ); }
    }
    if (r->resp)
    {
        IClosable *cl;
        if (SUCCEEDED(IHttpResponseMessage_QueryInterface( r->resp, &IID_IClosable, (void **)&cl )))
        { IClosable_Close( cl ); IClosable_Release( cl ); }
    }
    return S_OK;
}
static const IClosableVtbl res_close_vtbl =
{ res_close_QueryInterface, res_close_AddRef, res_close_Release, res_close_GetIids, res_close_GetRuntimeClassName, res_close_GetTrustLevel, res_close_Close };

DEFINE_IINSPECTABLE_( res_stringable, IStringable, struct http_result, res_from_IStringable, IStringable_iface, &impl->iface )
static HRESULT WINAPI res_stringable_ToString( IStringable *i, HSTRING *out )
{
    struct http_result *r = res_from_IStringable( i );
    WCHAR buf[128];
    swprintf( buf, ARRAY_SIZE(buf), L"Succeeded: %s, ExtendedError: 0x%08lx",
              SUCCEEDED(r->err) ? L"true" : L"false", (unsigned long)r->err );
    return WindowsCreateString( buf, wcslen( buf ), out );
}
static const IStringableVtbl res_stringable_vtbl =
{ res_stringable_QueryInterface, res_stringable_AddRef, res_stringable_Release, res_stringable_GetIids, res_stringable_GetRuntimeClassName, res_stringable_GetTrustLevel, res_stringable_ToString };

static HRESULT http_result_new( const IID *iid, const WCHAR *class_name, const void *vtbl,
                                HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp,
                                IUnknown *val_obj, HSTRING val_str, void **out )
{
    struct http_result *r = calloc( 1, sizeof(*r) );
    if (!r) return E_OUTOFMEMORY;
    r->iface.lpVtbl = (IInspectableVtbl *)vtbl;
    r->IClosable_iface.lpVtbl = &res_close_vtbl;
    r->IStringable_iface.lpVtbl = &res_stringable_vtbl;
    r->ref = 1; r->iid = iid; r->class_name = class_name; r->err = err;
    if ((r->req = req)) IHttpRequestMessage_AddRef( req );
    if ((r->resp = resp)) IHttpResponseMessage_AddRef( resp );
    if ((r->val_obj = val_obj)) IUnknown_AddRef( val_obj );
    if (val_str) WindowsDuplicateString( val_str, &r->val_str );
    *out = &r->iface;
    return S_OK;
}

HRESULT http_request_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, IHttpRequestResult **out )
{ return http_result_new( &IID_IHttpRequestResult, RuntimeClass_Windows_Web_Http_HttpRequestResult, &res_req_vtbl, err, req, resp, NULL, NULL, (void **)out ); }
HRESULT http_get_buffer_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, IBuffer *val, IHttpGetBufferResult **out )
{ return http_result_new( &IID_IHttpGetBufferResult, RuntimeClass_Windows_Web_Http_HttpGetBufferResult, &res_buf_vtbl, err, req, resp, (IUnknown *)val, NULL, (void **)out ); }
HRESULT http_get_stream_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, IInputStream *val, IHttpGetInputStreamResult **out )
{ return http_result_new( &IID_IHttpGetInputStreamResult, RuntimeClass_Windows_Web_Http_HttpGetInputStreamResult, &res_buf_vtbl, err, req, resp, (IUnknown *)val, NULL, (void **)out ); }
HRESULT http_get_string_result_create( HRESULT err, IHttpRequestMessage *req, IHttpResponseMessage *resp, HSTRING val, IHttpGetStringResult **out )
{ return http_result_new( &IID_IHttpGetStringResult, RuntimeClass_Windows_Web_Http_HttpGetStringResult, &res_str_vtbl, err, req, resp, NULL, val, (void **)out ); }
