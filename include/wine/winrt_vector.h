/*
 * Shared WinRT vector, vector view, and iterator helpers (IVector<T>, IVectorView<T>, IIterable<T>, IIterator<T>)
 * for HSTRING and interface (IInspectable-compatible) elements.
 *
 * Copyright 2022 Bernhard Kölbl for CodeWeavers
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

#ifndef __WINE_WINE_WINRT_VECTOR_H
#define __WINE_WINE_WINRT_VECTOR_H

/*
 * Include after windows.foundation.h with COBJMACROS and WIDL_using_Windows_Foundation(_Collections) defined,
 * and after wine/debug.h with a default debug channel (or define WINRT_VECTOR_HSTRING / WINRT_VECTOR_INSPECTABLE /
 * WINRT_VECTOR_UINT32 to select which implementations are emitted in this translation unit; emitting only what is used avoids
 * unused-function warnings).
 *
 * Semantics:
 *   - IIterator::GetMany advances the iterator index by the number of items written on success.
 *   - IVectorView::GetMany and IVector::GetMany return S_OK with *count = 0 when start_index == size,
 *     and E_BOUNDS when start_index > size. The places of the array that are not filled are cleared.
 *   - IVector::InsertAt checks index <= size (E_BOUNDS otherwise).
 *   - IVector<IInspectable>::SetAt AddRefs the new value before Releasing the old one.
 *   - IVector<HSTRING>::IndexOf compares string contents using WindowsCompareStringOrdinal.
 */

struct winrt_vector_iids
{
    const GUID *iterable;
    const GUID *iterator;
    const GUID *vector;
    const GUID *view;
    const WCHAR *type;      /* the name of the elements' class, for GetRuntimeClassName; NULL: not implemented */
};

#if defined(WINRT_VECTOR_HSTRING)

struct winrt_iterator_hstring
{
    IIterator_HSTRING IIterator_HSTRING_iface;
    LONG ref;

    IVectorView_HSTRING *view;
    UINT32 index;
    UINT32 size;
};

static inline struct winrt_iterator_hstring *winrt_iterator_hstring_from_iface( IIterator_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_iterator_hstring, IIterator_HSTRING_iface );
}

static HRESULT WINAPI winrt_iterator_hstring_QueryInterface( IIterator_HSTRING *iface, REFIID iid, void **out )
{
    struct winrt_iterator_hstring *impl = winrt_iterator_hstring_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_HSTRING ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_HSTRING_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_iterator_hstring_AddRef( IIterator_HSTRING *iface )
{
    struct winrt_iterator_hstring *impl = winrt_iterator_hstring_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_iterator_hstring_Release( IIterator_HSTRING *iface )
{
    struct winrt_iterator_hstring *impl = winrt_iterator_hstring_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IVectorView_HSTRING_Release( impl->view );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_iterator_hstring_GetIids( IIterator_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_iterator_hstring_GetRuntimeClassName( IIterator_HSTRING *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_iterator_hstring_GetTrustLevel( IIterator_HSTRING *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_iterator_hstring_get_Current( IIterator_HSTRING *iface, HSTRING *value )
{
    struct winrt_iterator_hstring *impl = winrt_iterator_hstring_from_iface( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return IVectorView_HSTRING_GetAt( impl->view, impl->index, value );
}

static HRESULT WINAPI winrt_iterator_hstring_get_HasCurrent( IIterator_HSTRING *iface, boolean *value )
{
    struct winrt_iterator_hstring *impl = winrt_iterator_hstring_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = impl->index < impl->size;
    return S_OK;
}

static HRESULT WINAPI winrt_iterator_hstring_MoveNext( IIterator_HSTRING *iface, boolean *value )
{
    struct winrt_iterator_hstring *impl = winrt_iterator_hstring_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (impl->index < impl->size) impl->index++;
    return IIterator_HSTRING_get_HasCurrent( iface, value );
}

static HRESULT WINAPI winrt_iterator_hstring_GetMany( IIterator_HSTRING *iface, UINT32 items_size,
                                                      HSTRING *items, UINT *count )
{
    struct winrt_iterator_hstring *impl = winrt_iterator_hstring_from_iface( iface );
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );

    hr = IVectorView_HSTRING_GetMany( impl->view, impl->index, items_size, items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    return hr;
}

static const IIterator_HSTRINGVtbl winrt_iterator_hstring_vtbl =
{
    winrt_iterator_hstring_QueryInterface,
    winrt_iterator_hstring_AddRef,
    winrt_iterator_hstring_Release,
    winrt_iterator_hstring_GetIids,
    winrt_iterator_hstring_GetRuntimeClassName,
    winrt_iterator_hstring_GetTrustLevel,
    winrt_iterator_hstring_get_Current,
    winrt_iterator_hstring_get_HasCurrent,
    winrt_iterator_hstring_MoveNext,
    winrt_iterator_hstring_GetMany,
};

struct winrt_vector_view_hstring
{
    IVectorView_HSTRING IVectorView_HSTRING_iface;
    IIterable_HSTRING IIterable_HSTRING_iface;
    LONG ref;

    UINT32 size;
    HSTRING elements[];
};

static inline struct winrt_vector_view_hstring *winrt_vector_view_hstring_from_iface( IVectorView_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_view_hstring, IVectorView_HSTRING_iface );
}

static inline struct winrt_vector_view_hstring *winrt_vector_view_hstring_from_iterable( IIterable_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_view_hstring, IIterable_HSTRING_iface );
}

static HRESULT WINAPI winrt_vector_view_hstring_QueryInterface( IVectorView_HSTRING *iface, REFIID iid, void **out )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorView_HSTRING ))
    {
        IInspectable_AddRef( (*out = &impl->IVectorView_HSTRING_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IIterable_HSTRING ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_HSTRING_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_vector_view_hstring_AddRef( IVectorView_HSTRING *iface )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_vector_view_hstring_Release( IVectorView_HSTRING *iface )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iface( iface );
    ULONG i, ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        for (i = 0; i < impl->size; ++i) WindowsDeleteString( impl->elements[i] );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_vector_view_hstring_GetIids( IVectorView_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_vector_view_hstring_GetRuntimeClassName( IVectorView_HSTRING *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_vector_view_hstring_GetTrustLevel( IVectorView_HSTRING *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_vector_view_hstring_GetAt( IVectorView_HSTRING *iface, UINT32 index, HSTRING *value )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iface( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->size) return E_BOUNDS;

    return WindowsDuplicateString( impl->elements[index], value );
}

static HRESULT WINAPI winrt_vector_view_hstring_get_Size( IVectorView_HSTRING *iface, UINT32 *value )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = impl->size;
    return S_OK;
}

static HRESULT winrt_hstring_index_of( const HSTRING *elements, UINT32 size, HSTRING element,
                                       UINT32 *index, BOOLEAN *found )
{
    UINT32 i;
    INT32 order;

    for (i = 0; i < size; ++i)
    {
        WindowsCompareStringOrdinal( elements[i], element, &order );
        if (!order) break;
    }
    if ((*found = (i < size))) *index = i;
    else *index = 0;

    return S_OK;
}

static HRESULT winrt_hstring_get_many( const HSTRING *elements, UINT32 size, UINT32 start_index,
                                       UINT32 items_size, HSTRING *items, UINT32 *count )
{
    HRESULT hr;
    UINT32 i;

    *count = 0;
    if (items_size) memset( items, 0, items_size * sizeof(*items) );
    if (start_index > size) return E_BOUNDS;

    for (i = start_index; i < size && i - start_index < items_size; ++i)
    {
        if (FAILED(hr = WindowsDuplicateString( elements[i], &items[i - start_index] ))) goto error;
    }
    *count = i - start_index;
    return S_OK;

error:
    while (i-- > start_index)
    {
        WindowsDeleteString( items[i - start_index] );
        items[i - start_index] = NULL;
    }
    return hr;
}

static HRESULT WINAPI winrt_vector_view_hstring_IndexOf( IVectorView_HSTRING *iface, HSTRING element,
                                                         UINT32 *index, BOOLEAN *found )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iface( iface );

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    return winrt_hstring_index_of( impl->elements, impl->size, element, index, found );
}

static HRESULT WINAPI winrt_vector_view_hstring_GetMany( IVectorView_HSTRING *iface, UINT32 start_index,
                                                         UINT32 items_size, HSTRING *items, UINT *count )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iface( iface );

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n",
           iface, start_index, items_size, items, count );

    return winrt_hstring_get_many( impl->elements, impl->size, start_index, items_size, items, count );
}

static const struct IVectorView_HSTRINGVtbl winrt_vector_view_hstring_vtbl =
{
    winrt_vector_view_hstring_QueryInterface,
    winrt_vector_view_hstring_AddRef,
    winrt_vector_view_hstring_Release,
    winrt_vector_view_hstring_GetIids,
    winrt_vector_view_hstring_GetRuntimeClassName,
    winrt_vector_view_hstring_GetTrustLevel,
    winrt_vector_view_hstring_GetAt,
    winrt_vector_view_hstring_get_Size,
    winrt_vector_view_hstring_IndexOf,
    winrt_vector_view_hstring_GetMany,
};

static HRESULT WINAPI winrt_iterable_view_hstring_QueryInterface( IIterable_HSTRING *iface, REFIID iid, void **out )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iterable( iface );
    return IVectorView_HSTRING_QueryInterface( &impl->IVectorView_HSTRING_iface, iid, out );
}

static ULONG WINAPI winrt_iterable_view_hstring_AddRef( IIterable_HSTRING *iface )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iterable( iface );
    return IVectorView_HSTRING_AddRef( &impl->IVectorView_HSTRING_iface );
}

static ULONG WINAPI winrt_iterable_view_hstring_Release( IIterable_HSTRING *iface )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iterable( iface );
    return IVectorView_HSTRING_Release( &impl->IVectorView_HSTRING_iface );
}

static HRESULT WINAPI winrt_iterable_view_hstring_GetIids( IIterable_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iterable( iface );
    return IVectorView_HSTRING_GetIids( &impl->IVectorView_HSTRING_iface, iid_count, iids );
}

static HRESULT WINAPI winrt_iterable_view_hstring_GetRuntimeClassName( IIterable_HSTRING *iface, HSTRING *class_name )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iterable( iface );
    return IVectorView_HSTRING_GetRuntimeClassName( &impl->IVectorView_HSTRING_iface, class_name );
}

static HRESULT WINAPI winrt_iterable_view_hstring_GetTrustLevel( IIterable_HSTRING *iface, TrustLevel *trust_level )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iterable( iface );
    return IVectorView_HSTRING_GetTrustLevel( &impl->IVectorView_HSTRING_iface, trust_level );
}

static HRESULT WINAPI winrt_iterable_view_hstring_First( IIterable_HSTRING *iface, IIterator_HSTRING **value )
{
    struct winrt_vector_view_hstring *impl = winrt_vector_view_hstring_from_iterable( iface );
    struct winrt_iterator_hstring *iter;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_HSTRING_iface.lpVtbl = &winrt_iterator_hstring_vtbl;
    iter->ref = 1;

    IVectorView_HSTRING_AddRef( (iter->view = &impl->IVectorView_HSTRING_iface) );
    iter->size = impl->size;

    *value = &iter->IIterator_HSTRING_iface;
    return S_OK;
}

static const struct IIterable_HSTRINGVtbl winrt_iterable_view_hstring_vtbl =
{
    winrt_iterable_view_hstring_QueryInterface,
    winrt_iterable_view_hstring_AddRef,
    winrt_iterable_view_hstring_Release,
    winrt_iterable_view_hstring_GetIids,
    winrt_iterable_view_hstring_GetRuntimeClassName,
    winrt_iterable_view_hstring_GetTrustLevel,
    winrt_iterable_view_hstring_First,
};

/* a view of these strings; it takes them over when it succeeds */
static inline HRESULT winrt_vector_view_hstring_create( HSTRING *elements, UINT32 size, IVectorView_HSTRING **out )
{
    struct winrt_vector_view_hstring *impl;

    TRACE( "elements %p, size %u, out %p.\n", elements, size, out );

    *out = NULL;
    if (!(impl = calloc( 1, offsetof( struct winrt_vector_view_hstring, elements[size] ) ))) return E_OUTOFMEMORY;
    impl->IVectorView_HSTRING_iface.lpVtbl = &winrt_vector_view_hstring_vtbl;
    impl->IIterable_HSTRING_iface.lpVtbl = &winrt_iterable_view_hstring_vtbl;
    impl->ref = 1;
    impl->size = size;
    if (size) memcpy( impl->elements, elements, size * sizeof(*elements) );

    *out = &impl->IVectorView_HSTRING_iface;
    return S_OK;
}

struct winrt_vector_hstring
{
    IVector_HSTRING IVector_HSTRING_iface;
    IIterable_HSTRING IIterable_HSTRING_iface;
    LONG ref;

    UINT32 size;
    UINT32 capacity;
    HSTRING *elements;
};

static inline struct winrt_vector_hstring *winrt_vector_hstring_from_iface( IVector_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_hstring, IVector_HSTRING_iface );
}

static inline struct winrt_vector_hstring *winrt_vector_hstring_from_iterable( IIterable_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_hstring, IIterable_HSTRING_iface );
}

static HRESULT WINAPI winrt_vector_hstring_QueryInterface( IVector_HSTRING *iface, REFIID iid, void **out )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVector_HSTRING ))
    {
        IInspectable_AddRef( (*out = &impl->IVector_HSTRING_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IIterable_HSTRING ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_HSTRING_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_vector_hstring_AddRef( IVector_HSTRING *iface )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_vector_hstring_Release( IVector_HSTRING *iface )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        IVector_HSTRING_Clear( iface );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_vector_hstring_GetIids( IVector_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_vector_hstring_GetRuntimeClassName( IVector_HSTRING *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_vector_hstring_GetTrustLevel( IVector_HSTRING *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI winrt_vector_hstring_GetAt( IVector_HSTRING *iface, UINT32 index, HSTRING *value )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->size) return E_BOUNDS;

    return WindowsDuplicateString( impl->elements[index], value );
}

static HRESULT WINAPI winrt_vector_hstring_get_Size( IVector_HSTRING *iface, UINT32 *value )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_hstring_GetView( IVector_HSTRING *iface, IVectorView_HSTRING **value )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );
    struct winrt_vector_view_hstring *view;
    HRESULT hr;
    UINT32 i;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(view = calloc( 1, offsetof( struct winrt_vector_view_hstring, elements[impl->size] ) )))
        return E_OUTOFMEMORY;
    view->IVectorView_HSTRING_iface.lpVtbl = &winrt_vector_view_hstring_vtbl;
    view->IIterable_HSTRING_iface.lpVtbl = &winrt_iterable_view_hstring_vtbl;
    view->ref = 1;

    for (i = 0; i < impl->size; ++i)
        if (FAILED(hr = WindowsDuplicateString( impl->elements[i], &view->elements[view->size++] ))) goto error;

    *value = &view->IVectorView_HSTRING_iface;
    return S_OK;

error:
    while (i-- > 0) WindowsDeleteString( view->elements[i] );
    free( view );
    return hr;
}

static HRESULT WINAPI winrt_vector_hstring_IndexOf( IVector_HSTRING *iface, HSTRING element,
                                                    UINT32 *index, BOOLEAN *found )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    return winrt_hstring_index_of( impl->elements, impl->size, element, index, found );
}

static HRESULT WINAPI winrt_vector_hstring_SetAt( IVector_HSTRING *iface, UINT32 index, HSTRING value )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );
    HSTRING tmp;
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (index >= impl->size) return E_BOUNDS;
    if (FAILED(hr = WindowsDuplicateString( value, &tmp ))) return hr;

    WindowsDeleteString( impl->elements[index] );
    impl->elements[index] = tmp;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_hstring_InsertAt( IVector_HSTRING *iface, UINT32 index, HSTRING value )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );
    HSTRING tmp, *elements;
    UINT32 capacity;
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (index > impl->size) return E_BOUNDS;
    if (FAILED(hr = WindowsDuplicateString( value, &tmp ))) return hr;

    if (impl->size == impl->capacity)
    {
        capacity = max( 32, impl->capacity * 3 / 2 );
        if (!(elements = realloc( impl->elements, capacity * sizeof(*elements) )))
        {
            WindowsDeleteString( tmp );
            return E_OUTOFMEMORY;
        }
        impl->elements = elements;
        impl->capacity = capacity;
    }

    memmove( impl->elements + index + 1, impl->elements + index, (impl->size - index) * sizeof(*impl->elements) );
    impl->elements[index] = tmp;
    impl->size++;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_hstring_RemoveAt( IVector_HSTRING *iface, UINT32 index )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p, index %u.\n", iface, index );

    if (index >= impl->size) return E_BOUNDS;

    WindowsDeleteString( impl->elements[index] );
    memmove( impl->elements + index, impl->elements + index + 1, (impl->size - index - 1) * sizeof(*impl->elements) );
    impl->size--;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_hstring_Append( IVector_HSTRING *iface, HSTRING value )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return IVector_HSTRING_InsertAt( iface, impl->size, value );
}

static HRESULT WINAPI winrt_vector_hstring_RemoveAtEnd( IVector_HSTRING *iface )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p.\n", iface );

    if (!impl->size) return E_BOUNDS;
    WindowsDeleteString( impl->elements[--impl->size] );
    return S_OK;
}

static HRESULT WINAPI winrt_vector_hstring_Clear( IVector_HSTRING *iface )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p.\n", iface );

    while (impl->size) WindowsDeleteString( impl->elements[--impl->size] );
    free( impl->elements );
    impl->capacity = 0;
    impl->elements = NULL;

    return S_OK;
}

static HRESULT WINAPI winrt_vector_hstring_GetMany( IVector_HSTRING *iface, UINT32 start_index,
                                                    UINT32 items_size, HSTRING *items, UINT32 *count )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iface( iface );

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n",
           iface, start_index, items_size, items, count );

    return winrt_hstring_get_many( impl->elements, impl->size, start_index, items_size, items, count );
}

static HRESULT WINAPI winrt_vector_hstring_ReplaceAll( IVector_HSTRING *iface, UINT32 count, HSTRING *items )
{
    HRESULT hr;
    UINT32 i;

    TRACE( "iface %p, count %u, items %p.\n", iface, count, items );

    hr = IVector_HSTRING_Clear( iface );
    for (i = 0; i < count && SUCCEEDED(hr); ++i) hr = IVector_HSTRING_Append( iface, items[i] );
    return hr;
}

static const struct IVector_HSTRINGVtbl winrt_vector_hstring_vtbl =
{
    winrt_vector_hstring_QueryInterface,
    winrt_vector_hstring_AddRef,
    winrt_vector_hstring_Release,
    winrt_vector_hstring_GetIids,
    winrt_vector_hstring_GetRuntimeClassName,
    winrt_vector_hstring_GetTrustLevel,
    winrt_vector_hstring_GetAt,
    winrt_vector_hstring_get_Size,
    winrt_vector_hstring_GetView,
    winrt_vector_hstring_IndexOf,
    winrt_vector_hstring_SetAt,
    winrt_vector_hstring_InsertAt,
    winrt_vector_hstring_RemoveAt,
    winrt_vector_hstring_Append,
    winrt_vector_hstring_RemoveAtEnd,
    winrt_vector_hstring_Clear,
    winrt_vector_hstring_GetMany,
    winrt_vector_hstring_ReplaceAll,
};

static HRESULT WINAPI winrt_iterable_hstring_QueryInterface( IIterable_HSTRING *iface, REFIID iid, void **out )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iterable( iface );
    return IVector_HSTRING_QueryInterface( &impl->IVector_HSTRING_iface, iid, out );
}

static ULONG WINAPI winrt_iterable_hstring_AddRef( IIterable_HSTRING *iface )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iterable( iface );
    return IVector_HSTRING_AddRef( &impl->IVector_HSTRING_iface );
}

static ULONG WINAPI winrt_iterable_hstring_Release( IIterable_HSTRING *iface )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iterable( iface );
    return IVector_HSTRING_Release( &impl->IVector_HSTRING_iface );
}

static HRESULT WINAPI winrt_iterable_hstring_GetIids( IIterable_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iterable( iface );
    return IVector_HSTRING_GetIids( &impl->IVector_HSTRING_iface, iid_count, iids );
}

static HRESULT WINAPI winrt_iterable_hstring_GetRuntimeClassName( IIterable_HSTRING *iface, HSTRING *class_name )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iterable( iface );
    return IVector_HSTRING_GetRuntimeClassName( &impl->IVector_HSTRING_iface, class_name );
}

static HRESULT WINAPI winrt_iterable_hstring_GetTrustLevel( IIterable_HSTRING *iface, TrustLevel *trust_level )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iterable( iface );
    return IVector_HSTRING_GetTrustLevel( &impl->IVector_HSTRING_iface, trust_level );
}

static HRESULT WINAPI winrt_iterable_hstring_First( IIterable_HSTRING *iface, IIterator_HSTRING **value )
{
    struct winrt_vector_hstring *impl = winrt_vector_hstring_from_iterable( iface );
    IIterable_HSTRING *iterable;
    IVectorView_HSTRING *view;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = IVector_HSTRING_GetView( &impl->IVector_HSTRING_iface, &view ))) return hr;
    hr = IVectorView_HSTRING_QueryInterface( view, &IID_IIterable_HSTRING, (void **)&iterable );
    IVectorView_HSTRING_Release( view );
    if (FAILED(hr)) return hr;

    hr = IIterable_HSTRING_First( iterable, value );
    IIterable_HSTRING_Release( iterable );
    return hr;
}

static const struct IIterable_HSTRINGVtbl winrt_iterable_hstring_vtbl =
{
    winrt_iterable_hstring_QueryInterface,
    winrt_iterable_hstring_AddRef,
    winrt_iterable_hstring_Release,
    winrt_iterable_hstring_GetIids,
    winrt_iterable_hstring_GetRuntimeClassName,
    winrt_iterable_hstring_GetTrustLevel,
    winrt_iterable_hstring_First,
};

static inline HRESULT winrt_vector_hstring_create( IVector_HSTRING **out )
{
    struct winrt_vector_hstring *impl;

    TRACE( "out %p.\n", out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVector_HSTRING_iface.lpVtbl = &winrt_vector_hstring_vtbl;
    impl->IIterable_HSTRING_iface.lpVtbl = &winrt_iterable_hstring_vtbl;
    impl->ref = 1;

    *out = &impl->IVector_HSTRING_iface;
    return S_OK;
}

static inline HRESULT winrt_vector_hstring_create_copy( IIterable_HSTRING *iterable, IVector_HSTRING **out )
{
    IIterator_HSTRING *iterator = NULL;
    IVector_HSTRING *vector;
    boolean available = FALSE;
    HRESULT hr;

    TRACE( "iterable %p, out %p.\n", iterable, out );

    *out = NULL;
    if (FAILED(hr = winrt_vector_hstring_create( &vector ))) return hr;
    if (FAILED(hr = IIterable_HSTRING_First( iterable, &iterator ))) goto error;
    if (FAILED(hr = IIterator_HSTRING_get_HasCurrent( iterator, &available ))) goto error;
    while (available)
    {
        HSTRING str = NULL;
        if (FAILED(hr = IIterator_HSTRING_get_Current( iterator, &str ))) goto error;
        hr = IVector_HSTRING_Append( vector, str );
        WindowsDeleteString( str );
        if (FAILED(hr)) goto error;
        if (FAILED(hr = IIterator_HSTRING_MoveNext( iterator, &available ))) goto error;
    }

    IIterator_HSTRING_Release( iterator );
    *out = vector;
    return S_OK;

error:
    if (iterator) IIterator_HSTRING_Release( iterator );
    IVector_HSTRING_Release( vector );
    return hr;
}

#endif /* WINRT_VECTOR_HSTRING */

#if defined(WINRT_VECTOR_INSPECTABLE) || defined(WINRT_VECTOR_UINT32)

static HRESULT winrt_collection_get_iids( const GUID *first, const GUID *second, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = *first;
    if (second) list[1] = *second;
    *count = second ? 2 : 1;
    *iids = list;
    return S_OK;
}

static HRESULT winrt_collection_get_name( const WCHAR *kind, const WCHAR *type, HSTRING *name )
{
    WCHAR buffer[256];
    int len;

    *name = NULL;
    if (!type)
    {
        FIXME( "no class name for this %s.\n", debugstr_w( kind ) );
        return E_NOTIMPL;
    }
    len = swprintf( buffer, ARRAY_SIZE(buffer), L"Windows.Foundation.Collections.%s`1<%s>", kind, type );
    if (len < 0) return E_NOT_SUFFICIENT_BUFFER;
    return WindowsCreateString( buffer, len, name );
}

#endif /* WINRT_VECTOR_INSPECTABLE || WINRT_VECTOR_UINT32 */

#if defined(WINRT_VECTOR_INSPECTABLE)

struct winrt_iterator_inspectable
{
    IIterator_IInspectable IIterator_IInspectable_iface;
    const GUID *iid;
    const WCHAR *type;
    LONG ref;

    IVectorView_IInspectable *view;
    UINT32 index;
    UINT32 size;
};

static inline struct winrt_iterator_inspectable *winrt_iterator_inspectable_from_iface( IIterator_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_iterator_inspectable, IIterator_IInspectable_iface );
}

static HRESULT WINAPI winrt_iterator_inspectable_QueryInterface( IIterator_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->iid ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_IInspectable_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_iterator_inspectable_AddRef( IIterator_IInspectable *iface )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_iterator_inspectable_Release( IIterator_IInspectable *iface )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IVectorView_IInspectable_Release( impl->view );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_iterator_inspectable_GetIids( IIterator_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );
    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return winrt_collection_get_iids( impl->iid, NULL, iid_count, iids );
}

static HRESULT WINAPI winrt_iterator_inspectable_GetRuntimeClassName( IIterator_IInspectable *iface, HSTRING *class_name )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return winrt_collection_get_name( L"IIterator", impl->type, class_name );
}

static HRESULT WINAPI winrt_iterator_inspectable_GetTrustLevel( IIterator_IInspectable *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_iterator_inspectable_get_Current( IIterator_IInspectable *iface, IInspectable **value )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return IVectorView_IInspectable_GetAt( impl->view, impl->index, value );
}

static HRESULT WINAPI winrt_iterator_inspectable_get_HasCurrent( IIterator_IInspectable *iface, boolean *value )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = impl->index < impl->size;
    return S_OK;
}

static HRESULT WINAPI winrt_iterator_inspectable_MoveNext( IIterator_IInspectable *iface, boolean *value )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (impl->index < impl->size) impl->index++;
    return IIterator_IInspectable_get_HasCurrent( iface, value );
}

static HRESULT WINAPI winrt_iterator_inspectable_GetMany( IIterator_IInspectable *iface, UINT32 items_size,
                                                          IInspectable **items, UINT *count )
{
    struct winrt_iterator_inspectable *impl = winrt_iterator_inspectable_from_iface( iface );
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );

    hr = IVectorView_IInspectable_GetMany( impl->view, impl->index, items_size, items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    return hr;
}

static const IIterator_IInspectableVtbl winrt_iterator_inspectable_vtbl =
{
    winrt_iterator_inspectable_QueryInterface,
    winrt_iterator_inspectable_AddRef,
    winrt_iterator_inspectable_Release,
    winrt_iterator_inspectable_GetIids,
    winrt_iterator_inspectable_GetRuntimeClassName,
    winrt_iterator_inspectable_GetTrustLevel,
    winrt_iterator_inspectable_get_Current,
    winrt_iterator_inspectable_get_HasCurrent,
    winrt_iterator_inspectable_MoveNext,
    winrt_iterator_inspectable_GetMany,
};

struct winrt_vector_view_inspectable
{
    IVectorView_IInspectable IVectorView_IInspectable_iface;
    IIterable_IInspectable IIterable_IInspectable_iface;
    struct winrt_vector_iids iids;
    LONG ref;

    UINT32 size;
    IInspectable *elements[];
};

static inline struct winrt_vector_view_inspectable *winrt_vector_view_inspectable_from_iface( IVectorView_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_view_inspectable, IVectorView_IInspectable_iface );
}

static inline struct winrt_vector_view_inspectable *winrt_vector_view_inspectable_from_iterable( IIterable_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_view_inspectable, IIterable_IInspectable_iface );
}

static HRESULT WINAPI winrt_vector_view_inspectable_QueryInterface( IVectorView_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->iids.view ))
    {
        IInspectable_AddRef( (*out = &impl->IVectorView_IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IInspectable_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_vector_view_inspectable_AddRef( IVectorView_IInspectable *iface )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_vector_view_inspectable_Release( IVectorView_IInspectable *iface )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );
    ULONG i, ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        for (i = 0; i < impl->size; ++i)
            if (impl->elements[i]) IInspectable_Release( impl->elements[i] );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_vector_view_inspectable_GetIids( IVectorView_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );
    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return winrt_collection_get_iids( impl->iids.view, impl->iids.iterable, iid_count, iids );
}

static HRESULT WINAPI winrt_vector_view_inspectable_GetRuntimeClassName( IVectorView_IInspectable *iface, HSTRING *class_name )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return winrt_collection_get_name( L"IVectorView", impl->iids.type, class_name );
}

static HRESULT WINAPI winrt_vector_view_inspectable_GetTrustLevel( IVectorView_IInspectable *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_inspectable_GetAt( IVectorView_IInspectable *iface, UINT32 index, IInspectable **value )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->size) return E_BOUNDS;

    if ((*value = impl->elements[index])) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_inspectable_get_Size( IVectorView_IInspectable *iface, UINT32 *value )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = impl->size;
    return S_OK;
}

static HRESULT winrt_inspectable_get_many( IInspectable *const *elements, UINT32 size, UINT32 start_index,
                                           UINT32 items_size, IInspectable **items, UINT32 *count )
{
    UINT32 i;

    *count = 0;
    if (items_size) memset( items, 0, items_size * sizeof(*items) );
    if (start_index > size) return E_BOUNDS;

    for (i = start_index; i < size && i - start_index < items_size; ++i)
    {
        if ((items[i - start_index] = elements[i])) IInspectable_AddRef( elements[i] );
    }
    *count = i - start_index;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_inspectable_IndexOf( IVectorView_IInspectable *iface, IInspectable *element,
                                                             UINT32 *index, BOOLEAN *found )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );
    UINT32 i;

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    for (i = 0; i < impl->size; ++i) if (impl->elements[i] == element) break;
    if ((*found = (i < impl->size))) *index = i;
    else *index = 0;

    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_inspectable_GetMany( IVectorView_IInspectable *iface, UINT32 start_index,
                                                             UINT32 items_size, IInspectable **items, UINT *count )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iface( iface );

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n",
           iface, start_index, items_size, items, count );

    return winrt_inspectable_get_many( impl->elements, impl->size, start_index, items_size, items, count );
}

static const struct IVectorView_IInspectableVtbl winrt_vector_view_inspectable_vtbl =
{
    winrt_vector_view_inspectable_QueryInterface,
    winrt_vector_view_inspectable_AddRef,
    winrt_vector_view_inspectable_Release,
    winrt_vector_view_inspectable_GetIids,
    winrt_vector_view_inspectable_GetRuntimeClassName,
    winrt_vector_view_inspectable_GetTrustLevel,
    winrt_vector_view_inspectable_GetAt,
    winrt_vector_view_inspectable_get_Size,
    winrt_vector_view_inspectable_IndexOf,
    winrt_vector_view_inspectable_GetMany,
};

static HRESULT WINAPI winrt_iterable_view_inspectable_QueryInterface( IIterable_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iterable( iface );
    return IVectorView_IInspectable_QueryInterface( &impl->IVectorView_IInspectable_iface, iid, out );
}

static ULONG WINAPI winrt_iterable_view_inspectable_AddRef( IIterable_IInspectable *iface )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iterable( iface );
    return IVectorView_IInspectable_AddRef( &impl->IVectorView_IInspectable_iface );
}

static ULONG WINAPI winrt_iterable_view_inspectable_Release( IIterable_IInspectable *iface )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iterable( iface );
    return IVectorView_IInspectable_Release( &impl->IVectorView_IInspectable_iface );
}

static HRESULT WINAPI winrt_iterable_view_inspectable_GetIids( IIterable_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iterable( iface );
    return IVectorView_IInspectable_GetIids( &impl->IVectorView_IInspectable_iface, iid_count, iids );
}

static HRESULT WINAPI winrt_iterable_view_inspectable_GetRuntimeClassName( IIterable_IInspectable *iface, HSTRING *class_name )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iterable( iface );
    return IVectorView_IInspectable_GetRuntimeClassName( &impl->IVectorView_IInspectable_iface, class_name );
}

static HRESULT WINAPI winrt_iterable_view_inspectable_GetTrustLevel( IIterable_IInspectable *iface, TrustLevel *trust_level )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iterable( iface );
    return IVectorView_IInspectable_GetTrustLevel( &impl->IVectorView_IInspectable_iface, trust_level );
}

static HRESULT WINAPI winrt_iterable_view_inspectable_First( IIterable_IInspectable *iface, IIterator_IInspectable **value )
{
    struct winrt_vector_view_inspectable *impl = winrt_vector_view_inspectable_from_iterable( iface );
    struct winrt_iterator_inspectable *iter;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_IInspectable_iface.lpVtbl = &winrt_iterator_inspectable_vtbl;
    iter->iid = impl->iids.iterator;
    iter->type = impl->iids.type;
    iter->ref = 1;

    IVectorView_IInspectable_AddRef( (iter->view = &impl->IVectorView_IInspectable_iface) );
    iter->size = impl->size;

    *value = &iter->IIterator_IInspectable_iface;
    return S_OK;
}

static const struct IIterable_IInspectableVtbl winrt_iterable_view_inspectable_vtbl =
{
    winrt_iterable_view_inspectable_QueryInterface,
    winrt_iterable_view_inspectable_AddRef,
    winrt_iterable_view_inspectable_Release,
    winrt_iterable_view_inspectable_GetIids,
    winrt_iterable_view_inspectable_GetRuntimeClassName,
    winrt_iterable_view_inspectable_GetTrustLevel,
    winrt_iterable_view_inspectable_First,
};

static inline HRESULT winrt_vector_view_inspectable_create( const struct winrt_vector_iids *iids,
                                                            IInspectable *const *elements, UINT32 count, void **out )
{
    struct winrt_vector_view_inspectable *impl;
    UINT32 i;

    if (!(impl = calloc( 1, offsetof( struct winrt_vector_view_inspectable, elements[count] ) )))
        return E_OUTOFMEMORY;
    impl->IVectorView_IInspectable_iface.lpVtbl = &winrt_vector_view_inspectable_vtbl;
    impl->IIterable_IInspectable_iface.lpVtbl = &winrt_iterable_view_inspectable_vtbl;
    impl->iids = *iids;
    impl->ref = 1;
    impl->size = count;
    for (i = 0; i < count; ++i)
        if ((impl->elements[i] = elements[i])) IInspectable_AddRef( elements[i] );

    *out = &impl->IVectorView_IInspectable_iface;
    return S_OK;
}

struct winrt_vector_inspectable
{
    IVector_IInspectable IVector_IInspectable_iface;
    IIterable_IInspectable IIterable_IInspectable_iface;
    struct winrt_vector_iids iids;
    LONG ref;

    UINT32 size;
    UINT32 capacity;
    IInspectable **elements;
};

static inline struct winrt_vector_inspectable *winrt_vector_inspectable_from_iface( IVector_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_inspectable, IVector_IInspectable_iface );
}

static inline struct winrt_vector_inspectable *winrt_vector_inspectable_from_iterable( IIterable_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_inspectable, IIterable_IInspectable_iface );
}

static HRESULT WINAPI winrt_vector_inspectable_QueryInterface( IVector_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->iids.vector ))
    {
        IInspectable_AddRef( (*out = &impl->IVector_IInspectable_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_IInspectable_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_vector_inspectable_AddRef( IVector_IInspectable *iface )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI winrt_vector_inspectable_Release( IVector_IInspectable *iface )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        IVector_IInspectable_Clear( iface );
        free( impl );
    }

    return ref;
}

static HRESULT WINAPI winrt_vector_inspectable_GetIids( IVector_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    TRACE( "iface %p, iid_count %p, iids %p.\n", iface, iid_count, iids );
    return winrt_collection_get_iids( impl->iids.vector, impl->iids.iterable, iid_count, iids );
}

static HRESULT WINAPI winrt_vector_inspectable_GetRuntimeClassName( IVector_IInspectable *iface, HSTRING *class_name )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return winrt_collection_get_name( L"IVector", impl->iids.type, class_name );
}

static HRESULT WINAPI winrt_vector_inspectable_GetTrustLevel( IVector_IInspectable *iface, TrustLevel *trust_level )
{
    TRACE( "iface %p, trust_level %p.\n", iface, trust_level );
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_GetAt( IVector_IInspectable *iface, UINT32 index, IInspectable **value )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    if (index >= impl->size) return E_BOUNDS;

    if ((*value = impl->elements[index])) IInspectable_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_get_Size( IVector_IInspectable *iface, UINT32 *value )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = impl->size;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_GetView( IVector_IInspectable *iface, IVectorView_IInspectable **value )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return winrt_vector_view_inspectable_create( &impl->iids, impl->elements, impl->size, (void **)value );
}

static HRESULT WINAPI winrt_vector_inspectable_IndexOf( IVector_IInspectable *iface, IInspectable *element,
                                                        UINT32 *index, BOOLEAN *found )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    UINT32 i;

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    for (i = 0; i < impl->size; ++i) if (impl->elements[i] == element) break;
    if ((*found = (i < impl->size))) *index = i;
    else *index = 0;

    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_SetAt( IVector_IInspectable *iface, UINT32 index, IInspectable *value )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    IInspectable *old;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (index >= impl->size) return E_BOUNDS;
    if (value) IInspectable_AddRef( value );
    old = impl->elements[index];
    impl->elements[index] = value;
    if (old) IInspectable_Release( old );
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_InsertAt( IVector_IInspectable *iface, UINT32 index, IInspectable *value )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    IInspectable **elements;
    UINT32 capacity;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (index > impl->size) return E_BOUNDS;
    if (impl->size == impl->capacity)
    {
        capacity = max( 32, impl->capacity * 3 / 2 );
        if (!(elements = realloc( impl->elements, capacity * sizeof(*elements) ))) return E_OUTOFMEMORY;
        impl->elements = elements;
        impl->capacity = capacity;
    }

    memmove( impl->elements + index + 1, impl->elements + index, (impl->size - index) * sizeof(*impl->elements) );
    if ((impl->elements[index] = value)) IInspectable_AddRef( value );
    impl->size++;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_RemoveAt( IVector_IInspectable *iface, UINT32 index )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    IInspectable *old;

    TRACE( "iface %p, index %u.\n", iface, index );

    if (index >= impl->size) return E_BOUNDS;
    old = impl->elements[index];
    memmove( impl->elements + index, impl->elements + index + 1, (impl->size - index - 1) * sizeof(*impl->elements) );
    impl->size--;
    if (old) IInspectable_Release( old );
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_Append( IVector_IInspectable *iface, IInspectable *value )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    return IVector_IInspectable_InsertAt( iface, impl->size, value );
}

static HRESULT WINAPI winrt_vector_inspectable_RemoveAtEnd( IVector_IInspectable *iface )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    IInspectable *old;

    TRACE( "iface %p.\n", iface );

    if (!impl->size) return E_BOUNDS;
    old = impl->elements[--impl->size];
    if (old) IInspectable_Release( old );
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_Clear( IVector_IInspectable *iface )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );
    IInspectable **elements = impl->elements;
    UINT32 size = impl->size;

    TRACE( "iface %p.\n", iface );

    impl->elements = NULL;
    impl->capacity = 0;
    impl->size = 0;
    while (size)
    {
        if (elements[--size]) IInspectable_Release( elements[size] );
    }
    free( elements );
    return S_OK;
}

static HRESULT WINAPI winrt_vector_inspectable_GetMany( IVector_IInspectable *iface, UINT32 start_index,
                                                        UINT32 items_size, IInspectable **items, UINT *count )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( iface );

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n",
           iface, start_index, items_size, items, count );

    return winrt_inspectable_get_many( impl->elements, impl->size, start_index, items_size, items, count );
}

static HRESULT WINAPI winrt_vector_inspectable_ReplaceAll( IVector_IInspectable *iface, UINT32 count,
                                                           IInspectable **items )
{
    HRESULT hr;
    UINT32 i;

    TRACE( "iface %p, count %u, items %p.\n", iface, count, items );

    hr = IVector_IInspectable_Clear( iface );
    for (i = 0; i < count && SUCCEEDED(hr); ++i) hr = IVector_IInspectable_Append( iface, items[i] );
    return hr;
}

static const struct IVector_IInspectableVtbl winrt_vector_inspectable_vtbl =
{
    winrt_vector_inspectable_QueryInterface,
    winrt_vector_inspectable_AddRef,
    winrt_vector_inspectable_Release,
    winrt_vector_inspectable_GetIids,
    winrt_vector_inspectable_GetRuntimeClassName,
    winrt_vector_inspectable_GetTrustLevel,
    winrt_vector_inspectable_GetAt,
    winrt_vector_inspectable_get_Size,
    winrt_vector_inspectable_GetView,
    winrt_vector_inspectable_IndexOf,
    winrt_vector_inspectable_SetAt,
    winrt_vector_inspectable_InsertAt,
    winrt_vector_inspectable_RemoveAt,
    winrt_vector_inspectable_Append,
    winrt_vector_inspectable_RemoveAtEnd,
    winrt_vector_inspectable_Clear,
    winrt_vector_inspectable_GetMany,
    winrt_vector_inspectable_ReplaceAll,
};

static HRESULT WINAPI winrt_iterable_inspectable_QueryInterface( IIterable_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iterable( iface );
    return IVector_IInspectable_QueryInterface( &impl->IVector_IInspectable_iface, iid, out );
}

static ULONG WINAPI winrt_iterable_inspectable_AddRef( IIterable_IInspectable *iface )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iterable( iface );
    return IVector_IInspectable_AddRef( &impl->IVector_IInspectable_iface );
}

static ULONG WINAPI winrt_iterable_inspectable_Release( IIterable_IInspectable *iface )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iterable( iface );
    return IVector_IInspectable_Release( &impl->IVector_IInspectable_iface );
}

static HRESULT WINAPI winrt_iterable_inspectable_GetIids( IIterable_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iterable( iface );
    return IVector_IInspectable_GetIids( &impl->IVector_IInspectable_iface, iid_count, iids );
}

static HRESULT WINAPI winrt_iterable_inspectable_GetRuntimeClassName( IIterable_IInspectable *iface, HSTRING *class_name )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iterable( iface );
    return IVector_IInspectable_GetRuntimeClassName( &impl->IVector_IInspectable_iface, class_name );
}

static HRESULT WINAPI winrt_iterable_inspectable_GetTrustLevel( IIterable_IInspectable *iface, TrustLevel *trust_level )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iterable( iface );
    return IVector_IInspectable_GetTrustLevel( &impl->IVector_IInspectable_iface, trust_level );
}

static HRESULT WINAPI winrt_iterable_inspectable_First( IIterable_IInspectable *iface, IIterator_IInspectable **value )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iterable( iface );
    IIterable_IInspectable *iterable;
    IVectorView_IInspectable *view;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (FAILED(hr = IVector_IInspectable_GetView( &impl->IVector_IInspectable_iface, &view ))) return hr;
    hr = IVectorView_IInspectable_QueryInterface( view, impl->iids.iterable, (void **)&iterable );
    IVectorView_IInspectable_Release( view );
    if (FAILED(hr)) return hr;

    hr = IIterable_IInspectable_First( iterable, value );
    IIterable_IInspectable_Release( iterable );
    return hr;
}

static const struct IIterable_IInspectableVtbl winrt_iterable_inspectable_vtbl =
{
    winrt_iterable_inspectable_QueryInterface,
    winrt_iterable_inspectable_AddRef,
    winrt_iterable_inspectable_Release,
    winrt_iterable_inspectable_GetIids,
    winrt_iterable_inspectable_GetRuntimeClassName,
    winrt_iterable_inspectable_GetTrustLevel,
    winrt_iterable_inspectable_First,
};

static inline HRESULT winrt_vector_inspectable_create_init( const struct winrt_vector_iids *iids,
                                                            IInspectable *const *elements, UINT32 count,
                                                            IVector_IInspectable **out )
{
    struct winrt_vector_inspectable *impl;
    UINT32 i;

    TRACE( "iid %s, out %p.\n", debugstr_guid( iids->vector ), out );

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVector_IInspectable_iface.lpVtbl = &winrt_vector_inspectable_vtbl;
    impl->IIterable_IInspectable_iface.lpVtbl = &winrt_iterable_inspectable_vtbl;
    impl->iids = *iids;
    impl->ref = 1;
    if (count)
    {
        if (!(impl->elements = malloc( count * sizeof(*impl->elements) )))
        {
            free( impl );
            return E_OUTOFMEMORY;
        }
        impl->capacity = count;
        impl->size = count;
        for (i = 0; i < count; ++i)
            if ((impl->elements[i] = elements[i])) IInspectable_AddRef( elements[i] );
    }

    *out = &impl->IVector_IInspectable_iface;
    return S_OK;
}

static inline HRESULT winrt_vector_inspectable_create( const struct winrt_vector_iids *iids, IVector_IInspectable **out )
{
    return winrt_vector_inspectable_create_init( iids, NULL, 0, out );
}

static inline HRESULT winrt_vector_inspectable_get_elements( void *vector, IInspectable ***elements, UINT32 *count )
{
    struct winrt_vector_inspectable *impl = winrt_vector_inspectable_from_iface( vector );
    UINT32 i;

    *count = 0;
    *elements = NULL;
    if (!impl->size) return S_OK;
    if (!(*elements = malloc( impl->size * sizeof(**elements) ))) return E_OUTOFMEMORY;
    for (i = 0; i < impl->size; ++i)
        if (((*elements)[i] = impl->elements[i])) IInspectable_AddRef( impl->elements[i] );
    *count = impl->size;
    return S_OK;
}

#endif /* WINRT_VECTOR_INSPECTABLE */

#if defined(WINRT_VECTOR_UINT32)

/*
 * A view of numbers of 32 bits or of an enumeration. Its interfaces differ from those of objects only in the type behind
 * the pointers and in the number that IndexOf takes, so the tables of the latter serve for it.
 */
struct winrt_vector_view_u32
{
    IVectorView_IInspectable IVectorView_iface;
    IIterable_IInspectable IIterable_iface;
    struct winrt_vector_iids iids;
    LONG ref;

    UINT32 size;
    UINT32 elements[];
};

struct winrt_iterator_u32
{
    IIterator_IInspectable IIterator_iface;
    LONG ref;

    struct winrt_vector_view_u32 *view;
    UINT32 index;
};

static inline struct winrt_iterator_u32 *winrt_iterator_u32_from_iface( IIterator_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_iterator_u32, IIterator_iface );
}

static inline struct winrt_vector_view_u32 *winrt_vector_view_u32_from_iface( IVectorView_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_view_u32, IVectorView_iface );
}

static inline struct winrt_vector_view_u32 *winrt_vector_view_u32_from_iterable( IIterable_IInspectable *iface )
{
    return CONTAINING_RECORD( iface, struct winrt_vector_view_u32, IIterable_iface );
}

static HRESULT winrt_u32_get_many( const struct winrt_vector_view_u32 *view, UINT32 start_index,
                                   UINT32 items_size, UINT32 *items, UINT *count )
{
    *count = 0;
    if (start_index > view->size) return E_BOUNDS;
    *count = min( items_size, view->size - start_index );
    memcpy( items, view->elements + start_index, *count * sizeof(*items) );
    return S_OK;
}

static HRESULT WINAPI winrt_iterator_u32_QueryInterface( IIterator_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_iterator_u32 *impl = winrt_iterator_u32_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->view->iids.iterator ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_iterator_u32_AddRef( IIterator_IInspectable *iface )
{
    return InterlockedIncrement( &winrt_iterator_u32_from_iface( iface )->ref );
}

static ULONG WINAPI winrt_iterator_u32_Release( IIterator_IInspectable *iface )
{
    struct winrt_iterator_u32 *impl = winrt_iterator_u32_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_IInspectable_Release( &impl->view->IVectorView_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI winrt_iterator_u32_GetIids( IIterator_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    return winrt_collection_get_iids( winrt_iterator_u32_from_iface( iface )->view->iids.iterator, NULL, iid_count, iids );
}

static HRESULT WINAPI winrt_iterator_u32_GetRuntimeClassName( IIterator_IInspectable *iface, HSTRING *class_name )
{
    return winrt_collection_get_name( L"IIterator", winrt_iterator_u32_from_iface( iface )->view->iids.type, class_name );
}

static HRESULT WINAPI winrt_iterator_u32_GetTrustLevel( IIterator_IInspectable *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_iterator_u32_get_Current( IIterator_IInspectable *iface, IInspectable **value )
{
    struct winrt_iterator_u32 *impl = winrt_iterator_u32_from_iface( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    return IVectorView_IInspectable_GetAt( &impl->view->IVectorView_iface, impl->index, value );
}

static HRESULT WINAPI winrt_iterator_u32_get_HasCurrent( IIterator_IInspectable *iface, boolean *value )
{
    struct winrt_iterator_u32 *impl = winrt_iterator_u32_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = impl->index < impl->view->size;
    return S_OK;
}

static HRESULT WINAPI winrt_iterator_u32_MoveNext( IIterator_IInspectable *iface, boolean *value )
{
    struct winrt_iterator_u32 *impl = winrt_iterator_u32_from_iface( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (impl->index < impl->view->size) impl->index++;
    return IIterator_IInspectable_get_HasCurrent( iface, value );
}

static HRESULT WINAPI winrt_iterator_u32_GetMany( IIterator_IInspectable *iface, UINT32 items_size,
                                                  IInspectable **items, UINT *count )
{
    struct winrt_iterator_u32 *impl = winrt_iterator_u32_from_iface( iface );
    HRESULT hr;

    TRACE( "iface %p, items_size %u, items %p, count %p.\n", iface, items_size, items, count );

    hr = winrt_u32_get_many( impl->view, impl->index, items_size, (UINT32 *)items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    return hr;
}

static const IIterator_IInspectableVtbl winrt_iterator_u32_vtbl =
{
    winrt_iterator_u32_QueryInterface,
    winrt_iterator_u32_AddRef,
    winrt_iterator_u32_Release,
    winrt_iterator_u32_GetIids,
    winrt_iterator_u32_GetRuntimeClassName,
    winrt_iterator_u32_GetTrustLevel,
    winrt_iterator_u32_get_Current,
    winrt_iterator_u32_get_HasCurrent,
    winrt_iterator_u32_MoveNext,
    winrt_iterator_u32_GetMany,
};

static HRESULT WINAPI winrt_vector_view_u32_QueryInterface( IVectorView_IInspectable *iface, REFIID iid, void **out )
{
    struct winrt_vector_view_u32 *impl = winrt_vector_view_u32_from_iface( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, impl->iids.view ))
    {
        IInspectable_AddRef( (*out = &impl->IVectorView_iface) );
        return S_OK;
    }

    if (IsEqualGUID( iid, impl->iids.iterable ))
    {
        IInspectable_AddRef( (*out = &impl->IIterable_iface) );
        return S_OK;
    }

    WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI winrt_vector_view_u32_AddRef( IVectorView_IInspectable *iface )
{
    return InterlockedIncrement( &winrt_vector_view_u32_from_iface( iface )->ref );
}

static ULONG WINAPI winrt_vector_view_u32_Release( IVectorView_IInspectable *iface )
{
    struct winrt_vector_view_u32 *impl = winrt_vector_view_u32_from_iface( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI winrt_vector_view_u32_GetIids( IVectorView_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    struct winrt_vector_view_u32 *impl = winrt_vector_view_u32_from_iface( iface );
    return winrt_collection_get_iids( impl->iids.view, impl->iids.iterable, iid_count, iids );
}

static HRESULT WINAPI winrt_vector_view_u32_GetRuntimeClassName( IVectorView_IInspectable *iface, HSTRING *class_name )
{
    return winrt_collection_get_name( L"IVectorView", winrt_vector_view_u32_from_iface( iface )->iids.type, class_name );
}

static HRESULT WINAPI winrt_vector_view_u32_GetTrustLevel( IVectorView_IInspectable *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_u32_GetAt( IVectorView_IInspectable *iface, UINT32 index, IInspectable **value )
{
    struct winrt_vector_view_u32 *impl = winrt_vector_view_u32_from_iface( iface );
    UINT32 *number = (UINT32 *)value;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *number = 0;
    if (index >= impl->size) return E_BOUNDS;
    *number = impl->elements[index];
    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_u32_get_Size( IVectorView_IInspectable *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = winrt_vector_view_u32_from_iface( iface )->size;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_u32_IndexOf( IVectorView_IInspectable *iface, IInspectable *element,
                                                     UINT32 *index, BOOLEAN *found )
{
    struct winrt_vector_view_u32 *impl = winrt_vector_view_u32_from_iface( iface );
    UINT32 i, number = (UINT32)(UINT_PTR)element;

    TRACE( "iface %p, element %u, index %p, found %p.\n", iface, number, index, found );

    for (i = 0; i < impl->size && impl->elements[i] != number; ++i) ;
    *found = i < impl->size;
    *index = *found ? i : 0;
    return S_OK;
}

static HRESULT WINAPI winrt_vector_view_u32_GetMany( IVectorView_IInspectable *iface, UINT32 start_index,
                                                     UINT32 items_size, IInspectable **items, UINT *count )
{
    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n", iface, start_index, items_size, items, count );
    return winrt_u32_get_many( winrt_vector_view_u32_from_iface( iface ), start_index, items_size, (UINT32 *)items, count );
}

static const IVectorView_IInspectableVtbl winrt_vector_view_u32_vtbl =
{
    winrt_vector_view_u32_QueryInterface,
    winrt_vector_view_u32_AddRef,
    winrt_vector_view_u32_Release,
    winrt_vector_view_u32_GetIids,
    winrt_vector_view_u32_GetRuntimeClassName,
    winrt_vector_view_u32_GetTrustLevel,
    winrt_vector_view_u32_GetAt,
    winrt_vector_view_u32_get_Size,
    winrt_vector_view_u32_IndexOf,
    winrt_vector_view_u32_GetMany,
};

static HRESULT WINAPI winrt_iterable_u32_QueryInterface( IIterable_IInspectable *iface, REFIID iid, void **out )
{
    return winrt_vector_view_u32_QueryInterface( &winrt_vector_view_u32_from_iterable( iface )->IVectorView_iface, iid, out );
}

static ULONG WINAPI winrt_iterable_u32_AddRef( IIterable_IInspectable *iface )
{
    return winrt_vector_view_u32_AddRef( &winrt_vector_view_u32_from_iterable( iface )->IVectorView_iface );
}

static ULONG WINAPI winrt_iterable_u32_Release( IIterable_IInspectable *iface )
{
    return winrt_vector_view_u32_Release( &winrt_vector_view_u32_from_iterable( iface )->IVectorView_iface );
}

static HRESULT WINAPI winrt_iterable_u32_GetIids( IIterable_IInspectable *iface, ULONG *iid_count, IID **iids )
{
    return winrt_vector_view_u32_GetIids( &winrt_vector_view_u32_from_iterable( iface )->IVectorView_iface, iid_count, iids );
}

static HRESULT WINAPI winrt_iterable_u32_GetRuntimeClassName( IIterable_IInspectable *iface, HSTRING *class_name )
{
    return winrt_vector_view_u32_GetRuntimeClassName( &winrt_vector_view_u32_from_iterable( iface )->IVectorView_iface, class_name );
}

static HRESULT WINAPI winrt_iterable_u32_GetTrustLevel( IIterable_IInspectable *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI winrt_iterable_u32_First( IIterable_IInspectable *iface, IIterator_IInspectable **value )
{
    struct winrt_vector_view_u32 *impl = winrt_vector_view_u32_from_iterable( iface );
    struct winrt_iterator_u32 *iterator;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_iface.lpVtbl = &winrt_iterator_u32_vtbl;
    iterator->ref = 1;
    iterator->view = impl;
    IVectorView_IInspectable_AddRef( &impl->IVectorView_iface );
    *value = &iterator->IIterator_iface;
    return S_OK;
}

static const IIterable_IInspectableVtbl winrt_iterable_u32_vtbl =
{
    winrt_iterable_u32_QueryInterface,
    winrt_iterable_u32_AddRef,
    winrt_iterable_u32_Release,
    winrt_iterable_u32_GetIids,
    winrt_iterable_u32_GetRuntimeClassName,
    winrt_iterable_u32_GetTrustLevel,
    winrt_iterable_u32_First,
};

static inline HRESULT winrt_vector_view_u32_create( const struct winrt_vector_iids *iids, const UINT32 *elements,
                                                    UINT32 count, void **out )
{
    struct winrt_vector_view_u32 *impl;

    if (!(impl = calloc( 1, offsetof( struct winrt_vector_view_u32, elements[count] ) ))) return E_OUTOFMEMORY;
    impl->IVectorView_iface.lpVtbl = &winrt_vector_view_u32_vtbl;
    impl->IIterable_iface.lpVtbl = &winrt_iterable_u32_vtbl;
    impl->iids = *iids;
    impl->ref = 1;
    impl->size = count;
    if (count) memcpy( impl->elements, elements, count * sizeof(*elements) );

    *out = &impl->IVectorView_iface;
    return S_OK;
}

#endif /* WINRT_VECTOR_UINT32 */

#endif /* __WINE_WINE_WINRT_VECTOR_H */
