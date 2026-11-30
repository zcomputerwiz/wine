/*
 * Server-side mutex management
 *
 * Copyright (C) 1998 Alexandre Julliard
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

#include "config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/types.h>

#include "ntstatus.h"
#include "windef.h"
#include "winternl.h"

#include "handle.h"
#include "thread.h"
#include "request.h"
#include "security.h"
#include "wine/wex_session0.h"

static const WCHAR mutex_name[] = {'M','u','t','a','n','t'};

struct type_descr mutex_type =
{
    { mutex_name, sizeof(mutex_name) },   /* name */
    MUTANT_ALL_ACCESS,                    /* valid_access */
    {                                     /* mapping */
        STANDARD_RIGHTS_READ | MUTANT_QUERY_STATE,
        STANDARD_RIGHTS_WRITE,
        STANDARD_RIGHTS_EXECUTE | SYNCHRONIZE,
        MUTANT_ALL_ACCESS
    },
};

struct mutex_sync
{
    struct object       obj;                /* object header */
    struct thread      *owner;              /* mutex owner */
    unsigned int        count;              /* recursion count */
    int                 abandoned;          /* has it been abandoned? */
    struct list         entry;              /* entry in owner thread mutex list (or remote_mutexes) */
    struct remote_owner remote;             /* WineExplorer X1: the owner when it is in another server */
};

/* WineExplorer X1: mutexes owned by a thread of another server (owner NULL, count > 0, remote.peer set) */
static struct list remote_mutexes = LIST_INIT( remote_mutexes );

static int is_remote_owner( const struct mutex_sync *mutex, const struct remote_owner *remote )
{
    return mutex->count && !mutex->owner && mutex->remote.peer == remote->peer && mutex->remote.tid == remote->tid;
}

static void mutex_sync_dump( struct object *obj, int verbose );
static int mutex_sync_signaled( struct object *obj, struct wait_queue_entry *entry );
static void mutex_sync_satisfied( struct object *obj, struct wait_queue_entry *entry );
static void mutex_sync_destroy( struct object *obj );

static const struct object_ops mutex_sync_ops =
{
    .size         = sizeof(struct mutex_sync),
    .type         = &no_type,
    .dump         = mutex_sync_dump,
    .add_queue    = add_queue,
    .remove_queue = remove_queue,
    .signaled     = mutex_sync_signaled,
    .satisfied    = mutex_sync_satisfied,
    .destroy      = mutex_sync_destroy,
};

/* grab a mutex for a given thread, or for a remote owner when thread is NULL */
static void do_grab( struct mutex_sync *mutex, struct thread *thread, const struct remote_owner *remote )
{
    assert( !mutex->count || (thread ? mutex->owner == thread : is_remote_owner( mutex, remote )) );

    if (!mutex->count++)  /* FIXME: avoid wrap-around */
    {
        assert( !mutex->owner );
        grab_object( mutex );
        mutex->owner = thread;
        if (thread) list_add_head( &thread->mutex_list, &mutex->entry );
        else
        {
            mutex->remote = *remote;
            list_add_head( &remote_mutexes, &mutex->entry );
        }
    }
}

/* release a mutex once the recursion count is 0 */
static int do_release( struct mutex_sync *mutex, struct thread *thread, const struct remote_owner *remote, int count )
{
    if (thread ? (!mutex->count || mutex->owner != thread) : !is_remote_owner( mutex, remote ))
    {
        set_error( STATUS_MUTANT_NOT_OWNED );
        return 0;
    }
    if (!(mutex->count -= count))
    {
        /* remove the mutex from the thread list of owned mutexes */
        list_remove( &mutex->entry );
        mutex->owner = NULL;
        mutex->remote.peer = NULL;
        wake_up( &mutex->obj, 0 );
        release_object( mutex );
    }
    return 1;
}

static void mutex_sync_dump( struct object *obj, int verbose )
{
    struct mutex_sync *mutex = (struct mutex_sync *)obj;
    assert( obj->ops == &mutex_sync_ops );
    if (mutex->count && !mutex->owner)
        fprintf( stderr, "Mutex count=%u remote owner=%p:%04x\n", mutex->count, mutex->remote.peer, mutex->remote.tid );
    else
        fprintf( stderr, "Mutex count=%u owner=%p\n", mutex->count, mutex->owner );
}

static void mutex_sync_destroy( struct object *obj )
{
    struct mutex_sync *mutex = (struct mutex_sync *)obj;
    assert( obj->ops == &mutex_sync_ops );
    assert( !mutex->count );
}

static int mutex_sync_signaled( struct object *obj, struct wait_queue_entry *entry )
{
    struct mutex_sync *mutex = (struct mutex_sync *)obj;
    struct thread *thread;
    assert( obj->ops == &mutex_sync_ops );
    if (!mutex->count) return 1;
    if ((thread = get_wait_queue_thread( entry ))) return mutex->owner == thread;
    return is_remote_owner( mutex, get_wait_queue_remote_owner( entry ));
}

static void mutex_sync_satisfied( struct object *obj, struct wait_queue_entry *entry )
{
    struct mutex_sync *mutex = (struct mutex_sync *)obj;
    struct thread *thread = get_wait_queue_thread( entry );
    assert( obj->ops == &mutex_sync_ops );

    do_grab( mutex, thread, thread ? NULL : get_wait_queue_remote_owner( entry ));
    if (mutex->abandoned) make_wait_abandoned( entry );
    mutex->abandoned = 0;
}

static struct object *create_mutex_sync( int owned )
{
    struct mutex_sync *mutex;

    if (get_inproc_device_fd() >= 0) return (struct object *)create_inproc_mutex_sync( owned ? current->id : 0, owned ? 1 : 0 );

    if (!(mutex = alloc_object( &mutex_sync_ops ))) return NULL;
    mutex->count = 0;
    mutex->owner = NULL;
    mutex->abandoned = 0;
    if (owned) do_grab( mutex, current, NULL );

    return &mutex->obj;
}

struct mutex
{
    struct object       obj;             /* object header */
    struct object      *sync;            /* mutex sync object */
};

struct mutex_init_data
{
    int owned;
};

static void mutex_dump( struct object *obj, int verbose );
static bool mutex_init( struct object *obj, const void *init_data );
static struct object *mutex_get_sync( struct object *obj );
static int mutex_signal( struct object *obj, unsigned int access, int signal );
static void mutex_destroy( struct object *obj );

static const struct object_ops mutex_ops =
{
    .size     = sizeof(struct mutex),
    .type     = &mutex_type,
    .dump     = mutex_dump,
    .init     = mutex_init,
    .signal   = mutex_signal,
    .get_sync = mutex_get_sync,
    .destroy  = mutex_destroy,
};

void abandon_mutexes( struct thread *thread )
{
    struct list *ptr;

    while ((ptr = list_head( &thread->mutex_list )) != NULL)
    {
        struct mutex_sync *mutex = LIST_ENTRY( ptr, struct mutex_sync, entry );
        assert( mutex->owner == thread );
        mutex->abandoned = 1;
        do_release( mutex, thread, NULL, mutex->count );
    }

    abandon_inproc_mutexes( thread->id );
}

/* WineExplorer X1, session 0: create (or open the existing; not owned, see remote_mutex_grab) or only open the
 * mutex name in the global \BaseNamedObjects; *created says which. NULL with the error set */
struct object *x_global_mutex( const struct unicode_str *name, unsigned int attr, int create, int *created )
{
    struct mutex_init_data data = { .owned = 0 };
    struct object_params params = { .ops = &mutex_ops, .name = *name, .attr = attr, .init_data = &data };
    struct object *obj;

    *created = 0;
    if (!(params.root = get_global_bno_directory())) return NULL;
    if (create)
    {
        params.attr |= OBJ_OPENIF;
        obj = create_named_object( &params );
        *created = obj && get_error() != STATUS_OBJECT_NAME_EXISTS;
    }
    else obj = open_named_object( &params );
    release_object( params.root );
    return obj;
}

/* WineExplorer X1: the mutex operations of a remote owner, for server/xsync.c */

static struct mutex_sync *get_remote_mutex_sync( struct object *obj )
{
    struct mutex *mutex = (struct mutex *)obj;

    if (obj->ops != &mutex_ops)
    {
        set_error( STATUS_OBJECT_TYPE_MISMATCH );
        return NULL;
    }
    if (mutex->sync->ops != &mutex_sync_ops)  /* in-process: a remote owner would bypass it */
    {
        set_error( STATUS_NOT_SUPPORTED );
        return NULL;
    }
    return (struct mutex_sync *)mutex->sync;
}

/* initial ownership of a mutex just created for a remote owner */
unsigned int remote_mutex_grab( struct object *obj, const struct remote_owner *owner )
{
    struct mutex_sync *sync;

    clear_error();
    if (!(sync = get_remote_mutex_sync( obj ))) return get_error();
    if (sync->count && !is_remote_owner( sync, owner )) return STATUS_MUTANT_NOT_OWNED;
    do_grab( sync, NULL, owner );
    return STATUS_SUCCESS;
}

unsigned int remote_mutex_release( struct object *obj, const struct remote_owner *owner, unsigned int *prev )
{
    struct mutex_sync *sync;

    clear_error();
    if (!(sync = get_remote_mutex_sync( obj ))) return get_error();
    *prev = sync->count;
    do_release( sync, NULL, owner, 1 );
    return get_error();
}

/* a grant that never reached its waiter goes back: released once as that identity, and abandoned again if the grant
 * took an abandoned mutex (A1: on Windows that waiter never took it, so the next one sees the abandonment) */
unsigned int remote_mutex_give_back( struct object *obj, const struct remote_owner *owner, int abandoned )
{
    struct mutex_sync *sync;

    clear_error();
    if (!(sync = get_remote_mutex_sync( obj ))) return get_error();
    if (!is_remote_owner( sync, owner )) return STATUS_MUTANT_NOT_OWNED;
    if (abandoned && sync->count == 1) sync->abandoned = 1;  /* before do_release wakes the next waiter */
    do_release( sync, NULL, owner, 1 );
    return get_error();
}

unsigned int remote_mutex_query( struct object *obj, const struct remote_owner *owner,
                                 unsigned int *count, int *owned, int *abandoned )
{
    struct mutex_sync *sync;

    clear_error();
    if (!(sync = get_remote_mutex_sync( obj ))) return get_error();
    *count = sync->count;
    *owned = is_remote_owner( sync, owner );
    *abandoned = sync->abandoned;
    return STATUS_SUCCESS;
}

/* abandon the mutexes owned by a remote thread, or by all threads of a peer when tid is 0 */
void abandon_remote_mutexes( const void *peer, thread_id_t tid )
{
    struct mutex_sync *mutex, *next;
    int found;

    do
    {
        /* do_release() wakes waiters, which may grab or release other remote mutexes: rescan after each */
        found = 0;
        LIST_FOR_EACH_ENTRY_SAFE( mutex, next, &remote_mutexes, struct mutex_sync, entry )
        {
            if (mutex->remote.peer != peer || (tid && mutex->remote.tid != tid)) continue;
            mutex->abandoned = 1;
            do_release( mutex, NULL, &mutex->remote, mutex->count );
            found = 1;
            break;
        }
    } while (found);
}

static void mutex_dump( struct object *obj, int verbose )
{
    struct mutex *mutex = (struct mutex *)obj;
    assert( obj->ops == &mutex_ops );
    mutex->sync->ops->dump( mutex->sync, verbose );
}

static bool mutex_init( struct object *obj, const void *init_data )
{
    struct mutex *mutex = (struct mutex *)obj;
    const struct mutex_init_data *data = init_data;

    return !!(mutex->sync = create_mutex_sync( data->owned ));
}

static struct object *mutex_get_sync( struct object *obj )
{
    struct mutex *mutex = (struct mutex *)obj;
    assert( obj->ops == &mutex_ops );
    return grab_object( mutex->sync );
}

static int mutex_signal( struct object *obj, unsigned int access, int signal )
{
    struct mutex *mutex = (struct mutex *)obj;
    assert( obj->ops == &mutex_ops );

    assert( mutex->sync->ops == &mutex_sync_ops ); /* never called with inproc syncs */
    assert( signal == -1 ); /* always called from signal_object */

    if (!(access & SYNCHRONIZE))
    {
        set_error( STATUS_ACCESS_DENIED );
        return 0;
    }
    return do_release( (struct mutex_sync *)mutex->sync, current, NULL, 1 );
}

static void mutex_destroy( struct object *obj )
{
    struct mutex *mutex = (struct mutex *)obj;
    assert( obj->ops == &mutex_ops );
    if (mutex->sync) release_object( mutex->sync );
}

/* create a mutex */
DECL_HANDLER(create_mutex)
{
    struct mutex_init_data data = { .owned = req->owned };
    struct object_params params = { .ops = &mutex_ops, .access = req->access, .init_data = &data };

    if (!get_req_object_attributes( &params )) return;
    /* WineExplorer X1: a Global\ name in a session is session 0's (owned: by this thread, there) */
    if (!x_sync_create_routed( WEX_X_TYPE_MUTEX, &params, req->access, req->owned ? current->id : 0, 0,
                               &reply->handle ))
        reply->handle = create_named_obj_handle( current->process, &params );
    if (params.root) release_object( params.root );
}

/* open a handle to a mutex */
DECL_HANDLER(open_mutex)
{
    if (x_sync_open_routed( WEX_X_TYPE_MUTEX, req->rootdir, get_req_unicode_str(), req->access, req->attributes,
                            &reply->handle )) return;
    reply->handle = open_object( current->process, req->rootdir, req->access,
                                 &mutex_ops, get_req_unicode_str(), req->attributes );
}

/* release a mutex */
DECL_HANDLER(release_mutex)
{
    struct mutex *mutex;

    if ((mutex = (struct mutex *)get_handle_obj( current->process, req->handle,
                                                 0, &mutex_ops )))
    {
        struct mutex_sync *sync = (struct mutex_sync *)mutex->sync;
        assert( mutex->sync->ops == &mutex_sync_ops ); /* never called with inproc syncs */

        reply->prev_count = sync->count;
        do_release( sync, current, NULL, 1 );
        release_object( mutex );
    }
}

/* return details about the mutex */
DECL_HANDLER(query_mutex)
{
    struct mutex *mutex;

    if ((mutex = (struct mutex *)get_handle_obj( current->process, req->handle,
                                                 MUTANT_QUERY_STATE, &mutex_ops )))
    {
        struct mutex_sync *sync = (struct mutex_sync *)mutex->sync;
        assert( mutex->sync->ops == &mutex_sync_ops ); /* never called with inproc syncs */

        reply->count = sync->count;
        reply->owned = (sync->owner == current);
        reply->abandoned = sync->abandoned;

        release_object( mutex );
    }
}
