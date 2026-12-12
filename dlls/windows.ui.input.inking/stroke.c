/* WinRT Windows.UI.Input.Inking strokes: InkPoint, InkStroke, InkStrokeRenderingSegment and InkStrokeBuilder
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inking);

/* What a stroke reports follows a Windows 11 host probe:
 * - a stroke keeps its points as given and its PointTransform; segments and bounds use the transformed points;
 * - with FitToCurve, the segments are the points as a clamped uniform cubic B-spline: the first segment is the first
 *   point, segment i has the control points (2 p[i-1] + p[i]) / 3 and (p[i-1] + 2 p[i]) / 3 and ends at
 *   (p[i-1] + 4 p[i] + p[i+1]) / 6, the last one at the last point; a single point gives two segments at the point;
 * - without it, the segments end at the points and their control points are as Windows reports them: two thirds and
 *   one third of the first point for the second segment, the origin for the others;
 * - the bounds are each pair of neighbouring points, widened by half the pen size scaled by 0.25 + 1.5 pressure (the
 *   higher of the two; 1 when pressure is ignored); a single point is widened by half as much;
 * - every stroke, a clone too, gets the next id of the process, starting at 1. */

static LONG last_stroke_id;

const struct vector_iids point_vector_iids =
{
    .view = &IID_IVectorView_InkPoint,
    .iterable = &IID_IIterable_InkPoint,
    .iterator = &IID_IIterator_InkPoint,
};

const struct vector_iids segment_vector_iids =
{
    .view = &IID_IVectorView_InkStrokeRenderingSegment,
    .iterable = &IID_IIterable_InkStrokeRenderingSegment,
    .iterator = &IID_IIterator_InkStrokeRenderingSegment,
};

static const Matrix3x2 identity = { 1, 0, 0, 1, 0, 0 };

static Point transform_point( const Matrix3x2 *m, Point p )
{
    Point r;
    r.X = p.X * m->M11 + p.Y * m->M21 + m->M31;
    r.Y = p.X * m->M12 + p.Y * m->M22 + m->M32;
    return r;
}

/* InkPoint */

struct point
{
    IInkPoint IInkPoint_iface;
    IInkPoint2 IInkPoint2_iface;
    LONG ref;
    struct ink_point_data data;
};

static inline struct point *impl_from_IInkPoint( IInkPoint *iface )
{
    return CONTAINING_RECORD( iface, struct point, IInkPoint_iface );
}

static HRESULT WINAPI point_QueryInterface( IInkPoint *iface, REFIID iid, void **out )
{
    struct point *impl = impl_from_IInkPoint( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkPoint ))
    {
        IInspectable_AddRef( (*out = &impl->IInkPoint_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkPoint2 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkPoint2_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI point_AddRef( IInkPoint *iface )
{
    struct point *impl = impl_from_IInkPoint( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI point_Release( IInkPoint *iface )
{
    struct point *impl = impl_from_IInkPoint( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI point_GetIids( IInkPoint *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI point_GetRuntimeClassName( IInkPoint *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.Inking.InkPoint";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI point_GetTrustLevel( IInkPoint *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI point_get_Position( IInkPoint *iface, Point *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IInkPoint( iface )->data.position;
    return S_OK;
}

static HRESULT WINAPI point_get_Pressure( IInkPoint *iface, FLOAT *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IInkPoint( iface )->data.pressure;
    return S_OK;
}

static const struct IInkPointVtbl point_vtbl =
{
    point_QueryInterface,
    point_AddRef,
    point_Release,
    /* IInspectable methods */
    point_GetIids,
    point_GetRuntimeClassName,
    point_GetTrustLevel,
    /* IInkPoint methods */
    point_get_Position,
    point_get_Pressure,
};

DEFINE_IINSPECTABLE( point2, IInkPoint2, struct point, IInkPoint_iface )

static HRESULT WINAPI point2_get_TiltX( IInkPoint2 *iface, FLOAT *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IInkPoint2( iface )->data.tilt_x;
    return S_OK;
}

static HRESULT WINAPI point2_get_TiltY( IInkPoint2 *iface, FLOAT *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IInkPoint2( iface )->data.tilt_y;
    return S_OK;
}

static HRESULT WINAPI point2_get_Timestamp( IInkPoint2 *iface, UINT64 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IInkPoint2( iface )->data.timestamp;
    return S_OK;
}

static const struct IInkPoint2Vtbl point2_vtbl =
{
    point2_QueryInterface,
    point2_AddRef,
    point2_Release,
    /* IInspectable methods */
    point2_GetIids,
    point2_GetRuntimeClassName,
    point2_GetTrustLevel,
    /* IInkPoint2 methods */
    point2_get_TiltX,
    point2_get_TiltY,
    point2_get_Timestamp,
};

static HRESULT point_create( const struct ink_point_data *data, IInkPoint **out )
{
    struct point *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkPoint_iface.lpVtbl = &point_vtbl;
    impl->IInkPoint2_iface.lpVtbl = &point2_vtbl;
    impl->ref = 1;
    impl->data = *data;
    *out = &impl->IInkPoint_iface;
    return S_OK;
}

/* reads a point of any implementation */
static HRESULT point_get_data( IInkPoint *point, struct ink_point_data *data )
{
    IInkPoint2 *point2;
    HRESULT hr;

    memset( data, 0, sizeof(*data) );
    if (!point) return E_POINTER;
    if (FAILED(hr = IInkPoint_get_Position( point, &data->position ))) return hr;
    if (FAILED(hr = IInkPoint_get_Pressure( point, &data->pressure ))) return hr;
    if (SUCCEEDED(IInkPoint_QueryInterface( point, &IID_IInkPoint2, (void **)&point2 )))
    {
        IInkPoint2_get_TiltX( point2, &data->tilt_x );
        IInkPoint2_get_TiltY( point2, &data->tilt_y );
        IInkPoint2_get_Timestamp( point2, &data->timestamp );
        IInkPoint2_Release( point2 );
    }
    return S_OK;
}

/* InkStrokeRenderingSegment */

struct segment
{
    IInkStrokeRenderingSegment IInkStrokeRenderingSegment_iface;
    LONG ref;
    struct ink_segment_data data;
};

static inline struct segment *impl_from_IInkStrokeRenderingSegment( IInkStrokeRenderingSegment *iface )
{
    return CONTAINING_RECORD( iface, struct segment, IInkStrokeRenderingSegment_iface );
}

static HRESULT WINAPI segment_QueryInterface( IInkStrokeRenderingSegment *iface, REFIID iid, void **out )
{
    struct segment *impl = impl_from_IInkStrokeRenderingSegment( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkStrokeRenderingSegment ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStrokeRenderingSegment_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI segment_AddRef( IInkStrokeRenderingSegment *iface )
{
    struct segment *impl = impl_from_IInkStrokeRenderingSegment( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI segment_Release( IInkStrokeRenderingSegment *iface )
{
    struct segment *impl = impl_from_IInkStrokeRenderingSegment( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI segment_GetIids( IInkStrokeRenderingSegment *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI segment_GetRuntimeClassName( IInkStrokeRenderingSegment *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.Inking.InkStrokeRenderingSegment";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI segment_GetTrustLevel( IInkStrokeRenderingSegment *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

#define DEFINE_SEGMENT_GETTER( name, type, field )                                           \
    static HRESULT WINAPI segment_get_##name( IInkStrokeRenderingSegment *iface, type *value ) \
    {                                                                                       \
        TRACE( "iface %p, value %p.\n", iface, value );                                     \
        if (!value) return E_POINTER;                                                       \
        *value = impl_from_IInkStrokeRenderingSegment( iface )->data.field;                 \
        return S_OK;                                                                        \
    }

DEFINE_SEGMENT_GETTER( Position, Point, position )
DEFINE_SEGMENT_GETTER( BezierControlPoint1, Point, control1 )
DEFINE_SEGMENT_GETTER( BezierControlPoint2, Point, control2 )
DEFINE_SEGMENT_GETTER( Pressure, FLOAT, pressure )
DEFINE_SEGMENT_GETTER( TiltX, FLOAT, tilt_x )
DEFINE_SEGMENT_GETTER( TiltY, FLOAT, tilt_y )
DEFINE_SEGMENT_GETTER( Twist, FLOAT, twist )

static const struct IInkStrokeRenderingSegmentVtbl segment_vtbl =
{
    segment_QueryInterface,
    segment_AddRef,
    segment_Release,
    /* IInspectable methods */
    segment_GetIids,
    segment_GetRuntimeClassName,
    segment_GetTrustLevel,
    /* IInkStrokeRenderingSegment methods */
    segment_get_Position,
    segment_get_BezierControlPoint1,
    segment_get_BezierControlPoint2,
    segment_get_Pressure,
    segment_get_TiltX,
    segment_get_TiltY,
    segment_get_Twist,
};

static HRESULT segment_create( const struct ink_segment_data *data, IInkStrokeRenderingSegment **out )
{
    struct segment *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkStrokeRenderingSegment_iface.lpVtbl = &segment_vtbl;
    impl->ref = 1;
    impl->data = *data;
    *out = &impl->IInkStrokeRenderingSegment_iface;
    return S_OK;
}

/* InkStroke */

struct stroke
{
    IInkStroke IInkStroke_iface;
    IInkStroke2 IInkStroke2_iface;
    IInkStroke3 IInkStroke3_iface;
    IInkStroke4 IInkStroke4_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    IInkDrawingAttributes *attributes;
    struct ink_point_data *points;
    UINT32 count;
    Matrix3x2 transform;
    boolean selected;
    UINT32 id;
    UINT32 pointer_id;
    IReference_DateTime *started_time;
    IReference_TimeSpan *duration;
};

static const struct IInkStrokeVtbl stroke_vtbl;

static inline struct stroke *impl_from_IInkStroke( IInkStroke *iface )
{
    return CONTAINING_RECORD( iface, struct stroke, IInkStroke_iface );
}

/* a stroke of this module, or NULL */
static struct stroke *unsafe_impl_from_IInkStroke( IInkStroke *iface )
{
    if (!iface || iface->lpVtbl != &stroke_vtbl) return NULL;
    return impl_from_IInkStroke( iface );
}

static HRESULT WINAPI stroke_QueryInterface( IInkStroke *iface, REFIID iid, void **out )
{
    struct stroke *impl = impl_from_IInkStroke( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkStroke ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStroke_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkStroke2 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStroke2_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkStroke3 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStroke3_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkStroke4 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStroke4_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI stroke_AddRef( IInkStroke *iface )
{
    struct stroke *impl = impl_from_IInkStroke( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI stroke_Release( IInkStroke *iface )
{
    struct stroke *impl = impl_from_IInkStroke( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->attributes) IInkDrawingAttributes_Release( impl->attributes );
        if (impl->started_time) IReference_DateTime_Release( impl->started_time );
        if (impl->duration) IReference_TimeSpan_Release( impl->duration );
        free( impl->points );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI stroke_GetIids( IInkStroke *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI stroke_GetRuntimeClassName( IInkStroke *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.Inking.InkStroke";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI stroke_GetTrustLevel( IInkStroke *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI stroke_get_DrawingAttributes( IInkStroke *iface, IInkDrawingAttributes **value )
{
    struct stroke *impl = impl_from_IInkStroke( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    /* a copy each time, as on Windows */
    EnterCriticalSection( &impl->cs );
    hr = drawing_attributes_copy( impl->attributes, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI stroke_put_DrawingAttributes( IInkStroke *iface, IInkDrawingAttributes *value )
{
    struct stroke *impl = impl_from_IInkStroke( iface );
    IInkDrawingAttributes *copy;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (FAILED(hr = drawing_attributes_copy( value, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    IInkDrawingAttributes_Release( impl->attributes );
    impl->attributes = copy;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

struct stroke_style
{
    Size size;
    BOOL fit_to_curve;
    BOOL ignore_pressure;
};

static void get_style( IInkDrawingAttributes *attributes, struct stroke_style *style )
{
    boolean flag;

    style->size.Width = style->size.Height = 2;
    style->fit_to_curve = TRUE;
    style->ignore_pressure = FALSE;
    IInkDrawingAttributes_get_Size( attributes, &style->size );
    if (SUCCEEDED(IInkDrawingAttributes_get_FitToCurve( attributes, &flag ))) style->fit_to_curve = flag;
    if (SUCCEEDED(IInkDrawingAttributes_get_IgnorePressure( attributes, &flag ))) style->ignore_pressure = flag;
}

static FLOAT pressure_scale( const struct stroke_style *style, FLOAT pressure )
{
    return style->ignore_pressure ? 1.0f : 0.25f + 1.5f * pressure;
}

static void union_box( Rect *out, BOOL *empty, FLOAT left, FLOAT top, FLOAT right, FLOAT bottom )
{
    if (!*empty)
    {
        right = max( right, out->X + out->Width );
        bottom = max( bottom, out->Y + out->Height );
        left = min( left, out->X );
        top = min( top, out->Y );
    }
    out->X = left;
    out->Y = top;
    out->Width = right - left;
    out->Height = bottom - top;
    *empty = FALSE;
}

static void stroke_bounds( struct stroke *impl, Rect *rect )
{
    struct stroke_style style;
    BOOL empty = TRUE;
    FLOAT scale, dx, dy;
    Point a, b;
    UINT32 i;

    memset( rect, 0, sizeof(*rect) );
    if (!impl->count) return;
    get_style( impl->attributes, &style );

    if (impl->count == 1)
    {
        a = transform_point( &impl->transform, impl->points[0].position );
        scale = pressure_scale( &style, impl->points[0].pressure );
        dx = style.size.Width * scale / 4;
        dy = style.size.Height * scale / 4;
        union_box( rect, &empty, a.X - dx, a.Y - dy, a.X + dx, a.Y + dy );
        return;
    }

    for (i = 1; i < impl->count; i++)
    {
        a = transform_point( &impl->transform, impl->points[i - 1].position );
        b = transform_point( &impl->transform, impl->points[i].position );
        scale = max( pressure_scale( &style, impl->points[i - 1].pressure ), pressure_scale( &style, impl->points[i].pressure ) );
        dx = style.size.Width * scale / 2;
        dy = style.size.Height * scale / 2;
        union_box( rect, &empty, min( a.X, b.X ) - dx, min( a.Y, b.Y ) - dy, max( a.X, b.X ) + dx, max( a.Y, b.Y ) + dy );
    }
}

static HRESULT WINAPI stroke_get_BoundingRect( IInkStroke *iface, Rect *value )
{
    struct stroke *impl = impl_from_IInkStroke( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    stroke_bounds( impl, value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI stroke_get_Selected( IInkStroke *iface, boolean *value )
{
    struct stroke *impl = impl_from_IInkStroke( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = impl->selected;
    return S_OK;
}

static HRESULT WINAPI stroke_put_Selected( IInkStroke *iface, boolean value )
{
    struct stroke *impl = impl_from_IInkStroke( iface );

    TRACE( "iface %p, value %d.\n", iface, value );

    impl->selected = value;
    return S_OK;
}

static HRESULT WINAPI stroke_get_Recognized( IInkStroke *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static Point scale_point( Point p, FLOAT a, Point q, FLOAT b, FLOAT div )
{
    Point r;
    r.X = (p.X * a + q.X * b) / div;
    r.Y = (p.Y * a + q.Y * b) / div;
    return r;
}

/* the segments of the stroke's points, in the stroke's coordinates; *count is the number of segments */
static HRESULT stroke_segments( struct stroke *impl, struct ink_segment_data **out, UINT32 *count )
{
    const struct ink_point_data *points = impl->points;
    struct ink_segment_data *segments;
    struct stroke_style style;
    UINT32 i, n = impl->count;
    Point origin = { 0, 0 };

    *out = NULL;
    *count = 0;
    if (!n) return S_OK;
    get_style( impl->attributes, &style );
    if (!(segments = calloc( max( n, 2 ), sizeof(*segments) ))) return E_OUTOFMEMORY;

    for (i = 0; i < max( n, 2 ); i++)
    {
        const struct ink_point_data *point = &points[min( i, n - 1 )];
        struct ink_segment_data *segment = &segments[i];

        segment->pressure = point->pressure;
        segment->tilt_x = point->tilt_x;
        segment->tilt_y = point->tilt_y;
        if (!i || n == 1)
        {
            segment->position = segment->control1 = segment->control2 = point->position;
        }
        else if (style.fit_to_curve)
        {
            Point prev = points[i - 1].position, cur = point->position;

            segment->control1 = scale_point( prev, 2, cur, 1, 3 );
            segment->control2 = scale_point( prev, 1, cur, 2, 3 );
            if (i == n - 1) segment->position = cur;
            else
            {
                Point next = points[i + 1].position;
                segment->position.X = (prev.X + 4 * cur.X + next.X) / 6;
                segment->position.Y = (prev.Y + 4 * cur.Y + next.Y) / 6;
            }
        }
        else
        {
            segment->position = point->position;
            if (i == 1)
            {
                segment->control1 = scale_point( points[0].position, 2, origin, 0, 3 );
                segment->control2 = scale_point( points[0].position, 1, origin, 0, 3 );
            }
            else segment->control1 = segment->control2 = origin;
        }
        segment->position = transform_point( &impl->transform, segment->position );
        segment->control1 = transform_point( &impl->transform, segment->control1 );
        segment->control2 = transform_point( &impl->transform, segment->control2 );
    }

    *out = segments;
    *count = max( n, 2 );
    return S_OK;
}

static HRESULT WINAPI stroke_GetRenderingSegments( IInkStroke *iface, IVectorView_InkStrokeRenderingSegment **value )
{
    struct stroke *impl = impl_from_IInkStroke( iface );
    struct ink_segment_data *data;
    IInspectable **segments;
    UINT32 i, count;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    hr = stroke_segments( impl, &data, &count );
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr)) return hr;

    if (!(segments = calloc( max( count, 1 ), sizeof(*segments) ))) hr = E_OUTOFMEMORY;
    for (i = 0; SUCCEEDED(hr) && i < count; i++)
        hr = segment_create( &data[i], (IInkStrokeRenderingSegment **)&segments[i] );
    if (SUCCEEDED(hr)) hr = vector_view_create( &segment_vector_iids, segments, count, (void **)value );
    for (i = 0; segments && i < count; i++) if (segments[i]) IInspectable_Release( segments[i] );
    free( segments );
    free( data );
    return hr;
}

static HRESULT stroke_create( IInkDrawingAttributes *attributes, const struct ink_point_data *points, UINT32 count,
                              const Matrix3x2 *transform, IInkStroke **out );

static HRESULT WINAPI stroke_Clone( IInkStroke *iface, IInkStroke **value )
{
    struct stroke *impl = impl_from_IInkStroke( iface ), *clone;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    hr = stroke_create( impl->attributes, impl->points, impl->count, &impl->transform, value );
    if (SUCCEEDED(hr))
    {
        clone = impl_from_IInkStroke( *value );
        clone->pointer_id = impl->pointer_id;
        if ((clone->started_time = impl->started_time)) IReference_DateTime_AddRef( clone->started_time );
        if ((clone->duration = impl->duration)) IReference_TimeSpan_AddRef( clone->duration );
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static const struct IInkStrokeVtbl stroke_vtbl =
{
    stroke_QueryInterface,
    stroke_AddRef,
    stroke_Release,
    /* IInspectable methods */
    stroke_GetIids,
    stroke_GetRuntimeClassName,
    stroke_GetTrustLevel,
    /* IInkStroke methods */
    stroke_get_DrawingAttributes,
    stroke_put_DrawingAttributes,
    stroke_get_BoundingRect,
    stroke_get_Selected,
    stroke_put_Selected,
    stroke_get_Recognized,
    stroke_GetRenderingSegments,
    stroke_Clone,
};

DEFINE_IINSPECTABLE( stroke2, IInkStroke2, struct stroke, IInkStroke_iface )

static HRESULT WINAPI stroke2_get_PointTransform( IInkStroke2 *iface, Matrix3x2 *value )
{
    struct stroke *impl = impl_from_IInkStroke2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    *value = impl->transform;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI stroke2_put_PointTransform( IInkStroke2 *iface, Matrix3x2 value )
{
    struct stroke *impl = impl_from_IInkStroke2( iface );

    TRACE( "iface %p, value {%f %f %f %f %f %f}.\n", iface, value.M11, value.M12, value.M21, value.M22, value.M31, value.M32 );

    EnterCriticalSection( &impl->cs );
    impl->transform = value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI stroke2_GetInkPoints( IInkStroke2 *iface, IVectorView_InkPoint **value )
{
    struct stroke *impl = impl_from_IInkStroke2( iface );
    IInspectable **points;
    UINT32 i, count;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    EnterCriticalSection( &impl->cs );
    count = impl->count;
    if (!(points = calloc( max( count, 1 ), sizeof(*points) ))) hr = E_OUTOFMEMORY;
    for (i = 0; SUCCEEDED(hr) && i < count; i++) hr = point_create( &impl->points[i], (IInkPoint **)&points[i] );
    LeaveCriticalSection( &impl->cs );
    if (SUCCEEDED(hr)) hr = vector_view_create( &point_vector_iids, points, count, (void **)value );
    for (i = 0; points && i < count; i++) if (points[i]) IInspectable_Release( points[i] );
    free( points );
    return hr;
}

static const struct IInkStroke2Vtbl stroke2_vtbl =
{
    stroke2_QueryInterface,
    stroke2_AddRef,
    stroke2_Release,
    /* IInspectable methods */
    stroke2_GetIids,
    stroke2_GetRuntimeClassName,
    stroke2_GetTrustLevel,
    /* IInkStroke2 methods */
    stroke2_get_PointTransform,
    stroke2_put_PointTransform,
    stroke2_GetInkPoints,
};

DEFINE_IINSPECTABLE( stroke3, IInkStroke3, struct stroke, IInkStroke_iface )

static HRESULT WINAPI stroke3_get_Id( IInkStroke3 *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IInkStroke3( iface )->id;
    return S_OK;
}

static HRESULT WINAPI stroke3_get_StrokeStartedTime( IInkStroke3 *iface, IReference_DateTime **value )
{
    struct stroke *impl = impl_from_IInkStroke3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->started_time)) IReference_DateTime_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI stroke3_put_StrokeStartedTime( IInkStroke3 *iface, IReference_DateTime *value )
{
    struct stroke *impl = impl_from_IInkStroke3( iface );
    IReference_DateTime *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) IReference_DateTime_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->started_time;
    impl->started_time = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IReference_DateTime_Release( old );
    return S_OK;
}

static HRESULT WINAPI stroke3_get_StrokeDuration( IInkStroke3 *iface, IReference_TimeSpan **value )
{
    struct stroke *impl = impl_from_IInkStroke3( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->duration)) IReference_TimeSpan_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI stroke3_put_StrokeDuration( IInkStroke3 *iface, IReference_TimeSpan *value )
{
    struct stroke *impl = impl_from_IInkStroke3( iface );
    IReference_TimeSpan *old;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value) IReference_TimeSpan_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->duration;
    impl->duration = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IReference_TimeSpan_Release( old );
    return S_OK;
}

static const struct IInkStroke3Vtbl stroke3_vtbl =
{
    stroke3_QueryInterface,
    stroke3_AddRef,
    stroke3_Release,
    /* IInspectable methods */
    stroke3_GetIids,
    stroke3_GetRuntimeClassName,
    stroke3_GetTrustLevel,
    /* IInkStroke3 methods */
    stroke3_get_Id,
    stroke3_get_StrokeStartedTime,
    stroke3_put_StrokeStartedTime,
    stroke3_get_StrokeDuration,
    stroke3_put_StrokeDuration,
};

DEFINE_IINSPECTABLE( stroke4, IInkStroke4, struct stroke, IInkStroke_iface )

static HRESULT WINAPI stroke4_get_PointerId( IInkStroke4 *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IInkStroke4( iface )->pointer_id;
    return S_OK;
}

static const struct IInkStroke4Vtbl stroke4_vtbl =
{
    stroke4_QueryInterface,
    stroke4_AddRef,
    stroke4_Release,
    /* IInspectable methods */
    stroke4_GetIids,
    stroke4_GetRuntimeClassName,
    stroke4_GetTrustLevel,
    /* IInkStroke4 methods */
    stroke4_get_PointerId,
};

static HRESULT stroke_create( IInkDrawingAttributes *attributes, const struct ink_point_data *points, UINT32 count,
                              const Matrix3x2 *transform, IInkStroke **out )
{
    struct stroke *impl;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (!(impl->points = malloc( max( count, 1 ) * sizeof(*points) )))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    if (FAILED(hr = drawing_attributes_copy( attributes, &impl->attributes )))
    {
        free( impl->points );
        free( impl );
        return hr;
    }
    impl->IInkStroke_iface.lpVtbl = &stroke_vtbl;
    impl->IInkStroke2_iface.lpVtbl = &stroke2_vtbl;
    impl->IInkStroke3_iface.lpVtbl = &stroke3_vtbl;
    impl->IInkStroke4_iface.lpVtbl = &stroke4_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": stroke.cs");
    memcpy( impl->points, points, count * sizeof(*points) );
    impl->count = count;
    impl->transform = transform ? *transform : identity;
    impl->id = InterlockedIncrement( &last_stroke_id );

    *out = &impl->IInkStroke_iface;
    TRACE( "created %p, id %u, %u points.\n", *out, impl->id, count );
    return S_OK;
}

HRESULT ink_stroke_create( IInkDrawingAttributes *attributes, const struct ink_point_data *points, UINT32 count,
                           UINT32 pointer_id, IInkStroke **out )
{
    HRESULT hr;

    if (SUCCEEDED(hr = stroke_create( attributes, points, count, NULL, out )))
        impl_from_IInkStroke( *out )->pointer_id = pointer_id;
    return hr;
}

HRESULT stroke_get_render_data( IInkStroke *iface, struct ink_render_data *data )
{
    struct stroke *impl = unsafe_impl_from_IInkStroke( iface );
    struct stroke_style style;
    IInkDrawingAttributes2 *attributes2;
    boolean highlighter = FALSE;
    HRESULT hr;

    memset( data, 0, sizeof(*data) );
    if (!impl) return E_INVALIDARG;

    EnterCriticalSection( &impl->cs );
    get_style( impl->attributes, &style );
    data->size = style.size;
    data->fit_to_curve = style.fit_to_curve;
    IInkDrawingAttributes_get_Color( impl->attributes, &data->color );
    IInkDrawingAttributes_get_PenTip( impl->attributes, &data->pen_tip );
    if (SUCCEEDED(IInkDrawingAttributes_QueryInterface( impl->attributes, &IID_IInkDrawingAttributes2, (void **)&attributes2 )))
    {
        IInkDrawingAttributes2_get_DrawAsHighlighter( attributes2, &highlighter );
        IInkDrawingAttributes2_Release( attributes2 );
    }
    data->highlighter = highlighter;
    hr = stroke_segments( impl, &data->segments, &data->count );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

/* InkStrokeBuilder */

struct builder
{
    IInkStrokeBuilder IInkStrokeBuilder_iface;
    IInkStrokeBuilder2 IInkStrokeBuilder2_iface;
    IInkStrokeBuilder3 IInkStrokeBuilder3_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    IInkDrawingAttributes *attributes;
    struct ink_point_data *points;
    UINT32 count;
    UINT32 capacity;
    BOOL in_stroke;
    UINT32 pointer_id;
    IPointerPoint *last_point;
};

static inline struct builder *impl_from_IInkStrokeBuilder( IInkStrokeBuilder *iface )
{
    return CONTAINING_RECORD( iface, struct builder, IInkStrokeBuilder_iface );
}

static HRESULT WINAPI builder_QueryInterface( IInkStrokeBuilder *iface, REFIID iid, void **out )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IInkStrokeBuilder ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStrokeBuilder_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkStrokeBuilder2 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStrokeBuilder2_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkStrokeBuilder3 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkStrokeBuilder3_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI builder_AddRef( IInkStrokeBuilder *iface )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI builder_Release( IInkStrokeBuilder *iface )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IInkDrawingAttributes_Release( impl->attributes );
        if (impl->last_point) IPointerPoint_Release( impl->last_point );
        free( impl->points );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI builder_GetIids( IInkStrokeBuilder *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI builder_GetRuntimeClassName( IInkStrokeBuilder *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.Inking.InkStrokeBuilder";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI builder_GetTrustLevel( IInkStrokeBuilder *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT builder_append( struct builder *impl, const struct ink_point_data *point )
{
    struct ink_point_data *points;
    UINT32 capacity;

    if (impl->count == impl->capacity)
    {
        capacity = max( 32, impl->capacity * 2 );
        if (!(points = realloc( impl->points, capacity * sizeof(*points) ))) return E_OUTOFMEMORY;
        impl->points = points;
        impl->capacity = capacity;
    }
    impl->points[impl->count++] = *point;
    return S_OK;
}

HRESULT pointer_point_data( IPointerPoint *pointer_point, struct ink_point_data *data, UINT32 *pointer_id )
{
    IPointerPointProperties *properties;
    HRESULT hr;

    memset( data, 0, sizeof(*data) );
    data->pressure = 0.5f;
    if (FAILED(hr = IPointerPoint_get_Position( pointer_point, &data->position ))) return hr;
    IPointerPoint_get_Timestamp( pointer_point, &data->timestamp );
    IPointerPoint_get_pointer_id( pointer_point, pointer_id );
    if (SUCCEEDED(IPointerPoint_get_Properties( pointer_point, &properties )) && properties)
    {
        IPointerPointProperties_get_Pressure( properties, &data->pressure );
        IPointerPointProperties_get_XTilt( properties, &data->tilt_x );
        IPointerPointProperties_get_YTilt( properties, &data->tilt_y );
        IPointerPointProperties_Release( properties );
    }
    return S_OK;
}

static HRESULT WINAPI builder_BeginStroke( IInkStrokeBuilder *iface, IPointerPoint *pointer_point )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );
    struct ink_point_data data;
    UINT32 pointer_id = 0;
    HRESULT hr;

    TRACE( "iface %p, pointer_point %p.\n", iface, pointer_point );

    if (!pointer_point) return E_POINTER;
    if (FAILED(hr = pointer_point_data( pointer_point, &data, &pointer_id ))) return hr;

    EnterCriticalSection( &impl->cs );
    impl->count = 0;
    impl->in_stroke = TRUE;
    impl->pointer_id = pointer_id;
    if (impl->last_point) IPointerPoint_Release( impl->last_point );
    IPointerPoint_AddRef( (impl->last_point = pointer_point) );
    hr = builder_append( impl, &data );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI builder_AppendToStroke( IInkStrokeBuilder *iface, IPointerPoint *pointer_point, IPointerPoint **previous )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );
    struct ink_point_data data;
    UINT32 pointer_id = 0;
    HRESULT hr;

    TRACE( "iface %p, pointer_point %p, previous %p.\n", iface, pointer_point, previous );

    if (!pointer_point || !previous) return E_POINTER;
    *previous = NULL;
    if (FAILED(hr = pointer_point_data( pointer_point, &data, &pointer_id ))) return hr;

    EnterCriticalSection( &impl->cs );
    if (!impl->in_stroke) hr = E_ILLEGAL_METHOD_CALL;
    else if (SUCCEEDED(hr = builder_append( impl, &data )))
    {
        *previous = impl->last_point;
        IPointerPoint_AddRef( (impl->last_point = pointer_point) );
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI builder_EndStroke( IInkStrokeBuilder *iface, IPointerPoint *pointer_point, IInkStroke **stroke )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );
    struct ink_point_data data;
    UINT32 pointer_id = 0;
    HRESULT hr;

    TRACE( "iface %p, pointer_point %p, stroke %p.\n", iface, pointer_point, stroke );

    if (!pointer_point || !stroke) return E_POINTER;
    *stroke = NULL;
    if (FAILED(hr = pointer_point_data( pointer_point, &data, &pointer_id ))) return hr;

    EnterCriticalSection( &impl->cs );
    if (!impl->in_stroke) hr = E_ILLEGAL_METHOD_CALL;
    else if (SUCCEEDED(hr = builder_append( impl, &data )))
        hr = stroke_create( impl->attributes, impl->points, impl->count, NULL, stroke );
    if (SUCCEEDED(hr)) impl_from_IInkStroke( *stroke )->pointer_id = impl->pointer_id;
    impl->in_stroke = FALSE;
    impl->count = 0;
    if (impl->last_point) IPointerPoint_Release( impl->last_point );
    impl->last_point = NULL;
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI builder_CreateStroke( IInkStrokeBuilder *iface, IIterable_Point *points, IInkStroke **stroke )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );
    struct ink_point_data *data = NULL, *grown;
    UINT32 count = 0, capacity = 0;
    IIterator_Point *iterator;
    boolean has_current;
    HRESULT hr;

    TRACE( "iface %p, points %p, stroke %p.\n", iface, points, stroke );

    if (!points || !stroke) return E_POINTER;
    *stroke = NULL;
    if (FAILED(hr = IIterable_Point_First( points, &iterator ))) return hr;
    for (hr = IIterator_Point_get_HasCurrent( iterator, &has_current ); SUCCEEDED(hr) && has_current;
         hr = IIterator_Point_MoveNext( iterator, &has_current ))
    {
        if (count == capacity)
        {
            capacity = max( 32, capacity * 2 );
            if (!(grown = realloc( data, capacity * sizeof(*data) )))
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            data = grown;
        }
        memset( &data[count], 0, sizeof(*data) );
        data[count].pressure = 0.5f;
        if (FAILED(hr = IIterator_Point_get_Current( iterator, &data[count].position ))) break;
        count++;
    }
    IIterator_Point_Release( iterator );

    if (SUCCEEDED(hr) && !count) hr = E_INVALIDARG;
    if (SUCCEEDED(hr))
    {
        EnterCriticalSection( &impl->cs );
        hr = stroke_create( impl->attributes, data, count, NULL, stroke );
        LeaveCriticalSection( &impl->cs );
    }
    free( data );
    return hr;
}

static HRESULT WINAPI builder_SetDefaultDrawingAttributes( IInkStrokeBuilder *iface, IInkDrawingAttributes *attributes )
{
    struct builder *impl = impl_from_IInkStrokeBuilder( iface );
    IInkDrawingAttributes *copy;
    HRESULT hr;

    TRACE( "iface %p, attributes %p.\n", iface, attributes );

    if (!attributes) return E_POINTER;
    if (FAILED(hr = drawing_attributes_copy( attributes, &copy ))) return hr;
    EnterCriticalSection( &impl->cs );
    IInkDrawingAttributes_Release( impl->attributes );
    impl->attributes = copy;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const struct IInkStrokeBuilderVtbl builder_vtbl =
{
    builder_QueryInterface,
    builder_AddRef,
    builder_Release,
    /* IInspectable methods */
    builder_GetIids,
    builder_GetRuntimeClassName,
    builder_GetTrustLevel,
    /* IInkStrokeBuilder methods */
    builder_BeginStroke,
    builder_AppendToStroke,
    builder_EndStroke,
    builder_CreateStroke,
    builder_SetDefaultDrawingAttributes,
};

static HRESULT create_from_ink_points( struct builder *impl, IIterable_InkPoint *ink_points, const Matrix3x2 *transform,
                                       IReference_DateTime *started_time, IReference_TimeSpan *duration, IInkStroke **stroke )
{
    struct ink_point_data *data = NULL, *grown;
    UINT32 count = 0, capacity = 0;
    IIterator_InkPoint *iterator;
    struct stroke *object;
    boolean has_current;
    IInkPoint *point;
    HRESULT hr;

    if (!ink_points || !stroke) return E_POINTER;
    *stroke = NULL;
    if (FAILED(hr = IIterable_InkPoint_First( ink_points, &iterator ))) return hr;
    for (hr = IIterator_InkPoint_get_HasCurrent( iterator, &has_current ); SUCCEEDED(hr) && has_current;
         hr = IIterator_InkPoint_MoveNext( iterator, &has_current ))
    {
        if (count == capacity)
        {
            capacity = max( 32, capacity * 2 );
            if (!(grown = realloc( data, capacity * sizeof(*data) )))
            {
                hr = E_OUTOFMEMORY;
                break;
            }
            data = grown;
        }
        if (FAILED(hr = IIterator_InkPoint_get_Current( iterator, &point ))) break;
        hr = point_get_data( point, &data[count] );
        if (point) IInkPoint_Release( point );
        if (FAILED(hr)) break;
        count++;
    }
    IIterator_InkPoint_Release( iterator );

    if (SUCCEEDED(hr) && !count) hr = E_INVALIDARG;
    if (SUCCEEDED(hr))
    {
        EnterCriticalSection( &impl->cs );
        hr = stroke_create( impl->attributes, data, count, transform, stroke );
        LeaveCriticalSection( &impl->cs );
    }
    if (SUCCEEDED(hr))
    {
        object = impl_from_IInkStroke( *stroke );
        if ((object->started_time = started_time)) IReference_DateTime_AddRef( started_time );
        if ((object->duration = duration)) IReference_TimeSpan_AddRef( duration );
    }
    free( data );
    return hr;
}

DEFINE_IINSPECTABLE( builder2, IInkStrokeBuilder2, struct builder, IInkStrokeBuilder_iface )

static HRESULT WINAPI builder2_CreateStrokeFromInkPoints( IInkStrokeBuilder2 *iface, IIterable_InkPoint *ink_points,
                                                          Matrix3x2 transform, IInkStroke **stroke )
{
    struct builder *impl = impl_from_IInkStrokeBuilder2( iface );

    TRACE( "iface %p, ink_points %p, stroke %p.\n", iface, ink_points, stroke );

    return create_from_ink_points( impl, ink_points, &transform, NULL, NULL, stroke );
}

static const struct IInkStrokeBuilder2Vtbl builder2_vtbl =
{
    builder2_QueryInterface,
    builder2_AddRef,
    builder2_Release,
    /* IInspectable methods */
    builder2_GetIids,
    builder2_GetRuntimeClassName,
    builder2_GetTrustLevel,
    /* IInkStrokeBuilder2 methods */
    builder2_CreateStrokeFromInkPoints,
};

DEFINE_IINSPECTABLE( builder3, IInkStrokeBuilder3, struct builder, IInkStrokeBuilder_iface )

static HRESULT WINAPI builder3_CreateStrokeFromInkPoints( IInkStrokeBuilder3 *iface, IIterable_InkPoint *ink_points,
                                                          Matrix3x2 transform, IReference_DateTime *started_time,
                                                          IReference_TimeSpan *duration, IInkStroke **stroke )
{
    struct builder *impl = impl_from_IInkStrokeBuilder3( iface );

    TRACE( "iface %p, ink_points %p, started_time %p, duration %p, stroke %p.\n", iface, ink_points, started_time,
           duration, stroke );

    return create_from_ink_points( impl, ink_points, &transform, started_time, duration, stroke );
}

static const struct IInkStrokeBuilder3Vtbl builder3_vtbl =
{
    builder3_QueryInterface,
    builder3_AddRef,
    builder3_Release,
    /* IInspectable methods */
    builder3_GetIids,
    builder3_GetRuntimeClassName,
    builder3_GetTrustLevel,
    /* IInkStrokeBuilder3 methods */
    builder3_CreateStrokeFromInkPoints,
};

static HRESULT builder_create( IInkStrokeBuilder **out )
{
    struct builder *impl;
    IInspectable *attributes;
    HRESULT hr;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = IActivationFactory_ActivateInstance( drawing_attributes_factory, &attributes )))
    {
        free( impl );
        return hr;
    }
    hr = IInspectable_QueryInterface( attributes, &IID_IInkDrawingAttributes, (void **)&impl->attributes );
    IInspectable_Release( attributes );
    if (FAILED(hr))
    {
        free( impl );
        return hr;
    }
    impl->IInkStrokeBuilder_iface.lpVtbl = &builder_vtbl;
    impl->IInkStrokeBuilder2_iface.lpVtbl = &builder2_vtbl;
    impl->IInkStrokeBuilder3_iface.lpVtbl = &builder3_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": builder.cs");

    *out = &impl->IInkStrokeBuilder_iface;
    TRACE( "created %p.\n", *out );
    return S_OK;
}

/* the factories: InkStrokeBuilder (activatable), InkPoint (IInkPointFactory, IInkPointFactory2) */

struct factory
{
    IActivationFactory IActivationFactory_iface;
    IInkPointFactory IInkPointFactory_iface;
    IInkPointFactory2 IInkPointFactory2_iface;
    BOOL points;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        return S_OK;
    }
    if (impl->points && IsEqualGUID( iid, &IID_IInkPointFactory ))
    {
        *out = &impl->IInkPointFactory_iface;
        return S_OK;
    }
    if (impl->points && IsEqualGUID( iid, &IID_IInkPointFactory2 ))
    {
        *out = &impl->IInkPointFactory2_iface;
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

/* static objects */
static ULONG WINAPI factory_AddRef( IActivationFactory *iface ) { return 2; }
static ULONG WINAPI factory_Release( IActivationFactory *iface ) { return 1; }

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    *instance = NULL;
    if (impl->points) return E_NOTIMPL;
    return builder_create( (IInkStrokeBuilder **)instance );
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

DEFINE_IINSPECTABLE( point_factory, IInkPointFactory, struct factory, IActivationFactory_iface )

static HRESULT WINAPI point_factory_CreateInkPoint( IInkPointFactory *iface, Point position, FLOAT pressure, IInkPoint **result )
{
    struct ink_point_data data = { .position = position, .pressure = pressure };

    TRACE( "iface %p, position (%f, %f), pressure %f, result %p.\n", iface, position.X, position.Y, pressure, result );

    if (!result) return E_POINTER;
    return point_create( &data, result );
}

static const struct IInkPointFactoryVtbl point_factory_vtbl =
{
    point_factory_QueryInterface,
    point_factory_AddRef,
    point_factory_Release,
    /* IInspectable methods */
    point_factory_GetIids,
    point_factory_GetRuntimeClassName,
    point_factory_GetTrustLevel,
    /* IInkPointFactory methods */
    point_factory_CreateInkPoint,
};

DEFINE_IINSPECTABLE( point_factory2, IInkPointFactory2, struct factory, IActivationFactory_iface )

static HRESULT WINAPI point_factory2_CreateInkPointWithTiltAndTimestamp( IInkPointFactory2 *iface, Point position, FLOAT pressure,
                                                                         FLOAT tilt_x, FLOAT tilt_y, UINT64 timestamp,
                                                                         IInkPoint **result )
{
    struct ink_point_data data = { .position = position, .pressure = pressure, .tilt_x = tilt_x, .tilt_y = tilt_y,
                                   .timestamp = timestamp };

    TRACE( "iface %p, position (%f, %f), pressure %f, tilt (%f, %f), timestamp %I64u, result %p.\n", iface, position.X,
           position.Y, pressure, tilt_x, tilt_y, timestamp, result );

    if (!result) return E_POINTER;
    return point_create( &data, result );
}

static const struct IInkPointFactory2Vtbl point_factory2_vtbl =
{
    point_factory2_QueryInterface,
    point_factory2_AddRef,
    point_factory2_Release,
    /* IInspectable methods */
    point_factory2_GetIids,
    point_factory2_GetRuntimeClassName,
    point_factory2_GetTrustLevel,
    /* IInkPointFactory2 methods */
    point_factory2_CreateInkPointWithTiltAndTimestamp,
};

static struct factory builder_factory_object =
{
    {&factory_vtbl},
    {&point_factory_vtbl},
    {&point_factory2_vtbl},
    FALSE,
};

static struct factory point_factory_object =
{
    {&factory_vtbl},
    {&point_factory_vtbl},
    {&point_factory2_vtbl},
    TRUE,
};

IActivationFactory *stroke_builder_factory = &builder_factory_object.IActivationFactory_iface;
IActivationFactory *ink_point_factory = &point_factory_object.IActivationFactory_iface;
