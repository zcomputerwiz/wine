/*
 * WineExplorer: the frames of the accounts helper (Local Users and Groups)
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

/* The one description of the frames that the accounts helper (tools/wex-accountsd of WineExplorer), the server's link to it
 * (server/wex_accounts.c), the service wexaccounts and netapi32 exchange. The operations and their bodies are described in
 * WineExplorer's src/include/wexaccounts_proto.h, which includes this file. Plain C for all of them: no other header is
 * needed, and none is included. */

#ifndef __WINE_WINE_WEX_ACCOUNTS_WIRE_H
#define __WINE_WINE_WEX_ACCOUNTS_WIRE_H

#define WEXA_MAGIC       0x41584557u    /* "WEXA" */
#define WEXA_VERSION     1
#define WEXA_MAX_FRAME   65536
#define WEXA_MAX_STR     255
#define WEXA_SOCKET      "/run/wineexplorer/accounts.sock"
#define WEXA_CONFIG      "/etc/wineexplorer/accountsd.conf"   /* helper_user= */

enum wexa_op
{
    WEXA_LIST_USERS = 1, WEXA_GET_USER, WEXA_ADMIN_MEMBERS, WEXA_CREATE_USER, WEXA_DELETE_USER, WEXA_RENAME_USER,
    WEXA_SET_FULLNAME, WEXA_SET_LOCKED, WEXA_SET_TYPE, WEXA_SET_PASSWORD, WEXA_START_SYNC, WEXA_OP_LAST
};

/* what the server says about the caller: it allows a class of operation, never more */
enum wexa_verdict
{
    WEXA_VERDICT_NONE = 0,       /* no caller: everything refused */
    WEXA_VERDICT_USER = 1,       /* an authenticated caller: the reads */
    WEXA_VERDICT_ELEVATED = 2    /* a real user's elevated administrator token: the changes and the sync */
};

enum wexa_status
{
    WEXA_OK = 0, WEXA_DENIED, WEXA_NOT_FOUND, WEXA_EXISTS, WEXA_BAD_ARGUMENT, WEXA_LOGGED_IN, WEXA_BUSY,
    WEXA_UNAVAILABLE, WEXA_LAST_ADMIN, WEXA_BAD_REQUEST,
    /* made by the Windows-side service, never by the helper: the change was made, and the account map had not shown it
     * after the wait (about 10 s). The client treats it as success with a warning. */
    WEXA_SYNC_PENDING,
    WEXA_BLANK_REFUSED,   /* a blank password is refused on this machine: PAM still accepts empty passwords outside the greeter */
    /* DeleteUser with remove_files=1 was sent and had not answered after about 8 s; it continues on the bus */
    WEXA_DELETE_PENDING,
    WEXA_PASSWORD_ONLY    /* a password and the account's state in one request: the password is changed, the state is not */
};

struct wexa_request
{
    unsigned int   magic;          /* WEXA_MAGIC */
    unsigned short version;        /* WEXA_VERSION */
    unsigned short op;             /* enum wexa_op */
    unsigned int   request_id;     /* echoed in the reply */
    unsigned int   flags;          /* 0 */
    unsigned int   verdict;        /* enum wexa_verdict */
    unsigned int   caller_uid;     /* the caller's unix uid, from the link: the account that must not remove itself */
    unsigned int   body_len;
};

struct wexa_reply
{
    unsigned int   magic;
    unsigned short version;
    unsigned short status;         /* enum wexa_status */
    unsigned int   request_id;
    unsigned int   body_len;
};

/* the frames have no gaps, whoever compiles them */
typedef char wexa_request_size_check[sizeof(struct wexa_request) == 28 ? 1 : -1];
typedef char wexa_reply_size_check[sizeof(struct wexa_reply) == 16 ? 1 : -1];

#endif /* __WINE_WINE_WEX_ACCOUNTS_WIRE_H */
