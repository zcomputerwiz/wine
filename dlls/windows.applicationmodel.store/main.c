/*
 * WinRT Windows.ApplicationModel.Store.Preview.StoreConfiguration Implementation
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

#include "initguid.h"
#include "private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(store);

struct store_configuration
{
    IActivationFactory IActivationFactory_iface;
    IStoreConfigurationStatics IStoreConfigurationStatics_iface;
    IStoreConfigurationStatics2 IStoreConfigurationStatics2_iface;
    IStoreConfigurationStatics3 IStoreConfigurationStatics3_iface;
    IStoreConfigurationStatics4 IStoreConfigurationStatics4_iface;
    IStoreConfigurationStatics5 IStoreConfigurationStatics5_iface;
    LONG ref;
};

static inline struct store_configuration *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct store_configuration, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct store_configuration *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IStoreConfigurationStatics ))
        *out = &impl->IStoreConfigurationStatics_iface;
    else if (IsEqualGUID( iid, &IID_IStoreConfigurationStatics2 ))
        *out = &impl->IStoreConfigurationStatics2_iface;
    else if (IsEqualGUID( iid, &IID_IStoreConfigurationStatics3 ))
        *out = &impl->IStoreConfigurationStatics3_iface;
    else if (IsEqualGUID( iid, &IID_IStoreConfigurationStatics4 ))
        *out = &impl->IStoreConfigurationStatics4_iface;
    else if (IsEqualGUID( iid, &IID_IStoreConfigurationStatics5 ))
        *out = &impl->IStoreConfigurationStatics5_iface;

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
    struct store_configuration *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct store_configuration *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    IID *list;

    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!(list = CoTaskMemAlloc( 5 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IStoreConfigurationStatics;
    list[1] = IID_IStoreConfigurationStatics2;
    list[2] = IID_IStoreConfigurationStatics3;
    list[3] = IID_IStoreConfigurationStatics4;
    list[4] = IID_IStoreConfigurationStatics5;
    *iid_count = 5;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_Store_Preview_StoreConfiguration;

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

/* ---- StoreHardwareManufacturerInfo ---- */

/* without state: what Windows answers is the system's model and manufacturer, and two catalog ids that are empty
 * unless the manufacturer has set them */

static HRESULT WINAPI hardware_info_QueryInterface( IStoreHardwareManufacturerInfo *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStoreHardwareManufacturerInfo ))
    {
        *out = iface;
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI hardware_info_AddRef( IStoreHardwareManufacturerInfo *iface )
{
    return 2;
}

static ULONG WINAPI hardware_info_Release( IStoreHardwareManufacturerInfo *iface )
{
    return 1;
}

static HRESULT WINAPI hardware_info_GetIids( IStoreHardwareManufacturerInfo *iface, ULONG *iid_count, IID **iids )
{
    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );

    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    **iids = IID_IStoreHardwareManufacturerInfo;
    *iid_count = 1;
    return S_OK;
}

static HRESULT WINAPI hardware_info_GetRuntimeClassName( IStoreHardwareManufacturerInfo *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_ApplicationModel_Store_Preview_StoreHardwareManufacturerInfo;

    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI hardware_info_GetTrustLevel( IStoreHardwareManufacturerInfo *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI hardware_info_get_HardwareManufacturerId( IStoreHardwareManufacturerInfo *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI hardware_info_get_StoreContentModifierId( IStoreHardwareManufacturerInfo *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT get_bios_string( const WCHAR *name, HSTRING *value )
{
    WCHAR buffer[256];
    DWORD size = sizeof(buffer);

    *value = NULL;
    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", name, RRF_RT_REG_SZ,
                      NULL, buffer, &size ))
        return S_OK;
    return WindowsCreateString( buffer, wcslen( buffer ), value );
}

static HRESULT WINAPI hardware_info_get_ModelName( IStoreHardwareManufacturerInfo *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_bios_string( L"SystemProductName", value );
}

static HRESULT WINAPI hardware_info_get_ManufacturerName( IStoreHardwareManufacturerInfo *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_bios_string( L"SystemManufacturer", value );
}

static const struct IStoreHardwareManufacturerInfoVtbl hardware_info_vtbl =
{
    hardware_info_QueryInterface,
    hardware_info_AddRef,
    hardware_info_Release,
    /* IInspectable methods */
    hardware_info_GetIids,
    hardware_info_GetRuntimeClassName,
    hardware_info_GetTrustLevel,
    /* IStoreHardwareManufacturerInfo methods */
    hardware_info_get_HardwareManufacturerId,
    hardware_info_get_StoreContentModifierId,
    hardware_info_get_ModelName,
    hardware_info_get_ManufacturerName,
};

static IStoreHardwareManufacturerInfo hardware_info = {&hardware_info_vtbl};

/* ---- IStoreConfigurationStatics ---- */

DEFINE_IINSPECTABLE( statics, IStoreConfigurationStatics, struct store_configuration, IActivationFactory_iface )

static HRESULT WINAPI statics_SetSystemConfiguration( IStoreConfigurationStatics *iface,
                                                        HSTRING catalog_hardware_manufacturer_id,
                                                        HSTRING catalog_store_content_modifier_id,
                                                        DateTime system_configuration_expiration,
                                                        HSTRING catalog_hardware_descriptor )
{
    FIXME( "iface %p, mfg %s, modifier %s, expiration %I64d, descriptor %s stub!\n",
           iface, debugstr_hstring( catalog_hardware_manufacturer_id ),
           debugstr_hstring( catalog_store_content_modifier_id ),
           system_configuration_expiration.UniversalTime,
           debugstr_hstring( catalog_hardware_descriptor ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_SetMobileOperatorConfiguration( IStoreConfigurationStatics *iface,
                                                                HSTRING mobile_operator_id,
                                                                UINT32 app_download_limit,
                                                                UINT32 update_download_limit )
{
    FIXME( "iface %p, operator %s, app_limit %u, update_limit %u stub!\n",
           iface, debugstr_hstring( mobile_operator_id ), app_download_limit, update_download_limit );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_SetStoreWebAccountId( IStoreConfigurationStatics *iface, HSTRING web_account_id )
{
    FIXME( "iface %p, web_account_id %s stub!\n", iface, debugstr_hstring( web_account_id ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_IsStoreWebAccountId( IStoreConfigurationStatics *iface,
                                                     HSTRING web_account_id, boolean *value )
{
    TRACE( "iface %p, web_account_id %s, value %p.\n", iface, debugstr_hstring( web_account_id ), value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics_get_HardwareManufacturerInfo( IStoreConfigurationStatics *iface,
                                                              IStoreHardwareManufacturerInfo **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = &hardware_info;
    return S_OK;
}

static HRESULT WINAPI statics_FilterUnsupportedSystemFeaturesAsync( IStoreConfigurationStatics *iface,
                                                                      IIterable_StoreSystemFeature *system_features,
                                                                      IAsyncOperation_IVectorView_StoreSystemFeature **operation )
{
    TRACE( "iface %p, system_features %p, operation %p.\n", iface, system_features, operation );
    return filter_system_features_async( system_features, operation );
}

static const struct IStoreConfigurationStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IStoreConfigurationStatics methods */
    statics_SetSystemConfiguration,
    statics_SetMobileOperatorConfiguration,
    statics_SetStoreWebAccountId,
    statics_IsStoreWebAccountId,
    statics_get_HardwareManufacturerInfo,
    statics_FilterUnsupportedSystemFeaturesAsync,
};

/* 0 is what Windows has while nobody is signed in to the Store and nobody has set another policy */
static HRESULT get_default_purchase_policy( IReference_UINT32 **value )
{
    static const WCHAR *name = RuntimeClass_Windows_Foundation_PropertyValue;
    IPropertyValueStatics *statics;
    IInspectable *inspectable;
    HSTRING_HEADER header;
    HSTRING str;
    HRESULT hr;

    *value = NULL;
    if (FAILED(hr = WindowsCreateStringReference( name, wcslen( name ), &header, &str ))) return hr;
    if (FAILED(hr = RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)&statics ))) return hr;
    if (SUCCEEDED(hr = IPropertyValueStatics_CreateUInt32( statics, 0, &inspectable )))
    {
        hr = IInspectable_QueryInterface( inspectable, &IID_IReference_UINT32, (void **)value );
        IInspectable_Release( inspectable );
    }
    IPropertyValueStatics_Release( statics );
    return hr;
}

/* ---- IStoreConfigurationStatics2 ---- */

DEFINE_IINSPECTABLE( statics2, IStoreConfigurationStatics2, struct store_configuration, IActivationFactory_iface )

static HRESULT WINAPI statics2_get_PurchasePromptingPolicy( IStoreConfigurationStatics2 *iface,
                                                              IReference_UINT32 **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_default_purchase_policy( value );
}

static HRESULT WINAPI statics2_put_PurchasePromptingPolicy( IStoreConfigurationStatics2 *iface,
                                                              IReference_UINT32 *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static const struct IStoreConfigurationStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    /* IInspectable methods */
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    /* IStoreConfigurationStatics2 methods */
    statics2_get_PurchasePromptingPolicy,
    statics2_put_PurchasePromptingPolicy,
};

/* ---- IStoreConfigurationStatics3 ---- */

DEFINE_IINSPECTABLE( statics3, IStoreConfigurationStatics3, struct store_configuration, IActivationFactory_iface )

static HRESULT WINAPI statics3_HasStoreWebAccount( IStoreConfigurationStatics3 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics3_HasStoreWebAccountForUser( IStoreConfigurationStatics3 *iface,
                                                            IUser *user, boolean *value )
{
    TRACE( "iface %p, user %p, value %p.\n", iface, user, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics3_GetStoreLogDataAsync( IStoreConfigurationStatics3 *iface, UINT32 options,
                                                       IAsyncOperation_IRandomAccessStreamReference **operation )
{
    FIXME( "iface %p, options %#x, operation %p stub!\n", iface, options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics3_SetStoreWebAccountIdForUser( IStoreConfigurationStatics3 *iface,
                                                              IUser *user, HSTRING web_account_id )
{
    FIXME( "iface %p, user %p, web_account_id %s stub!\n", iface, user, debugstr_hstring( web_account_id ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics3_IsStoreWebAccountIdForUser( IStoreConfigurationStatics3 *iface, IUser *user,
                                                             HSTRING web_account_id, boolean *value )
{
    TRACE( "iface %p, user %p, web_account_id %s, value %p.\n",
           iface, user, debugstr_hstring( web_account_id ), value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics3_GetPurchasePromptingPolicyForUser( IStoreConfigurationStatics3 *iface,
                                                                    IUser *user, IReference_UINT32 **value )
{
    TRACE( "iface %p, user %p, value %p.\n", iface, user, value );
    return get_default_purchase_policy( value );
}

static HRESULT WINAPI statics3_SetPurchasePromptingPolicyForUser( IStoreConfigurationStatics3 *iface,
                                                                    IUser *user, IReference_UINT32 *value )
{
    FIXME( "iface %p, user %p, value %p stub!\n", iface, user, value );
    return E_NOTIMPL;
}

static const struct IStoreConfigurationStatics3Vtbl statics3_vtbl =
{
    statics3_QueryInterface,
    statics3_AddRef,
    statics3_Release,
    /* IInspectable methods */
    statics3_GetIids,
    statics3_GetRuntimeClassName,
    statics3_GetTrustLevel,
    /* IStoreConfigurationStatics3 methods */
    statics3_HasStoreWebAccount,
    statics3_HasStoreWebAccountForUser,
    statics3_GetStoreLogDataAsync,
    statics3_SetStoreWebAccountIdForUser,
    statics3_IsStoreWebAccountIdForUser,
    statics3_GetPurchasePromptingPolicyForUser,
    statics3_SetPurchasePromptingPolicyForUser,
};

/* ---- IStoreConfigurationStatics4 ---- */

DEFINE_IINSPECTABLE( statics4, IStoreConfigurationStatics4, struct store_configuration, IActivationFactory_iface )

static HRESULT WINAPI statics4_GetStoreWebAccountId( IStoreConfigurationStatics4 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI statics4_GetStoreWebAccountIdForUser( IStoreConfigurationStatics4 *iface,
                                                              IUser *user, HSTRING *value )
{
    TRACE( "iface %p, user %p, value %p.\n", iface, user, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI statics4_SetEnterpriseStoreWebAccountId( IStoreConfigurationStatics4 *iface,
                                                                 HSTRING web_account_id )
{
    FIXME( "iface %p, web_account_id %s stub!\n", iface, debugstr_hstring( web_account_id ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics4_SetEnterpriseStoreWebAccountIdForUser( IStoreConfigurationStatics4 *iface,
                                                                        IUser *user, HSTRING web_account_id )
{
    FIXME( "iface %p, user %p, web_account_id %s stub!\n", iface, user, debugstr_hstring( web_account_id ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics4_GetEnterpriseStoreWebAccountId( IStoreConfigurationStatics4 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI statics4_GetEnterpriseStoreWebAccountIdForUser( IStoreConfigurationStatics4 *iface,
                                                                        IUser *user, HSTRING *value )
{
    TRACE( "iface %p, user %p, value %p.\n", iface, user, value );
    *value = NULL;
    return S_OK;
}

/* FIXME: the policy RequirePrivateStoreOnly; it matters once the Store can install something */
static HRESULT WINAPI statics4_ShouldRestrictToEnterpriseStoreOnly( IStoreConfigurationStatics4 *iface,
                                                                      boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics4_ShouldRestrictToEnterpriseStoreOnlyForUser( IStoreConfigurationStatics4 *iface,
                                                                             IUser *user, boolean *value )
{
    TRACE( "iface %p, user %p, value %p.\n", iface, user, value );
    *value = FALSE;
    return S_OK;
}

static const struct IStoreConfigurationStatics4Vtbl statics4_vtbl =
{
    statics4_QueryInterface,
    statics4_AddRef,
    statics4_Release,
    /* IInspectable methods */
    statics4_GetIids,
    statics4_GetRuntimeClassName,
    statics4_GetTrustLevel,
    /* IStoreConfigurationStatics4 methods */
    statics4_GetStoreWebAccountId,
    statics4_GetStoreWebAccountIdForUser,
    statics4_SetEnterpriseStoreWebAccountId,
    statics4_SetEnterpriseStoreWebAccountIdForUser,
    statics4_GetEnterpriseStoreWebAccountId,
    statics4_GetEnterpriseStoreWebAccountIdForUser,
    statics4_ShouldRestrictToEnterpriseStoreOnly,
    statics4_ShouldRestrictToEnterpriseStoreOnlyForUser,
};

/* ---- IStoreConfigurationStatics5 ---- */

DEFINE_IINSPECTABLE( statics5, IStoreConfigurationStatics5, struct store_configuration, IActivationFactory_iface )

static HRESULT WINAPI statics5_IsPinToDesktopSupported( IStoreConfigurationStatics5 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics5_IsPinToTaskbarSupported( IStoreConfigurationStatics5 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics5_IsPinToStartSupported( IStoreConfigurationStatics5 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI statics5_PinToDesktop( IStoreConfigurationStatics5 *iface, HSTRING app_package_family_name )
{
    FIXME( "iface %p, app_package_family_name %s stub!\n", iface, debugstr_hstring( app_package_family_name ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics5_PinToDesktopForUser( IStoreConfigurationStatics5 *iface, IUser *user,
                                                      HSTRING app_package_family_name )
{
    FIXME( "iface %p, user %p, app_package_family_name %s stub!\n",
           iface, user, debugstr_hstring( app_package_family_name ) );
    return E_NOTIMPL;
}

static const struct IStoreConfigurationStatics5Vtbl statics5_vtbl =
{
    statics5_QueryInterface,
    statics5_AddRef,
    statics5_Release,
    /* IInspectable methods */
    statics5_GetIids,
    statics5_GetRuntimeClassName,
    statics5_GetTrustLevel,
    /* IStoreConfigurationStatics5 methods */
    statics5_IsPinToDesktopSupported,
    statics5_IsPinToTaskbarSupported,
    statics5_IsPinToStartSupported,
    statics5_PinToDesktop,
    statics5_PinToDesktopForUser,
};

static struct store_configuration store_configuration =
{
    {&factory_vtbl},
    {&statics_vtbl},
    {&statics2_vtbl},
    {&statics3_vtbl},
    {&statics4_vtbl},
    {&statics5_vtbl},
    1,
};

static IActivationFactory *store_configuration_factory = &store_configuration.IActivationFactory_iface;

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( classid, NULL );

    TRACE( "classid %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;

    if (!wcscmp( name, RuntimeClass_Windows_ApplicationModel_Store_Preview_StoreConfiguration ))
        IActivationFactory_QueryInterface( store_configuration_factory, &IID_IActivationFactory, (void **)factory );

    if (*factory) return S_OK;
    return CLASS_E_CLASSNOTAVAILABLE;
}
