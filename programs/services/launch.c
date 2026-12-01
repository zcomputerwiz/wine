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

static NTSTATUS start_launch( const struct wex_x_launch_req *req, const char *strings, const WCHAR *user,
                              HANDLE token, DWORD *pid )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR image[MAX_PATH], cwd[MAX_PATH], *cmdline;
    DWORD flags = CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, len;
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
    if (!take_path( strings + req->image_len + req->cmdline_len, req->cwd_len, cwd, ARRAY_SIZE(cwd) ) ||
        !path_shared( cwd ))
    {
        /* the user's profile directory: as the user's environment names it, else as the profile list does */
        const WCHAR *profile = env_value( env, L"USERPROFILE" );

        /* a launch goes only to a logged-on session, whose profile exists; none on disk fails the start (267) rather
         * than run it elsewhere quietly */
        len = ARRAY_SIZE(cwd);
        if (profile && wcslen( profile ) < ARRAY_SIZE(cwd)) wcscpy( cwd, profile );
        else if (!GetUserProfileDirectoryW( token, cwd, &len )) cwd[0] = 0;
        if (req->cwd_len) WINE_WARN( "launch: the working directory asked for is replaced by %s\n", wine_dbgstr_w( cwd ) );
    }
    if (!(cmdline = malloc( req->cmdline_len + sizeof(WCHAR) )))
    {
        if (env) DestroyEnvironmentBlock( env );
        return STATUS_NO_MEMORY;
    }
    memcpy( cmdline, strings + req->image_len, req->cmdline_len );
    cmdline[req->cmdline_len / sizeof(WCHAR)] = 0;
    si.lpDesktop = (WCHAR *)L"WinSta0\\Default";
    if (req->show_set)
    {
        si.dwFlags |= STARTF_USESHOWWINDOW;
        si.wShowWindow = req->show;
    }
    flags |= (req->flags & WEX_LAUNCH_NO_WINDOW) ? CREATE_NO_WINDOW : CREATE_NEW_CONSOLE;
    if (CreateProcessAsUserW( token, image, cmdline, NULL, NULL, FALSE, flags, env, cwd[0] ? cwd : NULL, &si, &pi ))
    {
        *pid = pi.dwProcessId;
        CloseHandle( pi.hThread );
        CloseHandle( pi.hProcess );
        status = STATUS_SUCCESS;
        WINE_TRACE( "launch: %s started suspended, pid %04lx\n", wine_dbgstr_w( image ), pi.dwProcessId );
    }
    else
    {
        status = 0xc0070000 | (GetLastError() & 0xffff);  /* FACILITY_NTWIN32: the error itself reaches session 0 */
        WINE_WARN( "launch: %s could not start: %lu (directory %s)\n", wine_dbgstr_w( image ), GetLastError(),
                   wine_dbgstr_w( cwd ) );
    }
    if (env) DestroyEnvironmentBlock( env );
    free( cmdline );
    return status;
}

/* take one launch and answer it; FALSE when none waits */
static BOOL collect_one( char *buf )
{
    const struct wex_x_launch_req *req = (const struct wex_x_launch_req *)buf;
    NTSTATUS status;
    HANDLE token = 0;
    unsigned int id = 0;
    data_size_t size = 0, total = 0;
    WCHAR user[256];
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
    user[0] = 0;
    if (total > size && (n = MultiByteToWideChar( CP_UTF8, 0, buf + size, total - size, user, ARRAY_SIZE(user) - 1 )) > 0)
        user[n] = 0;
    if (size < sizeof(*req) || size > total ||
        (size_t)req->image_len + req->cmdline_len + req->cwd_len != size - sizeof(*req))
        status = STATUS_INVALID_PARAMETER;
    else status = start_launch( req, buf + sizeof(*req), user, token, &pid );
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
