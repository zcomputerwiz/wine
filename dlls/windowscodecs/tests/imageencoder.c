/*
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

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "d3d11.h"
#include "d2d1_1.h"
#include "wincodec.h"
#include "wine/test.h"

/* a 4x3 premultiplied BGRA picture: opaque colours and one half transparent red pixel */
static const DWORD image_pixels[] =
{
    0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff,
    0xff000000, 0x80800000, 0xff123456, 0xff808080,
    0xff00ffff, 0xffff00ff, 0xffffff00, 0xff404040,
};

static ID2D1Device *create_d2d_device(void)
{
    static const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    ID2D1Factory1 *factory;
    ID2D1Device *device;
    ID3D11Device *d3d;
    IDXGIDevice *dxgi;
    HRESULT hr;

    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1,
            D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr))
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1,
                D3D11_SDK_VERSION, &d3d, NULL, NULL);
    if (FAILED(hr))
    {
        skip("No Direct3D 11 device, hr %#lx.\n", hr);
        return NULL;
    }
    hr = ID3D11Device_QueryInterface(d3d, &IID_IDXGIDevice, (void **)&dxgi);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory1, NULL, (void **)&factory);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = ID2D1Factory1_CreateDevice(factory, dxgi, &device);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ID2D1Factory1_Release(factory);
    IDXGIDevice_Release(dxgi);
    ID3D11Device_Release(d3d);
    return SUCCEEDED(hr) ? device : NULL;
}

static ID2D1Bitmap1 *create_image(ID2D1Device *device)
{
    D2D1_BITMAP_PROPERTIES1 properties = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96.0f, 96.0f};
    D2D1_SIZE_U size = {4, 3};
    ID2D1DeviceContext *context;
    ID2D1Bitmap1 *bitmap;
    HRESULT hr;

    hr = ID2D1Device_CreateDeviceContext(device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = ID2D1DeviceContext_CreateBitmap(context, size, image_pixels, 4 * sizeof(DWORD), &properties, &bitmap);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ID2D1DeviceContext_Release(context);
    return bitmap;
}

/* encode the image as a PNG through the image encoder, decode it and compare the pixels (straight BGRA) */
static void check_png(IWICImagingFactory2 *factory, IWICImageEncoder *encoder, ID2D1Image *image,
        const WICImageParameters *parameters, UINT width, UINT height, const DWORD *expected)
{
    IWICBitmapFrameEncode *frame_encode;
    IWICBitmapFrameDecode *frame;
    IWICFormatConverter *converter;
    IWICBitmapDecoder *decoder;
    IWICBitmapEncoder *png;
    LARGE_INTEGER zero = {{0}};
    DWORD pixels[12];
    double dpi_x, dpi_y;
    UINT w, h, i;
    IStream *stream;
    HRESULT hr;

    hr = CreateStreamOnHGlobal(NULL, TRUE, &stream);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICImagingFactory2_CreateEncoder(factory, &GUID_ContainerFormatPng, NULL, &png);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICBitmapEncoder_Initialize(png, stream, WICBitmapEncoderNoCache);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICBitmapEncoder_CreateNewFrame(png, &frame_encode, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICBitmapFrameEncode_Initialize(frame_encode, NULL);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    hr = IWICImageEncoder_WriteFrame(encoder, image, frame_encode, parameters);
    ok(hr == S_OK, "WriteFrame returned %#lx.\n", hr);
    hr = IWICBitmapFrameEncode_Commit(frame_encode);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICBitmapEncoder_Commit(png);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    IWICBitmapFrameEncode_Release(frame_encode);
    IWICBitmapEncoder_Release(png);

    IStream_Seek(stream, zero, STREAM_SEEK_SET, NULL);
    hr = IWICImagingFactory2_CreateDecoderFromStream(factory, stream, NULL, WICDecodeMetadataCacheOnDemand, &decoder);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(w == width && h == height, "Got size %ux%u, expected %ux%u.\n", w, h, width, height);
    hr = IWICBitmapFrameDecode_GetResolution(frame, &dpi_x, &dpi_y);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    ok(dpi_x > 95.9 && dpi_x < 96.1 && dpi_y > 95.9 && dpi_y < 96.1, "Got DPI %f,%f.\n", dpi_x, dpi_y);

    hr = IWICImagingFactory2_CreateFormatConverter(factory, &converter);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    hr = IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);
    if (w == width && h == height)
    {
        memset(pixels, 0xcc, sizeof(pixels));
        hr = IWICFormatConverter_CopyPixels(converter, NULL, width * 4, width * height * 4, (BYTE *)pixels);
        ok(hr == S_OK, "Got hr %#lx.\n", hr);
        for (i = 0; i < width * height; ++i)
            ok(pixels[i] == expected[i], "Pixel %u: got %08lx, expected %08lx.\n", i, pixels[i], expected[i]);
    }
    IWICFormatConverter_Release(converter);
    IWICBitmapFrameDecode_Release(frame);
    IWICBitmapDecoder_Release(decoder);
    IStream_Release(stream);
}

static void test_CreateImageEncoder(void)
{
    /* the picture unpremultiplied: the half transparent pixel is red at half alpha */
    static const DWORD straight[] =
    {
        0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff,
        0xff000000, 0x80ff0000, 0xff123456, 0xff808080,
        0xff00ffff, 0xffff00ff, 0xffffff00, 0xff404040,
    };
    /* the 2x2 pixels at (1,1) */
    static const DWORD part[] = { 0x80ff0000, 0xff123456, 0xffff00ff, 0xffffff00 };
    WICImageParameters parameters = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96.0f, 96.0f};
    IWICImagingFactory2 *factory;
    IWICImageEncoder *encoder;
    ID2D1Bitmap1 *bitmap;
    ID2D1Device *device;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_WICImagingFactory2, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory2,
            (void **)&factory);
    if (FAILED(hr))
    {
        win_skip("IWICImagingFactory2 is not supported.\n");
        return;
    }
    if (!(device = create_d2d_device()))
    {
        IWICImagingFactory2_Release(factory);
        return;
    }

    hr = IWICImagingFactory2_CreateImageEncoder(factory, NULL, &encoder);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = IWICImagingFactory2_CreateImageEncoder(factory, device, NULL);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);
    hr = IWICImagingFactory2_CreateImageEncoder(factory, device, &encoder);
    ok(hr == S_OK, "Got hr %#lx.\n", hr);

    bitmap = create_image(device);
    hr = IWICImageEncoder_WriteFrame(encoder, (ID2D1Image *)bitmap, NULL, NULL);
    ok(hr == E_INVALIDARG, "Got hr %#lx.\n", hr);

    /* the whole bitmap */
    check_png(factory, encoder, (ID2D1Image *)bitmap, NULL, 4, 3, straight);
    /* an area of it */
    parameters.Left = 1.0f;
    parameters.Top = 1.0f;
    parameters.PixelWidth = 2;
    parameters.PixelHeight = 2;
    check_png(factory, encoder, (ID2D1Image *)bitmap, &parameters, 2, 2, part);

    ID2D1Bitmap1_Release(bitmap);
    IWICImageEncoder_Release(encoder);
    ID2D1Device_Release(device);
    IWICImagingFactory2_Release(factory);
}

START_TEST(imageencoder)
{
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    test_CreateImageEncoder();
    CoUninitialize();
}
