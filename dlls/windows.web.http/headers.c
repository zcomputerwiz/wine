/*
 * WinRT Windows.Web.Http.Headers collections with live map <-> typed sync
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

/* ---- Header entry store ---- */

struct header_entry
{
    struct list entry;
    WCHAR *name;
    WCHAR *value;
};

struct header_map
{
    IInspectable *primary; /* outer typed header collection interface */
    IMap_HSTRING_HSTRING IMap_HSTRING_HSTRING_iface;
    IIterable_IKeyValuePair_HSTRING_HSTRING IIterable_iface;
    IStringable IStringable_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    struct list entries;
    const WCHAR *class_name;
    const IID *primary_iid;
    const void *primary_vtbl;
    IInspectable primary_iface;
};

static inline struct header_map *map_from_primary( void *iface )
{
    return CONTAINING_RECORD( iface, struct header_map, primary_iface );
}

static inline struct header_map *map_from_IMap( IMap_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct header_map, IMap_HSTRING_HSTRING_iface );
}

static inline struct header_map *map_from_IIterable( IIterable_IKeyValuePair_HSTRING_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct header_map, IIterable_iface );
}

static inline struct header_map *map_from_IStringable( IStringable *iface )
{
    return CONTAINING_RECORD( iface, struct header_map, IStringable_iface );
}

static const WCHAR *header_separator( const WCHAR *name )
{
    if (!wcsicmp( name, L"Cookie" )) return L"; ";
    if (!wcsicmp( name, L"User-Agent" )) return L" ";
    return L", ";
}

static struct header_entry *find_entry( struct header_map *map, const WCHAR *name )
{
    struct header_entry *e;
    LIST_FOR_EACH_ENTRY( e, &map->entries, struct header_entry, entry )
    {
        if (!wcsicmp( e->name, name )) return e;
    }
    return NULL;
}

static HRESULT map_set_raw( struct header_map *map, const WCHAR *name, const WCHAR *value, BOOL *replaced )
{
    struct header_entry *e;
    WCHAR *n, *v;

    if (replaced) *replaced = FALSE;
    EnterCriticalSection( &map->cs );
    if ((e = find_entry( map, name )))
    {
        if (!value)
        {
            list_remove( &e->entry );
            free( e->name );
            free( e->value );
            free( e );
            LeaveCriticalSection( &map->cs );
            return S_OK;
        }
        if (!(v = wcsdup_len( value, wcslen( value ) )))
        {
            LeaveCriticalSection( &map->cs );
            return E_OUTOFMEMORY;
        }
        free( e->value );
        e->value = v;
        if (replaced) *replaced = TRUE;
        LeaveCriticalSection( &map->cs );
        return S_OK;
    }
    if (!value)
    {
        LeaveCriticalSection( &map->cs );
        return S_OK;
    }
    if (!(e = calloc( 1, sizeof(*e) )))
    {
        LeaveCriticalSection( &map->cs );
        return E_OUTOFMEMORY;
    }
    n = wcsdup_len( name, wcslen( name ) );
    v = wcsdup_len( value, wcslen( value ) );
    if (!n || !v)
    {
        free( n );
        free( v );
        free( e );
        LeaveCriticalSection( &map->cs );
        return E_OUTOFMEMORY;
    }
    e->name = n;
    e->value = v;
    list_add_tail( &map->entries, &e->entry );
    LeaveCriticalSection( &map->cs );
    return S_OK;
}

static HRESULT map_get_raw( struct header_map *map, const WCHAR *name, WCHAR **out )
{
    struct header_entry *e;
    HRESULT hr = S_OK;

    *out = NULL;
    EnterCriticalSection( &map->cs );
    if ((e = find_entry( map, name )))
    {
        if (!(*out = wcsdup_len( e->value, wcslen( e->value ) )))
            hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection( &map->cs );
    return hr;
}

static HRESULT map_append_raw( struct header_map *map, const WCHAR *name, const WCHAR *value )
{
    struct header_entry *e;
    const WCHAR *sep;
    SIZE_T oldlen, seplen, vlen;
    WCHAR *nv;

    if (!value) value = L"";
    EnterCriticalSection( &map->cs );
    if ((e = find_entry( map, name )))
    {
        sep = header_separator( name );
        oldlen = wcslen( e->value );
        seplen = wcslen( sep );
        vlen = wcslen( value );
        if (!(nv = malloc( (oldlen + seplen + vlen + 1) * sizeof(WCHAR) )))
        {
            LeaveCriticalSection( &map->cs );
            return E_OUTOFMEMORY;
        }
        memcpy( nv, e->value, oldlen * sizeof(WCHAR) );
        memcpy( nv + oldlen, sep, seplen * sizeof(WCHAR) );
        memcpy( nv + oldlen + seplen, value, vlen * sizeof(WCHAR) );
        nv[oldlen + seplen + vlen] = 0;
        free( e->value );
        e->value = nv;
        LeaveCriticalSection( &map->cs );
        return S_OK;
    }
    LeaveCriticalSection( &map->cs );
    return map_set_raw( map, name, value, NULL );
}

static void map_clear_entries( struct header_map *map )
{
    struct header_entry *e, *next;
    LIST_FOR_EACH_ENTRY_SAFE( e, next, &map->entries, struct header_entry, entry )
    {
        list_remove( &e->entry );
        free( e->name );
        free( e->value );
        free( e );
    }
}

static HRESULT map_to_string( struct header_map *map, HSTRING *out )
{
    struct header_entry *e;
    WCHAR *buf = NULL;
    SIZE_T total = 0, pos = 0;
    HRESULT hr;

    if (!out) return E_POINTER;
    EnterCriticalSection( &map->cs );
    LIST_FOR_EACH_ENTRY( e, &map->entries, struct header_entry, entry )
        total += wcslen( e->name ) + 2 + wcslen( e->value ) + 2;
    if (!total)
    {
        LeaveCriticalSection( &map->cs );
        return WindowsCreateString( L"", 0, out );
    }
    if (!(buf = malloc( (total + 1) * sizeof(WCHAR) )))
    {
        LeaveCriticalSection( &map->cs );
        return E_OUTOFMEMORY;
    }
    LIST_FOR_EACH_ENTRY( e, &map->entries, struct header_entry, entry )
    {
        SIZE_T nlen = wcslen( e->name ), vlen = wcslen( e->value );
        memcpy( buf + pos, e->name, nlen * sizeof(WCHAR) ); pos += nlen;
        buf[pos++] = ':'; buf[pos++] = ' ';
        memcpy( buf + pos, e->value, vlen * sizeof(WCHAR) ); pos += vlen;
        buf[pos++] = '\r'; buf[pos++] = '\n';
    }
    buf[pos] = 0;
    LeaveCriticalSection( &map->cs );
    hr = WindowsCreateString( buf, pos, out );
    free( buf );
    return hr;
}

/* ---- Base64 helpers for Content-MD5 ---- */

static const char b64_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static int b64_val( WCHAR c )
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static HRESULT base64_encode( const BYTE *in, UINT32 len, WCHAR **out )
{
    UINT32 olen = ((len + 2) / 3) * 4;
    WCHAR *buf;
    UINT32 i, j;

    if (!(buf = malloc( (olen + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    for (i = 0, j = 0; i < len; i += 3)
    {
        UINT32 a = in[i];
        UINT32 b = (i + 1 < len) ? in[i + 1] : 0;
        UINT32 c = (i + 2 < len) ? in[i + 2] : 0;
        UINT32 triple = (a << 16) | (b << 8) | c;
        buf[j++] = (WCHAR)b64_chars[(triple >> 18) & 0x3f];
        buf[j++] = (WCHAR)b64_chars[(triple >> 12) & 0x3f];
        buf[j++] = (i + 1 < len) ? (WCHAR)b64_chars[(triple >> 6) & 0x3f] : '=';
        buf[j++] = (i + 2 < len) ? (WCHAR)b64_chars[triple & 0x3f] : '=';
    }
    buf[j] = 0;
    *out = buf;
    return S_OK;
}

static HRESULT base64_decode( const WCHAR *in, BYTE **out, UINT32 *out_len )
{
    UINT32 len = wcslen( in ), i, j = 0, olen;
    BYTE *buf;

    *out = NULL;
    *out_len = 0;
    if (!len) return S_OK;
    if (len % 4) return E_INVALIDARG;
    olen = (len / 4) * 3;
    if (in[len - 1] == '=') olen--;
    if (in[len - 2] == '=') olen--;
    if (!(buf = malloc( olen ? olen : 1 ))) return E_OUTOFMEMORY;
    for (i = 0; i < len; i += 4)
    {
        int a = b64_val( in[i] );
        int b = b64_val( in[i + 1] );
        int c, d;
        UINT32 triple;
        BOOL is_last = (i + 4 == len);
        if (in[i + 2] == '=')
        {
            if (!is_last || in[i + 3] != '=') { free( buf ); return E_INVALIDARG; }
            c = d = 0;
        }
        else if (in[i + 3] == '=')
        {
            if (!is_last) { free( buf ); return E_INVALIDARG; }
            c = b64_val( in[i + 2] );
            d = 0;
        }
        else
        {
            c = b64_val( in[i + 2] );
            d = b64_val( in[i + 3] );
        }
        if (a < 0 || b < 0 || c < 0 || d < 0) { free( buf ); return E_INVALIDARG; }
        triple = ((UINT32)a << 18) | ((UINT32)b << 12) | ((UINT32)c << 6) | (UINT32)d;
        if (j < olen) buf[j++] = (triple >> 16) & 0xff;
        if (j < olen) buf[j++] = (triple >> 8) & 0xff;
        if (j < olen) buf[j++] = triple & 0xff;
    }
    *out = buf;
    *out_len = olen;
    return S_OK;
}

/* ---- IKeyValuePair<HSTRING, HSTRING> + IMapView + IIterator ---- */

struct hpair
{
    IKeyValuePair_HSTRING_HSTRING IKeyValuePair_iface;
    LONG ref;
    WCHAR *key;
    WCHAR *value;
};

static HRESULT WINAPI hpair_QueryInterface( IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyValuePair_HSTRING_HSTRING ))
    { IKeyValuePair_HSTRING_HSTRING_AddRef( (*out = iface) ); return S_OK; }
    return E_NOINTERFACE;
}
static ULONG WINAPI hpair_AddRef( IKeyValuePair_HSTRING_HSTRING *iface )
{ return InterlockedIncrement( &CONTAINING_RECORD( iface, struct hpair, IKeyValuePair_iface )->ref ); }
static ULONG WINAPI hpair_Release( IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct hpair *impl = CONTAINING_RECORD( iface, struct hpair, IKeyValuePair_iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) { free( impl->key ); free( impl->value ); free( impl ); }
    return ref;
}
static HRESULT WINAPI hpair_GetIids( IKeyValuePair_HSTRING_HSTRING *iface, ULONG *c, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( sizeof(*l) ))) return E_OUTOFMEMORY;
    *l = IID_IKeyValuePair_HSTRING_HSTRING; *c = 1; *iids = l; return S_OK;
}
static HRESULT WINAPI hpair_GetRuntimeClassName( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *n )
{ return create_hstring_literal( L"Windows.Foundation.Collections.IKeyValuePair`2<String,String>", n ); }
static HRESULT WINAPI hpair_GetTrustLevel( IKeyValuePair_HSTRING_HSTRING *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hpair_get_Key( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *k )
{
    struct hpair *impl = CONTAINING_RECORD( iface, struct hpair, IKeyValuePair_iface );
    return WindowsCreateString( impl->key, wcslen( impl->key ), k );
}
static HRESULT WINAPI hpair_get_Value( IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *v )
{
    struct hpair *impl = CONTAINING_RECORD( iface, struct hpair, IKeyValuePair_iface );
    return WindowsCreateString( impl->value, wcslen( impl->value ), v );
}
static const IKeyValuePair_HSTRING_HSTRINGVtbl hpair_vtbl =
{
    hpair_QueryInterface, hpair_AddRef, hpair_Release,
    hpair_GetIids, hpair_GetRuntimeClassName, hpair_GetTrustLevel,
    hpair_get_Key, hpair_get_Value,
};

static HRESULT hpair_create( const WCHAR *k, const WCHAR *v, IKeyValuePair_HSTRING_HSTRING **out )
{
    struct hpair *p = calloc( 1, sizeof(*p) );
    if (!p) return E_OUTOFMEMORY;
    p->IKeyValuePair_iface.lpVtbl = &hpair_vtbl;
    p->ref = 1;
    p->key = wcsdup_len( k, wcslen( k ) );
    p->value = wcsdup_len( v, wcslen( v ) );
    if (!p->key || !p->value) { free( p->key ); free( p->value ); free( p ); return E_OUTOFMEMORY; }
    *out = &p->IKeyValuePair_iface;
    return S_OK;
}

struct hkv_snapshot
{
    IKeyValuePair_HSTRING_HSTRING **pairs;
    UINT32 count;
};

struct hmap_iter
{
    IIterator_IKeyValuePair_HSTRING_HSTRING IIterator_iface;
    LONG ref;
    IKeyValuePair_HSTRING_HSTRING **pairs;
    UINT32 count;
    UINT32 index;
};

static HRESULT WINAPI hmiter_QueryInterface( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_IKeyValuePair_HSTRING_HSTRING ))
    { IIterator_IKeyValuePair_HSTRING_HSTRING_AddRef( (*out = iface) ); return S_OK; }
    return E_NOINTERFACE;
}
static ULONG WINAPI hmiter_AddRef( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{ return InterlockedIncrement( &CONTAINING_RECORD( iface, struct hmap_iter, IIterator_iface )->ref ); }
static ULONG WINAPI hmiter_Release( IIterator_IKeyValuePair_HSTRING_HSTRING *iface )
{
    struct hmap_iter *it = CONTAINING_RECORD( iface, struct hmap_iter, IIterator_iface );
    ULONG ref = InterlockedDecrement( &it->ref );
    if (!ref)
    {
        UINT32 i;
        for (i = 0; i < it->count; i++) IKeyValuePair_HSTRING_HSTRING_Release( it->pairs[i] );
        free( it->pairs );
        free( it );
    }
    return ref;
}
static HRESULT WINAPI hmiter_GetIids( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, ULONG *c, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( sizeof(*l) ))) return E_OUTOFMEMORY;
    *l = IID_IIterator_IKeyValuePair_HSTRING_HSTRING; *c = 1; *iids = l; return S_OK;
}
static HRESULT WINAPI hmiter_GetRuntimeClassName( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *n )
{ return create_hstring_literal( L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String,String>>", n ); }
static HRESULT WINAPI hmiter_GetTrustLevel( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hmiter_get_Current( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, IKeyValuePair_HSTRING_HSTRING **v )
{
    struct hmap_iter *it = CONTAINING_RECORD( iface, struct hmap_iter, IIterator_iface );
    if (!v) return E_POINTER;
    if (it->index >= it->count) { *v = NULL; return E_BOUNDS; }
    IKeyValuePair_HSTRING_HSTRING_AddRef( (*v = it->pairs[it->index]) );
    return S_OK;
}
static HRESULT WINAPI hmiter_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *v )
{
    struct hmap_iter *it = CONTAINING_RECORD( iface, struct hmap_iter, IIterator_iface );
    *v = it->index < it->count;
    return S_OK;
}
static HRESULT WINAPI hmiter_MoveNext( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, boolean *v )
{
    struct hmap_iter *it = CONTAINING_RECORD( iface, struct hmap_iter, IIterator_iface );
    if (it->index < it->count) it->index++;
    *v = it->index < it->count;
    return S_OK;
}
static HRESULT WINAPI hmiter_GetMany( IIterator_IKeyValuePair_HSTRING_HSTRING *iface, UINT32 cap,
                                      IKeyValuePair_HSTRING_HSTRING **items, UINT32 *actual )
{
    struct hmap_iter *it = CONTAINING_RECORD( iface, struct hmap_iter, IIterator_iface );
    UINT32 n = 0;
    if (!actual) return E_POINTER;
    while (n < cap && it->index < it->count)
    {
        items[n] = it->pairs[it->index++];
        IKeyValuePair_HSTRING_HSTRING_AddRef( items[n] );
        n++;
    }
    *actual = n;
    return S_OK;
}
static const IIterator_IKeyValuePair_HSTRING_HSTRINGVtbl hmiter_vtbl =
{
    hmiter_QueryInterface, hmiter_AddRef, hmiter_Release,
    hmiter_GetIids, hmiter_GetRuntimeClassName, hmiter_GetTrustLevel,
    hmiter_get_Current, hmiter_get_HasCurrent, hmiter_MoveNext, hmiter_GetMany,
};

static HRESULT map_snapshot_pairs( struct header_map *map, IKeyValuePair_HSTRING_HSTRING ***out_pairs, UINT32 *out_count )
{
    struct header_entry *e;
    IKeyValuePair_HSTRING_HSTRING **arr = NULL;
    UINT32 count = 0, i = 0;
    HRESULT hr = S_OK;

    *out_pairs = NULL;
    *out_count = 0;
    EnterCriticalSection( &map->cs );
    LIST_FOR_EACH_ENTRY( e, &map->entries, struct header_entry, entry ) count++;
    if (count)
    {
        if (!(arr = calloc( count, sizeof(*arr) ))) hr = E_OUTOFMEMORY;
        else
        {
            LIST_FOR_EACH_ENTRY( e, &map->entries, struct header_entry, entry )
            {
                if (FAILED(hr = hpair_create( e->name, e->value, &arr[i] ))) break;
                i++;
            }
        }
    }
    LeaveCriticalSection( &map->cs );
    if (FAILED(hr))
    {
        while (i)
        {
            i--;
            IKeyValuePair_HSTRING_HSTRING_Release( arr[i] );
        }
        free( arr );
        return hr;
    }
    *out_pairs = arr;
    *out_count = count;
    return S_OK;
}

/* IMapView<HSTRING, HSTRING> snapshot */
struct hmap_view
{
    IMapView_HSTRING_HSTRING IMapView_iface;
    IIterable_IKeyValuePair_HSTRING_HSTRING IIterable_iface;
    LONG ref;
    IKeyValuePair_HSTRING_HSTRING **pairs;
    UINT32 count;
};

static inline struct hmap_view *mv_from_IMapView( IMapView_HSTRING_HSTRING *iface )
{ return CONTAINING_RECORD( iface, struct hmap_view, IMapView_iface ); }

static HRESULT WINAPI hmv_QueryInterface( IMapView_HSTRING_HSTRING *iface, REFIID iid, void **out )
{
    struct hmap_view *impl = mv_from_IMapView( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMapView_HSTRING_HSTRING ))
        *out = &impl->IMapView_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING ))
        *out = &impl->IIterable_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI hmv_AddRef( IMapView_HSTRING_HSTRING *iface ) { return InterlockedIncrement( &mv_from_IMapView( iface )->ref ); }
static ULONG WINAPI hmv_Release( IMapView_HSTRING_HSTRING *iface )
{
    struct hmap_view *impl = mv_from_IMapView( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref)
    {
        UINT32 i;
        for (i = 0; i < impl->count; i++) IKeyValuePair_HSTRING_HSTRING_Release( impl->pairs[i] );
        free( impl->pairs );
        free( impl );
    }
    return ref;
}
static HRESULT WINAPI hmv_GetIids( IMapView_HSTRING_HSTRING *iface, ULONG *c, IID **iids )
{
    IID *l;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = IID_IMapView_HSTRING_HSTRING; l[1] = IID_IIterable_IKeyValuePair_HSTRING_HSTRING;
    *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI hmv_GetRuntimeClassName( IMapView_HSTRING_HSTRING *iface, HSTRING *n )
{ return create_hstring_literal( L"Windows.Foundation.Collections.IMapView`2<String,String>", n ); }
static HRESULT WINAPI hmv_GetTrustLevel( IMapView_HSTRING_HSTRING *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hmv_Lookup( IMapView_HSTRING_HSTRING *iface, HSTRING key, HSTRING *val )
{
    struct hmap_view *impl = mv_from_IMapView( iface );
    const WCHAR *k = WindowsGetStringRawBuffer( key, NULL );
    UINT32 i;
    if (!val) return E_POINTER;
    *val = NULL;
    for (i = 0; i < impl->count; i++)
    {
        struct hpair *p = CONTAINING_RECORD( impl->pairs[i], struct hpair, IKeyValuePair_iface );
        if (k && !wcsicmp( p->key, k )) return WindowsCreateString( p->value, wcslen( p->value ), val );
    }
    return E_BOUNDS;
}
static HRESULT WINAPI hmv_get_Size( IMapView_HSTRING_HSTRING *iface, UINT32 *size )
{ if (!size) return E_POINTER; *size = mv_from_IMapView( iface )->count; return S_OK; }
static HRESULT WINAPI hmv_HasKey( IMapView_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    struct hmap_view *impl = mv_from_IMapView( iface );
    const WCHAR *k = WindowsGetStringRawBuffer( key, NULL );
    UINT32 i;
    if (!found) return E_POINTER;
    *found = FALSE;
    for (i = 0; i < impl->count; i++)
    {
        struct hpair *p = CONTAINING_RECORD( impl->pairs[i], struct hpair, IKeyValuePair_iface );
        if (k && !wcsicmp( p->key, k )) { *found = TRUE; break; }
    }
    return S_OK;
}
static HRESULT WINAPI hmv_Split( IMapView_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **first, IMapView_HSTRING_HSTRING **second )
{
    if (first) *first = NULL;
    if (second) *second = NULL;
    return S_OK;
}
static const IMapView_HSTRING_HSTRINGVtbl hmv_vtbl =
{
    hmv_QueryInterface, hmv_AddRef, hmv_Release,
    hmv_GetIids, hmv_GetRuntimeClassName, hmv_GetTrustLevel,
    hmv_Lookup, hmv_get_Size, hmv_HasKey, hmv_Split,
};

DEFINE_IINSPECTABLE_( hmvi, IIterable_IKeyValuePair_HSTRING_HSTRING, struct hmap_view, impl_from_IIterable_IKeyValuePair_HSTRING_HSTRING, IIterable_iface, &impl->IMapView_iface )
static HRESULT WINAPI hmvi_First( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, IIterator_IKeyValuePair_HSTRING_HSTRING **first )
{
    struct hmap_view *mv = impl_from_IIterable_IKeyValuePair_HSTRING_HSTRING( iface );
    struct hmap_iter *it;
    UINT32 i;
    if (!first) return E_POINTER;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_iface.lpVtbl = &hmiter_vtbl;
    it->ref = 1;
    if (mv->count)
    {
        if (!(it->pairs = malloc( mv->count * sizeof(*it->pairs) ))) { free( it ); return E_OUTOFMEMORY; }
        for (i = 0; i < mv->count; i++)
        {
            it->pairs[i] = mv->pairs[i];
            IKeyValuePair_HSTRING_HSTRING_AddRef( it->pairs[i] );
        }
        it->count = mv->count;
    }
    *first = &it->IIterator_iface;
    return S_OK;
}
static const IIterable_IKeyValuePair_HSTRING_HSTRINGVtbl hmvi_vtbl =
{
    hmvi_QueryInterface, hmvi_AddRef, hmvi_Release,
    hmvi_GetIids, hmvi_GetRuntimeClassName, hmvi_GetTrustLevel,
    hmvi_First,
};

/* ---- Shared IInspectable / IMap<HSTRING,HSTRING> / IIterable / IStringable for header collections ---- */

static HRESULT WINAPI hmap_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct header_map *map = map_from_primary( iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, map->primary_iid ))
        *out = &map->primary_iface;
    else if (IsEqualGUID( iid, &IID_IMap_HSTRING_HSTRING ))
        *out = &map->IMap_HSTRING_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_HSTRING ))
        *out = &map->IIterable_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &map->IStringable_iface;
    else
        return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI hmap_AddRef( IInspectable *iface ) { return InterlockedIncrement( &map_from_primary( iface )->ref ); }
static ULONG WINAPI hmap_Release( IInspectable *iface )
{
    struct header_map *map = map_from_primary( iface );
    ULONG ref = InterlockedDecrement( &map->ref );
    if (!ref)
    {
        map_clear_entries( map );
        DeleteCriticalSection( &map->cs );
        free( map );
    }
    return ref;
}
static HRESULT WINAPI hmap_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    struct header_map *map = map_from_primary( iface );
    IID *list;
    if (!count || !iids) return E_POINTER;
    if (!(list = CoTaskMemAlloc( 4 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = *map->primary_iid;
    list[1] = IID_IMap_HSTRING_HSTRING;
    list[2] = IID_IIterable_IKeyValuePair_HSTRING_HSTRING;
    list[3] = IID_IStringable;
    *count = 4; *iids = list; return S_OK;
}
static HRESULT WINAPI hmap_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    struct header_map *map = map_from_primary( iface );
    if (!name) return E_POINTER;
    return WindowsCreateString( map->class_name, wcslen( map->class_name ), name );
}
static HRESULT WINAPI hmap_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{ if (!level) return E_POINTER; *level = BaseTrust; return S_OK; }

/* IMap<HSTRING, HSTRING> */
static HRESULT WINAPI imap_QueryInterface( IMap_HSTRING_HSTRING *iface, REFIID iid, void **out )
{ return hmap_QueryInterface( &map_from_IMap( iface )->primary_iface, iid, out ); }
static ULONG WINAPI imap_AddRef( IMap_HSTRING_HSTRING *iface ) { return hmap_AddRef( &map_from_IMap( iface )->primary_iface ); }
static ULONG WINAPI imap_Release( IMap_HSTRING_HSTRING *iface ) { return hmap_Release( &map_from_IMap( iface )->primary_iface ); }
static HRESULT WINAPI imap_GetIids( IMap_HSTRING_HSTRING *iface, ULONG *c, IID **i ) { return hmap_GetIids( &map_from_IMap( iface )->primary_iface, c, i ); }
static HRESULT WINAPI imap_GetRuntimeClassName( IMap_HSTRING_HSTRING *iface, HSTRING *n ) { return hmap_GetRuntimeClassName( &map_from_IMap( iface )->primary_iface, n ); }
static HRESULT WINAPI imap_GetTrustLevel( IMap_HSTRING_HSTRING *iface, TrustLevel *l ) { return hmap_GetTrustLevel( &map_from_IMap( iface )->primary_iface, l ); }

static HRESULT WINAPI imap_Lookup( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING *value )
{
    struct header_map *map = map_from_IMap( iface );
    WCHAR *k = NULL, *v = NULL;
    HRESULT hr;
    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = wcsdup_hstring( key, &k ))) return hr;
    hr = map_get_raw( map, k, &v );
    free( k );
    if (SUCCEEDED(hr) && v) { hr = WindowsCreateString( v, wcslen( v ), value ); free( v ); }
    else if (SUCCEEDED(hr)) hr = E_BOUNDS;
    return hr;
}
static HRESULT WINAPI imap_get_Size( IMap_HSTRING_HSTRING *iface, UINT32 *size )
{
    struct header_map *map = map_from_IMap( iface );
    struct header_entry *e;
    UINT32 count = 0;
    if (!size) return E_POINTER;
    EnterCriticalSection( &map->cs );
    LIST_FOR_EACH_ENTRY( e, &map->entries, struct header_entry, entry ) count++;
    LeaveCriticalSection( &map->cs );
    *size = count;
    return S_OK;
}
static HRESULT WINAPI imap_HasKey( IMap_HSTRING_HSTRING *iface, HSTRING key, boolean *found )
{
    struct header_map *map = map_from_IMap( iface );
    const WCHAR *k = WindowsGetStringRawBuffer( key, NULL );
    if (!found) return E_POINTER;
    *found = FALSE;
    if (!k) return S_OK;
    EnterCriticalSection( &map->cs );
    *found = find_entry( map, k ) != NULL;
    LeaveCriticalSection( &map->cs );
    return S_OK;
}
static HRESULT WINAPI imap_GetView( IMap_HSTRING_HSTRING *iface, IMapView_HSTRING_HSTRING **view )
{
    struct header_map *map = map_from_IMap( iface );
    struct hmap_view *mv;
    HRESULT hr;
    if (!view) return E_POINTER;
    *view = NULL;
    if (!(mv = calloc( 1, sizeof(*mv) ))) return E_OUTOFMEMORY;
    mv->IMapView_iface.lpVtbl = &hmv_vtbl;
    mv->IIterable_iface.lpVtbl = &hmvi_vtbl;
    mv->ref = 1;
    if (FAILED(hr = map_snapshot_pairs( map, &mv->pairs, &mv->count ))) { free( mv ); return hr; }
    *view = &mv->IMapView_iface;
    return S_OK;
}
static HRESULT WINAPI imap_Insert( IMap_HSTRING_HSTRING *iface, HSTRING key, HSTRING value, boolean *replaced )
{
    struct header_map *map = map_from_IMap( iface );
    WCHAR *k = NULL, *v = NULL;
    BOOL rep = FALSE;
    HRESULT hr;
    if (!replaced) return E_POINTER;
    *replaced = FALSE;
    if (FAILED(hr = wcsdup_hstring( key, &k ))) return hr;
    if (!is_http_token( k, wcslen( k ) )) { free( k ); return E_INVALIDARG; }
    if (FAILED(hr = wcsdup_hstring( value, &v ))) { free( k ); return hr; }
    if (!is_valid_header_value( v, wcslen( v ) )) { free( k ); free( v ); return E_INVALIDARG; }
    hr = map_set_raw( map, k, v, &rep );
    free( k ); free( v );
    *replaced = !!rep;
    return hr;
}
static HRESULT WINAPI imap_Remove( IMap_HSTRING_HSTRING *iface, HSTRING key )
{
    struct header_map *map = map_from_IMap( iface );
    const WCHAR *k = WindowsGetStringRawBuffer( key, NULL );
    struct header_entry *e;
    if (!k) return E_INVALIDARG;
    EnterCriticalSection( &map->cs );
    if (!(e = find_entry( map, k )))
    {
        LeaveCriticalSection( &map->cs );
        return E_BOUNDS;
    }
    list_remove( &e->entry );
    free( e->name );
    free( e->value );
    free( e );
    LeaveCriticalSection( &map->cs );
    return S_OK;
}
static HRESULT WINAPI imap_Clear( IMap_HSTRING_HSTRING *iface )
{
    struct header_map *map = map_from_IMap( iface );
    EnterCriticalSection( &map->cs );
    map_clear_entries( map );
    LeaveCriticalSection( &map->cs );
    return S_OK;
}
static const IMap_HSTRING_HSTRINGVtbl imap_vtbl =
{
    imap_QueryInterface, imap_AddRef, imap_Release,
    imap_GetIids, imap_GetRuntimeClassName, imap_GetTrustLevel,
    imap_Lookup, imap_get_Size, imap_HasKey, imap_GetView,
    imap_Insert, imap_Remove, imap_Clear,
};

static HRESULT WINAPI hmap_iter_QueryInterface( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, REFIID iid, void **out )
{ return hmap_QueryInterface( &map_from_IIterable( iface )->primary_iface, iid, out ); }
static ULONG WINAPI hmap_iter_AddRef( IIterable_IKeyValuePair_HSTRING_HSTRING *iface ) { return hmap_AddRef( &map_from_IIterable( iface )->primary_iface ); }
static ULONG WINAPI hmap_iter_Release( IIterable_IKeyValuePair_HSTRING_HSTRING *iface ) { return hmap_Release( &map_from_IIterable( iface )->primary_iface ); }
static HRESULT WINAPI hmap_iter_GetIids( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, ULONG *c, IID **i ) { return hmap_GetIids( &map_from_IIterable( iface )->primary_iface, c, i ); }
static HRESULT WINAPI hmap_iter_GetRuntimeClassName( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, HSTRING *n ) { return hmap_GetRuntimeClassName( &map_from_IIterable( iface )->primary_iface, n ); }
static HRESULT WINAPI hmap_iter_GetTrustLevel( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, TrustLevel *l ) { return hmap_GetTrustLevel( &map_from_IIterable( iface )->primary_iface, l ); }
static HRESULT WINAPI hmap_iter_First( IIterable_IKeyValuePair_HSTRING_HSTRING *iface, IIterator_IKeyValuePair_HSTRING_HSTRING **first )
{
    struct header_map *map = map_from_IIterable( iface );
    struct hmap_iter *it;
    HRESULT hr;
    if (!first) return E_POINTER;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_iface.lpVtbl = &hmiter_vtbl;
    it->ref = 1;
    if (FAILED(hr = map_snapshot_pairs( map, &it->pairs, &it->count ))) { free( it ); return hr; }
    *first = &it->IIterator_iface;
    return S_OK;
}
static const IIterable_IKeyValuePair_HSTRING_HSTRINGVtbl hmap_iter_vtbl =
{
    hmap_iter_QueryInterface, hmap_iter_AddRef, hmap_iter_Release,
    hmap_iter_GetIids, hmap_iter_GetRuntimeClassName, hmap_iter_GetTrustLevel,
    hmap_iter_First,
};

static HRESULT WINAPI hmap_str_QueryInterface( IStringable *iface, REFIID iid, void **out )
{ return hmap_QueryInterface( &map_from_IStringable( iface )->primary_iface, iid, out ); }
static ULONG WINAPI hmap_str_AddRef( IStringable *iface ) { return hmap_AddRef( &map_from_IStringable( iface )->primary_iface ); }
static ULONG WINAPI hmap_str_Release( IStringable *iface ) { return hmap_Release( &map_from_IStringable( iface )->primary_iface ); }
static HRESULT WINAPI hmap_str_GetIids( IStringable *iface, ULONG *c, IID **i ) { return hmap_GetIids( &map_from_IStringable( iface )->primary_iface, c, i ); }
static HRESULT WINAPI hmap_str_GetRuntimeClassName( IStringable *iface, HSTRING *n ) { return hmap_GetRuntimeClassName( &map_from_IStringable( iface )->primary_iface, n ); }
static HRESULT WINAPI hmap_str_GetTrustLevel( IStringable *iface, TrustLevel *l ) { return hmap_GetTrustLevel( &map_from_IStringable( iface )->primary_iface, l ); }
static HRESULT WINAPI hmap_str_ToString( IStringable *iface, HSTRING *value )
{ return map_to_string( map_from_IStringable( iface ), value ); }
static const IStringableVtbl hmap_str_vtbl =
{
    hmap_str_QueryInterface, hmap_str_AddRef, hmap_str_Release,
    hmap_str_GetIids, hmap_str_GetRuntimeClassName, hmap_str_GetTrustLevel,
    hmap_str_ToString,
};

static HRESULT map_append_method( struct header_map *map, HSTRING name, HSTRING value )
{
    WCHAR *n, *v;
    HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( name, &n ))) return hr;
    if (!is_http_token( n, wcslen( n ) )) { free( n ); return E_INVALIDARG; }
    if (FAILED(hr = wcsdup_hstring( value, &v ))) { free( n ); return hr; }
    if (!is_valid_header_value( v, wcslen( v ) )) { free( n ); free( v ); return E_INVALIDARG; }
    hr = map_append_raw( map, n, v );
    free( n ); free( v );
    return hr;
}

static HRESULT map_try_append( struct header_map *map, HSTRING name, HSTRING value, boolean *result )
{
    if (!result) return E_POINTER;
    *result = SUCCEEDED(map_append_method( map, name, value ));
    return S_OK;
}

/* ---- Generic live header value collection (single source of truth in header_map) ---- */

struct hcol_ops
{
    const IID *col_iid;
    const IID *vec_iid;
    const IID *iter_iid;
    const IID *view_iid;
    const IID *itr_iid;
    const WCHAR *class_name;
    const WCHAR *vec_class_name;
    const WCHAR *view_class_name;
    const WCHAR *itr_class_name;
    WCHAR sep_char; /* ',' or ';' or ' ' */
    const WCHAR *join_sep; /* ", " or "; " or " " */
    HRESULT (*parse_one)( HSTRING input, IUnknown **out );
    HRESULT (*format_one)( IUnknown *item, HSTRING *out );
};

struct hcol
{
    IInspectable col_iface;
    IInspectable vec_iface;
    IInspectable iter_iface;
    IStringable str_iface;
    LONG ref;
    struct header_map *map;
    const WCHAR *header_name;
    const struct hcol_ops *ops;
};

struct hcol_view
{
    IInspectable view_iface;
    IInspectable iter_iface;
    LONG ref;
    const struct hcol_ops *ops;
    IUnknown **items;
    UINT32 count;
};

struct hcol_iter
{
    IInspectable itr_iface;
    LONG ref;
    const struct hcol_ops *ops;
    IUnknown **items;
    UINT32 count;
    UINT32 index;
};

static HRESULT default_format_stringable( IUnknown *item, HSTRING *out )
{
    IStringable *st;
    HRESULT hr = IUnknown_QueryInterface( item, &IID_IStringable, (void **)&st );
    if (SUCCEEDED(hr)) { hr = IStringable_ToString( st, out ); IStringable_Release( st ); }
    return hr;
}

static HRESULT hcol_load_items( struct hcol *col, IUnknown ***out_items, UINT32 *out_count )
{
    WCHAR *raw = NULL;
    IUnknown **arr = NULL;
    UINT32 count = 0, cap = 0;
    const WCHAR *p, *end;
    HRESULT hr = S_OK;

    *out_items = NULL;
    *out_count = 0;
    map_get_raw( col->map, col->header_name, &raw );
    if (!raw || !*raw) { free( raw ); return S_OK; }

    p = raw;
    end = raw + wcslen( raw );
    while (p < end)
    {
        const WCHAR *start, *tok_end;
        BOOL in_quote = FALSE, in_comment = FALSE;
        WCHAR *seg;
        HSTRING hseg;
        IUnknown *item = NULL;

        while (p < end && (*p == ' ' || *p == '\t' || *p == col->ops->sep_char)) p++;
        if (p >= end) break;
        start = p;
        if (col->ops->sep_char == ' ' && *p == '(')
        {
            while (p < end && *p != ')') p++;
            if (p < end) p++;
        }
        else
        {
            while (p < end)
            {
                if (*p == '"' && !in_comment && (p == start || p[-1] != '\\')) in_quote = !in_quote;
                else if (*p == '(' && !in_quote && col->ops->sep_char == ' ') in_comment = TRUE;
                else if (*p == ')' && in_comment) in_comment = FALSE;
                else if (*p == col->ops->sep_char && !in_quote && !in_comment) break;
                p++;
            }
        }
        tok_end = p;
        http_trim_ows( &start, &tok_end );
        if (tok_end <= start) continue;
        if (!(seg = wcsdup_len( start, (SIZE_T)(tok_end - start) ))) { hr = E_OUTOFMEMORY; break; }
        hr = WindowsCreateString( seg, wcslen( seg ), &hseg );
        free( seg );
        if (FAILED(hr)) break;
        if (SUCCEEDED(col->ops->parse_one( hseg, &item )) && item)
        {
            if (count == cap)
            {
                UINT32 ncap = cap ? cap * 2 : 4;
                IUnknown **tmp = realloc( arr, ncap * sizeof(*arr) );
                if (!tmp) { IUnknown_Release( item ); WindowsDeleteString( hseg ); hr = E_OUTOFMEMORY; break; }
                arr = tmp; cap = ncap;
            }
            arr[count++] = item;
        }
        WindowsDeleteString( hseg );
    }
    free( raw );
    if (FAILED(hr))
    {
        while (count)
        {
            count--;
            IUnknown_Release( arr[count] );
        }
        free( arr );
        return hr;
    }
    *out_items = arr;
    *out_count = count;
    return S_OK;
}

static void free_item_array( IUnknown **items, UINT32 count )
{
    UINT32 i;
    for (i = 0; i < count; i++) if (items[i]) IUnknown_Release( items[i] );
    free( items );
}

static HRESULT hcol_store_items( struct hcol *col, IUnknown **items, UINT32 count )
{
    WCHAR *buf = NULL;
    SIZE_T len = 0, cap = 0;
    SIZE_T seplen = wcslen( col->ops->join_sep );
    UINT32 i;
    HRESULT hr = S_OK;

    if (!count) return map_set_raw( col->map, col->header_name, NULL, NULL );
    if (!items) return E_POINTER;

    for (i = 0; i < count; i++)
    {
        HSTRING hs = NULL;
        const WCHAR *raw;
        UINT32 slen = 0;
        SIZE_T add;
        if (FAILED(hr = col->ops->format_one( items[i], &hs ))) break;
        raw = WindowsGetStringRawBuffer( hs, &slen );
        add = (i ? seplen : 0) + slen;
        if (add + 1 < add || len + add + 1 < len)
        {
            WindowsDeleteString( hs );
            hr = E_OUTOFMEMORY;
            break;
        }
        if (len + add + 1 > cap)
        {
            SIZE_T needed = len + add + 1;
            SIZE_T ncap = cap ? cap : 64;
            WCHAR *tmp;
            while (ncap < needed)
            {
                if (ncap > SIZE_MAX / 2) { ncap = needed; break; }
                ncap *= 2;
            }
            if (ncap > SIZE_MAX / sizeof(WCHAR) || !(tmp = realloc( buf, ncap * sizeof(WCHAR) )))
            { WindowsDeleteString( hs ); hr = E_OUTOFMEMORY; break; }
            buf = tmp; cap = ncap;
        }
        if (i) { memcpy( buf + len, col->ops->join_sep, seplen * sizeof(WCHAR) ); len += seplen; }
        memcpy( buf + len, raw, slen * sizeof(WCHAR) );
        len += slen;
        buf[len] = 0;
        WindowsDeleteString( hs );
    }
    if (SUCCEEDED(hr)) hr = map_set_raw( col->map, col->header_name, buf, NULL );
    free( buf );
    return hr;
}

/* Iterator */
static HRESULT WINAPI hcit_QI( IInspectable *iface, REFIID iid, void **out )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, it->ops->itr_iid ))
    { IInspectable_AddRef( (*out = iface) ); return S_OK; }
    return E_NOINTERFACE;
}
static ULONG WINAPI hcit_AddRef( IInspectable *iface )
{ return InterlockedIncrement( &CONTAINING_RECORD( iface, struct hcol_iter, itr_iface )->ref ); }
static ULONG WINAPI hcit_Release( IInspectable *iface )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    ULONG ref = InterlockedDecrement( &it->ref );
    if (!ref) { free_item_array( it->items, it->count ); free( it ); }
    return ref;
}
static HRESULT WINAPI hcit_GetIids( IInspectable *iface, ULONG *c, IID **iids )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    IID *l;
    if (!(l = CoTaskMemAlloc( sizeof(*l) ))) return E_OUTOFMEMORY;
    *l = *it->ops->itr_iid; *c = 1; *iids = l; return S_OK;
}
static HRESULT WINAPI hcit_GetRCN( IInspectable *iface, HSTRING *n )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    return WindowsCreateString( it->ops->itr_class_name, wcslen( it->ops->itr_class_name ), n );
}
static HRESULT WINAPI hcit_GetTL( IInspectable *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hcit_get_Current( IInspectable *iface, IUnknown **v )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    if (!v) return E_POINTER;
    if (it->index >= it->count) { *v = NULL; return E_BOUNDS; }
    *v = it->items[it->index];
    IUnknown_AddRef( *v );
    return S_OK;
}
static HRESULT WINAPI hcit_get_HasCurrent( IInspectable *iface, boolean *v )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    *v = it->index < it->count;
    return S_OK;
}
static HRESULT WINAPI hcit_MoveNext( IInspectable *iface, boolean *v )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    if (it->index < it->count) it->index++;
    *v = it->index < it->count;
    return S_OK;
}
static HRESULT WINAPI hcit_GetMany( IInspectable *iface, UINT32 cap, IUnknown **items, UINT32 *actual )
{
    struct hcol_iter *it = CONTAINING_RECORD( iface, struct hcol_iter, itr_iface );
    UINT32 n = 0;
    if (!actual) return E_POINTER;
    while (n < cap && it->index < it->count)
    {
        items[n] = it->items[it->index++];
        IUnknown_AddRef( items[n] );
        n++;
    }
    *actual = n;
    return S_OK;
}
static const IIterator_HttpNameValueHeaderValueVtbl hcit_vtbl =
{
    (void *)hcit_QI, (void *)hcit_AddRef, (void *)hcit_Release,
    (void *)hcit_GetIids, (void *)hcit_GetRCN, (void *)hcit_GetTL,
    (void *)hcit_get_Current, (void *)hcit_get_HasCurrent, (void *)hcit_MoveNext, (void *)hcit_GetMany,
};

/* View */
static HRESULT WINAPI hcv_QI( IInspectable *iface, REFIID iid, void **out )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, view_iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, v->ops->view_iid ))
        *out = &v->view_iface;
    else if (IsEqualGUID( iid, v->ops->iter_iid ))
        *out = &v->iter_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI hcv_AddRef( IInspectable *iface ) { return InterlockedIncrement( &CONTAINING_RECORD( iface, struct hcol_view, view_iface )->ref ); }
static ULONG WINAPI hcv_Release( IInspectable *iface )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, view_iface );
    ULONG ref = InterlockedDecrement( &v->ref );
    if (!ref) { free_item_array( v->items, v->count ); free( v ); }
    return ref;
}
static HRESULT WINAPI hcv_GetIids( IInspectable *iface, ULONG *c, IID **iids )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, view_iface );
    IID *l;
    if (!(l = CoTaskMemAlloc( 2 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = *v->ops->view_iid; l[1] = *v->ops->iter_iid;
    *c = 2; *iids = l; return S_OK;
}
static HRESULT WINAPI hcv_GetRCN( IInspectable *iface, HSTRING *n )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, view_iface );
    return WindowsCreateString( v->ops->view_class_name, wcslen( v->ops->view_class_name ), n );
}
static HRESULT WINAPI hcv_GetTL( IInspectable *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hcv_GetAt( IInspectable *iface, UINT32 idx, IUnknown **item )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, view_iface );
    if (!item) return E_POINTER;
    if (idx >= v->count) { *item = NULL; return E_BOUNDS; }
    *item = v->items[idx];
    IUnknown_AddRef( *item );
    return S_OK;
}
static HRESULT WINAPI hcv_get_Size( IInspectable *iface, UINT32 *s )
{ *s = CONTAINING_RECORD( iface, struct hcol_view, view_iface )->count; return S_OK; }
static HRESULT WINAPI hcv_IndexOf( IInspectable *iface, IUnknown *val, UINT32 *idx, boolean *found )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, view_iface );
    UINT32 i;
    *idx = 0; *found = FALSE;
    for (i = 0; i < v->count; i++) if (v->items[i] == val) { *idx = i; *found = TRUE; break; }
    return S_OK;
}
static HRESULT WINAPI hcv_GetMany( IInspectable *iface, UINT32 start, UINT32 cap, IUnknown **items, UINT32 *actual )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, view_iface );
    UINT32 n = 0;
    if (!actual) return E_POINTER;
    if (start > v->count) return E_BOUNDS;
    while (n < cap && start + n < v->count)
    {
        items[n] = v->items[start + n];
        IUnknown_AddRef( items[n] );
        n++;
    }
    *actual = n;
    return S_OK;
}
static const IVectorView_HttpNameValueHeaderValueVtbl hcv_vtbl =
{
    (void *)hcv_QI, (void *)hcv_AddRef, (void *)hcv_Release,
    (void *)hcv_GetIids, (void *)hcv_GetRCN, (void *)hcv_GetTL,
    (void *)hcv_GetAt, (void *)hcv_get_Size, (void *)hcv_IndexOf, (void *)hcv_GetMany,
};

static HRESULT WINAPI hcvi_QI( IInspectable *iface, REFIID iid, void **out )
{ return hcv_QI( &CONTAINING_RECORD( iface, struct hcol_view, iter_iface )->view_iface, iid, out ); }
static ULONG WINAPI hcvi_AddRef( IInspectable *iface ) { return hcv_AddRef( &CONTAINING_RECORD( iface, struct hcol_view, iter_iface )->view_iface ); }
static ULONG WINAPI hcvi_Release( IInspectable *iface ) { return hcv_Release( &CONTAINING_RECORD( iface, struct hcol_view, iter_iface )->view_iface ); }
static HRESULT WINAPI hcvi_GetIids( IInspectable *iface, ULONG *c, IID **i ) { return hcv_GetIids( &CONTAINING_RECORD( iface, struct hcol_view, iter_iface )->view_iface, c, i ); }
static HRESULT WINAPI hcvi_GetRCN( IInspectable *iface, HSTRING *n ) { return hcv_GetRCN( &CONTAINING_RECORD( iface, struct hcol_view, iter_iface )->view_iface, n ); }
static HRESULT WINAPI hcvi_GetTL( IInspectable *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hcvi_First( IInspectable *iface, IInspectable **first )
{
    struct hcol_view *v = CONTAINING_RECORD( iface, struct hcol_view, iter_iface );
    struct hcol_iter *it;
    UINT32 i;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->itr_iface.lpVtbl = (IInspectableVtbl *)&hcit_vtbl;
    it->ref = 1; it->ops = v->ops;
    if (v->count)
    {
        if (!(it->items = malloc( v->count * sizeof(*it->items) ))) { free( it ); return E_OUTOFMEMORY; }
        for (i = 0; i < v->count; i++)
        {
            it->items[i] = v->items[i];
            IUnknown_AddRef( it->items[i] );
        }
        it->count = v->count;
    }
    *first = &it->itr_iface;
    return S_OK;
}
static const IIterable_HttpNameValueHeaderValueVtbl hcvi_vtbl =
{
    (void *)hcvi_QI, (void *)hcvi_AddRef, (void *)hcvi_Release,
    (void *)hcvi_GetIids, (void *)hcvi_GetRCN, (void *)hcvi_GetTL,
    (void *)hcvi_First,
};

/* Primary hcol methods */
static HRESULT WINAPI hcol_QI( IInspectable *iface, REFIID iid, void **out )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, col_iface );
    if (!out) return E_POINTER;
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, c->ops->col_iid ))
        *out = &c->col_iface;
    else if (IsEqualGUID( iid, c->ops->vec_iid ))
        *out = &c->vec_iface;
    else if (IsEqualGUID( iid, c->ops->iter_iid ))
        *out = &c->iter_iface;
    else if (IsEqualGUID( iid, &IID_IStringable ))
        *out = &c->str_iface;
    else return E_NOINTERFACE;
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}
static ULONG WINAPI hcol_AddRef( IInspectable *iface )
{ return InterlockedIncrement( &CONTAINING_RECORD( iface, struct hcol, col_iface )->ref ); }
static ULONG WINAPI hcol_Release( IInspectable *iface )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, col_iface );
    ULONG ref = InterlockedDecrement( &c->ref );
    if (!ref) { hmap_Release( &c->map->primary_iface ); free( c ); }
    return ref;
}
static HRESULT WINAPI hcol_GetIids( IInspectable *iface, ULONG *cnt, IID **iids )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, col_iface );
    IID *l;
    if (!(l = CoTaskMemAlloc( 4 * sizeof(*l) ))) return E_OUTOFMEMORY;
    l[0] = *c->ops->col_iid; l[1] = *c->ops->vec_iid; l[2] = *c->ops->iter_iid; l[3] = IID_IStringable;
    *cnt = 4; *iids = l; return S_OK;
}
static HRESULT WINAPI hcol_GetRCN( IInspectable *iface, HSTRING *n )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, col_iface );
    return WindowsCreateString( c->ops->class_name, wcslen( c->ops->class_name ), n );
}
static HRESULT WINAPI hcol_GetTL( IInspectable *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }

static HRESULT hcol_parse_add( struct hcol *c, HSTRING input )
{
    IUnknown **items = NULL, *item = NULL;
    UINT32 count = 0;
    HRESULT hr;

    if (FAILED(hr = c->ops->parse_one( input, &item ))) return hr;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) { IUnknown_Release( item ); return hr; }
    {
        IUnknown **tmp = realloc( items, (count + 1) * sizeof(*items) );
        if (!tmp) { IUnknown_Release( item ); free_item_array( items, count ); return E_OUTOFMEMORY; }
        items = tmp;
        items[count++] = item;
    }
    hr = hcol_store_items( c, items, count );
    free_item_array( items, count );
    return hr;
}

static HRESULT WINAPI hcol_ParseAdd( IInspectable *iface, HSTRING input )
{ return hcol_parse_add( CONTAINING_RECORD( iface, struct hcol, col_iface ), input ); }
static HRESULT WINAPI hcol_TryParseAdd( IInspectable *iface, HSTRING input, boolean *result )
{
    if (!result) return E_POINTER;
    *result = SUCCEEDED(hcol_parse_add( CONTAINING_RECORD( iface, struct hcol, col_iface ), input ));
    return S_OK;
}

static const IHttpConnectionOptionHeaderValueCollectionVtbl hcol_basic_vtbl =
{
    (void *)hcol_QI, (void *)hcol_AddRef, (void *)hcol_Release,
    (void *)hcol_GetIids, (void *)hcol_GetRCN, (void *)hcol_GetTL,
    (void *)hcol_ParseAdd, (void *)hcol_TryParseAdd,
};

/* Vector methods on hcol */
static HRESULT WINAPI hcvc_QI( IInspectable *iface, REFIID iid, void **out )
{ return hcol_QI( &CONTAINING_RECORD( iface, struct hcol, vec_iface )->col_iface, iid, out ); }
static ULONG WINAPI hcvc_AddRef( IInspectable *iface ) { return hcol_AddRef( &CONTAINING_RECORD( iface, struct hcol, vec_iface )->col_iface ); }
static ULONG WINAPI hcvc_Release( IInspectable *iface ) { return hcol_Release( &CONTAINING_RECORD( iface, struct hcol, vec_iface )->col_iface ); }
static HRESULT WINAPI hcvc_GetIids( IInspectable *iface, ULONG *c, IID **i ) { return hcol_GetIids( &CONTAINING_RECORD( iface, struct hcol, vec_iface )->col_iface, c, i ); }
static HRESULT WINAPI hcvc_GetRCN( IInspectable *iface, HSTRING *n )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    return WindowsCreateString( c->ops->vec_class_name, wcslen( c->ops->vec_class_name ), n );
}
static HRESULT WINAPI hcvc_GetTL( IInspectable *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hcvc_GetAt( IInspectable *iface, UINT32 idx, IUnknown **item )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL; UINT32 count = 0; HRESULT hr;
    if (!item) return E_POINTER;
    *item = NULL;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    if (idx >= count) hr = E_BOUNDS;
    else
    {
        *item = items[idx];
        IUnknown_AddRef( *item );
    }
    free_item_array( items, count );
    return hr;
}
static HRESULT WINAPI hcvc_get_Size( IInspectable *iface, UINT32 *size )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL; UINT32 count = 0; HRESULT hr;
    if (!size) return E_POINTER;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    *size = count;
    free_item_array( items, count );
    return S_OK;
}
static HRESULT WINAPI hcvc_GetView( IInspectable *iface, IInspectable **view )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    struct hcol_view *v; HRESULT hr;
    if (!view) return E_POINTER;
    if (!(v = calloc( 1, sizeof(*v) ))) return E_OUTOFMEMORY;
    v->view_iface.lpVtbl = (IInspectableVtbl *)&hcv_vtbl;
    v->iter_iface.lpVtbl = (IInspectableVtbl *)&hcvi_vtbl;
    v->ref = 1; v->ops = c->ops;
    if (FAILED(hr = hcol_load_items( c, &v->items, &v->count ))) { free( v ); return hr; }
    *view = &v->view_iface;
    return S_OK;
}
static HRESULT WINAPI hcvc_IndexOf( IInspectable *iface, IUnknown *val, UINT32 *idx, boolean *found )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL;
    HSTRING target = NULL;
    UINT32 count = 0, i, tlen = 0;
    const WCHAR *tstr;
    HRESULT hr;

    if (!idx || !found) return E_POINTER;
    *idx = 0;
    *found = FALSE;
    if (!val) return S_OK;
    if (FAILED(hr = c->ops->format_one( val, &target ))) return S_OK;
    if (FAILED(hr = hcol_load_items( c, &items, &count )))
    {
        WindowsDeleteString( target );
        return hr;
    }
    tstr = WindowsGetStringRawBuffer( target, &tlen );
    for (i = 0; i < count; i++)
    {
        HSTRING cur = NULL;
        if (SUCCEEDED(c->ops->format_one( items[i], &cur )))
        {
            UINT32 clen = 0;
            const WCHAR *cstr = WindowsGetStringRawBuffer( cur, &clen );
            if (clen == tlen && !wmemcmp( cstr, tstr, clen ))
            {
                *idx = i;
                *found = TRUE;
                WindowsDeleteString( cur );
                break;
            }
            WindowsDeleteString( cur );
        }
    }
    free_item_array( items, count );
    WindowsDeleteString( target );
    return S_OK;
}
static HRESULT WINAPI hcvc_SetAt( IInspectable *iface, UINT32 idx, IUnknown *item )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL; UINT32 count = 0; HRESULT hr;
    if (!item) return E_INVALIDARG;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    if (idx >= count) hr = E_BOUNDS;
    else
    {
        IUnknown_AddRef( item );
        IUnknown_Release( items[idx] );
        items[idx] = item;
        hr = hcol_store_items( c, items, count );
    }
    free_item_array( items, count );
    return hr;
}
static HRESULT WINAPI hcvc_InsertAt( IInspectable *iface, UINT32 idx, IUnknown *item )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL, **tmp; UINT32 count = 0; HRESULT hr;
    if (!item) return E_INVALIDARG;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    if (idx > count) { free_item_array( items, count ); return E_BOUNDS; }
    if (!(tmp = realloc( items, (count + 1) * sizeof(*items) ))) { free_item_array( items, count ); return E_OUTOFMEMORY; }
    items = tmp;
    if (idx < count) memmove( items + idx + 1, items + idx, (count - idx) * sizeof(*items) );
    items[idx] = item;
    IUnknown_AddRef( items[idx] );
    count++;
    hr = hcol_store_items( c, items, count );
    free_item_array( items, count );
    return hr;
}
static HRESULT WINAPI hcvc_RemoveAt( IInspectable *iface, UINT32 idx )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL; UINT32 count = 0; HRESULT hr;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    if (idx >= count) hr = E_BOUNDS;
    else
    {
        IUnknown_Release( items[idx] );
        if (idx + 1 < count) memmove( items + idx, items + idx + 1, (count - idx - 1) * sizeof(*items) );
        count--;
        hr = hcol_store_items( c, items, count );
    }
    free_item_array( items, count );
    return hr;
}
static HRESULT WINAPI hcvc_Append( IInspectable *iface, IUnknown *item )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL, **tmp; UINT32 count = 0; HRESULT hr;
    if (!item) return E_INVALIDARG;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    if (!(tmp = realloc( items, (count + 1) * sizeof(*items) ))) { free_item_array( items, count ); return E_OUTOFMEMORY; }
    items = tmp;
    items[count] = item;
    IUnknown_AddRef( items[count] );
    count++;
    hr = hcol_store_items( c, items, count );
    free_item_array( items, count );
    return hr;
}
static HRESULT WINAPI hcvc_RemoveAtEnd( IInspectable *iface )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL; UINT32 count = 0; HRESULT hr;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    if (!count) hr = E_BOUNDS;
    else
    {
        count--;
        IUnknown_Release( items[count] );
        hr = hcol_store_items( c, items, count );
    }
    free_item_array( items, count );
    return hr;
}
static HRESULT WINAPI hcvc_Clear( IInspectable *iface )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    return map_set_raw( c->map, c->header_name, NULL, NULL );
}
static HRESULT WINAPI hcvc_GetMany( IInspectable *iface, UINT32 start, UINT32 cap, IUnknown **out_items, UINT32 *actual )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    IUnknown **items = NULL; UINT32 count = 0, n = 0; HRESULT hr;
    if (!actual) return E_POINTER;
    *actual = 0;
    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    if (start > count) hr = E_BOUNDS;
    else
    {
        while (n < cap && start + n < count)
        {
            out_items[n] = items[start + n];
            IUnknown_AddRef( out_items[n] );
            n++;
        }
        *actual = n;
    }
    free_item_array( items, count );
    return hr;
}
static HRESULT WINAPI hcvc_ReplaceAll( IInspectable *iface, UINT32 count, IUnknown **items )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, vec_iface );
    return hcol_store_items( c, items, count );
}
static const IVector_HttpNameValueHeaderValueVtbl hcvc_vtbl =
{
    (void *)hcvc_QI, (void *)hcvc_AddRef, (void *)hcvc_Release,
    (void *)hcvc_GetIids, (void *)hcvc_GetRCN, (void *)hcvc_GetTL,
    (void *)hcvc_GetAt, (void *)hcvc_get_Size, (void *)hcvc_GetView, (void *)hcvc_IndexOf,
    (void *)hcvc_SetAt, (void *)hcvc_InsertAt, (void *)hcvc_RemoveAt, (void *)hcvc_Append,
    (void *)hcvc_RemoveAtEnd, (void *)hcvc_Clear, (void *)hcvc_GetMany, (void *)hcvc_ReplaceAll,
};

static HRESULT WINAPI hcic_QI( IInspectable *iface, REFIID iid, void **out )
{ return hcol_QI( &CONTAINING_RECORD( iface, struct hcol, iter_iface )->col_iface, iid, out ); }
static ULONG WINAPI hcic_AddRef( IInspectable *iface ) { return hcol_AddRef( &CONTAINING_RECORD( iface, struct hcol, iter_iface )->col_iface ); }
static ULONG WINAPI hcic_Release( IInspectable *iface ) { return hcol_Release( &CONTAINING_RECORD( iface, struct hcol, iter_iface )->col_iface ); }
static HRESULT WINAPI hcic_GetIids( IInspectable *iface, ULONG *c, IID **i ) { return hcol_GetIids( &CONTAINING_RECORD( iface, struct hcol, iter_iface )->col_iface, c, i ); }
static HRESULT WINAPI hcic_GetRCN( IInspectable *iface, HSTRING *n ) { return hcol_GetRCN( &CONTAINING_RECORD( iface, struct hcol, iter_iface )->col_iface, n ); }
static HRESULT WINAPI hcic_GetTL( IInspectable *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hcic_First( IInspectable *iface, IInspectable **first )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, iter_iface );
    struct hcol_iter *it; HRESULT hr;
    if (!first) return E_POINTER;
    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->itr_iface.lpVtbl = (IInspectableVtbl *)&hcit_vtbl;
    it->ref = 1; it->ops = c->ops;
    if (FAILED(hr = hcol_load_items( c, &it->items, &it->count ))) { free( it ); return hr; }
    *first = &it->itr_iface;
    return S_OK;
}
static const IIterable_HttpNameValueHeaderValueVtbl hcic_vtbl =
{
    (void *)hcic_QI, (void *)hcic_AddRef, (void *)hcic_Release,
    (void *)hcic_GetIids, (void *)hcic_GetRCN, (void *)hcic_GetTL,
    (void *)hcic_First,
};

static HRESULT WINAPI hcstr_QI( IStringable *iface, REFIID iid, void **out )
{ return hcol_QI( &CONTAINING_RECORD( iface, struct hcol, str_iface )->col_iface, iid, out ); }
static ULONG WINAPI hcstr_AddRef( IStringable *iface ) { return hcol_AddRef( &CONTAINING_RECORD( iface, struct hcol, str_iface )->col_iface ); }
static ULONG WINAPI hcstr_Release( IStringable *iface ) { return hcol_Release( &CONTAINING_RECORD( iface, struct hcol, str_iface )->col_iface ); }
static HRESULT WINAPI hcstr_GetIids( IStringable *iface, ULONG *c, IID **i ) { return hcol_GetIids( &CONTAINING_RECORD( iface, struct hcol, str_iface )->col_iface, c, i ); }
static HRESULT WINAPI hcstr_GetRCN( IStringable *iface, HSTRING *n ) { return hcol_GetRCN( &CONTAINING_RECORD( iface, struct hcol, str_iface )->col_iface, n ); }
static HRESULT WINAPI hcstr_GetTL( IStringable *iface, TrustLevel *l ) { *l = BaseTrust; return S_OK; }
static HRESULT WINAPI hcstr_ToString( IStringable *iface, HSTRING *out )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, str_iface );
    WCHAR *raw = NULL; HRESULT hr;
    if (!out) return E_POINTER;
    map_get_raw( c->map, c->header_name, &raw );
    hr = WindowsCreateString( raw ? raw : L"", raw ? wcslen( raw ) : 0, out );
    free( raw );
    return hr;
}
static const IStringableVtbl hcstr_vtbl =
{
    hcstr_QI, hcstr_AddRef, hcstr_Release,
    hcstr_GetIids, hcstr_GetRCN, hcstr_GetTL,
    hcstr_ToString,
};

static HRESULT hcol_create( struct header_map *map, const WCHAR *header_name,
                            const struct hcol_ops *ops, const void *primary_vtbl, void **out )
{
    struct hcol *c;
    if (!(c = calloc( 1, sizeof(*c) ))) return E_OUTOFMEMORY;
    c->col_iface.lpVtbl = (IInspectableVtbl *)(primary_vtbl ? primary_vtbl : &hcol_basic_vtbl);
    c->vec_iface.lpVtbl = (IInspectableVtbl *)&hcvc_vtbl;
    c->iter_iface.lpVtbl = (IInspectableVtbl *)&hcic_vtbl;
    c->str_iface.lpVtbl = &hcstr_vtbl;
    c->ref = 1;
    c->map = map;
    hmap_AddRef( &map->primary_iface );
    c->header_name = header_name;
    c->ops = ops;
    *out = &c->col_iface;
    return S_OK;
}

/* CacheControl directive helpers */
static HRESULT cache_get_dir_ts( IHttpCacheDirectiveHeaderValueCollection *iface, const WCHAR *name, IReference_TimeSpan **val )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, col_iface );
    IUnknown **items = NULL; UINT32 count = 0, i;
    if (!val) return E_POINTER;
    *val = NULL;
    if (FAILED(hcol_load_items( c, &items, &count ))) return S_OK;
    for (i = 0; i < count; i++)
    {
        IHttpNameValueHeaderValue *nv = (IHttpNameValueHeaderValue *)items[i];
        HSTRING hn = NULL, hv = NULL;
        IHttpNameValueHeaderValue_get_Name( nv, &hn );
        if (!wcsicmp( WindowsGetStringRawBuffer( hn, NULL ), name ))
        {
            TimeSpan ts;
            IHttpNameValueHeaderValue_get_Value( nv, &hv );
            if (http_parse_timespan_seconds( WindowsGetStringRawBuffer( hv, NULL ), &ts ))
            {
                WindowsDeleteString( hv );
                WindowsDeleteString( hn );
                free_item_array( items, count );
                return box_timespan( ts, val );
            }
            WindowsDeleteString( hv );
        }
        WindowsDeleteString( hn );
    }
    free_item_array( items, count );
    return S_OK;
}

static HRESULT cache_put_dir_ts( IHttpCacheDirectiveHeaderValueCollection *iface, const WCHAR *name, IReference_TimeSpan *val )
{
    struct hcol *c = CONTAINING_RECORD( iface, struct hcol, col_iface );
    IUnknown **items = NULL; UINT32 count = 0, i;
    HRESULT hr = S_OK;

    if (FAILED(hr = hcol_load_items( c, &items, &count ))) return hr;
    for (i = 0; i < count; )
    {
        IHttpNameValueHeaderValue *nv = (IHttpNameValueHeaderValue *)items[i];
        HSTRING hn = NULL;
        IHttpNameValueHeaderValue_get_Name( nv, &hn );
        if (!wcsicmp( WindowsGetStringRawBuffer( hn, NULL ), name ))
        {
            WindowsDeleteString( hn );
            IUnknown_Release( items[i] );
            if (i + 1 < count) memmove( items + i, items + i + 1, (count - i - 1) * sizeof(*items) );
            count--;
        }
        else { WindowsDeleteString( hn ); i++; }
    }
    if (val)
    {
        TimeSpan ts = {0};
        WCHAR buf[32];
        HSTRING hn, hv;
        IHttpNameValueHeaderValue *nv = NULL;
        IUnknown **tmp;
        if (FAILED(hr = IReference_TimeSpan_get_Value( val, &ts ))) { free_item_array( items, count ); return hr; }
        if (ts.Duration < 0) { free_item_array( items, count ); return E_INVALIDARG; }
        swprintf( buf, ARRAY_SIZE(buf), L"%I64u", (UINT64)(ts.Duration / 10000000LL) );
        WindowsCreateString( name, wcslen( name ), &hn );
        WindowsCreateString( buf, wcslen( buf ), &hv );
        hr = header_name_value_create( hn, hv, &nv );
        WindowsDeleteString( hn ); WindowsDeleteString( hv );
        if (SUCCEEDED(hr))
        {
            if ((tmp = realloc( items, (count + 1) * sizeof(*items) )))
            { items = tmp; items[count++] = (IUnknown *)nv; }
            else { IHttpNameValueHeaderValue_Release( nv ); hr = E_OUTOFMEMORY; }
        }
    }
    if (SUCCEEDED(hr)) hr = hcol_store_items( c, items, count );
    free_item_array( items, count );
    return hr;
}

static HRESULT WINAPI cc_get_MaxAge( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan **v ) { return cache_get_dir_ts( i, L"max-age", v ); }
static HRESULT WINAPI cc_put_MaxAge( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan *v ) { return cache_put_dir_ts( i, L"max-age", v ); }
static HRESULT WINAPI cc_get_MaxStale( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan **v ) { return cache_get_dir_ts( i, L"max-stale", v ); }
static HRESULT WINAPI cc_put_MaxStale( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan *v ) { return cache_put_dir_ts( i, L"max-stale", v ); }
static HRESULT WINAPI cc_get_MinFresh( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan **v ) { return cache_get_dir_ts( i, L"min-fresh", v ); }
static HRESULT WINAPI cc_put_MinFresh( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan *v ) { return cache_put_dir_ts( i, L"min-fresh", v ); }
static HRESULT WINAPI cc_get_SharedMaxAge( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan **v ) { return cache_get_dir_ts( i, L"s-maxage", v ); }
static HRESULT WINAPI cc_put_SharedMaxAge( IHttpCacheDirectiveHeaderValueCollection *i, IReference_TimeSpan *v ) { return cache_put_dir_ts( i, L"s-maxage", v ); }
static const IHttpCacheDirectiveHeaderValueCollectionVtbl cache_dir_vtbl =
{
    (void *)hcol_QI, (void *)hcol_AddRef, (void *)hcol_Release,
    (void *)hcol_GetIids, (void *)hcol_GetRCN, (void *)hcol_GetTL,
    cc_get_MaxAge, cc_put_MaxAge, cc_get_MaxStale, cc_put_MaxStale,
    cc_get_MinFresh, cc_put_MinFresh, cc_get_SharedMaxAge, cc_put_SharedMaxAge,
    (void *)hcol_ParseAdd, (void *)hcol_TryParseAdd,
};

/* Parse/format adapters for each collection element type */
static HRESULT parse_lang( HSTRING s, IUnknown **out )
{
    ILanguage *l = NULL; WCHAR *w; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( s, &w ))) return hr;
    hr = create_language_from_string( w, &l ); free( w );
    *out = (IUnknown *)l; return hr;
}
static HRESULT format_lang( IUnknown *item, HSTRING *out )
{ return ILanguage_get_LanguageTag( (ILanguage *)item, out ); }
static HRESULT parse_method( HSTRING s, IUnknown **out )
{ IHttpMethod *m = NULL; HRESULT hr = http_method_create( s, &m ); *out = (IUnknown *)m; return hr; }

#define DEFINE_HCOL_OPS( sym, col_if, elem_if, class_n, elem_n, sep_c, sep_s, parse_fn, fmt_fn ) \
static HRESULT sym##_parse( HSTRING s, IUnknown **o ) { return parse_fn( s, (void *)o ); } \
static const struct hcol_ops sym##_ops = \
{ \
    &IID_##col_if, &IID_IVector_##elem_if, &IID_IIterable_##elem_if, \
    &IID_IVectorView_##elem_if, &IID_IIterator_##elem_if, \
    L"Windows.Web.Http.Headers." class_n, \
    L"Windows.Foundation.Collections.IVector`1<" elem_n L">", \
    L"Windows.Foundation.Collections.IVectorView`1<" elem_n L">", \
    L"Windows.Foundation.Collections.IIterator`1<" elem_n L">", \
    sep_c, sep_s, sym##_parse, fmt_fn \
};

DEFINE_HCOL_OPS( cache_dir, IHttpCacheDirectiveHeaderValueCollection, HttpNameValueHeaderValue,
                 L"HttpCacheDirectiveHeaderValueCollection", L"Windows.Web.Http.Headers.HttpNameValueHeaderValue",
                 ',', L", ", header_name_value_parse, default_format_stringable )
DEFINE_HCOL_OPS( challenge_col, IHttpChallengeHeaderValueCollection, HttpChallengeHeaderValue,
                 L"HttpChallengeHeaderValueCollection", L"Windows.Web.Http.Headers.HttpChallengeHeaderValue",
                 ',', L", ", header_challenge_parse, default_format_stringable )
DEFINE_HCOL_OPS( connopt_col, IHttpConnectionOptionHeaderValueCollection, HttpConnectionOptionHeaderValue,
                 L"HttpConnectionOptionHeaderValueCollection", L"Windows.Web.Http.Headers.HttpConnectionOptionHeaderValue",
                 ',', L", ", header_connection_option_parse, default_format_stringable )
DEFINE_HCOL_OPS( ccoding_col, IHttpContentCodingHeaderValueCollection, HttpContentCodingHeaderValue,
                 L"HttpContentCodingHeaderValueCollection", L"Windows.Web.Http.Headers.HttpContentCodingHeaderValue",
                 ',', L", ", header_content_coding_parse, default_format_stringable )
DEFINE_HCOL_OPS( ccodingq_col, IHttpContentCodingWithQualityHeaderValueCollection, HttpContentCodingWithQualityHeaderValue,
                 L"HttpContentCodingWithQualityHeaderValueCollection", L"Windows.Web.Http.Headers.HttpContentCodingWithQualityHeaderValue",
                 ',', L", ", header_content_coding_q_parse, default_format_stringable )
DEFINE_HCOL_OPS( cpair_col, IHttpCookiePairHeaderValueCollection, HttpCookiePairHeaderValue,
                 L"HttpCookiePairHeaderValueCollection", L"Windows.Web.Http.Headers.HttpCookiePairHeaderValue",
                 ';', L"; ", header_cookie_pair_parse, default_format_stringable )
DEFINE_HCOL_OPS( expect_col, IHttpExpectationHeaderValueCollection, HttpExpectationHeaderValue,
                 L"HttpExpectationHeaderValueCollection", L"Windows.Web.Http.Headers.HttpExpectationHeaderValue",
                 ',', L", ", header_expectation_parse, default_format_stringable )
DEFINE_HCOL_OPS( lang_col, IHttpLanguageHeaderValueCollection, Language,
                 L"HttpLanguageHeaderValueCollection", L"Windows.Globalization.Language",
                 ',', L", ", parse_lang, format_lang )
DEFINE_HCOL_OPS( langq_col, IHttpLanguageRangeWithQualityHeaderValueCollection, HttpLanguageRangeWithQualityHeaderValue,
                 L"HttpLanguageRangeWithQualityHeaderValueCollection", L"Windows.Web.Http.Headers.HttpLanguageRangeWithQualityHeaderValue",
                 ',', L", ", header_lang_range_q_parse, default_format_stringable )
DEFINE_HCOL_OPS( mtypeq_col, IHttpMediaTypeWithQualityHeaderValueCollection, HttpMediaTypeWithQualityHeaderValue,
                 L"HttpMediaTypeWithQualityHeaderValueCollection", L"Windows.Web.Http.Headers.HttpMediaTypeWithQualityHeaderValue",
                 ',', L", ", header_media_type_q_parse, default_format_stringable )
DEFINE_HCOL_OPS( method_col, IHttpMethodHeaderValueCollection, HttpMethod,
                 L"HttpMethodHeaderValueCollection", L"Windows.Web.Http.HttpMethod",
                 ',', L", ", parse_method, default_format_stringable )
DEFINE_HCOL_OPS( prodinfo_col, IHttpProductInfoHeaderValueCollection, HttpProductInfoHeaderValue,
                 L"HttpProductInfoHeaderValueCollection", L"Windows.Web.Http.Headers.HttpProductInfoHeaderValue",
                 ' ', L" ", header_product_info_parse, default_format_stringable )
DEFINE_HCOL_OPS( xfer_col, IHttpTransferCodingHeaderValueCollection, HttpTransferCodingHeaderValue,
                 L"HttpTransferCodingHeaderValueCollection", L"Windows.Web.Http.Headers.HttpTransferCodingHeaderValue",
                 ',', L", ", header_transfer_coding_parse, default_format_stringable )

/* Scalar property helpers */
static HRESULT scalar_get_parsed( struct header_map *map, const WCHAR *name,
                                  HRESULT (*parse_fn)( HSTRING, void ** ), void **out )
{
    WCHAR *raw = NULL;
    HSTRING h;
    *out = NULL;
    map_get_raw( map, name, &raw );
    if (!raw || !*raw) { free( raw ); return S_OK; }
    if (SUCCEEDED(WindowsCreateString( raw, wcslen( raw ), &h )))
    {
        if (FAILED(parse_fn( h, out ))) *out = NULL;
        WindowsDeleteString( h );
    }
    free( raw );
    return S_OK;
}

static HRESULT scalar_put_stringable( struct header_map *map, const WCHAR *name, IUnknown *val )
{
    IStringable *st; HSTRING h = NULL; WCHAR *w = NULL; HRESULT hr;
    if (!val) return map_set_raw( map, name, NULL, NULL );
    if (FAILED(hr = IUnknown_QueryInterface( val, &IID_IStringable, (void **)&st ))) return hr;
    hr = IStringable_ToString( st, &h );
    IStringable_Release( st );
    if (SUCCEEDED(hr)) { hr = wcsdup_hstring( h, &w ); WindowsDeleteString( h ); }
    if (SUCCEEDED(hr))
    {
        if (!is_valid_header_value( w, wcslen( w ) )) hr = E_INVALIDARG;
        else hr = map_set_raw( map, name, w, NULL );
        free( w );
    }
    return hr;
}

static HRESULT scalar_get_date( struct header_map *map, const WCHAR *name, IReference_DateTime **out )
{
    WCHAR *raw = NULL; DateTime dt;
    *out = NULL;
    map_get_raw( map, name, &raw );
    if (raw && http_parse_date( raw, &dt )) { free( raw ); return box_datetime( dt, out ); }
    free( raw );
    return S_OK;
}

static HRESULT scalar_put_date( struct header_map *map, const WCHAR *name, IReference_DateTime *val )
{
    DateTime dt = {0}; WCHAR buf[64]; HRESULT hr;
    if (!val) return map_set_raw( map, name, NULL, NULL );
    if (FAILED(hr = IReference_DateTime_get_Value( val, &dt ))) return hr;
    if (FAILED(hr = http_format_date( dt, buf, ARRAY_SIZE(buf) ))) return hr;
    return map_set_raw( map, name, buf, NULL );
}

static HRESULT scalar_get_u64( struct header_map *map, const WCHAR *name, IReference_UINT64 **out )
{
    WCHAR *raw = NULL; UINT64 v;
    *out = NULL;
    map_get_raw( map, name, &raw );
    if (raw && http_parse_uint64( raw, &v )) { free( raw ); return box_uint64( v, out ); }
    free( raw );
    return S_OK;
}

static HRESULT scalar_put_u64( struct header_map *map, const WCHAR *name, IReference_UINT64 *val )
{
    UINT64 v = 0; WCHAR buf[32]; HRESULT hr;
    if (!val) return map_set_raw( map, name, NULL, NULL );
    if (FAILED(hr = IReference_UINT64_get_Value( val, &v ))) return hr;
    swprintf( buf, ARRAY_SIZE(buf), L"%I64u", v );
    return map_set_raw( map, name, buf, NULL );
}

static HRESULT scalar_get_uri( struct header_map *map, const WCHAR *name, IUriRuntimeClass **out )
{
    WCHAR *raw = NULL;
    *out = NULL;
    map_get_raw( map, name, &raw );
    if (raw && *raw) create_uri_from_string( raw, out );
    free( raw );
    return S_OK;
}

static HRESULT scalar_put_uri( struct header_map *map, const WCHAR *name, IUriRuntimeClass *val )
{
    HSTRING h = NULL; WCHAR *w = NULL; HRESULT hr;
    if (!val) return map_set_raw( map, name, NULL, NULL );
    if (FAILED(hr = IUriRuntimeClass_get_AbsoluteUri( val, &h ))) return hr;
    hr = wcsdup_hstring( h, &w ); WindowsDeleteString( h );
    if (SUCCEEDED(hr)) { hr = map_set_raw( map, name, w, NULL ); free( w ); }
    return hr;
}

/* ---- HttpRequestHeaderCollection ---- */

static HRESULT WINAPI reqh_get_Accept( IHttpRequestHeaderCollection *i, IHttpMediaTypeWithQualityHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Accept", &mtypeq_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_get_AcceptEncoding( IHttpRequestHeaderCollection *i, IHttpContentCodingWithQualityHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Accept-Encoding", &ccodingq_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_get_AcceptLanguage( IHttpRequestHeaderCollection *i, IHttpLanguageRangeWithQualityHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Accept-Language", &langq_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_get_Authorization( IHttpRequestHeaderCollection *i, IHttpCredentialsHeaderValue **v )
{ return scalar_get_parsed( map_from_primary( i ), L"Authorization", (void *)header_credentials_parse, (void **)v ); }
static HRESULT WINAPI reqh_put_Authorization( IHttpRequestHeaderCollection *i, IHttpCredentialsHeaderValue *v )
{ return scalar_put_stringable( map_from_primary( i ), L"Authorization", (IUnknown *)v ); }
static HRESULT WINAPI reqh_get_CacheControl( IHttpRequestHeaderCollection *i, IHttpCacheDirectiveHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Cache-Control", &cache_dir_ops, &cache_dir_vtbl, (void **)v ); }
static HRESULT WINAPI reqh_get_Connection( IHttpRequestHeaderCollection *i, IHttpConnectionOptionHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Connection", &connopt_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_get_Cookie( IHttpRequestHeaderCollection *i, IHttpCookiePairHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Cookie", &cpair_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_get_Date( IHttpRequestHeaderCollection *i, IReference_DateTime **v )
{ return scalar_get_date( map_from_primary( i ), L"Date", v ); }
static HRESULT WINAPI reqh_put_Date( IHttpRequestHeaderCollection *i, IReference_DateTime *v )
{ return scalar_put_date( map_from_primary( i ), L"Date", v ); }
static HRESULT WINAPI reqh_get_Expect( IHttpRequestHeaderCollection *i, IHttpExpectationHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Expect", &expect_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_get_From( IHttpRequestHeaderCollection *i, HSTRING *v )
{
    WCHAR *raw = NULL; HRESULT hr;
    if (!v) return E_POINTER;
    map_get_raw( map_from_primary( i ), L"From", &raw );
    hr = WindowsCreateString( raw ? raw : L"", raw ? wcslen( raw ) : 0, v );
    free( raw ); return hr;
}
static HRESULT WINAPI reqh_put_From( IHttpRequestHeaderCollection *i, HSTRING v )
{
    WCHAR *raw = NULL; HRESULT hr;
    if (FAILED(hr = wcsdup_hstring( v, &raw ))) return hr;
    if (*raw && !is_valid_header_value( raw, wcslen( raw ) )) { free( raw ); return E_INVALIDARG; }
    hr = map_set_raw( map_from_primary( i ), L"From", *raw ? raw : NULL, NULL );
    free( raw ); return hr;
}
static HRESULT WINAPI reqh_get_Host( IHttpRequestHeaderCollection *i, IHostName **v )
{
    WCHAR *raw = NULL; *v = NULL;
    map_get_raw( map_from_primary( i ), L"Host", &raw );
    if (raw && *raw) create_hostname_from_string( raw, v );
    free( raw ); return S_OK;
}
static HRESULT WINAPI reqh_put_Host( IHttpRequestHeaderCollection *i, IHostName *v )
{
    HSTRING h = NULL; WCHAR *w = NULL; HRESULT hr;
    if (!v) return map_set_raw( map_from_primary( i ), L"Host", NULL, NULL );
    if (FAILED(hr = IHostName_get_RawName( v, &h ))) return hr;
    hr = wcsdup_hstring( h, &w ); WindowsDeleteString( h );
    if (SUCCEEDED(hr)) { hr = map_set_raw( map_from_primary( i ), L"Host", w, NULL ); free( w ); }
    return hr;
}
static HRESULT WINAPI reqh_get_IfModifiedSince( IHttpRequestHeaderCollection *i, IReference_DateTime **v )
{ return scalar_get_date( map_from_primary( i ), L"If-Modified-Since", v ); }
static HRESULT WINAPI reqh_put_IfModifiedSince( IHttpRequestHeaderCollection *i, IReference_DateTime *v )
{ return scalar_put_date( map_from_primary( i ), L"If-Modified-Since", v ); }
static HRESULT WINAPI reqh_get_IfUnmodifiedSince( IHttpRequestHeaderCollection *i, IReference_DateTime **v )
{ return scalar_get_date( map_from_primary( i ), L"If-Unmodified-Since", v ); }
static HRESULT WINAPI reqh_put_IfUnmodifiedSince( IHttpRequestHeaderCollection *i, IReference_DateTime *v )
{ return scalar_put_date( map_from_primary( i ), L"If-Unmodified-Since", v ); }
static HRESULT WINAPI reqh_get_MaxForwards( IHttpRequestHeaderCollection *i, IReference_UINT32 **v )
{
    WCHAR *raw = NULL; UINT32 val; *v = NULL;
    map_get_raw( map_from_primary( i ), L"Max-Forwards", &raw );
    if (raw && http_parse_uint32( raw, &val )) { free( raw ); return box_uint32( val, v ); }
    free( raw ); return S_OK;
}
static HRESULT WINAPI reqh_put_MaxForwards( IHttpRequestHeaderCollection *i, IReference_UINT32 *v )
{
    UINT32 val = 0; WCHAR buf[16]; HRESULT hr;
    if (!v) return map_set_raw( map_from_primary( i ), L"Max-Forwards", NULL, NULL );
    if (FAILED(hr = IReference_UINT32_get_Value( v, &val ))) return hr;
    swprintf( buf, ARRAY_SIZE(buf), L"%u", val );
    return map_set_raw( map_from_primary( i ), L"Max-Forwards", buf, NULL );
}
static HRESULT WINAPI reqh_get_ProxyAuthorization( IHttpRequestHeaderCollection *i, IHttpCredentialsHeaderValue **v )
{ return scalar_get_parsed( map_from_primary( i ), L"Proxy-Authorization", (void *)header_credentials_parse, (void **)v ); }
static HRESULT WINAPI reqh_put_ProxyAuthorization( IHttpRequestHeaderCollection *i, IHttpCredentialsHeaderValue *v )
{ return scalar_put_stringable( map_from_primary( i ), L"Proxy-Authorization", (IUnknown *)v ); }
static HRESULT WINAPI reqh_get_Referer( IHttpRequestHeaderCollection *i, IUriRuntimeClass **v )
{ return scalar_get_uri( map_from_primary( i ), L"Referer", v ); }
static HRESULT WINAPI reqh_put_Referer( IHttpRequestHeaderCollection *i, IUriRuntimeClass *v )
{ return scalar_put_uri( map_from_primary( i ), L"Referer", v ); }
static HRESULT WINAPI reqh_get_TransferEncoding( IHttpRequestHeaderCollection *i, IHttpTransferCodingHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Transfer-Encoding", &xfer_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_get_UserAgent( IHttpRequestHeaderCollection *i, IHttpProductInfoHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"User-Agent", &prodinfo_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI reqh_Append( IHttpRequestHeaderCollection *i, HSTRING n, HSTRING v )
{ return map_append_method( map_from_primary( i ), n, v ); }
static HRESULT WINAPI reqh_TryAppend( IHttpRequestHeaderCollection *i, HSTRING n, HSTRING v, boolean *r )
{ return map_try_append( map_from_primary( i ), n, v, r ); }

static const IHttpRequestHeaderCollectionVtbl reqh_vtbl =
{
    (void *)hmap_QueryInterface, (void *)hmap_AddRef, (void *)hmap_Release,
    (void *)hmap_GetIids, (void *)hmap_GetRuntimeClassName, (void *)hmap_GetTrustLevel,
    reqh_get_Accept, reqh_get_AcceptEncoding, reqh_get_AcceptLanguage,
    reqh_get_Authorization, reqh_put_Authorization, reqh_get_CacheControl,
    reqh_get_Connection, reqh_get_Cookie, reqh_get_Date, reqh_put_Date,
    reqh_get_Expect, reqh_get_From, reqh_put_From, reqh_get_Host, reqh_put_Host,
    reqh_get_IfModifiedSince, reqh_put_IfModifiedSince,
    reqh_get_IfUnmodifiedSince, reqh_put_IfUnmodifiedSince,
    reqh_get_MaxForwards, reqh_put_MaxForwards,
    reqh_get_ProxyAuthorization, reqh_put_ProxyAuthorization,
    reqh_get_Referer, reqh_put_Referer,
    reqh_get_TransferEncoding, reqh_get_UserAgent,
    reqh_Append, reqh_TryAppend,
};

/* ---- HttpResponseHeaderCollection ---- */

static HRESULT WINAPI resph_get_Age( IHttpResponseHeaderCollection *i, IReference_TimeSpan **v )
{
    WCHAR *raw = NULL; TimeSpan ts; *v = NULL;
    map_get_raw( map_from_primary( i ), L"Age", &raw );
    if (raw && http_parse_timespan_seconds( raw, &ts )) { free( raw ); return box_timespan( ts, v ); }
    free( raw ); return S_OK;
}
static HRESULT WINAPI resph_put_Age( IHttpResponseHeaderCollection *i, IReference_TimeSpan *v )
{
    TimeSpan ts = {0}; WCHAR buf[32]; HRESULT hr;
    if (!v) return map_set_raw( map_from_primary( i ), L"Age", NULL, NULL );
    if (FAILED(hr = IReference_TimeSpan_get_Value( v, &ts ))) return hr;
    if (ts.Duration < 0) return E_INVALIDARG;
    swprintf( buf, ARRAY_SIZE(buf), L"%I64u", (UINT64)(ts.Duration / 10000000LL) );
    return map_set_raw( map_from_primary( i ), L"Age", buf, NULL );
}
static HRESULT WINAPI resph_get_Allow( IHttpResponseHeaderCollection *i, IHttpMethodHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Allow", &method_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI resph_get_CacheControl( IHttpResponseHeaderCollection *i, IHttpCacheDirectiveHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Cache-Control", &cache_dir_ops, &cache_dir_vtbl, (void **)v ); }
static HRESULT WINAPI resph_get_Connection( IHttpResponseHeaderCollection *i, IHttpConnectionOptionHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Connection", &connopt_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI resph_get_Date( IHttpResponseHeaderCollection *i, IReference_DateTime **v )
{ return scalar_get_date( map_from_primary( i ), L"Date", v ); }
static HRESULT WINAPI resph_put_Date( IHttpResponseHeaderCollection *i, IReference_DateTime *v )
{ return scalar_put_date( map_from_primary( i ), L"Date", v ); }
static HRESULT WINAPI resph_get_Location( IHttpResponseHeaderCollection *i, IUriRuntimeClass **v )
{ return scalar_get_uri( map_from_primary( i ), L"Location", v ); }
static HRESULT WINAPI resph_put_Location( IHttpResponseHeaderCollection *i, IUriRuntimeClass *v )
{ return scalar_put_uri( map_from_primary( i ), L"Location", v ); }
static HRESULT WINAPI resph_get_ProxyAuthenticate( IHttpResponseHeaderCollection *i, IHttpChallengeHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Proxy-Authenticate", &challenge_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI resph_get_RetryAfter( IHttpResponseHeaderCollection *i, IHttpDateOrDeltaHeaderValue **v )
{ return scalar_get_parsed( map_from_primary( i ), L"Retry-After", (void *)header_date_or_delta_parse, (void **)v ); }
static HRESULT WINAPI resph_put_RetryAfter( IHttpResponseHeaderCollection *i, IHttpDateOrDeltaHeaderValue *v )
{ return scalar_put_stringable( map_from_primary( i ), L"Retry-After", (IUnknown *)v ); }
static HRESULT WINAPI resph_get_TransferEncoding( IHttpResponseHeaderCollection *i, IHttpTransferCodingHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Transfer-Encoding", &xfer_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI resph_get_WwwAuthenticate( IHttpResponseHeaderCollection *i, IHttpChallengeHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"WWW-Authenticate", &challenge_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI resph_Append( IHttpResponseHeaderCollection *i, HSTRING n, HSTRING v )
{ return map_append_method( map_from_primary( i ), n, v ); }
static HRESULT WINAPI resph_TryAppend( IHttpResponseHeaderCollection *i, HSTRING n, HSTRING v, boolean *r )
{ return map_try_append( map_from_primary( i ), n, v, r ); }

static const IHttpResponseHeaderCollectionVtbl resph_vtbl =
{
    (void *)hmap_QueryInterface, (void *)hmap_AddRef, (void *)hmap_Release,
    (void *)hmap_GetIids, (void *)hmap_GetRuntimeClassName, (void *)hmap_GetTrustLevel,
    resph_get_Age, resph_put_Age, resph_get_Allow, resph_get_CacheControl,
    resph_get_Connection, resph_get_Date, resph_put_Date, resph_get_Location, resph_put_Location,
    resph_get_ProxyAuthenticate, resph_get_RetryAfter, resph_put_RetryAfter,
    resph_get_TransferEncoding, resph_get_WwwAuthenticate,
    resph_Append, resph_TryAppend,
};

/* ---- HttpContentHeaderCollection ---- */

static HRESULT WINAPI cth_get_ContentDisposition( IHttpContentHeaderCollection *i, IHttpContentDispositionHeaderValue **v )
{ return scalar_get_parsed( map_from_primary( i ), L"Content-Disposition", (void *)header_content_disposition_parse, (void **)v ); }
static HRESULT WINAPI cth_put_ContentDisposition( IHttpContentHeaderCollection *i, IHttpContentDispositionHeaderValue *v )
{ return scalar_put_stringable( map_from_primary( i ), L"Content-Disposition", (IUnknown *)v ); }
static HRESULT WINAPI cth_get_ContentEncoding( IHttpContentHeaderCollection *i, IHttpContentCodingHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Content-Encoding", &ccoding_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI cth_get_ContentLanguage( IHttpContentHeaderCollection *i, IHttpLanguageHeaderValueCollection **v )
{ return hcol_create( map_from_primary( i ), L"Content-Language", &lang_col_ops, NULL, (void **)v ); }
static HRESULT WINAPI cth_get_ContentLength( IHttpContentHeaderCollection *i, IReference_UINT64 **v )
{ return scalar_get_u64( map_from_primary( i ), L"Content-Length", v ); }
static HRESULT WINAPI cth_put_ContentLength( IHttpContentHeaderCollection *i, IReference_UINT64 *v )
{ return scalar_put_u64( map_from_primary( i ), L"Content-Length", v ); }
static HRESULT WINAPI cth_get_ContentLocation( IHttpContentHeaderCollection *i, IUriRuntimeClass **v )
{ return scalar_get_uri( map_from_primary( i ), L"Content-Location", v ); }
static HRESULT WINAPI cth_put_ContentLocation( IHttpContentHeaderCollection *i, IUriRuntimeClass *v )
{ return scalar_put_uri( map_from_primary( i ), L"Content-Location", v ); }
static HRESULT WINAPI cth_get_ContentMD5( IHttpContentHeaderCollection *i, IBuffer **v )
{
    WCHAR *raw = NULL; BYTE *bytes = NULL; UINT32 blen = 0; HRESULT hr = S_OK;
    *v = NULL;
    map_get_raw( map_from_primary( i ), L"Content-MD5", &raw );
    if (raw && *raw && SUCCEEDED(base64_decode( raw, &bytes, &blen )))
    {
        hr = create_buffer_from_bytes( bytes, blen, v );
        free( bytes );
    }
    free( raw );
    return hr;
}
static HRESULT WINAPI cth_put_ContentMD5( IHttpContentHeaderCollection *i, IBuffer *v )
{
    BYTE *bytes = NULL; UINT32 blen = 0; WCHAR *b64 = NULL; HRESULT hr;
    if (!v) return map_set_raw( map_from_primary( i ), L"Content-MD5", NULL, NULL );
    if (FAILED(hr = get_buffer_bytes( v, &bytes, &blen ))) return hr;
    if (FAILED(hr = base64_encode( bytes, blen, &b64 ))) return hr;
    hr = map_set_raw( map_from_primary( i ), L"Content-MD5", b64, NULL );
    free( b64 );
    return hr;
}
static HRESULT WINAPI cth_get_ContentRange( IHttpContentHeaderCollection *i, IHttpContentRangeHeaderValue **v )
{ return scalar_get_parsed( map_from_primary( i ), L"Content-Range", (void *)header_content_range_parse, (void **)v ); }
static HRESULT WINAPI cth_put_ContentRange( IHttpContentHeaderCollection *i, IHttpContentRangeHeaderValue *v )
{ return scalar_put_stringable( map_from_primary( i ), L"Content-Range", (IUnknown *)v ); }
static HRESULT WINAPI cth_get_ContentType( IHttpContentHeaderCollection *i, IHttpMediaTypeHeaderValue **v )
{ return scalar_get_parsed( map_from_primary( i ), L"Content-Type", (void *)header_media_type_parse, (void **)v ); }
static HRESULT WINAPI cth_put_ContentType( IHttpContentHeaderCollection *i, IHttpMediaTypeHeaderValue *v )
{ return scalar_put_stringable( map_from_primary( i ), L"Content-Type", (IUnknown *)v ); }
static HRESULT WINAPI cth_get_Expires( IHttpContentHeaderCollection *i, IReference_DateTime **v )
{ return scalar_get_date( map_from_primary( i ), L"Expires", v ); }
static HRESULT WINAPI cth_put_Expires( IHttpContentHeaderCollection *i, IReference_DateTime *v )
{ return scalar_put_date( map_from_primary( i ), L"Expires", v ); }
static HRESULT WINAPI cth_get_LastModified( IHttpContentHeaderCollection *i, IReference_DateTime **v )
{ return scalar_get_date( map_from_primary( i ), L"Last-Modified", v ); }
static HRESULT WINAPI cth_put_LastModified( IHttpContentHeaderCollection *i, IReference_DateTime *v )
{ return scalar_put_date( map_from_primary( i ), L"Last-Modified", v ); }
static HRESULT WINAPI cth_Append( IHttpContentHeaderCollection *i, HSTRING n, HSTRING v )
{ return map_append_method( map_from_primary( i ), n, v ); }
static HRESULT WINAPI cth_TryAppend( IHttpContentHeaderCollection *i, HSTRING n, HSTRING v, boolean *r )
{ return map_try_append( map_from_primary( i ), n, v, r ); }

static const IHttpContentHeaderCollectionVtbl cth_vtbl =
{
    (void *)hmap_QueryInterface, (void *)hmap_AddRef, (void *)hmap_Release,
    (void *)hmap_GetIids, (void *)hmap_GetRuntimeClassName, (void *)hmap_GetTrustLevel,
    cth_get_ContentDisposition, cth_put_ContentDisposition,
    cth_get_ContentEncoding, cth_get_ContentLanguage,
    cth_get_ContentLength, cth_put_ContentLength,
    cth_get_ContentLocation, cth_put_ContentLocation,
    cth_get_ContentMD5, cth_put_ContentMD5,
    cth_get_ContentRange, cth_put_ContentRange,
    cth_get_ContentType, cth_put_ContentType,
    cth_get_Expires, cth_put_Expires,
    cth_get_LastModified, cth_put_LastModified,
    cth_Append, cth_TryAppend,
};

static HRESULT header_map_create( const WCHAR *class_name, const IID *iid, const void *vtbl, void **out )
{
    struct header_map *map;
    *out = NULL;
    if (!(map = calloc( 1, sizeof(*map) ))) return E_OUTOFMEMORY;
    map->primary_iface.lpVtbl = (IInspectableVtbl *)vtbl;
    map->IMap_HSTRING_HSTRING_iface.lpVtbl = &imap_vtbl;
    map->IIterable_iface.lpVtbl = &hmap_iter_vtbl;
    map->IStringable_iface.lpVtbl = &hmap_str_vtbl;
    map->ref = 1;
    map->class_name = class_name;
    map->primary_iid = iid;
    map->primary_vtbl = vtbl;
    InitializeCriticalSectionEx( &map->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    list_init( &map->entries );
    *out = &map->primary_iface;
    return S_OK;
}

HRESULT request_headers_create( IHttpRequestHeaderCollection **out )
{
    return header_map_create( RuntimeClass_Windows_Web_Http_Headers_HttpRequestHeaderCollection,
                              &IID_IHttpRequestHeaderCollection, &reqh_vtbl, (void **)out );
}

HRESULT response_headers_create( IHttpResponseHeaderCollection **out )
{
    return header_map_create( RuntimeClass_Windows_Web_Http_Headers_HttpResponseHeaderCollection,
                              &IID_IHttpResponseHeaderCollection, &resph_vtbl, (void **)out );
}

HRESULT content_headers_create( IHttpContentHeaderCollection **out )
{
    return header_map_create( RuntimeClass_Windows_Web_Http_Headers_HttpContentHeaderCollection,
                              &IID_IHttpContentHeaderCollection, &cth_vtbl, (void **)out );
}

void header_map_remove_internal( IHttpRequestHeaderCollection *headers, const WCHAR *name )
{
    if (headers && name) map_set_raw( map_from_primary( headers ), name, NULL, NULL );
}

static HRESULT content_headers_activate( IInspectable **out )
{
    return content_headers_create( (IHttpContentHeaderCollection **)out );
}

static struct static_factory content_headers_sf =
{
    { &static_factory_vtbl }, 1, RuntimeClass_Windows_Web_Http_Headers_HttpContentHeaderCollection,
    content_headers_activate, 0,
};

IActivationFactory *http_content_header_collection_factory = &content_headers_sf.IActivationFactory_iface;
