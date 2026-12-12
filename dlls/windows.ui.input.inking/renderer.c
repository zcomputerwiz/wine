/*
 * InkD2DRenderer: draws ink strokes into a Direct2D device context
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

#include "private.h"
#include "d2d1_1.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inking);

/* A stroke is drawn as its rendering segments: Bezier curves when it is fitted to a curve, lines otherwise, with a
 * pen of the stroke's width (the pen size's width) and colour, round for a circle tip and square for a rectangle
 * tip; a single point is a dot; a highlighter draws at half opacity. Pressure does not change the width. Strokes of
 * other implementations are not drawn. */

struct renderer
{
    IInkD2DRenderer IInkD2DRenderer_iface;
    IInkD2DRenderer2 IInkD2DRenderer2_iface;
    LONG ref;
};

static inline struct renderer *impl_from_IInkD2DRenderer( IInkD2DRenderer *iface )
{
    return CONTAINING_RECORD( iface, struct renderer, IInkD2DRenderer_iface );
}

static inline struct renderer *impl_from_IInkD2DRenderer2( IInkD2DRenderer2 *iface )
{
    return CONTAINING_RECORD( iface, struct renderer, IInkD2DRenderer2_iface );
}

static D2D1_POINT_2F d2d_point( Point p )
{
    D2D1_POINT_2F r = { p.X, p.Y };
    return r;
}

static HRESULT draw_stroke( ID2D1RenderTarget *target, ID2D1Factory *factory, IInkStroke *stroke )
{
    D2D1_STROKE_STYLE_PROPERTIES style_desc = { 0 };
    ID2D1StrokeStyle *style = NULL;
    ID2D1SolidColorBrush *brush = NULL;
    ID2D1PathGeometry *path = NULL;
    ID2D1GeometrySink *sink = NULL;
    struct ink_render_data data;
    D2D1_BRUSH_PROPERTIES brush_desc;
    D2D1_COLOR_F color;
    D2D1_ELLIPSE dot;
    FLOAT width;
    UINT32 i;
    HRESULT hr;

    if (hr = stroke_get_render_data( stroke, &data ), hr == E_INVALIDARG)
    {
        FIXME( "stroke %p is not one of Wine's; not drawn.\n", stroke );
        return S_OK;
    }
    if (FAILED(hr)) return hr;
    if (!data.count) goto done;

    width = data.size.Width > 0 ? data.size.Width : 1;
    color.r = data.color.R / 255.0f;
    color.g = data.color.G / 255.0f;
    color.b = data.color.B / 255.0f;
    color.a = data.color.A / 255.0f;
    brush_desc.opacity = data.highlighter ? 0.5f : 1.0f;
    brush_desc.transform._11 = brush_desc.transform._22 = 1;
    brush_desc.transform._12 = brush_desc.transform._21 = brush_desc.transform._31 = brush_desc.transform._32 = 0;
    if (FAILED(hr = ID2D1RenderTarget_CreateSolidColorBrush( target, &color, &brush_desc, &brush ))) goto done;

    for (i = 1; i < data.count; i++)
        if (data.segments[i].position.X != data.segments[0].position.X ||
            data.segments[i].position.Y != data.segments[0].position.Y) break;
    if (i == data.count)
    {
        dot.point = d2d_point( data.segments[0].position );
        dot.radiusX = dot.radiusY = width / 2;
        ID2D1RenderTarget_FillEllipse( target, &dot, (ID2D1Brush *)brush );
        goto done;
    }

    style_desc.startCap = style_desc.endCap = data.pen_tip == PenTipShape_Rectangle ? D2D1_CAP_STYLE_SQUARE : D2D1_CAP_STYLE_ROUND;
    style_desc.dashCap = style_desc.startCap;
    style_desc.lineJoin = data.pen_tip == PenTipShape_Rectangle ? D2D1_LINE_JOIN_MITER : D2D1_LINE_JOIN_ROUND;
    style_desc.miterLimit = 10;
    style_desc.dashStyle = D2D1_DASH_STYLE_SOLID;
    if (FAILED(hr = ID2D1Factory_CreateStrokeStyle( factory, &style_desc, NULL, 0, &style ))) goto done;
    if (FAILED(hr = ID2D1Factory_CreatePathGeometry( factory, &path ))) goto done;
    if (FAILED(hr = ID2D1PathGeometry_Open( path, &sink ))) goto done;
    ID2D1GeometrySink_BeginFigure( sink, d2d_point( data.segments[0].position ), D2D1_FIGURE_BEGIN_HOLLOW );
    for (i = 1; i < data.count; i++)
    {
        if (data.fit_to_curve)
        {
            D2D1_BEZIER_SEGMENT bezier;
            bezier.point1 = d2d_point( data.segments[i].control1 );
            bezier.point2 = d2d_point( data.segments[i].control2 );
            bezier.point3 = d2d_point( data.segments[i].position );
            ID2D1GeometrySink_AddBezier( sink, &bezier );
        }
        else ID2D1GeometrySink_AddLine( sink, d2d_point( data.segments[i].position ) );
    }
    ID2D1GeometrySink_EndFigure( sink, D2D1_FIGURE_END_OPEN );
    if (FAILED(hr = ID2D1GeometrySink_Close( sink ))) goto done;
    ID2D1RenderTarget_DrawGeometry( target, (ID2D1Geometry *)path, (ID2D1Brush *)brush, width, style );

done:
    if (sink) ID2D1GeometrySink_Release( sink );
    if (path) ID2D1PathGeometry_Release( path );
    if (style) ID2D1StrokeStyle_Release( style );
    if (brush) ID2D1SolidColorBrush_Release( brush );
    free( data.segments );
    return hr;
}

static HRESULT draw_strokes( IUnknown *context, IUnknown *strokes )
{
    IIterable_InkStroke *iterable;
    IIterator_InkStroke *iterator;
    ID2D1RenderTarget *target;
    ID2D1Factory *factory;
    boolean has_current = FALSE;
    IInkStroke *stroke;
    HRESULT hr;

    if (!context || !strokes) return E_POINTER;
    if (FAILED(hr = IUnknown_QueryInterface( strokes, &IID_IIterable_InkStroke, (void **)&iterable ))) return E_INVALIDARG;
    if (FAILED(hr = IUnknown_QueryInterface( context, &IID_ID2D1RenderTarget, (void **)&target )))
    {
        IIterable_InkStroke_Release( iterable );
        return E_INVALIDARG;
    }
    ID2D1RenderTarget_GetFactory( target, &factory );

    hr = IIterable_InkStroke_First( iterable, &iterator );
    IIterable_InkStroke_Release( iterable );
    if (SUCCEEDED(hr))
    {
        for (hr = IIterator_InkStroke_get_HasCurrent( iterator, &has_current ); SUCCEEDED(hr) && has_current;
             hr = IIterator_InkStroke_MoveNext( iterator, &has_current ))
        {
            if (FAILED(hr = IIterator_InkStroke_get_Current( iterator, &stroke ))) break;
            if (stroke)
            {
                hr = draw_stroke( target, factory, stroke );
                IInkStroke_Release( stroke );
            }
            if (FAILED(hr)) break;
        }
        IIterator_InkStroke_Release( iterator );
    }

    ID2D1Factory_Release( factory );
    ID2D1RenderTarget_Release( target );
    return hr;
}

static HRESULT WINAPI renderer_QueryInterface( IInkD2DRenderer *iface, REFIID iid, void **out )
{
    struct renderer *impl = impl_from_IInkD2DRenderer( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInkD2DRenderer ))
        *out = &impl->IInkD2DRenderer_iface;
    else if (IsEqualGUID( iid, &IID_IInkD2DRenderer2 ))
        *out = &impl->IInkD2DRenderer2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI renderer_AddRef( IInkD2DRenderer *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI renderer_Release( IInkD2DRenderer *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI renderer_Draw( IInkD2DRenderer *iface, IUnknown *context, IUnknown *strokes, BOOL high_contrast )
{
    TRACE( "iface %p, context %p, strokes %p, high_contrast %d.\n", iface, context, strokes, high_contrast );
    return draw_strokes( context, strokes );
}

static const struct IInkD2DRendererVtbl renderer_vtbl =
{
    renderer_QueryInterface,
    renderer_AddRef,
    renderer_Release,
    renderer_Draw,
};

static HRESULT WINAPI renderer2_QueryInterface( IInkD2DRenderer2 *iface, REFIID iid, void **out )
{
    struct renderer *impl = impl_from_IInkD2DRenderer2( iface );
    return IInkD2DRenderer_QueryInterface( &impl->IInkD2DRenderer_iface, iid, out );
}

static ULONG WINAPI renderer2_AddRef( IInkD2DRenderer2 *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer2( iface );
    return IInkD2DRenderer_AddRef( &impl->IInkD2DRenderer_iface );
}

static ULONG WINAPI renderer2_Release( IInkD2DRenderer2 *iface )
{
    struct renderer *impl = impl_from_IInkD2DRenderer2( iface );
    return IInkD2DRenderer_Release( &impl->IInkD2DRenderer_iface );
}

static HRESULT WINAPI renderer2_Draw( IInkD2DRenderer2 *iface, IUnknown *context, IUnknown *strokes,
                                      INK_HIGH_CONTRAST_ADJUSTMENT adjustment )
{
    TRACE( "iface %p, context %p, strokes %p, adjustment %d.\n", iface, context, strokes, adjustment );
    return draw_strokes( context, strokes );
}

static const struct IInkD2DRenderer2Vtbl renderer2_vtbl =
{
    renderer2_QueryInterface,
    renderer2_AddRef,
    renderer2_Release,
    renderer2_Draw,
};

static HRESULT WINAPI factory_QueryInterface( IClassFactory *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IClassFactory ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

/* a static object */
static ULONG WINAPI factory_AddRef( IClassFactory *iface ) { return 2; }
static ULONG WINAPI factory_Release( IClassFactory *iface ) { return 1; }

static HRESULT WINAPI factory_CreateInstance( IClassFactory *iface, IUnknown *outer, REFIID iid, void **out )
{
    struct renderer *impl;
    HRESULT hr;

    TRACE( "iface %p, outer %p, iid %s, out %p.\n", iface, outer, debugstr_guid( iid ), out );

    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkD2DRenderer_iface.lpVtbl = &renderer_vtbl;
    impl->IInkD2DRenderer2_iface.lpVtbl = &renderer2_vtbl;
    impl->ref = 1;
    hr = IInkD2DRenderer_QueryInterface( &impl->IInkD2DRenderer_iface, iid, out );
    IInkD2DRenderer_Release( &impl->IInkD2DRenderer_iface );
    return hr;
}

static HRESULT WINAPI factory_LockServer( IClassFactory *iface, BOOL lock )
{
    TRACE( "iface %p, lock %d.\n", iface, lock );
    return S_OK;
}

static const struct IClassFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_CreateInstance,
    factory_LockServer,
};

static IClassFactory renderer_factory = { &factory_vtbl };

HRESULT renderer_get_class_object( REFIID iid, void **out )
{
    return IClassFactory_QueryInterface( &renderer_factory, iid, out );
}
