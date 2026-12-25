/* WinRT Windows.Storage.FileProperties: the properties of what is in a file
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

/* What Windows 11 did with sound, video, picture and text files made for the purpose:
 *   - every file has all four kinds of properties, whatever it is: what it does not say is an empty string, an empty
 *     collection or 0, and a file that is damaged or empty is no error;
 *   - MusicProperties.Artist is System.Music.DisplayArtist: the album's artist when the file names one, else the
 *     artists joined by "; ";
 *   - RetrievePropertiesAsync gives every name that was asked for, with a null value for what the file does not have;
 *     a name that does not exist (compared exactly, case included) is E_INVALIDARG from the call itself; without a
 *     list it gives what there is;
 *   - the values are boxed as the property system has them: UInt32, UInt64 (the size, the duration in 100 ns),
 *     String, String[] (artists, genres, composers), DateTime, Boolean.
 * A sound or video file is read by Media Foundation's media source, which gives its tags as an IPropertyStore
 * (MF_PROPERTY_HANDLER_SERVICE). Changes of the properties stay in the object: SavePropertiesAsync is not implemented. */

#include <stdlib.h>
#include "private.h"
#include "objbase.h"
#include "roapi.h"
#include "wincodec.h"
#include "mfapi.h"
#include "mfidl.h"
#include "propsys.h"
#include "initguid.h"
#include "propkey.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

DEFINE_GUID( IID_IPropertyStore, 0x886d8eeb, 0x8cf2, 0x4446, 0x8d, 0x02, 0xcd, 0xba, 0x1d, 0xbd, 0xcf, 0x99 );

static const WCHAR *path_name( const WCHAR *path )
{
    const WCHAR *name = path + wcslen( path );

    while (name > path && name[-1] != '\\' && name[-1] != '/') name--;
    return name;
}

static const WCHAR *path_extension( const WCHAR *path )
{
    const WCHAR *dot = wcsrchr( path_name( path ), '.' );
    return dot ? dot : L"";
}

/* sound and video, by the extension: nothing else is given to Media Foundation */
BOOL file_is_media( const WCHAR *path )
{
    static const WCHAR *const extensions[] =
    {
        L".3g2", L".3gp", L".aac", L".ac3", L".aif", L".aiff", L".asf", L".avi", L".flac", L".m2ts", L".m4a", L".m4v",
        L".mka", L".mkv", L".mov", L".mp2", L".mp3", L".mp4", L".mpeg", L".mpg", L".oga", L".ogg", L".ogv", L".opus",
        L".ts", L".wav", L".webm", L".wma", L".wmv",
    };
    const WCHAR *extension = path_extension( path );
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(extensions); i++) if (!wcsicmp( extension, extensions[i] )) return TRUE;
    return FALSE;
}

static HRESULT open_media_source( const WCHAR *path, IMFMediaSource **source )
{
    IMFSourceResolver *resolver;
    MF_OBJECT_TYPE type;
    IMFByteStream *stream;
    IUnknown *object;
    HRESULT hr;

    if (FAILED(hr = MFCreateFile( MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, path, &stream )))
        return hr;
    if (SUCCEEDED(hr = MFCreateSourceResolver( &resolver )))
    {
        hr = IMFSourceResolver_CreateObjectFromByteStream( resolver, stream, path, MF_RESOLUTION_MEDIASOURCE |
                MF_RESOLUTION_CONTENT_DOES_NOT_HAVE_TO_MATCH_EXTENSION_OR_MIME_TYPE, NULL, &type, &object );
        if (SUCCEEDED(hr))
        {
            hr = IUnknown_QueryInterface( object, &IID_IMFMediaSource, (void **)source );
            IUnknown_Release( object );
        }
        IMFSourceResolver_Release( resolver );
    }
    IMFByteStream_Release( stream );
    return hr;
}

/* add what a sound or video file says to the store; a file that cannot be read adds nothing */
static void add_media_properties( const WCHAR *path, IPropertyStore *store )
{
    IPropertyStore *properties;
    IMFMediaSource *source;
    PROPVARIANT value;
    PROPERTYKEY key;
    DWORD count, i;
    HRESULT hr;

    if (FAILED(hr = MFStartup( MF_VERSION, MFSTARTUP_FULL )))
    {
        WARN( "no Media Foundation, hr %#lx.\n", hr );
        return;
    }
    if (SUCCEEDED(hr = open_media_source( path, &source )))
    {
        if (SUCCEEDED(hr = MFGetService( (IUnknown *)source, &MF_PROPERTY_HANDLER_SERVICE, &IID_IPropertyStore,
                                         (void **)&properties )))
        {
            if (FAILED(IPropertyStore_GetCount( properties, &count ))) count = 0;
            for (i = 0; i < count; i++)
            {
                if (FAILED(IPropertyStore_GetAt( properties, i, &key ))) continue;
                if (FAILED(IPropertyStore_GetValue( properties, &key, &value ))) continue;
                IPropertyStore_SetValue( store, &key, &value );
                PropVariantClear( &value );
            }
            IPropertyStore_Release( properties );
        }
        IMFMediaSource_Shutdown( source );
        IMFMediaSource_Release( source );
    }
    if (FAILED(hr)) TRACE( "nothing about %s, hr %#lx.\n", debugstr_w( path ), hr );
    MFShutdown();
}

static void set_uint32( IPropertyStore *store, const PROPERTYKEY *key, UINT32 number )
{
    PROPVARIANT value = {.vt = VT_UI4, .ulVal = number};
    IPropertyStore_SetValue( store, key, &value );
}

static void set_uint64( IPropertyStore *store, const PROPERTYKEY *key, UINT64 number )
{
    PROPVARIANT value = {.vt = VT_UI8, .uhVal.QuadPart = number};
    IPropertyStore_SetValue( store, key, &value );
}

static void set_time( IPropertyStore *store, const PROPERTYKEY *key, FILETIME time )
{
    PROPVARIANT value = {.vt = VT_FILETIME, .filetime = time};
    IPropertyStore_SetValue( store, key, &value );
}

static void set_string( IPropertyStore *store, const PROPERTYKEY *key, const WCHAR *string )
{
    PROPVARIANT value = {.vt = VT_LPWSTR, .pwszVal = (WCHAR *)string};
    if (string && *string) IPropertyStore_SetValue( store, key, &value );
}

static void set_vector( IPropertyStore *store, const PROPERTYKEY *key, const WCHAR *string )
{
    WCHAR *strings[] = { (WCHAR *)string };
    PROPVARIANT value = {.vt = VT_VECTOR | VT_LPWSTR};

    value.calpwstr.cElems = 1;
    value.calpwstr.pElems = strings;
    IPropertyStore_SetValue( store, key, &value );
}

/* the kind of the file, by its content type */
static void add_kind( const WCHAR *type, IPropertyStore *store )
{
    static const struct { const WCHAR *prefix, *kind; INT32 perceived; } kinds[] =
    {
        { L"text/", L"document", 1 },
        { L"image/", L"picture", 2 },
        { L"audio/", L"music", 3 },
        { L"video/", L"video", 4 },
    };
    PROPVARIANT value = {.vt = VT_I4};
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(kinds); i++)
    {
        if (wcsnicmp( type, kinds[i].prefix, wcslen( kinds[i].prefix ) )) continue;
        set_vector( store, &PKEY_Kind, kinds[i].kind );
        value.lVal = kinds[i].perceived;
        IPropertyStore_SetValue( store, &PKEY_PerceivedType, &value );
        break;
    }
}

/* the names of the folder and of the file without its extension */
static void add_folder_names( const WCHAR *path, IPropertyStore *store )
{
    const WCHAR *name = path_name( path );
    WCHAR *copy, *dot;

    if ((copy = wcsdup( name )))
    {
        if ((dot = wcsrchr( copy, '.' )) && dot != copy) *dot = 0;
        set_string( store, &PKEY_ItemNameDisplayWithoutExtension, copy );
        free( copy );
    }
    if (name == path || !(copy = wcsdup( path ))) return;
    copy[name - path - 1] = 0;
    set_string( store, &PKEY_ItemFolderPathDisplay, copy );
    set_string( store, &PKEY_ItemFolderNameDisplay, path_name( copy ) );
    free( copy );
}

static void add_picture_size( const WCHAR *path, IPropertyStore *store )
{
    IWICBitmapFrameDecode *frame;
    IWICImagingFactory *factory;
    IWICBitmapDecoder *decoder;
    UINT width, height;

    if (FAILED(CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                 (void **)&factory ))) return;
    if (SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename( factory, path, NULL, GENERIC_READ,
                                                                WICDecodeMetadataCacheOnDemand, &decoder )))
    {
        if (SUCCEEDED(IWICBitmapDecoder_GetFrame( decoder, 0, &frame )))
        {
            if (SUCCEEDED(IWICBitmapFrameDecode_GetSize( frame, &width, &height )))
            {
                set_uint32( store, &PKEY_Image_HorizontalSize, width );
                set_uint32( store, &PKEY_Image_VerticalSize, height );
            }
            IWICBitmapFrameDecode_Release( frame );
        }
        IWICBitmapDecoder_Release( decoder );
    }
    IWICImagingFactory_Release( factory );
}

/* System.Music.DisplayArtist, from the other two */
static void add_display_artist( IPropertyStore *store )
{
    PROPVARIANT value;
    size_t len = 1;
    WCHAR *names;
    ULONG i;

    if (SUCCEEDED(IPropertyStore_GetValue( store, &PKEY_Music_AlbumArtist, &value )))
    {
        BOOL found = value.vt == VT_LPWSTR && value.pwszVal && *value.pwszVal;
        if (found) set_string( store, &PKEY_Music_DisplayArtist, value.pwszVal );
        PropVariantClear( &value );
        if (found) return;
    }
    if (FAILED(IPropertyStore_GetValue( store, &PKEY_Music_Artist, &value ))) return;
    if (value.vt == (VT_VECTOR | VT_LPWSTR))
    {
        for (i = 0; i < value.calpwstr.cElems; i++) len += wcslen( value.calpwstr.pElems[i] ) + 2;
        if ((names = calloc( len, sizeof(WCHAR) )))
        {
            for (i = 0; i < value.calpwstr.cElems; i++)
            {
                if (i) wcscat( names, L"; " );
                wcscat( names, value.calpwstr.pElems[i] );
            }
            set_string( store, &PKEY_Music_DisplayArtist, names );
            free( names );
        }
    }
    PropVariantClear( &value );
}

/* everything that is known about a storage item */
static HRESULT item_store_create( IInspectable *item, IPropertyStore **out )
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    IStorageItemProperties *properties;
    PROPVARIANT folder = {.vt = VT_BOOL};
    IStorageFile *file;
    IPropertyStore *store;
    HSTRING string;
    WCHAR *path;
    HRESULT hr;

    *out = NULL;
    if (FAILED(hr = storage_item_get_path( item, &path ))) return hr;
    if (!GetFileAttributesExW( path, GetFileExInfoStandard, &data ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( path );
        return hr;
    }
    if (FAILED(hr = PSCreateMemoryPropertyStore( &IID_IPropertyStore, (void **)&store )))
    {
        free( path );
        return hr;
    }

    folder.boolVal = data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? VARIANT_TRUE : VARIANT_FALSE;
    IPropertyStore_SetValue( store, &PKEY_IsFolder, &folder );
    set_string( store, &PKEY_FileName, path_name( path ) );
    set_string( store, &PKEY_ItemNameDisplay, path_name( path ) );
    set_string( store, &PKEY_ItemName, path_name( path ) );
    set_string( store, &PKEY_ParsingName, path_name( path ) );
    set_string( store, &PKEY_ItemPathDisplay, path );
    set_string( store, &PKEY_ParsingPath, path );
    add_folder_names( path, store );
    set_uint32( store, &PKEY_FileAttributes, data.dwFileAttributes );
    set_time( store, &PKEY_ItemDate, data.ftLastWriteTime );
    set_time( store, &PKEY_DateModified, data.ftLastWriteTime );
    set_time( store, &PKEY_DateCreated, data.ftCreationTime );
    set_time( store, &PKEY_DateAccessed, data.ftLastAccessTime );
    if (SUCCEEDED(IInspectable_QueryInterface( item, &IID_IStorageItemProperties, (void **)&properties )))
    {
        if (SUCCEEDED(IStorageItemProperties_get_DisplayType( properties, &string )))
        {
            set_string( store, &PKEY_ItemTypeText, WindowsGetStringRawBuffer( string, NULL ) );
            WindowsDeleteString( string );
        }
        IStorageItemProperties_Release( properties );
    }
    if (!folder.boolVal)
    {
        set_uint64( store, &PKEY_Size, ((UINT64)data.nFileSizeHigh << 32) | data.nFileSizeLow );
        set_string( store, &PKEY_FileExtension, path_extension( path ) );
        set_string( store, &PKEY_ItemType, path_extension( path ) );
        if (SUCCEEDED(IInspectable_QueryInterface( item, &IID_IStorageFile, (void **)&file )))
        {
            if (SUCCEEDED(IStorageFile_get_ContentType( file, &string )))
            {
                const WCHAR *type = WindowsGetStringRawBuffer( string, NULL );

                set_string( store, &PKEY_ContentType, type );
                add_kind( type, store );
                if (!wcsnicmp( type, L"image/", 6 )) add_picture_size( path, store );
                WindowsDeleteString( string );
            }
            IStorageFile_Release( file );
        }
        if (file_is_media( path ))
        {
            add_media_properties( path, store );
            add_display_artist( store );
        }
    }
    free( path );
    *out = store;
    return S_OK;
}

/* the picture in a sound or video file, as the bytes of a picture file */
HRESULT file_get_embedded_picture( const WCHAR *path, IStream **stream )
{
    IPropertyStore *store;
    PROPVARIANT value;
    HRESULT hr;

    *stream = NULL;
    if (FAILED(hr = PSCreateMemoryPropertyStore( &IID_IPropertyStore, (void **)&store ))) return hr;
    add_media_properties( path, store );
    if (SUCCEEDED(hr = IPropertyStore_GetValue( store, &PKEY_ThumbnailStream, &value )))
    {
        if (value.vt == VT_STREAM && value.pStream) IStream_AddRef( (*stream = value.pStream) );
        else hr = HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
        PropVariantClear( &value );
    }
    IPropertyStore_Release( store );
    return hr;
}

/* ---- the names of the properties ---------------------------------------------------------------------- */

static const struct
{
    const WCHAR *name;
    const PROPERTYKEY *key;
} property_names[] =
{
    { L"System.Audio.ChannelCount", &PKEY_Audio_ChannelCount },
    { L"System.Audio.EncodingBitrate", &PKEY_Audio_EncodingBitrate },
    { L"System.Audio.SampleRate", &PKEY_Audio_SampleRate },
    { L"System.Author", &PKEY_Author },
    { L"System.Comment", &PKEY_Comment },
    { L"System.ContentType", &PKEY_ContentType },
    { L"System.DateAccessed", &PKEY_DateAccessed },
    { L"System.DateCreated", &PKEY_DateCreated },
    { L"System.DateModified", &PKEY_DateModified },
    { L"System.FileAttributes", &PKEY_FileAttributes },
    { L"System.FileExtension", &PKEY_FileExtension },
    { L"System.FileName", &PKEY_FileName },
    { L"System.Image.HorizontalSize", &PKEY_Image_HorizontalSize },
    { L"System.Image.VerticalSize", &PKEY_Image_VerticalSize },
    { L"System.IsFolder", &PKEY_IsFolder },
    { L"System.ItemDate", &PKEY_ItemDate },
    { L"System.ItemFolderNameDisplay", &PKEY_ItemFolderNameDisplay },
    { L"System.ItemFolderPathDisplay", &PKEY_ItemFolderPathDisplay },
    { L"System.ItemName", &PKEY_ItemName },
    { L"System.ItemNameDisplay", &PKEY_ItemNameDisplay },
    { L"System.ItemNameDisplayWithoutExtension", &PKEY_ItemNameDisplayWithoutExtension },
    { L"System.ItemPathDisplay", &PKEY_ItemPathDisplay },
    { L"System.ItemType", &PKEY_ItemType },
    { L"System.ItemTypeText", &PKEY_ItemTypeText },
    { L"System.Keywords", &PKEY_Keywords },
    { L"System.Kind", &PKEY_Kind },
    { L"System.Media.Duration", &PKEY_Media_Duration },
    { L"System.Media.Producer", &PKEY_Media_Producer },
    { L"System.Media.Publisher", &PKEY_Media_Publisher },
    { L"System.Media.SubTitle", &PKEY_Media_SubTitle },
    { L"System.Media.Writer", &PKEY_Media_Writer },
    { L"System.Media.Year", &PKEY_Media_Year },
    { L"System.Music.AlbumArtist", &PKEY_Music_AlbumArtist },
    { L"System.Music.AlbumTitle", &PKEY_Music_AlbumTitle },
    { L"System.Music.Artist", &PKEY_Music_Artist },
    { L"System.Music.Composer", &PKEY_Music_Composer },
    { L"System.Music.Conductor", &PKEY_Music_Conductor },
    { L"System.Music.DisplayArtist", &PKEY_Music_DisplayArtist },
    { L"System.Music.Genre", &PKEY_Music_Genre },
    { L"System.Music.TrackNumber", &PKEY_Music_TrackNumber },
    { L"System.ParsingName", &PKEY_ParsingName },
    { L"System.ParsingPath", &PKEY_ParsingPath },
    { L"System.PerceivedType", &PKEY_PerceivedType },
    { L"System.Rating", &PKEY_Rating },
    { L"System.Size", &PKEY_Size },
    { L"System.Title", &PKEY_Title },
    { L"System.Video.EncodingBitrate", &PKEY_Video_EncodingBitrate },
    { L"System.Video.FrameHeight", &PKEY_Video_FrameHeight },
    { L"System.Video.FrameWidth", &PKEY_Video_FrameWidth },
};

/* FALSE when there is no such property; *key is NULL for one of Windows' that is not known here */
static BOOL find_property( const WCHAR *name, const PROPERTYKEY **key, PROPERTYKEY *buffer )
{
    unsigned int i;

    *key = NULL;
    for (i = 0; i < ARRAY_SIZE(property_names); i++)
    {
        if (wcscmp( name, property_names[i].name )) continue;
        *key = property_names[i].key;
        return TRUE;
    }
    if (name[0] == '{' && SUCCEEDED(PSPropertyKeyFromString( name, buffer )))
    {
        *key = buffer;
        return TRUE;
    }
    if (wcsncmp( name, L"System.", 7 )) return FALSE;
    /* Windows has about a thousand names; a caller that asks for one of them goes on without its value, one that asks
     * for a name that Windows does not have would get E_INVALIDARG there */
    FIXME( "unknown property %s.\n", debugstr_w( name ) );
    return TRUE;
}

static HRESULT box_value( IPropertyValueStatics *statics, const PROPVARIANT *value, IInspectable **out )
{
    HSTRING string, *strings;
    DateTime time;
    HRESULT hr;
    ULONG i;

    *out = NULL;
    switch (value->vt)
    {
    case VT_EMPTY:
    case VT_STREAM:
        return S_OK;
    case VT_BOOL:
        return IPropertyValueStatics_CreateBoolean( statics, value->boolVal != VARIANT_FALSE, out );
    case VT_I4:
        return IPropertyValueStatics_CreateInt32( statics, value->lVal, out );
    case VT_UI4:
        return IPropertyValueStatics_CreateUInt32( statics, value->ulVal, out );
    case VT_UI8:
        return IPropertyValueStatics_CreateUInt64( statics, value->uhVal.QuadPart, out );
    case VT_FILETIME:
        time.UniversalTime = ((INT64)value->filetime.dwHighDateTime << 32) | value->filetime.dwLowDateTime;
        return IPropertyValueStatics_CreateDateTime( statics, time, out );
    case VT_LPWSTR:
        if (FAILED(hr = WindowsCreateString( value->pwszVal, wcslen( value->pwszVal ), &string ))) return hr;
        hr = IPropertyValueStatics_CreateString( statics, string, out );
        WindowsDeleteString( string );
        return hr;
    case VT_VECTOR | VT_LPWSTR:
        if (!(strings = calloc( max( 1, value->calpwstr.cElems ), sizeof(*strings) ))) return E_OUTOFMEMORY;
        for (i = 0, hr = S_OK; i < value->calpwstr.cElems && SUCCEEDED(hr); i++)
            hr = WindowsCreateString( value->calpwstr.pElems[i], wcslen( value->calpwstr.pElems[i] ), &strings[i] );
        if (SUCCEEDED(hr)) hr = IPropertyValueStatics_CreateStringArray( statics, value->calpwstr.cElems, strings, out );
        for (i = 0; i < value->calpwstr.cElems; i++) WindowsDeleteString( strings[i] );
        free( strings );
        return hr;
    default:
        FIXME( "type %#x is not converted.\n", value->vt );
        return S_OK;
    }
}

static HRESULT get_factory( const WCHAR *name, REFIID iid, void **out )
{
    HSTRING_HEADER header;
    HSTRING string;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateStringReference( name, wcslen( name ), &header, &string ))) return hr;
    return RoGetActivationFactory( string, iid, out );
}

static HRESULT property_map_create( IMap_HSTRING_IInspectable **out )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.PropertySet";
    HSTRING_HEADER header;
    IInspectable *set;
    HSTRING string;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateStringReference( name, ARRAY_SIZE(name) - 1, &header, &string ))) return hr;
    if (FAILED(hr = RoActivateInstance( string, &set ))) return hr;
    hr = IInspectable_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)out );
    IInspectable_Release( set );
    return hr;
}

static HRESULT map_insert( IMap_HSTRING_IInspectable *map, IPropertyValueStatics *statics, IPropertyStore *store,
                           const WCHAR *name, const PROPERTYKEY *key, BOOL only_present )
{
    IInspectable *boxed = NULL;
    PROPVARIANT value;
    HSTRING string;
    BOOLEAN replaced;
    HRESULT hr = S_OK;

    if (key && SUCCEEDED(IPropertyStore_GetValue( store, key, &value )))
    {
        TRACE( "%s: type %#x%s%s.\n", debugstr_w( name ), value.vt, value.vt == VT_LPWSTR ? ", " : "",
               value.vt == VT_LPWSTR ? debugstr_w( value.pwszVal ) : "" );
        hr = box_value( statics, &value, &boxed );
        PropVariantClear( &value );
    }
    if (FAILED(hr) || (only_present && !boxed)) return hr;
    if (SUCCEEDED(hr = WindowsCreateString( name, wcslen( name ), &string )))
    {
        hr = IMap_HSTRING_IInspectable_Insert( map, string, boxed, &replaced );
        WindowsDeleteString( string );
    }
    if (boxed) IInspectable_Release( boxed );
    return hr;
}

/* S_OK when each of the names is one of a property */
static HRESULT check_names( IVector_HSTRING *names )
{
    const PROPERTYKEY *key;
    PROPERTYKEY buffer;
    UINT32 count, i;
    HSTRING name;
    HRESULT hr;
    BOOL found;

    if (FAILED(hr = IVector_HSTRING_get_Size( names, &count ))) return hr;
    for (i = 0; i < count; i++)
    {
        if (FAILED(hr = IVector_HSTRING_GetAt( names, i, &name ))) return hr;
        found = find_property( WindowsGetStringRawBuffer( name, NULL ), &key, &buffer );
        WindowsDeleteString( name );
        if (!found) return E_INVALIDARG;
    }
    return S_OK;
}

/* object: the item; other: the names as an IVector<String>, or NULL */
static HRESULT retrieve_run( struct storage_call *call, PROPVARIANT *result )
{
    IVector_HSTRING *names = (IVector_HSTRING *)call->other;
    IMap_HSTRING_IInspectable *map = NULL;
    IPropertyValueStatics *statics = NULL;
    IPropertyStore *store = NULL;
    const PROPERTYKEY *key;
    PROPERTYKEY buffer;
    UINT32 count = 0, i;
    HSTRING name;
    HRESULT hr;

    if (names && FAILED(hr = IVector_HSTRING_get_Size( names, &count ))) return hr;
    if (FAILED(hr = item_store_create( call->object, &store ))) return hr;
    if (SUCCEEDED(hr = get_factory( L"Windows.Foundation.PropertyValue", &IID_IPropertyValueStatics, (void **)&statics )))
        hr = property_map_create( &map );
    if (!names)
    {
        for (i = 0; i < ARRAY_SIZE(property_names) && SUCCEEDED(hr); i++)
            hr = map_insert( map, statics, store, property_names[i].name, property_names[i].key, TRUE );
    }
    for (i = 0; i < count && SUCCEEDED(hr); i++)
    {
        if (FAILED(hr = IVector_HSTRING_GetAt( names, i, &name ))) break;
        find_property( WindowsGetStringRawBuffer( name, NULL ), &key, &buffer );
        hr = map_insert( map, statics, store, WindowsGetStringRawBuffer( name, NULL ), key, FALSE );
        WindowsDeleteString( name );
    }
    if (statics) IPropertyValueStatics_Release( statics );
    IPropertyStore_Release( store );
    if (FAILED(hr))
    {
        if (map) IMap_HSTRING_IInspectable_Release( map );
        return hr;
    }
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)map;
    return S_OK;
}

/* ---- the objects: StorageItemContentProperties and the four kinds of properties, one structure -------- */

enum properties_kind { CONTENT, MUSIC, VIDEO, IMAGE, DOCUMENT };

struct file_properties
{
    IStorageItemExtraProperties IStorageItemExtraProperties_iface;  /* also the IUnknown of the object */
    IStorageItemContentProperties IStorageItemContentProperties_iface;
    IMusicProperties IMusicProperties_iface;
    IVideoProperties IVideoProperties_iface;
    IImageProperties IImageProperties_iface;
    IDocumentProperties IDocumentProperties_iface;
    LONG ref;

    enum properties_kind kind;
    IInspectable *item;      /* the storage item */
    IPropertyStore *store;   /* not of CONTENT */
};

static inline struct file_properties *impl_from_IStorageItemExtraProperties( IStorageItemExtraProperties *iface )
{
    return CONTAINING_RECORD( iface, struct file_properties, IStorageItemExtraProperties_iface );
}

static HRESULT WINAPI extra_properties_QueryInterface( IStorageItemExtraProperties *iface, REFIID iid, void **out )
{
    struct file_properties *impl = impl_from_IStorageItemExtraProperties( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IStorageItemExtraProperties ))
        *out = &impl->IStorageItemExtraProperties_iface;
    else if (impl->kind == CONTENT && IsEqualGUID( iid, &IID_IStorageItemContentProperties ))
        *out = &impl->IStorageItemContentProperties_iface;
    else if (impl->kind == MUSIC && IsEqualGUID( iid, &IID_IMusicProperties ))
        *out = &impl->IMusicProperties_iface;
    else if (impl->kind == VIDEO && IsEqualGUID( iid, &IID_IVideoProperties ))
        *out = &impl->IVideoProperties_iface;
    else if (impl->kind == IMAGE && IsEqualGUID( iid, &IID_IImageProperties ))
        *out = &impl->IImageProperties_iface;
    else if (impl->kind == DOCUMENT && IsEqualGUID( iid, &IID_IDocumentProperties ))
        *out = &impl->IDocumentProperties_iface;
    else
    {
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI extra_properties_AddRef( IStorageItemExtraProperties *iface )
{
    return InterlockedIncrement( &impl_from_IStorageItemExtraProperties( iface )->ref );
}

static ULONG WINAPI extra_properties_Release( IStorageItemExtraProperties *iface )
{
    struct file_properties *impl = impl_from_IStorageItemExtraProperties( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->store) IPropertyStore_Release( impl->store );
        IInspectable_Release( impl->item );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI extra_properties_GetIids( IStorageItemExtraProperties *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI extra_properties_GetRuntimeClassName( IStorageItemExtraProperties *iface, HSTRING *class_name )
{
    static const WCHAR *const names[] =
    {
        [CONTENT] = RuntimeClass_Windows_Storage_FileProperties_StorageItemContentProperties,
        [MUSIC] = RuntimeClass_Windows_Storage_FileProperties_MusicProperties,
        [VIDEO] = RuntimeClass_Windows_Storage_FileProperties_VideoProperties,
        [IMAGE] = RuntimeClass_Windows_Storage_FileProperties_ImageProperties,
        [DOCUMENT] = RuntimeClass_Windows_Storage_FileProperties_DocumentProperties,
    };
    const WCHAR *name = names[impl_from_IStorageItemExtraProperties( iface )->kind];

    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI extra_properties_GetTrustLevel( IStorageItemExtraProperties *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

#define START_CALL( create, call, operation )                                                      \
    do                                                                                             \
    {                                                                                              \
        struct storage_call *call_ = (call);                                                       \
        HRESULT hr_;                                                                               \
        if (!call_) return E_OUTOFMEMORY;                                                          \
        hr_ = create( NULL, &call_->IUnknown_iface, storage_call_threaded, operation );            \
        IUnknown_Release( &call_->IUnknown_iface );                                                \
        return hr_;                                                                                \
    } while (0)

static HRESULT WINAPI extra_properties_RetrievePropertiesAsync( IStorageItemExtraProperties *iface,
        IIterable_HSTRING *names, IAsyncOperation_IMap_HSTRING_IInspectable **operation )
{
    struct file_properties *impl = impl_from_IStorageItemExtraProperties( iface );
    IVector_HSTRING *copy = NULL;
    struct storage_call *call;
    HRESULT hr;

    TRACE( "iface %p, names %p, operation %p.\n", iface, names, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (names)
    {
        if (FAILED(hr = vector_hstring_create_copy( names, &copy ))) return hr;
        if (FAILED(hr = check_names( copy )))
        {
            IVector_HSTRING_Release( copy );
            return hr;
        }
    }
    call = storage_call_create( retrieve_run, impl->item, copy, NULL, 0 );
    if (copy) IVector_HSTRING_Release( copy );
    START_CALL( async_operation_property_map_create, call, operation );
}

static HRESULT WINAPI extra_properties_SavePropertiesAsync( IStorageItemExtraProperties *iface,
        IIterable_IKeyValuePair_HSTRING_IInspectable *properties, IAsyncAction **operation )
{
    FIXME( "iface %p, properties %p, operation %p stub!\n", iface, properties, operation );
    if (operation) *operation = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI extra_properties_SavePropertiesAsyncOverloadDefault( IStorageItemExtraProperties *iface,
        IAsyncAction **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    if (operation) *operation = NULL;
    return E_NOTIMPL;
}

static const struct IStorageItemExtraPropertiesVtbl extra_properties_vtbl =
{
    extra_properties_QueryInterface,
    extra_properties_AddRef,
    extra_properties_Release,
    /* IInspectable methods */
    extra_properties_GetIids,
    extra_properties_GetRuntimeClassName,
    extra_properties_GetTrustLevel,
    /* IStorageItemExtraProperties methods */
    extra_properties_RetrievePropertiesAsync,
    extra_properties_SavePropertiesAsync,
    extra_properties_SavePropertiesAsyncOverloadDefault,
};

/* ---- the values of an object ---- */

static HRESULT get_string( struct file_properties *impl, const PROPERTYKEY *key, HSTRING *out )
{
    const WCHAR *string = L"";
    PROPVARIANT value;
    HRESULT hr;

    if (!out) return E_POINTER;
    PropVariantInit( &value );
    IPropertyStore_GetValue( impl->store, key, &value );
    if (value.vt == VT_LPWSTR && value.pwszVal) string = value.pwszVal;
    hr = WindowsCreateString( string, wcslen( string ), out );
    PropVariantClear( &value );
    return hr;
}

static HRESULT put_string( struct file_properties *impl, const PROPERTYKEY *key, HSTRING string )
{
    PROPVARIANT value = {.vt = VT_LPWSTR};

    value.pwszVal = (WCHAR *)WindowsGetStringRawBuffer( string, NULL );
    return IPropertyStore_SetValue( impl->store, key, &value );
}

static UINT32 uint32_value( struct file_properties *impl, const PROPERTYKEY *key )
{
    PROPVARIANT value;
    UINT32 ret;

    PropVariantInit( &value );
    IPropertyStore_GetValue( impl->store, key, &value );
    ret = value.vt == VT_UI4 ? value.ulVal : 0;
    PropVariantClear( &value );
    return ret;
}

static HRESULT get_uint32( struct file_properties *impl, const PROPERTYKEY *key, UINT32 *out )
{
    if (!out) return E_POINTER;
    *out = uint32_value( impl, key );
    return S_OK;
}

static HRESULT put_uint32( struct file_properties *impl, const PROPERTYKEY *key, UINT32 number )
{
    PROPVARIANT value = {.vt = VT_UI4, .ulVal = number};
    return IPropertyStore_SetValue( impl->store, key, &value );
}

static HRESULT get_duration( struct file_properties *impl, TimeSpan *out )
{
    PROPVARIANT value;

    if (!out) return E_POINTER;
    PropVariantInit( &value );
    IPropertyStore_GetValue( impl->store, &PKEY_Media_Duration, &value );
    out->Duration = value.vt == VT_UI8 ? value.uhVal.QuadPart : 0;
    PropVariantClear( &value );
    return S_OK;
}

static HRESULT get_strings( struct file_properties *impl, const PROPERTYKEY *key, IVector_HSTRING **out )
{
    IVector_HSTRING *vector;
    PROPVARIANT value;
    HSTRING string;
    HRESULT hr;
    ULONG i;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = vector_hstring_create( &vector ))) return hr;
    PropVariantInit( &value );
    if (key) IPropertyStore_GetValue( impl->store, key, &value );
    if (value.vt == (VT_VECTOR | VT_LPWSTR))
    {
        for (i = 0; i < value.calpwstr.cElems && SUCCEEDED(hr); i++)
        {
            const WCHAR *text = value.calpwstr.pElems[i];

            if (FAILED(hr = WindowsCreateString( text, wcslen( text ), &string ))) break;
            hr = IVector_HSTRING_Append( vector, string );
            WindowsDeleteString( string );
        }
    }
    PropVariantClear( &value );
    if (FAILED(hr)) IVector_HSTRING_Release( vector );
    else *out = vector;
    return hr;
}

/* pfx##_impl gives the structure: the name of an interface is a macro and cannot be pasted in a nested one */
#define GET_STRING( pfx, type, name, key )                                                         \
    static HRESULT WINAPI pfx##_get_##name( type *iface, HSTRING *value )                          \
    {                                                                                              \
        return get_string( pfx##_impl( iface ), &key, value );                                     \
    }
#define GETPUT_STRING( pfx, type, name, key )                                                      \
    GET_STRING( pfx, type, name, key )                                                             \
    static HRESULT WINAPI pfx##_put_##name( type *iface, HSTRING value )                           \
    {                                                                                              \
        return put_string( pfx##_impl( iface ), &key, value );                                     \
    }
#define GET_UINT32( pfx, type, name, key )                                                         \
    static HRESULT WINAPI pfx##_get_##name( type *iface, UINT32 *value )                           \
    {                                                                                              \
        return get_uint32( pfx##_impl( iface ), &key, value );                                     \
    }
#define GETPUT_UINT32( pfx, type, name, key )                                                      \
    GET_UINT32( pfx, type, name, key )                                                             \
    static HRESULT WINAPI pfx##_put_##name( type *iface, UINT32 value )                            \
    {                                                                                              \
        return put_uint32( pfx##_impl( iface ), &key, value );                                     \
    }
#define GET_STRINGS( pfx, type, name, key )                                                        \
    static HRESULT WINAPI pfx##_get_##name( type *iface, IVector_HSTRING **value )                 \
    {                                                                                              \
        return get_strings( pfx##_impl( iface ), key, value );                                     \
    }
#define GET_DURATION( pfx, type )                                                                  \
    static HRESULT WINAPI pfx##_get_Duration( type *iface, TimeSpan *value )                       \
    {                                                                                              \
        return get_duration( pfx##_impl( iface ), value );                                         \
    }
/* a place on the earth: nothing here reads one */
#define GET_NO_REFERENCE( pfx, type, name )                                                        \
    static HRESULT WINAPI pfx##_get_##name( type *iface, IReference_DOUBLE **value )               \
    {                                                                                              \
        if (!value) return E_POINTER;                                                              \
        *value = NULL;                                                                             \
        return S_OK;                                                                               \
    }

/* MusicProperties */

DEFINE_IINSPECTABLE( music_properties, IMusicProperties, struct file_properties, IStorageItemExtraProperties_iface )
static struct file_properties *music_properties_impl( IMusicProperties *iface ) { return impl_from_IMusicProperties( iface ); }

GETPUT_STRING( music_properties, IMusicProperties, Album, PKEY_Music_AlbumTitle )
GETPUT_STRING( music_properties, IMusicProperties, Artist, PKEY_Music_DisplayArtist )
GET_STRINGS( music_properties, IMusicProperties, Genre, &PKEY_Music_Genre )
GETPUT_UINT32( music_properties, IMusicProperties, TrackNumber, PKEY_Music_TrackNumber )
GETPUT_STRING( music_properties, IMusicProperties, Title, PKEY_Title )
GETPUT_UINT32( music_properties, IMusicProperties, Rating, PKEY_Rating )
GET_DURATION( music_properties, IMusicProperties )
GET_UINT32( music_properties, IMusicProperties, Bitrate, PKEY_Audio_EncodingBitrate )
GETPUT_STRING( music_properties, IMusicProperties, AlbumArtist, PKEY_Music_AlbumArtist )
GET_STRINGS( music_properties, IMusicProperties, Composers, &PKEY_Music_Composer )
GET_STRINGS( music_properties, IMusicProperties, Conductors, &PKEY_Music_Conductor )
GETPUT_STRING( music_properties, IMusicProperties, Subtitle, PKEY_Media_SubTitle )
GET_STRINGS( music_properties, IMusicProperties, Producers, &PKEY_Media_Producer )
GETPUT_STRING( music_properties, IMusicProperties, Publisher, PKEY_Media_Publisher )
GET_STRINGS( music_properties, IMusicProperties, Writers, &PKEY_Media_Writer )
GETPUT_UINT32( music_properties, IMusicProperties, Year, PKEY_Media_Year )

static const struct IMusicPropertiesVtbl music_properties_vtbl =
{
    music_properties_QueryInterface,
    music_properties_AddRef,
    music_properties_Release,
    /* IInspectable methods */
    music_properties_GetIids,
    music_properties_GetRuntimeClassName,
    music_properties_GetTrustLevel,
    /* IMusicProperties methods */
    music_properties_get_Album,
    music_properties_put_Album,
    music_properties_get_Artist,
    music_properties_put_Artist,
    music_properties_get_Genre,
    music_properties_get_TrackNumber,
    music_properties_put_TrackNumber,
    music_properties_get_Title,
    music_properties_put_Title,
    music_properties_get_Rating,
    music_properties_put_Rating,
    music_properties_get_Duration,
    music_properties_get_Bitrate,
    music_properties_get_AlbumArtist,
    music_properties_put_AlbumArtist,
    music_properties_get_Composers,
    music_properties_get_Conductors,
    music_properties_get_Subtitle,
    music_properties_put_Subtitle,
    music_properties_get_Producers,
    music_properties_get_Publisher,
    music_properties_put_Publisher,
    music_properties_get_Writers,
    music_properties_get_Year,
    music_properties_put_Year,
};

/* VideoProperties */

DEFINE_IINSPECTABLE( video_properties, IVideoProperties, struct file_properties, IStorageItemExtraProperties_iface )
static struct file_properties *video_properties_impl( IVideoProperties *iface ) { return impl_from_IVideoProperties( iface ); }

GETPUT_UINT32( video_properties, IVideoProperties, Rating, PKEY_Rating )
GET_STRINGS( video_properties, IVideoProperties, Keywords, &PKEY_Keywords )
GET_UINT32( video_properties, IVideoProperties, Width, PKEY_Video_FrameWidth )
GET_UINT32( video_properties, IVideoProperties, Height, PKEY_Video_FrameHeight )
GET_DURATION( video_properties, IVideoProperties )
GET_NO_REFERENCE( video_properties, IVideoProperties, Latitude )
GET_NO_REFERENCE( video_properties, IVideoProperties, Longitude )
GETPUT_STRING( video_properties, IVideoProperties, Title, PKEY_Title )
GETPUT_STRING( video_properties, IVideoProperties, Subtitle, PKEY_Media_SubTitle )
GET_STRINGS( video_properties, IVideoProperties, Producers, &PKEY_Media_Producer )
GETPUT_STRING( video_properties, IVideoProperties, Publisher, PKEY_Media_Publisher )
GET_STRINGS( video_properties, IVideoProperties, Writers, &PKEY_Media_Writer )
GETPUT_UINT32( video_properties, IVideoProperties, Year, PKEY_Media_Year )
GET_UINT32( video_properties, IVideoProperties, Bitrate, PKEY_Video_EncodingBitrate )
GET_STRINGS( video_properties, IVideoProperties, Directors, NULL )

static HRESULT WINAPI video_properties_get_Orientation( IVideoProperties *iface, VideoOrientation *value )
{
    if (!value) return E_POINTER;
    *value = VideoOrientation_Normal;
    return S_OK;
}

static const struct IVideoPropertiesVtbl video_properties_vtbl =
{
    video_properties_QueryInterface,
    video_properties_AddRef,
    video_properties_Release,
    /* IInspectable methods */
    video_properties_GetIids,
    video_properties_GetRuntimeClassName,
    video_properties_GetTrustLevel,
    /* IVideoProperties methods */
    video_properties_get_Rating,
    video_properties_put_Rating,
    video_properties_get_Keywords,
    video_properties_get_Width,
    video_properties_get_Height,
    video_properties_get_Duration,
    video_properties_get_Latitude,
    video_properties_get_Longitude,
    video_properties_get_Title,
    video_properties_put_Title,
    video_properties_get_Subtitle,
    video_properties_put_Subtitle,
    video_properties_get_Producers,
    video_properties_get_Publisher,
    video_properties_put_Publisher,
    video_properties_get_Writers,
    video_properties_get_Year,
    video_properties_put_Year,
    video_properties_get_Bitrate,
    video_properties_get_Directors,
    video_properties_get_Orientation,
};

/* ImageProperties */

DEFINE_IINSPECTABLE( image_properties, IImageProperties, struct file_properties, IStorageItemExtraProperties_iface )
static struct file_properties *image_properties_impl( IImageProperties *iface ) { return impl_from_IImageProperties( iface ); }

GETPUT_UINT32( image_properties, IImageProperties, Rating, PKEY_Rating )
GET_STRINGS( image_properties, IImageProperties, Keywords, &PKEY_Keywords )
GET_UINT32( image_properties, IImageProperties, Width, PKEY_Image_HorizontalSize )
GET_UINT32( image_properties, IImageProperties, Height, PKEY_Image_VerticalSize )
GETPUT_STRING( image_properties, IImageProperties, Title, PKEY_Title )
GET_NO_REFERENCE( image_properties, IImageProperties, Latitude )
GET_NO_REFERENCE( image_properties, IImageProperties, Longitude )
GETPUT_STRING( image_properties, IImageProperties, CameraManufacturer, PKEY_Photo_CameraManufacturer )
GETPUT_STRING( image_properties, IImageProperties, CameraModel, PKEY_Photo_CameraModel )

/* the time in a photograph is not read; without one it is 0 */
static HRESULT WINAPI image_properties_get_DateTaken( IImageProperties *iface, DateTime *value )
{
    struct file_properties *impl = impl_from_IImageProperties( iface );
    PROPVARIANT time;

    if (!value) return E_POINTER;
    PropVariantInit( &time );
    IPropertyStore_GetValue( impl->store, &PKEY_Photo_DateTaken, &time );
    value->UniversalTime = time.vt != VT_FILETIME ? 0 :
        ((INT64)time.filetime.dwHighDateTime << 32) | time.filetime.dwLowDateTime;
    PropVariantClear( &time );
    return S_OK;
}

static HRESULT WINAPI image_properties_put_DateTaken( IImageProperties *iface, DateTime value )
{
    PROPVARIANT time = {.vt = VT_FILETIME};

    time.filetime.dwLowDateTime = (DWORD)value.UniversalTime;
    time.filetime.dwHighDateTime = value.UniversalTime >> 32;
    return IPropertyStore_SetValue( impl_from_IImageProperties( iface )->store, &PKEY_Photo_DateTaken, &time );
}

static HRESULT WINAPI image_properties_get_Orientation( IImageProperties *iface, PhotoOrientation *value )
{
    if (!value) return E_POINTER;
    *value = PhotoOrientation_Unspecified;
    return S_OK;
}

static HRESULT WINAPI image_properties_get_PeopleNames( IImageProperties *iface, IVectorView_HSTRING **value )
{
    IVector_HSTRING *vector;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = vector_hstring_create( &vector ))) return hr;
    hr = IVector_HSTRING_GetView( vector, value );
    IVector_HSTRING_Release( vector );
    return hr;
}

static const struct IImagePropertiesVtbl image_properties_vtbl =
{
    image_properties_QueryInterface,
    image_properties_AddRef,
    image_properties_Release,
    /* IInspectable methods */
    image_properties_GetIids,
    image_properties_GetRuntimeClassName,
    image_properties_GetTrustLevel,
    /* IImageProperties methods */
    image_properties_get_Rating,
    image_properties_put_Rating,
    image_properties_get_Keywords,
    image_properties_get_DateTaken,
    image_properties_put_DateTaken,
    image_properties_get_Width,
    image_properties_get_Height,
    image_properties_get_Title,
    image_properties_put_Title,
    image_properties_get_Latitude,
    image_properties_get_Longitude,
    image_properties_get_CameraManufacturer,
    image_properties_put_CameraManufacturer,
    image_properties_get_CameraModel,
    image_properties_put_CameraModel,
    image_properties_get_Orientation,
    image_properties_get_PeopleNames,
};

/* DocumentProperties */

DEFINE_IINSPECTABLE( document_properties, IDocumentProperties, struct file_properties, IStorageItemExtraProperties_iface )
static struct file_properties *document_properties_impl( IDocumentProperties *iface ) { return impl_from_IDocumentProperties( iface ); }

GET_STRINGS( document_properties, IDocumentProperties, Author, &PKEY_Author )
GETPUT_STRING( document_properties, IDocumentProperties, Title, PKEY_Title )
GET_STRINGS( document_properties, IDocumentProperties, Keywords, &PKEY_Keywords )
GETPUT_STRING( document_properties, IDocumentProperties, Comment, PKEY_Comment )

static const struct IDocumentPropertiesVtbl document_properties_vtbl =
{
    document_properties_QueryInterface,
    document_properties_AddRef,
    document_properties_Release,
    /* IInspectable methods */
    document_properties_GetIids,
    document_properties_GetRuntimeClassName,
    document_properties_GetTrustLevel,
    /* IDocumentProperties methods */
    document_properties_get_Author,
    document_properties_get_Title,
    document_properties_put_Title,
    document_properties_get_Keywords,
    document_properties_get_Comment,
    document_properties_put_Comment,
};

/* StorageItemContentProperties */

static const struct IStorageItemContentPropertiesVtbl content_properties_vtbl;

static struct file_properties *file_properties_alloc( IInspectable *item, enum properties_kind kind )
{
    struct file_properties *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IStorageItemExtraProperties_iface.lpVtbl = &extra_properties_vtbl;
    impl->IStorageItemContentProperties_iface.lpVtbl = &content_properties_vtbl;
    impl->IMusicProperties_iface.lpVtbl = &music_properties_vtbl;
    impl->IVideoProperties_iface.lpVtbl = &video_properties_vtbl;
    impl->IImageProperties_iface.lpVtbl = &image_properties_vtbl;
    impl->IDocumentProperties_iface.lpVtbl = &document_properties_vtbl;
    impl->ref = 1;
    impl->kind = kind;
    IInspectable_AddRef( (impl->item = item) );
    return impl;
}

/* object: the item; option: the kind */
static HRESULT properties_run( struct storage_call *call, PROPVARIANT *result )
{
    struct file_properties *impl;
    HRESULT hr;

    if (!(impl = file_properties_alloc( call->object, call->option ))) return E_OUTOFMEMORY;
    if (FAILED(hr = item_store_create( call->object, &impl->store )))
    {
        IStorageItemExtraProperties_Release( &impl->IStorageItemExtraProperties_iface );
        return hr;
    }
    /* the default interface of the class */
    result->vt = VT_UNKNOWN;
    switch (impl->kind)
    {
    case MUSIC: result->punkVal = (IUnknown *)&impl->IMusicProperties_iface; break;
    case VIDEO: result->punkVal = (IUnknown *)&impl->IVideoProperties_iface; break;
    case IMAGE: result->punkVal = (IUnknown *)&impl->IImageProperties_iface; break;
    default:    result->punkVal = (IUnknown *)&impl->IDocumentProperties_iface; break;
    }
    return S_OK;
}

DEFINE_IINSPECTABLE( content_properties, IStorageItemContentProperties, struct file_properties, IStorageItemExtraProperties_iface )

#define GET_PROPERTIES_ASYNC( name, create, kind )                                                 \
    static HRESULT WINAPI content_properties_Get##name##Async( IStorageItemContentProperties *iface, \
            IAsyncOperation_##name **operation )                                                   \
    {                                                                                              \
        struct file_properties *impl = impl_from_IStorageItemContentProperties( iface );           \
        TRACE( "iface %p, operation %p.\n", iface, operation );                                    \
        if (!operation) return E_POINTER;                                                          \
        *operation = NULL;                                                                         \
        START_CALL( create, storage_call_create( properties_run, impl->item, NULL, NULL, kind ), operation ); \
    }

GET_PROPERTIES_ASYNC( MusicProperties, async_operation_music_properties_create, MUSIC )
GET_PROPERTIES_ASYNC( VideoProperties, async_operation_video_properties_create, VIDEO )
GET_PROPERTIES_ASYNC( ImageProperties, async_operation_image_properties_create, IMAGE )
GET_PROPERTIES_ASYNC( DocumentProperties, async_operation_document_properties_create, DOCUMENT )

static const struct IStorageItemContentPropertiesVtbl content_properties_vtbl =
{
    content_properties_QueryInterface,
    content_properties_AddRef,
    content_properties_Release,
    /* IInspectable methods */
    content_properties_GetIids,
    content_properties_GetRuntimeClassName,
    content_properties_GetTrustLevel,
    /* IStorageItemContentProperties methods */
    content_properties_GetMusicPropertiesAsync,
    content_properties_GetVideoPropertiesAsync,
    content_properties_GetImagePropertiesAsync,
    content_properties_GetDocumentPropertiesAsync,
};

/* StorageItemContentProperties of a storage item */
HRESULT content_properties_create( IInspectable *item, IInspectable **out )
{
    struct file_properties *impl;

    if (!(impl = file_properties_alloc( item, CONTENT ))) return E_OUTOFMEMORY;
    *out = (IInspectable *)&impl->IStorageItemContentProperties_iface;
    return S_OK;
}
