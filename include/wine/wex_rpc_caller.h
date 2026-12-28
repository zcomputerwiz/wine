/*
 * WineExplorer: whether a service's local RPC client is an administrator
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

/* One check for every service that serves local RPC and must answer administrators only (services.exe, schedsvc).
 * The class of the client's token is the server's decision (wex_caller.h); this only asks for it. Needs rpcrt4,
 * advapi32 and ntdll. */

#ifndef __WINE_WINE_WEX_RPC_CALLER_H
#define __WINE_WINE_WEX_RPC_CALLER_H

#include <windows.h>
#include <winternl.h>
#include <rpc.h>
#include "wine/wex_caller.h"
#include "wine/wex_pipe.h"

/* The end of RpcImpersonateClient. A thread that keeps the client's identity would serve the next caller with it: when
 * neither rpcrt4 nor advapi32 can end the impersonation, the process ends (wex_pipe.h). */
static inline void wex_rpc_revert_client(void)
{
    if (RpcRevertToSelf() != RPC_S_OK) wex_revert_to_self();
}

/* BWO-10: whether the RPC client is an elevated administrator or SYSTEM of session 0 itself, as the server decides it
 * for every service (token_caller_class); while elevation is not enforced every client is. LocalService and
 * NetworkService of session 0 are not, nor is a session's system role: a standard user's session has one too.
 * Anything that cannot be checked is not. */
static inline BOOL wex_rpc_caller_is_administrator(void)
{
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BOOL have_token, ret = FALSE;
    DWORD size;
    HANDLE token;

    if (!__wine_elevation_enforced()) return TRUE;
    if (RpcImpersonateClient(NULL) != RPC_S_OK) return FALSE;
    have_token = OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token );
    wex_rpc_revert_client();
    if (!have_token) return FALSE;
    switch (wex_caller_class_of_token( token ))
    {
    case WEX_CALLER_ELEVATED_ADMIN:
        ret = TRUE;
        break;
    case WEX_CALLER_SYSTEM_LOCAL:
        /* (not CheckTokenMembership: it looks at the groups only, SYSTEM is the user) */
        ret = GetTokenInformation( token, TokenUser, user, sizeof(user), &size ) &&
              IsWellKnownSid( ((TOKEN_USER *)user)->User.Sid, WinLocalSystemSid );
        break;
    }
    CloseHandle( token );
    return ret;
}

#endif /* __WINE_WINE_WEX_RPC_CALLER_H */
