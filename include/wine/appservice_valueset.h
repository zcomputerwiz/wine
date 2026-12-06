/*
 * The encoding of an app-service message (a ValueSet) between the two ends of a connection (WineExplorer
 * docs/uwp/APP_SERVICES.md §3; the transport is wine/appservice_broker.h)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef __WINE_WINE_APPSERVICE_VALUESET_H
#define __WINE_WINE_APPSERVICE_VALUESET_H

/*
 * Include after windows.foundation.h, with COBJMACROS and WIDL_using_Windows_Foundation(_Collections) defined;
 * the user links combase (RoActivateInstance, RoGetActivationFactory, WindowsCreateString).
 *
 * The form (little-endian, no padding), a binary form of the applicationdata encoder's:
 *
 *   message  = value                  a ValueSet (tag APPSERVICE_VS_SET); an empty payload is "no message"
 *   value    = UINT16 tag, then by tag:
 *     0 (Empty)                       nothing: a null value
 *     PropertyType of a fixed-size scalar (UInt8 ... Boolean, DateTime ... Rect)
 *                                     the value's bytes (Boolean: one byte, 0 or 1)
 *     String                          UINT32 length in characters, then UTF-16
 *     PropertyType of a fixed-size array (UInt8Array ... RectArray but StringArray)
 *                                     UINT32 count, then the elements' bytes
 *     StringArray                     UINT32 count, then count strings as above
 *     APPSERVICE_VS_SET               UINT32 count, then count entries: a string (the key), then a value
 *
 * Anything else, an IInspectable (a Uri, say) or an Inspectable array, does not encode: the send fails with
 * HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE) (0x8007065E), as on Windows.
 *
 * The decoder runs in the receiving application on bytes from a peer it may trust less (an AppContainer sending to a
 * full-trust companion). It checks every length against the bytes it actually got before it allocates, caps the
 * nesting (APPSERVICE_VS_MAX_DEPTH) and the entries and strings it creates (APPSERVICE_VS_MAX_ITEMS), refuses an
 * unknown tag, a Boolean other than 0 or 1, and trailing bytes. Any of these fails the decode with E_INVALIDARG.
 */

#include "roapi.h"
#include "wine/appservice_broker.h"

#define APPSERVICE_VS_SET           0xffff
#define APPSERVICE_VS_MAX_DEPTH     32
#define APPSERVICE_VS_MAX_ITEMS     (1024 * 1024)
#define APPSERVICE_VS_E_TOO_LARGE   HRESULT_FROM_WIN32( ERROR_BUFFER_OVERFLOW )   /* over APPSERVICE_MAX_MESSAGE */

/* ---- the writer ---- */

struct appservice_vs_writer
{
    BYTE   *data;
    SIZE_T  size, capacity;
    HRESULT hr;
};

static inline void appservice_vs_put( struct appservice_vs_writer *w, const void *bytes, SIZE_T len )
{
    if (FAILED(w->hr)) return;
    if (len > APPSERVICE_MAX_MESSAGE - w->size) { w->hr = APPSERVICE_VS_E_TOO_LARGE; return; }
    if (w->size + len > w->capacity)
    {
        SIZE_T capacity = w->capacity ? w->capacity : 256;
        BYTE *tmp;

        while (capacity < w->size + len) capacity *= 2;
        if (capacity > APPSERVICE_MAX_MESSAGE) capacity = APPSERVICE_MAX_MESSAGE;
        if (!(tmp = realloc( w->data, capacity ))) { w->hr = E_OUTOFMEMORY; return; }
        w->data = tmp;
        w->capacity = capacity;
    }
    if (len) memcpy( w->data + w->size, bytes, len );
    w->size += len;
}

static inline void appservice_vs_put_u16( struct appservice_vs_writer *w, UINT16 v ) { appservice_vs_put( w, &v, 2 ); }
static inline void appservice_vs_put_u32( struct appservice_vs_writer *w, UINT32 v ) { appservice_vs_put( w, &v, 4 ); }

static inline void appservice_vs_put_hstring( struct appservice_vs_writer *w, HSTRING str )
{
    UINT32 len;
    const WCHAR *chars = WindowsGetStringRawBuffer( str, &len );

    appservice_vs_put_u32( w, len );
    appservice_vs_put( w, chars, (SIZE_T)len * sizeof(WCHAR) );
}

static inline void appservice_vs_encode_value( struct appservice_vs_writer *w, IInspectable *value, UINT32 depth );

/* a ValueSet (or any IMap<HSTRING, IInspectable>), entries in the map's order */
static inline void appservice_vs_encode_set( struct appservice_vs_writer *w, IMap_HSTRING_IInspectable *map,
                                             UINT32 depth )
{
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IIterator_IKeyValuePair_HSTRING_IInspectable *iterator;
    IKeyValuePair_HSTRING_IInspectable *pair;
    boolean valid = FALSE;
    UINT32 count = 0, written = 0;
    IInspectable *value;
    HSTRING key;
    HRESULT hr;

    if (FAILED(w->hr)) return;
    if (depth >= APPSERVICE_VS_MAX_DEPTH) { w->hr = HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE ); return; }
    if (FAILED(hr = IMap_HSTRING_IInspectable_get_Size( map, &count )) ||
        FAILED(hr = IMap_HSTRING_IInspectable_QueryInterface( map, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable,
                                                               (void **)&iterable )))
    {
        w->hr = hr;
        return;
    }
    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, &iterator );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    if (FAILED(hr)) { w->hr = hr; return; }
    appservice_vs_put_u16( w, APPSERVICE_VS_SET );
    appservice_vs_put_u32( w, count );
    hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iterator, &valid );
    while (SUCCEEDED(hr) && SUCCEEDED(w->hr) && valid)
    {
        if (SUCCEEDED(hr = IIterator_IKeyValuePair_HSTRING_IInspectable_get_Current( iterator, &pair )))
        {
            if (SUCCEEDED(hr = IKeyValuePair_HSTRING_IInspectable_get_Key( pair, &key )))
            {
                if (SUCCEEDED(hr = IKeyValuePair_HSTRING_IInspectable_get_Value( pair, &value )))
                {
                    appservice_vs_put_hstring( w, key );
                    appservice_vs_encode_value( w, value, depth + 1 );
                    if (value) IInspectable_Release( value );
                    written++;
                }
                WindowsDeleteString( key );
            }
            IKeyValuePair_HSTRING_IInspectable_Release( pair );
        }
        if (SUCCEEDED(hr)) hr = IIterator_IKeyValuePair_HSTRING_IInspectable_MoveNext( iterator, &valid );
    }
    IIterator_IKeyValuePair_HSTRING_IInspectable_Release( iterator );
    if (FAILED(hr)) w->hr = hr;
    else if (SUCCEEDED(w->hr) && written != count) w->hr = E_CHANGED_STATE;   /* changed while it was encoded */
}

#define APPSERVICE_VS_SCALAR( type, getter )                                                                        \
    do { type v_; if (FAILED(hr = getter( pv, &v_ ))) break;                                                        \
         appservice_vs_put_u16( w, tag ); appservice_vs_put( w, &v_, sizeof(v_) ); } while (0)
#define APPSERVICE_VS_ARRAY( type, getter )                                                                         \
    do { type *v_ = NULL; UINT32 n_ = 0; if (FAILED(hr = getter( pv, &n_, &v_ ))) break;                            \
         appservice_vs_put_u16( w, tag ); appservice_vs_put_u32( w, n_ );                                           \
         appservice_vs_put( w, v_, (SIZE_T)n_ * sizeof(type) ); CoTaskMemFree( v_ ); } while (0)

static inline void appservice_vs_encode_value( struct appservice_vs_writer *w, IInspectable *value, UINT32 depth )
{
    IMap_HSTRING_IInspectable *map;
    IPropertyValue *pv;
    PropertyType type;
    UINT16 tag;
    HRESULT hr = S_OK;

    if (FAILED(w->hr)) return;
    if (!value)
    {
        appservice_vs_put_u16( w, PropertyType_Empty );
        return;
    }
    if (SUCCEEDED(IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&pv )))
    {
        if (FAILED(hr = IPropertyValue_get_Type( pv, &type ))) type = PropertyType_OtherType;
        tag = type;
        switch (type)
        {
        case PropertyType_Empty:     appservice_vs_put_u16( w, tag ); break;
        case PropertyType_UInt8:     APPSERVICE_VS_SCALAR( BYTE, IPropertyValue_GetUInt8 ); break;
        case PropertyType_Int16:     APPSERVICE_VS_SCALAR( INT16, IPropertyValue_GetInt16 ); break;
        case PropertyType_UInt16:    APPSERVICE_VS_SCALAR( UINT16, IPropertyValue_GetUInt16 ); break;
        case PropertyType_Int32:     APPSERVICE_VS_SCALAR( INT32, IPropertyValue_GetInt32 ); break;
        case PropertyType_UInt32:    APPSERVICE_VS_SCALAR( UINT32, IPropertyValue_GetUInt32 ); break;
        case PropertyType_Int64:     APPSERVICE_VS_SCALAR( INT64, IPropertyValue_GetInt64 ); break;
        case PropertyType_UInt64:    APPSERVICE_VS_SCALAR( UINT64, IPropertyValue_GetUInt64 ); break;
        case PropertyType_Single:    APPSERVICE_VS_SCALAR( FLOAT, IPropertyValue_GetSingle ); break;
        case PropertyType_Double:    APPSERVICE_VS_SCALAR( DOUBLE, IPropertyValue_GetDouble ); break;
        case PropertyType_Char16:    APPSERVICE_VS_SCALAR( WCHAR, IPropertyValue_GetChar16 ); break;
        case PropertyType_Boolean:   APPSERVICE_VS_SCALAR( boolean, IPropertyValue_GetBoolean ); break;
        case PropertyType_DateTime:  APPSERVICE_VS_SCALAR( DateTime, IPropertyValue_GetDateTime ); break;
        case PropertyType_TimeSpan:  APPSERVICE_VS_SCALAR( TimeSpan, IPropertyValue_GetTimeSpan ); break;
        case PropertyType_Guid:      APPSERVICE_VS_SCALAR( GUID, IPropertyValue_GetGuid ); break;
        case PropertyType_Point:     APPSERVICE_VS_SCALAR( Point, IPropertyValue_GetPoint ); break;
        case PropertyType_Size:      APPSERVICE_VS_SCALAR( Size, IPropertyValue_GetSize ); break;
        case PropertyType_Rect:      APPSERVICE_VS_SCALAR( Rect, IPropertyValue_GetRect ); break;
        case PropertyType_String:
        {
            HSTRING str;

            if (FAILED(hr = IPropertyValue_GetString( pv, &str ))) break;
            appservice_vs_put_u16( w, tag );
            appservice_vs_put_hstring( w, str );
            WindowsDeleteString( str );
            break;
        }
        case PropertyType_UInt8Array:    APPSERVICE_VS_ARRAY( BYTE, IPropertyValue_GetUInt8Array ); break;
        case PropertyType_Int16Array:    APPSERVICE_VS_ARRAY( INT16, IPropertyValue_GetInt16Array ); break;
        case PropertyType_UInt16Array:   APPSERVICE_VS_ARRAY( UINT16, IPropertyValue_GetUInt16Array ); break;
        case PropertyType_Int32Array:    APPSERVICE_VS_ARRAY( INT32, IPropertyValue_GetInt32Array ); break;
        case PropertyType_UInt32Array:   APPSERVICE_VS_ARRAY( UINT32, IPropertyValue_GetUInt32Array ); break;
        case PropertyType_Int64Array:    APPSERVICE_VS_ARRAY( INT64, IPropertyValue_GetInt64Array ); break;
        case PropertyType_UInt64Array:   APPSERVICE_VS_ARRAY( UINT64, IPropertyValue_GetUInt64Array ); break;
        case PropertyType_SingleArray:   APPSERVICE_VS_ARRAY( FLOAT, IPropertyValue_GetSingleArray ); break;
        case PropertyType_DoubleArray:   APPSERVICE_VS_ARRAY( DOUBLE, IPropertyValue_GetDoubleArray ); break;
        case PropertyType_Char16Array:   APPSERVICE_VS_ARRAY( WCHAR, IPropertyValue_GetChar16Array ); break;
        case PropertyType_BooleanArray:  APPSERVICE_VS_ARRAY( boolean, IPropertyValue_GetBooleanArray ); break;
        case PropertyType_DateTimeArray: APPSERVICE_VS_ARRAY( DateTime, IPropertyValue_GetDateTimeArray ); break;
        case PropertyType_TimeSpanArray: APPSERVICE_VS_ARRAY( TimeSpan, IPropertyValue_GetTimeSpanArray ); break;
        case PropertyType_GuidArray:     APPSERVICE_VS_ARRAY( GUID, IPropertyValue_GetGuidArray ); break;
        case PropertyType_PointArray:    APPSERVICE_VS_ARRAY( Point, IPropertyValue_GetPointArray ); break;
        case PropertyType_SizeArray:     APPSERVICE_VS_ARRAY( Size, IPropertyValue_GetSizeArray ); break;
        case PropertyType_RectArray:     APPSERVICE_VS_ARRAY( Rect, IPropertyValue_GetRectArray ); break;
        case PropertyType_StringArray:
        {
            HSTRING *strs = NULL;
            UINT32 i, n = 0;

            if (FAILED(hr = IPropertyValue_GetStringArray( pv, &n, &strs ))) break;
            appservice_vs_put_u16( w, tag );
            appservice_vs_put_u32( w, n );
            for (i = 0; i < n; i++)
            {
                appservice_vs_put_hstring( w, strs[i] );
                WindowsDeleteString( strs[i] );
            }
            CoTaskMemFree( strs );
            break;
        }
        default:
            hr = HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE );
            break;
        }
        IPropertyValue_Release( pv );
        if (FAILED(hr) && SUCCEEDED(w->hr)) w->hr = hr;
        return;
    }
    if (SUCCEEDED(IInspectable_QueryInterface( value, &IID_IMap_HSTRING_IInspectable, (void **)&map )))
    {
        appservice_vs_encode_set( w, map, depth );
        IMap_HSTRING_IInspectable_Release( map );
        return;
    }
    w->hr = HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE );
}

#undef APPSERVICE_VS_SCALAR
#undef APPSERVICE_VS_ARRAY

/* Encode a message: *data (free() it) and *size; a NULL message is an empty payload. Fails with
 * HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE) for a value outside the documented set, APPSERVICE_VS_E_TOO_LARGE over
 * APPSERVICE_MAX_MESSAGE. */
static inline HRESULT appservice_vs_encode( IInspectable *message, BYTE **data, SIZE_T *size )
{
    struct appservice_vs_writer w = { 0 };
    IMap_HSTRING_IInspectable *map;

    *data = NULL;
    *size = 0;
    if (!message) return S_OK;
    if (FAILED(IInspectable_QueryInterface( message, &IID_IMap_HSTRING_IInspectable, (void **)&map )))
        return HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE );
    appservice_vs_encode_set( &w, map, 0 );
    IMap_HSTRING_IInspectable_Release( map );
    if (FAILED(w.hr))
    {
        free( w.data );
        return w.hr;
    }
    *data = w.data;
    *size = w.size;
    return S_OK;
}

/* ---- the reader ---- */

struct appservice_vs_reader
{
    const BYTE            *data;
    SIZE_T                 size, pos;
    UINT32                 items;       /* entries and strings created so far */
    IPropertyValueStatics *statics;
};

static inline BOOL appservice_vs_get( struct appservice_vs_reader *r, void *out, SIZE_T len )
{
    if (len > r->size - r->pos) return FALSE;
    memcpy( out, r->data + r->pos, len );
    r->pos += len;
    return TRUE;
}

static inline BOOL appservice_vs_get_u32( struct appservice_vs_reader *r, UINT32 *v ) { return appservice_vs_get( r, v, 4 ); }

/* a string: its length is checked against the bytes left before anything is allocated */
static inline HRESULT appservice_vs_get_hstring( struct appservice_vs_reader *r, HSTRING *str )
{
    UINT32 len;

    *str = NULL;
    if (!appservice_vs_get_u32( r, &len ) || (UINT64)len * sizeof(WCHAR) > r->size - r->pos) return E_INVALIDARG;
    if (++r->items > APPSERVICE_VS_MAX_ITEMS) return E_INVALIDARG;
    if (!len) return S_OK;
    /* the characters may sit unaligned in the payload: WindowsCreateString copies them */
    {
        WCHAR *copy;
        HRESULT hr;

        if (!(copy = malloc( (SIZE_T)len * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        memcpy( copy, r->data + r->pos, (SIZE_T)len * sizeof(WCHAR) );
        r->pos += (SIZE_T)len * sizeof(WCHAR);
        hr = WindowsCreateString( copy, len, str );
        free( copy );
        return hr;
    }
}

static inline HRESULT appservice_vs_decode_value( struct appservice_vs_reader *r, UINT32 depth, IInspectable **value );

struct appservice_vs_entry
{
    HSTRING       key;
    IInspectable *item;
};

static inline int __cdecl appservice_vs_entry_cmp( const void *a, const void *b )
{
    const struct appservice_vs_entry *x = a, *y = b;
    INT32 result = 0;

    WindowsCompareStringOrdinal( x->key, y->key, &result );
    return result;
}

/* The entries are decoded first and inserted in ascending key order: a map that keeps its keys sorted then only ever
 * appends, whatever order the peer sent them in (inserting in descending order would shift the whole map each time). */
static inline HRESULT appservice_vs_decode_set( struct appservice_vs_reader *r, UINT32 depth, IInspectable **value )
{
    IMap_HSTRING_IInspectable *map = NULL;
    struct appservice_vs_entry *entries;
    IInspectable *set = NULL;
    UINT32 count, done = 0, i;
    boolean replaced;
    HSTRING name;
    HRESULT hr = S_OK;

    *value = NULL;
    if (depth >= APPSERVICE_VS_MAX_DEPTH) return E_INVALIDARG;
    /* every entry takes at least a key length and a tag */
    if (!appservice_vs_get_u32( r, &count ) || (UINT64)count * 6 > r->size - r->pos) return E_INVALIDARG;
    if (count > APPSERVICE_VS_MAX_ITEMS - r->items) return E_INVALIDARG;
    r->items += count;
    if (!(entries = calloc( count ? count : 1, sizeof(*entries) ))) return E_OUTOFMEMORY;
    for (; done < count; done++)
    {
        if (FAILED(hr = appservice_vs_get_hstring( r, &entries[done].key ))) break;
        if (FAILED(hr = appservice_vs_decode_value( r, depth + 1, &entries[done].item )))
        {
            WindowsDeleteString( entries[done].key );
            break;
        }
    }
    if (SUCCEEDED(hr) && count > 1)
    {
        INT32 result;

        qsort( entries, count, sizeof(*entries), appservice_vs_entry_cmp );
        /* a key twice is not a set this encoder writes: after the sort the two are neighbours */
        for (i = 1; i < count && SUCCEEDED(hr); i++)
            if (SUCCEEDED(hr = WindowsCompareStringOrdinal( entries[i - 1].key, entries[i].key, &result )) && !result)
                hr = E_INVALIDARG;
    }
    if (SUCCEEDED(hr) &&
        SUCCEEDED(hr = WindowsCreateString( L"Windows.Foundation.Collections.ValueSet",
                                            ARRAY_SIZE(L"Windows.Foundation.Collections.ValueSet") - 1, &name )))
    {
        hr = RoActivateInstance( name, &set );
        WindowsDeleteString( name );
        if (SUCCEEDED(hr)) hr = IInspectable_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map );
        for (i = 0; SUCCEEDED(hr) && i < count; i++)
            if (SUCCEEDED(hr = IMap_HSTRING_IInspectable_Insert( map, entries[i].key, entries[i].item, &replaced )) &&
                replaced)
                hr = E_INVALIDARG;
    }
    for (i = 0; i < done; i++)
    {
        WindowsDeleteString( entries[i].key );
        if (entries[i].item) IInspectable_Release( entries[i].item );
    }
    free( entries );
    if (map) IMap_HSTRING_IInspectable_Release( map );
    if (FAILED(hr))
    {
        if (set) IInspectable_Release( set );
        return hr;
    }
    *value = set;
    return S_OK;
}

#define APPSERVICE_VS_SCALAR( type, creator )                                                                       \
    do { type v_; if (!appservice_vs_get( r, &v_, sizeof(v_) )) return E_INVALIDARG;                               \
         return creator( r->statics, v_, value ); } while (0)
#define APPSERVICE_VS_ARRAY( type, creator )                                                                        \
    do { type *v_; UINT32 n_; HRESULT hr_;                                                                          \
         if (!appservice_vs_get_u32( r, &n_ ) || (UINT64)n_ * sizeof(type) > r->size - r->pos) return E_INVALIDARG; \
         if (!(v_ = malloc( n_ ? (SIZE_T)n_ * sizeof(type) : 1 ))) return E_OUTOFMEMORY;                            \
         appservice_vs_get( r, v_, (SIZE_T)n_ * sizeof(type) );                                                     \
         hr_ = creator( r->statics, n_, v_, value ); free( v_ ); return hr_; } while (0)

static inline HRESULT appservice_vs_decode_value( struct appservice_vs_reader *r, UINT32 depth, IInspectable **value )
{
    UINT16 tag;

    *value = NULL;
    if (!appservice_vs_get( r, &tag, sizeof(tag) )) return E_INVALIDARG;
    switch (tag)
    {
    case PropertyType_Empty:     return S_OK;
    case PropertyType_UInt8:     APPSERVICE_VS_SCALAR( BYTE, IPropertyValueStatics_CreateUInt8 );
    case PropertyType_Int16:     APPSERVICE_VS_SCALAR( INT16, IPropertyValueStatics_CreateInt16 );
    case PropertyType_UInt16:    APPSERVICE_VS_SCALAR( UINT16, IPropertyValueStatics_CreateUInt16 );
    case PropertyType_Int32:     APPSERVICE_VS_SCALAR( INT32, IPropertyValueStatics_CreateInt32 );
    case PropertyType_UInt32:    APPSERVICE_VS_SCALAR( UINT32, IPropertyValueStatics_CreateUInt32 );
    case PropertyType_Int64:     APPSERVICE_VS_SCALAR( INT64, IPropertyValueStatics_CreateInt64 );
    case PropertyType_UInt64:    APPSERVICE_VS_SCALAR( UINT64, IPropertyValueStatics_CreateUInt64 );
    case PropertyType_Single:    APPSERVICE_VS_SCALAR( FLOAT, IPropertyValueStatics_CreateSingle );
    case PropertyType_Double:    APPSERVICE_VS_SCALAR( DOUBLE, IPropertyValueStatics_CreateDouble );
    case PropertyType_Char16:    APPSERVICE_VS_SCALAR( WCHAR, IPropertyValueStatics_CreateChar16 );
    case PropertyType_DateTime:  APPSERVICE_VS_SCALAR( DateTime, IPropertyValueStatics_CreateDateTime );
    case PropertyType_TimeSpan:  APPSERVICE_VS_SCALAR( TimeSpan, IPropertyValueStatics_CreateTimeSpan );
    case PropertyType_Guid:      APPSERVICE_VS_SCALAR( GUID, IPropertyValueStatics_CreateGuid );
    case PropertyType_Point:     APPSERVICE_VS_SCALAR( Point, IPropertyValueStatics_CreatePoint );
    case PropertyType_Size:      APPSERVICE_VS_SCALAR( Size, IPropertyValueStatics_CreateSize );
    case PropertyType_Rect:      APPSERVICE_VS_SCALAR( Rect, IPropertyValueStatics_CreateRect );
    case PropertyType_Boolean:
    {
        BYTE v;

        if (!appservice_vs_get( r, &v, 1 ) || v > 1) return E_INVALIDARG;
        return IPropertyValueStatics_CreateBoolean( r->statics, v, value );
    }
    case PropertyType_String:
    {
        HSTRING str;
        HRESULT hr;

        if (FAILED(hr = appservice_vs_get_hstring( r, &str ))) return hr;
        hr = IPropertyValueStatics_CreateString( r->statics, str, value );
        WindowsDeleteString( str );
        return hr;
    }
    case PropertyType_UInt8Array:    APPSERVICE_VS_ARRAY( BYTE, IPropertyValueStatics_CreateUInt8Array );
    case PropertyType_Int16Array:    APPSERVICE_VS_ARRAY( INT16, IPropertyValueStatics_CreateInt16Array );
    case PropertyType_UInt16Array:   APPSERVICE_VS_ARRAY( UINT16, IPropertyValueStatics_CreateUInt16Array );
    case PropertyType_Int32Array:    APPSERVICE_VS_ARRAY( INT32, IPropertyValueStatics_CreateInt32Array );
    case PropertyType_UInt32Array:   APPSERVICE_VS_ARRAY( UINT32, IPropertyValueStatics_CreateUInt32Array );
    case PropertyType_Int64Array:    APPSERVICE_VS_ARRAY( INT64, IPropertyValueStatics_CreateInt64Array );
    case PropertyType_UInt64Array:   APPSERVICE_VS_ARRAY( UINT64, IPropertyValueStatics_CreateUInt64Array );
    case PropertyType_SingleArray:   APPSERVICE_VS_ARRAY( FLOAT, IPropertyValueStatics_CreateSingleArray );
    case PropertyType_DoubleArray:   APPSERVICE_VS_ARRAY( DOUBLE, IPropertyValueStatics_CreateDoubleArray );
    case PropertyType_Char16Array:   APPSERVICE_VS_ARRAY( WCHAR, IPropertyValueStatics_CreateChar16Array );
    case PropertyType_DateTimeArray: APPSERVICE_VS_ARRAY( DateTime, IPropertyValueStatics_CreateDateTimeArray );
    case PropertyType_TimeSpanArray: APPSERVICE_VS_ARRAY( TimeSpan, IPropertyValueStatics_CreateTimeSpanArray );
    case PropertyType_GuidArray:     APPSERVICE_VS_ARRAY( GUID, IPropertyValueStatics_CreateGuidArray );
    case PropertyType_PointArray:    APPSERVICE_VS_ARRAY( Point, IPropertyValueStatics_CreatePointArray );
    case PropertyType_SizeArray:     APPSERVICE_VS_ARRAY( Size, IPropertyValueStatics_CreateSizeArray );
    case PropertyType_RectArray:     APPSERVICE_VS_ARRAY( Rect, IPropertyValueStatics_CreateRectArray );
    case PropertyType_BooleanArray:
    {
        boolean *v;
        UINT32 n, i;
        HRESULT hr;

        if (!appservice_vs_get_u32( r, &n ) || n > r->size - r->pos) return E_INVALIDARG;
        if (!(v = malloc( n ? n : 1 ))) return E_OUTOFMEMORY;
        appservice_vs_get( r, v, n );
        for (i = 0; i < n; i++) if (v[i] > 1) break;
        hr = i < n ? E_INVALIDARG : IPropertyValueStatics_CreateBooleanArray( r->statics, n, v, value );
        free( v );
        return hr;
    }
    case PropertyType_StringArray:
    {
        HSTRING *strs;
        UINT32 n, i;
        HRESULT hr = S_OK;

        /* every string takes at least its length, and counts as an item: both before anything is allocated */
        if (!appservice_vs_get_u32( r, &n ) || (UINT64)n * 4 > r->size - r->pos) return E_INVALIDARG;
        if (n > APPSERVICE_VS_MAX_ITEMS - r->items) return E_INVALIDARG;
        if (!(strs = calloc( n ? n : 1, sizeof(*strs) ))) return E_OUTOFMEMORY;
        for (i = 0; i < n && SUCCEEDED(hr); i++) hr = appservice_vs_get_hstring( r, &strs[i] );
        if (SUCCEEDED(hr)) hr = IPropertyValueStatics_CreateStringArray( r->statics, n, strs, value );
        for (i = 0; i < n; i++) WindowsDeleteString( strs[i] );
        free( strs );
        return hr;
    }
    case APPSERVICE_VS_SET:
        return appservice_vs_decode_set( r, depth, value );
    }
    return E_INVALIDARG;
}

#undef APPSERVICE_VS_SCALAR
#undef APPSERVICE_VS_ARRAY

/* Decode a message from exactly size bytes: *message is a ValueSet, or NULL for an empty payload. E_INVALIDARG for
 * anything malformed (see above). */
static inline HRESULT appservice_vs_decode( const BYTE *data, SIZE_T size, IInspectable **message )
{
    struct appservice_vs_reader r = { data, size, 0, 0, NULL };
    IInspectable *value = NULL;
    HSTRING name;
    UINT16 tag;
    HRESULT hr;

    *message = NULL;
    if (!size) return S_OK;
    /* the message itself is a set */
    if (size < sizeof(tag)) return E_INVALIDARG;
    memcpy( &tag, data, sizeof(tag) );
    if (tag != APPSERVICE_VS_SET) return E_INVALIDARG;
    if (FAILED(hr = WindowsCreateString( L"Windows.Foundation.PropertyValue",
                                         ARRAY_SIZE(L"Windows.Foundation.PropertyValue") - 1, &name )))
        return hr;
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&r.statics );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;
    hr = appservice_vs_decode_value( &r, 0, &value );
    IPropertyValueStatics_Release( r.statics );
    if (SUCCEEDED(hr) && r.pos != r.size) hr = E_INVALIDARG;   /* trailing bytes */
    if (FAILED(hr))
    {
        if (value) IInspectable_Release( value );
        return hr;
    }
    *message = value;
    return S_OK;
}

#endif /* __WINE_WINE_APPSERVICE_VALUESET_H */
