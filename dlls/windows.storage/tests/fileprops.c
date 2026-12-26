/*
 * Windows.Storage.FileProperties: the properties of what is in a file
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
/* storage.c owns the module's interface identifiers (initguid.h) */
#define COBJMACROS
#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage
#define WIDL_using_Windows_Storage_Streams
#define WIDL_using_Windows_Storage_FileProperties
#include "windows.storage.h"
#include "windows.storage.streams.h"
#include "windows.storage.fileproperties.h"

#include "wine/test.h"

/* IStorageItemProperties, whose Properties the public headers here do not declare: the order of its methods is that of the
 * Windows SDK */
static const GUID IID_storage_item_properties = { 0x86664478, 0x8029, 0x46fe, { 0xa7, 0x89, 0x1c, 0x2f, 0x3e, 0x2f, 0xfb, 0x5c } };

struct item_properties;
struct item_properties_vtbl
{
    HRESULT (WINAPI *QueryInterface)( struct item_properties *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( struct item_properties *iface );
    ULONG (WINAPI *Release)( struct item_properties *iface );
    void *inspectable[3];
    HRESULT (WINAPI *GetThumbnailDefaultSize)( struct item_properties *iface, INT32 mode, IInspectable **operation );
    HRESULT (WINAPI *GetThumbnailDefaultOptions)( struct item_properties *iface, INT32 mode, UINT32 size, IInspectable **operation );
    HRESULT (WINAPI *GetThumbnail)( struct item_properties *iface, INT32 mode, UINT32 size, UINT32 options, IInspectable **operation );
    HRESULT (WINAPI *get_DisplayName)( struct item_properties *iface, HSTRING *value );
    HRESULT (WINAPI *get_DisplayType)( struct item_properties *iface, HSTRING *value );
    HRESULT (WINAPI *get_FolderRelativeId)( struct item_properties *iface, HSTRING *value );
    HRESULT (WINAPI *get_Properties)( struct item_properties *iface, IInspectable **value );
};
struct item_properties { const struct item_properties_vtbl *lpVtbl; };

/* the same for a file's provider */
static const GUID IID_item_with_provider = { 0x861bf39b, 0x6368, 0x4dee, { 0xb4, 0x0e, 0x74, 0x68, 0x4a, 0x5c, 0xe7, 0x14 } };
static const GUID IID_storage_provider = { 0xe705eed4, 0xd478, 0x47d6, { 0xba, 0x46, 0x1a, 0x8e, 0xbe, 0x11, 0x4a, 0x20 } };
static const GUID IID_storage_provider2 = { 0x010d1917, 0x3404, 0x414b, { 0x9f, 0xd7, 0xcd, 0x44, 0x47, 0x2e, 0xaa, 0x39 } };

struct provider_object;
struct provider_object_vtbl
{
    HRESULT (WINAPI *QueryInterface)( struct provider_object *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( struct provider_object *iface );
    ULONG (WINAPI *Release)( struct provider_object *iface );
    HRESULT (WINAPI *GetIids)( struct provider_object *iface, ULONG *count, IID **iids );
    HRESULT (WINAPI *GetRuntimeClassName)( struct provider_object *iface, HSTRING *name );
    HRESULT (WINAPI *GetTrustLevel)( struct provider_object *iface, TrustLevel *level );
    HRESULT (WINAPI *first)( struct provider_object *iface, void *arg1, void *arg2 );
    HRESULT (WINAPI *second)( struct provider_object *iface, HSTRING *value );
};
struct provider_object { const struct provider_object_vtbl *lpVtbl; };

static WCHAR directory[MAX_PATH];

static HSTRING hstring( const WCHAR *text )
{
    HSTRING string;
    HRESULT hr = WindowsCreateString( text, wcslen( text ), &string );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return string;
}

/* wait for an operation and give its error */
static HRESULT wait_for( void *operation )
{
    DWORD end = GetTickCount() + 20000;
    AsyncStatus status = Started;
    HRESULT hr, error = E_FAIL;
    IAsyncInfo *info;

    hr = IUnknown_QueryInterface( (IUnknown *)operation, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return hr;
    while (SUCCEEDED(IAsyncInfo_get_Status( info, &status )) && status == Started && (int)(end - GetTickCount()) > 0) Sleep( 5 );
    ok( status != Started, "the operation does not end.\n" );
    IAsyncInfo_get_ErrorCode( info, &error );
    IAsyncInfo_Release( info );
    return status == Completed ? S_OK : error;
}

static void write_file( const WCHAR *name, const void *data, DWORD size )
{
    WCHAR path[MAX_PATH + 32];
    DWORD written;
    HANDLE file;

    swprintf( path, ARRAY_SIZE(path), L"%s\\%s", directory, name );
    file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL );
    ok( file != INVALID_HANDLE_VALUE, "error %lu.\n", GetLastError() );
    WriteFile( file, data, size, &written, NULL );
    CloseHandle( file );
}

static IStorageFile *open_file( IStorageFileStatics *statics, const WCHAR *name )
{
    IAsyncOperation_StorageFile *operation;
    WCHAR path[MAX_PATH + 32];
    IStorageFile *file = NULL;
    HSTRING string;
    HRESULT hr;

    swprintf( path, ARRAY_SIZE(path), L"%s\\%s", directory, name );
    string = hstring( path );
    hr = IStorageFileStatics_GetFileFromPathAsync( statics, string, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( string );
    if (FAILED(hr)) return NULL;
    hr = wait_for( operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncOperation_StorageFile_GetResults( operation, &file );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_StorageFile_Release( operation );
    return file;
}

#define check_string( iface, call, expect )                                                        \
    do                                                                                             \
    {                                                                                              \
        HSTRING string_ = NULL;                                                                    \
        HRESULT hr_ = call( iface, &string_ );                                                     \
        check_string_( __LINE__, #call, hr_, string_, expect );                                    \
    } while (0)
static void check_string_( unsigned int line, const char *name, HRESULT hr, HSTRING value, const WCHAR *expect )
{
    ok_(__FILE__, line)( hr == S_OK, "%s: got hr %#lx.\n", name, hr );
    if (FAILED(hr)) return;
    ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( value, NULL ), expect ), "%s: got %s.\n", name,
                         debugstr_w( WindowsGetStringRawBuffer( value, NULL ) ) );
    WindowsDeleteString( value );
}

#define check_vector( vector, expect ) check_vector_( __LINE__, vector, expect )
static void check_vector_( unsigned int line, IVector_HSTRING *vector, const WCHAR *expect )
{
    UINT32 size = 0xdeadbeef;
    HSTRING string;
    HRESULT hr;

    ok_(__FILE__, line)( !!vector, "no collection.\n" );
    if (!vector) return;
    hr = IVector_HSTRING_get_Size( vector, &size );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( size == (expect ? 1 : 0), "got size %u.\n", size );
    if (expect && size && SUCCEEDED(IVector_HSTRING_GetAt( vector, 0, &string )))
    {
        ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( string, NULL ), expect ), "got %s.\n",
                             debugstr_w( WindowsGetStringRawBuffer( string, NULL ) ) );
        WindowsDeleteString( string );
    }
    IVector_HSTRING_Release( vector );
}

struct expected
{
    const WCHAR *title, *artist, *album, *album_artist, *genre;
    UINT32 track, year, bitrate;
    INT64 duration, tolerance;
};

static IStorageItemContentProperties *content_properties( IStorageFile *file )
{
    IStorageItemContentProperties *content = NULL;
    struct item_properties *properties;
    IInspectable *object = NULL;
    HRESULT hr;

    hr = IStorageFile_QueryInterface( file, &IID_storage_item_properties, (void **)&properties );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    hr = properties->lpVtbl->get_Properties( properties, &object );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    properties->lpVtbl->Release( properties );
    if (FAILED(hr)) return NULL;
    hr = IInspectable_QueryInterface( object, &IID_IStorageItemContentProperties, (void **)&content );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( object );
    return content;
}

static void test_music( IStorageItemContentProperties *content, const struct expected *expect )
{
    IAsyncOperation_MusicProperties *operation;
    IStorageItemExtraProperties *extra;
    IMusicProperties *music = NULL;
    IVector_HSTRING *vector;
    TimeSpan duration;
    UINT32 number;
    HRESULT hr;

    hr = IStorageItemContentProperties_GetMusicPropertiesAsync( content, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = wait_for( operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncOperation_MusicProperties_GetResults( operation, &music );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IAsyncOperation_MusicProperties_Release( operation );
    if (!music) return;

    check_string( music, IMusicProperties_get_Title, expect->title );
    check_string( music, IMusicProperties_get_Artist, expect->artist );
    check_string( music, IMusicProperties_get_Album, expect->album );
    check_string( music, IMusicProperties_get_AlbumArtist, expect->album_artist );
    check_string( music, IMusicProperties_get_Subtitle, L"" );
    vector = NULL;
    IMusicProperties_get_Genre( music, &vector );
    check_vector( vector, expect->genre );
    vector = NULL;
    IMusicProperties_get_Conductors( music, &vector );
    check_vector( vector, NULL );
    number = 0xdeadbeef;
    IMusicProperties_get_TrackNumber( music, &number );
    ok( number == expect->track, "got track %u.\n", number );
    number = 0xdeadbeef;
    IMusicProperties_get_Year( music, &number );
    ok( number == expect->year, "got year %u.\n", number );
    number = 0xdeadbeef;
    IMusicProperties_get_Bitrate( music, &number );
    ok( number == expect->bitrate, "got bitrate %u.\n", number );
    number = 0xdeadbeef;
    IMusicProperties_get_Rating( music, &number );
    ok( !number, "got rating %u.\n", number );
    duration.Duration = -1;
    IMusicProperties_get_Duration( music, &duration );
    ok( duration.Duration >= expect->duration - expect->tolerance && duration.Duration <= expect->duration + expect->tolerance,
        "got duration %s.\n", wine_dbgstr_longlong( duration.Duration ) );

    hr = IMusicProperties_QueryInterface( music, &IID_IStorageItemExtraProperties, (void **)&extra );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IStorageItemExtraProperties_Release( extra );
    IMusicProperties_Release( music );
}

/* the type of a property of the file; -1 when the map does not have it, PropertyType_Empty for a null value */
static HRESULT retrieve( IStorageItemContentProperties *content, IIterable_HSTRING *names, const WCHAR *name, int *type )
{
    IAsyncOperation_IMap_HSTRING_IInspectable *operation;
    IMap_HSTRING_IInspectable *map = NULL;
    IStorageItemExtraProperties *extra;
    IInspectable *object = NULL;
    IPropertyValue *value;
    PropertyType kind;
    HSTRING string;
    HRESULT hr;

    *type = -1;
    hr = IStorageItemContentProperties_QueryInterface( content, &IID_IStorageItemExtraProperties, (void **)&extra );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IStorageItemExtraProperties_RetrievePropertiesAsync( extra, names, &operation );
    IStorageItemExtraProperties_Release( extra );
    if (FAILED(hr)) return hr;
    if (SUCCEEDED(hr = wait_for( operation )))
    {
        hr = IAsyncOperation_IMap_HSTRING_IInspectable_GetResults( operation, &map );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        string = hstring( name );
        if (map && SUCCEEDED(IMap_HSTRING_IInspectable_Lookup( map, string, &object )))
        {
            *type = PropertyType_Empty;
            if (object)
            {
                IInspectable_QueryInterface( object, &IID_IPropertyValue, (void **)&value );
                IPropertyValue_get_Type( value, &kind );
                *type = kind;
                IPropertyValue_Release( value );
                IInspectable_Release( object );
            }
        }
        WindowsDeleteString( string );
        if (map) IMap_HSTRING_IInspectable_Release( map );
    }
    IAsyncOperation_IMap_HSTRING_IInspectable_Release( operation );
    return hr;
}

/* a list of one name: the genres of a file are a list of strings that can be changed */
static IVector_HSTRING *name_list( IStorageItemContentProperties *content, const WCHAR *name )
{
    IAsyncOperation_MusicProperties *operation;
    IVector_HSTRING *vector = NULL;
    IMusicProperties *music = NULL;
    HSTRING string;
    HRESULT hr;

    hr = IStorageItemContentProperties_GetMusicPropertiesAsync( content, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return NULL;
    wait_for( operation );
    IAsyncOperation_MusicProperties_GetResults( operation, &music );
    IAsyncOperation_MusicProperties_Release( operation );
    ok( !!music, "no properties.\n" );
    if (!music) return NULL;
    IMusicProperties_get_Genre( music, &vector );
    IMusicProperties_Release( music );
    ok( !!vector, "no list.\n" );
    if (!vector) return NULL;
    hr = IVector_HSTRING_Clear( vector );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    string = hstring( name );
    hr = IVector_HSTRING_Append( vector, string );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( string );
    return vector;
}

static void test_retrieve( IStorageItemContentProperties *content, BOOL music, BOOL sound )
{
    static const struct { const WCHAR *name; HRESULT hr; int type, music; } tests[] =
    {
        { L"System.Title", S_OK, PropertyType_Empty, PropertyType_String },
        { L"System.Music.Artist", S_OK, PropertyType_Empty, PropertyType_StringArray },
        { L"System.Music.DisplayArtist", S_OK, PropertyType_Empty, PropertyType_String },
        { L"System.Media.Duration", S_OK, PropertyType_Empty, PropertyType_UInt64 },
        { L"System.Media.Year", S_OK, PropertyType_Empty, PropertyType_UInt32 },
        { L"System.Rating", S_OK, PropertyType_Empty, PropertyType_Empty },
        { L"System.Size", S_OK, PropertyType_UInt64, PropertyType_UInt64 },
        { L"System.FileName", S_OK, PropertyType_String, PropertyType_String },
        { L"System.DateModified", S_OK, PropertyType_DateTime, PropertyType_DateTime },
        { L"System.IsFolder", S_OK, PropertyType_Boolean, PropertyType_Boolean },
        { L"System.ItemType", S_OK, PropertyType_String, PropertyType_String },
        { L"System.PerceivedType", S_OK, PropertyType_Int32, PropertyType_Int32 },
        { L"System.Kind", S_OK, PropertyType_StringArray, PropertyType_StringArray },
        { L"System.FileAttributes", S_OK, PropertyType_UInt32, PropertyType_UInt32 },
        { L"system.title", E_INVALIDARG, -1, -1 },
        { L"nonsense", E_INVALIDARG, -1, -1 },
        { L"", E_INVALIDARG, -1, -1 },
    };
    IIterable_HSTRING *iterable;
    IVector_HSTRING *names;
    unsigned int i;
    HRESULT hr;
    int type;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        winetest_push_context( "%s", debugstr_w( tests[i].name ) );
        if ((names = name_list( content, tests[i].name )))
        {
            hr = IVector_HSTRING_QueryInterface( names, &IID_IIterable_HSTRING, (void **)&iterable );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            hr = retrieve( content, iterable, tests[i].name, &type );
            ok( hr == tests[i].hr, "got hr %#lx.\n", hr );
            if (sound && !wcscmp( tests[i].name, L"System.Media.Duration" ))
                ok( type == PropertyType_UInt64, "got type %d.\n", type );
            else
                ok( type == (music ? tests[i].music : tests[i].type), "got type %d.\n", type );
            IIterable_HSTRING_Release( iterable );
            IVector_HSTRING_Release( names );
        }
        winetest_pop_context();
    }
    /* without a list: what there is */
    hr = retrieve( content, NULL, L"System.Size", &type );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( type == PropertyType_UInt64, "got type %d.\n", type );
}

static void test_thumbnail( IStorageFile *file, ThumbnailType expect )
{
    IAsyncOperation_StorageItemThumbnail *operation = NULL;
    IRandomAccessStreamWithContentType *stream = NULL;
    IThumbnailProperties *thumbnail;
    struct item_properties *properties;
    ThumbnailType type = 0xdeadbeef;
    HRESULT hr;

    hr = IStorageFile_QueryInterface( file, &IID_storage_item_properties, (void **)&properties );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = properties->lpVtbl->GetThumbnailDefaultOptions( properties, ThumbnailMode_MusicView, 100, (IInspectable **)&operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    properties->lpVtbl->Release( properties );
    if (FAILED(hr)) return;
    hr = wait_for( operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAsyncOperation_StorageItemThumbnail_GetResults( operation, &stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !!stream, "no thumbnail.\n" );
    if (stream)
    {
        hr = IRandomAccessStreamWithContentType_QueryInterface( stream, &IID_IThumbnailProperties, (void **)&thumbnail );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IThumbnailProperties_get_Type( thumbnail, &type );
        ok( type == expect, "got type %d.\n", type );
        IThumbnailProperties_Release( thumbnail );
        IRandomAccessStreamWithContentType_Release( stream );
    }
    IAsyncOperation_StorageItemThumbnail_Release( operation );
}

/* one second of silence, 8000 samples of 8 bits */
static void make_wav(void)
{
    static const BYTE header[44] =
    {
        'R','I','F','F', 0x64, 0x1f, 0, 0, 'W','A','V','E', 'f','m','t',' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0x40, 0x1f, 0, 0, 0x40, 0x1f, 0, 0, 1, 0, 8, 0, 'd','a','t','a', 0x40, 0x1f, 0, 0,
    };
    BYTE *data = malloc( sizeof(header) + 8000 );

    memcpy( data, header, sizeof(header) );
    memset( data + sizeof(header), 0x80, 8000 );
    write_file( L"silence.wav", data, sizeof(header) + 8000 );
    free( data );
}

static BYTE *add_frame( BYTE *pos, const char *id, const void *data, DWORD size )
{
    memcpy( pos, id, 4 );
    pos[4] = size >> 24;
    pos[5] = size >> 16;
    pos[6] = size >> 8;
    pos[7] = size;
    pos[8] = pos[9] = 0;
    memcpy( pos + 10, data, size );
    return pos + 10 + size;
}

static BYTE *add_text( BYTE *pos, const char *id, const char *text )
{
    char *buffer = malloc( strlen( text ) + 2 );

    buffer[0] = 0;   /* ISO 8859-1 */
    strcpy( buffer + 1, text );
    pos = add_frame( pos, id, buffer, strlen( text ) + 1 );
    free( buffer );
    return pos;
}

static void set_tag_size( BYTE *data, DWORD size )
{
    data[6] = (size >> 21) & 0x7f;
    data[7] = (size >> 14) & 0x7f;
    data[8] = (size >> 7) & 0x7f;
    data[9] = size & 0x7f;
}

/* silent MPEG 1 layer 3 frames of 128 kbit/s, 44100 Hz, mono, behind an ID3v2.3 tag with a picture */
static void make_mp3( const WCHAR *name, BOOL tagged, unsigned int frames )
{
    /* a BMP of 2 x 2 pixels */
    static const BYTE bitmap[70] =
    {
        'B','M', 70, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 24, 0, 0, 0, 0, 0,
        16, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 255, 0, 0, 255, 0, 0, 0, 0, 255, 0, 0, 255, 0, 0,
    };
    BYTE *data = calloc( 1, 4096 + frames * 417 ), *pos = data;
    BYTE picture[sizeof(bitmap) + 32];
    unsigned int i;

    if (tagged)
    {
        memcpy( pos, "ID3\x03\x00\x00", 6 );
        pos += 10;
        pos = add_text( pos, "TIT2", "A title" );
        pos = add_text( pos, "TPE1", "An artist" );
        pos = add_text( pos, "TALB", "An album" );
        pos = add_text( pos, "TCON", "Electronic" );
        pos = add_text( pos, "TRCK", "3/9" );
        pos = add_text( pos, "TYER", "2021" );
        memcpy( picture, "\0image/bmp\0\3\0", 13 );
        memcpy( picture + 13, bitmap, sizeof(bitmap) );
        pos = add_frame( pos, "APIC", picture, 13 + sizeof(bitmap) );
        set_tag_size( data, pos - data - 10 );
    }
    for (i = 0; i < frames; i++)
    {
        memcpy( pos, "\xff\xfb\x90\xc4", 4 );
        pos += 417;
    }
    write_file( name, data, pos - data );
    free( data );
}

/* a title of LENGTH characters and an artist that is LENGTH / 2 lines: what a file says has no limit, what is read of it has one
 * of its own; Windows gives such texts or leaves them out, but it comes to an end */
static void test_long_tags( IStorageFileStatics *statics, unsigned int length )
{
    IAsyncOperation_MusicProperties *operation;
    IStorageItemContentProperties *content;
    char *text = malloc( length + 1 );
    BYTE *data = calloc( 1, 4096 + 2 * length + 40 * 417 ), *pos = data;
    IMusicProperties *music = NULL;
    IStorageFile *file;
    DWORD start;
    unsigned int i;
    UINT32 size;
    HSTRING str;
    HRESULT hr;

    memcpy( pos, "ID3\x03\x00\x00", 6 );
    pos += 10;
    memset( text, 'a', length );
    text[length] = 0;
    pos = add_text( pos, "TIT2", text );
    for (i = 1; i < length; i += 2) text[i] = '\n';
    pos = add_text( pos, "TPE1", text );
    pos = add_text( pos, "TALB", "An album" );
    set_tag_size( data, pos - data - 10 );
    for (i = 0; i < 40; i++, pos += 417) memcpy( pos, "\xff\xfb\x90\xc4", 4 );
    write_file( L"long.mp3", data, pos - data );
    free( data );
    free( text );

    winetest_push_context( "%u characters", length );
    start = GetTickCount();
    if ((file = open_file( statics, L"long.mp3" )))
    {
        if ((content = content_properties( file )))
        {
            hr = IStorageItemContentProperties_GetMusicPropertiesAsync( content, &operation );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            hr = wait_for( operation );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            hr = IAsyncOperation_MusicProperties_GetResults( operation, &music );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            IAsyncOperation_MusicProperties_Release( operation );
            if (music)
            {
                check_string( music, IMusicProperties_get_Album, L"An album" );
                str = NULL;
                hr = IMusicProperties_get_Title( music, &str );
                ok( hr == S_OK, "got hr %#lx.\n", hr );
                size = WindowsGetStringLen( str );
                trace( "title %u\n", size );
                ok( !size || size == length, "got a title of %u.\n", size );
                WindowsDeleteString( str );
                str = NULL;
                hr = IMusicProperties_get_Artist( music, &str );
                ok( hr == S_OK, "got hr %#lx.\n", hr );
                trace( "artist %u\n", WindowsGetStringLen( str ) );
                WindowsDeleteString( str );
                IMusicProperties_Release( music );
            }
            IStorageItemContentProperties_Release( content );
        }
        IStorageFile_Release( file );
    }
    trace( "%lu ms\n", GetTickCount() - start );
    winetest_pop_context();
}

static void test_provider( IStorageFile *file )
{
    HRESULT (WINAPI *get_first)( struct provider_object *iface, void *value );
    HRESULT (WINAPI *is_supported)( struct provider_object *iface, HSTRING name, IAsyncOperation_boolean **operation );
    struct provider_object *item, *provider = NULL, *again = NULL, *provider2;
    IAsyncOperation_boolean *operation = NULL;
    HSTRING string;
    IUnknown *agile;
    HRESULT hr;

    hr = IStorageFile_QueryInterface( file, &IID_item_with_provider, (void **)&item );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    get_first = (void *)item->lpVtbl->first;
    hr = get_first( item, &provider );
    ok( hr == S_OK && provider, "got hr %#lx, %p.\n", hr, provider );
    hr = get_first( item, &again );
    ok( hr == S_OK && again == provider, "got hr %#lx, %p, %p.\n", hr, again, provider );
    if (again) again->lpVtbl->Release( again );
    item->lpVtbl->Release( item );
    if (!provider) return;

    hr = provider->lpVtbl->QueryInterface( provider, &IID_storage_provider, (void **)&item );
    ok( hr == S_OK && item == provider, "got hr %#lx, %p, %p.\n", hr, item, provider );
    if (SUCCEEDED(hr)) item->lpVtbl->Release( item );
    hr = provider->lpVtbl->QueryInterface( provider, &IID_IAgileObject, (void **)&agile );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr)) IUnknown_Release( agile );
    string = NULL;
    hr = provider->lpVtbl->GetRuntimeClassName( provider, &string );
    check_string_( __LINE__, "GetRuntimeClassName", hr, string, L"Windows.Storage.StorageProvider" );
    get_first = (void *)provider->lpVtbl->first;
    string = NULL;
    hr = get_first( provider, &string );
    check_string_( __LINE__, "Id", hr, string, L"computer" );
    string = NULL;
    hr = provider->lpVtbl->second( provider, &string );
    ok( hr == S_OK && WindowsGetStringLen( string ), "got hr %#lx, %s.\n", hr, debugstr_hstring( string ) ); /* This PC, translated */
    WindowsDeleteString( string );

    hr = provider->lpVtbl->QueryInterface( provider, &IID_storage_provider2, (void **)&provider2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        string = hstring( L"System.Title" );
        is_supported = (void *)provider2->lpVtbl->first;
        hr = is_supported( provider2, string, &operation );
        ok( hr == S_OK && operation, "got hr %#lx.\n", hr );
        if (operation)
        {
            hr = wait_for( operation );
            ok( hr == HRESULT_FROM_WIN32( ERROR_NOT_FOUND ), "got hr %#lx.\n", hr );
            IAsyncOperation_boolean_Release( operation );
        }
        WindowsDeleteString( string );
        provider2->lpVtbl->Release( provider2 );
    }
    provider->lpVtbl->Release( provider );
}

static void test_file( IStorageFileStatics *statics, const WCHAR *name, const struct expected *expect, ThumbnailType thumbnail )
{
    IStorageItemContentProperties *content;
    IStorageFile *file;

    winetest_push_context( "%s", debugstr_w( name ) );
    if ((file = open_file( statics, name )))
    {
        if ((content = content_properties( file )))
        {
            test_music( content, expect );
            test_retrieve( content, *expect->title, !!expect->duration );
            IStorageItemContentProperties_Release( content );
        }
        test_thumbnail( file, thumbnail );
        test_provider( file );
        IStorageFile_Release( file );
    }
    winetest_pop_context();
}

START_TEST(fileprops)
{
    static const struct expected nothing = { L"", L"", L"", L"", NULL };
    static const struct expected wav = { L"", L"", L"", L"", NULL, 0, 0, 64000, 10000000, 100000 };
    static const struct expected tagged =
        { L"A title", L"An artist", L"An album", L"", L"Electronic", 3, 2021, 128000, 26122449, 600000 };
    static const WCHAR *const names[] = { L"plain.txt", L"silence.wav", L"tagged.mp3", L"broken.mp3", L"empty.mp3", L"long.mp3" };
    WCHAR path[MAX_PATH + 32], temp[MAX_PATH];
    IStorageFileStatics *statics;
    HSTRING string;
    unsigned int i;
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    string = hstring( RuntimeClass_Windows_Storage_StorageFile );
    hr = RoGetActivationFactory( string, &IID_IStorageFileStatics, (void **)&statics );
    WindowsDeleteString( string );
    if (FAILED(hr))
    {
        win_skip( "StorageFile is not registered, hr %#lx.\n", hr );
        RoUninitialize();
        return;
    }

    GetTempPathW( ARRAY_SIZE(temp), temp );
    swprintf( directory, ARRAY_SIZE(directory), L"%swine-fileprops-%lu", temp, GetCurrentProcessId() );
    CreateDirectoryW( directory, NULL );
    write_file( L"plain.txt", "text", 4 );
    write_file( L"broken.mp3", "no sound in here", 16 );
    write_file( L"empty.mp3", "", 0 );
    make_wav();
    make_mp3( L"tagged.mp3", TRUE, 100 );

    test_file( statics, L"plain.txt", &nothing, ThumbnailType_Icon );
    test_file( statics, L"broken.mp3", &nothing, ThumbnailType_Icon );
    test_file( statics, L"empty.mp3", &nothing, ThumbnailType_Icon );
    test_file( statics, L"silence.wav", &wav, ThumbnailType_Icon );
    test_file( statics, L"tagged.mp3", &tagged, ThumbnailType_Image );
    test_long_tags( statics, 1000 );
    test_long_tags( statics, 2000000 );

    for (i = 0; i < ARRAY_SIZE(names); i++)
    {
        swprintf( path, ARRAY_SIZE(path), L"%s\\%s", directory, names[i] );
        DeleteFileW( path );
    }
    RemoveDirectoryW( directory );
    IStorageFileStatics_Release( statics );
    RoUninitialize();
}
