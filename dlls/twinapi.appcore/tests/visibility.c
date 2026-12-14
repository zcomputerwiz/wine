/*
 * AppVisibility tests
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

#define COBJMACROS
#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "objbase.h"
#include "shobjidl.h"

#include "wine/test.h"

/* twinapi.c defines the common GUIDs (initguid.h); these are this file's own */
static const GUID clsid_visibility = {0x7e5fe3d9,0x985f,0x4908,{0x91,0xf9,0xee,0x19,0xf9,0xfd,0x15,0x14}};
static const GUID iid_visibility = {0x2246ea2d,0xcaea,0x4444,{0xa3,0xc4,0x6d,0xe8,0x27,0xe4,0x43,0x13}};
static const GUID iid_visibility_events = {0x6584ce6b,0x7d82,0x49c2,{0x89,0xc9,0xc6,0xbc,0x02,0xba,0x8c,0x38}};

static LONG sink_refcount = 1;

static HRESULT WINAPI sink_QueryInterface( IAppVisibilityEvents *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &iid_visibility_events ))
    {
        IAppVisibilityEvents_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI sink_AddRef( IAppVisibilityEvents *iface )
{
    return InterlockedIncrement( &sink_refcount );
}

static ULONG WINAPI sink_Release( IAppVisibilityEvents *iface )
{
    return InterlockedDecrement( &sink_refcount );
}

static HRESULT WINAPI sink_AppVisibilityOnMonitorChanged( IAppVisibilityEvents *iface, HMONITOR monitor,
                                                          MONITOR_APP_VISIBILITY previous, MONITOR_APP_VISIBILITY current )
{
    return S_OK;
}

static HRESULT WINAPI sink_LauncherVisibilityChange( IAppVisibilityEvents *iface, BOOL visible )
{
    return S_OK;
}

static const IAppVisibilityEventsVtbl sink_vtbl =
{
    sink_QueryInterface,
    sink_AddRef,
    sink_Release,
    sink_AppVisibilityOnMonitorChanged,
    sink_LauncherVisibilityChange,
};

static IAppVisibilityEvents sink = { &sink_vtbl };

static BOOL CALLBACK check_monitor( HMONITOR monitor, HDC dc, RECT *rect, LPARAM param )
{
    IAppVisibility *visibility = (IAppVisibility *)param;
    MONITOR_APP_VISIBILITY mode = 0xdeadbeef;
    HRESULT hr;

    hr = IAppVisibility_GetAppVisibilityOnMonitor( visibility, monitor, &mode );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( mode == MAV_NO_APP_VISIBLE, "got mode %d.\n", mode );
    return TRUE;
}

static void test_AppVisibility(void)
{
    MONITOR_APP_VISIBILITY mode;
    IAppVisibility *visibility;
    DWORD cookie, cookie2;
    BOOL visible;
    HRESULT hr;

    hr = CoCreateInstance( &clsid_visibility, NULL, CLSCTX_INPROC_SERVER, &iid_visibility, (void **)&visibility );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr != S_OK) return;

    EnumDisplayMonitors( NULL, NULL, check_monitor, (LPARAM)visibility );

    mode = 0xdeadbeef;
    hr = IAppVisibility_GetAppVisibilityOnMonitor( visibility, NULL, &mode );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( mode == MAV_UNKNOWN, "got mode %d.\n", mode );
    mode = 0xdeadbeef;
    hr = IAppVisibility_GetAppVisibilityOnMonitor( visibility, (HMONITOR)0x1234, &mode );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( mode == MAV_UNKNOWN, "got mode %d.\n", mode );

    visible = 0xdeadbeef;
    hr = IAppVisibility_IsLauncherVisible( visibility, &visible );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( visible == FALSE, "got visible %d.\n", visible );

    cookie = 0xdeadbeef;
    hr = IAppVisibility_Advise( visibility, NULL, &cookie );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    ok( cookie == 0, "got cookie %lu.\n", cookie );
    hr = IAppVisibility_Unadvise( visibility, 12345 );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );

    cookie = cookie2 = 0;
    hr = IAppVisibility_Advise( visibility, &sink, &cookie );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( cookie != 0, "got cookie 0.\n" );
    ok( sink_refcount > 1, "sink not referenced.\n" );
    hr = IAppVisibility_Advise( visibility, &sink, &cookie2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( cookie2 != 0 && cookie2 != cookie, "got cookies %lu, %lu.\n", cookie, cookie2 );
    hr = IAppVisibility_Unadvise( visibility, cookie );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    hr = IAppVisibility_Unadvise( visibility, cookie );
    ok( hr == E_INVALIDARG, "got hr %#lx.\n", hr );
    hr = IAppVisibility_Unadvise( visibility, cookie2 );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    ok( sink_refcount == 1, "got sink refcount %ld.\n", sink_refcount );

    IAppVisibility_Release( visibility );
}

static DWORD WINAPI marshal_thread( void *arg )
{
    IStream *stream = arg;
    IAppVisibility *visibility;
    BOOL visible;
    HRESULT hr;

    CoInitializeEx( NULL, COINIT_MULTITHREADED );
    hr = CoGetInterfaceAndReleaseStream( stream, &iid_visibility, (void **)&visibility );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        visible = 0xdeadbeef;
        hr = IAppVisibility_IsLauncherVisible( visibility, &visible );
        ok( hr == S_OK, "got hr %#lx.\n", hr );
        ok( visible == FALSE, "got visible %d.\n", visible );
        IAppVisibility_Release( visibility );
    }
    CoUninitialize();
    return 0;
}

/* an STA client hands the object to another apartment */
static void test_marshal(void)
{
    IAppVisibility *visibility;
    IStream *stream;
    HANDLE thread;
    HRESULT hr;

    hr = CoCreateInstance( &clsid_visibility, NULL, CLSCTX_INPROC_SERVER, &iid_visibility, (void **)&visibility );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr != S_OK) return;

    hr = CoMarshalInterThreadInterfaceInStream( &iid_visibility, (IUnknown *)visibility, &stream );
    ok( hr == S_OK, "got hr %#lx.\n", hr );
    if (hr == S_OK)
    {
        thread = CreateThread( NULL, 0, marshal_thread, stream, 0, NULL );
        /* pump while waiting, in case the call comes back to this apartment */
        while (MsgWaitForMultipleObjects( 1, &thread, FALSE, 5000, QS_ALLINPUT ) == WAIT_OBJECT_0 + 1)
        {
            MSG msg;
            while (PeekMessageW( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageW( &msg );
        }
        ok( WaitForSingleObject( thread, 0 ) == WAIT_OBJECT_0, "thread did not finish.\n" );
        CloseHandle( thread );
    }
    IAppVisibility_Release( visibility );
}

START_TEST(visibility)
{
    CoInitializeEx( NULL, COINIT_APARTMENTTHREADED );
    test_AppVisibility();
    test_marshal();
    CoUninitialize();
}
