/*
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

/*
 * Windows.System.UserPicker: a choice among several signed in users, which devices such as consoles have. On a desktop
 * IsSupported is false (measured on Windows 11 26300); a picker can be made there all the same and keeps its properties.
 */

#include "private.h"

WINE_DEFAULT_DEBUG_CHANNEL(twinapi);

struct user_picker
{
    IUserPicker IUserPicker_iface;
    LONG ref;
    SRWLOCK lock;
    boolean allow_guests;
    IUser *suggested;
};

static inline struct user_picker *impl_from_IUserPicker( IUserPicker *iface )
{
    return CONTAINING_RECORD( iface, struct user_picker, IUserPicker_iface );
}

static HRESULT WINAPI picker_QueryInterface( IUserPicker *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IUserPicker ))
    {
        *out = iface;
        IUserPicker_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI picker_AddRef( IUserPicker *iface )
{
    return InterlockedIncrement( &impl_from_IUserPicker( iface )->ref );
}

static ULONG WINAPI picker_Release( IUserPicker *iface )
{
    struct user_picker *impl = impl_from_IUserPicker( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        if (impl->suggested) IUser_Release( impl->suggested );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI picker_GetIids( IUserPicker *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI picker_GetRuntimeClassName( IUserPicker *iface, HSTRING *class_name )
{
    const WCHAR *name = RuntimeClass_Windows_System_UserPicker;
    return WindowsCreateString( name, wcslen( name ), class_name );
}

static HRESULT WINAPI picker_GetTrustLevel( IUserPicker *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI picker_get_AllowGuestAccounts( IUserPicker *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = impl_from_IUserPicker( iface )->allow_guests;
    return S_OK;
}

static HRESULT WINAPI picker_put_AllowGuestAccounts( IUserPicker *iface, boolean value )
{
    TRACE( "iface %p, value %d.\n", iface, value );
    impl_from_IUserPicker( iface )->allow_guests = !!value;
    return S_OK;
}

static HRESULT WINAPI picker_get_SuggestedSelectedUser( IUserPicker *iface, IUser **value )
{
    struct user_picker *impl = impl_from_IUserPicker( iface );

    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    AcquireSRWLockShared( &impl->lock );
    if ((*value = impl->suggested)) IUser_AddRef( *value );
    ReleaseSRWLockShared( &impl->lock );
    return S_OK;
}

static HRESULT WINAPI picker_put_SuggestedSelectedUser( IUserPicker *iface, IUser *value )
{
    struct user_picker *impl = impl_from_IUserPicker( iface );
    IUser *old;

    TRACE( "iface %p, value %p.\n", iface, value );
    if (value) IUser_AddRef( value );
    AcquireSRWLockExclusive( &impl->lock );
    old = impl->suggested;
    impl->suggested = value;
    ReleaseSRWLockExclusive( &impl->lock );
    if (old) IUser_Release( old );
    return S_OK;
}

static HRESULT WINAPI picker_PickSingleUserAsync( IUserPicker *iface, IAsyncOperation_User **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    if (!operation) return E_POINTER;
    *operation = NULL;
    return E_NOTIMPL;
}

static const IUserPickerVtbl picker_vtbl =
{
    picker_QueryInterface,
    picker_AddRef,
    picker_Release,
    /* IInspectable methods */
    picker_GetIids,
    picker_GetRuntimeClassName,
    picker_GetTrustLevel,
    /* IUserPicker methods */
    picker_get_AllowGuestAccounts,
    picker_put_AllowGuestAccounts,
    picker_get_SuggestedSelectedUser,
    picker_put_SuggestedSelectedUser,
    picker_PickSingleUserAsync,
};

struct user_picker_statics
{
    IActivationFactory IActivationFactory_iface;
    IUserPickerStatics IUserPickerStatics_iface;
    LONG ref;
};

static inline struct user_picker_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct user_picker_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct user_picker_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IUserPickerStatics ))
        *out = &impl->IUserPickerStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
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
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    struct user_picker *impl;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    *instance = NULL;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IUserPicker_iface.lpVtbl = &picker_vtbl;
    impl->ref = 1;
    InitializeSRWLock( &impl->lock );
    *instance = (IInspectable *)&impl->IUserPicker_iface;
    return S_OK;
}

static const IActivationFactoryVtbl factory_vtbl =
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

DEFINE_IINSPECTABLE( statics, IUserPickerStatics, struct user_picker_statics, IActivationFactory_iface )

static HRESULT WINAPI statics_IsSupported( IUserPickerStatics *iface, boolean *result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    if (!result) return E_POINTER;
    *result = FALSE;
    return S_OK;
}

static const IUserPickerStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IUserPickerStatics methods */
    statics_IsSupported,
};

static struct user_picker_statics user_picker_statics =
{
    {&factory_vtbl},
    {&statics_vtbl},
    1,
};

IActivationFactory *user_picker_factory = &user_picker_statics.IActivationFactory_iface;
