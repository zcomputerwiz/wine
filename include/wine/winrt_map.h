/*
 * Shared WinRT HSTRING -> IInspectable map, view, pair, and iterator implementations
 * (IMap<HSTRING, T>, IMapView<HSTRING, T>, IKeyValuePair<HSTRING, T>, IIterable, IIterator),
 * plus optional thread-safe observable wrapper (WINRT_MAP_MULTI_THREADED).
 *
 * Copyright 2025 Rémi Bernon for CodeWeavers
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

#ifndef __WINE_WINE_WINRT_MAP_H
#define __WINE_WINE_WINRT_MAP_H

/*
 * Include after windows.foundation.h with COBJMACROS and WIDL_using_Windows_Foundation(_Collections) defined,
 * and after wine/debug.h with a default debug channel.
 * Define WINRT_MAP_MULTI_THREADED before including to also emit the SRWLOCK-protected observable map wrapper.
 */

#ifdef WINRT_MAP_MULTI_THREADED
#include "wine/list.h"
#endif

struct winrt_map_iids
{
    const GUID *map;
    const GUID *view;
    const GUID *iterable;
    const GUID *iterator;
    const GUID *pair;
};

struct winrt_map_entry
{
    HSTRING key;
    IInspectable *value;
};

static HRESULT winrt_map_entry_init( HSTRING key, IInspectable *value, struct winrt_map_entry *entry )
{
    HRESULT hr;
    if (FAILED(hr = WindowsDuplicateString( key, &entry->key ))) return hr;
    /* a NULL value is legal */
    if ((entry->value = value)) IInspectable_AddRef( value );
    return S_OK;
}

static void winrt_map_entry_copy( struct winrt_map_entry *dst, const struct winrt_map_entry *src )
{
    /* key has been duplicated already and further duplication cannot fail */
    WindowsDuplicateString( src->key, &dst->key );
    if ((dst->value = src->value)) IInspectable_AddRef( dst->value );
}

static void winrt_map_entry_clear( struct winrt_map_entry *entry )
{
    WindowsDeleteString( entry->key );
    entry->key = NULL;
    if (entry->value) IInspectable_Release( entry->value );
    entry->value = NULL;
}

/* returns the first entry which is not less than key, or entries + size if there's none. */
static struct winrt_map_entry *winrt_map_entries_lower_bound( struct winrt_map_entry *entries, UINT32 size,
                                                              HSTRING key, int *ret )
{
    struct winrt_map_entry *begin = entries, *end = begin + size, *mid;
    int order = -1;

    while (begin < end)
    {
        mid = begin + (end - begin) / 2;
        WindowsCompareStringOrdinal( mid->key, key, &order );
        if (order < 0) begin = mid + 1;
        else if (order > 0) end = mid;
        else begin = end = mid;
    }

    *ret = order;
    return begin;
}

struct winrt_map_pair
{
    IKeyValuePair_HSTRING_IInspectable IKeyValuePair_HSTRING_IInspectable_iface;
    const GUID *iid;
    LONG ref;

    struct winrt_map_entry entry;
};

static inline struct winrt_map_pair *winrt_map_pair_from_iface( IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map_pair, IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI winrt_map_pair_QueryInterface( IKeyValuePair_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_map_pair *impl = winrt_map_pair_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->iid ))
    {
        IInspectable_AddRef( (*out = &impl->IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_map_pair_AddRef( IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct winrt_map_pair *impl = winrt_map_pair_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_map_pair_Release( IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct winrt_map_pair *impl = winrt_map_pair_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        winrt_map_entry_clear( &impl->entry );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_map_pair_GetIids( IKeyValuePair_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_pair_GetRuntimeClassName( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_pair_GetTrustLevel( IKeyValuePair_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_pair_get_Key( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *value )
{
    struct winrt_map_pair *impl = winrt_map_pair_from_iface( iface );
    TRACE( "iface %p, value %p\n", iface, value );
    return WindowsDuplicateString( impl->entry.key, value );
}

static HRESULT WINAPI winrt_map_pair_get_Value( IKeyValuePair_HSTRING_IInspectable *iface, IInspectable **value )
{
    struct winrt_map_pair *impl = winrt_map_pair_from_iface( iface );
    TRACE( "iface %p, value %p\n", iface, value );
    if ((*value = impl->entry.value)) IInspectable_AddRef( *value );
    return S_OK;
}

static const IKeyValuePair_HSTRING_IInspectableVtbl winrt_map_pair_vtbl =
{
    winrt_map_pair_QueryInterface,
    winrt_map_pair_AddRef,
    winrt_map_pair_Release,
    winrt_map_pair_GetIids,
    winrt_map_pair_GetRuntimeClassName,
    winrt_map_pair_GetTrustLevel,
    winrt_map_pair_get_Key,
    winrt_map_pair_get_Value,
};

static HRESULT winrt_map_pair_create( const GUID *iid, struct winrt_map_entry *entry,
                                      IKeyValuePair_HSTRING_IInspectable **out )
{
    struct winrt_map_pair *pair;

    if (!(pair = calloc( 1, sizeof(*pair) ))) return E_OUTOFMEMORY;
    pair->IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &winrt_map_pair_vtbl;
    pair->iid = iid;
    pair->ref = 1;
    winrt_map_entry_copy( &pair->entry, entry );

    *out = &pair->IKeyValuePair_HSTRING_IInspectable_iface;
    return S_OK;
}

struct winrt_map
{
    IInspectable IInspectable_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    IInspectable *IInspectable_outer;
    struct winrt_map_iids iids;
    LONG ref;

    LONG64 serial;
    UINT32 size;
    UINT32 capacity;
    struct winrt_map_entry *entries;
};

struct winrt_map_view
{
    IMapView_HSTRING_IInspectable IMapView_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    LONG ref;

    struct winrt_map *map;
    LONG64 serial;
    UINT32 size;
    struct winrt_map_entry entries[1];
};

struct winrt_map_iterator
{
    IIterator_IKeyValuePair_HSTRING_IInspectable IIterator_IKeyValuePair_HSTRING_IInspectable_iface;
    LONG ref;

    struct winrt_map_view *view;
    UINT32 index;
};

static HRESULT winrt_map_view_check_serial( struct winrt_map_view *view )
{
    return ReadNoFence64( &view->map->serial ) == view->serial ? S_OK : E_CHANGED_STATE;
}

static inline struct winrt_map_iterator *winrt_map_iterator_from_iface(
        IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map_iterator, IIterator_IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI winrt_map_iterator_QueryInterface( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                         REFIID iid, void **out )
{
    struct winrt_map_iterator *impl = winrt_map_iterator_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->view->map->iids.iterator ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_map_iterator_AddRef( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct winrt_map_iterator *impl = winrt_map_iterator_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_map_iterator_Release( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct winrt_map_iterator *impl = winrt_map_iterator_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMapView_HSTRING_IInspectable_Release( &impl->view->IMapView_HSTRING_IInspectable_iface );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_map_iterator_GetIids( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                  ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_iterator_GetRuntimeClassName( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                              HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_iterator_GetTrustLevel( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                        TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_iterator_get_Current( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                      IKeyValuePair_HSTRING_IInspectable **value )
{
    struct winrt_map_iterator *impl = winrt_map_iterator_from_iface( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = winrt_map_view_check_serial( impl->view ))) return hr;
    if (impl->index >= impl->view->size) return E_BOUNDS;
    return winrt_map_pair_create( impl->view->map->iids.pair, impl->view->entries + impl->index, value );
}

static HRESULT WINAPI winrt_map_iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                         boolean *value )
{
    struct winrt_map_iterator *impl = winrt_map_iterator_from_iface( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->index < impl->view->size;
    return S_OK;
}

static HRESULT WINAPI winrt_map_iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                   boolean *value )
{
    struct winrt_map_iterator *impl = winrt_map_iterator_from_iface( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = winrt_map_view_check_serial( impl->view ))) return hr;
    if (impl->index < impl->view->size) impl->index++;
    return IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iface, value );
}

static HRESULT WINAPI winrt_map_iterator_GetMany( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                                  UINT32 items_size, IKeyValuePair_HSTRING_IInspectable **items,
                                                  UINT *count )
{
    struct winrt_map_iterator *impl = winrt_map_iterator_from_iface( iface );
    UINT32 len, i;
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, count %p\n", iface, items_size, items, count );

    *count = 0;
    if (FAILED(hr = winrt_map_view_check_serial( impl->view ))) return hr;
    if (impl->index > impl->view->size) return E_BOUNDS;
    /* the items written, at most items_size; the iterator moves past them */
    len = min( impl->view->size - impl->index, items_size );
    for (i = 0; i < len; ++i)
    {
        if (FAILED(hr = winrt_map_pair_create( impl->view->map->iids.pair,
                                               impl->view->entries + impl->index + i, items + i )))
        {
            while (i) IKeyValuePair_HSTRING_IInspectable_Release( items[--i] );
            return hr;
        }
    }
    impl->index += len;
    *count = len;
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_IInspectableVtbl winrt_map_iterator_vtbl =
{
    winrt_map_iterator_QueryInterface,
    winrt_map_iterator_AddRef,
    winrt_map_iterator_Release,
    winrt_map_iterator_GetIids,
    winrt_map_iterator_GetRuntimeClassName,
    winrt_map_iterator_GetTrustLevel,
    winrt_map_iterator_get_Current,
    winrt_map_iterator_get_HasCurrent,
    winrt_map_iterator_MoveNext,
    winrt_map_iterator_GetMany,
};

static inline struct winrt_map_view *winrt_map_view_from_iface( IMapView_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map_view, IMapView_HSTRING_IInspectable_iface );
}

static inline struct winrt_map_view *winrt_map_view_from_iterable(
        IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map_view, IIterable_IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI winrt_map_view_QueryInterface( IMapView_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_map_view *impl = winrt_map_view_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->map->iids.view ))
    {
        IInspectable_AddRef( (*out = &impl->IMapView_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->map->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_map_view_AddRef( IMapView_HSTRING_IInspectable *iface )
{
    struct winrt_map_view *impl = winrt_map_view_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_map_view_Release( IMapView_HSTRING_IInspectable *iface )
{
    struct winrt_map_view *impl = winrt_map_view_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_HSTRING_IInspectable_Release( &impl->map->IMap_HSTRING_IInspectable_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI winrt_map_view_GetIids( IMapView_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_view_GetRuntimeClassName( IMapView_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_view_GetTrustLevel( IMapView_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_view_Lookup( IMapView_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct winrt_map_view *impl = winrt_map_view_from_iface( iface );
    struct winrt_map_entry *entry;
    HRESULT hr;
    int order;

    TRACE( "iface %p, key %s, value %p\n", iface, debugstr_hstring( key ), value );

    if (FAILED(hr = winrt_map_view_check_serial( impl ))) return hr;
    if (!(entry = winrt_map_entries_lower_bound( impl->entries, impl->size, key, &order )) || order) return E_BOUNDS;
    if ((*value = entry->value)) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI winrt_map_view_get_Size( IMapView_HSTRING_IInspectable *iface, UINT32 *value )
{
    struct winrt_map_view *impl = winrt_map_view_from_iface( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = winrt_map_view_check_serial( impl ))) return hr;
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI winrt_map_view_HasKey( IMapView_HSTRING_IInspectable *iface, HSTRING key, boolean *found )
{
    struct winrt_map_view *impl = winrt_map_view_from_iface( iface );
    HRESULT hr;
    int order;

    TRACE( "iface %p, key %s, found %p\n", iface, debugstr_hstring( key ), found );

    if (FAILED(hr = winrt_map_view_check_serial( impl ))) return hr;
    winrt_map_entries_lower_bound( impl->entries, impl->size, key, &order );
    *found = !order;
    return S_OK;
}

static HRESULT winrt_map_view_create( struct winrt_map *map, UINT first, UINT count,
                                      IMapView_HSTRING_IInspectable **out );

static HRESULT WINAPI winrt_map_view_Split( IMapView_HSTRING_IInspectable *iface,
                                            IMapView_HSTRING_IInspectable **first,
                                            IMapView_HSTRING_IInspectable **second )
{
    struct winrt_map_view *impl = winrt_map_view_from_iface( iface );
    HRESULT hr;

    TRACE( "iface %p, first %p, second %p\n", iface, first, second );

    *first = *second = NULL;
    if (FAILED(hr = winrt_map_view_check_serial( impl ))) return hr;
    if (FAILED(hr = winrt_map_view_create( impl->map, 0, impl->size / 2, first ))) return hr;
    if (FAILED(hr = winrt_map_view_create( impl->map, impl->size / 2, impl->size - impl->size / 2, second )))
    {
        IMapView_HSTRING_IInspectable_Release( *first );
        *first = NULL;
    }

    return hr;
}

static const struct IMapView_HSTRING_IInspectableVtbl winrt_map_view_vtbl =
{
    winrt_map_view_QueryInterface,
    winrt_map_view_AddRef,
    winrt_map_view_Release,
    winrt_map_view_GetIids,
    winrt_map_view_GetRuntimeClassName,
    winrt_map_view_GetTrustLevel,
    winrt_map_view_Lookup,
    winrt_map_view_get_Size,
    winrt_map_view_HasKey,
    winrt_map_view_Split,
};

static HRESULT WINAPI winrt_map_iterable_view_QueryInterface( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                              REFIID iid, void **out )
{
    struct winrt_map_view *impl = winrt_map_view_from_iterable( iface );
    return IMapView_HSTRING_IInspectable_QueryInterface( &impl->IMapView_HSTRING_IInspectable_iface, iid, out );
}

static ULONG WINAPI winrt_map_iterable_view_AddRef( IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct winrt_map_view *impl = winrt_map_view_from_iterable( iface );
    return IMapView_HSTRING_IInspectable_AddRef( &impl->IMapView_HSTRING_IInspectable_iface );
}

static ULONG WINAPI winrt_map_iterable_view_Release( IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct winrt_map_view *impl = winrt_map_view_from_iterable( iface );
    return IMapView_HSTRING_IInspectable_Release( &impl->IMapView_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI winrt_map_iterable_view_GetIids( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                       ULONG *iid_count, IID **iids )
{
    struct winrt_map_view *impl = winrt_map_view_from_iterable( iface );
    return IMapView_HSTRING_IInspectable_GetIids( &impl->IMapView_HSTRING_IInspectable_iface, iid_count, iids );
}

static HRESULT WINAPI winrt_map_iterable_view_GetRuntimeClassName( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                                   HSTRING *class_name )
{
    struct winrt_map_view *impl = winrt_map_view_from_iterable( iface );
    return IMapView_HSTRING_IInspectable_GetRuntimeClassName( &impl->IMapView_HSTRING_IInspectable_iface, class_name );
}

static HRESULT WINAPI winrt_map_iterable_view_GetTrustLevel( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                             TrustLevel *trust_level )
{
    struct winrt_map_view *impl = winrt_map_view_from_iterable( iface );
    return IMapView_HSTRING_IInspectable_GetTrustLevel( &impl->IMapView_HSTRING_IInspectable_iface, trust_level );
}

static HRESULT WINAPI winrt_map_iterable_view_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                     IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct winrt_map_view *impl = winrt_map_view_from_iterable( iface );
    struct winrt_map_iterator *iter;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = winrt_map_view_check_serial( impl ))) return hr;

    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &winrt_map_iterator_vtbl;
    iter->ref = 1;

    IIterable_IKeyValuePair_HSTRING_IInspectable_AddRef( &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface );
    iter->view = impl;

    *value = &iter->IIterator_IKeyValuePair_HSTRING_IInspectable_iface;
    return S_OK;
}

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl winrt_map_iterable_view_vtbl =
{
    winrt_map_iterable_view_QueryInterface,
    winrt_map_iterable_view_AddRef,
    winrt_map_iterable_view_Release,
    winrt_map_iterable_view_GetIids,
    winrt_map_iterable_view_GetRuntimeClassName,
    winrt_map_iterable_view_GetTrustLevel,
    winrt_map_iterable_view_First,
};

static HRESULT winrt_map_view_create( struct winrt_map *map, UINT first, UINT count,
                                      IMapView_HSTRING_IInspectable **out )
{
    struct winrt_map_view *view;
    UINT32 i;

    if (!(view = calloc( 1, offsetof( struct winrt_map_view, entries[count] ) ))) return E_OUTOFMEMORY;
    view->IMapView_HSTRING_IInspectable_iface.lpVtbl = &winrt_map_view_vtbl;
    view->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &winrt_map_iterable_view_vtbl;
    view->ref = 1;

    IMap_HSTRING_IInspectable_AddRef( &map->IMap_HSTRING_IInspectable_iface );
    view->map = map;
    view->serial = map->serial;

    for (i = 0; i < count; ++i) winrt_map_entry_copy( view->entries + view->size++, map->entries + first + i );

    *out = &view->IMapView_HSTRING_IInspectable_iface;
    return S_OK;
}

static inline struct winrt_map *winrt_map_from_inner( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map, IInspectable_iface );
}

static inline struct winrt_map *winrt_map_from_map( IMap_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map, IMap_HSTRING_IInspectable_iface );
}

static inline struct winrt_map *winrt_map_from_iterable( IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map, IIterable_IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI winrt_map_inner_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_map *impl = winrt_map_from_inner( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ))
    {
        IInspectable_AddRef( (*out = &impl->IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.map ))
    {
        IInspectable_AddRef( (*out = &impl->IMap_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_map_inner_AddRef( IInspectable *iface )
{
    struct winrt_map *impl = winrt_map_from_inner( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_map_inner_Release( IInspectable *iface )
{
    struct winrt_map *impl = winrt_map_from_inner( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_HSTRING_IInspectable_Clear( &impl->IMap_HSTRING_IInspectable_iface );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_map_inner_GetIids( IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_inner_GetRuntimeClassName( IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_inner_GetTrustLevel( IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static const IInspectableVtbl winrt_map_inner_vtbl =
{
    winrt_map_inner_QueryInterface,
    winrt_map_inner_AddRef,
    winrt_map_inner_Release,
    winrt_map_inner_GetIids,
    winrt_map_inner_GetRuntimeClassName,
    winrt_map_inner_GetTrustLevel,
};

static HRESULT WINAPI winrt_map_QueryInterface( IMap_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    return IInspectable_QueryInterface( winrt_map_from_map( iface )->IInspectable_outer, iid, out );
}

static ULONG WINAPI winrt_map_AddRef( IMap_HSTRING_IInspectable *iface )
{
    return IInspectable_AddRef( winrt_map_from_map( iface )->IInspectable_outer );
}

static ULONG WINAPI winrt_map_Release( IMap_HSTRING_IInspectable *iface )
{
    return IInspectable_Release( winrt_map_from_map( iface )->IInspectable_outer );
}

static HRESULT WINAPI winrt_map_GetIids( IMap_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    return IInspectable_GetIids( winrt_map_from_map( iface )->IInspectable_outer, iid_count, iids );
}

static HRESULT WINAPI winrt_map_GetRuntimeClassName( IMap_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    return IInspectable_GetRuntimeClassName( winrt_map_from_map( iface )->IInspectable_outer, class_name );
}

static HRESULT WINAPI winrt_map_GetTrustLevel( IMap_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    return IInspectable_GetTrustLevel( winrt_map_from_map( iface )->IInspectable_outer, trust_level );
}

static HRESULT WINAPI winrt_map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct winrt_map *impl = winrt_map_from_map( iface );
    struct winrt_map_entry *entry;
    int order;

    TRACE( "iface %p, key %s, value %p\n", iface, debugstr_hstring( key ), value );

    if (!(entry = winrt_map_entries_lower_bound( impl->entries, impl->size, key, &order )) || order) return E_BOUNDS;
    if ((*value = entry->value)) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI winrt_map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct winrt_map *impl = winrt_map_from_map( iface );
    TRACE( "iface %p, size %p\n", iface, size );
    *size = impl->size;
    return S_OK;
}

static HRESULT WINAPI winrt_map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *exists )
{
    struct winrt_map *impl = winrt_map_from_map( iface );
    int order;

    TRACE( "iface %p, key %s, exists %p\n", iface, debugstr_hstring( key ), exists );

    winrt_map_entries_lower_bound( impl->entries, impl->size, key, &order );
    *exists = !order;
    return S_OK;
}

static HRESULT WINAPI winrt_map_GetView( IMap_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **value )
{
    struct winrt_map *impl = winrt_map_from_map( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return winrt_map_view_create( impl, 0, impl->size, value );
}

/* The changes below hand the entries they take out back to the caller, which clears them once the map is consistent
 * again and no lock is held: a value's destructor may use the map (B190). */
static HRESULT winrt_map_insert_entry( struct winrt_map *impl, HSTRING key, IInspectable *value,
                                       boolean *replaced, struct winrt_map_entry *old )
{
    struct winrt_map_entry *tmp = impl->entries, *entry, copy;
    HRESULT hr;
    int order;

    old->key = NULL;
    old->value = NULL;
    if (impl->size == impl->capacity)
    {
        impl->capacity = max( 32, impl->capacity * 3 / 2 );
        if (!(impl->entries = realloc( impl->entries, impl->capacity * sizeof(*impl->entries) )))
        {
            impl->entries = tmp;
            return E_OUTOFMEMORY;
        }
    }

    if (!(entry = winrt_map_entries_lower_bound( impl->entries, impl->size, key, &order ))) return E_OUTOFMEMORY;
    if (FAILED(hr = winrt_map_entry_init( key, value, &copy ))) return hr;

    if ((*replaced = !order)) *old = *entry;
    else memmove( entry + 1, entry, (impl->entries + impl->size++ - entry) * sizeof(*impl->entries) );
    *entry = copy;

    InterlockedIncrement64( &impl->serial );
    return S_OK;
}

static HRESULT winrt_map_remove_entry( struct winrt_map *impl, HSTRING key, struct winrt_map_entry *old )
{
    struct winrt_map_entry *entry;
    int order;

    old->key = NULL;
    old->value = NULL;
    if (!(entry = winrt_map_entries_lower_bound( impl->entries, impl->size, key, &order )) || order) return E_BOUNDS;
    *old = *entry;
    memmove( entry, entry + 1, (impl->entries + --impl->size - entry) * sizeof(*impl->entries) );

    InterlockedIncrement64( &impl->serial );
    return S_OK;
}

static void winrt_map_take_entries( struct winrt_map *impl, struct winrt_map_entry **entries, UINT32 *size )
{
    *entries = impl->entries;
    *size = impl->size;
    impl->entries = NULL;
    impl->capacity = 0;
    impl->size = 0;
    InterlockedIncrement64( &impl->serial );
}

static void winrt_map_entries_free( struct winrt_map_entry *entries, UINT32 size )
{
    while (size) winrt_map_entry_clear( entries + --size );
    free( entries );
}

static HRESULT WINAPI winrt_map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value,
                                        boolean *replaced )
{
    struct winrt_map *impl = winrt_map_from_map( iface );
    struct winrt_map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %p, value %p, replaced %p\n", iface, key, value, replaced );

    hr = winrt_map_insert_entry( impl, key, value, replaced, &old );
    winrt_map_entry_clear( &old );
    return hr;
}

static HRESULT WINAPI winrt_map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct winrt_map *impl = winrt_map_from_map( iface );
    struct winrt_map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %s\n", iface, debugstr_hstring( key ) );

    hr = winrt_map_remove_entry( impl, key, &old );
    winrt_map_entry_clear( &old );
    return hr;
}

static HRESULT WINAPI winrt_map_Clear( IMap_HSTRING_IInspectable *iface )
{
    struct winrt_map *impl = winrt_map_from_map( iface );
    struct winrt_map_entry *entries;
    UINT32 size;

    TRACE( "iface %p\n", iface );

    winrt_map_take_entries( impl, &entries, &size );
    winrt_map_entries_free( entries, size );
    return S_OK;
}

static const IMap_HSTRING_IInspectableVtbl winrt_map_vtbl =
{
    winrt_map_QueryInterface,
    winrt_map_AddRef,
    winrt_map_Release,
    winrt_map_GetIids,
    winrt_map_GetRuntimeClassName,
    winrt_map_GetTrustLevel,
    winrt_map_Lookup,
    winrt_map_get_Size,
    winrt_map_HasKey,
    winrt_map_GetView,
    winrt_map_Insert,
    winrt_map_Remove,
    winrt_map_Clear,
};

static HRESULT WINAPI winrt_map_iterable_QueryInterface( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                         REFIID iid, void **out )
{
    return IInspectable_QueryInterface( winrt_map_from_iterable( iface )->IInspectable_outer, iid, out );
}

static ULONG WINAPI winrt_map_iterable_AddRef( IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return IInspectable_AddRef( winrt_map_from_iterable( iface )->IInspectable_outer );
}

static ULONG WINAPI winrt_map_iterable_Release( IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return IInspectable_Release( winrt_map_from_iterable( iface )->IInspectable_outer );
}

static HRESULT WINAPI winrt_map_iterable_GetIids( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                  ULONG *iid_count, IID **iids )
{
    return IInspectable_GetIids( winrt_map_from_iterable( iface )->IInspectable_outer, iid_count, iids );
}

static HRESULT WINAPI winrt_map_iterable_GetRuntimeClassName( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                              HSTRING *class_name )
{
    return IInspectable_GetRuntimeClassName( winrt_map_from_iterable( iface )->IInspectable_outer, class_name );
}

static HRESULT WINAPI winrt_map_iterable_GetTrustLevel( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                        TrustLevel *trust_level )
{
    return IInspectable_GetTrustLevel( winrt_map_from_iterable( iface )->IInspectable_outer, trust_level );
}

static HRESULT WINAPI winrt_map_iterable_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct winrt_map *impl = winrt_map_from_iterable( iface );
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IMapView_HSTRING_IInspectable *view;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = IMap_HSTRING_IInspectable_GetView( &impl->IMap_HSTRING_IInspectable_iface, &view ))) return hr;

    hr = IMapView_HSTRING_IInspectable_QueryInterface( view, impl->iids.iterable, (void **)&iterable );
    IMapView_HSTRING_IInspectable_Release( view );
    if (FAILED(hr)) return hr;

    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, value );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    return hr;
}

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl winrt_map_iterable_vtbl =
{
    winrt_map_iterable_QueryInterface,
    winrt_map_iterable_AddRef,
    winrt_map_iterable_Release,
    winrt_map_iterable_GetIids,
    winrt_map_iterable_GetRuntimeClassName,
    winrt_map_iterable_GetTrustLevel,
    winrt_map_iterable_First,
};

static inline HRESULT winrt_single_threaded_map_create( const struct winrt_map_iids *iids,
                                                        IInspectable *outer, IInspectable **out )
{
    struct winrt_map *impl;

    TRACE( "iid %s, out %p.\n", debugstr_guid( iids->map ), out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInspectable_iface.lpVtbl = &winrt_map_inner_vtbl;
    impl->IMap_HSTRING_IInspectable_iface.lpVtbl = &winrt_map_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &winrt_map_iterable_vtbl;
    impl->IInspectable_outer = outer ? outer : (IInspectable *)&impl->IInspectable_iface;
    impl->iids = *iids;
    impl->ref = 1;

    *out = &impl->IInspectable_iface;
    TRACE( "created %p\n", *out );
    return S_OK;
}

#ifdef WINRT_MAP_MULTI_THREADED

struct winrt_locked_map
{
    IInspectable IInspectable_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    IInspectable *IInspectable_outer;
    struct winrt_map_iids iids;
    LONG ref;

    SRWLOCK lock;
    IInspectable *inner;
    IMap_HSTRING_IInspectable *inner_map;

    IObservableMap_HSTRING_IInspectable *sender;
    struct list handlers;
    BOOL notifying;
};

static inline struct winrt_locked_map *winrt_locked_map_from_inner( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_locked_map, IInspectable_iface );
}

static inline struct winrt_locked_map *winrt_locked_map_from_map( IMap_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_locked_map, IMap_HSTRING_IInspectable_iface );
}

static inline struct winrt_locked_map *winrt_locked_map_from_iterable(
        IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_locked_map, IIterable_IKeyValuePair_HSTRING_IInspectable_iface );
}

struct winrt_map_handler
{
    struct list entry;
    INT64 token;
    IMapChangedEventHandler_HSTRING_IInspectable *handler;
};

struct winrt_map_changed_args
{
    IMapChangedEventArgs_HSTRING IMapChangedEventArgs_HSTRING_iface;
    LONG ref;

    CollectionChange change;
    HSTRING key;
};

static inline struct winrt_map_changed_args *winrt_map_changed_args_from_iface(
        IMapChangedEventArgs_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_map_changed_args, IMapChangedEventArgs_HSTRING_iface );
}

static HRESULT WINAPI winrt_map_changed_args_QueryInterface( IMapChangedEventArgs_HSTRING *iface,
                                                             REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    /* not agile on Windows 11 either */
    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IMapChangedEventArgs_HSTRING ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_map_changed_args_AddRef( IMapChangedEventArgs_HSTRING *iface )
{
    struct winrt_map_changed_args *impl = winrt_map_changed_args_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_map_changed_args_Release( IMapChangedEventArgs_HSTRING *iface )
{
    struct winrt_map_changed_args *impl = winrt_map_changed_args_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        WindowsDeleteString( impl->key );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI winrt_map_changed_args_GetIids( IMapChangedEventArgs_HSTRING *iface,
                                                      ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_map_changed_args_GetRuntimeClassName( IMapChangedEventArgs_HSTRING *iface,
                                                                  HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IMapChangedEventArgs`1<String>";

    TRACE( "iface %p, class_name %p\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI winrt_map_changed_args_GetTrustLevel( IMapChangedEventArgs_HSTRING *iface,
                                                            TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_map_changed_args_get_CollectionChange( IMapChangedEventArgs_HSTRING *iface,
                                                                   CollectionChange *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    *value = winrt_map_changed_args_from_iface( iface )->change;
    return S_OK;
}

static HRESULT WINAPI winrt_map_changed_args_get_Key( IMapChangedEventArgs_HSTRING *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return WindowsDuplicateString( winrt_map_changed_args_from_iface( iface )->key, value );
}

static const IMapChangedEventArgs_HSTRINGVtbl winrt_map_changed_args_vtbl =
{
    winrt_map_changed_args_QueryInterface,
    winrt_map_changed_args_AddRef,
    winrt_map_changed_args_Release,
    winrt_map_changed_args_GetIids,
    winrt_map_changed_args_GetRuntimeClassName,
    winrt_map_changed_args_GetTrustLevel,
    winrt_map_changed_args_get_CollectionChange,
    winrt_map_changed_args_get_Key,
};

struct winrt_map_notification
{
    UINT32 count;
    IMapChangedEventHandler_HSTRING_IInspectable **handlers;
    struct winrt_map_changed_args *args;
};

/* With the lock, before the change, so that a lack of memory leaves the map as it was. Refuses the change while
 * handlers are being called (measured on Windows 11, for the handler's own thread and for others). */
static HRESULT winrt_locked_map_prepare( struct winrt_locked_map *impl, HSTRING key,
                                         struct winrt_map_notification *notification )
{
    struct winrt_map_handler *entry;
    HRESULT hr;

    memset( notification, 0, sizeof(*notification) );
    if (impl->notifying) return RO_E_CHANGE_NOTIFICATION_IN_PROGRESS;
    if (list_empty( &impl->handlers )) return S_OK;

    if (!(notification->args = calloc( 1, sizeof(*notification->args) ))) return E_OUTOFMEMORY;
    notification->args->IMapChangedEventArgs_HSTRING_iface.lpVtbl = &winrt_map_changed_args_vtbl;
    notification->args->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( key, &notification->args->key )) ||
        !(notification->handlers = malloc( list_count( &impl->handlers ) * sizeof(*notification->handlers) )))
    {
        IMapChangedEventArgs_HSTRING_Release( &notification->args->IMapChangedEventArgs_HSTRING_iface );
        return FAILED(hr) ? hr : E_OUTOFMEMORY;
    }
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers, struct winrt_map_handler, entry )
    {
        IMapChangedEventHandler_HSTRING_IInspectable_AddRef( entry->handler );
        notification->handlers[notification->count++] = entry->handler;
    }
    return S_OK;
}

/* Without the lock, after the change. What a handler returns is ignored. */
static void winrt_locked_map_notify( struct winrt_locked_map *impl, struct winrt_map_notification *notification,
                                     BOOL changed )
{
    UINT32 i;

    if (!notification->count) return;
    /* a handler may release the last reference of the application */
    if (changed) IObservableMap_HSTRING_IInspectable_AddRef( impl->sender );
    for (i = 0; i < notification->count; i++)
    {
        if (changed)
            IMapChangedEventHandler_HSTRING_IInspectable_Invoke( notification->handlers[i], impl->sender,
                                                                 &notification->args->IMapChangedEventArgs_HSTRING_iface );
        IMapChangedEventHandler_HSTRING_IInspectable_Release( notification->handlers[i] );
    }
    free( notification->handlers );
    IMapChangedEventArgs_HSTRING_Release( &notification->args->IMapChangedEventArgs_HSTRING_iface );
    if (!changed) return;

    AcquireSRWLockExclusive( &impl->lock );
    impl->notifying = FALSE;
    ReleaseSRWLockExclusive( &impl->lock );
    IObservableMap_HSTRING_IInspectable_Release( impl->sender );
}

static inline HRESULT winrt_multi_threaded_map_add_handler( IInspectable *map,
                                                            IMapChangedEventHandler_HSTRING_IInspectable *handler,
                                                            EventRegistrationToken *token )
{
    static LONG64 last_token;
    struct winrt_locked_map *impl = winrt_locked_map_from_inner( map );
    struct winrt_map_handler *entry;

    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    IMapChangedEventHandler_HSTRING_IInspectable_AddRef( (entry->handler = handler) );
    token->value = entry->token = InterlockedIncrement64( &last_token );

    AcquireSRWLockExclusive( &impl->lock );
    list_add_tail( &impl->handlers, &entry->entry );
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static inline void winrt_multi_threaded_map_remove_handler( IInspectable *map, EventRegistrationToken token )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_inner( map );
    struct winrt_map_handler *entry, *found = NULL;

    AcquireSRWLockExclusive( &impl->lock );
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers, struct winrt_map_handler, entry )
        if (entry->token == token.value) { found = entry; break; }
    if (found) list_remove( &found->entry );
    ReleaseSRWLockExclusive( &impl->lock );

    if (!found) return;
    IMapChangedEventHandler_HSTRING_IInspectable_Release( found->handler );
    free( found );
}

static HRESULT WINAPI winrt_locked_map_inner_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_inner( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ))
    {
        IInspectable_AddRef( (*out = &impl->IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.map ))
    {
        IInspectable_AddRef( (*out = &impl->IMap_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface) );
        return S_OK;
    }

    if (SUCCEEDED(IInspectable_QueryInterface( impl->inner, iid, out ))) return S_OK;

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_locked_map_inner_AddRef( IInspectable *iface )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_inner( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_locked_map_inner_Release( IInspectable *iface )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_inner( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        struct winrt_map_handler *entry, *next;

        LIST_FOR_EACH_ENTRY_SAFE( entry, next, &impl->handlers, struct winrt_map_handler, entry )
        {
            IMapChangedEventHandler_HSTRING_IInspectable_Release( entry->handler );
            free( entry );
        }
        IInspectable_Release( impl->inner );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_locked_map_inner_GetIids( IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_locked_map_inner_GetRuntimeClassName( IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_locked_map_inner_GetTrustLevel( IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static const IInspectableVtbl winrt_locked_map_inner_vtbl =
{
    winrt_locked_map_inner_QueryInterface,
    winrt_locked_map_inner_AddRef,
    winrt_locked_map_inner_Release,
    winrt_locked_map_inner_GetIids,
    winrt_locked_map_inner_GetRuntimeClassName,
    winrt_locked_map_inner_GetTrustLevel,
};

static HRESULT WINAPI winrt_locked_map_QueryInterface( IMap_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    return IInspectable_QueryInterface( winrt_locked_map_from_map( iface )->IInspectable_outer, iid, out );
}

static ULONG WINAPI winrt_locked_map_AddRef( IMap_HSTRING_IInspectable *iface )
{
    return IInspectable_AddRef( winrt_locked_map_from_map( iface )->IInspectable_outer );
}

static ULONG WINAPI winrt_locked_map_Release( IMap_HSTRING_IInspectable *iface )
{
    return IInspectable_Release( winrt_locked_map_from_map( iface )->IInspectable_outer );
}

static HRESULT WINAPI winrt_locked_map_GetIids( IMap_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    return IInspectable_GetIids( winrt_locked_map_from_map( iface )->IInspectable_outer, iid_count, iids );
}

static HRESULT WINAPI winrt_locked_map_GetRuntimeClassName( IMap_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    return IInspectable_GetRuntimeClassName( winrt_locked_map_from_map( iface )->IInspectable_outer, class_name );
}

static HRESULT WINAPI winrt_locked_map_GetTrustLevel( IMap_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    return IInspectable_GetTrustLevel( winrt_locked_map_from_map( iface )->IInspectable_outer, trust_level );
}

static HRESULT WINAPI winrt_locked_map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_map( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_Lookup( impl->inner_map, key, value );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI winrt_locked_map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_map( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_get_Size( impl->inner_map, size );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI winrt_locked_map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *exists )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_map( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_HasKey( impl->inner_map, key, exists );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI winrt_locked_map_GetView( IMap_HSTRING_IInspectable *iface,
                                                IMapView_HSTRING_IInspectable **value )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_map( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_GetView( impl->inner_map, value );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI winrt_locked_map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value,
                                               boolean *replaced )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_map( iface );
    struct winrt_map_notification notification;
    struct winrt_map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %p, value %p, replaced %p\n", iface, key, value, replaced );

    AcquireSRWLockExclusive( &impl->lock );
    if (FAILED(hr = winrt_locked_map_prepare( impl, key, &notification )))
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return hr;
    }
    hr = winrt_map_insert_entry( winrt_map_from_map( impl->inner_map ), key, value, replaced, &old );
    if (SUCCEEDED(hr) && notification.count)
    {
        impl->notifying = TRUE;
        notification.args->change = *replaced ? CollectionChange_ItemChanged : CollectionChange_ItemInserted;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    winrt_locked_map_notify( impl, &notification, SUCCEEDED(hr) );
    winrt_map_entry_clear( &old );

    return hr;
}

static HRESULT WINAPI winrt_locked_map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_map( iface );
    struct winrt_map_notification notification;
    struct winrt_map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %s\n", iface, debugstr_hstring( key ) );

    AcquireSRWLockExclusive( &impl->lock );
    if (FAILED(hr = winrt_locked_map_prepare( impl, key, &notification )))
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return hr;
    }
    hr = winrt_map_remove_entry( winrt_map_from_map( impl->inner_map ), key, &old );
    if (SUCCEEDED(hr) && notification.count)
    {
        impl->notifying = TRUE;
        notification.args->change = CollectionChange_ItemRemoved;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    winrt_locked_map_notify( impl, &notification, SUCCEEDED(hr) );
    winrt_map_entry_clear( &old );

    return hr;
}

static HRESULT WINAPI winrt_locked_map_Clear( IMap_HSTRING_IInspectable *iface )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_map( iface );
    struct winrt_map_notification notification;
    struct winrt_map_entry *entries;
    UINT32 size;
    HRESULT hr;

    TRACE( "iface %p\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    if (FAILED(hr = winrt_locked_map_prepare( impl, NULL, &notification )))
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return hr;
    }
    winrt_map_take_entries( winrt_map_from_map( impl->inner_map ), &entries, &size );
    if (size && notification.count)
    {
        impl->notifying = TRUE;
        notification.args->change = CollectionChange_Reset;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    winrt_locked_map_notify( impl, &notification, size != 0 );
    winrt_map_entries_free( entries, size );

    return S_OK;
}

static const IMap_HSTRING_IInspectableVtbl winrt_locked_map_vtbl =
{
    winrt_locked_map_QueryInterface,
    winrt_locked_map_AddRef,
    winrt_locked_map_Release,
    winrt_locked_map_GetIids,
    winrt_locked_map_GetRuntimeClassName,
    winrt_locked_map_GetTrustLevel,
    winrt_locked_map_Lookup,
    winrt_locked_map_get_Size,
    winrt_locked_map_HasKey,
    winrt_locked_map_GetView,
    winrt_locked_map_Insert,
    winrt_locked_map_Remove,
    winrt_locked_map_Clear,
};

static HRESULT WINAPI winrt_locked_map_iterable_QueryInterface( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                                REFIID iid, void **out )
{
    return IInspectable_QueryInterface( winrt_locked_map_from_iterable( iface )->IInspectable_outer, iid, out );
}

static ULONG WINAPI winrt_locked_map_iterable_AddRef( IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return IInspectable_AddRef( winrt_locked_map_from_iterable( iface )->IInspectable_outer );
}

static ULONG WINAPI winrt_locked_map_iterable_Release( IIterable_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return IInspectable_Release( winrt_locked_map_from_iterable( iface )->IInspectable_outer );
}

static HRESULT WINAPI winrt_locked_map_iterable_GetIids( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                         ULONG *iid_count, IID **iids )
{
    return IInspectable_GetIids( winrt_locked_map_from_iterable( iface )->IInspectable_outer, iid_count, iids );
}

static HRESULT WINAPI winrt_locked_map_iterable_GetRuntimeClassName(
        IIterable_IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    return IInspectable_GetRuntimeClassName( winrt_locked_map_from_iterable( iface )->IInspectable_outer, class_name );
}

static HRESULT WINAPI winrt_locked_map_iterable_GetTrustLevel( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                               TrustLevel *trust_level )
{
    return IInspectable_GetTrustLevel( winrt_locked_map_from_iterable( iface )->IInspectable_outer, trust_level );
}

static HRESULT WINAPI winrt_locked_map_iterable_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                                       IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct winrt_locked_map *impl = winrt_locked_map_from_iterable( iface );
    IIterable_IKeyValuePair_HSTRING_IInspectable *iterable;
    IMapView_HSTRING_IInspectable *view;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_GetView( impl->inner_map, &view );
    ReleaseSRWLockExclusive( &impl->lock );
    if (FAILED(hr)) return hr;

    hr = IMapView_HSTRING_IInspectable_QueryInterface( view, impl->iids.iterable, (void **)&iterable );
    IMapView_HSTRING_IInspectable_Release( view );
    if (FAILED(hr)) return hr;

    hr = IIterable_IKeyValuePair_HSTRING_IInspectable_First( iterable, value );
    IIterable_IKeyValuePair_HSTRING_IInspectable_Release( iterable );
    return hr;
}

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl winrt_locked_map_iterable_vtbl =
{
    winrt_locked_map_iterable_QueryInterface,
    winrt_locked_map_iterable_AddRef,
    winrt_locked_map_iterable_Release,
    winrt_locked_map_iterable_GetIids,
    winrt_locked_map_iterable_GetRuntimeClassName,
    winrt_locked_map_iterable_GetTrustLevel,
    winrt_locked_map_iterable_First,
};

static inline HRESULT winrt_multi_threaded_map_create( const struct winrt_map_iids *iids, IInspectable *outer,
                                                       IObservableMap_HSTRING_IInspectable *sender, IInspectable **out )
{
    struct winrt_locked_map *impl;
    HRESULT hr;

    TRACE( "iid %s, out %p.\n", debugstr_guid( iids->map ), out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInspectable_iface.lpVtbl = &winrt_locked_map_inner_vtbl;
    impl->IMap_HSTRING_IInspectable_iface.lpVtbl = &winrt_locked_map_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &winrt_locked_map_iterable_vtbl;
    impl->IInspectable_outer = outer ? outer : &impl->IInspectable_iface;
    impl->iids = *iids;
    impl->ref = 1;
    impl->sender = sender;
    list_init( &impl->handlers );

    if (FAILED(hr = winrt_single_threaded_map_create( iids, impl->IInspectable_outer, &impl->inner )))
    {
        free( impl );
        return hr;
    }
    IInspectable_QueryInterface( impl->inner, iids->map, (void **)&impl->inner_map );
    IMap_HSTRING_IInspectable_Release( impl->inner_map ); /* release outer reference */

    *out = &impl->IInspectable_iface;
    TRACE( "created %p\n", *out );
    return S_OK;
}

#endif /* WINRT_MAP_MULTI_THREADED */

#endif /* __WINE_WINE_WINRT_MAP_H */
