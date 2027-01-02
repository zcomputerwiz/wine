/* WinRT Windows.Management.Deployment.PackageManager Implementation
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

WINE_DEFAULT_DEBUG_CHANNEL(appx);

struct package_manager
{
    IPackageManager IPackageManager_iface;
    IPackageManager2 IPackageManager2_iface;
    IPackageManager6 IPackageManager6_iface;
    LONG ref;
};

static inline struct package_manager *impl_from_IPackageManager( IPackageManager *iface )
{
    return CONTAINING_RECORD( iface, struct package_manager, IPackageManager_iface );
}

static HRESULT WINAPI package_manager_QueryInterface( IPackageManager *iface, REFIID iid, void **out )
{
    struct package_manager *impl = impl_from_IPackageManager( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IPackageManager ))
    {
        *out = &impl->IPackageManager_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IPackageManager2 ))
    {
        *out = &impl->IPackageManager2_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    if (IsEqualGUID( iid, &IID_IPackageManager6 ))
    {
        *out = &impl->IPackageManager6_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI package_manager_AddRef( IPackageManager *iface )
{
    struct package_manager *impl = impl_from_IPackageManager( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI package_manager_Release( IPackageManager *iface )
{
    struct package_manager *impl = impl_from_IPackageManager( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref) free( impl );
    return ref;
}

static HRESULT WINAPI package_manager_GetIids( IPackageManager *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager_GetRuntimeClassName( IPackageManager *iface, HSTRING *class_name )
{
    FIXME( "iface %p, class_name %p stub!\n", iface, class_name );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager_GetTrustLevel( IPackageManager *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager_AddPackageAsync( IPackageManager *iface, IUriRuntimeClass *uri,
    IIterable_Uri *dependencies, DeploymentOptions options, IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    TRACE( "iface %p, uri %p, dependencies %p, options %d, operation %p\n", iface, uri, dependencies, options, operation );
    return start_install( uri, dependencies, options, FALSE, operation );
}

static HRESULT WINAPI package_manager_UpdatePackageAsync( IPackageManager *iface, IUriRuntimeClass *uri, IIterable_Uri *dependencies,
    DeploymentOptions options, IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    TRACE( "iface %p, uri %p, dependencies %p, options %d, operation %p\n", iface, uri, dependencies, options, operation );
    return start_install( uri, dependencies, options, FALSE, operation );
}

static HRESULT WINAPI package_manager_RemovePackageAsync( IPackageManager *iface, HSTRING name,
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager_StagePackageAsync( IPackageManager *iface, IUriRuntimeClass *uri, IIterable_Uri *dependencies,
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    TRACE( "iface %p, uri %p, dependencies %p, operation %p\n", iface, uri, dependencies, operation );
    return start_install( uri, dependencies, DeploymentOptions_None, TRUE, operation );
}

static HRESULT WINAPI package_manager_RegisterPackageAsync( IPackageManager *iface, IUriRuntimeClass *uri, IIterable_Uri *dependencies,
    DeploymentOptions options, IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    FIXME( "iface %p, uri %p, dependencies %p, options %d, operation %p stub!\n", iface, uri, dependencies, options, operation );
    return E_NOTIMPL;
}

/* without types a search finds applications and frameworks, no resource packages and bundles (Windows 11) */
#define DEFAULT_TYPES (PackageTypes_Main | PackageTypes_Framework)

static HRESULT WINAPI package_manager_FindPackages( IPackageManager *iface, IIterable_Package **packages )
{
    struct package_search search = { .all_users = TRUE, .types = DEFAULT_TYPES };

    TRACE( "iface %p, packages %p.\n", iface, packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager_FindPackagesByUserSecurityId( IPackageManager *iface, HSTRING sid, IIterable_Package **packages )
{
    struct package_search search = { .sid = sid, .types = DEFAULT_TYPES };

    TRACE( "iface %p, sid %s, packages %p.\n", iface, debugstr_hstring(sid), packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager_FindPackagesByNamePublisher( IPackageManager *iface, HSTRING name, HSTRING publisher, IIterable_Package **packages )
{
    struct package_search search = { .all_users = TRUE, .by_name = TRUE, .name = name, .publisher = publisher, .types = DEFAULT_TYPES };

    TRACE( "iface %p, name %s, publisher %s, packages %p.\n", iface, debugstr_hstring(name), debugstr_hstring(publisher), packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager_FindPackagesByUserSecurityIdNamePublisher( IPackageManager *iface, HSTRING sid,
    HSTRING name, HSTRING publisher, IIterable_Package **packages )
{
    struct package_search search = { .sid = sid, .by_name = TRUE, .name = name, .publisher = publisher, .types = DEFAULT_TYPES };

    TRACE( "iface %p, sid %s, name %s, publisher %s, packages %p.\n", iface, debugstr_hstring(sid), debugstr_hstring(name), debugstr_hstring(publisher), packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager_FindUsers( IPackageManager *iface, HSTRING name, IIterable_PackageUserInformation **users )
{
    FIXME( "iface %p, name %s, users %p stub!\n", iface, debugstr_hstring(name), users );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager_SetPackageState( IPackageManager *iface, HSTRING name, PackageState state )
{
    FIXME("iface %p, name %s, state %d stub!\n", iface, debugstr_hstring(name), state);
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager_FindPackageByPackageFullName( IPackageManager *iface, HSTRING name, IPackage **package )
{
    TRACE( "iface %p, name %s, package %p.\n", iface, debugstr_hstring(name), package );
    return find_package( TRUE, NULL, name, package );
}

static HRESULT WINAPI package_manager_CleanupPackageForUserAsync( IPackageManager *iface, HSTRING name, HSTRING sid,
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    FIXME( "iface %p, name %s, sid %s, operation %p stub!\n", iface, debugstr_hstring(name), debugstr_hstring(sid), operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager_FindPackagesByPackageFamilyName( IPackageManager *iface, HSTRING family_name,
    IIterable_Package **packages )
{
    struct package_search search = { .all_users = TRUE, .by_family = TRUE, .family = family_name, .types = DEFAULT_TYPES };

    TRACE( "iface %p, family_name %s, packages %p.\n", iface, debugstr_hstring(family_name), packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager_FindPackagesByUserSecurityIdPackageFamilyName( IPackageManager *iface, HSTRING sid,
    HSTRING family_name, IIterable_Package **packages )
{
    struct package_search search = { .sid = sid, .by_family = TRUE, .family = family_name, .types = DEFAULT_TYPES };

    TRACE( "iface %p, sid %s, family_name %s, packages %p.\n", iface, debugstr_hstring(sid), debugstr_hstring(family_name), packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager_FindPackageByUserSecurityIdPackageFullName( IPackageManager *iface, HSTRING sid, HSTRING name, IPackage **package )
{
    TRACE( "iface %p, sid %s, name %s, package %p.\n", iface, debugstr_hstring(sid), debugstr_hstring(name), package );
    return find_package( FALSE, sid, name, package );
}

static const struct IPackageManagerVtbl package_manager_vtbl =
{
    package_manager_QueryInterface,
    package_manager_AddRef,
    package_manager_Release,
    /* IInspectable methods */
    package_manager_GetIids,
    package_manager_GetRuntimeClassName,
    package_manager_GetTrustLevel,
    /* IPackageManager methods */
    package_manager_AddPackageAsync,
    package_manager_UpdatePackageAsync,
    package_manager_RemovePackageAsync,
    package_manager_StagePackageAsync,
    package_manager_RegisterPackageAsync,
    package_manager_FindPackages,
    package_manager_FindPackagesByUserSecurityId,
    package_manager_FindPackagesByNamePublisher,
    package_manager_FindPackagesByUserSecurityIdNamePublisher,
    package_manager_FindUsers,
    package_manager_SetPackageState,
    package_manager_FindPackageByPackageFullName,
    package_manager_CleanupPackageForUserAsync,
    package_manager_FindPackagesByPackageFamilyName,
    package_manager_FindPackagesByUserSecurityIdPackageFamilyName,
    package_manager_FindPackageByUserSecurityIdPackageFullName
};

DEFINE_IINSPECTABLE( package_manager2, IPackageManager2, struct package_manager, IPackageManager_iface );

static HRESULT WINAPI package_manager2_RemovePackageWithOptionsAsync( IPackageManager2 *iface, HSTRING name, RemovalOptions options,
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    FIXME( "iface %p, name %s, options %d, operation %p stub!\n", iface, debugstr_hstring(name), options, operation );
    return E_NOTIMPL;
}

static HRESULT WINAPI package_manager2_StagePackageWithOptionsAsync( IPackageManager2 *iface, IUriRuntimeClass *uri, IIterable_Uri *dependencies,
    DeploymentOptions options, IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    TRACE( "iface %p, uri %p, dependencies %p, options %d, operation %p\n", iface, uri, dependencies, options, operation );
    return start_install( uri, dependencies, options, TRUE, operation );
}

static HRESULT WINAPI package_manager2_RegisterPackageByFullNameAsync( IPackageManager2 *iface, HSTRING name, IIterable_HSTRING *dependencies,
    DeploymentOptions options, IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    TRACE( "iface %p, name %s, dependencies %p, options %d, operation %p.\n", iface, debugstr_hstring(name), dependencies, options, operation );
    if (dependencies) FIXME( "the dependencies are looked for by the package's manifest.\n" );
    return start_register( name, options, operation );
}

static HRESULT WINAPI package_manager2_FindPackagesWithPackageTypes( IPackageManager2 *iface, PackageTypes types, IIterable_Package **packages )
{
    struct package_search search = { .all_users = TRUE, .types = types };

    TRACE( "iface %p, types %#x, packages %p.\n", iface, types, packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager2_FindPackagesByUserSecurityIdWithPackageTypes( IPackageManager2 *iface, HSTRING sid,
    PackageTypes types, IIterable_Package **packages )
{
    struct package_search search = { .sid = sid, .types = types };

    TRACE( "iface %p, sid %s, types %#x, packages %p.\n", iface, debugstr_hstring(sid), types, packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager2_FindPackagesByNamePublisherWithPackageTypes( IPackageManager2 *iface, HSTRING name, HSTRING publisher,
    PackageTypes types, IIterable_Package **packages )
{
    struct package_search search = { .all_users = TRUE, .by_name = TRUE, .name = name, .publisher = publisher, .types = types };

    TRACE( "iface %p, name %s, publisher %s, types %#x, packages %p.\n", iface, debugstr_hstring(name), debugstr_hstring(publisher), types, packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager2_FindPackagesByUserSecurityIdNamePublisherWithPackageTypes( IPackageManager2 *iface, HSTRING sid, HSTRING name,
    HSTRING publisher, PackageTypes types, IIterable_Package **packages )
{
    struct package_search search = { .sid = sid, .by_name = TRUE, .name = name, .publisher = publisher, .types = types };

    TRACE( "iface %p, sid %s, name %s, publisher %s, types %#x, packages %p.\n", iface, debugstr_hstring(sid), debugstr_hstring(name), debugstr_hstring(publisher), types, packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager2_FindPackagesByPackageFamilyNameWithPackageTypes( IPackageManager2 *iface, HSTRING family_name, PackageTypes types,
   IIterable_Package **packages )
{
    struct package_search search = { .all_users = TRUE, .by_family = TRUE, .family = family_name, .types = types };

    TRACE( "iface %p, family_name %s, types %#x, packages %p.\n", iface, debugstr_hstring(family_name), types, packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager2_FindPackagesByUserSecurityIdPackageFamilyNameWithPackageTypes( IPackageManager2 *iface, HSTRING sid, HSTRING family_name,
    PackageTypes types, IIterable_Package **packages )
{
    struct package_search search = { .sid = sid, .by_family = TRUE, .family = family_name, .types = types };

    TRACE( "iface %p, sid %s, family_name %s, types %#x, packages %p.\n", iface, debugstr_hstring(sid), debugstr_hstring(family_name), types, packages );
    return find_packages( &search, packages );
}

static HRESULT WINAPI package_manager2_StageUserDataAsync( IPackageManager2 *iface, HSTRING name,
    IAsyncOperationWithProgress_DeploymentResult_DeploymentProgress **operation )
{
    FIXME( "iface %p, name %s, operation %p stub!\n", iface, debugstr_hstring(name), operation );
    return E_NOTIMPL;
}

static const struct IPackageManager2Vtbl package_manager2_vtbl =
{
    package_manager2_QueryInterface,
    package_manager2_AddRef,
    package_manager2_Release,
    /* IInspectable methods */
    package_manager2_GetIids,
    package_manager2_GetRuntimeClassName,
    package_manager2_GetTrustLevel,
    /* IPackageManager2 methods */
    package_manager2_RemovePackageWithOptionsAsync,
    package_manager2_StagePackageWithOptionsAsync,
    package_manager2_RegisterPackageByFullNameAsync,
    package_manager2_FindPackagesWithPackageTypes,
    package_manager2_FindPackagesByUserSecurityIdWithPackageTypes,
    package_manager2_FindPackagesByNamePublisherWithPackageTypes,
    package_manager2_FindPackagesByUserSecurityIdNamePublisherWithPackageTypes,
    package_manager2_FindPackagesByPackageFamilyNameWithPackageTypes,
    package_manager2_FindPackagesByUserSecurityIdPackageFamilyNameWithPackageTypes,
    package_manager2_StageUserDataAsync,
};

DEFINE_IINSPECTABLE( package_manager6, IPackageManager6, struct package_manager, IPackageManager_iface );

/* The staging and the provisioning calls of Windows 10 2004 and later: Office Click-to-Run stages its own packages through them.
 * The provisioning and the app installer calls fail with E_NOTIMPL for now (the caller sees an error it handles). */
#define PM6_FAIL( name, ... ) \
    static HRESULT WINAPI package_manager6_##name( IPackageManager6 *iface, __VA_ARGS__ ) \
    { \
        FIXME( "iface %p, " #name " stub!\n", iface ); \
        *operation = NULL; \
        return E_NOTIMPL; \
    }

static HRESULT WINAPI package_manager6_ProvisionPackageForAllUsersAsync( IPackageManager6 *iface, HSTRING family_name,
                                                                         async_operation **operation )
{
    TRACE( "iface %p, family_name %s.\n", iface, debugstr_hstring( family_name ) );
    return start_provision( family_name, operation );
}
PM6_FAIL( AddPackageByAppInstallerFileAsync, IUriRuntimeClass *uri, AddPackageByAppInstallerOptions options,
          IPackageVolume *volume, async_operation **operation )
PM6_FAIL( RequestAddPackageByAppInstallerFileAsync, IUriRuntimeClass *uri, AddPackageByAppInstallerOptions options,
          IPackageVolume *volume, async_operation **operation )
/* the three that name a package by Uri install it (stage.c); the volume, the optional packages and the related packages are
 * not honoured yet */
#define PM6_INSTALL( name, stage, ... ) \
    static HRESULT WINAPI package_manager6_##name( IPackageManager6 *iface, __VA_ARGS__ ) \
    { \
        TRACE( "iface %p, " #name ".\n", iface ); \
        return start_install( uri, dependencies, options, stage, operation ); \
    }
PM6_INSTALL( AddPackageToVolumeAndRelatedSetAsync, FALSE, IUriRuntimeClass *uri, IIterable_Uri *dependencies, DeploymentOptions options,
             IPackageVolume *volume, IIterable_HSTRING *optional_family_names, IIterable_Uri *uris_to_install,
             IIterable_Uri *related_uris, async_operation **operation )
PM6_INSTALL( StagePackageToVolumeAndRelatedSetAsync, TRUE, IUriRuntimeClass *uri, IIterable_Uri *dependencies, DeploymentOptions options,
             IPackageVolume *volume, IIterable_HSTRING *optional_family_names, IIterable_Uri *uris_to_install,
             IIterable_Uri *related_uris, async_operation **operation )
PM6_INSTALL( RequestAddPackageAsync, FALSE, IUriRuntimeClass *uri, IIterable_Uri *dependencies, DeploymentOptions options,
             IPackageVolume *volume, IIterable_HSTRING *optional_family_names, IIterable_Uri *related_uris,
             async_operation **operation )

static const struct IPackageManager6Vtbl package_manager6_vtbl =
{
    package_manager6_QueryInterface,
    package_manager6_AddRef,
    package_manager6_Release,
    /* IInspectable methods */
    package_manager6_GetIids,
    package_manager6_GetRuntimeClassName,
    package_manager6_GetTrustLevel,
    /* IPackageManager6 methods */
    package_manager6_ProvisionPackageForAllUsersAsync,
    package_manager6_AddPackageByAppInstallerFileAsync,
    package_manager6_RequestAddPackageByAppInstallerFileAsync,
    package_manager6_AddPackageToVolumeAndRelatedSetAsync,
    package_manager6_StagePackageToVolumeAndRelatedSetAsync,
    package_manager6_RequestAddPackageAsync,
};

struct package_manager_statics
{
    IActivationFactory IActivationFactory_iface;
    LONG ref;
};

static inline struct package_manager_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct package_manager_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct package_manager_statics *impl = impl_from_IActivationFactory( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IActivationFactory ))
    {
        *out = &impl->IActivationFactory_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct package_manager_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct package_manager_statics *impl = impl_from_IActivationFactory( iface );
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
    struct package_manager *impl;

    TRACE( "iface %p, instance %p.\n", iface, instance );

    if (!(impl = calloc( 1, sizeof(*impl) )))
    {
        *instance = NULL;
        return E_OUTOFMEMORY;
    }

    impl->IPackageManager_iface.lpVtbl = &package_manager_vtbl;
    impl->IPackageManager2_iface.lpVtbl = &package_manager2_vtbl;
    impl->IPackageManager6_iface.lpVtbl = &package_manager6_vtbl;
    impl->ref = 1;

    *instance = (IInspectable *)&impl->IPackageManager_iface;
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

static struct package_manager_statics package_manager_statics =
{
    {&factory_vtbl},
    1,
};

IActivationFactory *package_manager_factory = &package_manager_statics.IActivationFactory_iface;
