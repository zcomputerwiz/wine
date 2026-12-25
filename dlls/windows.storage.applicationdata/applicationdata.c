/*
 * Windows.Storage.ApplicationData (WineExplorer UWP U1.4)
 *
 * Copyright 2024 Mohamad Al-Jaf (skeleton)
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
#include <stdio.h>
#include <wchar.h>
#include <locale.h>

#include "private.h"
#include "winreg.h"
#include "appmodel.h"
#include "roapi.h"
#include "objbase.h"
#include "shlwapi.h"
#include "initguid.h"
#include "wine/weakref.h"
#include "xmllite.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(data);

/*
 * The data of a package, as observed on Windows 11 (tests/uwp/u1_1/README.md):
 *   %LOCALAPPDATA%\Packages\<family>\LocalState, TempState, RoamingState, LocalCache  (created on first use)
 *   LocalSettings and RoamingSettings: containers of typed values; here in the registry of the user,
 *   HKCU\Software\WineExplorer\Packages\<family>\<Local|Roaming>\<container>, one string per value ("i4:-7")
 *   ClearAsync(Local) removes the local files and settings; ClearAllAsync everything.
 * An unpackaged process has no application data.
 */

#define MAX_SETTINGS_PATH 1024

/* ---- an already completed IAsyncAction ------------------------------------------------------------- */

struct completed_action
{
    IAsyncAction IAsyncAction_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    HRESULT result;
    IAsyncActionCompletedHandler *handler;
};

static inline struct completed_action *impl_from_IAsyncAction( IAsyncAction *iface )
{
    return CONTAINING_RECORD( iface, struct completed_action, IAsyncAction_iface );
}

static inline struct completed_action *impl_from_IAsyncInfo( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct completed_action, IAsyncInfo_iface );
}

static HRESULT WINAPI action_QueryInterface( IAsyncAction *iface, REFIID iid, void **out )
{
    struct completed_action *impl = impl_from_IAsyncAction( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAsyncAction ))
        *out = &impl->IAsyncAction_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo ))
        *out = &impl->IAsyncInfo_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI action_AddRef( IAsyncAction *iface )
{
    return InterlockedIncrement( &impl_from_IAsyncAction( iface )->ref );
}

static ULONG WINAPI action_Release( IAsyncAction *iface )
{
    struct completed_action *impl = impl_from_IAsyncAction( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->handler) IAsyncActionCompletedHandler_Release( impl->handler );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI action_GetIids( IAsyncAction *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI action_GetRuntimeClassName( IAsyncAction *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI action_GetTrustLevel( IAsyncAction *iface, TrustLevel *level ) { *level = BaseTrust; return S_OK; }

static HRESULT WINAPI action_put_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler *handler )
{
    struct completed_action *impl = impl_from_IAsyncAction( iface );

    if (impl->handler) return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    if ((impl->handler = handler)) IAsyncActionCompletedHandler_AddRef( handler );
    if (handler) IAsyncActionCompletedHandler_Invoke( handler, iface, SUCCEEDED(impl->result) ? Completed : Error );
    return S_OK;
}

static HRESULT WINAPI action_get_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler **handler )
{
    struct completed_action *impl = impl_from_IAsyncAction( iface );

    if ((*handler = impl->handler)) IAsyncActionCompletedHandler_AddRef( *handler );
    return S_OK;
}

/* no arguments: a stdcall function with another one would take one too many from the 32-bit stack */
static HRESULT WINAPI action_GetResults( IAsyncAction *iface )
{
    return impl_from_IAsyncAction( iface )->result;
}

static const IAsyncActionVtbl action_vtbl =
{
    action_QueryInterface,
    action_AddRef,
    action_Release,
    action_GetIids,
    action_GetRuntimeClassName,
    action_GetTrustLevel,
    action_put_Completed,
    action_get_Completed,
    action_GetResults,
};

static HRESULT WINAPI info_QueryInterface( IAsyncInfo *iface, REFIID iid, void **out )
{
    return action_QueryInterface( &impl_from_IAsyncInfo( iface )->IAsyncAction_iface, iid, out );
}

static ULONG WINAPI info_AddRef( IAsyncInfo *iface )
{
    return action_AddRef( &impl_from_IAsyncInfo( iface )->IAsyncAction_iface );
}

static ULONG WINAPI info_Release( IAsyncInfo *iface )
{
    return action_Release( &impl_from_IAsyncInfo( iface )->IAsyncAction_iface );
}

static HRESULT WINAPI info_GetIids( IAsyncInfo *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI info_GetRuntimeClassName( IAsyncInfo *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI info_GetTrustLevel( IAsyncInfo *iface, TrustLevel *level ) { *level = BaseTrust; return S_OK; }
static HRESULT WINAPI info_get_Id( IAsyncInfo *iface, UINT32 *id ) { *id = 1; return S_OK; }

static HRESULT WINAPI info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    *status = SUCCEEDED(impl_from_IAsyncInfo( iface )->result) ? Completed : Error;
    return S_OK;
}

static HRESULT WINAPI info_get_ErrorCode( IAsyncInfo *iface, HRESULT *code )
{
    *code = impl_from_IAsyncInfo( iface )->result;
    return S_OK;
}

static HRESULT WINAPI info_Cancel( IAsyncInfo *iface ) { return S_OK; }
static HRESULT WINAPI info_Close( IAsyncInfo *iface ) { return S_OK; }

static const IAsyncInfoVtbl info_vtbl =
{
    info_QueryInterface,
    info_AddRef,
    info_Release,
    info_GetIids,
    info_GetRuntimeClassName,
    info_GetTrustLevel,
    info_get_Id,
    info_get_Status,
    info_get_ErrorCode,
    info_Cancel,
    info_Close,
};

static HRESULT completed_action_create( HRESULT result, IAsyncAction **out )
{
    struct completed_action *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncAction_iface.lpVtbl = &action_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &info_vtbl;
    impl->ref = 1;
    impl->result = result;
    *out = &impl->IAsyncAction_iface;
    return S_OK;
}

/* ---- values on disk -------------------------------------------------------------------------------------- */

static IPropertyValueStatics *value_statics;

static IPropertyValueStatics *get_value_statics(void)
{
    IPropertyValueStatics *statics = NULL, *old;
    HSTRING name;

    if (value_statics) return value_statics;
    if (FAILED(WindowsCreateString( L"Windows.Foundation.PropertyValue", 32, &name ))) return NULL;
    RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    if (!statics) return NULL;
    if ((old = InterlockedCompareExchangePointer( (void **)&value_statics, statics, NULL )))
    {
        IPropertyValueStatics_Release( statics );
        statics = old;
    }
    return statics;
}

/* The decimal point of the stored numbers must not depend on what the program has set: ucrtbase is the program's, too. */
static _locale_t c_locale(void)
{
    static _locale_t c_locale;
    _locale_t old, locale;

    if (c_locale) return c_locale;
    locale = _create_locale( LC_ALL, "C" );
    if (!(old = InterlockedCompareExchangePointer( (void **)&c_locale, locale, NULL ))) return locale;
    _free_locale( locale );
    return old;
}

/* As on Windows: a value has up to 8 KB, a composite value 64 KB with its names (by the sizes at which it is refused, an entry
 * has 12 bytes and its name with the end, and takes a multiple of 8), a name 254 characters. The program gets an error for
 * more, and the old value stays. */
#define MAX_VALUE_SIZE     0x2000
#define MAX_COMPOSITE_SIZE 0x10000
#define MAX_NAME_LENGTH    254

struct writer
{
    WCHAR *text;
    size_t length, capacity;
    HRESULT failed; /* what the program gets then */
    UINT64 size;    /* of the values as Windows counts them */
};

static void write_string( struct writer *w, const WCHAR *text )
{
    size_t len = wcslen( text );

    if (w->failed) return;
    if (w->length + len + 1 > w->capacity)
    {
        size_t capacity = max( w->capacity * 2, w->length + len + 256 );
        WCHAR *tmp = realloc( w->text, capacity * sizeof(WCHAR) );

        if (!tmp) { w->failed = E_OUTOFMEMORY; return; }
        w->text = tmp;
        w->capacity = capacity;
    }
    memcpy( w->text + w->length, text, (len + 1) * sizeof(WCHAR) );
    w->length += len;
}

static void write_format( struct writer *w, const WCHAR *format, ... )
{
    WCHAR buffer[128];
    va_list args;

    va_start( args, format );
    _vsnwprintf_l( buffer, ARRAY_SIZE(buffer), format, c_locale(), args );
    va_end( args );
    write_string( w, buffer );
}

static void encode_value( struct writer *w, IInspectable *value );

static void encode_entry( void *context, const WCHAR *key, IInspectable *value )
{
    struct writer *w = context;
    struct writer inner = {0};

    encode_value( &inner, value );
    write_format( w, L"%u:", (unsigned int)wcslen( key ) );
    write_string( w, key );
    write_format( w, L"%u:", (unsigned int)(inner.text ? wcslen( inner.text ) : 0) );
    if (inner.text) write_string( w, inner.text );
    if (inner.failed) w->failed = inner.failed;
    w->size += (12 + (wcslen( key ) + 1) * sizeof(WCHAR) + inner.size + 7) & ~7;
    free( inner.text );
}

/* the types whose arrays are stored as they are in memory */
#define ARRAY_TYPES \
    X(UInt8, BYTE) \
    X(Int16, INT16) \
    X(UInt16, UINT16) \
    X(Int32, INT32) \
    X(UInt32, UINT32) \
    X(Int64, INT64) \
    X(UInt64, UINT64) \
    X(Single, FLOAT) \
    X(Double, DOUBLE) \
    X(Char16, WCHAR) \
    X(Boolean, boolean) \
    X(DateTime, DateTime) \
    X(TimeSpan, TimeSpan) \
    X(Guid, GUID) \
    X(Point, Point) \
    X(Size, Size) \
    X(Rect, Rect)

static void write_bytes( struct writer *w, const void *data, size_t size )
{
    static const WCHAR digits[] = L"0123456789abcdef";
    const BYTE *bytes = data;
    WCHAR *text;
    size_t i;

    if (!(text = malloc( (size * 2 + 1) * sizeof(WCHAR) ))) { w->failed = E_OUTOFMEMORY; return; }
    for (i = 0; i < size; i++)
    {
        text[i * 2] = digits[bytes[i] >> 4];
        text[i * 2 + 1] = digits[bytes[i] & 15];
    }
    text[size * 2] = 0;
    write_string( w, text );
    free( text );
}

/* "a<type>:" and the bytes, "as:<count>:" and length-prefixed strings; FALSE when it is no array of these. An empty
 * one is refused, as on Windows. */
static BOOL encode_array( struct writer *w, IPropertyValue *pv, PropertyType type )
{
    UINT32 i, count = 0;

    switch (type)
    {
#define X(name, ctype) \
    case PropertyType_##name##Array: \
    { \
        ctype *values = NULL; \
        if (FAILED(IPropertyValue_Get##name##Array( pv, &count, &values ))) w->failed = E_FAIL; \
        else if (!count) w->failed = HRESULT_FROM_WIN32( ERROR_INCORRECT_SIZE ); \
        else \
        { \
            write_format( w, L"a%u:", type ); \
            write_bytes( w, values, count * sizeof(*values) ); \
            w->size = (UINT64)count * sizeof(*values); \
        } \
        CoTaskMemFree( values ); \
        return TRUE; \
    }
    ARRAY_TYPES
#undef X
    case PropertyType_StringArray:
    {
        HSTRING *values = NULL;

        if (FAILED(IPropertyValue_GetStringArray( pv, &count, &values ))) { w->failed = E_FAIL; return TRUE; }
        if (!count) w->failed = HRESULT_FROM_WIN32( ERROR_INCORRECT_SIZE );
        write_format( w, L"as:%u:", count );
        for (i = 0; i < count; i++)
        {
            const WCHAR *text = WindowsGetStringRawBuffer( values[i], NULL );

            write_format( w, L"%u:", (unsigned int)wcslen( text ) );
            write_string( w, text );
            w->size += sizeof(UINT32) + (wcslen( text ) + 1) * sizeof(WCHAR);
            WindowsDeleteString( values[i] );
        }
        CoTaskMemFree( values );
        return TRUE;
    }
    default:
        return FALSE;
    }
}

/* "s:text", "i4:-7", ... and "o:<count>:" then length-prefixed key and value for a composite value */
static void encode_value( struct writer *w, IInspectable *value )
{
    IPropertyValue *pv;
    IPropertySet *set;
    PropertyType type;
    HSTRING text;
    WCHAR buffer[64];

    if (!value) { w->failed = E_INVALIDARG; return; }
    if (SUCCEEDED(IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&pv )))
    {
        if (FAILED(IPropertyValue_get_Type( pv, &type ))) w->failed = E_FAIL;
        else switch (type)
        {
        case PropertyType_UInt8:  { BYTE v; IPropertyValue_GetUInt8( pv, &v ); write_format( w, L"u1:%u", v ); w->size = sizeof(v); break; }
        case PropertyType_Int16:  { INT16 v; IPropertyValue_GetInt16( pv, &v ); write_format( w, L"i2:%d", v ); w->size = sizeof(v); break; }
        case PropertyType_UInt16: { UINT16 v; IPropertyValue_GetUInt16( pv, &v ); write_format( w, L"u2:%u", v ); w->size = sizeof(v); break; }
        case PropertyType_Int32:  { INT32 v; IPropertyValue_GetInt32( pv, &v ); write_format( w, L"i4:%d", v ); w->size = sizeof(v); break; }
        case PropertyType_UInt32: { UINT32 v; IPropertyValue_GetUInt32( pv, &v ); write_format( w, L"u4:%u", v ); w->size = sizeof(v); break; }
        case PropertyType_Int64:  { INT64 v; IPropertyValue_GetInt64( pv, &v ); write_format( w, L"i8:%I64d", v ); w->size = sizeof(v); break; }
        case PropertyType_UInt64: { UINT64 v; IPropertyValue_GetUInt64( pv, &v ); write_format( w, L"u8:%I64u", v ); w->size = sizeof(v); break; }
        case PropertyType_Single: { FLOAT v; IPropertyValue_GetSingle( pv, &v ); write_format( w, L"f4:%.9g", v ); w->size = sizeof(v); break; }
        case PropertyType_Double: { DOUBLE v; IPropertyValue_GetDouble( pv, &v ); write_format( w, L"f8:%.17g", v ); w->size = sizeof(v); break; }
        case PropertyType_Boolean: { boolean v; IPropertyValue_GetBoolean( pv, &v ); write_string( w, v ? L"b:1" : L"b:0" ); w->size = sizeof(v); break; }
        case PropertyType_Char16: { WCHAR v; IPropertyValue_GetChar16( pv, &v ); write_format( w, L"c:%u", v ); w->size = sizeof(v); break; }
        case PropertyType_DateTime: { DateTime v; IPropertyValue_GetDateTime( pv, &v ); write_format( w, L"dt:%I64d", v.UniversalTime ); w->size = sizeof(v); break; }
        case PropertyType_TimeSpan: { TimeSpan v; IPropertyValue_GetTimeSpan( pv, &v ); write_format( w, L"ts:%I64d", v.Duration ); w->size = sizeof(v); break; }
        case PropertyType_Guid: { GUID v; IPropertyValue_GetGuid( pv, &v ); StringFromGUID2( &v, buffer, ARRAY_SIZE(buffer) ); write_string( w, L"g:" ); write_string( w, buffer ); w->size = sizeof(v); break; }
        case PropertyType_Point: { Point v; IPropertyValue_GetPoint( pv, &v ); write_format( w, L"pt:%.9g,%.9g", v.X, v.Y ); w->size = sizeof(v); break; }
        case PropertyType_Size: { Size v; IPropertyValue_GetSize( pv, &v ); write_format( w, L"sz:%.9g,%.9g", v.Width, v.Height ); w->size = sizeof(v); break; }
        case PropertyType_Rect: { Rect v; IPropertyValue_GetRect( pv, &v ); write_format( w, L"rc:%.9g,%.9g,%.9g,%.9g", v.X, v.Y, v.Width, v.Height ); w->size = sizeof(v); break; }
        case PropertyType_String:
            if (SUCCEEDED(IPropertyValue_GetString( pv, &text )))
            {
                write_string( w, L"s:" );
                write_string( w, WindowsGetStringRawBuffer( text, NULL ) );
                w->size = (WindowsGetStringLen( text ) + 1) * sizeof(WCHAR);
                WindowsDeleteString( text );
            }
            else w->failed = E_FAIL;
            break;
        default:
            if (encode_array( w, pv, type )) break;
            FIXME( "property type %d cannot be stored.\n", type );
            w->failed = HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE );
        }
        IPropertyValue_Release( pv );
        if (!w->failed && w->size > MAX_VALUE_SIZE) w->failed = HRESULT_FROM_WIN32( ERROR_STATE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED );
        return;
    }
    if (SUCCEEDED(IInspectable_QueryInterface( value, &IID_IPropertySet, (void **)&set )))
    {
        struct writer entries = {0};
        UINT32 count = 0;
        IMap_HSTRING_IInspectable *map;

        if (SUCCEEDED(IPropertySet_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map )))
        {
            IMap_HSTRING_IInspectable_get_Size( map, &count );
            IMap_HSTRING_IInspectable_Release( map );
        }
        property_set_enum( set, encode_entry, &entries );
        write_format( w, L"o:%u:", count );
        if (entries.text) write_string( w, entries.text );
        if (entries.failed) w->failed = entries.failed;
        else if (entries.size + 8 > MAX_COMPOSITE_SIZE) w->failed = HRESULT_FROM_WIN32( ERROR_STATE_COMPOSITE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED );
        free( entries.text );
        IPropertySet_Release( set );
        return;
    }
    w->failed = HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE );
}

/* a number up to ':', advancing the cursor; (UINT32)-1 when there is none */
static UINT32 read_count( const WCHAR **cursor )
{
    WCHAR *end;
    unsigned long value = wcstoul( *cursor, &end, 10 );

    if (end == *cursor || *end != ':') return ~0u;
    *cursor = end + 1;
    return value;
}

static HRESULT decode_value( const WCHAR *text, size_t len, IInspectable **value );

static HRESULT decode_entries( const WCHAR *text, size_t len, UINT32 count, IPropertySet *set )
{
    const WCHAR *end = text + len;
    UINT32 i;

    for (i = 0; i < count; i++)
    {
        UINT32 key_len, value_len;
        WCHAR *key;
        HSTRING hkey;
        IInspectable *value;
        HRESULT hr;

        if ((key_len = read_count( &text )) == ~0u || text + key_len > end) return E_FAIL;
        if (!(key = malloc( (key_len + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
        memcpy( key, text, key_len * sizeof(WCHAR) );
        key[key_len] = 0;
        text += key_len;
        if ((value_len = read_count( &text )) == ~0u || text + value_len > end) { free( key ); return E_FAIL; }
        hr = decode_value( text, value_len, &value );
        text += value_len;
        if (SUCCEEDED(hr)) hr = WindowsCreateString( key, key_len, &hkey );
        free( key );
        if (FAILED(hr)) return hr;
        hr = property_set_load( set, hkey, value );
        WindowsDeleteString( hkey );
        IInspectable_Release( value );
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}

static BOOL read_floats( const WCHAR *text, FLOAT *values, UINT32 count )
{
    WCHAR *end;
    UINT32 i;

    for (i = 0; i < count; i++)
    {
        values[i] = _wcstod_l( text, &end, c_locale() );
        if (end == text || *end != (i + 1 < count ? ',' : 0)) return FALSE;
        text = end + 1;
    }
    return TRUE;
}

static int hex_digit( WCHAR c )
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static HRESULT decode_array( IPropertyValueStatics *statics, PropertyType type, const WCHAR *text, IInspectable **value )
{
    size_t i, size = wcslen( text ) / 2;
    HRESULT hr = E_FAIL;
    BYTE *bytes;

    if (wcslen( text ) % 2) return E_FAIL;
    if (!(bytes = malloc( max( size, 1 ) ))) return E_OUTOFMEMORY;
    for (i = 0; i < size; i++)
    {
        int high = hex_digit( text[i * 2] ), low = hex_digit( text[i * 2 + 1] );

        if (high < 0 || low < 0) { free( bytes ); return E_FAIL; }
        bytes[i] = high << 4 | low;
    }
    switch (type)
    {
#define X(name, ctype) \
    case PropertyType_##name##Array: \
        if (!(size % sizeof(ctype))) hr = IPropertyValueStatics_Create##name##Array( statics, size / sizeof(ctype), (ctype *)bytes, value ); \
        break;
    ARRAY_TYPES
#undef X
    default:
        break;
    }
    free( bytes );
    return hr;
}

static HRESULT decode_strings( IPropertyValueStatics *statics, const WCHAR *text, IInspectable **value )
{
    const WCHAR *end = text + wcslen( text );
    UINT32 i, len, count = read_count( &text );
    HSTRING *strings;
    HRESULT hr = S_OK;

    /* every string takes two characters at least */
    if (count == ~0u || count > (end - text) / 2) return E_FAIL;
    if (!(strings = calloc( max( count, 1 ), sizeof(*strings) ))) return E_OUTOFMEMORY;
    for (i = 0; i < count && SUCCEEDED(hr); i++)
    {
        if ((len = read_count( &text )) == ~0u || len > end - text) hr = E_FAIL;
        else
        {
            hr = WindowsCreateString( text, len, &strings[i] );
            text += len;
        }
    }
    if (SUCCEEDED(hr)) hr = IPropertyValueStatics_CreateStringArray( statics, count, strings, value );
    for (i = 0; i < count; i++) WindowsDeleteString( strings[i] );
    free( strings );
    return hr;
}

static HRESULT decode_value( const WCHAR *text, size_t len, IInspectable **value )
{
    IPropertyValueStatics *statics = get_value_statics();
    WCHAR *copy, *colon, *end;
    HRESULT hr = E_FAIL;

    *value = NULL;
    if (!statics) return E_FAIL;
    if (!(copy = malloc( (len + 1) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( copy, text, len * sizeof(WCHAR) );
    copy[len] = 0;
    if ((colon = wcschr( copy, ':' )))
    {
        const WCHAR *data = colon + 1;

        *colon = 0;
        if (!wcscmp( copy, L"s" ))
        {
            HSTRING string;

            if (SUCCEEDED(hr = WindowsCreateString( data, wcslen( data ), &string )))
            {
                hr = IPropertyValueStatics_CreateString( statics, string, value );
                WindowsDeleteString( string );
            }
        }
        else if (!wcscmp( copy, L"i4" )) hr = IPropertyValueStatics_CreateInt32( statics, wcstol( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"u4" )) hr = IPropertyValueStatics_CreateUInt32( statics, wcstoul( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"i2" )) hr = IPropertyValueStatics_CreateInt16( statics, wcstol( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"u2" )) hr = IPropertyValueStatics_CreateUInt16( statics, wcstoul( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"u1" )) hr = IPropertyValueStatics_CreateUInt8( statics, wcstoul( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"i8" )) hr = IPropertyValueStatics_CreateInt64( statics, _wcstoi64( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"u8" )) hr = IPropertyValueStatics_CreateUInt64( statics, _wcstoui64( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"f4" )) hr = IPropertyValueStatics_CreateSingle( statics, _wcstod_l( data, NULL, c_locale() ), value );
        else if (!wcscmp( copy, L"f8" )) hr = IPropertyValueStatics_CreateDouble( statics, _wcstod_l( data, NULL, c_locale() ), value );
        else if (!wcscmp( copy, L"b" )) hr = IPropertyValueStatics_CreateBoolean( statics, data[0] == '1', value );
        else if (!wcscmp( copy, L"c" )) hr = IPropertyValueStatics_CreateChar16( statics, wcstoul( data, NULL, 10 ), value );
        else if (!wcscmp( copy, L"dt" ))
        {
            DateTime time = { _wcstoi64( data, NULL, 10 ) };

            hr = IPropertyValueStatics_CreateDateTime( statics, time, value );
        }
        else if (!wcscmp( copy, L"ts" ))
        {
            TimeSpan time = { _wcstoi64( data, NULL, 10 ) };

            hr = IPropertyValueStatics_CreateTimeSpan( statics, time, value );
        }
        else if (!wcscmp( copy, L"g" ))
        {
            GUID guid;

            if (SUCCEEDED(hr = IIDFromString( data, &guid ))) hr = IPropertyValueStatics_CreateGuid( statics, guid, value );
        }
        else if (!wcscmp( copy, L"pt" ))
        {
            FLOAT v[2];

            if (read_floats( data, v, 2 )) hr = IPropertyValueStatics_CreatePoint( statics, (Point){ v[0], v[1] }, value );
        }
        else if (!wcscmp( copy, L"sz" ))
        {
            FLOAT v[2];

            if (read_floats( data, v, 2 )) hr = IPropertyValueStatics_CreateSize( statics, (Size){ v[0], v[1] }, value );
        }
        else if (!wcscmp( copy, L"rc" ))
        {
            FLOAT v[4];

            if (read_floats( data, v, 4 )) hr = IPropertyValueStatics_CreateRect( statics, (Rect){ v[0], v[1], v[2], v[3] }, value );
        }
        else if (!wcscmp( copy, L"as" )) hr = decode_strings( statics, data, value );
        else if (copy[0] == 'a') hr = decode_array( statics, wcstoul( copy + 1, NULL, 10 ), data, value );
        else if (!wcscmp( copy, L"o" ))
        {
            UINT32 count = wcstoul( data, &end, 10 );
            IPropertySet *set;

            if (*end == ':' && SUCCEEDED(hr = property_set_create( L"Windows.Storage.ApplicationDataCompositeValue", NULL, NULL, &set )))
            {
                if (SUCCEEDED(hr = decode_entries( end + 1, wcslen( end + 1 ), count, set )))
                    hr = IPropertySet_QueryInterface( set, &IID_IInspectable, (void **)value );
                IPropertySet_Release( set );
            }
        }
    }
    free( copy );
    return hr;
}

/* ---- containers ------------------------------------------------------------------------------------------ */

struct container
{
    IApplicationDataContainer IApplicationDataContainer_iface;
    struct list entry;                  /* all containers, so that a path has one object */
    LONG ref;
    ApplicationDataLocality locality;
    WCHAR name[256];
    WCHAR key[MAX_SETTINGS_PATH];       /* below HKEY_CURRENT_USER */
    IPropertySet *values;
};

static CRITICAL_SECTION containers_cs;
static CRITICAL_SECTION_DEBUG containers_cs_debug =
{
    0, 0, &containers_cs,
    { &containers_cs_debug.ProcessLocksList, &containers_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": containers_cs") }
};
static CRITICAL_SECTION containers_cs = { &containers_cs_debug, -1, 0, 0, 0, 0 };
static struct list containers = LIST_INIT( containers );

extern const IApplicationDataContainerVtbl container_vtbl;

static inline struct container *impl_from_IApplicationDataContainer( IApplicationDataContainer *iface )
{
    return CONTAINING_RECORD( iface, struct container, IApplicationDataContainer_iface );
}

/*
 * The values of a container are not kept in the process: each call reads or writes the one registry value (BXAML-63).
 *  - A change is one request to the server (set one value, delete one value), and the server handles one request at
 *    a time: two processes of a package that write at the same moment both keep their values, and nothing is read,
 *    changed and written back. For one name the later request wins.
 *  - A process that is killed has either sent the request or not: the value is the old or the new one, whole. Clear,
 *    ClearAsync and DeleteContainer are several requests; a kill leaves some values removed.
 *  - A read is the key as it is now: another process's change is seen by the next call.
 *  - A stored value this build cannot read (another build's type) is no entry: Lookup gives null, Size and First
 *    leave it out. It stays stored until Remove, Clear or an Insert under its name.
 *  - The key is opened by its path at each call (a handle kept open would name a deleted key after another process's
 *    DeleteContainer, and not the container created again under the name).
 * Windows 11 (tests/uwp/u1_1 ViewSettingsRead): names ignore case and keep their first spelling, as registry values
 * do; the empty name is refused with ERROR_BAD_PATHNAME by Insert, HasKey, Lookup and Remove.
 */

/* the string of a stored value, to be freed; ERROR_FILE_NOT_FOUND when there is none or it is no string */
static LSTATUS settings_read( HKEY hkey, const WCHAR *name, WCHAR **text )
{
    DWORD type, size = 256;
    WCHAR *data = NULL, *tmp;
    LSTATUS err;

    for (;;)
    {
        DWORD len = size;

        if (!(tmp = realloc( data, size + sizeof(WCHAR) ))) { free( data ); return ERROR_OUTOFMEMORY; }
        data = tmp;
        err = RegQueryValueExW( hkey, name, NULL, &type, (BYTE *)data, &len );
        if (err == ERROR_MORE_DATA) { size = max( len, size * 2 ); continue; }   /* it grew meanwhile, too */
        if (!err && type == REG_SZ)
        {
            data[len / sizeof(WCHAR)] = 0;
            *text = data;
            return ERROR_SUCCESS;
        }
        free( data );
        return err ? err : ERROR_FILE_NOT_FOUND;
    }
}

typedef void (*stored_callback)( void *arg, const WCHAR *name, DWORD type, const WCHAR *text );

/* every value of the key as it is while the walk passes. The server keeps no snapshot: a value another process
 * deletes meanwhile moves the later ones down (one is then missed), one it adds can show the last one again (left
 * out here), and a value can grow between two calls (the call is repeated with more room). */
static void settings_walk( HKEY hkey, stored_callback callback, void *arg )
{
    DWORD name_size = 256, data_size = 512, index;
    WCHAR *name = NULL, *data = NULL, *previous = NULL, *tmp;

    for (index = 0;; index++)
    {
        DWORD name_len, data_len, type;
        LSTATUS err;

        for (;;)
        {
            if (!(tmp = realloc( name, name_size * sizeof(WCHAR) ))) goto done;
            name = tmp;
            if (!(tmp = realloc( data, data_size + sizeof(WCHAR) ))) goto done;
            data = tmp;
            name_len = name_size;
            data_len = data_size;
            err = RegEnumValueW( hkey, index, name, &name_len, NULL, &type, (BYTE *)data, &data_len );
            if (err != ERROR_MORE_DATA) break;
            if (name_size < 16384) name_size *= 2;
            data_size = max( data_len, data_size * 2 );
        }
        if (err) break;     /* no more items, or the key was deleted meanwhile */
        if (previous && !wcsicmp( previous, name )) continue;
        data[data_len / sizeof(WCHAR)] = 0;
        callback( arg, name, type, type == REG_SZ ? data : NULL );
        free( previous );
        previous = wcsdup( name );
    }
done:
    free( previous );
    free( name );
    free( data );
}

static HRESULT settings_lookup( void *context, const WCHAR *key, IInspectable **value )
{
    struct container *container = context;
    WCHAR *text;
    HKEY hkey;

    *value = NULL;
    if (!key[0]) return HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME );
    if (RegOpenKeyExW( HKEY_CURRENT_USER, container->key, 0, KEY_QUERY_VALUE, &hkey )) return S_OK;
    if (!settings_read( hkey, key, &text ))
    {
        if (FAILED(decode_value( text, wcslen( text ), value )))
        {
            WARN( "the stored value of %s cannot be read: %s\n", debugstr_w( key ), debugstr_wn( text, 40 ) );
            *value = NULL;
        }
        free( text );
    }
    RegCloseKey( hkey );
    return S_OK;
}

/* when the value cannot be stored nothing is written */
static HRESULT settings_insert( void *context, const WCHAR *key, IInspectable *value, boolean *replaced )
{
    struct container *container = context;
    struct writer text = {0};
    LSTATUS err;
    HKEY hkey;

    if (!key[0]) return HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME );
    if (wcslen( key ) > MAX_NAME_LENGTH) return HRESULT_FROM_WIN32( ERROR_STATE_SETTING_NAME_SIZE_LIMIT_EXCEEDED );
    encode_value( &text, value );
    if (text.failed || !text.text)
    {
        free( text.text );
        return text.failed ? text.failed : E_FAIL;
    }
    if (RegCreateKeyExW( HKEY_CURRENT_USER, container->key, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &hkey, NULL ))
    {
        free( text.text );
        return E_FAIL;
    }
    /* whether it replaced one is asked first: with another writer of the name at this moment it can be wrong, the
     * stored value cannot */
    *replaced = !RegQueryValueExW( hkey, key, NULL, NULL, NULL, NULL );
    err = RegSetValueExW( hkey, key, 0, REG_SZ, (const BYTE *)text.text, (wcslen( text.text ) + 1) * sizeof(WCHAR) );
    RegCloseKey( hkey );
    free( text.text );
    return HRESULT_FROM_WIN32( err );
}

static HRESULT settings_remove( void *context, const WCHAR *key )
{
    struct container *container = context;
    LSTATUS err;
    HKEY hkey;

    if (!key[0]) return HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME );
    if (RegOpenKeyExW( HKEY_CURRENT_USER, container->key, 0, KEY_SET_VALUE, &hkey )) return E_BOUNDS;
    err = RegDeleteValueW( hkey, key );
    RegCloseKey( hkey );
    if (err == ERROR_FILE_NOT_FOUND) return E_BOUNDS;
    return HRESULT_FROM_WIN32( err );
}

struct stored_names
{
    WCHAR **names;
    UINT32 count, capacity;
};

static void settings_collect_name( void *arg, const WCHAR *name, DWORD type, const WCHAR *text )
{
    struct stored_names *names = arg;

    if (names->count == names->capacity)
    {
        UINT32 capacity = names->capacity ? names->capacity * 2 : 32;
        WCHAR **tmp = realloc( names->names, capacity * sizeof(*tmp) );

        if (!tmp) return;
        names->names = tmp;
        names->capacity = capacity;
    }
    if ((names->names[names->count] = wcsdup( name ))) names->count++;
}

/* the values that are there when Clear begins, by name: one that another process adds meanwhile stays */
static HRESULT settings_clear( void *context, UINT32 *removed )
{
    struct container *container = context;
    struct stored_names names = {0};
    UINT32 i;
    HKEY hkey;

    *removed = 0;
    if (RegOpenKeyExW( HKEY_CURRENT_USER, container->key, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &hkey )) return S_OK;
    settings_walk( hkey, settings_collect_name, &names );
    for (i = 0; i < names.count; i++)
    {
        if (!RegDeleteValueW( hkey, names.names[i] )) ++*removed;
        free( names.names[i] );
    }
    free( names.names );
    RegCloseKey( hkey );
    return S_OK;
}

struct stored_entries
{
    property_set_enum_callback callback;
    void *arg;
};

static void settings_decode_entry( void *arg, const WCHAR *name, DWORD type, const WCHAR *text )
{
    struct stored_entries *entries = arg;
    IInspectable *value;

    /* the key's unnamed value is not a setting (the empty name is refused) */
    if (!text || !name[0] || FAILED(decode_value( text, wcslen( text ), &value ))) return;
    entries->callback( entries->arg, name, value );
    IInspectable_Release( value );
}

static HRESULT settings_enumerate( void *context, property_set_enum_callback callback, void *arg )
{
    struct container *container = context;
    struct stored_entries entries = { callback, arg };
    HKEY hkey;

    if (RegOpenKeyExW( HKEY_CURRENT_USER, container->key, 0, KEY_QUERY_VALUE, &hkey )) return S_OK;
    settings_walk( hkey, settings_decode_entry, &entries );
    RegCloseKey( hkey );
    return S_OK;
}

static const struct property_set_backend settings_backend =
{
    settings_lookup,
    settings_insert,
    settings_remove,
    settings_clear,
    settings_enumerate,
};

/* the one container object of a settings path; a reference is returned */
static HRESULT container_get( ApplicationDataLocality locality, const WCHAR *name, const WCHAR *key, struct container **out )
{
    struct container *container;
    HRESULT hr;

    EnterCriticalSection( &containers_cs );
    LIST_FOR_EACH_ENTRY( container, &containers, struct container, entry )
    {
        if (wcsicmp( container->key, key )) continue;
        InterlockedIncrement( &container->ref );
        *out = container;
        LeaveCriticalSection( &containers_cs );
        return S_OK;
    }
    LeaveCriticalSection( &containers_cs );

    if (!(container = calloc( 1, sizeof(*container) ))) return E_OUTOFMEMORY;
    container->ref = 2;     /* the caller and the list */
    container->locality = locality;
    lstrcpynW( container->name, name, ARRAY_SIZE(container->name) );
    lstrcpynW( container->key, key, ARRAY_SIZE(container->key) );
    if (FAILED(hr = property_set_create( L"Windows.Storage.ApplicationDataContainerSettings", &settings_backend, container,
                                         &container->values )))
    {
        free( container );
        return hr;
    }
    container->IApplicationDataContainer_iface.lpVtbl = &container_vtbl;
    EnterCriticalSection( &containers_cs );
    list_add_tail( &containers, &container->entry );
    LeaveCriticalSection( &containers_cs );
    *out = container;
    return S_OK;
}

static HRESULT WINAPI container_QueryInterface( IApplicationDataContainer *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IApplicationDataContainer ))
    {
        *out = iface;
        IApplicationDataContainer_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI container_AddRef( IApplicationDataContainer *iface )
{
    return InterlockedIncrement( &impl_from_IApplicationDataContainer( iface )->ref );
}

/* the list keeps one reference for the life of the process */
static ULONG WINAPI container_Release( IApplicationDataContainer *iface )
{
    return InterlockedDecrement( &impl_from_IApplicationDataContainer( iface )->ref );
}

static HRESULT WINAPI container_GetIids( IApplicationDataContainer *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }

static HRESULT WINAPI container_GetRuntimeClassName( IApplicationDataContainer *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.Storage.ApplicationDataContainer", 40, name );
}

static HRESULT WINAPI container_GetTrustLevel( IApplicationDataContainer *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI container_get_Name( IApplicationDataContainer *iface, HSTRING *value )
{
    struct container *impl = impl_from_IApplicationDataContainer( iface );

    return WindowsCreateString( impl->name, wcslen( impl->name ), value );
}

static HRESULT WINAPI container_get_Locality( IApplicationDataContainer *iface, ApplicationDataLocality *value )
{
    *value = impl_from_IApplicationDataContainer( iface )->locality;
    return S_OK;
}

static HRESULT WINAPI container_get_Values( IApplicationDataContainer *iface, IPropertySet **value )
{
    struct container *impl = impl_from_IApplicationDataContainer( iface );

    /* a new object each time over the same settings, with MapChanged handlers of its own (Windows 11) */
    if (!value) return E_POINTER;
    return property_set_create_view( impl->values, value );
}

/* IMapView<HSTRING, ApplicationDataContainer *>: a snapshot of the sub-containers */
struct container_view
{
    IMapView_HSTRING_ApplicationDataContainer IMapView_iface;
    IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer_iface;
    LONG ref;
    UINT32 count;
    HSTRING *names;
    struct container **containers;
};

static inline struct container_view *impl_from_IMapView( IMapView_HSTRING_ApplicationDataContainer *iface )
{
    return CONTAINING_RECORD( iface, struct container_view, IMapView_iface );
}

static HRESULT WINAPI view_QueryInterface( IMapView_HSTRING_ApplicationDataContainer *iface, REFIID iid, void **out )
{
    struct container_view *impl = impl_from_IMapView( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IMapView_HSTRING_ApplicationDataContainer ))
        *out = &impl->IMapView_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer ))
        *out = &impl->IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI view_AddRef( IMapView_HSTRING_ApplicationDataContainer *iface )
{
    return InterlockedIncrement( &impl_from_IMapView( iface )->ref );
}

static ULONG WINAPI view_Release( IMapView_HSTRING_ApplicationDataContainer *iface )
{
    struct container_view *impl = impl_from_IMapView( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++)
        {
            WindowsDeleteString( impl->names[i] );
            IApplicationDataContainer_Release( &impl->containers[i]->IApplicationDataContainer_iface );
        }
        free( impl->names );
        free( impl->containers );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI view_GetIids( IMapView_HSTRING_ApplicationDataContainer *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI view_GetRuntimeClassName( IMapView_HSTRING_ApplicationDataContainer *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI view_GetTrustLevel( IMapView_HSTRING_ApplicationDataContainer *iface, TrustLevel *level ) { *level = BaseTrust; return S_OK; }

static HRESULT WINAPI view_Lookup( IMapView_HSTRING_ApplicationDataContainer *iface, HSTRING key,
                                   IApplicationDataContainer **value )
{
    struct container_view *impl = impl_from_IMapView( iface );
    UINT32 i;

    for (i = 0; i < impl->count; i++)
        if (!wcscmp( WindowsGetStringRawBuffer( impl->names[i], NULL ), WindowsGetStringRawBuffer( key, NULL ) ))
        {
            IApplicationDataContainer_AddRef( *value = &impl->containers[i]->IApplicationDataContainer_iface );
            return S_OK;
        }
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI view_get_Size( IMapView_HSTRING_ApplicationDataContainer *iface, UINT32 *size )
{
    *size = impl_from_IMapView( iface )->count;
    return S_OK;
}

static HRESULT WINAPI view_HasKey( IMapView_HSTRING_ApplicationDataContainer *iface, HSTRING key, boolean *found )
{
    IApplicationDataContainer *value;

    *found = SUCCEEDED(view_Lookup( iface, key, &value ));
    if (*found) IApplicationDataContainer_Release( value );
    return S_OK;
}

static HRESULT WINAPI view_Split( IMapView_HSTRING_ApplicationDataContainer *iface,
                                  IMapView_HSTRING_ApplicationDataContainer **first,
                                  IMapView_HSTRING_ApplicationDataContainer **second )
{
    *first = *second = NULL;
    return S_OK;
}

static const IMapView_HSTRING_ApplicationDataContainerVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    view_Lookup,
    view_get_Size,
    view_HasKey,
    view_Split,
};

DEFINE_IINSPECTABLE( view_iterable, IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer, struct container_view, IMapView_iface )

static HRESULT WINAPI view_iterable_First( IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer *iface,
                                           IIterator_IKeyValuePair_HSTRING_ApplicationDataContainer **iterator )
{
    FIXME( "iface %p, iterator %p stub!\n", iface, iterator );
    return E_NOTIMPL;
}

static const IIterable_IKeyValuePair_HSTRING_ApplicationDataContainerVtbl view_iterable_vtbl =
{
    view_iterable_QueryInterface,
    view_iterable_AddRef,
    view_iterable_Release,
    view_iterable_GetIids,
    view_iterable_GetRuntimeClassName,
    view_iterable_GetTrustLevel,
    view_iterable_First,
};

static HRESULT WINAPI container_get_Containers( IApplicationDataContainer *iface,
                                                IMapView_HSTRING_ApplicationDataContainer **value )
{
    struct container *impl = impl_from_IApplicationDataContainer( iface );
    struct container_view *view;
    HKEY hkey;
    DWORD index, count = 0;

    if (!(view = calloc( 1, sizeof(*view) ))) return E_OUTOFMEMORY;
    view->IMapView_iface.lpVtbl = &view_vtbl;
    view->IIterable_IKeyValuePair_HSTRING_ApplicationDataContainer_iface.lpVtbl = &view_iterable_vtbl;
    view->ref = 1;
    if (!RegOpenKeyExW( HKEY_CURRENT_USER, impl->key, 0, KEY_READ, &hkey ))
    {
        RegQueryInfoKeyW( hkey, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL, NULL, NULL, NULL );
        view->names = calloc( count ? count : 1, sizeof(*view->names) );
        view->containers = calloc( count ? count : 1, sizeof(*view->containers) );
        for (index = 0; index < count && view->names && view->containers; index++)
        {
            WCHAR name[256], key[MAX_SETTINGS_PATH];
            DWORD size = ARRAY_SIZE(name);
            struct container *child;

            if (RegEnumKeyExW( hkey, index, name, &size, NULL, NULL, NULL, NULL )) break;
            swprintf( key, ARRAY_SIZE(key), L"%s\\%s", impl->key, name );
            if (FAILED(container_get( impl->locality, name, key, &child ))) continue;
            WindowsCreateString( name, size, &view->names[view->count] );
            view->containers[view->count++] = child;
        }
        RegCloseKey( hkey );
    }
    *value = &view->IMapView_iface;
    return S_OK;
}

static BOOL valid_container_name( const WCHAR *name )
{
    size_t len = name ? wcslen( name ) : 0;

    return len && len <= 255 && !wcschr( name, '\\' );
}

static HRESULT WINAPI container_CreateContainer( IApplicationDataContainer *iface, HSTRING name,
                                                 ApplicationDataCreateDisposition disposition,
                                                 IApplicationDataContainer **container )
{
    struct container *impl = impl_from_IApplicationDataContainer( iface ), *child;
    const WCHAR *text = WindowsGetStringRawBuffer( name, NULL );
    WCHAR key[MAX_SETTINGS_PATH];
    HKEY hkey;
    HRESULT hr;

    TRACE( "iface %p, name %s, disposition %d, container %p.\n", iface, debugstr_hstring( name ), disposition, container );

    if (!valid_container_name( text )) return E_INVALIDARG;
    swprintf( key, ARRAY_SIZE(key), L"%s\\%s", impl->key, text );
    if (disposition == ApplicationDataCreateDisposition_Existing)
    {
        if (RegOpenKeyExW( HKEY_CURRENT_USER, key, 0, KEY_READ, &hkey )) return HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND );
        RegCloseKey( hkey );
    }
    else if (RegCreateKeyExW( HKEY_CURRENT_USER, key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hkey, NULL )) return E_FAIL;
    else RegCloseKey( hkey );
    if (FAILED(hr = container_get( impl->locality, text, key, &child ))) return hr;
    *container = &child->IApplicationDataContainer_iface;
    return S_OK;
}

static HRESULT WINAPI container_DeleteContainer( IApplicationDataContainer *iface, HSTRING name )
{
    struct container *impl = impl_from_IApplicationDataContainer( iface );
    const WCHAR *text = WindowsGetStringRawBuffer( name, NULL );
    WCHAR key[MAX_SETTINGS_PATH];

    TRACE( "iface %p, name %s.\n", iface, debugstr_hstring( name ) );

    if (!valid_container_name( text )) return E_INVALIDARG;
    swprintf( key, ARRAY_SIZE(key), L"%s\\%s", impl->key, text );
    /* the objects of the deleted tree stay valid and are empty: they read the key, which is gone */
    RegDeleteTreeW( HKEY_CURRENT_USER, key );
    return S_OK;
}

const IApplicationDataContainerVtbl container_vtbl =
{
    container_QueryInterface,
    container_AddRef,
    container_Release,
    container_GetIids,
    container_GetRuntimeClassName,
    container_GetTrustLevel,
    container_get_Name,
    container_get_Locality,
    container_get_Values,
    container_get_Containers,
    container_CreateContainer,
    container_DeleteContainer,
};

/* ---- the application data of the process's package --------------------------------------------------------- */

struct application_data
{
    IApplicationData IApplicationData_iface;
    IApplicationData2 IApplicationData2_iface;
    IApplicationData3 IApplicationData3_iface;
    struct weak_reference_source weak_source;
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    WCHAR base[MAX_PATH];                          /* %LOCALAPPDATA%\Packages\<family> */
    WCHAR settings_key[MAX_SETTINGS_PATH];         /* Software\WineExplorer\Packages\<family> */
    struct container *local, *roaming;
    ITypedEventHandler_ApplicationData_IInspectable *handlers[16];
    CRITICAL_SECTION cs;
};

static struct application_data *current_data;
static CRITICAL_SECTION current_cs;
static CRITICAL_SECTION_DEBUG current_cs_debug =
{
    0, 0, &current_cs,
    { &current_cs_debug.ProcessLocksList, &current_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": current_cs") }
};
static CRITICAL_SECTION current_cs = { &current_cs_debug, -1, 0, 0, 0, 0 };

static inline struct application_data *impl_from_IApplicationData( IApplicationData *iface )
{
    return CONTAINING_RECORD( iface, struct application_data, IApplicationData_iface );
}

static void ensure_directory( const WCHAR *path )
{
    WCHAR copy[MAX_PATH], *p;

    lstrcpynW( copy, path, ARRAY_SIZE(copy) );
    for (p = copy + 3; *p; p++)
    {
        if (*p != '\\') continue;
        *p = 0;
        CreateDirectoryW( copy, NULL );
        *p = '\\';
    }
    CreateDirectoryW( copy, NULL );
}

/* the StorageFolder of a directory, created when it is not there */
static HRESULT folder_at( const WCHAR *path, IStorageFolder **folder )
{
    IStorageFolderStatics *statics;
    IAsyncOperation_StorageFolder *operation;
    IAsyncInfo *info;
    HSTRING name, hpath;
    AsyncStatus status = Started;
    DWORD start = GetTickCount();
    HRESULT hr;

    if (FAILED(hr = WindowsCreateString( L"Windows.Storage.StorageFolder", 29, &name ))) return hr;
    hr = RoGetActivationFactory( name, &IID_IStorageFolderStatics, (void **)&statics );
    WindowsDeleteString( name );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = WindowsCreateString( path, wcslen( path ), &hpath )))
    {
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, hpath, &operation );
        WindowsDeleteString( hpath );
    }
    IStorageFolderStatics_Release( statics );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = IAsyncOperation_StorageFolder_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info )))
    {
        while (SUCCEEDED(IAsyncInfo_get_Status( info, &status )) && status == Started && GetTickCount() - start < 10000)
            Sleep( 1 );
        IAsyncInfo_Release( info );
        hr = status == Completed ? IAsyncOperation_StorageFolder_GetResults( operation, folder ) : E_FAIL;
    }
    IAsyncOperation_StorageFolder_Release( operation );
    return hr;
}

static HRESULT folder_for( struct application_data *impl, const WCHAR *leaf, IStorageFolder **folder )
{
    WCHAR path[MAX_PATH];

    swprintf( path, ARRAY_SIZE(path), L"%s\\%s", impl->base, leaf );
    ensure_directory( path );
    return folder_at( path, folder );
}

/* %LOCALAPPDATA%\Publishers\<publisher id>\<name>; the publisher id is the end of the family name */
static HRESULT publisher_cache_path( struct application_data *impl, HSTRING name, WCHAR *path, size_t size )
{
    const WCHAR *text = WindowsGetStringRawBuffer( name, NULL ), *publisher, *p;
    WCHAR local[MAX_PATH];

    if (!text || !text[0] || !wcscmp( text, L"." ) || !wcscmp( text, L".." )) return E_INVALIDARG;
    for (p = text; *p; p++) if (*p < ' ' || wcschr( L"\\/:*?\"<>|", *p )) return E_INVALIDARG;
    if (!(publisher = wcsrchr( impl->family, '_' ))) return E_UNEXPECTED;
    if (!GetEnvironmentVariableW( L"LOCALAPPDATA", local, ARRAY_SIZE(local) )) return E_FAIL;
    if (swprintf( path, size, L"%s\\Publishers\\%s\\%s", local, publisher + 1, text ) < 0) return E_INVALIDARG;
    return S_OK;
}

/* whether the manifest of the package declares the publisher cache folder (Extension Category
 * "windows.publisherCacheFolders", PublisherCacheFolders, Folder Name; names ignore case) */
static BOOL publisher_cache_declared( HSTRING name )
{
    WCHAR path[MAX_PATH + 32];
    UINT32 length = MAX_PATH;
    const WCHAR *wanted = WindowsGetStringRawBuffer( name, NULL ), *local, *value;
    BOOL in_extension = FALSE, in_folders = FALSE, found = FALSE;
    IXmlReader *reader;
    IStream *stream;
    XmlNodeType type;

    if (GetCurrentPackagePath( &length, path )) return FALSE;
    wcscat( path, L"\\AppxManifest.xml" );
    if (FAILED(SHCreateStreamOnFileW( path, STGM_READ | STGM_SHARE_DENY_NONE, &stream ))) return FALSE;
    if (FAILED(CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL )))
    {
        IStream_Release( stream );
        return FALSE;
    }
    IXmlReader_SetProperty( reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit );
    if (SUCCEEDED(IXmlReader_SetInput( reader, (IUnknown *)stream )))
    {
        while (!found && IXmlReader_Read( reader, &type ) == S_OK)
        {
            if (type != XmlNodeType_Element || FAILED(IXmlReader_GetLocalName( reader, &local, NULL ))) continue;
            if (!wcscmp( local, L"Extension" ))
            {
                in_folders = FALSE;
                in_extension = IXmlReader_MoveToAttributeByName( reader, L"Category", NULL ) == S_OK &&
                               SUCCEEDED(IXmlReader_GetValue( reader, &value, NULL )) &&
                               !wcscmp( value, L"windows.publisherCacheFolders" );
            }
            else if (!wcscmp( local, L"PublisherCacheFolders" )) in_folders = in_extension;
            else if (!wcscmp( local, L"Folder" ) && in_folders &&
                     IXmlReader_MoveToAttributeByName( reader, L"Name", NULL ) == S_OK &&
                     SUCCEEDED(IXmlReader_GetValue( reader, &value, NULL )) && !wcsicmp( value, wanted ))
                found = TRUE;
        }
    }
    IXmlReader_Release( reader );
    IStream_Release( stream );
    return found;
}

/* installing the package creates its declared folders (Windows); here the first use does */
static void publisher_cache_create( HSTRING name, const WCHAR *path )
{
    if (GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES || !publisher_cache_declared( name )) return;
    ensure_directory( path );
}

static HRESULT WINAPI application_data_QueryInterface( IApplicationData *iface, REFIID iid, void **out )
{
    struct application_data *impl = impl_from_IApplicationData( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IApplicationData ))
        *out = &impl->IApplicationData_iface;
    else if (IsEqualGUID( iid, &IID_IApplicationData2 ))
        *out = &impl->IApplicationData2_iface;
    else if (IsEqualGUID( iid, &IID_IApplicationData3 ))
        *out = &impl->IApplicationData3_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

/* the object lives as long as the process: Current is a singleton */
static ULONG WINAPI application_data_AddRef( IApplicationData *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IApplicationData( iface )->weak_source );
}

static ULONG WINAPI application_data_Release( IApplicationData *iface )
{
    return weak_reference_strong_release( &impl_from_IApplicationData( iface )->weak_source );
}

static HRESULT WINAPI application_data_GetIids( IApplicationData *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }

static HRESULT WINAPI application_data_GetRuntimeClassName( IApplicationData *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.Storage.ApplicationData", 30, name );
}

static HRESULT WINAPI application_data_GetTrustLevel( IApplicationData *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI application_data_get_Version( IApplicationData *iface, UINT32 *value )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    DWORD data = 0, size = sizeof(data);

    RegGetValueW( HKEY_CURRENT_USER, impl->settings_key, L"Version", RRF_RT_REG_DWORD, NULL, &data, &size );
    *value = data;
    return S_OK;
}

static HRESULT WINAPI application_data_SetVersionAsync( IApplicationData *iface, UINT32 version,
                                                        IApplicationDataSetVersionHandler *handler,
                                                        IAsyncAction **operation )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    HKEY hkey;

    FIXME( "iface %p, version %u, handler %p: the handler is not called.\n", iface, version, handler );

    if (!RegCreateKeyExW( HKEY_CURRENT_USER, impl->settings_key, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hkey, NULL ))
    {
        RegSetValueExW( hkey, L"Version", 0, REG_DWORD, (const BYTE *)&version, sizeof(version) );
        RegCloseKey( hkey );
    }
    return completed_action_create( S_OK, operation );
}

static void delete_tree( const WCHAR *directory, BOOL remove_directory )
{
    size_t dir_len = wcslen( directory ), path_len;
    WCHAR *pattern, *path;
    WIN32_FIND_DATAW data;
    HANDLE find;

    if (!(pattern = malloc( (dir_len + 3) * sizeof(WCHAR) ))) return;
    swprintf( pattern, dir_len + 3, L"%s\\*", directory );
    find = FindFirstFileW( pattern, &data );
    free( pattern );
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
            path_len = dir_len + wcslen( data.cFileName ) + 2;
            if (!(path = malloc( path_len * sizeof(WCHAR) ))) continue;
            swprintf( path, path_len, L"%s\\%s", directory, data.cFileName );
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                delete_tree( path, TRUE );
            else
            {
                if (data.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW( path, FILE_ATTRIBUTE_NORMAL );
                if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW( path );
                else DeleteFileW( path );
            }
            free( path );
        }
        while (FindNextFileW( find, &data ));
        FindClose( find );
    }
    if (remove_directory) RemoveDirectoryW( directory );
}

/* the container's objects, and those of its sub-containers, read the key at each call: they are empty from here on */
static void clear_container( struct container *container )
{
    RegDeleteTreeW( HKEY_CURRENT_USER, container->key );
}

static void clear_locality( struct application_data *impl, ApplicationDataLocality locality )
{
    WCHAR path[MAX_PATH];

    switch (locality)
    {
    case ApplicationDataLocality_Local:
        swprintf( path, ARRAY_SIZE(path), L"%s\\LocalState", impl->base );
        delete_tree( path, FALSE );
        clear_container( impl->local );
        break;
    case ApplicationDataLocality_Roaming:
        swprintf( path, ARRAY_SIZE(path), L"%s\\RoamingState", impl->base );
        delete_tree( path, FALSE );
        clear_container( impl->roaming );
        break;
    case ApplicationDataLocality_Temporary:
        swprintf( path, ARRAY_SIZE(path), L"%s\\TempState", impl->base );
        delete_tree( path, FALSE );
        break;
    case ApplicationDataLocality_LocalCache:
        swprintf( path, ARRAY_SIZE(path), L"%s\\LocalCache", impl->base );
        delete_tree( path, FALSE );
        break;
    default: break;
    }
}

static HRESULT WINAPI application_data_ClearAllAsync( IApplicationData *iface, IAsyncAction **operation )
{
    struct application_data *impl = impl_from_IApplicationData( iface );

    TRACE( "iface %p, operation %p.\n", iface, operation );

    clear_locality( impl, ApplicationDataLocality_Local );
    clear_locality( impl, ApplicationDataLocality_Roaming );
    clear_locality( impl, ApplicationDataLocality_Temporary );
    clear_locality( impl, ApplicationDataLocality_LocalCache );
    return completed_action_create( S_OK, operation );
}

static HRESULT WINAPI application_data_ClearAsync( IApplicationData *iface, ApplicationDataLocality locality,
                                                   IAsyncAction **operation )
{
    struct application_data *impl = impl_from_IApplicationData( iface );

    TRACE( "iface %p, locality %d, operation %p.\n", iface, locality, operation );

    if (locality < ApplicationDataLocality_Local || locality > ApplicationDataLocality_LocalCache) return E_INVALIDARG;
    clear_locality( impl, locality );
    return completed_action_create( S_OK, operation );
}

static HRESULT WINAPI application_data_get_LocalSettings( IApplicationData *iface, IApplicationDataContainer **value )
{
    struct application_data *impl = impl_from_IApplicationData( iface );

    IApplicationDataContainer_AddRef( *value = &impl->local->IApplicationDataContainer_iface );
    return S_OK;
}

static HRESULT WINAPI application_data_get_RoamingSettings( IApplicationData *iface, IApplicationDataContainer **value )
{
    struct application_data *impl = impl_from_IApplicationData( iface );

    IApplicationDataContainer_AddRef( *value = &impl->roaming->IApplicationDataContainer_iface );
    return S_OK;
}

static HRESULT WINAPI application_data_get_LocalFolder( IApplicationData *iface, IStorageFolder **value )
{
    return folder_for( impl_from_IApplicationData( iface ), L"LocalState", value );
}

static HRESULT WINAPI application_data_get_RoamingFolder( IApplicationData *iface, IStorageFolder **value )
{
    return folder_for( impl_from_IApplicationData( iface ), L"RoamingState", value );
}

static HRESULT WINAPI application_data_get_TemporaryFolder( IApplicationData *iface, IStorageFolder **value )
{
    return folder_for( impl_from_IApplicationData( iface ), L"TempState", value );
}

static HRESULT WINAPI application_data_add_DataChanged( IApplicationData *iface,
                                                        ITypedEventHandler_ApplicationData_IInspectable *handler,
                                                        EventRegistrationToken *token )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    UINT32 i;
    HRESULT hr = E_OUTOFMEMORY;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!handler || !token) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    for (i = 0; i < ARRAY_SIZE(impl->handlers); i++)
        if (!impl->handlers[i])
        {
            ITypedEventHandler_ApplicationData_IInspectable_AddRef( impl->handlers[i] = handler );
            token->value = i + 1;
            hr = S_OK;
            break;
        }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI application_data_remove_DataChanged( IApplicationData *iface, EventRegistrationToken token )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    ITypedEventHandler_ApplicationData_IInspectable *handler = NULL;

    EnterCriticalSection( &impl->cs );
    if (token.value >= 1 && token.value <= ARRAY_SIZE(impl->handlers))
    {
        handler = impl->handlers[token.value - 1];
        impl->handlers[token.value - 1] = NULL;
    }
    LeaveCriticalSection( &impl->cs );
    if (handler) ITypedEventHandler_ApplicationData_IInspectable_Release( handler );
    return S_OK;
}

static HRESULT WINAPI application_data_SignalDataChanged( IApplicationData *iface )
{
    struct application_data *impl = impl_from_IApplicationData( iface );
    ITypedEventHandler_ApplicationData_IInspectable *handlers[ARRAY_SIZE(impl->handlers)] = {0};
    UINT32 i;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < ARRAY_SIZE(handlers); i++)
        if ((handlers[i] = impl->handlers[i])) ITypedEventHandler_ApplicationData_IInspectable_AddRef( handlers[i] );
    LeaveCriticalSection( &impl->cs );
    for (i = 0; i < ARRAY_SIZE(handlers); i++)
    {
        if (!handlers[i]) continue;
        ITypedEventHandler_ApplicationData_IInspectable_Invoke( handlers[i], iface, NULL );
        ITypedEventHandler_ApplicationData_IInspectable_Release( handlers[i] );
    }
    return S_OK;
}

static HRESULT WINAPI application_data_get_RoamingStorageQuota( IApplicationData *iface, UINT64 *value )
{
    *value = 0;
    return S_OK;
}

static const IApplicationDataVtbl application_data_vtbl =
{
    application_data_QueryInterface,
    application_data_AddRef,
    application_data_Release,
    application_data_GetIids,
    application_data_GetRuntimeClassName,
    application_data_GetTrustLevel,
    application_data_get_Version,
    application_data_SetVersionAsync,
    application_data_ClearAllAsync,
    application_data_ClearAsync,
    application_data_get_LocalSettings,
    application_data_get_RoamingSettings,
    application_data_get_LocalFolder,
    application_data_get_RoamingFolder,
    application_data_get_TemporaryFolder,
    application_data_add_DataChanged,
    application_data_remove_DataChanged,
    application_data_SignalDataChanged,
    application_data_get_RoamingStorageQuota,
};

DEFINE_IINSPECTABLE( application_data2, IApplicationData2, struct application_data, IApplicationData_iface )

static HRESULT WINAPI application_data2_get_LocalCacheFolder( IApplicationData2 *iface, IStorageFolder **value )
{
    struct application_data *impl = CONTAINING_RECORD( iface, struct application_data, IApplicationData2_iface );

    return folder_for( impl, L"LocalCache", value );
}

static const IApplicationData2Vtbl application_data2_vtbl =
{
    application_data2_QueryInterface,
    application_data2_AddRef,
    application_data2_Release,
    application_data2_GetIids,
    application_data2_GetRuntimeClassName,
    application_data2_GetTrustLevel,
    application_data2_get_LocalCacheFolder,
};

DEFINE_IINSPECTABLE( application_data3, IApplicationData3, struct application_data, IApplicationData_iface )

/* The folder of a name, whether or not the manifest declares it: installing the package creates the declared ones
 * (here their first use), and the folder of another name does not exist (Windows 11, tests/uwp/u1_1 mode storage). */
static HRESULT WINAPI application_data3_GetPublisherCacheFolder( IApplicationData3 *iface, HSTRING name, IStorageFolder **value )
{
    struct application_data *impl = CONTAINING_RECORD( iface, struct application_data, IApplicationData3_iface );
    WCHAR path[MAX_PATH];
    BOOL created = FALSE;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = publisher_cache_path( impl, name, path, ARRAY_SIZE(path) ))) return hr;
    publisher_cache_create( name, path );
    /* a StorageFolder is made only for a folder that exists: one that does not is created for that moment */
    if (GetFileAttributesW( path ) == INVALID_FILE_ATTRIBUTES)
    {
        WCHAR parent[MAX_PATH], *slash;

        wcscpy( parent, path );
        if ((slash = wcsrchr( parent, '\\' ))) *slash = 0;
        ensure_directory( parent );
        created = CreateDirectoryW( path, NULL );
    }
    hr = folder_at( path, value );
    if (created) RemoveDirectoryW( path );
    return hr;
}

/* removes what the folder holds and keeps the folder; a folder that does not exist is ERROR_PATH_NOT_FOUND */
static HRESULT WINAPI application_data3_ClearPublisherCacheFolderAsync( IApplicationData3 *iface, HSTRING name,
                                                                        IAsyncAction **operation )
{
    struct application_data *impl = CONTAINING_RECORD( iface, struct application_data, IApplicationData3_iface );
    WCHAR path[MAX_PATH];
    DWORD attributes;
    HRESULT hr;

    TRACE( "iface %p, name %s, operation %p.\n", iface, debugstr_hstring( name ), operation );

    if (!operation) return E_POINTER;
    if (FAILED(hr = publisher_cache_path( impl, name, path, ARRAY_SIZE(path) ))) return hr;
    publisher_cache_create( name, path );
    attributes = GetFileAttributesW( path );
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return completed_action_create( HRESULT_FROM_WIN32( ERROR_PATH_NOT_FOUND ), operation );
    delete_tree( path, FALSE );
    return completed_action_create( S_OK, operation );
}

static HRESULT WINAPI application_data3_get_SharedLocalFolder( IApplicationData3 *iface, IStorageFolder **value )
{
    FIXME( "iface %p, value %p: no shared local folder.\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static const IApplicationData3Vtbl application_data3_vtbl =
{
    application_data3_QueryInterface,
    application_data3_AddRef,
    application_data3_Release,
    application_data3_GetIids,
    application_data3_GetRuntimeClassName,
    application_data3_GetTrustLevel,
    application_data3_GetPublisherCacheFolder,
    application_data3_ClearPublisherCacheFolderAsync,
    application_data3_get_SharedLocalFolder,
};

/* the application data of the package of this process */
static HRESULT application_data_get_current( struct application_data **out )
{
    struct application_data *impl;
    WCHAR local_app_data[MAX_PATH], key[MAX_SETTINGS_PATH];
    UINT32 length = 0;
    LONG err;
    HRESULT hr;

    EnterCriticalSection( &current_cs );
    if ((impl = current_data))
    {
        LeaveCriticalSection( &current_cs );
        *out = impl;
        return S_OK;
    }
    if (!(impl = calloc( 1, sizeof(*impl) ))) { LeaveCriticalSection( &current_cs ); return E_OUTOFMEMORY; }
    length = ARRAY_SIZE(impl->family);
    if ((err = GetCurrentPackageFamilyName( &length, impl->family )))
    {
        free( impl );
        LeaveCriticalSection( &current_cs );
        return HRESULT_FROM_WIN32( err );
    }
    if (!GetEnvironmentVariableW( L"LOCALAPPDATA", local_app_data, ARRAY_SIZE(local_app_data) ))
    {
        free( impl );
        LeaveCriticalSection( &current_cs );
        return E_FAIL;
    }
    swprintf( impl->base, ARRAY_SIZE(impl->base), L"%s\\Packages\\%s", local_app_data, impl->family );
    swprintf( impl->settings_key, ARRAY_SIZE(impl->settings_key), L"Software\\WineExplorer\\Packages\\%s", impl->family );
    impl->IApplicationData_iface.lpVtbl = &application_data_vtbl;
    impl->IApplicationData2_iface.lpVtbl = &application_data2_vtbl;
    impl->IApplicationData3_iface.lpVtbl = &application_data3_vtbl;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": application_data.cs");
    swprintf( key, ARRAY_SIZE(key), L"%s\\Local", impl->settings_key );
    if (FAILED(hr = container_get( ApplicationDataLocality_Local, L"", key, &impl->local ))) goto failed;
    swprintf( key, ARRAY_SIZE(key), L"%s\\Roaming", impl->settings_key );
    if (FAILED(hr = container_get( ApplicationDataLocality_Roaming, L"", key, &impl->roaming ))) goto failed;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)&impl->IApplicationData_iface ))) goto failed;
    current_data = impl;
    LeaveCriticalSection( &current_cs );
    *out = impl;
    return S_OK;

failed:
    if (impl->roaming) IApplicationDataContainer_Release( &impl->roaming->IApplicationDataContainer_iface );
    if (impl->local) IApplicationDataContainer_Release( &impl->local->IApplicationDataContainer_iface );
    DeleteCriticalSection( &impl->cs );
    free( impl );
    LeaveCriticalSection( &current_cs );
    return hr;
}

/* ---- the factories ----------------------------------------------------------------------------------- */

struct application_data_statics
{
    IActivationFactory IActivationFactory_iface;
    IApplicationDataStatics IApplicationDataStatics_iface;
    LONG ref;
};

static inline struct application_data_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct application_data_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct application_data_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IApplicationDataStatics ))
    {
        *out = &impl->IApplicationDataStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct application_data_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct application_data_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( application_data_statics, IApplicationDataStatics, struct application_data_statics, IActivationFactory_iface )

static HRESULT WINAPI application_data_statics_get_Current( IApplicationDataStatics *iface, IApplicationData **value )
{
    struct application_data *impl;
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_INVALIDARG;
    *value = NULL;
    if (FAILED(hr = application_data_get_current( &impl ))) return hr;
    IApplicationData_AddRef( *value = &impl->IApplicationData_iface );
    return S_OK;
}

static const struct IApplicationDataStaticsVtbl application_data_statics_vtbl =
{
    application_data_statics_QueryInterface,
    application_data_statics_AddRef,
    application_data_statics_Release,
    /* IInspectable methods */
    application_data_statics_GetIids,
    application_data_statics_GetRuntimeClassName,
    application_data_statics_GetTrustLevel,
    /* IApplicationDataStatics methods */
    application_data_statics_get_Current,
};

static struct application_data_statics application_data_statics =
{
    {&factory_vtbl},
    {&application_data_statics_vtbl},
    1,
};

IActivationFactory *application_data_factory = &application_data_statics.IActivationFactory_iface;

/* Windows.Storage.ApplicationDataCompositeValue: a property set of its own that settings can hold */
static HRESULT WINAPI composite_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    IPropertySet *set;
    HRESULT hr;

    if (FAILED(hr = property_set_create( L"Windows.Storage.ApplicationDataCompositeValue", NULL, NULL, &set ))) return hr;
    hr = IPropertySet_QueryInterface( set, &IID_IInspectable, (void **)instance );
    IPropertySet_Release( set );
    return hr;
}

static const struct IActivationFactoryVtbl composite_factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    composite_factory_ActivateInstance,
};

static struct application_data_statics composite_statics =
{
    {&composite_factory_vtbl},
    {&application_data_statics_vtbl},
    1,
};

IActivationFactory *composite_value_factory = &composite_statics.IActivationFactory_iface;
