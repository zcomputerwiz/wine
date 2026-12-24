/*
 * Copyright 2026 Alistair Leslie-Hughes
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

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

/* the DataTransferManager of a view: it keeps the handlers. There is no share UI here, so nothing raises the events;
 * IsSupported says so. */
struct data_transfer_manager
{
    IDataTransferManager IDataTransferManager_iface;
    struct weak_reference_source weak_source;
    struct list entry;
    DWORD thread_id;
    struct list data_requested;
    struct list target_chosen;
};

static struct list managers = LIST_INIT( managers );
static CRITICAL_SECTION managers_cs;
static CRITICAL_SECTION_DEBUG managers_cs_debug =
{
    0, 0, &managers_cs,
    { &managers_cs_debug.ProcessLocksList, &managers_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": managers_cs") }
};
static CRITICAL_SECTION managers_cs = { &managers_cs_debug, -1, 0, 0, 0, 0 };

static inline struct data_transfer_manager *impl_from_IDataTransferManager( IDataTransferManager *iface )
{
    return CONTAINING_RECORD( iface, struct data_transfer_manager, IDataTransferManager_iface );
}

static HRESULT WINAPI manager_QueryInterface( IDataTransferManager *iface, REFIID iid, void **out )
{
    struct data_transfer_manager *impl = impl_from_IDataTransferManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IDataTransferManager ))
    {
        IDataTransferManager_AddRef( (*out = iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_source.IWeakReferenceSource_iface;
        IDataTransferManager_AddRef( iface );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI manager_AddRef( IDataTransferManager *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IDataTransferManager( iface )->weak_source );
}

/* the list holds a reference for the life of the process, as for the ApplicationView */
static ULONG WINAPI manager_Release( IDataTransferManager *iface )
{
    return weak_reference_strong_release( &impl_from_IDataTransferManager( iface )->weak_source );
}

static HRESULT WINAPI manager_GetIids( IDataTransferManager *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI manager_GetRuntimeClassName( IDataTransferManager *iface, HSTRING *class_name )
{
    static const WCHAR *name = RuntimeClass_Windows_ApplicationModel_DataTransfer_DataTransferManager;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI manager_GetTrustLevel( IDataTransferManager *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI manager_add_DataRequested( IDataTransferManager *iface,
        ITypedEventHandler_DataTransferManager_DataRequestedEventArgs *handler, EventRegistrationToken *token )
{
    struct data_transfer_manager *impl = impl_from_IDataTransferManager( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl->data_requested, &managers_cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI manager_remove_DataRequested( IDataTransferManager *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IDataTransferManager( iface )->data_requested, &managers_cs, token );
}

static HRESULT WINAPI manager_add_TargetApplicationChosen( IDataTransferManager *iface,
        ITypedEventHandler_DataTransferManager_TargetApplicationChosenEventArgs *handler, EventRegistrationToken *token )
{
    struct data_transfer_manager *impl = impl_from_IDataTransferManager( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl->target_chosen, &managers_cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI manager_remove_TargetApplicationChosen( IDataTransferManager *iface, EventRegistrationToken token )
{
    return handler_list_remove( &impl_from_IDataTransferManager( iface )->target_chosen, &managers_cs, token );
}

static const struct IDataTransferManagerVtbl manager_vtbl =
{
    manager_QueryInterface,
    manager_AddRef,
    manager_Release,
    /* IInspectable methods */
    manager_GetIids,
    manager_GetRuntimeClassName,
    manager_GetTrustLevel,
    /* IDataTransferManager methods */
    manager_add_DataRequested,
    manager_remove_DataRequested,
    manager_add_TargetApplicationChosen,
    manager_remove_TargetApplicationChosen,
};

static HRESULT manager_for_current_thread( IDataTransferManager **out )
{
    ICoreApplicationView *view = core_view_for_current_thread();
    struct data_transfer_manager *manager, *found = NULL;
    HRESULT hr;

    *out = NULL;
    if (!view) return HRESULT_FROM_WIN32( ERROR_NOT_FOUND );   /* as on Windows */
    ICoreApplicationView_Release( view );

    EnterCriticalSection( &managers_cs );
    LIST_FOR_EACH_ENTRY( manager, &managers, struct data_transfer_manager, entry )
        if (manager->thread_id == GetCurrentThreadId()) { found = manager; break; }
    if (!found && (found = calloc( 1, sizeof(*found) )))
    {
        found->IDataTransferManager_iface.lpVtbl = &manager_vtbl;
        if (FAILED(hr = weak_reference_source_init( &found->weak_source, (IUnknown *)&found->IDataTransferManager_iface )))
        {
            free( found );
            LeaveCriticalSection( &managers_cs );
            return hr;
        }
        found->thread_id = GetCurrentThreadId();
        list_init( &found->data_requested );
        list_init( &found->target_chosen );
        list_add_tail( &managers, &found->entry );
    }
    if (found) IDataTransferManager_AddRef( (*out = &found->IDataTransferManager_iface) );
    LeaveCriticalSection( &managers_cs );
    return found ? S_OK : E_OUTOFMEMORY;
}

struct data_transfer_manager_statics
{
    IActivationFactory IActivationFactory_iface;
    IDataTransferManagerStatics IDataTransferManagerStatics_iface;
    IDataTransferManagerStatics2 IDataTransferManagerStatics2_iface;
    IDataTransferManagerInterop IDataTransferManagerInterop_iface;
    LONG ref;
};

static inline struct data_transfer_manager_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct data_transfer_manager_statics, IActivationFactory_iface );
}

static inline struct data_transfer_manager_statics *impl_from_IDataTransferManagerStatics( IDataTransferManagerStatics *iface )
{
    return CONTAINING_RECORD( iface, struct data_transfer_manager_statics, IDataTransferManagerStatics_iface );
}

static inline struct data_transfer_manager_statics *impl_from_IDataTransferManagerInterop( IDataTransferManagerInterop *iface )
{
    return CONTAINING_RECORD( iface, struct data_transfer_manager_statics, IDataTransferManagerInterop_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct data_transfer_manager_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IDataTransferManagerStatics ))
    {
        IInspectable_AddRef( (*out = &impl->IDataTransferManagerStatics_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IDataTransferManagerStatics2 ))
    {
        IInspectable_AddRef( (*out = &impl->IDataTransferManagerStatics2_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IDataTransferManagerInterop ))
    {
        IInspectable_AddRef( (*out = &impl->IDataTransferManagerInterop_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct data_transfer_manager_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct data_transfer_manager_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    FIXME( "iface %p, instance %p\n", iface, instance );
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

static HRESULT WINAPI data_transfer_manager_statics_QueryInterface( IDataTransferManagerStatics *iface,
                                                                REFIID iid, void **out )
{
    struct data_transfer_manager_statics *impl = impl_from_IDataTransferManagerStatics( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IDataTransferManagerStatics ))
    {
        IDataTransferManagerStatics_AddRef( (*out = &impl->IDataTransferManagerStatics_iface) );
        return S_OK;
    }

    return IActivationFactory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI data_transfer_manager_statics_AddRef( IDataTransferManagerStatics *iface )
{
    struct data_transfer_manager_statics *impl = impl_from_IDataTransferManagerStatics( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI data_transfer_manager_statics_Release( IDataTransferManagerStatics *iface )
{
    struct data_transfer_manager_statics *impl = impl_from_IDataTransferManagerStatics( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI data_transfer_manager_statics_GetIids( IDataTransferManagerStatics *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI data_transfer_manager_statics_GetRuntimeClassName( IDataTransferManagerStatics *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI data_transfer_manager_statics_GetTrustLevel( IDataTransferManagerStatics *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI data_transfer_manager_statics_ShowShareUI( IDataTransferManagerStatics *iface )
{
    /* there is no share UI: the error applications expect while it cannot be shown (a .NET one does not catch E_NOTIMPL) */
    FIXME( "iface %p: no share UI.\n", iface );
    return RPC_E_SERVERCALL_RETRYLATER;
}

static HRESULT WINAPI data_transfer_manager_statics_GetForCurrentView( IDataTransferManagerStatics *iface, IDataTransferManager **result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    return manager_for_current_thread( result );
}

static IDataTransferManagerStaticsVtbl data_transfer_manager_statics_vtbl =
{
    data_transfer_manager_statics_QueryInterface,
    data_transfer_manager_statics_AddRef,
    data_transfer_manager_statics_Release,
    /* IInspectable methods */
    data_transfer_manager_statics_GetIids,
    data_transfer_manager_statics_GetRuntimeClassName,
    data_transfer_manager_statics_GetTrustLevel,
    /* IDataTransferManagerStatics methods */
    data_transfer_manager_statics_ShowShareUI,
    data_transfer_manager_statics_GetForCurrentView
};

DEFINE_IINSPECTABLE( statics2, IDataTransferManagerStatics2, struct data_transfer_manager_statics, IActivationFactory_iface )

static HRESULT WINAPI statics2_IsSupported( IDataTransferManagerStatics2 *iface, boolean *result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    *result = FALSE;   /* no share UI */
    return S_OK;
}

static const struct IDataTransferManagerStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    /* IInspectable methods */
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    /* IDataTransferManagerStatics2 methods */
    statics2_IsSupported,
};

static HRESULT WINAPI data_transfer_manager_interop_QueryInterface( IDataTransferManagerInterop *iface,
                                                                REFIID iid, void **out )
{
    struct data_transfer_manager_statics *impl = impl_from_IDataTransferManagerInterop( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IDataTransferManagerInterop ))
    {
        IDataTransferManagerInterop_AddRef( (*out = &impl->IDataTransferManagerInterop_iface) );
        return S_OK;
    }

    /* IDataTransferManagerInterop is IUnknown-based: its vtable is no IInspectable, so the object answers the
     * other interfaces (IInspectable among them) */
    return IActivationFactory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI data_transfer_manager_interop_AddRef( IDataTransferManagerInterop *iface )
{
    struct data_transfer_manager_statics *impl = impl_from_IDataTransferManagerInterop( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI data_transfer_manager_interop_Release( IDataTransferManagerInterop *iface )
{
    struct data_transfer_manager_statics *impl = impl_from_IDataTransferManagerInterop( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
}

static HRESULT WINAPI data_transfer_manager_interop_GetForWindow( IDataTransferManagerInterop *iface, HWND appWindow, REFIID iid, void **result )
{
    FIXME( "iface %p, appWindow %p, iid %s, result %p\n", iface, appWindow, debugstr_guid( iid ), result );
    return E_NOTIMPL;
}

static HRESULT WINAPI data_transfer_manager_interop_ShowShareUIForWindow( IDataTransferManagerInterop *iface, HWND appWindow )
{
    FIXME( "iface %p, appWindow %p\n", iface, appWindow );
    return E_NOTIMPL;
}

static IDataTransferManagerInteropVtbl data_transfer_manager_interop_vtbl =
{
    data_transfer_manager_interop_QueryInterface,
    data_transfer_manager_interop_AddRef,
    data_transfer_manager_interop_Release,
    /* IDataTransferManagerInterop methods */
    data_transfer_manager_interop_GetForWindow,
    data_transfer_manager_interop_ShowShareUIForWindow
};

static struct data_transfer_manager_statics data_transfer_manager_statics =
{
    {&factory_vtbl},
    {&data_transfer_manager_statics_vtbl},
    {&statics2_vtbl},
    {&data_transfer_manager_interop_vtbl},
    0,
};

IActivationFactory *data_transfer_manager_statics_factory = &data_transfer_manager_statics.IActivationFactory_iface;
