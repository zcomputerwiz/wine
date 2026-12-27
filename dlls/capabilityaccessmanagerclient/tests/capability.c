/* Copyright 2026 Paul Gofman for CodeWeavers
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
#define WIDL_using_Windows_Security_Authorization_AppCapabilityAccess
#include "windows.security.authorization.appcapabilityaccess.h"

#include "weakreference.h"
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

static void test_AppCapabilityStatics(void)
{
    HRESULT (WINAPI *get_factory)(HSTRING, IActivationFactory **);
    static const WCHAR *statics_name = L"Windows.Security.Authorization.AppCapabilityAccess.AppCapability";
    static const WCHAR *nonexistent_cap = L"nonexistent";
    AppCapabilityAccessStatus access_status;
    IAppCapabilityStatics *statics;
    IActivationFactory *factory;
    IAppCapability *cap;
    HMODULE module;
    HSTRING str;
    HRESULT hr;

    /* Wine can also register this class in twinapi.appcore. Test this DLL's implementation. */
    module = LoadLibraryW( L"capabilityaccessmanagerclient.dll" );
    if (!module)
    {
        win_skip( "capabilityaccessmanagerclient.dll is not available.\n" );
        return;
    }
    get_factory = (void *)GetProcAddress( module, "DllGetActivationFactory" );
    if (!get_factory)
    {
        win_skip( "DllGetActivationFactory is not available.\n" );
        FreeLibrary( module );
        return;
    }

    hr = WindowsCreateString( statics_name, wcslen( statics_name ), &str );
    ok( hr == S_OK, "got %#lx.\n", hr );

    hr = get_factory( str, &factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken(hr == CLASS_E_CLASSNOTAVAILABLE), "got %#lx.\n", hr );
    if (FAILED(hr))
    {
        FreeLibrary( module );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IAppCapabilityStatics, (void **)&statics );
    ok( hr == S_OK, "got %#lx.\n", hr );

    cap = (void *)0xdeadbeef;
    hr = WindowsCreateString( nonexistent_cap, wcslen( nonexistent_cap ), &str );
    hr = IAppCapabilityStatics_Create( statics, str, &cap );
    ok( hr == S_OK, "got %#lx.\n", hr );
    WindowsDeleteString( str );

    check_interface( cap, &IID_IUnknown );
    check_interface( cap, &IID_IInspectable );
    check_interface( cap, &IID_IAgileObject );
    check_interface( cap, &IID_IAppCapability );

    access_status = 0xdeadbeef;
    hr = IAppCapability_get_CapabilityName( cap, &str );
    ok( hr == S_OK, "got %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), nonexistent_cap ), "got %s.\n", debugstr_hstring(str) );
    WindowsDeleteString( str );
    hr = IAppCapability_CheckAccess( cap, &access_status );
    ok( hr == S_OK, "got %#lx.\n", hr );
    ok( access_status == AppCapabilityAccessStatus_Allowed, "got %d.\n", access_status );
    check_weak_reference( factory, cap, &IID_IAppCapability, TRUE );

    IAppCapabilityStatics_Release( statics );
    IActivationFactory_Release( factory );
    FreeLibrary( module );
}

START_TEST(capability)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_AppCapabilityStatics();

    RoUninitialize();
}
