/*
 * Copyright 2023 Rémi Bernon for CodeWeavers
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

#include <stdarg.h>
#include <stddef.h>

/* IAppCapability2 is of contract version 15 (the default of the headers is 14) */
#define WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION 0xf0000

#include "windef.h"
#include "winbase.h"

#define COBJMACROS
#include "initguid.h"
#include "winstring.h"
#include "winternl.h"
#include "roapi.h"
#include "shobjidl_core.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Security_ExchangeActiveSyncProvisioning
#include "windows.security.exchangeactivesyncprovisioning.h"
#define WIDL_using_Windows_System
#include "windows.system.h"
#define WIDL_using_Windows_Management_Policies
#include "windows.management.policies.h"
#define WIDL_using_Windows_System_Profile
#include "windows.system.profile.h"
#define WIDL_using_Windows_System_UserProfile
#include "windows.system.userprofile.h"
#define WIDL_using_Windows_UI_ViewManagement
#include "windows.ui.viewmanagement.h"
#define WIDL_using_Windows_ApplicationModel
#define WIDL_using_Windows_ApplicationModel_Activation
#define WIDL_using_Windows_ApplicationModel_Core
#include "windows.applicationmodel.core.h"
#include "windows.applicationmodel.h"
#define WIDL_using_Windows_ApplicationModel_DataTransfer
#include "windows.applicationmodel.datatransfer.h"
#define WIDL_using_Windows_ApplicationModel_UserActivities
#include "windows.applicationmodel.useractivities.h"
#define WIDL_using_Windows_UI_StartScreen
#include "windows.ui.startscreen.h"
#define WIDL_using_Windows_Devices_Input
#include "windows.devices.input.h"
#define WIDL_using_Windows_System_Display
#include "windows.system.display.h"
#define WIDL_using_Windows_System_Power
#include "windows.system.power.h"
#define WIDL_using_Windows_Management_Core
#include "windows.management.core.h"
#define WIDL_using_Windows_Security_Authorization_AppCapabilityAccess
#include "windows.security.authorization.appcapabilityaccess.h"

#include "weakreference.h"
#include "wine/test.h"

#define check_interface( a, b, c ) check_interface_( __LINE__, a, b, c, FALSE )
static void check_interface_( unsigned int line, void *iface_ptr, REFIID iid, BOOL supported, BOOL is_broken )
{
    HRESULT hr, expected_hr, broken_hr;
    IUnknown *iface = iface_ptr;
    IUnknown *unk;

    expected_hr = supported ? S_OK : E_NOINTERFACE;
    broken_hr = supported ? E_NOINTERFACE : S_OK;
    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == expected_hr || broken( is_broken && hr == broken_hr ),
                         "got hr %#lx, expected %#lx.\n", hr, expected_hr );
    if (SUCCEEDED(hr)) IUnknown_Release( unk );
}

static ULONG check_weak_reference( IActivationFactory *factory, void *instance, REFIID iid, BOOL final_release )
{
    IUnknown *object = instance, *identity, *actual, *requested = NULL;
    IWeakReference *weak = NULL, *other;
    IWeakReferenceSource *source;
    IInspectable *resolved;
    HRESULT hr;
    ULONG ref;

    if (factory)
    {
        source = (void *)0xdeadbeef;
        hr = IActivationFactory_QueryInterface( factory, &IID_IWeakReferenceSource, (void **)&source );
        ok( hr == E_NOINTERFACE && !source, "Factory QueryInterface returned %#lx, %p.\n", hr, source );
        if (SUCCEEDED(hr) && source) IWeakReferenceSource_Release( source );
    }

    hr = IUnknown_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source );
    ok( hr == S_OK, "QueryInterface returned %#lx.\n", hr );
    if (FAILED(hr))
        return IUnknown_Release( object );
    hr = IUnknown_QueryInterface( object, &IID_IUnknown, (void **)&identity );
    ok( hr == S_OK, "Object QueryInterface returned %#lx.\n", hr );
    hr = IWeakReferenceSource_QueryInterface( source, &IID_IUnknown, (void **)&actual );
    ok( hr == S_OK && actual == identity, "Source identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
    if (SUCCEEDED(hr)) IUnknown_Release( actual );

    hr = IWeakReferenceSource_GetWeakReference( source, &weak );
    ok( hr == S_OK && !!weak, "GetWeakReference returned %#lx, %p.\n", hr, weak );
    if (FAILED(hr) || !weak)
    {
        IWeakReferenceSource_Release( source );
        IUnknown_Release( identity );
        return IUnknown_Release( object );
    }
    hr = IWeakReferenceSource_GetWeakReference( source, &other );
    ok( hr == S_OK && other == weak, "GetWeakReference returned %#lx, %p, expected %p.\n", hr, other, weak );
    if (SUCCEEDED(hr)) IWeakReference_Release( other );
    IWeakReferenceSource_Release( source );

    hr = IUnknown_QueryInterface( object, iid, (void **)&requested );
    ok( hr == S_OK, "Requested interface QueryInterface returned %#lx.\n", hr );
    hr = IWeakReference_Resolve( weak, iid, &resolved );
    ok( hr == S_OK && resolved == (void *)requested, "Resolve returned %#lx, %p, expected %p.\n", hr, resolved, requested );
    if (requested) IUnknown_Release( requested );
    IUnknown_Release( identity );
    ref = IUnknown_Release( object );
    if (SUCCEEDED(hr) && resolved)
    {
        hr = IWeakReference_Resolve( weak, &IID_IUnknown, (IInspectable **)&actual );
        ok( hr == S_OK && actual == identity, "Resolve identity returned %#lx, %p, expected %p.\n", hr, actual, identity );
        if (SUCCEEDED(hr) && actual) IUnknown_Release( actual );
        ref = IInspectable_Release( resolved );
    }
    if (final_release)
    {
        resolved = (IInspectable *)0xdeadbeef;
        hr = IWeakReference_Resolve( weak, iid, &resolved );
        ok( hr == S_OK && !resolved, "Resolve after destruction returned %#lx, %p.\n", hr, resolved );
        if (SUCCEEDED(hr) && resolved && resolved != (void *)0xdeadbeef) IInspectable_Release( resolved );
    }
    IWeakReference_Release( weak );
    return ref;
}

static void test_EasClientDeviceInformation(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_Security_ExchangeActiveSyncProvisioning_EasClientDeviceInformation;
    IEasClientDeviceInformation *client_device_information;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;
    LONG ref;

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

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, FALSE );

    hr = IActivationFactory_ActivateInstance( factory, (IInspectable **)&client_device_information );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( client_device_information, &IID_IUnknown, TRUE );
    check_interface( client_device_information, &IID_IInspectable, TRUE );
    check_interface( client_device_information, &IID_IAgileObject, FALSE );

    hr = IEasClientDeviceInformation_get_OperatingSystem( client_device_information, &str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );

    hr = IEasClientDeviceInformation_get_FriendlyName( client_device_information, &str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );

    hr = IEasClientDeviceInformation_get_SystemManufacturer( client_device_information, &str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );

    hr = IEasClientDeviceInformation_get_SystemProductName( client_device_information, &str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );

    hr = IEasClientDeviceInformation_get_SystemSku( client_device_information, &str );
    ok( hr == S_OK, "got hr %#lx\n", hr );
    WindowsDeleteString( str );

    ref = check_weak_reference( factory, client_device_information, &IID_IEasClientDeviceInformation, TRUE );
    ok( ref == 0, "got ref %ld.\n", ref );

    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_AnalyticsVersionInfo(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_System_Profile_AnalyticsInfo;
    IAnalyticsInfoStatics *analytics_info_statics;
    IAnalyticsVersionInfo *analytics_version_info;
    IActivationFactory *factory;
    HSTRING str, expect_str;
    DWORD revision, size;
    WCHAR buffer[32];
    UINT64 version;
    HRESULT hr;
    INT32 res;
    LONG ref;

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

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, TRUE );

    hr = IActivationFactory_QueryInterface( factory, &IID_IAnalyticsInfoStatics, (void **)&analytics_info_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* "Unknown" unless the manufacturer has set a form */
    str = NULL;
    hr = IAnalyticsInfoStatics_get_DeviceForm( analytics_info_statics, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( WindowsGetStringLen( str ), "got an empty form.\n" );
    if (winetest_platform_is_wine)
        ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"Unknown" ), "got %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );

    hr = IAnalyticsInfoStatics_get_VersionInfo( analytics_info_statics, &analytics_version_info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( analytics_version_info, &IID_IUnknown, TRUE );
    check_interface( analytics_version_info, &IID_IInspectable, TRUE );
    check_interface( analytics_version_info, &IID_IAgileObject, TRUE );

    hr = WindowsCreateString( L"Windows.Desktop", wcslen( L"Windows.Desktop" ), &expect_str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAnalyticsVersionInfo_get_DeviceFamily( analytics_version_info, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCompareStringOrdinal( str, expect_str, &res );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !res, "got unexpected string %s.\n", debugstr_hstring(str) );
    WindowsDeleteString( str );
    WindowsDeleteString( expect_str );

    size = sizeof(revision);
    if (RegGetValueW( HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows NT\\CurrentVersion", L"UBR",
                      RRF_RT_REG_DWORD, NULL, &revision, &size ))
        revision = 0;
    version = NtCurrentTeb()->Peb->OSMajorVersion & 0xffff;
    version = (version << 16) | (NtCurrentTeb()->Peb->OSMinorVersion & 0xffff);
    version = (version << 16) | (NtCurrentTeb()->Peb->OSBuildNumber & 0xffff);
    version = (version << 16) | revision;

    res = swprintf( buffer, ARRAY_SIZE(buffer), L"%I64u", version );
    hr = WindowsCreateString( buffer, res, &expect_str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAnalyticsVersionInfo_get_DeviceFamilyVersion( analytics_version_info, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = WindowsCompareStringOrdinal( str, expect_str, &res );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !res || broken(revision == 0) /* Win11 */, "got unexpected string %s.\n", debugstr_hstring(str) );
    WindowsDeleteString( str );
    WindowsDeleteString( expect_str );

    ref = check_weak_reference( factory, analytics_version_info, &IID_IAnalyticsVersionInfo, TRUE );
    ok( ref == 0, "got ref %ld.\n", ref );

    ref = IAnalyticsInfoStatics_Release( analytics_info_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_AdvertisingManager(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_System_UserProfile_AdvertisingManager;
    IAdvertisingManagerStatics *advertising_manager_statics;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;
    LONG ref;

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

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface_( __LINE__, factory, &IID_IAgileObject, TRUE, TRUE );

    hr = IActivationFactory_QueryInterface( factory, &IID_IAdvertisingManagerStatics, (void **)&advertising_manager_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IAdvertisingManagerStatics_get_AdvertisingId( advertising_manager_statics, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );

    ref = IAdvertisingManagerStatics_Release( advertising_manager_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_ApplicationView(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_UI_ViewManagement_ApplicationView;
    IApplicationViewStatics2 *app_view_statics2;
    IActivationFactory *factory;
    IApplicationView *app_view;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (FAILED( hr ))
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, TRUE );
    check_interface( factory, &IID_IActivationFactory, TRUE );
    check_interface( factory, &IID_IApplicationViewStatics, TRUE );
    check_interface( factory, &IID_IApplicationViewStatics2, TRUE );

    /* Test IApplicationViewStatics2 */
    hr = IActivationFactory_QueryInterface( factory, &IID_IApplicationViewStatics2,
                                            (void **)&app_view_statics2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IApplicationViewStatics2_GetForCurrentView( app_view_statics2, &app_view );
    ok( hr == 0x80070490, "got hr %#lx.\n", hr );

    IApplicationViewStatics2_Release( app_view_statics2 );

    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_CoreApplication(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_ApplicationModel_Core_CoreApplication;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (FAILED( hr ))
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, TRUE );
    check_interface( factory, &IID_IActivationFactory, TRUE );

    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_DataTransferManager(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_ApplicationModel_DataTransfer_DataTransferManager;
    IDataTransferManagerStatics *statics;
    IDataTransferManager *manager;
    IActivationFactory *factory;
    HSTRING str;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (FAILED( hr ))
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown, TRUE );
    check_interface( factory, &IID_IInspectable, TRUE );
    check_interface( factory, &IID_IAgileObject, FALSE );
    check_interface( factory, &IID_IActivationFactory, TRUE );
    check_interface( factory, &IID_IDataTransferManagerInterop, TRUE );
    check_interface( factory, &IID_IDataTransferManagerStatics, TRUE );
    check_interface( factory, &IID_IDataTransferManagerStatics2, TRUE );

    hr = IActivationFactory_QueryInterface( factory, &IID_IDataTransferManagerStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    /* no view on this thread */
    manager = (void *)0xdeadbeef;
    hr = IDataTransferManagerStatics_GetForCurrentView( statics, &manager );
    ok( hr == HRESULT_FROM_WIN32( ERROR_NOT_FOUND ), "got hr %#lx.\n", hr );
    ok( !manager, "got manager %p.\n", manager );
    IDataTransferManagerStatics_Release( statics );

    IActivationFactory_Release( factory );
}

static void *get_statics( const WCHAR *class_name, REFIID iid )
{
    IActivationFactory *factory;
    HSTRING str;
    void *out = NULL;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "%s: got hr %#lx.\n", debugstr_w( class_name ), hr );
    if (hr != S_OK) return NULL;
    hr = IActivationFactory_QueryInterface( factory, iid, &out );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IActivationFactory_Release( factory );
    return out;
}

/* Education/AllowGraphingCalculator, unmanaged: a user policy (Int32, 1), without a value when read without a user */
static void check_graphing_policy( INamedPolicyData *data, IUser *expect_user )
{
    NamedPolicyKind kind = -1;
    boolean flag = 2;
    HSTRING str;
    IUser *user = (void *)0xdeadbeef;
    INT32 number = -1;
    HRESULT hr;

    hr = INamedPolicyData_get_Area( data, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"Education" ), "got area %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
    hr = INamedPolicyData_get_Name( data, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"AllowGraphingCalculator" ), "got name %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );
    hr = INamedPolicyData_get_Kind( data, &kind );
    ok( hr == S_OK && kind == NamedPolicyKind_Int32, "got hr %#lx, kind %d.\n", hr, kind );
    /* without a value, IsManaged is false but fails */
    hr = INamedPolicyData_get_IsManaged( data, &flag );
    ok( hr == (expect_user ? S_OK : E_UNEXPECTED) && !flag, "got hr %#lx, managed %d.\n", hr, flag );
    hr = INamedPolicyData_get_IsUserPolicy( data, &flag );
    ok( hr == S_OK && flag == !!expect_user, "got hr %#lx, user policy %d.\n", hr, flag );
    hr = INamedPolicyData_get_User( data, &user );
    ok( hr == S_OK && user == expect_user, "got hr %#lx, user %p.\n", hr, user );
    if (user) IUser_Release( user );
    flag = 2;
    hr = INamedPolicyData_GetBoolean( data, &flag );
    if (expect_user) ok( hr == S_OK && flag == TRUE, "got hr %#lx, value %d.\n", hr, flag );
    else ok( hr == E_UNEXPECTED, "got hr %#lx.\n", hr );
    hr = INamedPolicyData_GetInt32( data, &number );
    if (expect_user) ok( hr == S_OK && number == 1, "got hr %#lx, value %d.\n", hr, number );
    else ok( hr == E_UNEXPECTED, "got hr %#lx.\n", hr );
    if (!expect_user) check_weak_reference( NULL, data, &IID_INamedPolicyData, TRUE );
    else INamedPolicyData_Release( data );
}

/* as measured on Windows 11, whose lists have IWeakReferenceSource besides */
static void check_collection( IInspectable *object, const WCHAR *expect_name, const GUID *iid, const GUID *iid2 )
{
    BOOL found = FALSE, found2 = !iid2;
    ULONG i, count = 0;
    TrustLevel level = -1;
    IID *iids = NULL;
    HSTRING name = NULL;
    HRESULT hr;

    hr = IInspectable_GetRuntimeClassName( object, &name );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( name, NULL ), expect_name ), "got hr %#lx, name %s.\n", hr, debugstr_hstring( name ) );
    WindowsDeleteString( name );
    hr = IInspectable_GetTrustLevel( object, &level );
    ok( hr == S_OK && level == BaseTrust, "got hr %#lx, level %d.\n", hr, level );
    hr = IInspectable_GetIids( object, &count, &iids );
    ok( hr == S_OK && count, "got hr %#lx, count %lu.\n", hr, count );
    for (i = 0; i < count; i++)
    {
        if (IsEqualGUID( &iids[i], iid )) found = TRUE;
        if (iid2 && IsEqualGUID( &iids[i], iid2 )) found2 = TRUE;
    }
    ok( found && found2, "interfaces are missing in the list of %lu.\n", count );
    CoTaskMemFree( iids );
}

static void check_user_find_all( IAsyncOperation_IVectorView_User *op, IUser *expected_user )
{
    IVectorView_User *view;
    IIterable_User *iterable;
    IIterator_User *iter;
    IUser *item;
    UINT32 size;
    boolean has;
    HRESULT hr;

    hr = IAsyncOperation_IVectorView_User_GetResults( op, &view );
    ok( hr == S_OK && view, "got hr %#lx, view %p.\n", hr, view );
    IAsyncOperation_IVectorView_User_Release( op );
    if (FAILED( hr )) return;

    size = 0xdeadbeef;
    hr = IVectorView_User_get_Size( view, &size );
    ok( hr == S_OK && size == (expected_user ? 1 : 0), "got hr %#lx, size %u.\n", hr, size );
    if (expected_user)
    {
        hr = IVectorView_User_GetAt( view, 0, &item );
        ok( hr == S_OK && item == expected_user, "got hr %#lx, item %p, expected %p.\n", hr, item, expected_user );
        if (SUCCEEDED( hr )) IUser_Release( item );
        hr = IVectorView_User_GetAt( view, 1, &item );
        ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    }
    else
    {
        hr = IVectorView_User_GetAt( view, 0, &item );
        ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    }

    hr = IVectorView_User_QueryInterface( view, &IID_IIterable_User, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_User_First( iterable, &iter );
    ok( hr == S_OK && iter, "got hr %#lx, iter %p.\n", hr, iter );
    check_collection( (IInspectable *)view, L"Windows.Foundation.Collections.IVectorView`1<Windows.System.User>",
                      &IID_IVectorView_User, &IID_IIterable_User );
    check_collection( (IInspectable *)iter, L"Windows.Foundation.Collections.IIterator`1<Windows.System.User>",
                      &IID_IIterator_User, NULL );
    has = !expected_user;
    hr = IIterator_User_get_HasCurrent( iter, &has );
    ok( hr == S_OK && has == !!expected_user, "got hr %#lx, has %d.\n", hr, has );
    IIterator_User_Release( iter );
    IIterable_User_Release( iterable );
    IVectorView_User_Release( view );
}

/* a desktop has no picker to show, but an application can make one and set its properties (as on Windows 11 26300) */
static void test_UserPicker(void)
{
    IUserPickerStatics *statics;
    IActivationFactory *factory;
    IUserStatics2 *users;
    IInspectable *object;
    IUserPicker *picker;
    IUser *user, *value;
    boolean flag;
    HRESULT hr;

    if (!(statics = get_statics( L"Windows.System.UserPicker", &IID_IUserPickerStatics ))) return;
    flag = 0xcc;
    hr = IUserPickerStatics_IsSupported( statics, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, supported %d.\n", hr, flag );

    hr = IUserPickerStatics_QueryInterface( statics, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IActivationFactory_ActivateInstance( factory, &object );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( object, &IID_IUserPicker, (void **)&picker );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    flag = 0xcc;
    hr = IUserPicker_get_AllowGuestAccounts( picker, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, guests %d.\n", hr, flag );
    hr = IUserPicker_put_AllowGuestAccounts( picker, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IUserPicker_get_AllowGuestAccounts( picker, &flag );
    ok( hr == S_OK && flag == TRUE, "got hr %#lx, guests %d.\n", hr, flag );

    value = (void *)0xdeadbeef;
    hr = IUserPicker_get_SuggestedSelectedUser( picker, &value );
    ok( hr == S_OK && !value, "got hr %#lx, user %p.\n", hr, value );
    if ((users = get_statics( L"Windows.System.User", &IID_IUserStatics2 )))
    {
        hr = IUserStatics2_GetDefault( users, &user );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IUserPicker_put_SuggestedSelectedUser( picker, user );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IUserPicker_get_SuggestedSelectedUser( picker, &value );
        ok( hr == S_OK && value == user, "got hr %#lx, user %p, expected %p.\n", hr, value, user );
        if (value) IUser_Release( value );
        hr = IUserPicker_put_SuggestedSelectedUser( picker, NULL );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IUserPicker_get_SuggestedSelectedUser( picker, &value );
        ok( hr == S_OK && !value, "got hr %#lx, user %p.\n", hr, value );
        IUser_Release( user );
        IUserStatics2_Release( users );
    }

    IUserPicker_Release( picker );
    IInspectable_Release( object );
    IActivationFactory_Release( factory );
    IUserPickerStatics_Release( statics );
}

static void test_User(void)
{
    IAsyncOperation_IVectorView_User *find_op;
    INamedPolicyStatics *policies;
    IUserStatics2 *statics2;
    IUserStatics *statics;
    IUser *user = NULL, *found;
    INamedPolicyData *data;
    HSTRING id = NULL, str, area, name;
    HRESULT hr;

    if (!(statics = get_statics( L"Windows.System.User", &IID_IUserStatics ))) return;
    statics2 = get_statics( L"Windows.System.User", &IID_IUserStatics2 );
    ok( !!statics2, "no IUserStatics2.\n" );
    if (!statics2) { IUserStatics_Release( statics ); return; }
    hr = IUserStatics2_GetDefault( statics2, &user );
    ok( hr == S_OK && user, "got hr %#lx, user %p.\n", hr, user );
    IUserStatics2_Release( statics2 );
    if (!user) { IUserStatics_Release( statics ); return; }

    /* the user of an id is the same object; another or no id has none */
    hr = IUser_get_NonRoamableId( user, &id );
    ok( hr == S_OK && WindowsGetStringLen( id ), "got hr %#lx, id %s.\n", hr, debugstr_hstring( id ) );
    found = (void *)0xdeadbeef;
    hr = IUserStatics_GetFromId( statics, id, &found );
    ok( hr == S_OK && found == user, "got hr %#lx, user %p, expected %p.\n", hr, found, user );
    if (hr == S_OK && found) IUser_Release( found );
    WindowsCreateString( L"bogus", 5, &str );
    found = (void *)0xdeadbeef;
    hr = IUserStatics_GetFromId( statics, str, &found );
    ok( hr == S_OK && !found, "got hr %#lx, user %p.\n", hr, found );
    WindowsDeleteString( str );
    found = (void *)0xdeadbeef;
    hr = IUserStatics_GetFromId( statics, NULL, &found );
    ok( hr == S_OK && !found, "got hr %#lx, user %p.\n", hr, found );

    hr = IUserStatics_FindAllAsync( statics, &find_op );
    ok( hr == S_OK && find_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_user_find_all( find_op, user );
    hr = IUserStatics_FindAllAsyncByType( statics, UserType_LocalUser, &find_op );
    ok( hr == S_OK && find_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_user_find_all( find_op, user );
    hr = IUserStatics_FindAllAsyncByType( statics, UserType_RemoteUser, &find_op );
    ok( hr == S_OK && find_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_user_find_all( find_op, NULL );
    hr = IUserStatics_FindAllAsyncByTypeAndStatus( statics, UserType_LocalUser,
                                                   UserAuthenticationStatus_LocallyAuthenticated, &find_op );
    ok( hr == S_OK && find_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_user_find_all( find_op, user );
    hr = IUserStatics_FindAllAsyncByTypeAndStatus( statics, UserType_LocalUser,
                                                   UserAuthenticationStatus_Unauthenticated, &find_op );
    ok( hr == S_OK && find_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_user_find_all( find_op, NULL );

    IUserStatics_Release( statics );

    if (!(policies = get_statics( L"Windows.Management.Policies.NamedPolicy", &IID_INamedPolicyStatics ))) goto done;
    WindowsCreateString( L"Education", 9, &area );
    WindowsCreateString( L"AllowGraphingCalculator", 23, &name );
    data = NULL;
    hr = INamedPolicyStatics_GetPolicyFromPath( policies, area, name, &data );
    ok( hr == S_OK && data, "got hr %#lx, data %p.\n", hr, data );
    if (data) check_graphing_policy( data, NULL );
    data = NULL;
    hr = INamedPolicyStatics_GetPolicyFromPathForUser( policies, user, area, name, &data );
    ok( hr == S_OK && data, "got hr %#lx, data %p.\n", hr, data );
    if (data) check_graphing_policy( data, user );
    data = (void *)0xdeadbeef;
    hr = INamedPolicyStatics_GetPolicyFromPathForUser( policies, NULL, area, name, &data );
    ok( hr == E_INVALIDARG && data == (void *)0xdeadbeef, "got hr %#lx, data %p.\n", hr, data );
    WindowsDeleteString( area );
    WindowsDeleteString( name );
    WindowsCreateString( L"Bogus", 5, &area );
    WindowsCreateString( L"Nothing", 7, &name );
    data = (void *)0xdeadbeef;
    hr = INamedPolicyStatics_GetPolicyFromPath( policies, area, name, &data );
    ok( hr == E_UNEXPECTED && !data, "got hr %#lx, data %p.\n", hr, data );
    WindowsDeleteString( area );
    WindowsDeleteString( name );
    INamedPolicyStatics_Release( policies );
done:
    WindowsDeleteString( id );
    IUser_Release( user );
}

static void test_MemoryManager(void)
{
    UINT64 usage = 0, limit = 0, expected = 0;
    IMemoryManagerStatics2 *statics2;
    IMemoryManagerStatics3 *statics3;
    IMemoryManagerStatics4 *statics4;
    IMemoryManagerStatics *statics;
    IProcessMemoryReport *process;
    IAppMemoryReport *app;
    AppMemoryUsageLevel level = 0x55;
    boolean done = 2;
    HRESULT hr;

    UINT64 private_usage = 0, peak = 0, total = 0, total_limit = 0, working = 0, private_working = 0;

    /* a process without a resource policy: its commit charge against the system's commit limit */
    if (!(statics = get_statics( L"Windows.System.MemoryManager", &IID_IMemoryManagerStatics ))) return;
    hr = IMemoryManagerStatics_get_AppMemoryUsage( statics, &usage );
    ok( hr == S_OK && usage, "got hr %#lx, usage %I64u.\n", hr, usage );
    hr = IMemoryManagerStatics_get_AppMemoryUsageLimit( statics, &limit );
    ok( hr == S_OK && limit > usage, "got hr %#lx, limit %I64u.\n", hr, limit );
    /* a usage level only for a packaged process */
    hr = IMemoryManagerStatics_get_AppMemoryUsageLevel( statics, &level );
    ok( hr == HRESULT_FROM_NT( 0xc0000225 /* STATUS_NOT_FOUND */ ), "got hr %#lx, level %d.\n", hr, level );
    IMemoryManagerStatics_Release( statics );

    if (!(statics2 = get_statics( L"Windows.System.MemoryManager", &IID_IMemoryManagerStatics2 ))) return;
    hr = IMemoryManagerStatics2_GetAppMemoryReport( statics2, &app );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        IAppMemoryReport_get_PrivateCommitUsage( app, &private_usage );
        IAppMemoryReport_get_PeakPrivateCommitUsage( app, &peak );
        IAppMemoryReport_get_TotalCommitUsage( app, &total );
        IAppMemoryReport_get_TotalCommitLimit( app, &total_limit );
        ok( private_usage && private_usage <= peak && private_usage <= total, "got private %I64u, peak %I64u, total %I64u.\n",
            private_usage, peak, total );
        ok( total_limit == limit, "got limit %I64u, expected %I64u.\n", total_limit, limit );
        IAppMemoryReport_Release( app );
    }
    hr = IMemoryManagerStatics2_GetProcessMemoryReport( statics2, &process );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        IProcessMemoryReport_get_PrivateWorkingSetUsage( process, &private_working );
        IProcessMemoryReport_get_TotalWorkingSetUsage( process, &working );
        ok( private_working && private_working <= working, "got private %I64u, total %I64u.\n", private_working, working );
        IProcessMemoryReport_Release( process );
    }
    IMemoryManagerStatics2_Release( statics2 );

    /* the limit cannot be set, and none is expected */
    if ((statics3 = get_statics( L"Windows.System.MemoryManager", &IID_IMemoryManagerStatics3 )))
    {
        hr = IMemoryManagerStatics3_TrySetAppMemoryUsageLimit( statics3, 1024 * 1024 * 1024, &done );
        ok( hr == S_OK && !done, "got hr %#lx, result %d.\n", hr, done );
        IMemoryManagerStatics3_Release( statics3 );
    }
    if ((statics4 = get_statics( L"Windows.System.MemoryManager", &IID_IMemoryManagerStatics4 )))
    {
        expected = 0xdeadbeef;
        hr = IMemoryManagerStatics4_get_ExpectedAppMemoryUsageLimit( statics4, &expected );
        ok( hr == S_OK && !expected, "got hr %#lx, limit %I64u.\n", hr, expected );
        IMemoryManagerStatics4_Release( statics4 );
    }
}

static void test_AppInstance(void)
{
    IAppInstance *instance = (IAppInstance *)0xdeadbeef;
    IActivatedEventArgs *args = (IActivatedEventArgs *)0xdeadbeef;
    IVector_AppInstance *instances = (IVector_AppInstance *)0xdeadbeef;
    IAppInstanceStatics *statics;
    HSTRING key;
    HRESULT hr;

    /* an unpackaged process: no recommended instance, no activation, no registration */
    if (!(statics = get_statics( L"Windows.ApplicationModel.AppInstance", &IID_IAppInstanceStatics ))) return;
    hr = IAppInstanceStatics_get_RecommendedInstance( statics, &instance );
    ok( hr == S_OK && !instance, "got hr %#lx, instance %p.\n", hr, instance );
    hr = IAppInstanceStatics_GetActivatedEventArgs( statics, &args );
    ok( hr == HRESULT_FROM_NT( 0xc0000225 /* STATUS_NOT_FOUND */ ) && !args, "got hr %#lx, args %p.\n", hr, args );
    WindowsCreateString( L"key", 3, &key );
    instance = (IAppInstance *)0xdeadbeef;
    hr = IAppInstanceStatics_FindOrRegisterInstanceForKey( statics, key, &instance );
    ok( hr == HRESULT_FROM_NT( 0xc0000225 /* STATUS_NOT_FOUND */ ) && !instance, "got hr %#lx, instance %p.\n", hr, instance );
    WindowsDeleteString( key );
    /* checked before the key */
    instance = (IAppInstance *)0xdeadbeef;
    hr = IAppInstanceStatics_FindOrRegisterInstanceForKey( statics, NULL, &instance );
    ok( hr == HRESULT_FROM_NT( 0xc0000225 /* STATUS_NOT_FOUND */ ) && !instance, "got hr %#lx, instance %p.\n", hr, instance );
    hr = IAppInstanceStatics_GetInstances( statics, &instances );
    ok( hr == HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_APPLICATION ) && !instances, "got hr %#lx, instances %p.\n", hr, instances );
    hr = IAppInstanceStatics_Unregister( statics );
    ok( hr == HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_APPLICATION ), "got hr %#lx.\n", hr );
    IAppInstanceStatics_Release( statics );
}

static void test_CoreApplication_Properties(void)
{
    static const WCHAR *class_name = L"Windows.ApplicationModel.Core.CoreApplication";
    IMap_HSTRING_IInspectable *map;
    IPropertySet *set, *again;
    ICoreApplication *app;
    UINT32 size;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( class_name, wcslen( class_name ), &str );
    hr = RoGetActivationFactory( str, &IID_ICoreApplication, (void **)&app );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr != S_OK) return;

    set = NULL;
    hr = ICoreApplication_get_Properties( app, &set );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        hr = ICoreApplication_get_Properties( app, &again );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( again == set, "got %p and %p.\n", set, again );
        IPropertySet_Release( again );
        hr = IPropertySet_QueryInterface( set, &IID_IMap_HSTRING_IInspectable, (void **)&map );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        size = 0xdeadbeef;
        hr = IMap_HSTRING_IInspectable_get_Size( map, &size );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( !size, "got %u.\n", size );
        IMap_HSTRING_IInspectable_Release( map );
        IPropertySet_Release( set );
    }
    ICoreApplication_Release( app );
}

START_TEST(twinapi)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_EasClientDeviceInformation();
    test_AnalyticsVersionInfo();
    test_AdvertisingManager();
    test_ApplicationView();
    test_CoreApplication();
    test_CoreApplication_Properties();
    test_DataTransferManager();
    test_User();
    test_UserPicker();
    test_MemoryManager();
    test_AppInstance();

    RoUninitialize();
}
