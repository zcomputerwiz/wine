/*
 * Copyright (C) 2025 Mohamad Al-Jaf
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
#define WIDL_using_Windows_System
#include "windows.system.h"

#include "dispatcherqueue.h"
#include "weakreference.h"

#include "wine/test.h"

#define check_interface( obj, iid ) check_interface_( __LINE__, obj, iid )
static void check_interface_( unsigned int line, void *obj, const IID *iid )
{
    IUnknown *iface = obj;
    IUnknown *unk;
    HRESULT hr;

    hr = IUnknown_QueryInterface( iface, iid, (void **)&unk );
    ok_(__FILE__, line)( hr == S_OK, "got hr %#lx.\n", hr );
    IUnknown_Release( unk );
}

struct typed_event_handler_dispatcher_queue
{
    ITypedEventHandler_DispatcherQueue_IInspectable ITypedEventHandler_DispatcherQueue_IInspectable_iface;
    LONG ref;

    HANDLE event;
};

static struct typed_event_handler_dispatcher_queue *impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct typed_event_handler_dispatcher_queue, ITypedEventHandler_DispatcherQueue_IInspectable_iface );
}

static HRESULT WINAPI typed_event_handler_dispatcher_queue_QueryInterface( ITypedEventHandler_DispatcherQueue_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_ITypedEventHandler_DispatcherQueue_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IUnknown ))
    {
        *out = iface;
        ITypedEventHandler_DispatcherQueue_IInspectable_AddRef( iface );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI typed_event_handler_dispatcher_queue_AddRef( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    struct typed_event_handler_dispatcher_queue *handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( iface );
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI typed_event_handler_dispatcher_queue_Release( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    struct typed_event_handler_dispatcher_queue *handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &handler->ref );

    if (!ref)
    {
        CloseHandle( handler->event );
        free( handler );
    }

    return ref;
}

static HRESULT WINAPI typed_event_handler_dispatcher_queue_Invoke( ITypedEventHandler_DispatcherQueue_IInspectable *iface, IDispatcherQueue *queue, IInspectable *inspectable )
{
    struct typed_event_handler_dispatcher_queue *handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( iface );

    SetEvent( handler->event );
    return S_OK;
}

static const ITypedEventHandler_DispatcherQueue_IInspectableVtbl typed_event_handler_dispatcher_queue_vtbl =
{
    typed_event_handler_dispatcher_queue_QueryInterface,
    typed_event_handler_dispatcher_queue_AddRef,
    typed_event_handler_dispatcher_queue_Release,
    typed_event_handler_dispatcher_queue_Invoke,
};

static HRESULT create_typed_event_handler_dispatcher_queue( ITypedEventHandler_DispatcherQueue_IInspectable **handler )
{
    struct typed_event_handler_dispatcher_queue *impl;

    *handler = NULL;

    if (!(impl = calloc( 1, sizeof( *impl ) ))) return E_OUTOFMEMORY;

    impl->ITypedEventHandler_DispatcherQueue_IInspectable_iface.lpVtbl = &typed_event_handler_dispatcher_queue_vtbl;
    impl->ref = 1;
    impl->event = CreateEventW( NULL, TRUE, FALSE, NULL );

    *handler = &impl->ITypedEventHandler_DispatcherQueue_IInspectable_iface;
    return S_OK;
}

struct dispatcher_queue_handler
{
    IDispatcherQueueHandler IDispatcherQueueHandler_iface;
    LONG ref;

    HANDLE event;
    IDispatcherQueueController *release_controller; /* released by Invoke instead of waiting */
    BOOL invoked;
};

static struct dispatcher_queue_handler *impl_from_IDispatcherQueueHandler( IDispatcherQueueHandler *iface )
{
    return CONTAINING_RECORD( iface, struct dispatcher_queue_handler, IDispatcherQueueHandler_iface );
}

static HRESULT WINAPI dispatcher_queue_handler_QueryInterface( IDispatcherQueueHandler *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IDispatcherQueueHandler ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IUnknown ))
    {
        *out = iface;
        IDispatcherQueueHandler_AddRef( iface );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI dispatcher_queue_handler_AddRef( IDispatcherQueueHandler *iface )
{
    struct dispatcher_queue_handler *handler = impl_from_IDispatcherQueueHandler( iface );
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI dispatcher_queue_handler_Release( IDispatcherQueueHandler *iface )
{
    struct dispatcher_queue_handler *handler = impl_from_IDispatcherQueueHandler( iface );
    ULONG ref = InterlockedDecrement( &handler->ref );

    if (!ref)
    {
        CloseHandle( handler->event );
        free( handler );
    }

    return ref;
}

static HRESULT WINAPI dispatcher_queue_handler_Invoke( IDispatcherQueueHandler *iface )
{
    struct dispatcher_queue_handler *handler = impl_from_IDispatcherQueueHandler( iface );
    DWORD ret;

    handler->invoked = TRUE;
    if (handler->release_controller)
    {
        IDispatcherQueueController *controller = handler->release_controller;
        handler->release_controller = NULL;
        IDispatcherQueueController_Release( controller );
        return S_OK;
    }

    ret = WaitForSingleObject( handler->event, 5000 );
    ok( !ret, "Unexpected wait result %lu.\n", ret );

    return S_OK;
}

static const IDispatcherQueueHandlerVtbl dispatcher_queue_handler_vtbl =
{
    dispatcher_queue_handler_QueryInterface,
    dispatcher_queue_handler_AddRef,
    dispatcher_queue_handler_Release,
    dispatcher_queue_handler_Invoke,
};

static HRESULT create_dispatcher_queue_handler( IDispatcherQueueHandler **handler )
{
    struct dispatcher_queue_handler *impl;

    *handler = NULL;

    if (!(impl = calloc( 1, sizeof( *impl ) ))) return E_OUTOFMEMORY;

    impl->IDispatcherQueueHandler_iface.lpVtbl = &dispatcher_queue_handler_vtbl;
    impl->ref = 1;
    impl->event = CreateEventW( NULL, TRUE, FALSE, NULL );

    *handler = &impl->IDispatcherQueueHandler_iface;
    return S_OK;
}

#define wait_messages( a ) msg_wait_for_events_( __FILE__, __LINE__, 0, NULL, a )
#define msg_wait_for_events( a, b, c ) msg_wait_for_events_( __FILE__, __LINE__, a, b, c )
static DWORD msg_wait_for_events_( const char *file, int line, DWORD count, HANDLE *events, DWORD timeout )
{
    DWORD ret, end = GetTickCount() + min( timeout, 5000 );
    MSG msg;

    while ((ret = MsgWaitForMultipleObjects( count, events, FALSE, min( timeout, 5000 ), QS_ALLINPUT )) <= count)
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        if (ret < count) return ret;
        if (timeout >= 5000) continue;
        if (end <= GetTickCount()) timeout = 0;
        else timeout = end - GetTickCount();
    }

    if (timeout >= 5000) ok_(file, line)( 0, "MsgWaitForMultipleObjects returned %#lx\n", ret );
    else ok_(file, line)( ret == WAIT_TIMEOUT, "MsgWaitForMultipleObjects returned %#lx\n", ret );
    return ret;
}

#define check_create_dispatcher_queue_controller( size, thread_type, apartment_type, expected_hr ) \
        check_create_dispatcher_queue_controller_( __LINE__, size, thread_type, apartment_type, expected_hr )
static void check_create_dispatcher_queue_controller_( unsigned int line, DWORD size, DISPATCHERQUEUE_THREAD_TYPE thread_type,
                                                       DISPATCHERQUEUE_THREAD_APARTMENTTYPE apartment_type, HRESULT expected_hr )
{
    ITypedEventHandler_DispatcherQueue_IInspectable *event_handler_iface = NULL;
    struct typed_event_handler_dispatcher_queue *event_handler = NULL;
    IDispatcherQueueController *dispatcher_queue_controller = NULL;
    struct dispatcher_queue_handler *queue_handler = NULL;
    IDispatcherQueueHandler *handler_iface = NULL;
    struct DispatcherQueueOptions options = { 0 };
    IDispatcherQueue2 *dispatcher_queue2 = NULL;
    IDispatcherQueue *dispatcher_queue = NULL;
    IAsyncAction *operation = NULL;
    IAsyncInfo *async_info = NULL;
    EventRegistrationToken token;
    AsyncStatus status;
    boolean result;
    HRESULT hr;
    DWORD ret;
    LONG ref;

    options.dwSize = size;
    options.threadType = thread_type;
    options.apartmentType = apartment_type;

    hr = CreateDispatcherQueueController( options, &dispatcher_queue_controller );
    ok_(__FILE__, line)( hr == expected_hr, "got CreateDispatcherQueueController hr %#lx.\n", hr );
    if (hr == E_INVALIDARG) return;

    hr = IDispatcherQueueController_get_DispatcherQueue( dispatcher_queue_controller, &dispatcher_queue );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueueController_get_DispatcherQueue hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    hr = IDispatcherQueue_QueryInterface( dispatcher_queue, &IID_IDispatcherQueue2, (void **)&dispatcher_queue2 );
    ok_(__FILE__, line)( hr == S_OK || broken(hr == E_NOINTERFACE) /* w1064v1809 */, "got IDispatcherQueue_QueryInterface hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IDispatcherQueue2_get_HasThreadAccess( dispatcher_queue2, &result );
        ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue2_get_HasThreadAccess hr %#lx.\n", hr );
        ok_(__FILE__, line)( result == (thread_type == DQTYPE_THREAD_CURRENT ? TRUE : FALSE), "got IDispatcherQueue2_get_HasThreadAccess result %d.\n", result );
        ref = IDispatcherQueue2_Release( dispatcher_queue2 );
        ok_(__FILE__, line)( ref == (thread_type == DQTYPE_THREAD_CURRENT ? 2 : 3), "got IDispatcherQueue2_Release ref %ld.\n", ref );
    }

    hr = create_dispatcher_queue_handler( &handler_iface );
    ok_(__FILE__, line)( hr == S_OK, "create_dispatcher_queue_handler failed, hr %#lx.\n", hr );
    queue_handler = impl_from_IDispatcherQueueHandler( handler_iface );

    hr = IDispatcherQueue_TryEnqueue( dispatcher_queue, handler_iface, &result );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue_TryEnqueue hr %#lx.\n", hr );
    ok_(__FILE__, line)( result == TRUE, "got IDispatcherQueue_TryEnqueue result %d.\n", result );

    hr = create_typed_event_handler_dispatcher_queue( &event_handler_iface );
    ok_(__FILE__, line)( hr == S_OK, "create_typed_event_handler_dispatcher_queue failed, hr %#lx.\n", hr );
    event_handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( event_handler_iface );

    hr = IDispatcherQueue_add_ShutdownCompleted( dispatcher_queue, event_handler_iface, &token );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue_add_ShutdownCompleted hr %#lx.\n", hr );
    hr = IDispatcherQueueController_ShutdownQueueAsync( dispatcher_queue_controller, &operation );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueueController_ShutdownQueueAsync hr %#lx.\n", hr );

    hr = IAsyncAction_QueryInterface( operation, &IID_IAsyncInfo, (void **)&async_info );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncAction_QueryInterface hr %#lx.\n", hr );

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncInfo_get_Status hr %#lx.\n", hr );
    ok_(__FILE__, line)( status == Started, "got IAsyncInfo_get_Status status %d.\n", status );

    /* shutdown waits for queued handlers */
    if (winetest_platform_is_wine) Sleep( 200 );
    ret = WaitForSingleObject( event_handler->event, 100 );
    ok_(__FILE__, line)( ret == WAIT_TIMEOUT, "Unexpected wait result %lu.\n", ret );
    SetEvent( queue_handler->event );

    /* queue uses the message loop when dispatched on current thread */
    if (thread_type == DQTYPE_THREAD_CURRENT)
    {
        ret = WaitForSingleObject( event_handler->event, 100 );
        ok_(__FILE__, line)( ret == WAIT_TIMEOUT, "Unexpected wait result %lu.\n", ret );
        ret = msg_wait_for_events( 1, &event_handler->event, 5000 );
        ok_(__FILE__, line)( !ret, "Unexpected wait result %lu.\n", ret );
    }
    else
    {
        ret = WaitForSingleObject( event_handler->event, 5000 );
        ok_(__FILE__, line)( !ret, "Unexpected wait result %lu.\n", ret );
    }

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncInfo_get_Status hr %#lx.\n", hr );
    ok_(__FILE__, line)( status == Completed, "got IAsyncInfo_get_Status status %d.\n", status );

    hr = IAsyncInfo_Close( async_info );
    ok_(__FILE__, line)( hr == S_OK, "got IAsyncInfo_Close hr %#lx.\n", hr );
    ref = IAsyncInfo_Release( async_info );
    ok_(__FILE__, line)( ref == 2, "got IAsyncInfo_Release ref %ld.\n", ref );
    ref = IAsyncAction_Release( operation );
    ok_(__FILE__, line)( ref == 1, "got IAsyncAction_Release ref %ld.\n", ref );
    hr = IDispatcherQueue_remove_ShutdownCompleted( dispatcher_queue, token );
    ok_(__FILE__, line)( hr == S_OK, "got IDispatcherQueue_remove_ShutdownCompleted hr %#lx.\n", hr );

    ref = ITypedEventHandler_DispatcherQueue_IInspectable_Release( event_handler_iface );
    ok_(__FILE__, line)( ref == 0, "got ITypedEventHandler_DispatcherQueue_IInspectable_Release ref %ld.\n", ref );
    ref = IDispatcherQueueHandler_Release( handler_iface );
    ok_(__FILE__, line)( ref == 0, "got IDispatcherQueueHandler_Release ref %ld.\n", ref );
    IDispatcherQueue_Release( dispatcher_queue );
done:
    IDispatcherQueueController_Release( dispatcher_queue_controller );
}

static void check_weak_reference_( unsigned int line, IUnknown *object, IWeakReference **out )
{
    IWeakReferenceSource *source;
    IInspectable *resolved;
    IUnknown *unk, *identity;
    HRESULT hr;

    *out = NULL;
    hr = IUnknown_QueryInterface( object, &IID_IWeakReferenceSource, (void **)&source );
    ok_(__FILE__, line)( hr == S_OK, "got IWeakReferenceSource hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IWeakReferenceSource_GetWeakReference( source, out );
    ok_(__FILE__, line)( hr == S_OK, "got GetWeakReference hr %#lx.\n", hr );
    IWeakReferenceSource_Release( source );
    if (FAILED(hr)) return;

    resolved = NULL;
    hr = IWeakReference_Resolve( *out, &IID_IInspectable, &resolved );
    ok_(__FILE__, line)( hr == S_OK && resolved, "got Resolve hr %#lx, object %p.\n", hr, resolved );
    if (!resolved) return;
    IUnknown_QueryInterface( object, &IID_IUnknown, (void **)&identity );
    IInspectable_QueryInterface( resolved, &IID_IUnknown, (void **)&unk );
    ok_(__FILE__, line)( unk == identity, "resolved %p, expected %p.\n", unk, identity );
    IUnknown_Release( unk );
    IUnknown_Release( identity );
    IInspectable_Release( resolved );
}
#define check_weak_reference( object, out ) check_weak_reference_( __LINE__, (IUnknown *)(object), out )

static void check_weak_reference_gone_( unsigned int line, IWeakReference *weak )
{
    IInspectable *resolved = (void *)0xdeadbeef;
    HRESULT hr;

    if (!weak) return;
    hr = IWeakReference_Resolve( weak, &IID_IInspectable, &resolved );
    ok_(__FILE__, line)( hr == S_OK, "got Resolve hr %#lx.\n", hr );
    ok_(__FILE__, line)( !resolved, "got object %p.\n", resolved );
    IWeakReference_Release( weak );
}
#define check_weak_reference_gone( weak ) check_weak_reference_gone_( __LINE__, weak )

/* the controller, its queue and the queue's timers are weakly referenceable (C++/WinRT programs take weak
 * references of them: Snipping Tool's timer); a weak reference resolves to nothing once the object is gone */
static DWORD WINAPI weak_references_thread( void *arg )
{
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
    IWeakReference *weak_controller, *weak_queue, *weak_timer;
    IDispatcherQueueController *controller;
    IDispatcherQueueTimer *timer;
    IDispatcherQueue *queue;
    HRESULT hr;

    hr = CreateDispatcherQueueController( options, &controller );
    ok( hr == S_OK, "got CreateDispatcherQueueController hr %#lx.\n", hr );
    if (FAILED(hr)) return 0;
    hr = IDispatcherQueueController_get_DispatcherQueue( controller, &queue );
    ok( hr == S_OK, "got get_DispatcherQueue hr %#lx.\n", hr );
    hr = IDispatcherQueue_CreateTimer( queue, &timer );
    ok( hr == S_OK, "got CreateTimer hr %#lx.\n", hr );

    check_weak_reference( controller, &weak_controller );
    check_weak_reference( queue, &weak_queue );
    check_weak_reference( timer, &weak_timer );

    IDispatcherQueueTimer_Release( timer );
    check_weak_reference_gone( weak_timer );
    IDispatcherQueue_Release( queue );
    IDispatcherQueueController_Release( controller );
    check_weak_reference_gone( weak_controller );
    check_weak_reference_gone( weak_queue );
    return 0;
}

static void test_weak_references(void)
{
    HANDLE thread = CreateThread( NULL, 0, weak_references_thread, NULL, 0, NULL );
    ok( !WaitForSingleObject( thread, 10000 ), "the thread did not end.\n" );
    CloseHandle( thread );
}

/* a work item releases the last controller of a queue of the current thread, and nothing else references the queue:
 * the queue is shut down and freed while it runs its work items */
static void test_release_controller_in_work_item(void)
{
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
    IDispatcherQueueController *controller;
    struct dispatcher_queue_handler *impl;
    IDispatcherQueueHandler *handler;
    IDispatcherQueue *queue;
    boolean result;
    HRESULT hr;

    hr = CreateDispatcherQueueController( options, &controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IDispatcherQueueController_get_DispatcherQueue( controller, &queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = create_dispatcher_queue_handler( &handler );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    impl = impl_from_IDispatcherQueueHandler( handler );
    impl->release_controller = controller;

    hr = IDispatcherQueue_TryEnqueue( queue, handler, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( result == TRUE, "got result %d.\n", result );
    IDispatcherQueue_Release( queue );

    wait_messages( 500 );
    ok( impl->invoked, "the work item did not run.\n" );
    ok( !impl->release_controller, "the controller was not released.\n" );
    IDispatcherQueueHandler_Release( handler );
}

static void test_CreateDispatcherQueueController(void)
{
    IDispatcherQueueController *dispatcher_queue_controller = (void *)0xdeadbeef;
    struct DispatcherQueueOptions options = { 0 };
    HRESULT hr;

    hr = CreateDispatcherQueueController( options, NULL );
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = CreateDispatcherQueueController( options, &dispatcher_queue_controller );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( dispatcher_queue_controller == (void *)0xdeadbeef, "got dispatcher_queue_controller %p.\n", dispatcher_queue_controller );

    /* Invalid args */

    check_create_dispatcher_queue_controller( 0,                                    0,                       DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    0,                       DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    0,                       DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_CURRENT,   DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_CURRENT,   DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_DEDICATED, DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_DEDICATED, DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( 0,                                    DQTYPE_THREAD_DEDICATED, DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0,                       DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0,                       DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0,                       DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0xdeadbeef,              DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0xdeadbeef,              DQTAT_COM_ASTA, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ),     0xdeadbeef,              DQTAT_COM_STA,  E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ) - 1, DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, E_INVALIDARG );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ) + 1, DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, E_INVALIDARG );

    if (0) /* Silently crashes in Windows */
    {
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, 0xdeadbeef,     S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, DQTAT_COM_NONE, S_OK );
    }

    /* Valid args */

    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   0xdeadbeef,     S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   DQTAT_COM_NONE, S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   DQTAT_COM_ASTA, S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_CURRENT,   DQTAT_COM_STA,  S_OK );

    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, DQTAT_COM_ASTA, S_OK );
    check_create_dispatcher_queue_controller( sizeof( DispatcherQueueOptions ), DQTYPE_THREAD_DEDICATED, DQTAT_COM_STA,  S_OK );
}

static void test_DispatcherQueueController_Statics(void)
{
    static const WCHAR *dispatcher_queue_controller_statics_name = L"Windows.System.DispatcherQueueController";
    IDispatcherQueueControllerStatics *dispatcher_queue_controller_statics = (void *)0xdeadbeef;
    ITypedEventHandler_DispatcherQueue_IInspectable *event_handler_iface = (void *)0xdeadbeef;
    struct typed_event_handler_dispatcher_queue *event_handler = (void *)0xdeadbeef;
    IDispatcherQueueController *dispatcher_queue_controller = (void *)0xdeadbeef;
    struct dispatcher_queue_handler *queue_handler = (void *)0xdeadbeef;
    IDispatcherQueueHandler *handler_iface = (void *)0xdeadbeef;
    IDispatcherQueue2 *dispatcher_queue2 = (void *)0xdeadbeef;
    IDispatcherQueue *dispatcher_queue = (void *)0xdeadbeef;
    IActivationFactory *factory = (void *)0xdeadbeef;
    IAsyncAction *operation = (void *)0xdeadbeef;
    IAsyncInfo *async_info = (void *)0xdeadbeef;
    EventRegistrationToken token;
    AsyncStatus status;
    HSTRING str = NULL;
    boolean result;
    HRESULT hr;
    DWORD ret;
    LONG ref;

    hr = WindowsCreateString( dispatcher_queue_controller_statics_name, wcslen( dispatcher_queue_controller_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( dispatcher_queue_controller_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IDispatcherQueueControllerStatics, (void **)&dispatcher_queue_controller_statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueueControllerStatics_CreateOnDedicatedThread( dispatcher_queue_controller_statics, NULL );
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueControllerStatics_CreateOnDedicatedThread( dispatcher_queue_controller_statics, &dispatcher_queue_controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) goto done;

    hr = IDispatcherQueueController_get_DispatcherQueue( dispatcher_queue_controller, NULL );
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueController_get_DispatcherQueue( dispatcher_queue_controller, &dispatcher_queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( dispatcher_queue, &IID_IUnknown );
    check_interface( dispatcher_queue, &IID_IInspectable );
    check_interface( dispatcher_queue, &IID_IAgileObject );

    hr = create_dispatcher_queue_handler( &handler_iface );
    ok( hr == S_OK, "Unexpected hr %#lx.\n", hr );
    queue_handler = impl_from_IDispatcherQueueHandler( handler_iface );

    hr = IDispatcherQueue_TryEnqueue( dispatcher_queue, handler_iface, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( result == TRUE, "got result %d.\n", result );

    hr = IDispatcherQueue_QueryInterface( dispatcher_queue, &IID_IDispatcherQueue2, (void **)&dispatcher_queue2 );
    ok( hr == S_OK || broken(hr == E_NOINTERFACE) /* w1064v1809 */, "got hr %#lx.\n", hr );
    if (SUCCEEDED(hr))
    {
        hr = IDispatcherQueue2_get_HasThreadAccess( dispatcher_queue2, &result );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( result == FALSE, "got result %d.\n", result );
        ref = IDispatcherQueue2_Release( dispatcher_queue2 );
        /* one more when the queue's thread runs the work item already */
        ok( ref == 3 || ref == 4, "got ref %ld.\n", ref );
    }

    hr = create_typed_event_handler_dispatcher_queue( &event_handler_iface );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    event_handler = impl_from_ITypedEventHandler_DispatcherQueue_IInspectable( event_handler_iface );
    hr = IDispatcherQueue_add_ShutdownCompleted( dispatcher_queue, event_handler_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueueController_ShutdownQueueAsync( dispatcher_queue_controller, NULL );
    ok( hr == E_POINTER || hr == 0x80000005 /* win10 22h2 */, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueController_ShutdownQueueAsync( dispatcher_queue_controller, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    check_interface( operation, &IID_IInspectable );
    check_interface( operation, &IID_IAgileObject );
    check_interface( operation, &IID_IAsyncAction );

    hr = IAsyncAction_QueryInterface( operation, &IID_IAsyncInfo, (void **)&async_info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( status == Started, "got status %d.\n", status );

    /* shutdown waits for queued handlers */
    if (winetest_platform_is_wine) Sleep( 200 );
    ret = WaitForSingleObject( event_handler->event, 100 );
    ok( ret == WAIT_TIMEOUT, "Unexpected wait result %lu.\n", ret );

    SetEvent( queue_handler->event );
    ret = WaitForSingleObject( event_handler->event, 5000 );
    ok( !ret, "Unexpected wait result %lu.\n", ret );

    hr = IAsyncInfo_get_Status( async_info, &status );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( status == Completed, "got status %d.\n", status );

    hr = IAsyncInfo_Close( async_info );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ref = IAsyncInfo_Release( async_info );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IAsyncAction_Release( operation );
    ok( ref == 1, "got ref %ld.\n", ref );
    hr = IDispatcherQueue_remove_ShutdownCompleted( dispatcher_queue, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueue_TryEnqueue( dispatcher_queue, handler_iface, &result );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( result == FALSE, "got result %d.\n", result );

    ref = ITypedEventHandler_DispatcherQueue_IInspectable_Release( event_handler_iface );
    ok( ref == 0, "got ref %ld.\n", ref );
    ref = IDispatcherQueueHandler_Release( handler_iface );
    ok( ref == 0, "got ref %ld.\n", ref );
    IDispatcherQueue_Release( dispatcher_queue );
    IDispatcherQueueController_Release( dispatcher_queue_controller );
done:
    ref = IDispatcherQueueControllerStatics_Release( dispatcher_queue_controller_statics );
    ok( ref == 2, "got ref %ld.\n", ref );
    ref = IActivationFactory_Release( factory );
    ok( ref == 1, "got ref %ld.\n", ref );
}

static char record_order[8];
static unsigned int record_count;

struct record_handler
{
    IDispatcherQueueHandler IDispatcherQueueHandler_iface;
    ITypedEventHandler_DispatcherQueueTimer_IInspectable ITypedEventHandler_DispatcherQueueTimer_IInspectable_iface;
    LONG ref;
    char tag;
    DWORD thread_id;
};

static struct record_handler *impl_from_record_IDispatcherQueueHandler( IDispatcherQueueHandler *iface )
{
    return CONTAINING_RECORD( iface, struct record_handler, IDispatcherQueueHandler_iface );
}

static HRESULT WINAPI record_handler_QueryInterface( IDispatcherQueueHandler *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IDispatcherQueueHandler ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IUnknown ))
    {
        *out = iface;
        IDispatcherQueueHandler_AddRef( iface );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI record_handler_AddRef( IDispatcherQueueHandler *iface )
{
    struct record_handler *handler = impl_from_record_IDispatcherQueueHandler( iface );
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI record_handler_Release( IDispatcherQueueHandler *iface )
{
    struct record_handler *handler = impl_from_record_IDispatcherQueueHandler( iface );
    return InterlockedDecrement( &handler->ref );
}

static HRESULT WINAPI record_handler_Invoke( IDispatcherQueueHandler *iface )
{
    struct record_handler *handler = impl_from_record_IDispatcherQueueHandler( iface );

    handler->thread_id = GetCurrentThreadId();
    if (record_count < ARRAY_SIZE(record_order) - 1) record_order[record_count++] = handler->tag;
    return S_OK;
}

static const IDispatcherQueueHandlerVtbl record_handler_vtbl =
{
    record_handler_QueryInterface,
    record_handler_AddRef,
    record_handler_Release,
    record_handler_Invoke,
};

static struct record_handler *impl_from_ITypedEventHandler_DispatcherQueueTimer_IInspectable( ITypedEventHandler_DispatcherQueueTimer_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct record_handler, ITypedEventHandler_DispatcherQueueTimer_IInspectable_iface );
}

static HRESULT WINAPI tick_handler_QueryInterface( ITypedEventHandler_DispatcherQueueTimer_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_ITypedEventHandler_DispatcherQueueTimer_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IUnknown ))
    {
        *out = iface;
        ITypedEventHandler_DispatcherQueueTimer_IInspectable_AddRef( iface );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI tick_handler_AddRef( ITypedEventHandler_DispatcherQueueTimer_IInspectable *iface )
{
    struct record_handler *handler = impl_from_ITypedEventHandler_DispatcherQueueTimer_IInspectable( iface );
    return InterlockedIncrement( &handler->ref );
}

static ULONG WINAPI tick_handler_Release( ITypedEventHandler_DispatcherQueueTimer_IInspectable *iface )
{
    struct record_handler *handler = impl_from_ITypedEventHandler_DispatcherQueueTimer_IInspectable( iface );
    return InterlockedDecrement( &handler->ref );
}

static HRESULT WINAPI tick_handler_Invoke( ITypedEventHandler_DispatcherQueueTimer_IInspectable *iface, IDispatcherQueueTimer *timer, IInspectable *args )
{
    struct record_handler *handler = impl_from_ITypedEventHandler_DispatcherQueueTimer_IInspectable( iface );

    ok( !args, "got args %p.\n", args );
    handler->thread_id = GetCurrentThreadId();
    if (record_count < ARRAY_SIZE(record_order) - 1) record_order[record_count++] = handler->tag;
    return S_OK;
}

static const ITypedEventHandler_DispatcherQueueTimer_IInspectableVtbl tick_handler_vtbl =
{
    tick_handler_QueryInterface,
    tick_handler_AddRef,
    tick_handler_Release,
    tick_handler_Invoke,
};

static void init_record_handler( struct record_handler *handler, char tag )
{
    handler->IDispatcherQueueHandler_iface.lpVtbl = &record_handler_vtbl;
    handler->ITypedEventHandler_DispatcherQueueTimer_IInspectable_iface.lpVtbl = &tick_handler_vtbl;
    handler->ref = 1;
    handler->tag = tag;
    handler->thread_id = 0;
}

static void pump_messages( DWORD timeout )
{
    DWORD end = GetTickCount() + timeout;
    MSG msg;

    do
    {
        while (PeekMessageW( &msg, 0, 0, 0, PM_REMOVE ))
        {
            TranslateMessage( &msg );
            DispatchMessageW( &msg );
        }
        MsgWaitForMultipleObjects( 0, NULL, FALSE, 10, QS_ALLINPUT );
    } while ((LONG)(end - GetTickCount()) > 0);
}

static void test_DispatcherQueue_Statics(void)
{
    static const WCHAR *dispatcher_queue_statics_name = L"Windows.System.DispatcherQueue";
    struct record_handler low, normal, high, tick;
    IDispatcherQueueController *controller = NULL;
    struct DispatcherQueueOptions options = { 0 };
    IDispatcherQueueStatics *statics = NULL;
    IDispatcherQueue *queue, *current;
    IActivationFactory *factory = NULL;
    IDispatcherQueueTimer *timer;
    EventRegistrationToken token;
    IAsyncAction *operation;
    HSTRING str = NULL;
    boolean result;
    TimeSpan span;
    HRESULT hr;
    LONG ref;

    hr = WindowsCreateString( dispatcher_queue_statics_name, wcslen( dispatcher_queue_statics_name ), &str );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = RoGetActivationFactory( str, &IID_IActivationFactory, (void **)&factory );
    WindowsDeleteString( str );
    ok( hr == S_OK || broken(hr == REGDB_E_CLASSNOTREG), "got hr %#lx.\n", hr );
    if (hr == REGDB_E_CLASSNOTREG)
    {
        win_skip( "%s runtimeclass not registered, skipping tests.\n", wine_dbgstr_w( dispatcher_queue_statics_name ) );
        return;
    }

    check_interface( factory, &IID_IUnknown );
    check_interface( factory, &IID_IInspectable );
    check_interface( factory, &IID_IAgileObject );

    hr = IActivationFactory_QueryInterface( factory, &IID_IDispatcherQueueStatics, (void **)&statics );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    current = (void *)0xdeadbeef;
    hr = IDispatcherQueueStatics_GetForCurrentThread( statics, &current );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !current, "got queue %p.\n", current );

    options.dwSize = sizeof( options );
    options.threadType = DQTYPE_THREAD_CURRENT;
    options.apartmentType = DQTAT_COM_NONE;
    hr = CreateDispatcherQueueController( options, (PDISPATCHERQUEUECONTROLLER *)&controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueController_get_DispatcherQueue( controller, &queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueueStatics_GetForCurrentThread( statics, &current );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( current == queue, "got queue %p, expected %p.\n", current, queue );
    if (current) IDispatcherQueue_Release( current );

    /* higher priorities run first */
    init_record_handler( &low, 'l' );
    init_record_handler( &normal, 'n' );
    init_record_handler( &high, 'h' );
    record_count = 0;
    memset( record_order, 0, sizeof(record_order) );
    hr = IDispatcherQueue_TryEnqueueWithPriority( queue, DispatcherQueuePriority_Low, &low.IDispatcherQueueHandler_iface, &result );
    ok( hr == S_OK && result, "got hr %#lx, result %d.\n", hr, result );
    hr = IDispatcherQueue_TryEnqueueWithPriority( queue, DispatcherQueuePriority_Normal, &normal.IDispatcherQueueHandler_iface, &result );
    ok( hr == S_OK && result, "got hr %#lx, result %d.\n", hr, result );
    hr = IDispatcherQueue_TryEnqueueWithPriority( queue, DispatcherQueuePriority_High, &high.IDispatcherQueueHandler_iface, &result );
    ok( hr == S_OK && result, "got hr %#lx, result %d.\n", hr, result );
    ok( !record_count, "handlers ran before the message loop: %s.\n", record_order );
    pump_messages( 100 );
    ok( !strcmp( record_order, "hnl" ), "got order %s.\n", record_order );
    ok( high.thread_id == GetCurrentThreadId(), "handler ran on thread %04lx.\n", high.thread_id );
    ok( low.ref == 1, "got ref %ld.\n", low.ref );

    /* a one-shot timer */
    hr = IDispatcherQueue_CreateTimer( queue, &timer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueTimer_get_IsRepeating( timer, &result );
    ok( hr == S_OK && result == TRUE, "got hr %#lx, result %d.\n", hr, result );
    hr = IDispatcherQueueTimer_get_IsRunning( timer, &result );
    ok( hr == S_OK && result == FALSE, "got hr %#lx, result %d.\n", hr, result );
    hr = IDispatcherQueueTimer_get_Interval( timer, &span );
    ok( hr == S_OK && !span.Duration, "got hr %#lx, interval %I64d.\n", hr, span.Duration );
    span.Duration = 20 * 10000;
    hr = IDispatcherQueueTimer_put_Interval( timer, span );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueTimer_put_IsRepeating( timer, FALSE );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    init_record_handler( &tick, 't' );
    hr = IDispatcherQueueTimer_add_Tick( timer, &tick.ITypedEventHandler_DispatcherQueueTimer_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    record_count = 0;
    memset( record_order, 0, sizeof(record_order) );
    hr = IDispatcherQueueTimer_Start( timer );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IDispatcherQueueTimer_get_IsRunning( timer, &result );
    ok( hr == S_OK && result == TRUE, "got hr %#lx, result %d.\n", hr, result );
    pump_messages( 300 );
    ok( !strcmp( record_order, "t" ), "got ticks %s.\n", record_order );
    ok( tick.thread_id == GetCurrentThreadId(), "tick ran on thread %04lx.\n", tick.thread_id );
    hr = IDispatcherQueueTimer_get_IsRunning( timer, &result );
    ok( hr == S_OK && result == FALSE, "got hr %#lx, result %d.\n", hr, result );
    hr = IDispatcherQueueTimer_remove_Tick( timer, token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( tick.ref == 1, "got ref %ld.\n", tick.ref );
    IDispatcherQueueTimer_Release( timer );

    hr = IDispatcherQueueController_ShutdownQueueAsync( controller, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    pump_messages( 100 );
    IAsyncAction_Release( operation );

    hr = IDispatcherQueueStatics_GetForCurrentThread( statics, &current );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !current, "got queue %p.\n", current );

    IDispatcherQueue_Release( queue );
    ref = IDispatcherQueueController_Release( controller );
    ok( !ref, "got ref %ld.\n", ref );

    /* a controller released without a shutdown takes the queue away */
    hr = CreateDispatcherQueueController( options, (PDISPATCHERQUEUECONTROLLER *)&controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    IDispatcherQueueController_Release( controller );
    hr = IDispatcherQueueStatics_GetForCurrentThread( statics, &current );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !current, "got queue %p.\n", current );
    if (current) IDispatcherQueue_Release( current );

    IDispatcherQueueStatics_Release( statics );
    IActivationFactory_Release( factory );
}

static DWORD WINAPI get_queue_thread( void *arg )
{
    HRESULT (WINAPI *pGetDispatcherQueueForCurrentThread)( IDispatcherQueue ** ) = arg;
    IDispatcherQueue *queue = (IDispatcherQueue *)0xdeadbeef;
    HRESULT hr;

    hr = pGetDispatcherQueueForCurrentThread( &queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !queue, "got queue %p.\n", queue );
    return 0;
}

/* GetDispatcherQueueForCurrentThread, undocumented: the Windows App SDK calls it when it builds a menu flyout's backdrop.
 * Measured on Windows 11 with gdq-probe.cpp of WineExplorer. */
static void test_GetDispatcherQueueForCurrentThread(void)
{
    HRESULT (WINAPI *pGetDispatcherQueueForCurrentThread)( IDispatcherQueue ** );
    IDispatcherQueue *queue = (IDispatcherQueue *)0xdeadbeef, *queue2, *controller_queue = NULL;
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
    IDispatcherQueueController *controller = NULL;
    HANDLE thread;
    ULONG ref;
    HRESULT hr;

    pGetDispatcherQueueForCurrentThread = (void *)GetProcAddress( GetModuleHandleW( L"coremessaging.dll" ),
                                                                  "GetDispatcherQueueForCurrentThread" );
    if (!pGetDispatcherQueueForCurrentThread)
    {
        win_skip( "GetDispatcherQueueForCurrentThread is not available.\n" );
        return;
    }

    /* a thread without a queue gets S_OK and NULL */
    hr = pGetDispatcherQueueForCurrentThread( &queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !queue, "got queue %p.\n", queue );

    hr = CreateDispatcherQueueController( options, (PDISPATCHERQUEUECONTROLLER *)&controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IDispatcherQueueController_get_DispatcherQueue( controller, &controller_queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    /* then the controller's queue, with a reference for the caller */
    queue = NULL;
    hr = pGetDispatcherQueueForCurrentThread( &queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( queue == controller_queue, "got queue %p, expected %p.\n", queue, controller_queue );
    queue2 = NULL;
    hr = pGetDispatcherQueueForCurrentThread( &queue2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( queue2 == queue, "got queue %p, expected %p.\n", queue2, queue );
    if (queue2)
    {
        IDispatcherQueue_AddRef( queue2 );
        ref = IDispatcherQueue_Release( queue2 );
        IDispatcherQueue_Release( queue2 );
        ok( IDispatcherQueue_Release( queue ) == ref - 2, "the calls did not each add a reference.\n" );
    }

    /* another thread still has none */
    thread = CreateThread( NULL, 0, get_queue_thread, pGetDispatcherQueueForCurrentThread, 0, NULL );
    ok( !WaitForSingleObject( thread, 5000 ), "thread did not finish.\n" );
    CloseHandle( thread );

    if (controller_queue) IDispatcherQueue_Release( controller_queue );
    IDispatcherQueueController_Release( controller );
}

/* a ShutdownCompleted handler that waits for another thread using the queue */
struct waiting_completed_handler
{
    ITypedEventHandler_DispatcherQueue_IInspectable ITypedEventHandler_DispatcherQueue_IInspectable_iface;
    LONG ref;
    HANDLE done;
    DWORD wait_result;
};

static HRESULT WINAPI waiting_completed_QueryInterface( ITypedEventHandler_DispatcherQueue_IInspectable *iface, REFIID iid, void **out )
{
    return typed_event_handler_dispatcher_queue_QueryInterface( iface, iid, out );
}

static ULONG WINAPI waiting_completed_AddRef( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct waiting_completed_handler,
                                                     ITypedEventHandler_DispatcherQueue_IInspectable_iface )->ref );
}

static ULONG WINAPI waiting_completed_Release( ITypedEventHandler_DispatcherQueue_IInspectable *iface )
{
    return InterlockedDecrement( &CONTAINING_RECORD( iface, struct waiting_completed_handler,
                                                     ITypedEventHandler_DispatcherQueue_IInspectable_iface )->ref );
}

static DWORD WINAPI use_queue_thread( void *arg )
{
    IDispatcherQueue *queue = arg;
    ITypedEventHandler_DispatcherQueue_IInspectable *handler;
    EventRegistrationToken token;

    if (SUCCEEDED(create_typed_event_handler_dispatcher_queue( &handler )))
    {
        if (SUCCEEDED(IDispatcherQueue_add_ShutdownCompleted( queue, handler, &token )))
            IDispatcherQueue_remove_ShutdownCompleted( queue, token );
        ITypedEventHandler_DispatcherQueue_IInspectable_Release( handler );
    }
    return 0;
}

static HRESULT WINAPI waiting_completed_Invoke( ITypedEventHandler_DispatcherQueue_IInspectable *iface, IDispatcherQueue *queue, IInspectable *args )
{
    struct waiting_completed_handler *impl = CONTAINING_RECORD( iface, struct waiting_completed_handler,
                                                                ITypedEventHandler_DispatcherQueue_IInspectable_iface );
    HANDLE thread = CreateThread( NULL, 0, use_queue_thread, queue, 0, NULL );

    impl->wait_result = WaitForSingleObject( thread, 3000 );
    CloseHandle( thread );
    SetEvent( impl->done );
    return S_OK;
}

static const ITypedEventHandler_DispatcherQueue_IInspectableVtbl waiting_completed_vtbl =
{
    waiting_completed_QueryInterface,
    waiting_completed_AddRef,
    waiting_completed_Release,
    waiting_completed_Invoke,
};

/* the ShutdownCompleted handlers are called without the queue's lock (B196) */
static void test_shutdown_completed_handler_waits(void)
{
    /* Windows refuses a dedicated thread without COM (E_INVALIDARG) */
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_DEDICATED, DQTAT_COM_STA };
    struct waiting_completed_handler handler = { { &waiting_completed_vtbl }, 1 };
    IDispatcherQueueController *controller;
    EventRegistrationToken token;
    IDispatcherQueue *queue;
    IAsyncAction *operation;
    unsigned int i;
    HRESULT hr;

    hr = CreateDispatcherQueueController( options, &controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IDispatcherQueueController_get_DispatcherQueue( controller, &queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    handler.done = CreateEventW( NULL, TRUE, FALSE, NULL );
    handler.wait_result = 0xdeadbeef;
    hr = IDispatcherQueue_add_ShutdownCompleted( queue, &handler.ITypedEventHandler_DispatcherQueue_IInspectable_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );

    hr = IDispatcherQueueController_ShutdownQueueAsync( controller, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !WaitForSingleObject( handler.done, 10000 ), "ShutdownCompleted was not raised.\n" );
    ok( handler.wait_result == WAIT_OBJECT_0, "the other thread could not use the queue, wait %lu.\n", handler.wait_result );

    if (SUCCEEDED(hr)) IAsyncAction_Release( operation );
    IDispatcherQueue_Release( queue );
    IDispatcherQueueController_Release( controller );
    /* the queue lets go of the handler right after calling it, on its own thread */
    for (i = 0; i < 100 && handler.ref != 1; i++) Sleep( 10 );
    ok( handler.ref == 1, "got ref %ld.\n", handler.ref );
    CloseHandle( handler.done );
}

/* a ShutdownStarting handler whose last reference is the queue's, and which waits for another thread using the queue when it goes */
struct waiting_starting_handler
{
    ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs ITypedEventHandler_iface;
    LONG ref;
    IDispatcherQueue *queue;
    HANDLE done;
    DWORD wait_result;
};

static HRESULT WINAPI waiting_starting_QueryInterface( ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs ))
    {
        IUnknown_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI waiting_starting_AddRef( ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs *iface )
{
    return InterlockedIncrement( &CONTAINING_RECORD( iface, struct waiting_starting_handler, ITypedEventHandler_iface )->ref );
}

static ULONG WINAPI waiting_starting_Release( ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs *iface )
{
    struct waiting_starting_handler *impl = CONTAINING_RECORD( iface, struct waiting_starting_handler, ITypedEventHandler_iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        HANDLE thread = CreateThread( NULL, 0, use_queue_thread, impl->queue, 0, NULL );

        impl->wait_result = WaitForSingleObject( thread, 3000 );
        CloseHandle( thread );
        SetEvent( impl->done );
    }
    return ref;
}

static HRESULT WINAPI waiting_starting_Invoke( ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs *iface,
                                               IDispatcherQueue *queue, IDispatcherQueueShutdownStartingEventArgs *args )
{
    return S_OK;
}

static const ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgsVtbl waiting_starting_vtbl =
{
    waiting_starting_QueryInterface,
    waiting_starting_AddRef,
    waiting_starting_Release,
    waiting_starting_Invoke,
};

static void test_shutdown_starting_handler_released(void)
{
    struct DispatcherQueueOptions options = { sizeof(options), DQTYPE_THREAD_DEDICATED, DQTAT_COM_STA };
    struct waiting_starting_handler handler = { { &waiting_starting_vtbl }, 1 };
    IDispatcherQueueController *controller;
    EventRegistrationToken token;
    IAsyncAction *operation;
    HRESULT hr;

    hr = CreateDispatcherQueueController( options, &controller );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (FAILED(hr)) return;
    hr = IDispatcherQueueController_get_DispatcherQueue( controller, &handler.queue );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    handler.done = CreateEventW( NULL, TRUE, FALSE, NULL );
    handler.wait_result = 0xdeadbeef;
    hr = IDispatcherQueue_add_ShutdownStarting( handler.queue, &handler.ITypedEventHandler_iface, &token );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ITypedEventHandler_DispatcherQueue_DispatcherQueueShutdownStartingEventArgs_Release( &handler.ITypedEventHandler_iface );

    hr = IDispatcherQueueController_ShutdownQueueAsync( controller, &operation );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( !WaitForSingleObject( handler.done, 10000 ), "the handler was not released.\n" );
    ok( handler.wait_result == WAIT_OBJECT_0, "the other thread could not use the queue, wait %lu.\n", handler.wait_result );

    if (SUCCEEDED(hr)) IAsyncAction_Release( operation );
    IDispatcherQueue_Release( handler.queue );
    IDispatcherQueueController_Release( controller );
    CloseHandle( handler.done );
}

START_TEST(coremessaging)
{
    HRESULT hr;

    hr = RoInitialize( RO_INIT_MULTITHREADED );
    ok( hr == S_OK, "RoInitialize failed, hr %#lx\n", hr );

    test_CreateDispatcherQueueController();
    test_release_controller_in_work_item();
    test_DispatcherQueueController_Statics();
    test_DispatcherQueue_Statics();
    test_GetDispatcherQueueForCurrentThread();
    test_shutdown_completed_handler_waits();
    test_shutdown_starting_handler_released();
    test_weak_references();

    RoUninitialize();
}
