/* WinRT Windows.UI.Input.Inking collections and event handlers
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

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(inking);

const struct vector_iids stroke_vector_iids =
{
    .view = &IID_IVectorView_InkStroke,
    .iterable = &IID_IIterable_InkStroke,
    .iterator = &IID_IIterator_InkStroke,
};

const struct vector_iids recognition_vector_iids =
{
    .view = &IID_IVectorView_InkRecognitionResult,
    .iterable = &IID_IIterable_InkRecognitionResult,
    .iterator = &IID_IIterator_InkRecognitionResult,
};

/* the iterator of a view */

struct iterator
{
    IIterator_IInspectable IIterator_IInspectable_iface;
    const GUID *iid;
    LONG ref;

    IVectorView_IInspectable *view;
    UINT32 index;
    UINT32 size;
};

static inline struct iterator *impl_from_IIterator_IInspectable( IIterator_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct iterator, IIterator_IInspectable_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_IInspectable *iface, REFIID iid, void **out )
{
    struct iterator *impl = impl_from_IIterator_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, impl->iid ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_IInspectable_iface) );
        return S_OK;
    }

    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_IInspectable *iface )
{
    struct iterator *impl = impl_from_IIterator_IInspectable( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI iterator_Release( IIterator_IInspectable *iface )
{
    struct iterator *impl = impl_from_IIterator_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_IInspectable_Release( impl->view );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_get_Current( IIterator_IInspectable *iface, IInspectable **value )
{
    struct iterator *impl = impl_from_IIterator_IInspectable( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return IVectorView_IInspectable_GetAt( impl->view, impl->index, value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator_IInspectable( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->index < impl->size;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_IInspectable *iface, boolean *value )
{
    struct iterator *impl = impl_from_IIterator_IInspectable( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    if (impl->index < impl->size) impl->index++;
    return IIterator_IInspectable_get_HasCurrent( iface, value );
}

static HRESULT WINAPI iterator_GetMany( IIterator_IInspectable *iface, UINT32 items_size, IInspectable **items, UINT32 *count )
{
    struct iterator *impl = impl_from_IIterator_IInspectable( iface );
    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );
    return IVectorView_IInspectable_GetMany( impl->view, impl->index, items_size, items, count );
}

static const struct IIterator_IInspectableVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<T> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

/* the view */

struct vector_view
{
    IVectorView_IInspectable IVectorView_IInspectable_iface;
    IIterable_IInspectable IIterable_IInspectable_iface;
    struct vector_iids iids;
    LONG ref;

    UINT32 size;
    IInspectable *elements[];
};

static inline struct vector_view *impl_from_IVectorView_IInspectable( IVectorView_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct vector_view, IVectorView_IInspectable_iface );
}

static HRESULT WINAPI vector_view_QueryInterface( IVectorView_IInspectable *iface, REFIID iid, void **out )
{
    struct vector_view *impl = impl_from_IVectorView_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, impl->iids.view ))
    {
        IInspectable_AddRef( (*out = &impl->IVectorView_IInspectable_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI vector_view_AddRef( IVectorView_IInspectable *iface )
{
    struct vector_view *impl = impl_from_IVectorView_IInspectable( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI vector_view_Release( IVectorView_IInspectable *iface )
{
    struct vector_view *impl = impl_from_IVectorView_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->size; i++) IInspectable_Release( impl->elements[i] );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI vector_view_GetIids( IVectorView_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_view_GetRuntimeClassName( IVectorView_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_view_GetTrustLevel( IVectorView_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_view_GetAt( IVectorView_IInspectable *iface, UINT32 index, IInspectable **value )
{
    struct vector_view *impl = impl_from_IVectorView_IInspectable( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->size) return E_BOUNDS;
    IInspectable_AddRef( (*value = impl->elements[index]) );
    return S_OK;
}

static HRESULT WINAPI vector_view_get_Size( IVectorView_IInspectable *iface, UINT32 *value )
{
    struct vector_view *impl = impl_from_IVectorView_IInspectable( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI vector_view_IndexOf( IVectorView_IInspectable *iface, IInspectable *element, UINT32 *index, boolean *found )
{
    struct vector_view *impl = impl_from_IVectorView_IInspectable( iface );
    UINT32 i;

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    for (i = 0; i < impl->size; i++) if (impl->elements[i] == element) break;
    *found = i < impl->size;
    *index = *found ? i : 0;
    return S_OK;
}

static HRESULT WINAPI vector_view_GetMany( IVectorView_IInspectable *iface, UINT32 start, UINT32 items_size,
                                           IInspectable **items, UINT32 *count )
{
    struct vector_view *impl = impl_from_IVectorView_IInspectable( iface );
    UINT32 i;

    TRACE( "iface %p, start %u, items_size %u, items %p, count %p.\n", iface, start, items_size, items, count );

    *count = 0;
    if (start >= impl->size) return S_OK;
    for (i = start; i < impl->size && *count < items_size; i++)
        IInspectable_AddRef( (items[(*count)++] = impl->elements[i]) );
    return S_OK;
}

static const struct IVectorView_IInspectableVtbl vector_view_vtbl =
{
    vector_view_QueryInterface,
    vector_view_AddRef,
    vector_view_Release,
    /* IInspectable methods */
    vector_view_GetIids,
    vector_view_GetRuntimeClassName,
    vector_view_GetTrustLevel,
    /* IVectorView<T> methods */
    vector_view_GetAt,
    vector_view_get_Size,
    vector_view_IndexOf,
    vector_view_GetMany,
};

DEFINE_IINSPECTABLE( iterable, IIterable_IInspectable, struct vector_view, IVectorView_IInspectable_iface )

static HRESULT WINAPI iterable_First( IIterable_IInspectable *iface, IIterator_IInspectable **value )
{
    struct vector_view *impl = impl_from_IIterable_IInspectable( iface );
    struct iterator *iter;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_IInspectable_iface.lpVtbl = &iterator_vtbl;
    iter->iid = impl->iids.iterator;
    iter->ref = 1;
    IVectorView_IInspectable_AddRef( (iter->view = &impl->IVectorView_IInspectable_iface) );
    iter->size = impl->size;

    *value = &iter->IIterator_IInspectable_iface;
    return S_OK;
}

static const struct IIterable_IInspectableVtbl iterable_vtbl =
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

HRESULT vector_view_create( const struct vector_iids *iids, IInspectable **elements, UINT32 count, void **out )
{
    struct vector_view *impl;
    UINT32 i;

    if (!(impl = calloc( 1, offsetof( struct vector_view, elements[count] ) ))) return E_OUTOFMEMORY;
    impl->IVectorView_IInspectable_iface.lpVtbl = &vector_view_vtbl;
    impl->IIterable_IInspectable_iface.lpVtbl = &iterable_vtbl;
    impl->iids = *iids;
    impl->ref = 1;
    impl->size = count;
    for (i = 0; i < count; i++) IInspectable_AddRef( (impl->elements[i] = elements[i]) );

    *out = &impl->IVectorView_IInspectable_iface;
    return S_OK;
}

/* event handlers */

struct event_entry
{
    struct list entry;
    EventRegistrationToken token;
    IUnknown *handler;
};

static LONG64 next_token;

void event_handlers_init( struct event_handlers *handlers )
{
    list_init( &handlers->entries );
}

HRESULT event_handlers_add( struct event_handlers *handlers, IUnknown *handler, EventRegistrationToken *token )
{
    struct event_entry *entry;

    if (!handler) return E_INVALIDARG;
    if (!(entry = calloc( 1, sizeof(*entry) ))) return E_OUTOFMEMORY;
    entry->token.value = InterlockedIncrement64( &next_token );
    entry->handler = handler;
    IUnknown_AddRef( handler );
    list_add_tail( &handlers->entries, &entry->entry );
    *token = entry->token;
    return S_OK;
}

/* a token that is not registered (removed twice) is accepted, as on Windows */
HRESULT event_handlers_remove( struct event_handlers *handlers, EventRegistrationToken token )
{
    struct event_entry *entry;

    LIST_FOR_EACH_ENTRY( entry, &handlers->entries, struct event_entry, entry )
    {
        if (entry->token.value != token.value) continue;
        list_remove( &entry->entry );
        IUnknown_Release( entry->handler );
        free( entry );
        break;
    }
    return S_OK;
}

/* a vector its user may change (the new points of a wet stroke update) */

struct vector
{
    IVector_IInspectable IVector_IInspectable_iface;
    IIterable_IInspectable IIterable_IInspectable_iface;
    const GUID *iid;
    struct vector_iids iids;
    LONG ref;

    UINT32 size;
    UINT32 capacity;
    IInspectable **elements;
};

static inline struct vector *impl_from_IVector_IInspectable( IVector_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct vector, IVector_IInspectable_iface );
}

static HRESULT WINAPI vector_QueryInterface( IVector_IInspectable *iface, REFIID iid, void **out )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, impl->iid ))
    {
        IInspectable_AddRef( (*out = &impl->IVector_IInspectable_iface) );
        return S_OK;
    }
    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IInspectable_iface) );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI vector_AddRef( IVector_IInspectable *iface )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI vector_Release( IVector_IInspectable *iface )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->size; i++) IInspectable_Release( impl->elements[i] );
        free( impl->elements );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI vector_GetIids( IVector_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_GetRuntimeClassName( IVector_IInspectable *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_GetTrustLevel( IVector_IInspectable *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_GetAt( IVector_IInspectable *iface, UINT32 index, IInspectable **value )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->size) return E_BOUNDS;
    IInspectable_AddRef( (*value = impl->elements[index]) );
    return S_OK;
}

static HRESULT WINAPI vector_get_Size( IVector_IInspectable *iface, UINT32 *value )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI vector_GetView( IVector_IInspectable *iface, IVectorView_IInspectable **value )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return vector_view_create( &impl->iids, impl->elements, impl->size, (void **)value );
}

static HRESULT WINAPI vector_IndexOf( IVector_IInspectable *iface, IInspectable *element, UINT32 *index, boolean *found )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    UINT32 i;

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    for (i = 0; i < impl->size; i++) if (impl->elements[i] == element) break;
    *found = i < impl->size;
    *index = *found ? i : 0;
    return S_OK;
}

static HRESULT WINAPI vector_SetAt( IVector_IInspectable *iface, UINT32 index, IInspectable *value )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (index >= impl->size) return E_BOUNDS;
    if (!value) return E_POINTER;
    IInspectable_AddRef( value );
    IInspectable_Release( impl->elements[index] );
    impl->elements[index] = value;
    return S_OK;
}

static HRESULT WINAPI vector_InsertAt( IVector_IInspectable *iface, UINT32 index, IInspectable *value )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    IInspectable **elements;
    UINT32 capacity;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (index > impl->size) return E_BOUNDS;
    if (!value) return E_POINTER;
    if (impl->size == impl->capacity)
    {
        capacity = max( 8, impl->capacity * 2 );
        if (!(elements = realloc( impl->elements, capacity * sizeof(*elements) ))) return E_OUTOFMEMORY;
        impl->elements = elements;
        impl->capacity = capacity;
    }
    memmove( impl->elements + index + 1, impl->elements + index, (impl->size - index) * sizeof(*impl->elements) );
    IInspectable_AddRef( (impl->elements[index] = value) );
    impl->size++;
    return S_OK;
}

static HRESULT WINAPI vector_RemoveAt( IVector_IInspectable *iface, UINT32 index )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );

    TRACE( "iface %p, index %u.\n", iface, index );

    if (index >= impl->size) return E_BOUNDS;
    IInspectable_Release( impl->elements[index] );
    memmove( impl->elements + index, impl->elements + index + 1, (impl->size - index - 1) * sizeof(*impl->elements) );
    impl->size--;
    return S_OK;
}

static HRESULT WINAPI vector_Append( IVector_IInspectable *iface, IInspectable *value )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return IVector_IInspectable_InsertAt( iface, impl->size, value );
}

static HRESULT WINAPI vector_RemoveAtEnd( IVector_IInspectable *iface )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    TRACE( "iface %p.\n", iface );
    if (!impl->size) return E_BOUNDS;
    return IVector_IInspectable_RemoveAt( iface, impl->size - 1 );
}

static HRESULT WINAPI vector_Clear( IVector_IInspectable *iface )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );

    TRACE( "iface %p.\n", iface );

    while (impl->size) IInspectable_Release( impl->elements[--impl->size] );
    return S_OK;
}

static HRESULT WINAPI vector_GetMany( IVector_IInspectable *iface, UINT32 start, UINT32 items_size,
                                      IInspectable **items, UINT32 *count )
{
    struct vector *impl = impl_from_IVector_IInspectable( iface );
    UINT32 i;

    TRACE( "iface %p, start %u, items_size %u, items %p, count %p.\n", iface, start, items_size, items, count );

    *count = 0;
    if (start >= impl->size) return S_OK;
    for (i = start; i < impl->size && *count < items_size; i++)
        IInspectable_AddRef( (items[(*count)++] = impl->elements[i]) );
    return S_OK;
}

static HRESULT WINAPI vector_ReplaceAll( IVector_IInspectable *iface, UINT32 count, IInspectable **items )
{
    HRESULT hr = S_OK;
    UINT32 i;

    TRACE( "iface %p, count %u, items %p.\n", iface, count, items );

    IVector_IInspectable_Clear( iface );
    for (i = 0; SUCCEEDED(hr) && i < count; i++) hr = IVector_IInspectable_Append( iface, items[i] );
    return hr;
}

static const struct IVector_IInspectableVtbl vector_vtbl =
{
    vector_QueryInterface,
    vector_AddRef,
    vector_Release,
    /* IInspectable methods */
    vector_GetIids,
    vector_GetRuntimeClassName,
    vector_GetTrustLevel,
    /* IVector<T> methods */
    vector_GetAt,
    vector_get_Size,
    vector_GetView,
    vector_IndexOf,
    vector_SetAt,
    vector_InsertAt,
    vector_RemoveAt,
    vector_Append,
    vector_RemoveAtEnd,
    vector_Clear,
    vector_GetMany,
    vector_ReplaceAll,
};

DEFINE_IINSPECTABLE_( vector_iterable, IIterable_IInspectable, struct vector, vector_from_IIterable_IInspectable,
                      IIterable_IInspectable_iface, &impl->IVector_IInspectable_iface )

/* iterates over a snapshot of the elements */
static HRESULT WINAPI vector_iterable_First( IIterable_IInspectable *iface, IIterator_IInspectable **value )
{
    struct vector *impl = vector_from_IIterable_IInspectable( iface );
    IVectorView_IInspectable *view;
    IIterable_IInspectable *iterable;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = vector_view_create( &impl->iids, impl->elements, impl->size, (void **)&view ))) return hr;
    hr = IVectorView_IInspectable_QueryInterface( view, impl->iids.iterable, (void **)&iterable );
    IVectorView_IInspectable_Release( view );
    if (FAILED(hr)) return hr;
    hr = IIterable_IInspectable_First( iterable, value );
    IIterable_IInspectable_Release( iterable );
    return hr;
}

static const struct IIterable_IInspectableVtbl vector_iterable_vtbl =
{
    vector_iterable_QueryInterface,
    vector_iterable_AddRef,
    vector_iterable_Release,
    /* IInspectable methods */
    vector_iterable_GetIids,
    vector_iterable_GetRuntimeClassName,
    vector_iterable_GetTrustLevel,
    /* IIterable<T> methods */
    vector_iterable_First,
};

HRESULT vector_create( const GUID *iid, const struct vector_iids *iids, IInspectable **elements, UINT32 count, void **out )
{
    struct vector *impl;
    UINT32 i;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVector_IInspectable_iface.lpVtbl = &vector_vtbl;
    impl->IIterable_IInspectable_iface.lpVtbl = &vector_iterable_vtbl;
    impl->iid = iid;
    impl->iids = *iids;
    impl->ref = 1;
    if (count && !(impl->elements = malloc( count * sizeof(*impl->elements) )))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    impl->capacity = count;
    impl->size = count;
    for (i = 0; i < count; i++) IInspectable_AddRef( (impl->elements[i] = elements[i]) );

    *out = &impl->IVector_IInspectable_iface;
    return S_OK;
}

HRESULT vector_get_elements( void *vector, IInspectable ***elements, UINT32 *count )
{
    struct vector *impl = impl_from_IVector_IInspectable( vector );
    UINT32 i;

    *count = 0;
    *elements = NULL;
    if (!impl->size) return S_OK;
    if (!(*elements = malloc( impl->size * sizeof(**elements) ))) return E_OUTOFMEMORY;
    for (i = 0; i < impl->size; i++) IInspectable_AddRef( ((*elements)[i] = impl->elements[i]) );
    *count = impl->size;
    return S_OK;
}

/* every ITypedEventHandler<TSender, TResult> has this layout */
typedef struct typed_handler typed_handler;
struct typed_handler_vtbl
{
    HRESULT (WINAPI *QueryInterface)( typed_handler *iface, REFIID iid, void **out );
    ULONG (WINAPI *AddRef)( typed_handler *iface );
    ULONG (WINAPI *Release)( typed_handler *iface );
    HRESULT (WINAPI *Invoke)( typed_handler *iface, IInspectable *sender, IInspectable *args );
};
struct typed_handler
{
    const struct typed_handler_vtbl *lpVtbl;
};

void event_handlers_invoke( struct event_handlers *handlers, CRITICAL_SECTION *cs, IInspectable *sender, IInspectable *args )
{
    struct event_entry *entry;
    IUnknown **snapshot = NULL;
    UINT32 i, count = 0;
    HRESULT hr;

    EnterCriticalSection( cs );
    count = list_count( &handlers->entries );
    if (count && (snapshot = calloc( count, sizeof(*snapshot) )))
    {
        i = 0;
        LIST_FOR_EACH_ENTRY( entry, &handlers->entries, struct event_entry, entry )
        {
            snapshot[i] = entry->handler;
            IUnknown_AddRef( snapshot[i] );
            i++;
        }
    }
    LeaveCriticalSection( cs );
    if (!snapshot) return;

    for (i = 0; i < count; i++)
    {
        typed_handler *handler = (typed_handler *)snapshot[i];
        if (FAILED(hr = handler->lpVtbl->Invoke( handler, sender, args ))) WARN( "handler %p failed, hr %#lx.\n", handler, hr );
        IUnknown_Release( snapshot[i] );
    }
    free( snapshot );
}

void event_handlers_clear( struct event_handlers *handlers )
{
    struct event_entry *entry, *next;

    LIST_FOR_EACH_ENTRY_SAFE( entry, next, &handlers->entries, struct event_entry, entry )
    {
        list_remove( &entry->entry );
        IUnknown_Release( entry->handler );
        free( entry );
    }
}
