/*
 * The outline of a stroke (ID2D1Geometry::Widen)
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

/* As measured on Windows 11: a rectangle, a rounded rectangle with one radius and a circle give exactly two figures, the outer edge
 * and the inner one (or the outer one alone, where the stroke covers the middle), with fill mode alternate and their curves kept.
 * Everything else gives overlapping pieces with fill mode winding. There a piece is made for each segment, join and cap, all wound
 * the same way, so that together they cover the stroke; Windows writes one strip instead, the area is the same. The transform applies
 * to the finished stroke. The sink is not closed. */

#include "d2d1_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(d2d);

/* the points of one round join or cap */
#define WIDEN_MAX_ARC 256
/* Dashes and gaps in a figure; with more it is drawn as a solid line. A path geometry of ours compares every figure with every other one
 * when it is closed: 5000 dashes take it about a second. */
#define WIDEN_MAX_DASHES 10000.0f

struct widen_point
{
    D2D1_POINT_2F p;
    BOOL round;             /* the segment that ends here begins with a round join: a part of a curve */
};

struct widen_line
{
    struct widen_point *points;
    size_t count, size;
};

struct widen_sink
{
    ID2D1SimplifiedGeometrySink ID2D1SimplifiedGeometrySink_iface;

    ID2D1SimplifiedGeometrySink *out;
    const D2D1_MATRIX_3X2_F *transform;
    float half, miter_limit, arc_step;
    D2D1_CAP_STYLE start_cap, end_cap, dash_cap;
    D2D1_LINE_JOIN join;
    const float *dashes;
    UINT32 dash_count;
    float dash_offset;

    struct widen_line line, dash, head;
    BOOL round, segments, failed;
};

static inline struct widen_sink *impl_from_ID2D1SimplifiedGeometrySink(ID2D1SimplifiedGeometrySink *iface)
{
    return CONTAINING_RECORD(iface, struct widen_sink, ID2D1SimplifiedGeometrySink_iface);
}

static D2D1_POINT_2F widen_offset(const D2D1_POINT_2F *p, const D2D1_POINT_2F *direction, float distance)
{
    D2D1_POINT_2F ret = {p->x + direction->x * distance, p->y + direction->y * distance};
    return ret;
}

/* across a direction */
static D2D1_POINT_2F widen_normal(const D2D1_POINT_2F *direction)
{
    D2D1_POINT_2F ret = {-direction->y, direction->x};
    return ret;
}

/* false when the points are the same */
static BOOL widen_direction(const D2D1_POINT_2F *a, const D2D1_POINT_2F *b, D2D1_POINT_2F *direction, float *length)
{
    float x = b->x - a->x, y = b->y - a->y;

    *length = hypotf(x, y);
    if (!(*length > 0.0f) || !isfinite(*length)) return FALSE;
    direction->x = x / *length;
    direction->y = y / *length;
    return TRUE;
}

/* P by value: it may come from the array that moves here */
static void widen_line_add(struct widen_sink *sink, struct widen_line *line, D2D1_POINT_2F p, BOOL round)
{
    if (!d2d_array_reserve((void **)&line->points, &line->size, line->count + 1, sizeof(*line->points)))
    {
        sink->failed = TRUE;
        return;
    }
    line->points[line->count].p = p;
    line->points[line->count++].round = round;
}

/* a filled figure, turned to the one direction that all pieces have */
static void widen_polygon(struct widen_sink *sink, D2D1_POINT_2F *points, unsigned int count)
{
    float area = 0.0f;
    unsigned int i;

    for (i = 1; i + 1 < count; ++i)
        area += (points[i].x - points[0].x) * (points[i + 1].y - points[0].y)
                - (points[i + 1].x - points[0].x) * (points[i].y - points[0].y);
    if (area == 0.0f || !isfinite(area)) return;
    if (area < 0.0f)
    {
        for (i = 0; i < count / 2; ++i)
        {
            D2D1_POINT_2F p = points[i];
            points[i] = points[count - 1 - i];
            points[count - 1 - i] = p;
        }
    }
    if (sink->transform)
    {
        for (i = 0; i < count; ++i)
            d2d_point_transform(&points[i], sink->transform, points[i].x, points[i].y);
    }
    ID2D1SimplifiedGeometrySink_BeginFigure(sink->out, points[0], D2D1_FIGURE_BEGIN_FILLED);
    ID2D1SimplifiedGeometrySink_AddLines(sink->out, &points[1], count - 1);
    ID2D1SimplifiedGeometrySink_EndFigure(sink->out, D2D1_FIGURE_END_CLOSED);
}

/* the part of the pen's circle around CENTER, ANGLE to both sides of MIDDLE; SIDE is across MIDDLE */
static void widen_sector(struct widen_sink *sink, const D2D1_POINT_2F *center, const D2D1_POINT_2F *middle, const D2D1_POINT_2F *side, float angle)
{
    D2D1_POINT_2F points[WIDEN_MAX_ARC + 2];
    unsigned int i, steps;

    steps = min(max(ceilf(2.0f * angle / sink->arc_step), 1.0f), WIDEN_MAX_ARC);
    points[0] = *center;
    for (i = 0; i <= steps; ++i)
    {
        float a = -angle + 2.0f * angle * i / steps;
        points[i + 1] = widen_offset(center, middle, sink->half * cosf(a));
        points[i + 1] = widen_offset(&points[i + 1], side, sink->half * sinf(a));
    }
    widen_polygon(sink, points, steps + 2);
}

/* DIRECTION points away from the line */
static void widen_cap(struct widen_sink *sink, const D2D1_POINT_2F *end, const D2D1_POINT_2F *direction, D2D1_CAP_STYLE style)
{
    D2D1_POINT_2F normal = widen_normal(direction), points[4];

    points[0] = widen_offset(end, &normal, sink->half);
    switch (style)
    {
        case D2D1_CAP_STYLE_SQUARE:
            points[1] = widen_offset(&points[0], direction, sink->half);
            points[3] = widen_offset(end, &normal, -sink->half);
            points[2] = widen_offset(&points[3], direction, sink->half);
            widen_polygon(sink, points, 4);
            break;

        case D2D1_CAP_STYLE_ROUND:
            widen_sector(sink, end, direction, &normal, M_PI_2);
            break;

        case D2D1_CAP_STYLE_TRIANGLE:
            points[1] = widen_offset(end, direction, sink->half);
            points[2] = widen_offset(end, &normal, -sink->half);
            widen_polygon(sink, points, 3);
            break;

        default:
            break;
    }
}

/* the outer side of a corner at P, from direction U1 to U2 */
static void widen_join(struct widen_sink *sink, const D2D1_POINT_2F *p, const D2D1_POINT_2F *u1, const D2D1_POINT_2F *u2, D2D1_LINE_JOIN join)
{
    float cross = u1->x * u2->y - u1->y * u2->x, dot = u1->x * u2->x + u1->y * u2->y, cosine, sine, length, t;
    D2D1_POINT_2F n1 = widen_normal(u1), n2 = widen_normal(u2), middle, side, points[5];

    if (fabsf(cross) < 1.0e-6f && dot > 0.0f) return;
    if (cross > 0.0f)
    {
        n1.x = -n1.x; n1.y = -n1.y;
        n2.x = -n2.x; n2.y = -n2.y;
    }
    /* half of the turn: between each normal and the middle of the corner */
    cosine = sqrtf(max(0.0f, 0.5f * (1.0f + dot)));
    sine = sqrtf(max(0.0f, 0.5f * (1.0f - dot)));
    middle.x = n1.x + n2.x;
    middle.y = n1.y + n2.y;
    length = hypotf(middle.x, middle.y);
    if (length > 1.0e-3f)
    {
        middle.x /= length;
        middle.y /= length;
    }
    else
    {
        middle = *u1;       /* the line turns back */
    }

    if (join == D2D1_LINE_JOIN_ROUND)
    {
        side = widen_normal(&middle);
        widen_sector(sink, p, &middle, &side, atan2f(sine, cosine));
        return;
    }

    points[0] = *p;
    points[1] = widen_offset(p, &n1, sink->half);
    if (join != D2D1_LINE_JOIN_BEVEL && cosine * sink->miter_limit >= 1.0f)
    {
        points[2] = widen_offset(p, &middle, sink->half / cosine);
        points[3] = widen_offset(p, &n2, sink->half);
        widen_polygon(sink, points, 4);
    }
    else if (join == D2D1_LINE_JOIN_MITER)
    {
        /* cut off at the limit */
        t = sink->half * (sink->miter_limit - cosine) / sine;
        points[2] = widen_offset(&points[1], u1, t);
        points[4] = widen_offset(p, &n2, sink->half);
        points[3] = widen_offset(&points[4], u2, -t);
        widen_polygon(sink, points, 5);
    }
    else
    {
        points[2] = widen_offset(p, &n2, sink->half);
        widen_polygon(sink, points, 3);
    }
}

/* the points follow each other without repetition; DIRECTION counts where there is only one */
static void widen_polyline(struct widen_sink *sink, const struct widen_line *line, BOOL closed, const D2D1_POINT_2F *direction,
        D2D1_CAP_STYLE start_cap, D2D1_CAP_STYLE end_cap)
{
    D2D1_POINT_2F first = *direction, previous = *direction, u, normal, points[4];
    size_t i, segments = line->count - (closed ? 0 : 1);
    BOOL any = FALSE, first_round = FALSE;
    float length;

    for (i = 0; i < segments; ++i)
    {
        const struct widen_point *a = &line->points[i], *b = &line->points[(i + 1) % line->count];

        if (!widen_direction(&a->p, &b->p, &u, &length)) continue;
        normal = widen_normal(&u);
        points[0] = widen_offset(&a->p, &normal, sink->half);
        points[1] = widen_offset(&b->p, &normal, sink->half);
        points[2] = widen_offset(&b->p, &normal, -sink->half);
        points[3] = widen_offset(&a->p, &normal, -sink->half);
        widen_polygon(sink, points, 4);
        if (any)
        {
            widen_join(sink, &a->p, &previous, &u, b->round ? D2D1_LINE_JOIN_ROUND : sink->join);
        }
        else
        {
            first = u;
            first_round = b->round;
        }
        previous = u;
        any = TRUE;
    }

    if (closed && any)
    {
        widen_join(sink, &line->points[0].p, &previous, &first, first_round ? D2D1_LINE_JOIN_ROUND : sink->join);
        return;
    }
    u.x = -first.x;
    u.y = -first.y;
    widen_cap(sink, &line->points[0].p, &u, start_cap);
    widen_cap(sink, &line->points[line->count - 1].p, &previous, end_cap);
}

/* The dashes along the figure, each a line of its own (measured on Windows 11). The offset may leave a dash or a gap of no length at the
 * start, and one that ends exactly at the end is not followed by the next; so a dash of no length can stand at either end, and shows by its
 * caps. A line starts and ends with its own caps where a dash is there, except that a dash which begins at the start because a gap has just
 * ended has the cap of a dash. A closed figure has caps of dashes only, and the dash that runs through its first corner is one with the join
 * of that corner; a dash that only touches the corner is not. */
static void widen_dashes(struct widen_sink *sink, BOOL closed, float period)
{
    struct widen_line *line = &sink->line, *dash = &sink->dash, *head = &sink->head;
    D2D1_CAP_STYLE start_cap = closed ? sink->dash_cap : sink->start_cap;
    D2D1_CAP_STYLE end_cap = closed ? sink->dash_cap : sink->end_cap;
    float width = 2.0f * sink->half, left, at, length, step;
    D2D1_POINT_2F u = {1.0f, 0.0f}, p = line->points[0].p;
    BOOL through, first = TRUE;
    UINT32 index = 0;
    size_t i;

    if (closed) widen_line_add(sink, line, line->points[0].p, line->points[0].round);
    if (sink->failed) return;

    /* odd patterns alternate from one round to the next */
    if (sink->dash_count & 1) period *= 2.0f;
    left = fmodf(sink->dash_offset * width, period);
    if (left < 0.0f) left += period;
    while (left > sink->dashes[index % sink->dash_count] * width)
        left -= sink->dashes[index++ % sink->dash_count] * width;
    left = sink->dashes[index % sink->dash_count] * width - left;
    if (index & 1) start_cap = sink->dash_cap;
    through = closed && !(index & 1) && left > 0.0f;

    dash->count = head->count = 0;
    if (!(index & 1)) widen_line_add(sink, dash, p, FALSE);
    for (i = 0; i + 1 < line->count && !sink->failed; ++i)
    {
        const struct widen_point *a = &line->points[i], *b = &line->points[i + 1];

        if (!widen_direction(&a->p, &b->p, &u, &length)) continue;
        for (at = 0.0f; at < length && !sink->failed;)
        {
            if (!(left > 0.0f))
            {
                /* the line goes on */
                if (index & 1)
                {
                    dash->count = 0;
                    widen_line_add(sink, dash, p, FALSE);
                }
                else if (first && through)
                {
                    struct widen_line swap = *head;
                    *head = *dash;
                    *dash = swap;
                    first = FALSE;
                }
                else
                {
                    widen_polyline(sink, dash, FALSE, &u, start_cap, sink->dash_cap);
                    first = FALSE;
                }
                if (!(index & 1)) start_cap = sink->dash_cap;
                left = sink->dashes[++index % sink->dash_count] * width;
                continue;
            }
            step = min(left, length - at);
            at += step;
            left -= step;
            p = at < length ? widen_offset(&a->p, &u, at) : b->p;
            if (!(index & 1)) widen_line_add(sink, dash, p, at == step && b->round);
        }
    }
    if (sink->failed) return;

    if ((index & 1) && !(left > 0.0f))
    {
        /* the gap ends here: a dash of no length */
        dash->count = 0;
        widen_line_add(sink, dash, p, FALSE);
        if (sink->failed) return;
        widen_polyline(sink, dash, FALSE, &u, sink->dash_cap, end_cap);
    }
    else if (!(index & 1))
    {
        if (through && first && left > 0.0f && dash->count > 1)
        {
            /* one dash all around, and beyond the corner */
            dash->points[0].round = dash->points[dash->count - 1].round;
            --dash->count;
            widen_polyline(sink, dash, TRUE, &u, start_cap, end_cap);
            return;
        }
        if (through && left > 0.0f)
        {
            for (i = 1; i < head->count; ++i) widen_line_add(sink, dash, head->points[i].p, head->points[i].round);
            head->count = 0;
            if (sink->failed) return;
        }
        widen_polyline(sink, dash, FALSE, &u, start_cap, end_cap);
    }
    if (head->count) widen_polyline(sink, head, FALSE, &u, sink->dash_cap, sink->dash_cap);
}

static HRESULT STDMETHODCALLTYPE widen_sink_QueryInterface(ID2D1SimplifiedGeometrySink *iface, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_ID2D1SimplifiedGeometrySink) || IsEqualGUID(iid, &IID_IUnknown))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

/* the sink lives on the stack of d2d_geometry_widen */
static ULONG STDMETHODCALLTYPE widen_sink_AddRef(ID2D1SimplifiedGeometrySink *iface)
{
    return 2;
}

static ULONG STDMETHODCALLTYPE widen_sink_Release(ID2D1SimplifiedGeometrySink *iface)
{
    return 1;
}

static void STDMETHODCALLTYPE widen_sink_SetFillMode(ID2D1SimplifiedGeometrySink *iface, D2D1_FILL_MODE mode)
{
}

static void STDMETHODCALLTYPE widen_sink_SetSegmentFlags(ID2D1SimplifiedGeometrySink *iface, D2D1_PATH_SEGMENT flags)
{
    impl_from_ID2D1SimplifiedGeometrySink(iface)->round = !!(flags & D2D1_PATH_SEGMENT_FORCE_ROUND_LINE_JOIN);
}

static void STDMETHODCALLTYPE widen_sink_BeginFigure(ID2D1SimplifiedGeometrySink *iface, D2D1_POINT_2F p, D2D1_FIGURE_BEGIN begin)
{
    struct widen_sink *sink = impl_from_ID2D1SimplifiedGeometrySink(iface);

    /* a hollow figure has a stroke as well */
    sink->line.count = 0;
    sink->segments = FALSE;
    widen_line_add(sink, &sink->line, p, FALSE);
}

static void STDMETHODCALLTYPE widen_sink_AddLines(ID2D1SimplifiedGeometrySink *iface, const D2D1_POINT_2F *points, UINT32 count)
{
    struct widen_sink *sink = impl_from_ID2D1SimplifiedGeometrySink(iface);
    UINT32 i;

    for (i = 0; i < count && !sink->failed; ++i)
    {
        const D2D1_POINT_2F *last = &sink->line.points[sink->line.count - 1].p;

        sink->segments = TRUE;
        if (last->x != points[i].x || last->y != points[i].y)
            widen_line_add(sink, &sink->line, points[i], sink->round);
    }
}

static void STDMETHODCALLTYPE widen_sink_AddBeziers(ID2D1SimplifiedGeometrySink *iface, const D2D1_BEZIER_SEGMENT *beziers, UINT32 count)
{
    UINT32 i;

    /* not for lines only */
    for (i = 0; i < count; ++i) widen_sink_AddLines(iface, &beziers[i].point3, 1);
}

static void STDMETHODCALLTYPE widen_sink_EndFigure(ID2D1SimplifiedGeometrySink *iface, D2D1_FIGURE_END end)
{
    static const D2D1_POINT_2F right = {1.0f, 0.0f};
    struct widen_sink *sink = impl_from_ID2D1SimplifiedGeometrySink(iface);
    BOOL closed = end == D2D1_FIGURE_END_CLOSED;
    struct widen_line *line = &sink->line;
    float period = 0.0f, length = 0.0f, l;
    D2D1_POINT_2F u;
    size_t i;

    if (sink->failed || !sink->segments) return;    /* a point alone has no stroke */
    if (closed && line->count > 1 && line->points[line->count - 1].p.x == line->points[0].p.x
            && line->points[line->count - 1].p.y == line->points[0].p.y)
    {
        line->points[0].round = line->points[line->count - 1].round;
        --line->count;
    }
    if (line->count < 2)
    {
        widen_polyline(sink, line, FALSE, &right, sink->start_cap, sink->end_cap);
        return;
    }

    for (i = 0; i < sink->dash_count; ++i) period += sink->dashes[i] * 2.0f * sink->half;
    if (period > 0.0f)
    {
        for (i = 0; i + 1 < line->count; ++i)
            if (widen_direction(&line->points[i].p, &line->points[i + 1].p, &u, &l)) length += l;
        if (length / period * sink->dash_count < WIDEN_MAX_DASHES)
        {
            widen_dashes(sink, closed, period);
            return;
        }
        FIXME("Too many dashes, drawing a solid line.\n");
    }
    widen_polyline(sink, line, closed, &right, sink->start_cap, sink->end_cap);
}

static HRESULT STDMETHODCALLTYPE widen_sink_Close(ID2D1SimplifiedGeometrySink *iface)
{
    return S_OK;
}

static const ID2D1SimplifiedGeometrySinkVtbl widen_sink_vtbl =
{
    widen_sink_QueryInterface,
    widen_sink_AddRef,
    widen_sink_Release,
    widen_sink_SetFillMode,
    widen_sink_SetSegmentFlags,
    widen_sink_BeginFigure,
    widen_sink_AddLines,
    widen_sink_AddBeziers,
    widen_sink_EndFigure,
    widen_sink_Close,
};

/* the largest factor by which a transform stretches, or a little more */
static float widen_scale(const D2D1_MATRIX_3X2_F *m)
{
    float scale;

    if (!m) return 1.0f;
    scale = hypotf(hypotf(m->_11, m->_12), hypotf(m->_21, m->_22));
    return scale > 0.0f && isfinite(scale) ? scale : 1.0f;
}

HRESULT d2d_geometry_widen(ID2D1Geometry *geometry, float stroke_width, ID2D1StrokeStyle *stroke_style,
        const D2D1_MATRIX_3X2_F *transform, float tolerance, ID2D1SimplifiedGeometrySink *out)
{
    struct d2d_stroke_style *style = unsafe_impl_from_ID2D1StrokeStyle(stroke_style);
    struct widen_sink sink = {{&widen_sink_vtbl}};
    HRESULT hr;

    if (!isfinite(stroke_width)) return E_INVALIDARG;

    sink.out = out;
    sink.transform = transform;
    sink.half = 0.5f * fabsf(stroke_width);
    sink.start_cap = sink.end_cap = sink.dash_cap = D2D1_CAP_STYLE_FLAT;
    sink.join = D2D1_LINE_JOIN_MITER;
    sink.miter_limit = 10.0f;
    if (style)
    {
        sink.start_cap = style->desc.startCap;
        sink.end_cap = style->desc.endCap;
        sink.dash_cap = style->desc.dashCap;
        sink.join = style->desc.lineJoin;
        sink.miter_limit = max(style->desc.miterLimit, 1.0f);
        sink.dashes = style->dashes;
        sink.dash_count = style->dash_count;
        sink.dash_offset = style->desc.dashOffset;
        if (style->desc.transformType != D2D1_STROKE_TRANSFORM_TYPE_NORMAL)
            FIXME("Stroke transform type %#x is not supported.\n", style->desc.transformType);
    }

    /* the tolerance is that of the result */
    if (!(tolerance > 0.0f)) tolerance = D2D1_DEFAULT_FLATTENING_TOLERANCE;
    tolerance /= widen_scale(transform);
    sink.arc_step = sink.half > tolerance ? 2.0f * acosf(1.0f - tolerance / sink.half) : M_PI_2;

    ID2D1SimplifiedGeometrySink_SetFillMode(out, D2D1_FILL_MODE_WINDING);
    hr = ID2D1Geometry_Simplify(geometry, D2D1_GEOMETRY_SIMPLIFICATION_OPTION_LINES, NULL, tolerance, &sink.ID2D1SimplifiedGeometrySink_iface);
    if (SUCCEEDED(hr) && sink.failed) hr = E_OUTOFMEMORY;
    free(sink.line.points);
    free(sink.dash.points);
    free(sink.head.points);
    return hr;
}

static void widen_out_line(ID2D1SimplifiedGeometrySink *out, const D2D1_MATRIX_3X2_F *transform, float x, float y)
{
    D2D1_POINT_2F p = {x, y};

    if (transform) d2d_point_transform(&p, transform, x, y);
    ID2D1SimplifiedGeometrySink_AddLines(out, &p, 1);
}

/* a corner of the rectangle: from its one end to its other, the control points towards the rectangle's corner */
static void widen_out_corner(ID2D1SimplifiedGeometrySink *out, const D2D1_MATRIX_3X2_F *transform, float x0, float y0, float x, float y,
        float x1, float y1, BOOL bevel)
{
    /* a quarter of a circle as one cubic */
    static const float k = 0.55228475f;
    D2D1_BEZIER_SEGMENT b;

    if (bevel)
    {
        widen_out_line(out, transform, x1, y1);
        return;
    }
    d2d_point_set(&b.point1, x0 + k * (x - x0), y0 + k * (y - y0));
    d2d_point_set(&b.point2, x1 + k * (x - x1), y1 + k * (y - y1));
    d2d_point_set(&b.point3, x1, y1);
    if (transform) d2d_bezier_segment_transform(&b, transform);
    ID2D1SimplifiedGeometrySink_AddBeziers(out, &b, 1);
}

static void widen_out_rect(ID2D1SimplifiedGeometrySink *out, const D2D1_MATRIX_3X2_F *transform, const D2D1_RECT_F *r, float radius, BOOL bevel)
{
    D2D1_POINT_2F p;

    d2d_point_set(&p, r->left, r->top + radius);
    if (transform) d2d_point_transform(&p, transform, p.x, p.y);
    ID2D1SimplifiedGeometrySink_BeginFigure(out, p, D2D1_FIGURE_BEGIN_FILLED);
    if (!(radius > 0.0f))
    {
        widen_out_line(out, transform, r->right, r->top);
        widen_out_line(out, transform, r->right, r->bottom);
        widen_out_line(out, transform, r->left, r->bottom);
    }
    else
    {
        if (!bevel) ID2D1SimplifiedGeometrySink_SetSegmentFlags(out, D2D1_PATH_SEGMENT_FORCE_ROUND_LINE_JOIN);
        widen_out_corner(out, transform, r->left, r->top + radius, r->left, r->top, r->left + radius, r->top, bevel);
        widen_out_line(out, transform, r->right - radius, r->top);
        widen_out_corner(out, transform, r->right - radius, r->top, r->right, r->top, r->right, r->top + radius, bevel);
        widen_out_line(out, transform, r->right, r->bottom - radius);
        widen_out_corner(out, transform, r->right, r->bottom - radius, r->right, r->bottom, r->right - radius, r->bottom, bevel);
        widen_out_line(out, transform, r->left + radius, r->bottom);
        widen_out_corner(out, transform, r->left + radius, r->bottom, r->left, r->bottom, r->left, r->bottom - radius, bevel);
        if (!bevel) ID2D1SimplifiedGeometrySink_SetSegmentFlags(out, D2D1_PATH_SEGMENT_NONE);
    }
    ID2D1SimplifiedGeometrySink_EndFigure(out, D2D1_FIGURE_END_CLOSED);
}

/* the stroke of a rectangle whose corners are quarters of a circle (a circle as well), in closed form; S_FALSE when it is none of those, or dashed */
HRESULT d2d_rounded_rect_widen(const D2D1_ROUNDED_RECT *rounded_rect, float stroke_width, ID2D1StrokeStyle *stroke_style,
        const D2D1_MATRIX_3X2_F *transform, ID2D1SimplifiedGeometrySink *out)
{
    struct d2d_stroke_style *style = unsafe_impl_from_ID2D1StrokeStyle(stroke_style);
    const D2D1_RECT_F *r = &rounded_rect->rect;
    float half = 0.5f * fabsf(stroke_width), radius, outer;
    D2D1_RECT_F rect;
    BOOL bevel = FALSE;

    if (style && style->dash_count) return S_FALSE;
    rect.left = min(r->left, r->right);
    rect.right = max(r->left, r->right);
    rect.top = min(r->top, r->bottom);
    rect.bottom = max(r->top, r->bottom);
    if (!isfinite(half) || !isfinite(rect.right - rect.left) || !isfinite(rect.bottom - rect.top)) return S_FALSE;

    radius = min(rounded_rect->radiusX, 0.5f * (rect.right - rect.left));
    if (radius != min(rounded_rect->radiusY, 0.5f * (rect.bottom - rect.top)) || radius < 0.0f) return S_FALSE;

    outer = radius + half;
    if (radius == 0.0f)
    {
        /* the corner itself: a miter reaches sqrt(2) times as far as the pen */
        D2D1_LINE_JOIN join = style ? style->desc.lineJoin : D2D1_LINE_JOIN_MITER;
        BOOL short_miter = style && style->desc.miterLimit < (float)M_SQRT2;

        if (join == D2D1_LINE_JOIN_MITER && short_miter) return S_FALSE;
        bevel = join == D2D1_LINE_JOIN_BEVEL || (join == D2D1_LINE_JOIN_MITER_OR_BEVEL && short_miter);
        if (join != D2D1_LINE_JOIN_ROUND && !bevel) outer = 0.0f;
    }

    ID2D1SimplifiedGeometrySink_SetFillMode(out, D2D1_FILL_MODE_ALTERNATE);
    rect.left -= half;
    rect.top -= half;
    rect.right += half;
    rect.bottom += half;
    widen_out_rect(out, transform, &rect, outer, bevel);
    if (rect.right - rect.left > 4.0f * half && rect.bottom - rect.top > 4.0f * half)
    {
        rect.left += 2.0f * half;
        rect.top += 2.0f * half;
        rect.right -= 2.0f * half;
        rect.bottom -= 2.0f * half;
        widen_out_rect(out, transform, &rect, max(0.0f, radius - half), FALSE);
    }
    return S_OK;
}
