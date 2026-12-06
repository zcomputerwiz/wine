/*
 * Windows.ApplicationModel.AppService: the link to the app-service broker (WineExplorer docs/uwp/APP_SERVICES.md §2,
 * §3; protocol in wine/appservice_broker.h)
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
 *
 * One pipe per process to the broker of its user and session, opened on first use and opened again after it broke:
 *
 *  - The broker's server is checked (wex_pipe_server_is: appservicebroker.exe in the system directory, ordinary
 *    token) before anything is sent.
 *  - Phase 3 has no starter service yet: a process whose own token is ordinary (not an AppContainer, not restricted,
 *    not low, not elevated) starts the broker itself, by its absolute path in the system directory, with no
 *    arguments and no inherited handles. Any other caller gets AppUnavailable while no broker runs (a known
 *    limitation until the wexhost starter, APP_SERVICES.md §2).
 *  - A reader thread takes every message: answers to opens and HOST, connections that come in (INCOMING), the
 *    chunks of messages, which it acknowledges as soon as they are copied (relay rule e), acknowledgements, and
 *    CLOSED. Requests, responses' waiters and events go to threadpool threads; the reader never waits on the
 *    application.
 *  - Sending keeps at most APPSERVICE_WINDOW bytes unacknowledged per end; one message at a time per end.
 *  - When the pipe breaks, every open end is closed as if the broker had sent CLOSED Unknown.
 */

#include "appservice_private.h"

#include <sddl.h>

#include "wine/debug.h"
#include "wine/wex_pipe.h"

WINE_DEFAULT_DEBUG_CHANNEL(model);

CRITICAL_SECTION as_cs;
static CRITICAL_SECTION_DEBUG as_cs_debug =
{
    0, 0, &as_cs,
    { &as_cs_debug.ProcessLocksList, &as_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": as_cs") }
};
CRITICAL_SECTION as_cs = { &as_cs_debug, -1, 0, 0, 0, 0 };

/* the pipe's writer side: one pipe message at a time */
static CRITICAL_SECTION write_cs;
static CRITICAL_SECTION_DEBUG write_cs_debug =
{
    0, 0, &write_cs,
    { &write_cs_debug.ProcessLocksList, &write_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": write_cs") }
};
static CRITICAL_SECTION write_cs = { &write_cs_debug, -1, 0, 0, 0, 0 };

/* one connect at a time */
static CRITICAL_SECTION connect_cs;
static CRITICAL_SECTION_DEBUG connect_cs_debug =
{
    0, 0, &connect_cs,
    { &connect_cs_debug.ProcessLocksList, &connect_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": connect_cs") }
};
static CRITICAL_SECTION connect_cs = { &connect_cs_debug, -1, 0, 0, 0, 0 };

#define LINK_WRITE_TIMEOUT_MS   30000
#define LINK_START_WAIT_MS      5000
#define LINK_CONTROL_WAIT_MS    40000   /* an open waits up to 25 s at the broker for its provider */

/* an OPEN or HOST waiting for its answer */
struct ctl_wait
{
    struct list    entry;
    UINT32         request_id;
    UINT16         answer;          /* OPENED or HOSTED */
    HANDLE         event;
    BOOL           done;
    UINT32         status;
    struct as_end *end;             /* OPEN: the end the reader opens on success */
};

static HANDLE link_pipe;            /* guarded by write_cs for writes; NULL while there is no link */
static HANDLE link_write_event;
static BOOL link_up;                /* as_cs */
static struct list link_ends = LIST_INIT( link_ends );       /* as_cs: open ends */
static struct list ctl_waits = LIST_INIT( ctl_waits );       /* as_cs */
static UINT32 next_ctl_request = 1;
static WEX_APPSERVICE_INCOMING host_callback;                 /* as_cs */
static void *host_context;

/* ---- the pipe ---- */

static BOOL link_write( UINT16 kind, UINT32 connection, UINT32 request_id, UINT32 status, UINT32 flags, UINT64 total,
                        const void *payload, UINT32 len )
{
    static BYTE buffer[APPSERVICE_PIPE_MESSAGE];
    struct appservice_header *hdr = (struct appservice_header *)buffer;
    DWORD done = 0, err = ERROR_BROKEN_PIPE;

    if (len > APPSERVICE_PIPE_MESSAGE - sizeof(*hdr)) return FALSE;
    EnterCriticalSection( &write_cs );
    if (link_pipe)
    {
        memset( hdr, 0, sizeof(*hdr) );
        hdr->magic = APPSERVICE_MAGIC;
        hdr->version = APPSERVICE_VERSION;
        hdr->kind = kind;
        hdr->size = sizeof(*hdr) + len;
        hdr->connection = connection;
        hdr->request_id = request_id;
        hdr->status = status;
        hdr->flags = flags;
        hdr->total = total;
        if (len) memcpy( buffer + sizeof(*hdr), payload, len );
        err = wex_pipe_io( link_pipe, TRUE, buffer, hdr->size, &done, link_write_event, LINK_WRITE_TIMEOUT_MS );
        /* a write that cannot finish leaves the pipe unusable: the reader sees it break */
        if (err || done != hdr->size) CancelIoEx( link_pipe, NULL );
    }
    LeaveCriticalSection( &write_cs );
    return !err && done == sizeof(*hdr) + len;
}

/* Whether this process may start the broker itself (phase 3): its token is ordinary and not elevated. */
static BOOL may_start_broker(void)
{
    TOKEN_ELEVATION elevation = { 0 };
    HANDLE token;
    DWORD size;
    BOOL ok;

    if (!OpenThreadToken( GetCurrentThread(), TOKEN_QUERY, TRUE, &token ) &&
        !OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token ))
        return FALSE;
    ok = wex_token_is_ordinary( token ) &&
         GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &size ) && !elevation.TokenIsElevated;
    CloseHandle( token );
    return ok;
}

static BOOL start_broker(void)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR path[MAX_PATH];
    UINT len;

    if (!(len = GetSystemDirectoryW( path, MAX_PATH )) || len + 22 >= MAX_PATH) return FALSE;
    wcscat( path, L"\\" APPSERVICE_BROKER_IMAGE );
    /* no arguments, no inherited handles, nothing of the caller's window */
    if (!CreateProcessW( path, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, NULL, &si, &pi ))
    {
        WARN( "cannot start the app-service broker: %lu\n", GetLastError() );
        return FALSE;
    }
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    TRACE( "started the app-service broker\n" );
    return TRUE;
}

static BOOL pipe_name( WCHAR *name, size_t size )
{
    char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *user = (TOKEN_USER *)buffer;
    DWORD len, session = 0;
    WCHAR *sid;
    HANDLE token;
    BOOL ok;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    ok = GetTokenInformation( token, TokenUser, buffer, sizeof(buffer), &len );
    CloseHandle( token );
    if (!ok || !ConvertSidToStringSidW( user->User.Sid, &sid )) return FALSE;
    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    swprintf( name, size, L"%s%s-%lu", APPSERVICE_PIPE_PREFIX, sid, session );
    LocalFree( sid );
    return TRUE;
}

/* ---- the reader ---- */

struct work
{
    enum { WORK_REQUEST, WORK_CLOSED, WORK_INCOMING } kind;
    IAppServiceConnection *connection;      /* a reference */
    UINT32 request_id, status;
    BYTE *data;
    SIZE_T size;
    WEX_APPSERVICE_INCOMING callback;
    void *context;
    HSTRING family;
};

static void CALLBACK work_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    struct work *work = arg;

    switch (work->kind)
    {
    case WORK_REQUEST:
        as_connection_request( work->connection, work->request_id, work->data, work->size );
        break;
    case WORK_CLOSED:
        as_connection_closed( work->connection, work->status );
        break;
    case WORK_INCOMING:
        work->callback( work->context, (IInspectable *)work->connection, work->family );
        WindowsDeleteString( work->family );
        break;
    }
    IAppServiceConnection_Release( work->connection );
    free( work );
}

static void queue_work( struct work *work )
{
    if (!TrySubmitThreadpoolCallback( work_proc, work, NULL ))
    {
        ERR( "cannot queue app-service work: %lu\n", GetLastError() );
        free( work->data );
        WindowsDeleteString( work->family );
        IAppServiceConnection_Release( work->connection );
        free( work );
    }
}

static void fail_waits( struct as_end *end, UINT32 status )
{
    struct as_wait *wait, *next;

    LIST_FOR_EACH_ENTRY_SAFE( wait, next, &end->waits, struct as_wait, entry )
    {
        list_remove( &wait->entry );
        list_init( &wait->entry );
        wait->done = TRUE;
        wait->status = status;
        SetEvent( wait->event );
    }
}

/* The end is closed (under as_cs): it leaves the link, its waits fail, its senders wake up. Returns the link's
 * reference on its connection, which the caller releases outside the lock (or hands to the ServiceClosed work). */
static IAppServiceConnection *end_closed( struct as_end *end, UINT32 wait_status )
{
    if (!end->open) return NULL;
    end->open = FALSE;
    end->closed = TRUE;
    list_remove( &end->entry );
    fail_waits( end, wait_status );
    free( end->in_data );
    end->in_data = NULL;
    WakeAllConditionVariable( &end->room );
    return end->owner;
}

static struct as_end *find_end( UINT32 id )
{
    struct as_end *end;

    LIST_FOR_EACH_ENTRY( end, &link_ends, struct as_end, entry ) if (end->id == id) return end;
    return NULL;
}

static struct ctl_wait *find_ctl( UINT32 request_id, UINT16 answer )
{
    struct ctl_wait *wait;

    LIST_FOR_EACH_ENTRY( wait, &ctl_waits, struct ctl_wait, entry )
        if (wait->request_id == request_id && wait->answer == answer) return wait;
    return NULL;
}

/* a chunk for end (under as_cs); returns the bytes to acknowledge */
static UINT32 receive_chunk( struct as_end *end, const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    struct as_wait *wait;
    struct work *work;

    if (hdr->flags & APPSERVICE_FLAG_FIRST)
    {
        if (end->in_data || hdr->total > APPSERVICE_MAX_MESSAGE)
        {
            WARN( "end %u: a malformed message from the broker\n", end->id );
            return len;
        }
        end->in_total = hdr->total;
        end->in_got = 0;
        end->in_request = hdr->request_id;
        end->in_flags = hdr->flags;
        end->in_status = hdr->status;
        end->in_drop = !(end->in_data = malloc( hdr->total ? hdr->total : 1 ));
        if (end->in_drop) WARN( "end %u: no memory for a message of %I64u bytes\n", end->id, hdr->total );
    }
    else if (!end->in_data && !end->in_drop) return len;   /* the broker never sends this */
    if (len > end->in_total - end->in_got) return len;
    if (end->in_data) memcpy( end->in_data + end->in_got, payload, len );
    end->in_got += len;
    if (!(hdr->flags & APPSERVICE_FLAG_LAST)) return len;
    if (end->in_got != end->in_total)
    {
        free( end->in_data );
        end->in_data = NULL;
        end->in_drop = FALSE;
        return len;
    }

    if (end->in_flags & APPSERVICE_FLAG_RESPONSE)
    {
        LIST_FOR_EACH_ENTRY( wait, &end->waits, struct as_wait, entry )
        {
            if (wait->id != end->in_request) continue;
            list_remove( &wait->entry );
            list_init( &wait->entry );
            wait->done = TRUE;
            wait->status = end->in_drop ? APPSERVICE_RESPONSE_FAILURE : end->in_status;
            wait->data = end->in_data;
            wait->size = end->in_total;
            end->in_data = NULL;
            SetEvent( wait->event );
            break;
        }
    }
    else if (!end->in_drop && (work = calloc( 1, sizeof(*work) )))
    {
        work->kind = WORK_REQUEST;
        work->connection = end->owner;
        IAppServiceConnection_AddRef( work->connection );
        work->request_id = end->in_request;
        work->data = end->in_data;
        work->size = end->in_total;
        end->in_data = NULL;
        queue_work( work );
    }
    free( end->in_data );
    end->in_data = NULL;
    end->in_drop = FALSE;
    return len;
}

static void handle_incoming( const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    IAppServiceConnection *connection;
    WEX_APPSERVICE_INCOMING callback;
    struct as_end *end;
    struct work *work;
    void *context;
    UINT32 name_len, family_len;

    if (hdr->total > len || hdr->total % sizeof(WCHAR) || len % sizeof(WCHAR)) return;
    name_len = hdr->total / sizeof(WCHAR);
    family_len = (len - hdr->total) / sizeof(WCHAR);
    if (!name_len || name_len > APPSERVICE_NAME_MAX || family_len > APPSERVICE_FAMILY_MAX) return;
    EnterCriticalSection( &as_cs );
    callback = host_callback;
    context = host_context;
    LeaveCriticalSection( &as_cs );
    /* no host here: the broker closes the connection when this process ends */
    if (!callback || FAILED(as_connection_create_provider( (const WCHAR *)payload, name_len, &end, &connection )))
    {
        link_write( APPSERVICE_CLOSE, hdr->connection, 0, 0, 0, 0, NULL, 0 );
        return;
    }
    if (!(work = calloc( 1, sizeof(*work) )) ||
        FAILED(WindowsCreateString( (const WCHAR *)(payload + hdr->total), family_len, &work->family )))
    {
        free( work );
        link_write( APPSERVICE_CLOSE, hdr->connection, 0, 0, 0, 0, NULL, 0 );
        IAppServiceConnection_Release( connection );
        return;
    }
    EnterCriticalSection( &as_cs );
    end->id = hdr->connection;
    end->open = TRUE;
    end->provider = TRUE;
    list_add_tail( &link_ends, &end->entry );   /* the link keeps the creation reference */
    LeaveCriticalSection( &as_cs );
    work->kind = WORK_INCOMING;
    work->connection = connection;
    IAppServiceConnection_AddRef( connection );
    work->callback = callback;
    work->context = context;
    queue_work( work );
}

static void dispatch( const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    IAppServiceConnection *closed = NULL;
    struct ctl_wait *ctl;
    struct as_end *end;
    struct work *work;
    UINT32 ack = 0;

    if (hdr->kind == APPSERVICE_INCOMING)
    {
        handle_incoming( hdr, payload, len );
        return;
    }
    EnterCriticalSection( &as_cs );
    switch (hdr->kind)
    {
    case APPSERVICE_OPENED:
    case APPSERVICE_HOSTED:
        if (!(ctl = find_ctl( hdr->request_id, hdr->kind ))) break;
        list_remove( &ctl->entry );
        list_init( &ctl->entry );
        ctl->status = hdr->status;
        /* the end opens here, before any chunk of its can be read */
        if (hdr->kind == APPSERVICE_OPENED && !hdr->status && ctl->end)
        {
            ctl->end->id = hdr->connection;
            ctl->end->open = TRUE;
            ctl->end->closed = FALSE;
            ctl->end->unacked = 0;
            list_add_tail( &link_ends, &ctl->end->entry );
            IAppServiceConnection_AddRef( ctl->end->owner );
        }
        ctl->done = TRUE;
        SetEvent( ctl->event );
        break;
    case APPSERVICE_DATA:
        if ((end = find_end( hdr->connection ))) ack = receive_chunk( end, hdr, payload, len );
        break;
    case APPSERVICE_ACK:
        if (!(end = find_end( hdr->connection ))) break;
        end->unacked = hdr->total > end->unacked ? 0 : end->unacked - hdr->total;
        WakeAllConditionVariable( &end->room );
        break;
    case APPSERVICE_CLOSED:
        if (!(end = find_end( hdr->connection ))) break;
        /* a request under way gets the closed connection's answer */
        if ((closed = end_closed( end, APPSERVICE_RESPONSE_FAILURE )) && (work = calloc( 1, sizeof(*work) )))
        {
            work->kind = WORK_CLOSED;
            work->connection = closed;     /* the link's reference goes to the work */
            work->status = hdr->status;
            closed = NULL;
            LeaveCriticalSection( &as_cs );
            queue_work( work );
            return;
        }
        break;
    default:
        break;
    }
    LeaveCriticalSection( &as_cs );
    if (closed) IAppServiceConnection_Release( closed );
    if (ack) link_write( APPSERVICE_ACK, hdr->connection, 0, 0, 0, ack, NULL, 0 );
}

/* the pipe broke: every open end closes with Unknown, every control wait fails */
static void link_broken(void)
{
    struct ctl_wait *ctl, *next_ctl;
    IAppServiceConnection *closed;
    struct as_end *end;
    struct work *work;
    struct list *head;

    EnterCriticalSection( &as_cs );
    link_up = FALSE;
    host_callback = NULL;
    LIST_FOR_EACH_ENTRY_SAFE( ctl, next_ctl, &ctl_waits, struct ctl_wait, entry )
    {
        list_remove( &ctl->entry );
        list_init( &ctl->entry );
        ctl->done = TRUE;
        ctl->status = ctl->answer == APPSERVICE_OPENED ? APPSERVICE_STATUS_APP_UNAVAILABLE : E_FAIL;
        SetEvent( ctl->event );
    }
    while ((head = list_head( &link_ends )))
    {
        end = LIST_ENTRY( head, struct as_end, entry );
        if (!(closed = end_closed( end, APPSERVICE_RESPONSE_FAILURE ))) continue;
        if ((work = calloc( 1, sizeof(*work) )))
        {
            work->kind = WORK_CLOSED;
            work->connection = closed;
            work->status = APPSERVICE_CLOSED_UNKNOWN;
            LeaveCriticalSection( &as_cs );
            queue_work( work );
            EnterCriticalSection( &as_cs );
        }
        else
        {
            LeaveCriticalSection( &as_cs );
            IAppServiceConnection_Release( closed );
            EnterCriticalSection( &as_cs );
        }
    }
    LeaveCriticalSection( &as_cs );
}

static DWORD WINAPI reader_thread( void *arg )
{
    HANDLE pipe = arg, event = CreateEventW( NULL, TRUE, FALSE, NULL );
    BYTE *buffer = malloc( APPSERVICE_PIPE_MESSAGE );
    const struct appservice_header *hdr = (const struct appservice_header *)buffer;
    DWORD size, err;

    SetThreadDescription( GetCurrentThread(), L"wine_appservice_link" );
    while (event && buffer)
    {
        if ((err = wex_pipe_io( pipe, FALSE, buffer, APPSERVICE_PIPE_MESSAGE, &size, event, INFINITE )))
        {
            TRACE( "the broker's pipe broke: %lu\n", err );
            break;
        }
        if (size < sizeof(*hdr) || hdr->magic != APPSERVICE_MAGIC || hdr->version != APPSERVICE_VERSION ||
            hdr->size != size)
        {
            WARN( "a malformed message from the broker\n" );
            break;
        }
        dispatch( hdr, buffer + sizeof(*hdr), size - sizeof(*hdr) );
    }
    link_broken();
    EnterCriticalSection( &write_cs );
    if (link_pipe == pipe) link_pipe = NULL;
    LeaveCriticalSection( &write_cs );
    CloseHandle( pipe );
    if (event) CloseHandle( event );
    free( buffer );
    return 0;
}

/* The link, opened when there is none. FALSE with *status AppUnavailable when no broker can be reached. */
static BOOL link_get( UINT32 *status )
{
    WCHAR name[256];
    HANDLE pipe, thread;
    DWORD start;
    BOOL up, started = FALSE;

    EnterCriticalSection( &connect_cs );
    EnterCriticalSection( &as_cs );
    up = link_up;
    LeaveCriticalSection( &as_cs );
    if (up)
    {
        LeaveCriticalSection( &connect_cs );
        return TRUE;
    }
    *status = APPSERVICE_STATUS_APP_UNAVAILABLE;
    if (!pipe_name( name, ARRAY_SIZE(name) )) goto failed;
    start = GetTickCount();
    for (;;)
    {
        if ((pipe = wex_pipe_connect( name, 2000 )) != INVALID_HANDLE_VALUE) break;
        if (GetLastError() == ERROR_FILE_NOT_FOUND && !started)
        {
            if (!may_start_broker())
            {
                WARN( "no app-service broker runs, and this process may not start it\n" );
                goto failed;
            }
            if (!(started = start_broker())) goto failed;
        }
        if (GetTickCount() - start > LINK_START_WAIT_MS) goto failed;
        Sleep( 50 );
    }
    /* who serves the pipe, before anything is sent */
    if (!wex_pipe_server_is( pipe, APPSERVICE_BROKER_IMAGE ))
    {
        ERR( "the app-service pipe is not served by the broker\n" );
        CloseHandle( pipe );
        goto failed;
    }
    if (!link_write_event && !(link_write_event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        CloseHandle( pipe );
        goto failed;
    }
    EnterCriticalSection( &write_cs );
    link_pipe = pipe;
    LeaveCriticalSection( &write_cs );
    EnterCriticalSection( &as_cs );
    link_up = TRUE;
    LeaveCriticalSection( &as_cs );
    if (!(thread = CreateThread( NULL, 0, reader_thread, pipe, 0, NULL )))
    {
        EnterCriticalSection( &write_cs );
        link_pipe = NULL;
        LeaveCriticalSection( &write_cs );
        EnterCriticalSection( &as_cs );
        link_up = FALSE;
        LeaveCriticalSection( &as_cs );
        CloseHandle( pipe );
        goto failed;
    }
    CloseHandle( thread );
    LeaveCriticalSection( &connect_cs );
    return TRUE;

failed:
    LeaveCriticalSection( &connect_cs );
    return FALSE;
}

/* send a control message and wait for its answer: the answer's status, or *status untouched on failure */
static BOOL control( UINT16 kind, UINT16 answer, const void *payload, UINT32 len, UINT64 total, struct as_end *end,
                     UINT32 *status )
{
    struct ctl_wait wait = { 0 };
    BOOL ok;

    if (!(wait.event = CreateEventW( NULL, TRUE, FALSE, NULL ))) return FALSE;
    wait.answer = answer;
    wait.end = end;
    EnterCriticalSection( &as_cs );
    wait.request_id = next_ctl_request++;
    if (!next_ctl_request) next_ctl_request = 1;
    list_add_tail( &ctl_waits, &wait.entry );
    LeaveCriticalSection( &as_cs );
    ok = link_write( kind, 0, wait.request_id, 0, 0, total, payload, len ) &&
         WaitForSingleObject( wait.event, LINK_CONTROL_WAIT_MS ) == WAIT_OBJECT_0;
    EnterCriticalSection( &as_cs );
    list_remove( &wait.entry );
    if (wait.done) *status = wait.status;
    ok = ok && wait.done;
    LeaveCriticalSection( &as_cs );
    CloseHandle( wait.event );
    return ok;
}

/* ---- the ends ---- */

void as_end_init( struct as_end *end, IAppServiceConnection *owner )
{
    end->owner = owner;
    InitializeConditionVariable( &end->room );
    InitializeCriticalSection( &end->send_cs );
    list_init( &end->waits );
    list_init( &end->entry );
    end->next_request = 1;
}

void as_end_cleanup( struct as_end *end )
{
    free( end->in_data );
    DeleteCriticalSection( &end->send_cs );
}

UINT32 as_link_open( struct as_end *end, const WCHAR *family, UINT32 family_len, const WCHAR *name, UINT32 name_len )
{
    WCHAR payload[APPSERVICE_FAMILY_MAX + APPSERVICE_NAME_MAX];
    UINT32 status = APPSERVICE_STATUS_UNKNOWN;

    /* the broker answers anything longer with Unknown too; nothing is sent for it */
    if (family_len > APPSERVICE_FAMILY_MAX || name_len > APPSERVICE_NAME_MAX) return APPSERVICE_STATUS_UNKNOWN;
    if (!link_get( &status )) return status;
    memcpy( payload, family, family_len * sizeof(WCHAR) );
    memcpy( payload + family_len, name, name_len * sizeof(WCHAR) );
    if (!control( APPSERVICE_OPEN, APPSERVICE_OPENED, payload, (family_len + name_len) * sizeof(WCHAR),
                  family_len * sizeof(WCHAR), end, &status ))
        return APPSERVICE_STATUS_APP_UNAVAILABLE;
    TRACE( "open of %s in %s: %u (end %u)\n", debugstr_wn( name, name_len ), debugstr_wn( family, family_len ),
           status, end->id );
    return status;
}

BOOL as_link_send( struct as_end *end, UINT32 request_id, BOOL response, UINT32 status, const BYTE *data, SIZE_T size )
{
    const SIZE_T chunk = APPSERVICE_PIPE_MESSAGE - sizeof(struct appservice_header);
    SIZE_T sent = 0;
    BOOL ok = TRUE;
    UINT32 id;

    EnterCriticalSection( &end->send_cs );
    do
    {
        UINT32 n = size - sent > chunk ? chunk : size - sent;
        UINT32 flags = (response ? APPSERVICE_FLAG_RESPONSE : 0) | (!sent ? APPSERVICE_FLAG_FIRST : 0) |
                       (sent + n == size ? APPSERVICE_FLAG_LAST : 0);

        EnterCriticalSection( &as_cs );
        while (end->open && end->unacked + n > APPSERVICE_WINDOW)
            SleepConditionVariableCS( &end->room, &as_cs, INFINITE );
        if ((ok = end->open)) end->unacked += n;
        id = end->id;
        LeaveCriticalSection( &as_cs );
        if (!ok) break;
        if (!(ok = link_write( APPSERVICE_DATA, id, request_id, status, flags, sent ? 0 : size, data + sent, n ))) break;
        sent += n;
    } while (sent < size);
    LeaveCriticalSection( &end->send_cs );
    return ok;
}

struct as_wait *as_wait_add( struct as_end *end )
{
    struct as_wait *wait;

    if (!(wait = calloc( 1, sizeof(*wait) ))) return NULL;
    if (!(wait->event = CreateEventW( NULL, TRUE, FALSE, NULL )))
    {
        free( wait );
        return NULL;
    }
    wait->id = end->next_request++;
    if (!end->next_request) end->next_request = 1;
    list_add_tail( &end->waits, &wait->entry );
    return wait;
}

void as_wait_free( struct as_wait *wait )
{
    EnterCriticalSection( &as_cs );
    list_remove( &wait->entry );
    LeaveCriticalSection( &as_cs );
    CloseHandle( wait->event );
    free( wait->data );
    free( wait );
}

void as_link_close( struct as_end *end )
{
    IAppServiceConnection *closed;
    UINT32 id = end->id;

    EnterCriticalSection( &as_cs );
    closed = end_closed( end, APPSERVICE_RESPONSE_FAILURE );
    LeaveCriticalSection( &as_cs );
    if (!closed) return;
    link_write( APPSERVICE_CLOSE, id, 0, 0, 0, 0, NULL, 0 );
    IAppServiceConnection_Release( closed );
}

/* ---- the provider (phase 3: before BackgroundActivated) ---- */

HRESULT WINAPI WexAppServiceHost( WEX_APPSERVICE_INCOMING callback, void *context )
{
    UINT32 status = E_FAIL;

    TRACE( "callback %p, context %p.\n", callback, context );
    if (!callback) return E_POINTER;
    if (!link_get( &status )) return HRESULT_FROM_WIN32( ERROR_SERVICE_NOT_ACTIVE );
    /* set first: an INCOMING may come right after HOSTED */
    EnterCriticalSection( &as_cs );
    host_callback = callback;
    host_context = context;
    LeaveCriticalSection( &as_cs );
    status = E_FAIL;
    if (!control( APPSERVICE_HOST, APPSERVICE_HOSTED, NULL, 0, 0, NULL, &status ) || status)
    {
        EnterCriticalSection( &as_cs );
        if (host_callback == callback && host_context == context) host_callback = NULL;
        LeaveCriticalSection( &as_cs );
        return status ? (HRESULT)status : E_FAIL;
    }
    return S_OK;
}
