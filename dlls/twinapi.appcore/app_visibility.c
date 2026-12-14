/*
 * AppVisibility: whether full-screen applications or the launcher are visible (WineExplorer UWP compatibility)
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

/* Like Windows 10 and later, which have no full-screen (immersive) applications or launcher: every monitor reports
 * MAV_NO_APP_VISIBLE, the launcher is never visible, and sinks are kept but never called. An invalid monitor fails with
 * E_INVALIDARG and MAV_UNKNOWN, as do Advise without a sink and Unadvise of an unknown cookie (Windows 11). */

#include <stdarg.h>
#include <stdlib.h>

#define COBJMACROS
#include "windef.h"
#include "winbase.h"
#include "winuser.h"
#include "objbase.h"
#include "shobjidl.h"

#include "wine/debug.h"
#include "wine/list.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

struct sink
{
    struct list entry;
    DWORD cookie;
    IAppVisibilityEvents *events;
};

struct visibility
{
    IAppVisibility IAppVisibility_iface;
    LONG refcount;
    IUnknown *marshal;
    CRITICAL_SECTION cs;
    struct list sinks;
    DWORD next_cookie;
};

static inline struct visibility *impl_from_IAppVisibility( IAppVisibility *iface )
{
    return CONTAINING_RECORD( iface, struct visibility, IAppVisibility_iface );
}

static HRESULT WINAPI visibility_QueryInterface( IAppVisibility *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IAppVisibility ))
    {
        IAppVisibility_AddRef( (*out = iface) );
        return S_OK;
    }
    /* thread-safe, and the interfaces have no proxy: any apartment calls it directly (free-threaded marshaler) */
    if (IsEqualGUID( iid, &IID_IMarshal ))
        return IUnknown_QueryInterface( impl_from_IAppVisibility( iface )->marshal, iid, out );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI visibility_AddRef( IAppVisibility *iface )
{
    struct visibility *impl = impl_from_IAppVisibility( iface );
    ULONG ref = InterlockedIncrement( &impl->refcount );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI visibility_Release( IAppVisibility *iface )
{
    struct visibility *impl = impl_from_IAppVisibility( iface );
    ULONG ref = InterlockedDecrement( &impl->refcount );
    struct sink *sink, *next;

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        LIST_FOR_EACH_ENTRY_SAFE( sink, next, &impl->sinks, struct sink, entry )
        {
            IAppVisibilityEvents_Release( sink->events );
            free( sink );
        }
        if (impl->marshal) IUnknown_Release( impl->marshal );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI visibility_GetAppVisibilityOnMonitor( IAppVisibility *iface, HMONITOR monitor, MONITOR_APP_VISIBILITY *mode )
{
    MONITORINFO info = {.cbSize = sizeof(info)};

    TRACE( "iface %p, monitor %p, mode %p.\n", iface, monitor, mode );

    if (!mode) return E_INVALIDARG;
    if (!monitor || !GetMonitorInfoW( monitor, &info ))
    {
        *mode = MAV_UNKNOWN;
        return E_INVALIDARG;
    }
    *mode = MAV_NO_APP_VISIBLE;
    return S_OK;
}

static HRESULT WINAPI visibility_IsLauncherVisible( IAppVisibility *iface, BOOL *visible )
{
    TRACE( "iface %p, visible %p.\n", iface, visible );

    if (!visible) return E_INVALIDARG;
    *visible = FALSE;
    return S_OK;
}

static HRESULT WINAPI visibility_Advise( IAppVisibility *iface, IAppVisibilityEvents *events, DWORD *cookie )
{
    struct visibility *impl = impl_from_IAppVisibility( iface );
    struct sink *sink;

    TRACE( "iface %p, events %p, cookie %p.\n", iface, events, cookie );

    if (!cookie) return E_INVALIDARG;
    *cookie = 0;
    if (!events) return E_INVALIDARG;
    if (!(sink = calloc( 1, sizeof(*sink) ))) return E_OUTOFMEMORY;
    IAppVisibilityEvents_AddRef( (sink->events = events) );

    EnterCriticalSection( &impl->cs );
    sink->cookie = *cookie = ++impl->next_cookie;
    list_add_tail( &impl->sinks, &sink->entry );
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI visibility_Unadvise( IAppVisibility *iface, DWORD cookie )
{
    struct visibility *impl = impl_from_IAppVisibility( iface );
    struct sink *sink, *found = NULL;

    TRACE( "iface %p, cookie %lu.\n", iface, cookie );

    EnterCriticalSection( &impl->cs );
    LIST_FOR_EACH_ENTRY( sink, &impl->sinks, struct sink, entry )
    {
        if (sink->cookie != cookie) continue;
        list_remove( &sink->entry );
        found = sink;
        break;
    }
    LeaveCriticalSection( &impl->cs );

    if (!found) return E_INVALIDARG;
    IAppVisibilityEvents_Release( found->events );
    free( found );
    return S_OK;
}

static const IAppVisibilityVtbl visibility_vtbl =
{
    visibility_QueryInterface,
    visibility_AddRef,
    visibility_Release,
    visibility_GetAppVisibilityOnMonitor,
    visibility_IsLauncherVisible,
    visibility_Advise,
    visibility_Unadvise,
};

static HRESULT WINAPI factory_QueryInterface( IClassFactory *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IClassFactory ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IClassFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IClassFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_CreateInstance( IClassFactory *iface, IUnknown *outer, REFIID iid, void **out )
{
    struct visibility *impl;
    HRESULT hr;

    TRACE( "iface %p, outer %p, iid %s, out %p.\n", iface, outer, debugstr_guid( iid ), out );

    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppVisibility_iface.lpVtbl = &visibility_vtbl;
    impl->refcount = 1;
    list_init( &impl->sinks );
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": visibility.cs");
    if (FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->IAppVisibility_iface, &impl->marshal )))
    {
        IAppVisibility_Release( &impl->IAppVisibility_iface );
        return hr;
    }

    hr = IAppVisibility_QueryInterface( &impl->IAppVisibility_iface, iid, out );
    IAppVisibility_Release( &impl->IAppVisibility_iface );
    return hr;
}

static HRESULT WINAPI factory_LockServer( IClassFactory *iface, BOOL lock )
{
    return S_OK;
}

static const IClassFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_CreateInstance,
    factory_LockServer,
};

static IClassFactory visibility_factory = { &factory_vtbl };

HRESULT app_visibility_get_class_object( REFCLSID clsid, REFIID iid, void **out )
{
    if (!IsEqualGUID( clsid, &CLSID_AppVisibility )) return CLASS_E_CLASSNOTAVAILABLE;
    return IClassFactory_QueryInterface( &visibility_factory, iid, out );
}
