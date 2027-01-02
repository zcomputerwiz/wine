/* WinRT Windows.ApplicationModel Package Implementation
 *
 * Copyright (C) 2023 Mohamad Al-Jaf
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

#include "pathcch.h"
#include "appmodel.h"
#include "roapi.h"
#include "asyncinfo.h"
#include "initguid.h"
#define WIDL_using_Windows_Management_Deployment
#include "windows.management.deployment.h"     /* IVector<Package> */
#include "xmllite.h"
#include "shlwapi.h"

WINE_DEFAULT_DEBUG_CHANNEL(model);

struct package_statics
{
    IActivationFactory IActivationFactory_iface;
    IPackageStatics IPackageStatics_iface;
    LONG ref;
};

static inline struct package_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct package_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct package_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IPackageStatics ))
    {
        *out = &impl->IPackageStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct package_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct package_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );
    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );
    return ref;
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
    FIXME( "iface %p, instance %p stub!\n", iface, instance );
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

struct storage_folder
{
    IStorageFolder IStorageFolder_iface;
    IStorageItem IStorageItem_iface;
    LONG ref;
};

static inline struct storage_folder *impl_from_IStorageFolder( IStorageFolder *iface )
{
    return CONTAINING_RECORD( iface, struct storage_folder, IStorageFolder_iface );
}

static HRESULT WINAPI storage_folder_QueryInterface( IStorageFolder *iface, REFIID iid, void **out )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IStorageFolder ))
    {
        *out = &impl->IStorageFolder_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IStorageItem ))
    {
        *out = &impl->IStorageItem_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI storage_folder_AddRef( IStorageFolder *iface )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI storage_folder_Release( IStorageFolder *iface )
{
    struct storage_folder *impl = impl_from_IStorageFolder( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI storage_folder_GetIids( IStorageFolder *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetRuntimeClassName( IStorageFolder *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetTrustLevel( IStorageFolder *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFileAsyncOverloadDefaultOptions( IStorageFolder *iface, HSTRING name,
                                                                            IAsyncOperation_StorageFile **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFileAsync( IStorageFolder *iface, HSTRING name, CreationCollisionOption options,
                                                      IAsyncOperation_StorageFile **operation )
{
    FIXME( "iface %p, name %s, options %d, operation %p stub!\n", iface, debugstr_hstring(name), options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFolderAsyncOverloadDefaultOptions( IStorageFolder *iface, HSTRING name,
                                                                              IAsyncOperation_StorageFolder **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_CreateFolderAsync( IStorageFolder *iface, HSTRING name, CreationCollisionOption options,
                                                        IAsyncOperation_StorageFolder **operation )
{
    FIXME( "iface %p, name %s, options %d, operation %p stub!\n", iface, debugstr_hstring(name), options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFileAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_StorageFile **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFolderAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_StorageFolder **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetItemAsync( IStorageFolder *iface, HSTRING name, IAsyncOperation_IStorageItem **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFilesAsyncOverloadDefaultOptionsStartAndCount( IStorageFolder *iface,
                                                                                       IAsyncOperation_IVectorView_StorageFile **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetFoldersAsyncOverloadDefaultOptionsStartAndCount( IStorageFolder *iface,
                                                                                         IAsyncOperation_IVectorView_StorageFolder **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_folder_GetItemsAsyncOverloadDefaultStartAndCount( IStorageFolder *iface,
                                                                                IAsyncOperation_IVectorView_IStorageItem **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static const struct IStorageFolderVtbl storage_folder_vtbl =
{
    storage_folder_QueryInterface,
    storage_folder_AddRef,
    storage_folder_Release,
    /* IInspectable methods */
    storage_folder_GetIids,
    storage_folder_GetRuntimeClassName,
    storage_folder_GetTrustLevel,
    /* IStorageFolder methods */
    storage_folder_CreateFileAsyncOverloadDefaultOptions,
    storage_folder_CreateFileAsync,
    storage_folder_CreateFolderAsyncOverloadDefaultOptions,
    storage_folder_CreateFolderAsync,
    storage_folder_GetFileAsync,
    storage_folder_GetFolderAsync,
    storage_folder_GetItemAsync,
    storage_folder_GetFilesAsyncOverloadDefaultOptionsStartAndCount,
    storage_folder_GetFoldersAsyncOverloadDefaultOptionsStartAndCount,
    storage_folder_GetItemsAsyncOverloadDefaultStartAndCount,
};

DEFINE_IINSPECTABLE( storage_item, IStorageItem, struct storage_folder, IStorageFolder_iface )

static HRESULT WINAPI storage_item_RenameAsyncOverloadDefaultOptions( IStorageItem *iface, HSTRING name, IAsyncAction **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_RenameAsync( IStorageItem *iface, HSTRING name, NameCollisionOption option, IAsyncAction **operation )
{
    FIXME( "iface %p, name %s, option %d, operation %p stub!\n", iface, debugstr_hstring(name), option, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_DeleteAsyncOverloadDefaultOptions( IStorageItem *iface, IAsyncAction **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_DeleteAsync( IStorageItem *iface, StorageDeleteOption option, IAsyncAction **operation )
{
    FIXME( "iface %p, option %d, operation %p stub!\n", iface, option, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_GetBasicPropertiesAsync( IStorageItem *iface, IAsyncOperation_BasicProperties **operation )
{
    FIXME( "iface %p, operation %p stub!\n", iface, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_Name( IStorageItem *iface, HSTRING *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_Path( IStorageItem *iface, HSTRING *value )
{
    WCHAR buffer[MAX_PATH];
    HRESULT hr;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!GetModuleFileNameW( NULL, buffer, MAX_PATH )) return HRESULT_FROM_WIN32( GetLastError() );
    if (FAILED( hr = PathCchRemoveFileSpec( buffer, ARRAY_SIZE(buffer) ) )) return hr;

    return WindowsCreateString( buffer, wcslen(buffer), value );
}

static HRESULT WINAPI storage_item_get_Attributes( IStorageItem *iface, FileAttributes *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_get_DateCreated( IStorageItem *iface, DateTime *value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

static HRESULT WINAPI storage_item_IsOfType( IStorageItem *iface, StorageItemTypes type, boolean *value )
{
    FIXME( "iface %p, type %d, value %p stub!\n", iface, type, value );
    return E_NOTIMPL;
}

static const struct IStorageItemVtbl storage_item_vtbl =
{
    storage_item_QueryInterface,
    storage_item_AddRef,
    storage_item_Release,
    /* IInspectable methods */
    storage_item_GetIids,
    storage_item_GetRuntimeClassName,
    storage_item_GetTrustLevel,
    /* IStorageItem methods */
    storage_item_RenameAsyncOverloadDefaultOptions,
    storage_item_RenameAsync,
    storage_item_DeleteAsyncOverloadDefaultOptions,
    storage_item_DeleteAsync,
    storage_item_GetBasicPropertiesAsync,
    storage_item_get_Name,
    storage_item_get_Path,
    storage_item_get_Attributes,
    storage_item_get_DateCreated,
    storage_item_IsOfType,
};

/* what is known of a package, as it was when its object was made: it stays right when the package is updated or removed */
struct package_data
{
    LONG ref;
    BOOL current;           /* the package of the process */
    PACKAGE_ID *id;
    WCHAR *full_name;
    WCHAR *family_name;
    WCHAR *publisher;       /* may be NULL */
    WCHAR *root;
};

static void package_data_release( struct package_data *data )
{
    if (!data || InterlockedDecrement( &data->ref )) return;
    free( data->id );
    free( data->full_name );
    free( data->family_name );
    free( data->publisher );
    free( data->root );
    free( data );
}

static struct package_data *package_data_addref( struct package_data *data )
{
    if (data) InterlockedIncrement( &data->ref );
    return data;
}

/* the PACKAGE_INFO structures of a package, or with direct of those it depends on; NULL when there are none */
static PACKAGE_INFO *package_infos( const WCHAR *full_name, BOOL direct, UINT32 *count )
{
    const UINT32 flags = direct ? PACKAGE_FILTER_DIRECT : PACKAGE_FILTER_HEAD;
    PACKAGE_INFO_REFERENCE reference;
    PACKAGE_INFO *infos = NULL;
    UINT32 length = 0;

    *count = 0;
    if (OpenPackageInfoByFullName( full_name, 0, &reference )) return NULL;
    if (GetPackageInfo( reference, flags, &length, NULL, count ) == ERROR_INSUFFICIENT_BUFFER && (infos = malloc( length )) &&
        GetPackageInfo( reference, flags, &length, (BYTE *)infos, count ))
    {
        free( infos );
        infos = NULL;
    }
    ClosePackageInfo( reference );
    if (!infos) *count = 0;
    return infos;
}

/* of an installed package, or with NULL of the package of the process */
static HRESULT package_data_create( const WCHAR *full_name, struct package_data **out )
{
    WCHAR name[PACKAGE_FULL_NAME_MAX_LENGTH + 1], family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1], root[MAX_PATH];
    UINT32 name_length = ARRAY_SIZE(name), family_length = ARRAY_SIZE(family), root_length = ARRAY_SIZE(root), length = 0, count;
    struct package_data *data;
    PACKAGE_INFO *info;
    LONG error;

    *out = NULL;
    if (full_name) error = GetPackagePathByFullName( full_name, &root_length, root );
    else if (!(error = GetCurrentPackageFullName( &name_length, name ))) error = GetCurrentPackagePath( &root_length, root );
    if (error) return HRESULT_FROM_WIN32( error );
    if (!full_name) full_name = name;
    if ((error = PackageFamilyNameFromFullName( full_name, &family_length, family ))) return HRESULT_FROM_WIN32( error );
    if ((error = PackageIdFromFullName( full_name, 0, &length, NULL )) != ERROR_INSUFFICIENT_BUFFER)
        return HRESULT_FROM_WIN32( error ? error : ERROR_INVALID_DATA );

    if (!(data = calloc( 1, sizeof(*data) ))) return E_OUTOFMEMORY;
    data->ref = 1;
    data->current = full_name == name;
    data->full_name = wcsdup( full_name );
    data->family_name = wcsdup( family );
    data->root = wcsdup( root );
    if (!(data->id = malloc( length )) || !data->full_name || !data->family_name || !data->root)
    {
        package_data_release( data );
        return E_OUTOFMEMORY;
    }
    if ((error = PackageIdFromFullName( full_name, 0, &length, (BYTE *)data->id )))
    {
        package_data_release( data );
        return HRESULT_FROM_WIN32( error );
    }
    /* the full name has only the hash of the publisher */
    if ((info = package_infos( full_name, FALSE, &count )))
    {
        if (count && info->packageId.publisher) data->publisher = wcsdup( info->packageId.publisher );
        free( info );
    }
    *out = data;
    return S_OK;
}

struct package
{
    IPackage IPackage_iface;
    IPackage2 IPackage2_iface;
    LONG ref;
    struct package_data *data;  /* NULL for a process without a package */
};

static inline struct package *impl_from_IPackage( IPackage *iface )
{
    return CONTAINING_RECORD( iface, struct package, IPackage_iface );
}

static HRESULT WINAPI package_QueryInterface( IPackage *iface, REFIID iid, void **out )
{
    struct package *impl = impl_from_IPackage( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IPackage ))
    {
        *out = &impl->IPackage_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IPackage2 ))
    {
        *out = &impl->IPackage2_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI package_AddRef( IPackage *iface )
{
    struct package *impl = impl_from_IPackage( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI package_Release( IPackage *iface )
{
    struct package *impl = impl_from_IPackage( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        package_data_release( impl->data );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI package_GetIids( IPackage *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_GetRuntimeClassName( IPackage *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_Package,
                                wcslen( RuntimeClass_Windows_ApplicationModel_Package ), class_name );
}

static HRESULT WINAPI package_GetTrustLevel( IPackage *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

/* PackageId, from the package identity of kernelbase (WineExplorer UWP U1.6) */
struct package_id
{
    IPackageId IPackageId_iface;
    LONG ref;
    struct package_data *data;
};

static inline struct package_id *impl_from_IPackageId( IPackageId *iface )
{
    return CONTAINING_RECORD( iface, struct package_id, IPackageId_iface );
}

static HRESULT WINAPI package_id_QueryInterface( IPackageId *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ) || IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) || IsEqualGUID( iid, &IID_IPackageId ))
    {
        *out = iface;
        IPackageId_AddRef( iface );
        return S_OK;
    }
    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI package_id_AddRef( IPackageId *iface )
{
    return InterlockedIncrement( &impl_from_IPackageId( iface )->ref );
}

static ULONG WINAPI package_id_Release( IPackageId *iface )
{
    struct package_id *impl = impl_from_IPackageId( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        package_data_release( impl->data );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI package_id_GetIids( IPackageId *iface, ULONG *iid_count, IID **iids )
{
    return E_NOTIMPL;
}

static HRESULT WINAPI package_id_GetRuntimeClassName( IPackageId *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_PackageId,
                                wcslen( RuntimeClass_Windows_ApplicationModel_PackageId ), class_name );
}

static HRESULT WINAPI package_id_GetTrustLevel( IPackageId *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT package_id_string( const WCHAR *text, HSTRING *value )
{
    if (!value) return E_POINTER;
    if (!text) text = L"";
    return WindowsCreateString( text, wcslen( text ), value );
}

static HRESULT WINAPI package_id_get_Name( IPackageId *iface, HSTRING *value )
{
    return package_id_string( impl_from_IPackageId( iface )->data->id->name, value );
}

static HRESULT WINAPI package_id_get_Version( IPackageId *iface, PackageVersion *value )
{
    PACKAGE_ID *id = impl_from_IPackageId( iface )->data->id;

    if (!value) return E_POINTER;
    value->Major = id->version.Major;
    value->Minor = id->version.Minor;
    value->Build = id->version.Build;
    value->Revision = id->version.Revision;
    return S_OK;
}

static HRESULT WINAPI package_id_get_Architecture( IPackageId *iface, __x_ABI_CWindows_CSystem_CProcessorArchitecture *value )
{
    if (!value) return E_POINTER;
    /* both use the numbers of PROCESSOR_ARCHITECTURE_* (x86 0, arm 5, x64 9, neutral 11, arm64 12) */
    *value = impl_from_IPackageId( iface )->data->id->processorArchitecture;
    return S_OK;
}

static HRESULT WINAPI package_id_get_ResourceId( IPackageId *iface, HSTRING *value )
{
    return package_id_string( impl_from_IPackageId( iface )->data->id->resourceId, value );
}

static HRESULT WINAPI package_id_get_Publisher( IPackageId *iface, HSTRING *value )
{
    return package_id_string( impl_from_IPackageId( iface )->data->publisher, value );
}

static HRESULT WINAPI package_id_get_PublisherId( IPackageId *iface, HSTRING *value )
{
    return package_id_string( impl_from_IPackageId( iface )->data->id->publisherId, value );
}

static HRESULT WINAPI package_id_get_FullName( IPackageId *iface, HSTRING *value )
{
    return package_id_string( impl_from_IPackageId( iface )->data->full_name, value );
}

static HRESULT WINAPI package_id_get_FamilyName( IPackageId *iface, HSTRING *value )
{
    return package_id_string( impl_from_IPackageId( iface )->data->family_name, value );
}

static const struct IPackageIdVtbl package_id_vtbl =
{
    package_id_QueryInterface,
    package_id_AddRef,
    package_id_Release,
    /* IInspectable methods */
    package_id_GetIids,
    package_id_GetRuntimeClassName,
    package_id_GetTrustLevel,
    /* IPackageId methods */
    package_id_get_Name,
    package_id_get_Version,
    package_id_get_Architecture,
    package_id_get_ResourceId,
    package_id_get_Publisher,
    package_id_get_PublisherId,
    package_id_get_FullName,
    package_id_get_FamilyName,
};

static HRESULT WINAPI package_get_Id( IPackage *iface, IPackageId **value )
{
    struct package *package = impl_from_IPackage( iface );
    struct package_id *impl;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!package->data) return HRESULT_FROM_WIN32( APPMODEL_ERROR_NO_PACKAGE );
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IPackageId_iface.lpVtbl = &package_id_vtbl;
    impl->ref = 1;
    impl->data = package_data_addref( package->data );
    *value = &impl->IPackageId_iface;
    return S_OK;
}

/* a StorageFolder of Windows.Storage for the folder of a package, or with NULL of the program, so that the install location
 * has every StorageFolder method (opening the package's files, IStorageItem2); NULL if it cannot be made */
static IStorageFolder *storage_folder_create( const WCHAR *root )
{
    IAsyncOperation_StorageFolder *operation;
    IStorageFolderStatics *statics;
    IStorageFolder *folder = NULL;
    IAsyncInfo *info;
    AsyncStatus status = Started;
    WCHAR buffer[MAX_PATH];
    DWORD start = GetTickCount();
    HSTRING name, path;
    HRESULT hr;

    if (!root)
    {
        if (!GetModuleFileNameW( NULL, buffer, MAX_PATH ) || FAILED(PathCchRemoveFileSpec( buffer, ARRAY_SIZE(buffer) )))
            return NULL;
        root = buffer;
    }
    if (FAILED(WindowsCreateString( L"Windows.Storage.StorageFolder", 29, &name ))) return NULL;
    hr = RoGetActivationFactory( name, &IID_IStorageFolderStatics, (void **)&statics );
    WindowsDeleteString( name );
    if (FAILED(hr)) return NULL;
    if (SUCCEEDED(hr = WindowsCreateString( root, wcslen( root ), &path )))
    {
        hr = IStorageFolderStatics_GetFolderFromPathAsync( statics, path, &operation );
        WindowsDeleteString( path );
    }
    IStorageFolderStatics_Release( statics );
    if (FAILED(hr)) return NULL;
    if (SUCCEEDED(IAsyncOperation_StorageFolder_QueryInterface( operation, &IID_IAsyncInfo, (void **)&info )))
    {
        while (SUCCEEDED(IAsyncInfo_get_Status( info, &status )) && status == Started && GetTickCount() - start < 10000)
            Sleep( 1 );
        IAsyncInfo_Release( info );
        if (status != Completed || FAILED(IAsyncOperation_StorageFolder_GetResults( operation, &folder ))) folder = NULL;
    }
    IAsyncOperation_StorageFolder_Release( operation );
    return folder;
}

static HRESULT WINAPI package_get_InstalledLocation( IPackage *iface, IStorageFolder **value )
{
    struct package_data *data = impl_from_IPackage( iface )->data;
    struct storage_folder *impl;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_INVALIDARG;
    if ((*value = storage_folder_create( data ? data->root : NULL ))) return S_OK;
    if (data && !data->current) return HRESULT_FROM_WIN32( ERROR_PATH_NOT_FOUND );
    WARN( "no Windows.Storage folder, returning the minimal one.\n" );
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;

    impl->IStorageFolder_iface.lpVtbl = &storage_folder_vtbl;
    impl->IStorageItem_iface.lpVtbl = &storage_item_vtbl;
    impl->ref = 1;

    *value = &impl->IStorageFolder_iface;
    TRACE( "created IStorageFolder %p.\n", *value );
    return S_OK;
}

/* The text of Package/Properties/<name> in the manifest of a package, or NULL */
static WCHAR *manifest_property( const struct package_data *data, const WCHAR *name )
{
    const WCHAR *names[3] = { L"Package", L"Properties", name };
    WCHAR path[MAX_PATH + 32], *ret = NULL;
    IXmlReader *reader = NULL;
    IStream *stream = NULL;
    const WCHAR *local, *text;
    int depth = 0, match = 0;   /* match: how many of names lead to the current element */
    XmlNodeType type;
    BOOL matched;

    if (!data || swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", data->root ) < 0) return NULL;
    if (FAILED(SHCreateStreamOnFileEx( path, STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, NULL, &stream ))) return NULL;
    if (SUCCEEDED(CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL )) &&
        SUCCEEDED(IXmlReader_SetInput( reader, (IUnknown *)stream )))
    {
        while (!ret && IXmlReader_Read( reader, &type ) == S_OK)
        {
            switch (type)
            {
            case XmlNodeType_Element:
                if (FAILED(IXmlReader_GetLocalName( reader, &local, NULL ))) break;
                matched = depth == match && match < ARRAY_SIZE(names) && !wcscmp( local, names[match] );
                if (IXmlReader_IsEmptyElement( reader )) break;
                depth++;
                if (matched) match++;
                break;
            case XmlNodeType_EndElement:
                depth--;
                if (match > depth) match = depth;
                break;
            case XmlNodeType_Text:
            case XmlNodeType_CDATA:
                if (match == ARRAY_SIZE(names) && depth == match && SUCCEEDED(IXmlReader_GetValue( reader, &text, NULL )))
                    ret = wcsdup( text );
                break;
            default:
                break;
            }
        }
    }
    if (reader) IXmlReader_Release( reader );
    IStream_Release( stream );
    return ret;
}

static BOOL manifest_flag( const struct package_data *data, const WCHAR *name )
{
    WCHAR *text = manifest_property( data, name );
    BOOL ret = text && (!wcscmp( text, L"true" ) || !wcscmp( text, L"1" ));

    free( text );
    return ret;
}

static HRESULT WINAPI package_get_IsFramework( IPackage *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = manifest_flag( impl_from_IPackage( iface )->data, L"Framework" );
    return S_OK;
}

static HRESULT package_create( struct package_data *data, IPackage **out );

/* the direct ones that are installed. Windows adds the resource packages of a bundle, which are no packages of their own here. */
static HRESULT WINAPI package_get_Dependencies( IPackage *iface, IVectorView_Package **value )
{
    static const struct vector_iids iids =
    {
        &IID_IIterable_Package, &IID_IIterator_Package, &IID_IVector_Package, &IID_IVectorView_Package,
    };
    struct package_data *data = impl_from_IPackage( iface )->data, *other;
    IVectorView_IInspectable *view;
    IVector_IInspectable *vector;
    PACKAGE_INFO *infos = NULL;
    UINT32 count = 0, i;
    IPackage *package;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = vector_inspectable_create( &iids, &vector ))) return hr;
    if (data) infos = package_infos( data->full_name, TRUE, &count );
    for (i = 0; i < count && SUCCEEDED(hr); i++)
    {
        if (FAILED(package_data_create( infos[i].packageFullName, &other ))) continue;
        hr = package_create( other, &package );
        package_data_release( other );
        if (FAILED(hr)) break;
        hr = IVector_IInspectable_Append( vector, (IInspectable *)package );
        IPackage_Release( package );
    }
    free( infos );
    if (SUCCEEDED(hr) && SUCCEEDED(hr = IVector_IInspectable_GetView( vector, &view ))) *value = (IVectorView_Package *)view;
    IVector_IInspectable_Release( vector );
    return hr;
}

static const struct IPackageVtbl package_vtbl =
{
    package_QueryInterface,
    package_AddRef,
    package_Release,
    /* IInspectable methods */
    package_GetIids,
    package_GetRuntimeClassName,
    package_GetTrustLevel,
    /* IPackage methods */
    package_get_Id,
    package_get_InstalledLocation,
    package_get_IsFramework,
    package_get_Dependencies,
};

DEFINE_IINSPECTABLE( package2, IPackage2, struct package, IPackage_iface )

/* A string property of the manifest, with an ms-resource name resolved; a package without it gives an empty string */
static HRESULT package2_manifest_string( IPackage2 *iface, const WCHAR *name, HSTRING *value )
{
    struct package_data *data = impl_from_IPackage2( iface )->data;
    WCHAR *text;
    HRESULT hr;

    if (!value) return E_POINTER;
    *value = NULL;
    if (!(text = manifest_property( data, name ))) return S_OK;
    hr = data->current ? resource_manifest_string( text, value ) : resource_package_string( data->root, text, value );
    TRACE( "%s %s -> %s, hr %#lx.\n", debugstr_w( name ), debugstr_w( text ), debugstr_hstring( *value ), hr );
    free( text );
    return hr;
}

/* Seen with Notepad under Wine: the Windows App SDK reads DisplayName when it opens a dialog, and without IPackage2 the app
 * fail-fasts (WineExplorer KNOWN_BUGS B227) */
static HRESULT WINAPI package2_get_DisplayName( IPackage2 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return package2_manifest_string( iface, L"DisplayName", value );
}

static HRESULT WINAPI package2_get_PublisherDisplayName( IPackage2 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return package2_manifest_string( iface, L"PublisherDisplayName", value );
}

static HRESULT WINAPI package2_get_Description( IPackage2 *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    return package2_manifest_string( iface, L"Description", value );
}

/* Measured on Windows 11: a file:/// URI (percent-encoded, forward slashes, the case on disk) of the file that exists for the
 * manifest's Properties/Logo with qualifiers chosen like a resource (".scale-100", also theme variants), from the resource
 * package's folder when a split package holds it; the unqualified path when only that file exists. Not called by Notepad. */
static HRESULT WINAPI package2_get_Logo( IPackage2 *iface, IUriRuntimeClass **value )
{
    FIXME( "iface %p, value %p stub!\n", iface, value );
    return E_NOTIMPL;
}

/* Measured on Windows 11 over the 198 packages of a user: IsResourcePackage and IsBundle are FALSE for all of them (a bundle is
 * how a package may be delivered, not what runs), and so is IsDevelopmentMode. A package registered from a folder
 * (Add-AppxPackage -Register, as WineExplorer's lab does) may be TRUE on Windows: not measured, none was installed. */
static HRESULT WINAPI package2_get_IsResourcePackage( IPackage2 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI package2_get_IsBundle( IPackage2 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI package2_get_IsDevelopmentMode( IPackage2 *iface, boolean *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    *value = FALSE;
    return S_OK;
}

static const struct IPackage2Vtbl package2_vtbl =
{
    package2_QueryInterface,
    package2_AddRef,
    package2_Release,
    /* IInspectable methods */
    package2_GetIids,
    package2_GetRuntimeClassName,
    package2_GetTrustLevel,
    /* IPackage2 methods */
    package2_get_DisplayName,
    package2_get_PublisherDisplayName,
    package2_get_Description,
    package2_get_Logo,
    package2_get_IsResourcePackage,
    package2_get_IsBundle,
    package2_get_IsDevelopmentMode,
};

static HRESULT package_create( struct package_data *data, IPackage **out )
{
    struct package *impl;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IPackage_iface.lpVtbl = &package_vtbl;
    impl->IPackage2_iface.lpVtbl = &package2_vtbl;
    impl->ref = 1;
    impl->data = package_data_addref( data );

    *out = &impl->IPackage_iface;
    TRACE( "created IPackage %p for %s.\n", *out, debugstr_w( data ? data->full_name : NULL ) );
    return S_OK;
}

/***********************************************************************
 *         WexPackageCreate   (windows.applicationmodel.@)
 *
 * For the package manager (appxdeploymentclient): the object of an installed package.
 */
HRESULT WINAPI WexPackageCreate( const WCHAR *full_name, IPackage **package )
{
    struct package_data *data;
    HRESULT hr;

    TRACE( "full_name %s, package %p.\n", debugstr_w( full_name ), package );

    *package = NULL;
    if (!full_name) return E_INVALIDARG;
    if (FAILED(hr = package_data_create( full_name, &data ))) return hr;
    hr = package_create( data, package );
    package_data_release( data );
    return hr;
}

DEFINE_IINSPECTABLE( package_statics, IPackageStatics, struct package_statics, IActivationFactory_iface )

static HRESULT WINAPI package_statics_get_Current( IPackageStatics *iface, IPackage **value )
{
    static struct package_data *current;    /* a process keeps its package: read once */
    struct package_data *data;

    TRACE( "iface %p, value %p\n", iface, value );

    if (!value) return E_INVALIDARG;
    if (!(data = ReadPointerAcquire( (void **)&current )) && SUCCEEDED(package_data_create( NULL, &data )) &&
        InterlockedCompareExchangePointer( (void **)&current, data, NULL ))
    {
        package_data_release( data );
        data = current;
    }
    return package_create( data, value );
}

static const struct IPackageStaticsVtbl package_statics_vtbl =
{
    package_statics_QueryInterface,
    package_statics_AddRef,
    package_statics_Release,
    /* IInspectable methods */
    package_statics_GetIids,
    package_statics_GetRuntimeClassName,
    package_statics_GetTrustLevel,
    /* IPackageStatics methods */
    package_statics_get_Current,
};

static struct package_statics package_statics =
{
    {&factory_vtbl},
    {&package_statics_vtbl},
    1,
};

IActivationFactory *package_factory = &package_statics.IActivationFactory_iface;
