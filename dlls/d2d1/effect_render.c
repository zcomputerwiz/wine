/*
 * Rendering of built-in effects (ID2D1DeviceContext::DrawImage)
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

/* The output of an effect graph is computed on the CPU: bitmap inputs are read back, each effect works on premultiplied
 * floating-point pixels in image space (one unit per pixel), and the result is drawn as a bitmap. Supported: the 2D affine
 * transform (nearest and linear interpolation, soft and hard borders), the Gaussian blur, the shadow and the crop; a graph
 * with any other effect is not drawn. Behaviour measured on Windows 11 (WineExplorer tests/uwp/alpc/d2d-effects-probe.cpp): the
 * image's origin goes to the target offset, less the image rectangle's top-left corner when one is given; a soft border
 * grows the bounds by the blur's reach; the shadow is the blurred alpha in the shadow colour (straight colour,
 * premultiplied by the blurred alpha). Windows blurs a downsampled copy, so its values differ slightly from the exact
 * Gaussian used here. */

#include "d2d1_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(d2d);

/* images larger than this (in pixels) are not computed */
#define D2D_EFFECT_MAX_PIXELS (4096 * 4096)
/* a blur pass costing more kernel taps than this (about a second on the CPU) is not computed */
#define D2D_EFFECT_MAX_BLUR_TAPS ((INT64)1 << 28)
/* effects that are inputs of inputs, and so on: a limit against cycles */
#define D2D_EFFECT_MAX_DEPTH 32

struct d2d_cpu_image
{
    float *pixels;  /* premultiplied r, g, b, a */
    int left, top;  /* the image-space position of the first pixel */
    int width, height;
};

static void d2d_cpu_image_cleanup(struct d2d_cpu_image *image)
{
    free(image->pixels);
    memset(image, 0, sizeof(*image));
}

static BOOL d2d_cpu_image_init(struct d2d_cpu_image *image, int left, int top, int width, int height)
{
    memset(image, 0, sizeof(*image));
    image->left = left;
    image->top = top;
    if (width <= 0 || height <= 0) return TRUE;
    if ((INT64)width * height > D2D_EFFECT_MAX_PIXELS)
    {
        FIXME("Effect image of %dx%d pixels is too large.\n", width, height);
        return FALSE;
    }
    if (!(image->pixels = calloc((size_t)width * height * 4, sizeof(float)))) return FALSE;
    image->width = width;
    image->height = height;
    return TRUE;
}

static const float *d2d_cpu_image_texel(const struct d2d_cpu_image *image, int x, int y, BOOL clamp)
{
    static const float transparent[4];

    x -= image->left;
    y -= image->top;
    if (!image->width || !image->height) return transparent;
    if (clamp)
    {
        x = max(0, min(image->width - 1, x));
        y = max(0, min(image->height - 1, y));
    }
    else if (x < 0 || y < 0 || x >= image->width || y >= image->height)
    {
        return transparent;
    }
    return &image->pixels[((size_t)y * image->width + x) * 4];
}

static BOOL d2d_effect_render_image(struct d2d_device_context *context, ID2D1Image *image,
        struct d2d_cpu_image *out, unsigned int depth);
static void d2d_effect_rect_set(D2D1_RECT_F *rect, float left, float top, float right, float bottom);

/* Effect graphs are computed in pixels, bitmap inputs at their pixel size whatever their DPI. Transform matrices,
 * standard deviations, image rectangles and target offsets are in the context's units: DIPs, or pixels in
 * D2D1_UNIT_MODE_PIXELS (measured: d2d-effects-probe case 6). This is the scale from those units to pixels. */
static void d2d_effect_unit_scale(const struct d2d_device_context *context, float *x, float *y)
{
    d2d_device_context_get_unit_scale(context, x, y);
}

/* an affine transform in the context's units, made to work on pixels */
static void d2d_effect_matrix_to_pixels(const struct d2d_device_context *context, D2D1_MATRIX_3X2_F *m)
{
    float sx, sy;

    d2d_effect_unit_scale(context, &sx, &sy);
    m->_12 *= sy / sx;
    m->_21 *= sx / sy;
    m->_31 *= sx;
    m->_32 *= sy;
}

/* a standard deviation in the context's units, in pixels */
static float d2d_effect_sigma_to_pixels(const struct d2d_device_context *context, float sigma)
{
    float sx, sy;

    d2d_effect_unit_scale(context, &sx, &sy);
    if (sx != sy)
        FIXME("Blur with different horizontal and vertical DPI (%.8e, %.8e) uses the horizontal one.\n", sx, sy);
    return sigma * sx;
}

/* the pixels of a bitmap, read back through a staging copy */
static BOOL d2d_effect_read_bitmap(struct d2d_device_context *context, ID2D1Bitmap *iface, struct d2d_cpu_image *out)
{
    struct d2d_bitmap *bitmap = unsafe_impl_from_ID2D1Bitmap(iface);
    D3D11_TEXTURE2D_DESC desc;
    D3D11_MAPPED_SUBRESOURCE map;
    ID3D11DeviceContext *d3d_context;
    ID3D11Texture2D *texture, *staging;
    BOOL ret = FALSE;
    unsigned int x, y;

    if (FAILED(ID3D11Resource_QueryInterface(bitmap->resource, &IID_ID3D11Texture2D, (void **)&texture)))
        return FALSE;
    ID3D11Texture2D_GetDesc(texture, &desc);
    if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
            && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
            && desc.Format != DXGI_FORMAT_A8_UNORM)
    {
        FIXME("Unhandled bitmap format %#x.\n", desc.Format);
        ID3D11Texture2D_Release(texture);
        return FALSE;
    }
    desc.Width = bitmap->pixel_size.width;
    desc.Height = bitmap->pixel_size.height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    if (FAILED(ID3D11Device1_CreateTexture2D(context->d3d_device, &desc, NULL, &staging)))
    {
        ID3D11Texture2D_Release(texture);
        return FALSE;
    }
    /* the immediate context is shared by the contexts of a multithreaded factory */
    if (context->cs)
        EnterCriticalSection(context->cs);
    ID3D11Device1_GetImmediateContext(context->d3d_device, &d3d_context);
    ID3D11DeviceContext_CopySubresourceRegion(d3d_context, (ID3D11Resource *)staging, 0, 0, 0, 0,
            (ID3D11Resource *)texture, 0, NULL);
    if (SUCCEEDED(ID3D11DeviceContext_Map(d3d_context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map)))
    {
        if (d2d_cpu_image_init(out, 0, 0, desc.Width, desc.Height))
        {
            for (y = 0; y < desc.Height; ++y)
            {
                const BYTE *row = (const BYTE *)map.pData + y * map.RowPitch;
                float *dst = &out->pixels[(size_t)y * desc.Width * 4];

                for (x = 0; x < desc.Width; ++x, dst += 4)
                {
                    float a;

                    if (desc.Format == DXGI_FORMAT_A8_UNORM)
                    {
                        dst[0] = dst[1] = dst[2] = 0.0f;
                        dst[3] = row[x] / 255.0f;
                        continue;
                    }
                    if (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)
                    {
                        dst[0] = row[x * 4 + 2] / 255.0f;
                        dst[2] = row[x * 4] / 255.0f;
                    }
                    else
                    {
                        dst[0] = row[x * 4] / 255.0f;
                        dst[2] = row[x * 4 + 2] / 255.0f;
                    }
                    dst[1] = row[x * 4 + 1] / 255.0f;
                    a = row[x * 4 + 3] / 255.0f;
                    if (bitmap->format.alphaMode == D2D1_ALPHA_MODE_IGNORE)
                    {
                        a = 1.0f;
                    }
                    else if (bitmap->format.alphaMode == D2D1_ALPHA_MODE_STRAIGHT)
                    {
                        dst[0] *= a;
                        dst[1] *= a;
                        dst[2] *= a;
                    }
                    dst[3] = a;
                }
            }
            ret = TRUE;
        }
        ID3D11DeviceContext_Unmap(d3d_context, (ID3D11Resource *)staging, 0);
    }
    ID3D11DeviceContext_Release(d3d_context);
    if (context->cs)
        LeaveCriticalSection(context->cs);
    ID3D11Texture2D_Release(staging);
    ID3D11Texture2D_Release(texture);
    return ret;
}

static BOOL d2d_effect_render_input(struct d2d_device_context *context, struct d2d_effect *effect, unsigned int index,
        struct d2d_cpu_image *out, unsigned int depth)
{
    if (index >= effect->input_count || !effect->inputs[index])
    {
        /* no input: nothing to draw */
        return d2d_cpu_image_init(out, 0, 0, 0, 0);
    }
    return d2d_effect_render_image(context, effect->inputs[index], out, depth + 1);
}

/* Separable Gaussian blur of all four channels; a soft border lets the result grow by the kernel's reach, a hard one keeps
 * the input's bounds and extends its edge pixels. */
static BOOL d2d_effect_blur(const struct d2d_cpu_image *in, float sigma, BOOL hard, struct d2d_cpu_image *out)
{
    struct d2d_cpu_image tmp;
    float *kernel, sum = 0.0f;
    int radius, x, y, k, c, grow;

    if (!(sigma > 0.0f))
    {
        if (!d2d_cpu_image_init(out, in->left, in->top, in->width, in->height)) return FALSE;
        if (in->pixels) memcpy(out->pixels, in->pixels, (size_t)in->width * in->height * 4 * sizeof(float));
        return TRUE;
    }
    if (sigma > 250.0f) sigma = 250.0f;
    radius = (int)ceilf(3.0f * sigma);
    /* the blur runs on the CPU in pixels times kernel width; Windows blurs a downsampled copy instead */
    grow = hard || !in->width ? 0 : radius;
    if ((INT64)(in->width + 2 * grow) * (in->height + 2 * grow) * (2 * radius + 1) > D2D_EFFECT_MAX_BLUR_TAPS)
    {
        FIXME("Blur of %dx%d pixels with deviation %.8e is too costly.\n", in->width, in->height, sigma);
        return FALSE;
    }
    if (!(kernel = malloc((2 * radius + 1) * sizeof(*kernel)))) return FALSE;
    for (k = -radius; k <= radius; ++k)
        sum += kernel[k + radius] = expf(-(float)(k * k) / (2.0f * sigma * sigma));
    for (k = 0; k <= 2 * radius; ++k) kernel[k] /= sum;

    /* horizontal pass: grown in x only */
    if (!d2d_cpu_image_init(&tmp, in->left - grow, in->top, in->width ? in->width + 2 * grow : 0, in->height))
    {
        free(kernel);
        return FALSE;
    }
    for (y = 0; y < tmp.height; ++y)
        for (x = 0; x < tmp.width; ++x)
        {
            float *dst = &tmp.pixels[((size_t)y * tmp.width + x) * 4];

            for (k = -radius; k <= radius; ++k)
            {
                const float *src = d2d_cpu_image_texel(in, tmp.left + x + k, tmp.top + y, hard);
                for (c = 0; c < 4; ++c) dst[c] += kernel[k + radius] * src[c];
            }
        }
    /* vertical pass */
    if (!d2d_cpu_image_init(out, tmp.left, tmp.top - grow, tmp.width, tmp.height ? tmp.height + 2 * grow : 0))
    {
        d2d_cpu_image_cleanup(&tmp);
        free(kernel);
        return FALSE;
    }
    for (y = 0; y < out->height; ++y)
        for (x = 0; x < out->width; ++x)
        {
            float *dst = &out->pixels[((size_t)y * out->width + x) * 4];

            for (k = -radius; k <= radius; ++k)
            {
                const float *src = d2d_cpu_image_texel(&tmp, out->left + x, out->top + y + k, hard);
                for (c = 0; c < 4; ++c) dst[c] += kernel[k + radius] * src[c];
            }
        }
    d2d_cpu_image_cleanup(&tmp);
    free(kernel);
    return TRUE;
}

static BOOL d2d_effect_render_affine(struct d2d_device_context *context, struct d2d_effect *effect,
        struct d2d_cpu_image *out, unsigned int depth)
{
    D2D1_MATRIX_3X2_F m, inv;
    struct d2d_cpu_image in;
    UINT32 interpolation, border;
    float min_x, min_y, max_x, max_y, px, py;
    BOOL hard, ret;
    int x, y, i;

    if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&interpolation, sizeof(interpolation)))
            || FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_2DAFFINETRANSFORM_PROP_BORDER_MODE,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&border, sizeof(border)))
            || FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&m, sizeof(m))))
        return FALSE;
    d2d_effect_matrix_to_pixels(context, &m);
    if (!d2d_effect_render_input(context, effect, 0, &in, depth)) return FALSE;
    hard = border == D2D1_BORDER_MODE_HARD;

    inv = m;
    if (!in.width || !D2D1InvertMatrix(&inv))
    {
        /* nothing, or a transform that collapses the image */
        d2d_cpu_image_cleanup(&in);
        return d2d_cpu_image_init(out, 0, 0, 0, 0);
    }
    if (interpolation != D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_NEAREST_NEIGHBOR
            && interpolation != D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_LINEAR)
        FIXME("Interpolation mode %u is drawn as linear.\n", interpolation);

    min_x = min_y = INFINITY;
    max_x = max_y = -INFINITY;
    for (i = 0; i < 4; ++i)
    {
        float cx = in.left + ((i & 1) ? in.width : 0), cy = in.top + ((i & 2) ? in.height : 0);
        px = cx * m._11 + cy * m._21 + m._31;
        py = cx * m._12 + cy * m._22 + m._32;
        min_x = fminf(min_x, px);
        min_y = fminf(min_y, py);
        max_x = fmaxf(max_x, px);
        max_y = fmaxf(max_y, py);
    }
    if (!(ret = d2d_cpu_image_init(out, (int)floorf(min_x), (int)floorf(min_y),
            (int)ceilf(max_x) - (int)floorf(min_x), (int)ceilf(max_y) - (int)floorf(min_y))))
    {
        d2d_cpu_image_cleanup(&in);
        return FALSE;
    }
    for (y = 0; y < out->height; ++y)
        for (x = 0; x < out->width; ++x)
        {
            float *dst = &out->pixels[((size_t)y * out->width + x) * 4];
            float ox = out->left + x + 0.5f, oy = out->top + y + 0.5f, fx, fy;
            int ix, iy, c;

            /* the source position, in input image space */
            px = ox * inv._11 + oy * inv._21 + inv._31;
            py = ox * inv._12 + oy * inv._22 + inv._32;
            if (interpolation == D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_NEAREST_NEIGHBOR)
            {
                memcpy(dst, d2d_cpu_image_texel(&in, (int)floorf(px), (int)floorf(py), hard), 4 * sizeof(float));
                continue;
            }
            /* texel centres are at half units */
            ix = (int)floorf(px - 0.5f);
            iy = (int)floorf(py - 0.5f);
            fx = px - 0.5f - ix;
            fy = py - 0.5f - iy;
            for (c = 0; c < 4; ++c)
                dst[c] = (1.0f - fy) * ((1.0f - fx) * d2d_cpu_image_texel(&in, ix, iy, hard)[c]
                        + fx * d2d_cpu_image_texel(&in, ix + 1, iy, hard)[c])
                        + fy * ((1.0f - fx) * d2d_cpu_image_texel(&in, ix, iy + 1, hard)[c]
                        + fx * d2d_cpu_image_texel(&in, ix + 1, iy + 1, hard)[c]);
        }
    d2d_cpu_image_cleanup(&in);
    return TRUE;
}

static BOOL d2d_effect_render_gaussian_blur(struct d2d_device_context *context, struct d2d_effect *effect,
        struct d2d_cpu_image *out, unsigned int depth)
{
    struct d2d_cpu_image in;
    UINT32 border;
    float sigma;
    BOOL ret;

    if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&sigma, sizeof(sigma)))
            || FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&border, sizeof(border))))
        return FALSE;
    if (!d2d_effect_render_input(context, effect, 0, &in, depth)) return FALSE;
    ret = d2d_effect_blur(&in, d2d_effect_sigma_to_pixels(context, sigma), border == D2D1_BORDER_MODE_HARD, out);
    d2d_cpu_image_cleanup(&in);
    return ret;
}

static BOOL d2d_effect_render_shadow(struct d2d_device_context *context, struct d2d_effect *effect,
        struct d2d_cpu_image *out, unsigned int depth)
{
    struct d2d_cpu_image in;
    D2D_VECTOR_4F color;
    size_t i, count;
    float sigma;

    if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&sigma, sizeof(sigma)))
            || FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_SHADOW_PROP_COLOR,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&color, sizeof(color))))
        return FALSE;
    if (!d2d_effect_render_input(context, effect, 0, &in, depth)) return FALSE;
    /* only the alpha is blurred: the colour channels become the shadow colour */
    count = (size_t)in.width * in.height;
    for (i = 0; i < count; ++i) in.pixels[i * 4] = in.pixels[i * 4 + 1] = in.pixels[i * 4 + 2] = 0.0f;
    if (!d2d_effect_blur(&in, d2d_effect_sigma_to_pixels(context, sigma), FALSE, out))
    {
        d2d_cpu_image_cleanup(&in);
        return FALSE;
    }
    d2d_cpu_image_cleanup(&in);
    count = (size_t)out->width * out->height;
    for (i = 0; i < count; ++i)
    {
        float a = out->pixels[i * 4 + 3] * color.w;

        out->pixels[i * 4] = color.x * a;
        out->pixels[i * 4 + 1] = color.y * a;
        out->pixels[i * 4 + 2] = color.z * a;
        out->pixels[i * 4 + 3] = a;
    }
    return TRUE;
}

/* the crop rectangle in pixels: the property is in the context's units, unbounded by default */
static BOOL d2d_effect_crop_rect(struct d2d_device_context *context, struct d2d_effect *effect, D2D1_RECT_F *rect,
        UINT32 *border)
{
    D2D_VECTOR_4F value;
    float sx, sy;

    if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_CROP_PROP_RECT, D2D1_PROPERTY_TYPE_UNKNOWN,
            (BYTE *)&value, sizeof(value)))
            || FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_CROP_PROP_BORDER_MODE,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)border, sizeof(*border))))
        return FALSE;
    d2d_effect_unit_scale(context, &sx, &sy);
    d2d_effect_rect_set(rect, value.x * sx, value.y * sy, value.z * sx, value.w * sy);
    return TRUE;
}

/* The input inside the crop rectangle. A soft border weights the pixels the rectangle's edges cut by the part of them
 * inside; a hard one keeps the pixels whose centre is inside, whole. (Pixel-aligned rectangles, the common case, give
 * the same result either way; the weighting of cut pixels is not checked against Windows.) */
static BOOL d2d_effect_render_crop(struct d2d_device_context *context, struct d2d_effect *effect,
        struct d2d_cpu_image *out, unsigned int depth)
{
    struct d2d_cpu_image in;
    D2D1_RECT_F rect;
    UINT32 border;
    int left, top, right, bottom, x, y, c;
    BOOL hard;

    if (!d2d_effect_crop_rect(context, effect, &rect, &border)) return FALSE;
    if (!d2d_effect_render_input(context, effect, 0, &in, depth)) return FALSE;
    hard = border == D2D1_BORDER_MODE_HARD;

    left = in.left;
    top = in.top;
    right = in.left + in.width;
    bottom = in.top + in.height;
    if (hard)
    {
        /* the pixels whose centre is inside */
        if (rect.left > -INFINITY) left = max(left, (int)ceilf(rect.left - 0.5f));
        if (rect.top > -INFINITY) top = max(top, (int)ceilf(rect.top - 0.5f));
        if (rect.right < INFINITY) right = min(right, (int)ceilf(rect.right - 0.5f));
        if (rect.bottom < INFINITY) bottom = min(bottom, (int)ceilf(rect.bottom - 0.5f));
    }
    else
    {
        if (rect.left > -INFINITY) left = max(left, (int)floorf(rect.left));
        if (rect.top > -INFINITY) top = max(top, (int)floorf(rect.top));
        if (rect.right < INFINITY) right = min(right, (int)ceilf(rect.right));
        if (rect.bottom < INFINITY) bottom = min(bottom, (int)ceilf(rect.bottom));
    }
    if (!in.width || left >= right || top >= bottom)
    {
        d2d_cpu_image_cleanup(&in);
        return d2d_cpu_image_init(out, 0, 0, 0, 0);
    }
    if (!d2d_cpu_image_init(out, left, top, right - left, bottom - top))
    {
        d2d_cpu_image_cleanup(&in);
        return FALSE;
    }
    for (y = 0; y < out->height; ++y)
    {
        float cover_y = 1.0f;

        if (!hard)
            cover_y = fmaxf(0.0f, fminf(top + y + 1.0f, rect.bottom) - fmaxf(top + y, rect.top));
        for (x = 0; x < out->width; ++x)
        {
            const float *src = d2d_cpu_image_texel(&in, left + x, top + y, FALSE);
            float *dst = &out->pixels[((size_t)y * out->width + x) * 4], cover = cover_y;

            if (!hard)
                cover *= fmaxf(0.0f, fminf(left + x + 1.0f, rect.right) - fmaxf(left + x, rect.left));
            for (c = 0; c < 4; ++c) dst[c] = src[c] * cover;
        }
    }
    d2d_cpu_image_cleanup(&in);
    return TRUE;
}

static BOOL d2d_effect_render_image(struct d2d_device_context *context, ID2D1Image *image,
        struct d2d_cpu_image *out, unsigned int depth)
{
    struct d2d_effect *effect;
    ID2D1Bitmap *bitmap;
    CLSID id;
    BOOL ret;

    if (depth > D2D_EFFECT_MAX_DEPTH)
    {
        WARN("Effect graph is too deep.\n");
        return FALSE;
    }
    if (SUCCEEDED(ID2D1Image_QueryInterface(image, &IID_ID2D1Bitmap, (void **)&bitmap)))
    {
        ret = d2d_effect_read_bitmap(context, bitmap, out);
        ID2D1Bitmap_Release(bitmap);
        return ret;
    }
    if (!(effect = d2d_effect_from_image(image))) return FALSE;
    if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_PROPERTY_CLSID, D2D1_PROPERTY_TYPE_CLSID,
            (BYTE *)&id, sizeof(id))))
        return FALSE;
    if (IsEqualGUID(&id, &CLSID_D2D12DAffineTransform))
        return d2d_effect_render_affine(context, effect, out, depth);
    if (IsEqualGUID(&id, &CLSID_D2D1GaussianBlur))
        return d2d_effect_render_gaussian_blur(context, effect, out, depth);
    if (IsEqualGUID(&id, &CLSID_D2D1Shadow))
        return d2d_effect_render_shadow(context, effect, out, depth);
    if (IsEqualGUID(&id, &CLSID_D2D1Crop))
        return d2d_effect_render_crop(context, effect, out, depth);
    FIXME("Effect %s is not drawn.\n", debugstr_guid(&id));
    return FALSE;
}

static void d2d_effect_rect_set(D2D1_RECT_F *rect, float left, float top, float right, float bottom)
{
    rect->left = left;
    rect->top = top;
    rect->right = right;
    rect->bottom = bottom;
}

/* The pixels a blur reaches beyond its input: the kernel's radius, as d2d_effect_blur uses it. Windows blurs a downsampled
 * copy, so its bounds differ from these by a pixel or two (measured: d2d-effects-probe case 1, 2 and 5). */
static int d2d_effect_blur_reach(float sigma)
{
    if (!(sigma > 0.0f)) return 0;
    return (int)ceilf(3.0f * fminf(sigma, 250.0f));
}

/* The bounds, in pixels of image space, of what d2d_effect_render_image computes for an image; FALSE when the graph holds
 * an effect that is not supported. An empty image has empty bounds. */
static BOOL d2d_effect_image_bounds(struct d2d_device_context *context, ID2D1Image *image, D2D1_RECT_F *bounds,
        unsigned int depth)
{
    struct d2d_effect *effect;
    ID2D1Bitmap *bitmap;
    D2D1_RECT_F in;
    UINT32 border;
    float sigma;
    CLSID id;
    int reach;

    if (depth > D2D_EFFECT_MAX_DEPTH) return FALSE;
    if (SUCCEEDED(ID2D1Image_QueryInterface(image, &IID_ID2D1Bitmap, (void **)&bitmap)))
    {
        D2D1_SIZE_U size = ID2D1Bitmap_GetPixelSize(bitmap);

        d2d_effect_rect_set(bounds, 0.0f, 0.0f, size.width, size.height);
        ID2D1Bitmap_Release(bitmap);
        return TRUE;
    }
    if (!(effect = d2d_effect_from_image(image))) return FALSE;
    if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_PROPERTY_CLSID, D2D1_PROPERTY_TYPE_CLSID,
            (BYTE *)&id, sizeof(id))))
        return FALSE;
    if (!IsEqualGUID(&id, &CLSID_D2D12DAffineTransform) && !IsEqualGUID(&id, &CLSID_D2D1GaussianBlur)
            && !IsEqualGUID(&id, &CLSID_D2D1Shadow) && !IsEqualGUID(&id, &CLSID_D2D1Crop))
        return FALSE;

    if (!effect->input_count || !effect->inputs[0])
        d2d_effect_rect_set(&in, 0.0f, 0.0f, 0.0f, 0.0f);
    else if (!d2d_effect_image_bounds(context, effect->inputs[0], &in, depth + 1))
        return FALSE;
    *bounds = in;
    if (in.left >= in.right || in.top >= in.bottom)
    {
        d2d_effect_rect_set(bounds, 0.0f, 0.0f, 0.0f, 0.0f);
        return TRUE;
    }

    if (IsEqualGUID(&id, &CLSID_D2D12DAffineTransform))
    {
        D2D1_MATRIX_3X2_F m;
        float px, py;
        unsigned int i;

        if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX,
                D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&m, sizeof(m))))
            return FALSE;
        d2d_effect_matrix_to_pixels(context, &m);
        /* the corners' bounding box, widened to whole pixels, as d2d_effect_render_affine computes it */
        d2d_effect_rect_set(bounds, INFINITY, INFINITY, -INFINITY, -INFINITY);
        for (i = 0; i < 4; ++i)
        {
            float cx = (i & 1) ? in.right : in.left, cy = (i & 2) ? in.bottom : in.top;

            px = cx * m._11 + cy * m._21 + m._31;
            py = cx * m._12 + cy * m._22 + m._32;
            bounds->left = fminf(bounds->left, px);
            bounds->top = fminf(bounds->top, py);
            bounds->right = fmaxf(bounds->right, px);
            bounds->bottom = fmaxf(bounds->bottom, py);
        }
        bounds->left = floorf(bounds->left);
        bounds->top = floorf(bounds->top);
        bounds->right = ceilf(bounds->right);
        bounds->bottom = ceilf(bounds->bottom);
        if (!(bounds->left < bounds->right && bounds->top < bounds->bottom))
            d2d_effect_rect_set(bounds, 0.0f, 0.0f, 0.0f, 0.0f);
        return TRUE;
    }

    if (IsEqualGUID(&id, &CLSID_D2D1Crop))
    {
        /* the input's bounds within the rectangle, in whole pixels, as d2d_effect_render_crop computes them */
        D2D1_RECT_F rect;

        if (!d2d_effect_crop_rect(context, effect, &rect, &border)) return FALSE;
        if (border == D2D1_BORDER_MODE_HARD)
            d2d_effect_rect_set(&rect, ceilf(rect.left - 0.5f), ceilf(rect.top - 0.5f), ceilf(rect.right - 0.5f),
                    ceilf(rect.bottom - 0.5f));
        else
            d2d_effect_rect_set(&rect, floorf(rect.left), floorf(rect.top), ceilf(rect.right), ceilf(rect.bottom));
        bounds->left = fmaxf(in.left, rect.left);
        bounds->top = fmaxf(in.top, rect.top);
        bounds->right = fminf(in.right, rect.right);
        bounds->bottom = fminf(in.bottom, rect.bottom);
        if (!(bounds->left < bounds->right && bounds->top < bounds->bottom))
            d2d_effect_rect_set(bounds, 0.0f, 0.0f, 0.0f, 0.0f);
        return TRUE;
    }

    if (IsEqualGUID(&id, &CLSID_D2D1GaussianBlur))
    {
        if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,
                D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&sigma, sizeof(sigma)))
                || FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,
                D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&border, sizeof(border))))
            return FALSE;
        if (border == D2D1_BORDER_MODE_HARD) return TRUE;
    }
    else if (FAILED(ID2D1Effect_GetValue(&effect->ID2D1Effect_iface, D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,
            D2D1_PROPERTY_TYPE_UNKNOWN, (BYTE *)&sigma, sizeof(sigma))))
    {
        return FALSE;
    }
    reach = d2d_effect_blur_reach(d2d_effect_sigma_to_pixels(context, sigma));
    bounds->left -= reach;
    bounds->top -= reach;
    bounds->right += reach;
    bounds->bottom += reach;
    return TRUE;
}

/* GetImageLocalBounds of an effect image, in pixels; FALSE when the graph holds an effect that is not supported. */
BOOL d2d_device_context_get_effect_image_bounds(struct d2d_device_context *context, ID2D1Image *image,
        D2D1_RECT_F *bounds)
{
    if (!d2d_effect_from_image(image)) return FALSE;
    return d2d_effect_image_bounds(context, image, bounds, 0);
}

/* Draws the output of an effect graph; FALSE when the graph holds an effect that is not supported. */
BOOL d2d_device_context_draw_effect_image(struct d2d_device_context *context, ID2D1Image *image,
        const D2D1_POINT_2F *target_offset, const D2D1_RECT_F *image_rect, D2D1_INTERPOLATION_MODE interpolation_mode)
{
    D2D1_BITMAP_PROPERTIES1 desc;
    struct d2d_cpu_image result;
    struct d2d_bitmap *bitmap;
    D2D1_RECT_F src, dst;
    D2D1_SIZE_U size;
    float sx, sy;
    BYTE *data;
    size_t i, count;
    HRESULT hr;

    if (!d2d_effect_from_image(image)) return FALSE;
    if (!d2d_effect_render_image(context, image, &result, 0)) return FALSE;
    if (!result.width || !result.height)
    {
        d2d_cpu_image_cleanup(&result);
        return TRUE;
    }

    count = (size_t)result.width * result.height;
    if (!(data = malloc(count * 4)))
    {
        d2d_cpu_image_cleanup(&result);
        return TRUE;
    }
    for (i = 0; i < count; ++i)
    {
        const float *p = &result.pixels[i * 4];
        float a = fminf(fmaxf(p[3], 0.0f), 1.0f);

        data[i * 4] = (BYTE)(fminf(fmaxf(p[2], 0.0f), a) * 255.0f + 0.5f);
        data[i * 4 + 1] = (BYTE)(fminf(fmaxf(p[1], 0.0f), a) * 255.0f + 0.5f);
        data[i * 4 + 2] = (BYTE)(fminf(fmaxf(p[0], 0.0f), a) * 255.0f + 0.5f);
        data[i * 4 + 3] = (BYTE)(a * 255.0f + 0.5f);
    }

    memset(&desc, 0, sizeof(desc));
    desc.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    /* one pixel of the result per target pixel: the bitmap's units are the context's */
    d2d_effect_unit_scale(context, &sx, &sy);
    desc.dpiX = 96.0f * sx;
    desc.dpiY = 96.0f * sy;
    size.width = result.width;
    size.height = result.height;
    hr = d2d_bitmap_create(context, size, data, result.width * 4, &desc, &bitmap);
    free(data);
    if (FAILED(hr))
    {
        ERR("Failed to create the effect bitmap, hr %#lx.\n", hr);
        d2d_cpu_image_cleanup(&result);
        return TRUE;
    }

    /* the part of the image to draw, in image space, and where it goes: the image rectangle's top-left corner (the
     * image's origin when there is none) at the target offset, all in the context's units */
    src.left = result.left / sx;
    src.top = result.top / sy;
    src.right = (result.left + result.width) / sx;
    src.bottom = (result.top + result.height) / sy;
    if (image_rect)
    {
        src.left = fmaxf(src.left, image_rect->left);
        src.top = fmaxf(src.top, image_rect->top);
        src.right = fminf(src.right, image_rect->right);
        src.bottom = fminf(src.bottom, image_rect->bottom);
    }
    if (src.left < src.right && src.top < src.bottom)
    {
        dst = src;
        if (image_rect)
        {
            dst.left -= image_rect->left;
            dst.right -= image_rect->left;
            dst.top -= image_rect->top;
            dst.bottom -= image_rect->top;
        }
        if (target_offset)
        {
            dst.left += target_offset->x;
            dst.right += target_offset->x;
            dst.top += target_offset->y;
            dst.bottom += target_offset->y;
        }
        src.left -= result.left / sx;
        src.right -= result.left / sx;
        src.top -= result.top / sy;
        src.bottom -= result.top / sy;
        d2d_device_context_draw_bitmap(context, (ID2D1Bitmap *)&bitmap->ID2D1Bitmap1_iface, &dst, 1.0f,
                interpolation_mode, &src, NULL, NULL);
    }
    ID2D1Bitmap1_Release(&bitmap->ID2D1Bitmap1_iface);
    d2d_cpu_image_cleanup(&result);
    return TRUE;
}
