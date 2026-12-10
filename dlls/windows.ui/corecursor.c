/* WinRT Windows.UI.Core.CoreCursor Implementation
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

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/* a cursor is a type and, for CoreCursorType_Custom, a cursor resource id of the application; programs create them in
 * their static initializers (Snipping Tool's SnippingToolUI.dll does in its DllMain) */
struct cursor
{
    ICoreCursor ICoreCursor_iface;
    CoreCursorType type;
    UINT32 id;
    LONG ref;
};

static inline struct cursor *impl_from_ICoreCursor( ICoreCursor *iface )
{
    return CONTAINING_RECORD( iface, struct cursor, ICoreCursor_iface );
}

static HRESULT WINAPI cursor_QueryInterface( ICoreCursor *iface, REFIID iid, void **out )
{
    struct cursor *impl = impl_from_ICoreCursor( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_ICoreCursor ))
    {
        *out = &impl->ICoreCursor_iface;
        ICoreCursor_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI cursor_AddRef( ICoreCursor *iface )
{
    struct cursor *impl = impl_from_ICoreCursor( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI cursor_Release( ICoreCursor *iface )
{
    struct cursor *impl = impl_from_ICoreCursor( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI cursor_GetIids( ICoreCursor *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_ICoreCursor;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI cursor_GetRuntimeClassName( ICoreCursor *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_UI_Core_CoreCursor,
                                wcslen( RuntimeClass_Windows_UI_Core_CoreCursor ), name );
}

static HRESULT WINAPI cursor_GetTrustLevel( ICoreCursor *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI cursor_get_Id( ICoreCursor *iface, UINT32 *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_ICoreCursor( iface )->id;
    return S_OK;
}

static HRESULT WINAPI cursor_get_Type( ICoreCursor *iface, CoreCursorType *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_ICoreCursor( iface )->type;
    return S_OK;
}

static const struct ICoreCursorVtbl cursor_vtbl =
{
    cursor_QueryInterface,
    cursor_AddRef,
    cursor_Release,
    /* IInspectable methods */
    cursor_GetIids,
    cursor_GetRuntimeClassName,
    cursor_GetTrustLevel,
    /* ICoreCursor methods */
    cursor_get_Id,
    cursor_get_Type,
};

struct factory
{
    IActivationFactory IActivationFactory_iface;
    ICoreCursorFactory ICoreCursorFactory_iface;
    LONG ref;
};

static inline struct factory *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct factory, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct factory *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    *out = NULL;
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_ICoreCursorFactory ))
        *out = &impl->ICoreCursorFactory_iface;
    if (!*out)
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct factory *impl = impl_from_IActivationFactory( iface );
    return InterlockedDecrement( &impl->ref );
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    IID *list;

    if (!(list = CoTaskMemAlloc( sizeof(*list) ))) return E_OUTOFMEMORY;
    list[0] = IID_ICoreCursorFactory;
    *count = 1;
    *iids = list;
    return S_OK;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return WindowsCreateString( RuntimeClass_Windows_UI_Core_CoreCursor,
                                wcslen( RuntimeClass_Windows_UI_Core_CoreCursor ), name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    TRACE( "iface %p, instance %p: not activatable without arguments.\n", iface, instance );
    *instance = NULL;
    return E_NOTIMPL;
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

DEFINE_IINSPECTABLE( cursor_factory, ICoreCursorFactory, struct factory, IActivationFactory_iface );

static HRESULT WINAPI cursor_factory_CreateCursor( ICoreCursorFactory *iface, CoreCursorType type, UINT32 id,
                                                   ICoreCursor **out )
{
    struct cursor *impl;

    TRACE( "iface %p, type %d, id %u, out %p.\n", iface, type, id, out );

    if (!out) return E_POINTER;
    /* Windows 11 keeps any type and id, except that a type past the last one becomes Person with id 0 (host probe) */
    if ((UINT32)type > CoreCursorType_Person)
    {
        type = CoreCursorType_Person;
        id = 0;
    }
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->ICoreCursor_iface.lpVtbl = &cursor_vtbl;
    impl->type = type;
    impl->id = id;
    impl->ref = 1;
    *out = &impl->ICoreCursor_iface;
    return S_OK;
}

static const struct ICoreCursorFactoryVtbl cursor_factory_vtbl =
{
    cursor_factory_QueryInterface,
    cursor_factory_AddRef,
    cursor_factory_Release,
    /* IInspectable methods */
    cursor_factory_GetIids,
    cursor_factory_GetRuntimeClassName,
    cursor_factory_GetTrustLevel,
    /* ICoreCursorFactory methods */
    cursor_factory_CreateCursor,
};

static struct factory factory =
{
    {&factory_vtbl},
    {&cursor_factory_vtbl},
    1,
};

IActivationFactory *corecursor_factory = &factory.IActivationFactory_iface;
