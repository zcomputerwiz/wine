/*
 * WinRT Windows.Web.Http cookies and certificate error vector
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

/* ---- HttpCookie ---- */

struct http_cookie
{
    IHttpCookie IHttpCookie_iface;
    IStringable IStringable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    WCHAR *name;
    WCHAR *domain;
    WCHAR *path;
    WCHAR *value;
    BOOL has_expires;
    DateTime expires;
    BOOL http_only;
    BOOL secure;
};

static inline struct http_cookie *impl_from_IHttpCookie( IHttpCookie *iface )
{
    return CONTAINING_RECORD( iface, struct http_cookie, IHttpCookie_iface );
}

static HRESULT WINAPI cookie_QueryInterface( IHttpCookie *iface, REFIID iid, void **out )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpCookie ))
        *out = &impl->IHttpCookie_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &impl->IStringable_iface;
    else
        return E_NOINTERFACE;

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI cookie_AddRef( IHttpCookie *iface )
{
    return InterlockedIncrement( &impl_from_IHttpCookie( iface )->ref );
}

static ULONG WINAPI cookie_Release( IHttpCookie *iface )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl->name );
        free( impl->domain );
        free( impl->path );
        free( impl->value );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI cookie_GetIids( IHttpCookie *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IHttpCookie;
    list[1] = IID_IStringable;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI cookie_GetRuntimeClassName( IHttpCookie *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpCookie, name );
}

static HRESULT WINAPI cookie_GetTrustLevel( IHttpCookie *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cookie_get_Name( IHttpCookie *iface, HSTRING *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    if (!value) return E_POINTER;
    return WindowsCreateString( impl->name, wcslen( impl->name ), value );
}

static HRESULT WINAPI cookie_get_Domain( IHttpCookie *iface, HSTRING *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    if (!value) return E_POINTER;
    return WindowsCreateString( impl->domain, wcslen( impl->domain ), value );
}

static HRESULT WINAPI cookie_get_Path( IHttpCookie *iface, HSTRING *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    if (!value) return E_POINTER;
    return WindowsCreateString( impl->path, wcslen( impl->path ), value );
}

static HRESULT WINAPI cookie_get_Expires( IHttpCookie *iface, IReference_DateTime **value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    HRESULT hr = S_OK;

    if (!value) return E_POINTER;
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if (impl->has_expires) hr = box_datetime( impl->expires, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI cookie_put_Expires( IHttpCookie *iface, IReference_DateTime *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    DateTime dt = {0};

    if (value)
    {
        HRESULT hr = IReference_DateTime_get_Value( value, &dt );
        if (FAILED(hr)) return hr;
    }
    EnterCriticalSection( &impl->cs );
    impl->has_expires = value != NULL;
    impl->expires = dt;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI cookie_get_HttpOnly( IHttpCookie *iface, boolean *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = !!impl->http_only;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI cookie_put_HttpOnly( IHttpCookie *iface, boolean value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    EnterCriticalSection( &impl->cs );
    impl->http_only = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI cookie_get_Secure( IHttpCookie *iface, boolean *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = !!impl->secure;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI cookie_put_Secure( IHttpCookie *iface, boolean value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    EnterCriticalSection( &impl->cs );
    impl->secure = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI cookie_get_Value( IHttpCookie *iface, HSTRING *value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    HRESULT hr;

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = WindowsCreateString( impl->value, wcslen( impl->value ), value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI cookie_put_Value( IHttpCookie *iface, HSTRING value )
{
    struct http_cookie *impl = impl_from_IHttpCookie( iface );
    WCHAR *copy;
    HRESULT hr;

    if (FAILED(hr = wcsdup_hstring( value, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    free( impl->value );
    impl->value = copy;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const IHttpCookieVtbl cookie_vtbl =
{
    cookie_QueryInterface,
    cookie_AddRef,
    cookie_Release,
    cookie_GetIids,
    cookie_GetRuntimeClassName,
    cookie_GetTrustLevel,
    cookie_get_Name,
    cookie_get_Domain,
    cookie_get_Path,
    cookie_get_Expires,
    cookie_put_Expires,
    cookie_get_HttpOnly,
    cookie_put_HttpOnly,
    cookie_get_Secure,
    cookie_put_Secure,
    cookie_get_Value,
    cookie_put_Value,
};

DEFINE_IINSPECTABLE( cookie_str, IStringable, struct http_cookie, IHttpCookie_iface )

static HRESULT WINAPI cookie_str_ToString( IStringable *iface, HSTRING *value )
{
    struct http_cookie *impl = impl_from_IStringable( iface );
    SIZE_T nlen, vlen;
    WCHAR *buf;
    HRESULT hr;

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    nlen = wcslen( impl->name );
    vlen = wcslen( impl->value );
    buf = malloc( (nlen + 1 + vlen + 1) * sizeof(WCHAR) );
    if (!buf)
    {
        LeaveCriticalSection( &impl->cs );
        return E_OUTOFMEMORY;
    }
    memcpy( buf, impl->name, nlen * sizeof(WCHAR) );
    buf[nlen] = '=';
    memcpy( buf + nlen + 1, impl->value, vlen * sizeof(WCHAR) );
    buf[nlen + 1 + vlen] = 0;
    LeaveCriticalSection( &impl->cs );

    hr = WindowsCreateString( buf, nlen + 1 + vlen, value );
    free( buf );
    return hr;
}

static const IStringableVtbl cookie_str_vtbl =
{
    cookie_str_QueryInterface,
    cookie_str_AddRef,
    cookie_str_Release,
    cookie_str_GetIids,
    cookie_str_GetRuntimeClassName,
    cookie_str_GetTrustLevel,
    cookie_str_ToString,
};

static HRESULT cookie_create_w( const WCHAR *name, const WCHAR *domain, const WCHAR *path,
                                const WCHAR *value, IHttpCookie **out )
{
    struct http_cookie *impl;

    *out = NULL;
    if (!name || !is_http_token( name, wcslen( name ) )) return E_INVALIDARG;
    if (!domain || !*domain) return E_INVALIDARG;
    if (!path || !*path) path = L"/";

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpCookie_iface.lpVtbl = &cookie_vtbl;
    impl->IStringable_iface.lpVtbl = &cookie_str_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->name = wcsdup_len( name, wcslen( name ) );
    impl->domain = wcsdup_len( domain, wcslen( domain ) );
    impl->path = wcsdup_len( path, wcslen( path ) );
    impl->value = wcsdup_len( value ? value : L"", value ? wcslen( value ) : 0 );
    if (!impl->name || !impl->domain || !impl->path || !impl->value)
    {
        IHttpCookie_Release( &impl->IHttpCookie_iface );
        return E_OUTOFMEMORY;
    }
    *out = &impl->IHttpCookie_iface;
    return S_OK;
}

HRESULT cookie_create( HSTRING name, HSTRING domain, HSTRING path, IHttpCookie **out )
{
    WCHAR *n, *d, *p;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( name, &n ))) return hr;
    if (FAILED(hr = wcsdup_hstring( domain, &d ))) { free( n ); return hr; }
    if (FAILED(hr = wcsdup_hstring( path, &p ))) { free( n ); free( d ); return hr; }
    hr = cookie_create_w( n, d, p, L"", out );
    free( n );
    free( d );
    free( p );
    return hr;
}

static HRESULT WINAPI cookie_factory_Create( IHttpCookieFactory *iface, HSTRING name, HSTRING domain,
                                             HSTRING path, IHttpCookie **value )
{
    if (!value) return E_POINTER;
    return cookie_create( name, domain, path, value );
}

DEFINE_STATICS_IINSPECTABLE( cookie_factory, IHttpCookieFactory )

static const IHttpCookieFactoryVtbl cookie_factory_vtbl =
{
    cookie_factory_QueryInterface,
    cookie_factory_AddRef,
    cookie_factory_Release,
    cookie_factory_GetIids,
    cookie_factory_GetRuntimeClassName,
    cookie_factory_GetTrustLevel,
    cookie_factory_Create,
};

static struct static_factory cookie_static_factory =
{
    { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_HttpCookie, NULL, 1,
    { { &IID_IHttpCookieFactory, { &cookie_factory_vtbl, &cookie_static_factory } } },
};

IActivationFactory *http_cookie_factory = &cookie_static_factory.IActivationFactory_iface;

/* ---- HttpCookieCollection ---- */

struct cookie_collection
{
    IVectorView_HttpCookie IVectorView_HttpCookie_iface;
    IIterable_HttpCookie IIterable_HttpCookie_iface;
    LONG ref;
    IHttpCookie **items;
    UINT32 count;
};

struct cookie_iterator
{
    IIterator_HttpCookie IIterator_HttpCookie_iface;
    LONG ref;
    struct cookie_collection *col;
    UINT32 index;
};

static inline struct cookie_collection *impl_from_IVectorView_HttpCookie( IVectorView_HttpCookie *iface )
{
    return CONTAINING_RECORD( iface, struct cookie_collection, IVectorView_HttpCookie_iface );
}

static inline struct cookie_iterator *impl_from_IIterator_HttpCookie( IIterator_HttpCookie *iface )
{
    return CONTAINING_RECORD( iface, struct cookie_iterator, IIterator_HttpCookie_iface );
}

static HRESULT WINAPI ccol_QueryInterface( IVectorView_HttpCookie *iface, REFIID iid, void **out )
{
    struct cookie_collection *impl = impl_from_IVectorView_HttpCookie( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_HttpCookie ))
        *out = &impl->IVectorView_HttpCookie_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_HttpCookie ))
        *out = &impl->IIterable_HttpCookie_iface;
    else
        return E_NOINTERFACE;

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI ccol_AddRef( IVectorView_HttpCookie *iface )
{
    return InterlockedIncrement( &impl_from_IVectorView_HttpCookie( iface )->ref );
}

static ULONG WINAPI ccol_Release( IVectorView_HttpCookie *iface )
{
    struct cookie_collection *impl = impl_from_IVectorView_HttpCookie( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        UINT32 i;
        for (i = 0; i < impl->count; i++) IHttpCookie_Release( impl->items[i] );
        free( impl->items );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI ccol_GetIids( IVectorView_HttpCookie *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IVectorView_HttpCookie;
    list[1] = IID_IIterable_HttpCookie;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI ccol_GetRuntimeClassName( IVectorView_HttpCookie *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpCookieCollection, name );
}

static HRESULT WINAPI ccol_GetTrustLevel( IVectorView_HttpCookie *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI ccol_GetAt( IVectorView_HttpCookie *iface, UINT32 index, IHttpCookie **item )
{
    struct cookie_collection *impl = impl_from_IVectorView_HttpCookie( iface );
    if (!item) return E_POINTER;
    if (index >= impl->count) { *item = NULL; return E_BOUNDS; }
    IHttpCookie_AddRef( (*item = impl->items[index]) );
    return S_OK;
}

static HRESULT WINAPI ccol_get_Size( IVectorView_HttpCookie *iface, UINT32 *size )
{
    if (!size) return E_POINTER;
    *size = impl_from_IVectorView_HttpCookie( iface )->count;
    return S_OK;
}

static HRESULT WINAPI ccol_IndexOf( IVectorView_HttpCookie *iface, IHttpCookie *value, UINT32 *index, boolean *found )
{
    struct cookie_collection *impl = impl_from_IVectorView_HttpCookie( iface );
    UINT32 i;

    if (!index || !found) return E_POINTER;
    *index = 0;
    *found = FALSE;
    for (i = 0; i < impl->count; i++)
    {
        if (impl->items[i] == value) { *index = i; *found = TRUE; break; }
    }
    return S_OK;
}

static HRESULT WINAPI ccol_GetMany( IVectorView_HttpCookie *iface, UINT32 start, UINT32 cap, IHttpCookie **items, UINT32 *actual )
{
    struct cookie_collection *impl = impl_from_IVectorView_HttpCookie( iface );
    UINT32 i = 0;

    if (!actual) return E_POINTER;
    *actual = 0;
    if (cap && !items) return E_POINTER;
    if (start > impl->count) return E_BOUNDS;
    while (i < cap && start + i < impl->count)
    {
        IHttpCookie_AddRef( (items[i] = impl->items[start + i]) );
        i++;
    }
    *actual = i;
    return S_OK;
}

static const IVectorView_HttpCookieVtbl ccol_vtbl =
{
    ccol_QueryInterface,
    ccol_AddRef,
    ccol_Release,
    ccol_GetIids,
    ccol_GetRuntimeClassName,
    ccol_GetTrustLevel,
    ccol_GetAt,
    ccol_get_Size,
    ccol_IndexOf,
    ccol_GetMany,
};

static HRESULT WINAPI citer_QueryInterface( IIterator_HttpCookie *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_HttpCookie ))
    {
        IIterator_HttpCookie_AddRef( (*out = iface) );
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI citer_AddRef( IIterator_HttpCookie *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_HttpCookie( iface )->ref );
}

static ULONG WINAPI citer_Release( IIterator_HttpCookie *iface )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        IVectorView_HttpCookie_Release( &impl->col->IVectorView_HttpCookie_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI citer_GetIids( IIterator_HttpCookie *iface, ULONG *count, IID **iids )
{
    IID *list;
    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IIterator_HttpCookie;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI citer_GetRuntimeClassName( IIterator_HttpCookie *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return create_hstring_literal( L"Windows.Foundation.Collections.IIterator`1<Windows.Web.Http.HttpCookie>", name );
}

static HRESULT WINAPI citer_GetTrustLevel( IIterator_HttpCookie *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI citer_get_Current( IIterator_HttpCookie *iface, IHttpCookie **current )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    return ccol_GetAt( &impl->col->IVectorView_HttpCookie_iface, impl->index, current );
}

static HRESULT WINAPI citer_get_HasCurrent( IIterator_HttpCookie *iface, boolean *has_current )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    if (!has_current) return E_POINTER;
    *has_current = impl->index < impl->col->count;
    return S_OK;
}

static HRESULT WINAPI citer_MoveNext( IIterator_HttpCookie *iface, boolean *has_current )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    if (!has_current) return E_POINTER;
    if (impl->index < impl->col->count) impl->index++;
    *has_current = impl->index < impl->col->count;
    return S_OK;
}

static HRESULT WINAPI citer_GetMany( IIterator_HttpCookie *iface, UINT32 cap, IHttpCookie **items, UINT32 *actual )
{
    struct cookie_iterator *impl = impl_from_IIterator_HttpCookie( iface );
    HRESULT hr = ccol_GetMany( &impl->col->IVectorView_HttpCookie_iface, impl->index, cap, items, actual );
    if (SUCCEEDED(hr)) impl->index += *actual;
    return hr;
}

static const IIterator_HttpCookieVtbl citer_vtbl =
{
    citer_QueryInterface,
    citer_AddRef,
    citer_Release,
    citer_GetIids,
    citer_GetRuntimeClassName,
    citer_GetTrustLevel,
    citer_get_Current,
    citer_get_HasCurrent,
    citer_MoveNext,
    citer_GetMany,
};

DEFINE_IINSPECTABLE( ccol_iter, IIterable_HttpCookie, struct cookie_collection, IVectorView_HttpCookie_iface )

static HRESULT WINAPI ccol_iter_First( IIterable_HttpCookie *iface, IIterator_HttpCookie **first )
{
    struct cookie_collection *impl = impl_from_IIterable_HttpCookie( iface );
    struct cookie_iterator *it;

    if (!first) return E_POINTER;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_HttpCookie_iface.lpVtbl = &citer_vtbl;
    it->ref = 1;
    it->col = impl;
    IVectorView_HttpCookie_AddRef( &impl->IVectorView_HttpCookie_iface );
    *first = &it->IIterator_HttpCookie_iface;
    return S_OK;
}

static const IIterable_HttpCookieVtbl ccol_iter_vtbl =
{
    ccol_iter_QueryInterface,
    ccol_iter_AddRef,
    ccol_iter_Release,
    ccol_iter_GetIids,
    ccol_iter_GetRuntimeClassName,
    ccol_iter_GetTrustLevel,
    ccol_iter_First,
};

static HRESULT cookie_collection_create( IHttpCookie **items, UINT32 count, IVectorView_HttpCookie **out )
{
    struct cookie_collection *impl;
    UINT32 i;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVectorView_HttpCookie_iface.lpVtbl = &ccol_vtbl;
    impl->IIterable_HttpCookie_iface.lpVtbl = &ccol_iter_vtbl;
    impl->ref = 1;
    if (count)
    {
        if (!(impl->items = malloc( count * sizeof(*items) )))
        {
            free( impl );
            return E_OUTOFMEMORY;
        }
        for (i = 0; i < count; i++) IHttpCookie_AddRef( (impl->items[i] = items[i]) );
        impl->count = count;
    }
    *out = &impl->IVectorView_HttpCookie_iface;
    return S_OK;
}

/* ---- Process-shared cookie store ---- */

struct stored_cookie
{
    struct list entry;
    WCHAR *name;
    WCHAR *value;
    WCHAR *domain;
    WCHAR *path;
    BOOL host_only;
    BOOL secure;
    BOOL http_only;
    BOOL has_expires;
    DateTime expires;
};

#define MAX_COOKIE_BYTES       4096
#define MAX_COOKIES_PER_DOMAIN 50
#define MAX_COOKIES_TOTAL      3000

static INIT_ONCE cookie_store_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION cookie_store_cs;
static struct list cookie_store_list = LIST_INIT( cookie_store_list );
static UINT32 cookie_store_count;

static BOOL WINAPI init_cookie_store( INIT_ONCE *once, void *param, void **ctx )
{
    InitializeCriticalSectionEx( &cookie_store_cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    return TRUE;
}

static void lock_cookies(void)
{
    InitOnceExecuteOnce( &cookie_store_once, init_cookie_store, NULL, NULL );
    EnterCriticalSection( &cookie_store_cs );
}

static void unlock_cookies(void)
{
    LeaveCriticalSection( &cookie_store_cs );
}

static void free_stored_cookie( struct stored_cookie *c )
{
    free( c->name );
    free( c->value );
    free( c->domain );
    free( c->path );
    free( c );
}

static DateTime now_datetime(void)
{
    FILETIME ft;
    DateTime dt;
    GetSystemTimeAsFileTime( &ft );
    dt.UniversalTime = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return dt;
}

static BOOL is_ip_literal( const WCHAR *host )
{
    const WCHAR *p = host;
    int parts = 0;

    if (!host || !*host) return FALSE;
    if (host[0] == '[' || wcschr( host, ':' )) return TRUE;

    /* Pure-C IPv4 dotted-quad check (avoids pulling in ws2_32). */
    while (*p)
    {
        unsigned int val = 0;
        int digits = 0;
        if (parts >= 4) return FALSE;
        while (*p >= '0' && *p <= '9')
        {
            val = val * 10 + (unsigned int)(*p - '0');
            if (val > 255) return FALSE;
            digits++;
            p++;
        }
        if (!digits) return FALSE;
        parts++;
        if (*p == '.')
        {
            p++;
            if (!*p) return FALSE;
        }
        else if (*p)
            return FALSE;
    }
    return parts == 4;
}

static BOOL domain_matches( const WCHAR *cookie_domain, BOOL host_only, const WCHAR *host )
{
    const WCHAR *d = cookie_domain, *dot;
    SIZE_T dlen, hlen;

    if (!d || !host) return FALSE;
    if (*d == '.') d++;
    if (!*d) return FALSE;
    if (!wcsicmp( d, host )) return TRUE;
    if (host_only) return FALSE;
    if (is_ip_literal( host )) return FALSE;
    /* Refuse a Domain without a dot between two non-empty labels (e.g. "com",
     * "com."). TODO: public suffix list check can be added later. */
    dlen = wcslen( d );
    dot = wcschr( d, '.' );
    if (!dot || dot == d || !dot[1] || d[dlen - 1] == '.') return FALSE;
    hlen = wcslen( host );
    if (hlen > dlen && host[hlen - dlen - 1] == '.' && !wcsicmp( host + hlen - dlen, d ))
        return TRUE;
    return FALSE;
}

static BOOL path_matches( const WCHAR *cookie_path, const WCHAR *req_path )
{
    SIZE_T plen;

    if (!cookie_path || !*cookie_path) return TRUE;
    if (!req_path || !*req_path) req_path = L"/";
    plen = wcslen( cookie_path );
    if (wcsncmp( req_path, cookie_path, plen ) != 0) return FALSE;
    if (cookie_path[plen - 1] == '/' || req_path[plen] == 0 || req_path[plen] == '/') return TRUE;
    return FALSE;
}

static void default_path( const WCHAR *req_path, WCHAR **out )
{
    const WCHAR *slash;

    if (!req_path || req_path[0] != '/')
    {
        *out = wcsdup_len( L"/", 1 );
        return;
    }
    slash = wcsrchr( req_path, '/' );
    if (!slash || slash == req_path)
        *out = wcsdup_len( L"/", 1 );
    else
        *out = wcsdup_len( req_path, (SIZE_T)(slash - req_path) );
}

static SIZE_T utf8_byte_len( const WCHAR *s )
{
    int len;
    if (!s || !*s) return 0;
    len = WideCharToMultiByte( CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL );
    return len > 1 ? (SIZE_T)(len - 1) : 0;
}

static BOOL store_cookie_internal( const WCHAR *name, const WCHAR *value, const WCHAR *domain,
                                   const WCHAR *path, BOOL host_only, BOOL secure, BOOL http_only,
                                   BOOL has_expires, DateTime expires )
{
    struct stored_cookie *c, *next, *oldest_domain = NULL;
    DateTime now = now_datetime();
    BOOL expired = has_expires && expires.UniversalTime <= now.UniversalTime;
    UINT32 domain_count = 0;
    BOOL stored = FALSE;

    if (utf8_byte_len( name ) + utf8_byte_len( value ) > MAX_COOKIE_BYTES)
        return FALSE;

    lock_cookies();
    LIST_FOR_EACH_ENTRY_SAFE( c, next, &cookie_store_list, struct stored_cookie, entry )
    {
        if (c->has_expires && c->expires.UniversalTime <= now.UniversalTime)
        {
            list_remove( &c->entry );
            free_stored_cookie( c );
            cookie_store_count--;
            continue;
        }
        if (!wcscmp( c->name, name ) && !wcsicmp( c->domain, domain ) && !wcscmp( c->path, path ))
        {
            list_remove( &c->entry );
            free_stored_cookie( c );
            cookie_store_count--;
            continue;
        }
        if (!wcsicmp( c->domain, domain ))
        {
            if (!oldest_domain) oldest_domain = c;
            domain_count++;
        }
    }
    if (!expired)
    {
        if (domain_count >= MAX_COOKIES_PER_DOMAIN && oldest_domain)
        {
            list_remove( &oldest_domain->entry );
            free_stored_cookie( oldest_domain );
            cookie_store_count--;
        }
        if (cookie_store_count >= MAX_COOKIES_TOTAL && !list_empty( &cookie_store_list ))
        {
            struct stored_cookie *oldest = LIST_ENTRY( list_head( &cookie_store_list ), struct stored_cookie, entry );
            list_remove( &oldest->entry );
            free_stored_cookie( oldest );
            cookie_store_count--;
        }
        if ((c = calloc( 1, sizeof(*c) )))
        {
            c->name = wcsdup_len( name, wcslen( name ) );
            c->value = wcsdup_len( value ? value : L"", value ? wcslen( value ) : 0 );
            c->domain = wcsdup_len( domain, wcslen( domain ) );
            c->path = wcsdup_len( path && *path ? path : L"/", path && *path ? wcslen( path ) : 1 );
            c->host_only = host_only;
            c->secure = secure;
            c->http_only = http_only;
            c->has_expires = has_expires;
            c->expires = expires;
            if (c->name && c->value && c->domain && c->path)
            {
                list_add_tail( &cookie_store_list, &c->entry );
                cookie_store_count++;
                stored = TRUE;
            }
            else
                free_stored_cookie( c );
        }
    }
    unlock_cookies();
    return stored;
}

HRESULT cookie_store_get_header( const WCHAR *scheme, const WCHAR *host, const WCHAR *path, WCHAR **out_header )
{
    struct stored_cookie *c, *next;
    BOOL is_https = scheme && !wcsicmp( scheme, L"https" );
    DateTime now = now_datetime();
    SIZE_T total = 0, pos = 0;
    WCHAR *buf = NULL;

    *out_header = NULL;
    if (!host || !*host) return S_OK;

    lock_cookies();
    LIST_FOR_EACH_ENTRY_SAFE( c, next, &cookie_store_list, struct stored_cookie, entry )
    {
        if (c->has_expires && c->expires.UniversalTime <= now.UniversalTime)
        {
            list_remove( &c->entry );
            free_stored_cookie( c );
            cookie_store_count--;
            continue;
        }
        if (c->secure && !is_https) continue;
        if (!domain_matches( c->domain, c->host_only, host )) continue;
        if (!path_matches( c->path, path )) continue;
        total += wcslen( c->name ) + 1 + wcslen( c->value ) + (total ? 2 : 0);
    }
    if (total && (buf = malloc( (total + 1) * sizeof(WCHAR) )))
    {
        LIST_FOR_EACH_ENTRY( c, &cookie_store_list, struct stored_cookie, entry )
        {
            SIZE_T nlen, vlen;
            if (c->secure && !is_https) continue;
            if (!domain_matches( c->domain, c->host_only, host )) continue;
            if (!path_matches( c->path, path )) continue;
            if (pos) { buf[pos++] = ';'; buf[pos++] = ' '; }
            nlen = wcslen( c->name );
            vlen = wcslen( c->value );
            memcpy( buf + pos, c->name, nlen * sizeof(WCHAR) );
            pos += nlen;
            buf[pos++] = '=';
            memcpy( buf + pos, c->value, vlen * sizeof(WCHAR) );
            pos += vlen;
        }
        buf[pos] = 0;
    }
    unlock_cookies();
    *out_header = buf;
    return S_OK;
}

void cookie_store_set_from_header( const WCHAR *scheme, const WCHAR *host, const WCHAR *path, const WCHAR *set_cookie )
{
    const WCHAR *p, *end, *eq, *semi;
    WCHAR *name = NULL, *value = NULL, *domain = NULL, *cpath = NULL;
    BOOL host_only = TRUE, secure = FALSE, http_only = FALSE;
    BOOL has_expires = FALSE, has_max_age = FALSE, reject = FALSE;
    BOOL is_https = scheme && !wcsicmp( scheme, L"https" );
    DateTime expires = {0}, max_age_expires = {0};

    if (!set_cookie || !host) return;
    p = set_cookie;
    end = p + wcslen( p );
    semi = wcschr( p, ';' );
    if (!semi) semi = end;
    eq = wmemchr( p, '=', (SIZE_T)(semi - p) );
    if (!eq) return;

    {
        const WCHAR *ns = p, *ne = eq, *vs = eq + 1, *ve = semi;
        http_trim_ows( &ns, &ne );
        http_trim_ows( &vs, &ve );
        if (ne <= ns) return;
        name = wcsdup_len( ns, (SIZE_T)(ne - ns) );
        value = wcsdup_len( vs, (SIZE_T)(ve - vs) );
    }
    if (!name || !value) { free( name ); free( value ); return; }
    if (!is_http_token( name, wcslen( name ) ) || !is_valid_header_value( value, wcslen( value ) ) ||
        wcschr( value, ';' ))
    { free( name ); free( value ); return; }

    p = semi;
    while (p < end)
    {
        const WCHAR *as, *ae, *ve, *aeq;
        p++; /* skip ';' */
        semi = wcschr( p, ';' );
        if (!semi) semi = end;
        aeq = wmemchr( p, '=', (SIZE_T)(semi - p) );
        if (aeq)
        {
            const WCHAR *vs;
            as = p; ae = aeq;
            vs = aeq + 1; ve = semi;
            http_trim_ows( &as, &ae );
            http_trim_ows( &vs, &ve );
            if ((ae - as) == 6 && !wcsnicmp( as, L"domain", 6 ))
            {
                const WCHAR *ds = vs;
                if (ve > ds && *ds == '.') ds++;
                if (ve > ds)
                {
                    WCHAR *tmp = wcsdup_len( ds, (SIZE_T)(ve - ds) );
                    if (tmp && domain_matches( tmp, FALSE, host ))
                    {
                        free( domain );
                        domain = tmp;
                        host_only = FALSE;
                    }
                    else
                    {
                        /* Reject the whole cookie on a mismatched or disallowed Domain. */
                        free( tmp );
                        reject = TRUE;
                    }
                }
                else
                    reject = TRUE;
            }
            else if ((ae - as) == 4 && !wcsnicmp( as, L"path", 4 ) && ve > vs && *vs == '/')
            {
                free( cpath );
                cpath = wcsdup_len( vs, (SIZE_T)(ve - vs) );
            }
            else if ((ae - as) == 7 && !wcsnicmp( as, L"expires", 7 ) && ve > vs)
            {
                WCHAR *tmp = wcsdup_len( vs, (SIZE_T)(ve - vs) );
                if (tmp)
                {
                    if (http_parse_date( tmp, &expires )) has_expires = TRUE;
                    free( tmp );
                }
            }
            else if ((ae - as) == 7 && !wcsnicmp( as, L"max-age", 7 ) && ve > vs)
            {
                WCHAR *tmp = wcsdup_len( vs, (SIZE_T)(ve - vs) );
                if (tmp)
                {
                    const WCHAR *mp = tmp;
                    BOOL neg = FALSE;
                    INT64 secs = 0;
                    BOOL valid = FALSE;
                    if (*mp == '-') { neg = TRUE; mp++; }
                    if (*mp >= '0' && *mp <= '9')
                    {
                        static const INT64 max_secs = 0x7fffffffffffffffLL / 10000000LL;
                        valid = TRUE;
                        while (*mp >= '0' && *mp <= '9')
                        {
                            if (secs < max_secs)
                            {
                                INT64 d = *mp - '0';
                                if (secs > (max_secs - d) / 10) secs = max_secs;
                                else secs = secs * 10 + d;
                            }
                            mp++;
                        }
                        if (*mp != 0) valid = FALSE;
                    }
                    if (valid)
                    {
                        DateTime now = now_datetime();
                        has_max_age = TRUE;
                        if (neg || secs <= 0) max_age_expires.UniversalTime = 0;
                        else if (secs >= (0x7fffffffffffffffLL - now.UniversalTime) / 10000000LL)
                            max_age_expires.UniversalTime = 0x7fffffffffffffffLL;
                        else
                            max_age_expires.UniversalTime = now.UniversalTime + secs * 10000000LL;
                    }
                    free( tmp );
                }
            }
        }
        else
        {
            as = p; ae = semi;
            http_trim_ows( &as, &ae );
            if ((ae - as) == 6 && !wcsnicmp( as, L"secure", 6 )) secure = TRUE;
            else if ((ae - as) == 8 && !wcsnicmp( as, L"httponly", 8 )) http_only = TRUE;
        }
        p = semi;
    }

    if (!reject && !(secure && !is_https))
    {
        /* Max-Age takes precedence over Expires regardless of attribute order. */
        if (has_max_age)
        {
            has_expires = TRUE;
            expires = max_age_expires;
        }
        if (!domain) domain = wcsdup_len( host, wcslen( host ) );
        if (!cpath) default_path( path, &cpath );
        if (domain && cpath)
            store_cookie_internal( name, value, domain, cpath, host_only, secure, http_only, has_expires, expires );
    }

    free( name );
    free( value );
    free( domain );
    free( cpath );
}

/* ---- HttpCookieManager ---- */

struct cookie_manager
{
    IHttpCookieManager IHttpCookieManager_iface;
    LONG ref;
};

static inline struct cookie_manager *impl_from_IHttpCookieManager( IHttpCookieManager *iface )
{
    return CONTAINING_RECORD( iface, struct cookie_manager, IHttpCookieManager_iface );
}

static HRESULT WINAPI cmgr_QueryInterface( IHttpCookieManager *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IHttpCookieManager ))
    {
        IHttpCookieManager_AddRef( (*out = iface) );
        return S_OK;
    }
    return E_NOINTERFACE;
}

static ULONG WINAPI cmgr_AddRef( IHttpCookieManager *iface )
{
    return InterlockedIncrement( &impl_from_IHttpCookieManager( iface )->ref );
}

static ULONG WINAPI cmgr_Release( IHttpCookieManager *iface )
{
    struct cookie_manager *impl = impl_from_IHttpCookieManager( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI cmgr_GetIids( IHttpCookieManager *iface, ULONG *count, IID **iids )
{
    IID *list;
    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IHttpCookieManager;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI cmgr_GetRuntimeClassName( IHttpCookieManager *iface, HSTRING *name )
{
    if (!name) return E_POINTER;
    return create_hstring_literal( RuntimeClass_Windows_Web_Http_HttpCookieManager, name );
}

static HRESULT WINAPI cmgr_GetTrustLevel( IHttpCookieManager *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cmgr_SetCookieWithThirdParty( IHttpCookieManager *iface, IHttpCookie *cookie,
                                                    boolean third_party, boolean *result )
{
    HSTRING hname = NULL, hdom = NULL, hpath = NULL, hval = NULL;
    WCHAR *name = NULL, *dom = NULL, *path = NULL, *val = NULL;
    IReference_DateTime *exp_ref = NULL;
    boolean secure = FALSE, http_only = FALSE;
    DateTime expires = {0};
    BOOL has_exp = FALSE;
    HRESULT hr;

    if (!cookie || !result) return E_INVALIDARG;
    *result = FALSE;

    if (FAILED(hr = IHttpCookie_get_Name( cookie, &hname )) ||
        FAILED(hr = IHttpCookie_get_Domain( cookie, &hdom )) ||
        FAILED(hr = IHttpCookie_get_Path( cookie, &hpath )) ||
        FAILED(hr = IHttpCookie_get_Value( cookie, &hval )))
        goto done;

    IHttpCookie_get_Secure( cookie, &secure );
    IHttpCookie_get_HttpOnly( cookie, &http_only );
    if (SUCCEEDED(IHttpCookie_get_Expires( cookie, &exp_ref )) && exp_ref)
    {
        if (SUCCEEDED(IReference_DateTime_get_Value( exp_ref, &expires ))) has_exp = TRUE;
        IReference_DateTime_Release( exp_ref );
    }

    if (SUCCEEDED(hr = wcsdup_hstring( hname, &name )) &&
        SUCCEEDED(hr = wcsdup_hstring( hdom, &dom )) &&
        SUCCEEDED(hr = wcsdup_hstring( hpath, &path )) &&
        SUCCEEDED(hr = wcsdup_hstring( hval, &val )))
    {
        if (!is_http_token( name, wcslen( name ) ) || !dom[0] ||
            !is_valid_header_value( val, wcslen( val ) ) || wcschr( val, ';' ) ||
            !is_valid_header_value( dom, wcslen( dom ) ) || !is_valid_header_value( path, wcslen( path ) ))
            hr = E_INVALIDARG;
        else
        {
            BOOL expired = has_exp && expires.UniversalTime <= now_datetime().UniversalTime;
            BOOL stored = store_cookie_internal( name, val, dom, path, dom[0] != '.', !!secure, !!http_only, has_exp, expires );
            /* Expiring a cookie via a past date is the usual way to delete it. */
            *result = expired ? TRUE : stored;
            hr = S_OK;
        }
    }

done:
    free( name );
    free( dom );
    free( path );
    free( val );
    WindowsDeleteString( hname );
    WindowsDeleteString( hdom );
    WindowsDeleteString( hpath );
    WindowsDeleteString( hval );
    return hr;
}

static HRESULT WINAPI cmgr_SetCookie( IHttpCookieManager *iface, IHttpCookie *cookie, boolean *result )
{
    return cmgr_SetCookieWithThirdParty( iface, cookie, FALSE, result );
}

static HRESULT WINAPI cmgr_DeleteCookie( IHttpCookieManager *iface, IHttpCookie *cookie )
{
    HSTRING hname = NULL, hdom = NULL, hpath = NULL;
    WCHAR *name = NULL, *dom = NULL, *path = NULL;
    struct stored_cookie *c, *next;
    HRESULT hr;

    if (!cookie) return E_INVALIDARG;
    if (FAILED(hr = IHttpCookie_get_Name( cookie, &hname )) ||
        FAILED(hr = IHttpCookie_get_Domain( cookie, &hdom )) ||
        FAILED(hr = IHttpCookie_get_Path( cookie, &hpath )))
        goto done;

    if (SUCCEEDED(hr = wcsdup_hstring( hname, &name )) &&
        SUCCEEDED(hr = wcsdup_hstring( hdom, &dom )) &&
        SUCCEEDED(hr = wcsdup_hstring( hpath, &path )))
    {
        lock_cookies();
        LIST_FOR_EACH_ENTRY_SAFE( c, next, &cookie_store_list, struct stored_cookie, entry )
        {
            if (!wcscmp( c->name, name ) && !wcsicmp( c->domain, dom ) && !wcscmp( c->path, path ))
            {
                list_remove( &c->entry );
                free_stored_cookie( c );
                cookie_store_count--;
            }
        }
        unlock_cookies();
        hr = S_OK;
    }

done:
    free( name );
    free( dom );
    free( path );
    WindowsDeleteString( hname );
    WindowsDeleteString( hdom );
    WindowsDeleteString( hpath );
    return hr;
}

static HRESULT WINAPI cmgr_GetCookies( IHttpCookieManager *iface, IUriRuntimeClass *uri, IVectorView_HttpCookie **result )
{
    HSTRING hscheme = NULL, hhost = NULL, hpath = NULL;
    WCHAR *scheme = NULL, *host = NULL, *path = NULL;
    IHttpCookie **arr = NULL;
    UINT32 count = 0, cap = 0, i;
    struct stored_cookie *c, *next;
    DateTime now = now_datetime();
    BOOL is_https;
    HRESULT hr;

    if (!uri || !result) return E_INVALIDARG;
    *result = NULL;

    if (FAILED(hr = IUriRuntimeClass_get_SchemeName( uri, &hscheme )) ||
        FAILED(hr = IUriRuntimeClass_get_Host( uri, &hhost )) ||
        FAILED(hr = IUriRuntimeClass_get_Path( uri, &hpath )))
        goto done;

    if (FAILED(hr = wcsdup_hstring( hscheme, &scheme )) ||
        FAILED(hr = wcsdup_hstring( hhost, &host )) ||
        FAILED(hr = wcsdup_hstring( hpath, &path )))
        goto done;

    is_https = !wcsicmp( scheme, L"https" );

    lock_cookies();
    LIST_FOR_EACH_ENTRY_SAFE( c, next, &cookie_store_list, struct stored_cookie, entry )
    {
        IHttpCookie *obj;
        if (c->has_expires && c->expires.UniversalTime <= now.UniversalTime)
        {
            list_remove( &c->entry );
            free_stored_cookie( c );
            cookie_store_count--;
            continue;
        }
        if (c->secure && !is_https) continue;
        if (!domain_matches( c->domain, c->host_only, host )) continue;
        if (!path_matches( c->path, path )) continue;
        if (count == cap)
        {
            UINT32 ncap = cap ? cap * 2 : 8;
            IHttpCookie **tmp = realloc( arr, ncap * sizeof(*arr) );
            if (!tmp) { hr = E_OUTOFMEMORY; break; }
            arr = tmp;
            cap = ncap;
        }
        if (SUCCEEDED(cookie_create_w( c->name, c->domain, c->path, c->value, &obj )))
        {
            IHttpCookie_put_Secure( obj, !!c->secure );
            IHttpCookie_put_HttpOnly( obj, !!c->http_only );
            if (c->has_expires)
            {
                IReference_DateTime *ref = NULL;
                if (SUCCEEDED(box_datetime( c->expires, &ref )))
                {
                    IHttpCookie_put_Expires( obj, ref );
                    IReference_DateTime_Release( ref );
                }
            }
            arr[count++] = obj;
        }
    }
    unlock_cookies();

    if (SUCCEEDED(hr)) hr = cookie_collection_create( arr, count, result );
    for (i = 0; i < count; i++) IHttpCookie_Release( arr[i] );
    free( arr );

done:
    free( scheme );
    free( host );
    free( path );
    WindowsDeleteString( hscheme );
    WindowsDeleteString( hhost );
    WindowsDeleteString( hpath );
    return hr;
}

static const IHttpCookieManagerVtbl cmgr_vtbl =
{
    cmgr_QueryInterface,
    cmgr_AddRef,
    cmgr_Release,
    cmgr_GetIids,
    cmgr_GetRuntimeClassName,
    cmgr_GetTrustLevel,
    cmgr_SetCookie,
    cmgr_SetCookieWithThirdParty,
    cmgr_DeleteCookie,
    cmgr_GetCookies,
};

HRESULT cookie_manager_create( IHttpCookieManager **out )
{
    struct cookie_manager *impl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpCookieManager_iface.lpVtbl = &cmgr_vtbl;
    impl->ref = 1;
    *out = &impl->IHttpCookieManager_iface;
    return S_OK;
}

/* ---- ChainValidationResult vector (for IgnorableServerCertificateErrors) ---- */

struct cert_err_vec
{
    IVector_ChainValidationResult IVector_ChainValidationResult_iface;
    IVectorView_ChainValidationResult IVectorView_ChainValidationResult_iface;
    IIterable_ChainValidationResult IIterable_ChainValidationResult_iface;
    LONG ref;
    BOOL is_mutable;
    CRITICAL_SECTION cs;
    ChainValidationResult *items;
    UINT32 count;
    UINT32 cap;
};

struct cert_err_iter
{
    IIterator_ChainValidationResult IIterator_ChainValidationResult_iface;
    LONG ref;
    struct cert_err_vec *vec;
    UINT32 index;
};

static inline struct cert_err_vec *impl_from_IVector_ChainValidationResult( IVector_ChainValidationResult *iface )
{
    return CONTAINING_RECORD( iface, struct cert_err_vec, IVector_ChainValidationResult_iface );
}

static HRESULT WINAPI cevec_QueryInterface( IVector_ChainValidationResult *iface, REFIID iid, void **out )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );

    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ))
        *out = impl->is_mutable ? (void *)&impl->IVector_ChainValidationResult_iface : (void *)&impl->IVectorView_ChainValidationResult_iface;
    else if (IsEqualGUID( iid, &IID_IVector_ChainValidationResult ) && impl->is_mutable)
        *out = &impl->IVector_ChainValidationResult_iface;
    else if (IsEqualGUID( iid, &IID_IVectorView_ChainValidationResult ) && !impl->is_mutable)
        *out = &impl->IVectorView_ChainValidationResult_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_ChainValidationResult ))
        *out = &impl->IIterable_ChainValidationResult_iface;
    else
        return E_NOINTERFACE;

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI cevec_AddRef( IVector_ChainValidationResult *iface )
{
    return InterlockedIncrement( &impl_from_IVector_ChainValidationResult( iface )->ref );
}

static ULONG WINAPI cevec_Release( IVector_ChainValidationResult *iface )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        free( impl->items );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI cevec_GetIids( IVector_ChainValidationResult *iface, ULONG *count, IID **iids )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    IID *list;
    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = impl->is_mutable ? IID_IVector_ChainValidationResult : IID_IVectorView_ChainValidationResult;
    list[1] = IID_IIterable_ChainValidationResult;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI cevec_GetRuntimeClassName( IVector_ChainValidationResult *iface, HSTRING *name )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    if (!name) return E_POINTER;
    return impl->is_mutable
        ? create_hstring_literal( L"Windows.Foundation.Collections.IVector`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>", name )
        : create_hstring_literal( L"Windows.Foundation.Collections.IVectorView`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>", name );
}

static HRESULT WINAPI cevec_GetTrustLevel( IVector_ChainValidationResult *iface, TrustLevel *level )
{
    if (!level) return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cevec_GetAt( IVector_ChainValidationResult *iface, UINT32 index, ChainValidationResult *item )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    HRESULT hr = S_OK;
    if (!item) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (index >= impl->count) hr = E_BOUNDS;
    else *item = impl->items[index];
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI cevec_get_Size( IVector_ChainValidationResult *iface, UINT32 *size )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    if (!size) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *size = impl->count;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT cert_err_vec_new( BOOL is_mutable, const ChainValidationResult *items, UINT32 count,
                                 struct cert_err_vec **out );

static HRESULT WINAPI cevec_GetView( IVector_ChainValidationResult *iface, IVectorView_ChainValidationResult **view )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    struct cert_err_vec *copy;
    HRESULT hr;

    if (!view) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = cert_err_vec_new( FALSE, impl->items, impl->count, &copy );
    LeaveCriticalSection( &impl->cs );
    if (SUCCEEDED(hr)) *view = &copy->IVectorView_ChainValidationResult_iface;
    return hr;
}

static HRESULT WINAPI cevec_IndexOf( IVector_ChainValidationResult *iface, ChainValidationResult value, UINT32 *index, boolean *found )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    UINT32 i;
    if (!index || !found) return E_POINTER;
    *index = 0;
    *found = FALSE;
    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->count; i++)
        if (impl->items[i] == value) { *index = i; *found = TRUE; break; }
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

/* Measured on Windows 11 (26300): IgnorableServerCertificateErrors.Append
 * accepts only these ChainValidationResult values and rejects all others with
 * E_INVALIDARG without modifying the list. InsertAt, SetAt and ReplaceAll apply
 * the same check by analogy (unmeasured on Windows). */
static BOOL is_ignorable_cert_error( ChainValidationResult item )
{
    switch (item)
    {
    case ChainValidationResult_Untrusted:
    case ChainValidationResult_Expired:
    case ChainValidationResult_IncompleteChain:
    case ChainValidationResult_WrongUsage:
    case ChainValidationResult_InvalidName:
    case ChainValidationResult_RevocationInformationMissing:
    case ChainValidationResult_RevocationFailure:
        return TRUE;
    default:
        return FALSE;
    }
}

static HRESULT WINAPI cevec_SetAt( IVector_ChainValidationResult *iface, UINT32 index, ChainValidationResult item )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    HRESULT hr = S_OK;
    if (!is_ignorable_cert_error( item )) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    if (index >= impl->count) hr = E_BOUNDS;
    else impl->items[index] = item;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI cevec_InsertAt( IVector_ChainValidationResult *iface, UINT32 index, ChainValidationResult item )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    HRESULT hr = S_OK;

    if (!is_ignorable_cert_error( item )) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    if (index > impl->count) hr = E_BOUNDS;
    else
    {
        if (impl->count == impl->cap)
        {
            UINT32 ncap = impl->cap ? impl->cap * 2 : 8;
            ChainValidationResult *tmp = realloc( impl->items, ncap * sizeof(*tmp) );
            if (!tmp) { LeaveCriticalSection( &impl->cs ); return E_OUTOFMEMORY; }
            impl->items = tmp;
            impl->cap = ncap;
        }
        if (index < impl->count)
            memmove( impl->items + index + 1, impl->items + index, (impl->count - index) * sizeof(*impl->items) );
        impl->items[index] = item;
        impl->count++;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI cevec_RemoveAt( IVector_ChainValidationResult *iface, UINT32 index )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    HRESULT hr = S_OK;
    EnterCriticalSection( &impl->cs );
    if (index >= impl->count) hr = E_BOUNDS;
    else
    {
        if (index + 1 < impl->count)
            memmove( impl->items + index, impl->items + index + 1, (impl->count - index - 1) * sizeof(*impl->items) );
        impl->count--;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI cevec_Append( IVector_ChainValidationResult *iface, ChainValidationResult item )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    if (!is_ignorable_cert_error( item )) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    if (impl->count == impl->cap)
    {
        UINT32 ncap = impl->cap ? impl->cap * 2 : 8;
        ChainValidationResult *tmp = realloc( impl->items, ncap * sizeof(*tmp) );
        if (!tmp) { LeaveCriticalSection( &impl->cs ); return E_OUTOFMEMORY; }
        impl->items = tmp;
        impl->cap = ncap;
    }
    impl->items[impl->count++] = item;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI cevec_RemoveAtEnd( IVector_ChainValidationResult *iface )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    HRESULT hr = S_OK;
    EnterCriticalSection( &impl->cs );
    if (!impl->count) hr = E_BOUNDS;
    else impl->count--;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI cevec_Clear( IVector_ChainValidationResult *iface )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    EnterCriticalSection( &impl->cs );
    impl->count = 0;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI cevec_GetMany( IVector_ChainValidationResult *iface, UINT32 start, UINT32 cap,
                                     ChainValidationResult *items, UINT32 *actual )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    UINT32 n = 0;
    if (!actual) return E_POINTER;
    *actual = 0;
    if (cap && !items) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if (start > impl->count) { LeaveCriticalSection( &impl->cs ); return E_BOUNDS; }
    while (n < cap && start + n < impl->count) { items[n] = impl->items[start + n]; n++; }
    LeaveCriticalSection( &impl->cs );
    *actual = n;
    return S_OK;
}

static HRESULT WINAPI cevec_ReplaceAll( IVector_ChainValidationResult *iface, UINT32 count, ChainValidationResult *items )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( iface );
    UINT32 i;
    if (count && !items) return E_POINTER;
    for (i = 0; i < count; i++)
        if (!is_ignorable_cert_error( items[i] )) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    if (count > impl->cap)
    {
        ChainValidationResult *tmp = realloc( impl->items, count * sizeof(*tmp) );
        if (!tmp) { LeaveCriticalSection( &impl->cs ); return E_OUTOFMEMORY; }
        impl->items = tmp;
        impl->cap = count;
    }
    if (count && items) memcpy( impl->items, items, count * sizeof(*items) );
    impl->count = count;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const IVector_ChainValidationResultVtbl cevec_vtbl =
{
    cevec_QueryInterface, cevec_AddRef, cevec_Release,
    cevec_GetIids, cevec_GetRuntimeClassName, cevec_GetTrustLevel,
    cevec_GetAt, cevec_get_Size, cevec_GetView, cevec_IndexOf,
    cevec_SetAt, cevec_InsertAt, cevec_RemoveAt, cevec_Append,
    cevec_RemoveAtEnd, cevec_Clear, cevec_GetMany, cevec_ReplaceAll,
};

DEFINE_IINSPECTABLE( ceview, IVectorView_ChainValidationResult, struct cert_err_vec, IVector_ChainValidationResult_iface )

static HRESULT WINAPI ceview_GetAt( IVectorView_ChainValidationResult *iface, UINT32 index, ChainValidationResult *item )
{
    return cevec_GetAt( &impl_from_IVectorView_ChainValidationResult( iface )->IVector_ChainValidationResult_iface, index, item );
}
static HRESULT WINAPI ceview_get_Size( IVectorView_ChainValidationResult *iface, UINT32 *size )
{
    return cevec_get_Size( &impl_from_IVectorView_ChainValidationResult( iface )->IVector_ChainValidationResult_iface, size );
}
static HRESULT WINAPI ceview_IndexOf( IVectorView_ChainValidationResult *iface, ChainValidationResult value, UINT32 *index, boolean *found )
{
    return cevec_IndexOf( &impl_from_IVectorView_ChainValidationResult( iface )->IVector_ChainValidationResult_iface, value, index, found );
}
static HRESULT WINAPI ceview_GetMany( IVectorView_ChainValidationResult *iface, UINT32 start, UINT32 cap, ChainValidationResult *items, UINT32 *actual )
{
    return cevec_GetMany( &impl_from_IVectorView_ChainValidationResult( iface )->IVector_ChainValidationResult_iface, start, cap, items, actual );
}

static const IVectorView_ChainValidationResultVtbl ceview_vtbl =
{
    ceview_QueryInterface, ceview_AddRef, ceview_Release,
    ceview_GetIids, ceview_GetRuntimeClassName, ceview_GetTrustLevel,
    ceview_GetAt, ceview_get_Size, ceview_IndexOf, ceview_GetMany,
};

static inline struct cert_err_iter *impl_from_IIterator_ChainValidationResult( IIterator_ChainValidationResult *iface )
{
    return CONTAINING_RECORD( iface, struct cert_err_iter, IIterator_ChainValidationResult_iface );
}

static HRESULT WINAPI ceiter_QueryInterface( IIterator_ChainValidationResult *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_ChainValidationResult ))
    {
        IIterator_ChainValidationResult_AddRef( (*out = iface) );
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI ceiter_AddRef( IIterator_ChainValidationResult *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_ChainValidationResult( iface )->ref );
}
static ULONG WINAPI ceiter_Release( IIterator_ChainValidationResult *iface )
{
    struct cert_err_iter *impl = impl_from_IIterator_ChainValidationResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) { cevec_Release( &impl->vec->IVector_ChainValidationResult_iface ); free( impl ); }
    return ref;
}
static HRESULT WINAPI ceiter_GetIids( IIterator_ChainValidationResult *iface, ULONG *count, IID **iids )
{
    IID *list;
    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IIterator_ChainValidationResult;
    *count = 1; *iids = list; return S_OK;
}
static HRESULT WINAPI ceiter_GetRuntimeClassName( IIterator_ChainValidationResult *iface, HSTRING *name )
{
    return create_hstring_literal( L"Windows.Foundation.Collections.IIterator`1<Windows.Security.Cryptography.Certificates.ChainValidationResult>", name );
}
static HRESULT WINAPI ceiter_GetTrustLevel( IIterator_ChainValidationResult *iface, TrustLevel *level )
{
    *level = BaseTrust; return S_OK;
}
static HRESULT WINAPI ceiter_get_Current( IIterator_ChainValidationResult *iface, ChainValidationResult *item )
{
    struct cert_err_iter *impl = impl_from_IIterator_ChainValidationResult( iface );
    return cevec_GetAt( &impl->vec->IVector_ChainValidationResult_iface, impl->index, item );
}
static HRESULT WINAPI ceiter_get_HasCurrent( IIterator_ChainValidationResult *iface, boolean *has )
{
    struct cert_err_iter *impl = impl_from_IIterator_ChainValidationResult( iface );
    if (!has) return E_POINTER;
    EnterCriticalSection( &impl->vec->cs );
    *has = impl->index < impl->vec->count;
    LeaveCriticalSection( &impl->vec->cs );
    return S_OK;
}
static HRESULT WINAPI ceiter_MoveNext( IIterator_ChainValidationResult *iface, boolean *has )
{
    struct cert_err_iter *impl = impl_from_IIterator_ChainValidationResult( iface );
    if (!has) return E_POINTER;
    EnterCriticalSection( &impl->vec->cs );
    if (impl->index < impl->vec->count) impl->index++;
    *has = impl->index < impl->vec->count;
    LeaveCriticalSection( &impl->vec->cs );
    return S_OK;
}
static HRESULT WINAPI ceiter_GetMany( IIterator_ChainValidationResult *iface, UINT32 cap, ChainValidationResult *items, UINT32 *actual )
{
    struct cert_err_iter *impl = impl_from_IIterator_ChainValidationResult( iface );
    HRESULT hr = cevec_GetMany( &impl->vec->IVector_ChainValidationResult_iface, impl->index, cap, items, actual );
    if (SUCCEEDED(hr)) impl->index += *actual;
    return hr;
}

static const IIterator_ChainValidationResultVtbl ceiter_vtbl =
{
    ceiter_QueryInterface, ceiter_AddRef, ceiter_Release,
    ceiter_GetIids, ceiter_GetRuntimeClassName, ceiter_GetTrustLevel,
    ceiter_get_Current, ceiter_get_HasCurrent, ceiter_MoveNext, ceiter_GetMany,
};

DEFINE_IINSPECTABLE( ceiterable, IIterable_ChainValidationResult, struct cert_err_vec, IVector_ChainValidationResult_iface )

static HRESULT WINAPI ceiterable_First( IIterable_ChainValidationResult *iface, IIterator_ChainValidationResult **first )
{
    struct cert_err_vec *impl = impl_from_IIterable_ChainValidationResult( iface );
    struct cert_err_iter *it;
    if (!first) return E_POINTER;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_ChainValidationResult_iface.lpVtbl = &ceiter_vtbl;
    it->ref = 1;
    it->vec = impl;
    cevec_AddRef( &impl->IVector_ChainValidationResult_iface );
    *first = &it->IIterator_ChainValidationResult_iface;
    return S_OK;
}

static const IIterable_ChainValidationResultVtbl ceiterable_vtbl =
{
    ceiterable_QueryInterface, ceiterable_AddRef, ceiterable_Release,
    ceiterable_GetIids, ceiterable_GetRuntimeClassName, ceiterable_GetTrustLevel,
    ceiterable_First,
};

static HRESULT cert_err_vec_new( BOOL is_mutable, const ChainValidationResult *items, UINT32 count,
                                 struct cert_err_vec **out )
{
    struct cert_err_vec *impl;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVector_ChainValidationResult_iface.lpVtbl = &cevec_vtbl;
    impl->IVectorView_ChainValidationResult_iface.lpVtbl = &ceview_vtbl;
    impl->IIterable_ChainValidationResult_iface.lpVtbl = &ceiterable_vtbl;
    impl->ref = 1;
    impl->is_mutable = is_mutable;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    if (count)
    {
        if (!(impl->items = malloc( count * sizeof(*items) )))
        {
            DeleteCriticalSection( &impl->cs );
            free( impl );
            return E_OUTOFMEMORY;
        }
        memcpy( impl->items, items, count * sizeof(*items) );
        impl->count = impl->cap = count;
    }
    *out = impl;
    return S_OK;
}

HRESULT cert_error_vector_create( IVector_ChainValidationResult **out )
{
    struct cert_err_vec *impl;
    HRESULT hr = cert_err_vec_new( TRUE, NULL, 0, &impl );
    if (SUCCEEDED(hr)) *out = &impl->IVector_ChainValidationResult_iface;
    return hr;
}

HRESULT cert_error_vector_get_snapshot( IVector_ChainValidationResult *vec, ChainValidationResult **items, UINT32 *count )
{
    struct cert_err_vec *impl = impl_from_IVector_ChainValidationResult( vec );
    *items = NULL;
    *count = 0;
    if (!vec) return S_OK;
    EnterCriticalSection( &impl->cs );
    if (impl->count)
    {
        if (!(*items = malloc( impl->count * sizeof(**items) )))
        {
            LeaveCriticalSection( &impl->cs );
            return E_OUTOFMEMORY;
        }
        memcpy( *items, impl->items, impl->count * sizeof(**items) );
        *count = impl->count;
    }
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

HRESULT cert_error_vector_view_create( const ChainValidationResult *items, UINT32 count,
                                       IVectorView_ChainValidationResult **out )
{
    struct cert_err_vec *impl;
    HRESULT hr = cert_err_vec_new( FALSE, items, count, &impl );
    if (SUCCEEDED(hr)) *out = &impl->IVectorView_ChainValidationResult_iface;
    return hr;
}

HRESULT empty_cert_error_vector_view_create( IVectorView_ChainValidationResult **out )
{
    return cert_error_vector_view_create( NULL, 0, out );
}

/* ---- IVectorView<Certificate *> ---- */

struct cert_view
{
    IVectorView_Certificate IVectorView_Certificate_iface;
    IIterable_Certificate IIterable_Certificate_iface;
    LONG ref;
    ICertificate **items;
    UINT32 count;
};

struct cert_iter
{
    IIterator_Certificate IIterator_Certificate_iface;
    LONG ref;
    struct cert_view *view;
    UINT32 index;
};

static inline struct cert_view *impl_from_ecv( IVectorView_Certificate *iface )
{
    return CONTAINING_RECORD( iface, struct cert_view, IVectorView_Certificate_iface );
}

static HRESULT WINAPI eci_QueryInterface( IIterator_Certificate *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_Certificate ))
    {
        IIterator_Certificate_AddRef( (*out = iface) );
        return S_OK;
    }
    return E_NOINTERFACE;
}
static ULONG WINAPI eci_AddRef( IIterator_Certificate *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct cert_iter, IIterator_Certificate_iface )->ref );
}
static ULONG WINAPI eci_Release( IIterator_Certificate *iface )
{
    struct cert_iter *it = CONTAINING_RECORD( iface, struct cert_iter, IIterator_Certificate_iface );
    ULONG ref = InterlockedDecrement( &it->ref );
    if (!ref)
    {
        IVectorView_Certificate_Release( &it->view->IVectorView_Certificate_iface );
        free( it );
    }
    return ref;
}
static HRESULT WINAPI eci_GetIids( IIterator_Certificate *iface, ULONG *count, IID **iids )
{
    IID *list;
    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IIterator_Certificate;
    *count = 1; *iids = list; return S_OK;
}
static HRESULT WINAPI eci_GetRuntimeClassName( IIterator_Certificate *iface, HSTRING *name )
{
    return create_hstring_literal( L"Windows.Foundation.Collections.IIterator`1<Windows.Security.Cryptography.Certificates.Certificate>", name );
}
static HRESULT WINAPI eci_GetTrustLevel( IIterator_Certificate *iface, TrustLevel *level ) { *level = BaseTrust; return S_OK; }
static HRESULT WINAPI eci_get_Current( IIterator_Certificate *iface, ICertificate **val )
{
    struct cert_iter *it = CONTAINING_RECORD( iface, struct cert_iter, IIterator_Certificate_iface );
    if (!val) return E_POINTER;
    if (it->index >= it->view->count) { *val = NULL; return E_BOUNDS; }
    ICertificate_AddRef( (*val = it->view->items[it->index]) );
    return S_OK;
}
static HRESULT WINAPI eci_get_HasCurrent( IIterator_Certificate *iface, boolean *val )
{
    struct cert_iter *it = CONTAINING_RECORD( iface, struct cert_iter, IIterator_Certificate_iface );
    if (!val) return E_POINTER;
    *val = it->index < it->view->count;
    return S_OK;
}
static HRESULT WINAPI eci_MoveNext( IIterator_Certificate *iface, boolean *val )
{
    struct cert_iter *it = CONTAINING_RECORD( iface, struct cert_iter, IIterator_Certificate_iface );
    if (!val) return E_POINTER;
    if (it->index < it->view->count) it->index++;
    *val = it->index < it->view->count;
    return S_OK;
}
static HRESULT WINAPI eci_GetMany( IIterator_Certificate *iface, UINT32 cap, ICertificate **items, UINT32 *actual )
{
    struct cert_iter *it = CONTAINING_RECORD( iface, struct cert_iter, IIterator_Certificate_iface );
    UINT32 i = 0;
    if (!actual) return E_POINTER;
    *actual = 0;
    if (cap && !items) return E_POINTER;
    while (i < cap && it->index < it->view->count)
        ICertificate_AddRef( (items[i++] = it->view->items[it->index++]) );
    *actual = i;
    return S_OK;
}

static const IIterator_CertificateVtbl eci_vtbl =
{
    eci_QueryInterface, eci_AddRef, eci_Release,
    eci_GetIids, eci_GetRuntimeClassName, eci_GetTrustLevel,
    eci_get_Current, eci_get_HasCurrent, eci_MoveNext, eci_GetMany,
};

static HRESULT WINAPI ecv_QueryInterface( IVectorView_Certificate *iface, REFIID iid, void **out )
{
    struct cert_view *impl = impl_from_ecv( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_Certificate ))
        *out = &impl->IVectorView_Certificate_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_Certificate ))
        *out = &impl->IIterable_Certificate_iface;
    else
        return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI ecv_AddRef( IVectorView_Certificate *iface ) { return InterlockedIncrement( &impl_from_ecv( iface )->ref ); }
static ULONG WINAPI ecv_Release( IVectorView_Certificate *iface )
{
    struct cert_view *impl = impl_from_ecv( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        UINT32 i;
        for (i = 0; i < impl->count; i++) ICertificate_Release( impl->items[i] );
        free( impl->items );
        free( impl );
    }
    return ref;
}
static HRESULT WINAPI ecv_GetIids( IVectorView_Certificate *iface, ULONG *count, IID **iids )
{
    IID *list;
    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IVectorView_Certificate;
    list[1] = IID_IIterable_Certificate;
    *count = 2; *iids = list; return S_OK;
}
static HRESULT WINAPI ecv_GetRuntimeClassName( IVectorView_Certificate *iface, HSTRING *name )
{
    return create_hstring_literal( L"Windows.Foundation.Collections.IVectorView`1<Windows.Security.Cryptography.Certificates.Certificate>", name );
}
static HRESULT WINAPI ecv_GetTrustLevel( IVectorView_Certificate *iface, TrustLevel *level ) { *level = BaseTrust; return S_OK; }
static HRESULT WINAPI ecv_GetAt( IVectorView_Certificate *iface, UINT32 idx, ICertificate **val )
{
    struct cert_view *impl = impl_from_ecv( iface );
    if (!val) return E_POINTER;
    if (idx >= impl->count) { *val = NULL; return E_BOUNDS; }
    ICertificate_AddRef( (*val = impl->items[idx]) );
    return S_OK;
}
static HRESULT WINAPI ecv_get_Size( IVectorView_Certificate *iface, UINT32 *size )
{
    if (!size) return E_POINTER;
    *size = impl_from_ecv( iface )->count;
    return S_OK;
}
static HRESULT WINAPI ecv_IndexOf( IVectorView_Certificate *iface, ICertificate *v, UINT32 *idx, boolean *found )
{
    struct cert_view *impl = impl_from_ecv( iface );
    UINT32 i;
    if (!idx || !found) return E_POINTER;
    *idx = 0;
    *found = FALSE;
    for (i = 0; i < impl->count; i++)
        if (impl->items[i] == v) { *idx = i; *found = TRUE; break; }
    return S_OK;
}
static HRESULT WINAPI ecv_GetMany( IVectorView_Certificate *iface, UINT32 start, UINT32 cap, ICertificate **items, UINT32 *actual )
{
    struct cert_view *impl = impl_from_ecv( iface );
    UINT32 i = 0;
    if (!actual) return E_POINTER;
    *actual = 0;
    if (cap && !items) return E_POINTER;
    if (start > impl->count) return E_BOUNDS;
    while (i < cap && start + i < impl->count)
    {
        ICertificate_AddRef( (items[i] = impl->items[start + i]) );
        i++;
    }
    *actual = i;
    return S_OK;
}

static const IVectorView_CertificateVtbl ecv_vtbl =
{
    ecv_QueryInterface, ecv_AddRef, ecv_Release,
    ecv_GetIids, ecv_GetRuntimeClassName, ecv_GetTrustLevel,
    ecv_GetAt, ecv_get_Size, ecv_IndexOf, ecv_GetMany,
};

DEFINE_IINSPECTABLE( ecvi, IIterable_Certificate, struct cert_view, IVectorView_Certificate_iface )

static HRESULT WINAPI ecvi_First( IIterable_Certificate *iface, IIterator_Certificate **first )
{
    struct cert_view *view = impl_from_IIterable_Certificate( iface );
    struct cert_iter *it;
    if (!first) return E_POINTER;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_Certificate_iface.lpVtbl = &eci_vtbl;
    it->ref = 1;
    it->view = view;
    IVectorView_Certificate_AddRef( &view->IVectorView_Certificate_iface );
    *first = &it->IIterator_Certificate_iface;
    return S_OK;
}

static const IIterable_CertificateVtbl ecvi_vtbl =
{
    ecvi_QueryInterface, ecvi_AddRef, ecvi_Release,
    ecvi_GetIids, ecvi_GetRuntimeClassName, ecvi_GetTrustLevel,
    ecvi_First,
};

HRESULT cert_vector_view_create( ICertificate **items, UINT32 count, IVectorView_Certificate **out )
{
    struct cert_view *impl;
    UINT32 i;
    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVectorView_Certificate_iface.lpVtbl = &ecv_vtbl;
    impl->IIterable_Certificate_iface.lpVtbl = &ecvi_vtbl;
    impl->ref = 1;
    if (count)
    {
        if (!(impl->items = malloc( count * sizeof(*items) )))
        {
            free( impl );
            return E_OUTOFMEMORY;
        }
        for (i = 0; i < count; i++) ICertificate_AddRef( (impl->items[i] = items[i]) );
        impl->count = count;
    }
    *out = &impl->IVectorView_Certificate_iface;
    return S_OK;
}

HRESULT empty_cert_vector_view_create( IVectorView_Certificate **out )
{
    return cert_vector_view_create( NULL, 0, out );
}
