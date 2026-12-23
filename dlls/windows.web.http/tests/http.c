/*
 * Tests for Windows.Web.Http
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

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION 0xf0000

#include "winsock2.h"
#include "ws2tcpip.h"
#include "windef.h"
#include "winbase.h"

#define COBJMACROS
#include "initguid.h"
#include "objbase.h"
#include "winstring.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_Globalization
#define WIDL_using_Windows_Networking
#define WIDL_using_Windows_Networking_Sockets
#define WIDL_using_Windows_Security_Credentials
#define WIDL_using_Windows_Security_Cryptography_Certificates
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_System
#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Headers
#define WIDL_using_Windows_Web_Http_Filters
#include "robuffer.h"
#include "windows.foundation.h"
#include "windows.globalization.h"
#include "windows.networking.h"
#include "windows.networking.sockets.h"
#include "windows.security.credentials.h"
#include "windows.storage.streams.h"
#include "windows.system.h"
#include "windows.web.http.h"

#include "wine/test.h"

/* Pre-compressed gzip bytes for the ASCII string "hello gzip". */
static const unsigned char gzip_hello[] =
{
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff,
    0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0x48, 0xaf, 0xca, 0x2c,
    0x00, 0x00, 0x19, 0x6a, 0xd2, 0xdf, 0x0a, 0x00, 0x00, 0x00
};

static HSTRING make_hstr( const WCHAR *s )
{
    HSTRING h = NULL;
    HRESULT hr = WindowsCreateString( s, wcslen( s ), &h );
    ok( hr == S_OK, "WindowsCreateString failed %#lx.\n", hr );
    return h;
}

static IInspectable *activate_class( const WCHAR *name )
{
    IInspectable *obj = NULL;
    HSTRING h = make_hstr( name );
    HRESULT hr = RoActivateInstance( h, &obj );
    WindowsDeleteString( h );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "%s: got hr %#lx.\n", wine_dbgstr_w( name ), hr );
    return obj;
}

static HRESULT get_factory( const WCHAR *name, REFIID iid, void **out )
{
    HSTRING h = make_hstr( name );
    HRESULT hr = RoGetActivationFactory( h, iid, out );
    WindowsDeleteString( h );
    return hr;
}

static IUriRuntimeClass *make_uri( const WCHAR *str )
{
    IUriRuntimeClassFactory *fac = NULL;
    IUriRuntimeClass *uri = NULL;
    HSTRING hs;
    HRESULT hr;

    hr = get_factory( RuntimeClass_Windows_Foundation_Uri, &IID_IUriRuntimeClassFactory, (void **)&fac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hs = make_hstr( str );
    hr = IUriRuntimeClassFactory_CreateUri( fac, hs, &uri );
    ok( hr == S_OK, "CreateUri(%s) got hr %#lx.\n", wine_dbgstr_w( str ), hr );
    WindowsDeleteString( hs );
    IUriRuntimeClassFactory_Release( fac );
    return uri;
}

static IBuffer *make_buffer( const BYTE *bytes, UINT32 len )
{
    IBufferFactory *fac = NULL;
    IBufferByteAccess *acc = NULL;
    IBuffer *buf = NULL;
    BYTE *ptr = NULL;
    HRESULT hr;

    hr = get_factory( RuntimeClass_Windows_Storage_Streams_Buffer, &IID_IBufferFactory, (void **)&fac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBufferFactory_Create( fac, len, &buf );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IBufferFactory_Release( fac );
    if (len)
    {
        hr = IBuffer_QueryInterface( buf, &IID_IBufferByteAccess, (void **)&acc );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IBufferByteAccess_Buffer( acc, &ptr );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        memcpy( ptr, bytes, len );
        IBufferByteAccess_Release( acc );
    }
    hr = IBuffer_put_Length( buf, len );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return buf;
}

static void check_stringable( void *iface, const WCHAR *expected, unsigned int line )
{
    IStringable *st = NULL;
    HSTRING hs = NULL;
    HRESULT hr;

    hr = IUnknown_QueryInterface( (IUnknown *)iface, &IID_IStringable, (void **)&st );
    ok_(__FILE__, line)( hr == S_OK, "QI IStringable failed %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IStringable_ToString( st, &hs );
    ok_(__FILE__, line)( hr == S_OK, "ToString failed %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        const WCHAR *raw = WindowsGetStringRawBuffer( hs, NULL );
        ok_(__FILE__, line)( !wcscmp( raw, expected ), "got %s, expected %s.\n",
                             wine_dbgstr_w( raw ), wine_dbgstr_w( expected ) );
        WindowsDeleteString( hs );
    }
    IStringable_Release( st );
}

/* ---- Generic async completion waiter ---- */

struct async_waiter
{
    IInspectable iface;
    LONG ref;
    HANDLE event;
    AsyncStatus status;
    LONG calls;
};

static HRESULT WINAPI aw_QI( IInspectable *i, REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_HttpResponseMessage_HttpProgress ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_HSTRING_HttpProgress ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_HttpProgress ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_IInputStream_HttpProgress ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_HSTRING_UINT64 ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT64 ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_IInputStream_UINT64 ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_IBuffer_UINT32 ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationWithProgressCompletedHandler_UINT32_UINT32 ))
    {
        IInspectable_AddRef( (*out = i) );
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI aw_AddRef( IInspectable *i )
{ return InterlockedIncrement( &CONTAINING_RECORD( i, struct async_waiter, iface )->ref ); }
static ULONG WINAPI aw_Release( IInspectable *i )
{
    struct async_waiter *w = CONTAINING_RECORD( i, struct async_waiter, iface );
    ULONG r = InterlockedDecrement( &w->ref );
    if (!r) { CloseHandle( w->event ); free( w ); }
    return r;
}
static HRESULT WINAPI aw_Invoke( IInspectable *i, IInspectable *op, AsyncStatus st )
{
    struct async_waiter *w = CONTAINING_RECORD( i, struct async_waiter, iface );
    w->status = st;
    InterlockedIncrement( &w->calls );
    SetEvent( w->event );
    return S_OK;
}
static const struct { void *qi, *ar, *rel, *inv; } aw_vtbl = { aw_QI, aw_AddRef, aw_Release, aw_Invoke };

static struct async_waiter *make_waiter(void)
{
    struct async_waiter *w = calloc( 1, sizeof(*w) );
    w->iface.lpVtbl = (IInspectableVtbl *)&aw_vtbl;
    w->ref = 1;
    w->event = CreateEventW( NULL, TRUE, FALSE, NULL );
    return w;
}

static AsyncStatus wait_op( void *op, DWORD timeout_ms )
{
    struct async_waiter *w = make_waiter();
    IAsyncOperationWithProgress_UINT64_UINT64 *generic = op;
    DWORD r;
    AsyncStatus st = Error;
    HRESULT hr;

    hr = IAsyncOperationWithProgress_UINT64_UINT64_put_Completed(
        generic, (IAsyncOperationWithProgressCompletedHandler_UINT64_UINT64 *)&w->iface );
    ok( hr == S_OK, "put_Completed got hr %#lx.\n", hr );
    r = WaitForSingleObject( w->event, timeout_ms );
    ok( r == WAIT_OBJECT_0, "wait returned %lu.\n", r );
    st = w->status;
    aw_Release( &w->iface );
    return st;
}

/* Progress recorder */
struct prog_recorder
{
    IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress iface;
    LONG ref;
    LONG count;
    LONG saw_recv;
};

static HRESULT WINAPI pr_QI( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i, REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress ))
    { IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress_AddRef( (*out = i) ); return S_OK; }
    return E_NOINTERFACE;
}
static ULONG WINAPI pr_AddRef( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i )
{ return InterlockedIncrement( &CONTAINING_RECORD( i, struct prog_recorder, iface )->ref ); }
static ULONG WINAPI pr_Release( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i )
{
    struct prog_recorder *p = CONTAINING_RECORD( i, struct prog_recorder, iface );
    ULONG r = InterlockedDecrement( &p->ref );
    if (!r) free( p );
    return r;
}
static HRESULT WINAPI pr_Invoke( IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgress *i,
                                 IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *op, HttpProgress prog )
{
    struct prog_recorder *p = CONTAINING_RECORD( i, struct prog_recorder, iface );
    InterlockedIncrement( &p->count );
    if (prog.Stage == HttpProgressStage_ReceivingContent || prog.BytesReceived > 0)
        InterlockedExchange( &p->saw_recv, 1 );
    return S_OK;
}
static const IAsyncOperationProgressHandler_HttpResponseMessage_HttpProgressVtbl pr_vtbl =
{ pr_QI, pr_AddRef, pr_Release, pr_Invoke };

/* Custom IHttpFilter for testing HttpClientFactory::Create */
struct dummy_filter
{
    IHttpFilter IHttpFilter_iface;
    IClosable IClosable_iface;
    LONG ref;
    LONG send_calls;
};

static HRESULT WINAPI df_QI( IHttpFilter *i, REFIID iid, void **out )
{
    struct dummy_filter *d = CONTAINING_RECORD( i, struct dummy_filter, IHttpFilter_iface );
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpFilter ))
        *out = &d->IHttpFilter_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &d->IClosable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI df_AddRef( IHttpFilter *i )
{ return InterlockedIncrement( &CONTAINING_RECORD( i, struct dummy_filter, IHttpFilter_iface )->ref ); }
static ULONG WINAPI df_Release( IHttpFilter *i )
{
    struct dummy_filter *d = CONTAINING_RECORD( i, struct dummy_filter, IHttpFilter_iface );
    ULONG r = InterlockedDecrement( &d->ref );
    if (!r) free( d );
    return r;
}
static HRESULT WINAPI df_GetIids( IHttpFilter *i, ULONG *c, IID **iids ) { *c = 0; *iids = NULL; return S_OK; }
static HRESULT WINAPI df_GetRCN( IHttpFilter *i, HSTRING *n ) { return WindowsCreateString( L"DummyFilter", 11, n ); }
static HRESULT WINAPI df_GetTL( IHttpFilter *i, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI df_SendRequestAsync( IHttpFilter *i, IHttpRequestMessage *req,
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress **op )
{
    struct dummy_filter *d = CONTAINING_RECORD( i, struct dummy_filter, IHttpFilter_iface );
    InterlockedIncrement( &d->send_calls );
    *op = NULL;
    return E_ABORT;
}
static const IHttpFilterVtbl df_vtbl =
{ df_QI, df_AddRef, df_Release, df_GetIids, df_GetRCN, df_GetTL, df_SendRequestAsync };

static HRESULT WINAPI dfc_QI( IClosable *i, REFIID iid, void **out )
{ return df_QI( &CONTAINING_RECORD( i, struct dummy_filter, IClosable_iface )->IHttpFilter_iface, iid, out ); }
static ULONG WINAPI dfc_AddRef( IClosable *i ) { return df_AddRef( &CONTAINING_RECORD( i, struct dummy_filter, IClosable_iface )->IHttpFilter_iface ); }
static ULONG WINAPI dfc_Release( IClosable *i ) { return df_Release( &CONTAINING_RECORD( i, struct dummy_filter, IClosable_iface )->IHttpFilter_iface ); }
static HRESULT WINAPI dfc_GetIids( IClosable *i, ULONG *c, IID **iids ) { *c = 0; *iids = NULL; return S_OK; }
static HRESULT WINAPI dfc_GetRCN( IClosable *i, HSTRING *n ) { return WindowsCreateString( L"DummyFilter", 11, n ); }
static HRESULT WINAPI dfc_GetTL( IClosable *i, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI dfc_Close( IClosable *i ) { return S_OK; }
static const IClosableVtbl dfc_vtbl =
{ dfc_QI, dfc_AddRef, dfc_Release, dfc_GetIids, dfc_GetRCN, dfc_GetTL, dfc_Close };

/* ---- Test 1: HttpMethod ---- */

static void test_http_method(void)
{
    IHttpMethodStatics *stat = NULL;
    IHttpMethodFactory *fac = NULL;
    IHttpMethod *m = NULL;
    HSTRING hs;
    HRESULT hr;

    hr = get_factory( RuntimeClass_Windows_Web_Http_HttpMethod, &IID_IHttpMethodStatics, (void **)&stat );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IHttpMethodStatics_get_Get( stat, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"GET", __LINE__ );
    IHttpMethod_Release( m );

    hr = IHttpMethodStatics_get_Post( stat, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"POST", __LINE__ );
    IHttpMethod_Release( m );

    hr = IHttpMethodStatics_get_Put( stat, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"PUT", __LINE__ );
    IHttpMethod_Release( m );

    hr = IHttpMethodStatics_get_Delete( stat, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"DELETE", __LINE__ );
    IHttpMethod_Release( m );

    hr = IHttpMethodStatics_get_Head( stat, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"HEAD", __LINE__ );
    IHttpMethod_Release( m );

    hr = IHttpMethodStatics_get_Options( stat, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"OPTIONS", __LINE__ );
    IHttpMethod_Release( m );

    hr = IHttpMethodStatics_get_Patch( stat, &m );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"PATCH", __LINE__ );
    IHttpMethod_Release( m );

    IHttpMethodStatics_Release( stat );

    hr = get_factory( RuntimeClass_Windows_Web_Http_HttpMethod, &IID_IHttpMethodFactory, (void **)&fac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hs = make_hstr( L"PROPFIND" );
    hr = IHttpMethodFactory_Create( fac, hs, &m );
    WindowsDeleteString( hs );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( m, L"PROPFIND", __LINE__ );
    IHttpMethod_Release( m );

    hs = make_hstr( L"BAD METHOD" );
    m = (void *)0xdeadbeef;
    hr = IHttpMethodFactory_Create( fac, hs, &m );
    WindowsDeleteString( hs );
    /* to be measured on Windows: exact HRESULT for invalid HttpMethod token */
    ok( hr == E_INVALIDARG && !m, "got hr %#lx, m %p.\n", hr, m );
    IHttpMethodFactory_Release( fac );
}

/* ---- Test 2: Headers & Header Values ---- */

static void test_headers(void)
{
    IHttpMediaTypeHeaderValueStatics *mt_stat = NULL;
    IHttpMediaTypeHeaderValue *mt = NULL;
    IHttpCredentialsHeaderValueStatics *cr_stat = NULL;
    IHttpCredentialsHeaderValue *cr = NULL;
    IHttpProductInfoHeaderValueStatics *pi_stat = NULL;
    IHttpProductInfoHeaderValue *pi = NULL;
    IHttpClient *client = NULL;
    IInspectable *inst;
    IHttpRequestHeaderCollection *reqh = NULL;
    IMap_HSTRING_HSTRING *map = NULL;
    IVector_HttpMediaTypeWithQualityHeaderValue *accept_vec = NULL;
    IHttpMediaTypeWithQualityHeaderValueCollection *accept = NULL;
    IHttpMediaTypeWithQualityHeaderValue *acc_item = NULL;
    IHttpProductInfoHeaderValueCollection *ua = NULL;
    IHttpCookiePairHeaderValueCollection *ck = NULL;
    HSTRING k, v, out;
    boolean okb, replaced;
    UINT32 size;
    HRESULT hr;

    /* MediaType Parse / TryParse */
    hr = get_factory( RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeHeaderValue,
                      &IID_IHttpMediaTypeHeaderValueStatics, (void **)&mt_stat );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    v = make_hstr( L"text/html; charset=utf-8" );
    hr = IHttpMediaTypeHeaderValueStatics_Parse( mt_stat, v, &mt );
    WindowsDeleteString( v );
    ok( hr == S_OK && mt != NULL, "got hr %#lx.\n", hr );
    IHttpMediaTypeHeaderValue_get_MediaType( mt, &out );
    ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"text/html" ), "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IHttpMediaTypeHeaderValue_get_CharSet( mt, &out );
    ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"utf-8" ), "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    check_stringable( mt, L"text/html; charset=utf-8", __LINE__ );
    IHttpMediaTypeHeaderValue_Release( mt );

    v = make_hstr( L"not-a-media-type" );
    okb = TRUE;
    mt = (void *)0xdeadbeef;
    hr = IHttpMediaTypeHeaderValueStatics_TryParse( mt_stat, v, &mt, &okb );
    WindowsDeleteString( v );
    ok( hr == S_OK && !okb && !mt, "got hr %#lx, ok %d.\n", hr, okb );
    IHttpMediaTypeHeaderValueStatics_Release( mt_stat );

    /* Credentials Parse */
    hr = get_factory( RuntimeClass_Windows_Web_Http_Headers_HttpCredentialsHeaderValue,
                      &IID_IHttpCredentialsHeaderValueStatics, (void **)&cr_stat );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    v = make_hstr( L"Bearer tok123" );
    hr = IHttpCredentialsHeaderValueStatics_Parse( cr_stat, v, &cr );
    WindowsDeleteString( v );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IHttpCredentialsHeaderValue_get_Scheme( cr, &out );
    ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"Bearer" ), "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IHttpCredentialsHeaderValue_get_Token( cr, &out );
    ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"tok123" ), "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    check_stringable( cr, L"Bearer tok123", __LINE__ );
    IHttpCredentialsHeaderValue_Release( cr );
    IHttpCredentialsHeaderValueStatics_Release( cr_stat );

    /* ProductInfo Parse */
    hr = get_factory( RuntimeClass_Windows_Web_Http_Headers_HttpProductInfoHeaderValue,
                      &IID_IHttpProductInfoHeaderValueStatics, (void **)&pi_stat );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    v = make_hstr( L"WineApp/1.0" );
    hr = IHttpProductInfoHeaderValueStatics_Parse( pi_stat, v, &pi );
    WindowsDeleteString( v );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_stringable( pi, L"WineApp/1.0", __LINE__ );
    IHttpProductInfoHeaderValue_Release( pi );
    IHttpProductInfoHeaderValueStatics_Release( pi_stat );

    /* Map <-> typed two-way sync via HttpClient.DefaultRequestHeaders */
    inst = activate_class( RuntimeClass_Windows_Web_Http_HttpClient );
    ok( inst != NULL, "activate HttpClient failed.\n" );
    hr = IInspectable_QueryInterface( inst, &IID_IHttpClient, (void **)&client );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( inst );

    hr = IHttpClient_get_DefaultRequestHeaders( client, &reqh );
    ok( hr == S_OK && reqh != NULL, "got hr %#lx.\n", hr );
    hr = IHttpRequestHeaderCollection_QueryInterface( reqh, &IID_IMap_HSTRING_HSTRING, (void **)&map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* Insert via map -> read via typed Accept */
    k = make_hstr( L"accept" );
    v = make_hstr( L"text/html" );
    replaced = TRUE;
    hr = IMap_HSTRING_HSTRING_Insert( map, k, v, &replaced );
    ok( hr == S_OK && !replaced, "got hr %#lx, replaced %d.\n", hr, replaced );
    WindowsDeleteString( k ); WindowsDeleteString( v );

    k = make_hstr( L"ACCEPT" );
    okb = FALSE;
    hr = IMap_HSTRING_HSTRING_HasKey( map, k, &okb );
    ok( hr == S_OK && okb, "case-insensitive HasKey failed.\n" );
    WindowsDeleteString( k );

    hr = IHttpRequestHeaderCollection_get_Accept( reqh, &accept );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpMediaTypeWithQualityHeaderValueCollection_QueryInterface( accept,
            &IID_IVector_HttpMediaTypeWithQualityHeaderValue, (void **)&accept_vec );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    size = 0;
    hr = accept_vec ? IVector_HttpMediaTypeWithQualityHeaderValue_get_Size( accept_vec, &size ) : E_NOINTERFACE;
    ok( hr == S_OK && size == 1, "got hr %#lx, size %u.\n", hr, size );
    hr = accept_vec ? IVector_HttpMediaTypeWithQualityHeaderValue_GetAt( accept_vec, 0, &acc_item ) : E_NOINTERFACE;
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK && acc_item)
    {
        IHttpMediaTypeWithQualityHeaderValue_get_MediaType( acc_item, &out );
        ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"text/html" ), "got %s.\n", debugstr_hstring( out ) );
        WindowsDeleteString( out );
        IHttpMediaTypeWithQualityHeaderValue_Release( acc_item );
    }
    if (accept_vec) IVector_HttpMediaTypeWithQualityHeaderValue_Release( accept_vec );

    /* Add via typed ParseAdd -> visible in map */
    v = make_hstr( L"application/json" );
    hr = IHttpMediaTypeWithQualityHeaderValueCollection_ParseAdd( accept, v );
    WindowsDeleteString( v );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    k = make_hstr( L"Accept" );
    hr = IMap_HSTRING_HSTRING_Lookup( map, k, &out );
    WindowsDeleteString( k );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"text/html, application/json" ),
        "got hr %#lx, %s.\n", hr, debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IHttpMediaTypeWithQualityHeaderValueCollection_Release( accept );

    /* UserAgent space-separated */
    hr = IHttpRequestHeaderCollection_get_UserAgent( reqh, &ua );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    v = make_hstr( L"MyBot/2.0" );
    hr = IHttpProductInfoHeaderValueCollection_ParseAdd( ua, v );
    WindowsDeleteString( v );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    v = make_hstr( L"(Wine)" );
    hr = IHttpProductInfoHeaderValueCollection_ParseAdd( ua, v );
    WindowsDeleteString( v );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    k = make_hstr( L"User-Agent" );
    hr = IMap_HSTRING_HSTRING_Lookup( map, k, &out );
    WindowsDeleteString( k );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"MyBot/2.0 (Wine)" ),
        "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IHttpProductInfoHeaderValueCollection_Release( ua );

    /* Cookie semicolon-separated */
    hr = IHttpRequestHeaderCollection_get_Cookie( reqh, &ck );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    v = make_hstr( L"a=1" );
    hr = IHttpCookiePairHeaderValueCollection_ParseAdd( ck, v );
    WindowsDeleteString( v );
    v = make_hstr( L"b=2" );
    hr = IHttpCookiePairHeaderValueCollection_ParseAdd( ck, v );
    WindowsDeleteString( v );
    k = make_hstr( L"Cookie" );
    hr = IMap_HSTRING_HSTRING_Lookup( map, k, &out );
    WindowsDeleteString( k );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"a=1; b=2" ),
        "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IHttpCookiePairHeaderValueCollection_Release( ck );

    /* Authorization via map -> typed */
    k = make_hstr( L"Authorization" );
    v = make_hstr( L"Basic dXNlcjpwYXNz" );
    hr = IMap_HSTRING_HSTRING_Insert( map, k, v, &replaced );
    WindowsDeleteString( k ); WindowsDeleteString( v );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpRequestHeaderCollection_get_Authorization( reqh, &cr );
    ok( hr == S_OK && cr != NULL, "got hr %#lx.\n", hr );
    IHttpCredentialsHeaderValue_get_Scheme( cr, &out );
    ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"Basic" ), "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IHttpCredentialsHeaderValue_Release( cr );

    /* Clear removes all */
    hr = IMap_HSTRING_HSTRING_Clear( map );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IMap_HSTRING_HSTRING_get_Size( map, &size );
    ok( hr == S_OK && size == 0, "got hr %#lx, size %u.\n", hr, size );

    IMap_HSTRING_HSTRING_Release( map );
    IHttpRequestHeaderCollection_Release( reqh );
    IHttpClient_Release( client );
}

/* ---- Test 3: Filter & Client defaults (moved from twinapi.appcore) ---- */

static void test_filter_and_client_defaults(void)
{
    IHttpCacheControl *cache = NULL, *cache2 = NULL;
    IHttpBaseProtocolFilter2 *filter2 = NULL;
    IHttpBaseProtocolFilter3 *filter3 = NULL;
    IHttpBaseProtocolFilter5 *filter5 = NULL;
    IHttpBaseProtocolFilter *filter = NULL;
    IHttpCookieManager *cmgr = NULL;
    IHttpFilter *http_filter = NULL;
    IClosable *closable = NULL;
    IInspectable *instance, *object;
    IHttpClient *client = NULL;
    IHttpClientFactory *cfac = NULL;
    struct dummy_filter *df;
    IHttpRequestMessage *req = NULL;
    IHttpMethod *get_m = NULL;
    IHttpMethodStatics *mstat = NULL;
    IUriRuntimeClass *uri = NULL;
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *op = NULL;
    HttpCacheReadBehavior read;
    HttpCacheWriteBehavior write;
    HttpCookieUsageBehavior cookies;
    HttpVersion version;
    boolean value;
    HSTRING name;
    UINT32 count;
    HRESULT hr;

    /* HttpClient */
    instance = activate_class( RuntimeClass_Windows_Web_Http_HttpClient );
    if (!instance) { win_skip( "HttpClient not registered.\n" ); return; }
    hr = IInspectable_QueryInterface( instance, &IID_IHttpClient, (void **)&client );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( instance, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpClient_GetRuntimeClassName( client, &name );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( name, NULL ), RuntimeClass_Windows_Web_Http_HttpClient ),
        "got hr %#lx.\n", hr );
    WindowsDeleteString( name );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IClosable_Release( closable );
    IHttpClient_Release( client );
    IInspectable_Release( instance );

    /* HttpBaseProtocolFilter */
    instance = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
    ok( instance != NULL, "HttpBaseProtocolFilter not registered.\n" );
    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter, (void **)&filter );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( instance, &IID_IHttpFilter, (void **)&http_filter );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IHttpFilter_Release( http_filter );
    hr = IInspectable_QueryInterface( instance, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IClosable_Release( closable );
    hr = IHttpBaseProtocolFilter_GetRuntimeClassName( filter, &name );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( name, NULL ),
                               RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter ),
        "got hr %#lx.\n", hr );
    WindowsDeleteString( name );

    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_AllowAutoRedirect( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_AllowUI( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_AutomaticDecompression( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_UseProxy( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    count = 0;
    hr = IHttpBaseProtocolFilter_get_MaxConnectionsPerServer( filter, &count );
    ok( hr == S_OK && count == 6, "got hr %#lx, count %u.\n", hr, count );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter_get_ClientCertificate( filter, (ICertificate **)&object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter_get_ProxyCredential( filter, (IPasswordCredential **)&object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter_get_ServerCredential( filter, (IPasswordCredential **)&object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );

    hr = IHttpBaseProtocolFilter_put_AllowUI( filter, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpBaseProtocolFilter_get_AllowUI( filter, &value );
    ok( hr == S_OK && value == FALSE, "got hr %#lx, value %d.\n", hr, value );
    hr = IHttpBaseProtocolFilter_put_MaxConnectionsPerServer( filter, 3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpBaseProtocolFilter_get_MaxConnectionsPerServer( filter, &count );
    ok( hr == S_OK && count == 3, "got hr %#lx, count %u.\n", hr, count );

    hr = IHttpBaseProtocolFilter_get_CacheControl( filter, &cache );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpBaseProtocolFilter_get_CacheControl( filter, &cache2 );
    ok( hr == S_OK && cache2 == cache, "got hr %#lx, %p and %p.\n", hr, cache, cache2 );
    IHttpCacheControl_Release( cache2 );
    read = -1;
    hr = IHttpCacheControl_get_ReadBehavior( cache, &read );
    ok( hr == S_OK && read == HttpCacheReadBehavior_Default, "got hr %#lx, read %d.\n", hr, read );
    write = -1;
    hr = IHttpCacheControl_get_WriteBehavior( cache, &write );
    ok( hr == S_OK && write == HttpCacheWriteBehavior_Default, "got hr %#lx, write %d.\n", hr, write );
    IHttpCacheControl_Release( cache );

    hr = IHttpBaseProtocolFilter_get_CookieManager( filter, &cmgr );
    ok( hr == S_OK && cmgr != NULL, "got hr %#lx, cmgr %p.\n", hr, cmgr );
    if (cmgr) IHttpCookieManager_Release( cmgr );

    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter2, (void **)&filter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    version = -1;
    hr = IHttpBaseProtocolFilter2_get_MaxVersion( filter2, &version );
    /* to be measured on Windows: default MaxVersion (Http20 vs Http30 on newer Windows) */
    ok( hr == S_OK && version == HttpVersion_Http20, "got hr %#lx, version %d.\n", hr, version );
    IHttpBaseProtocolFilter2_Release( filter2 );

    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter3, (void **)&filter3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    cookies = -1;
    hr = IHttpBaseProtocolFilter3_get_CookieUsageBehavior( filter3, &cookies );
    ok( hr == S_OK && cookies == HttpCookieUsageBehavior_Default, "got hr %#lx, cookies %d.\n", hr, cookies );
    IHttpBaseProtocolFilter3_Release( filter3 );

    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter5, (void **)&filter5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter5_get_User( filter5, (IUser **)&object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );
    IHttpBaseProtocolFilter5_Release( filter5 );

    IHttpBaseProtocolFilter_Release( filter );
    IInspectable_Release( instance );

    /* Custom IHttpFilter passed to HttpClientFactory::Create gets called */
    df = calloc( 1, sizeof(*df) );
    df->IHttpFilter_iface.lpVtbl = &df_vtbl;
    df->IClosable_iface.lpVtbl = &dfc_vtbl;
    df->ref = 1;
    hr = get_factory( RuntimeClass_Windows_Web_Http_HttpClient, &IID_IHttpClientFactory, (void **)&cfac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpClientFactory_Create( cfac, &df->IHttpFilter_iface, &client );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IHttpClientFactory_Release( cfac );

    get_factory( RuntimeClass_Windows_Web_Http_HttpMethod, &IID_IHttpMethodStatics, (void **)&mstat );
    IHttpMethodStatics_get_Get( mstat, &get_m );
    IHttpMethodStatics_Release( mstat );
    uri = make_uri( L"http://127.0.0.1/custom-filter" );
    {
        IHttpRequestMessageFactory *rfac = NULL;
        get_factory( RuntimeClass_Windows_Web_Http_HttpRequestMessage, &IID_IHttpRequestMessageFactory, (void **)&rfac );
        hr = IHttpRequestMessageFactory_Create( rfac, get_m, uri, &req );
        IHttpRequestMessageFactory_Release( rfac );
    }
    IHttpMethod_Release( get_m );
    IUriRuntimeClass_Release( uri );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && op != NULL, "got hr %#lx.\n", hr );
    if (op)
    {
        AsyncStatus st = wait_op( op, 5000 );
        ok( st == Error, "got status %d.\n", st );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    }
    ok( df->send_calls == 1, "expected 1 custom filter call, got %ld.\n", df->send_calls );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client );
    df_Release( &df->IHttpFilter_iface );
}

/* ---- Test 4: Contents & Messages (no network) ---- */

static void test_contents_and_messages(void)
{
    IHttpStringContentFactory *sfac = NULL;
    IHttpBufferContentFactory *bfac = NULL;
    IHttpFormUrlEncodedContentFactory *ffac = NULL;
    IHttpResponseMessageFactory *rfac = NULL;
    IHttpContent *sc = NULL, *bc = NULL, *fc = NULL;
    IHttpContentHeaderCollection *ch = NULL;
    IHttpMediaTypeHeaderValue *mt = NULL;
    IHttpResponseMessage *resp = NULL, *checked = NULL;
    IAsyncOperationWithProgress_HSTRING_UINT64 *sop = NULL;
    IBuffer *buf = NULL;
    HSTRING hs, out;
    UINT64 len;
    boolean okb;
    HRESULT hr;

    hr = get_factory( RuntimeClass_Windows_Web_Http_HttpStringContent, &IID_IHttpStringContentFactory, (void **)&sfac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hs = make_hstr( L"hello world" );
    hr = IHttpStringContentFactory_CreateFromString( sfac, hs, &sc );
    WindowsDeleteString( hs );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IHttpStringContentFactory_Release( sfac );

    IHttpContent_get_Headers( sc, &ch );
    IHttpContentHeaderCollection_get_ContentType( ch, &mt );
    ok( mt != NULL, "default Content-Type missing.\n" );
    if (mt)
    {
        /* to be measured on Windows: exact casing of default charset ("UTF-8" vs "utf-8") */
        check_stringable( mt, L"text/plain; charset=UTF-8", __LINE__ );
        IHttpMediaTypeHeaderValue_Release( mt );
    }
    IHttpContentHeaderCollection_Release( ch );

    okb = FALSE; len = 0;
    hr = IHttpContent_TryComputeLength( sc, &len, &okb );
    ok( hr == S_OK && okb && len == 11, "got hr %#lx, ok %d, len %I64u.\n", hr, okb, len );

    hr = IHttpContent_ReadAsStringAsync( sc, &sop );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( wait_op( sop, 5000 ) == Completed, "ReadAsStringAsync failed.\n" );
    hr = IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( sop, &out );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hello world" ),
        "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IAsyncOperationWithProgress_HSTRING_UINT64_Release( sop );
    IHttpContent_Release( sc );

    /* HttpBufferContent with offset */
    buf = make_buffer( (const BYTE *)"abcdef", 6 );
    hr = get_factory( RuntimeClass_Windows_Web_Http_HttpBufferContent, &IID_IHttpBufferContentFactory, (void **)&bfac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpBufferContentFactory_CreateFromBufferWithOffset( bfac, buf, 2, 3, &bc );
    IHttpBufferContentFactory_Release( bfac );
    IBuffer_Release( buf );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpContent_ReadAsStringAsync( bc, &sop );
    ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "ReadAsStringAsync failed.\n" );
    hr = IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( sop, &out );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"cde" ), "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IAsyncOperationWithProgress_HSTRING_UINT64_Release( sop );
    IHttpContent_Release( bc );

    /* HttpFormUrlEncodedContent */
    {
        IHttpRequestHeaderCollection *hdrs = NULL;
        IMap_HSTRING_HSTRING *map = NULL;
        IIterable_IKeyValuePair_HSTRING_HSTRING *itb = NULL;
        IInspectable *inst = activate_class( RuntimeClass_Windows_Web_Http_HttpClient );
        IHttpClient *client = NULL;
        HSTRING k = make_hstr( L"key" ), v = make_hstr( L"a b&c" );
        boolean rep = FALSE;

        IInspectable_QueryInterface( inst, &IID_IHttpClient, (void **)&client );
        IInspectable_Release( inst );
        IHttpClient_get_DefaultRequestHeaders( client, &hdrs );
        IHttpRequestHeaderCollection_QueryInterface( hdrs, &IID_IMap_HSTRING_HSTRING, (void **)&map );
        IMap_HSTRING_HSTRING_Insert( map, k, v, &rep );
        WindowsDeleteString( k ); WindowsDeleteString( v );
        IMap_HSTRING_HSTRING_QueryInterface( map, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING, (void **)&itb );
        hr = get_factory( RuntimeClass_Windows_Web_Http_HttpFormUrlEncodedContent,
                          &IID_IHttpFormUrlEncodedContentFactory, (void **)&ffac );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IHttpFormUrlEncodedContentFactory_Create( ffac, itb, &fc );
        IHttpFormUrlEncodedContentFactory_Release( ffac );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IHttpContent_ReadAsStringAsync( fc, &sop );
        ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "ReadAsStringAsync failed.\n" );
        hr = IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( sop, &out );
        /* to be measured on Windows: space encoding ('+' vs '%20') in HttpFormUrlEncodedContent */
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"key=a+b%26c" ),
            "got %s.\n", debugstr_hstring( out ) );
        WindowsDeleteString( out );
        IAsyncOperationWithProgress_HSTRING_UINT64_Release( sop );
        IHttpContent_Release( fc );
        IIterable_IKeyValuePair_HSTRING_HSTRING_Release( itb );
        IMap_HSTRING_HSTRING_Release( map );
        IHttpRequestHeaderCollection_Release( hdrs );
        IHttpClient_Release( client );
    }

    /* HttpResponseMessage & EnsureSuccessStatusCode */
    hr = get_factory( RuntimeClass_Windows_Web_Http_HttpResponseMessage, &IID_IHttpResponseMessageFactory, (void **)&rfac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpResponseMessageFactory_Create( rfac, HttpStatusCode_NotFound, &resp );
    IHttpResponseMessageFactory_Release( rfac );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    okb = TRUE;
    IHttpResponseMessage_get_IsSuccessStatusCode( resp, &okb );
    ok( !okb, "404 should not be success.\n" );
    checked = (void *)0xdeadbeef;
    hr = IHttpResponseMessage_EnsureSuccessStatusCode( resp, &checked );
    /* to be measured on Windows: exact HRESULT returned by EnsureSuccessStatusCode for 404 */
    ok( hr == (HRESULT)0x80190194 && !checked, "got hr %#lx, checked %p.\n", hr, checked );
    IHttpResponseMessage_Release( resp );
}

/* ---- Local HTTP test server ---- */

struct test_server
{
    SOCKET listen_sock;
    int port;
    int other_port;
    HANDLE thread;
    HANDLE hold_event;
    HANDLE entered_hold;
    volatile LONG stop;
    char last_post[256];
    char last_auth_other[256];
    char last_cookie[256];
};

static int recv_http_request( SOCKET s, char *buf, int cap, char **body_out, int *body_len_out )
{
    int total = 0, cl = 0;
    char *hdr_end = NULL, *clp;

    while (total < cap - 1)
    {
        int n = recv( s, buf + total, cap - 1 - total, 0 );
        if (n <= 0) break;
        total += n;
        buf[total] = 0;
        if (!hdr_end && (hdr_end = strstr( buf, "\r\n\r\n" )))
        {
            clp = strstr( buf, "Content-Length:" );
            if (!clp) clp = strstr( buf, "content-length:" );
            if (clp) cl = atoi( clp + 15 );
            hdr_end += 4;
        }
        if (hdr_end && total >= (int)(hdr_end - buf) + cl) break;
    }
    if (hdr_end)
    {
        *body_out = hdr_end;
        *body_len_out = total - (int)(hdr_end - buf);
    }
    else { *body_out = buf + total; *body_len_out = 0; }
    return total;
}

static void handle_client_socket( struct test_server *srv, SOCKET cs, BOOL is_other )
{
    char req[4096], resp[1024];
    char *body = NULL, *line_end, *path, *sp;
    int blen = 0;

    if (recv_http_request( cs, req, sizeof(req), &body, &blen ) <= 0) { closesocket( cs ); return; }

    line_end = strstr( req, "\r\n" );
    if (line_end) *line_end = 0;
    path = strchr( req, ' ' );
    if (!path) { closesocket( cs ); return; }
    path++;
    sp = strchr( path, ' ' );
    if (sp) *sp = 0;

    if (is_other)
    {
        char *auth = strstr( line_end ? line_end + 2 : "", "Authorization:" );
        if (!auth) auth = strstr( line_end ? line_end + 2 : "", "authorization:" );
        if (auth)
        {
            char *ae = strstr( auth, "\r\n" );
            int al = ae ? (int)(ae - auth) : (int)strlen( auth );
            if (al >= (int)sizeof(srv->last_auth_other)) al = sizeof(srv->last_auth_other) - 1;
            memcpy( srv->last_auth_other, auth, al );
            srv->last_auth_other[al] = 0;
        }
        else strcpy( srv->last_auth_other, "NONE" );
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nother" );
        send( cs, resp, strlen( resp ), 0 );
        closesocket( cs );
        return;
    }

    if (!strcmp( path, "/hello" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nX-Custom: val\r\nContent-Length: 11\r\nConnection: close\r\n\r\nhello world" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/echo" ))
    {
        int n = min( blen, (int)sizeof(srv->last_post) - 1 );
        memcpy( srv->last_post, body, n );
        srv->last_post[n] = 0;
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", blen );
        send( cs, resp, strlen( resp ), 0 );
        if (blen) send( cs, body, blen, 0 );
    }
    else if (!strcmp( path, "/notfound" ))
    {
        sprintf( resp, "HTTP/1.1 404 Not Found\r\nContent-Length: 4\r\nConnection: close\r\n\r\nnope" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/redirect" ))
    {
        sprintf( resp, "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:%d/target\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
                 srv->other_port );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/chunked" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                       "5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/gzip" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
                 (unsigned)sizeof(gzip_hello) );
        send( cs, resp, strlen( resp ), 0 );
        send( cs, (const char *)gzip_hello, sizeof(gzip_hello), 0 );
    }
    else if (!strcmp( path, "/setcookie" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nSet-Cookie: sid=xyz123; Path=/\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/checkcookie" ))
    {
        char *ck = strstr( line_end ? line_end + 2 : "", "Cookie:" );
        if (!ck) ck = strstr( line_end ? line_end + 2 : "", "cookie:" );
        if (ck)
        {
            char *ce = strstr( ck, "\r\n" );
            int cl = ce ? (int)(ce - ck) : (int)strlen( ck );
            if (cl >= (int)sizeof(srv->last_cookie)) cl = sizeof(srv->last_cookie) - 1;
            memcpy( srv->last_cookie, ck, cl );
            srv->last_cookie[cl] = 0;
        }
        else strcpy( srv->last_cookie, "NONE" );
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/hold" ))
    {
        SetEvent( srv->entered_hold );
        WaitForSingleObject( srv->hold_event, 5000 );
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\ndone" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/slow" ))
    {
        Sleep( 150 );
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nslow" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else
    {
        sprintf( resp, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" );
        send( cs, resp, strlen( resp ), 0 );
    }
    closesocket( cs );
}

struct client_thread_arg { struct test_server *srv; SOCKET cs; BOOL is_other; };

static DWORD WINAPI client_worker( LPVOID p )
{
    struct client_thread_arg *a = p;
    handle_client_socket( a->srv, a->cs, a->is_other );
    free( a );
    return 0;
}

static DWORD WINAPI server_loop( LPVOID p )
{
    struct test_server *srv = p;
    SOCKET other_listen;
    struct sockaddr_in addr;
    int alen;

    other_listen = socket( AF_INET, SOCK_STREAM, 0 );
    memset( &addr, 0, sizeof(addr) );
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    bind( other_listen, (struct sockaddr *)&addr, sizeof(addr) );
    alen = sizeof(addr);
    getsockname( other_listen, (struct sockaddr *)&addr, &alen );
    srv->other_port = ntohs( addr.sin_port );
    listen( other_listen, 8 );

    while (!srv->stop)
    {
        fd_set fds;
        struct timeval tv = { 0, 50000 };
        FD_ZERO( &fds );
        FD_SET( srv->listen_sock, &fds );
        FD_SET( other_listen, &fds );
        if (select( 0, &fds, NULL, NULL, &tv ) > 0)
        {
            SOCKET ls = FD_ISSET( srv->listen_sock, &fds ) ? srv->listen_sock : other_listen;
            BOOL is_other = (ls == other_listen);
            SOCKET cs = accept( ls, NULL, NULL );
            if (cs != INVALID_SOCKET)
            {
                struct client_thread_arg *a = malloc( sizeof(*a) );
                a->srv = srv; a->cs = cs; a->is_other = is_other;
                CloseHandle( CreateThread( NULL, 0, client_worker, a, 0, NULL ) );
            }
        }
    }
    closesocket( other_listen );
    return 0;
}

static void test_client_network(void)
{
    struct test_server srv = {0};
    struct sockaddr_in addr;
    int alen;
    WCHAR url[128];
    IHttpClient *client = NULL;
    IInspectable *inst;
    IUriRuntimeClass *uri;
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *op = NULL, *op2 = NULL;
    IAsyncOperationWithProgress_HSTRING_HttpProgress *sop = NULL;
    IHttpResponseMessage *resp = NULL;
    IHttpContent *content = NULL;
    IAsyncOperationWithProgress_HSTRING_UINT64 *rsop = NULL;
    IAsyncInfo *info = NULL;
    HttpStatusCode status;
    HSTRING out;
    HRESULT hr;

    srv.listen_sock = socket( AF_INET, SOCK_STREAM, 0 );
    memset( &addr, 0, sizeof(addr) );
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    ok( bind( srv.listen_sock, (struct sockaddr *)&addr, sizeof(addr) ) == 0, "bind failed.\n" );
    alen = sizeof(addr);
    getsockname( srv.listen_sock, (struct sockaddr *)&addr, &alen );
    srv.port = ntohs( addr.sin_port );
    listen( srv.listen_sock, 16 );
    srv.hold_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    srv.entered_hold = CreateEventW( NULL, TRUE, FALSE, NULL );
    srv.thread = CreateThread( NULL, 0, server_loop, &srv, 0, NULL );
    while (!srv.other_port) Sleep( 10 );

    inst = activate_class( RuntimeClass_Windows_Web_Http_HttpClient );
    IInspectable_QueryInterface( inst, &IID_IHttpClient, (void **)&client );
    IInspectable_Release( inst );

    /* 1. GET + Completed set after end + Progress */
    {
        struct prog_recorder *pr = calloc( 1, sizeof(*pr) );
        pr->iface.lpVtbl = &pr_vtbl; pr->ref = 1;
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/hello", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetAsync( client, uri, &op );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && op != NULL, "GetAsync failed %#lx.\n", hr );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_put_Progress( op, &pr->iface );
        ok( wait_op( op, 5000 ) == Completed, "GET failed.\n" );
        hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        ok( hr == S_OK && resp != NULL, "GetResults failed %#lx.\n", hr );
        IHttpResponseMessage_get_StatusCode( resp, &status );
        ok( status == HttpStatusCode_Ok, "got status %d.\n", status );
        IHttpResponseMessage_get_Content( resp, &content );
        IHttpContent_ReadAsStringAsync( content, &rsop );
        ok( wait_op( rsop, 5000 ) == Completed, "ReadAsStringAsync failed.\n" );
        IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( rsop, &out );
        ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hello world" ), "got %s.\n", debugstr_hstring( out ) );
        WindowsDeleteString( out );
        IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop );
        IHttpContent_Release( content );
        IHttpResponseMessage_Release( resp );
        ok( pr->count > 0, "expected progress callbacks, got 0.\n" );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        pr_Release( &pr->iface );
    }

    /* 2. POST with HttpStringContent */
    {
        IHttpStringContentFactory *sfac = NULL;
        IHttpContent *body = NULL;
        HSTRING hbody = make_hstr( L"post-payload" );
        get_factory( RuntimeClass_Windows_Web_Http_HttpStringContent, &IID_IHttpStringContentFactory, (void **)&sfac );
        IHttpStringContentFactory_CreateFromString( sfac, hbody, &body );
        IHttpStringContentFactory_Release( sfac );
        WindowsDeleteString( hbody );

        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/echo", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_PostAsync( client, uri, body, &op );
        IUriRuntimeClass_Release( uri );
        IHttpContent_Release( body );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "POST string failed.\n" );
        ok( !strcmp( srv.last_post, "post-payload" ), "server got '%s'.\n", srv.last_post );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    }

    /* 3. POST with HttpStreamContent */
    {
        IHttpStreamContentFactory *stfac = NULL;
        IInspectable *ras = NULL;
        IOutputStream *os = NULL;
        IInputStream *is = NULL;
        IBuffer *wbuf = make_buffer( (const BYTE *)"stream-data", 11 );
        IAsyncOperationWithProgress_UINT32_UINT32 *wop = NULL;
        IHttpContent *body = NULL;

        ras = activate_class( L"Windows.Storage.Streams.InMemoryRandomAccessStream" );
        if (ras)
        {
            IRandomAccessStream *s = NULL;
            IInspectable_QueryInterface( ras, &IID_IOutputStream, (void **)&os );
            IInspectable_QueryInterface( ras, &IID_IRandomAccessStream, (void **)&s );
            IOutputStream_WriteAsync( os, wbuf, &wop );
            wait_op( wop, 5000 );
            IAsyncOperationWithProgress_UINT32_UINT32_Release( wop );
            IRandomAccessStream_Seek( s, 0 );
            hr = IRandomAccessStream_GetInputStreamAt( s, 0, &is );
            ok( hr == S_OK && is != NULL, "failed to get input stream, hr %#lx.\n", hr );
            get_factory( RuntimeClass_Windows_Web_Http_HttpStreamContent, &IID_IHttpStreamContentFactory, (void **)&stfac );
            hr = IHttpStreamContentFactory_CreateFromInputStream( stfac, is, &body );
            ok( hr == S_OK && body != NULL, "CreateFromInputStream failed, hr %#lx.\n", hr );
            IHttpStreamContentFactory_Release( stfac );

            swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/echo", srv.port );
            uri = make_uri( url );
            hr = IHttpClient_PostAsync( client, uri, body, &op );
            IUriRuntimeClass_Release( uri );
            ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "POST stream failed.\n" );
            ok( !strcmp( srv.last_post, "stream-data" ), "server got '%s'.\n", srv.last_post );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
            IHttpContent_Release( body );
            IInputStream_Release( is );
            IRandomAccessStream_Release( s );
            IOutputStream_Release( os );
            IInspectable_Release( ras );
        }
        else win_skip( "InMemoryRandomAccessStream unavailable.\n" );
        IBuffer_Release( wbuf );
    }

    /* 4. Status 404 + EnsureSuccessStatusCode + GetStringAsync */
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/notfound", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetStringAsync( client, uri, &sop );
    ok( hr == S_OK && wait_op( sop, 5000 ) == Error, "404 GetStringAsync should fail.\n" );
    out = NULL;
    hr = IAsyncOperationWithProgress_HSTRING_HttpProgress_GetResults( sop, &out );
    /* to be measured on Windows: exact HRESULT returned by GetStringAsync on 404 */
    ok( hr == (HRESULT)0x80190194, "got hr %#lx.\n", hr );
    IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );
    IUriRuntimeClass_Release( uri );

    /* 5. Cross-host redirect must NOT forward Authorization header */
    {
        IHttpRequestHeaderCollection *hdrs = NULL;
        IMap_HSTRING_HSTRING *map = NULL;
        HSTRING k = make_hstr( L"Authorization" ), v = make_hstr( L"Bearer secret" );
        boolean rep = FALSE;
        IHttpClient_get_DefaultRequestHeaders( client, &hdrs );
        IHttpRequestHeaderCollection_QueryInterface( hdrs, &IID_IMap_HSTRING_HSTRING, (void **)&map );
        IMap_HSTRING_HSTRING_Insert( map, k, v, &rep );
        WindowsDeleteString( k ); WindowsDeleteString( v );
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/redirect", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetAsync( client, uri, &op );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "redirect GET failed.\n" );
        ok( !strcmp( srv.last_auth_other, "NONE" ), "Authorization leaked on redirect: '%s'.\n", srv.last_auth_other );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        IMap_HSTRING_HSTRING_Clear( map );
        IMap_HSTRING_HSTRING_Release( map );
        IHttpRequestHeaderCollection_Release( hdrs );
    }

    /* 6. Chunked response */
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/chunked", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetStringAsync( client, uri, &sop );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "chunked GET failed.\n" );
    hr = IAsyncOperationWithProgress_HSTRING_HttpProgress_GetResults( sop, &out );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hello world" ),
        "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );

    /* 7. ResponseHeadersRead + stream reading afterwards */
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/hello", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "ResponseHeadersRead failed.\n" );
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    ok( hr == S_OK && resp != NULL, "got hr %#lx.\n", hr );
    IHttpResponseMessage_get_Content( resp, &content );
    IHttpContent_ReadAsStringAsync( content, &rsop );
    ok( wait_op( rsop, 5000 ) == Completed, "stream read failed.\n" );
    IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( rsop, &out );
    ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hello world" ), "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop );
    IHttpContent_Release( content );
    IHttpResponseMessage_Release( resp );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );

    /* 8. gzip automatic decompression */
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/gzip", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetStringAsync( client, uri, &sop );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "gzip GET failed.\n" );
    hr = IAsyncOperationWithProgress_HSTRING_HttpProgress_GetResults( sop, &out );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hello gzip" ),
        "got %s.\n", debugstr_hstring( out ) );
    WindowsDeleteString( out );
    IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );

    /* 9. Cookies roundtrip */
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/setcookie", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetStringAsync( client, uri, &sop );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "setcookie GET failed.\n" );
    IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );

    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/checkcookie", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetStringAsync( client, uri, &sop );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "checkcookie GET failed.\n" );
    ok( strstr( srv.last_cookie, "sid=xyz123" ) != NULL, "server got cookie '%s'.\n", srv.last_cookie );
    IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );

    /* 10. Cancel while response is held back */
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/hold", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetAsync( client, uri, &op );
    IUriRuntimeClass_Release( uri );
    ok( hr == S_OK, "hold GetAsync failed %#lx.\n", hr );
    ok( WaitForSingleObject( srv.entered_hold, 3000 ) == WAIT_OBJECT_0, "server did not receive /hold.\n" );
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_QueryInterface( op, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "QI IAsyncInfo failed %#lx.\n", hr );
    hr = IAsyncInfo_Cancel( info );
    ok( hr == S_OK, "Cancel failed %#lx.\n", hr );
    {
        AsyncStatus st = wait_op( op, 5000 );
        /* to be measured on Windows: exact status/error on Cancel */
        ok( st == Canceled, "got status %d, expected Canceled.\n", st );
        resp = NULL;
        hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        ok( hr == HRESULT_FROM_WIN32( ERROR_CANCELLED ), "got hr %#lx.\n", hr );
    }
    SetEvent( srv.hold_event );
    IAsyncInfo_Release( info );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );

    /* 11. Two concurrent requests */
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/slow", srv.port );
    uri = make_uri( url );
    hr = IHttpClient_GetAsync( client, uri, &op );
    ok( hr == S_OK, "concurrent 1 failed %#lx.\n", hr );
    hr = IHttpClient_GetAsync( client, uri, &op2 );
    ok( hr == S_OK, "concurrent 2 failed %#lx.\n", hr );
    IUriRuntimeClass_Release( uri );
    ok( wait_op( op, 5000 ) == Completed, "concurrent 1 did not complete.\n" );
    ok( wait_op( op2, 5000 ) == Completed, "concurrent 2 did not complete.\n" );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op2 );

    /* 12. Connection refused */
    {
        SOCKET tmp = socket( AF_INET, SOCK_STREAM, 0 );
        int dead_port;
        memset( &addr, 0, sizeof(addr) );
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
        bind( tmp, (struct sockaddr *)&addr, sizeof(addr) );
        alen = sizeof(addr);
        getsockname( tmp, (struct sockaddr *)&addr, &alen );
        dead_port = ntohs( addr.sin_port );
        closesocket( tmp );

        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/refused", dead_port );
        uri = make_uri( url );
        hr = IHttpClient_GetAsync( client, uri, &op );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( op, 5000 ) == Error, "connection refused should fail.\n" );
        resp = NULL;
        hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        /* to be measured on Windows: exact HRESULT on connection refused */
        ok( FAILED(hr), "expected failure hr, got %#lx.\n", hr );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    }

    IHttpClient_Release( client );
    srv.stop = 1;
    WaitForSingleObject( srv.thread, 3000 );
    CloseHandle( srv.thread );
    CloseHandle( srv.hold_event );
    CloseHandle( srv.entered_hold );
    closesocket( srv.listen_sock );
}

static void test_store_default_headers_referer(void)
{
    IInspectable *filter_inst = NULL;
    IHttpFilter *filter = NULL;
    IHttpClientFactory *cfac = NULL;
    IHttpClient *client = NULL;
    IHttpRequestHeaderCollection *hdrs = NULL;
    IMap_HSTRING_HSTRING *map = NULL;
    IIterable_IKeyValuePair_HSTRING_HSTRING *iterable = NULL;
    IUriRuntimeClass *referer = NULL;
    HSTRING key, val, out = NULL;
    boolean has = TRUE, replaced = TRUE;
    UINT32 size = 0;
    HRESULT hr;

    filter_inst = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
    ok( filter_inst != NULL, "HttpBaseProtocolFilter activation failed.\n" );
    if (!filter_inst) return;
    hr = IInspectable_QueryInterface( filter_inst, &IID_IHttpFilter, (void **)&filter );
    ok( hr == S_OK && filter != NULL, "got hr %#lx, filter %p.\n", hr, filter );
    IInspectable_Release( filter_inst );

    hr = get_factory( RuntimeClass_Windows_Web_Http_HttpClient, &IID_IHttpClientFactory, (void **)&cfac );
    ok( hr == S_OK && cfac != NULL, "got hr %#lx, cfac %p.\n", hr, cfac );
    hr = IHttpClientFactory_Create( cfac, filter, &client );
    ok( hr == S_OK && client != NULL, "got hr %#lx, client %p.\n", hr, client );
    IHttpClientFactory_Release( cfac );
    IHttpFilter_Release( filter );

    hr = IHttpClient_get_DefaultRequestHeaders( client, &hdrs );
    ok( hr == S_OK && hdrs != NULL, "got hr %#lx, hdrs %p.\n", hr, hdrs );

    hr = IHttpRequestHeaderCollection_QueryInterface( hdrs, &IID_IMap_HSTRING_HSTRING, (void **)&map );
    ok( hr == S_OK && map != NULL, "got hr %#lx, map %p.\n", hr, map );
    hr = IHttpRequestHeaderCollection_QueryInterface( hdrs, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING,
                                                      (void **)&iterable );
    ok( hr == S_OK && iterable != NULL, "got hr %#lx, iterable %p.\n", hr, iterable );

    key = make_hstr( L"Referer" );
    val = make_hstr( L"https://example.com/" );

    has = TRUE;
    hr = IMap_HSTRING_HSTRING_HasKey( map, key, &has );
    ok( hr == S_OK && !has, "got hr %#lx, has %d.\n", hr, has );

    replaced = TRUE;
    hr = IMap_HSTRING_HSTRING_Insert( map, key, val, &replaced );
    ok( hr == S_OK && !replaced, "got hr %#lx, replaced %d.\n", hr, replaced );

    has = FALSE;
    hr = IMap_HSTRING_HSTRING_HasKey( map, key, &has );
    ok( hr == S_OK && has, "got hr %#lx, has %d.\n", hr, has );

    hr = IMap_HSTRING_HSTRING_Lookup( map, key, &out );
    ok( hr == S_OK && out && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"https://example.com/" ),
        "got hr %#lx, %s.\n", hr, debugstr_hstring( out ) );
    WindowsDeleteString( out );
    out = NULL;

    hr = IMap_HSTRING_HSTRING_get_Size( map, &size );
    ok( hr == S_OK && size == 1, "got hr %#lx, size %u.\n", hr, size );

    hr = IHttpRequestHeaderCollection_get_Referer( hdrs, &referer );
    ok( hr == S_OK && referer != NULL, "got hr %#lx, referer %p.\n", hr, referer );
    if (referer)
    {
        hr = IUriRuntimeClass_get_AbsoluteUri( referer, &out );
        ok( hr == S_OK && out && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"https://example.com/" ),
            "got hr %#lx, %s.\n", hr, debugstr_hstring( out ) );
        WindowsDeleteString( out );
        out = NULL;
        IUriRuntimeClass_Release( referer );
    }

    hr = IMap_HSTRING_HSTRING_Remove( map, key );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    has = TRUE;
    hr = IMap_HSTRING_HSTRING_HasKey( map, key, &has );
    ok( hr == S_OK && !has, "got hr %#lx, has %d.\n", hr, has );

    WindowsDeleteString( val );
    WindowsDeleteString( key );
    IIterable_IKeyValuePair_HSTRING_HSTRING_Release( iterable );
    IMap_HSTRING_HSTRING_Release( map );
    IHttpRequestHeaderCollection_Release( hdrs );
    IHttpClient_Release( client );
}

START_TEST(http)
{
    WSADATA wsa;
    HRESULT hr;

    WSAStartup( MAKEWORD(2, 2), &wsa );
    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed %#lx.\n", hr );

    test_http_method();
    test_headers();
    test_filter_and_client_defaults();
    test_contents_and_messages();
    test_store_default_headers_referer();
    test_client_network();

    RoUninitialize();
    WSACleanup();
}
