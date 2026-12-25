/* WinRT Windows.Media.Playback.MediaPlaybackList Implementation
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

#define _CRT_RAND_S
#include <stdlib.h>

#include "private.h"
#include "mferror.h"
#include "weakref.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(mediaplayer);

/*
 * A list of items for a MediaPlayer. Nothing plays it yet, and it says so: as on Windows 11 for a list that no player has, there is no
 * current item, and moving to one is MF_E_INVALIDREQUEST. The events about the current item, about opened and failed items are
 * accepted and never raised.
 */

/* the items, in the order of the list and in the shuffled one; the object of MediaPlaybackList.Items */
struct playback_items
{
    IObservableVector_MediaPlaybackItem IObservableVector_MediaPlaybackItem_iface;
    IVector_MediaPlaybackItem IVector_MediaPlaybackItem_iface;
    IIterable_MediaPlaybackItem IIterable_MediaPlaybackItem_iface;
    LONG ref;

    CRITICAL_SECTION cs;
    IMediaPlaybackItem **items;     /* with a reference each */
    IMediaPlaybackItem **shuffled;  /* the same ones */
    IMediaPlaybackItem *starting;   /* one of them, or NULL for the first in the order that is played */
    UINT32 count, capacity;
    UINT32 changes;                 /* views and iterators of an earlier state are invalid */

    struct changed_handler
    {
        IVectorChangedEventHandler_MediaPlaybackItem *handler;
        INT64 token;
    } *handlers;
    UINT32 handler_count;
    INT64 next_token;

    IMediaPlaybackList *list;       /* whose items they are, without a reference; NULL when it is gone */
    IWeakReference *player;         /* that plays the list */
    IMediaPlaybackItem *current;    /* what it plays; only compared, except when it is one of the items */
    UINT32 current_index;           /* where it was last */
};

static UINT32 find_item( IMediaPlaybackItem **items, UINT32 count, IMediaPlaybackItem *item )
{
    UINT32 i;
    for (i = 0; i < count && items[i] != item; i++) ;
    return i;
}

static struct playback_items *impl_from_IObservableVector_MediaPlaybackItem( IObservableVector_MediaPlaybackItem *iface )
{
    return CONTAINING_RECORD( iface, struct playback_items, IObservableVector_MediaPlaybackItem_iface );
}

/* ---- the arguments of VectorChanged ---- */

struct changed_args
{
    IVectorChangedEventArgs IVectorChangedEventArgs_iface;
    CollectionChange change;
    UINT32 index;
    LONG ref;
};

static struct changed_args *impl_from_IVectorChangedEventArgs( IVectorChangedEventArgs *iface )
{
    return CONTAINING_RECORD( iface, struct changed_args, IVectorChangedEventArgs_iface );
}

static HRESULT WINAPI changed_args_QueryInterface( IVectorChangedEventArgs *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorChangedEventArgs ))
    {
        IVectorChangedEventArgs_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI changed_args_AddRef( IVectorChangedEventArgs *iface )
{
    return InterlockedIncrement( &impl_from_IVectorChangedEventArgs( iface )->ref );
}

static ULONG WINAPI changed_args_Release( IVectorChangedEventArgs *iface )
{
    struct changed_args *impl = impl_from_IVectorChangedEventArgs( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI changed_args_GetIids( IVectorChangedEventArgs *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI changed_args_GetRuntimeClassName( IVectorChangedEventArgs *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IVectorChangedEventArgs";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI changed_args_GetTrustLevel( IVectorChangedEventArgs *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI changed_args_get_CollectionChange( IVectorChangedEventArgs *iface, CollectionChange *value )
{
    *value = impl_from_IVectorChangedEventArgs( iface )->change;
    return S_OK;
}

static HRESULT WINAPI changed_args_get_Index( IVectorChangedEventArgs *iface, unsigned int *value )
{
    *value = impl_from_IVectorChangedEventArgs( iface )->index;
    return S_OK;
}

static const IVectorChangedEventArgsVtbl changed_args_vtbl =
{
    changed_args_QueryInterface,
    changed_args_AddRef,
    changed_args_Release,
    changed_args_GetIids,
    changed_args_GetRuntimeClassName,
    changed_args_GetTrustLevel,
    changed_args_get_CollectionChange,
    changed_args_get_Index,
};

/* tells the handlers of a change; the caller has left the critical section */
/* the player goes on with another item if its own is gone, and perhaps with a new one if it had none left */
static void tell_player( struct playback_items *impl )
{
    IWeakReference *reference;
    IMediaPlaybackList *list;
    IMediaPlayer *player;
    UINT32 index;

    EnterCriticalSection( &impl->cs );
    /* others may have come or gone before it; if it is gone itself, the next one is at its place now */
    if (impl->current && (index = find_item( impl->items, impl->count, impl->current )) < impl->count) impl->current_index = index;
    if ((reference = impl->player)) IWeakReference_AddRef( reference );
    list = impl->list;
    LeaveCriticalSection( &impl->cs );
    if (!reference) return;
    if (list && SUCCEEDED(resolve_player( reference, &player )))
    {
        media_player_list_changed( player, list );
        IMediaPlayer_Release( player );
    }
    IWeakReference_Release( reference );
}

static void items_changed( struct playback_items *impl, CollectionChange change, UINT32 index )
{
    IVectorChangedEventHandler_MediaPlaybackItem **handlers;
    struct changed_args *args;
    UINT32 i, count;

    tell_player( impl );

    EnterCriticalSection( &impl->cs );
    if ((count = impl->handler_count) && (handlers = malloc( count * sizeof(*handlers) )))
    {
        for (i = 0; i < count; i++)
        {
            handlers[i] = impl->handlers[i].handler;
            IVectorChangedEventHandler_MediaPlaybackItem_AddRef( handlers[i] );
        }
    }
    else count = 0;
    LeaveCriticalSection( &impl->cs );
    if (!count) return;

    if ((args = calloc( 1, sizeof(*args) )))
    {
        args->IVectorChangedEventArgs_iface.lpVtbl = &changed_args_vtbl;
        args->change = change;
        args->index = index;
        args->ref = 1;
        for (i = 0; i < count; i++)
            IVectorChangedEventHandler_MediaPlaybackItem_Invoke( handlers[i], &impl->IObservableVector_MediaPlaybackItem_iface,
                                                                 &args->IVectorChangedEventArgs_iface );
        IVectorChangedEventArgs_Release( &args->IVectorChangedEventArgs_iface );
    }
    for (i = 0; i < count; i++) IVectorChangedEventHandler_MediaPlaybackItem_Release( handlers[i] );
    free( handlers );
}

/* ---- a view: the items of a moment. That of the list becomes invalid with the next change. ---- */

struct playback_view
{
    IVectorView_MediaPlaybackItem IVectorView_MediaPlaybackItem_iface;
    IIterable_MediaPlaybackItem IIterable_MediaPlaybackItem_iface;
    struct playback_items *owner;   /* NULL for a view that does not become invalid */
    UINT32 changes;
    UINT32 count;
    LONG ref;
    IMediaPlaybackItem *items[1];
};

static struct playback_view *impl_from_IVectorView_MediaPlaybackItem( IVectorView_MediaPlaybackItem *iface )
{
    return CONTAINING_RECORD( iface, struct playback_view, IVectorView_MediaPlaybackItem_iface );
}

static BOOL view_is_valid( const struct playback_view *impl )
{
    return !impl->owner || ReadNoFence( (LONG *)&impl->owner->changes ) == impl->changes;
}

static HRESULT WINAPI view_QueryInterface( IVectorView_MediaPlaybackItem *iface, REFIID iid, void **out )
{
    struct playback_view *impl = impl_from_IVectorView_MediaPlaybackItem( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IVectorView_MediaPlaybackItem ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IIterable_MediaPlaybackItem ))
        *out = &impl->IIterable_MediaPlaybackItem_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IVectorView_MediaPlaybackItem_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI view_AddRef( IVectorView_MediaPlaybackItem *iface )
{
    return InterlockedIncrement( &impl_from_IVectorView_MediaPlaybackItem( iface )->ref );
}

static ULONG WINAPI view_Release( IVectorView_MediaPlaybackItem *iface )
{
    struct playback_view *impl = impl_from_IVectorView_MediaPlaybackItem( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) IMediaPlaybackItem_Release( impl->items[i] );
        if (impl->owner) IObservableVector_MediaPlaybackItem_Release( &impl->owner->IObservableVector_MediaPlaybackItem_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI view_GetIids( IVectorView_MediaPlaybackItem *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI view_GetRuntimeClassName( IVectorView_MediaPlaybackItem *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IVectorView`1<Windows.Media.Playback.MediaPlaybackItem>";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI view_GetTrustLevel( IVectorView_MediaPlaybackItem *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view_GetAt( IVectorView_MediaPlaybackItem *iface, UINT32 index, IMediaPlaybackItem **value )
{
    struct playback_view *impl = impl_from_IVectorView_MediaPlaybackItem( iface );

    *value = NULL;
    if (!view_is_valid( impl )) return E_CHANGED_STATE;
    if (index >= impl->count) return E_BOUNDS;
    IMediaPlaybackItem_AddRef( (*value = impl->items[index]) );
    return S_OK;
}

static HRESULT WINAPI view_get_Size( IVectorView_MediaPlaybackItem *iface, UINT32 *value )
{
    struct playback_view *impl = impl_from_IVectorView_MediaPlaybackItem( iface );

    *value = 0;
    if (!view_is_valid( impl )) return E_CHANGED_STATE;
    *value = impl->count;
    return S_OK;
}

static HRESULT WINAPI view_IndexOf( IVectorView_MediaPlaybackItem *iface, IMediaPlaybackItem *element, UINT32 *index, BOOLEAN *found )
{
    struct playback_view *impl = impl_from_IVectorView_MediaPlaybackItem( iface );
    UINT32 i;

    *index = 0;
    *found = FALSE;
    if (!view_is_valid( impl )) return E_CHANGED_STATE;
    for (i = 0; i < impl->count && impl->items[i] != element; i++) ;
    if ((*found = i < impl->count)) *index = i;
    return S_OK;
}

static HRESULT WINAPI view_GetMany( IVectorView_MediaPlaybackItem *iface, UINT32 start_index, UINT32 items_size, IMediaPlaybackItem **items, UINT32 *count )
{
    struct playback_view *impl = impl_from_IVectorView_MediaPlaybackItem( iface );
    UINT32 i;

    *count = 0;
    if (!view_is_valid( impl )) return E_CHANGED_STATE;
    if (start_index > impl->count) return E_BOUNDS;
    for (i = 0; i < items_size && start_index + i < impl->count; i++) IMediaPlaybackItem_AddRef( (items[i] = impl->items[start_index + i]) );
    *count = i;
    return S_OK;
}

static const IVectorView_MediaPlaybackItemVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    view_GetAt,
    view_get_Size,
    view_IndexOf,
    view_GetMany,
};

struct playback_iterator
{
    IIterator_MediaPlaybackItem IIterator_MediaPlaybackItem_iface;
    IVectorView_MediaPlaybackItem *view;
    UINT32 index;
    LONG ref;
};

static struct playback_iterator *impl_from_IIterator_MediaPlaybackItem( IIterator_MediaPlaybackItem *iface )
{
    return CONTAINING_RECORD( iface, struct playback_iterator, IIterator_MediaPlaybackItem_iface );
}

static HRESULT WINAPI iterator_QueryInterface( IIterator_MediaPlaybackItem *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IIterator_MediaPlaybackItem ))
    {
        IIterator_MediaPlaybackItem_AddRef( iface );
        *out = iface;
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_MediaPlaybackItem *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_MediaPlaybackItem( iface )->ref );
}

static ULONG WINAPI iterator_Release( IIterator_MediaPlaybackItem *iface )
{
    struct playback_iterator *impl = impl_from_IIterator_MediaPlaybackItem( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_MediaPlaybackItem_Release( impl->view );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iterator_GetIids( IIterator_MediaPlaybackItem *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_MediaPlaybackItem *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IIterator`1<Windows.Media.Playback.MediaPlaybackItem>";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_MediaPlaybackItem *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_MediaPlaybackItem *iface, IMediaPlaybackItem **value )
{
    struct playback_iterator *impl = impl_from_IIterator_MediaPlaybackItem( iface );
    return IVectorView_MediaPlaybackItem_GetAt( impl->view, impl->index, value );
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_MediaPlaybackItem *iface, boolean *value )
{
    struct playback_iterator *impl = impl_from_IIterator_MediaPlaybackItem( iface );
    UINT32 count;
    HRESULT hr = IVectorView_MediaPlaybackItem_get_Size( impl->view, &count );
    *value = SUCCEEDED(hr) && impl->index < count;
    return hr;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_MediaPlaybackItem *iface, boolean *value )
{
    struct playback_iterator *impl = impl_from_IIterator_MediaPlaybackItem( iface );
    HRESULT hr = iterator_get_HasCurrent( iface, value );
    if (FAILED(hr) || !*value) return hr;
    impl->index++;
    return iterator_get_HasCurrent( iface, value );
}

static HRESULT WINAPI iterator_GetMany( IIterator_MediaPlaybackItem *iface, UINT32 items_size, IMediaPlaybackItem **items, UINT32 *count )
{
    struct playback_iterator *impl = impl_from_IIterator_MediaPlaybackItem( iface );
    HRESULT hr = IVectorView_MediaPlaybackItem_GetMany( impl->view, impl->index, items_size, items, count );
    if (SUCCEEDED(hr)) impl->index += *count;
    return hr;
}

static const IIterator_MediaPlaybackItemVtbl iterator_vtbl =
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

DEFINE_IINSPECTABLE_( view_iterable, IIterable_MediaPlaybackItem, struct playback_view, view_from_IIterable, IIterable_MediaPlaybackItem_iface,
                     &impl->IVectorView_MediaPlaybackItem_iface )

static HRESULT WINAPI view_iterable_First( IIterable_MediaPlaybackItem *iface, IIterator_MediaPlaybackItem **value )
{
    struct playback_view *impl = view_from_IIterable( iface );
    struct playback_iterator *iterator;

    *value = NULL;
    if (!(iterator = calloc( 1, sizeof(*iterator) ))) return E_OUTOFMEMORY;
    iterator->IIterator_MediaPlaybackItem_iface.lpVtbl = &iterator_vtbl;
    IVectorView_MediaPlaybackItem_AddRef( (iterator->view = &impl->IVectorView_MediaPlaybackItem_iface) );
    iterator->ref = 1;
    *value = &iterator->IIterator_MediaPlaybackItem_iface;
    return S_OK;
}

static const IIterable_MediaPlaybackItemVtbl view_iterable_vtbl =
{
    view_iterable_QueryInterface,
    view_iterable_AddRef,
    view_iterable_Release,
    view_iterable_GetIids,
    view_iterable_GetRuntimeClassName,
    view_iterable_GetTrustLevel,
    view_iterable_First,
};

/* the items in the order of the list, or shuffled; the caller has the critical section */
static HRESULT view_create( struct playback_items *items, BOOL shuffled, IVectorView_MediaPlaybackItem **out )
{
    struct playback_view *impl;
    UINT32 i;

    *out = NULL;
    if (!(impl = calloc( 1, offsetof( struct playback_view, items[items->count + 1] ) ))) return E_OUTOFMEMORY;
    impl->IVectorView_MediaPlaybackItem_iface.lpVtbl = &view_vtbl;
    impl->IIterable_MediaPlaybackItem_iface.lpVtbl = &view_iterable_vtbl;
    impl->ref = 1;
    impl->count = items->count;
    impl->changes = items->changes;
    for (i = 0; i < items->count; i++) IMediaPlaybackItem_AddRef( (impl->items[i] = shuffled ? items->shuffled[i] : items->items[i]) );
    if (!shuffled) IObservableVector_MediaPlaybackItem_AddRef( &(impl->owner = items)->IObservableVector_MediaPlaybackItem_iface );
    *out = &impl->IVectorView_MediaPlaybackItem_iface;
    return S_OK;
}

/* ---- the items ---- */

static HRESULT WINAPI items_QueryInterface( IObservableVector_MediaPlaybackItem *iface, REFIID iid, void **out )
{
    struct playback_items *impl = impl_from_IObservableVector_MediaPlaybackItem( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IObservableVector_MediaPlaybackItem ))
        *out = iface;
    else if (IsEqualGUID( iid, &IID_IVector_MediaPlaybackItem ))
        *out = &impl->IVector_MediaPlaybackItem_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_MediaPlaybackItem ))
        *out = &impl->IIterable_MediaPlaybackItem_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IObservableVector_MediaPlaybackItem_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI items_AddRef( IObservableVector_MediaPlaybackItem *iface )
{
    return InterlockedIncrement( &impl_from_IObservableVector_MediaPlaybackItem( iface )->ref );
}

static ULONG WINAPI items_Release( IObservableVector_MediaPlaybackItem *iface )
{
    struct playback_items *impl = impl_from_IObservableVector_MediaPlaybackItem( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) IMediaPlaybackItem_Release( impl->items[i] );
        for (i = 0; i < impl->handler_count; i++) IVectorChangedEventHandler_MediaPlaybackItem_Release( impl->handlers[i].handler );
        free( impl->handlers );
        free( impl->items );
        free( impl->shuffled );
        impl->cs.DebugInfo->Spare[0] = 0;
        DeleteCriticalSection( &impl->cs );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI items_GetIids( IObservableVector_MediaPlaybackItem *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI items_GetRuntimeClassName( IObservableVector_MediaPlaybackItem *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Foundation.Collections.IObservableVector`1<Windows.Media.Playback.MediaPlaybackItem>";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI items_GetTrustLevel( IObservableVector_MediaPlaybackItem *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI items_add_VectorChanged( IObservableVector_MediaPlaybackItem *iface, IVectorChangedEventHandler_MediaPlaybackItem *handler,
                                               EventRegistrationToken *token )
{
    struct playback_items *impl = impl_from_IObservableVector_MediaPlaybackItem( iface );
    struct changed_handler *handlers;
    HRESULT hr = E_OUTOFMEMORY;

    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );

    token->value = 0;
    if (!handler) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    if ((handlers = realloc( impl->handlers, (impl->handler_count + 1) * sizeof(*handlers) )))
    {
        impl->handlers = handlers;
        IVectorChangedEventHandler_MediaPlaybackItem_AddRef( (handlers[impl->handler_count].handler = handler) );
        token->value = handlers[impl->handler_count++].token = ++impl->next_token;
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI items_remove_VectorChanged( IObservableVector_MediaPlaybackItem *iface, EventRegistrationToken token )
{
    struct playback_items *impl = impl_from_IObservableVector_MediaPlaybackItem( iface );
    IVectorChangedEventHandler_MediaPlaybackItem *handler = NULL;
    UINT32 i;

    TRACE( "iface %p, token %#I64x.\n", iface, token.value );

    EnterCriticalSection( &impl->cs );
    for (i = 0; i < impl->handler_count && impl->handlers[i].token != token.value; i++) ;
    if (i < impl->handler_count)
    {
        handler = impl->handlers[i].handler;
        memmove( &impl->handlers[i], &impl->handlers[i + 1], (--impl->handler_count - i) * sizeof(*impl->handlers) );
    }
    LeaveCriticalSection( &impl->cs );
    if (handler) IVectorChangedEventHandler_MediaPlaybackItem_Release( handler );
    return S_OK;
}

static const IObservableVector_MediaPlaybackItemVtbl items_vtbl =
{
    items_QueryInterface,
    items_AddRef,
    items_Release,
    items_GetIids,
    items_GetRuntimeClassName,
    items_GetTrustLevel,
    items_add_VectorChanged,
    items_remove_VectorChanged,
};

DEFINE_IINSPECTABLE_( vector, IVector_MediaPlaybackItem, struct playback_items, items_from_IVector, IVector_MediaPlaybackItem_iface,
                     &impl->IObservableVector_MediaPlaybackItem_iface )

/* the functions below are called in the critical section; the index is checked */
static HRESULT insert_item( struct playback_items *impl, UINT32 index, IMediaPlaybackItem *item )
{
    unsigned int random = 0;

    /* on Windows adding null ends the program */
    if (!item) return E_INVALIDARG;
    if (find_item( impl->items, impl->count, item ) < impl->count) return MF_E_INVALIDREQUEST;
    if (impl->count == impl->capacity)
    {
        UINT32 capacity = max( 16, impl->capacity * 2 );
        IMediaPlaybackItem **items;

        if (!(items = realloc( impl->items, capacity * sizeof(*items) ))) return E_OUTOFMEMORY;
        impl->items = items;
        if (!(items = realloc( impl->shuffled, capacity * sizeof(*items) ))) return E_OUTOFMEMORY;
        impl->shuffled = items;
        impl->capacity = capacity;
    }
    memmove( impl->items + index + 1, impl->items + index, (impl->count - index) * sizeof(*impl->items) );
    IMediaPlaybackItem_AddRef( (impl->items[index] = item) );

    rand_s( &random );
    random %= impl->count + 1;
    memmove( impl->shuffled + random + 1, impl->shuffled + random, (impl->count - random) * sizeof(*impl->shuffled) );
    impl->shuffled[random] = item;
    impl->count++;
    impl->changes++;
    return S_OK;
}

/* the item is the caller's then */
static IMediaPlaybackItem *remove_item( struct playback_items *impl, UINT32 index )
{
    IMediaPlaybackItem *item = impl->items[index];
    UINT32 i = find_item( impl->shuffled, impl->count, item );

    memmove( impl->shuffled + i, impl->shuffled + i + 1, (impl->count - i - 1) * sizeof(*impl->shuffled) );
    memmove( impl->items + index, impl->items + index + 1, (impl->count - index - 1) * sizeof(*impl->items) );
    if (impl->starting == item) impl->starting = NULL;
    impl->count--;
    impl->changes++;
    return item;
}

static HRESULT WINAPI vector_GetAt( IVector_MediaPlaybackItem *iface, UINT32 index, IMediaPlaybackItem **value )
{
    struct playback_items *impl = items_from_IVector( iface );
    HRESULT hr = E_BOUNDS;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    *value = NULL;
    EnterCriticalSection( &impl->cs );
    if (index < impl->count)
    {
        IMediaPlaybackItem_AddRef( (*value = impl->items[index]) );
        hr = S_OK;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI vector_get_Size( IVector_MediaPlaybackItem *iface, UINT32 *value )
{
    *value = items_from_IVector( iface )->count;
    return S_OK;
}

static HRESULT WINAPI vector_GetView( IVector_MediaPlaybackItem *iface, IVectorView_MediaPlaybackItem **value )
{
    struct playback_items *impl = items_from_IVector( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    hr = view_create( impl, FALSE, value );
    LeaveCriticalSection( &impl->cs );
    return hr;
}

static HRESULT WINAPI vector_IndexOf( IVector_MediaPlaybackItem *iface, IMediaPlaybackItem *element, UINT32 *index, BOOLEAN *found )
{
    struct playback_items *impl = items_from_IVector( iface );
    UINT32 i;

    TRACE( "iface %p, element %p, index %p, found %p.\n", iface, element, index, found );

    EnterCriticalSection( &impl->cs );
    i = find_item( impl->items, impl->count, element );
    *found = i < impl->count;
    *index = *found ? i : 0;
    LeaveCriticalSection( &impl->cs );
    return S_OK;
}

static HRESULT WINAPI vector_SetAt( IVector_MediaPlaybackItem *iface, UINT32 index, IMediaPlaybackItem *value )
{
    struct playback_items *impl = items_from_IVector( iface );
    IMediaPlaybackItem *old = NULL;
    HRESULT hr = S_OK;
    UINT32 i;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    if (!value) return E_INVALIDARG;
    EnterCriticalSection( &impl->cs );
    if (index >= impl->count) hr = E_BOUNDS;
    else if ((i = find_item( impl->items, impl->count, value )) < impl->count && i != index) hr = MF_E_INVALIDREQUEST;
    else
    {
        old = impl->items[index];
        impl->shuffled[find_item( impl->shuffled, impl->count, old )] = value;
        IMediaPlaybackItem_AddRef( (impl->items[index] = value) );
        if (impl->starting == old && old != value) impl->starting = NULL;
        impl->changes++;
    }
    LeaveCriticalSection( &impl->cs );
    if (FAILED(hr)) return hr;
    IMediaPlaybackItem_Release( old );
    items_changed( impl, CollectionChange_ItemChanged, index );
    return S_OK;
}

static HRESULT WINAPI vector_InsertAt( IVector_MediaPlaybackItem *iface, UINT32 index, IMediaPlaybackItem *value )
{
    struct playback_items *impl = items_from_IVector( iface );
    HRESULT hr;

    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );

    EnterCriticalSection( &impl->cs );
    hr = index > impl->count ? E_BOUNDS : insert_item( impl, index, value );
    LeaveCriticalSection( &impl->cs );
    if (SUCCEEDED(hr)) items_changed( impl, CollectionChange_ItemInserted, index );
    return hr;
}

static HRESULT WINAPI vector_RemoveAt( IVector_MediaPlaybackItem *iface, UINT32 index )
{
    struct playback_items *impl = items_from_IVector( iface );
    IMediaPlaybackItem *item = NULL;

    TRACE( "iface %p, index %u.\n", iface, index );

    EnterCriticalSection( &impl->cs );
    if (index < impl->count) item = remove_item( impl, index );
    LeaveCriticalSection( &impl->cs );
    if (!item) return E_BOUNDS;
    IMediaPlaybackItem_Release( item );
    items_changed( impl, CollectionChange_ItemRemoved, index );
    return S_OK;
}

static HRESULT WINAPI vector_Append( IVector_MediaPlaybackItem *iface, IMediaPlaybackItem *value )
{
    struct playback_items *impl = items_from_IVector( iface );
    UINT32 index;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &impl->cs );
    index = impl->count;
    hr = insert_item( impl, index, value );
    LeaveCriticalSection( &impl->cs );
    if (SUCCEEDED(hr)) items_changed( impl, CollectionChange_ItemInserted, index );
    return hr;
}

static HRESULT WINAPI vector_RemoveAtEnd( IVector_MediaPlaybackItem *iface )
{
    struct playback_items *impl = items_from_IVector( iface );
    IMediaPlaybackItem *item = NULL;
    UINT32 index = 0;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    if (impl->count) item = remove_item( impl, (index = impl->count - 1) );
    LeaveCriticalSection( &impl->cs );
    if (!item) return E_BOUNDS;
    IMediaPlaybackItem_Release( item );
    items_changed( impl, CollectionChange_ItemRemoved, index );
    return S_OK;
}

/* gives the items back and frees their array; not in the critical section, since the last reference runs code of the program */
static void release_items( IMediaPlaybackItem **items, UINT32 count )
{
    while (count) IMediaPlaybackItem_Release( items[--count] );
    free( items );
}

static HRESULT WINAPI vector_Clear( IVector_MediaPlaybackItem *iface )
{
    struct playback_items *impl = items_from_IVector( iface );
    IMediaPlaybackItem **items, **shuffled;
    UINT32 count;

    TRACE( "iface %p.\n", iface );

    EnterCriticalSection( &impl->cs );
    items = impl->items;
    shuffled = impl->shuffled;
    if ((count = impl->count)) impl->changes++;
    impl->items = impl->shuffled = NULL;
    impl->count = impl->capacity = 0;
    impl->starting = NULL;
    LeaveCriticalSection( &impl->cs );
    release_items( items, count );
    free( shuffled );
    if (count) items_changed( impl, CollectionChange_Reset, 0 );
    return S_OK;
}

static HRESULT WINAPI vector_GetMany( IVector_MediaPlaybackItem *iface, UINT32 start_index, UINT32 items_size, IMediaPlaybackItem **items, UINT32 *count )
{
    struct playback_items *impl = items_from_IVector( iface );
    HRESULT hr = S_OK;
    UINT32 i;

    TRACE( "iface %p, start_index %u, items_size %u, items %p, count %p.\n", iface, start_index, items_size, items, count );

    *count = 0;
    EnterCriticalSection( &impl->cs );
    if (start_index > impl->count) hr = E_BOUNDS;
    else
    {
        for (i = 0; i < items_size && start_index + i < impl->count; i++)
            IMediaPlaybackItem_AddRef( (items[i] = impl->items[start_index + i]) );
        *count = i;
    }
    LeaveCriticalSection( &impl->cs );
    return hr;
}

/* an item that is given twice is taken once; the chosen starting item stays chosen if it is among the new ones */
static HRESULT WINAPI vector_ReplaceAll( IVector_MediaPlaybackItem *iface, UINT32 count, IMediaPlaybackItem **items )
{
    struct playback_items *impl = items_from_IVector( iface );
    IMediaPlaybackItem **new_items, **new_shuffled, **old_items, **old_shuffled;
    UINT32 i, new_count = 0, old_count, capacity = max( 16, count );

    TRACE( "iface %p, count %u, items %p.\n", iface, count, items );

    for (i = 0; i < count; i++) if (!items[i]) return E_INVALIDARG;
    new_items = malloc( capacity * sizeof(*new_items) );
    new_shuffled = malloc( capacity * sizeof(*new_shuffled) );
    if (!new_items || !new_shuffled)
    {
        free( new_items );
        free( new_shuffled );
        return E_OUTOFMEMORY;
    }
    for (i = 0; i < count; i++)
    {
        unsigned int random = 0;

        if (find_item( new_items, new_count, items[i] ) < new_count) continue;
        IMediaPlaybackItem_AddRef( (new_items[new_count] = items[i]) );
        rand_s( &random );
        random %= new_count + 1;
        memmove( new_shuffled + random + 1, new_shuffled + random, (new_count - random) * sizeof(*new_shuffled) );
        new_shuffled[random] = items[i];
        new_count++;
    }

    EnterCriticalSection( &impl->cs );
    old_items = impl->items;
    old_shuffled = impl->shuffled;
    old_count = impl->count;
    impl->items = new_items;
    impl->shuffled = new_shuffled;
    impl->count = new_count;
    impl->capacity = capacity;
    if (find_item( new_items, new_count, impl->starting ) == new_count) impl->starting = NULL;
    impl->changes++;
    LeaveCriticalSection( &impl->cs );
    release_items( old_items, old_count );
    free( old_shuffled );
    items_changed( impl, CollectionChange_Reset, 0 );
    return S_OK;
}

static const IVector_MediaPlaybackItemVtbl vector_vtbl =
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

DEFINE_IINSPECTABLE_( items_iterable, IIterable_MediaPlaybackItem, struct playback_items, items_from_IIterable, IIterable_MediaPlaybackItem_iface,
                     &impl->IObservableVector_MediaPlaybackItem_iface )

static HRESULT WINAPI items_iterable_First( IIterable_MediaPlaybackItem *iface, IIterator_MediaPlaybackItem **value )
{
    struct playback_items *impl = items_from_IIterable( iface );
    IVectorView_MediaPlaybackItem *view;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (FAILED(hr = vector_GetView( &impl->IVector_MediaPlaybackItem_iface, &view ))) return hr;
    hr = view_iterable_First( &impl_from_IVectorView_MediaPlaybackItem( view )->IIterable_MediaPlaybackItem_iface, value );
    IVectorView_MediaPlaybackItem_Release( view );
    return hr;
}

static const IIterable_MediaPlaybackItemVtbl items_iterable_vtbl =
{
    items_iterable_QueryInterface,
    items_iterable_AddRef,
    items_iterable_Release,
    items_iterable_GetIids,
    items_iterable_GetRuntimeClassName,
    items_iterable_GetTrustLevel,
    items_iterable_First,
};

static struct playback_items *items_create(void)
{
    struct playback_items *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return NULL;
    impl->IObservableVector_MediaPlaybackItem_iface.lpVtbl = &items_vtbl;
    impl->IVector_MediaPlaybackItem_iface.lpVtbl = &vector_vtbl;
    impl->IIterable_MediaPlaybackItem_iface.lpVtbl = &items_iterable_vtbl;
    impl->ref = 1;
    InitializeCriticalSectionEx( &impl->cs, 0, RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO );
    impl->cs.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": playback_items.cs");
    return impl;
}

/* ---- the list ---- */

struct playback_list
{
    IMediaPlaybackList IMediaPlaybackList_iface;
    IMediaPlaybackList2 IMediaPlaybackList2_iface;
    IMediaPlaybackList3 IMediaPlaybackList3_iface;
    IMediaPlaybackSource IMediaPlaybackSource_iface;
    struct weak_reference_source weak_reference_source;

    struct playback_items *items;
    boolean repeat, shuffle;
    BOOL has_prefetch, has_keep_open;
    TimeSpan prefetch;
    UINT32 keep_open;
    struct handler_list handlers;
};

static struct playback_list *impl_from_IMediaPlaybackList( IMediaPlaybackList *iface )
{
    return CONTAINING_RECORD( iface, struct playback_list, IMediaPlaybackList_iface );
}

static HRESULT WINAPI list_QueryInterface( IMediaPlaybackList *iface, REFIID iid, void **out )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IMediaPlaybackList ))
        *out = &impl->IMediaPlaybackList_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackList2 ))
        *out = &impl->IMediaPlaybackList2_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackList3 ))
        *out = &impl->IMediaPlaybackList3_iface;
    else if (IsEqualGUID( iid, &IID_IMediaPlaybackSource ))
        *out = &impl->IMediaPlaybackSource_iface;
    else if (IsEqualGUID( iid, &IID_IWeakReferenceSource ))
        *out = &impl->weak_reference_source.IWeakReferenceSource_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IMediaPlaybackList_AddRef( iface );
    return S_OK;
}

static ULONG WINAPI list_AddRef( IMediaPlaybackList *iface )
{
    return weak_reference_strong_add_ref( &impl_from_IMediaPlaybackList( iface )->weak_reference_source );
}

static ULONG WINAPI list_Release( IMediaPlaybackList *iface )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList( iface );
    ULONG ref = weak_reference_strong_release( &impl->weak_reference_source );

    if (!ref)
    {
        IWeakReference *player;

        EnterCriticalSection( &impl->items->cs );
        player = impl->items->player;
        impl->items->player = NULL;
        impl->items->list = NULL;
        LeaveCriticalSection( &impl->items->cs );
        if (player) IWeakReference_Release( player );
        handler_list_clear( &impl->handlers );
        IObservableVector_MediaPlaybackItem_Release( &impl->items->IObservableVector_MediaPlaybackItem_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI list_GetIids( IMediaPlaybackList *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI list_GetRuntimeClassName( IMediaPlaybackList *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlaybackList";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI list_GetTrustLevel( IMediaPlaybackList *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI list_add_ItemFailed( IMediaPlaybackList *iface, ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemFailedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackList( iface )->handlers, EVENT_ITEM_FAILED, handler, token );
}

static HRESULT WINAPI list_remove_ItemFailed( IMediaPlaybackList *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackList( iface )->handlers, EVENT_ITEM_FAILED, token );
}

static HRESULT WINAPI list_add_CurrentItemChanged( IMediaPlaybackList *iface, ITypedEventHandler_MediaPlaybackList_CurrentMediaPlaybackItemChangedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackList( iface )->handlers, EVENT_CURRENT_ITEM_CHANGED, handler, token );
}

static HRESULT WINAPI list_remove_CurrentItemChanged( IMediaPlaybackList *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackList( iface )->handlers, EVENT_CURRENT_ITEM_CHANGED, token );
}

static HRESULT WINAPI list_add_ItemOpened( IMediaPlaybackList *iface, ITypedEventHandler_MediaPlaybackList_MediaPlaybackItemOpenedEventArgs *handler, EventRegistrationToken *token )
{
    TRACE( "iface %p, handler %p, token %p.\n", iface, handler, token );
    return handler_list_add( &impl_from_IMediaPlaybackList( iface )->handlers, EVENT_ITEM_OPENED, handler, token );
}

static HRESULT WINAPI list_remove_ItemOpened( IMediaPlaybackList *iface, EventRegistrationToken token )
{
    TRACE( "iface %p, token %#I64x.\n", iface, token.value );
    return handler_list_remove( &impl_from_IMediaPlaybackList( iface )->handlers, EVENT_ITEM_OPENED, token );
}

static HRESULT WINAPI list_get_Items( IMediaPlaybackList *iface, IObservableVector_MediaPlaybackItem **value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList( iface );
    TRACE( "iface %p, value %p.\n", iface, value );
    IObservableVector_MediaPlaybackItem_AddRef( (*value = &impl->items->IObservableVector_MediaPlaybackItem_iface) );
    return S_OK;
}

static HRESULT WINAPI list_get_AutoRepeatEnabled( IMediaPlaybackList *iface, boolean *value )
{
    *value = impl_from_IMediaPlaybackList( iface )->repeat;
    return S_OK;
}

static HRESULT WINAPI list_put_AutoRepeatEnabled( IMediaPlaybackList *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IMediaPlaybackList( iface )->repeat = !!value;
    return S_OK;
}

static HRESULT WINAPI list_get_ShuffleEnabled( IMediaPlaybackList *iface, boolean *value )
{
    *value = impl_from_IMediaPlaybackList( iface )->shuffle;
    return S_OK;
}

static HRESULT WINAPI list_put_ShuffleEnabled( IMediaPlaybackList *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IMediaPlaybackList( iface )->shuffle = !!value;
    return S_OK;
}

static HRESULT WINAPI list_get_CurrentItem( IMediaPlaybackList *iface, IMediaPlaybackItem **value )
{
    struct playback_items *items = impl_from_IMediaPlaybackList( iface )->items;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    EnterCriticalSection( &items->cs );
    if (items->current && find_item( items->items, items->count, items->current ) < items->count)
    {
        *value = items->current;
        IMediaPlaybackItem_AddRef( *value );
    }
    LeaveCriticalSection( &items->cs );
    return S_OK;
}

static HRESULT WINAPI list_get_CurrentItemIndex( IMediaPlaybackList *iface, UINT32 *value )
{
    struct playback_items *items = impl_from_IMediaPlaybackList( iface )->items;
    UINT32 index;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &items->cs );
    index = items->current ? find_item( items->items, items->count, items->current ) : items->count;
    *value = index < items->count ? index : ~0u;
    LeaveCriticalSection( &items->cs );
    return S_OK;
}

static HRESULT list_move( IMediaPlaybackList *iface, enum list_move move, UINT32 index, IMediaPlaybackItem **value )
{
    struct playback_items *items = impl_from_IMediaPlaybackList( iface )->items;
    IWeakReference *reference;
    IMediaPlayer *player;
    HRESULT hr;

    *value = NULL;
    EnterCriticalSection( &items->cs );
    if ((reference = items->player)) IWeakReference_AddRef( reference );
    LeaveCriticalSection( &items->cs );
    if (!reference) return MF_E_INVALIDREQUEST;
    if (SUCCEEDED(hr = resolve_player( reference, &player )))
    {
        hr = media_player_move( player, iface, move, index, value );
        IMediaPlayer_Release( player );
    }
    else hr = MF_E_INVALIDREQUEST;
    IWeakReference_Release( reference );
    return hr;
}

static HRESULT WINAPI list_MoveNext( IMediaPlaybackList *iface, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return list_move( iface, LIST_NEXT, 0, value );
}

static HRESULT WINAPI list_MovePrevious( IMediaPlaybackList *iface, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return list_move( iface, LIST_PREVIOUS, 0, value );
}

static HRESULT WINAPI list_MoveTo( IMediaPlaybackList *iface, UINT32 index, IMediaPlaybackItem **value )
{
    TRACE( "iface %p, index %u, value %p.\n", iface, index, value );
    return list_move( iface, LIST_AT, index, value );
}

static const IMediaPlaybackListVtbl list_vtbl =
{
    list_QueryInterface,
    list_AddRef,
    list_Release,
    list_GetIids,
    list_GetRuntimeClassName,
    list_GetTrustLevel,
    list_add_ItemFailed,
    list_remove_ItemFailed,
    list_add_CurrentItemChanged,
    list_remove_CurrentItemChanged,
    list_add_ItemOpened,
    list_remove_ItemOpened,
    list_get_Items,
    list_get_AutoRepeatEnabled,
    list_put_AutoRepeatEnabled,
    list_get_ShuffleEnabled,
    list_put_ShuffleEnabled,
    list_get_CurrentItem,
    list_get_CurrentItemIndex,
    list_MoveNext,
    list_MovePrevious,
    list_MoveTo,
};

DEFINE_IINSPECTABLE( list2, IMediaPlaybackList2, struct playback_list, IMediaPlaybackList_iface )

/* a value as an object, for the property that can be null */
static HRESULT value_statics( IPropertyValueStatics **out )
{
    static const WCHAR name[] = L"Windows.Foundation.PropertyValue";
    HSTRING_HEADER header;
    HSTRING str;
    HRESULT hr;

    if (FAILED(hr = WindowsCreateStringReference( name, ARRAY_SIZE(name) - 1, &header, &str ))) return hr;
    return RoGetActivationFactory( str, &IID_IPropertyValueStatics, (void **)out );
}

static HRESULT WINAPI list2_get_MaxPrefetchTime( IMediaPlaybackList2 *iface, IReference_TimeSpan **value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList2( iface );
    IPropertyValueStatics *statics;
    IInspectable *inspectable;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!impl->has_prefetch) return S_OK;
    if (FAILED(hr = value_statics( &statics ))) return hr;
    if (SUCCEEDED(hr = IPropertyValueStatics_CreateTimeSpan( statics, impl->prefetch, &inspectable )))
    {
        hr = IInspectable_QueryInterface( inspectable, &IID_IReference_TimeSpan, (void **)value );
        IInspectable_Release( inspectable );
    }
    IPropertyValueStatics_Release( statics );
    return hr;
}

static HRESULT WINAPI list2_put_MaxPrefetchTime( IMediaPlaybackList2 *iface, IReference_TimeSpan *value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value && FAILED(hr = IReference_TimeSpan_get_Value( value, &impl->prefetch ))) return hr;
    impl->has_prefetch = !!value;
    return S_OK;
}

static HRESULT WINAPI list2_get_StartingItem( IMediaPlaybackList2 *iface, IMediaPlaybackItem **value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList2( iface );
    struct playback_items *items = impl->items;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &items->cs );
    *value = items->starting ? items->starting : !items->count ? NULL : impl->shuffle ? items->shuffled[0] : items->items[0];
    if (*value) IMediaPlaybackItem_AddRef( *value );
    LeaveCriticalSection( &items->cs );
    return S_OK;
}

static HRESULT WINAPI list2_put_StartingItem( IMediaPlaybackList2 *iface, IMediaPlaybackItem *value )
{
    struct playback_items *items = impl_from_IMediaPlaybackList2( iface )->items;
    HRESULT hr = S_OK;

    TRACE( "iface %p, value %p.\n", iface, value );

    EnterCriticalSection( &items->cs );
    if (value && find_item( items->items, items->count, value ) == items->count) hr = MF_E_INVALIDREQUEST;
    else items->starting = value;
    LeaveCriticalSection( &items->cs );
    return hr;
}

static HRESULT WINAPI list2_get_ShuffledItems( IMediaPlaybackList2 *iface, IVectorView_MediaPlaybackItem **value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList2( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    EnterCriticalSection( &impl->items->cs );
    hr = !impl->shuffle ? MF_E_INVALIDREQUEST : view_create( impl->items, TRUE, value );
    LeaveCriticalSection( &impl->items->cs );
    return hr;
}

/* exactly the items of the list, in another order; turns shuffling on */
static HRESULT WINAPI list2_SetShuffledItems( IMediaPlaybackList2 *iface, IIterable_MediaPlaybackItem *value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList2( iface );
    struct playback_items *items = impl->items;
    IMediaPlaybackItem **order = NULL, *item;
    IIterator_MediaPlaybackItem *iterator;
    UINT32 count = 0, wanted = items->count;
    boolean has;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_INVALIDARG;
    if (FAILED(hr = IIterable_MediaPlaybackItem_First( value, &iterator ))) return hr;
    if (!(order = malloc( max( wanted, 1 ) * sizeof(*order) ))) hr = E_OUTOFMEMORY;
    else hr = IIterator_MediaPlaybackItem_get_HasCurrent( iterator, &has );
    while (SUCCEEDED(hr) && has)
    {
        if (FAILED(hr = IIterator_MediaPlaybackItem_get_Current( iterator, &item ))) break;
        if (!item || count == wanted || find_item( order, count, item ) < count) hr = MF_E_INVALIDREQUEST;
        else order[count++] = item;
        /* the pointer is only compared: that the list has the item is checked below */
        if (item) IMediaPlaybackItem_Release( item );
        if (SUCCEEDED(hr)) hr = IIterator_MediaPlaybackItem_MoveNext( iterator, &has );
    }
    IIterator_MediaPlaybackItem_Release( iterator );

    if (SUCCEEDED(hr))
    {
        UINT32 i;

        EnterCriticalSection( &items->cs );
        for (i = 0; i < count && find_item( items->items, items->count, order[i] ) < items->count; i++) ;
        if (i < count || count != items->count) hr = MF_E_INVALIDREQUEST;
        else
        {
            if (count) memcpy( items->shuffled, order, count * sizeof(*order) );
            impl->shuffle = TRUE;
        }
        LeaveCriticalSection( &items->cs );
    }
    free( order );
    return hr;
}

static const IMediaPlaybackList2Vtbl list2_vtbl =
{
    list2_QueryInterface,
    list2_AddRef,
    list2_Release,
    list2_GetIids,
    list2_GetRuntimeClassName,
    list2_GetTrustLevel,
    list2_get_MaxPrefetchTime,
    list2_put_MaxPrefetchTime,
    list2_get_StartingItem,
    list2_put_StartingItem,
    list2_get_ShuffledItems,
    list2_SetShuffledItems,
};

DEFINE_IINSPECTABLE( list3, IMediaPlaybackList3, struct playback_list, IMediaPlaybackList_iface )

static HRESULT WINAPI list3_get_MaxPlayedItemsToKeepOpen( IMediaPlaybackList3 *iface, IReference_UINT32 **value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList3( iface );
    IPropertyValueStatics *statics;
    IInspectable *inspectable;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    *value = NULL;
    if (!impl->has_keep_open) return S_OK;
    if (FAILED(hr = value_statics( &statics ))) return hr;
    if (SUCCEEDED(hr = IPropertyValueStatics_CreateUInt32( statics, impl->keep_open, &inspectable )))
    {
        hr = IInspectable_QueryInterface( inspectable, &IID_IReference_UINT32, (void **)value );
        IInspectable_Release( inspectable );
    }
    IPropertyValueStatics_Release( statics );
    return hr;
}

static HRESULT WINAPI list3_put_MaxPlayedItemsToKeepOpen( IMediaPlaybackList3 *iface, IReference_UINT32 *value )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList3( iface );
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (value && FAILED(hr = IReference_UINT32_get_Value( value, &impl->keep_open ))) return hr;
    impl->has_keep_open = !!value;
    return S_OK;
}

static const IMediaPlaybackList3Vtbl list3_vtbl =
{
    list3_QueryInterface,
    list3_AddRef,
    list3_Release,
    list3_GetIids,
    list3_GetRuntimeClassName,
    list3_GetTrustLevel,
    list3_get_MaxPlayedItemsToKeepOpen,
    list3_put_MaxPlayedItemsToKeepOpen,
};

DEFINE_IINSPECTABLE( list_source, IMediaPlaybackSource, struct playback_list, IMediaPlaybackList_iface )

static const IMediaPlaybackSourceVtbl list_source_vtbl =
{
    list_source_QueryInterface,
    list_source_AddRef,
    list_source_Release,
    list_source_GetIids,
    list_source_GetRuntimeClassName,
    list_source_GetTrustLevel,
};

static HRESULT WINAPI list_factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = iface;
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI list_factory_AddRef( IActivationFactory *iface )
{
    return 2;   /* a static object */
}

static ULONG WINAPI list_factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI list_factory_GetIids( IActivationFactory *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI list_factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *class_name )
{
    static const WCHAR name[] = L"Windows.Media.Playback.MediaPlaybackList";
    return WindowsCreateString( name, ARRAY_SIZE(name) - 1, class_name );
}

static HRESULT WINAPI list_factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI list_factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct playback_list *impl;
    HRESULT hr;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IMediaPlaybackList_iface.lpVtbl = &list_vtbl;
    impl->IMediaPlaybackList2_iface.lpVtbl = &list2_vtbl;
    impl->IMediaPlaybackList3_iface.lpVtbl = &list3_vtbl;
    impl->IMediaPlaybackSource_iface.lpVtbl = &list_source_vtbl;
    if (!(impl->items = items_create()))
    {
        free( impl );
        return E_OUTOFMEMORY;
    }
    if (FAILED(hr = weak_reference_source_init( &impl->weak_reference_source, (IUnknown *)&impl->IMediaPlaybackList_iface )))
    {
        IObservableVector_MediaPlaybackItem_Release( &impl->items->IObservableVector_MediaPlaybackItem_iface );
        free( impl );
        return hr;
    }
    impl->items->list = &impl->IMediaPlaybackList_iface;
    *instance = (IInspectable *)&impl->IMediaPlaybackList_iface;
    return S_OK;
}

static const IActivationFactoryVtbl list_factory_vtbl =
{
    list_factory_QueryInterface,
    list_factory_AddRef,
    list_factory_Release,
    list_factory_GetIids,
    list_factory_GetRuntimeClassName,
    list_factory_GetTrustLevel,
    list_factory_ActivateInstance,
};

static IActivationFactory list_factory = { &list_factory_vtbl };

IActivationFactory *media_playback_list_factory = &list_factory;

/* ---- for the player ---- */

IMediaPlaybackList *media_list_from_object( IUnknown *object )
{
    IMediaPlaybackList *list;

    if (FAILED(IUnknown_QueryInterface( object, &IID_IMediaPlaybackList, (void **)&list ))) return NULL;
    if (list->lpVtbl == &list_vtbl) return list;
    IMediaPlaybackList_Release( list );
    return NULL;
}

void media_list_set_player( IMediaPlaybackList *list, IWeakReference *player )
{
    struct playback_items *items = impl_from_IMediaPlaybackList( list )->items;
    IWeakReference *old;

    IWeakReference_AddRef( player );
    EnterCriticalSection( &items->cs );
    old = items->player;
    items->player = player;
    items->current = NULL;
    LeaveCriticalSection( &items->cs );
    if (old) IWeakReference_Release( old );
}

void media_list_clear_player( IMediaPlaybackList *list, IWeakReference *player )
{
    struct playback_items *items = impl_from_IMediaPlaybackList( list )->items;
    IWeakReference *old = NULL;

    EnterCriticalSection( &items->cs );
    if (items->player == player)
    {
        old = items->player;
        items->player = NULL;
        items->current = NULL;
    }
    LeaveCriticalSection( &items->cs );
    if (old) IWeakReference_Release( old );
}

void media_list_set_current( IMediaPlaybackList *list, IMediaPlaybackItem *item )
{
    struct playback_items *items = impl_from_IMediaPlaybackList( list )->items;
    UINT32 index;

    EnterCriticalSection( &items->cs );
    items->current = item;
    if (item && (index = find_item( items->items, items->count, item )) < items->count) items->current_index = index;
    LeaveCriticalSection( &items->cs );
}

static BOOL is_disabled( IMediaPlaybackItem *item )
{
    IMediaPlaybackItem3 *item3;
    boolean disabled = FALSE;

    if (FAILED(IMediaPlaybackItem_QueryInterface( item, &IID_IMediaPlaybackItem3, (void **)&item3 ))) return FALSE;
    IMediaPlaybackItem3_get_IsDisabledInPlaybackList( item3, &disabled );
    IMediaPlaybackItem3_Release( item3 );
    return disabled;
}

IMediaPlaybackItem *media_list_pick( IMediaPlaybackList *list, enum list_move move, IMediaPlaybackItem *from, UINT32 index, BOOL wrap )
{
    struct playback_list *impl = impl_from_IMediaPlaybackList( list );
    struct playback_items *items = impl->items;
    IMediaPlaybackItem **order, *item = NULL;
    UINT32 i, k, start;

    EnterCriticalSection( &items->cs );
    order = impl->shuffle ? items->shuffled : items->items;
    if (move == LIST_AT)
    {
        if (index < items->count) item = items->items[index];
    }
    else if (move == LIST_FIRST && items->starting && !is_disabled( items->starting )) item = items->starting;
    else if (items->count)
    {
        /* k is how far it is from the place where the search starts, which is that of the other item or the one after it */
        if (move == LIST_FIRST || !from) start = 0;
        else if ((start = find_item( order, items->count, from )) < items->count) start++;
        else start = items->current_index; /* it was removed: the next one is there now */
        for (k = 0; k < items->count && !item; k++)
        {
            if (move == LIST_PREVIOUS)
            {
                /* start is the place after the other item, so 2 before it is the one we want */
                if (!wrap && start < k + 2) break;
                i = (start + 2 * items->count - k - 2) % items->count;
            }
            else
            {
                if (!wrap && start + k >= items->count) break;
                i = (start + k) % items->count;
            }
            if (!is_disabled( order[i] )) item = order[i];
        }
    }
    if (item) IMediaPlaybackItem_AddRef( item );
    LeaveCriticalSection( &items->cs );
    return item;
}

BOOL media_list_repeats( IMediaPlaybackList *list )
{
    return impl_from_IMediaPlaybackList( list )->repeat;
}

UINT32 media_list_count( IMediaPlaybackList *list )
{
    return impl_from_IMediaPlaybackList( list )->items->count;
}

BOOL media_list_contains( IMediaPlaybackList *list, IMediaPlaybackItem *item )
{
    struct playback_items *items = impl_from_IMediaPlaybackList( list )->items;
    BOOL ret;

    EnterCriticalSection( &items->cs );
    ret = find_item( items->items, items->count, item ) < items->count;
    LeaveCriticalSection( &items->cs );
    return ret;
}

void media_list_raise( IMediaPlaybackList *list, enum media_event event, IInspectable *args )
{
    handler_list_raise( &impl_from_IMediaPlaybackList( list )->handlers, event, list, args );
}
