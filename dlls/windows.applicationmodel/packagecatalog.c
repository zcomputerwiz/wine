/*
 * WinRT Windows.ApplicationModel.PackageCatalog Implementation
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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
#include "appmodel.h"
#include "wine/list.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(model);

enum catalog_event
{
    CATALOG_EVENT_STAGING,
    CATALOG_EVENT_INSTALLING,
    CATALOG_EVENT_UPDATING,
    CATALOG_EVENT_UNINSTALLING,
    CATALOG_EVENT_STATUS_CHANGED,
    CATALOG_EVENT_CONTENT_GROUP_STAGING,
    CATALOG_EVENT_COUNT,
};

struct handler_entry
{
    struct list entry;
    INT64 token;
    IUnknown *handler;
};

static LONG64 next_token;

struct package_catalog
{
    IPackageCatalog IPackageCatalog_iface;
    IPackageCatalog2 IPackageCatalog2_iface;
    IPackageCatalog3 IPackageCatalog3_iface;
    IPackageCatalog4 IPackageCatalog4_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    struct list handlers[CATALOG_EVENT_COUNT];
};

static inline struct package_catalog *impl_from_IPackageCatalog( IPackageCatalog *iface )
{
    return CONTAINING_RECORD( iface, struct package_catalog, IPackageCatalog_iface );
}

static HRESULT catalog_add_handler( struct package_catalog *impl, enum catalog_event event,
                                    ITypedEventHandler_PackageCatalog_IInspectable *handler,
                                    EventRegistrationToken *token )
{
    struct handler_entry *entry;

    if (!token) return E_POINTER;
    token->value = 0;
    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->handler = (IUnknown *)handler;
    IUnknown_AddRef( entry->handler );
    entry->token = InterlockedIncrement64( &next_token );
    EnterCriticalSection( &impl->cs );
    list_add_tail( &impl->handlers[event], &entry->entry );
    LeaveCriticalSection( &impl->cs );
    token->value = entry->token;
    return S_OK;
}

static HRESULT catalog_remove_handler( struct package_catalog *impl, enum catalog_event event,
                                       EventRegistrationToken token )
{
    struct handler_entry *entry;
    IUnknown *handler = NULL;

    EnterCriticalSection( &impl->cs );
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers[event], struct handler_entry, entry )
    {
        if (entry->token != token.value) continue;
        list_remove( &entry->entry );
        handler = entry->handler;
        free( entry );
        break;
    }
    LeaveCriticalSection( &impl->cs );
    if (handler) IUnknown_Release( handler );
    return S_OK;
}

static void handler_list_clear( struct list *list )
{
    struct handler_entry *entry, *next;

    LIST_FOR_EACH_ENTRY_SAFE( entry, next, list, struct handler_entry, entry )
    {
        list_remove( &entry->entry );
        IUnknown_Release( entry->handler );
        free( entry );
    }
}

static HRESULT WINAPI catalog_QueryInterface( IPackageCatalog *iface, REFIID iid, void **out )
{
    struct package_catalog *impl = impl_from_IPackageCatalog( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IPackageCatalog ))
        *out = &impl->IPackageCatalog_iface;
    else if (IsEqualGUID( iid, &IID_IPackageCatalog2 ))
        *out = &impl->IPackageCatalog2_iface;
    else if (IsEqualGUID( iid, &IID_IPackageCatalog3 ))
        *out = &impl->IPackageCatalog3_iface;
    else if (IsEqualGUID( iid, &IID_IPackageCatalog4 ))
        *out = &impl->IPackageCatalog4_iface;

    if (*out)
    {
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI catalog_AddRef( IPackageCatalog *iface )
{
    struct package_catalog *impl = impl_from_IPackageCatalog( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI catalog_Release( IPackageCatalog *iface )
{
    struct package_catalog *impl = impl_from_IPackageCatalog( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    unsigned int i;

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        for (i = 0; i < CATALOG_EVENT_COUNT; i++)
            handler_list_clear( &impl->handlers[i] );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI catalog_GetIids( IPackageCatalog *iface, ULONG *iid_count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!(list = CoTaskMemAlloc( 4 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IPackageCatalog;
    list[1] = IID_IPackageCatalog2;
    list[2] = IID_IPackageCatalog3;
    list[3] = IID_IPackageCatalog4;
    *iid_count = 4;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI catalog_GetRuntimeClassName( IPackageCatalog *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_PackageCatalog;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI catalog_GetTrustLevel( IPackageCatalog *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

/* ---- IPackageCatalog ---- */

static HRESULT WINAPI catalog_add_PackageStaging( IPackageCatalog *iface,
                                                  ITypedEventHandler_PackageCatalog_IInspectable *handler,
                                                  EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return catalog_add_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_STAGING, handler, token );
}

static HRESULT WINAPI catalog_remove_PackageStaging( IPackageCatalog *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return catalog_remove_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_STAGING, token );
}

static HRESULT WINAPI catalog_add_PackageInstalling( IPackageCatalog *iface,
                                                     ITypedEventHandler_PackageCatalog_IInspectable *handler,
                                                     EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return catalog_add_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_INSTALLING, handler, token );
}

static HRESULT WINAPI catalog_remove_PackageInstalling( IPackageCatalog *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return catalog_remove_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_INSTALLING, token );
}

static HRESULT WINAPI catalog_add_PackageUpdating( IPackageCatalog *iface,
                                                   ITypedEventHandler_PackageCatalog_IInspectable *handler,
                                                   EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return catalog_add_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_UPDATING, handler, token );
}

static HRESULT WINAPI catalog_remove_PackageUpdating( IPackageCatalog *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return catalog_remove_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_UPDATING, token );
}

static HRESULT WINAPI catalog_add_PackageUninstalling( IPackageCatalog *iface,
                                                       ITypedEventHandler_PackageCatalog_IInspectable *handler,
                                                       EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return catalog_add_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_UNINSTALLING, handler, token );
}

static HRESULT WINAPI catalog_remove_PackageUninstalling( IPackageCatalog *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return catalog_remove_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_UNINSTALLING, token );
}

static HRESULT WINAPI catalog_add_PackageStatusChanged( IPackageCatalog *iface,
                                                        ITypedEventHandler_PackageCatalog_IInspectable *handler,
                                                        EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return catalog_add_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_STATUS_CHANGED, handler, token );
}

static HRESULT WINAPI catalog_remove_PackageStatusChanged( IPackageCatalog *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return catalog_remove_handler( impl_from_IPackageCatalog( iface ), CATALOG_EVENT_STATUS_CHANGED, token );
}

static const struct IPackageCatalogVtbl catalog_vtbl =
{
    catalog_QueryInterface,
    catalog_AddRef,
    catalog_Release,
    /* IInspectable methods */
    catalog_GetIids,
    catalog_GetRuntimeClassName,
    catalog_GetTrustLevel,
    /* IPackageCatalog methods */
    catalog_add_PackageStaging,
    catalog_remove_PackageStaging,
    catalog_add_PackageInstalling,
    catalog_remove_PackageInstalling,
    catalog_add_PackageUpdating,
    catalog_remove_PackageUpdating,
    catalog_add_PackageUninstalling,
    catalog_remove_PackageUninstalling,
    catalog_add_PackageStatusChanged,
    catalog_remove_PackageStatusChanged,
};

/* ---- IPackageCatalog2 ---- */

DEFINE_IINSPECTABLE( catalog2, IPackageCatalog2, struct package_catalog, IPackageCatalog_iface )

static HRESULT WINAPI catalog2_add_PackageContentGroupStaging(
    IPackageCatalog2 *iface, ITypedEventHandler_PackageCatalog_IInspectable *handler,
    EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return catalog_add_handler( impl_from_IPackageCatalog2( iface ),
                                CATALOG_EVENT_CONTENT_GROUP_STAGING, handler, token );
}

static HRESULT WINAPI catalog2_remove_PackageContentGroupStaging( IPackageCatalog2 *iface,
                                                                  EventRegistrationToken token )
{
    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return catalog_remove_handler( impl_from_IPackageCatalog2( iface ),
                                   CATALOG_EVENT_CONTENT_GROUP_STAGING, token );
}

static HRESULT WINAPI catalog2_AddOptionalPackageAsync(
    IPackageCatalog2 *iface, HSTRING optional_package_family_name,
    IAsyncOperation_PackageCatalogAddOptionalPackageResult **operation )
{
    FIXME( "iface %p, optional_package_family_name %s, operation %p stub!\n",
           iface, debugstr_hstring( optional_package_family_name ), operation );
    return E_NOTIMPL;
}

static const struct IPackageCatalog2Vtbl catalog2_vtbl =
{
    catalog2_QueryInterface,
    catalog2_AddRef,
    catalog2_Release,
    /* IInspectable methods */
    catalog2_GetIids,
    catalog2_GetRuntimeClassName,
    catalog2_GetTrustLevel,
    /* IPackageCatalog2 methods */
    catalog2_add_PackageContentGroupStaging,
    catalog2_remove_PackageContentGroupStaging,
    catalog2_AddOptionalPackageAsync,
};

/* ---- IPackageCatalog3 ---- */

DEFINE_IINSPECTABLE( catalog3, IPackageCatalog3, struct package_catalog, IPackageCatalog_iface )

static HRESULT WINAPI catalog3_RemoveOptionalPackagesAsync(
    IPackageCatalog3 *iface, IIterable_HSTRING *optional_package_family_names,
    IAsyncOperation_PackageCatalogRemoveOptionalPackagesResult **operation )
{
    FIXME( "iface %p, optional_package_family_names %p, operation %p stub!\n",
           iface, optional_package_family_names, operation );
    return E_NOTIMPL;
}

static const struct IPackageCatalog3Vtbl catalog3_vtbl =
{
    catalog3_QueryInterface,
    catalog3_AddRef,
    catalog3_Release,
    /* IInspectable methods */
    catalog3_GetIids,
    catalog3_GetRuntimeClassName,
    catalog3_GetTrustLevel,
    /* IPackageCatalog3 methods */
    catalog3_RemoveOptionalPackagesAsync,
};

/* ---- IPackageCatalog4 ---- */

DEFINE_IINSPECTABLE( catalog4, IPackageCatalog4, struct package_catalog, IPackageCatalog_iface )

static HRESULT WINAPI catalog4_AddResourcePackageAsync( IPackageCatalog4 *iface,
                                                        HSTRING resource_package_family_name,
                                                        HSTRING resource_id, UINT32 options,
                                                        IInspectable **operation )
{
    FIXME( "iface %p, family %s, resource_id %s, options %#x, operation %p stub!\n",
           iface, debugstr_hstring( resource_package_family_name ),
           debugstr_hstring( resource_id ), options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI catalog4_RemoveResourcePackagesAsync(
    IPackageCatalog4 *iface, IIterable_Package *resource_packages,
    IAsyncOperation_PackageCatalogRemoveResourcePackagesResult **operation )
{
    FIXME( "iface %p, resource_packages %p, operation %p stub!\n",
           iface, resource_packages, operation );
    return E_NOTIMPL;
}

static const struct IPackageCatalog4Vtbl catalog4_vtbl =
{
    catalog4_QueryInterface,
    catalog4_AddRef,
    catalog4_Release,
    /* IInspectable methods */
    catalog4_GetIids,
    catalog4_GetRuntimeClassName,
    catalog4_GetTrustLevel,
    /* IPackageCatalog4 methods */
    catalog4_AddResourcePackageAsync,
    catalog4_RemoveResourcePackagesAsync,
};

static HRESULT package_catalog_create( IPackageCatalog **out )
{
    struct package_catalog *impl;
    unsigned int i;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IPackageCatalog_iface.lpVtbl = &catalog_vtbl;
    impl->IPackageCatalog2_iface.lpVtbl = &catalog2_vtbl;
    impl->IPackageCatalog3_iface.lpVtbl = &catalog3_vtbl;
    impl->IPackageCatalog4_iface.lpVtbl = &catalog4_vtbl;
    impl->ref = 1;
    for (i = 0; i < CATALOG_EVENT_COUNT; i++)
        list_init( &impl->handlers[i] );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": package_catalog.cs");

    *out = &impl->IPackageCatalog_iface;
    return S_OK;
}

/* ---- statics ---- */

struct package_catalog_statics
{
    IActivationFactory IActivationFactory_iface;
    IPackageCatalogStatics IPackageCatalogStatics_iface;
    IPackageCatalogStatics2 IPackageCatalogStatics2_iface;
    LONG ref;
};

static inline struct package_catalog_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct package_catalog_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct package_catalog_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IPackageCatalogStatics ))
        *out = &impl->IPackageCatalogStatics_iface;
    else if (IsEqualGUID( iid, &IID_IPackageCatalogStatics2 ))
        *out = &impl->IPackageCatalogStatics2_iface;

    if (*out)
    {
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct package_catalog_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct package_catalog_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IPackageCatalogStatics;
    list[1] = IID_IPackageCatalogStatics2;
    *iid_count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_PackageCatalog;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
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

DEFINE_IINSPECTABLE( statics, IPackageCatalogStatics, struct package_catalog_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_OpenForCurrentPackage( IPackageCatalogStatics *iface, IPackageCatalog **value )
{
    UINT32 length = 0;
    LONG err;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if ((err = GetCurrentPackageFullName( &length, NULL )) == APPMODEL_ERROR_NO_PACKAGE) return HRESULT_FROM_WIN32( err );
    return package_catalog_create( value );
}

static HRESULT WINAPI statics_OpenForCurrentUser( IPackageCatalogStatics *iface, IPackageCatalog **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return package_catalog_create( value );
}

static const struct IPackageCatalogStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IPackageCatalogStatics methods */
    statics_OpenForCurrentPackage,
    statics_OpenForCurrentUser,
};

DEFINE_IINSPECTABLE( statics2, IPackageCatalogStatics2, struct package_catalog_statics, IActivationFactory_iface )

static HRESULT WINAPI statics2_OpenForPackage( IPackageCatalogStatics2 *iface, IPackage *package,
                                               IPackageCatalog **value )
{
    TRACE( "iface %p, package %p, value %p.\n", iface, package, value );
    return package_catalog_create( value );
}

static const struct IPackageCatalogStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    /* IInspectable methods */
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    /* IPackageCatalogStatics2 methods */
    statics2_OpenForPackage,
};

static struct package_catalog_statics package_catalog_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    {&statics2_vtbl},
    1,
};

IActivationFactory *package_catalog_factory = &package_catalog_statics.IActivationFactory_iface;
