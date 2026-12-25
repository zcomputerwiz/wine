/* WinRT Windows.UI.Input.Inking.InkPresenterRuler Implementation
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
#include "wine/weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inking);

/* The ruler stencil of a presenter. It keeps its settings and is never drawn. The defaults are those of a new ruler on
 * Windows 11: hidden, light gray with black marks, 2001.5 by 120, turned by 45 degrees; a length or width that is not
 * positive is refused. */

struct ruler
{
    IInkPresenterRuler IInkPresenterRuler_iface;
    IInkPresenterRuler2 IInkPresenterRuler2_iface;
    IInkPresenterStencil IInkPresenterStencil_iface;
    struct weak_reference_source weak_reference_source;

    CRITICAL_SECTION cs;
    boolean visible;
    Color background;
    Color foreground;
    Matrix3x2 transform;
    DOUBLE length;
    DOUBLE width;
    boolean tick_marks;
    boolean compass;
};

static inline struct ruler *impl_from_IInkPresenterRuler( IInkPresenterRuler *iface )
{
    return CONTAINING_RECORD( iface, struct ruler, IInkPresenterRuler_iface );
}

static HRESULT WINAPI ruler_QueryInterface( IInkPresenterRuler *iface, REFIID iid, void **out )
{
    struct ruler *impl = impl_from_IInkPresenterRuler( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IInkPresenterRuler ))
    {
        IInspectable_AddRef( (*out = &impl->IInkPresenterRuler_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkPresenterRuler2 ))
    {
        IInspectable_AddRef( (*out = &impl->IInkPresenterRuler2_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkPresenterStencil ))
    {
        IInspectable_AddRef( (*out = &impl->IInkPresenterStencil_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        IWeakReferenceSource_AddRef( &impl->weak_reference_source.IWeakReferenceSource_iface );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI ruler_AddRef( IInkPresenterRuler *iface )
{
    struct ruler *impl = impl_from_IInkPresenterRuler( iface );
    return weak_reference_strong_add_ref( &impl->weak_reference_source );
}

static ULONG WINAPI ruler_Release( IInkPresenterRuler *iface )
{
    struct ruler *impl = impl_from_IInkPresenterRuler( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI ruler_GetIids( IInkPresenterRuler *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI ruler_GetRuntimeClassName( IInkPresenterRuler *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Input.Inking.InkPresenterRuler";
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI ruler_GetTrustLevel( IInkPresenterRuler *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI ruler_get_Length( IInkPresenterRuler *iface, DOUBLE *value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->length;
    return S_OK;
}

static HRESULT WINAPI ruler_put_Length( IInkPresenterRuler *iface, DOUBLE value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler( iface );
    TRACE( "iface %p, value %f.\n", iface, value );
    if (!(value > 0)) return E_INVALIDARG;
    impl->length = value;
    return S_OK;
}

static HRESULT WINAPI ruler_get_Width( IInkPresenterRuler *iface, DOUBLE *value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->width;
    return S_OK;
}

static HRESULT WINAPI ruler_put_Width( IInkPresenterRuler *iface, DOUBLE value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler( iface );
    TRACE( "iface %p, value %f.\n", iface, value );
    if (!(value > 0)) return E_INVALIDARG;
    impl->width = value;
    return S_OK;
}

static const struct IInkPresenterRulerVtbl ruler_vtbl =
{
    ruler_QueryInterface,
    ruler_AddRef,
    ruler_Release,
    /* IInspectable methods */
    ruler_GetIids,
    ruler_GetRuntimeClassName,
    ruler_GetTrustLevel,
    /* IInkPresenterRuler methods */
    ruler_get_Length,
    ruler_put_Length,
    ruler_get_Width,
    ruler_put_Width,
};

DEFINE_IINSPECTABLE( ruler2, IInkPresenterRuler2, struct ruler, IInkPresenterRuler_iface )

static HRESULT WINAPI ruler2_get_AreTickMarksVisible( IInkPresenterRuler2 *iface, boolean *value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->tick_marks;
    return S_OK;
}

static HRESULT WINAPI ruler2_put_AreTickMarksVisible( IInkPresenterRuler2 *iface, boolean value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->tick_marks = !!value;
    return S_OK;
}

static HRESULT WINAPI ruler2_get_IsCompassVisible( IInkPresenterRuler2 *iface, boolean *value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->compass;
    return S_OK;
}

static HRESULT WINAPI ruler2_put_IsCompassVisible( IInkPresenterRuler2 *iface, boolean value )
{
    struct ruler *impl = impl_from_IInkPresenterRuler2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    impl->compass = !!value;
    return S_OK;
}

static const struct IInkPresenterRuler2Vtbl ruler2_vtbl =
{
    ruler2_QueryInterface,
    ruler2_AddRef,
    ruler2_Release,
    /* IInspectable methods */
    ruler2_GetIids,
    ruler2_GetRuntimeClassName,
    ruler2_GetTrustLevel,
    /* IInkPresenterRuler2 methods */
    ruler2_get_AreTickMarksVisible,
    ruler2_put_AreTickMarksVisible,
    ruler2_get_IsCompassVisible,
    ruler2_put_IsCompassVisible,
};

DEFINE_IINSPECTABLE( stencil, IInkPresenterStencil, struct ruler, IInkPresenterRuler_iface )

static HRESULT WINAPI stencil_get_Kind( IInkPresenterStencil *iface, InkPresenterStencilKind *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = InkPresenterStencilKind_Ruler;
    return S_OK;
}

static HRESULT WINAPI stencil_get_IsVisible( IInkPresenterStencil *iface, boolean *value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->visible;
    return S_OK;
}

static HRESULT WINAPI stencil_put_IsVisible( IInkPresenterStencil *iface, boolean value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    if (value && !impl->visible) FIXME( "the ruler is not drawn.\n" );
    impl->visible = !!value;
    return S_OK;
}

static HRESULT WINAPI stencil_get_BackgroundColor( IInkPresenterStencil *iface, Color *value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->background;
    return S_OK;
}

static HRESULT WINAPI stencil_put_BackgroundColor( IInkPresenterStencil *iface, Color value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %02x%02x%02x%02x.\n", iface, value.A, value.R, value.G, value.B );
    impl->background = value;
    return S_OK;
}

static HRESULT WINAPI stencil_get_ForegroundColor( IInkPresenterStencil *iface, Color *value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->foreground;
    return S_OK;
}

static HRESULT WINAPI stencil_put_ForegroundColor( IInkPresenterStencil *iface, Color value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %02x%02x%02x%02x.\n", iface, value.A, value.R, value.G, value.B );
    impl->foreground = value;
    return S_OK;
}

static HRESULT WINAPI stencil_get_Transform( IInkPresenterStencil *iface, Matrix3x2 *value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->transform;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI stencil_put_Transform( IInkPresenterStencil *iface, Matrix3x2 value )
{
    struct ruler *impl = impl_from_IInkPresenterStencil( iface );
    TRACE( "iface %p, value %f %f %f %f %f %f.\n", iface, value.M11, value.M12, value.M21, value.M22, value.M31, value.M32 );
    EnterCriticalSection( &impl->cs );
    impl->transform = value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const struct IInkPresenterStencilVtbl stencil_vtbl =
{
    stencil_QueryInterface,
    stencil_AddRef,
    stencil_Release,
    /* IInspectable methods */
    stencil_GetIids,
    stencil_GetRuntimeClassName,
    stencil_GetTrustLevel,
    /* IInkPresenterStencil methods */
    stencil_get_Kind,
    stencil_get_IsVisible,
    stencil_put_IsVisible,
    stencil_get_BackgroundColor,
    stencil_put_BackgroundColor,
    stencil_get_ForegroundColor,
    stencil_put_ForegroundColor,
    stencil_get_Transform,
    stencil_put_Transform,
};

static HRESULT ruler_create( IInkPresenterRuler **out )
{
    static const Matrix3x2 transform = { 0.70710678f, 0.70710678f, -0.70710678f, 0.70710678f, -42.426407f, -127.279221f };
    static const Color background = { 0xff, 0xe6, 0xe6, 0xe6 }, foreground = { 0xff, 0, 0, 0 };
    struct ruler *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInkPresenterRuler_iface.lpVtbl = &ruler_vtbl;
    impl->IInkPresenterRuler2_iface.lpVtbl = &ruler2_vtbl;
    impl->IInkPresenterStencil_iface.lpVtbl = &stencil_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IInkPresenterRuler_iface )))
    {
        free( impl );
        return hr;
    }
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": ruler.cs");

    impl->background = background;
    impl->foreground = foreground;
    impl->transform = transform;
    impl->length = 2001.5;
    impl->width = 120;
    impl->tick_marks = TRUE;
    impl->compass = TRUE;

    *out = &impl->IInkPresenterRuler_iface;
    TRACE( "created %p.\n", *out );
    return S_OK;
}

/* the class factory */

struct factory
{
    IActivationFactory IActivationFactory_iface;
    IInkPresenterRulerFactory IInkPresenterRulerFactory_iface;
    LONG ref;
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
        IInspectable_AddRef( (*out = &impl->IActivationFactory_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IInkPresenterRulerFactory ))
    {
        IInspectable_AddRef( (*out = &impl->IInkPresenterRulerFactory_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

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
    FIXME( "iface %p, instance %p: a ruler needs a presenter.\n", iface, instance );
    return E_NOTIMPL;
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

DEFINE_IINSPECTABLE( ruler_factory, IInkPresenterRulerFactory, struct factory, IActivationFactory_iface )

static HRESULT WINAPI ruler_factory_Create( IInkPresenterRulerFactory *iface, IInkPresenter *ink_presenter, IInkPresenterRuler **ruler )
{
    HRESULT hr;

    TRACE( "iface %p, ink_presenter %p, ruler %p.\n", iface, ink_presenter, ruler );

    if (!ink_presenter || !ruler) return E_POINTER;
    *ruler = NULL;
    if (FAILED(hr = presenter_add_ruler( ink_presenter ))) return hr;
    return ruler_create( ruler );
}

static const struct IInkPresenterRulerFactoryVtbl ruler_factory_vtbl =
{
    ruler_factory_QueryInterface,
    ruler_factory_AddRef,
    ruler_factory_Release,
    /* IInspectable methods */
    ruler_factory_GetIids,
    ruler_factory_GetRuntimeClassName,
    ruler_factory_GetTrustLevel,
    /* IInkPresenterRulerFactory methods */
    ruler_factory_Create,
};

static struct factory factory =
{
    {&factory_vtbl},
    {&ruler_factory_vtbl},
    1,
};

IActivationFactory *ruler_factory = &factory.IActivationFactory_iface;
