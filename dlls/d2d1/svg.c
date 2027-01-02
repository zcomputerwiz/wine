/*
 * SVG documents: parsed by NanoSVG (nanosvg.h, zlib licence), drawn with geometries and brushes of Direct2D
 *
 * Copyright 2027 WineExplorer contributors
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

#include <stdio.h>
#include <string.h>

#include "d2d1_private.h"

/* NanoSVG is not changed: it ends its strings after strncpy, which Wine's headers forbid */
#undef strncpy
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#define NANOSVG_IMPLEMENTATION
#include "nanosvg.h"
#pragma GCC diagnostic pop

WINE_DEFAULT_DEBUG_CHANNEL(d2d);

/* The tree of elements (ID2D1SvgElement) is not kept: a program can show a document, not look at it or change it. */
struct d2d_svg_document
{
    ID2D1SvgDocument ID2D1SvgDocument_iface;
    LONG refcount;

    ID2D1Factory *factory;
    D2D1_SIZE_F viewport_size;
    NSVGimage *image;                       /* NULL for an empty document */
    BOOL relative_width, relative_height;   /* the root has no size of its own in that direction: it is the viewport's */
};

static inline struct d2d_svg_document *impl_from_ID2D1SvgDocument(ID2D1SvgDocument *iface)
{
    return CONTAINING_RECORD(iface, struct d2d_svg_document, ID2D1SvgDocument_iface);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_QueryInterface(ID2D1SvgDocument *iface, REFIID iid, void **out)
{
    TRACE("iface %p, iid %s, out %p.\n", iface, debugstr_guid(iid), out);

    if (IsEqualGUID(iid, &IID_ID2D1SvgDocument)
            || IsEqualGUID(iid, &IID_ID2D1Resource)
            || IsEqualGUID(iid, &IID_IUnknown))
    {
        ID2D1SvgDocument_AddRef(iface);
        *out = iface;
        return S_OK;
    }

    WARN("%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE d2d_svg_document_AddRef(ID2D1SvgDocument *iface)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);
    ULONG refcount = InterlockedIncrement(&document->refcount);

    TRACE("%p increasing refcount to %lu.\n", iface, refcount);
    return refcount;
}

static ULONG STDMETHODCALLTYPE d2d_svg_document_Release(ID2D1SvgDocument *iface)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);
    ULONG refcount = InterlockedDecrement(&document->refcount);

    TRACE("%p decreasing refcount to %lu.\n", iface, refcount);
    if (!refcount)
    {
        nsvgDelete(document->image);
        ID2D1Factory_Release(document->factory);
        free(document);
    }
    return refcount;
}

static void STDMETHODCALLTYPE d2d_svg_document_GetFactory(ID2D1SvgDocument *iface, ID2D1Factory **factory)
{
    TRACE("iface %p, factory %p.\n", iface, factory);

    ID2D1Factory_AddRef(*factory = impl_from_ID2D1SvgDocument(iface)->factory);
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_SetViewportSize(ID2D1SvgDocument *iface, D2D1_SIZE_F size)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);

    TRACE("iface %p, size %.8ex%.8e.\n", iface, size.width, size.height);

    if (size.width < 0.0f || size.height < 0.0f) return E_INVALIDARG;
    document->viewport_size = size;
    return S_OK;
}

static D2D1_SIZE_F * STDMETHODCALLTYPE d2d_svg_document_GetViewportSize(ID2D1SvgDocument *iface, D2D1_SIZE_F *size)
{
    TRACE("iface %p, size %p.\n", iface, size);

    *size = impl_from_ID2D1SvgDocument(iface)->viewport_size;
    return size;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_SetRoot(ID2D1SvgDocument *iface, ID2D1SvgElement *root)
{
    FIXME("iface %p, root %p stub!\n", iface, root);
    return E_NOTIMPL;
}

static void STDMETHODCALLTYPE d2d_svg_document_GetRoot(ID2D1SvgDocument *iface, ID2D1SvgElement **root)
{
    FIXME("iface %p, root %p stub!\n", iface, root);
    *root = NULL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_FindElementById(ID2D1SvgDocument *iface, const WCHAR *id,
        ID2D1SvgElement **element)
{
    FIXME("iface %p, id %s, element %p stub!\n", iface, debugstr_w(id), element);
    *element = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_Serialize(ID2D1SvgDocument *iface, IStream *stream, ID2D1SvgElement *subtree)
{
    FIXME("iface %p, stream %p, subtree %p stub!\n", iface, stream, subtree);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_Deserialize(ID2D1SvgDocument *iface, IStream *stream, ID2D1SvgElement **subtree)
{
    FIXME("iface %p, stream %p, subtree %p stub!\n", iface, stream, subtree);
    *subtree = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreatePaint(ID2D1SvgDocument *iface, D2D1_SVG_PAINT_TYPE type,
        const D2D1_COLOR_F *color, const WCHAR *id, ID2D1SvgPaint **paint)
{
    FIXME("iface %p, type %#x, color %p, id %s, paint %p stub!\n", iface, type, color, debugstr_w(id), paint);
    *paint = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreateStrokeDashArray(ID2D1SvgDocument *iface, const D2D1_SVG_LENGTH *dashes,
        UINT32 count, ID2D1SvgStrokeDashArray **array)
{
    FIXME("iface %p, dashes %p, count %u, array %p stub!\n", iface, dashes, count, array);
    *array = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreatePointCollection(ID2D1SvgDocument *iface, const D2D1_POINT_2F *points,
        UINT32 count, ID2D1SvgPointCollection **collection)
{
    FIXME("iface %p, points %p, count %u, collection %p stub!\n", iface, points, count, collection);
    *collection = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE d2d_svg_document_CreatePathData(ID2D1SvgDocument *iface, const float *segments,
        UINT32 segment_count, const D2D1_SVG_PATH_COMMAND *commands, UINT32 command_count, ID2D1SvgPathData **path)
{
    FIXME("iface %p, segments %p, segment_count %u, commands %p, command_count %u, path %p stub!\n",
            iface, segments, segment_count, commands, command_count, path);
    *path = NULL;
    return E_NOTIMPL;
}

static const struct ID2D1SvgDocumentVtbl d2d_svg_document_vtbl =
{
    d2d_svg_document_QueryInterface,
    d2d_svg_document_AddRef,
    d2d_svg_document_Release,
    d2d_svg_document_GetFactory,
    d2d_svg_document_SetViewportSize,
    d2d_svg_document_GetViewportSize,
    d2d_svg_document_SetRoot,
    d2d_svg_document_GetRoot,
    d2d_svg_document_FindElementById,
    d2d_svg_document_Serialize,
    d2d_svg_document_Deserialize,
    d2d_svg_document_CreatePaint,
    d2d_svg_document_CreateStrokeDashArray,
    d2d_svg_document_CreatePointCollection,
    d2d_svg_document_CreatePathData,
};

static HRESULT read_stream(IStream *stream, char **text)
{
    size_t size = 0, capacity = 4096;
    char *buffer, *tmp;
    ULONG count;
    HRESULT hr;

    if (!(buffer = malloc(capacity))) return E_OUTOFMEMORY;
    for (;;)
    {
        count = 0;
        hr = IStream_Read(stream, buffer + size, capacity - size - 1, &count);
        size += count;
        if (FAILED(hr) || !count) break;
        if (capacity - size > 1) continue;
        if (!(tmp = realloc(buffer, capacity *= 2)))
        {
            hr = E_OUTOFMEMORY;
            break;
        }
        buffer = tmp;
    }
    if (FAILED(hr))
    {
        free(buffer);
        return hr;
    }
    buffer[size] = 0;

    /* the XML is UTF-8, or UTF-16 with a byte order mark or without one; NanoSVG takes the first */
    if (size >= 2 && (!memcmp(buffer, "\xff\xfe", 2) || (buffer[0] == '<' && !buffer[1])))
    {
        const WCHAR *wide = (const WCHAR *)buffer + (buffer[0] != '<');
        int wide_count = size / sizeof(WCHAR) - (buffer[0] != '<'), length;

        length = WideCharToMultiByte(CP_UTF8, 0, wide, wide_count, NULL, 0, NULL, NULL);
        if (!(tmp = malloc(length + 1)))
        {
            free(buffer);
            return E_OUTOFMEMORY;
        }
        WideCharToMultiByte(CP_UTF8, 0, wide, wide_count, tmp, length, NULL, NULL);
        tmp[length] = 0;
        free(buffer);
        buffer = tmp;
    }
    *text = buffer;
    return S_OK;
}

/* Is the root as large as the viewport in this direction: no attribute, or one in percent? */
static BOOL root_size_is_relative(const char *text, const char *name)
{
    const char *p = strstr(text, "<svg"), *end = p ? strchr(p, '>') : NULL;
    size_t len = strlen(name);
    char quote;

    for (; p && p < end; ++p)
    {
        if (!isspace((unsigned char)*p) || strncmp(p + 1, name, len)) continue;
        for (p += 1 + len; isspace((unsigned char)*p); ++p) ;
        if (*p++ != '=') continue;
        while (isspace((unsigned char)*p)) ++p;
        if ((quote = *p) != '"' && quote != '\'') return TRUE;
        for (++p; p < end && *p != quote; ++p) if (*p == '%') return TRUE;
        return FALSE;
    }
    return TRUE;
}

HRESULT d2d_svg_document_create(ID2D1Factory *factory, IStream *stream, D2D1_SIZE_F viewport_size, ID2D1SvgDocument **out)
{
    struct d2d_svg_document *document;
    char *text;
    HRESULT hr;

    *out = NULL;
    if (viewport_size.width < 0.0f || viewport_size.height < 0.0f) return E_INVALIDARG;
    if (!(document = calloc(1, sizeof(*document)))) return E_OUTOFMEMORY;
    document->ID2D1SvgDocument_iface.lpVtbl = &d2d_svg_document_vtbl;
    document->refcount = 1;
    document->viewport_size = viewport_size;
    ID2D1Factory_AddRef(document->factory = factory);

    if (stream)
    {
        if (FAILED(hr = read_stream(stream, &text)))
        {
            ID2D1SvgDocument_Release(&document->ID2D1SvgDocument_iface);
            return hr;
        }
        TRACE("%s.\n", debugstr_a(text));
        document->relative_width = root_size_is_relative(text, "width");
        document->relative_height = root_size_is_relative(text, "height");
        document->image = nsvgParse(text, "px", 96.0f);   /* changes the text */
        free(text);
        if (!document->image)
        {
            ID2D1SvgDocument_Release(&document->ID2D1SvgDocument_iface);
            return E_OUTOFMEMORY;
        }
    }

    TRACE("Created document %p.\n", document);
    *out = &document->ID2D1SvgDocument_iface;
    return S_OK;
}

static D2D1_COLOR_F get_color(unsigned int color, float opacity)
{
    D2D1_COLOR_F c = {(color & 0xff) / 255.0f, ((color >> 8) & 0xff) / 255.0f, ((color >> 16) & 0xff) / 255.0f,
            (color >> 24) / 255.0f * opacity};
    return c;
}

static HRESULT create_gradient_brush(ID2D1DeviceContext *context, const NSVGpaint *paint, float opacity, ID2D1Brush **brush)
{
    static const D2D1_EXTEND_MODE modes[] = {D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_MIRROR, D2D1_EXTEND_MODE_WRAP};
    const NSVGgradient *gradient = paint->gradient;
    ID2D1GradientStopCollection *collection;
    D2D1_BRUSH_PROPERTIES properties;
    D2D1_GRADIENT_STOP *stops;
    float inverse[6];
    HRESULT hr;
    int i;

    if (!(stops = calloc(max(gradient->nstops, 1), sizeof(*stops)))) return E_OUTOFMEMORY;
    for (i = 0; i < gradient->nstops; ++i)
    {
        stops[i].position = gradient->stops[i].offset;
        stops[i].color = get_color(gradient->stops[i].color, 1.0f);
    }
    hr = ID2D1DeviceContext_ID2D1RenderTarget_CreateGradientStopCollection(context, stops, max(gradient->nstops, 1), D2D1_GAMMA_2_2,
            modes[min((unsigned char)gradient->spread, 2)], &collection);
    free(stops);
    if (FAILED(hr)) return hr;

    /* NanoSVG's matrix goes from the picture to the gradient: from (0,0) to (0,1), or a circle around (0,0) with the radius 1 */
    nsvg__xformInverse(inverse, (float *)gradient->xform);
    properties.opacity = opacity;
    memcpy(&properties.transform, inverse, sizeof(inverse));
    if (paint->type == NSVG_PAINT_LINEAR_GRADIENT)
    {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES linear = {{0.0f, 0.0f}, {0.0f, 1.0f}};
        hr = ID2D1DeviceContext_CreateLinearGradientBrush(context, &linear, &properties, collection, (ID2D1LinearGradientBrush **)brush);
    }
    else
    {
        D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES radial = {{0.0f, 0.0f}, {gradient->fx, gradient->fy}, 1.0f, 1.0f};
        hr = ID2D1DeviceContext_CreateRadialGradientBrush(context, &radial, &properties, collection, (ID2D1RadialGradientBrush **)brush);
    }
    ID2D1GradientStopCollection_Release(collection);
    return hr;
}

/* S_FALSE: nothing to draw */
static HRESULT create_brush(ID2D1DeviceContext *context, const NSVGpaint *paint, float opacity, ID2D1Brush **brush)
{
    D2D1_COLOR_F color;

    switch (paint->type)
    {
    case NSVG_PAINT_COLOR:
        color = get_color(paint->color, opacity);
        return ID2D1DeviceContext_CreateSolidColorBrush(context, &color, NULL, (ID2D1SolidColorBrush **)brush);
    case NSVG_PAINT_LINEAR_GRADIENT:
    case NSVG_PAINT_RADIAL_GRADIENT:
        return create_gradient_brush(context, paint, opacity, brush);
    }
    return S_FALSE;
}

static HRESULT create_geometry(ID2D1Factory *factory, const NSVGshape *shape, ID2D1PathGeometry **geometry)
{
    const NSVGpath *path;
    ID2D1GeometrySink *sink;
    HRESULT hr;

    if (FAILED(hr = ID2D1Factory_CreatePathGeometry(factory, geometry))) return hr;
    if (SUCCEEDED(hr = ID2D1PathGeometry_Open(*geometry, &sink)))
    {
        ID2D1GeometrySink_SetFillMode(sink, shape->fillRule == NSVG_FILLRULE_EVENODD ? D2D1_FILL_MODE_ALTERNATE : D2D1_FILL_MODE_WINDING);
        for (path = shape->paths; path; path = path->next)
        {
            const D2D1_POINT_2F *points = (const D2D1_POINT_2F *)path->pts;

            if (path->npts < 1) continue;
            ID2D1GeometrySink_BeginFigure(sink, points[0], D2D1_FIGURE_BEGIN_FILLED);
            ID2D1GeometrySink_AddBeziers(sink, (const D2D1_BEZIER_SEGMENT *)(points + 1), (path->npts - 1) / 3);
            ID2D1GeometrySink_EndFigure(sink, path->closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        }
        hr = ID2D1GeometrySink_Close(sink);
        ID2D1GeometrySink_Release(sink);
    }
    if (FAILED(hr)) ID2D1PathGeometry_Release(*geometry);
    return hr;
}

static HRESULT create_stroke_style(ID2D1Factory *factory, const NSVGshape *shape, ID2D1StrokeStyle **style)
{
    static const D2D1_CAP_STYLE caps[] = {D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_SQUARE};
    static const D2D1_LINE_JOIN joins[] = {D2D1_LINE_JOIN_MITER_OR_BEVEL, D2D1_LINE_JOIN_ROUND, D2D1_LINE_JOIN_BEVEL};
    D2D1_STROKE_STYLE_PROPERTIES properties;
    unsigned int i, count = min((unsigned char)shape->strokeDashCount, ARRAY_SIZE(shape->strokeDashArray));
    float dashes[ARRAY_SIZE(shape->strokeDashArray)];

    /* Direct2D counts dashes in widths of the line */
    for (i = 0; i < count; ++i) dashes[i] = shape->strokeDashArray[i] / shape->strokeWidth;
    properties.startCap = properties.endCap = properties.dashCap = caps[min((unsigned char)shape->strokeLineCap, 2)];
    properties.lineJoin = joins[min((unsigned char)shape->strokeLineJoin, 2)];
    properties.miterLimit = max(shape->miterLimit, 1.0f);
    properties.dashStyle = count ? D2D1_DASH_STYLE_CUSTOM : D2D1_DASH_STYLE_SOLID;
    properties.dashOffset = count ? shape->strokeDashOffset / shape->strokeWidth : 0.0f;
    return ID2D1Factory_CreateStrokeStyle(factory, &properties, count ? dashes : NULL, count, style);
}

static HRESULT draw_shape(ID2D1DeviceContext *context, ID2D1Factory *factory, const NSVGshape *shape)
{
    ID2D1PathGeometry *geometry;
    ID2D1StrokeStyle *style;
    ID2D1Brush *brush;
    HRESULT hr;

    if (FAILED(hr = create_geometry(factory, shape, &geometry))) return hr;
    if (FAILED(hr = create_brush(context, &shape->fill, shape->opacity, &brush))) goto done;
    if (hr == S_OK)
    {
        ID2D1DeviceContext_FillGeometry(context, (ID2D1Geometry *)geometry, brush, NULL);
        ID2D1Brush_Release(brush);
    }
    if (shape->strokeWidth <= 0.0f || FAILED(hr = create_brush(context, &shape->stroke, shape->opacity, &brush))) goto done;
    if (hr == S_OK)
    {
        if (SUCCEEDED(hr = create_stroke_style(factory, shape, &style)))
        {
            ID2D1DeviceContext_DrawGeometry(context, (ID2D1Geometry *)geometry, brush, shape->strokeWidth, style);
            ID2D1StrokeStyle_Release(style);
        }
        ID2D1Brush_Release(brush);
    }

done:
    ID2D1PathGeometry_Release(geometry);
    return hr;
}

/* ponytail: geometries and brushes are made for each drawing; keep them with the document when large pictures are drawn often */
void d2d_svg_document_draw(ID2D1SvgDocument *iface, ID2D1DeviceContext *context)
{
    struct d2d_svg_document *document = impl_from_ID2D1SvgDocument(iface);
    D2D1_MATRIX_3X2_F transform, place;
    const NSVGshape *shape;
    float width, height, scale;
    HRESULT hr;

    if (!iface || iface->lpVtbl != &d2d_svg_document_vtbl) return;
    if (!document->image || document->image->width <= 0.0f || document->image->height <= 0.0f) return;

    /* NanoSVG has fitted the picture into the size that the root says, or that of its viewBox */
    width = document->relative_width ? document->viewport_size.width : document->image->width;
    height = document->relative_height ? document->viewport_size.height : document->image->height;
    scale = min(width / document->image->width, height / document->image->height);

    ID2D1DeviceContext_GetTransform(context, &transform);
    place = transform;
    place.dx += (width - document->image->width * scale) / 2.0f * transform.m11 + (height - document->image->height * scale) / 2.0f * transform.m21;
    place.dy += (width - document->image->width * scale) / 2.0f * transform.m12 + (height - document->image->height * scale) / 2.0f * transform.m22;
    place.m11 *= scale;
    place.m12 *= scale;
    place.m21 *= scale;
    place.m22 *= scale;
    ID2D1DeviceContext_SetTransform(context, &place);
    for (shape = document->image->shapes; shape; shape = shape->next)
    {
        if (!(shape->flags & NSVG_FLAGS_VISIBLE)) continue;
        if (FAILED(hr = draw_shape(context, document->factory, shape))) WARN("Failed to draw a shape, hr %#lx.\n", hr);
    }
    ID2D1DeviceContext_SetTransform(context, &transform);
}
