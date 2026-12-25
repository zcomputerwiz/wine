/* Windows.UI.Composition.CompositionCapabilities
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
#include "private.h"
#include "windows.ui.composition.h"
#include "weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/*
 * Measured on Windows 11 (compcaps-probe.cpp of WineExplorer): GetForCurrentView fails with E_ACCESSDENIED on a thread without a
 * system DispatcherQueue; with one it returns a new object on every call. The Windows App SDK asks it, after creating a
 * DispatcherQueue for the thread, when it builds the acrylic backdrop of a menu flyout. Changed is accepted and never raised.
 * (Windows serves the class from dcomp.dll.)
 *
 * Windows on a GPU reports effects as supported and fast; then the backdrop builds a Windows.UI.Composition effect graph. Wine's
 * system compositor has no effects (compositor_stub.c), so this reports them as unsupported, as Windows does without effect support,
 * and the backdrop uses its fallback colour.
 */
struct composition_capabilities
{
    ICompositionCapabilities ICompositionCapabilities_iface;
    struct weak_reference_source weak_reference_source;
};

static inline struct composition_capabilities *impl_from_ICompositionCapabilities( ICompositionCapabilities *iface )
{
    return CONTAINING_RECORD( iface, struct composition_capabilities, ICompositionCapabilities_iface );
}

static HRESULT WINAPI capabilities_QueryInterface( ICompositionCapabilities *iface, REFIID iid, void **out )
{
    struct composition_capabilities *impl = impl_from_ICompositionCapabilities( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ICompositionCapabilities ))
    {
        *out = &impl->ICompositionCapabilities_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        IWeakReferenceSource_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI capabilities_AddRef( ICompositionCapabilities *iface )
{
    struct composition_capabilities *impl = impl_from_ICompositionCapabilities( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI capabilities_Release( ICompositionCapabilities *iface )
{
    struct composition_capabilities *impl = impl_from_ICompositionCapabilities( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI capabilities_GetIids( ICompositionCapabilities *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI capabilities_GetRuntimeClassName( ICompositionCapabilities *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.UI.Composition.CompositionCapabilities";

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI capabilities_GetTrustLevel( ICompositionCapabilities *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );

    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI capabilities_AreEffectsSupported( ICompositionCapabilities *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI capabilities_AreEffectsFast( ICompositionCapabilities *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI capabilities_add_Changed( ICompositionCapabilities *iface,
        ITypedEventHandler_CompositionCapabilities_IInspectable *handler, EventRegistrationToken *token )
{
    static LONG next_token;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!handler || !token) return E_INVALIDARG;
    /* the capabilities never change here */
    token->value = InterlockedIncrement( &next_token );
    return S_OK;
}

static HRESULT WINAPI capabilities_remove_Changed( ICompositionCapabilities *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return S_OK;
}

static const struct ICompositionCapabilitiesVtbl capabilities_vtbl =
{
    capabilities_QueryInterface,
    capabilities_AddRef,
    capabilities_Release,
    /* IInspectable methods */
    capabilities_GetIids,
    capabilities_GetRuntimeClassName,
    capabilities_GetTrustLevel,
    /* ICompositionCapabilities methods */
    capabilities_AreEffectsSupported,
    capabilities_AreEffectsFast,
    capabilities_add_Changed,
    capabilities_remove_Changed,
};

struct capabilities_statics
{
    IActivationFactory IActivationFactory_iface;
    ICompositionCapabilitiesStatics ICompositionCapabilitiesStatics_iface;
    LONG ref;
};

static inline struct capabilities_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct capabilities_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct capabilities_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_ICompositionCapabilitiesStatics ))
    {
        *out = &impl->ICompositionCapabilitiesStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct capabilities_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct capabilities_statics *impl = impl_from_IActivationFactory( iface );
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

/* the class has no constructor; it comes from GetForCurrentView */
static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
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

DEFINE_IINSPECTABLE( capabilities_statics, ICompositionCapabilitiesStatics, struct capabilities_statics, IActivationFactory_iface );

/* whether the calling thread has a system DispatcherQueue (coremessaging, an undocumented export) */
static BOOL thread_has_dispatcher_queue(void)
{
    static HRESULT (WINAPI *get_queue)( IUnknown ** );
    IUnknown *queue = NULL;

    if (!get_queue)
    {
        HMODULE module = LoadLibraryW( L"coremessaging.dll" );
        if (!module || !(get_queue = (void *)GetProcAddress( module, "GetDispatcherQueueForCurrentThread" ))) return FALSE;
    }
    if (FAILED(get_queue( &queue )) || !queue) return FALSE;
    IUnknown_Release( queue );
    return TRUE;
}

static HRESULT WINAPI capabilities_statics_GetForCurrentView( ICompositionCapabilitiesStatics *iface, ICompositionCapabilities **value )
{
    struct composition_capabilities *impl;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!thread_has_dispatcher_queue()) return E_ACCESSDENIED;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ICompositionCapabilities_iface.lpVtbl = &capabilities_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source,
                                                (IUnknown *)&impl->ICompositionCapabilities_iface )))
    {
        free( impl );
        return hr;
    }
    *value = &impl->ICompositionCapabilities_iface;
    return S_OK;
}

static const struct ICompositionCapabilitiesStaticsVtbl capabilities_statics_vtbl =
{
    capabilities_statics_QueryInterface,
    capabilities_statics_AddRef,
    capabilities_statics_Release,
    /* IInspectable methods */
    capabilities_statics_GetIids,
    capabilities_statics_GetRuntimeClassName,
    capabilities_statics_GetTrustLevel,
    /* ICompositionCapabilitiesStatics methods */
    capabilities_statics_GetForCurrentView,
};

static struct capabilities_statics capabilities_statics =
{
    {&factory_vtbl},
    {&capabilities_statics_vtbl},
    1,
};

IActivationFactory *composition_capabilities_factory = &capabilities_statics.IActivationFactory_iface;
