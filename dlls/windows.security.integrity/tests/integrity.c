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

#define WIDL_using_Windows_Foundation
#include "windows.foundation.h"
#define WIDL_using_Windows_System_Profile
#include "windows.system.profile.h"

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

struct policy_handler
{
    IEventHandler_IInspectable iface;
    LONG ref;
};

static HRESULT WINAPI policy_handler_QueryInterface( IEventHandler_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IEventHandler_IInspectable ))
    {
        *out = iface;
        IUnknown_AddRef( (IUnknown *)iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI policy_handler_AddRef( IEventHandler_IInspectable *iface )
{
    struct policy_handler *impl = CONTAINING_RECORD( iface, struct policy_handler, iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI policy_handler_Release( IEventHandler_IInspectable *iface )
{
    struct policy_handler *impl = CONTAINING_RECORD( iface, struct policy_handler, iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI policy_handler_Invoke( IEventHandler_IInspectable *iface,
                                             IInspectable *sender, IInspectable *args )
{
    ok( 0, "unexpected PolicyChanged invocation.\n" );
    return S_OK;
}

static const IEventHandler_IInspectableVtbl policy_handler_vtbl =
{
    policy_handler_QueryInterface,
    policy_handler_AddRef,
    policy_handler_Release,
    policy_handler_Invoke,
};

static void test_WindowsIntegrityPolicy(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_System_Profile_WindowsIntegrityPolicy;
    struct policy_handler handler = { { &policy_handler_vtbl }, 1 };
    IWindowsIntegrityPolicyStatics *statics;
    IActivationFactory *factory;
    EventRegistrationToken token;
    HSTRING str;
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

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IWindowsIntegrityPolicyStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    flag = TRUE;
    hr = IWindowsIntegrityPolicyStatics_get_IsEnabled( statics, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    flag = TRUE;
    hr = IWindowsIntegrityPolicyStatics_get_IsEnabledForTrial( statics, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    flag = TRUE;
    hr = IWindowsIntegrityPolicyStatics_get_CanDisable( statics, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    flag = TRUE;
    hr = IWindowsIntegrityPolicyStatics_get_IsDisableSupported( statics, &flag );
    ok( hr == S_OK && !flag, "got hr %#lx, flag %d.\n", hr, flag );

    hr = IWindowsIntegrityPolicyStatics_add_PolicyChanged( statics, &handler.iface, &token );
    ok( hr == S_OK && token.value != 0, "got hr %#lx, token %I64d.\n", hr, token.value );
    ok( handler.ref == 2, "got ref %ld.\n", handler.ref );
    hr = IWindowsIntegrityPolicyStatics_remove_PolicyChanged( statics, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( handler.ref == 1, "got ref %ld.\n", handler.ref );

    IWindowsIntegrityPolicyStatics_Release( statics );
    IActivationFactory_Release( factory );
}

START_TEST(integrity)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );

    test_WindowsIntegrityPolicy();

    RoUninitialize();
}
