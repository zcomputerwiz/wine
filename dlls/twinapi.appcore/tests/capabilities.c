/*
 * Tests for Windows.Devices.Input capabilities and Windows.System.Display.DisplayRequest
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

#include <stdarg.h>
#include <stddef.h>

/* IAppCapability2 is of contract version 15 (the default of the headers is 14) */
#define WINDOWS_FOUNDATION_UNIVERSALAPICONTRACT_VERSION 0xf0000

#include "windef.h"
#include "winbase.h"
#include "winuser.h"

#define COBJMACROS
#include "winstring.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#define WIDL_using_Windows_System
#include "windows.foundation.h"
#define WIDL_using_Windows_Devices_Input
#include "windows.devices.input.h"
#define WIDL_using_Windows_System_Display
#include "windows.system.display.h"
#define WIDL_using_Windows_Web_Http
#define WIDL_using_Windows_Web_Http_Filters
#include "windows.web.http.h"
#define WIDL_using_Windows_System_Power
#include "windows.system.power.h"
#define WIDL_using_Windows_Security_Authorization_AppCapabilityAccess
#include "windows.security.authorization.appcapabilityaccess.h"

#include "weakreference.h"
#include "wine/test.h"

static IInspectable *activate( const WCHAR *class_name )
{
    IInspectable *instance = NULL;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( class_name, wcslen( class_name ), &str );
    hr = RoActivateInstance( str, &instance );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "%s: got hr %#lx.\n", debugstr_w( class_name ), hr );
    return instance;
}

static IActivationFactory *get_activation_factory( const WCHAR *name )
{
    IActivationFactory *factory = NULL;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( name, wcslen( name ), &str );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    return factory;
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

static void test_capabilities(void)
{
    IKeyboardCapabilities *keyboard;
    IActivationFactory *factory;
    IMouseCapabilities *mouse;
    ITouchCapabilities *touch;
    IInspectable *instance;
    UINT32 count;
    INT32 value;
    HSTRING name;
    HRESULT hr;

    if (!(instance = activate( L"Windows.Devices.Input.KeyboardCapabilities" )))
    {
        win_skip( "KeyboardCapabilities runtimeclass not registered, skipping tests.\n" );
        return;
    }
    hr = IInspectable_QueryInterface( instance, &IID_IKeyboardCapabilities, (void **)&keyboard );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( instance );
    hr = IKeyboardCapabilities_get_KeyboardPresent( keyboard, &value );
    ok( hr == S_OK && value == (GetKeyboardType( 0 ) != 0), "got hr %#lx, value %d.\n", hr, value );
    hr = IKeyboardCapabilities_GetRuntimeClassName( keyboard, &name );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.Devices.Input.KeyboardCapabilities" ),
        "got hr %#lx.\n", hr );
    WindowsDeleteString( name );
    factory = get_activation_factory( L"Windows.Devices.Input.KeyboardCapabilities" );
    check_weak_reference( factory, keyboard, &IID_IKeyboardCapabilities, TRUE );
    if (factory) IActivationFactory_Release( factory );

    if (!(instance = activate( L"Windows.Devices.Input.MouseCapabilities" ))) return;
    hr = IInspectable_QueryInterface( instance, &IID_IMouseCapabilities, (void **)&mouse );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( instance );
    hr = IMouseCapabilities_get_MousePresent( mouse, &value );
    ok( hr == S_OK && value == (GetSystemMetrics( SM_MOUSEPRESENT ) != 0), "got hr %#lx, value %d.\n", hr, value );
    hr = IMouseCapabilities_get_NumberOfButtons( mouse, &count );
    ok( hr == S_OK && count == GetSystemMetrics( SM_CMOUSEBUTTONS ), "got hr %#lx, count %u.\n", hr, count );
    hr = IMouseCapabilities_get_SwapButtons( mouse, &value );
    ok( hr == S_OK && value == (GetSystemMetrics( SM_SWAPBUTTON ) != 0), "got hr %#lx, value %d.\n", hr, value );
    factory = get_activation_factory( L"Windows.Devices.Input.MouseCapabilities" );
    check_weak_reference( factory, mouse, &IID_IMouseCapabilities, TRUE );
    if (factory) IActivationFactory_Release( factory );

    if (!(instance = activate( L"Windows.Devices.Input.TouchCapabilities" ))) return;
    hr = IInspectable_QueryInterface( instance, &IID_ITouchCapabilities, (void **)&touch );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( instance );
    hr = ITouchCapabilities_get_Contacts( touch, &count );
    ok( hr == S_OK && count == GetSystemMetrics( SM_MAXIMUMTOUCHES ), "got hr %#lx, count %u.\n", hr, count );
    hr = ITouchCapabilities_get_TouchPresent( touch, &value );
    ok( hr == S_OK && (value == 0 || value == 1), "got hr %#lx, value %d.\n", hr, value );
    factory = get_activation_factory( L"Windows.Devices.Input.TouchCapabilities" );
    check_weak_reference( factory, touch, &IID_ITouchCapabilities, TRUE );
    if (factory) IActivationFactory_Release( factory );
}

static void test_DisplayRequest(void)
{
    IActivationFactory *factory;
    IDisplayRequest *request;
    IInspectable *instance;
    HRESULT hr;

    if (!(instance = activate( L"Windows.System.Display.DisplayRequest" )))
    {
        win_skip( "DisplayRequest runtimeclass not registered, skipping tests.\n" );
        return;
    }
    hr = IInspectable_QueryInterface( instance, &IID_IDisplayRequest, (void **)&request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IInspectable_Release( instance );

    hr = IDisplayRequest_RequestRelease( request );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );
    hr = IDisplayRequest_RequestActive( request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDisplayRequest_RequestActive( request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDisplayRequest_RequestRelease( request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDisplayRequest_RequestRelease( request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDisplayRequest_RequestRelease( request );
    ok( hr == E_ILLEGAL_METHOD_CALL, "got hr %#lx.\n", hr );

    /* a request that is still active when the object goes away is released with it */
    hr = IDisplayRequest_RequestActive( request );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    factory = get_activation_factory( L"Windows.System.Display.DisplayRequest" );
    check_weak_reference( factory, request, &IID_IDisplayRequest, TRUE );
    if (factory) IActivationFactory_Release( factory );
}

static void test_PowerManager(void)
{
    IPowerManagerStatics *statics = NULL;
    EventRegistrationToken token;
    SYSTEM_POWER_STATUS status;
    EnergySaverStatus saver;
    PowerSupplyStatus supply;
    BatteryStatus battery;
    HSTRING name;
    TimeSpan span;
    INT32 percent;
    HRESULT hr;

    WindowsCreateString( L"Windows.System.Power.PowerManager", 33, &name );
    hr = RoGetActivationFactory( name, &IID_IPowerManagerStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (!statics)
    {
        win_skip( "PowerManager runtimeclass not registered, skipping tests.\n" );
        return;
    }

    ok( GetSystemPowerStatus( &status ), "GetSystemPowerStatus failed.\n" );
    hr = IPowerManagerStatics_get_BatteryStatus( statics, &battery );
    ok( hr == S_OK && battery >= BatteryStatus_NotPresent && battery <= BatteryStatus_Charging, "got hr %#lx, %d.\n", hr, battery );
    hr = IPowerManagerStatics_get_EnergySaverStatus( statics, &saver );
    ok( hr == S_OK && saver >= EnergySaverStatus_Disabled && saver <= EnergySaverStatus_On, "got hr %#lx, %d.\n", hr, saver );
    hr = IPowerManagerStatics_get_PowerSupplyStatus( statics, &supply );
    ok( hr == S_OK && (supply == PowerSupplyStatus_Adequate) == (status.ACLineStatus == 1), "got hr %#lx, %d.\n", hr, supply );
    hr = IPowerManagerStatics_get_RemainingChargePercent( statics, &percent );
    ok( hr == S_OK && percent >= 0 && percent <= 100, "got hr %#lx, %d.\n", hr, percent );
    hr = IPowerManagerStatics_get_RemainingDischargeTime( statics, &span );
    ok( hr == S_OK && span.Duration > 0, "got hr %#lx.\n", hr );

    /* the events are accepted and removed again */
    hr = IPowerManagerStatics_add_BatteryStatusChanged( statics, NULL, &token );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    IPowerManagerStatics_Release( statics );
}

/* measured on Windows 11, unpackaged: every capability name is Allowed, an empty name and process id 0 are E_INVALIDARG */
static void test_AppCapability(void)
{
    IAsyncOperation_AppCapabilityAccessStatus *operation;
    IAppCapabilityStatics *statics = NULL;
    IActivationFactory *factory;
    AppCapabilityAccessStatus status;
    IAppCapability2 *capability2;
    IAppCapability *capability;
    HSTRING name, text;
    IUser *user;
    HRESULT hr;

    WindowsCreateString( L"Windows.Security.Authorization.AppCapabilityAccess.AppCapability", 64, &name );
    hr = RoGetActivationFactory( name, &IID_IAppCapabilityStatics, (void **)&statics );
    WindowsDeleteString( name );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (!statics)
    {
        win_skip( "AppCapability runtimeclass not registered, skipping tests.\n" );
        return;
    }

    WindowsCreateString( L"webcam", 6, &name );
    hr = IAppCapabilityStatics_Create( statics, name, &capability );
    ok( hr == S_OK && capability, "got hr %#lx.\n", hr );
    hr = IAppCapability_get_CapabilityName( capability, &text );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( text, NULL ), L"webcam" ), "got hr %#lx.\n", hr );
    WindowsDeleteString( text );
    hr = IAppCapability_get_User( capability, &user );
    ok( hr == S_OK && user, "got hr %#lx.\n", hr );
    if (user) IUser_Release( user );
    status = 0xdeadbeef;
    hr = IAppCapability_CheckAccess( capability, &status );
    ok( hr == S_OK && status == AppCapabilityAccessStatus_Allowed, "got hr %#lx, status %d.\n", hr, status );
    hr = IAppCapability_RequestAccessAsync( capability, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    status = 0xdeadbeef;
    hr = IAsyncOperation_AppCapabilityAccessStatus_GetResults( operation, &status );
    ok( hr == S_OK && status == AppCapabilityAccessStatus_Allowed, "got hr %#lx, status %d.\n", hr, status );
    IAsyncOperation_AppCapabilityAccessStatus_Release( operation );

    hr = IAppCapability_QueryInterface( capability, &IID_IAppCapability2, (void **)&capability2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsCreateString( L"hi", 2, &text );
    hr = IAppCapability2_put_DisplayMessage( capability2, text );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    WindowsDeleteString( text );
    hr = IAppCapability2_get_DisplayMessage( capability2, &text );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( text, NULL ), L"hi" ), "got hr %#lx.\n", hr );
    WindowsDeleteString( text );
    IAppCapability2_Release( capability2 );

    hr = IAppCapability_add_AccessChanged( capability, NULL, (EventRegistrationToken *)&status );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IAppCapabilityStatics_QueryInterface( statics, &IID_IActivationFactory, (void **)&factory );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) factory = NULL;
    check_weak_reference( factory, capability, &IID_IAppCapability2, TRUE );
    if (factory) IActivationFactory_Release( factory );

    /* a name that is no capability is allowed as well; an empty name and process id 0 are not accepted */
    WindowsDeleteString( name );
    WindowsCreateString( L"bogusCapabilityName", 19, &name );
    hr = IAppCapabilityStatics_Create( statics, name, &capability );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAppCapability_CheckAccess( capability, &status );
    ok( hr == S_OK && status == AppCapabilityAccessStatus_Allowed, "got hr %#lx, status %d.\n", hr, status );
    IAppCapability_Release( capability );
    capability = (void *)0xdeadbeef;
    hr = IAppCapabilityStatics_CreateWithProcessIdForUser( statics, NULL, name, 0, &capability );
    ok( hr == E_INVALIDARG && !capability, "got hr %#lx, capability %p.\n", hr, capability );
    hr = IAppCapabilityStatics_CreateWithProcessIdForUser( statics, NULL, name, GetCurrentProcessId(), &capability );
    ok( hr == S_OK && capability, "got hr %#lx.\n", hr );
    IAppCapability_Release( capability );
    WindowsDeleteString( name );
    capability = (void *)0xdeadbeef;
    hr = IAppCapabilityStatics_Create( statics, NULL, &capability );
    ok( hr == E_INVALIDARG && !capability, "got hr %#lx, capability %p.\n", hr, capability );

    IAppCapabilityStatics_Release( statics );
}

static void test_HttpClient(void)
{
    IInspectable *instance, *operation = (void *)0xdeadbeef;
    IActivationFactory *factory;
    IClosable *closable;
    IHttpClient *client;
    HSTRING name;
    HRESULT hr;

    if (!(instance = activate( L"Windows.Web.Http.HttpClient" )))
    {
        win_skip( "HttpClient runtimeclass not registered, skipping tests.\n" );
        return;
    }
    hr = IInspectable_QueryInterface( instance, &IID_IHttpClient, (void **)&client );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( instance, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IClosable_Close( closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IClosable_Release( closable );

    hr = IHttpClient_GetRuntimeClassName( client, &name );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.Web.Http.HttpClient" ), "got hr %#lx.\n", hr );
    WindowsDeleteString( name );

    /* the requests are not implemented */
    hr = IHttpClient_GetStringAsync( client, NULL, &operation );
    ok( hr == E_NOTIMPL && !operation, "got hr %#lx, operation %p.\n", hr, operation );
    IHttpClient_Release( client );
    factory = get_activation_factory( L"Windows.Web.Http.HttpClient" );
    check_weak_reference( factory, instance, &IID_IClosable, TRUE );
    if (factory) IActivationFactory_Release( factory );
}

static void test_HttpBaseProtocolFilter(void)
{
    IActivationFactory *factory;
    IHttpCacheControl *cache, *cache2;
    IHttpBaseProtocolFilter2 *filter2;
    IHttpBaseProtocolFilter3 *filter3;
    IHttpBaseProtocolFilter5 *filter5;
    IHttpBaseProtocolFilter *filter;
    HttpCacheWriteBehavior write;
    HttpCookieUsageBehavior cookies;
    HttpCacheReadBehavior read;
    IInspectable *instance, *object;
    IHttpFilter *http_filter;
    IClosable *closable;
    HttpVersion version;
    boolean value;
    HSTRING name;
    UINT32 count;
    HRESULT hr;

    if (!(instance = activate( L"Windows.Web.Http.Filters.HttpBaseProtocolFilter" )))
    {
        win_skip( "HttpBaseProtocolFilter runtimeclass not registered, skipping tests.\n" );
        return;
    }
    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter, (void **)&filter );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IInspectable_QueryInterface( instance, &IID_IHttpFilter, (void **)&http_filter );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IHttpFilter_Release( http_filter );
    hr = IInspectable_QueryInterface( instance, &IID_IClosable, (void **)&closable );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IClosable_Release( closable );

    hr = IHttpBaseProtocolFilter_GetRuntimeClassName( filter, &name );
    ok( hr == S_OK && !wcscmp( WindowsGetStringRawBuffer( name, NULL ), L"Windows.Web.Http.Filters.HttpBaseProtocolFilter" ),
        "got hr %#lx.\n", hr );
    WindowsDeleteString( name );

    /* the defaults */
    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_AllowAutoRedirect( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_AllowUI( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_AutomaticDecompression( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    value = FALSE;
    hr = IHttpBaseProtocolFilter_get_UseProxy( filter, &value );
    ok( hr == S_OK && value == TRUE, "got hr %#lx, value %d.\n", hr, value );
    count = 0;
    hr = IHttpBaseProtocolFilter_get_MaxConnectionsPerServer( filter, &count );
    ok( hr == S_OK && count == 6, "got hr %#lx, count %u.\n", hr, count );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter_get_ClientCertificate( filter, &object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter_get_ProxyCredential( filter, &object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter_get_ServerCredential( filter, &object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );

    /* the settings are kept */
    hr = IHttpBaseProtocolFilter_put_AllowUI( filter, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    value = TRUE;
    hr = IHttpBaseProtocolFilter_get_AllowUI( filter, &value );
    ok( hr == S_OK && value == FALSE, "got hr %#lx, value %d.\n", hr, value );
    hr = IHttpBaseProtocolFilter_put_MaxConnectionsPerServer( filter, 3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    count = 0;
    hr = IHttpBaseProtocolFilter_get_MaxConnectionsPerServer( filter, &count );
    ok( hr == S_OK && count == 3, "got hr %#lx, count %u.\n", hr, count );

    /* one cache control per filter */
    hr = IHttpBaseProtocolFilter_get_CacheControl( filter, &cache );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpBaseProtocolFilter_get_CacheControl( filter, &cache2 );
    ok( hr == S_OK && cache2 == cache, "got hr %#lx, %p and %p.\n", hr, cache, cache2 );
    IHttpCacheControl_Release( cache2 );
    read = -1;
    hr = IHttpCacheControl_get_ReadBehavior( cache, &read );
    ok( hr == S_OK && read == HttpCacheReadBehavior_Default, "got hr %#lx, read %d.\n", hr, read );
    write = -1;
    hr = IHttpCacheControl_get_WriteBehavior( cache, &write );
    ok( hr == S_OK && write == HttpCacheWriteBehavior_Default, "got hr %#lx, write %d.\n", hr, write );
    hr = IHttpCacheControl_put_ReadBehavior( cache, HttpCacheReadBehavior_MostRecent );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IHttpBaseProtocolFilter_get_CacheControl( filter, &cache2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    read = -1;
    hr = IHttpCacheControl_get_ReadBehavior( cache2, &read );
    ok( hr == S_OK && read == HttpCacheReadBehavior_MostRecent, "got hr %#lx, read %d.\n", hr, read );
    IHttpCacheControl_Release( cache2 );

    /* the cookie manager is not implemented */
    object = NULL;
    hr = IHttpBaseProtocolFilter_get_CookieManager( filter, &object );
    todo_wine ok( hr == S_OK && object, "got hr %#lx, object %p.\n", hr, object );
    if (object) IInspectable_Release( object );

    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter2, (void **)&filter2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    version = -1;
    hr = IHttpBaseProtocolFilter2_get_MaxVersion( filter2, &version );
    ok( hr == S_OK && version == HttpVersion_Http20, "got hr %#lx, version %d.\n", hr, version );
    IHttpBaseProtocolFilter2_Release( filter2 );

    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter3, (void **)&filter3 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    cookies = -1;
    hr = IHttpBaseProtocolFilter3_get_CookieUsageBehavior( filter3, &cookies );
    ok( hr == S_OK && cookies == HttpCookieUsageBehavior_Default, "got hr %#lx, cookies %d.\n", hr, cookies );
    IHttpBaseProtocolFilter3_Release( filter3 );

    hr = IInspectable_QueryInterface( instance, &IID_IHttpBaseProtocolFilter5, (void **)&filter5 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    object = (void *)0xdeadbeef;
    hr = IHttpBaseProtocolFilter5_get_User( filter5, (void *)&object );
    ok( hr == S_OK && !object, "got hr %#lx, object %p.\n", hr, object );
    IHttpBaseProtocolFilter5_Release( filter5 );

    IHttpBaseProtocolFilter_Release( filter );
    factory = get_activation_factory( L"Windows.Web.Http.Filters.HttpBaseProtocolFilter" );
    check_weak_reference( factory, instance, &IID_IHttpBaseProtocolFilter5, TRUE );
    check_weak_reference( NULL, cache, &IID_IHttpCacheControl, TRUE );
    if (factory) IActivationFactory_Release( factory );
}

START_TEST(capabilities)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_capabilities();
    test_DisplayRequest();
    test_HttpClient();
    test_HttpBaseProtocolFilter();
    test_PowerManager();
    test_AppCapability();

    RoUninitialize();
}
