/*
 * WineExplorer system tier: global sections across servers (X5, M1 routing for sections and M4)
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

/* docs/SESSION0_CROSS_SERVER.md, "X5 design". Session 0's \BaseNamedObjects is the one real directory of global
 * names (M1); X5 routes sections only (C1: the routing knows no type; each type is one entry of global_types):
 * - session 0 serves the kind WEX_X_KIND_GLOBAL: it creates (SeCreateGlobalPrivilege, the creator's descriptor
 *   checked for the caller's token, no executable protection, a cap per creating account) or opens (the section's
 *   descriptor for the caller's token) the section, and its reply sends the sealed backing, read-only for a caller
 *   without SECTION_MAP_WRITE (C4: the only descriptor the link carries);
 * - a session's server answers create_mapping and open_mapping for such a name with a call (ntdll waits on it); the
 *   reply becomes a local section over the backing, holding the reference, its handles bounded by the rights
 *   granted. An open that session 0 answers with "not found" looks in the session's own directory too (a file-backed
 *   section a privileged caller made there, C2). */

#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
#include "session0.h"
#include "session0_x.h"

#define X5_DEADLINE       5                      /* seconds: an open without an answer fails, as X3's */
#define X5_CAP_BYTES      (1024ull * 1024 * 1024) /* live global sections made for one account's sessions */
#define X5_CAP_COUNT      256

static const WCHAR bno_prefix[] = {'\\','B','a','s','e','N','a','m','e','d','O','b','j','e','c','t','s','\\'};

/* ---- session 0: the creators' caps ---- */

struct x5_charge
{
    struct list         entry;
    uid_t               uid;
    unsigned long long  bytes;
    unsigned int        count;
    int                 logged;
};

static struct list charges = LIST_INIT( charges );

static struct x5_charge *charge_get( uid_t uid, int create )
{
    struct x5_charge *c;

    LIST_FOR_EACH_ENTRY( c, &charges, struct x5_charge, entry ) if (c->uid == uid) return c;
    if (!create || !(c = calloc( 1, sizeof(*c) ))) return NULL;
    c->uid = uid;
    list_add_tail( &charges, &c->entry );
    return c;
}

static void charge_note( struct x5_charge *c )
{
    int half = c->bytes >= X5_CAP_BYTES / 2 || c->count >= X5_CAP_COUNT / 2;

    if (half && !c->logged)
        fprintf( stderr, "x5: uid %u at half of the global section cap (%u sections, %llu bytes)\n",
                 (unsigned int)c->uid, c->count, c->bytes );
    c->logged = half;
}

void x_section_uncharge( uid_t uid, mem_size_t size )
{
    struct x5_charge *c = charge_get( uid, 0 );

    if (!c) return;
    c->bytes -= min( c->bytes, size );
    if (c->count) c->count--;
    charge_note( c );
}

/* ---- session 0: the kind WEX_X_KIND_GLOBAL ---- */

/* a security descriptor of only the token's default DACL (owner and group are filled from the token) */
struct security_descriptor *x_default_creation_sd( struct token *token )
{
    const struct acl *dacl = token_get_default_dacl( token );
    struct security_descriptor *sd;

    if (!(sd = mem_alloc( sizeof(*sd) + (dacl ? dacl->size : 0) ))) return NULL;
    memset( sd, 0, sizeof(*sd) );
    sd->control = SE_DACL_PRESENT;
    if (dacl)
    {
        sd->dacl_len = dacl->size;
        memcpy( sd + 1, dacl, dacl->size );
    }
    return sd;
}

/* the rights a caller gets on a section; never SECTION_MAP_EXECUTE (C5: no executable mapping across servers).
 * STATUS_ACCESS_DENIED when it asked for that right by name */
static unsigned int section_rights( struct object *obj, unsigned int asked, unsigned int allowed, unsigned int *granted )
{
    if ((asked & SECTION_MAP_EXECUTE) && !(asked & MAXIMUM_ALLOWED)) return STATUS_ACCESS_DENIED;
    *granted = allowed & ~SECTION_MAP_EXECUTE;
    return STATUS_SUCCESS;
}

static unsigned int section_open( const struct wex_x_global_open *go, const struct unicode_str *leaf,
                                  const struct security_descriptor *sd, unsigned int access, struct token *token,
                                  uid_t uid, struct object **ret, unsigned int *granted, int *created )
{
    unsigned int attr = go->attributes & OBJ_CASE_INSENSITIVE, allowed, status, unused_flags;
    mem_size_t unused_size;
    struct object *obj;
    int unused_fd;

    *created = 0;
    clear_error();
    if (!(obj = x_open_global_section( leaf, attr )))
    {
        status = get_error();
        clear_error();
        if (status != STATUS_OBJECT_NAME_NOT_FOUND || go->disposition != WEX_X_GLOBAL_CREATE) return status;
        /* a creation from a session: Windows' rule (SeCreateGlobalPrivilege, enabled) */
        if (!token_has_privilege( token, SeCreateGlobalPrivilege )) return STATUS_ACCESS_DENIED;
        if (go->protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
            return STATUS_ACCESS_DENIED;
        /* C3: the creator's descriptor, checked for the caller's token (Wine checks no creation locally) */
        if (sd && (status = sd_check_new_object( token, sd )))
        {
            fprintf( stderr, "x5: refused a global section's descriptor (status %08x, control %04x, sacl %u)\n",
                     status, sd->control, sd->sacl_len );
            return status;
        }
        {
            struct x5_charge *c = charge_get( uid, 1 );
            mem_size_t size;

            if (!c) return STATUS_NO_MEMORY;
            /* the size comes from the client: refused over the cap before rounding (which would wrap near 2^64) */
            if (go->size > X5_CAP_BYTES) return STATUS_INSUFFICIENT_RESOURCES;
            size = (go->size + get_page_size() - 1) & ~((mem_size_t)get_page_size() - 1);
            /* the cap is checked before the backing is made (Q3), at the full size (a SEC_RESERVE one too) */
            if (!go->size || c->count >= X5_CAP_COUNT || c->bytes + size > X5_CAP_BYTES)
                return go->size ? STATUS_INSUFFICIENT_RESOURCES : STATUS_INVALID_PARAMETER;
            if (!(obj = x_create_global_section( leaf, attr, go->size, go->sec_flags, created ))) return get_error();
            if (*created)
            {
                struct security_descriptor *def = NULL;
                const struct security_descriptor *use = sd;
                unsigned int info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                    DACL_SECURITY_INFORMATION;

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
                x_section_set_charge( obj, uid );
                c->bytes += size;
                c->count++;
                charge_note( c );
                /* the creator gets what it asked for (as a local creation's handle does) */
                allowed = map_access( access & ~MAXIMUM_ALLOWED, &obj->ops->type->mapping );
                if (access & MAXIMUM_ALLOWED) allowed = SECTION_ALL_ACCESS;
                status = section_rights( obj, access, allowed, granted );
                if (status) release_object( obj );
                else *ret = obj;
                return status;
            }
            /* another creation came first: an open of it, below */
        }
    }
    if (!x_section_backing( obj, &unused_fd, &unused_size, &unused_flags ))
    {
        static int warned;
        if (!warned++) fprintf( stderr, "x5: FIXME: a file-backed or image global section is not shared\n" );
        release_object( obj );
        return STATUS_NOT_SUPPORTED;
    }
    allowed = access;
    if (!check_object_access( token, obj, &allowed ))
    {
        release_object( obj );
        clear_error();
        return STATUS_ACCESS_DENIED;
    }
    if ((status = section_rights( obj, access, allowed, granted )))
    {
        release_object( obj );
        return status;
    }
    *ret = obj;
    return STATUS_SUCCESS;
}

/* C1: the routed types (X1: events, mutexes and semaphores, session0_xsync.c) */
static const struct
{
    unsigned int type;
    unsigned int (*open)( const struct wex_x_global_open *go, const struct unicode_str *leaf,
                          const struct security_descriptor *sd, unsigned int access, struct token *token, uid_t uid,
                          struct object **obj, unsigned int *granted, int *created );
} global_types[] =
{
    { WEX_X_TYPE_SECTION, section_open },
    { WEX_X_TYPE_EVENT, x_sync_open },
    { WEX_X_TYPE_MUTEX, x_sync_open },
    { WEX_X_TYPE_SEMAPHORE, x_sync_open },
};

static unsigned int xglobal_open( const void *name, unsigned int size, unsigned int access, struct token *token,
                                  uid_t uid, struct object **obj, unsigned int *granted, int *created )
{
    struct wex_x_global_open go;
    const struct security_descriptor *sd = NULL;
    struct unicode_str leaf;
    unsigned int i;

    if (!session0_server) return STATUS_ACCESS_DENIED;  /* the global names are session 0's */
    if (size < sizeof(go)) return STATUS_INVALID_PARAMETER;
    memcpy( &go, name, sizeof(go) );
    if (!go.name_len || go.name_len % sizeof(WCHAR) || go.name_len > size - sizeof(go) ||
        go.sd_len != size - sizeof(go) - go.name_len || (go.disposition != WEX_X_GLOBAL_OPEN &&
        go.disposition != WEX_X_GLOBAL_CREATE)) return STATUS_INVALID_PARAMETER;
    leaf.str = (const WCHAR *)((const char *)name + sizeof(go));
    leaf.len = go.name_len;
    for (i = 0; i < leaf.len / sizeof(WCHAR); i++) if (leaf.str[i] == '\\') return STATUS_OBJECT_NAME_INVALID;
    if (go.sd_len)
    {
        sd = (const struct security_descriptor *)((const char *)name + sizeof(go) + go.name_len);
        if (go.disposition != WEX_X_GLOBAL_CREATE || !sd_is_valid( sd, go.sd_len )) return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; i < ARRAY_SIZE(global_types); i++)
        if (global_types[i].type == go.type)
            return global_types[i].open( &go, &leaf, sd, access, token, uid, obj, granted, created );
    return STATUS_NOT_SUPPORTED;
}

static int xglobal_ready( struct object *obj )
{
    return 0;
}

static unsigned int xglobal_try_acquire( struct object *obj )
{
    return STATUS_TIMEOUT;  /* (never asked: a section has no SYNCHRONIZE) */
}

static void xglobal_give_back( struct object *obj )
{
}

/* the reply of a section OPEN: its size, flags and whether it was created, and the backing: this server's memfd for
 * a writer, a read-only descriptor opened from it for a reader (session 0 owns the inode, so it may) */
static unsigned int xglobal_reply( struct object *obj, unsigned int granted, int created, void **data, size_t *size,
                                   int *fd )
{
    struct wex_x_section_info *info;
    unsigned int flags;
    mem_size_t backing_size;
    char path[64];
    int unix_fd;

    *fd = -1;
    if (x_is_global_sync( obj )) return x_sync_reply( obj, created, data, size );  /* X1 */
    if (!x_section_backing( obj, &unix_fd, &backing_size, &flags )) return STATUS_NOT_SUPPORTED;
    if (!(info = calloc( 1, sizeof(*info) ))) return STATUS_NO_MEMORY;
    if (granted & SECTION_MAP_WRITE) *fd = fcntl( unix_fd, F_DUPFD_CLOEXEC, 0 );
    else
    {
        snprintf( path, sizeof(path), "/proc/self/fd/%d", unix_fd );
        *fd = open( path, O_RDONLY | O_CLOEXEC );
    }
    if (*fd == -1)
    {
        fprintf( stderr, "x5: no descriptor for a global section (%s)\n", strerror( errno ));
        free( info );
        return STATUS_NO_MEMORY;
    }
    info->size = backing_size;
    info->flags = flags;
    info->created = created;
    *data = info;
    *size = sizeof(*info);
    return STATUS_SUCCESS;
}

static const struct x_kind_ops global_kind =
{
    .kind        = WEX_X_KIND_GLOBAL,
    .open        = xglobal_open,
    .ready       = xglobal_ready,
    .try_acquire = xglobal_try_acquire,
    .give_back   = xglobal_give_back,
    .reply       = xglobal_reply,
};

void x_section_init(void)
{
    x_register_kind( &global_kind );
}

/* ---- a session's server: the call of a creation or open ---- */

struct x_scall
{
    struct object        obj;
    struct object       *sync;       /* signaled when the call has ended */
    struct process      *caller;     /* only this process takes the result */
    struct x_peer       *peer;
    struct object       *section;    /* the local section over session 0's backing */
    struct timeout_user *timeout;
    unsigned int         status;     /* STATUS_PENDING while it runs */
    unsigned int         granted;
    unsigned int         access;
    unsigned int         attributes;
    int                  existed;    /* a creation that opened the existing section */
    int                  open_is_create;
    int                  fallback;   /* an open session 0 did not find: this session's own directory decides */
    WCHAR               *leaf;
    data_size_t          leaf_len;
    /* the request, kept until it is sent: a server that just started may not have its session link yet */
    struct wex_x_open    open;
    void                *desc;
    data_size_t          desc_size;
    char                *extra;
    size_t               extra_size;
    struct timeout_user *retry;
};

static void scall_dump( struct object *obj, int verbose );
static struct object *scall_get_sync( struct object *obj );
static void scall_destroy( struct object *obj );

static const struct object_ops scall_ops =
{
    .size     = sizeof(struct x_scall),
    .type     = &no_type,
    .dump     = scall_dump,
    .get_sync = scall_get_sync,
    .destroy  = scall_destroy,
};

static void scall_dump( struct object *obj, int verbose )
{
    struct x_scall *call = (struct x_scall *)obj;
    fprintf( stderr, "Global section call status=%08x\n", call->status );
}

static struct object *scall_get_sync( struct object *obj )
{
    struct x_scall *call = (struct x_scall *)obj;
    return grab_object( call->sync );
}

static void scall_destroy( struct object *obj )
{
    struct x_scall *call = (struct x_scall *)obj;

    if (call->timeout) remove_timeout_user( call->timeout );
    if (call->retry) remove_timeout_user( call->retry );
    if (call->section) release_object( call->section );
    if (call->caller) release_object( call->caller );
    if (call->sync) release_object( call->sync );
    free( call->leaf );
    free( call->desc );
    free( call->extra );
}

static void x_ignore( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body, size_t size )
{
}

static void scall_end( struct x_scall *call, unsigned int status )
{
    if (call->status != STATUS_PENDING) return;
    if (call->timeout) remove_timeout_user( call->timeout );
    call->timeout = NULL;
    if (call->retry) remove_timeout_user( call->retry );
    call->retry = NULL;
    call->status = status;
    signal_sync( call->sync );
}

static void scall_open_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                             size_t body_size );

/* send the kept request; while this server has no session link yet (it just started) or it is being linked again,
 * try again every 100 ms until the call's deadline */
static void scall_send( void *private )
{
    struct x_scall *call = private;
    struct x_peer *peer;
    unsigned int status;

    call->retry = NULL;
    if (call->status != STATUS_PENDING) return;
    if (!(peer = x_peer_of_session( 0 ))) status = STATUS_CONNECTION_DISCONNECTED;
    else
    {
        call->peer = peer;
        grab_object( call );  /* for the call in flight */
        status = x_call_fd( peer, WEX_X_OPEN, 0, &call->open, sizeof(call->open), call->desc, call->desc_size,
                            call->extra, call->extra_size, scall_open_done, call );
        if (status == STATUS_PENDING) return;
        release_object( call );
    }
    if (status == STATUS_CONNECTION_DISCONNECTED)
        call->retry = add_timeout_user( -TICKS_PER_SEC / 10, scall_send, call );
    else scall_end( call, status );
}

static void scall_deadline( void *private )
{
    struct x_scall *call = private;

    call->timeout = NULL;
    fprintf( stderr, "x5: session 0 did not answer a global section call in %u s\n", X5_DEADLINE );
    scall_end( call, STATUS_IO_TIMEOUT );
}

/* the holder's section goes: its reference at session 0 goes too (idempotent) */
static void section_release( void *ctx )
{
    struct x_held *held = ctx;

    if (held->peer)
        x_call( held->peer, WEX_X_RELEASE, held->id, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore, NULL );
    x_held_free( held );
}

/* exactly the granted rights, for everyone and for OWNER RIGHTS (B183's proxy descriptor): a handle made later is
 * narrower, never wider (X3's rule), and no owner (a session's system role is SYSTEM in its server) gets the implicit
 * WRITE_DAC; the holder's set_sd is refused (mapping.c) */
int x_proxy_set_sd( struct object *obj, unsigned int granted )
{
    struct security_descriptor *sd = make_proxy_sd( granted );

    if (!sd) return 0;
    obj->sd = sd;
    return 1;
}

/* the backing session 0 sent, checked although session 0 is trusted (cheap, and it catches our own bugs) */
static int backing_ok( int fd, const struct wex_x_section_info *info, unsigned int granted )
{
    struct stat st;
    int fl;

    if (fd == -1 || fstat( fd, &st ) == -1 || !S_ISREG( st.st_mode ) || (unsigned long long)st.st_size != info->size)
        return 0;
#ifdef F_GET_SEALS
    {
        int seals = fcntl( fd, F_GET_SEALS );
        if (seals == -1 || (seals & (F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL)) !=
                           (F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL)) return 0;
    }
#endif
    if ((fl = fcntl( fd, F_GETFL )) == -1) return 0;
    return (granted & SECTION_MAP_WRITE) ? (fl & O_ACCMODE) == O_RDWR : (fl & O_ACCMODE) == O_RDONLY;
}

static void scall_open_done( void *ctx, unsigned int status, const struct wex_x_header *reply, const void *body,
                             size_t body_size )
{
    struct x_scall *call = ctx;
    struct wex_x_granted granted;
    struct wex_x_section_info info;
    struct x_held *held;
    WCHAR *name;
    int fd = x_reply_take_fd();
    int issued = !status && reply && reply->ref;  /* session 0 gave us a reference: always released or kept */

    if (!status && (body_size != sizeof(granted) + sizeof(info) || !reply->ref)) status = STATUS_INVALID_PARAMETER;
    if (!status)
    {
        memcpy( &granted, body, sizeof(granted) );
        memcpy( &info, (const char *)body + sizeof(granted), sizeof(info) );
        if (!backing_ok( fd, &info, granted.access ))
        {
            fprintf( stderr, "x5: session 0 sent a global section's backing that does not match its reply\n" );
            status = STATUS_INVALID_PARAMETER;
        }
    }
    if (status || call->status != STATUS_PENDING)
    {
        if (fd != -1) close( fd );
        if (issued)  /* a late answer, a bad reply or a bad backing: the reference goes at once */
            x_call( call->peer, WEX_X_RELEASE, reply->ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore, NULL );
        if (status == STATUS_OBJECT_NAME_NOT_FOUND) call->fallback = 1;
        scall_end( call, status );
        release_object( call );
        return;
    }
    if (!(held = x_held_add( call->peer, reply->ref, granted.access )))
    {
        close( fd );
        x_call( call->peer, WEX_X_RELEASE, reply->ref, NULL, 0, NULL, 0, NULL, 0, 0, x_ignore, NULL );
        scall_end( call, STATUS_NO_MEMORY );
        release_object( call );
        return;
    }
    /* its full name at session 0, for name queries (the section is not linked into a directory here) */
    if ((name = malloc( sizeof(bno_prefix) + call->leaf_len )))
    {
        memcpy( name, bno_prefix, sizeof(bno_prefix) );
        memcpy( (char *)name + sizeof(bno_prefix), call->leaf, call->leaf_len );
    }
    call->section = x_create_remote_section( fd, info.size, info.flags, name,
                                             name ? sizeof(bno_prefix) + call->leaf_len : 0, section_release, held );
    free( name );
    if (!call->section)
    {
        section_release( held );
        scall_end( call, get_error() ? get_error() : STATUS_NO_MEMORY );
        release_object( call );
        return;
    }
    /* B183: rights on the proxy's own descriptor are never given (they could only change this object) */
    granted.access &= ~(WRITE_DAC | WRITE_OWNER | ACCESS_SYSTEM_SECURITY);
    if (!x_proxy_set_sd( call->section, granted.access ))
    {
        scall_end( call, STATUS_NO_MEMORY );
        release_object( call );
        return;
    }
    call->granted = granted.access;
    /* only a creation reports an existing section (ERROR_ALREADY_EXISTS); an open simply succeeds */
    call->existed = call->open_is_create && !info.created;
    scall_end( call, STATUS_SUCCESS );
    release_object( call );
}

/* start a creation or open at session 0 for the current thread: 1 when handled (STATUS_PENDING with the call in
 * *handle, or the error set) */
static int global_section_call( const struct unicode_str *leaf, unsigned int access, unsigned int attributes,
                                const struct wex_x_global_open *go, const struct security_descriptor *sd,
                                data_size_t sd_len, obj_handle_t *handle )
{
    struct x_scall *call;
    data_size_t desc_size;
    unsigned int status;
    char *extra;
    size_t extra_size = sizeof(*go) + leaf->len + sd_len;
    void *desc;

    if (!(desc = x_describe_caller( current, &desc_size, &status )))
    {
        set_error( status );
        return 1;
    }
    if (!(extra = malloc( extra_size )))
    {
        free( desc );
        set_error( STATUS_NO_MEMORY );
        return 1;
    }
    memcpy( extra, go, sizeof(*go) );
    memcpy( extra + sizeof(*go), leaf->str, leaf->len );
    if (sd_len) memcpy( extra + sizeof(*go) + leaf->len, sd, sd_len );
    if (!(call = alloc_object( &scall_ops )))
    {
        free( extra );
        free( desc );
        return 1;
    }
    call->sync = NULL;
    call->caller = (struct process *)grab_object( current->process );
    call->peer = NULL;
    call->section = NULL;
    call->timeout = NULL;
    call->retry = NULL;
    call->desc = desc;
    call->desc_size = desc_size;
    call->extra = extra;
    call->extra_size = extra_size;
    call->status = STATUS_PENDING;
    call->granted = 0;
    call->access = access;
    call->attributes = attributes;
    call->existed = 0;
    call->open_is_create = go->disposition == WEX_X_GLOBAL_CREATE;
    call->fallback = 0;
    call->leaf_len = leaf->len;
    if (!(call->leaf = memdup( leaf->str, leaf->len )) || !(call->sync = create_internal_sync( 1, 0 )))
    {
        release_object( call );  /* frees desc and extra */
        return 1;
    }
    call->open.kind = WEX_X_KIND_GLOBAL;
    call->open.access = access;
    call->open.name_size = extra_size;
    call->open.reserved = 0;
    call->timeout = add_timeout_user( -(timeout_t)X5_DEADLINE * TICKS_PER_SEC, scall_deadline, call );
    scall_send( call );
    if (call->status != STATUS_PENDING)
    {
        set_error( call->status );
        release_object( call );
        return 1;
    }
    if ((*handle = alloc_handle_no_access_check( current->process, call, SYNCHRONIZE, 0 )))
        set_error( STATUS_PENDING );
    release_object( call );
    return 1;
}

static data_size_t descriptor_size( const struct security_descriptor *sd )
{
    return sizeof(*sd) + sd->owner_len + sd->group_len + sd->sacl_len + sd->dacl_len;
}

/* create_mapping in a session's server for an anonymous section with a global name: session 0 makes it */
int x_create_mapping_remote( const struct unicode_str *leaf, unsigned int access, unsigned int attributes,
                             mem_size_t size, unsigned int protect, unsigned int flags,
                             const struct security_descriptor *sd, obj_handle_t *handle )
{
    struct wex_x_global_open go;

    /* C5: a session does not create global memory mapped executable (session 0 refuses it too) */
    if (protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
    {
        set_error( STATUS_ACCESS_DENIED );
        return 1;
    }
    memset( &go, 0, sizeof(go) );
    go.type = WEX_X_TYPE_SECTION;
    go.disposition = WEX_X_GLOBAL_CREATE;
    go.attributes = attributes;
    go.name_len = leaf->len;
    go.sd_len = sd ? descriptor_size( sd ) : 0;
    go.protect = protect;
    go.sec_flags = flags & (SEC_COMMIT | SEC_RESERVE);
    if (flags & ~(SEC_COMMIT | SEC_RESERVE))
    {
        /* cacheability (SEC_NOCACHE, SEC_WRITECOMBINE) means nothing to a memfd: dropped, as a local one ignores it */
        static int warned;
        if (!warned++) fprintf( stderr, "x5: FIXME: section flags %#x dropped on a global section\n", flags );
    }
    go.size = size;
    return global_section_call( leaf, access, attributes, &go, sd, go.sd_len, handle );
}

/* open_mapping in a session's server for a global name */
int x_open_mapping_remote( const struct unicode_str *leaf, unsigned int access, unsigned int attributes,
                           obj_handle_t *handle )
{
    struct wex_x_global_open go;

    memset( &go, 0, sizeof(go) );
    go.type = WEX_X_TYPE_SECTION;
    go.disposition = WEX_X_GLOBAL_OPEN;
    go.attributes = attributes;
    go.name_len = leaf->len;
    return global_section_call( leaf, access, attributes, &go, NULL, 0, handle );
}

/* the result of a global object call that has ended: the section's handle (STATUS_OBJECT_NAME_EXISTS for a creation
 * that opened the existing one), or for an open session 0 did not find, this session's own section of that name */
DECL_HANDLER(x_object_result)
{
    struct object *obj = get_handle_obj( current->process, req->call, 0, NULL );
    struct x_scall *call;

    if (!obj) return;
    if (obj->ops != &scall_ops)
    {
        /* X1: an event's, mutex's or semaphore's call */
        x_sync_object_result( obj, &reply->handle );
        release_object( obj );
        return;
    }
    call = (struct x_scall *)obj;
    if (call->caller != current->process) set_error( STATUS_ACCESS_DENIED );
    else if (call->status == STATUS_PENDING) set_error( STATUS_PENDING );
    else if (call->status && call->fallback)
    {
        struct unicode_str leaf = { call->leaf, call->leaf_len };

        clear_error();
        reply->handle = x_open_local_global_section( &leaf, call->access, call->attributes );
    }
    else if (call->status) set_error( call->status );
    else
    {
        /* the owner's mask is information: never more than was asked for (unless MAXIMUM_ALLOWED) */
        unsigned int asked = map_access( call->access & ~MAXIMUM_ALLOWED, &call->section->ops->type->mapping );
        unsigned int rights = (call->access & MAXIMUM_ALLOWED) ? call->granted : call->granted & asked;

        if ((reply->handle = alloc_handle_no_access_check( current->process, call->section, rights,
                                                           call->attributes )) && call->existed)
            set_error( STATUS_OBJECT_NAME_EXISTS );
    }
    release_object( call );
}
