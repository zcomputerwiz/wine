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
#include "winreg.h"
#include "winhttp.h"

#define COBJMACROS
#include "initguid.h"
#include "objbase.h"
#include "winstring.h"
#include "roapi.h"
#include "weakreference.h"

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
#include "windows.security.cryptography.certificates.h"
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

/* Like wait_op(), for an operation that may never end: no failure when it does not. */
static AsyncStatus poll_op( void *op, DWORD timeout_ms )
{
    ULONGLONG end = GetTickCount64() + timeout_ms;
    AsyncStatus st = Started;
    IAsyncInfo *info;
    HRESULT hr;

    hr = IUnknown_QueryInterface( (IUnknown *)op, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return Error;
    while (SUCCEEDED(IAsyncInfo_get_Status( info, &st )) && st == Started && GetTickCount64() < end) Sleep( 10 );
    IAsyncInfo_Release( info );
    return st;
}

/* A call on something closed fails itself, there is no operation (Windows 11 (26300)). */
static void check_closed( HRESULT hr, void *op, const char *what )
{
    ok( hr == RO_E_CLOSED, "%s: hr %#lx.\n", what, hr );
    if (SUCCEEDED(hr) && op) IUnknown_Release( (IUnknown *)op );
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

/* instance has one reference, which ends here */
static void check_weak_reference( IInspectable *instance, REFIID iid )
{
    IWeakReferenceSource *source;
    IWeakReference *weak = NULL;
    IInspectable *resolved;
    IUnknown *same;
    HRESULT hr;
    ULONG ref;

    hr = IInspectable_QueryInterface( instance, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IWeakReferenceSource_GetWeakReference( source, &weak );
        ok( hr == S_OK && weak, "got hr %#lx, weak %p.\n", hr, weak );
        IWeakReferenceSource_Release( source );
    }
    if (weak)
    {
        hr = IInspectable_QueryInterface( instance, iid, (void **)&same );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        resolved = NULL;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && resolved == (IInspectable *)same, "got hr %#lx, %p, expected %p.\n", hr, resolved, same );
        if (resolved) IInspectable_Release( resolved );
        IUnknown_Release( same );
    }
    ref = IInspectable_Release( instance );
    ok( !ref, "got ref %lu.\n", ref );
    if (weak)
    {
        resolved = (void *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "got hr %#lx, %p.\n", hr, resolved );
        IWeakReference_Release( weak );
    }
}

static void test_weak_references(void)
{
    IInspectable *instance;

    if ((instance = activate_class( RuntimeClass_Windows_Web_Http_HttpClient ))) check_weak_reference( instance, &IID_IClosable );
    if ((instance = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter ))) check_weak_reference( instance, &IID_IHttpBaseProtocolFilter5 );
}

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
    /* Measured on Windows 11 (26300): synchronous failure from custom filter is returned directly. */
    ok( hr == E_ABORT && op == NULL, "got hr %#lx, op %p.\n", hr, op );
    if (op)
    {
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
    HANDLE slow_body_event;
    HANDLE entered_slow_body;
    HANDLE slow_body_done;
    volatile LONG stop;
    char last_post[256];
    char last_auth_other[256];
    char last_cookie_other[256];
    char last_cookie[256];
};

static int recv_http_request( SOCKET s, char *buf, int cap, char **body_out, int *body_len_out )
{
    int total = 0, cl = 0;
    BOOL chunked = FALSE;
    char *hdr_end = NULL, *clp;

    while (total < cap - 1)
    {
        int n = recv( s, buf + total, cap - 1 - total, 0 );
        if (n <= 0) break;
        total += n;
        buf[total] = 0;
        if (!hdr_end && (hdr_end = strstr( buf, "\r\n\r\n" )))
        {
            char *te;
            clp = strstr( buf, "Content-Length:" );
            if (!clp) clp = strstr( buf, "content-length:" );
            if (clp && clp < hdr_end) cl = atoi( clp + 15 );
            te = strstr( buf, "Transfer-Encoding: chunked" );
            if (!te) te = strstr( buf, "transfer-encoding: chunked" );
            if (te && te < hdr_end) chunked = TRUE;
            hdr_end += 4;
        }
        if (hdr_end)
        {
            if (chunked)
            {
                if (strstr( hdr_end, "\r\n0\r\n\r\n" ) || !strncmp( hdr_end, "0\r\n\r\n", 5 ))
                    break;
            }
            else if (total >= (int)(hdr_end - buf) + cl)
                break;
        }
    }
    if (hdr_end)
    {
        if (chunked)
        {
            char *src = hdr_end, *dst = hdr_end;
            while (src < buf + total)
            {
                char *endp, *nl;
                unsigned long csz = strtoul( src, &endp, 16 );
                nl = strstr( endp, "\r\n" );
                if (!nl || !csz) break;
                src = nl + 2;
                if (src + csz > buf + total) break;
                memmove( dst, src, csz );
                dst += csz;
                src += csz;
                if (src + 2 <= buf + total && src[0] == '\r' && src[1] == '\n') src += 2;
            }
            *dst = 0;
            *body_out = hdr_end;
            *body_len_out = (int)(dst - hdr_end);
        }
        else
        {
            *body_out = hdr_end;
            *body_len_out = total - (int)(hdr_end - buf);
        }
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
        char *ck = strstr( line_end ? line_end + 2 : "", "Cookie:" );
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
        if (!ck) ck = strstr( line_end ? line_end + 2 : "", "cookie:" );
        if (ck)
        {
            char *ce = strstr( ck, "\r\n" );
            int cl = ce ? (int)(ce - ck) : (int)strlen( ck );
            if (cl >= (int)sizeof(srv->last_cookie_other)) cl = sizeof(srv->last_cookie_other) - 1;
            memcpy( srv->last_cookie_other, ck, cl );
            srv->last_cookie_other[cl] = 0;
        }
        else strcpy( srv->last_cookie_other, "NONE" );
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
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nCache-Control: no-store\r\nConnection: close\r\n\r\nok" );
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
    else if (!strcmp( path, "/cl100-cut50" ))
    {
        char body50[50];
        memset( body50, 'A', sizeof(body50) );
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\nConnection: close\r\n\r\n" );
        send( cs, resp, strlen( resp ), 0 );
        send( cs, body50, sizeof(body50), 0 );
    }
    else if (!strcmp( path, "/head-cl100" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\nConnection: close\r\n\r\n" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/chunked-cut-between" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                       "5\r\nhello\r\n" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/chunked-cut-inside" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n"
                       "a\r\nhel" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/chunked-gzip-cut" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Encoding: gzip\r\nConnection: close\r\n\r\n"
                       "1e\r\n" );
        send( cs, resp, strlen( resp ), 0 );
        send( cs, (const char *)gzip_hello, 16, 0 );
    }
    else if (!strcmp( path, "/cl100-full" ))
    {
        char b1[40], b2[60];
        memset( b1, 'X', sizeof(b1) );
        memset( b2, 'Y', sizeof(b2) );
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\nConnection: close\r\n\r\n" );
        send( cs, resp, strlen( resp ), 0 );
        send( cs, b1, sizeof(b1), 0 );
        send( cs, b2, sizeof(b2), 0 );
    }
    else if (!strcmp( path, "/cl100-cut80" ))
    {
        char b[80];
        memset( b, 'Z', sizeof(b) );
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\nConnection: close\r\n\r\n" );
        send( cs, resp, strlen( resp ), 0 );
        send( cs, b, sizeof(b), 0 );
    }
    else if (!strcmp( path, "/slow-body" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 10\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n12345" );
        send( cs, resp, strlen( resp ), 0 );
        SetEvent( srv->entered_slow_body );
        WaitForSingleObject( srv->slow_body_event, 5000 );
        send( cs, "67890", 5, 0 );
        SetEvent( srv->slow_body_done );
    }
    else if (!strcmp( path, "/second-body" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Length: 11\r\nConnection: close\r\n\r\nsecond-body" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/five" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 5\r\nCache-Control: no-store\r\nConnection: close\r\n\r\nhello" );
        send( cs, resp, strlen( resp ), 0 );
    }
    else if (!strcmp( path, "/win1252" ))
    {
        static const unsigned char body[] = { 'c', 'a', 'f', 0xe9 };
        sprintf( resp, "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=windows-1252\r\nContent-Length: 4\r\nConnection: close\r\n\r\n" );
        send( cs, resp, strlen( resp ), 0 );
        send( cs, (const char *)body, sizeof(body), 0 );
    }
    else if (!strcmp( path, "/setcookie-bad-attrs" ))
    {
        sprintf( resp, "HTTP/1.1 200 OK\r\n"
                       "Set-Cookie: badtld=1; Domain=com; Path=/\r\n"
                       "Set-Cookie: badip=1; Domain=0.1; Path=/\r\n"
                       "Set-Cookie: badsec=1; Secure; Path=/\r\n"
                       "Set-Cookie: badmatch=1; Domain=example.org; Path=/\r\n"
                       "Set-Cookie: maxage=ok; Max-Age=3600; Expires=Thu, 01 Jan 1970 00:00:00 GMT; Path=/\r\n"
                       "Content-Length: 2\r\nConnection: close\r\n\r\nok" );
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
    srv.slow_body_event = CreateEventW( NULL, TRUE, FALSE, NULL );
    srv.entered_slow_body = CreateEventW( NULL, TRUE, FALSE, NULL );
    srv.slow_body_done = CreateEventW( NULL, TRUE, FALSE, NULL );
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

    /* 5. Cross-port redirect must NOT forward Authorization header.
     * Per RFC 6265 cookies are not port-scoped, so Cookie is still sent on same-host
     * cross-port redirects (unmeasured on Windows). */
    {
        IHttpRequestHeaderCollection *hdrs = NULL;
        IMap_HSTRING_HSTRING *map = NULL;
        HSTRING k = make_hstr( L"Authorization" ), v = make_hstr( L"Bearer secret" );
        HSTRING ck = make_hstr( L"Cookie" ), cv = make_hstr( L"redir_c=1" );
        boolean rep = FALSE;
        IHttpClient_get_DefaultRequestHeaders( client, &hdrs );
        IHttpRequestHeaderCollection_QueryInterface( hdrs, &IID_IMap_HSTRING_HSTRING, (void **)&map );
        IMap_HSTRING_HSTRING_Insert( map, k, v, &rep );
        IMap_HSTRING_HSTRING_Insert( map, ck, cv, &rep );
        WindowsDeleteString( k ); WindowsDeleteString( v );
        WindowsDeleteString( ck ); WindowsDeleteString( cv );
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/redirect", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetAsync( client, uri, &op );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "redirect GET failed.\n" );
        ok( !strcmp( srv.last_auth_other, "NONE" ), "Authorization leaked on redirect: '%s'.\n", srv.last_auth_other );
        ok( strstr( srv.last_cookie_other, "redir_c=1" ) != NULL,
            "Cookie missing on same-host cross-port redirect: '%s'.\n", srv.last_cookie_other );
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
        /* Measured on Windows 11 (26300): GetResults on a Canceled op returns E_ILLEGAL_METHOD_CALL. */
        ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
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

    /* 13. C1: Content-Length 100 with 50 bytes and close (buffer, string, stream) */
    {
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL;
        IAsyncOperationWithProgress_IInputStream_UINT64 *isop = NULL;
        IAsyncOperationWithProgress_IBuffer_UINT32 *rop = NULL;
        IInputStream *strm = NULL;
        IBuffer *rbuf = NULL;

        /* Buffer */
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/cl100-cut50", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "cl100-cut50 headers failed.\n" );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        IHttpResponseMessage_get_Content( resp, &content );
        hr = IHttpContent_ReadAsBufferAsync( content, &bop );
        /* Measured on Windows 11 (26300): truncated bodies complete with S_OK and the arrived bytes. */
        ok( hr == S_OK && bop && wait_op( bop, 5000 ) == Completed, "cut50 ReadAsBufferAsync should complete.\n" );
        rbuf = NULL;
        hr = bop ? IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf ) : E_FAIL;
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        {
            UINT32 blen = 0;
            if (rbuf) { IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf ); }
        }
        if (bop) { IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop ); bop = NULL; }
        IHttpContent_Release( content ); content = NULL;
        IHttpResponseMessage_Release( resp ); resp = NULL;
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL;

        /* String */
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        ok( hr == S_OK && op && wait_op( op, 5000 ) == Completed, "cl100-cut50 headers failed.\n" );
        resp = NULL; content = NULL; rsop = NULL; out = NULL;
        if (op) IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        if (resp) IHttpResponseMessage_get_Content( resp, &content );
        hr = content ? IHttpContent_ReadAsStringAsync( content, &rsop ) : E_FAIL;
        ok( hr == S_OK && rsop && wait_op( rsop, 5000 ) == Completed, "cut50 ReadAsStringAsync should complete.\n" );
        hr = rsop ? IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( rsop, &out ) : E_FAIL;
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( out );
        if (rsop) { IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop ); rsop = NULL; }
        if (content) { IHttpContent_Release( content ); content = NULL; }
        if (resp) { IHttpResponseMessage_Release( resp ); resp = NULL; }
        if (op) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL; }

        /* Stream */
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        ok( hr == S_OK && op && wait_op( op, 5000 ) == Completed, "cl100-cut50 headers failed.\n" );
        resp = NULL; content = NULL; isop = NULL; strm = NULL;
        if (op) IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        if (resp) IHttpResponseMessage_get_Content( resp, &content );
        hr = content ? IHttpContent_ReadAsInputStreamAsync( content, &isop ) : E_FAIL;
        ok( hr == S_OK && isop && wait_op( isop, 5000 ) == Completed, "cut50 ReadAsInputStreamAsync failed.\n" );
        if (isop) { IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm ); IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop ); isop = NULL; }
        if (strm)
        {
            IBufferFactory *bfac = NULL;
            IBuffer *out_buf = NULL;
            UINT32 blen = 0;
            get_factory( RuntimeClass_Windows_Storage_Streams_Buffer, &IID_IBufferFactory, (void **)&bfac );
            IBufferFactory_Create( bfac, 128, &rbuf );
            IBufferFactory_Release( bfac );
            hr = IInputStream_ReadAsync( strm, rbuf, 128, InputStreamOptions_None, &rop );
            ok( hr == S_OK && rop && wait_op( rop, 5000 ) == Completed, "cut50 stream read should complete.\n" );
            hr = rop ? IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &out_buf ) : E_FAIL;
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            if (out_buf) { IBuffer_get_Length( out_buf, &blen ); IBuffer_Release( out_buf ); }
            if (rop) { IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop ); rop = NULL; }
            IBuffer_Release( rbuf ); rbuf = NULL;
        }
        /* Reading buffer again after truncated stream completes with S_OK on Windows 11 (26300). */
        bop = NULL;
        hr = content ? IHttpContent_ReadAsBufferAsync( content, &bop ) : E_FAIL;
        ok( hr == S_OK && bop && wait_op( bop, 5000 ) == Completed, "cut50 second ReadAsBufferAsync should complete.\n" );
        rbuf = NULL;
        hr = bop ? IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf ) : E_FAIL;
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        {
            UINT32 blen = 0;
            if (rbuf) { IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf ); }
        }
        if (bop) { IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop ); bop = NULL; }
        if (strm) IInputStream_Release( strm );
        if (content) { IHttpContent_Release( content ); content = NULL; }
        if (resp) { IHttpResponseMessage_Release( resp ); resp = NULL; }
        if (op) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL; }
        IUriRuntimeClass_Release( uri );
    }

    /* 14. C1: HEAD with Content-Length: 100 succeeds with 0 bytes */
    {
        IHttpMethodStatics *mstat = NULL;
        IHttpMethod *head_m = NULL;
        IHttpRequestMessageFactory *rfac = NULL;
        IHttpRequestMessage *req = NULL;
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL;
        IBuffer *rbuf = NULL;
        UINT32 blen = 99;

        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/head-cl100", srv.port );
        uri = make_uri( url );
        get_factory( RuntimeClass_Windows_Web_Http_HttpMethod, &IID_IHttpMethodStatics, (void **)&mstat );
        IHttpMethodStatics_get_Head( mstat, &head_m );
        IHttpMethodStatics_Release( mstat );
        get_factory( RuntimeClass_Windows_Web_Http_HttpRequestMessage, &IID_IHttpRequestMessageFactory, (void **)&rfac );
        IHttpRequestMessageFactory_Create( rfac, head_m, uri, &req );
        IHttpRequestMessageFactory_Release( rfac );
        IHttpMethod_Release( head_m );
        IUriRuntimeClass_Release( uri );
        hr = IHttpClient_SendRequestAsync( client, req, &op );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "HEAD failed.\n" );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        IHttpResponseMessage_get_Content( resp, &content );
        hr = IHttpContent_ReadAsBufferAsync( content, &bop );
        ok( hr == S_OK && wait_op( bop, 5000 ) == Completed, "HEAD ReadAsBufferAsync failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
        if (rbuf) { IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf ); }
        ok( blen == 0, "HEAD got %u bytes.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );
        IHttpContent_Release( content );
        IHttpResponseMessage_Release( resp );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        IHttpRequestMessage_Release( req );
    }

    /* 15. C2: chunked cut between/inside chunks and gzip cut (Windows 11 (26300): complete with S_OK) */
    {
        AsyncStatus st;

        sop = NULL; out = NULL;
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/chunked-cut-between", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetStringAsync( client, uri, &sop );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && sop && wait_op( sop, 5000 ) == Completed, "chunked cut between should complete.\n" );
        hr = sop ? IAsyncOperationWithProgress_HSTRING_HttpProgress_GetResults( sop, &out ) : E_FAIL;
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hello" ), "got hr %#lx, %s.\n", hr, debugstr_hstring( out ) );
        WindowsDeleteString( out );
        if (sop) { IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop ); sop = NULL; }

        sop = NULL; out = NULL;
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/chunked-cut-inside", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetStringAsync( client, uri, &sop );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && sop && wait_op( sop, 5000 ) == Completed, "chunked cut inside should complete.\n" );
        hr = sop ? IAsyncOperationWithProgress_HSTRING_HttpProgress_GetResults( sop, &out ) : E_FAIL;
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hel" ), "got hr %#lx, %s.\n", hr, debugstr_hstring( out ) );
        WindowsDeleteString( out );
        if (sop) { IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop ); sop = NULL; }

        sop = NULL; out = NULL;
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/chunked-gzip-cut", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetStringAsync( client, uri, &sop );
        IUriRuntimeClass_Release( uri );
        /* ours goes through winhttp, which refuses this answer (as winhttp on Windows does) */
        st = sop ? poll_op( sop, 5000 ) : Error;
        todo_wine ok( hr == S_OK && st == Completed, "chunked gzip cut: hr %#lx, status %d.\n", hr, st );
        hr = sop ? IAsyncOperationWithProgress_HSTRING_HttpProgress_GetResults( sop, &out ) : E_FAIL;
        todo_wine ok( hr == S_OK, "got hr %#lx.\n", hr );
        WindowsDeleteString( out );
        if (sop) { IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop ); sop = NULL; }
    }

    /* 16. C3: Close() during a slow body while a second request starts */
    {
        IClosable *cl = NULL;
        IAsyncOperationWithProgress_HSTRING_UINT64 *rsop1 = NULL;
        IHttpResponseMessage *resp2 = NULL;
        IHttpContent *content2 = NULL;
        IAsyncOperationWithProgress_HSTRING_UINT64 *rsop2 = NULL;
        HSTRING out2 = NULL;
        AsyncStatus st5 = -1;

        op = NULL; resp = NULL; content = NULL; op2 = NULL;
        ResetEvent( srv.entered_slow_body );
        ResetEvent( srv.slow_body_event );
        ResetEvent( srv.slow_body_done );
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/slow-body", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        IUriRuntimeClass_Release( uri );
        if (hr != S_OK || !op || wait_op( op, 5000 ) != Completed)
        {
            skip( "test 16: slow-body headers failed (hr %#lx).\n", hr );
            if (op) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL; }
        }
        else
        {
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            if (resp) IHttpResponseMessage_get_Content( resp, &content );
            hr = content ? IHttpContent_ReadAsStringAsync( content, &rsop1 ) : E_FAIL;
            ok( hr == S_OK && rsop1, "slow-body ReadAsStringAsync failed %#lx.\n", hr );
            ok( WaitForSingleObject( srv.entered_slow_body, 3000 ) == WAIT_OBJECT_0, "server did not reach /slow-body.\n" );

            if (content && SUCCEEDED(IHttpContent_QueryInterface( content, &IID_IClosable, (void **)&cl )) && cl)
            {
                IClosable_Close( cl );
                IClosable_Release( cl );
            }

            swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/second-body", srv.port );
            uri = make_uri( url );
            hr = IHttpClient_GetAsync( client, uri, &op2 );
            IUriRuntimeClass_Release( uri );
            ok( hr == S_OK && op2 && wait_op( op2, 5000 ) == Completed, "second-body GET failed.\n" );
            if (op2) IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op2, &resp2 );
            if (resp2) IHttpResponseMessage_get_Content( resp2, &content2 );
            hr = content2 ? IHttpContent_ReadAsStringAsync( content2, &rsop2 ) : E_FAIL;
            ok( hr == S_OK && rsop2 && wait_op( rsop2, 5000 ) == Completed, "second-body read failed.\n" );
            if (rsop2)
            {
                if (SUCCEEDED(IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( rsop2, &out2 )) && out2)
                {
                    ok( !wcscmp( WindowsGetStringRawBuffer( out2, NULL ), L"second-body" ),
                        "second body corrupted: %s.\n", debugstr_hstring( out2 ) );
                    WindowsDeleteString( out2 );
                }
                IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop2 );
            }
            if (content2) IHttpContent_Release( content2 );
            if (resp2) IHttpResponseMessage_Release( resp2 );
            if (op2) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op2 ); op2 = NULL; }

            SetEvent( srv.slow_body_event );
            if (rsop1)
            {
                st5 = poll_op( rsop1, 5000 );
                ok( st5 == Error || st5 == Completed || broken(st5 == Started), "unexpected slow-body status %d.\n", st5 );
                if (st5 == Completed)
                {
                    out = NULL;
                    hr = IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( rsop1, &out );
                    ok( hr == S_OK && (!out || !wcsstr( WindowsGetStringRawBuffer( out, NULL ), L"second" )),
                        "slow body got second request data: %s.\n", debugstr_hstring( out ) );
                    WindowsDeleteString( out );
                }
                IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop1 );
            }
            WaitForSingleObject( srv.slow_body_done, 5000 );
            if (content) { IHttpContent_Release( content ); content = NULL; }
            if (resp) { IHttpResponseMessage_Release( resp ); resp = NULL; }
            if (op) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL; }
        }
    }

    /* 17a. C4(a) with own HttpClient: two concurrent reads on unbuffered content -> second fails
     *      synchronously with E_ILLEGAL_METHOD_CALL (0x8000000e) on Windows 11 (26300). */
    {
        IHttpClient *c17 = NULL;
        IInspectable *inst17 = activate_class( RuntimeClass_Windows_Web_Http_HttpClient );
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL;
        IBuffer *rbuf = NULL;
        UINT32 blen = 0;
        AsyncStatus bst = -1;
        HRESULT hr_bop, hr_rsop = S_OK, hr_res = E_FAIL;

        if (inst17) { IInspectable_QueryInterface( inst17, &IID_IHttpClient, (void **)&c17 ); IInspectable_Release( inst17 ); }
        op = NULL; resp = NULL; content = NULL; rsop = NULL;
        ResetEvent( srv.entered_slow_body );
        ResetEvent( srv.slow_body_event );
        ResetEvent( srv.slow_body_done );
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/slow-body", srv.port );
        uri = make_uri( url );
        hr = c17 ? IHttpClient_GetWithOptionAsync( c17, uri, HttpCompletionOption_ResponseHeadersRead, &op ) : E_FAIL;
        IUriRuntimeClass_Release( uri );
        if (hr != S_OK || !op || wait_op( op, 5000 ) != Completed)
        {
            skip( "test 17a: headers failed (hr %#lx).\n", hr );
        }
        else
        {
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            if (resp) IHttpResponseMessage_get_Content( resp, &content );
            hr_bop = content ? IHttpContent_ReadAsBufferAsync( content, &bop ) : E_FAIL;
            ok( hr_bop == S_OK && bop, "17a ReadAsBufferAsync failed %#lx.\n", hr_bop );
            rsop = NULL;
            hr_rsop = content ? IHttpContent_ReadAsStringAsync( content, &rsop ) : E_FAIL;
            ok( hr_rsop == E_ILLEGAL_METHOD_CALL && !rsop, "17a second ReadAsStringAsync: hr %#lx, rsop %p.\n", hr_rsop, rsop );
            if (rsop) { IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop ); rsop = NULL; }
            WaitForSingleObject( srv.entered_slow_body, 3000 );
            SetEvent( srv.slow_body_event );
            if (bop)
            {
                bst = poll_op( bop, 5000 );
                if (bst == Completed)
                {
                    hr_res = IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
                    if (rbuf) { IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf ); }
                }
                IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );
            }
            WaitForSingleObject( srv.slow_body_done, 5000 );
            /* Windows 11 (26300): the refused second read closes the connection and the first never ends. */
            ok( (bst == Completed && hr_res == S_OK && blen == 10) || broken( bst == Started ), "17a buffer status=%d len=%u.\n", bst, blen );
        }
        if (content) { IHttpContent_Release( content ); content = NULL; }
        if (resp) { IHttpResponseMessage_Release( resp ); resp = NULL; }
        if (op) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL; }
        if (c17) IHttpClient_Release( c17 );
    }

    /* 17b. Same as 17a without the second read, to isolate whether the failed second read affects bop. */
    {
        IHttpClient *c17 = NULL;
        IInspectable *inst17 = activate_class( RuntimeClass_Windows_Web_Http_HttpClient );
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL;
        IBuffer *rbuf = NULL;
        UINT32 blen = 0;
        AsyncStatus bst = -1;
        HRESULT hr_bop, hr_res = E_FAIL;

        if (inst17) { IInspectable_QueryInterface( inst17, &IID_IHttpClient, (void **)&c17 ); IInspectable_Release( inst17 ); }
        op = NULL; resp = NULL; content = NULL;
        ResetEvent( srv.entered_slow_body );
        ResetEvent( srv.slow_body_event );
        ResetEvent( srv.slow_body_done );
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/slow-body", srv.port );
        uri = make_uri( url );
        hr = c17 ? IHttpClient_GetWithOptionAsync( c17, uri, HttpCompletionOption_ResponseHeadersRead, &op ) : E_FAIL;
        IUriRuntimeClass_Release( uri );
        if (hr != S_OK || !op || wait_op( op, 5000 ) != Completed)
        {
            skip( "test 17b: headers failed (hr %#lx).\n", hr );
        }
        else
        {
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            if (resp) IHttpResponseMessage_get_Content( resp, &content );
            hr_bop = content ? IHttpContent_ReadAsBufferAsync( content, &bop ) : E_FAIL;
            ok( hr_bop == S_OK && bop, "17b ReadAsBufferAsync failed %#lx.\n", hr_bop );
            WaitForSingleObject( srv.entered_slow_body, 3000 );
            SetEvent( srv.slow_body_event );
            if (bop)
            {
                bst = poll_op( bop, 5000 );
                if (bst == Completed)
                {
                    hr_res = IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
                    if (rbuf) { IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf ); }
                }
                IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );
            }
            WaitForSingleObject( srv.slow_body_done, 5000 );
            ok( bst == Completed && hr_res == S_OK && blen == 10, "17b buffer status=%d len=%u.\n", bst, blen );
        }
        if (content) { IHttpContent_Release( content ); content = NULL; }
        if (resp) { IHttpResponseMessage_Release( resp ); resp = NULL; }
        if (op) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL; }
        if (c17) IHttpClient_Release( c17 );
    }

    /* 18. C4(b): read again after a cancel (Windows 11 (26300): the content is closed). */
    {
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL;
        IAsyncInfo *cinfo = NULL;
        HRESULT read_hr;

        op = NULL; resp = NULL; content = NULL; rsop = NULL; out = NULL;
        ResetEvent( srv.entered_slow_body );
        ResetEvent( srv.slow_body_event );
        ResetEvent( srv.slow_body_done );
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/slow-body", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        IUriRuntimeClass_Release( uri );
        if (hr != S_OK || !op || wait_op( op, 5000 ) != Completed)
        {
            skip( "test 18: cancel-reread headers failed (hr %#lx).\n", hr );
        }
        else
        {
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            if (resp) IHttpResponseMessage_get_Content( resp, &content );
            hr = content ? IHttpContent_ReadAsBufferAsync( content, &bop ) : E_FAIL;
            ok( hr == S_OK && bop, "ReadAsBufferAsync failed %#lx.\n", hr );
            ok( WaitForSingleObject( srv.entered_slow_body, 3000 ) == WAIT_OBJECT_0, "server did not reach /slow-body.\n" );
            if (bop && SUCCEEDED(IAsyncOperationWithProgress_IBuffer_UINT64_QueryInterface( bop, &IID_IAsyncInfo, (void **)&cinfo )) && cinfo)
            {
                IAsyncInfo_Cancel( cinfo );
                IAsyncInfo_Release( cinfo );
            }
            if (bop)
            {
                ok( poll_op( bop, 5000 ) == Canceled, "expected Canceled.\n" );
                IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );
            }
            SetEvent( srv.slow_body_event );
            WaitForSingleObject( srv.slow_body_done, 5000 );
            Sleep( 100 );

            rsop = NULL; out = NULL;
            read_hr = content ? IHttpContent_ReadAsStringAsync( content, &rsop ) : E_FAIL;
            check_closed( read_hr, rsop, "string after a cancel" );
            rsop = NULL;
        }
        if (content) { IHttpContent_Release( content ); content = NULL; }
        if (resp) { IHttpResponseMessage_Release( resp ); resp = NULL; }
        if (op) { IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op ); op = NULL; }
    }

    /* 19. C4(c): ResponseHeadersRead stream unread / fully read (Windows 11 (26300)) */
    {
        IAsyncOperationWithProgress_IInputStream_UINT64 *isop = NULL;
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL;
        IAsyncOperationWithProgress_IBuffer_UINT32 *rop = NULL;
        IInputStream *strm = NULL, *strm2 = NULL;
        IBuffer *rbuf = NULL, *wbuf = NULL;
        IBufferFactory *bfac = NULL;
        UINT32 blen = 0;

        get_factory( RuntimeClass_Windows_Storage_Streams_Buffer, &IID_IBufferFactory, (void **)&bfac );
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/five", srv.port );
        uri = make_uri( url );

        /* Unread stream: buffer (x2), string, new stream all give 5 bytes. */
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "five unread headers failed.\n" );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        IHttpResponseMessage_get_Content( resp, &content );
        hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
        ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream get failed.\n" );
        IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
        IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
        IInputStream_Release( strm );

        hr = IHttpContent_ReadAsBufferAsync( content, &bop );
        ok( hr == S_OK && wait_op( bop, 5000 ) == Completed, "unread buffer 1 failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
        blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 5, "Windows 11 (26300): expected 5, got %u.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );

        hr = IHttpContent_ReadAsBufferAsync( content, &bop );
        ok( hr == S_OK && wait_op( bop, 5000 ) == Completed, "unread buffer 2 failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
        blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 5, "Windows 11 (26300): expected 5, got %u.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );

        hr = IHttpContent_ReadAsStringAsync( content, &rsop );
        ok( hr == S_OK && wait_op( rsop, 5000 ) == Completed, "unread string failed.\n" );
        IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( rsop, &out );
        ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"hello" ), "got %s.\n", debugstr_hstring( out ) );
        WindowsDeleteString( out );
        IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop );
        IHttpContent_Release( content );
        IHttpResponseMessage_Release( resp );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );

        /* Fully read stream: buffer, string, new stream give 0 bytes with S_OK. */
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "five read headers failed.\n" );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        IHttpResponseMessage_get_Content( resp, &content );
        hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
        ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream get failed.\n" );
        IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
        IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
        IBufferFactory_Create( bfac, 64, &wbuf );
        hr = IInputStream_ReadAsync( strm, wbuf, 64, InputStreamOptions_None, &rop );
        ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "stream read failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
        blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 5, "stream got %u bytes.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
        IBuffer_Release( wbuf );
        IInputStream_Release( strm );

        hr = IHttpContent_ReadAsBufferAsync( content, &bop );
        ok( hr == S_OK && wait_op( bop, 5000 ) == Completed, "after-EOF buffer failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
        blen = 99; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 0, "Windows 11 (26300): expected 0, got %u.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );

        hr = IHttpContent_ReadAsStringAsync( content, &rsop );
        ok( hr == S_OK && wait_op( rsop, 5000 ) == Completed, "after-EOF string failed.\n" );
        IAsyncOperationWithProgress_HSTRING_UINT64_GetResults( rsop, &out );
        ok( !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"" ), "got %s.\n", debugstr_hstring( out ) );
        WindowsDeleteString( out );
        IAsyncOperationWithProgress_HSTRING_UINT64_Release( rsop );

        hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
        ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "after-EOF new stream failed.\n" );
        IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm2 );
        IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
        IBufferFactory_Create( bfac, 64, &wbuf );
        hr = IInputStream_ReadAsync( strm2, wbuf, 64, InputStreamOptions_None, &rop );
        ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "after-EOF new stream read failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
        blen = 99; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 0, "Windows 11 (26300): expected 0, got %u.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
        IBuffer_Release( wbuf );
        IInputStream_Release( strm2 );

        IHttpContent_Release( content );
        IHttpResponseMessage_Release( resp );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );

        /* C1 (measured on Windows 11 (26300)):
         * - HttpClient.GetInputStreamAsync returns a readable stream even though
         *   the response and content were already released before the read. */
        {
            IAsyncOperationWithProgress_IInputStream_HttpProgress *gsop = NULL;
            hr = IHttpClient_GetInputStreamAsync( client, uri, &gsop );
            ok( hr == S_OK && wait_op( gsop, 5000 ) == Completed, "GetInputStreamAsync failed.\n" );
            IAsyncOperationWithProgress_IInputStream_HttpProgress_GetResults( gsop, &strm );
            IAsyncOperationWithProgress_IInputStream_HttpProgress_Release( gsop );
            IBufferFactory_Create( bfac, 64, &wbuf );
            hr = IInputStream_ReadAsync( strm, wbuf, 64, InputStreamOptions_None, &rop );
            ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "GetInputStreamAsync read failed.\n" );
            IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
            blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
            ok( blen == 5, "GetInputStreamAsync got %u bytes, expected 5.\n", blen );
            IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
            IBuffer_Release( wbuf );
            IInputStream_Release( strm );
        }

        /* C1 (measured on Windows 11 (26300)):
         * - Not buffered: ReadAsInputStreamAsync returns the SAME stream object
         *   every time, including after explicit Close() on the stream.
         * - After explicit Close() on the stream (while not buffered),
         *   ReadAsBufferAsync (each time), ReadAsStringAsync, and stream
         *   ReadAsync all fail with RO_E_CLOSED. */
        {
            IClosable *scl = NULL;
            hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
            ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "close-stream headers failed.\n" );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            IHttpResponseMessage_get_Content( resp, &content );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream 1 failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream 2 failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm2 );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
            ok( strm == strm2, "Windows 11 (26300): expected same stream object (%p vs %p).\n", strm, strm2 );
            IInputStream_Release( strm2 );

            IInputStream_QueryInterface( strm, &IID_IClosable, (void **)&scl );
            hr = IClosable_Close( scl );
            ok( hr == S_OK, "stream Close failed %#lx.\n", hr );
            IClosable_Release( scl );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream after Close failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm2 );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
            ok( strm == strm2, "Windows 11 (26300): expected same stream after Close (%p vs %p).\n", strm, strm2 );

            IBufferFactory_Create( bfac, 64, &wbuf );
            hr = IInputStream_ReadAsync( strm2, wbuf, 64, InputStreamOptions_None, &rop );
            check_closed( hr, rop, "closed stream read" );
            IBuffer_Release( wbuf );
            IInputStream_Release( strm2 );
            IInputStream_Release( strm );

            hr = IHttpContent_ReadAsBufferAsync( content, &bop );
            check_closed( hr, bop, "buffer 1 after stream Close" );

            hr = IHttpContent_ReadAsBufferAsync( content, &bop );
            check_closed( hr, bop, "buffer 2 after stream Close" );

            hr = IHttpContent_ReadAsStringAsync( content, &rsop );
            check_closed( hr, rsop, "string after stream Close" );

            IHttpContent_Release( content );
            IHttpResponseMessage_Release( resp );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        }

        /* C1 (measured on Windows 11 (26300)):
         * - Stream first (unread), then ReadAsBufferAsync: buffer gets all 5
         *   bytes, old stream then fails with RO_E_CLOSED, ReadAsInputStreamAsync
         *   gives a NEW object, and closing the old stream leaves content readable. */
        {
            IClosable *scl = NULL;
            hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
            ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "stream-then-buffer headers failed.\n" );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            IHttpResponseMessage_get_Content( resp, &content );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream 1 failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );

            hr = IHttpContent_ReadAsBufferAsync( content, &bop );
            ok( hr == S_OK && wait_op( bop, 5000 ) == Completed, "buffer failed.\n" );
            IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
            blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
            ok( blen == 5, "Windows 11 (26300): expected 5, got %u.\n", blen );
            IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );

            IBufferFactory_Create( bfac, 64, &wbuf );
            hr = IInputStream_ReadAsync( strm, wbuf, 64, InputStreamOptions_None, &rop );
            check_closed( hr, rop, "old stream after buffer" );
            IBuffer_Release( wbuf );

            IInputStream_QueryInterface( strm, &IID_IClosable, (void **)&scl );
            IClosable_Close( scl );
            IClosable_Release( scl );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "new stream after buffer failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm2 );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
            ok( strm != strm2, "Windows 11 (26300): expected new stream after buffer (%p vs %p).\n", strm, strm2 );

            IBufferFactory_Create( bfac, 64, &wbuf );
            hr = IInputStream_ReadAsync( strm2, wbuf, 64, InputStreamOptions_None, &rop );
            ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "new stream read failed.\n" );
            IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
            blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
            ok( blen == 5, "Windows 11 (26300): expected 5, got %u.\n", blen );
            IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
            IBuffer_Release( wbuf );
            IInputStream_Release( strm2 );
            IInputStream_Release( strm );

            hr = IHttpContent_ReadAsBufferAsync( content, &bop );
            ok( hr == S_OK && wait_op( bop, 5000 ) == Completed, "buffer after closing old stream failed.\n" );
            IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
            blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
            ok( blen == 5, "Windows 11 (26300): expected 5, got %u.\n", blen );
            IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );

            IHttpContent_Release( content );
            IHttpResponseMessage_Release( resp );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        }

        /* C1 (measured on Windows 11 (26300)):
         * - Buffered first: every ReadAsInputStreamAsync returns a NEW stream
         *   starting at the beginning; closing one does not close the content.
         * - Content closed (whether a stream was requested earlier or not):
         *   ReadAsInputStreamAsync fails with RO_E_CLOSED. */
        {
            IClosable *scl = NULL, *ccl = NULL;
            hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseContentRead, &op );
            ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "buffered GET failed.\n" );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            IHttpResponseMessage_get_Content( resp, &content );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "buffered stream 1 failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
            IBufferFactory_Create( bfac, 64, &wbuf );
            hr = IInputStream_ReadAsync( strm, wbuf, 64, InputStreamOptions_None, &rop );
            ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "buffered stream 1 read failed.\n" );
            IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
            blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
            ok( blen == 5, "Windows 11 (26300): expected 5, got %u.\n", blen );
            IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
            IBuffer_Release( wbuf );

            IInputStream_QueryInterface( strm, &IID_IClosable, (void **)&scl );
            IClosable_Close( scl );
            IClosable_Release( scl );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "buffered stream 2 failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm2 );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
            ok( strm != strm2, "Windows 11 (26300): expected new buffered stream (%p vs %p).\n", strm, strm2 );
            IBufferFactory_Create( bfac, 64, &wbuf );
            hr = IInputStream_ReadAsync( strm2, wbuf, 64, InputStreamOptions_None, &rop );
            ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "buffered stream 2 read failed.\n" );
            IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
            blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
            ok( blen == 5, "Windows 11 (26300): expected 5, got %u.\n", blen );
            IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
            IBuffer_Release( wbuf );
            IInputStream_Release( strm2 );
            IInputStream_Release( strm );

            IHttpContent_QueryInterface( content, &IID_IClosable, (void **)&ccl );
            IClosable_Close( ccl );
            IClosable_Release( ccl );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            check_closed( hr, isop, "stream after content Close" );

            IHttpContent_Release( content );
            IHttpResponseMessage_Release( resp );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        }

        /* C1 (measured on Windows 11 (26300)):
         * - Unbuffered content closed after stream was obtained:
         *   ReadAsInputStreamAsync fails with RO_E_CLOSED. */
        {
            IClosable *ccl = NULL;
            hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
            ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "unbuf-close headers failed.\n" );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
            IHttpResponseMessage_get_Content( resp, &content );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "unbuf-close stream 1 failed.\n" );
            IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
            IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
            IInputStream_Release( strm );

            IHttpContent_QueryInterface( content, &IID_IClosable, (void **)&ccl );
            IClosable_Close( ccl );
            IClosable_Release( ccl );

            hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
            check_closed( hr, isop, "stream after unbuf content Close" );
            hr = IHttpContent_ReadAsBufferAsync( content, &bop );
            check_closed( hr, bop, "buffer after unbuf content Close" );
            hr = IHttpContent_ReadAsStringAsync( content, &rsop );
            check_closed( hr, rsop, "string after unbuf content Close" );

            IHttpContent_Release( content );
            IHttpResponseMessage_Release( resp );
            IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        }

        IUriRuntimeClass_Release( uri );
        IBufferFactory_Release( bfac );
    }

    /* S1: cancel immediately after starting ReadAsBufferAsync (maybe before its worker runs), then read again. Windows 11 (26300)
     * goes by its own timing (S_OK, E_ILLEGAL_METHOD_CALL or E_HANDLE). In ours the content is closed, unless the first read was faster. */
    {
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL, *bop2 = NULL;
        IAsyncInfo *cinfo = NULL;
        AsyncStatus st;
        HRESULT hr2;

        op = NULL; resp = NULL; content = NULL;
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/five", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && op && wait_op( op, 5000 ) == Completed, "S1 headers failed.\n" );
        if (op) IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        if (resp) IHttpResponseMessage_get_Content( resp, &content );
        if (content)
        {
            hr = IHttpContent_ReadAsBufferAsync( content, &bop );
            if (bop && SUCCEEDED(IAsyncOperationWithProgress_IBuffer_UINT64_QueryInterface( bop, &IID_IAsyncInfo, (void **)&cinfo )) && cinfo)
            {
                IAsyncInfo_Cancel( cinfo );
                IAsyncInfo_Release( cinfo );
            }
            hr2 = IHttpContent_ReadAsBufferAsync( content, &bop2 );
            ok( hr == S_OK && bop, "S1: first read got %#lx.\n", hr );
            st = bop ? poll_op( bop, 5000 ) : Error;
            ok( hr2 == RO_E_CLOSED || (hr2 == S_OK && st == Completed) || broken( TRUE ),
                "S1: second read got %#lx, the first ended with status %d.\n", hr2, st );
            if (SUCCEEDED(hr2) && bop2) { poll_op( bop2, 5000 ); IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop2 ); }
            if (bop) IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );
            IHttpContent_Release( content );
        }
        if (resp) IHttpResponseMessage_Release( resp );
        if (op) IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    }

    /* 20. C1 + C4(c) partial stream: 40 bytes read by stream, then ReadAsBuffer gives 60;
     * same with server closing at 80 fails with ERROR_WINHTTP_CONNECTION_ERROR. */
    {
        IAsyncOperationWithProgress_IInputStream_UINT64 *isop = NULL;
        IAsyncOperationWithProgress_IBuffer_UINT64 *bop = NULL;
        IAsyncOperationWithProgress_IBuffer_UINT32 *rop = NULL;
        IInputStream *strm = NULL;
        IBuffer *wbuf = NULL, *rbuf = NULL;
        IBufferFactory *bfac = NULL;
        UINT32 blen = 0;

        get_factory( RuntimeClass_Windows_Storage_Streams_Buffer, &IID_IBufferFactory, (void **)&bfac );

        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/cl100-full", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "cl100-full headers failed.\n" );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        IHttpResponseMessage_get_Content( resp, &content );
        hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
        ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream get failed.\n" );
        IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
        IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
        IBufferFactory_Create( bfac, 40, &wbuf );
        hr = IInputStream_ReadAsync( strm, wbuf, 40, InputStreamOptions_None, &rop );
        ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "partial read failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
        blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 40, "expected 40, got %u.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
        IBuffer_Release( wbuf );
        IInputStream_Release( strm );

        hr = IHttpContent_ReadAsBufferAsync( content, &bop );
        ok( hr == S_OK && wait_op( bop, 5000 ) == Completed, "rest buffer failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf );
        blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 60, "expected 60, got %u.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );
        IHttpContent_Release( content );
        IHttpResponseMessage_Release( resp );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );

        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/cl100-cut80", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetWithOptionAsync( client, uri, HttpCompletionOption_ResponseHeadersRead, &op );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( op, 5000 ) == Completed, "cl100-cut80 headers failed.\n" );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        IHttpResponseMessage_get_Content( resp, &content );
        hr = IHttpContent_ReadAsInputStreamAsync( content, &isop );
        ok( hr == S_OK && wait_op( isop, 5000 ) == Completed, "stream get failed.\n" );
        IAsyncOperationWithProgress_IInputStream_UINT64_GetResults( isop, &strm );
        IAsyncOperationWithProgress_IInputStream_UINT64_Release( isop );
        IBufferFactory_Create( bfac, 40, &wbuf );
        hr = IInputStream_ReadAsync( strm, wbuf, 40, InputStreamOptions_None, &rop );
        ok( hr == S_OK && wait_op( rop, 5000 ) == Completed, "partial read failed.\n" );
        IAsyncOperationWithProgress_IBuffer_UINT32_GetResults( rop, &rbuf );
        blen = 0; IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf );
        ok( blen == 40, "expected 40, got %u.\n", blen );
        IAsyncOperationWithProgress_IBuffer_UINT32_Release( rop );
        IBuffer_Release( wbuf );
        IInputStream_Release( strm );

        hr = IHttpContent_ReadAsBufferAsync( content, &bop );
        /* Truncated body completes with the remaining 40 bytes (Windows 11 (26300)). */
        ok( hr == S_OK && bop && wait_op( bop, 5000 ) == Completed, "cut80 rest buffer should complete.\n" );
        rbuf = NULL;
        hr = bop ? IAsyncOperationWithProgress_IBuffer_UINT64_GetResults( bop, &rbuf ) : E_FAIL;
        blen = 0;
        if (rbuf) { IBuffer_get_Length( rbuf, &blen ); IBuffer_Release( rbuf ); }
        ok( hr == S_OK && blen == 40, "cut80 rest buffer: hr %#lx, len %u.\n", hr, blen );
        if (bop) IAsyncOperationWithProgress_IBuffer_UINT64_Release( bop );
        IHttpContent_Release( content );
        IHttpResponseMessage_Release( resp );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );

        IBufferFactory_Release( bfac );
    }

    /* 21. S1 + S2: Domain=com, IP suffix, Secure over HTTP, Max-Age over Expires */
    {
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/setcookie-bad-attrs", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetStringAsync( client, uri, &sop );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "setcookie-bad-attrs failed.\n" );
        IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );

        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/checkcookie", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetStringAsync( client, uri, &sop );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "checkcookie failed.\n" );
        ok( !strstr( srv.last_cookie, "badtld=" ), "Domain=com was accepted: '%s'.\n", srv.last_cookie );
        ok( !strstr( srv.last_cookie, "badip=" ), "IP suffix cookie was accepted: '%s'.\n", srv.last_cookie );
        ok( !strstr( srv.last_cookie, "badsec=" ), "Secure cookie from HTTP was accepted: '%s'.\n", srv.last_cookie );
        ok( !strstr( srv.last_cookie, "badmatch=" ), "Mismatched Domain cookie was kept: '%s'.\n", srv.last_cookie );
        ok( strstr( srv.last_cookie, "maxage=ok" ) != NULL, "Max-Age should win over Expires: '%s'.\n", srv.last_cookie );
        IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );

        /* S5: SetCookie tells whether it replaced a cookie; a date in the past deletes. */
        {
            IInspectable *finst = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
            IHttpBaseProtocolFilter *f = NULL;
            IHttpCookieManager *cm = NULL;
            IHttpCookieFactory *cfac = NULL;
            IHttpCookie *ck = NULL;
            IPropertyValueStatics *pvs = NULL;
            IInspectable *boxed = NULL;
            IReference_DateTime *exp = NULL;
            HSTRING hn = make_hstr( L"delme" ), hd = make_hstr( L"example.com" ), hp = make_hstr( L"/" );
            DateTime past = { 1 };
            boolean set_ok = FALSE;

            IInspectable_QueryInterface( finst, &IID_IHttpBaseProtocolFilter, (void **)&f );
            IInspectable_Release( finst );
            IHttpBaseProtocolFilter_get_CookieManager( f, &cm );
            get_factory( RuntimeClass_Windows_Web_Http_HttpCookie, &IID_IHttpCookieFactory, (void **)&cfac );
            IHttpCookieFactory_Create( cfac, hn, hd, hp, &ck );
            IHttpCookieFactory_Release( cfac );
            get_factory( RuntimeClass_Windows_Foundation_PropertyValue, &IID_IPropertyValueStatics, (void **)&pvs );
            IPropertyValueStatics_CreateDateTime( pvs, past, &boxed );
            IPropertyValueStatics_Release( pvs );
            IInspectable_QueryInterface( boxed, &IID_IReference_DateTime, (void **)&exp );
            IInspectable_Release( boxed );
            set_ok = 2;
            hr = IHttpCookieManager_SetCookie( cm, ck, &set_ok );
            ok( hr == S_OK && !set_ok, "new cookie: hr %#lx, result %d.\n", hr, set_ok );
            hr = IHttpCookieManager_SetCookie( cm, ck, &set_ok );
            ok( hr == S_OK && set_ok == TRUE, "same cookie again: hr %#lx, result %d.\n", hr, set_ok );
            IHttpCookie_put_Expires( ck, exp );
            IReference_DateTime_Release( exp );
            hr = IHttpCookieManager_SetCookie( cm, ck, &set_ok );
            ok( hr == S_OK && set_ok == TRUE, "date in the past, cookie there: hr %#lx, result %d.\n", hr, set_ok );
            hr = IHttpCookieManager_SetCookie( cm, ck, &set_ok );
            ok( hr == S_OK && !set_ok, "date in the past, no cookie: hr %#lx, result %d.\n", hr, set_ok );
            IHttpCookie_Release( ck );
            IHttpCookieManager_Release( cm );
            IHttpBaseProtocolFilter_Release( f );
            WindowsDeleteString( hn ); WindowsDeleteString( hd ); WindowsDeleteString( hp );
        }
    }

    /* 22. S5: windows-1252 charset decoding */
    {
        static const WCHAR expected[] = { 'c', 'a', 'f', 0x00e9, 0 };
        swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/win1252", srv.port );
        uri = make_uri( url );
        hr = IHttpClient_GetStringAsync( client, uri, &sop );
        IUriRuntimeClass_Release( uri );
        ok( hr == S_OK && wait_op( sop, 5000 ) == Completed, "win1252 GET failed.\n" );
        hr = IAsyncOperationWithProgress_HSTRING_HttpProgress_GetResults( sop, &out );
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), expected ),
            "got %s.\n", debugstr_hstring( out ) );
        WindowsDeleteString( out );
        IAsyncOperationWithProgress_HSTRING_HttpProgress_Release( sop );
    }

    IHttpClient_Release( client );
    srv.stop = 1;
    WaitForSingleObject( srv.thread, 3000 );
    CloseHandle( srv.thread );
    CloseHandle( srv.hold_event );
    CloseHandle( srv.entered_hold );
    CloseHandle( srv.slow_body_event );
    CloseHandle( srv.entered_slow_body );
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

struct dummy_cert_val_handler
{
    ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs iface;
    LONG ref;
    LONG calls;
};

static HRESULT WINAPI dcv_QI(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i,
        REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs ))
    {
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_AddRef( (*out = i) );
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI dcv_AddRef(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i )
{ return InterlockedIncrement( &CONTAINING_RECORD( i, struct dummy_cert_val_handler, iface )->ref ); }
static ULONG WINAPI dcv_Release(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i )
{
    struct dummy_cert_val_handler *h = CONTAINING_RECORD( i, struct dummy_cert_val_handler, iface );
    ULONG r = InterlockedDecrement( &h->ref );
    if (!r) free( h );
    return r;
}
static HRESULT WINAPI dcv_Invoke(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i,
        IHttpBaseProtocolFilter *sender, IHttpServerCustomValidationRequestedEventArgs *args )
{
    InterlockedIncrement( &CONTAINING_RECORD( i, struct dummy_cert_val_handler, iface )->calls );
    return S_OK;
}
static const ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgsVtbl dcv_vtbl =
{ dcv_QI, dcv_AddRef, dcv_Release, dcv_Invoke };

static void test_ignorable_cert_errors_and_validation_event(void)
{
    static const struct
    {
        ChainValidationResult val;
        BOOL accepted;
    } cases[] =
    {
        /* Measured on Windows 11 (26300) for Append */
        { ChainValidationResult_Success,                           FALSE },
        { ChainValidationResult_Untrusted,                         TRUE  },
        { ChainValidationResult_Revoked,                           FALSE },
        { ChainValidationResult_Expired,                           TRUE  },
        { ChainValidationResult_IncompleteChain,                   TRUE  },
        { ChainValidationResult_InvalidSignature,                  FALSE },
        { ChainValidationResult_WrongUsage,                        TRUE  },
        { ChainValidationResult_InvalidName,                       TRUE  },
        { ChainValidationResult_InvalidCertificateAuthorityPolicy, FALSE },
        { ChainValidationResult_BasicConstraintsError,             FALSE },
        { ChainValidationResult_UnknownCriticalExtension,          FALSE },
        { ChainValidationResult_RevocationInformationMissing,      TRUE  },
        { ChainValidationResult_RevocationFailure,                 TRUE  },
        { ChainValidationResult_OtherErrors,                       FALSE },
    };
    IInspectable *inst;
    IHttpBaseProtocolFilter *filter = NULL;
    IHttpBaseProtocolFilter4 *filter4 = NULL;
    IVector_ChainValidationResult *vec = NULL;
    EventRegistrationToken tok1 = {0}, tok2 = {0};
    UINT32 i, size;
    ChainValidationResult repl[2];
    HRESULT hr;

    inst = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
    ok( inst != NULL, "HttpBaseProtocolFilter activation failed.\n" );
    if (!inst) return;
    IInspectable_QueryInterface( inst, &IID_IHttpBaseProtocolFilter, (void **)&filter );
    IInspectable_QueryInterface( inst, &IID_IHttpBaseProtocolFilter4, (void **)&filter4 );
    IInspectable_Release( inst );

    hr = IHttpBaseProtocolFilter_get_IgnorableServerCertificateErrors( filter, &vec );
    ok( hr == S_OK && vec != NULL, "got hr %#lx.\n", hr );

    for (i = 0; i < ARRAY_SIZE(cases); i++)
    {
        UINT32 before = 99, after = 99;
        IVector_ChainValidationResult_get_Size( vec, &before );
        hr = IVector_ChainValidationResult_Append( vec, cases[i].val );
        IVector_ChainValidationResult_get_Size( vec, &after );
        if (cases[i].accepted)
        {
            ok( hr == S_OK && after == before + 1, "Append(%d): got hr %#lx, %u -> %u.\n",
                cases[i].val, hr, before, after );
        }
        else
        {
            ok( hr == E_INVALIDARG && after == before, "Append(%d): got hr %#lx, %u -> %u.\n",
                cases[i].val, hr, before, after );
        }
    }

    /* InsertAt / SetAt / ReplaceAll by analogy (unmeasured on Windows) */
    size = 0;
    IVector_ChainValidationResult_get_Size( vec, &size );
    hr = IVector_ChainValidationResult_InsertAt( vec, 0, ChainValidationResult_Revoked );
    ok( hr == E_INVALIDARG, "InsertAt(Revoked) got hr %#lx.\n", hr );
    hr = IVector_ChainValidationResult_SetAt( vec, 0, ChainValidationResult_InvalidSignature );
    ok( hr == E_INVALIDARG, "SetAt(InvalidSignature) got hr %#lx.\n", hr );
    repl[0] = ChainValidationResult_Untrusted;
    repl[1] = ChainValidationResult_Revoked;
    hr = IVector_ChainValidationResult_ReplaceAll( vec, 2, repl );
    ok( hr == E_INVALIDARG, "ReplaceAll with Revoked got hr %#lx.\n", hr );
    {
        UINT32 after = 0;
        IVector_ChainValidationResult_get_Size( vec, &after );
        ok( after == size, "rejected mutators changed size %u -> %u.\n", size, after );
    }

    /* C5 add_ / remove_ registration and lifetime checks (live TLS server tests
     * are not in tests/http.c because this test suite has no local TLS server). */
    {
        struct dummy_cert_val_handler *h = calloc( 1, sizeof(*h) );
        h->iface.lpVtbl = &dcv_vtbl;
        h->ref = 1;
        hr = IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, NULL, &tok1 );
        ok( hr == E_INVALIDARG, "add(NULL) got hr %#lx.\n", hr );
        hr = IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok1 );
        ok( hr == S_OK && tok1.value != 0, "add 1 got hr %#lx, tok %I64d.\n", hr, tok1.value );
        ok( h->ref == 2, "expected ref 2 after add, got %ld.\n", h->ref );
        hr = IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok2 );
        ok( hr == S_OK && tok2.value != tok1.value, "add 2 got hr %#lx, tok %I64d.\n", hr, tok2.value );
        ok( h->ref == 3, "expected ref 3 after add 2, got %ld.\n", h->ref );
        hr = IHttpBaseProtocolFilter4_remove_ServerCustomValidationRequested( filter4, tok1 );
        ok( hr == S_OK && h->ref == 2, "remove 1 got hr %#lx, ref %ld.\n", hr, h->ref );
        hr = IHttpBaseProtocolFilter4_remove_ServerCustomValidationRequested( filter4, tok1 );
        ok( hr == S_OK && h->ref == 2, "double remove got hr %#lx, ref %ld.\n", hr, h->ref );
        hr = IHttpBaseProtocolFilter4_remove_ServerCustomValidationRequested( filter4, tok2 );
        ok( hr == S_OK && h->ref == 1, "remove 2 got hr %#lx, ref %ld.\n", hr, h->ref );
        /* Add one back and let filter release clean it up. */
        hr = IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok1 );
        ok( hr == S_OK && h->ref == 2, "re-add got hr %#lx, ref %ld.\n", hr, h->ref );
        dcv_Release( &h->iface );
    }

    IVector_ChainValidationResult_Release( vec );
    IHttpBaseProtocolFilter4_Release( filter4 );
    IHttpBaseProtocolFilter_Release( filter );
}

/* ---- Live TLS ServerCustomValidationRequested & Certificate tests ---- */

enum tls_handler_mode
{
    TLS_MODE_NOP,
    TLS_MODE_INSPECT,
    TLS_MODE_REJECT,
    TLS_MODE_FAIL_HR,
    TLS_MODE_DEFER_COMPLETE,
    TLS_MODE_DEFER_REJECT,
    TLS_MODE_DEFER_HANG,
};

struct tls_val_handler
{
    ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs iface;
    LONG ref;
    enum tls_handler_mode mode;
    LONG calls;
    IHttpRequestMessage *expected_req;
    const char *expected_serial_hex;
    const char *expected_sha1_hex;
    const char *expected_sha256_hex;
    BOOL inspect_ok;
    CRITICAL_SECTION cs;
    IDeferral *held_deferral;
    HANDLE thread;
};

struct tls_defer_arg
{
    IHttpServerCustomValidationRequestedEventArgs *args;
    IDeferral *deferral;
    DWORD delay_ms;
    BOOL reject;
};

static DWORD WINAPI tls_defer_thread( LPVOID p )
{
    struct tls_defer_arg *a = p;
    Sleep( a->delay_ms );
    if (a->reject)
        IHttpServerCustomValidationRequestedEventArgs_Reject( a->args );
    IDeferral_Complete( a->deferral );
    IDeferral_Release( a->deferral );
    IHttpServerCustomValidationRequestedEventArgs_Release( a->args );
    free( a );
    return 0;
}

static BOOL parse_hex_bytes( const char *hex, BYTE *out, UINT32 *out_len, UINT32 cap )
{
    UINT32 n = 0;
    const char *p = hex;

    if (!hex || !*hex) return FALSE;
    while (*p)
    {
        unsigned int hi, lo;
        while (*p == ':' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (p[0] >= '0' && p[0] <= '9') hi = p[0] - '0';
        else if (p[0] >= 'a' && p[0] <= 'f') hi = p[0] - 'a' + 10;
        else if (p[0] >= 'A' && p[0] <= 'F') hi = p[0] - 'A' + 10;
        else return FALSE;
        if (!p[1]) return FALSE;
        if (p[1] >= '0' && p[1] <= '9') lo = p[1] - '0';
        else if (p[1] >= 'a' && p[1] <= 'f') lo = p[1] - 'a' + 10;
        else if (p[1] >= 'A' && p[1] <= 'F') lo = p[1] - 'A' + 10;
        else return FALSE;
        if (n >= cap) return FALSE;
        out[n++] = (BYTE)((hi << 4) | lo);
        p += 2;
    }
    *out_len = n;
    return n > 0;
}

static void inspect_tls_args( struct tls_val_handler *h, IHttpBaseProtocolFilter *sender,
                              IHttpServerCustomValidationRequestedEventArgs *args )
{
    IVector_ChainValidationResult *ig = NULL;
    IHttpRequestMessage *req = NULL;
    ICertificate *cert = NULL;
    ICertificate2 *cert2 = NULL;
    IVectorView_ChainValidationResult *errs = NULL;
    IVectorView_Certificate *inters = NULL;
    SocketSslErrorSeverity sev = -1;
    UINT32 count = 0, i, sz = 0;
    BYTE *bytes = NULL;
    BYTE expected[64];
    UINT32 expected_len = 0;
    IBuffer *blob = NULL;
    HSTRING hs = NULL, alg = NULL;
    DateTime vf = {0}, vt = {0};
    FILETIME now_ft;
    INT64 now_t;
    BOOL saw_untrusted = FALSE, saw_invalid_name = FALSE;
    HRESULT hr;

    h->inspect_ok = TRUE;

    /* Must not hold any internal filter lock while invoking the handler. */
    hr = IHttpBaseProtocolFilter_get_IgnorableServerCertificateErrors( sender, &ig );
    ok( hr == S_OK && ig != NULL, "case 2: get_IgnorableServerCertificateErrors hr %#lx.\n", hr );
    if (ig) IVector_ChainValidationResult_Release( ig );

    hr = IHttpServerCustomValidationRequestedEventArgs_get_RequestMessage( args, &req );
    ok( hr == S_OK && req == h->expected_req, "case 2: RequestMessage hr %#lx, %p vs %p.\n",
        hr, req, h->expected_req );
    if (req) IHttpRequestMessage_Release( req );

    hr = IHttpServerCustomValidationRequestedEventArgs_get_ServerCertificate( args, &cert );
    ok( hr == S_OK && cert != NULL, "case 2: ServerCertificate hr %#lx, cert %p.\n", hr, cert );
    if (cert)
    {
        hr = ICertificate_get_Subject( cert, &hs );
        ok( hr == S_OK && hs != NULL, "case 2: Subject hr %#lx.\n", hr );
        if (SUCCEEDED(hr) && hs)
        {
            trace( "case 2: Subject=%s\n", wine_dbgstr_w( WindowsGetStringRawBuffer( hs, NULL ) ) );
            ok( WindowsGetStringLen( hs ) > 0, "case 2: Subject is empty.\n" );
            WindowsDeleteString( hs );
        }

        hs = NULL;
        hr = ICertificate_get_Issuer( cert, &hs );
        ok( hr == S_OK && hs != NULL, "case 2: Issuer hr %#lx.\n", hr );
        if (SUCCEEDED(hr) && hs)
        {
            trace( "case 2: Issuer=%s\n", wine_dbgstr_w( WindowsGetStringRawBuffer( hs, NULL ) ) );
            ok( WindowsGetStringLen( hs ) > 0, "case 2: Issuer is empty.\n" );
            WindowsDeleteString( hs );
        }

        bytes = NULL; sz = 0;
        hr = ICertificate_get_SerialNumber( cert, &sz, &bytes );
        ok( hr == S_OK && sz > 0 && bytes != NULL, "case 2: SerialNumber hr %#lx, sz %u.\n", hr, sz );
        if (SUCCEEDED(hr) && bytes && h->expected_serial_hex &&
            parse_hex_bytes( h->expected_serial_hex, expected, &expected_len, sizeof(expected) ))
        {
            ok( sz == expected_len && !memcmp( bytes, expected, expected_len ),
                "case 2: SerialNumber mismatch (got %u bytes, expected %u).\n", sz, expected_len );
        }
        CoTaskMemFree( bytes );

        bytes = NULL; sz = 0;
        hr = ICertificate_GetHashValue( cert, &sz, &bytes );
        ok( hr == S_OK && sz == 20 && bytes != NULL, "case 2: GetHashValue hr %#lx, sz %u.\n", hr, sz );
        if (SUCCEEDED(hr) && bytes && h->expected_sha1_hex &&
            parse_hex_bytes( h->expected_sha1_hex, expected, &expected_len, sizeof(expected) ))
        {
            ok( sz == expected_len && !memcmp( bytes, expected, expected_len ),
                "case 2: SHA-1 hash mismatch.\n" );
        }
        CoTaskMemFree( bytes );

        alg = make_hstr( L"SHA256" );
        bytes = NULL; sz = 0;
        hr = ICertificate_GetHashValueWithAlgorithm( cert, alg, &sz, &bytes );
        WindowsDeleteString( alg );
        ok( hr == S_OK && sz == 32 && bytes != NULL,
            "case 2: GetHashValueWithAlgorithm(SHA256) hr %#lx, sz %u.\n", hr, sz );
        if (SUCCEEDED(hr) && bytes && h->expected_sha256_hex &&
            parse_hex_bytes( h->expected_sha256_hex, expected, &expected_len, sizeof(expected) ))
        {
            ok( sz == expected_len && !memcmp( bytes, expected, expected_len ),
                "case 2: SHA-256 hash mismatch.\n" );
        }
        CoTaskMemFree( bytes );

        GetSystemTimeAsFileTime( &now_ft );
        now_t = ((INT64)now_ft.dwHighDateTime << 32) | now_ft.dwLowDateTime;
        hr = ICertificate_get_ValidFrom( cert, &vf );
        ok( hr == S_OK && vf.UniversalTime < now_t, "case 2: ValidFrom hr %#lx.\n", hr );
        hr = ICertificate_get_ValidTo( cert, &vt );
        ok( hr == S_OK && vt.UniversalTime > now_t, "case 2: ValidTo hr %#lx.\n", hr );

        hr = ICertificate_GetCertificateBlob( cert, &blob );
        ok( hr == S_OK && blob != NULL, "case 2: GetCertificateBlob hr %#lx.\n", hr );
        if (blob)
        {
            UINT32 blen = 0;
            IBuffer_get_Length( blob, &blen );
            ok( blen > 0, "case 2: certificate blob is empty.\n" );
            IBuffer_Release( blob );
        }

        hs = NULL;
        hr = ICertificate_get_FriendlyName( cert, &hs );
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( hs, NULL ), L"" ),
            "case 2: initial FriendlyName hr %#lx, %s.\n", hr, debugstr_hstring( hs ) );
        WindowsDeleteString( hs );
        hs = make_hstr( L"probe-friendly" );
        hr = ICertificate_put_FriendlyName( cert, hs );
        WindowsDeleteString( hs );
        ok( hr == S_OK, "case 2: put_FriendlyName hr %#lx.\n", hr );
        hs = NULL;
        hr = ICertificate_get_FriendlyName( cert, &hs );
        ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( hs, NULL ), L"probe-friendly" ),
            "case 2: get_FriendlyName hr %#lx, %s.\n", hr, debugstr_hstring( hs ) );
        WindowsDeleteString( hs );

        hr = ICertificate_QueryInterface( cert, &IID_ICertificate2, (void **)&cert2 );
        ok( hr == S_OK && cert2 != NULL, "case 2: QI ICertificate2 hr %#lx.\n", hr );
        if (cert2)
        {
            hs = NULL;
            hr = ICertificate2_get_KeyAlgorithmName( cert2, &hs );
            ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( hs, NULL ), L"RSA" ),
                "case 2: KeyAlgorithmName hr %#lx, %s.\n", hr, debugstr_hstring( hs ) );
            WindowsDeleteString( hs );
            ICertificate2_Release( cert2 );
        }

        ICertificate_Release( cert );
    }

    hr = IHttpServerCustomValidationRequestedEventArgs_get_ServerCertificateErrors( args, &errs );
    ok( hr == S_OK && errs != NULL, "case 2: ServerCertificateErrors hr %#lx.\n", hr );
    if (errs)
    {
        IVectorView_ChainValidationResult_get_Size( errs, &count );
        for (i = 0; i < count; i++)
        {
            ChainValidationResult val = ChainValidationResult_Success;
            if (SUCCEEDED(IVectorView_ChainValidationResult_GetAt( errs, i, &val )))
            {
                if (val == ChainValidationResult_Untrusted) saw_untrusted = TRUE;
                if (val == ChainValidationResult_InvalidName) saw_invalid_name = TRUE;
            }
        }
        ok( saw_untrusted, "case 2: errors missing Untrusted (count %u).\n", count );
        ok( saw_invalid_name, "case 2: errors missing InvalidName (count %u).\n", count );
        IVectorView_ChainValidationResult_Release( errs );
    }

    hr = IHttpServerCustomValidationRequestedEventArgs_get_ServerCertificateErrorSeverity( args, &sev );
    ok( hr == S_OK, "case 2: ServerCertificateErrorSeverity hr %#lx.\n", hr );
    trace( "case 2: ServerCertificateErrorSeverity=%d\n", sev );

    hr = IHttpServerCustomValidationRequestedEventArgs_get_ServerIntermediateCertificates( args, &inters );
    ok( hr == S_OK && inters != NULL, "case 2: ServerIntermediateCertificates hr %#lx.\n", hr );
    if (inters)
    {
        count = 99;
        IVectorView_Certificate_get_Size( inters, &count );
        trace( "case 2: ServerIntermediateCertificates count=%u\n", count );
        IVectorView_Certificate_Release( inters );
    }
}

static HRESULT WINAPI tvh_QI(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i,
        REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs ))
    {
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs_AddRef( (*out = i) );
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI tvh_AddRef(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i )
{ return InterlockedIncrement( &CONTAINING_RECORD( i, struct tls_val_handler, iface )->ref ); }
static ULONG WINAPI tvh_Release(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i )
{
    struct tls_val_handler *h = CONTAINING_RECORD( i, struct tls_val_handler, iface );
    ULONG r = InterlockedDecrement( &h->ref );
    if (!r)
    {
        if (h->thread) CloseHandle( h->thread );
        if (h->held_deferral) IDeferral_Release( h->held_deferral );
        DeleteCriticalSection( &h->cs );
        free( h );
    }
    return r;
}
static HRESULT WINAPI tvh_Invoke(
        ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgs *i,
        IHttpBaseProtocolFilter *sender, IHttpServerCustomValidationRequestedEventArgs *args )
{
    struct tls_val_handler *h = CONTAINING_RECORD( i, struct tls_val_handler, iface );
    InterlockedIncrement( &h->calls );

    switch (h->mode)
    {
    case TLS_MODE_NOP:
        return S_OK;
    case TLS_MODE_INSPECT:
        inspect_tls_args( h, sender, args );
        return S_OK;
    case TLS_MODE_REJECT:
        return IHttpServerCustomValidationRequestedEventArgs_Reject( args );
    case TLS_MODE_FAIL_HR:
        return E_ACCESSDENIED;
    case TLS_MODE_DEFER_COMPLETE:
    case TLS_MODE_DEFER_REJECT:
    {
        struct tls_defer_arg *a = calloc( 1, sizeof(*a) );
        IDeferral *def = NULL;
        HRESULT hr = IHttpServerCustomValidationRequestedEventArgs_GetDeferral( args, &def );
        if (FAILED(hr) || !a)
        {
            if (def) IDeferral_Release( def );
            free( a );
            return FAILED(hr) ? hr : E_OUTOFMEMORY;
        }
        IHttpServerCustomValidationRequestedEventArgs_AddRef( (a->args = args) );
        a->deferral = def;
        a->delay_ms = (h->mode == TLS_MODE_DEFER_COMPLETE) ? 500 : 100;
        a->reject = (h->mode == TLS_MODE_DEFER_REJECT);
        h->thread = CreateThread( NULL, 0, tls_defer_thread, a, 0, NULL );
        return S_OK;
    }
    case TLS_MODE_DEFER_HANG:
    {
        IDeferral *def = NULL;
        HRESULT hr = IHttpServerCustomValidationRequestedEventArgs_GetDeferral( args, &def );
        if (SUCCEEDED(hr) && def)
        {
            EnterCriticalSection( &h->cs );
            if (h->held_deferral) IDeferral_Release( h->held_deferral );
            h->held_deferral = def;
            LeaveCriticalSection( &h->cs );
        }
        return hr;
    }
    }
    return S_OK;
}
static const ITypedEventHandler_HttpBaseProtocolFilter_HttpServerCustomValidationRequestedEventArgsVtbl tvh_vtbl =
{ tvh_QI, tvh_AddRef, tvh_Release, tvh_Invoke };

static struct tls_val_handler *make_tls_handler( enum tls_handler_mode mode )
{
    struct tls_val_handler *h = calloc( 1, sizeof(*h) );
    h->iface.lpVtbl = &tvh_vtbl;
    h->ref = 1;
    h->mode = mode;
    InitializeCriticalSection( &h->cs );
    return h;
}

static void make_tls_client( BOOL ignorable, IHttpBaseProtocolFilter **out_filter,
                             IHttpBaseProtocolFilter4 **out_filter4, IHttpClient **out_client )
{
    IInspectable *inst;
    IHttpFilter *hf = NULL;
    IHttpClientFactory *cfac = NULL;

    *out_filter = NULL;
    *out_filter4 = NULL;
    *out_client = NULL;

    inst = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
    ok( inst != NULL, "HttpBaseProtocolFilter activation failed.\n" );
    IInspectable_QueryInterface( inst, &IID_IHttpBaseProtocolFilter, (void **)out_filter );
    IInspectable_QueryInterface( inst, &IID_IHttpBaseProtocolFilter4, (void **)out_filter4 );
    IInspectable_QueryInterface( inst, &IID_IHttpFilter, (void **)&hf );
    IInspectable_Release( inst );

    if (ignorable)
    {
        IVector_ChainValidationResult *vec = NULL;
        IHttpBaseProtocolFilter_get_IgnorableServerCertificateErrors( *out_filter, &vec );
        IVector_ChainValidationResult_Append( vec, ChainValidationResult_Untrusted );
        IVector_ChainValidationResult_Append( vec, ChainValidationResult_InvalidName );
        IVector_ChainValidationResult_Release( vec );
    }

    get_factory( RuntimeClass_Windows_Web_Http_HttpClient, &IID_IHttpClientFactory, (void **)&cfac );
    IHttpClientFactory_Create( cfac, hf, out_client );
    IHttpClientFactory_Release( cfac );
    IHttpFilter_Release( hf );
}

static IHttpRequestMessage *make_get_req( const WCHAR *url )
{
    IHttpMethodStatics *mstat = NULL;
    IHttpMethod *get_m = NULL;
    IHttpRequestMessageFactory *rfac = NULL;
    IHttpRequestMessage *req = NULL;
    IUriRuntimeClass *uri = make_uri( url );

    get_factory( RuntimeClass_Windows_Web_Http_HttpMethod, &IID_IHttpMethodStatics, (void **)&mstat );
    IHttpMethodStatics_get_Get( mstat, &get_m );
    IHttpMethodStatics_Release( mstat );
    get_factory( RuntimeClass_Windows_Web_Http_HttpRequestMessage, &IID_IHttpRequestMessageFactory, (void **)&rfac );
    IHttpRequestMessageFactory_Create( rfac, get_m, uri, &req );
    IHttpRequestMessageFactory_Release( rfac );
    IHttpMethod_Release( get_m );
    IUriRuntimeClass_Release( uri );
    return req;
}

static void test_tls_validation(void)
{
    const char *port_env = getenv( "WINETEST_TLS_PORT" );
    const char *serial_env = getenv( "WINETEST_TLS_SERIAL" );
    const char *sha1_env = getenv( "WINETEST_TLS_SHA1" );
    const char *sha256_env = getenv( "WINETEST_TLS_SHA256" );
    int port;
    WCHAR url[128];
    IHttpBaseProtocolFilter *filter = NULL;
    IHttpBaseProtocolFilter4 *filter4 = NULL;
    IHttpClient *client = NULL;
    IHttpRequestMessage *req = NULL;
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *op = NULL;
    IHttpResponseMessage *resp = NULL;
    struct tls_val_handler *h = NULL, *h2 = NULL;
    EventRegistrationToken tok = {0}, tok2 = {0};
    AsyncStatus st;
    HttpStatusCode code;
    HRESULT hr;

    if (!port_env || (port = atoi( port_env )) <= 0)
    {
        skip( "WINETEST_TLS_PORT not set.\n" );
        return;
    }

    /* Case 1: no handler, succeeds. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case1", port );
    req = make_get_req( url );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && wait_op( op, 10000 ) == Completed, "case 1 failed.\n" );
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    code = 0;
    if (SUCCEEDED(hr) && resp) { IHttpResponseMessage_get_StatusCode( resp, &code ); IHttpResponseMessage_Release( resp ); }
    ok( hr == S_OK && code == HttpStatusCode_Ok, "case 1: hr %#lx, status %d.\n", hr, code );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 2: handler does nothing, inspects all event args and Certificate properties. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case2", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_INSPECT );
    h->expected_req = req;
    h->expected_serial_hex = serial_env;
    h->expected_sha1_hex = sha1_env;
    h->expected_sha256_hex = sha256_env;
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && wait_op( op, 10000 ) == Completed, "case 2 failed.\n" );
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    code = 0;
    if (SUCCEEDED(hr) && resp) { IHttpResponseMessage_get_StatusCode( resp, &code ); IHttpResponseMessage_Release( resp ); }
    ok( hr == S_OK && code == HttpStatusCode_Ok, "case 2: hr %#lx, status %d.\n", hr, code );
    ok( h->calls == 1, "case 2: expected 1 call, got %ld.\n", h->calls );
    ok( h->inspect_ok, "case 2: handler did not run inspect.\n" );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 3: Reject() fails and must not reach the server. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case3", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_REJECT );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    st = wait_op( op, 10000 );
    ok( hr == S_OK && st == Error, "case 3: expected Error, got status %d.\n", st );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    trace( "case 3: Reject hr=%#lx\n", hr );
    ok( FAILED(hr) && !resp, "case 3: expected failure, got hr %#lx.\n", hr );
    ok( h->calls == 1, "case 3: expected 1 call, got %ld.\n", h->calls );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 4: handler returning failure HRESULT fails and must not reach the server. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case4", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_FAIL_HR );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    st = wait_op( op, 10000 );
    ok( hr == S_OK && st == Error, "case 4: expected Error, got status %d.\n", st );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    trace( "case 4: fail handler hr=%#lx\n", hr );
    ok( FAILED(hr) && !resp, "case 4: expected failure, got hr %#lx.\n", hr );
    ok( h->calls == 1, "case 4: expected 1 call, got %ld.\n", h->calls );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 5: deferral completed after 500 ms succeeds after at least 400 ms. */
    {
        ULONGLONG t0;
        make_tls_client( TRUE, &filter, &filter4, &client );
        swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case5", port );
        req = make_get_req( url );
        h = make_tls_handler( TLS_MODE_DEFER_COMPLETE );
        IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
        t0 = GetTickCount64();
        hr = IHttpClient_SendRequestAsync( client, req, &op );
        st = wait_op( op, 10000 );
        ok( hr == S_OK && st == Completed, "case 5: expected Completed, got status %d.\n", st );
        ok( GetTickCount64() - t0 >= 400, "case 5: finished too early (%I64u ms).\n", GetTickCount64() - t0 );
        if (h->thread) WaitForSingleObject( h->thread, 5000 );
        resp = NULL;
        hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        if (resp) IHttpResponseMessage_Release( resp );
        ok( hr == S_OK, "case 5: hr %#lx.\n", hr );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        tvh_Release( &h->iface );
        IHttpRequestMessage_Release( req );
        IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );
    }

    /* Case 6: deferral with Reject() before Complete() fails, does not reach server. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case6", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_DEFER_REJECT );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    st = wait_op( op, 10000 );
    ok( hr == S_OK && st == Error, "case 6: expected Error, got status %d.\n", st );
    if (h->thread) WaitForSingleObject( h->thread, 5000 );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    trace( "case 6: deferred Reject hr=%#lx\n", hr );
    ok( FAILED(hr) && !resp, "case 6: expected failure, got hr %#lx.\n", hr );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 7: uncompleted deferral + Cancel() after 300 ms ends within 3 s, does not reach server. */
    {
        IAsyncInfo *info = NULL;
        ULONGLONG t0;
        make_tls_client( TRUE, &filter, &filter4, &client );
        swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case7", port );
        req = make_get_req( url );
        h = make_tls_handler( TLS_MODE_DEFER_HANG );
        IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
        hr = IHttpClient_SendRequestAsync( client, req, &op );
        ok( hr == S_OK, "case 7: SendRequestAsync hr %#lx.\n", hr );
        Sleep( 300 );
        t0 = GetTickCount64();
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_QueryInterface( op, &IID_IAsyncInfo, (void **)&info );
        IAsyncInfo_Cancel( info );
        IAsyncInfo_Release( info );
        st = wait_op( op, 3000 );
        ok( st == Canceled, "case 7: expected Canceled, got status %d.\n", st );
        ok( GetTickCount64() - t0 < 3000, "case 7: cancel took too long.\n" );
        resp = NULL;
        hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
        ok( hr == E_ILLEGAL_METHOD_CALL && !resp, "case 7: got hr %#lx.\n", hr );
        EnterCriticalSection( &h->cs );
        if (h->held_deferral)
        {
            IDeferral_Release( h->held_deferral );
            h->held_deferral = NULL;
        }
        LeaveCriticalSection( &h->cs );
        IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        tvh_Release( &h->iface );
        IHttpRequestMessage_Release( req );
        IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );
    }

    /* Case 8: handler added and removed is not called, request succeeds. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case8", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_REJECT );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    IHttpBaseProtocolFilter4_remove_ServerCustomValidationRequested( filter4, tok );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && wait_op( op, 10000 ) == Completed, "case 8 failed.\n" );
    ok( h->calls == 0, "case 8: removed handler was called %ld times.\n", h->calls );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    if (resp) IHttpResponseMessage_Release( resp );
    ok( hr == S_OK, "case 8: hr %#lx.\n", hr );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 9: two handlers, second rejects -> fails, both called. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case9", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_NOP );
    h2 = make_tls_handler( TLS_MODE_REJECT );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h2->iface, &tok2 );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    st = wait_op( op, 10000 );
    ok( hr == S_OK && st == Error, "case 9: expected Error, got status %d.\n", st );
    ok( h->calls == 1 && h2->calls == 1, "case 9: calls h1=%ld h2=%ld.\n", h->calls, h2->calls );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    ok( FAILED(hr) && !resp, "case 9: expected failure, got hr %#lx.\n", hr );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h2->iface );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 10: no ignorable errors, with handler -> fails (winhttp refuses cert). */
    make_tls_client( FALSE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/case10", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_NOP );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    st = wait_op( op, 10000 );
    ok( hr == S_OK && st == Error, "case 10: expected Error, got status %d.\n", st );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    trace( "case 10: no-ignorable hr=%#lx, handler calls=%ld\n", hr, h->calls );
    ok( FAILED(hr) && !resp, "case 10: expected failure, got hr %#lx.\n", hr );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );

    /* Case 11: redirect from 127.0.0.1:/redirect11 to localhost:/case11. */
    make_tls_client( TRUE, &filter, &filter4, &client );
    swprintf( url, ARRAY_SIZE(url), L"https://127.0.0.1:%d/redirect11", port );
    req = make_get_req( url );
    h = make_tls_handler( TLS_MODE_NOP );
    IHttpBaseProtocolFilter4_add_ServerCustomValidationRequested( filter4, &h->iface, &tok );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    st = wait_op( op, 10000 );
    ok( hr == S_OK && st == Completed, "case 11: expected Completed, got status %d.\n", st );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    code = 0;
    if (SUCCEEDED(hr) && resp) { IHttpResponseMessage_get_StatusCode( resp, &code ); IHttpResponseMessage_Release( resp ); }
    ok( hr == S_OK && code == HttpStatusCode_Ok, "case 11: hr %#lx, status %d.\n", hr, code );
    trace( "case 11: redirect handler calls=%ld\n", h->calls );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    tvh_Release( &h->iface );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client ); IHttpBaseProtocolFilter4_Release( filter4 ); IHttpBaseProtocolFilter_Release( filter );
}

struct use_proxy_srv
{
    SOCKET sock;
    int port;
    volatile LONG stop;
    LONG hits;
    CRITICAL_SECTION cs;
    char last_line[256];
    BOOL proxy_cookie; /* the last request had the cookie of the refused CONNECT */
};

static DWORD WINAPI use_proxy_srv_thread( LPVOID p )
{
    struct use_proxy_srv *srv = p;

    while (!InterlockedCompareExchange( &srv->stop, 0, 0 ))
    {
        fd_set fds;
        struct timeval tv = { 0, 50000 };
        SOCKET c;
        char buf[1024], *eol;
        int r, total = 0;

        FD_ZERO( &fds );
        FD_SET( srv->sock, &fds );
        if (select( 0, &fds, NULL, NULL, &tv ) <= 0) continue;
        c = accept( srv->sock, NULL, NULL );
        if (c == INVALID_SOCKET) continue;

        buf[0] = 0;
        while (total < (int)sizeof(buf) - 1)
        {
            r = recv( c, buf + total, sizeof(buf) - 1 - total, 0 );
            if (r <= 0) break;
            total += r;
            buf[total] = 0;
            if (strstr( buf, "\r\n\r\n" )) break;
        }
        srv->proxy_cookie = !!strstr( buf, "proxycookie=1" );
        eol = strpbrk( buf, "\r\n" );
        if (eol) *eol = 0;
        EnterCriticalSection( &srv->cs );
        lstrcpynA( srv->last_line, buf, sizeof(srv->last_line) );
        LeaveCriticalSection( &srv->cs );
        InterlockedIncrement( &srv->hits );
        if (!strncmp( buf, "CONNECT ", 8 ))
        {
            static const char refused[] = "HTTP/1.1 302 Found\r\nLocation: https://elsewhere.invalid/from-the-proxy\r\n"
                                          "Set-Cookie: proxycookie=1; Path=/\r\nContent-Length: 5\r\nConnection: close\r\n\r\nfound";
            send( c, refused, sizeof(refused) - 1, 0 );
        }
        else send( c, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok", 59, 0 );
        closesocket( c );
    }
    return 0;
}

static HANDLE use_proxy_srv_start( struct use_proxy_srv *srv )
{
    struct sockaddr_in sa;
    int len = sizeof(sa);

    memset( srv, 0, sizeof(*srv) );
    InitializeCriticalSection( &srv->cs );
    srv->sock = socket( AF_INET, SOCK_STREAM, 0 );
    memset( &sa, 0, sizeof(sa) );
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl( INADDR_LOOPBACK );
    bind( srv->sock, (struct sockaddr *)&sa, sizeof(sa) );
    getsockname( srv->sock, (struct sockaddr *)&sa, &len );
    srv->port = ntohs( sa.sin_port );
    listen( srv->sock, 8 );
    return CreateThread( NULL, 0, use_proxy_srv_thread, srv, 0, NULL );
}

static void use_proxy_srv_stop( struct use_proxy_srv *srv, HANDLE thread )
{
    InterlockedExchange( &srv->stop, 1 );
    WaitForSingleObject( thread, 3000 );
    CloseHandle( thread );
    closesocket( srv->sock );
    DeleteCriticalSection( &srv->cs );
}

static void test_use_proxy(void)
{
    static const WCHAR conn_key[] =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings\\Connections";
    static const WCHAR val_name[] = L"DefaultConnectionSettings";
    struct use_proxy_srv proxy, direct;
    HANDLE tp, td;
    HKEY key;
    BYTE *saved = NULL;
    DWORD saved_len = 0, saved_type = 0;
    BOOL had_saved = FALSE;
    char proxyA[64], expected[128], line[256];
    BYTE *buf;
    DWORD plen, size;
    IHttpBaseProtocolFilter *filter = NULL;
    IHttpClient *client = NULL;
    IHttpFilter *hf = NULL;
    IHttpClientFactory *cfac = NULL;
    IInspectable *inst;
    IHttpRequestMessage *req;
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress *op;
    IHttpResponseMessage *resp;
    HttpStatusCode code;
    WCHAR url[128];
    HRESULT hr;

    if (!GetProcAddress( GetModuleHandleA( "ntdll.dll" ), "wine_get_version" ) && !winetest_interactive)
    {
        skip( "Skipping UseProxy HKCU test on Windows without WINETEST_INTERACTIVE.\n" );
        return;
    }

    if (!RegOpenKeyExW( HKEY_CURRENT_USER, conn_key, 0, KEY_READ, &key ))
    {
        if (!RegQueryValueExW( key, val_name, NULL, &saved_type, NULL, &saved_len ) && saved_len)
        {
            saved = malloc( saved_len );
            if (saved && !RegQueryValueExW( key, val_name, NULL, &saved_type, saved, &saved_len ))
                had_saved = TRUE;
        }
        RegCloseKey( key );
    }

    tp = use_proxy_srv_start( &proxy );
    td = use_proxy_srv_start( &direct );

    plen = sprintf( proxyA, "127.0.0.1:%d", proxy.port );
    size = 12 + 4 + plen + 4 + 4 + 40;
    buf = calloc( 1, size );
    ((DWORD *)buf)[0] = 0x46;
    ((DWORD *)buf)[2] = 2; /* PROXY_TYPE_PROXY */
    *(DWORD *)(buf + 12) = plen;
    memcpy( buf + 16, proxyA, plen );
    if (!RegCreateKeyExW( HKEY_CURRENT_USER, conn_key, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL ))
    {
        RegSetValueExW( key, val_name, 0, REG_BINARY, buf, size );
        RegCloseKey( key );
    }
    free( buf );

    /* UseProxy = TRUE -> non-loopback request goes through proxy with absolute URL. */
    inst = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
    IInspectable_QueryInterface( inst, &IID_IHttpBaseProtocolFilter, (void **)&filter );
    IInspectable_QueryInterface( inst, &IID_IHttpFilter, (void **)&hf );
    IInspectable_Release( inst );
    hr = IHttpBaseProtocolFilter_put_UseProxy( filter, TRUE );
    ok( hr == S_OK, "put_UseProxy(TRUE) hr %#lx.\n", hr );
    get_factory( RuntimeClass_Windows_Web_Http_HttpClient, &IID_IHttpClientFactory, (void **)&cfac );
    IHttpClientFactory_Create( cfac, hf, &client );
    IHttpClientFactory_Release( cfac );
    IHttpFilter_Release( hf );
    swprintf( url, ARRAY_SIZE(url), L"http://useproxy.invalid:%d/useproxy-on", direct.port );
    req = make_get_req( url );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && wait_op( op, 10000 ) == Completed, "UseProxy=TRUE request failed.\n" );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    code = 0;
    if (SUCCEEDED(hr) && resp) { IHttpResponseMessage_get_StatusCode( resp, &code ); IHttpResponseMessage_Release( resp ); }
    ok( hr == S_OK && code == HttpStatusCode_Ok, "UseProxy=TRUE: hr %#lx, status %d.\n", hr, code );
    EnterCriticalSection( &proxy.cs );
    lstrcpynA( line, proxy.last_line, sizeof(line) );
    LeaveCriticalSection( &proxy.cs );
    sprintf( expected, "GET http://useproxy.invalid:%d/useproxy-on ", direct.port );
    ok( proxy.hits == 1 && direct.hits == 0, "UseProxy=TRUE: proxy=%ld direct=%ld.\n", proxy.hits, direct.hits );
    ok( !!strstr( line, expected ), "UseProxy=TRUE: expected %s, got %s.\n", expected, line );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    IHttpRequestMessage_Release( req );

    /* The proxy refuses the tunnel for a secure request with a redirect and a cookie: neither counts for the origin. */
    proxy.hits = 0;
    req = make_get_req( L"https://refused.invalid/" );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && wait_op( op, 10000 ) == Error, "refused CONNECT: the request should fail.\n" );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    ok( FAILED(hr) && !resp, "refused CONNECT: hr %#lx, response %p.\n", hr, resp );
    if (resp) IHttpResponseMessage_Release( resp );
    EnterCriticalSection( &proxy.cs );
    lstrcpynA( line, proxy.last_line, sizeof(line) );
    LeaveCriticalSection( &proxy.cs );
    ok( proxy.hits == 1 && !!strstr( line, "CONNECT refused.invalid:443 " ), "the proxy's redirect was followed: %ld hits, %s.\n",
        proxy.hits, line );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    IHttpRequestMessage_Release( req );

    req = make_get_req( L"http://refused.invalid/" );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && wait_op( op, 10000 ) == Completed, "request after a refused CONNECT failed.\n" );
    ok( proxy.hits == 2 && !proxy.proxy_cookie, "the proxy's cookie was stored: %ld hits.\n", proxy.hits );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    IHttpRequestMessage_Release( req );

    /* C2: HTTPS POST with body through proxy refusing CONNECT must not crash or send body in clear. */
    {
        IHttpStringContentFactory *sfac = NULL;
        IHttpContent *pbody = NULL;
        HSTRING hs = make_hstr( L"secret-https-post" );
        proxy.hits = 0;
        get_factory( RuntimeClass_Windows_Web_Http_HttpStringContent, &IID_IHttpStringContentFactory, (void **)&sfac );
        IHttpStringContentFactory_CreateFromString( sfac, hs, &pbody );
        IHttpStringContentFactory_Release( sfac );
        WindowsDeleteString( hs );
        req = make_get_req( L"https://refused-post.invalid/" );
        {
            IHttpMethodStatics *mstat = NULL;
            IHttpMethod *post_m = NULL;
            get_factory( RuntimeClass_Windows_Web_Http_HttpMethod, &IID_IHttpMethodStatics, (void **)&mstat );
            IHttpMethodStatics_get_Post( mstat, &post_m );
            IHttpMethodStatics_Release( mstat );
            IHttpRequestMessage_put_Method( req, post_m );
            IHttpMethod_Release( post_m );
        }
        IHttpRequestMessage_put_Content( req, pbody );
        IHttpContent_Release( pbody );
        op = NULL;
        hr = IHttpClient_SendRequestAsync( client, req, &op );
        ok( hr == S_OK && op && wait_op( op, 10000 ) == Error, "refused CONNECT POST should fail.\n" );
        resp = NULL;
        hr = op ? IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp ) : E_FAIL;
        trace( "MEASURE web.http refused CONNECT POST: hr=%#lx resp=%p hits=%ld\n", hr, resp, proxy.hits );
        ok( FAILED(hr) && !resp, "refused CONNECT POST: hr %#lx, response %p.\n", hr, resp );
        if (resp) IHttpResponseMessage_Release( resp );
        if (op) IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
        IHttpRequestMessage_Release( req );
    }

    IHttpClient_Release( client );
    IHttpBaseProtocolFilter_Release( filter );

    /* UseProxy = FALSE -> request goes direct, bypassing proxy. */
    proxy.hits = 0;
    direct.hits = 0;
    inst = activate_class( RuntimeClass_Windows_Web_Http_Filters_HttpBaseProtocolFilter );
    IInspectable_QueryInterface( inst, &IID_IHttpBaseProtocolFilter, (void **)&filter );
    IInspectable_QueryInterface( inst, &IID_IHttpFilter, (void **)&hf );
    IInspectable_Release( inst );
    hr = IHttpBaseProtocolFilter_put_UseProxy( filter, FALSE );
    ok( hr == S_OK, "put_UseProxy(FALSE) hr %#lx.\n", hr );
    get_factory( RuntimeClass_Windows_Web_Http_HttpClient, &IID_IHttpClientFactory, (void **)&cfac );
    IHttpClientFactory_Create( cfac, hf, &client );
    IHttpClientFactory_Release( cfac );
    IHttpFilter_Release( hf );
    swprintf( url, ARRAY_SIZE(url), L"http://127.0.0.1:%d/useproxy-off", direct.port );
    req = make_get_req( url );
    hr = IHttpClient_SendRequestAsync( client, req, &op );
    ok( hr == S_OK && wait_op( op, 10000 ) == Completed, "UseProxy=FALSE request failed.\n" );
    resp = NULL;
    hr = IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_GetResults( op, &resp );
    code = 0;
    if (SUCCEEDED(hr) && resp) { IHttpResponseMessage_get_StatusCode( resp, &code ); IHttpResponseMessage_Release( resp ); }
    ok( hr == S_OK && code == HttpStatusCode_Ok, "UseProxy=FALSE: hr %#lx, status %d.\n", hr, code );
    EnterCriticalSection( &direct.cs );
    lstrcpynA( line, direct.last_line, sizeof(line) );
    LeaveCriticalSection( &direct.cs );
    ok( direct.hits == 1 && proxy.hits == 0, "UseProxy=FALSE: proxy=%ld direct=%ld.\n", proxy.hits, direct.hits );
    ok( !!strstr( line, "GET /useproxy-off " ), "UseProxy=FALSE: got %s.\n", line );
    IAsyncOperationWithProgress_HttpResponseMessage_HttpProgress_Release( op );
    IHttpRequestMessage_Release( req );
    IHttpClient_Release( client );
    IHttpBaseProtocolFilter_Release( filter );

    use_proxy_srv_stop( &proxy, tp );
    use_proxy_srv_stop( &direct, td );

    if (had_saved)
    {
        if (!RegCreateKeyExW( HKEY_CURRENT_USER, conn_key, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL ))
        {
            RegSetValueExW( key, val_name, 0, saved_type, saved, saved_len );
            RegCloseKey( key );
        }
    }
    else if (!RegOpenKeyExW( HKEY_CURRENT_USER, conn_key, 0, KEY_WRITE, &key ))
    {
        RegDeleteValueW( key, val_name );
        RegCloseKey( key );
    }
    free( saved );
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
    test_weak_references();
    test_contents_and_messages();
    test_store_default_headers_referer();
    test_ignorable_cert_errors_and_validation_event();
    test_tls_validation();
    test_use_proxy();
    test_client_network();

    RoUninitialize();
    WSACleanup();
}
