/* Installing a package for IPackageManager: AddPackageAsync, StagePackageAsync and their variants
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
#include "shlwapi.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

/*
 * The staging of a package is done by wexappx (the package installer of WineExplorer): it checks the signature and the block map,
 * extracts the package and records it in the catalog of the prefix. A staged application package is not the user's before it is
 * registered: the installed version goes on, and nothing but GetStagedPackagePathByFullName finds the staged one. A staged
 * framework is there for the packages that need it at once, other than on Windows. Only packages
 * a file Uri names are handled (a download is not done); the dependencies the caller lists are installed first, for the user
 * like the package itself, unless they are there already. DeploymentOptions_DevelopmentMode is refused here, as Windows refuses it in every
 * install and stage call; the development argument (wexappx's --development, which installs a package whose signature is not
 * trusted) is for a caller that allows unsigned packages explicitly, and none passes it yet.
 *
 * An added or a registered package takes the place of an older version, as on Windows.
 */

struct deployment_result
{
    IDeploymentResult IDeploymentResult_iface;
    LONG ref;
    HSTRING error_text;
    HRESULT extended_error;
    GUID activity_id;
};

static inline struct deployment_result *impl_from_IDeploymentResult( IDeploymentResult *iface )
{
    return CONTAINING_RECORD( iface, struct deployment_result, IDeploymentResult_iface );
}

static HRESULT WINAPI result_QueryInterface( IDeploymentResult *iface, REFIID iid, void **out )
{
    TRACE( "iface %p, iid %s, out %p.\n", iface, debugstr_guid( iid ), out );

    if (IsEqualGUID( iid, &IID_IUnknown ) ||
        IsEqualGUID( iid, &IID_IInspectable ) ||
        IsEqualGUID( iid, &IID_IAgileObject ) ||
        IsEqualGUID( iid, &IID_IDeploymentResult ))
    {
        *out = iface;
        IInspectable_AddRef( *out );
        return S_OK;
    }

    FIXME( "%s not implemented, returning E_NOINTERFACE.\n", debugstr_guid( iid ) );
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI result_AddRef( IDeploymentResult *iface )
{
    return InterlockedIncrement( &impl_from_IDeploymentResult( iface )->ref );
}

static ULONG WINAPI result_Release( IDeploymentResult *iface )
{
    struct deployment_result *impl = impl_from_IDeploymentResult( iface );
    ULONG ref = InterlockedDecrement( &impl->ref );

    if (!ref)
    {
        WindowsDeleteString( impl->error_text );
        free( impl );
    }
    return ref;
}

static HRESULT WINAPI result_GetIids( IDeploymentResult *iface, ULONG *iid_count, IID **iids )
{
    FIXME( "iface %p, iid_count %p, iids %p stub!\n", iface, iid_count, iids );
    return E_NOTIMPL;
}

static HRESULT WINAPI result_GetRuntimeClassName( IDeploymentResult *iface, HSTRING *class_name )
{
    return WindowsCreateString( RuntimeClass_Windows_Management_Deployment_DeploymentResult,
                                wcslen( RuntimeClass_Windows_Management_Deployment_DeploymentResult ), class_name );
}

static HRESULT WINAPI result_GetTrustLevel( IDeploymentResult *iface, TrustLevel *trust_level )
{
    *trust_level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI result_get_ErrorText( IDeploymentResult *iface, HSTRING *value )
{
    return WindowsDuplicateString( impl_from_IDeploymentResult( iface )->error_text, value );
}

static HRESULT WINAPI result_get_ActivityId( IDeploymentResult *iface, GUID *value )
{
    *value = impl_from_IDeploymentResult( iface )->activity_id;
    return S_OK;
}

static HRESULT WINAPI result_get_ExtendedErrorCode( IDeploymentResult *iface, HRESULT *value )
{
    *value = impl_from_IDeploymentResult( iface )->extended_error;
    return S_OK;
}

static const IDeploymentResultVtbl result_vtbl =
{
    result_QueryInterface,
    result_AddRef,
    result_Release,
    /* IInspectable methods */
    result_GetIids,
    result_GetRuntimeClassName,
    result_GetTrustLevel,
    /* IDeploymentResult methods */
    result_get_ErrorText,
    result_get_ActivityId,
    result_get_ExtendedErrorCode,
};

static HRESULT result_create( const WCHAR *text, HRESULT extended_error, IDeploymentResult **out )
{
    struct deployment_result *impl;
    HRESULT hr;

    if (!(impl = calloc( 1, sizeof(*impl) ))) return E_OUTOFMEMORY;
    impl->IDeploymentResult_iface.lpVtbl = &result_vtbl;
    impl->ref = 1;
    impl->extended_error = extended_error;
    CoCreateGuid( &impl->activity_id );
    if (FAILED(hr = WindowsCreateString( text, wcslen( text ), &impl->error_text )))
    {
        free( impl );
        return hr;
    }
    *out = &impl->IDeploymentResult_iface;
    return S_OK;
}

/* the job: what the thread pool thread needs, kept alive by the operation as its parameter */
struct install_job
{
    IUnknown IUnknown_iface;
    LONG ref;
    IUriRuntimeClass *uri;
    IVector_IInspectable *dependencies;   /* IUriRuntimeClass */
    async_operation *operation;           /* whose job this is; it keeps itself while it runs */
    BOOL stage;
    DeploymentOptions options;
    BOOL all_users;          /* provisioning: wexappx install --all-users, on the file the family name was staged from */
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    WCHAR full_name[PACKAGE_FULL_NAME_MAX_LENGTH + 1];   /* registration: wexappx register */
};

static inline struct install_job *impl_from_IUnknown( IUnknown *iface )
{
    return CONTAINING_RECORD( iface, struct install_job, IUnknown_iface );
}

static HRESULT WINAPI job_QueryInterface( IUnknown *iface, REFIID iid, void **out )
{
    if (IsEqualGUID( iid, &IID_IUnknown ))
    {
        *out = iface;
        IUnknown_AddRef( iface );
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI job_AddRef( IUnknown *iface )
{
    return InterlockedIncrement( &impl_from_IUnknown( iface )->ref );
}

static ULONG WINAPI job_Release( IUnknown *iface )
{
    struct install_job *job = impl_from_IUnknown( iface );
    ULONG ref = InterlockedDecrement( &job->ref );

    if (!ref)
    {
        if (job->uri) IUriRuntimeClass_Release( job->uri );
        if (job->dependencies) IVector_IInspectable_Release( job->dependencies );
        free( job );
    }
    return ref;
}

static const IUnknownVtbl job_vtbl = { job_QueryInterface, job_AddRef, job_Release };

/* runs wexappx, "install" on a file or "register" on a package full name; the output is the error text */
static HRESULT run_wexappx( const WCHAR *command, const WCHAR *path, const WCHAR *options, DWORD *exit_code, WCHAR **text )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE read = NULL, write = NULL;
    WCHAR *cmd;
    char buffer[2048];
    DWORD len = 0, got;
    size_t cmd_len = wcslen( path ) + wcslen( options ) + 32;
    HRESULT hr = S_OK;

    *text = NULL;
    if (!(cmd = malloc( cmd_len * sizeof(WCHAR) ))) return E_OUTOFMEMORY;
    swprintf( cmd, cmd_len, L"wexappx.exe %ls%ls \"%ls\"", command, options, path );

    if (!CreatePipe( &read, &write, &sa, 0 ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        free( cmd );
        return hr;
    }
    SetHandleInformation( read, HANDLE_FLAG_INHERIT, 0 );
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = write;
    si.hStdInput = GetStdHandle( STD_INPUT_HANDLE );

    TRACE( "running %s.\n", debugstr_w( cmd ) );
    if (!CreateProcessW( NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi ))
    {
        hr = HRESULT_FROM_WIN32( GetLastError() );
        CloseHandle( read );
        CloseHandle( write );
        free( cmd );
        return hr;
    }
    CloseHandle( write );
    while (len < sizeof(buffer) - 1 && ReadFile( read, buffer + len, sizeof(buffer) - 1 - len, &got, NULL ) && got) len += got;
    while (ReadFile( read, buffer, sizeof(buffer), &got, NULL ) && got) {}   /* drain: wexappx must not block on a full pipe */
    WaitForSingleObject( pi.hProcess, INFINITE );
    GetExitCodeProcess( pi.hProcess, exit_code );
    CloseHandle( pi.hProcess );
    CloseHandle( pi.hThread );
    CloseHandle( read );
    free( cmd );

    buffer[len] = 0;
    if ((*text = malloc( (len + 1) * sizeof(WCHAR) )))
        MultiByteToWideChar( CP_UTF8, 0, buffer, len + 1, *text, len + 1 );
    return hr;
}

/* The package file a family was installed from is remembered (HKCU\Software\WineExplorer\Appx\SourcePackages, by family name),
 * because provisioning names only the family: wexappx installs for every user from a package file, never from the files of
 * a user's own installation (the broker freezes the file the consent describes). */
static const WCHAR sources_key[] = L"Software\\WineExplorer\\Appx\\SourcePackages";

/* "Installed NAME_VERSION_ARCH_RESOURCE_PUBLISHERID", or "Staged " and that, is a line of wexappx's output, the first one but for
 * packages that are taken away: the family is NAME_PUBLISHERID */
static void remember_source( const WCHAR *text, const WCHAR *path )
{
    static const WCHAR *prefixes[] = { L"Installed ", L"Staged " };
    WCHAR family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    const WCHAR *name = NULL, *first, *last, *end;
    unsigned int i;
    HKEY key;

    for (; text && *text && !name; text = end + wcsspn( end, L"\r\n" ))
    {
        for (i = 0; i < ARRAY_SIZE(prefixes) && !name; i++)
            if (!wcsncmp( text, prefixes[i], wcslen( prefixes[i] ) )) name = text + wcslen( prefixes[i] );
        end = text + wcscspn( text, L"\r\n" );
    }
    if (!name) return;
    end = name + wcscspn( name, L"\r\n" );
    first = wcschr( name, '_' );
    for (last = end; last > name && *last != '_'; last--) ;
    if (!first || first >= end || last <= first || last >= end) return;
    if (swprintf( family, ARRAY_SIZE(family), L"%.*ls%.*ls", (int)(first - name), name, (int)(end - last), last ) < 0) return;
    if (RegCreateKeyExW( HKEY_CURRENT_USER, sources_key, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL )) return;
    RegSetValueExW( key, family, 0, REG_SZ, (const BYTE *)path, (wcslen( path ) + 1) * sizeof(WCHAR) );
    RegCloseKey( key );
}

static BOOL find_source( const WCHAR *family, WCHAR *path, DWORD len )
{
    DWORD size = len * sizeof(WCHAR), type;
    HKEY key;
    BOOL found;

    if (RegOpenKeyExW( HKEY_CURRENT_USER, sources_key, 0, KEY_QUERY_VALUE, &key )) return FALSE;
    found = !RegQueryValueExW( key, family, NULL, &type, (BYTE *)path, &size ) && type == REG_SZ;
    RegCloseKey( key );
    return found && GetFileAttributesW( path ) != INVALID_FILE_ATTRIBUTES;
}

static HRESULT path_from_uri( IUriRuntimeClass *uri, WCHAR path[MAX_PATH] )
{
    DWORD size = MAX_PATH;
    HSTRING abs_uri = NULL;
    HRESULT hr;

    if (FAILED(hr = IUriRuntimeClass_get_AbsoluteUri( uri, &abs_uri ))) return hr;
    hr = PathCreateFromUrlW( WindowsGetStringRawBuffer( abs_uri, NULL ), path, &size, 0 );
    WindowsDeleteString( abs_uri );
    if (SUCCEEDED(hr)) return S_OK;
    FIXME( "only a file Uri can be installed.\n" );
    return HRESULT_FROM_WIN32( ERROR_NOT_SUPPORTED );
}

/* ponytail: one step for each package; wexappx does not say how far it is within one */
static void report_progress( struct install_job *job, UINT32 percentage )
{
    async_operation *operation = ReadPointerAcquire( (void **)&job->operation );

    if (operation) async_deployment_report( operation, percentage );
}

static HRESULT hr_from_exit_code( DWORD exit_code )
{
    if (!exit_code) return S_OK;
    /* the errors of a deployment are its exit code (a higher version is there, the package is in use, ...) */
    if (exit_code >= ERROR_INSTALL_OPEN_PACKAGE_FAILED && exit_code < ERROR_INSTALL_OPEN_PACKAGE_FAILED + 100) return HRESULT_FROM_WIN32( exit_code );
    return HRESULT_FROM_WIN32( ERROR_INSTALL_FAILURE );
}

/* one package that the caller says the package needs; the same or a higher version may be there already */
static HRESULT install_dependency( IInspectable *item, WCHAR **text )
{
    IUriRuntimeClass *uri;
    WCHAR path[MAX_PATH];
    DWORD exit_code = 0;
    HRESULT hr;

    if (FAILED(hr = IInspectable_QueryInterface( item, &IID_IUriRuntimeClass, (void **)&uri ))) return hr;
    hr = path_from_uri( uri, path );
    IUriRuntimeClass_Release( uri );
    if (FAILED(hr) || FAILED(hr = run_wexappx( L"install", path, L"", &exit_code, text ))) return hr;
    TRACE( "%s: exit code %lu, output %s.\n", debugstr_w( path ), exit_code, debugstr_w( *text ) );
    if (exit_code == ERROR_PACKAGE_ALREADY_EXISTS || exit_code == ERROR_INSTALL_PACKAGE_DOWNGRADE) return S_OK;
    return hr_from_exit_code( exit_code );
}

/* A provisioning that cannot be done here, though nothing is wrong with the package and nobody has refused it (the file it was
 * staged from is gone, or there is no elevation): on Windows it works, from the staged package itself. The caller gets the
 * error; the user at least gets the package that was staged for him. */
static void register_family( const WCHAR *family, const char *why )
{
    DWORD exit_code = 0;
    WCHAR *text = NULL;

    WARN( "%s is not provisioned for every user (%s); what is staged of it is registered for this user.\n", debugstr_w( family ), why );
    if (SUCCEEDED(run_wexappx( L"register", family, L"", &exit_code, &text )))
        TRACE( "wexappx exit code %lu, output %s.\n", exit_code, debugstr_w( text ) );
    free( text );
}

static HRESULT install_callback( IUnknown *invoker, IUnknown *param, PROPVARIANT *result, BOOL called_async )
{
    struct install_job *job = impl_from_IUnknown( param );
    WCHAR path[MAX_PATH], options[64], *text = NULL;
    IDeploymentResult *deployment;
    DWORD exit_code = 0;
    UINT32 i, count = 0;
    HRESULT hr;

    if (!called_async) return STATUS_PENDING;

    if (job->full_name[0]) wcscpy( path, job->full_name );
    else if (job->family[0])
    {
        if (!find_source( job->family, path, ARRAY_SIZE(path) ))
        {
            register_family( job->family, "its package file is not known or gone" );
            hr = HRESULT_FROM_WIN32( ERROR_NOT_FOUND );
            if (SUCCEEDED(result_create( L"the package file this family was installed from is not known (or is gone)", hr,
                                         &deployment )))
            {
                result->vt = VT_UNKNOWN;
                result->punkVal = (IUnknown *)deployment;
            }
            return hr;
        }
    }
    else
    {
        if (FAILED(hr = path_from_uri( job->uri, path ))) return hr;
    }

    if (job->dependencies) IVector_IInspectable_get_Size( job->dependencies, &count );
    for (i = 0; i < count; i++)
    {
        IInspectable *item;

        if (FAILED(hr = IVector_IInspectable_GetAt( job->dependencies, i, &item ))) return hr;
        report_progress( job, 100 * i / (count + 1) );
        hr = install_dependency( item, &text );
        IInspectable_Release( item );
        if (FAILED(hr))
        {
            if (SUCCEEDED(result_create( text ? text : L"", hr, &deployment )))
            {
                result->vt = VT_UNKNOWN;
                result->punkVal = (IUnknown *)deployment;
            }
            free( text );
            return hr;
        }
        free( text );
        text = NULL;
    }

    swprintf( options, ARRAY_SIZE(options), L"%ls%ls%ls%ls", job->all_users ? L" --all-users" : L"", job->stage ? L" --beside" : L"",
              job->options & DeploymentOptions_ForceUpdateFromAnyVersion ? L" --any-version" : L"",
              job->options & (DeploymentOptions_ForceApplicationShutdown | DeploymentOptions_ForceTargetApplicationShutdown)
              ? L" --end-programs" : L"" );
    report_progress( job, 100 * count / (count + 1) );
    if (FAILED(hr = run_wexappx( job->full_name[0] ? L"register" : L"install", path, options, &exit_code, &text ))) return hr;
    if (!exit_code) report_progress( job, 100 );
    TRACE( "wexappx exit code %lu, output %s.\n", exit_code, debugstr_w( text ) );

    if (!exit_code && !job->all_users && !job->full_name[0]) remember_source( text, path );
    if (exit_code == ERROR_ELEVATION_REQUIRED && job->all_users) register_family( job->family, "elevation is not available" );
    if (exit_code == ERROR_INSTALL_PACKAGE_NOT_FOUND && job->full_name[0]) hr = HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND );   /* it is not staged */
    else hr = hr_from_exit_code( exit_code );
    if (SUCCEEDED(result_create( text ? text : L"", hr, &deployment )))
    {
        result->vt = VT_UNKNOWN;
        result->punkVal = (IUnknown *)deployment;
    }
    free( text );
    return hr;
}

/* the caller's list is read now: it belongs to the caller's thread */
static HRESULT copy_uris( IIterable_Uri *uris, IVector_IInspectable **out )
{
    /* only an IVector_IInspectable is used of it */
    static const struct vector_iids iids = { &IID_IUnknown, &IID_IUnknown, &IID_IUnknown, &IID_IUnknown };
    IIterator_Uri *iterator;
    boolean has_current;
    HRESULT hr;

    *out = NULL;
    if (!uris) return S_OK;
    if (FAILED(hr = vector_inspectable_create( &iids, out ))) return hr;
    if (FAILED(hr = IIterable_Uri_First( uris, &iterator ))) return hr;
    for (hr = IIterator_Uri_get_HasCurrent( iterator, &has_current ); SUCCEEDED(hr) && has_current; hr = IIterator_Uri_MoveNext( iterator, &has_current ))
    {
        IUriRuntimeClass *uri;

        if (FAILED(hr = IIterator_Uri_get_Current( iterator, &uri ))) break;
        hr = IVector_IInspectable_Append( *out, (IInspectable *)uri );
        IUriRuntimeClass_Release( uri );
        if (FAILED(hr)) break;
    }
    IIterator_Uri_Release( iterator );
    return hr;
}

HRESULT start_install( IUriRuntimeClass *uri, IIterable_Uri *dependencies, DeploymentOptions options, BOOL stage, async_operation **out )
{
    struct install_job *job;
    HRESULT hr;

    *out = NULL;
    if (!uri) return E_INVALIDARG;
    /* development mode is for the registration calls only: every install and stage call refuses it on Windows 11
     * (tests/uwp/deployment-options in WineExplorer, 64 and 32 bit) */
    if (options & DeploymentOptions_DevelopmentMode) return E_INVALIDARG;
    if (!(job = calloc( 1, sizeof(*job) ))) return E_OUTOFMEMORY;
    job->IUnknown_iface.lpVtbl = &job_vtbl;
    job->ref = 1;
    IUriRuntimeClass_AddRef( (job->uri = uri) );
    job->stage = stage;
    job->options = options;
    if (FAILED(hr = copy_uris( dependencies, &job->dependencies )))
    {
        IUnknown_Release( &job->IUnknown_iface );
        return hr;
    }

    hr = async_deployment_create( NULL, &job->IUnknown_iface, install_callback, out );
    if (SUCCEEDED(hr)) WritePointerRelease( (void **)&job->operation, *out );
    IUnknown_Release( &job->IUnknown_iface );
    return hr;
}

/* a package's full name or family name goes into a command line: letters, digits, '.', '_' and '-', and not like an option */
static BOOL is_package_name( const WCHAR *name, UINT32 len, UINT32 max_len )
{
    UINT32 i;

    if (!len || len > max_len || name[0] == '-') return FALSE;
    for (i = 0; i < len; i++)
        if (!((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'a' && name[i] <= 'z') || (name[i] >= 'A' && name[i] <= 'Z') ||
              name[i] == '.' || name[i] == '_' || name[i] == '-'))
            return FALSE;
    return TRUE;
}

/* RegisterPackageByFullNameAsync: a staged package becomes the installed one */
HRESULT start_register( HSTRING full_name, DeploymentOptions options, async_operation **out )
{
    struct install_job *job;
    const WCHAR *name;
    UINT32 len;
    HRESULT hr;

    *out = NULL;
    name = WindowsGetStringRawBuffer( full_name, &len );
    if (!is_package_name( name, len, PACKAGE_FULL_NAME_MAX_LENGTH )) return E_INVALIDARG;
    if (!(job = calloc( 1, sizeof(*job) ))) return E_OUTOFMEMORY;
    job->IUnknown_iface.lpVtbl = &job_vtbl;
    job->ref = 1;
    job->options = options;
    memcpy( job->full_name, name, len * sizeof(WCHAR) );

    hr = async_deployment_create( NULL, &job->IUnknown_iface, install_callback, out );
    IUnknown_Release( &job->IUnknown_iface );
    return hr;
}

/* ProvisionPackageForAllUsersAsync: the package of that family, which was installed from a file, is installed for every user
 * (wexappx install --all-users, which asks an administrator's consent through the elevation broker) */
HRESULT start_provision( HSTRING family_name, async_operation **out )
{
    struct install_job *job;
    const WCHAR *family;
    UINT32 len;
    HRESULT hr;

    *out = NULL;
    family = WindowsGetStringRawBuffer( family_name, &len );
    if (!is_package_name( family, len, PACKAGE_FAMILY_NAME_MAX_LENGTH )) return E_INVALIDARG;
    if (!(job = calloc( 1, sizeof(*job) ))) return E_OUTOFMEMORY;
    job->IUnknown_iface.lpVtbl = &job_vtbl;
    job->ref = 1;
    job->all_users = TRUE;
    memcpy( job->family, family, len * sizeof(WCHAR) );

    hr = async_deployment_create( NULL, &job->IUnknown_iface, install_callback, out );
    if (SUCCEEDED(hr)) WritePointerRelease( (void **)&job->operation, *out );
    IUnknown_Release( &job->IUnknown_iface );
    return hr;
}
