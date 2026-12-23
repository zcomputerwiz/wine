/*
 * WinRT Windows.Web.Http.Headers value types and parsing helpers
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

/* ---- Common parsing & formatting helpers ---- */

void http_trim_ows( const WCHAR **start, const WCHAR **end )
{
    while (*start < *end && (**start == ' ' || **start == '\t')) (*start)++;
    while (*end > *start && ((*end)[-1] == ' ' || (*end)[-1] == '\t')) (*end)--;
}

static int parse_month( const WCHAR *s )
{
    static const WCHAR *const months[12] =
    {
        L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
        L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"
    };
    int i;
    for (i = 0; i < 12; i++)
        if (!wcsnicmp( s, months[i], 3 )) return i + 1;
    return 0;
}

static BOOL parse_int_digits( const WCHAR **pp, int min_d, int max_d, WORD *out )
{
    const WCHAR *p = *pp;
    DWORD val = 0;
    int n = 0;

    while (n < max_d && *p >= '0' && *p <= '9')
    {
        val = val * 10 + (*p - '0');
        p++;
        n++;
    }
    if (n < min_d) return FALSE;
    *pp = p;
    *out = (WORD)val;
    return TRUE;
}

static void skip_ws( const WCHAR **pp )
{
    while (**pp == ' ' || **pp == '\t') (*pp)++;
}

BOOL http_parse_date( const WCHAR *str, DateTime *out )
{
    SYSTEMTIME st = {0};
    FILETIME ft;
    const WCHAR *p, *comma;
    WORD hour, min, sec;

    if (!str || !out) return FALSE;
    p = str;
    skip_ws( &p );

    /* Skip optional day-of-week ("Sun, " / "Sunday, " / "Sun "). */
    if ((comma = wcschr( p, ',' )))
    {
        p = comma + 1;
        skip_ws( &p );
        /* RFC 1123: 06 Nov 1994 08:49:37 GMT, RFC 850: 06-Nov-94 08:49:37 GMT */
        if (!parse_int_digits( &p, 1, 2, &st.wDay )) return FALSE;
        if (*p == '-' || *p == ' ') p++;
        else return FALSE;
        if (!(st.wMonth = parse_month( p ))) return FALSE;
        p += 3;
        if (*p == '-' || *p == ' ') p++;
        else return FALSE;
        if (!parse_int_digits( &p, 2, 4, &st.wYear )) return FALSE;
        if (st.wYear < 100) st.wYear += (st.wYear >= 70) ? 1900 : 2000;
        skip_ws( &p );
    }
    else
    {
        /* asctime: Sun Nov  6 08:49:37 1994 */
        while (*p && *p != ' ') p++;
        skip_ws( &p );
        if (!(st.wMonth = parse_month( p ))) return FALSE;
        p += 3;
        skip_ws( &p );
        if (!parse_int_digits( &p, 1, 2, &st.wDay )) return FALSE;
        skip_ws( &p );
        if (!parse_int_digits( &p, 2, 2, &hour ) || *p++ != ':' ||
            !parse_int_digits( &p, 2, 2, &min ) || *p++ != ':' ||
            !parse_int_digits( &p, 2, 2, &sec ))
            return FALSE;
        st.wHour = hour;
        st.wMinute = min;
        st.wSecond = sec;
        skip_ws( &p );
        if (!parse_int_digits( &p, 4, 4, &st.wYear )) return FALSE;
        if (!SystemTimeToFileTime( &st, &ft )) return FALSE;
        out->UniversalTime = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
        return TRUE;
    }

    if (!parse_int_digits( &p, 2, 2, &hour ) || *p++ != ':' ||
        !parse_int_digits( &p, 2, 2, &min ) || *p++ != ':' ||
        !parse_int_digits( &p, 2, 2, &sec ))
        return FALSE;
    st.wHour = hour;
    st.wMinute = min;
    st.wSecond = sec;
    if (!SystemTimeToFileTime( &st, &ft )) return FALSE;
    out->UniversalTime = ((INT64)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return TRUE;
}

HRESULT http_format_date( DateTime dt, WCHAR *buf, SIZE_T buf_len )
{
    static const WCHAR *const days[7] = { L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat" };
    static const WCHAR *const months[12] =
    {
        L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
        L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"
    };
    SYSTEMTIME st;
    FILETIME ft;

    ft.dwLowDateTime = (DWORD)(dt.UniversalTime & 0xffffffff);
    ft.dwHighDateTime = (DWORD)((UINT64)dt.UniversalTime >> 32);
    if (!FileTimeToSystemTime( &ft, &st )) return E_INVALIDARG;
    swprintf( buf, buf_len, L"%s, %02u %s %04u %02u:%02u:%02u GMT",
              days[st.wDayOfWeek % 7], st.wDay, months[(st.wMonth - 1) % 12],
              st.wYear, st.wHour, st.wMinute, st.wSecond );
    return S_OK;
}

BOOL http_parse_uint64( const WCHAR *str, UINT64 *out )
{
    UINT64 val = 0;
    const WCHAR *p = str;

    if (!str || !*str) return FALSE;
    while (*p)
    {
        UINT64 d;
        if (*p < '0' || *p > '9') return FALSE;
        d = (UINT64)(*p - '0');
        if (val > (UINT64_MAX - d) / 10) return FALSE;
        val = val * 10 + d;
        p++;
    }
    *out = val;
    return TRUE;
}

BOOL http_parse_uint32( const WCHAR *str, UINT32 *out )
{
    UINT64 v;
    if (!http_parse_uint64( str, &v ) || v > UINT32_MAX) return FALSE;
    *out = (UINT32)v;
    return TRUE;
}

BOOL http_parse_timespan_seconds( const WCHAR *str, TimeSpan *out )
{
    UINT64 secs;
    if (!http_parse_uint64( str, &secs )) return FALSE;
    if (secs > (UINT64)INT64_MAX / 10000000ULL) return FALSE;
    out->Duration = (INT64)(secs * 10000000ULL);
    return TRUE;
}

BOOL http_parse_quality( const WCHAR *str, DOUBLE *out )
{
    const WCHAR *p = str;
    double v;
    int frac = 0;

    if (!str || !*str) return FALSE;
    /* RFC 9110 §12.4.2: qvalue = ( "0" [ "." 0*3DIGIT ] ) / ( "1" [ "." 0*3("0") ] ) */
    if (*p == '0')
    {
        p++;
        if (*p == '.')
        {
            p++;
            while (*p >= '0' && *p <= '9' && frac < 3) { p++; frac++; }
        }
    }
    else if (*p == '1')
    {
        p++;
        if (*p == '.')
        {
            p++;
            while (*p == '0' && frac < 3) { p++; frac++; }
        }
    }
    else return FALSE;
    if (*p != 0) return FALSE;
    v = wcstod( str, NULL );
    if (!(v >= 0.0 && v <= 1.0)) return FALSE;
    *out = v;
    return TRUE;
}

static HRESULT format_wstring_to_hstring( const WCHAR *s, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( s ? s : L"", s ? wcslen( s ) : 0, out );
}

static BOOL needs_quoting( const WCHAR *s )
{
    const WCHAR *p;
    if (!s || !*s) return FALSE;
    for (p = s; *p; p++)
        if (!is_http_token_char( *p )) return TRUE;
    return FALSE;
}

static HRESULT append_wstr( WCHAR **buf, SIZE_T *len, SIZE_T *cap, const WCHAR *s, SIZE_T slen )
{
    if (slen >= SIZE_MAX - *len) return E_OUTOFMEMORY;
    if (*len + slen + 1 > *cap)
    {
        SIZE_T needed = *len + slen + 1;
        SIZE_T ncap = *cap ? *cap : 64;
        WCHAR *tmp;
        while (ncap < needed)
        {
            if (ncap > SIZE_MAX / 2) { ncap = needed; break; }
            ncap *= 2;
        }
        if (ncap > SIZE_MAX / sizeof(WCHAR) || !(tmp = realloc( *buf, ncap * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        *buf = tmp;
        *cap = ncap;
    }
    if (slen) memcpy( *buf + *len, s, slen * sizeof(WCHAR) );
    *len += slen;
    (*buf)[*len] = 0;
    return S_OK;
}

static HRESULT append_quoted( WCHAR **buf, SIZE_T *len, SIZE_T *cap, const WCHAR *s )
{
    const WCHAR *p;
    HRESULT hr;
    if (FAILED(hr = append_wstr( buf, len, cap, L"\"", 1 ))) return hr;
    for (p = s; *p; p++)
    {
        if (*p == '"' || *p == '\\')
            if (FAILED(hr = append_wstr( buf, len, cap, L"\\", 1 ))) return hr;
        if (FAILED(hr = append_wstr( buf, len, cap, p, 1 ))) return hr;
    }
    return append_wstr( buf, len, cap, L"\"", 1 );
}

/* Strip surrounding quotes if present, handling backslash escapes. */
static WCHAR *unquote_value( const WCHAR *s, const WCHAR *end )
{
    WCHAR *out, *d;
    const WCHAR *p;

    if (end - s >= 2 && s[0] == '"' && end[-1] == '"')
    {
        s++;
        end--;
        if (!(out = malloc( (SIZE_T)(end - s + 1) * sizeof(WCHAR) ))) return NULL;
        d = out;
        for (p = s; p < end; p++)
        {
            if (*p == '\\' && p + 1 < end) p++;
            *d++ = *p;
        }
        *d = 0;
        return out;
    }
    return wcsdup_len( s, (SIZE_T)(end - s) );
}

static HRESULT format_params( IVector_HttpNameValueHeaderValue *params, WCHAR **buf, SIZE_T *len, SIZE_T *cap )
{
    UINT32 count = 0, i;
    HRESULT hr;

    if (!params) return S_OK;
    IVector_HttpNameValueHeaderValue_get_Size( params, &count );
    for (i = 0; i < count; i++)
    {
        IHttpNameValueHeaderValue *nv = NULL;
        IStringable *str = NULL;
        HSTRING hs = NULL;
        if (FAILED(hr = IVector_HttpNameValueHeaderValue_GetAt( params, i, &nv ))) return hr;
        if (SUCCEEDED(hr = IHttpNameValueHeaderValue_QueryInterface( nv, &IID_IStringable, (void **)&str )))
        {
            hr = IStringable_ToString( str, &hs );
            IStringable_Release( str );
        }
        IHttpNameValueHeaderValue_Release( nv );
        if (FAILED(hr)) return hr;
        hr = append_wstr( buf, len, cap, L"; ", 2 );
        if (SUCCEEDED(hr))
        {
            UINT32 slen = 0;
            const WCHAR *raw = WindowsGetStringRawBuffer( hs, &slen );
            hr = append_wstr( buf, len, cap, raw, slen );
        }
        WindowsDeleteString( hs );
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

/* Parse semicolon-separated parameters (starting after or at ';') into params vector. */
static HRESULT parse_params( const WCHAR *p, const WCHAR *end, IVector_HttpNameValueHeaderValue *params )
{
    while (p < end)
    {
        const WCHAR *semi, *eq, *ns, *ne;
        BOOL in_quote = FALSE;
        IHttpNameValueHeaderValue *nv = NULL;
        HSTRING hname = NULL, hval = NULL;
        HRESULT hr;

        while (p < end && (*p == ' ' || *p == '\t' || *p == ';')) p++;
        if (p >= end) break;

        semi = p;
        while (semi < end)
        {
            if (*semi == '"' && (semi == p || semi[-1] != '\\')) in_quote = !in_quote;
            else if (*semi == ';' && !in_quote) break;
            semi++;
        }

        eq = wmemchr( p, '=', (SIZE_T)(semi - p) );
        if (eq)
        {
            const WCHAR *vs = eq + 1, *ve = semi;
            ns = p; ne = eq;
            http_trim_ows( &ns, &ne );
            http_trim_ows( &vs, &ve );
            if (!is_http_token( ns, (UINT32)(ne - ns) )) return E_INVALIDARG;
            {
                WCHAR *uv = unquote_value( vs, ve );
                if (!uv) return E_OUTOFMEMORY;
                hr = WindowsCreateString( ns, (UINT32)(ne - ns), &hname );
                if (SUCCEEDED(hr)) hr = WindowsCreateString( uv, wcslen( uv ), &hval );
                free( uv );
            }
        }
        else
        {
            ns = p; ne = semi;
            http_trim_ows( &ns, &ne );
            if (!is_http_token( ns, (UINT32)(ne - ns) )) return E_INVALIDARG;
            hr = WindowsCreateString( ns, (UINT32)(ne - ns), &hname );
            if (SUCCEEDED(hr)) hr = WindowsCreateString( L"", 0, &hval );
        }
        if (SUCCEEDED(hr)) hr = header_name_value_create( hname, hval, &nv );
        WindowsDeleteString( hname );
        WindowsDeleteString( hval );
        if (FAILED(hr)) return hr;
        hr = IVector_HttpNameValueHeaderValue_Append( params, nv );
        IHttpNameValueHeaderValue_Release( nv );
        if (FAILED(hr)) return hr;
        p = semi;
    }
    return S_OK;
}

static HRESULT format_param_pair( const WCHAR *name, const WCHAR *value, HSTRING *out )
{
    WCHAR *buf = NULL;
    SIZE_T len = 0, cap = 0;
    HRESULT hr;

    if (FAILED(hr = append_wstr( &buf, &len, &cap, name, wcslen( name ) ))) return hr;
    if (value && *value)
    {
        if (FAILED(hr = append_wstr( &buf, &len, &cap, L"=", 1 ))) { free( buf ); return hr; }
        if (needs_quoting( value )) hr = append_quoted( &buf, &len, &cap, value );
        else hr = append_wstr( &buf, &len, &cap, value, wcslen( value ) );
        if (FAILED(hr)) { free( buf ); return hr; }
    }
    hr = WindowsCreateString( buf, len, out );
    free( buf );
    return hr;
}

/* ---- Reusable IVector<HttpNameValueHeaderValue *> ---- */

struct nv_vec
{
    IVector_HttpNameValueHeaderValue IVector_HttpNameValueHeaderValue_iface;
    IVectorView_HttpNameValueHeaderValue IVectorView_HttpNameValueHeaderValue_iface;
    IIterable_HttpNameValueHeaderValue IIterable_HttpNameValueHeaderValue_iface;
    LONG ref;
    BOOL is_mutable;
    void (*on_change)( void *ctx );
    void *ctx;
    IHttpNameValueHeaderValue **items;
    UINT32 count;
    UINT32 cap;
};

struct nv_iter
{
    IIterator_HttpNameValueHeaderValue IIterator_HttpNameValueHeaderValue_iface;
    LONG ref;
    struct nv_vec *vec;
    UINT32 index;
};

static inline struct nv_vec *impl_from_nv_vec( IVector_HttpNameValueHeaderValue *iface )
{
    return CONTAINING_RECORD( iface, struct nv_vec, IVector_HttpNameValueHeaderValue_iface );
}

static HRESULT WINAPI nvvec_QueryInterface( IVector_HttpNameValueHeaderValue *iface, REFIID iid, void **out )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ))
        *out = impl->is_mutable ? (void *)&impl->IVector_HttpNameValueHeaderValue_iface
                                : (void *)&impl->IVectorView_HttpNameValueHeaderValue_iface;
    else if (IsEqualGUID( iid, &IID_IVector_HttpNameValueHeaderValue ) && impl->is_mutable)
        *out = &impl->IVector_HttpNameValueHeaderValue_iface;
    else if (IsEqualGUID( iid, &IID_IVectorView_HttpNameValueHeaderValue ) && !impl->is_mutable)
        *out = &impl->IVectorView_HttpNameValueHeaderValue_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_HttpNameValueHeaderValue ))
        *out = &impl->IIterable_HttpNameValueHeaderValue_iface;
    else
        return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI nvvec_AddRef( IVector_HttpNameValueHeaderValue *iface ) { return InterlockedIncrement( &impl_from_nv_vec( iface )->ref ); }
static ULONG WINAPI nvvec_Release( IVector_HttpNameValueHeaderValue *iface )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        UINT32 i;
        for (i = 0; i < impl->count; i++) IHttpNameValueHeaderValue_Release( impl->items[i] );
        free( impl->items );
        free( impl );
    }
    return ref;
}
static HRESULT WINAPI nvvec_GetIids( IVector_HttpNameValueHeaderValue *iface, ULONG *count, IID **iids )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    IID *list;
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = impl->is_mutable ? IID_IVector_HttpNameValueHeaderValue : IID_IVectorView_HttpNameValueHeaderValue;
    list[1] = IID_IIterable_HttpNameValueHeaderValue;
    *count = 2; *iids = list; return S_OK;
}
static HRESULT WINAPI nvvec_GetRuntimeClassName( IVector_HttpNameValueHeaderValue *iface, HSTRING *name )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    return impl->is_mutable
        ? create_hstring_literal( L"Windows.Foundation.Collections.IVector`1<Windows.Web.Http.Headers.HttpNameValueHeaderValue>", name )
        : create_hstring_literal( L"Windows.Foundation.Collections.IVectorView`1<Windows.Web.Http.Headers.HttpNameValueHeaderValue>", name );
}
static HRESULT WINAPI nvvec_GetTrustLevel( IVector_HttpNameValueHeaderValue *iface, TrustLevel *level ) { *level = BaseTrust; return S_OK; }
static HRESULT WINAPI nvvec_GetAt( IVector_HttpNameValueHeaderValue *iface, UINT32 idx, IHttpNameValueHeaderValue **item )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    if (!item) return E_POINTER;
    if (idx >= impl->count) { *item = NULL; return E_BOUNDS; }
    IHttpNameValueHeaderValue_AddRef( (*item = impl->items[idx]) );
    return S_OK;
}
static HRESULT WINAPI nvvec_get_Size( IVector_HttpNameValueHeaderValue *iface, UINT32 *size )
{
    if (!size) return E_POINTER;
    *size = impl_from_nv_vec( iface )->count;
    return S_OK;
}
static HRESULT nv_vec_new( BOOL is_mutable, IHttpNameValueHeaderValue **items, UINT32 count,
                           void (*on_change)( void * ), void *ctx, struct nv_vec **out );
static HRESULT WINAPI nvvec_GetView( IVector_HttpNameValueHeaderValue *iface, IVectorView_HttpNameValueHeaderValue **view )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    struct nv_vec *copy;
    HRESULT hr;
    if (!view) return E_POINTER;
    hr = nv_vec_new( FALSE, impl->items, impl->count, NULL, NULL, &copy );
    if (SUCCEEDED(hr)) *view = &copy->IVectorView_HttpNameValueHeaderValue_iface;
    return hr;
}
static HRESULT WINAPI nvvec_IndexOf( IVector_HttpNameValueHeaderValue *iface, IHttpNameValueHeaderValue *val, UINT32 *idx, boolean *found )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    UINT32 i;
    if (!idx || !found) return E_POINTER;
    *idx = 0; *found = FALSE;
    for (i = 0; i < impl->count; i++) if (impl->items[i] == val) { *idx = i; *found = TRUE; break; }
    return S_OK;
}
static HRESULT WINAPI nvvec_SetAt( IVector_HttpNameValueHeaderValue *iface, UINT32 idx, IHttpNameValueHeaderValue *item )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    if (idx >= impl->count) return E_BOUNDS;
    if (item) IHttpNameValueHeaderValue_AddRef( item );
    IHttpNameValueHeaderValue_Release( impl->items[idx] );
    impl->items[idx] = item;
    if (impl->on_change) impl->on_change( impl->ctx );
    return S_OK;
}
static HRESULT WINAPI nvvec_InsertAt( IVector_HttpNameValueHeaderValue *iface, UINT32 idx, IHttpNameValueHeaderValue *item )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    if (idx > impl->count) return E_BOUNDS;
    if (impl->count == impl->cap)
    {
        UINT32 ncap = impl->cap ? impl->cap * 2 : 4;
        IHttpNameValueHeaderValue **tmp = realloc( impl->items, ncap * sizeof(*tmp) );
        if (!tmp) return E_OUTOFMEMORY;
        impl->items = tmp; impl->cap = ncap;
    }
    if (idx < impl->count) memmove( impl->items + idx + 1, impl->items + idx, (impl->count - idx) * sizeof(*impl->items) );
    if (item) IHttpNameValueHeaderValue_AddRef( item );
    impl->items[idx] = item;
    impl->count++;
    if (impl->on_change) impl->on_change( impl->ctx );
    return S_OK;
}
static HRESULT WINAPI nvvec_RemoveAt( IVector_HttpNameValueHeaderValue *iface, UINT32 idx )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    if (idx >= impl->count) return E_BOUNDS;
    IHttpNameValueHeaderValue_Release( impl->items[idx] );
    if (idx + 1 < impl->count) memmove( impl->items + idx, impl->items + idx + 1, (impl->count - idx - 1) * sizeof(*impl->items) );
    impl->count--;
    if (impl->on_change) impl->on_change( impl->ctx );
    return S_OK;
}
static HRESULT WINAPI nvvec_Append( IVector_HttpNameValueHeaderValue *iface, IHttpNameValueHeaderValue *item )
{
    return nvvec_InsertAt( iface, impl_from_nv_vec( iface )->count, item );
}
static HRESULT WINAPI nvvec_RemoveAtEnd( IVector_HttpNameValueHeaderValue *iface )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    if (!impl->count) return E_BOUNDS;
    return nvvec_RemoveAt( iface, impl->count - 1 );
}
static HRESULT WINAPI nvvec_Clear( IVector_HttpNameValueHeaderValue *iface )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    UINT32 i;
    for (i = 0; i < impl->count; i++) IHttpNameValueHeaderValue_Release( impl->items[i] );
    impl->count = 0;
    if (impl->on_change) impl->on_change( impl->ctx );
    return S_OK;
}
static HRESULT WINAPI nvvec_GetMany( IVector_HttpNameValueHeaderValue *iface, UINT32 start, UINT32 cap,
                                     IHttpNameValueHeaderValue **items, UINT32 *actual )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    UINT32 n = 0;
    if (!actual) return E_POINTER;
    *actual = 0;
    if (start > impl->count) return E_BOUNDS;
    while (n < cap && start + n < impl->count)
    {
        IHttpNameValueHeaderValue_AddRef( (items[n] = impl->items[start + n]) );
        n++;
    }
    *actual = n;
    return S_OK;
}
static HRESULT WINAPI nvvec_ReplaceAll( IVector_HttpNameValueHeaderValue *iface, UINT32 count, IHttpNameValueHeaderValue **items )
{
    struct nv_vec *impl = impl_from_nv_vec( iface );
    UINT32 i;
    for (i = 0; i < impl->count; i++) IHttpNameValueHeaderValue_Release( impl->items[i] );
    impl->count = 0;
    if (count > impl->cap)
    {
        IHttpNameValueHeaderValue **tmp = realloc( impl->items, count * sizeof(*tmp) );
        if (!tmp) return E_OUTOFMEMORY;
        impl->items = tmp; impl->cap = count;
    }
    for (i = 0; i < count; i++)
    {
        if (items[i]) IHttpNameValueHeaderValue_AddRef( items[i] );
        impl->items[i] = items[i];
    }
    impl->count = count;
    if (impl->on_change) impl->on_change( impl->ctx );
    return S_OK;
}

static const IVector_HttpNameValueHeaderValueVtbl nvvec_vtbl =
{
    nvvec_QueryInterface, nvvec_AddRef, nvvec_Release,
    nvvec_GetIids, nvvec_GetRuntimeClassName, nvvec_GetTrustLevel,
    nvvec_GetAt, nvvec_get_Size, nvvec_GetView, nvvec_IndexOf,
    nvvec_SetAt, nvvec_InsertAt, nvvec_RemoveAt, nvvec_Append,
    nvvec_RemoveAtEnd, nvvec_Clear, nvvec_GetMany, nvvec_ReplaceAll,
};

DEFINE_IINSPECTABLE( nvview, IVectorView_HttpNameValueHeaderValue, struct nv_vec, IVector_HttpNameValueHeaderValue_iface )
static HRESULT WINAPI nvview_GetAt( IVectorView_HttpNameValueHeaderValue *iface, UINT32 i, IHttpNameValueHeaderValue **v )
{ return nvvec_GetAt( &impl_from_IVectorView_HttpNameValueHeaderValue( iface )->IVector_HttpNameValueHeaderValue_iface, i, v ); }
static HRESULT WINAPI nvview_get_Size( IVectorView_HttpNameValueHeaderValue *iface, UINT32 *s )
{ return nvvec_get_Size( &impl_from_IVectorView_HttpNameValueHeaderValue( iface )->IVector_HttpNameValueHeaderValue_iface, s ); }
static HRESULT WINAPI nvview_IndexOf( IVectorView_HttpNameValueHeaderValue *iface, IHttpNameValueHeaderValue *v, UINT32 *i, boolean *f )
{ return nvvec_IndexOf( &impl_from_IVectorView_HttpNameValueHeaderValue( iface )->IVector_HttpNameValueHeaderValue_iface, v, i, f ); }
static HRESULT WINAPI nvview_GetMany( IVectorView_HttpNameValueHeaderValue *iface, UINT32 s, UINT32 c, IHttpNameValueHeaderValue **it, UINT32 *a )
{ return nvvec_GetMany( &impl_from_IVectorView_HttpNameValueHeaderValue( iface )->IVector_HttpNameValueHeaderValue_iface, s, c, it, a ); }
static const IVectorView_HttpNameValueHeaderValueVtbl nvview_vtbl =
{
    nvview_QueryInterface, nvview_AddRef, nvview_Release,
    nvview_GetIids, nvview_GetRuntimeClassName, nvview_GetTrustLevel,
    nvview_GetAt, nvview_get_Size, nvview_IndexOf, nvview_GetMany,
};

static inline struct nv_iter *impl_from_nv_iter( IIterator_HttpNameValueHeaderValue *iface )
{ return CONTAINING_RECORD( iface, struct nv_iter, IIterator_HttpNameValueHeaderValue_iface ); }
static HRESULT WINAPI nviter_QueryInterface( IIterator_HttpNameValueHeaderValue *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_HttpNameValueHeaderValue ))
    { IIterator_HttpNameValueHeaderValue_AddRef( (*out = iface) ); return S_OK; }
    return E_NOINTERFACE;
}
static ULONG WINAPI nviter_AddRef( IIterator_HttpNameValueHeaderValue *iface ) { return InterlockedIncrement( &impl_from_nv_iter( iface )->ref ); }
static ULONG WINAPI nviter_Release( IIterator_HttpNameValueHeaderValue *iface )
{
    struct nv_iter *it = impl_from_nv_iter( iface );
    ULONG ref = InterlockedDecrement( &it->ref );
    if (!ref) { nvvec_Release( &it->vec->IVector_HttpNameValueHeaderValue_iface ); free( it ); }
    return ref;
}
static HRESULT WINAPI nviter_GetIids( IIterator_HttpNameValueHeaderValue *iface, ULONG *c, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( sizeof(*l) ))) return E_OUTOFMEMORY;
    *l = IID_IIterator_HttpNameValueHeaderValue; *c = 1; *iids = l; return S_OK;
}
static HRESULT WINAPI nviter_GetRuntimeClassName( IIterator_HttpNameValueHeaderValue *iface, HSTRING *n )
{ return create_hstring_literal( L"Windows.Foundation.Collections.IIterator`1<Windows.Web.Http.Headers.HttpNameValueHeaderValue>", n ); }
static HRESULT WINAPI nviter_GetTrustLevel( IIterator_HttpNameValueHeaderValue *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI nviter_get_Current( IIterator_HttpNameValueHeaderValue *iface, IHttpNameValueHeaderValue **v )
{ struct nv_iter *it = impl_from_nv_iter( iface ); return nvvec_GetAt( &it->vec->IVector_HttpNameValueHeaderValue_iface, it->index, v ); }
static HRESULT WINAPI nviter_get_HasCurrent( IIterator_HttpNameValueHeaderValue *iface, boolean *v )
{ struct nv_iter *it = impl_from_nv_iter( iface ); *v = it->index < it->vec->count; return S_OK; }
static HRESULT WINAPI nviter_MoveNext( IIterator_HttpNameValueHeaderValue *iface, boolean *v )
{ struct nv_iter *it = impl_from_nv_iter( iface ); if (it->index < it->vec->count) it->index++; *v = it->index < it->vec->count; return S_OK; }
static HRESULT WINAPI nviter_GetMany( IIterator_HttpNameValueHeaderValue *iface, UINT32 cap, IHttpNameValueHeaderValue **items, UINT32 *actual )
{
    struct nv_iter *it = impl_from_nv_iter( iface );
    HRESULT hr = nvvec_GetMany( &it->vec->IVector_HttpNameValueHeaderValue_iface, it->index, cap, items, actual );
    if (SUCCEEDED(hr)) it->index += *actual;
    return hr;
}
static const IIterator_HttpNameValueHeaderValueVtbl nviter_vtbl =
{
    nviter_QueryInterface, nviter_AddRef, nviter_Release,
    nviter_GetIids, nviter_GetRuntimeClassName, nviter_GetTrustLevel,
    nviter_get_Current, nviter_get_HasCurrent, nviter_MoveNext, nviter_GetMany,
};

DEFINE_IINSPECTABLE( nviterable, IIterable_HttpNameValueHeaderValue, struct nv_vec, IVector_HttpNameValueHeaderValue_iface )
static HRESULT WINAPI nviterable_First( IIterable_HttpNameValueHeaderValue *iface, IIterator_HttpNameValueHeaderValue **first )
{
    struct nv_vec *impl = impl_from_IIterable_HttpNameValueHeaderValue( iface );
    struct nv_iter *it;
    if (!first) return E_POINTER;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_HttpNameValueHeaderValue_iface.lpVtbl = &nviter_vtbl;
    it->ref = 1; it->vec = impl; nvvec_AddRef( &impl->IVector_HttpNameValueHeaderValue_iface );
    *first = &it->IIterator_HttpNameValueHeaderValue_iface;
    return S_OK;
}
static const IIterable_HttpNameValueHeaderValueVtbl nviterable_vtbl =
{
    nviterable_QueryInterface, nviterable_AddRef, nviterable_Release,
    nviterable_GetIids, nviterable_GetRuntimeClassName, nviterable_GetTrustLevel,
    nviterable_First,
};

static HRESULT nv_vec_new( BOOL is_mutable, IHttpNameValueHeaderValue **items, UINT32 count,
                           void (*on_change)( void * ), void *ctx, struct nv_vec **out )
{
    struct nv_vec *impl;
    UINT32 i;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVector_HttpNameValueHeaderValue_iface.lpVtbl = &nvvec_vtbl;
    impl->IVectorView_HttpNameValueHeaderValue_iface.lpVtbl = &nvview_vtbl;
    impl->IIterable_HttpNameValueHeaderValue_iface.lpVtbl = &nviterable_vtbl;
    impl->ref = 1;
    impl->is_mutable = is_mutable;
    impl->on_change = on_change;
    impl->ctx = ctx;
    if (count)
    {
        if (!(impl->items = malloc( count * sizeof(*items) ))) { free( impl ); return E_OUTOFMEMORY; }
        for (i = 0; i < count; i++) { IHttpNameValueHeaderValue_AddRef( (impl->items[i] = items[i]) ); }
        impl->count = impl->cap = count;
    }
    *out = impl;
    return S_OK;
}

HRESULT header_name_value_vector_create( void (*on_change)( void *ctx ), void *ctx,
                                         IVector_HttpNameValueHeaderValue **out )
{
    struct nv_vec *impl;
    HRESULT hr = nv_vec_new( TRUE, NULL, 0, on_change, ctx, &impl );
    if (SUCCEEDED(hr)) *out = &impl->IVector_HttpNameValueHeaderValue_iface;
    return hr;
}

static HRESULT find_param( IVector_HttpNameValueHeaderValue *params, const WCHAR *name, WCHAR **out_val )
{
    UINT32 count = 0, i;
    *out_val = NULL;
    IVector_HttpNameValueHeaderValue_get_Size( params, &count );
    for (i = 0; i < count; i++)
    {
        IHttpNameValueHeaderValue *nv = NULL;
        HSTRING hn = NULL, hv = NULL;
        const WCHAR *rn;
        if (FAILED(IVector_HttpNameValueHeaderValue_GetAt( params, i, &nv ))) continue;
        IHttpNameValueHeaderValue_get_Name( nv, &hn );
        rn = WindowsGetStringRawBuffer( hn, NULL );
        if (rn && !wcsicmp( rn, name ))
        {
            IHttpNameValueHeaderValue_get_Value( nv, &hv );
            wcsdup_hstring( hv, out_val );
            WindowsDeleteString( hv );
            WindowsDeleteString( hn );
            IHttpNameValueHeaderValue_Release( nv );
            return S_OK;
        }
        WindowsDeleteString( hn );
        IHttpNameValueHeaderValue_Release( nv );
    }
    return S_OK;
}

static HRESULT set_param( IVector_HttpNameValueHeaderValue *params, const WCHAR *name, const WCHAR *val )
{
    UINT32 count = 0, i;
    HSTRING hname, hval;
    IHttpNameValueHeaderValue *nv = NULL;
    HRESULT hr;

    IVector_HttpNameValueHeaderValue_get_Size( params, &count );
    for (i = 0; i < count; i++)
    {
        HSTRING hn = NULL;
        const WCHAR *rn;
        BOOL match;
        if (FAILED(IVector_HttpNameValueHeaderValue_GetAt( params, i, &nv ))) continue;
        IHttpNameValueHeaderValue_get_Name( nv, &hn );
        rn = WindowsGetStringRawBuffer( hn, NULL );
        match = rn && !wcsicmp( rn, name );
        WindowsDeleteString( hn );
        if (match)
        {
            if (!val || !*val)
            {
                IHttpNameValueHeaderValue_Release( nv );
                return IVector_HttpNameValueHeaderValue_RemoveAt( params, i );
            }
            hr = WindowsCreateString( val, wcslen( val ), &hval );
            if (SUCCEEDED(hr)) hr = IHttpNameValueHeaderValue_put_Value( nv, hval );
            WindowsDeleteString( hval );
            IHttpNameValueHeaderValue_Release( nv );
            return hr;
        }
        IHttpNameValueHeaderValue_Release( nv );
    }
    if (!val || !*val) return S_OK;
    if (FAILED(hr = WindowsCreateString( name, wcslen( name ), &hname ))) return hr;
    if (FAILED(hr = WindowsCreateString( val, wcslen( val ), &hval ))) { WindowsDeleteString( hname ); return hr; }
    hr = header_name_value_create( hname, hval, &nv );
    WindowsDeleteString( hname );
    WindowsDeleteString( hval );
    if (FAILED(hr)) return hr;
    hr = IVector_HttpNameValueHeaderValue_Append( params, nv );
    IHttpNameValueHeaderValue_Release( nv );
    return hr;
}

/* ---- Macro for boilerplate IUnknown + IInspectable + IStringable on header values ---- */

#define DEFINE_HVAL_COMMON_( pfx, iface_type, iface_mem, struct_type, class_name_str, destroy_body, tostring_fn ) \
static inline struct_type *impl_from_##pfx( iface_type *iface )                                        \
{ return CONTAINING_RECORD( iface, struct_type, iface_mem ); }                                         \
static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )                \
{                                                                                                      \
    struct_type *impl = impl_from_##pfx( iface );                                                      \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||                  \
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_##iface_type ))                \
        *out = &impl->iface_mem;                                                                       \
    else if (IsEqualGUID( iid, &IID_IStringable ))                                                     \
        *out = &impl->IStringable_iface;                                                               \
    else                                                                                               \
        return E_NOINTERFACE;                                                                          \
    IInspectable_AddRef( (IInspectable *)*out );                                                       \
    return S_OK;                                                                                       \
}                                                                                                      \
static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                                  \
{ return InterlockedIncrement( &impl_from_##pfx( iface )->ref ); }                                     \
static ULONG WINAPI pfx##_Release( iface_type *iface )                                                 \
{                                                                                                      \
    struct_type *impl = impl_from_##pfx( iface );                                                      \
    ULONG ref = InterlockedDecrement( &impl->ref );                                                    \
    if (!ref) { destroy_body free( impl ); }                                                           \
    return ref;                                                                                        \
}                                                                                                      \
static HRESULT WINAPI pfx##_GetIids( iface_type *iface, ULONG *count, IID **iids )                     \
{                                                                                                      \
    IID *list;                                                                                         \
    if (!count || !iids) return E_POINTER;                                                             \
    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;                           \
    list[0] = IID_##iface_type; list[1] = IID_IStringable;                                             \
    *count = 2; *iids = list; return S_OK;                                                             \
}                                                                                                      \
static HRESULT WINAPI pfx##_GetRuntimeClassName( iface_type *iface, HSTRING *name )                    \
{ return create_hstring_literal( class_name_str, name ); }                                             \
static HRESULT WINAPI pfx##_GetTrustLevel( iface_type *iface, TrustLevel *level )                      \
{ *level = BaseTrust; return S_OK; }                                                                   \
DEFINE_IINSPECTABLE_( pfx##_str, IStringable, struct_type, impl_from_##pfx##_str, IStringable_iface, &impl->iface_mem ) \
static HRESULT WINAPI pfx##_str_ToString( IStringable *iface, HSTRING *value )                         \
{ return tostring_fn( impl_from_##pfx##_str( iface ), value ); }                                       \
static const IStringableVtbl pfx##_str_vtbl =                                                          \
{                                                                                                      \
    pfx##_str_QueryInterface, pfx##_str_AddRef, pfx##_str_Release,                                     \
    pfx##_str_GetIids, pfx##_str_GetRuntimeClassName, pfx##_str_GetTrustLevel,                         \
    pfx##_str_ToString,                                                                                \
};

#define DEFINE_HVAL_COMMON( pfx, iface_type, struct_type, class_name_str, destroy_body, tostring_fn )  \
    DEFINE_HVAL_COMMON_( pfx, iface_type, iface_type##_iface, struct_type, class_name_str, destroy_body, tostring_fn )

#define DEFINE_HVAL_STATICS( pfx, statics_iface, iface_type, class_str, factory_var, parse_fn, factory_iface, f_entry ) \
static HRESULT WINAPI pfx##_stat_Parse( statics_iface *iface, HSTRING input, iface_type **result )     \
{ if (!result) return E_POINTER; return parse_fn( input, result ); }                                   \
static HRESULT WINAPI pfx##_stat_TryParse( statics_iface *iface, HSTRING input, iface_type **val, boolean *ok ) \
{                                                                                                      \
    HRESULT hr;                                                                                        \
    if (!val || !ok) return E_POINTER;                                                                 \
    *val = NULL; *ok = FALSE;                                                                          \
    hr = parse_fn( input, val );                                                                       \
    if (SUCCEEDED(hr)) *ok = TRUE;                                                                     \
    return S_OK;                                                                                       \
}                                                                                                      \
DEFINE_STATICS_IINSPECTABLE( pfx##_stat, statics_iface )                                               \
static const statics_iface##Vtbl pfx##_stat_vtbl =                                                     \
{                                                                                                      \
    pfx##_stat_QueryInterface, pfx##_stat_AddRef, pfx##_stat_Release,                                  \
    pfx##_stat_GetIids, pfx##_stat_GetRuntimeClassName, pfx##_stat_GetTrustLevel,                      \
    pfx##_stat_Parse, pfx##_stat_TryParse,                                                             \
};

/* ---- 1. HttpConnectionOptionHeaderValue & HttpContentCodingHeaderValue ---- */

#define DEFINE_TOKEN_VALUE( pfx, iface_type, f_iface, s_iface, class_str, factory_var, create_fn, parse_fn ) \
struct pfx##_obj { iface_type iface_type##_iface; IStringable IStringable_iface; LONG ref; WCHAR *token; }; \
static HRESULT pfx##_tostring( struct pfx##_obj *impl, HSTRING *out )                                  \
{ return format_wstring_to_hstring( impl->token, out ); }                                              \
DEFINE_HVAL_COMMON_( pfx, iface_type, iface_type##_iface, struct pfx##_obj, class_str, { free( impl->token ); }, pfx##_tostring ) \
static HRESULT WINAPI pfx##_get_Token( iface_type *iface, HSTRING *value )                             \
{ return format_wstring_to_hstring( impl_from_##pfx( iface )->token, value ); }                        \
static const iface_type##Vtbl pfx##_vtbl =                                                             \
{ pfx##_QueryInterface, pfx##_AddRef, pfx##_Release, pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel, pfx##_get_Token }; \
HRESULT create_fn( HSTRING token, iface_type **out )                                                   \
{                                                                                                      \
    struct pfx##_obj *impl;                                                                            \
    WCHAR *t;                                                                                          \
    const WCHAR *s, *e;                                                                                \
    HRESULT hr;                                                                                        \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (FAILED(hr = wcsdup_hstring( token, &t ))) return hr;                                           \
    s = t; e = t + wcslen( t ); http_trim_ows( &s, &e );                                               \
    if (!is_http_token( s, (UINT32)(e - s) )) { free( t ); return E_INVALIDARG; }                      \
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( t ); return E_OUTOFMEMORY; }                     \
    impl->iface_type##_iface.lpVtbl = &pfx##_vtbl; impl->IStringable_iface.lpVtbl = &pfx##_str_vtbl;   \
    impl->ref = 1; impl->token = wcsdup_len( s, (SIZE_T)(e - s) ); free( t );                          \
    if (!impl->token) { free( impl ); return E_OUTOFMEMORY; }                                          \
    *out = &impl->iface_type##_iface; return S_OK;                                                     \
}                                                                                                      \
HRESULT parse_fn( HSTRING input, iface_type **out ) { return create_fn( input, out ); }                \
static HRESULT WINAPI pfx##_fac_Create( f_iface *iface, HSTRING tok, iface_type **val )                \
{ return create_fn( tok, val ); }                                                                      \
DEFINE_STATICS_IINSPECTABLE( pfx##_fac, f_iface )                                                      \
static const f_iface##Vtbl pfx##_fac_vtbl =                                                            \
{ pfx##_fac_QueryInterface, pfx##_fac_AddRef, pfx##_fac_Release, pfx##_fac_GetIids, pfx##_fac_GetRuntimeClassName, pfx##_fac_GetTrustLevel, pfx##_fac_Create }; \
DEFINE_HVAL_STATICS( pfx, s_iface, iface_type, class_str, factory_var, parse_fn, f_iface, 0 )          \
static struct static_factory pfx##_sf =                                                                \
{ { &static_factory_vtbl }, 1, class_str, NULL, 2,                                                     \
  { { &IID_##f_iface, { &pfx##_fac_vtbl, &pfx##_sf } }, { &IID_##s_iface, { &pfx##_stat_vtbl, &pfx##_sf } } } }; \
IActivationFactory *factory_var = &pfx##_sf.IActivationFactory_iface;

DEFINE_TOKEN_VALUE( connopt, IHttpConnectionOptionHeaderValue, IHttpConnectionOptionHeaderValueFactory,
                    IHttpConnectionOptionHeaderValueStatics,
                    RuntimeClass_Windows_Web_Http_Headers_HttpConnectionOptionHeaderValue,
                    http_connection_option_value_factory,
                    header_connection_option_create, header_connection_option_parse )

DEFINE_TOKEN_VALUE( ccoding, IHttpContentCodingHeaderValue, IHttpContentCodingHeaderValueFactory,
                    IHttpContentCodingHeaderValueStatics,
                    RuntimeClass_Windows_Web_Http_Headers_HttpContentCodingHeaderValue,
                    http_content_coding_value_factory,
                    header_content_coding_create, header_content_coding_parse )

/* ---- 2. Token with Quality (ContentCodingWithQuality, LanguageRangeWithQuality) ---- */

#define DEFINE_QUALITY_VALUE( pfx, iface_type, f_iface, s_iface, class_str, factory_var, create_fn, parse_fn, allow_star ) \
struct pfx##_obj { iface_type iface_type##_iface; IStringable IStringable_iface; LONG ref; WCHAR *val; BOOL has_q; DOUBLE q; }; \
static HRESULT pfx##_tostring( struct pfx##_obj *impl, HSTRING *out )                                  \
{                                                                                                      \
    WCHAR buf[64];                                                                                     \
    if (!impl->has_q) return format_wstring_to_hstring( impl->val, out );                              \
    swprintf( buf, ARRAY_SIZE(buf), L"%s; q=%.3g", impl->val, impl->q );                               \
    return format_wstring_to_hstring( buf, out );                                                      \
}                                                                                                      \
DEFINE_HVAL_COMMON_( pfx, iface_type, iface_type##_iface, struct pfx##_obj, class_str, { free( impl->val ); }, pfx##_tostring ) \
static HRESULT WINAPI pfx##_get_Value( iface_type *iface, HSTRING *value )                             \
{ return format_wstring_to_hstring( impl_from_##pfx( iface )->val, value ); }                          \
static HRESULT WINAPI pfx##_get_Quality( iface_type *iface, IReference_DOUBLE **value )                \
{                                                                                                      \
    struct pfx##_obj *impl = impl_from_##pfx( iface );                                                 \
    if (!value) return E_POINTER;                                                                      \
    *value = NULL;                                                                                     \
    return impl->has_q ? box_double( impl->q, value ) : S_OK;                                          \
}                                                                                                      \
static const iface_type##Vtbl pfx##_vtbl =                                                             \
{ pfx##_QueryInterface, pfx##_AddRef, pfx##_Release, pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel, pfx##_get_Value, pfx##_get_Quality }; \
HRESULT create_fn( HSTRING val, BOOL has_q, DOUBLE q, iface_type **out )                               \
{                                                                                                      \
    struct pfx##_obj *impl;                                                                            \
    WCHAR *t;                                                                                          \
    const WCHAR *s, *e;                                                                                \
    HRESULT hr;                                                                                        \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (has_q && !(q >= 0.0 && q <= 1.0)) return E_INVALIDARG;                                            \
    if (FAILED(hr = wcsdup_hstring( val, &t ))) return hr;                                             \
    s = t; e = t + wcslen( t ); http_trim_ows( &s, &e );                                               \
    if (!(allow_star && e - s == 1 && *s == '*') && !is_http_token( s, (UINT32)(e - s) ))              \
    { free( t ); return E_INVALIDARG; }                                                                \
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( t ); return E_OUTOFMEMORY; }                     \
    impl->iface_type##_iface.lpVtbl = &pfx##_vtbl; impl->IStringable_iface.lpVtbl = &pfx##_str_vtbl;   \
    impl->ref = 1; impl->val = wcsdup_len( s, (SIZE_T)(e - s) ); impl->has_q = has_q; impl->q = q;     \
    free( t );                                                                                         \
    if (!impl->val) { free( impl ); return E_OUTOFMEMORY; }                                            \
    *out = &impl->iface_type##_iface; return S_OK;                                                     \
}                                                                                                      \
HRESULT parse_fn( HSTRING input, iface_type **out )                                                    \
{                                                                                                      \
    WCHAR *raw, *tok = NULL;                                                                           \
    const WCHAR *s, *e, *semi;                                                                         \
    BOOL has_q = FALSE; DOUBLE q = 0.0;                                                                \
    HSTRING htok; HRESULT hr;                                                                          \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;                                         \
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );                                         \
    semi = wmemchr( s, ';', (SIZE_T)(e - s) );                                                         \
    if (semi)                                                                                          \
    {                                                                                                  \
        const WCHAR *te = semi, *ps = semi + 1, *eq;                                                   \
        http_trim_ows( &s, &te );                                                                      \
        tok = wcsdup_len( s, (SIZE_T)(te - s) );                                                       \
        http_trim_ows( &ps, &e );                                                                      \
        eq = wmemchr( ps, '=', (SIZE_T)(e - ps) );                                                     \
        if (!eq) { free( tok ); free( raw ); return E_INVALIDARG; }                                    \
        {                                                                                              \
            const WCHAR *ns = ps, *ne = eq, *vs = eq + 1, *ve = e;                                     \
            WCHAR *qstr;                                                                               \
            http_trim_ows( &ns, &ne ); http_trim_ows( &vs, &ve );                                      \
            if (ne - ns != 1 || towlower( *ns ) != 'q') { free( tok ); free( raw ); return E_INVALIDARG; } \
            qstr = wcsdup_len( vs, (SIZE_T)(ve - vs) );                                                \
            if (!qstr || !http_parse_quality( qstr, &q )) { free( qstr ); free( tok ); free( raw ); return E_INVALIDARG; } \
            free( qstr ); has_q = TRUE;                                                                \
        }                                                                                              \
    }                                                                                                  \
    else tok = wcsdup_len( s, (SIZE_T)(e - s) );                                                       \
    free( raw );                                                                                       \
    if (!tok) return E_OUTOFMEMORY;                                                                    \
    hr = WindowsCreateString( tok, wcslen( tok ), &htok );                                             \
    free( tok );                                                                                       \
    if (SUCCEEDED(hr)) { hr = create_fn( htok, has_q, q, out ); WindowsDeleteString( htok ); }         \
    return hr;                                                                                         \
}                                                                                                      \
static HRESULT WINAPI pfx##_fac_Create( f_iface *iface, HSTRING val, iface_type **out )                \
{ return create_fn( val, FALSE, 0.0, out ); }                                                          \
static HRESULT WINAPI pfx##_fac_CreateQ( f_iface *iface, HSTRING val, DOUBLE q, iface_type **out )     \
{ return create_fn( val, TRUE, q, out ); }                                                             \
DEFINE_STATICS_IINSPECTABLE( pfx##_fac, f_iface )                                                      \
static const f_iface##Vtbl pfx##_fac_vtbl =                                                            \
{ pfx##_fac_QueryInterface, pfx##_fac_AddRef, pfx##_fac_Release, pfx##_fac_GetIids, pfx##_fac_GetRuntimeClassName, pfx##_fac_GetTrustLevel, pfx##_fac_Create, pfx##_fac_CreateQ }; \
DEFINE_HVAL_STATICS( pfx, s_iface, iface_type, class_str, factory_var, parse_fn, f_iface, 0 )          \
static struct static_factory pfx##_sf =                                                                \
{ { &static_factory_vtbl }, 1, class_str, NULL, 2,                                                     \
  { { &IID_##f_iface, { &pfx##_fac_vtbl, &pfx##_sf } }, { &IID_##s_iface, { &pfx##_stat_vtbl, &pfx##_sf } } } }; \
IActivationFactory *factory_var = &pfx##_sf.IActivationFactory_iface;

DEFINE_QUALITY_VALUE( ccodingq, IHttpContentCodingWithQualityHeaderValue,
                      IHttpContentCodingWithQualityHeaderValueFactory,
                      IHttpContentCodingWithQualityHeaderValueStatics,
                      RuntimeClass_Windows_Web_Http_Headers_HttpContentCodingWithQualityHeaderValue,
                      http_content_coding_q_value_factory,
                      header_content_coding_q_create, header_content_coding_q_parse, TRUE )

DEFINE_QUALITY_VALUE( langq, IHttpLanguageRangeWithQualityHeaderValue,
                      IHttpLanguageRangeWithQualityHeaderValueFactory,
                      IHttpLanguageRangeWithQualityHeaderValueStatics,
                      RuntimeClass_Windows_Web_Http_Headers_HttpLanguageRangeWithQualityHeaderValue,
                      http_lang_range_q_value_factory,
                      header_lang_range_q_create, header_lang_range_q_parse, TRUE )

/* ---- 3. HttpNameValueHeaderValue & HttpCookiePairHeaderValue ---- */

#define DEFINE_NV_VALUE( pfx, iface_type, f_iface, s_iface, class_str, factory_var, create_fn, parse_fn ) \
struct pfx##_obj { iface_type iface_type##_iface; IStringable IStringable_iface; LONG ref; WCHAR *name; WCHAR *value; }; \
static HRESULT pfx##_tostring( struct pfx##_obj *impl, HSTRING *out )                                  \
{ return format_param_pair( impl->name, impl->value, out ); }                                          \
DEFINE_HVAL_COMMON_( pfx, iface_type, iface_type##_iface, struct pfx##_obj, class_str, { free( impl->name ); free( impl->value ); }, pfx##_tostring ) \
static HRESULT WINAPI pfx##_get_Name( iface_type *iface, HSTRING *val )                                \
{ return format_wstring_to_hstring( impl_from_##pfx( iface )->name, val ); }                           \
static HRESULT WINAPI pfx##_get_Value( iface_type *iface, HSTRING *val )                               \
{ return format_wstring_to_hstring( impl_from_##pfx( iface )->value, val ); }                          \
static HRESULT WINAPI pfx##_put_Value( iface_type *iface, HSTRING val )                                \
{                                                                                                      \
    struct pfx##_obj *impl = impl_from_##pfx( iface );                                                 \
    WCHAR *copy; HRESULT hr;                                                                           \
    if (FAILED(hr = wcsdup_hstring( val, &copy ))) return hr;                                          \
    if (!is_valid_header_value( copy, wcslen( copy ) )) { free( copy ); return E_INVALIDARG; }         \
    free( impl->value ); impl->value = copy; return S_OK;                                              \
}                                                                                                      \
static const iface_type##Vtbl pfx##_vtbl =                                                             \
{ pfx##_QueryInterface, pfx##_AddRef, pfx##_Release, pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel, pfx##_get_Name, pfx##_get_Value, pfx##_put_Value }; \
HRESULT create_fn( HSTRING name, HSTRING value, iface_type **out )                                     \
{                                                                                                      \
    struct pfx##_obj *impl; WCHAR *n, *v; HRESULT hr;                                                  \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (FAILED(hr = wcsdup_hstring( name, &n ))) return hr;                                            \
    if (!is_http_token( n, wcslen( n ) )) { free( n ); return E_INVALIDARG; }                          \
    if (FAILED(hr = wcsdup_hstring( value, &v ))) { free( n ); return hr; }                            \
    if (!is_valid_header_value( v, wcslen( v ) )) { free( n ); free( v ); return E_INVALIDARG; }       \
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( n ); free( v ); return E_OUTOFMEMORY; }          \
    impl->iface_type##_iface.lpVtbl = &pfx##_vtbl; impl->IStringable_iface.lpVtbl = &pfx##_str_vtbl;   \
    impl->ref = 1; impl->name = n; impl->value = v;                                                    \
    *out = &impl->iface_type##_iface; return S_OK;                                                     \
}                                                                                                      \
HRESULT parse_fn( HSTRING input, iface_type **out )                                                    \
{                                                                                                      \
    WCHAR *raw; const WCHAR *s, *e, *eq; HSTRING hn, hv; HRESULT hr;                                   \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;                                         \
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );                                         \
    eq = wmemchr( s, '=', (SIZE_T)(e - s) );                                                           \
    if (eq)                                                                                            \
    {                                                                                                  \
        const WCHAR *ne = eq, *vs = eq + 1;                                                            \
        WCHAR *uv;                                                                                     \
        http_trim_ows( &s, &ne ); http_trim_ows( &vs, &e );                                            \
        uv = unquote_value( vs, e );                                                                   \
        hr = WindowsCreateString( s, (UINT32)(ne - s), &hn );                                          \
        if (SUCCEEDED(hr) && uv) hr = WindowsCreateString( uv, wcslen( uv ), &hv );                    \
        else if (!uv) hr = E_OUTOFMEMORY;                                                              \
        free( uv );                                                                                    \
    }                                                                                                  \
    else                                                                                               \
    {                                                                                                  \
        hr = WindowsCreateString( s, (UINT32)(e - s), &hn );                                           \
        if (SUCCEEDED(hr)) hr = WindowsCreateString( L"", 0, &hv );                                    \
    }                                                                                                  \
    free( raw );                                                                                       \
    if (SUCCEEDED(hr)) { hr = create_fn( hn, hv, out ); WindowsDeleteString( hv ); }                   \
    WindowsDeleteString( hn );                                                                         \
    return hr;                                                                                         \
}                                                                                                      \
static HRESULT WINAPI pfx##_fac_Create( f_iface *iface, HSTRING n, iface_type **val )                  \
{ return create_fn( n, NULL, val ); }                                                                  \
static HRESULT WINAPI pfx##_fac_CreateV( f_iface *iface, HSTRING n, HSTRING v, iface_type **val )      \
{ return create_fn( n, v, val ); }                                                                     \
DEFINE_STATICS_IINSPECTABLE( pfx##_fac, f_iface )                                                      \
static const f_iface##Vtbl pfx##_fac_vtbl =                                                            \
{ pfx##_fac_QueryInterface, pfx##_fac_AddRef, pfx##_fac_Release, pfx##_fac_GetIids, pfx##_fac_GetRuntimeClassName, pfx##_fac_GetTrustLevel, pfx##_fac_Create, pfx##_fac_CreateV }; \
DEFINE_HVAL_STATICS( pfx, s_iface, iface_type, class_str, factory_var, parse_fn, f_iface, 0 )          \
static struct static_factory pfx##_sf =                                                                \
{ { &static_factory_vtbl }, 1, class_str, NULL, 2,                                                     \
  { { &IID_##f_iface, { &pfx##_fac_vtbl, &pfx##_sf } }, { &IID_##s_iface, { &pfx##_stat_vtbl, &pfx##_sf } } } }; \
IActivationFactory *factory_var = &pfx##_sf.IActivationFactory_iface;

DEFINE_NV_VALUE( nvval, IHttpNameValueHeaderValue, IHttpNameValueHeaderValueFactory,
                 IHttpNameValueHeaderValueStatics,
                 RuntimeClass_Windows_Web_Http_Headers_HttpNameValueHeaderValue,
                 http_name_value_value_factory,
                 header_name_value_create, header_name_value_parse )

DEFINE_NV_VALUE( cpair, IHttpCookiePairHeaderValue, IHttpCookiePairHeaderValueFactory,
                 IHttpCookiePairHeaderValueStatics,
                 RuntimeClass_Windows_Web_Http_Headers_HttpCookiePairHeaderValue,
                 http_cookie_pair_value_factory,
                 header_cookie_pair_create, header_cookie_pair_parse )

/* ---- 4. HttpCredentialsHeaderValue & HttpChallengeHeaderValue ---- */

#define DEFINE_AUTH_VALUE( pfx, iface_type, f_iface, s_iface, class_str, factory_var, create_fn, parse_fn ) \
struct pfx##_obj { iface_type iface_type##_iface; IStringable IStringable_iface; LONG ref; WCHAR *scheme; WCHAR *token; IVector_HttpNameValueHeaderValue *params; }; \
static HRESULT pfx##_tostring( struct pfx##_obj *impl, HSTRING *out )                                  \
{                                                                                                      \
    WCHAR *buf = NULL; SIZE_T len = 0, cap = 0; UINT32 pcount = 0, i; HRESULT hr;                      \
    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->scheme, wcslen( impl->scheme ) ))) return hr; \
    if (impl->token && *impl->token)                                                                   \
    {                                                                                                  \
        if (FAILED(hr = append_wstr( &buf, &len, &cap, L" ", 1 )) ||                                   \
            FAILED(hr = append_wstr( &buf, &len, &cap, impl->token, wcslen( impl->token ) )))          \
        { free( buf ); return hr; }                                                                    \
    }                                                                                                  \
    else if (impl->params)                                                                             \
    {                                                                                                  \
        IVector_HttpNameValueHeaderValue_get_Size( impl->params, &pcount );                            \
        for (i = 0; i < pcount; i++)                                                                   \
        {                                                                                              \
            IHttpNameValueHeaderValue *nv = NULL; IStringable *st = NULL; HSTRING hs = NULL;           \
            if (FAILED(hr = IVector_HttpNameValueHeaderValue_GetAt( impl->params, i, &nv ))) { free( buf ); return hr; } \
            if (SUCCEEDED(hr = IHttpNameValueHeaderValue_QueryInterface( nv, &IID_IStringable, (void **)&st ))) \
            { hr = IStringable_ToString( st, &hs ); IStringable_Release( st ); }                       \
            IHttpNameValueHeaderValue_Release( nv );                                                   \
            if (SUCCEEDED(hr)) hr = append_wstr( &buf, &len, &cap, i ? L", " : L" ", i ? 2 : 1 );      \
            if (SUCCEEDED(hr)) { UINT32 sl = 0; const WCHAR *rw = WindowsGetStringRawBuffer( hs, &sl ); hr = append_wstr( &buf, &len, &cap, rw, sl ); } \
            WindowsDeleteString( hs );                                                                 \
            if (FAILED(hr)) { free( buf ); return hr; }                                                \
        }                                                                                              \
    }                                                                                                  \
    hr = WindowsCreateString( buf, len, out ); free( buf ); return hr;                                 \
}                                                                                                      \
DEFINE_HVAL_COMMON_( pfx, iface_type, iface_type##_iface, struct pfx##_obj, class_str, { free( impl->scheme ); free( impl->token ); if (impl->params) IVector_HttpNameValueHeaderValue_Release( impl->params ); }, pfx##_tostring ) \
static HRESULT WINAPI pfx##_get_Parameters( iface_type *iface, IVector_HttpNameValueHeaderValue **v )  \
{ if (!v) return E_POINTER; IVector_HttpNameValueHeaderValue_AddRef( (*v = impl_from_##pfx( iface )->params) ); return S_OK; } \
static HRESULT WINAPI pfx##_get_Scheme( iface_type *iface, HSTRING *v )                                \
{ return format_wstring_to_hstring( impl_from_##pfx( iface )->scheme, v ); }                           \
static HRESULT WINAPI pfx##_get_Token( iface_type *iface, HSTRING *v )                                 \
{ return format_wstring_to_hstring( impl_from_##pfx( iface )->token, v ); }                            \
static const iface_type##Vtbl pfx##_vtbl =                                                             \
{ pfx##_QueryInterface, pfx##_AddRef, pfx##_Release, pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel, pfx##_get_Parameters, pfx##_get_Scheme, pfx##_get_Token }; \
HRESULT create_fn( HSTRING scheme, HSTRING token, iface_type **out )                                   \
{                                                                                                      \
    struct pfx##_obj *impl; WCHAR *sc, *tk; HRESULT hr;                                                \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (FAILED(hr = wcsdup_hstring( scheme, &sc ))) return hr;                                         \
    if (!is_http_token( sc, wcslen( sc ) )) { free( sc ); return E_INVALIDARG; }                       \
    if (FAILED(hr = wcsdup_hstring( token, &tk ))) { free( sc ); return hr; }                          \
    if (!is_valid_header_value( tk, wcslen( tk ) )) { free( sc ); free( tk ); return E_INVALIDARG; }   \
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( sc ); free( tk ); return E_OUTOFMEMORY; }        \
    if (FAILED(hr = header_name_value_vector_create( NULL, NULL, &impl->params )))                     \
    { free( sc ); free( tk ); free( impl ); return hr; }                                               \
    impl->iface_type##_iface.lpVtbl = &pfx##_vtbl; impl->IStringable_iface.lpVtbl = &pfx##_str_vtbl;   \
    impl->ref = 1; impl->scheme = sc; impl->token = tk;                                                \
    *out = &impl->iface_type##_iface; return S_OK;                                                     \
}                                                                                                      \
HRESULT parse_fn( HSTRING input, iface_type **out )                                                    \
{                                                                                                      \
    WCHAR *raw; const WCHAR *s, *e, *sp; HSTRING hs, ht; HRESULT hr;                                   \
    if (!out) return E_POINTER;                                                                        \
    *out = NULL;                                                                                       \
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;                                         \
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );                                         \
    sp = s; while (sp < e && *sp != ' ' && *sp != '\t') sp++;                                          \
    hr = WindowsCreateString( s, (UINT32)(sp - s), &hs );                                              \
    if (SUCCEEDED(hr))                                                                                 \
    {                                                                                                  \
        const WCHAR *rs = sp;                                                                          \
        while (rs < e && (*rs == ' ' || *rs == '\t')) rs++;                                            \
        hr = WindowsCreateString( rs, (UINT32)(e - rs), &ht );                                         \
        if (SUCCEEDED(hr)) { hr = create_fn( hs, ht, out ); WindowsDeleteString( ht ); }               \
        WindowsDeleteString( hs );                                                                     \
    }                                                                                                  \
    free( raw ); return hr;                                                                            \
}                                                                                                      \
static HRESULT WINAPI pfx##_fac_Create( f_iface *iface, HSTRING s, iface_type **v )                    \
{ return create_fn( s, NULL, v ); }                                                                    \
static HRESULT WINAPI pfx##_fac_CreateT( f_iface *iface, HSTRING s, HSTRING t, iface_type **v )        \
{ return create_fn( s, t, v ); }                                                                       \
DEFINE_STATICS_IINSPECTABLE( pfx##_fac, f_iface )                                                      \
static const f_iface##Vtbl pfx##_fac_vtbl =                                                            \
{ pfx##_fac_QueryInterface, pfx##_fac_AddRef, pfx##_fac_Release, pfx##_fac_GetIids, pfx##_fac_GetRuntimeClassName, pfx##_fac_GetTrustLevel, pfx##_fac_Create, pfx##_fac_CreateT }; \
DEFINE_HVAL_STATICS( pfx, s_iface, iface_type, class_str, factory_var, parse_fn, f_iface, 0 )          \
static struct static_factory pfx##_sf =                                                                \
{ { &static_factory_vtbl }, 1, class_str, NULL, 2,                                                     \
  { { &IID_##f_iface, { &pfx##_fac_vtbl, &pfx##_sf } }, { &IID_##s_iface, { &pfx##_stat_vtbl, &pfx##_sf } } } }; \
IActivationFactory *factory_var = &pfx##_sf.IActivationFactory_iface;

DEFINE_AUTH_VALUE( creds, IHttpCredentialsHeaderValue, IHttpCredentialsHeaderValueFactory,
                   IHttpCredentialsHeaderValueStatics,
                   RuntimeClass_Windows_Web_Http_Headers_HttpCredentialsHeaderValue,
                   http_credentials_value_factory,
                   header_credentials_create, header_credentials_parse )

DEFINE_AUTH_VALUE( chall, IHttpChallengeHeaderValue, IHttpChallengeHeaderValueFactory,
                   IHttpChallengeHeaderValueStatics,
                   RuntimeClass_Windows_Web_Http_Headers_HttpChallengeHeaderValue,
                   http_challenge_value_factory,
                   header_challenge_create, header_challenge_parse )

/* ---- 5. HttpMediaTypeHeaderValue & HttpMediaTypeWithQualityHeaderValue ---- */

static BOOL is_valid_media_type( const WCHAR *s, UINT32 len )
{
    const WCHAR *slash = wmemchr( s, '/', len );
    if (!slash || slash == s || slash == s + len - 1) return FALSE;
    return is_http_token( s, (UINT32)(slash - s) ) &&
           is_http_token( slash + 1, (UINT32)(len - (slash - s) - 1) );
}

struct mtype_obj
{
    IHttpMediaTypeHeaderValue IHttpMediaTypeHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *media_type;
    IVector_HttpNameValueHeaderValue *params;
};

static HRESULT mtype_tostring( struct mtype_obj *impl, HSTRING *out )
{
    WCHAR *buf = NULL; SIZE_T len = 0, cap = 0; HRESULT hr;
    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->media_type, wcslen( impl->media_type ) ))) return hr;
    if (SUCCEEDED(hr = format_params( impl->params, &buf, &len, &cap )))
        hr = WindowsCreateString( buf, len, out );
    free( buf );
    return hr;
}

DEFINE_HVAL_COMMON( mtype, IHttpMediaTypeHeaderValue, struct mtype_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeHeaderValue,
                    { free( impl->media_type ); if (impl->params) IVector_HttpNameValueHeaderValue_Release( impl->params ); },
                    mtype_tostring )

static HRESULT WINAPI mtype_get_CharSet( IHttpMediaTypeHeaderValue *iface, HSTRING *val )
{
    WCHAR *cs = NULL;
    find_param( impl_from_mtype( iface )->params, L"charset", &cs );
    {
        HRESULT hr = format_wstring_to_hstring( cs, val );
        free( cs );
        return hr;
    }
}
static HRESULT WINAPI mtype_put_CharSet( IHttpMediaTypeHeaderValue *iface, HSTRING val )
{
    WCHAR *cs; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( val, &cs ))) return hr;
    hr = set_param( impl_from_mtype( iface )->params, L"charset", cs );
    free( cs );
    return hr;
}
static HRESULT WINAPI mtype_get_MediaType( IHttpMediaTypeHeaderValue *iface, HSTRING *val )
{ return format_wstring_to_hstring( impl_from_mtype( iface )->media_type, val ); }
static HRESULT WINAPI mtype_put_MediaType( IHttpMediaTypeHeaderValue *iface, HSTRING val )
{
    struct mtype_obj *impl = impl_from_mtype( iface );
    WCHAR *mt; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( val, &mt ))) return hr;
    if (!is_valid_media_type( mt, wcslen( mt ) )) { free( mt ); return E_INVALIDARG; }
    free( impl->media_type ); impl->media_type = mt; return S_OK;
}
static HRESULT WINAPI mtype_get_Parameters( IHttpMediaTypeHeaderValue *iface, IVector_HttpNameValueHeaderValue **v )
{ if (!v) return E_POINTER; IVector_HttpNameValueHeaderValue_AddRef( (*v = impl_from_mtype( iface )->params) ); return S_OK; }

static const IHttpMediaTypeHeaderValueVtbl mtype_vtbl =
{
    mtype_QueryInterface, mtype_AddRef, mtype_Release,
    mtype_GetIids, mtype_GetRuntimeClassName, mtype_GetTrustLevel,
    mtype_get_CharSet, mtype_put_CharSet, mtype_get_MediaType, mtype_put_MediaType, mtype_get_Parameters,
};

HRESULT header_media_type_create( HSTRING media_type, IHttpMediaTypeHeaderValue **out )
{
    struct mtype_obj *impl; WCHAR *mt; const WCHAR *s, *e; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( media_type, &mt ))) return hr;
    s = mt; e = mt + wcslen( mt ); http_trim_ows( &s, &e );
    if (!is_valid_media_type( s, (UINT32)(e - s) )) { free( mt ); return E_INVALIDARG; }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( mt ); return E_OUTOFMEMORY; }
    if (FAILED(hr = header_name_value_vector_create( NULL, NULL, &impl->params )))
    { free( mt ); free( impl ); return hr; }
    impl->IHttpMediaTypeHeaderValue_iface.lpVtbl = &mtype_vtbl;
    impl->IStringable_iface.lpVtbl = &mtype_str_vtbl;
    impl->ref = 1; impl->media_type = wcsdup_len( s, (SIZE_T)(e - s) ); free( mt );
    if (!impl->media_type) { IVector_HttpNameValueHeaderValue_Release( impl->params ); free( impl ); return E_OUTOFMEMORY; }
    *out = &impl->IHttpMediaTypeHeaderValue_iface;
    return S_OK;
}

HRESULT header_media_type_parse( HSTRING input, IHttpMediaTypeHeaderValue **out )
{
    WCHAR *raw; const WCHAR *s, *e, *semi; HSTRING hmt; HRESULT hr;
    IHttpMediaTypeHeaderValue *obj = NULL;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    semi = wmemchr( s, ';', (SIZE_T)(e - s) );
    {
        const WCHAR *mte = semi ? semi : e;
        http_trim_ows( &s, &mte );
        hr = WindowsCreateString( s, (UINT32)(mte - s), &hmt );
    }
    if (SUCCEEDED(hr))
    {
        hr = header_media_type_create( hmt, &obj );
        WindowsDeleteString( hmt );
    }
    if (SUCCEEDED(hr) && semi)
    {
        hr = parse_params( semi, e, impl_from_mtype( obj )->params );
        if (FAILED(hr)) { IHttpMediaTypeHeaderValue_Release( obj ); obj = NULL; }
    }
    free( raw );
    *out = obj;
    return hr;
}

static HRESULT WINAPI mtype_fac_Create( IHttpMediaTypeHeaderValueFactory *iface, HSTRING mt, IHttpMediaTypeHeaderValue **val )
{ return header_media_type_create( mt, val ); }
DEFINE_STATICS_IINSPECTABLE( mtype_fac, IHttpMediaTypeHeaderValueFactory )
static const IHttpMediaTypeHeaderValueFactoryVtbl mtype_fac_vtbl =
{ mtype_fac_QueryInterface, mtype_fac_AddRef, mtype_fac_Release, mtype_fac_GetIids, mtype_fac_GetRuntimeClassName, mtype_fac_GetTrustLevel, mtype_fac_Create };
DEFINE_HVAL_STATICS( mtype, IHttpMediaTypeHeaderValueStatics, IHttpMediaTypeHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeHeaderValue, http_media_type_value_factory,
                     header_media_type_parse, IHttpMediaTypeHeaderValueFactory, 0 )
static struct static_factory mtype_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeHeaderValue, NULL, 2,
  { { &IID_IHttpMediaTypeHeaderValueFactory, { &mtype_fac_vtbl, &mtype_sf } },
    { &IID_IHttpMediaTypeHeaderValueStatics, { &mtype_stat_vtbl, &mtype_sf } } } };
IActivationFactory *http_media_type_value_factory = &mtype_sf.IActivationFactory_iface;

/* HttpMediaTypeWithQualityHeaderValue */
struct mtypeq_obj
{
    IHttpMediaTypeWithQualityHeaderValue IHttpMediaTypeWithQualityHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *media_type;
    IVector_HttpNameValueHeaderValue *params;
};

static HRESULT mtypeq_tostring( struct mtypeq_obj *impl, HSTRING *out )
{
    WCHAR *buf = NULL; SIZE_T len = 0, cap = 0; HRESULT hr;
    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->media_type, wcslen( impl->media_type ) ))) return hr;
    if (SUCCEEDED(hr = format_params( impl->params, &buf, &len, &cap )))
        hr = WindowsCreateString( buf, len, out );
    free( buf );
    return hr;
}

DEFINE_HVAL_COMMON( mtypeq, IHttpMediaTypeWithQualityHeaderValue, struct mtypeq_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeWithQualityHeaderValue,
                    { free( impl->media_type ); if (impl->params) IVector_HttpNameValueHeaderValue_Release( impl->params ); },
                    mtypeq_tostring )

static HRESULT WINAPI mtypeq_get_CharSet( IHttpMediaTypeWithQualityHeaderValue *iface, HSTRING *val )
{ WCHAR *cs = NULL; HRESULT hr; find_param( impl_from_mtypeq( iface )->params, L"charset", &cs ); hr = format_wstring_to_hstring( cs, val ); free( cs ); return hr; }
static HRESULT WINAPI mtypeq_put_CharSet( IHttpMediaTypeWithQualityHeaderValue *iface, HSTRING val )
{ WCHAR *cs; HRESULT hr; if (FAILED(hr = wcsdup_hstring( val, &cs ))) return hr; hr = set_param( impl_from_mtypeq( iface )->params, L"charset", cs ); free( cs ); return hr; }
static HRESULT WINAPI mtypeq_get_MediaType( IHttpMediaTypeWithQualityHeaderValue *iface, HSTRING *val )
{ return format_wstring_to_hstring( impl_from_mtypeq( iface )->media_type, val ); }
static HRESULT WINAPI mtypeq_put_MediaType( IHttpMediaTypeWithQualityHeaderValue *iface, HSTRING val )
{
    struct mtypeq_obj *impl = impl_from_mtypeq( iface );
    WCHAR *mt; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( val, &mt ))) return hr;
    if (!is_valid_media_type( mt, wcslen( mt ) )) { free( mt ); return E_INVALIDARG; }
    free( impl->media_type ); impl->media_type = mt; return S_OK;
}
static HRESULT WINAPI mtypeq_get_Parameters( IHttpMediaTypeWithQualityHeaderValue *iface, IVector_HttpNameValueHeaderValue **v )
{ if (!v) return E_POINTER; IVector_HttpNameValueHeaderValue_AddRef( (*v = impl_from_mtypeq( iface )->params) ); return S_OK; }
static HRESULT WINAPI mtypeq_get_Quality( IHttpMediaTypeWithQualityHeaderValue *iface, IReference_DOUBLE **v )
{
    WCHAR *qs = NULL; DOUBLE q = 0.0;
    if (!v) return E_POINTER;
    *v = NULL;
    find_param( impl_from_mtypeq( iface )->params, L"q", &qs );
    if (qs && http_parse_quality( qs, &q )) { free( qs ); return box_double( q, v ); }
    free( qs );
    return S_OK;
}
static HRESULT WINAPI mtypeq_put_Quality( IHttpMediaTypeWithQualityHeaderValue *iface, IReference_DOUBLE *v )
{
    if (!v) return set_param( impl_from_mtypeq( iface )->params, L"q", NULL );
    {
        DOUBLE q = 0.0; WCHAR buf[32]; HRESULT hr;
        if (FAILED(hr = IReference_DOUBLE_get_Value( v, &q ))) return hr;
        if (!(q >= 0.0 && q <= 1.0)) return E_INVALIDARG;
        swprintf( buf, ARRAY_SIZE(buf), L"%.3g", q );
        return set_param( impl_from_mtypeq( iface )->params, L"q", buf );
    }
}

static const IHttpMediaTypeWithQualityHeaderValueVtbl mtypeq_vtbl =
{
    mtypeq_QueryInterface, mtypeq_AddRef, mtypeq_Release,
    mtypeq_GetIids, mtypeq_GetRuntimeClassName, mtypeq_GetTrustLevel,
    mtypeq_get_CharSet, mtypeq_put_CharSet, mtypeq_get_MediaType, mtypeq_put_MediaType,
    mtypeq_get_Parameters, mtypeq_get_Quality, mtypeq_put_Quality,
};

HRESULT header_media_type_q_create( HSTRING media_type, BOOL has_q, DOUBLE q, IHttpMediaTypeWithQualityHeaderValue **out )
{
    struct mtypeq_obj *impl; WCHAR *mt; const WCHAR *s, *e; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (has_q && !(q >= 0.0 && q <= 1.0)) return E_INVALIDARG;
    if (FAILED(hr = wcsdup_hstring( media_type, &mt ))) return hr;
    s = mt; e = mt + wcslen( mt ); http_trim_ows( &s, &e );
    if (!is_valid_media_type( s, (UINT32)(e - s) )) { free( mt ); return E_INVALIDARG; }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( mt ); return E_OUTOFMEMORY; }
    if (FAILED(hr = header_name_value_vector_create( NULL, NULL, &impl->params )))
    { free( mt ); free( impl ); return hr; }
    impl->IHttpMediaTypeWithQualityHeaderValue_iface.lpVtbl = &mtypeq_vtbl;
    impl->IStringable_iface.lpVtbl = &mtypeq_str_vtbl;
    impl->ref = 1; impl->media_type = wcsdup_len( s, (SIZE_T)(e - s) ); free( mt );
    if (!impl->media_type) { IVector_HttpNameValueHeaderValue_Release( impl->params ); free( impl ); return E_OUTOFMEMORY; }
    if (has_q)
    {
        WCHAR buf[32];
        swprintf( buf, ARRAY_SIZE(buf), L"%.3g", q );
        set_param( impl->params, L"q", buf );
    }
    *out = &impl->IHttpMediaTypeWithQualityHeaderValue_iface;
    return S_OK;
}

HRESULT header_media_type_q_parse( HSTRING input, IHttpMediaTypeWithQualityHeaderValue **out )
{
    WCHAR *raw; const WCHAR *s, *e, *semi; HSTRING hmt; HRESULT hr;
    IHttpMediaTypeWithQualityHeaderValue *obj = NULL;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    semi = wmemchr( s, ';', (SIZE_T)(e - s) );
    {
        const WCHAR *mte = semi ? semi : e;
        http_trim_ows( &s, &mte );
        hr = WindowsCreateString( s, (UINT32)(mte - s), &hmt );
    }
    if (SUCCEEDED(hr)) { hr = header_media_type_q_create( hmt, FALSE, 0.0, &obj ); WindowsDeleteString( hmt ); }
    if (SUCCEEDED(hr) && semi)
    {
        hr = parse_params( semi, e, impl_from_mtypeq( obj )->params );
        if (FAILED(hr)) { IHttpMediaTypeWithQualityHeaderValue_Release( obj ); obj = NULL; }
    }
    free( raw );
    *out = obj;
    return hr;
}

static HRESULT WINAPI mtypeq_fac_Create( IHttpMediaTypeWithQualityHeaderValueFactory *iface, HSTRING mt, IHttpMediaTypeWithQualityHeaderValue **val )
{ return header_media_type_q_create( mt, FALSE, 0.0, val ); }
static HRESULT WINAPI mtypeq_fac_CreateQ( IHttpMediaTypeWithQualityHeaderValueFactory *iface, HSTRING mt, DOUBLE q, IHttpMediaTypeWithQualityHeaderValue **val )
{ return header_media_type_q_create( mt, TRUE, q, val ); }
DEFINE_STATICS_IINSPECTABLE( mtypeq_fac, IHttpMediaTypeWithQualityHeaderValueFactory )
static const IHttpMediaTypeWithQualityHeaderValueFactoryVtbl mtypeq_fac_vtbl =
{ mtypeq_fac_QueryInterface, mtypeq_fac_AddRef, mtypeq_fac_Release, mtypeq_fac_GetIids, mtypeq_fac_GetRuntimeClassName, mtypeq_fac_GetTrustLevel, mtypeq_fac_Create, mtypeq_fac_CreateQ };
DEFINE_HVAL_STATICS( mtypeq, IHttpMediaTypeWithQualityHeaderValueStatics, IHttpMediaTypeWithQualityHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeWithQualityHeaderValue, http_media_type_q_value_factory,
                     header_media_type_q_parse, IHttpMediaTypeWithQualityHeaderValueFactory, 0 )
static struct static_factory mtypeq_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpMediaTypeWithQualityHeaderValue, NULL, 2,
  { { &IID_IHttpMediaTypeWithQualityHeaderValueFactory, { &mtypeq_fac_vtbl, &mtypeq_sf } },
    { &IID_IHttpMediaTypeWithQualityHeaderValueStatics, { &mtypeq_stat_vtbl, &mtypeq_sf } } } };
IActivationFactory *http_media_type_q_value_factory = &mtypeq_sf.IActivationFactory_iface;

/* ---- 6. HttpContentDispositionHeaderValue ---- */

struct cdisp_obj
{
    IHttpContentDispositionHeaderValue IHttpContentDispositionHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *type;
    IVector_HttpNameValueHeaderValue *params;
};

static HRESULT cdisp_tostring( struct cdisp_obj *impl, HSTRING *out )
{
    WCHAR *buf = NULL; SIZE_T len = 0, cap = 0; HRESULT hr;
    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->type, wcslen( impl->type ) ))) return hr;
    if (SUCCEEDED(hr = format_params( impl->params, &buf, &len, &cap )))
        hr = WindowsCreateString( buf, len, out );
    free( buf );
    return hr;
}

DEFINE_HVAL_COMMON( cdisp, IHttpContentDispositionHeaderValue, struct cdisp_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpContentDispositionHeaderValue,
                    { free( impl->type ); if (impl->params) IVector_HttpNameValueHeaderValue_Release( impl->params ); },
                    cdisp_tostring )

static HRESULT WINAPI cdisp_get_DispositionType( IHttpContentDispositionHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_cdisp( iface )->type, v ); }
static HRESULT WINAPI cdisp_put_DispositionType( IHttpContentDispositionHeaderValue *iface, HSTRING v )
{
    struct cdisp_obj *impl = impl_from_cdisp( iface );
    WCHAR *t; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( v, &t ))) return hr;
    if (!is_http_token( t, wcslen( t ) )) { free( t ); return E_INVALIDARG; }
    free( impl->type ); impl->type = t; return S_OK;
}
static HRESULT cdisp_get_p( struct cdisp_obj *impl, const WCHAR *n, HSTRING *v )
{ WCHAR *val = NULL; HRESULT hr; find_param( impl->params, n, &val ); hr = format_wstring_to_hstring( val, v ); free( val ); return hr; }
static HRESULT cdisp_put_p( struct cdisp_obj *impl, const WCHAR *n, HSTRING v )
{ WCHAR *val; HRESULT hr; if (FAILED(hr = wcsdup_hstring( v, &val ))) return hr; hr = set_param( impl->params, n, val ); free( val ); return hr; }
static HRESULT WINAPI cdisp_get_FileName( IHttpContentDispositionHeaderValue *iface, HSTRING *v ) { return cdisp_get_p( impl_from_cdisp( iface ), L"filename", v ); }
static HRESULT WINAPI cdisp_put_FileName( IHttpContentDispositionHeaderValue *iface, HSTRING v ) { return cdisp_put_p( impl_from_cdisp( iface ), L"filename", v ); }
static HRESULT WINAPI cdisp_get_FileNameStar( IHttpContentDispositionHeaderValue *iface, HSTRING *v ) { return cdisp_get_p( impl_from_cdisp( iface ), L"filename*", v ); }
static HRESULT WINAPI cdisp_put_FileNameStar( IHttpContentDispositionHeaderValue *iface, HSTRING v ) { return cdisp_put_p( impl_from_cdisp( iface ), L"filename*", v ); }
static HRESULT WINAPI cdisp_get_Name( IHttpContentDispositionHeaderValue *iface, HSTRING *v ) { return cdisp_get_p( impl_from_cdisp( iface ), L"name", v ); }
static HRESULT WINAPI cdisp_put_Name( IHttpContentDispositionHeaderValue *iface, HSTRING v ) { return cdisp_put_p( impl_from_cdisp( iface ), L"name", v ); }
static HRESULT WINAPI cdisp_get_Parameters( IHttpContentDispositionHeaderValue *iface, IVector_HttpNameValueHeaderValue **v )
{ if (!v) return E_POINTER; IVector_HttpNameValueHeaderValue_AddRef( (*v = impl_from_cdisp( iface )->params) ); return S_OK; }
static HRESULT WINAPI cdisp_get_Size( IHttpContentDispositionHeaderValue *iface, IReference_UINT64 **v )
{
    WCHAR *val = NULL; UINT64 sz = 0;
    if (!v) return E_POINTER;
    *v = NULL;
    find_param( impl_from_cdisp( iface )->params, L"size", &val );
    if (val && http_parse_uint64( val, &sz )) { free( val ); return box_uint64( sz, v ); }
    free( val ); return S_OK;
}
static HRESULT WINAPI cdisp_put_Size( IHttpContentDispositionHeaderValue *iface, IReference_UINT64 *v )
{
    if (!v) return set_param( impl_from_cdisp( iface )->params, L"size", NULL );
    {
        UINT64 sz = 0; WCHAR buf[32]; HRESULT hr;
        if (FAILED(hr = IReference_UINT64_get_Value( v, &sz ))) return hr;
        swprintf( buf, ARRAY_SIZE(buf), L"%I64u", sz );
        return set_param( impl_from_cdisp( iface )->params, L"size", buf );
    }
}

static const IHttpContentDispositionHeaderValueVtbl cdisp_vtbl =
{
    cdisp_QueryInterface, cdisp_AddRef, cdisp_Release,
    cdisp_GetIids, cdisp_GetRuntimeClassName, cdisp_GetTrustLevel,
    cdisp_get_DispositionType, cdisp_put_DispositionType,
    cdisp_get_FileName, cdisp_put_FileName,
    cdisp_get_FileNameStar, cdisp_put_FileNameStar,
    cdisp_get_Name, cdisp_put_Name,
    cdisp_get_Parameters, cdisp_get_Size, cdisp_put_Size,
};

HRESULT header_content_disposition_create( HSTRING type, IHttpContentDispositionHeaderValue **out )
{
    struct cdisp_obj *impl; WCHAR *t; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( type, &t ))) return hr;
    if (!is_http_token( t, wcslen( t ) )) { free( t ); return E_INVALIDARG; }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( t ); return E_OUTOFMEMORY; }
    if (FAILED(hr = header_name_value_vector_create( NULL, NULL, &impl->params )))
    { free( t ); free( impl ); return hr; }
    impl->IHttpContentDispositionHeaderValue_iface.lpVtbl = &cdisp_vtbl;
    impl->IStringable_iface.lpVtbl = &cdisp_str_vtbl;
    impl->ref = 1; impl->type = t;
    *out = &impl->IHttpContentDispositionHeaderValue_iface;
    return S_OK;
}

HRESULT header_content_disposition_parse( HSTRING input, IHttpContentDispositionHeaderValue **out )
{
    WCHAR *raw; const WCHAR *s, *e, *semi; HSTRING ht; HRESULT hr;
    IHttpContentDispositionHeaderValue *obj = NULL;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    semi = wmemchr( s, ';', (SIZE_T)(e - s) );
    {
        const WCHAR *te = semi ? semi : e;
        http_trim_ows( &s, &te );
        hr = WindowsCreateString( s, (UINT32)(te - s), &ht );
    }
    if (SUCCEEDED(hr)) { hr = header_content_disposition_create( ht, &obj ); WindowsDeleteString( ht ); }
    if (SUCCEEDED(hr) && semi)
    {
        hr = parse_params( semi, e, impl_from_cdisp( obj )->params );
        if (FAILED(hr)) { IHttpContentDispositionHeaderValue_Release( obj ); obj = NULL; }
    }
    free( raw ); *out = obj; return hr;
}

static HRESULT WINAPI cdisp_fac_Create( IHttpContentDispositionHeaderValueFactory *iface, HSTRING t, IHttpContentDispositionHeaderValue **v )
{ return header_content_disposition_create( t, v ); }
DEFINE_STATICS_IINSPECTABLE( cdisp_fac, IHttpContentDispositionHeaderValueFactory )
static const IHttpContentDispositionHeaderValueFactoryVtbl cdisp_fac_vtbl =
{ cdisp_fac_QueryInterface, cdisp_fac_AddRef, cdisp_fac_Release, cdisp_fac_GetIids, cdisp_fac_GetRuntimeClassName, cdisp_fac_GetTrustLevel, cdisp_fac_Create };
DEFINE_HVAL_STATICS( cdisp, IHttpContentDispositionHeaderValueStatics, IHttpContentDispositionHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpContentDispositionHeaderValue, http_content_disposition_value_factory,
                     header_content_disposition_parse, IHttpContentDispositionHeaderValueFactory, 0 )
static struct static_factory cdisp_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpContentDispositionHeaderValue, NULL, 2,
  { { &IID_IHttpContentDispositionHeaderValueFactory, { &cdisp_fac_vtbl, &cdisp_sf } },
    { &IID_IHttpContentDispositionHeaderValueStatics, { &cdisp_stat_vtbl, &cdisp_sf } } } };
IActivationFactory *http_content_disposition_value_factory = &cdisp_sf.IActivationFactory_iface;

/* ---- 7. HttpContentRangeHeaderValue ---- */

struct crange_obj
{
    IHttpContentRangeHeaderValue IHttpContentRangeHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *unit;
    BOOL has_from, has_to, has_len;
    UINT64 from, to, len;
};

static HRESULT crange_tostring( struct crange_obj *impl, HSTRING *out )
{
    WCHAR nums[96], *buf = NULL;
    SIZE_T len = 0, cap = 0;
    HRESULT hr;

    if (impl->has_from && impl->has_to)
    {
        if (impl->has_len)
            swprintf( nums, ARRAY_SIZE(nums), L" %I64u-%I64u/%I64u", impl->from, impl->to, impl->len );
        else
            swprintf( nums, ARRAY_SIZE(nums), L" %I64u-%I64u/*", impl->from, impl->to );
    }
    else if (impl->has_len)
        swprintf( nums, ARRAY_SIZE(nums), L" */%I64u", impl->len );
    else
        swprintf( nums, ARRAY_SIZE(nums), L" */*" );

    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->unit, wcslen( impl->unit ) ))) return hr;
    if (SUCCEEDED(hr = append_wstr( &buf, &len, &cap, nums, wcslen( nums ) )))
        hr = WindowsCreateString( buf, len, out );
    free( buf );
    return hr;
}

DEFINE_HVAL_COMMON( crange, IHttpContentRangeHeaderValue, struct crange_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpContentRangeHeaderValue,
                    { free( impl->unit ); }, crange_tostring )

static HRESULT WINAPI crange_get_FirstBytePosition( IHttpContentRangeHeaderValue *iface, IReference_UINT64 **v )
{ struct crange_obj *i = impl_from_crange( iface ); if (!v) return E_POINTER; *v = NULL; return i->has_from ? box_uint64( i->from, v ) : S_OK; }
static HRESULT WINAPI crange_get_LastBytePosition( IHttpContentRangeHeaderValue *iface, IReference_UINT64 **v )
{ struct crange_obj *i = impl_from_crange( iface ); if (!v) return E_POINTER; *v = NULL; return i->has_to ? box_uint64( i->to, v ) : S_OK; }
static HRESULT WINAPI crange_get_Length( IHttpContentRangeHeaderValue *iface, IReference_UINT64 **v )
{ struct crange_obj *i = impl_from_crange( iface ); if (!v) return E_POINTER; *v = NULL; return i->has_len ? box_uint64( i->len, v ) : S_OK; }
static HRESULT WINAPI crange_get_Unit( IHttpContentRangeHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_crange( iface )->unit, v ); }
static HRESULT WINAPI crange_put_Unit( IHttpContentRangeHeaderValue *iface, HSTRING v )
{
    struct crange_obj *impl = impl_from_crange( iface );
    WCHAR *u; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( v, &u ))) return hr;
    if (!is_http_token( u, wcslen( u ) )) { free( u ); return E_INVALIDARG; }
    free( impl->unit ); impl->unit = u; return S_OK;
}

static const IHttpContentRangeHeaderValueVtbl crange_vtbl =
{
    crange_QueryInterface, crange_AddRef, crange_Release,
    crange_GetIids, crange_GetRuntimeClassName, crange_GetTrustLevel,
    crange_get_FirstBytePosition, crange_get_LastBytePosition,
    crange_get_Length, crange_get_Unit, crange_put_Unit,
};

static HRESULT crange_new( const WCHAR *unit, BOOL hf, UINT64 f, BOOL ht, UINT64 t, BOOL hl, UINT64 l, IHttpContentRangeHeaderValue **out )
{
    struct crange_obj *impl;
    if (!out) return E_POINTER;
    *out = NULL;
    if (hf && ht && f > t) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpContentRangeHeaderValue_iface.lpVtbl = &crange_vtbl;
    impl->IStringable_iface.lpVtbl = &crange_str_vtbl;
    impl->ref = 1;
    impl->unit = wcsdup_len( unit, wcslen( unit ) );
    impl->has_from = hf; impl->from = f;
    impl->has_to = ht; impl->to = t;
    impl->has_len = hl; impl->len = l;
    if (!impl->unit) { free( impl ); return E_OUTOFMEMORY; }
    *out = &impl->IHttpContentRangeHeaderValue_iface;
    return S_OK;
}

HRESULT header_content_range_create_length( UINT64 len, IHttpContentRangeHeaderValue **out )
{ return crange_new( L"bytes", FALSE, 0, FALSE, 0, TRUE, len, out ); }
HRESULT header_content_range_create_range( UINT64 f, UINT64 t, IHttpContentRangeHeaderValue **out )
{ return crange_new( L"bytes", TRUE, f, TRUE, t, FALSE, 0, out ); }
HRESULT header_content_range_create_range_length( UINT64 f, UINT64 t, UINT64 l, IHttpContentRangeHeaderValue **out )
{ return crange_new( L"bytes", TRUE, f, TRUE, t, TRUE, l, out ); }

HRESULT header_content_range_parse( HSTRING input, IHttpContentRangeHeaderValue **out )
{
    WCHAR *raw, *unit = NULL, *tmp = NULL;
    const WCHAR *s, *e, *sp, *slash, *dash;
    BOOL hf = FALSE, ht = FALSE, hl = FALSE;
    UINT64 f = 0, t = 0, l = 0;
    HRESULT hr = E_INVALIDARG;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    sp = wmemchr( s, ' ', (SIZE_T)(e - s) );
    if (!sp) goto fail;
    unit = wcsdup_len( s, (SIZE_T)(sp - s) );
    if (!unit || !is_http_token( unit, wcslen( unit ) )) goto fail;
    s = sp + 1;
    http_trim_ows( &s, &e );
    slash = wmemchr( s, '/', (SIZE_T)(e - s) );
    if (!slash) goto fail;
    if (!(slash - s == 1 && *s == '*'))
    {
        dash = wmemchr( s, '-', (SIZE_T)(slash - s) );
        if (!dash) goto fail;
        tmp = wcsdup_len( s, (SIZE_T)(dash - s) );
        if (!tmp || !http_parse_uint64( tmp, &f )) goto fail;
        free( tmp ); tmp = wcsdup_len( dash + 1, (SIZE_T)(slash - dash - 1) );
        if (!tmp || !http_parse_uint64( tmp, &t )) goto fail;
        free( tmp ); tmp = NULL;
        hf = ht = TRUE;
    }
    if (!(e - (slash + 1) == 1 && slash[1] == '*'))
    {
        tmp = wcsdup_len( slash + 1, (SIZE_T)(e - slash - 1) );
        if (!tmp || !http_parse_uint64( tmp, &l )) goto fail;
        free( tmp ); tmp = NULL;
        hl = TRUE;
    }
    hr = crange_new( unit, hf, f, ht, t, hl, l, out );
fail:
    free( tmp ); free( unit ); free( raw );
    return hr;
}

static HRESULT WINAPI crange_fac_Len( IHttpContentRangeHeaderValueFactory *iface, UINT64 l, IHttpContentRangeHeaderValue **v )
{ return header_content_range_create_length( l, v ); }
static HRESULT WINAPI crange_fac_Range( IHttpContentRangeHeaderValueFactory *iface, UINT64 f, UINT64 t, IHttpContentRangeHeaderValue **v )
{ return header_content_range_create_range( f, t, v ); }
static HRESULT WINAPI crange_fac_RangeLen( IHttpContentRangeHeaderValueFactory *iface, UINT64 f, UINT64 t, UINT64 l, IHttpContentRangeHeaderValue **v )
{ return header_content_range_create_range_length( f, t, l, v ); }
DEFINE_STATICS_IINSPECTABLE( crange_fac, IHttpContentRangeHeaderValueFactory )
static const IHttpContentRangeHeaderValueFactoryVtbl crange_fac_vtbl =
{ crange_fac_QueryInterface, crange_fac_AddRef, crange_fac_Release, crange_fac_GetIids, crange_fac_GetRuntimeClassName, crange_fac_GetTrustLevel,
  crange_fac_Len, crange_fac_Range, crange_fac_RangeLen };
DEFINE_HVAL_STATICS( crange, IHttpContentRangeHeaderValueStatics, IHttpContentRangeHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpContentRangeHeaderValue, http_content_range_value_factory,
                     header_content_range_parse, IHttpContentRangeHeaderValueFactory, 0 )
static struct static_factory crange_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpContentRangeHeaderValue, NULL, 2,
  { { &IID_IHttpContentRangeHeaderValueFactory, { &crange_fac_vtbl, &crange_sf } },
    { &IID_IHttpContentRangeHeaderValueStatics, { &crange_stat_vtbl, &crange_sf } } } };
IActivationFactory *http_content_range_value_factory = &crange_sf.IActivationFactory_iface;

/* ---- 8. HttpDateOrDeltaHeaderValue ---- */

struct dod_obj
{
    IHttpDateOrDeltaHeaderValue IHttpDateOrDeltaHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    BOOL is_date;
    DateTime date;
    TimeSpan delta;
};

static HRESULT dod_tostring( struct dod_obj *impl, HSTRING *out )
{
    WCHAR buf[64];
    if (impl->is_date)
    {
        HRESULT hr = http_format_date( impl->date, buf, ARRAY_SIZE(buf) );
        if (FAILED(hr)) return hr;
    }
    else
        swprintf( buf, ARRAY_SIZE(buf), L"%I64u", (UINT64)(impl->delta.Duration / 10000000LL) );
    return format_wstring_to_hstring( buf, out );
}

DEFINE_HVAL_COMMON( dod, IHttpDateOrDeltaHeaderValue, struct dod_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpDateOrDeltaHeaderValue, {}, dod_tostring )

static HRESULT WINAPI dod_get_Date( IHttpDateOrDeltaHeaderValue *iface, IReference_DateTime **v )
{ struct dod_obj *i = impl_from_dod( iface ); if (!v) return E_POINTER; *v = NULL; return i->is_date ? box_datetime( i->date, v ) : S_OK; }
static HRESULT WINAPI dod_get_Delta( IHttpDateOrDeltaHeaderValue *iface, IReference_TimeSpan **v )
{ struct dod_obj *i = impl_from_dod( iface ); if (!v) return E_POINTER; *v = NULL; return !i->is_date ? box_timespan( i->delta, v ) : S_OK; }
static const IHttpDateOrDeltaHeaderValueVtbl dod_vtbl =
{ dod_QueryInterface, dod_AddRef, dod_Release, dod_GetIids, dod_GetRuntimeClassName, dod_GetTrustLevel, dod_get_Date, dod_get_Delta };

HRESULT header_date_or_delta_create_date( DateTime dt, IHttpDateOrDeltaHeaderValue **out )
{
    struct dod_obj *impl;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpDateOrDeltaHeaderValue_iface.lpVtbl = &dod_vtbl;
    impl->IStringable_iface.lpVtbl = &dod_str_vtbl;
    impl->ref = 1; impl->is_date = TRUE; impl->date = dt;
    *out = &impl->IHttpDateOrDeltaHeaderValue_iface; return S_OK;
}
HRESULT header_date_or_delta_create_delta( TimeSpan ts, IHttpDateOrDeltaHeaderValue **out )
{
    struct dod_obj *impl;
    if (ts.Duration < 0) return E_INVALIDARG;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IHttpDateOrDeltaHeaderValue_iface.lpVtbl = &dod_vtbl;
    impl->IStringable_iface.lpVtbl = &dod_str_vtbl;
    impl->ref = 1; impl->is_date = FALSE; impl->delta = ts;
    *out = &impl->IHttpDateOrDeltaHeaderValue_iface; return S_OK;
}
HRESULT header_date_or_delta_parse( HSTRING input, IHttpDateOrDeltaHeaderValue **out )
{
    WCHAR *raw, *trimmed; const WCHAR *s, *e; DateTime dt; TimeSpan ts; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    trimmed = wcsdup_len( s, (SIZE_T)(e - s) );
    free( raw );
    if (!trimmed) return E_OUTOFMEMORY;
    if (http_parse_timespan_seconds( trimmed, &ts )) hr = header_date_or_delta_create_delta( ts, out );
    else if (http_parse_date( trimmed, &dt )) hr = header_date_or_delta_create_date( dt, out );
    else hr = E_INVALIDARG;
    free( trimmed ); return hr;
}
DEFINE_HVAL_STATICS( dod, IHttpDateOrDeltaHeaderValueStatics, IHttpDateOrDeltaHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpDateOrDeltaHeaderValue, http_date_or_delta_value_factory,
                     header_date_or_delta_parse, 0, 0 )
static struct static_factory dod_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpDateOrDeltaHeaderValue, NULL, 1,
  { { &IID_IHttpDateOrDeltaHeaderValueStatics, { &dod_stat_vtbl, &dod_sf } } } };
IActivationFactory *http_date_or_delta_value_factory = &dod_sf.IActivationFactory_iface;

/* ---- 9. HttpExpectationHeaderValue ---- */

struct expect_obj
{
    IHttpExpectationHeaderValue IHttpExpectationHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *name;
    WCHAR *value;
    IVector_HttpNameValueHeaderValue *params;
};

static HRESULT expect_tostring( struct expect_obj *impl, HSTRING *out )
{
    WCHAR *buf = NULL; SIZE_T len = 0, cap = 0; HRESULT hr;
    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->name, wcslen( impl->name ) ))) return hr;
    if (impl->value && *impl->value)
    {
        if (FAILED(hr = append_wstr( &buf, &len, &cap, L"=", 1 )) ||
            FAILED(hr = append_wstr( &buf, &len, &cap, impl->value, wcslen( impl->value ) )))
        { free( buf ); return hr; }
    }
    if (SUCCEEDED(hr = format_params( impl->params, &buf, &len, &cap )))
        hr = WindowsCreateString( buf, len, out );
    free( buf ); return hr;
}

DEFINE_HVAL_COMMON( expect, IHttpExpectationHeaderValue, struct expect_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpExpectationHeaderValue,
                    { free( impl->name ); free( impl->value ); if (impl->params) IVector_HttpNameValueHeaderValue_Release( impl->params ); },
                    expect_tostring )

static HRESULT WINAPI expect_get_Name( IHttpExpectationHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_expect( iface )->name, v ); }
static HRESULT WINAPI expect_get_Value( IHttpExpectationHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_expect( iface )->value, v ); }
static HRESULT WINAPI expect_put_Value( IHttpExpectationHeaderValue *iface, HSTRING v )
{
    struct expect_obj *impl = impl_from_expect( iface );
    WCHAR *c; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( v, &c ))) return hr;
    if (!is_valid_header_value( c, wcslen( c ) )) { free( c ); return E_INVALIDARG; }
    free( impl->value ); impl->value = c; return S_OK;
}
static HRESULT WINAPI expect_get_Parameters( IHttpExpectationHeaderValue *iface, IVector_HttpNameValueHeaderValue **v )
{ if (!v) return E_POINTER; IVector_HttpNameValueHeaderValue_AddRef( (*v = impl_from_expect( iface )->params) ); return S_OK; }

static const IHttpExpectationHeaderValueVtbl expect_vtbl =
{
    expect_QueryInterface, expect_AddRef, expect_Release,
    expect_GetIids, expect_GetRuntimeClassName, expect_GetTrustLevel,
    expect_get_Name, expect_get_Value, expect_put_Value, expect_get_Parameters,
};

HRESULT header_expectation_create( HSTRING name, HSTRING value, IHttpExpectationHeaderValue **out )
{
    struct expect_obj *impl; WCHAR *n, *v; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( name, &n ))) return hr;
    if (!is_http_token( n, wcslen( n ) )) { free( n ); return E_INVALIDARG; }
    if (FAILED(hr = wcsdup_hstring( value, &v ))) { free( n ); return hr; }
    if (!is_valid_header_value( v, wcslen( v ) )) { free( n ); free( v ); return E_INVALIDARG; }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( n ); free( v ); return E_OUTOFMEMORY; }
    if (FAILED(hr = header_name_value_vector_create( NULL, NULL, &impl->params )))
    { free( n ); free( v ); free( impl ); return hr; }
    impl->IHttpExpectationHeaderValue_iface.lpVtbl = &expect_vtbl;
    impl->IStringable_iface.lpVtbl = &expect_str_vtbl;
    impl->ref = 1; impl->name = n; impl->value = v;
    *out = &impl->IHttpExpectationHeaderValue_iface; return S_OK;
}

HRESULT header_expectation_parse( HSTRING input, IHttpExpectationHeaderValue **out )
{
    WCHAR *raw; const WCHAR *s, *e, *semi, *eq; HSTRING hn = NULL, hv = NULL; HRESULT hr;
    IHttpExpectationHeaderValue *obj = NULL;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    semi = wmemchr( s, ';', (SIZE_T)(e - s) );
    {
        const WCHAR *pe = semi ? semi : e;
        http_trim_ows( &s, &pe );
        eq = wmemchr( s, '=', (SIZE_T)(pe - s) );
        if (eq)
        {
            const WCHAR *ne = eq, *vs = eq + 1;
            WCHAR *uv;
            http_trim_ows( &s, &ne ); http_trim_ows( &vs, &pe );
            uv = unquote_value( vs, pe );
            hr = WindowsCreateString( s, (UINT32)(ne - s), &hn );
            if (SUCCEEDED(hr) && uv) hr = WindowsCreateString( uv, wcslen( uv ), &hv );
            else if (SUCCEEDED(hr)) hr = E_OUTOFMEMORY;
            free( uv );
        }
        else
        {
            hr = WindowsCreateString( s, (UINT32)(pe - s), &hn );
            if (SUCCEEDED(hr)) hr = WindowsCreateString( L"", 0, &hv );
        }
    }
    if (SUCCEEDED(hr)) { hr = header_expectation_create( hn, hv, &obj ); }
    WindowsDeleteString( hv );
    WindowsDeleteString( hn );
    if (SUCCEEDED(hr) && semi)
    {
        hr = parse_params( semi, e, impl_from_expect( obj )->params );
        if (FAILED(hr)) { IHttpExpectationHeaderValue_Release( obj ); obj = NULL; }
    }
    free( raw ); *out = obj; return hr;
}

static HRESULT WINAPI expect_fac_Create( IHttpExpectationHeaderValueFactory *iface, HSTRING n, IHttpExpectationHeaderValue **v )
{ return header_expectation_create( n, NULL, v ); }
static HRESULT WINAPI expect_fac_CreateV( IHttpExpectationHeaderValueFactory *iface, HSTRING n, HSTRING val, IHttpExpectationHeaderValue **v )
{ return header_expectation_create( n, val, v ); }
DEFINE_STATICS_IINSPECTABLE( expect_fac, IHttpExpectationHeaderValueFactory )
static const IHttpExpectationHeaderValueFactoryVtbl expect_fac_vtbl =
{ expect_fac_QueryInterface, expect_fac_AddRef, expect_fac_Release, expect_fac_GetIids, expect_fac_GetRuntimeClassName, expect_fac_GetTrustLevel, expect_fac_Create, expect_fac_CreateV };
DEFINE_HVAL_STATICS( expect, IHttpExpectationHeaderValueStatics, IHttpExpectationHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpExpectationHeaderValue, http_expectation_value_factory,
                     header_expectation_parse, IHttpExpectationHeaderValueFactory, 0 )
static struct static_factory expect_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpExpectationHeaderValue, NULL, 2,
  { { &IID_IHttpExpectationHeaderValueFactory, { &expect_fac_vtbl, &expect_sf } },
    { &IID_IHttpExpectationHeaderValueStatics, { &expect_stat_vtbl, &expect_sf } } } };
IActivationFactory *http_expectation_value_factory = &expect_sf.IActivationFactory_iface;

/* ---- 10. HttpProductHeaderValue & HttpProductInfoHeaderValue ---- */

struct prod_obj
{
    IHttpProductHeaderValue IHttpProductHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *name;
    WCHAR *version;
};

static HRESULT prod_tostring( struct prod_obj *impl, HSTRING *out )
{
    WCHAR *buf = NULL; SIZE_T len = 0, cap = 0; HRESULT hr;
    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->name, wcslen( impl->name ) ))) return hr;
    if (impl->version && *impl->version)
    {
        if (FAILED(hr = append_wstr( &buf, &len, &cap, L"/", 1 )) ||
            FAILED(hr = append_wstr( &buf, &len, &cap, impl->version, wcslen( impl->version ) )))
        { free( buf ); return hr; }
    }
    hr = WindowsCreateString( buf, len, out ); free( buf ); return hr;
}

DEFINE_HVAL_COMMON( prod, IHttpProductHeaderValue, struct prod_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpProductHeaderValue,
                    { free( impl->name ); free( impl->version ); }, prod_tostring )

static HRESULT WINAPI prod_get_Name( IHttpProductHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_prod( iface )->name, v ); }
static HRESULT WINAPI prod_get_Version( IHttpProductHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_prod( iface )->version, v ); }
static const IHttpProductHeaderValueVtbl prod_vtbl =
{ prod_QueryInterface, prod_AddRef, prod_Release, prod_GetIids, prod_GetRuntimeClassName, prod_GetTrustLevel, prod_get_Name, prod_get_Version };

HRESULT header_product_create( HSTRING name, HSTRING version, IHttpProductHeaderValue **out )
{
    struct prod_obj *impl; WCHAR *n, *v; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( name, &n ))) return hr;
    if (!is_http_token( n, wcslen( n ) )) { free( n ); return E_INVALIDARG; }
    if (FAILED(hr = wcsdup_hstring( version, &v ))) { free( n ); return hr; }
    if (*v && !is_http_token( v, wcslen( v ) )) { free( n ); free( v ); return E_INVALIDARG; }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( n ); free( v ); return E_OUTOFMEMORY; }
    impl->IHttpProductHeaderValue_iface.lpVtbl = &prod_vtbl;
    impl->IStringable_iface.lpVtbl = &prod_str_vtbl;
    impl->ref = 1; impl->name = n; impl->version = v;
    *out = &impl->IHttpProductHeaderValue_iface; return S_OK;
}

HRESULT header_product_parse( HSTRING input, IHttpProductHeaderValue **out )
{
    WCHAR *raw; const WCHAR *s, *e, *sl; HSTRING hn, hv; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    sl = wmemchr( s, '/', (SIZE_T)(e - s) );
    if (sl)
    {
        const WCHAR *ne = sl, *vs = sl + 1;
        http_trim_ows( &s, &ne ); http_trim_ows( &vs, &e );
        hr = WindowsCreateString( s, (UINT32)(ne - s), &hn );
        if (SUCCEEDED(hr)) hr = WindowsCreateString( vs, (UINT32)(e - vs), &hv );
    }
    else
    {
        hr = WindowsCreateString( s, (UINT32)(e - s), &hn );
        if (SUCCEEDED(hr)) hr = WindowsCreateString( L"", 0, &hv );
    }
    free( raw );
    if (SUCCEEDED(hr)) { hr = header_product_create( hn, hv, out ); WindowsDeleteString( hv ); }
    WindowsDeleteString( hn ); return hr;
}

static HRESULT WINAPI prod_fac_Create( IHttpProductHeaderValueFactory *iface, HSTRING n, IHttpProductHeaderValue **v )
{ return header_product_create( n, NULL, v ); }
static HRESULT WINAPI prod_fac_CreateV( IHttpProductHeaderValueFactory *iface, HSTRING n, HSTRING ver, IHttpProductHeaderValue **v )
{ return header_product_create( n, ver, v ); }
DEFINE_STATICS_IINSPECTABLE( prod_fac, IHttpProductHeaderValueFactory )
static const IHttpProductHeaderValueFactoryVtbl prod_fac_vtbl =
{ prod_fac_QueryInterface, prod_fac_AddRef, prod_fac_Release, prod_fac_GetIids, prod_fac_GetRuntimeClassName, prod_fac_GetTrustLevel, prod_fac_Create, prod_fac_CreateV };
DEFINE_HVAL_STATICS( prod, IHttpProductHeaderValueStatics, IHttpProductHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpProductHeaderValue, http_product_value_factory,
                     header_product_parse, IHttpProductHeaderValueFactory, 0 )
static struct static_factory prod_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpProductHeaderValue, NULL, 2,
  { { &IID_IHttpProductHeaderValueFactory, { &prod_fac_vtbl, &prod_sf } },
    { &IID_IHttpProductHeaderValueStatics, { &prod_stat_vtbl, &prod_sf } } } };
IActivationFactory *http_product_value_factory = &prod_sf.IActivationFactory_iface;

/* HttpProductInfoHeaderValue */
struct prodinfo_obj
{
    IHttpProductInfoHeaderValue IHttpProductInfoHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    IHttpProductHeaderValue *product;
    WCHAR *comment;
};

static HRESULT prodinfo_tostring( struct prodinfo_obj *impl, HSTRING *out )
{
    if (impl->product)
    {
        IStringable *st;
        HRESULT hr = IHttpProductHeaderValue_QueryInterface( impl->product, &IID_IStringable, (void **)&st );
        if (SUCCEEDED(hr)) { hr = IStringable_ToString( st, out ); IStringable_Release( st ); }
        return hr;
    }
    return format_wstring_to_hstring( impl->comment, out );
}

DEFINE_HVAL_COMMON( prodinfo, IHttpProductInfoHeaderValue, struct prodinfo_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpProductInfoHeaderValue,
                    { if (impl->product) IHttpProductHeaderValue_Release( impl->product ); free( impl->comment ); },
                    prodinfo_tostring )

static HRESULT WINAPI prodinfo_get_Product( IHttpProductInfoHeaderValue *iface, IHttpProductHeaderValue **v )
{
    struct prodinfo_obj *impl = impl_from_prodinfo( iface );
    if (!v) return E_POINTER;
    if ((*v = impl->product)) IHttpProductHeaderValue_AddRef( *v );
    return S_OK;
}
static HRESULT WINAPI prodinfo_get_Comment( IHttpProductInfoHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_prodinfo( iface )->comment, v ); }
static const IHttpProductInfoHeaderValueVtbl prodinfo_vtbl =
{ prodinfo_QueryInterface, prodinfo_AddRef, prodinfo_Release, prodinfo_GetIids, prodinfo_GetRuntimeClassName, prodinfo_GetTrustLevel, prodinfo_get_Product, prodinfo_get_Comment };

HRESULT header_product_info_create_comment( HSTRING comment, IHttpProductInfoHeaderValue **out )
{
    struct prodinfo_obj *impl; WCHAR *c; UINT32 len; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( comment, &c ))) return hr;
    len = wcslen( c );
    if (len < 2 || c[0] != '(' || c[len - 1] != ')' || !is_valid_header_value( c, len ))
    { free( c ); return E_INVALIDARG; }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( c ); return E_OUTOFMEMORY; }
    impl->IHttpProductInfoHeaderValue_iface.lpVtbl = &prodinfo_vtbl;
    impl->IStringable_iface.lpVtbl = &prodinfo_str_vtbl;
    impl->ref = 1; impl->comment = c;
    *out = &impl->IHttpProductInfoHeaderValue_iface; return S_OK;
}

HRESULT header_product_info_create_product( HSTRING name, HSTRING version, IHttpProductInfoHeaderValue **out )
{
    struct prodinfo_obj *impl; IHttpProductHeaderValue *p = NULL; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = header_product_create( name, version, &p ))) return hr;
    if (!(impl = calloc( 1, sizeof(*impl) ))) { IHttpProductHeaderValue_Release( p ); return E_OUTOFMEMORY; }
    impl->IHttpProductInfoHeaderValue_iface.lpVtbl = &prodinfo_vtbl;
    impl->IStringable_iface.lpVtbl = &prodinfo_str_vtbl;
    impl->ref = 1; impl->product = p;
    *out = &impl->IHttpProductInfoHeaderValue_iface; return S_OK;
}

HRESULT header_product_info_parse( HSTRING input, IHttpProductInfoHeaderValue **out )
{
    WCHAR *raw; const WCHAR *s, *e; HSTRING h; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    if (e > s && *s == '(')
    {
        hr = WindowsCreateString( s, (UINT32)(e - s), &h );
        if (SUCCEEDED(hr)) { hr = header_product_info_create_comment( h, out ); WindowsDeleteString( h ); }
    }
    else
    {
        IHttpProductHeaderValue *p = NULL;
        hr = WindowsCreateString( s, (UINT32)(e - s), &h );
        if (SUCCEEDED(hr)) { hr = header_product_parse( h, &p ); WindowsDeleteString( h ); }
        if (SUCCEEDED(hr))
        {
            struct prodinfo_obj *impl = calloc( 1, sizeof(*impl) );
            if (!impl) { IHttpProductHeaderValue_Release( p ); hr = E_OUTOFMEMORY; }
            else
            {
                impl->IHttpProductInfoHeaderValue_iface.lpVtbl = &prodinfo_vtbl;
                impl->IStringable_iface.lpVtbl = &prodinfo_str_vtbl;
                impl->ref = 1; impl->product = p;
                *out = &impl->IHttpProductInfoHeaderValue_iface;
            }
        }
    }
    free( raw ); return hr;
}

static HRESULT WINAPI prodinfo_fac_Comment( IHttpProductInfoHeaderValueFactory *iface, HSTRING c, IHttpProductInfoHeaderValue **v )
{ return header_product_info_create_comment( c, v ); }
static HRESULT WINAPI prodinfo_fac_Product( IHttpProductInfoHeaderValueFactory *iface, HSTRING n, HSTRING ver, IHttpProductInfoHeaderValue **v )
{ return header_product_info_create_product( n, ver, v ); }
DEFINE_STATICS_IINSPECTABLE( prodinfo_fac, IHttpProductInfoHeaderValueFactory )
static const IHttpProductInfoHeaderValueFactoryVtbl prodinfo_fac_vtbl =
{ prodinfo_fac_QueryInterface, prodinfo_fac_AddRef, prodinfo_fac_Release, prodinfo_fac_GetIids, prodinfo_fac_GetRuntimeClassName, prodinfo_fac_GetTrustLevel, prodinfo_fac_Comment, prodinfo_fac_Product };
DEFINE_HVAL_STATICS( prodinfo, IHttpProductInfoHeaderValueStatics, IHttpProductInfoHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpProductInfoHeaderValue, http_product_info_value_factory,
                     header_product_info_parse, IHttpProductInfoHeaderValueFactory, 0 )
static struct static_factory prodinfo_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpProductInfoHeaderValue, NULL, 2,
  { { &IID_IHttpProductInfoHeaderValueFactory, { &prodinfo_fac_vtbl, &prodinfo_sf } },
    { &IID_IHttpProductInfoHeaderValueStatics, { &prodinfo_stat_vtbl, &prodinfo_sf } } } };
IActivationFactory *http_product_info_value_factory = &prodinfo_sf.IActivationFactory_iface;

/* ---- 11. HttpTransferCodingHeaderValue ---- */

struct xfer_obj
{
    IHttpTransferCodingHeaderValue IHttpTransferCodingHeaderValue_iface;
    IStringable IStringable_iface;
    LONG ref;
    WCHAR *value;
    IVector_HttpNameValueHeaderValue *params;
};

static HRESULT xfer_tostring( struct xfer_obj *impl, HSTRING *out )
{
    WCHAR *buf = NULL; SIZE_T len = 0, cap = 0; HRESULT hr;
    if (FAILED(hr = append_wstr( &buf, &len, &cap, impl->value, wcslen( impl->value ) ))) return hr;
    if (SUCCEEDED(hr = format_params( impl->params, &buf, &len, &cap )))
        hr = WindowsCreateString( buf, len, out );
    free( buf ); return hr;
}

DEFINE_HVAL_COMMON( xfer, IHttpTransferCodingHeaderValue, struct xfer_obj,
                    RuntimeClass_Windows_Web_Http_Headers_HttpTransferCodingHeaderValue,
                    { free( impl->value ); if (impl->params) IVector_HttpNameValueHeaderValue_Release( impl->params ); },
                    xfer_tostring )

static HRESULT WINAPI xfer_get_Parameters( IHttpTransferCodingHeaderValue *iface, IVector_HttpNameValueHeaderValue **v )
{ if (!v) return E_POINTER; IVector_HttpNameValueHeaderValue_AddRef( (*v = impl_from_xfer( iface )->params) ); return S_OK; }
static HRESULT WINAPI xfer_get_Value( IHttpTransferCodingHeaderValue *iface, HSTRING *v )
{ return format_wstring_to_hstring( impl_from_xfer( iface )->value, v ); }
static const IHttpTransferCodingHeaderValueVtbl xfer_vtbl =
{ xfer_QueryInterface, xfer_AddRef, xfer_Release, xfer_GetIids, xfer_GetRuntimeClassName, xfer_GetTrustLevel, xfer_get_Parameters, xfer_get_Value };

HRESULT header_transfer_coding_create( HSTRING input, IHttpTransferCodingHeaderValue **out )
{
    return header_transfer_coding_parse( input, out );
}

HRESULT header_transfer_coding_parse( HSTRING input, IHttpTransferCodingHeaderValue **out )
{
    struct xfer_obj *impl; WCHAR *raw; const WCHAR *s, *e, *semi, *ve; HRESULT hr;
    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = wcsdup_hstring( input, &raw ))) return hr;
    s = raw; e = raw + wcslen( raw ); http_trim_ows( &s, &e );
    semi = wmemchr( s, ';', (SIZE_T)(e - s) );
    ve = semi ? semi : e; http_trim_ows( &s, &ve );
    if (!is_http_token( s, (UINT32)(ve - s) )) { free( raw ); return E_INVALIDARG; }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { free( raw ); return E_OUTOFMEMORY; }
    if (FAILED(hr = header_name_value_vector_create( NULL, NULL, &impl->params )))
    { free( raw ); free( impl ); return hr; }
    impl->IHttpTransferCodingHeaderValue_iface.lpVtbl = &xfer_vtbl;
    impl->IStringable_iface.lpVtbl = &xfer_str_vtbl;
    impl->ref = 1; impl->value = wcsdup_len( s, (SIZE_T)(ve - s) );
    if (!impl->value) { IVector_HttpNameValueHeaderValue_Release( impl->params ); free( raw ); free( impl ); return E_OUTOFMEMORY; }
    if (semi && FAILED(hr = parse_params( semi, e, impl->params )))
    { IHttpTransferCodingHeaderValue_Release( &impl->IHttpTransferCodingHeaderValue_iface ); free( raw ); return hr; }
    free( raw );
    *out = &impl->IHttpTransferCodingHeaderValue_iface;
    return S_OK;
}

static HRESULT WINAPI xfer_fac_Create( IHttpTransferCodingHeaderValueFactory *iface, HSTRING in, IHttpTransferCodingHeaderValue **v )
{ return header_transfer_coding_create( in, v ); }
DEFINE_STATICS_IINSPECTABLE( xfer_fac, IHttpTransferCodingHeaderValueFactory )
static const IHttpTransferCodingHeaderValueFactoryVtbl xfer_fac_vtbl =
{ xfer_fac_QueryInterface, xfer_fac_AddRef, xfer_fac_Release, xfer_fac_GetIids, xfer_fac_GetRuntimeClassName, xfer_fac_GetTrustLevel, xfer_fac_Create };
DEFINE_HVAL_STATICS( xfer, IHttpTransferCodingHeaderValueStatics, IHttpTransferCodingHeaderValue,
                     RuntimeClass_Windows_Web_Http_Headers_HttpTransferCodingHeaderValue, http_transfer_coding_value_factory,
                     header_transfer_coding_parse, IHttpTransferCodingHeaderValueFactory, 0 )
static struct static_factory xfer_sf =
{ { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpTransferCodingHeaderValue, NULL, 2,
  { { &IID_IHttpTransferCodingHeaderValueFactory, { &xfer_fac_vtbl, &xfer_sf } },
    { &IID_IHttpTransferCodingHeaderValueStatics, { &xfer_stat_vtbl, &xfer_sf } } } };
IActivationFactory *http_transfer_coding_value_factory = &xfer_sf.IActivationFactory_iface;
