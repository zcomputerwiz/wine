/*
 * Copyright 2025 Rémi Bernon for CodeWeavers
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
#include <winstring.h>
#include <wine/debug.h>
#include <wine/list.h>

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(combase);

struct map_entry
{
    HSTRING key;
    IInspectable *value;
};

static HRESULT map_entry_init( HSTRING key, IInspectable *value, struct map_entry *entry )
{
    HRESULT hr;
    if (FAILED(hr = WindowsDuplicateString( key, &entry->key ))) return hr;
    /* a NULL value is legal */
    if ((entry->value = value)) IInspectable_AddRef( value );
    return S_OK;
}

static void map_entry_copy( struct map_entry *dst, const struct map_entry *src )
{
    /* key has been duplicated already and further duplication cannot fail */
    WindowsDuplicateString( src->key, &dst->key );
    if ((dst->value = src->value)) IInspectable_AddRef( dst->value );
}

static void map_entry_clear( struct map_entry *entry )
{
    WindowsDeleteString( entry->key );
    entry->key = NULL;
    if (entry->value) IInspectable_Release( entry->value );
    entry->value = NULL;
}

/* returns the first entry which is not less than addr, or entries + size if there's none. */
static struct map_entry *map_entries_lower_bound( struct map_entry *entries, UINT32 size, HSTRING key, int *ret )
{
    struct map_entry *begin = entries, *end = begin + size, *mid;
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

struct pair
{
    IKeyValuePair_HSTRING_IInspectable IKeyValuePair_HSTRING_IInspectable_iface;
    const GUID *iid;
    LONG ref;

    struct map_entry entry;
};

static struct pair *impl_from_IKeyValuePair_HSTRING_IInspectable( IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct pair, IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI pair_QueryInterface( IKeyValuePair_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );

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

static ULONG WINAPI pair_AddRef( IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI pair_Release( IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        map_entry_clear( &impl->entry );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI pair_GetIids( IKeyValuePair_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_GetRuntimeClassName( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_GetTrustLevel( IKeyValuePair_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_get_Key( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *value )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    TRACE( "iface %p, value %p\n", iface, value );
    return WindowsDuplicateString( impl->entry.key, value );
}

static HRESULT WINAPI pair_get_Value( IKeyValuePair_HSTRING_IInspectable *iface, IInspectable **value )
{
    struct pair *impl = impl_from_IKeyValuePair_HSTRING_IInspectable( iface );
    TRACE( "iface %p, value %p\n", iface, value );
    if ((*value = impl->entry.value)) IInspectable_AddRef( *value );
    return S_OK;
}

static const IKeyValuePair_HSTRING_IInspectableVtbl pair_vtbl =
{
    pair_QueryInterface,
    pair_AddRef,
    pair_Release,
    /* IInspectable methods */
    pair_GetIids,
    pair_GetRuntimeClassName,
    pair_GetTrustLevel,
    /* IKeyValuePair<HSTRING,IInspectable*> methods */
    pair_get_Key,
    pair_get_Value,
};

static HRESULT pair_create( const GUID *iid, struct map_entry *entry, IKeyValuePair_HSTRING_IInspectable **out )
{
    struct pair *pair;

    if (!(pair = calloc(1, sizeof(*pair)))) return E_OUTOFMEMORY;
    pair->IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &pair_vtbl;
    pair->iid = iid;
    pair->ref = 1;
    map_entry_copy( &pair->entry, entry );

    *out = &pair->IKeyValuePair_HSTRING_IInspectable_iface;
    return S_OK;
}

struct map
{
    IInspectable IInspectable_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    IInspectable *IInspectable_outer;
    struct map_iids iids;
    LONG ref;

    LONG64 serial;
    UINT32 size;
    UINT32 capacity;
    struct map_entry *entries;
};

struct map_view
{
    IMapView_HSTRING_IInspectable IMapView_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    LONG ref;

    struct map *map;
    LONG64 serial;
    UINT32 size;
    struct map_entry entries[1];
};

struct iterator
{
    IIterator_IKeyValuePair_HSTRING_IInspectable IIterator_IKeyValuePair_HSTRING_IInspectable_iface;
    LONG ref;

    struct map_view *view;
    UINT32 index;
};

static HRESULT map_view_check_serial( struct map_view *view )
{
    return ReadNoFence64( &view->map->serial ) == view->serial ? S_OK : E_CHANGED_STATE;
}

static struct iterator *impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct iterator, IIterator_IKeyValuePair_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );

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

static ULONG WINAPI iterator_AddRef( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI iterator_Release( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMapView_HSTRING_IInspectable_Release( &impl->view->IMapView_HSTRING_IInspectable_iface );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_get_Current( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, IKeyValuePair_HSTRING_IInspectable **value )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl->view ))) return hr;
    if (impl->index >= impl->view->size) return E_BOUNDS;
    return pair_create( impl->view->map->iids.pair, impl->view->entries + impl->index, value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );

    TRACE( "iface %p, value %p\n", iface, value );

    *value = impl->index < impl->view->size;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl->view ))) return hr;
    if (impl->index < impl->view->size) impl->index++;
    return IIterator_IKeyValuePair_HSTRING_IInspectable_get_HasCurrent( iface, value );
}

static HRESULT WINAPI iterator_GetMany( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, UINT32 items_size,
                                        IKeyValuePair_HSTRING_IInspectable **items, UINT *count )
{
    struct iterator *impl = impl_from_IIterator_IKeyValuePair_HSTRING_IInspectable( iface );
    UINT32 len, i;
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, count %p\n", iface, items_size, items, count );

    *count = 0;
    if (FAILED(hr = map_view_check_serial( impl->view ))) return hr;
    if (impl->index > impl->view->size) return E_BOUNDS;
    /* the items written, at most items_size; the iterator moves past them */
    len = min( impl->view->size - impl->index, items_size );
    for (i = 0; i < len; ++i)
    {
        if (FAILED(hr = pair_create( impl->view->map->iids.pair, impl->view->entries + impl->index + i, items + i )))
        {
            while (i) IKeyValuePair_HSTRING_IInspectable_Release( items[--i] );
            return hr;
        }
    }
    impl->index += len;
    *count = len;
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_IInspectableVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<IInspectable*> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static struct map_view *impl_from_IMapView_HSTRING_IInspectable( IMapView_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct map_view, IMapView_HSTRING_IInspectable_iface );
}

static HRESULT WINAPI map_view_QueryInterface( IMapView_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );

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

static ULONG WINAPI map_view_AddRef( IMapView_HSTRING_IInspectable *iface )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI map_view_Release( IMapView_HSTRING_IInspectable *iface )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_HSTRING_IInspectable_Release( &impl->map->IMap_HSTRING_IInspectable_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI map_view_GetIids( IMapView_HSTRING_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_GetRuntimeClassName( IMapView_HSTRING_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_GetTrustLevel( IMapView_HSTRING_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_view_Lookup( IMapView_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    struct map_entry *entry;
    HRESULT hr;
    int order;

    TRACE( "iface %p, key %s, value %p\n", iface, debugstr_hstring( key ), value );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    if (!(entry = map_entries_lower_bound( impl->entries, impl->size, key, &order )) || order) return E_BOUNDS;
    if ((*value = entry->value)) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI map_view_get_Size( IMapView_HSTRING_IInspectable *iface, UINT32 *value )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI map_view_HasKey( IMapView_HSTRING_IInspectable *iface, HSTRING key, boolean *found )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    HRESULT hr;
    int order;

    TRACE( "iface %p, key %s, found %p\n", iface, debugstr_hstring( key ), found );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    map_entries_lower_bound( impl->entries, impl->size, key, &order );
    *found = !order;
    return S_OK;
}

static HRESULT map_view_create( struct map *map, UINT first, UINT count, IMapView_HSTRING_IInspectable **out );

static HRESULT WINAPI map_view_Split( IMapView_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **first,
                                      IMapView_HSTRING_IInspectable **second )
{
    struct map_view *impl = impl_from_IMapView_HSTRING_IInspectable( iface );
    HRESULT hr;

    TRACE( "iface %p, first %p, second %p\n", iface, first, second );

    *first = *second = NULL;
    if (FAILED(hr = map_view_check_serial( impl ))) return hr;
    if (FAILED(hr = map_view_create( impl->map, 0, impl->size / 2, first ))) return hr;
    if (FAILED(hr = map_view_create( impl->map, impl->size / 2, impl->size - impl->size / 2, second )))
    {
        IMapView_HSTRING_IInspectable_Release( *first );
        *first = NULL;
    }

    return hr;
}

static const struct IMapView_HSTRING_IInspectableVtbl map_view_vtbl =
{
    map_view_QueryInterface,
    map_view_AddRef,
    map_view_Release,
    /* IInspectable methods */
    map_view_GetIids,
    map_view_GetRuntimeClassName,
    map_view_GetTrustLevel,
    /* IMapView_HSTRING<IInspectable*> methods */
    map_view_Lookup,
    map_view_get_Size,
    map_view_HasKey,
    map_view_Split,
};

DEFINE_IINSPECTABLE_( iterable_view, IIterable_IKeyValuePair_HSTRING_IInspectable, struct map_view, view_impl_from_IIterable_IKeyValuePair_HSTRING_IInspectable,
                      IIterable_IKeyValuePair_HSTRING_IInspectable_iface, &impl->IMapView_HSTRING_IInspectable_iface )

static HRESULT WINAPI iterable_view_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface, IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct map_view *impl = view_impl_from_IIterable_IKeyValuePair_HSTRING_IInspectable( iface );
    struct iterator *iter;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = map_view_check_serial( impl ))) return hr;

    if (!(iter = calloc( 1, sizeof(struct iterator) ))) return E_OUTOFMEMORY;
    iter->IIterator_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterator_vtbl;
    iter->ref = 1;

    IIterable_IKeyValuePair_HSTRING_IInspectable_AddRef( &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface );
    iter->view = impl;

    *value = &iter->IIterator_IKeyValuePair_HSTRING_IInspectable_iface;
    return S_OK;
}

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl iterable_view_vtbl =
{
    iterable_view_QueryInterface,
    iterable_view_AddRef,
    iterable_view_Release,
    /* IInspectable methods */
    iterable_view_GetIids,
    iterable_view_GetRuntimeClassName,
    iterable_view_GetTrustLevel,
    /* IIterable<T> methods */
    iterable_view_First,
};

static HRESULT map_view_create( struct map *map, UINT first, UINT count, IMapView_HSTRING_IInspectable **out )
{
    struct map_view *view;

    if (!(view = calloc( 1, offsetof( struct map_view, entries[count] ) ))) return E_OUTOFMEMORY;
    view->IMapView_HSTRING_IInspectable_iface.lpVtbl = &map_view_vtbl;
    view->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterable_view_vtbl;
    view->ref = 1;

    IMap_HSTRING_IInspectable_AddRef( &map->IMap_HSTRING_IInspectable_iface );
    view->map = map;
    view->serial = map->serial;

    for (UINT32 i = 0; i < count; ++i) map_entry_copy( view->entries + view->size++, map->entries + first + i );

    *out = &view->IMapView_HSTRING_IInspectable_iface;
    return S_OK;
}

static struct map *impl_from_IInspectable( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct map, IInspectable_iface );
}

static HRESULT WINAPI map_inner_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct map *impl = impl_from_IInspectable( iface );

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

static ULONG WINAPI map_inner_AddRef( IInspectable *iface )
{
    struct map *impl = impl_from_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI map_inner_Release( IInspectable *iface )
{
    struct map *impl = impl_from_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IMap_HSTRING_IInspectable_Clear( &impl->IMap_HSTRING_IInspectable_iface );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI map_inner_GetIids( IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_inner_GetRuntimeClassName( IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_inner_GetTrustLevel( IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static const IInspectableVtbl map_inner_vtbl =
{
    /* IUnknown */
    map_inner_QueryInterface,
    map_inner_AddRef,
    map_inner_Release,
    /* IInspectable */
    map_inner_GetIids,
    map_inner_GetRuntimeClassName,
    map_inner_GetTrustLevel,
};

DEFINE_IINSPECTABLE_OUTER( map, IMap_HSTRING_IInspectable, struct map, IInspectable_outer )

static HRESULT WINAPI map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_entry *entry;
    int order;

    TRACE( "iface %p, key %s, value %p\n", iface, debugstr_hstring( key ), value );

    if (!(entry = map_entries_lower_bound( impl->entries, impl->size, key, &order )) || order) return E_BOUNDS;
    if ((*value = entry->value)) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    TRACE( "iface %p, size %p\n", iface, size );
    *size = impl->size;
    return S_OK;
}

static HRESULT WINAPI map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *exists )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    int order;

    TRACE( "iface %p, key %s, exists %p\n", iface, debugstr_hstring( key ), exists );

    map_entries_lower_bound( impl->entries, impl->size, key, &order );
    *exists = !order;
    return S_OK;
}

static HRESULT WINAPI map_GetView( IMap_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **value )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return map_view_create( impl, 0, impl->size, value );
}

/* The changes below hand the entries they take out back to the caller, which clears them once the map is consistent
 * again and no lock is held: a value's destructor may use the map (B190). */
static HRESULT map_insert_entry( struct map *impl, HSTRING key, IInspectable *value, boolean *replaced,
                                 struct map_entry *old )
{
    struct map_entry *tmp = impl->entries, *entry, copy;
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

    if (!(entry = map_entries_lower_bound( impl->entries, impl->size, key, &order ))) return E_OUTOFMEMORY;
    if (FAILED(hr = map_entry_init( key, value, &copy ))) return hr;

    if ((*replaced = !order)) *old = *entry;
    else memmove( entry + 1, entry, (impl->entries + impl->size++ - entry) * sizeof(*impl->entries) );
    *entry = copy;

    InterlockedIncrement64( &impl->serial );
    return S_OK;
}

static HRESULT map_remove_entry( struct map *impl, HSTRING key, struct map_entry *old )
{
    struct map_entry *entry;
    int order;

    old->key = NULL;
    old->value = NULL;
    if (!(entry = map_entries_lower_bound( impl->entries, impl->size, key, &order )) || order) return E_BOUNDS;
    *old = *entry;
    memmove( entry, entry + 1, (impl->entries + --impl->size - entry) * sizeof(*impl->entries) );

    InterlockedIncrement64( &impl->serial );
    return S_OK;
}

static void map_take_entries( struct map *impl, struct map_entry **entries, UINT32 *size )
{
    *entries = impl->entries;
    *size = impl->size;
    impl->entries = NULL;
    impl->capacity = 0;
    impl->size = 0;
    InterlockedIncrement64( &impl->serial );
}

static void map_entries_free( struct map_entry *entries, UINT32 size )
{
    while (size) map_entry_clear( entries + --size );
    free( entries );
}

static HRESULT WINAPI map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value, boolean *replaced )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %p, value %p, replaced %p\n", iface, key, value, replaced );

    hr = map_insert_entry( impl, key, value, replaced, &old );
    map_entry_clear( &old );
    return hr;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %s\n", iface, debugstr_hstring( key ) );

    hr = map_remove_entry( impl, key, &old );
    map_entry_clear( &old );
    return hr;
}

static HRESULT WINAPI map_Clear( IMap_HSTRING_IInspectable *iface )
{
    struct map *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct map_entry *entries;
    UINT32 size;

    TRACE( "iface %p\n", iface );

    map_take_entries( impl, &entries, &size );
    map_entries_free( entries, size );
    return S_OK;
}

static const IMap_HSTRING_IInspectableVtbl map_vtbl =
{
    /* IUnknown */
    map_QueryInterface,
    map_AddRef,
    map_Release,
    /* IInspectable */
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    /* IMap<HSTRING, IInspectable *> */
    map_Lookup,
    map_get_Size,
    map_HasKey,
    map_GetView,
    map_Insert,
    map_Remove,
    map_Clear,
};

DEFINE_IINSPECTABLE_OUTER( iterable, IIterable_IKeyValuePair_HSTRING_IInspectable, struct map, IInspectable_outer )

static HRESULT WINAPI iterable_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface, IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct map *impl = impl_from_IIterable_IKeyValuePair_HSTRING_IInspectable( iface );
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

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    /* IInspectable methods */
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    /* IIterable<T> methods */
    iterable_First,
};

HRESULT single_threaded_map_create( const struct map_iids *iids, IInspectable *outer, IInspectable **out )
{
    struct map *impl;

    TRACE( "iid %s, out %p.\n", debugstr_guid( iids->map ), out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInspectable_iface.lpVtbl = &map_inner_vtbl;
    impl->IMap_HSTRING_IInspectable_iface.lpVtbl = &map_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterable_vtbl;
    impl->IInspectable_outer = outer ? outer : (IInspectable *)&impl->IInspectable_iface;
    impl->iids = *iids;
    impl->ref = 1;

    *out = &impl->IInspectable_iface;
    TRACE( "created %p\n", *out );
    return S_OK;
}

struct locked_map
{
    IInspectable IInspectable_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    IInspectable *IInspectable_outer;
    struct map_iids iids;
    LONG ref;

    SRWLOCK lock;
    IInspectable *inner;
    IMap_HSTRING_IInspectable *inner_map;

    IObservableMap_HSTRING_IInspectable *sender;    /* the outer object's, which owns this one */
    struct list handlers;
    BOOL notifying;     /* handlers are being called: until they are done the map refuses changes, from every thread */
};

static struct locked_map *locked_map_from_IInspectable( IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct locked_map, IInspectable_iface );
}

/* ---- the MapChanged event ---- */

struct map_handler
{
    struct list entry;
    INT64 token;
    IMapChangedEventHandler_HSTRING_IInspectable *handler;
};

struct map_changed_args
{
    IMapChangedEventArgs_HSTRING IMapChangedEventArgs_HSTRING_iface;
    LONG ref;

    CollectionChange change;
    HSTRING key;
};

static struct map_changed_args *impl_from_IMapChangedEventArgs_HSTRING( IMapChangedEventArgs_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct map_changed_args, IMapChangedEventArgs_HSTRING_iface );
}

static HRESULT WINAPI map_changed_args_QueryInterface( IMapChangedEventArgs_HSTRING *iface, REFIID iid, void **out )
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

static ULONG WINAPI map_changed_args_AddRef( IMapChangedEventArgs_HSTRING *iface )
{
    struct map_changed_args *impl = impl_from_IMapChangedEventArgs_HSTRING( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI map_changed_args_Release( IMapChangedEventArgs_HSTRING *iface )
{
    struct map_changed_args *impl = impl_from_IMapChangedEventArgs_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        WindowsDeleteString( impl->key );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI map_changed_args_GetIids( IMapChangedEventArgs_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_changed_args_GetRuntimeClassName( IMapChangedEventArgs_HSTRING *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IMapChangedEventArgs`1<String>";

    TRACE( "iface %p, class_name %p\n", iface, class_name );
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI map_changed_args_GetTrustLevel( IMapChangedEventArgs_HSTRING *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI map_changed_args_get_CollectionChange( IMapChangedEventArgs_HSTRING *iface, CollectionChange *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    *value = impl_from_IMapChangedEventArgs_HSTRING( iface )->change;
    return S_OK;
}

static HRESULT WINAPI map_changed_args_get_Key( IMapChangedEventArgs_HSTRING *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p\n", iface, value );
    return WindowsDuplicateString( impl_from_IMapChangedEventArgs_HSTRING( iface )->key, value );
}

static const IMapChangedEventArgs_HSTRINGVtbl map_changed_args_vtbl =
{
    /* IUnknown */
    map_changed_args_QueryInterface,
    map_changed_args_AddRef,
    map_changed_args_Release,
    /* IInspectable */
    map_changed_args_GetIids,
    map_changed_args_GetRuntimeClassName,
    map_changed_args_GetTrustLevel,
    /* IMapChangedEventArgs<HSTRING> */
    map_changed_args_get_CollectionChange,
    map_changed_args_get_Key,
};

/* one change on its way to the handlers that were there when it was made */
struct map_notification
{
    UINT32 count;       /* 0: nobody is to be told */
    IMapChangedEventHandler_HSTRING_IInspectable **handlers;
    struct map_changed_args *args;
};

/* With the lock, before the change, so that a lack of memory leaves the map as it was. Refuses the change while handlers are
 * being called (measured on Windows 11, for the handler's own thread and for others). */
static HRESULT locked_map_prepare( struct locked_map *impl, HSTRING key, struct map_notification *notification )
{
    struct map_handler *entry;
    HRESULT hr;

    memset( notification, 0, sizeof(*notification) );
    if (impl->notifying) return RO_E_CHANGE_NOTIFICATION_IN_PROGRESS;
    if (list_empty( &impl->handlers )) return S_OK;

    if (!(notification->args = calloc( 1, sizeof(*notification->args) ))) return E_OUTOFMEMORY;
    notification->args->IMapChangedEventArgs_HSTRING_iface.lpVtbl = &map_changed_args_vtbl;
    notification->args->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( key, &notification->args->key )) ||
        !(notification->handlers = malloc( list_count( &impl->handlers ) * sizeof(*notification->handlers) )))
    {
        IMapChangedEventArgs_HSTRING_Release( &notification->args->IMapChangedEventArgs_HSTRING_iface );
        return FAILED(hr) ? hr : E_OUTOFMEMORY;
    }
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers, struct map_handler, entry )
    {
        IMapChangedEventHandler_HSTRING_IInspectable_AddRef( entry->handler );
        notification->handlers[notification->count++] = entry->handler;
    }
    return S_OK;
}

/* Without the lock, after the change. What a handler returns is ignored. */
static void locked_map_notify( struct locked_map *impl, struct map_notification *notification, BOOL changed )
{
    UINT32 i;

    if (!notification->count) return;
    /* a handler may release the last reference of the application */
    if (changed) IObservableMap_HSTRING_IInspectable_AddRef( impl->sender );
    for (i = 0; i < notification->count; i++)
    {
        if (changed) IMapChangedEventHandler_HSTRING_IInspectable_Invoke( notification->handlers[i], impl->sender,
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

HRESULT multi_threaded_map_add_handler( IInspectable *map, IMapChangedEventHandler_HSTRING_IInspectable *handler,
                                        EventRegistrationToken *token )
{
    static LONG64 last_token;
    struct locked_map *impl = locked_map_from_IInspectable( map );
    struct map_handler *entry;

    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    IMapChangedEventHandler_HSTRING_IInspectable_AddRef( (entry->handler = handler) );
    token->value = entry->token = InterlockedIncrement64( &last_token );

    AcquireSRWLockExclusive( &impl->lock );
    list_add_tail( &impl->handlers, &entry->entry );
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

void multi_threaded_map_remove_handler( IInspectable *map, EventRegistrationToken token )
{
    struct locked_map *impl = locked_map_from_IInspectable( map );
    struct map_handler *entry, *found = NULL;

    AcquireSRWLockExclusive( &impl->lock );
    LIST_FOR_EACH_ENTRY( entry, &impl->handlers, struct map_handler, entry )
        if (entry->token == token.value) { found = entry; break; }
    if (found) list_remove( &found->entry );
    ReleaseSRWLockExclusive( &impl->lock );

    if (!found) return;
    IMapChangedEventHandler_HSTRING_IInspectable_Release( found->handler );
    free( found );
}

static HRESULT WINAPI locked_map_inner_QueryInterface( IInspectable *iface, REFIID iid, void **out )
{
    struct locked_map *impl = locked_map_from_IInspectable( iface );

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

    /* the inner map's own IIterable copies its entries without the lock */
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

static ULONG WINAPI locked_map_inner_AddRef( IInspectable *iface )
{
    struct locked_map *impl = locked_map_from_IInspectable( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI locked_map_inner_Release( IInspectable *iface )
{
    struct locked_map *impl = locked_map_from_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        struct map_handler *entry, *next;

        LIST_FOR_EACH_ENTRY_SAFE( entry, next, &impl->handlers, struct map_handler, entry )
        {
            IMapChangedEventHandler_HSTRING_IInspectable_Release( entry->handler );
            free( entry );
        }
        IInspectable_Release( impl->inner );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI locked_map_inner_GetIids( IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI locked_map_inner_GetRuntimeClassName( IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI locked_map_inner_GetTrustLevel( IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static const IInspectableVtbl locked_map_inner_vtbl =
{
    /* IUnknown */
    locked_map_inner_QueryInterface,
    locked_map_inner_AddRef,
    locked_map_inner_Release,
    /* IInspectable */
    locked_map_inner_GetIids,
    locked_map_inner_GetRuntimeClassName,
    locked_map_inner_GetTrustLevel,
};

DEFINE_IINSPECTABLE_( locked_map, IMap_HSTRING_IInspectable, struct locked_map, locked_map_from_IMap_HSTRING_IInspectable,
                      IMap_HSTRING_IInspectable_iface, impl->IInspectable_outer );

static HRESULT WINAPI locked_map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_Lookup( impl->inner_map, key, value );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI locked_map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_get_Size( impl->inner_map, size );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI locked_map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *exists )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_HasKey( impl->inner_map, key, exists );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI locked_map_GetView( IMap_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **value )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = IMap_HSTRING_IInspectable_GetView( impl->inner_map, value );
    ReleaseSRWLockExclusive( &impl->lock );

    return hr;
}

static HRESULT WINAPI locked_map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value, boolean *replaced )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );
    struct map_notification notification;
    struct map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %p, value %p, replaced %p\n", iface, key, value, replaced );

    AcquireSRWLockExclusive( &impl->lock );
    if (FAILED(hr = locked_map_prepare( impl, key, &notification )))
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return hr;
    }
    hr = map_insert_entry( impl_from_IMap_HSTRING_IInspectable( impl->inner_map ), key, value, replaced, &old );
    if (SUCCEEDED(hr) && notification.count)
    {
        impl->notifying = TRUE;
        notification.args->change = *replaced ? CollectionChange_ItemChanged : CollectionChange_ItemInserted;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    locked_map_notify( impl, &notification, SUCCEEDED(hr) );
    /* the replaced value is released without the lock (B190), when the map takes changes again */
    map_entry_clear( &old );

    return hr;
}

static HRESULT WINAPI locked_map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );
    struct map_notification notification;
    struct map_entry old;
    HRESULT hr;

    TRACE( "iface %p, key %s\n", iface, debugstr_hstring( key ) );

    AcquireSRWLockExclusive( &impl->lock );
    if (FAILED(hr = locked_map_prepare( impl, key, &notification )))
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return hr;
    }
    hr = map_remove_entry( impl_from_IMap_HSTRING_IInspectable( impl->inner_map ), key, &old );
    if (SUCCEEDED(hr) && notification.count)
    {
        impl->notifying = TRUE;
        notification.args->change = CollectionChange_ItemRemoved;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    locked_map_notify( impl, &notification, SUCCEEDED(hr) );
    map_entry_clear( &old );

    return hr;
}

static HRESULT WINAPI locked_map_Clear( IMap_HSTRING_IInspectable *iface )
{
    struct locked_map *impl = locked_map_from_IMap_HSTRING_IInspectable( iface );
    struct map_notification notification;
    struct map_entry *entries;
    UINT32 size;
    HRESULT hr;

    TRACE( "iface %p\n", iface );

    AcquireSRWLockExclusive( &impl->lock );
    if (FAILED(hr = locked_map_prepare( impl, NULL, &notification )))
    {
        ReleaseSRWLockExclusive( &impl->lock );
        return hr;
    }
    map_take_entries( impl_from_IMap_HSTRING_IInspectable( impl->inner_map ), &entries, &size );
    /* one event for all of them, none for a map that was empty already */
    if (size && notification.count)
    {
        impl->notifying = TRUE;
        notification.args->change = CollectionChange_Reset;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    locked_map_notify( impl, &notification, size != 0 );
    map_entries_free( entries, size );

    return S_OK;
}

static const IMap_HSTRING_IInspectableVtbl locked_map_vtbl =
{
    /* IUnknown */
    locked_map_QueryInterface,
    locked_map_AddRef,
    locked_map_Release,
    /* IInspectable */
    locked_map_GetIids,
    locked_map_GetRuntimeClassName,
    locked_map_GetTrustLevel,
    /* IMap<HSTRING, IInspectable *> */
    locked_map_Lookup,
    locked_map_get_Size,
    locked_map_HasKey,
    locked_map_GetView,
    locked_map_Insert,
    locked_map_Remove,
    locked_map_Clear,
};

DEFINE_IINSPECTABLE_( locked_iterable, IIterable_IKeyValuePair_HSTRING_IInspectable, struct locked_map,
                      locked_map_from_IIterable_IKeyValuePair_HSTRING_IInspectable,
                      IIterable_IKeyValuePair_HSTRING_IInspectable_iface, impl->IInspectable_outer );

/* iterates a view (a copy) taken under the lock */
static HRESULT WINAPI locked_iterable_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                             IIterator_IKeyValuePair_HSTRING_IInspectable **value )
{
    struct locked_map *impl = locked_map_from_IIterable_IKeyValuePair_HSTRING_IInspectable( iface );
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

static const struct IIterable_IKeyValuePair_HSTRING_IInspectableVtbl locked_iterable_vtbl =
{
    locked_iterable_QueryInterface,
    locked_iterable_AddRef,
    locked_iterable_Release,
    /* IInspectable methods */
    locked_iterable_GetIids,
    locked_iterable_GetRuntimeClassName,
    locked_iterable_GetTrustLevel,
    /* IIterable<T> methods */
    locked_iterable_First,
};

HRESULT multi_threaded_map_create( const struct map_iids *iids, IInspectable *outer,
                                   IObservableMap_HSTRING_IInspectable *sender, IInspectable **out )
{
    struct locked_map *impl;
    HRESULT hr;

    TRACE( "iid %s, out %p.\n", debugstr_guid( iids->map ), out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IInspectable_iface.lpVtbl = &locked_map_inner_vtbl;
    impl->IMap_HSTRING_IInspectable_iface.lpVtbl = &locked_map_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &locked_iterable_vtbl;
    impl->IInspectable_outer = outer ? outer : &impl->IInspectable_iface;
    impl->iids = *iids;
    impl->ref = 1;
    impl->sender = sender;
    list_init( &impl->handlers );

    if (FAILED(hr = single_threaded_map_create( iids, impl->IInspectable_outer, &impl->inner )))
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
