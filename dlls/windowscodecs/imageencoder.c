/*
 * IWICImageEncoder: Direct2D images into WIC frames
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

/* The image is drawn on the encoder's Direct2D device into a 32bpp premultiplied BGRA target, read back through a
 * CPU-readable bitmap and written to the frame as a WIC bitmap: the frame converts it to the format it encodes.
 * The caller commits the frame, as with WriteSource. */

#include <stdarg.h>
#include <math.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "d2d1_1.h"

#include "wincodecs_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wincodecs);

struct image_encoder
{
    IWICImageEncoder IWICImageEncoder_iface;
    LONG ref;
    ID2D1Device *device;
};

static inline struct image_encoder *impl_from_IWICImageEncoder(IWICImageEncoder *iface)
{
    return CONTAINING_RECORD(iface, struct image_encoder, IWICImageEncoder_iface);
}

static HRESULT WINAPI image_encoder_QueryInterface(IWICImageEncoder *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (!out) return E_INVALIDARG;
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IWICImageEncoder))
    {
        IWICImageEncoder_AddRef(iface);
        *out = iface;
        return S_OK;
    }
    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI image_encoder_AddRef(IWICImageEncoder *iface)
{
    struct image_encoder *encoder = impl_from_IWICImageEncoder(iface);
    ULONG ref = InterlockedIncrement(&encoder->ref);
    TRACE("iface %p, ref %lu.\n", iface, ref);
    return ref;
}

static ULONG WINAPI image_encoder_Release(IWICImageEncoder *iface)
{
    struct image_encoder *encoder = impl_from_IWICImageEncoder(iface);
    ULONG ref = InterlockedDecrement(&encoder->ref);

    TRACE("iface %p, ref %lu.\n", iface, ref);

    if (!ref)
    {
        ID2D1Device_Release(encoder->device);
        free(encoder);
    }
    return ref;
}

/* the image as a 32bpp premultiplied BGRA WIC bitmap: the area of the parameters (Left and Top in DIPs, like the
 * coordinates Direct2D draws at), else the pixels of a bitmap, else the local bounds of the image at 96 DPI */
static HRESULT render_image(ID2D1Device *device, ID2D1Image *image, const WICImageParameters *parameters, IWICBitmap **out)
{
    static const D2D1_COLOR_F transparent = { 0.0f, 0.0f, 0.0f, 0.0f };
    ID2D1Bitmap1 *target = NULL, *readback = NULL;
    D2D1_POINT_2F origin = { 0.0f, 0.0f };
    D2D1_BITMAP_PROPERTIES1 properties;
    ID2D1DeviceContext *context;
    D2D1_MAPPED_RECT mapped;
    float dpi_x = 96.0f, dpi_y = 96.0f;
    ID2D1Bitmap *bitmap;
    IWICBitmapLock *lock;
    D2D1_SIZE_U size;
    UINT row, length;
    BYTE *data;
    HRESULT hr;

    *out = NULL;
    if (!image) return E_INVALIDARG;
    if (FAILED(hr = ID2D1Device_CreateDeviceContext(device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context))) return hr;

    if (parameters)
    {
        if (parameters->PixelFormat.format != DXGI_FORMAT_B8G8R8A8_UNORM && parameters->PixelFormat.format != DXGI_FORMAT_UNKNOWN)
            FIXME("pixel format %#x drawn as 32bpp BGRA.\n", parameters->PixelFormat.format);
        size.width = parameters->PixelWidth;
        size.height = parameters->PixelHeight;
        if (parameters->DpiX > 0.0f) dpi_x = parameters->DpiX;
        if (parameters->DpiY > 0.0f) dpi_y = parameters->DpiY;
        origin.x = -parameters->Left;
        origin.y = -parameters->Top;
    }
    else if (SUCCEEDED(ID2D1Image_QueryInterface(image, &IID_ID2D1Bitmap, (void **)&bitmap)))
    {
        size = ID2D1Bitmap_GetPixelSize(bitmap);
        ID2D1Bitmap_GetDpi(bitmap, &dpi_x, &dpi_y);
        ID2D1Bitmap_Release(bitmap);
        if (dpi_x <= 0.0f) dpi_x = 96.0f;
        if (dpi_y <= 0.0f) dpi_y = 96.0f;
    }
    else
    {
        D2D1_RECT_F bounds;

        if (FAILED(hr = ID2D1DeviceContext_GetImageLocalBounds(context, image, &bounds))) goto done;
        size.width = (UINT)ceilf(bounds.right - bounds.left);
        size.height = (UINT)ceilf(bounds.bottom - bounds.top);
        origin.x = -bounds.left;
        origin.y = -bounds.top;
    }
    TRACE("%ux%u at %.8e,%.8e DPI, origin %.8e,%.8e.\n", size.width, size.height, dpi_x, dpi_y, origin.x, origin.y);
    if (!size.width || !size.height)
    {
        hr = E_INVALIDARG;
        goto done;
    }

    ID2D1DeviceContext_SetDpi(context, dpi_x, dpi_y);
    properties.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    properties.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    properties.dpiX = dpi_x;
    properties.dpiY = dpi_y;
    properties.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
    properties.colorContext = NULL;
    if (FAILED(hr = ID2D1DeviceContext_CreateBitmap(context, size, NULL, 0, &properties, &target))) goto done;
    properties.bitmapOptions = D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (FAILED(hr = ID2D1DeviceContext_CreateBitmap(context, size, NULL, 0, &properties, &readback))) goto done;

    ID2D1DeviceContext_SetTarget(context, (ID2D1Image *)target);
    ID2D1DeviceContext_BeginDraw(context);
    ID2D1DeviceContext_Clear(context, &transparent);
    ID2D1DeviceContext_DrawImage(context, image, &origin, NULL, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                                 D2D1_COMPOSITE_MODE_SOURCE_OVER);
    hr = ID2D1DeviceContext_EndDraw(context, NULL, NULL);
    ID2D1DeviceContext_SetTarget(context, NULL);
    if (FAILED(hr)) goto done;

    if (FAILED(hr = ID2D1Bitmap1_CopyFromBitmap(readback, NULL, (ID2D1Bitmap *)target, NULL))) goto done;
    if (FAILED(hr = ID2D1Bitmap1_Map(readback, D2D1_MAP_OPTIONS_READ, &mapped))) goto done;

    if (SUCCEEDED(hr = BitmapImpl_Create(size.width, size.height, size.width * 4, size.width * 4 * size.height, NULL, 0,
                                         &GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, out)))
    {
        if (SUCCEEDED(hr = IWICBitmap_Lock(*out, NULL, WICBitmapLockWrite, &lock)))
        {
            IWICBitmapLock_GetDataPointer(lock, &length, &data);
            for (row = 0; row < size.height; row++)
                memcpy(data + row * size.width * 4, mapped.bits + row * mapped.pitch, size.width * 4);
            IWICBitmapLock_Release(lock);
            IWICBitmap_SetResolution(*out, dpi_x, dpi_y);
        }
        if (FAILED(hr))
        {
            IWICBitmap_Release(*out);
            *out = NULL;
        }
    }
    ID2D1Bitmap1_Unmap(readback);

done:
    if (readback) ID2D1Bitmap1_Release(readback);
    if (target) ID2D1Bitmap1_Release(target);
    ID2D1DeviceContext_Release(context);
    return hr;
}

static HRESULT WINAPI image_encoder_WriteFrame(IWICImageEncoder *iface, ID2D1Image *image, IWICBitmapFrameEncode *frame,
        const WICImageParameters *parameters)
{
    struct image_encoder *encoder = impl_from_IWICImageEncoder(iface);
    IWICBitmap *bitmap;
    HRESULT hr;

    TRACE("iface %p, image %p, frame %p, parameters %p.\n", iface, image, frame, parameters);

    if (!frame) return E_INVALIDARG;
    if (FAILED(hr = render_image(encoder->device, image, parameters, &bitmap))) return hr;
    hr = IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)bitmap, NULL);
    IWICBitmap_Release(bitmap);
    return hr;
}

static HRESULT WINAPI image_encoder_WriteFrameThumbnail(IWICImageEncoder *iface, ID2D1Image *image,
        IWICBitmapFrameEncode *frame, const WICImageParameters *parameters)
{
    struct image_encoder *encoder = impl_from_IWICImageEncoder(iface);
    IWICBitmap *bitmap;
    HRESULT hr;

    TRACE("iface %p, image %p, frame %p, parameters %p.\n", iface, image, frame, parameters);

    if (!frame) return E_INVALIDARG;
    if (FAILED(hr = render_image(encoder->device, image, parameters, &bitmap))) return hr;
    hr = IWICBitmapFrameEncode_SetThumbnail(frame, (IWICBitmapSource *)bitmap);
    IWICBitmap_Release(bitmap);
    return hr;
}

static HRESULT WINAPI image_encoder_WriteThumbnail(IWICImageEncoder *iface, ID2D1Image *image,
        IWICBitmapEncoder *bitmap_encoder, const WICImageParameters *parameters)
{
    struct image_encoder *encoder = impl_from_IWICImageEncoder(iface);
    IWICBitmap *bitmap;
    HRESULT hr;

    TRACE("iface %p, image %p, encoder %p, parameters %p.\n", iface, image, bitmap_encoder, parameters);

    if (!bitmap_encoder) return E_INVALIDARG;
    if (FAILED(hr = render_image(encoder->device, image, parameters, &bitmap))) return hr;
    hr = IWICBitmapEncoder_SetThumbnail(bitmap_encoder, (IWICBitmapSource *)bitmap);
    IWICBitmap_Release(bitmap);
    return hr;
}

static const IWICImageEncoderVtbl image_encoder_vtbl =
{
    image_encoder_QueryInterface,
    image_encoder_AddRef,
    image_encoder_Release,
    image_encoder_WriteFrame,
    image_encoder_WriteFrameThumbnail,
    image_encoder_WriteThumbnail,
};

HRESULT ImageEncoder_Create(ID2D1Device *device, IWICImageEncoder **out)
{
    struct image_encoder *encoder;

    if (!(encoder = calloc(1, sizeof(*encoder)))) return E_OUTOFMEMORY;
    encoder->IWICImageEncoder_iface.lpVtbl = &image_encoder_vtbl;
    encoder->ref = 1;
    ID2D1Device_AddRef((encoder->device = device));
    *out = &encoder->IWICImageEncoder_iface;
    return S_OK;
}
