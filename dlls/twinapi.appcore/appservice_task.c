/*
 * BackgroundActivated for in-process app services (WineExplorer docs/uwp/APP_SERVICES.md §4)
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 * Measured on Windows 11 build 26300 with WineExplorer's probe (tests/uwp/appservice, package.ps1 -NoClientService):
 *  - a provider started for an open runs with "-ServerName:<AppId>.AppX<id>.mca"; CreateView and Initialize run,
 *    then Suspending and Resuming on the view's thread, then BackgroundActivated on another thread. SetWindow, Load,
 *    Run and the view's Activated never come;
 *  - when the caller closes the connection, the task is canceled (Canceled, reason SystemPolicy) and the provider's
 *    ServiceClosed is not raised; when the last task has ended, Suspending follows at once; the next open raises
 *    Resuming, then BackgroundActivated;
 *  - while the hosting application runs (launched by the user), its process gets the connection.
 * Documented, not measured: the task ends when the BackgroundActivated handlers have returned without taking a
 * deferral, or when its deferrals are complete; its connection is closed then.
 *
 * The process learns that it was started for an open only from the broker (HOSTED, APPSERVICE_HOSTED_BACKGROUND):
 * the environment marker of the start only makes it ask, and is removed when this module is loaded. A process that
 * the user launched hosts in the background as soon as it adds a BackgroundActivated handler, if its catalog record
 * makes it the host (WEX_APPSERVICE_HOST_IF_DECLARED): nothing is started for an application that hosts nothing.
 */

#include "private.h"

#include "wine/appservice_broker.h"
#include "wine/appservice_host.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

static CRITICAL_SECTION tasks_cs;
static CRITICAL_SECTION_DEBUG tasks_cs_debug =
{
    0, 0, &tasks_cs,
    { &tasks_cs_debug.ProcessLocksList, &tasks_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": tasks_cs") }
};
static CRITICAL_SECTION tasks_cs = { &tasks_cs_debug, -1, 0, 0, 0, 0 };

static struct list tasks = LIST_INIT( tasks );  /* struct task, running (tasks_cs) */
static unsigned int task_count;
static BOOL marker;             /* the start carried APPSERVICE_BACKGROUND_VARIABLE */
static HANDLE startup_done;     /* with the marker: set once the view's thread knows what the start was */
static BOOL background;         /* the broker started this process for an open */
static BOOL defer_accept;       /* the XAML component accepts activations itself (WexBackgroundActivationDeferAccept) */
static LONG host_asked;

/* ---- AppServiceTriggerDetails ---- */

struct trigger_details
{
    IAppServiceTriggerDetails IAppServiceTriggerDetails_iface;
    IAppServiceTriggerDetails2 IAppServiceTriggerDetails2_iface;
    LONG ref;
    HSTRING name;
    HSTRING caller_family;
    IAppServiceConnection *connection;
};

static inline struct trigger_details *impl_from_IAppServiceTriggerDetails( IAppServiceTriggerDetails *iface )
{
    return CONTAINING_RECORD( iface, struct trigger_details, IAppServiceTriggerDetails_iface );
}

static HRESULT WINAPI details_QueryInterface( IAppServiceTriggerDetails *iface, REFIID iid, void **out )
{
    struct trigger_details *impl = impl_from_IAppServiceTriggerDetails( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IAppServiceTriggerDetails ))
        *out = &impl->IAppServiceTriggerDetails_iface;
    else if (IsEqualGUID( iid, &IID_IAppServiceTriggerDetails2 ))
        *out = &impl->IAppServiceTriggerDetails2_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI details_AddRef( IAppServiceTriggerDetails *iface )
{
    return InterlockedIncrement( &impl_from_IAppServiceTriggerDetails( iface )->ref );
}

static ULONG WINAPI details_Release( IAppServiceTriggerDetails *iface )
{
    struct trigger_details *impl = impl_from_IAppServiceTriggerDetails( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->name );
        WindowsDeleteString( impl->caller_family );
        IAppServiceConnection_Release( impl->connection );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI details_GetIids( IAppServiceTriggerDetails *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI details_GetRuntimeClassName( IAppServiceTriggerDetails *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.ApplicationModel.AppService.AppServiceTriggerDetails";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI details_GetTrustLevel( IAppServiceTriggerDetails *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI details_get_Name( IAppServiceTriggerDetails *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IAppServiceTriggerDetails( iface )->name, value );
}

static HRESULT WINAPI details_get_CallerPackageFamilyName( IAppServiceTriggerDetails *iface, HSTRING *value )
{
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IAppServiceTriggerDetails( iface )->caller_family, value );
}

static HRESULT WINAPI details_get_AppServiceConnection( IAppServiceTriggerDetails *iface, IAppServiceConnection **value )
{
    if (!value) return E_POINTER;
    IAppServiceConnection_AddRef( (*value = impl_from_IAppServiceTriggerDetails( iface )->connection) );
    return S_OK;
}

static const struct IAppServiceTriggerDetailsVtbl details_vtbl =
{
    details_QueryInterface,
    details_AddRef,
    details_Release,
    /* IInspectable methods */
    details_GetIids,
    details_GetRuntimeClassName,
    details_GetTrustLevel,
    /* IAppServiceTriggerDetails methods */
    details_get_Name,
    details_get_CallerPackageFamilyName,
    details_get_AppServiceConnection,
};

DEFINE_IINSPECTABLE( details2, IAppServiceTriggerDetails2, struct trigger_details, IAppServiceTriggerDetails_iface )

static HRESULT WINAPI details2_get_IsRemoteSystemConnection( IAppServiceTriggerDetails2 *iface, boolean *value )
{
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static const struct IAppServiceTriggerDetails2Vtbl details2_vtbl =
{
    details2_QueryInterface,
    details2_AddRef,
    details2_Release,
    /* IInspectable methods */
    details2_GetIids,
    details2_GetRuntimeClassName,
    details2_GetTrustLevel,
    /* IAppServiceTriggerDetails2 methods */
    details2_get_IsRemoteSystemConnection,
};

static HRESULT details_create( IAppServiceConnection *connection, HSTRING caller_family, struct trigger_details **out )
{
    struct trigger_details *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppServiceTriggerDetails_iface.lpVtbl = &details_vtbl;
    impl->IAppServiceTriggerDetails2_iface.lpVtbl = &details2_vtbl;
    impl->ref = 1;
    /* the service's name as the caller wrote it (the provider's connection has it) */
    if (FAILED(hr = IAppServiceConnection_get_AppServiceName( connection, &impl->name )) ||
        FAILED(hr = WindowsDuplicateString( caller_family, &impl->caller_family )))
    {
        WindowsDeleteString( impl->name );
        free( impl );
        return hr;
    }
    IAppServiceConnection_AddRef( (impl->connection = connection) );
    *out = impl;
    return S_OK;
}

/* ---- the background task (IBackgroundTaskInstance) ---- */

struct task
{
    IBackgroundTaskInstance IBackgroundTaskInstance_iface;
    struct weak_reference_source weak_source;
    struct list entry;              /* in tasks while running (tasks_cs) */
    BOOL running;
    GUID id;
    LONG progress;
    IAppServiceConnection *connection;
    struct trigger_details *details;
    CRITICAL_SECTION cs;
    struct list canceled_handlers;
    LONG outstanding;               /* the BackgroundActivated handlers' phase, plus each deferral not yet complete */
};

static inline struct task *impl_from_IBackgroundTaskInstance( IBackgroundTaskInstance *iface )
{
    return CONTAINING_RECORD( iface, struct task, IBackgroundTaskInstance_iface );
}

static HRESULT WINAPI task_QueryInterface( IBackgroundTaskInstance *iface, REFIID iid, void **out )
{
    struct task *impl = impl_from_IBackgroundTaskInstance( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBackgroundTaskInstance ))
    {
        IBackgroundTaskInstance_AddRef( (*out = &impl->IBackgroundTaskInstance_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_source.IWeakReferenceSource_iface;
        IBackgroundTaskInstance_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI task_AddRef( IBackgroundTaskInstance *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IBackgroundTaskInstance( iface )->weak_source );
}

static ULONG WINAPI task_Release( IBackgroundTaskInstance *iface )
{
    struct task *impl = impl_from_IBackgroundTaskInstance( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    if (!ref)
    {
        handler_list_clear( &impl->canceled_handlers );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        IAppServiceTriggerDetails_Release( &impl->details->IAppServiceTriggerDetails_iface );
        IAppServiceConnection_Release( impl->connection );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI task_GetIids( IBackgroundTaskInstance *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI task_GetRuntimeClassName( IBackgroundTaskInstance *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.ApplicationModel.Background.IBackgroundTaskInstance";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI task_GetTrustLevel( IBackgroundTaskInstance *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI task_get_InstanceId( IBackgroundTaskInstance *iface, GUID *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IBackgroundTaskInstance( iface )->id;
    return S_OK;
}

static HRESULT WINAPI task_get_Task( IBackgroundTaskInstance *iface, IBackgroundTaskRegistration **value )
{
    FIXME( "iface %p, value %p: no registration for an app service's task.\n", iface, value );
    if (!value) return E_POINTER;
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI task_get_Progress( IBackgroundTaskInstance *iface, UINT32 *value )
{
    if (!value) return E_POINTER;
    *value = InterlockedCompareExchange( &impl_from_IBackgroundTaskInstance( iface )->progress, 0, 0 );
    return S_OK;
}

static HRESULT WINAPI task_put_Progress( IBackgroundTaskInstance *iface, UINT32 value )
{
    InterlockedExchange( &impl_from_IBackgroundTaskInstance( iface )->progress, value );
    return S_OK;
}

static HRESULT WINAPI task_get_TriggerDetails( IBackgroundTaskInstance *iface, IInspectable **value )
{
    struct task *impl = impl_from_IBackgroundTaskInstance( iface );

    if (!value) return E_POINTER;
    IInspectable_AddRef( (*value = (IInspectable *)&impl->details->IAppServiceTriggerDetails_iface) );
    return S_OK;
}

static HRESULT WINAPI task_add_Canceled( IBackgroundTaskInstance *iface, IBackgroundTaskCanceledEventHandler *handler,
                                         EventRegistrationToken *token )
{
    struct task *impl = impl_from_IBackgroundTaskInstance( iface );

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    if (!handler || !token) return E_INVALIDARG;
    return handler_list_add( &impl->canceled_handlers, &impl->cs, (IUnknown *)handler, token );
}

static HRESULT WINAPI task_remove_Canceled( IBackgroundTaskInstance *iface, EventRegistrationToken token )
{
    struct task *impl = impl_from_IBackgroundTaskInstance( iface );
    return handler_list_remove( &impl->canceled_handlers, &impl->cs, token );
}

static HRESULT WINAPI task_get_SuspendedCount( IBackgroundTaskInstance *iface, UINT32 *value )
{
    if (!value) return E_POINTER;
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI task_GetDeferral( IBackgroundTaskInstance *iface, IBackgroundTaskDeferral **deferral );

static const struct IBackgroundTaskInstanceVtbl task_vtbl =
{
    task_QueryInterface,
    task_AddRef,
    task_Release,
    /* IInspectable methods */
    task_GetIids,
    task_GetRuntimeClassName,
    task_GetTrustLevel,
    /* IBackgroundTaskInstance methods */
    task_get_InstanceId,
    task_get_Task,
    task_get_Progress,
    task_put_Progress,
    task_get_TriggerDetails,
    task_add_Canceled,
    task_remove_Canceled,
    task_get_SuspendedCount,
    task_GetDeferral,
};

/* The task ends once: canceled (the broker closed its connection: Canceled is raised) or completed (its handlers and
 * deferrals are done: its connection is closed). After the last task a process started for the background suspends. */
static void close_connection( IAppServiceConnection *connection )
{
    IClosable *closable;

    if (FAILED(IAppServiceConnection_QueryInterface( connection, &IID_IClosable, (void **)&closable ))) return;
    IClosable_Close( closable );
    IClosable_Release( closable );
}

static void task_end( struct task *task, BOOL canceled )
{
    IUnknown **handlers;
    unsigned int i, count;
    BOOL last;

    EnterCriticalSection( &tasks_cs );
    if (!task->running)
    {
        LeaveCriticalSection( &tasks_cs );
        return;
    }
    task->running = FALSE;
    list_remove( &task->entry );
    last = !--task_count;
    LeaveCriticalSection( &tasks_cs );

    TRACE( "task %s %s\n", debugstr_guid( &task->id ), canceled ? "canceled" : "completed" );
    if (canceled)
    {
        handlers = handler_list_snapshot( &task->canceled_handlers, &task->cs, &count );
        for (i = 0; i < count; i++)
            IBackgroundTaskCanceledEventHandler_Invoke( (IBackgroundTaskCanceledEventHandler *)handlers[i],
                    &task->IBackgroundTaskInstance_iface, BackgroundTaskCancellationReason_SystemPolicy );
        handler_list_snapshot_free( handlers, count );
    }
    else close_connection( task->connection );
    if (last && background) lifecycle_background_suspend();
    IBackgroundTaskInstance_Release( &task->IBackgroundTaskInstance_iface );     /* the list's reference */
}

static void task_release_outstanding( struct task *task )
{
    if (!InterlockedDecrement( &task->outstanding )) task_end( task, FALSE );
}

struct task_deferral
{
    IBackgroundTaskDeferral IBackgroundTaskDeferral_iface;
    LONG ref;
    LONG completed;
    struct task *task;
};

static inline struct task_deferral *impl_from_IBackgroundTaskDeferral( IBackgroundTaskDeferral *iface )
{
    return CONTAINING_RECORD( iface, struct task_deferral, IBackgroundTaskDeferral_iface );
}

static HRESULT WINAPI task_deferral_QueryInterface( IBackgroundTaskDeferral *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBackgroundTaskDeferral ))
    {
        IBackgroundTaskDeferral_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI task_deferral_AddRef( IBackgroundTaskDeferral *iface )
{
    return InterlockedIncrement( &impl_from_IBackgroundTaskDeferral( iface )->ref );
}

static ULONG WINAPI task_deferral_Release( IBackgroundTaskDeferral *iface )
{
    struct task_deferral *impl = impl_from_IBackgroundTaskDeferral( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IBackgroundTaskInstance_Release( &impl->task->IBackgroundTaskInstance_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI task_deferral_GetIids( IBackgroundTaskDeferral *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI task_deferral_GetRuntimeClassName( IBackgroundTaskDeferral *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.ApplicationModel.Background.BackgroundTaskDeferral";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI task_deferral_GetTrustLevel( IBackgroundTaskDeferral *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI task_deferral_Complete( IBackgroundTaskDeferral *iface )
{
    struct task_deferral *impl = impl_from_IBackgroundTaskDeferral( iface );

    TRACE( "iface %p.\n", iface );
    if (!InterlockedExchange( &impl->completed, TRUE )) task_release_outstanding( impl->task );
    return S_OK;
}

static const struct IBackgroundTaskDeferralVtbl task_deferral_vtbl =
{
    task_deferral_QueryInterface,
    task_deferral_AddRef,
    task_deferral_Release,
    /* IInspectable methods */
    task_deferral_GetIids,
    task_deferral_GetRuntimeClassName,
    task_deferral_GetTrustLevel,
    /* IBackgroundTaskDeferral methods */
    task_deferral_Complete,
};

static HRESULT WINAPI task_GetDeferral( IBackgroundTaskInstance *iface, IBackgroundTaskDeferral **deferral )
{
    struct task *task = impl_from_IBackgroundTaskInstance( iface );
    struct task_deferral *impl;

    TRACE( "iface %p, deferral %p.\n", iface, deferral );

    if (!deferral) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IBackgroundTaskDeferral_iface.lpVtbl = &task_deferral_vtbl;
    impl->ref = 1;
    IBackgroundTaskInstance_AddRef( &task->IBackgroundTaskInstance_iface );
    impl->task = task;
    /* a deferral taken after the task ended holds nothing */
    EnterCriticalSection( &tasks_cs );
    if (task->running) InterlockedIncrement( &task->outstanding );
    else impl->completed = TRUE;
    LeaveCriticalSection( &tasks_cs );
    *deferral = &impl->IBackgroundTaskDeferral_iface;
    return S_OK;
}

static HRESULT task_create( IAppServiceConnection *connection, HSTRING caller_family, struct task **out )
{
    struct task *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = details_create( connection, caller_family, &impl->details )))
    {
        free( impl );
        return hr;
    }
    impl->IBackgroundTaskInstance_iface.lpVtbl = &task_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)&impl->IBackgroundTaskInstance_iface )))
    {
        IAppServiceTriggerDetails_Release( &impl->details->IAppServiceTriggerDetails_iface );
        free( impl );
        return hr;
    }
    impl->outstanding = 1;      /* the handlers' phase */
    CoCreateGuid( &impl->id );
    IAppServiceConnection_AddRef( (impl->connection = connection) );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": task.cs");
    list_init( &impl->canceled_handlers );
    *out = impl;
    return S_OK;
}

/* ---- BackgroundActivatedEventArgs ---- */

struct activated_args
{
    IBackgroundActivatedEventArgs IBackgroundActivatedEventArgs_iface;
    LONG ref;
    struct task *task;
};

static inline struct activated_args *impl_from_IBackgroundActivatedEventArgs( IBackgroundActivatedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct activated_args, IBackgroundActivatedEventArgs_iface );
}

static HRESULT WINAPI activated_args_QueryInterface( IBackgroundActivatedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IBackgroundActivatedEventArgs ))
    {
        IBackgroundActivatedEventArgs_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI activated_args_AddRef( IBackgroundActivatedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IBackgroundActivatedEventArgs( iface )->ref );
}

static ULONG WINAPI activated_args_Release( IBackgroundActivatedEventArgs *iface )
{
    struct activated_args *impl = impl_from_IBackgroundActivatedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IBackgroundTaskInstance_Release( &impl->task->IBackgroundTaskInstance_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI activated_args_GetIids( IBackgroundActivatedEventArgs *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI activated_args_GetRuntimeClassName( IBackgroundActivatedEventArgs *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.ApplicationModel.Activation.BackgroundActivatedEventArgs";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI activated_args_GetTrustLevel( IBackgroundActivatedEventArgs *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI activated_args_get_TaskInstance( IBackgroundActivatedEventArgs *iface,
                                                       IBackgroundTaskInstance **value )
{
    struct activated_args *impl = impl_from_IBackgroundActivatedEventArgs( iface );

    if (!value) return E_POINTER;
    IBackgroundTaskInstance_AddRef( (*value = &impl->task->IBackgroundTaskInstance_iface) );
    return S_OK;
}

static const struct IBackgroundActivatedEventArgsVtbl activated_args_vtbl =
{
    activated_args_QueryInterface,
    activated_args_AddRef,
    activated_args_Release,
    /* IInspectable methods */
    activated_args_GetIids,
    activated_args_GetRuntimeClassName,
    activated_args_GetTrustLevel,
    /* IBackgroundActivatedEventArgs methods */
    activated_args_get_TaskInstance,
};

/* ---- the host's callbacks (windows.applicationmodel, threadpool threads) ---- */

static void task_accept( struct task *task );

/* a connection to a service of the package: a task, raised as BackgroundActivated on this thread (measured) */
static void CALLBACK task_incoming( void *context, IInspectable *connection, HSTRING caller_family )
{
    IAppServiceConnection *conn;
    struct activated_args *args;
    struct task *task;

    /* a process started for the background has raised its first Suspending before a task comes */
    if (startup_done && WaitForSingleObject( startup_done, 30000 )) WARN( "the view's thread did not start\n" );
    if (FAILED(IInspectable_QueryInterface( connection, &IID_IAppServiceConnection, (void **)&conn ))) return;
    if (FAILED(task_create( conn, caller_family, &task )))
    {
        close_connection( conn );
        IAppServiceConnection_Release( conn );
        return;
    }
    IAppServiceConnection_Release( conn );

    EnterCriticalSection( &tasks_cs );
    task->running = TRUE;
    list_add_tail( &tasks, &task->entry );
    IBackgroundTaskInstance_AddRef( &task->IBackgroundTaskInstance_iface );   /* the list's */
    task_count++;
    LeaveCriticalSection( &tasks_cs );
    TRACE( "task %s for %s\n", debugstr_guid( &task->id ), debugstr_hstring( task->details->name ) );

    if (background) lifecycle_background_resume();
    if (!lifecycle_has_background_handlers()) WARN( "no BackgroundActivated handler: the task ends at once\n" );
    if ((args = calloc( 1, sizeof(*args) )))
    {
        args->IBackgroundActivatedEventArgs_iface.lpVtbl = &activated_args_vtbl;
        args->ref = 1;
        IBackgroundTaskInstance_AddRef( &(args->task = task)->IBackgroundTaskInstance_iface );
        /* the activation reaches the application now: Windows answers the caller's open here, before the handlers
         * run (measured). A XAML component accepts once its App exists (WexBackgroundActivationDeferAccept). */
        if (!defer_accept) task_accept( task );
        lifecycle_raise_background_activated( &args->IBackgroundActivatedEventArgs_iface );
        IBackgroundActivatedEventArgs_Release( &args->IBackgroundActivatedEventArgs_iface );
    }
    task_release_outstanding( task );   /* the handlers have returned */
    IBackgroundTaskInstance_Release( &task->IBackgroundTaskInstance_iface );
}

static PFN_WexAppServiceAccept get_accept(void)
{
    static PFN_WexAppServiceAccept accept;
    HMODULE module;

    if (!accept && (module = GetModuleHandleW( L"windows.applicationmodel.dll" )))
        accept = (PFN_WexAppServiceAccept)GetProcAddress( module, "WexAppServiceAccept" );
    return accept;
}

/* the activation reached the application: the broker answers the caller's open (Success) */
static void task_accept( struct task *task )
{
    PFN_WexAppServiceAccept accept = get_accept();
    HRESULT hr;

    if (!accept) return;   /* a link without ACCEPT accepts when the host's callback returns */
    hr = accept( (IInspectable *)task->connection );
    TRACE( "task %s accepted, hr %#lx\n", debugstr_guid( &task->id ), hr );
}

void WINAPI WexBackgroundActivationDeferAccept(void)
{
    TRACE( "\n" );
    defer_accept = TRUE;
}

HRESULT WINAPI WexBackgroundActivationAccept( IInspectable *args )
{
    IBackgroundActivatedEventArgs *iface;
    struct activated_args *impl;

    TRACE( "args %p.\n", args );
    if (!args || FAILED(IInspectable_QueryInterface( args, &IID_IBackgroundActivatedEventArgs, (void **)&iface )))
        return E_INVALIDARG;
    if (iface->lpVtbl != &activated_args_vtbl)
    {
        IBackgroundActivatedEventArgs_Release( iface );
        return E_INVALIDARG;
    }
    impl = impl_from_IBackgroundActivatedEventArgs( iface );
    task_accept( impl->task );
    IBackgroundActivatedEventArgs_Release( iface );
    return S_OK;
}

/* the broker closed a task's connection: the task is canceled (measured: SystemPolicy, no ServiceClosed) */
static void CALLBACK task_closed( void *context, IInspectable *connection, UINT32 status )
{
    struct task *task = NULL, *cur;

    EnterCriticalSection( &tasks_cs );
    LIST_FOR_EACH_ENTRY( cur, &tasks, struct task, entry )
    {
        if ((IInspectable *)cur->connection != connection) continue;
        IBackgroundTaskInstance_AddRef( &(task = cur)->IBackgroundTaskInstance_iface );
        break;
    }
    LeaveCriticalSection( &tasks_cs );
    if (!task) return;
    TRACE( "task %s: connection closed, status %u\n", debugstr_guid( &task->id ), status );
    task_end( task, TRUE );
    IBackgroundTaskInstance_Release( &task->IBackgroundTaskInstance_iface );
}

static PFN_WexAppServiceHostEx get_host(void)
{
    static PFN_WexAppServiceHostEx host;
    HMODULE module;

    if (!host && (module = LoadLibraryW( L"windows.applicationmodel.dll" )))
        host = (PFN_WexAppServiceHostEx)GetProcAddress( module, "WexAppServiceHostEx" );
    return host;
}

/* when this module is loaded: the marker is read and removed, so that no child of the process inherits it */
void appservice_read_marker(void)
{
    WCHAR value[8];

    if (!GetEnvironmentVariableW( APPSERVICE_BACKGROUND_VARIABLE, value, ARRAY_SIZE(value) ) &&
        GetLastError() == ERROR_ENVVAR_NOT_FOUND)
        return;
    SetEnvironmentVariableW( APPSERVICE_BACKGROUND_VARIABLE, NULL );
    if (!(startup_done = CreateEventW( NULL, TRUE, FALSE, NULL ))) return;
    marker = TRUE;
}

/* On the view's thread, after Initialize, for a start with the marker: hosts the package's services and asks the broker
 * whether it started this process for an open. TRUE: it did; the process serves its app services only and stays
 * without a window (lifecycle_background_start has raised Suspending). FALSE: a launch as any other. */
BOOL appservice_started_for_background( ICoreDispatcher *dispatcher )
{
    PFN_WexAppServiceHostEx host;
    UINT32 hosted = 0;
    HRESULT hr = E_NOTIMPL;

    if (!marker) return FALSE;
    if ((host = get_host())) hr = host( task_incoming, task_closed, NULL, 0, &hosted );
    if (SUCCEEDED(hr) && (hosted & APPSERVICE_HOSTED_BACKGROUND))
    {
        background = TRUE;
        if (!lifecycle_background_start( dispatcher )) background = FALSE;
    }
    if (!background) WARN( "the broker did not start this process for an open (%#lx, %#x): a launch\n", hr, hosted );
    else TRACE( "started for an app service\n" );
    SetEvent( startup_done );
    return background;
}

/* the application added a BackgroundActivated handler: a process the user launched serves its package's in-process
 * services too, when its catalog record makes it their host (in the background: its open of its own service waits) */
void appservice_host_if_declared(void)
{
    PFN_WexAppServiceHostEx host;
    HRESULT hr;

    if (marker || InterlockedExchange( &host_asked, 1 )) return;
    if (!(host = get_host())) return;
    hr = host( task_incoming, task_closed, NULL, WEX_APPSERVICE_HOST_IF_DECLARED | WEX_APPSERVICE_HOST_ASYNC, NULL );
    TRACE( "hosting: %#lx\n", hr );
}
