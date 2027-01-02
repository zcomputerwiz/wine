/* Private interfaces of the system compositor that the Windows App SDK uses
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

#ifndef __WINE_WINDOWS_UI_COMPOSITION_PRIVATE_H
#define __WINE_WINDOWS_UI_COMPOSITION_PRIVATE_H

#define WIDL_using_Windows_Foundation_Numerics
#define WIDL_using_Windows_Graphics_DirectX
#define WIDL_using_Windows_Graphics_Effects
#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_UI_Composition_Desktop
#include "private.h"
#include "windows.ui.composition.h"
#include "windows.ui.composition.desktop.h"
#include "windows.ui.composition.interop.h"

#include "d3d11.h"
#include "d2d1_1.h"
#include "dxgi1_2.h"
#include "dcommon.h"
#include "dcompanimation.h"
#include "dcomptypes.h"
struct wined3d_resource;
struct wined3d_texture;
struct wined3d_device_parent;
#include "wine/winedxgi.h"
#ifdef DEFINE_DCOMP_GUIDS     /* the interface ids of dcomp.h are in no import library */
#include "initguid.h"
#endif
#include "dcomp.h"

/*
 * Names are Wine's own. What is known of these interfaces was measured at the interface boundary only
 * (tests/uwp/alpc/compositor-target-probe.cpp of WineExplorer, Windows 10 19045 and Windows 11 26300):
 *
 * IWineCompositorSharedTargetFactory {4ba72ec1-8968-4103-9111-0d70575add0f}: served by the compositor of Windows 10 (listed
 * by its GetIids), refused by that of Windows 11. The Windows App SDK's own FrameworkUdk asks for it when the system has no
 * FrameworkUdk (Windows 10, and Wine). Slot 8 takes a DirectComposition shared visual handle and an out pointer and hands out
 * a target; for a window or a composition surface handle Windows 10 fail-fasts. Slots 6 and 7 are not known.
 *
 * IWineCompositorSharedTarget {dba1813c-60c5-4a42-a4d2-3380cddce8a1}: the interface of the pointer that slot 8 hands out (the
 * same on Windows 11, from slot 9 of another interface), an IUnknown; slot 4 takes the root visual (a sprite visual or NULL,
 * S_OK). The object also answers ICompositionTarget, ICompositionObject and IClosable. Slot 3 is not known.
 */

static const GUID IID_IWineCompositorSharedTargetFactory =
    { 0x4ba72ec1, 0x8968, 0x4103, { 0x91, 0x11, 0x0d, 0x70, 0x57, 0x5a, 0xdd, 0x0f } };
static const GUID IID_IWineCompositorSharedTarget =
    { 0xdba1813c, 0x60c5, 0x4a42, { 0xa4, 0xd2, 0x33, 0x80, 0xcd, 0xdc, 0xe8, 0xa1 } };

typedef struct IWineCompositorSharedTarget IWineCompositorSharedTarget;
typedef struct IWineCompositorSharedTargetFactory IWineCompositorSharedTargetFactory;

typedef struct IWineCompositorSharedTargetVtbl
{
    HRESULT (WINAPI *QueryInterface)( IWineCompositorSharedTarget *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( IWineCompositorSharedTarget *iface );
    ULONG (WINAPI *Release)( IWineCompositorSharedTarget *iface );
    HRESULT (WINAPI *Unknown3)( IWineCompositorSharedTarget *iface );
    HRESULT (WINAPI *SetRoot)( IWineCompositorSharedTarget *iface, IUnknown *visual );
} IWineCompositorSharedTargetVtbl;

struct IWineCompositorSharedTarget
{
    const IWineCompositorSharedTargetVtbl *lpVtbl;
};

typedef struct IWineCompositorSharedTargetFactoryVtbl
{
    HRESULT (WINAPI *QueryInterface)( IWineCompositorSharedTargetFactory *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( IWineCompositorSharedTargetFactory *iface );
    ULONG (WINAPI *Release)( IWineCompositorSharedTargetFactory *iface );
    HRESULT (WINAPI *GetIids)( IWineCompositorSharedTargetFactory *iface, ULONG *count, IID **iids );
    HRESULT (WINAPI *GetRuntimeClassName)( IWineCompositorSharedTargetFactory *iface, HSTRING *name );
    HRESULT (WINAPI *GetTrustLevel)( IWineCompositorSharedTargetFactory *iface, TrustLevel *level );
    HRESULT (WINAPI *Unknown6)( IWineCompositorSharedTargetFactory *iface );
    HRESULT (WINAPI *Unknown7)( IWineCompositorSharedTargetFactory *iface );
    HRESULT (WINAPI *CreateTargetForSharedVisual)( IWineCompositorSharedTargetFactory *iface, HANDLE handle,
                                                   IWineCompositorSharedTarget **target );
} IWineCompositorSharedTargetFactoryVtbl;

struct IWineCompositorSharedTargetFactory
{
    const IWineCompositorSharedTargetFactoryVtbl *lpVtbl;
};

/*
 * the objects of a compositor (composition.c, compositionvisual.c, compositionbrush.c)
 */

/* What every object has: it begins with this, and its interfaces forward to ICompositionObject_iface. */
struct comp_object
{
    ICompositionObject ICompositionObject_iface;
    IClosable IClosable_iface;
    LONG ref;
    struct compositor *compositor;      /* a reference */
    const struct comp_class *class;
};

struct comp_class
{
    const WCHAR *name;
    void *(*query)( struct comp_object *object, REFIID iid );   /* an interface of its own, without a reference, or NULL */
    void (*destroy)( struct comp_object *object );              /* releases what it holds, without the lock */
    void (*close)( struct comp_object *object );                /* IClosable, or NULL */
};

struct visual;
struct comp_brush;

struct compositor
{
    ICompositor ICompositor_iface;
    ICompositor2 ICompositor2_iface;
    ICompositor3 ICompositor3_iface;
    IClosable IClosable_iface;
    ICompositorInterop ICompositorInterop_iface;
    ICompositorDesktopInterop ICompositorDesktopInterop_iface;
    IWineCompositorSharedTargetFactory IWineCompositorSharedTargetFactory_iface;
    LONG ref;

    CRITICAL_SECTION cs;                /* for all objects of the compositor */
    ID3D11Device *d3d_device;
    IDCompositionDesktopDevice *dcomp_device;
    struct list targets;
    HWND hwnd;                          /* its message begins what was changed during this turn of the thread's message loop */
    BOOL changed, closed;
};

/* what a brush gives a visual to show */
struct brush_content
{
    IUnknown *content;                  /* no reference */
    D2D_MATRIX_3X2_F matrix;            /* from the content's pixels to the visual */
    D2D_RECT_F clip;                    /* in the content's pixels */
    BOOL clipped, nearest;
};

/* a colour or surface brush: its structure begins with this */
struct comp_brush
{
    struct comp_object obj;
    ICompositionBrush ICompositionBrush_iface;
    /* under the compositor's lock; FALSE: it shows nothing */
    BOOL (*get_content)( struct comp_brush *brush, Vector2 size, struct brush_content *content );
};

/* composition.c */
extern HRESULT comp_object_create( size_t size, struct compositor *compositor, const struct comp_class *class, void **out );
extern HRESULT compositor_ensure_devices( struct compositor *compositor );
extern void compositor_changed( struct compositor *compositor );    /* under the lock */

static inline void comp_object_addref( struct comp_object *object )
{
    ICompositionObject_AddRef( &object->ICompositionObject_iface );
}

static inline void comp_object_release( struct comp_object *object )
{
    if (object) ICompositionObject_Release( &object->ICompositionObject_iface );
}

/* an interface of an object; impl_from_X() and the methods of IUnknown and IInspectable */
#define DEFINE_COMP_INTERFACE( pfx, iface_type, impl_type )     \
    DEFINE_IINSPECTABLE_( pfx, iface_type, impl_type, impl_from_##iface_type, iface_type##_iface, &impl->obj.ICompositionObject_iface )

#define COMP_INTERFACE_METHODS( pfx )                           \
    pfx##_QueryInterface, pfx##_AddRef, pfx##_Release, pfx##_GetIids, pfx##_GetRuntimeClassName, pfx##_GetTrustLevel

/* the same for one that is only an IUnknown */
#define DEFINE_COMP_UNKNOWN( pfx, iface_type, impl_type, base_iface )                               \
    static inline impl_type *impl_from_##iface_type( iface_type *iface )                            \
    {                                                                                               \
        return CONTAINING_RECORD( iface, impl_type, iface_type##_iface );                           \
    }                                                                                               \
    static HRESULT WINAPI pfx##_QueryInterface( iface_type *iface, REFIID iid, void **out )         \
    {                                                                                               \
        return IUnknown_QueryInterface( (IUnknown *)&impl_from_##iface_type( iface )->base_iface, iid, out ); \
    }                                                                                               \
    static ULONG WINAPI pfx##_AddRef( iface_type *iface )                                           \
    {                                                                                               \
        return IUnknown_AddRef( (IUnknown *)&impl_from_##iface_type( iface )->base_iface );         \
    }                                                                                               \
    static ULONG WINAPI pfx##_Release( iface_type *iface )                                          \
    {                                                                                               \
        return IUnknown_Release( (IUnknown *)&impl_from_##iface_type( iface )->base_iface );        \
    }

/* a stored property */
#define DEFINE_COMP_PROPERTY( pfx, iface_type, impl_type, name, type, field )                       \
    static HRESULT WINAPI pfx##_get_##name( iface_type *iface, type *value )                        \
    {                                                                                               \
        impl_type *impl = impl_from_##iface_type( iface );                                          \
        if (!value) return E_POINTER;                                                               \
        EnterCriticalSection( &impl->obj.compositor->cs );                                          \
        *value = impl->field;                                                                       \
        LeaveCriticalSection( &impl->obj.compositor->cs );                                          \
        return S_OK;                                                                                \
    }                                                                                               \
    static HRESULT WINAPI pfx##_put_##name( iface_type *iface, type value )                         \
    {                                                                                               \
        impl_type *impl = impl_from_##iface_type( iface );                                          \
        TRACE( "iface %p\n", iface );                                                               \
        EnterCriticalSection( &impl->obj.compositor->cs );                                          \
        impl->field = value;                                                                        \
        compositor_changed( impl->obj.compositor );                                                 \
        LeaveCriticalSection( &impl->obj.compositor->cs );                                          \
        return S_OK;                                                                                \
    }

/* an angle that is kept in radians */
#define DEFINE_COMP_DEGREES( pfx, iface_type )                                                      \
    static HRESULT WINAPI pfx##_get_RotationAngleInDegrees( iface_type *iface, FLOAT *value )       \
    {                                                                                               \
        HRESULT hr = pfx##_get_RotationAngle( iface, value );                                       \
        if (SUCCEEDED(hr)) *value *= 180.0f / 3.14159265358979f;                                    \
        return hr;                                                                                  \
    }                                                                                               \
    static HRESULT WINAPI pfx##_put_RotationAngleInDegrees( iface_type *iface, FLOAT value )        \
    {                                                                                               \
        return pfx##_put_RotationAngle( iface, value * 3.14159265358979f / 180.0f );                \
    }

/* compositionvisual.c */
enum visual_type { VISUAL_CONTAINER, VISUAL_SPRITE };
extern HRESULT visual_create( struct compositor *compositor, enum visual_type type, REFIID iid, void **out );
extern HRESULT inset_clip_create( struct compositor *compositor, FLOAT left, FLOAT top, FLOAT right, FLOAT bottom, IInsetClip **out );
/* A visual for the root of a target (NULL: none), with a reference; E_ACCESSDENIED when it belongs to another compositor. */
extern HRESULT visual_from_unknown( IUnknown *unknown, struct compositor *compositor, struct visual **out );
extern IVisual *visual_get_IVisual( struct visual *visual );
extern void visual_release( struct visual *visual );
/* under the lock */
extern BOOL visual_set_root( struct visual *visual, BOOL root );     /* FALSE: it has a parent or is the root of a target */
extern HRESULT visual_sync( struct visual *visual, Vector2 parent_size, IDCompositionVisual **out );

/* compositionbrush.c */
extern HRESULT color_brush_create( struct compositor *compositor, Color color, ICompositionColorBrush **out );
extern HRESULT surface_brush_create( struct compositor *compositor, ICompositionSurface *surface, ICompositionSurfaceBrush **out );
extern HRESULT mask_brush_create( struct compositor *compositor, ICompositionMaskBrush **out );
extern HRESULT swapchain_surface_create( struct compositor *compositor, IUnknown *swapchain, ICompositionSurface **out );
extern HRESULT graphics_device_create( struct compositor *compositor, IUnknown *device, ICompositionGraphicsDevice **out );
extern struct comp_brush *brush_from_iface( ICompositionBrush *iface, struct compositor *compositor );

/* row vectors, as Direct2D has them: first a, then b */
static inline D2D_MATRIX_3X2_F matrix_multiply( D2D_MATRIX_3X2_F a, D2D_MATRIX_3X2_F b )
{
    D2D_MATRIX_3X2_F m;

    m.m11 = a.m11 * b.m11 + a.m12 * b.m21;
    m.m12 = a.m11 * b.m12 + a.m12 * b.m22;
    m.m21 = a.m21 * b.m11 + a.m22 * b.m21;
    m.m22 = a.m21 * b.m12 + a.m22 * b.m22;
    m.dx = a.dx * b.m11 + a.dy * b.m21 + b.dx;
    m.dy = a.dx * b.m12 + a.dy * b.m22 + b.dy;
    return m;
}

static inline D2D_MATRIX_3X2_F matrix_make( float m11, float m12, float m21, float m22, float dx, float dy )
{
    D2D_MATRIX_3X2_F m;

    m.m11 = m11; m.m12 = m12; m.m21 = m21; m.m22 = m22; m.dx = dx; m.dy = dy;
    return m;
}

extern D2D_MATRIX_3X2_F matrix_scale_rotate( float scale_x, float scale_y, float angle, float center_x, float center_y );

#endif
