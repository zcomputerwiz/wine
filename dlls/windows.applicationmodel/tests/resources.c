/*
 * Texts of a resources.pri with many languages and a resource map with 32-bit tables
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

#define COBJMACROS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "roapi.h"
#include "shcore.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"
#define WIDL_using_Windows_ApplicationModel_Resources_Core
#include "windows.applicationmodel.resources.core.h"

#include "wine/test.h"

/* model.c has the initguid.h of this program, without these two */
static const GUID iid_manager_statics = { 0x1cc0fdfc, 0x69ee, 0x4e43, { 0x99, 0x01, 0x47, 0xf1, 0x26, 0x87, 0xba, 0xf7 } };
static const GUID iid_context_statics2 = { 0x41f752ef, 0x12af, 0x41b9, { 0xab, 0x36, 0xb1, 0xeb, 0x4b, 0x51, 0x24, 0x60 } };
static const GUID iid_mapview_named_resource = { 0x4825d6c4, 0x835a, 0x5da1, { 0x9b, 0xdd, 0x12, 0xe9, 0x7e, 0x16, 0xfb, 0x7a } };
static const GUID iid_iterable_named_resource = { 0xbf16482e, 0x80ed, 0x51f0, { 0xb9, 0xc9, 0x3a, 0x80, 0x4e, 0x2d, 0x64, 0x03 } };

static const GUID iid_candidate2 = { 0x69e5b468, 0xf6fc, 0x4013, { 0xaa, 0xa2, 0xd5, 0x3f, 0x17, 0x57, 0xd3, 0xb5 } };

/* A program without a package reads the resources.pri beside it, once. The test makes such a file, copies itself beside it and
 * runs the copy. Value I of language L is the text "L:I", embedded data with these characters, or the file "L_I.txt". */

static const WCHAR *const languages[] =
{
    L"zh-TW", L"en-US", L"de-DE", L"fr-FR", L"es-ES", L"it-IT", L"ja-JP", L"ko-KR", L"pl-PL", L"ru-RU", L"sv-SE", L"tr-TR"
};
#define LANGUAGES ARRAY_SIZE(languages)
#define ITEMS16 4   /* texts in the 16-bit part of the map's tables */
#define ITEMS32 4   /* and in the 32-bit part behind it */
#define ITEMS (ITEMS16 + ITEMS32)

enum variant
{
    VARIANT_GOOD,
    VARIANT_FILES,
    VARIANT_EMBEDDED,
    VARIANT_COUNTS,     /* the 32-bit part claims more entries than it has */
    VARIANT_QUALIFIERS, /* the index table names qualifiers that the file does not have */
    VARIANT_COUNT
};

/* the numbers of the types are those of the file format */
static UINT32 value_type( enum variant variant )
{
    return variant == VARIANT_FILES ? 1 : variant == VARIANT_EMBEDDED ? 2 : 0;
}

static UINT32 write_value( WCHAR text[32], enum variant variant, UINT32 language, UINT32 item )
{
    return swprintf( text, 32, variant == VARIANT_FILES ? L"%s_%u.txt" : L"%s:%u", languages[language], item );
}

struct buffer
{
    BYTE data[16384];
    UINT32 size;
};

static void put_bytes( struct buffer *b, const void *data, UINT32 size )
{
    ok( b->size + size <= sizeof(b->data), "the file does not fit.\n" );
    if (b->size + size > sizeof(b->data)) return;
    memcpy( b->data + b->size, data, size );
    b->size += size;
}

static void put8( struct buffer *b, BYTE value ) { put_bytes( b, &value, 1 ); }
static void put16( struct buffer *b, UINT16 value ) { put_bytes( b, &value, 2 ); }
static void put32( struct buffer *b, UINT32 value ) { put_bytes( b, &value, 4 ); }
static void put_text( struct buffer *b, const WCHAR *text ) { put_bytes( b, text, (wcslen( text ) + 1) * sizeof(WCHAR) ); }
static void align8( struct buffer *b ) { while (b->size % 8) put8( b, 0 ); }

/* the names: Resources/T0 to Resources/T6 and Resources/Sub/T7 */
#define SCOPES 3

static void item_name( WCHAR *name, UINT32 size, UINT32 i )
{
    swprintf( name, size, i == ITEMS - 1 ? L"Resources/Sub/T%u" : L"Resources/T%u", i );
}

static void write_schema( struct buffer *b )
{
    static const char names[] = "\0Resources\0Sub\0T0\0T1\0T2\0T3\0T4\0T5\0T6\0T7";
    static const struct { UINT16 parent, path_length; char first; BYTE length; UINT16 name; } scopes[SCOPES] =
        { { 0, 0, 0, 0, 0 }, { 0, 9, 'R', 9, 1 }, { 1, 13, 'S', 3, 11 } };
    static const UINT16 children[SCOPES][2] = { { 1, 1 }, { ITEMS, SCOPES - 1 }, { 1, SCOPES + ITEMS - 1 } };   /* how many, the first */
    UINT32 i, header;

    put16( b, 1 );
    put16( b, 16 );             /* the lengths of the unique name and the name, with their zeros */
    put16( b, 5 );
    put16( b, 0 );
    put16( b, 1 );              /* version 1.0 */
    put16( b, 0 );
    put32( b, 0 );
    put32( b, 0 );              /* checksum */
    put32( b, SCOPES );
    put32( b, ITEMS );
    put_text( b, L"ms-appx://Test/" );
    put_text( b, L"Test" );
    put16( b, 0 );
    header = b->size;
    put16( b, 16 );             /* the longest path */
    put16( b, 0 );
    put32( b, SCOPES + ITEMS );
    put32( b, SCOPES );
    put32( b, ITEMS );
    put32( b, sizeof(names) );  /* characters */
    put32( b, 0 );              /* the size of all this, filled in below */
    /* the root, Resources, its children (Sub, T0 to T6), Sub's child (T7) */
    for (i = 0; i < SCOPES + ITEMS; i++)
    {
        BOOL scope = i < SCOPES, last = i == SCOPES + ITEMS - 1;

        put16( b, scope ? scopes[i].parent : last ? 2 : 1 );
        put16( b, scope ? scopes[i].path_length : last ? 16 : 12 );
        put16( b, scope ? scopes[i].first : 'T' );
        put8( b, scope ? scopes[i].length : 2 );
        put8( b, scope ? 0x10 : 0 );                            /* a scope, or an item; in the UTF-16 block */
        put16( b, scope ? scopes[i].name : 15 + 3 * (i - SCOPES) );
        put16( b, scope ? i : i - SCOPES );                     /* index */
    }
    for (i = 0; i < SCOPES; i++)
    {
        put16( b, i );
        put16( b, children[i][0] );
        put16( b, children[i][1] );
        put16( b, 0 );
    }
    for (i = 0; i < ITEMS; i++) put16( b, SCOPES + i );
    for (i = 0; i < sizeof(names); i++) put16( b, names[i] );
    align8( b );
    *(UINT32 *)(b->data + header + 20) = b->size - header;
}

/* The decisions as MakePri writes them: none, one without a qualifier, and one with a set for each language. Sets and qualifiers
 * have the same numbers, so that both use the same entries of the index table: it has fewer entries than two texts have
 * candidates. */
static void write_decisions( struct buffer *b, enum variant variant )
{
    UINT32 i, offset = 1;

    for (i = 0; i < LANGUAGES; i++) offset += wcslen( languages[i] ) + 1;
    put16( b, LANGUAGES + 1 );  /* distinct qualifiers */
    put16( b, LANGUAGES + 1 );  /* qualifiers */
    put16( b, LANGUAGES + 1 );  /* sets */
    put16( b, 3 );              /* decisions */
    put16( b, LANGUAGES + 1 );  /* the index table */
    put16( b, offset );
    put16( b, 0 );
    put16( b, 0 );
    put16( b, 0 );
    put16( b, 1 );
    put16( b, 1 );
    put16( b, LANGUAGES );
    for (i = 0; i <= LANGUAGES; i++) { put16( b, i ); put16( b, i ? 1 : 0 ); }
    for (i = 0; i <= LANGUAGES; i++) { put16( b, i ); put16( b, i ? 700 : 0 ); put16( b, i == 2 ? 1000 : 0 ); put16( b, 0 ); }
    put16( b, 0 );              /* no qualifier */
    put16( b, 0 );
    put16( b, 0 );
    put16( b, 1 );
    put32( b, 0 );
    for (i = 0, offset = 1; i < LANGUAGES; i++)
    {
        put16( b, 2 );
        put16( b, 0 );          /* language */
        put16( b, 0 );
        put16( b, 10 );
        put32( b, offset );
        offset += wcslen( languages[i] ) + 1;
    }
    for (i = 0; i <= LANGUAGES; i++) put16( b, variant == VARIANT_QUALIFIERS ? 0xff00 + i : i );
    put16( b, 0 );
    for (i = 0; i < LANGUAGES; i++) put_text( b, languages[i] );
    align8( b );
}

static void write_map( struct buffer *b, enum variant variant )
{
    UINT32 i, l, offset = 0;
    WCHAR text[32];

    put16( b, 0 );
    put16( b, 0 );
    put16( b, 0 );              /* the section of the names */
    put16( b, 0 );
    put16( b, 1 );              /* the section of the decisions */
    put16( b, 1 );              /* types of values */
    put16( b, 1 );              /* the 16-bit tables */
    put16( b, 1 );
    put32( b, ITEMS16 );
    put32( b, ITEMS * LANGUAGES );
    for (i = 0; i < ITEMS; i++)
        for (l = 0; l < LANGUAGES; l++) offset += (write_value( text, variant, l, i ) + 1) * sizeof(WCHAR);
    put32( b, offset );
    put32( b, 12 + 8 * (1 + 1 + ITEMS32) );
    put32( b, 4 );
    put32( b, value_type( variant ) );
    put16( b, 0 );              /* the first item, its group */
    put16( b, 0 );
    put16( b, ITEMS16 );        /* the size of the group, its first item information */
    put16( b, 0 );
    for (i = 0; i < ITEMS16; i++) { put16( b, 2 ); put16( b, i * LANGUAGES ); }
    put32( b, 1 );              /* the 32-bit tables */
    put32( b, 1 );
    put32( b, variant == VARIANT_COUNTS ? 0x20000000 + ITEMS32 : ITEMS32 );
    put32( b, ITEMS16 );
    put32( b, 1 );
    put32( b, ITEMS32 );
    put32( b, ITEMS16 );
    for (i = 0; i < ITEMS32; i++) { put32( b, 2 ); put32( b, (ITEMS16 + i) * LANGUAGES ); }
    for (i = offset = 0; i < ITEMS; i++)
    {
        for (l = 0; l < LANGUAGES; l++)
        {
            UINT32 size = (write_value( text, variant, l, i ) + 1) * sizeof(WCHAR);
            put8( b, 0 );       /* in the data below */
            put8( b, 0 );
            put16( b, size );
            put32( b, offset );
            offset += size;
        }
    }
    for (i = 0; i < ITEMS; i++)
    {
        for (l = 0; l < LANGUAGES; l++)
        {
            write_value( text, variant, l, i );
            put_text( b, text );
        }
    }
    align8( b );
}

/* which sections there are, and that the map is the main one */
static void write_descriptor( struct buffer *b )
{
    put16( b, 2 );              /* flags as MakePri writes them */
    put16( b, 0xffff );         /* no list of included files */
    put16( b, 0 );
    put16( b, 1 );              /* names, decisions, maps */
    put16( b, 1 );
    put16( b, 1 );
    put16( b, 2 );              /* the main map */
    put16( b, 0 );              /* referenced files, data items */
    put16( b, 0 );
    put16( b, 0 );
    put16( b, 0 );
    put16( b, 1 );
    put16( b, 2 );
    align8( b );
}

static void write_file( const WCHAR *path, enum variant variant )
{
    static const char *const ids[] = { "[mrm_hschema]  ", "[mrm_decn_info]", "[mrm_res_map2_]", "[mrm_pridescex]" };
    static struct buffer sections[ARRAY_SIZE(ids)], file;
    UINT32 i, offset;
    HANDLE handle;
    DWORD written;

    memset( sections, 0, sizeof(sections) );
    memset( &file, 0, sizeof(file) );
    write_schema( &sections[0] );
    write_decisions( &sections[1], variant );
    write_map( &sections[2], variant );
    write_descriptor( &sections[3] );

    for (i = offset = 0; i < ARRAY_SIZE(ids); i++) offset += sections[i].size + 40;
    put_bytes( &file, "mrm_pri2", 8 );
    put16( &file, 0 );
    put16( &file, 1 );
    put32( &file, 32 + ARRAY_SIZE(ids) * 32 + offset + 16 );
    put32( &file, 32 );         /* the table of contents */
    put32( &file, 32 + ARRAY_SIZE(ids) * 32 );
    put16( &file, ARRAY_SIZE(ids) );
    put16( &file, 0xffff );
    put32( &file, 0 );
    for (i = offset = 0; i < ARRAY_SIZE(ids); i++)
    {
        put_bytes( &file, ids[i], 16 );
        put32( &file, 0 );
        put32( &file, 0 );
        put32( &file, offset );
        put32( &file, sections[i].size + 40 );
        offset += sections[i].size + 40;
    }
    for (i = 0; i < ARRAY_SIZE(ids); i++)
    {
        put_bytes( &file, ids[i], 16 );
        put32( &file, 0 );
        put32( &file, 0 );
        put32( &file, sections[i].size + 40 );
        put32( &file, 0 );
        put_bytes( &file, sections[i].data, sections[i].size );
        put32( &file, 0xdef5fade );
        put32( &file, sections[i].size + 40 );
    }
    put32( &file, 0xdefffade );
    put32( &file, file.size + 12 );
    put_bytes( &file, "mrm_pri2", 8 );

    handle = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "CreateFile failed, error %lu.\n", GetLastError() );
    ok( WriteFile( handle, file.data, file.size, &written, NULL ) && written == file.size, "WriteFile failed, error %lu.\n", GetLastError() );
    CloseHandle( handle );
}

static HRESULT get_statics( const WCHAR *name, REFIID iid, void **out )
{
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, iid, out );
    WindowsDeleteString( str );
    return hr;
}

/* the value as a stream; Windows gives the same stream over embedded data and over a file */
static void check_stream( IResourceCandidate *candidate, enum variant variant, const void *want, UINT32 size )
{
    IAsyncOperation_IRandomAccessStream *operation = NULL;
    IRandomAccessStream *stream = NULL;
    AsyncStatus status = Started;
    IResourceCandidate2 *candidate2;
    BYTE buffer[128];
    IStream *reader;
    IAsyncInfo *info;
    HRESULT hr, error;
    UINT64 value;
    ULONG got;
    int i;

    hr = IResourceCandidate_QueryInterface( candidate, &iid_candidate2, (void **)&candidate2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IResourceCandidate2_GetValueAsStreamAsync( candidate2, &operation );
    IResourceCandidate2_Release( candidate2 );
    if (variant == VARIANT_GOOD)
    {
        ok( hr == 0x80073b0d /* ERROR_MRM_RESOURCE_TYPE_MISMATCH */ && !operation, "got hr %#lx, operation %p.\n", hr, operation );
        return;
    }
    ok( hr == S_OK && operation, "got hr %#lx, operation %p.\n", hr, operation );
    if (!operation) return;
    hr = IAsyncOperation_IRandomAccessStream_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < 500; i++)
    {
        IAsyncInfo_get_Status( info, &status );
        if (status != Started) break;
        Sleep( 10 );
    }
    hr = IAsyncInfo_get_ErrorCode( info, &error );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncInfo_Release( info );
    ok( status == Completed, "got status %d, error %#lx.\n", status, error );
    hr = IAsyncOperation_IRandomAccessStream_GetResults( operation, &stream );
    ok( hr == S_OK && stream, "got hr %#lx, stream %p.\n", hr, stream );
    IAsyncOperation_IRandomAccessStream_Release( operation );
    if (!stream) return;
    hr = IRandomAccessStream_get_Size( stream, &value );
    ok( hr == S_OK && value == size, "got hr %#lx, size %I64u, expected %u.\n", hr, value, size );
    hr = CreateStreamOverRandomAccessStream( (IUnknown *)stream, &IID_IStream, (void **)&reader );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IStream_Read( reader, buffer, sizeof(buffer), &got );
    ok( SUCCEEDED( hr ) && got == size && !memcmp( buffer, want, size ), "got hr %#lx, %lu bytes.\n", hr, got );
    IStream_Release( reader );
    IRandomAccessStream_Release( stream );
}

/* in the copy beside the file */
static void test_texts( enum variant variant )
{
    IObservableMap_HSTRING_HSTRING *observable;
    IResourceManagerStatics *manager_statics;
    IResourceContextStatics2 *context_statics;
    IMap_HSTRING_HSTRING *qualifiers;
    IResourceManager *manager;
    IResourceContext *context;
    IResourceMap *map = NULL;
    HSTRING key;
    HRESULT hr;
    UINT32 i, l;

    RoInitialize( RO_INIT_MULTITHREADED );
    hr = get_statics( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceManager, &iid_manager_statics, (void **)&manager_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IResourceManagerStatics_get_Current( manager_statics, &manager );
    IResourceManagerStatics_Release( manager_statics );
    if (SUCCEEDED( hr ))
    {
        hr = IResourceManager_get_MainResourceMap( manager, &map );
        IResourceManager_Release( manager );
    }
    if (variant >= VARIANT_COUNTS)
    {
        ok( FAILED( hr ), "a damaged file was read.\n" );
        if (SUCCEEDED( hr ) && map) IResourceMap_Release( map );
        RoUninitialize();
        return;
    }
    ok( hr == S_OK && map, "got hr %#lx, map %p.\n", hr, map );
    if (FAILED( hr ) || !map) return;

    hr = get_statics( RuntimeClass_Windows_ApplicationModel_Resources_Core_ResourceContext, &iid_context_statics2, (void **)&context_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IResourceContextStatics2_GetForViewIndependentUse( context_statics, &context );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IResourceContext_get_QualifierValues( context, &observable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IObservableMap_HSTRING_HSTRING_QueryInterface( observable, &IID_IMap_HSTRING_HSTRING, (void **)&qualifiers );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( L"Language", 8, &key );

    for (i = 0; i < ITEMS; i++)
    {
        WCHAR name[32], want[32];
        HSTRING str;

        item_name( name, ARRAY_SIZE(name), i );
        for (l = 0; l < LANGUAGES; l++)
        {
            IResourceCandidate *candidate = NULL;
            boolean replaced;

            winetest_push_context( "%s in %s", wine_dbgstr_w( name ), wine_dbgstr_w( languages[l] ) );
            WindowsCreateString( languages[l], wcslen( languages[l] ), &str );
            hr = IMap_HSTRING_HSTRING_Insert( qualifiers, key, str, &replaced );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            WindowsDeleteString( str );

            WindowsCreateString( name, wcslen( name ), &str );
            hr = IResourceMap_GetValueForContext( map, str, context, &candidate );
            WindowsDeleteString( str );
            ok( hr == S_OK && candidate, "got hr %#lx, candidate %p.\n", hr, candidate );
            if (SUCCEEDED( hr ) && candidate && variant == VARIANT_FILES)
            {
                static const char contents[] = "the file";
                HANDLE file;
                DWORD done;

                write_value( want, variant, l, i );
                file = CreateFileW( want, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
                ok( file != INVALID_HANDLE_VALUE, "CreateFile failed, error %lu.\n", GetLastError() );
                WriteFile( file, contents, sizeof(contents), &done, NULL );
                CloseHandle( file );
                check_stream( candidate, variant, contents, sizeof(contents) );
                ok( DeleteFileW( want ), "DeleteFile failed, error %lu.\n", GetLastError() );
                IResourceCandidate_Release( candidate );
            }
            else if (SUCCEEDED( hr ) && candidate && variant == VARIANT_EMBEDDED)
            {
                UINT32 length = write_value( want, variant, l, i );

                check_stream( candidate, variant, want, (length + 1) * sizeof(WCHAR) );
                IResourceCandidate_Release( candidate );
            }
            else if (SUCCEEDED( hr ) && candidate)
            {
                if (!i && !l) check_stream( candidate, variant, NULL, 0 );
                hr = IResourceCandidate_get_ValueAsString( candidate, &str );
                ok( hr == S_OK, "got hr %#lx.\n", hr );
                swprintf( want, ARRAY_SIZE(want), L"%s:%u", languages[l], i );
                ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), want ), "got %s.\n", debugstr_hstring( str ) );
                WindowsDeleteString( str );
                IResourceCandidate_Release( candidate );
            }
            winetest_pop_context();
        }
    }

    {
        IVectorView_HSTRING *langs = NULL;
        IIterable_HSTRING *iterable = NULL;
        IIterator_HSTRING *iterator = NULL;
        HSTRING items[2] = {0};
        UINT32 count = 0, got = 0xdeadbeef;

        hr = IResourceContext_get_Languages( context, &langs );
        ok( hr == S_OK && langs, "get_Languages got hr %#lx.\n", hr );
        if (SUCCEEDED( hr ) && langs)
        {
            hr = IVectorView_HSTRING_get_Size( langs, &count );
            ok( hr == S_OK && count >= 1, "get_Size got hr %#lx, count %u.\n", hr, count );
            hr = IVectorView_HSTRING_GetMany( langs, count, 1, items, &got );
            ok( hr == S_OK && got == 0, "view GetMany at end got hr %#lx, count %u.\n", hr, got );
            hr = IVectorView_HSTRING_QueryInterface( langs, &IID_IIterable_HSTRING, (void **)&iterable );
            ok( hr == S_OK && iterable, "got hr %#lx.\n", hr );
            if (SUCCEEDED( hr ) && iterable)
            {
                hr = IIterable_HSTRING_First( iterable, &iterator );
                ok( hr == S_OK && iterator, "got hr %#lx.\n", hr );
                if (SUCCEEDED( hr ) && iterator)
                {
                    UINT32 step, total = 0;

                    for (step = 0; step <= count + 1; step++)
                    {
                        got = 0xdeadbeef;
                        hr = IIterator_HSTRING_GetMany( iterator, 1, items, &got );
                        ok( hr == S_OK, "iter GetMany step %u got hr %#lx.\n", step, hr );
                        if (FAILED( hr ) || !got) break;
                        total += got;
                        WindowsDeleteString( items[0] );
                    }
                    ok( total == count, "iter GetMany walked %u items, expected %u.\n", total, count );
                    IIterator_HSTRING_Release( iterator );
                }
                IIterable_HSTRING_Release( iterable );
            }
            IVectorView_HSTRING_Release( langs );
        }
    }
    {
        IMapView_HSTRING_NamedResource *view = NULL, *first = NULL, *second = NULL;
        IIterable_IKeyValuePair_HSTRING_NamedResource *iterable = NULL;
        IIterator_IKeyValuePair_HSTRING_NamedResource *iterator = NULL;
        IKeyValuePair_HSTRING_NamedResource *pairs[3] = {0};
        UINT32 count = 0, got = 0, k;

        hr = IResourceMap_QueryInterface( map, &iid_mapview_named_resource, (void **)&view );
        ok( hr == S_OK && view, "QI IMapView<HSTRING,NamedResource> got hr %#lx.\n", hr );
        if (SUCCEEDED( hr ) && view)
        {
            hr = IMapView_HSTRING_NamedResource_get_Size( view, &count );
            ok( hr == S_OK && count == ITEMS, "map get_Size got hr %#lx, count %u.\n", hr, count );
            hr = IMapView_HSTRING_NamedResource_QueryInterface( view, &iid_iterable_named_resource, (void **)&iterable );
            ok( hr == S_OK && iterable, "QI IIterable got hr %#lx.\n", hr );
            if (SUCCEEDED( hr ) && iterable)
            {
                hr = IIterable_IKeyValuePair_HSTRING_NamedResource_First( iterable, &iterator );
                ok( hr == S_OK && iterator, "First got hr %#lx.\n", hr );
                if (SUCCEEDED( hr ) && iterator)
                {
                    hr = IIterator_IKeyValuePair_HSTRING_NamedResource_GetMany( iterator, 3, pairs, &got );
                    ok( hr == S_OK && got == 3, "map iter GetMany #1 got hr %#lx, count %u.\n", hr, got );
                    if (SUCCEEDED( hr ))
                        for (k = 0; k < min( got, 3 ); k++) IKeyValuePair_HSTRING_NamedResource_Release( pairs[k] );
                    got = 0xdeadbeef;
                    hr = IIterator_IKeyValuePair_HSTRING_NamedResource_GetMany( iterator, 3, pairs, &got );
                    ok( hr == S_OK && got == 3, "map iter GetMany #2 got hr %#lx, count %u.\n", hr, got );
                    if (SUCCEEDED( hr ))
                        for (k = 0; k < min( got, 3 ); k++) IKeyValuePair_HSTRING_NamedResource_Release( pairs[k] );
                    got = 0xdeadbeef;
                    hr = IIterator_IKeyValuePair_HSTRING_NamedResource_GetMany( iterator, 3, pairs, &got );
                    ok( hr == S_OK && got == 2, "map iter GetMany #3 got hr %#lx, count %u.\n", hr, got );
                    if (SUCCEEDED( hr ))
                        for (k = 0; k < min( got, 3 ); k++) IKeyValuePair_HSTRING_NamedResource_Release( pairs[k] );
                    got = 0xdeadbeef;
                    hr = IIterator_IKeyValuePair_HSTRING_NamedResource_GetMany( iterator, 3, pairs, &got );
                    ok( hr == S_OK && got == 0, "map iter GetMany #4 got hr %#lx, count %u.\n", hr, got );
                    if (SUCCEEDED( hr ))
                        for (k = 0; k < min( got, 3 ); k++) IKeyValuePair_HSTRING_NamedResource_Release( pairs[k] );
                    IIterator_IKeyValuePair_HSTRING_NamedResource_Release( iterator );
                }
                IIterable_IKeyValuePair_HSTRING_NamedResource_Release( iterable );
            }
            hr = IMapView_HSTRING_NamedResource_Split( view, &first, &second );
            ok( hr == S_OK && !first == !second, "Split got hr %#lx, views %p, %p.\n", hr, first, second );
            if (first) IMapView_HSTRING_NamedResource_Release( first );
            if (second) IMapView_HSTRING_NamedResource_Release( second );
            IMapView_HSTRING_NamedResource_Release( view );
        }
    }

    WindowsDeleteString( key );
    IMap_HSTRING_HSTRING_Release( qualifiers );
    IObservableMap_HSTRING_HSTRING_Release( observable );
    IResourceContext_Release( context );
    IResourceContextStatics2_Release( context_statics );
    IResourceMap_Release( map );
    RoUninitialize();
}

static WCHAR package_root[MAX_PATH];

static LONG WINAPI fake_GetPackagePathByFullName( const WCHAR *name, UINT32 *length, WCHAR *path )
{
    lstrcpynW( path, package_root, *length );
    *length = wcslen( path ) + 1;
    return ERROR_SUCCESS;
}

/* The names of applications in a manifest, as WineExplorer's shell asks for them. A package needs an installation: the
 * module's import is changed in this process, and the folder of this program is the package. */
static void test_manifest_names(void)
{
    static const char manifest[] =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<Package xmlns=\"http://schemas.microsoft.com/appx/manifest/foundation/windows10\""
        " xmlns:uap=\"http://schemas.microsoft.com/appx/manifest/uap/windows10\"><Applications>"
        "<Application Id=\"A\"><uap:VisualElements DisplayName=\"ms-resource:T1\" Description=\"a\"/></Application>"
        "<Application Id=\"B\"><uap:VisualElements DisplayName=\"ms-resource:Resources/T2\" Description=\"b\"/></Application>"
        "<Application Id=\"C\"><uap:VisualElements DisplayName=\"ms-resource:Resources/Sub/T7\" Description=\"c\"/></Application>"
        "<Application Id=\"D\"><uap:VisualElements DisplayName=\"ms-resource:Sub/T7\" Description=\"d\"/></Application>"
        "<Application Id=\"E\"><uap:VisualElements DisplayName=\"ms-resource:///Resources/T3\" Description=\"e\"/></Application>"
        "<Application Id=\"F\"><uap:VisualElements DisplayName=\"ms-resource:///Sub/T7\" Description=\"f\"/></Application>"
        "<Application Id=\"G\"><uap:VisualElements DisplayName=\"ms-resource:Sub/None\" Description=\"g\"/></Application>"
        "<Application Id=\"H\"><uap:VisualElements DisplayName=\"Plain/Name\" Description=\"h\"/></Application>"
        "</Applications></Package>";
    static const struct { const WCHAR *id, *end; } tests[] =
    {
        { L"A", L":1" }, { L"B", L":2" }, { L"C", L":7" },
        { L"D", L":7" },        /* not at the root, but under Resources: the Clock's */
        { L"E", L":3" },
        { L"F", NULL },         /* a path from the root stays one */
        { L"G", NULL },
        { L"H", L"Plain/Name" },
    };
    HRESULT (WINAPI *pWexApplicationName)( const WCHAR *full_name, const WCHAR *app_id, WCHAR *name, UINT32 length );
    char *module = (char *)LoadLibraryW( L"windows.applicationmodel.dll" );
    void *function = GetProcAddress( GetModuleHandleW( L"kernelbase.dll" ), "GetPackagePathByFullName" );
    const IMAGE_IMPORT_DESCRIPTOR *import;
    const IMAGE_NT_HEADERS *nt;
    WCHAR path[MAX_PATH], name[64];
    BOOL found = FALSE;
    DWORD written;
    HANDLE file;
    HRESULT hr;
    UINT32 i;

    if (!(pWexApplicationName = (void *)GetProcAddress( (HMODULE)module, "WexApplicationName" )))
    {
        win_skip( "WexApplicationName is Wine's own.\n" );
        return;
    }
    nt = (void *)(module + ((IMAGE_DOS_HEADER *)module)->e_lfanew);
    import = (void *)(module + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; import->Name; import++)
    {
        void **thunk;

        for (thunk = (void **)(module + import->FirstThunk); *thunk; thunk++)
        {
            DWORD protect;

            if (*thunk != function) continue;
            VirtualProtect( thunk, sizeof(*thunk), PAGE_READWRITE, &protect );
            *thunk = fake_GetPackagePathByFullName;
            VirtualProtect( thunk, sizeof(*thunk), protect, &protect );
            found = TRUE;
        }
    }
    ok( found, "the import was not found.\n" );
    if (!found) return;

    GetModuleFileNameW( NULL, package_root, ARRAY_SIZE(package_root) );
    *wcsrchr( package_root, '\\' ) = 0;
    swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", package_root );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "CreateFile failed, error %lu.\n", GetLastError() );
    WriteFile( file, manifest, sizeof(manifest) - 1, &written, NULL );
    CloseHandle( file );

    RoInitialize( RO_INIT_MULTITHREADED );
    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "application %s", wine_dbgstr_w( tests[i].id ) );
        wcscpy( name, L"untouched" );
        hr = pWexApplicationName( L"Wine.Test_1.0.0.0_neutral__8wekyb3d8bbwe", tests[i].id, name, ARRAY_SIZE(name) );
        if (tests[i].end)
        {
            size_t length = wcslen( name ), end = wcslen( tests[i].end );
            ok( hr == S_OK && length >= end && !wcscmp( name + length - end, tests[i].end ), "got hr %#lx, %s.\n", hr, wine_dbgstr_w( name ) );
        }
        else ok( hr == HRESULT_FROM_WIN32( ERROR_NOT_FOUND ) && !name[0], "got hr %#lx, %s.\n", hr, wine_dbgstr_w( name ) );
        winetest_pop_context();
    }
    RoUninitialize();
    DeleteFileW( path );
}

START_TEST(resources)
{
    WCHAR temp[MAX_PATH], folder[MAX_PATH], self[MAX_PATH], copy[MAX_PATH], pri[MAX_PATH], command[2 * MAX_PATH];
    PROCESS_INFORMATION process;
    STARTUPINFOW startup;
    char **argv;
    int argc, i;
    BOOL ret;

    argc = winetest_get_mainargs( &argv );
    if (argc > 2)
    {
        test_texts( atoi( argv[2] ) );
        if (atoi( argv[2] ) == VARIANT_GOOD) test_manifest_names();
        return;
    }

    GetTempPathW( ARRAY_SIZE(temp), temp );
    GetTempFileNameW( temp, L"pri", 0, folder );
    DeleteFileW( folder );
    ret = CreateDirectoryW( folder, NULL );
    ok( ret, "CreateDirectory failed, error %lu.\n", GetLastError() );
    GetModuleFileNameW( NULL, self, ARRAY_SIZE(self) );
    swprintf( copy, ARRAY_SIZE(copy), L"%s\\pritest.exe", folder );
    swprintf( pri, ARRAY_SIZE(pri), L"%s\\resources.pri", folder );
    ret = CopyFileW( self, copy, FALSE );
    ok( ret, "CopyFile failed, error %lu.\n", GetLastError() );

    for (i = 0; ret && i < VARIANT_COUNT; i++)
    {
        /* Windows 11 (26300) crashes on the damaged file with unknown qualifiers, and its 32-bit version reads the other one */
        if (i >= VARIANT_COUNTS && strcmp( winetest_platform, "wine" )) continue;
        winetest_push_context( "variant %d", i );
        write_file( pri, i );
        swprintf( command, ARRAY_SIZE(command), L"\"%s\" resources %d", copy, i );
        memset( &startup, 0, sizeof(startup) );
        startup.cb = sizeof(startup);
        ret = CreateProcessW( copy, command, NULL, NULL, FALSE, 0, NULL, folder, &startup, &process );
        ok( ret, "CreateProcess failed, error %lu.\n", GetLastError() );
        if (ret) wait_child_process( &process );
        winetest_pop_context();
    }

    DeleteFileW( pri );
    DeleteFileW( copy );
    RemoveDirectoryW( folder );
}
