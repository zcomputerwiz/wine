/*
 * WineExplorer event log: an event written straight to the EventLog service, for the programs of session 0
 *
 * The protocol is wine/wex_eventlog.h's, the transport wine/wex_pipe.h's. These programs write what somebody has to be able to
 * read afterwards (a refused request, a program started as SYSTEM), so a busy service is waited for, one that hangs costs a
 * few seconds and not the caller's thread, and the caller hears when the event is not in the log. Static inline: the users
 * live in different trees. Users import advapi32 and kernelbase (kernel32).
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

#ifndef __WINE_WEX_EVTLOG_WRITE_H
#define __WINE_WEX_EVTLOG_WRITE_H

#include "wine/wex_eventlog.h"
#include "wine/wex_pipe.h"

#define WEX_EVTLOG_WRITE_TIMEOUT 5000   /* for the connection, and for each of the two answers */

/* one request, header and body, and its answer's header: the service's status, or the error of the connection */
static inline DWORD wex_evtlog_request( HANDLE pipe, HANDLE event, BYTE *msg, DWORD size, unsigned int op, unsigned int *handle )
{
    struct wex_evtlog_header hdr = { WEX_EVTLOG_MAGIC, WEX_EVTLOG_VERSION, op, size, 0, *handle }, reply;
    DWORD err, got;

    memcpy( msg, &hdr, sizeof(hdr) );
    if ((err = wex_pipe_transact( pipe, msg, size, &reply, sizeof(reply), &got, event, WEX_EVTLOG_WRITE_TIMEOUT ))) return err;
    if (got < sizeof(reply)) return ERROR_INVALID_DATA;
    *handle = reply.handle;
    return reply.status;
}

/* An event of SOURCE with its COUNT strings, and the account it is about (sid, NULL for none). ERROR_SUCCESS: it is in the log. */
static inline DWORD wex_evtlog_write( const WCHAR *source, WORD type, DWORD id, PSID sid, const WCHAR *const *strings,
                                      unsigned int count )
{
    struct wex_evtlog_open open = { WEX_EVTLOG_OPEN_SOURCE, (wcslen( source ) + 1) * sizeof(WCHAR) };
    struct wex_evtlog_report report = { type, 0, id, count, 0, 0, sid ? GetLengthSid( sid ) : 0 };
    DWORD open_size = sizeof(struct wex_evtlog_header) + sizeof(open) + open.name_size, size, err;
    unsigned int handle = 0, i;
    HANDLE pipe, event;
    BYTE *msg, *p;

    for (i = 0; i < count; i++) report.strings_size += (wcslen( strings[i] ) + 1) * sizeof(WCHAR);
    size = sizeof(struct wex_evtlog_header) + sizeof(report) + report.sid_size + report.strings_size;

    if ((pipe = wex_pipe_connect( WEX_EVTLOG_PIPE, WEX_EVTLOG_WRITE_TIMEOUT )) == INVALID_HANDLE_VALUE) return GetLastError();
    event = CreateEventW( NULL, TRUE, FALSE, NULL );
    msg = malloc( size > open_size ? size : open_size );
    if (!event || !msg) err = ERROR_NOT_ENOUGH_MEMORY;
    else
    {
        p = msg + sizeof(struct wex_evtlog_header);
        memcpy( p, &open, sizeof(open) );
        memcpy( p + sizeof(open), source, open.name_size );
        if (!(err = wex_evtlog_request( pipe, event, msg, open_size, WEX_EVTLOG_OPEN, &handle )))
        {
            memcpy( p, &report, sizeof(report) );
            p += sizeof(report);
            if (sid) memcpy( p, sid, report.sid_size );
            p += report.sid_size;
            for (i = 0; i < count; i++)
            {
                DWORD len = (wcslen( strings[i] ) + 1) * sizeof(WCHAR);

                memcpy( p, strings[i], len );
                p += len;
            }
            err = wex_evtlog_request( pipe, event, msg, size, WEX_EVTLOG_REPORT, &handle );
        }
    }
    free( msg );
    if (event) CloseHandle( event );
    CloseHandle( pipe );
    return err;
}

#endif /* __WINE_WEX_EVTLOG_WRITE_H */
