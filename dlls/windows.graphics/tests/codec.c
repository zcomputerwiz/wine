/*
 * Windows.Graphics.Imaging decoder, encoder and transform tests
 *
 * Copyright (C) 2026 WineExplorer contributors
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
#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winstring.h"
#include "inspectable.h"
#include "roapi.h"
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"
#include "wincodec.h"
#include "shcore.h"
#define WIDL_using_Windows_Graphics_Imaging
#include "windows.graphics.imaging.h"
#include "wine/test.h"

/* imaging.c defines the WIC and imaging GUIDs (initguid.h); these two are this file's own */
static const GUID iid_async_info = {0x00000036,0x0000,0x0000,{0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};
static const GUID iid_random_access_stream = {0x905a0fe1,0xbc53,0x11df,{0x8c,0x49,0x00,0x1e,0x4f,0xc6,0x86,0xda}};

static IWICImagingFactory *wic;

static HSTRING string( const WCHAR *str )
{
    HSTRING hstr;
    HRESULT hr = WindowsCreateString( str, wcslen( str ), &hstr );
    ok( hr == S_OK, "WindowsCreateString returned %#lx.\n", hr );
    return hstr;
}

static void *activation_factory( const WCHAR *name, const GUID *iid )
{
    HSTRING class_name = string( name );
    void *factory = NULL;
    HRESULT hr;

    hr = RoGetActivationFactory( class_name, iid, &factory );
    WindowsDeleteString( class_name );
    ok( hr == S_OK, "%s: RoGetActivationFactory returned %#lx.\n", debugstr_w( name ), hr );
    return factory;
}

static IInspectable *activate( const WCHAR *name )
{
    HSTRING class_name = string( name );
    IInspectable *object = NULL;
    HRESULT hr;

    hr = RoActivateInstance( class_name, &object );
    WindowsDeleteString( class_name );
    ok( hr == S_OK, "%s: RoActivateInstance returned %#lx.\n", debugstr_w( name ), hr );
    return object;
}

/* waits for an operation or action; returns its error code */
#define wait_async( a, b ) _wait_async( __LINE__, a, b )
static HRESULT _wait_async( unsigned int line, void *operation, AsyncStatus expect )
{
    DWORD start = GetTickCount();
    AsyncStatus status;
    IAsyncInfo *info;
    HRESULT hr, code;

    hr = IUnknown_QueryInterface( (IUnknown *)operation, &iid_async_info, (void **)&info );
    ok_(__FILE__, line)( hr == S_OK, "QueryInterface IAsyncInfo returned %#lx.\n", hr );
    if (hr != S_OK) return hr;
    for (;;)
    {
        hr = IAsyncInfo_get_Status( info, &status );
        ok_(__FILE__, line)( hr == S_OK, "get_Status returned %#lx.\n", hr );
        if (status != Started || GetTickCount() - start > 10000) break;
        Sleep( 10 );
    }
    ok_(__FILE__, line)( status == expect, "got status %d, expected %d.\n", status, expect );
    hr = IAsyncInfo_get_ErrorCode( info, &code );
    ok_(__FILE__, line)( hr == S_OK, "get_ErrorCode returned %#lx.\n", hr );
    IAsyncInfo_Release( info );
    return code;
}

static IRandomAccessStream *create_stream(void)
{
    IRandomAccessStream *stream = NULL;
    IInspectable *object;
    HRESULT hr;

    object = activate( L"Windows.Storage.Streams.InMemoryRandomAccessStream" );
    if (!object) return NULL;
    hr = IInspectable_QueryInterface( object, &iid_random_access_stream, (void **)&stream );
    ok( hr == S_OK, "QueryInterface IRandomAccessStream returned %#lx.\n", hr );
    IInspectable_Release( object );
    return stream;
}

static IStream *istream( IRandomAccessStream *stream )
{
    IStream *wrapper = NULL;
    HRESULT hr;

    hr = CreateStreamOverRandomAccessStream( (IUnknown *)stream, &IID_IStream, (void **)&wrapper );
    ok( hr == S_OK, "CreateStreamOverRandomAccessStream returned %#lx.\n", hr );
    return wrapper;
}

static void rewind_stream( IRandomAccessStream *stream )
{
    HRESULT hr = IRandomAccessStream_Seek( stream, 0 );
    ok( hr == S_OK, "Seek returned %#lx.\n", hr );
}

/* writes one frame with WIC, the way any program would make the file */
static void write_image( IRandomAccessStream *stream, const GUID *container, const WICPixelFormatGUID *format,
                         UINT width, UINT height, UINT stride, const BYTE *pixels )
{
    IWICBitmapFrameEncode *frame;
    IWICBitmapEncoder *encoder;
    WICPixelFormatGUID actual = *format;
    IStream *wrapper = istream( stream );
    HRESULT hr;

    hr = IWICImagingFactory_CreateEncoder( wic, container, NULL, &encoder );
    ok( hr == S_OK, "CreateEncoder returned %#lx.\n", hr );
    hr = IWICBitmapEncoder_Initialize( encoder, wrapper, WICBitmapEncoderNoCache );
    ok( hr == S_OK, "Initialize returned %#lx.\n", hr );
    hr = IWICBitmapEncoder_CreateNewFrame( encoder, &frame, NULL );
    ok( hr == S_OK, "CreateNewFrame returned %#lx.\n", hr );
    hr = IWICBitmapFrameEncode_Initialize( frame, NULL );
    ok( hr == S_OK, "Initialize returned %#lx.\n", hr );
    hr = IWICBitmapFrameEncode_SetSize( frame, width, height );
    ok( hr == S_OK, "SetSize returned %#lx.\n", hr );
    hr = IWICBitmapFrameEncode_SetPixelFormat( frame, &actual );
    ok( hr == S_OK, "SetPixelFormat returned %#lx.\n", hr );
    ok( IsEqualGUID( &actual, format ), "got format %s.\n", debugstr_guid( &actual ) );
    hr = IWICBitmapFrameEncode_WritePixels( frame, height, stride, stride * height, (BYTE *)pixels );
    ok( hr == S_OK, "WritePixels returned %#lx.\n", hr );
    hr = IWICBitmapFrameEncode_Commit( frame );
    ok( hr == S_OK, "Commit returned %#lx.\n", hr );
    hr = IWICBitmapEncoder_Commit( encoder );
    ok( hr == S_OK, "Commit returned %#lx.\n", hr );
    IWICBitmapFrameEncode_Release( frame );
    IWICBitmapEncoder_Release( encoder );
    IStream_Release( wrapper );
    rewind_stream( stream );
}

/* reads the first frame back with WIC as 32bppBGRA */
static void read_image( IRandomAccessStream *stream, const GUID *container, UINT *width, UINT *height,
                        WICPixelFormatGUID *format, BYTE *pixels, UINT size )
{
    IWICFormatConverter *converter;
    IWICBitmapFrameDecode *frame;
    IWICBitmapDecoder *decoder;
    IStream *wrapper;
    GUID actual;
    HRESULT hr;

    rewind_stream( stream );
    wrapper = istream( stream );
    hr = IWICImagingFactory_CreateDecoderFromStream( wic, wrapper, NULL, WICDecodeMetadataCacheOnDemand, &decoder );
    ok( hr == S_OK, "CreateDecoderFromStream returned %#lx.\n", hr );
    if (hr != S_OK)
    {
        IStream_Release( wrapper );
        *width = *height = 0;
        return;
    }
    hr = IWICBitmapDecoder_GetContainerFormat( decoder, &actual );
    ok( hr == S_OK, "GetContainerFormat returned %#lx.\n", hr );
    ok( IsEqualGUID( &actual, container ), "got container %s.\n", debugstr_guid( &actual ) );
    hr = IWICBitmapDecoder_GetFrame( decoder, 0, &frame );
    ok( hr == S_OK, "GetFrame returned %#lx.\n", hr );
    hr = IWICBitmapFrameDecode_GetSize( frame, width, height );
    ok( hr == S_OK, "GetSize returned %#lx.\n", hr );
    hr = IWICBitmapFrameDecode_GetPixelFormat( frame, format );
    ok( hr == S_OK, "GetPixelFormat returned %#lx.\n", hr );
    if (pixels)
    {
        hr = IWICImagingFactory_CreateFormatConverter( wic, &converter );
        ok( hr == S_OK, "CreateFormatConverter returned %#lx.\n", hr );
        hr = IWICFormatConverter_Initialize( converter, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppBGRA,
                                             WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom );
        ok( hr == S_OK, "Initialize returned %#lx.\n", hr );
        hr = IWICFormatConverter_CopyPixels( converter, NULL, *width * 4, size, pixels );
        ok( hr == S_OK, "CopyPixels returned %#lx.\n", hr );
        IWICFormatConverter_Release( converter );
    }
    IWICBitmapFrameDecode_Release( frame );
    IWICBitmapDecoder_Release( decoder );
    IStream_Release( wrapper );
}

/* 3x2, straight alpha, BGRA */
static const BYTE test_bgra[] =
{
    0x10,0x20,0x30,0xff, 0x40,0x50,0x60,0x80, 0x00,0x00,0xff,0x00,
    0xff,0x00,0x00,0xff, 0x00,0xff,0x00,0x40, 0x80,0x80,0x80,0xff,
};

static IBitmapDecoderStatics *decoder_statics;
static IBitmapEncoderStatics *encoder_statics;

static void test_statics(void)
{
    const struct
    {
        HRESULT (STDMETHODCALLTYPE *get)( IBitmapDecoderStatics *, GUID * );
        const GUID *wic;
        const char *name;
    }
    decoders[] =
    {
        { decoder_statics->lpVtbl->get_BmpDecoderId, &CLSID_WICBmpDecoder, "bmp" },
        { decoder_statics->lpVtbl->get_JpegDecoderId, &CLSID_WICJpegDecoder, "jpeg" },
        { decoder_statics->lpVtbl->get_PngDecoderId, &CLSID_WICPngDecoder2, "png" },
        { decoder_statics->lpVtbl->get_TiffDecoderId, &CLSID_WICTiffDecoder, "tiff" },
        { decoder_statics->lpVtbl->get_GifDecoderId, &CLSID_WICGifDecoder, "gif" },
        { decoder_statics->lpVtbl->get_JpegXRDecoderId, &CLSID_WICWmpDecoder, "jpegxr" },
        { decoder_statics->lpVtbl->get_IcoDecoderId, &CLSID_WICIcoDecoder, "ico" },
    };
    const struct
    {
        HRESULT (STDMETHODCALLTYPE *get)( IBitmapEncoderStatics *, GUID * );
        const GUID *wic;
        const char *name;
    }
    encoders[] =
    {
        { encoder_statics->lpVtbl->get_BmpEncoderId, &CLSID_WICBmpEncoder, "bmp" },
        { encoder_statics->lpVtbl->get_JpegEncoderId, &CLSID_WICJpegEncoder, "jpeg" },
        { encoder_statics->lpVtbl->get_PngEncoderId, &CLSID_WICPngEncoder, "png" },
        { encoder_statics->lpVtbl->get_TiffEncoderId, &CLSID_WICTiffEncoder, "tiff" },
        { encoder_statics->lpVtbl->get_GifEncoderId, &CLSID_WICGifEncoder, "gif" },
        { encoder_statics->lpVtbl->get_JpegXREncoderId, &CLSID_WICWmpEncoder, "jpegxr" },
    };
    IBitmapDecoderStatics2 *decoder_statics2;
    IBitmapEncoderStatics2 *encoder_statics2;
    unsigned int i;
    HRESULT hr;
    GUID id;

    hr = IBitmapDecoderStatics_QueryInterface( decoder_statics, &IID_IBitmapDecoderStatics2, (void **)&decoder_statics2 );
    ok( hr == S_OK, "QueryInterface IBitmapDecoderStatics2 returned %#lx.\n", hr );
    if (hr == S_OK)
    {
        hr = IBitmapDecoderStatics2_get_HeifDecoderId( decoder_statics2, &id );
        ok( hr == S_OK && IsEqualGUID( &id, &CLSID_WICHeifDecoder ), "got hr %#lx, id %s.\n", hr, debugstr_guid( &id ) );
        hr = IBitmapDecoderStatics2_get_WebpDecoderId( decoder_statics2, &id );
        ok( hr == S_OK && IsEqualGUID( &id, &CLSID_WICWebpDecoder ), "got hr %#lx, id %s.\n", hr, debugstr_guid( &id ) );
        IBitmapDecoderStatics2_Release( decoder_statics2 );
    }
    hr = IBitmapEncoderStatics_QueryInterface( encoder_statics, &IID_IBitmapEncoderStatics2, (void **)&encoder_statics2 );
    ok( hr == S_OK, "QueryInterface IBitmapEncoderStatics2 returned %#lx.\n", hr );
    if (hr == S_OK)
    {
        hr = IBitmapEncoderStatics2_get_HeifEncoderId( encoder_statics2, &id );
        ok( hr == S_OK && IsEqualGUID( &id, &CLSID_WICHeifEncoder ), "got hr %#lx, id %s.\n", hr, debugstr_guid( &id ) );
        IBitmapEncoderStatics2_Release( encoder_statics2 );
    }

    for (i = 0; i < ARRAY_SIZE(decoders); ++i)
    {
        memset( &id, 0xcc, sizeof(id) );
        hr = decoders[i].get( decoder_statics, &id );
        ok( hr == S_OK, "%s: got hr %#lx.\n", decoders[i].name, hr );
        trace( "%s decoder %s\n", decoders[i].name, debugstr_guid( &id ) );
        ok( IsEqualGUID( &id, decoders[i].wic ), "%s: got id %s.\n", decoders[i].name, debugstr_guid( &id ) );
    }
    for (i = 0; i < ARRAY_SIZE(encoders); ++i)
    {
        memset( &id, 0xcc, sizeof(id) );
        hr = encoders[i].get( encoder_statics, &id );
        ok( hr == S_OK, "%s: got hr %#lx.\n", encoders[i].name, hr );
        trace( "%s encoder %s\n", encoders[i].name, debugstr_guid( &id ) );
        ok( IsEqualGUID( &id, encoders[i].wic ), "%s: got id %s.\n", encoders[i].name, debugstr_guid( &id ) );
    }
}

static void test_transform(void)
{
    IBitmapTransform *transform;
    BitmapInterpolationMode mode;
    BitmapBounds bounds, set = {1, 2, 3, 4};
    BitmapRotation rotation;
    IInspectable *object;
    BitmapFlip flip;
    UINT32 value;
    HRESULT hr;

    object = activate( L"Windows.Graphics.Imaging.BitmapTransform" );
    if (!object) return;
    hr = IInspectable_QueryInterface( object, &IID_IBitmapTransform, (void **)&transform );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    IInspectable_Release( object );

    value = 0xdeadbeef;
    hr = IBitmapTransform_get_ScaledWidth( transform, &value );
    ok( hr == S_OK && !value, "got hr %#lx, width %u.\n", hr, value );
    value = 0xdeadbeef;
    hr = IBitmapTransform_get_ScaledHeight( transform, &value );
    ok( hr == S_OK && !value, "got hr %#lx, height %u.\n", hr, value );
    mode = 0xdeadbeef;
    hr = IBitmapTransform_get_InterpolationMode( transform, &mode );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    trace( "default interpolation %d\n", mode );
    flip = 0xdeadbeef;
    hr = IBitmapTransform_get_Flip( transform, &flip );
    ok( hr == S_OK && flip == BitmapFlip_None, "got hr %#lx, flip %d.\n", hr, flip );
    rotation = 0xdeadbeef;
    hr = IBitmapTransform_get_Rotation( transform, &rotation );
    ok( hr == S_OK && rotation == BitmapRotation_None, "got hr %#lx, rotation %d.\n", hr, rotation );
    memset( &bounds, 0xcc, sizeof(bounds) );
    hr = IBitmapTransform_get_Bounds( transform, &bounds );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    trace( "default bounds %u,%u %ux%u\n", bounds.X, bounds.Y, bounds.Width, bounds.Height );

    hr = IBitmapTransform_put_ScaledWidth( transform, 7 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBitmapTransform_get_ScaledWidth( transform, &value );
    ok( hr == S_OK && value == 7, "got hr %#lx, width %u.\n", hr, value );
    hr = IBitmapTransform_put_InterpolationMode( transform, BitmapInterpolationMode_Fant );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBitmapTransform_get_InterpolationMode( transform, &mode );
    ok( hr == S_OK && mode == BitmapInterpolationMode_Fant, "got hr %#lx, mode %d.\n", hr, mode );
    hr = IBitmapTransform_put_InterpolationMode( transform, 4 );
    trace( "interpolation 4: %#lx\n", hr );
    hr = IBitmapTransform_put_Flip( transform, BitmapFlip_Vertical );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBitmapTransform_put_Rotation( transform, BitmapRotation_Clockwise270Degrees );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBitmapTransform_put_Rotation( transform, 4 );
    trace( "rotation 4: %#lx\n", hr );
    hr = IBitmapTransform_put_Bounds( transform, set );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBitmapTransform_get_Bounds( transform, &bounds );
    ok( hr == S_OK && !memcmp( &bounds, &set, sizeof(set) ), "got hr %#lx, bounds %u,%u %ux%u.\n", hr,
        bounds.X, bounds.Y, bounds.Width, bounds.Height );

    IBitmapTransform_Release( transform );
}

static IBitmapDecoder *create_decoder( IRandomAccessStream *stream, AsyncStatus expect, HRESULT *code )
{
    IAsyncOperation_BitmapDecoder *operation = NULL;
    IBitmapDecoder *decoder = NULL;
    HRESULT hr;

    hr = IBitmapDecoderStatics_CreateAsync( decoder_statics, stream, &operation );
    ok( hr == S_OK, "CreateAsync returned %#lx.\n", hr );
    if (hr != S_OK) return NULL;
    *code = wait_async( operation, expect );
    hr = IAsyncOperation_BitmapDecoder_GetResults( operation, &decoder );
    if (expect == Completed) ok( hr == S_OK && decoder, "GetResults returned %#lx, %p.\n", hr, decoder );
    else ok( hr == *code && !decoder, "GetResults returned %#lx, %p.\n", hr, decoder );
    IAsyncOperation_BitmapDecoder_Release( operation );
    return decoder;
}

static BYTE *pixel_data( IBitmapFrame *frame, BOOL transformed, BitmapPixelFormat format, BitmapAlphaMode alpha,
                         IBitmapTransform *transform, UINT32 *size )
{
    IAsyncOperation_PixelDataProvider *operation;
    IPixelDataProvider *provider = NULL;
    BYTE *data = NULL;
    HRESULT hr;

    *size = 0;
    if (transformed)
        hr = IBitmapFrame_GetPixelDataTransformedAsync( frame, format, alpha, transform,
                ExifOrientationMode_IgnoreExifOrientation, ColorManagementMode_DoNotColorManage, &operation );
    else
        hr = IBitmapFrame_GetPixelDataAsync( frame, &operation );
    ok( hr == S_OK, "GetPixelData returned %#lx.\n", hr );
    if (hr != S_OK) return NULL;
    hr = wait_async( operation, Completed );
    ok( hr == S_OK, "got error %#lx.\n", hr );
    hr = IAsyncOperation_PixelDataProvider_GetResults( operation, &provider );
    ok( hr == S_OK, "GetResults returned %#lx.\n", hr );
    IAsyncOperation_PixelDataProvider_Release( operation );
    if (!provider) return NULL;
    hr = IPixelDataProvider_DetachPixelData( provider, size, &data );
    ok( hr == S_OK, "DetachPixelData returned %#lx.\n", hr );
    {
        UINT32 again_size = 0xdeadbeef;
        BYTE *again = (BYTE *)0xdeadbeef;

        /* only once; a refused call clears the pointer and leaves the size */
        hr = IPixelDataProvider_DetachPixelData( provider, &again_size, &again );
        ok( hr == E_FAIL, "second DetachPixelData returned %#lx.\n", hr );
        ok( again_size == 0xdeadbeef && !again, "got size %u, data %p.\n", again_size, again );
    }
    IPixelDataProvider_Release( provider );
    return data;
}

static void test_decode(void)
{
    IAsyncOperation_SoftwareBitmap *bitmap_operation;
    IAsyncOperation_BitmapFrame *frame_operation;
    IBitmapFrameWithSoftwareBitmap *with_bitmap;
    IBitmapCodecInformation *information;
    BYTE bgr[8 * 3 * 8], *data, expect[sizeof(test_bgra)];
    IBitmapTransform *transform;
    IRandomAccessStream *stream;
    IInspectable *object;
    BitmapPixelFormat format;
    IBitmapDecoder *decoder;
    ISoftwareBitmap *bitmap;
    BitmapAlphaMode alpha;
    IBitmapFrame *frame;
    UINT32 value, size;
    HRESULT hr, code;
    unsigned int i;
    INT32 dim;
    double dpi;
    GUID id;

    if (!(stream = create_stream())) return;
    write_image( stream, &GUID_ContainerFormatPng, &GUID_WICPixelFormat32bppBGRA, 3, 2, 12, test_bgra );
    decoder = create_decoder( stream, Completed, &code );
    ok( code == S_OK, "got error %#lx.\n", code );
    if (!decoder)
    {
        IRandomAccessStream_Release( stream );
        return;
    }

    hr = IBitmapDecoder_get_FrameCount( decoder, &value );
    ok( hr == S_OK && value == 1, "got hr %#lx, %u frames.\n", hr, value );
    hr = IBitmapDecoder_get_DecoderInformation( decoder, &information );
    ok( hr == S_OK, "get_DecoderInformation returned %#lx.\n", hr );
    if (hr == S_OK)
    {
        HSTRING name;
        hr = IBitmapCodecInformation_get_CodecId( information, &id );
        ok( hr == S_OK && IsEqualGUID( &id, &CLSID_WICPngDecoder2 ), "got hr %#lx, id %s.\n", hr, debugstr_guid( &id ) );
        hr = IBitmapCodecInformation_get_FriendlyName( information, &name );
        ok( hr == S_OK, "get_FriendlyName returned %#lx.\n", hr );
        trace( "png decoder name %s\n", debugstr_w( WindowsGetStringRawBuffer( name, NULL ) ) );
        WindowsDeleteString( name );
        IBitmapCodecInformation_Release( information );
    }

    hr = IBitmapDecoder_QueryInterface( decoder, &IID_IBitmapFrame, (void **)&frame );
    ok( hr == S_OK, "QueryInterface IBitmapFrame returned %#lx.\n", hr );
    hr = IBitmapFrame_get_PixelWidth( frame, &value );
    ok( hr == S_OK && value == 3, "got hr %#lx, width %u.\n", hr, value );
    hr = IBitmapFrame_get_PixelHeight( frame, &value );
    ok( hr == S_OK && value == 2, "got hr %#lx, height %u.\n", hr, value );
    hr = IBitmapFrame_get_OrientedPixelWidth( frame, &value );
    ok( hr == S_OK && value == 3, "got hr %#lx, width %u.\n", hr, value );
    hr = IBitmapFrame_get_DpiX( frame, &dpi );
    ok( hr == S_OK, "get_DpiX returned %#lx.\n", hr );
    trace( "png dpi %f\n", dpi );
    hr = IBitmapFrame_get_BitmapPixelFormat( frame, &format );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IBitmapFrame_get_BitmapAlphaMode( frame, &alpha );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    trace( "png 32bppBGRA frame: format %d, alpha %d\n", format, alpha );
    ok( format == BitmapPixelFormat_Bgra8, "got format %d.\n", format );
    ok( alpha == BitmapAlphaMode_Straight, "got alpha %d.\n", alpha );

    /* the frame's own format, as stored */
    data = pixel_data( frame, FALSE, 0, 0, NULL, &size );
    ok( size == sizeof(test_bgra), "got size %u.\n", size );
    if (data && size == sizeof(test_bgra)) ok( !memcmp( data, test_bgra, size ), "pixels differ.\n" );
    CoTaskMemFree( data );

    /* premultiplied, scaled to 6x4 with nearest neighbour */
    object = activate( L"Windows.Graphics.Imaging.BitmapTransform" );
    hr = IInspectable_QueryInterface( object, &IID_IBitmapTransform, (void **)&transform );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    IInspectable_Release( object );
    data = pixel_data( frame, TRUE, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Premultiplied, transform, &size );
    ok( size == sizeof(test_bgra), "got size %u.\n", size );
    for (i = 0; i < sizeof(test_bgra); i += 4)
    {
        expect[i] = test_bgra[i] * test_bgra[i + 3] / 255;
        expect[i + 1] = test_bgra[i + 1] * test_bgra[i + 3] / 255;
        expect[i + 2] = test_bgra[i + 2] * test_bgra[i + 3] / 255;
        expect[i + 3] = test_bgra[i + 3];
    }
    if (data && size == sizeof(test_bgra))
        for (i = 0; i < size; ++i)
            ok( abs( data[i] - expect[i] ) <= 1, "byte %u: got %#x, expected %#x.\n", i, data[i], expect[i] );
    CoTaskMemFree( data );

    IBitmapTransform_put_ScaledWidth( transform, 6 );
    IBitmapTransform_put_ScaledHeight( transform, 4 );
    data = pixel_data( frame, TRUE, BitmapPixelFormat_Rgba8, BitmapAlphaMode_Straight, transform, &size );
    ok( size == 6 * 4 * 4, "got size %u.\n", size );
    if (data && size == 6 * 4 * 4)
    {
        /* pixel (5,3) is source (2,1), in RGBA */
        const BYTE *p = data + (3 * 6 + 5) * 4, *s = test_bgra + (1 * 3 + 2) * 4;
        ok( p[0] == s[2] && p[1] == s[1] && p[2] == s[0] && p[3] == s[3], "got %02x%02x%02x%02x.\n",
            p[0], p[1], p[2], p[3] );
    }
    CoTaskMemFree( data );

    /* bounds after scaling */
    {
        BitmapBounds bounds = {2, 1, 3, 2};
        IBitmapTransform_put_Bounds( transform, bounds );
        data = pixel_data( frame, TRUE, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, transform, &size );
        ok( size == 3 * 2 * 4, "got size %u.\n", size );
        /* source (1,0); Windows' scaler loses a step on the half-transparent pixel's colour */
        if (data && size == 3 * 2 * 4)
            for (i = 0; i < 4; ++i)
                ok( abs( data[i] - test_bgra[4 + i] ) <= 1, "byte %u: got %#x, expected %#x.\n", i, data[i],
                    test_bgra[4 + i] );
        CoTaskMemFree( data );
    }

    /* rotation and flip, unscaled */
    IBitmapTransform_put_ScaledWidth( transform, 0 );
    IBitmapTransform_put_ScaledHeight( transform, 0 );
    {
        BitmapBounds bounds = {0, 0, 0, 0};
        IBitmapTransform_put_Bounds( transform, bounds );
    }
    IBitmapTransform_put_Rotation( transform, BitmapRotation_Clockwise90Degrees );
    data = pixel_data( frame, TRUE, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, transform, &size );
    ok( size == sizeof(test_bgra), "got size %u.\n", size );
    if (data && size == sizeof(test_bgra))
        /* 2x3 after rotation; its (0,0) is the source's bottom left (0,1) */
        ok( !memcmp( data, test_bgra + 12, 4 ), "got %02x%02x%02x%02x.\n", data[0], data[1], data[2], data[3] );
    CoTaskMemFree( data );
    IBitmapTransform_put_Rotation( transform, BitmapRotation_None );
    IBitmapTransform_put_Flip( transform, BitmapFlip_Horizontal );
    data = pixel_data( frame, TRUE, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, transform, &size );
    if (data && size == sizeof(test_bgra))
        ok( !memcmp( data, test_bgra + 8, 4 ), "got %02x%02x%02x%02x.\n", data[0], data[1], data[2], data[3] );
    CoTaskMemFree( data );
    IBitmapTransform_Release( transform );

    /* the software bitmap */
    hr = IBitmapDecoder_QueryInterface( decoder, &IID_IBitmapFrameWithSoftwareBitmap, (void **)&with_bitmap );
    ok( hr == S_OK, "QueryInterface IBitmapFrameWithSoftwareBitmap returned %#lx.\n", hr );
    hr = IBitmapFrameWithSoftwareBitmap_GetSoftwareBitmapAsync( with_bitmap, &bitmap_operation );
    ok( hr == S_OK, "GetSoftwareBitmapAsync returned %#lx.\n", hr );
    hr = wait_async( bitmap_operation, Completed );
    ok( hr == S_OK, "got error %#lx.\n", hr );
    bitmap = NULL;
    hr = IAsyncOperation_SoftwareBitmap_GetResults( bitmap_operation, &bitmap );
    ok( hr == S_OK, "GetResults returned %#lx.\n", hr );
    IAsyncOperation_SoftwareBitmap_Release( bitmap_operation );
    if (bitmap)
    {
        boolean read_only;
        ISoftwareBitmap_get_BitmapPixelFormat( bitmap, &format );
        ISoftwareBitmap_get_BitmapAlphaMode( bitmap, &alpha );
        ISoftwareBitmap_get_PixelWidth( bitmap, &dim );
        ISoftwareBitmap_get_IsReadOnly( bitmap, &read_only );
        trace( "software bitmap: format %d, alpha %d, width %d, read-only %d\n", format, alpha, dim, read_only );
        ok( dim == 3, "got width %d.\n", dim );
        ok( format == BitmapPixelFormat_Bgra8, "got format %d.\n", format );
        ok( !read_only, "got read-only.\n" );
        ISoftwareBitmap_Release( bitmap );
    }
    hr = IBitmapFrameWithSoftwareBitmap_GetSoftwareBitmapConvertedAsync( with_bitmap, BitmapPixelFormat_Bgra8,
            BitmapAlphaMode_Premultiplied, &bitmap_operation );
    ok( hr == S_OK, "GetSoftwareBitmapConvertedAsync returned %#lx.\n", hr );
    hr = wait_async( bitmap_operation, Completed );
    ok( hr == S_OK, "got error %#lx.\n", hr );
    bitmap = NULL;
    IAsyncOperation_SoftwareBitmap_GetResults( bitmap_operation, &bitmap );
    IAsyncOperation_SoftwareBitmap_Release( bitmap_operation );
    if (bitmap)
    {
        ISoftwareBitmap_get_BitmapAlphaMode( bitmap, &alpha );
        ok( alpha == BitmapAlphaMode_Premultiplied, "got alpha %d.\n", alpha );
        ISoftwareBitmap_Release( bitmap );
    }
    IBitmapFrameWithSoftwareBitmap_Release( with_bitmap );

    /* frames */
    hr = IBitmapDecoder_GetFrameAsync( decoder, 0, &frame_operation );
    ok( hr == S_OK, "GetFrameAsync returned %#lx.\n", hr );
    hr = wait_async( frame_operation, Completed );
    ok( hr == S_OK, "got error %#lx.\n", hr );
    IAsyncOperation_BitmapFrame_Release( frame_operation );
    hr = IBitmapDecoder_GetFrameAsync( decoder, 1, &frame_operation );
    trace( "GetFrameAsync(1): %#lx\n", hr );
    if (hr == S_OK)
    {
        code = wait_async( frame_operation, Error );
        trace( "frame 1 error %#lx\n", code );
        IAsyncOperation_BitmapFrame_Release( frame_operation );
    }

    IBitmapFrame_Release( frame );
    IBitmapDecoder_Release( decoder );

    /* JPEG: no alpha */
    for (i = 0; i < sizeof(bgr); ++i) bgr[i] = i * 7;
    rewind_stream( stream );
    hr = IRandomAccessStream_put_Size( stream, 0 );
    ok( hr == S_OK, "put_Size returned %#lx.\n", hr );
    write_image( stream, &GUID_ContainerFormatJpeg, &GUID_WICPixelFormat24bppBGR, 8, 8, 24, bgr );
    decoder = create_decoder( stream, Completed, &code );
    if (decoder)
    {
        hr = IBitmapDecoder_QueryInterface( decoder, &IID_IBitmapFrame, (void **)&frame );
        ok( hr == S_OK, "QueryInterface IBitmapFrame returned %#lx.\n", hr );
        IBitmapFrame_get_BitmapPixelFormat( frame, &format );
        IBitmapFrame_get_BitmapAlphaMode( frame, &alpha );
        trace( "jpeg 24bppBGR frame: format %d, alpha %d\n", format, alpha );
        ok( format == BitmapPixelFormat_Bgra8, "got format %d.\n", format );
        ok( alpha == BitmapAlphaMode_Ignore, "got alpha %d.\n", alpha );
        data = pixel_data( frame, FALSE, 0, 0, NULL, &size );
        ok( size == 8 * 8 * 4, "got size %u.\n", size );
        CoTaskMemFree( data );
        IBitmapFrame_Release( frame );
        IBitmapDecoder_Release( decoder );
    }

    /* not an image */
    rewind_stream( stream );
    IRandomAccessStream_put_Size( stream, 0 );
    {
        IStream *wrapper = istream( stream );
        static const char junk[] = "this is not an image, just some text in a stream";
        hr = IStream_Write( wrapper, junk, sizeof(junk), NULL );
        ok( hr == S_OK, "Write returned %#lx.\n", hr );
        IStream_Release( wrapper );
    }
    rewind_stream( stream );
    decoder = create_decoder( stream, Error, &code );
    ok( code == WINCODEC_ERR_COMPONENTNOTFOUND, "got error %#lx.\n", code );
    if (decoder) IBitmapDecoder_Release( decoder );

    hr = IBitmapDecoderStatics_CreateAsync( decoder_statics, NULL, (IAsyncOperation_BitmapDecoder **)&object );
    trace( "CreateAsync(NULL): %#lx\n", hr );
    if (hr == S_OK) IInspectable_Release( object );

    IRandomAccessStream_Release( stream );
}

static IBitmapEncoder *create_encoder( const GUID *id, IRandomAccessStream *stream )
{
    IAsyncOperation_BitmapEncoder *operation;
    IBitmapEncoder *encoder = NULL;
    HRESULT hr;

    hr = IBitmapEncoderStatics_CreateAsync( encoder_statics, *id, stream, &operation );
    ok( hr == S_OK, "CreateAsync returned %#lx.\n", hr );
    if (hr != S_OK) return NULL;
    hr = wait_async( operation, Completed );
    ok( hr == S_OK, "got error %#lx.\n", hr );
    hr = IAsyncOperation_BitmapEncoder_GetResults( operation, &encoder );
    ok( hr == S_OK, "GetResults returned %#lx.\n", hr );
    IAsyncOperation_BitmapEncoder_Release( operation );
    return encoder;
}

static HRESULT flush( IBitmapEncoder *encoder, AsyncStatus expect )
{
    IAsyncAction *action;
    HRESULT hr;

    hr = IBitmapEncoder_FlushAsync( encoder, &action );
    ok( hr == S_OK, "FlushAsync returned %#lx.\n", hr );
    if (hr != S_OK) return hr;
    hr = wait_async( action, expect );
    IAsyncAction_Release( action );
    return hr;
}

static void test_encode(void)
{
    IBitmapEncoderWithSoftwareBitmap *with_bitmap;
    IBitmapCodecInformation *information;
    IRandomAccessStream *stream;
    IBitmapTransform *transform;
    IBitmapEncoder *encoder;
    BYTE pixels[6 * 4 * 4];
    WICPixelFormatGUID format;
    UINT width, height;
    HRESULT hr;
    GUID id;

    if (!(stream = create_stream())) return;

    /* PNG from pixel data */
    hr = IBitmapEncoderStatics_get_PngEncoderId( encoder_statics, &id );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (!(encoder = create_encoder( &id, stream ))) goto done;
    hr = IBitmapEncoder_get_EncoderInformation( encoder, &information );
    ok( hr == S_OK, "get_EncoderInformation returned %#lx.\n", hr );
    if (hr == S_OK)
    {
        hr = IBitmapCodecInformation_get_CodecId( information, &id );
        ok( hr == S_OK && IsEqualGUID( &id, &CLSID_WICPngEncoder ), "got hr %#lx, id %s.\n", hr, debugstr_guid( &id ) );
        IBitmapCodecInformation_Release( information );
    }
    hr = flush( encoder, Error );
    trace( "flush without pixels: %#lx\n", hr );
    IBitmapEncoder_Release( encoder );

    rewind_stream( stream );
    IRandomAccessStream_put_Size( stream, 0 );
    hr = IBitmapEncoderStatics_get_PngEncoderId( encoder_statics, &id );
    if (!(encoder = create_encoder( &id, stream ))) goto done;
    hr = IBitmapEncoder_SetPixelData( encoder, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, 3, 2, 96.0, 96.0,
                                      sizeof(test_bgra), (BYTE *)test_bgra );
    ok( hr == S_OK, "SetPixelData returned %#lx.\n", hr );
    hr = flush( encoder, Completed );
    ok( hr == S_OK, "got error %#lx.\n", hr );
    hr = flush( encoder, Error );
    trace( "second flush: %#lx\n", hr );
    IBitmapEncoder_Release( encoder );
    memset( pixels, 0xcc, sizeof(pixels) );
    read_image( stream, &GUID_ContainerFormatPng, &width, &height, &format, pixels, sizeof(pixels) );
    ok( width == 3 && height == 2, "got size %ux%u.\n", width, height );
    trace( "png written as %s\n", debugstr_guid( &format ) );
    ok( !memcmp( pixels, test_bgra, sizeof(test_bgra) ), "pixels differ.\n" );

    /* too little data */
    rewind_stream( stream );
    IRandomAccessStream_put_Size( stream, 0 );
    if (!(encoder = create_encoder( &id, stream ))) goto done;
    hr = IBitmapEncoder_SetPixelData( encoder, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, 3, 2, 96.0, 96.0,
                                      sizeof(test_bgra) - 1, (BYTE *)test_bgra );
    trace( "SetPixelData with too few bytes: %#lx\n", hr );
    IBitmapEncoder_Release( encoder );

    /* scaled by the encoder's transform */
    rewind_stream( stream );
    IRandomAccessStream_put_Size( stream, 0 );
    if (!(encoder = create_encoder( &id, stream ))) goto done;
    hr = IBitmapEncoder_get_BitmapTransform( encoder, &transform );
    ok( hr == S_OK, "get_BitmapTransform returned %#lx.\n", hr );
    if (hr == S_OK)
    {
        IBitmapTransform_put_ScaledWidth( transform, 6 );
        IBitmapTransform_put_ScaledHeight( transform, 4 );
        IBitmapTransform_Release( transform );
    }
    hr = IBitmapEncoder_SetPixelData( encoder, BitmapPixelFormat_Bgra8, BitmapAlphaMode_Straight, 3, 2, 96.0, 96.0,
                                      sizeof(test_bgra), (BYTE *)test_bgra );
    ok( hr == S_OK, "SetPixelData returned %#lx.\n", hr );
    hr = flush( encoder, Completed );
    ok( hr == S_OK, "got error %#lx.\n", hr );
    IBitmapEncoder_Release( encoder );
    read_image( stream, &GUID_ContainerFormatPng, &width, &height, &format, NULL, 0 );
    ok( width == 6 && height == 4, "got size %ux%u.\n", width, height );

    /* JPEG from a software bitmap */
    rewind_stream( stream );
    IRandomAccessStream_put_Size( stream, 0 );
    hr = IBitmapEncoderStatics_get_JpegEncoderId( encoder_statics, &id );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (!(encoder = create_encoder( &id, stream ))) goto done;
    hr = IBitmapEncoder_QueryInterface( encoder, &IID_IBitmapEncoderWithSoftwareBitmap, (void **)&with_bitmap );
    ok( hr == S_OK, "QueryInterface IBitmapEncoderWithSoftwareBitmap returned %#lx.\n", hr );
    if (hr == S_OK)
    {
        ISoftwareBitmapFactory *factory;
        ISoftwareBitmap *bitmap;

        factory = activation_factory( L"Windows.Graphics.Imaging.SoftwareBitmap", &IID_ISoftwareBitmapFactory );
        hr = ISoftwareBitmapFactory_CreateWithAlpha( factory, BitmapPixelFormat_Bgra8, 16, 8, BitmapAlphaMode_Ignore,
                                                     &bitmap );
        ok( hr == S_OK, "CreateWithAlpha returned %#lx.\n", hr );
        ISoftwareBitmapFactory_Release( factory );
        hr = IBitmapEncoderWithSoftwareBitmap_SetSoftwareBitmap( with_bitmap, bitmap );
        ok( hr == S_OK, "SetSoftwareBitmap returned %#lx.\n", hr );
        ISoftwareBitmap_Release( bitmap );
        IBitmapEncoderWithSoftwareBitmap_Release( with_bitmap );
        hr = flush( encoder, Completed );
        ok( hr == S_OK, "got error %#lx.\n", hr );
        read_image( stream, &GUID_ContainerFormatJpeg, &width, &height, &format, NULL, 0 );
        ok( width == 16 && height == 8, "got size %ux%u.\n", width, height );
        trace( "jpeg written as %s\n", debugstr_guid( &format ) );
    }
    IBitmapEncoder_Release( encoder );

done:
    IRandomAccessStream_Release( stream );
}

START_TEST(codec)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize returned %#lx.\n", hr );

    hr = CoCreateInstance( &CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&wic );
    ok( hr == S_OK, "CoCreateInstance returned %#lx.\n", hr );
    decoder_statics = activation_factory( L"Windows.Graphics.Imaging.BitmapDecoder", &IID_IBitmapDecoderStatics );
    encoder_statics = activation_factory( L"Windows.Graphics.Imaging.BitmapEncoder", &IID_IBitmapEncoderStatics );
    if (!wic || !decoder_statics || !encoder_statics)
    {
        win_skip( "Windows.Graphics.Imaging codecs are not available.\n" );
        if (decoder_statics) IBitmapDecoderStatics_Release( decoder_statics );
        if (encoder_statics) IBitmapEncoderStatics_Release( encoder_statics );
        if (wic) IWICImagingFactory_Release( wic );
        RoUninitialize();
        return;
    }

    test_statics();
    test_transform();
    test_decode();
    test_encode();

    IBitmapDecoderStatics_Release( decoder_statics );
    IBitmapEncoderStatics_Release( encoder_statics );
    IWICImagingFactory_Release( wic );
    RoUninitialize();
}
