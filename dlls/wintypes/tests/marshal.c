/*
 * Marshalers of Windows Runtime interfaces registered by wintypes
 *
 * Copyright 2026 WineExplorer contributors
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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <https://www.gnu.org/licenses/>.
 */

#define COBJMACROS
#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "objbase.h"
#include "combaseapi.h"
#include "inspectable.h"

#include "wine/test.h"

/* VectorChangedEventHandler<Object> */
static const IID iid_vector_changed_handler = {0xb423a801, 0xd35e, 0x56b9, {0x81, 0x3b, 0x00, 0x88, 0x95, 0x36, 0xcb, 0x98}};

/* a delegate that is not agile: no IAgileObject, no IMarshal */
struct handler
{
    IUnknown IUnknown_iface;
    LONG ref;
    DWORD invoked_on;
    LONG invokes;
};

static struct handler *impl_from_IUnknown( IUnknown *iface )
{
    return CONTAINING_RECORD( iface, struct handler, IUnknown_iface );
}

static HRESULT WINAPI handler_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &iid_vector_changed_handler ))
    {
        *out = iface;
        IUnknown_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI handler_AddRef( IUnknown *iface )
{
    return InterlockedIncrement( &impl_from_IUnknown( iface )->ref );
}

static ULONG WINAPI handler_Release( IUnknown *iface )
{
    return InterlockedDecrement( &impl_from_IUnknown( iface )->ref );
}

/* Invoke(IObservableVector<Object> *sender, IVectorChangedEventArgs *args) */
static HRESULT WINAPI handler_Invoke( IUnknown *iface, IInspectable *sender, IInspectable *args )
{
    struct handler *impl = impl_from_IUnknown( iface );
    impl->invoked_on = GetCurrentThreadId();
    InterlockedIncrement( &impl->invokes );
    return S_OK;
}

static const struct
{
    IUnknownVtbl unknown;
    HRESULT (WINAPI *Invoke)( IUnknown *, IInspectable *, IInspectable * );
} handler_vtbl =
{
    { handler_QueryInterface, handler_AddRef, handler_Release },
    handler_Invoke,
};

typedef HRESULT (WINAPI *invoke_func)( IUnknown *, IInspectable *, IInspectable * );

struct resolve_job
{
    IAgileReference *ref;
    struct handler *object;
    HRESULT resolve;
    BOOL same;
    HRESULT invoke;
};

static DWORD WINAPI mta_thread( void *arg )
{
    struct resolve_job *job = arg;
    IUnknown *unk = NULL;

    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    job->invoke = E_FAIL;
    job->resolve = IAgileReference_Resolve( job->ref, &iid_vector_changed_handler, (void **)&unk );
    job->same = unk == &job->object->IUnknown_iface;
    if (SUCCEEDED(job->resolve) && unk)
    {
        job->invoke = ((invoke_func)((void **)unk->lpVtbl)[3])( unk, NULL, NULL );
        IUnknown_Release( unk );
    }
    CoUninitialize();
    return 0;
}

static void pump_until( HANDLE thread )
{
    MSG msg;

    while (MsgWaitForMultipleObjects( 1, &thread, FALSE, 10000, QS_ALLINPUT ) == WAIT_OBJECT_0 + 1)
        while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
}

static void test_vector_changed_handler(void)
{
    struct handler object = {{(IUnknownVtbl *)&handler_vtbl}, 1};
    struct resolve_job job = {0};
    IAgileReference *ref = NULL;
    LARGE_INTEGER zero = {{0}};
    IUnknown *unk = NULL;
    IStream *stream;
    HANDLE thread;
    CLSID clsid;
    HRESULT hr;

    CoInitializeEx( NULL, COINIT_APARTMENTTHREADED );

    hr = CoGetPSClsid( &iid_vector_changed_handler, &clsid );
    ok( hr == S_OK, "CoGetPSClsid got hr %#lx.\n", hr );

    /* what C++/WinRT does with a non-agile handler: an in-process, table-strong marshal */
    hr = CreateStreamOnHGlobal( NULL, TRUE, &stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = CoMarshalInterface( stream, &iid_vector_changed_handler, &object.IUnknown_iface, MSHCTX_INPROC, NULL,
                             MSHLFLAGS_TABLESTRONG );
    ok( hr == S_OK, "CoMarshalInterface got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        IStream_Seek( stream, zero, STREAM_SEEK_SET, NULL );
        hr = CoReleaseMarshalData( stream );
        ok( hr == S_OK, "CoReleaseMarshalData got hr %#lx.\n", hr );
    }
    IStream_Release( stream );

    hr = RoGetAgileReference( AGILEREFERENCE_DEFAULT, &iid_vector_changed_handler, &object.IUnknown_iface, &ref );
    ok( hr == S_OK, "RoGetAgileReference got hr %#lx.\n", hr );
    if (hr != S_OK)
    {
        CoUninitialize();
        return;
    }

    /* the creating apartment gets the object itself */
    hr = IAgileReference_Resolve( ref, &iid_vector_changed_handler, (void **)&unk );
    ok( hr == S_OK && unk == &object.IUnknown_iface, "got hr %#lx, %p.\n", hr, unk );
    if (unk) IUnknown_Release( unk );

    /* the MTA gets a proxy, and a call runs on the creating thread */
    job.ref = ref;
    job.object = &object;
    thread = CreateThread( NULL, 0, mta_thread, &job, 0, NULL );
    pump_until( thread );
    WaitForSingleObject( thread, INFINITE );
    CloseHandle( thread );
    ok( job.resolve == S_OK, "Resolve in the MTA got hr %#lx.\n", job.resolve );
    ok( !job.same, "got the object itself in the MTA.\n" );
    ok( job.invoke == S_OK, "Invoke got hr %#lx.\n", job.invoke );
    ok( object.invokes == 1, "got %ld calls.\n", object.invokes );
    ok( object.invoked_on == GetCurrentThreadId(), "called on thread %#lx.\n", object.invoked_on );

    IAgileReference_Release( ref );
    CoUninitialize();
    ok( object.ref == 1, "got %ld references left.\n", object.ref );
}

START_TEST(marshal)
{
    test_vector_changed_handler();
}
