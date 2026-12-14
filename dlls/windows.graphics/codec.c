/*
 * Windows.Graphics.Imaging BitmapDecoder, BitmapEncoder and BitmapTransform, on WIC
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

/* What Windows 11 does (host probes, tests/codec.c):
 * - the codec ids are the WIC codec CLSIDs, PNG decoding being CLSID_WICPngDecoder2;
 * - a frame reports its WIC format as a SoftwareBitmap format; a format no SoftwareBitmap holds is Bgra8, Straight with
 *   alpha and Ignore without (a 24bppBGR JPEG is Bgra8/Ignore);
 * - pixel data is packed rows, and DetachPixelData gives them once (then E_FAIL with a NULL pointer, size untouched);
 * - a transform scales, then flips and rotates, then crops to Bounds; a zero size and empty bounds leave it alone;
 *   interpolation and rotation values past the last are E_INVALIDARG;
 * - the async calls report failures through the operation: a stream no codec reads is
 *   WINCODEC_ERR_COMPONENTNOTFOUND, a frame past the last WINCODEC_ERR_FRAMEMISSING, a flush without pixels E_FAIL,
 *   a second flush WINCODEC_ERR_WRONGSTATE; a NULL stream is E_POINTER at once;
 * - SetPixelData with too few bytes is WINCODEC_ERR_INSUFFICIENTBUFFER;
 * - an encoder writes what its codec takes: Bgra8 PNG stays 32bppBGRA, Bgra8 JPEG becomes 24bppBGR. */

#define WIDL_using_Windows_Foundation_Collections
#include "private.h"
#include "shcore.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(imaging);

static HRESULT class_name( const WCHAR *name, HSTRING *out )
{
    return WindowsCreateString( name, wcslen( name ), out );
}

static UINT32 format_bytes( BitmapPixelFormat format )
{
    switch (format)
    {
    case BitmapPixelFormat_Gray8: return 1;
    case BitmapPixelFormat_Gray16: return 2;
    case BitmapPixelFormat_Rgba16: return 8;
    default: return 4;
    }
}

static BOOL wic_has_alpha( const GUID *format )
{
    IWICPixelFormatInfo2 *info2;
    IWICComponentInfo *info;
    BOOL alpha = FALSE;

    if (FAILED(IWICImagingFactory_CreateComponentInfo( get_wic_factory(), format, &info ))) return FALSE;
    if (SUCCEEDED(IWICComponentInfo_QueryInterface( info, &IID_IWICPixelFormatInfo2, (void **)&info2 )))
    {
        IWICPixelFormatInfo2_SupportsTransparency( info2, &alpha );
        IWICPixelFormatInfo2_Release( info2 );
    }
    IWICComponentInfo_Release( info );
    return alpha;
}

/* the format a decoded frame reports */
static void source_format( IWICBitmapSource *source, BitmapPixelFormat *format, BitmapAlphaMode *alpha )
{
    WICPixelFormatGUID wic;

    *format = BitmapPixelFormat_Bgra8;
    *alpha = BitmapAlphaMode_Straight;
    if (FAILED(IWICBitmapSource_GetPixelFormat( source, &wic ))) return;
    if (format_from_wic( &wic, format, alpha )) return;
    *format = BitmapPixelFormat_Bgra8;
    *alpha = wic_has_alpha( &wic ) ? BitmapAlphaMode_Straight : BitmapAlphaMode_Ignore;
}

/* Windows reports the PNG decoder by its second CLSID */
static void public_codec_id( GUID *id )
{
    if (IsEqualGUID( id, &CLSID_WICPngDecoder1 )) *id = CLSID_WICPngDecoder2;
}

static void wic_codec_id( const GUID *id, GUID *wic )
{
    *wic = *id;
    if (IsEqualGUID( id, &CLSID_WICPngDecoder2 )) *wic = CLSID_WICPngDecoder1;
}

struct transform_state
{
    UINT32 width;
    UINT32 height;
    BitmapInterpolationMode mode;
    BitmapFlip flip;
    BitmapRotation rotation;
    BitmapBounds bounds;
};

static void read_transform( IBitmapTransform *transform, struct transform_state *state )
{
    memset( state, 0, sizeof(*state) );
    if (!transform) return;
    IBitmapTransform_get_ScaledWidth( transform, &state->width );
    IBitmapTransform_get_ScaledHeight( transform, &state->height );
    IBitmapTransform_get_InterpolationMode( transform, &state->mode );
    IBitmapTransform_get_Flip( transform, &state->flip );
    IBitmapTransform_get_Rotation( transform, &state->rotation );
    IBitmapTransform_get_Bounds( transform, &state->bounds );
}

/* scales and converts the source, then flips, rotates and crops it; the result is packed rows from CoTaskMemAlloc */
static HRESULT transform_pixels( IWICBitmapSource *source, BitmapPixelFormat format, BitmapAlphaMode alpha,
                                 const struct transform_state *state, BYTE **out, UINT32 *out_width, UINT32 *out_height )
{
    IWICImagingFactory *factory = get_wic_factory();
    const GUID *target = wic_format( format, alpha );
    UINT32 bpp = format_bytes( format ), width, height, x, y;
    IWICBitmapSource *current = source;
    WICPixelFormatGUID current_format;
    BYTE *pixels = NULL, *moved;
    HRESULT hr;

    *out = NULL;
    if (!target) return E_INVALIDARG;
    if (!factory) return E_FAIL;

    IWICBitmapSource_AddRef( current );
    if (FAILED(hr = IWICBitmapSource_GetSize( current, &width, &height ))) goto done;

    if ((state->width && state->width != width) || (state->height && state->height != height))
    {
        UINT32 new_width = state->width ? state->width : width, new_height = state->height ? state->height : height;
        IWICBitmapScaler *scaler;

        if (FAILED(hr = IWICImagingFactory_CreateBitmapScaler( factory, &scaler ))) goto done;
        hr = IWICBitmapScaler_Initialize( scaler, current, new_width, new_height, (WICBitmapInterpolationMode)state->mode );
        IWICBitmapSource_Release( current );
        current = (IWICBitmapSource *)scaler;
        if (FAILED(hr)) goto done;
        width = new_width;
        height = new_height;
    }

    if (FAILED(hr = IWICBitmapSource_GetPixelFormat( current, &current_format ))) goto done;
    if (!IsEqualGUID( &current_format, target ))
    {
        IWICFormatConverter *converter;

        if (FAILED(hr = IWICImagingFactory_CreateFormatConverter( factory, &converter ))) goto done;
        hr = IWICFormatConverter_Initialize( converter, current, target, WICBitmapDitherTypeNone, NULL, 0.0,
                                             WICBitmapPaletteTypeCustom );
        IWICBitmapSource_Release( current );
        current = (IWICBitmapSource *)converter;
        if (FAILED(hr)) goto done;
    }

    if ((UINT64)width * height * bpp > 0x7fffffff)
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (!(pixels = CoTaskMemAlloc( width * height * bpp )))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (FAILED(hr = IWICBitmapSource_CopyPixels( current, NULL, width * bpp, width * height * bpp, pixels ))) goto done;

    if (state->flip != BitmapFlip_None || state->rotation != BitmapRotation_None)
    {
        BOOL swap = state->rotation == BitmapRotation_Clockwise90Degrees ||
                    state->rotation == BitmapRotation_Clockwise270Degrees;
        UINT32 new_width = swap ? height : width, new_height = swap ? width : height;

        if (!(moved = CoTaskMemAlloc( width * height * bpp )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        for (y = 0; y < new_height; y++)
        {
            for (x = 0; x < new_width; x++)
            {
                UINT32 sx, sy;

                /* where the rotated pixel was in the flipped picture */
                switch (state->rotation)
                {
                case BitmapRotation_Clockwise90Degrees: sx = y; sy = height - 1 - x; break;
                case BitmapRotation_Clockwise180Degrees: sx = width - 1 - x; sy = height - 1 - y; break;
                case BitmapRotation_Clockwise270Degrees: sx = width - 1 - y; sy = x; break;
                default: sx = x; sy = y; break;
                }
                if (state->flip == BitmapFlip_Horizontal) sx = width - 1 - sx;
                if (state->flip == BitmapFlip_Vertical) sy = height - 1 - sy;
                memcpy( moved + (y * new_width + x) * bpp, pixels + (sy * width + sx) * bpp, bpp );
            }
        }
        CoTaskMemFree( pixels );
        pixels = moved;
        width = new_width;
        height = new_height;
    }

    if (state->bounds.Width || state->bounds.Height || state->bounds.X || state->bounds.Y)
    {
        const BitmapBounds *bounds = &state->bounds;

        if (!bounds->Width || !bounds->Height || (UINT64)bounds->X + bounds->Width > width ||
            (UINT64)bounds->Y + bounds->Height > height)
        {
            WARN( "bounds %u,%u %ux%u outside %ux%u.\n", bounds->X, bounds->Y, bounds->Width, bounds->Height,
                  width, height );
            hr = E_INVALIDARG;
            goto done;
        }
        if (!(moved = CoTaskMemAlloc( bounds->Width * bounds->Height * bpp )))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        for (y = 0; y < bounds->Height; y++)
            memcpy( moved + y * bounds->Width * bpp, pixels + ((bounds->Y + y) * width + bounds->X) * bpp,
                    bounds->Width * bpp );
        CoTaskMemFree( pixels );
        pixels = moved;
        width = bounds->Width;
        height = bounds->Height;
    }

    *out = pixels;
    pixels = NULL;
    *out_width = width;
    *out_height = height;

done:
    CoTaskMemFree( pixels );
    IWICBitmapSource_Release( current );
    return hr;
}

/* a WIC bitmap with 4-byte aligned rows, as a SoftwareBitmap wants, from packed rows */
static HRESULT create_wic_bitmap( const BYTE *pixels, BitmapPixelFormat format, BitmapAlphaMode alpha,
                                  UINT32 width, UINT32 height, double dpi_x, double dpi_y, IWICBitmap **out )
{
    UINT32 bpp = format_bytes( format ), stride, size, y;
    WICRect rect = {0, 0, width, height};
    IWICBitmapLock *lock;
    IWICBitmap *bitmap;
    BYTE *data;
    HRESULT hr;

    if (FAILED(hr = IWICImagingFactory_CreateBitmap( get_wic_factory(), width, height, wic_format( format, alpha ),
                                                     WICBitmapCacheOnLoad, &bitmap )))
        return hr;
    if (SUCCEEDED(hr = IWICBitmap_Lock( bitmap, &rect, WICBitmapLockWrite, &lock )))
    {
        IWICBitmapLock_GetStride( lock, &stride );
        IWICBitmapLock_GetDataPointer( lock, &size, &data );
        for (y = 0; y < height; y++) memcpy( data + y * stride, pixels + y * width * bpp, width * bpp );
        IWICBitmapLock_Release( lock );
    }
    if (FAILED(hr))
    {
        IWICBitmap_Release( bitmap );
        return hr;
    }
    IWICBitmap_SetResolution( bitmap, dpi_x, dpi_y );
    *out = bitmap;
    return S_OK;
}

static HRESULT create_software_bitmap_from_wic( IWICBitmap *bitmap, ISoftwareBitmap **out )
{
    ISoftwareBitmapNativeFactory *factory;
    HRESULT hr;

    if (FAILED(hr = IClassFactory_CreateInstance( software_bitmap_native_class_factory, NULL,
                                                  &IID_ISoftwareBitmapNativeFactory, (void **)&factory )))
        return hr;
    hr = ISoftwareBitmapNativeFactory_CreateFromWICBitmap( factory, bitmap, FALSE, &IID_ISoftwareBitmap, (void **)out );
    ISoftwareBitmapNativeFactory_Release( factory );
    return hr;
}

/* what an async call works on */
struct async_args
{
    IUnknown IUnknown_iface;
    LONG ref;

    IUnknown *object;               /* kept alive while the operation runs */
    IRandomAccessStream *stream;
    IWICBitmapDecoder *decoder;
    IWICBitmapSource *source;
    GUID id;
    BOOL has_id;
    UINT32 index;
    BOOL encoder;
    BitmapPixelFormat format;
    BitmapAlphaMode alpha;
    struct transform_state transform;
};

static inline struct async_args *impl_from_IUnknown( IUnknown *iface )
{
    return CONTAINING_RECORD( iface, struct async_args, IUnknown_iface );
}

static HRESULT WINAPI args_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ))
    {
        IUnknown_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI args_AddRef( IUnknown *iface )
{
    struct async_args *impl = impl_from_IUnknown( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI args_Release( IUnknown *iface )
{
    struct async_args *impl = impl_from_IUnknown( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->object) IUnknown_Release( impl->object );
        if (impl->stream) IRandomAccessStream_Release( impl->stream );
        if (impl->decoder) IWICBitmapDecoder_Release( impl->decoder );
        if (impl->source) IWICBitmapSource_Release( impl->source );
        free( impl );
    }
    return ref;
}

static const struct IUnknownVtbl args_vtbl =
{
    args_QueryInterface,
    args_AddRef,
    args_Release,
};

static struct async_args *create_args( IUnknown *object )
{
    struct async_args *args;

    if (!(args = calloc( 1, sizeof(*args) ))) return NULL;
    args->IUnknown_iface.lpVtbl = &args_vtbl;
    args->ref = 1;
    if ((args->object = object)) IUnknown_AddRef( object );
    return args;
}

static HRESULT start_operation( const GUID *iid, IUnknown *invoker, struct async_args *args,
                                async_operation_callback callback, void *out )
{
    HRESULT hr = async_operation_inspectable_create( iid, invoker, &args->IUnknown_iface, callback,
                                                     (IAsyncOperation_IInspectable **)out );
    IUnknown_Release( &args->IUnknown_iface );
    return hr;
}

/* BitmapCodecInformation */

struct codec_info
{
    IBitmapCodecInformation IBitmapCodecInformation_iface;
    LONG ref;
    GUID id;
    HSTRING name;
};

static inline struct codec_info *impl_from_IBitmapCodecInformation( IBitmapCodecInformation *iface )
{
    return CONTAINING_RECORD( iface, struct codec_info, IBitmapCodecInformation_iface );
}

static HRESULT WINAPI codec_info_QueryInterface( IBitmapCodecInformation *iface, REFIID iid, void **out )
{
    struct codec_info *impl = impl_from_IBitmapCodecInformation( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBitmapCodecInformation ))
    {
        IBitmapCodecInformation_AddRef( (*out = &impl->IBitmapCodecInformation_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI codec_info_AddRef( IBitmapCodecInformation *iface )
{
    struct codec_info *impl = impl_from_IBitmapCodecInformation( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI codec_info_Release( IBitmapCodecInformation *iface )
{
    struct codec_info *impl = impl_from_IBitmapCodecInformation( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->name );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI codec_info_GetIids( IBitmapCodecInformation *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI codec_info_GetRuntimeClassName( IBitmapCodecInformation *iface, HSTRING *name )
{
    return class_name( RuntimeClass_Windows_Graphics_Imaging_BitmapCodecInformation, name );
}

static HRESULT WINAPI codec_info_GetTrustLevel( IBitmapCodecInformation *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI codec_info_get_CodecId( IBitmapCodecInformation *iface, GUID *value )
{
    struct codec_info *impl = impl_from_IBitmapCodecInformation( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->id;
    return S_OK;
}

static HRESULT WINAPI codec_info_get_FileExtensions( IBitmapCodecInformation *iface, IVectorView_HSTRING **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI codec_info_get_FriendlyName( IBitmapCodecInformation *iface, HSTRING *value )
{
    struct codec_info *impl = impl_from_IBitmapCodecInformation( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl->name, value );
}

static HRESULT WINAPI codec_info_get_MimeTypes( IBitmapCodecInformation *iface, IVectorView_HSTRING **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static const struct IBitmapCodecInformationVtbl codec_info_vtbl =
{
    codec_info_QueryInterface,
    codec_info_AddRef,
    codec_info_Release,
    /* IInspectable methods */
    codec_info_GetIids,
    codec_info_GetRuntimeClassName,
    codec_info_GetTrustLevel,
    /* IBitmapCodecInformation methods */
    codec_info_get_CodecId,
    codec_info_get_FileExtensions,
    codec_info_get_FriendlyName,
    codec_info_get_MimeTypes,
};

static HRESULT create_codec_info( IWICBitmapCodecInfo *info, IBitmapCodecInformation **out )
{
    struct codec_info *impl;
    WCHAR *name = NULL;
    UINT length = 0;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IBitmapCodecInformation_iface.lpVtbl = &codec_info_vtbl;
    impl->ref = 1;
    if (FAILED(hr = IWICBitmapCodecInfo_GetCLSID( info, &impl->id ))) goto failed;
    public_codec_id( &impl->id );
    if (SUCCEEDED(IWICBitmapCodecInfo_GetFriendlyName( info, 0, NULL, &length )) && length &&
        (name = malloc( length * sizeof(WCHAR) )) &&
        SUCCEEDED(IWICBitmapCodecInfo_GetFriendlyName( info, length, name, &length )))
        WindowsCreateString( name, wcslen( name ), &impl->name );
    free( name );
    *out = &impl->IBitmapCodecInformation_iface;
    return S_OK;

failed:
    free( impl );
    return hr;
}

/* PixelDataProvider */

struct pixel_provider
{
    IPixelDataProvider IPixelDataProvider_iface;
    LONG ref;
    BYTE *data;
    UINT32 size;
};

static inline struct pixel_provider *impl_from_IPixelDataProvider( IPixelDataProvider *iface )
{
    return CONTAINING_RECORD( iface, struct pixel_provider, IPixelDataProvider_iface );
}

static HRESULT WINAPI provider_QueryInterface( IPixelDataProvider *iface, REFIID iid, void **out )
{
    struct pixel_provider *impl = impl_from_IPixelDataProvider( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IPixelDataProvider ))
    {
        IPixelDataProvider_AddRef( (*out = &impl->IPixelDataProvider_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI provider_AddRef( IPixelDataProvider *iface )
{
    struct pixel_provider *impl = impl_from_IPixelDataProvider( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI provider_Release( IPixelDataProvider *iface )
{
    struct pixel_provider *impl = impl_from_IPixelDataProvider( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        CoTaskMemFree( impl->data );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI provider_GetIids( IPixelDataProvider *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI provider_GetRuntimeClassName( IPixelDataProvider *iface, HSTRING *name )
{
    return class_name( RuntimeClass_Windows_Graphics_Imaging_PixelDataProvider, name );
}

static HRESULT WINAPI provider_GetTrustLevel( IPixelDataProvider *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI provider_DetachPixelData( IPixelDataProvider *iface, UINT32 *size, BYTE **data )
{
    struct pixel_provider *impl = impl_from_IPixelDataProvider( iface );
    BYTE *pixels;

    TRACE( "iface %p, size %p, data %p.\n", iface, size, data );

    if (!size || !data) return E_POINTER;
    /* a second call clears the data pointer and leaves the size alone (host probes) */
    if (!(pixels = InterlockedExchangePointer( (void **)&impl->data, NULL )))
    {
        *data = NULL;
        return E_FAIL;
    }
    *size = impl->size;
    *data = pixels;
    return S_OK;
}

static const struct IPixelDataProviderVtbl provider_vtbl =
{
    provider_QueryInterface,
    provider_AddRef,
    provider_Release,
    /* IInspectable methods */
    provider_GetIids,
    provider_GetRuntimeClassName,
    provider_GetTrustLevel,
    /* IPixelDataProvider methods */
    provider_DetachPixelData,
};

/* takes the pixels */
static HRESULT create_pixel_provider( BYTE *data, UINT32 size, IPixelDataProvider **out )
{
    struct pixel_provider *impl;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        CoTaskMemFree( data );
        return E_OUTOFMEMORY;
    }
    impl->IPixelDataProvider_iface.lpVtbl = &provider_vtbl;
    impl->ref = 1;
    impl->data = data;
    impl->size = size;
    *out = &impl->IPixelDataProvider_iface;
    return S_OK;
}

/* BitmapTransform */

struct transform
{
    IBitmapTransform IBitmapTransform_iface;
    LONG ref;
    SRWLOCK lock;
    struct transform_state state;
};

static inline struct transform *impl_from_IBitmapTransform( IBitmapTransform *iface )
{
    return CONTAINING_RECORD( iface, struct transform, IBitmapTransform_iface );
}

static HRESULT WINAPI transform_QueryInterface( IBitmapTransform *iface, REFIID iid, void **out )
{
    struct transform *impl = impl_from_IBitmapTransform( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBitmapTransform ))
    {
        IBitmapTransform_AddRef( (*out = &impl->IBitmapTransform_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI transform_AddRef( IBitmapTransform *iface )
{
    struct transform *impl = impl_from_IBitmapTransform( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI transform_Release( IBitmapTransform *iface )
{
    struct transform *impl = impl_from_IBitmapTransform( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI transform_GetIids( IBitmapTransform *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI transform_GetRuntimeClassName( IBitmapTransform *iface, HSTRING *name )
{
    return class_name( RuntimeClass_Windows_Graphics_Imaging_BitmapTransform, name );
}

static HRESULT WINAPI transform_GetTrustLevel( IBitmapTransform *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

#define TRANSFORM_GET( name, type, member )                                                     \
    static HRESULT WINAPI transform_get_##name( IBitmapTransform *iface, type *value )          \
    {                                                                                           \
        struct transform *impl = impl_from_IBitmapTransform( iface );                           \
        TRACE( "iface %p, value %p.\n", iface, value );                                         \
        if (!value) return E_POINTER;                                                           \
        AcquireSRWLockShared( &impl->lock );                                                    \
        *value = impl->state.member;                                                            \
        ReleaseSRWLockShared( &impl->lock );                                                    \
        return S_OK;                                                                            \
    }

#define TRANSFORM_PUT( name, type, member, valid )                                              \
    static HRESULT WINAPI transform_put_##name( IBitmapTransform *iface, type value )           \
    {                                                                                           \
        struct transform *impl = impl_from_IBitmapTransform( iface );                           \
        TRACE( "iface %p.\n", iface );                                                          \
        if (!(valid)) return E_INVALIDARG;                                                      \
        AcquireSRWLockExclusive( &impl->lock );                                                 \
        impl->state.member = value;                                                             \
        ReleaseSRWLockExclusive( &impl->lock );                                                 \
        return S_OK;                                                                            \
    }

TRANSFORM_GET( ScaledWidth, UINT32, width )
TRANSFORM_PUT( ScaledWidth, UINT32, width, TRUE )
TRANSFORM_GET( ScaledHeight, UINT32, height )
TRANSFORM_PUT( ScaledHeight, UINT32, height, TRUE )
TRANSFORM_GET( InterpolationMode, BitmapInterpolationMode, mode )
TRANSFORM_PUT( InterpolationMode, BitmapInterpolationMode, mode, (UINT)value <= BitmapInterpolationMode_Fant )
TRANSFORM_GET( Flip, BitmapFlip, flip )
TRANSFORM_PUT( Flip, BitmapFlip, flip, (UINT)value <= BitmapFlip_Vertical )
TRANSFORM_GET( Rotation, BitmapRotation, rotation )
TRANSFORM_PUT( Rotation, BitmapRotation, rotation, (UINT)value <= BitmapRotation_Clockwise270Degrees )
TRANSFORM_GET( Bounds, BitmapBounds, bounds )
TRANSFORM_PUT( Bounds, BitmapBounds, bounds, TRUE )

static const struct IBitmapTransformVtbl transform_vtbl =
{
    transform_QueryInterface,
    transform_AddRef,
    transform_Release,
    /* IInspectable methods */
    transform_GetIids,
    transform_GetRuntimeClassName,
    transform_GetTrustLevel,
    /* IBitmapTransform methods */
    transform_get_ScaledWidth,
    transform_put_ScaledWidth,
    transform_get_ScaledHeight,
    transform_put_ScaledHeight,
    transform_get_InterpolationMode,
    transform_put_InterpolationMode,
    transform_get_Flip,
    transform_put_Flip,
    transform_get_Rotation,
    transform_put_Rotation,
    transform_get_Bounds,
    transform_put_Bounds,
};

static HRESULT create_transform( IBitmapTransform **out )
{
    struct transform *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IBitmapTransform_iface.lpVtbl = &transform_vtbl;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    *out = &impl->IBitmapTransform_iface;
    return S_OK;
}

/* BitmapFrame, alone or as part of a BitmapDecoder */

struct frame_core
{
    IBitmapFrame IBitmapFrame_iface;
    IBitmapFrameWithSoftwareBitmap IBitmapFrameWithSoftwareBitmap_iface;
    IInspectable *outer;
    IWICBitmapFrameDecode *wic;
};

DEFINE_IINSPECTABLE_( frame, IBitmapFrame, struct frame_core, frame_from_IBitmapFrame, IBitmapFrame_iface, impl->outer )

static HRESULT WINAPI frame_GetThumbnailAsync( IBitmapFrame *iface, IAsyncOperation_ImageStream **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI frame_get_BitmapProperties( IBitmapFrame *iface, IBitmapPropertiesView **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI frame_get_BitmapPixelFormat( IBitmapFrame *iface, BitmapPixelFormat *value )
{
    struct frame_core *impl = frame_from_IBitmapFrame( iface );
    BitmapAlphaMode alpha;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    source_format( (IWICBitmapSource *)impl->wic, value, &alpha );
    return S_OK;
}

static HRESULT WINAPI frame_get_BitmapAlphaMode( IBitmapFrame *iface, BitmapAlphaMode *value )
{
    struct frame_core *impl = frame_from_IBitmapFrame( iface );
    BitmapPixelFormat format;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    source_format( (IWICBitmapSource *)impl->wic, &format, value );
    return S_OK;
}

static HRESULT frame_get_dpi( struct frame_core *impl, double *value, BOOL is_x )
{
    double x = 96.0, y = 96.0;
    HRESULT hr;

    if (!value) return E_POINTER;
    hr = IWICBitmapFrameDecode_GetResolution( impl->wic, &x, &y );
    *value = is_x ? x : y;
    return hr;
}

static HRESULT WINAPI frame_get_DpiX( IBitmapFrame *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return frame_get_dpi( frame_from_IBitmapFrame( iface ), value, TRUE );
}

static HRESULT WINAPI frame_get_DpiY( IBitmapFrame *iface, DOUBLE *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return frame_get_dpi( frame_from_IBitmapFrame( iface ), value, FALSE );
}

static HRESULT frame_get_size( struct frame_core *impl, UINT32 *value, BOOL width )
{
    UINT w = 0, h = 0;
    HRESULT hr;

    if (!value) return E_POINTER;
    hr = IWICBitmapFrameDecode_GetSize( impl->wic, &w, &h );
    *value = width ? w : h;
    return hr;
}

static HRESULT WINAPI frame_get_PixelWidth( IBitmapFrame *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return frame_get_size( frame_from_IBitmapFrame( iface ), value, TRUE );
}

static HRESULT WINAPI frame_get_PixelHeight( IBitmapFrame *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return frame_get_size( frame_from_IBitmapFrame( iface ), value, FALSE );
}

/* FIXME: EXIF orientation is not read, so the oriented size is the stored size */
static HRESULT WINAPI frame_get_OrientedPixelWidth( IBitmapFrame *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return frame_get_size( frame_from_IBitmapFrame( iface ), value, TRUE );
}

static HRESULT WINAPI frame_get_OrientedPixelHeight( IBitmapFrame *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return frame_get_size( frame_from_IBitmapFrame( iface ), value, FALSE );
}

static HRESULT pixel_data_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct async_args *args = impl_from_IUnknown( param );
    IPixelDataProvider *provider;
    UINT32 width, height;
    BYTE *data;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    if (FAILED(hr = transform_pixels( args->source, args->format, args->alpha, &args->transform, &data, &width, &height )))
        return hr;
    if (FAILED(hr = create_pixel_provider( data, width * height * format_bytes( args->format ), &provider ))) return hr;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)provider;
    return S_OK;
}

static HRESULT software_bitmap_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct async_args *args = impl_from_IUnknown( param );
    double dpi_x = 96.0, dpi_y = 96.0;
    ISoftwareBitmap *bitmap;
    UINT32 width, height;
    IWICBitmap *wic;
    BYTE *data;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    if (FAILED(hr = transform_pixels( args->source, args->format, args->alpha, &args->transform, &data, &width, &height )))
        return hr;
    IWICBitmapSource_GetResolution( args->source, &dpi_x, &dpi_y );
    hr = create_wic_bitmap( data, args->format, args->alpha, width, height, dpi_x, dpi_y, &wic );
    CoTaskMemFree( data );
    if (FAILED(hr)) return hr;
    hr = create_software_bitmap_from_wic( wic, &bitmap );
    IWICBitmap_Release( wic );
    if (FAILED(hr)) return hr;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)bitmap;
    return S_OK;
}

static HRESULT frame_start( struct frame_core *impl, BOOL default_format, BitmapPixelFormat format,
                            BitmapAlphaMode alpha, IBitmapTransform *transform, const GUID *iid,
                            async_operation_callback callback, void *out )
{
    struct async_args *args;

    if (!out) return E_POINTER;
    if (default_format) source_format( (IWICBitmapSource *)impl->wic, &format, &alpha );
    else if (!wic_format( format, alpha )) return E_INVALIDARG;

    if (!(args = create_args( (IUnknown *)impl->outer ))) return E_OUTOFMEMORY;
    IWICBitmapFrameDecode_AddRef( impl->wic );
    args->source = (IWICBitmapSource *)impl->wic;
    args->format = format;
    args->alpha = alpha;
    read_transform( transform, &args->transform );
    return start_operation( iid, (IUnknown *)impl->outer, args, callback, out );
}

static HRESULT WINAPI frame_GetPixelDataAsync( IBitmapFrame *iface, IAsyncOperation_PixelDataProvider **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );
    return frame_start( frame_from_IBitmapFrame( iface ), TRUE, 0, 0, NULL, &IID_IAsyncOperation_PixelDataProvider,
                        pixel_data_async, operation );
}

static HRESULT WINAPI frame_GetPixelDataTransformedAsync( IBitmapFrame *iface, BitmapPixelFormat format,
        BitmapAlphaMode alpha, IBitmapTransform *transform, ExifOrientationMode orientation,
        ColorManagementMode color, IAsyncOperation_PixelDataProvider **operation )
{
    TRACE( "iface %p, format %d, alpha %d, transform %p, orientation %d, color %d, operation %p.\n", iface, format,
           alpha, transform, orientation, color, operation );
    if (orientation == ExifOrientationMode_RespectExifOrientation) FIXME( "EXIF orientation not read.\n" );
    if (color == ColorManagementMode_ColorManageToSRgb) FIXME( "no color management.\n" );
    return frame_start( frame_from_IBitmapFrame( iface ), FALSE, format, alpha, transform,
                        &IID_IAsyncOperation_PixelDataProvider, pixel_data_async, operation );
}

static const struct IBitmapFrameVtbl frame_vtbl =
{
    frame_QueryInterface,
    frame_AddRef,
    frame_Release,
    /* IInspectable methods */
    frame_GetIids,
    frame_GetRuntimeClassName,
    frame_GetTrustLevel,
    /* IBitmapFrame methods */
    frame_GetThumbnailAsync,
    frame_get_BitmapProperties,
    frame_get_BitmapPixelFormat,
    frame_get_BitmapAlphaMode,
    frame_get_DpiX,
    frame_get_DpiY,
    frame_get_PixelWidth,
    frame_get_PixelHeight,
    frame_get_OrientedPixelWidth,
    frame_get_OrientedPixelHeight,
    frame_GetPixelDataAsync,
    frame_GetPixelDataTransformedAsync,
};

DEFINE_IINSPECTABLE_( frame_bitmap, IBitmapFrameWithSoftwareBitmap, struct frame_core,
                      frame_from_IBitmapFrameWithSoftwareBitmap, IBitmapFrameWithSoftwareBitmap_iface, impl->outer )

static HRESULT WINAPI frame_bitmap_GetSoftwareBitmapAsync( IBitmapFrameWithSoftwareBitmap *iface,
                                                           IAsyncOperation_SoftwareBitmap **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );
    return frame_start( frame_from_IBitmapFrameWithSoftwareBitmap( iface ), TRUE, 0, 0, NULL,
                        &IID_IAsyncOperation_SoftwareBitmap, software_bitmap_async, operation );
}

static HRESULT WINAPI frame_bitmap_GetSoftwareBitmapConvertedAsync( IBitmapFrameWithSoftwareBitmap *iface,
        BitmapPixelFormat format, BitmapAlphaMode alpha, IAsyncOperation_SoftwareBitmap **operation )
{
    TRACE( "iface %p, format %d, alpha %d, operation %p.\n", iface, format, alpha, operation );
    return frame_start( frame_from_IBitmapFrameWithSoftwareBitmap( iface ), FALSE, format, alpha, NULL,
                        &IID_IAsyncOperation_SoftwareBitmap, software_bitmap_async, operation );
}

static HRESULT WINAPI frame_bitmap_GetSoftwareBitmapTransformedAsync( IBitmapFrameWithSoftwareBitmap *iface,
        BitmapPixelFormat format, BitmapAlphaMode alpha, IBitmapTransform *transform, ExifOrientationMode orientation,
        ColorManagementMode color, IAsyncOperation_SoftwareBitmap **operation )
{
    TRACE( "iface %p, format %d, alpha %d, transform %p, orientation %d, color %d, operation %p.\n", iface, format,
           alpha, transform, orientation, color, operation );
    if (orientation == ExifOrientationMode_RespectExifOrientation) FIXME( "EXIF orientation not read.\n" );
    if (color == ColorManagementMode_ColorManageToSRgb) FIXME( "no color management.\n" );
    return frame_start( frame_from_IBitmapFrameWithSoftwareBitmap( iface ), FALSE, format, alpha, transform,
                        &IID_IAsyncOperation_SoftwareBitmap, software_bitmap_async, operation );
}

static const struct IBitmapFrameWithSoftwareBitmapVtbl frame_bitmap_vtbl =
{
    frame_bitmap_QueryInterface,
    frame_bitmap_AddRef,
    frame_bitmap_Release,
    /* IInspectable methods */
    frame_bitmap_GetIids,
    frame_bitmap_GetRuntimeClassName,
    frame_bitmap_GetTrustLevel,
    /* IBitmapFrameWithSoftwareBitmap methods */
    frame_bitmap_GetSoftwareBitmapAsync,
    frame_bitmap_GetSoftwareBitmapConvertedAsync,
    frame_bitmap_GetSoftwareBitmapTransformedAsync,
};

static void frame_core_init( struct frame_core *core, IInspectable *outer, IWICBitmapFrameDecode *wic )
{
    core->IBitmapFrame_iface.lpVtbl = &frame_vtbl;
    core->IBitmapFrameWithSoftwareBitmap_iface.lpVtbl = &frame_bitmap_vtbl;
    core->outer = outer;
    core->wic = wic;
}

static BOOL frame_core_query( struct frame_core *core, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IBitmapFrame ))
    {
        IBitmapFrame_AddRef( (*out = &core->IBitmapFrame_iface) );
        return TRUE;
    }
    if (IsEqualGUID( iid, &IID_IBitmapFrameWithSoftwareBitmap ))
    {
        IBitmapFrameWithSoftwareBitmap_AddRef( (*out = &core->IBitmapFrameWithSoftwareBitmap_iface) );
        return TRUE;
    }
    return FALSE;
}

struct bitmap_frame
{
    IInspectable IInspectable_iface;
    struct frame_core frame;
    LONG ref;
};

static inline struct bitmap_frame *impl_from_IInspectable( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct bitmap_frame, IInspectable_iface );
}

static HRESULT WINAPI bitmap_frame_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct bitmap_frame *impl = impl_from_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ))
    {
        IInspectable_AddRef( (*out = &impl->IInspectable_iface) );
        return S_OK;
    }
    if (frame_core_query( &impl->frame, iid, out )) return S_OK;
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI bitmap_frame_AddRef( IInspectable *iface )
{
    struct bitmap_frame *impl = impl_from_IInspectable( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI bitmap_frame_Release( IInspectable *iface )
{
    struct bitmap_frame *impl = impl_from_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IWICBitmapFrameDecode_Release( impl->frame.wic );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI bitmap_frame_GetIids( IInspectable *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI bitmap_frame_GetRuntimeClassName( IInspectable *iface, HSTRING *name )
{
    return class_name( RuntimeClass_Windows_Graphics_Imaging_BitmapFrame, name );
}

static HRESULT WINAPI bitmap_frame_GetTrustLevel( IInspectable *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static const struct IInspectableVtbl bitmap_frame_vtbl =
{
    bitmap_frame_QueryInterface,
    bitmap_frame_AddRef,
    bitmap_frame_Release,
    bitmap_frame_GetIids,
    bitmap_frame_GetRuntimeClassName,
    bitmap_frame_GetTrustLevel,
};

/* takes the WIC frame */
static HRESULT create_bitmap_frame( IWICBitmapFrameDecode *wic, IBitmapFrame **out )
{
    struct bitmap_frame *impl;

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IWICBitmapFrameDecode_Release( wic );
        return E_OUTOFMEMORY;
    }
    impl->IInspectable_iface.lpVtbl = &bitmap_frame_vtbl;
    impl->ref = 1;
    frame_core_init( &impl->frame, &impl->IInspectable_iface, wic );
    *out = &impl->frame.IBitmapFrame_iface;
    return S_OK;
}

/* BitmapDecoder */

struct decoder
{
    IBitmapDecoder IBitmapDecoder_iface;
    struct frame_core frame;
    LONG ref;
    IWICBitmapDecoder *wic;
    IStream *stream;
};

static inline struct decoder *impl_from_IBitmapDecoder( IBitmapDecoder *iface )
{
    return CONTAINING_RECORD( iface, struct decoder, IBitmapDecoder_iface );
}

static HRESULT WINAPI decoder_QueryInterface( IBitmapDecoder *iface, REFIID iid, void **out )
{
    struct decoder *impl = impl_from_IBitmapDecoder( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBitmapDecoder ))
    {
        IBitmapDecoder_AddRef( (*out = &impl->IBitmapDecoder_iface) );
        return S_OK;
    }
    if (frame_core_query( &impl->frame, iid, out )) return S_OK;
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI decoder_AddRef( IBitmapDecoder *iface )
{
    struct decoder *impl = impl_from_IBitmapDecoder( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI decoder_Release( IBitmapDecoder *iface )
{
    struct decoder *impl = impl_from_IBitmapDecoder( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        IWICBitmapFrameDecode_Release( impl->frame.wic );
        IWICBitmapDecoder_Release( impl->wic );
        IStream_Release( impl->stream );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI decoder_GetIids( IBitmapDecoder *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI decoder_GetRuntimeClassName( IBitmapDecoder *iface, HSTRING *name )
{
    return class_name( RuntimeClass_Windows_Graphics_Imaging_BitmapDecoder, name );
}

static HRESULT WINAPI decoder_GetTrustLevel( IBitmapDecoder *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI decoder_get_BitmapContainerProperties( IBitmapDecoder *iface, IBitmapPropertiesView **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI decoder_get_DecoderInformation( IBitmapDecoder *iface, IBitmapCodecInformation **value )
{
    struct decoder *impl = impl_from_IBitmapDecoder( iface );
    IWICBitmapDecoderInfo *info;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = IWICBitmapDecoder_GetDecoderInfo( impl->wic, &info ))) return hr;
    hr = create_codec_info( (IWICBitmapCodecInfo *)info, value );
    IWICBitmapDecoderInfo_Release( info );
    return hr;
}

static HRESULT WINAPI decoder_get_FrameCount( IBitmapDecoder *iface, UINT32 *value )
{
    struct decoder *impl = impl_from_IBitmapDecoder( iface );
    UINT count = 0;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    hr = IWICBitmapDecoder_GetFrameCount( impl->wic, &count );
    *value = count;
    return hr;
}

static HRESULT WINAPI decoder_GetPreviewAsync( IBitmapDecoder *iface, IAsyncOperation_ImageStream **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT frame_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct async_args *args = impl_from_IUnknown( param );
    IWICBitmapFrameDecode *wic;
    IBitmapFrame *frame;
    UINT count = 0;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    if (FAILED(hr = IWICBitmapDecoder_GetFrameCount( args->decoder, &count ))) return hr;
    if (args->index >= count) return WINCODEC_ERR_FRAMEMISSING;
    if (FAILED(hr = IWICBitmapDecoder_GetFrame( args->decoder, args->index, &wic ))) return hr;
    if (FAILED(hr = create_bitmap_frame( wic, &frame ))) return hr;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)frame;
    return S_OK;
}

static HRESULT WINAPI decoder_GetFrameAsync( IBitmapDecoder *iface, UINT32 index, IAsyncOperation_BitmapFrame **operation )
{
    struct decoder *impl = impl_from_IBitmapDecoder( iface );
    struct async_args *args;

    TRACE( "iface %p, index %u, operation %p.\n", iface, index, operation );

    if (!operation) return E_POINTER;
    if (!(args = create_args( (IUnknown *)iface ))) return E_OUTOFMEMORY;
    IWICBitmapDecoder_AddRef( (args->decoder = impl->wic) );
    args->index = index;
    return start_operation( &IID_IAsyncOperation_BitmapFrame, (IUnknown *)iface, args, frame_async, operation );
}

static const struct IBitmapDecoderVtbl decoder_vtbl =
{
    decoder_QueryInterface,
    decoder_AddRef,
    decoder_Release,
    /* IInspectable methods */
    decoder_GetIids,
    decoder_GetRuntimeClassName,
    decoder_GetTrustLevel,
    /* IBitmapDecoder methods */
    decoder_get_BitmapContainerProperties,
    decoder_get_DecoderInformation,
    decoder_get_FrameCount,
    decoder_GetPreviewAsync,
    decoder_GetFrameAsync,
};

static HRESULT open_stream( IRandomAccessStream *stream, IStream **out )
{
    return CreateStreamOverRandomAccessStream( (IUnknown *)stream, &IID_IStream, (void **)out );
}

static HRESULT create_decoder( const GUID *id, IRandomAccessStream *stream, IBitmapDecoder **out )
{
    IWICImagingFactory *factory = get_wic_factory();
    IWICBitmapDecoder *wic = NULL;
    IWICBitmapFrameDecode *frame;
    struct decoder *impl;
    IStream *wrapper;
    HRESULT hr;

    if (!factory) return E_FAIL;
    if (FAILED(hr = open_stream( stream, &wrapper ))) return hr;

    if (id)
    {
        IWICBitmapDecoderInfo *decoder_info;
        IWICComponentInfo *info;
        GUID clsid;

        wic_codec_id( id, &clsid );
        if (SUCCEEDED(hr = IWICImagingFactory_CreateComponentInfo( factory, &clsid, &info )))
        {
            if (SUCCEEDED(hr = IWICComponentInfo_QueryInterface( info, &IID_IWICBitmapDecoderInfo, (void **)&decoder_info )))
            {
                hr = IWICBitmapDecoderInfo_CreateInstance( decoder_info, &wic );
                IWICBitmapDecoderInfo_Release( decoder_info );
            }
            else hr = WINCODEC_ERR_COMPONENTNOTFOUND;
            IWICComponentInfo_Release( info );
        }
        if (SUCCEEDED(hr) && FAILED(hr = IWICBitmapDecoder_Initialize( wic, wrapper, WICDecodeMetadataCacheOnDemand )))
        {
            IWICBitmapDecoder_Release( wic );
            wic = NULL;
        }
    }
    else hr = IWICImagingFactory_CreateDecoderFromStream( factory, wrapper, NULL, WICDecodeMetadataCacheOnDemand, &wic );

    if (SUCCEEDED(hr) && FAILED(hr = IWICBitmapDecoder_GetFrame( wic, 0, &frame )))
    {
        IWICBitmapDecoder_Release( wic );
        wic = NULL;
    }
    if (FAILED(hr))
    {
        WARN( "no decoder, hr %#lx.\n", hr );
        IStream_Release( wrapper );
        return hr;
    }

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IWICBitmapFrameDecode_Release( frame );
        IWICBitmapDecoder_Release( wic );
        IStream_Release( wrapper );
        return E_OUTOFMEMORY;
    }
    impl->IBitmapDecoder_iface.lpVtbl = &decoder_vtbl;
    impl->ref = 1;
    impl->wic = wic;
    impl->stream = wrapper;
    frame_core_init( &impl->frame, (IInspectable *)&impl->IBitmapDecoder_iface, frame );
    *out = &impl->IBitmapDecoder_iface;
    return S_OK;
}

/* BitmapEncoder */

struct encoder
{
    IBitmapEncoder IBitmapEncoder_iface;
    IBitmapEncoderWithSoftwareBitmap IBitmapEncoderWithSoftwareBitmap_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    IWICBitmapEncoder *wic;
    IStream *stream;
    IBitmapTransform *transform;
    IWICBitmap *pending;        /* the frame's pixels, until a flush writes them */
    BitmapPixelFormat format;
    BitmapAlphaMode alpha;
    BOOL flushed;
    boolean thumbnail;
    UINT32 thumbnail_width;
    UINT32 thumbnail_height;
};

static inline struct encoder *impl_from_IBitmapEncoder( IBitmapEncoder *iface )
{
    return CONTAINING_RECORD( iface, struct encoder, IBitmapEncoder_iface );
}

static HRESULT WINAPI encoder_QueryInterface( IBitmapEncoder *iface, REFIID iid, void **out )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBitmapEncoder ))
    {
        IBitmapEncoder_AddRef( (*out = &impl->IBitmapEncoder_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IBitmapEncoderWithSoftwareBitmap ))
    {
        IBitmapEncoderWithSoftwareBitmap_AddRef( (*out = &impl->IBitmapEncoderWithSoftwareBitmap_iface) );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI encoder_AddRef( IBitmapEncoder *iface )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI encoder_Release( IBitmapEncoder *iface )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        if (impl->pending) IWICBitmap_Release( impl->pending );
        IBitmapTransform_Release( impl->transform );
        IWICBitmapEncoder_Release( impl->wic );
        IStream_Release( impl->stream );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI encoder_GetIids( IBitmapEncoder *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoder_GetRuntimeClassName( IBitmapEncoder *iface, HSTRING *name )
{
    return class_name( RuntimeClass_Windows_Graphics_Imaging_BitmapEncoder, name );
}

static HRESULT WINAPI encoder_GetTrustLevel( IBitmapEncoder *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI encoder_get_EncoderInformation( IBitmapEncoder *iface, IBitmapCodecInformation **value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    IWICBitmapEncoderInfo *info;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = IWICBitmapEncoder_GetEncoderInfo( impl->wic, &info ))) return hr;
    hr = create_codec_info( (IWICBitmapCodecInfo *)info, value );
    IWICBitmapEncoderInfo_Release( info );
    return hr;
}

static HRESULT WINAPI encoder_get_BitmapProperties( IBitmapEncoder *iface, IBitmapProperties **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoder_get_BitmapContainerProperties( IBitmapEncoder *iface, IBitmapProperties **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoder_get_IsThumbnailGenerated( IBitmapEncoder *iface, boolean *value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->thumbnail;
    return S_OK;
}

static HRESULT WINAPI encoder_put_IsThumbnailGenerated( IBitmapEncoder *iface, boolean value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if (value) FIXME( "thumbnails are not written.\n" );
    impl->thumbnail = value;
    return S_OK;
}

static HRESULT WINAPI encoder_get_GeneratedThumbnailWidth( IBitmapEncoder *iface, UINT32 *value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->thumbnail_width;
    return S_OK;
}

static HRESULT WINAPI encoder_put_GeneratedThumbnailWidth( IBitmapEncoder *iface, UINT32 value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    impl->thumbnail_width = value;
    return S_OK;
}

static HRESULT WINAPI encoder_get_GeneratedThumbnailHeight( IBitmapEncoder *iface, UINT32 *value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl->thumbnail_height;
    return S_OK;
}

static HRESULT WINAPI encoder_put_GeneratedThumbnailHeight( IBitmapEncoder *iface, UINT32 value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    TRACE( "iface %p, value %u.\n", iface, value );
    impl->thumbnail_height = value;
    return S_OK;
}

static HRESULT WINAPI encoder_get_BitmapTransform( IBitmapEncoder *iface, IBitmapTransform **value )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    IBitmapTransform_AddRef( (*value = impl->transform) );
    return S_OK;
}

static void encoder_set_pending( struct encoder *impl, IWICBitmap *bitmap, BitmapPixelFormat format,
                                 BitmapAlphaMode alpha )
{
    IWICBitmap *old;

    EnterCriticalSection( &impl->cs );
    old = impl->pending;
    impl->pending = bitmap;
    impl->format = format;
    impl->alpha = alpha;
    LeaveCriticalSection( &impl->cs );
    if (old) IWICBitmap_Release( old );
}

static HRESULT WINAPI encoder_SetPixelData( IBitmapEncoder *iface, BitmapPixelFormat format, BitmapAlphaMode alpha,
                                            UINT32 width, UINT32 height, DOUBLE dpi_x, DOUBLE dpi_y, UINT32 size,
                                            BYTE *pixels )
{
    struct encoder *impl = impl_from_IBitmapEncoder( iface );
    IWICBitmap *bitmap;
    HRESULT hr;

    TRACE( "iface %p, format %d, alpha %d, width %u, height %u, dpi_x %f, dpi_y %f, size %u, pixels %p.\n", iface,
           format, alpha, width, height, dpi_x, dpi_y, size, pixels );

    if (!wic_format( format, alpha ) || !width || !height) return E_INVALIDARG;
    if ((UINT64)width * height * format_bytes( format ) > size) return WINCODEC_ERR_INSUFFICIENTBUFFER;
    if (!pixels) return E_POINTER;
    if (FAILED(hr = create_wic_bitmap( pixels, format, alpha, width, height, dpi_x, dpi_y, &bitmap ))) return hr;
    encoder_set_pending( impl, bitmap, format, alpha );
    return S_OK;
}

static HRESULT WINAPI encoder_GoToNextFrameAsync( IBitmapEncoder *iface, IAsyncAction **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoder_GoToNextFrameWithEncodingOptionsAsync( IBitmapEncoder *iface,
        IIterable_IKeyValuePair_HSTRING_BitmapTypedValue *options, IAsyncAction **operation )
{
    FIXME( "iface %p, options %p, operation %p stub!\n", iface, options, operation );
    return E_NOTIMPL;
}

static HRESULT write_frame( struct encoder *impl, IWICBitmap *pending, BitmapPixelFormat format,
                            BitmapAlphaMode alpha, const struct transform_state *state )
{
    const GUID *source_format = wic_format( format, alpha );
    IWICImagingFactory *factory = get_wic_factory();
    double dpi_x = 96.0, dpi_y = 96.0;
    IWICBitmapFrameEncode *frame;
    IPropertyBag2 *options = NULL;
    UINT32 width, height, bpp = format_bytes( format );
    WICPixelFormatGUID target;
    BYTE *pixels;
    HRESULT hr;

    if (FAILED(hr = transform_pixels( (IWICBitmapSource *)pending, format, alpha, state, &pixels, &width, &height )))
        return hr;
    IWICBitmap_GetResolution( pending, &dpi_x, &dpi_y );

    if (FAILED(hr = IWICBitmapEncoder_CreateNewFrame( impl->wic, &frame, &options ))) goto done;
    target = *source_format;
    if (SUCCEEDED(hr = IWICBitmapFrameEncode_Initialize( frame, options )) &&
        SUCCEEDED(hr = IWICBitmapFrameEncode_SetSize( frame, width, height )) &&
        SUCCEEDED(hr = IWICBitmapFrameEncode_SetResolution( frame, dpi_x, dpi_y )) &&
        SUCCEEDED(hr = IWICBitmapFrameEncode_SetPixelFormat( frame, &target )))
    {
        if (IsEqualGUID( &target, source_format ))
            hr = IWICBitmapFrameEncode_WritePixels( frame, height, width * bpp, width * height * bpp, pixels );
        else
        {
            IWICBitmapSource *converted;
            IWICBitmap *bitmap;

            TRACE( "the codec takes %s.\n", debugstr_guid( &target ) );
            if (SUCCEEDED(hr = IWICImagingFactory_CreateBitmapFromMemory( factory, width, height, source_format,
                                                                          width * bpp, width * height * bpp, pixels,
                                                                          &bitmap )))
            {
                if (SUCCEEDED(hr = WICConvertBitmapSource( &target, (IWICBitmapSource *)bitmap, &converted )))
                {
                    hr = IWICBitmapFrameEncode_WriteSource( frame, converted, NULL );
                    IWICBitmapSource_Release( converted );
                }
                IWICBitmap_Release( bitmap );
            }
        }
    }
    if (SUCCEEDED(hr)) hr = IWICBitmapFrameEncode_Commit( frame );
    if (SUCCEEDED(hr)) hr = IWICBitmapEncoder_Commit( impl->wic );
    if (options) IPropertyBag2_Release( options );
    IWICBitmapFrameEncode_Release( frame );

done:
    CoTaskMemFree( pixels );
    return hr;
}

static HRESULT flush_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct encoder *impl = impl_from_IBitmapEncoder( (IBitmapEncoder *)invoker );
    struct transform_state state;
    BitmapPixelFormat format;
    BitmapAlphaMode alpha;
    IWICBitmap *pending;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    EnterCriticalSection( &impl->cs );
    if (impl->flushed) hr = WINCODEC_ERR_WRONGSTATE;
    else if (!(pending = impl->pending)) hr = E_FAIL;
    else
    {
        IWICBitmap_AddRef( pending );
        format = impl->format;
        alpha = impl->alpha;
        read_transform( impl->transform, &state );
        if (SUCCEEDED(hr = write_frame( impl, pending, format, alpha, &state ))) impl->flushed = TRUE;
        IWICBitmap_Release( pending );
    }
    LeaveCriticalSection( &impl->cs );

    if (FAILED(hr)) WARN( "flush failed, hr %#lx.\n", hr );
    return hr;
}

static HRESULT WINAPI encoder_FlushAsync( IBitmapEncoder *iface, IAsyncAction **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );
    if (!operation) return E_POINTER;
    return async_action_create( (IUnknown *)iface, flush_async, operation );
}

static const struct IBitmapEncoderVtbl encoder_vtbl =
{
    encoder_QueryInterface,
    encoder_AddRef,
    encoder_Release,
    /* IInspectable methods */
    encoder_GetIids,
    encoder_GetRuntimeClassName,
    encoder_GetTrustLevel,
    /* IBitmapEncoder methods */
    encoder_get_EncoderInformation,
    encoder_get_BitmapProperties,
    encoder_get_BitmapContainerProperties,
    encoder_get_IsThumbnailGenerated,
    encoder_put_IsThumbnailGenerated,
    encoder_get_GeneratedThumbnailWidth,
    encoder_put_GeneratedThumbnailWidth,
    encoder_get_GeneratedThumbnailHeight,
    encoder_put_GeneratedThumbnailHeight,
    encoder_get_BitmapTransform,
    encoder_SetPixelData,
    encoder_GoToNextFrameAsync,
    encoder_GoToNextFrameWithEncodingOptionsAsync,
    encoder_FlushAsync,
};

DEFINE_IINSPECTABLE( encoder_bitmap, IBitmapEncoderWithSoftwareBitmap, struct encoder, IBitmapEncoder_iface )

static HRESULT WINAPI encoder_bitmap_SetSoftwareBitmap( IBitmapEncoderWithSoftwareBitmap *iface, ISoftwareBitmap *bitmap )
{
    struct encoder *impl = impl_from_IBitmapEncoderWithSoftwareBitmap( iface );
    ISoftwareBitmapNative *native;
    BitmapPixelFormat format;
    BitmapAlphaMode alpha;
    IWICBitmap *wic, *copy;
    HRESULT hr;

    TRACE( "iface %p, bitmap %p.\n", iface, bitmap );

    if (!bitmap) return E_POINTER;
    if (FAILED(hr = ISoftwareBitmap_get_BitmapPixelFormat( bitmap, &format ))) return hr;
    if (FAILED(hr = ISoftwareBitmap_get_BitmapAlphaMode( bitmap, &alpha ))) return hr;
    if (!wic_format( format, alpha )) return E_INVALIDARG;
    if (FAILED(hr = ISoftwareBitmap_QueryInterface( bitmap, &IID_ISoftwareBitmapNative, (void **)&native ))) return hr;
    hr = ISoftwareBitmapNative_GetData( native, &IID_IWICBitmap, (void **)&wic );
    ISoftwareBitmapNative_Release( native );
    if (FAILED(hr)) return hr;
    /* the pixels as they are now */
    hr = IWICImagingFactory_CreateBitmapFromSource( get_wic_factory(), (IWICBitmapSource *)wic, WICBitmapCacheOnLoad,
                                                    &copy );
    if (SUCCEEDED(hr))
    {
        double dpi_x = 96.0, dpi_y = 96.0;
        IWICBitmap_GetResolution( wic, &dpi_x, &dpi_y );
        IWICBitmap_SetResolution( copy, dpi_x, dpi_y );
        encoder_set_pending( impl, copy, format, alpha );
    }
    IWICBitmap_Release( wic );
    return hr;
}

static const struct IBitmapEncoderWithSoftwareBitmapVtbl encoder_bitmap_vtbl =
{
    encoder_bitmap_QueryInterface,
    encoder_bitmap_AddRef,
    encoder_bitmap_Release,
    /* IInspectable methods */
    encoder_bitmap_GetIids,
    encoder_bitmap_GetRuntimeClassName,
    encoder_bitmap_GetTrustLevel,
    /* IBitmapEncoderWithSoftwareBitmap methods */
    encoder_bitmap_SetSoftwareBitmap,
};

static HRESULT create_encoder( const GUID *id, IRandomAccessStream *stream, IBitmapEncoder **out )
{
    IWICImagingFactory *factory = get_wic_factory();
    IWICBitmapEncoderInfo *encoder_info;
    IWICBitmapEncoder *wic = NULL;
    IWICComponentInfo *info;
    struct encoder *impl;
    IStream *wrapper;
    HRESULT hr;

    if (!factory) return E_FAIL;
    if (FAILED(hr = IWICImagingFactory_CreateComponentInfo( factory, id, &info ))) return hr;
    if (SUCCEEDED(hr = IWICComponentInfo_QueryInterface( info, &IID_IWICBitmapEncoderInfo, (void **)&encoder_info )))
    {
        hr = IWICBitmapEncoderInfo_CreateInstance( encoder_info, &wic );
        IWICBitmapEncoderInfo_Release( encoder_info );
    }
    else hr = WINCODEC_ERR_COMPONENTNOTFOUND;
    IWICComponentInfo_Release( info );
    if (FAILED(hr)) return hr;

    if (FAILED(hr = open_stream( stream, &wrapper )))
    {
        IWICBitmapEncoder_Release( wic );
        return hr;
    }
    if (FAILED(hr = IWICBitmapEncoder_Initialize( wic, wrapper, WICBitmapEncoderNoCache )) ||
        !(impl = calloc( 1, sizeof(*impl) )))
    {
        IStream_Release( wrapper );
        IWICBitmapEncoder_Release( wic );
        return FAILED(hr) ? hr : E_OUTOFMEMORY;
    }
    impl->IBitmapEncoder_iface.lpVtbl = &encoder_vtbl;
    impl->IBitmapEncoderWithSoftwareBitmap_iface.lpVtbl = &encoder_bitmap_vtbl;
    impl->ref = 1;
    impl->wic = wic;
    impl->stream = wrapper;
    if (FAILED(hr = create_transform( &impl->transform )))
    {
        IStream_Release( wrapper );
        IWICBitmapEncoder_Release( wic );
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": encoder.cs");
    *out = &impl->IBitmapEncoder_iface;
    return S_OK;
}

/* the decoder, encoder and transform factories */

static HRESULT create_async( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct async_args *args = impl_from_IUnknown( param );
    IInspectable *object;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    if (!args->encoder)
        hr = create_decoder( args->has_id ? &args->id : NULL, args->stream, (IBitmapDecoder **)&object );
    else
        hr = create_encoder( &args->id, args->stream, (IBitmapEncoder **)&object );
    if (FAILED(hr)) return hr;
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)object;
    return S_OK;
}

static HRESULT start_create( IUnknown *invoker, const GUID *id, IRandomAccessStream *stream, BOOL encoder,
                             const GUID *iid, void *out )
{
    struct async_args *args;

    if (!stream || !out) return E_POINTER;
    if (!(args = create_args( NULL ))) return E_OUTOFMEMORY;
    IRandomAccessStream_AddRef( (args->stream = stream) );
    if ((args->has_id = !!id)) args->id = *id;
    args->encoder = encoder;
    return start_operation( iid, invoker, args, create_async, out );
}

struct codec_statics
{
    IActivationFactory IActivationFactory_iface;
    IBitmapDecoderStatics IBitmapDecoderStatics_iface;
    IBitmapDecoderStatics2 IBitmapDecoderStatics2_iface;
    IBitmapEncoderStatics IBitmapEncoderStatics_iface;
    IBitmapEncoderStatics2 IBitmapEncoderStatics2_iface;
    const WCHAR *name;
    LONG ref;
};

static inline struct codec_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct codec_statics, IActivationFactory_iface );
}

static struct codec_statics decoder_statics, encoder_statics, transform_statics;

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct codec_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (impl == &decoder_statics && IsEqualGUID( iid, &IID_IBitmapDecoderStatics ))
        *out = &impl->IBitmapDecoderStatics_iface;
    else if (impl == &decoder_statics && IsEqualGUID( iid, &IID_IBitmapDecoderStatics2 ))
        *out = &impl->IBitmapDecoderStatics2_iface;
    else if (impl == &encoder_statics && IsEqualGUID( iid, &IID_IBitmapEncoderStatics ))
        *out = &impl->IBitmapEncoderStatics_iface;
    else if (impl == &encoder_statics && IsEqualGUID( iid, &IID_IBitmapEncoderStatics2 ))
        *out = &impl->IBitmapEncoderStatics2_iface;

    if (*out)
    {
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct codec_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct codec_statics *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return class_name( impl_from_IActivationFactory( iface )->name, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct codec_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    *instance = NULL;
    if (impl != &transform_statics) return E_NOTIMPL;
    return create_transform( (IBitmapTransform **)instance );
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

#define STATICS_ID( pfx, iface_type, name, guid )                                               \
    static HRESULT WINAPI pfx##_get_##name( iface_type *iface, GUID *value )                    \
    {                                                                                           \
        TRACE( "iface %p, value %p.\n", iface, value );                                         \
        if (!value) return E_POINTER;                                                           \
        *value = guid;                                                                          \
        return S_OK;                                                                            \
    }

DEFINE_IINSPECTABLE( decoder_statics, IBitmapDecoderStatics, struct codec_statics, IActivationFactory_iface )

STATICS_ID( decoder_statics, IBitmapDecoderStatics, BmpDecoderId, CLSID_WICBmpDecoder )
STATICS_ID( decoder_statics, IBitmapDecoderStatics, JpegDecoderId, CLSID_WICJpegDecoder )
STATICS_ID( decoder_statics, IBitmapDecoderStatics, PngDecoderId, CLSID_WICPngDecoder2 )
STATICS_ID( decoder_statics, IBitmapDecoderStatics, TiffDecoderId, CLSID_WICTiffDecoder )
STATICS_ID( decoder_statics, IBitmapDecoderStatics, GifDecoderId, CLSID_WICGifDecoder )
STATICS_ID( decoder_statics, IBitmapDecoderStatics, JpegXRDecoderId, CLSID_WICWmpDecoder )
STATICS_ID( decoder_statics, IBitmapDecoderStatics, IcoDecoderId, CLSID_WICIcoDecoder )

static HRESULT WINAPI decoder_statics_GetDecoderInformationEnumerator( IBitmapDecoderStatics *iface,
        IVectorView_BitmapCodecInformation **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI decoder_statics_CreateAsync( IBitmapDecoderStatics *iface, IRandomAccessStream *stream,
                                                   IAsyncOperation_BitmapDecoder **operation )
{
    TRACE( "iface %p, stream %p, operation %p.\n", iface, stream, operation );
    return start_create( (IUnknown *)iface, NULL, stream, FALSE, &IID_IAsyncOperation_BitmapDecoder, operation );
}

static HRESULT WINAPI decoder_statics_CreateWithIdAsync( IBitmapDecoderStatics *iface, GUID id,
        IRandomAccessStream *stream, IAsyncOperation_BitmapDecoder **operation )
{
    TRACE( "iface %p, id %s, stream %p, operation %p.\n", iface, debugstr_guid( &id ), stream, operation );
    return start_create( (IUnknown *)iface, &id, stream, FALSE, &IID_IAsyncOperation_BitmapDecoder, operation );
}

static const struct IBitmapDecoderStaticsVtbl decoder_statics_vtbl =
{
    decoder_statics_QueryInterface,
    decoder_statics_AddRef,
    decoder_statics_Release,
    /* IInspectable methods */
    decoder_statics_GetIids,
    decoder_statics_GetRuntimeClassName,
    decoder_statics_GetTrustLevel,
    /* IBitmapDecoderStatics methods */
    decoder_statics_get_BmpDecoderId,
    decoder_statics_get_JpegDecoderId,
    decoder_statics_get_PngDecoderId,
    decoder_statics_get_TiffDecoderId,
    decoder_statics_get_GifDecoderId,
    decoder_statics_get_JpegXRDecoderId,
    decoder_statics_get_IcoDecoderId,
    decoder_statics_GetDecoderInformationEnumerator,
    decoder_statics_CreateAsync,
    decoder_statics_CreateWithIdAsync,
};

DEFINE_IINSPECTABLE( decoder_statics2, IBitmapDecoderStatics2, struct codec_statics, IActivationFactory_iface )

STATICS_ID( decoder_statics2, IBitmapDecoderStatics2, HeifDecoderId, CLSID_WICHeifDecoder )
STATICS_ID( decoder_statics2, IBitmapDecoderStatics2, WebpDecoderId, CLSID_WICWebpDecoder )

static const struct IBitmapDecoderStatics2Vtbl decoder_statics2_vtbl =
{
    decoder_statics2_QueryInterface,
    decoder_statics2_AddRef,
    decoder_statics2_Release,
    /* IInspectable methods */
    decoder_statics2_GetIids,
    decoder_statics2_GetRuntimeClassName,
    decoder_statics2_GetTrustLevel,
    /* IBitmapDecoderStatics2 methods */
    decoder_statics2_get_HeifDecoderId,
    decoder_statics2_get_WebpDecoderId,
};

DEFINE_IINSPECTABLE( encoder_statics, IBitmapEncoderStatics, struct codec_statics, IActivationFactory_iface )

STATICS_ID( encoder_statics, IBitmapEncoderStatics, BmpEncoderId, CLSID_WICBmpEncoder )
STATICS_ID( encoder_statics, IBitmapEncoderStatics, JpegEncoderId, CLSID_WICJpegEncoder )
STATICS_ID( encoder_statics, IBitmapEncoderStatics, PngEncoderId, CLSID_WICPngEncoder )
STATICS_ID( encoder_statics, IBitmapEncoderStatics, TiffEncoderId, CLSID_WICTiffEncoder )
STATICS_ID( encoder_statics, IBitmapEncoderStatics, GifEncoderId, CLSID_WICGifEncoder )
STATICS_ID( encoder_statics, IBitmapEncoderStatics, JpegXREncoderId, CLSID_WICWmpEncoder )

static HRESULT WINAPI encoder_statics_GetEncoderInformationEnumerator( IBitmapEncoderStatics *iface,
        IVectorView_BitmapCodecInformation **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoder_statics_CreateAsync( IBitmapEncoderStatics *iface, GUID id, IRandomAccessStream *stream,
                                                   IAsyncOperation_BitmapEncoder **operation )
{
    TRACE( "iface %p, id %s, stream %p, operation %p.\n", iface, debugstr_guid( &id ), stream, operation );
    return start_create( (IUnknown *)iface, &id, stream, TRUE, &IID_IAsyncOperation_BitmapEncoder, operation );
}

static HRESULT WINAPI encoder_statics_CreateWithEncodingOptionsAsync( IBitmapEncoderStatics *iface, GUID id,
        IRandomAccessStream *stream, IIterable_IKeyValuePair_HSTRING_BitmapTypedValue *options,
        IAsyncOperation_BitmapEncoder **operation )
{
    FIXME( "iface %p, id %s, stream %p, options %p, operation %p: options ignored.\n", iface, debugstr_guid( &id ),
           stream, options, operation );
    return start_create( (IUnknown *)iface, &id, stream, TRUE, &IID_IAsyncOperation_BitmapEncoder, operation );
}

static HRESULT WINAPI encoder_statics_CreateForTranscodingAsync( IBitmapEncoderStatics *iface,
        IRandomAccessStream *stream, IBitmapDecoder *decoder, IAsyncOperation_BitmapEncoder **operation )
{
    FIXME( "iface %p, stream %p, decoder %p, operation %p stub!\n", iface, stream, decoder, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI encoder_statics_CreateForInPlacePropertyEncodingAsync( IBitmapEncoderStatics *iface,
        IBitmapDecoder *decoder, IAsyncOperation_BitmapEncoder **operation )
{
    FIXME( "iface %p, decoder %p, operation %p stub!\n", iface, decoder, operation );
    return E_NOTIMPL;
}

static const struct IBitmapEncoderStaticsVtbl encoder_statics_vtbl =
{
    encoder_statics_QueryInterface,
    encoder_statics_AddRef,
    encoder_statics_Release,
    /* IInspectable methods */
    encoder_statics_GetIids,
    encoder_statics_GetRuntimeClassName,
    encoder_statics_GetTrustLevel,
    /* IBitmapEncoderStatics methods */
    encoder_statics_get_BmpEncoderId,
    encoder_statics_get_JpegEncoderId,
    encoder_statics_get_PngEncoderId,
    encoder_statics_get_TiffEncoderId,
    encoder_statics_get_GifEncoderId,
    encoder_statics_get_JpegXREncoderId,
    encoder_statics_GetEncoderInformationEnumerator,
    encoder_statics_CreateAsync,
    encoder_statics_CreateWithEncodingOptionsAsync,
    encoder_statics_CreateForTranscodingAsync,
    encoder_statics_CreateForInPlacePropertyEncodingAsync,
};

DEFINE_IINSPECTABLE( encoder_statics2, IBitmapEncoderStatics2, struct codec_statics, IActivationFactory_iface )

STATICS_ID( encoder_statics2, IBitmapEncoderStatics2, HeifEncoderId, CLSID_WICHeifEncoder )

static const struct IBitmapEncoderStatics2Vtbl encoder_statics2_vtbl =
{
    encoder_statics2_QueryInterface,
    encoder_statics2_AddRef,
    encoder_statics2_Release,
    /* IInspectable methods */
    encoder_statics2_GetIids,
    encoder_statics2_GetRuntimeClassName,
    encoder_statics2_GetTrustLevel,
    /* IBitmapEncoderStatics2 methods */
    encoder_statics2_get_HeifEncoderId,
};

static struct codec_statics decoder_statics =
{
    {&factory_vtbl},
    {&decoder_statics_vtbl},
    {&decoder_statics2_vtbl},
    {&encoder_statics_vtbl},
    {&encoder_statics2_vtbl},
    RuntimeClass_Windows_Graphics_Imaging_BitmapDecoder,
    1,
};

static struct codec_statics encoder_statics =
{
    {&factory_vtbl},
    {&decoder_statics_vtbl},
    {&decoder_statics2_vtbl},
    {&encoder_statics_vtbl},
    {&encoder_statics2_vtbl},
    RuntimeClass_Windows_Graphics_Imaging_BitmapEncoder,
    1,
};

static struct codec_statics transform_statics =
{
    {&factory_vtbl},
    {&decoder_statics_vtbl},
    {&decoder_statics2_vtbl},
    {&encoder_statics_vtbl},
    {&encoder_statics2_vtbl},
    RuntimeClass_Windows_Graphics_Imaging_BitmapTransform,
    1,
};

IActivationFactory *bitmap_decoder_factory = &decoder_statics.IActivationFactory_iface;
IActivationFactory *bitmap_encoder_factory = &encoder_statics.IActivationFactory_iface;
IActivationFactory *bitmap_transform_factory = &transform_statics.IActivationFactory_iface;
