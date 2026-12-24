/*
 * IVectorView<User> and its iterator (modelled on jumplist_vector.c; elements are counted references)
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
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

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

struct uvec
{
    IVectorView_User IVectorView_User_iface;
    IIterable_User IIterable_User_iface;
    LONG ref;
    IUser **items;
    UINT32 count;
};

static inline struct uvec *impl_from_IVectorView_User( IVectorView_User *iface )
{
    return CONTAINING_RECORD( iface, struct uvec, IVectorView_User_iface );
}

/* ---- the iterator ---- */

struct uiter
{
    IIterator_User IIterator_User_iface;
    LONG ref;
    struct uvec *vec;
    UINT32 index;
};

static inline struct uiter *impl_from_IIterator_User( IIterator_User *iface )
{
    return CONTAINING_RECORD( iface, struct uiter, IIterator_User_iface );
}

static HRESULT WINAPI iter_QueryInterface( IIterator_User *iface, REFIID iid, void **out )
{
    struct uiter *impl = impl_from_IIterator_User( iface );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_User ))
    {
        IInspectable_AddRef( (*out = &impl->IIterator_User_iface) );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iter_AddRef( IIterator_User *iface )
{
    return InterlockedIncrement( &impl_from_IIterator_User( iface )->ref );
}

static ULONG WINAPI iter_Release( IIterator_User *iface )
{
    struct uiter *impl = impl_from_IIterator_User( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        IVectorView_User_Release( &impl->vec->IVectorView_User_iface );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI iter_GetIids( IIterator_User *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    *list = IID_IIterator_User;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI iter_GetRuntimeClassName( IIterator_User *iface, HSTRING *name )
{
    return create_name( L"Windows.Foundation.Collections.IIterator`1<Windows.System.User>", name );
}

static HRESULT WINAPI iter_GetTrustLevel( IIterator_User *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iter_get_Current( IIterator_User *iface, IUser **value )
{
    struct uiter *impl = impl_from_IIterator_User( iface );

    return IVectorView_User_GetAt( &impl->vec->IVectorView_User_iface, impl->index, value );
}

static HRESULT WINAPI iter_get_HasCurrent( IIterator_User *iface, boolean *value )
{
    struct uiter *impl = impl_from_IIterator_User( iface );

    *value = impl->index < impl->vec->count;
    return S_OK;
}

static HRESULT WINAPI iter_MoveNext( IIterator_User *iface, boolean *value )
{
    struct uiter *impl = impl_from_IIterator_User( iface );

    if (impl->index < impl->vec->count) impl->index++;
    *value = impl->index < impl->vec->count;
    return S_OK;
}

static HRESULT WINAPI iter_GetMany( IIterator_User *iface, UINT32 size, IUser **items, UINT32 *copied )
{
    struct uiter *impl = impl_from_IIterator_User( iface );
    UINT32 n = 0;

    while (n < size && impl->index < impl->vec->count)
    {
        items[n] = impl->vec->items[impl->index];
        IUser_AddRef( items[n] );
        impl->index++;
        n++;
    }
    *copied = n;
    return S_OK;
}

static const IIterator_UserVtbl iter_vtbl =
{
    iter_QueryInterface,
    iter_AddRef,
    iter_Release,
    /* IInspectable methods */
    iter_GetIids,
    iter_GetRuntimeClassName,
    iter_GetTrustLevel,
    /* IIterator<User> methods */
    iter_get_Current,
    iter_get_HasCurrent,
    iter_MoveNext,
    iter_GetMany,
};

/* ---- the vector view ---- */

static HRESULT WINAPI view_QueryInterface( IVectorView_User *iface, REFIID iid, void **out )
{
    struct uvec *impl = impl_from_IVectorView_User( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_User ))
        *out = &impl->IVectorView_User_iface;
    else if (IsEqualGUID( iid, &IID_IIterable_User ))
        *out = &impl->IIterable_User_iface;
    else
        return E_NOINTERFACE;

    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

static ULONG WINAPI view_AddRef( IVectorView_User *iface )
{
    return InterlockedIncrement( &impl_from_IVectorView_User( iface )->ref );
}

static ULONG WINAPI view_Release( IVectorView_User *iface )
{
    struct uvec *impl = impl_from_IVectorView_User( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    UINT32 i;

    if (!ref)
    {
        for (i = 0; i < impl->count; i++) IUser_Release( impl->items[i] );
        free( impl->items );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI view_GetIids( IVectorView_User *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( 2 * sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_IVectorView_User;
    list[1] = IID_IIterable_User;
    *count = 2;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI view_GetRuntimeClassName( IVectorView_User *iface, HSTRING *name )
{
    return create_name( L"Windows.Foundation.Collections.IVectorView`1<Windows.System.User>", name );
}

static HRESULT WINAPI view_GetTrustLevel( IVectorView_User *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view_GetAt( IVectorView_User *iface, UINT32 index, IUser **value )
{
    struct uvec *impl = impl_from_IVectorView_User( iface );

    if (index >= impl->count) return E_BOUNDS;
    *value = impl->items[index];
    IUser_AddRef( *value );
    return S_OK;
}

static HRESULT WINAPI view_get_Size( IVectorView_User *iface, UINT32 *value )
{
    *value = impl_from_IVectorView_User( iface )->count;
    return S_OK;
}

static HRESULT WINAPI view_IndexOf( IVectorView_User *iface, IUser *element, UINT32 *index, boolean *found )
{
    struct uvec *impl = impl_from_IVectorView_User( iface );
    UINT32 i;

    *found = FALSE;
    *index = 0;
    for (i = 0; i < impl->count; i++)
    {
        if (impl->items[i] != element) continue;
        *found = TRUE;
        *index = i;
        break;
    }
    return S_OK;
}

static HRESULT WINAPI view_GetMany( IVectorView_User *iface, UINT32 start, UINT32 size, IUser **items, UINT32 *copied )
{
    struct uvec *impl = impl_from_IVectorView_User( iface );
    UINT32 n = 0;

    if (start > impl->count) return E_BOUNDS;
    while (n < size && start + n < impl->count)
    {
        items[n] = impl->items[start + n];
        IUser_AddRef( items[n] );
        n++;
    }
    *copied = n;
    return S_OK;
}

static const IVectorView_UserVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    /* IInspectable methods */
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    /* IVectorView<User> methods */
    view_GetAt,
    view_get_Size,
    view_IndexOf,
    view_GetMany,
};

DEFINE_IINSPECTABLE( iterable, IIterable_User, struct uvec, IVectorView_User_iface )

static HRESULT WINAPI iterable_First( IIterable_User *iface, IIterator_User **value )
{
    struct uvec *impl = impl_from_IIterable_User( iface );
    struct uiter *iter;

    if (!(iter = calloc( 1, sizeof(*iter) ))) return E_OUTOFMEMORY;
    iter->IIterator_User_iface.lpVtbl = &iter_vtbl;
    iter->ref = 1;
    iter->vec = impl;
    IVectorView_User_AddRef( &impl->IVectorView_User_iface );
    *value = &iter->IIterator_User_iface;
    return S_OK;
}

static const IIterable_UserVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    /* IInspectable methods */
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    /* IIterable<User> methods */
    iterable_First,
};

HRESULT user_vector_view_create( IUser *const *items, UINT32 count, IVectorView_User **out )
{
    struct uvec *impl;
    UINT32 i;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IVectorView_User_iface.lpVtbl = &view_vtbl;
    impl->IIterable_User_iface.lpVtbl = &iterable_vtbl;
    impl->ref = 1;
    if (count)
    {
        if (!(impl->items = calloc( count, sizeof(*impl->items) )))
        {
            free( impl );
            return E_OUTOFMEMORY;
        }
        for (i = 0; i < count; i++)
        {
            impl->items[i] = items[i];
            IUser_AddRef( impl->items[i] );
        }
        impl->count = count;
    }

    *out = &impl->IVectorView_User_iface;
    return S_OK;
}
