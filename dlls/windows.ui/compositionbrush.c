/* Windows.UI.Composition: brushes and the surfaces they show
 *
 * Copyright 2026-2027 WineExplorer contributors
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

#include "composition_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

DEFINE_COMP_INTERFACE( brush, ICompositionBrush, struct comp_brush )

static const ICompositionBrushVtbl brush_vtbl =
{
    COMP_INTERFACE_METHODS( brush ),
};

/* one of ours, of this compositor */
struct comp_brush *brush_from_iface( ICompositionBrush *iface, struct compositor *compositor )
{
    struct comp_brush *impl;

    if (!iface || iface->lpVtbl != &brush_vtbl) return NULL;
    impl = impl_from_ICompositionBrush( iface );
    return impl->obj.compositor == compositor ? impl : NULL;
}

/*
 * CompositionColorBrush: a surface of one pixel, as large as the visual
 */

struct color_brush
{
    struct comp_brush brush;
    ICompositionColorBrush ICompositionColorBrush_iface;
    Color color;
    IDCompositionSurface *surface;
    DWORD shown;                        /* what is in the surface, premultiplied BGRA */
};

static inline struct color_brush *impl_from_ICompositionColorBrush( ICompositionColorBrush *iface )
{
    return CONTAINING_RECORD( iface, struct color_brush, ICompositionColorBrush_iface );
}

DEFINE_IINSPECTABLE_( color_brush, ICompositionColorBrush, struct color_brush, color_brush_from_iface, ICompositionColorBrush_iface,
                      &impl->brush.obj.ICompositionObject_iface )

static HRESULT color_brush_fill( struct color_brush *brush, DWORD color )
{
    struct compositor *compositor = brush->brush.obj.compositor;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *texture;
    D3D11_BOX box;
    POINT offset;
    HRESULT hr;

    if (!brush->surface && FAILED(hr = IDCompositionDesktopDevice_CreateSurface( compositor->dcomp_device, 1, 1,
                                                                                DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
                                                                                &brush->surface )))
        return hr;
    if (FAILED(hr = IDCompositionSurface_BeginDraw( brush->surface, NULL, &IID_ID3D11Texture2D, (void **)&texture, &offset ))) return hr;
    box.left = offset.x;
    box.top = offset.y;
    box.front = 0;
    box.right = offset.x + 1;
    box.bottom = offset.y + 1;
    box.back = 1;
    ID3D11Device_GetImmediateContext( compositor->d3d_device, &context );
    ID3D11DeviceContext_UpdateSubresource( context, (ID3D11Resource *)texture, 0, &box, &color, sizeof(color), sizeof(color) );
    ID3D11DeviceContext_Release( context );
    ID3D11Texture2D_Release( texture );
    return IDCompositionSurface_EndDraw( brush->surface );
}

static BOOL color_brush_get_content( struct comp_brush *iface, Vector2 size, struct brush_content *content )
{
    struct color_brush *brush = CONTAINING_RECORD( iface, struct color_brush, brush );
    Color c = brush->color;
    DWORD color = c.A << 24 | (c.R * c.A / 255) << 16 | (c.G * c.A / 255) << 8 | (c.B * c.A / 255);
    HRESULT hr;

    if (!c.A) return FALSE;
    if (color != brush->shown)
    {
        if (FAILED(hr = color_brush_fill( brush, color )))
        {
            ERR( "brush %p: no surface for colour %#lx, hr %#lx\n", brush, color, hr );
            return FALSE;
        }
        brush->shown = color;
    }
    content->content = (IUnknown *)brush->surface;
    content->matrix = matrix_make( size.X, 0.0f, 0.0f, size.Y, 0.0f, 0.0f );
    content->nearest = TRUE;
    return TRUE;
}

static HRESULT WINAPI color_brush_get_Color( ICompositionColorBrush *iface, Color *value )
{
    struct color_brush *impl = impl_from_ICompositionColorBrush( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->brush.obj.compositor->cs );
    *value = impl->color;
    LeaveCriticalSection( &impl->brush.obj.compositor->cs );
    return S_OK;
}

static HRESULT WINAPI color_brush_put_Color( ICompositionColorBrush *iface, Color value )
{
    struct color_brush *impl = impl_from_ICompositionColorBrush( iface );

    TRACE( "iface %p, value #%02x%02x%02x%02x\n", iface, value.A, value.R, value.G, value.B );
    EnterCriticalSection( &impl->brush.obj.compositor->cs );
    impl->color = value;
    compositor_changed( impl->brush.obj.compositor );
    LeaveCriticalSection( &impl->brush.obj.compositor->cs );
    return S_OK;
}

static const ICompositionColorBrushVtbl color_brush_vtbl =
{
    COMP_INTERFACE_METHODS( color_brush ),
    color_brush_get_Color, color_brush_put_Color,
};

static void *color_brush_query( struct comp_object *object, REFIID iid )
{
    struct color_brush *impl = CONTAINING_RECORD( object, struct color_brush, brush.obj );

    if (IsEqualGUID( iid, &IID_ICompositionColorBrush )) return &impl->ICompositionColorBrush_iface;
    if (IsEqualGUID( iid, &IID_ICompositionBrush )) return &impl->brush.ICompositionBrush_iface;
    return NULL;
}

static void color_brush_destroy( struct comp_object *object )
{
    struct color_brush *impl = CONTAINING_RECORD( object, struct color_brush, brush.obj );

    if (impl->surface) IDCompositionSurface_Release( impl->surface );
}

static const struct comp_class color_brush_class =
{
    L"Windows.UI.Composition.CompositionColorBrush", color_brush_query, color_brush_destroy,
};

HRESULT color_brush_create( struct compositor *compositor, Color color, ICompositionColorBrush **out )
{
    struct color_brush *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = comp_object_create( sizeof(*impl), compositor, &color_brush_class, (void **)&impl ))) return hr;
    impl->brush.ICompositionBrush_iface.lpVtbl = &brush_vtbl;
    impl->brush.get_content = color_brush_get_content;
    impl->ICompositionColorBrush_iface.lpVtbl = &color_brush_vtbl;
    impl->color = color;
    *out = &impl->ICompositionColorBrush_iface;
    return S_OK;
}

/*
 * ICompositionSurface: a swap chain, or a CompositionDrawingSurface, which is a surface of dcomp
 */

struct surface
{
    struct comp_object obj;
    ICompositionSurface ICompositionSurface_iface;
    ICompositionDrawingSurface ICompositionDrawingSurface_iface;
    ICompositionDrawingSurfaceInterop ICompositionDrawingSurfaceInterop_iface;
    IDCompositionVirtualSurface *dcomp_surface;     /* a CompositionDrawingSurface */
    IDXGISwapChain1 *swapchain;                     /* or this */
    SIZE size;
    DirectXPixelFormat format;
    DirectXAlphaMode alpha_mode;
};

DEFINE_COMP_INTERFACE( surface, ICompositionSurface, struct surface )

static const ICompositionSurfaceVtbl surface_vtbl =
{
    COMP_INTERFACE_METHODS( surface ),
};

static struct surface *surface_from_iface( ICompositionSurface *iface, struct compositor *compositor )
{
    struct surface *impl;

    if (!iface || iface->lpVtbl != &surface_vtbl) return NULL;
    impl = impl_from_ICompositionSurface( iface );
    return impl->obj.compositor == compositor ? impl : NULL;
}

static IUnknown *surface_get_content( struct surface *surface, Vector2 *size )
{
    DXGI_SWAP_CHAIN_DESC1 desc;

    if (surface->swapchain)
    {
        if (FAILED(IDXGISwapChain1_GetDesc1( surface->swapchain, &desc ))) return NULL;
        size->X = desc.Width;
        size->Y = desc.Height;
        return (IUnknown *)surface->swapchain;
    }
    size->X = surface->size.cx;
    size->Y = surface->size.cy;
    return (IUnknown *)surface->dcomp_surface;
}

DEFINE_COMP_INTERFACE( drawing_surface, ICompositionDrawingSurface, struct surface )

static HRESULT WINAPI drawing_surface_get_AlphaMode( ICompositionDrawingSurface *iface, DirectXAlphaMode *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_ICompositionDrawingSurface( iface )->alpha_mode;
    return S_OK;
}

static HRESULT WINAPI drawing_surface_get_PixelFormat( ICompositionDrawingSurface *iface, DirectXPixelFormat *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_ICompositionDrawingSurface( iface )->format;
    return S_OK;
}

static HRESULT WINAPI drawing_surface_get_Size( ICompositionDrawingSurface *iface, Size *value )
{
    struct surface *impl = impl_from_ICompositionDrawingSurface( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    value->Width = impl->size.cx;
    value->Height = impl->size.cy;
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

static const ICompositionDrawingSurfaceVtbl drawing_surface_vtbl =
{
    COMP_INTERFACE_METHODS( drawing_surface ),
    drawing_surface_get_AlphaMode, drawing_surface_get_PixelFormat, drawing_surface_get_Size,
};

/* Drawing takes dcomp's locks and runs the program's Direct3D device: not under the compositor's lock. */
DEFINE_COMP_UNKNOWN( surface_interop, ICompositionDrawingSurfaceInterop, struct surface, obj.ICompositionObject_iface )

static HRESULT surface_changed( struct surface *surface, HRESULT hr )
{
    EnterCriticalSection( &surface->obj.compositor->cs );
    if (SUCCEEDED(hr)) compositor_changed( surface->obj.compositor );
    LeaveCriticalSection( &surface->obj.compositor->cs );
    return hr;
}

static HRESULT WINAPI surface_interop_BeginDraw( ICompositionDrawingSurfaceInterop *iface, const RECT *rect, REFIID iid,
                                                 void **object, POINT *offset )
{
    struct surface *impl = impl_from_ICompositionDrawingSurfaceInterop( iface );

    TRACE( "iface %p, rect %s, iid %s, object %p, offset %p\n", iface, wine_dbgstr_rect( rect ), debugstr_guid( iid ), object, offset );
    return IDCompositionVirtualSurface_BeginDraw( impl->dcomp_surface, rect, iid, object, offset );
}

static HRESULT WINAPI surface_interop_EndDraw( ICompositionDrawingSurfaceInterop *iface )
{
    struct surface *impl = impl_from_ICompositionDrawingSurfaceInterop( iface );

    TRACE( "iface %p\n", iface );
    return surface_changed( impl, IDCompositionVirtualSurface_EndDraw( impl->dcomp_surface ) );
}

static HRESULT WINAPI surface_interop_Resize( ICompositionDrawingSurfaceInterop *iface, SIZE size )
{
    struct surface *impl = impl_from_ICompositionDrawingSurfaceInterop( iface );
    HRESULT hr;

    TRACE( "iface %p, size %ldx%ld\n", iface, size.cx, size.cy );
    if (size.cx < 0 || size.cy < 0) return E_INVALIDARG;
    if (FAILED(hr = IDCompositionVirtualSurface_Resize( impl->dcomp_surface, max( size.cx, 1 ), max( size.cy, 1 ) ))) return hr;
    EnterCriticalSection( &impl->obj.compositor->cs );
    impl->size = size;
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return surface_changed( impl, S_OK );
}

static HRESULT WINAPI surface_interop_Scroll( ICompositionDrawingSurfaceInterop *iface, const RECT *scroll, const RECT *clip, int x, int y )
{
    struct surface *impl = impl_from_ICompositionDrawingSurfaceInterop( iface );

    TRACE( "iface %p, scroll %s, clip %s, x %d, y %d\n", iface, wine_dbgstr_rect( scroll ), wine_dbgstr_rect( clip ), x, y );
    return surface_changed( impl, IDCompositionVirtualSurface_Scroll( impl->dcomp_surface, scroll, clip, x, y ) );
}

static HRESULT WINAPI surface_interop_ResumeDraw( ICompositionDrawingSurfaceInterop *iface )
{
    return IDCompositionVirtualSurface_ResumeDraw( impl_from_ICompositionDrawingSurfaceInterop( iface )->dcomp_surface );
}

static HRESULT WINAPI surface_interop_SuspendDraw( ICompositionDrawingSurfaceInterop *iface )
{
    return IDCompositionVirtualSurface_SuspendDraw( impl_from_ICompositionDrawingSurfaceInterop( iface )->dcomp_surface );
}

static const ICompositionDrawingSurfaceInteropVtbl surface_interop_vtbl =
{
    surface_interop_QueryInterface, surface_interop_AddRef, surface_interop_Release,
    surface_interop_BeginDraw, surface_interop_EndDraw, surface_interop_Resize, surface_interop_Scroll,
    surface_interop_ResumeDraw, surface_interop_SuspendDraw,
};

static void *surface_query( struct comp_object *object, REFIID iid )
{
    struct surface *impl = CONTAINING_RECORD( object, struct surface, obj );

    if (IsEqualGUID( iid, &IID_ICompositionSurface )) return &impl->ICompositionSurface_iface;
    if (!impl->dcomp_surface) return NULL;
    if (IsEqualGUID( iid, &IID_ICompositionDrawingSurface )) return &impl->ICompositionDrawingSurface_iface;
    if (IsEqualGUID( iid, &IID_ICompositionDrawingSurfaceInterop )) return &impl->ICompositionDrawingSurfaceInterop_iface;
    return NULL;
}

static void surface_destroy( struct comp_object *object )
{
    struct surface *impl = CONTAINING_RECORD( object, struct surface, obj );

    if (impl->dcomp_surface) IDCompositionVirtualSurface_Release( impl->dcomp_surface );
    if (impl->swapchain) IDXGISwapChain1_Release( impl->swapchain );
}

static const struct comp_class surface_class =
{
    L"Windows.UI.Composition.CompositionDrawingSurface", surface_query, surface_destroy,
};

static HRESULT surface_create( struct compositor *compositor, struct surface **out )
{
    HRESULT hr;

    if (FAILED(hr = comp_object_create( sizeof(**out), compositor, &surface_class, (void **)out ))) return hr;
    (*out)->ICompositionSurface_iface.lpVtbl = &surface_vtbl;
    (*out)->ICompositionDrawingSurface_iface.lpVtbl = &drawing_surface_vtbl;
    (*out)->ICompositionDrawingSurfaceInterop_iface.lpVtbl = &surface_interop_vtbl;
    return S_OK;
}

HRESULT swapchain_surface_create( struct compositor *compositor, IUnknown *swapchain, ICompositionSurface **out )
{
    struct surface *impl;
    HRESULT hr;

    if (!swapchain) return E_INVALIDARG;
    if (FAILED(hr = surface_create( compositor, &impl ))) return hr;
    if (FAILED(hr = IUnknown_QueryInterface( swapchain, &IID_IDXGISwapChain1, (void **)&impl->swapchain )))
    {
        comp_object_release( &impl->obj );
        return hr;
    }
    *out = &impl->ICompositionSurface_iface;
    return S_OK;
}

/*
 * CompositionSurfaceBrush
 */

struct surface_brush
{
    struct comp_brush brush;
    ICompositionSurfaceBrush ICompositionSurfaceBrush_iface;
    ICompositionSurfaceBrush2 ICompositionSurfaceBrush2_iface;
    struct surface *surface;            /* a reference, or NULL */
    ICompositionSurface *other_surface; /* one that is not ours, not shown; a reference */
    CompositionStretch stretch;
    CompositionBitmapInterpolationMode interpolation;
    FLOAT horizontal, vertical;         /* the alignment */
    Vector2 anchor_point, center_point, offset, scale;
    FLOAT rotation_angle;
    Matrix3x2 transform;
};

/* the two interfaces reach the object through "obj", as the others do */
#define obj brush.obj
DEFINE_COMP_INTERFACE( surface_brush, ICompositionSurfaceBrush, struct surface_brush )
DEFINE_COMP_PROPERTY( surface_brush, ICompositionSurfaceBrush, struct surface_brush, BitmapInterpolationMode, CompositionBitmapInterpolationMode, interpolation )
DEFINE_COMP_PROPERTY( surface_brush, ICompositionSurfaceBrush, struct surface_brush, HorizontalAlignmentRatio, FLOAT, horizontal )
DEFINE_COMP_PROPERTY( surface_brush, ICompositionSurfaceBrush, struct surface_brush, Stretch, CompositionStretch, stretch )
DEFINE_COMP_PROPERTY( surface_brush, ICompositionSurfaceBrush, struct surface_brush, VerticalAlignmentRatio, FLOAT, vertical )
DEFINE_COMP_INTERFACE( surface_brush2, ICompositionSurfaceBrush2, struct surface_brush )
DEFINE_COMP_PROPERTY( surface_brush2, ICompositionSurfaceBrush2, struct surface_brush, AnchorPoint, Vector2, anchor_point )
DEFINE_COMP_PROPERTY( surface_brush2, ICompositionSurfaceBrush2, struct surface_brush, CenterPoint, Vector2, center_point )
DEFINE_COMP_PROPERTY( surface_brush2, ICompositionSurfaceBrush2, struct surface_brush, Offset, Vector2, offset )
DEFINE_COMP_PROPERTY( surface_brush2, ICompositionSurfaceBrush2, struct surface_brush, RotationAngle, FLOAT, rotation_angle )
DEFINE_COMP_DEGREES( surface_brush2, ICompositionSurfaceBrush2 )
DEFINE_COMP_PROPERTY( surface_brush2, ICompositionSurfaceBrush2, struct surface_brush, Scale, Vector2, scale )
DEFINE_COMP_PROPERTY( surface_brush2, ICompositionSurfaceBrush2, struct surface_brush, TransformMatrix, Matrix3x2, transform )
#undef obj

static BOOL surface_brush_get_content( struct comp_brush *iface, Vector2 size, struct brush_content *content )
{
    struct surface_brush *brush = CONTAINING_RECORD( iface, struct surface_brush, brush );
    D2D_MATRIX_3X2_F m;
    Vector2 picture;
    float x, y;

    if (!brush->surface || !(content->content = surface_get_content( brush->surface, &picture ))) return FALSE;
    if (picture.X <= 0.0f || picture.Y <= 0.0f) return FALSE;

    x = size.X / picture.X;
    y = size.Y / picture.Y;
    if (brush->stretch == CompositionStretch_None) x = y = 1.0f;
    else if (brush->stretch == CompositionStretch_Uniform) x = y = min( x, y );
    else if (brush->stretch == CompositionStretch_UniformToFill) x = y = max( x, y );
    m = matrix_make( x, 0.0f, 0.0f, y, (size.X - picture.X * x) * brush->horizontal, (size.Y - picture.Y * y) * brush->vertical );

    m = matrix_multiply( m, matrix_make( brush->transform.M11, brush->transform.M12, brush->transform.M21, brush->transform.M22,
                                         brush->transform.M31, brush->transform.M32 ) );
    m = matrix_multiply( m, matrix_scale_rotate( brush->scale.X, brush->scale.Y, brush->rotation_angle, brush->center_point.X, brush->center_point.Y ) );
    m.dx += brush->offset.X - brush->anchor_point.X * size.X;
    m.dy += brush->offset.Y - brush->anchor_point.Y * size.Y;
    content->matrix = m;
    content->nearest = brush->interpolation == CompositionBitmapInterpolationMode_NearestNeighbor;

    /* a sprite shows nothing outside itself */
    if (m.m12 || m.m21 || m.m11 <= 0.0f || m.m22 <= 0.0f) FIXME( "brush %p: turned, not cut at the edge of its visual\n", brush );
    else
    {
        content->clipped = TRUE;
        content->clip.left = -m.dx / m.m11;
        content->clip.top = -m.dy / m.m22;
        content->clip.right = (size.X - m.dx) / m.m11;
        content->clip.bottom = (size.Y - m.dy) / m.m22;
    }
    return TRUE;
}

static HRESULT WINAPI surface_brush_get_Surface( ICompositionSurfaceBrush *iface, ICompositionSurface **value )
{
    struct surface_brush *impl = impl_from_ICompositionSurfaceBrush( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->brush.obj.compositor->cs );
    *value = impl->surface ? &impl->surface->ICompositionSurface_iface : impl->other_surface;
    if (*value) ICompositionSurface_AddRef( *value );
    LeaveCriticalSection( &impl->brush.obj.compositor->cs );
    return S_OK;
}

static HRESULT WINAPI surface_brush_put_Surface( ICompositionSurfaceBrush *iface, ICompositionSurface *value )
{
    struct surface_brush *impl = impl_from_ICompositionSurfaceBrush( iface );
    struct surface *surface = surface_from_iface( value, impl->brush.obj.compositor ), *old_surface;
    ICompositionSurface *old_other;

    TRACE( "iface %p, value %p\n", iface, value );

    if (value && !surface) FIXME( "surface %p is not shown: another kind, or of another compositor\n", value );
    if (value) ICompositionSurface_AddRef( value );
    EnterCriticalSection( &impl->brush.obj.compositor->cs );
    old_surface = impl->surface;
    old_other = impl->other_surface;
    impl->surface = surface;
    impl->other_surface = surface ? NULL : value;
    compositor_changed( impl->brush.obj.compositor );
    LeaveCriticalSection( &impl->brush.obj.compositor->cs );
    if (old_surface) comp_object_release( &old_surface->obj );
    if (old_other) ICompositionSurface_Release( old_other );
    return S_OK;
}

static const ICompositionSurfaceBrushVtbl surface_brush_vtbl =
{
    COMP_INTERFACE_METHODS( surface_brush ),
    surface_brush_get_BitmapInterpolationMode, surface_brush_put_BitmapInterpolationMode,
    surface_brush_get_HorizontalAlignmentRatio, surface_brush_put_HorizontalAlignmentRatio,
    surface_brush_get_Stretch, surface_brush_put_Stretch,
    surface_brush_get_Surface, surface_brush_put_Surface,
    surface_brush_get_VerticalAlignmentRatio, surface_brush_put_VerticalAlignmentRatio,
};

static const ICompositionSurfaceBrush2Vtbl surface_brush2_vtbl =
{
    COMP_INTERFACE_METHODS( surface_brush2 ),
    surface_brush2_get_AnchorPoint, surface_brush2_put_AnchorPoint,
    surface_brush2_get_CenterPoint, surface_brush2_put_CenterPoint,
    surface_brush2_get_Offset, surface_brush2_put_Offset,
    surface_brush2_get_RotationAngle, surface_brush2_put_RotationAngle,
    surface_brush2_get_RotationAngleInDegrees, surface_brush2_put_RotationAngleInDegrees,
    surface_brush2_get_Scale, surface_brush2_put_Scale,
    surface_brush2_get_TransformMatrix, surface_brush2_put_TransformMatrix,
};

static void *surface_brush_query( struct comp_object *object, REFIID iid )
{
    struct surface_brush *impl = CONTAINING_RECORD( object, struct surface_brush, brush.obj );

    if (IsEqualGUID( iid, &IID_ICompositionSurfaceBrush )) return &impl->ICompositionSurfaceBrush_iface;
    if (IsEqualGUID( iid, &IID_ICompositionSurfaceBrush2 )) return &impl->ICompositionSurfaceBrush2_iface;
    if (IsEqualGUID( iid, &IID_ICompositionBrush )) return &impl->brush.ICompositionBrush_iface;
    return NULL;
}

static void surface_brush_destroy( struct comp_object *object )
{
    struct surface_brush *impl = CONTAINING_RECORD( object, struct surface_brush, brush.obj );

    if (impl->surface) comp_object_release( &impl->surface->obj );
    if (impl->other_surface) ICompositionSurface_Release( impl->other_surface );
}

static const struct comp_class surface_brush_class =
{
    L"Windows.UI.Composition.CompositionSurfaceBrush", surface_brush_query, surface_brush_destroy,
};

HRESULT surface_brush_create( struct compositor *compositor, ICompositionSurface *surface, ICompositionSurfaceBrush **out )
{
    struct surface_brush *impl;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (FAILED(hr = comp_object_create( sizeof(*impl), compositor, &surface_brush_class, (void **)&impl ))) return hr;
    impl->brush.ICompositionBrush_iface.lpVtbl = &brush_vtbl;
    impl->brush.get_content = surface_brush_get_content;
    impl->ICompositionSurfaceBrush_iface.lpVtbl = &surface_brush_vtbl;
    impl->ICompositionSurfaceBrush2_iface.lpVtbl = &surface_brush2_vtbl;
    impl->stretch = CompositionStretch_Uniform;
    impl->interpolation = CompositionBitmapInterpolationMode_Linear;
    impl->horizontal = impl->vertical = 0.5f;
    impl->scale.X = impl->scale.Y = 1.0f;
    impl->transform.M11 = impl->transform.M22 = 1.0f;
    if (surface) surface_brush_put_Surface( &impl->ICompositionSurfaceBrush_iface, surface );
    *out = &impl->ICompositionSurfaceBrush_iface;
    return S_OK;
}

/*
 * CompositionGraphicsDevice
 */

struct graphics_device
{
    struct comp_object obj;
    ICompositionGraphicsDevice ICompositionGraphicsDevice_iface;
    ICompositionGraphicsDeviceInterop ICompositionGraphicsDeviceInterop_iface;
    IUnknown *device;                   /* the program's Direct3D or Direct2D device */
    IDCompositionSurfaceFactory *factory;
};

DEFINE_COMP_INTERFACE( graphics_device, ICompositionGraphicsDevice, struct graphics_device )

static HRESULT WINAPI graphics_device_CreateDrawingSurface( ICompositionGraphicsDevice *iface, Size pixels, DirectXPixelFormat format,
                                                            DirectXAlphaMode mode, ICompositionDrawingSurface **result )
{
    struct graphics_device *impl = impl_from_ICompositionGraphicsDevice( iface );
    IDCompositionSurfaceFactory *factory;
    struct surface *surface;
    HRESULT hr;

    TRACE( "iface %p, pixels %fx%f, format %d, mode %d, result %p\n", iface, pixels.Width, pixels.Height, format, mode, result );

    if (!result) return E_POINTER;
    *result = NULL;
    if (pixels.Width < 0.0f || pixels.Height < 0.0f) return E_INVALIDARG;
    if (FAILED(hr = surface_create( impl->obj.compositor, &surface ))) return hr;
    surface->size.cx = pixels.Width;
    surface->size.cy = pixels.Height;
    surface->format = format;
    surface->alpha_mode = mode;

    EnterCriticalSection( &impl->obj.compositor->cs );
    factory = impl->factory;
    IDCompositionSurfaceFactory_AddRef( factory );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    hr = IDCompositionSurfaceFactory_CreateVirtualSurface( factory, max( surface->size.cx, 1 ), max( surface->size.cy, 1 ),
                                                           (DXGI_FORMAT)format, (DXGI_ALPHA_MODE)mode, &surface->dcomp_surface );
    IDCompositionSurfaceFactory_Release( factory );
    if (FAILED(hr))
    {
        WARN( "no surface, hr %#lx\n", hr );
        comp_object_release( &surface->obj );
        return hr;
    }
    *result = &surface->ICompositionDrawingSurface_iface;
    return S_OK;
}

static HRESULT WINAPI graphics_device_add_RenderingDeviceReplaced( ICompositionGraphicsDevice *iface,
        ITypedEventHandler_CompositionGraphicsDevice_RenderingDeviceReplacedEventArgs *handler, EventRegistrationToken *token )
{
    FIXME( "iface %p, handler %p, token %p: a device is replaced only by the program, which is not told\n", iface, handler, token );
    if (!token) return E_POINTER;
    token->value = 1;
    return S_OK;
}

static HRESULT WINAPI graphics_device_remove_RenderingDeviceReplaced( ICompositionGraphicsDevice *iface, EventRegistrationToken token )
{
    return S_OK;
}

static const ICompositionGraphicsDeviceVtbl graphics_device_vtbl =
{
    COMP_INTERFACE_METHODS( graphics_device ),
    graphics_device_CreateDrawingSurface,
    graphics_device_add_RenderingDeviceReplaced, graphics_device_remove_RenderingDeviceReplaced,
};

DEFINE_COMP_UNKNOWN( device_interop, ICompositionGraphicsDeviceInterop, struct graphics_device, obj.ICompositionObject_iface )

static HRESULT WINAPI device_interop_GetRenderingDevice( ICompositionGraphicsDeviceInterop *iface, IUnknown **value )
{
    struct graphics_device *impl = impl_from_ICompositionGraphicsDeviceInterop( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->obj.compositor->cs );
    if ((*value = impl->device)) IUnknown_AddRef( *value );
    LeaveCriticalSection( &impl->obj.compositor->cs );
    return S_OK;
}

static HRESULT WINAPI device_interop_SetRenderingDevice( ICompositionGraphicsDeviceInterop *iface, IUnknown *value )
{
    struct graphics_device *impl = impl_from_ICompositionGraphicsDeviceInterop( iface );
    IDCompositionSurfaceFactory *factory, *old_factory;
    IUnknown *old_device;
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_INVALIDARG;
    if (FAILED(hr = compositor_ensure_devices( impl->obj.compositor ))) return hr;
    if (FAILED(hr = IDCompositionDesktopDevice_CreateSurfaceFactory( impl->obj.compositor->dcomp_device, value, &factory ))) return hr;
    if (impl->device) FIXME( "the surfaces of device %p stay with it\n", impl->device );
    IUnknown_AddRef( value );
    EnterCriticalSection( &impl->obj.compositor->cs );
    old_device = impl->device;
    old_factory = impl->factory;
    impl->device = value;
    impl->factory = factory;
    LeaveCriticalSection( &impl->obj.compositor->cs );
    if (old_factory) IDCompositionSurfaceFactory_Release( old_factory );
    if (old_device) IUnknown_Release( old_device );
    return S_OK;
}

static const ICompositionGraphicsDeviceInteropVtbl device_interop_vtbl =
{
    device_interop_QueryInterface, device_interop_AddRef, device_interop_Release,
    device_interop_GetRenderingDevice, device_interop_SetRenderingDevice,
};

static void *graphics_device_query( struct comp_object *object, REFIID iid )
{
    struct graphics_device *impl = CONTAINING_RECORD( object, struct graphics_device, obj );

    if (IsEqualGUID( iid, &IID_ICompositionGraphicsDevice )) return &impl->ICompositionGraphicsDevice_iface;
    if (IsEqualGUID( iid, &IID_ICompositionGraphicsDeviceInterop )) return &impl->ICompositionGraphicsDeviceInterop_iface;
    return NULL;
}

static void graphics_device_destroy( struct comp_object *object )
{
    struct graphics_device *impl = CONTAINING_RECORD( object, struct graphics_device, obj );

    if (impl->factory) IDCompositionSurfaceFactory_Release( impl->factory );
    if (impl->device) IUnknown_Release( impl->device );
}

static const struct comp_class graphics_device_class =
{
    L"Windows.UI.Composition.CompositionGraphicsDevice", graphics_device_query, graphics_device_destroy,
};

HRESULT graphics_device_create( struct compositor *compositor, IUnknown *device, ICompositionGraphicsDevice **out )
{
    struct graphics_device *impl;
    HRESULT hr;

    if (FAILED(hr = comp_object_create( sizeof(*impl), compositor, &graphics_device_class, (void **)&impl ))) return hr;
    impl->ICompositionGraphicsDevice_iface.lpVtbl = &graphics_device_vtbl;
    impl->ICompositionGraphicsDeviceInterop_iface.lpVtbl = &device_interop_vtbl;
    if (FAILED(hr = device_interop_SetRenderingDevice( &impl->ICompositionGraphicsDeviceInterop_iface, device )))
    {
        comp_object_release( &impl->obj );
        return hr;
    }
    *out = &impl->ICompositionGraphicsDevice_iface;
    return S_OK;
}
