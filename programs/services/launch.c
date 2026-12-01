/*
 * WineExplorer system tier: the session's service manager starts what session 0's services launch (B216 step 2)
 *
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

/* docs/SESSION0_USER_LAUNCH.md (WineExplorer). In a user's session, this service manager (with the session's system
 * role) registers with its server as the one that collects session 0's launches (C1), takes each, and starts it
 * suspended as the session's user:
 * - the image only from the trees the user's prefix shares with the machine root (Windows, Program Files, ProgramData,
 *   Public) and only the file session 0 named (its file index and size); otherwise 2;
 * - the user's own logon token from the server (C3), never anything session 0 described;
 * - the environment built from that token (CreateEnvironmentBlock): nothing of the service's environment passes;
 * - the working directory asked for when it is in a shared tree, else the user's profile directory;
 * - on the session's own desktop, WinSta0\Default.
 * Session 0 resumes it (or has it ended) once it holds the handles. */

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include <windows.h>
#include <winsvc.h>
#include <winternl.h>
#include <userenv.h>

#include "wine/debug.h"
#include "wine/server.h"
#include "wine/condrv.h"
#include "wine/wex_session0.h"
#include "services.h"

WINE_DEFAULT_DEBUG_CHANNEL(service);

#define LAUNCH_BUFFER (sizeof(struct wex_x_launch_req) + 3 * 32768 * sizeof(WCHAR))

/* is path (absolute, normalized) inside the folder the variable names? */
static BOOL path_under( const WCHAR *path, const WCHAR *var )
{
    WCHAR dir[MAX_PATH];
    DWORD len = ExpandEnvironmentStringsW( var, dir, ARRAY_SIZE(dir) );

    if (!len || len > ARRAY_SIZE(dir) || dir[0] == '%') return FALSE;
    len = wcslen( dir );
    while (len && dir[len - 1] == '\\') dir[--len] = 0;
    return len && !wcsnicmp( path, dir, len ) && path[len] == '\\';
}

/* a user's prefix links these to the machine root, so a path inside them is the same file on both sides */
static BOOL path_shared( const WCHAR *path )
{
    return path_under( path, L"%SystemRoot%" ) || path_under( path, L"%ProgramFiles%" ) ||
           path_under( path, L"%ProgramFiles(x86)%" ) || path_under( path, L"%ProgramData%" ) ||
           path_under( path, L"%PUBLIC%" );
}

/* a string of the request (bytes, not terminated) as a full, normalized path; FALSE if it is none */
static BOOL take_path( const char *src, unsigned int len, WCHAR *out, DWORD out_len )
{
    WCHAR raw[MAX_PATH];
    const WCHAR *p = raw;
    DWORD n;

    if (!len || len / sizeof(WCHAR) >= ARRAY_SIZE(raw)) return FALSE;
    memcpy( raw, src, len );
    raw[len / sizeof(WCHAR)] = 0;
    if (!wcsncmp( p, L"\\??\\", 4 )) p += 4;
    if (!((p[0] | 0x20) >= 'a' && (p[0] | 0x20) <= 'z' && p[1] == ':' && p[2] == '\\')) return FALSE;
    n = GetFullPathNameW( p, out_len, out, NULL );
    return n && n < out_len;
}

/* the file session 0 named: its index and size, when session 0 could say them */
static NTSTATUS check_image( const WCHAR *path, const struct wex_x_launch_req *req )
{
    FILE_INTERNAL_INFORMATION internal;
    IO_STATUS_BLOCK io;
    LARGE_INTEGER size;
    NTSTATUS status = STATUS_SUCCESS;
    HANDLE file;

    file = CreateFileW( path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_EXISTING, 0, NULL );
    if (file == INVALID_HANDLE_VALUE) return STATUS_OBJECT_NAME_NOT_FOUND;
    if (req->file_id)
    {
        if (NtQueryInformationFile( file, &io, &internal, sizeof(internal), FileInternalInformation ) ||
            (ULONGLONG)internal.IndexNumber.QuadPart != req->file_id ||
            !GetFileSizeEx( file, &size ) || (ULONGLONG)size.QuadPart != req->file_size)
            status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    CloseHandle( file );
    return status;
}

/* a variable of an environment block (NULL when absent) */
static const WCHAR *env_value( const WCHAR *env, const WCHAR *name )
{
    size_t len = wcslen( name );

    for (; env && *env; env += wcslen( env ) + 1)
        if (!wcsnicmp( env, name, len ) && env[len] == '=') return env + len + 1;
    return NULL;
}

static void env_set( void **env, const WCHAR *name, const WCHAR *value )
{
    UNICODE_STRING n, v;

    RtlInitUnicodeString( &n, name );
    RtlInitUnicodeString( &v, value );
    RtlSetEnvironmentVariable( (WCHAR **)env, &n, &v );
}

/* The user's profile variables, as ntdll gives the user's own programs (the profiles directory and the session
 * user's name, which the user's server gives): only those the block lacks (CreateEnvironmentBlock names the profile
 * through LookupAccountSid, which can fail here for the session's account) */
static void env_add_profile( void **env, const WCHAR *user )
{
    WCHAR dir[MAX_PATH], profile[MAX_PATH], buf[MAX_PATH + 32];
    DWORD len = ARRAY_SIZE(dir);

    if (!user[0] || env_value( *env, L"USERPROFILE" ) || !GetProfilesDirectoryW( dir, &len )) return;
    /* the profile list keeps it as REG_EXPAND_SZ (%SystemDrive%\users) */
    len = ExpandEnvironmentStringsW( dir, profile, ARRAY_SIZE(profile) );
    if (!len || len > ARRAY_SIZE(profile) || profile[0] == '%') return;
    if (wcslen( profile ) + 1 + wcslen( user ) >= ARRAY_SIZE(profile)) return;
    wcscat( profile, L"\\" );
    wcscat( profile, user );
    if (!env_value( *env, L"USERNAME" )) env_set( env, L"USERNAME", user );
    env_set( env, L"USERPROFILE", profile );
    if (profile[1] == ':')
    {
        WCHAR drive[3] = { profile[0], ':', 0 };
        env_set( env, L"HOMEDRIVE", drive );
        env_set( env, L"HOMEPATH", profile + 2 );
    }
    swprintf( buf, ARRAY_SIZE(buf), L"%s\\AppData\\Roaming", profile );
    env_set( env, L"APPDATA", buf );
    swprintf( buf, ARRAY_SIZE(buf), L"%s\\AppData\\Local", profile );
    env_set( env, L"LOCALAPPDATA", buf );
}

static BOOL is_dir( const WCHAR *path )
{
    DWORD attrs = GetFileAttributesW( path );
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

/* a directory in a shared tree: the same in this process's view as in the user's */
static BOOL dir_exists_shared( const WCHAR *path )
{
    return is_dir( path );
}

/* a C: directory in the user's view: its user prefix's drive_c, through the prefix the server gave (Z: is the Unix
 * root in both views); this process's own C: is the machine root's */
static BOOL dir_exists_user( const WCHAR *prefix, const WCHAR *path )
{
    WCHAR unix_view[MAX_PATH * 2];
    size_t i, n;

    if (!prefix[0] || prefix[0] != '/' || (path[0] | 0x20) != 'c' || path[1] != ':' || path[2] != '\\') return FALSE;
    if (wcslen( prefix ) + wcslen( path ) + 16 >= ARRAY_SIZE(unix_view)) return FALSE;
    n = swprintf( unix_view, ARRAY_SIZE(unix_view), L"Z:%s\\drive_c%s", prefix, path + 2 );
    for (i = 0; i < n; i++) if (unix_view[i] == '/') unix_view[i] = '\\';
    return is_dir( unix_view );
}

/* the start, as kernelbase's CreateProcessAsUser would make it but with the working directory in the user's view
 * (kernelbase checks it in this process's view) and the launch's id, for which the server gives the child the
 * session's Unix environment; suspended */
static NTSTATUS create_user_process( const WCHAR *image, const WCHAR *cmdline, const WCHAR *cwd, void *env,
                                     const struct wex_x_launch_req *req, unsigned int id, HANDLE token, DWORD *pid )
{
    RTL_USER_PROCESS_PARAMETERS *params = NULL;
    UNICODE_STRING imageW, cmdlineW, cwdW, desktopW, nt_image;
    PS_CREATE_INFO create_info;
    PS_ATTRIBUTE_LIST *attr;
    CLIENT_ID client_id;
    HANDLE process = 0, thread = 0;
    NTSTATUS status;
    unsigned int n = 0;

    if (!RtlDosPathNameToNtPathName_U( image, &nt_image, NULL, NULL )) return STATUS_OBJECT_PATH_NOT_FOUND;
    RtlInitUnicodeString( &imageW, image );
    RtlInitUnicodeString( &cmdlineW, cmdline );
    RtlInitUnicodeString( &cwdW, cwd );
    RtlInitUnicodeString( &desktopW, L"WinSta0\\Default" );
    if ((status = RtlCreateProcessParametersEx( &params, &imageW, NULL, &cwdW, &cmdlineW, env, &imageW, &desktopW,
                                                NULL, NULL, PROCESS_PARAMS_FLAG_NORMALIZED )))
    {
        RtlFreeUnicodeString( &nt_image );
        return status;
    }
    if (req->show_set)
    {
        params->dwFlags |= STARTF_USESHOWWINDOW;
        params->wShowWindow = req->show;
    }
    params->ConsoleHandle = (req->flags & WEX_LAUNCH_NO_WINDOW) ? CONSOLE_HANDLE_ALLOC_NO_WINDOW : CONSOLE_HANDLE_ALLOC;

    if (!(attr = calloc( 1, offsetof( PS_ATTRIBUTE_LIST, Attributes[4] ))))
    {
        RtlDestroyProcessParameters( params );
        RtlFreeUnicodeString( &nt_image );
        return STATUS_NO_MEMORY;
    }
    attr->Attributes[n].Attribute = PS_ATTRIBUTE_IMAGE_NAME;
    attr->Attributes[n].Size = nt_image.Length;
    attr->Attributes[n].ValuePtr = nt_image.Buffer;
    n++;
    attr->Attributes[n].Attribute = PS_ATTRIBUTE_TOKEN;
    attr->Attributes[n].Size = sizeof(token);
    attr->Attributes[n].ValuePtr = token;
    n++;
    attr->Attributes[n].Attribute = PS_ATTRIBUTE_CLIENT_ID;
    attr->Attributes[n].Size = sizeof(client_id);
    attr->Attributes[n].ValuePtr = &client_id;
    n++;
    attr->Attributes[n].Attribute = WEX_PS_ATTRIBUTE_LAUNCH_ID;
    attr->Attributes[n].Size = sizeof(ULONG_PTR);
    attr->Attributes[n].Value = id;
    n++;
    attr->TotalLength = offsetof( PS_ATTRIBUTE_LIST, Attributes ) + n * sizeof(PS_ATTRIBUTE);
    memset( &create_info, 0, sizeof(create_info) );
    create_info.Size = sizeof(create_info);
    status = NtCreateUserProcess( &process, &thread, PROCESS_ALL_ACCESS, THREAD_ALL_ACCESS, NULL, NULL, 0,
                                  THREAD_CREATE_FLAGS_CREATE_SUSPENDED, params, &create_info, attr );
    if (!status)
    {
        *pid = HandleToULong( client_id.UniqueProcess );
        NtClose( thread );
        NtClose( process );
    }
    free( attr );
    RtlDestroyProcessParameters( params );
    RtlFreeUnicodeString( &nt_image );
    return status;
}

static NTSTATUS start_launch( const struct wex_x_launch_req *req, const char *strings, const WCHAR *user,
                              const WCHAR *prefix, unsigned int id, HANDLE token, DWORD *pid )
{
    WCHAR image[MAX_PATH], cwd[MAX_PATH], *cmdline;
    DWORD len;
    void *env = NULL;
    NTSTATUS status;

    if (!take_path( strings, req->image_len, image, ARRAY_SIZE(image) ) || !path_shared( image ))
    {
        WINE_WARN( "launch refused: the image is not in a tree shared with the machine root\n" );
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if ((status = check_image( image, req )))
    {
        WINE_WARN( "launch refused: %s is not the file session 0 named\n", wine_dbgstr_w( image ) );
        return status;
    }
    if (!CreateEnvironmentBlock( &env, token, FALSE )) env = NULL;
    if (env) env_add_profile( &env, user );
    /* the working directory, in the user's view: one asked for in a shared tree (the same file in both views), else
     * the user's profile; it must exist there (the user prefix's drive_c, through the server's prefix); none fails the
     * start (267): a launch goes only to a logged-on session, whose profile exists */
    if (!take_path( strings + req->image_len + req->cmdline_len, req->cwd_len, cwd, ARRAY_SIZE(cwd) ) ||
        !path_shared( cwd ) || !dir_exists_shared( cwd ))
    {
        const WCHAR *profile = env_value( env, L"USERPROFILE" );

        cwd[0] = 0;
        if (profile && wcslen( profile ) < ARRAY_SIZE(cwd)) wcscpy( cwd, profile );
        if (req->cwd_len) WINE_WARN( "launch: the working directory asked for is replaced by %s\n", wine_dbgstr_w( cwd ) );
        if (!cwd[0] || !dir_exists_user( prefix, cwd ))
        {
            WINE_ERR( "launch: %s: the user's profile %s is not on disk\n", wine_dbgstr_w( image ), wine_dbgstr_w( cwd ) );
            if (env) DestroyEnvironmentBlock( env );
            return 0xc0070000 | ERROR_DIRECTORY;
        }
    }
    if (!(cmdline = malloc( req->cmdline_len + sizeof(WCHAR) )))
    {
        if (env) DestroyEnvironmentBlock( env );
        return STATUS_NO_MEMORY;
    }
    memcpy( cmdline, strings + req->image_len, req->cmdline_len );
    cmdline[req->cmdline_len / sizeof(WCHAR)] = 0;
    status = create_user_process( image, cmdline, cwd, env, req, id, token, pid );
    if (status) WINE_ERR( "launch: %s could not start: %#lx (directory %s)\n", wine_dbgstr_w( image ), status,
                          wine_dbgstr_w( cwd ) );
    else WINE_TRACE( "launch: %s started suspended, pid %04lx\n", wine_dbgstr_w( image ), *pid );
    if (env) DestroyEnvironmentBlock( env );
    free( cmdline );
    return status;
}

/* the audit's Event Log side (section 7; the journal side is session 0's log): every launch, started or refused, under
 * the source "WineExplorer Session 0" (wine.inf, ids 9100 and 9101 in wevtsvc's messages); the image in full, the
 * command line shortened to 256 characters (command lines can carry secrets) */
static void audit_launch( const struct wex_x_launch_req *req, const char *strings, const WCHAR *user, NTSTATUS status )
{
    static HANDLE source;
    WCHAR caller[16], session[16], image[MAX_PATH], cmdline[257], result[16];
    const WCHAR *inserts[6];
    DWORD own = 0;
    size_t n;

    if (!source && !(source = RegisterEventSourceW( NULL, L"WineExplorer Session 0" )))
    {
        WINE_ERR( "launch: no Event Log source: %lu\n", GetLastError() );
        return;
    }
    ProcessIdToSessionId( GetCurrentProcessId(), &own );
    swprintf( caller, ARRAY_SIZE(caller), L"%04x", req->caller_pid );
    swprintf( session, ARRAY_SIZE(session), L"%lu", own );
    n = min( req->image_len / sizeof(WCHAR), ARRAY_SIZE(image) - 1 );
    memcpy( image, strings, n * sizeof(WCHAR) );
    image[n] = 0;
    n = min( req->cmdline_len / sizeof(WCHAR), ARRAY_SIZE(cmdline) - 1 );
    memcpy( cmdline, strings + req->image_len, n * sizeof(WCHAR) );
    cmdline[n] = 0;
    swprintf( result, ARRAY_SIZE(result), L"0x%08lx", status );
    inserts[0] = caller;
    inserts[1] = session;
    inserts[2] = user[0] ? user : L"?";
    inserts[3] = image;
    inserts[4] = cmdline;
    inserts[5] = result;
    if (!ReportEventW( source, status ? EVENTLOG_WARNING_TYPE : EVENTLOG_INFORMATION_TYPE, 0,
                       status ? 9101 : 9100, NULL, 6, 0, inserts, NULL ))
        WINE_ERR( "launch: the Event Log entry was not written: %lu\n", GetLastError() );
}

/* take one launch and answer it; FALSE when none waits */
static BOOL collect_one( char *buf )
{
    const struct wex_x_launch_req *req = (const struct wex_x_launch_req *)buf;
    NTSTATUS status;
    HANDLE token = 0;
    unsigned int id = 0;
    data_size_t size = 0, total = 0;
    WCHAR user[256], prefix[MAX_PATH];
    DWORD pid = 0;
    int n;

    SERVER_START_REQ( get_session_launch )
    {
        wine_server_set_reply( req, buf, LAUNCH_BUFFER );
        if (!(status = wine_server_call( req )))
        {
            id = reply->id;
            token = wine_server_ptr_handle( reply->token );
            size = reply->launch_size;
            total = wine_server_reply_size( reply );
        }
    }
    SERVER_END_REQ;
    if (status) return FALSE;
    /* after the launch: the session user's name, a NUL, the user server's prefix (UTF-8) */
    user[0] = prefix[0] = 0;
    if (total > size && size >= sizeof(*req))
    {
        const char *name = buf + size, *end = buf + total, *nul = memchr( name, 0, end - name );

        if ((n = MultiByteToWideChar( CP_UTF8, 0, name, (nul ? nul : end) - name, user, ARRAY_SIZE(user) - 1 )) > 0)
            user[n] = 0;
        if (nul && nul + 1 < end &&
            (n = MultiByteToWideChar( CP_UTF8, 0, nul + 1, end - nul - 1, prefix, ARRAY_SIZE(prefix) - 1 )) > 0)
            prefix[n] = 0;
    }
    if (size < sizeof(*req) || size > total ||
        (size_t)req->image_len + req->cmdline_len + req->cwd_len != size - sizeof(*req))
        status = STATUS_INVALID_PARAMETER;
    else
    {
        status = start_launch( req, buf + sizeof(*req), user, prefix, id, token, &pid );
        audit_launch( req, buf + sizeof(*req), user, status );
    }
    CloseHandle( token );
    SERVER_START_REQ( set_session_launch_result )
    {
        req->id = id;
        req->status = status;
        req->pid = pid;
        wine_server_call( req );
    }
    SERVER_END_REQ;
    return TRUE;
}

static DWORD WINAPI collector_proc( void *event )
{
    char *buf = malloc( LAUNCH_BUFFER );

    if (!buf) return 1;
    for (;;)
    {
        WaitForSingleObject( event, INFINITE );
        while (collect_one( buf )) ;
    }
}

/* in a user's session, with the system role: collect session 0's launches */
void start_launch_collector(void)
{
    HANDLE event = 0, thread;
    NTSTATUS status;

    SERVER_START_REQ( register_session_launcher )
    {
        if (!(status = wine_server_call( req ))) event = wine_server_ptr_handle( reply->event );
    }
    SERVER_END_REQ;
    if (status)
    {
        WINE_TRACE( "not collecting session 0's launches: %#lx\n", status );
        return;
    }
    if ((thread = CreateThread( NULL, 0, collector_proc, event, 0, NULL ))) CloseHandle( thread );
    else CloseHandle( event );
}
