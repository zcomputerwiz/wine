/*
 * WinRT Windows.ApplicationModel.Store.Preview.InstallControl.AppInstallOptions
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

struct app_install_options
{
    IAppInstallOptions IAppInstallOptions_iface;
    IAppInstallOptions2 IAppInstallOptions2_iface;
    LONG ref;
    CRITICAL_SECTION cs;
    HSTRING catalog_id;
    boolean force_non_removable_storage;
    boolean allow_forced_app_restart;
    boolean repair;
    IPackageVolume *target_volume;
    boolean launch_after_install;
    boolean pin_to_desktop_after_install;
    boolean pin_to_start_after_install;
    boolean pin_to_taskbar_after_install;
    AppInstallationToastNotificationMode completed_toast_mode;
    AppInstallationToastNotificationMode in_progress_toast_mode;
    boolean install_for_all_users;
    boolean stage_but_do_not_install;
    HSTRING campaign_id;
    HSTRING extended_campaign_id;
};

static inline struct app_install_options *impl_from_IAppInstallOptions( IAppInstallOptions *iface )
{
    return CONTAINING_RECORD( iface, struct app_install_options, IAppInstallOptions_iface );
}

static HRESULT string_get_locked( CRITICAL_SECTION *cs, HSTRING *field, HSTRING *value )
{
    HRESULT hr;

    EnterCriticalSection( cs );
    hr = WindowsDuplicateString( *field, value );
    LeaveCriticalSection( cs );
    return hr;
}

static HRESULT string_set_locked( CRITICAL_SECTION *cs, HSTRING *field, HSTRING value )
{
    HSTRING copy, old;
    HRESULT hr;

    if (FAILED( hr = WindowsDuplicateString( value, &copy ) )) return hr;
    EnterCriticalSection( cs );
    old = *field;
    *field = copy;
    LeaveCriticalSection( cs );
    WindowsDeleteString( old );
    return S_OK;
}

static HRESULT WINAPI options_QueryInterface( IAppInstallOptions *iface, REFIID iid, void **out )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAppInstallOptions ))
        *out = &impl->IAppInstallOptions_iface;
    else if (IsEqualGUID( iid, &IID_IAppInstallOptions2 ))
        *out = &impl->IAppInstallOptions2_iface;

    if (*out)
    {
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    return E_NOINTERFACE;
}

static ULONG WINAPI options_AddRef( IAppInstallOptions *iface )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI options_Release( IAppInstallOptions *iface )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );
    if (!ref)
    {
        WindowsDeleteString( impl->catalog_id );
        WindowsDeleteString( impl->campaign_id );
        WindowsDeleteString( impl->extended_campaign_id );
        if (impl->target_volume) IPackageVolume_Release( impl->target_volume );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI options_GetIids( IAppInstallOptions *iface, ULONG *iid_count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IAppInstallOptions;
    list[1] = IID_IAppInstallOptions2;
    *iid_count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI options_GetRuntimeClassName( IAppInstallOptions *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_Store_Preview_InstallControl_AppInstallOptions;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI options_GetTrustLevel( IAppInstallOptions *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI options_get_CatalogId( IAppInstallOptions *iface, HSTRING *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return string_get_locked( &impl->cs, &impl->catalog_id, value );
}

static HRESULT WINAPI options_put_CatalogId( IAppInstallOptions *iface, HSTRING value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    return string_set_locked( &impl->cs, &impl->catalog_id, value );
}

static HRESULT WINAPI options_get_ForceUseOfNonRemovableStorage( IAppInstallOptions *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->force_non_removable_storage;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_put_ForceUseOfNonRemovableStorage( IAppInstallOptions *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->force_non_removable_storage = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_get_AllowForcedAppRestart( IAppInstallOptions *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->allow_forced_app_restart;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_put_AllowForcedAppRestart( IAppInstallOptions *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->allow_forced_app_restart = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_get_Repair( IAppInstallOptions *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->repair;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_put_Repair( IAppInstallOptions *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->repair = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_get_TargetVolume( IAppInstallOptions *iface, IPackageVolume **value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    if ((*value = impl->target_volume)) IPackageVolume_AddRef( *value );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_put_TargetVolume( IAppInstallOptions *iface, IPackageVolume *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    IPackageVolume *old;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (value) IPackageVolume_AddRef( value );
    EnterCriticalSection( &impl->cs );
    old = impl->target_volume;
    impl->target_volume = value;
    LeaveCriticalSection( &impl->cs );
    if (old) IPackageVolume_Release( old );
    return S_OK;
}

static HRESULT WINAPI options_get_LaunchAfterInstall( IAppInstallOptions *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->launch_after_install;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options_put_LaunchAfterInstall( IAppInstallOptions *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->launch_after_install = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static const struct IAppInstallOptionsVtbl options_vtbl =
{
    options_QueryInterface,
    options_AddRef,
    options_Release,
    /* IInspectable methods */
    options_GetIids,
    options_GetRuntimeClassName,
    options_GetTrustLevel,
    /* IAppInstallOptions methods */
    options_get_CatalogId,
    options_put_CatalogId,
    options_get_ForceUseOfNonRemovableStorage,
    options_put_ForceUseOfNonRemovableStorage,
    options_get_AllowForcedAppRestart,
    options_put_AllowForcedAppRestart,
    options_get_Repair,
    options_put_Repair,
    options_get_TargetVolume,
    options_put_TargetVolume,
    options_get_LaunchAfterInstall,
    options_put_LaunchAfterInstall,
};

/* ---- IAppInstallOptions2 ---- */

DEFINE_IINSPECTABLE( options2, IAppInstallOptions2, struct app_install_options, IAppInstallOptions_iface )

static HRESULT WINAPI options2_get_PinToDesktopAfterInstall( IAppInstallOptions2 *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->pin_to_desktop_after_install;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_put_PinToDesktopAfterInstall( IAppInstallOptions2 *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->pin_to_desktop_after_install = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_get_PinToStartAfterInstall( IAppInstallOptions2 *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->pin_to_start_after_install;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_put_PinToStartAfterInstall( IAppInstallOptions2 *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->pin_to_start_after_install = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_get_PinToTaskbarAfterInstall( IAppInstallOptions2 *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->pin_to_taskbar_after_install;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_put_PinToTaskbarAfterInstall( IAppInstallOptions2 *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->pin_to_taskbar_after_install = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_get_CompletedInstallToastNotificationMode( IAppInstallOptions2 *iface,
                                                                          AppInstallationToastNotificationMode *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->completed_toast_mode;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_put_CompletedInstallToastNotificationMode( IAppInstallOptions2 *iface,
                                                                          AppInstallationToastNotificationMode value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->completed_toast_mode = value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_get_InstallInProgressToastNotificationMode( IAppInstallOptions2 *iface,
                                                                           AppInstallationToastNotificationMode *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->in_progress_toast_mode;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_put_InstallInProgressToastNotificationMode( IAppInstallOptions2 *iface,
                                                                           AppInstallationToastNotificationMode value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->in_progress_toast_mode = value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_get_InstallForAllUsers( IAppInstallOptions2 *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->install_for_all_users;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_put_InstallForAllUsers( IAppInstallOptions2 *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->install_for_all_users = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_get_StageButDoNotInstall( IAppInstallOptions2 *iface, boolean *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    *value = impl->stage_but_do_not_install;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_put_StageButDoNotInstall( IAppInstallOptions2 *iface, boolean value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %d.\n", iface, value );
    EnterCriticalSection( &impl->cs );
    impl->stage_but_do_not_install = !!value;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI options2_get_CampaignId( IAppInstallOptions2 *iface, HSTRING *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return string_get_locked( &impl->cs, &impl->campaign_id, value );
}

static HRESULT WINAPI options2_put_CampaignId( IAppInstallOptions2 *iface, HSTRING value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    return string_set_locked( &impl->cs, &impl->campaign_id, value );
}

static HRESULT WINAPI options2_get_ExtendedCampaignId( IAppInstallOptions2 *iface, HSTRING *value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return string_get_locked( &impl->cs, &impl->extended_campaign_id, value );
}

static HRESULT WINAPI options2_put_ExtendedCampaignId( IAppInstallOptions2 *iface, HSTRING value )
{
    struct app_install_options *impl = impl_from_IAppInstallOptions2( iface );
    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    return string_set_locked( &impl->cs, &impl->extended_campaign_id, value );
}

static const struct IAppInstallOptions2Vtbl options2_vtbl =
{
    options2_QueryInterface,
    options2_AddRef,
    options2_Release,
    /* IInspectable methods */
    options2_GetIids,
    options2_GetRuntimeClassName,
    options2_GetTrustLevel,
    /* IAppInstallOptions2 methods */
    options2_get_PinToDesktopAfterInstall,
    options2_put_PinToDesktopAfterInstall,
    options2_get_PinToStartAfterInstall,
    options2_put_PinToStartAfterInstall,
    options2_get_PinToTaskbarAfterInstall,
    options2_put_PinToTaskbarAfterInstall,
    options2_get_CompletedInstallToastNotificationMode,
    options2_put_CompletedInstallToastNotificationMode,
    options2_get_InstallInProgressToastNotificationMode,
    options2_put_InstallInProgressToastNotificationMode,
    options2_get_InstallForAllUsers,
    options2_put_InstallForAllUsers,
    options2_get_StageButDoNotInstall,
    options2_put_StageButDoNotInstall,
    options2_get_CampaignId,
    options2_put_CampaignId,
    options2_get_ExtendedCampaignId,
    options2_put_ExtendedCampaignId,
};

struct options_factory
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct options_factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct options_factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct options_factory *impl = impl_from_IActivationFactory( iface );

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
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_Store_Preview_InstallControl_AppInstallOptions;

    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct app_install_options *impl;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppInstallOptions_iface.lpVtbl = &options_vtbl;
    impl->IAppInstallOptions2_iface.lpVtbl = &options2_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": app_install_options.cs");

    *instance = (IInspectable *)&impl->IAppInstallOptions_iface;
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

static struct options_factory options_factory =
{
    {&factory_vtbl},
    1,
};

IActivationFactory *app_install_options_factory = &options_factory.IActivationFactory_iface;
