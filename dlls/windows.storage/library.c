/* WinRT Windows.Storage.StorageLibrary: a library has the one known folder of the user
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

#define WIDL_using_Windows_System
#include "private.h"
#include "appmodel.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

static LONG next_token;

static const struct vector_iids folder_iids =
{
    .iterable = &IID_IIterable_StorageFolder,
    .iterator = &IID_IIterator_StorageFolder,
    .vector = &IID_IVector_StorageFolder,
    .view = &IID_IVectorView_StorageFolder,
};

struct folders
{
    IObservableVector_StorageFolder IObservableVector_StorageFolder_iface;
    IVector_StorageFolder IVector_StorageFolder_iface;
    IIterable_StorageFolder IIterable_StorageFolder_iface;
    LONG ref;

    IVector_IInspectable *inner;
};

static inline struct folders *impl_from_IObservableVector_StorageFolder( IObservableVector_StorageFolder *iface )
{
    return CONTAINING_RECORD( iface, struct folders, IObservableVector_StorageFolder_iface );
}

static HRESULT WINAPI folders_QueryInterface( IObservableVector_StorageFolder *iface, REFIID iid, void **out )
{
    struct folders *impl = impl_from_IObservableVector_StorageFolder( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IObservableVector_StorageFolder ))
        *out = &impl->IObservableVector_StorageFolder_iface;
    else if (IsEqualGUID( iid, &IID_IVector_StorageFolder ))
        *out = &impl->IVector_StorageFolder_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_StorageFolder ))
        *out = &impl->IIterable_StorageFolder_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI folders_AddRef( IObservableVector_StorageFolder *iface )
{
    return InterlockedIncrement( &impl_from_IObservableVector_StorageFolder( iface )->ref );
}

static ULONG WINAPI folders_Release( IObservableVector_StorageFolder *iface )
{
    struct folders *impl = impl_from_IObservableVector_StorageFolder( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVector_IInspectable_Release( impl->inner );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI folders_GetIids( IObservableVector_StorageFolder *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI folders_GetRuntimeClassName( IObservableVector_StorageFolder *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IObservableVector`1<Windows.Storage.StorageFolder>";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI folders_GetTrustLevel( IObservableVector_StorageFolder *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI folders_add_VectorChanged( IObservableVector_StorageFolder *iface, IVectorChangedEventHandler_StorageFolder *handler,
                                                 EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p: never raised, as nothing changes a library yet.\n", iface, handler, token );
    if (!handler) return E_INVALIDARG;
    token->value = InterlockedIncrement( &next_token );
    return S_OK;
}

static HRESULT WINAPI folders_remove_VectorChanged( IObservableVector_StorageFolder *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return S_OK;
}

static const IObservableVector_StorageFolderVtbl folders_vtbl =
{
    folders_QueryInterface,
    folders_AddRef,
    folders_Release,
    folders_GetIids,
    folders_GetRuntimeClassName,
    folders_GetTrustLevel,
    folders_add_VectorChanged,
    folders_remove_VectorChanged,
};

DEFINE_IINSPECTABLE( vector, IVector_StorageFolder, struct folders, IObservableVector_StorageFolder_iface )

static HRESULT WINAPI vector_GetAt( IVector_StorageFolder *iface, UINT32 index, IStorageFolder **value )
{
    struct folders *impl = impl_from_IVector_StorageFolder( iface );
    return IVector_IInspectable_GetAt( impl->inner, index, (IInspectable **)value );
}

static HRESULT WINAPI vector_get_Size( IVector_StorageFolder *iface, UINT32 *value )
{
    struct folders *impl = impl_from_IVector_StorageFolder( iface );
    return IVector_IInspectable_get_Size( impl->inner, value );
}

static HRESULT WINAPI vector_GetView( IVector_StorageFolder *iface, IVectorView_StorageFolder **value )
{
    struct folders *impl = impl_from_IVector_StorageFolder( iface );
    return IVector_IInspectable_GetView( impl->inner, (IVectorView_IInspectable **)value );
}

static HRESULT WINAPI vector_IndexOf( IVector_StorageFolder *iface, IStorageFolder *element, UINT32 *index, BOOLEAN *found )
{
    struct folders *impl = impl_from_IVector_StorageFolder( iface );
    return IVector_IInspectable_IndexOf( impl->inner, (IInspectable *)element, index, found );
}

static HRESULT WINAPI vector_SetAt( IVector_StorageFolder *iface, UINT32 index, IStorageFolder *value )
{
    FIXME( "iface %p: a library cannot be changed yet.\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_InsertAt( IVector_StorageFolder *iface, UINT32 index, IStorageFolder *value )
{
    FIXME( "iface %p: a library cannot be changed yet.\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_RemoveAt( IVector_StorageFolder *iface, UINT32 index )
{
    FIXME( "iface %p: a library cannot be changed yet.\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_Append( IVector_StorageFolder *iface, IStorageFolder *value )
{
    FIXME( "iface %p: a library cannot be changed yet.\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_RemoveAtEnd( IVector_StorageFolder *iface )
{
    FIXME( "iface %p: a library cannot be changed yet.\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_Clear( IVector_StorageFolder *iface )
{
    FIXME( "iface %p: a library cannot be changed yet.\n", iface );
    return E_NOTIMPL;
}

static HRESULT WINAPI vector_GetMany( IVector_StorageFolder *iface, UINT32 start_index, UINT32 items_size, IStorageFolder **items, UINT32 *value )
{
    struct folders *impl = impl_from_IVector_StorageFolder( iface );
    return IVector_IInspectable_GetMany( impl->inner, start_index, items_size, (IInspectable **)items, value );
}

static HRESULT WINAPI vector_ReplaceAll( IVector_StorageFolder *iface, UINT32 count, IStorageFolder **items )
{
    FIXME( "iface %p: a library cannot be changed yet.\n", iface );
    return E_NOTIMPL;
}

static const IVector_StorageFolderVtbl vector_vtbl =
{
    vector_QueryInterface,
    vector_AddRef,
    vector_Release,
    vector_GetIids,
    vector_GetRuntimeClassName,
    vector_GetTrustLevel,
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

DEFINE_IINSPECTABLE( iterable, IIterable_StorageFolder, struct folders, IObservableVector_StorageFolder_iface )

static HRESULT WINAPI iterable_First( IIterable_StorageFolder *iface, IIterator_StorageFolder **value )
{
    struct folders *impl = impl_from_IIterable_StorageFolder( iface );
    IIterable_StorageFolder *inner;
    HRESULT hr;

    if (FAILED(hr = IVector_IInspectable_QueryInterface( impl->inner, &IID_IIterable_StorageFolder, (void **)&inner ))) return hr;
    hr = IIterable_StorageFolder_First( inner, value );
    IIterable_StorageFolder_Release( inner );
    return hr;
}

static const IIterable_StorageFolderVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    iterable_First,
};

static HRESULT folders_create( IStorageFolder *folder, IObservableVector_StorageFolder **out )
{
    struct folders *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IObservableVector_StorageFolder_iface.lpVtbl = &folders_vtbl;
    impl->IVector_StorageFolder_iface.lpVtbl = &vector_vtbl;
    impl->IIterable_StorageFolder_iface.lpVtbl = &iterable_vtbl;
    impl->ref = 1;
    if (FAILED(hr = vector_inspectable_create( &folder_iids, &impl->inner )))
    {
        free( impl );
        return hr;
    }
    if (FAILED(hr = IVector_IInspectable_Append( impl->inner, (IInspectable *)folder )))
    {
        IObservableVector_StorageFolder_Release( &impl->IObservableVector_StorageFolder_iface );
        return hr;
    }
    *out = &impl->IObservableVector_StorageFolder_iface;
    return S_OK;
}

/* The change tracker of a library, for a program in a package. What happened to the files while the program did not run is not recorded, so it is told
 * that the tracking was lost, which makes it read its folders anew, until it has done that. Changes while it runs are not seen yet. */
struct library_state
{
    LONG read;
};
static struct library_state library_states[KnownLibraryId_Documents + 1];

struct change
{
    IStorageLibraryChange IStorageLibraryChange_iface;
    LONG ref;
};

static inline struct change *impl_from_IStorageLibraryChange( IStorageLibraryChange *iface )
{
    return CONTAINING_RECORD( iface, struct change, IStorageLibraryChange_iface );
}

static HRESULT WINAPI change_QueryInterface( IStorageLibraryChange *iface, REFIID iid, void **out )
{
    struct change *impl = impl_from_IStorageLibraryChange( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStorageLibraryChange ))
        *out = &impl->IStorageLibraryChange_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI change_AddRef( IStorageLibraryChange *iface )
{
    return InterlockedIncrement( &impl_from_IStorageLibraryChange( iface )->ref );
}

static ULONG WINAPI change_Release( IStorageLibraryChange *iface )
{
    struct change *impl = impl_from_IStorageLibraryChange( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI change_GetIids( IStorageLibraryChange *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI change_GetRuntimeClassName( IStorageLibraryChange *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.StorageLibraryChange";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI change_GetTrustLevel( IStorageLibraryChange *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI change_get_ChangeType( IStorageLibraryChange *iface, StorageLibraryChangeType *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = StorageLibraryChangeType_ChangeTrackingLost;
    return S_OK;
}

static HRESULT WINAPI change_get_Path( IStorageLibraryChange *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI change_get_PreviousPath( IStorageLibraryChange *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    *value = NULL;
    return S_OK;
}

static HRESULT WINAPI change_IsOfType( IStorageLibraryChange *iface, StorageItemTypes type, boolean *value )
{
    TRACE( "iface %p, type %d, value %p.\n", iface, type, value );
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI change_GetStorageItemAsync( IStorageLibraryChange *iface, IAsyncOperation_IStorageItem **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static const IStorageLibraryChangeVtbl change_vtbl =
{
    change_QueryInterface,
    change_AddRef,
    change_Release,
    change_GetIids,
    change_GetRuntimeClassName,
    change_GetTrustLevel,
    change_get_ChangeType,
    change_get_Path,
    change_get_PreviousPath,
    change_IsOfType,
    change_GetStorageItemAsync,
};

static const struct vector_iids change_iids =
{
    .iterable = &IID_IIterable_StorageLibraryChange,
    .iterator = &IID_IIterator_StorageLibraryChange,
    .vector = &IID_IVectorView_StorageLibraryChange, /* only its view is given out */
    .view = &IID_IVectorView_StorageLibraryChange,
};

/* option: whether the tracking was lost */
static HRESULT changes_run( struct storage_call *call, PROPVARIANT *result )
{
    IVectorView_IInspectable *view;
    IVector_IInspectable *vector;
    struct change *impl;
    HRESULT hr;

    if (FAILED(hr = vector_inspectable_create( &change_iids, &vector ))) return hr;
    if (call->option)
    {
        if (!(impl = calloc( 1, sizeof(*impl) ))) hr = E_OUTOFMEMORY;
        else
        {
            impl->IStorageLibraryChange_iface.lpVtbl = &change_vtbl;
            impl->ref = 1;
            hr = IVector_IInspectable_Append( vector, (IInspectable *)&impl->IStorageLibraryChange_iface );
            IStorageLibraryChange_Release( &impl->IStorageLibraryChange_iface );
        }
    }
    else
    {
        static LONG once;
        if (!InterlockedExchange( &once, TRUE )) FIXME( "changes of the files are not tracked.\n" );
    }
    if (SUCCEEDED(hr) && SUCCEEDED(hr = IVector_IInspectable_GetView( vector, &view )))
    {
        result->vt = VT_UNKNOWN;
        result->punkVal = (IUnknown *)view;
    }
    IVector_IInspectable_Release( vector );
    return hr;
}

static HRESULT accept_run( struct storage_call *call, PROPVARIANT *result )
{
    return S_OK;
}

struct reader
{
    IStorageLibraryChangeReader IStorageLibraryChangeReader_iface;
    IStorageLibraryChangeReader2 IStorageLibraryChangeReader2_iface;
    LONG ref;

    struct library_state *state;
};

static inline struct reader *impl_from_IStorageLibraryChangeReader( IStorageLibraryChangeReader *iface )
{
    return CONTAINING_RECORD( iface, struct reader, IStorageLibraryChangeReader_iface );
}

static HRESULT WINAPI reader_QueryInterface( IStorageLibraryChangeReader *iface, REFIID iid, void **out )
{
    struct reader *impl = impl_from_IStorageLibraryChangeReader( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStorageLibraryChangeReader ))
        *out = &impl->IStorageLibraryChangeReader_iface;
    else if (IsEqualGUID( iid, &IID_IStorageLibraryChangeReader2 ))
        *out = &impl->IStorageLibraryChangeReader2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI reader_AddRef( IStorageLibraryChangeReader *iface )
{
    return InterlockedIncrement( &impl_from_IStorageLibraryChangeReader( iface )->ref );
}

static ULONG WINAPI reader_Release( IStorageLibraryChangeReader *iface )
{
    struct reader *impl = impl_from_IStorageLibraryChangeReader( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI reader_GetIids( IStorageLibraryChangeReader *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI reader_GetRuntimeClassName( IStorageLibraryChangeReader *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.StorageLibraryChangeReader";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI reader_GetTrustLevel( IStorageLibraryChangeReader *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI reader_ReadBatchAsync( IStorageLibraryChangeReader *iface, IAsyncOperation_IVectorView_StorageLibraryChange **value )
{
    struct reader *impl = impl_from_IStorageLibraryChangeReader( iface );
    struct storage_call *call;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!(call = storage_call_create( changes_run, NULL, NULL, NULL, !impl->state->read ))) return E_OUTOFMEMORY;
    hr = async_operation_change_view_create( NULL, &call->IUnknown_iface, storage_call_async, value );
    IUnknown_Release( &call->IUnknown_iface );
    return hr;
}

static HRESULT WINAPI reader_AcceptChangesAsync( IStorageLibraryChangeReader *iface, IAsyncAction **value )
{
    struct reader *impl = impl_from_IStorageLibraryChangeReader( iface );
    struct storage_call *call;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    InterlockedExchange( &impl->state->read, TRUE );
    if (!(call = storage_call_create( accept_run, NULL, NULL, NULL, 0 ))) return E_OUTOFMEMORY;
    hr = async_action_create( NULL, &call->IUnknown_iface, storage_call_async, value );
    IUnknown_Release( &call->IUnknown_iface );
    return hr;
}

static const IStorageLibraryChangeReaderVtbl reader_vtbl =
{
    reader_QueryInterface,
    reader_AddRef,
    reader_Release,
    reader_GetIids,
    reader_GetRuntimeClassName,
    reader_GetTrustLevel,
    reader_ReadBatchAsync,
    reader_AcceptChangesAsync,
};

DEFINE_IINSPECTABLE( reader2, IStorageLibraryChangeReader2, struct reader, IStorageLibraryChangeReader_iface )

static HRESULT WINAPI reader2_GetLastChangeId( IStorageLibraryChangeReader2 *iface, UINT64 *value )
{
    struct reader *impl = impl_from_IStorageLibraryChangeReader2( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    /* StorageLibraryLastChangeId.Unknown while the changes are lost; 0 on Windows for a tracker that has seen none */
    *value = impl->state->read ? 0 : ~(UINT64)0;
    return S_OK;
}

static const IStorageLibraryChangeReader2Vtbl reader2_vtbl =
{
    reader2_QueryInterface,
    reader2_AddRef,
    reader2_Release,
    reader2_GetIids,
    reader2_GetRuntimeClassName,
    reader2_GetTrustLevel,
    reader2_GetLastChangeId,
};

struct tracker
{
    IStorageLibraryChangeTracker IStorageLibraryChangeTracker_iface;
    IStorageLibraryChangeTracker2 IStorageLibraryChangeTracker2_iface;
    LONG ref;

    struct library_state *state;
};

static HRESULT reader_create( struct tracker *tracker, IStorageLibraryChangeReader **out )
{
    struct reader *impl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IStorageLibraryChangeReader_iface.lpVtbl = &reader_vtbl;
    impl->IStorageLibraryChangeReader2_iface.lpVtbl = &reader2_vtbl;
    impl->ref = 1;
    impl->state = tracker->state;
    *out = &impl->IStorageLibraryChangeReader_iface;
    return S_OK;
}

static inline struct tracker *impl_from_IStorageLibraryChangeTracker( IStorageLibraryChangeTracker *iface )
{
    return CONTAINING_RECORD( iface, struct tracker, IStorageLibraryChangeTracker_iface );
}

static HRESULT WINAPI tracker_QueryInterface( IStorageLibraryChangeTracker *iface, REFIID iid, void **out )
{
    struct tracker *impl = impl_from_IStorageLibraryChangeTracker( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStorageLibraryChangeTracker ))
        *out = &impl->IStorageLibraryChangeTracker_iface;
    else if (IsEqualGUID( iid, &IID_IStorageLibraryChangeTracker2 ))
        *out = &impl->IStorageLibraryChangeTracker2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI tracker_AddRef( IStorageLibraryChangeTracker *iface )
{
    return InterlockedIncrement( &impl_from_IStorageLibraryChangeTracker( iface )->ref );
}

static ULONG WINAPI tracker_Release( IStorageLibraryChangeTracker *iface )
{
    struct tracker *impl = impl_from_IStorageLibraryChangeTracker( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI tracker_GetIids( IStorageLibraryChangeTracker *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI tracker_GetRuntimeClassName( IStorageLibraryChangeTracker *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.StorageLibraryChangeTracker";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI tracker_GetTrustLevel( IStorageLibraryChangeTracker *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI tracker_GetChangeReader( IStorageLibraryChangeTracker *iface, IStorageLibraryChangeReader **value )
{
    struct tracker *impl = impl_from_IStorageLibraryChangeTracker( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    return reader_create( impl, value );
}

static HRESULT WINAPI tracker_Enable( IStorageLibraryChangeTracker *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static HRESULT WINAPI tracker_Reset( IStorageLibraryChangeTracker *iface )
{
    struct tracker *impl = impl_from_IStorageLibraryChangeTracker( iface );

    TRACE( "iface %p.\n", iface );
    /* the program has read its folders anew now */
    InterlockedExchange( &impl->state->read, TRUE );
    return S_OK;
}

static const IStorageLibraryChangeTrackerVtbl tracker_vtbl =
{
    tracker_QueryInterface,
    tracker_AddRef,
    tracker_Release,
    tracker_GetIids,
    tracker_GetRuntimeClassName,
    tracker_GetTrustLevel,
    tracker_GetChangeReader,
    tracker_Enable,
    tracker_Reset,
};

DEFINE_IINSPECTABLE( tracker2, IStorageLibraryChangeTracker2, struct tracker, IStorageLibraryChangeTracker_iface )

static HRESULT WINAPI tracker2_Enable( IStorageLibraryChangeTracker2 *iface, IStorageLibraryChangeTrackerOptions *options )
{
    TRACE( "iface %p, options %p.\n", iface, options );
    return S_OK;
}

static HRESULT WINAPI tracker2_Disable( IStorageLibraryChangeTracker2 *iface )
{
    TRACE( "iface %p.\n", iface );
    return S_OK;
}

static const IStorageLibraryChangeTracker2Vtbl tracker2_vtbl =
{
    tracker2_QueryInterface,
    tracker2_AddRef,
    tracker2_Release,
    tracker2_GetIids,
    tracker2_GetRuntimeClassName,
    tracker2_GetTrustLevel,
    tracker2_Enable,
    tracker2_Disable,
};

static HRESULT tracker_create( KnownLibraryId id, IStorageLibraryChangeTracker **out )
{
    struct tracker *impl;

    *out = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IStorageLibraryChangeTracker_iface.lpVtbl = &tracker_vtbl;
    impl->IStorageLibraryChangeTracker2_iface.lpVtbl = &tracker2_vtbl;
    impl->ref = 1;
    impl->state = &library_states[id];
    *out = &impl->IStorageLibraryChangeTracker_iface;
    return S_OK;
}

struct library
{
    IStorageLibrary IStorageLibrary_iface;
    IStorageLibrary2 IStorageLibrary2_iface;
    IStorageLibrary3 IStorageLibrary3_iface;
    LONG ref;

    IObservableVector_StorageFolder *folders;
    IStorageFolder *save_folder;
    KnownLibraryId id;
};

static HRESULT suggestions_run( struct storage_call *call, PROPVARIANT *result )
{
    result->vt = VT_BOOL;
    result->boolVal = VARIANT_FALSE;
    return S_OK;
}

static inline struct library *impl_from_IStorageLibrary( IStorageLibrary *iface )
{
    return CONTAINING_RECORD( iface, struct library, IStorageLibrary_iface );
}

static HRESULT WINAPI library_QueryInterface( IStorageLibrary *iface, REFIID iid, void **out )
{
    struct library *impl = impl_from_IStorageLibrary( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IStorageLibrary ))
        *out = &impl->IStorageLibrary_iface;
    else if (IsEqualGUID( iid, &IID_IStorageLibrary2 ))
        *out = &impl->IStorageLibrary2_iface;
    else if (IsEqualGUID( iid, &IID_IStorageLibrary3 ))
        *out = &impl->IStorageLibrary3_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI library_AddRef( IStorageLibrary *iface )
{
    return InterlockedIncrement( &impl_from_IStorageLibrary( iface )->ref );
}

static ULONG WINAPI library_Release( IStorageLibrary *iface )
{
    struct library *impl = impl_from_IStorageLibrary( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->folders) IObservableVector_StorageFolder_Release( impl->folders );
        if (impl->save_folder) IStorageFolder_Release( impl->save_folder );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI library_GetIids( IStorageLibrary *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI library_GetRuntimeClassName( IStorageLibrary *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.StorageLibrary";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI library_GetTrustLevel( IStorageLibrary *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI library_RequestAddFolderAsync( IStorageLibrary *iface, IAsyncOperation_StorageFolder **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI library_RequestRemoveFolderAsync( IStorageLibrary *iface, IStorageFolder *folder, IAsyncOperation_boolean **value )
{
    FIXME( "iface %p, folder %p, value %p stub!\n", iface, folder, value );
    *value = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI library_get_Folders( IStorageLibrary *iface, IObservableVector_StorageFolder **value )
{
    struct library *impl = impl_from_IStorageLibrary( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IObservableVector_StorageFolder_AddRef( (*value = impl->folders) );
    return S_OK;
}

static HRESULT WINAPI library_get_SaveFolder( IStorageLibrary *iface, IStorageFolder **value )
{
    struct library *impl = impl_from_IStorageLibrary( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    IStorageFolder_AddRef( (*value = impl->save_folder) );
    return S_OK;
}

static HRESULT WINAPI library_add_DefinitionChanged( IStorageLibrary *iface,
                                                     ITypedEventHandler_StorageLibrary_IInspectable *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    /* nothing changes a library yet, so it is never raised */
    if (!handler) return E_INVALIDARG;
    token->value = InterlockedIncrement( &next_token );
    return S_OK;
}

static HRESULT WINAPI library_remove_DefinitionChanged( IStorageLibrary *iface, EventRegistrationToken event_cookie )
{
    TRACE( "iface %p, event_cookie %#I64x.\n", iface, event_cookie.value );
    return S_OK;
}

static const IStorageLibraryVtbl library_vtbl =
{
    library_QueryInterface,
    library_AddRef,
    library_Release,
    library_GetIids,
    library_GetRuntimeClassName,
    library_GetTrustLevel,
    library_RequestAddFolderAsync,
    library_RequestRemoveFolderAsync,
    library_get_Folders,
    library_get_SaveFolder,
    library_add_DefinitionChanged,
    library_remove_DefinitionChanged,
};

DEFINE_IINSPECTABLE( library2, IStorageLibrary2, struct library, IStorageLibrary_iface )

static HRESULT WINAPI library2_get_ChangeTracker( IStorageLibrary2 *iface, IStorageLibraryChangeTracker **value )
{
    struct library *impl = impl_from_IStorageLibrary2( iface );
    UINT32 length = 0;

    TRACE( "iface %p, value %p.\n", iface, value );
    /* as on Windows only for a program in a package */
    if (GetCurrentPackageFullName( &length, NULL ) != APPMODEL_ERROR_NO_PACKAGE) return tracker_create( impl->id, value );
    *value = NULL;
    return S_OK;
}

static const IStorageLibrary2Vtbl library2_vtbl =
{
    library2_QueryInterface,
    library2_AddRef,
    library2_Release,
    library2_GetIids,
    library2_GetRuntimeClassName,
    library2_GetTrustLevel,
    library2_get_ChangeTracker,
};

DEFINE_IINSPECTABLE( library3, IStorageLibrary3, struct library, IStorageLibrary_iface )

static HRESULT WINAPI library3_AreFolderSuggestionsAvailableAsync( IStorageLibrary3 *iface, IAsyncOperation_boolean **value )
{
    struct storage_call *call;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!(call = storage_call_create( suggestions_run, NULL, NULL, NULL, 0 ))) return E_OUTOFMEMORY;
    hr = async_operation_boolean_create( NULL, &call->IUnknown_iface, storage_call_async, value );
    IUnknown_Release( &call->IUnknown_iface );
    return hr;
}

static const IStorageLibrary3Vtbl library3_vtbl =
{
    library3_QueryInterface,
    library3_AddRef,
    library3_Release,
    library3_GetIids,
    library3_GetRuntimeClassName,
    library3_GetTrustLevel,
    library3_AreFolderSuggestionsAvailableAsync,
};

static HRESULT library_run( struct storage_call *call, PROPVARIANT *result )
{
    struct library *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IStorageLibrary_iface.lpVtbl = &library_vtbl;
    impl->IStorageLibrary2_iface.lpVtbl = &library2_vtbl;
    impl->IStorageLibrary3_iface.lpVtbl = &library3_vtbl;
    impl->ref = 1;
    impl->id = call->option;
    if (FAILED(hr = known_library_folder( call->option, &impl->save_folder )) || FAILED(hr = folders_create( impl->save_folder, &impl->folders )))
    {
        IStorageLibrary_Release( &impl->IStorageLibrary_iface );
        return hr;
    }
    result->vt = VT_UNKNOWN;
    result->punkVal = (IUnknown *)&impl->IStorageLibrary_iface;
    return S_OK;
}

/* a new object every time */
static HRESULT get_library_async( KnownLibraryId id, IAsyncOperation_StorageLibrary **operation )
{
    struct storage_call *call;
    HRESULT hr;

    *operation = NULL;
    if ((UINT32)id > KnownLibraryId_Documents) return E_INVALIDARG; /* not measured */
    if (!(call = storage_call_create( library_run, NULL, NULL, NULL, id ))) return E_OUTOFMEMORY;
    hr = async_operation_storage_library_create( NULL, &call->IUnknown_iface, storage_call_async, operation );
    IUnknown_Release( &call->IUnknown_iface );
    return hr;
}

struct statics
{
    IActivationFactory IActivationFactory_iface;
    IStorageLibraryStatics IStorageLibraryStatics_iface;
    IStorageLibraryStatics2 IStorageLibraryStatics2_iface;
};

static inline struct statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IStorageLibraryStatics ))
        *out = &impl->IStorageLibraryStatics_iface;
    else if (IsEqualGUID( iid, &IID_IStorageLibraryStatics2 ))
        *out = &impl->IStorageLibraryStatics2_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return 2;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Storage.StorageLibrary";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p: only by its static methods.\n", iface, instance );
    *instance = NULL;
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_GetIids,
    factory_GetRuntimeClassName,
    factory_GetTrustLevel,
    factory_ActivateInstance,
};

DEFINE_IINSPECTABLE( statics, IStorageLibraryStatics, struct statics, IActivationFactory_iface )

static HRESULT WINAPI statics_GetLibraryAsync( IStorageLibraryStatics *iface,
                                               KnownLibraryId library_id, IAsyncOperation_StorageLibrary **value )
{
    TRACE( "iface %p, library_id %d, value %p.\n", iface, library_id, value );
    return get_library_async( library_id, value );
}

static const IStorageLibraryStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_GetLibraryAsync,
};

DEFINE_IINSPECTABLE( statics2, IStorageLibraryStatics2, struct statics, IActivationFactory_iface )

static HRESULT WINAPI statics2_GetLibraryForUserAsync( IStorageLibraryStatics2 *iface,
                                                       IUser *user, KnownLibraryId library_id, IAsyncOperation_StorageLibrary **value )
{
    TRACE( "iface %p, user %p, library_id %d, value %p.\n", iface, user, library_id, value );
    /* there is only the user of the process */
    return get_library_async( library_id, value );
}

static const IStorageLibraryStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    statics2_GetLibraryForUserAsync,
};

static struct statics storage_library_statics =
{
    { &factory_vtbl },
    { &statics_vtbl },
    { &statics2_vtbl },
};
IActivationFactory *storage_library_factory = &storage_library_statics.IActivationFactory_iface;
