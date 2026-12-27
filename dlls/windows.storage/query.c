/*
 * Windows.Storage.Search: QueryOptions and the file, folder and item queries of a StorageFolder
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

/* There is no indexer: a query walks the folder (and its subfolders for a deep one) each time it is read. What a
 * query supports follows what Windows 11 did with a folder that is not indexed (WineExplorer tests/uwp/u1_1, mode
 * storage): options that need the indexer (OnlyUseIndexer, the groupings of CommonFolderQuery) and sorting by a
 * property other than the name, the size, the date modified and the search rank make reading the query fail with
 * E_INVALIDARG (the folder's GetFilesAsync and GetFoldersAsync fail at once). Items are sorted
 * by their sort entries, then by name; an item query lists the folders first. The file type filter applies to files
 * only, ignoring case. The user search filter keeps the items whose name has a word starting with each of its
 * words; the application search filter understands conditions on System.FileName and System.ItemNameDisplay.
 * ContentsChanged is raised from a thread of the result, which waits for changes of the folder while the event has
 * handlers; changes within 100 ms of each other are one event. */

#include <stdlib.h>
#include "private.h"
#include "objbase.h"
#include "winnls.h"
#include "wine/weakref.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

enum { KIND_ITEMS, KIND_FILES, KIND_FOLDERS }; /* as enum item_kind of folder.c */

static HRESULT string_dup( HSTRING value, HSTRING *out )
{
    return WindowsDuplicateString( value, out );
}

/* ---- the file type filter: a vector of strings that are "*" or start with a dot ------------------------------- */

struct type_vector
{
    IVector_HSTRING IVector_HSTRING_iface;
    IIterable_HSTRING IIterable_HSTRING_iface;
    IVector_HSTRING *inner;
    LONG ref;
};

static BOOL type_valid( HSTRING value )
{
    UINT32 length;
    const WCHAR *text = WindowsGetStringRawBuffer( value, &length );

    return length && (text[0] == '.' || (length == 1 && text[0] == '*'));
}

static inline struct type_vector *impl_from_IVector_HSTRING( IVector_HSTRING *iface )
{
    return CONTAINING_RECORD( iface, struct type_vector, IVector_HSTRING_iface );
}

static HRESULT WINAPI type_vector_QueryInterface( IVector_HSTRING *iface, REFIID iid, void **out )
{
    struct type_vector *impl = impl_from_IVector_HSTRING( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVector_HSTRING ))
        *out = &impl->IVector_HSTRING_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_HSTRING ))
        *out = &impl->IIterable_HSTRING_iface;
    else
    {
        *out = NULL;
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI type_vector_AddRef( IVector_HSTRING *iface )
{
    return InterlockedIncrement( &impl_from_IVector_HSTRING( iface )->ref );
}

static ULONG WINAPI type_vector_Release( IVector_HSTRING *iface )
{
    struct type_vector *impl = impl_from_IVector_HSTRING( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVector_HSTRING_Release( impl->inner );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI type_vector_GetIids( IVector_HSTRING *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI type_vector_GetRuntimeClassName( IVector_HSTRING *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.Pickers.FileExtensionVector";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI type_vector_GetTrustLevel( IVector_HSTRING *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI type_vector_GetAt( IVector_HSTRING *iface, UINT32 index, HSTRING *value )
{
    return IVector_HSTRING_GetAt( impl_from_IVector_HSTRING( iface )->inner, index, value );
}

static HRESULT WINAPI type_vector_get_Size( IVector_HSTRING *iface, UINT32 *value )
{
    return IVector_HSTRING_get_Size( impl_from_IVector_HSTRING( iface )->inner, value );
}

static HRESULT WINAPI type_vector_GetView( IVector_HSTRING *iface, IVectorView_HSTRING **value )
{
    return IVector_HSTRING_GetView( impl_from_IVector_HSTRING( iface )->inner, value );
}

static HRESULT WINAPI type_vector_IndexOf( IVector_HSTRING *iface, HSTRING element, UINT32 *index, boolean *found )
{
    return IVector_HSTRING_IndexOf( impl_from_IVector_HSTRING( iface )->inner, element, index, found );
}

static HRESULT WINAPI type_vector_SetAt( IVector_HSTRING *iface, UINT32 index, HSTRING value )
{
    if (!type_valid( value )) return E_INVALIDARG;
    return IVector_HSTRING_SetAt( impl_from_IVector_HSTRING( iface )->inner, index, value );
}

static HRESULT WINAPI type_vector_InsertAt( IVector_HSTRING *iface, UINT32 index, HSTRING value )
{
    if (!type_valid( value )) return E_INVALIDARG;
    return IVector_HSTRING_InsertAt( impl_from_IVector_HSTRING( iface )->inner, index, value );
}

static HRESULT WINAPI type_vector_RemoveAt( IVector_HSTRING *iface, UINT32 index )
{
    return IVector_HSTRING_RemoveAt( impl_from_IVector_HSTRING( iface )->inner, index );
}

static HRESULT WINAPI type_vector_Append( IVector_HSTRING *iface, HSTRING value )
{
    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    if (!type_valid( value )) return E_INVALIDARG;
    return IVector_HSTRING_Append( impl_from_IVector_HSTRING( iface )->inner, value );
}

static HRESULT WINAPI type_vector_RemoveAtEnd( IVector_HSTRING *iface )
{
    return IVector_HSTRING_RemoveAtEnd( impl_from_IVector_HSTRING( iface )->inner );
}

static HRESULT WINAPI type_vector_Clear( IVector_HSTRING *iface )
{
    return IVector_HSTRING_Clear( impl_from_IVector_HSTRING( iface )->inner );
}

static HRESULT WINAPI type_vector_GetMany( IVector_HSTRING *iface, UINT32 start, UINT32 size, HSTRING *items, UINT32 *count )
{
    return IVector_HSTRING_GetMany( impl_from_IVector_HSTRING( iface )->inner, start, size, items, count );
}

static HRESULT WINAPI type_vector_ReplaceAll( IVector_HSTRING *iface, UINT32 count, HSTRING *items )
{
    UINT32 i;

    for (i = 0; i < count; i++) if (!type_valid( items[i] )) return E_INVALIDARG;
    return IVector_HSTRING_ReplaceAll( impl_from_IVector_HSTRING( iface )->inner, count, items );
}

static const struct IVector_HSTRINGVtbl type_vector_vtbl =
{
    type_vector_QueryInterface,
    type_vector_AddRef,
    type_vector_Release,
    /* IInspectable methods */
    type_vector_GetIids,
    type_vector_GetRuntimeClassName,
    type_vector_GetTrustLevel,
    /* IVector<HSTRING> methods */
    type_vector_GetAt,
    type_vector_get_Size,
    type_vector_GetView,
    type_vector_IndexOf,
    type_vector_SetAt,
    type_vector_InsertAt,
    type_vector_RemoveAt,
    type_vector_Append,
    type_vector_RemoveAtEnd,
    type_vector_Clear,
    type_vector_GetMany,
    type_vector_ReplaceAll,
};

DEFINE_IINSPECTABLE( type_iterable, IIterable_HSTRING, struct type_vector, IVector_HSTRING_iface )

static HRESULT WINAPI type_iterable_First( IIterable_HSTRING *iface, IIterator_HSTRING **value )
{
    struct type_vector *impl = impl_from_IIterable_HSTRING( iface );
    IIterable_HSTRING *iterable;
    HRESULT hr;

    if (FAILED(hr = IVector_HSTRING_QueryInterface( impl->inner, &IID_IIterable_HSTRING, (void **)&iterable ))) return hr;
    hr = IIterable_HSTRING_First( iterable, value );
    IIterable_HSTRING_Release( iterable );
    return hr;
}

static const struct IIterable_HSTRINGVtbl type_iterable_vtbl =
{
    type_iterable_QueryInterface,
    type_iterable_AddRef,
    type_iterable_Release,
    /* IInspectable methods */
    type_iterable_GetIids,
    type_iterable_GetRuntimeClassName,
    type_iterable_GetTrustLevel,
    /* IIterable<HSTRING> methods */
    type_iterable_First,
};

static HRESULT type_vector_create( IVector_HSTRING **out )
{
    struct type_vector *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    if (FAILED(hr = vector_hstring_create( &impl->inner )))
    {
        free( impl );
        return hr;
    }
    impl->IVector_HSTRING_iface.lpVtbl = &type_vector_vtbl;
    impl->IIterable_HSTRING_iface.lpVtbl = &type_iterable_vtbl;
    impl->ref = 1;
    *out = &impl->IVector_HSTRING_iface;
    return S_OK;
}

/* ---- the sort order: a vector of SortEntry, its views and iterators ------------------------------------------- */

struct sort_entries
{
    SortEntry *entries;
    UINT32 size;
    UINT32 capacity;
};

static void sort_entries_clear( struct sort_entries *list )
{
    UINT32 i;

    for (i = 0; i < list->size; i++) WindowsDeleteString( list->entries[i].PropertyName );
    list->size = 0;
}

static HRESULT sort_entries_insert( struct sort_entries *list, UINT32 index, SortEntry value )
{
    SortEntry *tmp;
    HSTRING name;
    HRESULT hr;

    if (index > list->size) return E_BOUNDS;
    if (list->size == list->capacity)
    {
        UINT32 capacity = list->capacity ? list->capacity * 2 : 4;
        if (!(tmp = realloc( list->entries, capacity * sizeof(*tmp) ))) return E_OUTOFMEMORY;
        list->entries = tmp;
        list->capacity = capacity;
    }
    if (FAILED(hr = string_dup( value.PropertyName, &name ))) return hr;
    memmove( list->entries + index + 1, list->entries + index, (list->size - index) * sizeof(*tmp) );
    list->entries[index].PropertyName = name;
    list->entries[index].AscendingOrder = value.AscendingOrder;
    list->size++;
    return S_OK;
}

static HRESULT sort_entries_copy_out( const SortEntry *entry, SortEntry *value )
{
    value->AscendingOrder = entry->AscendingOrder;
    return string_dup( entry->PropertyName, &value->PropertyName );
}

static HRESULT sort_entries_get_many( const struct sort_entries *list, UINT32 start, UINT32 size, SortEntry *items, UINT32 *count )
{
    UINT32 i;
    HRESULT hr;

    *count = 0;
    if (start > list->size) return E_BOUNDS;
    for (i = 0; i < size && start + i < list->size; i++)
    {
        if (FAILED(hr = sort_entries_copy_out( list->entries + start + i, items + i )))
        {
            while (i--) WindowsDeleteString( items[i].PropertyName );
            return hr;
        }
    }
    *count = i;
    return S_OK;
}

static void sort_entries_index_of( const struct sort_entries *list, SortEntry element, UINT32 *index, boolean *found )
{
    INT32 order;
    UINT32 i;

    for (i = 0; i < list->size; i++)
    {
        if (list->entries[i].AscendingOrder != element.AscendingOrder) continue;
        if (SUCCEEDED(WindowsCompareStringOrdinal( list->entries[i].PropertyName, element.PropertyName, &order )) && !order)
        {
            *index = i;
            *found = TRUE;
            return;
        }
    }
    *index = 0;
    *found = FALSE;
}

/* a view: a copy of the entries at the time it was made */
struct sort_view
{
    IVectorView_SortEntry IVectorView_SortEntry_iface;
    IIterable_SortEntry IIterable_SortEntry_iface;
    LONG ref;
    struct sort_entries list;
};

struct sort_iterator
{
    IIterator_SortEntry IIterator_SortEntry_iface;
    LONG ref;
    struct sort_view *view;
    UINT32 index;
};

static inline struct sort_iterator *impl_from_IIterator_SortEntry( IIterator_SortEntry *iface )
{
    return CONTAINING_RECORD( iface, struct sort_iterator, IIterator_SortEntry_iface );
}

static HRESULT WINAPI sort_iterator_QueryInterface( IIterator_SortEntry *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_SortEntry ))
    {
        IInspectable_AddRef( (*out = iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI sort_iterator_AddRef( IIterator_SortEntry *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_SortEntry( iface )->ref );
}

static ULONG WINAPI sort_iterator_Release( IIterator_SortEntry *iface )
{
    struct sort_iterator *impl = impl_from_IIterator_SortEntry( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_SortEntry_Release( &impl->view->IVectorView_SortEntry_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI sort_iterator_GetIids( IIterator_SortEntry *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI sort_iterator_GetRuntimeClassName( IIterator_SortEntry *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI sort_iterator_GetTrustLevel( IIterator_SortEntry *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI sort_iterator_get_Current( IIterator_SortEntry *iface, SortEntry *value )
{
    struct sort_iterator *impl = impl_from_IIterator_SortEntry( iface );

    if (impl->index >= impl->view->list.size) return E_BOUNDS;
    return sort_entries_copy_out( impl->view->list.entries + impl->index, value );
}

static HRESULT WINAPI sort_iterator_get_HasCurrent( IIterator_SortEntry *iface, boolean *value )
{
    struct sort_iterator *impl = impl_from_IIterator_SortEntry( iface );

    *value = impl->index < impl->view->list.size;
    return S_OK;
}

static HRESULT WINAPI sort_iterator_MoveNext( IIterator_SortEntry *iface, boolean *value )
{
    struct sort_iterator *impl = impl_from_IIterator_SortEntry( iface );

    if (impl->index < impl->view->list.size) impl->index++;
    *value = impl->index < impl->view->list.size;
    return S_OK;
}

static HRESULT WINAPI sort_iterator_GetMany( IIterator_SortEntry *iface, UINT32 size, SortEntry *items, UINT32 *count )
{
    struct sort_iterator *impl = impl_from_IIterator_SortEntry( iface );
    HRESULT hr;

    if (FAILED(hr = sort_entries_get_many( &impl->view->list, impl->index, size, items, count ))) return hr;
    impl->index += *count;
    return S_OK;
}

static const struct IIterator_SortEntryVtbl sort_iterator_vtbl =
{
    sort_iterator_QueryInterface,
    sort_iterator_AddRef,
    sort_iterator_Release,
    /* IInspectable methods */
    sort_iterator_GetIids,
    sort_iterator_GetRuntimeClassName,
    sort_iterator_GetTrustLevel,
    /* IIterator<SortEntry> methods */
    sort_iterator_get_Current,
    sort_iterator_get_HasCurrent,
    sort_iterator_MoveNext,
    sort_iterator_GetMany,
};

static inline struct sort_view *impl_from_IVectorView_SortEntry( IVectorView_SortEntry *iface )
{
    return CONTAINING_RECORD( iface, struct sort_view, IVectorView_SortEntry_iface );
}

static HRESULT WINAPI sort_view_QueryInterface( IVectorView_SortEntry *iface, REFIID iid, void **out )
{
    struct sort_view *impl = impl_from_IVectorView_SortEntry( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_SortEntry ))
        *out = &impl->IVectorView_SortEntry_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_SortEntry ))
        *out = &impl->IIterable_SortEntry_iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI sort_view_AddRef( IVectorView_SortEntry *iface )
{
    return InterlockedIncrement( &impl_from_IVectorView_SortEntry( iface )->ref );
}

static ULONG WINAPI sort_view_Release( IVectorView_SortEntry *iface )
{
    struct sort_view *impl = impl_from_IVectorView_SortEntry( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        sort_entries_clear( &impl->list );
        free( impl->list.entries );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI sort_view_GetIids( IVectorView_SortEntry *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI sort_view_GetRuntimeClassName( IVectorView_SortEntry *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI sort_view_GetTrustLevel( IVectorView_SortEntry *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI sort_view_GetAt( IVectorView_SortEntry *iface, UINT32 index, SortEntry *value )
{
    struct sort_view *impl = impl_from_IVectorView_SortEntry( iface );

    if (index >= impl->list.size) return E_BOUNDS;
    return sort_entries_copy_out( impl->list.entries + index, value );
}

static HRESULT WINAPI sort_view_get_Size( IVectorView_SortEntry *iface, UINT32 *value )
{
    *value = impl_from_IVectorView_SortEntry( iface )->list.size;
    return S_OK;
}

static HRESULT WINAPI sort_view_IndexOf( IVectorView_SortEntry *iface, SortEntry element, UINT32 *index, boolean *found )
{
    sort_entries_index_of( &impl_from_IVectorView_SortEntry( iface )->list, element, index, found );
    return S_OK;
}

static HRESULT WINAPI sort_view_GetMany( IVectorView_SortEntry *iface, UINT32 start, UINT32 size, SortEntry *items, UINT32 *count )
{
    return sort_entries_get_many( &impl_from_IVectorView_SortEntry( iface )->list, start, size, items, count );
}

static const struct IVectorView_SortEntryVtbl sort_view_vtbl =
{
    sort_view_QueryInterface,
    sort_view_AddRef,
    sort_view_Release,
    /* IInspectable methods */
    sort_view_GetIids,
    sort_view_GetRuntimeClassName,
    sort_view_GetTrustLevel,
    /* IVectorView<SortEntry> methods */
    sort_view_GetAt,
    sort_view_get_Size,
    sort_view_IndexOf,
    sort_view_GetMany,
};

DEFINE_IINSPECTABLE_( sort_view_iterable, IIterable_SortEntry, struct sort_view, sort_view_from_IIterable, IIterable_SortEntry_iface,
                      &impl->IVectorView_SortEntry_iface )

static HRESULT WINAPI sort_view_iterable_First( IIterable_SortEntry *iface, IIterator_SortEntry **value )
{
    struct sort_view *impl = sort_view_from_IIterable( iface );
    struct sort_iterator *iterator;

    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_SortEntry_iface.lpVtbl = &sort_iterator_vtbl;
    iterator->ref = 1;
    IVectorView_SortEntry_AddRef( &impl->IVectorView_SortEntry_iface );
    iterator->view = impl;
    *value = &iterator->IIterator_SortEntry_iface;
    return S_OK;
}

static const struct IIterable_SortEntryVtbl sort_view_iterable_vtbl =
{
    sort_view_iterable_QueryInterface,
    sort_view_iterable_AddRef,
    sort_view_iterable_Release,
    /* IInspectable methods */
    sort_view_iterable_GetIids,
    sort_view_iterable_GetRuntimeClassName,
    sort_view_iterable_GetTrustLevel,
    /* IIterable<SortEntry> methods */
    sort_view_iterable_First,
};

static HRESULT sort_view_create( const struct sort_entries *list, struct sort_view **out )
{
    struct sort_view *impl;
    HRESULT hr = S_OK;
    UINT32 i;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVectorView_SortEntry_iface.lpVtbl = &sort_view_vtbl;
    impl->IIterable_SortEntry_iface.lpVtbl = &sort_view_iterable_vtbl;
    impl->ref = 1;
    for (i = 0; i < list->size && SUCCEEDED(hr); i++) hr = sort_entries_insert( &impl->list, i, list->entries[i] );
    if (FAILED(hr))
    {
        IVectorView_SortEntry_Release( &impl->IVectorView_SortEntry_iface );
        return hr;
    }
    *out = impl;
    return S_OK;
}

struct sort_vector
{
    IVector_SortEntry IVector_SortEntry_iface;
    IIterable_SortEntry IIterable_SortEntry_iface;
    LONG ref;
    SRWLOCK lock;
    struct sort_entries list;
};

static inline struct sort_vector *impl_from_IVector_SortEntry( IVector_SortEntry *iface )
{
    return CONTAINING_RECORD( iface, struct sort_vector, IVector_SortEntry_iface );
}

static HRESULT WINAPI sort_vector_QueryInterface( IVector_SortEntry *iface, REFIID iid, void **out )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVector_SortEntry ))
        *out = &impl->IVector_SortEntry_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_SortEntry ))
        *out = &impl->IIterable_SortEntry_iface;
    else
    {
        *out = NULL;
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI sort_vector_AddRef( IVector_SortEntry *iface )
{
    return InterlockedIncrement( &impl_from_IVector_SortEntry( iface )->ref );
}

static ULONG WINAPI sort_vector_Release( IVector_SortEntry *iface )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        sort_entries_clear( &impl->list );
        free( impl->list.entries );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI sort_vector_GetIids( IVector_SortEntry *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI sort_vector_GetRuntimeClassName( IVector_SortEntry *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.Search.SortEntryVector";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI sort_vector_GetTrustLevel( IVector_SortEntry *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI sort_vector_GetAt( IVector_SortEntry *iface, UINT32 index, SortEntry *value )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr = E_BOUNDS;

    AcquireSRWLockShared( &impl->lock );
    if (index < impl->list.size) hr = sort_entries_copy_out( impl->list.entries + index, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI sort_vector_get_Size( IVector_SortEntry *iface, UINT32 *value )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );

    AcquireSRWLockShared( &impl->lock );
    *value = impl->list.size;
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI sort_vector_GetView( IVector_SortEntry *iface, IVectorView_SortEntry **value )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    struct sort_view *view;
    HRESULT hr;

    AcquireSRWLockShared( &impl->lock );
    hr = sort_view_create( &impl->list, &view );
    ReleaseSRWLockShared( &impl->lock );
    if (SUCCEEDED(hr)) *value = &view->IVectorView_SortEntry_iface;
    return hr;
}

static HRESULT WINAPI sort_vector_IndexOf( IVector_SortEntry *iface, SortEntry element, UINT32 *index, boolean *found )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );

    AcquireSRWLockShared( &impl->lock );
    sort_entries_index_of( &impl->list, element, index, found );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI sort_vector_SetAt( IVector_SortEntry *iface, UINT32 index, SortEntry value )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr = E_BOUNDS;
    HSTRING name;

    AcquireSRWLockExclusive( &impl->lock );
    if (index < impl->list.size && SUCCEEDED(hr = string_dup( value.PropertyName, &name )))
    {
        WindowsDeleteString( impl->list.entries[index].PropertyName );
        impl->list.entries[index].PropertyName = name;
        impl->list.entries[index].AscendingOrder = value.AscendingOrder;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI sort_vector_InsertAt( IVector_SortEntry *iface, UINT32 index, SortEntry value )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr;

    AcquireSRWLockExclusive( &impl->lock );
    hr = sort_entries_insert( &impl->list, index, value );
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI sort_vector_RemoveAt( IVector_SortEntry *iface, UINT32 index )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr = E_BOUNDS;

    AcquireSRWLockExclusive( &impl->lock );
    if (index < impl->list.size)
    {
        WindowsDeleteString( impl->list.entries[index].PropertyName );
        impl->list.size--;
        memmove( impl->list.entries + index, impl->list.entries + index + 1, (impl->list.size - index) * sizeof(SortEntry) );
        hr = S_OK;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI sort_vector_Append( IVector_SortEntry *iface, SortEntry value )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr;

    TRACE( "iface %p, value {%s, %d}.\n", iface, debugstr_hstring( value.PropertyName ), value.AscendingOrder );

    AcquireSRWLockExclusive( &impl->lock );
    hr = sort_entries_insert( &impl->list, impl->list.size, value );
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI sort_vector_RemoveAtEnd( IVector_SortEntry *iface )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr = E_BOUNDS;

    AcquireSRWLockExclusive( &impl->lock );
    if (impl->list.size)
    {
        WindowsDeleteString( impl->list.entries[--impl->list.size].PropertyName );
        hr = S_OK;
    }
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI sort_vector_Clear( IVector_SortEntry *iface )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );

    AcquireSRWLockExclusive( &impl->lock );
    sort_entries_clear( &impl->list );
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI sort_vector_GetMany( IVector_SortEntry *iface, UINT32 start, UINT32 size, SortEntry *items, UINT32 *count )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr;

    AcquireSRWLockShared( &impl->lock );
    hr = sort_entries_get_many( &impl->list, start, size, items, count );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT WINAPI sort_vector_ReplaceAll( IVector_SortEntry *iface, UINT32 count, SortEntry *items )
{
    struct sort_vector *impl = impl_from_IVector_SortEntry( iface );
    HRESULT hr = S_OK;
    UINT32 i;

    AcquireSRWLockExclusive( &impl->lock );
    sort_entries_clear( &impl->list );
    for (i = 0; i < count && SUCCEEDED(hr); i++) hr = sort_entries_insert( &impl->list, i, items[i] );
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static const struct IVector_SortEntryVtbl sort_vector_vtbl =
{
    sort_vector_QueryInterface,
    sort_vector_AddRef,
    sort_vector_Release,
    /* IInspectable methods */
    sort_vector_GetIids,
    sort_vector_GetRuntimeClassName,
    sort_vector_GetTrustLevel,
    /* IVector<SortEntry> methods */
    sort_vector_GetAt,
    sort_vector_get_Size,
    sort_vector_GetView,
    sort_vector_IndexOf,
    sort_vector_SetAt,
    sort_vector_InsertAt,
    sort_vector_RemoveAt,
    sort_vector_Append,
    sort_vector_RemoveAtEnd,
    sort_vector_Clear,
    sort_vector_GetMany,
    sort_vector_ReplaceAll,
};

DEFINE_IINSPECTABLE_( sort_vector_iterable, IIterable_SortEntry, struct sort_vector, sort_vector_from_IIterable, IIterable_SortEntry_iface,
                      &impl->IVector_SortEntry_iface )

static HRESULT WINAPI sort_vector_iterable_First( IIterable_SortEntry *iface, IIterator_SortEntry **value )
{
    struct sort_vector *impl = sort_vector_from_IIterable( iface );
    IVectorView_SortEntry *view;
    HRESULT hr;

    if (FAILED(hr = sort_vector_GetView( &impl->IVector_SortEntry_iface, &view ))) return hr;
    hr = sort_view_iterable_First( &impl_from_IVectorView_SortEntry( view )->IIterable_SortEntry_iface, value );
    IVectorView_SortEntry_Release( view );
    return hr;
}

static const struct IIterable_SortEntryVtbl sort_vector_iterable_vtbl =
{
    sort_vector_iterable_QueryInterface,
    sort_vector_iterable_AddRef,
    sort_vector_iterable_Release,
    /* IInspectable methods */
    sort_vector_iterable_GetIids,
    sort_vector_iterable_GetRuntimeClassName,
    sort_vector_iterable_GetTrustLevel,
    /* IIterable<SortEntry> methods */
    sort_vector_iterable_First,
};

static HRESULT sort_vector_create( struct sort_vector **out )
{
    struct sort_vector *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVector_SortEntry_iface.lpVtbl = &sort_vector_vtbl;
    impl->IIterable_SortEntry_iface.lpVtbl = &sort_vector_iterable_vtbl;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    *out = impl;
    return S_OK;
}

/* ---- QueryOptions ----------------------------------------------------------------------------------------------- */

struct query_options
{
    IQueryOptions IQueryOptions_iface;
    IQueryOptionsWithProviderFilter IQueryOptionsWithProviderFilter_iface;
    struct weak_reference_source weak_reference_source;

    SRWLOCK lock;
    IVector_HSTRING *file_types;
    struct sort_vector *sort;
    IVector_HSTRING *providers;
    FolderDepth depth;
    IndexerOption indexer;
    DateStackOption date_stack;
    HSTRING application_filter;
    HSTRING user_filter;
    HSTRING language;
    HSTRING group_property;
};

static const struct IQueryOptionsVtbl query_options_vtbl;

static inline struct query_options *impl_from_IQueryOptions( IQueryOptions *iface )
{
    return CONTAINING_RECORD( iface, struct query_options, IQueryOptions_iface );
}

/* NULL for options this module did not make */
static struct query_options *query_options_from( IQueryOptions *iface )
{
    if (!iface || iface->lpVtbl != &query_options_vtbl) return NULL;
    return impl_from_IQueryOptions( iface );
}

static HRESULT WINAPI query_options_QueryInterface( IQueryOptions *iface, REFIID iid, void **out )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IQueryOptions ))
        *out = &impl->IQueryOptions_iface;
    else if (IsEqualGUID( iid, &IID_IQueryOptionsWithProviderFilter ))
        *out = &impl->IQueryOptionsWithProviderFilter_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        *out = NULL;
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI query_options_AddRef( IQueryOptions *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IQueryOptions( iface )->weak_reference_source );
}

static ULONG WINAPI query_options_Release( IQueryOptions *iface )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        if (impl->file_types) IVector_HSTRING_Release( impl->file_types );
        if (impl->sort) IVector_SortEntry_Release( &impl->sort->IVector_SortEntry_iface );
        if (impl->providers) IVector_HSTRING_Release( impl->providers );
        WindowsDeleteString( impl->application_filter );
        WindowsDeleteString( impl->user_filter );
        WindowsDeleteString( impl->language );
        WindowsDeleteString( impl->group_property );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI query_options_GetIids( IQueryOptions *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI query_options_GetRuntimeClassName( IQueryOptions *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Storage_Search_QueryOptions,
                                wcslen( RuntimeClass_Windows_Storage_Search_QueryOptions ), class_name );
}

static HRESULT WINAPI query_options_GetTrustLevel( IQueryOptions *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI query_options_get_FileTypeFilter( IQueryOptions *iface, IVector_HSTRING **value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );

    if (!value) return E_POINTER;
    IVector_HSTRING_AddRef( (*value = impl->file_types) );
    return S_OK;
}

static HRESULT WINAPI query_options_get_FolderDepth( IQueryOptions *iface, FolderDepth *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IQueryOptions( iface )->depth;
    return S_OK;
}

static HRESULT WINAPI query_options_put_FolderDepth( IQueryOptions *iface, FolderDepth value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IQueryOptions( iface )->depth = value;
    return S_OK;
}

static HRESULT get_string( struct query_options *impl, HSTRING *field, HSTRING *value )
{
    HRESULT hr;

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = string_dup( *field, value );
    ReleaseSRWLockShared( &impl->lock );
    return hr;
}

static HRESULT put_string( struct query_options *impl, HSTRING *field, HSTRING value )
{
    HSTRING copy;
    HRESULT hr;

    if (FAILED(hr = string_dup( value, &copy ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    WindowsDeleteString( *field );
    *field = copy;
    ReleaseSRWLockExclusive( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI query_options_get_ApplicationSearchFilter( IQueryOptions *iface, HSTRING *value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    return get_string( impl, &impl->application_filter, value );
}

static HRESULT WINAPI query_options_put_ApplicationSearchFilter( IQueryOptions *iface, HSTRING value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    return put_string( impl, &impl->application_filter, value );
}

static HRESULT WINAPI query_options_get_UserSearchFilter( IQueryOptions *iface, HSTRING *value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    return get_string( impl, &impl->user_filter, value );
}

static HRESULT WINAPI query_options_put_UserSearchFilter( IQueryOptions *iface, HSTRING value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    TRACE( "iface %p, value %s.\n", iface, debugstr_hstring( value ) );
    return put_string( impl, &impl->user_filter, value );
}

static HRESULT WINAPI query_options_get_Language( IQueryOptions *iface, HSTRING *value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    return get_string( impl, &impl->language, value );
}

static HRESULT WINAPI query_options_put_Language( IQueryOptions *iface, HSTRING value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    return put_string( impl, &impl->language, value );
}

static HRESULT WINAPI query_options_get_IndexerOption( IQueryOptions *iface, IndexerOption *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IQueryOptions( iface )->indexer;
    return S_OK;
}

static HRESULT WINAPI query_options_put_IndexerOption( IQueryOptions *iface, IndexerOption value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IQueryOptions( iface )->indexer = value;
    return S_OK;
}

static HRESULT WINAPI query_options_get_SortOrder( IQueryOptions *iface, IVector_SortEntry **value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );

    if (!value) return E_POINTER;
    IVector_SortEntry_AddRef( (*value = &impl->sort->IVector_SortEntry_iface) );
    return S_OK;
}

static HRESULT WINAPI query_options_get_GroupPropertyName( IQueryOptions *iface, HSTRING *value )
{
    struct query_options *impl = impl_from_IQueryOptions( iface );
    return get_string( impl, &impl->group_property, value );
}

static HRESULT WINAPI query_options_get_DateStackOption( IQueryOptions *iface, DateStackOption *value )
{
    if (!value) return E_POINTER;
    *value = impl_from_IQueryOptions( iface )->date_stack;
    return S_OK;
}

static HRESULT WINAPI query_options_SaveToString( IQueryOptions *iface, HSTRING *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI query_options_LoadFromString( IQueryOptions *iface, HSTRING value )
{
    FIXME( "iface %p, value %s stub!\n", iface, debugstr_hstring( value ) );
    return E_NOTIMPL;
}

static HRESULT WINAPI query_options_SetThumbnailPrefetch( IQueryOptions *iface, ThumbnailMode mode, UINT32 size, ThumbnailOptions options )
{
    TRACE( "iface %p, mode %d, size %u, options %#x: no thumbnails to fetch.\n", iface, mode, size, options );
    return S_OK;
}

static HRESULT WINAPI query_options_SetPropertyPrefetch( IQueryOptions *iface, PropertyPrefetchOptions options, IIterable_HSTRING *names )
{
    TRACE( "iface %p, options %#x, names %p: the properties are read when asked for.\n", iface, options, names );
    return S_OK;
}

static const struct IQueryOptionsVtbl query_options_vtbl =
{
    query_options_QueryInterface,
    query_options_AddRef,
    query_options_Release,
    /* IInspectable methods */
    query_options_GetIids,
    query_options_GetRuntimeClassName,
    query_options_GetTrustLevel,
    /* IQueryOptions methods */
    query_options_get_FileTypeFilter,
    query_options_get_FolderDepth,
    query_options_put_FolderDepth,
    query_options_get_ApplicationSearchFilter,
    query_options_put_ApplicationSearchFilter,
    query_options_get_UserSearchFilter,
    query_options_put_UserSearchFilter,
    query_options_get_Language,
    query_options_put_Language,
    query_options_get_IndexerOption,
    query_options_put_IndexerOption,
    query_options_get_SortOrder,
    query_options_get_GroupPropertyName,
    query_options_get_DateStackOption,
    query_options_SaveToString,
    query_options_LoadFromString,
    query_options_SetThumbnailPrefetch,
    query_options_SetPropertyPrefetch,
};

DEFINE_IINSPECTABLE( provider_filter, IQueryOptionsWithProviderFilter, struct query_options, IQueryOptions_iface )

static HRESULT WINAPI provider_filter_get_StorageProviderIdFilter( IQueryOptionsWithProviderFilter *iface, IVector_HSTRING **value )
{
    struct query_options *impl = impl_from_IQueryOptionsWithProviderFilter( iface );

    if (!value) return E_POINTER;
    IVector_HSTRING_AddRef( (*value = impl->providers) );
    return S_OK;
}

static const struct IQueryOptionsWithProviderFilterVtbl provider_filter_vtbl =
{
    provider_filter_QueryInterface,
    provider_filter_AddRef,
    provider_filter_Release,
    /* IInspectable methods */
    provider_filter_GetIids,
    provider_filter_GetRuntimeClassName,
    provider_filter_GetTrustLevel,
    /* IQueryOptionsWithProviderFilter methods */
    provider_filter_get_StorageProviderIdFilter,
};

/* a sort order: property names, '-' before a name for a descending entry */
static HRESULT options_set_sort( struct query_options *impl, const WCHAR *const *names, UINT32 count )
{
    SortEntry entry;
    HRESULT hr = S_OK;
    UINT32 i;

    IVector_SortEntry_Clear( &impl->sort->IVector_SortEntry_iface );
    for (i = 0; i < count && SUCCEEDED(hr); i++)
    {
        const WCHAR *name = names[i] + (names[i][0] == '-');

        entry.AscendingOrder = names[i][0] != '-';
        if (FAILED(hr = WindowsCreateString( name, wcslen( name ), &entry.PropertyName ))) break;
        hr = IVector_SortEntry_Append( &impl->sort->IVector_SortEntry_iface, entry );
        WindowsDeleteString( entry.PropertyName );
    }
    return hr;
}

/* QueryOptions(): a shallow query sorted by name, without the indexer */
static HRESULT options_create( struct query_options **out )
{
    static const WCHAR *const by_name[] = { L"System.ItemNameDisplay" };
    struct query_options *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IQueryOptions_iface.lpVtbl = &query_options_vtbl;
    impl->IQueryOptionsWithProviderFilter_iface.lpVtbl = &provider_filter_vtbl;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IQueryOptions_iface )))
    {
        free( impl );
        return hr;
    }
    InitializeSRWLock( &impl->lock );
    impl->depth = FolderDepth_Shallow;
    impl->indexer = IndexerOption_DoNotUseIndexer;
    impl->date_stack = DateStackOption_None;
    if (SUCCEEDED(hr = type_vector_create( &impl->file_types )) && SUCCEEDED(hr = sort_vector_create( &impl->sort )) &&
        SUCCEEDED(hr = vector_hstring_create( &impl->providers )))
        hr = options_set_sort( impl, by_name, ARRAY_SIZE(by_name) );
    if (FAILED(hr))
    {
        IQueryOptions_Release( &impl->IQueryOptions_iface );
        return hr;
    }
    *out = impl;
    return S_OK;
}

/* a copy that does not change with the original */
static HRESULT options_copy( struct query_options *source, struct query_options **out )
{
    IIterable_HSTRING *types;
    struct query_options *impl;
    HRESULT hr;
    UINT32 i;

    if (FAILED(hr = options_create( &impl ))) return hr;
    impl->depth = source->depth;
    impl->indexer = source->indexer;
    impl->date_stack = source->date_stack;
    AcquireSRWLockShared( &source->lock );
    if (SUCCEEDED(hr = string_dup( source->application_filter, &impl->application_filter )) &&
        SUCCEEDED(hr = string_dup( source->user_filter, &impl->user_filter )) &&
        SUCCEEDED(hr = string_dup( source->language, &impl->language )))
        hr = string_dup( source->group_property, &impl->group_property );
    ReleaseSRWLockShared( &source->lock );

    if (SUCCEEDED(hr) && SUCCEEDED(hr = IVector_HSTRING_QueryInterface( source->file_types, &IID_IIterable_HSTRING, (void **)&types )))
    {
        IVector_HSTRING *copy;

        if (SUCCEEDED(hr = vector_hstring_create_copy( types, &copy )))
        {
            UINT32 size = 0;
            HSTRING value;

            IVector_HSTRING_get_Size( copy, &size );
            for (i = 0; i < size && SUCCEEDED(hr); i++)
            {
                if (FAILED(hr = IVector_HSTRING_GetAt( copy, i, &value ))) break;
                hr = IVector_HSTRING_Append( impl->file_types, value );
                WindowsDeleteString( value );
            }
            IVector_HSTRING_Release( copy );
        }
        IIterable_HSTRING_Release( types );
    }
    if (SUCCEEDED(hr))
    {
        IVector_SortEntry_Clear( &impl->sort->IVector_SortEntry_iface );
        AcquireSRWLockShared( &source->sort->lock );
        for (i = 0; i < source->sort->list.size && SUCCEEDED(hr); i++)
            hr = sort_entries_insert( &impl->sort->list, i, source->sort->list.entries[i] );
        ReleaseSRWLockShared( &source->sort->lock );
    }
    if (FAILED(hr))
    {
        IQueryOptions_Release( &impl->IQueryOptions_iface );
        return hr;
    }
    *out = impl;
    return S_OK;
}

HRESULT query_options_create_file( CommonFileQuery query, IIterable_HSTRING *file_types, IQueryOptions **out )
{
    static const WCHAR *const by_name[] = { L"System.ItemNameDisplay" };
    static const WCHAR *const by_title[] = { L"System.Title" };
    static const WCHAR *const by_music[] = { L"System.Music.DisplayArtist", L"System.Music.AlbumTitle",
                                             L"System.Music.TrackNumber", L"System.Title" };
    static const WCHAR *const by_rank[] = { L"-System.Search.Rank", L"-System.DateModified", L"System.ItemNameDisplay" };
    static const WCHAR *const by_date[] = { L"-System.ItemDate" };
    static const struct
    {
        FolderDepth depth;
        IndexerOption indexer;
        const WCHAR *const *sort;
        UINT32 count;
    }
    queries[] =
    {
        [CommonFileQuery_DefaultQuery]           = { FolderDepth_Shallow, IndexerOption_DoNotUseIndexer, by_name, ARRAY_SIZE(by_name) },
        [CommonFileQuery_OrderByName]            = { FolderDepth_Deep, IndexerOption_UseIndexerWhenAvailable, by_name, ARRAY_SIZE(by_name) },
        [CommonFileQuery_OrderByTitle]           = { FolderDepth_Deep, IndexerOption_OnlyUseIndexer, by_title, ARRAY_SIZE(by_title) },
        [CommonFileQuery_OrderByMusicProperties] = { FolderDepth_Deep, IndexerOption_OnlyUseIndexer, by_music, ARRAY_SIZE(by_music) },
        [CommonFileQuery_OrderBySearchRank]      = { FolderDepth_Deep, IndexerOption_UseIndexerWhenAvailable, by_rank, ARRAY_SIZE(by_rank) },
        [CommonFileQuery_OrderByDate]            = { FolderDepth_Deep, IndexerOption_OnlyUseIndexer, by_date, ARRAY_SIZE(by_date) },
    };
    struct query_options *impl;
    IIterator_HSTRING *iterator;
    boolean more = FALSE;
    HRESULT hr;

    if ((UINT32)query >= ARRAY_SIZE(queries)) return E_INVALIDARG;
    if (FAILED(hr = options_create( &impl ))) return hr;
    impl->depth = queries[query].depth;
    impl->indexer = queries[query].indexer;
    hr = options_set_sort( impl, queries[query].sort, queries[query].count );
    if (SUCCEEDED(hr) && file_types && SUCCEEDED(hr = IIterable_HSTRING_First( file_types, &iterator )))
    {
        HSTRING value;

        hr = IIterator_HSTRING_get_HasCurrent( iterator, &more );
        while (SUCCEEDED(hr) && more)
        {
            if (FAILED(hr = IIterator_HSTRING_get_Current( iterator, &value ))) break;
            hr = IVector_HSTRING_Append( impl->file_types, value );
            WindowsDeleteString( value );
            if (SUCCEEDED(hr)) hr = IIterator_HSTRING_MoveNext( iterator, &more );
        }
        IIterator_HSTRING_Release( iterator );
    }
    if (FAILED(hr))
    {
        IQueryOptions_Release( &impl->IQueryOptions_iface );
        return hr;
    }
    *out = &impl->IQueryOptions_iface;
    return S_OK;
}

HRESULT query_options_create_folder( CommonFolderQuery query, IQueryOptions **out )
{
    static const struct
    {
        const WCHAR *group;
        DateStackOption date_stack;
        const WCHAR *sort[2];
    }
    groups[] =
    {
        { L"System.ItemDate", DateStackOption_Year, { L"-System.ItemDate" } },
        { L"System.ItemDate", DateStackOption_Month, { L"-System.ItemDate" } },
        { L"System.Music.DisplayArtist", DateStackOption_None, { L"System.Music.DisplayArtist" } },
        { L"System.Music.AlbumTitle", DateStackOption_None, { L"System.Music.AlbumTitle", L"System.Music.DisplayArtist" } },
        { L"System.Music.AlbumArtist", DateStackOption_None, { L"System.Music.AlbumArtist" } },
        { L"System.Music.Composer", DateStackOption_None, { L"System.Music.Composer" } },
        { L"System.Music.Genre", DateStackOption_None, { L"System.Music.Genre" } },
        { L"System.Media.Year", DateStackOption_None, { L"-System.Media.Year" } },
        { L"System.Rating", DateStackOption_None, { L"-System.Rating" } },
        { L"System.Keywords", DateStackOption_None, { L"System.Keywords" } },
        { L"System.Author", DateStackOption_None, { L"System.Author" } },
        { L"System.ItemTypeText", DateStackOption_None, { L"System.ItemTypeText" } },
    };
    struct query_options *impl;
    UINT32 index;
    HRESULT hr;

    if (query != CommonFolderQuery_DefaultQuery &&
        ((UINT32)query < CommonFolderQuery_GroupByYear || (UINT32)query > CommonFolderQuery_GroupByType))
        return E_INVALIDARG;
    if (FAILED(hr = options_create( &impl ))) return hr;
    if (query != CommonFolderQuery_DefaultQuery)
    {
        index = query - CommonFolderQuery_GroupByYear;
        impl->depth = FolderDepth_Deep;
        impl->indexer = IndexerOption_OnlyUseIndexer;
        impl->date_stack = groups[index].date_stack;
        hr = WindowsCreateString( groups[index].group, wcslen( groups[index].group ), &impl->group_property );
        if (SUCCEEDED(hr)) hr = options_set_sort( impl, groups[index].sort, groups[index].sort[1] ? 2 : 1 );
    }
    if (FAILED(hr))
    {
        IQueryOptions_Release( &impl->IQueryOptions_iface );
        return hr;
    }
    *out = &impl->IQueryOptions_iface;
    return S_OK;
}

/* the properties a query can sort by without the indexer (Windows 11 gave E_INVALIDARG for System.FileName) */
enum sort_key { SORT_NAME, SORT_SIZE, SORT_MODIFIED, SORT_RANK, SORT_UNKNOWN };

static enum sort_key sort_key_of( HSTRING name )
{
    static const WCHAR *const names[] = { L"System.ItemNameDisplay", L"System.Size", L"System.DateModified",
                                          L"System.Search.Rank" };
    const WCHAR *text = WindowsGetStringRawBuffer( name, NULL );
    UINT32 i;

    for (i = 0; i < ARRAY_SIZE(names); i++) if (!wcsicmp( text, names[i] )) return i;
    return SORT_UNKNOWN;
}

static boolean options_supported( struct query_options *impl )
{
    boolean supported = TRUE;
    UINT32 i;

    if (impl->indexer == IndexerOption_OnlyUseIndexer || impl->indexer == IndexerOption_OnlyUseIndexerAndOptimizeForIndexedProperties)
        return FALSE;
    if (impl->date_stack != DateStackOption_None || WindowsGetStringLen( impl->group_property )) return FALSE;
    AcquireSRWLockShared( &impl->sort->lock );
    for (i = 0; i < impl->sort->list.size; i++)
        if (sort_key_of( impl->sort->list.entries[i].PropertyName ) == SORT_UNKNOWN) supported = FALSE;
    ReleaseSRWLockShared( &impl->sort->lock );
    return supported;
}

boolean query_options_supported( IQueryOptions *options )
{
    struct query_options *impl = query_options_from( options );
    return impl ? options_supported( impl ) : FALSE;
}

/* the factory of QueryOptions */

struct query_options_statics
{
    IActivationFactory IActivationFactory_iface;
    IQueryOptionsFactory IQueryOptionsFactory_iface;
    LONG ref;
};

static inline struct query_options_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct query_options_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct query_options_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IQueryOptionsFactory ))
        *out = &impl->IQueryOptionsFactory_iface;
    else
    {
        *out = NULL;
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return InterlockedIncrement( &impl_from_IActivationFactory( iface )->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return InterlockedDecrement( &impl_from_IActivationFactory( iface )->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct query_options *impl;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!instance) return E_POINTER;
    if (FAILED(hr = options_create( &impl ))) return hr;
    *instance = (IInspectable *)&impl->IQueryOptions_iface;
    return S_OK;
}

static const struct IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    /* IInspectable methods */
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    /* IActivationFactory methods */
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( options_factory, IQueryOptionsFactory, struct query_options_statics, IActivationFactory_iface )

static HRESULT WINAPI options_factory_CreateCommonFileQuery( IQueryOptionsFactory *iface, CommonFileQuery query,
                                                             IIterable_HSTRING *file_types, IQueryOptions **value )
{
    TRACE( "iface %p, query %d, file_types %p, value %p.\n", iface, query, file_types, value );

    if (!value) return E_POINTER;
    return query_options_create_file( query, file_types, value );
}

static HRESULT WINAPI options_factory_CreateCommonFolderQuery( IQueryOptionsFactory *iface, CommonFolderQuery query, IQueryOptions **value )
{
    TRACE( "iface %p, query %d, value %p.\n", iface, query, value );

    if (!value) return E_POINTER;
    return query_options_create_folder( query, value );
}

static const struct IQueryOptionsFactoryVtbl options_factory_vtbl =
{
    options_factory_QueryInterface,
    options_factory_AddRef,
    options_factory_Release,
    /* IInspectable methods */
    options_factory_GetIids,
    options_factory_GetRuntimeClassName,
    options_factory_GetTrustLevel,
    /* IQueryOptionsFactory methods */
    options_factory_CreateCommonFileQuery,
    options_factory_CreateCommonFolderQuery,
};

static struct query_options_statics query_options_statics =
{
    {&factory_vtbl},
    {&options_factory_vtbl},
    1,
};

IActivationFactory *query_options_factory = &query_options_statics.IActivationFactory_iface;

/* ---- running a query ------------------------------------------------------------------------------------------ */

struct entry
{
    WCHAR *path;
    const WCHAR *name;     /* in path */
    BOOL folder;
    ULONGLONG size;
    ULONGLONG modified;
};

struct entries
{
    struct entry *items;
    size_t count;
    size_t capacity;
};

/* what a query keeps, read from its options when it runs */
struct spec
{
    UINT32 kind;
    BOOL deep;
    WCHAR **types;         /* NULL: all files */
    UINT32 type_count;
    SortEntry *sort;
    UINT32 sort_count;
    WCHAR *user_filter;
    WCHAR *application_filter;
};

static void entries_free( struct entries *list )
{
    size_t i;

    for (i = 0; i < list->count; i++) free( list->items[i].path );
    free( list->items );
    memset( list, 0, sizeof(*list) );
}

static void spec_free( struct spec *spec )
{
    UINT32 i;

    for (i = 0; i < spec->type_count; i++) free( spec->types[i] );
    free( spec->types );
    for (i = 0; i < spec->sort_count; i++) WindowsDeleteString( spec->sort[i].PropertyName );
    free( spec->sort );
    free( spec->user_filter );
    free( spec->application_filter );
}

static WCHAR *hstring_dup( HSTRING value )
{
    UINT32 length;
    const WCHAR *text = WindowsGetStringRawBuffer( value, &length );
    WCHAR *copy;

    if (!(copy = malloc( (length + 1) * sizeof(WCHAR) ))) return NULL;
    memcpy( copy, text, length * sizeof(WCHAR) );
    copy[length] = 0;
    return copy;
}

static HRESULT spec_init( struct spec *spec, struct query_options *options, UINT32 kind )
{
    UINT32 size = 0, i;
    BOOL all = FALSE;
    HSTRING value;
    HRESULT hr;

    memset( spec, 0, sizeof(*spec) );
    spec->kind = kind;
    spec->deep = options->depth == FolderDepth_Deep;

    IVector_HSTRING_get_Size( options->file_types, &size );
    if (size && !(spec->types = calloc( size, sizeof(*spec->types) ))) return E_OUTOFMEMORY;
    for (i = 0; i < size; i++)
    {
        if (FAILED(hr = IVector_HSTRING_GetAt( options->file_types, i, &value ))) return hr;
        if (!wcscmp( WindowsGetStringRawBuffer( value, NULL ), L"*" )) all = TRUE;
        spec->types[spec->type_count] = hstring_dup( value );
        WindowsDeleteString( value );
        if (!spec->types[spec->type_count++]) return E_OUTOFMEMORY;
    }
    if (all)
    {
        for (i = 0; i < spec->type_count; i++) free( spec->types[i] );
        free( spec->types );
        spec->types = NULL;
        spec->type_count = 0;
    }

    AcquireSRWLockShared( &options->sort->lock );
    hr = S_OK;
    if (options->sort->list.size && !(spec->sort = calloc( options->sort->list.size, sizeof(*spec->sort) ))) hr = E_OUTOFMEMORY;
    for (i = 0; SUCCEEDED(hr) && i < options->sort->list.size; i++)
        if (SUCCEEDED(hr = sort_entries_copy_out( options->sort->list.entries + i, spec->sort + i ))) spec->sort_count++;
    ReleaseSRWLockShared( &options->sort->lock );
    if (FAILED(hr)) return hr;

    AcquireSRWLockShared( &options->lock );
    if (!(spec->user_filter = hstring_dup( options->user_filter )) ||
        !(spec->application_filter = hstring_dup( options->application_filter )))
        hr = E_OUTOFMEMORY;
    ReleaseSRWLockShared( &options->lock );
    return hr;
}

/* the name shown: without its extension for a file */
static int display_length( const struct entry *entry )
{
    const WCHAR *dot;

    if (entry->folder || !(dot = wcsrchr( entry->name, '.' )) || dot == entry->name) return wcslen( entry->name );
    return dot - entry->name;
}

static BOOL type_matches( const struct spec *spec, const struct entry *entry )
{
    const WCHAR *dot;
    UINT32 i;

    if (entry->folder || !spec->types) return TRUE;
    if (!(dot = wcsrchr( entry->name, '.' ))) return FALSE;
    for (i = 0; i < spec->type_count; i++) if (!wcsicmp( dot, spec->types[i] )) return TRUE;
    return FALSE;
}

/* each word of the filter starts a word of the name */
static BOOL user_filter_matches( const WCHAR *filter, const WCHAR *name )
{
    const WCHAR *word = filter, *p;
    size_t length;

    for (;;)
    {
        BOOL found = FALSE;

        while (*word && iswspace( *word )) word++;
        if (!*word) return TRUE;
        for (length = 0; word[length] && !iswspace( word[length] ); length++) ;
        for (p = name; *p; p++)
        {
            if (p != name && iswalnum( p[-1] )) continue;
            if (!wcsnicmp( p, word, length )) { found = TRUE; break; }
        }
        if (!found) return FALSE;
        word += length;
    }
}

/* conditions "System.FileName:~<\"text\"" (starts with), ~> (ends with), ~= or ~~ (contains), ~! (does not
 * contain), = or nothing (is), separated by spaces; conditions on other properties are not checked */
static BOOL application_filter_matches( const WCHAR *filter, const struct entry *entry )
{
    const WCHAR *p = filter;
    WCHAR value[MAX_PATH];

    while (*p)
    {
        const WCHAR *property = p, *colon;
        size_t property_length, length = 0, name_length;
        WCHAR op = '=';
        BOOL match;

        while (*p && iswspace( *p )) p++;
        if (!*p) break;
        property = p;
        while (*p && *p != ':' && !iswspace( *p )) p++;
        if (*p != ':')
        {
            FIXME( "condition %s not understood.\n", debugstr_wn( property, p - property ) );
            continue;
        }
        colon = p++;
        property_length = colon - property;
        if (p[0] == '~' && p[1]) { op = p[1]; p += 2; }
        else if (p[0] == '=') p++;
        if (*p == '"')
        {
            for (p++; *p && *p != '"'; p++) if (length < ARRAY_SIZE(value) - 1) value[length++] = *p;
            if (*p) p++;
        }
        else for (; *p && !iswspace( *p ); p++) if (length < ARRAY_SIZE(value) - 1) value[length++] = *p;
        value[length] = 0;

        if (!wcsnicmp( property, L"System.FileName", property_length ) && property_length == 15)
            name_length = wcslen( entry->name );
        else if (!wcsnicmp( property, L"System.ItemNameDisplay", property_length ) && property_length == 22)
            name_length = display_length( entry );
        else
        {
            FIXME( "property %s not supported, condition ignored.\n", debugstr_wn( property, property_length ) );
            continue;
        }

        switch (op)
        {
        case '<': match = name_length >= length && !wcsnicmp( entry->name, value, length ); break;
        case '>': match = name_length >= length && !wcsnicmp( entry->name + name_length - length, value, length ); break;
        case '=':
        case '~':
        case '!':
        {
            const WCHAR *s;
            match = FALSE;
            if (op == '=' && colon[1] != '~') { match = name_length == length && !wcsnicmp( entry->name, value, length ); break; }
            for (s = entry->name; s + length <= entry->name + name_length; s++)
                if (!wcsnicmp( s, value, length )) { match = TRUE; break; }
            if (op == '!') match = !match;
            break;
        }
        default:
            FIXME( "operator ~%c not supported.\n", op );
            match = TRUE;
        }
        if (!match) return FALSE;
    }
    return TRUE;
}

static HRESULT entries_add( struct entries *list, const WCHAR *folder, const WIN32_FIND_DATAW *data )
{
    struct entry *entry, *tmp;
    size_t length = wcslen( folder );

    if (list->count == list->capacity)
    {
        size_t capacity = list->capacity ? list->capacity * 2 : 32;
        if (!(tmp = realloc( list->items, capacity * sizeof(*tmp) ))) return E_OUTOFMEMORY;
        list->items = tmp;
        list->capacity = capacity;
    }
    entry = list->items + list->count;
    if (!(entry->path = malloc( (length + wcslen( data->cFileName ) + 2) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    memcpy( entry->path, folder, length * sizeof(WCHAR) );
    entry->path[length] = '\\';
    wcscpy( entry->path + length + 1, data->cFileName );
    entry->name = entry->path + length + 1;
    entry->folder = !!(data->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    entry->size = ((ULONGLONG)data->nFileSizeHigh << 32) | data->nFileSizeLow;
    entry->modified = ((ULONGLONG)data->ftLastWriteTime.dwHighDateTime << 32) | data->ftLastWriteTime.dwLowDateTime;
    list->count++;
    return S_OK;
}

static HRESULT list_folder( const struct spec *spec, const WCHAR *folder, struct entries *list )
{
    WIN32_FIND_DATAW data;
    WCHAR *pattern;
    HRESULT hr = S_OK;
    HANDLE find;

    if (!(pattern = malloc( (wcslen( folder ) + 3) * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    wcscpy( pattern, folder );
    wcscat( pattern, L"\\*" );
    find = FindFirstFileW( pattern, &data );
    free( pattern );
    if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32( GetLastError() );
    do
    {
        BOOL is_folder = !!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        size_t index = list->count;

        if (!wcscmp( data.cFileName, L"." ) || !wcscmp( data.cFileName, L".." )) continue;
        if (FAILED(hr = entries_add( list, folder, &data ))) break;
        if (is_folder && spec->deep && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            WCHAR *child = wcsdup( list->items[index].path );
            if (!child) { hr = E_OUTOFMEMORY; break; }
            hr = list_folder( spec, child, list );
            free( child );
            if (FAILED(hr)) break;
        }
    } while (FindNextFileW( find, &data ));
    FindClose( find );
    return hr;
}

static const struct spec *sort_spec; /* for compare_entries, under sort_lock */
static CRITICAL_SECTION sort_lock;
static CRITICAL_SECTION_DEBUG sort_lock_debug =
{
    0, 0, &sort_lock,
    { &sort_lock_debug.ProcessLocksList, &sort_lock_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": sort_lock") }
};
static CRITICAL_SECTION sort_lock = { &sort_lock_debug, -1, 0, 0, 0, 0 };

static int compare_names( const struct entry *a, const struct entry *b )
{
    int order = CompareStringEx( LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a->name, display_length( a ),
                                 b->name, display_length( b ), NULL, NULL, 0 ) - CSTR_EQUAL;
    if (!order) order = CompareStringEx( LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a->name, -1, b->name, -1,
                                         NULL, NULL, 0 ) - CSTR_EQUAL;
    return order;
}

static int __cdecl compare_entries( const void *first, const void *second )
{
    const struct entry *a = first, *b = second;
    int order = 0;
    UINT32 i;

    if (sort_spec->kind == KIND_ITEMS && a->folder != b->folder) return a->folder ? -1 : 1;
    for (i = 0; i < sort_spec->sort_count && !order; i++)
    {
        switch (sort_key_of( sort_spec->sort[i].PropertyName ))
        {
        case SORT_NAME: order = compare_names( a, b ); break;
        case SORT_SIZE: order = a->size < b->size ? -1 : a->size > b->size; break;
        case SORT_MODIFIED: order = a->modified < b->modified ? -1 : a->modified > b->modified; break;
        default: break; /* the search rank is the same for every item */
        }
        if (!sort_spec->sort[i].AscendingOrder) order = -order;
    }
    if (!order) order = compare_names( a, b );
    if (!order) order = wcsicmp( a->path, b->path );
    return order;
}

/* the items of the query, filtered and sorted */
static HRESULT run_query( const struct spec *spec, const WCHAR *folder, struct entries *out )
{
    struct entries all = {0};
    size_t i, kept = 0;
    HRESULT hr;

    memset( out, 0, sizeof(*out) );
    if (FAILED(hr = list_folder( spec, folder, &all )))
    {
        entries_free( &all );
        return hr;
    }
    for (i = 0; i < all.count; i++)
    {
        struct entry *entry = all.items + i;
        BOOL keep = spec->kind == KIND_ITEMS || (spec->kind == KIND_FILES) == !entry->folder;

        if (keep) keep = type_matches( spec, entry ) && user_filter_matches( spec->user_filter, entry->name ) &&
                         application_filter_matches( spec->application_filter, entry );
        if (keep) all.items[kept++] = *entry;
        else free( entry->path );
    }
    all.count = kept;

    EnterCriticalSection( &sort_lock );
    sort_spec = spec;
    qsort( all.items, all.count, sizeof(*all.items), compare_entries );
    LeaveCriticalSection( &sort_lock );
    *out = all;
    return S_OK;
}

/* ---- the query results -------------------------------------------------------------------------------------- */

struct handler
{
    EventRegistrationToken token;
    ITypedEventHandler_IStorageQueryResultBase_IInspectable *handler;
};

struct handlers
{
    struct handler *items;
    UINT32 count;
    UINT32 capacity;
};

struct query_result
{
    IStorageQueryResultBase IStorageQueryResultBase_iface;
    IStorageFileQueryResult IStorageFileQueryResult_iface;
    IStorageFolderQueryResult IStorageFolderQueryResult_iface;
    IStorageItemQueryResult IStorageItemQueryResult_iface;
    struct weak_reference_source weak_source;

    UINT32 kind;
    IStorageFolder *folder;
    WCHAR *path;
    SRWLOCK lock;                    /* options and handlers */
    struct query_options *options;
    struct handlers contents_changed;
    struct handlers options_changed;
    INT64 next_token;
    struct watcher *watcher;         /* while ContentsChanged has handlers */
};

/* watches the folder for ContentsChanged. It does not keep the result alive: as on Windows 11, a result released
 * while the event still has handlers raises it no more (and releases the handlers). The result's final Release and
 * the removal of the last handler clear the link; the thread takes a reference only while the result lives. */
struct watcher
{
    LONG ref;                        /* the result's link and the thread */
    SRWLOCK lock;                    /* stopped */
    IWeakReference *result;
    BOOL stopped;
    HANDLE change;
    HANDLE stop;
};

static const WCHAR *const result_classes[] =
{
    [KIND_ITEMS] = L"Windows.Storage.Search.StorageItemQueryResult",
    [KIND_FILES] = L"Windows.Storage.Search.StorageFileQueryResult",
    [KIND_FOLDERS] = L"Windows.Storage.Search.StorageFolderQueryResult",
};

static inline struct query_result *impl_from_IStorageQueryResultBase( IStorageQueryResultBase *iface )
{
    return CONTAINING_RECORD( iface, struct query_result, IStorageQueryResultBase_iface );
}

static IInspectable *result_default( struct query_result *impl )
{
    if (impl->kind == KIND_FILES) return (IInspectable *)&impl->IStorageFileQueryResult_iface;
    if (impl->kind == KIND_FOLDERS) return (IInspectable *)&impl->IStorageFolderQueryResult_iface;
    return (IInspectable *)&impl->IStorageItemQueryResult_iface;
}

static HRESULT WINAPI result_base_QueryInterface( IStorageQueryResultBase *iface, REFIID iid, void **out )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ))
        *out = result_default( impl );
    else if (IsEqualGUID( iid, &IID_IStorageQueryResultBase ))
        *out = &impl->IStorageQueryResultBase_iface;
    else if (impl->kind == KIND_FILES && IsEqualGUID( iid, &IID_IStorageFileQueryResult ))
        *out = &impl->IStorageFileQueryResult_iface;
    else if (impl->kind == KIND_FOLDERS && IsEqualGUID( iid, &IID_IStorageFolderQueryResult ))
        *out = &impl->IStorageFolderQueryResult_iface;
    else if (impl->kind == KIND_ITEMS && IsEqualGUID( iid, &IID_IStorageItemQueryResult ))
        *out = &impl->IStorageItemQueryResult_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_source.IWeakReferenceSource_iface;
    else
    {
        *out = NULL;
        WARN( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI result_base_AddRef( IStorageQueryResultBase *iface )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    ULONG ref = weak_reference_strong_add_ref( &impl->weak_source );
    TRACE( "iface %p, ref %lu.\n", iface, ref );
    return ref;
}

static void handlers_clear( struct handlers *list )
{
    UINT32 i;

    for (i = 0; i < list->count; i++) ITypedEventHandler_IStorageQueryResultBase_IInspectable_Release( list->items[i].handler );
    free( list->items );
    memset( list, 0, sizeof(*list) );
}

static void watcher_stop( struct query_result *impl );

static ULONG WINAPI result_base_Release( IStorageQueryResultBase *iface )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_source );

    TRACE( "iface %p, ref %lu.\n", iface, ref );

    if (!ref)
    {
        watcher_stop( impl );
        handlers_clear( &impl->contents_changed );
        handlers_clear( &impl->options_changed );
        IQueryOptions_Release( &impl->options->IQueryOptions_iface );
        IStorageFolder_Release( impl->folder );
        free( impl->path );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI result_base_GetIids( IStorageQueryResultBase *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI result_base_GetRuntimeClassName( IStorageQueryResultBase *iface, HSTRING *class_name )
{
    const WCHAR *name = result_classes[impl_from_IStorageQueryResultBase( iface )->kind];
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI result_base_GetTrustLevel( IStorageQueryResultBase *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

#define START_QUERY_CALL( create, call, operation )                                                \
    do                                                                                             \
    {                                                                                              \
        struct storage_call *call_ = (call);                                                       \
        HRESULT hr_;                                                                               \
        if (!call_) return E_OUTOFMEMORY;                                                          \
        hr_ = create( NULL, &call_->IUnknown_iface, storage_call_async, operation );               \
        IUnknown_Release( &call_->IUnknown_iface );                                                \
        return hr_;                                                                                \
    } while (0)

static inline struct query_result *result_from_call( struct storage_call *call )
{
    return impl_from_IStorageQueryResultBase( (IStorageQueryResultBase *)call->object );
}

/* the query as it is now */
static HRESULT result_run( struct query_result *impl, struct entries *out )
{
    struct spec spec;
    HRESULT hr;

    AcquireSRWLockShared( &impl->lock );
    if (!options_supported( impl->options )) hr = E_INVALIDARG;
    else hr = spec_init( &spec, impl->options, impl->kind );
    ReleaseSRWLockShared( &impl->lock );
    if (hr == E_INVALIDARG) return hr;
    if (SUCCEEDED(hr)) hr = run_query( &spec, impl->path, out );
    spec_free( &spec );
    return hr;
}

static HRESULT result_count_run( struct storage_call *call, PROPVARIANT *result )
{
    struct entries list;
    HRESULT hr;

    if (FAILED(hr = result_run( result_from_call( call ), &list ))) return hr;
    result->vt = VT_UI4;
    result->ulVal = list.count;
    entries_free( &list );
    return S_OK;
}

static HRESULT WINAPI result_base_GetItemCountAsync( IStorageQueryResultBase *iface, IAsyncOperation_UINT32 **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );

    if (!operation) return E_POINTER;
    START_QUERY_CALL( async_operation_uint32_create, storage_call_create( result_count_run, iface, NULL, NULL, 0 ), operation );
}

static HRESULT WINAPI result_base_get_Folder( IStorageQueryResultBase *iface, IStorageFolder **container )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );

    TRACE( "iface %p, container %p.\n", iface, container );

    if (!container) return E_POINTER;
    IStorageFolder_AddRef( (*container = impl->folder) );
    return S_OK;
}

static HRESULT handlers_add( struct query_result *impl, struct handlers *list,
                             ITypedEventHandler_IStorageQueryResultBase_IInspectable *handler, EventRegistrationToken *token )
{
    struct handler *tmp;

    if (list->count == list->capacity)
    {
        UINT32 capacity = list->capacity ? list->capacity * 2 : 4;
        if (!(tmp = realloc( list->items, capacity * sizeof(*tmp) ))) return E_OUTOFMEMORY;
        list->items = tmp;
        list->capacity = capacity;
    }
    token->value = ++impl->next_token;
    list->items[list->count].token = *token;
    ITypedEventHandler_IStorageQueryResultBase_IInspectable_AddRef( (list->items[list->count].handler = handler) );
    list->count++;
    return S_OK;
}

static ITypedEventHandler_IStorageQueryResultBase_IInspectable *handlers_remove( struct handlers *list, EventRegistrationToken token )
{
    ITypedEventHandler_IStorageQueryResultBase_IInspectable *handler;
    UINT32 i;

    for (i = 0; i < list->count; i++)
    {
        if (list->items[i].token.value != token.value) continue;
        handler = list->items[i].handler;
        memmove( list->items + i, list->items + i + 1, (--list->count - i) * sizeof(*list->items) );
        return handler;
    }
    return NULL;
}

/* calls the handlers of an event, outside the lock, from a copy of the list */
static void handlers_raise( struct query_result *impl, struct handlers *list )
{
    ITypedEventHandler_IStorageQueryResultBase_IInspectable **copy = NULL;
    UINT32 count, i;

    AcquireSRWLockShared( &impl->lock );
    if ((count = list->count) && (copy = malloc( count * sizeof(*copy) )))
        for (i = 0; i < count; i++)
            ITypedEventHandler_IStorageQueryResultBase_IInspectable_AddRef( (copy[i] = list->items[i].handler) );
    ReleaseSRWLockShared( &impl->lock );
    if (!copy) return;

    for (i = 0; i < count; i++)
    {
        ITypedEventHandler_IStorageQueryResultBase_IInspectable_Invoke( copy[i], &impl->IStorageQueryResultBase_iface, NULL );
        ITypedEventHandler_IStorageQueryResultBase_IInspectable_Release( copy[i] );
    }
    free( copy );
}

static void watcher_release( struct watcher *watcher )
{
    if (InterlockedDecrement( &watcher->ref )) return;
    IWeakReference_Release( watcher->result );
    FindCloseChangeNotification( watcher->change );
    CloseHandle( watcher->stop );
    free( watcher );
}

/* raises ContentsChanged once for changes coming within 100 ms of each other, until it is stopped */
static DWORD WINAPI watcher_thread( void *context )
{
    struct watcher *watcher = context;
    HANDLE handles[2] = { watcher->stop, watcher->change };
    IStorageQueryResultBase *base;
    struct query_result *result;
    BOOL changed = FALSE;

    SetThreadDescription( GetCurrentThread(), L"wine_storage_query_watcher" );
    for (;;)
    {
        DWORD ret = WaitForMultipleObjects( 2, handles, FALSE, changed ? 100 : INFINITE );

        if (ret == WAIT_OBJECT_0 + 1)
        {
            FindNextChangeNotification( watcher->change );
            changed = TRUE;
        }
        else if (ret == WAIT_TIMEOUT)
        {
            changed = FALSE;
            base = NULL;
            AcquireSRWLockExclusive( &watcher->lock );
            if (!watcher->stopped)
                IWeakReference_Resolve( watcher->result, &IID_IStorageQueryResultBase, (IInspectable **)&base );
            ReleaseSRWLockExclusive( &watcher->lock );
            if (!base) break;
            result = impl_from_IStorageQueryResultBase( base );
            TRACE( "folder %s changed.\n", debugstr_w( result->path ) );
            handlers_raise( result, &result->contents_changed );
            IStorageQueryResultBase_Release( base );
        }
        else break;
    }

    watcher_release( watcher );
    return 0;
}

/* called under the lock */
static void watcher_start( struct query_result *impl )
{
    struct watcher *watcher;
    BOOL deep = impl->options->depth == FolderDepth_Deep;
    HANDLE thread;

    if (impl->watcher || !(watcher = calloc( 1, sizeof(*watcher) ))) return;
    watcher->change = FindFirstChangeNotificationW( impl->path, deep, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                                    FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE );
    if (watcher->change == INVALID_HANDLE_VALUE)
    {
        WARN( "cannot watch %s, error %lu.\n", debugstr_w( impl->path ), GetLastError() );
        free( watcher );
        return;
    }
    InitializeSRWLock( &watcher->lock );
    watcher->ref = 2;
    if (!(watcher->stop = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        FindCloseChangeNotification( watcher->change );
        free( watcher );
        return;
    }
    IWeakReferenceSource_GetWeakReference( &impl->weak_source.IWeakReferenceSource_iface, &watcher->result );
    if (!(thread = CreateThread( NULL, 0, watcher_thread, watcher, 0, NULL )))
    {
        IWeakReference_Release( watcher->result );
        FindCloseChangeNotification( watcher->change );
        CloseHandle( watcher->stop );
        free( watcher );
        return;
    }
    CloseHandle( thread );
    impl->watcher = watcher;
}

/* called under the lock, or from the final Release; the thread ends on its own, also when a handler of the event
 * stops it */
static void watcher_stop( struct query_result *impl )
{
    struct watcher *watcher = impl->watcher;

    if (!watcher) return;
    impl->watcher = NULL;
    AcquireSRWLockExclusive( &watcher->lock );
    watcher->stopped = TRUE;
    ReleaseSRWLockExclusive( &watcher->lock );
    SetEvent( watcher->stop );
    watcher_release( watcher );
}

static HRESULT WINAPI result_base_add_ContentsChanged( IStorageQueryResultBase *iface,
        ITypedEventHandler_IStorageQueryResultBase_IInspectable *handler, EventRegistrationToken *token )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    HRESULT hr;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!handler || !token) return E_INVALIDARG;
    AcquireSRWLockExclusive( &impl->lock );
    if (SUCCEEDED(hr = handlers_add( impl, &impl->contents_changed, handler, token ))) watcher_start( impl );
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI result_base_remove_ContentsChanged( IStorageQueryResultBase *iface, EventRegistrationToken token )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    ITypedEventHandler_IStorageQueryResultBase_IInspectable *handler;

    TRACE( "iface %p, token %s.\n", iface, wine_dbgstr_longlong( token.value ) );

    AcquireSRWLockExclusive( &impl->lock );
    handler = handlers_remove( &impl->contents_changed, token );
    if (!impl->contents_changed.count) watcher_stop( impl );
    ReleaseSRWLockExclusive( &impl->lock );
    if (handler) ITypedEventHandler_IStorageQueryResultBase_IInspectable_Release( handler );
    return S_OK;
}

static HRESULT WINAPI result_base_add_OptionsChanged( IStorageQueryResultBase *iface,
        ITypedEventHandler_IStorageQueryResultBase_IInspectable *handler, EventRegistrationToken *token )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    HRESULT hr;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    if (!handler || !token) return E_INVALIDARG;
    AcquireSRWLockExclusive( &impl->lock );
    hr = handlers_add( impl, &impl->options_changed, handler, token );
    ReleaseSRWLockExclusive( &impl->lock );
    return hr;
}

static HRESULT WINAPI result_base_remove_OptionsChanged( IStorageQueryResultBase *iface, EventRegistrationToken token )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    ITypedEventHandler_IStorageQueryResultBase_IInspectable *handler;

    TRACE( "iface %p, token %s.\n", iface, wine_dbgstr_longlong( token.value ) );

    AcquireSRWLockExclusive( &impl->lock );
    handler = handlers_remove( &impl->options_changed, token );
    ReleaseSRWLockExclusive( &impl->lock );
    if (handler) ITypedEventHandler_IStorageQueryResultBase_IInspectable_Release( handler );
    return S_OK;
}

/* the value as text: a string, or a number written out */
static HRESULT value_text( IInspectable *value, HSTRING *text )
{
    IPropertyValue *property;
    PropertyType type;
    WCHAR buffer[32];
    HRESULT hr;

    *text = NULL;
    if (!value) return S_OK;
    if (FAILED(IInspectable_QueryInterface( value, &IID_IPropertyValue, (void **)&property ))) return S_OK;
    hr = IPropertyValue_get_Type( property, &type );
    if (SUCCEEDED(hr) && type == PropertyType_String) hr = IPropertyValue_GetString( property, text );
    else if (SUCCEEDED(hr))
    {
        INT64 number;
        DOUBLE real;

        buffer[0] = 0;
        if (SUCCEEDED(IPropertyValue_GetInt64( property, &number ))) swprintf( buffer, ARRAY_SIZE(buffer), L"%I64d", number );
        else if (SUCCEEDED(IPropertyValue_GetDouble( property, &real ))) swprintf( buffer, ARRAY_SIZE(buffer), L"%g", real );
        hr = WindowsCreateString( buffer, wcslen( buffer ), text );
    }
    IPropertyValue_Release( property );
    return hr;
}

/* the first item whose shown name is not before the value (a case-sensitive linguistic comparison, as Windows 11
 * did: "B" comes after "b" and before "C"), or UINT32_MAX */
static HRESULT result_find_run( struct storage_call *call, PROPVARIANT *result )
{
    struct entries list;
    size_t i;
    HRESULT hr;

    if (FAILED(hr = result_run( result_from_call( call ), &list ))) return hr;
    result->vt = VT_UI4;
    result->ulVal = UINT32_MAX;
    for (i = 0; i < list.count; i++)
    {
        if (CompareStringEx( LOCALE_NAME_USER_DEFAULT, 0, list.items[i].name, display_length( list.items + i ),
                             call->text, -1, NULL, NULL, 0 ) >= CSTR_EQUAL)
        {
            result->ulVal = i;
            break;
        }
    }
    entries_free( &list );
    return S_OK;
}

static HRESULT WINAPI result_base_FindStartIndexAsync( IStorageQueryResultBase *iface, IInspectable *value, IAsyncOperation_UINT32 **operation )
{
    HSTRING text;
    HRESULT hr;

    TRACE( "iface %p, value %p, operation %p.\n", iface, value, operation );

    if (!operation) return E_POINTER;
    if (FAILED(hr = value_text( value, &text ))) return hr;
    {
        struct storage_call *call = storage_call_create( result_find_run, iface, NULL, text, 0 );
        WindowsDeleteString( text );
        START_QUERY_CALL( async_operation_uint32_create, call, operation );
    }
}

static HRESULT WINAPI result_base_GetCurrentQueryOptions( IStorageQueryResultBase *iface, IQueryOptions **value )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    struct query_options *copy;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    hr = options_copy( impl->options, &copy );
    ReleaseSRWLockShared( &impl->lock );
    if (SUCCEEDED(hr)) *value = &copy->IQueryOptions_iface;
    return hr;
}

static HRESULT WINAPI result_base_ApplyNewQueryOptions( IStorageQueryResultBase *iface, IQueryOptions *options )
{
    struct query_result *impl = impl_from_IStorageQueryResultBase( iface );
    struct query_options *source = query_options_from( options ), *copy, *old;
    HRESULT hr;

    TRACE( "iface %p, options %p.\n", iface, options );

    if (!options) return E_POINTER;
    if (!source) return E_INVALIDARG;
    if (FAILED(hr = options_copy( source, &copy ))) return hr;
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->options;
    impl->options = copy;
    if (impl->watcher && (old->depth == FolderDepth_Deep) != (copy->depth == FolderDepth_Deep))
    {
        watcher_stop( impl );
        watcher_start( impl );
    }
    ReleaseSRWLockExclusive( &impl->lock );
    IQueryOptions_Release( &old->IQueryOptions_iface );
    handlers_raise( impl, &impl->options_changed );
    return S_OK;
}

static const struct IStorageQueryResultBaseVtbl result_base_vtbl =
{
    result_base_QueryInterface,
    result_base_AddRef,
    result_base_Release,
    /* IInspectable methods */
    result_base_GetIids,
    result_base_GetRuntimeClassName,
    result_base_GetTrustLevel,
    /* IStorageQueryResultBase methods */
    result_base_GetItemCountAsync,
    result_base_get_Folder,
    result_base_add_ContentsChanged,
    result_base_remove_ContentsChanged,
    result_base_add_OptionsChanged,
    result_base_remove_OptionsChanged,
    result_base_FindStartIndexAsync,
    result_base_GetCurrentQueryOptions,
    result_base_ApplyNewQueryOptions,
};

/* option: the first item, size: how many (UINT32_MAX for all) */
static HRESULT result_items_run( struct storage_call *call, PROPVARIANT *result )
{
    struct query_result *impl = result_from_call( call );
    UINT32 start = call->option, count = call->size, i;
    struct entries list;
    WCHAR **paths = NULL;
    BOOL *folders = NULL;
    IInspectable *view;
    HRESULT hr;

    if (FAILED(hr = result_run( impl, &list ))) return hr;
    if (start >= list.count) count = 0;
    else if (count > list.count - start) count = list.count - start;
    if (count && (!(paths = calloc( count, sizeof(*paths) )) || !(folders = calloc( count, sizeof(*folders) )))) hr = E_OUTOFMEMORY;
    for (i = 0; SUCCEEDED(hr) && i < count; i++)
    {
        paths[i] = list.items[start + i].path;
        folders[i] = list.items[start + i].folder;
    }
    if (SUCCEEDED(hr) && SUCCEEDED(hr = storage_items_view( paths, folders, count, impl->kind, (void **)&view )))
    {
        result->vt = VT_UNKNOWN;
        result->punkVal = (IUnknown *)view;
    }
    free( paths );
    free( folders );
    entries_free( &list );
    return hr;
}

static struct storage_call *result_items_call( struct query_result *impl, UINT32 start, UINT32 count )
{
    struct storage_call *call = storage_call_create( result_items_run, &impl->IStorageQueryResultBase_iface, NULL, NULL, start );
    if (call) call->size = count;
    return call;
}

DEFINE_IINSPECTABLE( file_result, IStorageFileQueryResult, struct query_result, IStorageQueryResultBase_iface )

static HRESULT WINAPI file_result_GetFilesAsync( IStorageFileQueryResult *iface, UINT32 start, UINT32 count,
                                                 IAsyncOperation_IVectorView_StorageFile **operation )
{
    TRACE( "iface %p, start %u, count %u, operation %p.\n", iface, start, count, operation );

    if (!operation) return E_POINTER;
    START_QUERY_CALL( async_operation_file_view_create, result_items_call( impl_from_IStorageFileQueryResult( iface ), start, count ), operation );
}

static HRESULT WINAPI file_result_GetFilesAsyncDefaultStartAndCount( IStorageFileQueryResult *iface,
                                                                     IAsyncOperation_IVectorView_StorageFile **operation )
{
    return file_result_GetFilesAsync( iface, 0, UINT32_MAX, operation );
}

static const struct IStorageFileQueryResultVtbl file_result_vtbl =
{
    file_result_QueryInterface,
    file_result_AddRef,
    file_result_Release,
    /* IInspectable methods */
    file_result_GetIids,
    file_result_GetRuntimeClassName,
    file_result_GetTrustLevel,
    /* IStorageFileQueryResult methods */
    file_result_GetFilesAsync,
    file_result_GetFilesAsyncDefaultStartAndCount,
};

DEFINE_IINSPECTABLE( folder_result, IStorageFolderQueryResult, struct query_result, IStorageQueryResultBase_iface )

static HRESULT WINAPI folder_result_GetFoldersAsync( IStorageFolderQueryResult *iface, UINT32 start, UINT32 count,
                                                     IAsyncOperation_IVectorView_StorageFolder **operation )
{
    TRACE( "iface %p, start %u, count %u, operation %p.\n", iface, start, count, operation );

    if (!operation) return E_POINTER;
    START_QUERY_CALL( async_operation_folder_view_create, result_items_call( impl_from_IStorageFolderQueryResult( iface ), start, count ), operation );
}

static HRESULT WINAPI folder_result_GetFoldersAsyncDefaultStartAndCount( IStorageFolderQueryResult *iface,
                                                                         IAsyncOperation_IVectorView_StorageFolder **operation )
{
    return folder_result_GetFoldersAsync( iface, 0, UINT32_MAX, operation );
}

static const struct IStorageFolderQueryResultVtbl folder_result_vtbl =
{
    folder_result_QueryInterface,
    folder_result_AddRef,
    folder_result_Release,
    /* IInspectable methods */
    folder_result_GetIids,
    folder_result_GetRuntimeClassName,
    folder_result_GetTrustLevel,
    /* IStorageFolderQueryResult methods */
    folder_result_GetFoldersAsync,
    folder_result_GetFoldersAsyncDefaultStartAndCount,
};

DEFINE_IINSPECTABLE( item_result, IStorageItemQueryResult, struct query_result, IStorageQueryResultBase_iface )

static HRESULT WINAPI item_result_GetItemsAsync( IStorageItemQueryResult *iface, UINT32 start, UINT32 count,
                                                 IAsyncOperation_IVectorView_IStorageItem **operation )
{
    TRACE( "iface %p, start %u, count %u, operation %p.\n", iface, start, count, operation );

    if (!operation) return E_POINTER;
    START_QUERY_CALL( async_operation_item_view_create, result_items_call( impl_from_IStorageItemQueryResult( iface ), start, count ), operation );
}

static HRESULT WINAPI item_result_GetItemsAsyncDefaultStartAndCount( IStorageItemQueryResult *iface,
                                                                     IAsyncOperation_IVectorView_IStorageItem **operation )
{
    return item_result_GetItemsAsync( iface, 0, UINT32_MAX, operation );
}

static const struct IStorageItemQueryResultVtbl item_result_vtbl =
{
    item_result_QueryInterface,
    item_result_AddRef,
    item_result_Release,
    /* IInspectable methods */
    item_result_GetIids,
    item_result_GetRuntimeClassName,
    item_result_GetTrustLevel,
    /* IStorageItemQueryResult methods */
    item_result_GetItemsAsync,
    item_result_GetItemsAsyncDefaultStartAndCount,
};

/* a query of a folder: options NULL for the default ones of the kind (a shallow query sorted by name) */
HRESULT query_result_create( IStorageFolder *folder, IQueryOptions *options, UINT32 kind, void **out )
{
    struct query_options *source = NULL, *copy;
    struct query_result *impl;
    IStorageItem *item;
    HSTRING path;
    HRESULT hr;

    if (options && !(source = query_options_from( options ))) return E_INVALIDARG;
    if (FAILED(hr = source ? options_copy( source, &copy ) : options_create( &copy ))) return hr;

    if (FAILED(hr = IStorageFolder_QueryInterface( folder, &IID_IStorageItem, (void **)&item )))
    {
        IQueryOptions_Release( &copy->IQueryOptions_iface );
        return hr;
    }
    hr = IStorageItem_get_Path( item, &path );
    IStorageItem_Release( item );
    if (FAILED(hr) || !(impl = calloc( 1, sizeof(*impl) )))
    {
        if (SUCCEEDED(hr)) WindowsDeleteString( path );
        IQueryOptions_Release( &copy->IQueryOptions_iface );
        return FAILED(hr) ? hr : E_OUTOFMEMORY;
    }
    impl->IStorageQueryResultBase_iface.lpVtbl = &result_base_vtbl;
    impl->IStorageFileQueryResult_iface.lpVtbl = &file_result_vtbl;
    impl->IStorageFolderQueryResult_iface.lpVtbl = &folder_result_vtbl;
    impl->IStorageItemQueryResult_iface.lpVtbl = &item_result_vtbl;
    impl->kind = kind;
    if (FAILED(hr = weak_reference_source_init( &impl->weak_source, (IUnknown *)result_default( impl ) )))
    {
        WindowsDeleteString( path );
        IQueryOptions_Release( &copy->IQueryOptions_iface );
        free( impl );
        return hr;
    }
    InitializeSRWLock( &impl->lock );
    impl->options = copy;
    IStorageFolder_AddRef( (impl->folder = folder) );
    impl->path = hstring_dup( path );
    WindowsDeleteString( path );
    if (!impl->path)
    {
        IStorageQueryResultBase_Release( &impl->IStorageQueryResultBase_iface );
        return E_OUTOFMEMORY;
    }
    *out = result_default( impl );
    TRACE( "created %s %p for %s.\n", debugstr_w( result_classes[kind] ), *out, debugstr_w( impl->path ) );
    return S_OK;
}

/* there is no indexer */
static HRESULT indexed_state_run( struct storage_call *call, PROPVARIANT *result )
{
    result->vt = VT_UI4;
    result->ulVal = IndexedState_NotIndexed;
    return S_OK;
}

HRESULT query_indexed_state_async( IAsyncOperation_IndexedState **operation )
{
    if (!operation) return E_POINTER;
    START_QUERY_CALL( async_operation_indexed_state_create, storage_call_create( indexed_state_run, NULL, NULL, NULL, 0 ), operation );
}
