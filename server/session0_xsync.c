/*
 * WineExplorer system tier: Global\ events, mutexes and semaphores across servers (X1, M1 and M2)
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

/* docs/SESSION0_CROSS_SERVER.md, "X1 design". Session 0 owns every Global\ event, mutex and semaphore (they are its
 * server objects: session 0 never uses in-process syncs, X0 condition 3):
 * - session 0 serves them as types of X5's kind WEX_X_KIND_GLOBAL: a creation (no SeCreateGlobalPrivilege, as on
 *   Windows; the creator's descriptor checked for the caller's token) or an open (the object's descriptor for the
 *   caller's token); a mutex created owned is owned by the caller's thread as a remote owner (peer, tid);
 * - a session's server answers create_event, open_event and the others for such a name with a call (ntdll waits on
 *   it, as for sections); the reply becomes an x_rsync, a stand-in holding the reference, whose handles are bounded
 *   by the rights granted. */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

#define X1_DEADLINE       5   /* seconds: a creation or open without an answer fails, as X5's */

struct x_rsync;
static void note_mutex_owner( thread_id_t tid, struct x_rsync *rs );

static const WCHAR bno_prefix[] = {'\\','B','a','s','e','N','a','m','e','d','O','b','j','e','c','t','s','\\'};

/* ---- session 0: the types of WEX_X_KIND_GLOBAL ---- */

static const struct type_descr *sync_type( unsigned int type )
{
    switch (type)
    {
    case WEX_X_TYPE_EVENT: return &event_type;
    case WEX_X_TYPE_MUTEX: return &mutex_type;
    case WEX_X_TYPE_SEMAPHORE: return &semaphore_type;
    }
    return NULL;
}

unsigned int x_sync_open( const struct wex_x_global_open *go, const struct unicode_str *leaf,
                          const struct security_descriptor *sd, unsigned int access, struct token *token, uid_t uid,
                          struct object **ret, unsigned int *granted, int *created )
{
    unsigned int attr = go->attributes & OBJ_CASE_INSENSITIVE, allowed, status;
    int create = go->disposition == WEX_X_GLOBAL_CREATE;
    struct x_peer *peer = x_opening_peer();
    struct object *obj = NULL;

    *created = 0;
    if (go->sync_init && go->type == WEX_X_TYPE_MUTEX && (!create || !peer || !x_peer_owns_id( peer, go->sync_init )))
        return STATUS_INVALID_PARAMETER;  /* an owner identity names a thread of the caller's own server */
    /* C3: the creator's descriptor, checked for the caller's token, before anything exists */
    if (create && sd && (status = sd_check_new_object( token, sd )))
    {
        fprintf( stderr, "x1: refused a global object's descriptor (status %08x, control %04x, sacl %u)\n",
                 status, sd->control, sd->sacl_len );
        return status;
    }
    clear_error();
    switch (go->type)
    {
    case WEX_X_TYPE_EVENT:
        obj = x_global_event( leaf, attr, create, !!(go->sync_init & WEX_X_EVENT_MANUAL),
                              !!(go->sync_init & WEX_X_EVENT_SIGNALED), created );
        break;
    case WEX_X_TYPE_MUTEX:
        obj = x_global_mutex( leaf, attr, create, created );
        break;
    case WEX_X_TYPE_SEMAPHORE:
        if (create && go->size > 0x7fffffff) return STATUS_INVALID_PARAMETER;
        obj = x_global_semaphore( leaf, attr, create, go->sync_init, (unsigned int)go->size, created );
        break;
    default:
        return STATUS_NOT_SUPPORTED;
    }
    if (!obj) return get_error() ? get_error() : STATUS_NO_MEMORY;
    clear_error();
    if (*created)
    {
        struct security_descriptor *def = NULL;
        const struct security_descriptor *use = sd;
        unsigned int info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;

        if (!use && !(use = def = x_default_creation_sd( token )))
        {
            release_object( obj );
            return STATUS_NO_MEMORY;
        }
        if (sd && (sd->control & SE_SACL_PRESENT)) info |= SACL_SECURITY_INFORMATION;
        if (!set_sd_defaults_from_token( obj, use, info, token ))
        {
            free( def );
            release_object( obj );
            return get_error() ? get_error() : STATUS_NO_MEMORY;
        }
        free( def );
        if (go->type == WEX_X_TYPE_MUTEX && go->sync_init)
        {
            struct remote_owner owner = { peer, go->sync_init };
            if ((status = remote_mutex_grab( obj, &owner )))
            {
                release_object( obj );
                return status;
            }
        }
        /* the creator gets what it asked for (as a local creation's handle does) */
        allowed = map_access( access & ~MAXIMUM_ALLOWED, &obj->ops->type->mapping );
        if (access & MAXIMUM_ALLOWED) allowed = obj->ops->type->valid_access;
        *granted = allowed;
        *ret = obj;
        return STATUS_SUCCESS;
    }
    /* an open, or a creation that found the name: the object's descriptor decides; another type was refused above
     * (STATUS_OBJECT_TYPE_MISMATCH from the named object lookup) */
    allowed = access;
    if (!check_object_access( token, obj, &allowed ))
    {
        release_object( obj );
        clear_error();
        return STATUS_ACCESS_DENIED;
    }
    *granted = allowed;
    *ret = obj;
    return STATUS_SUCCESS;
}

int x_is_global_sync( struct object *obj )
{
    const struct type_descr *type = obj->ops->type;
    return type == &event_type || type == &mutex_type || type == &semaphore_type;
}

unsigned int x_sync_reply( struct object *obj, int created, void **data, size_t *size )
{
    struct wex_x_sync_info *info;

    if (!(info = calloc( 1, sizeof(*info) ))) return STATUS_NO_MEMORY;
    info->created = created;
    *data = info;
    *size = sizeof(*info);
    return STATUS_SUCCESS;
}

/* ---- a session's server: the stand-in for a remote event, mutex or semaphore ---- */

struct x_rsync
{
    struct object        obj;
    struct x_held       *held;       /* the reference at session 0 (dead once session 0's epoch ended) */
    unsigned int         type;       /* WEX_X_TYPE_* */
    struct object       *sync;       /* what a local wait on it waits on (X1 step 3 routes such waits) */
    WCHAR               *name;       /* \BaseNamedObjects\NAME, for name queries */
    data_size_t          name_len;
};

static void rsync_dump( struct object *obj, int verbose );
static struct object *rsync_get_sync( struct object *obj );
static WCHAR *rsync_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len );
static void rsync_destroy( struct object *obj );

#define RSYNC_OPS( name, type_descr ) \
static const struct object_ops name = \
{ \
    .size          = sizeof(struct x_rsync), \
    .type          = &type_descr, \
    .dump          = rsync_dump, \
    .get_sync      = rsync_get_sync, \
    .get_full_name = rsync_get_full_name, \
    .set_sd        = proxy_set_sd, \
    .destroy       = rsync_destroy, \
}
RSYNC_OPS( rsync_event_ops, event_type );
RSYNC_OPS( rsync_mutex_ops, mutex_type );
RSYNC_OPS( rsync_semaphore_ops, semaphore_type );

static const struct object_ops *rsync_ops_of( unsigned int type )
{
    switch (type)
    {
    case WEX_X_TYPE_EVENT: return &rsync_event_ops;
    case WEX_X_TYPE_MUTEX: return &rsync_mutex_ops;
    case WEX_X_TYPE_SEMAPHORE: return &rsync_semaphore_ops;
    }
    return NULL;
}

/* is obj a stand-in for a remote event, mutex or semaphore? */
int is_x_rsync( struct object *obj )
{
    return obj->ops == &rsync_event_ops || obj->ops == &rsync_mutex_ops || obj->ops == &rsync_semaphore_ops;
}

static void rsync_dump( struct object *obj, int verbose )
{
    struct x_rsync *rs = (struct x_rsync *)obj;
    fprintf( stderr, "Remote sync type=%u ref=%016llx%s\n", rs->type, rs->held ? rs->held->id : 0ull,
             rs->held && !rs->held->peer ? " (dead)" : "" );
}

static struct object *rsync_get_sync( struct object *obj )
{
    struct x_rsync *rs = (struct x_rsync *)obj;
    return grab_object( rs->sync );
}

static WCHAR *rsync_get_full_name( struct object *obj, data_size_t max, data_size_t *ret_len )
{
    struct x_rsync *rs = (struct x_rsync *)obj;
    WCHAR *ret;

    if (!rs->name || !(ret = memdup( rs->name, min( max, rs->name_len )))) return NULL;
    *ret_len = min( max, rs->name_len );
    return ret;
}

static void x_ignore( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body, size_t size )
{
}

static void rsync_destroy( struct object *obj )
{
    struct x_rsync *rs = (struct x_rsync *)obj;

    if (rs->held)
    {
        if (rs->held->peer)
            x_call( rs->held->peer, WEX_X_RELEASE, rs->held->id, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore, NULL );
        x_held_free( rs->held );
    }
    if (rs->sync) release_object( rs->sync );
    free( rs->name );
}

static struct x_rsync *create_rsync( unsigned int type, struct x_held *held, const WCHAR *leaf, data_size_t leaf_len )
{
    struct x_rsync *rs;

    if (!(rs = alloc_object( rsync_ops_of( type )))) return NULL;
    rs->held = held;
    rs->type = type;
    rs->name = NULL;
    rs->name_len = 0;
    if (!(rs->sync = (struct object *)create_server_internal_sync( 1, 0 )))
    {
        rs->held = NULL;  /* the caller still owns it */
        release_object( rs );
        return NULL;
    }
    if (leaf && (rs->name = malloc( sizeof(bno_prefix) + leaf_len )))  /* (a duplicate has no name) */
    {
        memcpy( rs->name, bno_prefix, sizeof(bno_prefix) );
        memcpy( (char *)rs->name + sizeof(bno_prefix), leaf, leaf_len );
        rs->name_len = sizeof(bno_prefix) + leaf_len;
    }
    return rs;
}

/* BWO-12, session 0: a stand-in for an event of a session's server, duplicated out of one of its processes (no name;
 * Set, Reset, Pulse, queries and waits go to the owner, which keeps the state) */
struct object *x_rsync_from_dup( struct x_held *held )
{
    return (struct object *)create_rsync( WEX_X_TYPE_EVENT, held, NULL, 0 );
}

/* ---- a session's server: the call of a creation or open ---- */

struct x_ycall
{
    struct object        obj;
    struct object       *sync;       /* signaled when the call has ended */
    struct process      *caller;     /* only this process takes the result */
    struct x_peer       *peer;
    struct x_rsync      *result;
    struct timeout_user *timeout;
    struct timeout_user *retry;
    unsigned int         type;
    unsigned int         status;     /* STATUS_PENDING while it runs */
    unsigned int         granted;
    unsigned int         access;
    unsigned int         attributes;
    int                  existed;    /* a creation that opened the existing object */
    int                  is_create;
    thread_id_t          owned_tid;  /* a mutex created owned: its owner thread here */
    WCHAR               *leaf;
    data_size_t          leaf_len;
    struct wex_x_open    open;
    void                *desc;
    data_size_t          desc_size;
    char                *extra;
    size_t               extra_size;
};

static void ycall_dump( struct object *obj, int verbose );
static struct object *ycall_get_sync( struct object *obj );
static void ycall_destroy( struct object *obj );

static const struct object_ops ycall_ops =
{
    .size     = sizeof(struct x_ycall),
    .type     = &no_type,
    .dump     = ycall_dump,
    .get_sync = ycall_get_sync,
    .destroy  = ycall_destroy,
};

static void ycall_dump( struct object *obj, int verbose )
{
    struct x_ycall *call = (struct x_ycall *)obj;
    fprintf( stderr, "Global sync call type=%u status=%08x\n", call->type, call->status );
}

static struct object *ycall_get_sync( struct object *obj )
{
    struct x_ycall *call = (struct x_ycall *)obj;
    return grab_object( call->sync );
}

static void ycall_destroy( struct object *obj )
{
    struct x_ycall *call = (struct x_ycall *)obj;

    if (call->timeout) remove_timeout_user( call->timeout );
    if (call->retry) remove_timeout_user( call->retry );
    if (call->result) release_object( call->result );
    if (call->caller) release_object( call->caller );
    if (call->sync) release_object( call->sync );
    free( call->leaf );
    free( call->desc );
    free( call->extra );
}

static void ycall_end( struct x_ycall *call, unsigned int status )
{
    if (call->status != STATUS_PENDING) return;
    if (call->timeout) remove_timeout_user( call->timeout );
    call->timeout = NULL;
    if (call->retry) remove_timeout_user( call->retry );
    call->retry = NULL;
    call->status = status;
    signal_sync( call->sync );
}

static void ycall_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                        size_t body_size )
{
    struct x_ycall *call = ctx;
    struct wex_x_granted granted;
    struct wex_x_sync_info info;
    struct x_held *held;
    int issued = !status && reply && reply->ref;

    if (!status && (body_size != sizeof(granted) + sizeof(info) || !reply->ref)) status = STATUS_INVALID_PARAMETER;
    if (status || call->status != STATUS_PENDING)
    {
        if (issued)  /* a late answer or a bad reply: the reference goes at once */
            x_call( call->peer, WEX_X_RELEASE, reply->ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore, NULL );
        ycall_end( call, status ? status : STATUS_IO_TIMEOUT );
        release_object( call );
        return;
    }
    memcpy( &granted, body, sizeof(granted) );
    memcpy( &info, (const char *)body + sizeof(granted), sizeof(info) );
    /* B183: rights on the stand-in's own descriptor are never given (they could only change this object) */
    granted.access &= ~(WRITE_DAC | WRITE_OWNER | ACCESS_SYSTEM_SECURITY);
    if (!(held = x_held_add( call->peer, reply->ref, granted.access )))
    {
        x_call( call->peer, WEX_X_RELEASE, reply->ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore, NULL );
        ycall_end( call, STATUS_NO_MEMORY );
        release_object( call );
        return;
    }
    if (!(call->result = create_rsync( call->type, held, call->leaf, call->leaf_len )))
    {
        x_call( call->peer, WEX_X_RELEASE, reply->ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore, NULL );
        x_held_free( held );
        ycall_end( call, STATUS_NO_MEMORY );
        release_object( call );
        return;
    }
    if (!x_proxy_set_sd( &call->result->obj, granted.access ))
    {
        ycall_end( call, STATUS_NO_MEMORY );
        release_object( call );
        return;
    }
    call->granted = granted.access;
    /* only a creation reports an existing object (ERROR_ALREADY_EXISTS); an open simply succeeds */
    call->existed = call->is_create && !info.created;
    /* a mutex created owned is its creator's at session 0 (an existing one is not taken, as on Windows) */
    if (call->owned_tid && info.created) note_mutex_owner( call->owned_tid, call->result );
    ycall_end( call, STATUS_SUCCESS );
    release_object( call );
}

static void ycall_send( void *private )
{
    struct x_ycall *call = private;
    struct x_peer *peer;
    unsigned int status;

    call->retry = NULL;
    if (call->status != STATUS_PENDING) return;
    if (!(peer = x_peer_of_session( 0 ))) status = STATUS_CONNECTION_DISCONNECTED;
    else
    {
        call->peer = peer;
        grab_object( call );  /* for the call in flight */
        status = x_call( peer, WEX_X_OPEN, 0, &call->open, sizeof(call->open), call->desc, call->desc_size,
                         call->extra, call->extra_size, 0, ycall_done, call );
        if (status == STATUS_PENDING) return;
        release_object( call );
    }
    if (status == STATUS_CONNECTION_DISCONNECTED)
        call->retry = add_timeout_user( -TICKS_PER_SEC / 10, ycall_send, call );
    else ycall_end( call, status );
}

static void ycall_deadline( void *private )
{
    struct x_ycall *call = private;

    call->timeout = NULL;
    fprintf( stderr, "x1: session 0 did not answer a global object call in %u s\n", X1_DEADLINE );
    ycall_end( call, STATUS_IO_TIMEOUT );
}

static data_size_t descriptor_size( const struct security_descriptor *sd )
{
    return sizeof(*sd) + sd->owner_len + sd->group_len + sd->sacl_len + sd->dacl_len;
}

/* start a creation or open at session 0 for the current thread; always handled: STATUS_PENDING with the call in
 * *handle, or the error set */
static void global_sync_call( unsigned int type, const struct unicode_str *leaf, unsigned int access,
                              unsigned int attributes, const struct wex_x_global_open *go,
                              const struct security_descriptor *sd, obj_handle_t *handle )
{
    struct x_ycall *call;
    data_size_t desc_size, sd_len = sd ? descriptor_size( sd ) : 0;
    unsigned int status;
    size_t extra_size = sizeof(*go) + leaf->len + sd_len;
    char *extra;
    void *desc;

    if (!(desc = x_describe_caller( current, &desc_size, &status )))
    {
        set_error( status );
        return;
    }
    if (!(extra = malloc( extra_size )))
    {
        free( desc );
        set_error( STATUS_NO_MEMORY );
        return;
    }
    memcpy( extra, go, sizeof(*go) );
    ((struct wex_x_global_open *)extra)->sd_len = sd_len;
    memcpy( extra + sizeof(*go), leaf->str, leaf->len );
    if (sd_len) memcpy( extra + sizeof(*go) + leaf->len, sd, sd_len );
    if (!(call = alloc_object( &ycall_ops )))
    {
        free( extra );
        free( desc );
        return;
    }
    call->sync = NULL;
    call->caller = (struct process *)grab_object( current->process );
    call->peer = NULL;
    call->result = NULL;
    call->timeout = NULL;
    call->retry = NULL;
    call->type = type;
    call->status = STATUS_PENDING;
    call->granted = 0;
    call->access = access;
    call->attributes = attributes;
    call->existed = 0;
    call->is_create = go->disposition == WEX_X_GLOBAL_CREATE;
    call->owned_tid = type == WEX_X_TYPE_MUTEX ? go->sync_init : 0;
    call->desc = desc;
    call->desc_size = desc_size;
    call->extra = extra;
    call->extra_size = extra_size;
    call->leaf_len = leaf->len;
    if (!(call->leaf = memdup( leaf->str, leaf->len )) || !(call->sync = create_internal_sync( 1, 0 )))
    {
        release_object( call );
        return;
    }
    call->open.kind = WEX_X_KIND_GLOBAL;
    call->open.access = access;
    call->open.name_size = extra_size;
    call->open.reserved = 0;
    call->timeout = add_timeout_user( -(timeout_t)X1_DEADLINE * TICKS_PER_SEC, ycall_deadline, call );
    ycall_send( call );
    if (call->status != STATUS_PENDING)
    {
        set_error( call->status );
        release_object( call );
        return;
    }
    if ((*handle = alloc_handle_no_access_check( current->process, call, SYNCHRONIZE, 0 )))
        set_error( STATUS_PENDING );
    release_object( call );
}

int x_sync_create_routed( unsigned int type, const struct object_params *params, unsigned int access,
                          unsigned int init, unsigned int max, obj_handle_t *handle )
{
    struct wex_x_global_open go;
    struct unicode_str leaf;

    if (!session0_client || !global_bno_name( params->root, params->name, params->attr, &leaf )) return 0;
    memset( &go, 0, sizeof(go) );
    go.type = type;
    go.disposition = WEX_X_GLOBAL_CREATE;
    go.attributes = params->attr;
    go.name_len = leaf.len;
    go.sync_init = init;
    go.size = max;
    global_sync_call( type, &leaf, access, params->attr, &go, params->sd, handle );
    return 1;
}

int x_sync_open_routed( unsigned int type, obj_handle_t rootdir, struct unicode_str name, unsigned int access,
                        unsigned int attributes, obj_handle_t *handle )
{
    struct wex_x_global_open go;
    struct unicode_str leaf;
    struct object *root = NULL;
    int global;

    if (!session0_client || !name.len) return 0;
    if (rootdir && !(root = (struct object *)get_directory_obj( current->process, rootdir ))) return 0;
    global = global_bno_name( root, name, attributes, &leaf );
    if (root) release_object( root );
    if (!global) return 0;
    memset( &go, 0, sizeof(go) );
    go.type = type;
    go.disposition = WEX_X_GLOBAL_OPEN;
    go.attributes = attributes;
    go.name_len = leaf.len;
    global_sync_call( type, &leaf, access, attributes, &go, NULL, handle );
    return 1;
}

/* x_object_result for an X1 call: the stand-in's handle (STATUS_OBJECT_NAME_EXISTS for a creation that opened the
 * existing object), or the error */
void x_sync_object_result( struct object *obj, obj_handle_t *handle )
{
    struct x_ycall *call = (struct x_ycall *)obj;
    unsigned int asked, rights;

    if (obj->ops != &ycall_ops)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return;
    }
    if (call->caller != current->process)
    {
        set_error( STATUS_ACCESS_DENIED );
        return;
    }
    if (call->status == STATUS_PENDING)
    {
        set_error( STATUS_PENDING );
        return;
    }
    if (call->status)
    {
        set_error( call->status );
        return;
    }
    /* the owner's mask is information: never more than was asked for (unless MAXIMUM_ALLOWED) */
    asked = map_access( call->access & ~MAXIMUM_ALLOWED, &call->result->obj.ops->type->mapping );
    rights = (call->access & MAXIMUM_ALLOWED) ? call->granted : call->granted & asked;
    if ((*handle = alloc_handle_no_access_check( current->process, call->result, rights, call->attributes )) &&
        call->existed)
        set_error( STATUS_OBJECT_NAME_EXISTS );
}

/* ---- session 0: WEX_X_SYNC ---- */

/* the right an operation needs on the reference, and the type it applies to; 0 type: an unknown operation */
static unsigned int sync_op_rights( unsigned int op, unsigned int *type )
{
    switch (op)
    {
    case WEX_X_SYNC_SET:
    case WEX_X_SYNC_RESET:
    case WEX_X_SYNC_PULSE:             *type = WEX_X_TYPE_EVENT; return EVENT_MODIFY_STATE;
    case WEX_X_SYNC_RELEASE_MUTEX:     *type = WEX_X_TYPE_MUTEX; return 0;  /* ownership decides, as locally */
    case WEX_X_SYNC_RELEASE_SEMAPHORE: *type = WEX_X_TYPE_SEMAPHORE; return SEMAPHORE_MODIFY_STATE;
    case WEX_X_SYNC_ABANDON:           *type = WEX_X_TYPE_MUTEX; return 0;
    }
    *type = 0;
    return 0;
}

static unsigned int sync_type_of( struct object *obj )
{
    const struct type_descr *type = obj->ops->type;
    if (type == &event_type) return WEX_X_TYPE_EVENT;
    if (type == &mutex_type) return WEX_X_TYPE_MUTEX;
    if (type == &semaphore_type) return WEX_X_TYPE_SEMAPHORE;
    return 0;
}

static unsigned int query_right( unsigned int type )
{
    switch (type)
    {
    case WEX_X_TYPE_EVENT: return EVENT_QUERY_STATE;
    case WEX_X_TYPE_MUTEX: return MUTANT_QUERY_STATE;
    case WEX_X_TYPE_SEMAPHORE: return SEMAPHORE_QUERY_STATE;
    }
    return 0;
}

/* serve a WEX_X_SYNC on a reference's object for the rights in the owner's table (masks the holder reported are
 * information only); the reply's body in *out */
unsigned int x_sync_serve( struct x_peer *peer, struct object *obj, unsigned int access,
                           const struct wex_x_sync_req *req, struct wex_x_sync_reply *out )
{
    struct remote_owner owner = { peer, req->tid };
    unsigned int type = sync_type_of( obj ), op_type, need, status = STATUS_SUCCESS;
    int owned, abandoned;

    memset( out, 0, sizeof(*out) );
    if (!type) return STATUS_OBJECT_TYPE_MISMATCH;
    if (req->op == WEX_X_SYNC_QUERY)
    {
        op_type = type;
        need = query_right( type );
    }
    else need = sync_op_rights( req->op, &op_type );
    if (!op_type) return STATUS_INVALID_PARAMETER;
    if (op_type != type) return STATUS_OBJECT_TYPE_MISMATCH;
    if ((access & need) != need) return STATUS_ACCESS_DENIED;
    /* a mutex owner identity names a thread of the peer's own server (R6) */
    if (type == WEX_X_TYPE_MUTEX && !x_peer_owns_id( peer, req->tid )) return STATUS_INVALID_PARAMETER;

    switch (req->op)
    {
    case WEX_X_SYNC_SET:
        return x_event_op( obj, SET_EVENT, &out->prev, &out->max );
    case WEX_X_SYNC_RESET:
        return x_event_op( obj, RESET_EVENT, &out->prev, &out->max );
    case WEX_X_SYNC_PULSE:
        return x_event_op( obj, PULSE_EVENT, &out->prev, &out->max );
    case WEX_X_SYNC_RELEASE_SEMAPHORE:
        if (!req->arg) return STATUS_INVALID_PARAMETER;
        return x_semaphore_op( obj, req->arg, &out->prev, &out->max );
    case WEX_X_SYNC_RELEASE_MUTEX:
        return remote_mutex_release( obj, &owner, &out->prev );
    case WEX_X_SYNC_ABANDON:
        abandon_remote_mutexes( peer, req->tid );
        return STATUS_SUCCESS;
    case WEX_X_SYNC_QUERY:
        switch (type)
        {
        case WEX_X_TYPE_EVENT:
            status = x_event_op( obj, -1, &out->prev, &out->max );
            if (out->max) out->max = WEX_X_EVENT_MANUAL;
            break;
        case WEX_X_TYPE_SEMAPHORE:
            status = x_semaphore_op( obj, 0, &out->prev, &out->max );
            break;
        case WEX_X_TYPE_MUTEX:
            status = remote_mutex_query( obj, &owner, &out->prev, &owned, &abandoned );
            out->owned = owned;
            out->abandoned = abandoned;
            break;
        }
        return status;
    }
    return STATUS_INVALID_PARAMETER;
}

void x_sync_give_back( struct object *obj )
{
    unsigned int prev, extra;

    switch (sync_type_of( obj ))
    {
    case WEX_X_TYPE_EVENT:
        if (!x_event_op( obj, -1, &prev, &extra ) && !extra) x_event_op( obj, SET_EVENT, &prev, &extra );
        break;
    case WEX_X_TYPE_SEMAPHORE:
        x_semaphore_op( obj, 1, &prev, &extra );
        break;
    }
}

/* ---- a session's server: the call of an operation ---- */

struct x_zcall
{
    struct object            obj;
    struct object           *sync;       /* signaled when the call has ended */
    struct process          *caller;
    struct x_rsync          *target;
    struct timeout_user     *timeout;
    struct timeout_user     *retry;
    unsigned int             status;     /* STATUS_PENDING while it runs */
    struct wex_x_sync_req    req;
    struct wex_x_sync_reply  reply;
};

static void zcall_dump( struct object *obj, int verbose );
static struct object *zcall_get_sync( struct object *obj );
static void zcall_destroy( struct object *obj );

static const struct object_ops zcall_ops =
{
    .size     = sizeof(struct x_zcall),
    .type     = &no_type,
    .dump     = zcall_dump,
    .get_sync = zcall_get_sync,
    .destroy  = zcall_destroy,
};

static void zcall_dump( struct object *obj, int verbose )
{
    struct x_zcall *call = (struct x_zcall *)obj;
    fprintf( stderr, "Global sync operation op=%u status=%08x\n", call->req.op, call->status );
}

static struct object *zcall_get_sync( struct object *obj )
{
    struct x_zcall *call = (struct x_zcall *)obj;
    return grab_object( call->sync );
}

static void zcall_destroy( struct object *obj )
{
    struct x_zcall *call = (struct x_zcall *)obj;

    if (call->timeout) remove_timeout_user( call->timeout );
    if (call->retry) remove_timeout_user( call->retry );
    if (call->target) release_object( call->target );
    if (call->caller) release_object( call->caller );
    if (call->sync) release_object( call->sync );
}

static void zcall_end( struct x_zcall *call, unsigned int status )
{
    if (call->status != STATUS_PENDING) return;
    if (call->timeout) remove_timeout_user( call->timeout );
    call->timeout = NULL;
    if (call->retry) remove_timeout_user( call->retry );
    call->retry = NULL;
    /* session 0 restarted under it, or before: the reference is dead, as X5's (the review's answer to Q2) */
    if (status == STATUS_CONNECTION_DISCONNECTED) status = STATUS_INVALID_HANDLE;
    call->status = status;
    signal_sync( call->sync );
}

static void zcall_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                        size_t body_size )
{
    struct x_zcall *call = ctx;

    if (!status && body_size != sizeof(call->reply)) status = STATUS_INVALID_PARAMETER;
    if (!status) memcpy( &call->reply, body, sizeof(call->reply) );
    zcall_end( call, status );
    release_object( call );
}

static void zcall_send( void *private )
{
    struct x_zcall *call = private;
    struct x_held *held = call->target->held;
    unsigned int status;

    call->retry = NULL;
    if (call->status != STATUS_PENDING) return;
    if (!held || !held->peer) status = STATUS_INVALID_HANDLE;
    else
    {
        grab_object( call );  /* for the call in flight */
        status = x_call( held->peer, WEX_X_SYNC, held->id, &call->req, sizeof(call->req), NULL, 0, NULL, 0, 0,
                         zcall_done, call );
        if (status == STATUS_PENDING) return;
        release_object( call );
    }
    /* the link is being made again: try every 100 ms until the deadline */
    if (status == STATUS_CONNECTION_DISCONNECTED)
        call->retry = add_timeout_user( -TICKS_PER_SEC / 10, zcall_send, call );
    else zcall_end( call, status );
}

static void zcall_deadline( void *private )
{
    struct x_zcall *call = private;

    call->timeout = NULL;
    fprintf( stderr, "x1: session 0 did not answer an operation on a global object in %u s\n", X1_DEADLINE );
    zcall_end( call, STATUS_IO_TIMEOUT );
}

/* the right an operation needs on the stand-in's handle */
static unsigned int handle_right( unsigned int op, unsigned int type, unsigned int *op_type )
{
    if (op == WEX_X_SYNC_QUERY)
    {
        *op_type = type;
        return query_right( type );
    }
    if (op == WEX_X_SYNC_ABANDON)
    {
        *op_type = 0;  /* never from a program */
        return 0;
    }
    return sync_op_rights( op, op_type );
}

DECL_HANDLER(x_sync_call)
{
    struct object *obj = get_handle_obj( current->process, req->handle, 0, NULL );
    struct x_rsync *rs;
    struct x_zcall *call;
    unsigned int need, op_type;

    if (!obj) return;
    if (!is_x_rsync( obj ))
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        release_object( obj );
        return;
    }
    rs = (struct x_rsync *)obj;
    need = handle_right( req->op, rs->type, &op_type );
    if (!op_type || op_type != rs->type)
    {
        set_error( op_type ? STATUS_OBJECT_TYPE_MISMATCH : STATUS_INVALID_PARAMETER );
        release_object( obj );
        return;
    }
    if ((get_handle_access( current->process, req->handle ) & need) != need)
    {
        set_error( STATUS_ACCESS_DENIED );
        release_object( obj );
        return;
    }
    if (!(call = alloc_object( &zcall_ops )))
    {
        release_object( obj );
        return;
    }
    call->sync = NULL;
    call->caller = (struct process *)grab_object( current->process );
    call->target = rs;  /* takes the reference */
    call->timeout = NULL;
    call->retry = NULL;
    call->status = STATUS_PENDING;
    memset( &call->req, 0, sizeof(call->req) );
    memset( &call->reply, 0, sizeof(call->reply) );
    call->req.op = req->op;
    call->req.arg = req->arg;
    call->req.tid = current->id;
    if (!(call->sync = create_internal_sync( 1, 0 )))
    {
        release_object( call );
        return;
    }
    call->timeout = add_timeout_user( -(timeout_t)X1_DEADLINE * TICKS_PER_SEC, zcall_deadline, call );
    zcall_send( call );
    if (call->status != STATUS_PENDING)
    {
        set_error( call->status );
        release_object( call );
        return;
    }
    if ((reply->call = alloc_handle_no_access_check( current->process, call, SYNCHRONIZE, 0 )))
        set_error( STATUS_PENDING );
    release_object( call );
}

DECL_HANDLER(x_sync_result)
{
    struct x_zcall *call = (struct x_zcall *)get_handle_obj( current->process, req->call, 0, &zcall_ops );

    if (!call) return;
    if (call->caller != current->process) set_error( STATUS_ACCESS_DENIED );
    else if (call->status == STATUS_PENDING) set_error( STATUS_PENDING );
    else if (call->status) set_error( call->status );
    else
    {
        reply->prev = call->reply.prev;
        reply->max = call->reply.max;
        reply->owned = call->reply.owned;
        reply->abandoned = call->reply.abandoned;
    }
    release_object( call );
}

/* ---- a session's server: waits on stand-ins (docs/SESSION0_CROSS_SERVER.md, "The holder's side of a wait") ---- */

struct x_wcall
{
    struct object        obj;        /* its own sync: signaled once session 0 decided */
    struct list          entry;      /* in pending_wcalls until its thread takes it or ends */
    struct thread       *thread;     /* the waiting thread (no reference; NULL once it ended) */
    struct x_peer       *peer;
    struct timeout_user *retry;      /* the link is being made again: the WAIT is sent once it is back */
    unsigned int         call;       /* the WAIT's call number once sent, else 0 */
    unsigned int         status;     /* STATUS_PENDING until decided: the grant or STATUS_CANCELLED */
    unsigned int         held;       /* STATUS_TIMEOUT or STATUS_USER_APC held back behind the cancel, or 0 */
    int                  cancel_sent;
    int                  orphan;     /* nobody will ever signal it: session 0's epoch ended (Q2), or not sent */
    int                  listed;
    int                  mixed;      /* step 5: part of a wait with local objects (no reuse, no hold) */
    int                  taken;      /* its grant ended its thread's wait */
    unsigned int         index_map[64]; /* the wait's own index of each of its objects */
    unsigned int         count;
    int                  wait_all;
    obj_handle_t         handles[64];
    struct x_rsync      *objects[64];
};

static struct list pending_wcalls = LIST_INIT( pending_wcalls );

/* threads that may own a remote mutex: their end sends ABANDON (one per thread and peer) */
struct x_mutex_tid
{
    struct list          entry;
    thread_id_t          tid;
    struct x_rsync      *rs;         /* a mutex stand-in of that peer, for the ABANDON's reference */
};
static struct list mutex_tids = LIST_INIT( mutex_tids );

static void wcall_dump( struct object *obj, int verbose );
static struct object *wcall_get_sync( struct object *obj );
static int wcall_signaled( struct object *obj, struct wait_queue_entry *entry );
static void wcall_remove_queue( struct object *obj, struct wait_queue_entry *entry );
static void wcall_satisfied( struct object *obj, struct wait_queue_entry *entry );
static void wcall_destroy( struct object *obj );

static const struct object_ops wcall_ops =
{
    .size         = sizeof(struct x_wcall),
    .type         = &no_type,
    .dump         = wcall_dump,
    .add_queue    = add_queue,
    .remove_queue = wcall_remove_queue,
    .signaled     = wcall_signaled,
    .satisfied    = wcall_satisfied,
    .get_sync     = wcall_get_sync,
    .destroy      = wcall_destroy,
};

static void wcall_dump( struct object *obj, int verbose )
{
    struct x_wcall *wc = (struct x_wcall *)obj;
    fprintf( stderr, "Remote wait call=%u count=%u status=%08x held=%08x%s\n", wc->call, wc->count, wc->status,
             wc->held, wc->orphan ? " (orphan)" : "" );
}

static struct object *wcall_get_sync( struct object *obj )
{
    return grab_object( obj );
}

static int wcall_signaled( struct object *obj, struct wait_queue_entry *entry )
{
    struct x_wcall *wc = (struct x_wcall *)obj;
    return !wc->orphan && wc->status != STATUS_PENDING;
}

static void wcall_unlist( struct x_wcall *wc )
{
    if (!wc->listed) return;
    wc->listed = 0;
    list_remove( &wc->entry );
    release_object( wc );  /* the list's reference (the wait still holds its own) */
}

/* a thread that got a remote mutex may own it: its end abandons it at session 0 */
static void note_mutex_owner( thread_id_t tid, struct x_rsync *rs )
{
    struct x_mutex_tid *mt;

    LIST_FOR_EACH_ENTRY( mt, &mutex_tids, struct x_mutex_tid, entry )
        if (mt->tid == tid && mt->rs->held && rs->held && mt->rs->held->peer == rs->held->peer) return;
    if (!(mt = malloc( sizeof(*mt) ))) return;
    mt->tid = tid;
    mt->rs = (struct x_rsync *)grab_object( rs );
    list_add_tail( &mutex_tids, &mt->entry );
}

static void wcall_satisfied( struct object *obj, struct wait_queue_entry *entry )
{
    struct x_wcall *wc = (struct x_wcall *)obj;
    struct thread *thread = get_wait_queue_thread( entry );
    unsigned int status = wc->status, i, index;

    index = status >= STATUS_ABANDONED_WAIT_0 ? status - STATUS_ABANDONED_WAIT_0 : status;
    if (status == STATUS_CANCELLED) status = wc->held ? wc->held : STATUS_TIMEOUT;
    else if (index < wc->count)
    {
        /* a grant: a mutex in it is now this thread's at session 0 */
        if (thread)
            for (i = 0; i < wc->count; i++)
                if ((wc->wait_all || i == index) && wc->objects[i]->type == WEX_X_TYPE_MUTEX)
                    note_mutex_owner( thread->id, wc->objects[i] );
        /* the wait's own index of the object (a mixed wait's remote objects are a subset) */
        if (!wc->wait_all) status = (status - index) + wc->index_map[index];
    }
    set_wait_status( entry, status );
    wc->taken = 1;
    wc->status = STATUS_PENDING;  /* taken: never satisfies a second wait */
    wc->orphan = 1;
    wcall_unlist( wc );
}

/* step 5: a mixed wait that ended another way (a local object, a timeout, an APC) withdraws its remote part; a grant
 * session 0 decided meanwhile is given back there (one winner per wait) */
static void wcall_remove_queue( struct object *obj, struct wait_queue_entry *entry )
{
    struct x_wcall *wc = (struct x_wcall *)obj;
    struct wex_x_wait_cancel wcancel;

    remove_queue( obj, entry );
    if (!wc->mixed || wc->taken || wc->orphan) return;
    if (wc->call && wc->peer)
    {
        wcancel.call = wc->call;
        wcancel.flags = WEX_X_CANCEL_GIVE_BACK;
        x_call( wc->peer, WEX_X_CANCEL, 0, &wcancel, sizeof(wcancel), NULL, 0, NULL, 0, 0, x_ignore, NULL );
    }
    if (wc->retry) remove_timeout_user( wc->retry );
    wc->retry = NULL;
    wc->orphan = 1;
    wcall_unlist( wc );
}

static void wcall_destroy( struct object *obj )
{
    struct x_wcall *wc = (struct x_wcall *)obj;
    unsigned int i;

    if (wc->retry) remove_timeout_user( wc->retry );
    for (i = 0; i < wc->count; i++) if (wc->objects[i]) release_object( wc->objects[i] );
}

static void wcall_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                        size_t body_size )
{
    struct x_wcall *wc = ctx;

    if (!reply && status == STATUS_CONNECTION_DISCONNECTED)
        wc->orphan = 1;  /* session 0's epoch ended: the wait keeps blocking, nobody will signal it (Q2) */
    else if (wc->status == STATUS_PENDING && !wc->orphan)
    {
        wc->status = status;
        if (wc->thread) wake_up( &wc->obj, 0 );
        /* a thread that ended sent THREAD_GONE: session 0 gave the grant back itself (G1) */
    }
    release_object( wc );  /* the call's reference */
}

static void wcall_send( void *private )
{
    struct x_wcall *wc = private;
    struct wex_x_wait_req req;
    unsigned long long refs[64];
    unsigned int i, status;

    wc->retry = NULL;
    if (wc->orphan || wc->status != STATUS_PENDING) return;
    for (i = 0; i < wc->count; i++)
    {
        struct x_held *held = wc->objects[i]->held;
        if (!held || !held->peer)
        {
            wc->orphan = 1;  /* session 0 restarted before it was sent */
            return;
        }
        refs[i] = held->id;
    }
    memset( &req, 0, sizeof(req) );
    req.flags = wc->wait_all ? WEX_X_WAIT_ALL : 0;
    req.count = wc->count;
    req.tid = wc->thread ? wc->thread->id : 0;
    grab_object( wc );  /* for the call */
    status = x_call( wc->peer, WEX_X_WAIT, 0, &req, sizeof(req), NULL, 0, refs, wc->count * sizeof(refs[0]), 0,
                     wcall_done, wc );
    if (status == STATUS_PENDING)
    {
        wc->call = x_last_call();
        return;
    }
    release_object( wc );
    if (status == STATUS_CONNECTION_DISCONNECTED)
        wc->retry = add_timeout_user( -TICKS_PER_SEC / 10, wcall_send, wc );
    else
    {
        wc->status = status;  /* refused (a cap): the wait fails with it */
        wake_up( &wc->obj, 0 );
    }
}

static struct x_wcall *create_wcall( struct object **objects, unsigned int count, const obj_handle_t *handles,
                                     int wait_all, struct x_peer *peer, int orphan )
{
    struct x_wcall *wc;
    unsigned int i;

    if (!(wc = alloc_object( &wcall_ops ))) return NULL;
    wc->thread = current;
    wc->peer = peer;
    wc->retry = NULL;
    wc->call = 0;
    wc->status = STATUS_PENDING;
    wc->held = 0;
    wc->cancel_sent = 0;
    wc->orphan = orphan;
    wc->listed = 0;
    wc->mixed = 0;
    wc->taken = 0;
    wc->count = count;
    wc->wait_all = wait_all;
    for (i = 0; i < count; i++)
    {
        wc->handles[i] = handles[i];
        wc->objects[i] = (struct x_rsync *)grab_object( objects[i] );
        wc->index_map[i] = i;
    }
    return wc;
}

/* a never-signaled object for the positions of a mixed wait whose remote part is elsewhere */
static struct object *placeholder;

/* step 5: a wait-any mixing local objects and stand-ins, rewritten in place: the stand-ins that can be waited on become
 * one wait call at the first one's position, the other positions a placeholder (local indices unchanged); the wait
 * call answers with the wait's own index. 0, or the error that fails the wait */
static unsigned int mixed_wait( struct object **objects, unsigned int count, const obj_handle_t *handles, int flags )
{
    struct object *remote[64];
    obj_handle_t rhandles[64];
    unsigned int i, n = 0, first = count, map[64];
    struct x_peer *peer = NULL;
    struct x_wcall *wc = NULL;

    /* B210: with ntsync, the session's local objects are in-process and this server cannot wait on them; that needs M2's
     * ntdll hint loop, not built yet */
    if (get_inproc_device_fd() >= 0)
    {
        static int warned;
        if (!warned++)
            fprintf( stderr, "x1: FIXME: a wait mixing local and global objects is not supported with ntsync (B210)\n" );
        return STATUS_NOT_SUPPORTED;
    }
    if (!placeholder && !(placeholder = (struct object *)create_server_internal_sync( 1, 0 ))) return STATUS_NO_MEMORY;
    for (i = 0; i < count; i++)
    {
        struct x_held *held;
        if (!is_x_rsync( objects[i] )) continue;
        held = ((struct x_rsync *)objects[i])->held;
        if (held && held->peer && (!peer || peer == held->peer))
        {
            /* a live stand-in: part of the remote wait (a dead one never signals: only a placeholder) */
            peer = held->peer;
            if (first == count) first = i;
            remote[n] = objects[i];
            rhandles[n] = handles[i];
            map[n++] = i;
        }
    }
    if (n && !((flags & SELECT_ALERTABLE) && !list_empty( &current->user_apc )))
    {
        if (!(wc = create_wcall( remote, n, rhandles, 0, peer, 0 ))) return get_error() ? get_error() : STATUS_NO_MEMORY;
        wc->mixed = 1;
        memcpy( wc->index_map, map, n * sizeof(map[0]) );
        list_add_tail( &pending_wcalls, &wc->entry );
        wc->listed = 1;
        grab_object( wc );  /* the list's reference */
        wcall_send( wc );
        if (wc->status != STATUS_PENDING && !wc->call && !wc->retry && !wc->orphan)
        {
            unsigned int status = wc->status;  /* refused at once (a cap) */
            wcall_unlist( wc );
            release_object( wc );
            return status;
        }
    }
    for (i = 0; i < count; i++)
    {
        if (!is_x_rsync( objects[i] )) continue;
        release_object( objects[i] );
        objects[i] = (wc && i == first) ? &wc->obj : grab_object( placeholder );
    }
    return 0;
}

/* wait_on_handles in a session's server: a wait whose objects are stand-ins becomes a wait on one wait call (NULL
 * when no stand-in is involved; NULL with *error for a wait that cannot be served) */
struct object *x_wait_route( struct object **objects, unsigned int count, const obj_handle_t *handles, int wait_all,
                             int flags, unsigned int *error )
{
    struct x_peer *peer = NULL;
    struct x_wcall *wc;
    unsigned int i, n = 0;
    int dead = 0;

    /* the fast path, first: this runs on every wait in every session's server. Only a look at each object's ops (no
     * lock, no allocation, no handle lookup); a wait with no stand-in returns NULL here */
    *error = 0;
    for (i = 0; i < count; i++) if (is_x_rsync( objects[i] )) n++;
    if (!n) return NULL;
    if (n != count)
    {
        if (wait_all)
        {
            /* B204: one coordinator cannot make a wait-all across servers atomic */
            static int warned;
            if (!warned++) fprintf( stderr, "x1: a wait-all mixing local and global objects is not supported (B204)\n" );
            *error = STATUS_NOT_SUPPORTED;
            return NULL;
        }
        *error = mixed_wait( objects, count, handles, flags );
        return NULL;
    }
    for (i = 0; i < count; i++)
    {
        struct x_held *held = ((struct x_rsync *)objects[i])->held;
        if (!held || !held->peer) dead = 1;
        else if (!peer) peer = held->peer;
        else if (peer != held->peer)
        {
            /* BWO-12, session 0: stand-ins of two sessions' servers (duplicated events); one wait call goes to one
             * server. (In a session's server the only peer is session 0: cannot happen.) */
            static int warned;
            if (!warned++) fprintf( stderr, "x1: a wait on objects of two sessions' servers is not supported\n" );
            *error = STATUS_NOT_SUPPORTED;
            return NULL;
        }
    }
    /* the same whole wait selected again (the kernel-APC loop, the loop after a user APC): its pending call */
    LIST_FOR_EACH_ENTRY( wc, &pending_wcalls, struct x_wcall, entry )
        if (wc->thread == current && !wc->mixed && wc->count == count && wc->wait_all == wait_all &&
            !memcmp( wc->handles, handles, count * sizeof(handles[0]) ))
            return grab_object( wc );
    /* a dead stand-in, or a user APC already queued for an alertable wait (it is returned first anyway): no WAIT is
     * sent, the wait call is an orphan that only the timeout or an APC ends */
    if (dead || ((flags & SELECT_ALERTABLE) && !list_empty( &current->user_apc )))
        return (struct object *)create_wcall( objects, count, handles, wait_all, peer, 1 );
    if (!(wc = create_wcall( objects, count, handles, wait_all, peer, 0 )))
    {
        *error = get_error() ? get_error() : STATUS_NO_MEMORY;
        return NULL;
    }
    list_add_tail( &pending_wcalls, &wc->entry );
    wc->listed = 1;
    grab_object( wc );  /* the list's reference */
    wcall_send( wc );
    if (wc->status != STATUS_PENDING && !wc->call && !wc->retry && !wc->orphan)
    {
        /* refused at once (a cap) */
        *error = wc->status;
        wcall_unlist( wc );
        release_object( wc );
        return NULL;
    }
    return &wc->obj;
}

/* check_wait and thread_timeout, before a timeout or a user APC ends a wait on a wait call: 1 to let it end (the
 * call is decided, an orphan, or was never sent), 0 to keep waiting while the cancel is answered */
int x_wait_decided( struct object *obj, unsigned int status )
{
    struct x_wcall *wc = (struct x_wcall *)obj;
    struct wex_x_wait_cancel wcancel;

    if (obj->ops != &wcall_ops || wc->orphan || wc->status != STATUS_PENDING) return 1;
    if (!wc->call)
    {
        /* not sent yet (the link is being made again): withdrawn here */
        if (wc->retry) remove_timeout_user( wc->retry );
        wc->retry = NULL;
        wc->orphan = 1;
        wcall_unlist( wc );
        return 1;
    }
    if (!wc->held) wc->held = status;
    if (!wc->cancel_sent)
    {
        wc->cancel_sent = 1;
        wcancel.call = wc->call;
        wcancel.flags = 0;
        if (x_call( wc->peer, WEX_X_CANCEL, 0, &wcancel, sizeof(wcancel), NULL, 0, NULL, 0, 0, x_ignore, NULL ) !=
            STATUS_PENDING)
        {
            /* the link is lost: the WAIT is sent again after the relink and the owner decides then; until the
             * epoch ends the thread waits, as for any pending call */
            wc->cancel_sent = 0;
        }
    }
    return 0;
}

/* kill_thread in a session's server: the thread's pending wait calls are withdrawn (G1: a grant already decided is
 * given back by session 0), and a remote mutex it may own is abandoned */
void x_thread_end( struct thread *thread )
{
    struct x_wcall *wc, *next;
    struct x_mutex_tid *mt, *mnext;
    struct wex_x_wait_cancel wcancel;
    struct wex_x_sync_req sreq;

    LIST_FOR_EACH_ENTRY_SAFE( wc, next, &pending_wcalls, struct x_wcall, entry )
    {
        if (wc->thread != thread) continue;
        wc->thread = NULL;
        /* the only cancel a thread's end sends (the wait call's remove_queue is the default and sends none). A cancel
         * a timeout or APC sent before is harmless: session 0 then finds the wait already withdrawn, or gives a decided
         * grant back for THREAD_GONE, and a second cancel of the same call changes nothing */
        if (wc->call && !wc->orphan && wc->peer)
        {
            wcancel.call = wc->call;
            wcancel.flags = WEX_X_CANCEL_THREAD_GONE;
            x_call( wc->peer, WEX_X_CANCEL, 0, &wcancel, sizeof(wcancel), NULL, 0, NULL, 0, 0, x_ignore, NULL );
        }
        if (wc->retry) remove_timeout_user( wc->retry );
        wc->retry = NULL;
        wc->orphan = 1;
        wcall_unlist( wc );
    }
    LIST_FOR_EACH_ENTRY_SAFE( mt, mnext, &mutex_tids, struct x_mutex_tid, entry )
    {
        if (mt->tid != thread->id) continue;
        if (mt->rs->held && mt->rs->held->peer)
        {
            memset( &sreq, 0, sizeof(sreq) );
            sreq.op = WEX_X_SYNC_ABANDON;
            sreq.tid = thread->id;
            x_call( mt->rs->held->peer, WEX_X_SYNC, mt->rs->held->id, &sreq, sizeof(sreq), NULL, 0, NULL, 0, 0,
                    x_ignore, NULL );
        }
        list_remove( &mt->entry );
        release_object( mt->rs );
        free( mt );
    }
}
