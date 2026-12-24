/*
 * Windows.ApplicationModel.AppInfo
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

#define WIDL_using_Windows_System
#include "private.h"
#include "appmodel.h"
#include "xmllite.h"
#include "shlwapi.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(model);

/* APPMODEL_ERROR_NO_APPLICATION: AppInfo.Current in a process without a package identity, measured on Windows 11 */
#define APPMODEL_NO_APPLICATION HRESULT_FROM_WIN32( 15703 )

static WCHAR *attribute_dup( IXmlReader *reader, const WCHAR *name )
{
    const WCHAR *value;

    if (IXmlReader_MoveToAttributeByName( reader, name, NULL ) != S_OK) return NULL;
    if (FAILED(IXmlReader_GetValue( reader, &value, NULL ))) return NULL;
    return wcsdup( value );
}

/* The DisplayName and Description attributes of Package/Applications/Application[@Id = app_id]/VisualElements in the manifest
 * of the package in the folder root (uap:VisualElements; the namespace is not checked) */
static void manifest_visual_elements( const WCHAR *root, const WCHAR *app_id, WCHAR **display_name, WCHAR **description )
{
    static const WCHAR *names[] = { L"Package", L"Applications", L"Application", L"VisualElements" };
    WCHAR path[MAX_PATH + 32], *id;
    IXmlReader *reader = NULL;
    IStream *stream = NULL;
    int depth = 0, match = 0;   /* match: how many of names lead to the current element */
    const WCHAR *local;
    XmlNodeType type;
    BOOL matched, done = FALSE;

    *display_name = *description = NULL;
    if (swprintf( path, ARRAY_SIZE(path), L"%s\\AppxManifest.xml", root ) < 0) return;
    if (FAILED(SHCreateStreamOnFileEx( path, STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, NULL, &stream ))) return;
    if (SUCCEEDED(CreateXmlReader( &IID_IXmlReader, (void **)&reader, NULL )) &&
        SUCCEEDED(IXmlReader_SetInput( reader, (IUnknown *)stream )))
    {
        while (!done && IXmlReader_Read( reader, &type ) == S_OK)
        {
            switch (type)
            {
            case XmlNodeType_Element:
                if (FAILED(IXmlReader_GetLocalName( reader, &local, NULL ))) break;
                matched = depth == match && match < ARRAY_SIZE(names) && !wcscmp( local, names[match] );
                if (matched && match == 2)
                {
                    id = attribute_dup( reader, L"Id" );
                    matched = id && !wcsicmp( id, app_id );
                    free( id );
                }
                if (matched && match == 3)
                {
                    *display_name = attribute_dup( reader, L"DisplayName" );
                    *description = attribute_dup( reader, L"Description" );
                    done = TRUE;
                    break;
                }
                IXmlReader_MoveToElement( reader );
                if (IXmlReader_IsEmptyElement( reader )) break;
                depth++;
                if (matched) match++;
                break;
            case XmlNodeType_EndElement:
                depth--;
                if (match > depth) match = depth;
                break;
            default:
                break;
            }
        }
    }
    if (reader) IXmlReader_Release( reader );
    IStream_Release( stream );
}

/* WineExplorer's shell, which says whose a notification is: the name of an application of an installed package, as its
 * manifest and resources have it, in the user's language */
HRESULT WINAPI WexApplicationName( const WCHAR *full_name, const WCHAR *app_id, WCHAR *name, UINT32 length )
{
    WCHAR root[MAX_PATH], *display_name = NULL, *description = NULL;
    UINT32 root_length = ARRAY_SIZE(root);
    HSTRING value = NULL;
    HRESULT hr;
    LONG err;

    TRACE( "full_name %s, app_id %s, name %p, length %u.\n", debugstr_w( full_name ), debugstr_w( app_id ), name, length );

    if (!length) return E_INVALIDARG;
    name[0] = 0;
    if ((err = GetPackagePathByFullName( full_name, &root_length, root ))) return HRESULT_FROM_WIN32( err );
    manifest_visual_elements( root, app_id, &display_name, &description );
    if (!display_name) hr = HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
    else hr = resource_package_string( root, display_name, &value );
    if (SUCCEEDED(hr))
    {
        lstrcpynW( name, WindowsGetStringRawBuffer( value, NULL ), length );
        if (!name[0]) hr = HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
    }
    WindowsDeleteString( value );
    free( display_name );
    free( description );
    return hr;
}

/* an attribute of the manifest with an ms-resource name resolved; none gives an empty string */
static HRESULT manifest_string( WCHAR *text, HSTRING *value )
{
    *value = NULL;
    if (!text) return S_OK;
    return resource_manifest_string( text, value );
}

struct app_display_info
{
    IAppDisplayInfo IAppDisplayInfo_iface;
    LONG ref;
    HSTRING display_name;
    HSTRING description;
};

static inline struct app_display_info *impl_from_IAppDisplayInfo( IAppDisplayInfo *iface )
{
    return CONTAINING_RECORD( iface, struct app_display_info, IAppDisplayInfo_iface );
}

static HRESULT WINAPI app_display_info_QueryInterface( IAppDisplayInfo *iface, REFIID iid, void **out )
{
    struct app_display_info *impl = impl_from_IAppDisplayInfo( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAppDisplayInfo ))
    {
        *out = &impl->IAppDisplayInfo_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI app_display_info_AddRef( IAppDisplayInfo *iface )
{
    struct app_display_info *impl = impl_from_IAppDisplayInfo( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI app_display_info_Release( IAppDisplayInfo *iface )
{
    struct app_display_info *impl = impl_from_IAppDisplayInfo( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        WindowsDeleteString( impl->display_name );
        WindowsDeleteString( impl->description );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI app_display_info_GetIids( IAppDisplayInfo *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI app_display_info_GetRuntimeClassName( IAppDisplayInfo *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_AppDisplayInfo,
                                wcslen( RuntimeClass_Windows_ApplicationModel_AppDisplayInfo ), class_name );
}

static HRESULT WINAPI app_display_info_GetTrustLevel( IAppDisplayInfo *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI app_display_info_get_DisplayName( IAppDisplayInfo *iface, HSTRING *value )
{
    struct app_display_info *impl = impl_from_IAppDisplayInfo( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl->display_name, value );
}

static HRESULT WINAPI app_display_info_get_Description( IAppDisplayInfo *iface, HSTRING *value )
{
    struct app_display_info *impl = impl_from_IAppDisplayInfo( iface );

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl->description, value );
}

static HRESULT WINAPI app_display_info_GetLogo( IAppDisplayInfo *iface, Size size, IRandomAccessStreamReference **value )
{
    FIXME( "iface %p, size %fx%f, value %p stub!\n", iface, size.Width, size.Height, value );
    return E_NOTIMPL;
}

static const struct IAppDisplayInfoVtbl app_display_info_vtbl =
{
    app_display_info_QueryInterface,
    app_display_info_AddRef,
    app_display_info_Release,
    /* IInspectable methods */
    app_display_info_GetIids,
    app_display_info_GetRuntimeClassName,
    app_display_info_GetTrustLevel,
    /* IAppDisplayInfo methods */
    app_display_info_get_DisplayName,
    app_display_info_get_Description,
    app_display_info_GetLogo,
};

struct app_info
{
    IAppInfo IAppInfo_iface;
    IAppInfo2 IAppInfo2_iface;
    LONG ref;
    HSTRING id;
    HSTRING aumid;
    HSTRING family_name;
    HSTRING display_name;
    HSTRING description;
};

static inline struct app_info *impl_from_IAppInfo( IAppInfo *iface )
{
    return CONTAINING_RECORD( iface, struct app_info, IAppInfo_iface );
}

static HRESULT WINAPI app_info_QueryInterface( IAppInfo *iface, REFIID iid, void **out )
{
    struct app_info *impl = impl_from_IAppInfo( iface );

    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IAppInfo ))
    {
        *out = &impl->IAppInfo_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }
    if (IsEqualGUID( iid, &IID_IAppInfo2 ))
    {
        *out = &impl->IAppInfo2_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI app_info_AddRef( IAppInfo *iface )
{
    struct app_info *impl = impl_from_IAppInfo( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI app_info_Release( IAppInfo *iface )
{
    struct app_info *impl = impl_from_IAppInfo( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    TRACE( "iface %p decreasing refcount to %lu.\n", iface, ref );

    if (!ref)
    {
        WindowsDeleteString( impl->id );
        WindowsDeleteString( impl->aumid );
        WindowsDeleteString( impl->family_name );
        WindowsDeleteString( impl->display_name );
        WindowsDeleteString( impl->description );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI app_info_GetIids( IAppInfo *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI app_info_GetRuntimeClassName( IAppInfo *iface, HSTRING *class_name )
{
    TRACE( "iface %p, class_name %p.\n", iface, class_name );
    return WindowsCreateString( RuntimeClass_Windows_ApplicationModel_AppInfo,
                                wcslen( RuntimeClass_Windows_ApplicationModel_AppInfo ), class_name );
}

static HRESULT WINAPI app_info_GetTrustLevel( IAppInfo *iface, TrustLevel *trust_level )
{
    FIXME( "iface %p, trust_level %p stub!\n", iface, trust_level );
    return E_NOTIMPL;
}

static HRESULT WINAPI app_info_get_Id( IAppInfo *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IAppInfo( iface )->id, value );
}

static HRESULT WINAPI app_info_get_AppUserModelId( IAppInfo *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IAppInfo( iface )->aumid, value );
}

static HRESULT WINAPI app_info_get_DisplayInfo( IAppInfo *iface, IAppDisplayInfo **value )
{
    struct app_info *impl = impl_from_IAppInfo( iface );
    struct app_display_info *info;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (!(info = calloc( 1, sizeof(*info) ))) return E_OUTOFMEMORY;
    info->IAppDisplayInfo_iface.lpVtbl = &app_display_info_vtbl;
    info->ref = 1;
    if (FAILED(hr = WindowsDuplicateString( impl->display_name, &info->display_name )) ||
        FAILED(hr = WindowsDuplicateString( impl->description, &info->description )))
    {
        IAppDisplayInfo_Release( &info->IAppDisplayInfo_iface );
        return hr;
    }
    *value = &info->IAppDisplayInfo_iface;
    return S_OK;
}

static HRESULT WINAPI app_info_get_PackageFamilyName( IAppInfo *iface, HSTRING *value )
{
    TRACE( "iface %p, value %p.\n", iface, value );
    if (!value) return E_POINTER;
    return WindowsDuplicateString( impl_from_IAppInfo( iface )->family_name, value );
}

static const struct IAppInfoVtbl app_info_vtbl =
{
    app_info_QueryInterface,
    app_info_AddRef,
    app_info_Release,
    /* IInspectable methods */
    app_info_GetIids,
    app_info_GetRuntimeClassName,
    app_info_GetTrustLevel,
    /* IAppInfo methods */
    app_info_get_Id,
    app_info_get_AppUserModelId,
    app_info_get_DisplayInfo,
    app_info_get_PackageFamilyName,
};

DEFINE_IINSPECTABLE( app_info2, IAppInfo2, struct app_info, IAppInfo_iface )

static HRESULT WINAPI app_info2_get_Package( IAppInfo2 *iface, IPackage **value )
{
    IPackageStatics *statics;
    HRESULT hr;

    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    *value = NULL;
    if (FAILED(hr = IActivationFactory_QueryInterface( package_factory, &IID_IPackageStatics, (void **)&statics ))) return hr;
    hr = IPackageStatics_get_Current( statics, value );
    IPackageStatics_Release( statics );
    return hr;
}

static const struct IAppInfo2Vtbl app_info2_vtbl =
{
    app_info2_QueryInterface,
    app_info2_AddRef,
    app_info2_Release,
    /* IInspectable methods */
    app_info2_GetIids,
    app_info2_GetRuntimeClassName,
    app_info2_GetTrustLevel,
    /* IAppInfo2 methods */
    app_info2_get_Package,
};

/* The application of the process: its id is the part of the AppUserModelId after '!', the package family name the part
 * before it, and the display name and description come from the application's VisualElements, not the package's Properties
 * (a Store app shows the former in its title bar: "Calculator", where the package is "Windows Calculator") */
static HRESULT app_info_create_current( IAppInfo **out )
{
    WCHAR aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH], *bang, *display_name = NULL, *description = NULL, root[MAX_PATH];
    UINT32 length = ARRAY_SIZE(aumid), root_length = ARRAY_SIZE(root);
    struct app_info *impl;
    HRESULT hr;

    if (GetCurrentApplicationUserModelId( &length, aumid ) || !(bang = wcschr( aumid, '!' ))) return APPMODEL_NO_APPLICATION;
    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IAppInfo_iface.lpVtbl = &app_info_vtbl;
    impl->IAppInfo2_iface.lpVtbl = &app_info2_vtbl;
    impl->ref = 1;

    if (!GetCurrentPackagePath( &root_length, root )) manifest_visual_elements( root, bang + 1, &display_name, &description );
    if (FAILED(hr = WindowsCreateString( aumid, wcslen( aumid ), &impl->aumid )) ||
        FAILED(hr = WindowsCreateString( bang + 1, wcslen( bang + 1 ), &impl->id )) ||
        FAILED(hr = WindowsCreateString( aumid, bang - aumid, &impl->family_name )) ||
        FAILED(hr = manifest_string( display_name, &impl->display_name )) ||
        FAILED(hr = manifest_string( description, &impl->description )))
    {
        IAppInfo_Release( &impl->IAppInfo_iface );
        impl = NULL;
    }
    TRACE( "%s: display name %s -> %s, hr %#lx.\n", debugstr_w( aumid ), debugstr_w( display_name ),
           impl ? debugstr_hstring( impl->display_name ) : "-", hr );
    free( display_name );
    free( description );
    *out = impl ? &impl->IAppInfo_iface : NULL;
    return hr;
}

struct app_info_statics
{
    IActivationFactory IActivationFactory_iface;
    IAppInfoStatics IAppInfoStatics_iface;
    LONG ref;
};

static inline struct app_info_statics *impl_from_IActivationFactory( IActivationFactory *iface )
{
    return CONTAINING_RECORD( iface, struct app_info_statics, IActivationFactory_iface );
}

static HRESULT WINAPI factory_QueryInterface( IActivationFactory *iface, REFIID iid, void **out )
{
    struct app_info_statics *impl = impl_from_IActivationFactory( iface );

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
    if (IsEqualGUID( iid, &IID_IAppInfoStatics ))
    {
        *out = &impl->IAppInfoStatics_iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI factory_AddRef( IActivationFactory *iface )
{
    struct app_info_statics *impl = impl_from_IActivationFactory( iface );
    ULONG ref = InterlockedIncrement( &impl->ref );
    TRACE( "iface %p increasing refcount to %lu.\n", iface, ref );
    return ref;
}

static ULONG WINAPI factory_Release( IActivationFactory *iface )
{
    struct app_info_statics *impl = impl_from_IActivationFactory( iface );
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

DEFINE_IINSPECTABLE( app_info_statics, IAppInfoStatics, struct app_info_statics, IActivationFactory_iface )

/* Measured on Windows 11 in a process without a package: E_POINTER for a NULL value, else 0x80073d57
 * (APPMODEL_ERROR_NO_APPLICATION) with the value left as it was */
static HRESULT WINAPI app_info_statics_get_Current( IAppInfoStatics *iface, IAppInfo **value )
{
    TRACE( "iface %p, value %p.\n", iface, value );

    if (!value) return E_POINTER;
    return app_info_create_current( value );
}

static HRESULT WINAPI app_info_statics_GetFromAppUserModelId( IAppInfoStatics *iface, HSTRING aumid, IAppInfo **result )
{
    FIXME( "iface %p, aumid %s, result %p stub!\n", iface, debugstr_hstring( aumid ), result );
    return E_NOTIMPL;
}

static HRESULT WINAPI app_info_statics_GetFromAppUserModelIdForUser( IAppInfoStatics *iface, IUser *user, HSTRING aumid,
                                                                     IAppInfo **result )
{
    FIXME( "iface %p, user %p, aumid %s, result %p stub!\n", iface, user, debugstr_hstring( aumid ), result );
    return E_NOTIMPL;
}

static const struct IAppInfoStaticsVtbl app_info_statics_vtbl =
{
    app_info_statics_QueryInterface,
    app_info_statics_AddRef,
    app_info_statics_Release,
    /* IInspectable methods */
    app_info_statics_GetIids,
    app_info_statics_GetRuntimeClassName,
    app_info_statics_GetTrustLevel,
    /* IAppInfoStatics methods */
    app_info_statics_get_Current,
    app_info_statics_GetFromAppUserModelId,
    app_info_statics_GetFromAppUserModelIdForUser,
};

static struct app_info_statics app_info_statics =
{
    {&factory_vtbl},
    {&app_info_statics_vtbl},
    1,
};

IActivationFactory *app_info_factory = &app_info_statics.IActivationFactory_iface;
