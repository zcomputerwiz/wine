/*
 * Windows.Storage.KnownFolders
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

/* The folders are the shell's known folders, made when missing. The libraries (Music, Pictures, Videos, Documents)
 * are their default save folders here, not library views over several folders. An application may use every one of
 * them: RequestAccessAsync answers Allowed, since nothing here declares or grants capabilities. */

#include "private.h"
#include "shlobj.h"
#include "knownfolders.h"

WINE_DEFAULT_DEBUG_CHANNEL(storage);

static const GUID *known_folder_guid( KnownFolderId id )
{
    switch (id)
    {
    case KnownFolderId_AppCaptures:      return &FOLDERID_AppCaptures;
    case KnownFolderId_CameraRoll:       return &FOLDERID_CameraRoll;
    case KnownFolderId_DocumentsLibrary: return &FOLDERID_Documents;
    case KnownFolderId_MusicLibrary:     return &FOLDERID_Music;
    case KnownFolderId_Objects3D:        return &FOLDERID_Objects3D;
    case KnownFolderId_PicturesLibrary:  return &FOLDERID_Pictures;
    case KnownFolderId_Playlists:        return &FOLDERID_Playlists;
    case KnownFolderId_SavedPictures:    return &FOLDERID_SavedPictures;
    case KnownFolderId_Screenshots:      return &FOLDERID_Screenshots;
    case KnownFolderId_VideosLibrary:    return &FOLDERID_Videos;
    case KnownFolderId_DownloadsFolder:  return &FOLDERID_Downloads;
    default:                             return NULL;
    }
}

static HRESULT known_folder_path( KnownFolderId id, WCHAR **path )
{
    const GUID *guid = known_folder_guid( id );
    WCHAR *shell_path;
    HRESULT hr;

    *path = NULL;
    if (!guid)
    {
        /* HomeGroup, RemovableDevices, MediaServerDevices and the app mods are views, not folders */
        FIXME( "known folder %d not implemented.\n", id );
        return E_NOTIMPL;
    }
    if (FAILED(hr = SHGetKnownFolderPath( guid, KF_FLAG_CREATE, NULL, &shell_path )))
    {
        /* Wine's shell32 does not know these two: Windows keeps them under Pictures */
        const WCHAR *name = id == KnownFolderId_SavedPictures ? L"Saved Pictures" :
                            id == KnownFolderId_CameraRoll ? L"Camera Roll" : NULL;
        WCHAR *pictures;
        size_t size;

        if (!name || FAILED(SHGetKnownFolderPath( &FOLDERID_Pictures, KF_FLAG_CREATE, NULL, &pictures )))
        {
            WARN( "known folder %d: %#lx.\n", id, hr );
            return hr;
        }
        size = wcslen( pictures ) + wcslen( name ) + 2;
        if ((*path = malloc( size * sizeof(WCHAR) )))
        {
            swprintf( *path, size, L"%s\\%s", pictures, name );
            CreateDirectoryW( *path, NULL );
        }
        CoTaskMemFree( pictures );
        return *path ? S_OK : E_OUTOFMEMORY;
    }
    *path = wcsdup( shell_path );
    CoTaskMemFree( shell_path );
    return *path ? S_OK : E_OUTOFMEMORY;
}

static HRESULT get_folder( KnownFolderId id, IStorageFolder **value )
{
    WCHAR *path;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = known_folder_path( id, &path ))) return hr;
    hr = storage_folder_from_path( path, value );
    free( path );
    return hr;
}

static HRESULT get_folder_async( KnownFolderId id, IAsyncOperation_StorageFolder **operation )
{
    WCHAR *path;
    HRESULT hr;

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (FAILED(hr = known_folder_path( id, &path ))) return hr;
    hr = storage_item_from_path_async( path, 2, (void **)operation );
    free( path );
    return hr;
}

struct known_folders
{
    IActivationFactory IActivationFactory_iface;
    IKnownFoldersStatics IKnownFoldersStatics_iface;
    IKnownFoldersStatics2 IKnownFoldersStatics2_iface;
    IKnownFoldersStatics3 IKnownFoldersStatics3_iface;
    IKnownFoldersStatics4 IKnownFoldersStatics4_iface;
    IKnownFoldersCameraRollStatics IKnownFoldersCameraRollStatics_iface;
    IKnownFoldersPlaylistsStatics IKnownFoldersPlaylistsStatics_iface;
    IKnownFoldersSavedPicturesStatics IKnownFoldersSavedPicturesStatics_iface;
};

static inline struct known_folders *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct known_folders, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct known_folders *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) || IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
        *out = &impl->IActivationFactory_iface;
    else if (IsEqualGUID( iid, &IID_IKnownFoldersStatics ))
        *out = &impl->IKnownFoldersStatics_iface;
    else if (IsEqualGUID( iid, &IID_IKnownFoldersStatics2 ))
        *out = &impl->IKnownFoldersStatics2_iface;
    else if (IsEqualGUID( iid, &IID_IKnownFoldersStatics3 ))
        *out = &impl->IKnownFoldersStatics3_iface;
    else if (IsEqualGUID( iid, &IID_IKnownFoldersStatics4 ))
        *out = &impl->IKnownFoldersStatics4_iface;
    else if (IsEqualGUID( iid, &IID_IKnownFoldersCameraRollStatics ))
        *out = &impl->IKnownFoldersCameraRollStatics_iface;
    else if (IsEqualGUID( iid, &IID_IKnownFoldersPlaylistsStatics ))
        *out = &impl->IKnownFoldersPlaylistsStatics_iface;
    else if (IsEqualGUID( iid, &IID_IKnownFoldersSavedPicturesStatics ))
        *out = &impl->IKnownFoldersSavedPicturesStatics_iface;
    else
    {
        FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
        *out = NULL;
        return E_NOINTERFACE;
    }
    IInspectable_AddRef( (IInspectable *)*out );
    return S_OK;
}

/* the factory lives as long as the module */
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
    TRACE( "iface %p, instance %p: a static class.\n", iface, instance );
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

DEFINE_IINSPECTABLE( statics, IKnownFoldersStatics, struct known_folders, IActivationFactory_iface )

static HRESULT WINAPI statics_get_MusicLibrary( IKnownFoldersStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_MusicLibrary, value );
}

static HRESULT WINAPI statics_get_PicturesLibrary( IKnownFoldersStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_PicturesLibrary, value );
}

static HRESULT WINAPI statics_get_VideosLibrary( IKnownFoldersStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_VideosLibrary, value );
}

static HRESULT WINAPI statics_get_DocumentsLibrary( IKnownFoldersStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_DocumentsLibrary, value );
}

static HRESULT WINAPI statics_get_HomeGroup( IKnownFoldersStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_HomeGroup, value );
}

static HRESULT WINAPI statics_get_RemovableDevices( IKnownFoldersStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_RemovableDevices, value );
}

static HRESULT WINAPI statics_get_MediaServerDevices( IKnownFoldersStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_MediaServerDevices, value );
}

static const struct IKnownFoldersStaticsVtbl statics_vtbl =
{
    statics_QueryInterface,
    statics_AddRef,
    statics_Release,
    /* IInspectable methods */
    statics_GetIids,
    statics_GetRuntimeClassName,
    statics_GetTrustLevel,
    /* IKnownFoldersStatics methods */
    statics_get_MusicLibrary,
    statics_get_PicturesLibrary,
    statics_get_VideosLibrary,
    statics_get_DocumentsLibrary,
    statics_get_HomeGroup,
    statics_get_RemovableDevices,
    statics_get_MediaServerDevices,
};

DEFINE_IINSPECTABLE( statics2, IKnownFoldersStatics2, struct known_folders, IActivationFactory_iface )

static HRESULT WINAPI statics2_get_Objects3D( IKnownFoldersStatics2 *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_Objects3D, value );
}

static HRESULT WINAPI statics2_get_AppCaptures( IKnownFoldersStatics2 *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_AppCaptures, value );
}

static HRESULT WINAPI statics2_get_RecordedCalls( IKnownFoldersStatics2 *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_RecordedCalls, value );
}

static const struct IKnownFoldersStatics2Vtbl statics2_vtbl =
{
    statics2_QueryInterface,
    statics2_AddRef,
    statics2_Release,
    /* IInspectable methods */
    statics2_GetIids,
    statics2_GetRuntimeClassName,
    statics2_GetTrustLevel,
    /* IKnownFoldersStatics2 methods */
    statics2_get_Objects3D,
    statics2_get_AppCaptures,
    statics2_get_RecordedCalls,
};

DEFINE_IINSPECTABLE( statics3, IKnownFoldersStatics3, struct known_folders, IActivationFactory_iface )

/* one user per session here: another user's folders are the current user's */
static HRESULT WINAPI statics3_GetFolderForUserAsync( IKnownFoldersStatics3 *iface, __x_ABI_CWindows_CSystem_CIUser *user,
                                                      KnownFolderId id, IAsyncOperation_StorageFolder **operation )
{
    TRACE( "iface %p, user %p, id %d, operation %p.\n", iface, user, id, operation );
    return get_folder_async( id, operation );
}

static const struct IKnownFoldersStatics3Vtbl statics3_vtbl =
{
    statics3_QueryInterface,
    statics3_AddRef,
    statics3_Release,
    /* IInspectable methods */
    statics3_GetIids,
    statics3_GetRuntimeClassName,
    statics3_GetTrustLevel,
    /* IKnownFoldersStatics3 methods */
    statics3_GetFolderForUserAsync,
};

DEFINE_IINSPECTABLE( statics4, IKnownFoldersStatics4, struct known_folders, IActivationFactory_iface )

static HRESULT access_allowed_run( struct storage_call *call, PROPVARIANT *result )
{
    result->vt = VT_I4;
    result->lVal = KnownFoldersAccessStatus_Allowed;
    return S_OK;
}

static HRESULT WINAPI statics4_RequestAccessAsync( IKnownFoldersStatics4 *iface, KnownFolderId id,
                                                   IAsyncOperation_KnownFoldersAccessStatus **operation )
{
    struct storage_call *call;
    HRESULT hr;

    TRACE( "iface %p, id %d, operation %p.\n", iface, id, operation );

    if (!operation) return E_POINTER;
    *operation = NULL;
    if (!(call = storage_call_create( access_allowed_run, NULL, NULL, NULL, id ))) return E_OUTOFMEMORY;
    hr = async_operation_access_status_create( NULL, &call->IUnknown_iface, storage_call_async, operation );
    IUnknown_Release( &call->IUnknown_iface );
    return hr;
}

static HRESULT WINAPI statics4_RequestAccessForUserAsync( IKnownFoldersStatics4 *iface, __x_ABI_CWindows_CSystem_CIUser *user,
                                                          KnownFolderId id, IAsyncOperation_KnownFoldersAccessStatus **operation )
{
    TRACE( "iface %p, user %p, id %d, operation %p.\n", iface, user, id, operation );
    return statics4_RequestAccessAsync( iface, id, operation );
}

static HRESULT WINAPI statics4_GetFolderAsync( IKnownFoldersStatics4 *iface, KnownFolderId id,
                                               IAsyncOperation_StorageFolder **operation )
{
    TRACE( "iface %p, id %d, operation %p.\n", iface, id, operation );
    return get_folder_async( id, operation );
}

static const struct IKnownFoldersStatics4Vtbl statics4_vtbl =
{
    statics4_QueryInterface,
    statics4_AddRef,
    statics4_Release,
    /* IInspectable methods */
    statics4_GetIids,
    statics4_GetRuntimeClassName,
    statics4_GetTrustLevel,
    /* IKnownFoldersStatics4 methods */
    statics4_RequestAccessAsync,
    statics4_RequestAccessForUserAsync,
    statics4_GetFolderAsync,
};

DEFINE_IINSPECTABLE( camera_roll, IKnownFoldersCameraRollStatics, struct known_folders, IActivationFactory_iface )

static HRESULT WINAPI camera_roll_get_CameraRoll( IKnownFoldersCameraRollStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_CameraRoll, value );
}

static const struct IKnownFoldersCameraRollStaticsVtbl camera_roll_vtbl =
{
    camera_roll_QueryInterface,
    camera_roll_AddRef,
    camera_roll_Release,
    /* IInspectable methods */
    camera_roll_GetIids,
    camera_roll_GetRuntimeClassName,
    camera_roll_GetTrustLevel,
    /* IKnownFoldersCameraRollStatics methods */
    camera_roll_get_CameraRoll,
};

DEFINE_IINSPECTABLE( playlists, IKnownFoldersPlaylistsStatics, struct known_folders, IActivationFactory_iface )

static HRESULT WINAPI playlists_get_Playlists( IKnownFoldersPlaylistsStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_Playlists, value );
}

static const struct IKnownFoldersPlaylistsStaticsVtbl playlists_vtbl =
{
    playlists_QueryInterface,
    playlists_AddRef,
    playlists_Release,
    /* IInspectable methods */
    playlists_GetIids,
    playlists_GetRuntimeClassName,
    playlists_GetTrustLevel,
    /* IKnownFoldersPlaylistsStatics methods */
    playlists_get_Playlists,
};

DEFINE_IINSPECTABLE( saved_pictures, IKnownFoldersSavedPicturesStatics, struct known_folders, IActivationFactory_iface )

static HRESULT WINAPI saved_pictures_get_SavedPictures( IKnownFoldersSavedPicturesStatics *iface, IStorageFolder **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return get_folder( KnownFolderId_SavedPictures, value );
}

static const struct IKnownFoldersSavedPicturesStaticsVtbl saved_pictures_vtbl =
{
    saved_pictures_QueryInterface,
    saved_pictures_AddRef,
    saved_pictures_Release,
    /* IInspectable methods */
    saved_pictures_GetIids,
    saved_pictures_GetRuntimeClassName,
    saved_pictures_GetTrustLevel,
    /* IKnownFoldersSavedPicturesStatics methods */
    saved_pictures_get_SavedPictures,
};

static struct known_folders known_folders =
{
    {&factory_vtbl},
    {&statics_vtbl},
    {&statics2_vtbl},
    {&statics3_vtbl},
    {&statics4_vtbl},
    {&camera_roll_vtbl},
    {&playlists_vtbl},
    {&saved_pictures_vtbl},
};

IActivationFactory *known_folders_factory = &known_folders.IActivationFactory_iface;
