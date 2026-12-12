/* Windows.ApplicationModel.DataTransfer.ClipboardContentOptions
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

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

/* The options of Clipboard.SetContentWithOptions. Wine has no clipboard history or roaming, so they are kept and
 * read back only. As on Windows: both flags start TRUE, and each format list is one vector, made empty on first
 * use and the same object on every get. */
struct options
{
    IClipboardContentOptions IClipboardContentOptions_iface;
    struct weak_reference_source weak_reference_source;   /* holds the strong count */
    CRITICAL_SECTION cs;
    boolean roamable, allowed_in_history;
    IVector_HSTRING *roaming_formats, *history_formats;
};

static inline struct options *impl_from_IClipboardContentOptions( IClipboardContentOptions *iface )
{
    return CONTAINING_RECORD( iface, struct options, IClipboardContentOptions_iface );
}

static HRESULT WINAPI options_QueryInterface( IClipboardContentOptions *iface, REFIID iid, void **out )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IClipboardContentOptions ))
    {
        IClipboardContentOptions_AddRef( (*out = iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        IWeakReferenceSource_AddRef( (IWeakReferenceSource *)*out );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI options_AddRef( IClipboardContentOptions *iface )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI options_Release( IClipboardContentOptions *iface )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        if (impl->roaming_formats) IVector_HSTRING_Release( impl->roaming_formats );
        if (impl->history_formats) IVector_HSTRING_Release( impl->history_formats );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI options_GetIids( IClipboardContentOptions *iface, ULONG *count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, count %p, iids %p.\n", iface, count, iids );
    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IClipboardContentOptions;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI options_GetRuntimeClassName( IClipboardContentOptions *iface, HSTRING *name )
{
    return create_name( L"Windows.ApplicationModel.DataTransfer.ClipboardContentOptions", name );
}

static HRESULT WINAPI options_GetTrustLevel( IClipboardContentOptions *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT options_get_flag( struct options *impl, boolean *field, boolean *value )
{
    EnterCriticalSection( &impl->cs );
    *value = *field;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT options_put_flag( struct options *impl, boolean *field, boolean value )
{
    EnterCriticalSection( &impl->cs );
    *field = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT options_get_formats( struct options *impl, IVector_HSTRING **field, IVector_HSTRING **value )
{
    HRESULT hr = S_OK;

    EnterCriticalSection( &impl->cs );
    if (!*field) hr = hstring_vector_create( TRUE, NULL, 0, (void **)field );
    if (SUCCEEDED( hr )) IVector_HSTRING_AddRef( (*value = *field) );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI options_get_IsRoamable( IClipboardContentOptions *iface, boolean *value )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return options_get_flag( impl, &impl->roamable, value );
}

static HRESULT WINAPI options_put_IsRoamable( IClipboardContentOptions *iface, boolean value )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    return options_put_flag( impl, &impl->roamable, value );
}

static HRESULT WINAPI options_get_IsAllowedInHistory( IClipboardContentOptions *iface, boolean *value )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return options_get_flag( impl, &impl->allowed_in_history, value );
}

static HRESULT WINAPI options_put_IsAllowedInHistory( IClipboardContentOptions *iface, boolean value )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    return options_put_flag( impl, &impl->allowed_in_history, value );
}

static HRESULT WINAPI options_get_RoamingFormats( IClipboardContentOptions *iface, IVector_HSTRING **value )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return options_get_formats( impl, &impl->roaming_formats, value );
}

static HRESULT WINAPI options_get_HistoryFormats( IClipboardContentOptions *iface, IVector_HSTRING **value )
{
    struct options *impl = impl_from_IClipboardContentOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return options_get_formats( impl, &impl->history_formats, value );
}

static const IClipboardContentOptionsVtbl options_vtbl =
{
    options_QueryInterface,
    options_AddRef,
    options_Release,
    /* IInspectable methods */
    options_GetIids,
    options_GetRuntimeClassName,
    options_GetTrustLevel,
    /* IClipboardContentOptions methods */
    options_get_IsRoamable,
    options_put_IsRoamable,
    options_get_IsAllowedInHistory,
    options_put_IsAllowedInHistory,
    options_get_RoamingFormats,
    options_get_HistoryFormats,
};

/* ---- the activation factory (not agile, as on Windows) ---- */

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        IActivationFactory_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IActivationFactory;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return create_name( L"Windows.ApplicationModel.DataTransfer.ClipboardContentOptions", name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct options *impl;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );
    if (!instance) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IClipboardContentOptions_iface.lpVtbl = &options_vtbl;
    if (FAILED( hr = weak_reference_source_init( &impl->weak_reference_source,
                                                 (IUnknown *)&impl->IClipboardContentOptions_iface ) ))
    {
        free( impl );
        return hr;
    }
    impl->roamable = TRUE;
    impl->allowed_in_history = TRUE;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": options.cs");
    *instance = (IInspectable *)&impl->IClipboardContentOptions_iface;
    return S_OK;
}

static const IActivationFactoryVtbl factory_vtbl =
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

static IActivationFactory clipboard_options_statics = { &factory_vtbl };
IActivationFactory *clipboard_content_options_factory = &clipboard_options_statics;
