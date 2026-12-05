/*
 * WineExplorer system tier: a user's server starts the processes session 0's services launch in it (B216 step 2)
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

/* docs/SESSION0_USER_LAUNCH.md. A WEX_X_LAUNCH from session 0 (its only peer) is queued here; the session's service
 * manager, registered as the one that collects launches (C1: the session's system role, never "the first caller"),
 * takes it, checks the image (the shared machine trees, the same file as session 0 saw), starts it suspended with the
 * session user's own logon token (C3) and gives back its pid. The reply is a reference to the process for session 0
 * (as an OPEN of the process kind would make: SYNCHRONIZE and PROCESS_QUERY_LIMITED_INFORMATION only). The process
 * runs at session 0's WEX_LAUNCH_RESUME; it is ended at WEX_LAUNCH_END (A1) or when session 0's epoch ends before
 * that. A launch nobody takes or answers within LAUNCH_COLLECT_SECONDS fails with 1053 (C2). */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <pwd.h>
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
#include "sysrun.h"
#include "session0.h"
#include "session0_x.h"

#define LAUNCH_QUEUE_MAX        16  /* per session: launches waiting or not yet run (section 5) */
#define LAUNCH_COLLECT_SECONDS  30  /* C2: taken and answered by the service manager within this */
#define LAUNCH_TIMEOUT_STATUS   0xc007041d  /* ERROR_SERVICE_REQUEST_TIMEOUT (1053) as an NTSTATUS (FACILITY_NTWIN32) */

enum launch_state { LAUNCH_QUEUED, LAUNCH_TAKEN, LAUNCH_STARTED };

struct launch_entry
{
    struct list           entry;
    struct x_peer        *peer;
    unsigned int          call;      /* session 0's call number: a resend after a relink carries the same */
    unsigned int          id;        /* the service manager's handle on it */
    enum launch_state     state;
    struct timeout_user  *timeout;
    struct token         *caller;    /* session 0's caller (its described token): the reference's, and the audit's */
    void                 *data;      /* struct wex_x_launch_req, then the image, command line and directory */
    size_t                data_size;
    struct process       *process;   /* LAUNCH_STARTED: started suspended */
    unsigned int          tid;
    unsigned long long    ref;
};

static struct list launches = LIST_INIT( launches );
static unsigned int launch_count;
static unsigned int next_launch_id = 1;
static struct process *launcher;      /* C1: the registered service manager */
static struct event *launch_event;    /* signaled while a launch is queued */

static void launch_update_event(void)
{
    struct launch_entry *e;

    if (!launch_event) return;
    LIST_FOR_EACH_ENTRY( e, &launches, struct launch_entry, entry )
        if (e->state == LAUNCH_QUEUED)
        {
            set_event( launch_event );
            return;
        }
    reset_event( launch_event );
}

static void launch_free( struct launch_entry *e, int end )
{
    list_remove( &e->entry );
    launch_count--;
    if (e->timeout) remove_timeout_user( e->timeout );
    if (e->process)
    {
        if (end) end_launch_process( e->process );
        release_object( e->process );
    }
    if (e->caller) release_object( e->caller );
    free( e->data );
    free( e );
    launch_update_event();
}

static void launch_fail( struct launch_entry *e, unsigned int status )
{
    x_peer_reply( e->peer, WEX_X_LAUNCH | WEX_X_REPLY, e->call, status, 0, NULL, 0 );
    launch_free( e, 1 );
}

static void launch_timeout( void *private )
{
    struct launch_entry *e = private;

    e->timeout = NULL;
    fprintf( stderr, "session0: launch %u from session 0 not %s by the service manager in %u s\n", e->id,
             e->state == LAUNCH_QUEUED ? "taken" : "answered", LAUNCH_COLLECT_SECONDS );
    launch_fail( e, LAUNCH_TIMEOUT_STATUS );
}

static int launcher_alive(void)
{
    return launcher && launcher->running_threads;
}

/* this server's prefix: the config dir it opened and serves (config_dir_fd), so the child's view is by construction
 * the prefix this server is (the reviewer's R5), not an environment variable */
static const char *session_prefix( char *buf, size_t size )
{
    char link[64];
    ssize_t n;

    if (config_dir_fd == -1) return NULL;
    snprintf( link, sizeof(link), "/proc/self/fd/%d", config_dir_fd );
    if ((n = readlink( link, buf, size - 1 )) <= 0 || buf[0] != '/') return NULL;
    buf[n] = 0;
    return buf;
}

/* the session's Unix variables a launched program gets (the reviewer's list, and XAUTHORITY for DISPLAY) */
static int launch_env_allowed( const char *var )
{
    static const char *const names[] =
    {
        "HOME=", "USER=", "LOGNAME=", "XDG_RUNTIME_DIR=", "WAYLAND_DISPLAY=", "DISPLAY=", "XAUTHORITY=",
        "DBUS_SESSION_BUS_ADDRESS=", "LANG=", "LANGUAGE=", "PATH=",
    };
    unsigned int i;

    if (!strncmp( var, "LC_", 3 )) return 1;
    for (i = 0; i < ARRAY_SIZE(names); i++) if (!strncmp( var, names[i], strlen( names[i] ))) return 1;
    return 0;
}

/* new_process with WEX_LAUNCH_SESSION_CHILD (B216 step 2, the reviewer's point 1): only the registered launcher, only
 * for a launch it took; the child's Unix environment from this server's own (its prefix and the session's
 * variables), never the launcher's. The size of the blob (VAR=value\0 ...) in *out, or 0 with the error set. */
data_size_t x_launch_child_env( unsigned int id, file_pos_t file_id, file_pos_t file_dev, file_pos_t file_size,
                                char **out )
{
    extern char **environ;
    struct launch_entry *e, *found = NULL;
    const struct wex_x_launch_req *lreq;
    char prefix_buf[4096], *blob, *p;
    const char *prefix;
    size_t size, n;
    char **v;

    *out = NULL;
    if (session0_server || !launcher || launcher != current->process)
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    /* R3: a launch the launcher took and has not started a child for (one child per launch) */
    LIST_FOR_EACH_ENTRY( e, &launches, struct launch_entry, entry )
        if (e->id == id && e->state == LAUNCH_TAKEN && !e->process) { found = e; break; }
    if (!found || !(prefix = session_prefix( prefix_buf, sizeof(prefix_buf) )))
    {
        set_error( STATUS_INVALID_PARAMETER );
        return 0;
    }
    /* N4: the image the child is made from is the file session 0 named (device, index and size; the shared trees
     * are the same file in both servers' views) */
    lreq = found->data;
    if (lreq->file_id && (lreq->file_id != file_id || lreq->file_dev != file_dev || lreq->file_size != file_size))
    {
        fprintf( stderr, "session0: launch %u refused: the image is not the file session 0 named\n", id );
        set_error( STATUS_OBJECT_NAME_NOT_FOUND );
        return 0;
    }
    size = strlen( "WINEPREFIX=" ) + strlen( prefix ) + 1;
    for (v = environ; *v; v++) if (launch_env_allowed( *v )) size += strlen( *v ) + 1;
    /* R1: the whole environment or none, never cut */
    if (size > get_reply_max_size())
    {
        set_error( STATUS_BUFFER_TOO_SMALL );
        return 0;
    }
    if (!(blob = malloc( size ))) return 0;
    p = blob + sprintf( blob, "WINEPREFIX=%s", prefix ) + 1;
    for (v = environ; *v; v++)
    {
        if (!launch_env_allowed( *v )) continue;
        n = strlen( *v ) + 1;
        memcpy( p, *v, n );
        p += n;
    }
    *out = blob;
    return p - blob;
}

/* R3: new_process made the launch's child: it is recorded on the launch, so set_session_launch_result accepts only it
 * and a launch that fails or times out (its services.exe gone) ends it */
void x_launch_child_created( unsigned int id, struct process *process )
{
    struct launch_entry *e;

    LIST_FOR_EACH_ENTRY( e, &launches, struct launch_entry, entry )
        if (e->id == id && e->state == LAUNCH_TAKEN && !e->process)
        {
            e->process = (struct process *)grab_object( process );
            return;
        }
}

/* WEX_X_LAUNCH, in a user's server: queued for the service manager (its reply comes when it has answered) */
void x_launch_serve( struct x_peer *peer, const struct wex_x_header *hdr, const char *body, size_t size )
{
    struct wex_x_launch_req req;
    struct launch_entry *e;
    struct token *token;
    unsigned int status;
    size_t strings;

    if (session0_server)  /* only session 0 launches, and only in a user's server */
    {
        x_peer_reply( peer, hdr->type | WEX_X_REPLY, hdr->call, STATUS_ACCESS_DENIED, 0, NULL, 0 );
        return;
    }
    LIST_FOR_EACH_ENTRY( e, &launches, struct launch_entry, entry )
    {
        if (e->peer != peer || e->call != hdr->call) continue;
        /* sent again after a relink: its answer again, or the answer still to come */
        if (e->state == LAUNCH_STARTED)
        {
            struct { struct wex_x_granted g; struct wex_x_launch_reply r; } rep;

            rep.g.access = SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION;
            rep.g.ready = 0;
            rep.r.pid = e->process->id;
            rep.r.tid = e->tid;
            x_peer_reply( peer, hdr->type | WEX_X_REPLY, hdr->call, STATUS_SUCCESS, e->ref, &rep, sizeof(rep) );
        }
        return;
    }
    if (size < sizeof(req) || hdr->desc_size > size - sizeof(req)) goto invalid;
    memcpy( &req, body, sizeof(req) );
    strings = size - sizeof(req) - hdr->desc_size;
    if ((size_t)req.image_len + req.cmdline_len + req.cwd_len != strings || !req.image_len ||
        (req.image_len | req.cmdline_len | req.cwd_len) % sizeof(WCHAR))
        goto invalid;
    /* condition 1 (X0): the only way a description in an X request becomes a token; a user's server believes session
     * 0 for any account, and the description's session must be 0 */
    if (!(token = link_bound_token( x_peer_uid( peer ), x_peer_session( peer ), body + sizeof(req), hdr->desc_size,
                                    &status )))
    {
        x_peer_reply( peer, hdr->type | WEX_X_REPLY, hdr->call, status, 0, NULL, 0 );
        return;
    }
    if (launch_count >= LAUNCH_QUEUE_MAX)
    {
        fprintf( stderr, "session0: launch from session 0's process %04x refused: %u launches pending\n",
                 req.caller_pid, launch_count );
        release_object( token );
        x_peer_reply( peer, hdr->type | WEX_X_REPLY, hdr->call, STATUS_INSUFFICIENT_RESOURCES, 0, NULL, 0 );
        return;
    }
    if (!(e = calloc( 1, sizeof(*e) )) || !(e->data = malloc( sizeof(req) + strings )))
    {
        free( e );
        release_object( token );
        x_peer_reply( peer, hdr->type | WEX_X_REPLY, hdr->call, STATUS_NO_MEMORY, 0, NULL, 0 );
        return;
    }
    memcpy( e->data, &req, sizeof(req) );
    memcpy( (char *)e->data + sizeof(req), body + sizeof(req) + hdr->desc_size, strings );
    e->data_size = sizeof(req) + strings;
    e->peer = peer;
    e->call = hdr->call;
    e->id = next_launch_id++;
    if (!next_launch_id) next_launch_id = 1;
    e->state = LAUNCH_QUEUED;
    e->caller = token;
    e->timeout = add_timeout_user( -(timeout_t)LAUNCH_COLLECT_SECONDS * TICKS_PER_SEC, launch_timeout, e );
    list_add_tail( &launches, &e->entry );
    launch_count++;
    if (launch_count == LAUNCH_QUEUE_MAX / 2)
        fprintf( stderr, "session0: %u launches pending (half the limit)\n", launch_count );
    fprintf( stderr, "session0: launch %u from session 0's process %04x queued%s\n", e->id, req.caller_pid,
             launcher_alive() ? "" : " (no service manager registered yet)" );
    launch_update_event();
    return;

invalid:
    x_peer_reply( peer, hdr->type | WEX_X_REPLY, hdr->call, STATUS_INVALID_PARAMETER, 0, NULL, 0 );
}

/* WEX_X_LAUNCH_CTL: resume a started launch, or end it (A1) */
unsigned int x_launch_ctl_serve( struct x_peer *peer, const char *body, size_t size )
{
    struct wex_x_launch_ctl ctl;
    struct launch_entry *e;
    struct thread *thread;

    if (session0_server || size != sizeof(ctl)) return STATUS_INVALID_PARAMETER;
    memcpy( &ctl, body, sizeof(ctl) );
    LIST_FOR_EACH_ENTRY( e, &launches, struct launch_entry, entry )
    {
        if (e->peer != peer || e->state != LAUNCH_STARTED || e->process->id != ctl.pid) continue;
        if (ctl.op == WEX_LAUNCH_RESUME)
        {
            LIST_FOR_EACH_ENTRY( thread, &e->process->thread_list, struct thread, proc_entry )
                if (thread->id == e->tid && thread->suspend > 0) resume_thread( thread );
            fprintf( stderr, "session0: launch %u (pid %04x) runs\n", e->id, ctl.pid );
            launch_free( e, 0 );
            return STATUS_SUCCESS;
        }
        if (ctl.op == WEX_LAUNCH_END)
        {
            fprintf( stderr, "session0: launch %u (pid %04x) ended before it ran (A1)\n", e->id, ctl.pid );
            launch_free( e, 1 );
            return STATUS_SUCCESS;
        }
        return STATUS_INVALID_PARAMETER;
    }
    return STATUS_INVALID_CID;  /* gone already (it ran, or ended) */
}

/* session 0's epoch ended: what it launched and never ran is ended, what waits is dropped */
void x_launch_peer_gone( struct x_peer *peer )
{
    struct launch_entry *e, *next;

    LIST_FOR_EACH_ENTRY_SAFE( e, next, &launches, struct launch_entry, entry )
        if (e->peer == peer)
        {
            if (e->state == LAUNCH_STARTED)
                fprintf( stderr, "session0: launch %u (pid %04x) ended: session 0 went before it ran\n", e->id,
                         e->process->id );
            launch_free( e, 1 );
        }
}

/* C1: the session's service manager registers; only the session's system role (the launcher-vouched connection,
 * SYSTEM's token, SeTcbPrivilege: sysrun_process_is_tcb_system), and one at a time while it lives */
DECL_HANDLER(register_session_launcher)
{
    if (session0_server || !session0_client || !sysrun_process_is_tcb_system( current->process ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (launcher_alive() && launcher != current->process)
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (!launch_event &&
        !(launch_event = create_event( NULL, empty_str, 0, 1, 0, NULL ))) return;
    if (launcher != current->process)
    {
        if (launcher) release_object( launcher );
        launcher = (struct process *)grab_object( current->process );
        fprintf( stderr, "session0: process %04x collects session 0's launches\n", launcher->id );
    }
    launch_update_event();
    reply->event = alloc_handle( current->process, launch_event, SYNCHRONIZE, 0 );
}

DECL_HANDLER(get_session_launch)
{
    struct launch_entry *e;
    struct token *token;

    if (!launcher || launcher != current->process)
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    LIST_FOR_EACH_ENTRY( e, &launches, struct launch_entry, entry )
    {
        if (e->state != LAUNCH_QUEUED) continue;
        if (e->data_size > get_reply_max_size())
        {
            set_error( STATUS_BUFFER_TOO_SMALL );
            return;
        }
        /* C3: the session user's own logon token, as the user's programs have it; never session 0's description */
        if (!(token = session_logon_token())) return;
        if (!(reply->token = alloc_handle( current->process, token, TOKEN_ALL_ACCESS, 0 )))
        {
            release_object( token );
            return;
        }
        release_object( token );
        e->state = LAUNCH_TAKEN;
        reply->id = e->id;
        reply->launch_size = e->data_size;
        {
            /* after the launch: the session user's name (as ntdll names the user's profile; this server runs as the
             * user), a NUL, and this server's prefix (the user's view of C:, for the working directory's check) */
            struct passwd *pw = getpwuid( getuid() );
            char prefix_buf[4096];
            const char *prefix = session_prefix( prefix_buf, sizeof(prefix_buf) );
            size_t name_len = pw && pw->pw_name ? strlen( pw->pw_name ) : 0;
            size_t prefix_len = prefix ? strlen( prefix ) : 0;
            char *out;

            if (e->data_size + name_len + 1 + prefix_len > get_reply_max_size()) name_len = prefix_len = 0;
            if ((out = set_reply_data_size( e->data_size + name_len + 1 + prefix_len )))
            {
                memcpy( out, e->data, e->data_size );
                if (name_len) memcpy( out + e->data_size, pw->pw_name, name_len );
                out[e->data_size + name_len] = 0;
                if (prefix_len) memcpy( out + e->data_size + name_len + 1, prefix, prefix_len );
            }
        }
        launch_update_event();
        return;
    }
    set_error( STATUS_NO_MORE_ENTRIES );
}

DECL_HANDLER(set_session_launch_result)
{
    struct { struct wex_x_granted g; struct wex_x_launch_reply r; } rep;
    struct launch_entry *e, *found = NULL;
    struct process *process;
    struct thread *thread;

    if (!launcher || launcher != current->process)
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    LIST_FOR_EACH_ENTRY( e, &launches, struct launch_entry, entry )
        if (e->id == req->id && e->state == LAUNCH_TAKEN) { found = e; break; }
    if (!found)
    {
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    if (req->status)
    {
        launch_fail( found, req->status );
        return;
    }
    /* R3: the process the service manager says it started must be the one new_process made for this launch (the
     * audit names that process), its own child, still suspended */
    process = found->process;
    thread = !process || list_empty( &process->thread_list ) ? NULL :
             LIST_ENTRY( list_head( &process->thread_list ), struct thread, proc_entry );
    if (!process || process->id != req->pid || process->parent_id != launcher->id || !thread || thread->suspend <= 0)
    {
        launch_fail( found, STATUS_ACCESS_DENIED );  /* ends the launch's child, if it made one */
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (!(found->ref = x_issue_process_ref( found->peer, &process->obj,
                                            SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, found->caller )))
    {
        launch_fail( found, STATUS_INSUFFICIENT_RESOURCES );
        return;
    }
    found->tid = thread->id;
    found->state = LAUNCH_STARTED;
    if (found->timeout) remove_timeout_user( found->timeout );
    found->timeout = NULL;
    rep.g.access = SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION;
    rep.g.ready = 0;
    rep.r.pid = process->id;
    rep.r.tid = thread->id;
    fprintf( stderr, "session0: launch %u started suspended: pid %04x tid %04x\n", found->id, process->id,
             thread->id );
    x_peer_reply( found->peer, WEX_X_LAUNCH | WEX_X_REPLY, found->call, STATUS_SUCCESS, found->ref, &rep,
                  sizeof(rep) );
}
