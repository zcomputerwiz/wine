/* WinRT GraphicsCaptureItem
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

#include "private.h"
#include "dwmapi.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(capture);

struct capture_item
{
    IGraphicsCaptureItem IGraphicsCaptureItem_iface;
    struct weak_reference_source weak_reference_source;
    IUnknown *marshal;
    HWND window;
    HMONITOR monitor;
    struct event_list closed_handlers;
    struct list watch_entry;    /* in watched_items while it has Closed handlers and its window is alive */
    BOOL watched;
    LONG closed;
};

/* Closed: Windows raises it within about 10 ms of the window's destruction, with or without a session (host probe).
 * One thread looks at the watched windows every 100 ms, and only while there is one. */
static SRWLOCK watch_lock = SRWLOCK_INIT;
static struct list watched_items = LIST_INIT( watched_items );
static HANDLE watch_event;
static BOOL watch_thread_started;

static inline struct capture_item *impl_from_IGraphicsCaptureItem( IGraphicsCaptureItem *iface )
{
    return CONTAINING_RECORD( iface, struct capture_item, IGraphicsCaptureItem_iface );
}

struct capture_item *capture_item_from_iface( IGraphicsCaptureItem *iface )
{
    return impl_from_IGraphicsCaptureItem( iface );
}

HWND capture_item_window( struct capture_item *item )
{
    return item->window;
}

HMONITOR capture_item_monitor( struct capture_item *item )
{
    return item->monitor;
}

/* the area a frame shows, in screen coordinates: the visible frame of a window, or the whole monitor */
BOOL capture_item_area( struct capture_item *item, RECT *rect )
{
    if (item->window)
    {
        if (!IsWindow( item->window )) return FALSE;
        if (FAILED(DwmGetWindowAttribute( item->window, DWMWA_EXTENDED_FRAME_BOUNDS, rect, sizeof(*rect) )) ||
            IsRectEmpty( rect ))
            return GetWindowRect( item->window, rect );
        return TRUE;
    }
    else
    {
        MONITORINFO info = {.cbSize = sizeof(info)};
        if (!GetMonitorInfoW( item->monitor, &info )) return FALSE;
        *rect = info.rcMonitor;
        return TRUE;
    }
}

static BOOL item_try_add_ref( struct capture_item *item )
{
    struct weak_reference_source *source = &item->weak_reference_source;
    IWeakReference *weak;
    IInspectable *strong = NULL;

    /* the weak reference resolves only while a strong reference is held */
    if (FAILED(IWeakReferenceSource_GetWeakReference( &source->IWeakReferenceSource_iface, &weak ))) return FALSE;
    IWeakReference_Resolve( weak, &IID_IInspectable, &strong );
    IWeakReference_Release( weak );
    return strong != NULL;
}

static DWORD WINAPI watch_thread( void *arg )
{
    SetThreadDescription( GetCurrentThread(), L"wine_graphicscapture_watch" );

    for (;;)
    {
        struct capture_item *item, *next, *gone[16];
        UINT count = 0, i;
        BOOL empty;

        AcquireSRWLockExclusive( &watch_lock );
        LIST_FOR_EACH_ENTRY_SAFE( item, next, &watched_items, struct capture_item, watch_entry )
        {
            if (count == ARRAY_SIZE(gone)) break;
            if (IsWindow( item->window )) continue;
            list_remove( &item->watch_entry );
            item->watched = FALSE;
            if (InterlockedExchange( &item->closed, 1 )) continue;
            if (item_try_add_ref( item )) gone[count++] = item;
        }
        empty = list_empty( &watched_items );
        ReleaseSRWLockExclusive( &watch_lock );

        for (i = 0; i < count; i++)
        {
            TRACE( "window %p of item %p is gone.\n", gone[i]->window, gone[i] );
            event_list_invoke( &gone[i]->closed_handlers, (IInspectable *)&gone[i]->IGraphicsCaptureItem_iface );
            IGraphicsCaptureItem_Release( &gone[i]->IGraphicsCaptureItem_iface );
        }

        WaitForSingleObject( watch_event, empty ? INFINITE : 100 );
    }
    return 0;
}

static void item_watch( struct capture_item *item )
{
    BOOL start = FALSE;

    if (!item->window) return;
    AcquireSRWLockExclusive( &watch_lock );
    if (!item->watched && !item->closed)
    {
        list_add_tail( &watched_items, &item->watch_entry );
        item->watched = TRUE;
        if (!watch_thread_started)
        {
            watch_event = CreateEventW( NULL, FALSE, FALSE, NULL );
            start = watch_thread_started = TRUE;
        }
    }
    ReleaseSRWLockExclusive( &watch_lock );

    if (start)
    {
        HANDLE thread = CreateThread( NULL, 0, watch_thread, NULL, 0, NULL );
        if (thread) CloseHandle( thread );
        else ERR( "failed to start the window watch thread.\n" );
    }
    else if (watch_event) SetEvent( watch_event );
}

static void item_unwatch( struct capture_item *item )
{
    AcquireSRWLockExclusive( &watch_lock );
    if (item->watched)
    {
        list_remove( &item->watch_entry );
        item->watched = FALSE;
    }
    ReleaseSRWLockExclusive( &watch_lock );
}

static HRESULT WINAPI item_QueryInterface( IGraphicsCaptureItem *iface, REFIID iid, void **out )
{
    struct capture_item *impl = impl_from_IGraphicsCaptureItem( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IGraphicsCaptureItem ))
    {
        *out = &impl->IGraphicsCaptureItem_iface;
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
    {
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IMarshal )) return IUnknown_QueryInterface( impl->marshal, iid, out );

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI item_AddRef( IGraphicsCaptureItem *iface )
{
    struct capture_item *impl = impl_from_IGraphicsCaptureItem( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_reference_source );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI item_Release( IGraphicsCaptureItem *iface )
{
    struct capture_item *impl = impl_from_IGraphicsCaptureItem( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        item_unwatch( impl );
        event_list_clear( &impl->closed_handlers );
        IUnknown_Release( impl->marshal );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI item_GetIids( IGraphicsCaptureItem *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IGraphicsCaptureItem;
    list[1] = IID_IWeakReferenceSource;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI item_GetRuntimeClassName( IGraphicsCaptureItem *iface, HSTRING *name )
{
    return create_hstring( RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem, name );
}

static HRESULT WINAPI item_GetTrustLevel( IGraphicsCaptureItem *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

/* a window's name is its current title; a monitor's is "Display n", n from its device name (host probe) */
static HRESULT WINAPI item_get_DisplayName( IGraphicsCaptureItem *iface, HSTRING *value )
{
    struct capture_item *impl = impl_from_IGraphicsCaptureItem( iface );
    WCHAR buffer[256];

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (impl->window)
    {
        if (!GetWindowTextW( impl->window, buffer, ARRAY_SIZE(buffer) )) buffer[0] = 0;
    }
    else
    {
        MONITORINFOEXW info = {.cbSize = sizeof(info)};
        const WCHAR *digits = L"1";

        if (GetMonitorInfoW( impl->monitor, (MONITORINFO *)&info ))
        {
            const WCHAR *p = info.szDevice + wcslen( info.szDevice );
            while (p > info.szDevice && p[-1] >= '0' && p[-1] <= '9') p--;
            if (*p) digits = p;
        }
        swprintf( buffer, ARRAY_SIZE(buffer), L"Display %s", digits );
    }
    return create_hstring( buffer, value );
}

static HRESULT WINAPI item_get_Size( IGraphicsCaptureItem *iface, SizeInt32 *value )
{
    struct capture_item *impl = impl_from_IGraphicsCaptureItem( iface );
    RECT rect;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    if (!capture_item_area( impl, &rect )) SetRectEmpty( &rect );
    value->Width = rect.right - rect.left;
    value->Height = rect.bottom - rect.top;
    return S_OK;
}

static HRESULT WINAPI item_add_Closed( IGraphicsCaptureItem *iface, ITypedEventHandler_GraphicsCaptureItem_IInspectable *handler,
                                       EventRegistrationToken *token )
{
    struct capture_item *impl = impl_from_IGraphicsCaptureItem( iface );
    HRESULT hr;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (FAILED(hr = event_list_add( &impl->closed_handlers, (IUnknown *)handler, token ))) return hr;
    item_watch( impl );
    return S_OK;
}

static HRESULT WINAPI item_remove_Closed( IGraphicsCaptureItem *iface, EventRegistrationToken token )
{
    struct capture_item *impl = impl_from_IGraphicsCaptureItem( iface );

    TRACE( "iface %p, token %#I64x.\n", iface, token.value );

    event_list_remove( &impl->closed_handlers, token );
    if (event_list_empty( &impl->closed_handlers )) item_unwatch( impl );
    return S_OK;
}

static const struct IGraphicsCaptureItemVtbl item_vtbl =
{
    item_QueryInterface,
    item_AddRef,
    item_Release,
    /* IInspectable methods */
    item_GetIids,
    item_GetRuntimeClassName,
    item_GetTrustLevel,
    /* IGraphicsCaptureItem methods */
    item_get_DisplayName,
    item_get_Size,
    item_add_Closed,
    item_remove_Closed,
};

static HRESULT create_item( HWND window, HMONITOR monitor, REFIID iid, void **out )
{
    struct capture_item *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IGraphicsCaptureItem_iface.lpVtbl = &item_vtbl;
    impl->window = window;
    impl->monitor = monitor;
    event_list_init( &impl->closed_handlers );
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IGraphicsCaptureItem_iface )) ||
        FAILED(hr = CoCreateFreeThreadedMarshaler( (IUnknown *)&impl->IGraphicsCaptureItem_iface, &impl->marshal )))
    {
        free( impl );
        return hr;
    }

    hr = IGraphicsCaptureItem_QueryInterface( &impl->IGraphicsCaptureItem_iface, iid, out );
    IGraphicsCaptureItem_Release( &impl->IGraphicsCaptureItem_iface );
    TRACE( "created item %p for window %p monitor %p, hr %#lx.\n", impl, window, monitor, hr );
    return hr;
}

struct item_factory
{
    IActivationFactory IActivationFactory_iface;
    IGraphicsCaptureItemInterop IGraphicsCaptureItemInterop_iface;
};

static inline struct item_factory *item_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct item_factory, IActivationFactory_iface );
}

static HRESULT WINAPI item_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct item_factory *impl = item_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IGraphicsCaptureItemInterop ))
        *out = &impl->IGraphicsCaptureItemInterop_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

DEFINE_STATIC_FACTORY_IINSPECTABLE( item_factory, struct item_factory, RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem )

static const struct IActivationFactoryVtbl item_factory_vtbl =
{
    item_factory_QueryInterface,
    item_factory_AddRef,
    item_factory_Release,
    /* IInspectable methods */
    item_factory_GetIids,
    item_factory_GetRuntimeClassName,
    item_factory_GetTrustLevel,
    /* IActivationFactory methods */
    item_factory_ActivateInstance,
};

static inline struct item_factory *impl_from_IGraphicsCaptureItemInterop( IGraphicsCaptureItemInterop *iface )
{
    return CONTAINING_RECORD( iface, struct item_factory, IGraphicsCaptureItemInterop_iface );
}

static HRESULT WINAPI item_interop_QueryInterface( IGraphicsCaptureItemInterop *iface, REFIID iid, void **out )
{
    struct item_factory *impl = impl_from_IGraphicsCaptureItemInterop( iface );
    return IActivationFactory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI item_interop_AddRef( IGraphicsCaptureItemInterop *iface )
{
    return 2;
}

static ULONG WINAPI item_interop_Release( IGraphicsCaptureItemInterop *iface )
{
    return 1;
}

/* Windows takes a visible top-level window (the desktop window too; tool, owned and minimized ones as well) and
 * rejects a child, a hidden window or a bad handle with E_INVALIDARG (host probes) */
static HRESULT WINAPI item_interop_CreateForWindow( IGraphicsCaptureItemInterop *iface, HWND window, REFIID iid, void **out )
{
    TRACE( "iface %p, window %p, iid %s, out %p.\n", iface, window, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!window || !IsWindow( window )) return E_INVALIDARG;
    if (window != GetDesktopWindow())
    {
        if (GetWindowLongW( window, GWL_STYLE ) & WS_CHILD) return E_INVALIDARG;
        if (!IsWindowVisible( window )) return E_INVALIDARG;
    }
    return create_item( window, NULL, iid, out );
}

/* NULL is the primary monitor (host probe: S_OK) */
static HRESULT WINAPI item_interop_CreateForMonitor( IGraphicsCaptureItemInterop *iface, HMONITOR monitor, REFIID iid, void **out )
{
    MONITORINFO info = {.cbSize = sizeof(info)};

    TRACE( "iface %p, monitor %p, iid %s, out %p.\n", iface, monitor, debugstr_guid( iid ), out );

    if (!out) return E_POINTER;
    *out = NULL;
    if (!monitor) monitor = MonitorFromPoint( (POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY );
    if (!GetMonitorInfoW( monitor, &info )) return E_INVALIDARG;
    return create_item( NULL, monitor, iid, out );
}

static const struct IGraphicsCaptureItemInteropVtbl item_interop_vtbl =
{
    item_interop_QueryInterface,
    item_interop_AddRef,
    item_interop_Release,
    /* IGraphicsCaptureItemInterop methods */
    item_interop_CreateForWindow,
    item_interop_CreateForMonitor,
};

static struct item_factory item_statics =
{
    {&item_factory_vtbl},
    {&item_interop_vtbl},
};

IActivationFactory *item_factory = &item_statics.IActivationFactory_iface;
