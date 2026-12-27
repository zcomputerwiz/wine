/*
 * WinRT Windows.ApplicationModel.Store.Preview.InstallControl.AppInstallManager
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(installservice);

#include "wine/winrt_events.h"
#define WINRT_VECTOR_INSPECTABLE
#include "wine/winrt_vector.h"

static const struct winrt_vector_iids item_view_iids =
{
    .iterable = &IID_IIterable_AppInstallItem,
    .iterator = &IID_IIterator_AppInstallItem,
    .view = &IID_IVectorView_AppInstallItem,
    .type = L"Windows.ApplicationModel.Store.Preview.InstallControl.AppInstallItem",
};

/* nothing is ever being installed */
static HRESULT empty_view_create( IVectorView_AppInstallItem **out )
{
    return winrt_vector_view_inspectable_create( &item_view_iids, NULL, 0, (void **)out );
}

/* Nobody looks for updates here. "None found" would tell the user that everything is up to date, so the searches end
 * with an error, as they do when the servers cannot be asked. */
static HRESULT search_for_update_async( IAsyncOperation_AppInstallItem **operation )
{
    FIXME( "Updates are not looked for.\n" );
    return async_app_install_item_completed( NULL, E_NOTIMPL, operation );
}

static HRESULT search_for_all_updates_async( IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    FIXME( "Updates are not looked for.\n" );
    return async_app_install_item_view_completed( NULL, E_NOTIMPL, operation );
}

/* ---- AppInstallManager ---- */

struct app_install_manager
{
    IAppInstallManager IAppInstallManager_iface;
    IAppInstallManager2 IAppInstallManager2_iface;
    IAppInstallManager3 IAppInstallManager3_iface;
    IAppInstallManager4 IAppInstallManager4_iface;
    IAppInstallManager5 IAppInstallManager5_iface;
    IAppInstallManager6 IAppInstallManager6_iface;
    IAppInstallManager7 IAppInstallManager7_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    struct list completed_handlers;
    struct list status_changed_handlers;
    HSTRING acquisition_identity;
};

static inline struct app_install_manager *impl_from_IAppInstallManager( IAppInstallManager *iface )
{
    return CONTAINING_RECORD( iface, struct app_install_manager, IAppInstallManager_iface );
}

static HRESULT WINAPI manager_QueryInterface( IAppInstallManager *iface, REFIID iid, void **out )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAppInstallManager ))
        *out = &impl->IAppInstallManager_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstallManager2 ))
        *out = &impl->IAppInstallManager2_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstallManager3 ))
        *out = &impl->IAppInstallManager3_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstallManager4 ))
        *out = &impl->IAppInstallManager4_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstallManager5 ))
        *out = &impl->IAppInstallManager5_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstallManager6 ))
        *out = &impl->IAppInstallManager6_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstallManager7 ))
        *out = &impl->IAppInstallManager7_iface;

    if (*out)
    {
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI manager_AddRef( IAppInstallManager *iface )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI manager_Release( IAppInstallManager *iface )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        winrt_event_clear( &impl->completed_handlers );
        winrt_event_clear( &impl->status_changed_handlers );
        WindowsDeleteString( impl->acquisition_identity );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI manager_GetIids( IAppInstallManager *iface, ULONG *iid_count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!(list = CoTaskMemAlloc( 7 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IAppInstallManager;
    list[1] = IID_IAppInstallManager2;
    list[2] = IID_IAppInstallManager3;
    list[3] = IID_IAppInstallManager4;
    list[4] = IID_IAppInstallManager5;
    list[5] = IID_IAppInstallManager6;
    list[6] = IID_IAppInstallManager7;
    *iid_count = 7;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI manager_GetRuntimeClassName( IAppInstallManager *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_Store_Preview_InstallControl_AppInstallManager;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI manager_GetTrustLevel( IAppInstallManager *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

/* ---- IAppInstallManager ---- */

static HRESULT WINAPI manager_get_AppInstallItems( IAppInstallManager *iface,
                                                   IVectorView_AppInstallItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return empty_view_create( value );
}

static HRESULT WINAPI manager_Cancel( IAppInstallManager *iface, HSTRING product_id )
{
    FIXME( "iface %p, product_id %s stub!\n", iface, debugstr_hstring( product_id ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_Pause( IAppInstallManager *iface, HSTRING product_id )
{
    FIXME( "iface %p, product_id %s stub!\n", iface, debugstr_hstring( product_id ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_Restart( IAppInstallManager *iface, HSTRING product_id )
{
    FIXME( "iface %p, product_id %s stub!\n", iface, debugstr_hstring( product_id ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_add_ItemCompleted(
    IAppInstallManager *iface,
    ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs *handler,
    EventRegistrationToken *token )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return winrt_event_add_cs( &impl->completed_handlers, &impl->cs, 0, (IUnknown *)handler, token );
}

static HRESULT WINAPI manager_remove_ItemCompleted( IAppInstallManager *iface, EventRegistrationToken token )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );

    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return winrt_event_remove_cs( &impl->completed_handlers, &impl->cs, 0, token );
}

static HRESULT WINAPI manager_add_ItemStatusChanged(
    IAppInstallManager *iface,
    ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs *handler,
    EventRegistrationToken *token )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return winrt_event_add_cs( &impl->status_changed_handlers, &impl->cs, 0, (IUnknown *)handler, token );
}

static HRESULT WINAPI manager_remove_ItemStatusChanged( IAppInstallManager *iface, EventRegistrationToken token )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );

    TRACE( "iface %p, token %I64d.\n", iface, token.value );
    return winrt_event_remove_cs( &impl->status_changed_handlers, &impl->cs, 0, token );
}

static HRESULT WINAPI manager_get_AutoUpdateSetting( IAppInstallManager *iface, INT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = 0; /* AutoUpdateSetting_Disabled: nothing updates applications by itself */
    return S_OK;
}

static HRESULT WINAPI manager_put_AutoUpdateSetting( IAppInstallManager *iface, INT32 value )
{
    FIXME( "iface %p, value %d stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_get_AcquisitionIdentity( IAppInstallManager *iface, HSTRING *value )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    hr = WindowsDuplicateString( impl->acquisition_identity, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI manager_put_AcquisitionIdentity( IAppInstallManager *iface, HSTRING value )
{
    struct app_install_manager *impl = impl_from_IAppInstallManager( iface );
    HSTRING copy, old;
    HRESULT hr;

    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    if (FAILED( hr = WindowsDuplicateString( value, &copy ) )) return hr;
    EnterCriticalSection( &impl->cs );
    old = impl->acquisition_identity;
    impl->acquisition_identity = copy;
    LeaveCriticalSection( &impl->cs );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI manager_GetIsApplicableAsync( IAppInstallManager *iface, HSTRING product_id, HSTRING sku_id,
                                                    IAsyncOperation_boolean **operation )
{
    FIXME( "iface %p, product_id %s, sku_id %s, operation %p stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( sku_id ), operation );
    return E_NOTIMPL;    /* the Store's servers know, nobody here */
}

static HRESULT WINAPI manager_StartAppInstallAsync( IAppInstallManager *iface, HSTRING product_id, HSTRING sku_id,
                                                    boolean repair, boolean force_non_removable,
                                                    IAsyncOperation_AppInstallItem **operation )
{
    FIXME( "iface %p, product_id %s, sku_id %s, repair %d, force %d, operation %p stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( sku_id ),
           repair, force_non_removable, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_UpdateAppByPackageFamilyNameAsync( IAppInstallManager *iface, HSTRING pfn,
                                                                 IAsyncOperation_AppInstallItem **operation )
{
    FIXME( "iface %p, pfn %s, operation %p stub!\n", iface, debugstr_hstring( pfn ), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_SearchForUpdatesAsync( IAppInstallManager *iface, HSTRING product_id, HSTRING sku_id,
                                                     IAsyncOperation_AppInstallItem **operation )
{
    TRACE( "iface %p, product_id %s, sku_id %s, operation %p.\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( sku_id ), operation );
    return search_for_update_async( operation );
}

static HRESULT WINAPI manager_SearchForAllUpdatesAsync( IAppInstallManager *iface,
                                                        IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );
    return search_for_all_updates_async( operation );
}

static HRESULT WINAPI manager_IsStoreBlockedByPolicyAsync( IAppInstallManager *iface, HSTRING client_name,
                                                           HSTRING client_publisher,
                                                           IAsyncOperation_boolean **operation )
{
    TRACE( "iface %p, client_name %s, client_publisher %s, operation %p.\n",
           iface, debugstr_hstring( client_name ), debugstr_hstring( client_publisher ), operation );
    /* FIXME: the policy RemoveWindowsStore; it matters once the Store can install something */
    return async_bool_completed( FALSE, S_OK, operation );
}

/* May a product or package of the Store be installed? This is the one place that decides it. "No" as long as this manager
 * installs nothing: "yes" would offer an installation that cannot follow. When it installs, the policies decide
 * (WineExplorer docs/OPEN_STEPS.md OS-148: RemoveWindowsStore, RequirePrivateStoreOnly). */
static HRESULT allowed_to_install_async( IAsyncOperation_boolean **operation )
{
    return async_bool_completed( FALSE, S_OK, operation );
}

static HRESULT WINAPI manager_GetIsAppAllowedToInstallAsync( IAppInstallManager *iface, HSTRING product_id,
                                                             IAsyncOperation_boolean **operation )
{
    TRACE( "iface %p, product_id %s, operation %p.\n",
           iface, debugstr_hstring( product_id ), operation );
    return allowed_to_install_async( operation );
}

static const struct IAppInstallManagerVtbl manager_vtbl =
{
    manager_QueryInterface,
    manager_AddRef,
    manager_Release,
    /* IInspectable methods */
    manager_GetIids,
    manager_GetRuntimeClassName,
    manager_GetTrustLevel,
    /* IAppInstallManager methods */
    manager_get_AppInstallItems,
    manager_Cancel,
    manager_Pause,
    manager_Restart,
    manager_add_ItemCompleted,
    manager_remove_ItemCompleted,
    manager_add_ItemStatusChanged,
    manager_remove_ItemStatusChanged,
    manager_get_AutoUpdateSetting,
    manager_put_AutoUpdateSetting,
    manager_get_AcquisitionIdentity,
    manager_put_AcquisitionIdentity,
    manager_GetIsApplicableAsync,
    manager_StartAppInstallAsync,
    manager_UpdateAppByPackageFamilyNameAsync,
    manager_SearchForUpdatesAsync,
    manager_SearchForAllUpdatesAsync,
    manager_IsStoreBlockedByPolicyAsync,
    manager_GetIsAppAllowedToInstallAsync,
};

/* ---- IAppInstallManager2 ---- */

DEFINE_IINSPECTABLE( manager2, IAppInstallManager2, struct app_install_manager, IAppInstallManager_iface )

static HRESULT WINAPI manager2_StartAppInstallWithTelemetryAsync( IAppInstallManager2 *iface, HSTRING product_id,
                                                                  HSTRING sku_id, boolean repair,
                                                                  boolean force_non_removable, HSTRING catalog_id,
                                                                  HSTRING bundle_id, HSTRING correlation_vector,
                                                                  IAsyncOperation_AppInstallItem **operation )
{
    FIXME( "iface %p, product_id %s, sku_id %s, repair %d, force %d, catalog_id %s, bundle_id %s, cv %s, operation %p stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( sku_id ), repair, force_non_removable,
           debugstr_hstring( catalog_id ), debugstr_hstring( bundle_id ),
           debugstr_hstring( correlation_vector ), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager2_UpdateAppByPackageFamilyNameWithTelemetryAsync(
    IAppInstallManager2 *iface, HSTRING pfn, HSTRING correlation_vector,
    IAsyncOperation_AppInstallItem **operation )
{
    FIXME( "iface %p, pfn %s, cv %s, operation %p stub!\n",
           iface, debugstr_hstring( pfn ), debugstr_hstring( correlation_vector ), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager2_SearchForUpdatesWithTelemetryAsync( IAppInstallManager2 *iface, HSTRING product_id,
                                                                   HSTRING sku_id, HSTRING catalog_id,
                                                                   HSTRING correlation_vector,
                                                                   IAsyncOperation_AppInstallItem **operation )
{
    TRACE( "iface %p, product_id %s, sku_id %s, catalog_id %s, cv %s, operation %p.\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( sku_id ),
           debugstr_hstring( catalog_id ), debugstr_hstring( correlation_vector ), operation );
    return search_for_update_async( operation );
}

static HRESULT WINAPI manager2_SearchForAllUpdatesWithTelemetryAsync(
    IAppInstallManager2 *iface, HSTRING correlation_vector,
    IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    TRACE( "iface %p, cv %s, operation %p.\n", iface, debugstr_hstring( correlation_vector ), operation );
    return search_for_all_updates_async( operation );
}

static HRESULT WINAPI manager2_GetIsAppAllowedToInstallWithTelemetryAsync( IAppInstallManager2 *iface,
                                                                           HSTRING product_id, HSTRING sku_id,
                                                                           HSTRING catalog_id,
                                                                           HSTRING correlation_vector,
                                                                           IAsyncOperation_boolean **operation )
{
    TRACE( "iface %p, product_id %s, sku_id %s, catalog_id %s, cv %s, operation %p.\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( sku_id ),
           debugstr_hstring( catalog_id ), debugstr_hstring( correlation_vector ), operation );
    return allowed_to_install_async( operation );
}

static HRESULT WINAPI manager2_CancelWithTelemetry( IAppInstallManager2 *iface, HSTRING product_id,
                                                    HSTRING correlation_vector )
{
    FIXME( "iface %p, product_id %s, cv %s stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( correlation_vector ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager2_PauseWithTelemetry( IAppInstallManager2 *iface, HSTRING product_id,
                                                   HSTRING correlation_vector )
{
    FIXME( "iface %p, product_id %s, cv %s stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( correlation_vector ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager2_RestartWithTelemetry( IAppInstallManager2 *iface, HSTRING product_id,
                                                     HSTRING correlation_vector )
{
    FIXME( "iface %p, product_id %s, cv %s stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( correlation_vector ) );
    return E_NOTIMPL;
}

static const struct IAppInstallManager2Vtbl manager2_vtbl =
{
    manager2_QueryInterface,
    manager2_AddRef,
    manager2_Release,
    /* IInspectable methods */
    manager2_GetIids,
    manager2_GetRuntimeClassName,
    manager2_GetTrustLevel,
    /* IAppInstallManager2 methods */
    manager2_StartAppInstallWithTelemetryAsync,
    manager2_UpdateAppByPackageFamilyNameWithTelemetryAsync,
    manager2_SearchForUpdatesWithTelemetryAsync,
    manager2_SearchForAllUpdatesWithTelemetryAsync,
    manager2_GetIsAppAllowedToInstallWithTelemetryAsync,
    manager2_CancelWithTelemetry,
    manager2_PauseWithTelemetry,
    manager2_RestartWithTelemetry,
};

/* ---- IAppInstallManager3 ---- */

DEFINE_IINSPECTABLE( manager3, IAppInstallManager3, struct app_install_manager, IAppInstallManager_iface )

static HRESULT WINAPI manager3_StartProductInstallAsync( IAppInstallManager3 *iface, HSTRING product_id,
                                                         HSTRING catalog_id, HSTRING flight_id, HSTRING client_id,
                                                         boolean repair, boolean force_non_removable,
                                                         HSTRING correlation_vector, IPackageVolume *target_volume,
                                                         IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    FIXME( "iface %p, product_id %s, catalog_id %s, flight_id %s, client_id %s, repair %d, force %d, cv %s, volume %p, operation %p stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( catalog_id ),
           debugstr_hstring( flight_id ), debugstr_hstring( client_id ),
           repair, force_non_removable, debugstr_hstring( correlation_vector ), target_volume, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager3_StartProductInstallForUserAsync( IAppInstallManager3 *iface, IUser *user,
                                                                HSTRING product_id, HSTRING catalog_id,
                                                                HSTRING flight_id, HSTRING client_id, boolean repair,
                                                                boolean force_non_removable, HSTRING correlation_vector,
                                                                IPackageVolume *target_volume,
                                                                IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    FIXME( "iface %p, user %p, product_id %s, catalog_id %s, flight_id %s, client_id %s, repair %d, force %d, cv %s, volume %p, operation %p stub!\n",
           iface, user, debugstr_hstring( product_id ), debugstr_hstring( catalog_id ),
           debugstr_hstring( flight_id ), debugstr_hstring( client_id ),
           repair, force_non_removable, debugstr_hstring( correlation_vector ), target_volume, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager3_UpdateAppByPackageFamilyNameForUserAsync( IAppInstallManager3 *iface, IUser *user,
                                                                         HSTRING pfn, HSTRING correlation_vector,
                                                                         IAsyncOperation_AppInstallItem **operation )
{
    FIXME( "iface %p, user %p, pfn %s, cv %s, operation %p stub!\n",
           iface, user, debugstr_hstring( pfn ), debugstr_hstring( correlation_vector ), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager3_SearchForUpdatesForUserAsync( IAppInstallManager3 *iface, IUser *user,
                                                             HSTRING product_id, HSTRING sku_id,
                                                             HSTRING catalog_id, HSTRING correlation_vector,
                                                             IAsyncOperation_AppInstallItem **operation )
{
    TRACE( "iface %p, user %p, product_id %s, sku_id %s, catalog_id %s, cv %s, operation %p.\n",
           iface, user, debugstr_hstring( product_id ), debugstr_hstring( sku_id ),
           debugstr_hstring( catalog_id ), debugstr_hstring( correlation_vector ), operation );
    return search_for_update_async( operation );
}

static HRESULT WINAPI manager3_SearchForAllUpdatesForUserAsync(
    IAppInstallManager3 *iface, IUser *user, HSTRING correlation_vector,
    IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    TRACE( "iface %p, user %p, cv %s, operation %p.\n",
           iface, user, debugstr_hstring( correlation_vector ), operation );
    return search_for_all_updates_async( operation );
}

static HRESULT WINAPI manager3_GetIsAppAllowedToInstallForUserAsync( IAppInstallManager3 *iface, IUser *user,
                                                                     HSTRING product_id, HSTRING sku_id,
                                                                     HSTRING catalog_id, HSTRING correlation_vector,
                                                                     IAsyncOperation_boolean **operation )
{
    TRACE( "iface %p, user %p, product_id %s, sku_id %s, catalog_id %s, cv %s, operation %p.\n",
           iface, user, debugstr_hstring( product_id ), debugstr_hstring( sku_id ),
           debugstr_hstring( catalog_id ), debugstr_hstring( correlation_vector ), operation );
    return allowed_to_install_async( operation );
}

static HRESULT WINAPI manager3_GetIsApplicableForUserAsync( IAppInstallManager3 *iface, IUser *user,
                                                            HSTRING product_id, HSTRING sku_id,
                                                            IAsyncOperation_boolean **operation )
{
    FIXME( "iface %p, user %p, product_id %s, sku_id %s, operation %p stub!\n",
           iface, user, debugstr_hstring( product_id ), debugstr_hstring( sku_id ), operation );
    return E_NOTIMPL;    /* the Store's servers know, nobody here */
}

static HRESULT WINAPI manager3_MoveToFrontOfDownloadQueue( IAppInstallManager3 *iface, HSTRING product_id,
                                                           HSTRING correlation_vector )
{
    FIXME( "iface %p, product_id %s, cv %s stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( correlation_vector ) );
    return E_NOTIMPL;
}

static const struct IAppInstallManager3Vtbl manager3_vtbl =
{
    manager3_QueryInterface,
    manager3_AddRef,
    manager3_Release,
    /* IInspectable methods */
    manager3_GetIids,
    manager3_GetRuntimeClassName,
    manager3_GetTrustLevel,
    /* IAppInstallManager3 methods */
    manager3_StartProductInstallAsync,
    manager3_StartProductInstallForUserAsync,
    manager3_UpdateAppByPackageFamilyNameForUserAsync,
    manager3_SearchForUpdatesForUserAsync,
    manager3_SearchForAllUpdatesForUserAsync,
    manager3_GetIsAppAllowedToInstallForUserAsync,
    manager3_GetIsApplicableForUserAsync,
    manager3_MoveToFrontOfDownloadQueue,
};

/* ---- IAppInstallManager4 ---- */

DEFINE_IINSPECTABLE( manager4, IAppInstallManager4, struct app_install_manager, IAppInstallManager_iface )

static HRESULT WINAPI manager4_GetFreeUserEntitlementAsync( IAppInstallManager4 *iface, HSTRING store_id,
                                                            HSTRING campaign_id, HSTRING correlation_vector,
                                                            IInspectable **operation )
{
    FIXME( "iface %p, store_id %s, campaign_id %s, cv %s, operation %p stub!\n",
           iface, debugstr_hstring( store_id ), debugstr_hstring( campaign_id ),
           debugstr_hstring( correlation_vector ), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager4_GetFreeUserEntitlementForUserAsync( IAppInstallManager4 *iface, IUser *user,
                                                                   HSTRING store_id, HSTRING campaign_id,
                                                                   HSTRING correlation_vector,
                                                                   IInspectable **operation )
{
    FIXME( "iface %p, user %p, store_id %s, campaign_id %s, cv %s, operation %p stub!\n",
           iface, user, debugstr_hstring( store_id ), debugstr_hstring( campaign_id ),
           debugstr_hstring( correlation_vector ), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager4_GetFreeDeviceEntitlementAsync( IAppInstallManager4 *iface, HSTRING store_id,
                                                              HSTRING campaign_id, HSTRING correlation_vector,
                                                              IInspectable **operation )
{
    FIXME( "iface %p, store_id %s, campaign_id %s, cv %s, operation %p stub!\n",
           iface, debugstr_hstring( store_id ), debugstr_hstring( campaign_id ),
           debugstr_hstring( correlation_vector ), operation );
    return E_NOTIMPL;
}

static const struct IAppInstallManager4Vtbl manager4_vtbl =
{
    manager4_QueryInterface,
    manager4_AddRef,
    manager4_Release,
    /* IInspectable methods */
    manager4_GetIids,
    manager4_GetRuntimeClassName,
    manager4_GetTrustLevel,
    /* IAppInstallManager4 methods */
    manager4_GetFreeUserEntitlementAsync,
    manager4_GetFreeUserEntitlementForUserAsync,
    manager4_GetFreeDeviceEntitlementAsync,
};

/* ---- IAppInstallManager5 ---- */

DEFINE_IINSPECTABLE( manager5, IAppInstallManager5, struct app_install_manager, IAppInstallManager_iface )

static HRESULT WINAPI manager5_get_AppInstallItemsWithGroupSupport( IAppInstallManager5 *iface,
                                                                    IVectorView_AppInstallItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return empty_view_create( value );
}

static const struct IAppInstallManager5Vtbl manager5_vtbl =
{
    manager5_QueryInterface,
    manager5_AddRef,
    manager5_Release,
    /* IInspectable methods */
    manager5_GetIids,
    manager5_GetRuntimeClassName,
    manager5_GetTrustLevel,
    /* IAppInstallManager5 methods */
    manager5_get_AppInstallItemsWithGroupSupport,
};

/* ---- IAppInstallManager6 ---- */

DEFINE_IINSPECTABLE( manager6, IAppInstallManager6, struct app_install_manager, IAppInstallManager_iface )

static HRESULT WINAPI manager6_SearchForAllUpdatesWithUpdateOptionsAsync(
    IAppInstallManager6 *iface, HSTRING correlation_vector, HSTRING client_id, IInspectable *update_options,
    IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    TRACE( "iface %p, cv %s, client_id %s, update_options %p, operation %p.\n",
           iface, debugstr_hstring( correlation_vector ), debugstr_hstring( client_id ),
           update_options, operation );
    return search_for_all_updates_async( operation );
}

static HRESULT WINAPI manager6_SearchForAllUpdatesWithUpdateOptionsForUserAsync(
    IAppInstallManager6 *iface, IUser *user, HSTRING correlation_vector, HSTRING client_id,
    IInspectable *update_options, IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    TRACE( "iface %p, user %p, cv %s, client_id %s, update_options %p, operation %p.\n",
           iface, user, debugstr_hstring( correlation_vector ), debugstr_hstring( client_id ),
           update_options, operation );
    return search_for_all_updates_async( operation );
}

static HRESULT WINAPI manager6_SearchForUpdatesWithUpdateOptionsAsync(
    IAppInstallManager6 *iface, HSTRING product_id, HSTRING sku_id, HSTRING correlation_vector,
    HSTRING client_id, IInspectable *update_options, IAsyncOperation_AppInstallItem **operation )
{
    TRACE( "iface %p, product_id %s, sku_id %s, cv %s, client_id %s, update_options %p, operation %p.\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( sku_id ),
           debugstr_hstring( correlation_vector ), debugstr_hstring( client_id ),
           update_options, operation );
    return search_for_update_async( operation );
}

static HRESULT WINAPI manager6_SearchForUpdatesWithUpdateOptionsForUserAsync(
    IAppInstallManager6 *iface, IUser *user, HSTRING product_id, HSTRING sku_id,
    HSTRING correlation_vector, HSTRING client_id, IInspectable *update_options,
    IAsyncOperation_AppInstallItem **operation )
{
    TRACE( "iface %p, user %p, product_id %s, sku_id %s, cv %s, client_id %s, update_options %p, operation %p.\n",
           iface, user, debugstr_hstring( product_id ), debugstr_hstring( sku_id ),
           debugstr_hstring( correlation_vector ), debugstr_hstring( client_id ),
           update_options, operation );
    return search_for_update_async( operation );
}

static HRESULT WINAPI manager6_StartProductInstallWithOptionsAsync(
    IAppInstallManager6 *iface, HSTRING product_id, HSTRING flight_id, HSTRING client_id,
    HSTRING correlation_vector, IAppInstallOptions *install_options,
    IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    FIXME( "iface %p, product_id %s, flight_id %s, client_id %s, cv %s, options %p, operation %p stub!\n",
           iface, debugstr_hstring( product_id ), debugstr_hstring( flight_id ),
           debugstr_hstring( client_id ), debugstr_hstring( correlation_vector ),
           install_options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager6_StartProductInstallWithOptionsForUserAsync(
    IAppInstallManager6 *iface, IUser *user, HSTRING product_id, HSTRING flight_id, HSTRING client_id,
    HSTRING correlation_vector, IAppInstallOptions *install_options,
    IAsyncOperation_IVectorView_AppInstallItem **operation )
{
    FIXME( "iface %p, user %p, product_id %s, flight_id %s, client_id %s, cv %s, options %p, operation %p stub!\n",
           iface, user, debugstr_hstring( product_id ), debugstr_hstring( flight_id ),
           debugstr_hstring( client_id ), debugstr_hstring( correlation_vector ),
           install_options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager6_GetIsPackageIdentityAllowedToInstallAsync(
    IAppInstallManager6 *iface, HSTRING correlation_vector, HSTRING package_identity_name,
    HSTRING publisher_certificate_name, IAsyncOperation_boolean **operation )
{
    TRACE( "iface %p, cv %s, identity %s, publisher %s, operation %p.\n",
           iface, debugstr_hstring( correlation_vector ), debugstr_hstring( package_identity_name ),
           debugstr_hstring( publisher_certificate_name ), operation );
    return allowed_to_install_async( operation );
}

static HRESULT WINAPI manager6_GetIsPackageIdentityAllowedToInstallForUserAsync(
    IAppInstallManager6 *iface, IUser *user, HSTRING correlation_vector, HSTRING package_identity_name,
    HSTRING publisher_certificate_name, IAsyncOperation_boolean **operation )
{
    TRACE( "iface %p, user %p, cv %s, identity %s, publisher %s, operation %p.\n",
           iface, user, debugstr_hstring( correlation_vector ), debugstr_hstring( package_identity_name ),
           debugstr_hstring( publisher_certificate_name ), operation );
    return allowed_to_install_async( operation );
}

static const struct IAppInstallManager6Vtbl manager6_vtbl =
{
    manager6_QueryInterface,
    manager6_AddRef,
    manager6_Release,
    /* IInspectable methods */
    manager6_GetIids,
    manager6_GetRuntimeClassName,
    manager6_GetTrustLevel,
    /* IAppInstallManager6 methods */
    manager6_SearchForAllUpdatesWithUpdateOptionsAsync,
    manager6_SearchForAllUpdatesWithUpdateOptionsForUserAsync,
    manager6_SearchForUpdatesWithUpdateOptionsAsync,
    manager6_SearchForUpdatesWithUpdateOptionsForUserAsync,
    manager6_StartProductInstallWithOptionsAsync,
    manager6_StartProductInstallWithOptionsForUserAsync,
    manager6_GetIsPackageIdentityAllowedToInstallAsync,
    manager6_GetIsPackageIdentityAllowedToInstallForUserAsync,
};

/* ---- IAppInstallManager7 ---- */

DEFINE_IINSPECTABLE( manager7, IAppInstallManager7, struct app_install_manager, IAppInstallManager_iface )

static HRESULT WINAPI manager7_get_CanInstallForAllUsers( IAppInstallManager7 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static const struct IAppInstallManager7Vtbl manager7_vtbl =
{
    manager7_QueryInterface,
    manager7_AddRef,
    manager7_Release,
    /* IInspectable methods */
    manager7_GetIids,
    manager7_GetRuntimeClassName,
    manager7_GetTrustLevel,
    /* IAppInstallManager7 methods */
    manager7_get_CanInstallForAllUsers,
};

/* ---- factory ---- */

struct manager_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct manager_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct manager_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct manager_factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IActivationFactory;
    *iid_count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_Store_Preview_InstallControl_AppInstallManager;

    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct app_install_manager *impl;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppInstallManager_iface.lpVtbl = &manager_vtbl;
    impl->IAppInstallManager2_iface.lpVtbl = &manager2_vtbl;
    impl->IAppInstallManager3_iface.lpVtbl = &manager3_vtbl;
    impl->IAppInstallManager4_iface.lpVtbl = &manager4_vtbl;
    impl->IAppInstallManager5_iface.lpVtbl = &manager5_vtbl;
    impl->IAppInstallManager6_iface.lpVtbl = &manager6_vtbl;
    impl->IAppInstallManager7_iface.lpVtbl = &manager7_vtbl;
    impl->ref = 1;
    list_init( &impl->completed_handlers );
    list_init( &impl->status_changed_handlers );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": app_install_manager.cs");

    *instance = (IInspectable *)&impl->IAppInstallManager_iface;
    return S_OK;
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

static struct manager_factory manager_factory =
{
    {&factory_vtbl},
    1,
};

IActivationFactory *app_install_manager_factory = &manager_factory.IActivationFactory_iface;
