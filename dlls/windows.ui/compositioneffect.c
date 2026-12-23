/* Windows.UI.Composition.CompositionEffectSourceParameter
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

#define WIDL_using_Windows_UI_Composition
#define WIDL_using_Windows_Graphics_Effects
#include "private.h"
#include "windows.graphics.effects.h"
#include "windows.ui.composition.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/* A named place in an effect description that the application fills with a brush later (CompositionEffectBrush::SetSourceParameter):
 * nothing but its name. (Windows serves the class from dcomp.dll.) */
struct effect_source
{
    ICompositionEffectSourceParameter ICompositionEffectSourceParameter_iface;
    IGraphicsEffectSource IGraphicsEffectSource_iface;
    LONG ref;
    HSTRING name;
};

static inline struct effect_source *impl_from_ICompositionEffectSourceParameter( ICompositionEffectSourceParameter *iface )
{
    return CONTAINING_RECORD( iface, struct effect_source, ICompositionEffectSourceParameter_iface );
}

static HRESULT WINAPI effect_source_QueryInterface( ICompositionEffectSourceParameter *iface, REFIID iid, void **out )
{
    struct effect_source *impl = impl_from_ICompositionEffectSourceParameter( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICompositionEffectSourceParameter ))
        *out = &impl->ICompositionEffectSourceParameter_iface;
    else if (IsEqualGUID( iid, &IID_IGraphicsEffectSource ))
        *out = &impl->IGraphicsEffectSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static ULONG WINAPI effect_source_AddRef( ICompositionEffectSourceParameter *iface )
{
    struct effect_source *impl = impl_from_ICompositionEffectSourceParameter( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI effect_source_Release( ICompositionEffectSourceParameter *iface )
{
    struct effect_source *impl = impl_from_ICompositionEffectSourceParameter( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        WindowsDeleteString( impl->name );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI effect_source_GetIids( ICompositionEffectSourceParameter *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI effect_source_GetRuntimeClassName( ICompositionEffectSourceParameter *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Composition.CompositionEffectSourceParameter";

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI effect_source_GetTrustLevel( ICompositionEffectSourceParameter *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );

    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI effect_source_get_Name( ICompositionEffectSourceParameter *iface, HSTRING *value )
{
    struct effect_source *impl = impl_from_ICompositionEffectSourceParameter( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return WindowsDuplicateString( impl->name, value );
}

static const struct ICompositionEffectSourceParameterVtbl effect_source_vtbl =
{
    effect_source_QueryInterface,
    effect_source_AddRef,
    effect_source_Release,
    /* IInspectable methods */
    effect_source_GetIids,
    effect_source_GetRuntimeClassName,
    effect_source_GetTrustLevel,
    /* ICompositionEffectSourceParameter methods */
    effect_source_get_Name,
};

DEFINE_IINSPECTABLE( graphics_effect_source, IGraphicsEffectSource, struct effect_source, ICompositionEffectSourceParameter_iface );

static const struct IGraphicsEffectSourceVtbl graphics_effect_source_vtbl =
{
    graphics_effect_source_QueryInterface,
    graphics_effect_source_AddRef,
    graphics_effect_source_Release,
    /* IInspectable methods */
    graphics_effect_source_GetIids,
    graphics_effect_source_GetRuntimeClassName,
    graphics_effect_source_GetTrustLevel,
};

struct effect_source_factory
{
    IActivationFactory IActivationFactory_iface;
    ICompositionEffectSourceParameterFactory ICompositionEffectSourceParameterFactory_iface;
    LONG ref;
};

static inline struct effect_source_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct effect_source_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct effect_source_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_ICompositionEffectSourceParameterFactory ))
        *out = &impl->ICompositionEffectSourceParameterFactory_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement( &impl->ref );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct effect_source_factory *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct effect_source_factory *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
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

/* there is no object without a name */
static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    if (instance) *instance = NULL;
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

DEFINE_IINSPECTABLE( source_factory, ICompositionEffectSourceParameterFactory, struct effect_source_factory, IActivationFactory_iface );

static HRESULT WINAPI source_factory_Create( ICompositionEffectSourceParameterFactory *iface, HSTRING name,
                                             ICompositionEffectSourceParameter **value )
{
    struct effect_source *impl;
    HRESULT hr;

    TRACE( "iface %p, name %s, value %p.\n", iface, debugstr_hstring( name ), value );

    *value = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = WindowsDuplicateString( name, &impl->name )))
    {
        free( impl );
        return hr;
    }
    impl->ICompositionEffectSourceParameter_iface.lpVtbl = &effect_source_vtbl;
    impl->IGraphicsEffectSource_iface.lpVtbl = &graphics_effect_source_vtbl;
    impl->ref = 1;
    *value = &impl->ICompositionEffectSourceParameter_iface;
    return S_OK;
}

static const struct ICompositionEffectSourceParameterFactoryVtbl source_factory_vtbl =
{
    source_factory_QueryInterface,
    source_factory_AddRef,
    source_factory_Release,
    /* IInspectable methods */
    source_factory_GetIids,
    source_factory_GetRuntimeClassName,
    source_factory_GetTrustLevel,
    /* ICompositionEffectSourceParameterFactory methods */
    source_factory_Create,
};

static struct effect_source_factory effect_source_factory =
{
    {&factory_vtbl},
    {&source_factory_vtbl},
    1,
};

IActivationFactory *composition_effect_source_factory = &effect_source_factory.IActivationFactory_iface;
