/* WinRT GraphicsCaptureAccess
 *
 * Copyright (C) 2026 WineExplorer contributors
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

/* Every caller is allowed: Windows answers Allowed to a desktop program for both kinds, completed when the call returns
 * (host probe), and under Wine any process can already read the screen with BitBlt. */

#include "private.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(capture);

/* IAsyncOperation<AppCapabilityAccessStatus> that is done when made (backed by wine/winrt_async.h) */
#define WINRT_ASYNC_VALUE
#include "wine/winrt_async.h"

HRESULT async_access_status_completed( AppCapabilityAccessStatus value, IAsyncOperation_AppCapabilityAccessStatus **out )
{
    return winrt_completed_op_u32_create(
            &IID_IAsyncOperation_AppCapabilityAccessStatus,
            L"Windows.Foundation.IAsyncOperation`1<Windows.Security.Authorization.AppCapabilityAccess.AppCapabilityAccessStatus>",
            value, S_OK, (void **)out );
}

struct access_factory
{
    IActivationFactory IActivationFactory_iface;
    IGraphicsCaptureAccessStatics IGraphicsCaptureAccessStatics_iface;
};

static inline struct access_factory *access_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct access_factory, IActivationFactory_iface );
}

static HRESULT WINAPI access_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct access_factory *impl = access_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IGraphicsCaptureAccessStatics ))
        *out = &impl->IGraphicsCaptureAccessStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

DEFINE_STATIC_FACTORY_IINSPECTABLE( access_factory, struct access_factory, RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureAccess )

static const struct IActivationFactoryVtbl access_factory_vtbl =
{
    access_factory_QueryInterface,
    access_factory_AddRef,
    access_factory_Release,
    /* IInspectable methods */
    access_factory_GetIids,
    access_factory_GetRuntimeClassName,
    access_factory_GetTrustLevel,
    /* IActivationFactory methods */
    access_factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( access_statics, IGraphicsCaptureAccessStatics, struct access_factory, IActivationFactory_iface )

static HRESULT WINAPI access_statics_RequestAccessAsync( IGraphicsCaptureAccessStatics *iface, GraphicsCaptureAccessKind kind,
                                                         IAsyncOperation_AppCapabilityAccessStatus **result )
{
    TRACE( "iface %p, kind %d, result %p.\n", iface, kind, result );

    /* Windows ends the process on an unknown kind (host probe) */
    if (kind != GraphicsCaptureAccessKind_Borderless && kind != GraphicsCaptureAccessKind_Programmatic) return E_INVALIDARG;
    return async_access_status_completed( AppCapabilityAccessStatus_Allowed, result );
}

static const struct IGraphicsCaptureAccessStaticsVtbl access_statics_vtbl =
{
    access_statics_QueryInterface,
    access_statics_AddRef,
    access_statics_Release,
    /* IInspectable methods */
    access_statics_GetIids,
    access_statics_GetRuntimeClassName,
    access_statics_GetTrustLevel,
    /* IGraphicsCaptureAccessStatics methods */
    access_statics_RequestAccessAsync,
};

static struct access_factory access_statics =
{
    {&access_factory_vtbl},
    {&access_statics_vtbl},
};

IActivationFactory *access_factory = &access_statics.IActivationFactory_iface;
