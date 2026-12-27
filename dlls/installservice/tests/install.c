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
#include "winstring.h"

#include "roapi.h"

#define WIDL_using_Windows_System
#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Management_Deployment
#include "windows.management.deployment.h"
#include "windows.system.h"
#define WIDL_using_Windows_ApplicationModel_Store_Preview_InstallControl
#include "windows.applicationmodel.store.preview.installcontrol.h"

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

struct item_handler
{
    ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs iface;
    LONG ref;
};

static HRESULT WINAPI item_handler_QueryInterface(
    ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI item_handler_AddRef(
    ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs *iface )
{
    struct item_handler *impl = CONTAINING_RECORD( iface, struct item_handler, iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI item_handler_Release(
    ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs *iface )
{
    struct item_handler *impl = CONTAINING_RECORD( iface, struct item_handler, iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI item_handler_Invoke(
    ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgs *iface,
    IAppInstallManager *sender, IAppInstallManagerItemEventArgs *args )
{
    ok( 0, "unexpected event invocation.\n" );
    return S_OK;
}

static const ITypedEventHandler_AppInstallManager_AppInstallManagerItemEventArgsVtbl item_handler_vtbl =
{
    item_handler_QueryInterface,
    item_handler_AddRef,
    item_handler_Release,
    item_handler_Invoke,
};

struct bool_completed_handler
{
    IAsyncOperationCompletedHandler_boolean iface;
    LONG ref;
    BOOL invoked;
    AsyncStatus status;
};

static HRESULT WINAPI bool_handler_QueryInterface( IAsyncOperationCompletedHandler_boolean *iface,
                                                   REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAsyncOperationCompletedHandler_boolean ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI bool_handler_AddRef( IAsyncOperationCompletedHandler_boolean *iface )
{
    struct bool_completed_handler *impl = CONTAINING_RECORD( iface, struct bool_completed_handler, iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI bool_handler_Release( IAsyncOperationCompletedHandler_boolean *iface )
{
    struct bool_completed_handler *impl = CONTAINING_RECORD( iface, struct bool_completed_handler, iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI bool_handler_Invoke( IAsyncOperationCompletedHandler_boolean *iface,
                                           IAsyncOperation_boolean *info, AsyncStatus status )
{
    struct bool_completed_handler *impl = CONTAINING_RECORD( iface, struct bool_completed_handler, iface );
    impl->invoked = TRUE;
    impl->status = status;
    return S_OK;
}

static const IAsyncOperationCompletedHandler_booleanVtbl bool_handler_vtbl =
{
    bool_handler_QueryInterface,
    bool_handler_AddRef,
    bool_handler_Release,
    bool_handler_Invoke,
};

static void check_empty_view( IVectorView_AppInstallItem *view )
{
    IIterable_AppInstallItem *iterable;
    IIterator_AppInstallItem *iter;
    IAppInstallItem *item;
    UINT32 size, index, copied;
    boolean found, has;
    HRESULT hr;

    size = 0xdeadbeef;
    hr = IVectorView_AppInstallItem_get_Size( view, &size );
    ok( hr == S_OK && size == 0, "got hr %#lx, size %u.\n", hr, size );
    hr = IVectorView_AppInstallItem_GetAt( view, 0, &item );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    index = 0xdeadbeef;
    found = TRUE;
    hr = IVectorView_AppInstallItem_IndexOf( view, NULL, &index, &found );
    ok( hr == S_OK && !found && index == 0, "got hr %#lx, found %d, index %u.\n", hr, found, index );
    copied = 0xdeadbeef;
    hr = IVectorView_AppInstallItem_GetMany( view, 0, 1, &item, &copied );
    ok( hr == S_OK && copied == 0, "got hr %#lx, copied %u.\n", hr, copied );

    hr = IVectorView_AppInstallItem_QueryInterface( view, &IID_IIterable_AppInstallItem, (void **)&iterable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IIterable_AppInstallItem_First( iterable, &iter );
    ok( hr == S_OK && iter, "got hr %#lx, iter %p.\n", hr, iter );
    has = TRUE;
    hr = IIterator_AppInstallItem_get_HasCurrent( iter, &has );
    ok( hr == S_OK && !has, "got hr %#lx, has %d.\n", hr, has );
    has = TRUE;
    hr = IIterator_AppInstallItem_MoveNext( iter, &has );
    ok( hr == S_OK && !has, "got hr %#lx, has %d.\n", hr, has );
    hr = IIterator_AppInstallItem_get_Current( iter, &item );
    ok( hr == E_BOUNDS, "got hr %#lx.\n", hr );
    copied = 0xdeadbeef;
    hr = IIterator_AppInstallItem_GetMany( iter, 1, &item, &copied );
    ok( hr == S_OK && copied == 0, "got hr %#lx, copied %u.\n", hr, copied );
    IIterator_AppInstallItem_Release( iter );
    IIterable_AppInstallItem_Release( iterable );
}

static void check_bool_op( IAsyncOperation_boolean *op, boolean expected )
{
    struct bool_completed_handler handler = { { &bool_handler_vtbl }, 1, FALSE, Started };
    IAsyncInfo *info;
    AsyncStatus status;
    boolean result;
    HRESULT hr;

    check_interface( op, &IID_IAgileObject );
    hr = IAsyncOperation_boolean_QueryInterface( op, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    status = Started;
    hr = IAsyncInfo_get_Status( info, &status );
    ok( hr == S_OK && status == Completed, "got hr %#lx, status %d.\n", hr, status );
    IAsyncInfo_Release( info );

    hr = IAsyncOperation_boolean_put_Completed( op, &handler.iface );
    ok( hr == S_OK && handler.invoked && handler.status == Completed,
        "got hr %#lx, invoked %d, status %d.\n", hr, handler.invoked, handler.status );
    result = !expected;
    hr = IAsyncOperation_boolean_GetResults( op, &result );
    ok( hr == S_OK && result == expected, "got hr %#lx, result %d.\n", hr, result );
    IAsyncOperation_boolean_Release( op );
}

static void check_failed_op( IUnknown *op )
{
    HRESULT hr, code = S_OK;
    AsyncStatus status;
    IAsyncInfo *info;

    hr = IUnknown_QueryInterface( op, &IID_IAsyncInfo, (void **)&info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    status = Started;
    hr = IAsyncInfo_get_Status( info, &status );
    ok( hr == S_OK && status == Error, "got hr %#lx, status %d.\n", hr, status );
    hr = IAsyncInfo_get_ErrorCode( info, &code );
    ok( hr == S_OK && code == E_NOTIMPL, "got hr %#lx, code %#lx.\n", hr, code );
    IAsyncInfo_Release( info );
}

static void test_AppInstallManager(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_ApplicationModel_Store_Preview_InstallControl_AppInstallManager;
    struct item_handler handler = { { &item_handler_vtbl }, 1 };
    IAsyncOperation_IVectorView_AppInstallItem *view_op;
    IAsyncOperation_AppInstallItem *item_op;
    IAsyncOperation_boolean *bool_op;
    IVectorView_AppInstallItem *view;
    IAppInstallManager7 *manager7;
    IAppInstallManager6 *manager6;
    IAppInstallManager5 *manager5;
    IAppInstallManager4 *manager4;
    IAppInstallManager3 *manager3;
    IAppInstallManager2 *manager2;
    IAppInstallManager *manager;
    EventRegistrationToken token;
    IInspectable *inspectable;
    IAppInstallItem *item;
    HSTRING str, out;
    INT32 setting;
    boolean flag;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( str, &inspectable );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    /* on Windows the calls below would change the user's settings, and look for real updates and install them */
    if (!winetest_platform_is_wine)
    {
        skip( "AppInstallManager is only tested on Wine.\n" );
        IInspectable_Release( inspectable );
        return;
    }

    check_interface( inspectable, &IID_IUnknown );
    check_interface( inspectable, &IID_IInspectable );
    check_interface( inspectable, &IID_IAgileObject );

    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallManager, (void **)&manager );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallManager2, (void **)&manager2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallManager3, (void **)&manager3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallManager4, (void **)&manager4 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallManager5, (void **)&manager5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallManager6, (void **)&manager6 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallManager7, (void **)&manager7 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IAppInstallManager_get_AppInstallItems( manager, &view );
    ok( hr == S_OK && view, "got hr %#lx, view %p.\n", hr, view );
    if (SUCCEEDED( hr ))
    {
        check_empty_view( view );
        IVectorView_AppInstallItem_Release( view );
    }

    hr = IAppInstallManager5_get_AppInstallItemsWithGroupSupport( manager5, &view );
    ok( hr == S_OK && view, "got hr %#lx, view %p.\n", hr, view );
    if (SUCCEEDED( hr ))
    {
        check_empty_view( view );
        IVectorView_AppInstallItem_Release( view );
    }

    hr = IAppInstallManager_add_ItemCompleted( manager, &handler.iface, &token );
    ok( hr == S_OK && token.value != 0, "got hr %#lx, token %I64d.\n", hr, token.value );
    hr = IAppInstallManager_remove_ItemCompleted( manager, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAppInstallManager_add_ItemStatusChanged( manager, &handler.iface, &token );
    ok( hr == S_OK && token.value != 0, "got hr %#lx, token %I64d.\n", hr, token.value );
    hr = IAppInstallManager_remove_ItemStatusChanged( manager, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.ref == 1, "got ref %ld.\n", handler.ref );

    setting = -1;
    hr = IAppInstallManager_get_AutoUpdateSetting( manager, &setting );
    ok( hr == S_OK && !setting, "got hr %#lx, setting %d.\n", hr, setting );
    hr = IAppInstallManager_put_AutoUpdateSetting( manager, 1 );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );

    WindowsCreateString( L"acct", 4, &str );
    hr = IAppInstallManager_put_AcquisitionIdentity( manager, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    out = NULL;
    hr = IAppInstallManager_get_AcquisitionIdentity( manager, &out );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"acct" ),
        "got hr %#lx, out %s.\n", hr, debugstr_hstring( out ) );
    WindowsDeleteString( out );

    flag = TRUE;
    hr = IAppInstallManager7_get_CanInstallForAllUsers( manager7, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    hr = IAppInstallManager_IsStoreBlockedByPolicyAsync( manager, NULL, NULL, &bool_op );
    ok( hr == S_OK && bool_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_bool_op( bool_op, FALSE );

    hr = IAppInstallManager_GetIsApplicableAsync( manager, NULL, NULL, &bool_op );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );

    /* nothing is installed here, so nothing may be */
    hr = IAppInstallManager_GetIsAppAllowedToInstallAsync( manager, NULL, &bool_op );
    ok( hr == S_OK && bool_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_bool_op( bool_op, FALSE );

    hr = IAppInstallManager6_GetIsPackageIdentityAllowedToInstallAsync( manager6, NULL, NULL, NULL, &bool_op );
    ok( hr == S_OK && bool_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr )) check_bool_op( bool_op, FALSE );

    hr = IAppInstallManager_SearchForAllUpdatesAsync( manager, &view_op );
    ok( hr == S_OK && view_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr ))
    {
        /* not "none found": nobody looked */
        check_failed_op( (IUnknown *)view_op );
        hr = IAsyncOperation_IVectorView_AppInstallItem_GetResults( view_op, &view );
        ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
        IAsyncOperation_IVectorView_AppInstallItem_Release( view_op );
    }

    hr = IAppInstallManager_SearchForUpdatesAsync( manager, NULL, NULL, &item_op );
    ok( hr == S_OK && item_op, "got hr %#lx.\n", hr );
    if (SUCCEEDED( hr ))
    {
        check_failed_op( (IUnknown *)item_op );
        hr = IAsyncOperation_AppInstallItem_GetResults( item_op, &item );
        ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
        IAsyncOperation_AppInstallItem_Release( item_op );
    }

    hr = IAppInstallManager_Cancel( manager, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IAppInstallManager_StartAppInstallAsync( manager, NULL, NULL, FALSE, FALSE, &item_op );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IAppInstallManager2_CancelWithTelemetry( manager2, NULL, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IAppInstallManager3_MoveToFrontOfDownloadQueue( manager3, NULL, NULL );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );
    hr = IAppInstallManager4_GetFreeUserEntitlementAsync( manager4, NULL, NULL, NULL, (IInspectable **)&item_op );
    ok( hr == E_NOTIMPL, "got hr %#lx.\n", hr );

    IAppInstallManager7_Release( manager7 );
    IAppInstallManager6_Release( manager6 );
    IAppInstallManager5_Release( manager5 );
    IAppInstallManager4_Release( manager4 );
    IAppInstallManager3_Release( manager3 );
    IAppInstallManager2_Release( manager2 );
    IAppInstallManager_Release( manager );
    IInspectable_Release( inspectable );
}

static void test_AppInstallOptions(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_ApplicationModel_Store_Preview_InstallControl_AppInstallOptions;
    AppInstallationToastNotificationMode mode;
    IAppInstallOptions2 *options2;
    IAppInstallOptions *options;
    IInspectable *inspectable;
    HSTRING str, out;
    boolean flag;
    HRESULT hr;

    hr = WindowsCreateString( class_name, wcslen( class_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoActivateInstance( str, &inspectable );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( class_name ) );
        return;
    }

    check_interface( inspectable, &IID_IAgileObject );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallOptions, (void **)&options );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( inspectable, &IID_IAppInstallOptions2, (void **)&options2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    WindowsCreateString( L"cat", 3, &str );
    hr = IAppInstallOptions_put_CatalogId( options, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    out = NULL;
    hr = IAppInstallOptions_get_CatalogId( options, &out );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"cat" ),
        "got hr %#lx, out %s.\n", hr, debugstr_hstring( out ) );
    WindowsDeleteString( out );

    hr = IAppInstallOptions_put_Repair( options, TRUE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    flag = FALSE;
    hr = IAppInstallOptions_get_Repair( options, &flag );
    ok( hr == S_OK && flag, "got hr %#lx, flag %d.\n", hr, flag );

    hr = IAppInstallOptions2_put_CompletedInstallToastNotificationMode( options2, AppInstallationToastNotificationMode_NoToast );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    mode = AppInstallationToastNotificationMode_Default;
    hr = IAppInstallOptions2_get_CompletedInstallToastNotificationMode( options2, &mode );
    ok( hr == S_OK && mode == AppInstallationToastNotificationMode_NoToast,
        "got hr %#lx, mode %d.\n", hr, mode );

    WindowsCreateString( L"camp", 4, &str );
    hr = IAppInstallOptions2_put_CampaignId( options2, str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( str );
    out = NULL;
    hr = IAppInstallOptions2_get_CampaignId( options2, &out );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( out, NULL ), L"camp" ),
        "got hr %#lx, out %s.\n", hr, debugstr_hstring( out ) );
    WindowsDeleteString( out );

    IAppInstallOptions2_Release( options2 );
    IAppInstallOptions_Release( options );
    IInspectable_Release( inspectable );
}

START_TEST(install)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );

    test_AppInstallManager();
    test_AppInstallOptions();

    RoUninitialize();
}
