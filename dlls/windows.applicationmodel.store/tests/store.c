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

/* a list of features that is its own iterator */
struct features
{
    IIterable_StoreSystemFeature IIterable_iface;
    IIterator_StoreSystemFeature IIterator_iface;
    const StoreSystemFeature *values;
    UINT32 count, index;
};

static HRESULT WINAPI features_QueryInterface( IIterable_StoreSystemFeature *iface, REFIID iid, void **out )
{
    struct features *impl = CONTAINING_RECORD( iface, struct features, IIterable_iface );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterable_StoreSystemFeature ))
        *out = &impl->IIterable_iface;
    return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI features_AddRef( IIterable_StoreSystemFeature *iface ) { return 2; }
static ULONG WINAPI features_Release( IIterable_StoreSystemFeature *iface ) { return 1; }
static HRESULT WINAPI features_GetIids( IIterable_StoreSystemFeature *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI features_GetRuntimeClassName( IIterable_StoreSystemFeature *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI features_GetTrustLevel( IIterable_StoreSystemFeature *iface, TrustLevel *level ) { return E_NOTIMPL; }

static HRESULT WINAPI features_First( IIterable_StoreSystemFeature *iface, IIterator_StoreSystemFeature **value )
{
    struct features *impl = CONTAINING_RECORD( iface, struct features, IIterable_iface );

    impl->index = 0;
    *value = &impl->IIterator_iface;
    return S_OK;
}

static const IIterable_StoreSystemFeatureVtbl features_vtbl =
{
    features_QueryInterface, features_AddRef, features_Release, features_GetIids, features_GetRuntimeClassName,
    features_GetTrustLevel, features_First,
};

static HRESULT WINAPI features_iterator_QueryInterface( IIterator_StoreSystemFeature *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_StoreSystemFeature ))
        *out = iface;
    return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI features_iterator_AddRef( IIterator_StoreSystemFeature *iface ) { return 2; }
static ULONG WINAPI features_iterator_Release( IIterator_StoreSystemFeature *iface ) { return 1; }
static HRESULT WINAPI features_iterator_GetIids( IIterator_StoreSystemFeature *iface, ULONG *count, IID **iids ) { return E_NOTIMPL; }
static HRESULT WINAPI features_iterator_GetRuntimeClassName( IIterator_StoreSystemFeature *iface, HSTRING *name ) { return E_NOTIMPL; }
static HRESULT WINAPI features_iterator_GetTrustLevel( IIterator_StoreSystemFeature *iface, TrustLevel *level ) { return E_NOTIMPL; }

static HRESULT WINAPI features_iterator_get_Current( IIterator_StoreSystemFeature *iface, StoreSystemFeature *value )
{
    struct features *impl = CONTAINING_RECORD( iface, struct features, IIterator_iface );

    if (impl->index >= impl->count) return E_BOUNDS;
    *value = impl->values[impl->index];
    return S_OK;
}

static HRESULT WINAPI features_iterator_get_HasCurrent( IIterator_StoreSystemFeature *iface, boolean *value )
{
    struct features *impl = CONTAINING_RECORD( iface, struct features, IIterator_iface );

    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI features_iterator_MoveNext( IIterator_StoreSystemFeature *iface, boolean *value )
{
    struct features *impl = CONTAINING_RECORD( iface, struct features, IIterator_iface );

    if (impl->index < impl->count) ++impl->index;
    *value = impl->index < impl->count;
    return S_OK;
}

static HRESULT WINAPI features_iterator_GetMany( IIterator_StoreSystemFeature *iface, UINT32 size,
                                                 StoreSystemFeature *items, UINT32 *count )
{
    struct features *impl = CONTAINING_RECORD( iface, struct features, IIterator_iface );

    for (*count = 0; *count < size && impl->index < impl->count; ++*count) items[*count] = impl->values[impl->index++];
    return S_OK;
}

static const IIterator_StoreSystemFeatureVtbl features_iterator_vtbl =
{
    features_iterator_QueryInterface, features_iterator_AddRef, features_iterator_Release, features_iterator_GetIids,
    features_iterator_GetRuntimeClassName, features_iterator_GetTrustLevel, features_iterator_get_Current,
    features_iterator_get_HasCurrent, features_iterator_MoveNext, features_iterator_GetMany,
};

#define check_features( statics, values, count, hr, view ) check_features_( __LINE__, statics, values, count, hr, view )
static void check_features_( unsigned int line, IStoreConfigurationStatics *statics, const StoreSystemFeature *values,
                             UINT32 count, HRESULT expected, IVectorView_StoreSystemFeature **view )
{
    struct features list = {{&features_vtbl}, {&features_iterator_vtbl}, values, count};
    IAsyncOperation_IVectorView_StoreSystemFeature *operation = NULL;
    AsyncStatus status = Started;
    HRESULT hr, error = 0xdeadbeef;
    IAsyncInfo *info;
    int i;

    *view = NULL;
    hr = IStoreConfigurationStatics_FilterUnsupportedSystemFeaturesAsync( statics, values ? &list.IIterable_iface : NULL,
                                                                          &operation );
    ok_(__FILE__, line)( hr == S_OK && operation, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    IAsyncOperation_IVectorView_StoreSystemFeature_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info );
    for (i = 0; i < 500; ++i)
    {
        IAsyncInfo_get_Status( info, &status );
        if (status != Started) break;
        Sleep( 20 );
    }
    IAsyncInfo_get_ErrorCode( info, &error );
    ok_(__FILE__, line)( status == (SUCCEEDED(expected) ? Completed : Error), "got status %d.\n", status );
    ok_(__FILE__, line)( error == expected, "got error %#lx.\n", error );
    IAsyncInfo_Release( info );
    hr = IAsyncOperation_IVectorView_StoreSystemFeature_GetResults( operation, view );
    ok_(__FILE__, line)( hr == expected, "got hr %#lx.\n", hr );
    ok_(__FILE__, line)( !!*view == SUCCEEDED(expected), "got view %p.\n", *view );
    IAsyncOperation_IVectorView_StoreSystemFeature_Release( operation );
}

static void test_system_features(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_ApplicationModel_Store_Preview_StoreConfiguration;
    StoreSystemFeature own, other, value, values[4];
    IIterable_StoreSystemFeature *iterable;
    IIterator_StoreSystemFeature *iterator;
    IStoreConfigurationStatics *statics;
    IVectorView_StoreSystemFeature *view;
    UINT32 size, index, count;
    SYSTEM_INFO system;
    boolean more;
    BOOLEAN found;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( class_name, wcslen( class_name ), &str );
    hr = RoGetActivationFactory( str, &IID_IStoreConfigurationStatics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    GetNativeSystemInfo( &system );
    own = system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? StoreSystemFeature_ArchitectureX64
          : system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ? StoreSystemFeature_ArchitectureArm64
          : StoreSystemFeature_ArchitectureX86;
    other = own == StoreSystemFeature_ArchitectureX64 ? StoreSystemFeature_ArchitectureArm64 : StoreSystemFeature_ArchitectureX64;

    /* what is there comes back, in the order of the list and as often */
    values[0] = own; values[1] = other; values[2] = StoreSystemFeature_Memory300MB; values[3] = own;
    check_features( statics, values, 4, S_OK, &view );
    if (view)
    {
        hr = IVectorView_StoreSystemFeature_get_Size( view, &size );
        ok( hr == S_OK && size == 3, "got hr %#lx, size %u.\n", hr, size );
        hr = IVectorView_StoreSystemFeature_GetAt( view, 1, &value );
        ok( hr == S_OK && value == StoreSystemFeature_Memory300MB, "got hr %#lx, %d.\n", hr, value );
        hr = IVectorView_StoreSystemFeature_GetAt( view, 3, &value );
        ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
        hr = IVectorView_StoreSystemFeature_IndexOf( view, StoreSystemFeature_Memory300MB, &index, &found );
        ok( hr == S_OK && found && index == 1, "got hr %#lx, %d, %u.\n", hr, found, index );
        hr = IVectorView_StoreSystemFeature_IndexOf( view, other, &index, &found );
        ok( hr == S_OK && !found, "got hr %#lx, %d.\n", hr, found );
        memset( values, 0xcc, sizeof(values) );
        hr = IVectorView_StoreSystemFeature_GetMany( view, 1, 4, values, &count );
        ok( hr == S_OK && count == 2, "got hr %#lx, count %u.\n", hr, count );
        ok( values[0] == StoreSystemFeature_Memory300MB && values[1] == own, "got %d, %d.\n", values[0], values[1] );
        hr = IVectorView_StoreSystemFeature_QueryInterface( view, &IID_IIterable_StoreSystemFeature, (void **)&iterable );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IIterable_StoreSystemFeature_First( iterable, &iterator );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IIterable_StoreSystemFeature_Release( iterable );
        IVectorView_StoreSystemFeature_Release( view );
        for (count = 0, IIterator_StoreSystemFeature_get_HasCurrent( iterator, &more ); more && count < 9;
             ++count, IIterator_StoreSystemFeature_MoveNext( iterator, &more ))
        {
            hr = IIterator_StoreSystemFeature_get_Current( iterator, &value );
            ok( hr == S_OK && value == (count == 1 ? StoreSystemFeature_Memory300MB : own), "%u: got hr %#lx, %d.\n", count, hr, value );
        }
        ok( count == 3, "got %u.\n", count );
        ok( !IIterator_StoreSystemFeature_Release( iterator ), "the iterator is not gone.\n" );
    }

    /* nothing of it is there */
    values[0] = other;
    check_features( statics, values, 1, S_OK, &view );
    if (view)
    {
        hr = IVectorView_StoreSystemFeature_get_Size( view, &size );
        ok( hr == S_OK && !size, "got hr %#lx, size %u.\n", hr, size );
        IVectorView_StoreSystemFeature_Release( view );
    }

    /* other values are passed over; a list without a known one is an error of the operation */
    values[0] = 1000; values[1] = own;
    check_features( statics, values, 2, S_OK, &view );
    if (view)
    {
        hr = IVectorView_StoreSystemFeature_get_Size( view, &size );
        ok( hr == S_OK && size == 1, "got hr %#lx, size %u.\n", hr, size );
        IVectorView_StoreSystemFeature_Release( view );
    }
    check_features( statics, values, 1, E_INVALIDARG, &view );
    check_features( statics, values, 0, E_INVALIDARG, &view );

    IStoreConfigurationStatics_Release( statics );
}

START_TEST(store)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );

    test_StoreConfiguration();
    test_system_features();

    RoUninitialize();
}
