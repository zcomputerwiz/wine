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
 *    chunks of messages, acknowledgements, and CLOSED. Requests, responses' waiters and events go to threadpool
 *    threads; the reader never waits on the application.
 *  - A chunk is acknowledged once copied (relay rule e) while the process holds at most APPSERVICE_RECEIVER_BUDGET
 *    bytes of received messages (from the first chunk until the buffer, or the request made of it, is gone). Over
 *    it, acknowledgements are owed and sent as memory is freed, so the broker sees a slow receiver and stops the
 *    sender. While the complete messages alone are under the budget, the oldest message in progress is still
 *    acknowledged, so partly received messages cannot hold each other up (may_ack). Buffers grow with the chunks
 *    received, not with the total a peer announces.
 *  - A provider's end holds its requests and its close until the host's callback for it has returned, so the
 *    callback subscribes RequestReceived before any request is raised.
 *  - After the pipe breaks, a process that hosted registers again once (a new broker, started by whoever may).
 *  - Phase 4: twinapi.appcore hosts through WexAppServiceHostEx. Its connections end as background tasks (the
 *    broker's close cancels the task instead of raising ServiceClosed), it learns from HOSTED whether the broker
 *    started the process for an open, and an open of the same process waits for its registration under way.
 *  - Sending keeps at most APPSERVICE_WINDOW bytes unacknowledged per end; one message at a time per end.
 *  - When the pipe breaks, every open end is closed as if the broker had sent CLOSED Unknown.
 */

#include "appservice_private.h"

#include <sddl.h>
#include "appmodel.h"

#include "wine/debug.h"
#include "wine/wex_pipe.h"
#include "wine/wex_shell_start.h"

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
#define LINK_START_WAIT_MS      10000   /* a broker the session starter starts is a new Wine process */
#define LINK_CONTROL_WAIT_MS    75000   /* an open waits up to 60 s at the broker for its provider to accept */
#define LINK_ACTIVATE_WAIT_MS   120000  /* an activation 10 s for its text, 60 s for the application to ask, 30 s for its answer, and the start */

/* an OPEN or HOST waiting for its answer */
struct ctl_wait
{
    struct list    entry;
    UINT32         request_id;
    UINT16         answer;          /* OPENED or HOSTED */
    HANDLE         event;
    BOOL           done;
    UINT32         status;
    UINT32         flags;           /* HOSTED: APPSERVICE_HOSTED_BACKGROUND; LISTENING */
    UINT64         total;           /* ACTIVATED: the process id */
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
/* the end of a connection that came to the host (WexAppServiceHostEx): set by the app's last registration, kept across
 * re-registrations after a broken pipe (they register the same callback and context) */
static WEX_APPSERVICE_CLOSED host_closed;                     /* as_cs */
/* registrations of WexAppServiceHostEx under way: an open of this process waits for them (as_cs) */
static unsigned int host_pending;
static CONDITION_VARIABLE host_pending_done = CONDITION_VARIABLE_INIT;
static UINT64 recv_held;            /* as_cs: bytes of received messages held (APPSERVICE_RECEIVER_BUDGET) */
static UINT64 recv_complete;        /* as_cs: the part of them in complete messages (requests, responses) */
static UINT64 recv_seq;             /* as_cs: counts first chunks */

/* re-HOST after a broken pipe (as_cs): one rehoster per process, a threadpool timer re-armed between tries */
static PTP_TIMER rehost_timer;
static BOOL rehost_running;
static WEX_APPSERVICE_INCOMING rehost_callback;
static void *rehost_context;
static DWORD rehost_delay;
static unsigned int rehost_tries;
/* bumped by each WexAppServiceHost call of the app: a rehoster started before it never registers its old callback
 * over the app's new one */
static LONG host_gen;
static LONG rehost_gen;
/* a host whose rehoster gave up: the next link this process opens registers it again (lazy re-HOST) */
static WEX_APPSERVICE_INCOMING lost_callback;
static void *lost_context;

#define REHOST_FIRST_MS     1000    /* 1, 2, 4 ... s */
#define REHOST_MAX_MS       60000   /* between tries at most */
#define REHOST_TRIES        20      /* per outage (about 15 minutes); a HOSTED starts the count again */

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

/* Whether this process may start the broker itself (phase 3). The broker runs with the process token, never a
 * thread's, so that is the one checked: ordinary and not elevated, the broker's own rule for itself. */
static BOOL may_start_broker(void)
{
    HANDLE token;
    BOOL ok;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return FALSE;
    ok = wex_token_is_ordinary_unelevated( token );
    CloseHandle( token );
    return ok;
}

/* The broker is an ordinary program of the user. An elevated program hosts and launches nothing through it: it would act
 * for whoever the broker names. It may open a service, as on Windows. The process token is asked, never a thread's; one
 * that does not answer counts as elevated. */
static BOOL process_is_elevated(void)
{
    TOKEN_ELEVATION elevation = { 1 };
    HANDLE token;
    DWORD len;

    if (!OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &token )) return TRUE;
    if (!GetTokenInformation( token, TokenElevation, &elevation, sizeof(elevation), &len )) elevation.TokenIsElevated = 1;
    CloseHandle( token );
    return elevation.TokenIsElevated != 0;
}

#define SHELL_START_WAIT_MS 10000   /* a new process on a busy machine; as long as for the session's starter */
#define SHELL_ASK_AGAIN_MS  2500    /* longer than a broker needs to end, and than the shell's pause between two starts */

/* The user's shell starts the broker with its own environment, so that what the broker starts has a screen. *found: there is a
 * shell to ask; when it is there, its answer counts. */
static BOOL start_broker_shell( BOOL *found )
{
    HRESULT hr = wex_shell_start_ask( WEX_SHELL_START_BROKER, NULL, NULL, SHELL_START_WAIT_MS, NULL, found );

    if (!*found) TRACE( "no shell to start the app-service broker: %#lx\n", hr );
    else if (FAILED(hr)) WARN( "the shell does not start the app-service broker: %#lx\n", hr );
    return *found && SUCCEEDED(hr);
}

/* The session starter (WineExplorer: wexhost's WexAppServiceStartBroker, a D-Bus-activated service of the user's
 * session bus): it starts system32's broker with the session's own token, whatever this process's token is, one
 * start at a time. FALSE when there is no starter (a prefix without WineExplorer's session, the tests' prefixes). */
static BOOL start_broker_session(void)
{
    DWORD (WINAPI *start)(void);
    HMODULE module;
    DWORD err = ERROR_NOT_SUPPORTED;

    if (!(module = LoadLibraryExW( L"wexhost.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32 ))) return FALSE;
    if ((start = (void *)GetProcAddress( module, "WexAppServiceStartBroker" ))) err = start();
    FreeLibrary( module );
    if (err) TRACE( "no session starter: %lu\n", err );
    else TRACE( "the session starter starts the app-service broker\n" );
    return !err;
}

static BOOL start_broker(void)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR path[MAX_PATH], dir[MAX_PATH];
    UINT len;

    if (!(len = GetSystemDirectoryW( dir, MAX_PATH )) || len + 22 >= MAX_PATH) return FALSE;
    swprintf( path, MAX_PATH, L"%s\\%s", dir, APPSERVICE_BROKER_IMAGE );
    /* no arguments, no inherited handles, nothing of the caller's window or current directory */
    if (!CreateProcessW( path, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, dir, &si, &pi ))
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
    struct list entry;                      /* in a provider end's held_work */
    enum { WORK_REQUEST, WORK_CLOSED, WORK_INCOMING } kind;
    IAppServiceConnection *connection;      /* a reference */
    struct as_end *end;                     /* WORK_INCOMING: the provider's end, inside connection */
    UINT32 request_id, status;
    BYTE *data;
    SIZE_T size;
    WEX_APPSERVICE_INCOMING callback;
    void *context;
    HSTRING family;
};

/* ---- the receiver's budget ---- */

struct owed_ack
{
    UINT32 id;
    UINT64 bytes;
};

/* the end whose message in progress started first (under as_cs) */
static struct as_end *oldest_receiving(void)
{
    struct as_end *end, *oldest = NULL;

    LIST_FOR_EACH_ENTRY( end, &link_ends, struct as_end, entry )
        if ((end->in_data || end->in_drop) && (!oldest || end->in_seq < oldest->in_seq)) oldest = end;
    return oldest;
}

/* Whether end's chunks are acknowledged now (under as_cs). Under the budget, all are. Over it, complete messages are
 * freed by the application as it handles them; messages in progress cannot free themselves, so while the complete
 * ones alone are under the budget, the oldest message in progress goes on (one message of the largest size more at
 * most), and the others wait. */
static BOOL may_ack( struct as_end *end, struct as_end *oldest )
{
    if (recv_held <= APPSERVICE_RECEIVER_BUDGET) return TRUE;
    return recv_complete < APPSERVICE_RECEIVER_BUDGET && end == oldest;
}

/* the owed acknowledgements that may go now (under as_cs; free() the array) */
static struct owed_ack *collect_acks( UINT32 *count )
{
    struct as_end *end, *oldest = recv_held > APPSERVICE_RECEIVER_BUDGET ? oldest_receiving() : NULL;
    struct owed_ack *acks = NULL;
    UINT32 n = 0;

    *count = 0;
    LIST_FOR_EACH_ENTRY( end, &link_ends, struct as_end, entry )
    {
        if (!end->owed || !may_ack( end, oldest )) continue;
        if (!acks && !(acks = calloc( list_count( &link_ends ), sizeof(*acks) ))) return NULL;
        acks[n].id = end->id;
        acks[n].bytes = end->owed;
        end->owed = 0;
        n++;
    }
    *count = n;
    return acks;
}

static void send_acks( struct owed_ack *acks, UINT32 count )
{
    UINT32 i;

    for (i = 0; i < count; i++) link_write( APPSERVICE_ACK, acks[i].id, 0, 0, 0, acks[i].bytes, NULL, 0 );
    free( acks );
}

/* under as_cs */
static void received_free( UINT64 size )
{
    recv_held -= size > recv_held ? recv_held : size;
}

void as_link_received_free( SIZE_T size )
{
    struct owed_ack *acks;
    UINT32 count;

    EnterCriticalSection( &as_cs );
    received_free( size );
    recv_complete -= size > recv_complete ? recv_complete : size;
    acks = collect_acks( &count );
    LeaveCriticalSection( &as_cs );
    send_acks( acks, count );
}

/* ---- work on threadpool threads ---- */

static void queue_work( struct work *work );

/* arm the timer for the next try in delay ms (under as_cs) */
static void rehost_arm( DWORD delay )
{
    LARGE_INTEGER due;
    FILETIME ft;

    due.QuadPart = -(LONGLONG)delay * 10000;
    ft.dwLowDateTime = due.u.LowPart;
    ft.dwHighDateTime = due.u.HighPart;
    SetThreadpoolTimer( rehost_timer, &ft, 0, 0 );
}

/* Register again with the broker after the pipe broke, with backoff, until HOSTED comes back (each outage starts
 * from the first delay) or the tries of one outage run out; then the next link this process opens tries once more
 * (link_get). A broker that refuses (E_ACCESSDENIED) is final. No thread waits between tries. */
static HRESULT host_register( WEX_APPSERVICE_INCOMING callback, void *context, const LONG *gen );

static void CALLBACK rehost_proc( TP_CALLBACK_INSTANCE *instance, void *context, TP_TIMER *timer )
{
    WEX_APPSERVICE_INCOMING callback;
    void *host_ctx;
    LONG gen;
    HRESULT hr;

    EnterCriticalSection( &as_cs );
    /* the app hosted again itself (WexAppServiceHost), or a host is registered already: nothing to do */
    if (host_callback || rehost_gen != host_gen)
    {
        rehost_running = FALSE;
        LeaveCriticalSection( &as_cs );
        return;
    }
    callback = rehost_callback;
    host_ctx = rehost_context;
    gen = rehost_gen;
    LeaveCriticalSection( &as_cs );
    hr = host_register( callback, host_ctx, &gen );
    EnterCriticalSection( &as_cs );
    if (hr == S_FALSE)
    {
        /* the app's own callback came first while this try ran */
        rehost_running = FALSE;
    }
    else if (SUCCEEDED(hr) && host_callback)
    {
        rehost_running = FALSE;
        TRACE( "hosting again after %u failed tries\n", rehost_tries );
    }
    else if (SUCCEEDED(hr))
    {
        /* hosted, but the pipe broke again since (link_broken cleared host_callback): a new outage */
        rehost_tries = 0;
        rehost_delay = REHOST_FIRST_MS;
        rehost_arm( rehost_delay );
    }
    else if (hr == E_ACCESSDENIED || ++rehost_tries >= REHOST_TRIES)
    {
        rehost_running = FALSE;
        if (hr != E_ACCESSDENIED && gen == host_gen && !host_callback)
        {
            lost_callback = callback;
            lost_context = host_ctx;
        }
        ERR( "the app-service provider is not hosted any more: %#lx after %u tries\n", hr, rehost_tries );
    }
    else
    {
        rehost_delay = min( rehost_delay * 2, REHOST_MAX_MS );
        rehost_arm( rehost_delay );
    }
    LeaveCriticalSection( &as_cs );
}

/* start the rehoster for callback, first try in delay ms (under as_cs); FALSE when one runs already or on failure */
static BOOL rehost_start( WEX_APPSERVICE_INCOMING callback, void *context, DWORD delay )
{
    if (rehost_running) return FALSE;
    if (!rehost_timer && !(rehost_timer = CreateThreadpoolTimer( rehost_proc, NULL, NULL )))
    {
        ERR( "cannot create the re-HOST timer: %lu\n", GetLastError() );
        return FALSE;
    }
    rehost_running = TRUE;
    rehost_callback = callback;
    rehost_context = context;
    rehost_gen = host_gen;
    rehost_tries = 0;
    rehost_delay = delay ? delay : REHOST_FIRST_MS;
    rehost_arm( delay );
    return TRUE;
}

/* ACCEPT for a provider's end, once: the broker answers the caller's open now. FALSE when it was accepted before, or
 * is closed. Never called with as_cs held. */
static BOOL end_accept( struct as_end *end )
{
    UINT32 id;

    EnterCriticalSection( &as_cs );
    if (!end->provider || end->accepted || !end->open)
    {
        LeaveCriticalSection( &as_cs );
        return FALSE;
    }
    end->accepted = TRUE;
    id = end->id;
    LeaveCriticalSection( &as_cs );
    TRACE( "connection %u accepted\n", id );
    link_write( APPSERVICE_ACCEPT, id, 0, 0, 0, 0, NULL, 0 );
    return TRUE;
}

HRESULT WINAPI WexAppServiceAccept( IInspectable *connection )
{
    IAppServiceConnection *conn;
    struct as_end *end;
    BOOL done;

    TRACE( "connection %p.\n", connection );
    if (!connection || FAILED(IInspectable_QueryInterface( connection, &IID_IAppServiceConnection, (void **)&conn )))
        return E_INVALIDARG;
    if (!(end = as_connection_end( conn )) || !end->provider)
    {
        IAppServiceConnection_Release( conn );
        return E_INVALIDARG;
    }
    done = end_accept( end );
    IAppServiceConnection_Release( conn );
    return done ? S_OK : S_FALSE;
}

static void CALLBACK work_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    struct work *work = arg, *held, *next;
    struct list ready;

    switch (work->kind)
    {
    case WORK_REQUEST:
        as_connection_request( work->connection, work->request_id, work->data, work->size );
        break;
    case WORK_CLOSED:
        /* a background task's connection: its task is canceled, ServiceClosed is not raised (measured) */
        if (work->end && work->end->task_closed)
            work->end->task_closed( work->end->task_context, (IInspectable *)work->connection, work->status );
        else
            as_connection_closed( work->connection, work->status );
        break;
    case WORK_INCOMING:
        work->callback( work->context, (IInspectable *)work->connection, work->family );
        WindowsDeleteString( work->family );
        /* a host that did not accept the connection itself: it has taken it now */
        end_accept( work->end );
        /* the host has subscribed what it wanted: the requests (and a close) that came meanwhile go, in order */
        list_init( &ready );
        EnterCriticalSection( &as_cs );
        work->end->incoming_done = TRUE;
        list_move_tail( &ready, &work->end->held_work );
        LeaveCriticalSection( &as_cs );
        LIST_FOR_EACH_ENTRY_SAFE( held, next, &ready, struct work, entry )
        {
            list_remove( &held->entry );
            queue_work( held );
        }
        break;
    }
    IAppServiceConnection_Release( work->connection );
    free( work );
}

/* Never called with as_cs held: a failure gives bytes back and may send acknowledgements. */
static void queue_work( struct work *work )
{
    if (TrySubmitThreadpoolCallback( work_proc, work, NULL )) return;
    ERR( "cannot queue app-service work %u: %lu\n", work->kind, GetLastError() );
    if (work->kind == WORK_INCOMING)
    {
        /* here and now, so that its end's held requests and close are not held forever. The provider's callback
         * then runs on the reader thread and would deadlock the link if it waited for broker traffic; accepted, as
         * this happens only when the thread pool is exhausted. */
        work_proc( NULL, work );
        return;
    }
    if (work->data) as_link_received_free( work->size );
    free( work->data );
    WindowsDeleteString( work->family );
    if (work->connection) IAppServiceConnection_Release( work->connection );
    free( work );
}

/* the works collected under as_cs, queued after it is left */
static void queue_works( struct list *later )
{
    struct work *work, *next;

    LIST_FOR_EACH_ENTRY_SAFE( work, next, later, struct work, entry )
    {
        list_remove( &work->entry );
        queue_work( work );
    }
}

/* a request or close for end: held while a provider's callback has not returned (under as_cs); TRUE if queued later */
static BOOL hold_work( struct as_end *end, struct work *work )
{
    if (end->incoming_done) return FALSE;
    list_add_tail( &end->held_work, &work->entry );
    return TRUE;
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
    if (end->in_data) received_free( end->in_got );
    free( end->in_data );
    end->in_data = NULL;
    end->in_drop = FALSE;
    end->owed = 0;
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

/* the message in progress is dropped (under as_cs) */
static void drop_message( struct as_end *end )
{
    if (end->in_data) received_free( end->in_got );
    free( end->in_data );
    end->in_data = NULL;
    end->in_drop = FALSE;
}

/* room for len more bytes of the message in progress: the buffer grows with what arrives, never to more than the
 * total (under as_cs) */
static BOOL grow_message( struct as_end *end, UINT32 len )
{
    UINT64 need = end->in_got + len, cap;
    BYTE *data;

    if (need <= end->in_cap) return TRUE;
    cap = end->in_cap * 2 > need ? end->in_cap * 2 : need;
    if (cap > end->in_total) cap = end->in_total;
    if (!(data = realloc( end->in_data, cap ))) return FALSE;
    end->in_data = data;
    end->in_cap = cap;
    return TRUE;
}

/* a chunk for end (under as_cs); returns the bytes to acknowledge now */
static UINT64 receive_chunk( struct as_end *end, const struct appservice_header *hdr, const BYTE *payload, UINT32 len,
                             struct list *later )
{
    struct as_end *oldest;
    struct as_wait *wait;
    struct work *work;
    UINT64 ack;

    if (hdr->flags & APPSERVICE_FLAG_FIRST)
    {
        if (end->in_data || end->in_drop || hdr->total > APPSERVICE_MAX_MESSAGE)
        {
            WARN( "end %u: a malformed message from the broker\n", end->id );
            return len;
        }
        end->in_total = hdr->total;
        end->in_got = end->in_cap = 0;
        end->in_seq = ++recv_seq;
        end->in_request = hdr->request_id;
        end->in_flags = hdr->flags;
        end->in_status = hdr->status;
        end->in_drop = !(end->in_data = malloc( 1 ));
    }
    else if (!end->in_data && !end->in_drop) return len;   /* the broker never sends this */
    if (len > end->in_total - end->in_got)
    {
        drop_message( end );
        return len;
    }
    if (end->in_data && !grow_message( end, len ))
    {
        WARN( "end %u: no memory for a message of %I64u bytes\n", end->id, end->in_total );
        drop_message( end );
        end->in_drop = TRUE;
    }
    if (end->in_data)
    {
        memcpy( end->in_data + end->in_got, payload, len );
        recv_held += len;
    }
    end->in_got += len;

    /* over the budget, acknowledgements wait (may_ack) */
    oldest = recv_held > APPSERVICE_RECEIVER_BUDGET ? oldest_receiving() : NULL;
    if (may_ack( end, oldest ))
    {
        ack = len + end->owed;
        end->owed = 0;
    }
    else
    {
        end->owed += len;
        ack = 0;
    }

    if (!(hdr->flags & APPSERVICE_FLAG_LAST)) return ack;
    if (end->in_got != end->in_total)
    {
        drop_message( end );
        return ack;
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
            wait->data = end->in_data;      /* as_wait_free gives its bytes back */
            wait->size = end->in_data ? end->in_total : 0;
            recv_complete += wait->size;
            end->in_data = NULL;
            SetEvent( wait->event );
            break;
        }
    }
    else if (end->in_data && (work = calloc( 1, sizeof(*work) )))
    {
        work->kind = WORK_REQUEST;
        work->connection = end->owner;
        IAppServiceConnection_AddRef( work->connection );
        work->request_id = end->in_request;
        work->data = end->in_data;          /* the request gives its bytes back */
        work->size = end->in_total;
        recv_complete += work->size;
        end->in_data = NULL;
        if (!hold_work( end, work )) list_add_tail( later, &work->entry );
    }
    drop_message( end );
    return ack;
}

static void handle_incoming( const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    IAppServiceConnection *connection;
    WEX_APPSERVICE_INCOMING callback;
    WEX_APPSERVICE_CLOSED closed;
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
    closed = host_closed;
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
    end->task_closed = closed;
    end->task_context = context;
    end->incoming_done = FALSE;                 /* its requests wait for the callback */
    list_add_tail( &link_ends, &end->entry );   /* the link keeps the creation reference */
    LeaveCriticalSection( &as_cs );
    work->kind = WORK_INCOMING;
    work->connection = connection;
    work->end = end;
    IAppServiceConnection_AddRef( connection );
    work->callback = callback;
    work->context = context;
    queue_work( work );
}

static void dispatch( const struct appservice_header *hdr, const BYTE *payload, UINT32 len )
{
    IAppServiceConnection *closed = NULL;
    struct owed_ack *acks;
    struct ctl_wait *ctl;
    struct as_end *end;
    struct work *work;
    struct list later = LIST_INIT( later );
    UINT32 count;
    UINT64 ack = 0;

    if (hdr->kind == APPSERVICE_INCOMING)
    {
        handle_incoming( hdr, payload, len );
        return;
    }
    if (hdr->kind == APPSERVICE_ACTIVATION)
    {
        as_activation_chunk( hdr, payload, len );
        return;
    }
    EnterCriticalSection( &as_cs );
    switch (hdr->kind)
    {
    case APPSERVICE_OPENED:
    case APPSERVICE_HOSTED:
    case APPSERVICE_LAUNCHED:
    case APPSERVICE_ACTIVATED:
    case APPSERVICE_LISTENING:
        if (!(ctl = find_ctl( hdr->request_id, hdr->kind ))) break;
        list_remove( &ctl->entry );
        list_init( &ctl->entry );
        /* a refused registration ends here, before the next message is read: the thread that waits for the answer may
         * only get to it after an INCOMING. Not while another registration waits: the callback is that one's now. */
        if (hdr->kind == APPSERVICE_HOSTED && hdr->status)
        {
            struct ctl_wait *other;
            BOOL waiting = FALSE;

            LIST_FOR_EACH_ENTRY( other, &ctl_waits, struct ctl_wait, entry )
                if (other->answer == APPSERVICE_HOSTED) waiting = TRUE;
            if (!waiting) host_callback = NULL;
        }
        ctl->status = hdr->status;
        ctl->flags = hdr->flags;
        ctl->total = hdr->total;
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
        if ((end = find_end( hdr->connection ))) ack = receive_chunk( end, hdr, payload, len, &later );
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
            work->end = end;
            work->status = hdr->status;
            closed = NULL;
            /* after the provider's callback and the requests that came before */
            if (!hold_work( end, work )) list_add_tail( &later, &work->entry );
        }
        break;
    default:
        break;
    }
    /* a message finished or dropped may let owed acknowledgements go */
    acks = collect_acks( &count );
    LeaveCriticalSection( &as_cs );
    queue_works( &later );
    if (closed) IAppServiceConnection_Release( closed );
    if (ack) link_write( APPSERVICE_ACK, hdr->connection, 0, 0, 0, ack, NULL, 0 );
    send_acks( acks, count );
}

/* the pipe broke: every open end closes with Unknown, every control wait fails */
static void link_broken(void)
{
    struct list later = LIST_INIT( later );
    struct ctl_wait *ctl, *next_ctl;
    IAppServiceConnection *closed;
    struct as_end *end;
    struct work *work;
    struct list *head;

    EnterCriticalSection( &as_cs );
    link_up = FALSE;
    /* a process that hosted registers again with the next broker (rehost_proc); one rehoster at a time, which sees
     * host_callback cleared again when the pipe breaks while it works */
    if (host_callback && !rehost_start( host_callback, host_context, REHOST_FIRST_MS ) && !rehost_running)
    {
        lost_callback = host_callback;
        lost_context = host_context;
    }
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
            work->end = end;
            work->status = APPSERVICE_CLOSED_UNKNOWN;
            if (!hold_work( end, work )) list_add_tail( &later, &work->entry );
        }
        else
        {
            LeaveCriticalSection( &as_cs );
            IAppServiceConnection_Release( closed );
            EnterCriticalSection( &as_cs );
        }
    }
    LeaveCriticalSection( &as_cs );
    queue_works( &later );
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
    as_activation_broken();     /* first: after link_broken another thread may connect again, and its reader uses the same buffer */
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
    BOOL up, started = FALSE, shell = FALSE, again = FALSE;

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
            /* The shell, for every caller (an AppContainer's and an elevated one's, too). Only without one the session's
             * starter, whose broker has no screen; without that, an ordinary process starts the broker itself. */
            started = start_broker_shell( &shell );
            if (shell && !started) goto failed;
            if (!started && !(started = start_broker_session()))
            {
                if (!may_start_broker())
                {
                    WARN( "no app-service broker runs, and this process may not start it\n" );
                    goto failed;
                }
                if (!(started = start_broker())) goto failed;
            }
            /* the wait for the pipe counts from here, not from before the starter's own (up to 10 s) call */
            start = GetTickCount();
        }
        else if (GetLastError() == ERROR_FILE_NOT_FOUND && shell && !again && GetTickCount() - start > SHELL_ASK_AGAIN_MS)
        {
            /* The last broker may just have been ending, without its pipe but still running for the shell. */
            again = TRUE;
            if (!start_broker_shell( &shell )) goto failed;
            start = GetTickCount();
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
    /* lazy re-HOST: a host whose rehoster gave up registers again over this new link (at once, on the timer) */
    EnterCriticalSection( &as_cs );
    if (lost_callback && !host_callback && rehost_start( lost_callback, lost_context, 0 )) lost_callback = NULL;
    LeaveCriticalSection( &as_cs );
    LeaveCriticalSection( &connect_cs );
    return TRUE;

failed:
    LeaveCriticalSection( &connect_cs );
    return FALSE;
}

/* a request that may be longer than a pipe message, in chunks (APPSERVICE_ACTIVATE) */
static BOOL write_chunks( UINT16 kind, UINT32 request_id, const BYTE *data, UINT32 size )
{
    const UINT32 chunk = APPSERVICE_PIPE_MESSAGE - sizeof(struct appservice_header);
    UINT32 sent = 0, n;

    do
    {
        n = min( size - sent, chunk );
        if (!link_write( kind, 0, request_id, 0, (sent ? 0 : APPSERVICE_FLAG_FIRST) | (sent + n == size ? APPSERVICE_FLAG_LAST : 0),
                         size, data + sent, n ))
            return FALSE;
        sent += n;
    } while (sent < size);
    return TRUE;
}

/* send a control message and wait for its answer: the answer's status (and flags, and total), or *status untouched on failure */
static BOOL control_ex( UINT16 kind, UINT16 answer, const void *payload, UINT32 len, UINT64 total, struct as_end *end,
                        UINT32 *status, UINT32 *flags, UINT64 *answer_total )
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
    ok = (kind == APPSERVICE_ACTIVATE ? write_chunks( kind, wait.request_id, payload, len )
                                      : link_write( kind, 0, wait.request_id, 0, 0, total, payload, len )) &&
         WaitForSingleObject( wait.event, kind == APPSERVICE_ACTIVATE ? LINK_ACTIVATE_WAIT_MS : LINK_CONTROL_WAIT_MS ) == WAIT_OBJECT_0;
    EnterCriticalSection( &as_cs );
    list_remove( &wait.entry );
    if (wait.done) *status = wait.status;
    if (wait.done && flags) *flags = wait.flags;
    if (wait.done && answer_total) *answer_total = wait.total;
    ok = ok && wait.done;
    LeaveCriticalSection( &as_cs );
    CloseHandle( wait.event );
    return ok;
}

static BOOL control( UINT16 kind, UINT16 answer, const void *payload, UINT32 len, UINT64 total, struct as_end *end,
                     UINT32 *status, UINT32 *flags )
{
    return control_ex( kind, answer, payload, len, total, end, status, flags, NULL );
}

/* the activations' requests (activation_link.c) */
HRESULT as_link_control( UINT16 kind, UINT16 answer, const void *data, UINT32 size, UINT32 *flags, UINT64 *total )
{
    UINT32 status;

    if (process_is_elevated())
    {
        WARN( "an elevated program neither asks for activations nor takes them\n" );
        return E_ACCESSDENIED;
    }
    if (!link_get( &status )) return HRESULT_FROM_WIN32( ERROR_SERVICE_NOT_ACTIVE );
    status = E_FAIL;
    if (!control_ex( kind, answer, data, size, 0, NULL, &status, flags, total )) return E_FAIL;
    return status;
}

void as_link_activation_done( UINT32 id, HRESULT hr )
{
    link_write( APPSERVICE_ACTIVATION_DONE, 0, id, hr, 0, 0, NULL, 0 );
}

/* ---- the ends ---- */

void as_end_init( struct as_end *end, IAppServiceConnection *owner )
{
    end->owner = owner;
    InitializeConditionVariable( &end->room );
    InitializeCriticalSection( &end->send_cs );
    list_init( &end->waits );
    list_init( &end->entry );
    list_init( &end->held_work );
    end->next_request = 1;
    end->incoming_done = TRUE;      /* a caller's end; handle_incoming clears it for a provider's */
}

void as_end_cleanup( struct as_end *end )
{
    EnterCriticalSection( &as_cs );
    drop_message( end );
    LeaveCriticalSection( &as_cs );
    DeleteCriticalSection( &end->send_cs );
}

/* an application that hosts its own services and opens one of them right after adding its BackgroundActivated handler
 * (WexAppServiceHostEx, asynchronous) must find itself hosted, or the broker would start a second process for it */
static void wait_host_pending(void)
{
    DWORD start = GetTickCount(), spent;

    EnterCriticalSection( &as_cs );
    while (host_pending && (spent = GetTickCount() - start) < LINK_CONTROL_WAIT_MS)
        SleepConditionVariableCS( &host_pending_done, &as_cs, LINK_CONTROL_WAIT_MS - spent );
    LeaveCriticalSection( &as_cs );
}

UINT32 as_link_open( struct as_end *end, const WCHAR *family, UINT32 family_len, const WCHAR *name, UINT32 name_len )
{
    WCHAR payload[APPSERVICE_FAMILY_MAX + APPSERVICE_NAME_MAX];
    UINT32 status = APPSERVICE_STATUS_UNKNOWN;

    /* the broker answers anything longer with Unknown too; nothing is sent for it */
    if (family_len > APPSERVICE_FAMILY_MAX || name_len > APPSERVICE_NAME_MAX) return APPSERVICE_STATUS_UNKNOWN;
    wait_host_pending();
    if (!link_get( &status )) return status;
    memcpy( payload, family, family_len * sizeof(WCHAR) );
    memcpy( payload + family_len, name, name_len * sizeof(WCHAR) );
    if (!control( APPSERVICE_OPEN, APPSERVICE_OPENED, payload, (family_len + name_len) * sizeof(WCHAR),
                  family_len * sizeof(WCHAR), end, &status, NULL ))
        return APPSERVICE_STATUS_APP_UNAVAILABLE;
    TRACE( "open of %s in %s: %u (end %u)\n", debugstr_wn( name, name_len ), debugstr_wn( family, family_len ),
           status, end->id );
    return status;
}

/* FullTrustProcessLauncher: the broker starts the full-trust process of application app (empty: this process's
 * own) of this package, parameter group group (empty: the default). The broker's HRESULT. */
HRESULT as_link_launch( const WCHAR *app, UINT32 app_len, const WCHAR *group, UINT32 group_len )
{
    WCHAR payload[APPSERVICE_NAME_MAX + APPSERVICE_GROUP_MAX];
    UINT32 status = E_FAIL;

    if (app_len > APPSERVICE_NAME_MAX || group_len > APPSERVICE_GROUP_MAX) return E_INVALIDARG;
    if (process_is_elevated())
    {
        WARN( "an elevated program launches nothing through the app-service broker\n" );
        return E_ACCESSDENIED;
    }
    if (!link_get( &status )) return E_FAIL;
    status = E_FAIL;
    if (app_len) memcpy( payload, app, app_len * sizeof(WCHAR) );
    if (group_len) memcpy( payload + app_len, group, group_len * sizeof(WCHAR) );
    if (!control( APPSERVICE_LAUNCH, APPSERVICE_LAUNCHED, payload, (app_len + group_len) * sizeof(WCHAR),
                  app_len * sizeof(WCHAR), NULL, &status, NULL ))
        return E_FAIL;
    TRACE( "launch of %s group %s: %#x\n", debugstr_wn( app, app_len ), debugstr_wn( group, group_len ), status );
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
    if (wait->data) as_link_received_free( wait->size );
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
    as_link_received_free( 0 );     /* its message in progress is gone: owed acknowledgements may go */
    IAppServiceConnection_Release( closed );
}

/* ---- the provider (WexAppServiceHost; twinapi.appcore's BackgroundActivated through WexAppServiceHostEx) ---- */

/* register callback with the broker; for the rehoster (gen set) only while no host is registered and the app has not
 * called WexAppServiceHost since, else S_FALSE without sending anything. *hosted: the HOSTED flags. */
static HRESULT host_register_flags( WEX_APPSERVICE_INCOMING callback, void *context, const LONG *gen, UINT32 *hosted )
{
    UINT32 status = E_FAIL, flags = 0;

    if (hosted) *hosted = 0;
    if (process_is_elevated())
    {
        WARN( "an elevated program hosts no app service\n" );
        return E_ACCESSDENIED;
    }
    if (!link_get( &status )) return HRESULT_FROM_WIN32( ERROR_SERVICE_NOT_ACTIVE );
    /* set first: an INCOMING may come right after HOSTED */
    EnterCriticalSection( &as_cs );
    if (gen && (*gen != host_gen || host_callback))
    {
        LeaveCriticalSection( &as_cs );
        return S_FALSE;
    }
    host_callback = callback;
    host_context = context;
    LeaveCriticalSection( &as_cs );
    status = E_FAIL;
    if (!control( APPSERVICE_HOST, APPSERVICE_HOSTED, NULL, 0, 0, NULL, &status, &flags ) || status)
    {
        EnterCriticalSection( &as_cs );
        if (host_callback == callback && host_context == context) host_callback = NULL;
        LeaveCriticalSection( &as_cs );
        return status ? (HRESULT)status : E_FAIL;
    }
    if (hosted) *hosted = flags;
    return S_OK;
}

static HRESULT host_register( WEX_APPSERVICE_INCOMING callback, void *context, const LONG *gen )
{
    return host_register_flags( callback, context, gen, NULL );
}

/* the app's own registration replaces whatever was lost or is being re-registered: a lost callback must not be
 * re-armed by this call's link_get, and a running rehoster stops (host_gen) */
static void host_replace( WEX_APPSERVICE_CLOSED closed )
{
    EnterCriticalSection( &as_cs );
    host_gen++;
    lost_callback = NULL;
    lost_context = NULL;
    host_closed = closed;
    LeaveCriticalSection( &as_cs );
}

HRESULT WINAPI WexAppServiceHost( WEX_APPSERVICE_INCOMING callback, void *context )
{
    TRACE( "callback %p, context %p.\n", callback, context );
    if (!callback) return E_POINTER;
    host_replace( NULL );
    return host_register( callback, context, NULL );
}

/* The catalog directories, as the Wine server and kernelbase read them: the user's in the prefix, then the machine's */
static BOOL catalog_record_path( BOOL machine, const WCHAR *full_name, WCHAR *path, size_t size )
{
    WCHAR dir[MAX_PATH];
    DWORD len;

    if (machine) return swprintf( path, size, L"\\\\?\\%s\\%s.wexappx", WEX_RECORD_MACHINE_CATALOG, full_name ) > 0;
    len = GetEnvironmentVariableW( L"WINECONFIGDIR", dir, ARRAY_SIZE(dir) );
    if (!len || len >= ARRAY_SIZE(dir) || wcsncmp( dir, L"\\??\\", 4 )) return FALSE;
    return swprintf( path, size, L"\\\\?\\%s\\appx-catalog\\%s.wexappx", dir + 4, full_name ) > 0;
}

/* ordinal, ignoring ASCII case: the broker's compare of application ids (letters, digits and dots) */
static int compare_app_ids( const struct wex_record_field *a, const struct wex_record_field *b )
{
    size_t i;

    for (i = 0; i < a->len && i < b->len; i++)
    {
        WCHAR ca = wex_record_lower( a->str[i] ), cb = wex_record_lower( b->str[i] );
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    return a->len < b->len ? -1 : a->len > b->len ? 1 : 0;
}

/* Whether this process's application has a line of a kind ("keyword", application, value) in the catalog record of its own package;
 * first: whether it is the first by Id that has one. */
static BOOL own_record_names( const char *keyword, BOOL first )
{
    WCHAR full_name[WEX_RECORD_FULL_NAME_MAX + 1], aumid[WEX_RECORD_FULL_NAME_MAX + WEX_RECORD_APP_ID_MAX + 2];
    WCHAR path[MAX_PATH + WEX_RECORD_FULL_NAME_MAX + 32], *text = NULL, *bang;
    struct wex_record_field name_field, root, root_rel, fields[4], host = { NULL, 0 }, own;
    const WCHAR *pos, *end;
    UINT32 len = ARRAY_SIZE(full_name);
    LARGE_INTEGER size;
    DWORD done;
    HANDLE file = INVALID_HANDLE_VALUE;
    BOOL ret = FALSE;
    size_t text_len = 0;
    int machine, count;

    if (GetCurrentPackageFullName( &len, full_name )) return FALSE;
    len = ARRAY_SIZE(aumid);
    if (GetCurrentApplicationUserModelId( &len, aumid ) || !(bang = wcschr( aumid, '!' ))) return FALSE;
    own.str = bang + 1;
    own.len = wcslen( own.str );
    for (machine = 0; machine < 2 && file == INVALID_HANDLE_VALUE; machine++)
    {
        if (!catalog_record_path( machine, full_name, path, ARRAY_SIZE(path) )) continue;
        file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL );
    }
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    if (GetFileSizeEx( file, &size ) && size.QuadPart > 0 && size.QuadPart <= WEX_RECORD_MAX_BYTES &&
        !(size.QuadPart & 1) && (text = malloc( size.QuadPart )) &&
        ReadFile( file, text, size.QuadPart, &done, NULL ) && done == size.QuadPart)
        text_len = size.QuadPart / sizeof(WCHAR);
    CloseHandle( file );
    name_field.str = full_name;
    name_field.len = wcslen( full_name );
    if (text_len && wex_record_check( text, text_len, &name_field, &root, &root_rel ))
    {
        pos = text;
        end = text + text_len;
        while ((count = wex_record_next_line( &pos, end, fields )) > 0)
        {
            if (!wex_record_is_keyword( &fields[0], keyword ) || count != 3) continue;
            if (!first && !compare_app_ids( &fields[1], &own )) ret = TRUE;
            if (!host.str || compare_app_ids( &fields[1], &host ) < 0) host = fields[1];
        }
        if (first) ret = host.str && !compare_app_ids( &host, &own );
    }
    free( text );
    TRACE( "%s of %s has %s lines: %d\n", debugstr_w( own.str ), debugstr_w( full_name ), keyword, ret );
    return ret;
}

/* WEX_APPSERVICE_HOST_IF_DECLARED: whether this process's application hosts its package's in-process services, by its
 * own catalog record (the broker's rule: the first in-process declarer by Id, ordinal, ignoring case). Only a hint
 * against starting a broker for nothing: the broker checks HOST again. */
static BOOL host_declared(void)
{
    return own_record_names( "appservice", TRUE );
}

BOOL as_own_record_names( const char *keyword )
{
    return own_record_names( keyword, FALSE );
}

struct host_async
{
    WEX_APPSERVICE_INCOMING callback;
    void *context;
};

static void CALLBACK host_async_proc( TP_CALLBACK_INSTANCE *instance, void *arg )
{
    struct host_async *async = arg;
    HRESULT hr = host_register( async->callback, async->context, NULL );

    if (FAILED(hr)) WARN( "registration as the host failed: %#lx\n", hr );
    free( async );
    EnterCriticalSection( &as_cs );
    host_pending--;
    WakeAllConditionVariable( &host_pending_done );
    LeaveCriticalSection( &as_cs );
}

HRESULT WINAPI WexAppServiceHostEx( WEX_APPSERVICE_INCOMING callback, WEX_APPSERVICE_CLOSED closed, void *context,
                                    UINT32 flags, UINT32 *hosted )
{
    struct host_async *async;
    HRESULT hr;

    TRACE( "callback %p, closed %p, context %p, flags %#x, hosted %p.\n", callback, closed, context, flags, hosted );
    if (hosted) *hosted = 0;
    if (!callback) return E_POINTER;
    if (flags & ~(WEX_APPSERVICE_HOST_IF_DECLARED | WEX_APPSERVICE_HOST_ASYNC)) return E_INVALIDARG;
    if ((flags & WEX_APPSERVICE_HOST_ASYNC) && hosted) return E_INVALIDARG;
    if ((flags & WEX_APPSERVICE_HOST_IF_DECLARED) && !host_declared()) return S_FALSE;
    host_replace( closed );
    if (!(flags & WEX_APPSERVICE_HOST_ASYNC)) return host_register_flags( callback, context, NULL, hosted );

    if (!(async = malloc( sizeof(*async) ))) return E_OUTOFMEMORY;
    async->callback = callback;
    async->context = context;
    EnterCriticalSection( &as_cs );
    host_pending++;
    LeaveCriticalSection( &as_cs );
    if (TrySubmitThreadpoolCallback( host_async_proc, async, NULL )) return S_OK;
    hr = HRESULT_FROM_WIN32( GetLastError() );
    free( async );
    EnterCriticalSection( &as_cs );
    host_pending--;
    WakeAllConditionVariable( &host_pending_done );
    LeaveCriticalSection( &as_cs );
    return hr;
}
