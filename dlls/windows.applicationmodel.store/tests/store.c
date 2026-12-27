/*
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
#define COBJMACROS
#include "initguid.h"
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_System
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Storage_Streams
#include "windows.storage.streams.h"
#include "windows.system.h"
#define WIDL_using_Windows_ApplicationModel_Store_Preview
#include "windows.applicationmodel.store.preview.h"

#include "wine/test.h"

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) IUnknown_Release( unk );
}

/* what Windows 10 and 11 answer: the model and manufacturer of the BIOS */
static void check_bios_string_( unsigned int line, const WCHAR *name, HSTRING str )
{
    WCHAR buffer[256];
    DWORD size = sizeof(buffer);

    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", name, RRF_RT_REG_SZ,
                      NULL, buffer, &size ))
        buffer[0] = 0;
    ok_(__FILE__, line)( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), buffer ), "got %s, expected %s.\n",
                         debugstr_hstring( str ), debugstr_w( buffer ) );
}
#define check_bios_string( name, str ) check_bios_string_( __LINE__, name, str )

#define check_policy( policy ) check_policy_( __LINE__, policy )
static void check_policy_( unsigned int line, IReference_UINT32 *policy )
{
    UINT32 value = 0xdeadbeef;
    HRESULT hr;

    ok_(__FILE__, line)( !!policy, "got no policy.\n" );
    if (!policy) return;
    hr = IReference_UINT32_get_Value( policy, &value );
    ok_(__FILE__, line)( hr == S_OK && !value, "got hr %#lx, value %u.\n", hr, value );
    IReference_UINT32_Release( policy );
}

static void test_StoreConfiguration(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_ApplicationModel_Store_Preview_StoreConfiguration;
    IStoreConfigurationStatics5 *statics5;
    IStoreConfigurationStatics4 *statics4;
    IStoreConfigurationStatics3 *statics3;
    IStoreConfigurationStatics2 *statics2;
    IStoreConfigurationStatics *statics;
    IActivationFactory *factory;
    IReference_UINT32 *policy;
    IStoreHardwareManufacturerInfo *hw_info;
    DateTime expiration;
    HSTRING str, id;
    boolean flag;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    /* on Windows the setters below would change the Store's settings and account */
    if (!winetest_platform_is_wine)
    {
        skip( "StoreConfiguration is only tested on Wine.\n" );
        IActivationFactory_Release( factory );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IStoreConfigurationStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_QueryInterface( factory, &IID_IStoreConfigurationStatics2, (void **)&statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_QueryInterface( factory, &IID_IStoreConfigurationStatics3, (void **)&statics3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_QueryInterface( factory, &IID_IStoreConfigurationStatics4, (void **)&statics4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_QueryInterface( factory, &IID_IStoreConfigurationStatics5, (void **)&statics5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    expiration.UniversalTime = 0;
    hr = IStoreConfigurationStatics_SetSystemConfiguration( statics, NULL, NULL, expiration, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IStoreConfigurationStatics_SetMobileOperatorConfiguration( statics, NULL, 0, 0 );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IStoreConfigurationStatics_SetStoreWebAccountId( statics, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );

    flag = TRUE;
    hr = IStoreConfigurationStatics_IsStoreWebAccountId( statics, NULL, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    hw_info = (void *)0xdeadbeef;
    hr = IStoreConfigurationStatics_get_HardwareManufacturerInfo( statics, &hw_info );
    ok( hr == S_OK && !!hw_info, "got hr %#lx, hw_info %p.\n", hr, hw_info );
    check_interface( hw_info, &IID_IUnknown );
    check_interface( hw_info, &IID_IInspectable );
    check_interface( hw_info, &IID_IAgileObject );
    str = (void *)0xdeadbeef;
    hr = IStoreHardwareManufacturerInfo_get_HardwareManufacturerId( hw_info, &str );
    ok( hr == S_OK && !str, "got hr %#lx, str %p.\n", hr, str );
    str = (void *)0xdeadbeef;
    hr = IStoreHardwareManufacturerInfo_get_StoreContentModifierId( hw_info, &str );
    ok( hr == S_OK && !str, "got hr %#lx, str %p.\n", hr, str );
    str = NULL;
    hr = IStoreHardwareManufacturerInfo_get_ModelName( hw_info, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_bios_string( L"SystemProductName", str );
    WindowsDeleteString( str );
    str = NULL;
    hr = IStoreHardwareManufacturerInfo_get_ManufacturerName( hw_info, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_bios_string( L"SystemManufacturer", str );
    WindowsDeleteString( str );
    IStoreHardwareManufacturerInfo_Release( hw_info );

    policy = (void *)0xdeadbeef;
    hr = IStoreConfigurationStatics2_get_PurchasePromptingPolicy( statics2, &policy );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_policy( policy );
    hr = IStoreConfigurationStatics2_put_PurchasePromptingPolicy( statics2, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );

    flag = TRUE;
    hr = IStoreConfigurationStatics3_HasStoreWebAccount( statics3, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    flag = TRUE;
    hr = IStoreConfigurationStatics3_HasStoreWebAccountForUser( statics3, NULL, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    hr = IStoreConfigurationStatics3_SetStoreWebAccountIdForUser( statics3, NULL, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    flag = TRUE;
    hr = IStoreConfigurationStatics3_IsStoreWebAccountIdForUser( statics3, NULL, NULL, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    policy = (void *)0xdeadbeef;
    hr = IStoreConfigurationStatics3_GetPurchasePromptingPolicyForUser( statics3, NULL, &policy );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    check_policy( policy );
    hr = IStoreConfigurationStatics3_SetPurchasePromptingPolicyForUser( statics3, NULL, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );

    id = (void *)0xdeadbeef;
    hr = IStoreConfigurationStatics4_GetStoreWebAccountId( statics4, &id );
    ok( hr == S_OK && !id, "got hr %#lx, id %p.\n", hr, id );
    id = (void *)0xdeadbeef;
    hr = IStoreConfigurationStatics4_GetStoreWebAccountIdForUser( statics4, NULL, &id );
    ok( hr == S_OK && !id, "got hr %#lx, id %p.\n", hr, id );
    hr = IStoreConfigurationStatics4_SetEnterpriseStoreWebAccountId( statics4, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IStoreConfigurationStatics4_SetEnterpriseStoreWebAccountIdForUser( statics4, NULL, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    id = (void *)0xdeadbeef;
    hr = IStoreConfigurationStatics4_GetEnterpriseStoreWebAccountId( statics4, &id );
    ok( hr == S_OK && !id, "got hr %#lx, id %p.\n", hr, id );
    id = (void *)0xdeadbeef;
    hr = IStoreConfigurationStatics4_GetEnterpriseStoreWebAccountIdForUser( statics4, NULL, &id );
    ok( hr == S_OK && !id, "got hr %#lx, id %p.\n", hr, id );
    flag = TRUE;
    hr = IStoreConfigurationStatics4_ShouldRestrictToEnterpriseStoreOnly( statics4, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    flag = TRUE;
    hr = IStoreConfigurationStatics4_ShouldRestrictToEnterpriseStoreOnlyForUser( statics4, NULL, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    flag = TRUE;
    hr = IStoreConfigurationStatics5_IsPinToDesktopSupported( statics5, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    flag = TRUE;
    hr = IStoreConfigurationStatics5_IsPinToTaskbarSupported( statics5, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    flag = TRUE;
    hr = IStoreConfigurationStatics5_IsPinToStartSupported( statics5, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );
    hr = IStoreConfigurationStatics5_PinToDesktop( statics5, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IStoreConfigurationStatics5_PinToDesktopForUser( statics5, NULL, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );

    IStoreConfigurationStatics5_Release( statics5 );
    IStoreConfigurationStatics4_Release( statics4 );
    IStoreConfigurationStatics3_Release( statics3 );
    IStoreConfigurationStatics2_Release( statics2 );
    IStoreConfigurationStatics_Release( statics );
    IActivationFactory_Release( factory );
}

START_TEST(store)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );

    test_StoreConfiguration();

    RoUninitialize();
}
