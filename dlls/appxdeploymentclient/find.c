/* Searches of Windows.Management.Deployment.PackageManager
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
#include "appmodel.h"
#include "sddl.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

/*
 * Which packages there are is kernelbase's answer (the one reader of the catalogs), and a Package is an object of
 * windows.applicationmodel; here is only what the package manager adds: who may ask, and the filters. All as measured on
 * Windows 11 (WineExplorer tests/uwp/staged).
 */

static WCHAR *(WINAPI *p__wine_package_full_names)(void);
static HRESULT (WINAPI *pWexPackageCreate)( const WCHAR *full_name, IPackage **package );

static BOOL CALLBACK load_functions( INIT_ONCE *once, void *param, void **context )
{
    HMODULE module;

    p__wine_package_full_names = (void *)GetProcAddress( GetModuleHandleW( L"kernelbase.dll" ), "__wine_package_full_names" );
    /* stays loaded: its objects are the program's */
    if ((module = LoadLibraryW( L"windows.applicationmodel.dll" )))
        pWexPackageCreate = (void *)GetProcAddress( module, "WexPackageCreate" );
    if (!p__wine_package_full_names || !pWexPackageCreate) ERR( "a function is missing.\n" );
    return TRUE;
}

static BOOL functions_loaded(void)
{
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

    InitOnceExecuteOnce( &once, load_functions, NULL, NULL );
    return p__wine_package_full_names && pWexPackageCreate;
}

static BOOL is_administrator(void)
{
    BYTE buffer[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof(buffer);
    BOOL member = FALSE;

    return CreateWellKnownSid( WinBuiltinAdministratorsSid, NULL, buffer, &size ) && CheckTokenMembership( NULL, buffer, &member ) && member;
}

static BOOL is_own_sid( SID *sid )
{
    BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE token;
    DWORD size;
    BOOL ret;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    ret = GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &size ) && EqualSid( ((TOKEN_USER *)buffer)->User.Sid, sid );
    CloseHandle( token );
    return ret;
}

/* everybody may ask for the own packages; those of all users and of another one are for administrators */
static HRESULT check_user( BOOL all_users, HSTRING user )
{
    SID *sid;
    BOOL own;

    if (all_users) return is_administrator() ? S_OK : E_ACCESSDENIED;
    if (!WindowsGetStringLen( user )) return S_OK;
    if (!ConvertStringSidToSidW( WindowsGetStringRawBuffer( user, NULL ), (PSID *)&sid )) return HRESULT_FROM_WIN32( ERROR_INVALID_SID );
    own = is_own_sid( sid );
    LocalFree( sid );
    if (own) return S_OK;
    if (is_administrator()) FIXME( "the packages of %s are not known here.\n", debugstr_hstring( user ) );
    return E_ACCESSDENIED;
}

/* what can be told from the full name, before the package is read */
static BOOL name_matches( const struct package_search *search, const WCHAR *full_name )
{
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    UINT32 length = ARRAY_SIZE(family);

    if (search->by_family)
        return !PackageFamilyNameFromFullName( full_name, &length, family ) &&
               !wcsicmp( family, WindowsGetStringRawBuffer( search->family, NULL ) );
    if (search->by_name)
    {
        const WCHAR *name = WindowsGetStringRawBuffer( search->name, &length );

        return !wcsnicmp( full_name, name, length ) && full_name[length] == '_';
    }
    return TRUE;
}

static BOOL package_matches( const struct package_search *search, IPackage *package )
{
    boolean framework = FALSE;
    INT32 order = 1;

    IPackage_get_IsFramework( package, &framework );
    if (!(search->types & (framework ? PackageTypes_Framework : PackageTypes_Main))) return FALSE;
    if (search->by_name)
    {
        HSTRING publisher;
        IPackageId *id;

        /* this one with the case of its letters */
        if (FAILED(IPackage_get_Id( package, &id ))) return FALSE;
        if (SUCCEEDED(IPackageId_get_Publisher( id, &publisher )))
        {
            WindowsCompareStringOrdinal( publisher, search->publisher, &order );
            WindowsDeleteString( publisher );
        }
        IPackageId_Release( id );
        return !order;
    }
    return TRUE;
}

HRESULT find_packages( const struct package_search *search, IIterable_Package **packages )
{
    static const struct vector_iids iids =
    {
        &IID_IIterable_Package, &IID_IIterator_Package, &IID_IVector_Package, &IID_IVectorView_Package,
    };
    IVector_IInspectable *vector;
    WCHAR *names, *name;
    IPackage *package;
    HRESULT hr;

    if (!packages) return E_POINTER;
    *packages = NULL;
    if (search->by_family && !WindowsGetStringLen( search->family )) return E_INVALIDARG;
    if (search->by_name && (!WindowsGetStringLen( search->name ) || !WindowsGetStringLen( search->publisher ))) return E_INVALIDARG;
    if (FAILED(hr = check_user( search->all_users, search->sid ))) return hr;
    if (!functions_loaded()) return E_NOTIMPL;

    if (FAILED(hr = vector_inspectable_create( &iids, &vector ))) return hr;
    if (!(names = p__wine_package_full_names())) hr = E_OUTOFMEMORY;
    for (name = names; SUCCEEDED(hr) && *name; name += wcslen( name ) + 1)
    {
        /* one that cannot be read, or is removed at this moment, is no package */
        if (!name_matches( search, name ) || FAILED(pWexPackageCreate( name, &package ))) continue;
        if (package_matches( search, package )) hr = IVector_IInspectable_Append( vector, (IInspectable *)package );
        IPackage_Release( package );
    }
    HeapFree( GetProcessHeap(), 0, names );
    if (SUCCEEDED(hr)) hr = IVector_IInspectable_QueryInterface( vector, &IID_IIterable_Package, (void **)packages );
    IVector_IInspectable_Release( vector );
    return hr;
}

/* one that is not there gives no error and no package, a name that is none as well */
HRESULT find_package( BOOL all_users, HSTRING sid, HSTRING full_name, IPackage **package )
{
    WCHAR *names, *name;
    HRESULT hr;

    if (!package) return E_POINTER;
    *package = NULL;
    if (!WindowsGetStringLen( full_name )) return E_INVALIDARG;
    if (FAILED(hr = check_user( all_users, sid ))) return hr;
    if (!functions_loaded()) return E_NOTIMPL;
    if (!(names = p__wine_package_full_names())) return E_OUTOFMEMORY;
    for (name = names; *name; name += wcslen( name ) + 1)
        if (!wcsicmp( name, WindowsGetStringRawBuffer( full_name, NULL ) )) break;
    if (*name && (hr = pWexPackageCreate( name, package )) != E_OUTOFMEMORY) hr = S_OK;
    HeapFree( GetProcessHeap(), 0, names );
    return hr;
}
