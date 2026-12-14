/*
 * Windows.ApplicationModel.FullTrustProcessLauncher (WineExplorer docs/uwp/APP_SERVICES.md, phase 5)
 *
 * Copyright 2026 WineExplorer contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*
 * The launches go to the app-service broker (LAUNCH, wine/appservice_broker.h), which takes the caller's package
 * and application from its token and starts the full-trust executable that the package's catalog record names.
 * Each call returns an IAsyncAction that a threadpool thread completes with the broker's answer (measured on
 * Windows: an unknown group 0x80070057, an application without the extension 0x80080204, an unknown application
 * 0x80070490, each as the action's error).
 */

#include "private.h"
#include "appservice_private.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(model);

/* ---- the action ---- */

struct launch_action
{
    IAsyncAction IAsyncAction_iface;
    IAsyncInfo IAsyncInfo_iface;
    LONG ref;
    SRWLOCK lock;
    IAsyncActionCompletedHandler *handler;
    AsyncStatus status;
    HRESULT error;
    UINT32 id;
    WCHAR *app, *group;     /* what to launch: empty for the caller's own application, the default group */
};

static inline struct launch_action *impl_from_IAsyncAction( IAsyncAction *iface )
{
    return CONTAINING_RECORD( iface, struct launch_action, IAsyncAction_iface );
}

static inline struct launch_action *impl_from_IAsyncInfo( IAsyncInfo *iface )
{
    return CONTAINING_RECORD( iface, struct launch_action, IAsyncInfo_iface );
}

static HRESULT WINAPI action_QueryInterface( IAsyncAction *iface, REFIID iid, void **out )
{
    struct launch_action *impl = impl_from_IAsyncAction( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAsyncAction ))
        *out = &impl->IAsyncAction_iface;
    else if (IsEqualGUID( iid, &IID_IAsyncInfo )) *out = &impl->IAsyncInfo_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI action_AddRef( IAsyncAction *iface )
{
    return InterlockedIncrement( &impl_from_IAsyncAction( iface )->ref );
}

static ULONG WINAPI action_Release( IAsyncAction *iface )
{
    struct launch_action *impl = impl_from_IAsyncAction( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->handler) IAsyncActionCompletedHandler_Release( impl->handler );
        free( impl->app );
        free( impl->group );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI action_GetIids( IAsyncAction *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IAsyncAction;
    list[1] = IID_IAsyncInfo;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI action_GetRuntimeClassName( IAsyncAction *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Foundation.IAsyncAction";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI action_GetTrustLevel( IAsyncAction *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI action_put_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler *handler )
{
    struct launch_action *impl = impl_from_IAsyncAction( iface );
    AsyncStatus status;

    TRACE( "iface %p, handler %p.\n", iface, handler );

    if (!handler) return E_INVALIDARG;
    AcquireSRWLockExclusive( &impl->lock );
    if (impl->handler)
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    }
    impl->handler = handler;
    IAsyncActionCompletedHandler_AddRef( handler );
    status = impl->status;
    ReleaseSRWLockExclusive( &impl->lock );
    if (status != Started) IAsyncActionCompletedHandler_Invoke( handler, iface, status );
    return S_OK;
}

static HRESULT WINAPI action_get_Completed( IAsyncAction *iface, IAsyncActionCompletedHandler **handler )
{
    struct launch_action *impl = impl_from_IAsyncAction( iface );

    AcquireSRWLockExclusive( &impl->lock );
    if ((*handler = impl->handler)) IAsyncActionCompletedHandler_AddRef( *handler );
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI action_GetResults( IAsyncAction *iface )
{
    struct launch_action *impl = impl_from_IAsyncAction( iface );
    HRESULT hr;

    TRACE( "iface %p.\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    switch (impl->status)
    {
    case Completed: hr = S_OK; break;
    case Error: hr = impl->error; break;
    case Canceled: hr = E_ILLEGAL_STATE_CHANGE; break;
    default: hr = E_ILLEGAL_METHOD_CALL; break;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static const struct IAsyncActionVtbl action_vtbl =
{
    action_QueryInterface,
    action_AddRef,
    action_Release,
    action_GetIids,
    action_GetRuntimeClassName,
    action_GetTrustLevel,
    action_put_Completed,
    action_get_Completed,
    action_GetResults,
};

DEFINE_IINSPECTABLE_( action_info, IAsyncInfo, struct launch_action, info_impl_from_IAsyncInfo, IAsyncInfo_iface,
                      &impl->IAsyncAction_iface )

static HRESULT WINAPI action_info_get_Id( IAsyncInfo *iface, UINT32 *id )
{
    *id = impl_from_IAsyncInfo( iface )->id;
    return S_OK;
}

static HRESULT WINAPI action_info_get_Status( IAsyncInfo *iface, AsyncStatus *status )
{
    struct launch_action *impl = impl_from_IAsyncInfo( iface );

    AcquireSRWLockExclusive( &impl->lock );
    *status = impl->status;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI action_info_get_ErrorCode( IAsyncInfo *iface, HRESULT *code )
{
    struct launch_action *impl = impl_from_IAsyncInfo( iface );

    AcquireSRWLockExclusive( &impl->lock );
    *code = impl->status == Error ? impl->error :
            impl->status == Canceled ? HRESULT_FROM_WIN32( ERROR_CANCELLED ) : S_OK;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI action_info_Cancel( IAsyncInfo *iface )
{
    struct launch_action *impl = impl_from_IAsyncInfo( iface );
    IAsyncActionCompletedHandler *handler = NULL;

    /* the launch itself goes on: a canceled action only drops its result, as an operation does */
    AcquireSRWLockExclusive( &impl->lock );
    if (impl->status == Started)
    {
        impl->status = Canceled;
        if ((handler = impl->handler)) IAsyncActionCompletedHandler_AddRef( handler );
    }
    ReleaseSRWLockExclusive( &impl->lock );
    if (handler)
    {
        IAsyncActionCompletedHandler_Invoke( handler, &impl->IAsyncAction_iface, Canceled );
        IAsyncActionCompletedHandler_Release( handler );
    }
    return S_OK;
}

static HRESULT WINAPI action_info_Close( IAsyncInfo *iface )
{
    return S_OK;
}

static const struct IAsyncInfoVtbl action_info_vtbl =
{
    action_info_QueryInterface,
    action_info_AddRef,
    action_info_Release,
    action_info_GetIids,
    action_info_GetRuntimeClassName,
    action_info_GetTrustLevel,
    action_info_get_Id,
    action_info_get_Status,
    action_info_get_ErrorCode,
    action_info_Cancel,
    action_info_Close,
};

static void CALLBACK launch_proc( TP_CALLBACK_INSTANCE *instance, void *context )
{
    struct launch_action *impl = context;
    IAsyncActionCompletedHandler *handler = NULL;
    AsyncStatus status;
    HRESULT hr;

    hr = as_link_launch( impl->app, wcslen( impl->app ), impl->group, wcslen( impl->group ) );
    TRACE( "app %s, group %s: %#lx.\n", debugstr_w( impl->app ), debugstr_w( impl->group ), hr );

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->status == Started)
    {
        impl->status = SUCCEEDED(hr) ? Completed : Error;
        impl->error = hr;
        if ((handler = impl->handler)) IAsyncActionCompletedHandler_AddRef( handler );
    }
    status = impl->status;
    ReleaseSRWLockExclusive( &impl->lock );
    if (handler)
    {
        IAsyncActionCompletedHandler_Invoke( handler, &impl->IAsyncAction_iface, status );
        IAsyncActionCompletedHandler_Release( handler );
    }
    IAsyncAction_Release( &impl->IAsyncAction_iface );
}

static WCHAR *dup_hstring( HSTRING str )
{
    UINT32 len;
    const WCHAR *buffer = WindowsGetStringRawBuffer( str, &len );
    WCHAR *ret;

    if (!(ret = malloc( (len + 1) * sizeof(WCHAR) ))) return NULL;
    memcpy( ret, buffer, len * sizeof(WCHAR) );
    ret[len] = 0;
    return ret;
}

/* does the string hold a NUL before its end? (it would cut a name short at the broker) */
static BOOL has_embedded_nul( HSTRING str )
{
    UINT32 len, i;
    const WCHAR *buffer = WindowsGetStringRawBuffer( str, &len );

    for (i = 0; i < len; i++) if (!buffer[i]) return TRUE;
    return FALSE;
}

static HRESULT launch( HSTRING app, HSTRING group, IAsyncAction **operation )
{
    static LONG next_id;
    struct launch_action *impl;

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (has_embedded_nul( app ) || has_embedded_nul( group )) return E_INVALIDARG;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAsyncAction_iface.lpVtbl = &action_vtbl;
    impl->IAsyncInfo_iface.lpVtbl = &action_info_vtbl;
    impl->ref = 2;   /* the caller's and the launch's */
    impl->status = Started;
    impl->id = InterlockedIncrement( &next_id );
    InitializeSRWLock( &impl->lock );
    if (!(impl->app = dup_hstring( app )) || !(impl->group = dup_hstring( group )))
    {
        free( impl->app );
        free( impl );
        return E_OUTOFMEMORY;
    }
    if (!TrySubmitThreadpoolCallback( launch_proc, impl, NULL ))
    {
        ERR( "cannot queue the launch: %lu\n", GetLastError() );
        free( impl->app );
        free( impl->group );
        free( impl );
        return HRESULT_FROM_WIN32( GetLastError() );
    }
    *operation = &impl->IAsyncAction_iface;
    return S_OK;
}

/* ---- the statics ---- */

struct launcher_statics
{
    IActivationFactory IActivationFactory_iface;
    IFullTrustProcessLauncherStatics IFullTrustProcessLauncherStatics_iface;
    LONG ref;
};

static inline struct launcher_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct launcher_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct launcher_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IFullTrustProcessLauncherStatics ))
        *out = &impl->IFullTrustProcessLauncherStatics_iface;
    else
    {
        *out = NULL;
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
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
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p: a static class.\n", iface, instance );
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IFullTrustProcessLauncherStatics, struct launcher_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_LaunchFullTrustProcessForCurrentAppAsync( IFullTrustProcessLauncherStatics *iface,
                                                                        IAsyncAction **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );
    return launch( NULL, NULL, operation );
}

static HRESULT WINAPI statics_LaunchFullTrustProcessForCurrentAppWithParameterGroupIdAsync(
        IFullTrustProcessLauncherStatics *iface, HSTRING group, IAsyncAction **operation )
{
    TRACE( "iface %p, group %s, operation %p.\n", iface, debugstr_hstring( group ), operation );
    return launch( NULL, group, operation );
}

static HRESULT WINAPI statics_LaunchFullTrustProcessForAppAsync( IFullTrustProcessLauncherStatics *iface, HSTRING app,
                                                                 IAsyncAction **operation )
{
    TRACE( "iface %p, app %s, operation %p.\n", iface, debugstr_hstring( app ), operation );
    if (!WindowsGetStringLen( app )) return E_INVALIDARG;
    return launch( app, NULL, operation );
}

static HRESULT WINAPI statics_LaunchFullTrustProcessForAppWithParameterGroupIdAsync(
        IFullTrustProcessLauncherStatics *iface, HSTRING app, HSTRING group, IAsyncAction **operation )
{
    TRACE( "iface %p, app %s, group %s, operation %p.\n", iface, debugstr_hstring( app ), debugstr_hstring( group ),
           operation );
    if (!WindowsGetStringLen( app )) return E_INVALIDARG;
    return launch( app, group, operation );
}

static const struct IFullTrustProcessLauncherStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_LaunchFullTrustProcessForCurrentAppAsync,
    statics_LaunchFullTrustProcessForCurrentAppWithParameterGroupIdAsync,
    statics_LaunchFullTrustProcessForAppAsync,
    statics_LaunchFullTrustProcessForAppWithParameterGroupIdAsync,
};

static struct launcher_statics launcher_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *fulltrust_launcher_factory = &launcher_statics.IActivationFactory_iface;
