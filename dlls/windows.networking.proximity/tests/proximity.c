/* Tests for Windows.Networking.Proximity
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

#include <stdarg.h>

#define COBJMACROS
#include "initguid.h"
#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winstring.h"

#include "activation.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Networking_Proximity
#include "windows.networking.proximity.h"

#include "wine/test.h"

static void test_ProximityDevice(void)
{
    static const WCHAR *class_name = RuntimeClass_Windows_Networking_Proximity_ProximityDevice;
    static const WCHAR *selector = L"System.Devices.InterfaceClassGuid:=\"{FB3842CD-9E2A-4F83-8FCC-4B0761139AE9}\""
                                   L" AND System.Devices.InterfaceEnabled:=System.StructuredQueryType.Boolean#True";
    IProximityDeviceStatics *statics;
    IInspectable *device;
    HSTRING str;
    HRESULT hr;

    WindowsCreateString( class_name, wcslen( class_name ), &str );
    hr = RoGetActivationFactory( str, &IID_IProximityDeviceStatics, (void **)&statics );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;

    hr = IProximityDeviceStatics_GetDeviceSelector( statics, &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !wcscmp( WindowsGetStringRawBuffer( str, NULL ), selector ), "got %s.\n", debugstr_hstring( str ) );
    WindowsDeleteString( str );

    device = (IInspectable *)0xdeadbeef;
    hr = IProximityDeviceStatics_GetDefault( statics, &device );
    ok( hr == S_OK && device != (IInspectable *)0xdeadbeef, "got hr %#lx, %p.\n", hr, device );
    if (device) IInspectable_Release( device ); /* a computer that has one */

    device = (IInspectable *)0xdeadbeef;
    hr = IProximityDeviceStatics_FromId( statics, NULL, &device );
    ok( hr == E_POINTER, "got hr %#lx.\n", hr );
    WindowsCreateString( L"nothing", 7, &str );
    hr = IProximityDeviceStatics_FromId( statics, str, &device );
    ok( hr == HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND ), "got hr %#lx.\n", hr );
    WindowsDeleteString( str );

    IProximityDeviceStatics_Release( statics );
}

START_TEST(proximity)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );
    test_ProximityDevice();
    RoUninitialize();
}
