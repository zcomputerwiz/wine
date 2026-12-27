/*
 * Copyright (C) 2024 Mohamad Al-Jaf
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

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_System
#include "windows.system.h"
#define WIDL_using_Windows_Security_Authentication_OnlineId
#include "windows.security.authentication.onlineid.h"

#include "wine/test.h"

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
}

/* seen on Windows 10 without a network and with nobody signed in */
static void test_ticket( IOnlineIdSystemAuthenticatorForUser *authenticator )
{
    static const WCHAR *request_name = RuntimeClass_Windows_Security_Authentication_OnlineId_OnlineIdServiceTicketRequest;
    IAsyncOperation_OnlineIdSystemTicketResult *operation = NULL;
    OnlineIdSystemTicketStatus status = 0xdeadbeef;
    IOnlineIdServiceTicketRequestFactory *factory;
    IOnlineIdServiceTicketRequest *request;
    IOnlineIdSystemTicketResult *result;
    IOnlineIdSystemIdentity *identity;
    HSTRING str, service, policy;
    HRESULT hr, error;

    WindowsCreateString( request_name, wcslen( request_name ), &str );
    hr = RoGetActivationFactory( str, &IID_IOnlineIdServiceTicketRequestFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( L"example.invalid", 15, &service );
    WindowsCreateString( L"MBI_SSL", 7, &policy );

    hr = IOnlineIdServiceTicketRequestFactory_CreateOnlineIdServiceTicketRequestAdvanced( factory, service, &request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    str = (void *)0xdeadbeef;
    hr = IOnlineIdServiceTicketRequest_get_Policy( request, &str );
    ok( hr == S_OK && !str, "got hr %#lx, policy %p.\n", hr, str );
    IOnlineIdServiceTicketRequest_Release( request );
    hr = IOnlineIdServiceTicketRequestFactory_CreateOnlineIdServiceTicketRequest( factory, service, policy, &request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IOnlineIdServiceTicketRequest_get_Service( request, &str );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"example.invalid" ), "got hr %#lx, %s.\n",
        hr, debugstr_hstring( str ) );
    WindowsDeleteString( str );
    hr = IOnlineIdServiceTicketRequest_get_Policy( request, &str );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( str, NULL ), L"MBI_SSL" ), "got hr %#lx, %s.\n",
        hr, debugstr_hstring( str ) );
    WindowsDeleteString( str );
    WindowsDeleteString( service );
    WindowsDeleteString( policy );

    /* somebody may be signed in on Windows: no ticket is asked for there */
    if (winetest_platform_is_wine)
    {
        hr = IOnlineIdSystemAuthenticatorForUser_GetTicketAsync( authenticator, NULL, &operation );
        ok( hr == E_POINTER, "got hr %#lx.\n", hr );
        hr = IOnlineIdSystemAuthenticatorForUser_GetTicketAsync( authenticator, request, &operation );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        hr = IAsyncOperation_OnlineIdSystemTicketResult_GetResults( operation, &result );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        IAsyncOperation_OnlineIdSystemTicketResult_Release( operation );
        hr = IOnlineIdSystemTicketResult_get_Status( result, &status );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( status == OnlineIdSystemTicketStatus_Error || status == OnlineIdSystemTicketStatus_ServiceConnectionError,
            "got status %d.\n", status );
        hr = IOnlineIdSystemTicketResult_get_ExtendedError( result, &error );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( error == HRESULT_FROM_WIN32( status == OnlineIdSystemTicketStatus_Error ? ERROR_NOT_LOGGED_ON
                                                                                    : ERROR_NETWORK_UNREACHABLE ),
            "got error %#lx.\n", error );
        identity = (void *)0xdeadbeef;
        hr = IOnlineIdSystemTicketResult_get_Identity( result, &identity );
        ok( hr == S_OK && !identity, "got hr %#lx, identity %p.\n", hr, identity );
        IOnlineIdSystemTicketResult_Release( result );
    }
    IOnlineIdServiceTicketRequest_Release( request );
    IOnlineIdServiceTicketRequestFactory_Release( factory );
}

static void test_AuthenticatorStatics(void)
{
    static const WCHAR *authenticator_statics_name = L"Windows.Security.Authentication.OnlineId.OnlineIdSystemAuthenticator";
    IOnlineIdSystemAuthenticatorForUser *authenticator_for_user = (void *)0xdeadbeef;
    IOnlineIdSystemAuthenticatorStatics *authenticator_statics = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    IAsyncOperation_IVectorView_User *find;
    IUserStatics *user_statics;
    IVectorView_User *users;
    IUser *user, *user2;
    static const GUID empty;
    GUID guid;
    HSTRING str;
    HRESULT hr;
    LONG ref;
    int i;

    hr = WindowsCreateString( authenticator_statics_name, wcslen( authenticator_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( authenticator_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IOnlineIdSystemAuthenticatorStatics, (void **)&authenticator_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IOnlineIdSystemAuthenticatorStatics_get_Default( authenticator_statics, NULL );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    hr = IOnlineIdSystemAuthenticatorStatics_get_Default( authenticator_statics, &authenticator_for_user );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( authenticator_for_user, &IID_IAgileObject );

    user = (void *)0xdeadbeef;
    hr = IOnlineIdSystemAuthenticatorForUser_get_User( authenticator_for_user, &user );
    ok( hr == S_OK && !user, "got hr %#lx, user %p.\n", hr, user );
    hr = IOnlineIdSystemAuthenticatorForUser_get_ApplicationId( authenticator_for_user, &guid );
    ok( hr == S_OK && IsEqualGUID( &guid, &empty ), "got hr %#lx, id %s.\n", hr, debugstr_guid( &guid ) );
    hr = IOnlineIdSystemAuthenticatorForUser_put_ApplicationId( authenticator_for_user, IID_IInspectable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IOnlineIdSystemAuthenticatorForUser_get_ApplicationId( authenticator_for_user, &guid );
    ok( hr == S_OK && IsEqualGUID( &guid, &IID_IInspectable ), "got hr %#lx, id %s.\n", hr, debugstr_guid( &guid ) );
    test_ticket( authenticator_for_user );
    IOnlineIdSystemAuthenticatorForUser_Release( authenticator_for_user );

    hr = IOnlineIdSystemAuthenticatorStatics_GetForUser( authenticator_statics, NULL, &authenticator_for_user );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    WindowsCreateString( RuntimeClass_Windows_System_User, wcslen( RuntimeClass_Windows_System_User ), &str );
    hr = RoGetActivationFactory( str, &IID_IUserStatics, (void **)&user_statics );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IUserStatics_FindAllAsync( user_statics, &find );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    for (i = 0; i < 500 && (hr = IAsyncOperation_IVectorView_User_GetResults( find, &users )) == E_ILLEGAL_METHOD_CALL; i++)
        Sleep( 10 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IVectorView_User_GetAt( users, 0, &user );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IOnlineIdSystemAuthenticatorStatics_GetForUser( authenticator_statics, user, &authenticator_for_user );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IOnlineIdSystemAuthenticatorForUser_get_User( authenticator_for_user, &user2 );
    ok( hr == S_OK && user2 == user, "got hr %#lx, user %p, expected %p.\n", hr, user2, user );
    IUser_Release( user2 );
    IUser_Release( user );
    IVectorView_User_Release( users );
    IAsyncOperation_IVectorView_User_Release( find );
    IUserStatics_Release( user_statics );
    IOnlineIdSystemAuthenticatorForUser_Release( authenticator_for_user );
    ref = IOnlineIdSystemAuthenticatorStatics_Release( authenticator_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static void test_TicketStatics(void)
{
    static const WCHAR *ticket_statics_name = L"Windows.Security.Authentication.OnlineId.OnlineIdServiceTicketRequest";
    IOnlineIdServiceTicketRequest *ticket_statics = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    HSTRING str;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( ticket_statics_name, wcslen( ticket_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( ticket_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );

    hr = IActivationFactory_QueryInterface( factory, &IID_IOnlineIdServiceTicketRequestFactory, (void **)&ticket_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    ref = IOnlineIdServiceTicketRequest_Release( ticket_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

START_TEST(onlineid)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_AuthenticatorStatics();
    test_TicketStatics();

    RoUninitialize();
}
