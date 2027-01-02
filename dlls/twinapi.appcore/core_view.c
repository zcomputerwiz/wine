/*
 * CoreApplicationView and launch activation (WineExplorer UWP compatibility, U1.1)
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

#include "private.h"
#include "roapi.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

/* ---- event handler list (backed by wine/winrt_events.h) ------------------------------------------- */

#include "wine/winrt_events.h"

HRESULT handler_list_add( struct list *list, CRITICAL_SECTION *cs, IUnknown *handler, EventRegistrationToken *token )
{
    return winrt_event_add_cs( list, cs, 0, handler, token );
}

HRESULT handler_list_remove( struct list *list, CRITICAL_SECTION *cs, EventRegistrationToken token )
{
    return winrt_event_remove_cs( list, cs, 0, token );
}

IUnknown **handler_list_snapshot( struct list *list, CRITICAL_SECTION *cs, unsigned int *count )
{
    return winrt_event_snapshot_cs( list, cs, 0, FALSE, count );
}

void handler_list_snapshot_free( IUnknown **handlers, unsigned int count )
{
    winrt_event_snapshot_free( handlers, count );
}

/* One lock for every agile object's string properties: the accesses are short, and the old string is deleted after
 * the lock is left. */
static SRWLOCK agile_strings_lock = SRWLOCK_INIT;

HRESULT agile_string_get( HSTRING *field, HSTRING *value )
{
    HRESULT hr;

    AcquireSRWLockShared( &agile_strings_lock );
    hr = WindowsDuplicateString( *field, value );
    ReleaseSRWLockShared( &agile_strings_lock );
    return hr;
}

HRESULT agile_string_set( HSTRING *field, HSTRING value )
{
    HSTRING copy, old;
    HRESULT hr;

    if (FAILED(hr = WindowsDuplicateString( value, &copy ))) return hr;
    AcquireSRWLockExclusive( &agile_strings_lock );
    old = *field;
    *field = copy;
    ReleaseSRWLockExclusive( &agile_strings_lock );
    WindowsDeleteString( old );
    return S_OK;
}

void handler_list_clear( struct list *list )
{
    winrt_event_clear( list );
}

/* ---- a dispatcher callback made of a function ----------------------------------------------------- */

struct callback_handler
{
    IDispatchedHandler IDispatchedHandler_iface;
    LONG ref;
    void (*callback)( void *context );
    void *context;
};

static inline struct callback_handler *impl_from_IDispatchedHandler( IDispatchedHandler *iface )
{
    return CONTAINING_RECORD( iface, struct callback_handler, IDispatchedHandler_iface );
}

static HRESULT WINAPI callback_handler_QueryInterface( IDispatchedHandler *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IDispatchedHandler ))
    {
        *out = iface;
        IDispatchedHandler_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI callback_handler_AddRef( IDispatchedHandler *iface )
{
    return InterlockedIncrement( &impl_from_IDispatchedHandler( iface )->ref );
}

static ULONG WINAPI callback_handler_Release( IDispatchedHandler *iface )
{
    struct callback_handler *impl = impl_from_IDispatchedHandler( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI callback_handler_Invoke( IDispatchedHandler *iface )
{
    struct callback_handler *impl = impl_from_IDispatchedHandler( iface );

    impl->callback( impl->context );
    return S_OK;
}

static const IDispatchedHandlerVtbl callback_handler_vtbl =
{
    callback_handler_QueryInterface,
    callback_handler_AddRef,
    callback_handler_Release,
    callback_handler_Invoke,
};

/* Run a function on the thread of a dispatcher, at normal priority, in order with what is queued. */
HRESULT dispatch_callback( ICoreDispatcher *dispatcher, void (*callback)( void *context ), void *context )
{
    struct callback_handler *handler;
    IAsyncAction *action;
    HRESULT hr;

    if (!(handler = calloc( 1, sizeof(*handler) ))) return E_OUTOFMEMORY;
    handler->IDispatchedHandler_iface.lpVtbl = &callback_handler_vtbl;
    handler->ref = 1;
    handler->callback = callback;
    handler->context = context;
    hr = ICoreDispatcher_RunAsync( dispatcher, CoreDispatcherPriority_Normal, &handler->IDispatchedHandler_iface,
                                   &action );
    IDispatchedHandler_Release( &handler->IDispatchedHandler_iface );
    if (SUCCEEDED(hr)) IAsyncAction_Release( action );
    return hr;
}

/* ---- the splash screen of a launch activation ------------------------------------------------------ */

struct splash_screen
{
    ISplashScreen ISplashScreen_iface;
    struct weak_reference_source weak_source;
    CRITICAL_SECTION cs;
    struct list dismissed_handlers;
};

static inline struct splash_screen *impl_from_ISplashScreen( ISplashScreen *iface )
{
    return CONTAINING_RECORD( iface, struct splash_screen, ISplashScreen_iface );
}

static HRESULT WINAPI splash_QueryInterface( ISplashScreen *iface, REFIID iid, void **out )
{
    struct splash_screen *impl = impl_from_ISplashScreen( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_ISplashScreen ))
    {
        *out = iface;
        ISplashScreen_AddRef( iface );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_source.IWeakReferenceSource_iface;
        ISplashScreen_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI splash_AddRef( ISplashScreen *iface )
{
    return weak_reference_strong_add_ref( &impl_from_ISplashScreen( iface )->weak_source );
}

static ULONG WINAPI splash_Release( ISplashScreen *iface )
{
    struct splash_screen *impl = impl_from_ISplashScreen( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    if (!ref)
    {
        handler_list_clear( &impl->dismissed_handlers );
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI splash_GetIids( ISplashScreen *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI splash_GetRuntimeClassName( ISplashScreen *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.Activation.SplashScreen", 49, name );
}

static HRESULT WINAPI splash_GetTrustLevel( ISplashScreen *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI splash_get_ImageLocation( ISplashScreen *iface, Rect *value )
{
    FIXME( "iface %p, value %p: the splash image is not shown.\n", iface, value );
    memset( value, 0, sizeof(*value) );
    return S_OK;
}

static HRESULT WINAPI splash_add_Dismissed( ISplashScreen *iface, ITypedEventHandler_SplashScreen_IInspectable *handler,
                                            EventRegistrationToken *token )
{
    struct splash_screen *impl = impl_from_ISplashScreen( iface );

    FIXME( "iface %p, handler %p, token %p: never raised.\n", iface, handler, token );
    return handler_list_add( &impl->dismissed_handlers, &impl->cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI splash_remove_Dismissed( ISplashScreen *iface, EventRegistrationToken token )
{
    struct splash_screen *impl = impl_from_ISplashScreen( iface );
    return handler_list_remove( &impl->dismissed_handlers, &impl->cs, token );
}

static const ISplashScreenVtbl splash_vtbl =
{
    splash_QueryInterface,
    splash_AddRef,
    splash_Release,
    splash_GetIids,
    splash_GetRuntimeClassName,
    splash_GetTrustLevel,
    splash_get_ImageLocation,
    splash_add_Dismissed,
    splash_remove_Dismissed,
};

static HRESULT splash_create( ISplashScreen **out )
{
    struct splash_screen *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ISplashScreen_iface.lpVtbl = &splash_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)&impl->ISplashScreen_iface )))
    {
        free( impl );
        return hr;
    }
    list_init( &impl->dismissed_handlers );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": splash_screen.cs");
    *out = &impl->ISplashScreen_iface;
    return S_OK;
}

/* ---- the arguments of an activation: a launch, or a link (protocol) ------------------------------- */

/* A launch as on Windows 11 (tests/uwp/xaml/cx-probe, LaunchProbe.cpp): the user of the launch, no prelaunch, no tile
 * information, no view switcher, CurrentlyShownApplicationViewId 0. The two kinds are different runtime classes with some
 * interfaces in common; each answers for its own only. */
struct launch_args
{
    IActivatedEventArgs IActivatedEventArgs_iface;
    ILaunchActivatedEventArgs ILaunchActivatedEventArgs_iface;
    ILaunchActivatedEventArgs2 ILaunchActivatedEventArgs2_iface;
    IActivatedEventArgsWithUser IActivatedEventArgsWithUser_iface;
    IPrelaunchActivatedEventArgs IPrelaunchActivatedEventArgs_iface;
    IApplicationViewActivatedEventArgs IApplicationViewActivatedEventArgs_iface;
    IViewSwitcherProvider IViewSwitcherProvider_iface;
    IProtocolActivatedEventArgs IProtocolActivatedEventArgs_iface;
    IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData_iface;
    LONG ref;
    ActivationKind kind;     /* Launch or Protocol */
    ApplicationExecutionState previous;
    IUriRuntimeClass *uri;   /* a link's */
    HSTRING caller;          /* a link's: the package family of the caller, empty for a program without a package */
    HSTRING arguments;
    HSTRING tile_id;
    ISplashScreen *splash;
    IUser *user;
};

static inline struct launch_args *impl_from_IActivatedEventArgs( IActivatedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct launch_args, IActivatedEventArgs_iface );
}

static inline struct launch_args *impl_from_ILaunchActivatedEventArgs( ILaunchActivatedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct launch_args, ILaunchActivatedEventArgs_iface );
}

static HRESULT launch_args_class_name( const struct launch_args *args, HSTRING *name )
{
    static const WCHAR launch[] = L"Windows.ApplicationModel.Activation.LaunchActivatedEventArgs";
    static const WCHAR protocol[] = L"Windows.ApplicationModel.Activation.ProtocolActivatedEventArgs";

    if (args->kind == ActivationKind_Protocol) return WindowsCreateString( protocol, ARRAY_SIZE(protocol) - 1, name );
    return WindowsCreateString( launch, ARRAY_SIZE(launch) - 1, name );
}

static HRESULT launch_args_query( struct launch_args *args, REFIID iid, void **out )
{
    BOOL launch = args->kind == ActivationKind_Launch;

    /* agile, as the class is on Windows: they are fixed when made */
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivatedEventArgs ))
        *out = &args->IActivatedEventArgs_iface;
    else if (launch && IsEqualGUID( iid, &IID_ILaunchActivatedEventArgs ))
        *out = &args->ILaunchActivatedEventArgs_iface;
    else if (launch && IsEqualGUID( iid, &IID_ILaunchActivatedEventArgs2 ))
        *out = &args->ILaunchActivatedEventArgs2_iface;
    else if (IsEqualGUID( iid, &IID_IActivatedEventArgsWithUser ))
        *out = &args->IActivatedEventArgsWithUser_iface;
    else if (!launch && IsEqualGUID( iid, &IID_IProtocolActivatedEventArgs ))
        *out = &args->IProtocolActivatedEventArgs_iface;
    else if (!launch && IsEqualGUID( iid, &IID_IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData ))
        *out = &args->IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData_iface;
    else if (launch && IsEqualGUID( iid, &IID_IPrelaunchActivatedEventArgs ))
        *out = &args->IPrelaunchActivatedEventArgs_iface;
    else if (IsEqualGUID( iid, &IID_IApplicationViewActivatedEventArgs ))
        *out = &args->IApplicationViewActivatedEventArgs_iface;
    else if (IsEqualGUID( iid, &IID_IViewSwitcherProvider ))
        *out = &args->IViewSwitcherProvider_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG launch_args_release( struct launch_args *args )
{
    ULONG ref = InterlockedDecrement( &args->ref );

    if (!ref)
    {
        WindowsDeleteString( args->arguments );
        WindowsDeleteString( args->tile_id );
        WindowsDeleteString( args->caller );
        if (args->uri) IUriRuntimeClass_Release( args->uri );
        if (args->splash) ISplashScreen_Release( args->splash );
        if (args->user) IUser_Release( args->user );
        free( args );
    }
    return ref;
}

static HRESULT WINAPI activated_args_QueryInterface( IActivatedEventArgs *iface, REFIID iid, void **out )
{
    return launch_args_query( impl_from_IActivatedEventArgs( iface ), iid, out );
}

static ULONG WINAPI activated_args_AddRef( IActivatedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IActivatedEventArgs( iface )->ref );
}

static ULONG WINAPI activated_args_Release( IActivatedEventArgs *iface )
{
    return launch_args_release( impl_from_IActivatedEventArgs( iface ) );
}

static HRESULT WINAPI activated_args_GetIids( IActivatedEventArgs *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI activated_args_GetRuntimeClassName( IActivatedEventArgs *iface, HSTRING *name )
{
    return launch_args_class_name( impl_from_IActivatedEventArgs( iface ), name );
}

static HRESULT WINAPI activated_args_GetTrustLevel( IActivatedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI activated_args_get_Kind( IActivatedEventArgs *iface, ActivationKind *value )
{
    *value = impl_from_IActivatedEventArgs( iface )->kind;
    return S_OK;
}

static HRESULT WINAPI activated_args_get_PreviousExecutionState( IActivatedEventArgs *iface,
                                                                 ApplicationExecutionState *value )
{
    *value = impl_from_IActivatedEventArgs( iface )->previous;
    return S_OK;
}

static HRESULT WINAPI activated_args_get_SplashScreen( IActivatedEventArgs *iface, ISplashScreen **value )
{
    struct launch_args *args = impl_from_IActivatedEventArgs( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    ISplashScreen_AddRef( *value = args->splash );
    return S_OK;
}

static const IActivatedEventArgsVtbl activated_args_vtbl =
{
    activated_args_QueryInterface,
    activated_args_AddRef,
    activated_args_Release,
    activated_args_GetIids,
    activated_args_GetRuntimeClassName,
    activated_args_GetTrustLevel,
    activated_args_get_Kind,
    activated_args_get_PreviousExecutionState,
    activated_args_get_SplashScreen,
};

static HRESULT WINAPI launch_args_QueryInterface( ILaunchActivatedEventArgs *iface, REFIID iid, void **out )
{
    return launch_args_query( impl_from_ILaunchActivatedEventArgs( iface ), iid, out );
}

static ULONG WINAPI launch_args_AddRef( ILaunchActivatedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_ILaunchActivatedEventArgs( iface )->ref );
}

static ULONG WINAPI launch_args_Release( ILaunchActivatedEventArgs *iface )
{
    return launch_args_release( impl_from_ILaunchActivatedEventArgs( iface ) );
}

static HRESULT WINAPI launch_args_GetIids( ILaunchActivatedEventArgs *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI launch_args_GetRuntimeClassName( ILaunchActivatedEventArgs *iface, HSTRING *name )
{
    return launch_args_class_name( impl_from_ILaunchActivatedEventArgs( iface ), name );
}

static HRESULT WINAPI launch_args_GetTrustLevel( ILaunchActivatedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI launch_args_get_Arguments( ILaunchActivatedEventArgs *iface, HSTRING *value )
{
    return WindowsDuplicateString( impl_from_ILaunchActivatedEventArgs( iface )->arguments, value );
}

static HRESULT WINAPI launch_args_get_TileId( ILaunchActivatedEventArgs *iface, HSTRING *value )
{
    return WindowsDuplicateString( impl_from_ILaunchActivatedEventArgs( iface )->tile_id, value );
}

static const ILaunchActivatedEventArgsVtbl launch_args_vtbl =
{
    launch_args_QueryInterface,
    launch_args_AddRef,
    launch_args_Release,
    launch_args_GetIids,
    launch_args_GetRuntimeClassName,
    launch_args_GetTrustLevel,
    launch_args_get_Arguments,
    launch_args_get_TileId,
};

DEFINE_IINSPECTABLE( launch_args2, ILaunchActivatedEventArgs2, struct launch_args, IActivatedEventArgs_iface )

static HRESULT WINAPI launch_args2_get_TileActivatedInfo( ILaunchActivatedEventArgs2 *iface, ITileActivatedInfo **value )
{
    *value = NULL;
    return S_OK;
}

static const ILaunchActivatedEventArgs2Vtbl launch_args2_vtbl =
{
    launch_args2_QueryInterface,
    launch_args2_AddRef,
    launch_args2_Release,
    launch_args2_GetIids,
    launch_args2_GetRuntimeClassName,
    launch_args2_GetTrustLevel,
    launch_args2_get_TileActivatedInfo,
};

DEFINE_IINSPECTABLE( with_user, IActivatedEventArgsWithUser, struct launch_args, IActivatedEventArgs_iface )

static HRESULT WINAPI with_user_get_User( IActivatedEventArgsWithUser *iface, IUser **value )
{
    struct launch_args *args = impl_from_IActivatedEventArgsWithUser( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    if ((*value = args->user)) IUser_AddRef( args->user );
    return S_OK;
}

static const IActivatedEventArgsWithUserVtbl with_user_vtbl =
{
    with_user_QueryInterface,
    with_user_AddRef,
    with_user_Release,
    with_user_GetIids,
    with_user_GetRuntimeClassName,
    with_user_GetTrustLevel,
    with_user_get_User,
};

DEFINE_IINSPECTABLE( prelaunch, IPrelaunchActivatedEventArgs, struct launch_args, IActivatedEventArgs_iface )

static HRESULT WINAPI prelaunch_get_PrelaunchActivated( IPrelaunchActivatedEventArgs *iface, boolean *value )
{
    *value = FALSE;
    return S_OK;
}

static const IPrelaunchActivatedEventArgsVtbl prelaunch_vtbl =
{
    prelaunch_QueryInterface,
    prelaunch_AddRef,
    prelaunch_Release,
    prelaunch_GetIids,
    prelaunch_GetRuntimeClassName,
    prelaunch_GetTrustLevel,
    prelaunch_get_PrelaunchActivated,
};

DEFINE_IINSPECTABLE( view_activated, IApplicationViewActivatedEventArgs, struct launch_args, IActivatedEventArgs_iface )

static HRESULT WINAPI view_activated_get_CurrentlyShownApplicationViewId( IApplicationViewActivatedEventArgs *iface, INT32 *value )
{
    *value = 0;
    return S_OK;
}

static const IApplicationViewActivatedEventArgsVtbl view_activated_vtbl =
{
    view_activated_QueryInterface,
    view_activated_AddRef,
    view_activated_Release,
    view_activated_GetIids,
    view_activated_GetRuntimeClassName,
    view_activated_GetTrustLevel,
    view_activated_get_CurrentlyShownApplicationViewId,
};

DEFINE_IINSPECTABLE( view_switcher, IViewSwitcherProvider, struct launch_args, IActivatedEventArgs_iface )

static HRESULT WINAPI view_switcher_get_ViewSwitcher( IViewSwitcherProvider *iface, IActivationViewSwitcher **value )
{
    *value = NULL;
    return S_OK;
}

static const IViewSwitcherProviderVtbl view_switcher_vtbl =
{
    view_switcher_QueryInterface,
    view_switcher_AddRef,
    view_switcher_Release,
    view_switcher_GetIids,
    view_switcher_GetRuntimeClassName,
    view_switcher_GetTrustLevel,
    view_switcher_get_ViewSwitcher,
};

DEFINE_IINSPECTABLE( protocol_args, IProtocolActivatedEventArgs, struct launch_args, IActivatedEventArgs_iface )

static HRESULT WINAPI protocol_args_get_Uri( IProtocolActivatedEventArgs *iface, IUriRuntimeClass **value )
{
    struct launch_args *args = impl_from_IProtocolActivatedEventArgs( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IUriRuntimeClass_AddRef( *value = args->uri );
    return S_OK;
}

static const IProtocolActivatedEventArgsVtbl protocol_args_vtbl =
{
    protocol_args_QueryInterface,
    protocol_args_AddRef,
    protocol_args_Release,
    protocol_args_GetIids,
    protocol_args_GetRuntimeClassName,
    protocol_args_GetTrustLevel,
    protocol_args_get_Uri,
};

DEFINE_IINSPECTABLE( protocol_caller, IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData, struct launch_args,
                     IActivatedEventArgs_iface )

static HRESULT WINAPI protocol_caller_get_CallerPackageFamilyName(
        IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData *iface, HSTRING *value )
{
    struct launch_args *args = impl_from_IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData( iface );
    return WindowsDuplicateString( args->caller, value );
}

/* only LaunchUriAsync with a ValueSet gives any, which does not exist here */
static HRESULT WINAPI protocol_caller_get_Data( IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData *iface,
                                                IPropertySet **value )
{
    *value = NULL;
    return S_OK;
}

static const IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndDataVtbl protocol_caller_vtbl =
{
    protocol_caller_QueryInterface,
    protocol_caller_AddRef,
    protocol_caller_Release,
    protocol_caller_GetIids,
    protocol_caller_GetRuntimeClassName,
    protocol_caller_GetTrustLevel,
    protocol_caller_get_CallerPackageFamilyName,
    protocol_caller_get_Data,
};

/* The arguments of a kind, without what is its own. A launch says NotRunning, as before. */
static HRESULT activation_args_create( ActivationKind kind, ApplicationExecutionState previous, struct launch_args **out )
{
    struct launch_args *args;
    HRESULT hr;

    if (!(args = calloc( 1, sizeof(*args) ))) return E_OUTOFMEMORY;
    args->kind = kind;
    args->previous = previous;
    args->IActivatedEventArgs_iface.lpVtbl = &activated_args_vtbl;
    args->ILaunchActivatedEventArgs_iface.lpVtbl = &launch_args_vtbl;
    args->ILaunchActivatedEventArgs2_iface.lpVtbl = &launch_args2_vtbl;
    args->IActivatedEventArgsWithUser_iface.lpVtbl = &with_user_vtbl;
    args->IPrelaunchActivatedEventArgs_iface.lpVtbl = &prelaunch_vtbl;
    args->IApplicationViewActivatedEventArgs_iface.lpVtbl = &view_activated_vtbl;
    args->IViewSwitcherProvider_iface.lpVtbl = &view_switcher_vtbl;
    args->IProtocolActivatedEventArgs_iface.lpVtbl = &protocol_args_vtbl;
    args->IProtocolActivatedEventArgsWithCallerPackageFamilyNameAndData_iface.lpVtbl = &protocol_caller_vtbl;
    args->ref = 1;
    if (FAILED(hr = splash_create( &args->splash )) || FAILED(hr = user_create( &args->user )))
    {
        launch_args_release( args );
        return hr;
    }
    *out = args;
    return S_OK;
}

HRESULT launch_args_create( const WCHAR *arguments, const WCHAR *tile_id, IActivatedEventArgs **out )
{
    struct launch_args *args;
    HRESULT hr;

    if (FAILED(hr = activation_args_create( ActivationKind_Launch, ApplicationExecutionState_NotRunning, &args ))) return hr;
    if (FAILED(hr = WindowsCreateString( arguments, wcslen( arguments ), &args->arguments )) ||
        FAILED(hr = WindowsCreateString( tile_id, wcslen( tile_id ), &args->tile_id )))
    {
        launch_args_release( args );
        return hr;
    }
    *out = &args->IActivatedEventArgs_iface;
    return S_OK;
}

/* A link: uri and caller (a package family name, or empty) are counted and come from the app-service broker. The text of the
 * link is never traced: links carry sign-in codes. One that is no URI fails, and the activation with it. */
HRESULT protocol_args_create( const WCHAR *uri, UINT32 uri_len, const WCHAR *caller, UINT32 caller_len,
                              ApplicationExecutionState previous, IActivatedEventArgs **out )
{
    static const WCHAR class_name[] = L"Windows.Foundation.Uri";
    IUriRuntimeClassFactory *factory = NULL;
    HSTRING name = NULL, text = NULL;
    struct launch_args *args;
    HRESULT hr;

    TRACE( "a link of %u characters, caller %s, previous state %d.\n", uri_len, debugstr_wn( caller, caller_len ), previous );

    if (FAILED(hr = activation_args_create( ActivationKind_Protocol, previous, &args ))) return hr;
    if (SUCCEEDED(hr = WindowsCreateString( caller, caller_len, &args->caller )) &&
        SUCCEEDED(hr = WindowsCreateString( uri, uri_len, &text )) &&
        SUCCEEDED(hr = WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, &name )) &&
        SUCCEEDED(hr = RoGetActivationFactory( name, &IID_IUriRuntimeClassFactory, (void **)&factory )))
    {
        hr = IUriRuntimeClassFactory_CreateUri( factory, text, &args->uri );
        IUriRuntimeClassFactory_Release( factory );
    }
    WindowsDeleteString( name );
    WindowsDeleteString( text );
    if (FAILED(hr))
    {
        launch_args_release( args );
        return hr;
    }
    *out = &args->IActivatedEventArgs_iface;
    return S_OK;
}

/* ---- CoreApplicationView -------------------------------------------------------------------------- */

struct core_view
{
    ICoreApplicationView ICoreApplicationView_iface;
    ICoreApplicationView2 ICoreApplicationView2_iface;
    ICoreApplicationView3 ICoreApplicationView3_iface;
    ICoreApplicationView5 ICoreApplicationView5_iface;
    struct weak_reference_source weak_reference_source;

    struct list entry;       /* the views of the process */
    DWORD thread_id;
    boolean is_main;
    ICoreWindow *window;
    ICoreDispatcher *dispatcher;
    ICoreApplicationViewTitleBar *title_bar;   /* made on first use, the same object after */
    /* As well. An object in the set may hold the view, and then neither ever goes. With one view for the life of the
     * process that costs nothing; once CreateNewView works, core_view_detach() has to break it: take the pointer out
     * under views_cs, release it after the lock. */
    IPropertySet *properties;
    LONG token;

    CRITICAL_SECTION cs;
    struct list activated_handlers;
};

static CRITICAL_SECTION views_cs;
static CRITICAL_SECTION_DEBUG views_cs_debug =
{
    0, 0, &views_cs,
    { &views_cs_debug.ProcessLocksList, &views_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": views_cs") }
};
static CRITICAL_SECTION views_cs = { &views_cs_debug, -1, 0, 0, 0, 0 };
static struct list views = LIST_INIT( views );

static inline struct core_view *impl_from_ICoreApplicationView( ICoreApplicationView *iface )
{
    return CONTAINING_RECORD( iface, struct core_view, ICoreApplicationView_iface );
}

static inline struct core_view *impl_from_ICoreApplicationView2( ICoreApplicationView2 *iface )
{
    return CONTAINING_RECORD( iface, struct core_view, ICoreApplicationView2_iface );
}

static HRESULT view_query( struct core_view *view, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_ICoreApplicationView ))
        *out = &view->ICoreApplicationView_iface;
    else if (IsEqualGUID( iid, &IID_ICoreApplicationView2 ))
        *out = &view->ICoreApplicationView2_iface;
    else if (IsEqualGUID( iid, &IID_ICoreApplicationView3 ))
        *out = &view->ICoreApplicationView3_iface;
    else if (IsEqualGUID( iid, &IID_ICoreApplicationView5 ))
        *out = &view->ICoreApplicationView5_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &view->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG view_release( struct core_view *view )
{
    ULONG ref;

    /* Lookups take a reference under this lock and must not find a dead view. */
    EnterCriticalSection( &views_cs );
    ref = weak_reference_strong_release( &view->weak_reference_source );
    if (!ref && view->entry.next) list_remove( &view->entry );
    LeaveCriticalSection( &views_cs );
    if (!ref)
    {
        handler_list_clear( &view->activated_handlers );
        if (view->title_bar) ICoreApplicationViewTitleBar_Release( view->title_bar );
        if (view->properties) IPropertySet_Release( view->properties );
        ICoreDispatcher_Release( view->dispatcher );
        ICoreWindow_Release( view->window );
        DeleteCriticalSection( &view->cs );
        free( view );
    }
    return ref;
}

static HRESULT WINAPI view_QueryInterface( ICoreApplicationView *iface, REFIID iid, void **out )
{
    return view_query( impl_from_ICoreApplicationView( iface ), iid, out );
}

static ULONG WINAPI view_AddRef( ICoreApplicationView *iface )
{
    return weak_reference_strong_add_ref( &impl_from_ICoreApplicationView( iface )->weak_reference_source );
}

static ULONG WINAPI view_Release( ICoreApplicationView *iface )
{
    return view_release( impl_from_ICoreApplicationView( iface ) );
}

static HRESULT WINAPI view_GetIids( ICoreApplicationView *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI view_GetRuntimeClassName( ICoreApplicationView *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.ApplicationModel.Core.CoreApplicationView", 49, name );
}

static HRESULT WINAPI view_GetTrustLevel( ICoreApplicationView *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view_get_CoreWindow( ICoreApplicationView *iface, ICoreWindow **value )
{
    struct core_view *view = impl_from_ICoreApplicationView( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    ICoreWindow_AddRef( *value = view->window );
    return S_OK;
}

static HRESULT WINAPI view_add_Activated( ICoreApplicationView *iface,
        ITypedEventHandler_CoreApplicationView_IActivatedEventArgs *handler, EventRegistrationToken *token )
{
    struct core_view *view = impl_from_ICoreApplicationView( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &view->activated_handlers, &view->cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI view_remove_Activated( ICoreApplicationView *iface, EventRegistrationToken token )
{
    struct core_view *view = impl_from_ICoreApplicationView( iface );

    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &view->activated_handlers, &view->cs, token );
}

static HRESULT WINAPI view_get_IsMain( ICoreApplicationView *iface, boolean *value )
{
    *value = impl_from_ICoreApplicationView( iface )->is_main;
    return S_OK;
}

static HRESULT WINAPI view_get_IsHosted( ICoreApplicationView *iface, boolean *value )
{
    *value = FALSE;
    return S_OK;
}

static const ICoreApplicationViewVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    view_get_CoreWindow,
    view_add_Activated,
    view_remove_Activated,
    view_get_IsMain,
    view_get_IsHosted,
};

static HRESULT WINAPI view2_QueryInterface( ICoreApplicationView2 *iface, REFIID iid, void **out )
{
    return view_query( impl_from_ICoreApplicationView2( iface ), iid, out );
}

static ULONG WINAPI view2_AddRef( ICoreApplicationView2 *iface )
{
    return weak_reference_strong_add_ref( &impl_from_ICoreApplicationView2( iface )->weak_reference_source );
}

static ULONG WINAPI view2_Release( ICoreApplicationView2 *iface )
{
    return view_release( impl_from_ICoreApplicationView2( iface ) );
}

static HRESULT WINAPI view2_GetIids( ICoreApplicationView2 *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI view2_GetRuntimeClassName( ICoreApplicationView2 *iface, HSTRING *name )
{
    return view_GetRuntimeClassName( &impl_from_ICoreApplicationView2( iface )->ICoreApplicationView_iface, name );
}

static HRESULT WINAPI view2_GetTrustLevel( ICoreApplicationView2 *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view2_get_Dispatcher( ICoreApplicationView2 *iface, ICoreDispatcher **value )
{
    struct core_view *view = impl_from_ICoreApplicationView2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    ICoreDispatcher_AddRef( *value = view->dispatcher );
    return S_OK;
}

static const ICoreApplicationView2Vtbl view2_vtbl =
{
    view2_QueryInterface,
    view2_AddRef,
    view2_Release,
    view2_GetIids,
    view2_GetRuntimeClassName,
    view2_GetTrustLevel,
    view2_get_Dispatcher,
};

static inline struct core_view *impl_from_ICoreApplicationView3( ICoreApplicationView3 *iface )
{
    return CONTAINING_RECORD( iface, struct core_view, ICoreApplicationView3_iface );
}

static HRESULT WINAPI view3_QueryInterface( ICoreApplicationView3 *iface, REFIID iid, void **out )
{
    return view_query( impl_from_ICoreApplicationView3( iface ), iid, out );
}

static ULONG WINAPI view3_AddRef( ICoreApplicationView3 *iface )
{
    return weak_reference_strong_add_ref( &impl_from_ICoreApplicationView3( iface )->weak_reference_source );
}

static ULONG WINAPI view3_Release( ICoreApplicationView3 *iface )
{
    return view_release( impl_from_ICoreApplicationView3( iface ) );
}

static HRESULT WINAPI view3_GetIids( ICoreApplicationView3 *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI view3_GetRuntimeClassName( ICoreApplicationView3 *iface, HSTRING *name )
{
    return view_GetRuntimeClassName( &impl_from_ICoreApplicationView3( iface )->ICoreApplicationView_iface, name );
}

static HRESULT WINAPI view3_GetTrustLevel( ICoreApplicationView3 *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view3_get_IsComponent( ICoreApplicationView3 *iface, boolean *value )
{
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

/* the view's title bar: one object for the view's lifetime */
static HRESULT WINAPI view3_get_TitleBar( ICoreApplicationView3 *iface, ICoreApplicationViewTitleBar **value )
{
    struct core_view *view = impl_from_ICoreApplicationView3( iface );
    ICoreApplicationViewTitleBar *bar = NULL;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    EnterCriticalSection( &view->cs );
    if (!view->title_bar && FAILED(hr = core_title_bar_create( &bar )))
    {
        LeaveCriticalSection( &view->cs );
        return hr;
    }
    if (!view->title_bar) view->title_bar = bar;
    ICoreApplicationViewTitleBar_AddRef( (*value = view->title_bar) );
    LeaveCriticalSection( &view->cs );
    return S_OK;
}

static HRESULT WINAPI view3_add_HostedViewClosing( ICoreApplicationView3 *iface,
        ITypedEventHandler_CoreApplicationView_HostedViewClosingEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p: never raised (no hosted views).\n", iface, handler, token );
    if (!handler || !token) return E_INVALIDARG;
    token->value = InterlockedIncrement( &impl_from_ICoreApplicationView3( iface )->token );
    return S_OK;
}

static HRESULT WINAPI view3_remove_HostedViewClosing( ICoreApplicationView3 *iface, EventRegistrationToken token )
{
    return S_OK;
}

static const ICoreApplicationView3Vtbl view3_vtbl =
{
    view3_QueryInterface,
    view3_AddRef,
    view3_Release,
    view3_GetIids,
    view3_GetRuntimeClassName,
    view3_GetTrustLevel,
    view3_get_IsComponent,
    view3_get_TitleBar,
    view3_add_HostedViewClosing,
    view3_remove_HostedViewClosing,
};

DEFINE_IINSPECTABLE( view5, ICoreApplicationView5, struct core_view, ICoreApplicationView_iface )

/* WinUI 2 keeps an object of its own here for as long as the view lives, and does without a check that the view has the interface */
static HRESULT WINAPI view5_get_Properties( ICoreApplicationView5 *iface, IPropertySet **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return property_bag_get( &impl_from_ICoreApplicationView5( iface )->properties, value );
}

static const ICoreApplicationView5Vtbl view5_vtbl =
{
    view5_QueryInterface,
    view5_AddRef,
    view5_Release,
    view5_GetIids,
    view5_GetRuntimeClassName,
    view5_GetTrustLevel,
    view5_get_Properties,
};

/* The view of a window; the window's thread is the view's thread. */
HRESULT core_view_create( ICoreWindow *window, boolean is_main, ICoreApplicationView **out )
{
    struct core_view *view;
    HRESULT hr;

    if (!(view = calloc( 1, sizeof(*view) ))) return E_OUTOFMEMORY;
    view->ICoreApplicationView_iface.lpVtbl = &view_vtbl;
    view->ICoreApplicationView2_iface.lpVtbl = &view2_vtbl;
    view->ICoreApplicationView3_iface.lpVtbl = &view3_vtbl;
    view->ICoreApplicationView5_iface.lpVtbl = &view5_vtbl;
    view->thread_id = GetCurrentThreadId();
    view->is_main = is_main;
    ICoreWindow_AddRef( view->window = window );
    if (FAILED(hr = ICoreWindow_get_Dispatcher( window, &view->dispatcher )))
    {
        ICoreWindow_Release( window );
        free( view );
        return hr;
    }
    if (FAILED(hr = weak_reference_source_init( &view->weak_reference_source, (IUnknown *)&view->ICoreApplicationView_iface )))
    {
        ICoreDispatcher_Release( view->dispatcher );
        ICoreWindow_Release( window );
        free( view );
        return hr;
    }
    list_init( &view->activated_handlers );
    InitializeCriticalSectionEx( &view->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    view->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": core_view.cs");

    EnterCriticalSection( &views_cs );
    list_add_tail( &views, &view->entry );
    LeaveCriticalSection( &views_cs );
    *out = &view->ICoreApplicationView_iface;
    return S_OK;
}

/* the view whose thread this is, with a reference, or NULL */
ICoreApplicationView *core_view_for_current_thread(void)
{
    struct core_view *view;
    ICoreApplicationView *ret = NULL;

    EnterCriticalSection( &views_cs );
    LIST_FOR_EACH_ENTRY( view, &views, struct core_view, entry )
    {
        if (view->thread_id != GetCurrentThreadId()) continue;
        ICoreApplicationView_AddRef( ret = &view->ICoreApplicationView_iface );
        break;
    }
    LeaveCriticalSection( &views_cs );
    return ret;
}

/* the main view, with a reference, or NULL */
ICoreApplicationView *core_view_main(void)
{
    struct core_view *view;
    ICoreApplicationView *ret = NULL;

    EnterCriticalSection( &views_cs );
    LIST_FOR_EACH_ENTRY( view, &views, struct core_view, entry )
    {
        if (!view->is_main) continue;
        ICoreApplicationView_AddRef( ret = &view->ICoreApplicationView_iface );
        break;
    }
    LeaveCriticalSection( &views_cs );
    return ret;
}

/* the view and its thread are gone: it is no longer found */
void core_view_detach( ICoreApplicationView *iface )
{
    struct core_view *view = impl_from_ICoreApplicationView( iface );

    EnterCriticalSection( &views_cs );
    if (view->entry.next)
    {
        list_remove( &view->entry );
        view->entry.next = view->entry.prev = NULL;
    }
    LeaveCriticalSection( &views_cs );
}

/* Observed on Windows 11: the launch activation is raised on the view thread after Load and before Run,
 * not while the thread processes events. */
void core_view_raise_activated( ICoreApplicationView *iface, IActivatedEventArgs *args )
{
    struct core_view *view = impl_from_ICoreApplicationView( iface );
    IUnknown **handlers;
    unsigned int i, count;

    handlers = handler_list_snapshot( &view->activated_handlers, &view->cs, &count );
    for (i = 0; i < count; i++)
        ITypedEventHandler_CoreApplicationView_IActivatedEventArgs_Invoke(
            (ITypedEventHandler_CoreApplicationView_IActivatedEventArgs *)handlers[i],
            &view->ICoreApplicationView_iface, args );
    handler_list_snapshot_free( handlers, count );
}

/* Run a function on the thread of every view. */
void core_view_for_each( void (*callback)( void *context ), void *context )
{
    struct core_view *view;
    ICoreDispatcher *dispatchers[16];
    unsigned int i, n = 0;

    EnterCriticalSection( &views_cs );
    LIST_FOR_EACH_ENTRY( view, &views, struct core_view, entry )
    {
        if (n == ARRAY_SIZE(dispatchers)) break;
        ICoreDispatcher_AddRef( dispatchers[n++] = view->dispatcher );
    }
    LeaveCriticalSection( &views_cs );
    for (i = 0; i < n; i++)
    {
        dispatch_callback( dispatchers[i], callback, context );
        ICoreDispatcher_Release( dispatchers[i] );
    }
}
