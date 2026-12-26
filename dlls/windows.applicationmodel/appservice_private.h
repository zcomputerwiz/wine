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
#include "wine/wex_appx_record.h"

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
    UINT64              in_total, in_got, in_cap;
    UINT64              in_seq;         /* when its first chunk came: the oldest message in progress is never held */
    UINT32              in_request, in_flags, in_status;
    BOOL                in_drop;        /* no memory for it: acknowledged and dropped */
    UINT64              owed;           /* acknowledgements held back while the process is over its budget */
    /* a provider's end: its requests and its close wait until the host's callback has returned */
    BOOL                incoming_done;
    struct list         held_work;
    /* a provider's end: ACCEPT sent (its activation reached the application; WexAppServiceAccept) */
    BOOL                accepted;
    /* a provider's end given to a WexAppServiceHostEx host: the broker's close goes to task_closed (its background
     * task ends) instead of ServiceClosed */
    WEX_APPSERVICE_CLOSED task_closed;
    void               *task_context;
};

/* Bytes of received messages a process holds (from their first chunk until the buffer, or the request made of it,
 * is gone). Over this, acknowledgements wait, so the broker sees a slow receiver and stops the sender; one message
 * of the largest size always fits. */
#define APPSERVICE_RECEIVER_BUDGET  (APPSERVICE_MAX_MESSAGE + 2 * APPSERVICE_WINDOW)

extern CRITICAL_SECTION as_cs;

/* appservice_link.c */
extern void as_end_init( struct as_end *end, IAppServiceConnection *owner );
extern void as_end_cleanup( struct as_end *end );
/* OPEN; returns an AppServiceConnectionStatus, and on success the end is open */
extern UINT32 as_link_open( struct as_end *end, const WCHAR *family, UINT32 family_len, const WCHAR *name,
                            UINT32 name_len );
/* LAUNCH (FullTrustProcessLauncher): the broker's HRESULT */
extern HRESULT as_link_launch( const WCHAR *app, UINT32 app_len, const WCHAR *group, UINT32 group_len );
/* send one message (a request when response is FALSE); FALSE when the end is closed or the pipe broke */
extern BOOL as_link_send( struct as_end *end, UINT32 request_id, BOOL response, UINT32 status, const BYTE *data,
                          SIZE_T size );
/* a request of this end: add a wait (call under as_cs) */
extern struct as_wait *as_wait_add( struct as_end *end );
extern void as_wait_free( struct as_wait *wait );
/* the local Close: CLOSE to the broker, the end's waits fail, no ServiceClosed here */
extern void as_link_close( struct as_end *end );
extern HRESULT WINAPI WexAppServiceHost( WEX_APPSERVICE_INCOMING callback, void *context );
/* a received message of size bytes is gone (a request's, when the request object is destroyed) */
extern void as_link_received_free( SIZE_T size );

/* appservice.c, called by the link on a threadpool thread (with a reference on the connection). The request takes
 * data and calls as_link_received_free( size ) when it is done with it. */
extern void as_connection_request( IAppServiceConnection *connection, UINT32 request_id, BYTE *data, SIZE_T size );
/* the end of one of this module's connections (NULL for any other object) */
extern struct as_end *as_connection_end( IAppServiceConnection *connection );
extern void as_connection_closed( IAppServiceConnection *connection, UINT32 status );
extern HRESULT as_connection_create_provider( const WCHAR *name, UINT32 name_len, struct as_end **end,
                                              IAppServiceConnection **out );

/* activation_link.c and what it uses of appservice_link.c (wine/wex_activation.h) */
extern HRESULT as_link_control( UINT16 kind, UINT16 answer, const void *data, UINT32 size, UINT32 *flags, UINT64 *total );
extern void as_link_activation_done( UINT32 id, HRESULT hr );
extern BOOL as_own_record_names( const char *keyword );
extern void as_activation_chunk( const struct appservice_header *hdr, const BYTE *payload, UINT32 len );
extern void as_activation_broken(void);

#endif /* __WINE_WINDOWS_APPLICATIONMODEL_APPSERVICE_PRIVATE_H */
