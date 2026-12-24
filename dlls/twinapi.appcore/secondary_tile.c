/* WinRT Windows.UI.StartScreen.SecondaryTile implementation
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
 *
 * A secondary tile is one an application pins to the Start menu beside its own. The Start menu of WineExplorer has no
 * place for them, so an application has none: it asks which exist, and the answers are no and an empty list. Making
 * one (the class's factories) is not implemented.
 */

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

/* ---- the empty list and its iterator: they have no state, so there is one of each, which is never freed ---- */

static HRESULT WINAPI iterator_QueryInterface( IIterator_SecondaryTile *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IIterator_SecondaryTile ))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI iterator_AddRef( IIterator_SecondaryTile *iface )
{
    return 2;
}

static ULONG WINAPI iterator_Release( IIterator_SecondaryTile *iface )
{
    return 1;
}

static HRESULT WINAPI iterator_GetIids( IIterator_SecondaryTile *iface, ULONG *count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IIterator_SecondaryTile;
    *count = 1;
    return S_OK;
}

static HRESULT WINAPI iterator_GetRuntimeClassName( IIterator_SecondaryTile *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Foundation.Collections.IIterator`1<Windows.UI.StartScreen.SecondaryTile>";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI iterator_GetTrustLevel( IIterator_SecondaryTile *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI iterator_get_Current( IIterator_SecondaryTile *iface, ISecondaryTile **value )
{
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI iterator_get_HasCurrent( IIterator_SecondaryTile *iface, boolean *value )
{
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI iterator_MoveNext( IIterator_SecondaryTile *iface, boolean *value )
{
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI iterator_GetMany( IIterator_SecondaryTile *iface, UINT32 size, ISecondaryTile **items, UINT32 *count )
{
    *count = 0;
    return S_OK;
}

static const IIterator_SecondaryTileVtbl iterator_vtbl =
{
    iterator_QueryInterface,
    iterator_AddRef,
    iterator_Release,
    /* IInspectable methods */
    iterator_GetIids,
    iterator_GetRuntimeClassName,
    iterator_GetTrustLevel,
    /* IIterator<SecondaryTile> methods */
    iterator_get_Current,
    iterator_get_HasCurrent,
    iterator_MoveNext,
    iterator_GetMany,
};

static IIterator_SecondaryTile empty_iterator = { &iterator_vtbl };

static const IVectorView_SecondaryTileVtbl view_vtbl;
static const IIterable_SecondaryTileVtbl iterable_vtbl;
static IVectorView_SecondaryTile empty_view = { &view_vtbl };
static IIterable_SecondaryTile empty_iterable = { &iterable_vtbl };

static HRESULT WINAPI view_QueryInterface( IVectorView_SecondaryTile *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IVectorView_SecondaryTile ))
        *out = &empty_view;
    else if (IsEqualGUID( iid, &IID_IIterable_SecondaryTile ))
        *out = &empty_iterable;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

static ULONG WINAPI view_AddRef( IVectorView_SecondaryTile *iface )
{
    return 2;
}

static ULONG WINAPI view_Release( IVectorView_SecondaryTile *iface )
{
    return 1;
}

static HRESULT WINAPI view_GetIids( IVectorView_SecondaryTile *iface, ULONG *count, IID **iids )
{
    if (!(*iids = CoTaskMemAlloc( 2 * sizeof(**iids) ))) return E_OUTOFMEMORY;
    (*iids)[0] = IID_IVectorView_SecondaryTile;
    (*iids)[1] = IID_IIterable_SecondaryTile;
    *count = 2;
    return S_OK;
}

static HRESULT WINAPI view_GetRuntimeClassName( IVectorView_SecondaryTile *iface, HSTRING *name )
{
    static const WCHAR class_name[] = L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.StartScreen.SecondaryTile>";
    return WindowsCreateString( class_name, ARRAY_SIZE(class_name) - 1, name );
}

static HRESULT WINAPI view_GetTrustLevel( IVectorView_SecondaryTile *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI view_GetAt( IVectorView_SecondaryTile *iface, UINT32 index, ISecondaryTile **value )
{
    *value = NULL;
    return E_BOUNDS;
}

static HRESULT WINAPI view_get_Size( IVectorView_SecondaryTile *iface, UINT32 *value )
{
    *value = 0;
    return S_OK;
}

static HRESULT WINAPI view_IndexOf( IVectorView_SecondaryTile *iface, ISecondaryTile *element, UINT32 *index, boolean *found )
{
    *index = 0;
    *found = FALSE;
    return S_OK;
}

static HRESULT WINAPI view_GetMany( IVectorView_SecondaryTile *iface, UINT32 start, UINT32 size, ISecondaryTile **items, UINT32 *count )
{
    *count = 0;
    return start ? E_BOUNDS : S_OK;
}

static const IVectorView_SecondaryTileVtbl view_vtbl =
{
    view_QueryInterface,
    view_AddRef,
    view_Release,
    /* IInspectable methods */
    view_GetIids,
    view_GetRuntimeClassName,
    view_GetTrustLevel,
    /* IVectorView<SecondaryTile> methods */
    view_GetAt,
    view_get_Size,
    view_IndexOf,
    view_GetMany,
};

static HRESULT WINAPI iterable_QueryInterface( IIterable_SecondaryTile *iface, REFIID iid, void **out )
{
    return IVectorView_SecondaryTile_QueryInterface( &empty_view, iid, out );
}

static ULONG WINAPI iterable_AddRef( IIterable_SecondaryTile *iface )
{
    return 2;
}

static ULONG WINAPI iterable_Release( IIterable_SecondaryTile *iface )
{
    return 1;
}

static HRESULT WINAPI iterable_GetIids( IIterable_SecondaryTile *iface, ULONG *count, IID **iids )
{
    return IVectorView_SecondaryTile_GetIids( &empty_view, count, iids );
}

static HRESULT WINAPI iterable_GetRuntimeClassName( IIterable_SecondaryTile *iface, HSTRING *name )
{
    return IVectorView_SecondaryTile_GetRuntimeClassName( &empty_view, name );
}

static HRESULT WINAPI iterable_GetTrustLevel( IIterable_SecondaryTile *iface, TrustLevel *level )
{
    return IVectorView_SecondaryTile_GetTrustLevel( &empty_view, level );
}

static HRESULT WINAPI iterable_First( IIterable_SecondaryTile *iface, IIterator_SecondaryTile **value )
{
    *value = &empty_iterator;
    return S_OK;
}

static const IIterable_SecondaryTileVtbl iterable_vtbl =
{
    iterable_QueryInterface,
    iterable_AddRef,
    iterable_Release,
    /* IInspectable methods */
    iterable_GetIids,
    iterable_GetRuntimeClassName,
    iterable_GetTrustLevel,
    /* IIterable<SecondaryTile> methods */
    iterable_First,
};

/* ---- SecondaryTile's statics ---- */

/* tiles belong to an application of a package: Windows has this error for any other program */
static HRESULT check_application(void)
{
    WCHAR id[128];

    return get_application_id( id, ARRAY_SIZE(id) ) ? S_OK : HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
}

static HRESULT WINAPI tile_statics_Exists( ISecondaryTileStatics *iface, HSTRING tile_id, boolean *exists )
{
    TRACE( "iface %p, tile_id %s, exists %p.\n", iface, debugstr_hstring( tile_id ), exists );
    *exists = FALSE;
    return check_application();
}

static HRESULT find_all( IAsyncOperation_IVectorView_SecondaryTile **operation )
{
    HRESULT hr;

    *operation = NULL;
    if (FAILED(hr = check_application())) return hr;
    return async_secondary_tiles_completed( &empty_view, S_OK, operation );
}

static HRESULT WINAPI tile_statics_FindAllAsync( ISecondaryTileStatics *iface, IAsyncOperation_IVectorView_SecondaryTile **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );
    return find_all( operation );
}

static HRESULT WINAPI tile_statics_FindAllForApplicationAsync( ISecondaryTileStatics *iface, HSTRING application_id,
                                                               IAsyncOperation_IVectorView_SecondaryTile **operation )
{
    TRACE( "iface %p, application_id %s, operation %p.\n", iface, debugstr_hstring( application_id ), operation );
    return find_all( operation );
}

static HRESULT WINAPI tile_statics_FindAllForPackageAsync( ISecondaryTileStatics *iface, IAsyncOperation_IVectorView_SecondaryTile **operation )
{
    TRACE( "iface %p, operation %p.\n", iface, operation );
    return find_all( operation );
}

DEFINE_STATICS_IINSPECTABLE( tile_statics, ISecondaryTileStatics )

static const ISecondaryTileStaticsVtbl tile_statics_vtbl =
{
    tile_statics_QueryInterface,
    tile_statics_AddRef,
    tile_statics_Release,
    /* IInspectable methods */
    tile_statics_GetIids,
    tile_statics_GetRuntimeClassName,
    tile_statics_GetTrustLevel,
    /* ISecondaryTileStatics methods */
    tile_statics_Exists,
    tile_statics_FindAllAsync,
    tile_statics_FindAllForApplicationAsync,
    tile_statics_FindAllForPackageAsync,
};

static struct static_factory tile_factory =
{
    {&static_factory_vtbl},
    1,
    L"Windows.UI.StartScreen.SecondaryTile",
    NULL,
    1,
    {{ &IID_ISecondaryTileStatics, { &tile_statics_vtbl, &tile_factory } }},
};

IActivationFactory *secondary_tile_factory = &tile_factory.IActivationFactory_iface;
