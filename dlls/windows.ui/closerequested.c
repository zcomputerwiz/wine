/*
 * Windows.UI.Core.Preview.SystemNavigationManagerPreview: the application is asked before its window is closed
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/* WM_CLOSE of the view's window raises CloseRequested. The window closes when every handler has returned and every
 * deferral is completed, unless Handled is set by then. A deferral may be completed on any thread, so the window is
 * then closed by a message to it. One manager serves the process (a process has one view). */

static struct list close_handlers = LIST_INIT( close_handlers );
static CRITICAL_SECTION close_cs;
static CRITICAL_SECTION_DEBUG close_cs_debug =
{
    0, 0, &close_cs, { &close_cs_debug.ProcessLocksList, &close_cs_debug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": close_cs") }
};
static CRITICAL_SECTION close_cs = { &close_cs_debug, -1, 0, 0, 0, 0 };

/* ---- the arguments --------------------------------------------------------------------------------- */

struct close_args
{
    ISystemNavigationCloseRequestedPreviewEventArgs ISystemNavigationCloseRequestedPreviewEventArgs_iface;
    LONG ref;
    LONG pending;       /* the handlers' phase, plus each deferral not yet completed; 0: decided */
    LONG handled;
    HWND hwnd;
};

static inline struct close_args *impl_from_args( ISystemNavigationCloseRequestedPreviewEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct close_args, ISystemNavigationCloseRequestedPreviewEventArgs_iface );
}

static ULONG close_args_release( struct close_args *args )
{
    ULONG ref = InterlockedDecrement( &args->ref );
    if (!ref) free( args );
    return ref;
}

struct close_deferral
{
    IDeferral IDeferral_iface;
    IClosable IClosable_iface;
    LONG ref;
    LONG completed;
    struct close_args *args;
};

static inline struct close_deferral *impl_from_IDeferral( IDeferral *iface )
{
    return CONTAINING_RECORD( iface, struct close_deferral, IDeferral_iface );
}

static HRESULT WINAPI deferral_QueryInterface( IDeferral *iface, REFIID iid, void **out )
{
    struct close_deferral *impl = impl_from_IDeferral( iface );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IDeferral ))
        *out = &impl->IDeferral_iface;
    else if (IsEqualGUID( iid, &IID_IClosable ))
        *out = &impl->IClosable_iface;
    if (!*out)
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI deferral_AddRef( IDeferral *iface )
{
    return InterlockedIncrement( &impl_from_IDeferral( iface )->ref );
}

static HRESULT WINAPI deferral_Complete( IDeferral *iface )
{
    struct close_deferral *impl = impl_from_IDeferral( iface );
    struct close_args *args = impl->args;

    TRACE( "iface %p.\n", iface );
    if (InterlockedExchange( &impl->completed, TRUE )) return S_OK;
    if (!InterlockedDecrement( &args->pending ) && !args->handled)
        PostMessageW( args->hwnd, ui_close_message(), 0, 0 );
    return S_OK;
}

static ULONG WINAPI deferral_Release( IDeferral *iface )
{
    struct close_deferral *impl = impl_from_IDeferral( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        /* dropped without Complete: the window must not stay open for ever */
        deferral_Complete( iface );
        close_args_release( impl->args );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI deferral_GetIids( IDeferral *iface, ULONG *count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IDeferral;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI deferral_GetRuntimeClassName( IDeferral *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Foundation.Deferral";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI deferral_GetTrustLevel( IDeferral *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static const struct IDeferralVtbl deferral_vtbl =
{
    deferral_QueryInterface,
    deferral_AddRef,
    deferral_Release,
    /* IInspectable methods */
    deferral_GetIids,
    deferral_GetRuntimeClassName,
    deferral_GetTrustLevel,
    /* IDeferral methods */
    deferral_Complete,
};

DEFINE_IINSPECTABLE( closable, IClosable, struct close_deferral, IDeferral_iface )

static HRESULT WINAPI closable_Close( IClosable *iface )
{
    return deferral_Complete( &impl_from_IClosable( iface )->IDeferral_iface );
}

static const struct IClosableVtbl closable_vtbl =
{
    closable_QueryInterface,
    closable_AddRef,
    closable_Release,
    /* IInspectable methods */
    closable_GetIids,
    closable_GetRuntimeClassName,
    closable_GetTrustLevel,
    /* IClosable methods */
    closable_Close,
};

static HRESULT WINAPI args_QueryInterface( ISystemNavigationCloseRequestedPreviewEventArgs *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ISystemNavigationCloseRequestedPreviewEventArgs ))
        *out = iface;
    if (!*out)
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI args_AddRef( ISystemNavigationCloseRequestedPreviewEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_args( iface )->ref );
}

static ULONG WINAPI args_Release( ISystemNavigationCloseRequestedPreviewEventArgs *iface )
{
    return close_args_release( impl_from_args( iface ) );
}

static HRESULT WINAPI args_GetIids( ISystemNavigationCloseRequestedPreviewEventArgs *iface, ULONG *count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_ISystemNavigationCloseRequestedPreviewEventArgs;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI args_GetRuntimeClassName( ISystemNavigationCloseRequestedPreviewEventArgs *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.UI.Core.Preview.SystemNavigationCloseRequestedPreviewEventArgs";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI args_GetTrustLevel( ISystemNavigationCloseRequestedPreviewEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI args_get_Handled( ISystemNavigationCloseRequestedPreviewEventArgs *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = !!impl_from_args( iface )->handled;
    return S_OK;
}

static HRESULT WINAPI args_put_Handled( ISystemNavigationCloseRequestedPreviewEventArgs *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    InterlockedExchange( &impl_from_args( iface )->handled, !!value );
    return S_OK;
}

static HRESULT WINAPI args_GetDeferral( ISystemNavigationCloseRequestedPreviewEventArgs *iface, IDeferral **result )
{
    struct close_args *impl = impl_from_args( iface );
    struct close_deferral *deferral;
    LONG pending;

    TRACE( "iface %p, result %p.\n", iface, result );

    *result = NULL;
    if (!(deferral = calloc( 1, sizeof(*deferral) ))) return E_OUTOFMEMORY;
    do
    {
        if (!(pending = ReadNoFence( &impl->pending )))   /* decided already */
        {
            free( deferral );
            return E_ILLEGAL_METHOD_CALL;
        }
    } while (InterlockedCompareExchange( &impl->pending, pending + 1, pending ) != pending);

    deferral->IDeferral_iface.lpVtbl = &deferral_vtbl;
    deferral->IClosable_iface.lpVtbl = &closable_vtbl;
    deferral->ref = 1;
    deferral->args = impl;
    args_AddRef( iface );
    *result = &deferral->IDeferral_iface;
    return S_OK;
}

static const struct ISystemNavigationCloseRequestedPreviewEventArgsVtbl args_vtbl =
{
    args_QueryInterface,
    args_AddRef,
    args_Release,
    /* IInspectable methods */
    args_GetIids,
    args_GetRuntimeClassName,
    args_GetTrustLevel,
    /* ISystemNavigationCloseRequestedPreviewEventArgs methods */
    args_get_Handled,
    args_put_Handled,
    args_GetDeferral,
};

/* ---- the manager ----------------------------------------------------------------------------------- */

static HRESULT WINAPI manager_QueryInterface( ISystemNavigationManagerPreview *iface, REFIID iid, void **out )
{
    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ISystemNavigationManagerPreview ))
        *out = iface;
    if (!*out)
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    return S_OK;
}

/* the manager of the process stays */
static ULONG WINAPI manager_AddRef( ISystemNavigationManagerPreview *iface )
{
    return 2;
}

static ULONG WINAPI manager_Release( ISystemNavigationManagerPreview *iface )
{
    return 1;
}

static HRESULT WINAPI manager_GetIids( ISystemNavigationManagerPreview *iface, ULONG *count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_ISystemNavigationManagerPreview;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI manager_GetRuntimeClassName( ISystemNavigationManagerPreview *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.UI.Core.Preview.SystemNavigationManagerPreview";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI manager_GetTrustLevel( ISystemNavigationManagerPreview *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI manager_add_CloseRequested( ISystemNavigationManagerPreview *iface,
                                                  IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs *handler,
                                                  EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return ui_handler_add( &close_handlers, &close_cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI manager_remove_CloseRequested( ISystemNavigationManagerPreview *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return ui_handler_remove( &close_handlers, &close_cs, token );
}

static const struct ISystemNavigationManagerPreviewVtbl manager_vtbl =
{
    manager_QueryInterface,
    manager_AddRef,
    manager_Release,
    /* IInspectable methods */
    manager_GetIids,
    manager_GetRuntimeClassName,
    manager_GetTrustLevel,
    /* ISystemNavigationManagerPreview methods */
    manager_add_CloseRequested,
    manager_remove_CloseRequested,
};

static ISystemNavigationManagerPreview close_manager = { &manager_vtbl };

UINT ui_close_message(void)
{
    static UINT message;
    if (!message) message = RegisterWindowMessageW( L"WineCoreWindowCloseDecided" );
    return message;
}

/* asks the application; TRUE: the window closes now. FALSE: it stays, or a deferral posts ui_close_message() later */
BOOL ui_close_requested( HWND hwnd )
{
    struct close_args *args;
    IUnknown **handlers;
    unsigned int i, count;
    BOOL close;

    handlers = ui_handler_snapshot( &close_handlers, &close_cs, &count );
    if (!count || !(args = calloc( 1, sizeof(*args) )))
    {
        ui_handler_snapshot_free( handlers, count );
        return TRUE;
    }
    args->ISystemNavigationCloseRequestedPreviewEventArgs_iface.lpVtbl = &args_vtbl;
    args->ref = 1;
    args->pending = 1;
    args->hwnd = hwnd;

    for (i = 0; i < count; i++)
        IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs_Invoke(
            (IEventHandler_SystemNavigationCloseRequestedPreviewEventArgs *)handlers[i], (IInspectable *)&close_manager,
            &args->ISystemNavigationCloseRequestedPreviewEventArgs_iface );
    ui_handler_snapshot_free( handlers, count );

    close = !InterlockedDecrement( &args->pending ) && !args->handled;
    TRACE( "hwnd %p, handled %ld, pending %ld, close %d.\n", hwnd, args->handled, args->pending, close );
    close_args_release( args );
    return close;
}

/* ---- the factory ----------------------------------------------------------------------------------- */

struct statics
{
    IActivationFactory IActivationFactory_iface;
    ISystemNavigationManagerPreviewStatics ISystemNavigationManagerPreviewStatics_iface;
    LONG ref;
};

static inline struct statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_ISystemNavigationManagerPreviewStatics ))
        *out = &impl->ISystemNavigationManagerPreviewStatics_iface;
    if (!*out)
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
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

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_ISystemNavigationManagerPreviewStatics;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return manager_GetRuntimeClassName( &close_manager, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p: not activatable.\n", iface, instance );
    *instance = NULL;
    return E_NOTIMPL;
}

static const struct IActivationFactoryVtbl factory_vtbl =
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

DEFINE_IINSPECTABLE( statics, ISystemNavigationManagerPreviewStatics, struct statics, IActivationFactory_iface )

static HRESULT WINAPI statics_GetForCurrentView( ISystemNavigationManagerPreviewStatics *iface,
                                                 ISystemNavigationManagerPreview **result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    *result = &close_manager;
    return S_OK;
}

static const struct ISystemNavigationManagerPreviewStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* ISystemNavigationManagerPreviewStatics methods */
    statics_GetForCurrentView,
};

static struct statics statics_impl =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *closerequested_factory = &statics_impl.IActivationFactory_iface;
