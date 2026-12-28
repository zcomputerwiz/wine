/*
 * WineExplorer: whether this process's server uses session 0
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

/* Only the server knows it (get_session0_use), and its answer is fixed for its life. Do not look for a pipe of session 0
 * instead: "not found" is also the answer while session 0's service manager has not started yet (B128). A program that
 * may only act by itself on a machine without session 0 would then do so on one that has it. */

#ifndef __WINE_WINE_WEX_SESSION0_USE_H
#define __WINE_WINE_WEX_SESSION0_USE_H

#include "wine/server.h"

/* TRUE in a session whose server uses session 0, reachable or not; FALSE in a plain prefix and in session 0 itself. When
 * the server cannot be asked the answer is TRUE: calls that then fail are noticed, acting alone would not be */
static inline BOOL wex_uses_session0(void)
{
    BOOL client = TRUE;

    SERVER_START_REQ( get_session0_use )
    {
        if (!wine_server_call( req )) client = reply->client;
    }
    SERVER_END_REQ;
    return client;
}

/* TRUE on a machine with a session 0, in session 0 itself too; FALSE in a plain prefix. For a client of a service that
 * every such machine has: a missing pipe then means "not started yet", never "there is no such service here" */
static inline BOOL wex_machine_has_session0(void)
{
    BOOL has = TRUE;

    SERVER_START_REQ( get_session0_use )
    {
        if (!wine_server_call( req )) has = reply->client || reply->server;
    }
    SERVER_END_REQ;
    return has;
}

#endif /* __WINE_WINE_WEX_SESSION0_USE_H */
