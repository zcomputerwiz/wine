/*
 * Windows.ApplicationModel.AppService: what the classes (appservice.c) and the broker link (appservice_link.c) share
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

#ifndef __WINE_WINDOWS_APPLICATIONMODEL_APPSERVICE_PRIVATE_H
#define __WINE_WINDOWS_APPLICATIONMODEL_APPSERVICE_PRIVATE_H

#include "private.h"
#include "wine/list.h"
#include "wine/appservice_broker.h"
#include "wine/appservice_host.h"

/* One request of this end that waits for the other end's response. */
struct as_wait
{
    struct list entry;          /* in the end's waits */
    UINT32      id;
    HANDLE      event;          /* set when done */
    BOOL        done;
    UINT32      status;         /* AppServiceResponseStatus */
    BYTE       *data;           /* the response's encoded message (free()) */
    SIZE_T      size;
};

/* One end of a connection: the state the link keeps for an AppServiceConnection. All fields but the send lock are
 * guarded by as_cs. While the end is open the link holds a reference to its connection object (owner). */
struct as_end
{
    struct list         entry;          /* in the link's ends, while open */
    IAppServiceConnection *owner;
    UINT32              id;             /* the broker's id of this end */
    BOOL                open;           /* OPENED or INCOMING, and not yet closed */
    BOOL                closed;         /* was open, and closed since (either end, or the pipe broke) */
    BOOL                opening;        /* an OpenAsync is under way */
    BOOL                provider;       /* made by an INCOMING */
    UINT64              unacked;        /* bytes sent, not yet acknowledged */
    CONDITION_VARIABLE  room;           /* unacked went down, or the end closed */
    CRITICAL_SECTION    send_cs;        /* one message at a time: a message's chunks are contiguous */
    UINT32              next_request;
    struct list         waits;          /* struct as_wait */
    /* the message being received */
    BYTE               *in_data;
    UINT64              in_total, in_got;
    UINT32              in_request, in_flags, in_status;
    BOOL                in_drop;        /* no memory for it: acknowledged and dropped */
};

extern CRITICAL_SECTION as_cs;

/* appservice_link.c */
extern void as_end_init( struct as_end *end, IAppServiceConnection *owner );
extern void as_end_cleanup( struct as_end *end );
/* OPEN; returns an AppServiceConnectionStatus, and on success the end is open */
extern UINT32 as_link_open( struct as_end *end, const WCHAR *family, UINT32 family_len, const WCHAR *name,
                            UINT32 name_len );
/* send one message (a request when response is FALSE); FALSE when the end is closed or the pipe broke */
extern BOOL as_link_send( struct as_end *end, UINT32 request_id, BOOL response, UINT32 status, const BYTE *data,
                          SIZE_T size );
/* a request of this end: add a wait (call under as_cs) */
extern struct as_wait *as_wait_add( struct as_end *end );
extern void as_wait_free( struct as_wait *wait );
/* the local Close: CLOSE to the broker, the end's waits fail, no ServiceClosed here */
extern void as_link_close( struct as_end *end );

/* appservice.c, called by the link on a threadpool thread (with a reference on the connection) */
extern void as_connection_request( IAppServiceConnection *connection, UINT32 request_id, BYTE *data, SIZE_T size );
extern void as_connection_closed( IAppServiceConnection *connection, UINT32 status );
extern HRESULT as_connection_create_provider( const WCHAR *name, UINT32 name_len, struct as_end **end,
                                              IAppServiceConnection **out );

#endif /* __WINE_WINDOWS_APPLICATIONMODEL_APPSERVICE_PRIVATE_H */
