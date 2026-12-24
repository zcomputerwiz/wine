/* WinRT Windows.Storage.UserDataPaths implementation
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

#include "shlobj.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(data);

/*
 * The paths of the user's folders, for the current user (GetDefault, and GetForUser with any user: only the current user exists).
 * Unlike those of AppDataPaths they need no package (Windows 11).
 */

struct user_data_paths
{
    IUserDataPaths IUserDataPaths_iface;
    LONG ref;
};

static inline struct user_data_paths *impl_from_IUserDataPaths( IUserDataPaths *iface )
{
    return CONTAINING_RECORD( iface, struct user_data_paths, IUserDataPaths_iface );
}

static HRESULT WINAPI paths_QueryInterface( IUserDataPaths *iface, REFIID iid, void **out )
{
    struct user_data_paths *impl = impl_from_IUserDataPaths( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IUserDataPaths ))
    {
        *out = &impl->IUserDataPaths_iface;
        IInspectable_AddRef( (IInspectable *)*out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI paths_AddRef( IUserDataPaths *iface )
{
    struct user_data_paths *impl = impl_from_IUserDataPaths( iface );
    return InterlockedIncrement( &impl->ref );
}

static ULONG WINAPI paths_Release( IUserDataPaths *iface )
{
    struct user_data_paths *impl = impl_from_IUserDataPaths( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI paths_GetIids( IUserDataPaths *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI paths_GetRuntimeClassName( IUserDataPaths *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.Storage.UserDataPaths", ARRAY_SIZE(L"Windows.Storage.UserDataPaths") - 1, name );
}

static HRESULT WINAPI paths_GetTrustLevel( IUserDataPaths *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT known_folder( REFKNOWNFOLDERID id, HSTRING *value )
{
    WCHAR *path = NULL;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    /* the path of a folder that is not there yet too (Pictures/Screenshots) */
    if (FAILED(hr = SHGetKnownFolderPath( id, KF_FLAG_DONT_VERIFY, NULL, &path ))) return hr;
    hr = WindowsCreateString( path, lstrlenW( path ), value );
    CoTaskMemFree( path );
    return hr;
}

#define PATH_GETTER( name, id ) \
    static HRESULT WINAPI paths_get_##name( IUserDataPaths *iface, HSTRING *value ) \
    { \
        TRACE( "iface %p, value %p.\n", iface, value ); \
        return known_folder( &id, value ); \
    }
PATH_GETTER( CameraRoll, FOLDERID_CameraRoll )
PATH_GETTER( Cookies, FOLDERID_Cookies )
PATH_GETTER( Desktop, FOLDERID_Desktop )
PATH_GETTER( Documents, FOLDERID_Documents )
PATH_GETTER( Downloads, FOLDERID_Downloads )
PATH_GETTER( Favorites, FOLDERID_Favorites )
PATH_GETTER( History, FOLDERID_History )
PATH_GETTER( InternetCache, FOLDERID_InternetCache )
PATH_GETTER( LocalAppData, FOLDERID_LocalAppData )
PATH_GETTER( LocalAppDataLow, FOLDERID_LocalAppDataLow )
PATH_GETTER( Music, FOLDERID_Music )
PATH_GETTER( Pictures, FOLDERID_Pictures )
PATH_GETTER( Profile, FOLDERID_Profile )
PATH_GETTER( Recent, FOLDERID_Recent )
PATH_GETTER( RoamingAppData, FOLDERID_RoamingAppData )
PATH_GETTER( SavedPictures, FOLDERID_SavedPictures )
PATH_GETTER( Screenshots, FOLDERID_Screenshots )
PATH_GETTER( Templates, FOLDERID_Templates )
PATH_GETTER( Videos, FOLDERID_Videos )

static const IUserDataPathsVtbl paths_vtbl =
{
    paths_QueryInterface,
    paths_AddRef,
    paths_Release,
    paths_GetIids,
    paths_GetRuntimeClassName,
    paths_GetTrustLevel,
    paths_get_CameraRoll,
    paths_get_Cookies,
    paths_get_Desktop,
    paths_get_Documents,
    paths_get_Downloads,
    paths_get_Favorites,
    paths_get_History,
    paths_get_InternetCache,
    paths_get_LocalAppData,
    paths_get_LocalAppDataLow,
    paths_get_Music,
    paths_get_Pictures,
    paths_get_Profile,
    paths_get_Recent,
    paths_get_RoamingAppData,
    paths_get_SavedPictures,
    paths_get_Screenshots,
    paths_get_Templates,
    paths_get_Videos,
};

static HRESULT paths_create( IUserDataPaths **out )
{
    struct user_data_paths *impl;

    if (!out) return E_POINTER;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IUserDataPaths_iface.lpVtbl = &paths_vtbl;
    impl->ref = 1;
    *out = &impl->IUserDataPaths_iface;
    return S_OK;
}

struct paths_statics
{
    IActivationFactory IActivationFactory_iface;
    IUserDataPathsStatics IUserDataPathsStatics_iface;
};

static inline struct paths_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct paths_statics, IActivationFactory_iface );
}

static inline struct paths_statics *impl_from_IUserDataPathsStatics( IUserDataPathsStatics *iface )
{
    return CONTAINING_RECORD( iface, struct paths_statics, IUserDataPathsStatics_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct paths_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IUserDataPathsStatics ))
        *out = &impl->IUserDataPathsStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IUnknown_AddRef( (IUnknown *)*out );
    return S_OK;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    return 2;  /* a static object */
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    return 1;
}

static HRESULT WINAPI factory_GetIids( IActivationFactory *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI factory_GetRuntimeClassName( IActivationFactory *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.Storage.UserDataPaths", ARRAY_SIZE(L"Windows.Storage.UserDataPaths") - 1, name );
}

static HRESULT WINAPI factory_GetTrustLevel( IActivationFactory *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI factory_ActivateInstance( IActivationFactory *iface, IInspectable **instance )
{
    /* UserDataPaths has no constructor */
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

static HRESULT WINAPI statics_QueryInterface( IUserDataPathsStatics *iface, REFIID iid, void **out )
{
    struct paths_statics *impl = impl_from_IUserDataPathsStatics( iface );
    return IActivationFactory_QueryInterface( &impl->IActivationFactory_iface, iid, out );
}

static ULONG WINAPI statics_AddRef( IUserDataPathsStatics *iface )
{
    return 2;
}

static ULONG WINAPI statics_Release( IUserDataPathsStatics *iface )
{
    return 1;
}

static HRESULT WINAPI statics_GetIids( IUserDataPathsStatics *iface, ULONG *count, IID **iids )
{
    FIXME( "iface %p, count %p, iids %p stub!\n", iface, count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI statics_GetRuntimeClassName( IUserDataPathsStatics *iface, HSTRING *name )
{
    return WindowsCreateString( L"Windows.Storage.UserDataPaths", ARRAY_SIZE(L"Windows.Storage.UserDataPaths") - 1, name );
}

static HRESULT WINAPI statics_GetTrustLevel( IUserDataPathsStatics *iface, TrustLevel *level )
{
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI statics_GetForUser( IUserDataPathsStatics *iface, IUser *user, IUserDataPaths **result )
{
    FIXME( "iface %p, user %p, result %p: only the current user, semi-stub\n", iface, user, result );
    return paths_create( result );
}

static HRESULT WINAPI statics_GetDefault( IUserDataPathsStatics *iface, IUserDataPaths **result )
{
    TRACE( "iface %p, result %p.\n", iface, result );
    return paths_create( result );
}

static const IUserDataPathsStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    statics_GetForUser,
    statics_GetDefault,
};

static struct paths_statics paths_statics =
{
    { &factory_vtbl },
    { &statics_vtbl },
};

IActivationFactory *user_data_paths_factory = &paths_statics.IActivationFactory_iface;
