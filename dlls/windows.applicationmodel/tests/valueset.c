/*
 * The app-service message encoding (wine/appservice_valueset.h): round trips and hostile input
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

#define COBJMACROS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"

#include "wine/appservice_valueset.h"
#include "wine/test.h"

static IPropertyValueStatics *statics;

static IInspectable *new_set(void)
{
    IInspectable *set = NULL;
    HSTRING name;

    WindowsCreateString( L"Windows.Foundation.Collections.ValueSet", 39, &name );
    RoActivateInstance( name, &set );
    WindowsDeleteString( name );
    return set;
}

static void put( IInspectable *set, const WCHAR *key, IInspectable *value )
{
    IMap_HSTRING_IInspectable *map;
    boolean replaced;
    HSTRING hkey;
    HRESULT hr;

    IInspectable_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    WindowsCreateString( key, wcslen( key ), &hkey );
    hr = IMap_HSTRING_IInspectable_Insert( map, hkey, value, &replaced );
    ok( hr == S_OK, "Insert %s: %#lx\n", wine_dbgstr_w( key ), hr );
    WindowsDeleteString( hkey );
    IMap_HSTRING_IInspectable_Release( map );
    if (value) IInspectable_Release( value );
}

static IInspectable *get( IInspectable *set, const WCHAR *key )
{
    IMap_HSTRING_IInspectable *map;
    IInspectable *value = NULL;
    HSTRING hkey;

    IInspectable_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map );
    WindowsCreateString( key, wcslen( key ), &hkey );
    IMap_HSTRING_IInspectable_Lookup( map, hkey, &value );
    WindowsDeleteString( hkey );
    IMap_HSTRING_IInspectable_Release( map );
    return value;
}

static IInspectable *string_value( const WCHAR *text )
{
    IInspectable *value = NULL;
    HSTRING str;

    WindowsCreateString( text, wcslen( text ), &str );
    IPropertyValueStatics_CreateString( statics, str, &value );
    WindowsDeleteString( str );
    return value;
}

/* every documented type, arrays, a null value and a nested set */
static IInspectable *sample(void)
{
    static const GUID guid = {0x01234567, 0x89ab, 0xcdef, {1, 2, 3, 4, 5, 6, 7, 8}};
    IInspectable *set = new_set(), *inner = new_set(), *value;
    INT32 ints[3] = {-1, 0, 0x7fffffff};
    boolean bools[2] = {TRUE, FALSE};
    DateTime dt = {133000000000000000};
    TimeSpan ts = {12345};
    Point pt = {1.5f, -2.5f};
    Size sz = {3.0f, 4.0f};
    Rect rc = {1, 2, 3, 4};
    HSTRING strs[2];

    IPropertyValueStatics_CreateUInt8( statics, 200, &value ); put( set, L"u8", value );
    IPropertyValueStatics_CreateInt16( statics, -300, &value ); put( set, L"i16", value );
    IPropertyValueStatics_CreateUInt16( statics, 60000, &value ); put( set, L"u16", value );
    IPropertyValueStatics_CreateInt32( statics, -70000, &value ); put( set, L"i32", value );
    IPropertyValueStatics_CreateUInt32( statics, 4000000000u, &value ); put( set, L"u32", value );
    IPropertyValueStatics_CreateInt64( statics, -5000000000ll, &value ); put( set, L"i64", value );
    IPropertyValueStatics_CreateUInt64( statics, 18000000000000000000ull, &value ); put( set, L"u64", value );
    IPropertyValueStatics_CreateSingle( statics, 0.25f, &value ); put( set, L"f32", value );
    IPropertyValueStatics_CreateDouble( statics, -1e300, &value ); put( set, L"f64", value );
    IPropertyValueStatics_CreateChar16( statics, 0x263a, &value ); put( set, L"c16", value );
    IPropertyValueStatics_CreateBoolean( statics, TRUE, &value ); put( set, L"bool", value );
    put( set, L"str", string_value( L"Hello, \x4e16\x754c" ) );
    put( set, L"empty-str", string_value( L"" ) );
    IPropertyValueStatics_CreateDateTime( statics, dt, &value ); put( set, L"dt", value );
    IPropertyValueStatics_CreateTimeSpan( statics, ts, &value ); put( set, L"ts", value );
    IPropertyValueStatics_CreateGuid( statics, guid, &value ); put( set, L"guid", value );
    IPropertyValueStatics_CreatePoint( statics, pt, &value ); put( set, L"pt", value );
    IPropertyValueStatics_CreateSize( statics, sz, &value ); put( set, L"sz", value );
    IPropertyValueStatics_CreateRect( statics, rc, &value ); put( set, L"rc", value );
    IPropertyValueStatics_CreateInt32Array( statics, 3, ints, &value ); put( set, L"ints", value );
    IPropertyValueStatics_CreateInt32Array( statics, 0, ints, &value ); put( set, L"no-ints", value );
    IPropertyValueStatics_CreateBooleanArray( statics, 2, bools, &value ); put( set, L"bools", value );
    IPropertyValueStatics_CreateRectArray( statics, 1, &rc, &value ); put( set, L"rects", value );
    WindowsCreateString( L"one", 3, &strs[0] );
    strs[1] = NULL;
    IPropertyValueStatics_CreateStringArray( statics, 2, strs, &value ); put( set, L"strs", value );
    WindowsDeleteString( strs[0] );
    put( set, L"null", NULL );
    put( inner, L"deep", string_value( L"x" ) );
    put( set, L"inner", inner );
    return set;
}

static void test_round_trip(void)
{
    IInspectable *set = sample(), *back = NULL, *value;
    BYTE *data = NULL, *data2 = NULL;
    SIZE_T size = 0, size2 = 0;
    IPropertyValue *pv;
    HSTRING str;
    INT32 i32 = 0;
    HRESULT hr;

    hr = appservice_vs_encode( set, &data, &size );
    ok( hr == S_OK, "encode: %#lx\n", hr );
    hr = appservice_vs_decode( data, size, &back );
    ok( hr == S_OK, "decode: %#lx\n", hr );
    ok( back != NULL, "no set\n" );
    if (!back) goto done;
    /* the map keeps its keys in order, so the encoding is the same */
    hr = appservice_vs_encode( back, &data2, &size2 );
    ok( hr == S_OK && size2 == size && !memcmp( data, data2, size ), "a second encoding differs (%#lx, %Iu, %Iu)\n",
        hr, size, size2 );

    value = get( back, L"i32" );
    ok( value && SUCCEEDED(IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&pv )), "i32\n" );
    if (value)
    {
        IPropertyValue_GetInt32( pv, &i32 );
        ok( i32 == -70000, "i32 %d\n", i32 );
        IPropertyValue_Release( pv );
        IInspectable_Release( value );
    }
    value = get( back, L"str" );
    if (value && SUCCEEDED(IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&pv )))
    {
        IPropertyValue_GetString( pv, &str );
        ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"Hello, \x4e16\x754c" ), "str %s\n",
            wine_dbgstr_w( WindowsGetStringRawBuffer( str, NULL ) ) );
        WindowsDeleteString( str );
        IPropertyValue_Release( pv );
    }
    else ok( 0, "str\n" );
    if (value) IInspectable_Release( value );
    ok( !get( back, L"null" ), "null is not null\n" );
    value = get( back, L"inner" );
    ok( value != NULL, "no inner set\n" );
    if (value) IInspectable_Release( value );
    IInspectable_Release( back );
done:
    free( data );
    free( data2 );
    IInspectable_Release( set );

    /* no message */
    hr = appservice_vs_encode( NULL, &data, &size );
    ok( hr == S_OK && !data && !size, "NULL message: %#lx %Iu\n", hr, size );
    back = (IInspectable *)0xdeadbeef;
    hr = appservice_vs_decode( NULL, 0, &back );
    ok( hr == S_OK && !back, "empty payload: %#lx %p\n", hr, back );
}

static void test_unsupported(void)
{
    IInspectable *set = new_set(), *inner;
    BYTE *data;
    SIZE_T size;
    HRESULT hr;
    int i;

    /* an object that is neither a value nor a set (the statics themselves stand in for a Uri) */
    IPropertyValueStatics_AddRef( statics );
    put( set, L"object", (IInspectable *)statics );
    hr = appservice_vs_encode( set, &data, &size );
    ok( hr == HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE ), "an object: %#lx\n", hr );
    IInspectable_Release( set );

    /* nesting over the cap */
    set = new_set();
    for (i = 0; i < APPSERVICE_VS_MAX_DEPTH + 2; i++)
    {
        inner = new_set();
        put( inner, L"n", set );
        set = inner;
    }
    hr = appservice_vs_encode( set, &data, &size );
    ok( hr == HRESULT_FROM_WIN32( ERROR_UNSUPPORTED_TYPE ), "too deep: %#lx\n", hr );
    IInspectable_Release( set );
}

static HRESULT decode_bytes( const BYTE *data, SIZE_T size )
{
    IInspectable *value = NULL;
    HRESULT hr = appservice_vs_decode( data, size, &value );

    if (value) IInspectable_Release( value );
    return hr;
}

static void test_hostile(void)
{
    static const BYTE not_set[] = {4, 0, 1, 0, 0, 0};
    static const BYTE huge_count[] = {0xff, 0xff, 0xff, 0xff, 0xff, 0x7f};
    static const BYTE short_key[] = {0xff, 0xff, 1, 0, 0, 0, 9, 0, 0, 0, 'a', 0};
    static const BYTE bad_tag[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0, 0x99, 0x09};
    static const BYTE bad_bool[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0, 11, 0, 2};
    static const BYTE good_bool[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0, 11, 0, 1};
    static const BYTE trailing[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0, 11, 0, 1, 0};
    static const BYTE huge_array[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0, 0x04, 0x04, 0xff, 0xff, 0xff, 0x3f};
    static const BYTE huge_string[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0, 12, 0, 0xff, 0xff, 0xff, 0x7f, 'x', 0};
    static const BYTE inspectable[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0, 13, 0};
    static const BYTE twice[] = {0xff, 0xff, 2, 0, 0, 0, 1, 0, 0, 0, 'a', 0, 0, 0, 1, 0, 0, 0, 'a', 0, 0, 0};
    IInspectable *set = sample();
    BYTE *data, *copy, deep[6 + (APPSERVICE_VS_MAX_DEPTH + 1) * 12];
    SIZE_T size, i, cut, bad = 0, good = 0;
    unsigned int seed = 12345, n, k;
    HRESULT hr;

    ok( decode_bytes( not_set, sizeof(not_set) ) == E_INVALIDARG, "a message that is not a set\n" );
    ok( decode_bytes( huge_count, sizeof(huge_count) ) == E_INVALIDARG, "a count over the bytes\n" );
    ok( decode_bytes( short_key, sizeof(short_key) ) == E_INVALIDARG, "a key over the bytes\n" );
    ok( decode_bytes( bad_tag, sizeof(bad_tag) ) == E_INVALIDARG, "an unknown tag\n" );
    ok( decode_bytes( bad_bool, sizeof(bad_bool) ) == E_INVALIDARG, "a Boolean of 2\n" );
    ok( decode_bytes( good_bool, sizeof(good_bool) ) == S_OK, "a Boolean of 1\n" );
    ok( decode_bytes( trailing, sizeof(trailing) ) == E_INVALIDARG, "trailing bytes\n" );
    ok( decode_bytes( huge_array, sizeof(huge_array) ) == E_INVALIDARG, "an array over the bytes\n" );
    ok( decode_bytes( huge_string, sizeof(huge_string) ) == E_INVALIDARG, "a string over the bytes\n" );
    ok( decode_bytes( inspectable, sizeof(inspectable) ) == E_INVALIDARG, "an Inspectable tag\n" );
    ok( decode_bytes( twice, sizeof(twice) ) == E_INVALIDARG, "a key twice\n" );

    /* sets nested one over the cap: each level is a set of one entry with an empty key */
    for (k = 0, i = 0; k <= APPSERVICE_VS_MAX_DEPTH; k++)
    {
        static const BYTE level[] = {0xff, 0xff, 1, 0, 0, 0, 0, 0, 0, 0};
        memcpy( deep + i, level, sizeof(level) );
        i += sizeof(level);
    }
    deep[i++] = 0;   /* the innermost value: null */
    deep[i++] = 0;
    ok( decode_bytes( deep, i ) == E_INVALIDARG, "nesting over the cap\n" );

    /* garbage: random changes to a good encoding, and every cut of it, never crash and fail cleanly */
    hr = appservice_vs_encode( set, &data, &size );
    ok( hr == S_OK, "encode: %#lx\n", hr );
    copy = malloc( size );
    for (cut = 0; cut < size; cut++)
    {
        hr = decode_bytes( data, cut );
        if (cut && hr != E_INVALIDARG) ok( 0, "a cut at %Iu: %#lx\n", cut, hr );
    }
    for (n = 0; n < 20000; n++)
    {
        memcpy( copy, data, size );
        for (k = 1 + n % 4; k; k--)
        {
            seed = seed * 1103515245 + 12345;
            copy[(seed >> 8) % size] = seed >> 24;
        }
        hr = decode_bytes( copy, size );
        if (hr == S_OK) good++;
        else if (hr == E_INVALIDARG) bad++;
        else ok( 0, "mutation %u: %#lx\n", n, hr );
    }
    ok( good + bad == 20000, "%Iu decoded, %Iu refused\n", good, bad );
    trace( "garbage: %Iu decoded, %Iu refused\n", good, bad );
    free( copy );
    free( data );
    IInspectable_Release( set );
}

/* a set of count entries with distinct 8-character keys in descending order and null values */
static BYTE *descending_keys( UINT32 count, SIZE_T *size )
{
    BYTE *data, *p;
    UINT32 i, len = 8;
    char key[16];
    int c;

    *size = 6 + (SIZE_T)count * (4 + 16 + 2);
    p = data = malloc( *size );
    *p++ = 0xff; *p++ = 0xff;
    memcpy( p, &count, 4 ); p += 4;
    for (i = 0; i < count; i++)
    {
        sprintf( key, "%08x", count - 1 - i );
        memcpy( p, &len, 4 ); p += 4;
        for (c = 0; c < 8; c++) { *p++ = key[c]; *p++ = 0; }
        *p++ = 0; *p++ = 0;
    }
    return data;
}

/* the review's E1 and E2: the item cap before an allocation, and no quadratic insert */
static void test_hostile_big(void)
{
    const UINT32 n = APPSERVICE_VS_MAX_ITEMS + 1, half = APPSERVICE_VS_MAX_ITEMS / 2;
    IMap_HSTRING_IInspectable *map;
    IInspectable *value = NULL;
    SIZE_T size;
    UINT32 count = 0;
    DWORD start, elapsed;
    BYTE *data;
    HRESULT hr;

    /* a StringArray of empty strings, one over the item cap: refused before its table is allocated */
    size = 6 + 4 + 2 + 4 + (SIZE_T)n * 4;
    data = calloc( 1, size );
    data[0] = data[1] = 0xff;
    data[2] = 1;
    data[10] = PropertyType_StringArray & 0xff;
    data[11] = PropertyType_StringArray >> 8;
    memcpy( data + 12, &n, 4 );
    ok( decode_bytes( data, size ) == E_INVALIDARG, "a string array over the item cap\n" );
    free( data );

    /* keys in descending order, at the item cap (each entry and its key count): decoded at once */
    data = descending_keys( half, &size );
    start = GetTickCount();
    hr = appservice_vs_decode( data, size, &value );
    elapsed = GetTickCount() - start;
    ok( hr == S_OK, "descending keys: %#lx\n", hr );
    ok( elapsed < 10000, "descending keys at the cap took %lu ms\n", elapsed );
    if (value && SUCCEEDED(IInspectable_QueryInterface( value, &IID_IMap_HSTRING_IInspectable, (void **)&map )))
    {
        IMap_HSTRING_IInspectable_get_Size( map, &count );
        IMap_HSTRING_IInspectable_Release( map );
    }
    ok( count == half, "%u entries\n", count );
    trace( "%u descending keys: %lu ms\n", half, elapsed );
    if (value) IInspectable_Release( value );
    free( data );

    /* one entry more is over the cap */
    data = descending_keys( half + 1, &size );
    ok( decode_bytes( data, size ) == E_INVALIDARG, "descending keys over the cap\n" );
    free( data );
}

START_TEST(valueset)
{
    HSTRING name;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize: %#lx\n", hr );
    WindowsCreateString( L"Windows.Foundation.PropertyValue", 32, &name );
    hr = RoGetActivationFactory( name, &IID_IPropertyValueStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK, "PropertyValue statics: %#lx\n", hr );
    if (!statics) return;
    test_round_trip();
    test_unsupported();
    test_hostile();
    test_hostile_big();
    IPropertyValueStatics_Release( statics );
    RoUninitialize();
}
