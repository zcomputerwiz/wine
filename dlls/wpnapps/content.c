/*
 * What a toast's XML says: the texts and the picture that the shell gets
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <objbase.h>
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#include <appmodel.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wincodec.h>

#include "private.h"

#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(wpnapps);

/* adds as much of str as fits below max characters */
static void append( WCHAR *dst, UINT32 max, const WCHAR *str )
{
    UINT32 len = wcslen( dst ), more = wcslen( str );

    if (more > max - len) more = max - len;
    /* not half a surrogate pair */
    if (more && str[more] && str[more - 1] >= 0xd800 && str[more - 1] < 0xdc00) more--;
    memcpy( dst + len, str, more * sizeof(WCHAR) );
    dst[len + more] = 0;
}

static WCHAR *get_attribute( IXmlReader *reader, const WCHAR *name )
{
    const WCHAR *value;
    WCHAR *copy = NULL;

    if (IXmlReader_MoveToAttributeByName( reader, name, NULL ) == S_OK && SUCCEEDED(IXmlReader_GetValue( reader, &value, NULL )))
        copy = wcsdup( value );
    IXmlReader_MoveToElement( reader );
    return copy;
}

/* The first binding's texts: the first is the title, the others are lines of the text; the two templates with one text have
 * no title. Texts beside the content (placement) and those of buttons and boxes (outside of the binding) are left out. */
static HRESULT read_content( IXmlReader *reader, struct toast_content *content, WCHAR **picture )
{
    static const WCHAR *path[] = { L"toast", L"visual", L"binding" };
    unsigned int depth = 0, match = 0, texts = 0;   /* match: how many of path lead here */
    BOOL logo = FALSE, in_text = FALSE, untitled = FALSE, done = FALSE;
    const WCHAR *name, *value;
    WCHAR *attribute;
    XmlNodeType type;
    HRESULT hr;

    while (!done && (hr = IXmlReader_Read( reader, &type )) == S_OK)
    {
        switch (type)
        {
        case XmlNodeType_Element:
        {
            BOOL empty = IXmlReader_IsEmptyElement( reader ), matched;

            if (FAILED(hr = IXmlReader_GetLocalName( reader, &name, NULL ))) return hr;
            matched = depth == match && match < ARRAY_SIZE(path) && !wcscmp( name, path[match] );
            if (matched && match == 2 && (attribute = get_attribute( reader, L"template" )))
            {
                untitled = !wcsicmp( attribute, L"ToastText01" ) || !wcsicmp( attribute, L"ToastImageAndText01" );
                free( attribute );
            }
            /* a group's texts are deeper than the binding's own */
            if (match == ARRAY_SIZE(path) && !wcscmp( name, L"text" ))
            {
                attribute = get_attribute( reader, L"placement" );
                if (!attribute && !empty)
                {
                    in_text = TRUE;
                    if (texts++ > !untitled) append( content->text, TOAST_TEXT_MAX, L"\n" );
                }
                free( attribute );
            }
            if (match == ARRAY_SIZE(path) && !wcscmp( name, L"image" ))
            {
                BOOL is_logo;

                attribute = get_attribute( reader, L"placement" );
                is_logo = attribute && !wcsicmp( attribute, L"appLogoOverride" );
                free( attribute );
                /* there is room for one: the logo, if the toast has one, or else the first */
                if ((!*picture || (is_logo && !logo)) && (attribute = get_attribute( reader, L"src" )))
                {
                    free( *picture );
                    *picture = attribute;
                    logo = is_logo;
                }
            }
            if (empty) break;
            depth++;
            if (matched) match++;
            break;
        }
        case XmlNodeType_Text:
        case XmlNodeType_CDATA:
        case XmlNodeType_Whitespace:
            if (!in_text) break;
            if (FAILED(hr = IXmlReader_GetValue( reader, &value, NULL ))) return hr;
            if (texts == 1 && !untitled) append( content->title, TOAST_TITLE_MAX, value );
            else append( content->text, TOAST_TEXT_MAX, value );
            break;
        case XmlNodeType_EndElement:
            in_text = FALSE;
            if (match == ARRAY_SIZE(path) && depth == match) done = TRUE;
            depth--;
            if (match > depth) match = depth;
            break;
        default:
            break;
        }
    }
    return done || hr == S_FALSE ? S_OK : hr;
}

static HRESULT read_xml( const WCHAR *xml, struct toast_content *content, WCHAR **picture )
{
    IXmlReader *reader = NULL;
    IStream *stream;
    const WCHAR *end;
    char *utf8;
    HRESULT hr;
    int size;

    /* a declaration would name the encoding of a file */
    if (!wcsncmp( xml, L"<?xml", 5 ) && (end = wcsstr( xml, L"?>" ))) xml = end + 2;
    if (!(size = WideCharToMultiByte( CP_UTF8, 0, xml, -1, NULL, 0, NULL, NULL )) || !(utf8 = malloc( size ))) return E_OUTOFMEMORY;
    WideCharToMultiByte( CP_UTF8, 0, xml, -1, utf8, size, NULL, NULL );
    stream = SHCreateMemStream( (const BYTE *)utf8, size - 1 );
    free( utf8 );
    if (!stream) return E_OUTOFMEMORY;
    if (SUCCEEDED(hr = CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL )) &&
        SUCCEEDED(hr = IXmlReader_SetProperty( reader, XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit )) &&
        SUCCEEDED(hr = IXmlReader_SetInput( reader, (IUnknown *)stream )))
        hr = read_content( reader, content, picture );
    if (reader) IXmlReader_Release( reader );
    IStream_Release( stream );
    return hr;
}

/* The file of a picture: for an application in its package or its data, never elsewhere and never from the web; for a desktop
 * program any file it can read itself. */
static WCHAR *picture_path( const WCHAR *src )
{
    static HRESULT (WINAPI *resolve)( const WCHAR *, WCHAR *, UINT32 );
    WCHAR path[MAX_PATH * 2];
    DWORD size = ARRAY_SIZE(path);
    UINT32 length = 0;
    HMODULE module;

    if (GetCurrentPackageFullName( &length, NULL ) != APPMODEL_ERROR_NO_PACKAGE)
    {
        if (wcschr( src, ':' ) && wcsnicmp( src, L"ms-appx:", 8 ) && wcsnicmp( src, L"ms-appdata:", 11 )) return NULL;
        if (!resolve && (module = LoadLibraryExW( L"windows.storage.dll", 0, LOAD_LIBRARY_SEARCH_SYSTEM32 )))
            resolve = (void *)GetProcAddress( module, "WexResolveApplicationUri" );
        if (wcschr( src, ':' )) return resolve && SUCCEEDED(resolve( src, path, ARRAY_SIZE(path) )) ? wcsdup( path ) : NULL;
        /* relative to the package */
        {
            WCHAR uri[1024];

            if (swprintf( uri, ARRAY_SIZE(uri), L"ms-appx:///%s", src ) < 0) return NULL;
            return resolve && SUCCEEDED(resolve( uri, path, ARRAY_SIZE(path) )) ? wcsdup( path ) : NULL;
        }
    }
    if (!wcsnicmp( src, L"file:", 5 )) return SUCCEEDED(PathCreateFromUrlW( src, path, &size, 0 )) ? wcsdup( path ) : NULL;
    if (src[0] && src[1] == ':' && src[2] == '\\') return wcsdup( src );
    return NULL;
}

/* the pixels, at most TOAST_PICTURE_MAX each way */
static HRESULT load_picture( const WCHAR *path, struct toast_content *content )
{
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    IWICBitmapScaler *scaler = NULL;
    IWICImagingFactory *factory;
    IWICBitmapSource *source;
    UINT width, height, max;
    BYTE *pixels = NULL;
    HRESULT hr;

    if (FAILED(hr = CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                      (void **)&factory ))) return hr;
    if (FAILED(hr = IWICImagingFactory_CreateDecoderFromFilename( factory, path, NULL, GENERIC_READ,
                                                                  WICDecodeMetadataCacheOnDemand, &decoder ))) goto done;
    if (FAILED(hr = IWICBitmapDecoder_GetFrame( decoder, 0, &frame ))) goto done;
    source = (IWICBitmapSource *)frame;
    if (FAILED(hr = IWICBitmapSource_GetSize( source, &width, &height ))) goto done;
    if (!width || !height)
    {
        hr = E_INVALIDARG;
        goto done;
    }
    if ((max = max( width, height )) > TOAST_PICTURE_MAX)
    {
        width = max( 1, MulDiv( width, TOAST_PICTURE_MAX, max ) );
        height = max( 1, MulDiv( height, TOAST_PICTURE_MAX, max ) );
        if (FAILED(hr = IWICImagingFactory_CreateBitmapScaler( factory, &scaler )) ||
            FAILED(hr = IWICBitmapScaler_Initialize( scaler, source, width, height, WICBitmapInterpolationModeFant ))) goto done;
        source = (IWICBitmapSource *)scaler;
    }
    if (FAILED(hr = IWICImagingFactory_CreateFormatConverter( factory, &converter )) ||
        FAILED(hr = IWICFormatConverter_Initialize( converter, source, &GUID_WICPixelFormat32bppPBGRA,
                                                    WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom ))) goto done;
    if (!(pixels = malloc( width * height * 4 ))) hr = E_OUTOFMEMORY;
    else if (SUCCEEDED(hr = IWICFormatConverter_CopyPixels( converter, NULL, width * 4, width * height * 4, pixels )))
    {
        content->picture = pixels;
        content->picture_width = width;
        content->picture_height = height;
        pixels = NULL;
    }
done:
    free( pixels );
    if (converter) IWICFormatConverter_Release( converter );
    if (scaler) IWICBitmapScaler_Release( scaler );
    if (frame) IWICBitmapFrameDecode_Release( frame );
    if (decoder) IWICBitmapDecoder_Release( decoder );
    IWICImagingFactory_Release( factory );
    return hr;
}

HRESULT toast_read_content( const WCHAR *xml, struct toast_content *content )
{
    WCHAR *picture = NULL, *path;
    HRESULT hr;

    memset( content, 0, sizeof(*content) );
    hr = read_xml( xml, content, &picture );
    if (SUCCEEDED(hr) && picture && picture[0])
    {
        /* a toast without its picture is still one */
        if (!(path = picture_path( picture ))) WARN( "the picture %s is left out\n", debugstr_w( picture ) );
        else
        {
            HRESULT loaded = load_picture( path, content );
            if (FAILED(loaded)) WARN( "the picture %s cannot be read, hr %#lx\n", debugstr_w( path ), loaded );
        }
        free( path );
    }
    free( picture );
    return hr;
}
