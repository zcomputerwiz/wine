/*
 * WineExplorer system tier: processes of a session's server, opened by session 0 (X3, M3 waits and queries)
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

/* docs/SESSION0_CROSS_SERVER.md, M3. Session 0 opens a process of a session's server (its id is in a block that
 * server leased) over the X0 link:
 * - the owner (the session's server) serves the process kind: it checks the rights against the caller's token
 *   (link_bound_token) and the process's descriptor, and answers WEX_X_INFO from its own data; only session 0's
 *   callers (a user's server's one peer), never another user's server;
 * - session 0 holds a remote process object: OpenProcess starts an open (OPEN, then INFO, then SUBSCRIBE) and ntdll
 *   waits on the returned call; the object is signaled at the death notice (after INFO again for the exit code) or
 *   when the owner's epoch ends (M6); get_process_info and get_process_image_name answer from the owner's
 *   information; every other operation on it is STATUS_NOT_SUPPORTED. */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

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
#include "session0.h"
#include "session0_x.h"
#include "e1s_token.h"

/* ---- the owner's side: the process kind ---- */

static int process_class_supported( unsigned int info_class )
{
    switch (info_class)
    {
    case ProcessBasicInformation:
    case ProcessTimes:
    case ProcessPriorityClass:
    case ProcessSessionInformation:
    case ProcessWow64Information:
    case ProcessImageFileName:
    case ProcessImageFileNameWin32:
        return 1;
    }
    return 0;
}

static unsigned int xproc_open( const void *name, unsigned int size, unsigned int access, struct token *token,
                                uid_t uid, struct object **obj, unsigned int *granted, int *created )
{
    struct process *process;
    unsigned int pid, mapped;

    /* M3: session 0's callers only; session 0's own processes are not opened over the link (a user's server
     * acting on them, or on another user's, is not in this design) */
    if (session0_server) return STATUS_ACCESS_DENIED;
    if (size != sizeof(pid)) return STATUS_INVALID_PARAMETER;
    memcpy( &pid, name, sizeof(pid) );
    clear_error();
    if (!(process = get_process_from_id( pid ))) return get_error();
    mapped = map_obj_access( &process->obj, access );
    /* B238: a holder in another server never dominates a protected process */
    if (!check_object_access( token, &process->obj, &mapped ) || !protection_permits( &process->obj, mapped, NULL ))
    {
        unsigned int status = get_error();

        release_object( process );
        clear_error();
        return status ? status : STATUS_ACCESS_DENIED;
    }
    *obj = &process->obj;
    *granted = mapped;
    return STATUS_SUCCESS;
}

static int xproc_ready( struct object *obj )
{
    return !((struct process *)obj)->running_threads;
}

static unsigned int xproc_try_acquire( struct object *obj )
{
    return xproc_ready( obj ) ? STATUS_SUCCESS : STATUS_TIMEOUT;  /* a process is not consumed by a wait */
}

static void xproc_give_back( struct object *obj )
{
}

static unsigned int xproc_info( struct object *obj, unsigned int granted, unsigned int info_class, void **data,
                                size_t *size )
{
    static unsigned char warned[64];
    struct process *process = (struct process *)obj;
    struct wex_x_process_info info;
    unsigned int image_len = process->image ? process->imagelen : 0;
    char *buf;

    if (!process_class_supported( info_class ))
    {
        /* one c2r-split lab run shows which further classes Click-to-Run asks for */
        if (info_class >= sizeof(warned) * 8 || !(warned[info_class / 8] & (1 << (info_class % 8))))
        {
            if (info_class < sizeof(warned) * 8) warned[info_class / 8] |= 1 << (info_class % 8);
            fprintf( stderr, "x3: FIXME: process information class %u for session 0 is not supported\n", info_class );
        }
        return STATUS_NOT_SUPPORTED;
    }
    /* every supported class needs the limited query right, as get_process_info does (Windows: Vista and later) */
    if (!(granted & PROCESS_QUERY_LIMITED_INFORMATION)) return STATUS_ACCESS_DENIED;
    if (image_len > 32768) image_len = 0;
    memset( &info, 0, sizeof(info) );
    info.affinity      = process->affinity;
    info.peb           = process->peb;
    info.start_time    = process->start_time;
    info.end_time      = process->end_time;
    info.pid           = get_process_id( process );
    info.ppid          = process->parent_id;
    info.exit_code     = process->exit_code;
    info.session_id    = process->session_id;
    info.priority      = process->priority;
    info.base_priority = process->base_priority;
    info.disable_boost = process->disable_boost;
    info.machine       = process->machine;
    info.running       = process->running_threads != 0;
    info.image_len     = image_len;
    if (!(buf = malloc( sizeof(info) + image_len ))) return STATUS_NO_MEMORY;
    memcpy( buf, &info, sizeof(info) );
    if (image_len) memcpy( buf + sizeof(info), process->image, image_len );
    *data = buf;
    *size = sizeof(info) + image_len;
    return STATUS_SUCCESS;
}

/* X4: a read of the process's memory, through this server's own process object (the path a local read with a VM_READ
 * handle takes): never a Unix pid from the caller, never a descriptor handed out */
static unsigned int xproc_read( struct object *obj, unsigned int granted, unsigned long long addr, unsigned int size,
                                void **data, size_t *data_size )
{
    struct process *process = (struct process *)obj;
    unsigned int status;
    char *buf;

    if (!(granted & PROCESS_VM_READ)) return STATUS_ACCESS_DENIED;
    if (!process->running_threads) return STATUS_PROCESS_IS_TERMINATING;
    if (!(buf = malloc( size ))) return STATUS_NO_MEMORY;
    clear_error();
    if (!read_process_memory( process, addr, size, buf ))
    {
        status = get_error();
        clear_error();
        free( buf );
        return status ? status : STATUS_PARTIAL_COPY;
    }
    *data = buf;
    *data_size = size;
    return STATUS_SUCCESS;
}

/* X4: the process's token, for session 0 (the kind is refused in session 0 itself, so a user's server never gets a
 * token this way): the token's own descriptor decides, for the caller's token, as OpenProcessToken's would */
static unsigned int xproc_token( struct object *obj, unsigned int granted, struct token *caller, unsigned int access,
                                 unsigned int *token_granted, void **data, size_t *data_size )
{
    struct process *process = (struct process *)obj;
    data_size_t size;
    unsigned int status, mapped;
    void *desc;

    struct object *token_obj = (struct object *)process->token;  /* (struct token is opaque here; obj comes first) */

    if (!(granted & PROCESS_QUERY_LIMITED_INFORMATION)) return STATUS_ACCESS_DENIED;
    if (!process->token) return STATUS_NO_TOKEN;
    mapped = map_obj_access( token_obj, access );
    clear_error();
    if (!check_object_access( caller, token_obj, &mapped ))
    {
        status = get_error();
        clear_error();
        return status ? status : STATUS_ACCESS_DENIED;
    }
    if (!(desc = x_describe_token( process->token, &size, &status ))) return status;
    *token_granted = mapped;
    *data = desc;
    *data_size = size;
    return STATUS_SUCCESS;
}

/* BWO-12: a handle of the process for session 0 (DuplicateHandle with this process as the source and session 0's
 * caller as the destination), by its value in the process's table. The reference must hold PROCESS_DUP_HANDLE
 * (decided at the open for the opener's token: an impersonated client's, BWO-11). The duplicate gets the source
 * handle's access with DUPLICATE_SAME_ACCESS, else the request, checked for more than the source holds (BWO-13). A
 * disk file (BWO-13's rule follows the event's, inferred: unmeasured on Windows): its descriptor is re-opened with the
 * access that gives (read, write, append, or neither), so session 0 holds nothing the handle did not. An event:
 * the caller makes a reference to it for session 0 with that access, and the event stays here (session 0's
 * stand-in sends Set, Reset, Pulse, queries and waits). Any other type (a directory opened as a file too):
 * STATUS_NOT_SUPPORTED, with a FIXME once per type. */
static unsigned int xproc_dup( struct object *obj, unsigned int granted, const struct wex_x_dup_req *req,
                               struct token *caller, struct token *dest, struct wex_x_dup_reply *reply, int *fd_out,
                               struct object **dup_out )
{
    static const struct type_descr *warned[32];
    struct process *process = (struct process *)obj;
    obj_handle_t handle = (obj_handle_t)req->handle;
    unsigned int src_access, access, status, i;
    struct object *src;
    struct fd *fd;
    struct stat st;
    char path[32];
    int unix_fd, flags, read_ok, write_ok, append_ok;

    *fd_out = -1;
    *dup_out = NULL;
    if (!(granted & PROCESS_DUP_HANDLE)) return STATUS_ACCESS_DENIED;
    if (req->options & ~DUPLICATE_SAME_ACCESS) return STATUS_NOT_SUPPORTED;
    /* no pseudo-handles: they would name this server's own caller, not the process */
    if (!handle || req->handle != handle || handle >= 0xfffffff0) return STATUS_INVALID_HANDLE;
    if (!process->running_threads) return STATUS_PROCESS_IS_TERMINATING;
    clear_error();
    if (!(src = get_handle_obj( process, handle, 0, NULL )))
    {
        status = get_error();
        clear_error();
        return status ? status : STATUS_INVALID_HANDLE;
    }
    src_access = get_handle_access( process, handle );
    if (req->options & DUPLICATE_SAME_ACCESS) access = src_access;
    else
    {
        /* BWO-13: as duplicate_handle in one server: the request, not the source handle's access, decides; a request
         * for more than the source holds is checked against the object's descriptor for the caller and for the
         * destination (Windows 11 measured for an event: a QUERY-only client handle duplicated with
         * QUERY_STATE | MODIFY_STATE gives both) */
        access = map_obj_access( src, req->access ) & (map_obj_access( src, GENERIC_ALL ) | MAXIMUM_ALLOWED);
        if (access & ~src_access)
        {
            clear_error();
            if (!caller || !check_object_access( caller, src, &access ) ||
                (dest && !check_object_access( dest, src, &access )))
            {
                status = get_error();
                clear_error();
                release_object( src );
                return status ? status : STATUS_ACCESS_DENIED;
            }
        }
    }
    /* an event: this server keeps it, session 0 gets a reference with these rights (the caller makes it) */
    if (src->ops->type == &event_type && !is_x_rsync( src ))
    {
        *dup_out = src;  /* taken */
        reply->granted = access;
        reply->type = WEX_X_DUP_EVENT;
        return STATUS_SUCCESS;
    }
    /* a stand-in for one of session 0's own Global objects: session 0 opens it by name */
    if (is_x_rsync( src ))
    {
        release_object( src );
        return STATUS_NOT_SUPPORTED;
    }
    if (src->ops->type != &file_type)
    {
        for (i = 0; i < ARRAY_SIZE(warned) && warned[i] && warned[i] != src->ops->type; i++) ;
        if (i < ARRAY_SIZE(warned) && !warned[i])
        {
            const struct unicode_str *name = &src->ops->type->name;
            char type_name[32];
            unsigned int j, n = min( name->len / sizeof(WCHAR), sizeof(type_name) - 1 );

            for (j = 0; j < n; j++) type_name[j] = name->str[j] < 0x80 ? (char)name->str[j] : '?';
            type_name[n] = 0;
            warned[i] = src->ops->type;
            fprintf( stderr, "x0: FIXME: a duplicate for session 0 of a %s handle is not supported\n", type_name );
        }
        release_object( src );
        return STATUS_NOT_SUPPORTED;
    }
    if (file_owner_limit( src ))  /* B300: the object session 0 makes would not carry the limit */
    {
        release_object( src );
        return STATUS_NOT_SUPPORTED;
    }
    fd = get_obj_fd( src );
    release_object( src );
    if (!fd) return STATUS_OBJECT_TYPE_MISMATCH;
    unix_fd = get_unix_fd( fd );
    release_object( fd );
    if (unix_fd == -1 || fstat( unix_fd, &st ) == -1 || !S_ISREG( st.st_mode ))
    {
        clear_error();
        return STATUS_NOT_SUPPORTED;  /* a directory, a device or a pipe opened as a file: not sent */
    }
    read_ok = !!(access & (FILE_READ_DATA | FILE_EXECUTE));
    write_ok = !!(access & FILE_WRITE_DATA);
    append_ok = !write_ok && (access & FILE_APPEND_DATA);
    if (read_ok && (write_ok || append_ok)) flags = O_RDWR;
    else if (write_ok || append_ok) flags = O_WRONLY;
    else if (read_ok) flags = O_RDONLY;
#ifdef O_PATH
    else flags = O_PATH;  /* neither: a descriptor that can neither read nor write */
#else
    else flags = O_RDONLY;
#endif
    if (append_ok) flags |= O_APPEND;
    /* a new open of the same inode, with this server's credentials (the source's owner): the Windows rights decided
     * above limit it, not the file's Unix mode. A source on a file unlinked since works too (/proc keeps the inode),
     * as a duplicate of the handle does on Windows: intended */
    snprintf( path, sizeof(path), "/proc/self/fd/%d", unix_fd );
    if ((*fd_out = open( path, flags | O_CLOEXEC | O_NOCTTY )) == -1)
    {
        file_set_error();
        status = get_error();
        clear_error();
        return status ? status : STATUS_ACCESS_DENIED;
    }
    reply->granted = access;
    reply->type = WEX_X_DUP_FILE;
    reply->sharing = FILE_SHARE_READ | FILE_SHARE_WRITE;
    return STATUS_SUCCESS;
}

static const struct x_kind_ops process_kind =
{
    .kind        = WEX_X_KIND_PROCESS,
    .open        = xproc_open,
    .ready       = xproc_ready,
    .try_acquire = xproc_try_acquire,
    .give_back   = xproc_give_back,
    .info        = xproc_info,
    .read        = xproc_read,
    .token       = xproc_token,
    .dup         = xproc_dup,
};

static void launch_records_ended( unsigned int launcher );

/* a process of this server ended: session 0's subscriptions to it get their death notice */
void x_process_ended( struct process *process )
{
    x_object_changed( &process->obj );
    launch_records_ended( process->id );  /* B284 (R2): a launcher's records end with it */
    x_pipe_process_ended( process->id );  /* B284 (A1): and the pipe ends held for it */
}

/* ---- session 0's side: the remote process ---- */

/* the exit status a remote process reports when its owner's epoch ended before its death notice came (M6), or the
 * owner could not say after the notice: an error status, never STILL_ACTIVE nor 0, so a caller comparing exit codes
 * does not take it for a clean exit */
#define X_OWNER_GONE_EXIT STATUS_CONNECTION_DISCONNECTED

/* how long session 0 waits for the owner to open a process (the review: a stopped or busy user's server must not
 * hold a session 0 service's thread); past it the id counts as unreachable, as before X3 */
#define X_OPEN_DEADLINE 5

struct x_rproc
{
    struct object              obj;
    struct object             *sync;      /* signaled once it has ended, or its owner did */
    struct x_held             *held;      /* NULL before the open's reply */
    struct x_peer             *peer;      /* the owner at the open (the held reference keeps the current one) */
    struct wex_x_process_info  info;      /* the owner's, at the open and at the death notice */
    WCHAR                     *image;
    unsigned int               granted;
    int                        ended;
    int                        refreshing;  /* an INFO after the death notice is in flight */
    struct x_launch           *launch;      /* B216 step 2: the launch it stands for, or NULL (an open) */
};

/* an open in progress: the caller waits on it, then takes the handle with x_process_result */
struct x_pcall
{
    struct object              obj;
    struct object             *sync;      /* signaled when the open has ended */
    struct process            *caller;    /* only this process takes the result */
    struct x_rproc            *rproc;
    struct timeout_user       *timeout;   /* X_OPEN_DEADLINE */
    unsigned int               status;    /* STATUS_PENDING while it runs */
    unsigned int               access;
    unsigned int               attributes;
    unsigned int               op;        /* WEX_PCALL_*: the open (X3), a read or the token (X4) */
    void                      *data;      /* a read's bytes */
    unsigned int               data_size; /* the bytes asked for */
    struct token              *token;     /* the token, built here from the owner's description */
    unsigned int               token_access;
    struct object             *dup;       /* BWO-12: the duplicated object, made here from the owner's reply */
    unsigned int               dup_access;
    unsigned int               tid;       /* B216 step 2, a launch: its first thread */
    unsigned int               launch_flags;  /* ... WEX_LAUNCH_* */
};

static const WCHAR rproc_type_name[] = {'P','r','o','c','e','s','s'};

/* its own type (not process_type, so SeDebugPrivilege's rule for processes does not widen a handle beyond what the
 * owner granted), with the process type's name and mapping; not in the server's type list, so the object type
 * statistics do not count it */
static struct type_descr rproc_type =
{
    { rproc_type_name, sizeof(rproc_type_name) },
    PROCESS_ALL_ACCESS,
    {
        STANDARD_RIGHTS_READ | PROCESS_VM_READ | PROCESS_QUERY_INFORMATION,
        STANDARD_RIGHTS_WRITE | PROCESS_SUSPEND_RESUME | PROCESS_SET_INFORMATION | PROCESS_SET_QUOTA
        | PROCESS_CREATE_PROCESS | PROCESS_DUP_HANDLE | PROCESS_VM_WRITE | PROCESS_VM_OPERATION
        | PROCESS_CREATE_THREAD,
        STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE,
        PROCESS_ALL_ACCESS
    },
};

static void rproc_dump( struct object *obj, int verbose );
static struct object *rproc_get_sync( struct object *obj );
static unsigned int rproc_map_access( struct object *obj, unsigned int access );
static void rproc_destroy( struct object *obj );

static const struct object_ops rproc_ops =
{
    .size       = sizeof(struct x_rproc),
    .type       = &rproc_type,
    .dump       = rproc_dump,
    .get_sync   = rproc_get_sync,
    .map_access = rproc_map_access,
    .set_sd     = proxy_set_sd,  /* B183 */
    .destroy    = rproc_destroy,
};

static void pcall_dump( struct object *obj, int verbose );
static struct object *pcall_get_sync( struct object *obj );
static void pcall_destroy( struct object *obj );

static const struct object_ops pcall_ops =
{
    .size     = sizeof(struct x_pcall),
    .type     = &no_type,
    .dump     = pcall_dump,
    .get_sync = pcall_get_sync,
    .destroy  = pcall_destroy,
};

static void rproc_dump( struct object *obj, int verbose )
{
    struct x_rproc *rproc = (struct x_rproc *)obj;
    fprintf( stderr, "Remote process pid=%04x ended=%d\n", rproc->info.pid, rproc->ended );
}

static struct object *rproc_get_sync( struct object *obj )
{
    struct x_rproc *rproc = (struct x_rproc *)obj;
    return grab_object( rproc->sync );
}

static unsigned int rproc_map_access( struct object *obj, unsigned int access )
{
    access = default_map_access( obj, access );
    if (access & PROCESS_QUERY_INFORMATION) access |= PROCESS_QUERY_LIMITED_INFORMATION;
    if (access & PROCESS_SET_INFORMATION) access |= PROCESS_SET_LIMITED_INFORMATION;
    return access;
}

static void x_ignore_reply( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                            size_t body_size )
{
}

struct x_launch;
static void launch_release( struct x_launch *launch );
static void launch_caller_leave( process_id_t pid );

static void rproc_destroy( struct object *obj )
{
    struct x_rproc *rproc = (struct x_rproc *)obj;

    if (rproc->launch) launch_release( rproc->launch );  /* B216 step 2 (A1) */
    if (rproc->held)
    {
        /* the last handle here: the owner drops its entry (idempotent, so one that crosses a link loss is fine) */
        if (rproc->held->peer)
            x_call( rproc->held->peer, WEX_X_RELEASE, rproc->held->id, NULL, 0, NULL, 0, NULL, 0, 0,
                    x_ignore_reply, NULL );
        x_held_free( rproc->held );
    }
    if (rproc->sync) release_object( rproc->sync );
    free( rproc->image );
}

static void pcall_dump( struct object *obj, int verbose )
{
    struct x_pcall *call = (struct x_pcall *)obj;
    fprintf( stderr, "Remote process open status=%08x\n", call->status );
}

static struct object *pcall_get_sync( struct object *obj )
{
    struct x_pcall *call = (struct x_pcall *)obj;
    return grab_object( call->sync );
}

static void pcall_destroy( struct object *obj )
{
    struct x_pcall *call = (struct x_pcall *)obj;

    if (call->timeout) remove_timeout_user( call->timeout );
    if (call->rproc) release_object( call->rproc );
    if (call->caller) release_object( call->caller );
    if (call->sync) release_object( call->sync );
    if (call->token) release_object( call->token );
    if (call->dup) release_object( call->dup );
    free( call->data );
}

static void rproc_set_ended( struct x_rproc *rproc )
{
    if (rproc->ended) return;
    rproc->ended = 1;
    signal_sync( rproc->sync );
}

/* the owner's information in an INFO reply; 0 when it is malformed */
static int rproc_take_info( struct x_rproc *rproc, const void *body, size_t size )
{
    struct wex_x_process_info info;
    WCHAR *image = NULL;

    if (size < sizeof(info)) return 0;
    memcpy( &info, body, sizeof(info) );
    if (info.image_len != size - sizeof(info) || info.image_len % sizeof(WCHAR)) return 0;
    /* the owner is a user's server: what session 0 already knows is not taken from it (the id asked for, the
     * session of its link); the rest are the owner's claims */
    if (info.pid != rproc->info.pid) return 0;
    info.session_id = x_peer_session( rproc->peer );
    if (info.image_len && !(image = memdup( (const char *)body + sizeof(info), info.image_len ))) return 0;
    free( rproc->image );
    rproc->image = image;
    rproc->info = info;
    return 1;
}

/* the INFO after the death notice: the exit code and end time, then the process is signaled */
static void rproc_refresh_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                                size_t body_size )
{
    struct x_rproc *rproc = ctx;

    rproc->refreshing = 0;
    if (status || !rproc_take_info( rproc, body, body_size ) || rproc->info.running)
    {
        /* the owner cannot say (gone, or the reference was released): it has ended as far as session 0 knows */
        if (!rproc->info.end_time) rproc->info.end_time = current_time;
        if (rproc->info.running) rproc->info.exit_code = X_OWNER_GONE_EXIT;
        rproc->info.running = 0;
    }
    rproc_set_ended( rproc );
    release_object( rproc );
}

/* a NOTICE (the process ended: its readiness) or the owner's epoch ended (held->peer is NULL) */
static void rproc_notify( struct x_held *held, void *ctx )
{
    struct x_rproc *rproc = ctx;

    if (rproc->ended || rproc->refreshing) return;
    if (held->peer && !(rproc->granted & PROCESS_QUERY_LIMITED_INFORMATION))
    {
        rproc->info.running = 0;  /* a wait-only handle: no exit code to ask for */
        rproc_set_ended( rproc );
        return;
    }
    if (!held->peer)
    {
        /* M6: the owner's server is gone (its epoch ended), so the process is too */
        if (rproc->info.running)
        {
            rproc->info.exit_code = X_OWNER_GONE_EXIT;
            rproc->info.end_time = current_time;
            rproc->info.running = 0;
        }
        rproc_set_ended( rproc );
        return;
    }
    {
        struct wex_x_info_req req = { ProcessBasicInformation, 0 };

        grab_object( rproc );
        rproc->refreshing = 1;
        if (x_call( held->peer, WEX_X_INFO, held->id, &req, sizeof(req), NULL, 0, NULL, 0, 0,
                    rproc_refresh_done, rproc ) != STATUS_PENDING)
            rproc_refresh_done( rproc, STATUS_CONNECTION_DISCONNECTED, NULL, NULL, 0 );
    }
}

static void pcall_end( struct x_pcall *call, unsigned int status )
{
    if (call->status != STATUS_PENDING) return;  /* ended by its deadline: a late reply changes nothing */
    if (call->timeout) remove_timeout_user( call->timeout );
    call->timeout = NULL;
    call->status = status;
    if (call->op == WEX_PCALL_LAUNCH) launch_caller_leave( call->caller->id );  /* B216 step 2, section 5 */
    signal_sync( call->sync );
}

static void pcall_deadline( void *private )
{
    struct x_pcall *call = private;

    call->timeout = NULL;
    fprintf( stderr, "x3: the %s of process %04x got no answer from its server in %u s\n",
             call->op == WEX_PCALL_READ ? "read" : call->op == WEX_PCALL_TOKEN ? "token" :
             call->op == WEX_PCALL_DUP ? "duplicate" : "open",
             call->rproc->info.pid, X_OPEN_DEADLINE );
    /* an open: the id counts as unreachable, as before X3; a read or a token: a time-out (an error status, unlike
     * STATUS_TIMEOUT, which counts as success) */
    pcall_end( call, call->op == WEX_PCALL_OPEN ? STATUS_INVALID_CID : STATUS_IO_TIMEOUT );
}

/* the open has its information (or needs none): the death notice is armed, and the caller can take the handle */
static void pcall_opened( struct x_pcall *call )
{
    struct x_rproc *rproc = call->rproc;

    if (!rproc->info.running) rproc_set_ended( rproc );
    else if (rproc->held->peer && (rproc->granted & SYNCHRONIZE))
        /* armed now, and at once if it ended meanwhile (level-triggered) */
        x_call( rproc->held->peer, WEX_X_SUBSCRIBE, rproc->held->id, NULL, 0, NULL, 0, NULL, 0, 0,
                x_ignore_reply, NULL );
    pcall_end( call, STATUS_SUCCESS );
}

/* a reply after the open's deadline: the owner's entry is released and the held one freed at once */
static void rproc_drop_held( struct x_rproc *rproc )
{
    if (!rproc->held) return;
    if (rproc->held->peer)
        x_call( rproc->held->peer, WEX_X_RELEASE, rproc->held->id, NULL, 0, NULL, 0, NULL, 0, 0,
                x_ignore_reply, NULL );
    x_held_free( rproc->held );
    rproc->held = NULL;
    fprintf( stderr, "x3: a late answer for process %04x: its reference released\n", rproc->info.pid );
}

static void pcall_info_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                             size_t body_size )
{
    struct x_pcall *call = ctx;

    if (call->status != STATUS_PENDING)
    {
        rproc_drop_held( call->rproc );
        release_object( call );
        return;
    }
    if (!status && !rproc_take_info( call->rproc, body, body_size )) status = STATUS_INVALID_PARAMETER;
    if (!status) pcall_opened( call );
    else pcall_end( call, status );
    release_object( call );
}

static void pcall_open_granted( struct x_pcall *call, unsigned long long ref, const struct wex_x_granted *grant );

static void pcall_open_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                             size_t body_size )
{
    struct x_pcall *call = ctx;
    struct x_rproc *rproc = call->rproc;
    struct wex_x_granted granted;

    if (!status && (body_size != sizeof(granted) || !reply->ref)) status = STATUS_INVALID_PARAMETER;
    if (call->status != STATUS_PENDING)
    {
        if (!status)
        {
            x_call( rproc->peer, WEX_X_RELEASE, reply->ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore_reply, NULL );
            fprintf( stderr, "x3: a late answer for process %04x: its reference released\n", rproc->info.pid );
        }
        release_object( call );
        return;
    }
    if (status)
    {
        pcall_end( call, status );
        release_object( call );
        return;
    }
    memcpy( &granted, body, sizeof(granted) );
    pcall_open_granted( call, reply->ref, &granted );
}

/* the owner's reference to the process (an OPEN's reply, or a LAUNCH's): held here, then its information */
static void pcall_open_granted( struct x_pcall *call, unsigned long long ref, const struct wex_x_granted *grant )
{
    struct x_rproc *rproc = call->rproc;
    struct wex_x_granted granted = *grant;
    struct wex_x_info_req req = { ProcessBasicInformation, 0 };
    unsigned int status;

    if (!(rproc->held = x_held_add( rproc->peer, ref, granted.access )))
    {
        x_call( rproc->peer, WEX_X_RELEASE, ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore_reply, NULL );
        pcall_end( call, STATUS_NO_MEMORY );
        release_object( call );
        return;
    }
    rproc->held->notify = rproc_notify;
    rproc->held->ctx = rproc;
    /* masks are information: the owner keeps them; here they bound the handles session 0 makes (rproc's sd). Rights
     * on the proxy's own descriptor are never given (B183: they could only change this object, not the process);
     * dropped, not refused, since programs open processes with PROCESS_ALL_ACCESS (unlike B164's pipe clients) */
    rproc->granted = granted.access & ~(WRITE_DAC | WRITE_OWNER | ACCESS_SYSTEM_SECURITY);
    if (granted.ready) rproc->info.running = 0;  /* it had ended already */
    /* without the limited query right the handle can only wait (and nothing is asked of the owner) */
    if (!(granted.access & PROCESS_QUERY_LIMITED_INFORMATION))
    {
        pcall_opened( call );
        release_object( call );
        return;
    }
    if ((status = x_call( rproc->peer, WEX_X_INFO, ref, &req, sizeof(req), NULL, 0, NULL, 0, 0,
                          pcall_info_done, call )) != STATUS_PENDING)
    {
        pcall_end( call, status );
        release_object( call );
    }
}

/* ---- B216 step 2: a process a service of session 0 starts in a linked session (docs/SESSION0_USER_LAUNCH.md) ----
 * new_process with session 0's token for a session's user (token_launch_session) comes here: the session's server
 * has its service manager start the process suspended, with the user's own token there (C3), and answers like an
 * OPEN of it; the caller gets a process stand-in (SYNCHRONIZE, PROCESS_QUERY_LIMITED_INFORMATION) and a thread
 * stand-in. The process runs when session 0 says so (WEX_LAUNCH_RESUME): at once, or at the caller's ResumeThread
 * when it asked for CREATE_SUSPENDED; it is ended there if every stand-in is closed before that (A1). */

#define X_LAUNCH_DEADLINE        45  /* the session's server gives its service manager 30 s (C2), then the start */
#define X_LAUNCH_MAX_PENDING     4   /* per calling process (section 5) */
#define X_LAUNCH_MAX_PER_MINUTE  30

/* the audit's Event Log side (section 7, the review's R4): each launch's outcome is queued here, and session 0's
 * EventLog service reads the records (get_session_launch_audit) and writes them to the System log under its own
 * source. The server cannot write the Event Log, and the caller (or the session's service manager) is not the one
 * to trust with writing its own audit. Reading never removes a record (the review's A2: a caller holds SeTcb too and
 * must not be able to take its own records away); each has a sequence number and the reader keeps its own cursor,
 * so a reader that fell behind sees the gap. A full ring drops its oldest record; this server's log keeps every line. */
#define LAUNCH_AUDIT_MAX     64
#define LAUNCH_AUDIT_CMDLINE 256  /* characters: command lines can carry secrets */

struct launch_audit
{
    unsigned int  seq;         /* from 1, in queueing order */
    unsigned int  caller_pid;
    unsigned int  session;
    unsigned int  status;      /* 0 started, else why not */
    data_size_t   sid_len;
    data_size_t   image_len;   /* bytes */
    data_size_t   cmdline_len; /* bytes */
    char          sid[SECURITY_MAX_SID_SIZE];
    WCHAR         image[MAX_PATH];
    WCHAR         cmdline[LAUNCH_AUDIT_CMDLINE];
};

static struct launch_audit *launch_audits[LAUNCH_AUDIT_MAX];
static unsigned int launch_audit_first, launch_audit_count, launch_audit_seq;

static struct launch_audit *launch_audit_new( struct token *token, unsigned int session, const WCHAR *image,
                                              data_size_t image_len, const WCHAR *cmdline, data_size_t cmdline_len )
{
    struct launch_audit *a = calloc( 1, sizeof(*a) );
    const struct sid *user = token_get_user_sid( token );

    if (!a) return NULL;
    a->caller_pid = current->process->id;
    a->session = session;
    if (user && sid_len( user ) <= sizeof(a->sid))
    {
        a->sid_len = sid_len( user );
        memcpy( a->sid, user, a->sid_len );
    }
    a->image_len = min( image_len / sizeof(WCHAR), ARRAY_SIZE(a->image) ) * sizeof(WCHAR);
    memcpy( a->image, image, a->image_len );
    a->cmdline_len = min( cmdline_len / sizeof(WCHAR), ARRAY_SIZE(a->cmdline) ) * sizeof(WCHAR);
    memcpy( a->cmdline, cmdline, a->cmdline_len );
    return a;
}

/* queue a launch's outcome for the Event Log (takes the record) */
static void launch_audit_queue( struct launch_audit *a, unsigned int status )
{
    if (!a) return;
    a->status = status;
    a->seq = ++launch_audit_seq;
    if (launch_audit_count == LAUNCH_AUDIT_MAX)
    {
        free( launch_audits[launch_audit_first] );
        launch_audit_first = (launch_audit_first + 1) % LAUNCH_AUDIT_MAX;
        launch_audit_count--;
    }
    launch_audits[(launch_audit_first + launch_audit_count++) % LAUNCH_AUDIT_MAX] = a;
}

struct x_launch
{
    unsigned int   session;  /* the session's server is looked up at each use (its peer may have changed) */
    unsigned int   pid;      /* 0 before the session's reply */
    unsigned int   holders;  /* the process stand-in and the thread stand-in */
    int            resumed;
    struct launch_audit *audit;  /* until the session's answer */
    /* B284 (R2, C2): B216's record is the lookup table of the reverse pipe lookup. Once the session answered, the
     * launch answers it for its launcher (newest launch wins) until the launcher ends, the session's link is gone or
     * the launch ended before it ran; it outlives its stand-ins for that, without counting as a holder (A1) */
    unsigned int   launcher;
    int            recorded;
    int            released;  /* no holder is left: freed when the record goes */
    struct list    record_entry;
};

static struct list launch_records = LIST_INIT( launch_records );

static void launch_unrecord( struct x_launch *launch )
{
    if (!launch->recorded) return;
    list_remove( &launch->record_entry );
    launch->recorded = 0;
    if (launch->released) free( launch );
}

static void launch_record( struct x_launch *launch, unsigned int launcher )
{
    struct x_launch *old, *next;

    LIST_FOR_EACH_ENTRY_SAFE( old, next, &launch_records, struct x_launch, record_entry )
        if (old->launcher == launcher) launch_unrecord( old );
    launch->launcher = launcher;
    launch->recorded = 1;
    list_add_tail( &launch_records, &launch->record_entry );
}

static void launch_records_ended( unsigned int launcher )
{
    struct x_launch *launch, *next;

    LIST_FOR_EACH_ENTRY_SAFE( launch, next, &launch_records, struct x_launch, record_entry )
        if (launch->launcher == launcher) launch_unrecord( launch );
}

/* B284 (R2 step 1): the session the process LAUNCHER launched into last, while that session is linked; 0: none */
unsigned int x_launch_session_of( unsigned int launcher )
{
    struct x_launch *launch, *next;

    LIST_FOR_EACH_ENTRY_SAFE( launch, next, &launch_records, struct x_launch, record_entry )
    {
        if (!x_peer_of_session( launch->session ))  /* the session logged off */
        {
            launch_unrecord( launch );
            continue;
        }
        if (launch->launcher == launcher) return launch->session;
    }
    return 0;
}

static void launch_ctl( struct x_launch *launch, unsigned int op )
{
    struct wex_x_launch_ctl ctl = { op, launch->pid };
    struct x_peer *peer;

    if (!launch->pid || !(peer = x_peer_of_session( launch->session ))) return;
    x_call( peer, WEX_X_LAUNCH_CTL, 0, &ctl, sizeof(ctl), NULL, 0, NULL, 0, 0, x_ignore_reply, NULL );
}

static void launch_resume( struct x_launch *launch )
{
    if (launch->resumed) return;
    launch->resumed = 1;
    launch_ctl( launch, WEX_LAUNCH_RESUME );
}

static void launch_release( struct x_launch *launch )
{
    if (--launch->holders) return;
    if (!launch->resumed && launch->pid)
    {
        fprintf( stderr, "session0: launch %04x in session %u closed before it ran: ended there (A1)\n",
                 launch->pid, launch->session );
        launch_ctl( launch, WEX_LAUNCH_END );
        launch_unrecord( launch );  /* B284: it never ran, so it serves nothing there */
    }
    /* never answered (session 0's link went, or it was past its deadline): refused, as far as the audit knows */
    launch_audit_queue( launch->audit, STATUS_TIMEOUT );
    launch->audit = NULL;
    if (launch->recorded)  /* B284: the record keeps it until the launcher ends or launches again */
    {
        launch->released = 1;
        return;
    }
    free( launch );
}

/* section 5: per calling process at most X_LAUNCH_MAX_PENDING launches in flight and X_LAUNCH_MAX_PER_MINUTE a
 * minute; logged once at half and at the limit */
static struct launch_caller
{
    process_id_t  pid;
    unsigned int  pending;
    timeout_t     minute;
    unsigned int  count;
    unsigned int  noted;
} launch_callers[64];

static int launch_caller_enter( process_id_t pid )
{
    struct launch_caller *c = NULL, *oldest = NULL;
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(launch_callers); i++)
    {
        if (launch_callers[i].pid == pid) { c = &launch_callers[i]; break; }
        /* N5: only a slot with nothing pending may be reused (its count would be lost) */
        if (!launch_callers[i].pending && (!oldest || launch_callers[i].minute < oldest->minute))
            oldest = &launch_callers[i];
    }
    if (!c)
    {
        if (!oldest)
        {
            fprintf( stderr, "session0: launch refused for process %04x: %u callers have launches pending\n", pid,
                     (unsigned int)ARRAY_SIZE(launch_callers) );
            return 0;
        }
        c = oldest;
        memset( c, 0, sizeof(*c) );
        c->pid = pid;
    }
    if (current_time - c->minute > 60 * TICKS_PER_SEC)
    {
        c->minute = current_time;
        c->count = 0;
        c->noted = 0;
    }
    if (c->pending >= X_LAUNCH_MAX_PENDING || c->count >= X_LAUNCH_MAX_PER_MINUTE)
    {
        if (!(c->noted & 2))
            fprintf( stderr, "session0: process %04x reached the launch limit (%u pending, %u this minute)\n",
                     pid, c->pending, c->count );
        c->noted |= 2;
        return 0;
    }
    c->pending++;
    c->count++;
    if (!(c->noted & 1) && (c->pending >= X_LAUNCH_MAX_PENDING / 2 || c->count >= X_LAUNCH_MAX_PER_MINUTE / 2))
    {
        fprintf( stderr, "session0: process %04x is at half its launch limit (%u pending, %u this minute)\n",
                 pid, c->pending, c->count );
        c->noted |= 1;
    }
    return 1;
}

static void launch_caller_leave( process_id_t pid )
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(launch_callers); i++)
        if (launch_callers[i].pid == pid && launch_callers[i].pending) { launch_callers[i].pending--; return; }
}

/* the thread stand-in: waits as the process does (its first thread); ResumeThread, with THREAD_SUSPEND_RESUME (only
 * for a caller that asked for CREATE_SUSPENDED), sends the one WEX_LAUNCH_RESUME */
struct x_rthread
{
    struct object     obj;
    struct object    *sync;
    struct x_launch  *launch;
    unsigned int      tid;
};

static const WCHAR rthread_type_name[] = {'T','h','r','e','a','d'};

static struct type_descr rthread_type =
{
    { rthread_type_name, sizeof(rthread_type_name) },
    THREAD_ALL_ACCESS,
    {
        STANDARD_RIGHTS_READ | THREAD_QUERY_INFORMATION | THREAD_GET_CONTEXT,
        STANDARD_RIGHTS_WRITE | THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION
        | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_TERMINATE | 0x04,
        STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE | THREAD_QUERY_LIMITED_INFORMATION | THREAD_RESUME,
        THREAD_ALL_ACCESS
    },
};

static void rthread_dump( struct object *obj, int verbose )
{
    struct x_rthread *rt = (struct x_rthread *)obj;
    fprintf( stderr, "Remote thread tid=%04x\n", rt->tid );
}

static struct object *rthread_get_sync( struct object *obj )
{
    struct x_rthread *rt = (struct x_rthread *)obj;
    return grab_object( rt->sync );
}

static void rthread_destroy( struct object *obj )
{
    struct x_rthread *rt = (struct x_rthread *)obj;

    if (rt->sync) release_object( rt->sync );
    if (rt->launch) launch_release( rt->launch );
}

static const struct object_ops rthread_ops =
{
    .size     = sizeof(struct x_rthread),
    .type     = &rthread_type,
    .dump     = rthread_dump,
    .get_sync = rthread_get_sync,
    .set_sd   = proxy_set_sd,
    .destroy  = rthread_destroy,
};

/* the session's reply: a reference to the process (as an OPEN's), its ids */
static void pcall_launch_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                               size_t body_size )
{
    struct x_pcall *call = ctx;
    struct x_rproc *rproc = call->rproc;
    struct wex_x_granted granted;
    struct wex_x_launch_reply lr;

    if (!status && (body_size != sizeof(granted) + sizeof(lr) || !reply->ref)) status = STATUS_INVALID_PARAMETER;
    if (!status)
    {
        memcpy( &granted, body, sizeof(granted) );
        memcpy( &lr, (const char *)body + sizeof(granted), sizeof(lr) );
        if (!lr.pid || !lr.tid) status = STATUS_INVALID_PARAMETER;
    }
    if (!status)
    {
        rproc->info.pid = lr.pid;
        rproc->launch->pid = lr.pid;
        call->tid = lr.tid;
    }
    /* the session's answer is the launch's outcome for the audit (a start past the deadline is released at once) */
    launch_audit_queue( rproc->launch->audit, (call->status != STATUS_PENDING && !status) ? STATUS_TIMEOUT : status );
    rproc->launch->audit = NULL;
    if (call->status != STATUS_PENDING)
    {
        /* past its deadline: nobody takes it, so it never runs (the call's stand-in goes, and with it the launch) */
        if (!status)
            x_call( rproc->peer, WEX_X_RELEASE, reply->ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore_reply, NULL );
        release_object( call );
        return;
    }
    if (status)
    {
        fprintf( stderr, "session0: launch into session %u failed (%08x)\n", x_peer_session( rproc->peer ), status );
        pcall_end( call, status );
        release_object( call );
        return;
    }
    fprintf( stderr, "session0: launch into session %u started: pid %04x tid %04x\n", x_peer_session( rproc->peer ),
             lr.pid, lr.tid );
    launch_record( rproc->launch, call->caller->id );  /* B284 (R2): the launcher looks in this session */
    /* the rights are capped here too, whatever the session's server answered (section 6) */
    granted.access &= SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION;
    pcall_open_granted( call, reply->ref, &granted );
}

/* the image's path relative to nothing: WCHARs in the startup data, for the audit line (shortened) */
static void launch_audit_str( char *out, size_t out_size, const WCHAR *str, data_size_t len )
{
    size_t i, n = min( len / sizeof(WCHAR), out_size - 1 );

    for (i = 0; i < n; i++) out[i] = (str[i] >= 0x20 && str[i] < 0x7f) ? (char)str[i] : '?';
    out[n] = 0;
}

/* new_process in session 0 with a token bound to a session's user (token_launch_session): 1 when handled,
 * STATUS_PENDING with the launch in *handle (ntdll waits, then x_launch_result), or the error set */
int x_launch_start( struct token *token, unsigned int session, const struct startup_info_data *data,
                    unsigned int flags, file_pos_t file_id, file_pos_t file_size, file_pos_t file_dev,
                    obj_handle_t *handle )
{
    struct token *caller = current->process->token;
    const char *strings = (const char *)(data + 1);
    char image_a[260], cmdline_a[257];
    struct wex_x_launch_req lreq;
    struct x_launch *launch;
    struct x_rproc *rproc;
    struct x_pcall *call;
    struct x_peer *peer;
    struct launch_audit *audit;
    unsigned int status;
    data_size_t desc_size;
    char *extra;
    size_t extra_size;
    void *desc;

    if (!session0_server) return 0;
    launch_audit_str( image_a, sizeof(image_a), (const WCHAR *)strings, data->imagepath_len );
    launch_audit_str( cmdline_a, sizeof(cmdline_a),
                      (const WCHAR *)(strings + data->imagepath_len + data->curdir_len + data->dllpath_len),
                      data->cmdline_len );
    audit = launch_audit_new( token, session, (const WCHAR *)strings, data->imagepath_len,
                              (const WCHAR *)(strings + data->imagepath_len + data->curdir_len + data->dllpath_len),
                              data->cmdline_len );
    /* C4: held, enabled or not (closest black-box behaviour, not measured); only on this path */
    if (!token_holds_privilege( caller, SeTcbPrivilege ) ||
        !token_holds_privilege( caller, SeAssignPrimaryTokenPrivilege ))
    {
        fprintf( stderr, "session0: launch refused for process %04x (privilege): %s\n", current->process->id, image_a );
        launch_audit_queue( audit, STATUS_PRIVILEGE_NOT_HELD );
        set_error( STATUS_PRIVILEGE_NOT_HELD );
        return 1;
    }
    if (!(peer = x_peer_of_session( session )))
    {
        launch_audit_queue( audit, STATUS_NO_TOKEN );
        set_error( STATUS_NO_TOKEN );  /* the session has no link any more */
        return 1;
    }
    if (!(desc = x_describe_caller( current, &desc_size, &status )))
    {
        launch_audit_queue( audit, status );
        set_error( status );
        return 1;
    }
    memset( &lreq, 0, sizeof(lreq) );
    lreq.flags = flags & (WEX_LAUNCH_SUSPENDED | WEX_LAUNCH_NO_WINDOW);
    lreq.show = data->show;
    lreq.show_set = !!(data->flags & 1 /* STARTF_USESHOWWINDOW */);
    lreq.caller_pid = current->process->id;
    lreq.file_id = file_id;
    lreq.file_size = file_size;
    lreq.file_dev = file_dev;
    lreq.image_len = data->imagepath_len;
    lreq.cmdline_len = data->cmdline_len;
    lreq.cwd_len = data->curdir_len;
    extra_size = (size_t)data->imagepath_len + data->cmdline_len + data->curdir_len;
    if (!(extra = malloc( extra_size ? extra_size : 1 )))
    {
        launch_audit_queue( audit, STATUS_NO_MEMORY );
        free( desc );
        return 1;
    }
    memcpy( extra, strings, data->imagepath_len );
    memcpy( extra + data->imagepath_len, strings + data->imagepath_len + data->curdir_len + data->dllpath_len,
            data->cmdline_len );
    memcpy( extra + data->imagepath_len + data->cmdline_len, strings + data->imagepath_len, data->curdir_len );

    rproc = NULL;
    call = NULL;
    if (!(launch = calloc( 1, sizeof(*launch) )) || !(rproc = alloc_object( &rproc_ops )))
    {
        free( launch );
        launch_audit_queue( audit, STATUS_NO_MEMORY );
        goto fail;
    }
    launch->session = session;
    launch->audit = audit;  /* from here the launch owns it: its outcome or its release queues it */
    launch->holders = 1;  /* the process stand-in */
    rproc->sync = NULL;
    rproc->held = NULL;
    rproc->peer = peer;
    memset( &rproc->info, 0, sizeof(rproc->info) );
    rproc->info.running = 1;
    rproc->image = NULL;
    rproc->granted = 0;
    rproc->ended = 0;
    rproc->refreshing = 0;
    rproc->launch = launch;
    if (!(call = alloc_object( &pcall_ops ))) goto fail;
    call->rproc = rproc;
    rproc = NULL;
    call->timeout = NULL;
    call->caller = (struct process *)grab_object( current->process );
    call->status = STATUS_PENDING;
    call->access = SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION;
    call->attributes = 0;
    call->op = WEX_PCALL_LAUNCH;
    call->data = NULL;
    call->data_size = 0;
    call->token = NULL;
    call->token_access = 0;
    call->dup = NULL;
    call->dup_access = 0;
    call->tid = 0;
    call->launch_flags = lreq.flags;
    call->sync = NULL;
    if (!(call->rproc->sync = create_internal_sync( 1, 0 )) || !(call->sync = create_internal_sync( 1, 0 ))) goto fail;
    if (!launch_caller_enter( current->process->id ))
    {
        launch_audit_queue( launch->audit, STATUS_INSUFFICIENT_RESOURCES );
        launch->audit = NULL;
        set_error( STATUS_INSUFFICIENT_RESOURCES );  /* 1450 */
        goto fail;
    }
    grab_object( call );  /* for the call in flight */
    status = x_call( peer, WEX_X_LAUNCH, 0, &lreq, sizeof(lreq), desc, desc_size, extra, extra_size, 0,
                     pcall_launch_done, call );
    free( desc );
    free( extra );
    desc = extra = NULL;
    if (status != STATUS_PENDING)
    {
        launch_audit_queue( launch->audit, status );
        launch->audit = NULL;
        launch_caller_leave( current->process->id );
        release_object( call );  /* the call's reference */
        release_object( call );
        set_error( status );
        return 1;
    }
    /* the audit (section 7): the journal gets it through this server's log; the Event Log entry from the queue above,
     * once the session answers */
    fprintf( stderr, "session0: launch by process %04x into session %u: %s [%s]%s\n", current->process->id, session,
             image_a, cmdline_a, (lreq.flags & WEX_LAUNCH_SUSPENDED) ? " (suspended)" : "" );
    call->timeout = add_timeout_user( -(timeout_t)X_LAUNCH_DEADLINE * TICKS_PER_SEC, pcall_deadline, call );
    if ((*handle = alloc_handle_no_access_check( current->process, call, SYNCHRONIZE, 0 )))
        set_error( STATUS_PENDING );
    release_object( call );
    return 1;

fail:
    if (rproc) release_object( rproc );
    if (call) release_object( call );
    free( desc );
    free( extra );
    return 1;
}

/* resume_thread on a handle: 1 when it is a thread stand-in (the one WEX_LAUNCH_RESUME sent, *prev the suspend count
 * before: 1 the first time, then 0), or the error set; 0 when it is something else */
int x_remote_thread_resume( obj_handle_t handle, unsigned int *prev )
{
    struct object *obj;
    struct x_rthread *rt;

    if (!session0_server) return 0;
    if (!(obj = get_handle_obj( current->process, handle, 0, NULL )))
    {
        clear_error();
        return 0;
    }
    if (obj->ops != &rthread_ops)
    {
        release_object( obj );
        return 0;
    }
    release_object( obj );
    if (!(rt = (struct x_rthread *)get_handle_obj( current->process, handle, THREAD_SUSPEND_RESUME, &rthread_ops )))
        return 1;
    /* the one RESUME: kernelbase's own NtResumeThread for a caller without CREATE_SUSPENDED, else the caller's
     * ResumeThread; any further one is refused (the reviewer: the stand-in carries exactly one resume) */
    if (rt->launch->resumed) set_error( STATUS_ACCESS_DENIED );
    else
    {
        *prev = 1;
        launch_resume( rt->launch );
    }
    release_object( rt );
    return 1;
}

/* is the handle a stand-in of this file (a process or a thread of another server)? (assign_job and other
 * operations a stand-in does not carry give STATUS_ACCESS_DENIED) */
int x_is_remote_handle( obj_handle_t handle )
{
    struct object *obj;
    int ret;

    if (!session0_server) return 0;
    if (!(obj = get_handle_obj( current->process, handle, 0, NULL )))
    {
        clear_error();
        return 0;
    }
    ret = obj->ops == &rthread_ops || obj->ops == &rproc_ops;
    release_object( obj );
    return ret;
}

/* exactly the granted rights, for everyone and for OWNER RIGHTS (B183's proxy descriptor): a handle made later
 * (DuplicateHandle) can be narrower, never wider (a new open is the way to more rights), and no owner (a session's
 * system role is SYSTEM here) gets the implicit WRITE_DAC; set_sd is refused (proxy_set_sd) */
static int rproc_set_sd( struct x_rproc *rproc, unsigned int granted )
{
    struct security_descriptor *sd = make_proxy_sd( granted );

    if (!sd) return 0;
    rproc->obj.sd = sd;
    return 1;
}

/* open_process in session 0: an id in a block another live server leased is that server's process. 0 when it is
 * not (the local path goes on); 1 when handled: STATUS_PENDING with the call in *handle (ntdll waits on it and takes
 * the result with x_process_result), or the error set */
int x_open_remote_process( process_id_t pid, unsigned int access, unsigned int attributes, obj_handle_t *handle )
{
    struct wex_x_open open;
    struct x_pcall *call;
    struct x_rproc *rproc;
    struct x_peer *peer;
    unsigned long long start;
    unsigned int server_pid, status;
    data_size_t desc_size;
    void *desc;

    if (!session0_server || !session0_id_owner( pid, &server_pid, &start )) return 0;
    if (!(peer = x_peer_of_server( server_pid, start )))
    {
        set_error( STATUS_INVALID_CID );  /* no link to its server: as before X3, it is not found */
        return 1;
    }
    if (!(desc = x_describe_caller( current, &desc_size, &status )))
    {
        set_error( status );
        return 1;
    }
    if (!(rproc = alloc_object( &rproc_ops )))
    {
        free( desc );
        return 1;
    }
    rproc->sync = NULL;
    rproc->held = NULL;
    rproc->peer = peer;
    memset( &rproc->info, 0, sizeof(rproc->info) );
    rproc->info.pid = pid;
    rproc->info.running = 1;
    rproc->image = NULL;
    rproc->granted = 0;
    rproc->ended = 0;
    rproc->refreshing = 0;
    rproc->launch = NULL;
    if (!(call = alloc_object( &pcall_ops )))
    {
        release_object( rproc );
        free( desc );
        return 1;
    }
    call->rproc = rproc;
    call->timeout = NULL;
    call->caller = (struct process *)grab_object( current->process );
    call->status = STATUS_PENDING;
    call->access = access;
    call->attributes = attributes;
    call->op = WEX_PCALL_OPEN;
    call->data = NULL;
    call->data_size = 0;
    call->token = NULL;
    call->token_access = 0;
    call->dup = NULL;
    call->dup_access = 0;
    call->tid = 0;
    call->launch_flags = 0;
    if (!(rproc->sync = create_internal_sync( 1, 0 )) || !(call->sync = create_internal_sync( 1, 0 )))
    {
        release_object( call );
        free( desc );
        return 1;
    }
    open.kind = WEX_X_KIND_PROCESS;
    open.access = access;
    open.name_size = sizeof(pid);
    open.reserved = 0;
    grab_object( call );  /* for the call in flight */
    status = x_call( peer, WEX_X_OPEN, 0, &open, sizeof(open), desc, desc_size, &pid, sizeof(pid), 0,
                     pcall_open_done, call );
    free( desc );
    if (status != STATUS_PENDING)
    {
        release_object( call );  /* the call's reference */
        release_object( call );
        set_error( status );
        return 1;
    }
    call->timeout = add_timeout_user( -(timeout_t)X_OPEN_DEADLINE * TICKS_PER_SEC, pcall_deadline, call );
    if ((*handle = alloc_handle_no_access_check( current->process, call, SYNCHRONIZE, 0 )))
        set_error( STATUS_PENDING );
    release_object( call );
    return 1;
}

/* get_process_info, get_process_image_name and the others: a handle to a remote process. NULL with *remote 0 when
 * the handle is something else (the local path goes on, nothing set); NULL with *remote 1 and the error set (the
 * access check); else the object (a reference) */
struct x_rproc *x_remote_process_from_handle( obj_handle_t handle, unsigned int access, int *remote )
{
    struct object *obj;

    *remote = 0;
    if (!session0_server) return NULL;
    if (!(obj = get_handle_obj( current->process, handle, 0, NULL )))
    {
        clear_error();
        return NULL;
    }
    *remote = obj->ops == &rproc_ops;
    release_object( obj );
    if (!*remote) return NULL;
    return (struct x_rproc *)get_handle_obj( current->process, handle, access, &rproc_ops );
}

/* (the error set before is kept) A remote process handle met by a request that X3 does not serve: a FIXME once
 * per request, so a lab run shows what a program in session 0 asks of a session's process (the owner's own FIXME
 * per information class stays as a guard) */
/* B216 step 2: is the handle a launch's process stand-in? (its other operations give 5, section 6) */
int x_is_launch_process_handle( obj_handle_t handle )
{
    unsigned int error = get_error();
    struct x_rproc *rproc;
    int remote, launch = 0;

    if ((rproc = x_remote_process_from_handle( handle, 0, &remote )))
    {
        launch = rproc->launch != NULL;
        release_object( rproc );
    }
    set_error( error );
    return launch;
}

int x_is_remote_process_handle( obj_handle_t handle )
{
    static unsigned char warned[(REQ_NB_REQUESTS + 7) / 8];
    unsigned int error = get_error(), req;
    struct x_rproc *rproc;
    int remote;

    if ((rproc = x_remote_process_from_handle( handle, 0, &remote ))) release_object( rproc );
    set_error( error );
    /* (a read and the token are served by x_process_call, ntdll's next step after this answer: no FIXME for them) */
    if (remote && current && (req = current->req.request_header.req) < REQ_NB_REQUESTS &&
        req != REQ_read_process_memory && req != REQ_open_token && !(warned[req / 8] & (1 << (req % 8))))
    {
        warned[req / 8] |= 1 << (req % 8);
        fprintf( stderr, "x3: FIXME: request %u on a session's process is not supported in session 0\n", req );
    }
    return remote;
}

void x_remote_process_info( struct x_rproc *rproc, struct get_process_info_reply *reply )
{
    reply->pid           = rproc->info.pid;
    reply->ppid          = rproc->info.ppid;
    reply->exit_code     = rproc->info.exit_code;  /* the owner's: STILL_ACTIVE while it runs */
    reply->priority      = rproc->info.priority;
    reply->base_priority = rproc->info.base_priority;
    reply->disable_boost = rproc->info.disable_boost;
    reply->affinity      = rproc->info.affinity;
    reply->peb           = rproc->info.peb;
    reply->start_time    = rproc->info.start_time;
    reply->end_time      = rproc->info.end_time;
    reply->session_id    = rproc->info.session_id;
    reply->machine       = rproc->info.machine;
    /* the image information (ProcessImageInformation) is not among the classes served */
    if (get_reply_max_size()) set_error( STATUS_NOT_SUPPORTED );
}

/* the image name, as get_process_image_name gives it; NULL with the error set */
const WCHAR *x_remote_process_image( struct x_rproc *rproc, data_size_t *len )
{
    if (!rproc->image)
    {
        set_error( STATUS_INVALID_HANDLE );
        return NULL;
    }
    *len = rproc->info.image_len;
    return rproc->image;
}

void x_process_init(void)
{
    x_register_kind( &process_kind );
}

/* X4: a read's reply, the bytes asked for exactly */
static void pcall_read_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                             size_t body_size )
{
    struct x_pcall *call = ctx;

    if (call->status == STATUS_PENDING)  /* not after its deadline: then nothing is kept */
    {
        if (!status && (body_size != call->data_size || !(call->data = memdup( body, body_size ))))
            status = body_size != call->data_size ? STATUS_INVALID_PARAMETER : STATUS_NO_MEMORY;
        pcall_end( call, status );
    }
    release_object( call );
}

/* X4: the token's description becomes a token here only through link_bound_token: bound to the link's account and
 * session, as every description in an X frame is (X0's condition 1) */
static void pcall_token_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                              size_t body_size )
{
    struct x_pcall *call = ctx;
    struct x_peer *peer = call->rproc->held ? call->rproc->held->peer : NULL;
    struct wex_x_token_reply tr;

    if (call->status == STATUS_PENDING)
    {
        if (!status && (body_size <= sizeof(tr) || !peer)) status = peer ? STATUS_INVALID_PARAMETER
                                                                         : STATUS_CONNECTION_DISCONNECTED;
        if (!status)
        {
            memcpy( &tr, body, sizeof(tr) );
            if ((call->token = link_bound_token( x_peer_uid( peer ), x_peer_session( peer ),
                                                 (const char *)body + sizeof(tr), body_size - sizeof(tr), &status )))
            {
                /* the owner's mask is information: never more than was asked for (unless MAXIMUM_ALLOWED) */
                unsigned int asked = map_obj_access( (struct object *)call->token, call->access );

                call->token_access = (call->access & MAXIMUM_ALLOWED) ? tr.granted : tr.granted & asked;
            }
        }
        pcall_end( call, status );
    }
    release_object( call );
}

/* BWO-12: the owner's answer to a duplicate: for a disk file, a file object over the descriptor it sent. The owner is
 * a user's server: what it sends is checked here too (a regular file, opened for no more than the rights given), and
 * the handle's rights are the owner's, never more than were asked for (all the type's with MAXIMUM_ALLOWED, BWO-13) */
static void pcall_dup_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                            size_t body_size )
{
    struct x_pcall *call = ctx;
    struct wex_x_dup_reply dr;
    struct stat st;
    struct file *file;
    struct x_held *held;
    struct object *rs;
    int fd = x_reply_take_fd(), mode;
    unsigned int access, writes = FILE_WRITE_DATA | FILE_APPEND_DATA;
    struct x_peer *peer = call->rproc->held ? call->rproc->held->peer : NULL;
    int event = !status && body_size == sizeof(dr) && ((const struct wex_x_dup_reply *)body)->type == WEX_X_DUP_EVENT;
    unsigned long long event_ref = event && reply ? reply->ref : 0;

    if (event && call->status == STATUS_PENDING)
    {
        /* an event: the reply's header names the owner's new reference; no descriptor. The rights are the owner's,
         * never more than were asked for, and only an event's */
        memcpy( &dr, body, sizeof(dr) );
        access = dr.granted & EVENT_ALL_ACCESS;
        if (!(call->data_size & DUPLICATE_SAME_ACCESS) && !(call->access & MAXIMUM_ALLOWED))
            access &= map_access( call->access, &event_type.mapping );
        if (fd != -1 || !event_ref || !peer || event_ref == call->rproc->held->id) status = STATUS_INVALID_PARAMETER;
        else if (!(held = x_held_add( peer, event_ref, access ))) status = STATUS_NO_MEMORY;
        else if (!(rs = x_rsync_from_dup( held )))
        {
            x_held_free( held );
            status = STATUS_NO_MEMORY;
        }
        else
        {
            event_ref = 0;  /* the stand-in holds it (its end releases it) */
            call->dup = rs;
            call->dup_access = access;
        }
        pcall_end( call, status );
    }
    else if (event)
        ;  /* too late (the deadline): the reference is given back below */
    else if (call->status == STATUS_PENDING)
    {
        if (!status && (body_size != sizeof(dr) || fd == -1)) status = STATUS_INVALID_PARAMETER;
        if (!status)
        {
            memcpy( &dr, body, sizeof(dr) );
            access = dr.granted & FILE_ALL_ACCESS;
            if (!(call->data_size & DUPLICATE_SAME_ACCESS) && !(call->access & MAXIMUM_ALLOWED))
                access &= map_access( call->access, &file_type.mapping );
            mode = fcntl( fd, F_GETFL );
            if (dr.type != WEX_X_DUP_FILE || fstat( fd, &st ) == -1 || !S_ISREG( st.st_mode ) || mode == -1)
                status = STATUS_INVALID_PARAMETER;
            else if ((mode & O_ACCMODE) != O_RDONLY && !(access & writes))
                status = STATUS_INVALID_PARAMETER;  /* a descriptor that writes for a handle that may not */
            else if ((file = create_file_for_fd( fd, access, dr.sharing )))
            {
                fd = -1;  /* taken */
                call->dup = (struct object *)file;  /* (struct file is opaque here; obj comes first) */
                call->dup_access = access;
            }
            else
            {
                fd = -1;  /* closed by create_file_for_fd */
                status = get_error();
                clear_error();
                if (!status) status = STATUS_NO_MEMORY;
            }
        }
        pcall_end( call, status );
    }
    if (event_ref && peer && (!call->rproc->held || event_ref != call->rproc->held->id))
        x_call( peer, WEX_X_RELEASE, event_ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore_reply, NULL );
    if (fd != -1) close( fd );
    release_object( call );
}

/* X4: a read of a remote process's memory or its token: answers the call (a handle, signaled when it has ended), as
 * open_process's remote branch does; ntdll uses it when the ordinary request gives STATUS_NOT_SUPPORTED */
DECL_HANDLER(x_process_call)
{
    struct x_pcall *call;
    struct x_rproc *rproc;
    struct wex_x_read_req rd;
    struct wex_x_token_req tk;
    unsigned int needed, status;
    int remote;

    switch (req->op)
    {
    case WEX_PCALL_READ:  needed = PROCESS_VM_READ; break;
    case WEX_PCALL_TOKEN: needed = PROCESS_QUERY_LIMITED_INFORMATION; break;
    case WEX_PCALL_DUP:   needed = PROCESS_DUP_HANDLE; break;
    default: set_error( STATUS_INVALID_PARAMETER ); return;
    }
    if (!(rproc = x_remote_process_from_handle( req->handle, needed, &remote )))
    {
        if (!remote) set_error( STATUS_NOT_SUPPORTED );  /* not a remote process: the ordinary request's answer */
        return;
    }
    if (req->op == WEX_PCALL_READ && (!req->size || req->size > WEX_X_MAX_READ))
    {
        release_object( rproc );
        set_error( STATUS_INVALID_PARAMETER );
        return;
    }
    /* BWO-12: into the caller only (ntdll sends nothing else), never closing the source (a write in another server's
     * process that is not modelled), and never a pseudo-handle of the owner's process */
    if (req->op == WEX_PCALL_DUP && ((req->size & ~DUPLICATE_SAME_ACCESS) || !req->addr || req->addr >= 0xfffffff0))
    {
        release_object( rproc );
        set_error( (req->size & ~DUPLICATE_SAME_ACCESS) ? STATUS_NOT_SUPPORTED : STATUS_INVALID_HANDLE );
        return;
    }
    if (!rproc->held || !rproc->held->peer)
    {
        release_object( rproc );
        set_error( STATUS_PROCESS_IS_TERMINATING );  /* its owner is gone */
        return;
    }
    if (!(call = alloc_object( &pcall_ops )))
    {
        release_object( rproc );
        return;
    }
    call->rproc = rproc;
    call->timeout = NULL;
    call->caller = (struct process *)grab_object( current->process );
    call->status = STATUS_PENDING;
    call->access = req->access;
    call->attributes = req->attributes;
    call->op = req->op;
    call->data = NULL;
    call->data_size = req->size;
    call->token = NULL;
    call->token_access = 0;
    call->dup = NULL;
    call->dup_access = 0;
    call->tid = 0;
    call->launch_flags = 0;
    if (!(call->sync = create_internal_sync( 1, 0 )))
    {
        release_object( call );
        return;
    }
    grab_object( call );  /* for the call in flight */
    if (req->op == WEX_PCALL_DUP)
    {
        struct wex_x_dup_req dup;
        data_size_t caller_size = 0, dest_size = 0;
        void *desc = NULL, *dest = NULL, *both = NULL;

        dup.handle = req->addr;
        dup.access = req->access;
        dup.options = req->size;
        dup.reserved = 0;
        status = STATUS_SUCCESS;
        /* BWO-13: an explicit access may ask for more than the source holds; the owner checks it against the object's
         * descriptor for the caller (its thread's token if impersonating) and the destination (this process), as
         * duplicate_handle does, so both are described (the destination only when it differs) */
        if (!(req->size & DUPLICATE_SAME_ACCESS))
        {
            if (!(desc = x_describe_caller( current, &caller_size, &status ))) ;
            else if (current->token && !(dest = x_describe_token( current->process->token, &dest_size, &status ))) ;
            else if (!(both = malloc( caller_size + dest_size ))) status = STATUS_NO_MEMORY;
            else
            {
                memcpy( both, desc, caller_size );
                if (dest_size) memcpy( (char *)both + caller_size, dest, dest_size );
            }
        }
        dup.caller_size = caller_size;
        if (!status)
            status = x_call_fd( rproc->held->peer, WEX_X_DUP, rproc->held->id, &dup, sizeof(dup), both,
                                both ? caller_size + dest_size : 0, NULL, 0, pcall_dup_done, call );
        free( both );
        free( dest );
        free( desc );
    }
    else if (req->op == WEX_PCALL_READ)
    {
        rd.addr = req->addr;
        rd.size = req->size;
        rd.reserved = 0;
        status = x_call( rproc->held->peer, WEX_X_READ, rproc->held->id, &rd, sizeof(rd), NULL, 0, NULL, 0, 0,
                         pcall_read_done, call );
    }
    else
    {
        /* the caller of OpenProcessToken (its thread's token if impersonating), described: the owner checks the
         * token's descriptor for it, as Windows does, not for whoever opened the process */
        data_size_t desc_size;
        void *desc;

        if (!(desc = x_describe_caller( current, &desc_size, &status )))
        {
            release_object( call );
            release_object( call );
            set_error( status );
            return;
        }
        tk.access = req->access;
        tk.reserved = 0;
        status = x_call( rproc->held->peer, WEX_X_TOKEN, rproc->held->id, &tk, sizeof(tk), desc, desc_size, NULL, 0, 0,
                         pcall_token_done, call );
        free( desc );
    }
    if (status != STATUS_PENDING)
    {
        release_object( call );
        release_object( call );
        set_error( status );
        return;
    }
    call->timeout = add_timeout_user( -(timeout_t)X_OPEN_DEADLINE * TICKS_PER_SEC, pcall_deadline, call );
    reply->call = alloc_handle_no_access_check( current->process, call, SYNCHRONIZE, 0 );
    release_object( call );
}

/* the result of a remote call that has ended (STATUS_PENDING while it has not): the open's handle (X3), the read's
 * bytes or the token's handle (X4) */
DECL_HANDLER(x_process_result)
{
    struct x_pcall *call = (struct x_pcall *)get_handle_obj( current->process, req->call, 0, &pcall_ops );

    if (!call) return;
    if (call->caller != current->process) set_error( STATUS_ACCESS_DENIED );
    else if (call->status == STATUS_PENDING) set_error( STATUS_PENDING );
    else if (call->status) set_error( call->status );
    else if (call->op == WEX_PCALL_READ)
        set_reply_data( call->data, min( call->data_size, get_reply_max_size() ));
    else if (call->op == WEX_PCALL_TOKEN)
        reply->handle = alloc_handle_no_access_check( current->process, call->token, call->token_access,
                                                      call->attributes );
    else if (call->op == WEX_PCALL_DUP)
        reply->handle = alloc_handle_no_access_check( current->process, call->dup, call->dup_access,
                                                      call->attributes );
    else if (call->op == WEX_PCALL_LAUNCH) set_error( STATUS_INVALID_HANDLE );  /* x_launch_result's */
    else if (!call->rproc->obj.sd && !rproc_set_sd( call->rproc, call->rproc->granted )) set_error( STATUS_NO_MEMORY );
    else reply->handle = alloc_handle_no_access_check( current->process, call->rproc, call->rproc->granted,
                                                       call->attributes );
    release_object( call );
}

/* B216 step 2: the launch's result, for the process that started it, once: the process stand-in and a new thread
 * stand-in; a launch without CREATE_SUSPENDED runs now */
DECL_HANDLER(x_launch_result)
{
    struct x_pcall *call = (struct x_pcall *)get_handle_obj( current->process, req->call, 0, &pcall_ops );
    struct x_rproc *rproc;
    struct x_rthread *rt;
    unsigned int thread_access;

    if (!call) return;
    if (call->caller != current->process || call->op != WEX_PCALL_LAUNCH) set_error( STATUS_ACCESS_DENIED );
    else if (call->status == STATUS_PENDING) set_error( STATUS_PENDING );
    else if (call->status) set_error( call->status );
    else if (!(rproc = call->rproc)->launch || !rproc->info.pid || !call->tid) set_error( STATUS_INVALID_HANDLE );
    else if (!rproc->obj.sd && !rproc_set_sd( rproc, rproc->granted )) set_error( STATUS_NO_MEMORY );
    else if ((rt = alloc_object( &rthread_ops )))
    {
        thread_access = SYNCHRONIZE | ((call->launch_flags & WEX_LAUNCH_SUSPENDED) ? THREAD_SUSPEND_RESUME : 0);
        rt->sync = grab_object( rproc->sync );
        rt->launch = rproc->launch;
        rt->launch->holders++;
        rt->tid = call->tid;
        if (!(rt->obj.sd = make_proxy_sd( thread_access ))) set_error( STATUS_NO_MEMORY );
        else if ((reply->process = alloc_handle_no_access_check( current->process, rproc, rproc->granted, 0 )))
        {
            if (!(reply->thread = alloc_handle_no_access_check( current->process, rt, thread_access, 0 )))
            {
                close_handle( current->process, reply->process );
                reply->process = 0;
            }
            else
            {
                reply->pid = rproc->info.pid;
                reply->tid = rt->tid;
                call->tid = 0;  /* taken once */
                if (!(call->launch_flags & WEX_LAUNCH_SUSPENDED)) launch_resume( rt->launch );
            }
        }
        release_object( rt );
    }
    release_object( call );
}

/* B216 step 2 (R4, A2): session 0's EventLog service reads the oldest launch record whose sequence number is above
 * req->after: the caller, the session, the outcome, then the launch token's user SID, the image and the command line
 * (shortened). Reading removes nothing, so any reader is harmless to the log; still only a process of session 0
 * running as SYSTEM with SeTcbPrivilege, as the service does (command lines can carry secrets). STATUS_NO_MORE_ENTRIES
 * when none is newer. */
DECL_HANDLER(get_session_launch_audit)
{
    struct token *token = current->process->token;
    const struct sid *user = token ? token_get_user_sid( token ) : NULL;
    struct launch_audit *a = NULL;
    unsigned int i;
    char *data;

    if (!session0_server)
    {
        set_error( STATUS_NOT_SUPPORTED );
        return;
    }
    if (!user || !equal_sid( user, &local_system_sid ) || !token_holds_privilege( token, SeTcbPrivilege ))
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    /* the ring is in sequence order: the first record above the reader's cursor */
    for (i = 0; i < launch_audit_count; i++)
    {
        struct launch_audit *r = launch_audits[(launch_audit_first + i) % LAUNCH_AUDIT_MAX];
        if (r->seq > req->after)
        {
            a = r;
            break;
        }
    }
    if (!a)
    {
        set_error( STATUS_NO_MORE_ENTRIES );
        return;
    }
    if (!(data = set_reply_data_size( a->sid_len + a->image_len + a->cmdline_len ))) return;
    memcpy( data, a->sid, a->sid_len );
    memcpy( data + a->sid_len, a->image, a->image_len );
    memcpy( data + a->sid_len + a->image_len, a->cmdline, a->cmdline_len );
    reply->seq         = a->seq;
    reply->caller_pid  = a->caller_pid;
    reply->session     = a->session;
    reply->status      = a->status;
    reply->sid_len     = a->sid_len;
    reply->image_len   = a->image_len;
}
