/*
 * Copyright 2009 Vincent Povirk
 * Copyright 2016 Dmitry Timoshkov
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
#include <math.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"

#include "wincodecs_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(wincodecs);

struct FormatConverter;

enum pixelformat {
    format_1bppIndexed,
    format_2bppIndexed,
    format_4bppIndexed,
    format_8bppIndexed,
    format_BlackWhite,
    format_2bppGray,
    format_4bppGray,
    format_8bppGray,
    format_16bppGray,
    format_16bppGrayHalf,
    format_16bppBGR555,
    format_16bppBGR565,
    format_16bppBGRA5551,
    format_24bppBGR,
    format_24bppRGB,
    format_32bppGrayFloat,
    format_32bppBGR,
    format_32bppRGB,
    format_32bppBGRA,
    format_32bppRGBA,
    format_32bppPBGRA,
    format_32bppPRGBA,
    format_48bppRGB,
    format_64bppRGBA,
    format_32bppCMYK,
    format_8bppAlpha,
    format_48bppBGR,
    format_48bppRGBHalf,
    format_64bppRGB,
    format_64bppBGRA,
    format_64bppPRGBA,
    format_64bppPBGRA,
    format_32bppBGR101010,
    format_96bppRGBFloat,
    format_128bppRGBAFloat,
    format_128bppPRGBAFloat,
    format_128bppRGBFloat,
    format_32bppR10G10B10A2,
};

typedef HRESULT (*copyfunc)(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format);

struct pixelformatinfo {
    enum pixelformat format;
    const WICPixelFormatGUID *guid;
    copyfunc copy_function;
    BOOL is_indexed_format;
};

typedef struct FormatConverter {
    IWICFormatConverter IWICFormatConverter_iface;
    LONG ref;
    IWICBitmapSource *source;
    const struct pixelformatinfo *dst_format, *src_format;
    WICBitmapDitherType dither;
    double alpha_threshold;
    IWICPalette *palette;
    CRITICAL_SECTION lock; /* must be held when initialized */
} FormatConverter;

static float float_16_to_32(unsigned short in)
{
    const unsigned short s = (in & 0x8000);
    const unsigned short e = (in & 0x7C00) >> 10;
    const unsigned short m = in & 0x3FF;
    const float sgn = (s ? -1.0f : 1.0f);

    if (e == 0)
    {
        if (m == 0) return sgn * 0.0f; /* +0.0 or -0.0 */
        else return sgn * powf(2, -14.0f) * (m / 1024.0f);
    }
    else
    {
        return sgn * powf(2, e - 15.0f) * (1.0f + (m / 1024.0f));
    }
}

/* https://www.w3.org/Graphics/Color/srgb */
static inline float to_sRGB_component(float f)
{
    if (f <= 0.0031308f) return 12.92f * f;
    return 1.055f * powf(f, 1.0f/2.4f) - 0.055f;
}

static inline float from_sRGB_component(float f)
{
    if (f <= 0.04045f) return f / 12.92f;
    return powf((f + 0.055f) / 1.055f, 2.4f);
}

/* Undoes premultiplied alpha as Windows does (measured over every value and alpha): a 16.16 reciprocal of the
 * alpha, truncated, capped at 255; alpha 0 leaves the value as it is. */
static inline BYTE unpremultiply(BYTE value, BYTE alpha)
{
    UINT v;

    if (!alpha) return value;
    v = (value * ((255u << 16) / alpha)) >> 16;
    return v > 255 ? 255 : v;
}

/* Windows' 8-bit gray: the Rec. 709 luminance of the linear (sRGB-decoded) colour, encoded back to sRGB. Its encoder
 * is not exactly the sRGB curve, so the step from k to k + 1 happens at measured linear thresholds.
 *
 * How the table was derived (black box, 2026-12-11; no Windows code was read): Windows 11 converted a Bgra8 bitmap
 * holding all 16777216 opaque colours to 8-bit gray (SoftwareBitmap.Convert, whose gray output equals the WIC format
 * converter's for BGR, BGRA and PBGRA sources, as checked on the host). For each k, the threshold is a value between
 * the largest linear luminance (in double precision, as computed below) that gave k and the smallest that gave
 * k + 1, written with the fewest digits that stay between them. The 10 colours in gray_ties are those whose
 * luminance lies on the wrong side of such a step by float rounding; Windows gives them one step lower. With them,
 * the table matches Windows for every colour. */
static const double gray_thresholds[255] =
{
    1.41231e-04, 4.48915e-04, 7.44053e-04, 1.04342e-03,
    1.34177e-03, 1.63946e-03, 1.93821e-03, 2.23616e-03,
    2.53439e-03, 2.83245e-03, 3.13063e-03, 3.42869e-03,
    3.72685e-03, 4.32320e-03, 4.62139e-03, 4.91953e-03,
    5.51580e-03, 5.81384e-03, 6.41026e-03, 6.70836e-03,
    7.30473e-03, 7.90105e-03, 8.19923e-03, 8.79549e-03,
    9.39182e-03, 9.98807e-03, 1.05843e-02, 1.118067e-02,
    1.20752e-02, 1.26715e-02, 1.326775e-02, 1.41622e-02,
    1.47585e-02, 1.565296e-02, 1.65474e-02, 1.71437e-02,
    1.80382e-02, 1.89326e-02, 1.982706e-02, 2.07215e-02,
    2.16160e-02, 2.28085e-02, 2.370304e-02, 2.45975e-02,
    2.57901e-02, 2.66846e-02, 2.787717e-02, 2.906977e-02,
    3.026236e-02, 3.11569e-02, 3.234943e-02, 3.38402e-02,
    3.50328e-02, 3.62254e-02, 3.7418004e-02, 3.890876e-02,
    4.010136e-02, 4.15921e-02, 4.308289e-02, 4.45736e-02,
    4.606436e-02, 4.75552e-02, 4.90459e-02, 5.05367e-02,
    5.20274e-02, 5.3518186e-02, 5.53071e-02, 5.70960e-02,
    5.85868e-02, 6.037566e-02, 6.216455e-02, 6.39534e-02,
    6.57424e-02, 6.753132e-02, 6.93202e-02, 7.140728e-02,
    7.31962e-02, 7.528325e-02, 7.707216e-02, 7.9159213e-02,
    8.124628e-02, 8.333333e-02, 8.54204e-02, 8.75075e-02,
    8.989264e-02, 9.197971e-02, 9.40668e-02, 9.64520e-02,
    9.88372e-02, 1.009242e-01, 1.033095e-01, 1.056947e-01,
    1.0837805e-01, 1.10763271e-01, 1.1314845e-01, 1.1583184e-01,
    1.1821705e-01, 1.209004e-01, 1.235838e-01, 1.25969e-01,
    1.2865237e-01, 1.316339e-01, 1.3431723e-01, 1.370006e-01,
    1.399821146e-01, 1.4266546e-01, 1.45647e-01, 1.486285e-01,
    1.5131185e-01, 1.5429337e-01, 1.57573e-01, 1.6055455e-01,
    1.6353606e-01, 1.668157e-01, 1.6979727e-01, 1.730769e-01,
    1.763566e-01, 1.7963625e-01, 1.829159e-01, 1.861956e-01,
    1.894753e-01, 1.93053e-01, 1.963327e-01, 1.999105e-01,
    2.031902e-01, 2.0676801e-01, 2.1034586e-01, 2.1392365e-01,
    2.177996e-01, 2.2137747e-01, 2.2495527e-01, 2.2883123e-01,
    2.327072e-01, 2.365832e-01, 2.40459e-01, 2.443351e-01,
    2.4821107e-01, 2.52087e-01, 2.562612e-01, 2.60137135e-01,
    2.6431128e-01, 2.6848538e-01, 2.7265945e-01, 2.7683363e-01,
    2.8100775e-01, 2.8518185e-01, 2.896541e-01, 2.938283e-01,
    2.983005e-01, 3.027728e-01, 3.0724503e-01, 3.1171733e-01,
    3.161896e-01, 3.20960e-01, 3.2543234e-01, 3.3020275e-01,
    3.34675e-01, 3.394454e-01, 3.4421587e-01, 3.4898626e-01,
    3.5405484e-01, 3.5882528e-01, 3.63894e-01, 3.686642e-01,
    3.737329e-01, 3.788014e-01, 3.83870e-01, 3.8893855e-01,
    3.943053e-01, 3.993739e-01, 4.047405e-01, 4.0980916e-01,
    4.15176e-01, 4.205426e-01, 4.259093e-01, 4.312761e-01,
    4.3694096e-01, 4.4230765e-01, 4.4797256e-01, 4.536374e-01,
    4.593023e-01, 4.64967e-01, 4.706321e-01, 4.7629693e-01,
    4.8225995e-01, 4.882229e-01, 4.938879e-01, 4.998509e-01,
    5.058139e-01, 5.117769e-01, 5.180381e-01, 5.2400114e-01,
    5.302624e-01, 5.362254e-01, 5.424866e-01, 5.487477e-01,
    5.55307e-01, 5.615683e-01, 5.678296e-01, 5.743888e-01,
    5.809481e-01, 5.872094e-01, 5.937685e-01, 6.00626e-01,
    6.071854e-01, 6.1374477e-01, 6.206022e-01, 6.274596e-01,
    6.3431725e-01, 6.411748e-01, 6.480321e-01, 6.548897e-01,
    6.61747e-01, 6.689028e-01, 6.760584e-01, 6.83214e-01,
    6.903697e-01, 6.975253e-01, 7.04681e-01, 7.121346e-01,
    7.192903e-01, 7.267442e-01, 7.34198e-01, 7.416517e-01,
    7.491054e-01, 7.568575e-01, 7.643113e-01, 7.720632e-01,
    7.798151e-01, 7.87269e-01, 7.95319e-01, 8.030709e-01,
    8.108229e-01, 8.18873e-01, 8.26625e-01, 8.34675e-01,
    8.42725e-01, 8.510732e-01, 8.59123e-01, 8.67174e-01,
    8.75522e-01, 8.83869e-01, 8.92218e-01, 9.00566e-01,
    9.08915e-01, 9.17263e-01, 9.25909e-01, 9.34259e-01,
    9.42905e-01, 9.51548e-01, 9.60200e-01, 9.69135e-01,
    9.77774e-01, 9.86731e-01, 9.95888e-01
};

/* the 10 colours whose luminance ties a threshold within float rounding; Windows puts them one step lower */
static const BYTE gray_ties[][3] =
{
    {36, 160, 135}, {67, 200, 113}, {96, 56, 189}, {143, 159, 77}, {152, 175, 128},
    {156, 94, 151}, {183, 207, 44}, {208, 64, 114}, {234, 3, 230}, {235, 63, 132},
};

static BYTE linear_to_gray8(double linear, const BYTE *bgr)
{
    unsigned int i, lo = 0, hi = ARRAY_SIZE(gray_thresholds);

    while (lo < hi)
    {
        unsigned int mid = (lo + hi) / 2;
        if (linear >= gray_thresholds[mid]) lo = mid + 1;
        else hi = mid;
    }
    if (lo && linear - gray_thresholds[lo - 1] < gray_thresholds[lo - 1] * 1e-6)
    {
        for (i = 0; i < ARRAY_SIZE(gray_ties); i++)
            if (bgr[2] == gray_ties[i][0] && bgr[1] == gray_ties[i][1] && bgr[0] == gray_ties[i][2]) return lo - 1;
    }
    return lo;
}

static double srgb8_linear[256];

static BOOL WINAPI init_srgb8_linear(INIT_ONCE *once, void *param, void **context)
{
    unsigned int i;

    for (i = 0; i < 256; i++)
    {
        double f = i / 255.0;
        srgb8_linear[i] = f <= 0.04045 ? f / 12.92 : pow((f + 0.055) / 1.055, 2.4);
    }
    return TRUE;
}

static BYTE bgr_to_gray8(const BYTE *bgr)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

    InitOnceExecuteOnce(&once, init_srgb8_linear, NULL, NULL);
    return linear_to_gray8(srgb8_linear[bgr[2]] * 0.2126 + srgb8_linear[bgr[1]] * 0.7152 +
                           srgb8_linear[bgr[0]] * 0.0722, bgr);
}

#if 0 /* FIXME: enable once needed */

static void from_sRGB(BYTE *bgr)
{
    float r, g, b;

    r = bgr[2] / 255.0f;
    g = bgr[1] / 255.0f;
    b = bgr[0] / 255.0f;

    r = from_sRGB_component(r);
    g = from_sRGB_component(g);
    b = from_sRGB_component(b);

    bgr[2] = (BYTE)(r * 255.0f);
    bgr[1] = (BYTE)(g * 255.0f);
    bgr[0] = (BYTE)(b * 255.0f);
}

static void to_sRGB(BYTE *bgr)
{
    float r, g, b;

    r = bgr[2] / 255.0f;
    g = bgr[1] / 255.0f;
    b = bgr[0] / 255.0f;

    r = to_sRGB_component(r);
    g = to_sRGB_component(g);
    b = to_sRGB_component(b);

    bgr[2] = (BYTE)(r * 255.0f);
    bgr[1] = (BYTE)(g * 255.0f);
    bgr[0] = (BYTE)(b * 255.0f);
}
#endif

static inline FormatConverter *impl_from_IWICFormatConverter(IWICFormatConverter *iface)
{
    return CONTAINING_RECORD(iface, FormatConverter, IWICFormatConverter_iface);
}

static HRESULT copypixels_to_32bppBGRA(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    switch (source_format)
    {
    case format_1bppIndexed:
    case format_BlackWhite:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            DWORD *dstpixel;
            WICColor colors[2];
            IWICPalette *palette;
            UINT actualcolors;

            res = PaletteImpl_Create(&palette);
            if (FAILED(res)) return res;

            if (source_format == format_1bppIndexed)
                res = IWICBitmapSource_CopyPalette(This->source, palette);
            else
                res = IWICPalette_InitializePredefined(palette, WICBitmapPaletteTypeFixedBW, FALSE);

            if (SUCCEEDED(res))
                res = IWICPalette_GetColors(palette, 2, colors, &actualcolors);

            IWICPalette_Release(palette);
            if (FAILED(res)) return res;

            srcstride = (prc->Width+7)/8;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x+=8) {
                        BYTE srcval;
                        srcval=*srcbyte++;
                        *dstpixel++ = colors[srcval>>7&1];
                        if (x+1 < prc->Width) *dstpixel++ = colors[srcval>>6&1];
                        if (x+2 < prc->Width) *dstpixel++ = colors[srcval>>5&1];
                        if (x+3 < prc->Width) *dstpixel++ = colors[srcval>>4&1];
                        if (x+4 < prc->Width) *dstpixel++ = colors[srcval>>3&1];
                        if (x+5 < prc->Width) *dstpixel++ = colors[srcval>>2&1];
                        if (x+6 < prc->Width) *dstpixel++ = colors[srcval>>1&1];
                        if (x+7 < prc->Width) *dstpixel++ = colors[srcval&1];
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_2bppIndexed:
    case format_2bppGray:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            DWORD *dstpixel;
            WICColor colors[4];
            IWICPalette *palette;
            UINT actualcolors;

            res = PaletteImpl_Create(&palette);
            if (FAILED(res)) return res;

            if (source_format == format_2bppIndexed)
                res = IWICBitmapSource_CopyPalette(This->source, palette);
            else
                res = IWICPalette_InitializePredefined(palette, WICBitmapPaletteTypeFixedGray4, FALSE);

            if (SUCCEEDED(res))
                res = IWICPalette_GetColors(palette, 4, colors, &actualcolors);

            IWICPalette_Release(palette);
            if (FAILED(res)) return res;

            srcstride = (prc->Width+3)/4;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x+=4) {
                        BYTE srcval;
                        srcval=*srcbyte++;
                        *dstpixel++ = colors[srcval>>6];
                        if (x+1 < prc->Width) *dstpixel++ = colors[srcval>>4&0x3];
                        if (x+2 < prc->Width) *dstpixel++ = colors[srcval>>2&0x3];
                        if (x+3 < prc->Width) *dstpixel++ = colors[srcval&0x3];
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_4bppIndexed:
    case format_4bppGray:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            DWORD *dstpixel;
            WICColor colors[16];
            IWICPalette *palette;
            UINT actualcolors;

            res = PaletteImpl_Create(&palette);
            if (FAILED(res)) return res;

            if (source_format == format_4bppIndexed)
                res = IWICBitmapSource_CopyPalette(This->source, palette);
            else
                res = IWICPalette_InitializePredefined(palette, WICBitmapPaletteTypeFixedGray16, FALSE);

            if (SUCCEEDED(res))
                res = IWICPalette_GetColors(palette, 16, colors, &actualcolors);

            IWICPalette_Release(palette);
            if (FAILED(res)) return res;

            srcstride = (prc->Width+1)/2;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x+=2) {
                        BYTE srcval;
                        srcval=*srcbyte++;
                        *dstpixel++ = colors[srcval>>4];
                        if (x+1 < prc->Width) *dstpixel++ = colors[srcval&0xf];
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_8bppGray:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x++)
                    {
                        *dstpixel++ = 0xff000000|(*srcbyte<<16)|(*srcbyte<<8)|*srcbyte;
                        srcbyte++;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_8bppIndexed:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            DWORD *dstpixel;
            WICColor colors[256];
            IWICPalette *palette;
            UINT actualcolors;

            res = PaletteImpl_Create(&palette);
            if (FAILED(res)) return res;

            res = IWICBitmapSource_CopyPalette(This->source, palette);
            if (SUCCEEDED(res))
                res = IWICPalette_GetColors(palette, 256, colors, &actualcolors);

            IWICPalette_Release(palette);

            if (FAILED(res)) return res;

            srcstride = prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x++)
                        *dstpixel++ = colors[*srcbyte++];
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_16bppGray:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = prc->Width * 2;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x++)
                    {
                        srcbyte++;
                        *dstpixel++ = 0xff000000|(*srcbyte<<16)|(*srcbyte<<8)|*srcbyte;
                        srcbyte++;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_16bppBGR555:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const WORD *srcpixel;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = 2 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=(const WORD*)srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x++) {
                        WORD srcval;
                        srcval=*srcpixel++;
                        *dstpixel++=0xff000000 | /* constant 255 alpha */
                                    ((srcval << 9) & 0xf80000) | /* r */
                                    ((srcval << 4) & 0x070000) | /* r - 3 bits */
                                    ((srcval << 6) & 0x00f800) | /* g */
                                    ((srcval << 1) & 0x000700) | /* g - 3 bits */
                                    ((srcval << 3) & 0x0000f8) | /* b */
                                    ((srcval >> 2) & 0x000007);  /* b - 3 bits */
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_16bppBGR565:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const WORD *srcpixel;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = 2 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=(const WORD*)srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x++) {
                        WORD srcval;
                        srcval=*srcpixel++;
                        *dstpixel++=0xff000000 | /* constant 255 alpha */
                                    ((srcval << 8) & 0xf80000) | /* r */
                                    ((srcval << 3) & 0x070000) | /* r - 3 bits */
                                    ((srcval << 5) & 0x00fc00) | /* g */
                                    ((srcval >> 1) & 0x000300) | /* g - 2 bits */
                                    ((srcval << 3) & 0x0000f8) | /* b */
                                    ((srcval >> 2) & 0x000007);  /* b - 3 bits */
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_16bppBGRA5551:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const WORD *srcpixel;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = 2 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=(const WORD*)srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x++) {
                        WORD srcval;
                        srcval=*srcpixel++;
                        *dstpixel++=((srcval & 0x8000) ? 0xff000000 : 0) | /* alpha */
                                    ((srcval << 9) & 0xf80000) | /* r */
                                    ((srcval << 4) & 0x070000) | /* r - 3 bits */
                                    ((srcval << 6) & 0x00f800) | /* g */
                                    ((srcval << 1) & 0x000700) | /* g - 3 bits */
                                    ((srcval << 3) & 0x0000f8) | /* b */
                                    ((srcval >> 2) & 0x000007);  /* b - 3 bits */
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_24bppBGR:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcpixel;
            BYTE *dstrow;
            BYTE *dstpixel;

            srcstride = 3 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=srcrow;
                    dstpixel=dstrow;
                    for (x=0; x<prc->Width; x++) {
                        *dstpixel++=*srcpixel++; /* blue */
                        *dstpixel++=*srcpixel++; /* green */
                        *dstpixel++=*srcpixel++; /* red */
                        *dstpixel++=255; /* alpha */
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_24bppRGB:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcpixel;
            BYTE *dstrow;
            BYTE *dstpixel;
            BYTE tmppixel[3];

            srcstride = 3 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=srcrow;
                    dstpixel=dstrow;
                    for (x=0; x<prc->Width; x++) {
                        tmppixel[0]=*srcpixel++; /* red */
                        tmppixel[1]=*srcpixel++; /* green */
                        tmppixel[2]=*srcpixel++; /* blue */

                        *dstpixel++=tmppixel[2]; /* blue */
                        *dstpixel++=tmppixel[1]; /* green */
                        *dstpixel++=tmppixel[0]; /* red */
                        *dstpixel++=255; /* alpha */
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_32bppBGR:
        if (prc)
        {
            HRESULT res;
            INT x, y;

            res = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (FAILED(res)) return res;

            /* set all alpha values to 255 */
            for (y=0; y<prc->Height; y++)
                for (x=0; x<prc->Width; x++)
                    pbBuffer[cbStride*y+4*x+3] = 0xff;
        }
        return S_OK;
    case format_32bppRGBA:
        if (prc)
        {
            HRESULT res;
            res = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (FAILED(res)) return res;
            reverse_bgr8(4, pbBuffer, prc->Width, prc->Height, cbStride);
        }
        return S_OK;
    case format_32bppBGRA:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    case format_32bppPBGRA:
        if (prc)
        {
            HRESULT res;
            INT x, y;

            res = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (FAILED(res)) return res;

            for (y=0; y<prc->Height; y++)
                for (x=0; x<prc->Width; x++)
                {
                    BYTE alpha = pbBuffer[cbStride*y+4*x+3];
                    if (alpha != 0 && alpha != 255)
                    {
                        pbBuffer[cbStride*y+4*x] = unpremultiply(pbBuffer[cbStride*y+4*x], alpha);
                        pbBuffer[cbStride*y+4*x+1] = unpremultiply(pbBuffer[cbStride*y+4*x+1], alpha);
                        pbBuffer[cbStride*y+4*x+2] = unpremultiply(pbBuffer[cbStride*y+4*x+2], alpha);
                    }
                }
        }
        return S_OK;
    case format_48bppRGB:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcpixel;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = 6 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=srcrow;
                    dstpixel=(DWORD*)dstrow;
                    for (x=0; x<prc->Width; x++) {
                        BYTE red, green, blue;
                        srcpixel++; red = *srcpixel++;
                        srcpixel++; green = *srcpixel++;
                        srcpixel++; blue = *srcpixel++;
                        *dstpixel++=0xff000000|red<<16|green<<8|blue;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_64bppRGBA:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const WORD *srcpixel;
            BYTE *dstrow;
            BYTE *dstpixel;

            srcstride = 8 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=(const WORD *)srcrow;
                    dstpixel=dstrow;
                    for (x=0; x<prc->Width; x++) {
                        dstpixel[2] = (srcpixel[0] + 127) / 257;
                        dstpixel[1] = (srcpixel[1] + 127) / 257;
                        dstpixel[0] = (srcpixel[2] + 127) / 257;
                        dstpixel[3] = (srcpixel[3] + 127) / 257;
                        srcpixel += 4;
                        dstpixel += 4;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_32bppCMYK:
        if (prc)
        {
            HRESULT res;
            UINT x, y;

            res = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (FAILED(res)) return res;

            for (y=0; y<prc->Height; y++)
                for (x=0; x<prc->Width; x++)
                {
                    BYTE *pixel = pbBuffer+cbStride*y+4*x;
                    BYTE c=pixel[0], m=pixel[1], y=pixel[2], k=pixel[3];
                    pixel[0] = (255-y)*(255-k)/255; /* blue */
                    pixel[1] = (255-m)*(255-k)/255; /* green */
                    pixel[2] = (255-c)*(255-k)/255; /* red */
                    pixel[3] = 255; /* alpha */
                }
        }
        return S_OK;
    case format_96bppRGBFloat:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const float *srcpixel;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = 12 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y = 0; y < prc->Height; y++)
                {
                    srcpixel = (const float *)srcrow;
                    dstpixel = (DWORD *)dstrow;
                    for (x = 0; x < prc->Width; x++)
                    {
                        BYTE red, green, blue;

                        red   = (BYTE)floorf(to_sRGB_component(*srcpixel++) * 255.0f + 0.51f);
                        green = (BYTE)floorf(to_sRGB_component(*srcpixel++) * 255.0f + 0.51f);
                        blue  = (BYTE)floorf(to_sRGB_component(*srcpixel++) * 255.0f + 0.51f);

                        *dstpixel++ = 0xff000000 | red << 16 | green << 8 | blue;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_128bppRGBAFloat:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const float *srcpixel;
            BYTE *dstrow;
            DWORD *dstpixel;

            srcstride = 16 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y = 0; y < prc->Height; y++)
                {
                    srcpixel = (const float *)srcrow;
                    dstpixel = (DWORD *)dstrow;
                    for (x = 0; x < prc->Width; x++)
                    {
                        BYTE red, green, blue, alpha;

                        red   = (BYTE)floorf(to_sRGB_component(*srcpixel++) * 255.0f + 0.51f);
                        green = (BYTE)floorf(to_sRGB_component(*srcpixel++) * 255.0f + 0.51f);
                        blue  = (BYTE)floorf(to_sRGB_component(*srcpixel++) * 255.0f + 0.51f);
                        alpha = (BYTE)floorf(*srcpixel++ * 255.0f + 0.51f);

                        *dstpixel++ = alpha << 24 | red << 16 | green << 8 | blue;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_16bppGrayHalf:
        if (prc)
        {
            UINT srcstride, srcdatasize;
            const USHORT *srcpixel;
            const BYTE *srcrow;
            DWORD *dstpixel;
            BYTE *srcdata;
            BYTE *dstrow;
            HRESULT res;
            INT x, y;

            srcstride = 2 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y = 0; y < prc->Height; y++)
                {
                    srcpixel = (const USHORT *)srcrow;
                    dstpixel = (DWORD *)dstrow;
                    for (x = 0; x < prc->Width; x++)
                    {
                        BYTE comp = (BYTE)floorf(to_sRGB_component(float_16_to_32(*srcpixel++)) * 255.0f + 0.51f);
                        *dstpixel++ = 0xff000000 | comp << 16 | comp << 8 | comp;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    case format_48bppRGBHalf:
        if (prc)
        {
            UINT srcstride, srcdatasize;
            const USHORT *srcpixel;
            const BYTE *srcrow;
            DWORD *dstpixel;
            BYTE *srcdata;
            BYTE *dstrow;
            HRESULT res;
            INT x, y;

            srcstride = 6 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y = 0; y < prc->Height; y++)
                {
                    srcpixel = (const USHORT *)srcrow;
                    dstpixel = (DWORD *)dstrow;
                    for (x = 0; x < prc->Width; x++)
                    {
                        BYTE red, green, blue;

                        red   = (BYTE)floorf(to_sRGB_component(float_16_to_32(*srcpixel++)) * 255.0f + 0.51f);
                        green = (BYTE)floorf(to_sRGB_component(float_16_to_32(*srcpixel++)) * 255.0f + 0.51f);
                        blue  = (BYTE)floorf(to_sRGB_component(float_16_to_32(*srcpixel++)) * 255.0f + 0.51f);

                        *dstpixel++ = 0xff000000 | red << 16 | green << 8 | blue;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    default:
        FIXME("Unimplemented conversion path!\n");
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
}

static HRESULT copypixels_to_32bppRGBA(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_32bppRGB:
        if (prc)
        {
            INT x, y;

            hr = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (FAILED(hr)) return hr;

            /* set all alpha values to 255 */
            for (y=0; y<prc->Height; y++)
                for (x=0; x<prc->Width; x++)
                    pbBuffer[cbStride*y+4*x+3] = 0xff;
        }
        return S_OK;

    case format_32bppRGBA:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;

    case format_32bppPRGBA:
        if (prc)
        {
            INT x, y;

            hr = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (FAILED(hr)) return hr;

            for (y=0; y<prc->Height; y++)
                for (x=0; x<prc->Width; x++)
                {
                    BYTE alpha = pbBuffer[cbStride*y+4*x+3];
                    if (alpha != 0 && alpha != 255)
                    {
                        pbBuffer[cbStride*y+4*x] = unpremultiply(pbBuffer[cbStride*y+4*x], alpha);
                        pbBuffer[cbStride*y+4*x+1] = unpremultiply(pbBuffer[cbStride*y+4*x+1], alpha);
                        pbBuffer[cbStride*y+4*x+2] = unpremultiply(pbBuffer[cbStride*y+4*x+2], alpha);
                    }
                }
        }
        return S_OK;

    default:
        hr = copypixels_to_32bppBGRA(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
        if (SUCCEEDED(hr) && prc)
              reverse_bgr8(4, pbBuffer, prc->Width, prc->Height, cbStride);
        return hr;
    }
}

static HRESULT copypixels_to_32bppBGR(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    switch (source_format)
    {
    case format_32bppBGR:
    case format_32bppBGRA:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    default:
        /* premultiplied alpha is undone, the alpha byte kept (as on Windows) */
        return copypixels_to_32bppBGRA(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
    }
}

static HRESULT copypixels_to_32bppRGB(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    switch (source_format)
    {
    case format_32bppRGB:
    case format_32bppRGBA:
    case format_32bppPRGBA:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    default:
        return copypixels_to_32bppRGBA(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
    }
}

static HRESULT copypixels_to_32bppPBGRA(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_32bppPBGRA:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    default:
        hr = copypixels_to_32bppBGRA(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
        if (SUCCEEDED(hr) && prc)
        {
            INT x, y;

            for (y=0; y<prc->Height; y++)
                for (x=0; x<prc->Width; x++)
                {
                    BYTE alpha = pbBuffer[cbStride*y+4*x+3];
                    if (alpha != 255)
                    {
                        pbBuffer[cbStride*y+4*x] = (pbBuffer[cbStride*y+4*x] * alpha + 127) / 255;
                        pbBuffer[cbStride*y+4*x+1] = (pbBuffer[cbStride*y+4*x+1] * alpha + 127) / 255;
                        pbBuffer[cbStride*y+4*x+2] = (pbBuffer[cbStride*y+4*x+2] * alpha + 127) / 255;
                    }
                }
        }
        return hr;
    }
}

static HRESULT copypixels_to_32bppPRGBA(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_32bppPRGBA:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    default:
        hr = copypixels_to_32bppRGBA(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
        if (SUCCEEDED(hr) && prc)
        {
            INT x, y;

            for (y=0; y<prc->Height; y++)
                for (x=0; x<prc->Width; x++)
                {
                    BYTE alpha = pbBuffer[cbStride*y+4*x+3];
                    if (alpha != 255)
                    {
                        pbBuffer[cbStride*y+4*x] = (pbBuffer[cbStride*y+4*x] * alpha + 127) / 255;
                        pbBuffer[cbStride*y+4*x+1] = (pbBuffer[cbStride*y+4*x+1] * alpha + 127) / 255;
                        pbBuffer[cbStride*y+4*x+2] = (pbBuffer[cbStride*y+4*x+2] * alpha + 127) / 255;
                    }
                }
        }
        return hr;
    }
}

static void set_24bppbgr_pixel(BYTE **dstpixel, WICColor color)
{
    BYTE *dst = *dstpixel;

    *dst++ = color;
    *dst++ = color >> 8;
    *dst++ = color >> 16;

    *dstpixel += 3;
}

static HRESULT copypixels_to_24bppBGR(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_BlackWhite:
        if (prc)
        {
            static const WICColor colors[2] = { 0, 0xffffff };
            BYTE *srcdata, *dstpixel, *dstrow;
            UINT srcstride, srcdatasize;
            const BYTE *srcbyte;
            const BYTE *srcrow;
            HRESULT res;
            INT x, y;

            srcstride = (prc->Width+7)/8;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel= dstrow;
                    for (x=0; x<prc->Width; x+=8) {
                        BYTE srcval;
                        srcval=*srcbyte++;

                        set_24bppbgr_pixel(&dstpixel, colors[srcval>>7&1]);
                        if (x+1 < prc->Width) set_24bppbgr_pixel(&dstpixel, colors[srcval>>6&1]);
                        if (x+2 < prc->Width) set_24bppbgr_pixel(&dstpixel, colors[srcval>>5&1]);
                        if (x+3 < prc->Width) set_24bppbgr_pixel(&dstpixel, colors[srcval>>4&1]);
                        if (x+4 < prc->Width) set_24bppbgr_pixel(&dstpixel, colors[srcval>>3&1]);
                        if (x+5 < prc->Width) set_24bppbgr_pixel(&dstpixel, colors[srcval>>2&1]);
                        if (x+6 < prc->Width) set_24bppbgr_pixel(&dstpixel, colors[srcval>>1&1]);
                        if (x+7 < prc->Width) set_24bppbgr_pixel(&dstpixel, colors[srcval>>0&1]);
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;

    case format_8bppIndexed:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            BYTE *dstpixel;
            WICColor colors[256];
            IWICPalette *palette;
            UINT actualcolors;

            res = PaletteImpl_Create(&palette);
            if (FAILED(res)) return res;

            res = IWICBitmapSource_CopyPalette(This->source, palette);
            if (SUCCEEDED(res))
                res = IWICPalette_GetColors(palette, 256, colors, &actualcolors);

            IWICPalette_Release(palette);

            if (FAILED(res)) return res;

            srcstride = prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel = dstrow;
                    for (x=0; x<prc->Width; x++)
                    {
                        DWORD argb = colors[*srcbyte++];
                        *dstpixel++ = argb & 0xff;
                        *dstpixel++ = (argb >> 8) & 0xff;
                        *dstpixel++ = (argb >> 16) & 0xff;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);
            return res;
        }
        return S_OK;

    case format_24bppBGR:
    case format_24bppRGB:
        if (prc)
        {
            hr = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (SUCCEEDED(hr) && source_format == format_24bppRGB)
              reverse_bgr8(3, pbBuffer, prc->Width, prc->Height, cbStride);
            return hr;
        }
        return S_OK;
    case format_32bppBGR:
    case format_32bppBGRA:
    case format_32bppPBGRA:
    case format_32bppRGBA:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcpixel;
            BYTE *dstrow;
            BYTE *dstpixel;

            srcstride = 4 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;

                if (source_format == format_32bppRGBA)
                {
                    for (y = 0; y < prc->Height; y++)
                    {
                        srcpixel = srcrow;
                        dstpixel = dstrow;
                        for (x = 0; x < prc->Width; x++) {
                            *dstpixel++ = srcpixel[2]; /* blue */
                            *dstpixel++ = srcpixel[1]; /* green */
                            *dstpixel++ = srcpixel[0]; /* red */
                            srcpixel += 4;
                        }
                        srcrow += srcstride;
                        dstrow += cbStride;
                    }
                }
                else
                {
                    for (y = 0; y < prc->Height; y++)
                    {
                        srcpixel = srcrow;
                        dstpixel = dstrow;
                        for (x = 0; x < prc->Width; x++) {
                            *dstpixel++ = *srcpixel++; /* blue */
                            *dstpixel++ = *srcpixel++; /* green */
                            *dstpixel++ = *srcpixel++; /* red */
                            srcpixel++; /* alpha */
                        }
                        srcrow += srcstride;
                        dstrow += cbStride;
                    }
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;

    case format_32bppGrayFloat:
        if (prc)
        {
            BYTE *srcdata;
            UINT srcstride, srcdatasize;

            srcstride = 4 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(hr))
            {
                INT x, y;
                BYTE *src = srcdata, *dst = pbBuffer;

                for (y = 0; y < prc->Height; y++)
                {
                    float *gray_float = (float *)src;
                    BYTE *bgr = dst;

                    for (x = 0; x < prc->Width; x++)
                    {
                        BYTE gray = (BYTE)floorf(to_sRGB_component(gray_float[x]) * 255.0f + 0.51f);
                        *bgr++ = gray;
                        *bgr++ = gray;
                        *bgr++ = gray;
                    }
                    src += srcstride;
                    dst += cbStride;
                }
            }

            free(srcdata);

            return hr;
        }
        return S_OK;

    case format_32bppCMYK:
        if (prc)
        {
            BYTE *srcdata;
            UINT srcstride, srcdatasize;

            srcstride = 4 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
            if (SUCCEEDED(hr))
            {
                INT x, y;
                BYTE *src = srcdata, *dst = pbBuffer;

                for (y = 0; y < prc->Height; y++)
                {
                    BYTE *cmyk = src;
                    BYTE *bgr = dst;

                    for (x = 0; x < prc->Width; x++)
                    {
                        BYTE c = cmyk[0], m = cmyk[1], y = cmyk[2], k = cmyk[3];
                        bgr[0] = (255 - y) * (255 - k) / 255; /* B */
                        bgr[1] = (255 - m) * (255 - k) / 255; /* G */
                        bgr[2] = (255 - c) * (255 - k) / 255; /* R */
                        cmyk += 4;
                        bgr += 3;
                    }
                    src += srcstride;
                    dst += cbStride;
                }
            }

            free(srcdata);
            return hr;
        }
        return S_OK;

    default:
    {
        UINT srcstride, srcdatasize;
        const BYTE *srcpixel, *srcrow;
        BYTE *dstpixel, *srcdata, *dstrow;
        INT x, y;

        if (!prc)
            return copypixels_to_32bppBGRA(This, NULL, 0, 0, NULL, source_format);

        srcstride = 4 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = copypixels_to_32bppBGRA(This, prc, srcstride, srcdatasize, srcdata, source_format);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = srcrow;
                dstpixel = dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = *srcpixel++;
                    srcpixel++;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }
        free(srcdata);
        return hr;
    }
    }
}

static HRESULT copypixels_to_24bppRGB(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_8bppIndexed:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcbyte;
            BYTE *dstrow;
            BYTE *dstpixel;
            WICColor colors[256];
            IWICPalette *palette;
            UINT actualcolors;

            res = PaletteImpl_Create(&palette);
            if (FAILED(res)) return res;

            res = IWICBitmapSource_CopyPalette(This->source, palette);
            if (SUCCEEDED(res))
                res = IWICPalette_GetColors(palette, 256, colors, &actualcolors);

            IWICPalette_Release(palette);

            if (FAILED(res)) return res;

            srcstride = prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcbyte = srcrow;
                    dstpixel = dstrow;
                    for (x=0; x<prc->Width; x++)
                    {
                        DWORD argb = colors[*srcbyte++];
                        *dstpixel++ = (argb >> 16) & 0xff;
                        *dstpixel++ = (argb >> 8) & 0xff;
                        *dstpixel++ =  argb & 0xff;
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);
            return res;
        }
        return S_OK;

    case format_24bppBGR:
    case format_24bppRGB:
        if (prc)
        {
            hr = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            if (SUCCEEDED(hr) && source_format == format_24bppBGR)
              reverse_bgr8(3, pbBuffer, prc->Width, prc->Height, cbStride);
            return hr;
        }
        return S_OK;
    case format_32bppBGR:
    case format_32bppBGRA:
    case format_32bppPBGRA:
        if (prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const BYTE *srcpixel;
            BYTE *dstrow;
            BYTE *dstpixel;
            BYTE tmppixel[3];

            srcstride = 4 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);

            if (SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for (y=0; y<prc->Height; y++) {
                    srcpixel=srcrow;
                    dstpixel=dstrow;
                    for (x=0; x<prc->Width; x++) {
                        tmppixel[0]=*srcpixel++; /* blue */
                        tmppixel[1]=*srcpixel++; /* green */
                        tmppixel[2]=*srcpixel++; /* red */
                        srcpixel++; /* alpha */

                        *dstpixel++=tmppixel[2]; /* red */
                        *dstpixel++=tmppixel[1]; /* green */
                        *dstpixel++=tmppixel[0]; /* blue */
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }

            free(srcdata);

            return res;
        }
        return S_OK;
    default:
        FIXME("Unimplemented conversion path! (%d)\n", source_format);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
}

static HRESULT copypixels_to_32bppGrayFloat(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_32bppBGR:
    case format_32bppBGRA:
    case format_32bppPBGRA:
    case format_32bppGrayFloat:
        if (prc)
        {
            hr = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            break;
        }
        return S_OK;

    default:
        hr = copypixels_to_32bppBGRA(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
        break;
    }

    if (SUCCEEDED(hr) && prc && source_format != format_32bppGrayFloat)
    {
        INT x, y;
        BYTE *p = pbBuffer;

        for (y = 0; y < prc->Height; y++)
        {
            BYTE *bgr = p;
            for (x = 0; x < prc->Width; x++)
            {
                float gray = (bgr[2] * 0.2126f + bgr[1] * 0.7152f + bgr[0] * 0.0722f) / 255.0f;
                *(float *)bgr = gray;
                bgr += 4;
            }
            p += cbStride;
        }
    }
    return hr;
}

static HRESULT copypixels_to_8bppGray(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;
    BYTE *srcdata;
    UINT srcstride, srcdatasize;

    if (source_format == format_8bppGray)
    {
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);

        return S_OK;
    }

    if (source_format == format_32bppGrayFloat)
    {
        hr = S_OK;

        if (prc)
        {
            srcstride = 4 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
            if (SUCCEEDED(hr))
            {
                INT x, y;
                BYTE *src = srcdata, *dst = pbBuffer;

                for (y=0; y < prc->Height; y++)
                {
                    float *srcpixel = (float*)src;
                    BYTE *dstpixel = dst;

                    for (x=0; x < prc->Width; x++)
                        *dstpixel++ = (BYTE)floorf(to_sRGB_component(*srcpixel++) * 255.0f + 0.51f);

                    src += srcstride;
                    dst += cbStride;
                }
            }

            free(srcdata);
        }

        return hr;
    }

    /* through straight BGRA: Windows undoes premultiplied alpha first and then ignores alpha */
    if (!prc)
        return copypixels_to_32bppBGRA(This, NULL, cbStride, cbBufferSize, pbBuffer, source_format);

    srcstride = 4 * prc->Width;
    srcdatasize = srcstride * prc->Height;

    srcdata = malloc(srcdatasize);
    if (!srcdata) return E_OUTOFMEMORY;

    hr = copypixels_to_32bppBGRA(This, prc, srcstride, srcdatasize, srcdata, source_format);
    if (SUCCEEDED(hr))
    {
        INT x, y;
        BYTE *src = srcdata, *dst = pbBuffer;

        for (y = 0; y < prc->Height; y++)
        {
            BYTE *bgr = src;

            for (x = 0; x < prc->Width; x++)
            {
                dst[x] = bgr_to_gray8(bgr);
                bgr += 4;
            }
            src += srcstride;
            dst += cbStride;
        }
    }

    free(srcdata);
    return hr;
}

static UINT rgb_to_palette_index(BYTE bgr[3], WICColor *colors, UINT count)
{
    UINT best_diff, best_index, i;

    best_diff = ~0;
    best_index = 0;

    for (i = 0; i < count; i++)
    {
        BYTE pal_r, pal_g, pal_b;
        UINT diff_r, diff_g, diff_b, diff;

        pal_r = colors[i] >> 16;
        pal_g = colors[i] >> 8;
        pal_b = colors[i];

        diff_r = bgr[2] - pal_r;
        diff_g = bgr[1] - pal_g;
        diff_b = bgr[0] - pal_b;

        diff = diff_r * diff_r + diff_g * diff_g + diff_b * diff_b;
        if (diff == 0) return i;

        if (diff < best_diff)
        {
            best_diff = diff;
            best_index = i;
        }
    }

    return best_index;
}

static HRESULT copypixels_to_8bppIndexed(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;
    BYTE *srcdata;
    WICColor colors[256];
    UINT srcstride, srcdatasize, count;

    if (source_format == format_8bppIndexed)
    {
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);

        return S_OK;
    }

    if (!prc)
        return copypixels_to_24bppBGR(This, NULL, cbStride, cbBufferSize, pbBuffer, source_format);

    if (!This->palette) return WINCODEC_ERR_WRONGSTATE;

    hr = IWICPalette_GetColors(This->palette, 256, colors, &count);
    if (hr != S_OK) return hr;

    srcstride = 3 * prc->Width;
    srcdatasize = srcstride * prc->Height;

    srcdata = malloc(srcdatasize);
    if (!srcdata) return E_OUTOFMEMORY;

    hr = copypixels_to_24bppBGR(This, prc, srcstride, srcdatasize, srcdata, source_format);
    if (SUCCEEDED(hr))
    {
        INT x, y;
        BYTE *src = srcdata, *dst = pbBuffer;

        for (y = 0; y < prc->Height; y++)
        {
            BYTE *bgr = src;

            for (x = 0; x < prc->Width; x++)
            {
                dst[x] = rgb_to_palette_index(bgr, colors, count);
                bgr += 3;
            }
            src += srcstride;
            dst += cbStride;
        }
    }

    free(srcdata);
    return hr;
}

static HRESULT copypixels_to_1bppIndexed(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    switch (source_format)
    {
    case format_1bppIndexed:
    case format_BlackWhite:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    default:
        FIXME("Unimplemented conversion path! %d\n", source_format);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
}

static HRESULT copypixels_to_BlackWhite(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    switch (source_format)
    {
    case format_BlackWhite:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;

    case format_1bppIndexed:
        if (prc)
        {
            HRESULT res;
            IWICPalette *palette;
            WICColor colors[2];
            UINT actualcolors;
            BOOL invert = FALSE;

            res = PaletteImpl_Create(&palette);
            if (FAILED(res)) return res;

            res = IWICBitmapSource_CopyPalette(This->source, palette);
            if (SUCCEEDED(res))
                res = IWICPalette_GetColors(palette, 2, colors, &actualcolors);

            IWICPalette_Release(palette);
            if (FAILED(res)) return res;

            /* BlackWhite: bit 1 = white (0xFFFFFFFF), bit 0 = black (0xFF000000).
             * If the indexed palette has white first, we need to invert. */
            if (actualcolors >= 2 && (colors[0] & 0xFFFFFF) > (colors[1] & 0xFFFFFF))
                invert = TRUE;

            res = IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);

            if (SUCCEEDED(res) && invert)
            {
                UINT srcstride = (prc->Width + 7) / 8;
                INT y;
                BYTE *row = pbBuffer;
                for (y = 0; y < prc->Height; y++)
                {
                    UINT i;
                    for (i = 0; i < srcstride; i++)
                        row[i] = ~row[i];
                    row += cbStride;
                }
            }

            return res;
        }
        return S_OK;

    default:
        /* For all other formats, convert via 32bppBGRA and threshold. */
        if (prc)
        {
            HRESULT res;
            INT x, y;
            UINT bgra_stride, bgra_size;
            BYTE *bgra_data, *bgra_row, *dst_row;

            bgra_stride = prc->Width * 4;
            bgra_size = bgra_stride * prc->Height;

            bgra_data = malloc(bgra_size);
            if (!bgra_data) return E_OUTOFMEMORY;

            res = copypixels_to_32bppBGRA(This, prc, bgra_stride, bgra_size, bgra_data, source_format);

            if (SUCCEEDED(res))
            {
                bgra_row = bgra_data;
                dst_row = pbBuffer;
                for (y = 0; y < prc->Height; y++)
                {
                    for (x = 0; x < prc->Width; x++)
                    {
                        BYTE b = bgra_row[x * 4];
                        BYTE g = bgra_row[x * 4 + 1];
                        BYTE r = bgra_row[x * 4 + 2];
                        /* Luminance threshold: >= 128 -> white (bit=1), < 128 -> black (bit=0) */
                        if ((r * 77 + g * 150 + b * 29) >= 128 * 256)
                            dst_row[x >> 3] |= 0x80 >> (x & 7);
                        else
                            dst_row[x >> 3] &= ~(0x80 >> (x & 7));
                    }
                    bgra_row += bgra_stride;
                    dst_row += cbStride;
                }
            }

            free(bgra_data);
            return res;
        }
        return S_OK;
    }
}

static HRESULT copypixels_to_16bppBGRA5551(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    switch (source_format)
    {
    case format_16bppBGRA5551:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    case format_32bppBGRA:
        if(prc)
        {
            HRESULT res;
            INT x, y;
            BYTE *srcdata;
            UINT srcstride, srcdatasize;
            const BYTE *srcrow;
            const DWORD *srcpixel;
            BYTE *dstrow;
            DWORD srcval = 0;
            WORD *dstpixel;

            int a, r, g, b;

            srcstride = 4 * prc->Width;
            srcdatasize = srcstride * prc->Height;

            srcdata = malloc(srcdatasize);
            if (!srcdata) return E_OUTOFMEMORY;

            res = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
            if(SUCCEEDED(res))
            {
                srcrow = srcdata;
                dstrow = pbBuffer;
                for(y=0; y< prc->Height; y++) {
                    srcpixel = (const DWORD*)srcrow;
                    dstpixel = (WORD *)dstrow;
                    for(x=0; x<prc->Width; x++) {
                        srcval=*srcpixel++;
                        a = (srcval & 0xff000000) >> 24;
                        r = (srcval & 0x00ff0000) >> 16;
                        g = (srcval & 0x0000ff00) >> 8;
                        b = (srcval & 0x000000ff);
                        a = (a >> 7) << 15;
                        r = (r >> 3) << 10;
                        g = (g >> 3) << 5;
                        b = (b >> 3);
                        *dstpixel++ = (a|r|g|b);
                    }
                    srcrow += srcstride;
                    dstrow += cbStride;
                }
            }
            free(srcdata);
            return res;
        }
        return S_OK;
    default:
        FIXME("Unimplemented conversion path! %d\n", source_format);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
}

static HRESULT copypixels_to_64bppRGBA(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_64bppRGBA:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;

    case format_48bppRGB:
    {
        UINT srcstride, srcdatasize;
        const USHORT *srcpixel;
        const BYTE *srcrow;
        USHORT *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 6 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = (USHORT *)srcrow;
                dstpixel= (USHORT *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = 65535;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }
        free(srcdata);
        return hr;
    }

    case format_32bppRGBA:
    {
        UINT srcstride, srcdatasize;
        const BYTE *srcpixel;
        const BYTE *srcrow;
        WORD *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 4 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = srcrow;
                dstpixel = (WORD *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    *dstpixel++ = srcpixel[0] * 257;
                    *dstpixel++ = srcpixel[1] * 257;
                    *dstpixel++ = srcpixel[2] * 257;
                    *dstpixel++ = srcpixel[3] * 257;
                    srcpixel += 4;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }
        free(srcdata);
        return hr;
    }

    default:
    case format_32bppBGRA:
    {
        UINT srcstride, srcdatasize;
        const BYTE *srcpixel;
        const BYTE *srcrow;
        WORD *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 4 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        if (source_format == format_32bppBGRA)
            hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        else
            hr = copypixels_to_32bppBGRA(This, prc, srcstride, srcdatasize, srcdata, source_format);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = srcrow;
                dstpixel = (WORD *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    *dstpixel++ = srcpixel[2] * 257;
                    *dstpixel++ = srcpixel[1] * 257;
                    *dstpixel++ = srcpixel[0] * 257;
                    *dstpixel++ = srcpixel[3] * 257;
                    srcpixel += 4;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }
        free(srcdata);
        return hr;
    }
    }
}

static HRESULT copypixels_to_64bppPRGBA(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
        case format_64bppPRGBA:
            if (prc)
                return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
            return S_OK;
        case format_32bppPBGRA:
        case format_32bppBGRA:
        {
            hr = copypixels_to_64bppRGBA(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
            if (SUCCEEDED(hr) && prc)
            {
                WORD *dstrow;
                INT x, y;

                for (y=0; y<prc->Height; y++)
                {
                    dstrow = (WORD *)&pbBuffer[cbStride*y];
                    for (x=0; x<prc->Width; x++)
                    {
                        WORD alpha = dstrow[4*x+3];

                        if (alpha != 65535)
                        {
                            dstrow[4*x] = (dstrow[4*x] * alpha) / 65536;
                            dstrow[4*x+1] = (dstrow[4*x+1] * alpha) / 65536;
                            dstrow[4*x+2] = (dstrow[4*x+2] * alpha) / 65536;
                        }
                    }
                }
            }
            return hr;
        }
        default:
        {
            FIXME("Unimplemented conversion path %d.\n", source_format);
            return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        }
    }
}

static HRESULT copypixels_to_128bppRGBAFloat(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_24bppBGR:
    {
        UINT srcstride, srcdatasize;
        const BYTE *srcpixel;
        const BYTE *srcrow;
        float *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 3 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = srcrow;
                dstpixel= (float *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    dstpixel[2] = from_sRGB_component(*srcpixel++ / 255.0f);
                    dstpixel[1] = from_sRGB_component(*srcpixel++ / 255.0f);
                    dstpixel[0] = from_sRGB_component(*srcpixel++ / 255.0f);
                    dstpixel[3] = 1.0f;

                    dstpixel += 4;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }

        free(srcdata);
        return hr;
    }
    case format_32bppBGRA:
    {
        UINT srcstride, srcdatasize;
        const BYTE *srcpixel;
        const BYTE *srcrow;
        float *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 4 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = srcrow;
                dstpixel= (float *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    dstpixel[2] = from_sRGB_component(*srcpixel++ / 255.0f);
                    dstpixel[1] = from_sRGB_component(*srcpixel++ / 255.0f);
                    dstpixel[0] = from_sRGB_component(*srcpixel++ / 255.0f);
                    dstpixel[3] = *srcpixel++ / 255.0f;

                    dstpixel += 4;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }

        free(srcdata);
        return hr;
    }
    case format_64bppPRGBA:
    {
        UINT srcstride, srcdatasize;
        const WORD *srcpixel;
        const BYTE *srcrow;
        float *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 8 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = (WORD *)srcrow;
                dstpixel= (float *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    float alpha = srcpixel[3];
                    if (alpha != 0)
                    {
                        *dstpixel++ = from_sRGB_component(srcpixel[0] / alpha);
                        *dstpixel++ = from_sRGB_component(srcpixel[1] / alpha);
                        *dstpixel++ = from_sRGB_component(srcpixel[2] / alpha);
                    }
                    else
                    {
                        *dstpixel++ = from_sRGB_component(srcpixel[0] / 65535.0f);
                        *dstpixel++ = from_sRGB_component(srcpixel[1] / 65535.0f);
                        *dstpixel++ = from_sRGB_component(srcpixel[2] / 65535.0f);
                    }
                    *dstpixel++ = alpha / 65535.0f;

                    srcpixel += 4;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }

        free(srcdata);
        return hr;
    }
    default:
        FIXME("Unimplemented conversion path %d.\n", source_format);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
}

static HRESULT copypixels_to_128bppPRGBAFloat(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_128bppPRGBAFloat:
        if (prc)
            return IWICBitmapSource_CopyPixels(This->source, prc, cbStride, cbBufferSize, pbBuffer);
        return S_OK;
    case format_64bppPRGBA:
        {
            hr = copypixels_to_128bppRGBAFloat(This, prc, cbStride, cbBufferSize, pbBuffer, source_format);
            if (SUCCEEDED(hr) && prc)
            {
                float *dstrow;
                INT x, y;

                for (y=0; y<prc->Height; y++)
                {
                    dstrow = (float *)&pbBuffer[cbStride*y];
                    for (x=0; x<prc->Width; x++)
                    {
                        float alpha = dstrow[4*x+3];

                        if (alpha != 65535)
                        {
                            dstrow[4*x] = dstrow[4*x] * alpha;
                            dstrow[4*x+1] = dstrow[4*x+1] * alpha;
                            dstrow[4*x+2] = dstrow[4*x+2] * alpha;
                        }
                    }
                }
            }
            return hr;
        }
    default:
        FIXME("Unimplemented conversion path %d.\n", source_format);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
}

static HRESULT copypixels_to_128bppRGBFloat(struct FormatConverter *This, const WICRect *prc,
    UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer, enum pixelformat source_format)
{
    HRESULT hr;

    switch (source_format)
    {
    case format_48bppRGB:
    {
        UINT srcstride, srcdatasize;
        const USHORT *srcpixel;
        const BYTE *srcrow;
        float *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 6 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = (USHORT *)srcrow;
                dstpixel= (float *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    *dstpixel++ = from_sRGB_component(*srcpixel++ / 65535.0f);
                    *dstpixel++ = from_sRGB_component(*srcpixel++ / 65535.0f);
                    *dstpixel++ = from_sRGB_component(*srcpixel++ / 65535.0f);
                    *dstpixel++ = 1.0f;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }

        free(srcdata);
        return hr;
    }
    case format_96bppRGBFloat:
    {
        UINT srcstride, srcdatasize;
        const float *srcpixel;
        const BYTE *srcrow;
        float *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 12 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = (const float *)srcrow;
                dstpixel = (float *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = *srcpixel++;
                    *dstpixel++ = 1.0f;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }

        free(srcdata);
        return hr;
    }
    case format_48bppRGBHalf:
    {
        UINT srcstride, srcdatasize;
        const USHORT *srcpixel;
        const BYTE *srcrow;
        float *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 6 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = (USHORT *)srcrow;
                dstpixel= (float *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    *dstpixel++ = float_16_to_32(*srcpixel++);
                    *dstpixel++ = float_16_to_32(*srcpixel++);
                    *dstpixel++ = float_16_to_32(*srcpixel++);
                    *dstpixel++ = 1.0f;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }

        free(srcdata);
        return hr;
    }
    case format_16bppGrayHalf:
    {
        UINT srcstride, srcdatasize;
        const USHORT *srcpixel;
        const BYTE *srcrow;
        float *dstpixel;
        BYTE *srcdata;
        BYTE *dstrow;
        INT x, y;

        if (!prc)
            return S_OK;

        srcstride = 2 * prc->Width;
        srcdatasize = srcstride * prc->Height;

        srcdata = malloc(srcdatasize);
        if (!srcdata) return E_OUTOFMEMORY;

        hr = IWICBitmapSource_CopyPixels(This->source, prc, srcstride, srcdatasize, srcdata);
        if (SUCCEEDED(hr))
        {
            srcrow = srcdata;
            dstrow = pbBuffer;
            for (y = 0; y < prc->Height; y++)
            {
                srcpixel = (USHORT *)srcrow;
                dstpixel= (float *)dstrow;
                for (x = 0; x < prc->Width; x++)
                {
                    float f32 = float_16_to_32(*srcpixel++);

                    *dstpixel++ = f32;
                    *dstpixel++ = f32;
                    *dstpixel++ = f32;
                    *dstpixel++ = 1.0f;
                }
                srcrow += srcstride;
                dstrow += cbStride;
            }
        }

        free(srcdata);
        return hr;
    }

    default:
        FIXME("Unimplemented conversion path %d.\n", source_format);
        return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
}

static const struct pixelformatinfo supported_formats[] = {
    {format_1bppIndexed, &GUID_WICPixelFormat1bppIndexed, copypixels_to_1bppIndexed, TRUE},
    {format_2bppIndexed, &GUID_WICPixelFormat2bppIndexed, NULL, TRUE},
    {format_4bppIndexed, &GUID_WICPixelFormat4bppIndexed, NULL, TRUE},
    {format_8bppIndexed, &GUID_WICPixelFormat8bppIndexed, copypixels_to_8bppIndexed, TRUE},
    {format_BlackWhite, &GUID_WICPixelFormatBlackWhite, copypixels_to_BlackWhite},
    {format_2bppGray, &GUID_WICPixelFormat2bppGray, NULL},
    {format_4bppGray, &GUID_WICPixelFormat4bppGray, NULL},
    {format_8bppGray, &GUID_WICPixelFormat8bppGray, copypixels_to_8bppGray},
    {format_16bppGray, &GUID_WICPixelFormat16bppGray, NULL},
    {format_16bppGrayHalf, &GUID_WICPixelFormat16bppGrayHalf},
    {format_16bppBGR555, &GUID_WICPixelFormat16bppBGR555, NULL},
    {format_16bppBGR565, &GUID_WICPixelFormat16bppBGR565, NULL},
    {format_16bppBGRA5551, &GUID_WICPixelFormat16bppBGRA5551, copypixels_to_16bppBGRA5551},
    {format_24bppBGR, &GUID_WICPixelFormat24bppBGR, copypixels_to_24bppBGR},
    {format_24bppRGB, &GUID_WICPixelFormat24bppRGB, copypixels_to_24bppRGB},
    {format_32bppGrayFloat, &GUID_WICPixelFormat32bppGrayFloat, copypixels_to_32bppGrayFloat},
    {format_32bppBGR, &GUID_WICPixelFormat32bppBGR, copypixels_to_32bppBGR},
    {format_32bppRGB, &GUID_WICPixelFormat32bppRGB, copypixels_to_32bppRGB},
    {format_32bppBGRA, &GUID_WICPixelFormat32bppBGRA, copypixels_to_32bppBGRA},
    {format_32bppRGBA, &GUID_WICPixelFormat32bppRGBA, copypixels_to_32bppRGBA},
    {format_32bppPBGRA, &GUID_WICPixelFormat32bppPBGRA, copypixels_to_32bppPBGRA},
    {format_32bppPRGBA, &GUID_WICPixelFormat32bppPRGBA, copypixels_to_32bppPRGBA},
    {format_48bppRGB, &GUID_WICPixelFormat48bppRGB, NULL},
    {format_64bppRGBA, &GUID_WICPixelFormat64bppRGBA, copypixels_to_64bppRGBA},
    {format_32bppCMYK, &GUID_WICPixelFormat32bppCMYK, NULL},
    {format_8bppAlpha, &GUID_WICPixelFormat8bppAlpha, NULL},
    {format_48bppBGR, &GUID_WICPixelFormat48bppBGR, NULL},
    {format_64bppRGB, &GUID_WICPixelFormat64bppRGB, NULL},
    {format_64bppBGRA, &GUID_WICPixelFormat64bppBGRA, NULL},
    {format_64bppPRGBA, &GUID_WICPixelFormat64bppPRGBA, copypixels_to_64bppPRGBA},
    {format_64bppPBGRA, &GUID_WICPixelFormat64bppPBGRA, NULL},
    {format_32bppBGR101010, &GUID_WICPixelFormat32bppBGR101010, NULL},
    {format_96bppRGBFloat, &GUID_WICPixelFormat96bppRGBFloat, NULL},
    {format_128bppRGBAFloat, &GUID_WICPixelFormat128bppRGBAFloat, copypixels_to_128bppRGBAFloat },
    {format_128bppPRGBAFloat, &GUID_WICPixelFormat128bppPRGBAFloat, copypixels_to_128bppPRGBAFloat},
    {format_128bppRGBFloat, &GUID_WICPixelFormat128bppRGBFloat, copypixels_to_128bppRGBFloat },
    {format_32bppR10G10B10A2, &GUID_WICPixelFormat32bppR10G10B10A2, NULL},
    {format_48bppRGBHalf, &GUID_WICPixelFormat48bppRGBHalf},
    {0}
};

static const struct pixelformatinfo *get_formatinfo(const WICPixelFormatGUID *format)
{
    UINT i;

    for (i=0; supported_formats[i].guid; i++)
        if (IsEqualGUID(supported_formats[i].guid, format)) return &supported_formats[i];

    return NULL;
}

static HRESULT WINAPI FormatConverter_QueryInterface(IWICFormatConverter *iface, REFIID iid,
    void **ppv)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);
    TRACE("(%p,%s,%p)\n", iface, debugstr_guid(iid), ppv);

    if (!ppv) return E_INVALIDARG;

    if (IsEqualIID(&IID_IUnknown, iid) ||
        IsEqualIID(&IID_IWICBitmapSource, iid) ||
        IsEqualIID(&IID_IWICFormatConverter, iid))
    {
        *ppv = &This->IWICFormatConverter_iface;
    }
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    IUnknown_AddRef((IUnknown*)*ppv);
    return S_OK;
}

static ULONG WINAPI FormatConverter_AddRef(IWICFormatConverter *iface)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);
    ULONG ref = InterlockedIncrement(&This->ref);

    TRACE("(%p) refcount=%lu\n", iface, ref);

    return ref;
}

static ULONG WINAPI FormatConverter_Release(IWICFormatConverter *iface)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    TRACE("(%p) refcount=%lu\n", iface, ref);

    if (ref == 0)
    {
        This->lock.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection(&This->lock);
        if (This->source) IWICBitmapSource_Release(This->source);
        if (This->palette) IWICPalette_Release(This->palette);
        free(This);
    }

    return ref;
}

static HRESULT WINAPI FormatConverter_GetSize(IWICFormatConverter *iface,
    UINT *puiWidth, UINT *puiHeight)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);

    TRACE("(%p,%p,%p)\n", iface, puiWidth, puiHeight);

    if (This->source)
        return IWICBitmapSource_GetSize(This->source, puiWidth, puiHeight);
    else
        return WINCODEC_ERR_NOTINITIALIZED;
}

static HRESULT WINAPI FormatConverter_GetPixelFormat(IWICFormatConverter *iface,
    WICPixelFormatGUID *pPixelFormat)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);

    TRACE("(%p,%p)\n", iface, pPixelFormat);

    if (This->source)
        memcpy(pPixelFormat, This->dst_format->guid, sizeof(GUID));
    else
        return WINCODEC_ERR_NOTINITIALIZED;

    return S_OK;
}

static HRESULT WINAPI FormatConverter_GetResolution(IWICFormatConverter *iface,
    double *pDpiX, double *pDpiY)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);

    TRACE("(%p,%p,%p)\n", iface, pDpiX, pDpiY);

    if (This->source)
        return IWICBitmapSource_GetResolution(This->source, pDpiX, pDpiY);
    else
        return WINCODEC_ERR_NOTINITIALIZED;
}

static HRESULT WINAPI FormatConverter_CopyPalette(IWICFormatConverter *iface,
    IWICPalette *palette)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);

    TRACE("(%p,%p)\n", iface, palette);

    if (!palette) return E_INVALIDARG;
    if (!This->source) return WINCODEC_ERR_WRONGSTATE;

    if (!This->palette)
    {
        if (This->dst_format->is_indexed_format) return WINCODEC_ERR_WRONGSTATE;
        return IWICBitmapSource_CopyPalette(This->source, palette);
    }

    return IWICPalette_InitializeFromPalette(palette, This->palette);
}

static HRESULT WINAPI FormatConverter_CopyPixels(IWICFormatConverter *iface,
    const WICRect *prc, UINT cbStride, UINT cbBufferSize, BYTE *pbBuffer)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);
    WICRect rc;
    HRESULT hr;
    TRACE("(%p,%s,%u,%u,%p)\n", iface, debug_wic_rect(prc), cbStride, cbBufferSize, pbBuffer);

    if (This->source)
    {
        if (!prc)
        {
            UINT width, height;
            hr = IWICBitmapSource_GetSize(This->source, &width, &height);
            if (FAILED(hr)) return hr;
            rc.X = 0;
            rc.Y = 0;
            rc.Width = width;
            rc.Height = height;
            prc = &rc;
        }

        return This->dst_format->copy_function(This, prc, cbStride, cbBufferSize,
            pbBuffer, This->src_format->format);
    }
    else
        return WINCODEC_ERR_WRONGSTATE;
}

static HRESULT WINAPI FormatConverter_Initialize(IWICFormatConverter *iface,
    IWICBitmapSource *source, REFWICPixelFormatGUID dstFormat, WICBitmapDitherType dither,
    IWICPalette *palette, double alpha_threshold, WICBitmapPaletteType palette_type)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);
    const struct pixelformatinfo *srcinfo, *dstinfo;
    GUID srcFormat;
    HRESULT res;

    TRACE("(%p,%p,%s,%u,%p,%0.3f,%u)\n", iface, source, debugstr_guid(dstFormat),
        dither, palette, alpha_threshold, palette_type);

    dstinfo = get_formatinfo(dstFormat);
    if (!dstinfo)
    {
        FIXME("Unsupported destination format %s\n", debugstr_guid(dstFormat));
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }

    if (!palette)
    {
        UINT bpp;
        res = get_pixelformat_bpp(dstFormat, &bpp);
        if (res != S_OK) return res;

        res = PaletteImpl_Create(&palette);
        if (res != S_OK) return res;

        switch (palette_type)
        {
        case WICBitmapPaletteTypeCustom:
            IWICPalette_Release(palette);
            palette = NULL;

            /* Indexed types require a palette */
            if (dstinfo->is_indexed_format)
                return E_INVALIDARG;
            break;

        case WICBitmapPaletteTypeMedianCut:
        {
            if (dstinfo->is_indexed_format)
                res = IWICPalette_InitializeFromBitmap(palette, source, 1 << bpp, FALSE);
            break;
        }

        default:
            if (dstinfo->is_indexed_format)
                res = IWICPalette_InitializePredefined(palette, palette_type, FALSE);
            break;
        }

        if (res != S_OK)
        {
            IWICPalette_Release(palette);
            return res;
        }
    }
    else
        IWICPalette_AddRef(palette);

    EnterCriticalSection(&This->lock);

    if (This->source)
    {
        res = WINCODEC_ERR_WRONGSTATE;
        goto end;
    }

    res = IWICBitmapSource_GetPixelFormat(source, &srcFormat);
    if (FAILED(res)) goto end;

    srcinfo = get_formatinfo(&srcFormat);
    if (!srcinfo)
    {
        res = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        FIXME("Unsupported source format %s\n", debugstr_guid(&srcFormat));
        goto end;
    }

    if (dstinfo->copy_function)
    {
        IWICBitmapSource_AddRef(source);
        This->src_format = srcinfo;
        This->dst_format = dstinfo;
        This->dither = dither;
        This->alpha_threshold = alpha_threshold;
        This->palette = palette;
        This->source = source;
    }
    else
    {
        FIXME("Unsupported conversion %s -> %s\n", debugstr_guid(&srcFormat), debugstr_guid(dstFormat));
        res = WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }

end:

    LeaveCriticalSection(&This->lock);

    if (res != S_OK && palette)
        IWICPalette_Release(palette);

    return res;
}

static HRESULT WINAPI FormatConverter_CanConvert(IWICFormatConverter *iface,
    REFWICPixelFormatGUID srcPixelFormat, REFWICPixelFormatGUID dstPixelFormat,
    BOOL *pfCanConvert)
{
    FormatConverter *This = impl_from_IWICFormatConverter(iface);
    const struct pixelformatinfo *srcinfo, *dstinfo;

    TRACE("(%p,%s,%s,%p)\n", iface, debugstr_guid(srcPixelFormat),
        debugstr_guid(dstPixelFormat), pfCanConvert);

    srcinfo = get_formatinfo(srcPixelFormat);
    if (!srcinfo)
    {
        *pfCanConvert = FALSE;
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }

    dstinfo = get_formatinfo(dstPixelFormat);
    if (!dstinfo)
    {
        *pfCanConvert = FALSE;
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }

    if (!dstinfo->copy_function ||
        FAILED(dstinfo->copy_function(This, NULL, 0, 0, NULL, srcinfo->format)))
    {
        if (dstinfo->format != format_32bppR10G10B10A2 &&
                srcinfo->format != format_32bppCMYK && dstinfo->format != format_32bppCMYK)
            FIXME("Unsupported conversion %s -> %s\n", debugstr_guid(srcPixelFormat), debugstr_guid(dstPixelFormat));
        *pfCanConvert = FALSE;
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }

    *pfCanConvert = TRUE;
    return S_OK;
}

static const IWICFormatConverterVtbl FormatConverter_Vtbl = {
    FormatConverter_QueryInterface,
    FormatConverter_AddRef,
    FormatConverter_Release,
    FormatConverter_GetSize,
    FormatConverter_GetPixelFormat,
    FormatConverter_GetResolution,
    FormatConverter_CopyPalette,
    FormatConverter_CopyPixels,
    FormatConverter_Initialize,
    FormatConverter_CanConvert
};

HRESULT FormatConverter_CreateInstance(REFIID iid, void** ppv)
{
    FormatConverter *This;
    HRESULT ret;

    TRACE("(%s,%p)\n", debugstr_guid(iid), ppv);

    *ppv = NULL;

    This = malloc(sizeof(FormatConverter));
    if (!This) return E_OUTOFMEMORY;

    This->IWICFormatConverter_iface.lpVtbl = &FormatConverter_Vtbl;
    This->ref = 1;
    This->source = NULL;
    This->palette = NULL;
    InitializeCriticalSectionEx(&This->lock, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO);
    This->lock.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": FormatConverter.lock");

    ret = IWICFormatConverter_QueryInterface(&This->IWICFormatConverter_iface, iid, ppv);
    IWICFormatConverter_Release(&This->IWICFormatConverter_iface);

    return ret;
}
