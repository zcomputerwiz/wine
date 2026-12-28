/*
 * WineExplorer system tier: session 0 reaches ncalrpc endpoints of linked sessions (B284)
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

/* docs/SESSION0_REVERSE_PIPES.md (WineExplorer). On Windows one \RPC Control serves every session, so a service in
 * session 0 reaches the ncalrpc endpoint of a program in a user's session by name (W1). Here each server has its own
 * pipe namespace; T5.2 bridges a session's opens to session 0, and this file bridges session 0's opens the other way.
 *
 * Session 0's side. An lrpc\ name that session 0 does not have, and that R1 does not keep for session 0, gets a
 * stand-in (named_pipe.c). Its wait (R5) and its open (R4) go to the linked sessions' servers as X calls, never
 * blocking session 0: the server answers a wait when its call does, and an open in two steps (A1), because
 * create_file answers at once: the first open starts the call and fails with STATUS_PIPE_NOT_AVAILABLE
 * (ERROR_PIPE_BUSY); rpcrt4 then waits (NMPWAIT_USE_DEFAULT_WAIT), the wait ends with the call, and the open again
 * takes the connected end held for it. R2 picks the session: the one the opener launched into (B216's record), else
 * the only linked session that has the name. A found answer serves the polls of the next second (A2, S10); an
 * absent one serves no later poll. An outcome held for the opener goes only to its retry of the same name with no
 * more access and the same quality of service (the orchestrator's condition 1); unclaimed it is closed after 5 s or
 * when the process ends, logged once per name (condition 2).
 *
 * A user's server's side: WEX_X_PIPE_WAIT asks whether it has the name, WEX_X_PIPE_OPEN joins a stream socket to a
 * listening instance with pipe_bridge_accept (the function session 0 uses for T5.2, C2) and sends session 0's end
 * back in the reply. */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "file.h"
#include "handle.h"
#include "object.h"
#include "process.h"
#include "request.h"
#include "security.h"
#include "thread.h"
#include "unicode.h"
#include "session0.h"
#include "session0_x.h"

#define XP_REPLY_SECONDS  5      /* R4: a session's server answers a call within this, else not found */
#define XP_HOLD_SECONDS   5      /* A1: an open's outcome waits this long for the opener's open again */
#define XP_CACHE_TICKS    (TICKS_PER_SEC)  /* A2: a presence answer serves the polls of the next second */
#define XP_MAX_OPS        1024   /* queries and opens alive in session 0 */
#define XP_SET_MAX        4096   /* R1: the remembered set's bound */
#define XP_MAX_PEERS      256    /* the sessions one fan-out asks */
#define XP_IMAGE_MAX      4096
#define XP_NAME_MAX       512    /* WCHARs of a name the eviction reads back */
#define XP_BUSY_PAUSE     (TICKS_PER_SEC / 10)  /* no free instance in the session: asked again after this */

static unsigned int xp_ops;

static void log_name( const char *what, const WCHAR *name, data_size_t len )
{
    char buf[128];
    size_t i, n = len / sizeof(WCHAR);

    if (n > sizeof(buf) - 1) n = sizeof(buf) - 1;
    for (i = 0; i < n; i++) buf[i] = (name[i] >= 0x20 && name[i] < 0x7f) ? (char)name[i] : '?';
    buf[i] = 0;
    fprintf( stderr, "session0: lrpc name %s: %s\n", buf, what );
}

static int same_name( const WCHAR *a, data_size_t alen, const WCHAR *b, data_size_t blen )
{
    return alen == blen && !memicmp_strW( a, b, alen );
}

/* ---- R1: the remembered set ---- */

/* the image an uninstall removed (an image that cannot be checked, or none, is never gone) */
static int image_gone( const char *image )
{
    struct stat st;

    return image[0] && lstat( image, &st ) == -1 && errno == ENOENT;
}

/* BXSRV-85: lrpc\msi<hex> of msiexec.exe, the custom action endpoint before it was called LRPC-msi<hex> (a name made
 * from a process id, which no set keeps); such names got into the set until then */
static int old_msi_endpoint( const WCHAR *name, data_size_t len, const char *image )
{
    static const WCHAR prefix[] = {'l','r','p','c','\\','m','s','i'};
    const char *base = strrchr( image, '/' );
    size_t i, n;

    base = base ? base + 1 : image;
    if (strcasecmp( base, "msiexec.exe" )) return 0;
    if (len <= sizeof(prefix) || memicmp_strW( name, prefix, sizeof(prefix) )) return 0;
    n = (len - sizeof(prefix)) / sizeof(WCHAR);
    if (n > 8) return 0;
    for (i = 0; i < n; i++)
    {
        WCHAR c = name[ARRAY_SIZE(prefix) + i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return 0;
    }
    return 1;
}

/* C1: a full set first drops the names of images that are gone, those that are no names of a service (COM's got in
 * until BXSRV-35), and msiexec's endpoints from before BXSRV-85; how many it dropped. It reads every image back, so
 * it runs when a name is added, and for a lookup at most once a minute (BXSRV-85, C2) */
static unsigned int evict_gone(void)
{
    WCHAR name[XP_NAME_MAX];
    char image[XP_IMAGE_MAX];
    unsigned int i = 0, evicted = 0;
    data_size_t len;
    const char *why;

    while (i < lrpc_names_count())
    {
        len = sizeof(name);
        if (lrpc_names_at( i, name, &len, image, sizeof(image) ))
        {
            if (image_gone( image )) why = "its image is gone: it leaves the remembered set";
            else if (!is_lrpc_pipe_name( name, len )) why = "no name of a service: it leaves the remembered set";
            else if (old_msi_endpoint( name, len, image )) why = "msiexec's endpoint by process id: it leaves the remembered set";
            else why = NULL;
            if (why)
            {
                log_name( why, name, len );
                lrpc_names_remove( name, len );
                evicted++;
                continue;
            }
        }
        i++;
    }
    return evicted;
}

/* BXSRV-85 (C2): may a lookup run the eviction now? Once a minute at most */
static int eviction_due(void)
{
    static timeout_t last;

    if (last && current_time - last < 60 * (timeout_t)TICKS_PER_SEC) return 0;
    last = current_time;
    return 1;
}

/* may session 0 look for NAME in the linked sessions? Not when a session 0 process made it (the first holder keeps
 * it, as in Windows' one namespace), unless its image is gone. Nor when the set is full and NAME is not in it: a name
 * session 0 made then could not be remembered, so a session's copy might be reached in its place (BXSRV-85) */
int x_pipe_reverse_allowed( const WCHAR *name, data_size_t len )
{
    static unsigned int refused, refused_full;
    char image[XP_IMAGE_MAX];
    unsigned int error = get_error();
    struct x_peer *peer;
    int ret = 1;

    if (!session0_server || !x_peers_list( &peer, 1 )) return 0;  /* no linked session to ask */
    if (lrpc_names_find( name, len, image, sizeof(image) ))
    {
        if (image_gone( image ))
        {
            log_name( "its image is gone: it leaves the remembered set", name, len );
            lrpc_names_remove( name, len );
        }
        else
        {
            /* counted, not logged each time: a client polling for a stopped service's endpoint would flood the log */
            if (!(refused++ % 1000)) log_name( "session 0's (the remembered set): not looked for in the sessions",
                                                name, len );
            ret = 0;
        }
    }
    else if (lrpc_names_count() >= XP_SET_MAX && !(eviction_due() && evict_gone()))
    {
        if (!(refused_full++ % 1000)) log_name( "the remembered set is full: not looked for in the sessions", name, len );
        ret = 0;
    }
    set_error( error );
    return ret;
}

/* a session 0 process made the static ncalrpc name NAME: it stays session 0's, with the image that made it */
void x_pipe_remember( const WCHAR *name, data_size_t len, struct process *process )
{
    static int full_logged;
    char image[XP_IMAGE_MAX], old[XP_IMAGE_MAX], link[64], *p;
    unsigned int error = get_error();
    struct fd *fd;
    ssize_t n = -1;
    int unix_fd;

    if (!session0_server) return;
    /* the image's path as this server's own descriptor of the mapped file names it (never the NT path, which goes
     * through the prefix's links) */
    if ((fd = get_process_image_fd( process )) && (unix_fd = get_unix_fd( fd )) != -1)
    {
        snprintf( link, sizeof(link), "/proc/self/fd/%d", unix_fd );
        n = readlink( link, image, sizeof(image) - 1 );
    }
    image[n > 0 ? n : 0] = 0;
    if (n > 0 && (p = strstr( image, " (deleted)" )) && !p[10]) *p = 0;
    if (lrpc_names_find( name, len, old, sizeof(old) ))
    {
        if (!strcmp( old, image )) goto done;
    }
    else if (lrpc_names_count() >= XP_SET_MAX && !evict_gone())
    {
        if (!full_logged++)
            fprintf( stderr, "session0: the remembered set of lrpc names is full (%u names): names outside it are "
                     "not looked for in the sessions\n", XP_SET_MAX );
        goto done;
    }
    if (!lrpc_names_add( name, len, image )) log_name( "could not be added to the remembered set", name, len );
done:
    set_error( error );
}

/* ---- R2 and R5: presence queries (session 0) ---- */

struct xp_query
{
    struct list          entry;
    WCHAR               *name;
    data_size_t          len;
    unsigned int         scope;     /* the launch record's session, or 0: every linked session */
    unsigned int         calls;     /* PIPE_WAIT calls not answered yet */
    unsigned int         present;   /* sessions that have the name */
    unsigned int         holder;    /* one of them */
    int                  done;      /* the answer is known (and serves until the timer ends it) */
    int                  expired;
    struct timeout_user *timeout;   /* the reply timeout, then the cache's end */
    struct async_queue   waiters;
};

struct xp_qcall
{
    struct xp_query     *query;
    unsigned int         session;
};

static struct list queries = LIST_INIT( queries );
static struct xp_query absent_query = { .done = 1 };  /* query_get's answer when no session could be asked */

/* names already logged for one kind of event (bounded: past the bound every event is logged) */
struct xp_logged
{
    struct list  entry;
    data_size_t  len;
    WCHAR        name[1];
};

static struct list logged_shared = LIST_INIT( logged_shared );    /* two holders, no record */
static struct list logged_unclaimed = LIST_INIT( logged_unclaimed ); /* a held end nobody took */

static int log_once( struct list *seen, const WCHAR *name, data_size_t len )
{
    struct xp_logged *l;
    unsigned int count = 0;

    LIST_FOR_EACH_ENTRY( l, seen, struct xp_logged, entry )
    {
        if (same_name( l->name, l->len, name, len )) return 0;
        count++;
    }
    if (count >= 256 || !(l = malloc( offsetof( struct xp_logged, name[0] ) + len ))) return 1;
    l->len = len;
    memcpy( l->name, name, len );
    list_add_tail( seen, &l->entry );
    return 1;
}

static void open_query_done( struct xp_query *query );

static void query_free( struct xp_query *query )
{
    if (query->timeout) remove_timeout_user( query->timeout );
    list_remove( &query->entry );
    free_async_queue( &query->waiters );
    free( query->name );
    free( query );
    xp_ops--;
}

static void query_expire( void *private )
{
    struct xp_query *query = private;

    query->timeout = NULL;
    query->expired = 1;
    if (!query->calls) query_free( query );
}

static void query_finish( struct xp_query *query )
{
    if (query->timeout) remove_timeout_user( query->timeout );
    query->timeout = NULL;
    query->done = 1;
    if (query->present > 1 && log_once( &logged_shared, query->name, query->len ))
        log_name( "held by more than one session and no launch record: not found", query->name, query->len );
    /* R5: success once a session has it; a name nobody holds is not found at once, as W2 measured */
    async_wake_up( &query->waiters, query->present == 1 ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND );
    open_query_done( query );
    /* A2: a found name (one holder, or two) serves the next second (S10: up to 1 s stale); an absent answer serves
     * nobody after this, so a 1 ms poll sees the endpoint at most two polls after it listens */
    if (query->present)
        query->timeout = add_timeout_user( -XP_CACHE_TICKS, query_expire, query );
    else
    {
        query->expired = 1;
        if (!query->calls) query_free( query );
    }
}

static void query_reply_timeout( void *private )
{
    struct xp_query *query = private;

    query->timeout = NULL;
    query_finish( query );  /* the sessions that did not answer count as not having it */
}

static void qcall_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                        size_t body_size )
{
    struct xp_qcall *qc = ctx;
    struct xp_query *query = qc->query;

    query->calls--;
    if (!query->done)
    {
        if (status == STATUS_SUCCESS)
        {
            query->present++;
            query->holder = qc->session;
        }
        if (!query->calls) query_finish( query );
    }
    else if (query->expired && !query->calls) query_free( query );
    free( qc );
}

/* the query for NAME in scope: one in flight or still serving, else a new one (done at once when nobody was asked) */
static struct xp_query *query_get( const WCHAR *name, data_size_t len, unsigned int scope )
{
    struct x_peer *peers[XP_MAX_PEERS];
    struct xp_query *query;
    unsigned int i, count;

    LIST_FOR_EACH_ENTRY( query, &queries, struct xp_query, entry )
        if (!query->expired && query->scope == scope && same_name( query->name, query->len, name, len ))
            return query;
    if (xp_ops >= XP_MAX_OPS || !(query = calloc( 1, sizeof(*query) ))) return NULL;
    if (!(query->name = memdup( name, len )))
    {
        free( query );
        return NULL;
    }
    xp_ops++;
    query->len = len;
    query->scope = scope;
    init_async_queue( &query->waiters );
    list_add_tail( &queries, &query->entry );
    if (scope) count = (peers[0] = x_peer_of_session( scope )) ? 1 : 0;
    else count = x_peers_list( peers, XP_MAX_PEERS );
    for (i = 0; i < count; i++)
    {
        struct xp_qcall *qc = malloc( sizeof(*qc) );

        if (!qc) continue;
        qc->query = query;
        qc->session = x_peer_session( peers[i] );
        query->calls++;
        if (x_call( peers[i], WEX_X_PIPE_WAIT, 0, name, len, NULL, 0, NULL, 0, 0, qcall_done, qc ) !=
            STATUS_PENDING)
        {
            query->calls--;  /* over the peer's cap, or its link is down: it does not have it, as far as we know */
            free( qc );
        }
    }
    if (!query->calls)  /* nobody was asked: absent now, and nothing is kept */
    {
        query_free( query );
        return &absent_query;
    }
    query->timeout = add_timeout_user( -(timeout_t)XP_REPLY_SECONDS * TICKS_PER_SEC, query_reply_timeout, query );
    return query;
}

/* ---- R4 and A1: opens (session 0) ---- */

enum xp_phase { XP_QUERY, XP_CALL, XP_DONE };

struct xp_open
{
    struct list          entry;
    unsigned int         pid;       /* the opener's process */
    WCHAR               *name;
    data_size_t          len;
    unsigned int         access;    /* as asked at the first open */
    unsigned int         sqos;
    void                *desc;      /* the opener's description, for the call */
    data_size_t          desc_size;
    enum xp_phase        phase;
    struct xp_query     *query;     /* XP_QUERY: the fan-out it waits for (C3: presence first, then one OPEN) */
    int                  in_call;   /* the X call's done function has not run */
    int                  abandoned; /* no longer listed: freed when the call's done function runs */
    unsigned int         status;    /* XP_DONE: the outcome */
    int                  sock;      /* XP_DONE, a success: session 0's end */
    unsigned int         granted;
    unsigned int         server_session;
    unsigned int         session;   /* XP_CALL: the session asked */
    timeout_t            deadline;  /* the open's one 5 s reply window (absolute), over every OPEN it sends */
    struct timeout_user *timeout;   /* the reply timeout (or the pause before asking again), then the hold */
    struct async_queue   waiters;
};

static struct list opens = LIST_INIT( opens );

static struct xp_open *open_find( unsigned int pid, const WCHAR *name, data_size_t len )
{
    struct xp_open *op;

    LIST_FOR_EACH_ENTRY( op, &opens, struct xp_open, entry )
        if (op->pid == pid && same_name( op->name, op->len, name, len )) return op;
    return NULL;
}

static void open_destroy( struct xp_open *op )
{
    if (op->sock != -1) close( op->sock );
    free_async_queue( &op->waiters );
    free( op->name );
    free( op->desc );
    free( op );
    xp_ops--;
}

/* taken, refused or expired: off the list; freed now, or when its call's done function runs */
static void open_free( struct xp_open *op )
{
    if (op->timeout) remove_timeout_user( op->timeout );
    op->timeout = NULL;
    list_remove( &op->entry );
    if (op->in_call)
    {
        op->abandoned = 1;
        return;
    }
    open_destroy( op );
}

static void open_hold_expire( void *private )
{
    struct xp_open *op = private;

    op->timeout = NULL;
    /* nobody opened again: the connection is closed, which frees the session's instance; a client that never comes
     * back shows up once per name */
    if (op->sock != -1 && log_once( &logged_unclaimed, op->name, op->len ))
        log_name( "a connected end nobody claimed within 5 s was closed", op->name, op->len );
    open_free( op );
}

/* the process that opened has ended: what was held for it goes (session0_xproc.c's x_process_ended) */
void x_pipe_process_ended( unsigned int pid )
{
    struct xp_open *op, *next;

    if (!session0_server) return;
    LIST_FOR_EACH_ENTRY_SAFE( op, next, &opens, struct xp_open, entry )
        if (op->pid == pid) open_free( op );
}

/* how the opener's wait ends, by the open's outcome, as Windows' waits end (W1/W2): a connected end or a refusal of
 * an existing pipe (denied) ends it successfully, and the next open gets the outcome (so rpcrt4 reports access
 * denied, not RPC_S_SERVER_TOO_BUSY); a name nobody holds fails it with not found, as R5 does an absent name (W2:
 * error 2 at once); no free instance until the window closed is a wait's timeout */
static unsigned int open_wait_status( unsigned int status )
{
    switch (status)
    {
    case STATUS_SUCCESS:
    case STATUS_ACCESS_DENIED:
        return STATUS_SUCCESS;
    case STATUS_OBJECT_NAME_NOT_FOUND:
        return STATUS_OBJECT_NAME_NOT_FOUND;
    case STATUS_PIPE_NOT_AVAILABLE:
        return STATUS_IO_TIMEOUT;
    default:
        return status;
    }
}

static void open_done( struct xp_open *op, unsigned int status )
{
    if (op->timeout) remove_timeout_user( op->timeout );
    op->phase = XP_DONE;
    op->status = status;
    op->query = NULL;
    /* op->desc stays: the held end goes only to an open by the same identity (R1) */
    async_wake_up( &op->waiters, open_wait_status( status ) );
    op->timeout = add_timeout_user( -(timeout_t)XP_HOLD_SECONDS * TICKS_PER_SEC, open_hold_expire, op );
}

static void open_reply_timeout( void *private )
{
    struct xp_open *op = private;

    op->timeout = NULL;
    log_name( "a session's server did not answer the open in time: not found", op->name, op->len );
    open_done( op, STATUS_OBJECT_NAME_NOT_FOUND );  /* a late reply is dropped, its descriptor closed */
}

static void open_call( struct xp_open *op, unsigned int session );

static void open_busy_retry( void *private )
{
    struct xp_open *op = private;

    op->timeout = NULL;
    open_call( op, op->session );
}

static void open_call_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                            size_t body_size )
{
    struct xp_open *op = ctx;
    struct wex_x_pipe_open_reply rep;
    int fd = x_reply_take_fd();

    op->in_call = 0;
    if (op->abandoned || op->phase != XP_CALL)
    {
        if (fd != -1) close( fd );
        if (op->abandoned) open_destroy( op );
        return;
    }
    if (!status && (body_size != sizeof(rep) || fd == -1))
    {
        fprintf( stderr, "session0: pipe open from session 0: malformed reply (%u bytes, descriptor %d)\n",
                 (unsigned int)body_size, fd );
        status = STATUS_INVALID_PARAMETER;
    }
    /* the name is there but no instance is free (none listens yet, or all are connected): as a local wait on a busy
     * pipe, the opener's pending wait goes on and a timer asks again, inside the open's one 5 s window (each OPEN is
     * an X call under the peer's in-flight cap); no session 0 thread waits */
    if (status == STATUS_PIPE_NOT_AVAILABLE && current_time + XP_BUSY_PAUSE < op->deadline)
    {
        if (fd != -1) close( fd );
        if (op->timeout) remove_timeout_user( op->timeout );
        op->timeout = add_timeout_user( -XP_BUSY_PAUSE, open_busy_retry, op );
        return;
    }
    if (status)
    {
        char what[64];

        if (fd != -1) close( fd );
        snprintf( what, sizeof(what), "the session's server refused the open (%08x)", status );
        if (status != STATUS_OBJECT_NAME_NOT_FOUND && status != STATUS_ACCESS_DENIED) log_name( what, op->name, op->len );
        open_done( op, status );
        return;
    }
    memcpy( &rep, body, sizeof(rep) );
    fcntl( fd, F_SETFL, O_NONBLOCK );
    op->sock = fd;
    op->granted = rep.granted;
    op->server_session = rep.server_session;
    open_done( op, STATUS_SUCCESS );
}

/* R4: the open's X call to the session's server */
static void open_call( struct xp_open *op, unsigned int session )
{
    struct wex_x_pipe_open req;
    struct x_peer *peer = x_peer_of_session( session );
    unsigned int status;

    if (!peer)
    {
        open_done( op, STATUS_OBJECT_NAME_NOT_FOUND );
        return;
    }
    req.access = op->access;
    req.sqos = op->sqos;
    req.client_pid = op->pid;
    req.name_len = op->len;
    op->phase = XP_CALL;
    op->session = session;
    if (!op->deadline) op->deadline = current_time + (timeout_t)XP_REPLY_SECONDS * TICKS_PER_SEC;
    status = x_call_fd( peer, WEX_X_PIPE_OPEN, 0, &req, sizeof(req), op->desc, op->desc_size, op->name, op->len,
                        open_call_done, op );
    if (status != STATUS_PENDING)
    {
        /* over the peer's in-flight cap (T7), or its link is down */
        open_done( op, status == STATUS_INSUFFICIENT_RESOURCES ? STATUS_PIPE_NOT_AVAILABLE
                                                                : STATUS_OBJECT_NAME_NOT_FOUND );
        return;
    }
    op->in_call = 1;
    op->timeout = add_timeout_user( op->deadline, open_reply_timeout, op );  /* absolute: the open's one window */
}

/* C3: the fan-out an open waited for has its answer: one OPEN to the one holder, else not found. A holder that lost
 * the name meanwhile answers not found; a second session that made it meanwhile is seen by the next lookup */
static void open_query_done( struct xp_query *query )
{
    struct xp_open *op, *next;

    LIST_FOR_EACH_ENTRY_SAFE( op, next, &opens, struct xp_open, entry )
    {
        if (op->phase != XP_QUERY || op->query != query) continue;
        if (query->present == 1) open_call( op, query->holder );
        else open_done( op, STATUS_OBJECT_NAME_NOT_FOUND );
    }
}

/* the wait of an opener whose open is in flight (A1): it ends with the call (open_wait_status); a connected end or a
 * denial goes to the opener's next open (held 5 s); a wait that fails ends the open (rpcrt4 does not open again) */
static void open_wait( struct xp_open *op, struct async *async, timeout_t timeout )
{
    if (op->phase == XP_DONE)
    {
        unsigned int status = open_wait_status( op->status );

        if (status)
        {
            set_error( status );
            open_free( op );
        }
        return;
    }
    queue_async( &op->waiters, async );
    async_set_timeout( async, timeout, STATUS_IO_TIMEOUT );
    set_error( STATUS_PENDING );
}

/* FSCTL_PIPE_WAIT on a stand-in: the opener's open in flight, else the presence of the name (R5) */
void x_pipe_wait( const WCHAR *name, data_size_t len, struct async *async, timeout_t timeout )
{
    unsigned int pid = current->process->id;
    struct xp_query *query;
    struct xp_open *op;

    if ((op = open_find( pid, name, len )))
    {
        open_wait( op, async, timeout );
        return;
    }
    if (!(query = query_get( name, len, x_launch_session_of( pid ) )))
    {
        set_error( STATUS_INSUFFICIENT_RESOURCES );
        return;
    }
    if (query->done)
    {
        if (query->present != 1) set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        return;
    }
    queue_async( &query->waiters, async );
    async_set_timeout( async, timeout, STATUS_IO_TIMEOUT );
    set_error( STATUS_PENDING );
}

/* open of a stand-in in session 0 (named_pipe_open_file): the connection held for this opener, else its X call
 * starts and the open fails with STATUS_PIPE_NOT_AVAILABLE (ERROR_PIPE_BUSY: rpcrt4 waits and opens again) */
struct object *x_pipe_open( struct object *pipe, const WCHAR *name, data_size_t len, unsigned int access,
                            unsigned int options )
{
    unsigned int pid = current->process->id, status, scope;
    struct xp_query *query;
    struct xp_open *op;
    data_size_t desc_size;
    void *desc;

    if ((op = open_find( pid, name, len )))
    {
        unsigned int granted = op->granted, server_session = op->server_session;
        int sock = op->sock;

        if (op->phase != XP_DONE)
        {
            set_error( STATUS_PIPE_NOT_AVAILABLE );
            return NULL;
        }
        /* the orchestrator's condition 1: the held end goes only to the same process's open of the same name with
         * no more access and the same quality of service, and (the reviewer's R1) by the same identity: the
         * caller's token described now must match, byte for byte, the one the open was made with, so a thread
         * impersonating someone else cannot take an end bound to another thread's token; any other open drops it
         * and starts afresh */
        if (!(access & ~op->access) && open_file_sqos == op->sqos && op->desc &&
            (desc = x_describe_caller( current, &desc_size, &status )))
        {
            int same = desc_size == op->desc_size && !memcmp( desc, op->desc, desc_size );
            free( desc );
            if (!same) goto fresh;
            status = op->status;
            op->sock = -1;
            open_free( op );
            if (status)
            {
                set_error( status );
                return NULL;
            }
            /* GetNamedPipeServerProcessId: 0, the session's ids are not session 0's (S6); the session's server
             * end's session for GetNamedPipeServerSessionId */
            return pipe_bridge_client( pipe, sock, access, granted, 0, server_session, options );
        }
    fresh:
        open_free( op );
    }
    if (!pipe_bridge_request_ok( pipe, access )) return NULL;
    if (xp_ops >= XP_MAX_OPS)
    {
        set_error( STATUS_INSUFFICIENT_RESOURCES );
        return NULL;
    }
    /* the opener's token, as T5.2 sends it the other way; never one below impersonation level (checked before) */
    if (!(desc = x_describe_caller( current, &desc_size, &status )))
    {
        set_error( status );
        return NULL;
    }
    if (!(op = calloc( 1, sizeof(*op) )) || !(op->name = memdup( name, len )))
    {
        free( op );
        free( desc );
        set_error( STATUS_NO_MEMORY );
        return NULL;
    }
    xp_ops++;
    op->pid = pid;
    op->len = len;
    op->access = access;
    op->sqos = open_file_sqos;
    op->desc = desc;
    op->desc_size = desc_size;
    op->sock = -1;
    init_async_queue( &op->waiters );
    list_add_tail( &opens, &op->entry );
    /* R2 step 1: the session the opener launched into, that one only (no fall-through) */
    if ((scope = x_launch_session_of( pid ))) open_call( op, scope );
    else if (!(query = query_get( name, len, 0 ))) open_done( op, STATUS_INSUFFICIENT_RESOURCES );
    else if (query->done)  /* A2: answered within the last second */
    {
        if (query->present == 1) open_call( op, query->holder );
        else open_done( op, STATUS_OBJECT_NAME_NOT_FOUND );
    }
    else
    {
        op->phase = XP_QUERY;
        op->query = query;
    }
    if (op->phase == XP_DONE)  /* decided at once: no reason to come back */
    {
        status = op->status;
        open_free( op );
        set_error( status );
        return NULL;
    }
    set_error( STATUS_PIPE_NOT_AVAILABLE );
    return NULL;
}

/* ---- a user's server: session 0's calls ---- */

void x_pipe_serve( struct x_peer *peer, const struct wex_x_header *hdr, const char *body, size_t size )
{
    unsigned int type = hdr->type | WEX_X_REPLY, status, server_pid = 0;
    struct wex_x_pipe_open req;
    struct wex_x_pipe_open_reply rep;
    struct token *token;
    WCHAR *name;
    int sv[2];

    if (session0_server)  /* only session 0 asks, and only a user's server answers */
    {
        x_peer_reply( peer, type, hdr->call, STATUS_ACCESS_DENIED, 0, NULL, 0 );
        return;
    }
    if (hdr->type == WEX_X_PIPE_WAIT)
    {
        if (!size || size % sizeof(WCHAR) || hdr->desc_size || !(name = memdup( body, size )))
        {
            x_peer_reply( peer, type, hdr->call, STATUS_INVALID_PARAMETER, 0, NULL, 0 );
            return;
        }
        status = pipe_reverse_query( name, size, x_peer_uid( peer ) );
        free( name );
        x_peer_reply( peer, type, hdr->call, status, 0, NULL, 0 );
        return;
    }
    if (size < sizeof(req) || hdr->desc_size > size - sizeof(req))
    {
        fprintf( stderr, "session0: pipe open from session 0 refused: %u bytes, description %u\n",
                 (unsigned int)size, (unsigned int)hdr->desc_size );
        x_peer_reply( peer, type, hdr->call, STATUS_INVALID_PARAMETER, 0, NULL, 0 );
        return;
    }
    memcpy( &req, body, sizeof(req) );
    if (!req.name_len || req.name_len % sizeof(WCHAR) || req.name_len != size - sizeof(req) - hdr->desc_size ||
        (req.sqos & ~(OPEN_SQOS_LEVEL_MASK | OPEN_SQOS_DYNAMIC | OPEN_SQOS_EFFECTIVE | OPEN_SQOS_PRESENT)))
    {
        fprintf( stderr, "session0: pipe open from session 0 refused: name %u of %u bytes (description %u), "
                 "sqos %x\n", req.name_len, (unsigned int)size, (unsigned int)hdr->desc_size, req.sqos );
        x_peer_reply( peer, type, hdr->call, STATUS_INVALID_PARAMETER, 0, NULL, 0 );
        return;
    }
    /* condition 1 (X0): the only way a description in an X request becomes a token; a user's server believes session
     * 0 for any account, and the description's session must be 0 (link_bound_token). The level the server end
     * impersonates it at is this server's rule (token_impersonation_level: Windows' W3, R3) */
    if (!(token = link_bound_token( x_peer_uid( peer ), x_peer_session( peer ), body + sizeof(req), hdr->desc_size,
                                    &status )))
    {
        fprintf( stderr, "session0: pipe open from session 0 refused: the described token (%x)\n", status );
        x_peer_reply( peer, type, hdr->call, status, 0, NULL, 0 );
        return;
    }
    if (!(name = memdup( body + sizeof(req) + hdr->desc_size, req.name_len )))
    {
        release_object( token );
        x_peer_reply( peer, type, hdr->call, STATUS_NO_MEMORY, 0, NULL, 0 );
        return;
    }
    if (socketpair( AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv ) == -1)
    {
        free( name );
        release_object( token );
        x_peer_reply( peer, type, hdr->call, STATUS_TOO_MANY_OPENED_FILES, 0, NULL, 0 );
        return;
    }
    fcntl( sv[0], F_SETFL, O_NONBLOCK );
    memset( &rep, 0, sizeof(rep) );
    /* C2: the accept session 0 runs for T5.2, the other way: the pipe's descriptor (W1), the sharing, a listening
     * instance, B164's grant, B104's quality of service; the opener is session 0's (no lease: its id is session 0's) */
    status = pipe_bridge_accept( token, name, req.name_len, sv[0], x_peer_uid( peer ), 0, 1, req.client_pid, 0,
                                 req.access, req.sqos, &rep.granted, &server_pid, &rep.server_session );
    free( name );
    release_object( token );
    if (status)
    {
        close( sv[1] );
        x_peer_reply( peer, type, hdr->call, status, 0, NULL, 0 );
        return;
    }
    x_peer_reply_fd( peer, hdr, &rep, sizeof(rep), sv[1] );
}
