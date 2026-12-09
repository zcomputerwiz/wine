/* Windows.UI.Composition: a minimal system compositor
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

#define WIDL_using_Windows_Foundation_Numerics
#define WIDL_using_Windows_Graphics_Effects
#define WIDL_using_Windows_UI_Composition
#include "private.h"
#include "windows.ui.composition.h"

#include "d3d11.h"
#include "d2d1_1.h"
#include "dcommon.h"
#include "dcompanimation.h"
#include "dcomptypes.h"
#include "initguid.h"   /* the interface ids of dcomp.h (only those: its imports come first) are in no import library */
#include "dcomp.h"

#include "composition_private.h"
#include "wine/dcomp_shared.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/*
 * What the Windows App SDK asks of the system compositor for the backdrop of a popup (Notepad's menu flyouts, measured at
 * the interface boundary on Windows 10 19045 and Windows 11 26300, tests/uwp/alpc/compositor-target-probe.cpp):
 *
 *   a colour brush (CreateColorBrushWithColor) and a sprite visual (CreateSpriteVisual, RelativeSizeAdjustment (1,1), Brush),
 *   and a target made from a DirectComposition shared visual handle of the lifted compositor (the private interface below,
 *   slot 8, as on Windows 10), whose root the visual becomes (slot 4 of the target's private interface).
 *
 * Such a target is a portal of dcomp: what it shows appears inside the visual that the lifted compositor opened from the same
 * handle. Here it is opened as a dcomp target on a device of the compositor's own, and a solid colour root is shown as a one
 * pixel surface scaled to cover the portal visual, which clips it (the system side does not know the visual's size).
 */

/* the one-pixel colour surface scaled to cover a portal visual of up to 4096x4096 (popups are smaller) */
static const D2D_MATRIX_3X2_F cover_matrix = { { { 4096.0f, 0.0f, 0.0f, 4096.0f, 0.0f, 0.0f } } };

struct compositor
{
    ICompositor ICompositor_iface;
    ICompositor3 ICompositor3_iface;
    IClosable IClosable_iface;
    IWineCompositorSharedTargetFactory IWineCompositorSharedTargetFactory_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    ID3D11Device *d3d_device;
    IDCompositionDesktopDevice *dcomp_device;
    BOOL closed;
};

struct color_brush
{
    ICompositionColorBrush ICompositionColorBrush_iface;
    ICompositionBrush ICompositionBrush_iface;
    ICompositionObject ICompositionObject_iface;
    IClosable IClosable_iface;
    LONG ref;

    struct compositor *compositor;
    Color color;
};

struct visual_target;

struct sprite_visual
{
    ISpriteVisual ISpriteVisual_iface;
    IContainerVisual IContainerVisual_iface;
    IVisual IVisual_iface;
    IVisual2 IVisual2_iface;
    ICompositionObject ICompositionObject_iface;
    IClosable IClosable_iface;
    LONG ref;

    struct compositor *compositor;
    struct color_brush *brush;          /* a reference, or NULL */
    ICompositionBrush *other_brush;     /* a brush of another kind (a reference), not shown */
    struct visual_target *target;       /* the target whose root it is, no reference (cleared by the target) */

    Vector2 anchor_point, size, relative_size;
    Vector3 center_point, offset, rotation_axis, scale, relative_offset;
    Quaternion orientation;
    Matrix4x4 transform;
    CompositionBackfaceVisibility backface_visibility;
    CompositionBorderMode border_mode;
    CompositionCompositeMode composite_mode;
    ICompositionClip *clip;
    IVisual *parent_for_transform;
    boolean is_visible;
    FLOAT opacity, rotation_angle;
};

struct visual_target
{
    ICompositionTarget ICompositionTarget_iface;
    ICompositionObject ICompositionObject_iface;
    IClosable IClosable_iface;
    IWineCompositorSharedTarget IWineCompositorSharedTarget_iface;
    LONG ref;

    struct compositor *compositor;
    IDCompositionTarget *dcomp_target;
    IDCompositionVisual2 *dcomp_visual;
    IDCompositionSurface *dcomp_surface;
    struct sprite_visual *root;          /* a reference, or NULL */
    IVisual *other_root;                 /* a root of another kind (a reference), not shown */
    DWORD shown_color;                   /* premultiplied BGRA of the surface, 0 for none */
};

static HRESULT get_class_name( const WCHAR *name, HSTRING *out )
{
    if (!out) return E_POINTER;
    return WindowsCreateString( name, wcslen( name ), out );
}

static HRESULT empty_iids( ULONG *count, IID **iids )
{
    *count = 0;
    *iids = NULL;
    return S_OK;
}

static const char *debugstr_color( Color c )
{
    return wine_dbg_sprintf( "#%02x%02x%02x%02x", c.A, c.R, c.G, c.B );
}

/*
 * the compositor's dcomp device (under the compositor's lock)
 */

/* Makes the compositor's devices on first use. They are created without the compositor's lock (device creation and the
 * dcomp load take the loader lock); a racing caller's pair is dropped if another one was installed first. */
static HRESULT compositor_ensure_devices( struct compositor *compositor )
{
    static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT (WINAPI *create_device)( IUnknown *rendering_device, REFIID iid, void **device );
    IDCompositionDesktopDevice *dcomp_device = NULL;
    ID3D11Device *d3d_device = NULL;
    BOOL ready, closed;
    HRESULT hr;

    EnterCriticalSection( &compositor->cs );
    ready = !!compositor->dcomp_device;
    closed = compositor->closed;
    LeaveCriticalSection( &compositor->cs );
    if (closed) return RO_E_CLOSED;
    if (ready) return S_OK;

    if (FAILED(hr = D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                       ARRAY_SIZE(levels), D3D11_SDK_VERSION, &d3d_device, NULL, NULL ))
            && FAILED(hr = D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_WARP, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                              ARRAY_SIZE(levels), D3D11_SDK_VERSION, &d3d_device, NULL, NULL )))
    {
        ERR( "no Direct3D 11 device, hr %#lx\n", hr );
        return hr;
    }
    /* dcomp has no import library */
    if (!(create_device = (void *)GetProcAddress( LoadLibraryW( L"dcomp.dll" ), "DCompositionCreateDevice3" )))
    {
        ERR( "no DCompositionCreateDevice3\n" );
        ID3D11Device_Release( d3d_device );
        return E_NOTIMPL;
    }
    if (FAILED(hr = create_device( (IUnknown *)d3d_device, &IID_IDCompositionDesktopDevice, (void **)&dcomp_device )))
    {
        ERR( "no DirectComposition device, hr %#lx\n", hr );
        ID3D11Device_Release( d3d_device );
        return hr;
    }

    EnterCriticalSection( &compositor->cs );
    if (!compositor->dcomp_device)
    {
        compositor->d3d_device = d3d_device;
        compositor->dcomp_device = dcomp_device;
        d3d_device = NULL;
        dcomp_device = NULL;
    }
    LeaveCriticalSection( &compositor->cs );
    if (dcomp_device) IDCompositionDesktopDevice_Release( dcomp_device );
    if (d3d_device) ID3D11Device_Release( d3d_device );
    return S_OK;
}

/* the private OpenSharedObject of dcomp (include/wine/dcomp_shared.h) opens the shared visual handle as a portal target */
static HRESULT dcomp_open_shared_target( IDCompositionDesktopDevice *device, HANDLE handle, IDCompositionTarget **target )
{
    return wine_dcomp_open_shared_object( device )( device, handle, &IID_IDCompositionTarget, (void **)target );
}

/*
 * what a target shows (under the compositor's lock)
 */

static DWORD target_wanted_color( struct visual_target *target )
{
    struct sprite_visual *root = target->root;
    Color c;
    DWORD a;

    if (!root || !root->is_visible || !root->brush) return 0;
    /* an empty root shows nothing; only X is looked at, the root covers the whole portal visual anyway */
    if (root->relative_size.X <= 0.0f && root->size.X <= 0.0f) return 0;
    c = root->brush->color;
    a = (DWORD)(c.A * root->opacity + 0.5f);
    if (a > 255) a = 255;
    if (!a) return 0;
    /* premultiplied B8G8R8A8 */
    return a << 24 | (c.R * a / 255) << 16 | (c.G * a / 255) << 8 | (c.B * a / 255);
}

static HRESULT target_fill_surface( struct visual_target *target, DWORD color )
{
    struct compositor *compositor = target->compositor;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *texture;
    D3D11_BOX box;
    POINT offset;
    HRESULT hr;

    if (!target->dcomp_surface
            && FAILED(hr = IDCompositionDesktopDevice_CreateSurface( compositor->dcomp_device, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                                                      DXGI_ALPHA_MODE_PREMULTIPLIED, &target->dcomp_surface )))
        return hr;
    if (FAILED(hr = IDCompositionSurface_BeginDraw( target->dcomp_surface, NULL, &IID_ID3D11Texture2D, (void **)&texture,
                                                    &offset )))
        return hr;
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
    return IDCompositionSurface_EndDraw( target->dcomp_surface );
}

static void target_update( struct visual_target *target )
{
    struct compositor *compositor = target->compositor;
    DWORD color;
    HRESULT hr;

    if (!target->dcomp_target || compositor->closed) return;
    color = target_wanted_color( target );
    if (color == target->shown_color) return;
    TRACE( "target %p: colour %#lx -> %#lx\n", target, target->shown_color, color );

    if (color)
    {
        if (!target->dcomp_visual)
        {
            if (FAILED(hr = IDCompositionDesktopDevice_CreateVisual( compositor->dcomp_device, &target->dcomp_visual ))) goto failed;
            IDCompositionVisual2_SetTransform( target->dcomp_visual, &cover_matrix );
            IDCompositionVisual2_SetBitmapInterpolationMode( target->dcomp_visual,
                                                             DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR );
        }
        if (FAILED(hr = target_fill_surface( target, color ))) goto failed;
        IDCompositionVisual2_SetContent( target->dcomp_visual, (IUnknown *)target->dcomp_surface );
        hr = IDCompositionTarget_SetRoot( target->dcomp_target, (IDCompositionVisual *)target->dcomp_visual );
    }
    else hr = IDCompositionTarget_SetRoot( target->dcomp_target, NULL );
    if (FAILED(hr)) goto failed;
    if (FAILED(hr = IDCompositionDesktopDevice_Commit( compositor->dcomp_device ))) goto failed;
    target->shown_color = color;
    return;

failed:
    ERR( "target %p: could not show colour %#lx, hr %#lx\n", target, color, hr );
}

/*
 * ICompositionObject, shared by the objects made by a compositor
 */

static HRESULT object_get_Compositor( struct compositor *compositor, ICompositor **value )
{
    if (!value) return E_POINTER;
    *value = &compositor->ICompositor_iface;
    ICompositor_AddRef( *value );
    return S_OK;
}

#define DEFINE_COMPOSITION_OBJECT( pfx, impl_type, base_iface )                                     \
    DEFINE_IINSPECTABLE_( pfx, ICompositionObject, impl_type, pfx##_impl_from, ICompositionObject_iface, \
                          &impl->base_iface )                                                       \
    static HRESULT WINAPI pfx##_get_Compositor( ICompositionObject *iface, ICompositor **value )     \
    {                                                                                               \
        return object_get_Compositor( pfx##_impl_from( iface )->compositor, value );                \
    }                                                                                               \
    static HRESULT WINAPI pfx##_get_Dispatcher( ICompositionObject *iface, ICoreDispatcher **value ) \
    {                                                                                               \
        FIXME( "iface %p, value %p stub!\n", iface, value );                                       \
        if (!value) return E_POINTER;                                                               \
        *value = NULL;                                                                              \
        return S_OK;                                                                                \
    }                                                                                               \
    static HRESULT WINAPI pfx##_get_Properties( ICompositionObject *iface, ICompositionPropertySet **value ) \
    {                                                                                               \
        FIXME( "iface %p, value %p stub!\n", iface, value );                                       \
        return E_NOTIMPL;                                                                           \
    }                                                                                               \
    static HRESULT WINAPI pfx##_StartAnimation( ICompositionObject *iface, HSTRING name, ICompositionAnimation *animation ) \
    {                                                                                               \
        FIXME( "iface %p, name %s, animation %p stub!\n", iface, debugstr_hstring( name ), animation ); \
        return E_NOTIMPL;                                                                           \
    }                                                                                               \
    static HRESULT WINAPI pfx##_StopAnimation( ICompositionObject *iface, HSTRING name )            \
    {                                                                                               \
        FIXME( "iface %p, name %s stub!\n", iface, debugstr_hstring( name ) );                     \
        return E_NOTIMPL;                                                                           \
    }                                                                                               \
    static const ICompositionObjectVtbl pfx##_vtbl =                                                \
    {                                                                                               \
        pfx##_QueryInterface, pfx##_AddRef, pfx##_Release,                                          \
        pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel,                              \
        pfx##_get_Compositor, pfx##_get_Dispatcher, pfx##_get_Properties,                           \
        pfx##_StartAnimation, pfx##_StopAnimation,                                                  \
    };

#define DEFINE_CLOSABLE( pfx, impl_type, base_iface, close_fn )                                     \
    DEFINE_IINSPECTABLE_( pfx, IClosable, impl_type, pfx##_impl_from, IClosable_iface, &impl->base_iface ) \
    static HRESULT WINAPI pfx##_Close( IClosable *iface )                                           \
    {                                                                                               \
        close_fn( pfx##_impl_from( iface ) );                                                       \
        return S_OK;                                                                                \
    }                                                                                               \
    static const IClosableVtbl pfx##_vtbl =                                                         \
    {                                                                                               \
        pfx##_QueryInterface, pfx##_AddRef, pfx##_Release,                                          \
        pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel,                              \
        pfx##_Close,                                                                                \
    };

/*
 * CompositionColorBrush
 */

static inline struct color_brush *impl_from_ICompositionColorBrush( ICompositionColorBrush *iface )
{
    return CONTAINING_RECORD( iface, struct color_brush, ICompositionColorBrush_iface );
}

static void color_brush_close( struct color_brush *brush )
{
    TRACE( "brush %p\n", brush );
}

static HRESULT WINAPI color_brush_QueryInterface( ICompositionColorBrush *iface, REFIID iid, void **out )
{
    struct color_brush *impl = impl_from_ICompositionColorBrush( iface );

    TRACE( "iface %p, iid %s, out %p\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICompositionColorBrush ))
        *out = &impl->ICompositionColorBrush_iface;
    else if (IsEqualGUID( iid, &IID_ICompositionBrush ))
        *out = &impl->ICompositionBrush_iface;
    else if (IsEqualGUID( iid, &IID_ICompositionObject ))
        *out = &impl->ICompositionObject_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI color_brush_AddRef( ICompositionColorBrush *iface )
{
    struct color_brush *impl = impl_from_ICompositionColorBrush( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI color_brush_Release( ICompositionColorBrush *iface )
{
    struct color_brush *impl = impl_from_ICompositionColorBrush( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        ICompositor_Release( &impl->compositor->ICompositor_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI color_brush_GetIids( ICompositionColorBrush *iface, ULONG *count, IID **iids )
{
    return empty_iids( count, iids );
}

static HRESULT WINAPI color_brush_GetRuntimeClassName( ICompositionColorBrush *iface, HSTRING *name )
{
    return get_class_name( L"Windows.UI.Composition.CompositionColorBrush", name );
}

static HRESULT WINAPI color_brush_GetTrustLevel( ICompositionColorBrush *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI color_brush_get_Color( ICompositionColorBrush *iface, Color *value )
{
    struct color_brush *impl = impl_from_ICompositionColorBrush( iface );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->compositor->cs );
    *value = impl->color;
    LeaveCriticalSection( &impl->compositor->cs );
    return S_OK;
}

static HRESULT WINAPI color_brush_put_Color( ICompositionColorBrush *iface, Color value )
{
    struct color_brush *impl = impl_from_ICompositionColorBrush( iface );
    TRACE( "iface %p, value %s\n", iface, debugstr_color( value ) );
    EnterCriticalSection( &impl->compositor->cs );
    impl->color = value;
    LeaveCriticalSection( &impl->compositor->cs );
    /* a target shows the colour its root's brush had when the root or the brush was set (a later change is not shown) */
    return S_OK;
}

static const ICompositionColorBrushVtbl color_brush_vtbl =
{
    color_brush_QueryInterface,
    color_brush_AddRef,
    color_brush_Release,
    color_brush_GetIids,
    color_brush_GetRuntimeClassName,
    color_brush_GetTrustLevel,
    color_brush_get_Color,
    color_brush_put_Color,
};

DEFINE_IINSPECTABLE( color_brush_brush, ICompositionBrush, struct color_brush, ICompositionColorBrush_iface )

static const ICompositionBrushVtbl color_brush_brush_vtbl =
{
    color_brush_brush_QueryInterface, color_brush_brush_AddRef, color_brush_brush_Release,
    color_brush_brush_GetIids, color_brush_brush_GetRuntimeClassName, color_brush_brush_GetTrustLevel,
};

DEFINE_COMPOSITION_OBJECT( color_brush_object, struct color_brush, ICompositionColorBrush_iface )
DEFINE_CLOSABLE( color_brush_closable, struct color_brush, ICompositionColorBrush_iface, color_brush_close )

/* a colour brush of this compositor; a brush of another kind or of another compositor is kept and not shown (it would be
 * shown with that compositor's device, outside this compositor's lock) */
static struct color_brush *color_brush_from_brush( ICompositionBrush *brush, struct compositor *compositor )
{
    struct color_brush *impl;

    if (!brush || brush->lpVtbl != &color_brush_brush_vtbl) return NULL;
    impl = impl_from_ICompositionBrush( brush );
    return impl->compositor == compositor ? impl : NULL;
}

static HRESULT color_brush_create( struct compositor *compositor, Color color, ICompositionColorBrush **out )
{
    struct color_brush *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ICompositionColorBrush_iface.lpVtbl = &color_brush_vtbl;
    impl->ICompositionBrush_iface.lpVtbl = &color_brush_brush_vtbl;
    impl->ICompositionObject_iface.lpVtbl = &color_brush_object_vtbl;
    impl->IClosable_iface.lpVtbl = &color_brush_closable_vtbl;
    impl->ref = 1;
    impl->compositor = compositor;
    ICompositor_AddRef( &compositor->ICompositor_iface );
    impl->color = color;
    *out = &impl->ICompositionColorBrush_iface;
    TRACE( "brush %p, colour %s\n", impl, debugstr_color( color ) );
    return S_OK;
}

/*
 * SpriteVisual
 */

static inline struct sprite_visual *impl_from_ISpriteVisual( ISpriteVisual *iface )
{
    return CONTAINING_RECORD( iface, struct sprite_visual, ISpriteVisual_iface );
}

static void sprite_changed( struct sprite_visual *sprite )
{
    if (sprite->target) target_update( sprite->target );
}

static void sprite_close( struct sprite_visual *sprite )
{
    TRACE( "visual %p\n", sprite );
}

static HRESULT WINAPI sprite_QueryInterface( ISpriteVisual *iface, REFIID iid, void **out )
{
    struct sprite_visual *impl = impl_from_ISpriteVisual( iface );

    TRACE( "iface %p, iid %s, out %p\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ISpriteVisual ))
        *out = &impl->ISpriteVisual_iface;
    else if (IsEqualGUID( iid, &IID_IContainerVisual ))
        *out = &impl->IContainerVisual_iface;
    else if (IsEqualGUID( iid, &IID_IVisual ))
        *out = &impl->IVisual_iface;
    else if (IsEqualGUID( iid, &IID_IVisual2 ))
        *out = &impl->IVisual2_iface;
    else if (IsEqualGUID( iid, &IID_ICompositionObject ))
        *out = &impl->ICompositionObject_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI sprite_AddRef( ISpriteVisual *iface )
{
    struct sprite_visual *impl = impl_from_ISpriteVisual( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI sprite_Release( ISpriteVisual *iface )
{
    struct sprite_visual *impl = impl_from_ISpriteVisual( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        /* a target holds a reference to its root, so no target points here any more */
        if (impl->brush) ICompositionColorBrush_Release( &impl->brush->ICompositionColorBrush_iface );
        if (impl->other_brush) ICompositionBrush_Release( impl->other_brush );
        if (impl->clip) ICompositionClip_Release( impl->clip );
        if (impl->parent_for_transform) IVisual_Release( impl->parent_for_transform );
        ICompositor_Release( &impl->compositor->ICompositor_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI sprite_GetIids( ISpriteVisual *iface, ULONG *count, IID **iids )
{
    return empty_iids( count, iids );
}

static HRESULT WINAPI sprite_GetRuntimeClassName( ISpriteVisual *iface, HSTRING *name )
{
    return get_class_name( L"Windows.UI.Composition.SpriteVisual", name );
}

static HRESULT WINAPI sprite_GetTrustLevel( ISpriteVisual *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI sprite_get_Brush( ISpriteVisual *iface, ICompositionBrush **value )
{
    struct sprite_visual *impl = impl_from_ISpriteVisual( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->compositor->cs );
    if (impl->brush) *value = &impl->brush->ICompositionBrush_iface;
    else *value = impl->other_brush;
    if (*value) ICompositionBrush_AddRef( *value );
    LeaveCriticalSection( &impl->compositor->cs );
    return S_OK;
}

static HRESULT WINAPI sprite_put_Brush( ISpriteVisual *iface, ICompositionBrush *value )
{
    struct sprite_visual *impl = impl_from_ISpriteVisual( iface );
    struct color_brush *brush = color_brush_from_brush( value, impl->compositor ), *old_brush;
    ICompositionBrush *old_other;

    TRACE( "iface %p, value %p\n", iface, value );

    if (value && !brush) FIXME( "brush %p is not a colour brush of this compositor, it is not shown\n", value );
    /* a brush of another kind may be another compositor's: its AddRef and Release run outside the lock */
    if (value) ICompositionBrush_AddRef( value );
    EnterCriticalSection( &impl->compositor->cs );
    old_brush = impl->brush;
    old_other = impl->other_brush;
    impl->brush = brush;
    impl->other_brush = brush ? NULL : value;
    sprite_changed( impl );
    LeaveCriticalSection( &impl->compositor->cs );
    if (old_brush) ICompositionColorBrush_Release( &old_brush->ICompositionColorBrush_iface );
    if (old_other) ICompositionBrush_Release( old_other );
    return S_OK;
}

static const ISpriteVisualVtbl sprite_vtbl =
{
    sprite_QueryInterface,
    sprite_AddRef,
    sprite_Release,
    sprite_GetIids,
    sprite_GetRuntimeClassName,
    sprite_GetTrustLevel,
    sprite_get_Brush,
    sprite_put_Brush,
};

DEFINE_IINSPECTABLE( sprite_container, IContainerVisual, struct sprite_visual, ISpriteVisual_iface )

static HRESULT WINAPI sprite_container_get_Children( IContainerVisual *iface, IVisualCollection **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static const IContainerVisualVtbl sprite_container_vtbl =
{
    sprite_container_QueryInterface, sprite_container_AddRef, sprite_container_Release,
    sprite_container_GetIids, sprite_container_GetRuntimeClassName, sprite_container_GetTrustLevel,
    sprite_container_get_Children,
};

DEFINE_IINSPECTABLE( sprite_visual, IVisual, struct sprite_visual, ISpriteVisual_iface )

/* a stored property of a visual; changed is called with the compositor's lock held */
#define DEFINE_VISUAL_PROPERTY( iface_type, pfx, name, type, field, changed )               \
    static HRESULT WINAPI pfx##_get_##name( iface_type *iface, type *value )                    \
    {                                                                                           \
        struct sprite_visual *impl = impl_from_##iface_type( iface );                           \
        if (!value) return E_POINTER;                                                           \
        EnterCriticalSection( &impl->compositor->cs );                                          \
        *value = impl->field;                                                                   \
        LeaveCriticalSection( &impl->compositor->cs );                                          \
        return S_OK;                                                                            \
    }                                                                                           \
    static HRESULT WINAPI pfx##_put_##name( iface_type *iface, type value )                     \
    {                                                                                           \
        struct sprite_visual *impl = impl_from_##iface_type( iface );                           \
        TRACE( "iface %p\n", iface );                                                           \
        EnterCriticalSection( &impl->compositor->cs );                                          \
        impl->field = value;                                                                    \
        if (changed) sprite_changed( impl );                                                    \
        LeaveCriticalSection( &impl->compositor->cs );                                          \
        return S_OK;                                                                            \
    }

DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, AnchorPoint, Vector2, anchor_point, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, BackfaceVisibility, CompositionBackfaceVisibility, backface_visibility, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, BorderMode, CompositionBorderMode, border_mode, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, CenterPoint, Vector3, center_point, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, CompositeMode, CompositionCompositeMode, composite_mode, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, IsVisible, boolean, is_visible, TRUE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, Offset, Vector3, offset, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, Opacity, FLOAT, opacity, TRUE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, Orientation, Quaternion, orientation, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, RotationAngle, FLOAT, rotation_angle, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, RotationAxis, Vector3, rotation_axis, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, Scale, Vector3, scale, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, Size, Vector2, size, TRUE )
DEFINE_VISUAL_PROPERTY( IVisual, sprite_visual, TransformMatrix, Matrix4x4, transform, FALSE )

static HRESULT WINAPI sprite_visual_get_RotationAngleInDegrees( IVisual *iface, FLOAT *value )
{
    struct sprite_visual *impl = impl_from_IVisual( iface );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->compositor->cs );
    *value = impl->rotation_angle * 180.0f / 3.14159265358979f;
    LeaveCriticalSection( &impl->compositor->cs );
    return S_OK;
}

static HRESULT WINAPI sprite_visual_put_RotationAngleInDegrees( IVisual *iface, FLOAT value )
{
    struct sprite_visual *impl = impl_from_IVisual( iface );
    EnterCriticalSection( &impl->compositor->cs );
    impl->rotation_angle = value * 3.14159265358979f / 180.0f;
    LeaveCriticalSection( &impl->compositor->cs );
    return S_OK;
}

static HRESULT WINAPI sprite_visual_get_Clip( IVisual *iface, ICompositionClip **value )
{
    struct sprite_visual *impl = impl_from_IVisual( iface );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->compositor->cs );
    if ((*value = impl->clip)) ICompositionClip_AddRef( *value );
    LeaveCriticalSection( &impl->compositor->cs );
    return S_OK;
}

static HRESULT WINAPI sprite_visual_put_Clip( IVisual *iface, ICompositionClip *value )
{
    struct sprite_visual *impl = impl_from_IVisual( iface );
    ICompositionClip *old;

    if (value) FIXME( "iface %p, clip %p is kept but not applied\n", iface, value );
    if (value) ICompositionClip_AddRef( value );   /* another compositor's object: outside the lock */
    EnterCriticalSection( &impl->compositor->cs );
    old = impl->clip;
    impl->clip = value;
    LeaveCriticalSection( &impl->compositor->cs );
    if (old) ICompositionClip_Release( old );
    return S_OK;
}

static HRESULT WINAPI sprite_visual_get_Parent( IVisual *iface, IContainerVisual **value )
{
    if (!value) return E_POINTER;
    *value = NULL;   /* the visuals here have no parent: a sprite visual is a target's root or nothing */
    return S_OK;
}

static const IVisualVtbl sprite_visual_vtbl =
{
    sprite_visual_QueryInterface, sprite_visual_AddRef, sprite_visual_Release,
    sprite_visual_GetIids, sprite_visual_GetRuntimeClassName, sprite_visual_GetTrustLevel,
    sprite_visual_get_AnchorPoint, sprite_visual_put_AnchorPoint,
    sprite_visual_get_BackfaceVisibility, sprite_visual_put_BackfaceVisibility,
    sprite_visual_get_BorderMode, sprite_visual_put_BorderMode,
    sprite_visual_get_CenterPoint, sprite_visual_put_CenterPoint,
    sprite_visual_get_Clip, sprite_visual_put_Clip,
    sprite_visual_get_CompositeMode, sprite_visual_put_CompositeMode,
    sprite_visual_get_IsVisible, sprite_visual_put_IsVisible,
    sprite_visual_get_Offset, sprite_visual_put_Offset,
    sprite_visual_get_Opacity, sprite_visual_put_Opacity,
    sprite_visual_get_Orientation, sprite_visual_put_Orientation,
    sprite_visual_get_Parent,
    sprite_visual_get_RotationAngle, sprite_visual_put_RotationAngle,
    sprite_visual_get_RotationAngleInDegrees, sprite_visual_put_RotationAngleInDegrees,
    sprite_visual_get_RotationAxis, sprite_visual_put_RotationAxis,
    sprite_visual_get_Scale, sprite_visual_put_Scale,
    sprite_visual_get_Size, sprite_visual_put_Size,
    sprite_visual_get_TransformMatrix, sprite_visual_put_TransformMatrix,
};

DEFINE_IINSPECTABLE( sprite_visual2, IVisual2, struct sprite_visual, ISpriteVisual_iface )

DEFINE_VISUAL_PROPERTY( IVisual2, sprite_visual2, RelativeOffsetAdjustment, Vector3, relative_offset, FALSE )
DEFINE_VISUAL_PROPERTY( IVisual2, sprite_visual2, RelativeSizeAdjustment, Vector2, relative_size, TRUE )

static HRESULT WINAPI sprite_visual2_get_ParentForTransform( IVisual2 *iface, IVisual **value )
{
    struct sprite_visual *impl = impl_from_IVisual2( iface );
    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->compositor->cs );
    if ((*value = impl->parent_for_transform)) IVisual_AddRef( *value );
    LeaveCriticalSection( &impl->compositor->cs );
    return S_OK;
}

static HRESULT WINAPI sprite_visual2_put_ParentForTransform( IVisual2 *iface, IVisual *value )
{
    struct sprite_visual *impl = impl_from_IVisual2( iface );
    IVisual *old;

    if (value) IVisual_AddRef( value );   /* another compositor's object: outside the lock */
    EnterCriticalSection( &impl->compositor->cs );
    old = impl->parent_for_transform;
    impl->parent_for_transform = value;
    LeaveCriticalSection( &impl->compositor->cs );
    if (old) IVisual_Release( old );
    return S_OK;
}

static const IVisual2Vtbl sprite_visual2_vtbl =
{
    sprite_visual2_QueryInterface, sprite_visual2_AddRef, sprite_visual2_Release,
    sprite_visual2_GetIids, sprite_visual2_GetRuntimeClassName, sprite_visual2_GetTrustLevel,
    sprite_visual2_get_ParentForTransform, sprite_visual2_put_ParentForTransform,
    sprite_visual2_get_RelativeOffsetAdjustment, sprite_visual2_put_RelativeOffsetAdjustment,
    sprite_visual2_get_RelativeSizeAdjustment, sprite_visual2_put_RelativeSizeAdjustment,
};

DEFINE_COMPOSITION_OBJECT( sprite_object, struct sprite_visual, ISpriteVisual_iface )
DEFINE_CLOSABLE( sprite_closable, struct sprite_visual, ISpriteVisual_iface, sprite_close )

/* a sprite visual of this compositor, with a reference; called without the compositor's lock (it queries the caller's object,
 * which may be another compositor's) */
static struct sprite_visual *sprite_from_unknown( IUnknown *unknown, struct compositor *compositor, BOOL *foreign )
{
    ISpriteVisual *sprite;
    struct sprite_visual *impl;

    *foreign = FALSE;
    if (!unknown || FAILED(IUnknown_QueryInterface( unknown, &IID_ISpriteVisual, (void **)&sprite ))) return NULL;
    if (sprite->lpVtbl == &sprite_vtbl && impl_from_ISpriteVisual( sprite )->compositor == compositor)
        return impl_from_ISpriteVisual( sprite );
    /* a sprite visual of another of our compositors */
    *foreign = sprite->lpVtbl == &sprite_vtbl;
    impl = NULL;
    ISpriteVisual_Release( sprite );
    return impl;
}

static HRESULT sprite_create( struct compositor *compositor, ISpriteVisual **out )
{
    static const Matrix4x4 identity = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    static const Quaternion no_rotation = { 0, 0, 0, 1 };
    struct sprite_visual *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ISpriteVisual_iface.lpVtbl = &sprite_vtbl;
    impl->IContainerVisual_iface.lpVtbl = &sprite_container_vtbl;
    impl->IVisual_iface.lpVtbl = &sprite_visual_vtbl;
    impl->IVisual2_iface.lpVtbl = &sprite_visual2_vtbl;
    impl->ICompositionObject_iface.lpVtbl = &sprite_object_vtbl;
    impl->IClosable_iface.lpVtbl = &sprite_closable_vtbl;
    impl->ref = 1;
    impl->compositor = compositor;
    ICompositor_AddRef( &compositor->ICompositor_iface );
    impl->is_visible = TRUE;
    impl->opacity = 1.0f;
    impl->scale.X = impl->scale.Y = impl->scale.Z = 1.0f;
    impl->rotation_axis.Z = 1.0f;
    impl->orientation = no_rotation;
    impl->transform = identity;
    *out = &impl->ISpriteVisual_iface;
    TRACE( "visual %p\n", impl );
    return S_OK;
}

/*
 * the target of a shared visual handle
 */

static inline struct visual_target *impl_from_ICompositionTarget( ICompositionTarget *iface )
{
    return CONTAINING_RECORD( iface, struct visual_target, ICompositionTarget_iface );
}

/* Sets the root; a sprite visual of another compositor is refused with E_ACCESSDENIED, as Windows 10 does (other kinds of
 * visuals are kept and not shown). The caller's object is classified (and, if it is not a sprite visual of this compositor, queried) before the
 * compositor's lock is taken, and the old roots are released after it is left: a root of another kind may be another
 * compositor's object, whose QueryInterface or Release may take that compositor's lock. A sprite visual is the root of one
 * target: setting it as the root of another one moves its changes there (Windows refuses a visual that has a parent; not
 * measured for targets). */
static HRESULT target_set_root( struct visual_target *target, IUnknown *root )
{
    struct compositor *compositor = target->compositor;
    struct sprite_visual *sprite, *old_sprite;
    IVisual *other = NULL, *old_other;
    BOOL foreign;

    sprite = sprite_from_unknown( root, compositor, &foreign );
    /* Windows 10 refuses a visual of another compositor (measured with a sprite visual) */
    if (foreign)
    {
        WARN( "root %p belongs to another compositor\n", root );
        return E_ACCESSDENIED;
    }
    if (root && !sprite)
    {
        FIXME( "root %p is not a sprite visual of this compositor, it is not shown\n", root );
        IUnknown_QueryInterface( root, &IID_IVisual, (void **)&other );
    }
    EnterCriticalSection( &compositor->cs );
    old_sprite = target->root;
    old_other = target->other_root;
    if (old_sprite && old_sprite->target == target) old_sprite->target = NULL;
    target->root = sprite;
    target->other_root = other;
    if (sprite) sprite->target = target;
    target_update( target );
    LeaveCriticalSection( &compositor->cs );
    if (old_sprite) ISpriteVisual_Release( &old_sprite->ISpriteVisual_iface );
    if (old_other) IVisual_Release( old_other );
    return S_OK;
}

static void target_close( struct visual_target *target )
{
    struct compositor *compositor = target->compositor;
    IDCompositionVisual2 *visual;
    IDCompositionSurface *surface;
    IDCompositionTarget *dcomp_target;

    TRACE( "target %p\n", target );
    target_set_root( target, NULL );
    EnterCriticalSection( &compositor->cs );
    visual = target->dcomp_visual;
    surface = target->dcomp_surface;
    dcomp_target = target->dcomp_target;
    target->dcomp_visual = NULL;
    target->dcomp_surface = NULL;
    target->dcomp_target = NULL;
    LeaveCriticalSection( &compositor->cs );
    if (visual) IDCompositionVisual2_Release( visual );
    if (surface) IDCompositionSurface_Release( surface );
    if (dcomp_target) IDCompositionTarget_Release( dcomp_target );
}

static HRESULT WINAPI target_QueryInterface( ICompositionTarget *iface, REFIID iid, void **out )
{
    struct visual_target *impl = impl_from_ICompositionTarget( iface );

    TRACE( "iface %p, iid %s, out %p\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICompositionTarget ))
        *out = &impl->ICompositionTarget_iface;
    else if (IsEqualGUID( iid, &IID_ICompositionObject ))
        *out = &impl->ICompositionObject_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWineCompositorSharedTarget ))
        *out = &impl->IWineCompositorSharedTarget_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI target_AddRef( ICompositionTarget *iface )
{
    struct visual_target *impl = impl_from_ICompositionTarget( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI target_Release( ICompositionTarget *iface )
{
    struct visual_target *impl = impl_from_ICompositionTarget( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        target_close( impl );
        ICompositor_Release( &impl->compositor->ICompositor_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI target_GetIids( ICompositionTarget *iface, ULONG *count, IID **iids )
{
    return empty_iids( count, iids );
}

static HRESULT WINAPI target_GetRuntimeClassName( ICompositionTarget *iface, HSTRING *name )
{
    return get_class_name( L"Windows.UI.Composition.CompositionTarget", name );
}

static HRESULT WINAPI target_GetTrustLevel( ICompositionTarget *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI target_get_Root( ICompositionTarget *iface, IVisual **value )
{
    struct visual_target *impl = impl_from_ICompositionTarget( iface );

    if (!value) return E_POINTER;
    EnterCriticalSection( &impl->compositor->cs );
    if (impl->root) *value = &impl->root->IVisual_iface;
    else *value = impl->other_root;
    if (*value) IVisual_AddRef( *value );
    LeaveCriticalSection( &impl->compositor->cs );
    return S_OK;
}

static HRESULT WINAPI target_put_Root( ICompositionTarget *iface, IVisual *value )
{
    struct visual_target *impl = impl_from_ICompositionTarget( iface );

    TRACE( "iface %p, value %p\n", iface, value );
    return target_set_root( impl, (IUnknown *)value );
}

static const ICompositionTargetVtbl target_vtbl =
{
    target_QueryInterface,
    target_AddRef,
    target_Release,
    target_GetIids,
    target_GetRuntimeClassName,
    target_GetTrustLevel,
    target_get_Root,
    target_put_Root,
};

DEFINE_COMPOSITION_OBJECT( target_object, struct visual_target, ICompositionTarget_iface )
DEFINE_CLOSABLE( target_closable, struct visual_target, ICompositionTarget_iface, target_close )

static inline struct visual_target *impl_from_IWineCompositorSharedTarget( IWineCompositorSharedTarget *iface )
{
    return CONTAINING_RECORD( iface, struct visual_target, IWineCompositorSharedTarget_iface );
}

static HRESULT WINAPI shared_target_QueryInterface( IWineCompositorSharedTarget *iface, REFIID iid, void **out )
{
    struct visual_target *impl = impl_from_IWineCompositorSharedTarget( iface );
    return ICompositionTarget_QueryInterface( &impl->ICompositionTarget_iface, iid, out );
}

static ULONG WINAPI shared_target_AddRef( IWineCompositorSharedTarget *iface )
{
    struct visual_target *impl = impl_from_IWineCompositorSharedTarget( iface );
    return ICompositionTarget_AddRef( &impl->ICompositionTarget_iface );
}

static ULONG WINAPI shared_target_Release( IWineCompositorSharedTarget *iface )
{
    struct visual_target *impl = impl_from_IWineCompositorSharedTarget( iface );
    return ICompositionTarget_Release( &impl->ICompositionTarget_iface );
}

static HRESULT WINAPI shared_target_Unknown3( IWineCompositorSharedTarget *iface )
{
    FIXME( "iface %p: slot 3 is not known\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI shared_target_SetRoot( IWineCompositorSharedTarget *iface, IUnknown *visual )
{
    struct visual_target *impl = impl_from_IWineCompositorSharedTarget( iface );

    TRACE( "iface %p, visual %p\n", iface, visual );
    return target_set_root( impl, visual );
}

static const IWineCompositorSharedTargetVtbl shared_target_vtbl =
{
    shared_target_QueryInterface,
    shared_target_AddRef,
    shared_target_Release,
    shared_target_Unknown3,
    shared_target_SetRoot,
};

static HRESULT target_create( struct compositor *compositor, HANDLE handle, IWineCompositorSharedTarget **out )
{
    IDCompositionDesktopDevice *device;
    IDCompositionTarget *dcomp_target;
    struct visual_target *impl;
    HRESULT hr;

    if (SUCCEEDED(hr = compositor_ensure_devices( compositor )))
    {
        EnterCriticalSection( &compositor->cs );
        if (compositor->closed) hr = RO_E_CLOSED;
        else
        {
            device = compositor->dcomp_device;
            hr = dcomp_open_shared_target( device, handle, &dcomp_target );
        }
        LeaveCriticalSection( &compositor->cs );
    }
    if (FAILED(hr))
    {
        /* Windows fail-fasts for a handle that is not a shared visual handle (a window, a composition surface handle) */
        WARN( "handle %p is not a shared visual handle, hr %#lx\n", handle, hr );
        return hr;
    }

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        IDCompositionTarget_Release( dcomp_target );
        return E_OUTOFMEMORY;
    }
    impl->ICompositionTarget_iface.lpVtbl = &target_vtbl;
    impl->ICompositionObject_iface.lpVtbl = &target_object_vtbl;
    impl->IClosable_iface.lpVtbl = &target_closable_vtbl;
    impl->IWineCompositorSharedTarget_iface.lpVtbl = &shared_target_vtbl;
    impl->ref = 1;
    impl->compositor = compositor;
    ICompositor_AddRef( &compositor->ICompositor_iface );
    impl->dcomp_target = dcomp_target;
    *out = &impl->IWineCompositorSharedTarget_iface;
    TRACE( "target %p for handle %p\n", impl, handle );
    return S_OK;
}

/*
 * Compositor
 */

static inline struct compositor *impl_from_ICompositor( ICompositor *iface )
{
    return CONTAINING_RECORD( iface, struct compositor, ICompositor_iface );
}

static void compositor_close( struct compositor *compositor )
{
    TRACE( "compositor %p\n", compositor );
    EnterCriticalSection( &compositor->cs );
    compositor->closed = TRUE;
    LeaveCriticalSection( &compositor->cs );
}

static HRESULT WINAPI compositor_QueryInterface( ICompositor *iface, REFIID iid, void **out )
{
    struct compositor *impl = impl_from_ICompositor( iface );

    TRACE( "iface %p, iid %s, out %p\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICompositor ))
        *out = &impl->ICompositor_iface;
    else if (IsEqualGUID( iid, &IID_ICompositor3 ))
        *out = &impl->ICompositor3_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    else if (IsEqualGUID( iid, &IID_IWineCompositorSharedTargetFactory ))
        *out = &impl->IWineCompositorSharedTargetFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI compositor_AddRef( ICompositor *iface )
{
    struct compositor *impl = impl_from_ICompositor( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI compositor_Release( ICompositor *iface )
{
    struct compositor *impl = impl_from_ICompositor( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        if (impl->dcomp_device) IDCompositionDesktopDevice_Release( impl->dcomp_device );
        if (impl->d3d_device) ID3D11Device_Release( impl->d3d_device );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI compositor_GetIids( ICompositor *iface, ULONG *count, IID **iids )
{
    return empty_iids( count, iids );
}

static HRESULT WINAPI compositor_GetRuntimeClassName( ICompositor *iface, HSTRING *name )
{
    return get_class_name( L"Windows.UI.Composition.Compositor", name );
}

static HRESULT WINAPI compositor_GetTrustLevel( ICompositor *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

#define COMPOSITOR_STUB( name, ... )                                                     \
    static HRESULT WINAPI compositor_##name( ICompositor *iface, __VA_ARGS__ )           \
    {                                                                                    \
        FIXME( "iface %p stub!\n", iface );                                             \
        if (result) *result = NULL;                                                      \
        return E_NOTIMPL;                                                                \
    }

COMPOSITOR_STUB( CreateColorKeyFrameAnimation, IColorKeyFrameAnimation **result )
COMPOSITOR_STUB( CreateContainerVisual, IContainerVisual **result )
COMPOSITOR_STUB( CreateCubicBezierEasingFunction, Vector2 point1, Vector2 point2, ICubicBezierEasingFunction **result )
COMPOSITOR_STUB( CreateEffectFactory, IGraphicsEffect *effect, ICompositionEffectFactory **result )
COMPOSITOR_STUB( CreateEffectFactoryWithProperties, IGraphicsEffect *effect, IIterable_HSTRING *animatable,
                 ICompositionEffectFactory **result )
COMPOSITOR_STUB( CreateExpressionAnimation, IExpressionAnimation **result )
COMPOSITOR_STUB( CreateExpressionAnimationWithExpression, HSTRING expression, IExpressionAnimation **result )
COMPOSITOR_STUB( CreateInsetClip, IInsetClip **result )
COMPOSITOR_STUB( CreateInsetClipWithInsets, FLOAT left, FLOAT top, FLOAT right, FLOAT bottom, IInsetClip **result )
COMPOSITOR_STUB( CreateLinearEasingFunction, ILinearEasingFunction **result )
COMPOSITOR_STUB( CreatePropertySet, ICompositionPropertySet **result )
COMPOSITOR_STUB( CreateQuaternionKeyFrameAnimation, IQuaternionKeyFrameAnimation **result )
COMPOSITOR_STUB( CreateScalarKeyFrameAnimation, IScalarKeyFrameAnimation **result )
COMPOSITOR_STUB( CreateScopedBatch, CompositionBatchTypes type, ICompositionScopedBatch **result )
COMPOSITOR_STUB( CreateSurfaceBrush, ICompositionSurfaceBrush **result )
COMPOSITOR_STUB( CreateSurfaceBrushWithSurface, ICompositionSurface *surface, ICompositionSurfaceBrush **result )
COMPOSITOR_STUB( CreateTargetForCurrentView, ICompositionTarget **result )
COMPOSITOR_STUB( CreateVector2KeyFrameAnimation, IVector2KeyFrameAnimation **result )
COMPOSITOR_STUB( CreateVector3KeyFrameAnimation, IVector3KeyFrameAnimation **result )
COMPOSITOR_STUB( CreateVector4KeyFrameAnimation, IVector4KeyFrameAnimation **result )
COMPOSITOR_STUB( GetCommitBatch, CompositionBatchTypes type, ICompositionCommitBatch **result )

static HRESULT WINAPI compositor_CreateColorBrush( ICompositor *iface, ICompositionColorBrush **result )
{
    static const Color transparent = { 0 };
    return color_brush_create( impl_from_ICompositor( iface ), transparent, result );
}

static HRESULT WINAPI compositor_CreateColorBrushWithColor( ICompositor *iface, Color color, ICompositionColorBrush **result )
{
    return color_brush_create( impl_from_ICompositor( iface ), color, result );
}

static HRESULT WINAPI compositor_CreateSpriteVisual( ICompositor *iface, ISpriteVisual **result )
{
    return sprite_create( impl_from_ICompositor( iface ), result );
}

static const ICompositorVtbl compositor_vtbl =
{
    compositor_QueryInterface,
    compositor_AddRef,
    compositor_Release,
    compositor_GetIids,
    compositor_GetRuntimeClassName,
    compositor_GetTrustLevel,
    compositor_CreateColorKeyFrameAnimation,
    compositor_CreateColorBrush,
    compositor_CreateColorBrushWithColor,
    compositor_CreateContainerVisual,
    compositor_CreateCubicBezierEasingFunction,
    compositor_CreateEffectFactory,
    compositor_CreateEffectFactoryWithProperties,
    compositor_CreateExpressionAnimation,
    compositor_CreateExpressionAnimationWithExpression,
    compositor_CreateInsetClip,
    compositor_CreateInsetClipWithInsets,
    compositor_CreateLinearEasingFunction,
    compositor_CreatePropertySet,
    compositor_CreateQuaternionKeyFrameAnimation,
    compositor_CreateScalarKeyFrameAnimation,
    compositor_CreateScopedBatch,
    compositor_CreateSpriteVisual,
    compositor_CreateSurfaceBrush,
    compositor_CreateSurfaceBrushWithSurface,
    compositor_CreateTargetForCurrentView,
    compositor_CreateVector2KeyFrameAnimation,
    compositor_CreateVector3KeyFrameAnimation,
    compositor_CreateVector4KeyFrameAnimation,
    compositor_GetCommitBatch,
};

DEFINE_IINSPECTABLE( compositor3, ICompositor3, struct compositor, ICompositor_iface )

static HRESULT WINAPI compositor3_CreateHostBackdropBrush( ICompositor3 *iface, ICompositionBackdropBrush **result )
{
    /* CompositionCapabilities reports no effects, so callers take the colour fallback instead */
    FIXME( "iface %p, result %p stub!\n", iface, result );
    return E_NOTIMPL;
}

static const ICompositor3Vtbl compositor3_vtbl =
{
    compositor3_QueryInterface, compositor3_AddRef, compositor3_Release,
    compositor3_GetIids, compositor3_GetRuntimeClassName, compositor3_GetTrustLevel,
    compositor3_CreateHostBackdropBrush,
};

DEFINE_CLOSABLE( compositor_closable, struct compositor, ICompositor_iface, compositor_close )

DEFINE_IINSPECTABLE( target_factory, IWineCompositorSharedTargetFactory, struct compositor, ICompositor_iface )

static HRESULT WINAPI target_factory_Unknown6( IWineCompositorSharedTargetFactory *iface )
{
    FIXME( "iface %p: slot 6 is not known\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI target_factory_Unknown7( IWineCompositorSharedTargetFactory *iface )
{
    FIXME( "iface %p: slot 7 is not known\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI target_factory_CreateTargetForSharedVisual( IWineCompositorSharedTargetFactory *iface, HANDLE handle,
                                                                  IWineCompositorSharedTarget **target )
{
    struct compositor *impl = impl_from_IWineCompositorSharedTargetFactory( iface );

    TRACE( "iface %p, handle %p, target %p\n", iface, handle, target );

    if (!target) return E_POINTER;
    *target = NULL;
    return target_create( impl, handle, target );
}

static const IWineCompositorSharedTargetFactoryVtbl target_factory_vtbl =
{
    target_factory_QueryInterface, target_factory_AddRef, target_factory_Release,
    target_factory_GetIids, target_factory_GetRuntimeClassName, target_factory_GetTrustLevel,
    target_factory_Unknown6,
    target_factory_Unknown7,
    target_factory_CreateTargetForSharedVisual,
};

HRESULT composition_compositor_create( IInspectable **out )
{
    struct compositor *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ICompositor_iface.lpVtbl = &compositor_vtbl;
    impl->ICompositor3_iface.lpVtbl = &compositor3_vtbl;
    impl->IClosable_iface.lpVtbl = &compositor_closable_vtbl;
    impl->IWineCompositorSharedTargetFactory_iface.lpVtbl = &target_factory_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": compositor.cs");
    *out = (IInspectable *)&impl->ICompositor_iface;
    TRACE( "compositor %p\n", impl );
    return S_OK;
}
