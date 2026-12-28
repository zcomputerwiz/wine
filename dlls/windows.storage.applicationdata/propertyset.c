/*
 * PropertySet of the application data settings (WineExplorer UWP U1.4)
 *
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

#include "private.h"

#include "wine/debug.h"
#include "wine/weakref.h"

WINE_DEFAULT_DEBUG_CHANNEL(data);

/*
 * A map of strings to inspectable values that is also an IPropertySet: the values of an application data container
 * (LocalSettings.Values), and the ApplicationDataCompositeValue. A composite value keeps its entries here: only property
 * values, and copies of them, so that no object of the program is ever in one (Windows 11, BXAML-182). The
 * values of a container keep none: every call goes to the container's backend (applicationdata.c), which reads and
 * writes the one stored value, so that the processes of a package see each other's changes at once and none writes
 * back what it did not change (tests/uwp/u1_1 applications ViewSettings*, BXAML-63). The backend may refuse a value.
 *
 * Several objects can share a store: each Values of a container is a new object over the
 * container's store, with MapChanged handlers of its own (Windows 11: Values twice gives two objects, and a change
 * made through one does not raise the handlers of the other). A change raises the handlers of the object it was made
 * through at once, on the caller's thread, with null event arguments; Clear raises one event per entry and one more
 * (Windows 11, x64 and x86, tests/uwp/u1_1 mode appdata), and none for a composite value that is empty.
 */

struct entry
{
    struct list entry;
    HSTRING key;
    IInspectable *value;
    UINT32 bytes;       /* of the name and the value, as Windows counts them */
};

struct store
{
    LONG ref;
    CRITICAL_SECTION cs;
    struct list entries;
    UINT32 size, bytes;
    const struct property_set_backend *backend;    /* then there are no entries here: every call goes to it */
    void *context;
};

struct handler
{
    struct list entry;
    INT64 token;
    IMapChangedEventHandler_HSTRING_IInspectable *handler;
};

struct property_set
{
    IPropertySet IPropertySet_iface;
    IObservableMap_HSTRING_IInspectable IObservableMap_HSTRING_IInspectable_iface;
    IMap_HSTRING_IInspectable IMap_HSTRING_IInspectable_iface;
    IIterable_IKeyValuePair_HSTRING_IInspectable IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    struct weak_reference_source weak_reference_source;
    struct store *store;
    const WCHAR *class_name;
    SRWLOCK handlers_lock;
    struct list handlers;
    INT64 next_token;
};

static inline struct property_set *impl_from_IPropertySet( IPropertySet *iface )
{
    return CONTAINING_RECORD( iface, struct property_set, IPropertySet_iface );
}

static HRESULT WINAPI property_set_QueryInterface( IPropertySet *iface, REFIID iid, void **out )
{
    struct property_set *impl = impl_from_IPropertySet( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IPropertySet ))
        *out = &impl->IPropertySet_iface;
    else if (IsEqualGUID( iid, &IID_IObservableMap_HSTRING_IInspectable ))
        *out = &impl->IObservableMap_HSTRING_IInspectable_iface;
    else if (IsEqualGUID( iid, &IID_IMap_HSTRING_IInspectable ))
        *out = &impl->IMap_HSTRING_IInspectable_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_IKeyValuePair_HSTRING_IInspectable ))
        *out = &impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI property_set_AddRef( IPropertySet *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IPropertySet( iface )->weak_reference_source );
}

static void entry_free( struct entry *e )
{
    WindowsDeleteString( e->key );
    if (e->value) IInspectable_Release( e->value );
    free( e );
}

static void entries_free( struct list *entries )
{
    struct entry *e, *next;

    LIST_FOR_EACH_ENTRY_SAFE( e, next, entries, struct entry, entry )
    {
        list_remove( &e->entry );
        entry_free( e );
    }
}

static void store_release( struct store *store )
{
    if (InterlockedDecrement( &store->ref )) return;
    entries_free( &store->entries );
    store->cs.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection( &store->cs );
    free( store );
}

static ULONG WINAPI property_set_Release( IPropertySet *iface )
{
    struct property_set *impl = impl_from_IPropertySet( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );
    struct handler *h, *next;

    if (!ref)
    {
        LIST_FOR_EACH_ENTRY_SAFE( h, next, &impl->handlers, struct handler, entry )
        {
            list_remove( &h->entry );
            IMapChangedEventHandler_HSTRING_IInspectable_Release( h->handler );
            free( h );
        }
        store_release( impl->store );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI property_set_GetIids( IPropertySet *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI property_set_GetRuntimeClassName( IPropertySet *iface, HSTRING *name )
{
    struct property_set *impl = impl_from_IPropertySet( iface );

    return WindowsCreateString( impl->class_name, wcslen( impl->class_name ), name );
}

static HRESULT WINAPI property_set_GetTrustLevel( IPropertySet *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static const IPropertySetVtbl property_set_vtbl =
{
    property_set_QueryInterface,
    property_set_AddRef,
    property_set_Release,
    property_set_GetIids,
    property_set_GetRuntimeClassName,
    property_set_GetTrustLevel,
};

/* ---- the entries ------------------------------------------------------------------------------------- */

static struct entry *find_entry( struct store *store, HSTRING key )
{
    struct entry *e;
    const WCHAR *wanted = WindowsGetStringRawBuffer( key, NULL );

    LIST_FOR_EACH_ENTRY( e, &store->entries, struct entry, entry )
        if (!wcscmp( WindowsGetStringRawBuffer( e->key, NULL ), wanted )) return e;
    return NULL;
}

/* raises the MapChanged handlers of this object count times; called without the lock of the store, so that a
 * handler can read and change the settings */
static void raise_map_changed( struct property_set *impl, UINT32 count )
{
    IMapChangedEventHandler_HSTRING_IInspectable **handlers = NULL;
    UINT32 i, j, n = 0;
    struct handler *h;

    AcquireSRWLockExclusive( &impl->handlers_lock );
    if (!list_empty( &impl->handlers ) && (handlers = malloc( list_count( &impl->handlers ) * sizeof(*handlers) )))
    {
        LIST_FOR_EACH_ENTRY( h, &impl->handlers, struct handler, entry )
            IMapChangedEventHandler_HSTRING_IInspectable_AddRef( handlers[n++] = h->handler );
    }
    ReleaseSRWLockExclusive( &impl->handlers_lock );

    for (i = 0; i < count; i++)
        for (j = 0; j < n; j++)
            IMapChangedEventHandler_HSTRING_IInspectable_Invoke( handlers[j], &impl->IObservableMap_HSTRING_IInspectable_iface, NULL );
    for (j = 0; j < n; j++) IMapChangedEventHandler_HSTRING_IInspectable_Release( handlers[j] );
    free( handlers );
}

/* IObservableMap<HSTRING, IInspectable *> */

DEFINE_IINSPECTABLE( observable_map, IObservableMap_HSTRING_IInspectable, struct property_set, IPropertySet_iface )

static HRESULT WINAPI observable_map_add_MapChanged( IObservableMap_HSTRING_IInspectable *iface,
                                                     IMapChangedEventHandler_HSTRING_IInspectable *handler,
                                                     EventRegistrationToken *token )
{
    struct property_set *impl = impl_from_IObservableMap_HSTRING_IInspectable( iface );
    struct handler *h;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!handler) return E_INVALIDARG;
    if (!token) return E_POINTER;
    if (!(h = calloc( 1, sizeof(*h) ))) return E_OUTOFMEMORY;
    IMapChangedEventHandler_HSTRING_IInspectable_AddRef( h->handler = handler );
    AcquireSRWLockExclusive( &impl->handlers_lock );
    h->token = ++impl->next_token;
    list_add_tail( &impl->handlers, &h->entry );
    ReleaseSRWLockExclusive( &impl->handlers_lock );
    token->value = h->token;
    return S_OK;
}

static HRESULT WINAPI observable_map_remove_MapChanged( IObservableMap_HSTRING_IInspectable *iface, EventRegistrationToken token )
{
    struct property_set *impl = impl_from_IObservableMap_HSTRING_IInspectable( iface );
    struct handler *h, *found = NULL;

    TRACE( "iface %p, token %s.\n", iface, wine_dbgstr_longlong( token.value ) );

    AcquireSRWLockExclusive( &impl->handlers_lock );
    LIST_FOR_EACH_ENTRY( h, &impl->handlers, struct handler, entry )
    {
        if (h->token != token.value) continue;
        list_remove( &h->entry );
        found = h;
        break;
    }
    ReleaseSRWLockExclusive( &impl->handlers_lock );
    if (found)
    {
        IMapChangedEventHandler_HSTRING_IInspectable_Release( found->handler );
        free( found );
    }
    return S_OK;
}

static const IObservableMap_HSTRING_IInspectableVtbl observable_map_vtbl =
{
    observable_map_QueryInterface,
    observable_map_AddRef,
    observable_map_Release,
    observable_map_GetIids,
    observable_map_GetRuntimeClassName,
    observable_map_GetTrustLevel,
    observable_map_add_MapChanged,
    observable_map_remove_MapChanged,
};

/* IMap<HSTRING, IInspectable *> */

DEFINE_IINSPECTABLE( map, IMap_HSTRING_IInspectable, struct property_set, IPropertySet_iface )

static HRESULT WINAPI map_Lookup( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable **value )
{
    struct store *store = impl_from_IMap_HSTRING_IInspectable( iface )->store;
    struct entry *e;

    TRACE( "iface %p, key %s, value %p.\n", iface, debugstr_hstring( key ), value );

    if (!value) return E_POINTER;
    *value = NULL;
    /* a key never set gives null, not E_BOUNDS, for settings and composite values alike (Windows 11) */
    if (store->backend) return store->backend->lookup( store->context, WindowsGetStringRawBuffer( key, NULL ), value );
    if (!WindowsGetStringLen( key )) return HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME );
    EnterCriticalSection( &store->cs );
    if ((e = find_entry( store, key )) && (*value = e->value)) IInspectable_AddRef( *value );
    LeaveCriticalSection( &store->cs );
    return S_OK;
}

static void count_entry( void *context, const WCHAR *key, IInspectable *value )
{
    ++*(UINT32 *)context;
}

static HRESULT WINAPI map_get_Size( IMap_HSTRING_IInspectable *iface, UINT32 *size )
{
    struct store *store = impl_from_IMap_HSTRING_IInspectable( iface )->store;

    if (!size) return E_POINTER;
    *size = 0;
    /* the entries First would give: a stored value that cannot be read is in neither */
    if (store->backend) return store->backend->enumerate( store->context, count_entry, size );
    EnterCriticalSection( &store->cs );
    *size = store->size;
    LeaveCriticalSection( &store->cs );
    return S_OK;
}

static HRESULT WINAPI map_HasKey( IMap_HSTRING_IInspectable *iface, HSTRING key, boolean *found )
{
    struct store *store = impl_from_IMap_HSTRING_IInspectable( iface )->store;

    if (!found) return E_POINTER;
    if (store->backend)
    {
        IInspectable *value = NULL;
        HRESULT hr = store->backend->lookup( store->context, WindowsGetStringRawBuffer( key, NULL ), &value );

        *found = value != NULL;
        if (value) IInspectable_Release( value );
        return hr;
    }
    *found = FALSE;
    if (!WindowsGetStringLen( key )) return HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME );
    EnterCriticalSection( &store->cs );
    *found = find_entry( store, key ) != NULL;
    LeaveCriticalSection( &store->cs );
    return S_OK;
}

static HRESULT WINAPI map_GetView( IMap_HSTRING_IInspectable *iface, IMapView_HSTRING_IInspectable **view )
{
    FIXME( "iface %p, view %p stub!\n", iface, view );
    return E_NOTIMPL;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key );

/* takes over the reference to the value; *old is the one that was there */
static HRESULT store_put( struct store *store, HSTRING key, IInspectable *value, UINT32 bytes, IInspectable **old )
{
    HRESULT hr = S_OK;
    struct entry *e;
    UINT32 others;

    *old = NULL;
    EnterCriticalSection( &store->cs );
    e = find_entry( store, key );
    others = store->bytes - (e ? e->bytes : 0);
    if (others + bytes + 8 > MAX_COMPOSITE_SIZE)
        hr = HRESULT_FROM_WIN32( ERROR_STATE_COMPOSITE_SETTING_VALUE_SIZE_LIMIT_EXCEEDED );
    else if (!e)
    {
        if (!(e = calloc( 1, sizeof(*e) ))) hr = E_OUTOFMEMORY;
        else if (FAILED(hr = WindowsDuplicateString( key, &e->key ))) free( e );
        else
        {
            list_add_tail( &store->entries, &e->entry );
            store->size++;
        }
    }
    if (SUCCEEDED(hr))
    {
        *old = e->value;
        e->value = value;
        e->bytes = bytes;
        store->bytes = others + bytes;
    }
    LeaveCriticalSection( &store->cs );
    return hr;
}

static HRESULT WINAPI map_Insert( IMap_HSTRING_IInspectable *iface, HSTRING key, IInspectable *value, boolean *replaced )
{
    struct property_set *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct store *store = impl->store;
    IInspectable *old = NULL, *copy;
    HRESULT hr = S_OK;
    boolean was_there;
    UINT32 bytes;

    TRACE( "iface %p, key %s, value %p, replaced %p.\n", iface, debugstr_hstring( key ), value, replaced );

    if (!value)
    {
        /* null takes the entry away; whether there was one or not settings say TRUE (Windows 10 19045), and a composite
         * value FALSE (Windows 11) */
        hr = map_Remove( iface, key );
        if (FAILED(hr) && hr != E_BOUNDS) return hr;
        if (replaced) *replaced = !!store->backend;
        return S_OK;
    }
    if (store->backend)
    {
        /* the backend can refuse the value (a type that cannot be stored); then nothing has changed */
        was_there = FALSE;
        hr = store->backend->insert( store->context, WindowsGetStringRawBuffer( key, NULL ), value, &was_there );
        if (SUCCEEDED(hr))
        {
            if (replaced) *replaced = was_there;
            raise_map_changed( impl, 1 );
        }
        return hr;
    }
    if (FAILED(hr = composite_entry_copy( WindowsGetStringRawBuffer( key, NULL ), value, &copy, &bytes ))) return hr;
    if (FAILED(hr = store_put( store, key, copy, bytes, &old ))) old = copy;    /* not taken: the old value stays */
    if (old) IInspectable_Release( old );
    if (FAILED(hr)) return hr;
    if (replaced) *replaced = TRUE;     /* also for a new name (Windows 11) */
    raise_map_changed( impl, 1 );
    return hr;
}

static HRESULT WINAPI map_Remove( IMap_HSTRING_IInspectable *iface, HSTRING key )
{
    struct property_set *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct store *store = impl->store;
    struct entry *e;
    HRESULT hr = S_OK;

    TRACE( "iface %p, key %s.\n", iface, debugstr_hstring( key ) );

    if (store->backend)
    {
        if (SUCCEEDED(hr = store->backend->remove( store->context, WindowsGetStringRawBuffer( key, NULL ) )))
            raise_map_changed( impl, 1 );
        return hr;
    }
    if (!WindowsGetStringLen( key )) return HRESULT_FROM_WIN32( ERROR_BAD_PATHNAME );
    EnterCriticalSection( &store->cs );
    if ((e = find_entry( store, key )))
    {
        list_remove( &e->entry );
        store->size--;
        store->bytes -= e->bytes;
    }
    LeaveCriticalSection( &store->cs );
    if (e) entry_free( e );
    raise_map_changed( impl, 1 );   /* also for a name that is not there (Windows 11) */
    return S_OK;
}

static HRESULT WINAPI map_Clear( IMap_HSTRING_IInspectable *iface )
{
    struct property_set *impl = impl_from_IMap_HSTRING_IInspectable( iface );
    struct list entries = LIST_INIT( entries );
    struct store *store = impl->store;
    UINT32 count;

    TRACE( "iface %p.\n", iface );

    if (store->backend)
    {
        HRESULT hr;

        count = 0;
        if (FAILED(hr = store->backend->clear( store->context, &count ))) return hr;
        raise_map_changed( impl, count + 1 );
        return S_OK;
    }
    EnterCriticalSection( &store->cs );
    count = store->size ? store->size + 1 : 0;
    list_move_tail( &entries, &store->entries );
    store->size = store->bytes = 0;
    LeaveCriticalSection( &store->cs );
    entries_free( &entries );
    raise_map_changed( impl, count );
    return S_OK;
}

static const IMap_HSTRING_IInspectableVtbl map_vtbl =
{
    map_QueryInterface,
    map_AddRef,
    map_Release,
    map_GetIids,
    map_GetRuntimeClassName,
    map_GetTrustLevel,
    map_Lookup,
    map_get_Size,
    map_HasKey,
    map_GetView,
    map_Insert,
    map_Remove,
    map_Clear,
};

/* IKeyValuePair<HSTRING, IInspectable *> and the iterator over a snapshot of the entries */

struct pair
{
    IKeyValuePair_HSTRING_IInspectable IKeyValuePair_iface;
    LONG ref;
    HSTRING key;
    IInspectable *value;
};

static inline struct pair *impl_from_IKeyValuePair( IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct pair, IKeyValuePair_iface );
}

static HRESULT WINAPI pair_QueryInterface( IKeyValuePair_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IKeyValuePair_HSTRING_IInspectable ))
    {
        *out = iface;
        IKeyValuePair_HSTRING_IInspectable_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI pair_AddRef( IKeyValuePair_HSTRING_IInspectable *iface )
{
    return InterlockedIncrement( &impl_from_IKeyValuePair( iface )->ref );
}

static ULONG WINAPI pair_Release( IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct pair *impl = impl_from_IKeyValuePair( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->key );
        if (impl->value) IInspectable_Release( impl->value );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI pair_GetIids( IKeyValuePair_HSTRING_IInspectable *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_GetRuntimeClassName( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI pair_GetTrustLevel( IKeyValuePair_HSTRING_IInspectable *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI pair_get_Key( IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *key )
{
    return WindowsDuplicateString( impl_from_IKeyValuePair( iface )->key, key );
}

static HRESULT WINAPI pair_get_Value( IKeyValuePair_HSTRING_IInspectable *iface, IInspectable **value )
{
    struct pair *impl = impl_from_IKeyValuePair( iface );

    if ((*value = impl->value)) IInspectable_AddRef( *value );
    return S_OK;
}

static const IKeyValuePair_HSTRING_IInspectableVtbl pair_vtbl =
{
    pair_QueryInterface,
    pair_AddRef,
    pair_Release,
    pair_GetIids,
    pair_GetRuntimeClassName,
    pair_GetTrustLevel,
    pair_get_Key,
    pair_get_Value,
};

struct iterator
{
    IIterator_IKeyValuePair_HSTRING_IInspectable IIterator_iface;
    LONG ref;
    struct pair **pairs;
    UINT32 count, position;
};

static inline struct iterator *impl_from_IIterator( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct iterator, IIterator_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_IKeyValuePair_HSTRING_IInspectable ))
    {
        *out = iface;
        IIterator_IKeyValuePair_HSTRING_IInspectable_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    return InterlockedIncrement( &impl_from_IIterator( iface )->ref );
}

static ULONG WINAPI iterator_Release( IIterator_IKeyValuePair_HSTRING_IInspectable *iface )
{
    struct iterator *impl = impl_from_IIterator( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) IKeyValuePair_HSTRING_IInspectable_Release( &impl->pairs[i]->IKeyValuePair_iface );
        free( impl->pairs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, ULONG *count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, HSTRING *name )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_IKeyValuePair_HSTRING_IInspectable *iface,
                                            IKeyValuePair_HSTRING_IInspectable **value )
{
    struct iterator *impl = impl_from_IIterator( iface );

    if (impl->position >= impl->count) return E_BOUNDS;
    IKeyValuePair_HSTRING_IInspectable_AddRef( *value = &impl->pairs[impl->position]->IKeyValuePair_iface );
    return S_OK;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator( iface );

    *value = impl->position < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator( iface );

    if (impl->position < impl->count) impl->position++;
    *value = impl->position < impl->count;
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_IKeyValuePair_HSTRING_IInspectable *iface, UINT32 size,
                                        IKeyValuePair_HSTRING_IInspectable **items, UINT32 *actual )
{
    struct iterator *impl = impl_from_IIterator( iface );
    UINT32 n = 0;

    while (n < size && impl->position < impl->count)
    {
        IKeyValuePair_HSTRING_IInspectable_AddRef( items[n++] = &impl->pairs[impl->position++]->IKeyValuePair_iface );
    }
    *actual = n;
    return S_OK;
}

static const IIterator_IKeyValuePair_HSTRING_IInspectableVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

/* IIterable<IKeyValuePair<HSTRING, IInspectable *> *> */

struct collect
{
    struct iterator *it;
    UINT32 capacity;
    HRESULT hr;
};

/* one more pair of the snapshot an iterator walks */
static void collect_pair( void *context, const WCHAR *key, IInspectable *value )
{
    struct collect *collect = context;
    struct iterator *it = collect->it;
    struct pair *pair;

    if (FAILED(collect->hr)) return;
    if (it->count == collect->capacity)
    {
        UINT32 capacity = collect->capacity ? collect->capacity * 2 : 16;
        struct pair **pairs = realloc( it->pairs, capacity * sizeof(*pairs) );

        if (!pairs) { collect->hr = E_OUTOFMEMORY; return; }
        it->pairs = pairs;
        collect->capacity = capacity;
    }
    if (!(pair = calloc( 1, sizeof(*pair) ))) { collect->hr = E_OUTOFMEMORY; return; }
    pair->IKeyValuePair_iface.lpVtbl = &pair_vtbl;
    pair->ref = 1;
    if (FAILED(collect->hr = WindowsCreateString( key, wcslen( key ), &pair->key ))) { free( pair ); return; }
    if ((pair->value = value)) IInspectable_AddRef( value );
    it->pairs[it->count++] = pair;
}

DEFINE_IINSPECTABLE( iterable, IIterable_IKeyValuePair_HSTRING_IInspectable, struct property_set, IPropertySet_iface )

static HRESULT WINAPI iterable_First( IIterable_IKeyValuePair_HSTRING_IInspectable *iface,
                                      IIterator_IKeyValuePair_HSTRING_IInspectable **iterator )
{
    struct store *store = impl_from_IIterable_IKeyValuePair_HSTRING_IInspectable( iface )->store;
    struct collect collect = { NULL, 0, S_OK };
    struct iterator *it;
    struct entry *e;
    HRESULT hr;

    if (!(it = calloc( 1, sizeof(*it) ))) return E_OUTOFMEMORY;
    it->IIterator_iface.lpVtbl = &iterator_vtbl;
    it->ref = 1;
    collect.it = it;
    if (store->backend) hr = store->backend->enumerate( store->context, collect_pair, &collect );
    else
    {
        hr = S_OK;
        EnterCriticalSection( &store->cs );
        LIST_FOR_EACH_ENTRY( e, &store->entries, struct entry, entry )
            collect_pair( &collect, WindowsGetStringRawBuffer( e->key, NULL ), e->value );
        LeaveCriticalSection( &store->cs );
    }
    if (SUCCEEDED(hr)) hr = collect.hr;
    if (FAILED(hr))
    {
        IIterator_IKeyValuePair_HSTRING_IInspectable_Release( &it->IIterator_iface );
        return hr;
    }
    *iterator = &it->IIterator_iface;
    return S_OK;
}

static const IIterable_IKeyValuePair_HSTRING_IInspectableVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    iterable_First,
};

/* ---- creation and the access of the owner ------------------------------------------------------------ */

static HRESULT object_create( struct store *store, const WCHAR *class_name, IPropertySet **out )
{
    struct property_set *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IPropertySet_iface.lpVtbl = &property_set_vtbl;
    impl->IObservableMap_HSTRING_IInspectable_iface.lpVtbl = &observable_map_vtbl;
    impl->IMap_HSTRING_IInspectable_iface.lpVtbl = &map_vtbl;
    impl->IIterable_IKeyValuePair_HSTRING_IInspectable_iface.lpVtbl = &iterable_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IPropertySet_iface )))
    {
        free( impl );
        return hr;
    }
    impl->store = store;
    impl->class_name = class_name;
    InitializeSRWLock( &impl->handlers_lock );
    list_init( &impl->handlers );
    InterlockedIncrement( &store->ref );
    *out = &impl->IPropertySet_iface;
    return S_OK;
}

HRESULT property_set_create( const WCHAR *class_name, const struct property_set_backend *backend, void *context,
                             IPropertySet **out )
{
    struct store *store;
    HRESULT hr;

    if (!(store = calloc( 1, sizeof(*store) ))) return E_OUTOFMEMORY;
    store->ref = 1;
    store->backend = backend;
    store->context = context;
    list_init( &store->entries );
    InitializeCriticalSectionEx( &store->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    store->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": store.cs");
    hr = object_create( store, class_name, out );
    store_release( store );
    return hr;
}

/* another object over the entries of a set, with handlers of its own (the Values of a container) */
HRESULT property_set_create_view( IPropertySet *iface, IPropertySet **out )
{
    struct property_set *impl = impl_from_IPropertySet( iface );

    return object_create( impl->store, impl->class_name, out );
}

/* no handler is raised: the owner fills a set of its own (a composite value read from the settings) */
HRESULT property_set_load( IPropertySet *iface, HSTRING key, IInspectable *value )
{
    struct store *store = impl_from_IPropertySet( iface )->store;
    IInspectable *old;
    UINT32 bytes;
    HRESULT hr;

    if (store->backend) return E_NOTIMPL;
    if (FAILED(hr = composite_entry_copy( WindowsGetStringRawBuffer( key, NULL ), value, NULL, &bytes ))) return hr;
    IInspectable_AddRef( value );
    if (FAILED(hr = store_put( store, key, value, bytes, &old ))) old = value;
    if (old) IInspectable_Release( old );
    return hr;
}

/* Many classes are an IPropertySet, also of the program: only one of this file has a store. The values of a container are
 * no composite value either. */
IPropertySet *property_set_get_composite( IInspectable *value )
{
    IPropertySet *set;

    if (FAILED(IInspectable_QueryInterface( value, &IID_IPropertySet, (void **)&set ))) return NULL;
    if (set->lpVtbl == &property_set_vtbl && !impl_from_IPropertySet( set )->store->backend) return set;
    IPropertySet_Release( set );
    return NULL;
}

/* the entries at this moment, for the owner to write them; the keys and values are the set's own, not referenced. The
 * callback runs under the lock of a composite value: what it asks are property values of ours, never the program's. */
void property_set_enum( IPropertySet *iface, property_set_enum_callback enumerate, void *context )
{
    struct store *store = impl_from_IPropertySet( iface )->store;
    struct entry *e;

    if (store->backend)
    {
        store->backend->enumerate( store->context, enumerate, context );
        return;
    }
    EnterCriticalSection( &store->cs );
    LIST_FOR_EACH_ENTRY( e, &store->entries, struct entry, entry )
        enumerate( context, WindowsGetStringRawBuffer( e->key, NULL ), e->value );
    LeaveCriticalSection( &store->cs );
}
