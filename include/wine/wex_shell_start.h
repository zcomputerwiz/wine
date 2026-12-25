/*
 * What the shell starts for other programs of its user (WineExplorer)
 *
 * Copyright 2026 WineExplorer contributors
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

#ifndef __WINE_WEX_SHELL_START_H
#define __WINE_WEX_SHELL_START_H

/* The user's Explorer is an ordinary program with the user's prefix, the session's display and its bus. These have to
 * be started from there and not by the program that wants them:
 *   - the app-service broker, so that what it starts has a screen; for every program of the user and session, containers too;
 *   - a packaged application that an ELEVATED program activates: it is an ordinary program, as on Windows;
 *   - the token broker (tokenbroker.exe), which never runs elevated, for the user's programs outside containers, elevated or not.
 * The shell has this pipe only when it is ordinary and not elevated itself. One request and one answer per connection. The
 * server is wexshell's startpipe.c; the clients are twinapi.appcore, windows.applicationmodel and
 * windows.security.authentication.web.core. */

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "winternl.h"
#include "sddl.h"
#include "wine/wex_pipe.h"

/* the user's SID, "-" and the session follow */
#define WEX_SHELL_START_PIPE_PREFIX L"\\\\.\\pipe\\WineExplorerStart-"
#define WEX_SHELL_START_MAGIC       0x53584557      /* "WEXS" */
#define WEX_SHELL_START_VERSION     1
#define WEX_SHELL_START_MESSAGE     (64 * 1024)     /* the largest message */
#define WEX_SHELL_START_ID_MAX      400             /* an application user model id, characters */

/* A broker of the session starter has no screen (WEX_NO_SCREEN in its environment). It must not stay when there is a shell:
 *   - it makes this event, then asks the shell for a broker, and leaves the work to that one when there is a shell;
 *   - the shell makes its pipe, then sets this event if it exists, and the broker ends. Its clients register again.
 * Whichever comes first, one of the two sees the other. */
#define WEX_SHELL_START_NO_SCREEN_EVENT L"Local\\WexAppServiceBrokerNoScreen"

enum wex_shell_start_kind
{
    WEX_SHELL_START_BROKER = 1,     /* no body. S_OK: started, or one was started a moment ago or runs */
    WEX_SHELL_START_APPLICATION,    /* the application user model id, then the arguments (UTF-16, no terminators) */
    WEX_SHELL_START_TOKEN_BROKER,   /* no body. The answer is WEX_SHELL_START_BROKER's */
};

struct wex_shell_start_request
{
    UINT32 magic;
    UINT16 version;
    UINT16 kind;
    UINT32 size;        /* of the whole message */
    UINT32 id_len;      /* characters of the id; the rest are the arguments */
};

struct wex_shell_start_answer
{
    UINT32 magic;
    UINT16 version;
    UINT16 kind;
    UINT32 size;
    HRESULT hr;
    UINT32 pid;         /* the application's */
};

/* the pipe of this user and session; FALSE when it cannot be named */
static inline BOOL wex_shell_start_pipe_name( WCHAR *name, UINT max )
{
    char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD session, len;
    HANDLE token;
    WCHAR *sid;
    BOOL ret;

    if (!ProcessIdToSessionId( GetCurrentProcessId(), &session )) return FALSE;
    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    ret = GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &len ) &&
          ConvertSidToStringSidW( ((TOKEN_USER *)buffer)->User.Sid, &sid );
    CloseHandle( token );
    if (!ret) return FALSE;
    ret = wcslen( WEX_SHELL_START_PIPE_PREFIX ) + wcslen( sid ) + 12 < max;
    if (ret) swprintf( name, max, L"%ls%ls-%lu", WEX_SHELL_START_PIPE_PREFIX, sid, session );
    LocalFree( sid );
    return ret;
}

/* Ask the shell. *found: there is a shell to ask; when it is FALSE nothing was sent. An answer that comes after timeout_ms is
 * lost, although what was asked for has been started. */
static inline HRESULT wex_shell_start_ask( UINT16 kind, const WCHAR *id, const WCHAR *arguments, DWORD timeout_ms,
                                           DWORD *pid, BOOL *found )
{
    size_t id_len = id ? wcslen( id ) : 0, args_len = arguments ? wcslen( arguments ) : 0, size;
    struct wex_shell_start_request *request;
    struct wex_shell_start_answer answer;
    HANDLE pipe, event = NULL;
    WCHAR name[256];
    DWORD got, err;
    HRESULT hr;

    *found = FALSE;
    if (pid) *pid = 0;
    if (!wex_shell_start_pipe_name( name, 256 )) return HRESULT_FROM_WIN32( ERROR_FILE_NOT_FOUND );
    if ((pipe = wex_pipe_connect( name, 2000 )) == INVALID_HANDLE_VALUE)
    {
        /* busy means that there is one */
        if ((err = GetLastError()) == ERROR_PIPE_BUSY) *found = TRUE;
        return HRESULT_FROM_WIN32( err );
    }
    /* who serves it, before anything is said */
    if (!wex_pipe_server_is_shell( pipe ))
    {
        CloseHandle( pipe );
        return HRESULT_FROM_WIN32( ERROR_ACCESS_DENIED );
    }
    *found = TRUE;
    if (id_len > WEX_SHELL_START_ID_MAX || args_len > WEX_SHELL_START_MESSAGE ||
        (size = sizeof(*request) + (id_len + args_len) * sizeof(WCHAR)) > WEX_SHELL_START_MESSAGE)
    {
        CloseHandle( pipe );
        return E_INVALIDARG;
    }
    request = HeapAlloc( GetProcessHeap(), 0, size );
    event = CreateEventW( NULL, TRUE, FALSE, NULL );
    if (!request || !event) hr = E_OUTOFMEMORY;
    else
    {
        request->magic = WEX_SHELL_START_MAGIC;
        request->version = WEX_SHELL_START_VERSION;
        request->kind = kind;
        request->size = size;
        request->id_len = id_len;
        if (id_len) memcpy( request + 1, id, id_len * sizeof(WCHAR) );
        if (args_len) memcpy( (WCHAR *)(request + 1) + id_len, arguments, args_len * sizeof(WCHAR) );
        err = wex_pipe_transact( pipe, request, size, &answer, sizeof(answer), &got, event, timeout_ms );
        if (err) hr = HRESULT_FROM_WIN32( err );
        else if (got != sizeof(answer) || answer.magic != WEX_SHELL_START_MAGIC || answer.version != WEX_SHELL_START_VERSION ||
                 answer.size != sizeof(answer) || answer.kind != kind) hr = E_UNEXPECTED;
        else
        {
            hr = answer.hr;
            if (pid && SUCCEEDED(hr)) *pid = answer.pid;
        }
    }
    if (event) CloseHandle( event );
    HeapFree( GetProcessHeap(), 0, request );
    CloseHandle( pipe );
    return hr;
}

#endif /* __WINE_WEX_SHELL_START_H */
