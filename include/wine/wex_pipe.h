/*
 * WineExplorer Desktop Environment - wex_pipe.h
 *
 * The transport of the project's brokers (DWM, the token broker and wexelevate's pipes): a local
 * message-mode named pipe, a client connect and an overlapped transaction, both with timeouts, and the client's
 * check that the pipe's server is the expected system program with an ordinary token. Caller policy (who may ask
 * what) and pipe names stay with each broker. Static inline: the users live in different trees and modules.
 * Users import advapi32 and kernelbase (kernel32).
 *
 * Copyright 2026 WineExplorer Desktop Environment Project
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef __WINE_WEX_PIPE_H
#define __WINE_WEX_PIPE_H

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winnt.h"
#include "sddl.h"
#include "aclapi.h"

/* users build with Wine's headers or with MinGW's alone (wexelevate's test builds), which have no ARRAY_SIZE */
#define WEX_PIPE_COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* What a server's descriptor grants its clients, for SDDL: reading, writing, the attributes, READ_CONTROL and SYNCHRONIZE. Not
 * GW: on a pipe GENERIC_WRITE holds FILE_CREATE_PIPE_INSTANCE, the right to add an instance and to serve the next client in the
 * server's place. A client asks for GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, as wex_pipe_connect does; one that
 * asks for GENERIC_WRITE wants FILE_WRITE_EA as well and gets in only with the second. Not every server grants the same: the
 * first is what EventLog, the accounts service and wexelevate give, the second what wexmsiserver and rpcrt4's endpoints give. */
#define WEX_PIPE_CLIENT_ACCESS         L"0x12018b"
#define WEX_PIPE_CLIENT_ACCESS_GENERIC L"0x12019b"   /* GRGW without that right */

/* The descriptor of a pipe that a program of the user's serves for the user's other programs, and with containers for those in
 * an AppContainer as well (a low label, so that they may write). OWNER RIGHTS takes the owner's READ_CONTROL and WRITE_DAC
 * away, or any process of the user could open the pipe and grant itself the right to make instances; the process that made
 * the first instance needs no right for the next (server/named_pipe.c, create_named_pipe). user: the SID as a string. */
static inline BOOL wex_pipe_user_sddl( const WCHAR *user, BOOL containers, WCHAR *sddl, SIZE_T count )
{
    static const WCHAR start[] = L"D:P(A;;" WEX_PIPE_CLIENT_ACCESS L";;;OW)(A;;" WEX_PIPE_CLIENT_ACCESS L";;;";
    static const WCHAR rest[] = L")(A;;" WEX_PIPE_CLIENT_ACCESS L";;;AC)S:(ML;;NW;;;LW)";

    if (WEX_PIPE_COUNT(start) + wcslen( user ) + WEX_PIPE_COUNT(rest) > count) return FALSE;
    wcscpy( sddl, start );
    wcscat( sddl, user );
    wcscat( sddl, containers ? rest : L")" );
    return TRUE;
}

/* Ends the thread's impersonation of a client. A thread that cannot would go on with the client's identity: the process ends
 * instead, at once (ExitProcess would run the DLLs' code as the client). */
static inline void wex_revert_to_self(void)
{
    if (RevertToSelf()) return;
    TerminateProcess( GetCurrentProcess(), ERROR_ACCESS_DENIED );
    for (;;) Sleep( INFINITE );
}

/* A server instance: message mode, local clients only, the descriptor from sddl, at most instances of them
 * (PIPE_UNLIMITED_INSTANCES for no limit). first: this must be the pipe's first instance
 * (FILE_FLAG_FIRST_PIPE_INSTANCE), so a broker that finds the name taken does not serve. */
static inline HANDLE wex_pipe_create_instances( const WCHAR *name, const WCHAR *sddl, BOOL first, DWORD max_message,
                                                DWORD instances )
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    HANDLE pipe;

    if (sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorW( sddl, SDDL_REVISION_1,
                                                                       &sa.lpSecurityDescriptor, NULL ))
        return INVALID_HANDLE_VALUE;
    pipe = CreateNamedPipeW( name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                             PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                             instances, max_message, max_message, 0, &sa );
    LocalFree( sa.lpSecurityDescriptor );
    return pipe;
}

static inline HANDLE wex_pipe_create( const WCHAR *name, const WCHAR *sddl, BOOL first, DWORD max_message )
{
    return wex_pipe_create_instances( name, sddl, first, max_message, PIPE_UNLIMITED_INSTANCES );
}

/* One read or write on an overlapped pipe handle, bounded by timeout_ms (INFINITE for none) and ended early when stop
 * (an event, or NULL for none) is set. event is a manual-reset event of the caller's. Returns a Win32 error; on a
 * timeout the I/O is cancelled and ERROR_TIMEOUT returned, on stop (or a failed wait) ERROR_OPERATION_ABORTED; *done
 * is 0 then. */
static inline DWORD wex_pipe_io_until( HANDLE pipe, BOOL write, void *buffer, DWORD size, DWORD *done, HANDLE event,
                                       DWORD timeout_ms, HANDLE stop )
{
    OVERLAPPED ov = { 0 };
    HANDLE events[2] = { event, stop };
    DWORD err = ERROR_SUCCESS, wait;
    BOOL ret;

    *done = 0;
    ov.hEvent = event;
    ResetEvent( event );
    ret = write ? WriteFile( pipe, buffer, size, NULL, &ov ) : ReadFile( pipe, buffer, size, NULL, &ov );
    if (!ret && (err = GetLastError()) == ERROR_IO_PENDING)
    {
        if ((wait = WaitForMultipleObjects( stop ? 2 : 1, events, FALSE, timeout_ms )) != WAIT_OBJECT_0)
        {
            CancelIoEx( pipe, &ov );
            GetOverlappedResult( pipe, &ov, done, TRUE );
            *done = 0;
            return wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_OPERATION_ABORTED;
        }
        err = ERROR_SUCCESS;
    }
    if (!err && !GetOverlappedResult( pipe, &ov, done, FALSE )) err = GetLastError();
    return err;
}

static inline DWORD wex_pipe_io( HANDLE pipe, BOOL write, void *buffer, DWORD size, DWORD *done, HANDLE event,
                                 DWORD timeout_ms )
{
    return wex_pipe_io_until( pipe, write, buffer, size, done, event, timeout_ms, NULL );
}

/* Send a request and read its reply (one message each way). *reply_size: the reply's size. */
static inline DWORD wex_pipe_transact( HANDLE pipe, const void *request, DWORD request_size, void *reply,
                                       DWORD reply_max, DWORD *reply_size, HANDLE event, DWORD timeout_ms )
{
    DWORD err, done;

    *reply_size = 0;
    if ((err = wex_pipe_io( pipe, TRUE, (void *)request, request_size, &done, event, timeout_ms ))) return err;
    if (done != request_size) return ERROR_WRITE_FAULT;
    return wex_pipe_io( pipe, FALSE, reply, reply_max, reply_size, event, timeout_ms );
}

/* wex_pipe_transact with one deadline for the write and the read together. *sent says whether the request has been written: after
 * that a failure, the deadline included, leaves open whether the server has done what was asked. */
static inline DWORD wex_pipe_transact_deadline( HANDLE pipe, const void *request, DWORD request_size, void *reply,
                                                DWORD reply_max, DWORD *reply_size, HANDLE event, DWORD timeout_ms, BOOL *sent )
{
    DWORD err, done, start = GetTickCount(), elapsed;

    *reply_size = 0;
    *sent = FALSE;
    if ((err = wex_pipe_io( pipe, TRUE, (void *)request, request_size, &done, event, timeout_ms ))) return err;
    if (done != request_size) return ERROR_WRITE_FAULT;
    *sent = TRUE;
    elapsed = GetTickCount() - start;
    return wex_pipe_io( pipe, FALSE, reply, reply_max, reply_size, event, elapsed < timeout_ms ? timeout_ms - elapsed : 0 );
}

/* Open a client end: overlapped, message mode, not inheritable (the connection dies with the process). Waits up to
 * timeout_ms for a free instance. Returns INVALID_HANDLE_VALUE with the last error set. */
static inline HANDLE wex_pipe_connect( const WCHAR *name, DWORD timeout_ms )
{
    DWORD mode = PIPE_READMODE_MESSAGE, start = GetTickCount();
    HANDLE pipe;

    for (;;)
    {
        DWORD elapsed;

        /* not GENERIC_WRITE: its FILE_APPEND_DATA bit is FILE_CREATE_PIPE_INSTANCE, which a server grants its own
         * account only (the DWM broker's descriptor); writing messages and SetNamedPipeHandleState need these */
        pipe = CreateFileW( name, GENERIC_READ | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES, 0, NULL, OPEN_EXISTING,
                            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL );
        if (pipe != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_PIPE_BUSY) return INVALID_HANDLE_VALUE;
        elapsed = GetTickCount() - start;
        if (elapsed >= timeout_ms)
        {
            SetLastError( ERROR_PIPE_BUSY );
            return INVALID_HANDLE_VALUE;
        }
        if (!WaitNamedPipeW( name, timeout_ms - elapsed ))
        {
            /* the pipe went away while busy (its server ended): say so, so a caller can start a new server;
             * anything else is still busy */
            if (GetLastError() != ERROR_FILE_NOT_FOUND) SetLastError( ERROR_PIPE_BUSY );
            return INVALID_HANDLE_VALUE;
        }
    }
    if (!SetNamedPipeHandleState( pipe, &mode, NULL, NULL ))
    {
        DWORD err = GetLastError();
        CloseHandle( pipe );
        SetLastError( err );
        return INVALID_HANDLE_VALUE;
    }
    return pipe;
}

/* FSCTL_WINE_PIPE_GET_CLIENT_TOKEN (wine/pipe.h, which builds with MinGW's headers alone do not have) */
#define WEX_PIPE_FSCTL_OPENER_TOKEN 0x00116000

/* On a server end: the token of who OPENED the client end, its thread's token at the open or else its process's primary
 * token, for TOKEN_QUERY; NULL when there is none. It is given whatever the client has made of the token's own descriptor,
 * and does not change with later writes, as what ImpersonateNamedPipeClient gives does (the token of who wrote last). */
static inline HANDLE wex_pipe_opener_token( HANDLE pipe )
{
    OVERLAPPED ov = { 0 };
    DWORD handle = 0, done = 0;
    BOOL ret;

    if (!(ov.hEvent = CreateEventW( NULL, TRUE, FALSE, NULL ))) return NULL;
    ret = DeviceIoControl( pipe, WEX_PIPE_FSCTL_OPENER_TOKEN, NULL, 0, &handle, sizeof(handle), NULL, &ov );
    if (ret || GetLastError() == ERROR_IO_PENDING) ret = GetOverlappedResult( pipe, &ov, &done, TRUE );
    CloseHandle( ov.hEvent );
    return ret && done == sizeof(handle) ? (HANDLE)(ULONG_PTR)handle : NULL;
}

/* the integrity level of a token; FALSE when it cannot be read */
static inline BOOL wex_token_integrity( HANDLE token, DWORD *rid )
{
    BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)buffer;
    DWORD len;
    PSID sid;

    if (!GetTokenInformation( token, TokenIntegrityLevel, buffer, sizeof(buffer), &len )) return FALSE;
    sid = label->Label.Sid;
    if (!IsValidSid( sid ) || !*GetSidSubAuthorityCount( sid )) return FALSE;
    *rid = *GetSidSubAuthority( sid, *GetSidSubAuthorityCount( sid ) - 1 );
    return TRUE;
}

/* what narrows a token; a container's is of low integrity too and counts as a container's */
enum wex_token_kind
{
    WEX_KIND_ORDINARY,      /* nothing: an ordinary user's token, elevated or not */
    WEX_KIND_CONTAINER,     /* an AppContainer's */
    WEX_KIND_RESTRICTED,    /* it has restricting SIDs */
    WEX_KIND_LOW,           /* integrity below medium */
    WEX_KIND_UNREADABLE,    /* a query failed: to be refused */
};

static inline enum wex_token_kind wex_token_kind( HANDLE token )
{
    TOKEN_GROUPS groups;
    DWORD container = 1, len, rid;

    if (!GetTokenInformation( token, TokenIsAppContainer, &container, sizeof(container), &len )) return WEX_KIND_UNREADABLE;
    if (container) return WEX_KIND_CONTAINER;
    /* Restricted means it has restricting SIDs, as IsTokenRestricted reads them (TokenIsRestricted is refused to a
     * 32-bit process under WoW64, BNPAD-2). A buffer with room for one group is too small for any restricted token. */
    if (!GetTokenInformation( token, TokenRestrictedSids, &groups, sizeof(groups), &len ))
        return GetLastError() == ERROR_INSUFFICIENT_BUFFER ? WEX_KIND_RESTRICTED : WEX_KIND_UNREADABLE;
    if (groups.GroupCount) return WEX_KIND_RESTRICTED;
    if (!wex_token_integrity( token, &rid )) return WEX_KIND_UNREADABLE;
    return rid < SECURITY_MANDATORY_MEDIUM_RID ? WEX_KIND_LOW : WEX_KIND_ORDINARY;
}

/* An ordinary user's token: not an AppContainer, not restricted, integrity medium or above. */
static inline BOOL wex_token_is_ordinary( HANDLE token )
{
    return wex_token_kind( token ) == WEX_KIND_ORDINARY;
}

/* wex_token_is_ordinary, and not elevated: the token a per-user broker runs with (the app-service broker checks its
 * own; a client starts it only from such a token). wex_token_is_ordinary itself admits elevated tokens on purpose. */
static inline BOOL wex_token_is_ordinary_unelevated( HANDLE token )
{
    TOKEN_ELEVATION elevation = { 1 };
    DWORD len;

    return wex_token_is_ordinary( token ) &&
           GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &len ) &&
           !elevation.TokenIsElevated;
}

/* Is the pipe's server the system program image (for example L"dwm.exe": system32 or syswow64 of the machine's
 * Windows directory) running with an ordinary token? Once per connection, never per message. A sandboxed process can
 * create the name first, or start the real image suspended with its own token: the image alone does not prove the
 * server. Wine's sandboxes are the same Unix user, so this is defence in depth. Any failed query is a refusal.
 * PROCESS_QUERY_LIMITED_INFORMATION opens a process's token for TOKEN_QUERY, as on Windows (measured on Windows 11;
 * the broker grants it to AppContainers, wex_pipe_grant_appcontainers), also under Wine's elevation enforcement since
 * claude/token-read-limited 3dd91565, so Low-integrity clients can run the check.
 * wex_pipe_server_is_shell is the same for the one server that is not in a system directory: the shell, explorer.exe in the
 * Windows directory itself or, as Wine starts it, in system32. */
static inline BOOL wex_pipe_server_check( HANDLE pipe, const WCHAR *image_name, BOOL windows_directory )
{
    static const WCHAR *const dirs[] = { L"\\system32\\", L"\\syswow64\\", L"\\" };
    WCHAR image[MAX_PATH], expected[MAX_PATH];
    DWORD size = WEX_PIPE_COUNT(image);
    ULONG pid = 0;
    HANDLE process, token = NULL;
    UINT windir, i;
    BOOL ordinary;

    if (!GetNamedPipeServerProcessId( pipe, &pid ) || !pid) return FALSE;
    if (!(process = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid ))) return FALSE;
    if (!OpenProcessToken( process, TOKEN_QUERY, &token )) token = NULL;
    ordinary = token && wex_token_is_ordinary( token );
    if (token) CloseHandle( token );
    if (!ordinary || !QueryFullProcessImageNameW( process, 0, image, &size ))
    {
        CloseHandle( process );
        return FALSE;
    }
    CloseHandle( process );
    if (!(windir = GetWindowsDirectoryW( expected, MAX_PATH )) || windir >= MAX_PATH) return FALSE;
    for (i = 0; i < WEX_PIPE_COUNT(dirs) - !windows_directory; i++)
    {
        if (windir + wcslen( dirs[i] ) + wcslen( image_name ) >= MAX_PATH) continue;
        wcscpy( expected + windir, dirs[i] );
        wcscat( expected, image_name );
        if (!wcsicmp( image, expected )) return TRUE;
    }
    return FALSE;
}

static inline BOOL wex_pipe_server_is( HANDLE pipe, const WCHAR *image_name )
{
    return wex_pipe_server_check( pipe, image_name, FALSE );
}

static inline BOOL wex_pipe_server_is_shell( HANDLE pipe )
{
    return wex_pipe_server_check( pipe, L"explorer.exe", TRUE );
}

/* For a broker: let every AppContainer (ALL APPLICATION PACKAGES, S-1-15-2-1) query this process with the limited
 * right and read its token, the minimum for an AppContainer client to run wex_pipe_server_is (measured on Windows 11:
 * without these grants an AppContainer cannot open a medium process at all).
 * The new DACLs are the token's default DACL plus that ACE, which is what Windows gives a new process and its token
 * anyway. Never the DACL GetSecurityInfo reports: Wine keeps no descriptor on a process and reports a made-up default,
 * (A;CIIO;GR;;;DU)(A;;GA;;;BA), and writing that back left only Administrators, deny-only for a limited administrator,
 * so under elevation enforcement no other process of the user could open the broker. */
static inline void wex_pipe_grant_appcontainers(void)
{
    EXPLICIT_ACCESSW ea = { 0 };
    TOKEN_DEFAULT_DACL *def = NULL;
    PACL new_dacl;
    PSID all_packages;
    HANDLE objects[2] = { GetCurrentProcess(), NULL };
    DWORD rights[2] = { PROCESS_QUERY_LIMITED_INFORMATION, TOKEN_QUERY }, len = 0;
    unsigned int i;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | READ_CONTROL | WRITE_DAC, &objects[1] )) return;
    GetTokenInformation( objects[1], TokenDefaultDacl, NULL, 0, &len );
    if (len && (def = LocalAlloc( LMEM_FIXED, len )) &&
        GetTokenInformation( objects[1], TokenDefaultDacl, def, len, &len ) && def->DefaultDacl &&
        ConvertStringSidToSidW( L"S-1-15-2-1", &all_packages ))
    {
        ea.grfAccessMode = GRANT_ACCESS;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        ea.Trustee.ptstrName = all_packages;
        for (i = 0; i < WEX_PIPE_COUNT(objects); i++)
        {
            new_dacl = NULL;
            ea.grfAccessPermissions = rights[i];
            if (!SetEntriesInAclW( 1, &ea, def->DefaultDacl, &new_dacl ))
                SetSecurityInfo( objects[i], SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, new_dacl, NULL );
            LocalFree( new_dacl );
        }
        LocalFree( all_packages );
    }
    LocalFree( def );
    CloseHandle( objects[1] );
}

#endif /* __WINE_WEX_PIPE_H */
