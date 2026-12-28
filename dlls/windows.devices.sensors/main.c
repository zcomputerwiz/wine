/* WinRT Windows.Devices.Sensors: this system has none of them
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
#include "winstring.h"

#include "activation.h"
#include "roapi.h"

#define WIDL_using_Windows_Foundation
#define WIDL_using_Windows_Foundation_Collections
#include "windows.foundation.h"
#define WIDL_using_Windows_Devices_Sensors
#include "windows.devices.sensors.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(sensors);

/* The first static interface of every sensor's class has GetDefault as its only method, so one table serves for all. */
struct sensor_statics
{
    IActivationFactory IActivationFactory_iface;
    IGyrometerStatics statics_iface;
    LONG ref;
    const WCHAR *class_name;
    const GUID *iid;
};

static inline struct sensor_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct sensor_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct sensor_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, impl->iid ))
        *out = &impl->statics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    const WCHAR *name = impl_from_IActivationFactory( iface )->class_name;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p.\n", iface, instance );
    *instance = NULL;
    return E_NOTIMPL; /* a device is not made by its class */
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

static inline struct sensor_statics *impl_from_IGyrometerStatics( IGyrometerStatics *iface )
{
    return CONTAINING_RECORD( iface, struct sensor_statics, statics_iface );
}

static HRESULT WINAPI statics_QueryInterface( IGyrometerStatics *iface, REFIID iid, void **out )
{
    return factory_QueryInterface( &impl_from_IGyrometerStatics( iface )->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI statics_AddRef( IGyrometerStatics *iface )
{
    return factory_AddRef( &impl_from_IGyrometerStatics( iface )->IActivationFactory_iface );
}

static ULONG WINAPI statics_Release( IGyrometerStatics *iface )
{
    return factory_Release( &impl_from_IGyrometerStatics( iface )->IActivationFactory_iface );
}

static HRESULT WINAPI statics_GetIids( IGyrometerStatics *iface, ULONG *iid_count, IID **iids )
{
    return factory_GetIids( &impl_from_IGyrometerStatics( iface )->IActivationFactory_iface, iid_count, iids );
}

static HRESULT WINAPI statics_GetRuntimeClassName( IGyrometerStatics *iface, HSTRING *class_name )
{
    return factory_GetRuntimeClassName( &impl_from_IGyrometerStatics( iface )->IActivationFactory_iface, class_name );
}

static HRESULT WINAPI statics_GetTrustLevel( IGyrometerStatics *iface, TrustLevel *trust_level )
{
    return factory_GetTrustLevel( &impl_from_IGyrometerStatics( iface )->IActivationFactory_iface, trust_level );
}

static HRESULT WINAPI statics_GetDefault( IGyrometerStatics *iface, IInspectable **result )
{
    FIXME( "%s: the sensors of the system are not looked for, reported as none.\n",
           debugstr_w( impl_from_IGyrometerStatics( iface )->class_name ) );
    /* what Windows answers on a computer without the sensor */
    *result = NULL;
    return S_OK;
}

static const IGyrometerStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* I<Sensor>Statics methods */
    statics_GetDefault,
};

#define SENSOR( name ) {{&factory_vtbl}, {&statics_vtbl}, 1, RuntimeClass_Windows_Devices_Sensors_##name, &IID_I##name##Statics}
static struct sensor_statics sensors[] =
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

HRESULT WINAPI DllGetClassObject( REFCLSID clsid, REFIID riid, void **out )
{
    FIXME( "clsid %s, riid %s, out %p stub!\n", debugstr_guid( clsid ), debugstr_guid( riid ), out );
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllGetActivationFactory( HSTRING classid, IActivationFactory **factory )
{
    const WCHAR *name = WindowsGetStringRawBuffer( classid, NULL );
    unsigned int i;

    TRACE( "classid %s, factory %p.\n", debugstr_hstring( classid ), factory );

    *factory = NULL;
    for (i = 0; i < ARRAY_SIZE(sensors); ++i)
    {
        if (wcscmp( name, sensors[i].class_name )) continue;
        *factory = &sensors[i].IActivationFactory_iface;
        IActivationFactory_AddRef( *factory );
        return S_OK;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
