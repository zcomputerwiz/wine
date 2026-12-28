/* Tests for the sensors' runtime classes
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
#define WIDL_using_Windows_Devices_Sensors
#include "windows.devices.sensors.h"

#include "wine/test.h"

static void test_GetDefault(void)
{
#define SENSOR( name ) { RuntimeClass_Windows_Devices_Sensors_##name, &IID_I##name##Statics }
    static const struct { const WCHAR *name; const GUID *iid; } tests[] =
    {
        SENSOR( Accelerometer ),
        SENSOR( Altimeter ),
        SENSOR( Barometer ),
        SENSOR( Compass ),
        SENSOR( Gyrometer ),
        SENSOR( Inclinometer ),
        SENSOR( LightSensor ),
        SENSOR( Magnetometer ),
        SENSOR( OrientationSensor ),
        SENSOR( SimpleOrientationSensor ),
    };
#undef SENSOR
    IGyrometerStatics *statics; /* they all have this form */
    IActivationFactory *factory;
    IInspectable *sensor;
    unsigned int i;
    HSTRING str;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        winetest_push_context( "%s", debugstr_w( tests[i].name ) );
        WindowsCreateString( tests[i].name, wcslen( tests[i].name ), &str );
        hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
        WindowsDeleteString( str );
        ok( hr == S_OK || broken( hr == REGDB_E_CLASSNOTREG ), "got hr %#lx.\n", hr );
        if (SUCCEEDED(hr))
        {
            hr = IActivationFactory_QueryInterface( factory, tests[i].iid, (void **)&statics );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            sensor = (IInspectable *)0xdeadbeef;
            hr = IGyrometerStatics_GetDefault( statics, &sensor );
            ok( hr == S_OK, "got hr %#lx.\n", hr );
            ok( sensor != (IInspectable *)0xdeadbeef, "the result is not set.\n" );
            if (sensor) IInspectable_Release( sensor ); /* a computer that has it */
            IGyrometerStatics_Release( statics );
            IActivationFactory_Release( factory );
        }
        winetest_pop_context();
    }
}

START_TEST(sensors)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx.\n", hr );
    test_GetDefault();
    RoUninitialize();
}
